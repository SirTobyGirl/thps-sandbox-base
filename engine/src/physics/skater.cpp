#include "skater.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>

namespace thps::phys {
namespace {

int32_t wrap32(int64_t x) { return static_cast<int32_t>(static_cast<uint32_t>(static_cast<uint64_t>(x))); }
Vec3i widen_s(Vec3s v) { return {v.x, v.y, v.z}; }
Vec3s narrow(Vec3i v) { return {static_cast<int16_t>(v.x), static_cast<int16_t>(v.y), static_cast<int16_t>(v.z)}; }
Vec3i raw_mul(Vec3i v, int32_t k) { return {wrap32(int64_t(v.x) * k), wrap32(int64_t(v.y) * k), wrap32(int64_t(v.z) * k)}; }
Mat3 transpose(const Mat3& a) {
  Mat3 o;
  for (int r = 0; r < 3; ++r)
    for (int c = 0; c < 3; ++c) o.m[r][c] = a.m[c][r];
  return o;
}
Vec3i row(const Mat3& a, int r) { return {a.m[r][0], a.m[r][1], a.m[r][2]}; }
int32_t iabs(int32_t v) { return v < 0 ? -v : v; }

Vec3i rotate_y_q(Vec3i v, int32_t a) {  // spec: start-up facing helper
  int32_t s, c;
  sincos_lookup(a, &s, &c);
  return {((v.x >> 3) * c + (v.z >> 3) * s) >> 9, v.y, ((v.z >> 3) * c - (v.x >> 3) * s) >> 9};
}

}  // namespace

// ---------------------------------------------------------------------------------------------
// Rail graph helpers

void RailGraph::finish() {
  for (RailChain& c : chains) {
    int32_t n = c.start_node;
    bool first = true;
    int guard = 0;
    while (n >= 0 && n < static_cast<int32_t>(nodes.size()) && guard++ < 100000) {
      const Vec3i p = nodes[n].pos;
      if (first) {
        c.bbox_min = c.bbox_max = p;
        first = false;
      } else {
        c.bbox_min = {std::min(c.bbox_min.x, p.x), std::min(c.bbox_min.y, p.y), std::min(c.bbox_min.z, p.z)};
        c.bbox_max = {std::max(c.bbox_max.x, p.x), std::max(c.bbox_max.y, p.y), std::max(c.bbox_max.z, p.z)};
      }
      n = nodes[n].next;
    }
  }
}

int32_t RailGraph::prev_node(int32_t start, int32_t node) const {
  int32_t prev = -1, n = start;
  int guard = 0;
  while (n >= 0 && n < static_cast<int32_t>(nodes.size()) && guard++ < 100000) {
    if (n == node) return prev;
    prev = n;
    n = nodes[n].next;
  }
  return -1;
}

// ---------------------------------------------------------------------------------------------

Skater::Skater() {
  cfg.anim_frames = {12, 12, 29, 31};
  apply_stats();
}

int32_t Skater::speed_limit(int32_t k) const { return (((cfg.stats[1] + k) << 12) * 3 * 15) / 28; }

void Skater::apply_stats() {
  s.max_speed_cap = speed_limit(39);
  s.kick_speed_cap = speed_limit(17);
}

void Skater::apply_style() {
  if (cfg.tricks.size() < 11 || cfg.style_alt.size() < 6) return;
  // Retail copy rule (spec A1): style id -> which alternate goes into slots 9, 10 and 6.
  static const int map[5][3] = {{1, 2, 0}, {4, 5, 3}, {0, 2, 3}, {1, 5, 0}, {1, 5, 0}};
  if (cfg.style < 0 || cfg.style > 4) return;
  cfg.tricks[9] = cfg.style_alt[map[cfg.style][0]];
  cfg.tricks[10] = cfg.style_alt[map[cfg.style][1]];
  cfg.tricks[6] = cfg.style_alt[map[cfg.style][2]];
}

void Skater::spawn(Vec3i pos, int32_t raw_yaw) {
  const int32_t yaw = (raw_yaw + 0x800) & 0xFFF;
  s = SkaterState{};
  s.right = rotate_y_q({-4096, 0, 0}, yaw);
  s.up = {0, -4096, 0};
  s.front = rotate_y_q({0, 0, -4096}, yaw);
  s.rot_mat.set_col(0, s.right);
  s.rot_mat.set_col(1, s.up);
  s.rot_mat.set_col(2, s.front);
  s.old_rot_mat = s.rot_mat;
  s.pos = s.old_pos = s.prev_old_pos = s.safe_pos = pos;
  if (cfg.goofy) s.stance_flags |= 2;
  apply_stats();
}

void Skater::extract_basis() {
  s.right = s.rot_mat.col(0);
  s.up = s.rot_mat.col(1);
  s.front = s.rot_mat.col(2);
}

void Skater::rebuild_rot_mat() {
  s.rot_mat.set_col(0, s.right);
  s.rot_mat.set_col(1, s.up);
  s.rot_mat.set_col(2, s.front);
}

bool Skater::probe(Vec3i a, Vec3i b, bool bullet, Hit* h) const { return w_ && w_->col && w_->col->line(a, b, bullet, h); }

void Skater::integrate_pos() {
  for (int i = 0; i < 3; ++i)
    s.pos[i] += ((s.vel[i] * dt_scale) >> 8) + (((s.acc[i] * dt_scale_sq) >> 8) / 2);
}

void Skater::transition(State st) {
  if (st == kGround && s.state != kGround) {
    s.air_armed_for_grind = false;
    s.tally_angles = 0;
  }
  s.state = st;
}

void Skater::takeoff() {
  s.air_trick_ready = true;
  s.trick_lockout = 0;
  s.no_spin = false;
  s.no_spin_score = false;
  s.air_armed_for_grind = cfg.run_timer != 0;
  s.fall_line_align_timer = 15;
}

void Skater::skate_off_ground() {
  const bool from_ground = s.state == kGround || s.state == kManual;
  if (s.state == kManual) {
    s.manual_type = 0;
    s.balance = 0;
    s.balance_vel = 0;
  }
  s.state = kInAir;
  if (from_ground) {
    takeoff();
    s.tally_angles = 0;
    anim_start(14, 0x10000, std::max(0, anim_frames_of(14) - 1));  // air-neutral pose when rolling off an edge
  }
}

void Skater::set_extended_moveset(bool on) {
  cfg.extended_moveset = on;
  if (!on) {
    if (s.state == kManual || s.state == kWalking) {
      s.state = kGround;
      s.board_off = false;
      anim_start(0, 0x10000, std::max(0, anim_frames_of(0) - 1));
    }
    s.manual_type = 0;
    s.manual_queue = 0;
    s.manual_time = 0;
    s.manual_ticks = 0;
    s.balance = 0;
    s.balance_vel = 0;
    s.revert_window_ticks = 0;
    s.revert_timer = 0;
    s.revert_visual_yaw = 0;
    s.revert_from_vert = false;
    s.walk_running = false;
    s.walk_airborne = false;
  }
}

void Skater::start_bail() {
  if (s.bailing) return;
  s.bailing = true;
  s.on_rail_flag = false;
  s.jump_pending = false;
  s.crouched = false;
  s.jump_strength = 0;
  s.lean_angle = 0;
  s.tap_spin = 0;
  s.fall_line_align_timer = 0;
  s.doing_trick = false;
  s.trick_flags = 0;
  s.flip_count = 0;
  s.flip_angle = 0;
  s.flip_speed = 0;
  s.blood_spawned = false;
  s.board_off = true;
  s.manual_type = 0;
  s.manual_queue = 0;
  s.manual_time = 0;
  s.manual_ticks = 0;
  s.balance = 0;
  s.balance_vel = 0;
  s.revert_window_ticks = 0;
  s.revert_timer = 0;
  s.revert_visual_yaw = 0;
  s.revert_from_vert = false;
  s.walk_running = false;
  s.walk_airborne = false;
  s.state = kInAir;
  anim_start(54, 0x10000, 29);
  s.bail_substate = vec_speed(s.vel) > 0x2D000 ? 1 : 6;
}

// Sideways landing at speed (spec 3.4.1): the side wipe-out replaces the hard-fall animation.
void Skater::bail_perpendicular(Vec3i, Vec3i inplane_v) {
  start_bail();
  int32_t r_dot = vec_dot(inplane_v, s.right);
  if (s.stance_flags & 2) r_dot = -r_dot;
  if (r_dot <= 0) {
    anim_start(46, 0x10000, std::max(0, anim_frames_of(46) - 1));
    s.bail_substate = 5;
  }
}

// Tilted landing (spec 3.4.2): topples backwards.
void Skater::bail_leaning() {
  start_bail();
  anim_start(56, 0x10000, std::max(0, anim_frames_of(56) - 1));
  s.bail_substate = 9;
  const Vec3i old_front = s.front;
  s.front = -s.up;
  s.up = old_front;
  rebuild_rot_mat();
  s.vel = {-s.front.x * 10, 0, -s.front.z * 10};
}

// ---------------------------------------------------------------------------------------------
// Tricks (spec 5)

void Skater::start_trick(int32_t dir, int32_t btn) {
  const auto& table = cfg.tricks;
  const Trick* t = nullptr;
  int32_t id = -1;
  // Priority 1: a special, keyed by the skater's combo id, the previous direction tap, this direction and the button.
  if (cfg.special_active) {
    int32_t combo_dir = 0;
    if (s.prev_end - s.prev_start < 20 && s.last_dir_tick - s.prev_end < 30) combo_dir = s.prev_dir;
    if (combo_dir != 0) {
      const int32_t key = cfg.combo_id + (combo_dir << 8) + (dir << 4) + btn;
      for (size_t i = 32; i < table.size() && table[i].flags > 0; ++i)
        if ((table[i].flags & 0xFFFFF) == key) { id = static_cast<int32_t>(i); break; }
    }
  }
  if (id < 0) id = (btn & 1) ? 16 + dir : ((btn & 2) ? dir : -1);
  if (id < 0 || id >= static_cast<int32_t>(table.size()) || table[id].flags == -1) return;
  t = &table[id];
  if (t->anim_id == 78 || t->anim_speed == -1) return;
  s.doing_trick = true;
  s.trick_id = id;
  s.trick_safe = false;
  const bool grab = id >= 16 && id < 32;
  const bool hold = grab || (id >= 32 && t->hold_frame != 0 && !(t->flags & 0x800000));
  s.trick_flags = (grab ? 0x4000u : 0x2000u) | (hold ? 0x40000000u : 0x80000000u);
  anim_start(t->anim_id, t->anim_speed, std::max(0, anim_frames_of(t->anim_id) - 1));
  s.no_spin_score = (t->flags & 0x200000) != 0;
  if (t->flags & 0x100000) {
    s.no_spin = true;
    s.tap_spin = 0;
  }
  if (t->flags & 0x400000) s.flip_axes_pending = true;
  s.reentry = 3;  // both buttons must be released for 3 ticks before the next trick (spec A4)
  if (t->flip_count > 0) {
    s.flip_count = t->flip_count;
    s.flip_speed = t->flip_speed;
    s.flip_angle = (s.flip_speed * dt_scale) >> 8;
  }
  if (t->auto_tap_spin != 0 && !s.no_spin) s.tap_spin = t->auto_tap_spin;
}

void Skater::end_trick() {
  if (!s.doing_trick) return;
  if (s.trick_id >= 0 && s.trick_id < static_cast<int32_t>(cfg.tricks.size()) && (cfg.tricks[s.trick_id].flags & 0x1000000)) s.stance_flags ^= 2;
  if (s.flip_axes_pending) {  // a half turn about the up axis at the next animation transition
    s.flip_axes_pending = false;
    s.front = -s.front;
    s.right = -s.right;
    rebuild_rot_mat();
  }
  s.doing_trick = false;
  s.trick_flags = 0;
  anim_start(14, 0x10000, std::max(0, anim_frames_of(14) - 1));
}

// Safe window, base score, hold bonus and release of the active trick (spec 5.4).
void Skater::progress_trick() {
  const Trick& t = cfg.tricks[s.trick_id];
  const int32_t frame = s.anim_frame >> 16, last = std::max(0, anim_frames_of(t.anim_id) - 1);
  const Input& in = *in_;
  const uint32_t mode = s.trick_flags & 0xE0000000u;
  if (mode == 0x80000000u) {  // one-shot flip: safe near the end
    if (!s.trick_safe && frame >= last - t.safe_end_window && frame >= t.bail_min_frame) {
      s.trick_safe = true;
      events.push_back({ScoreEvent::Award, s.trick_id, t.base_score});
    }
    if (s.anim_finished) end_trick();
  } else if (mode == 0x40000000u) {  // grab: runs to its hold point, holds while the button is down, then unwinds
    const int32_t hold_at = t.hold_frame != 0 ? t.hold_frame : last;
    if (!s.trick_safe && frame >= hold_at) {
      s.trick_safe = true;
      s.anim_speed = 0;  // hold the pose
      s.trick_flags |= 0x0800;
      events.push_back({ScoreEvent::Award, s.trick_id, t.base_score});
    }
    if (s.trick_safe && (s.trick_flags & 0x0800) && !(t.flags & 0x4000000)) events.push_back({ScoreEvent::Hold, s.trick_id, t.base_score});
    const bool held = (in.grab || in.flip);
    if (!held && s.trick_safe) {  // let go: play back to frame 0
      s.trick_flags = (s.trick_flags & ~0xE0000800u) | 0x20000000u;
      s.anim_speed = -0x10000;
      s.anim_finished = false;
    }
    if (!held && !s.trick_safe) s.trick_flags = (s.trick_flags & ~0xE0000000u) | 0x80000000u;  // too early: finish as a one-shot
    if (s.anim_finished) end_trick();
  } else if (mode == 0x20000000u) {
    if (s.anim_finished) end_trick();
  }
}

// Direction taps with their start ticks (Up + Ollie is a nollie, Up Up + Ollie a fastplant, spec 3.1).
void Skater::track_directions() {
  const Input& in = *in_;
  const int32_t dir = (in.up || in.analog_y < -40 ? 1 : 0) | (in.down || in.analog_y > 40 ? 2 : 0) | (in.left || in.analog_x < -40 ? 4 : 0) |
                      (in.right || in.analog_x > 40 ? 8 : 0);
  if (dir != s.dir_now) {
    s.dir_now = dir;
    if (dir != 0) {
      s.dir_prev = s.dir_latest;
      s.dir_prev_start = s.dir_latest_start;
      s.dir_latest = dir;
      s.dir_latest_start = sim_clock;
    }
  }
}

// Two direction taps (the second within 35, the first within 45 clock units) with Grind held and an
// active special select a rail or lip special, keyed with button code 3 (spec A2).
const Trick* Skater::find_rail_special(int32_t* id) const {
  if (!cfg.special_active || s.dir_now == 0 || s.dir_prev == 0) return nullptr;
  if (!(sim_clock - s.dir_latest_start < 35 && sim_clock - s.dir_prev_start < 45)) return nullptr;
  const int32_t key = cfg.combo_id + (s.dir_prev << 8) + (s.dir_latest << 4) + 3;
  for (size_t i = 32; i < cfg.tricks.size() && cfg.tricks[i].flags > 0; ++i)
    if ((cfg.tricks[i].flags & 0xFFFFF) == key) {
      *id = static_cast<int32_t>(i);
      return &cfg.tricks[i];
    }
  return nullptr;
}

void Skater::start_handplant(const Trick* special) {
  takeoff();
  if (special) {
    events.push_back({ScoreEvent::Award, static_cast<int32_t>(special - cfg.tricks.data()), special->base_score});
    anim_start(special->anim_id, special->anim_speed, std::max(0, anim_frames_of(special->anim_id) - 1));
  } else {
    events.push_back({ScoreEvent::Award, 79, 1000});
    anim_start(34, 0x10000, std::max(0, anim_frames_of(34) - 1), 8);
  }
  s.trick_flags |= 0x4800;
  s.pos = s.rail_pos - Vec3i{0, 30 << 12, 0};
  s.vel.x = s.vel.z = 0;
  s.vel.y = -s.vel.y;
  s.handplant_hold = 0;
  s.rail_candidate_valid = false;
  s.state = kHandplant;
}

// Handplant: the skater hangs on the lip, holding (ping-pong frames 20..22) while Grind is down for a
// bonus each tick; held too long is a bail, otherwise he drops back in (spec 4.2).
void Skater::step_handplant() {
  const Input& in = *in_;
  const int32_t frame = s.anim_frame >> 16;
  if (s.anim_id < 62 && frame >= 20 && frame <= 24 && in.grind) {
    if (frame >= 22) s.anim_frame = 20 << 16;
    events.push_back({ScoreEvent::HoldRaw, 79, 20});
    ++s.handplant_hold;
  }
  if (s.handplant_hold >= 21) {
    start_bail();
    anim_start(56, 0x10000, std::max(0, anim_frames_of(56) - 1));
    s.bail_substate = 9;
    const Vec3i old_front = s.front;
    s.front = -s.up;
    s.up = old_front;
    rebuild_rot_mat();
    s.vel = {};
    s.state = kInAir;
    return;
  }
  if (s.anim_finished || (s.anim_id < 62 && frame >= 31)) {
    s.vel.y = (40 - s.handplant_hold * 3) << 12;
    s.pos = s.pos + raw_mul(s.up, 30);
    s.trick_flags = 0;
    s.state = kGround;
  }
}

void Skater::step_tricks() {
  const bool air = s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock;
  const Input& in = *in_;
  // Body flip rotates every tick (a trick lockout while the angle is non-zero).
  if (s.flip_count > 0) {
    const int32_t old = s.flip_angle;
    s.flip_angle += (s.flip_speed * dt_scale) >> 8;
    if ((s.flip_angle ^ old) & 0x1000) {
      if (--s.flip_count == 0) {
        s.flip_angle = 0;
        s.flip_speed = 0;
      }
    }
  }
  if (!air && s.state != kWallride) {  // on the ground nothing of the air trick survives
    s.doing_trick = false;
    s.trick_flags = 0;
    s.air_trick_ready = false;
    s.cur_dir = 0;
    s.prev_btn = 0;
  }
  if (air && !s.bailing && !s.doing_trick && s.anim_finished && s.anim_id != 14)  // takeoff animation done: air-neutral
    anim_start(14, 0x10000, std::max(0, anim_frames_of(14) - 1));
  if (cfg.tricks.empty() || !air || s.bailing || !s.air_trick_ready) return;
  if (s.trick_lockout != 0) {
    --s.trick_lockout;
    return;
  }
  int32_t dir = (in.up || in.analog_y < -40 ? 1 : 0) | (in.down || in.analog_y > 40 ? 2 : 0) | (in.left || in.analog_x < -40 ? 4 : 0) |
                (in.right || in.analog_x > 40 ? 8 : 0);
  const int32_t btn = (in.grab ? 1 : 0) | (in.flip ? 2 : 0);
  bool dir_event = false;
  if (dir != s.cur_dir) {
    if (s.cur_dir != 0) {  // a direction tap just ended: remember it for special combos
      s.prev_dir = s.cur_dir;
      s.prev_start = s.cur_dir_start;
      s.prev_end = sim_clock;
    }
    s.cur_dir = dir;
    if (dir != 0) {
      s.cur_dir_start = sim_clock;
      s.last_dir = dir;
      s.last_dir_tick = sim_clock;
      dir_event = true;
    }
  } else if (dir != 0) {
    s.last_dir_tick = sim_clock;
  }
  const bool btn_event = (btn & ~s.prev_btn) != 0 && s.reentry == 0;
  s.prev_btn = btn;
  if (btn == 0 && s.reentry > 0) {  // buttons up: count down and wipe the buffered pair
    --s.reentry;
    s.last_btn = 0;
    s.last_btn_tick = -1000;
    s.last_dir_tick = -1000;
  }
  if (btn != 0) {
    s.last_btn = btn;
    s.last_btn_tick = sim_clock;
  }
  if (s.doing_trick) {
    progress_trick();
    return;
  }
  if (s.flip_angle != 0 || s.reentry != 0 || !(btn_event || dir_event)) return;
  const int32_t use_btn = btn != 0 ? btn : (sim_clock - s.last_btn_tick <= 20 ? s.last_btn : 0);
  const int32_t use_dir = dir != 0 ? dir : (sim_clock - s.last_dir_tick <= 20 ? s.last_dir : 0);
  if (use_btn != 0 && use_dir != 0) start_trick(use_dir, use_btn);
}

void Skater::step_bail() {
  const int32_t frame = s.anim_frame >> 16;
  const bool ground = s.state == kGround || s.state == kStopped;
  auto decay = [&](int sh) {
    for (int i = 0; i < 3; ++i) s.vel[i] -= s.vel[i] >> sh;
  };
  const int32_t last54 = std::max(0, anim_frames_of(54) - 1);
  switch (s.bail_substate) {
    case 1:
    case 6:
      if (frame >= 15 && !s.blood_spawned) {
        decay(2);
        s.blood_spawned = true;
      }
      if (frame >= 16) decay(5);
      if (s.anim_finished && ground) {
        if (s.bail_substate == 1) {
          s.bail_substate = s.anim_id == 46 ? 4 : 2;
        } else {
          anim_start(55, 0x10000, std::max(0, anim_frames_of(55) - 1));
          s.bail_substate = 7;
        }
      }
      if (s.bail_substate == 2) {  // slide: the rest of the fall animation
        anim_start(54, 0x10000, last54, 30);
        s.bail_substate = 3;
      }
      break;
    case 3:
      if (frame >= 51) decay(2);
      if (s.anim_finished) s.bail_substate = 4;
      break;
    case 5:
      if (frame >= 26) decay(2);
      if (s.anim_finished && ground) s.bail_substate = 4;
      break;
    case 7:
      if (ground) s.vel = {};
      if (s.anim_finished && ground) {
        anim_start(54, 0x10000, last54, 99);
        s.bail_substate = 4;
      }
      break;
    case 8:
      if (frame < 18) {
        s.acc.y = 0;
        decay(4);
      }
      if (s.anim_finished && ground) {
        anim_start(54, 0x10000, last54, 76);
        s.bail_substate = 4;
      }
      break;
    case 9:
      if (frame >= 29) decay(2);
      if (s.anim_finished && ground) {
        anim_start(46, 0x10000, std::max(0, anim_frames_of(46) - 1), 36);
        s.bail_substate = 4;
      }
      break;
    case 4:
      if (ground) s.vel = {};
      if (s.anim_id == 54 && frame >= 112) s.board_off = false;
      if (s.anim_finished && ground) {
        s.bailing = false;
        s.board_off = false;
        s.bail_substate = 0;
        s.kick_timer = 4;
        s.vel = {};
        anim_start(0, 0x10000, std::max(0, anim_frames_of(0) - 1));
      }
      break;
    default: break;
  }
}

// ---------------------------------------------------------------------------------------------
// Orientation

void Skater::orient_to_normal() {
  if (s.same_normal_ticks >= 25) return;
  Vec3i n;
  if (s.same_normal_ticks == 24) {
    n = widen_s(s.target_normal);
  } else {
    const Vec3i sm = widen_s(s.smoothed_normal), tg = widen_s(s.target_normal);
    const Vec3i d = tg - sm;
    n = sm + Vec3i{d.x >> 2, d.y >> 2, d.z >> 2};
  }
  n = normalise_vec(n);
  const Vec3i x1 = normalise_vec(gte_cross(s.front, n, 12));
  const Vec3i z1 = gte_cross(n, x1, 12);
  s.right = x1;
  s.up = n;
  s.front = z1;
  rebuild_rot_mat();
  s.smoothed_normal = narrow(n);
}

void Skater::rotate_heading_vel(int32_t a, bool rotate_vel, int32_t vel_bias) {
  if (a == 0 || s.bailing || !(s.turn_lock_vec == Vec3i{})) return;
  s.rot_mat = mul_matrix(s.rot_mat, rot_matrix_yxz(0, a & 4095, 0));
  extract_basis();
  if (rotate_vel) {
    const int32_t l0 = vec_speed(s.vel);
    const Mat3 m2 = mul_matrix(transpose(s.old_rot_mat), rot_matrix_yxz(0, (a - vel_bias) & 4095, 0));
    const Mat3 m3 = mul_matrix(s.old_rot_mat, m2);
    s.vel = {vec_dot(row(m3, 0), s.vel), vec_dot(row(m3, 1), s.vel), vec_dot(row(m3, 2), s.vel)};
    const int32_t l1 = vec_speed(s.vel);
    s.vel = {sdiv(wrap32(int64_t(s.vel.x) * (l0 >> 8)), l1 >> 8), sdiv(wrap32(int64_t(s.vel.y) * (l0 >> 8)), l1 >> 8),
             sdiv(wrap32(int64_t(s.vel.z) * (l0 >> 8)), l1 >> 8)};
  }
}

void Skater::reflect_heading_vel(Vec3i n, int32_t angle) {
  if (angle == 0) angle = 25;
  const int32_t d = vec_dot(s.vel, n);
  if (d < 0) {
    for (int i = 0; i < 3; ++i) s.vel[i] -= fix_mul(n[i], d);
    for (int i = 0; i < 3; ++i) s.vel[i] += fix_mul(n[i], 205);
  }
  const Vec3i neg_n = -n;
  const int32_t df = vec_dot(s.front, neg_n);
  if (df < 0) {
    int32_t sn = fast_sqrt(0x1000000 - df * df);
    const int32_t cs = df;
    const int32_t dr = vec_dot(s.right, neg_n);
    if (dr < 0) sn = -sn;  // spec text negates for dr > 0; its own worked numbers need the opposite (ADR-018)
    Mat3 ry;
    ry.m[0][0] = static_cast<int16_t>(cs); ry.m[0][1] = 0; ry.m[0][2] = static_cast<int16_t>(sn);
    ry.m[1][0] = 0; ry.m[1][1] = 4096; ry.m[1][2] = 0;
    ry.m[2][0] = static_cast<int16_t>(-sn); ry.m[2][1] = 0; ry.m[2][2] = static_cast<int16_t>(cs);
    s.rot_mat = mul_matrix(s.rot_mat, ry);
    const int32_t rot_y = (dr > 0 ? angle - 1024 : 1024 - angle) & 4095;
    s.rot_mat = mul_matrix(s.rot_mat, rot_matrix_yxz(0, rot_y, 0));
    extract_basis();
    Vec3i f = normalise_vec(s.rot_mat.col(2));
    const Vec3i u = normalise_vec(s.rot_mat.col(1));
    const Vec3i r = normalise_vec(gte_cross(f, u, 12));
    f = gte_cross(u, r, 12);
    s.front = f;
    s.up = u;
    s.right = r;
    rebuild_rot_mat();
  }
}

void Skater::flip_to_velocity() {
  if (vec_dot(s.front, s.vel) > 20480) {
    s.front = -s.front;
    s.right = -s.right;
    s.stance_flags ^= 0x02;
    rebuild_rot_mat();
  }
}

// ---------------------------------------------------------------------------------------------
// Push animation clock

int32_t Skater::anim_frames_of(int32_t id) const {
  return id >= 0 && id < static_cast<int32_t>(cfg.anim_frames.size()) ? cfg.anim_frames[id] : 12;
}

void Skater::anim_start(int32_t id, int32_t speed, int32_t to_frame, int32_t from_frame) {
  s.anim_id = id;
  s.anim_speed = speed;
  s.anim_frame = from_frame << 16;
  s.anim_target = to_frame;
  s.anim_finished = false;
  s.anim_was_finished = false;
}

void Skater::advance_anim_frame() {
  if (s.anim_finished) return;
  s.anim_frame += (s.anim_speed * dt_scale) >> 8;
  if (s.anim_speed < 0) {  // playing backwards (a grab letting go)
    if (s.anim_frame <= 0) {
      s.anim_frame = 0;
      s.anim_finished = true;
    }
    return;
  }
  if (s.anim_frame >= ((s.anim_target + 1) << 16)) {
    s.anim_frame = s.anim_target << 16;
    s.anim_finished = true;
  }
}

// ---------------------------------------------------------------------------------------------
// Per-tick steps

void Skater::step_steering() {
  const Input& in = *in_;
  s.turning = false;
  s.sharp_turn = false;
  s.pitch_delta = 0;
  const bool left = in.left, right = in.right;
  if (!left && !right) s.last_neutral_lr_clock = sim_clock;
  if (s.state == kGround || s.state == kManual) {
    int32_t rate = 30720;
    if (cfg.truck_bonus == 1) rate = 10240;
    else if (cfg.truck_bonus == 3) rate = 15872;
    int32_t delta = (dt_scale * rate) >> 8;
    int32_t max_lean = 0x2D000;
    if (s.state == kGround && (in.down || in.analog_y >= 31)) {
      s.sharp_turn = true;
      delta *= 2;
      max_lean = 0x5A000;
    }
    if (left) {
      s.lean_angle = std::max(s.lean_angle - delta, -max_lean);
      s.turning = true;
    } else if (right) {
      s.lean_angle = std::min(s.lean_angle + delta, max_lean);
      s.turning = true;
    } else if (in.analog_x != 0) {
      const int32_t target = std::clamp(in.analog_x * max_lean / 128, -max_lean, max_lean);
      const int32_t diff = iabs(target - s.lean_angle);
      const int32_t step = delta + delta * (diff >> 12) / ((max_lean >> 12) / 2);
      if (s.lean_angle < target) s.lean_angle = std::min(s.lean_angle + step, target);
      else s.lean_angle = std::max(s.lean_angle - step, target);
      s.turning = true;
    } else {
      s.lean_angle -= s.sharp_turn ? (s.lean_angle >> 1) : (s.lean_angle >> 2);
      if (((s.lean_angle + 2048) >> 12) == 0) s.lean_angle = 0;
    }
    return;
  }
  if (s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock) {
    // Air spin. Queue spins (L2/R2) rotate heading by 150/tick until 180 degrees have been turned.
    if (in.queue_spin_l) s.tap_spin -= 1;
    if (in.queue_spin_r) s.tap_spin += 1;
    int32_t delta = 0, max_lean = 0xA0000;
    bool steer_l = false, steer_r = false;
    if (in.hold_spin_l || in.hold_spin_r) {
      delta = (dt_scale * 0x64000) >> 8;
      steer_l = in.hold_spin_l;
      steer_r = in.hold_spin_r;
    } else if ((left || right) && sim_clock - s.last_neutral_lr_clock >= 8) {
      delta = (dt_scale * 0xA000) >> 8;
      steer_l = left;
      steer_r = right;
    }
    if (steer_l) {
      s.lean_angle = std::max(s.lean_angle - delta, -max_lean);
      s.turning = true;
    } else if (steer_r) {
      s.lean_angle = std::min(s.lean_angle + delta, max_lean);
      s.turning = true;
    } else {
      s.lean_angle -= s.lean_angle >> 2;
      if (((s.lean_angle + 2048) >> 12) == 0) s.lean_angle = 0;
    }
    if (s.state == kInAir && !in.flip && !in.grab) {
      if (in.up || in.analog_y < -40) s.pitch_delta = -((20 * dt_scale) >> 8);
      else if (in.down || in.analog_y > 40) s.pitch_delta = (20 * dt_scale) >> 8;
    }
  }
}

void Skater::step_push() {
  if (s.state != kGround) return;
  const Input& in = *in_;
  if (s.anim_finished) {
    if (s.anim_id == 1) anim_start(3, 0x14000, anim_frames_of(3) - 1);
    else if (s.anim_id == 3) anim_start(0, 0x10000, anim_frames_of(0) - 1);
  }
  if (s.kick_timer > 0) --s.kick_timer;
  const int32_t spd = vec_speed(s.vel);
  const Vec3i vplane = project_plane(s.vel, widen_s(s.poly_normal));
  const int32_t slope_dot = vec_dot(s.fall_line, vplane);
  const int32_t af = s.anim_frame >> 16;
  auto idle_anim = [&] { return s.anim_id == 0 || s.anim_id == 5 || s.anim_id == 6 || s.anim_id == 7; };
  if ((in.flip || cfg.auto_kick) && !(s.sharp_turn && s.turning)) {
    if (s.kick_timer == 0) {
      if ((slope_dot >= -1228 && spd > s.kick_speed_cap / 2) || s.crouched) {
        s.kick_timer = 20;
      } else if (idle_anim()) {
        s.kick_speed_cap = speed_limit(17);
        s.kick_timer = 20;
        anim_start(1, 0x14000, anim_frames_of(1) - 1);
      }
    }
    if (s.anim_id == 3 && static_cast<uint16_t>(af - 11) < 5 && spd < s.kick_speed_cap) {
      s.acc = raw_mul(-s.front, in.flip ? 8 : 4);
    } else if (s.anim_id != 3 && static_cast<uint32_t>(s.kick_timer - 11) < 5 && spd < s.kick_speed_cap) {
      s.acc = raw_mul(-s.front, 4);
    }
    if (cfg.auto_kick) return;
  }
  if (!cfg.auto_kick) {
    if (in.flip && slope_dot >= -1228 && !s.crouched && idle_anim()) {
      s.kick_speed_cap = speed_limit(22);
      s.kick_timer = 20;
      anim_start(1, 0x14000, anim_frames_of(1) - 1);
    }
    if (s.anim_id == 3 && static_cast<uint16_t>(af - 11) < 5 && spd < s.kick_speed_cap) s.acc = raw_mul(-s.front, in.flip ? 8 : 4);
  }
}

void Skater::step_ollie() {
  const Input& in = *in_;
  const int32_t max_charge = 15 - (cfg.stats[0] + cfg.stats[2]) / 2;
  const bool airborne = s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock;
  if (in.ollie) {
    if (s.state == kGround || s.state == kOnRail || s.state == kWallride || s.state == kManual) {
      if (s.state == kGround && !s.crouched && !s.bailing) anim_start(8, 0x10000, 26);  // crouch, loops from frame 19
      else if (s.state == kGround && s.anim_id == 8 && s.anim_finished) anim_start(8, 0x10000, 26, 19);
      s.jump_strength = std::min(s.jump_strength + 1, max_charge);
      s.jump_pending = true;
      s.crouched = true;
    } else if (airborne && sim_clock - s.air_start_clock > 20) {
      s.jump_pending = false;
      s.jump_strength = 0;
    }
    return;
  }
  s.crouched = false;
  if (s.state == kWallride) return;  // the wallride step handles the release
  if (airborne && s.jump_pending && sim_clock - s.air_start_clock > 20) {
    s.jump_pending = false;
    s.jump_strength = 0;
  }
  if (!s.jump_pending) return;
  const int32_t sv = iabs(s.up.y) >= 2500 ? cfg.stats[0] : cfg.stats[2];
  const int32_t base = (32 - (10 - sv) / 2) << 10;
  const int32_t span = ((32 - (10 - sv) / 2) + ((10 - sv) / 3 - 18)) << 10;
  const int32_t boost = -(((s.jump_strength * span) / max_charge + base) * 3);
  const bool from_vert = iabs(s.up.y) < 2500;  // steep: the pop uses the air stat and the nollie animation is skipped (spec 1a / 1c.2)
  // Released on a face flagged vert ramp (the curved transition under the lip): the skater vert-locks and keeps following the ramp up to the air
  // wall (spec 1a, state 3). The slope alone (`from_vert`) decided this before, so an ollie on the lower, gentler part of the curve left the ramp
  // as a plain jump, flew through the invisible wall and landed on top (ADR-096).
  const bool vert_lock = s.on_vert_face;
  if (s.state == kOnRail) {
    sounds.push_back(s.rail_type == 1 && s.grind_style == 0 ? 1 : 0);  // SoundKind::OllieOffMetalRail / Ollie
    s.regrab_lockout = 5;
    s.on_rail_flag = false;
    s.last_rail_start = s.rail_start_node;
    const int32_t sp = vec_dot(s.vel, s.rail_dir);
    s.vel = {fix_mul(s.rail_dir.x, sp), fix_mul(s.rail_dir.y, sp), fix_mul(s.rail_dir.z, sp)};
    if (in.left || in.analog_x < -40) rotate_heading_vel(-200, true, 0);
    else if (in.right || in.analog_x > 40) rotate_heading_vel(200, true, 0);
  }
  if (s.state != kOnRail) sounds.push_back(0);  // SoundKind::Ollie
  s.vel.y += boost;
  s.jump_pending = false;
  s.jump_strength = 0;
  bool nollie_anim = false;
  if (s.state == kGround && !from_vert && s.trick_flags == 0 && s.dir_latest == 1 && sim_clock - s.dir_latest_start < 20) {
    if (s.dir_prev == 1 && sim_clock - s.dir_prev_start < 35) {  // Up, Up + Ollie
      events.push_back({ScoreEvent::Award, 65, 250});
      s.vel.y -= 0x5000;
      anim_start(45, 0x10000, std::max(0, anim_frames_of(45) - 1), 16);
    } else {  // Up + Ollie
      events.push_back({ScoreEvent::Award, 75, 200});
      anim_start(13, 0x10000, std::max(0, anim_frames_of(13) - 1));
    }
    nollie_anim = true;
  }
  if (!nollie_anim && (s.state == kGround || s.state == kOnRail || s.state == kManual)) anim_start(4, 0x10000, std::max(0, anim_frames_of(4) - 1));  // the ollie (off a rail or manual too)
  if (s.state == kManual) {
    s.manual_type = 0;
    s.balance = 0;
    s.balance_vel = 0;
  }
  if (s.revert_timer > 0 || s.revert_window_ticks > 0) {
    s.revert_timer = 0;
    s.revert_window_ticks = 0;
    s.revert_visual_yaw = 0;
  }
  if (s.state == kOnInvisible) {
    // Released while riding the air wall (within 20 vblanks of reaching it): the ollie plays and the skater stays on the
    // wall (retail demoa frames 173-187: state 2 with the ollie clip). Dropping into free air here left the wall.
    anim_start(4, 0x10000, std::max(0, anim_frames_of(4) - 1));
    return;
  }
  if (vert_lock && (s.state == kGround || s.state == kManual)) {
    s.vert_lock_tick = sim_clock;
    s.state = kInAirVertLock;
  } else {
    s.state = kInAir;
  }
  takeoff();
}

void Skater::step_braking() {
  const Input& in = *in_;
  const bool down_only = (in.down && !in.left && !in.right) || (in.analog_y > 0 && in.analog_x == 0);
  if (s.state == kStopped && !down_only) {
    s.state = kGround;
    return;
  }
  if (s.state == kGround && down_only && !s.bailing) {
    const int32_t up_y = std::max(-s.poly_normal.y, 768);
    const int32_t brake = std::max(((4096 - up_y) * 6144) / 208, 0xA000);
    if (vec_speed(s.vel) > brake) {
      if (in.analog_y > 0) {
        const int32_t b = in.analog_y >> 4;
        for (int i = 0; i < 3; ++i) s.vel[i] -= (((s.vel[i] * b) / 128) * dt_scale) >> 8;
      } else if (in.down) {
        for (int i = 0; i < 3; ++i) s.vel[i] -= ((s.vel[i] >> 4) * dt_scale) >> 8;
      }
    } else if (brake <= 0xA000) {
      s.state = kStopped;
      s.vel = {};
    }
    s.kick_timer = 2;
  }
}

void Skater::safety_floor_check() {
  if (s.on_rail_flag) return;
  if (cfg.safety_floor && w_ && w_->col) {
    Hit h;
    if (!probe(s.pos, s.pos + Vec3i{0, 0x1F40000, 0}, false, &h)) {
      const Vec3i from{s.pos.x, s.pos.y - 300 * 4096, s.pos.z};
      if (probe(from, from + Vec3i{0, 400 * 4096, 0}, false, &h)) {
        s.pos.y = h.point.y - 30 * 4096;
      } else {
        s.pos = s.safe_pos;
        s.vel.x = -s.vel.z / 2;
        s.vel.z = s.vel.x / 2;
      }
    }
  }
  s.safe_pos = s.pos;
}

// ---------------------------------------------------------------------------------------------
// Ground

void Skater::step_ground() {
  const Input& in = *in_;
  const bool on_inv = s.state == kOnInvisible;
  const bool is_manual = s.state == kManual;
  integrate_pos();

  // 1. Forward motion sweep from old_pos to pos (min length 30 units, 100 when bailing).
  {
    const Vec3i mv = s.pos - s.old_pos;
    const int32_t spd = vec_speed(mv);
    const int32_t min_units = s.bailing ? 100 : 30;
    Vec3i end = s.pos;
    if (spd < (min_units << 12)) {
      const int32_t d = std::max(spd, 2048);
      end = s.old_pos + Vec3i{(mv.x * min_units / d) << 12, (mv.y * min_units / d) << 12, (mv.z * min_units / d) << 12};
    }
    Hit h;
    if (probe(s.old_pos, end, false, &h)) {
      const Vec3i n = h.normal;
      const int32_t dn_up = vec_dot(n, s.up);
      const int32_t dn_front = vec_dot(n, s.front);
      const bool skate = h.skateable(), wall = h.wallride(), air = h.air();
      if (!skate && !wall && !air) {
        s.pos = s.old_pos;
        reflect_heading_vel(n, dn_front > 2896 ? 200 : 0);
        return;
      } else if ((skate || wall) && dn_up > -2048 && dn_up < 2048) {
        if (-n.y > iabs(n.x) && -n.y > iabs(n.z)) {
          s.pos = h.point + raw_mul(n, 30);
          s.target_normal = narrow(n);
          s.same_normal_ticks = 0;
          orient_to_normal();
          if (!is_manual) s.state = kGround;
        } else {
          s.pos = s.old_pos;
          reflect_heading_vel(n, (vec_len_units(s.vel) >= 7 && dn_front > 2896) ? 200 : 0);
          return;
        }
      } else if (iabs(dn_up) >= 2048 && h.dist <= (spd >> 12)) {
        s.pos = h.point + raw_mul(n, 30);
        s.target_normal = narrow(n);
        s.same_normal_ticks = 0;
        orient_to_normal();
      }
    }
  }

  // 2-3. Lateral side probes.
  {
    const Vec3i pre = s.pos;
    int hits = 0;
    for (int side : {-1, 1}) {
      const int32_t len = s.bailing ? 70 : 10;
      const Vec3i st = s.pos + raw_mul(s.up, 30);
      const Vec3i en = st + raw_mul(s.right, side * len);
      Hit h;
      if (probe(st, en, false, &h) && static_cast<uint32_t>(vec_dot(h.normal, s.up) + 1023) < 2047) {
        s.pos = s.old_pos;
        reflect_heading_vel(h.normal, 0);
        const Vec3i out = s.pos + raw_mul(h.normal, 10);
        Hit h2;
        if (!probe(s.pos, out, false, &h2)) s.pos = out;
        ++hits;
      }
    }
    if (hits == 2) s.pos = pre;
  }

  // 4. Downward floor probe (stick to the surface).
  Hit fh;
  const Vec3i st = s.pos + raw_mul(s.up, 70);
  const Vec3i en = st - raw_mul(s.up, 256);
  const bool hit = probe(st, en, false, &fh);
  const int32_t check = on_inv ? 160 : 116 + s.ground_snap_bonus;
  if (!hit || fh.dist > check || !(fh.skateable() || fh.wallride() || fh.air())) {
    skate_off_ground();
    return;
  }
  const Vec3i hn = fh.normal;
  s.on_vert_face = (fh.flags2 & 0x0020) != 0;
  if (fh.air()) {
    const bool invisible_face = (fh.flags & 0x80) != 0;
    const int32_t spd = vec_speed(s.vel);
    if (s.state == kGround && invisible_face && s.up_hold_start != 0 && sim_clock - s.up_hold_start >= 5 && !s.bailing) {
      s.vel.x -= fix_mul(hn.x, spd / 4);
      s.vel.z -= fix_mul(hn.z, spd / 4);
      s.vel.y /= 2;
      takeoff();
      s.state = kInAir;
      s.acc = s.acc + Vec3i{0, 6500, 0};  // the transition tick still gets the ground gravity (vert spec 1b step 7)
      anim_start(14, 0x10000, std::max(0, anim_frames_of(14) - 1));
      return;
    }
    if (s.state == kGround || s.state == kManual) {
      if (s.state == kManual) {
        s.manual_type = 0;
        s.balance = 0;
        s.balance_vel = 0;
      }
      takeoff();
      s.state = kOnInvisible;
      s.ground_snap_bonus = 20;
    }
  } else if (s.state == kOnInvisible) {
    // Landing back on the transition (vert spec 1d): the sideways-landing bail runs on every landing, and the landing
    // animation starts (crouched: 25 from frame 3, standing: 5).
    transition(kGround);
    if (!s.bailing) {
      const Vec3i v_in = project_plane(s.vel, hn);
      const int32_t sp = vec_speed(v_in);
      if (sp > 0x1E000 && iabs(sdiv(vec_dot(v_in, s.front) << 6, sp >> 6)) < 1638) {
        bail_perpendicular(hn, v_in);
        return;
      }
      if (s.doing_trick || s.flip_count != 0) {  // an unfinished trick or a half-turned body flip is a bail (spec 3.4.3)
        const Input& inp = *in_;
        bool bad = ((s.trick_flags & 0x2000) && inp.flip) || ((s.trick_flags & 0x4000) && inp.grab) || !s.trick_safe;
        if (s.flip_count != 0) bad = bad || (s.flip_speed > 0 ? (s.flip_angle & 4095) < 3796 : (s.flip_angle & 4095) >= 301);
        if (bad) { start_bail(); return; }
      }
      s.air_armed_for_grind = false;
      if (s.crouched) anim_start(25, 0x10000, std::max(0, anim_frames_of(25) - 1), 3);
      else anim_start(5, 0x10000, std::max(0, anim_frames_of(5) - 1));
      if (cfg.extended_moveset) {
        if (in.revert || (sim_clock - s.revert_press_clock <= 12)) {
          start_revert(true);
        } else {
          s.revert_window_ticks = 8;
          s.revert_from_vert = true;
        }
      }
    }
  }
  const bool now_inv = s.state == kOnInvisible;
  // Cresting a sharp ridge: leave the ground.
  if (!now_inv && vec_dot(s.front, hn) < 0 && s.vel.y <= 0) {
    const int32_t dl = vec_dot(widen_s(s.target_normal), hn);
    if (dl > 0 && dl < 3000) {
      skate_off_ground();
      return;
    }
  }
  // Snap to the surface along the normal only (the probe's horizontal hit point is quantised to whole
  // units; keeping it would shave up to a unit off the skater's position every tick). The spec's
  // worked turn example (section 9d) requires the horizontal position to survive the snap (ADR-018).
  const Vec3i orig = s.pos;
  {
    const Vec3i target = fh.point + raw_mul(s.up, 30);
    const int32_t along = vec_dot(target - orig, s.up);
    const Vec3i mvd{fix_mul(along, s.up.x), fix_mul(along, s.up.y), fix_mul(along, s.up.z)};
    if (vec_dot(mvd, mvd) >= 4096) s.pos = orig + mvd;
  }
  if (hn == widen_s(s.target_normal)) {
    ++s.same_normal_ticks;
  } else {
    s.same_normal_ticks = 0;
    s.target_normal = narrow(hn);
  }
  s.terrain_id = static_cast<uint8_t>(fh.terrain());
  // Re-orient only while the normal blend is in progress; on a settled surface the basis is only
  // rotated by steering (spec section 9d shows no per-tick re-orthonormalisation).
  if (!(s.smoothed_normal == s.target_normal)) orient_to_normal();

  // Slope gravity, speed-preserving projection, board grip and rolling drag.
  const Vec3i g_vec = now_inv ? Vec3i{0, 13000, 0} : Vec3i{0, 6500, 0};
  const Vec3i inplane_g = project_plane(g_vec, hn);
  s.acc = s.acc + inplane_g;
  if (!now_inv) s.fall_line = inplane_g;
  s.poly_normal = narrow(hn);
  s.vel = rotate_to_plane(s.vel, hn);
  if (!now_inv && !s.bailing) {  // spec (vert/grind): the drags apply only while not riding an air-wall and not bailing
    const int32_t fwd_dot = vec_dot(s.vel, s.front);
    Vec3i fwd_vel;
    for (int i = 0; i < 3; ++i) fwd_vel[i] = fix_mul(fwd_dot, s.front[i]);
    int32_t k = 0;
    if (!s.over_max_speed) {
      if (is_manual) k = 18;
      else if (cfg.auto_kick) k = 8;
    } else {
      k = 82;
    }
    for (int i = 0; i < 3; ++i) {
      if (k) s.acc[i] -= fix_mul(k, fwd_vel[i]);
      if (s.terrain_id == 5 || s.terrain_id == 6) s.acc[i] -= fix_mul(120, fwd_vel[i]);
      else if (s.terrain_id == 3) s.acc[i] -= fix_mul(180, fwd_vel[i]);
    }
  }

  // Heading rotation from steering (with a downhill pull while the post-takeoff timer runs).
  int32_t turn_ang = s.lean_angle >> 12;
  if (s.fall_line_align_timer > 0 && !s.tap_spin) {
    if (turn_ang == 0) {
      const int32_t tilt = vec_speed(s.fall_line);
      const int32_t spd = vec_speed(s.vel);
      const int32_t capped = std::min(spd, s.max_speed_cap);
      const Vec3i down = normalise_vec(s.fall_line);
      const int32_t side = vec_dot(s.front, gte_cross(hn, down, 12));
      if (iabs(side) > 41 && s.max_speed_cap != 0) {
        int32_t ang = (tilt / 260) * tilt / 13000 * ((40 << 12) + s.max_speed_cap - capped) / s.max_speed_cap;
        turn_ang += side > 0 ? ang : -ang;
      }
    } else {
      s.fall_line_align_timer -= (in.flip || in.grab) ? 1 : 3;
    }
  }
  rotate_heading_vel((turn_ang * dt_scale) >> 8, !on_inv, 0);  // the spec branches the heading / flip steps on the state at the START of the tick (on_inv)
  // Board grip: sideways slip is cancelled after the heading has turned (spec 5.3, order per 9d).
  if (!now_inv && !s.bailing) {
    const int32_t side_dot = vec_dot(s.vel, s.right);
    for (int i = 0; i < 3; ++i) s.vel[i] -= fix_mul(side_dot, s.right[i]);
  }
  if (!on_inv && !s.bailing) flip_to_velocity();
  if (is_manual && s.state == kManual && !s.bailing) step_manual_balance();
}

// ---------------------------------------------------------------------------------------------
// Air

void Skater::step_air() {
  const Input& in = *in_;
  integrate_pos();

  // Spin (heading only, velocity untouched), pitch about a pivot 70 units above the origin, auto-upright.
  if (s.no_spin) {
    s.lean_angle = 0;
    s.tap_spin = 0;
  }
  {
    const int32_t turn = ((s.lean_angle >> 12) * dt_scale) >> 8;
    rotate_heading_vel(turn, false, 0);
    s.spin_delta += turn;
  }
  if (s.tap_spin != 0) {
    const int32_t step = (150 * dt_scale) >> 8;
    const int32_t dir = s.tap_spin < 0 ? -1 : 1;
    rotate_heading_vel(dir * step, false, 0);
    s.spin_delta += dir * step;
    s.tally_angles += dir * step;
    if (iabs(s.tally_angles) >= 2048 * iabs(s.tap_spin)) {
      s.tap_spin = 0;
      s.tally_angles = 0;
    }
  }
  if (s.pitch_delta != 0 && s.state == kInAir) {
    const Vec3i pivot_before = {s.rot_mat.m[0][1] * 70, s.rot_mat.m[1][1] * 70, s.rot_mat.m[2][1] * 70};
    s.rot_mat = mul_matrix(s.rot_mat, rot_matrix_yxz(s.pitch_delta & 4095, 0, 0));
    extract_basis();
    const Vec3i pivot_after = {s.rot_mat.m[0][1] * 70, s.rot_mat.m[1][1] * 70, s.rot_mat.m[2][1] * 70};
    s.pos = s.pos + pivot_before - pivot_after;
  }
  if (s.state == kInAir) {
    const int32_t d = vec_dot(s.up, gte_cross(s.front, Vec3i{0, -4096, 0}, 12));
    if (d >= 42 || d < -41) {
      s.rot_mat = mul_matrix(s.rot_mat, rot_matrix_yxz(0, 0, d >= 42 ? 11 : 4085));
      extract_basis();
    }
  }
  (void)in;

  // Air motion sweep (min length 46 units).
  const Vec3i mv = s.pos - s.old_pos;
  const int32_t spd = vec_speed(mv);
  Vec3i end = s.pos;
  if (spd < 0x2E000) {
    const int32_t d = std::max(spd, 2048);
    end = s.old_pos + Vec3i{(mv.x * 46 / d) << 12, (mv.y * 46 / d) << 12, (mv.z * 46 / d) << 12};
  }
  Hit h;
  bool hit = probe(s.old_pos, end, false, &h);
  if (hit && h.air() && s.state != kInAirVertLock) hit = probe(s.old_pos, end, true, &h);
  if (!hit) {
    s.acc = s.acc + Vec3i{0, 13000, 0};
    return;
  }
  const Vec3i n = h.normal;
  if (try_wallride(h)) return;
  if (!h.skateable()) {
    s.target_normal = s.smoothed_normal = {0, -4096, 0};
    orient_to_normal();
    s.pos = h.point + n;
    s.state = kInAir;
    s.trick_lockout = 15;  // air wall-bounce: no trick processing for 15 ticks (spec A4)
    reflect_heading_vel(n, 0);
    s.vel = s.vel + Vec3i{n.x / 4, n.y / 4, n.z / 4};
    if (!rng.next(3)) {
      s.vel.x += rng.next(16384) - 8192;
      s.vel.z += rng.next(16384) - 8192;
    }
    return;
  }
  // Landing on a skateable face.
  s.pos = h.point + raw_mul(n, 30);
  if (h.air() && s.state == kInAirVertLock && (h.flags & 0x80) != 0 && !s.bailing && s.up_hold_start != 0 && sim_clock - s.up_hold_start >= 5 &&
      (in_->up || in_->analog_y < -40)) {
    // Vert ollie into an invisible air wall with pure Up held: over the lip (vert spec 1c.3). Unlike the ground transfer
    // the vertical speed is kept, so the full ollie boost carries across the coping.
    const int32_t spd = vec_speed(s.vel);
    s.vel.x -= fix_mul(n.x, spd / 4);
    s.vel.z -= fix_mul(n.z, spd / 4);
    s.state = kInAir;
    anim_start(14, 0x10000, std::max(0, anim_frames_of(14) - 1));
    return;
  }
  transition(h.air() ? kOnInvisible : kGround);
  s.terrain_id = static_cast<uint8_t>(h.terrain());
  if (!s.bailing) {
    const Vec3i v_in = project_plane(s.vel, n);
    const int32_t sp = vec_speed(v_in);
    if (sp > 0x1E000 && iabs(sdiv(vec_dot(v_in, s.front) << 6, sp >> 6)) < 1638) bail_perpendicular(n, v_in);
    else if (s.state != kOnInvisible && vec_dot(s.up, n) < 2000 && s.up.y >= -1999) bail_leaning();
    // An unfinished trick or a half-turned body flip is a bail (spec 3.4.3).
    if (!s.bailing && (s.doing_trick || s.flip_count != 0)) {
      const Input& inp = *in_;
      bool bad = ((s.trick_flags & 0x2000) && inp.flip) || ((s.trick_flags & 0x4000) && inp.grab) || !s.trick_safe;
      if (s.flip_count != 0)
        bad = bad || (s.flip_speed > 0 ? (s.flip_angle & 4095) < 3796 : (s.flip_angle & 4095) >= 301);
      if (bad) start_bail();
    }
  }
  if (s.state == kInAir) return;  // bailed: stay airborne per start_bail
  s.vel = project_plane(s.vel, n);
  s.target_normal = s.smoothed_normal = narrow(n);
  s.same_normal_ticks = 0;
  s.air_armed_for_grind = false;
  if (s.state == kGround && !s.bailing) {  // landing animation (crouched: 25 from frame 3, standing: 5)
    if (s.crouched) anim_start(25, 0x10000, std::max(0, anim_frames_of(25) - 1), 3);
    else anim_start(5, 0x10000, std::max(0, anim_frames_of(5) - 1));
  }
  orient_to_normal();
  if (cfg.extended_moveset && s.state == kGround && !s.bailing) {
    const bool vert_landing = (h.flags2 & 0x0020) != 0;
    if (vert_landing) {
      if (in_->revert || (sim_clock - s.revert_press_clock <= 12)) {
        start_revert(false);
      } else {
        s.revert_window_ticks = 8;
        s.revert_from_vert = false;
      }
    } else if (s.manual_queue != 0 && (sim_clock - s.manual_queue_clock) <= 24) {
      start_manual(s.manual_queue);
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Wallrides (spec 2)

namespace {
Vec3i unit_xz(Vec3i v) {
  const int64_t x = v.x, z = v.z;
  const int32_t len = static_cast<int32_t>(std::sqrt(static_cast<double>(x * x + z * z)));
  if (len == 0) return {};
  return {static_cast<int32_t>((x << 12) / len), 0, static_cast<int32_t>((z << 12) / len)};
}
}  // namespace

// Entry test while airborne (2.1). Returns true when the hit was consumed (wallride started or bail).
bool Skater::try_wallride(const Hit& h) {
  const bool visible = (h.flags & 0x0080) != 0;
  if (!((!h.skateable()) || (h.air() && visible)) || !h.wallride() || s.bailing) return false;
  if (!(in_->grind || sim_clock - s.grind_release_clock < 20)) return false;
  const Vec3i n = h.normal;
  const Vec3i un = unit_xz(n), uv = unit_xz(s.vel);
  const bool gate = n.y < 3278 && iabs(vec_dot(un, uv)) < 3547 && sim_clock - s.last_wallride_clock >= 41;
  if (!gate) {
    s.pos = s.old_pos;
    start_bail();
    return true;
  }
  s.last_wallride_clock = sim_clock;
  s.pos = h.point + raw_mul(n, 30);
  s.front = normalise_vec(project_plane(s.front, n));
  s.up = n;
  s.right = gte_cross(s.front, s.up, 12);
  rebuild_rot_mat();
  flip_to_velocity();
  s.vel = project_plane(s.vel, n);
  s.target_normal = s.smoothed_normal = s.poly_normal = narrow(n);
  s.wall_normal = narrow(n);
  s.same_normal_ticks = 0;
  const bool side = vec_dot(gte_cross({0, -4096, 0}, s.up, 12), s.vel) >= 0;
  const bool flipped = (s.stance_flags & 2) != 0;
  anim_start((side != flipped) ? 35 : 36, 0x10000, std::max(0, anim_frames_of((side != flipped) ? 35 : 36) - 1));
  s.state = kWallride;
  s.wallride_ollie = false;
  s.acc = s.acc + project_plane({0, 9000, 0}, n);
  return true;
}

// Back to the air: scores WALL RIDE (500, slot 64) and rolls the skater 90 degrees upright again (2.3).
void Skater::exit_wallride_to_air(bool ollie) {
  const bool f = (s.stance_flags & 2) != 0;
  const bool a35 = s.anim_id == 35;
  const Vec3i r = s.right, u = s.up;
  if (a35 ? !f : f) { s.right = u; s.up = -r; }
  else { s.right = -u; s.up = r; }
  rebuild_rot_mat();
  s.state = kInAir;
  if (ollie) sounds.push_back(0);  // SoundKind::Ollie
  events.push_back({ScoreEvent::Award, 64, 500});
  s.spin_reset_pending = true;
  s.tally_angles = 0;
  takeoff();
  anim_start(ollie ? 4 : (s.crouched ? 26 : 27), 0x10000, std::max(0, anim_frames_of(ollie ? 4 : 26) - 1));
  if (!ollie) s.acc = s.acc + Vec3i{0, 9000, 0};
}

void Skater::step_wallride() {
  const Input& in = *in_;
  integrate_pos();
  flip_to_velocity();
  Hit h;
  // Forward sweep: bump off walls that cross the path.
  {
    const Vec3i mv = s.pos - s.old_pos;
    Vec3i end = s.pos;
    const int32_t spd = vec_speed(mv);
    if (spd < 30 * 4096) {
      const int32_t d = std::max(spd, 2048);
      end = s.old_pos + Vec3i{(mv.x * 30 / d) << 12, (mv.y * 30 / d) << 12, (mv.z * 30 / d) << 12};
    }
    if (probe(s.old_pos, end, true, &h) && iabs(vec_dot(h.normal, s.up)) < 2048 && h.skateable() == false) {
      s.pos = s.old_pos;
      reflect_heading_vel(h.normal, 0);
    }
  }
  const Vec3i start = s.pos + raw_mul(s.up, 70);
  const Vec3i end = start - raw_mul(s.up, 128);
  const bool attached = probe(start, end, true, &h) && h.dist <= 116;
  const Vec3i gravity{0, 9000, 0};
  if (attached && h.skateable() && !(h.flags2 & 0x0100) && !h.air()) {  // reached a floor: roll on
    s.pos = h.point + raw_mul(h.normal, 30);
    s.state = kGround;
    s.vel = project_plane(s.vel, h.normal);
    s.target_normal = s.smoothed_normal = narrow(h.normal);
    s.same_normal_ticks = 0;
    orient_to_normal();
    return;
  }
  if (attached && h.normal.y >= 3278) {  // ceiling
    s.pos = s.old_pos;
    exit_wallride_to_air(false);
    reflect_heading_vel(h.normal, 200);
    return;
  }
  if (!attached) {
    exit_wallride_to_air(false);
    return;
  }
  const Vec3i move = s.pos - s.old_pos;
  if (vec_dot(move, move) >= 4096) s.pos = h.point + raw_mul(s.up, 30);
  s.vel = rotate_to_plane(s.vel, h.normal);
  s.poly_normal = narrow(h.normal);
  s.fall_line = project_plane(gravity, h.normal);
  s.acc = s.acc + s.fall_line;
  // Ollie off the wall: full charge, kicked away from the wall and upward.
  if (!in.ollie && s.jump_pending) {
    const int32_t max_charge = 15 - (cfg.stats[0] + cfg.stats[2]) / 2;
    const int32_t sv = iabs(s.up.y) >= 2500 ? cfg.stats[0] : cfg.stats[2];
    const int32_t base = (32 - (10 - sv) / 2) << 10;
    const int32_t span = ((32 - (10 - sv) / 2) + ((10 - sv) / 3 - 18)) << 10;
    s.vel.y += -(((max_charge * span) / max_charge + base) * 3);
    s.vel.y -= 0xF000;
    s.acc = s.acc + raw_mul(widen_s(s.poly_normal), 2);
    s.jump_pending = false;
    s.jump_strength = 0;
    exit_wallride_to_air(true);
  }
}

// ---------------------------------------------------------------------------------------------
// Rails

void Skater::step_rail_attach() {
  const Input& in = *in_;
  if (s.state == kHandplant) return;
  if (!in.grind || s.bailing || (s.state == kOnInvisible && s.vel.y > 0)) {
    s.rail_candidate_valid = false;
    return;
  }
  if (s.regrab_lockout > 0 && --s.regrab_lockout > 0) {
    s.on_rail_flag = false;
    s.rail_candidate_valid = false;
    return;
  }
  if (!s.rail_candidate_valid || s.on_rail_flag) {
    s.rail_candidate_valid = false;
    return;
  }
  if (!s.air_armed_for_grind) {
    s.rail_candidate_valid = false;
    return;
  }
  // Grind + Up while climbing near a lip is a handplant (spec 4.2).
  const bool air = s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock;
  int32_t sid = -1;
  const Trick* special = find_rail_special(&sid);
  if (air && s.vel.y < 0 && iabs(s.up.y) < 3000 && iabs(s.right.y) < 2048 && (in.up || in.analog_y < -40)) {
    start_handplant(special && (special->flags & 0x02000000) ? special : nullptr);
    return;
  }
  start_grind();
  if (special && !(special->flags & 0x02000000)) {  // a rail special replaces the directional grind score
    for (auto it = events.rbegin(); it != events.rend(); ++it)
      if (it->kind == ScoreEvent::Award && it->slot >= 66 && it->slot <= 76) { events.erase(std::next(it).base()); break; }
    events.push_back({ScoreEvent::Award, sid, special->base_score});
    anim_start(special->anim_id, special->anim_speed, std::max(0, anim_frames_of(special->anim_id) - 1));
  }
}

void Skater::start_grind() {
  const Input& in = *in_;
  flip_to_velocity();
  s.balance_neutral_latch = false;
  s.rail_candidate_valid = false;
  s.on_rail_flag = true;
  s.pos = s.rail_pos;
  s.pos.y -= 0x19000;
  if (s.rail_start_node != s.prev_rail_start) {
    s.rail_time = std::max(0, s.rail_time - 30);
    s.balance_vel = 0;
    s.prev_rail_start = s.rail_start_node;
  } else {
    s.rail_time += 40;
  }
  s.balance_vel = ((s.balance_vel * (100 - cfg.stats[3] * 15)) / 100) * (s.rail_time + 60) / 80;
  s.vel = s.vel + raw_mul(s.rail_dir, cfg.stats[1] + 5);
  s.regrab_lockout = 0;
  const int32_t rd = vec_dot(s.rail_dir, s.right);
  if (iabs(rd) < 2867) {
    s.grind_style = 0;
    s.grind_yaw_offset = 0;
    if (in.down && in.left) s.grind_yaw_offset = -180;
    else if (in.down && in.right) s.grind_yaw_offset = 180;
  } else {
    // Boardslide (vert/grind spec 2a): the approach side flips with the stance. Our stance bit 1 is the inverse of the
    // retail mirror flag (a regular skater has it clear here, set there), so regular <=> bit 1 clear. The retail code then
    // clears its mirror flag whichever stance he had (our bit 1 is set).
    const int32_t r = (s.stance_flags & 2) ? rd : -rd;
    s.grind_style = r < 0 ? 2 : 1;  // 2: FS boardslide, 1: BS boardslide
    s.grind_yaw_offset = 0;
    s.stance_flags |= 2;
  }
  // The grind is a scored trick: boardslides by side, otherwise by the held direction (spec 5.3).
  {
    int32_t gd = 6;
    const bool lr = in.left || in.right, dn = in.down || in.analog_y > 40, up = in.up || in.analog_y < -40;
    if (iabs(rd) >= 2867) {
      gd = s.grind_style == 2 ? 2 : 3;
    } else if (dn) {
      gd = lr ? 7 : 4;
    } else if (up) {
      gd = lr ? 8 : 5;
    }
    s.grind_dir = gd;
    events.push_back({ScoreEvent::Award, 66 + gd, cfg.grind_scores[gd]});
    // Entry clip per grind (vert/grind spec 2a/2c): the clip ids and the frame ranges of the one-shot entries.
    const int32_t spd = 0x10000;
    switch (gd) {
      case 6: anim_start(70, spd, std::max(0, anim_frames_of(70) - 1)); break;      // 50-50
      case 4: anim_start(67, spd, std::max(0, anim_frames_of(67) - 1)); break;      // 5-0
      case 5: anim_start(68, spd, std::max(0, anim_frames_of(68) - 1)); break;      // nosegrind
      case 8: anim_start(57, spd, std::max(0, anim_frames_of(57) - 1)); break;      // crooked
      case 7: anim_start(58, spd, std::max(0, anim_frames_of(58) - 1)); break;      // smith
      case 2: anim_start(17, spd, 8, 1); break;                                      // FS boardslide: frames 1..8
      case 3: anim_start(17, spd, 29, 0); break;                                     // BS boardslide: frames 0..29
      default: break;
    }
    advance_anim_frame();  // the retail replays record the first frame of a grind clip as 1: the clip steps once on the tick it starts
  }
  transition(kOnRail);
}

// The spec's ping-pong: a frame that bounces between lo and hi, stepping `rate` times a second of the 60 Hz clock.
static int32_t ping_pong(int32_t clock, int32_t lo, int32_t hi, int32_t rate) {
  const int32_t t = clock / (60 / rate);
  const int32_t span = hi - lo;
  if (span <= 0) return lo;
  int32_t r = t % (2 * span);
  if (r > span) r = 2 * span - r;
  return lo + r;
}

// Entry clip -> loop / hold handovers while grinding (vert/grind spec 2c). Runs at the top of the rail step.
void Skater::step_grind_anim() {
  if (!s.anim_was_finished) return;
  const int32_t spd = 0x10000;
  auto loop = [&](int32_t id, int32_t from) { anim_start(id, spd, std::max(0, anim_frames_of(id) - 1), from); advance_anim_frame(); };  // same one-step-on-start as the entry (REC)
  const bool early = cfg.combo_id == 0 || cfg.combo_id == 0x6000;  // these two skaters start the 5-0 / nose loops at frame 0
  switch (s.anim_id) {
    case 70: case 42: loop(42, 0); break;
    case 67: case 40: loop(40, early ? 0 : 3); break;
    case 68: case 41: loop(41, early ? 0 : 5); break;
    case 17: loop(s.grind_dir == 3 ? 39 : 37, 0); break;
    case 37: case 38: loop(38, 0); break;
    case 39: loop(39, 0); break;
    case 57: s.anim_frame = ping_pong(sim_clock, 8, 10, 15) << 16; break;
    case 58: s.anim_frame = ping_pong(sim_clock, 6, 8, 15) << 16; break;
    case 62: case 63: case 64: {
      int32_t lo = -1, hi = -1, rate = 15;
      switch (cfg.combo_id) {
        case 0x2000: lo = 23; hi = 25; break;
        case 0x4000: lo = 6; hi = 18; rate = 20; break;
        case 0x5000: lo = 14; hi = 16; break;
        case 0x6000: lo = 21; hi = 23; break;
        case 0x8000: lo = 10; hi = 12; break;
        default: break;
      }
      if (lo >= 0) s.anim_frame = ping_pong(sim_clock, lo, hi, rate) << 16;
      break;
    }
    default: break;
  }
}

void Skater::step_rail() {
  const Input& in = *in_;
  const RailGraph* g = w_ ? w_->rails : nullptr;
  auto exit_rail = [&] {
    s.regrab_lockout = 5;
    s.on_rail_flag = false;
    s.rail_candidate_valid = false;
    s.last_rail_start = s.rail_start_node;
    s.state = kInAir;
  };
  if (!g || s.rail_node < 0 || s.rail_node >= static_cast<int32_t>(g->nodes.size())) {
    exit_rail();
    return;
  }
  step_grind_anim();
  s.acc = {};
  bool first = true;
  int32_t remaining = 0, last_spd = 0;
  Vec3i seg_dir{0, 0, 4096};
  int guard = 0;
  do {
    remaining = 0;
    const int32_t nxt = g->nodes[s.rail_node].next;
    if (nxt < 0 || ++guard > 64) {
      exit_rail();
      break;
    }
    const Vec3i a = g->nodes[s.rail_node].pos, b = g->nodes[nxt].pos;
    seg_dir = normalise_vec(b - a);
    int32_t spd = vec_dot(seg_dir, s.vel);
    if (first) {
      first = false;
      s.acc = s.acc + Vec3i{0, 13000, 0};
      if (spd == 0) spd = 1000;
      if (iabs(spd) < 60000) {
        if (seg_dir.y > 0) spd += 2000;
        else if (seg_dir.y < 0) spd -= 2000;
        else spd = (spd * 5) / 4;
      }
    }
    const int32_t am = vec_dot(seg_dir, s.acc);
    s.acc = {fix_mul(seg_dir.x, am), fix_mul(seg_dir.y, am), fix_mul(seg_dir.z, am)};
    s.vel = {fix_mul(seg_dir.x, spd), fix_mul(seg_dir.y, spd), fix_mul(seg_dir.z, spd)};
    int maj;
    if (iabs(seg_dir.y) > iabs(seg_dir.x)) maj = iabs(seg_dir.y) < iabs(seg_dir.z) ? 2 : 1;
    else maj = iabs(seg_dir.x) < iabs(seg_dir.z) ? 2 : 0;
    const int32_t dm = seg_dir[maj] == 0 ? 1 : seg_dir[maj];
    const int32_t seg_len = ((b[maj] - a[maj]) / dm) << 12;
    int32_t t = ((s.pos[maj] - a[maj]) / dm) << 12;
    t += spd;
    last_spd = spd;
    if (t >= 0 && t <= seg_len) {
      integrate_pos();
    } else if (t < 0) {
      const int32_t prev = g->prev_node(s.rail_start_node, s.rail_node);
      if (prev < 0 || vec_dot(seg_dir, normalise_vec(a - g->nodes[prev].pos)) < 2633) {
        exit_rail();
      } else {
        remaining = t;
        s.rail_node = prev;
        s.pos = a - Vec3i{0, 0x19000, 0};
      }
    } else {
      const int32_t n2 = g->nodes[nxt].next;
      if (n2 < 0 || vec_dot(seg_dir, normalise_vec(g->nodes[n2].pos - b)) < 2633) {
        exit_rail();
      } else {
        remaining = t - seg_len;
        s.rail_node = nxt;
        s.pos = b - Vec3i{0, 0x19000, 0};
      }
    }
  } while (remaining != 0);

  // Orientation along the rail.
  const bool fwd = last_spd >= 0;
  const Vec3i neg = -seg_dir;
  if (fwd) {
    s.rail_dir = neg;
    s.front = s.grind_style ? Vec3i{-seg_dir.z, -seg_dir.y, seg_dir.x} : neg;
  } else {
    s.rail_dir = seg_dir;
    s.front = s.grind_style ? Vec3i{seg_dir.z, seg_dir.y, -seg_dir.x} : seg_dir;
  }
  if (!s.on_rail_flag) s.front = fwd ? neg : seg_dir;
  s.up = {0, -4096, 0};
  s.right = normalise_vec(gte_cross(s.front, s.up, 12));
  s.up = gte_cross(s.right, s.front, 12);
  rebuild_rot_mat();
  rotate_heading_vel(s.grind_yaw_offset, false, 0);
  if (s.grind_style == 2) {
    s.front = -s.front;
    s.right = -s.right;
    rebuild_rot_mat();
  }

  // Balance meter.
  const int32_t stat3 = cfg.stats[3];
  s.balance += (s.balance / (stat3 * 3 + 28)) * (s.rail_time + 60) / 80;
  s.balance += (s.balance_vel * (s.rail_time + 60)) / 80;
  const bool l = in.left || in.analog_x < -40, r = in.right || in.analog_x > 40;
  if (!in.left && in.analog_x >= -40 && !in.right && in.analog_x <= 40) s.balance_neutral_latch = true;
  if (l && s.balance_neutral_latch) s.balance_vel -= 20;
  else if (r && s.balance_neutral_latch) s.balance_vel += 20;
  else if (iabs(s.balance_vel) < 20 - stat3) {
    const int32_t span = 80 - stat3 * 3;
    s.balance_vel = rng.next(span) - span / 2;
  }
  if (iabs(s.balance) > 4000) start_bail();
  if (s.grind_style == 0) s.rot_mat = mul_matrix(s.rot_mat, rot_matrix_yxz(0, 0, (s.balance / 10) & 4095));
  else s.rot_mat = mul_matrix(s.rot_mat, rot_matrix_yxz((s.grind_style == 2 ? (s.balance / 10) : -(s.balance / 10)) & 4095, 0, 0));  // FS: the 180 degree flip above turns the lean the other way (spec 2b step 8)
  extract_basis();
}

void Skater::rail_scan() {
  const Input& in = *in_;
  const RailGraph* g = w_ ? w_->rails : nullptr;
  if (!g || !in.grind || s.on_rail_flag || s.bailing) return;
  const int32_t R = 0x64000;
  const Vec3i lo{std::min(s.old_pos.x, s.pos.x) - R, std::min(s.old_pos.y, s.pos.y) - R, std::min(s.old_pos.z, s.pos.z) - R};
  const Vec3i hi{std::max(s.old_pos.x, s.pos.x) + R, std::max(s.old_pos.y, s.pos.y) + R, std::max(s.old_pos.z, s.pos.z) + R};
  const bool airborne = s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock;
  const double k = 1.0 / 4096.0;
  auto D = [&](Vec3i v) { return std::array<double, 3>{v.x * k, v.y * k, v.z * k}; };
  for (const RailChain& c : g->chains) {
    if (s.regrab_lockout > 0 && c.start_node == s.last_rail_start) continue;
    if (hi.x < c.bbox_min.x || lo.x > c.bbox_max.x || hi.y < c.bbox_min.y || lo.y > c.bbox_max.y || hi.z < c.bbox_min.z || lo.z > c.bbox_max.z) continue;
    int32_t n = c.start_node;
    int guard = 0;
    while (n >= 0 && g->nodes[n].next >= 0 && guard++ < 100000) {
      const int32_t m = g->nodes[n].next;
      const Vec3i pa = g->nodes[n].pos, pb = g->nodes[m].pos;
      const Vec3i smin{std::min(pa.x, pb.x), std::min(pa.y, pb.y), std::min(pa.z, pb.z)};
      const Vec3i smax{std::max(pa.x, pb.x), std::max(pa.y, pb.y), std::max(pa.z, pb.z)};
      if (!(hi.x < smin.x || lo.x > smax.x || hi.y < smin.y || lo.y > smax.y || hi.z < smin.z || lo.z > smax.z)) {
        // Closest points between the skater's swept segment and the rail segment (double precision).
        const auto p1 = D(s.old_pos), q1 = D(s.pos), p2 = D(pa), q2 = D(pb);
        double d1[3], d2[3], r[3];
        for (int i = 0; i < 3; ++i) { d1[i] = q1[i] - p1[i]; d2[i] = q2[i] - p2[i]; r[i] = p1[i] - p2[i]; }
        auto dotd = [](const double* a, const double* b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; };
        const double a = dotd(d1, d1), e = dotd(d2, d2), f = dotd(d2, r);
        double sp, tp;
        if (a <= 1e-12 && e <= 1e-12) { sp = tp = 0; }
        else if (a <= 1e-12) { sp = 0; tp = std::clamp(f / e, 0.0, 1.0); }
        else {
          const double cc = dotd(d1, r);
          if (e <= 1e-12) { tp = 0; sp = std::clamp(-cc / a, 0.0, 1.0); }
          else {
            const double b = dotd(d1, d2), den = a * e - b * b;
            sp = den > 1e-12 ? std::clamp((b * f - cc * e) / den, 0.0, 1.0) : 0.0;
            tp = (b * sp + f) / e;
            if (tp < 0) { tp = 0; sp = std::clamp(-cc / a, 0.0, 1.0); }
            else if (tp > 1) { tp = 1; sp = std::clamp((b - cc) / a, 0.0, 1.0); }
          }
        }
        double dist2 = 0;
        for (int i = 0; i < 3; ++i) { const double dd = (p1[i] + d1[i] * sp) - (p2[i] + d2[i] * tp); dist2 += dd * dd; }
        const int32_t dist = static_cast<int32_t>(std::sqrt(dist2));
        Vec3i qr;
        for (int i = 0; i < 3; ++i) qr[i] = static_cast<int32_t>(std::llround((p2[i] + d2[i] * tp) * 4096.0));
        if (dist < s.rail_best_dist && (airborne || qr.y >= s.pos.y)) {
          const Vec3i tdir = normalise_vec(pb - pa);
          const bool forward = vec_dot(tdir, s.vel) >= 0;
          const bool past = forward ? (qr == pb) : (qr == pa);
          if (!past) {
            s.rail_best_dist = dist;
            s.rail_candidate_valid = true;
            s.rail_start_node = c.start_node;
            s.rail_node = n;
            s.rail_pos = qr;
            s.rail_dir = forward ? tdir : -tdir;
            s.rail_type = c.surface;
          }
        }
      }
      n = m;
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Extended moveset: Manual / Nose Manual, Quarter-Pipe Revert, Get Off Board (Walk / Run)

void Skater::start_manual(uint8_t type) {
  s.state = kManual;
  s.manual_type = type;  // 1 = Manual (nose up, tail down), 2 = Nose Manual (nose down, tail up)
  s.manual_entry_dir = (type == 1) ? 1 : 2;
  s.manual_queue = 0;
  s.manual_ticks = 0;
  s.balance = 0;
  s.balance_vel = 0;
  s.balance_neutral_latch = false;
  s.revert_timer = 0;
  s.revert_window_ticks = 0;
  s.revert_visual_yaw = 0;
  s.crouched = false;
  s.jump_pending = false;
  s.jump_strength = 0;
  const int32_t slot = (type == 2) ? 80 : 78;
  events.push_back({ScoreEvent::Award, slot, 100});
  const int32_t aid = (type == 2) ? 41 : 40;  // 41: nosegrind balance pose, 40: 5-0 balance pose
  anim_start(aid, 0x10000, std::max(0, anim_frames_of(aid) - 1));
}

void Skater::start_revert(bool from_vert) {
  s.revert_window_ticks = 0;
  s.revert_timer = 16;          // ~0.53s combo-bridge window to chain into a Manual
  s.revert_visual_yaw = 2048;   // 180 degrees smooth powerslide spin (2048 -> 0 over 8 ticks)
  s.revert_from_vert = from_vert;
  s.revert_press_clock = -1000;
  s.stance_flags ^= 0x02;
  events.push_back({ScoreEvent::Award, 81, 100});  // REVERT
  sounds.push_back(2);                             // SoundKind::Revert -> brake screech
}

void Skater::step_dismount_toggle() {
  if (s.dismount_cooldown > 0) --s.dismount_cooldown;
  if (!cfg.extended_moveset || s.bailing) return;
  const Input& in = *in_;
  const bool chord_now = in.hold_spin_l && in.hold_spin_r;
  const bool chord_prev = prev_in_.hold_spin_l && prev_in_.hold_spin_r;
  if (!chord_now || chord_prev || s.dismount_cooldown > 0) return;

  if (s.state == kWalking) {
    // Remount skateboard carrying running/walking momentum cleanly.
    s.state = s.walk_airborne ? kInAir : kGround;
    s.board_off = false;
    s.walk_running = false;
    s.walk_airborne = false;
    s.dismount_cooldown = 8;
    s.target_normal = s.smoothed_normal = s.poly_normal = {0, -4096, 0};
    s.same_normal_ticks = 0;
    s.lean_angle = 0;
    s.tap_spin = 0;
    s.crouched = false;
    s.jump_pending = false;
    s.jump_strength = 0;
    anim_start(0, 0x10000, std::max(0, anim_frames_of(0) - 1));
    sounds.push_back(0);  // SoundKind::Ollie (board drop snap)
  } else {
    // Dismount skateboard into Walk/Run mode.
    const bool was_air = s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock || s.state == kOnRail || s.state == kWallride;
    s.on_rail_flag = false;
    s.rail_candidate_valid = false;
    s.doing_trick = false;
    s.trick_flags = 0;
    s.flip_count = 0;
    s.flip_angle = 0;
    s.flip_speed = 0;
    s.manual_type = 0;
    s.manual_queue = 0;
    s.manual_time = 0;
    s.manual_ticks = 0;
    s.balance = 0;
    s.balance_vel = 0;
    s.revert_timer = 0;
    s.revert_window_ticks = 0;
    s.revert_visual_yaw = 0;
    s.crouched = false;
    s.jump_pending = false;
    s.jump_strength = 0;
    s.lean_angle = 0;
    s.tap_spin = 0;
    s.state = kWalking;
    s.board_off = true;
    s.walk_running = in.ollie;
    s.walk_airborne = was_air;
    s.dismount_cooldown = 8;
    // Stand upright horizontally facing the skater's current XZ direction.
    Vec3i f{s.front.x, 0, s.front.z};
    if (iabs(f.x) < 128 && iabs(f.z) < 128) f = {0, 0, -4096};
    else f = normalise_vec(f);
    s.up = {0, -4096, 0};
    s.right = normalise_vec(gte_cross(f, s.up, 12));
    s.front = gte_cross(s.up, s.right, 12);
    rebuild_rot_mat();
    // Clamp horizontal speed smoothly to running speed on dismount.
    const int32_t hspd = vec_speed({s.vel.x, 0, s.vel.z});
    const int32_t cap = 50 << 12;
    if (hspd > cap) {
      s.vel.x = sdiv(wrap32(int64_t(s.vel.x) * (cap >> 12)), hspd >> 12);
      s.vel.z = sdiv(wrap32(int64_t(s.vel.z) * (cap >> 12)), hspd >> 12);
    }
    anim_start(0, 0x10000, std::max(0, anim_frames_of(0) - 1));
  }
}

void Skater::step_revert() {
  if (!cfg.extended_moveset || s.bailing) return;
  const Input& in = *in_;
  const bool revert_pressed = in.revert && !prev_in_.revert;
  if (revert_pressed) s.revert_press_clock = sim_clock;

  if (s.revert_window_ticks > 0) {
    if (s.state != kGround) {
      s.revert_window_ticks = 0;
    } else if (revert_pressed) {
      start_revert(s.revert_from_vert);
    } else {
      --s.revert_window_ticks;
    }
  } else if (s.revert_timer > 0) {
    if (s.state != kGround) {
      s.revert_timer = 0;
      s.revert_visual_yaw = 0;
    } else {
      --s.revert_timer;
      if (s.revert_visual_yaw > 0) {
        s.revert_visual_yaw = std::max(0, s.revert_visual_yaw - 256);
        for (int i = 0; i < 3; ++i) s.vel[i] -= s.vel[i] >> 6;
      }
      if (s.manual_queue != 0 && (sim_clock - s.manual_queue_clock) <= 24) {
        start_manual(s.manual_queue);
      }
    }
  }
}

void Skater::step_manual_input() {
  if (!cfg.extended_moveset || s.bailing || s.state == kWalking) return;
  const Input& in = *in_;
  const bool up = in.up || in.analog_y < -40;
  const bool down = in.down || in.analog_y > 40;
  const int32_t vdir = (up && !down) ? 1 : ((down && !up) ? 2 : 0);

  uint8_t triggered = 0;
  if (vdir != s.manual_vdir_now) {
    s.manual_vdir_now = vdir;
    if (vdir != 0) {
      if (s.manual_vdir_latest != 0 && s.manual_vdir_latest != vdir && (sim_clock - s.manual_vdir_latest_clock) <= 24) {
        // Up(1) -> Down(2) = Nose Manual (2: nose down, tail up)
        // Down(2) -> Up(1) = Manual (1: nose up, tail down)
        triggered = (s.manual_vdir_latest == 1 && vdir == 2) ? 2 : 1;
      }
      s.manual_vdir_latest = vdir;
      s.manual_vdir_latest_clock = sim_clock;
    }
  }

  if (s.manual_queue != 0 && sim_clock - s.manual_queue_clock > 24) s.manual_queue = 0;

  if (triggered != 0) {
    if ((s.state == kGround || s.state == kStopped) && s.revert_window_ticks == 0) {
      start_manual(triggered);
    } else if (s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock || s.state == kOnRail) {
      s.manual_queue = triggered;
      s.manual_queue_clock = sim_clock;
    }
  }
}

void Skater::step_manual_balance() {
  const Input& in = *in_;
  ++s.manual_time;
  ++s.manual_ticks;

  const int32_t aid = (s.manual_type == 2) ? 41 : 40;
  if (s.anim_finished || s.anim_id != aid) {
    anim_start(aid, 0x10000, std::max(0, anim_frames_of(aid) - 1));
  }

  // Hold bonus while balancing (matches grind feel).
  events.push_back({ScoreEvent::HoldRaw, s.manual_type == 2 ? 80 : 78, 5});

  // Balance meter: identical physics structure to grind balance, controlled with Up / Down.
  const int32_t stat3 = cfg.stats[3];
  s.balance += (s.balance / (stat3 * 3 + 28)) * (s.manual_time + 60) / 80;
  s.balance += (s.balance_vel * (s.manual_time + 60)) / 80;
  const bool up = in.up || in.analog_y < -40;
  const bool down = in.down || in.analog_y > 40;
  const int32_t cur_v = (up && !down) ? 1 : ((down && !up) ? 2 : 0);
  if (cur_v == 0 || cur_v != s.manual_entry_dir) s.balance_neutral_latch = true;
  if (up && s.balance_neutral_latch) s.balance_vel -= 20;
  else if (down && s.balance_neutral_latch) s.balance_vel += 20;
  else if (iabs(s.balance_vel) < 20 - stat3) {
    const int32_t span = 80 - stat3 * 3;
    s.balance_vel = rng.next(span) - span / 2;
  }
  if (iabs(s.balance) > 4000) {
    start_bail();
    return;
  }

  // Rolling to a near-stop sets all four wheels down cleanly and banks the combo.
  if (s.manual_ticks >= 15 && vec_speed(s.vel) < 0x3000) {
    s.manual_type = 0;
    s.balance = 0;
    s.balance_vel = 0;
    s.state = kGround;
    anim_start(0, 0x10000, std::max(0, anim_frames_of(0) - 1));
  }
}

void Skater::step_walking() {
  const Input& in = *in_;
  s.board_off = true;
  s.rail_time = 0;
  s.manual_time = 0;
  s.balance = 0;
  s.balance_vel = 0;

  const bool running = in.ollie;
  s.walk_running = running;

  // Nimble turning on foot (Left/Right or left stick X).
  const int32_t turn_rate = running ? 110 : 95;
  int32_t yaw_step = 0;
  if (in.left) yaw_step = -turn_rate;
  else if (in.right) yaw_step = turn_rate;
  else if (in.analog_x != 0) yaw_step = (in.analog_x * turn_rate) / 127;

  Vec3i f{s.front.x, 0, s.front.z};
  if (iabs(f.x) < 128 && iabs(f.z) < 128) f = {0, 0, -4096};
  else f = normalise_vec(f);
  if (yaw_step != 0) {
    const Mat3 ry = rot_matrix_yxz(0, ((yaw_step * dt_scale) >> 8) & 4095, 0);
    f = normalise_vec({vec_dot(row(ry, 0), f), 0, vec_dot(row(ry, 2), f)});
  }
  s.up = {0, -4096, 0};
  s.right = normalise_vec(gte_cross(f, s.up, 12));
  s.front = gte_cross(s.up, s.right, 12);
  rebuild_rot_mat();

  // Walk / Run speed along -front (forward) or +front (backward).
  int32_t fwd_in = 0;
  if (in.up) fwd_in = 127;
  else if (in.down) fwd_in = -127;
  else if (in.analog_y != 0) fwd_in = -in.analog_y;

  const int32_t max_spd = (fwd_in >= 0) ? (running ? (50 << 12) : (24 << 12)) : (running ? (28 << 12) : (16 << 12));
  const int32_t target_mag = (fwd_in * max_spd) / 127;
  const int32_t tx = fix_mul(-s.front.x, target_mag);
  const int32_t tz = fix_mul(-s.front.z, target_mag);

  if (fwd_in != 0) {
    s.vel.x += ((tx - s.vel.x) * 2) / 5;
    s.vel.z += ((tz - s.vel.z) * 2) / 5;
  } else {
    s.vel.x /= 2;
    s.vel.z /= 2;
    if (iabs(s.vel.x) < 256) s.vel.x = 0;
    if (iabs(s.vel.z) < 256) s.vel.z = 0;
  }

  integrate_pos();

  // Forward wall collision (slide cleanly along steep walls).
  {
    const Vec3i mv = s.pos - s.old_pos;
    const int32_t spd = vec_speed({mv.x, 0, mv.z});
    if (spd > 1024) {
      const int32_t min_units = 24;
      Vec3i end{s.pos.x, s.old_pos.y, s.pos.z};
      if (spd < (min_units << 12)) {
        const int32_t d = std::max(spd, 2048);
        end.x = s.old_pos.x + ((mv.x * min_units / d) << 12);
        end.z = s.old_pos.z + ((mv.z * min_units / d) << 12);
      }
      Hit h;
      const Vec3i probe_a{s.old_pos.x, s.old_pos.y - (10 << 12), s.old_pos.z};
      const Vec3i probe_b{end.x, s.old_pos.y - (10 << 12), end.z};
      if (probe(probe_a, probe_b, true, &h) && -h.normal.y < 1600) {
        const Vec3i wn = normalise_vec({h.normal.x, 0, h.normal.z});
        const int32_t into = vec_dot({s.vel.x, 0, s.vel.z}, wn);
        if (into < 0) {
          s.vel.x -= fix_mul(wn.x, into);
          s.vel.z -= fix_mul(wn.z, into);
        }
        s.pos.x = s.old_pos.x + ((s.vel.x * dt_scale) >> 8);
        s.pos.z = s.old_pos.z + ((s.vel.z * dt_scale) >> 8);
      }
    }
  }

  // Lateral wall keep-out probes.
  for (int side : {-1, 1}) {
    const Vec3i st = s.pos + Vec3i{0, -25 << 12, 0};
    const Vec3i en = st + raw_mul(s.right, side * 12);
    Hit h;
    if (probe(st, en, true, &h) && -h.normal.y < 1600) {
      s.pos.x = s.old_pos.x + fix_mul(h.normal.x, 8 << 12);
      s.pos.z = s.old_pos.z + fix_mul(h.normal.z, 8 << 12);
    }
  }

  // Downward floor probe (walk over floors, stairs, and ramps; fall smoothly off ledges).
  {
    Hit fh;
    const Vec3i st = s.pos + Vec3i{0, -60 << 12, 0};
    const Vec3i en = st + Vec3i{0, 200 << 12, 0};
    const int32_t max_snap = s.walk_airborne ? 96 : 120;
    if (probe(st, en, true, &fh) && fh.dist <= max_snap && -fh.normal.y >= 1600 && !fh.air()) {
      s.pos.y = fh.point.y - (30 << 12);
      s.vel.y = 0;
      s.walk_airborne = false;
      s.terrain_id = static_cast<uint8_t>(fh.terrain());
    } else {
      s.walk_airborne = true;
      s.acc.y += 13000;
    }
  }

  // Walk / Run animation cycle.
  const int32_t hspd = vec_speed({s.vel.x, 0, s.vel.z});
  if (hspd > 0x4000) {
    const int32_t stride_spd = running ? 0x1C000 : 0x10000;
    const int32_t end_f = std::min(26, std::max(0, anim_frames_of(3) - 1));
    const int32_t start_f = std::min(6, end_f);
    if (s.anim_id != 3 || s.anim_finished) {
      anim_start(3, stride_spd, end_f, start_f);
    } else {
      s.anim_speed = stride_spd;
    }
  } else {
    if (s.anim_id != 0 || s.anim_finished) {
      anim_start(0, 0x10000, std::max(0, anim_frames_of(0) - 1));
    }
  }
}

// ---------------------------------------------------------------------------------------------

void Skater::tick(const Input& in, const World& w) {
  in_ = &in;
  w_ = &w;
  ++logic_tick;
  s.anim_was_finished = s.anim_finished;
  advance_anim_frame();
  if (in.grind != prev_in_.grind && !in.grind) s.grind_release_clock = sim_clock;
  if (s.bailing) step_bail();
  s.rail_best_dist = 100;

  step_dismount_toggle();
  if (s.state == kWalking) {
    s.prev_vel = s.vel;
    s.acc = {};
    s.spin_delta = 0;
    s.old_state = s.state;
    s.old_rot_mat = s.rot_mat;
    s.prev_old_pos = s.old_pos;
    s.old_pos = s.pos;
    s.turn_lock_vec = {};
    safety_floor_check();
    step_walking();
    for (int i = 0; i < 3; ++i) s.vel[i] += (s.acc[i] * dt_scale) >> 8;
    prev_in_ = in;
    sim_clock += (dt_scale * 2) >> 8;
    return;
  }

  // step_physics
  s.ground_snap_bonus = std::max(0, s.ground_snap_bonus - 5);
  if ((in.up || in.analog_y < -40) && !in.left && !in.right && in.analog_x == 0) {
    if (s.up_hold_start == 0) s.up_hold_start = sim_clock;
  } else {
    s.up_hold_start = 0;
  }
  s.prev_vel = s.vel;
  if (cfg.extended_moveset && !s.bailing) {
    step_revert();
    step_manual_input();
  }
  step_steering();
  s.acc = {};
  if (!s.bailing) {  // bailing locks jump, tricks, grinding and braking (spec 3.5)
    step_push();
    step_ollie();
    step_braking();
  }
  s.spin_delta = 0;
  track_directions();
  step_tricks();
  s.old_state = s.state;
  s.old_rot_mat = s.rot_mat;
  s.prev_old_pos = s.old_pos;
  s.old_pos = s.pos;
  s.turn_lock_vec = {};
  if (s.crouched) s.kick_speed_cap = speed_limit(22);
  s.over_max_speed = vec_speed(s.vel) > s.max_speed_cap;
  safety_floor_check();
  step_rail_attach();
  ++s.rail_time;
  switch (s.state) {
    case kGround:
      s.rail_time = 0;
      if (s.revert_timer == 0 && s.revert_window_ticks == 0) s.manual_time = 0;
      s.balance = 0;
      s.balance_vel = 0;
      step_ground();
      break;
    case kManual:
      s.rail_time = 0;
      step_ground();
      break;
    case kStopped:
      step_ground();
      s.pos = s.old_pos;
      break;
    case kOnRail:
      step_rail();
      break;
    case kWallride:
      step_wallride();
      break;
    case kHandplant:
      step_handplant();
      break;
    case kInAir:
      step_air();
      break;
    case kInAirVertLock:
      step_air();
      if (sim_clock - s.vert_lock_tick >= 26) s.state = kInAir;
      break;
    case kOnInvisible:
      step_ground();
      break;
    default:
      step_air();
      break;
  }
  if (s.state == kInAir || s.state == kOnInvisible || s.state == kInAirVertLock) {
    if (s.old_state != kInAir && s.old_state != kOnInvisible && s.old_state != kInAirVertLock) s.air_start_clock = sim_clock;
    else if (s.air_start_clock == 0) s.air_start_clock = sim_clock;
  } else {
    s.air_start_clock = 0;
  }
  if (s.bailing) {
    s.acc.x = s.acc.z = 0;
    if (s.vel.y < 0) s.vel.y = 0;
  }
  for (int i = 0; i < 3; ++i) s.vel[i] += (s.acc[i] * dt_scale) >> 8;
  {
    const int32_t spd = vec_speed(s.vel);
    const int32_t lim = speed_limit(50);
    if (spd > lim)
      for (int i = 0; i < 3; ++i) s.vel[i] = sdiv(wrap32(int64_t(s.vel[i]) * (lim >> 12)), spd >> 12);
    if (!cfg.auto_kick && s.state != kInAir && s.state != kOnInvisible && s.state != kInAirVertLock) {  // ground coasting only (vert spec: none in the air)
      const int32_t sp2 = vec_speed(s.vel);
      if (iabs(sp2) < 0x10000)
        for (int i = 0; i < 3; ++i) s.vel[i] -= s.vel[i] / 32;
      if (iabs(sp2) < 0x2000)
        for (int i = 0; i < 3; ++i) {
          s.vel[i] -= s.vel[i] / 4;
          if (iabs(s.vel[i]) < 16) s.vel[i] = 0;
        }
    }
  }
  rail_scan();
  prev_in_ = in;
  static_assert(sizeof(int32_t) == 4);
  sim_clock += (dt_scale * 2) >> 8;
}

}  // namespace thps::phys
