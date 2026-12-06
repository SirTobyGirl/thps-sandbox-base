// Ghosts experiment hook: records 30-second (900-tick) clips at 30 Hz, spawns up to 10 looping translucent ghosts,
// binds R / respawn to clear ghosts and restart the timer, and renders ghosts via Renderer::set_post_scene.
#include <SDL3/SDL.h>

#include <cstdint>
#include <string>
#include <vector>

#include "experiments/experiment_hook.h"
#include "experiments/ghosts/ghost_recorder.h"
#include "experiments/ghosts/ghost_render.h"
#include "experiments/ghosts/ghost_sim.h"
#include "renderer.h"
#include "skate_session.h"

namespace {

using namespace thps::experiments::ghosts;

class GhostsExperiment : public thps::experiments::ExperimentHook {
 public:
  const char* name() const override { return "ghosts"; }

  bool init(const thps::experiments::Context& c, std::string* err) override {
    sim_.reset();
    sim2_.reset();
    poses_.clear();
    prev_sim_clock_ = -1;
    prev_sim_clock2_ = -1;
    r_down_ = false;
    host_renderer_ = nullptr;

    if (!c.session) return true;  // free-fly viewer mode has no skater
    if (c.renderer) {
      if (!renderer_.init(c.package, err)) return false;
      renderer_.set_visual_mode(c.ghost_regular_model ? GhostVisualMode::RegularSkater : GhostVisualMode::Translucent);
      host_renderer_ = c.renderer;
      host_renderer_->set_post_scene([this](const thps::Mat4& vp) { renderer_.draw(poses_, vp, cam_pos_); });
    }
    return true;
  }

  void fixed_tick(const thps::experiments::Context& c, thps::phys::Input&) override {
    if (!c.session) return;

    // Reset ghosts and 30-second timer when R is pressed or SkateSession::respawn() resets sim_clock.
    const bool* keys = SDL_GetKeyboardState(nullptr);
    const bool r_now = keys != nullptr && keys[SDL_SCANCODE_R];
    const bool r_edge = r_now && !r_down_;
    r_down_ = r_now;

    const int32_t cur_clock = c.session->skater().sim_clock;
    const bool respawned = prev_sim_clock_ >= 0 && cur_clock < prev_sim_clock_;

    if (r_edge || respawned) {
      sim_.reset();
      poses_.clear();
    }

    const GhostFrame frame = GhostRecorder::capture_from_skater(c.session->skater().s);
    sim_.step(frame);
    prev_sim_clock_ = cur_clock;

    if (c.session2) {
      const int32_t cur_clock2 = c.session2->skater().sim_clock;
      const bool respawned2 = prev_sim_clock2_ >= 0 && cur_clock2 < prev_sim_clock2_;
      if (r_edge || respawned2) sim2_.reset();
      sim2_.step(GhostRecorder::capture_from_skater(c.session2->skater().s));
      prev_sim_clock2_ = cur_clock2;
    } else {
      prev_sim_clock2_ = -1;
    }
  }

  void after_tick(const thps::experiments::Context& c) override {
    if (!c.session) return;
    auto push_poses = [&](const std::vector<GhostPose>& src) {
      for (const GhostPose& g : src) {
        thps::experiments::GhostSnapshot s;
        s.pos = g.pos;
        for (int i = 0; i < 9; ++i) s.body_mat[i] = g.body_mat[i];
        s.has_body_mat = g.has_body_mat;
        s.yaw = g.yaw;
        s.flip_rad = g.flip_rad;
        s.anim_id = g.anim_id;
        s.anim_frame_idx = g.anim_frame_idx;
        s.state = g.state;
        for (int i = 0; i < 3; ++i) s.tint[i] = g.tint[i];
        s.alpha = g.alpha;
        s.wave_id = g.wave_id;
        s.frame_idx = g.frame_idx;
        c.ghost_snapshots.push_back(s);
      }
    };
    push_poses(sim_.active_poses());
    if (c.session2) push_poses(sim2_.active_poses());
  }

  void render_overlay(const thps::experiments::Context& c, std::vector<std::string>& lines) override {
    if (!c.session) return;
    renderer_.set_visual_mode(c.ghost_regular_model ? GhostVisualMode::RegularSkater : GhostVisualMode::Translucent);
    if (c.replay_active) {
      poses_.clear();
      if (c.replay_ghosts) {
        poses_.reserve(c.replay_ghosts->size());
        for (const auto& s : *c.replay_ghosts) {
          GhostPose g;
          g.pos = s.pos;
          for (int i = 0; i < 9; ++i) g.body_mat[i] = s.body_mat[i];
          g.has_body_mat = s.has_body_mat;
          g.yaw = s.yaw;
          g.flip_rad = s.flip_rad;
          g.anim_id = s.anim_id;
          g.anim_frame_idx = s.anim_frame_idx;
          g.state = s.state;
          for (int i = 0; i < 3; ++i) g.tint[i] = s.tint[i];
          g.alpha = s.alpha;
          g.wave_id = s.wave_id;
          g.frame_idx = s.frame_idx;
          poses_.push_back(g);
        }
      }
      cam_pos_ = c.replay_cam_pos;
      return;
    }
    poses_ = sim_.active_poses();
    if (c.session2) {
      auto p2 = sim2_.active_poses();
      poses_.insert(poses_.end(), p2.begin(), p2.end());
    }
    if (c.active_player == 1 && c.session2) {
      cam_pos_ = c.session2->camera_view().pos;
      for (std::string& line : sim2_.hud_lines()) lines.push_back(std::move(line));
    } else {
      cam_pos_ = c.session->camera_view().pos;
      for (std::string& line : sim_.hud_lines()) lines.push_back(std::move(line));
    }
    if (c.ghost_regular_model) {
      lines.push_back("MODEL: TONY HAWK");
    }
  }

  void shutdown() override {
    if (host_renderer_) {
      host_renderer_->set_post_scene(nullptr);
      host_renderer_ = nullptr;
    }
    renderer_.release();
    sim_.reset();
    sim2_.reset();
    poses_.clear();
    prev_sim_clock_ = -1;
    prev_sim_clock2_ = -1;
    r_down_ = false;
  }

 private:
  GhostSim sim_;
  GhostSim sim2_;
  GhostRenderer renderer_;
  thps::Renderer* host_renderer_ = nullptr;
  std::vector<GhostPose> poses_;
  thps::Vec3 cam_pos_{0.0f, 0.0f, 0.0f};
  int32_t prev_sim_clock_ = -1;
  int32_t prev_sim_clock2_ = -1;
  bool r_down_ = false;
};

THPS_REGISTER_EXPERIMENT(GhostsExperiment)

}  // namespace
