// Headless tests for THPS-Tonyverse: Y-mirror matrix, indoor/outdoor flip-plane detection,
// low-gravity physics & gravity-flip crossing, C0 camera continuity + smooth 180-degree camera
// and skater rotation, and inverted steering swap.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "experiments/tonyverse/tonyverse_sim.h"
#include "physics/collision.h"

namespace {

int g_checks = 0, g_fails = 0;
#define CHECK(c)                                                                       \
  do {                                                                                 \
    ++g_checks;                                                                        \
    if (!(c)) {                                                                        \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);                \
      ++g_fails;                                                                       \
    }                                                                                  \
  } while (0)
#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) <= (eps))

using namespace thps;
using namespace thps::tonyverse;

phys::CollisionWorld make_world_with_optional_roof(bool with_roof, float roof_y_yup) {
  phys::CollisionWorld w;
  std::vector<phys::Face> faces;
  auto add_quad_yup = [&](Vec3 a, Vec3 b, Vec3 c, Vec3 d, Vec3 n_yup) {
    auto fill_v = [](int32_t out[3], Vec3 p) {
      out[0] = static_cast<int32_t>(std::lround(p.x));
      out[1] = static_cast<int32_t>(std::lround(-p.y));
      out[2] = static_cast<int32_t>(std::lround(p.z));
    };
    const Vec3 pts[4] = {a, b, c, d};
    const int orders[2][4] = {{0, 1, 2, 3}, {0, 3, 2, 1}};
    for (int attempt = 0; attempt < 2; ++attempt) {
      phys::Face f{};
      f.triangle = false;
      fill_v(f.v[0], pts[orders[attempt][0]]);
      fill_v(f.v[1], pts[orders[attempt][1]]);
      fill_v(f.v[3], pts[orders[attempt][2]]);
      fill_v(f.v[2], pts[orders[attempt][3]]);
      f.n[0] = static_cast<int16_t>(std::lround(n_yup.x * 4096.0f));
      f.n[1] = static_cast<int16_t>(std::lround(-n_yup.y * 4096.0f));
      f.n[2] = static_cast<int16_t>(std::lround(n_yup.z * 4096.0f));
      phys::CollisionWorld probe_w;
      probe_w.set_faces({f});
      const Vec3 cen = (a + b + c + d) * 0.25f;
      const phys::Vec3i cp{static_cast<int32_t>(std::lround(cen.x * 4096.0f)),
                           static_cast<int32_t>(std::lround(-cen.y * 4096.0f)),
                           static_cast<int32_t>(std::lround(cen.z * 4096.0f))};
      const phys::Vec3i off{f.n[0] * 16, f.n[1] * 16, f.n[2] * 16};
      phys::Hit h;
      if (probe_w.line(cp + off, cp - off, phys::Query::Bullet, &h)) {
        faces.push_back(f);
        return;
      }
    }
  };
  // Floor at y = 100
  add_quad_yup({-500, 100, -500}, {500, 100, -500}, {500, 100, 500}, {-500, 100, 500}, {0, 1, 0});
  if (with_roof) {
    add_quad_yup({-500, roof_y_yup, -500}, {-500, roof_y_yup, 500}, {500, roof_y_yup, 500}, {500, roof_y_yup, -500}, {0, -1, 0});
  }
  w.set_faces(std::move(faces));
  return w;
}

void test_mirror_matrix() {
  const float fy = 500.0f;
  const Mat4 m = mirror_matrix_y(fy);
  auto mul_pt = [&](Vec3 p) -> Vec3 {
    return {m.m[0] * p.x + m.m[4] * p.y + m.m[8] * p.z + m.m[12],
            m.m[1] * p.x + m.m[5] * p.y + m.m[9] * p.z + m.m[13],
            m.m[2] * p.x + m.m[6] * p.y + m.m[10] * p.z + m.m[14]};
  };
  const Vec3 floor_m = mul_pt({120.0f, 100.0f, -80.0f});
  CHECK_NEAR(floor_m.x, 120.0f, 1e-4f);
  CHECK_NEAR(floor_m.y, 900.0f, 1e-4f);
  CHECK_NEAR(floor_m.z, -80.0f, 1e-4f);
  const Vec3 plane_m = mul_pt({10.0f, fy, 20.0f});
  CHECK_NEAR(plane_m.y, fy, 1e-4f);
}

void test_flip_plane_detection() {
  const phys::CollisionWorld outdoor = make_world_with_optional_roof(false, 0.0f);
  const float fy_out = compute_flip_plane_y(outdoor, {0, 100, 0}, {0, 0, 1});
  CHECK_NEAR(fy_out, 100.0f + kDefaultFlipHeight, 1.0f);

  const phys::CollisionWorld indoor = make_world_with_optional_roof(true, 400.0f);
  const float fy_in = compute_flip_plane_y(indoor, {0, 100, 0}, {0, 0, 1});
  CHECK(fy_in <= 400.0f - kRoofClearance + 1.0f);
  CHECK(fy_in >= 100.0f + kMinFlipHeight - 1.0f);
}

void test_gravity_flip_and_camera_roll() {
  PlayerVerseState st;
  phys::SkaterState sk{};
  phys::Camera cam{};
  const float flip_y = 400.0f;

  // Flat ground ollie keeps 100% default THPS velocity & gravity (no boost, no air lift).
  sk.state = phys::kGround;
  sk.poly_normal = {0, -4096, 0};
  sk.pos = {0, -100 * 4096, 0};
  CHECK(!step_player_gravity(st, sk, flip_y, &cam));
  CHECK(!st.inverted);

  sk.state = phys::kInAir;
  sk.vel = {0, -25 * 4096, 0};
  CHECK(!step_player_gravity(st, sk, flip_y, &cam));
  CHECK(sk.vel.y == -25 * 4096);  // unchanged on flat-ground jump!

  // Now ride a sloped ramp (~35 deg) at moderate speed and launch -> boosted ramp air!
  sk.state = phys::kGround;
  sk.poly_normal = {0, -3350, -2350};
  sk.vel = {0, 0, 26 * 4096};
  CHECK(!step_player_gravity(st, sk, flip_y, &cam));
  CHECK(st.ramp_grace_ticks == kRampGraceTicks);

  sk.state = phys::kInAir;
  sk.vel = {0, -22 * 4096, 26 * 4096};
  const int32_t v_before = sk.vel.y;
  CHECK(!step_player_gravity(st, sk, flip_y, &cam));
  CHECK(sk.vel.y < v_before);              // strongly boosted upward launch off ramp!
  CHECK(-sk.vel.y >= 50 * 4096);           // enough to clear +350 units under default THPS gravity!
  // Subsequent air tick applies zero counter-gravity lift (default THPS gravity runs untouched).
  const int32_t v_after_launch = sk.vel.y;
  CHECK(!step_player_gravity(st, sk, flip_y, &cam));
  CHECK(sk.vel.y == v_after_launch);

  // Approach and cross flip_y = 400 while rising.
  sk.pos = {0, -408 * 4096, 0};
  sk.vel = {0, -25 * 4096, 0};
  cam.pos = {0, -360 * 4096, -150 * 4096};  // y_yup = 360 before flip
  cam.render.pos = {0, -360, -150};

  CHECK(step_player_gravity(st, sk, flip_y, &cam));
  CHECK(st.inverted);
  CHECK(st.flips == 1);
  CHECK(st.roll_ticks == kRollDurationTicks);
  CHECK(st.flip_cooldown == kFlipCooldownTicks);
  // Skater is now pulled downward toward the mirrored world's ground (positive PS1 vel.y) and reflected below flip_y locally.
  const float new_local_y = -static_cast<float>(sk.pos.y) / 4096.0f;
  CHECK_NEAR(new_local_y, 392.0f, 1.0f);
  CHECK(sk.vel.y >= 25 * 4096 + kFlipPushQ12);

  // Check C0 continuity of world camera Y right after flip: local cam Y reflected to 440 -> world cam Y = 2*400 - 440 = 360!
  const float cam_local_y = -static_cast<float>(cam.pos.y) / 4096.0f;
  CHECK_NEAR(cam_local_y, 440.0f, 1.0f);
  CamView local_cv;
  local_cv.pos = {0, cam_local_y, -150};
  local_cv.fwd = {0, 0, 1};
  const CamView wcam_start = compute_world_camera(local_cv, st, flip_y);
  CHECK_NEAR(wcam_start.pos.y, 360.0f, 1.0f);
  CHECK_NEAR(wcam_start.up.y, 1.0f, 0.05f);  // still upright at t = 0 of the roll

  // Halfway through the roll -> camera up is horizontal (~90 deg roll).
  st.roll_ticks = kRollDurationTicks / 2;
  const CamView wcam_mid = compute_world_camera(local_cv, st, flip_y);
  CHECK(std::fabs(wcam_mid.up.y) < 0.1f);
  CHECK(std::fabs(wcam_mid.up.x) > 0.9f);

  // Roll finishes -> camera is fully rotated 180 degrees upside-down (up.y = -1).
  st.roll_ticks = 0;
  const CamView wcam_end = compute_world_camera(local_cv, st, flip_y);
  CHECK_NEAR(wcam_end.up.y, -1.0f, 0.05f);

  // Cooldown blocks immediate re-flip; once expired, jumping past flip_y flips back to NORMAL.
  sk.pos = {0, -405 * 4096, 0};
  sk.vel = {0, -20 * 4096, 0};
  CHECK(!step_player_gravity(st, sk, flip_y, &cam));
  st.flip_cooldown = 0;
  CHECK(step_player_gravity(st, sk, flip_y, &cam));
  CHECK(!st.inverted);
  CHECK(st.flips == 2);
}

void test_skater_transform_and_input_swap() {
  PlayerVerseState st;
  st.inverted = true;
  st.roll_ticks = 0;

  // Two vertices: foot at y = 100, head at y = 176 (local pos at y = 100).
  std::vector<ThpsVertex> v(2);
  v[0].pos[0] = 0; v[0].pos[1] = 100.0f; v[0].pos[2] = 0;
  v[1].pos[0] = 0; v[1].pos[1] = 176.0f; v[1].pos[2] = 0;
  transform_skater_vertices(v, {0, 100.0f, 0}, {0, 0, 1}, st, 400.0f);
  // Under 180-degree roll in inverted world (flip_y = 400): foot sits at y = 700 (on ceiling floor), head hangs below at y = 624!
  CHECK_NEAR(v[0].pos[1], 700.0f, 0.5f);
  CHECK_NEAR(v[1].pos[1], 624.0f, 0.5f);
  CHECK(v[0].pos[1] > v[1].pos[1]);

  phys::Input in;
  in.left = true;
  in.right = false;
  in.hold_spin_l = true;
  in.analog_x = -80;
  adjust_input_for_inversion(st, in);
  CHECK(!in.left && in.right);
  CHECK(!in.hold_spin_l && in.hold_spin_r);
  CHECK(in.analog_x == 80);
}

}  // namespace

int main() {
  test_mirror_matrix();
  test_flip_plane_detection();
  test_gravity_flip_and_camera_roll();
  test_skater_transform_and_input_swap();
  std::printf("tonyverse_headless: %d checks, %d failures\n", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
