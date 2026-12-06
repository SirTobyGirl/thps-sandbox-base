// THPS-Powerwash deterministic dirt-coating & pressure-washing simulation (no GL, no SDL, no disc):
// - Builds a subdivided grime surface mesh directly from the level's opaque triangles so every ramp,
//   floor, ledge, and wall starts 100% covered in brown-and-grey liquid dirt.
// - Skating over surfaces directly scrubs a clean track beneath the board (with capsule sweep across
//   30 Hz ticks so fast skating never skips gaps), while pressurized water-jet droplets spray from
//   the board (including mid-air and grinds), sweep against CollisionWorld, and wash wherever they hit.
// - Tracks exact surface-area-weighted clean percentage and dirty 1024-vertex chunks for O(1) GPU updates.
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "physics/collision.h"
#include "physics/scoring.h"
#include "physics/skater.h"
#include "scene.h"
#include "vmath.h"

namespace thps::experiments::powerwash {

inline constexpr float kTargetMaxEdge = 56.0f;       // subdivide PS1 triangles larger than ~1.5 board lengths
inline constexpr int kMaxSubdivDepth = 3;            // up to 4^3 = 64 sub-tris per giant triangle
inline constexpr size_t kMaxGrimeTriangles = 180000; // memory/perf cap on very large levels
inline constexpr float kWashGridCell = 64.0f;        // spatial hash bucket size (world units)
inline constexpr size_t kDirtChunkVerts = 1024;      // chunk granularity for incremental glBufferSubData
inline constexpr size_t kMaxWaterDrops = 384;
inline constexpr uint16_t kMaxDropAge = 65;          // ~2.2 seconds at 30 Hz
inline constexpr float kWaterGravity = 3.2f;         // world units / tick^2
inline constexpr float kWaterAirDrag = 0.98f;
inline constexpr float kTeleportThreshold = 400.0f;

inline constexpr int kNozzlePresetCount = 3;
inline constexpr std::array<const char*, kNozzlePresetCount> kNozzleLabels = {"NARROW", "STANDARD", "WIDE"};
inline constexpr std::array<float, kNozzlePresetCount> kNozzleScales = {0.72f, 1.0f, 1.40f};

struct GrimeStaticVertex {
  float pos[3];
  float normal[3];
};

struct WaterDrop {
  Vec3 pos;
  Vec3 prev_pos;
  Vec3 vel;
  float radius = 5.5f;
  float wash_radius = 44.0f;
  float seed = 0.0f;
  uint16_t age = 0;
};

struct WashScoreInput {
  int32_t combo_base = 0;
  int32_t combo_tricks = 0;
  int32_t combo_spins = 0;
  int32_t total_score = 0;
  int32_t landed_bank = 0;
  bool special_active = false;
};

inline WashScoreInput wash_score_from(const phys::Scoring& sc) {
  WashScoreInput in;
  in.combo_base = sc.unmultiplied_sum();
  in.combo_tricks = sc.queue_count;
  in.combo_spins = sc.num_180_spins;
  in.total_score = sc.total_score;
  in.landed_bank = sc.landed_bank;
  in.special_active = sc.special_active_timer > 0;
  return in;
}

struct WashProfile {
  float intensity = 0.0f;      // 0.0 cruising .. 2.0 big combo + special
  float psi_scale = 1.0f;      // 1.0x .. 3.0x displayed in HUD
  float radius_scale = 1.0f;   // 1.0 .. 1.75 wash width multiplier
  int extra_drops = 0;         // 0..3 extra water jet drops per tick
};

inline WashProfile compute_wash_profile(const WashScoreInput& in) {
  WashProfile p;
  const int32_t n = std::max<int32_t>(0, in.combo_tricks);
  const int32_t s = std::max<int32_t>(0, in.combo_spins);
  const int32_t base = std::max<int32_t>(0, in.combo_base);
  float combo_mult = 0.0f;
  int32_t combo_score = 0;
  if (n > 0) {
    const int32_t half_mult = s < 3 ? (2 * n + s) : (2 * n + 2 * s - 2);
    combo_mult = static_cast<float>(half_mult) * 0.5f;
    combo_score = phys::Scoring::combo_score_of(base, n, s);
  } else if (in.landed_bank > 0) {
    combo_score = in.landed_bank / 2;
  }

  const float mult_term = std::clamp((combo_mult - 1.0f) / 6.0f, 0.0f, 1.2f);
  const float pts_term =
      combo_score > 0 ? std::clamp(std::log2(1.0f + static_cast<float>(combo_score) / 600.0f) / 4.5f, 0.0f, 1.2f) : 0.0f;
  const float special_term = in.special_active ? 0.35f : 0.0f;
  p.intensity = std::clamp(mult_term * 0.45f + pts_term * 0.55f + special_term, 0.0f, 2.0f);
  p.psi_scale = 1.0f + p.intensity;
  p.radius_scale = 1.0f + p.intensity * 0.375f;
  p.extra_drops = std::clamp(static_cast<int>(std::floor(p.intensity * 1.6f)), 0, 3);
  return p;
}

inline Vec3 pw_safe_norm(Vec3 v, Vec3 fallback) {
  const float len2 = dot(v, v);
  if (len2 < 1e-8f) return fallback;
  return v * (1.0f / std::sqrt(len2));
}

inline Vec3 pw_ps1_q12_to_yup(phys::Vec3i p) {
  return {static_cast<float>(p.x) / 4096.0f, -static_cast<float>(p.y) / 4096.0f, static_cast<float>(p.z) / 4096.0f};
}

inline phys::Vec3i pw_yup_to_ps1_q12(Vec3 p) {
  auto clamp_coord = [](float v) { return std::clamp(v, -400000.0f, 400000.0f); };
  return {
      static_cast<int32_t>(std::lround(clamp_coord(p.x) * 4096.0f)),
      static_cast<int32_t>(std::lround(-clamp_coord(p.y) * 4096.0f)),
      static_cast<int32_t>(std::lround(clamp_coord(p.z) * 4096.0f)),
  };
}

inline uint64_t pack_grid_cell(int64_t gx, int64_t gy, int64_t gz) {
  const uint64_t ux = static_cast<uint64_t>(gx) & 0x1FFFFFu;
  const uint64_t uy = static_cast<uint64_t>(gy) & 0x1FFFFFu;
  const uint64_t uz = static_cast<uint64_t>(gz) & 0x1FFFFFu;
  return ux | (uy << 21) | (uz << 42);
}

inline uint64_t pack_weld_key(Vec3 p, Vec3 n) {
  const int64_t qx = static_cast<int64_t>(std::llround(p.x * 2.0f));
  const int64_t qy = static_cast<int64_t>(std::llround(p.y * 2.0f));
  const int64_t qz = static_cast<int64_t>(std::llround(p.z * 2.0f));
  const float ax = std::fabs(n.x), ay = std::fabs(n.y), az = std::fabs(n.z);
  uint64_t nb = 0;
  if (ay >= ax && ay >= az) nb = n.y >= 0.0f ? 0u : 1u;
  else if (ax >= az) nb = n.x >= 0.0f ? 2u : 3u;
  else nb = n.z >= 0.0f ? 4u : 5u;
  const uint64_t ux = static_cast<uint64_t>(qx) & 0xFFFFFu;
  const uint64_t uy = static_cast<uint64_t>(qy) & 0xFFFFFu;
  const uint64_t uz = static_cast<uint64_t>(qz) & 0xFFFFFu;
  return ux | (uy << 20) | (uz << 40) | (nb << 60);
}

struct ControlAction {
  bool toggled = false;
  bool reset_dirt = false;
  bool nozzle_changed = false;
};

class PowerwashControls {
 public:
  ControlAction update(bool p_down, bool o_down, bool lbracket_down, bool rbracket_down) {
    ControlAction a;
    if (p_down && !prev_p_) {
      washing_ = !washing_;
      a.toggled = true;
    }
    if (o_down && !prev_o_) {
      a.reset_dirt = true;
    }
    if (lbracket_down && !prev_lb_) {
      nozzle_ = (nozzle_ + kNozzlePresetCount - 1) % kNozzlePresetCount;
      a.nozzle_changed = true;
    }
    if (rbracket_down && !prev_rb_) {
      nozzle_ = (nozzle_ + 1) % kNozzlePresetCount;
      a.nozzle_changed = true;
    }
    prev_p_ = p_down;
    prev_o_ = o_down;
    prev_lb_ = lbracket_down;
    prev_rb_ = rbracket_down;
    return a;
  }

  bool washing() const { return washing_; }
  int nozzle_preset() const { return nozzle_; }
  const char* nozzle_label() const { return kNozzleLabels[static_cast<size_t>(nozzle_)]; }
  float nozzle_scale() const { return kNozzleScales[static_cast<size_t>(nozzle_)]; }

 private:
  bool washing_ = true;
  int nozzle_ = 1;  // STANDARD
  bool prev_p_ = false;
  bool prev_o_ = false;
  bool prev_lb_ = false;
  bool prev_rb_ = false;
};

class PowerwashSim {
 public:
  // Builds the washable grime mesh from arbitrary triangle arrays (used by headless tests and Scene loader).
  void build_from_mesh(std::span<const ThpsVertex> verts, std::span<const uint32_t> indices,
                       std::span<const ThpsBatch> batches, const std::unordered_set<uint32_t>* hidden_parts = nullptr) {
    static_verts_.clear();
    indices_.clear();
    dirt_.clear();
    vert_area_.clear();
    grid_.clear();
    dirty_chunks_.clear();
    drops_.clear();
    total_area_ = 0.0;
    cleaned_area_ = 0.0;
    have_prev_board_[0] = have_prev_board_[1] = false;
    prev_landed_bank_[0] = prev_landed_bank_[1] = 0;
    wash_ticks_ = 0;
    ++mesh_epoch_;

    std::unordered_map<uint64_t, uint32_t> weld_map;
    weld_map.reserve(verts.size());

    auto add_or_weld = [&](Vec3 p, Vec3 n) -> uint32_t {
      const uint64_t key = pack_weld_key(p, n);
      const auto it = weld_map.find(key);
      if (it != weld_map.end()) {
        // Blend normals smoothly across welded co-planar/smooth vertices.
        GrimeStaticVertex& gv = static_verts_[it->second];
        Vec3 blended = pw_safe_norm({gv.normal[0] + n.x, gv.normal[1] + n.y, gv.normal[2] + n.z}, n);
        gv.normal[0] = blended.x;
        gv.normal[1] = blended.y;
        gv.normal[2] = blended.z;
        return it->second;
      }
      const uint32_t idx = static_cast<uint32_t>(static_verts_.size());
      static_verts_.push_back({{p.x, p.y, p.z}, {n.x, n.y, n.z}});
      weld_map.emplace(key, idx);
      return idx;
    };

    auto emit_tri = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 n) {
      const Vec3 e1 = b - a;
      const Vec3 e2 = c - a;
      const Vec3 cr = cross(e1, e2);
      const float area = 0.5f * std::sqrt(dot(cr, cr));
      if (area < 1e-2f) return;

      const uint32_t ia = add_or_weld(a, n);
      const uint32_t ib = add_or_weld(b, n);
      const uint32_t ic = add_or_weld(c, n);
      if (ia == ib || ib == ic || ic == ia) return;

      indices_.push_back(ia);
      indices_.push_back(ib);
      indices_.push_back(ic);

      if (vert_area_.size() < static_verts_.size()) vert_area_.resize(static_verts_.size(), 0.0f);
      const float share = area / 3.0f;
      vert_area_[ia] += share;
      vert_area_[ib] += share;
      vert_area_[ic] += share;
      total_area_ += static_cast<double>(area);
    };

    // Iterative stack-based subdivision (deterministic, no recursion depth surprises).
    struct SubTri {
      Vec3 a, b, c;
      int depth;
    };
    std::vector<SubTri> stack;
    stack.reserve(64);

    for (const ThpsBatch& batch : batches) {
      if (batch.blend != THPS_BLEND_OPAQUE) continue;
      const size_t first = static_cast<size_t>(batch.first_index);
      const size_t end = std::min(first + static_cast<size_t>(batch.index_count), indices.size());
      for (size_t i = first; i + 2 < end; i += 3) {
        if (indices_.size() / 3 >= kMaxGrimeTriangles) break;
        const uint32_t i0 = indices[i + 0];
        const uint32_t i1 = indices[i + 1];
        const uint32_t i2 = indices[i + 2];
        if (i0 >= verts.size() || i1 >= verts.size() || i2 >= verts.size()) continue;
        if (hidden_parts && (hidden_parts->count(verts[i0].part) || hidden_parts->count(verts[i1].part) || hidden_parts->count(verts[i2].part))) {
          continue;
        }
        const Vec3 p0{verts[i0].pos[0], verts[i0].pos[1], verts[i0].pos[2]};
        const Vec3 p1{verts[i1].pos[0], verts[i1].pos[1], verts[i1].pos[2]};
        const Vec3 p2{verts[i2].pos[0], verts[i2].pos[1], verts[i2].pos[2]};
        // Renderer uses GL_CW front faces in THPS's left-handed Y-up world (+X right, +Y up, +Z fwd),
        // so cross(p1 - p0, p2 - p0) is the outward front-face normal.
        const Vec3 raw_n = cross(p1 - p0, p2 - p0);
        const float n_len2 = dot(raw_n, raw_n);
        if (n_len2 < 1e-4f) continue;
        const Vec3 n = raw_n * (1.0f / std::sqrt(n_len2));

        stack.clear();
        stack.push_back({p0, p1, p2, 0});
        while (!stack.empty()) {
          const SubTri t = stack.back();
          stack.pop_back();
          const Vec3 ab = t.b - t.a;
          const Vec3 bc = t.c - t.b;
          const Vec3 ca = t.a - t.c;
          const float max_e2 = std::max({dot(ab, ab), dot(bc, bc), dot(ca, ca)});
          if (t.depth < kMaxSubdivDepth && max_e2 > kTargetMaxEdge * kTargetMaxEdge &&
              (indices_.size() / 3 + stack.size() + 4) <= kMaxGrimeTriangles) {
            const Vec3 mab = (t.a + t.b) * 0.5f;
            const Vec3 mbc = (t.b + t.c) * 0.5f;
            const Vec3 mca = (t.c + t.a) * 0.5f;
            const int nd = t.depth + 1;
            stack.push_back({t.a, mab, mca, nd});
            stack.push_back({mab, t.b, mbc, nd});
            stack.push_back({mca, mbc, t.c, nd});
            stack.push_back({mab, mbc, mca, nd});
          } else {
            emit_tri(t.a, t.b, t.c, n);
          }
        }
      }
    }

    if (vert_area_.size() < static_verts_.size()) vert_area_.resize(static_verts_.size(), 0.0f);
    dirt_.assign(static_verts_.size(), 1.0f);
    const size_t num_chunks = (static_verts_.size() + kDirtChunkVerts - 1) / kDirtChunkVerts;
    dirty_chunks_.assign(num_chunks, 1u);
    any_dirt_dirty_ = !static_verts_.empty();

    // Build spatial hash for O(1) washing queries.
    grid_.reserve(static_verts_.size() / 4 + 1);
    for (uint32_t vi = 0; vi < static_verts_.size(); ++vi) {
      const GrimeStaticVertex& v = static_verts_[vi];
      const int64_t gx = static_cast<int64_t>(std::floor(v.pos[0] / kWashGridCell));
      const int64_t gy = static_cast<int64_t>(std::floor(v.pos[1] / kWashGridCell));
      const int64_t gz = static_cast<int64_t>(std::floor(v.pos[2] / kWashGridCell));
      grid_[pack_grid_cell(gx, gy, gz)].push_back(vi);
    }
  }

  void build_from_scene(const Scene& scene) {
    std::unordered_set<uint32_t> hidden_parts;
    const auto hidden = scene.hidden_models();
    if (!hidden.empty()) {
      std::unordered_set<uint32_t> hidden_keys(hidden.begin(), hidden.end());
      const auto owners = scene.owners();
      for (size_t i = 0; i < owners.size(); ++i) {
        if (owners[i].kind == 0 && hidden_keys.count(owners[i].key) != 0) {
          hidden_parts.insert(static_cast<uint32_t>(i + 1));  // ThpsVertex::part is 1-based owner index
        }
      }
    }
    build_from_mesh(scene.vertices(), scene.indices(), scene.batches(), hidden_parts.empty() ? nullptr : &hidden_parts);
  }

  // Re-coats the entire level in fresh dirt (100% dirty, 0% clean).
  void reset_dirt() {
    std::fill(dirt_.begin(), dirt_.end(), 1.0f);
    std::fill(dirty_chunks_.begin(), dirty_chunks_.end(), uint8_t{1});
    any_dirt_dirty_ = !dirt_.empty();
    cleaned_area_ = 0.0;
    drops_.clear();
    have_prev_board_[0] = have_prev_board_[1] = false;
    prev_landed_bank_[0] = prev_landed_bank_[1] = 0;
  }

  // Scrubs dirt off vertices within `radius` of `center`. If `has_normal` is true, gently prefers faces aligned
  // with `normal` outside the inner core so washing one side of a thin wall doesn't bleed through the far side.
  size_t wash_sphere(Vec3 center, Vec3 normal, bool has_normal, float radius, float strength) {
    if (static_verts_.empty() || radius <= 0.0f || strength <= 0.0f) return 0;
    const float r2 = radius * radius;
    const float core_r2 = (radius * 0.45f) * (radius * 0.45f);
    const int64_t min_x = static_cast<int64_t>(std::floor((center.x - radius) / kWashGridCell));
    const int64_t max_x = static_cast<int64_t>(std::floor((center.x + radius) / kWashGridCell));
    const int64_t min_y = static_cast<int64_t>(std::floor((center.y - radius) / kWashGridCell));
    const int64_t max_y = static_cast<int64_t>(std::floor((center.y + radius) / kWashGridCell));
    const int64_t min_z = static_cast<int64_t>(std::floor((center.z - radius) / kWashGridCell));
    const int64_t max_z = static_cast<int64_t>(std::floor((center.z + radius) / kWashGridCell));

    size_t touched = 0;
    for (int64_t gx = min_x; gx <= max_x; ++gx) {
      for (int64_t gy = min_y; gy <= max_y; ++gy) {
        for (int64_t gz = min_z; gz <= max_z; ++gz) {
          const auto it = grid_.find(pack_grid_cell(gx, gy, gz));
          if (it == grid_.end()) continue;
          for (uint32_t vi : it->second) {
            const float cur = dirt_[vi];
            if (cur <= 0.0f) continue;
            const GrimeStaticVertex& v = static_verts_[vi];
            const float dx = v.pos[0] - center.x;
            const float dy = v.pos[1] - center.y;
            const float dz = v.pos[2] - center.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 >= r2) continue;

            if (has_normal && d2 > core_r2) {
              const float nd = v.normal[0] * normal.x + v.normal[1] * normal.y + v.normal[2] * normal.z;
              if (nd < -0.25f) continue;
            }

            const float dist = std::sqrt(d2);
            const float t = 1.0f - (dist / radius);
            // Steep inner scrub so center goes 100% clean immediately, soft feather at outer rim.
            const float falloff = std::clamp(t * 1.45f, 0.0f, 1.0f);
            const float next = std::max(0.0f, cur - strength * falloff);
            if (next < cur) {
              dirt_[vi] = next;
              cleaned_area_ += static_cast<double>(cur - next) * static_cast<double>(vert_area_[vi]);
              dirty_chunks_[vi / kDirtChunkVerts] = 1u;
              any_dirt_dirty_ = true;
              ++touched;
            }
          }
        }
      }
    }
    return touched;
  }

  // Advances powerwashing by one fixed 30 Hz logic tick (`washer_id` 0 or 1 for 2P split screen).
  void tick(Vec3 skater_pos, phys::Vec3i up_q12, phys::Vec3i front_q12, phys::Vec3i vel_q12,
            phys::State state, const phys::CollisionWorld* world, bool washing, float nozzle_scale = 1.0f,
            const WashScoreInput& score = {}, bool step_drops = true, int washer_id = 0) {
    const size_t wid = static_cast<size_t>(washer_id == 1 ? 1 : 0);
    const Vec3 up = pw_safe_norm(pw_ps1_q12_to_yup(up_q12), {0.0f, 1.0f, 0.0f});
    const Vec3 tail_dir = pw_safe_norm(pw_ps1_q12_to_yup(front_q12), {0.0f, 0.0f, -1.0f});
    Vec3 right = cross(up, tail_dir);
    if (dot(right, right) < 1e-6f) right = cross(up, {1.0f, 0.0f, 0.0f});
    right = pw_safe_norm(right, {1.0f, 0.0f, 0.0f});

    const Vec3 skater_vel = pw_ps1_q12_to_yup(vel_q12);
    const float speed = std::sqrt(dot(skater_vel, skater_vel));
    const bool airborne = state == phys::kInAir || state == phys::kInAirVertLock || state == phys::kOnInvisible;
    const WashProfile prof = compute_wash_profile(score);
    if (wid == 0) last_psi_scale_ = prof.psi_scale;

    // Board wheels sit ~28 units below the skater origin (origin is 30 above floor).
    const Vec3 board_pos = skater_pos - up * 28.0f;
    const Vec3 nozzle_pos = skater_pos - up * 20.0f + tail_dir * 12.0f;

    const bool just_landed_combo = score.landed_bank > prev_landed_bank_[wid] && score.landed_bank >= 250;
    prev_landed_bank_[wid] = score.landed_bank;

    if (washing) {
      if (wid == 0) ++wash_ticks_;
      const float base_r = 62.0f * nozzle_scale * prof.radius_scale;

      bool continuous = have_prev_board_[wid];
      float step_dist = 0.0f;
      if (continuous) {
        const Vec3 delta = board_pos - prev_board_pos_[wid];
        step_dist = std::sqrt(dot(delta, delta));
        if (step_dist > kTeleportThreshold) continuous = false;
      }

      // 1. Direct board scrub along the ridden ramp / floor / wallride / rail (swept so fast carving leaves no gaps).
      if (!airborne) {
        const int steps = continuous ? std::clamp(static_cast<int>(std::ceil(step_dist / (base_r * 0.45f))), 1, 8) : 1;
        for (int s = 0; s < steps; ++s) {
          const float f = steps == 1 ? 1.0f : static_cast<float>(s + 1) / static_cast<float>(steps);
          const Vec3 p = continuous ? (prev_board_pos_[wid] + (board_pos - prev_board_pos_[wid]) * f) : board_pos;
          wash_sphere(p, up, true, base_r, 0.85f);
        }
      }

      // 2. Pressurized water spray droplets shooting from the board (washes ramps below in mid-air & walls nearby!).
      const bool should_spray = airborne || speed >= 4.0f || prof.intensity > 0.05f || (wash_ticks_ % 2 == 1);
      if (should_spray) {
        const int drop_n = 2 + prof.extra_drops + (airborne ? 1 : 0);
        for (int k = 0; k < drop_n; ++k) {
          const float fan = rand_signed();
          WaterDrop d;
          d.pos = nozzle_pos + right * (fan * 12.0f * nozzle_scale) + up * (rand_unit() * 3.0f);
          d.prev_pos = d.pos - skater_vel * 0.12f;
          const float back_spd = 7.0f + std::clamp(speed * 0.25f, 0.0f, 12.0f) + rand_unit() * 4.0f;
          const float down_spd = airborne ? (12.0f + rand_unit() * 6.0f) : (7.0f + rand_unit() * 4.0f);
          d.vel = skater_vel * 0.42f + tail_dir * back_spd - up * down_spd + right * (fan * (6.0f + prof.intensity * 5.0f));
          d.radius = (4.0f + rand_unit() * 2.5f) * (0.85f + prof.intensity * 0.2f);
          d.wash_radius = 48.0f * nozzle_scale * prof.radius_scale;
          d.seed = rand_unit() * 6.2831853f;
          d.age = 0;
          push_drop(d);
        }
      }

      // 3. Celebratory radial powerwash blast on stomping a landed combo!
      if (just_landed_combo) {
        const float burst_t = std::clamp(std::log2(1.0f + static_cast<float>(score.landed_bank) / 400.0f) / 5.5f, 0.2f, 1.0f);
        const float blast_r = (95.0f + burst_t * 115.0f) * nozzle_scale;
        wash_sphere(board_pos, up, true, blast_r, 1.0f);

        const int burst_n = 8 + static_cast<int>(std::lround(burst_t * 12.0f));
        for (int k = 0; k < burst_n; ++k) {
          const float ang = (static_cast<float>(k) + rand_unit() * 0.5f) * (6.2831853f / static_cast<float>(burst_n));
          const Vec3 radial = right * std::cos(ang) + tail_dir * std::sin(ang);
          WaterDrop b;
          b.pos = board_pos + up * 8.0f + radial * 8.0f;
          b.prev_pos = board_pos + up * 8.0f;
          b.vel = skater_vel * 0.30f + radial * (14.0f + burst_t * 18.0f) + up * (5.0f + rand_unit() * 6.0f);
          b.radius = 5.5f + burst_t * 3.0f;
          b.wash_radius = 60.0f * nozzle_scale;
          b.seed = rand_unit() * 6.2831853f;
          b.age = 0;
          push_drop(b);
        }
      }

      prev_board_pos_[wid] = board_pos;
      have_prev_board_[wid] = true;
    } else {
      have_prev_board_[wid] = false;
    }

    if (!step_drops) return;

    // 4. Integrate water spray droplets and sweep against CollisionWorld to wash surfaces on impact.
    size_t write = 0;
    for (size_t i = 0; i < drops_.size(); ++i) {
      WaterDrop d = drops_[i];
      ++d.age;
      if (d.age > kMaxDropAge) continue;

      d.prev_pos = d.pos;
      d.vel = d.vel * kWaterAirDrag;
      d.vel.y -= kWaterGravity;
      const Vec3 next_pos = d.pos + d.vel;

      bool hit_surface = false;
      if (world != nullptr && !world->faces().empty()) {
        phys::Hit hit;
        if (world->line(pw_yup_to_ps1_q12(d.prev_pos), pw_yup_to_ps1_q12(next_pos), phys::Query::Bullet, &hit) && !hit.air()) {
          hit_surface = true;
          const Vec3 hit_n = pw_safe_norm(pw_ps1_q12_to_yup(hit.normal), {0.0f, 1.0f, 0.0f});
          const Vec3 hit_p = pw_ps1_q12_to_yup(hit.point);
          wash_sphere(hit_p, hit_n, true, d.wash_radius, 0.72f);
        }
      }

      if (!hit_surface) {
        d.pos = next_pos;
        drops_[write++] = d;
      }
    }
    drops_.resize(write);
  }

  const std::vector<GrimeStaticVertex>& static_verts() const { return static_verts_; }
  const std::vector<uint32_t>& indices() const { return indices_; }
  const std::vector<float>& dirt() const { return dirt_; }
  const std::vector<WaterDrop>& drops() const { return drops_; }
  size_t vertex_count() const { return static_verts_.size(); }
  size_t triangle_count() const { return indices_.size() / 3; }
  size_t drop_count() const { return drops_.size(); }
  uint64_t mesh_epoch() const { return mesh_epoch_; }
  float psi_scale() const { return last_psi_scale_; }

  double clean_percent() const {
    if (total_area_ <= 0.0) return 0.0;
    return std::clamp((cleaned_area_ / total_area_) * 100.0, 0.0, 100.0);
  }

  bool any_dirt_dirty() const { return any_dirt_dirty_; }
  size_t chunk_count() const { return dirty_chunks_.size(); }
  bool is_chunk_dirty(size_t chunk) const { return chunk < dirty_chunks_.size() && dirty_chunks_[chunk] != 0u; }
  void clear_dirty_chunks() {
    std::fill(dirty_chunks_.begin(), dirty_chunks_.end(), uint8_t{0});
    any_dirt_dirty_ = false;
  }

 private:
  void push_drop(const WaterDrop& d) {
    if (drops_.size() < kMaxWaterDrops) {
      drops_.push_back(d);
    } else {
      drops_[drop_overwrite_ % kMaxWaterDrops] = d;
      ++drop_overwrite_;
    }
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
  float rand_signed() { return rand_unit() * 2.0f - 1.0f; }

  std::vector<GrimeStaticVertex> static_verts_;
  std::vector<uint32_t> indices_;
  std::vector<float> dirt_;
  std::vector<float> vert_area_;
  std::unordered_map<uint64_t, std::vector<uint32_t>> grid_;
  std::vector<uint8_t> dirty_chunks_;
  bool any_dirt_dirty_ = false;
  uint64_t mesh_epoch_ = 0;

  std::vector<WaterDrop> drops_;
  size_t drop_overwrite_ = 0;
  uint32_t rng_ = 0x90A54B1Du;
  uint64_t wash_ticks_ = 0;
  int32_t prev_landed_bank_[2] = {0, 0};
  float last_psi_scale_ = 1.0f;
  Vec3 prev_board_pos_[2] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
  bool have_prev_board_[2] = {false, false};

  double total_area_ = 0.0;
  double cleaned_area_ = 0.0;
};

}  // namespace thps::experiments::powerwash
