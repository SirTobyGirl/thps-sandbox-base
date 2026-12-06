// Tonyverse simulation logic (clean-room, deterministic, zero GL/SDL dependency):
// - Horizontal Y-mirror plane `Y_flip` suspending an upside-down copy of the level overhead.
// - Default THPS gravity everywhere, with boosted launch/jump height off ramps so moderate-speed
//   ramp airs cleanly reach `Y_flip` and flip into the upside-down mirrored world above.
// - Crossing `Y_flip` flips gravity, pushes the skater cleanly into the mirrored world above,
//   and triggers a smooth 180-degree barrel roll for both the skater model and chase camera.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <span>

#include "camera_view.h"
#include "physics/collision.h"
#include "physics/fixed.h"
#include "physics/skater.h"
#include "thps_ffi.h"
#include "vmath.h"

namespace thps::tonyverse {

constexpr float kPi = 3.14159265358979323846f;
// Default THPS gravity everywhere; ramp takeoffs get an upward launch boost to reach `Y_flip` at moderate speed.
constexpr int16_t kRampSlopeNormalMaxY = 3950;  // Q4.12: -poly_normal.y < 3950 (~15+ deg slope) counts as a ramp
constexpr int kRampGraceTicks = 8;              // grace window right after riding a ramp/vert lip
constexpr int32_t kRampMinSpeedQ12 = 10 * 4096; // minimum moderate approach speed to engage full ramp launch boost
constexpr int32_t kRampMaxUpQ12 = 68 * 4096;    // cap launch speed so ramp transfers feel crisp and controllable
constexpr int32_t kFlipPushQ12 = 8 * 4096;      // crisp gravity pull pushing the skater into the upper/lower world
constexpr int kFlipCooldownTicks = 18;          // 0.6 s re-flip lockout
constexpr int kRollDurationTicks = 16;          // ~0.53 s smooth 180-degree camera & skater roll
constexpr float kDefaultFlipHeight = 290.0f;    // default height above spawn when outdoors
constexpr float kMinFlipHeight = 200.0f;        // minimum clearance above spawn
constexpr float kMaxFlipHeight = 360.0f;        // maximum clearance above spawn so moderate ramp airs reach it
constexpr float kRoofClearance = 60.0f;         // stay safely below indoor roofs so the skater never bonks before flipping

struct PlayerVerseState {
  bool inverted = false;     // false = bottom normal world, true = top upside-down mirrored world
  int flip_cooldown = 0;     // ticks remaining before another gravity flip is allowed
  int roll_ticks = 0;        // counts down kRollDurationTicks -> 0 during smooth 180-degree roll
  int flips = 0;             // total gravity flips performed
  bool was_air = false;      // tracks ground/vert -> air takeoff for ramp launch boost
  int ramp_grace_ticks = 0;  // >0 while riding or just leaving a ramp/vert transition
  float roll_sign = 1.0f;    // roll direction (+1 / -1)
};

// Column-major Y-mirror matrix across horizontal plane y = flip_y: (x, y, z) -> (x, 2*flip_y - y, z).
inline Mat4 mirror_matrix_y(float flip_y) {
  Mat4 m;
  m.m[5] = -1.0f;
  m.m[13] = 2.0f * flip_y;
  return m;
}

// Probes upward from spawn and several nearby points to find an indoor roof (if any) and picks a reachable `Y_flip`.
inline float compute_flip_plane_y(const phys::CollisionWorld& world, Vec3 spawn_pos, Vec3 spawn_fwd) {
  const Vec3 fwd = normalize(Vec3{spawn_fwd.x, 0.0f, spawn_fwd.z});
  const Vec3 right = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, fwd));

  float lowest_roof = 1e9f;
  bool found_roof = false;
  const float offsets[5][2] = {{0.0f, 0.0f}, {160.0f, 0.0f}, {320.0f, 0.0f}, {180.0f, 120.0f}, {180.0f, -120.0f}};
  for (const auto& o : offsets) {
    const Vec3 base = spawn_pos + fwd * o[0] + right * o[1];
    // PS1 collision space is Q20.12 with +Y down: going UP in Y-up means subtracting Y in PS1 space.
    const phys::Vec3i p0{static_cast<int32_t>(std::lround(base.x * 4096.0f)),
                         static_cast<int32_t>(std::lround(-(base.y + 40.0f) * 4096.0f)),
                         static_cast<int32_t>(std::lround(base.z * 4096.0f))};
    const phys::Vec3i p1{p0.x, p0.y - 1200 * 4096, p0.z};
    phys::Hit h;
    if (world.line(p0, p1, phys::Query::Bullet, &h)) {
      const float roof_y = -static_cast<float>(h.point.y) / 4096.0f;
      if (roof_y > spawn_pos.y + 150.0f) {
        lowest_roof = std::min(lowest_roof, roof_y);
        found_roof = true;
      }
    }
  }

  float desired = spawn_pos.y + kDefaultFlipHeight;
  if (found_roof) {
    desired = std::min(desired, lowest_roof - kRoofClearance);
  }
  return std::clamp(desired, spawn_pos.y + kMinFlipHeight, spawn_pos.y + kMaxFlipHeight);
}

// Smoothstep-eased world roll angle (radians): 0 = upright (normal world), pi = upside-down (mirrored world).
inline float smooth_roll_angle(const PlayerVerseState& st) {
  const float target = st.inverted ? kPi : 0.0f;
  if (st.roll_ticks <= 0) return target;
  const float t = 1.0f - static_cast<float>(st.roll_ticks) / static_cast<float>(kRollDurationTicks);
  const float ease = t * t * (3.0f - 2.0f * t);
  const float start = st.inverted ? 0.0f : kPi;
  return start + (target - start) * ease * st.roll_sign + (st.roll_sign < 0.0f && !st.inverted ? 2.0f * kPi * (1.0f - ease) : 0.0f);
}

// Simpler, guaranteed-monotonic roll angle in [0, pi] for camera/skater interpolation.
inline float world_roll_radians(const PlayerVerseState& st) {
  const float t = st.roll_ticks > 0 ? 1.0f - static_cast<float>(st.roll_ticks) / static_cast<float>(kRollDurationTicks) : 1.0f;
  const float ease = t * t * (3.0f - 2.0f * t);
  if (st.inverted) return kPi * ease;           // 0 -> pi as we flip into upside-down world
  return kPi * (1.0f - ease);                   // pi -> 0 as we flip back to normal world
}

// Swaps horizontal steering/spin inputs when inverted so screen-left / screen-right stay completely natural
// under the Y-mirrored world + 180-degree rotated camera.
inline void adjust_input_for_inversion(const PlayerVerseState& st, phys::Input& in) {
  if (!st.inverted) return;
  std::swap(in.left, in.right);
  std::swap(in.hold_spin_l, in.hold_spin_r);
  std::swap(in.queue_spin_l, in.queue_spin_r);
  in.analog_x = -in.analog_x;
}

// Computes the world-space camera view (mirrored into the top world when inverted, with smooth 180-degree roll).
inline CamView compute_world_camera(const CamView& local_cam, const PlayerVerseState& st, float flip_y) {
  CamView out = local_cam;
  if (st.inverted) {
    out.pos.y = 2.0f * flip_y - local_cam.pos.y;
    out.fwd = normalize(Vec3{local_cam.fwd.x, -local_cam.fwd.y, local_cam.fwd.z});
  } else {
    out.fwd = normalize(local_cam.fwd);
  }

  // Build an upright world basis along out.fwd, then roll smoothly by `world_roll_radians(st)` around out.fwd.
  Vec3 ref_up{0.0f, 1.0f, 0.0f};
  if (std::fabs(dot(out.fwd, ref_up)) > 0.98f) ref_up = {0.0f, 0.0f, 1.0f};
  const Vec3 base_right = normalize(cross(ref_up, out.fwd));
  const Vec3 base_up = normalize(cross(out.fwd, base_right));

  const float roll = world_roll_radians(st) * st.roll_sign;
  const float cr = std::cos(roll), sr = std::sin(roll);
  out.right = normalize(base_right * cr + base_up * sr);
  out.up = normalize(base_up * cr - base_right * sr);
  return out;
}

// Rotates and positions a skater's posed Y-up world vertices so they smoothly roll 180 degrees mid-air
// and land wheels-down on the upside-down ceiling ground above.
inline void transform_skater_vertices(std::span<ThpsVertex> verts, Vec3 local_pos, Vec3 local_heading,
                                      const PlayerVerseState& st, float flip_y) {
  if (!st.inverted && st.roll_ticks <= 0) return;
  const float roll = world_roll_radians(st) * st.roll_sign;
  const float cr = std::cos(roll), sr = std::sin(roll);

  const Vec3 fwd = normalize(Vec3{local_heading.x, 0.0f, local_heading.z});
  const Vec3 right = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, fwd));
  const Vec3 up{0.0f, 1.0f, 0.0f};

  constexpr float kChestLift = 38.0f;
  const Vec3 local_pivot{local_pos.x, local_pos.y + kChestLift, local_pos.z};
  const Vec3 world_pivot = st.inverted
                               ? Vec3{local_pos.x, 2.0f * flip_y - local_pos.y - kChestLift, local_pos.z}
                               : local_pivot;

  for (ThpsVertex& v : verts) {
    const Vec3 d{v.pos[0] - local_pivot.x, v.pos[1] - local_pivot.y, v.pos[2] - local_pivot.z};
    const float lx = dot(d, right);
    const float ly = dot(d, up);
    const float lz = dot(d, fwd);
    // Rigid rotation around forward axis by `roll` (det = +1, preserves character handedness).
    const float rx = lx * cr - ly * sr;
    const float ry = lx * sr + ly * cr;
    const Vec3 wp = world_pivot + right * rx + up * ry + fwd * lz;
    v.pos[0] = wp.x;
    v.pos[1] = wp.y;
    v.pos[2] = wp.z;
  }
}

// Keeps default THPS gravity, boosts ramp launch / jump height on takeoff from ramps/vert,
// steps smooth roll countdown, and checks the invisible gravity-flip plane.
// Returns true on the exact tick a gravity flip occurs.
inline bool step_player_gravity(PlayerVerseState& st, phys::SkaterState& s, float flip_y,
                                phys::Camera* cam = nullptr) {
  if (st.flip_cooldown > 0) --st.flip_cooldown;
  if (st.roll_ticks > 0) --st.roll_ticks;

  const bool is_air = (s.state == phys::kInAir || s.state == phys::kInAirVertLock);
  const bool on_ramp_now =
      ((s.state == phys::kGround || s.state == phys::kOnInvisible) &&
       ((-s.poly_normal.y < kRampSlopeNormalMaxY) || s.on_vert_face || s.state == phys::kOnInvisible)) ||
      (s.state == phys::kInAirVertLock);
  if (on_ramp_now) {
    st.ramp_grace_ticks = kRampGraceTicks;
  } else if (st.ramp_grace_ticks > 0) {
    --st.ramp_grace_ticks;
  }

  // Boost upward launch speed ONLY when launching off a ramp / vert face (gravity itself stays 100% default).
  if (is_air && !st.was_air && !s.bailing && st.ramp_grace_ticks > 0) {
    const int32_t spd = phys::vec_speed(s.vel);
    const int32_t up_spd = std::max<int32_t>(0, -s.vel.y);
    if (up_spd > 4 * 4096 || spd >= kRampMinSpeedQ12) {
      const int32_t ramp_target = 44 * 4096 + std::min<int32_t>(22 * 4096, (spd * 55) / 100);
      const int32_t boosted = std::max<int32_t>((up_spd * 185) / 100, ramp_target);
      s.vel.y = -std::min<int32_t>(boosted, kRampMaxUpQ12);
      s.prev_vel.y = s.vel.y;
    }
    st.ramp_grace_ticks = 0;
  }
  st.was_air = is_air;

  // Check invisible gravity-flip plane crossing: skater's Y-up height rises past `flip_y` while moving upward (s.vel.y < 0).
  const float y_yup = -static_cast<float>(s.pos.y) / 4096.0f;
  if (st.flip_cooldown == 0 && is_air && y_yup >= flip_y && s.vel.y < 0) {
    st.inverted = !st.inverted;
    st.flip_cooldown = kFlipCooldownTicks;
    st.roll_ticks = kRollDurationTicks;
    ++st.flips;

    // Reflect local height cleanly across `flip_y` and convert upward momentum into a pull toward the new floor!
    const float overshoot = std::clamp(y_yup - flip_y, 2.0f, 45.0f);
    const float new_local_y = flip_y - overshoot;
    s.pos.y = -static_cast<int32_t>(std::lround(new_local_y * 4096.0f));
    s.old_pos.y = s.prev_old_pos.y = s.pos.y;
    s.vel.y = std::abs(s.vel.y) + kFlipPushQ12;  // positive PS1 vel.y = accelerates toward the new floor!
    s.prev_vel.y = s.vel.y;
    s.state = phys::kInAir;
    s.old_state = phys::kInAir;

    // Mirror camera Y across `flip_y` so world-space camera position is C0-continuous at the exact tick of flip.
    if (cam) {
      const int32_t two_fy_q12 = static_cast<int32_t>(std::lround(2.0f * flip_y * 4096.0f));
      const int32_t two_fy_whole = static_cast<int32_t>(std::lround(2.0f * flip_y));
      for (phys::Vec3i* p : {&cam->pos, &cam->old_pos, &cam->tripod_pos, &cam->old_tripod_pos, &cam->focus_pos, &cam->old_focus_pos}) {
        p->y = -two_fy_q12 - p->y;
      }
      cam->vel.y = -cam->vel.y;
      cam->render.pos.y = -two_fy_whole - cam->render.pos.y;
      cam->render.focus.y = -two_fy_whole - cam->render.focus.y;
    }
    return true;
  }
  return false;
}

}  // namespace thps::tonyverse
