// THPS-Figure8: Experimental planet-like square-edged Figure-8 level using Warehouse textures
// where gravity bends seamlessly around every surface (flat ground -> curled vertical wall ->
// over-the-top crest -> backside wall -> planet underside -> back to start).
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "experiments/experiment_hook.h"
#include "experiments/figure8/figure8_planet.h"
#include "renderer.h"
#include "scene.h"
#include "skate_session.h"

namespace {

using namespace thps::figure8;

class Figure8Experiment : public thps::experiments::ExperimentHook {
 public:
  const char* name() const override { return "figure8"; }

  bool init(const thps::experiments::Context& c, std::string* err) override {
    if (!c.session || !c.renderer) return true;  // free-fly viewer: stay idle
    const thps::Renderer::CustomMesh planet_mesh = build_planet_mesh(planet_, c.scene);
    if (!c.renderer->upload_custom_level(planet_mesh, err)) return false;

    reset_planet_skater(p_[0], planet_, 175.0f);
    reset_planet_skater(p_[1], planet_, -175.0f);
    p2_init_ = false;
    ready_ = true;

    c.transform_character = [this, s1 = c.session](int player_idx, ThpsVertex* verts, size_t count) {
      const int idx = (player_idx == 1) ? 1 : 0;
      const thps::SkateSession* sess = (idx == 1 && last_s2_) ? last_s2_ : s1;
      if (!sess || !verts || count == 0) return;
      orient_skater_to_planet(std::span<ThpsVertex>(verts, count), sess->position(), sess->heading(), p_[idx]);
    };

    std::printf("figure8: built square-edged planet level (perimeter %.0f u, %zu tris, %zu Warehouse textures)\n",
                planet_.total_length(), planet_mesh.indices.size() / 3, planet_mesh.textures.size());
    return true;
  }

  void fixed_tick(const thps::experiments::Context& c, thps::phys::Input& in) override {
    if (!ready_) return;
    last_s2_ = c.session2;
    in1_ = in;
    if (c.input2) in2_ = *c.input2;
    else in2_ = thps::phys::Input{};
    // Neutralize underlying flat-level session input so the base skater doesn't fall out of the original map.
    in = thps::phys::Input{};
  }

  void after_tick(const thps::experiments::Context& c) override {
    if (!ready_) return;
    last_s2_ = c.session2;

    auto sync_session = [](thps::SkateSession* sess, const PlanetSkaterState& ps) {
      if (!sess) return;
      auto& s = sess->mutable_skater().s;
      s.pos = {0, 0, 0};
      s.old_pos = s.prev_old_pos = s.pos;
      s.vel = {0, 0, 0};
      s.state = ps.grinding ? thps::phys::kOnRail : (ps.grounded ? thps::phys::kGround : thps::phys::kInAir);
      s.anim_id = ps.anim_id;
      s.anim_frame = ps.anim_frame;
      s.flip_angle = 0;
      sess->mutable_scoring().total_score = ps.total_score;
    };

    step_planet_skater(p_[0], planet_, in1_);
    sync_session(c.session, p_[0]);

    if (c.session2) {
      if (!p2_init_) {
        reset_planet_skater(p_[1], planet_, -175.0f);
        p2_init_ = true;
      }
      step_planet_skater(p_[1], planet_, in2_);
      sync_session(c.session2, p_[1]);
    } else {
      p2_init_ = false;
    }
  }

  void render_overlay(const thps::experiments::Context& c, std::vector<std::string>& lines) override {
    if (!ready_) return;
    last_s2_ = c.session2;
    const int idx = (c.active_player == 1 && c.session2) ? 1 : 0;
    const PlanetSkaterState& ps = p_[idx];

    c.camera_override = planet_camera_view(ps);
    c.has_camera_override = true;

    // Hide the original Warehouse pickups (they belong to Warehouse coordinates, not the Figure-8 planet).
    if (c.renderer) {
      c.renderer->set_pickups({});
      // Draw subtle neon gravity-flow chevron guidelines on the planet rails/surface when grinding or airborne.
      std::vector<thps::FxLine> fx;
      if (ps.grinding) {
        thps::FxLine sp;
        sp.a = ps.pos - ps.fwd * 18.0f;
        sp.b = ps.pos - ps.fwd * 42.0f + ps.up * 16.0f;
        sp.rgb[0] = 1.0f; sp.rgb[1] = 0.78f; sp.rgb[2] = 0.15f;
        sp.width = 2.2f;
        fx.push_back(sp);
      }
      c.renderer->set_fx(std::move(fx));
    }

    lines.push_back("FIGURE-8 PLANET | BENDING GRAVITY");
    lines.push_back(std::string("ZONE: ") + zone_name(ps.zone));
    if (ps.combo_pts > 0) {
      lines.push_back("COMBO: " + std::to_string(ps.combo_pts) + " x " + std::to_string(std::max(1, ps.combo_mult)) +
                      (ps.last_trick.empty() ? "" : ("  " + ps.last_trick)));
    } else {
      lines.push_back("SCORE: " + std::to_string(ps.total_score) + "  |  Z GRIND  X FLIP  C GRAB");
    }
  }

  void shutdown() override {
    last_s2_ = nullptr;
    ready_ = false;
  }

 private:
  Figure8Planet planet_;
  PlanetSkaterState p_[2]{};
  thps::phys::Input in1_{}, in2_{};
  thps::SkateSession* last_s2_ = nullptr;
  bool p2_init_ = false;
  bool ready_ = false;
};

THPS_REGISTER_EXPERIMENT(Figure8Experiment)

}  // namespace
