// THPS-Powerwash: the reverse of THPS-Paint — the entire level starts coated in a thick wet brown-and-grey
// liquid grime layer, and skating over ramps, floors, rails, and walls power-washes that section clean!
// Controls (SDL keyboard state, edge-detected): P toggles washing, O re-dirties the level, [ / ] nozzle width.
// Wired via ExperimentHook + Renderer::set_post_scene so zero core engine files need to change.
#include <SDL3/SDL.h>

#include <cstdio>
#include <string>
#include <vector>

#include "experiments/experiment_hook.h"
#include "experiments/powerwash/powerwash_gl.h"
#include "experiments/powerwash/powerwash_sim.h"
#include "renderer.h"
#include "scene.h"
#include "skate_session.h"

namespace {

namespace pw = thps::experiments::powerwash;

bool scancode_down(const bool* keys, int num_keys, SDL_Scancode sc) {
  return keys != nullptr && sc >= 0 && sc < num_keys && keys[sc];
}

class PowerwashExperiment : public thps::experiments::ExperimentHook {
 public:
  const char* name() const override { return "powerwash"; }

  bool init(const thps::experiments::Context& c, std::string* err) override {
    renderer_ = c.renderer;
    session_ = c.session;
    if (c.scene) {
      sim_.build_from_scene(*c.scene);
      std::printf("powerwash: coated %zu triangles (%zu washable vertices) in grime\n", sim_.triangle_count(), sim_.vertex_count());
    }
    if (renderer_) {
      if (!gl_.init(err)) return false;
      renderer_->set_post_scene([this](const thps::Mat4& view_proj) {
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
      });
    }
    return true;
  }

  void fixed_tick(const thps::experiments::Context& c, thps::phys::Input&) override {
    if (!c.session) return;
    const thps::phys::SkaterState& st = c.session->skater().s;
    const pw::WashScoreInput score = pw::wash_score_from(c.session->scoring());
    if (c.session2) {
      sim_.tick(c.session->position(), st.up, st.front, st.vel, st.state, &c.session->world(),
                controls_.washing(), controls_.nozzle_scale(), score, /*step_drops=*/false, /*washer_id=*/0);
      const thps::phys::SkaterState& st2 = c.session2->skater().s;
      const pw::WashScoreInput score2 = pw::wash_score_from(c.session2->scoring());
      sim_.tick(c.session2->position(), st2.up, st2.front, st2.vel, st2.state, &c.session->world(),
                controls_.washing(), controls_.nozzle_scale(), score2, /*step_drops=*/true, /*washer_id=*/1);
    } else {
      sim_.tick(c.session->position(), st.up, st.front, st.vel, st.state, &c.session->world(),
                controls_.washing(), controls_.nozzle_scale(), score, /*step_drops=*/true, /*washer_id=*/0);
    }
  }

  void render_overlay(const thps::experiments::Context& c, std::vector<std::string>& lines) override {
    if (c.active_player == 0) poll_controls();
    if (c.active_player == 1 && c.session2) {
      active_cam_ = c.session2->camera_view();
      has_active_cam_ = true;
    } else if (c.session) {
      active_cam_ = c.session->camera_view();
      has_active_cam_ = true;
    }
    char buf[96];
    std::snprintf(buf, sizeof buf, "%s: %.1f%% CLEAN | %s | PSI %.1fx",
                  controls_.washing() ? "WASH ON" : "WASH OFF",
                  sim_.clean_percent(),
                  controls_.nozzle_label(),
                  static_cast<double>(sim_.psi_scale()));
    lines.push_back(buf);
    lines.push_back("P WASH  O RE-DIRTY  [ ] NOZZLE");
  }

  void shutdown() override {
    if (renderer_) renderer_->set_post_scene(nullptr);
    gl_.release();
    sim_.reset_dirt();
    renderer_ = nullptr;
    session_ = nullptr;
  }

 private:
  void poll_controls() {
    if ((SDL_WasInit(SDL_INIT_VIDEO) & SDL_INIT_VIDEO) == 0) return;
    int num_keys = 0;
    const bool* keys = SDL_GetKeyboardState(&num_keys);
    const auto act = controls_.update(scancode_down(keys, num_keys, SDL_SCANCODE_P),
                                      scancode_down(keys, num_keys, SDL_SCANCODE_O),
                                      scancode_down(keys, num_keys, SDL_SCANCODE_LEFTBRACKET),
                                      scancode_down(keys, num_keys, SDL_SCANCODE_RIGHTBRACKET));
    if (act.reset_dirt) sim_.reset_dirt();
  }

  thps::Renderer* renderer_ = nullptr;
  const thps::SkateSession* session_ = nullptr;
  thps::CamView active_cam_{};
  bool has_active_cam_ = false;
  pw::PowerwashSim sim_;
  pw::PowerwashControls controls_;
  pw::PowerwashGl gl_;
};

THPS_REGISTER_EXPERIMENT(PowerwashExperiment)

}  // namespace
