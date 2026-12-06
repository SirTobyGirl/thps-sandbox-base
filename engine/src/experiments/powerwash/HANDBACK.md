# THPS-Powerwash — Hand-back

## Status
Implemented and passing the full verification gate (`./scripts/verify_slice.sh`) with zero core engine modifications.

## Files Added
- `engine/src/experiments/powerwash/powerwash_sim.h` — Deterministic 30 Hz grime mesh builder (adaptive midpoint subdivision, vertex welding, spatial hash grid, 1024-vertex dirty chunk tracking, area-weighted `clean_percent()`), board-scrub capsule sweep, pressurized water-jet droplets against `CollisionWorld`, combo-scaled PSI + landing blast, and edge-detected keyboard controls.
- `engine/src/experiments/powerwash/powerwash_shader.h` — Strict `#version 300 es` shaders for the brown-and-grey wet liquid grime coating (`kGrimeVert` / `kGrimeFrag`) and foaming water spray droplets (`kSprayVert` / `kSprayFrag`).
- `engine/src/experiments/powerwash/powerwash_gl.h` — Self-contained GLES 3.0 renderer wired via `Renderer::set_post_scene`, using a static geometry VBO plus O(1) incremental `glBufferSubData` updates on dirty dirt chunks.
- `engine/src/experiments/powerwash/powerwash.cpp` — `ExperimentHook` glue (`THPS_REGISTER_EXPERIMENT(PowerwashExperiment)`), registered as `powerwash`.
- `engine/src/experiments/powerwash/tests/powerwash_sim_headless.cpp` — Headless deterministic simulation & controls unit tests.
- `engine/src/experiments/powerwash/tests/powerwash_shader_headless.cpp` — Strict GLES 3.0 shader compile/link and offscreen dirty -> washed -> spray visual verification test.
- `engine/src/experiments/powerwash/run_powerwash.sh` — Helper launcher script (`--experiment powerwash`).

## How to Run
```bash
./engine/src/experiments/powerwash/run_powerwash.sh
# or directly:
build/engine/thps_viewer thps1.thpkg --skate --experiment powerwash
```

## Not Verified
- Live interactive playthrough in a desktop window against a retail `.thpkg` package (no retail package committed; all synthetic/headless simulation and offscreen GLES 3.0 rendering tests passed).
- `glslangValidator` is not installed in this environment (verified via real Mesa OpenGL ES 3.0 compilation in `powerwash_shader_headless` and `shader_check`).

## Gate Output
```text
 6/24 Test  #6: exp_powerwash_powerwash_shader_headless ...   Passed    0.05 sec
 7/24 Test  #7: exp_powerwash_powerwash_sim_headless ......   Passed    0.01 sec
...
100% tests passed, 0 tests failed out of 24

Total Test time (real) =   0.32 sec
=== [4/4] GLES 3.0 shader lint ===
GL_VERSION: OpenGL ES 3.2 Mesa 26.2.4
GL_SHADING_LANGUAGE_VERSION: OpenGL ES GLSL ES 3.20
level + debug + text shaders OK; strict GLES 3.0 (no gl_ClipDistance); renderer initialised
=== slice verified ===
```
- Direct checks: `thps_viewer --list-experiments` reports `powerwash`; `exp_powerwash_powerwash_shader_headless` passed (`dirty_px=4096 clean_px=419 spray_px=4069`).
