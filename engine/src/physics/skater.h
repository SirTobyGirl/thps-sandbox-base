// Skater simulation for Milestone 2B (clean-room, from the clean-room format spec). One skater, one
// 30 Hz logic tick per call to Skater::tick, fixed-point and deterministic.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "collision.h"
#include "fixed.h"

namespace thps::phys {

enum State : uint8_t {
  kGround = 0, kInAir = 1, kOnInvisible = 2, kInAirVertLock = 3, kOnRail = 4,
  kWallride = 5, kFootplant = 6, kStopped = 7, kHandplant = 8,
  kManual = 9, kWalking = 10
};

struct Input {
  bool up = false, down = false, left = false, right = false;
  bool ollie = false, grind = false, flip = false, grab = false;
  bool hold_spin_l = false, hold_spin_r = false;
  bool queue_spin_l = false, queue_spin_r = false;  // rising edge this tick
  int32_t analog_x = 0, analog_y = 0;               // [-127, 127], dead zone already applied
  bool sp_punch = false, sp_kick = false, sp_web = false, sp_swing = false, sp_zip = false, sp_dodge = false;  // Spider-Man's extra buttons (ADR-049)
  bool sp_board_swing = false, sp_board_zip = false;  // blended: web swing / zip straight off the board (ADR-060)
  bool sp_toggle = false;                           // blended mode: swap between the board and Spider-Man (ADR-057); unused by Skater
  bool revert = false;                              // R2 or keyboard V / Shift: 180 revert when landing in a quarter pipe
};

// Rail graph in PS1 space (Q20.12, +Y down). Node ids are opaque; `next` is -1 at a chain end.
struct RailNode {
  Vec3i pos;
  int32_t next = -1;
};
struct RailChain {
  int32_t start_node = 0;
  uint8_t surface = 0;
  Vec3i bbox_min, bbox_max;
};
struct RailGraph {
  std::vector<RailNode> nodes;
  std::vector<RailChain> chains;
  // Fills chain bounding boxes from node positions.
  void finish();
  int32_t prev_node(int32_t start, int32_t node) const;  // -1 when `node` is the chain start
};

struct World {
  const CollisionWorld* col = nullptr;
  const RailGraph* rails = nullptr;
};

// Score event raised by physics. `Award`: value is the base score (negative bypasses repeat
// depreciation); `Hold`: value is the trick's base score, the scorer adds its depreciated share per tick;
// `Spin`: value is the heading rotation in brads this tick.
struct ScoreEvent {
  enum Kind : uint8_t { Award, Hold, Spin, HoldRaw } kind = Award;
  int32_t slot = 0, value = 0;
};

// One entry of the retail trick table (read from the user's disc, 44 bytes each).
struct Trick {
  int32_t flags = 0, anim_id = 78, anim_speed = -1, hold_frame = 0, safe_end_window = 0, bail_min_frame = 0, base_score = 0, flip_count = 0,
          flip_speed = 0, auto_tap_spin = 0;
  std::string name;
};

struct Config {
  int32_t stats[5] = {3, 7, 7, 4, 0};  // Ollie, Speed, Air, Balance, unused (effective stats)
  int32_t truck_bonus = 5;             // stat_bonus[4]: 1 tight, 3 medium, 5 loose
  bool auto_kick = true;
  int32_t run_timer = 7230;
  std::vector<uint8_t> anim_frames;    // frame count per animation (hawk.psx: [0]=12 [1]=12 [3]=31)
  std::vector<Trick> tricks;           // 66 tricks + terminator (empty: no tricks)
  std::vector<Trick> style_alt;        // the six per-style replacements for slots 6, 9 and 10
  int32_t style = 0;                   // skater record style id (stats[4])
  int32_t combo_id = 0;                // skater record: special-combo family
  uint16_t grind_scores[10] = {};
  bool special_active = false;         // set by the scorer each tick
  bool goofy = false;                  // the skater rides goofy: the retail 'mirror' flag starts cleared (our stance bit 1 starts set)
  bool safety_floor = true;            // out-of-world probe (needs geometry under the skater)
  bool extended_moveset = false;       // Manual / Nose Manual, Quarter-Pipe Revert, Get Off Board (default ON in SkateSession / viewer)
};

struct SkaterState {
  Vec3i pos, old_pos, prev_old_pos, safe_pos, vel, prev_vel, acc;
  Mat3 rot_mat, old_rot_mat;
  Vec3i front{0, 0, -4096}, right{-4096, 0, 0}, up{0, -4096, 0};
  uint32_t stance_flags = 0x01;
  State state = kInAir, old_state = kInAir;
  bool bailing = false;
  int32_t lean_angle = 0, pitch_delta = 0, tap_spin = 0, tally_angles = 0, last_neutral_lr_clock = 0;
  bool turning = false, sharp_turn = false;
  Vec3i turn_lock_vec;
  int32_t max_speed_cap = 0, kick_speed_cap = 0, kick_timer = 0;
  bool over_max_speed = false;
  bool crouched = false, jump_pending = false;
  int32_t jump_strength = 0, air_start_clock = 0, vert_lock_tick = 0, up_hold_start = 0, fall_line_align_timer = 0;
  bool air_armed_for_grind = false;
  bool on_vert_face = false;  // the last ground probe hit a face flagged vert ramp (flags2 & 0x20): an ollie released now vert-locks (spec 1a)
  Vec3s target_normal{0, -4096, 0}, smoothed_normal{0, -4096, 0}, poly_normal{0, -4096, 0};
  int32_t same_normal_ticks = 0, ground_snap_bonus = 0;
  Vec3i fall_line;
  uint8_t terrain_id = 0;
  // Grinding.
  bool on_rail_flag = false, rail_candidate_valid = false;
  int32_t rail_best_dist = 100;
  Vec3i rail_pos, rail_dir;
  int32_t rail_node = 0, rail_start_node = -1, prev_rail_start = -1, last_rail_start = -1;
  uint8_t rail_type = 0;
  int32_t rail_time = 0, balance = 0, balance_vel = 0, regrab_lockout = 0;
  bool balance_neutral_latch = false;
  uint8_t grind_style = 0;
  int32_t grind_yaw_offset = 0;
  // Push animation clock.
  int32_t anim_id = 0, anim_frame = 0 /*Q16.16*/, anim_speed = 0x10000, anim_target = 0;
  bool anim_finished = true, anim_was_finished = true;  // `was`: the flag as it stood before this tick's frame advance (grind handovers act one tick later)
  bool queued_spin_active = false;
  // Bail state machine (spec 3.5) and wallrides (spec 2).
  int32_t bail_substate = 0;
  bool blood_spawned = false, board_off = false;
  int32_t last_wallride_clock = -1000, grind_release_clock = -1000;
  bool wallride_ollie = false, spin_reset_pending = false;
  Vec3s wall_normal{0, 0, 0};
  // Tricks (spec 5): input history, the active trick and the body flip.
  int32_t grind_dir = 0, handplant_hold = 0, trick_lockout = 0, reentry = 0;
  bool no_spin = false, flip_axes_pending = false;
  int32_t dir_now = 0, dir_latest = 0, dir_latest_start = -1000, dir_prev = 0, dir_prev_start = -1000;  // ground and air direction taps (nollie, fastplant)
  bool air_trick_ready = false, doing_trick = false, trick_safe = false, no_spin_score = false;
  int32_t trick_id = -1;
  uint32_t trick_flags = 0;
  int32_t flip_count = 0, flip_angle = 0, flip_speed = 0, spin_delta = 0;
  int32_t cur_dir = 0, last_dir = 0, last_dir_tick = -1000, cur_dir_start = 0, last_btn = 0, last_btn_tick = -1000, prev_btn = 0;
  int32_t prev_dir = 0, prev_start = 0, prev_end = 0;
  // Extended moveset (Manual / Nose Manual, Quarter-Pipe Revert, Get Off Board).
  uint8_t manual_type = 0;             // 0 = none, 1 = Manual (Down->Up: nose up, tail down), 2 = Nose Manual (Up->Down: nose down, tail up)
  uint8_t manual_queue = 0;            // buffered manual type while airborne before flat landing
  int32_t manual_queue_clock = -1000;
  int32_t manual_vdir_now = 0, manual_vdir_latest = 0, manual_vdir_latest_clock = -1000;
  int32_t manual_entry_dir = 0;        // 1 = up, 2 = down
  int32_t manual_time = 0, manual_ticks = 0;
  int32_t revert_window_ticks = 0;     // post-QP-landing grace window for pressing Revert
  int32_t revert_timer = 0;            // active Revert combo-bridge timer
  int32_t revert_visual_yaw = 0;       // 2048 -> 0 brads smooth 180-degree powerslide visual spin
  int32_t revert_press_clock = -1000;
  bool revert_from_vert = false;
  int32_t dismount_cooldown = 0;
  bool walk_running = false;           // true while holding Ollie in kWalking
  bool walk_airborne = false;          // true while falling off a ledge in kWalking
};

class Skater {
 public:
  Skater();
  // Places the skater at a restart node (AdjustStartFacing applied to `raw_yaw`).
  void spawn(Vec3i pos_q12, int32_t raw_yaw);
  void tick(const Input& in, const World& w);
  void bail() { start_bail(); }  // public hook: the game starts bails from scripts and tests
  void set_extended_moveset(bool on);

  SkaterState s;
  Config cfg;
  Prng rng;
  std::vector<ScoreEvent> events;  // raised by physics, drained by the session
  std::vector<uint8_t> sounds;     // SoundKind values raised by physics, drained by the session
  int32_t dt_scale = 256, dt_scale_sq = 256, sim_clock = 0;
  int32_t logic_tick = 0;

  // Derived caps (functions of the Speed stat).
  int32_t speed_limit(int32_t k) const;
  void apply_stats();  // refresh max/kick speed caps from cfg.stats
  // Fills the three blank flip slots (6, 9, 10) from the style alternates. INFERRED mapping, ADR-039.
  void apply_style();

 private:
  const Input* in_ = nullptr;
  const World* w_ = nullptr;
  Input prev_in_;

  void extract_basis();
  void rebuild_rot_mat();
  void orient_to_normal();
  void reflect_heading_vel(Vec3i n, int32_t angle);
  void rotate_heading_vel(int32_t a, bool rotate_vel, int32_t vel_bias);
  void flip_to_velocity();
  void takeoff();
  void skate_off_ground();
  void integrate_pos();
  void transition(State st);
  void start_bail();
  void bail_perpendicular(Vec3i n, Vec3i inplane_v);
  void bail_leaning();
  void step_bail();
  void step_tricks();
  void track_directions();
  void start_handplant(const Trick* special = nullptr);
  const Trick* find_rail_special(int32_t* id) const;
  void step_handplant();
  void start_trick(int32_t dir, int32_t btn);
  void end_trick();
  void progress_trick();
  void step_wallride();
  bool try_wallride(const Hit& h);
  void exit_wallride_to_air(bool ollie);

  void anim_start(int32_t id, int32_t speed, int32_t to_frame, int32_t from_frame = 0);
  void advance_anim_frame();
  int32_t anim_frames_of(int32_t id) const;

  void step_steering();
  void step_push();
  void step_ollie();
  void step_braking();
  void safety_floor_check();
  void step_rail_attach();
  void start_grind();
  void step_grind_anim();
  void step_ground();
  void step_air();
  void step_rail();
  void step_dismount_toggle();
  void step_manual_input();
  void step_revert();
  void start_manual(uint8_t type);
  void start_revert(bool from_vert);
  void step_manual_balance();
  void step_walking();
  void rail_scan();
  bool probe(Vec3i a, Vec3i b, bool bullet, Hit* h) const;
};

}  // namespace thps::phys
