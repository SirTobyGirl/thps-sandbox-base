// THPS-Paint deterministic falling fluid simulation (no GL, no SDL, no disc):
// - Thick fluid pours continuously from the back/tail of the skateboard (on ground, rails, wallrides, AND in mid-air).
// - Paint output scales with the skater's current combo multiplier and score (bigger combo = heavier stream, wider
//   spray, larger puddles, and a radial landing splash burst when stomping a combo).
// - Each fluid glob falls under gravity and sweeps against CollisionWorld (Query::Bullet, passing through invisible air faces).
// - On impact, globs coat the hit surface with organic thick fluid splats stored in a spatial-cell grid (up to 65,536 unique
//   surface cells by default) so repainting an area replaces it in-place and paint across the level never disappears.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "experiments/paint/paint_trail.h"
#include "physics/collision.h"
#include "physics/scoring.h"
#include "physics/skater.h"
#include "vmath.h"

namespace thps::experiments::paint {

inline constexpr size_t kMaxFluidDrops = 2048;
inline constexpr size_t kDefaultMaxSplats = 65536;  // covers an entire THPS level without disappearing
inline constexpr size_t kChangeLogSize = 4096;      // power-of-2 ring of recently modified splat slots for O(1) GPU updates
inline constexpr float kSplatCellSize = 20.0f;      // spatial grid cell size (world units; splat diameters overlap seamlessly)
inline constexpr uint16_t kMaxDropAge = 90;         // 3 seconds at 30 Hz
inline constexpr int kPourTicksPerColor = 24;       // AUTO colour cycles every 24 pouring ticks (~0.8 s)
inline constexpr float kFluidGravity = 3.1f;        // world units / tick^2 (30 Hz)
inline constexpr float kFluidAirDrag = 0.985f;      // slight viscous air drag
inline constexpr float kSplatLift = 1.1f;           // small offset along surface normal (paired with glPolygonOffset)
inline constexpr float kFluidTeleport = 400.0f;     // respawn teleport threshold

struct PourScoreInput {
  int32_t combo_base = 0;       // Scoring::unmultiplied_sum()
  int32_t combo_tricks = 0;     // Scoring::queue_count
  int32_t combo_spins = 0;      // Scoring::num_180_spins
  int32_t total_score = 0;      // Scoring::total_score
  int32_t landed_bank = 0;      // Scoring::landed_bank (recently landed combo rolling into total_score)
  bool special_active = false;  // Scoring::special_active_timer > 0
};

inline PourScoreInput pour_score_from(const phys::Scoring& sc) {
  PourScoreInput in;
  in.combo_base = sc.unmultiplied_sum();
  in.combo_tricks = sc.queue_count;
  in.combo_spins = sc.num_180_spins;
  in.total_score = sc.total_score;
  in.landed_bank = sc.landed_bank;
  in.special_active = sc.special_active_timer > 0;
  return in;
}

struct PourProfile {
  float combo_mult = 0.0f;      // active THPS combo multiplier (0 when no combo active)
  int32_t combo_score = 0;      // active multiplied combo score (or decaying afterglow from landed_bank)
  float intensity = 0.0f;       // 0.0 (cruising) .. 2.5 (huge combo + special)
  float flow_scale = 1.0f;      // human-readable multiplier shown in HUD: 1.0x .. 6.0x
  int extra_drops = 0;          // 0..4 additional spray globs per tick
  float radius_scale = 0.72f;   // scales emitted drop radius (0.72 .. 1.72)
  float spread_scale = 0.65f;   // scales lateral fan spread & spray velocity (0.65 .. 3.40)
  float splat_scale = 0.72f;    // scales landed puddle radius (0.72 .. 1.92)
  int extra_satellites = 0;     // 0..2 extra splash droplets on impact
};

// Pure deterministic mapping from THPS combo multiplier + score to paint output volume.
inline PourProfile compute_pour_profile(const PourScoreInput& in) {
  PourProfile p;
  const int32_t n = std::max<int32_t>(0, in.combo_tricks);
  const int32_t s = std::max<int32_t>(0, in.combo_spins);
  const int32_t base = std::max<int32_t>(0, in.combo_base);
  if (n > 0) {
    const int32_t half_mult = s < 3 ? (2 * n + s) : (2 * n + 2 * s - 2);
    p.combo_mult = static_cast<float>(half_mult) * 0.5f;
    p.combo_score = phys::Scoring::combo_score_of(base, n, s);
  } else if (in.landed_bank > 0) {
    // Brief afterglow right after landing a combo while landed_bank rolls into total_score.
    p.combo_score = in.landed_bank / 2;
  }

  const float mult_term = std::clamp((p.combo_mult - 1.0f) / 6.0f, 0.0f, 1.5f);
  const float combo_pts_term =
      p.combo_score > 0 ? std::clamp(std::log2(1.0f + static_cast<float>(p.combo_score) / 600.0f) / 4.5f, 0.0f, 1.5f) : 0.0f;
  const float special_term = in.special_active ? 0.35f : 0.0f;
  const float total_term =
      in.total_score > 0 ? std::clamp(std::log2(1.0f + static_cast<float>(in.total_score) / 4000.0f) / 10.0f, 0.0f, 0.35f) : 0.0f;

  p.intensity = std::clamp(mult_term * 0.50f + combo_pts_term * 0.65f + special_term + total_term, 0.0f, 2.5f);
  p.flow_scale = 1.0f + p.intensity * 2.0f;  // 1.0x cruising -> 6.0x max combo geyser
  p.extra_drops = static_cast<int>(std::floor(p.intensity * 1.85f));
  p.extra_drops = std::clamp(p.extra_drops, 0, 4);
  p.radius_scale = 0.72f + p.intensity * 0.40f;
  p.spread_scale = 0.65f + p.intensity * 1.10f;
  p.splat_scale = 0.72f + p.intensity * 0.48f;
  p.extra_satellites = p.intensity >= 1.4f ? 2 : (p.intensity >= 0.55f ? 1 : 0);
  return p;
}

struct FluidDrop {
  Vec3 pos;
  Vec3 prev_pos;
  Vec3 vel;
  float radius = 7.0f;
  float splat_scale = 1.0f;
  float seed = 0.0f;
  uint8_t color = 0;
  uint8_t extra_satellites = 0;
  uint16_t age = 0;
};

struct SurfaceSplat {
  Vec3 pos;             // Y-up world position (lifted slightly along `normal`)
  Vec3 normal;          // Y-up unit surface normal
  Vec3 tangent;         // Y-up unit tangent in the surface plane (elongation axis)
  float radius_u = 20.0f;
  float radius_v = 18.0f;
  float seed = 0.0f;
  uint8_t color = 0;    // index into kPalette
  uint8_t kind = 0;     // 0 = main thick coat puddle, 1 = impact satellite splatter
};

inline Vec3 fluid_safe_norm(Vec3 v, Vec3 fallback) {
  const float len2 = dot(v, v);
  if (len2 < 1e-8f) return fallback;
  return v * (1.0f / std::sqrt(len2));
}

inline phys::Vec3i yup_to_ps1_q12(Vec3 p) {
  auto clamp_coord = [](float v) { return std::clamp(v, -400000.0f, 400000.0f); };
  return {
      static_cast<int32_t>(std::lround(clamp_coord(p.x) * 4096.0f)),
      static_cast<int32_t>(std::lround(-clamp_coord(p.y) * 4096.0f)),
      static_cast<int32_t>(std::lround(clamp_coord(p.z) * 4096.0f)),
  };
}

inline Vec3 ps1_q12_to_yup(phys::Vec3i p) {
  return {static_cast<float>(p.x) / 4096.0f, -static_cast<float>(p.y) / 4096.0f, static_cast<float>(p.z) / 4096.0f};
}

// Packs a quantized 3D spatial cell + dominant surface-normal bucket (0..5) into a collision-free 63-bit key.
inline uint64_t splat_cell_key(Vec3 pos, Vec3 normal) {
  const int64_t gx = static_cast<int64_t>(std::floor(pos.x / kSplatCellSize));
  const int64_t gy = static_cast<int64_t>(std::floor(pos.y / kSplatCellSize));
  const int64_t gz = static_cast<int64_t>(std::floor(pos.z / kSplatCellSize));
  const float ax = std::fabs(normal.x), ay = std::fabs(normal.y), az = std::fabs(normal.z);
  uint64_t axis = 0;
  if (ay >= ax && ay >= az) axis = normal.y >= 0.0f ? 0u : 1u;
  else if (ax >= az) axis = normal.x >= 0.0f ? 2u : 3u;
  else axis = normal.z >= 0.0f ? 4u : 5u;
  const uint64_t ux = static_cast<uint64_t>(gx) & 0xFFFFFu;
  const uint64_t uy = static_cast<uint64_t>(gy) & 0xFFFFFu;
  const uint64_t uz = static_cast<uint64_t>(gz) & 0xFFFFFu;
  return ux | (uy << 20) | (uz << 40) | (axis << 60);
}

// Computes the board-tail pour nozzle position and basis in Y-up world space.
// Skater travels along -front, so +front points straight out the tail behind Tony Hawk.
struct NozzlePose {
  Vec3 pos;
  Vec3 up;
  Vec3 tail_dir;
  Vec3 right;
};

inline NozzlePose board_tail_nozzle(Vec3 skater_pos, phys::Vec3i up_q12, phys::Vec3i front_q12) {
  NozzlePose n;
  n.up = fluid_safe_norm(ps1_q12_to_yup(up_q12), {0.0f, 1.0f, 0.0f});
  n.tail_dir = fluid_safe_norm(ps1_q12_to_yup(front_q12), {0.0f, 0.0f, -1.0f});
  n.right = cross(n.up, n.tail_dir);
  if (dot(n.right, n.right) < 1e-6f) n.right = cross(n.up, {1.0f, 0.0f, 0.0f});
  n.right = fluid_safe_norm(n.right, {1.0f, 0.0f, 0.0f});
  // Board deck sits ~21 units below skater origin (origin is 30 above floor); tail extends ~13 units behind center.
  n.pos = skater_pos - n.up * 21.0f + n.tail_dir * 13.0f;
  return n;
}

class FluidSim {
 public:
  explicit FluidSim(size_t max_splats = kDefaultMaxSplats) : max_splats_(max_splats ? max_splats : 1) {
    change_log_.fill(0);
  }

  // Advances falling fluid by one 30 Hz logic tick: emits from the board tail whenever `painting` is true
  // (including mid-air!), scaled by current combo multiplier and score, steps gravity, sweeps against `world`,
  // and lays persistent splats on impact. `emitter_id` (0 or 1) separates P1/P2 nozzle trails in 2P split screen.
  void tick(Vec3 skater_pos, phys::Vec3i up_q12, phys::Vec3i front_q12, phys::Vec3i vel_q12,
            phys::State state, const phys::CollisionWorld* world, bool painting, int color_override = -1,
            const PourScoreInput& score = {}, bool step_drops = true, int emitter_id = 0) {
    const size_t eid = static_cast<size_t>(emitter_id == 1 ? 1 : 0);
    const NozzlePose noz = board_tail_nozzle(skater_pos, up_q12, front_q12);
    const Vec3 skater_vel = ps1_q12_to_yup(vel_q12);
    const float speed = std::sqrt(dot(skater_vel, skater_vel));
    const bool airborne = state == phys::kInAir || state == phys::kInAirVertLock || state == phys::kOnInvisible;
    const PourProfile pour = compute_pour_profile(score);
    if (eid == 0) last_flow_scale_ = pour.flow_scale;

    // Detect combo landing spike (landed_bank just jumped up) for a radial celebratory splash burst!
    const bool just_landed_combo = score.landed_bank > prev_landed_bank_[eid] && score.landed_bank >= 250;
    prev_landed_bank_[eid] = score.landed_bank;

    // 1. Emit thick pouring fluid globs from the back of the skateboard (even in mid-air!).
    if (painting) {
      const uint8_t col = pick_color(color_override, eid);
      if (eid == 0) ++pour_ticks_;

      bool continuous = have_prev_nozzle_[eid];
      float step_dist = 0.0f;
      if (continuous) {
        const Vec3 d = noz.pos - prev_nozzle_[eid];
        step_dist = std::sqrt(dot(d, d));
        if (step_dist > kFluidTeleport) continuous = false;
      }

      // Stationary on ground with no combo: gently ooze every 3 ticks; active combos always pour!
      const bool should_emit = airborne || pour.intensity > 0.05f || speed >= 4.0f || (pour_ticks_ % 3 == 1);
      if (should_emit) {
        int substeps = 1;
        if (continuous && step_dist >= 40.0f) substeps = pour.intensity >= 0.4f ? 3 : 2;
        else if (continuous && step_dist >= 16.0f) substeps = 2;

        const float speed_t = std::clamp((speed - 8.0f) / 65.0f, 0.0f, 1.0f);
        for (int s = 0; s < substeps; ++s) {
          const float frac = substeps == 1 ? 1.0f : static_cast<float>(s + 1) / static_cast<float>(substeps);
          const Vec3 emit_base = continuous ? (prev_nozzle_[eid] + (noz.pos - prev_nozzle_[eid]) * frac) : noz.pos;
          const float side_jit = rand_signed() * (airborne ? 5.5f : 4.0f) * pour.spread_scale;
          const float up_jit = rand_signed() * 2.0f;
          const Vec3 emit_pos = emit_base + noz.right * side_jit + noz.up * up_jit;

          FluidDrop d;
          d.pos = emit_pos;
          d.prev_pos = emit_pos - skater_vel * 0.15f;
          const float carry = airborne ? 0.62f : 0.48f;
          const float back_push = (3.0f + speed_t * 4.0f + rand_unit() * 2.5f) * (0.85f + pour.intensity * 0.35f);
          const float down_push = airborne ? (2.5f + rand_unit() * 3.0f) : (4.5f + rand_unit() * 2.5f);
          d.vel = skater_vel * carry + noz.tail_dir * back_push - noz.up * down_push +
                  noz.right * (rand_signed() * 2.5f * pour.spread_scale);
          d.radius = ((s == 0 ? 6.8f : 5.4f) + speed_t * 2.0f + rand_unit() * 1.4f) * pour.radius_scale;
          d.splat_scale = pour.splat_scale;
          d.extra_satellites = static_cast<uint8_t>(pour.extra_satellites);
          d.seed = rand_unit() * 6.2831853f;
          d.color = col;
          d.age = 0;
          push_drop(d);
        }

        // Extra combo-driven spray globs fanning wider behind Tony Hawk as combo multiplier & score climb!
        const int spray_count = pour.extra_drops + ((airborne || (speed > 28.0f && pour.intensity > 0.1f)) ? 1 : 0);
        for (int k = 0; k < spray_count; ++k) {
          const float fan = rand_signed();
          FluidDrop drip;
          drip.pos = noz.pos + noz.tail_dir * (3.0f + rand_unit() * 6.0f) +
                     noz.right * (fan * 6.5f * pour.spread_scale) + noz.up * (rand_unit() * 4.0f);
          drip.prev_pos = noz.pos;
          const float out_vel = fan * (5.0f + pour.intensity * 7.5f);
          const float loft = airborne ? (rand_signed() * 3.0f) : (1.5f + rand_unit() * (2.5f + pour.intensity * 4.0f));
          drip.vel = skater_vel * 0.45f + noz.tail_dir * (5.5f + rand_unit() * 5.0f + pour.intensity * 3.0f) +
                     noz.up * loft + noz.right * out_vel;
          drip.radius = (4.2f + rand_unit() * 2.8f) * pour.radius_scale;
          drip.splat_scale = pour.splat_scale;
          drip.extra_satellites = static_cast<uint8_t>(pour.extra_satellites);
          drip.seed = rand_unit() * 6.2831853f;
          drip.color = col;
          drip.age = 0;
          push_drop(drip);
        }

        // Celebratory radial paint splash burst on stomping a landed combo!
        if (just_landed_combo) {
          const float burst_t = std::clamp(std::log2(1.0f + static_cast<float>(score.landed_bank) / 400.0f) / 5.5f, 0.15f, 1.0f);
          const int burst_n = 6 + static_cast<int>(std::lround(burst_t * 14.0f));  // 8..20 globs
          for (int k = 0; k < burst_n; ++k) {
            const float ang = (static_cast<float>(k) + rand_unit() * 0.6f) * (6.2831853f / static_cast<float>(burst_n));
            const Vec3 radial = noz.right * std::cos(ang) + noz.tail_dir * std::sin(ang);
            FluidDrop b;
            b.pos = noz.pos + noz.up * 4.0f + radial * 6.0f;
            b.prev_pos = noz.pos;
            const float rspd = (10.0f + burst_t * 18.0f) * (0.75f + rand_unit() * 0.5f);
            b.vel = skater_vel * 0.35f + radial * rspd + noz.up * (6.0f + burst_t * 8.0f + rand_unit() * 4.0f);
            b.radius = (6.0f + burst_t * 4.5f) * (0.85f + rand_unit() * 0.35f);
            b.splat_scale = 1.05f + burst_t * 0.85f;
            b.extra_satellites = burst_t > 0.5f ? 2 : 1;
            b.seed = rand_unit() * 6.2831853f;
            b.color = col;
            b.age = 0;
            push_drop(b);
          }
        }

        // While grinding a rail, coat the rail top directly while excess fluid still falls to the floor below.
        if (state == phys::kOnRail) {
          const Vec3 rail_pos{skater_pos.x, skater_pos.y - 25.0f + kSplatLift, skater_pos.z};
          const Vec3 rail_tan = fluid_safe_norm({skater_vel.x, 0.0f, skater_vel.z}, noz.tail_dir);
          add_splat(rail_pos, {0.0f, 1.0f, 0.0f}, rail_tan, 12.0f * pour.splat_scale, 8.5f * pour.splat_scale, col, 0);
        }
      }

      prev_nozzle_[eid] = noz.pos;
      have_prev_nozzle_[eid] = true;
    } else {
      have_prev_nozzle_[eid] = false;
    }

    if (!step_drops) return;

    // 2. Integrate active drops under gravity and sweep against world collision.
    size_t write = 0;
    for (size_t i = 0; i < drops_.size(); ++i) {
      FluidDrop d = drops_[i];
      ++d.age;
      if (d.age > kMaxDropAge) continue;

      d.prev_pos = d.pos;
      d.vel = d.vel * kFluidAirDrag;
      d.vel.y -= kFluidGravity;
      const Vec3 next_pos = d.pos + d.vel;

      bool landed = false;
      if (world != nullptr && !world->faces().empty()) {
        phys::Hit hit;
        const phys::Vec3i p0 = yup_to_ps1_q12(d.prev_pos);
        const phys::Vec3i p1 = yup_to_ps1_q12(next_pos);
        if (world->line(p0, p1, phys::Query::Bullet, &hit) && !hit.air()) {
          landed = true;
          const Vec3 hit_n = fluid_safe_norm(ps1_q12_to_yup(hit.normal), {0.0f, 1.0f, 0.0f});
          const Vec3 hit_p = ps1_q12_to_yup(hit.point) + hit_n * kSplatLift;
          const float impact_spd = std::sqrt(dot(d.vel, d.vel));

          const Vec3 v_proj = d.vel - hit_n * dot(d.vel, hit_n);
          const float v_proj_len = std::sqrt(dot(v_proj, v_proj));
          Vec3 tan = v_proj_len > 1.0f ? (v_proj * (1.0f / v_proj_len)) : cross(hit_n, {0.0f, 1.0f, 0.0f});
          if (dot(tan, tan) < 1e-6f) tan = cross(hit_n, {1.0f, 0.0f, 0.0f});
          tan = fluid_safe_norm(tan, {1.0f, 0.0f, 0.0f});

          const float air_bonus = std::clamp((impact_spd - 14.0f) / 36.0f, 0.0f, 1.0f);
          const float base_r = (d.radius * 2.25f + air_bonus * 10.5f) * (0.65f + d.splat_scale * 0.45f);
          const float stretch = 1.0f + std::clamp(v_proj_len / 75.0f, 0.0f, 0.38f);
          const bool added = add_splat(hit_p, hit_n, tan, base_r * stretch, base_r, d.color, 0);

          const int sat_count = (air_bonus > 0.25f ? (air_bonus > 0.6f ? 2 : 1) : 0) + static_cast<int>(d.extra_satellites);
          if (added && sat_count > 0) {
            const Vec3 bitan = fluid_safe_norm(cross(hit_n, tan), {0.0f, 0.0f, 1.0f});
            const int capped_sat = std::min(sat_count, 3);
            for (int k = 0; k < capped_sat; ++k) {
              const float ang = rand_unit() * 6.2831853f;
              const float dist = base_r * (0.85f + rand_unit() * 0.70f);
              const Vec3 cand = hit_p + (tan * std::cos(ang) + bitan * std::sin(ang)) * dist;
              phys::Hit sat_hit;
              const Vec3 probe_a = cand + hit_n * 14.0f;
              const Vec3 probe_b = cand - hit_n * 18.0f;
              if (world->line(yup_to_ps1_q12(probe_a), yup_to_ps1_q12(probe_b), phys::Query::Bullet, &sat_hit) && !sat_hit.air()) {
                const Vec3 sn = fluid_safe_norm(ps1_q12_to_yup(sat_hit.normal), hit_n);
                const Vec3 sp = ps1_q12_to_yup(sat_hit.point) + sn * kSplatLift;
                const float sr = (6.0f + rand_unit() * 5.0f) * std::clamp(d.splat_scale, 0.85f, 1.6f);
                add_splat(sp, sn, tan, sr * 1.15f, sr, d.color, 1);
              }
            }
          }
        }
      }

      if (!landed) {
        d.pos = next_pos;
        drops_[write++] = d;
      }
    }
    drops_.resize(write);
  }

  void clear() {
    if (!splats_.empty()) ++revision_;
    splats_.clear();
    splat_keys_.clear();
    cell_map_.clear();
    drops_.clear();
    evict_cursor_ = 0;
    have_prev_nozzle_[0] = have_prev_nozzle_[1] = false;
    prev_landed_bank_[0] = prev_landed_bank_[1] = 0;
    ++clear_epoch_;
  }

  // Triggers a dramatic omni-directional paint explosion (e.g., when smashing a PaintCan collectable):
  // blasts 216 thick fluid globs (3x mega-burst) in every direction (360 deg horizontal + low/mid/high arcs)
  // and lays an immediate mega impact splash ring underneath.
  void explode_at(Vec3 center, uint8_t color, const phys::CollisionWorld* world) {
    const uint8_t col = static_cast<uint8_t>(static_cast<size_t>(color) % kPaletteCount);

    // Immediate mega puddle + inner splatter ring on the surface directly beneath the popped can.
    if (world != nullptr && !world->faces().empty()) {
      phys::Hit hit;
      const Vec3 top = {center.x, center.y + 24.0f, center.z};
      const Vec3 bot = {center.x, center.y - 160.0f, center.z};
      if (world->line(yup_to_ps1_q12(top), yup_to_ps1_q12(bot), phys::Query::Bullet, &hit) && !hit.air()) {
        const Vec3 hn = fluid_safe_norm(ps1_q12_to_yup(hit.normal), {0.0f, 1.0f, 0.0f});
        const Vec3 hp = ps1_q12_to_yup(hit.point) + hn * kSplatLift;
        Vec3 tan = cross(hn, {0.0f, 1.0f, 0.0f});
        if (dot(tan, tan) < 1e-6f) tan = cross(hn, {1.0f, 0.0f, 0.0f});
        tan = fluid_safe_norm(tan, {1.0f, 0.0f, 0.0f});
        const Vec3 bitan = fluid_safe_norm(cross(hn, tan), {0.0f, 0.0f, 1.0f});
        add_splat(hp, hn, tan, 56.0f, 50.0f, col, 0);
        for (int r = 0; r < 6; ++r) {
          const float ang = static_cast<float>(r) * (6.2831853f / 6.0f) + rand_unit() * 0.4f;
          const Vec3 offset = (tan * std::cos(ang) + bitan * std::sin(ang)) * (42.0f + rand_unit() * 24.0f);
          const Vec3 rp = hp + offset;
          phys::Hit rh;
          if (world->line(yup_to_ps1_q12(rp + hn * 24.0f), yup_to_ps1_q12(rp - hn * 36.0f), phys::Query::Bullet, &rh) && !rh.air()) {
            const Vec3 rn = fluid_safe_norm(ps1_q12_to_yup(rh.normal), hn);
            add_splat(ps1_q12_to_yup(rh.point) + rn * kSplatLift, rn, tan, 40.0f, 36.0f, col, 0);
          }
        }
      }
    }

    // 3 spherical bands = 216 thick globs (3x paint volume) pouring out in every direction!
    struct Band {
      int count;
      float elev_min_deg;
      float elev_max_deg;
      float spd_min;
      float spd_max;
      float radius_base;
      float splat_scale;
    };
    constexpr Band kBands[3] = {
        {72, -16.0f, 22.0f, 16.0f, 46.0f, 9.5f, 1.90f},  // low horizontal splash onto floors & nearby walls
        {84, 22.0f, 56.0f, 20.0f, 50.0f, 8.8f, 1.80f},   // mid arcs across ramps, ledges & quarterpipes
        {60, 56.0f, 85.0f, 24.0f, 52.0f, 8.0f, 1.70f},   // high fountain showering down everywhere
    };
    constexpr float kDegToRad = 3.14159265358979f / 180.0f;

    for (const Band& band : kBands) {
      for (int k = 0; k < band.count; ++k) {
        const float az = (static_cast<float>(k) + rand_unit() * 0.90f) * (6.2831853f / static_cast<float>(band.count));
        const float el = (band.elev_min_deg + rand_unit() * (band.elev_max_deg - band.elev_min_deg)) * kDegToRad;
        const float ce = std::cos(el);
        const Vec3 dir{ce * std::cos(az), std::sin(el), ce * std::sin(az)};
        const float spd = band.spd_min + rand_unit() * (band.spd_max - band.spd_min);

        FluidDrop d;
        d.pos = center + dir * (10.0f + rand_unit() * 14.0f);
        d.prev_pos = center;
        d.vel = dir * spd;
        d.radius = band.radius_base + rand_unit() * 3.5f;
        d.splat_scale = band.splat_scale;
        d.extra_satellites = 3;
        d.seed = rand_unit() * 6.2831853f;
        d.color = col;
        d.age = 0;
        push_drop(d);
      }
    }
  }

  const std::vector<SurfaceSplat>& splats() const { return splats_; }
  const std::vector<FluidDrop>& drops() const { return drops_; }
  size_t splat_count() const { return splats_.size(); }
  size_t drop_count() const { return drops_.size(); }
  size_t max_splats() const { return max_splats_; }
  uint64_t total_splats_laid() const { return total_splats_; }
  uint64_t revision() const { return revision_; }
  uint64_t write_seq() const { return write_seq_; }
  uint64_t clear_epoch() const { return clear_epoch_; }
  float flow_scale() const { return last_flow_scale_; }
  uint32_t change_slot_at(uint64_t seq) const { return change_log_[seq & (kChangeLogSize - 1)]; }

 private:
  uint8_t pick_color(int color_override, size_t emitter_id = 0) const {
    const size_t offset = emitter_id == 1 ? (kPaletteCount / 2) : 0u;
    if (color_override >= 0) return static_cast<uint8_t>((static_cast<size_t>(color_override) + offset) % kPaletteCount);
    return static_cast<uint8_t>(((pour_ticks_ / static_cast<uint64_t>(kPourTicksPerColor)) + offset) % kPaletteCount);
  }

  void push_drop(const FluidDrop& d) {
    if (drops_.size() < kMaxFluidDrops) {
      drops_.push_back(d);
    } else {
      drops_[drop_overwrite_ % kMaxFluidDrops] = d;
      ++drop_overwrite_;
    }
  }

  void record_change(uint32_t slot) {
    change_log_[write_seq_ & (kChangeLogSize - 1)] = slot;
    ++write_seq_;
    ++revision_;
  }

  bool add_splat(Vec3 pos, Vec3 normal, Vec3 tangent, float ru, float rv, uint8_t color, uint8_t kind) {
    SurfaceSplat s;
    s.pos = pos;
    s.normal = normal;
    s.tangent = tangent;
    s.radius_u = std::clamp(ru, 5.0f, 56.0f);
    s.radius_v = std::clamp(rv, 5.0f, 50.0f);
    s.seed = rand_unit() * 6.2831853f;
    s.color = color;
    s.kind = kind;

    const uint64_t key = splat_cell_key(pos, normal);
    const auto it = cell_map_.find(key);
    if (it != cell_map_.end()) {
      const uint32_t slot = it->second;
      const SurfaceSplat& prev = splats_[slot];
      if (prev.color == color && prev.radius_u >= s.radius_u * 0.90f) return false;
      splats_[slot] = s;
      ++total_splats_;
      record_change(slot);
      return true;
    }

    uint32_t slot = 0;
    if (splats_.size() < max_splats_) {
      slot = static_cast<uint32_t>(splats_.size());
      splats_.push_back(s);
      splat_keys_.push_back(key);
    } else {
      slot = static_cast<uint32_t>(evict_cursor_ % max_splats_);
      ++evict_cursor_;
      cell_map_.erase(splat_keys_[slot]);
      splats_[slot] = s;
      splat_keys_[slot] = key;
    }
    cell_map_[key] = slot;
    ++total_splats_;
    record_change(slot);
    return true;
  }

  // Deterministic xorshift32 PRNG (no unseeded random, identical across platforms).
  uint32_t next_u32() {
    uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_ = x;
    return x;
  }
  float rand_unit() { return static_cast<float>(next_u32() & 0xFFFFu) / 65535.0f; }
  float rand_signed() { return rand_unit() * 2.0f - 1.0f; }

  size_t max_splats_;
  std::vector<SurfaceSplat> splats_;
  std::vector<uint64_t> splat_keys_;
  std::unordered_map<uint64_t, uint32_t> cell_map_;
  std::vector<FluidDrop> drops_;
  std::array<uint32_t, kChangeLogSize> change_log_{};
  uint32_t rng_ = 0x51A7E91Du;
  uint64_t pour_ticks_ = 0;
  uint64_t total_splats_ = 0;
  uint64_t revision_ = 0;
  uint64_t write_seq_ = 0;
  uint64_t clear_epoch_ = 0;
  size_t evict_cursor_ = 0;
  size_t drop_overwrite_ = 0;
  int32_t prev_landed_bank_[2] = {0, 0};
  float last_flow_scale_ = 1.0f;
  Vec3 prev_nozzle_[2] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
  bool have_prev_nozzle_[2] = {false, false};
};

}  // namespace thps::experiments::paint
