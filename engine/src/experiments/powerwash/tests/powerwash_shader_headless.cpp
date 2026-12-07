// THPS-Powerwash GLES 3.0 shader lint and offscreen draw smoke test (no disc, no window).
// Compiles kGrimeVert/kGrimeFrag (multi-stain), kSprayVert/kSprayFrag (spray + runoff), and
// kPhotoVert/kPhotoFrag (helicopter timelapse playback) in a real GLES 3.0 context via thps::build_program
// and verifies PowerwashGl renders multi-stain splots, clears them, captures helicopter photos, and plays them back.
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
#include "png.h"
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
      !check_es300_source("kSprayFrag", pw::kSprayFrag) ||
      !check_es300_source("kPhotoVert", pw::kPhotoVert) ||
      !check_es300_source("kPhotoFrag", pw::kPhotoFrag)) {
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
  const int W = 256, H = 144;
  if (!win.create("powerwash_shader_check", W, H, true, &err)) {
    std::fprintf(stderr, "FAIL: no GLES 3.0 context for powerwash shader check: %s\n", err.c_str());
    return 1;
  }

  // 2. Compile & link all 3 shader programs directly through thps::build_program.
  for (const auto& pair : std::vector<std::pair<const char*, const char*>>{
           {pw::kGrimeVert, pw::kGrimeFrag},
           {pw::kSprayVert, pw::kSprayFrag},
           {pw::kPhotoVert, pw::kPhotoFrag}}) {
    const GLuint prog = thps::build_program(pair.first, pair.second, &err);
    if (!prog) {
      std::fprintf(stderr, "FAIL: powerwash shader build_program: %s\n", err.c_str());
      win.destroy();
      return 1;
    }
    glDeleteProgram(prog);
  }

  // 3. Offscreen render test: multi-stain splots -> helicopter capture -> wash -> combo spray -> timelapse playback.
  thps::OffscreenTarget target;
  if (!target.create(W, H, &err)) {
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
  const float coords[4][3] = {{-220.0f, 0.0f, -220.0f}, {-220.0f, 0.0f, 220.0f}, {220.0f, 0.0f, 220.0f}, {220.0f, 0.0f, -220.0f}};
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
  thps::Mat4 vp;
  sim.compute_helicopter_camera(&cam, &vp, static_cast<float>(W) / static_cast<float>(H));

  auto render_once = [&](bool draw_photo) {
    glBindFramebuffer(GL_FRAMEBUFFER, target.fbo);
    glViewport(0, 0, W, H);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClearDepthf(1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    if (draw_photo) {
      pwgl.draw_timelapse_photo(0);
    } else {
      pwgl.draw(vp, cam, sim);
    }
    return target.read_rgba_top_first();
  };

  // Frame 1: ~70% multi-stain splots (Radioactive, Mud, Grime, Graffiti) + capture 0% helicopter photo!
  const std::vector<uint8_t> dirty_px = render_once(false);
  const size_t dirty_lit = count_lit_pixels(dirty_px);
  const bool cap_ok = pwgl.capture_helicopter_photo(nullptr, sim, 0);

  const char* dump_path = std::getenv("THPS_POWERWASH_STAIN_DUMP");
  if (dump_path && *dump_path) {
    thps::write_png(std::string(dump_path) + "/pw_stains_heli.png", dirty_px, W, H);
  }

  // Frame 2: timelapse playback draws the captured helicopter photo cleanly!
  const std::vector<uint8_t> photo_px = render_once(true);
  const size_t photo_lit = count_lit_pixels(photo_px);
  if (dump_path && *dump_path) {
    thps::write_png(std::string(dump_path) + "/pw_timelapse_frame.png", photo_px, W, H);
  }

  // Frame 3: wash entire floor -> stain pixels disappear!
  sim.wash_sphere({0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, false, 500.0f, 1.0f);
  const std::vector<uint8_t> clean_px = render_once(false);
  const size_t clean_lit = count_lit_pixels(clean_px);

  // Frame 4: re-dirty and emit combo-gated spray droplets + stream.
  sim.reset_dirt();
  pw::WashScoreInput combo;
  combo.combo_base = 1200;
  combo.combo_tricks = 3;
  sim.tick({0.0f, 30.0f, 0.0f}, {0, -4096, 0}, {0, 0, -4096}, {0, 0, 12 * 4096}, thps::phys::kGround, nullptr, true, 1.0f, combo);
  const std::vector<uint8_t> spray_px = render_once(false);
  const size_t spray_lit = count_lit_pixels(spray_px);
  const GLenum gl_err = glGetError();

  pwgl.release();
  target.destroy();
  win.destroy();

  if (gl_err != GL_NO_ERROR) {
    std::fprintf(stderr, "FAIL: GL error 0x%x during PowerwashGl::draw\n", gl_err);
    return 1;
  }
  if (!cap_ok || photo_lit < 1000) {
    std::fprintf(stderr, "FAIL: helicopter photo capture/timelapse playback failed (cap=%d lit=%zu)\n", cap_ok ? 1 : 0, photo_lit);
    return 1;
  }
  if (dirty_lit < 800) {
    std::fprintf(stderr, "FAIL: expected multi-stain splots to draw visible pixels (lit=%zu)\n", dirty_lit);
    return 1;
  }
  if (clean_lit >= dirty_lit / 4) {
    std::fprintf(stderr, "FAIL: expected washing floor to clear stain pixels (dirty=%zu clean=%zu)\n", dirty_lit, clean_lit);
    return 1;
  }
  if (spray_lit == 0) {
    std::fprintf(stderr, "FAIL: expected re-dirty + combo spray frame to draw visible pixels\n");
    return 1;
  }

  std::printf("powerwash shader GLES 3.0 check passed (dirty_px=%zu clean_px=%zu spray_px=%zu photo_px=%zu)\n",
              dirty_lit, clean_lit, spray_lit, photo_lit);
  return 0;
}
