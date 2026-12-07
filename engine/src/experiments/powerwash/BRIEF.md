# THPS-Powerwash — Experiment Brief

The reverse of THPS-Paint: ~70% of the level's ground, ramps, quarter pipes, and skateable objects (never vertical walls) are covered in huge named splots of **Radioactive Chemical Waste, Wet Mud, Oil Grime, and Graffiti**. Skating as the yellow-suited PowerWash cleaner with a handheld pressure washer blasts the spills clean whenever you have an active trick/combo score — with higher combos unleashing stronger water volume, realistic runoff down ramps and quarter pipes, 90% per-spill auto-clear, level lock progression, and a 5%-interval aerial helicopter timelapse playback at 100% clean!

## Design

- **Multi-stain named splots (~70% coverage, no walls):**
  - Built at `init()` from opaque level triangles with `normal.y >= 0.25` (floors, banks, ramps, quarter pipes, skateable tops; vertical walls and ceilings excluded).
  - Deterministic farthest-point seeding places 4–14 huge organic-edged splots calibrated to cover ~70% of all skateable area across 4 distinct `#version 300 es` stain materials: **Radioactive Chemical Waste** (glowing bubbling neon acid-green), **Wet Mud** (rich brown clay sludge), **Oil Grime** (dark grease with iridescent slick highlights), and **Graffiti** (multi-color spray tags with black outlines).
  - Each spill has an allocated name & individual progress % (`RADIOACTIVE SPILL #1`, `MUD PIT #2`, `OIL GRIME SLICK #3`, `GRAFFITI MURAL #4`, ...). Once any spill reaches **90% cleared**, the remaining 10% auto-clears immediately so you never hunt down a final speck.
- **Score/combo-gated handheld power washer & water runoff physics:**
  - Replaces Tony Hawk in-place with the yellow-suited PowerWash cleaner (`powerwash_character.{h,cpp}`) holding a pressure washer wand whose 3D nozzle swaps live (`0-DEG RED`, `15-DEG YEL`, `40-DEG WHT`) via `[` / `]` or `L2` / `R2`.
  - **Water ONLY turns ON when a trick/combo score is present** (`combo_tricks > 0 || combo_base > 0 || landed_bank > 0`), scaling flow (`0.9x–4.8x`), droplet count, jet reach, fan width, and wash radius with higher combos.
  - Water hitting sloped ramps and quarter pipes transitions into **surface-hugging runoff physics** (tangent-projected gravity running downhill along curved transitions, cascading off ledges, pooling on flat ground, and gradually draining away).
- **Level locks & "Break Lock" test override:**
  - In Powerwash mode, level 0 starts unlocked and clearing **50%** of a level automatically unlocks the next level.
  - Selecting a `[LOCKED]` level in either the Boot Mode Selector or Pause → Level Select opens a quick **"Break Lock?"** confirmation prompt (`YES - BREAK LOCK & PLAY/ENTER`) for instant testing access.
- **Helicopter aerial snapshots & 100% timelapse playback:**
  - Captures a far-away fixed aerial helicopter shot of the level + stains into an offscreen GLES 3.0 texture at `0%` and every `5%` cleaned (`5%, 10%, ..., 100%`).
  - Automatically plays back the framed timelapse photo sequence when `100%` cleared (press `Enter`/`Space` to close, `R` to replay, or `T` anytime to preview captured photos).

## Controls & HUD

- `P` — toggle washing ON/OFF (starts ON; sprays whenever a score/combo is active)
- `O` — re-dirty all splots & reset helicopter photos
- `[` / `]` or Gamepad `L2` / `R2` — cycle nozzle & swap the 3D powerwash nozzle model (`0-DEG RED`, `15-DEG YEL`, `40-DEG WHT`)
- `T` — toggle helicopter timelapse photo preview (`Enter`/`Space` close, `R` restart from 0%)
