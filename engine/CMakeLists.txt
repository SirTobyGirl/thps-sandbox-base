# THPS sandbox engine: SDL3 + GLES 3.0 viewer, deterministic skater physics, collision, sound and HUD.
option(THPS_FETCH_SDL3 "Fetch SDL3 via FetchContent if not found on the system" OFF)
set(THPS_SDL3_SOURCE_DIR "" CACHE PATH "Local SDL3 source directory (for Android / offline builds)")

if(THPS_SDL3_SOURCE_DIR)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  add_subdirectory("${THPS_SDL3_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/sdl3-build" EXCLUDE_FROM_ALL)
elseif(THPS_FETCH_SDL3)
  include(FetchContent)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  set(SDL_TESTS OFF CACHE BOOL "" FORCE)
  set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(
    SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG release-3.2.10
    GIT_SHALLOW TRUE)
  FetchContent_MakeAvailable(SDL3)
else()
  find_package(SDL3 CONFIG REQUIRED)
endif()

set(GLES3_EXTRA_FLAGS "")
if(WIN32)
  set(THPS_GL_LIBS opengl32)
elseif(ANDROID)
  set(THPS_GL_LIBS GLESv3 EGL log android)
else()
  find_library(GLES3_LIBRARY NAMES GLESv2 GLESv3 REQUIRED)
  set(THPS_GL_LIBS ${GLES3_LIBRARY})
  # Some toolchains do not search the host /usr/include. Append it as a last resort (-idirafter) so GLES3 headers resolve without
  # shadowing the toolchain's own headers.
  include(CheckIncludeFileCXX)
  check_include_file_cxx("GLES3/gl3.h" HAVE_GLES3_HEADERS)
  if(NOT HAVE_GLES3_HEADERS)
    find_path(GLES3_INCLUDE_DIR GLES3/gl3.h PATHS /usr/include /usr/local/include REQUIRED)
    set(GLES3_EXTRA_FLAGS "SHELL:-idirafter ${GLES3_INCLUDE_DIR}")
  endif()
endif()

# Embed shaders/*.vert|frag into a generated header so the viewer has no runtime file dependency.
set(SHADER_DIR ${CMAKE_SOURCE_DIR}/shaders)
set(SHADER_HEADER ${CMAKE_CURRENT_BINARY_DIR}/generated/shaders_embedded.h)
file(READ ${SHADER_DIR}/level.vert SHADER_LEVEL_VERT)
file(READ ${SHADER_DIR}/level.frag SHADER_LEVEL_FRAG)
file(READ ${SHADER_DIR}/debug.vert SHADER_DEBUG_VERT)
file(READ ${SHADER_DIR}/debug.frag SHADER_DEBUG_FRAG)
file(READ ${SHADER_DIR}/text.vert SHADER_TEXT_VERT)
file(READ ${SHADER_DIR}/text.frag SHADER_TEXT_FRAG)
file(WRITE ${SHADER_HEADER}
"// Generated from shaders/*. DO NOT EDIT.\n#pragma once\nnamespace thps::shaders {\n"
"inline constexpr const char* kLevelVert = R\"GLSL(${SHADER_LEVEL_VERT})GLSL\";\n"
"inline constexpr const char* kLevelFrag = R\"GLSL(${SHADER_LEVEL_FRAG})GLSL\";\n"
"inline constexpr const char* kDebugVert = R\"GLSL(${SHADER_DEBUG_VERT})GLSL\";\n"
"inline constexpr const char* kDebugFrag = R\"GLSL(${SHADER_DEBUG_FRAG})GLSL\";\n"
"inline constexpr const char* kTextVert = R\"GLSL(${SHADER_TEXT_VERT})GLSL\";\n"
"inline constexpr const char* kTextFrag = R\"GLSL(${SHADER_TEXT_FRAG})GLSL\";\n}\n")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${SHADER_DIR}/level.vert ${SHADER_DIR}/level.frag
  ${SHADER_DIR}/debug.vert ${SHADER_DIR}/debug.frag ${SHADER_DIR}/text.vert ${SHADER_DIR}/text.frag)

# Deterministic skater physics (no GL, no SDL). Compiled without FMA contraction so the few floating-point steps (rail query only)
# are identical across compilers.
add_library(thps_physics STATIC
  src/physics/fixed.cpp
  src/physics/collision.cpp
  src/physics/skater.cpp
  src/physics/props.cpp
  src/physics/pose.cpp
  src/physics/scoring.cpp
  src/physics/particles.cpp
  src/physics/hud.cpp
  src/physics/sfx_events.cpp
  src/physics/camera.cpp)
target_include_directories(thps_physics PUBLIC src)
target_compile_options(thps_physics PRIVATE ${THPS_PHYS_FLAGS})

add_library(thps_engine_core STATIC
  src/gl_api.cpp
  src/png.cpp
  src/scene.cpp
  src/character.cpp
  src/skate_session.cpp
  src/hud_draw.cpp
  src/gamepad.cpp
  src/scene_objects.cpp
  src/audio/mixer.cpp
  src/audio/audio_out.cpp
  src/video_recorder.cpp
  src/video_replay.cpp
  src/start_menu.cpp
  src/warehouse_plus.cpp
  src/renderer.cpp)
target_include_directories(thps_engine_core PUBLIC src ${CMAKE_CURRENT_BINARY_DIR}/generated)
target_link_libraries(thps_engine_core PUBLIC thps_engine thps_physics SDL3::SDL3 ${THPS_GL_LIBS})
target_compile_options(thps_engine_core PUBLIC ${GLES3_EXTRA_FLAGS})
target_compile_options(thps_engine_core PRIVATE ${THPS_WARN_FLAGS})

# Experiments: one folder per experiment, src/experiments/<name>/. Every .cpp directly in that folder is compiled into an object library
# `exp_<name>` that the viewer links, so its THPS_REGISTER_EXPERIMENT registration is never dropped by the linker (see
# src/experiments/experiment_hook.h). Every tests/*_headless.cpp inside the folder becomes a ctest executable `exp_<name>_<test>` that links
# the same objects. Core engine files never need to change.
set(THPS_EXPERIMENT_OBJECTS "")
file(GLOB THPS_EXPERIMENT_DIRS CONFIGURE_DEPENDS LIST_DIRECTORIES true ${CMAKE_CURRENT_SOURCE_DIR}/src/experiments/*)
foreach(exp_dir ${THPS_EXPERIMENT_DIRS})
  if(IS_DIRECTORY ${exp_dir})
    get_filename_component(exp_name ${exp_dir} NAME)
    file(GLOB exp_srcs CONFIGURE_DEPENDS ${exp_dir}/*.cpp)
    if(exp_srcs)
      add_library(exp_${exp_name} OBJECT ${exp_srcs})
      target_link_libraries(exp_${exp_name} PUBLIC thps_engine_core)
      target_compile_options(exp_${exp_name} PRIVATE ${THPS_PHYS_FLAGS})
      list(APPEND THPS_EXPERIMENT_OBJECTS $<TARGET_OBJECTS:exp_${exp_name}>)
      if(THPS_BUILD_TESTS)
        file(GLOB exp_tests CONFIGURE_DEPENDS ${exp_dir}/tests/*_headless.cpp)
        foreach(exp_test ${exp_tests})
          get_filename_component(exp_test_name ${exp_test} NAME_WE)
          add_executable(exp_${exp_name}_${exp_test_name} ${exp_test} $<TARGET_OBJECTS:exp_${exp_name}>)
          target_link_libraries(exp_${exp_name}_${exp_test_name} PRIVATE thps_engine_core)
          target_compile_options(exp_${exp_name}_${exp_test_name} PRIVATE ${THPS_PHYS_FLAGS})
          add_test(NAME exp_${exp_name}_${exp_test_name} COMMAND exp_${exp_name}_${exp_test_name})
        endforeach()
      endif()
    endif()
  endif()
endforeach()

if(ANDROID)
  # SDL3 Android SDLActivity loads libmain.so and enters SDL_main() plus JNI pack bridge.
  add_library(main SHARED src/main.cpp src/android_bridge.cpp ${THPS_EXPERIMENT_OBJECTS})
  target_link_libraries(main PRIVATE thps_engine_core)
  target_compile_options(main PRIVATE ${THPS_WARN_FLAGS})
else()
  add_executable(thps_viewer src/main.cpp ${THPS_EXPERIMENT_OBJECTS})
  target_link_libraries(thps_viewer PRIVATE thps_engine_core)
  target_compile_options(thps_viewer PRIVATE ${THPS_WARN_FLAGS})
  if(UNIX AND NOT APPLE)
    set_target_properties(thps_viewer PROPERTIES BUILD_RPATH "$ORIGIN" INSTALL_RPATH "$ORIGIN")
  endif()
endif()

# ---- tests ----
if(THPS_BUILD_TESTS)
  function(thps_test name)
    add_executable(${name} tests/${name}.cpp)
    target_link_libraries(${name} PRIVATE ${ARGN})
    target_compile_options(${name} PRIVATE ${THPS_PHYS_FLAGS})
  endfunction()

  # Pure physics and logic (no disc, no renderer): worked examples of the clean-room format specs.
  foreach(t camera_headless physics_headless feel_headless grind_headless props_headless pose_headless particles_headless sfx_headless moveset_headless)
    thps_test(${t} thps_physics)
    add_test(NAME physics_${t} COMMAND ${t})
  endforeach()
  foreach(t hud_headless mixer_headless gamepad_headless vert_headless video_recorder_headless video_replay_headless start_menu_headless player_input_headless warehouse_plus_headless)
    thps_test(${t} thps_engine_core)
    add_test(NAME ${t} COMMAND ${t})
  endforeach()

  # The experiment hook interface (header only, no disc, no GL).
  thps_test(experiment_hook_headless thps_physics)
  target_include_directories(experiment_hook_headless PRIVATE src)
  add_test(NAME experiment_hook_headless COMMAND experiment_hook_headless)

  # Real-disc tests: run by hand with a user-built package (`thps-extract pack`), not part of ctest.
  foreach(t phys_warehouse vert_warehouse_headless session_headless trigger_spawn_headless)
    thps_test(${t} thps_physics thps_engine_core)
  endforeach()

  # FFI round-trip of the Rust scene pipeline using a synthetic package generated by the Rust CLI (no disc).
  add_executable(ffi_scene tests/ffi_scene.cpp)
  target_link_libraries(ffi_scene PRIVATE thps_engine)
  target_compile_options(ffi_scene PRIVATE ${THPS_WARN_FLAGS})
  add_test(NAME ffi_make_fixture COMMAND thps-extract make-fixture ${CMAKE_CURRENT_BINARY_DIR}/fixture.thpkg)
  add_test(NAME ffi_scene COMMAND ffi_scene ${CMAKE_CURRENT_BINARY_DIR}/fixture.thpkg)
  set_tests_properties(ffi_make_fixture PROPERTIES FIXTURES_SETUP thps_fixture)
  set_tests_properties(ffi_scene PROPERTIES FIXTURES_REQUIRED thps_fixture)

  # GLES 3.0 shader lint (needs a GLES 3.0 context: exit code 2 = none available, treated as a skip by scripts/verify_slice.sh).
  add_executable(shader_check tests/shader_check.cpp)
  target_link_libraries(shader_check PRIVATE thps_engine_core)
  target_compile_options(shader_check PRIVATE ${THPS_WARN_FLAGS})
endif()
