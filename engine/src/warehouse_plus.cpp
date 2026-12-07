#include "warehouse_plus.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <unordered_map>
#include <vector>

#include "renderer.h"
#include "warehouse_plus_shader.h"

namespace thps {
namespace {

constexpr float kPi = 3.14159265358979323846f;

inline float length_sq(Vec3 v) { return dot(v, v); }
inline float length(Vec3 v) { return std::sqrt(std::max(0.0f, dot(v, v))); }

struct RayTri {
  Vec3 v0, e1, e2, n;
};

// Lightweight uniform 3D voxel grid for fast one-time load-time AO and static shadow raycasts.
class TriGrid {
 public:
  void build(std::vector<RayTri> tris) {
    tris_ = std::move(tris);
    if (tris_.empty()) return;
    bmin_ = {1e9f, 1e9f, 1e9f};
    bmax_ = {-1e9f, -1e9f, -1e9f};
    for (const RayTri& t : tris_) {
      const Vec3 v1 = t.v0 + t.e1;
      const Vec3 v2 = t.v0 + t.e2;
      for (Vec3 p : {t.v0, v1, v2}) {
        bmin_.x = std::min(bmin_.x, p.x);
        bmin_.y = std::min(bmin_.y, p.y);
        bmin_.z = std::min(bmin_.z, p.z);
        bmax_.x = std::max(bmax_.x, p.x);
        bmax_.y = std::max(bmax_.y, p.y);
        bmax_.z = std::max(bmax_.z, p.z);
      }
    }
    bmin_ = bmin_ - Vec3{16.0f, 16.0f, 16.0f};
    bmax_ = bmax_ + Vec3{16.0f, 16.0f, 16.0f};
    nx_ = 24;
    ny_ = 12;
    nz_ = 24;
    cell_.x = std::max(1.0f, (bmax_.x - bmin_.x) / static_cast<float>(nx_));
    cell_.y = std::max(1.0f, (bmax_.y - bmin_.y) / static_cast<float>(ny_));
    cell_.z = std::max(1.0f, (bmax_.z - bmin_.z) / static_cast<float>(nz_));
    cells_.assign(static_cast<size_t>(nx_ * ny_ * nz_), {});

    for (uint32_t ti = 0; ti < static_cast<uint32_t>(tris_.size()); ++ti) {
      const RayTri& t = tris_[ti];
      const Vec3 v1 = t.v0 + t.e1;
      const Vec3 v2 = t.v0 + t.e2;
      const float x0 = std::min({t.v0.x, v1.x, v2.x}), x1 = std::max({t.v0.x, v1.x, v2.x});
      const float y0 = std::min({t.v0.y, v1.y, v2.y}), y1 = std::max({t.v0.y, v1.y, v2.y});
      const float z0 = std::min({t.v0.z, v1.z, v2.z}), z1 = std::max({t.v0.z, v1.z, v2.z});
      const int ix0 = clamp_x(x0), ix1 = clamp_x(x1);
      const int iy0 = clamp_y(y0), iy1 = clamp_y(y1);
      const int iz0 = clamp_z(z0), iz1 = clamp_z(z1);
      for (int iz = iz0; iz <= iz1; ++iz)
        for (int iy = iy0; iy <= iy1; ++iy)
          for (int ix = ix0; ix <= ix1; ++ix)
            cells_[idx(ix, iy, iz)].push_back(ti);
    }
  }

  // Returns hit distance in (t_min, max_dist), or max_dist + 1 if unoccluded.
  float raycast(Vec3 orig, Vec3 dir, float t_min, float max_dist, bool any_hit) const {
    if (tris_.empty()) return max_dist + 1.0f;
    // Clip segment against grid AABB.
    float t0 = t_min;
    float t1 = max_dist;
    const float o[3] = {orig.x, orig.y, orig.z};
    const float d[3] = {dir.x, dir.y, dir.z};
    const float mn[3] = {bmin_.x, bmin_.y, bmin_.z};
    const float mx[3] = {bmax_.x, bmax_.y, bmax_.z};
    for (int a = 0; a < 3; ++a) {
      if (std::fabs(d[a]) < 1e-8f) {
        if (o[a] < mn[a] || o[a] > mx[a]) return max_dist + 1.0f;
      } else {
        float inv = 1.0f / d[a];
        float ta = (mn[a] - o[a]) * inv;
        float tb = (mx[a] - o[a]) * inv;
        if (ta > tb) std::swap(ta, tb);
        t0 = std::max(t0, ta);
        t1 = std::min(t1, tb);
        if (t0 > t1) return max_dist + 1.0f;
      }
    }

    const Vec3 start = orig + dir * t0;
    int ix = clamp_x(start.x);
    int iy = clamp_y(start.y);
    int iz = clamp_z(start.z);

    const int sx = (dir.x >= 0.0f) ? 1 : -1;
    const int sy = (dir.y >= 0.0f) ? 1 : -1;
    const int sz = (dir.z >= 0.0f) ? 1 : -1;

    auto next_t = [](float pos, float b0, float cs, float da, int ci, int step, float cur_t) -> float {
      if (std::fabs(da) < 1e-8f) return 1e30f;
      const float boundary = b0 + static_cast<float>(ci + (step > 0 ? 1 : 0)) * cs;
      return cur_t + (boundary - pos) / da;
    };
    float tmax_x = next_t(start.x, bmin_.x, cell_.x, dir.x, ix, sx, t0);
    float tmax_y = next_t(start.y, bmin_.y, cell_.y, dir.y, iy, sy, t0);
    float tmax_z = next_t(start.z, bmin_.z, cell_.z, dir.z, iz, sz, t0);
    const float dt_x = (std::fabs(dir.x) < 1e-8f) ? 1e30f : std::fabs(cell_.x / dir.x);
    const float dt_y = (std::fabs(dir.y) < 1e-8f) ? 1e30f : std::fabs(cell_.y / dir.y);
    const float dt_z = (std::fabs(dir.z) < 1e-8f) ? 1e30f : std::fabs(cell_.z / dir.z);

    float best_t = max_dist + 1.0f;
    float cur_t = t0;
    for (int step = 0; step < 96; ++step) {
      if (ix < 0 || ix >= nx_ || iy < 0 || iy >= ny_ || iz < 0 || iz >= nz_) break;
      const auto& bucket = cells_[idx(ix, iy, iz)];
      for (uint32_t ti : bucket) {
        const RayTri& tri = tris_[ti];
        const Vec3 pvec = cross(dir, tri.e2);
        const float det = dot(tri.e1, pvec);
        if (std::fabs(det) < 1e-6f) continue;
        const float inv_det = 1.0f / det;
        const Vec3 tvec = orig - tri.v0;
        const float u = dot(tvec, pvec) * inv_det;
        if (u < -1e-4f || u > 1.0001f) continue;
        const Vec3 qvec = cross(tvec, tri.e1);
        const float v = dot(dir, qvec) * inv_det;
        if (v < -1e-4f || u + v > 1.0001f) continue;
        const float t = dot(tri.e2, qvec) * inv_det;
        if (t > t_min && t < best_t && t <= t1) {
          if (any_hit) return t;
          best_t = t;
        }
      }
      if (!any_hit && best_t <= cur_t) break;
      if (tmax_x < tmax_y) {
        if (tmax_x < tmax_z) {
          cur_t = tmax_x;
          ix += sx;
          tmax_x += dt_x;
        } else {
          cur_t = tmax_z;
          iz += sz;
          tmax_z += dt_z;
        }
      } else {
        if (tmax_y < tmax_z) {
          cur_t = tmax_y;
          iy += sy;
          tmax_y += dt_y;
        } else {
          cur_t = tmax_z;
          iz += sz;
          tmax_z += dt_z;
        }
      }
      if (cur_t > t1 || cur_t > best_t) break;
    }
    return best_t;
  }

  bool occluded(Vec3 orig, Vec3 target, float margin_start = 8.0f, float margin_end = 22.0f) const {
    const Vec3 delta = target - orig;
    const float dist = length(delta);
    if (dist <= margin_start + margin_end + 1.0f) return false;
    const Vec3 dir = delta * (1.0f / dist);
    const float hit = raycast(orig, dir, margin_start, dist - margin_end, true);
    return hit <= dist - margin_end;
  }

 private:
  int clamp_x(float x) const { return std::clamp(static_cast<int>((x - bmin_.x) / cell_.x), 0, nx_ - 1); }
  int clamp_y(float y) const { return std::clamp(static_cast<int>((y - bmin_.y) / cell_.y), 0, ny_ - 1); }
  int clamp_z(float z) const { return std::clamp(static_cast<int>((z - bmin_.z) / cell_.z), 0, nz_ - 1); }
  size_t idx(int x, int y, int z) const { return static_cast<size_t>((z * ny_ + y) * nx_ + x); }

  std::vector<RayTri> tris_;
  Vec3 bmin_{}, bmax_{}, cell_{1, 1, 1};
  int nx_ = 1, ny_ = 1, nz_ = 1;
  std::vector<std::vector<uint32_t>> cells_;
};

uint64_t pack_pos_key(Vec3 p) {
  const int64_t x = static_cast<int64_t>(std::llround(p.x * 0.5f));
  const int64_t y = static_cast<int64_t>(std::llround(p.y * 0.5f));
  const int64_t z = static_cast<int64_t>(std::llround(p.z * 0.5f));
  const uint64_t ux = static_cast<uint64_t>(x & 0x1FFFFF);
  const uint64_t uy = static_cast<uint64_t>(y & 0x1FFFFF);
  const uint64_t uz = static_cast<uint64_t>(z & 0x1FFFFF);
  return (ux << 42) | (uy << 21) | uz;
}

// Builds a shadow-map projection matrix for a window portal (near plane just inside the glass
// so the outer brick wall behind the window never occludes the sunbeam).
Mat4 build_window_shadow_vp(const WhpShadowLight& w) {
  const float pull_back = 950.0f;
  const Vec3 fwd = normalize(w.dir);
  Vec3 ref = (std::fabs(fwd.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
  const Vec3 right = normalize(cross(ref, fwd));
  const Vec3 up = normalize(cross(fwd, right));
  const Vec3 eye = w.pos - fwd * pull_back;
  const float fovy = 2.0f * std::atan(std::max(140.0f, w.half_h * 1.18f) / pull_back);
  const float aspect = std::max(0.45f, std::min(2.2f, (w.half_w * 1.25f) / std::max(140.0f, w.half_h * 1.18f)));
  return perspective(fovy, aspect, pull_back + 28.0f, pull_back + 7800.0f) * view_from_basis(eye, right, up, fwd);
}

Mat4 build_spot_shadow_vp(Vec3 pos, Vec3 dir, float fovy_deg, float znear, float zfar) {
  const Vec3 fwd = normalize(dir);
  Vec3 ref = (std::fabs(fwd.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{0.0f, 0.0f, 1.0f};
  const Vec3 right = normalize(cross(ref, fwd));
  const Vec3 up = normalize(cross(fwd, right));
  return perspective(fovy_deg * kPi / 180.0f, 1.0f, znear, zfar) * view_from_basis(pos, right, up, fwd);
}

struct ClusterAccum {
  Vec3 sum_pos{0, 0, 0};
  Vec3 sum_n{0, 0, 0};
  Vec3 mn{1e9f, 1e9f, 1e9f};
  Vec3 mx{-1e9f, -1e9f, -1e9f};
  Vec3 top_sum{0, 0, 0};
  Vec3 bot_sum{0, 0, 0};
  int top_cnt = 0;
  int bot_cnt = 0;
  float area = 0.0f;
  int tri_count = 0;
  std::vector<uint32_t> vert_indices;
};

}  // namespace

WhpLightRig analyze_warehouse_geometry(
    std::span<const ThpsVertex> vertices,
    std::span<const uint32_t> indices,
    std::span<const ThpsBatch> batches,
    std::span<const ThpsOwner> owners,
    std::span<const ThpsVec3> rail_points,
    std::span<const ThpsPickup> pickups,
    std::span<const WhpTexStats> tex_stats,
    bool has_start,
    Vec3 start_pos) {
  WhpLightRig rig;
  rig.vertex_aux.resize(vertices.size());
  rig.skip_batch.assign(batches.size(), 0);
  if (vertices.empty() || indices.empty()) return rig;

  // ---- 1. Compute playable room bounds (exclude mirrored below-puddle reflection geometry) ----
  Vec3 rmin{1e9f, 1e9f, 1e9f}, rmax{-1e9f, -1e9f, -1e9f};
  bool any_room = false;
  for (size_t bi = 0; bi < batches.size(); ++bi) {
    const ThpsBatch& b = batches[bi];
    if (b.blend == 1 && b.texture == -1) {
      rig.skip_batch[bi] = 1;
      ++rig.fake_beam_batches_removed;
      continue;
    }
    if (b.blend != THPS_BLEND_OPAQUE) continue;
    for (uint32_t i = 0; i < b.index_count; ++i) {
      const uint32_t vi = indices[b.first_index + i];
      if (vi >= vertices.size()) continue;
      const auto& v = vertices[vi];
      if (v.pos[1] < -360.0f) continue;  // skip under-floor mirror reflection geometry
      rmin.x = std::min(rmin.x, v.pos[0]);
      rmin.y = std::min(rmin.y, v.pos[1]);
      rmin.z = std::min(rmin.z, v.pos[2]);
      rmax.x = std::max(rmax.x, v.pos[0]);
      rmax.y = std::max(rmax.y, v.pos[1]);
      rmax.z = std::max(rmax.z, v.pos[2]);
      any_room = true;
    }
  }
  if (!any_room) {
    rmin = {-500.0f, 0.0f, -500.0f};
    rmax = {500.0f, 500.0f, 500.0f};
  }
  rig.room_min = rmin;
  rig.room_max = rmax;

  // ---- 2. Compute face normals, crease-smoothed vertex normals, dominant floor_y, and fake-beam directions ----
  const size_t tri_count = indices.size() / 3;
  std::vector<Vec3> tri_normals(tri_count, Vec3{0.0f, 1.0f, 0.0f});
  std::vector<float> tri_areas(tri_count, 0.0f);
  std::unordered_map<uint64_t, std::vector<uint32_t>> pos_to_tris;
  pos_to_tris.reserve(vertices.size());

  // Histogram of horizontal floor Y levels (buckets of 20 units) to find the main floor cleanly.
  std::unordered_map<int, float> floor_hist;
  const float mid_y = 0.5f * (rmin.y + rmax.y);

  // Also collect fake PS1 additive light beams grouped by owner so we can read exact sunbeam tilt angles!
  std::unordered_map<uint32_t, ClusterAccum> fake_beams;

  for (size_t bi = 0; bi < batches.size(); ++bi) {
    const ThpsBatch& b = batches[bi];
    const bool is_fake_beam = (rig.skip_batch[bi] != 0);
    for (uint32_t k = 0; k + 2 < b.index_count; k += 3) {
      const uint32_t ti = (b.first_index + k) / 3;
      const uint32_t i0 = indices[b.first_index + k];
      const uint32_t i1 = indices[b.first_index + k + 1];
      const uint32_t i2 = indices[b.first_index + k + 2];
      if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) continue;
      const Vec3 p0{vertices[i0].pos[0], vertices[i0].pos[1], vertices[i0].pos[2]};
      const Vec3 p1{vertices[i1].pos[0], vertices[i1].pos[1], vertices[i1].pos[2]};
      const Vec3 p2{vertices[i2].pos[0], vertices[i2].pos[1], vertices[i2].pos[2]};
      const Vec3 cr = cross(p1 - p0, p2 - p0);
      const float area = 0.5f * length(cr);
      const Vec3 n = (area > 1e-4f) ? (cr * (0.5f / area)) : Vec3{0.0f, 1.0f, 0.0f};
      tri_normals[ti] = n;
      tri_areas[ti] = area;

      if (is_fake_beam) {
        auto& fb = fake_beams[vertices[i0].part];
        fb.tri_count++;
        for (Vec3 p : {p0, p1, p2}) {
          fb.mn.x = std::min(fb.mn.x, p.x); fb.mx.x = std::max(fb.mx.x, p.x);
          fb.mn.y = std::min(fb.mn.y, p.y); fb.mx.y = std::max(fb.mx.y, p.y);
          fb.mn.z = std::min(fb.mn.z, p.z); fb.mx.z = std::max(fb.mx.z, p.z);
        }
        continue;
      }

      if (b.blend == THPS_BLEND_OPAQUE && area > 1e-3f) {
        pos_to_tris[pack_pos_key(p0)].push_back(ti);
        pos_to_tris[pack_pos_key(p1)].push_back(ti);
        pos_to_tris[pack_pos_key(p2)].push_back(ti);
        const float cy = (p0.y + p1.y + p2.y) / 3.0f;
        if (n.y > 0.96f && cy >= -120.0f && cy < mid_y) {
          const int bucket = static_cast<int>(std::llround(cy / 20.0f));
          floor_hist[bucket] += area;
        }
      }
    }
  }

  // Second pass on fake beams to compute top & bottom centroids accurately.
  for (size_t bi = 0; bi < batches.size(); ++bi) {
    if (rig.skip_batch[bi] == 0) continue;
    const ThpsBatch& b = batches[bi];
    for (uint32_t k = 0; k < b.index_count; ++k) {
      const uint32_t vi = indices[b.first_index + k];
      if (vi >= vertices.size()) continue;
      auto it = fake_beams.find(vertices[vi].part);
      if (it == fake_beams.end()) continue;
      auto& fb = it->second;
      const Vec3 p{vertices[vi].pos[0], vertices[vi].pos[1], vertices[vi].pos[2]};
      const float span_y = std::max(1.0f, fb.mx.y - fb.mn.y);
      if (p.y > fb.mx.y - span_y * 0.25f) { fb.top_sum = fb.top_sum + p; fb.top_cnt++; }
      if (p.y < fb.mn.y + span_y * 0.25f) { fb.bot_sum = fb.bot_sum + p; fb.bot_cnt++; }
    }
  }

  float best_floor_area = -1.0f;
  rig.floor_y = rmin.y;
  for (const auto& [bucket, area] : floor_hist) {
    if (area > best_floor_area) {
      best_floor_area = area;
      rig.floor_y = static_cast<float>(bucket) * 20.0f;
    }
  }

  // Compute crease-smoothed vertex normals (smooths curved quarter-pipes & halfpipes while keeping walls sharp).
  constexpr float kCreaseCos = 0.52f;  // ~58 deg
  for (size_t bi = 0; bi < batches.size(); ++bi) {
    const ThpsBatch& b = batches[bi];
    for (uint32_t k = 0; k + 2 < b.index_count; k += 3) {
      const uint32_t ti = (b.first_index + k) / 3;
      const Vec3 fn = tri_normals[ti];
      const uint32_t vs[3] = {indices[b.first_index + k], indices[b.first_index + k + 1], indices[b.first_index + k + 2]};
      for (uint32_t vi : vs) {
        if (vi >= vertices.size()) continue;
        Vec3 acc = fn * std::max(tri_areas[ti], 1.0f);
        if (b.blend == THPS_BLEND_OPAQUE) {
          const Vec3 vp{vertices[vi].pos[0], vertices[vi].pos[1], vertices[vi].pos[2]};
          auto it = pos_to_tris.find(pack_pos_key(vp));
          if (it != pos_to_tris.end()) {
            for (uint32_t ot : it->second) {
              if (ot == ti) continue;
              if (dot(tri_normals[ot], fn) >= kCreaseCos) {
                acc = acc + tri_normals[ot] * std::max(tri_areas[ot], 1.0f);
              }
            }
          }
        }
        const Vec3 sn = normalize(acc);
        rig.vertex_aux[vi].normal[0] = sn.x;
        rig.vertex_aux[vi].normal[1] = sn.y;
        rig.vertex_aux[vi].normal[2] = sn.z;
      }
    }
  }

  // ---- 3. Clean-room detection of sunlit windows, hanging/ceiling lamps, and orange hazard beacons ----
  std::unordered_map<uint32_t, ClusterAccum> win_clusters;
  std::unordered_map<uint32_t, ClusterAccum> lamp_clusters;
  std::vector<RayTri> occluder_tris;
  occluder_tris.reserve(tri_count);

  // Also track recessed wall grates facing opposite the windows for furnace fire detection.
  struct GrateCand {
    Vec3 sum_pos{0, 0, 0};
    Vec3 sum_n{0, 0, 0};
    float area = 0.0f;
  };
  std::unordered_map<uint32_t, GrateCand> low_wall_cands;

  for (size_t bi = 0; bi < batches.size(); ++bi) {
    if (rig.skip_batch[bi] != 0) continue;
    const ThpsBatch& b = batches[bi];
    const WhpTexStats ts = (b.texture >= 0 && static_cast<size_t>(b.texture) < tex_stats.size())
                               ? tex_stats[static_cast<size_t>(b.texture)]
                               : WhpTexStats{};

    for (uint32_t k = 0; k + 2 < b.index_count; k += 3) {
      const uint32_t ti = (b.first_index + k) / 3;
      const uint32_t i0 = indices[b.first_index + k];
      const uint32_t i1 = indices[b.first_index + k + 1];
      const uint32_t i2 = indices[b.first_index + k + 2];
      if (i0 >= vertices.size() || i1 >= vertices.size() || i2 >= vertices.size()) continue;
      const Vec3 p0{vertices[i0].pos[0], vertices[i0].pos[1], vertices[i0].pos[2]};
      const Vec3 p1{vertices[i1].pos[0], vertices[i1].pos[1], vertices[i1].pos[2]};
      const Vec3 p2{vertices[i2].pos[0], vertices[i2].pos[1], vertices[i2].pos[2]};
      const Vec3 c = (p0 + p1 + p2) * (1.0f / 3.0f);
      const Vec3 n = tri_normals[ti];
      const float area = tri_areas[ti];

      const float avg_r = (vertices[i0].rgba[0] + vertices[i1].rgba[0] + vertices[i2].rgba[0]) / 3.0f;
      const float avg_g = (vertices[i0].rgba[1] + vertices[i1].rgba[1] + vertices[i2].rgba[1]) / 3.0f;
      const float avg_b = (vertices[i0].rgba[2] + vertices[i1].rgba[2] + vertices[i2].rgba[2]) / 3.0f;
      const float avg_rgb = (avg_r + avg_g + avg_b) / 3.0f;

      // (a) Sunlit high exterior wall windows: opaque textured vertical quads in the upper half of the room
      // with very bright vertex light (excludes mid-height interior booths/frames like the suspended secret room).
      const float min_win_y = rig.floor_y + std::max(380.0f, (rmax.y - rig.floor_y) * 0.42f);
      const bool is_window_tri =
          (b.blend == THPS_BLEND_OPAQUE && b.texture >= 0 && c.y > min_win_y &&
           std::fabs(n.y) < 0.30f &&
           ((avg_rgb >= 175.0f && avg_r >= 170.0f && avg_g >= 170.0f) ||
            (ts.bright_frac >= 0.45f && avg_rgb >= 145.0f)));
      if (is_window_tri) {
        auto& wc = win_clusters[vertices[i0].part];
        wc.sum_pos = wc.sum_pos + c * area;
        wc.sum_n = wc.sum_n + n * area;
        wc.area += area;
        wc.tri_count++;
        for (Vec3 p : {p0, p1, p2}) {
          wc.mn.x = std::min(wc.mn.x, p.x); wc.mx.x = std::max(wc.mx.x, p.x);
          wc.mn.y = std::min(wc.mn.y, p.y); wc.mx.y = std::max(wc.mx.y, p.y);
          wc.mn.z = std::min(wc.mn.z, p.z); wc.mx.z = std::max(wc.mx.z, p.z);
        }
        wc.vert_indices.push_back(i0);
        wc.vert_indices.push_back(i1);
        wc.vert_indices.push_back(i2);
        continue;  // Window glass itself does not block rays in static raycast!
      }

      // (b) Existing physical lamp bulbs: bright warm untextured downward-facing quads.
      const bool is_lamp_tri =
          (b.blend == THPS_BLEND_OPAQUE && b.texture == -1 && c.y > rig.floor_y + 200.0f &&
           n.y < -0.45f && avg_r >= 200.0f && avg_g >= 140.0f);
      if (is_lamp_tri) {
        auto& lc = lamp_clusters[vertices[i0].part];
        lc.sum_pos = lc.sum_pos + c * std::max(area, 1.0f);
        lc.sum_n = lc.sum_n + n * std::max(area, 1.0f);
        lc.area += std::max(area, 1.0f);
        lc.tri_count++;
        for (Vec3 p : {p0, p1, p2}) {
          lc.mn.x = std::min(lc.mn.x, p.x); lc.mx.x = std::max(lc.mx.x, p.x);
          lc.mn.y = std::min(lc.mn.y, p.y); lc.mx.y = std::max(lc.mx.y, p.y);
          lc.mn.z = std::min(lc.mn.z, p.z); lc.mx.z = std::max(lc.mx.z, p.z);
        }
        lc.vert_indices.push_back(i0);
        lc.vert_indices.push_back(i1);
        lc.vert_indices.push_back(i2);
        continue;
      }

      // (c) Small glowing orange hazard beacons (e.g. on caution barricades).
      const float tri_h = std::max({p0.y, p1.y, p2.y}) - std::min({p0.y, p1.y, p2.y});
      if (b.blend == 0 && b.texture >= 0 && ts.warm_frac >= 0.30f && tri_h < 45.0f && avg_r > 80.0f) {
        rig.vertex_aux[i0].emissive = 0.88f;
        rig.vertex_aux[i1].emissive = 0.88f;
        rig.vertex_aux[i2].emissive = 0.88f;
        ++rig.emissive_triangles;
      }

      // Collect recessed low vertical walls (below floor_y + 260, dipping below floor_y - 100) for furnace grate check.
      if (b.blend == THPS_BLEND_OPAQUE && b.texture >= 0 && std::fabs(n.y) < 0.25f &&
          c.y < rig.floor_y + 180.0f && std::min({p0.y, p1.y, p2.y}) < rig.floor_y - 80.0f &&
          c.y > rig.floor_y - 350.0f) {
        auto& gc = low_wall_cands[vertices[i0].part];
        gc.sum_pos = gc.sum_pos + c * area;
        gc.sum_n = gc.sum_n + n * area;
        gc.area += area;
      }

      // Add static opaque geometry (excluding moving props `kind == 1`) into our raycast BVH/grid.
      bool is_dynamic_prop = false;
      const uint32_t part = vertices[i0].part;
      if (part >= 1 && part <= owners.size() && owners[part - 1].kind == 1) {
        is_dynamic_prop = true;
      }
      if (b.blend == THPS_BLEND_OPAQUE && !is_dynamic_prop && area > 2.0f && c.y >= -350.0f) {
        occluder_tris.push_back({p0, p1 - p0, p2 - p0, n});
      }
    }
  }

  TriGrid grid;
  grid.build(std::move(occluder_tris));

  // ---- 4. Build Window Shadow Lights (tiles 0..2) ----
  std::vector<WhpShadowLight> windows;
  for (const auto& [owner_id, wc] : win_clusters) {
    (void)owner_id;
    if (wc.area < 15000.0f) continue;
    const Vec3 center = wc.sum_pos * (1.0f / wc.area);
    const Vec3 normal = normalize(wc.sum_n);
    const Vec3 u_axis = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, normal));
    const Vec3 v_axis = Vec3{0.0f, 1.0f, 0.0f};
    const Vec3 half_ext = (wc.mx - wc.mn) * 0.5f;
    const float hw = std::max(80.0f, std::fabs(dot(half_ext, u_axis)) * 2.0f * 0.5f);
    const float hh = std::max(80.0f, half_ext.y);

    // Match nearest hidden fake beam cone to extract exact architectural sun angle!
    Vec3 beam_dir = normalize(normal * 0.78f + Vec3{0.0f, -0.62f, 0.0f});
    float best_fb_dist = 700.0f;
    for (const auto& [fbo, fb] : fake_beams) {
      (void)fbo;
      if (fb.top_cnt == 0 || fb.bot_cnt == 0) continue;
      const Vec3 top_c = fb.top_sum * (1.0f / static_cast<float>(fb.top_cnt));
      const Vec3 bot_c = fb.bot_sum * (1.0f / static_cast<float>(fb.bot_cnt));
      const float d = length(top_c - center);
      if (d < best_fb_dist) {
        const Vec3 cand = normalize(bot_c - top_c);
        if (dot(cand, normal) > 0.25f && cand.y < -0.20f) {
          best_fb_dist = d;
          beam_dir = cand;
        }
      }
    }

    // Raycast along beam_dir to find where the sunbeam strikes the floor/ramp for volumetric length.
    float hit_len = grid.raycast(center + normal * 24.0f, beam_dir, 30.0f, 3800.0f, false);
    if (hit_len > 3600.0f) hit_len = 2400.0f;

    WhpShadowLight wl;
    wl.pos = center;
    wl.normal = normal;
    wl.dir = beam_dir;
    wl.u_axis = u_axis;
    wl.v_axis = v_axis;
    wl.half_w = hw;
    wl.half_h = hh;
    wl.beam_len = std::clamp(hit_len, 850.0f, 3400.0f);
    wl.sky_fill_rad = 8600.0f;
    wl.color[0] = 1.00f;
    wl.color[1] = 0.89f;
    wl.color[2] = 0.70f;
    wl.intensity = 3.5f;
    wl.is_spot = false;
    wl.light_vp = build_window_shadow_vp(wl);
    windows.push_back(wl);

    for (uint32_t vi : wc.vert_indices) rig.vertex_aux[vi].emissive = 1.0f;
    rig.emissive_triangles += static_cast<uint32_t>(wc.tri_count);
  }

  std::sort(windows.begin(), windows.end(), [](const WhpShadowLight& a, const WhpShadowLight& b) {
    if (std::fabs(a.pos.z - b.pos.z) > 10.0f) return a.pos.z < b.pos.z;
    return a.pos.x < b.pos.x;
  });
  if (windows.size() > 3) windows.resize(3);
  for (const auto& w : windows) rig.shadow_lights.push_back(w);

  // Compute average window inward normal so we know which side of the room is naturally shadowed.
  Vec3 win_inward{1.0f, 0.0f, 0.0f};
  if (!windows.empty()) {
    Vec3 sum{0, 0, 0};
    for (const auto& w : windows) sum = sum + w.normal;
    if (length_sq(sum) > 1e-4f) win_inward = normalize(sum);
  }
  const Vec3 win_along = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, win_inward));

  // ---- 5. Clean-room Procedural Fire Barrel Placement (4 burning steel drums in dark warehouse zones) ----
  // Collect valid flat floor candidates on the main playable floor.
  struct FloorCand {
    Vec3 pos;
  };
  std::vector<FloorCand> floor_cands;
  for (size_t bi = 0; bi < batches.size(); ++bi) {
    if (rig.skip_batch[bi] != 0 || batches[bi].blend != THPS_BLEND_OPAQUE) continue;
    const ThpsBatch& b = batches[bi];
    for (uint32_t k = 0; k + 2 < b.index_count; k += 3) {
      const uint32_t ti = (b.first_index + k) / 3;
      if (tri_normals[ti].y < 0.96f || tri_areas[ti] < 1200.0f) continue;
      const uint32_t i0 = indices[b.first_index + k];
      const uint32_t i1 = indices[b.first_index + k + 1];
      const uint32_t i2 = indices[b.first_index + k + 2];
      const Vec3 p0{vertices[i0].pos[0], vertices[i0].pos[1], vertices[i0].pos[2]};
      const Vec3 p1{vertices[i1].pos[0], vertices[i1].pos[1], vertices[i1].pos[2]};
      const Vec3 p2{vertices[i2].pos[0], vertices[i2].pos[1], vertices[i2].pos[2]};
      const Vec3 c = (p0 + p1 + p2) * (1.0f / 3.0f);
      if (std::fabs(c.y - rig.floor_y) > 25.0f) continue;

      // Sample centroid + 3 inset points toward corners so large floor quads give fine placement choices.
      const Vec3 pts[4] = {
          c,
          p0 * 0.65f + c * 0.35f,
          p1 * 0.65f + c * 0.35f,
          p2 * 0.65f + c * 0.35f,
      };
      for (Vec3 pt : pts) floor_cands.push_back({pt});
    }
  }

  const Vec3 room_ext = rmax - rmin;
  auto is_barrel_spot_safe = [&](Vec3 p) -> bool {
    if (has_start && length(p - start_pos) < 380.0f) return false;
    for (const ThpsVec3& rp : rail_points) {
      const float dx = p.x - rp.x, dz = p.z - rp.z, dy = p.y - rp.y;
      if (dx * dx + dz * dz < 165.0f * 165.0f && std::fabs(dy) < 150.0f) return false;
    }
    for (const ThpsPickup& pk : pickups) {
      const Vec3 pp{pk.pos[0], pk.pos[1], pk.pos[2]};
      if (length(p - pp) < 130.0f) return false;
    }
    for (const WhpFireBarrel& fb : rig.fire_barrels) {
      if (length(p - fb.base_pos) < 1100.0f) return false;
    }
    // Verify clear headroom above the barrel so it never sits inside a ramp or overhang!
    const float head = grid.raycast(p + Vec3{0.0f, 12.0f, 0.0f}, Vec3{0.0f, 1.0f, 0.0f}, 4.0f, 240.0f, true);
    if (head <= 235.0f) return false;
    // Verify modest horizontal wall clearance (55 units) in 8 compass directions so the 28-unit drum never clips bricks.
    for (int d = 0; d < 8; ++d) {
      const float a = static_cast<float>(d) * (kPi * 0.25f);
      const Vec3 dir{std::cos(a), 0.0f, std::sin(a)};
      const float h = grid.raycast(p + Vec3{0.0f, 42.0f, 0.0f}, dir, 4.0f, 60.0f, true);
      if (h <= 58.0f) return false;
    }
    return true;
  };

  // 4 well-balanced warehouse fire barrel anchor targets in normalized room coordinates (along win_inward & win_along):
  // targeting the dark opposite side, far corners, and shadowed under-window corner (keeping open sunlit floor clear!).
  struct Anchor { float u_inward; float v_along; };
  const Anchor anchors[4] = {
      {0.84f, 0.28f},  // near-opposite dark side (beside launch ramp / halfpipe front)
      {0.84f, 0.82f},  // far-opposite dark corner (behind halfpipe / taxi corner)
      {0.58f, 0.90f},  // far dark back-wall zone (across from launch ramps)
      {0.10f, 0.24f},  // deep shadow alcove tucked under the window wall near the start corner
  };

  // Project room bounds onto win_inward and win_along axes.
  auto axis_range = [&](Vec3 axis) -> std::pair<float, float> {
    float lo = 1e9f, hi = -1e9f;
    for (int cx = 0; cx < 2; ++cx)
      for (int cz = 0; cz < 2; ++cz) {
        const Vec3 corner{cx ? rmax.x : rmin.x, rig.floor_y, cz ? rmax.z : rmin.z};
        const float pr = dot(corner, axis);
        lo = std::min(lo, pr);
        hi = std::max(hi, pr);
      }
    return {lo, hi};
  };
  const auto [in_lo, in_hi] = axis_range(win_inward);
  const auto [al_lo, al_hi] = axis_range(win_along);

  if (!floor_cands.empty() && room_ext.x > 400.0f && room_ext.z > 400.0f) {
    for (int ai = 0; ai < 4; ++ai) {
      const float target_in = in_lo + anchors[ai].u_inward * (in_hi - in_lo);
      const float target_al = al_lo + anchors[ai].v_along * (al_hi - al_lo);
      const Vec3 target = win_inward * target_in + win_along * target_al + Vec3{0.0f, rig.floor_y, 0.0f};
      float best_d2 = 1e30f;
      Vec3 best_p{};
      bool found = false;
      for (const FloorCand& fc : floor_cands) {
        const float d2 = length_sq(fc.pos - target);
        if (d2 >= best_d2) continue;
        if (!is_barrel_spot_safe(fc.pos)) continue;
        best_d2 = d2;
        best_p = fc.pos;
        found = true;
      }
      if (found) {
        WhpFireBarrel fb;
        fb.base_pos = best_p;
        fb.radius = 33.0f;
        fb.height = 94.0f;
        fb.flame_pos = best_p + Vec3{0.0f, fb.height + 28.0f, 0.0f};
        fb.seed = 1.37f + static_cast<float>(ai) * 2.91f;
        rig.fire_barrels.push_back(fb);

        WhpPointLight pl;
        pl.pos = fb.flame_pos + Vec3{0.0f, 22.0f, 0.0f};
        pl.radius = 3300.0f;
        pl.color[0] = 1.00f;
        pl.color[1] = 0.44f;
        pl.color[2] = 0.12f;
        pl.intensity = 4.6f;
        pl.is_fire = true;
        pl.seed = fb.seed;
        rig.point_lights.push_back(pl);
      }
    }
  }

  // ---- 6. Optional Recessed Furnace Grate Fire (slot 4) ----
  {
    float best_grate_area = 40000.0f;
    Vec3 grate_pos{}, grate_n{};
    bool found_grate = false;
    for (const auto& [oid, gc] : low_wall_cands) {
      (void)oid;
      if (gc.area <= best_grate_area) continue;
      const Vec3 gn = normalize(gc.sum_n);
      if (dot(gn, win_inward * -1.0f) < 0.75f) continue;  // opposite wall from the windows
      best_grate_area = gc.area;
      grate_pos = gc.sum_pos * (1.0f / gc.area);
      grate_n = gn;
      found_grate = true;
    }
    if (found_grate && rig.point_lights.size() < 8) {
      WhpPointLight furnace;
      furnace.pos = grate_pos + grate_n * 70.0f + Vec3{0.0f, 20.0f, 0.0f};
      furnace.radius = 2100.0f;
      furnace.color[0] = 1.00f;
      furnace.color[1] = 0.28f;
      furnace.color[2] = 0.05f;
      furnace.intensity = 2.6f;
      furnace.is_fire = true;
      furnace.seed = 9.42f;
      rig.point_lights.push_back(furnace);
    }
  }

  // ---- 7. Physical Lamp Fixtures Detected in Scene (Halfpipe Pendant Spotlight + Start-Room Overhead Fixture) ----
  for (const auto& [oid, lc] : lamp_clusters) {
    (void)oid;
    const Vec3 center = lc.sum_pos * (1.0f / lc.area);
    for (uint32_t vi : lc.vert_indices) rig.vertex_aux[vi].emissive = 1.0f;
    rig.emissive_triangles += static_cast<uint32_t>(lc.tri_count);

    if (center.y < rig.floor_y + 1150.0f && rig.shadow_lights.size() < 4) {
      // Lower hanging pendant lamp over the halfpipe: shadow-mapped warm spotlight (Tile 3)!
      WhpShadowLight spot;
      spot.pos = center + Vec3{0.0f, -18.0f, 0.0f};
      spot.dir = Vec3{0.0f, -1.0f, 0.0f};
      spot.normal = Vec3{0.0f, -1.0f, 0.0f};
      spot.half_w = 50.0f;
      spot.half_h = 50.0f;
      spot.beam_len = 520.0f;
      spot.sky_fill_rad = 1600.0f;
      spot.color[0] = 1.00f;
      spot.color[1] = 0.78f;
      spot.color[2] = 0.45f;
      spot.intensity = 3.0f;
      spot.is_spot = true;
      spot.light_vp = build_spot_shadow_vp(spot.pos, spot.dir, 112.0f, 14.0f, 1900.0f);
      rig.shadow_lights.push_back(spot);
    } else if (rig.point_lights.size() < 8) {
      // Upper room overhead fixture (e.g. enclosed starting room sparking light): strong warm industrial bulb.
      WhpPointLight lamp;
      lamp.pos = center + Vec3{0.0f, -35.0f, 0.0f};
      lamp.radius = 3000.0f;
      lamp.color[0] = 1.00f;
      lamp.color[1] = 0.72f;
      lamp.color[2] = 0.38f;
      lamp.intensity = 5.6f;
      lamp.dir = Vec3{0.0f, -1.0f, 0.0f};
      lamp.cos_outer = -0.15f;
      lamp.is_spark_lamp = true;
      lamp.seed = 4.71f;
      rig.point_lights.push_back(lamp);
    }
  }

  // ---- 7b. Add 2 Physically-Modeled Overhead Industrial Warehouse Lamps in the Darkest Far Playable Zones ----
  // Every photon comes from a visible fixture (dark steel dome shade + glowing filament hanging from the rafters).
  if (room_ext.x > 1200.0f && room_ext.z > 1200.0f && rig.point_lights.size() < 8) {
    const float lamp_y = rig.floor_y + std::clamp((rmax.y - rig.floor_y) * 0.56f, 950.0f, 1900.0f);
    const float ceil_y = std::min(rmax.y, lamp_y + 900.0f);
    const Anchor lamp_anchors[2] = {
        {0.66f, 0.78f},  // far taxi / channel gap / back quarter-pipe zone
        {0.58f, 0.44f},  // mid-opposite floor & launch-to-halfpipe zone
    };
    for (int li = 0; li < 2 && rig.point_lights.size() < 8; ++li) {
      const float target_in = in_lo + lamp_anchors[li].u_inward * (in_hi - in_lo);
      const float target_al = al_lo + lamp_anchors[li].v_along * (al_hi - al_lo);
      const Vec3 bpos = win_inward * target_in + win_along * target_al + Vec3{0.0f, lamp_y, 0.0f};

      WhpCeilingLamp cl;
      cl.bulb_pos = bpos;
      cl.ceiling_y = ceil_y;
      cl.shade_radius = 86.0f;
      rig.ceiling_lamps.push_back(cl);

      WhpPointLight pl;
      pl.pos = bpos + Vec3{0.0f, -24.0f, 0.0f};
      pl.radius = 4400.0f;
      pl.color[0] = 1.00f;
      pl.color[1] = 0.80f;
      pl.color[2] = 0.52f;
      pl.intensity = 2.6f;
      pl.dir = Vec3{0.0f, -1.0f, 0.0f};
      pl.cos_outer = 0.05f;  // wide industrial reflector cone
      pl.seed = 11.3f + static_cast<float>(li) * 3.7f;
      rig.point_lights.push_back(pl);
    }
  }

  // ---- 8. Precompute Raytraced Ambient Occlusion & Per-Vertex Static Light Visibility ----
  // 16 deterministic Fibonacci hemisphere directions (in local +Z-up tangent frame).
  constexpr int kAoRays = 16;
  std::array<Vec3, kAoRays> ao_dirs;
  constexpr float kGoldenAngle = 2.39996323f;
  for (int i = 0; i < kAoRays; ++i) {
    const float u = (static_cast<float>(i) + 0.5f) / static_cast<float>(kAoRays);
    const float r = std::sqrt(std::max(0.0f, 1.0f - u * u));
    const float phi = static_cast<float>(i) * kGoldenAngle;
    ao_dirs[static_cast<size_t>(i)] = {r * std::cos(phi), r * std::sin(phi), std::max(0.18f, u)};
  }

  // Soft 3-sample offsets around each fire flame so shadows wrap naturally.
  const Vec3 flame_offs[3] = {
      {0.0f, 0.0f, 0.0f},
      {22.0f, 20.0f, -16.0f},
      {-22.0f, 20.0f, 16.0f},
  };

  // Cache results per quantized (position, normal) so shared triangle corners are traced once.
  struct BakeResult {
    float ao = 1.0f;
    float vis0[4] = {1, 1, 1, 1};
    float vis1[4] = {1, 1, 1, 1};
  };
  std::unordered_map<uint64_t, BakeResult> bake_cache;
  bake_cache.reserve(vertices.size());

  auto make_bake_key = [](Vec3 p, Vec3 n) -> uint64_t {
    const uint64_t pk = pack_pos_key(p);
    const uint64_t nx = static_cast<uint64_t>(std::clamp(static_cast<int>(std::lround((n.x + 1.0f) * 3.0f)), 0, 7));
    const uint64_t ny = static_cast<uint64_t>(std::clamp(static_cast<int>(std::lround((n.y + 1.0f) * 3.0f)), 0, 7));
    const uint64_t nz = static_cast<uint64_t>(std::clamp(static_cast<int>(std::lround((n.z + 1.0f) * 3.0f)), 0, 7));
    return pk ^ ((nx * 0x9E3779B97F4A7C15ULL) ^ (ny * 0xBF58476D1CE4E5B9ULL) ^ (nz * 0x94D049BB133111EBULL));
  };

  for (size_t vi = 0; vi < vertices.size(); ++vi) {
    // Dynamic props (`kind == 1`) move when hit, so keep their static visibility clean and unbiased.
    const uint32_t part = vertices[vi].part;
    if (part >= 1 && part <= owners.size() && owners[part - 1].kind == 1) {
      rig.vertex_aux[vi].ao = 0.90f;
      continue;
    }

    const Vec3 p{vertices[vi].pos[0], vertices[vi].pos[1], vertices[vi].pos[2]};
    if (p.y < -350.0f) continue;  // skip deep under-puddle reflection verts
    const Vec3 n{rig.vertex_aux[vi].normal[0], rig.vertex_aux[vi].normal[1], rig.vertex_aux[vi].normal[2]};
    const uint64_t key = make_bake_key(p, n);
    auto it = bake_cache.find(key);
    if (it != bake_cache.end()) {
      rig.vertex_aux[vi].ao = it->second.ao;
      for (int k = 0; k < 4; ++k) {
        rig.vertex_aux[vi].vis0[k] = it->second.vis0[k];
        rig.vertex_aux[vi].vis1[k] = it->second.vis1[k];
      }
      continue;
    }

    BakeResult br;
    const Vec3 orig = p + n * 6.0f;

    // 1. Hemisphere ambient occlusion (320-unit short-range crevice darkening).
    const Vec3 up_ref = (std::fabs(n.y) < 0.9f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    const Vec3 t1 = normalize(cross(up_ref, n));
    const Vec3 t2 = cross(n, t1);
    int unoccluded = 0;
    for (int r = 0; r < kAoRays; ++r) {
      const Vec3 ld = ao_dirs[static_cast<size_t>(r)];
      const Vec3 dir = normalize(t1 * ld.x + t2 * ld.y + n * ld.z);
      const float hit = grid.raycast(orig, dir, 4.0f, 300.0f, true);
      if (hit > 299.0f) ++unoccluded;
    }
    br.ao = static_cast<float>(unoccluded) / static_cast<float>(kAoRays);

    // 2. Soft raytraced visibility for dynamic point lights 0..6.
    for (size_t li = 0; li < std::min<size_t>(rig.point_lights.size(), 7); ++li) {
      const WhpPointLight& pl = rig.point_lights[li];
      const Vec3 delta = pl.pos - orig;
      const float dist = length(delta);
      float vis = 0.0f;
      if (dist < pl.radius) {
        if (dot(delta, n) > -dist * 0.25f) {
          int hits_clear = 0;
          const int nsamp = pl.is_fire ? 3 : 1;
          for (int s = 0; s < nsamp; ++s) {
            if (!grid.occluded(orig, pl.pos + flame_offs[s], 6.0f, 24.0f)) ++hits_clear;
          }
          vis = static_cast<float>(hits_clear) / static_cast<float>(nsamp);
        }
      }
      if (li < 4) br.vis0[li] = vis;
      else br.vis1[li - 4] = vis;
    }

    // 3. Broad window sky-portal visibility (fraction of detected windows visible from this vertex).
    if (!windows.empty()) {
      int win_clear = 0;
      for (const WhpShadowLight& w : windows) {
        if (!grid.occluded(orig, w.pos + w.normal * 28.0f, 6.0f, 36.0f)) ++win_clear;
      }
      br.vis1[3] = static_cast<float>(win_clear) / static_cast<float>(windows.size());
    } else {
      br.vis1[3] = 1.0f;
    }

    bake_cache.emplace(key, br);
    rig.vertex_aux[vi].ao = br.ao;
    for (int k = 0; k < 4; ++k) {
      rig.vertex_aux[vi].vis0[k] = br.vis0[k];
      rig.vertex_aux[vi].vis1[k] = br.vis1[k];
    }
  }

  return rig;
}

WhpLightRig analyze_warehouse_scene(const Scene& scene) {
  std::vector<WhpTexStats> stats(scene.info().texture_count);
  for (uint32_t ti = 0; ti < scene.info().texture_count; ++ti) {
    ThpsTextureView tv{};
    if (!scene.texture(ti, &tv)) continue;
    uint32_t opaque_px = 0, bright_px = 0, warm_px = 0;
    double sum_lum = 0.0;
    for (size_t p = 0; p + 3 < tv.rgba_len; p += 4) {
      if (tv.rgba[p + 3] < 64) continue;
      ++opaque_px;
      const float r = static_cast<float>(tv.rgba[p]) / 255.0f;
      const float g = static_cast<float>(tv.rgba[p + 1]) / 255.0f;
      const float b = static_cast<float>(tv.rgba[p + 2]) / 255.0f;
      sum_lum += 0.299 * r + 0.587 * g + 0.114 * b;
      if (r > 0.78f && g > 0.78f && b > 0.70f) ++bright_px;
      if (r > 0.70f && r > g * 1.30f && r > b * 2.0f) ++warm_px;
    }
    if (opaque_px > 0) {
      stats[ti].bright_frac = static_cast<float>(bright_px) / static_cast<float>(opaque_px);
      stats[ti].warm_frac = static_cast<float>(warm_px) / static_cast<float>(opaque_px);
      stats[ti].avg_lum = static_cast<float>(sum_lum / static_cast<double>(opaque_px));
    }
  }
  const ThpsLevelInfo& li = scene.level();
  const Vec3 sp{li.start_pos[0], li.start_pos[1], li.start_pos[2]};
  return analyze_warehouse_geometry(scene.vertices(), scene.indices(), scene.batches(), scene.owners(),
                                    scene.rail_points(), scene.pickups(), stats, li.has_start != 0, sp);
}

// ---- GLES 3.0 Warehouse + Renderer ----

WarehousePlusGl::~WarehousePlusGl() { release(); }

bool WarehousePlusGl::init(std::string* err) {
  release();
  shadow_prog_ = build_program(whp_shaders::kShadowVert, whp_shaders::kShadowFrag, err);
  if (!shadow_prog_) return false;
  sh_u_light_vp_ = glGetUniformLocation(shadow_prog_, "u_light_vp");
  sh_u_tex_ = glGetUniformLocation(shadow_prog_, "u_tex");
  sh_u_textured_ = glGetUniformLocation(shadow_prog_, "u_textured");

  lit_prog_ = build_program(whp_shaders::kLitVert, whp_shaders::kLitFrag, err);
  if (!lit_prog_) { release(); return false; }
  lit_u_mvp_ = glGetUniformLocation(lit_prog_, "u_mvp");
  lit_u_tex_ = glGetUniformLocation(lit_prog_, "u_tex");
  lit_u_shadow_atlas_ = glGetUniformLocation(lit_prog_, "u_shadow_atlas");
  lit_u_textured_ = glGetUniformLocation(lit_prog_, "u_textured");
  lit_u_pass_ = glGetUniformLocation(lit_prog_, "u_pass");
  lit_u_is_char_ = glGetUniformLocation(lit_prog_, "u_is_character");
  lit_u_is_barrel_ = glGetUniformLocation(lit_prog_, "u_is_barrel");
  lit_u_fog_ = glGetUniformLocation(lit_prog_, "u_fog");
  lit_u_fog_color_ = glGetUniformLocation(lit_prog_, "u_fog_color");
  lit_u_clip_ = glGetUniformLocation(lit_prog_, "u_clip_plane");
  lit_u_cam_pos_ = glGetUniformLocation(lit_prog_, "u_cam_pos");
  lit_u_time_ = glGetUniformLocation(lit_prog_, "u_time");
  lit_u_shadow_count_ = glGetUniformLocation(lit_prog_, "u_shadow_count");
  lit_u_shadow_vp_ = glGetUniformLocation(lit_prog_, "u_shadow_vp");
  lit_u_shadow_tile_ = glGetUniformLocation(lit_prog_, "u_shadow_tile");
  lit_u_shadow_dir_type_ = glGetUniformLocation(lit_prog_, "u_shadow_dir_type");
  lit_u_shadow_col_int_ = glGetUniformLocation(lit_prog_, "u_shadow_col_int");
  lit_u_window_pos_rad_ = glGetUniformLocation(lit_prog_, "u_window_pos_rad");
  lit_u_light_count_ = glGetUniformLocation(lit_prog_, "u_light_count");
  lit_u_light_pos_rad_ = glGetUniformLocation(lit_prog_, "u_light_pos_rad");
  lit_u_light_col_int_ = glGetUniformLocation(lit_prog_, "u_light_col_int");
  lit_u_light_dir_cone_ = glGetUniformLocation(lit_prog_, "u_light_dir_cone");

  beam_prog_ = build_program(whp_shaders::kBeamVert, whp_shaders::kBeamFrag, err);
  if (!beam_prog_) { release(); return false; }
  beam_u_mvp_ = glGetUniformLocation(beam_prog_, "u_mvp");
  beam_u_cam_pos_ = glGetUniformLocation(beam_prog_, "u_cam_pos");
  beam_u_time_ = glGetUniformLocation(beam_prog_, "u_time");
  beam_u_clip_ = glGetUniformLocation(beam_prog_, "u_clip_plane");

  fire_prog_ = build_program(whp_shaders::kFireVert, whp_shaders::kFireFrag, err);
  if (!fire_prog_) { release(); return false; }
  fire_u_mvp_ = glGetUniformLocation(fire_prog_, "u_mvp");
  fire_u_cam_right_ = glGetUniformLocation(fire_prog_, "u_cam_right");
  fire_u_cam_up_ = glGetUniformLocation(fire_prog_, "u_cam_up");
  fire_u_time_ = glGetUniformLocation(fire_prog_, "u_time");
  fire_u_clip_ = glGetUniformLocation(fire_prog_, "u_clip_plane");

  // Create 2048x2048 depth-only shadow atlas FBO (strict GLES 3.0 GL_DEPTH_COMPONENT24).
  GLint prev_fbo = 0;
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);

  glGenTextures(1, &shadow_tex_);
  glBindTexture(GL_TEXTURE_2D, shadow_tex_);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, kShadowAtlasSize, kShadowAtlasSize, 0,
               GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, nullptr);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_NONE);

  glGenFramebuffers(1, &shadow_fbo_);
  glBindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, shadow_tex_, 0);
  const GLenum none = GL_NONE;
  glDrawBuffers(1, &none);
  glReadBuffer(GL_NONE);
  const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
  glBindTexture(GL_TEXTURE_2D, 0);

  if (status != GL_FRAMEBUFFER_COMPLETE) {
    if (err) *err = "Warehouse + shadow atlas framebuffer incomplete";
    release();
    return false;
  }
  return glGetError() == GL_NO_ERROR;
}

bool WarehousePlusGl::upload(const Scene& scene, GLuint level_vao, std::string* err) {
  if (!lit_prog_ || !level_vao) {
    if (err) *err = "Warehouse + not initialised";
    return false;
  }
  rig_ = analyze_warehouse_scene(scene);
  std::printf("warehouse+: %zu shadow lights (%u fake beams removed), %zu fire barrels, %zu dynamic lights, %u emissive tris\n",
              rig_.shadow_lights.size(), rig_.fake_beam_batches_removed, rig_.fire_barrels.size(),
              rig_.point_lights.size(), rig_.emissive_triangles);

  if (aux_vbo_) glDeleteBuffers(1, &aux_vbo_);
  glGenBuffers(1, &aux_vbo_);
  glBindVertexArray(level_vao);
  glBindBuffer(GL_ARRAY_BUFFER, aux_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(rig_.vertex_aux.size() * sizeof(WhpVertexAux)),
               rig_.vertex_aux.data(), GL_STATIC_DRAW);
  const GLsizei stride = static_cast<GLsizei>(sizeof(WhpVertexAux));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(WhpVertexAux, normal)));
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(WhpVertexAux, emissive)));
  glEnableVertexAttribArray(5);
  glVertexAttribPointer(5, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(WhpVertexAux, vis0)));
  glEnableVertexAttribArray(6);
  glVertexAttribPointer(6, 4, GL_FLOAT, GL_FALSE, stride, reinterpret_cast<void*>(offsetof(WhpVertexAux, vis1)));
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  build_barrel_mesh();
  build_beam_mesh();
  build_fire_mesh();
  ready_ = true;
  return glGetError() == GL_NO_ERROR;
}

void WarehousePlusGl::build_barrel_mesh() {
  if (barrel_vbo_) glDeleteBuffers(1, &barrel_vbo_);
  if (barrel_ibo_) glDeleteBuffers(1, &barrel_ibo_);
  if (barrel_vao_) glDeleteVertexArrays(1, &barrel_vao_);
  barrel_vao_ = barrel_vbo_ = barrel_ibo_ = 0;
  barrel_index_count_ = 0;
  if (rig_.fire_barrels.empty() && rig_.ceiling_lamps.empty()) return;

  struct BarrelVert {
    float pos[3];
    float uv[2];
    float color[4];
    float normal[3];
    float emissive_ao[2];
  };
  std::vector<BarrelVert> v;
  std::vector<uint32_t> idx;

  auto push_quad = [&](Vec3 p0, Vec3 p1, Vec3 p2, Vec3 p3, Vec3 n, const float col[3], float em, float ao) {
    const uint32_t base = static_cast<uint32_t>(v.size());
    for (Vec3 p : {p0, p1, p2, p3}) {
      v.push_back({{p.x, p.y, p.z}, {0.0f, 0.0f}, {col[0], col[1], col[2], 1.0f}, {n.x, n.y, n.z}, {em, ao}});
    }
    // CW front winding matching Renderer's GL_CW.
    idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 1);
    idx.push_back(base + 0); idx.push_back(base + 3); idx.push_back(base + 2);
  };

  constexpr int kSegs = 18;
  // Vertical profile rings of a ribbed 55-gallon steel oil drum (y_frac, radius_mult, rust_tint).
  struct Ring { float y; float rm; float r, g, b; };
  const Ring rings[] = {
      {0.00f, 1.04f, 0.14f, 0.11f, 0.10f},  // bottom rim
      {0.05f, 1.00f, 0.22f, 0.14f, 0.11f},
      {0.28f, 1.00f, 0.26f, 0.16f, 0.12f},  // lower barrel body
      {0.32f, 1.07f, 0.20f, 0.13f, 0.10f},  // lower rolling hoop
      {0.36f, 1.00f, 0.25f, 0.15f, 0.12f},
      {0.64f, 1.00f, 0.24f, 0.14f, 0.11f},  // upper barrel body
      {0.68f, 1.07f, 0.19f, 0.12f, 0.09f},  // upper rolling hoop
      {0.72f, 1.00f, 0.20f, 0.13f, 0.10f},
      {0.96f, 1.00f, 0.15f, 0.11f, 0.09f},  // heat-darkened rim
      {1.00f, 1.05f, 0.12f, 0.10f, 0.09f},  // top lip
  };
  constexpr int kRings = static_cast<int>(sizeof(rings) / sizeof(rings[0]));

  for (const WhpFireBarrel& fb : rig_.fire_barrels) {
    const Vec3 b = fb.base_pos;
    const float R = fb.radius;
    const float H = fb.height;

    // 1. Ribbed steel drum exterior.
    for (int ri = 0; ri + 1 < kRings; ++ri) {
      const float y0 = b.y + rings[ri].y * H;
      const float y1 = b.y + rings[ri + 1].y * H;
      const float r0 = R * rings[ri].rm;
      const float r1 = R * rings[ri + 1].rm;
      for (int s = 0; s < kSegs; ++s) {
        const float a0 = static_cast<float>(s) * 2.0f * kPi / static_cast<float>(kSegs);
        const float a1 = static_cast<float>(s + 1) * 2.0f * kPi / static_cast<float>(kSegs);
        const float c0 = std::cos(a0), s0 = std::sin(a0);
        const float c1 = std::cos(a1), s1 = std::sin(a1);
        const float cm = std::cos(0.5f * (a0 + a1)), sm = std::sin(0.5f * (a0 + a1));
        const Vec3 p0{b.x + c0 * r0, y0, b.z + s0 * r0};
        const Vec3 p1{b.x + c1 * r0, y0, b.z + s1 * r0};
        const Vec3 p2{b.x + c1 * r1, y1, b.z + s1 * r1};
        const Vec3 p3{b.x + c0 * r1, y1, b.z + s0 * r1};
        const float rust_var = 0.85f + 0.25f * std::sin(static_cast<float>(s) * 2.7f + fb.seed + static_cast<float>(ri));
        // Punch 6 glowing air-vent holes around the lower section (ring 1) so firelight peeks through!
        const bool vent = (ri == 1 && (s % 3 == 0));
        const float col[3] = {
            vent ? 1.0f : rings[ri].r * rust_var,
            vent ? 0.42f : rings[ri].g * rust_var,
            vent ? 0.08f : rings[ri].b * rust_var,
        };
        const float ao = (ri == 0) ? 0.55f : 0.92f;
        push_quad(p0, p1, p2, p3, {cm, 0.0f, sm}, col, vent ? 0.95f : 0.0f, ao);
      }
    }

    // 2. Glowing mounded charcoal & burning wood bed inside the top of the drum.
    const float coal_y = b.y + H * 0.88f;
    const Vec3 peak{b.x, b.y + H * 1.03f, b.z};
    const uint32_t peak_i = static_cast<uint32_t>(v.size());
    v.push_back({{peak.x, peak.y, peak.z}, {0, 0}, {1.0f, 0.58f, 0.14f, 1.0f}, {0, 1, 0}, {1.0f, 1.0f}});
    for (int s = 0; s < kSegs; ++s) {
      const float a = static_cast<float>(s) * 2.0f * kPi / static_cast<float>(kSegs);
      const float lump = 0.82f + 0.14f * std::sin(static_cast<float>(s) * 3.3f + fb.seed);
      const float rr = R * 0.94f;
      const Vec3 ep{b.x + std::cos(a) * rr, coal_y + 4.0f * lump, b.z + std::sin(a) * rr};
      v.push_back({{ep.x, ep.y, ep.z}, {0, 0}, {0.95f * lump, 0.32f * lump, 0.06f, 1.0f}, {0, 1, 0}, {0.82f, 1.0f}});
    }
    for (int s = 0; s < kSegs; ++s) {
      const uint32_t i0 = peak_i + 1 + static_cast<uint32_t>(s);
      const uint32_t i1 = peak_i + 1 + static_cast<uint32_t>((s + 1) % kSegs);
      idx.push_back(peak_i); idx.push_back(i0); idx.push_back(i1);
    }

    // 3. 3 charred burning wood planks sticking slightly out of the top of the barrel.
    for (int l = 0; l < 3; ++l) {
      const float ang = fb.seed + static_cast<float>(l) * 2.094f;
      const Vec3 dir{std::cos(ang), 0.72f, std::sin(ang)};
      const Vec3 side{-std::sin(ang), 0.0f, std::cos(ang)};
      const Vec3 a0 = Vec3{b.x, coal_y - 6.0f, b.z} - dir * 10.0f;
      const Vec3 a1 = a0 + dir * 42.0f;
      const float w = 4.2f;
      const float char_col[3] = {0.14f, 0.09f, 0.06f};
      const Vec3 up_l = normalize(cross(dir, side));
      push_quad(a0 - side * w, a0 + side * w, a1 + side * w, a1 - side * w, up_l, char_col, 0.18f, 0.9f);
      push_quad(a0 - up_l * w, a0 + up_l * w, a1 + up_l * w, a1 - up_l * w, side, char_col, 0.12f, 0.9f);
    }
  }

  // 4. Physically-modeled hanging industrial warehouse ceiling lamps (conical steel reflector shade + glowing bulb + rod).
  for (const WhpCeilingLamp& cl : rig_.ceiling_lamps) {
    const Vec3 bp = cl.bulb_pos;
    const float R = cl.shade_radius;
    const float shade_h = R * 0.58f;
    const float rod_r = 5.5f;
    const float steel_col[3] = {0.16f, 0.17f, 0.18f};
    const float bulb_col[3] = {1.00f, 0.88f, 0.60f};

    // Mounting steel conduit rod up to the ceiling rafters.
    for (int s = 0; s < 8; ++s) {
      const float a0 = static_cast<float>(s) * 2.0f * kPi / 8.0f;
      const float a1 = static_cast<float>(s + 1) * 2.0f * kPi / 8.0f;
      const float am = 0.5f * (a0 + a1);
      const Vec3 p0{bp.x + std::cos(a0) * rod_r, bp.y + shade_h, bp.z + std::sin(a0) * rod_r};
      const Vec3 p1{bp.x + std::cos(a1) * rod_r, bp.y + shade_h, bp.z + std::sin(a1) * rod_r};
      const Vec3 p2{bp.x + std::cos(a1) * rod_r, cl.ceiling_y, bp.z + std::sin(a1) * rod_r};
      const Vec3 p3{bp.x + std::cos(a0) * rod_r, cl.ceiling_y, bp.z + std::sin(a0) * rod_r};
      push_quad(p0, p1, p2, p3, {std::cos(am), 0.0f, std::sin(am)}, steel_col, 0.0f, 0.85f);
    }

    // Industrial flared reflector shade.
    for (int s = 0; s < kSegs; ++s) {
      const float a0 = static_cast<float>(s) * 2.0f * kPi / static_cast<float>(kSegs);
      const float a1 = static_cast<float>(s + 1) * 2.0f * kPi / static_cast<float>(kSegs);
      const float am = 0.5f * (a0 + a1);
      const float rt = R * 0.28f;
      const Vec3 p0{bp.x + std::cos(a0) * R, bp.y, bp.z + std::sin(a0) * R};
      const Vec3 p1{bp.x + std::cos(a1) * R, bp.y, bp.z + std::sin(a1) * R};
      const Vec3 p2{bp.x + std::cos(a1) * rt, bp.y + shade_h, bp.z + std::sin(a1) * rt};
      const Vec3 p3{bp.x + std::cos(a0) * rt, bp.y + shade_h, bp.z + std::sin(a0) * rt};
      push_quad(p0, p1, p2, p3, normalize({std::cos(am), 0.65f, std::sin(am)}), steel_col, 0.0f, 0.9f);
    }

    // Glowing warm industrial bulb inside the shade.
    const float br = R * 0.34f;
    const uint32_t ctr = static_cast<uint32_t>(v.size());
    v.push_back({{bp.x, bp.y - br * 0.65f, bp.z}, {0, 0}, {bulb_col[0], bulb_col[1], bulb_col[2], 1.0f}, {0, -1, 0}, {1.0f, 1.0f}});
    for (int s = 0; s < kSegs; ++s) {
      const float a = static_cast<float>(s) * 2.0f * kPi / static_cast<float>(kSegs);
      v.push_back({{bp.x + std::cos(a) * br, bp.y + 4.0f, bp.z + std::sin(a) * br},
                   {0, 0},
                   {bulb_col[0], bulb_col[1], bulb_col[2], 1.0f},
                   {std::cos(a), -0.5f, std::sin(a)},
                   {0.95f, 1.0f}});
    }
    for (int s = 0; s < kSegs; ++s) {
      const uint32_t i0 = ctr + 1 + static_cast<uint32_t>(s);
      const uint32_t i1 = ctr + 1 + static_cast<uint32_t>((s + 1) % kSegs);
      idx.push_back(ctr); idx.push_back(i1); idx.push_back(i0);
    }
  }

  glGenVertexArrays(1, &barrel_vao_);
  glBindVertexArray(barrel_vao_);
  glGenBuffers(1, &barrel_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, barrel_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(v.size() * sizeof(BarrelVert)), v.data(), GL_STATIC_DRAW);
  const GLsizei st = static_cast<GLsizei>(sizeof(BarrelVert));
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BarrelVert, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BarrelVert, uv)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BarrelVert, color)));
  glEnableVertexAttribArray(3);
  glVertexAttribPointer(3, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BarrelVert, normal)));
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 2, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BarrelVert, emissive_ao)));
  glGenBuffers(1, &barrel_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, barrel_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  barrel_index_count_ = static_cast<GLsizei>(idx.size());
}

void WarehousePlusGl::build_beam_mesh() {
  if (beam_vbo_) glDeleteBuffers(1, &beam_vbo_);
  if (beam_ibo_) glDeleteBuffers(1, &beam_ibo_);
  if (beam_vao_) glDeleteVertexArrays(1, &beam_vao_);
  beam_vao_ = beam_vbo_ = beam_ibo_ = 0;
  beam_index_count_ = 0;

  struct BeamVert {
    float pos[3];
    float normal[3];
    float uv[4];  // across, along, strength, seed
  };
  std::vector<BeamVert> v;
  std::vector<uint32_t> idx;

  auto add_sheet = [&](Vec3 a0, Vec3 a1, Vec3 b1, Vec3 b0, Vec3 n, float strength, float seed) {
    const uint32_t base = static_cast<uint32_t>(v.size());
    v.push_back({{a0.x, a0.y, a0.z}, {n.x, n.y, n.z}, {0.0f, 0.0f, strength, seed}});
    v.push_back({{a1.x, a1.y, a1.z}, {n.x, n.y, n.z}, {1.0f, 0.0f, strength, seed}});
    v.push_back({{b1.x, b1.y, b1.z}, {n.x, n.y, n.z}, {1.0f, 1.0f, strength, seed}});
    v.push_back({{b0.x, b0.y, b0.z}, {n.x, n.y, n.z}, {0.0f, 1.0f, strength, seed}});
    idx.push_back(base + 0); idx.push_back(base + 1); idx.push_back(base + 2);
    idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 3);
  };

  float seed = 0.7f;
  for (const WhpShadowLight& wl : rig_.shadow_lights) {
    seed += 2.13f;
    if (wl.is_spot) {
      // Soft subtle hanging pendant lamp volumetric cone (much softer than the old PS1 cone!).
      constexpr int kSeg = 16;
      const float r_top = 34.0f;
      const float r_bot = 340.0f;
      const Vec3 top_c = wl.pos + Vec3{0.0f, -6.0f, 0.0f};
      const Vec3 bot_c = wl.pos + Vec3{0.0f, -wl.beam_len, 0.0f};
      for (int s = 0; s < kSeg; ++s) {
        const float a0 = static_cast<float>(s) * 2.0f * kPi / static_cast<float>(kSeg);
        const float a1 = static_cast<float>(s + 1) * 2.0f * kPi / static_cast<float>(kSeg);
        const float am = 0.5f * (a0 + a1);
        const Vec3 n{std::cos(am), 0.35f, std::sin(am)};
        const Vec3 p0{top_c.x + std::cos(a0) * r_top, top_c.y, top_c.z + std::sin(a0) * r_top};
        const Vec3 p1{top_c.x + std::cos(a1) * r_top, top_c.y, top_c.z + std::sin(a1) * r_top};
        const Vec3 p2{bot_c.x + std::cos(a1) * r_bot, bot_c.y, bot_c.z + std::sin(a1) * r_bot};
        const Vec3 p3{bot_c.x + std::cos(a0) * r_bot, bot_c.y, bot_c.z + std::sin(a0) * r_bot};
        add_sheet(p0, p1, p2, p3, normalize(n), 0.14f, seed);
      }
      continue;
    }

    // Window volumetric god-ray shaft: 2 nested tapered boxes + 3 soft internal ray curtains.
    const Vec3 fwd = normalize(wl.dir);
    const Vec3 right = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, fwd));
    const Vec3 up = normalize(cross(fwd, right));
    const Vec3 start_c = wl.pos + wl.normal * 16.0f;
    const Vec3 end_c = start_c + fwd * wl.beam_len;

    const float hw0 = wl.half_w * 0.95f;
    const float hh0 = wl.half_h * 0.92f;
    const float spread = 1.0f + wl.beam_len / 1150.0f;
    const float hw1 = hw0 * spread;
    const float hh1 = hh0 * spread;

    // 4 outer frustum faces + 2 crossed interior volume slices for smooth volumetric density from every angle.
    const float scales[2] = {1.0f, 0.62f};
    const float strengths[2] = {0.11f, 0.09f};
    for (int layer = 0; layer < 2; ++layer) {
      const float sc = scales[layer];
      const float str = strengths[layer];
      const Vec3 a_tl = start_c - right * (hw0 * sc) + up * (hh0 * sc);
      const Vec3 a_tr = start_c + right * (hw0 * sc) + up * (hh0 * sc);
      const Vec3 a_br = start_c + right * (hw0 * sc) - up * (hh0 * sc);
      const Vec3 a_bl = start_c - right * (hw0 * sc) - up * (hh0 * sc);
      const Vec3 b_tl = end_c - right * (hw1 * sc) + up * (hh1 * sc);
      const Vec3 b_tr = end_c + right * (hw1 * sc) + up * (hh1 * sc);
      const Vec3 b_br = end_c + right * (hw1 * sc) - up * (hh1 * sc);
      const Vec3 b_bl = end_c - right * (hw1 * sc) - up * (hh1 * sc);

      add_sheet(a_tl, a_tr, b_tr, b_tl, up, str, seed + layer * 1.1f);
      add_sheet(a_bl, a_br, b_br, b_bl, up * -1.0f, str, seed + 0.5f + layer * 1.1f);
      add_sheet(a_tl, a_bl, b_bl, b_tl, right * -1.0f, str, seed + 1.0f + layer * 1.1f);
      add_sheet(a_tr, a_br, b_br, b_tr, right, str, seed + 1.5f + layer * 1.1f);
    }
    // Crossed diagonal interior sunbeam curtains.
    add_sheet(start_c - right * hw0, start_c + right * hw0, end_c + right * hw1, end_c - right * hw1, up, 0.085f, seed + 3.0f);
    add_sheet(start_c - up * hh0, start_c + up * hh0, end_c + up * hh1, end_c - up * hh1, right, 0.085f, seed + 4.0f);
  }

  if (v.empty()) return;
  glGenVertexArrays(1, &beam_vao_);
  glBindVertexArray(beam_vao_);
  glGenBuffers(1, &beam_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, beam_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(v.size() * sizeof(BeamVert)), v.data(), GL_STATIC_DRAW);
  const GLsizei st = static_cast<GLsizei>(sizeof(BeamVert));
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BeamVert, pos)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BeamVert, normal)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(BeamVert, uv)));
  glGenBuffers(1, &beam_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, beam_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  beam_index_count_ = static_cast<GLsizei>(idx.size());
}

void WarehousePlusGl::build_fire_mesh() {
  if (fire_vbo_) glDeleteBuffers(1, &fire_vbo_);
  if (fire_ibo_) glDeleteBuffers(1, &fire_ibo_);
  if (fire_vao_) glDeleteVertexArrays(1, &fire_vao_);
  fire_vao_ = fire_vbo_ = fire_ibo_ = 0;
  fire_index_count_ = 0;

  struct FireVert {
    float anchor[3];
    float corner[2];
    float params[4];  // hw, hh, mode (0=flame, 1=halo, 2=ember), seed
  };
  std::vector<FireVert> v;
  std::vector<uint32_t> idx;

  auto add_quad = [&](Vec3 anchor, float hw, float hh, float mode, float seed) {
    const uint32_t base = static_cast<uint32_t>(v.size());
    const float corners[4][2] = {{-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
    for (int c = 0; c < 4; ++c) {
      v.push_back({{anchor.x, anchor.y, anchor.z}, {corners[c][0], corners[c][1]}, {hw, hh, mode, seed}});
    }
    idx.push_back(base + 0); idx.push_back(base + 1); idx.push_back(base + 2);
    idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 3);
  };

  for (const WhpFireBarrel& fb : rig_.fire_barrels) {
    const Vec3 coal_top = fb.base_pos + Vec3{0.0f, fb.height * 0.90f, 0.0f};
    // Soft large radial warm atmospheric glow around the burning barrel.
    add_quad(coal_top + Vec3{0.0f, 52.0f, 0.0f}, 215.0f, 215.0f, 1.0f, fb.seed);

    // 3 overlapping flickering procedural flame sheets for rich 3D volume.
    add_quad(coal_top, 46.0f, 72.0f, 0.0f, fb.seed);
    add_quad(coal_top + Vec3{9.0f, 2.0f, -7.0f}, 36.0f, 58.0f, 0.0f, fb.seed + 3.1f);
    add_quad(coal_top + Vec3{-8.0f, 2.0f, 8.0f}, 34.0f, 54.0f, 0.0f, fb.seed + 6.7f);

    // 16 rising glowing embers spiraling continuously up into the warehouse air.
    for (int e = 0; e < 16; ++e) {
      const float eseed = fb.seed + static_cast<float>(e) * 1.137f;
      const float ox = std::sin(eseed * 5.3f) * 16.0f;
      const float oz = std::cos(eseed * 7.1f) * 16.0f;
      add_quad(coal_top + Vec3{ox, 18.0f, oz}, 4.2f, 4.2f, 2.0f, eseed);
    }
  }
  for (const WhpCeilingLamp& cl : rig_.ceiling_lamps) {
    add_quad(cl.bulb_pos + Vec3{0.0f, -14.0f, 0.0f}, 185.0f, 185.0f, 1.0f, cl.bulb_pos.x * 0.01f);
  }

  // Also add a warm glowing ember halo at any furnace fire light or hanging lamp bulb!
  for (const WhpPointLight& pl : rig_.point_lights) {
    if (pl.is_fire && rig_.fire_barrels.size() < rig_.point_lights.size()) {
      // Check if this fire light isn't already covered by a fire barrel.
      bool has_barrel = false;
      for (const WhpFireBarrel& fb : rig_.fire_barrels) {
        if (length(pl.pos - fb.flame_pos) < 80.0f) { has_barrel = true; break; }
      }
      if (!has_barrel) {
        add_quad(pl.pos, 180.0f, 140.0f, 1.0f, pl.seed);
        add_quad(pl.pos + Vec3{0.0f, -45.0f, 0.0f}, 42.0f, 45.0f, 0.0f, pl.seed + 1.5f);
      }
    } else if (pl.is_spark_lamp) {
      add_quad(pl.pos, 110.0f, 110.0f, 1.0f, pl.seed);
    }
  }
  for (const WhpShadowLight& sl : rig_.shadow_lights) {
    if (sl.is_spot) add_quad(sl.pos, 95.0f, 95.0f, 1.0f, 5.2f);
  }

  if (v.empty()) return;
  glGenVertexArrays(1, &fire_vao_);
  glBindVertexArray(fire_vao_);
  glGenBuffers(1, &fire_vbo_);
  glBindBuffer(GL_ARRAY_BUFFER, fire_vbo_);
  glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(v.size() * sizeof(FireVert)), v.data(), GL_STATIC_DRAW);
  const GLsizei st = static_cast<GLsizei>(sizeof(FireVert));
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(FireVert, anchor)));
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(FireVert, corner)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, st, reinterpret_cast<void*>(offsetof(FireVert, params)));
  glGenBuffers(1, &fire_ibo_);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, fire_ibo_);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, static_cast<GLsizeiptr>(idx.size() * sizeof(uint32_t)), idx.data(), GL_STATIC_DRAW);
  glBindVertexArray(0);
  fire_index_count_ = static_cast<GLsizei>(idx.size());
}

void WarehousePlusGl::render_shadow_atlas(const std::function<void()>& draw_level_shadow,
                                          const std::function<void()>& draw_chars_shadow) {
  if (!ready_ || !shadow_fbo_ || !shadow_prog_ || rig_.shadow_lights.empty()) return;

  GLint prev_fbo = 0;
  GLint prev_vp[4] = {0, 0, 0, 0};
  GLboolean prev_scissor = glIsEnabled(GL_SCISSOR_TEST);
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &prev_fbo);
  glGetIntegerv(GL_VIEWPORT, prev_vp);

  if (prev_scissor) glDisable(GL_SCISSOR_TEST);
  glBindFramebuffer(GL_FRAMEBUFFER, shadow_fbo_);
  glViewport(0, 0, kShadowAtlasSize, kShadowAtlasSize);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
  glClearDepthf(1.0f);
  glClear(GL_DEPTH_BUFFER_BIT);

  glEnable(GL_POLYGON_OFFSET_FILL);
  glPolygonOffset(1.8f, 3.0f);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glFrontFace(GL_CW);

  glUseProgram(shadow_prog_);
  glUniform1i(sh_u_tex_, 0);

  const int n = static_cast<int>(std::min<size_t>(rig_.shadow_lights.size(), 4));
  for (int i = 0; i < n; ++i) {
    const int tx = (i & 1) * kShadowTileSize;
    const int ty = ((i >> 1) & 1) * kShadowTileSize;
    glViewport(tx, ty, kShadowTileSize, kShadowTileSize);
    glUniformMatrix4fv(sh_u_light_vp_, 1, GL_FALSE, rig_.shadow_lights[static_cast<size_t>(i)].light_vp.m);

    if (draw_level_shadow) draw_level_shadow();

    // Render steel barrels into shadow map too!
    if (barrel_vao_ && barrel_index_count_ > 0) {
      glUniform1i(sh_u_textured_, 0);
      glDisable(GL_CULL_FACE);
      glBindVertexArray(barrel_vao_);
      glDrawElements(GL_TRIANGLES, barrel_index_count_, GL_UNSIGNED_INT, nullptr);
      glBindVertexArray(0);
      glEnable(GL_CULL_FACE);
    }

    if (draw_chars_shadow) draw_chars_shadow();
  }

  glDisable(GL_POLYGON_OFFSET_FILL);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(prev_fbo));
  glViewport(prev_vp[0], prev_vp[1], prev_vp[2], prev_vp[3]);
  if (prev_scissor) glEnable(GL_SCISSOR_TEST);
}

void WarehousePlusGl::set_shadow_textured(bool textured) {
  glUniform1i(sh_u_textured_, textured ? 1 : 0);
}

void WarehousePlusGl::begin_lit_pass(const Mat4& view_proj, const RenderSettings& st, bool is_character, bool is_barrel) {
  glUseProgram(lit_prog_);
  glUniformMatrix4fv(lit_u_mvp_, 1, GL_FALSE, view_proj.m);
  glUniform1i(lit_u_tex_, 0);
  glUniform1i(lit_u_shadow_atlas_, 1);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, shadow_tex_);
  glBindSampler(1, 0);
  glActiveTexture(GL_TEXTURE0);

  glUniform1i(lit_u_is_char_, is_character ? 1 : 0);
  glUniform1i(lit_u_is_barrel_, is_barrel ? 1 : 0);
  glUniform3f(lit_u_fog_, st.fog ? 1.0f : 0.0f, st.fog_near, st.fog_far);
  glUniform3f(lit_u_fog_color_, st.fog_rgb[0], st.fog_rgb[1], st.fog_rgb[2]);
  glUniform4f(lit_u_clip_, st.clip_plane[0], st.clip_plane[1], st.clip_plane[2], st.clip_plane[3]);
  glUniform3f(lit_u_cam_pos_, st.cam_pos.x, st.cam_pos.y, st.cam_pos.z);
  glUniform1f(lit_u_time_, st.time_sec);

  // Upload shadow lights (windows + hanging lamp).
  const int nsh = static_cast<int>(std::min<size_t>(rig_.shadow_lights.size(), 4));
  glUniform1i(lit_u_shadow_count_, nsh);
  float sh_vps[4 * 16] = {};
  float sh_tiles[4 * 4] = {};
  float sh_dirs[4 * 4] = {};
  float sh_cols[4 * 4] = {};
  float sh_pos[4 * 4] = {};
  for (int i = 0; i < nsh; ++i) {
    const WhpShadowLight& sl = rig_.shadow_lights[static_cast<size_t>(i)];
    for (int k = 0; k < 16; ++k) sh_vps[i * 16 + k] = sl.light_vp.m[k];
    sh_tiles[i * 4 + 0] = (i & 1) ? 0.5f : 0.0f;
    sh_tiles[i * 4 + 1] = ((i >> 1) & 1) ? 0.5f : 0.0f;
    sh_tiles[i * 4 + 2] = 0.5f;
    sh_tiles[i * 4 + 3] = 0.5f;
    const Vec3 l_to_src = normalize(sl.dir * -1.0f);
    sh_dirs[i * 4 + 0] = l_to_src.x;
    sh_dirs[i * 4 + 1] = l_to_src.y;
    sh_dirs[i * 4 + 2] = l_to_src.z;
    sh_dirs[i * 4 + 3] = sl.is_spot ? 1.0f : 0.0f;
    sh_cols[i * 4 + 0] = sl.color[0];
    sh_cols[i * 4 + 1] = sl.color[1];
    sh_cols[i * 4 + 2] = sl.color[2];
    sh_cols[i * 4 + 3] = sl.intensity;
    sh_pos[i * 4 + 0] = sl.pos.x;
    sh_pos[i * 4 + 1] = sl.pos.y;
    sh_pos[i * 4 + 2] = sl.pos.z;
    sh_pos[i * 4 + 3] = sl.sky_fill_rad;
  }
  if (nsh > 0) {
    glUniformMatrix4fv(lit_u_shadow_vp_, nsh, GL_FALSE, sh_vps);
    glUniform4fv(lit_u_shadow_tile_, nsh, sh_tiles);
    glUniform4fv(lit_u_shadow_dir_type_, nsh, sh_dirs);
    glUniform4fv(lit_u_shadow_col_int_, nsh, sh_cols);
    glUniform4fv(lit_u_window_pos_rad_, nsh, sh_pos);
  }

  // Upload dynamic flickering fire barrels, furnace fire & lamps.
  const int npl = static_cast<int>(std::min<size_t>(rig_.point_lights.size(), 8));
  glUniform1i(lit_u_light_count_, npl);
  float pl_pos[8 * 4] = {};
  float pl_col[8 * 4] = {};
  float pl_dir[8 * 4] = {};
  const float t = st.time_sec;
  for (int i = 0; i < npl; ++i) {
    const WhpPointLight& pl = rig_.point_lights[static_cast<size_t>(i)];
    float flick = 1.0f;
    Vec3 jpos = pl.pos;
    if (pl.is_fire) {
      // Multi-frequency organic fire flicker (both brightness and gentle flame sway!).
      const float s = pl.seed;
      flick = 0.86f + 0.12f * std::sin(t * 9.3f + s * 3.7f) +
              0.08f * std::sin(t * 17.1f + s * 8.1f) +
              0.05f * std::cos(t * 26.7f + s * 2.3f);
      jpos.x += std::sin(t * 6.4f + s * 4.2f) * 7.5f;
      jpos.y += std::sin(t * 11.2f + s * 2.9f) * 8.0f;
      jpos.z += std::cos(t * 7.8f + s * 6.1f) * 7.5f;
    } else if (pl.is_spark_lamp) {
      // Subtle occasional electrical dip on the start-room sparking fixture.
      const float wave = std::sin(t * 2.1f + pl.seed) * std::sin(t * 19.3f + pl.seed * 3.0f);
      flick = (wave > 0.90f) ? 0.62f : 1.0f;
    }
    pl_pos[i * 4 + 0] = jpos.x;
    pl_pos[i * 4 + 1] = jpos.y;
    pl_pos[i * 4 + 2] = jpos.z;
    pl_pos[i * 4 + 3] = pl.radius;
    pl_col[i * 4 + 0] = pl.color[0];
    pl_col[i * 4 + 1] = pl.color[1];
    pl_col[i * 4 + 2] = pl.color[2];
    pl_col[i * 4 + 3] = pl.intensity * flick;
    pl_dir[i * 4 + 0] = pl.dir.x;
    pl_dir[i * 4 + 1] = pl.dir.y;
    pl_dir[i * 4 + 2] = pl.dir.z;
    pl_dir[i * 4 + 3] = pl.cos_outer;
  }
  if (npl > 0) {
    glUniform4fv(lit_u_light_pos_rad_, npl, pl_pos);
    glUniform4fv(lit_u_light_col_int_, npl, pl_col);
    glUniform4fv(lit_u_light_dir_cone_, npl, pl_dir);
  }
}

void WarehousePlusGl::set_lit_textured(bool textured) {
  glUniform1i(lit_u_textured_, textured ? 1 : 0);
}

void WarehousePlusGl::set_lit_pass_mode(int pass_mode) {
  glUniform1i(lit_u_pass_, pass_mode);
}

void WarehousePlusGl::set_lit_clip_plane(const float clip[4]) {
  glUniform4f(lit_u_clip_, clip[0], clip[1], clip[2], clip[3]);
}

void WarehousePlusGl::draw_barrels_geometry() {
  if (!barrel_vao_ || barrel_index_count_ <= 0) return;
  glUniform1i(lit_u_is_barrel_, 1);
  glUniform1i(lit_u_is_char_, 0);
  glUniform1i(lit_u_textured_, 0);
  glUniform1i(lit_u_pass_, 0);
  glDisable(GL_CULL_FACE);
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glBindVertexArray(barrel_vao_);
  glDrawElements(GL_TRIANGLES, barrel_index_count_, GL_UNSIGNED_INT, nullptr);
  glBindVertexArray(0);
  glUniform1i(lit_u_is_barrel_, 0);
  glEnable(GL_CULL_FACE);
}

void WarehousePlusGl::draw_atmosphere(const Mat4& view_proj, const RenderSettings& st) {
  if (!ready_) return;
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ONE, GL_ONE);

  if (beam_vao_ && beam_index_count_ > 0 && beam_prog_) {
    glUseProgram(beam_prog_);
    glUniformMatrix4fv(beam_u_mvp_, 1, GL_FALSE, view_proj.m);
    glUniform3f(beam_u_cam_pos_, st.cam_pos.x, st.cam_pos.y, st.cam_pos.z);
    glUniform1f(beam_u_time_, st.time_sec);
    glUniform4f(beam_u_clip_, st.clip_plane[0], st.clip_plane[1], st.clip_plane[2], st.clip_plane[3]);
    glBindVertexArray(beam_vao_);
    glDrawElements(GL_TRIANGLES, beam_index_count_, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
  }

  if (fire_vao_ && fire_index_count_ > 0 && fire_prog_) {
    glUseProgram(fire_prog_);
    glUniformMatrix4fv(fire_u_mvp_, 1, GL_FALSE, view_proj.m);
    glUniform3f(fire_u_cam_right_, st.cam_right.x, st.cam_right.y, st.cam_right.z);
    glUniform3f(fire_u_cam_up_, st.cam_up.x, st.cam_up.y, st.cam_up.z);
    glUniform1f(fire_u_time_, st.time_sec);
    glUniform4f(fire_u_clip_, st.clip_plane[0], st.clip_plane[1], st.clip_plane[2], st.clip_plane[3]);
    glBindVertexArray(fire_vao_);
    glDrawElements(GL_TRIANGLES, fire_index_count_, GL_UNSIGNED_INT, nullptr);
    glBindVertexArray(0);
  }

  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
}

void WarehousePlusGl::release() {
  if (fire_vbo_) glDeleteBuffers(1, &fire_vbo_);
  if (fire_ibo_) glDeleteBuffers(1, &fire_ibo_);
  if (fire_vao_) glDeleteVertexArrays(1, &fire_vao_);
  if (beam_vbo_) glDeleteBuffers(1, &beam_vbo_);
  if (beam_ibo_) glDeleteBuffers(1, &beam_ibo_);
  if (beam_vao_) glDeleteVertexArrays(1, &beam_vao_);
  if (barrel_vbo_) glDeleteBuffers(1, &barrel_vbo_);
  if (barrel_ibo_) glDeleteBuffers(1, &barrel_ibo_);
  if (barrel_vao_) glDeleteVertexArrays(1, &barrel_vao_);
  if (aux_vbo_) glDeleteBuffers(1, &aux_vbo_);
  if (shadow_fbo_) glDeleteFramebuffers(1, &shadow_fbo_);
  if (shadow_tex_) glDeleteTextures(1, &shadow_tex_);
  if (shadow_prog_) glDeleteProgram(shadow_prog_);
  if (lit_prog_) glDeleteProgram(lit_prog_);
  if (beam_prog_) glDeleteProgram(beam_prog_);
  if (fire_prog_) glDeleteProgram(fire_prog_);
  fire_vao_ = fire_vbo_ = fire_ibo_ = 0;
  beam_vao_ = beam_vbo_ = beam_ibo_ = 0;
  barrel_vao_ = barrel_vbo_ = barrel_ibo_ = 0;
  aux_vbo_ = shadow_fbo_ = shadow_tex_ = 0;
  shadow_prog_ = lit_prog_ = beam_prog_ = fire_prog_ = 0;
  barrel_index_count_ = beam_index_count_ = fire_index_count_ = 0;
  ready_ = false;
}

}  // namespace thps
