// Headless GLES 3.0 check for Ghosts: verifies strict GLSL ES 3.00 shaders compile & link in a real ES 3.0 context
// and that GhostRenderer draws tinted translucent ghosts into an offscreen framebuffer with zero GL errors.
// Exits 0 with a SKIP line when no GLES 3.0 context exists on the host.
#include <cstdio>
#include <string>
#include <vector>

#include "experiments/ghosts/ghost_render.h"
#include "experiments/ghosts/ghost_shaders.h"
#include "experiments/ghosts/ghost_sim.h"
#include "gl_context.h"
#include "renderer.h"
#include "vmath.h"

int main() {
  std::string err;
  thps::GlWindow win;
  if (!win.create("ghosts_gl_headless", 64, 64, true, &err)) {
    std::printf("SKIP: no GLES 3.0 context (%s)\n", err.c_str());
    return 0;
  }

  using namespace thps::experiments::ghosts;

  const GLuint prog = thps::build_program(kGhostVert, kGhostFrag, &err);
  std::string solid_err;
  const GLuint solid_prog = thps::build_program(kGhostSolidVert, kGhostSolidFrag, &solid_err);
  bool strict = true;
  for (const char* src : {kGhostVert, kGhostFrag, kGhostSolidVert, kGhostSolidFrag}) {
    const std::string s(src);
    if (s.find("#version 300 es") != 0) strict = false;
    if (s.find("gl_ClipDistance") != std::string::npos) strict = false;
    if (s.find("gl_FragData") != std::string::npos) strict = false;
  }
  if (prog) glDeleteProgram(prog);
  if (solid_prog) glDeleteProgram(solid_prog);

  bool draw_ok = false;
  size_t lit_pixels = 0;
  GLenum gl_err = GL_NO_ERROR;
  {
    GhostRenderer gr;
    std::string gerr;
    thps::OffscreenTarget target;
    std::string terr;
    if (gr.init(nullptr, &gerr) && target.create(64, 64, &terr)) {
      glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
      glViewport(0, 0, 64, 64);
      glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

      GhostPose p0{};
      p0.pos = {0.0f, 0.0f, 0.0f};
      p0.has_body_mat = false;
      p0.yaw = 0.4f;
      GhostSim::tint_for_wave(0, p0.tint);
      p0.alpha = 0.65f;

      GhostPose p1{};
      p1.pos = {18.0f, 0.0f, -12.0f};
      p1.has_body_mat = false;
      p1.yaw = -0.5f;
      GhostSim::tint_for_wave(1, p1.tint);
      p1.alpha = 0.65f;

      const thps::Vec3 cam_pos{0.0f, 20.0f, 120.0f};
      const thps::Mat4 view = thps::view_from(cam_pos, {0.0f, -0.15f, -1.0f});
      const thps::Mat4 proj = thps::perspective(1.0f, 1.0f, 4.0f, 2000.0f);
      gr.draw({p0, p1}, proj * view, cam_pos);

      gl_err = glGetError();
      const std::vector<uint8_t> px = target.read_rgba_top_first();
      for (size_t i = 0; i + 3 < px.size(); i += 4) {
        if (px[i] > 4 || px[i + 1] > 4 || px[i + 2] > 4) ++lit_pixels;
      }

      // Also verify solid RegularSkater mode renders cleanly with zero GL errors.
      glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
      gr.set_visual_mode(GhostVisualMode::RegularSkater);
      gr.draw({p0, p1}, proj * view, cam_pos);
      const GLenum gl_err_solid = glGetError();
      size_t solid_pixels = 0;
      const std::vector<uint8_t> spx = target.read_rgba_top_first();
      for (size_t i = 0; i + 3 < spx.size(); i += 4) {
        if (spx[i] > 4 || spx[i + 1] > 4 || spx[i + 2] > 4) ++solid_pixels;
      }
      if (gl_err == GL_NO_ERROR) gl_err = gl_err_solid;
      draw_ok = (gl_err == GL_NO_ERROR) && (lit_pixels > 20) && (solid_pixels > 20);
      target.destroy();
      gr.release();
    } else {
      std::fprintf(stderr, "GhostRenderer/OffscreenTarget init failed: %s / %s\n", gerr.c_str(), terr.c_str());
    }
  }

  win.destroy();

  if (!prog || !solid_prog) {
    std::fprintf(stderr, "ghost shader compile/link error: %s / %s\n", err.c_str(), solid_err.c_str());
    return 1;
  }
  if (!strict || !draw_ok) {
    std::fprintf(stderr, "ghosts_gl_headless failed (strict=%d draw_ok=%d lit_pixels=%zu gl_err=0x%x)\n", strict ? 1 : 0, draw_ok ? 1 : 0,
                 lit_pixels, gl_err);
    return 1;
  }

  std::printf("ghosts_gl_headless OK: strict GLES 3.0 shaders compiled/linked, %zu translucent ghost pixels drawn\n", lit_pixels);
  return 0;
}
