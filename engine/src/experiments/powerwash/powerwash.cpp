// THPS-Powerwash:
// - Coats ~70% of ground, ramps, quarter pipes, and skateable objects (never walls) in huge named splots
//   of Radioactive Chemical Waste, Wet Mud, Oil Grime, and Graffiti, each with individual progress and
//   automatic 100% completion once 90% cleared.
// - Replaces the skater with the yellow-suited PowerWash cleaner holding an interchangeable-nozzle wand;
//   water ONLY sprays from the end of the wand when a trick/combo score is active, scaling volume & PSI
//   with higher combos, and runs realistically down ramps/quarter pipes before draining away.
// - Takes a far-away fixed helicopter aerial snapshot every 5% cleaned (0%..100%) and plays back the
//   timelapse photo sequence automatically on 100% clear (or anytime with T).
// - Clearing 50% unlocks the next level in Powerwash mode (with quick "Break Lock" confirm for testing).
#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "character.h"
#include "experiments/experiment_hook.h"
#include "experiments/powerwash/powerwash_character.h"
#include "experiments/powerwash/powerwash_gl.h"
#include "experiments/powerwash/powerwash_sim.h"
#include "renderer.h"
#include "scene.h"
#include "skate_session.h"

namespace {

namespace pw = thps::experiments::powerwash;
constexpr float kPi = 3.14159265358979323846f;
constexpr int kTimelapseTicksPerPhoto = 12;   // 0.40s per helicopter snapshot at 30 Hz
constexpr int kTimelapseFinalHoldTicks = 45;  // 1.50s hold on final 100% clean photo

bool scancode_down(const bool* keys, int num_keys, SDL_Scancode sc) {
  return keys != nullptr && sc >= 0 && sc < num_keys && keys[sc];
}

std::string upper_copy(std::string s) {
  for (char& ch : s) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  return s;
}

struct PlayerWasher {
  thps::Character* ch = nullptr;
  bool built = false;
  int applied_nozzle = -1;
  std::array<thps::Renderer::CustomMesh, pw::kCharacterNozzleVariants> meshes;
  std::array<pw::NozzleMount, pw::kCharacterNozzleVariants> mounts;

  void ensure_built(thps::Character* target, int player_idx) {
    if (!target) return;
    if (built && ch == target) return;
    ch = target;
    built = false;
    applied_nozzle = -1;
    bool all_ok = true;
    pw::CleanerBuildStats st_std{};
    for (int k = 0; k < pw::kCharacterNozzleVariants; ++k) {
      pw::CleanerBuildStats st{};
      if (!pw::build_powerwash_character(*target, static_cast<pw::NozzleKind>(k), &meshes[static_cast<size_t>(k)],
                                         &mounts[static_cast<size_t>(k)], &st)) {
        all_ok = false;
        break;
      }
      if (k == 1) st_std = st;
    }
    if (all_ok) {
      built = true;
      std::printf("powerwash: P%d cleaner model ready (%zu base + %zu sculpted = %zu tris, hand_bone=%u, 3 nozzle models)\n",
                  player_idx + 1, st_std.base_triangles, st_std.added_triangles, st_std.total_triangles, st_std.hand_bone);
    }
  }

  void apply_nozzle(thps::Renderer* renderer, int player_idx, int preset) {
    if (!built || !ch) return;
    const int p = std::clamp(preset, 0, pw::kCharacterNozzleVariants - 1);
    if (applied_nozzle == p) return;
    const auto& mesh = meshes[static_cast<size_t>(p)];
    ch->set_mesh_override(mesh.vertices);
    if (renderer) {
      std::string err;
      if (player_idx == 0) renderer->upload_character_mesh(mesh, &err);
      else renderer->upload_enemy_custom_mesh(mesh, &err);
    }
    applied_nozzle = p;
  }

  pw::NozzleEmitter compute_emitter(const thps::SkateSession& sess, int preset) {
    pw::NozzleEmitter out;
    if (!built || !ch) return out;
    const int p = std::clamp(preset, 0, pw::kCharacterNozzleVariants - 1);
    const pw::NozzleMount& mount = mounts[static_cast<size_t>(p)];
    if (!mount.valid) return out;

    const auto& st = sess.skater().s;
    ch->set_animation(static_cast<uint32_t>(st.anim_id));
    const uint32_t frame = static_cast<uint32_t>(st.anim_frame >> 16);

    thps::Vec3 pos = sess.position();
    if (st.state == thps::phys::kManual) {
      pos.x += (static_cast<float>(st.up.x) / 4096.0f) * 4.0f;
      pos.y += (-static_cast<float>(st.up.y) / 4096.0f) * 4.0f;
      pos.z += (static_cast<float>(st.up.z) / 4096.0f) * 4.0f;
    }
    const thps::Vec3 h = sess.heading();
    const float yaw = kPi + std::atan2(h.x, h.z);
    const float flip = static_cast<float>(st.flip_angle & 4095) * 6.2831853f / 4096.0f;
    float bm[9];
    const bool has_bm = sess.body_matrix(bm);

    const pw::WorldNozzlePose wp = pw::evaluate_world_nozzle(*ch, frame, mount, pos, has_bm ? bm : nullptr, yaw, 1.0f, flip);
    if (!wp.valid) return out;

    out.valid = true;
    out.tip_pos = wp.tip_pos;
    out.aim_dir = wp.aim_dir;
    out.fan_right = wp.fan_right;
    out.tip_width = wp.tip_width;
    out.nozzle_preset = p;
    return out;
  }

  void shutdown() {
    if (ch) ch->clear_mesh_override();
    ch = nullptr;
    built = false;
    applied_nozzle = -1;
  }
};

class PowerwashExperiment : public thps::experiments::ExperimentHook {
 public:
  const char* name() const override { return "powerwash"; }

  bool init(const thps::experiments::Context& c, std::string* err) override {
    renderer_ = c.renderer;
    session_ = c.session;
    timelapse_active_ = false;
    timelapse_idx_ = 0;
    timelapse_hold_ = 0;
    unlock_banner_.clear();
    unlock_banner_ticks_ = 0;
    if (c.scene) {
      sim_.build_from_scene(*c.scene);
      std::printf("powerwash: coated %.0f%% of skateable ground/ramps (%zu triangles, %zu named splots; walls skipped)\n",
                  sim_.initial_coverage_ratio() * 100.0, sim_.triangle_count(), sim_.spill_count());
    }
    if (renderer_) {
      if (!gl_.init(err)) return false;
      renderer_->set_post_scene([this](const thps::Mat4& view_proj) {
        // Capture any newly crossed 5% milestone (0%, 5%, ..., 100%) from the fixed helicopter viewpoint!
        int milestone_pct = 0;
        if (sim_.poll_photo_milestone(&milestone_pct)) {
          gl_.capture_helicopter_photo(renderer_, sim_, milestone_pct);
        }

        thps::CamView cam{};
        if (has_active_cam_) {
          cam = active_cam_;
        } else if (session_) {
          cam = session_->camera_view();
        } else {
          cam.pos = {0.0f, 500.0f, 0.0f};
          cam.right = {1.0f, 0.0f, 0.0f};
          cam.up = {0.0f, 1.0f, 0.0f};
          cam.fwd = {0.0f, 0.0f, 1.0f};
        }
        gl_.draw(view_proj, cam, sim_);

        if (timelapse_active_ && gl_.photo_count() > 0) {
          gl_.draw_timelapse_photo(timelapse_idx_ % gl_.photo_count());
        }
      });
    }
    sync_cleaner_models(c);
    return true;
  }

  void fixed_tick(const thps::experiments::Context& c, thps::phys::Input& in) override {
    p1_l2_ = in.sp_toggle;
    p1_r2_ = in.sp_dodge;
    p2_l2_ = (c.session2 && c.input2) ? c.input2->sp_toggle : false;
    p2_r2_ = (c.session2 && c.input2) ? c.input2->sp_dodge : false;
  }

  void after_tick(const thps::experiments::Context& c) override {
    if (!c.session) return;
    poll_controls(c.session2 != nullptr);
    sync_cleaner_models(c);

    if (!c.powerwash_unlock_banner.empty()) {
      unlock_banner_ = upper_copy(c.powerwash_unlock_banner);
      unlock_banner_ticks_ = 150;
      c.powerwash_unlock_banner.clear();
    } else if (unlock_banner_ticks_ > 0) {
      --unlock_banner_ticks_;
    }

    const thps::phys::SkaterState& st = c.session->skater().s;
    const pw::WashScoreInput score = pw::wash_score_from(c.session->scoring());
    const pw::NozzleEmitter em1 = washers_[0].compute_emitter(*c.session, controls_.nozzle_preset());

    if (c.session2) {
      const int p2_nozzle = p2_independent_nozzle_ ? p2_controls_.nozzle_preset() : controls_.nozzle_preset();
      const float p2_scale = p2_independent_nozzle_ ? p2_controls_.nozzle_scale() : controls_.nozzle_scale();
      sim_.tick(c.session->position(), st.up, st.front, st.vel, st.state, &c.session->world(),
                controls_.washing(), controls_.nozzle_scale(), score, /*step_drops=*/false, /*washer_id=*/0, em1);
      const thps::phys::SkaterState& st2 = c.session2->skater().s;
      const pw::WashScoreInput score2 = pw::wash_score_from(c.session2->scoring());
      const pw::NozzleEmitter em2 = washers_[1].compute_emitter(*c.session2, p2_nozzle);
      sim_.tick(c.session2->position(), st2.up, st2.front, st2.vel, st2.state, &c.session->world(),
                controls_.washing(), p2_scale, score2, /*step_drops=*/true, /*washer_id=*/1, em2);
    } else {
      sim_.tick(c.session->position(), st.up, st.front, st.vel, st.state, &c.session->world(),
                controls_.washing(), controls_.nozzle_scale(), score, /*step_drops=*/true, /*washer_id=*/0, em1);
    }

    c.powerwash_clean_pct = static_cast<int>(std::floor(sim_.clean_percent() + 0.001));

    // Automatically trigger helicopter timelapse photo playback when 100% cleared!
    if (sim_.consume_timelapse_trigger()) {
      timelapse_active_ = true;
      timelapse_idx_ = 0;
      timelapse_hold_ = 0;
    }

    if (timelapse_active_ && gl_.photo_count() > 0) {
      ++timelapse_hold_;
      const bool on_last = (timelapse_idx_ + 1 >= gl_.photo_count());
      const int limit = on_last ? kTimelapseFinalHoldTicks : kTimelapseTicksPerPhoto;
      if (timelapse_hold_ >= limit) {
        timelapse_hold_ = 0;
        timelapse_idx_ = (timelapse_idx_ + 1) % gl_.photo_count();
      }
    }
  }

  void render_overlay(const thps::experiments::Context& c, std::vector<std::string>& lines) override {
    if (c.active_player == 1 && c.session2) {
      active_cam_ = c.session2->camera_view();
      has_active_cam_ = true;
    } else if (c.session) {
      active_cam_ = c.session->camera_view();
      has_active_cam_ = true;
    }

    if (timelapse_active_ && gl_.photo_count() > 0) {
      const size_t idx = timelapse_idx_ % gl_.photo_count();
      char buf[128];
      std::snprintf(buf, sizeof buf, "HELICOPTER TIMELAPSE: PHOTO %zu/%zu (%d%% CLEAN)",
                    idx + 1, gl_.photo_count(), gl_.photo_clean_pct(idx));
      lines.push_back(sim_.is_fully_clean() ? "=== 100% CLEAN! TIMELAPSE PLAYBACK ===" : "=== POWERWASH TIMELAPSE PREVIEW ===");
      lines.push_back(buf);
      lines.push_back("ENTER / SPACE CLOSE   R RESTART");
      return;
    }

    const char* nlabel = (c.active_player == 1 && p2_independent_nozzle_)
                             ? p2_controls_.nozzle_label()
                             : controls_.nozzle_label();
    char buf[128];
    if (!controls_.washing()) {
      std::snprintf(buf, sizeof buf, "WASH OFF: %.1f%% CLEAN | %s", sim_.clean_percent(), nlabel);
    } else if (sim_.is_spraying()) {
      std::snprintf(buf, sizeof buf, "SPRAYING: %.1f%% CLEAN | %s | FLOW %.1fx",
                    sim_.clean_percent(), nlabel, static_cast<double>(sim_.flow_scale()));
    } else {
      std::snprintf(buf, sizeof buf, "SCORE TO SPRAY: %.1f%% CLEAN | %s", sim_.clean_percent(), nlabel);
    }
    lines.push_back(buf);

    if (unlock_banner_ticks_ > 0 && !unlock_banner_.empty()) {
      lines.push_back("NEXT LEVEL UNLOCKED: " + unlock_banner_ + " (50% CLEAN!)");
    } else if (sim_.completed_banner_ticks() > 0 && !sim_.last_completed_spill().empty()) {
      lines.push_back("CLEANED! " + sim_.last_completed_spill() + " (90% AUTO-CLEAR)");
    } else if (const pw::SpillInfo* sp = sim_.active_spill()) {
      std::snprintf(buf, sizeof buf, "%s: %.0f%% | %zu/%zu SPILLS",
                    sp->name.c_str(), sp->clean_percent(), sim_.completed_spill_count(), sim_.spill_count());
      lines.push_back(buf);
    } else if (sim_.is_fully_clean()) {
      lines.push_back("100% CLEAN! PRESS T FOR TIMELAPSE");
    }

    std::snprintf(buf, sizeof buf, "P WASH  O RESET  [ ]/L2 R2 NOZZLE  T PHOTOS(%zu)", gl_.photo_count());
    lines.push_back(buf);
  }

  void shutdown() override {
    washers_[0].shutdown();
    washers_[1].shutdown();
    if (renderer_) renderer_->set_post_scene(nullptr);
    gl_.release();
    sim_.reset_dirt();
    timelapse_active_ = false;
    renderer_ = nullptr;
    session_ = nullptr;
  }

 private:
  void sync_cleaner_models(const thps::experiments::Context& c) {
    if (c.character) {
      washers_[0].ensure_built(c.character, 0);
      washers_[0].apply_nozzle(c.renderer, 0, controls_.nozzle_preset());
    }
    if (c.character2) {
      const int p2_nozzle = p2_independent_nozzle_ ? p2_controls_.nozzle_preset() : controls_.nozzle_preset();
      washers_[1].ensure_built(c.character2, 1);
      washers_[1].apply_nozzle(c.renderer, 1, p2_nozzle);
    }
  }

  void poll_controls(bool has_p2) {
    bool key_p = false, key_o = false, key_lb = false, key_rb = false;
    bool key_t = false, key_close = false, key_r = false;
    if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) != 0) {
      int num_keys = 0;
      const bool* keys = SDL_GetKeyboardState(&num_keys);
      key_p = scancode_down(keys, num_keys, SDL_SCANCODE_P);
      key_o = scancode_down(keys, num_keys, SDL_SCANCODE_O);
      key_lb = scancode_down(keys, num_keys, SDL_SCANCODE_LEFTBRACKET);
      key_rb = scancode_down(keys, num_keys, SDL_SCANCODE_RIGHTBRACKET);
      key_t = scancode_down(keys, num_keys, SDL_SCANCODE_T);
      key_close = scancode_down(keys, num_keys, SDL_SCANCODE_RETURN) ||
                  scancode_down(keys, num_keys, SDL_SCANCODE_SPACE) ||
                  scancode_down(keys, num_keys, SDL_SCANCODE_BACKSPACE);
      key_r = scancode_down(keys, num_keys, SDL_SCANCODE_R);
    }
    const auto act = controls_.update(key_p, key_o, key_lb || p1_l2_, key_rb || p1_r2_);
    if (act.reset_dirt) {
      sim_.reset_dirt();
      gl_.clear_photos();
      timelapse_active_ = false;
      timelapse_idx_ = 0;
      timelapse_hold_ = 0;
    }

    if (key_t && !prev_t_ && gl_.photo_count() > 0) {
      timelapse_active_ = !timelapse_active_;
      timelapse_idx_ = 0;
      timelapse_hold_ = 0;
    }
    if (timelapse_active_) {
      if (key_close && !prev_close_) timelapse_active_ = false;
      if (key_r && !prev_r_) {
        timelapse_idx_ = 0;
        timelapse_hold_ = 0;
      }
    }
    prev_t_ = key_t;
    prev_close_ = key_close;
    prev_r_ = key_r;

    if (has_p2) {
      const auto act2 = p2_controls_.update(false, false, p2_l2_, p2_r2_);
      if (act2.nozzle_changed) p2_independent_nozzle_ = true;
    } else {
      p2_independent_nozzle_ = false;
    }
  }

  thps::Renderer* renderer_ = nullptr;
  const thps::SkateSession* session_ = nullptr;
  thps::CamView active_cam_{};
  bool has_active_cam_ = false;
  bool p1_l2_ = false, p1_r2_ = false;
  bool p2_l2_ = false, p2_r2_ = false;
  bool p2_independent_nozzle_ = false;
  bool prev_t_ = false, prev_close_ = false, prev_r_ = false;
  bool timelapse_active_ = false;
  size_t timelapse_idx_ = 0;
  int timelapse_hold_ = 0;
  std::string unlock_banner_;
  int unlock_banner_ticks_ = 0;
  std::array<PlayerWasher, 2> washers_;
  pw::PowerwashSim sim_;
  pw::PowerwashControls controls_;
  pw::PowerwashControls p2_controls_;
  pw::PowerwashGl gl_;
};

THPS_REGISTER_EXPERIMENT(PowerwashExperiment)

}  // namespace
