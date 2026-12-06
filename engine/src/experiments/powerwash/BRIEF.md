# THPS-Powerwash — Experiment Brief

The reverse of THPS-Paint: every opaque surface in the level starts coated in a thick, wet **brown-and-grey liquid grime/dirt layer**, and skating over ramps, floors, rails, and walls power-washes that section clean to reveal the level textures underneath.

## Design

- **Level-wide dirt coating:** Built at `init()` directly from `Scene` opaque batches (`THPS_BLEND_OPAQUE`, excluding `hidden_models` and translucent glass), adaptively subdivided so large PS1 triangles wash smoothly at skateboard-width resolution.
- **Brown & grey liquid grime shader (`#version 300 es`):** Procedural 3D world-space swirl noise blending wet muddy brown, dark sludge, and grey silt with specular wet liquid sheen, vertical drip streaks on walls, and organic ragged wash boundaries that dissolve away as dirt reaches `0`.
- **Skater washing + pressurized water spray:**
  - Direct board-scrub capsule sweep while riding on ground, ramps, rails, and wallrides (leaves no gaps at high speed).
  - Pressurized water-jet droplets shooting from the board (including mid-air!), swept against `CollisionWorld` (`Query::Bullet`) to wash surfaces on impact.
  - Combo-scaled pressure (`PSI 1.0x–3.0x`) and a radial powerwash blast on stomping a landed combo.
- **Controls & HUD:**
  - `P` — toggle washing ON/OFF (starts ON)
  - `O` — re-dirty the entire level back to 0.0% clean
  - `[` / `]` — cycle nozzle width (`NARROW`, `STANDARD`, `WIDE`)
  - Top-right overlay: `WASH ON/OFF: XX.X% CLEAN | NOZZLE | PSI X.Xx`

## Rules

- Modular inside `engine/src/experiments/powerwash/` via `ExperimentHook` (`THPS_REGISTER_EXPERIMENT`). Zero core engine edits.
- Strict GLES 3.0 (`#version 300 es`), 64-bit clean C++20 (`-Wall -Wextra -Werror`), deterministic 30 Hz simulation.
- Note: shares `Renderer::set_post_scene` with `paint` and `portal`; launch with `--experiment powerwash`.
