// THPS-Figure8: Planet-like square-edged Figure-8 level that bends gravity seamlessly around
// a closed 3D manifold: lower flat ground -> concave curl up vertical wall (gravity pulls into
// the wall) -> convex curl up and over the top crest -> backside wall -> underside -> back to start.
// Pure deterministic math, mesh builder, and 3D planetary skater simulation (no GL/SDL dependency).
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "camera_view.h"
#include "physics/skater.h"
#include "renderer.h"
#include "scene.h"
#include "thps_ffi.h"
#include "vmath.h"

namespace thps::figure8 {

constexpr float kPi = 3.14159265358979323846f;

enum class Zone : uint8_t {
  LowerGround = 0,
  CurlUp,
  FrontWall,
  TopCrest,
  BacksideWall,
  Underside,
};

inline const char* zone_name(Zone z) {
  switch (z) {
    case Zone::LowerGround: return "LOWER FLAT GROUND";
    case Zone::CurlUp: return "CURLED INTERSECTION";
    case Zone::FrontWall: return "VERTICAL WALL";
    case Zone::TopCrest: return "TOP CREST (OVER THE TOP)";
    case Zone::BacksideWall: return "BACKSIDE WALL";
    case Zone::Underside: return "PLANET UNDERSIDE";
  }
  return "PLANET";
}

struct ProfilePoint {
  float s = 0.0f;       // arc length along closed loop [0, total_len)
  float z = 0.0f;       // longitudinal coordinate in Y-Z plane
  float y = 0.0f;       // vertical coordinate in Y-Z plane
  float nz = 0.0f;      // outward skateable surface normal Z
  float ny = 1.0f;      // outward skateable surface normal Y
  float tz = 1.0f;      // unit forward tangent Z along +s
  float ty = 0.0f;      // unit forward tangent Y along +s
  float half_w = 880.0f;  // lateral X half-width (pinches at waist to form a square-edged "8")
  Zone zone = Zone::LowerGround;
};

struct SurfaceSample {
  float s = 0.0f;
  Vec3 pos{0, 0, 0};      // closest point on the planet surface (with same X clamped to track)
  Vec3 normal{0, 1, 0};   // outward unit normal (local UP; gravity = -normal)
  Vec3 tangent{0, 0, 1};  // forward unit tangent along the loop (+s)
  float signed_h = 0.0f;  // signed altitude above the surface along `normal`
  float half_w = 880.0f;
  Zone zone = Zone::LowerGround;
};

struct PlanetRail {
  float x = 0.0f;          // lateral position along X
  float s_start = 0.0f;    // start arc length
  float s_end = 0.0f;      // end arc length (wrapped if > total_len)
  float height = 34.0f;    // elevation above the local planet surface along `normal`
};

// Closed, smooth-cornered square-edged Figure-8 planet profile in the Y-Z plane, extruded along X.
class Figure8Planet {
 public:
  Figure8Planet() { build_profile(); }

  float total_length() const { return total_len_; }
  const std::vector<ProfilePoint>& points() const { return pts_; }
  const std::vector<PlanetRail>& rails() const { return rails_; }

  // Evaluates the closed profile at arbitrary arc-length `s` (wraps cleanly modulo total_len_).
  ProfilePoint sample_at_s(float s) const {
    if (pts_.empty()) return {};
    s = wrap_s(s);
    // Binary search on monotonically increasing `pts_[i].s`.
    auto it = std::upper_bound(pts_.begin(), pts_.end(), s,
                               [](float val, const ProfilePoint& p) { return val < p.s; });
    size_t i1 = (it == pts_.end()) ? 0 : static_cast<size_t>(it - pts_.begin());
    size_t i0 = (i1 == 0) ? (pts_.size() - 1) : (i1 - 1);
    const ProfilePoint& a = pts_[i0];
    const ProfilePoint& b = pts_[i1];
    float seg = (i1 == 0) ? (total_len_ - a.s) : (b.s - a.s);
    float t = (seg > 1e-5f) ? std::clamp((s - a.s) / seg, 0.0f, 1.0f) : 0.0f;
    if (i1 == 0 && s < a.s) t = std::clamp((s + total_len_ - a.s) / std::max(1e-5f, seg), 0.0f, 1.0f);

    ProfilePoint r;
    r.s = s;
    r.z = a.z + (b.z - a.z) * t;
    r.y = a.y + (b.y - a.y) * t;
    const Vec3 n = normalize(Vec3{0.0f, a.ny + (b.ny - a.ny) * t, a.nz + (b.nz - a.nz) * t});
    r.ny = n.y;
    r.nz = n.z;
    const Vec3 tg = normalize(Vec3{0.0f, a.ty + (b.ty - a.ty) * t, a.tz + (b.tz - a.tz) * t});
    r.ty = tg.y;
    r.tz = tg.z;
    r.half_w = a.half_w + (b.half_w - a.half_w) * t;
    r.zone = (t < 0.5f) ? a.zone : b.zone;
    return r;
  }

  // Finds the closest point on the planet surface to `world_pos` within a local arc-length window
  // around `hint_s` (preventing wall snap-through between inner and backside walls).
  SurfaceSample closest_near(Vec3 world_pos, float hint_s, float window = 580.0f) const {
    const float h_s = wrap_s(hint_s);
    float best_dist2 = 1e30f;
    float best_s = h_s;
    const size_t n = pts_.size();
    for (size_t i = 0; i < n; ++i) {
      const ProfilePoint& a = pts_[i];
      const ProfilePoint& b = pts_[(i + 1) % n];
      const float ds = wrapped_delta(a.s, h_s);
      if (std::fabs(ds) > window) continue;

      const float dz = b.z - a.z, dy = b.y - a.y;
      const float len2 = dz * dz + dy * dy;
      float t = 0.0f;
      if (len2 > 1e-6f) {
        t = std::clamp(((world_pos.z - a.z) * dz + (world_pos.y - a.y) * dy) / len2, 0.0f, 1.0f);
      }
      const float pz = a.z + dz * t;
      const float py = a.y + dy * t;
      const float qz = world_pos.z - pz;
      const float qy = world_pos.y - py;
      const float d2 = qz * qz + qy * qy;
      if (d2 < best_dist2) {
        best_dist2 = d2;
        const float seg_len = (i + 1 < n) ? (b.s - a.s) : (total_len_ - a.s);
        best_s = wrap_s(a.s + seg_len * t);
      }
    }

    const ProfilePoint p = sample_at_s(best_s);
    SurfaceSample out;
    out.s = best_s;
    out.half_w = p.half_w;
    out.zone = p.zone;
    out.normal = {0.0f, p.ny, p.nz};
    out.tangent = {0.0f, p.ty, p.tz};
    out.pos = {std::clamp(world_pos.x, -p.half_w, p.half_w), p.y, p.z};
    out.signed_h = (world_pos.y - p.y) * p.ny + (world_pos.z - p.z) * p.nz;
    return out;
  }

  float wrap_s(float s) const {
    if (total_len_ <= 0.0f) return 0.0f;
    s = std::fmod(s, total_len_);
    return s < 0.0f ? s + total_len_ : s;
  }

  float wrapped_delta(float a, float b) const {
    float d = a - b;
    if (d > total_len_ * 0.5f) d -= total_len_;
    if (d < -total_len_ * 0.5f) d += total_len_;
    return d;
  }

  // Starting spawn arc-length (center of the traditional lower flat ground, facing +Z toward the curled wall).
  float spawn_s() const { return spawn_s_; }

 private:
  void build_profile() {
    pts_.clear();
    // Helper to compute square-edged Figure-8 lateral half-width:
    // Wide square lobes on the lower ground & upper backside, pinched square waist at the vertical walls!
    auto width_for_zy = [](float z, float y) -> float {
      // Pinch smoothly around the vertical intersection waist (y in 450..1050), wide on lower & upper lobes.
      const float waist = std::exp(-std::pow((y - 750.0f) / 340.0f, 2.0f));
      const float side_lobe = (std::fabs(z) > 1300.0f && y > 100.0f && y < 1100.0f) ? 0.55f : 1.0f;
      return 920.0f - 360.0f * waist * side_lobe;
    };

    auto push_pt = [&](float z, float y, float nz, float ny, Zone zone) {
      if (!pts_.empty()) {
        const ProfilePoint& prev = pts_.back();
        if (std::hypot(z - prev.z, y - prev.y) < 1.0f) return;
      }
      ProfilePoint p;
      p.z = z;
      p.y = y;
      const Vec3 n = normalize(Vec3{0.0f, ny, nz});
      p.nz = n.z;
      p.ny = n.y;
      p.half_w = width_for_zy(z, y);
      p.zone = zone;
      pts_.push_back(p);
    };

    auto add_line = [&](float z0, float y0, float z1, float y1, float nz, float ny, int steps, Zone zone) {
      for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        push_pt(z0 + (z1 - z0) * t, y0 + (y1 - y0) * t, nz, ny, zone);
      }
    };

    // Adds a quarter-circle arc centered at (cz, cy) with radius `r`.
    // `concave == true` means the skateable normal points INWARD toward the arc center (quarter-pipe curl);
    // `concave == false` means the skateable normal points OUTWARD away from the arc center (planetary crest).
    auto add_arc = [&](float cz, float cy, float r, float a0_deg, float a1_deg, bool concave, int steps, Zone zone) {
      for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float a = (a0_deg + (a1_deg - a0_deg) * t) * (kPi / 180.0f);
        const float ca = std::cos(a), sa = std::sin(a);
        const float sgn = concave ? -1.0f : 1.0f;
        push_pt(cz + r * ca, cy + r * sa, sgn * ca, sgn * sa, zone);
      }
    };

    constexpr float kRIn = 260.0f;   // smooth quarter-pipe curl from lower flat ground up into vertical wall
    constexpr float kROut = 240.0f;  // smooth planetary crest over top & around backside / underside

    // 1. Lower flat ground: Z = -650 -> +650, Y = 0, N = (0, +1)
    add_line(-650.0f, 0.0f, 650.0f, 0.0f, 0.0f, 1.0f, 12, Zone::LowerGround);
    // 2. Concave curl UP into front vertical wall: (650, 0) -> (910, 260), N rotates +Y -> -Z
    add_arc(650.0f, kRIn, kRIn, -90.0f, 0.0f, true, 12, Zone::CurlUp);
    // 3. Front vertical wall: Z = +910, Y = 260 -> 1240, N = (0, 0, -1) (gravity pulls +Z into wall!)
    add_line(910.0f, 260.0f, 910.0f, 1240.0f, -1.0f, 0.0f, 10, Zone::FrontWall);
    // 4. Convex curl UP AND OVER top crest: (910, 1240) -> (1150, 1480), N rotates -Z -> +Y
    add_arc(1150.0f, 1240.0f, kROut, 180.0f, 90.0f, false, 12, Zone::TopCrest);
    // 5. Top right ridge: Y = 1480, Z = 1150 -> 1550, N = +Y
    add_line(1150.0f, 1480.0f, 1550.0f, 1480.0f, 0.0f, 1.0f, 6, Zone::TopCrest);
    // 6. Convex curl OVER onto backside wall: (1550, 1480) -> (1790, 1240), N rotates +Y -> +Z
    add_arc(1550.0f, 1240.0f, kROut, 90.0f, 0.0f, false, 12, Zone::TopCrest);
    // 7. Backside vertical wall: Z = +1790, Y = 1240 -> -520, N = +Z (gravity pulls -Z into backside!)
    add_line(1790.0f, 1240.0f, 1790.0f, -520.0f, 1.0f, 0.0f, 14, Zone::BacksideWall);
    // 8. Convex curl UNDER onto planet underside: (1790, -520) -> (1550, -760), N rotates +Z -> -Y
    add_arc(1550.0f, -520.0f, kROut, 0.0f, -90.0f, false, 12, Zone::Underside);
    // 9. Planet underside: Y = -760, Z = +1550 -> -1550, N = -Y (upside-down! gravity pulls +Y!)
    add_line(1550.0f, -760.0f, -1550.0f, -760.0f, 0.0f, -1.0f, 20, Zone::Underside);
    // 10. Convex curl UP far backside wall: (-1550, -760) -> (-1790, -520), N rotates -Y -> -Z
    add_arc(-1550.0f, -520.0f, kROut, -90.0f, -180.0f, false, 12, Zone::Underside);
    // 11. Far backside vertical wall: Z = -1790, Y = -520 -> 1240, N = -Z
    add_line(-1790.0f, -520.0f, -1790.0f, 1240.0f, -1.0f, 0.0f, 14, Zone::BacksideWall);
    // 12. Convex curl UP AND OVER far top crest: (-1790, 1240) -> (-1550, 1480), N rotates -Z -> +Y
    add_arc(-1550.0f, 1240.0f, kROut, 180.0f, 90.0f, false, 12, Zone::TopCrest);
    // 13. Top left ridge: Y = 1480, Z = -1550 -> -1150, N = +Y
    add_line(-1550.0f, 1480.0f, -1150.0f, 1480.0f, 0.0f, 1.0f, 6, Zone::TopCrest);
    // 14. Convex curl DOWN onto inner left wall: (-1150, 1480) -> (-910, 1240), N rotates +Y -> +Z
    add_arc(-1150.0f, 1240.0f, kROut, 90.0f, 0.0f, false, 12, Zone::TopCrest);
    // 15. Inner left vertical wall: Z = -910, Y = 1240 -> 260, N = +Z
    add_line(-910.0f, 1240.0f, -910.0f, 260.0f, 1.0f, 0.0f, 10, Zone::FrontWall);
    // 16. Concave curl BACK onto lower flat ground: (-910, 260) -> (-650, 0), N rotates +Z -> +Y
    add_arc(-650.0f, kRIn, kRIn, 180.0f, 270.0f, true, 12, Zone::CurlUp);

    // Drop duplicate closing point if identical to pts_[0].
    if (pts_.size() > 2 && std::hypot(pts_.back().z - pts_.front().z, pts_.back().y - pts_.front().y) < 1.0f) {
      pts_.pop_back();
    }

    // Compute arc lengths `s` and unit tangents `(tz, ty)`.
    float acc = 0.0f;
    const size_t n = pts_.size();
    for (size_t i = 0; i < n; ++i) {
      pts_[i].s = acc;
      const ProfilePoint& nxt = pts_[(i + 1) % n];
      const float dz = nxt.z - pts_[i].z, dy = nxt.y - pts_[i].y;
      const float seg = std::hypot(dz, dy);
      if (seg > 1e-5f) {
        pts_[i].tz = dz / seg;
        pts_[i].ty = dy / seg;
      }
      acc += seg;
    }
    total_len_ = acc;
    spawn_s_ = 450.0f;  // starts right on the lower flat ground (Z = -200, Y = 0), looking straight at the curled wall!

    // Continuous grind rails mounted along the planet surface (lower floor -> up wall -> over crest -> backside!).
    rails_.clear();
    rails_.push_back({-260.0f, 200.0f, total_len_ - 200.0f, 34.0f});
    rails_.push_back({260.0f, 200.0f, total_len_ - 200.0f, 34.0f});
    rails_.push_back({0.0f, 80.0f, 3400.0f, 34.0f});  // center hero rail running straight up the wall and over the top!
  }

  std::vector<ProfilePoint> pts_;
  std::vector<PlanetRail> rails_;
  float total_len_ = 0.0f;
  float spawn_s_ = 450.0f;
};

// ---- Procedural Warehouse-Textured 3D Planet Mesh Builder ----

inline Renderer::CustomTexture make_fallback_texture(uint8_t r0, uint8_t g0, uint8_t b0, uint8_t r1, uint8_t g1, uint8_t b1) {
  Renderer::CustomTexture tex;
  tex.width = 64;
  tex.height = 64;
  tex.rgba.resize(64u * 64u * 4u, 255);
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      const bool alt = (((x / 8) + (y / 8)) & 1) != 0;
      const bool border = (x % 16 == 0) || (y % 16 == 0);
      const size_t i = (static_cast<size_t>(y) * 64u + static_cast<size_t>(x)) * 4u;
      tex.rgba[i + 0] = border ? static_cast<uint8_t>(r0 / 2) : (alt ? r1 : r0);
      tex.rgba[i + 1] = border ? static_cast<uint8_t>(g0 / 2) : (alt ? g1 : g0);
      tex.rgba[i + 2] = border ? static_cast<uint8_t>(b0 / 2) : (alt ? b1 : b0);
      tex.rgba[i + 3] = 255;
    }
  }
  return tex;
}

// Extracts 4 distinct opaque Warehouse textures (floor wood, wall brick, crest concrete/steel, rail metal)
// directly from the runtime-loaded Scene (zero hardcoded retail data; falls back cleanly in headless tests).
inline std::vector<Renderer::CustomTexture> extract_warehouse_textures(const Scene* scene) {
  struct Cand {
    uint32_t idx = 0;
    float avg_r = 0, avg_g = 0, avg_b = 0, warmth = 0, luma = 0, var = 0;
    uint32_t w = 0, h = 0;
  };
  std::vector<Cand> cands;
  if (scene) {
    const uint32_t ntex = scene->info().texture_count;
    for (uint32_t i = 0; i < ntex; ++i) {
      ThpsTextureView tv{};
      if (!scene->texture(i, &tv) || tv.width < 32 || tv.height < 32 || !tv.rgba) continue;
      bool opaque = true;
      double sr = 0, sg = 0, sb = 0, sl2 = 0;
      const size_t np = static_cast<size_t>(tv.width) * tv.height;
      for (size_t p = 0; p < np; ++p) {
        if (tv.rgba[p * 4 + 3] < 240) { opaque = false; break; }
        const double r = tv.rgba[p * 4 + 0] / 255.0;
        const double g = tv.rgba[p * 4 + 1] / 255.0;
        const double b = tv.rgba[p * 4 + 2] / 255.0;
        sr += r; sg += g; sb += b;
        const double l = 0.299 * r + 0.587 * g + 0.114 * b;
        sl2 += l * l;
      }
      if (!opaque) continue;
      Cand c;
      c.idx = i;
      c.w = tv.width;
      c.h = tv.height;
      c.avg_r = static_cast<float>(sr / static_cast<double>(np));
      c.avg_g = static_cast<float>(sg / static_cast<double>(np));
      c.avg_b = static_cast<float>(sb / static_cast<double>(np));
      c.luma = 0.299f * c.avg_r + 0.587f * c.avg_g + 0.114f * c.avg_b;
      c.warmth = c.avg_r - c.avg_b;
      c.var = static_cast<float>(sl2 / static_cast<double>(np)) - c.luma * c.luma;
      if (c.luma < 0.12f || c.luma > 0.92f) continue;
      cands.push_back(c);
    }
  }

  auto copy_tex = [&](uint32_t idx) -> Renderer::CustomTexture {
    ThpsTextureView tv{};
    Renderer::CustomTexture out;
    if (scene && scene->texture(idx, &tv) && tv.rgba) {
      out.width = tv.width;
      out.height = tv.height;
      out.rgba.assign(tv.rgba, tv.rgba + static_cast<size_t>(tv.width) * tv.height * 4u);
    }
    return out;
  };

  std::vector<Renderer::CustomTexture> out;
  if (cands.size() >= 4) {
    std::vector<bool> used(cands.size(), false);
    auto pick_best = [&](auto score_fn) -> Renderer::CustomTexture {
      size_t best = 0;
      float best_s = -1e9f;
      for (size_t i = 0; i < cands.size(); ++i) {
        if (used[i]) continue;
        const float sc = score_fn(cands[i]);
        if (sc > best_s) { best_s = sc; best = i; }
      }
      used[best] = true;
      return copy_tex(cands[best].idx);
    };
    // 0: Floor (warm wood/tan medium luma)
    out.push_back(pick_best([](const Cand& c) { return c.warmth * 2.5f + c.luma * 0.8f - std::fabs(c.luma - 0.48f); }));
    // 1: Wall (textured brick/red-brown)
    out.push_back(pick_best([](const Cand& c) { return c.warmth * 2.0f + c.var * 6.0f - std::fabs(c.luma - 0.36f); }));
    // 2: Crest / Backside (cool concrete / steel)
    out.push_back(pick_best([](const Cand& c) { return -std::fabs(c.warmth) * 2.5f + c.luma * 0.6f + c.var * 3.0f; }));
    // 3: Guard wall / Rail metal (darker industrial)
    out.push_back(pick_best([](const Cand& c) { return -c.luma * 1.5f + c.var * 4.0f; }));
    return out;
  }

  // Fallback synthetic Warehouse-inspired textures (headless tests without a retail package).
  out.push_back(make_fallback_texture(155, 112, 74, 140, 98, 62));   // 0: warm wood floor
  out.push_back(make_fallback_texture(138, 86, 66, 120, 72, 54));    // 1: warehouse brick wall
  out.push_back(make_fallback_texture(118, 126, 134, 102, 110, 118));// 2: steel / concrete crest
  out.push_back(make_fallback_texture(62, 68, 76, 84, 92, 102));     // 3: metal coping / rails
  return out;
}

// Builds the full 3D Square-Edged Figure-8 Planet mesh using the extracted Warehouse textures.
inline Renderer::CustomMesh build_planet_mesh(const Figure8Planet& planet, const Scene* warehouse_scene) {
  Renderer::CustomMesh mesh;
  mesh.textures = extract_warehouse_textures(warehouse_scene);

  // Per-texture triangle buckets so we emit just 4 clean tiling batches (0..3).
  struct TriBucket {
    std::vector<ThpsVertex> v;
    std::vector<uint32_t> i;
  };
  TriBucket buckets[4];

  auto shade = [](Vec3 n, float boost = 1.0f) -> uint8_t {
    static const Vec3 kSun1 = normalize(Vec3{0.35f, 0.72f, 0.58f});
    static const Vec3 kSun2 = normalize(Vec3{-0.45f, -0.60f, -0.65f});
    const float lit = 0.62f + 0.34f * std::max(0.0f, dot(n, kSun1)) + 0.22f * std::max(0.0f, dot(n, kSun2));
    return static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(lit * boost * 128.0f)), 72, 156));
  };

  auto emit_tri = [&](int tex_idx, Vec3 a, Vec3 b, Vec3 c, Vec3 outward_n,
                      const float uva[2], const float uvb[2], const float uvc[2],
                      float tint_r = 1.0f, float tint_g = 1.0f, float tint_b = 1.0f) {
    // Enforce GL_CW front-face winding in left-handed Y-up: dot(cross(b - a, c - a), outward_n) >= 0.
    Vec3 fn = cross(b - a, c - a);
    if (dot(fn, outward_n) < 0.0f) {
      std::swap(b, c);
      std::swap(uvb, uvc);
    }
    const uint8_t s = shade(outward_n);
    const uint8_t r = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(s * tint_r)), 20, 220));
    const uint8_t g = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(s * tint_g)), 20, 220));
    const uint8_t bl = static_cast<uint8_t>(std::clamp(static_cast<int>(std::lround(s * tint_b)), 20, 220));

    TriBucket& bk = buckets[std::clamp(tex_idx, 0, 3)];
    const uint32_t base = static_cast<uint32_t>(bk.v.size());
    const Vec3 pts[3] = {a, b, c};
    const float* uvs[3] = {uva, uvb, uvc};
    for (int k = 0; k < 3; ++k) {
      ThpsVertex tv{};
      tv.pos[0] = pts[k].x; tv.pos[1] = pts[k].y; tv.pos[2] = pts[k].z;
      tv.uv[0] = uvs[k][0]; tv.uv[1] = uvs[k][1];
      tv.rgba[0] = r; tv.rgba[1] = g; tv.rgba[2] = bl; tv.rgba[3] = 255;
      bk.v.push_back(tv);
      bk.i.push_back(base + static_cast<uint32_t>(k));
    }
  };

  auto emit_quad = [&](int tex_idx, Vec3 p00, Vec3 p10, Vec3 p11, Vec3 p01, Vec3 outward_n,
                       float u0, float v0, float u1, float v1,
                       float tr = 1.0f, float tg = 1.0f, float tb = 1.0f) {
    const float uv00[2] = {u0, v0}, uv10[2] = {u1, v0}, uv11[2] = {u1, v1}, uv01[2] = {u0, v1};
    emit_tri(tex_idx, p00, p01, p11, outward_n, uv00, uv01, uv11, tr, tg, tb);
    emit_tri(tex_idx, p00, p11, p10, outward_n, uv00, uv11, uv10, tr, tg, tb);
  };

  const auto& pts = planet.points();
  const size_t n = pts.size();
  constexpr float kTexScale = 1.0f / 220.0f;
  constexpr float kCurbH = 115.0f;
  constexpr float kCurbW = 48.0f;

  // 1. Continuous skateable Figure-8 planet surface + raised Warehouse guard walls along both sides.
  for (size_t i = 0; i < n; ++i) {
    const ProfilePoint& a = pts[i];
    const ProfilePoint& b = pts[(i + 1) % n];
    const float s0 = a.s;
    const float s1 = (i + 1 < n) ? b.s : planet.total_length();
    const Vec3 na{0.0f, a.ny, a.nz};
    const Vec3 nb{0.0f, b.ny, b.nz};
    const Vec3 nmid = normalize(na + nb);

    // Choose Warehouse texture by zone so lower ground, curled walls, crests, and underside read clearly!
    int surf_tex = 0;
    float tr = 1.0f, tg = 1.0f, tb = 1.0f;
    if (a.zone == Zone::FrontWall || a.zone == Zone::CurlUp) {
      surf_tex = 1;  // Warehouse brick / wall
    } else if (a.zone == Zone::TopCrest) {
      surf_tex = 2;  // Concrete / steel crest
      tr = 1.06f; tg = 1.04f; tb = 1.0f;
    } else if (a.zone == Zone::BacksideWall || a.zone == Zone::Underside) {
      surf_tex = (a.zone == Zone::BacksideWall) ? 1 : 2;
      tr = 0.90f; tg = 0.96f; tb = 1.12f;  // subtle cool cosmic tint on the backside of the planet
    }

    const Vec3 aL{-a.half_w, a.y, a.z}, aR{a.half_w, a.y, a.z};
    const Vec3 bL{-b.half_w, b.y, b.z}, bR{b.half_w, b.y, b.z};
    emit_quad(surf_tex, aL, aR, bR, bL, nmid, -a.half_w * kTexScale, s0 * kTexScale, a.half_w * kTexScale, s1 * kTexScale, tr, tg, tb);

    // Raised guard walls on left (-X) and right (+X) edges following the planet normal.
    for (float side : {-1.0f, 1.0f}) {
      const Vec3 a_in{side * a.half_w, a.y, a.z};
      const Vec3 b_in{side * b.half_w, b.y, b.z};
      const Vec3 a_top = a_in + na * kCurbH;
      const Vec3 b_top = b_in + nb * kCurbH;
      const Vec3 a_out{side * (a.half_w + kCurbW), a.y, a.z};
      const Vec3 b_out{side * (b.half_w + kCurbW), b.y, b.z};
      const Vec3 a_out_top = a_out + na * kCurbH;
      const Vec3 b_out_top = b_out + nb * kCurbH;

      // Inner wall facing skater
      emit_quad(3, a_in, a_top, b_top, b_in, {-side, 0.0f, 0.0f}, 0.0f, s0 * kTexScale, 0.5f, s1 * kTexScale);
      // Top coping cap
      emit_quad(2, a_top, a_out_top, b_out_top, b_top, nmid, 0.0f, s0 * kTexScale, 0.3f, s1 * kTexScale, 1.15f, 1.05f, 0.85f);
      // Outer skirt facing outward
      emit_quad(1, a_out, b_out, b_out_top, a_out_top, {side, 0.0f, 0.0f}, 0.0f, s0 * kTexScale, 0.5f, s1 * kTexScale);
    }

    // Solid side-face skirt connecting surface down into the planetary core (so the "8" block looks solid from the side!).
    const Vec3 core{0.0f, 220.0f, 0.0f};
    for (float side : {-1.0f, 1.0f}) {
      const Vec3 p0{side * (a.half_w + kCurbW), a.y, a.z};
      const Vec3 p1{side * (b.half_w + kCurbW), b.y, b.z};
      const Vec3 c0{side * (a.half_w + kCurbW), core.y + (a.y - core.y) * 0.55f, a.z * 0.65f};
      const Vec3 c1{side * (b.half_w + kCurbW), core.y + (b.y - core.y) * 0.55f, b.z * 0.65f};
      emit_quad(1, p0, p1, c1, c0, {side, 0.0f, 0.0f}, s0 * kTexScale, 0.0f, s1 * kTexScale, 1.0f, 0.78f, 0.78f, 0.82f);
    }
  }

  // 2. Elevated metal grind rails mounted along the planet surface (including up the wall & over the top!).
  for (const PlanetRail& rl : planet.rails()) {
    const float span = rl.s_end - rl.s_start;
    const int segs = std::max(8, static_cast<int>(span / 95.0f));
    constexpr float kRw = 9.0f, kRh = 8.0f;
    for (int i = 0; i < segs; ++i) {
      const float s0 = rl.s_start + span * (static_cast<float>(i) / static_cast<float>(segs));
      const float s1 = rl.s_start + span * (static_cast<float>(i + 1) / static_cast<float>(segs));
      const ProfilePoint pa = planet.sample_at_s(s0);
      const ProfilePoint pb = planet.sample_at_s(s1);
      const Vec3 na{0.0f, pa.ny, pa.nz}, nb{0.0f, pb.ny, pb.nz};
      const Vec3 nmid = normalize(na + nb);
      const Vec3 ca = Vec3{rl.x, pa.y, pa.z} + na * rl.height;
      const Vec3 cb = Vec3{rl.x, pb.y, pb.z} + nb * rl.height;
      // Top bar + both sides of the rail
      emit_quad(3, ca + Vec3{-kRw, 0, 0}, ca + Vec3{kRw, 0, 0}, cb + Vec3{kRw, 0, 0}, cb + Vec3{-kRw, 0, 0}, nmid, 0, 0, 1, 1, 1.35f, 1.35f, 1.45f);
      emit_quad(3, ca + Vec3{-kRw, 0, 0} - na * kRh, ca + Vec3{-kRw, 0, 0}, cb + Vec3{-kRw, 0, 0}, cb + Vec3{-kRw, 0, 0} - nb * kRh, {-1, 0, 0}, 0, 0, 1, 1);
      emit_quad(3, ca + Vec3{kRw, 0, 0}, ca + Vec3{kRw, 0, 0} - na * kRh, cb + Vec3{kRw, 0, 0} - nb * kRh, cb + Vec3{kRw, 0, 0}, {1, 0, 0}, 0, 0, 1, 1);
      // Support stanchion every 4th segment
      if (i % 4 == 0) {
        const Vec3 base_a{rl.x, pa.y, pa.z};
        const Vec3 base_b = base_a + Vec3{0.0f, pa.ty * 10.0f, pa.tz * 10.0f};
        emit_quad(3, base_a + Vec3{-5, 0, 0}, ca + Vec3{-5, 0, 0}, ca + Vec3{5, 0, 0}, base_a + Vec3{5, 0, 0}, {0.0f, -pa.ty, -pa.tz}, 0, 0, 1, 1);
        emit_quad(3, base_a + Vec3{5, 0, 0}, ca + Vec3{5, 0, 0}, ca + Vec3{5, 0, 0} + Vec3{0, pa.ty * 10.0f, pa.tz * 10.0f}, base_b + Vec3{5, 0, 0}, {1, 0, 0}, 0, 0, 1, 1);
      }
    }
  }

  // Merge the 4 buckets into `mesh`.
  for (int b = 0; b < 4; ++b) {
    if (buckets[b].i.empty()) continue;
    const uint32_t vbase = static_cast<uint32_t>(mesh.vertices.size());
    const uint32_t first_idx = static_cast<uint32_t>(mesh.indices.size());
    mesh.vertices.insert(mesh.vertices.end(), buckets[b].v.begin(), buckets[b].v.end());
    for (uint32_t idx : buckets[b].i) mesh.indices.push_back(vbase + idx);
    ThpsBatch batch{};
    batch.first_index = first_idx;
    batch.index_count = static_cast<uint32_t>(buckets[b].i.size());
    batch.texture = b;
    batch.blend = THPS_BLEND_OPAQUE;
    batch.tiling = 1;
    mesh.batches.push_back(batch);
  }
  return mesh;
}

// ---- Deterministic 30 Hz Planetary Skater Simulation ----

struct PlanetSkaterState {
  Vec3 pos{0, 0, -200};
  Vec3 vel{0, 0, 0};
  Vec3 up{0, 1, 0};
  Vec3 fwd{0, 0, 1};
  float s_param = 450.0f;
  Zone zone = Zone::LowerGround;

  bool grounded = true;
  bool grinding = false;
  int rail_idx = -1;
  bool crouched = false;
  int jump_charge = 0;
  int air_ticks = 0;
  int trick_ticks = 0;
  int trick_kind = 0;   // 0=none, 1=kickflip, 2=grab
  float flip_rad = 0.0f;
  int32_t anim_id = 0;
  int32_t anim_frame = 0;

  int total_score = 0;
  int combo_pts = 0;
  int combo_mult = 0;
  std::string last_trick;

  // Smoothly oriented 3D planetary chase camera.
  Vec3 cam_pos{0, 130, -450};
  Vec3 cam_up{0, 1, 0};
  Vec3 cam_fwd{0, 0, 1};
  bool cam_init = false;
};

inline Vec3 rotate_around_axis(Vec3 v, Vec3 axis, float rad) {
  const float c = std::cos(rad), s = std::sin(rad);
  return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0f - c));
}

inline void reset_planet_skater(PlanetSkaterState& st, const Figure8Planet& planet, float lateral_x = 0.0f) {
  st = PlanetSkaterState{};
  st.s_param = planet.spawn_s();
  const ProfilePoint sp = planet.sample_at_s(st.s_param);
  st.pos = {lateral_x, sp.y, sp.z};
  st.up = {0.0f, sp.ny, sp.nz};
  st.fwd = {0.0f, sp.ty, sp.tz};
  st.vel = st.fwd * 12.0f;
  st.zone = sp.zone;
  st.grounded = true;
  st.cam_pos = st.pos - st.fwd * 240.0f + st.up * 115.0f;
  st.cam_up = st.up;
  st.cam_fwd = normalize(st.fwd - st.up * 0.14f);
  st.cam_init = true;
}

inline void step_planet_skater(PlanetSkaterState& st, const Figure8Planet& planet, const phys::Input& in) {
  const SurfaceSample surf = planet.closest_near(st.pos, st.s_param);
  st.s_param = surf.s;
  st.zone = surf.zone;

  // Smoothly align skater's local UP vector to the planet surface normal (fast on ground, smooth in air).
  const float up_blend = st.grounded ? 0.42f : 0.18f;
  st.up = normalize(st.up * (1.0f - up_blend) + surf.normal * up_blend);
  // Keep `fwd` strictly tangent to `st.up`.
  Vec3 proj_fwd = st.fwd - st.up * dot(st.fwd, st.up);
  if (dot(proj_fwd, proj_fwd) < 1e-4f) proj_fwd = surf.tangent;
  st.fwd = normalize(proj_fwd);

  // Steering around local `st.up` (in left-handed Y-up: positive angle around +up turns right, negative turns left).
  float steer = 0.0f;
  if (in.left) steer -= 1.0f;
  if (in.right) steer += 1.0f;
  if (in.analog_x != 0) steer = static_cast<float>(in.analog_x) / 127.0f;
  if (in.hold_spin_l) steer -= 1.25f;
  if (in.hold_spin_r) steer += 1.25f;

  const float turn_rate = st.grounded ? 0.068f : 0.095f;
  if (std::fabs(steer) > 0.01f && !st.grinding) {
    // Rotate heading around local UP; on ground also carve velocity smoothly with the board!
    const float ang = steer * turn_rate;
    st.fwd = normalize(rotate_around_axis(st.fwd, st.up, ang));
    if (st.grounded) {
      const float spd = std::sqrt(dot(st.vel, st.vel));
      const Vec3 carved = rotate_around_axis(st.vel, st.up, ang);
      st.vel = normalize(carved * 0.65f + st.fwd * (spd * 0.35f + 0.001f)) * spd;
    }
  }

  // Crouch & Ollie charge / release (pops straight along local planet normal `+st.up`!).
  if ((st.grounded || st.grinding) && in.ollie) {
    st.crouched = true;
    st.jump_charge = std::min(14, st.jump_charge + 1);
  } else if ((st.grounded || st.grinding) && st.crouched && !in.ollie) {
    const float pop = 26.0f + static_cast<float>(st.jump_charge) * 1.15f;
    st.vel = st.vel - st.up * dot(st.vel, st.up) + st.up * pop;
    st.grounded = false;
    st.grinding = false;
    st.rail_idx = -1;
    st.crouched = false;
    st.jump_charge = 0;
    st.air_ticks = 1;
    st.anim_id = 4;  // ollie
    st.anim_frame = 0;
  } else if (!in.ollie) {
    st.crouched = false;
    st.jump_charge = 0;
  }

  if (st.grinding) {
    // Follow the rail smoothly along the curved Figure-8 planet surface!
    const PlanetRail& rl = planet.rails()[static_cast<size_t>(st.rail_idx)];
    const float dir_sgn = (dot(st.fwd, surf.tangent) >= 0.0f) ? 1.0f : -1.0f;
    const float rail_spd = std::max(26.0f, std::sqrt(dot(st.vel, st.vel)));
    st.s_param = planet.wrap_s(st.s_param + dir_sgn * rail_spd);
    const ProfilePoint np = planet.sample_at_s(st.s_param);
    st.up = {0.0f, np.ny, np.nz};
    st.fwd = Vec3{0.0f, np.ty, np.tz} * dir_sgn;
    st.pos = Vec3{rl.x, np.y, np.z} + st.up * rl.height;
    st.vel = st.fwd * rail_spd;
    st.combo_pts += 25;
    st.anim_id = 20;  // grind pose
    if (st.s_param < rl.s_start || st.s_param > rl.s_end) {
      st.grinding = false;
      st.rail_idx = -1;
      st.grounded = false;
    }
  } else if (st.grounded) {
    // Push / cruise / brake along local tangent plane.
    float spd = dot(st.vel, st.fwd);
    if (in.up || in.analog_y < -30) {
      spd = std::min(44.0f, spd + 1.85f);
    } else if (in.down || in.analog_y > 30) {
      spd = std::max(0.0f, spd - 2.4f);
    } else {
      spd *= 0.992f;  // light rolling resistance so you glide smoothly up walls and over the top!
    }
    st.vel = st.fwd * spd;
    st.pos = st.pos + st.vel;

    // Re-project cleanly onto the curved planet surface so riding up the wall & over the top is seamless!
    const SurfaceSample next_s = planet.closest_near(st.pos, st.s_param);
    st.s_param = next_s.s;
    st.zone = next_s.zone;
    st.up = next_s.normal;
    // Project velocity and heading onto new tangent plane while preserving speed around curves!
    Vec3 vtan = st.vel - st.up * dot(st.vel, st.up);
    const float vlen = std::sqrt(dot(vtan, vtan));
    if (vlen > 1e-4f) {
      st.fwd = vtan * (1.0f / vlen);
      st.vel = st.fwd * spd;
    } else {
      st.fwd = normalize(st.fwd - st.up * dot(st.fwd, st.up));
      st.vel = st.fwd * spd;
    }
    st.pos = {std::clamp(st.pos.x, -next_s.half_w + 22.0f, next_s.half_w - 22.0f), next_s.pos.y, next_s.pos.z};

    // Bank smoothly off the left/right Warehouse side walls.
    if (std::fabs(st.pos.x) >= next_s.half_w - 22.5f) {
      if ((st.pos.x > 0 && st.vel.x > 0) || (st.pos.x < 0 && st.vel.x < 0)) {
        st.vel.x = -st.vel.x * 0.65f;
        const float nspd = std::sqrt(dot(st.vel, st.vel));
        if (nspd > 1e-3f) st.fwd = st.vel * (1.0f / nspd);
      }
    }

    // Bank combo points on clean landing!
    if (st.combo_pts > 0) {
      st.total_score += st.combo_pts * std::max(1, st.combo_mult);
      st.combo_pts = 0;
      st.combo_mult = 0;
    }
    st.air_ticks = 0;
    st.trick_ticks = 0;
    st.trick_kind = 0;
    st.flip_rad = 0.0f;
    st.anim_id = st.crouched ? 2 : (spd > 6.0f ? 1 : 0);
  } else {
    // Airborne! Planetary gravity pulls directly INTO the closest planet surface (`-surf.normal`)!
    // On the vertical wall, jumping launches you off the wall and pulls you right BACK INTO THE WALL!
    constexpr float kPlanetGravity = 2.65f;
    st.vel = st.vel - surf.normal * kPlanetGravity;
    st.pos = st.pos + st.vel;
    ++st.air_ticks;

    // Mid-air tricks: Flip (`X`) and Grab (`C`).
    if (st.trick_ticks > 0) {
      --st.trick_ticks;
      if (st.trick_kind == 1) st.flip_rad += 0.42f;
    } else {
      if (in.flip) {
        st.trick_kind = 1;
        st.trick_ticks = 14;
        st.combo_pts += 450;
        st.combo_mult = std::max(1, st.combo_mult + 1);
        st.last_trick = "PLANET KICKFLIP";
        st.anim_id = 14;
      } else if (in.grab) {
        st.trick_kind = 2;
        st.trick_ticks = 14;
        st.combo_pts += 350;
        st.combo_mult = std::max(1, st.combo_mult + 1);
        st.last_trick = "GRAVITY GRAB";
        st.anim_id = 16;
      }
    }

    const SurfaceSample next_s = planet.closest_near(st.pos, st.s_param);
    st.s_param = next_s.s;
    st.zone = next_s.zone;

    // Keep laterally inside the Figure-8 track walls.
    if (st.pos.x > next_s.half_w - 22.0f) { st.pos.x = next_s.half_w - 22.0f; st.vel.x = std::min(0.0f, -st.vel.x * 0.5f); }
    if (st.pos.x < -next_s.half_w + 22.0f) { st.pos.x = -next_s.half_w + 22.0f; st.vel.x = std::max(0.0f, -st.vel.x * 0.5f); }

    // Check rail grind snap (`Z` / Triangle while descending near any rail!).
    if (in.grind && dot(st.vel, next_s.normal) <= 6.0f) {
      const auto& rails = planet.rails();
      for (size_t ri = 0; ri < rails.size(); ++ri) {
        const PlanetRail& rl = rails[ri];
        if (next_s.s < rl.s_start || next_s.s > rl.s_end) continue;
        if (std::fabs(st.pos.x - rl.x) < 42.0f && std::fabs(next_s.signed_h - rl.height) < 34.0f) {
          st.grinding = true;
          st.rail_idx = static_cast<int>(ri);
          st.combo_pts += 300;
          st.combo_mult = std::max(1, st.combo_mult + 1);
          st.last_trick = "50-50 PLANET GRIND";
          break;
        }
      }
    }

    // Touchdown on the planet surface (works identically on flat floor, vertical wall, crest, and backside!).
    if (!st.grinding && next_s.signed_h <= 0.0f && dot(st.vel, next_s.normal) <= 0.0f) {
      st.grounded = true;
      st.up = next_s.normal;
      st.pos = {st.pos.x, next_s.pos.y, next_s.pos.z};
      st.vel = st.vel - st.up * dot(st.vel, st.up);
      const float spd = std::sqrt(dot(st.vel, st.vel));
      if (spd > 1.0f) st.fwd = st.vel * (1.0f / spd);
      st.flip_rad = 0.0f;
    }
  }

  st.anim_frame = (st.anim_frame + 0x10000) & 0x1FFFFF;

  // Smoothly update 3D planetary chase camera so it glides seamlessly up the wall & over the top!
  const Vec3 target_pos = st.pos - st.fwd * 255.0f + st.up * 118.0f;
  const Vec3 target_look = st.pos + st.fwd * 140.0f + st.up * 48.0f;
  const Vec3 target_fwd = normalize(target_look - target_pos);
  if (!st.cam_init) {
    st.cam_pos = target_pos;
    st.cam_up = st.up;
    st.cam_fwd = target_fwd;
    st.cam_init = true;
  } else {
    st.cam_pos = st.cam_pos * 0.78f + target_pos * 0.22f;
    st.cam_up = normalize(st.cam_up * 0.84f + st.up * 0.16f);
    st.cam_fwd = normalize(st.cam_fwd * 0.78f + target_fwd * 0.22f);
  }
}

inline CamView planet_camera_view(const PlanetSkaterState& st) {
  CamView cv;
  cv.pos = st.cam_pos;
  cv.fwd = normalize(st.cam_fwd);
  Vec3 r = cross(st.cam_up, cv.fwd);
  if (dot(r, r) < 1e-6f) r = {1.0f, 0.0f, 0.0f};
  cv.right = normalize(r);
  cv.up = normalize(cross(cv.fwd, cv.right));
  cv.vfov = 62.0f * (kPi / 180.0f);
  return cv;
}

// Re-orients Tony Hawk's upright posed vertices into the skater's exact 3D planetary basis (right, up, fwd).
inline void orient_skater_to_planet(std::span<ThpsVertex> verts, Vec3 src_pos, Vec3 src_heading,
                                    const PlanetSkaterState& st) {
  const Vec3 src_fwd = normalize(Vec3{src_heading.x, 0.0f, src_heading.z});
  const Vec3 src_right = normalize(cross(Vec3{0.0f, 1.0f, 0.0f}, src_fwd));
  const Vec3 src_up{0.0f, 1.0f, 0.0f};

  const Vec3 dst_up = normalize(st.up);
  const Vec3 dst_fwd = normalize(st.fwd - dst_up * dot(st.fwd, dst_up));
  const Vec3 dst_right = normalize(cross(dst_up, dst_fwd));
  const float cf = std::cos(st.flip_rad), sf = std::sin(st.flip_rad);

  // Measure lowest vertex (skateboard wheels) so the board sits flush on the planet surface/rail.
  float min_ly = 1e9f;
  for (const ThpsVertex& v : verts) {
    const float ly = v.pos[1] - src_pos.y;
    if (ly < min_ly) min_ly = ly;
  }
  const float lift = (min_ly < 1e8f) ? (-min_ly) : 28.0f;

  for (ThpsVertex& v : verts) {
    const Vec3 d{v.pos[0] - src_pos.x, v.pos[1] - src_pos.y, v.pos[2] - src_pos.z};
    float lx = dot(d, src_right);
    float ly = dot(d, src_up) + lift;
    float lz = dot(d, src_fwd);
    if (st.flip_rad != 0.0f) {
      const float cy = ly - 36.0f;
      const float rx = lx * cf - cy * sf;
      const float ry = lx * sf + cy * cf;
      lx = rx;
      ly = ry + 36.0f;
    }
    const Vec3 wp = st.pos + dst_right * lx + dst_up * ly + dst_fwd * lz;
    v.pos[0] = wp.x;
    v.pos[1] = wp.y;
    v.pos[2] = wp.z;
  }
}

}  // namespace thps::figure8
