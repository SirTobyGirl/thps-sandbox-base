// THPS-Paint headless tests (no disc, no GL): trail logic, controls edge-detection, colour picker, ribbon helpers,
// deterministic falling fluid simulation (including mid-air pouring and CollisionWorld splatter), and hook wiring.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "experiments/experiment_hook.h"
#include "experiments/paint/paint_cans.h"
#include "experiments/paint/paint_fluid.h"
#include "experiments/paint/paint_ribbon.h"
#include "experiments/paint/paint_trail.h"

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { ++g_fail; std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static bool nearf(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

// Builds a simple synthetic CollisionWorld with a flat floor at Y=0 (PS1 +Y down) and an invisible air face at Y=100.
static thps::phys::CollisionWorld make_test_floor(bool with_air_face) {
  thps::phys::CollisionWorld w;
  std::vector<thps::phys::Face> faces;
  // Flat floor quad at Y = 0 spanning [-2000, 2000] in X and Z, normal pointing up (-Y in PS1 space = -4096).
  // Winding (v0, v1, v3, v2) has front side facing -Y (up) so downward (+Y) segments hit it.
  thps::phys::Face floor{};
  floor.v[0][0] = -2000; floor.v[0][1] = 0; floor.v[0][2] =  2000;
  floor.v[1][0] =  2000; floor.v[1][1] = 0; floor.v[1][2] =  2000;
  floor.v[2][0] = -2000; floor.v[2][1] = 0; floor.v[2][2] = -2000;
  floor.v[3][0] =  2000; floor.v[3][1] = 0; floor.v[3][2] = -2000;
  floor.triangle = false;
  floor.n[0] = 0; floor.n[1] = -4096; floor.n[2] = 0;
  faces.push_back(floor);

  if (with_air_face) {
    // Invisible air-extension face hovering at Y_up = 100 (PS1 Y = -100): Bullet queries must pass right through it.
    thps::phys::Face air = floor;
    for (int k = 0; k < 4; ++k) air.v[k][1] = -100;
    air.flags2 = 0x0040;  // air face
    faces.push_back(air);
  }
  w.set_faces(std::move(faces));
  return w;
}

int main() {
  using namespace thps::experiments;
  using paint::FluidSim;
  using paint::PaintControls;
  using paint::PaintTrail;
  using paint::RibbonScratch;

  {  // spacing: a dab only when the skater moved far enough
    PaintTrail t(100, 10.0f);
    CHECK(t.add(0, 0, 0, 0));
    CHECK(!t.add(5, 0, 0, 1));
    CHECK(t.add(10, 0, 0, 2));
    CHECK(!t.add(10, 9.9f, 0, 3));
    CHECK(t.add(10, 0, 10, 4));
    CHECK(t.size() == 3);
  }
  {  // lifting the brush starts a new stroke at once; clear empties the trail and bumps revision
    PaintTrail t(100, 10.0f);
    const uint64_t r0 = t.revision();
    t.add(0, 0, 0, 0);
    const uint64_t r1 = t.revision();
    CHECK(r1 > r0);
    CHECK(!t.add(1, 0, 0, 1, false));
    CHECK(t.is_lifted());
    CHECK(t.add(1, 0, 0, 2));
    CHECK(!t.is_lifted());
    const uint64_t r2 = t.revision();
    t.clear();
    CHECK(t.size() == 0 && t.revision() > r2 && t.add(0, 0, 0, 3));
  }
  {  // strokes: dabs joined while the brush stays down, a new stroke id after it was lifted
    PaintTrail t(100, 1.0f);
    t.add(0, 0, 0, 0); t.add(5, 0, 0, 1);
    t.add(9, 0, 0, 2, false);
    t.add(20, 0, 0, 3); t.add(25, 0, 0, 4);
    CHECK(t.dabs()[0].stroke == t.dabs()[1].stroke && t.dabs()[1].stroke != t.dabs()[2].stroke && t.dabs()[2].stroke == t.dabs()[3].stroke);
  }
  {  // capacity: the oldest dabs fall off
    PaintTrail t(5, 1.0f);
    for (int i = 0; i < 12; ++i) t.add(static_cast<float>(i) * 2, 0, 0, static_cast<uint32_t>(i));
    CHECK(t.size() == 5 && t.total_laid() == 12);
    CHECK(t.dabs().front().tick == 7 && t.dabs().back().tick == 11);
  }
  {  // colours cycle through the palette every kDabsPerColor dabs, and the trail is deterministic
    PaintTrail a(1000, 1.0f), b(1000, 1.0f);
    for (int i = 0; i < paint::kDabsPerColor * 9; ++i) {
      a.add(static_cast<float>(i) * 2, 0, 0, static_cast<uint32_t>(i));
      b.add(static_cast<float>(i) * 2, 0, 0, static_cast<uint32_t>(i));
    }
    CHECK(a.dabs()[0].color == 0 && a.dabs()[paint::kDabsPerColor].color == 1);
    CHECK(a.dabs()[paint::kDabsPerColor * 8].color == 0);
    bool same = a.size() == b.size();
    for (size_t i = 0; same && i < a.size(); ++i) same = a.dabs()[i].color == b.dabs()[i].color && a.dabs()[i].x == b.dabs()[i].x;
    CHECK(same);
  }
  {  // controls: edge-detected toggle (P), clear (O), and palette stepping ([ / ])
    PaintControls c;
    CHECK(c.painting() && c.color_index() == -1 && std::string(c.color_label()) == "AUTO");
    auto a1 = c.update(true, false, false, false);
    CHECK(a1.toggled && !c.painting());
    auto a2 = c.update(true, false, false, false);
    CHECK(!a2.toggled && !c.painting());
    c.update(false, false, false, false);
    auto a3 = c.update(true, false, false, false);
    CHECK(a3.toggled && c.painting());
    c.update(false, false, false, false);
    auto cl1 = c.update(false, true, false, false);
    auto cl2 = c.update(false, true, false, false);
    CHECK(cl1.cleared && !cl2.cleared);
    c.update(false, false, false, false);
    for (int expected = 0; expected < static_cast<int>(paint::kPaletteCount); ++expected) {
      auto step = c.update(false, false, false, true);
      CHECK(step.color_changed && c.color_index() == expected);
      c.update(false, false, false, false);
    }
    auto wrap_fwd = c.update(false, false, false, true);
    CHECK(wrap_fwd.color_changed && c.color_index() == -1 && std::string(c.color_label()) == "AUTO");
    c.update(false, false, false, false);
    auto wrap_back = c.update(false, false, true, false);
    CHECK(wrap_back.color_changed && c.color_index() == 7 && std::string(c.color_label()) == "PINK");
  }
  {  // fluid sim: board tail nozzle sits behind the skater at deck tail
    const auto noz = paint::board_tail_nozzle({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096});
    CHECK(nearf(noz.pos.x, 0.0f) && nearf(noz.pos.y, 9.0f) && nearf(noz.pos.z, -13.0f));
    CHECK(nearf(noz.up.y, 1.0f) && nearf(noz.tail_dir.z, -1.0f));
  }
  {  // fluid sim: pours even in mid-air, falls through invisible air face, and splatters onto floor below
    const thps::phys::CollisionWorld world = make_test_floor(true);
    FluidSim sim(512);
    // Skater flies 220 units above the floor (above the invisible air face at Y=100), moving +Z at 40 u/t.
    for (int t = 0; t < 15; ++t) {
      const thps::Vec3 pos{0.0f, 220.0f, static_cast<float>(t) * 40.0f};
      sim.tick(pos, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 40 * 4096}, thps::phys::kInAir, &world, true, 4);
    }
    // Drops must be actively falling in mid-air AND early drops should already have fallen past the air face and splattered on Y=0.
    CHECK(sim.drop_count() > 0);
    // Stop pouring and let all remaining airborne drops finish falling to the floor.
    for (int t = 0; t < 40; ++t) {
      sim.tick({0.0f, 220.0f, 600.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kInAir, &world, false, 4);
    }
    CHECK(sim.drop_count() == 0);
    CHECK(sim.splat_count() > 5);
    bool saw_satellite = false;
    for (const auto& s : sim.splats()) {
      CHECK(nearf(s.pos.y, paint::kSplatLift, 0.25f));  // landed on real floor Y=0 (+lift), NOT the air face at Y=100
      CHECK(nearf(s.normal.y, 1.0f, 0.05f));
      CHECK(s.color == 4);                              // locked palette colour respected mid-air
      if (s.kind == 1) saw_satellite = true;
    }
    CHECK(saw_satellite);  // mid-air impact generated satellite splatter droplets
  }
  {  // fluid sim: determinism, capacity bounds, and clear
    const thps::phys::CollisionWorld world = make_test_floor(false);
    FluidSim a(32), b(32);
    for (int t = 0; t < 120; ++t) {
      const thps::Vec3 pos{static_cast<float>(t) * 18.0f, 30.0f, 0.0f};
      a.tick(pos, {0, -4096, 0}, {-4096, 0, 0}, {18 * 4096, 0, 0}, thps::phys::kGround, &world, true, -1);
      b.tick(pos, {0, -4096, 0}, {-4096, 0, 0}, {18 * 4096, 0, 0}, thps::phys::kGround, &world, true, -1);
    }
    CHECK(a.splat_count() <= 32 && a.splat_count() > 0);
    CHECK(a.drop_count() <= paint::kMaxFluidDrops);
    CHECK(a.splat_count() == b.splat_count() && a.drop_count() == b.drop_count());
    bool same = true;
    for (size_t i = 0; same && i < a.splat_count(); ++i) {
      same = a.splats()[i].color == b.splats()[i].color && nearf(a.splats()[i].pos.x, b.splats()[i].pos.x) &&
             nearf(a.splats()[i].radius_u, b.splats()[i].radius_u);
    }
    CHECK(same);
    const uint64_t rev_before = a.revision();
    a.clear();
    CHECK(a.splat_count() == 0 && a.drop_count() == 0 && a.revision() > rev_before);
  }
  {  // fluid sim: spatial-grid persistence (re-painting replaces in-place without evicting distant paint)
    CHECK(paint::kDefaultMaxSplats == 65536);
    CHECK(paint::splat_cell_key({10.0f, 1.0f, 10.0f}, {0.0f, 1.0f, 0.0f}) !=
          paint::splat_cell_key({10.0f, 1.0f, 10.0f}, {1.0f, 0.0f, 0.0f}));

    const thps::phys::CollisionWorld world = make_test_floor(false);
    FluidSim sim;
    // Paint a distant spot around X = -1000 in colour 0 (RED).
    for (int t = 0; t < 10; ++t) {
      sim.tick({-1000.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kGround, &world, true, 0);
    }
    const size_t distant_count = sim.splat_count();
    CHECK(distant_count > 0);
    const thps::Vec3 saved_pos = sim.splats()[0].pos;
    // Now paint repeatedly over a single spot at X = +500 in colour 3 (GREEN), then repaint it in colour 5 (BLUE).
    for (int t = 0; t < 30; ++t) {
      sim.tick({500.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kGround, &world, true, 3);
    }
    const size_t after_green = sim.splat_count();
    for (int t = 0; t < 30; ++t) {
      sim.tick({500.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kGround, &world, true, 5);
    }
    // Distant RED splat is still untouched at slot 0, and repainting the same cell replaced in-place (minimal slot growth).
    CHECK(nearf(sim.splats()[0].pos.x, saved_pos.x) && sim.splats()[0].color == 0);
    CHECK(sim.splat_count() <= after_green + 6);
    bool found_blue = false;
    for (const auto& s : sim.splats()) {
      if (s.pos.x > 400.0f && s.color == 5) found_blue = true;
    }
    CHECK(found_blue);
  }
  {  // fluid sim: combo multiplier & score scale paint volume, puddle size, spread, and landing splash burst
    paint::PourScoreInput idle{};
    paint::PourScoreInput small_combo{500, 1, 0, 0, 0, false};
    paint::PourScoreInput mid_combo{1200, 3, 1, 2000, 0, false};
    paint::PourScoreInput big_combo{5000, 6, 3, 15000, 0, true};

    const auto p_idle = paint::compute_pour_profile(idle);
    const auto p_small = paint::compute_pour_profile(small_combo);
    const auto p_mid = paint::compute_pour_profile(mid_combo);
    const auto p_big = paint::compute_pour_profile(big_combo);

    CHECK(nearf(p_idle.flow_scale, 1.0f));
    CHECK(p_small.intensity > p_idle.intensity);
    CHECK(p_mid.intensity > p_small.intensity && p_mid.combo_mult > p_small.combo_mult);
    CHECK(p_big.intensity > p_mid.intensity && p_big.extra_drops > p_idle.extra_drops);
    CHECK(p_big.splat_scale > p_mid.splat_scale && p_mid.splat_scale > p_idle.splat_scale);
    CHECK(p_big.flow_scale <= 6.0f + 1e-4f);

    // Compare actual FluidSim output: big combo produces more drops and larger splats than cruising.
    const thps::phys::CollisionWorld world = make_test_floor(false);
    FluidSim sim_idle, sim_big;
    for (int t = 0; t < 10; ++t) {
      const thps::Vec3 pos{0.0f, 180.0f, static_cast<float>(t) * 30.0f};
      sim_idle.tick(pos, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 30 * 4096}, thps::phys::kInAir, &world, true, 1, idle);
      sim_big.tick(pos, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 30 * 4096}, thps::phys::kInAir, &world, true, 1, big_combo);
    }
    CHECK(sim_big.drop_count() > sim_idle.drop_count() * 2);
    CHECK(sim_big.flow_scale() > sim_idle.flow_scale() + 2.0f);

    // Let both finish landing and verify big combo covers more splat cells with larger max puddle radius.
    for (int t = 0; t < 40; ++t) {
      sim_idle.tick({0.0f, 180.0f, 300.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kInAir, &world, false, 1, idle);
      sim_big.tick({0.0f, 180.0f, 300.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kInAir, &world, false, 1, big_combo);
    }
    float max_r_idle = 0.0f, max_r_big = 0.0f;
    for (const auto& s : sim_idle.splats()) max_r_idle = std::max(max_r_idle, s.radius_u);
    for (const auto& s : sim_big.splats()) max_r_big = std::max(max_r_big, s.radius_u);
    CHECK(sim_big.splat_count() > sim_idle.splat_count());
    CHECK(max_r_big > max_r_idle * 1.4f);

    // Landing a combo (landed_bank jump) emits a radial splash burst of drops on the landing tick.
    FluidSim sim_land;
    sim_land.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 20 * 4096}, thps::phys::kGround, &world, true, 2, idle);
    const size_t before_burst = sim_land.drop_count();
    paint::PourScoreInput landed{0, 0, 0, 0, 4500, false};
    sim_land.tick({0.0f, 30.0f, 20.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 20 * 4096}, thps::phys::kGround, &world, true, 2, landed);
    CHECK(sim_land.drop_count() >= before_burst + 10);
  }
  {  // legacy ribbon helper checks remain intact
    RibbonScratch scratch;
    std::vector<thps::FxLine> fx;
    PaintTrail straight(64, 20.0f);
    for (uint32_t i = 0; i < 20; ++i) straight.add(static_cast<float>(i) * 24.0f, 2.0f, 0.0f, i, true, 40.0f, 0, 1, 0, 2);
    auto st_straight = paint::build_ribbon_fx(straight.dabs(), fx, scratch);
    CHECK(st_straight.simplified_segments == 1 && st_straight.fx_lines == 3);
  }
  {  // the hook is registered, survives a run without a skater, and reports PAINT ON + splat count + colour mode
    CHECK(Host::registered_names() == std::vector<std::string>{"paint"});
    Host h;
    h.create({"paint"});
    CHECK(h.size() == 1);
    Context ctx;  // no session, no renderer: free-fly / headless logic check
    std::string err;
    CHECK(h.init(ctx, &err));
    thps::phys::Input in;
    h.fixed_tick(ctx, in);
    const auto lines = h.render_overlay(ctx);
    CHECK(lines.size() == 2);
    CHECK(lines[0] == "PAINT ON: 0 splats | AUTO | FLOW 1.0x");
    CHECK(lines[1] == "P PAINT  O CLEAR  [ ] COLOR");
    h.shutdown();
  }
  {  // PaintCanManager: spawns 10 cans, explodes paint in every direction on hit + respawns, and relocates 1 can every 30s (900 ticks)
    const thps::phys::CollisionWorld world = make_test_floor(true);
    paint::PaintCanManager cans;
    paint::FluidSim fluid;
    cans.init(world, {0.0f, 30.0f, 0.0f}, true);
    CHECK(cans.active_count() == paint::kPaintCanCount);
    CHECK(cans.collected_count() == 0);
    CHECK(cans.relocated_count() == 0);

    // Every initial can sits above the floor (y == kCanHoverHeight) and has a valid palette colour.
    for (const auto& c : cans.cans()) {
      CHECK(nearf(c.pos.y, paint::kCanHoverHeight, 0.5f));
      CHECK(c.color < paint::kPaletteCount);
    }

    // Hit can #0 directly: triggers omni-directional paint explosion + immediate respawn of replacement can.
    const thps::Vec3 target_pos = cans.cans()[0].pos;
    const uint8_t target_col = cans.cans()[0].color;
    const auto hits = cans.tick(target_pos, &world, &fluid);
    CHECK(hits.size() == 1);
    CHECK(hits[0].color == target_col);
    CHECK(cans.active_count() == paint::kPaintCanCount);
    CHECK(cans.collected_count() == 1);
    CHECK(fluid.drop_count() >= 200);  // 3x omni-directional burst of 216 globs
    CHECK(fluid.splat_count() >= 4);   // immediate mega impact splash ring beneath the popped can

    // Confirm explosion globs fly in every horizontal quadrant (+X, -X, +Z, -Z) and upward!
    bool pos_x = false, neg_x = false, pos_z = false, neg_z = false, up_y = false;
    for (const auto& d : fluid.drops()) {
      if (d.vel.x > 8.0f) pos_x = true;
      if (d.vel.x < -8.0f) neg_x = true;
      if (d.vel.z > 8.0f) pos_z = true;
      if (d.vel.z < -8.0f) neg_z = true;
      if (d.vel.y > 12.0f) up_y = true;
    }
    CHECK(pos_x && neg_x && pos_z && neg_z && up_y);

    // Replacement can #0 moved to a new location away from the hit spot.
    const thps::Vec3 moved = cans.cans()[0].pos - target_pos;
    CHECK(thps::dot(moved, moved) > 100.0f);

    // Let explosion globs fall and coat the floor around the blast.
    for (int t = 0; t < 40; ++t) {
      fluid.tick({5000.0f, 30.0f, 5000.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kGround, &world, false);
    }
    CHECK(fluid.splat_count() >= 25);

    // 30-second relocation check: 1 tick already elapsed; 898 more ticks = 899 total -> still 0 relocations.
    const thps::Vec3 far_away{9000.0f, 30.0f, 9000.0f};
    const thps::Vec3 oldest_before = cans.cans()[1].pos;  // can #1 is now the oldest uncollected (spawn_tick == 0)
    for (uint32_t t = 0; t < paint::kRelocateIntervalTicks - 2; ++t) {
      cans.tick(far_away, &world, nullptr);
    }
    CHECK(cans.relocated_count() == 0);
    // Tick 900 triggers relocation of the oldest uncollected paint can!
    cans.tick(far_away, &world, nullptr);
    CHECK(cans.relocated_count() == 1);
    CHECK(cans.active_count() == paint::kPaintCanCount);
    CHECK(cans.ticks_until_relocate() == paint::kRelocateIntervalTicks);
    const thps::Vec3 reloc_delta = cans.cans()[1].pos - oldest_before;
    CHECK(thps::dot(reloc_delta, reloc_delta) > 100.0f);

    // Determinism: two fresh managers produce identical initial placements.
    paint::PaintCanManager d1, d2;
    d1.init(world, {0.0f, 30.0f, 0.0f}, true);
    d2.init(world, {0.0f, 30.0f, 0.0f}, true);
    CHECK(d1.active_count() == d2.active_count());
    for (size_t i = 0; i < d1.active_count(); ++i) {
      CHECK(nearf(d1.cans()[i].pos.x, d2.cans()[i].pos.x) &&
            nearf(d1.cans()[i].pos.y, d2.cans()[i].pos.y) &&
            nearf(d1.cans()[i].pos.z, d2.cans()[i].pos.z) &&
            d1.cans()[i].color == d2.cans()[i].color);
    }
  }
  std::printf(g_fail ? "FAILED %d\n" : "paint checks passed\n", g_fail);
  return g_fail ? 1 : 0;
}
