# THPS-Powerwash — Hand-back

## Status
Implemented and passing the full verification gate (`./scripts/verify_slice.sh` — 33/33 tests passed, `=== slice verified ===`).

## Files Added / Updated
- **Experiment (`engine/src/experiments/powerwash/`):**
  - `powerwash_character.h` & `powerwash_character.cpp` — Clean-room procedural PS1 PowerWash hazmat cleaner character builder & 256×256 RGBA8 texture atlas (yellow waterproof suit, blue water-bolt chest emblem, sky-blue visor + 3D red-ringed respirator snout, black wrist cuffs + white gloves, utility belt + right-hip `PW` tablet, pressurized blue/charcoal backpack, blue-trimmed rubber boots, PowerWash deck, and handheld pressure washer wand with 3 live-swapping 3D nozzle models: `0-DEG RED`, `15-DEG YEL`, `40-DEG WHT`) + exact animated world-space nozzle evaluation (`evaluate_world_nozzle`).
  - `powerwash_sim.h` — Deterministic simulation implementing:
    - Wall exclusion (`normal.y >= 0.25`) & ~70% organic multi-stain splot coverage (`Radioactive`, `Mud`, `Grime`, `Graffiti`) with named spills & individual progress tracking.
    - **90% per-spill automatic completion** (auto-clears the last 10% + HUD celebration banner).
    - **Score/combo-gated powerwash water** (sprays ONLY when an active trick/combo/landed-bank score is present; flow, droplets, jet reach, and wash width scale strongly with combo size).
    - **Surface runoff physics** (`WaterPhase::Airborne` -> `WaterPhase::SurfaceFlow` projecting gravity onto ramp/quarter-pipe slopes, curving down transitions, cascading off ledges, and draining away on flats).
    - Fixed aerial **helicopter camera** computation & 5% milestone photo queue (`0%, 5%, ..., 100%`) + 100% timelapse trigger.
  - `powerwash_shader.h` — Strict `#version 300 es` shaders for the 4 stain materials (`kGrimeVert`/`kGrimeFrag`), alpha-fading water spray & ramp runoff (`kSprayVert`/`kSprayFrag`), and framed helicopter timelapse photo playback (`kPhotoVert`/`kPhotoFrag`).
  - `powerwash_gl.h` — GLES 3.0 renderer drawing multi-stain splots, pressurized nozzle jet fans, surface-aligned ramp runoff rivulets, offscreen 512×288 helicopter snapshot capture, and framed timelapse playback.
  - `powerwash.cpp` — `ExperimentHook` glue managing 1P/2P cleaner model & nozzle swaps, live animated nozzle emitter, 5% helicopter capture, 100% timelapse playback, and HUD status/spill/unlock banners.
  - `tests/powerwash_character_headless.cpp`, `tests/powerwash_sim_headless.cpp`, `tests/powerwash_shader_headless.cpp` — Headless tests covering all character, nozzle, stain, wall-exclusion, combo-gating, 90% auto-clear, ramp runoff, shader lint, helicopter capture, and timelapse playback logic.
- **User-Requested Core Menu / Progression Plumbing:**
  - `engine/src/start_menu.h`, `engine/src/start_menu.cpp`, `engine/tests/start_menu_headless.cpp` — Added `PowerwashLockProgress` (level 0 unlocked; 50% clean unlocks next level) and quick **"Break Lock?"** confirmation prompts in both `BootModeMenu` and `StartMenu` (`LevelSelect` -> `BreakLockConfirm`), tested in `start_menu_headless`.
  - `engine/src/experiments/experiment_hook.h`, `engine/src/main.cpp` — Added `Context::powerwash_clean_pct` / `powerwash_unlock_banner` and wired `GameSettings::powerwash_locks` across boot menu, pause menu, and live 50% unlock checks.

## Not Verified
- Live interactive playthrough in a desktop window against a retail `.thpkg` package (no retail package present in this environment; verified via synthetic skeletons/ramps, offscreen GLES 3.0 visual inspection of the cleaner model, all 3 nozzles, all 4 stain materials, and framed helicopter timelapse output, plus all 33 headless ctest suites).
- `glslangValidator` is not installed in this environment (verified via real Mesa OpenGL ES 3.0 compilation in `powerwash_shader_headless` and `shader_check`).

## Gate Output
```text
10/33 Test #10: exp_powerwash_powerwash_character_headless ...   Passed    0.02 sec
11/33 Test #11: exp_powerwash_powerwash_shader_headless ......   Passed    0.05 sec
12/33 Test #12: exp_powerwash_powerwash_sim_headless .........   Passed    0.01 sec
...
29/33 Test #29: start_menu_headless ..........................   Passed    0.00 sec
...
100% tests passed, 0 tests failed out of 33

Total Test time (real) =   0.34 sec
=== [4/4] GLES 3.0 shader lint ===
GL_VERSION: OpenGL ES 3.2 Mesa 26.2.4
GL_SHADING_LANGUAGE_VERSION: OpenGL ES GLSL ES 3.20
level + debug + text shaders OK; strict GLES 3.0 (no gl_ClipDistance); renderer initialised
=== slice verified ===
```
