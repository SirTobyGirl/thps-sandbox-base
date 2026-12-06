# Ghosts Experiment — Hand-Back

## What Was Built

All code and tests live strictly inside `engine/src/experiments/ghosts/` with **zero core engine edits**:

- **30-second clip recorder** (`ghost_recorder.h`, `ghost_recorder.cpp`):
  - Captures `GhostFrame` (`pos`, `up`, `front`, `rot`, `anim_id`, `anim_frame`, `flip_angle`, `state`) at 30 Hz.
  - Finalizes a 900-tick (30s) `GhostClip` every 900 ticks and resets the recording buffer immediately.
  - Unlimited ghosts by default (`max_ghosts == 0`): keeps spawning a new looping ghost every 30 seconds until the user resets (`R`) or closes the app (an optional non-zero `max_ghosts` still supports FIFO cap replacement if desired).
  - `reset()` clears all active ghosts and restarts the 30-second countdown.
- **Looping playback & wave tints** (`ghost_sim.h`, `ghost_sim.cpp`):
  - Non-solid/visual playback looping `frame_idx = age_ticks % 900`.
  - 10-colour cycling translucent wave palette (Cyan, Magenta, Lime, Orange, Gold, Violet, Coral, Aqua, Pink, Mint).
  - Converts recorded PS1 fixed-point coordinates (`Q20.12`, `+Y down`) to Y-up world coordinates and `body_matrix_of(up, front)` orientation.
  - Formats top-right HUD lines: `Ghosts: N` (unlimited mode) and `Next Ghost: XX.Xs`.
- **GLES 3.0 translucent fresnel & solid Tony Hawk renderer** (`ghost_shaders.h`, `ghost_render.h`, `ghost_render.cpp`):
  - Strict `#version 300 es` vertex/fragment shader pairs: translucent Fresnel glow (`kGhostVert`/`kGhostFrag`) **and** solid textured regular Tony Hawk (`kGhostSolidVert`/`kGhostSolidFrag`, matching PS1 character shading and texture cutout).
  - Automatically loads and skins the real animated skater `Character` mesh & textures from `ctx.package` when available (falling back seamlessly to a stylized skater+board proxy mesh when no `.psx` skater model is present).
  - Live menu toggle (`GHOST MODEL: < TRANSLUCENT / TONY HAWK >`) in both the Start/Pause Menu (in Ghosts mode) and Boot Game Mode Selector (`Q`/`E` or `L1`/`R1`), plus `--ghost-model regular|translucent`.
- **Experiment hook** (`ghosts_experiment.cpp`):
  - Single `GhostsExperiment` hook registered with `THPS_REGISTER_EXPERIMENT` (`name() == "ghosts"`).
  - Records inside `fixed_tick`, binds `R` (keyboard rising edge + `SkateSession::respawn()` `sim_clock` reset) to clear ghosts and restart the timer, updates HUD lines in `render_overlay`, and renders via `Renderer::set_post_scene`.
- **Headless tests**:
  - `tests/ghosts_headless.cpp`: Steps 9,000+ ticks (to 9,900) and verifies 0 ghosts at tick 899, 1 at tick 900, 10 at tick 9,000, 11 at tick 9,900 (uncapped), exact pose playback at tick `900 + k` matching tick `k`, clean wrap at tick 1,800 back to frame 0, distinct wave tints, HUD readout, and `reset()`.
  - `tests/ghosts_gl_headless.cpp`: Real offscreen GLES 3.0 context check compiling `kGhostVert`/`kGhostFrag` via `thps::build_program`, asserting `#version 300 es` / no desktop-only GLSL, and drawing two tinted ghosts into an `OffscreenTarget` (`410` lit pixels, `glGetError() == GL_NO_ERROR`).

## Core Changes (User-Approved)

- **Live video + HUD + audio recording** (`engine/src/video_recorder.h`, `engine/src/video_recorder.cpp`, `engine/src/audio/audio_out.h`, `engine/src/audio/audio_out.cpp`, `engine/src/main.cpp`, `engine/CMakeLists.txt`, `engine/tests/video_recorder_headless.cpp`):
  - Explicitly approved by user ("Option 3").
  - Press `F9` during live play (or pass `--record [OUT]`) to capture the full window (level, skater, ghosts, HUD) at 30 FPS plus live 44.1 kHz stereo audio from `AudioOut`.
  - Automatically prefers `ffmpeg` (H.264/AAC -> `.mp4`) when installed, falling back to `gst-launch-1.0` (Theora/Vorbis -> `.ogv`), and saves by default to `~/Videos/thps_YYYYMMDD_HHMMSS.<mp4|ogv>`.

## Remaining Core Change Requests (Not Applied)

- **`--ghosts` CLI shorthand flag:** Ghosts is already enabled by default via `THPS_REGISTER_EXPERIMENT` and selectable exclusively via `--experiment ghosts`. If a dedicated `--ghosts` alias flag is wanted later, add `else if (a == "--ghosts") o->experiments.push_back("ghosts");` in `engine/src/main.cpp` (`parse()`).
- **Multiple experiments sharing `Renderer::set_post_scene`:** `Renderer::set_post_scene` currently holds a single callback, so running `portal` and `ghosts` together will have the later-initialized hook overwrite the callback. Launching with `--experiment ghosts` avoids this cleanly.

## What Was Not Verified

- `glslangValidator` is not installed in this environment, so external CLI `glslangValidator` linting was skipped (shaders were compiled and linked in a real Mesa OpenGL ES 3.2 / GLSL ES 3.00 context via `thps::build_program` in `exp_ghosts_ghosts_gl_headless`).
- Interactive live playtesting with a retail `.thpkg` (real Warehouse level + real `hawk.psx` skinned character path) was not run in this headless session.

## Verification Output (`./scripts/verify_slice.sh`)

```text
100% tests passed, 0 tests failed out of 22

Total Test time (real) =   0.28 sec
=== [4/4] GLES 3.0 shader lint ===
GL_VERSION: OpenGL ES 3.2 Mesa 26.2.4
GL_SHADING_LANGUAGE_VERSION: OpenGL ES GLSL ES 3.20
level + debug + text shaders OK; strict GLES 3.0 (no gl_ClipDistance); renderer initialised
=== slice verified ===
```

Direct ghost test output:
```text
ghosts_headless OK: 9,000+ tick unlimited spawn/loop/wrap, tints, HUD, and reset verified
ghosts_gl_headless OK: strict GLES 3.0 shaders compiled/linked, 410 translucent ghost pixels drawn
```

## Playtest Command

```bash
build/engine/thps_viewer ~/.local/share/thps-unified/thps1.thpkg --level warehouse --skate --experiment ghosts
```
