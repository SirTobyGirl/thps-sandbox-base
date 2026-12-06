# THPS-Figure8 (`figure8`) — Hand-back

## Implemented
- [figure8_planet.h](figure8_planet.h):
  - `Figure8Planet`: closed smooth-cornered square-edged Figure-8 manifold in `(Z, Y)` extruded along `X` with pinched waist width (`half_w` `920` -> `560`) and continuous surface-mounted grind rails.
  - `extract_warehouse_textures(const Scene*)`: reads 4 distinct opaque Warehouse textures (wood floor, brick wall, steel/concrete crest, industrial rail metal) at runtime with zero hardcoded retail data and synthetic headless fallback.
  - `build_planet_mesh(...)`: generates the full 3D planet geometry, raised guard walls, solid side skirts, and elevated grind rails with verified `GL_CW` front-face winding.
  - `step_planet_skater(...)`, `planet_camera_view(...)`, `orient_skater_to_planet(...)`: deterministic 30 Hz planetary gravity physics, wall-jump gravity pull back into vertical walls, flip/grab/grind tricks, and smooth 3D planetary chase camera.
- [figure8_experiment.cpp](figure8_experiment.cpp): Registered `figure8` `ExperimentHook` using `Renderer::upload_custom_level`, `Context::transform_character`, and `Context::camera_override` (supports 1P & 2P split screen).
- [tests/figure8_headless.cpp](tests/figure8_headless.cpp): Verifies closed manifold zones, full 360-degree planetary ride (lower ground -> vertical wall -> wall-jump landing back on the wall -> top crest -> backside -> underside), mesh generation, and GLES 3.0 upload + render.

## Verification
- `./scripts/verify_slice.sh` passed (**32/32 CTest passed**, including `exp_figure8_figure8_headless` and updated `exp_tonyverse_tonyverse_headless`, ending with `=== slice verified ===`).
- Captured offscreen in-game screenshots using real Warehouse textures (`--level warehouse --skate --experiment figure8`).
