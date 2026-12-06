// THPS-Paint GLES 3.0 shader lint and offscreen draw smoke test (no disc, no window).
// Compiles kPaintVert / kPaintFrag in a real GLES 3.0 context via thps::build_program (per AGENTS.md Rule 2)
// and verifies PaintGl renders both a surface fluid splat and a falling fluid glob with zero GL errors.
#include <SDL3/SDL.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "camera_view.h"
#include "experiments/paint/paint_cans.h"
#include "experiments/paint/paint_fluid.h"
#include "experiments/paint/paint_gl.h"
#include "experiments/paint/paint_shader.h"
#include "gl_context.h"
#include "renderer.h"

namespace paint = thps::experiments::paint;

int main() {
  // 1. Static strict GLES 3.0 source checks (run even if THPS_SKIP_GL=1).
  const std::string vs(paint::kPaintVert);
  const std::string fs(paint::kPaintFrag);
  if (vs.rfind("#version 300 es", 0) != 0 || fs.rfind("#version 300 es", 0) != 0) {
    std::fprintf(stderr, "FAIL: paint shaders must start with #version 300 es\n");
    return 1;
  }
  for (const char* forbidden : {"gl_ClipDistance", "GL_BGRA", "gl_FragData", "#extension"}) {
    if (vs.find(forbidden) != std::string::npos || fs.find(forbidden) != std::string::npos) {
      std::fprintf(stderr, "FAIL: forbidden desktop/extension token '%s' in paint shaders\n", forbidden);
      return 1;
    }
  }

  if (const char* skip = std::getenv("THPS_SKIP_GL"); skip && std::string(skip) == "1") {
    std::puts("paint shader GL check skipped (THPS_SKIP_GL=1)");
    return 0;
  }
  if (!std::getenv("SDL_VIDEODRIVER")) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
  }

  std::string err;
  thps::GlWindow win;
  if (!win.create("paint_shader_check", 64, 64, true, &err)) {
    std::fprintf(stderr, "FAIL: no GLES 3.0 context for paint shader check: %s\n", err.c_str());
    return 1;
  }

  // 2. Compile and link directly through thps::build_program (same path as shader_check.cpp).
  const GLuint prog = thps::build_program(paint::kPaintVert, paint::kPaintFrag, &err);
  if (!prog) {
    std::fprintf(stderr, "FAIL: paint shader build_program: %s\n", err.c_str());
    win.destroy();
    return 1;
  }
  glDeleteProgram(prog);

  // 3. Render both a surface fluid coat splat and a falling fluid glob into an offscreen FBO.
  thps::OffscreenTarget target;
  if (!target.create(64, 64, &err)) {
    std::fprintf(stderr, "FAIL: offscreen target: %s\n", err.c_str());
    win.destroy();
    return 1;
  }

  paint::PaintGl pgl;
  if (!pgl.init(&err)) {
    std::fprintf(stderr, "FAIL: PaintGl::init: %s\n", err.c_str());
    target.destroy();
    win.destroy();
    return 1;
  }

  // Populate a synthetic floor + pour fluid onto it so both splats and active falling drops exist.
  thps::phys::CollisionWorld world;
  thps::phys::Face floor{};
  floor.v[0][0] = -500; floor.v[0][1] = 0; floor.v[0][2] =  500;
  floor.v[1][0] =  500; floor.v[1][1] = 0; floor.v[1][2] =  500;
  floor.v[2][0] = -500; floor.v[2][1] = 0; floor.v[2][2] = -500;
  floor.v[3][0] =  500; floor.v[3][1] = 0; floor.v[3][2] = -500;
  floor.n[1] = -4096;
  world.set_faces({floor});

  paint::FluidSim sim;
  paint::PaintCanManager cans;
  cans.init(world, {0.0f, 30.0f, 0.0f}, true);
  for (int t = 0; t < 6; ++t) {
    sim.tick({0.0f, 30.0f, static_cast<float>(t) * 12.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 12 * 4096},
             thps::phys::kGround, &world, true, 0);
  }

  if (sim.splat_count() == 0 || sim.drop_count() == 0) {
    std::fprintf(stderr, "FAIL: expected both splats and active drops (splats=%zu drops=%zu)\n",
                 sim.splat_count(), sim.drop_count());
    pgl.release();
    target.destroy();
    win.destroy();
    return 1;
  }

  glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
  glViewport(0, 0, 64, 64);
  glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
  glClearDepthf(1.0f);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

  thps::CamView cam;
  cam.pos = {0.0f, 70.0f, -60.0f};
  cam.fwd = thps::normalize(thps::Vec3{0.0f, -0.7f, 0.7f});
  cam.right = thps::normalize(thps::cross({0.0f, 1.0f, 0.0f}, cam.fwd));
  cam.up = thps::cross(cam.fwd, cam.right);
  const thps::Mat4 vp = thps::perspective(1.0472f, 1.0f, 4.0f, 10000.0f) * cam.view();

  pgl.draw(vp, cam, sim, &cans);
  // Exercise incremental glBufferSubData update path (add more splats & repaint) and clear path.
  for (int t = 6; t < 12; ++t) {
    sim.tick({0.0f, 30.0f, static_cast<float>(t) * 12.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 12 * 4096},
             thps::phys::kGround, &world, true, 3);
  }
  pgl.draw(vp, cam, sim, &cans);
  const GLenum gl_err = glGetError();
  const std::vector<uint8_t> px = target.read_rgba_top_first();
  sim.clear();
  pgl.draw(vp, cam, sim, &cans);
  const GLenum gl_err_clear = glGetError();
  size_t non_black = 0;
  for (size_t i = 0; i + 3 < px.size(); i += 4) {
    if (px[i] > 10 || px[i + 1] > 10 || px[i + 2] > 10) ++non_black;
  }

  pgl.release();
  target.destroy();
  win.destroy();

  if (gl_err != GL_NO_ERROR || gl_err_clear != GL_NO_ERROR) {
    std::fprintf(stderr, "FAIL: GL error 0x%x / 0x%x during PaintGl::draw\n", gl_err, gl_err_clear);
    return 1;
  }
  if (non_black == 0) {
    std::fprintf(stderr, "FAIL: PaintGl::draw rendered 0 visible fluid pixels (splats=%zu drops=%zu)\n",
                 sim.splat_count(), sim.drop_count());
    return 1;
  }
  std::printf("paint shader GLES 3.0 check passed (splats=%zu drops=%zu visible_px=%zu)\n",
              sim.splat_count(), sim.drop_count(), non_black);
  return 0;
}
