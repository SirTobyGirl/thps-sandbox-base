cmake_minimum_required(VERSION 3.22)
project(thps_sandbox_base LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

# 64-bit cleanliness guard for the whole tree.
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "64-bit target required")
endif()

# Compiler-aware strict warning flags (GCC/Clang on Linux/Android/MinGW vs MSVC on Windows).
if(MSVC)
  set(THPS_WARN_FLAGS /W4 /WX /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /wd4100 /wd4127 /wd4244 /wd4267 /wd4305 /wd4456 /wd4457 /wd4458 /wd4459 /wd4996)
  set(THPS_PHYS_FLAGS /W4 /WX /fp:precise /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /wd4100 /wd4127 /wd4244 /wd4267 /wd4305 /wd4456 /wd4457 /wd4458 /wd4459 /wd4996)
else()
  set(THPS_WARN_FLAGS -Wall -Wextra -Werror)
  set(THPS_PHYS_FLAGS -Wall -Wextra -Werror -ffp-contract=off)
endif()

# Optional prebuilt Rust FFI static library (used for Android NDK cross-builds where cargo runs first).
set(THPS_PREBUILT_FFI_LIB "" CACHE FILEPATH "Path to a prebuilt libthps_ffi.a (skips Corrosion)")
option(THPS_BUILD_TESTS "Build headless C++ tests" ON)
if(ANDROID OR CMAKE_CROSSCOMPILING)
  set(THPS_BUILD_TESTS OFF CACHE BOOL "Build headless C++ tests" FORCE)
endif()

add_library(thps_engine INTERFACE)
target_include_directories(thps_engine INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/engine/include)

if(THPS_PREBUILT_FFI_LIB)
  add_library(thps_ffi STATIC IMPORTED GLOBAL)
  set_target_properties(thps_ffi PROPERTIES IMPORTED_LOCATION "${THPS_PREBUILT_FFI_LIB}")
  target_link_libraries(thps_engine INTERFACE thps_ffi)
else()
  # Corrosion 0.5.0 cannot parse newer `rustup toolchain list --verbose` ("(active, default)"):
  # use the rustup proxies as they are (they pick the right toolchain themselves).
  set(Rust_RESOLVE_RUSTUP_TOOLCHAINS OFF CACHE BOOL "")

  include(FetchContent)
  FetchContent_Declare(
    Corrosion
    GIT_REPOSITORY https://github.com/corrosion-rs/corrosion.git
    GIT_TAG v0.5.0)
  FetchContent_MakeAvailable(Corrosion)

  # Builds rust/thps-ffi (static lib exporting the thpkg-core + scene C ABI; cbindgen emits
  # engine/include/thpkg_core.h and thps_ffi.h) and the thps-extract CLI.
  corrosion_import_crate(MANIFEST_PATH Cargo.toml CRATES thps-ffi thps-extract)
  target_link_libraries(thps_engine INTERFACE thps_ffi)
  add_dependencies(thps_engine cargo-build_thps_ffi)
endif()

if(WIN32)
  target_link_libraries(thps_engine INTERFACE ws2_32 userenv bcrypt ntdll)
endif()

if(THPS_BUILD_TESTS)
  enable_testing()
  add_executable(ffi_roundtrip tests/ffi/ffi_roundtrip.cpp)
  target_link_libraries(ffi_roundtrip PRIVATE thps_engine)
  target_compile_options(ffi_roundtrip PRIVATE ${THPS_WARN_FLAGS})
  add_test(NAME ffi_roundtrip COMMAND ffi_roundtrip)
endif()

add_subdirectory(engine)
