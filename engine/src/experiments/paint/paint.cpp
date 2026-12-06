// THPS-Paint: thick falling fluid paint pouring from the tail of the skateboard (even in mid-air) that lands on
// level surfaces and coats them with a glossy fluid layer over the surface texture.
// Controls (SDL keyboard state, edge-detected): P toggles pouring, O clears paint, [ / ] step through kPalette (+ AUTO).
// Drawn without touching core files via Renderer::set_post_scene and a strict GLES 3.0 (#version 300 es) shader.
#include <SDL3/SDL.h>

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "experiments/experiment_hook.h"
#include "experiments/paint/paint_cans.h"
#include "experiments/paint/paint_fluid.h"
#include "experiments/paint/paint_gl.h"
#include "experiments/paint/paint_trail.h"
#include "renderer.h"
#include "skate_session.h"

namespace {

namespace paint = thps::experiments::paint;

bool scancode_down(const bool* keys, int num_keys, SDL_Scancode sc) {
  return keys != nullptr && sc >= 0 && sc < num_keys && keys[sc];
}

class PaintExperiment : public thps::experiments::ExperimentHook {
 public:
  const char* name() const override { return "paint"; }

  bool init(const thps::experiments::Context& c, std::string* err) override {
    renderer_ = c.renderer;
    session_ = c.session;
    if (renderer_ && session_) {
      if (!gl_.init(err)) return false;
      cans_.init(session_->world(), session_->position(), true);
      renderer_->set_post_scene([this](const thps::Mat4& view_proj) {
        if (!session_) return;
        gl_.draw(view_proj, has_active_cam_ ? active_cam_ : session_->camera_view(), fluid_, &cans_);
      });
    }
    return true;
  }

  void fixed_tick(const thps::experiments::Context& c, thps::phys::Input&) override {
    if (!c.session) return;  // a free-fly run (no --skate) has no skater
    const thps::phys::SkaterState& st = c.session->skater().s;
    const paint::PourScoreInput score = paint::pour_score_from(c.session->scoring());
    if (c.session2) {
      const thps::Vec3 p2 = c.session2->position();
      cans_.tick_players(c.session->position(), &p2, &c.session->world(), &fluid_);
      fluid_.tick(c.session->position(), st.up, st.front, st.vel, st.state, &c.session->world(),
                  controls_.painting(), controls_.color_index(), score, /*step_drops=*/false, /*emitter_id=*/0);
      const thps::phys::SkaterState& st2 = c.session2->skater().s;
      const paint::PourScoreInput score2 = paint::pour_score_from(c.session2->scoring());
      fluid_.tick(p2, st2.up, st2.front, st2.vel, st2.state, &c.session->world(),
                  controls_.painting(), controls_.color_index(), score2, /*step_drops=*/true, /*emitter_id=*/1);
    } else {
      cans_.tick(c.session->position(), &c.session->world(), &fluid_);
      fluid_.tick(c.session->position(), st.up, st.front, st.vel, st.state, &c.session->world(),
                  controls_.painting(), controls_.color_index(), score, /*step_drops=*/true, /*emitter_id=*/0);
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
    char flow_buf[24];
    std::snprintf(flow_buf, sizeof flow_buf, " | FLOW %.1fx", static_cast<double>(fluid_.flow_scale()));
    lines.push_back(std::string(controls_.painting() ? "PAINT ON: " : "PAINT OFF: ") +
                    std::to_string(fluid_.splat_count()) + " splats | " + controls_.color_label() + flow_buf);
    if (cans_.active_count() > 0) {
      char can_buf[80];
      std::snprintf(can_buf, sizeof can_buf, "CANS: %zu | POPPED %llu | MOVE %us",
                    cans_.active_count(),
                    static_cast<unsigned long long>(cans_.collected_count()),
                    static_cast<unsigned>((cans_.ticks_until_relocate() + 29u) / 30u));
      lines.push_back(can_buf);
    }
    lines.push_back("P PAINT  O CLEAR  [ ] COLOR");
  }

  void shutdown() override {
    if (renderer_) renderer_->set_post_scene(nullptr);
    gl_.release();
    fluid_.clear();
    cans_.clear();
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
    if (act.cleared) fluid_.clear();
  }

  thps::Renderer* renderer_ = nullptr;
  const thps::SkateSession* session_ = nullptr;
  thps::CamView active_cam_{};
  bool has_active_cam_ = false;
  paint::FluidSim fluid_;
  paint::PaintCanManager cans_;
  paint::PaintControls controls_;
  paint::PaintGl gl_;
};

THPS_REGISTER_EXPERIMENT(PaintExperiment)

}  // namespace
