// GLES 3.0 shader lint: compiles and links every embedded shader in a real GLES 3.0 context and rejects desktop-only constructs.
// Exit codes: 0 = compiled and linked, 1 = shader error, 2 = no GLES 3.0 context available.
#include <cstdio>
#include <string>

#include "gl_context.h"
#include "renderer.h"
#include "shaders_embedded.h"
#include "warehouse_plus_shader.h"

int main() {
  std::string err;
  thps::GlWindow win;
  if (!win.create("shader_check", 64, 64, true, &err)) {
    std::fprintf(stderr, "no GLES 3.0 context: %s\n", err.c_str());
    return 2;
  }
  std::printf("GL_VERSION: %s\nGL_SHADING_LANGUAGE_VERSION: %s\n", glGetString(GL_VERSION), glGetString(GL_SHADING_LANGUAGE_VERSION));
  GLuint p = thps::build_program(thps::shaders::kLevelVert, thps::shaders::kLevelFrag, &err);
  GLuint d = p ? thps::build_program(thps::shaders::kDebugVert, thps::shaders::kDebugFrag, &err) : 0;
  GLuint t = d ? thps::build_program(thps::shaders::kTextVert, thps::shaders::kTextFrag, &err) : 0;
  GLuint ws = t ? thps::build_program(thps::whp_shaders::kShadowVert, thps::whp_shaders::kShadowFrag, &err) : 0;
  GLuint wl = ws ? thps::build_program(thps::whp_shaders::kLitVert, thps::whp_shaders::kLitFrag, &err) : 0;
  GLuint wb = wl ? thps::build_program(thps::whp_shaders::kBeamVert, thps::whp_shaders::kBeamFrag, &err) : 0;
  GLuint wf = wb ? thps::build_program(thps::whp_shaders::kFireVert, thps::whp_shaders::kFireFrag, &err) : 0;
  // Strict GLES 3.0: no clip-distance outputs in any shader (the level shader clips in the fragment stage).
  bool strict = true;
  for (const char* src : {thps::shaders::kLevelVert, thps::shaders::kLevelFrag, thps::shaders::kDebugVert, thps::shaders::kDebugFrag,
                          thps::shaders::kTextVert, thps::shaders::kTextFrag, thps::whp_shaders::kShadowVert, thps::whp_shaders::kShadowFrag,
                          thps::whp_shaders::kLitVert, thps::whp_shaders::kLitFrag, thps::whp_shaders::kBeamVert, thps::whp_shaders::kBeamFrag,
                          thps::whp_shaders::kFireVert, thps::whp_shaders::kFireFrag})
    if (std::string(src).find("gl_ClipDistance") != std::string::npos) strict = false;
  thps::Renderer r;
  std::string rerr;
  const bool renderer_ok = r.init(&rerr);
  const GLenum ge = glGetError();
  r.release();
  win.destroy();
  if (!p || !d || !t || !ws || !wl || !wb || !wf) {
    std::fprintf(stderr, "shader error: %s\n", err.c_str());
    return 1;
  }
  if (!strict || !renderer_ok || ge != GL_NO_ERROR) {
    std::fprintf(stderr, "renderer check failed (strict GLES 3.0 %d, renderer init %d: %s, GL error 0x%x)\n", strict, renderer_ok, rerr.c_str(), ge);
    return 1;
  }
  std::puts("level + debug + text + warehouse_plus shaders OK; strict GLES 3.0 (no gl_ClipDistance); renderer initialised");
  return 0;
}
