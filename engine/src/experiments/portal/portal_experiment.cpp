// THPS + Portals: P1 Blue/Orange pair + P2 Cyan/Magenta pair (both cross-jumpable by either player)
// + 1 freestanding Purple level-link portal near spawn linked to a preloaded destination level for
// instant, seamless cross-level skating (changeable from the Boot or Pause menu), plus Chell model.
//
// The rules live in portal.{h,cpp} (pure logic, tested headless); drawing lives in portal_render.{h,cpp};
// Chell mesh/atlas live in portal_character.{h,cpp}; this file is the glue.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "experiments/experiment_hook.h"
#include "experiments/portal/portal.h"
#include "experiments/portal/portal_character.h"
#include "experiments/portal/portal_render.h"
#include "renderer.h"
#include "scene.h"
#include "skate_session.h"

namespace {

using thps::phys::P3;
using thps::phys::PortalId;

constexpr float kNear = 8.0f, kFar = 400000.0f;  // the main loop's projection planes
constexpr int kSparkTicks = 8, kStreakTicks = 5;

std::string to_upper(std::string s) {
  for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  return s;
}

std::string friendly_level_label(const std::string& raw) {
  std::string up = to_upper(raw);
  if (up == "SKWARE") return "WAREHOUSE";
  if (up == "SKSCHL") return "SCHOOL";
  if (up == "SKMALL") return "MALL";
  if (up == "SKCHIC") return "CHICAGO";
  if (up == "SKDNHILL" || up == "SKDOWN") return "DOWNHILL";
  if (up == "SKBURN") return "BURNSIDE";
  if (up == "SKSANF") return "STREETS";
  if (up == "SKROS" || up == "SKROSW") return "ROSWELL";
  return up;
}

P3 ref_point(const thps::SkateSession& s) {
  P3 p = thps::phys::to_p3(s.skater().s.pos);
  p.y += thps::phys::kPortalRefLift;
  return p;
}

P3 heading_p3(const thps::SkateSession& s) {
  const thps::Vec3 h = s.heading();
  return thps::phys::unit({h.x, 0, h.z});
}

// ---- carrying the skater's chase camera through a portal (the skater himself: phys::xf_skater) ----
int32_t yaw_brads(const thps::phys::Xf& x) { return static_cast<int32_t>(std::lround(std::atan2(x.s, x.c) * 4096.0 / 6.283185307179586)); }

thps::phys::Quat rotate_quat(const thps::phys::Quat& q, const thps::phys::Xf& x) {
  namespace phys = thps::phys;
  const int32_t a = yaw_brads(x);
  const phys::Vec3i want = phys::xf_vec(x, phys::Vec3i{0, 0, 4096});
  int best_sign = 1;
  int64_t best = INT64_MAX;
  for (int sign : {1, -1}) {
    const phys::Vec3i got = phys::quat_to_mat(phys::quat_from_y(sign * a)).col(2);
    const int64_t d = int64_t(got.x - want.x) * (got.x - want.x) + int64_t(got.z - want.z) * (got.z - want.z);
    if (d < best) { best = d; best_sign = sign; }
  }
  return phys::quat_norm(phys::quat_mul_std(phys::quat_from_y(best_sign * a), q));
}

thps::phys::Vec3i whole_point(const thps::phys::Xf& x, thps::phys::Vec3i w) {
  const thps::phys::Vec3i q = thps::phys::xf_point(x, {w.x * 4096, w.y * 4096, w.z * 4096});
  return {static_cast<int32_t>(std::lround(q.x / 4096.0)), static_cast<int32_t>(std::lround(q.y / 4096.0)), static_cast<int32_t>(std::lround(q.z / 4096.0))};
}

void apply_portal(thps::SkateSession& session, const thps::phys::Xf& x) {
  namespace phys = thps::phys;
  phys::xf_skater(session.mutable_skater().s, x);
  phys::Camera& c = session.mutable_camera();
  for (phys::Vec3i* p : {&c.pos, &c.old_pos, &c.tripod_pos, &c.old_tripod_pos, &c.focus_pos, &c.old_focus_pos}) *p = phys::xf_point(x, *p);
  for (phys::Vec3i* v : {&c.vel, &c.real_cam_offset, &c.vfront, &c.old_vfront, &c.vfront_work, &c.active_cam_offset, &c.wallride_saved_offset}) *v = phys::xf_vec(x, *v);
  c.quat = rotate_quat(c.quat, x);
  c.prev_quat = rotate_quat(c.prev_quat, x);
  c.desired_quat = rotate_quat(c.desired_quat, x);
  c.wallride_saved_quat = rotate_quat(c.wallride_saved_quat, x);
  c.stopped_quat = rotate_quat(c.stopped_quat, x);
  c.aim_angles.y = (c.aim_angles.y + yaw_brads(x)) & 0xFFF;
  c.render.pos = whole_point(x, c.render.pos);
  c.render.focus = whole_point(x, c.render.focus);
  c.render.transform = phys::xf_mat3(x, c.render.transform);
  // No floor under the exit (a portal on a wall high above the ground): free fall, not a ground state with nothing to stand on.
  auto& s = session.mutable_skater().s;
  if (s.state == phys::kOnRail || s.state == phys::kWallride) s.state = phys::kInAir;
  phys::Hit h;
  const bool floor = session.world().line(s.pos, s.pos + phys::Vec3i{0, 80 * 4096, 0}, phys::Query::Skater, &h);
  if (!floor && (s.state == phys::kGround || s.state == phys::kStopped)) {
    s.state = phys::kInAir;
    s.air_start_clock = session.skater().sim_clock;
  }
  s.old_state = s.state;
}

// Finds a clean floor spot near spawn slightly ahead and off to one side, facing back toward the skater.
void pick_spawn_portal_spot(const thps::SkateSession& sess, P3* out_pos, P3* out_facing) {
  namespace phys = thps::phys;
  const thps::Vec3 sp_v = sess.spawn_position();
  const thps::Vec3 fwd_v = sess.spawn_heading();
  const thps::Vec3 right_v = thps::normalize(thps::cross({0.0f, 1.0f, 0.0f}, fwd_v));
  const P3 sp{sp_v.x, sp_v.y, sp_v.z};
  const P3 fwd = phys::unit({fwd_v.x, 0.0, fwd_v.z});
  const P3 right = phys::unit({right_v.x, 0.0, right_v.z});

  struct Cand { double f, r; };
  const Cand cands[] = {{260.0, 175.0}, {260.0, -175.0}, {220.0, 115.0}, {220.0, -115.0}, {230.0, 0.0}, {160.0, 95.0}};
  P3 chosen = sp + fwd * 240.0 + right * (-150.0);
  for (const Cand& c : cands) {
    const P3 p = sp + fwd * c.f + right * c.r;
    phys::Hit h_floor, h_sight;
    const P3 probe_top = p + P3{0, 90.0, 0};
    const bool has_floor = sess.world().line(phys::from_p3(probe_top), phys::from_p3(probe_top - P3{0, 360.0, 0}), phys::Query::Bullet, &h_floor) &&
                           phys::normal_to_p3(h_floor.normal).y > 0.7;
    if (!has_floor) continue;
    const P3 floor_p = phys::to_p3(h_floor.point);
    const bool blocked = sess.world().line(phys::from_p3(sp + P3{0, 70.0, 0}), phys::from_p3(floor_p + P3{0, 70.0, 0}), phys::Query::Bullet, &h_sight);
    if (!blocked) {
      chosen = floor_p;
      break;
    }
  }
  *out_pos = chosen;
  *out_facing = phys::unit({sp.x - chosen.x, 0.0, sp.z - chosen.z});
}

class PortalExperiment : public thps::experiments::ExperimentHook {
 public:
  const char* name() const override { return "portal"; }

  bool init(const thps::experiments::Context& c, std::string* err) override {
    if (!c.session) return true;  // a free-fly run has no skater: the experiment sleeps
    if (!renderer_.init(err)) return false;
    ready_ = true;
    // THPS_PORTAL_FIRE=3,33,60 fires at those logic ticks (headless runs and demo captures: the keyboard is not there).
    if (const char* e = std::getenv("THPS_PORTAL_FIRE"))
      for (const char* p = e; *p;) {
        char* end = nullptr;
        const long t = std::strtol(p, &end, 10);
        if (end == p) break;
        if (t >= 0) auto_fire_.push_back(static_cast<uint64_t>(t));
        p = *end == ',' ? end + 1 : end;
      }
    sync_slots_and_hooks(c, true);
    apply_chell_models(c, true);
    return true;
  }

  void fixed_tick(const thps::experiments::Context& c, thps::phys::Input& in) override {
    if (!ready_) return;
    sync_slots_and_hooks(c, false);

    const int s1 = player_slot(c, 0);
    const int s2 = player_slot(c, 1);
    if (thps::SkateSession* p1s = session_for(c, 0, s1)) prev_ = ref_point(*p1s);
    if (thps::SkateSession* p2s = session_for(c, 1, s2)) prev2_ = ref_point(*p2s);
    if (std::find(auto_fire_.begin(), auto_fire_.end(), c.tick) != auto_fire_.end()) fire_request_ = true;

    // P1 independent portal pair: Blue (F or P1 L2), Orange (G or P1 R2).
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const bool p1_blue_now = (keys && keys[SDL_SCANCODE_F]) || in.sp_toggle;
    const bool p1_orange_now = (keys && keys[SDL_SCANCODE_G]) || in.sp_dodge;
    if (p1_blue_now && !p1_blue_down_) pending_shots_.push_back({0, PortalId::Blue});
    if (p1_orange_now && !p1_orange_down_) pending_shots_.push_back({0, PortalId::Orange});
    p1_blue_down_ = p1_blue_now;
    p1_orange_down_ = p1_orange_now;

    // P2 independent portal pair: Cyan (P2 L2), Magenta (P2 R2).
    if (c.session2 && c.input2) {
      const bool p2_cyan_now = c.input2->sp_toggle;
      const bool p2_magenta_now = c.input2->sp_dodge;
      if (p2_cyan_now && !p2_cyan_down_) pending_shots_.push_back({1, PortalId::Cyan});
      if (p2_magenta_now && !p2_magenta_down_) pending_shots_.push_back({1, PortalId::Magenta});
      p2_cyan_down_ = p2_cyan_now;
      p2_magenta_down_ = p2_magenta_now;
    } else {
      p2_cyan_down_ = p2_magenta_down_ = false;
    }
  }

  void after_tick(const thps::experiments::Context& c) override {
    if (!ready_) return;
    sync_slots_and_hooks(c, false);
    if (c.character2 && !p2_chell_applied_) apply_chell_models(c, false);

    set_.next_tick();
    bool placed = false;

    auto resolve_shot = [&](int player_idx, bool use_queue, PortalId color) {
      const int sid = player_slot(c, player_idx);
      thps::SkateSession* shooter = session_for(c, player_idx, sid);
      if (!shooter) return;
      const P3 from = ref_point(*shooter) + heading_p3(*shooter) * 24.0;
      const bool fired = use_queue ? set_.fire(sid, from, heading_p3(*shooter))
                                   : set_.fire_color(color, sid, from, heading_p3(*shooter));
      if (!fired) return;
      set_.step_orb(sid, shooter->world());  // hitscan: resolved immediately in this tick
      for (const thps::phys::PortalEvent& e : set_.events) {
        if (e.kind == thps::phys::PortalEvent::Placed || e.kind == thps::phys::PortalEvent::Fizzled) {
          streaks_.push_back({from, e.where, e.id, sid, kStreakTicks});
        }
        if (e.kind == thps::phys::PortalEvent::Fizzled) add_sparks(e.id, e.where, sid);
        if (e.kind == thps::phys::PortalEvent::Placed) {
          placed = true;
          std::printf("portal: P%d %s placed in slot %d at (%.0f %.0f %.0f)\n", player_idx + 1, thps::phys::portal_name(e.id), sid, e.where.x, e.where.y, e.where.z);
        } else if (e.kind == thps::phys::PortalEvent::Fizzled) {
          std::printf("portal: P%d %s orb fizzled (%s)\n", player_idx + 1, thps::phys::portal_name(e.id), e.why);
        }
      }
      set_.events.clear();
    };

    if (fire_request_) {
      resolve_shot(0, true, set_.queue);
      fire_request_ = false;
    }
    for (const Shot& sh : pending_shots_) resolve_shot(sh.player, false, sh.color);
    pending_shots_.clear();

    if (placed) sync_all_apertures(c);
    for (Spark& sp : streaks_) --sp.ttl;
    std::erase_if(streaks_, [](const Spark& sp) { return sp.ttl <= 0; });

    // Check P1 crossing (can cross P1 Blue/Orange, P2 Cyan/Magenta, OR Purple level-link portal!).
    {
      const int s1 = player_slot(c, 0);
      if (thps::SkateSession* p1s = session_for(c, 0, s1)) {
        thps::phys::Crossing cx;
        if (set_.find_crossing_for(0, s1, prev_, ref_point(*p1s), &cx)) {
          cross_player(0, c, cx);
        }
      }
    }

    // Check P2 crossing (independent cooldown; can cross P2 Cyan/Magenta, P1 Blue/Orange, OR Purple level-link portal!).
    if (c.session2) {
      if (!have_p2_aps_) {
        sync_all_apertures(c);
        have_p2_aps_ = true;
      }
      const int s2 = player_slot(c, 1);
      if (thps::SkateSession* p2s = session_for(c, 1, s2)) {
        thps::phys::Crossing cx2;
        if (set_.find_crossing_for(1, s2, prev2_, ref_point(*p2s), &cx2)) {
          cross_player(1, c, cx2);
        }
      }
    } else {
      have_p2_aps_ = false;
    }
  }

  void render_overlay(const thps::experiments::Context& c, std::vector<std::string>& lines) override {
    if (!ready_) return;
    sync_slots_and_hooks(c, false);

    const int viewer_p = (c.active_player == 1 && c.session2) ? 1 : 0;
    const int view_slot = player_slot(c, viewer_p);
    thps::SkateSession* view_s = session_for(c, viewer_p, view_slot);
    if (!view_s) return;

    lines.push_back("P1: F/L2 BLUE  G/R2 ORANGE");
    if (c.session2) {
      lines.push_back("P2: L2 CYAN    R2 MAGENTA");
    }
    if (c.level_slots && c.level_slots->size() >= 2) {
      const int other = 1 - view_slot;
      lines.push_back("LINK -> " + friendly_level_label((*c.level_slots)[static_cast<size_t>(other)].level_name) + " (ESC TO CHANGE)");
    }
    lines.push_back("CROSSINGS " + std::to_string(crossings_));

    w_ = c.viewport_w;
    h_ = c.viewport_h;
    cam_ = view_s->camera_view();

    const thps::Mat4 proj = thps::perspective(cam_.vfov, static_cast<float>(w_) / static_cast<float>(h_), kNear, kFar);
    renderer_.render_views(set_, view_slot, cam_, proj, w_, h_, [&](int sid, thps::PortalRenderer::SceneView* out) {
      thps::Renderer* gpu = nullptr;
      const thps::Scene* sc = nullptr;
      if (c.level_slots && sid >= 0 && static_cast<size_t>(sid) < c.level_slots->size()) {
        gpu = (*c.level_slots)[static_cast<size_t>(sid)].renderer;
        sc = (*c.level_slots)[static_cast<size_t>(sid)].scene;
      } else if (sid == 0) {
        gpu = c.renderer;
        sc = c.scene;
      }
      if (!gpu || !sc) return false;
      out->gpu = gpu;
      const ThpsLevelInfo& li = sc->level();
      if (li.has_start && li.sky_color != 0xFFFFFFFFu) {
        out->clear[0] = static_cast<float>((li.sky_color >> 16) & 0xFF) / 255.0f;
        out->clear[1] = static_cast<float>((li.sky_color >> 8) & 0xFF) / 255.0f;
        out->clear[2] = static_cast<float>(li.sky_color & 0xFF) / 255.0f;
      }
      return true;
    });

    // Combine sparks/streaks belonging to `view_slot` onto `view_slot`'s renderer.
    thps::Renderer* view_rp = renderer_for_slot(c, view_slot);
    if (view_rp) {
      std::vector<thps::FxLine> fx;
      if (player_slot(c, 0) == view_slot) {
        if (thps::SkateSession* p1s = session_for(c, 0, view_slot)) {
          const auto f1 = p1s->fx_lines();
          fx.insert(fx.end(), f1.begin(), f1.end());
        }
      }
      if (c.session2 && player_slot(c, 1) == view_slot) {
        if (thps::SkateSession* p2s = session_for(c, 1, view_slot)) {
          const auto f2 = p2s->fx_lines();
          fx.insert(fx.end(), f2.begin(), f2.end());
        }
      }
      for (const Spark& sp : streaks_) {
        if (sp.scene_id != view_slot) continue;
        thps::FxLine l;
        l.a = {static_cast<float>(sp.a.x), static_cast<float>(sp.a.y), static_cast<float>(sp.a.z)};
        l.b = {static_cast<float>(sp.b.x), static_cast<float>(sp.b.y), static_cast<float>(sp.b.z)};
        thps::phys::portal_rgb(sp.color, l.rgb);
        l.width = 1.6f;
        fx.push_back(l);
      }
      view_rp->set_fx(std::move(fx));
    }
  }

  void shutdown() override {
    if (p1_char_) p1_char_->clear_mesh_override();
    if (p2_char_) p2_char_->clear_mesh_override();
    p1_char_ = p2_char_ = nullptr;
    p1_chell_applied_ = p2_chell_applied_ = false;
    renderer_.release();
    ready_ = false;
  }

 private:
  struct Spark { P3 a, b; PortalId color; int scene_id; int ttl; };
  struct Shot { int player; PortalId color; };

  int player_slot(const thps::experiments::Context& c, int player_idx) const {
    if (!c.player_slot || !c.level_slots || c.level_slots->empty()) return 0;
    const int s = c.player_slot[player_idx == 1 ? 1 : 0];
    return (s >= 0 && static_cast<size_t>(s) < c.level_slots->size()) ? s : 0;
  }

  thps::SkateSession* session_for(const thps::experiments::Context& c, int player_idx, int sid) const {
    if (c.level_slots && sid >= 0 && static_cast<size_t>(sid) < c.level_slots->size()) {
      const auto& sl = (*c.level_slots)[static_cast<size_t>(sid)];
      return (player_idx == 1) ? sl.session2 : sl.session;
    }
    return (player_idx == 1) ? c.session2 : c.session;
  }

  thps::Renderer* renderer_for_slot(const thps::experiments::Context& c, int sid) const {
    if (c.level_slots && sid >= 0 && static_cast<size_t>(sid) < c.level_slots->size()) {
      return (*c.level_slots)[static_cast<size_t>(sid)].renderer;
    }
    return sid == 0 ? c.renderer : nullptr;
  }

  void sync_all_apertures(const thps::experiments::Context& c) {
    if (c.level_slots && !c.level_slots->empty()) {
      for (const auto& sl : *c.level_slots) {
        const auto aps = set_.apertures(sl.id);
        if (sl.session) sl.session->mutable_world().set_apertures(aps);
        if (sl.session2) sl.session2->mutable_world().set_apertures(aps);
      }
    } else {
      const auto aps = set_.apertures(0);
      if (c.session) c.session->mutable_world().set_apertures(aps);
      if (c.session2) c.session2->mutable_world().set_apertures(aps);
    }
  }

  void sync_slots_and_hooks(const thps::experiments::Context& c, bool force) {
    if (!force && c.level_slots_gen == seen_slots_gen_) return;
    seen_slots_gen_ = c.level_slots_gen;

    // Bind post-scene portal drawing on every loaded level renderer.
    if (c.level_slots && !c.level_slots->empty()) {
      for (const auto& sl : *c.level_slots) {
        const int sid = sl.id;
        if (sl.renderer) {
          sl.renderer->set_post_scene([this, sid](const thps::Mat4& vp) { renderer_.draw_quads(set_, sid, cam_, vp, w_, h_); });
        }
      }
    } else if (c.renderer) {
      c.renderer->set_post_scene([this](const thps::Mat4& vp) { renderer_.draw_quads(set_, 0, cam_, vp, w_, h_); });
    }

    // Place / refresh the freestanding Purple spawn level-link portal connecting Slot 0 <-> Slot 1.
    if (c.level_slots && c.level_slots->size() >= 2) {
      const auto& s0 = (*c.level_slots)[0];
      const auto& s1 = (*c.level_slots)[1];
      const bool s0_changed = (s0.level_name != slot_names_[0]);
      const bool s1_changed = (s1.level_name != slot_names_[1]);
      if (s0_changed && !slot_names_[0].empty()) set_.remove_scene(0);
      if (s1_changed && !slot_names_[1].empty()) set_.remove_scene(1);
      if ((force || s0_changed || s1_changed) && s0.session && s1.session) {
        P3 pos0, fac0, pos1, fac1;
        pick_spawn_portal_spot(*s0.session, &pos0, &fac0);
        pick_spawn_portal_spot(*s1.session, &pos1, &fac1);
        const std::string lbl0 = "-> " + friendly_level_label(s1.level_name);
        const std::string lbl1 = "-> " + friendly_level_label(s0.level_name);
        const int uid0 = set_.place_link(0, 0, pos0, fac0, &s0.session->world(), lbl0).uid;
        const int uid1 = set_.place_link(1, 0, pos1, fac1, &s1.session->world(), lbl1).uid;
        set_.connect(uid0, uid1);
        slot_names_[0] = s0.level_name;
        slot_names_[1] = s1.level_name;
        std::printf("portal: linked spawn door %s (%s) <-> %s (%s)\n", s0.level_name.c_str(), lbl0.c_str(), s1.level_name.c_str(), lbl1.c_str());
      }
      apply_chell_models(c, true);
      sync_all_apertures(c);
    }
  }

  void apply_chell_models(const thps::experiments::Context& c, bool force_upload) {
    auto upload_p1 = [&](const thps::Renderer::CustomMesh& mesh) {
      std::string cerr;
      if (c.level_slots && !c.level_slots->empty()) {
        for (const auto& sl : *c.level_slots) {
          if (sl.renderer) sl.renderer->upload_character_mesh(mesh, &cerr);
        }
      } else if (c.renderer) {
        c.renderer->upload_character_mesh(mesh, &cerr);
      }
    };
    auto upload_p2 = [&](const thps::Renderer::CustomMesh& mesh) {
      std::string cerr;
      if (c.level_slots && !c.level_slots->empty()) {
        for (const auto& sl : *c.level_slots) {
          if (sl.renderer) sl.renderer->upload_enemy_custom_mesh(mesh, &cerr);
        }
      } else if (c.renderer) {
        c.renderer->upload_enemy_custom_mesh(mesh, &cerr);
      }
    };

    if (c.character && (!p1_chell_applied_ || force_upload)) {
      if (!chell_cached_) {
        thps::portal::ChellBuildStats st;
        if (thps::portal::build_chell_character(*c.character, &chell_mesh_, &st)) {
          chell_cached_ = true;
          c.character->set_mesh_override(chell_mesh_.vertices);
          p1_char_ = c.character;
          std::printf("portal: Chell model active (%zu base + %zu sculpted = %zu tris, ponytail=%d waist=%d springs=%d)\n",
                      st.base_triangles, st.added_triangles, st.total_triangles,
                      st.has_ponytail ? 1 : 0, st.has_waist_wrap ? 1 : 0, st.heel_springs);
        }
      }
      if (chell_cached_) {
        upload_p1(chell_mesh_);
        p1_chell_applied_ = true;
      }
    }
    if (c.character2 && (!p2_chell_applied_ || force_upload)) {
      if (!chell2_cached_) {
        if (thps::portal::build_chell_character(*c.character2, &chell2_mesh_)) {
          chell2_cached_ = true;
          c.character2->set_mesh_override(chell2_mesh_.vertices);
          p2_char_ = c.character2;
        }
      }
      if (chell2_cached_) {
        upload_p2(chell2_mesh_);
        p2_chell_applied_ = true;
      }
    }
  }

  void cross_player(int player_idx, const thps::experiments::Context& c, const thps::phys::Crossing& cx) {
    const int src_slot = player_slot(c, player_idx);
    const int dst_slot = cx.cross_scene ? cx.exit_portal.scene_id : src_slot;
    thps::SkateSession* src_s = session_for(c, player_idx, src_slot);
    thps::SkateSession* dst_s = session_for(c, player_idx, dst_slot);
    if (!src_s || !dst_s) return;

    const int32_t speed_before = thps::phys::vec_speed(src_s->skater().s.vel) >> 12;
    if (cx.cross_scene && dst_s != src_s) {
      // Seamless cross-level transfer: carry skater state, velocity, combo/score, and chase camera to the preloaded peer level.
      dst_s->mutable_skater().s = src_s->skater().s;
      dst_s->mutable_skater().sim_clock = src_s->skater().sim_clock;
      auto& st = dst_s->mutable_skater().s;
      st.on_rail_flag = false;
      st.rail_candidate_valid = false;
      st.rail_node = 0;
      st.rail_start_node = st.prev_rail_start = st.last_rail_start = -1;
      dst_s->mutable_scoring() = src_s->scoring();
      dst_s->mutable_camera() = src_s->camera();
      if (c.player_slot) c.player_slot[player_idx] = dst_slot;
    }

    apply_portal(*dst_s, cx.xf);
    auto& st = dst_s->mutable_skater().s;
    const P3 p = thps::phys::to_p3(st.pos);
    const double side = cx.exit_portal.side(p);
    if (side < thps::phys::kExitEpsilon) {
      st.pos = thps::phys::from_p3(p + cx.exit_portal.normal * (thps::phys::kExitEpsilon - side));
      st.old_pos = st.prev_old_pos = st.pos;
    }
    if (player_idx == 0) prev_ = ref_point(*dst_s);
    else prev2_ = ref_point(*dst_s);

    set_.orb.live = false;
    set_.commit_crossing_for(player_idx);
    ++crossings_;
    sync_all_apertures(c);

    if (cx.cross_scene && c.level_slots && static_cast<size_t>(dst_slot) < c.level_slots->size()) {
      std::printf("portal: P%d crossed %s -> %s seamlessly (speed %d -> %d u/t)\n", player_idx + 1,
                  thps::phys::portal_name(cx.entry_id), (*c.level_slots)[static_cast<size_t>(dst_slot)].level_name.c_str(),
                  speed_before, thps::phys::vec_speed(st.vel) >> 12);
    } else {
      std::printf("portal: P%d crossed %s (speed %d -> %d u/t)\n", player_idx + 1,
                  thps::phys::portal_name(cx.entry_id), speed_before, thps::phys::vec_speed(st.vel) >> 12);
    }
  }

  void add_sparks(PortalId color, P3 at, int sid) {
    auto rnd = [&]() { rng_ = rng_ * 1664525u + 1013904223u; return static_cast<double>((rng_ >> 8) & 0xFFFF) / 65535.0 * 2.0 - 1.0; };
    for (int i = 0; i < 14; ++i) {
      const P3 d = thps::phys::unit({rnd(), rnd() * 0.8 + 0.2, rnd()});
      streaks_.push_back({at, at + d * (14.0 + 18.0 * std::fabs(rnd())), color, sid, kSparkTicks});
    }
  }

  thps::phys::PortalSet set_;
  thps::PortalRenderer renderer_;
  thps::CamView cam_;
  int w_ = 1, h_ = 1;
  bool ready_ = false, fire_request_ = false, have_p2_aps_ = false;
  bool p1_chell_applied_ = false, p2_chell_applied_ = false;
  bool chell_cached_ = false, chell2_cached_ = false;
  thps::Renderer::CustomMesh chell_mesh_, chell2_mesh_;
  thps::Character* p1_char_ = nullptr;
  thps::Character* p2_char_ = nullptr;
  uint32_t seen_slots_gen_ = 0xFFFFFFFFu;
  std::string slot_names_[2];
  bool p1_blue_down_ = false, p1_orange_down_ = false;
  bool p2_cyan_down_ = false, p2_magenta_down_ = false;
  std::vector<Shot> pending_shots_;
  P3 prev_{}, prev2_{};
  std::vector<Spark> streaks_;
  uint32_t rng_ = 12345;
  std::vector<uint64_t> auto_fire_;
  int crossings_ = 0;
};

THPS_REGISTER_EXPERIMENT(PortalExperiment)

}  // namespace
