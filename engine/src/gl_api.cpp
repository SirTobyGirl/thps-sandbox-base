#include "gl_api.h"

#if defined(_WIN32)
#include <SDL3/SDL.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define THPS_GL_DEF(ret, name, args) PFNTHPS_GL_##name thps_gl##name = nullptr;
THPS_GL_LIST(THPS_GL_DEF)
#undef THPS_GL_DEF

namespace {

using PFN_glClearDepth = void(THPS_GL_CALLP)(double);
PFN_glClearDepth g_glClearDepth_fallback = nullptr;

void THPS_GL_CALL clear_depthf_via_double(GLfloat d) {
  if (g_glClearDepth_fallback) g_glClearDepth_fallback(static_cast<double>(d));
}

void* load_proc(HMODULE opengl32, const char* name) {
  SDL_FunctionPointer p = SDL_GL_GetProcAddress(name);
  if (p) return reinterpret_cast<void*>(p);
  if (opengl32) return reinterpret_cast<void*>(GetProcAddress(opengl32, name));
  return nullptr;
}

}  // namespace

namespace thps {

bool gl_load_functions(std::string* err) {
  HMODULE opengl32 = GetModuleHandleA("opengl32.dll");
  if (!opengl32) opengl32 = LoadLibraryA("opengl32.dll");

#define THPS_GL_LOAD(ret, name, args)                                                              \
  thps_gl##name = reinterpret_cast<PFNTHPS_GL_##name>(load_proc(opengl32, "gl" #name));            \
  if (!thps_gl##name && std::string(#name) != "ClearDepthf") {                                     \
    if (err) *err = std::string("missing OpenGL ES 3.0 entry point: gl") + #name;                  \
    return false;                                                                                  \
  }
  THPS_GL_LIST(THPS_GL_LOAD)
#undef THPS_GL_LOAD

  if (!thps_glClearDepthf) {
    g_glClearDepth_fallback = reinterpret_cast<PFN_glClearDepth>(load_proc(opengl32, "glClearDepth"));
    if (!g_glClearDepth_fallback) {
      if (err) *err = "missing OpenGL entry point: glClearDepthf / glClearDepth";
      return false;
    }
    thps_glClearDepthf = clear_depthf_via_double;
  }
  return true;
}

}  // namespace thps
#endif  // _WIN32
