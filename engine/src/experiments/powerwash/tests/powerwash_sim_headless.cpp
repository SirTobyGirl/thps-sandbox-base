// Headless deterministic tests for THPS-Powerwash (no GL, no SDL, no disc):
// - Verifies wall exclusion (vertical walls skipped; floors & ramps kept), ~70% multi-stain splot coverage
//   across Radioactive / Mud / Grime / Graffiti, and named spills.
// - Verifies score/combo-gated powerwash water (OFF with no score, ON with score, higher combo -> more water).
// - Verifies 90% per-spill automatic completion (no speck hunting!).
// - Verifies realistic water runoff physics running downhill down a sloped ramp before draining away.
// - Verifies 5% helicopter snapshot milestones & automatic 100% timelapse trigger, determinism, and controls.
#include <cmath>
#include <cstdio>
#include <set>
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
  // Sloped ramp rising along +Z (z = 200..320, y = 0..80, n.y ≈ 0.83 -> skateable, MUST be included!).
  append_cw_quad(lv.verts, lv.indices,
                 {-120.0f,  0.0f, 200.0f}, {-120.0f, 80.0f, 320.0f},
                 { 120.0f, 80.0f, 320.0f}, { 120.0f,  0.0f, 200.0f}, 0);
  // Vertical wall at z = -200 (n = (0, 0, +1), n.y = 0 -> MUST be skipped!).
  append_cw_quad(lv.verts, lv.indices,
                 {-200.0f, 160.0f, -200.0f}, { 200.0f, 160.0f, -200.0f},
                 { 200.0f,   0.0f, -200.0f}, {-200.0f,   0.0f, -200.0f}, 0);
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
  glass.blend = 0;
  lv.batches.push_back(glass);

  // Matching collision floor at y = 0 + sloped ramp (PS1 +Y down).
  thps::phys::Face floor{};
  floor.v[0][0] = -200; floor.v[0][1] = 0; floor.v[0][2] =  200;
  floor.v[1][0] =  200; floor.v[1][1] = 0; floor.v[1][2] =  200;
  floor.v[2][0] = -200; floor.v[2][1] = 0; floor.v[2][2] = -200;
  floor.v[3][0] =  200; floor.v[3][1] = 0; floor.v[3][2] = -200;
  floor.n[1] = -4096;

  thps::phys::Face ramp{};
  ramp.v[0][0] = -120; ramp.v[0][1] = -80; ramp.v[0][2] = 320;
  ramp.v[1][0] =  120; ramp.v[1][1] = -80; ramp.v[1][2] = 320;
  ramp.v[2][0] = -120; ramp.v[2][1] =   0; ramp.v[2][2] = 200;
  ramp.v[3][0] =  120; ramp.v[3][1] =   0; ramp.v[3][2] = 200;
  // Normal in PS1 (+Y down): pointing up (-Y) and toward -Z -> (0, -3408, -2272)
  ramp.n[0] = 0;
  ramp.n[1] = -3408;
  ramp.n[2] = -2272;

  lv.world.set_faces({floor, ramp});
  return lv;
}

pw::WashScoreInput make_small_combo() {
  pw::WashScoreInput sc;
  sc.combo_base = 250;
  sc.combo_tricks = 1;
  return sc;
}

pw::WashScoreInput make_huge_combo() {
  pw::WashScoreInput sc;
  sc.combo_base = 5500;
  sc.combo_tricks = 7;
  sc.combo_spins = 3;
  sc.special_active = true;
  return sc;
}

}  // namespace

int main() {
  const SyntheticLevel lv = make_level();

  // 1) Wall exclusion, ~70% multi-stain splot coverage, and named spills
  {
    pw::PowerwashSim sim;
    sim.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    check(sim.triangle_count() >= 40, "floor + ramp subdivided into fine washable triangles");
    check(sim.clean_percent() == 0.0, "starts at 0.0% clean");
    check(sim.initial_coverage_ratio() >= 0.62 && sim.initial_coverage_ratio() <= 0.78,
          "around 70% of skateable ground & ramps coated in multi-stain splots");
    check(sim.spill_count() >= 4, "at least 4 named splots generated");

    std::set<int> stain_kinds;
    bool names_ok = true;
    for (const auto& sp : sim.spills()) {
      stain_kinds.insert(static_cast<int>(sp.stain));
      if (sp.name.empty() || sp.total_area <= 0.0) names_ok = false;
    }
    check(names_ok, "every spill has a non-empty name and positive area");
    check(stain_kinds.size() == 4, "all 4 stain types (Radioactive, Mud, Grime, Graffiti) are present");

    // Verify vertical wall & hidden part excluded and all kept vertices have n.y >= kWallNormalMinY.
    bool leak = false;
    bool wall_found = false;
    for (const auto& v : sim.static_verts()) {
      if (v.pos[0] > 250.0f || v.pos[1] > 100.0f) leak = true;
      if (v.normal[1] < pw::kWallNormalMinY - 0.02f) wall_found = true;
    }
    check(!leak, "hidden parts and translucent batches excluded");
    check(!wall_found, "vertical walls are not covered in grime/stains");
  }

  // 2) Score/combo-gated water: OFF when no score, ON with score, higher combo -> more water!
  {
    pw::PowerwashSim sim_idle, sim_small, sim_big;
    sim_idle.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    sim_small.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    sim_big.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);

    const pw::WashScoreInput none{};
    const pw::WashScoreInput small = make_small_combo();
    const pw::WashScoreInput big = make_huge_combo();

    pw::NozzleEmitter em;
    em.valid = true;
    em.tip_pos = {0.0f, 45.0f, 0.0f};
    em.aim_dir = pw::pw_safe_norm({0.0f, -0.55f, 0.83f}, {0.0f, -1.0f, 0.0f});
    em.fan_right = {1.0f, 0.0f, 0.0f};
    em.tip_width = 4.0f;
    em.nozzle_preset = 1;

    sim_idle.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 10 * 4096},
                  thps::phys::kGround, &lv.world, true, 1.0f, none, false, 0, em);
    sim_small.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 10 * 4096},
                   thps::phys::kGround, &lv.world, true, 1.0f, small, false, 0, em);
    sim_big.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 10 * 4096},
                 thps::phys::kGround, &lv.world, true, 1.0f, big, false, 0, em);

    check(!sim_idle.is_spraying() && !sim_idle.streams()[0].active && sim_idle.drop_count() == 0,
          "water is OFF when no combo/trick score is present");
    check(sim_idle.clean_percent() == 0.0, "no cleaning occurs when no score is present");
    check(sim_small.is_spraying() && sim_small.streams()[0].active && sim_small.drop_count() > 0,
          "water turns ON when a trick/combo score is present");
    check(sim_big.drop_count() > sim_small.drop_count(), "higher combo emits strictly more water droplets");
    check(sim_big.flow_scale() > sim_small.flow_scale() * 1.5f, "higher combo scales water flow significantly");
    check(sim_big.streams()[0].end_half_w > sim_small.streams()[0].end_half_w,
          "higher combo produces a fuller water jet stream");
  }

  // 3) 90% per-spill automatic clear!
  {
    pw::PowerwashSim sim;
    sim.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    check(sim.spill_count() >= 1, "at least one spill exists for auto-clear test");
    const pw::SpillInfo& target = sim.spills()[0];
    check(!target.completed && target.vertices.size() >= 4, "target spill starts dirty with multiple vertices");

    // Clean vertices of spill 0 one by one until just past 90%, verifying auto-clear snaps remaining vertices to 0!
    size_t cleaned_verts = 0;
    const size_t n_v = target.vertices.size();
    for (size_t i = 0; i < n_v && !sim.spills()[0].completed; ++i) {
      const uint32_t vi = target.vertices[i];
      const auto& sv = sim.static_verts()[vi];
      sim.wash_sphere({sv.pos[0], sv.pos[1], sv.pos[2]}, {0, 1, 0}, false, 18.0f, 1.0f);
      ++cleaned_verts;
    }
    check(sim.spills()[0].completed, "reaching 90% auto-completes the spill to 100%");
    check(cleaned_verts < n_v, "90% auto-clear finished before scrubbing every single vertex");
    check(sim.spills()[0].clean_percent() == 100.0, "auto-cleared spill reports 100% clean");
    check(sim.completed_spill_count() >= 1, "completed_spill_count incremented");
    check(!sim.last_completed_spill().empty() && sim.completed_banner_ticks() > 0,
          "completion banner populated on 90% auto-clear");

    bool any_dirty_left = false;
    for (uint32_t vi : sim.spills()[0].vertices) {
      if (sim.dirt()[vi] > 0.0f) any_dirty_left = true;
    }
    check(!any_dirty_left, "every speck of dirt in auto-cleared spill was set to 0.0");
  }

  // 4) Realistic ramp water runoff physics: hits sloped ramp -> runs downhill -> drains away!
  {
    pw::PowerwashSim sim;
    sim.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    const pw::WashScoreInput sc = make_small_combo();

    // Spray directly onto the upper sloped ramp (z ≈ 290, y ≈ 60).
    pw::NozzleEmitter ramp_em;
    ramp_em.valid = true;
    ramp_em.tip_pos = {0.0f, 88.0f, 290.0f};
    ramp_em.aim_dir = pw::pw_safe_norm({0.0f, -0.85f, 0.52f}, {0.0f, -1.0f, 0.0f});
    ramp_em.fan_right = {1.0f, 0.0f, 0.0f};
    ramp_em.tip_width = 3.5f;
    ramp_em.nozzle_preset = 1;

    for (int t = 0; t < 4; ++t) {
      sim.tick({0.0f, 95.0f, 270.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0},
               thps::phys::kInAir, &lv.world, true, 1.0f, sc, true, 0, ramp_em);
    }

    // Stop spraying (no score) and watch the water hit the ramp, flow downhill (-Z, -Y), and eventually drain away!
    float initial_runoff_y = -1.0f;
    float min_runoff_y = 1e9f;
    size_t peak_runoff = 0;
    for (int t = 0; t < 160; ++t) {
      sim.tick({0.0f, 95.0f, 270.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0},
               thps::phys::kInAir, &lv.world, true, 1.0f, {}, true, 0, ramp_em);
      const size_t rc = sim.runoff_drop_count();
      peak_runoff = std::max(peak_runoff, rc);
      for (const auto& d : sim.drops()) {
        if (d.phase == pw::WaterPhase::SurfaceFlow) {
          if (initial_runoff_y < 0.0f) initial_runoff_y = d.pos.y;
          min_runoff_y = std::min(min_runoff_y, d.pos.y);
        }
      }
    }
    check(peak_runoff > 0, "water droplets transition into SurfaceFlow runoff upon hitting ramp");
    check(initial_runoff_y > 20.0f && min_runoff_y < initial_runoff_y - 12.0f,
          "surface runoff physically runs downhill down the sloped ramp");
    check(sim.drop_count() == 0, "surface runoff water eventually drains away cleanly");
  }

  // 5) 5% Helicopter snapshot milestones & 100% timelapse auto-trigger + reset
  {
    pw::PowerwashSim sim;
    sim.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    thps::CamView hcam;
    thps::Mat4 hvp;
    sim.compute_helicopter_camera(&hcam, &hvp);
    check(hcam.pos.y > 200.0f && hcam.fwd.y < -0.3f, "helicopter camera sits far above looking down at level");

    int pct = -1;
    check(sim.poll_photo_milestone(&pct) && pct == 0, "initial 0% helicopter photo milestone fires");
    check(!sim.poll_photo_milestone(&pct), "no duplicate 0% photo before cleaning");

    // Clean ~12% -> should fire milestone (>= 5%)
    for (const auto& sp : sim.spills()) {
      sim.wash_sphere(sp.center, {0, 1, 0}, false, 70.0f, 1.0f);
      if (sim.clean_percent() >= 12.0) break;
    }
    check(sim.poll_photo_milestone(&pct) && pct >= 5 && pct % 5 == 0, "5% milestone photo fires as level cleans");
    check(!sim.consume_timelapse_trigger(), "timelapse does not trigger before 100%");

    // Clean the entire level -> 100% photo milestone & timelapse trigger!
    for (const auto& sp : sim.spills()) {
      for (uint32_t vi : sp.vertices) {
        const auto& v = sim.static_verts()[vi];
        sim.wash_sphere({v.pos[0], v.pos[1], v.pos[2]}, {0, 1, 0}, false, 45.0f, 1.0f);
      }
    }
    check(sim.is_fully_clean() && sim.clean_percent() == 100.0, "cleaning all spills reaches 100.0%");
    check(sim.poll_photo_milestone(&pct) && pct == 100, "100% final helicopter photo milestone fires");
    check(sim.consume_timelapse_trigger(), "timelapse triggers automatically at 100% clean");
    check(!sim.consume_timelapse_trigger(), "timelapse auto-trigger fires only once");

    sim.reset_dirt();
    check(sim.clean_percent() == 0.0 && sim.completed_spill_count() == 0, "reset_dirt restores all named splots");
    check(sim.poll_photo_milestone(&pct) && pct == 0, "reset_dirt re-arms 0% helicopter snapshot");
  }

  // 6) Determinism across two identical combo runs + handheld NozzleEmitter presets
  {
    pw::PowerwashSim a, b;
    a.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    b.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    const pw::WashScoreInput sc = make_small_combo();
    for (int t = 0; t < 15; ++t) {
      const thps::Vec3 pos{-80.0f + static_cast<float>(t) * 10.0f, 30.0f, -40.0f + static_cast<float>(t) * 5.0f};
      a.tick(pos, {0, -4096, 0}, {0, 0, -4096}, {10 * 4096, 0, 5 * 4096}, thps::phys::kGround, &lv.world, true, 1.0f, sc);
      b.tick(pos, {0, -4096, 0}, {0, 0, -4096}, {10 * 4096, 0, 5 * 4096}, thps::phys::kGround, &lv.world, true, 1.0f, sc);
    }
    check(a.dirt() == b.dirt(), "dirt state is bit-identical across deterministic runs");
    check(a.clean_percent() == b.clean_percent(), "clean_percent is identical across runs");
  }

  // 7) Nozzle presets & Controls edge detection
  {
    pw::PowerwashControls ctl;
    check(ctl.washing(), "washing starts ON");
    check(ctl.nozzle_preset() == 1, "starts on 15-DEG YEL nozzle");
    auto a1 = ctl.update(true, false, false, false);
    check(a1.toggled && !ctl.washing(), "P rising edge toggles washing OFF");
    auto a2 = ctl.update(true, false, false, false);
    check(!a2.toggled && !ctl.washing(), "held P does not re-trigger");
    auto a3 = ctl.update(false, true, false, true);
    check(a3.reset_dirt && a3.nozzle_changed && ctl.nozzle_preset() == 2, "O resets dirt and ] steps nozzle to WIDE");
    auto a4 = ctl.update(false, false, true, false);
    check(a4.nozzle_changed && ctl.nozzle_preset() == 1, "[ steps nozzle back to STANDARD");

    pw::PowerwashSim sn, ss, sw;
    sn.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    ss.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    sw.build_from_mesh(lv.verts, lv.indices, lv.batches, &lv.hidden_parts);
    const pw::WashScoreInput sc = make_small_combo();
    auto mk = [](int p, float w) {
      pw::NozzleEmitter e;
      e.valid = true;
      e.tip_pos = {24.0f, 46.0f, -18.0f};
      e.aim_dir = pw::pw_safe_norm({0.0f, -0.55f, 0.83f}, {0.0f, -1.0f, 0.0f});
      e.fan_right = {1.0f, 0.0f, 0.0f};
      e.tip_width = w;
      e.nozzle_preset = p;
      return e;
    };
    sn.tick({0, 30, -40}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kGround, &lv.world, true, pw::kNozzleScales[0], sc, false, 0, mk(0, 1.1f));
    ss.tick({0, 30, -40}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kGround, &lv.world, true, pw::kNozzleScales[1], sc, false, 0, mk(1, 4.0f));
    sw.tick({0, 30, -40}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 0}, thps::phys::kGround, &lv.world, true, pw::kNozzleScales[2], sc, false, 0, mk(2, 15.0f));
    check(sw.streams()[0].end_half_w > ss.streams()[0].end_half_w && ss.streams()[0].end_half_w > sn.streams()[0].end_half_w,
          "WIDE > STANDARD > NARROW stream fan width");
  }

  if (failures > 0) {
    std::fprintf(stderr, "powerwash_sim_headless: %d failure(s)\n", failures);
    return 1;
  }
  std::puts("powerwash_sim_headless OK");
  return 0;
}
