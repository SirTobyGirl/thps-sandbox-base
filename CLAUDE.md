# CLAUDE.md — Project Guide & Release Hand-off

Read [AGENTS.md](AGENTS.md) first: all rules there are non-negotiable (strict GLES 3.0 `#version 300 es`, 64-bit clean C++20, clean-room hygiene, **never commit** `.bin`/`.img`/`.iso`/`.cue`/`.thpkg`/screenshots/retail data, and always pass `./scripts/verify_slice.sh`).

## Current Working Tree State (Ready to Commit & Release)

All local changes are verified on Linux (`./scripts/verify_slice.sh` → **32/32 tests passed**, `=== slice verified ===`; `cargo clippy -p thps-launcher --all-targets -- -D warnings` → **0 warnings**).

### 1. User-Approved Core Engine & Launcher Changes
Per `AGENTS.md` Rule 1, all core edits below were explicitly requested and approved by the user — commit them with the reason in the commit message:
- **Boot Game Mode Selector & In-Game Start Menu** (`engine/src/start_menu.{h,cpp}`, `engine/src/main.cpp`, `engine/tests/start_menu_headless.cpp`):
  - Interactive `--skate` launches open `BootModeMenu` (`CLASSIC`, `GHOSTS`, `PAINT`, `PORTAL`, `POWERWASH` + level cycling).
  - `Esc` / Gamepad `Start` opens `StartMenu` with **Resume**, **Restart Level**, **Level Select** (live reload on same window), **Game Mode** (live mode switch), **Options (Controllers / 2P)**, **Record Gameplay**, and **Quit**.
- **2-Player Vertical Split Screen & Multi-Controller Routing** (`engine/src/player_input.h`, `engine/src/main.cpp`, `engine/src/renderer.h`, `engine/src/experiments/experiment_hook.h`, `engine/tests/player_input_headless.cpp`):
  - Pressing any button on a 2nd controller splits the screen down the middle and spawns a 2nd animated Tony Hawk (`Renderer::upload_enemy_mesh` / `set_enemy_instances`).
  - `Start Menu → Options` lets users toggle split screen, assign detected pads to Left (P1) or Right (P2), swap sides, or **Pass Pad to P2** (P1 = KB+Mouse, P2 = Controller).
  - `Context::session2`, `Context::input2`, and `Context::active_player` wire full 2P support (including P2 trigger inputs `L2`/`R2`) across Classic and all 4 experiments.
- **Live Gameplay Video + Audio Recording** (`engine/src/video_recorder.{h,cpp}`, `engine/src/audio/audio_out.{h,cpp}`, `engine/tests/video_recorder_headless.cpp`):
  - `F9` / `--record [OUT]` / Start Menu toggle captures 30 FPS RGBA + 44.1 kHz stereo PCM (`ffmpeg` `.mp4` or `gst-launch-1.0` `.ogv`) to `~/Videos/` on Linux (cleanly stubbed on Windows/Android).
- **Cross-Platform Release & `.bin` Auto-Packing** (`CMakeLists.txt`, `engine/CMakeLists.txt`, `engine/src/gl_api.{h,cpp}`, `engine/src/gl_context.h`, `engine/src/android_bridge.cpp`, `rust/thps-ffi/src/lib.rs`, `engine/include/thps_ffi.h`, `android/`, `.github/workflows/release.yml`, `.gitignore`):
  - `thps_pack_disc` FFI packs `.bin`/`.cue`/`.img`/`.iso` → `.thpkg` on Linux, Windows, and Android (`thps_viewer` also auto-packs `.bin` args / drag-and-drop).
  - Windows dynamic GLES 3.0 loader via `SDL_GL_GetProcAddress` (`gl_api.{h,cpp}`) with Core 3.3 fallback.
  - Android `arm64-v8a` Gradle/NDK project (`android/`) with `SetupActivity` (document picker `.bin` → on-device `nativePackDisc` → `.thpkg`) and `ThpsGameActivity` (`SDLActivity`).
- **Startup Launcher** (`rust/thps-launcher/`): Level dropdown read directly from `.thpkg` header/TOC, Game Mode dropdown (`Ask on boot` / `Classic` / `Ghosts` / `Paint` / `Portal` / `Powerwash`), and `Record gameplay` toggle.

### 2. Experiments (`engine/src/experiments/`)
- **`paint/` (THPS-Paint):** Persistent spatial-cell fluid painting + combo-scaled flow + **10 Paint Can collectables** (`paint_cans.h`: 3x giant spinning spray cans inside counter-rotating 3D open-frame boxes hovering at `y + 82`, 216-glob 3x omni-directional paint explosion + splash ring on hit, immediate replacement spawn, oldest uncollected can relocated every 30s / 900 ticks) + 2P support.
- **`powerwash/` (THPS-Powerwash):** Reverse of Paint — coats opaque level geometry in a wet brown-and-grey liquid grime shader (`#version 300 es`), riding + pressurized water jets clean surfaces (`% CLEAN` HUD, `P`/`O`/`[`/`]`, combo-scaled PSI) + 2P support.
- **`ghosts/` (THPS-Ghosts):** 30-second looping Fresnel-tinted clones + 2P support.
- **`tonyverse/` (THPS-Tonyverse):** Free skate with an upside-down horizontally mirrored copy of the level suspended overhead, an invisible gravity-flip plane between both worlds, default THPS gravity with boosted ramp launch height so moderate-speed ramp launches reach the flip plane, and smooth 180° skater & chase-camera rotation when flipping between the normal and upside-down mirrored worlds (1P & 2P).
- **`figure8/` (Planet Figure-8):** Experimental gravity-bending square-edged Figure-8 skate planet built at runtime using textures extracted from the loaded Warehouse scene (`Renderer::upload_custom_level`). Starts on traditional flat ground, curls smoothly into a vertical wall (jumping pulls straight into the wall), and wraps up and over the top onto the backside and underside of the map with 3 continuous planetary grind rails (1P & 2P).
- **`portal/` (THPS + Portals):** P1 Blue/Orange (`F`/`L2`, `G`/`R2`) + **P2 independent Cyan/Magenta (`L2`, `R2`) portal sets** (both players can jump through each other's portals), **freestanding Purple spawn level-link portal** to a preloaded destination level in memory (live 3D viewport + instant seamless cross-level skating carrying momentum/combo/camera; changeable from Boot menu via `Q`/`E`/`L1`/`R1` or Pause menu `PORTAL LINK`, with a `PLEASE WAIT` preloading screen), character rendering inside portals (`RenderSettings::include_characters`), recursive portal-in-portal viewports (`PortalRenderer::kMaxDepth = 3`), and **Portal-mode Chell character model & 256×256 procedural PS1 texture atlas** (`portal_character.{h,cpp}`).

## Release Upload Checklist for Claude

1. **Sanity-check git state (clean-room hygiene):**
   ```bash
   git status
   git remote -v
   ```
   - Confirm **zero** retail files (`.bin`, `.img`, `.iso`, `.cue`, `.thpkg`, `.psx`, `.png`) are untracked or staged.
   - Verify `origin` points to the intended GitHub repository (`SirTobyGirl/thps-sandbox-base.git` or user's fork).

2. **Commit cleanly (keep user-approved core changes clearly documented):**
   - Suggested commit split (or single clean sequence):
     1. Core engine + launcher changes (Start menu, Boot Mode Selector, 2P split screen, VideoRecorder, cross-platform `gl_api` & `thps_pack_disc` — note explicit user approval in commit message).
     2. Experiments (`powerwash/`, `ghosts/`, `paint/` Paint Cans & 2P updates, `portal/` 2P update).
     3. Android APK project (`android/`, `engine/src/android_bridge.cpp`) and GitHub Actions release workflow (`.github/workflows/release.yml`, `.gitignore`).

3. **Push and trigger the GitHub Release:**
   ```bash
   git push origin main
   git tag v0.3.0
   git push origin v0.3.0
   ```
   (Or use `gh workflow run release.yml -f release_tag=v0.3.0` after pushing `main`.)

4. **Monitor CI runners (`gh run watch`) and verify all 3 release assets:**
   - `linux-x86_64` → `thps-sandbox-linux-x86_64.tar.gz` (verified locally via `verify_slice.sh`)
   - `windows-x86_64` → `thps-sandbox-windows-x86_64.zip` (**not yet built locally** — watch for any MSVC `/W4 /WX` warnings or `SDL3.dll` path adjustments)
   - `android-arm64` → `thps-sandbox-android-arm64.apk` (**not yet built locally** — watch for NDK/CMake/Gradle/SDL3 Java path or signing hiccups)
   - If Windows or Android CI hits a build error, fix it on `main`, move the tag (`git tag -f v0.3.0 && git push -f origin v0.3.0`), and re-verify until all 3 assets are attached to the GitHub Release.
