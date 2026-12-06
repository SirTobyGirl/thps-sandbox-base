// SDL3 window + OpenGL ES 3.0 context helper shared by the viewer and tools.
#pragma once
#include <SDL3/SDL.h>

#include <string>

#include "gl_api.h"

namespace thps {

struct GlWindow {
  SDL_Window* window = nullptr;
  SDL_GLContext context = nullptr;

  // Creates a GLES 3.0 context. `hidden` windows are used for screenshots/tests.
  bool create(const char* title, int width, int height, bool hidden, std::string* err) {
    if (!SDL_Init(SDL_INIT_VIDEO)) {
      if (err) *err = std::string("SDL_Init: ") + SDL_GetError();
      return false;
    }
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_WindowFlags flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY;
    if (hidden) flags |= SDL_WINDOW_HIDDEN;
    window = SDL_CreateWindow(title, width, height, flags);
    if (!window) {
      if (err) *err = std::string("SDL_CreateWindow: ") + SDL_GetError();
      return false;
    }
    context = SDL_GL_CreateContext(window);
#if defined(_WIN32)
    // Some Windows GPU drivers omit WGL_EXT_create_context_es2_profile; fall back to Core 3.3 (ARB_ES3_compatibility).
    if (!context) {
      SDL_DestroyWindow(window);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
      SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
      window = SDL_CreateWindow(title, width, height, flags);
      if (window) context = SDL_GL_CreateContext(window);
    }
#endif
    if (!context) {
      if (err) *err = std::string("SDL_GL_CreateContext (GLES 3.0): ") + SDL_GetError();
      return false;
    }
    SDL_GL_MakeCurrent(window, context);
    if (!gl_load_functions(err)) {
      destroy();
      return false;
    }
    return true;
  }

  void destroy() {
    if (context) SDL_GL_DestroyContext(context);
    if (window) SDL_DestroyWindow(window);
    context = nullptr;
    window = nullptr;
    SDL_Quit();
  }
};

}  // namespace thps
