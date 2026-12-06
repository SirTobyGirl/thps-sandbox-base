// Headless unit tests for the extended skater moveset:
// 1. Manual (Down->Up: nose up, tail down) and Nose Manual (Up->Down: nose down, tail up), balance, bail, ollie out, air buffer.
// 2. Quarter-pipe Revert (R2 / keyboard: 180-degree spin, combo bridge into Manual).
// 3. Get Off Board (L1 + R1: dismount, walk, hold Ollie to run, turn, remount).
// 4. Moveset toggle OFF cleanly disables all new moves and returns skater to classic behavior.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "physics/sfx_events.h"
#include "physics/skater.h"

using namespace thps::phys;

static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
#define CHECK_EQ(a, b) do { ++checks; const long long x_ = (long long)(a), y_ = (long long)(b); \
  if (x_ != y_) { std::fprintf(stderr, "FAIL %s:%d %s == %s (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, x_, y_); ++fails; } } while (0)

static Face make_quad(const int32_t p[4][3], int16_t nx, int16_t ny, int16_t nz, uint16_t flags2 = 0, uint16_t flags0 = 0) {
  Face f{};
  f.triangle = false;
  f.n[0] = nx; f.n[1] = ny; f.n[2] = nz;
  f.flags2 = flags2;
  f.flags = flags0;
  const int order[2][4] = {{0, 1, 2, 3}, {0, 3, 2, 1}};
  for (int attempt = 0; attempt < 2; ++attempt) {
    for (int k = 0; k < 4; ++k) {
      const int src = order[attempt][k];
      const int dst = k == 0 ? 0 : (k == 1 ? 1 : (k == 2 ? 3 : 2));
      for (int a = 0; a < 3; ++a) f.v[dst][a] = p[src][a];
    }
    CollisionWorld w;
    w.set_faces({f});
    int64_t cx = 0, cy = 0, cz = 0;
    for (int k = 0; k < 4; ++k) { cx += p[k][0]; cy += p[k][1]; cz += p[k][2]; }
    const Vec3i c{int32_t(cx / 4) << 12, int32_t(cy / 4) << 12, int32_t(cz / 4) << 12};
    const Vec3i off{nx * 8, ny * 8, nz * 8};
    Hit h;
    if (w.line(c + off, c - off, false, &h)) return f;
  }
  ++fails;
  return f;
}

static CollisionWorld flat_floor() {
  const int32_t p[4][3] = {{-20000, 0, -20000}, {20000, 0, -20000}, {20000, 0, 20000}, {-20000, 0, 20000}};
  CollisionWorld w;
  w.set_faces({make_quad(p, 0, -4096, 0)});
  return w;
}

static Face profile_face(int y0, int z0, int y1, int z1, int16_t ny, int16_t nz, uint16_t flags2, uint16_t flags0 = 0) {
  const int32_t p[4][3] = {{-5000, y0, z0}, {5000, y0, z0}, {5000, y1, z1}, {-5000, y1, z1}};
  return make_quad(p, 0, ny, nz, flags2, flags0);
}

static CollisionWorld quarter_pipe() {
  CollisionWorld w;
  w.set_faces({
      profile_face(0, -1000, 0, 0, -4096, 0, 0x0400),
      profile_face(0, 0, -55, 120, -3723, -1706, 0x0400),
      profile_face(-55, 120, -155, 210, -2751, -3056, 0x0420),
      profile_face(-155, 210, -290, 255, -1298, -3894, 0x0420),
      profile_face(-290, 255, -5290, 255, 0, -4096, 0x0040, 0x0083),
  });
  return w;
}

static Skater make_skater(bool extended = true) {
  Skater sk;
  sk.cfg.stats[0] = 6; sk.cfg.stats[1] = 5; sk.cfg.stats[2] = 6; sk.cfg.stats[3] = 5; sk.cfg.stats[4] = 0;
  sk.cfg.truck_bonus = 5;
  sk.cfg.auto_kick = false;
  sk.cfg.safety_floor = false;
  sk.cfg.extended_moveset = extended;
  sk.cfg.anim_frames.assign(80, 12);
  sk.cfg.anim_frames[3] = 31;
  sk.cfg.anim_frames[40] = 16;
  sk.cfg.anim_frames[41] = 16;
  sk.cfg.anim_frames[54] = 123;
  sk.apply_stats();
  sk.spawn({0, -30 * 4096, -40 * 4096}, 2048);
  sk.s.state = kGround;
  sk.s.old_state = kGround;
  sk.s.vel = {0, 0, 45 * 4096};
  sk.s.same_normal_ticks = 25;
  sk.s.target_normal = sk.s.smoothed_normal = sk.s.poly_normal = {0, -4096, 0};
  return sk;
}

static bool has_award(const std::vector<ScoreEvent>& evs, int32_t slot) {
  for (const auto& e : evs)
    if (e.kind == ScoreEvent::Award && e.slot == slot) return true;
  return false;
}

static void test_manuals() {
  CollisionWorld col = flat_floor();
  World w{&col, nullptr};

  // 1) Up then Down -> Nose Manual (manual_type == 2, slot 80, anim 41)
  {
    Skater sk = make_skater(true);
    Input up, dn, none;
    up.up = true;
    dn.down = true;
    sk.tick(up, w);
    sk.tick(dn, w);
    CHECK_EQ(sk.s.state, kManual);
    CHECK_EQ(sk.s.manual_type, 2);
    CHECK_EQ(sk.s.anim_id, 41);
    CHECK(has_award(sk.events, 80));

    // Hold points tick up while balancing; balance responds to Up/Down and eventually bails if pushed to edge.
    sk.events.clear();
    sk.tick(none, w);
    bool got_hold = false;
    for (const auto& e : sk.events) got_hold |= (e.kind == ScoreEvent::HoldRaw && e.slot == 80 && e.value > 0);
    CHECK(got_hold);

    // Ollie cleanly out of Nose Manual
    Input oll;
    oll.ollie = true;
    sk.tick(oll, w);
    sk.sounds.clear();
    sk.tick(none, w);
    CHECK_EQ(sk.s.state, kInAir);
    CHECK_EQ(sk.s.manual_type, 0);
    CHECK(!sk.sounds.empty() && sk.sounds[0] == static_cast<uint8_t>(SoundKind::Ollie));
  }

  // 2) Down then Up -> Regular Manual (manual_type == 1, slot 78, anim 40)
  {
    Skater sk = make_skater(true);
    Input up, dn;
    up.up = true;
    dn.down = true;
    sk.tick(dn, w);
    sk.tick(up, w);
    CHECK_EQ(sk.s.state, kManual);
    CHECK_EQ(sk.s.manual_type, 1);
    CHECK_EQ(sk.s.anim_id, 40);
    CHECK(has_award(sk.events, 78));

    // Holding Down continuously tips balance past 4000 and bails (just like grind balance).
    bool bailed = false;
    for (int t = 0; t < 120 && !bailed; ++t) {
      sk.tick(dn, w);
      bailed = sk.s.bailing;
    }
    CHECK(bailed);
  }

  // 3) Buffered Manual in mid-air lands straight into Manual on flat ground
  {
    Skater sk = make_skater(true);
    sk.s.state = kInAir;
    sk.s.pos = sk.s.old_pos = {0, -140 << 12, 0};
    sk.s.vel = {0, 30 << 12, 40 << 12};
    Input dn, up, none;
    dn.down = true;
    up.up = true;
    sk.tick(dn, w);
    sk.tick(up, w);
    CHECK_EQ(sk.s.manual_queue, 1);
    bool landed_manual = false;
    for (int t = 0; t < 20 && !landed_manual; ++t) {
      sk.tick(none, w);
      landed_manual = (sk.s.state == kManual && sk.s.manual_type == 1);
    }
    CHECK(landed_manual);
    CHECK(!sk.s.bailing);
  }
}

static void test_revert_and_manual_combo() {
  CollisionWorld col = quarter_pipe();
  World w{&col, nullptr};

  // 1) Ride up quarter pipe, land back in transition, press R2 (revert) -> 180 spin + REVERT award + chain into Manual!
  {
    Skater sk = make_skater(true);
    sk.s.vel = {0, 0, 60 * 4096};
    Input none;
    bool hit_wall = false;
    int land_tick = -1;
    for (int t = 0; t < 50; ++t) {
      const State prev = sk.s.state;
      sk.tick(none, w);
      if (sk.s.state == kOnInvisible) hit_wall = true;
      if (prev == kOnInvisible && sk.s.state == kGround) {
        land_tick = t;
        break;
      }
    }
    CHECK(hit_wall);
    CHECK(land_tick >= 0);
    CHECK(sk.s.revert_window_ticks > 0);  // grace window open!

    // Press R2 two ticks after touchdown -> triggers Revert!
    sk.tick(none, w);
    Input rev;
    rev.revert = true;
    sk.events.clear();
    sk.sounds.clear();
    sk.tick(rev, w);
    CHECK(sk.s.revert_timer > 0);
    CHECK_EQ(sk.s.revert_visual_yaw, 2048);  // exact 180 degrees visual powerslide start
    CHECK(has_award(sk.events, 81));
    CHECK(!sk.sounds.empty() && sk.sounds[0] == static_cast<uint8_t>(SoundKind::Revert));

    // Spin smoothly progresses down toward 0 over subsequent ticks.
    sk.tick(none, w);
    CHECK(sk.s.revert_visual_yaw < 2048);

    // During active revert_timer, tap Down -> Up to chain straight into Manual!
    Input dn, up;
    dn.down = true;
    up.up = true;
    sk.events.clear();
    sk.tick(dn, w);
    sk.tick(up, w);
    CHECK_EQ(sk.s.state, kManual);
    CHECK_EQ(sk.s.manual_type, 1);
    CHECK(has_award(sk.events, 78));
    CHECK_EQ(sk.s.revert_timer, 0);
  }

  // 2) Landing back in QP without pressing Revert expires the grace window cleanly with no Revert awarded.
  {
    Skater sk = make_skater(true);
    sk.s.vel = {0, 0, 60 * 4096};
    Input none;
    for (int t = 0; t < 60; ++t) sk.tick(none, w);
    CHECK_EQ(sk.s.revert_timer, 0);
    CHECK_EQ(sk.s.revert_window_ticks, 0);
    CHECK(!has_award(sk.events, 81));
  }
}

static void test_get_off_board_walk_run() {
  CollisionWorld col = flat_floor();
  World w{&col, nullptr};

  Skater sk = make_skater(true);
  sk.s.vel = {0, 0, 0};

  // Press L1 + R1 -> dismounts into kWalking with board_off = true
  Input chord;
  chord.hold_spin_l = true;
  chord.hold_spin_r = true;
  sk.tick(chord, w);
  CHECK_EQ(sk.s.state, kWalking);
  CHECK(sk.s.board_off);

  // Release L1+R1 and walk forward (Up only)
  Input walk;
  walk.up = true;
  for (int t = 0; t < 15; ++t) sk.tick(walk, w);
  const int32_t walk_spd = vec_speed({sk.s.vel.x, 0, sk.s.vel.z});
  CHECK_EQ(sk.s.state, kWalking);
  CHECK(!sk.s.walk_running);
  CHECK(walk_spd > (18 << 12) && walk_spd <= (26 << 12));

  // Hold Ollie + Up -> runs significantly faster and does NOT jump on Ollie release!
  Input run;
  run.up = true;
  run.ollie = true;
  for (int t = 0; t < 15; ++t) sk.tick(run, w);
  const int32_t run_spd = vec_speed({sk.s.vel.x, 0, sk.s.vel.z});
  CHECK(sk.s.walk_running);
  CHECK(run_spd > walk_spd + (15 << 12));
  CHECK(run_spd <= (52 << 12));

  // Release Ollie -> stays walking on ground (no skateboard ollie!)
  sk.tick(walk, w);
  CHECK_EQ(sk.s.state, kWalking);
  CHECK(!sk.s.walk_running);
  CHECK(!sk.s.walk_airborne);

  // Turn left on foot
  const Vec3i front_before = sk.s.front;
  Input left;
  left.left = true;
  for (int t = 0; t < 5; ++t) sk.tick(left, w);
  CHECK(!(sk.s.front == front_before));

  // Wait past cooldown, then press L1 + R1 again -> remounts board cleanly
  Input none;
  for (int t = 0; t < 5; ++t) sk.tick(none, w);
  sk.sounds.clear();
  sk.tick(chord, w);
  CHECK_EQ(sk.s.state, kGround);
  CHECK(!sk.s.board_off);
  CHECK(!sk.sounds.empty() && sk.sounds[0] == static_cast<uint8_t>(SoundKind::Ollie));
}

static void test_moveset_toggle_off() {
  CollisionWorld col = flat_floor();
  World w{&col, nullptr};

  // Disabled from the start: neither Manual nor Dismount triggers
  Skater sk = make_skater(false);
  Input up, dn, chord;
  up.up = true;
  dn.down = true;
  chord.hold_spin_l = true;
  chord.hold_spin_r = true;
  sk.tick(up, w);
  sk.tick(dn, w);
  CHECK_EQ(sk.s.state, kGround);
  sk.tick(chord, w);
  CHECK_EQ(sk.s.state, kGround);
  CHECK(!sk.s.board_off);

  // Toggling OFF while walking immediately remounts cleanly
  sk.set_extended_moveset(true);
  sk.tick(Input{}, w);
  sk.tick(chord, w);
  CHECK_EQ(sk.s.state, kWalking);
  CHECK(sk.s.board_off);
  sk.set_extended_moveset(false);
  CHECK_EQ(sk.s.state, kGround);
  CHECK(!sk.s.board_off);
}

int main() {
  use_tables(generate_tables());
  test_manuals();
  test_revert_and_manual_combo();
  test_get_off_board_walk_run();
  test_moveset_toggle_off();
  std::printf("moveset_headless: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
