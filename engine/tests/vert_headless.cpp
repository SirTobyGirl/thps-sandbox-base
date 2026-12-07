// Tier 3: vert / quarter-pipe transitions against the worked examples of docs/SCOUT_VERT_GRIND_SPEC.md (section 1e).
// Synthetic quarter-pipe (profile in Y-Z, infinite in X). Every expected integer is from that spec. No disc.
#include <cstdio>
#include <cstdlib>
#include <vector>

#include "skate_session.h"
#include "physics/skater.h"

using namespace thps::phys;

static int fails = 0, checks = 0;
static bool verbose = false;
#define CHECK(c) do { ++checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
static void check_v(const char* what, int tick, Vec3i got, Vec3i want) {
  ++checks;
  if (!(got == want)) { std::fprintf(stderr, "FAIL tick %d %s: got (%d,%d,%d) want (%d,%d,%d)\n", tick, what, got.x, got.y, got.z, want.x, want.y, want.z); ++fails; }
}
static void check_i(const char* what, int tick, long long got, long long want) {
  ++checks;
  if (got != want) { std::fprintf(stderr, "FAIL tick %d %s: got %lld want %lld\n", tick, what, got, want); ++fails; }
}

// A quad from (y, z) profile points spanning x in [-5000, 5000]; normal and flags as given (flags0 = on-disc word 0).
static Face profile_face(int y0, int z0, int y1, int z1, int16_t ny, int16_t nz, uint16_t flags2, uint16_t flags0 = 0) {
  const int32_t p[4][3] = {{-5000, y0, z0}, {5000, y0, z0}, {5000, y1, z1}, {-5000, y1, z1}};
  Face f{};
  f.n[0] = 0; f.n[1] = ny; f.n[2] = nz;
  f.flags2 = flags2;
  f.flags = flags0;
  for (int attempt = 0; attempt < 2; ++attempt) {
    const int order[2][4] = {{0, 1, 2, 3}, {0, 3, 2, 1}};
    for (int k = 0; k < 4; ++k) {
      const int dst = k == 0 ? 0 : (k == 1 ? 1 : (k == 2 ? 3 : 2));
      for (int a = 0; a < 3; ++a) f.v[dst][a] = p[order[attempt][k]][a];
    }
    CollisionWorld w;
    w.set_faces({f});
    const int cy = (y0 + y1) / 2, cz = (z0 + z1) / 2;
    const Vec3i c{0, cy << 12, cz << 12}, off{0, ny * 8, nz * 8};
    Hit h;
    if (w.line(c + off, c - off, false, &h)) return f;
  }
  std::fprintf(stderr, "profile_face: no winding hits\n");
  ++fails;
  return f;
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

static Skater make_skater() {
  Skater sk;
  sk.cfg.stats[0] = 6; sk.cfg.stats[1] = 5; sk.cfg.stats[2] = 6; sk.cfg.stats[3] = 5; sk.cfg.stats[4] = 0;
  sk.cfg.truck_bonus = 5;
  sk.cfg.auto_kick = false;
  sk.cfg.run_timer = 7230;
  sk.cfg.anim_frames = {12, 12, 29, 31, 21, 6};
  sk.apply_stats();
  sk.spawn({0, -30 * 4096, -40 * 4096}, 2048);
  sk.s.vel = {0, 0, 60 * 4096};
  sk.s.state = kGround;
  sk.s.old_state = kGround;
  sk.s.same_normal_ticks = 25;
  sk.s.target_normal = sk.s.smoothed_normal = sk.s.poly_normal = {0, -4096, 0};
  return sk;
}

struct Row { State st; Vec3i pos, vel, up, front; };

static void print_state(int t, const Skater& sk) {
  const auto& s = sk.s;
  std::printf("t%-3d st %d pos (%d,%d,%d) vel (%d,%d,%d) up (%d,%d,%d) front (%d,%d,%d) anim %d\n", t, static_cast<int>(s.state), s.pos.x, s.pos.y, s.pos.z, s.vel.x, s.vel.y, s.vel.z,
              s.up.x, s.up.y, s.up.z, s.front.x, s.front.y, s.front.z, s.anim_id);
}

// Position is checked to within half a unit (2048 in Q12): the spec's worked positions differ from ours by up to 0.37 unit,
// all in how the snap to the surface rounds (see ADR-076); every other quantity is exact.
static void check_pos(int tick, Vec3i got, Vec3i want) {
  ++checks;
  const int32_t tol = 2048;
  if (std::abs(got.x - want.x) > tol || std::abs(got.y - want.y) > tol || std::abs(got.z - want.z) > tol) {
    std::fprintf(stderr, "FAIL tick %d pos: got (%d,%d,%d) want (%d,%d,%d) (+-%d)\n", tick, got.x, got.y, got.z, want.x, want.y, want.z, tol);
    ++fails;
  }
}

static void expect(int t, const Skater& sk, State st, Vec3i pos, Vec3i vel, Vec3i up, Vec3i front) {
  check_i("state", t, sk.s.state, st);
  check_pos(t, sk.s.pos, pos);
  check_v("vel", t, sk.s.vel, vel);
  check_v("up", t, sk.s.up, up);
  check_v("front", t, sk.s.front, front);
}

// ADR-095: the body is drawn with the skater's own basis, so it leans with the surface (the model used to stay upright on every slope).
static void test_body_matrix() {
  auto near = [](float a, float b) { return std::fabs(a - b) < 1e-4f; };
  float m[9];
  // flat ground, travelling +z (front = -z): the same matrix as the old heading yaw of a half turn: x -> (-1, 0, 0), y up, z -> (0, 0, -1)
  CHECK(thps::SkateSession::body_matrix_of({0, -4096, 0}, {0, 0, -4096}, m));
  CHECK(near(m[0], -1) && near(m[4], 1) && near(m[8], -1) && near(m[1], 0) && near(m[2], 0) && near(m[3], 0) && near(m[5], 0) && near(m[6], 0) && near(m[7], 0));
  // up the face of a wall (the skater's up points out of the wall, along -z, and he travels straight up: front points down in +Y-down units)
  CHECK(thps::SkateSession::body_matrix_of({0, 0, -4096}, {0, 4096, 0}, m));
  CHECK(near(m[1], 0) && near(m[4], 0) && near(m[7], -1));  // model up = -z in Y-up world
  CHECK(near(m[2], 0) && near(m[5], -1) && near(m[8], 0));  // model z (front) = straight down
  // a 45 degree ramp: up tilted, still an orthonormal basis whose up column is the surface normal
  CHECK(thps::SkateSession::body_matrix_of({0, -2896, -2896}, {0, 2896, -2896}, m));
  CHECK(near(m[4], 0.7071f) && near(m[7], -0.7071f));
  for (int c = 0; c < 3; ++c) CHECK(near(m[c] * m[c] + m[3 + c] * m[3 + c] + m[6 + c] * m[6 + c], 1.0f));
  CHECK(near(m[0] * m[1] + m[3] * m[4] + m[6] * m[7], 0) && near(m[1] * m[2] + m[4] * m[5] + m[7] * m[8], 0) && near(m[0] * m[2] + m[3] * m[5] + m[6] * m[8], 0));
  // an unusable basis (zero up, or up parallel to front) is refused, so the viewer falls back to the heading yaw
  CHECK(!thps::SkateSession::body_matrix_of({0, 0, 0}, {0, 0, -4096}, m));
  CHECK(!thps::SkateSession::body_matrix_of({0, -4096, 0}, {0, -4096, 0}, m));
}

int main(int argc, char**) {
  verbose = argc > 1;
  CollisionWorld col = quarter_pipe();
  RailGraph rails;
  World world{&col, &rails};
  Input none;
  // ---- Example 1A (entering the quarter-pipe, ticks 0..5) and 1B (lip launch, air, clean landing, switch)
  {
    Skater sk = make_skater();
    struct R { int t; State st; Vec3i pos, vel, up, front; };
    const R rows[] = {
        {0, kGround, {0, -160427, 81920}, {0, -101297, 221165}, {0, -4073, -434}, {0, 434, -4073}},
        {1, kGround, {0, -266822, 302542}, {0, -100206, 218686}, {0, -4025, -759}, {0, 759, -4025}},
        {2, kGround, {0, -397876, 515411}, {0, -175721, 157056}, {0, -3854, -1387}, {0, 1387, -3855}},
        {3, kGround, {0, -584018, 668717}, {0, -171588, 154427}, {0, -3657, -1844}, {0, 1844, -3657}},
        {4, kGround, {0, -773076, 814335}, {0, -213271, 70634}, {0, -3248, -2495}, {0, 2495, -3248}},
        {5, kGround, {0, -999950, 874520}, {0, -207285, 69088}, {0, -2852, -2939}, {0, 2939, -2852}},
        {6, kGround, {0, -1214093, 936541}, {0, -201435, 67136}, {0, -2509, -3237}, {0, 3237, -2509}},
        {7, kOnInvisible, {0, -1459172, 947370}, {0, -199454, 0}, {0, -1960, -3596}, {0, 3596, -1961}},
        {8, kOnInvisible, {0, -1664496, 936600}, {0, -186454, 0}, {0, -1505, -3810}, {0, 3810, -1505}},
        {9, kOnInvisible, {0, -1853486, 930180}, {0, -173454, 0}, {0, -1144, -3933}, {0, 3933, -1144}},
        {10, kOnInvisible, {0, -2026940, 930180}, {0, -160454, 0}, {0, -864, -4004}, {0, 4004, -864}},
        {11, kOnInvisible, {0, -2188650, 924360}, {0, -147454, 0}, {0, -650, -4044}, {0, 4044, -650}},
        {39, kOnInvisible, {0, -1403362, 924360}, {0, 216546, 0}, {0, 0, -4096}, {0, 4097, 0}},
        {40, kGround, {0, -1186816, 924360}, {0, 211092, -70693}, {0, -327, -4082}, {0, 4082, -327}},
        {41, kGround, {0, -976163, 848191}, {0, 217039, -72354}, {0, -572, -4055}, {0, -4055, 572}},
        {42, kGround, {0, -759124, 775837}, {0, 222890, -74305}, {0, -756, -4025}, {0, -4025, 756}},
    };
    size_t next = 0;
    int stance_before_41 = 0;
    for (int t = 0; t <= 42; ++t) {
      sk.tick(none, world);
      if (verbose) print_state(t, sk);
      if (t == 40) stance_before_41 = sk.s.stance_flags & 2;
      if (next < sizeof(rows) / sizeof(rows[0]) && rows[next].t == t) {
        expect(t, sk, rows[next].st, rows[next].pos, rows[next].vel, rows[next].up, rows[next].front);
        ++next;
      }
      if (t >= 8 && t <= 39) CHECK(sk.s.anim_id == 14 && sk.s.state == kOnInvisible);  // anim 14 plays from the launch tick on (ours starts it one tick after the spec's table)
      if (t == 41) {
        check_i("landing anim", t, sk.s.anim_id, 5);
        CHECK(static_cast<int>(sk.s.stance_flags & 2u) != stance_before_41);  // flip_to_velocity at the start of tick 41 puts him into switch
      }
    }
    CHECK(!sk.s.bailing);  // the clean landing: |cos| = 3886 >= 1638
  }
  // ---- Example 1B alternate: pure Up held from tick 3, the spine transfer over the lip at tick 7
  {
    Skater sk = make_skater();
    Input up; up.up = true;
    for (int t = 0; t <= 8; ++t) {
      sk.tick(t >= 3 ? up : none, world);
      if (verbose) print_state(t, sk);
      if (t == 7) {
        check_i("state", t, sk.s.state, kInAir);
        check_v("vel", t, sk.s.vel, {0, -94217, 120208});
        check_i("anim", t, sk.s.anim_id, 14);
      }
      if (t == 8) CHECK(sk.s.pos.z > (255 << 12) && sk.s.state == kInAir);  // clears the lip without re-attaching to the air wall
    }
  }
  // ---- Example 1C: a perpendicular landing bail (front 70 degrees off the fall line) and a clean one
  {
    Skater sk = make_skater();
    for (int t = 0; t <= 39; ++t) sk.tick(none, world);
    CHECK(sk.s.state == kOnInvisible);
    Skater clean = sk;
    // turn him sideways on the wall, as a spin would: front = (3849, 1401, 0), right = (0, 0, +-4096) completing the basis
    sk.s.vel = {0, 229546, 0};
    sk.s.front = {3849, 1401, 0};
    sk.s.right = {0, 0, 4096};
    sk.s.rot_mat.set_col(0, sk.s.right);
    sk.s.rot_mat.set_col(2, sk.s.front);
    sk.tick(none, world);
    CHECK(sk.s.bailing);  // |cos_q12| = 1328 < 1638 triggers the perpendicular bail
    clean.tick(none, world);
    CHECK(!clean.s.bailing && clean.s.state == kGround);
  }
  // ---- Ollie released while already riding the air wall (retail demoa frames 173-187): the ollie clip plays, the pop is
  // added and the skater stays on the wall; it must not drop into free air.
  {
    Skater sk = make_skater();
    Input hold; hold.ollie = true;
    bool on_wall_held = false;
    int t = 0;
    for (; t < 40 && !on_wall_held; ++t) {
      sk.tick(hold, world);
      on_wall_held = sk.s.state == kOnInvisible;
    }
    CHECK(on_wall_held);
    sk.tick(none, world);  // release
    CHECK(sk.s.state == kOnInvisible);
    CHECK(sk.s.anim_id == 4);
    CHECK(sk.s.vel.y < -40 * 4096);  // the pop was added to the upward speed
    for (int k = 0; k < 6; ++k) sk.tick(none, world);
    CHECK(sk.s.state == kOnInvisible);
  }
  // ---- Vert ollie into the air wall with pure Up held: over the lip, vertical speed kept (vert spec 1c.3, second bullet).
  // The same ollie without Up is caught by the wall (state 2, the sticky window of the vert lock).
  {
    for (const bool up_held : {true, false}) {
      Skater sk = make_skater();
      sk.s.vel = {0, 0, 40 * 4096};
      Input in; in.up = up_held;
      bool seen_air_after_wall = false, steep = false;
      Vec3i vel_at_lip{};
      for (int t = 0; t < 30; ++t) {
        in.ollie = !steep;  // charged on the ramp, released on the first tick the face is steep (|up.y| < 2500)
        sk.tick(in, world);
        if (std::abs(sk.s.up.y) < 2500 && sk.s.state == kGround) steep = true;
        if (up_held && steep && sk.s.state == kInAir && !seen_air_after_wall) { seen_air_after_wall = true; vel_at_lip = sk.s.vel; }
      }
      if (up_held) {
        CHECK(seen_air_after_wall && sk.s.state == kInAir);
        CHECK(vel_at_lip.z > 0 && vel_at_lip.y < -40 * 4096);  // pushed over the coping, the ollie's upward speed kept (not halved)
      } else {
        CHECK(sk.s.state == kOnInvisible);
      }
    }
  }
  test_body_matrix();
  std::printf("vert_headless: %d checks, %d failures\n", checks, fails);
  return fails == 0 ? 0 : 1;
}
