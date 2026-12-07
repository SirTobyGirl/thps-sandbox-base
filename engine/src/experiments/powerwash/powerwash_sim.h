// THPS-Powerwash deterministic multi-stain coating, combo-gated pressure washing, ramp/quarter-pipe
// water runoff physics, named spill tracking with 90% auto-clear, and 5%-milestone helicopter timelapse
// logic (pure C++20, no GL, no SDL, no disc).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "camera_view.h"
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
inline constexpr size_t kMaxWaterDrops = 640;
inline constexpr uint16_t kMaxDropAge = 95;          // airborne timeout (~3.2s at 30 Hz)
inline constexpr float kWaterGravity = 3.1f;         // world units / tick^2 (airborne)
inline constexpr float kRunoffGravity = 2.6f;        // world units / tick^2 (along ramps / quarter pipes)
inline constexpr float kWaterAirDrag = 0.98f;
inline constexpr float kTeleportThreshold = 400.0f;
inline constexpr float kWallNormalMinY = 0.25f;      // skip vertical walls (n.y < 0.25) and ceilings
inline constexpr double kTargetCoverageRatio = 0.70; // ~70% of ground & skateable objects coated in splots
inline constexpr double kSpillAutoClearFrac = 0.90;  // 90% cleared -> rest of spill clears automatically!
inline constexpr int kUnlockNextCleanPct = 50;       // 50% clean unlocks the next level
inline constexpr int kPhotoStepPct = 5;              // helicopter snapshot every 5% cleaned (0%, 5%, ..., 100%)

inline constexpr int kNozzlePresetCount = 3;
inline constexpr std::array<const char*, kNozzlePresetCount> kNozzleLabels = {"0-DEG RED", "15-DEG YEL", "40-DEG WHT"};
inline constexpr std::array<float, kNozzlePresetCount> kNozzleScales = {0.72f, 1.0f, 1.40f};

enum class StainType : uint8_t {
  Radioactive = 0,  // glowing acid-green chemical waste
  Mud = 1,          // thick wet brown mud
  Grime = 2,        // oily dark-grey industrial grime
  Graffiti = 3,     // multi-color spray-paint tags
};
inline constexpr int kStainTypeCount = 4;

inline const char* stain_type_label(StainType s) {
  switch (s) {
    case StainType::Radioactive: return "RADIOACTIVE";
    case StainType::Mud: return "MUD";
    case StainType::Grime: return "GRIME";
    case StainType::Graffiti: return "GRAFFITI";
  }
  return "GRIME";
}

struct GrimeStaticVertex {
  float pos[3];
  float normal[3];
  float stain_w[4];  // one-hot weights: [Radioactive, Mud, Grime, Graffiti] for artifact-free blending
};

struct SpillInfo {
  int id = 0;
  StainType stain = StainType::Mud;
  std::string name;
  Vec3 center{0.0f, 0.0f, 0.0f};
  double total_area = 0.0;
  double cleaned_area = 0.0;
  bool completed = false;
  std::vector<uint32_t> vertices;

  double clean_percent() const {
    if (completed) return 100.0;
    if (total_area <= 0.0) return 100.0;
    return std::clamp((cleaned_area / total_area) * 100.0, 0.0, 100.0);
  }
};

struct NozzleEmitter {
  bool valid = false;
  Vec3 tip_pos{0.0f, 0.0f, 0.0f};      // exact world-space end of the handheld powerwash nozzle
  Vec3 aim_dir{0.0f, -0.35f, -0.94f};  // unit world-space spray direction along the lance
  Vec3 fan_right{1.0f, 0.0f, 0.0f};    // unit world-space lateral fan axis across nozzle slit
  float tip_width = 3.5f;              // physical exit width of the active nozzle model
  int nozzle_preset = 1;               // 0 = Narrow (0-deg Red), 1 = Standard (15-deg Yel), 2 = Wide (40-deg Wht)
};

struct WaterStream {
  bool active = false;
  Vec3 start{0.0f, 0.0f, 0.0f};
  Vec3 end{0.0f, 0.0f, 0.0f};
  Vec3 fan_right{1.0f, 0.0f, 0.0f};
  float start_half_w = 1.5f;
  float end_half_w = 10.0f;
  float seed = 0.0f;
};

enum class WaterPhase : uint8_t {
  Airborne = 0,
  SurfaceFlow = 1,  // running downhill along ramps / quarter pipes and pooling/draining on flats
};

struct WaterDrop {
  Vec3 pos;
  Vec3 prev_pos;
  Vec3 vel;
  Vec3 surface_n{0.0f, 1.0f, 0.0f};
  float radius = 5.5f;
  float wash_radius = 44.0f;
  float seed = 0.0f;
  float alpha = 1.0f;
  uint16_t age = 0;
  uint16_t drain_ticks = 0;
  uint16_t max_drain_ticks = 60;
  WaterPhase phase = WaterPhase::Airborne;
};

struct WashScoreInput {
  int32_t combo_base = 0;
  int32_t combo_tricks = 0;
  int32_t combo_spins = 0;
  int32_t total_score = 0;
  int32_t landed_bank = 0;
  int32_t landed_hold_timer = 0;
  bool special_active = false;
};

inline WashScoreInput wash_score_from(const phys::Scoring& sc) {
  WashScoreInput in;
  in.combo_base = sc.unmultiplied_sum();
  in.combo_tricks = sc.queue_count;
  in.combo_spins = sc.num_180_spins;
  in.total_score = sc.total_score;
  in.landed_bank = sc.landed_bank;
  in.landed_hold_timer = sc.landed_hold_timer;
  in.special_active = sc.special_active_timer > 0;
  return in;
}

inline bool has_active_score(const WashScoreInput& in) {
  return in.combo_tricks > 0 || in.combo_base > 0 || in.landed_bank > 0 || in.landed_hold_timer > 0;
}

struct WashProfile {
  bool active = false;         // true ONLY when a combo / trick score is present
  float intensity = 0.0f;      // 0.0 single trick .. 3.5 giant combo + special
  float flow_scale = 0.0f;     // 0.0x when idle; 0.9x .. 4.8x water volume multiplier
  float psi_scale = 0.0f;      // 0.0x when idle; 1.0x .. 4.5x displayed in HUD
  float radius_scale = 0.0f;   // 0.85 .. 2.05 wash width multiplier
  int extra_drops = 0;         // 0..7 extra droplets per tick as combo climbs
};

inline WashProfile compute_wash_profile(const WashScoreInput& in) {
  WashProfile p;
  if (!has_active_score(in)) return p;

  p.active = true;
  const int32_t n = std::max<int32_t>(0, in.combo_tricks);
  const int32_t s = std::max<int32_t>(0, in.combo_spins);
  const int32_t base = std::max<int32_t>(0, in.combo_base);
  float combo_mult = 1.0f;
  int32_t combo_score = 0;
  if (n > 0) {
    const int32_t half_mult = s < 3 ? (2 * n + s) : (2 * n + 2 * s - 2);
    combo_mult = std::max(1.0f, static_cast<float>(half_mult) * 0.5f);
    combo_score = phys::Scoring::combo_score_of(base, n, s);
  } else if (in.landed_bank > 0) {
    combo_score = in.landed_bank;
    combo_mult = 1.0f + std::clamp(std::log2(1.0f + static_cast<float>(in.landed_bank) / 400.0f) * 0.65f, 0.0f, 3.0f);
  } else {
    combo_score = std::max<int32_t>(100, base);
  }

  const float mult_term = std::clamp((combo_mult - 1.0f) / 4.5f, 0.0f, 1.8f);
  const float pts_term =
      combo_score > 0 ? std::clamp(std::log2(1.0f + static_cast<float>(combo_score) / 350.0f) / 3.2f, 0.0f, 1.8f) : 0.0f;
  const float special_term = in.special_active ? 0.55f : 0.0f;
  p.intensity = std::clamp(mult_term * 0.48f + pts_term * 0.52f + special_term, 0.0f, 3.5f);
  p.flow_scale = 0.85f + p.intensity * 1.12f;
  p.psi_scale = 1.0f + p.intensity;
  p.radius_scale = 0.88f + p.intensity * 0.34f;
  p.extra_drops = std::clamp(static_cast<int>(std::floor(p.intensity * 2.1f)), 0, 7);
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

inline std::string make_spill_name(StainType stain, int ordinal) {
  static constexpr std::array<const char*, 4> kRad = {"RADIOACTIVE SPILL", "TOXIC WASTE POOL", "CHEMICAL LEAK", "NUCLEAR SLUDGE"};
  static constexpr std::array<const char*, 4> kMud = {"MUD PIT", "MUD SLIDE", "CLAY BOG", "SWAMP SLICK"};
  static constexpr std::array<const char*, 4> kGrime = {"OIL GRIME SLICK", "GREASE ZONE", "INDUSTRIAL SLUDGE", "SOOT SPILL"};
  static constexpr std::array<const char*, 4> kGraf = {"GRAFFITI MURAL", "NEON SPRAY TAGS", "STREET BOMB", "VANDAL PIECE"};
  const size_t idx = static_cast<size_t>(std::max(0, ordinal)) % 4u;
  const char* base = kGrime[idx];
  switch (stain) {
    case StainType::Radioactive: base = kRad[idx]; break;
    case StainType::Mud: base = kMud[idx]; break;
    case StainType::Grime: base = kGrime[idx]; break;
    case StainType::Graffiti: base = kGraf[idx]; break;
  }
  char buf[64];
  std::snprintf(buf, sizeof buf, "%s #%d", base, ordinal + 1);
  return buf;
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
  int nozzle_ = 1;  // 15-DEG YEL (STANDARD)
  bool prev_p_ = false;
  bool prev_o_ = false;
  bool prev_lb_ = false;
  bool prev_rb_ = false;
};

class PowerwashSim {
 public:
  // Builds the washable multi-stain splot mesh from arbitrary triangle arrays (excludes walls & ceilings,
  // coats ~70% of ground & skateable ramps/objects in huge named splots of Radioactive/Mud/Grime/Graffiti).
  void build_from_mesh(std::span<const ThpsVertex> verts, std::span<const uint32_t> indices,
                       std::span<const ThpsBatch> batches, const std::unordered_set<uint32_t>* hidden_parts = nullptr) {
    static_verts_.clear();
    indices_.clear();
    dirt_.clear();
    initial_dirt_.clear();
    vert_area_.clear();
    vert_spill_.clear();
    spills_.clear();
    grid_.clear();
    dirty_chunks_.clear();
    drops_.clear();
    streams_[0] = WaterStream{};
    streams_[1] = WaterStream{};
    skateable_area_ = 0.0;
    total_area_ = 0.0;
    cleaned_area_ = 0.0;
    completed_spills_ = 0;
    active_spill_id_ = -1;
    last_completed_spill_.clear();
    completed_banner_ticks_ = 0;
    bounds_min_ = {1e9f, 1e9f, 1e9f};
    bounds_max_ = {-1e9f, -1e9f, -1e9f};
    have_prev_board_[0] = have_prev_board_[1] = false;
    prev_landed_bank_[0] = prev_landed_bank_[1] = 0;
    wash_ticks_ = 0;
    last_psi_scale_ = 0.0f;
    last_flow_scale_ = 0.0f;
    last_spraying_ = false;
    next_photo_pct_ = 0;
    pending_initial_photo_ = true;
    timelapse_triggered_ = false;
    ++mesh_epoch_;

    std::unordered_map<uint64_t, uint32_t> weld_map;
    weld_map.reserve(verts.size());

    auto add_or_weld = [&](Vec3 p, Vec3 n) -> uint32_t {
      const uint64_t key = pack_weld_key(p, n);
      const auto it = weld_map.find(key);
      if (it != weld_map.end()) {
        GrimeStaticVertex& gv = static_verts_[it->second];
        Vec3 blended = pw_safe_norm({gv.normal[0] + n.x, gv.normal[1] + n.y, gv.normal[2] + n.z}, n);
        gv.normal[0] = blended.x;
        gv.normal[1] = blended.y;
        gv.normal[2] = blended.z;
        return it->second;
      }
      const uint32_t idx = static_cast<uint32_t>(static_verts_.size());
      static_verts_.push_back({{p.x, p.y, p.z}, {n.x, n.y, n.z}, {0.0f, 0.0f, 0.0f, 0.0f}});
      bounds_min_.x = std::min(bounds_min_.x, p.x); bounds_min_.y = std::min(bounds_min_.y, p.y); bounds_min_.z = std::min(bounds_min_.z, p.z);
      bounds_max_.x = std::max(bounds_max_.x, p.x); bounds_max_.y = std::max(bounds_max_.y, p.y); bounds_max_.z = std::max(bounds_max_.z, p.z);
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
      skateable_area_ += static_cast<double>(area);
    };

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
        // CW outward front-face normal in left-handed Y-up world.
        const Vec3 raw_n = cross(p1 - p0, p2 - p0);
        const float n_len2 = dot(raw_n, raw_n);
        if (n_len2 < 1e-4f) continue;
        const Vec3 n = raw_n * (1.0f / std::sqrt(n_len2));

        // Skip vertical walls and ceilings — only cover ground, ramps, quarter pipes, and skateable tops!
        if (n.y < kWallNormalMinY) continue;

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

    const size_t nv = static_verts_.size();
    if (vert_area_.size() < nv) vert_area_.resize(nv, 0.0f);
    vert_spill_.assign(nv, -1);
    initial_dirt_.assign(nv, 0.0f);
    dirt_.assign(nv, 0.0f);

    if (nv > 0) {
      generate_named_splots();
    } else {
      bounds_min_ = {-200.0f, 0.0f, -200.0f};
      bounds_max_ = {200.0f, 100.0f, 200.0f};
    }

    const size_t num_chunks = (nv + kDirtChunkVerts - 1) / kDirtChunkVerts;
    dirty_chunks_.assign(num_chunks, 1u);
    any_dirt_dirty_ = !static_verts_.empty();

    grid_.reserve(nv / 4 + 1);
    for (uint32_t vi = 0; vi < nv; ++vi) {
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
          hidden_parts.insert(static_cast<uint32_t>(i + 1));
        }
      }
    }
    build_from_mesh(scene.vertices(), scene.indices(), scene.batches(), hidden_parts.empty() ? nullptr : &hidden_parts);
  }

  // Re-coats the named splots back to their fresh dirty state (0.0% clean).
  void reset_dirt() {
    dirt_ = initial_dirt_;
    std::fill(dirty_chunks_.begin(), dirty_chunks_.end(), uint8_t{1});
    any_dirt_dirty_ = !dirt_.empty();
    cleaned_area_ = 0.0;
    completed_spills_ = 0;
    active_spill_id_ = -1;
    last_completed_spill_.clear();
    completed_banner_ticks_ = 0;
    for (SpillInfo& sp : spills_) {
      sp.cleaned_area = 0.0;
      sp.completed = false;
    }
    drops_.clear();
    streams_[0] = WaterStream{};
    streams_[1] = WaterStream{};
    have_prev_board_[0] = have_prev_board_[1] = false;
    prev_landed_bank_[0] = prev_landed_bank_[1] = 0;
    next_photo_pct_ = 0;
    pending_initial_photo_ = true;
    timelapse_triggered_ = false;
  }

  // Scrubs dirt off vertices within `radius` of `center`, updating per-spill progress and triggering
  // automatic 100% completion the moment any named spill reaches >= 90% cleared!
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

    uint64_t touched_spill_mask = 0;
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
            const float falloff = std::clamp(t * 1.45f, 0.0f, 1.0f);
            const float next = std::max(0.0f, cur - strength * falloff);
            if (next < cur) {
              const double delta_area = static_cast<double>(cur - next) * static_cast<double>(vert_area_[vi]);
              dirt_[vi] = next;
              cleaned_area_ += delta_area;
              dirty_chunks_[vi / kDirtChunkVerts] = 1u;
              any_dirt_dirty_ = true;
              ++touched;

              const int sid = vert_spill_[vi];
              if (sid >= 0 && static_cast<size_t>(sid) < spills_.size()) {
                spills_[static_cast<size_t>(sid)].cleaned_area += delta_area;
                active_spill_id_ = sid;
                if (sid < 64) touched_spill_mask |= (uint64_t{1} << static_cast<unsigned>(sid));
              }
            }
          }
        }
      }
    }

    // 90% Auto-Clear check on any spill touched this call!
    if (touched_spill_mask != 0) {
      for (size_t sid = 0; sid < spills_.size() && sid < 64; ++sid) {
        if ((touched_spill_mask & (uint64_t{1} << static_cast<unsigned>(sid))) == 0) continue;
        check_auto_clear_spill(sid);
      }
    }
    return touched;
  }

  // Advances powerwashing by one fixed 30 Hz logic tick (`washer_id` 0 or 1 for 2P split screen).
  // Water ONLY sprays from the end of the powerwash when a combo/trick score is present, scaling
  // volume, jet length, fan width, and runoff physics with higher combos!
  void tick(Vec3 skater_pos, phys::Vec3i up_q12, phys::Vec3i front_q12, phys::Vec3i vel_q12,
            phys::State state, const phys::CollisionWorld* world, bool washing, float nozzle_scale = 1.0f,
            const WashScoreInput& score = {}, bool step_drops = true, int washer_id = 0,
            const NozzleEmitter& emitter = {}) {
    const size_t wid = static_cast<size_t>(washer_id == 1 ? 1 : 0);
    const Vec3 up = pw_safe_norm(pw_ps1_q12_to_yup(up_q12), {0.0f, 1.0f, 0.0f});
    const Vec3 tail_dir = pw_safe_norm(pw_ps1_q12_to_yup(front_q12), {0.0f, 0.0f, -1.0f});
    const Vec3 travel_dir = tail_dir * -1.0f;
    Vec3 right = cross(up, tail_dir);
    if (dot(right, right) < 1e-6f) right = cross(up, {1.0f, 0.0f, 0.0f});
    right = pw_safe_norm(right, {1.0f, 0.0f, 0.0f});

    const Vec3 skater_vel = pw_ps1_q12_to_yup(vel_q12);
    const bool airborne = state == phys::kInAir || state == phys::kInAirVertLock || state == phys::kOnInvisible;
    const WashProfile prof = compute_wash_profile(score);
    const bool spraying = washing && prof.active;

    if (wid == 0) {
      last_psi_scale_ = prof.psi_scale;
      last_flow_scale_ = prof.flow_scale;
      last_spraying_ = spraying;
      if (completed_banner_ticks_ > 0) --completed_banner_ticks_;
      update_nearest_spill(skater_pos);
    }

    int preset = 1;
    Vec3 nozzle_pos;
    Vec3 aim_dir;
    Vec3 fan_right;
    float tip_width = 3.8f;
    if (emitter.valid) {
      preset = std::clamp(emitter.nozzle_preset, 0, kNozzlePresetCount - 1);
      nozzle_pos = emitter.tip_pos;
      aim_dir = pw_safe_norm(emitter.aim_dir, pw_safe_norm(travel_dir * 0.85f - up * 0.52f, {0.0f, -0.52f, -0.85f}));
      fan_right = pw_safe_norm(emitter.fan_right, right);
      tip_width = std::max(0.8f, emitter.tip_width);
    } else {
      preset = nozzle_scale < 0.85f ? 0 : (nozzle_scale > 1.20f ? 2 : 1);
      nozzle_pos = skater_pos + up * 10.0f + right * 12.0f + travel_dir * 16.0f;
      aim_dir = pw_safe_norm(travel_dir * 0.82f - up * 0.57f, {0.0f, -0.57f, -0.82f});
      fan_right = right;
      tip_width = preset == 0 ? 1.2f : (preset == 2 ? 14.0f : 4.0f);
    }
    Vec3 fan_up = cross(aim_dir, fan_right);
    if (dot(fan_up, fan_up) < 1e-6f) fan_up = up;
    fan_up = pw_safe_norm(fan_up, up);
    fan_right = pw_safe_norm(cross(fan_up, aim_dir), right);

    const float jet_speed = (preset == 0 ? 25.0f : (preset == 2 ? 16.5f : 20.5f)) + prof.intensity * 4.5f;
    const float fan_spread = (preset == 0 ? 0.04f : (preset == 2 ? 0.44f : 0.21f)) * (0.92f + prof.intensity * 0.14f);
    const float stream_max_len = (preset == 0 ? 145.0f : (preset == 2 ? 86.0f : 112.0f)) * (0.85f + prof.intensity * 0.22f);
    const float stream_end_half_w = (preset == 0 ? 4.0f : (preset == 2 ? 27.0f : 14.0f)) * (0.80f + prof.intensity * 0.24f);
    const float drop_wash_r = (preset == 0 ? 42.0f : (preset == 2 ? 68.0f : 52.0f)) * std::max(0.75f, prof.radius_scale);
    const float drop_strength = preset == 0 ? 0.94f : (preset == 2 ? 0.68f : 0.78f);
    const int base_drops = preset == 0 ? 2 : (preset == 2 ? 4 : 3);

    const Vec3 board_pos = skater_pos - up * 28.0f;
    const bool just_landed_combo = score.landed_bank > prev_landed_bank_[wid] && score.landed_bank >= 250;
    prev_landed_bank_[wid] = score.landed_bank;

    if (spraying) {
      if (wid == 0) ++wash_ticks_;
      const float base_r = 54.0f * nozzle_scale * prof.radius_scale;

      bool continuous = have_prev_board_[wid];
      float step_dist = 0.0f;
      if (continuous) {
        const Vec3 delta = board_pos - prev_board_pos_[wid];
        step_dist = std::sqrt(dot(delta, delta));
        if (step_dist > kTeleportThreshold) continuous = false;
      }

      // 1. Contact scrub beneath the board while actively scoring (manuals, grinds, combo landings).
      if (!airborne) {
        const int steps = continuous ? std::clamp(static_cast<int>(std::ceil(step_dist / (base_r * 0.45f))), 1, 8) : 1;
        for (int s = 0; s < steps; ++s) {
          const float f = steps == 1 ? 1.0f : static_cast<float>(s + 1) / static_cast<float>(steps);
          const Vec3 p = continuous ? (prev_board_pos_[wid] + (board_pos - prev_board_pos_[wid]) * f) : board_pos;
          wash_sphere(p, up, true, base_r, 0.80f);
        }
      }

      // 2. Pressurized core water jet directly from the handheld nozzle tip!
      Vec3 stream_end = nozzle_pos + aim_dir * stream_max_len;
      float stream_frac = 1.0f;
      if (world != nullptr && !world->faces().empty()) {
        phys::Hit hit;
        if (world->line(pw_yup_to_ps1_q12(nozzle_pos), pw_yup_to_ps1_q12(stream_end), phys::Query::Bullet, &hit) && !hit.air()) {
          const Vec3 hit_p = pw_ps1_q12_to_yup(hit.point);
          const Vec3 hit_n = pw_safe_norm(pw_ps1_q12_to_yup(hit.normal), up);
          const Vec3 seg = hit_p - nozzle_pos;
          const float hit_d = std::sqrt(dot(seg, seg));
          stream_end = hit_p;
          stream_frac = std::clamp(hit_d / std::max(1.0f, stream_max_len), 0.08f, 1.0f);
          wash_sphere(hit_p, hit_n, true, drop_wash_r * 0.92f, drop_strength * 0.85f);
        }
      }
      WaterStream& ws = streams_[wid];
      ws.active = true;
      ws.start = nozzle_pos;
      ws.end = stream_end;
      ws.fan_right = fan_right;
      ws.start_half_w = std::max(1.0f, tip_width * 0.48f);
      ws.end_half_w = std::max(ws.start_half_w, stream_end_half_w * stream_frac);
      ws.seed = static_cast<float>(wash_ticks_ & 255u) * 0.37f + static_cast<float>(wid) * 1.7f;

      // 3. Combo-scaled water droplets shooting out of the end of the powerwash wand!
      const int drop_n = std::clamp(base_drops + prof.extra_drops, 1, 12);
      for (int k = 0; k < drop_n; ++k) {
        const float fan = drop_n > 1
                              ? (-1.0f + 2.0f * (static_cast<float>(k) + rand_unit()) / static_cast<float>(drop_n))
                              : rand_signed();
        const float jitter_u = rand_signed() * (preset == 0 ? 0.02f : 0.055f);
        const Vec3 dir = pw_safe_norm(aim_dir + fan_right * (fan * fan_spread) + fan_up * jitter_u, aim_dir);
        const float spd = jet_speed * (0.86f + rand_unit() * 0.28f);

        WaterDrop d;
        d.pos = nozzle_pos + fan_right * (fan * tip_width * 0.48f);
        d.prev_pos = d.pos - dir * 3.0f;
        d.vel = skater_vel * 0.26f + dir * spd;
        d.radius = (preset == 0 ? 3.2f : (preset == 2 ? 4.8f : 4.0f)) * (0.88f + rand_unit() * 0.24f) * (0.88f + prof.intensity * 0.14f);
        d.wash_radius = drop_wash_r;
        d.seed = rand_unit() * 6.2831853f;
        d.alpha = 1.0f;
        d.age = 0;
        d.phase = WaterPhase::Airborne;
        push_drop(d);
      }

      // 4. Celebratory high-PSI blast from the nozzle on stomping a landed combo!
      if (just_landed_combo) {
        const float burst_t = std::clamp(std::log2(1.0f + static_cast<float>(score.landed_bank) / 400.0f) / 5.0f, 0.2f, 1.0f);
        const float blast_r = (95.0f + burst_t * 125.0f) * nozzle_scale;
        wash_sphere(board_pos, up, true, blast_r, 1.0f);

        const int burst_n = 10 + static_cast<int>(std::lround(burst_t * 12.0f));
        for (int k = 0; k < burst_n; ++k) {
          const float fan = -1.0f + 2.0f * (static_cast<float>(k) + rand_unit() * 0.5f) / static_cast<float>(burst_n);
          const Vec3 bdir = pw_safe_norm(aim_dir + fan_right * (fan * (fan_spread + 0.38f)) + fan_up * (rand_signed() * 0.18f), aim_dir);
          WaterDrop b;
          b.pos = nozzle_pos + fan_right * (fan * tip_width * 0.45f);
          b.prev_pos = nozzle_pos;
          b.vel = skater_vel * 0.25f + bdir * (jet_speed * (1.25f + burst_t * 0.45f));
          b.radius = 5.4f + burst_t * 2.8f;
          b.wash_radius = 64.0f * nozzle_scale;
          b.seed = rand_unit() * 6.2831853f;
          b.alpha = 1.0f;
          b.age = 0;
          b.phase = WaterPhase::Airborne;
          push_drop(b);
        }
      }

      prev_board_pos_[wid] = board_pos;
      have_prev_board_[wid] = true;
    } else {
      streams_[wid].active = false;
      have_prev_board_[wid] = false;
    }

    if (!step_drops) return;

    // 5. Realistic water physics: airborne spray impacts surfaces -> flows downhill along ramps &
    //    quarter pipes -> pools on flat ground and gradually drains away!
    size_t write = 0;
    for (size_t i = 0; i < drops_.size(); ++i) {
      WaterDrop d = drops_[i];
      if (d.phase == WaterPhase::Airborne) {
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
            wash_sphere(hit_p, hit_n, true, d.wash_radius, drop_strength);

            // Transition into surface-hugging runoff water (flows down ramps/QPs or pools & drains on flats!).
            if (hit_n.y >= 0.05f) {
              d.phase = WaterPhase::SurfaceFlow;
              d.surface_n = hit_n;
              d.pos = hit_p + hit_n * 1.8f;
              d.prev_pos = d.pos;
              const Vec3 v_tan = d.vel - hit_n * dot(d.vel, hit_n);
              const Vec3 splash_jit = pw_safe_norm(cross(hit_n, Vec3{rand_signed(), 0.25f, rand_signed()}), {1.0f, 0.0f, 0.0f});
              d.vel = v_tan * 0.34f + splash_jit * (1.2f + rand_unit() * 2.2f);
              d.max_drain_ticks = static_cast<uint16_t>(48u + (next_u32() & 31u));
              d.drain_ticks = d.max_drain_ticks;
              d.radius = std::clamp(d.radius * 1.18f, 3.2f, 8.8f);
              d.alpha = 0.92f;
              drops_[write++] = d;
            }
          }
        }
        if (!hit_surface) {
          d.pos = next_pos;
          drops_[write++] = d;
        }
      } else {
        // SurfaceFlow physics: project gravity onto ramp / quarter-pipe tangent plane so water runs downhill!
        const bool on_slope = d.surface_n.y < 0.985f;
        const Vec3 g_down{0.0f, -kRunoffGravity, 0.0f};
        const Vec3 g_slope = g_down - d.surface_n * dot(g_down, d.surface_n);

        d.prev_pos = d.pos;
        d.vel = (d.vel + g_slope) * (on_slope ? 0.92f : 0.83f);
        // Clamp terminal runoff speed so water glides smoothly down steep quarter pipes.
        const float spd2 = dot(d.vel, d.vel);
        if (spd2 > 22.0f * 22.0f) d.vel = d.vel * (22.0f / std::sqrt(spd2));

        const Vec3 probe_target = d.pos + d.vel;
        bool still_supported = false;
        if (world != nullptr && !world->faces().empty()) {
          phys::Hit hit;
          const Vec3 p_hi = probe_target + d.surface_n * 10.0f;
          const Vec3 p_lo = probe_target - d.surface_n * 18.0f;
          bool found = world->line(pw_yup_to_ps1_q12(p_hi), pw_yup_to_ps1_q12(p_lo), phys::Query::Bullet, &hit) && !hit.air();
          if (!found) {
            // Secondary downward probe catches convex ramp transitions and curved bottoms cleanly.
            found = world->line(pw_yup_to_ps1_q12(probe_target + Vec3{0.0f, 10.0f, 0.0f}),
                                pw_yup_to_ps1_q12(probe_target - Vec3{0.0f, 22.0f, 0.0f}), phys::Query::Bullet, &hit) && !hit.air();
          }
          if (found) {
            still_supported = true;
            const Vec3 hit_n = pw_safe_norm(pw_ps1_q12_to_yup(hit.normal), d.surface_n);
            const Vec3 hit_p = pw_ps1_q12_to_yup(hit.point);
            d.pos = hit_p + hit_n * 1.8f;
            d.surface_n = hit_n;
            // Re-project flow velocity onto the new curved quarter-pipe tangent plane.
            d.vel = d.vel - hit_n * dot(d.vel, hit_n);

            // Flowing runoff leaves a subtle clean streak as it runs down ramps & quarter pipes!
            if (spd2 > 2.2f && (d.drain_ticks & 1u) == 0u) {
              wash_sphere(hit_p, hit_n, true, d.wash_radius * 0.48f, 0.22f);
            }
          }
        }

        if (!still_supported && world != nullptr && !world->faces().empty()) {
          // Ran off the lip of a ledge or elevated ramp -> waterfall back into Airborne!
          d.phase = WaterPhase::Airborne;
          d.pos = probe_target;
          d.age = 0;
          drops_[write++] = d;
          continue;
        }
        if (!still_supported) {
          d.pos = probe_target;
        }

        // Drain faster once pooled on flat ground; slower while streaming downhill.
        const uint16_t drain_step = (!on_slope && spd2 < 3.0f) ? 2u : 1u;
        if (d.drain_ticks <= drain_step) continue;
        d.drain_ticks = static_cast<uint16_t>(d.drain_ticks - drain_step);
        const float life_frac = static_cast<float>(d.drain_ticks) / static_cast<float>(std::max<uint16_t>(1u, d.max_drain_ticks));
        d.alpha = std::clamp(life_frac * 1.15f, 0.0f, 0.92f);
        drops_[write++] = d;
      }
    }
    drops_.resize(write);
  }

  // Computes a far-away fixed aerial "helicopter" viewpoint overlooking the entire level's skateable bounds.
  void compute_helicopter_camera(CamView* out_cam, Mat4* out_vp, float aspect = 16.0f / 9.0f) const {
    const Vec3 center = (bounds_min_ + bounds_max_) * 0.5f;
    const Vec3 ext = bounds_max_ - bounds_min_;
    const float hspan = std::max({ext.x, ext.z, 320.0f});
    const float elev = std::max(hspan * 0.66f, ext.y + 260.0f);
    const Vec3 cam_pos = center + Vec3{hspan * 0.58f, elev, hspan * 0.58f};
    const Vec3 fwd = pw_safe_norm(center - cam_pos, {0.0f, -0.7f, -0.7f});
    const Vec3 right = pw_safe_norm(cross(Vec3{0.0f, 1.0f, 0.0f}, fwd), {1.0f, 0.0f, 0.0f});
    const Vec3 up = pw_safe_norm(cross(fwd, right), {0.0f, 1.0f, 0.0f});

    if (out_cam) {
      out_cam->pos = cam_pos;
      out_cam->fwd = fwd;
      out_cam->right = right;
      out_cam->up = up;
    }
    if (out_vp) {
      const float far_p = std::max(45000.0f, hspan * 14.0f);
      *out_vp = perspective(0.80f, aspect, 16.0f, far_p) * view_from(cam_pos, fwd);
    }
  }

  // Returns true whenever a new 5% cleaned milestone (0%, 5%, 10%, ..., 100%) is ready for a helicopter photo.
  bool poll_photo_milestone(int* out_pct) {
    if (static_verts_.empty()) return false;
    if (pending_initial_photo_) {
      pending_initial_photo_ = false;
      next_photo_pct_ = kPhotoStepPct;
      if (out_pct) *out_pct = 0;
      return true;
    }
    const double pct = clean_percent();
    if (next_photo_pct_ <= 100 && (pct + 0.05 >= static_cast<double>(next_photo_pct_) || is_fully_clean())) {
      int captured = next_photo_pct_;
      if (is_fully_clean()) {
        captured = 100;
        next_photo_pct_ = 105;
      } else {
        while (next_photo_pct_ + kPhotoStepPct <= 100 && pct + 0.05 >= static_cast<double>(next_photo_pct_ + kPhotoStepPct)) {
          next_photo_pct_ += kPhotoStepPct;
          captured = next_photo_pct_;
        }
        next_photo_pct_ += kPhotoStepPct;
      }
      if (out_pct) *out_pct = captured;
      return true;
    }
    return false;
  }

  // Returns true once when the level reaches 100% clean (triggers helicopter timelapse photo playback).
  bool consume_timelapse_trigger() {
    if (timelapse_triggered_ || !is_fully_clean() || static_verts_.empty()) return false;
    timelapse_triggered_ = true;
    return true;
  }

  bool is_fully_clean() const {
    if (spills_.empty()) return clean_percent() >= 99.95;
    return completed_spills_ >= spills_.size() || clean_percent() >= 99.95;
  }

  const std::vector<GrimeStaticVertex>& static_verts() const { return static_verts_; }
  const std::vector<uint32_t>& indices() const { return indices_; }
  const std::vector<float>& dirt() const { return dirt_; }
  const std::vector<WaterDrop>& drops() const { return drops_; }
  const std::array<WaterStream, 2>& streams() const { return streams_; }
  const std::vector<SpillInfo>& spills() const { return spills_; }
  size_t spill_count() const { return spills_.size(); }
  size_t completed_spill_count() const { return completed_spills_; }
  int active_spill_id() const { return active_spill_id_; }
  const SpillInfo* active_spill() const {
    if (active_spill_id_ < 0 || static_cast<size_t>(active_spill_id_) >= spills_.size()) return nullptr;
    return &spills_[static_cast<size_t>(active_spill_id_)];
  }
  const std::string& last_completed_spill() const { return last_completed_spill_; }
  int completed_banner_ticks() const { return completed_banner_ticks_; }

  size_t vertex_count() const { return static_verts_.size(); }
  size_t triangle_count() const { return indices_.size() / 3; }
  size_t drop_count() const { return drops_.size(); }
  size_t runoff_drop_count() const {
    size_t n = 0;
    for (const auto& d : drops_)
      if (d.phase == WaterPhase::SurfaceFlow) ++n;
    return n;
  }
  uint64_t mesh_epoch() const { return mesh_epoch_; }
  float psi_scale() const { return last_psi_scale_; }
  float flow_scale() const { return last_flow_scale_; }
  bool is_spraying() const { return last_spraying_; }
  double initial_coverage_ratio() const { return skateable_area_ > 0.0 ? (total_area_ / skateable_area_) : 0.0; }

  double clean_percent() const {
    if (total_area_ <= 0.0) return 0.0;
    if (!spills_.empty() && completed_spills_ >= spills_.size()) return 100.0;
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
  void generate_named_splots() {
    const size_t nv = static_verts_.size();
    if (nv == 0) return;

    // 1. Choose 4..14 well-spaced seed centers directly on skateable geometry via deterministic farthest-point sampling.
    const int num_spills = std::clamp(static_cast<int>(std::lround(std::sqrt(std::max(1.0, skateable_area_)) / 250.0)), 4, 14);
    std::vector<Vec3> seeds;
    seeds.reserve(static_cast<size_t>(num_spills));

    const Vec3 first_target{
        bounds_min_.x + (bounds_max_.x - bounds_min_.x) * 0.32f,
        bounds_min_.y + (bounds_max_.y - bounds_min_.y) * 0.35f,
        bounds_min_.z + (bounds_max_.z - bounds_min_.z) * 0.38f,
    };
    size_t best0 = 0;
    float best0_d2 = 1e30f;
    for (size_t i = 0; i < nv; ++i) {
      const float dx = static_verts_[i].pos[0] - first_target.x;
      const float dy = static_verts_[i].pos[1] - first_target.y;
      const float dz = static_verts_[i].pos[2] - first_target.z;
      const float d2 = dx * dx + dy * dy + dz * dz;
      if (d2 < best0_d2) { best0_d2 = d2; best0 = i; }
    }
    seeds.push_back({static_verts_[best0].pos[0], static_verts_[best0].pos[1], static_verts_[best0].pos[2]});

    std::vector<float> min_d2(nv, 1e30f);
    for (int s = 1; s < num_spills; ++s) {
      const Vec3& last = seeds.back();
      size_t far_i = 0;
      float far_d2 = -1.0f;
      for (size_t i = 0; i < nv; ++i) {
        const float dx = static_verts_[i].pos[0] - last.x;
        const float dy = (static_verts_[i].pos[1] - last.y) * 0.45f;
        const float dz = static_verts_[i].pos[2] - last.z;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < min_d2[i]) min_d2[i] = d2;
        if (min_d2[i] > far_d2) { far_d2 = min_d2[i]; far_i = i; }
      }
      seeds.push_back({static_verts_[far_i].pos[0], static_verts_[far_i].pos[1], static_verts_[far_i].pos[2]});
    }

    spills_.resize(seeds.size());
    for (size_t s = 0; s < seeds.size(); ++s) {
      SpillInfo& sp = spills_[s];
      sp.id = static_cast<int>(s);
      sp.stain = static_cast<StainType>(s % static_cast<size_t>(kStainTypeCount));
      sp.name = make_spill_name(sp.stain, static_cast<int>(s));
      sp.center = seeds[s];
    }

    // 2. Compute organically warped distance from every skateable vertex to its nearest huge splot seed.
    struct Cand {
      float score;
      uint32_t vi;
      int spill_id;
    };
    std::vector<Cand> cands;
    cands.reserve(nv);
    for (size_t vi = 0; vi < nv; ++vi) {
      const float px = static_verts_[vi].pos[0];
      const float py = static_verts_[vi].pos[1];
      const float pz = static_verts_[vi].pos[2];
      int best_s = 0;
      float best_d = 1e30f;
      for (size_t s = 0; s < seeds.size(); ++s) {
        const float dx = px - seeds[s].x;
        const float dy = (py - seeds[s].y) * 0.45f;
        const float dz = pz - seeds[s].z;
        const float raw_d = std::sqrt(dx * dx + dy * dy + dz * dz);
        const float ang = std::atan2(dz, dx);
        const float phase = static_cast<float>(s) * 2.13f + 0.7f;
        // Organic amoeba-like splashed outline so splots look like real poured spills, not circles.
        const float warp = 1.0f + 0.24f * std::sin(ang * 3.0f + phase) +
                           0.15f * std::cos(ang * 5.0f - phase * 1.4f) +
                           0.08f * std::sin(px * 0.014f + pz * 0.011f + phase);
        const float eff_d = raw_d / std::max(0.55f, warp);
        if (eff_d < best_d) {
          best_d = eff_d;
          best_s = static_cast<int>(s);
        }
      }
      // Assign dominant stain weight even on border vertices so triangles fading from 1->0 keep pure stain color!
      const size_t st_idx = static_cast<size_t>(spills_[static_cast<size_t>(best_s)].stain);
      static_verts_[vi].stain_w[st_idx] = 1.0f;
      cands.push_back({best_d, static_cast<uint32_t>(vi), best_s});
    }

    // 3. Calibrate splot cutoff so ~70% of all skateable ground & ramp surface area is covered!
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) {
      if (a.score != b.score) return a.score < b.score;
      return a.vi < b.vi;
    });
    const double target_area = skateable_area_ * kTargetCoverageRatio;
    double accum = 0.0;
    for (const Cand& c : cands) {
      if (accum >= target_area && total_area_ > 0.0) break;
      const uint32_t vi = c.vi;
      const double a = static_cast<double>(vert_area_[vi]);
      vert_spill_[vi] = c.spill_id;
      initial_dirt_[vi] = 1.0f;
      dirt_[vi] = 1.0f;
      SpillInfo& sp = spills_[static_cast<size_t>(c.spill_id)];
      sp.vertices.push_back(vi);
      sp.total_area += a;
      total_area_ += a;
      accum += a;
    }

    // Prune any empty spill (defensive guard on degenerate meshes) and compact spill IDs.
    std::vector<SpillInfo> kept;
    kept.reserve(spills_.size());
    std::vector<int> remap(spills_.size(), -1);
    for (size_t s = 0; s < spills_.size(); ++s) {
      if (spills_[s].vertices.empty() || spills_[s].total_area <= 0.0) continue;
      remap[s] = static_cast<int>(kept.size());
      spills_[s].id = remap[s];
      kept.push_back(std::move(spills_[s]));
    }
    spills_ = std::move(kept);
    for (int& vs : vert_spill_) {
      if (vs >= 0 && static_cast<size_t>(vs) < remap.size()) vs = remap[static_cast<size_t>(vs)];
      else vs = -1;
    }
    if (!spills_.empty()) active_spill_id_ = 0;
  }

  void check_auto_clear_spill(size_t sid) {
    if (sid >= spills_.size()) return;
    SpillInfo& sp = spills_[sid];
    if (sp.completed || sp.total_area <= 0.0) return;
    if ((sp.cleaned_area / sp.total_area) + 1e-6 < kSpillAutoClearFrac) return;

    // 90% reached -> auto-clear the remaining <= 10% so the player never has to hunt specks!
    for (uint32_t vi : sp.vertices) {
      const float rem = dirt_[vi];
      if (rem > 0.0f) {
        cleaned_area_ += static_cast<double>(rem) * static_cast<double>(vert_area_[vi]);
        dirt_[vi] = 0.0f;
        dirty_chunks_[vi / kDirtChunkVerts] = 1u;
        any_dirt_dirty_ = true;
      }
    }
    sp.cleaned_area = sp.total_area;
    sp.completed = true;
    ++completed_spills_;
    last_completed_spill_ = sp.name;
    completed_banner_ticks_ = 90;  // 3 seconds at 30 Hz
    if (completed_spills_ >= spills_.size()) {
      cleaned_area_ = total_area_;
    }
  }

  void update_nearest_spill(Vec3 skater_pos) {
    if (spills_.empty()) { active_spill_id_ = -1; return; }
    // Keep recently washed incomplete spill focused; otherwise pick nearest incomplete spill.
    if (active_spill_id_ >= 0 && static_cast<size_t>(active_spill_id_) < spills_.size() &&
        !spills_[static_cast<size_t>(active_spill_id_)].completed) {
      return;
    }
    int best = -1;
    float best_d2 = 1e30f;
    for (size_t s = 0; s < spills_.size(); ++s) {
      if (spills_[s].completed) continue;
      const Vec3 d = spills_[s].center - skater_pos;
      const float d2 = dot(d, d);
      if (d2 < best_d2) { best_d2 = d2; best = static_cast<int>(s); }
    }
    active_spill_id_ = best;
  }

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
  std::vector<float> initial_dirt_;
  std::vector<float> vert_area_;
  std::vector<int> vert_spill_;
  std::vector<SpillInfo> spills_;
  std::unordered_map<uint64_t, std::vector<uint32_t>> grid_;
  std::vector<uint8_t> dirty_chunks_;
  bool any_dirt_dirty_ = false;
  uint64_t mesh_epoch_ = 0;

  Vec3 bounds_min_{-200.0f, 0.0f, -200.0f};
  Vec3 bounds_max_{200.0f, 100.0f, 200.0f};

  std::vector<WaterDrop> drops_;
  std::array<WaterStream, 2> streams_{};
  size_t drop_overwrite_ = 0;
  uint32_t rng_ = 0x90A54B1Du;
  uint64_t wash_ticks_ = 0;
  int32_t prev_landed_bank_[2] = {0, 0};
  float last_psi_scale_ = 0.0f;
  float last_flow_scale_ = 0.0f;
  bool last_spraying_ = false;
  Vec3 prev_board_pos_[2] = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
  bool have_prev_board_[2] = {false, false};

  double skateable_area_ = 0.0;
  double total_area_ = 0.0;
  double cleaned_area_ = 0.0;
  size_t completed_spills_ = 0;
  int active_spill_id_ = -1;
  std::string last_completed_spill_;
  int completed_banner_ticks_ = 0;

  int next_photo_pct_ = 0;
  bool pending_initial_photo_ = true;
  bool timelapse_triggered_ = false;
};

}  // namespace thps::experiments::powerwash
