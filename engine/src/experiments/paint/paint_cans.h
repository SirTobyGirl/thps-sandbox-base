// THPS-Paint deterministic Paint Can collectables (no GL, no SDL, no disc):
// - Spawns `kPaintCanCount` (10) vibrant paint cans at random skateable locations across the level's CollisionWorld.
// - When the skater hits a can, it explodes pouring paint in every direction (`FluidSim::explode_at`) and immediately
//   spawns a replacement paint can at a new random location.
// - Every 30 seconds (`kRelocateIntervalTicks = 900` ticks at 30 Hz), the oldest uncollected paint can is relocated
//   to a fresh random location on the map.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "experiments/paint/paint_fluid.h"
#include "experiments/paint/paint_trail.h"
#include "physics/collision.h"
#include "vmath.h"

namespace thps::experiments::paint {

inline constexpr size_t kPaintCanCount = 10;
inline constexpr uint32_t kRelocateIntervalTicks = 900;  // 30 seconds at fixed 30 Hz
inline constexpr float kCanHoverHeight = 82.0f;          // floating noticeably above the floor for the 3x can + box
inline constexpr float kCanPickupRadius = 96.0f;         // generous pickup radius matching the 3x can + rotating box
inline constexpr float kMinCanSpacing = 260.0f;          // preferred minimum spacing between active cans
inline constexpr float kMinSkaterRespawnDist = 200.0f;   // preferred distance from skater when spawning new can

struct PaintCan {
  Vec3 pos;              // Y-up world center of the floating paint can
  uint8_t color = 0;     // index into kPalette (0..kPaletteCount-1)
  uint32_t spawn_tick = 0;
  float phase = 0.0f;    // deterministic bob/spin phase offset
};

struct PaintCanEvent {
  Vec3 pos;
  uint8_t color = 0;
};

class PaintCanManager {
 public:
  // Extracts valid skateable spawn candidates from `world` and spawns up to `kPaintCanCount` (10) initial cans.
  void init(const phys::CollisionWorld& world, Vec3 skater_pos = {0.0f, 0.0f, 0.0f}, bool has_skater = false) {
    cans_.clear();
    candidates_.clear();
    collected_count_ = 0;
    relocated_count_ = 0;
    sim_ticks_ = 0;
    relocate_timer_ = 0;
    have_prev_skater_[0] = have_prev_skater_[1] = false;
    rng_ = 0xC4A71E55u;

    build_candidates(world);
    if (candidates_.empty()) return;

    for (size_t i = 0; i < kPaintCanCount; ++i) {
      PaintCan c;
      if (pick_spawn_spot(skater_pos, has_skater, /*skip_index=*/kPaintCanCount, &c.pos)) {
        c.color = static_cast<uint8_t>((i + (next_u32() % kPaletteCount)) % kPaletteCount);
        c.spawn_tick = 0;
        c.phase = rand_unit() * 6.2831853f;
        cans_.push_back(c);
      }
    }
  }

  // Advances 1 fixed 30 Hz tick:
  // 1) Checks skater sweep against all active paint cans; collected cans trigger `FluidSim::explode_at(...)`
  //    and immediately respawn at a fresh random location.
  // 2) Every 30 seconds (`kRelocateIntervalTicks`), relocates one paint can (the oldest uncollected one)
  //    to a new random location.
  // Returns the list of explosions triggered on this tick (useful for tests/HUD feedback).
  std::vector<PaintCanEvent> tick(Vec3 skater_pos, const phys::CollisionWorld* world, FluidSim* fluid) {
    return tick_players(skater_pos, nullptr, world, fluid);
  }

  std::vector<PaintCanEvent> tick_players(Vec3 skater1_pos, const Vec3* skater2_pos,
                                          const phys::CollisionWorld* world, FluidSim* fluid) {
    std::vector<PaintCanEvent> hits;
    if (cans_.empty()) return hits;

    ++sim_ticks_;

    const Vec3 cur_pos[2] = {skater1_pos, skater2_pos ? *skater2_pos : Vec3{0.0f, 0.0f, 0.0f}};
    const int n_players = skater2_pos ? 2 : 1;
    Vec3 seg_a[2];
    for (int p = 0; p < n_players; ++p) {
      seg_a[p] = have_prev_skater_[p] ? prev_skater_pos_[p] : cur_pos[p];
      const Vec3 delta = cur_pos[p] - seg_a[p];
      if (dot(delta, delta) > kFluidTeleport * kFluidTeleport) seg_a[p] = cur_pos[p];
      prev_skater_pos_[p] = cur_pos[p];
      have_prev_skater_[p] = true;
    }
    if (!skater2_pos) have_prev_skater_[1] = false;

    const float r2 = kCanPickupRadius * kCanPickupRadius;
    for (size_t i = 0; i < cans_.size(); ++i) {
      int hit_by = -1;
      for (int p = 0; p < n_players; ++p) {
        if (dist_sq_point_segment(cans_[i].pos, seg_a[p], cur_pos[p]) <= r2) {
          hit_by = p;
          break;
        }
      }
      if (hit_by >= 0) {
        const PaintCan popped = cans_[i];
        hits.push_back({popped.pos, popped.color});
        ++collected_count_;

        if (fluid) {
          fluid->explode_at(popped.pos, popped.color, world);
        }

        Vec3 new_pos = popped.pos;
        if (pick_spawn_spot(cur_pos[hit_by], true, i, &new_pos)) {
          cans_[i].pos = new_pos;
        }
        cans_[i].color = static_cast<uint8_t>(next_u32() % kPaletteCount);
        cans_[i].spawn_tick = sim_ticks_;
        cans_[i].phase = rand_unit() * 6.2831853f;
      }
    }

    // Every 30 seconds (900 ticks), relocate one paint can (the oldest uncollected can) to a fresh random spot.
    ++relocate_timer_;
    if (relocate_timer_ >= kRelocateIntervalTicks) {
      relocate_timer_ = 0;
      size_t oldest = 0;
      for (size_t i = 1; i < cans_.size(); ++i) {
        if (cans_[i].spawn_tick < cans_[oldest].spawn_tick) oldest = i;
      }
      Vec3 new_pos = cans_[oldest].pos;
      if (pick_spawn_spot(skater1_pos, true, oldest, &new_pos)) {
        cans_[oldest].pos = new_pos;
      }
      cans_[oldest].color = static_cast<uint8_t>(next_u32() % kPaletteCount);
      cans_[oldest].spawn_tick = sim_ticks_;
      cans_[oldest].phase = rand_unit() * 6.2831853f;
      ++relocated_count_;
    }

    return hits;
  }

  void clear() {
    cans_.clear();
    candidates_.clear();
    collected_count_ = 0;
    relocated_count_ = 0;
    sim_ticks_ = 0;
    relocate_timer_ = 0;
    have_prev_skater_[0] = have_prev_skater_[1] = false;
  }

  const std::vector<PaintCan>& cans() const { return cans_; }
  size_t active_count() const { return cans_.size(); }
  size_t candidate_count() const { return candidates_.size(); }
  uint64_t collected_count() const { return collected_count_; }
  uint64_t relocated_count() const { return relocated_count_; }
  uint32_t sim_ticks() const { return sim_ticks_; }
  uint32_t ticks_until_relocate() const {
    return relocate_timer_ < kRelocateIntervalTicks ? (kRelocateIntervalTicks - relocate_timer_) : 0u;
  }
  float seconds_until_relocate() const {
    return static_cast<float>(ticks_until_relocate()) / 30.0f;
  }

 private:
  static float dist_sq_point_segment(Vec3 p, Vec3 a, Vec3 b) {
    const Vec3 ab = b - a;
    const float ab2 = dot(ab, ab);
    if (ab2 < 1e-6f) {
      const Vec3 d = p - a;
      return dot(d, d);
    }
    const float t = std::clamp(dot(p - a, ab) / ab2, 0.0f, 1.0f);
    const Vec3 q = a + ab * t;
    const Vec3 d = p - q;
    return dot(d, d);
  }

  void build_candidates(const phys::CollisionWorld& world) {
    const auto& faces = world.faces();
    if (faces.empty()) return;

    auto face_pt = [](const phys::Face& f, int k) -> Vec3 {
      return {static_cast<float>(f.v[k][0]), -static_cast<float>(f.v[k][1]), static_cast<float>(f.v[k][2])};
    };

    auto try_add = [&](Vec3 surface_pos) {
      // Ensure reasonable headroom so the raised 3x can + box don't clip into low ceilings/crawlspaces.
      const Vec3 probe_lo = {surface_pos.x, surface_pos.y + 8.0f, surface_pos.z};
      const Vec3 probe_hi = {surface_pos.x, surface_pos.y + 150.0f, surface_pos.z};
      phys::Hit ceil_hit;
      if (world.line(yup_to_ps1_q12(probe_lo), yup_to_ps1_q12(probe_hi), phys::Query::Bullet, &ceil_hit) && !ceil_hit.air()) {
        return;
      }
      candidates_.push_back({surface_pos.x, surface_pos.y + kCanHoverHeight, surface_pos.z});
    };

    for (const phys::Face& f : faces) {
      // Skip non-collidable, trigger, invisible air, non-skateable, and hidden faces.
      if ((f.flags2 & (0x0001u | 0x0002u | 0x0040u | 0x0100u)) != 0) continue;
      if (world.is_hidden(f.tag)) continue;
      // PS1 +Y is down, so upward-facing floors and skateable ramps have n[1] <= -2400 (ny >= ~0.586).
      if (f.n[1] > -2400) continue;

      const Vec3 p0 = face_pt(f, 0);
      const Vec3 p1 = face_pt(f, 1);
      const Vec3 p2 = face_pt(f, 2);
      if (f.triangle) {
        const Vec3 e1 = p1 - p0;
        const Vec3 e2 = p2 - p0;
        const Vec3 cr = cross(e1, e2);
        const float area = 0.5f * std::sqrt(dot(cr, cr));
        if (area < 600.0f) continue;  // skip tiny slivers
        const Vec3 c = (p0 + p1 + p2) * (1.0f / 3.0f);
        try_add(c);
        if (area > 45000.0f) {
          try_add((c + p0) * 0.5f);
          try_add((c + p1) * 0.5f);
          try_add((c + p2) * 0.5f);
        }
      } else {
        // Quad corners in Face::v are (v0, v1, v3, v2) around the perimeter.
        const Vec3 p3 = face_pt(f, 3);
        const Vec3 e1 = p1 - p0;
        const Vec3 e2 = p2 - p0;
        const Vec3 cr = cross(e1, e2);
        const float area = std::sqrt(dot(cr, cr));
        if (area < 600.0f) continue;
        const Vec3 c = (p0 + p1 + p2 + p3) * 0.25f;
        try_add(c);
        if (area > 40000.0f) {
          // Sample 4x4 interior points on large floors so even single-face test levels get plenty of spread.
          const int grid_n = area > 200000.0f ? 4 : 2;
          for (int gx = 0; gx < grid_n; ++gx) {
            const float u = (static_cast<float>(gx) + 0.5f) / static_cast<float>(grid_n);
            for (int gz = 0; gz < grid_n; ++gz) {
              const float v = (static_cast<float>(gz) + 0.5f) / static_cast<float>(grid_n);
              const Vec3 top = p0 + (p1 - p0) * u;
              const Vec3 bot = p2 + (p3 - p2) * u;
              try_add(top + (bot - top) * v);
            }
          }
        }
      }
    }
  }

  bool pick_spawn_spot(Vec3 skater_pos, bool has_skater, size_t skip_index, Vec3* out) {
    if (candidates_.empty()) return false;

    const float min_can2 = kMinCanSpacing * kMinCanSpacing;
    const float min_sk2 = kMinSkaterRespawnDist * kMinSkaterRespawnDist;
    const Vec3 old_pos = (skip_index < cans_.size()) ? cans_[skip_index].pos : Vec3{0.0f, 0.0f, 0.0f};
    const bool avoid_old = skip_index < cans_.size();

    // Try up to 48 random candidates preferring good spread away from skater, other cans, and previous spot.
    Vec3 best = candidates_[next_u32() % candidates_.size()];
    float best_score = -1.0f;

    const int attempts = std::min<int>(48, static_cast<int>(candidates_.size()) * 2 + 8);
    for (int a = 0; a < attempts; ++a) {
      const Vec3 cand = candidates_[next_u32() % candidates_.size()];

      float nearest_other2 = 1e30f;
      for (size_t i = 0; i < cans_.size(); ++i) {
        if (i == skip_index) continue;
        const Vec3 d = cand - cans_[i].pos;
        nearest_other2 = std::min(nearest_other2, dot(d, d));
      }

      float skater2 = 1e30f;
      if (has_skater) {
        const Vec3 ds = cand - skater_pos;
        skater2 = dot(ds, ds);
      }

      float old2 = 1e30f;
      if (avoid_old) {
        const Vec3 dp = cand - old_pos;
        old2 = dot(dp, dp);
      }

      if (nearest_other2 >= min_can2 && (!has_skater || skater2 >= min_sk2) && (!avoid_old || old2 >= 6400.0f)) {
        *out = cand;
        return true;
      }

      const float score = std::min({nearest_other2, skater2, old2});
      if (score > best_score) {
        best_score = score;
        best = cand;
      }
    }

    *out = best;
    return true;
  }

  uint32_t next_u32() {
    uint32_t x = rng_;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    rng_ = x;
    return x;
  }
  float rand_unit() { return static_cast<float>(next_u32() & 0xFFFFu) / 65535.0f; }

  std::vector<Vec3> candidates_;
  std::vector<PaintCan> cans_;
  uint64_t collected_count_ = 0;
  uint64_t relocated_count_ = 0;
  uint32_t sim_ticks_ = 0;
  uint32_t relocate_timer_ = 0;
  uint32_t rng_ = 0xC4A71E55u;
  Vec3 prev_skater_pos_[2] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
  bool have_prev_skater_[2] = {false, false};
};

}  // namespace thps::experiments::paint
