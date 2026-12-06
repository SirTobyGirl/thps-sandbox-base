// THPS-Powerwash GLES 3.0 shader lint and offscreen draw smoke test (no disc, no window).
// Compiles kGrimeVert/kGrimeFrag and kSprayVert/kSprayFrag in a real GLES 3.0 context via thps::build_program
// (per AGENTS.md Rule 2) and verifies PowerwashGl renders brown/grey grime, clears it when washed, and renders water spray.
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "camera_view.h"
#include "experiments/powerwash/powerwash_gl.h"
#include "experiments/powerwash/powerwash_shader.h"
#include "experiments/powerwash/powerwash_sim.h"
#include "gl_context.h"
#include "renderer.h"

namespace pw = thps::experiments::powerwash;

namespace {

bool check_es300_source(const char* label, const char* src) {
  const std::string s(src);
  if (s.rfind("#version 300 es", 0) != 0) {
    std::fprintf(stderr, "FAIL: %s must start with #version 300 es\n", label);
    return false;
  }
  for (const char* forbidden : {"gl_ClipDistance", "GL_BGRA", "gl_FragData", "#extension"}) {
    if (s.find(forbidden) != std::string::npos) {
      std::fprintf(stderr, "FAIL: forbidden token '%s' in %s\n", forbidden, label);
      return false;
    }
  }
  return true;
}

size_t count_lit_pixels(const std::vector<uint8_t>& px) {
  size_t n = 0;
  for (size_t i = 0; i + 3 < px.size(); i += 4) {
    if (px[i] > 10 || px[i + 1] > 10 || px[i + 2] > 10) ++n;
  }
  return n;
}

}  // namespace

int main() {
  // 1. Static strict GLES 3.0 checks (always run even if THPS_SKIP_GL=1).
  if (!check_es300_source("kGrimeVert", pw::kGrimeVert) ||
      !check_es300_source("kGrimeFrag", pw::kGrimeFrag) ||
      !check_es300_source("kSprayVert", pw::kSprayVert) ||
      !check_es300_source("kSprayFrag", pw::kSprayFrag)) {
    return 1;
  }

  if (const char* skip = std::getenv("THPS_SKIP_GL"); skip && std::string(skip) == "1") {
    std::puts("powerwash shader GL check skipped (THPS_SKIP_GL=1)");
    return 0;
  }
  if (!std::getenv("SDL_VIDEODRIVER")) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  }

  std::string err;
  thps::GlWindow win;
  if (!win.create("powerwash_shader_check", 64, 64, true, &err)) {
    std::fprintf(stderr, "FAIL: no GLES 3.0 context for powerwash shader check: %s\n", err.c_str());
    return 1;
  }

  // 2. Compile & link both shader programs directly through thps::build_program.
  const GLuint p_grime = thps::build_program(pw::kGrimeVert, pw::kGrimeFrag, &err);
  if (!p_grime) {
    std::fprintf(stderr, "FAIL: powerwash grime shader build_program: %s\n", err.c_str());
    win.destroy();
    return 1;
  }
  glDeleteProgram(p_grime);

  const GLuint p_spray = thps::build_program(pw::kSprayVert, pw::kSprayFrag, &err);
  if (!p_spray) {
    std::fprintf(stderr, "FAIL: powerwash spray shader build_program: %s\n", err.c_str());
    win.destroy();
    return 1;
  }
  glDeleteProgram(p_spray);

  // 3. Offscreen render test: dirty floor -> wash center -> verify grime clears + water spray draws cleanly.
  thps::OffscreenTarget target;
  if (!target.create(64, 64, &err)) {
    std::fprintf(stderr, "FAIL: offscreen target: %s\n", err.c_str());
    win.destroy();
    return 1;
  }

  pw::PowerwashGl pwgl;
  if (!pwgl.init(&err)) {
    std::fprintf(stderr, "FAIL: PowerwashGl::init: %s\n", err.c_str());
    target.destroy();
    win.destroy();
    return 1;
  }

  // Synthetic CW floor at y = 0 in left-handed Y-up (+Y outward).
  std::vector<ThpsVertex> verts(4);
  const float coords[4][3] = {{-200.0f, 0.0f, -200.0f}, {-200.0f, 0.0f, 200.0f}, {200.0f, 0.0f, 200.0f}, {200.0f, 0.0f, -200.0f}};
  for (int i = 0; i < 4; ++i) {
    verts[static_cast<size_t>(i)].pos[0] = coords[i][0];
    verts[static_cast<size_t>(i)].pos[1] = coords[i][1];
    verts[static_cast<size_t>(i)].pos[2] = coords[i][2];
    verts[static_cast<size_t>(i)].rgba[3] = 255;
  }
  const std::vector<uint32_t> indices = {0, 1, 2, 0, 2, 3};
  ThpsBatch batch{};
  batch.first_index = 0;
  batch.index_count = 6;
  batch.texture = -1;
  batch.blend = THPS_BLEND_OPAQUE;
  const std::vector<ThpsBatch> batches = {batch};

  pw::PowerwashSim sim;
  sim.build_from_mesh(verts, indices, batches);

  thps::CamView cam;
  cam.pos = {0.0f, 120.0f, -90.0f};
  cam.fwd = thps::normalize(thps::Vec3{0.0f, -0.8f, 0.6f});
  cam.right = thps::normalize(thps::cross({0.0f, 1.0f, 0.0f}, cam.fwd));
  cam.up = thps::cross(cam.fwd, cam.right);
  const thps::Mat4 vp = thps::perspective(1.0472f, 1.0f, 4.0f, 10000.0f) * cam.view();

  auto render_once = [&]() {
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glViewport(0, 0, 64, 64);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    pwgl.draw(vp, cam, sim);
    return target.read_rgba_top_first();
  };

  // Frame 1: 100% dirty floor should paint substantial brown/grey grime pixels.
  const std::vector<uint8_t> dirty_px = render_once();
  const size_t dirty_lit = count_lit_pixels(dirty_px);

  // Frame 2: wash entire visible area cleanly (no spray drops yet) -> grime pixels must disappear!
  sim.wash_sphere({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, false, 350.0f, 1.0f);
  const std::vector<uint8_t> clean_px = render_once();
  const size_t clean_lit = count_lit_pixels(clean_px);

  // Frame 3: re-dirty and emit water spray droplets via tick() to exercise spray shader path too.
  sim.reset_dirt();
  sim.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 12 * 4096}, thps::phys::kGround, nullptr, true, 1.0f);
  const std::vector<uint8_t> spray_px = render_once();
  const size_t spray_lit = count_lit_pixels(spray_px);
  const GLenum gl_err = glGetError();

  pwgl.release();
  target.destroy();
  win.destroy();

  if (gl_err != GL_NO_ERROR) {
    std::fprintf(stderr, "FAIL: GL error 0x%x during PowerwashGl::draw\n", gl_err);
    return 1;
  }
  if (dirty_lit < 200) {
    std::fprintf(stderr, "FAIL: expected dirty floor to draw visible grime (lit=%zu)\n", dirty_lit);
    return 1;
  }
  if (clean_lit >= dirty_lit / 4) {
    std::fprintf(stderr, "FAIL: expected washing floor to clear grime pixels (dirty=%zu clean=%zu)\n", dirty_lit, clean_lit);
    return 1;
  }
  if (spray_lit == 0) {
    std::fprintf(stderr, "FAIL: expected re-dirty + spray frame to draw visible pixels\n");
    return 1;
  }

  std::printf("powerwash shader GLES 3.0 check passed (dirty_px=%zu clean_px=%zu spray_px=%zu)\n",
              dirty_lit, clean_lit, spray_lit);
  return 0;
}
