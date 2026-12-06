// Glue between the Rust-side level data (collision mesh, rails, start, tuning tables) and the
// deterministic physics library: owns the FFI handles, steps the skater at a fixed 30 Hz and
// provides a simple chase camera. Used by the viewer's --skate mode.
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "camera.h"
#include "camera_view.h"
#include "vmath.h"
#include "physics/skater.h"
#include "physics/particles.h"
#include "physics/props.h"
#include "physics/scoring.h"
#include "physics/sfx_events.h"
#include "hud_draw.h"
#include "scene.h"
#include "scene_objects.h"

namespace thps {

// Loads the collision mesh of the given world .psx assets into `out` (faces are copied; no handle is kept).
bool build_collision_world(const Package& pkg, const Scene& scene, const std::vector<std::string>& geometry, phys::CollisionWorld* out, std::string* err);

class SkateSession {
 public:
  SkateSession() = default;
  ~SkateSession();
  SkateSession(const SkateSession&) = delete;
  SkateSession& operator=(const SkateSession&) = delete;

  // `geometry` are the world .psx assets (their faces form the collision mesh); `skater_psx` supplies
  // the animation frame counts (e.g. "hawk.psx"); `skater` picks the stat record (0 = Hawk).
  // `tables_pkg` (optional) supplies the skater tables and animation frame counts when they must come
  // from a different disc than the level (cross-game experiments, ADR-024); default: `pkg`.
  bool init(const Package& pkg, const Scene& scene, const std::vector<std::string>& geometry, const std::string& skater_psx, int skater,
            std::string* err, const Package* tables_pkg = nullptr);

  void tick(const phys::Input& in);
  void respawn();
  // Research / test hook: puts the skater on the ground at `pos` (Q20.12) moving at `vel` with the basis of the Euler angles of a retail replay
  // frame, and restarts the camera there (the same 10-tick warm-up as a respawn). Triggers and score keep their state.
  void place_from_replay(phys::Vec3i pos, phys::Vec3i vel, int32_t rx, int32_t ry, int32_t rz);
  // Test hook (--hold special): fills the special glow as if the meter had filled.
  void charge_special();
  const phys::Skater& skater() const { return skater_; }
  const phys::CollisionWorld& world() const { return world_; }
  // Pickups and props created so far this run by trigger regions (ADR-079).
  size_t trigger_pickups_spawned() const { return spawned_nodes_.size(); }
  size_t trigger_props_spawned() const { return spawned_prop_nodes_.size(); }
  bool prop_pending(uint32_t node) const { return std::find(pending_prop_nodes_.begin(), pending_prop_nodes_.end(), node) != pending_prop_nodes_.end() && std::find(spawned_prop_nodes_.begin(), spawned_prop_nodes_.end(), node) == spawned_prop_nodes_.end(); }
  const phys::RailGraph& rails() const { return rails_; }
  phys::Skater& mutable_skater() { return skater_; }
  Vec3 position() const;     // Y-up world units
  Vec3 heading() const;      // unit travel direction on the XZ plane (Y-up world)
  // The skater's own orientation as a row-major Y-up matrix whose columns are the model's x, y (up) and z (= front) axes in the world: what the
  // retail game draws the body with, so he leans with a ramp, runs up a wall and rolls in the air (ADR-095). False when the basis is unusable.
  bool body_matrix(float out[9]) const;
  static bool body_matrix_of(phys::Vec3i up, phys::Vec3i front, float out[9]);  // the same from a physics `up` and `front` (Q4.12, +Y down)
  CamView camera_view() const { return make_cam_view(camera_, viewport_); }
  // Trigger regions (hide/show of static objects): sweep one movement (as the per-tick sweep does) and
  // restore the level-start visibility. Public so replays can be driven through the same logic.
  void sweep_triggers(phys::Vec3i old_pos, phys::Vec3i pos);
  void reset_triggers();
  void toggle_camera() { camera_.close_cam_toggle ^= 1; }
  const char* state_name() const;
  // Pickups (ADR-031): live list, collected letters (bit per S,K,A,T,E), bonus points and the hidden tape.
  std::vector<Vec3> pickup_positions() const;
  int letters() const { return letters_; }
  int bonus_points() const { return bonus_; }
  const phys::Scoring& scoring() const { return scoring_; }
  // Name of the trick being performed or of the last one scored in this combo (empty when none).
  std::string trick_name() const;
  // HUD text lines: score, combo with multiplier, special meter, trick names, collected letters.
  std::vector<std::string> hud_lines() const;
  bool tape() const { return tape_; }
  // Bitmap HUD (spec B4): the frame's numbers and the animation state. The run timer is hidden unless enabled.
  HudData hud_data() const;
  const phys::HudState& hud_state() const { return hud_; }
  void set_timer_visible(bool on) { show_timer_ = on; }
  // Particles (spec B3): live grind sparks, dust, blood and ripples as Y-up world-space streaks for the renderer.
  std::vector<FxLine> fx_lines() const;
  const phys::Particles& particles() const { return particles_; }
  // Sound (spec B1): effects go to `sink` (null: silent, but every PRNG draw still happens so the simulation
  // does not depend on audio). `level_id` is the level's index in the executable's level table (-1 unknown).
  void set_sound(phys::SfxSink* sink, int level_id) { sound_ = std::make_unique<phys::SoundEvents>(sink ? sink : &null_sink_); level_id_ = level_id; }
  phys::SoundEvents* sound() { return sound_.get(); }
  // Run-time object edits (ADR-045): hidden/shown objects, shattered panes and tumbling props. The renderer
  // re-uploads `object_vertices()` whenever `objects_dirty()`.
  bool objects_dirty() const { return objects_.dirty(); }
  std::span<const ThpsVertex> object_vertices() { return objects_.vertices(); }
  const std::vector<phys::GlassShard>& glass_shards() const { return shards_; }
  size_t bouncy_count() const { return bouncy_.size(); }
  const phys::BouncyProp* bouncy_prop(size_t i) const { return i < bouncy_.size() ? &bouncy_[i].p : nullptr; }
  const phys::GapState& gaps() const { return gaps_; }
  void set_blood_enabled(bool on) { blood_enabled_ = on; }
  void set_fx_demo(bool on) { fx_demo_ = on; }  // visual check: every effect fires each tick wherever the skater is
  void set_extended_moveset(bool on) { skater_.set_extended_moveset(on); }
  bool extended_moveset() const { return skater_.cfg.extended_moveset; }

  // Where and which way a fresh run starts (Y-up world, unit heading on the XZ plane), whatever the skater has done since.
  Vec3 spawn_position() const;
  Vec3 spawn_heading() const;
  phys::CollisionWorld& mutable_world() { return world_; }
  phys::Scoring& mutable_scoring() { return scoring_; }
  const phys::Camera& camera() const { return camera_; }
  phys::Camera& mutable_camera() { return camera_; }  // for experiments that move the player (portals): transform the chase camera with him
  const phys::Viewport& viewport() const { return viewport_; }

 private:
  phys::CollisionWorld world_;
  phys::RailGraph rails_;
  phys::Skater skater_;
  void tick_pickups();
  void tick_particles(bool blood_before);
  void run_trigger_commands(uint32_t tag, phys::Vec3i skater_vel);
  void tick_props();
  void process_gap_awards();
  std::vector<std::string> combo_names_impl(bool brackets) const;
  SceneObjects objects_;
  std::vector<phys::GlassShard> shards_;
  std::vector<uint32_t> shattered_;
  bool glass_pending_ = false;
  std::vector<ThpsTriggerKill> kills_;
  std::vector<ThpsGapPoly> gap_polys_;
  std::vector<ThpsTriggerSpawn> trigger_spawns_;  // pickups a trigger region creates (ADR-079)
  std::vector<ThpsTriggerProp> trigger_props_;    // and props, which start hidden and non-solid
  std::vector<uint32_t> pending_prop_nodes_, spawned_prop_nodes_;
  std::vector<uint32_t> spawned_nodes_;           // the ones already created this run
  void spawn_trigger_pickups(uint32_t tag);
  std::vector<ThpsGapDef> gap_defs_;
  phys::GapState gaps_;
  size_t gap_awards_seen_ = 0;
  std::string gap_label_[20];
  struct Bouncy {
    uint32_t node = 0;
    phys::BouncyProp p, start;
    float rest_pos[3] = {};  // PS1 space, whole units
    int16_t rest_angles[3] = {};
    bool done = false;
  };
  std::vector<Bouncy> bouncy_;
  std::vector<uint32_t> bouncy_tags_;
  struct NullSink : phys::SfxSink {
    uint32_t play(int32_t, int32_t) override { return 0; }
    void modify_vol(uint32_t, int32_t, int32_t) override {}
    void set_pitch(uint32_t, int32_t) override {}
    void stop(uint32_t) override {}
  } null_sink_;
  std::unique_ptr<phys::SoundEvents> sound_;
  int level_id_ = -1;
  std::vector<std::string> combo_names() const;
  phys::HudState hud_;
  int32_t hud_queue_ = 0, hud_spins_ = 0, last_holding_score_ = 0;
  bool show_timer_ = false;
  phys::Particles particles_;
  bool blood_enabled_ = true, fx_demo_ = false;
  int32_t water_level_ = 0x7fffffff;  // Q20.12, +Y down; none when max
  void tick_scoring(phys::State before, bool combo_before);
  phys::Scoring scoring_;
  int32_t base_stats_[5] = {}, applied_bonus_ = 0;
  std::vector<std::string> grind_names_;
  bool was_bailing_ = false;
  std::vector<uint32_t> hidden_start_;
  std::vector<ThpsTriggerVis> trigger_vis_;
  std::vector<phys::TriggerRegion> regions_;
  std::vector<phys::Pickup> pickups_;
  std::vector<ThpsPickup> scene_pickups_;
  int letters_ = 0, bonus_ = 0;
  bool tape_ = false;
  ThpsPhys* phys_ = nullptr;
  ThpsCollision* col_ = nullptr;
  phys::Vec3i start_pos_;
  int32_t start_yaw_ = 0;
  phys::Camera camera_;
  phys::Viewport viewport_;
  int32_t air_ticks_ = 0, cam_ticks_ = 0;
  void build_cam_skater(phys::CamSkater* out) const;
};

}  // namespace thps
