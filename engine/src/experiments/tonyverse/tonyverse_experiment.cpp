// THPS-Tonyverse: Free skate with an upside-down horizontally mirrored copy of the level suspended overhead,
// an invisible gravity-flip plane between the two worlds, reduced low-gravity jumps, and smooth 180-degree
// skater + chase-camera rotation when flipping between the normal and upside-down mirrored worlds.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "experiments/experiment_hook.h"
#include "experiments/tonyverse/tonyverse_sim.h"
#include "renderer.h"
#include "scene.h"
#include "skate_session.h"

namespace {

using namespace thps::tonyverse;

struct WarpStreak {
  thps::Vec3 a, b;
  float rgb[3];
  int ttl;
};

class TonyverseExperiment : public thps::experiments::ExperimentHook {
 public:
  const char* name() const override { return "tonyverse"; }

  bool init(const thps::experiments::Context& c, std::string* /*err*/) override {
    if (!c.session || !c.renderer) return true;  // free-fly viewer: stay idle
    spawn_pos_ = c.session->spawn_position();
    flip_y_ = compute_flip_plane_y(c.session->world(), spawn_pos_, c.session->spawn_heading());
    players_[0] = PlayerVerseState{};
    players_[1] = PlayerVerseState{};
    streaks_.clear();
    renderer_ = c.renderer;
    ready_ = true;

    // Register skater vertex transformation so inverted or mid-roll skaters rotate 180 degrees smoothly in world space.
    c.transform_character = [this, s1 = c.session](int player_idx, ThpsVertex* verts, size_t count) {
      const int idx = (player_idx == 1) ? 1 : 0;
      const thps::SkateSession* sess = (idx == 1 && last_s2_) ? last_s2_ : s1;
      if (!sess || !verts || count == 0) return;
      transform_skater_vertices(std::span<ThpsVertex>(verts, count), sess->position(), sess->heading(), players_[idx], flip_y_);
    };

    // Draw the upside-down horizontally mirrored copy of the level suspended above `flip_y_`.
    c.renderer->set_post_scene([this](const thps::Mat4& view_proj) {
      if (!ready_ || !renderer_) return;
      thps::RenderSettings ms;
      ms.scene_only = true;
      ms.include_characters = false;
      ms.flip_winding = true;  // Y-mirror has det = -1, so flip culling CW <-> CCW
      ms.clip_plane[0] = 0.0f;
      ms.clip_plane[1] = -1.0f;
      ms.clip_plane[2] = 0.0f;
      ms.clip_plane[3] = flip_y_;
      renderer_->draw(view_proj * mirror_matrix_y(flip_y_), ms);
    });

    std::printf("tonyverse: mirrored gravity plane at y=%.0f (spawn y=%.0f, +%.0f clearance, default grav + ramp boost)\n",
                flip_y_, spawn_pos_.y, flip_y_ - spawn_pos_.y);
    return true;
  }

  void fixed_tick(const thps::experiments::Context& c, thps::phys::Input& in) override {
    if (!ready_) return;
    last_s2_ = c.session2;
    adjust_input_for_inversion(players_[0], in);
  }

  void after_tick(const thps::experiments::Context& c) override {
    if (!ready_) return;
    last_s2_ = c.session2;

    auto tick_player = [&](int idx, thps::SkateSession* sess) {
      if (!sess) return;
      PlayerVerseState& ps = players_[idx];
      // Detect respawn back to start deck: reset gravity back to upright cleanly.
      const thps::Vec3 pos = sess->position();
      const thps::Vec3 dp = pos - spawn_pos_;
      if (ps.inverted && (dp.x * dp.x + dp.y * dp.y + dp.z * dp.z) < 2500.0f &&
          thps::phys::vec_speed(sess->skater().s.vel) < 8 * 4096 && ps.flip_cooldown == 0) {
        ps.inverted = false;
        ps.roll_ticks = 0;
      }

      if (step_player_gravity(ps, sess->mutable_skater().s, flip_y_, &sess->mutable_camera())) {
        const thps::Vec3 burst_pos{pos.x, flip_y_, pos.z};
        add_warp_burst(burst_pos, ps.inverted);
        std::printf("tonyverse: P%d gravity flipped -> %s (flips=%d)\n", idx + 1,
                    ps.inverted ? "UPSIDE-DOWN" : "NORMAL", ps.flips);
      }
    };

    tick_player(0, c.session);
    if (c.session2) tick_player(1, c.session2);

    for (WarpStreak& sp : streaks_) --sp.ttl;
    std::erase_if(streaks_, [](const WarpStreak& sp) { return sp.ttl <= 0; });
  }

  void render_overlay(const thps::experiments::Context& c, std::vector<std::string>& lines) override {
    if (!ready_) return;
    last_s2_ = c.session2;
    const int idx = (c.active_player == 1 && c.session2) ? 1 : 0;
    const thps::SkateSession* sess = (idx == 1 && c.session2) ? c.session2 : c.session;
    if (!sess) return;
    const PlayerVerseState& ps = players_[idx];

    // Clip the main upright level at y <= flip_y_ so indoor ceilings disappear cleanly into the mirrored world above.
    c.has_clip_plane = true;
    c.clip_plane[0] = 0.0f;
    c.clip_plane[1] = -1.0f;
    c.clip_plane[2] = 0.0f;
    c.clip_plane[3] = flip_y_;

    // Override camera with the mirrored + smoothly 180-degree rolled view when inverted or mid-roll.
    if (ps.inverted || ps.roll_ticks > 0) {
      c.camera_override = compute_world_camera(sess->camera_view(), ps, flip_y_);
      c.has_camera_override = true;
    }

    // Append gravity-warp burst streaks to the renderer's FX list.
    if (!streaks_.empty() && c.renderer) {
      std::vector<thps::FxLine> fx = sess->fx_lines();
      for (const WarpStreak& ws : streaks_) {
        thps::FxLine l;
        l.a = ws.a;
        l.b = ws.b;
        l.rgb[0] = ws.rgb[0];
        l.rgb[1] = ws.rgb[1];
        l.rgb[2] = ws.rgb[2];
        l.width = 2.0f;
        fx.push_back(l);
      }
      c.renderer->set_fx(std::move(fx));
    }

    const int alt_to_flip = std::max(0, static_cast<int>(std::lround(flip_y_ - sess->position().y)));
    lines.push_back("TONYVERSE | RAMP LAUNCH FLIP");
    lines.push_back(std::string("WORLD: ") + (ps.inverted ? "UPSIDE-DOWN" : "NORMAL") + " | FLIPS " + std::to_string(ps.flips));
    lines.push_back("HIT A RAMP (+ " + std::to_string(alt_to_flip) + " TO FLIP)");
  }

  void shutdown() override {
    if (renderer_) renderer_->set_post_scene(nullptr);
    renderer_ = nullptr;
    last_s2_ = nullptr;
    ready_ = false;
  }

 private:
  void add_warp_burst(thps::Vec3 at, bool to_inverted) {
    constexpr int kCount = 18;
    for (int i = 0; i < kCount; ++i) {
      const float a = static_cast<float>(i) * (2.0f * kPi / static_cast<float>(kCount));
      const float ca = std::cos(a), sa = std::sin(a);
      const thps::Vec3 dir{ca, to_inverted ? 0.35f : -0.35f, sa};
      WarpStreak ws;
      ws.a = at + thps::Vec3{ca * 18.0f, 0.0f, sa * 18.0f};
      ws.b = at + dir * 75.0f;
      if (to_inverted) {  // Spider-Verse neon magenta-cyan burst
        ws.rgb[0] = (i & 1) ? 0.15f : 0.98f;
        ws.rgb[1] = (i & 1) ? 0.92f : 0.22f;
        ws.rgb[2] = (i & 1) ? 1.00f : 0.78f;
      } else {
        ws.rgb[0] = (i & 1) ? 1.00f : 0.25f;
        ws.rgb[1] = (i & 1) ? 0.65f : 0.85f;
        ws.rgb[2] = (i & 1) ? 0.15f : 1.00f;
      }
      ws.ttl = 14;
      streaks_.push_back(ws);
    }
  }

  thps::Renderer* renderer_ = nullptr;
  thps::SkateSession* last_s2_ = nullptr;
  thps::Vec3 spawn_pos_{};
  float flip_y_ = 300.0f;
  PlayerVerseState players_[2]{};
  std::vector<WarpStreak> streaks_;
  bool ready_ = false;
};

THPS_REGISTER_EXPERIMENT(TonyverseExperiment)

}  // namespace
