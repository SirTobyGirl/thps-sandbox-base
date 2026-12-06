// THPS + Portals, rendering in a real GLES 3.0 context: the portal shaders compile and link, no shader uses the desktop-only clip-distance
// built-ins (the level shader clips in the fragment stage), the offscreen targets are complete framebuffers, and a linked pair renders its views
// without a GL error. Exit 0 with a SKIP line when no ES 3.0 context exists (a machine with no GPU / no offscreen driver).
#include <cstdio>
#include <string>

#include "experiments/portal/portal.h"
#include "experiments/portal/portal_render.h"
#include "experiments/portal/portal_shaders.h"
#include "gl_context.h"
#include "renderer.h"
#include "shaders_embedded.h"

int main() {
  std::string err;
  thps::GlWindow win;
  if (!win.create("portal_gl_headless", 64, 64, true, &err)) {
    std::printf("SKIP: no GLES 3.0 context (%s)\n", err.c_str());
    return 0;
  }
  using namespace thps::experiments::portal;
  const GLuint prog = thps::build_program(kPortalVert, kPortalFrag, &err);
  bool strict = true;
  for (const char* src : {kPortalVert, kPortalFrag}) {
    if (std::string(src).find("gl_ClipDistance") != std::string::npos) strict = false;
    if (std::string(src).find("#version 300 es") != 0) strict = false;
  }
  const bool clip_ok = std::string(thps::shaders::kLevelFrag).find("u_clip_plane") != std::string::npos &&
                       std::string(thps::shaders::kLevelFrag).find("discard") != std::string::npos;
  bool views_ok = false;
  {
    thps::PortalRenderer pr;
    std::string perr;
    if (pr.init(&perr)) {
      thps::phys::PortalSet ps;  // Blue and Orange side by side in scene 1, seen from the front
      ps.place_free(thps::phys::PortalId::Blue, 1, {-150.0, 0, 0}, {0, 0, 1}, nullptr);
      ps.place_free(thps::phys::PortalId::Orange, 1, {150.0, 0, 0}, {0, 0, 1}, nullptr);
      thps::Renderer r;
      std::string rerr;
      if (r.init(&rerr)) {
        thps::CamView cam;
        cam.pos = {0, 100, 400};
        cam.fwd = {0, 0, -1};
        cam.right = {-1, 0, 0};
        const int n = pr.render_views(ps, 1, cam, thps::perspective(1.0f, 1.0f, 8.0f, 4000.0f), 128, 128, [&](int, thps::PortalRenderer::SceneView* sv) { sv->gpu = &r; return true; });
        const GLenum ge = glGetError();
        std::printf("portal views rendered: %d, targets complete: %d, GL error 0x%x\n", n, pr.targets_complete() ? 1 : 0, ge);
        views_ok = n == 2 && pr.targets_complete() && ge == GL_NO_ERROR;

        // Recursive portal-in-portal test: facing Blue & Orange portals so looking into Blue sees Blue inside Orange recursively.
        thps::phys::PortalSet ps_rec;
        ps_rec.place_free(thps::phys::PortalId::Blue, 1, {0, 0, -250.0}, {0, 0, 1}, nullptr);
        ps_rec.place_free(thps::phys::PortalId::Orange, 1, {0, 0, 250.0}, {0, 0, -1}, nullptr);
        thps::CamView rcam;
        rcam.pos = {0, 145, 50};
        rcam.fwd = {0, 0, -1};
        rcam.right = {-1, 0, 0};
        const int nr = pr.render_views(ps_rec, 1, rcam, thps::perspective(1.0f, 1.0f, 8.0f, 8000.0f), 128, 128,
                                       [&](int, thps::PortalRenderer::SceneView* sv) { sv->gpu = &r; return true; });
        const GLenum ge_rec = glGetError();
        std::printf("recursive portal views: %d, max_depth_reached: %d (expected %d), targets complete: %d, GL error 0x%x\n",
                    nr, pr.max_depth_reached(), thps::PortalRenderer::kMaxDepth - 1, pr.targets_complete() ? 1 : 0, ge_rec);
        views_ok = views_ok && nr == 1 && pr.max_depth_reached() == thps::PortalRenderer::kMaxDepth - 1 &&
                   pr.targets_complete() && ge_rec == GL_NO_ERROR;
        r.release();
      }
    }
  }
  win.destroy();
  if (!prog) { std::fprintf(stderr, "portal shader error: %s\n", err.c_str()); return 1; }
  if (!strict || !clip_ok || !views_ok) {
    std::fprintf(stderr, "portal rendering check failed (strict GLES 3.0 %d, level clip plane %d, views %d)\n", strict, clip_ok, views_ok);
    return 1;
  }
  std::puts("portal shaders OK (strict GLES 3.0); fragment-shader clip plane; offscreen targets complete; views rendered");
  return 0;
}
