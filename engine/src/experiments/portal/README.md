# THPS + Portals (experiment `portal`)

A Blue / Orange portal pair for the skater, ported from the parent project's portal proof of concept. **Experimental.**

- **F** / **L2 (Left Trigger)** fires P1's **Blue** portal; **G** / **R2 (Right Trigger)** fires P1's **Orange** portal along the skater's heading. In 2P split screen, P2 has an **independent portal set**: **L2** fires **Cyan** and **R2** fires **Magenta**—and both P1 and P2 can jump through each other's portals seamlessly.
- **Spawn Level-Link Portal (Purple):** A freestanding Purple portal near spawn links directly to a preloaded second level in memory (`-> SCHOOL`, `-> BURNSIDE`, etc.) with a live real-time 3D preview and instant seamless crossing (carrying momentum, combo, and chase camera across levels). Change the linked destination level on the Boot Mode screen (`Q`/`E` or `L1`/`R1`) or live from the Pause menu (`Esc`/`Start` -> `PORTAL LINK`), with a `"PLEASE WAIT"` loading screen while levels preload into memory.
- Skate through a portal: the skater and the chase camera come out of the other one with **momentum, combo and special meter kept**
  (the exact transform M = T_B R180 T_A^-1). Portals show the other side live — including Tony Hawk's character mesh (and P2 in split screen) — via offscreen half-resolution views, clipped behind the exit
  portal in the level shader's fragment stage (strict GLES 3.0, no `gl_ClipDistance`), with recursive portal-in-portal viewports up to depth 3 (`PortalRenderer::kMaxDepth = 3`).
- Run: `thps_viewer thps1.thpkg --level warehouse --skate --experiment portal` (it is also on by default with the other experiments).
- Headless / demo capture, no keyboard: `THPS_PORTAL_FIRE=90,110 thps_viewer thps1.thpkg --skate --ticks 420 --hold up,left --experiment portal --screenshot out.png`
  fires at logic ticks 90 and 110. (Warehouse, `up,left`, those ticks: Orange and Blue are placed and the skater crosses once at 41 u/t in and out.)

## Files

| File | What |
|---|---|
| `portal.h/.cpp` | the rules, pure logic in `thps::phys`: portals, orb, wall placement and flatness check, the transform, the swept crossing test, wall apertures |
| `portal_render.h/.cpp`, `portal_shaders.h` | GLES 3.0 views and quads (the shaders are embedded here, not in the core shader list) |
| `portal_character.h/.cpp` | Portal-mode Chell character model & 256x256 procedural PS1 texture atlas (modifies Tony Hawk's rigged mesh in-place, sculpts waist/trousers, attaches low-poly ponytail, tied orange waist wrap & Long Fall Boot heel springs, and re-decks the board) |
| `portal_experiment.cpp` | the hook: input, shot, crossing, carrying the chase camera through, Chell character override, overlay |
| `tests/portal_logic_headless.cpp` | 115 checks on a synthetic box room (transform, orb and queue, direct Blue/Orange firing, P2 Cyan/Magenta independent set & cross-jumping, hitscan, nudge and forgiveness, flatness, the skater through a pair with momentum, level-link records) |
| `tests/portal_character_headless.cpp` | 51 checks covering Chell's 256x256 procedural texture atlas, synthetic skater rigging/sculpting/attachments (front & sideways stance), and GLES 3.0 upload + render |
| `tests/portal_gl_headless.cpp` | the shaders compile and link in a real ES 3.0 context, strict GLES 3.0, targets complete, views and recursive portal-in-portal views render (SKIP line, exit 0, when no context) |

## Not included (and why)

- **Level-to-level doors** (the pre-mapped network of three doors per level, the portal menu, crossing into another level): they need a pool of
  loaded scenes and sessions that the main loop swaps between, which the sandbox's single-scene loop does not have. Their records
  (`Portal::slot`, `place_link`, `link_portal`) are still in `portal.h` and tested, unused by the experiment.

## Core changes this needed (additive)

- `SkateSession::mutable_camera()`: the chase camera must be carried through the portal with the skater.
- `ExperimentHook::after_tick(const Context&)`: called after the skater stepped, so a crossing is applied before the frame is drawn (without it the
  skater would be drawn one frame past the portal plane).
- `RenderSettings::include_characters`: allows `scene_only` portal offscreen passes to draw the active skater mesh(es) with the clip plane active, without invoking `post_scene` or HUD overlays.
- `Context::input2` & trigger pass-through (`sp_toggle` / `sp_dodge` for `L2` / `R2`): lets both P1 and P2 fire Blue (`L2`) and Orange (`R2`) portals independently.
- `Character::set_mesh_override`, `Renderer::upload_character_mesh` / `upload_enemy_custom_mesh`, and `Context::character` / `character2`: allows `portal` mode to swap in the modified Chell character mesh & procedural texture atlas for P1 and P2 while keeping Tony Hawk untouched in all other modes.
