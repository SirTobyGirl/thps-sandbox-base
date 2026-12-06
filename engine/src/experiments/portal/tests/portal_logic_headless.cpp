// THPS + Portals, pure logic on synthetic geometry (a walled box room): the exact transform, the orb, wall-only placement with the flatness
// check, the alternating queue, the collision cut-out, the skater through a linked pair with his momentum, level-link portals. No disc, no GL.
// Ported from the parent project's portal_headless (its level-graph, menu and real-level scenarios need the scene pool and stay behind).
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "experiments/portal/portal.h"

using namespace thps;
using namespace thps::phys;

static int fails = 0, checks = 0;
#define CHECK(c) do { ++checks; if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++fails; } } while (0)
#define CHECK_NEAR(a, b, tol) do { ++checks; const double va_ = (a), vb_ = (b); if (!(std::fabs(va_ - vb_) <= (tol))) { \
  std::fprintf(stderr, "FAIL %s:%d %s ~ %s (%g vs %g, tol %g)\n", __FILE__, __LINE__, #a, #b, va_, vb_, double(tol)); ++fails; } } while (0)

// ---------------------------------------------------------------------------------------------
// Synthetic geometry: a 2000 x 2000 room, 600 high, floor at y = 0 (PS1 space: +Y down, normals point into the room).
static Face make_quad(const int32_t p[4][3], int16_t nx, int16_t ny, int16_t nz, uint16_t flags2 = 0) {
  Face f{};
  f.triangle = false;
  f.n[0] = nx; f.n[1] = ny; f.n[2] = nz;
  f.flags2 = flags2;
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
  std::fprintf(stderr, "make_quad: no winding hits\n");
  ++fails;
  return f;
}

// A wall at `fixed` on axis `axis` (0 = x, 2 = z), spanning [lo, hi] along the other horizontal axis, from y = 0 up to 600.
static Face wall(int axis, int32_t fixed, int32_t lo, int32_t hi, int sign, uint16_t flags2 = 0) {
  int32_t r[4][3];
  const int32_t seq[4][2] = {{lo, 0}, {hi, 0}, {hi, -600}, {lo, -600}};
  for (int i = 0; i < 4; ++i) {
    r[i][1] = seq[i][1];
    r[i][axis] = fixed;
    r[i][axis == 0 ? 2 : 0] = seq[i][0];
  }
  const int16_t n = static_cast<int16_t>(4096 * sign);
  return make_quad(r, axis == 0 ? n : 0, 0, axis == 2 ? n : 0, flags2);
}

static Face floor_quad(int32_t half) {
  const int32_t p[4][3] = {{-half, 0, -half}, {half, 0, -half}, {half, 0, half}, {-half, 0, half}};
  return make_quad(p, 0, -4096, 0);
}

static CollisionWorld box_room() {
  CollisionWorld w;
  std::vector<Face> f;
  f.push_back(floor_quad(1000));
  f.push_back(wall(0, 1000, -1000, 1000, -1));   // east wall, faces -x
  f.push_back(wall(0, -1000, -1000, 1000, +1));  // west wall, faces +x
  f.push_back(wall(2, 1000, -1000, 1000, -1));   // north wall, faces -z
  f.push_back(wall(2, -1000, -1000, 1000, +1));  // south wall, faces +z
  w.set_faces(std::move(f));
  return w;
}

static Portal wall_portal(PortalId id, int scene, P3 c, P3 n) {
  Portal p;
  p.id = id; p.live = true; p.on_wall = true; p.scene_id = scene; p.center = c; p.normal = n;
  return p;
}

// ---------------------------------------------------------------------------------------------
static void test_transform() {
  // A faces +z at the origin, B faces +x at (1000, 100, 500): leaving A means moving -z, leaving B means moving +x.
  Portal a = wall_portal(PortalId::Blue, 1, {0, 100, 0}, {0, 0, 1});
  Portal b = wall_portal(PortalId::Orange, 1, {1000, 100, 500}, {1, 0, 0});
  const Xf x = make_xf(a, b);
  const P3 v = x.vec({0, 0, -1});
  CHECK_NEAR(v.x, 1.0, 1e-9); CHECK_NEAR(v.y, 0.0, 1e-9); CHECK_NEAR(v.z, 0.0, 1e-9);
  const P3 c = x.point(a.center);
  CHECK_NEAR(c.x, 1000, 1e-9); CHECK_NEAR(c.y, 100, 1e-9); CHECK_NEAR(c.z, 500, 1e-9);
  // A point in front of A by d lands in front of B by d (the sign of the side flips with the plane, the distance does not).
  const P3 p = a.center + a.normal * 30.0 + P3{10, 20, 0};
  const P3 q = x.point(p);
  CHECK_NEAR(b.side(q), -a.side(p), 1e-9);
  // The inverse undoes it, and M = T_B R180 T_A^-1: the exit of a straight crossing is the mirror of the entry.
  const P3 r = x.inverse().point(q);
  CHECK_NEAR(r.x, p.x, 1e-9); CHECK_NEAR(r.y, p.y, 1e-9); CHECK_NEAR(r.z, p.z, 1e-9);
  // Same-facing portals: a pure 180 degree turn.
  Portal b2 = wall_portal(PortalId::Orange, 1, {0, 0, 800}, {0, 0, 1});
  const P3 w = make_xf(a, b2).vec({0, 0, -1});
  CHECK_NEAR(w.z, 1.0, 1e-9);

  // Fixed point: speed, vy and the orientation basis are carried exactly (to a Q12 rounding).
  SkaterState s;
  s.pos = from_p3({300, 50, -120});
  s.vel = {40000, -9000, -70000};  // Q12 per tick, +Y down: rising
  s.front = {1000, 0, 3900};
  s.right = {3900, 0, -1000};
  s.up = {0, -4096, 0};
  const int32_t sp0 = vec_speed({s.vel.x, 0, s.vel.z});
  xf_skater(s, x);
  CHECK(std::abs(vec_speed({s.vel.x, 0, s.vel.z}) - sp0) <= 4);
  CHECK(s.vel.y == -9000);
  const Vec3i fr = xf_vec(x, {1000, 0, 3900});
  CHECK(s.front == fr);
  CHECK(s.up == (Vec3i{0, -4096, 0}));
}

static void test_orb_and_queue() {
  CollisionWorld world = box_room();
  PortalSet ps;
  CHECK(ps.queue == PortalId::Orange);
  // East wall: a flat hit places the queued colour and flips the queue.
  CHECK(ps.fire(7, {0, 56, 0}, {1, 0, 0}));
  CHECK(!ps.fire(7, {0, 56, 0}, {1, 0, 0}));  // one orb at a time
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(7, world);
  CHECK(!ps.orb.live);
  CHECK(ps.get(PortalId::Orange).live);
  CHECK(ps.get(PortalId::Orange).on_wall);
  CHECK(ps.get(PortalId::Orange).scene_id == 7);
  CHECK_NEAR(ps.get(PortalId::Orange).normal.x, -1.0, 1e-6);
  CHECK_NEAR(ps.get(PortalId::Orange).center.x, 1000 - kPortalWallOffset, 0.51);
  CHECK(ps.queue == PortalId::Blue);
  // Resting on the floor (the hit was at chest height, within reach of the floor).
  CHECK_NEAR(ps.get(PortalId::Orange).center.y, kPortalHalfH + 1.0, 0.6);
  CHECK(!ps.events.empty() && ps.events.back().kind == PortalEvent::Placed);
  ps.events.clear();

  // Floor: fizzle, the queue keeps Blue.
  CHECK(ps.fire(7, {0, 56, 0}, {0, -1, 0}));
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(7, world);
  CHECK(!ps.get(PortalId::Blue).live);
  CHECK(ps.queue == PortalId::Blue);
  CHECK(!ps.events.empty() && ps.events.back().kind == PortalEvent::Fizzled);
  ps.events.clear();
  // Ceiling is not there, but a shot into the open (out of range) also fizzles with the queue kept.
  CHECK(ps.fire(7, {0, 560, 0}, {0, 1, 0}));
  for (int i = 0; i < 60 && ps.orb.live; ++i) ps.step_orb(7, world);
  CHECK(!ps.orb.live && ps.queue == PortalId::Blue);
  ps.events.clear();

  // Blue on the west wall, then the queue flips back to Orange.
  CHECK(ps.fire(7, {0, 56, 0}, {-1, 0, 0}));
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(7, world);
  CHECK(ps.get(PortalId::Blue).live && ps.queue == PortalId::Orange);
  CHECK(ps.linked(PortalId::Blue) && ps.linked(PortalId::Orange));
  ps.events.clear();

  // Overlap: Orange over Blue's spot fizzles; a few hundred units along the wall places it (and moves Orange).
  CHECK(ps.fire(7, {-900, 56, 0}, {-1, 0, 0}));  // west wall again, right on Blue
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(7, world);
  CHECK(ps.queue == PortalId::Orange);
  CHECK(ps.events.back().kind == PortalEvent::Fizzled);
  ps.events.clear();
  CHECK(ps.fire(7, {-900, 56, 500}, {-1, 0, 0}));
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(7, world);
  CHECK(ps.get(PortalId::Orange).live && ps.get(PortalId::Orange).normal.x > 0.99 && ps.queue == PortalId::Blue);
}

// ADR-093: the shot is a hitscan (resolved in the tick it is fired, so the next one is never refused), a shot near a corner is nudged along
// the wall onto flat space, and a skater who only just misses the oval still crosses.
static void test_hitscan_nudge_forgive() {
  CollisionWorld world = box_room();
  {
    PortalSet ps;
    CHECK(ps.fire(7, {0, 56, 0}, {1, 0, 0}));
    ps.step_orb(7, world);  // one call resolves the whole flight
    CHECK(!ps.orb.live && ps.get(PortalId::Orange).live && ps.queue == PortalId::Blue);
    CHECK(ps.fire(7, {0, 56, 0}, {-1, 0, 0}));  // and the very next shot is accepted
    ps.step_orb(7, world);
    CHECK(!ps.orb.live && ps.get(PortalId::Blue).live && ps.linked(PortalId::Blue));
    ps.events.clear();
    // a shot into the open still ends at once, without placing
    CHECK(ps.fire(7, {0, 560, 0}, {0, 1, 0}));
    ps.step_orb(7, world);
    CHECK(!ps.orb.live && ps.events.back().kind == PortalEvent::Fizzled);
  }
  {
    // 60 units from the north corner the oval (84 wide to its probes) would hang over the corner: it is nudged inward and placed
    PortalSet ps;
    CHECK(ps.fire(7, {0, 56, -940}, {1, 0, 0}));
    ps.step_orb(7, world);
    const Portal& o = ps.get(PortalId::Orange);
    CHECK(o.live && ps.queue == PortalId::Blue);
    CHECK(o.center.z > -1000.0 + 0.8 * o.half_w - 1.0);  // clear of the corner
    CHECK(o.center.z < -940.0 + 0.61 * o.half_w);        // by a nudge of at most 0.6 of its width
    CHECK_NEAR(o.center.x, 1000 - kPortalWallOffset, 0.51);
    // right in the corner is too far to nudge: it fizzles as before
    PortalSet pc;
    CHECK(pc.fire(7, {0, 56, -990}, {1, 0, 0}));
    pc.step_orb(7, world);
    CHECK(!pc.get(PortalId::Orange).live && pc.events.back().kind == PortalEvent::Fizzled);
  }
  {
    // forgiveness: crossing at 1.2 x the half width goes through, at 1.4 x it does not; the hole in the wall matches the forgiving size
    PortalSet ps;
    CHECK(ps.fire(7, {0, 56, 0}, {1, 0, 0}));
    ps.step_orb(7, world);
    CHECK(ps.fire(7, {0, 56, 0}, {-1, 0, 0}));
    ps.step_orb(7, world);
    const Portal blue = ps.get(PortalId::Blue);  // west wall, facing +x
    const P3 t = blue.tangent();
    auto crossing_at = [&](double across) {
      const P3 c = blue.center + t * across;
      Crossing cx;
      return ps.find_crossing(7, c + blue.normal * 10.0, c - blue.normal * 10.0, &cx);
    };
    CHECK(crossing_at(0.0));
    CHECK(crossing_at(1.2 * blue.half_w));
    CHECK(!crossing_at(1.4 * blue.half_w));
    const auto ap = ps.apertures(7);
    CHECK(ap.size() == 2 && std::fabs(ap[0].half_w - blue.half_w * kPortalForgive) < 1e-9 && std::fabs(ap[0].half_h - blue.half_h * kPortalForgive) < 1e-9);
    CHECK(kPortalHalfW >= 100.0 && kPortalHalfH >= 140.0);  // larger than the first version (80 x 110)
  }
}

static void test_flatness_and_vert() {
  // A wall with a step in it (the right half is 30 units proud of the left half) is not flat under the oval.
  CollisionWorld w;
  std::vector<Face> f{floor_quad(1000)};
  f.push_back(wall(0, 1000, -1000, 0, -1));
  {
    // second half pushed 30 units into the room
    int32_t r[4][3] = {{970, 0, 0}, {970, 0, 1000}, {970, -600, 1000}, {970, -600, 0}};
    f.push_back(make_quad(r, -4096, 0, 0));
  }
  w.set_faces(f);
  PortalSet ps;
  CHECK(ps.fire(1, {0, 56, -20}, {1, 0, 0}));  // dead centre of the join: left probe on the far plane, right on the near one
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(1, w);
  CHECK(!ps.get(PortalId::Orange).live && ps.queue == PortalId::Orange);
  CHECK(!ps.events.empty() && ps.events.back().kind == PortalEvent::Fizzled);
  ps.events.clear();
  // Well inside the flat part, on the left half, it places.
  CHECK(ps.fire(1, {0, 56, -600}, {1, 0, 0}));
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(1, w);
  CHECK(ps.get(PortalId::Orange).live);

  // A vert ramp face (flags2 0x0020) never takes a portal.
  CollisionWorld v;
  v.set_faces({floor_quad(1000), wall(0, 1000, -1000, 1000, -1, 0x0020)});
  PortalSet pv;
  CHECK(pv.fire(1, {0, 56, 0}, {1, 0, 0}));
  for (int i = 0; i < 20 && pv.orb.live; ++i) pv.step_orb(1, v);
  CHECK(!pv.get(PortalId::Orange).live && pv.queue == PortalId::Orange);
  CHECK(pv.events.back().kind == PortalEvent::Fizzled && std::string(pv.events.back().why) == "vert ramp");
}

static Skater make_skater() {
  Skater sk;
  sk.cfg.stats[0] = 3; sk.cfg.stats[1] = 7; sk.cfg.stats[2] = 7; sk.cfg.stats[3] = 4; sk.cfg.stats[4] = 0;
  sk.cfg.truck_bonus = 5;
  sk.cfg.auto_kick = true;
  sk.cfg.run_timer = 7230;
  sk.cfg.anim_frames = {12, 12, 29, 31};
  sk.apply_stats();
  return sk;
}

// Skater rolls across the room, through Blue (freestanding), out of Orange (on the east wall): speed, vy and heading.
static void test_skater_through_pair() {
  CollisionWorld world = box_room();
  PortalSet ps;
  // Orange on the east wall by orb, Blue freestanding facing +x at x = -400.
  ps.fire(1, {0, 56, 0}, {1, 0, 0});
  for (int i = 0; i < 20 && ps.orb.live; ++i) ps.step_orb(1, world);
  CHECK(ps.get(PortalId::Orange).live);
  ps.events.clear();
  ps.place_free(PortalId::Blue, 1, {-400, 0, 0}, {1, 0, 0}, &world);  // facing +x: the skater going -x enters its front
  CHECK(ps.linked(PortalId::Blue));
  world.set_apertures(ps.apertures(1));
  CHECK(world.apertures().size() == 1);  // only the wall portal opens its wall

  // The wall is open where Orange is: a ray through the aperture passes, beside it blocks.
  Hit h;
  CHECK(!world.line({0, -56 * 4096, 0}, {1100 * 4096, -56 * 4096, 0}, Query::Skater, &h));
  CHECK(world.line({0, -56 * 4096, 400 * 4096}, {1100 * 4096, -56 * 4096, 400 * 4096}, Query::Skater, &h));

  Skater sk = make_skater();
  sk.spawn({-100 * 4096, 0, 0}, 1024);  // some yaw; steered below
  RailGraph rails;
  const World w{&world, &rails};
  // Face -x: scan the spawn yaw for the heading nearest to -x.
  int32_t best_yaw = 0; double best_dot = -2;
  for (int32_t yaw = 0; yaw < 4096; yaw += 64) {
    Skater t = make_skater();
    t.spawn({-100 * 4096, 0, 0}, yaw);
    const double fx = -t.s.front.x, fz = -t.s.front.z, l = std::sqrt(fx * fx + fz * fz);
    const double d = -fx / l;
    if (d > best_dot) { best_dot = d; best_yaw = yaw; }
  }
  sk.spawn({-100 * 4096, 0, 0}, best_yaw);
  Input in;
  in.up = true;
  bool crossed = false;
  int cross_tick = -1;
  Vec3i pre_vel, post_vel;
  for (int t = 0; t < 400 && !crossed; ++t) {
    const P3 prev = to_p3(sk.s.pos) + P3{0, kPortalRefLift, 0};
    sk.tick(in, w);
    ps.next_tick();
    const P3 cur = to_p3(sk.s.pos) + P3{0, kPortalRefLift, 0};
    Crossing cx;
    if (ps.find_crossing(1, prev, cur, &cx)) {
      pre_vel = sk.s.vel;
      xf_skater(sk.s, cx.xf);
      post_vel = sk.s.vel;
      ps.commit_crossing();
      CHECK(cx.entry_id == PortalId::Blue && cx.exit_id == PortalId::Orange && !cx.cross_scene);
      const P3 q = crossing_point(cx, to_p3(sk.s.pos));
      CHECK(cx.exit_portal.side(q) >= kExitEpsilon - 1e-6);
      crossed = true;
      cross_tick = t;
    }
  }
  CHECK(crossed);
  std::printf("synthetic: crossed at tick %d, speed %d -> %d, vy %d -> %d\n", cross_tick, vec_speed({pre_vel.x, 0, pre_vel.z}) >> 12,
              vec_speed({post_vel.x, 0, post_vel.z}) >> 12, pre_vel.y, post_vel.y);
  CHECK(std::abs(vec_speed(pre_vel) - vec_speed(post_vel)) <= 4);
  CHECK(pre_vel.y == post_vel.y);
  // Entered going -x, leaves Orange (east wall facing -x) going -x again: Blue faces +x, Orange faces -x: R maps +x -> +x... check by
  // the rule instead of eyeballing: the velocity direction maps through the transform.
  CHECK(post_vel == xf_vec(make_xf(ps.get(PortalId::Blue), ps.get(PortalId::Orange)), pre_vel));
  CHECK(post_vel.x < 0 && std::abs(post_vel.z) < std::abs(post_vel.x) / 20);
  // Cooldown: the same tick cannot cross again, and the skater is on the room side of Orange.
  Crossing again;
  CHECK(!ps.find_crossing(1, to_p3(sk.s.pos), to_p3(sk.s.pos) - P3{1, 0, 0}, &again));
}

// Level-link portals in the pool of scenes: two doors in different scenes link, a crossing carries the player between them, and a
// scene leaving the pool takes its doors with it.
static void test_link_portals() {
  CollisionWorld world = box_room();
  PortalSet ps;
  Portal& a = ps.place_link(1, 1, {-300, 0, 0}, {1, 0, 0}, &world, "-> HANGAR");
  const int ua = a.uid;
  Portal& b = ps.place_link(2, 0, {200, 0, 100}, {0, 0, -1}, &world, "-> WAREHOUSE");
  const int ub = b.uid;
  CHECK(ps.portals[static_cast<size_t>(ua)].id == PortalId::Green && ps.portals[static_cast<size_t>(ub)].id == PortalId::Purple);
  CHECK(!ps.linked(ps.portals[static_cast<size_t>(ua)]));
  ps.connect(ua, ub);
  CHECK(ps.linked(ps.portals[static_cast<size_t>(ua)]) && ps.linked(ps.portals[static_cast<size_t>(ub)]));
  CHECK(ps.link_portal(1, 1) && ps.link_portal(2, 0) && !ps.link_portal(1, 0));
  CHECK(ps.portals[static_cast<size_t>(ua)].label == "-> HANGAR");
  // a crossing from scene 1 into scene 2, in front of the door and out through its middle
  Crossing cx;
  const P3 from = ps.portals[static_cast<size_t>(ua)].center + P3{60, 56 - kPortalHalfH, 0};  // in front (+x), chest height
  CHECK(ps.find_crossing(1, from, from - P3{120, 0, 0}, &cx));
  CHECK(cx.cross_scene && cx.entry == ua && cx.exit == ub && cx.entry_id == PortalId::Green && cx.exit_id == PortalId::Purple);
  const P3 out = crossing_point(cx, from - P3{120, 0, 0});
  CHECK(cx.exit_portal.side(out) >= kExitEpsilon - 1e-6);
  // not through a portal of another scene, and not from behind
  CHECK(!ps.find_crossing(3, from, from - P3{120, 0, 0}, &cx));
  CHECK(!ps.find_crossing(1, from - P3{120, 0, 0}, from, &cx));
  // the player's pair does not care: Blue and Orange stay linked to each other whatever the doors do
  CHECK(ps.get(PortalId::Blue).partner == 1 && ps.get(PortalId::Orange).partner == 0);
  // a scene leaving the pool takes its doors and unhooks the other end; the slot is reusable
  ps.remove_scene(2);
  CHECK(!ps.link_portal(2, 0) && !ps.linked(ps.portals[static_cast<size_t>(ua)]));
  Portal& c = ps.place_link(4, 2, {0, 0, -300}, {0, 0, 1}, &world, "-> X");
  CHECK(c.uid == ub);  // the freed record is reused
}

// Explicit separate firing (`fire_color`) for Blue (F / L2) and Orange (G / R2) independent of queue alternation.
static void test_fire_color_explicit() {
  CollisionWorld world = box_room();
  PortalSet ps;
  // Fire Blue directly first (even though default queue is Orange).
  CHECK(ps.fire_color(PortalId::Blue, 1, {0, 100, 0}, {-1, 0, 0}));
  ps.step_orb(1, world);
  CHECK(ps.get(PortalId::Blue).live && !ps.get(PortalId::Orange).live);
  const P3 blue_first = ps.get(PortalId::Blue).center;

  // Fire Blue again at the opposite wall: moves Blue without touching Orange.
  CHECK(ps.fire_color(PortalId::Blue, 1, {0, 100, 0}, {1, 0, 0}));
  ps.step_orb(1, world);
  CHECK(ps.get(PortalId::Blue).live && !ps.get(PortalId::Orange).live);
  CHECK(ps.get(PortalId::Blue).center.x > 0 && blue_first.x < 0);

  // Now fire Orange at the west wall: links Blue <-> Orange.
  CHECK(ps.fire_color(PortalId::Orange, 1, {0, 100, 0}, {-1, 0, 0}));
  ps.step_orb(1, world);
  CHECK(ps.linked(PortalId::Blue) && ps.linked(PortalId::Orange));
  CHECK(ps.get(PortalId::Orange).center.x < 0);
}

// P2 independent Cyan / Magenta portal pair, 4 simultaneous wall apertures, and P1 <-> P2 cross-jumping with independent cooldowns.
static void test_p2_portal_set_and_cross_jump() {
  CollisionWorld world = box_room();
  PortalSet ps;
  // P1 places Blue (west) and Orange (east).
  CHECK(ps.fire_color(PortalId::Blue, 1, {0, 100, 0}, {-1, 0, 0}));
  ps.step_orb(1, world);
  CHECK(ps.fire_color(PortalId::Orange, 1, {0, 100, 0}, {1, 0, 0}));
  ps.step_orb(1, world);
  CHECK(ps.linked(PortalId::Blue) && ps.linked(PortalId::Orange));
  CHECK(!ps.linked(PortalId::Cyan) && !ps.linked(PortalId::Magenta));

  // P2 places Cyan (north) and Magenta (south) independently without disturbing P1's pair.
  CHECK(ps.fire_color(PortalId::Cyan, 1, {0, 100, 0}, {0, 0, -1}));
  ps.step_orb(1, world);
  CHECK(ps.fire_color(PortalId::Magenta, 1, {0, 100, 0}, {0, 0, 1}));
  ps.step_orb(1, world);
  CHECK(ps.linked(PortalId::Cyan) && ps.linked(PortalId::Magenta));
  CHECK(ps.linked(PortalId::Blue) && ps.linked(PortalId::Orange));
  CHECK(ps.apertures(1).size() == 4);

  // P1 (player 0) jumps through P2's Cyan portal -> exits Magenta!
  const P3 cyan_c = ps.get(PortalId::Cyan).center;
  const P3 cyan_n = ps.get(PortalId::Cyan).normal;
  Crossing cx1;
  CHECK(ps.find_crossing_for(0, 1, cyan_c + cyan_n * 30.0, cyan_c - cyan_n * 30.0, &cx1));
  CHECK(cx1.entry_id == PortalId::Cyan && cx1.exit_id == PortalId::Magenta && !cx1.cross_scene);
  ps.commit_crossing_for(0);

  // Immediately on the same tick, P1 is on cooldown, while P2 (player 1) can STILL jump through P1's Blue -> Orange!
  Crossing cx1_blocked;
  CHECK(!ps.find_crossing_for(0, 1, cyan_c + cyan_n * 30.0, cyan_c - cyan_n * 30.0, &cx1_blocked));
  const P3 blue_c = ps.get(PortalId::Blue).center;
  const P3 blue_n = ps.get(PortalId::Blue).normal;
  Crossing cx2;
  CHECK(ps.find_crossing_for(1, 1, blue_c + blue_n * 30.0, blue_c - blue_n * 30.0, &cx2));
  CHECK(cx2.entry_id == PortalId::Blue && cx2.exit_id == PortalId::Orange && !cx2.cross_scene);
  ps.commit_crossing_for(1);
}

int main() {
  use_tables(generate_tables());
  test_transform();
  test_orb_and_queue();
  test_hitscan_nudge_forgive();
  test_flatness_and_vert();
  test_skater_through_pair();
  test_link_portals();
  test_fire_color_explicit();
  test_p2_portal_set_and_cross_jump();
  std::printf("portal_logic_headless: %d checks, %d failures\n", checks, fails);
  return fails ? 1 : 0;
}
