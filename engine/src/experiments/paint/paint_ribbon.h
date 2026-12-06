// THPS-Paint ribbon geometry and surface helpers (no GL, no SDL, no disc):
// - filters paintable surfaces (ground, rail, wallride; not airborne)
// - places dabs on the surface under the board along the skater's surface normal
// - collapses collinear dabs in O(N) while preserving turns, ramps, speed-width changes and colour transitions
// - emits speed-scaled core + brighter edge FxLine prisms bounded by a strict segment budget
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <vector>

#include "experiments/paint/paint_trail.h"
#include "physics/skater.h"
#include "vmath.h"

namespace thps::experiments::paint {

inline constexpr float kGroundOriginHeight = 30.0f;  // skater origin hovers 30 units along s.up from ground/wall
inline constexpr float kRailOriginHeight = 25.0f;    // skater origin hovers 25 units above a rail
inline constexpr float kSurfaceLift = 2.0f;          // small offset above the surface to avoid z-fighting

// Speed-to-width mapping (world units per 30 Hz tick -> FxLine half-width).
inline constexpr float kSpeedMin = 10.0f;
inline constexpr float kSpeedMax = 75.0f;
inline constexpr float kCoreHalfWidthMin = 2.2f;
inline constexpr float kCoreHalfWidthMax = 5.4f;
inline constexpr float kEdgeHalfWidthMin = 0.9f;
inline constexpr float kEdgeHalfWidthMax = 1.6f;
inline constexpr float kEdgeBrighten = 0.55f;        // mixes kPalette RGB toward white for the bright border

// Collinear dab merge thresholds (O(N) ray-deviation bound).
inline constexpr float kMergePosEps = 1.25f;         // max perpendicular drift from anchor ray (world units)
inline constexpr float kMergeDirCos = 0.998f;        // ~3.6 degrees
inline constexpr float kMergeNormalCos = 0.995f;     // ~5.7 degrees (preserves ramp transitions)
inline constexpr float kMergeSpeedEps = 5.0f;        // world units/tick (preserves speed-driven width changes)
inline constexpr float kMaxMergedLength = 480.0f;    // max length of a single merged ribbon segment

// Hard cap on rendered ribbon segments (3 FxLines per segment: core + 2 bright edges).
// Tuned via 600-frame GLES 3.0 benchmark (see HANDBACK.md): 768 segments (2,304 FxLines) adds ~0.27 ms/frame on desktop
// (leaving >3x margin for <1 ms on a mid laptop GPU) while collinear merging stretches it across ~2,400+ realistic dabs.
inline constexpr size_t kDefaultMaxSegments = 768;

inline bool is_paint_surface(phys::State st) {
  return st == phys::kGround || st == phys::kOnRail || st == phys::kWallride;
}

inline Vec3 safe_normalize(Vec3 v, Vec3 fallback) {
  const float len2 = dot(v, v);
  if (len2 < 1e-8f) return fallback;
  return v * (1.0f / std::sqrt(len2));
}

// Converts skater position + PS1 Q4.12 +Y-down surface normal into the Y-up dab position and unit normal.
inline void surface_dab_pose(Vec3 skater_pos, phys::Vec3i up_q12, phys::State st, Vec3* out_pos, Vec3* out_normal) {
  if (st == phys::kOnRail) {
    const Vec3 n{0.0f, 1.0f, 0.0f};
    if (out_normal) *out_normal = n;
    if (out_pos) *out_pos = {skater_pos.x, skater_pos.y - (kRailOriginHeight - kSurfaceLift), skater_pos.z};
    return;
  }
  const Vec3 raw_n{static_cast<float>(up_q12.x) / 4096.0f, -static_cast<float>(up_q12.y) / 4096.0f,
                   static_cast<float>(up_q12.z) / 4096.0f};
  const Vec3 n = safe_normalize(raw_n, Vec3{0.0f, 1.0f, 0.0f});
  if (out_normal) *out_normal = n;
  if (out_pos) *out_pos = skater_pos - n * (kGroundOriginHeight - kSurfaceLift);
}

inline float speed_factor(float speed) {
  if (speed <= kSpeedMin) return 0.0f;
  if (speed >= kSpeedMax) return 1.0f;
  return (speed - kSpeedMin) / (kSpeedMax - kSpeedMin);
}

inline float ribbon_core_half_width(float speed) {
  return kCoreHalfWidthMin + speed_factor(speed) * (kCoreHalfWidthMax - kCoreHalfWidthMin);
}

inline float ribbon_edge_half_width(float speed) {
  return kEdgeHalfWidthMin + speed_factor(speed) * (kEdgeHalfWidthMax - kEdgeHalfWidthMin);
}

inline void palette_rgb(uint8_t color_idx, float out[3]) {
  const size_t idx = static_cast<size_t>(color_idx) % kPaletteCount;
  for (int k = 0; k < 3; ++k) out[k] = static_cast<float>(kPalette[idx][k]) / 255.0f;
}

inline void brighter_edge_rgb(uint8_t color_idx, float out[3]) {
  palette_rgb(color_idx, out);
  for (int k = 0; k < 3; ++k) out[k] = out[k] + (1.0f - out[k]) * kEdgeBrighten;
}

// Reusable scratch buffers so rebuilding the ribbon does not allocate repeatedly.
struct RibbonScratch {
  struct KeptVertex {
    size_t dab_idx = 0;
    uint32_t stroke = 0;
  };
  struct EdgePts {
    Vec3 left;
    Vec3 right;
    float core_w = 0;
    float edge_w = 0;
  };
  std::vector<KeptVertex> kept;
  std::vector<EdgePts> edges;
};

struct RibbonStats {
  size_t input_dabs = 0;
  size_t simplified_segments = 0;
  size_t emitted_segments = 0;
  size_t fx_lines = 0;
};

// Simplifies collinear dabs in O(N) and builds `out` FxLine prisms (core + left/right bright edge per segment).
// Bounded to at most `max_segments * 3` FxLines, keeping the newest segments when the cap is reached.
inline RibbonStats build_ribbon_fx(const std::deque<Dab>& dabs, std::vector<FxLine>& out, RibbonScratch& scratch,
                                   size_t max_segments = kDefaultMaxSegments) {
  out.clear();
  scratch.kept.clear();
  RibbonStats stats;
  stats.input_dabs = dabs.size();
  if (dabs.size() < 2 || max_segments == 0) return stats;

  auto pos_of = [&](size_t idx) -> Vec3 { return {dabs[idx].x, dabs[idx].y, dabs[idx].z}; };
  auto norm_of = [&](size_t idx) -> Vec3 { return safe_normalize({dabs[idx].nx, dabs[idx].ny, dabs[idx].nz}, {0.0f, 1.0f, 0.0f}); };

  // Pass 1: O(N) collinear merge within each stroke.
  size_t i = 0;
  while (i < dabs.size()) {
    const uint32_t stroke = dabs[i].stroke;
    size_t run_end = i;
    while (run_end + 1 < dabs.size() && dabs[run_end + 1].stroke == stroke) ++run_end;
    if (run_end == i) {
      i = run_end + 1;
      continue;
    }

    size_t anchor = i;
    scratch.kept.push_back({anchor, stroke});
    bool have_ray = false;
    Vec3 ray_dir{0.0f, 0.0f, 1.0f};
    Vec3 anchor_pos = pos_of(anchor);
    Vec3 anchor_n = norm_of(anchor);

    for (size_t j = i + 1; j <= run_end; ++j) {
      if (j == run_end) {
        scratch.kept.push_back({j, stroke});
        break;
      }

      if (!have_ray) {
        const Vec3 step = pos_of(j) - anchor_pos;
        const float len2 = dot(step, step);
        if (len2 > 1e-6f) {
          ray_dir = step * (1.0f / std::sqrt(len2));
          have_ray = true;
        }
      }

      bool can_skip = have_ray;
      if (can_skip) {
        const Dab& da = dabs[anchor];
        const Dab& dj = dabs[j];
        const Dab& dn = dabs[j + 1];
        if (dj.color != da.color || dn.color != da.color) {
          can_skip = false;
        } else if (std::fabs(dj.speed - da.speed) > kMergeSpeedEps || std::fabs(dn.speed - da.speed) > kMergeSpeedEps) {
          can_skip = false;
        } else if (dot(anchor_n, norm_of(j)) < kMergeNormalCos || dot(anchor_n, norm_of(j + 1)) < kMergeNormalCos) {
          can_skip = false;
        } else {
          const Vec3 pj = pos_of(j);
          const Vec3 pn = pos_of(j + 1);
          const Vec3 full = pn - anchor_pos;
          const float full_len2 = dot(full, full);
          const Vec3 next_seg = pn - pj;
          const float next_len2 = dot(next_seg, next_seg);
          if (full_len2 > kMaxMergedLength * kMaxMergedLength || next_len2 < 1e-6f) {
            can_skip = false;
          } else {
            const float proj = dot(full, ray_dir);
            const Vec3 next_dir = next_seg * (1.0f / std::sqrt(next_len2));
            const float dir_cos = dot(next_dir, ray_dir);
            const Vec3 perp = full - ray_dir * proj;
            if (proj <= 0.0f || dir_cos < kMergeDirCos || dot(perp, perp) > kMergePosEps * kMergePosEps) {
              can_skip = false;
            }
          }
        }
      }

      if (!can_skip) {
        scratch.kept.push_back({j, stroke});
        anchor = j;
        anchor_pos = pos_of(anchor);
        anchor_n = norm_of(anchor);
        have_ray = false;
      }
    }

    i = run_end + 1;
  }

  // Count simplified segments and find start index to honour `max_segments` (keeping newest).
  size_t total_segs = 0;
  for (size_t k = 1; k < scratch.kept.size(); ++k) {
    if (scratch.kept[k].stroke == scratch.kept[k - 1].stroke) ++total_segs;
  }
  stats.simplified_segments = total_segs;
  if (total_segs == 0) return stats;

  size_t segs_to_skip = total_segs > max_segments ? (total_segs - max_segments) : 0;

  // Pass 2: compute smooth lateral edge points at every kept vertex.
  const size_t nv = scratch.kept.size();
  scratch.edges.resize(nv);
  for (size_t k = 0; k < nv; ++k) {
    const size_t idx = scratch.kept[k].dab_idx;
    const uint32_t st = scratch.kept[k].stroke;
    const bool has_prev = k > 0 && scratch.kept[k - 1].stroke == st;
    const bool has_next = k + 1 < nv && scratch.kept[k + 1].stroke == st;

    Vec3 tan{0.0f, 0.0f, 1.0f};
    const Vec3 pk = pos_of(idx);
    if (has_prev && has_next) {
      const Vec3 d0 = safe_normalize(pk - pos_of(scratch.kept[k - 1].dab_idx), {0.0f, 0.0f, 1.0f});
      const Vec3 d1 = safe_normalize(pos_of(scratch.kept[k + 1].dab_idx) - pk, d0);
      tan = safe_normalize(d0 + d1, d1);
    } else if (has_next) {
      tan = safe_normalize(pos_of(scratch.kept[k + 1].dab_idx) - pk, {0.0f, 0.0f, 1.0f});
    } else if (has_prev) {
      tan = safe_normalize(pk - pos_of(scratch.kept[k - 1].dab_idx), {0.0f, 0.0f, 1.0f});
    }

    const Vec3 nk = norm_of(idx);
    Vec3 side = cross(tan, nk);
    if (dot(side, side) < 1e-6f) side = cross(tan, Vec3{0.0f, 1.0f, 0.0f});
    if (dot(side, side) < 1e-6f) side = cross(tan, Vec3{1.0f, 0.0f, 0.0f});
    side = safe_normalize(side, Vec3{1.0f, 0.0f, 0.0f});

    const float cw = ribbon_core_half_width(dabs[idx].speed);
    const float ew = ribbon_edge_half_width(dabs[idx].speed);
    const float off = cw + ew * 0.65f;
    scratch.edges[k] = {pk + side * off, pk - side * off, cw, ew};
  }

  // Pass 3: emit core + left/right bright edge FxLines for kept segments within budget.
  const size_t emit_target = total_segs - segs_to_skip;
  out.reserve(emit_target * 3);
  for (size_t k = 1; k < nv; ++k) {
    if (scratch.kept[k].stroke != scratch.kept[k - 1].stroke) continue;
    if (segs_to_skip > 0) {
      --segs_to_skip;
      continue;
    }
    const size_t i0 = scratch.kept[k - 1].dab_idx;
    const size_t i1 = scratch.kept[k].dab_idx;
    const Vec3 a = pos_of(i0);
    const Vec3 b = pos_of(i1);
    const Vec3 diff = b - a;
    if (dot(diff, diff) < 1e-4f) continue;

    const uint8_t color_idx = dabs[i1].color;
    const float core_w = 0.5f * (scratch.edges[k - 1].core_w + scratch.edges[k].core_w);
    const float edge_w = 0.5f * (scratch.edges[k - 1].edge_w + scratch.edges[k].edge_w);

    FxLine core;
    core.a = a;
    core.b = b;
    palette_rgb(color_idx, core.rgb);
    core.width = core_w;
    out.push_back(core);

    float edge_rgb[3];
    brighter_edge_rgb(color_idx, edge_rgb);

    FxLine left;
    left.a = scratch.edges[k - 1].left;
    left.b = scratch.edges[k].left;
    for (int c = 0; c < 3; ++c) left.rgb[c] = edge_rgb[c];
    left.width = edge_w;
    out.push_back(left);

    FxLine right;
    right.a = scratch.edges[k - 1].right;
    right.b = scratch.edges[k].right;
    for (int c = 0; c < 3; ++c) right.rgb[c] = edge_rgb[c];
    right.width = edge_w;
    out.push_back(right);

    ++stats.emitted_segments;
  }

  stats.fx_lines = out.size();
  return stats;
}

}  // namespace thps::experiments::paint
