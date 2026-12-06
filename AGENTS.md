# AGENTS.md: rules for AI agents working in this repository and its forks

This is a small, clean-room sandbox for experiments on a PlayStation Tony Hawk's engine. These rules are not negotiable. If one blocks the
task, stop and say so in the hand-back note (below) instead of working around it.

## 1. Stay modular

- All new feature code **and** its tests go in `engine/src/experiments/<name>/`, wired through `ExperimentHook`
  (`engine/src/experiments/experiment_hook.h`: `init`, `fixed_tick`, `after_tick`, `render_overlay`, `shutdown`; register with `THPS_REGISTER_EXPERIMENT`).
  CMake builds every `<name>/*.cpp` into the viewer and every `<name>/tests/*_headless.cpp` into a ctest on its own.
- Do not edit core physics, camera, collision, renderer, scene or `main.cpp` unless it is strictly necessary. If you think it is, **do not do it**:
  write a core change request (what, where, why the hooks are not enough, the measured cost) in your hand-back note and stop for that item.
  A core edit that was explicitly approved goes in its own commit with the reason in the message.
- Experiments run in the viewer's fixed 30 Hz loop. Keep gameplay-affecting state deterministic (no wall-clock, no unseeded random, no
  floating-point order that depends on the machine); rendering-only state may do what it likes.

## 2. Strict GLES 3.0 shaders

- Never use desktop-only GLSL: no `gl_ClipDistance`, dual-source blending, `GL_BGRA` uploads, `#version` above `300 es`, geometry or tessellation
  stages, `gl_FragData` arrays beyond what ES 3.0 allows, or extensions that are not core in ES 3.0.
- This base lints shaders by compiling them in a real ES 3.0 context (`engine/tests/shader_check.cpp`, run by `verify_slice.sh`). A shader you add
  must be compiled in your experiment's headless test the same way (`thps::build_program`, as `shader_check.cpp` does) and also pass
  `glslangValidator -S <vert|frag> --target-env opengl` if it is installed. Shaders that are later promoted into THPS-Unified must pass its
  Tier 4 `glslangValidator` lint, so write them that way from the start.
- Prefer none: flat-colour `FxLine` prisms and the text panels need no shader of your own.

## 3. 64-bit clean C++20 and clean-room hygiene

- C++20, `-Wall -Wextra -Werror` clean. 64-bit only: no 32-bit pointer casts, no `int`/`long` for sizes or addresses (`size_t`, `uintptr_t`,
  fixed-width types). Do not widen or narrow the physics' fixed-point types casually.
- No hardcoded retail asset paths and no embedded retail data (tables, names, models, sounds, textures). Everything retail is read at run time from
  a package the user built from a disc they own. Test fixtures are synthetic (`thps-extract make-fixture`), never extracts.
- **Never commit** discs or images (`.bin .img .iso .cue`), BIOS files, `.thpkg` packages, or anything derived from them (screenshots of retail
  content, audio, `.psx`, `.rec`, `.xa`, `.str`). `.gitignore` covers them; do not override it or use `git add -f`.
- Clean-room: write from format specifications and observed behaviour, not from another project's source. Never open `refs/TonyWasAProSkater`
  (it is not in this repository and must stay that way). Do not paste code from decompilations or other recompilation projects.

## 4. Always pass the gate

- Add at least one headless test for every experiment (`engine/src/experiments/<name>/tests/<something>_headless.cpp`; no disc, no window needed).
- Run `./scripts/verify_slice.sh` before finishing any task and paste the end of its output in the hand-back note. It must end with
  `=== slice verified ===`. If it cannot run (no GLES 3.0 context), say exactly what was skipped.
- Fix warnings and failures instead of silencing them. Do not weaken or delete an existing test to make the gate pass.

## 5. Hand-back (so Claude can pick the work up)

Every experiment folder has a `BRIEF.md` (what to build) and a `HANDBACK.md` (what happened). When you stop, fill in `HANDBACK.md` honestly and
completely, including what you did **not** verify. Do not report something as done that the gate did not show.

### Current experiments

- **`engine/src/experiments/paint/` (THPS-Paint):** active work in progress — read its `HANDBACK.md` before continuing. Currently implements:
  - Controls: `P` toggle pouring, `O` clear paint, `[` / `]` colour picker (`AUTO` + 8 `kPalette` colours), top-right `PAINT ON/OFF | N splats | COLOR | FLOW X.Xx` overlay.
  - Thick falling fluid pouring from the back tail of the skateboard (including mid-air), swept against `CollisionWorld` (`Query::Bullet`) and coating surfaces via a strict `#version 300 es` shader (`paint_shader.h`, `paint_gl.h`, hooked through `Renderer::set_post_scene`).
  - Level-wide persistence: 3D spatial-cell + normal-bucket grid (`65,536` cells, `O(1)` incremental `glBufferSubData`) so paint never disappears as you skate.
  - Combo-scaled paint output: active combo multiplier, combo score, total score, and SPECIAL drive paint volume (`FLOW 1.0x`–`6.0x`), drop count, spray fan, and puddle size, with a radial splash burst on stomping a landed combo.
  - Note: `ghosts`, `paint`, `portal`, and `powerwash` all use `Renderer::set_post_scene` (single callback slot); interactive `--skate` runs now open a boot Game Mode Selector automatically (or pass `--experiment <name|none>`).
- **`engine/src/experiments/ghosts/` (THPS-Ghosts):** records 30-second (900-tick) clips at 30 Hz and spawns looping translucent Fresnel-tinted skater ghosts (`#version 300 es`, `R` resets ghosts & timer).
- **`engine/src/experiments/powerwash/` (THPS-Powerwash):** the reverse of THPS-Paint — coats all opaque level geometry in a wet brown-and-grey liquid grime shader (`#version 300 es`), and riding over ramps/floors/rails + pressurized water-jet spray clears that section clean (with area-weighted `% CLEAN` HUD, `P` toggle wash, `O` re-dirty, `[` / `]` nozzle width, combo-scaled `PSI 1.0x–3.0x`).
- **`engine/src/experiments/portal/` (THPS + Portals):** sibling experiment registered in the same tree.

## Quick reference

```bash
./scripts/verify_slice.sh                                   # the gate (Rust, FFI, headless tests, shader lint)
cmake -S . -B build -G Ninja && cmake --build build         # build only
build/engine/thps_viewer thps1.thpkg --skate                # play your own package
build/engine/thps_viewer --list-experiments                 # what is registered
./engine/src/experiments/paint/run_paint.sh                 # build & play THPS-Paint (reads ~/.local/share/thps-sandbox/thps1.thpkg or $THPS_PKG)
./engine/src/experiments/paint/run_paint.sh --verify        # run verify_slice.sh + real-package Warehouse checks + paint smoke screenshot
```
