// Headless unit & GLES 3.0 shader tests for Warehouse + realistic lighting, shadow mapping,
// fake-beam stripping, window detection, fire barrel placement, and raytraced occlusion.
// Uses only synthetic room geometry (zero retail data needed).
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "gl_context.h"
#include "renderer.h"
#include "warehouse_plus.h"
#include "warehouse_plus_shader.h"

namespace {

int fails = 0;

void check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++fails;
  }
}

struct SyntheticRoom {
  std::vector<ThpsVertex> verts;
  std::vector<uint32_t> indices;
  std::vector<ThpsBatch> batches;
  std::vector<ThpsOwner> owners;
  std::vector<thps::WhpTexStats> tex_stats;

  uint32_t add_owner(uint32_t kind, uint32_t key) {
    owners.push_back({kind, key});
    return static_cast<uint32_t>(owners.size());
  }

  // Adds a CW quad with normal = normalize(cross(p1-p0, p2-p0)).
  void add_quad(thps::Vec3 p0, thps::Vec3 p1, thps::Vec3 p2, thps::Vec3 p3,
                uint8_t r, uint8_t g, uint8_t b, uint32_t part, int32_t tex, uint8_t blend) {
    const uint32_t first_idx = static_cast<uint32_t>(indices.size());
    const uint32_t base = static_cast<uint32_t>(verts.size());
    const thps::Vec3 pts[4] = {p0, p1, p2, p3};
    const float uvs[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    for (int i = 0; i < 4; ++i) {
      ThpsVertex v{};
      v.pos[0] = pts[i].x; v.pos[1] = pts[i].y; v.pos[2] = pts[i].z;
      v.uv[0] = uvs[i][0]; v.uv[1] = uvs[i][1];
      v.rgba[0] = r; v.rgba[1] = g; v.rgba[2] = b; v.rgba[3] = 255;
      v.part = part;
      verts.push_back(v);
    }
    indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
    indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    if (!batches.empty() && batches.back().texture == tex && batches.back().blend == blend) {
      batches.back().index_count += 6;
    } else {
      ThpsBatch batch{};
      batch.first_index = first_idx;
      batch.index_count = 6;
      batch.texture = tex;
      batch.blend = blend;
      batch.tiling = 0;
      batches.push_back(batch);
    }
  }
};

SyntheticRoom make_synthetic_warehouse() {
  SyntheticRoom rm;
  // tex 0 = concrete/brick, tex 1 = bright window grid
  rm.tex_stats.push_back({0.02f, 0.0f, 0.45f});
  rm.tex_stats.push_back({0.75f, 0.0f, 0.85f});

  const uint32_t own_floor = rm.add_owner(0, 1);
  const uint32_t own_wall = rm.add_owner(0, 2);
  const uint32_t own_win1 = rm.add_owner(0, 3);
  const uint32_t own_win2 = rm.add_owner(0, 4);
  const uint32_t own_booth = rm.add_owner(0, 5);
  const uint32_t own_lamp = rm.add_owner(0, 6);
  const uint32_t own_beam = rm.add_owner(0, 7);
  const uint32_t own_divider = rm.add_owner(0, 8);

  // Subdivided 6000x6000 floor at y = 0 (normal +Y).
  for (int gx = 0; gx < 6; ++gx) {
    for (int gz = 0; gz < 6; ++gz) {
      const float x0 = static_cast<float>(gx * 1000), x1 = x0 + 1000.0f;
      const float z0 = static_cast<float>(gz * 1000), z1 = z0 + 1000.0f;
      rm.add_quad({x0, 0, z0}, {x0, 0, z1}, {x1, 0, z1}, {x1, 0, z0}, 128, 128, 128, own_floor, 0, THPS_BLEND_OPAQUE);
    }
  }
  // Outer walls up to y = 2600.
  rm.add_quad({0, 0, 0}, {0, 2600, 0}, {0, 2600, 6000}, {0, 0, 6000}, 90, 90, 90, own_wall, 0, THPS_BLEND_OPAQUE);          // -X wall (+X normal)
  rm.add_quad({6000, 0, 6000}, {6000, 2600, 6000}, {6000, 2600, 0}, {6000, 0, 0}, 90, 90, 90, own_wall, 0, THPS_BLEND_OPAQUE);  // +X wall (-X normal)
  rm.add_quad({0, 0, 6000}, {0, 2600, 6000}, {6000, 2600, 6000}, {6000, 0, 6000}, 90, 90, 90, own_wall, 0, THPS_BLEND_OPAQUE);  // +Z wall
  rm.add_quad({6000, 0, 0}, {6000, 2600, 0}, {0, 2600, 0}, {0, 0, 0}, 90, 90, 90, own_wall, 0, THPS_BLEND_OPAQUE);              // -Z wall

  // Two high exterior sunlit windows on the -X wall (y = 1700..2200, normal +X).
  rm.add_quad({5, 1700, 1400}, {5, 2200, 1400}, {5, 2200, 1800}, {5, 1700, 1800}, 220, 220, 140, own_win1, 1, THPS_BLEND_OPAQUE);
  rm.add_quad({5, 1700, 4200}, {5, 2200, 4200}, {5, 2200, 4600}, {5, 1700, 4600}, 220, 220, 140, own_win2, 1, THPS_BLEND_OPAQUE);

  // Mid-height interior booth frame (y = 750..1050) that MUST NOT be mistaken for an exterior high window!
  rm.add_quad({4800, 750, 2800}, {4800, 1050, 2800}, {4800, 1050, 3200}, {4800, 750, 3200}, 240, 240, 220, own_booth, 0, THPS_BLEND_OPAQUE);

  // Small interior divider wall at x = 3000, z = 2500..3500, y = 0..600 to test raytraced occlusion.
  rm.add_quad({3000, 0, 2500}, {3000, 600, 2500}, {3000, 600, 3500}, {3000, 0, 3500}, 80, 80, 80, own_divider, 0, THPS_BLEND_OPAQUE);

  // Hanging pendant lamp bulb (bright warm untextured downward quad at y = 620).
  rm.add_quad({5000, 620, 3000}, {5120, 620, 3000}, {5120, 620, 3120}, {5000, 620, 3120}, 255, 220, 120, own_lamp, -1, THPS_BLEND_OPAQUE);

  // Fake PS1 additive untextured light cone (blend = 1, texture = -1) that MUST be stripped!
  rm.add_quad({10, 2100, 1500}, {10, 2100, 1700}, {1800, 400, 1700}, {1800, 400, 1500}, 60, 60, 45, own_beam, -1, 1);

  return rm;
}

}  // namespace

int main() {
  // 1) Pure CPU scene analysis, window detection, fake-beam removal, fire barrels & occlusion.
  {
    const SyntheticRoom rm = make_synthetic_warehouse();
    const std::vector<ThpsVec3> rails = {{1000.0f, 50.0f, 3000.0f}, {2000.0f, 50.0f, 3000.0f}};
    const std::vector<ThpsPickup> pickups;
    const thps::WhpLightRig rig = thps::analyze_warehouse_geometry(
        rm.verts, rm.indices, rm.batches, rm.owners, rails, pickups, rm.tex_stats, true, {200.0f, 30.0f, 200.0f});

    check(rig.fake_beam_batches_removed == 1, "stripped fake PS1 additive light-cone batch");
    check(rig.skip_batch.size() == rm.batches.size() && rig.skip_batch.back() == 1,
          "fake beam batch marked skip_batch");

    int win_count = 0, spot_count = 0;
    for (const auto& sl : rig.shadow_lights) {
      if (sl.is_spot) ++spot_count;
      else ++win_count;
    }
    check(win_count == 2, "detected exactly 2 high exterior windows (excluded mid-height booth frame)");
    check(spot_count == 1, "detected 1 hanging pendant lamp spotlight");
    check(rig.fire_barrels.size() == 4, "placed 4 procedural fire barrels on walkable floor");
    check(rig.ceiling_lamps.size() == 2, "generated 2 overhead industrial lamps for dark far zones");
    check(rig.emissive_triangles >= 4, "tagged window & bulb triangles as emissive");

    // Verify all fire barrels sit on floor_y and respect spawn/rail clearance.
    for (const auto& fb : rig.fire_barrels) {
      check(std::fabs(fb.base_pos.y - rig.floor_y) < 5.0f, "fire barrel sits flush on main floor");
      const float dx = fb.base_pos.x - 200.0f, dz = fb.base_pos.z - 200.0f;
      check(dx * dx + dz * dz >= 370.0f * 370.0f, "fire barrel respects spawn clearance");
    }

    // Verify floor vertex normals point +Y and AO is within [0, 1].
    check(rig.vertex_aux.size() == rm.verts.size(), "vertex_aux matches vertex count");
    check(rig.vertex_aux[0].normal[1] > 0.99f, "floor vertex normal points +Y");
    for (const auto& aux : rig.vertex_aux) {
      check(aux.ao >= 0.0f && aux.ao <= 1.0f, "AO stays in [0, 1]");
    }
  }

  // 2) Strict GLES 3.0 token lint on all Warehouse + shaders.
  {
    const char* srcs[] = {
        thps::whp_shaders::kShadowVert, thps::whp_shaders::kShadowFrag,
        thps::whp_shaders::kLitVert,    thps::whp_shaders::kLitFrag,
        thps::whp_shaders::kBeamVert,   thps::whp_shaders::kBeamFrag,
        thps::whp_shaders::kFireVert,   thps::whp_shaders::kFireFrag,
    };
    for (const char* s : srcs) {
      const std::string code(s);
      check(code.find("#version 300 es") != std::string::npos, "shader uses #version 300 es");
      check(code.find("gl_ClipDistance") == std::string::npos, "shader has no gl_ClipDistance");
      check(code.find("#extension") == std::string::npos, "shader uses no GLSL extensions");
    }
  }

  // 3) Real GLES 3.0 compilation & WarehousePlusGl init (if offscreen GLES 3.0 context is available).
  {
    std::string err;
    thps::GlWindow win;
    if (win.create("warehouse_plus_headless", 64, 64, true, &err)) {
      thps::WarehousePlusGl gl;
      const bool ok = gl.init(&err);
      if (!ok) std::fprintf(stderr, "WarehousePlusGl init error: %s\n", err.c_str());
      check(ok, "WarehousePlusGl compiles all 4 ES 3.00 shader programs and creates shadow atlas FBO");
      check(glGetError() == GL_NO_ERROR, "zero GL errors after WarehousePlusGl::init");
      gl.release();
      win.destroy();
    } else {
      std::printf("note: skipped GL compilation check (%s)\n", err.c_str());
    }
  }

  if (fails > 0) {
    std::fprintf(stderr, "warehouse_plus_headless: %d failure(s)\n", fails);
    return 1;
  }
  std::puts("warehouse_plus_headless OK");
  return 0;
}
