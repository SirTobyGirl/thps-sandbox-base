# THPS-Paint: hand-back to Claude

**Agent / date / base commit:** Google Antigravity (`agy`) / 2026-12-04 / `6893405`

## State

- [x] Done: all steps of BRIEF.md plus user-requested thick falling fluid & surface-coating layer upgrade (implemented & verified on synthetic fixtures and real THPS 1 Warehouse package)
- [ ] Partly done: none
- [ ] Blocked: none

## What changed

- `engine/src/experiments/paint/paint_trail.h`: kept `PaintTrail` & `kPalette` intact (added `kPaletteCount`, `kPaletteNames`, `color_override`, `revision()`) and added pure rising-edge `PaintControls` (`P` toggle, `O` clear, `[` / `]` colour picker cycling `AUTO` + 8 `kPalette` colours).
- `engine/src/experiments/paint/paint_ribbon.h`: pure-C++20 ribbon/surface helper retained from initial `FxLine` pass (still covered by headless tests).
- `engine/src/experiments/paint/paint_cans.h`: deterministic 30 Hz Paint Can collectables (`PaintCanManager`, `PaintCan`, `kPaintCanCount = 10`, `kRelocateIntervalTicks = 900` / 30 s, raised `kCanHoverHeight = 82`, `kCanPickupRadius = 96`): extracts skateable floor/ramp spawn candidates from `CollisionWorld` with headroom probes, spawns 10 paint cans at spread-out random locations, detects capsule-swept skater pickups, triggers `FluidSim::explode_at(...)` pouring 216 globs (3x burst) in every direction + an immediate impact splash ring, immediately spawns a replacement can at a fresh random spot, and relocates the oldest uncollected can every 30 seconds.
- `engine/src/experiments/paint/paint_fluid.h`: deterministic 30 Hz falling fluid simulation (`FluidSim`, `FluidDrop`, `SurfaceSplat`, `PourScoreInput`, `compute_pour_profile`, `explode_at`): pours thick fluid globs out the back/tail of Tony Hawk's skateboard (`board_tail_nozzle`) continuously **even in mid-air**, blasts 216 omni-directional globs (3x paint volume) + an immediate floor splash ring on paint-can explosions, scales output volume (`1.0x`–`6.0x` flow), drop count, glob radius, lateral fan spread, puddle size, and impact satellites from the skater's active combo multiplier, combo score, total score, and SPECIAL state (plus a radial splash burst on stomping a landed combo), integrates gravity + air drag, sweeps drops against `CollisionWorld` (`Query::Bullet`), and stores organic surface-aligned fluid coats in a 3D spatial-cell + normal-bucket grid (`kSplatCellSize = 20`, `kDefaultMaxSplats = 65536`, `kMaxFluidDrops = 2048`) so paint across the entire level never disappears.
- `engine/src/experiments/paint/paint_shader.h`: strict `#version 300 es` vertex/fragment shader (`kPaintVert`, `kPaintFrag`) rendering organic glossy fluid surface coats (`mode 0`), 3D glossy falling fluid globs (`mode 1`), and opaque glossy spinning 3D paint cans + rotating open-frame boxes (`mode 2`).
- `engine/src/experiments/paint/paint_gl.h`: self-contained GLES 3.0 renderer (`PaintGl`) wired through `Renderer::set_post_scene` (zero core engine edits): renders 3x-scale solid 3D spinning/bobbing spray-paint cans enclosed in a counter-rotating 3D open-frame box (`can_vao_`), exponentially-grown persistent VBO/IBO (up to 65,536 splats) with $O(1)$ incremental `glBufferSubData` updates per modified slot, plus velocity-stretched camera-facing 3D fluid globs for active falling drops.
- `engine/src/experiments/paint/paint.cpp`: wires `PaintExperiment` (`FluidSim`, `PaintCanManager`, `PaintControls`, `PaintGl` via `Renderer::set_post_scene`), feeds `c.session->scoring()` into `FluidSim::tick`, edge-detected SDL keyboard polling (`P`, `O`, `[`, `]`), top-right overlay (`PAINT ON/OFF: N splats | COLOR | FLOW X.Xx`, `CANS: 10 | POPPED K | MOVE XXs`, and key hints), and clean GL release in `shutdown()`.
- `engine/src/experiments/paint/tests/paint_trail_headless.cpp`: keeps all original `PaintTrail` / `PaintControls` / registration / `FluidSim` tests and adds `PaintCanManager` coverage (10 initial cans, omni-directional explosion globs in all quadrants + floor splatter, immediate replacement respawn, 30 s / 900-tick relocation of the oldest uncollected can, and deterministic placement).
- `engine/src/experiments/paint/tests/paint_shader_headless.cpp`: static ES 3.00 token lint + compiles `kPaintVert`/`kPaintFrag` via `thps::build_program` in a real offscreen GLES 3.0 context + renders surface splats, falling drops, and 3D paint cans into an `OffscreenTarget` verifying zero GL errors and visible pixels.
- `engine/src/experiments/paint/run_paint.sh`: convenience launcher/verifier script (defaults to `${XDG_DATA_HOME:-$HOME/.local/share}/thps-sandbox/thps1.thpkg`, overridable via `THPS_PKG` or positional `.thpkg` arg; `--verify` runs `verify_slice.sh`, real-package Warehouse tests, and a `/tmp` headless screenshot smoke check).
- `engine/src/experiments/paint/HANDBACK.md`: this hand-back report.

## Verification (paste real output, do not paraphrase)

- `./scripts/verify_slice.sh` last lines (verified on default `build/` via `./engine/src/experiments/paint/run_paint.sh --verify`):

```text
100% tests passed, 0 tests failed out of 26

Total Test time (real) =   0.39 sec
=== [4/4] GLES 3.0 shader lint ===
GL_VERSION: OpenGL ES 3.2 Mesa 26.2.4
GL_SHADING_LANGUAGE_VERSION: OpenGL ES GLSL ES 3.20
level + debug + text shaders OK; strict GLES 3.0 (no gl_ClipDistance); renderer initialised
=== slice verified ===
```

- Tests added and what each proves:
  - `exp_paint_paint_trail_headless`: original `PaintTrail` invariants, `PaintControls` rising-edge detection & palette wrap, `FluidSim` board-tail emission on ground and mid-air, `Query::Bullet` passing through invisible air faces to land on real floor geometry, mid-air impact satellite splatters, locked colour override, ring-buffer caps, determinism, and hook wiring.
  - `exp_paint_paint_shader_headless`: strict `#version 300 es` source check, `thps::build_program` compilation/link in a real offscreen GLES 3.0 context, and `PaintGl::draw` rendering both surface splats and falling drops with zero GL errors and non-empty visible pixels.
- Real-package run (own disc, never committed):
  - Ground pouring check (`--ticks 200 --hold up --screenshot /tmp/thps_paint_smoke.png`):
    - Printed: `skater after 200 ticks: ground, pos (5845 30 12462), speed 62 u/t` (`coverage: 0.997`).
    - Visual inspection: thick glossy 3D red fluid glob pouring directly out the tail of Tony Hawk's skateboard and fusing into a wide, cohesive glossy wet paint layer coating the concrete floor texture (`PAINT ON: 850 splats | AUTO`).
  - Mid-air pouring check (`--ticks 130 --hold up,jump --no-help --screenshot /tmp/thps_paint_air.png`):
    - Printed: `skater after 130 ticks: air, pos (5844 125 7947), speed 73 u/t` (`coverage: 0.997`).
    - Visual inspection: Tony Hawk mid-ollie with chunky glossy 3D blue fluid globs pouring out the back of his skateboard and falling toward the floor below (`PAINT ON: 485 splats | AUTO`).
  - Real-package Warehouse physics tests (`phys_warehouse`, `vert_warehouse_headless`, `session_headless`): all passed (`phys_warehouse OK`, `19 checks, 0 failures`, `25 checks passed`).
- Frame cost measurement (step 4), numbers and method:
  - Method: standalone offscreen GLES 3.0 benchmark (`1280x720` `OffscreenTarget`, Mesa `26.2.4` on `AMD Radeon RX 9070 XT`) rendering `PaintGl::draw` + `glFinish()` for **600 frames** with live pouring + incremental `glBufferSubData` every 2nd frame (30 Hz at 60 fps), across 4,096 to 65,536 persistent spatial splats:
  - Raw output:
    ```text
    PaintGl 600f (splats= 4096 drops= 1, live incremental): cpu=0.001 ms  tot=0.082 ms  p50=0.080 ms  p95=0.107 ms
    PaintGl 600f (splats=16384 drops= 1, live incremental): cpu=0.001 ms  tot=0.082 ms  p50=0.080 ms  p95=0.105 ms
    PaintGl 600f (splats=32768 drops= 1, live incremental): cpu=0.001 ms  tot=0.087 ms  p50=0.085 ms  p95=0.112 ms
    PaintGl 600f (splats=65536 drops= 1, live incremental): cpu=0.001 ms  tot=0.091 ms  p50=0.089 ms  p95=0.116 ms
    ```
  - Result: persistent VBO/IBO + $O(1)$ incremental `glBufferSubData` + spatial cell deduplication keeps frame cost at `0.001 ms` CPU / `0.091 ms` total even at **65,536 permanent splats** (>10x margin under the 1 ms mid-laptop target).

## Core files touched (outside `engine/src/experiments/paint/`)

- `AGENTS.md`: updated at the user's request to record `after_tick` in Section 1, summarize current THPS-Paint status and `portal` coexistence note under Section 5, and add `run_paint.sh` to the Quick reference. No engine C++/Rust/shader core files were touched.

## Core change requests

- **Optional: composable `post_scene` callbacks (or a dedicated pre-character surface-decal pass) on `Renderer`:**
  - `Renderer::set_post_scene` already allowed implementing the thick surface-coating fluid layer and falling 3D globs with zero core edits (`0.090 ms`/frame). However, `set_post_scene` holds a single `std::function` slot, so enabling a second experiment that also uses `set_post_scene` (or portal quads) would overwrite it. Changing `set_post_scene` to an `add_post_scene` / callback list (or providing a dedicated pre-character decal callback slot so floor paint draws strictly before semi-transparent level geometry) would let multiple experiments coexist cleanly.

## Shaders

- `engine/src/experiments/paint/paint_shader.h` (`kPaintVert`, `kPaintFrag`): strict `#version 300 es` (`precision highp float; precision highp int;`), no `gl_ClipDistance`, no dual-source blending, no `GL_BGRA`, no extensions.
- Checked by `exp_paint_paint_shader_headless` (run automatically by `ctest` / `verify_slice.sh`): compiles and links through `thps::build_program` in a real Mesa GLES 3.0 offscreen context and renders both shader modes (`mode 0` surface splat, `mode 1` falling fluid glob) with zero GL errors. (`glslangValidator` is not installed in this environment, so `glslangValidator` lint was not run.)

## Decisions and guesses

- **Board tail nozzle position (`skater_pos - up * 21 + tail_dir * 13`):** places the pour origin right at the back tail of the skateboard beneath Tony Hawk's back foot on both ground and mid-air; visually verified in Warehouse ground and mid-ollie screenshots.
- **Persistent VBO via `Renderer::set_post_scene` instead of `FxLine`:** `FxLine` only draws narrow square-cross-section prisms and re-uploads every frame (`4.08 ms` at 4096 segments), which read as a string rather than thick fluid. `PaintGl` via `set_post_scene` stays 100% inside `engine/src/experiments/paint/`, draws true organic surface-coating fluid layers + 3D falling globs, and runs in `0.090 ms`/frame.
- **Spatial-grid persistence (`kDefaultMaxSplats = 65536`, `kSplatCellSize = 20.0f`):** each 20x20 world-unit cell per dominant surface-normal bucket (`+X/-X/+Y/-Y/+Z/-Z`) holds one splat slot. Re-painting a cell with a new colour (or larger puddle) overwrites it in-place without evicting paint elsewhere in the level, while `65,536` distinct cells covers an entire THPS level (~15 MB VRAM ceiling, strictly bounded).
- **Gamepad skipped:** keyboard controls (`P` toggle, `O` clear, `[` / `]` colour picker including `AUTO`) avoid conflicting with `main.cpp`'s `PadReader`.

## Open problems / next steps

1. Pre-existing base script note (outside `engine/src/experiments/paint/`, not edited): `scripts/verify_slice.sh` invokes `trigger_spawn_headless "$THPS_TEST_PKG"` with 1 argument when `THPS_TEST_PKG` is set, whereas `trigger_spawn_headless` requires `<pkg> <level> <pickups> <props>`. `run_paint.sh --verify` works around this by running `verify_slice.sh` plus the three single-argument real-package tests (`phys_warehouse`, `vert_warehouse_headless`, `session_headless`).
2. Run `glslangValidator -S vert/frag --target-env opengl` on `kPaintVert` and `kPaintFrag` on a machine that has `glslangValidator` installed before promoting to THPS-Unified.
3. Optional interactive tuning of `kFluidGravity`, splat alpha (`0.88`), and drop radius if you want thicker puddles or slower/faster air arcs while playing.

## How to resume

```bash
# Play THPS-Paint (builds thps_viewer if needed, uses ~/.local/share/thps-sandbox/thps1.thpkg by default):
./engine/src/experiments/paint/run_paint.sh

# Run full gate + real-package Warehouse tests + headless paint screenshot smoke check:
./engine/src/experiments/paint/run_paint.sh --verify

# Pass a different package or extra viewer flags (e.g. another level or --frames 600):
./engine/src/experiments/paint/run_paint.sh --level school
THPS_PKG=/path/to/other.thpkg ./engine/src/experiments/paint/run_paint.sh
```
