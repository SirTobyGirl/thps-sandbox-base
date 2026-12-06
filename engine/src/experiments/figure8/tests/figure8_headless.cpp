// Headless tests for THPS-Figure8: closed square-edged Figure-8 planet manifold, seamless gravity
// rotation (flat ground -> curled vertical wall -> jump falling INTO the wall -> up and over top
// crest -> backside wall -> underside), mesh generation + GLES 3.0 upload & render.
#include <cmath>
#include <cstdio>
#include <string>

#include "experiments/figure8/figure8_planet.h"
#include "gl_context.h"
#include "renderer.h"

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
using namespace thps::figure8;

void test_planet_profile_and_zones() {
  Figure8Planet planet;
  CHECK(planet.total_length() > 8000.0f);
  CHECK(planet.points().size() > 100);
  CHECK(planet.rails().size() >= 3);

  bool saw_ground = false, saw_curl = false, saw_wall = false, saw_crest = false, saw_back = false, saw_under = false;
  float min_w = 1e9f, max_w = 0.0f;
  for (const ProfilePoint& p : planet.points()) {
    CHECK_NEAR(std::hypot(p.ny, p.nz), 1.0f, 0.02f);
    CHECK_NEAR(std::hypot(p.ty, p.tz), 1.0f, 0.02f);
    min_w = std::min(min_w, p.half_w);
    max_w = std::max(max_w, p.half_w);
    switch (p.zone) {
      case Zone::LowerGround: saw_ground = true; break;
      case Zone::CurlUp: saw_curl = true; break;
      case Zone::FrontWall: saw_wall = true; break;
      case Zone::TopCrest: saw_crest = true; break;
      case Zone::BacksideWall: saw_back = true; break;
      case Zone::Underside: saw_under = true; break;
    }
  }
  CHECK(saw_ground && saw_curl && saw_wall && saw_crest && saw_back && saw_under);
  CHECK(max_w - min_w > 180.0f);  // pinched square-8 waist vs wide square lobes
}

void test_full_planet_ride_and_wall_jump() {
  Figure8Planet planet;
  PlanetSkaterState st;
  reset_planet_skater(st, planet, 0.0f);
  CHECK(st.zone == Zone::LowerGround);
  CHECK_NEAR(st.up.y, 1.0f, 0.02f);

  // Push forward: ride seamlessly off lower flat ground -> curl up -> climb vertical wall!
  phys::Input push;
  push.up = true;
  bool reached_wall = false, jumped_on_wall = false, landed_back_on_wall = false;
  bool reached_crest = false, reached_backside = false, reached_underside = false;

  for (int t = 0; t < 420; ++t) {
    phys::Input in = push;
    // Once on the vertical front wall, charge and release a jump to verify gravity pulls us BACK INTO THE WALL!
    if (st.zone == Zone::FrontWall && st.grounded && !jumped_on_wall) {
      reached_wall = true;
      if (t % 2 == 0) in.ollie = true;
      else {
        in.ollie = false;
        in.flip = true;
      }
    }
    const bool was_air = !st.grounded;
    step_planet_skater(st, planet, in);
    if (reached_wall && !jumped_on_wall && !st.grounded) {
      jumped_on_wall = true;
      // On the front vertical wall (normal = -Z), jumping pushes us toward -Z (off the wall).
      CHECK(st.vel.z < -10.0f);
    }
    if (jumped_on_wall && !landed_back_on_wall && was_air && st.grounded) {
      landed_back_on_wall = true;
      // Gravity bent horizontally (+Z) pulled us cleanly back onto the wall (or crest right above)!
      CHECK(st.zone == Zone::FrontWall || st.zone == Zone::TopCrest);
    }
    if (st.zone == Zone::TopCrest) reached_crest = true;
    if (st.zone == Zone::BacksideWall) reached_backside = true;
    if (st.zone == Zone::Underside) reached_underside = true;
  }

  CHECK(reached_wall);
  CHECK(jumped_on_wall);
  CHECK(landed_back_on_wall);
  CHECK(reached_crest);
  CHECK(reached_backside);
  CHECK(reached_underside);
  std::printf("figure8 ride: reached wall=%d wall_jump_land=%d crest=%d backside=%d underside=%d\n",
              reached_wall, landed_back_on_wall, reached_crest, reached_backside, reached_underside);
}

void test_planet_mesh_and_gl() {
  Figure8Planet planet;
  const Renderer::CustomMesh mesh = build_planet_mesh(planet, nullptr);
  CHECK(!mesh.vertices.empty());
  CHECK(mesh.indices.size() >= 1000);
  CHECK(mesh.textures.size() == 4);
  CHECK(!mesh.batches.empty());

  GlWindow win;
  std::string err;
  if (!win.create("figure8_test", 128, 128, true, &err)) {
    std::printf("SKIP GL figure8 draw check: no GLES 3.0 context (%s)\n", err.c_str());
    return;
  }
  Renderer r;
  CHECK(r.init(&err));
  CHECK(r.upload_custom_level(mesh, &err));

  OffscreenTarget tgt;
  CHECK(tgt.create(128, 128, &err));
  glBindFramebuffer(GL_FRAMEBUFFER, tgt.fbo);
  glViewport(0, 0, 128, 128);
  glClearColor(0.02f, 0.03f, 0.06f, 1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  PlanetSkaterState st;
  reset_planet_skater(st, planet, 0.0f);
  const CamView cv = planet_camera_view(st);
  const Mat4 vp = perspective(cv.vfov, 1.0f, 8.0f, 400000.0f) * cv.view();
  r.draw(vp, RenderSettings{});
  CHECK(glGetError() == GL_NO_ERROR);

  const auto px = tgt.read_rgba_top_first();
  int lit = 0;
  for (size_t i = 0; i < px.size(); i += 4) {
    if (px[i] > 18 || px[i + 1] > 18 || px[i + 2] > 28) ++lit;
  }
  CHECK(lit > 1000);
  std::printf("figure8 GL render: %zu tris, %d lit pixels, GL error 0x%x\n", mesh.indices.size() / 3, lit, glGetError());

  tgt.destroy();
  r.release();
  win.destroy();
}

}  // namespace

int main() {
  test_planet_profile_and_zones();
  test_full_planet_ride_and_wall_jump();
  test_planet_mesh_and_gl();
  std::printf("figure8_headless: %d checks, %d failures\n", g_checks, g_fails);
  return g_fails ? 1 : 0;
}
