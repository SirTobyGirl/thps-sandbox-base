# THPS-Tonyverse (`tonyverse`) — Hand-back

## Implemented
- [tonyverse_sim.h](tonyverse_sim.h): Pure deterministic simulation (zero GL/SDL):
  - `compute_flip_plane_y(...)`: probes upward for indoor roofs and places the invisible gravity-flip plane safely below any ceiling (or `+290` units above spawn outdoors).
  - `mirror_matrix_y(flip_y)`: exact Y-mirror matrix `(x, y, z) -> (x, 2*flip_y - y, z)`.
  - `step_player_gravity(...)`: keeps **default THPS gravity** on flat ground and in the air, tracks ramp contact (`ramp_grace_ticks` on sloped ramps, vert faces, and launch geometry), boosts ramp takeoff velocity (`ramp_target` up to `68 u/t` scaled by approach speed) so moderate-speed ramp launches reach `flip_y`, flips `inverted`, reflects height & velocity cleanly with a crisp pull push (`kFlipPushQ12`) into the mirrored level, reflects camera Y for C0 world continuity, and starts a 16-tick smooth 180-degree roll.
  - `compute_world_camera(...)` & `transform_skater_vertices(...)`: smoothstep 180-degree barrel roll for both chase camera and posed character mesh.
  - `adjust_input_for_inversion(...)`: swaps horizontal steering/spin when inverted so screen-left/right stay natural.
- [tonyverse_experiment.cpp](tonyverse_experiment.cpp): Registered `tonyverse` `ExperimentHook`:
  - Renders the upside-down mirrored level suspended above `flip_y` via `Renderer::set_post_scene` with `flip_winding = true` (`GL_CCW`) and `clip_plane = (0, -1, 0, flip_y)` (stripping indoor ceilings so both worlds open directly into each other).
  - Emits neon cyan/magenta warp burst `FxLine` streaks on every gravity flip and shows `TONYVERSE | RAMP LAUNCH FLIP`, `WORLD: NORMAL/UPSIDE-DOWN`, `FLIPS`, and jump altitude readout.
- [tests/tonyverse_headless.cpp](tests/tonyverse_headless.cpp): deterministic unit checks covering mirror math, indoor/outdoor flip-plane placement, default flat-ground gravity/ollie preservation, moderate-speed ramp launch boost, gravity flip + camera C0 continuity + smooth 180-degree roll, skater rigid rotation, and input swap.

## Core Additive Hooks Added (User-Requested Feature)
- `RenderSettings::flip_winding` (`engine/src/renderer.{h,cpp}`): flips `GL_CW`/`GL_CCW` for mirrored passes (`det < 0`).
- `Context::{has_camera_override, camera_override, has_clip_plane, clip_plane, transform_character}` (`engine/src/experiments/experiment_hook.h`, `engine/src/main.cpp`).
- Mode description `"MIRRORED GRAVITY FLIP"` in `engine/src/start_menu.cpp`.

## Verification
- `./scripts/verify_slice.sh` passed (**29/29 CTest passed**, including `exp_tonyverse_tonyverse_headless`, Rust + clippy + GLES 3.0 shader lint, ending with `=== slice verified ===`).
- Captured offscreen in-game screenshots in Warehouse (`--skate --experiment tonyverse`) showing both the suspended upside-down mirrored level overhead and a live gravity flip into the upside-down world.
- *Not verified:* live interactive 2-controller play in a foreground window.
