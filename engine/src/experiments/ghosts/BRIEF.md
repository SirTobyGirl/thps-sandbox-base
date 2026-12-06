# Ghosts Experiment Brief

Read `AGENTS.md` and `engine/src/experiments/experiment_hook.h` first, then follow `AGENTS.md` strictly. Keep all new code and tests modular inside `engine/src/experiments/ghosts/` wired through `ExperimentHook` (avoid modifying core physics/renderer files unless a minimal read-only getter or skater-pose draw helper is strictly required). Stay 100% GLES 3.0 compliant (`#version 300 es`, no desktop-only GL calls) and 64-bit clean C++20.

Build the **Ghosts** experiment (`--ghosts` CLI flag, or enabled by default via `THPS_REGISTER_EXPERIMENT` in this fork):

1. **30-Second Clip Recorder (`ghost_recorder.*`):**
   - At 30 Hz inside `fixed_tick`, capture the live skater's pose each tick (`position`, `orientation/basis` or `yaw/pitch/roll`, `anim_id`, `anim_frame`, and `state`).
   - A full clip is **900 ticks (30 seconds at 30 Hz)**.
   - Every 900 ticks:
     - Finalize the current 900-tick buffer into a new active **Ghost** (Ghost #1 at 0:30, Ghost #2 at 1:00, ..., Ghost #10 at 5:00).
     - Cap active ghosts at a configurable max (default `10`, matching 5 minutes; once at 10, optionally stop spawning or replace oldest—pick the cleanest option and document it).
     - Reset the recording buffer to start capturing the player's next 30 seconds immediately.
   - Bind `R` (or reset hook) to clear all ghosts and restart the 30-second timer.

2. **Looping Ghost Playback (`ghost_sim.*`):**
   - Each spawned ghost loops its own 900-tick clip continuously (`frame_idx = ghost_age_ticks % 900`).
   - Ghosts are non-solid/visual for v1 so they never block or soft-lock the live skater.
   - Assign each ghost wave a distinct translucent tint (e.g., cycling Cyan, Magenta, Lime, Orange, Gold, Violet) so you can visually tell older and newer ghosts apart as the park fills up.

3. **GLES 3.0 Translucent Ghost Renderer (`ghost_render.*`):**
   - Inside `render_overlay`, draw every active ghost at its current `frame_idx` pose using alpha blending (`GL_SRC_ALPHA`, `GL_ONE_MINUS_SRC_ALPHA`, depth test on, depth write off) with a clean `#version 300 es` translucent/fresnel-tinted shader.
   - Reuse the engine's existing skater mesh/pose rendering if accessible from `ExperimentHook`; if not directly exposed, render a clean stylized translucent skater+board proxy mesh at the recorded transform so core renderer edits stay minimal.
   - Show a lightweight HUD/title readout of `Ghosts: N/10` and `Next Ghost: XX.Xs`.

4. **Verification & Tests:**
   - Add a headless test in `engine/src/experiments/ghosts/tests/ghosts_headless.cpp` that steps the simulation for **9,000 ticks (5 minutes at 30 Hz)** and asserts:
     a) 0 ghosts at tick 899, 1 ghost at tick 900, and 10 ghosts at tick 9,000.
     b) Ghost #1's playback pose at tick 900 + k matches the player's recorded pose at tick k, and wraps cleanly at tick 1,800 back to frame 0.
   - Run `./scripts/verify_slice.sh`, fix any compiler, sanitizer, or `glslangValidator` errors until green, and provide the exact launch command to playtest on Warehouse with `~/.local/share/thps-unified/thps1.thpkg`.

## Repo Conventions & Ground Truth (Read Before Editing)

- **Reference files:** Look at `engine/src/experiments/experiment_hook.h`, `engine/src/experiments/paint/paint.cpp`, `engine/src/experiments/paint/tests/paint_trail_headless.cpp`, and `engine/src/experiments/portal/tests/portal_gl_headless.cpp` for exact conventions.
- **No GoogleTest (`<gtest/gtest.h>`):** This project does NOT use or link GTest. Every `tests/*_headless.cpp` is a standalone `int main()` executable that prints diagnostics and returns `0` on pass or `1` on failure.
- **Keep pure logic decoupled from GL/SkateSession:** Test `GhostRecorder::record_frame(...)` (or a pure `GhostSim` class) directly in `ghosts_headless.cpp` for 9,000 ticks — no `OffscreenTarget`, `Renderer`, `Package`, `Scene`, or `SkateSession` is needed for the logic test.
- **`ExperimentHook` API:** Exact virtual methods in `thps::experiments::ExperimentHook` are `name()`, `init(const Context&, std::string*)`, `fixed_tick(const Context&, phys::Input&)`, `after_tick(const Context&)`, `render_overlay(const Context&, std::vector<std::string>&)`, and `shutdown()`. There is NO `reset()` override on `ExperimentHook` and NO `ExperimentHost` class (the host is `thps::experiments::Host`).
- **Include paths:** `engine/src` is on the include path, so include `"experiments/experiment_hook.h"`, `"experiments/ghosts/ghost_recorder.h"`, `"renderer.h"`, `"skate_session.h"`, etc.
- **Strict `-Wall -Wextra -Werror`:** Omit unused parameter names and keep types 64-bit clean (`size_t`, `int32_t`, etc.).
- **Build & test fast:**
  ```bash
  cmake --build build --parallel
  ctest --test-dir build -R exp_ghosts --output-on-failure
  ./scripts/verify_slice.sh
  ```
