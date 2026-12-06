// Headless deterministic tests for THPS-Powerwash (no GL, no SDL, no disc):
// - Verifies opaque mesh subdivision, hidden-part & translucent batch filtering, initial 100% dirty state.
// - Verifies riding over floors/ramps cleans ridden sections while untouched areas stay coated.
// - Verifies mid-air water spray hits CollisionWorld and washes ramps below.
// - Verifies combo-scaled PSI & landing powerwash blast, reset_dirt(), determinism, and controls.
#include <cmath>
#include <cstdio>
#include <unordered_set>
#include <vector>

#include "experiments/powerwash/powerwash_sim.h"
#include "physics/collision.h"

namespace pw = thps::experiments::powerwash;

namespace {

int failures = 0;

void check(bool cond, const char* msg) {
  if (!cond) {
    std::fprintf(stderr, "FAIL: %s\n", msg);
    ++failures;
  }
}

// Builds a CW (Y-up outward) quad divided into 2 triangles.
void append_cw_quad(std::vector<ThpsVertex>& verts, std::vector<uint32_t>& idx,
                    thps::Vec3 a, thps::Vec3 b, thps::Vec3 c, thps::Vec3 d, uint32_t part = 0) {
  const uint32_t base = static_cast<uint32_t>(verts.size());
  auto push = [&](thps::Vec3 p) {
    ThpsVertex v{};
    v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
    v.rgba[0] = v.rgba[1] = v.rgba[2] = v.rgba[3] = 255;
    v.part = part;
    verts.push_back(v);
  };
  push(a); push(b); push(c); push(d);
  idx.push_back(base + 0); idx.push_back(base + 1); idx.push_back(base + 2);
  idx.push_back(base + 0); idx.push_back(base + 2); idx.push_back(base + 3);
}

struct SyntheticLevel {
  std::vector<ThpsVertex> verts;
  std::vector<uint32_t> indices;
  std::vector<ThpsBatch> batches;
  std::unordered_set<uint32_t> hidden_parts;
  thps::phys::CollisionWorld world;
};

SyntheticLevel make_level() {
  SyntheticLevel lv;
  // Opaque floor: 400 x 400 at y = 0, CW from above in left-handed Y-up (+Y outward).
  append_cw_quad(lv.verts, lv.indices,
                 {-200.0f, 0.0f, -200.0f}, {-200.0f, 0.0f,  200.0f},
                 { 200.0f, 0.0f,  200.0f}, { 200.0f, 0.0f, -200.0f}, 0);
  // Hidden-part opaque quad (should be skipped).
  append_cw_quad(lv.verts, lv.indices,
                 {500.0f, 0.0f, 500.0f}, {500.0f, 0.0f, 600.0f},
                 {600.0f, 0.0f, 600.0f}, {600.0f, 0.0f, 500.0f}, 7);
  lv.hidden_parts.insert(7);

  ThpsBatch opaque{};
  opaque.first_index = 0;
  opaque.index_count = static_cast<uint32_t>(lv.indices.size());
  opaque.texture = -1;
  opaque.blend = THPS_BLEND_OPAQUE;
  lv.batches.push_back(opaque);

  // Translucent glass batch (should be skipped).
  const uint32_t glass_first = static_cast<uint32_t>(lv.indices.size());
  append_cw_quad(lv.verts, lv.indices,
                 {-100.0f, 50.0f, 0.0f}, {100.0f, 50.0f, 0.0f},
                 {100.0f, 150.0f, 0.0f}, {-100.0f, 150.0f, 0.0f}, 0);
  ThpsBatch glass{};
  glass.first_index = glass_first;
  glass.index_count = 6;
  glass.texture = -1;
  glass.blend = 0;  // semi-transparent
  lv.batches.push_back(glass);

  // Matching collision floor at y = 0 (PS1 +Y down, n = (0, -4096, 0)).
  thps::phys::Face floor{};
  floor.v[0][0] = -200; floor.v[0][1] = 0; floor.v[0][2] =  200;
  floor.v[1][0] =  200; floor.v[1][1] = 0; floor.v[1][2] =  200;
  floor.v[2][0] = -200; floor.v[2][1] = 0; floor.v[2][2] = -200;
  floor.v[3][0] =  200; floor.v[3][1] = 0; floor.v[3][2] = -200;
  floor.n[1] = -4096;
  lv.world.set_faces({floor});
  return lv;
}

float dirt_nearest(const pw::PowerwashSim& sim, thps::Vec3 target) {
  float best_d2 = 1e30f;
  float best_dirt = -1.0f;
  const auto& sv = sim.static_verts();
  const auto& d = sim.dirt();
  for (size_t i = 0; i < sv.size(); ++i) {
    const float dx = sv[i].pos[0] - target.x;
    const float dy = sv[i].pos[1] - target.y;
    const float dz = sv[i].pos[2] - target.z;
    const float d2 = dx * dx + dy * dy + dz * dz;
    if (d2 < best_d2) {
      best_d2 = d2;
      best_dirt = d[i];
    }
  }
  return best_dirt;
}

}  // namespace

int main() {
  const SyntheticLevel lv = make_level();

  // 1) Mesh subdivision, filtering, and initial 100% dirty state
  {
    pw::PowerwashSim sim;
    sim.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    check(sim.triangle_count() >= 32, "400x400 floor subdivided into fine washable triangles");
    check(sim.vertex_count() >= 25, "subdivided floor has many washable vertices");
    check(sim.clean_percent() == 0.0, "starts at 0.0% clean (100% dirty)");
    check(sim.any_dirt_dirty(), "initial chunks marked dirty for upload");

    // Verify outward normals point +Y and no vertex came from hidden part or translucent glass
    bool leak = false;
    bool bad_normal = false;
    for (const auto& v : sim.static_verts()) {
      if (v.pos[0] > 250.0f || v.pos[1] > 10.0f) leak = true;
      if (v.normal[1] < 0.99f) bad_normal = true;
    }
    check(!leak, "hidden parts and translucent batches excluded from grime mesh");
    check(!bad_normal, "CW floor vertices have +Y outward normals");

    // 2) Skate across x = 0 from z = -140 to z = +140: center strip becomes clean, far corner stays dirty.
    sim.clear_dirty_chunks();
    for (int t = 0; t < 20; ++t) {
      const float z = -140.0f + static_cast<float>(t) * 14.0f;
      sim.tick({0.0f, 30.0f, z}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 14 * 4096},
               thps::phys::kGround, &lv.world, true, 1.0f);
    }
    check(sim.any_dirt_dirty(), "washing marks dirty chunks for incremental GPU upload");
    check(sim.clean_percent() > 15.0 && sim.clean_percent() < 90.0, "riding clears a strip without clearing whole floor");
    check(dirt_nearest(sim, {0.0f, 0.0f, 0.0f}) < 0.05f, "ridden center strip washed completely clean");
    check(dirt_nearest(sim, {195.0f, 0.0f, 195.0f}) > 0.99f, "untouched far corner remains 100% dirty");

    // 3) Reset dirt restores 100% dirty state
    sim.reset_dirt();
    check(sim.clean_percent() == 0.0, "reset_dirt restores 0.0% clean");
    check(dirt_nearest(sim, {0.0f, 0.0f, 0.0f}) == 1.0f, "reset_dirt restores center vertex to 1.0");
  }

  // 4) Mid-air pressurized water jet washes floor below via CollisionWorld
  {
    pw::PowerwashSim sim;
    sim.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    for (int t = 0; t < 25; ++t) {
      sim.tick({0.0f, 110.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 4 * 4096},
               thps::phys::kInAir, &lv.world, true, 1.0f);
    }
    check(sim.clean_percent() > 1.0, "mid-air water jet droplets hit CollisionWorld and wash floor below");
    check(sim.drop_count() > 0, "active water spray droplets emitted while airborne");
  }

  // 5) Combo-scaled PSI and landing powerwash blast wash more area than cruising
  {
    pw::PowerwashSim sim_cruise;
    pw::PowerwashSim sim_combo;
    sim_cruise.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    sim_combo.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);

    pw::WashScoreInput big;
    big.combo_base = 3500;
    big.combo_tricks = 6;
    big.combo_spins = 2;
    big.special_active = true;

    sim_cruise.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 10 * 4096},
                    thps::phys::kGround, &lv.world, true, 1.0f, {});
    sim_combo.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 10 * 4096},
                   thps::phys::kGround, &lv.world, true, 1.0f, big);
    // Stomp combo landing blast
    pw::WashScoreInput landed;
    landed.landed_bank = 12000;
    sim_cruise.tick({0.0f, 30.0f, 10.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 10 * 4096},
                    thps::phys::kGround, &lv.world, true, 1.0f, {});
    sim_combo.tick({0.0f, 30.0f, 10.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 10 * 4096},
                   thps::phys::kGround, &lv.world, true, 1.0f, landed);

    check(sim_combo.clean_percent() > sim_cruise.clean_percent(), "combo + landing blast cleans more area than cruising");
  }

  // 6) Determinism across two identical runs
  {
    pw::PowerwashSim a, b;
    a.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    b.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    for (int t = 0; t < 15; ++t) {
      const thps::Vec3 pos{-80.0f + static_cast<float>(t) * 10.0f, 30.0f, -40.0f + static_cast<float>(t) * 5.0f};
      a.tick(pos, {0, -4096, 0}, {0, 0, -4096}, {10 * 4096, 0, 5 * 4096}, thps::phys::kGround, &lv.world, true, 1.0f);
      b.tick(pos, {0, -4096, 0}, {0, 0, -4096}, {10 * 4096, 0, 5 * 4096}, thps::phys::kGround, &lv.world, true, 1.0f);
    }
    check(a.dirt() == b.dirt(), "dirt state is bit-identical across deterministic runs");
    check(a.clean_percent() == b.clean_percent(), "clean_percent is identical across runs");
  }

  // 7) Controls edge detection
  {
    pw::PowerwashControls ctl;
    check(ctl.washing(), "washing starts ON");
    check(ctl.nozzle_preset() == 1, "starts on STANDARD nozzle");
    auto a1 = ctl.update(true, false, false, false);
    check(a1.toggled && !ctl.washing(), "P rising edge toggles washing OFF");
    auto a2 = ctl.update(true, false, false, false);
    check(!a2.toggled && !ctl.washing(), "held P does not re-trigger");
    auto a3 = ctl.update(false, true, false, true);
    check(a3.reset_dirt && a3.nozzle_changed && ctl.nozzle_preset() == 2, "O resets dirt and ] steps nozzle to WIDE");
    auto a4 = ctl.update(false, false, true, false);
    check(a4.nozzle_changed && ctl.nozzle_preset() == 1, "[ steps nozzle back to STANDARD");
  }

  if (failures > 0) {
    std::fprintf(stderr, "powerwash_sim_headless: %d failure(s)\n", failures);
    return 1;
  }
  std::puts("powerwash_sim_headless OK");
  return 0;
}
