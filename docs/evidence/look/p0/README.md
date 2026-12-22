# Look quality P0 — baseline (the "before" of every later phase)

Captured 2026-12-22 on the **RTX 1000 Ada laptop** (driver 596.71), Release editor built from the
`feat/look-quality` worktree at `706a9622` plus the uncommitted P0 changes (tier setting, door-route
fix; no shader or lighting change), 1600x900 window, present mode IMMEDIATE, time of day paused at
14:00. **No RTX 4090 numbers exist yet.**

The images, clips and raw JSON beside this file are git-ignored (`docs/evidence/**/*.png|mp4|json|jsonl`):
they exist on the machine that captured them. Everything needed to take them again is in the repo
(`tools/look_lab.py`, `tools/look_capture.py`, `tools/look_clip.py`, `tools/perf_harness.py`) and the
numbers are in the tables below.

## What produced each scene

| Scene | Provenance |
|---|---|
| `looklab/` | **Hand-placed rig**, `tools/look_lab.py` on the `LookLab` project (Flat world, flora off). Read back cube for cube: 612,832 rig voxels, 0 missing, 0 extra, 0 wrong (`looklab/rig_verify.txt`); the same check was red on the fresh world before the build. |
| `ravenmere/` | The `town` scene of a private copy of the Ravenmere project (`PhyxelProjects/LookBaseline/Ravenmere`). Scene checked before capture: active scene `town`, street cell (-30,17,15) reads Cobblestone (`ravenmere/scene_check.txt`). A first run that had captured the title menu was discarded. |
| `worldforge_blocked/` | **Not captured.** See "Scenes still owed". |

## Timings (median of 3 repeats x 240 GPU frames, `perf_harness.py sample`)

GPU scopes nest (Scene Pass contains Grass, Far Terrain and the voxel draw); do not add them.

### Look Lab

| Pose | GPU frame ms | CPU frame ms | fps | Largest scopes (ms) |
|---|---|---|---|---|
| posts_corridor | 15.9 | 16.2 | 62 | Scene Pass 13.7, Far Terrain 4.4, VoxFound Preview 4.3, Grass 4.3 |
| posts_oblique | 23.0 | 24.0 | 42 | Scene Pass 20.7, Grass 9.4, VoxFound Preview 5.3, Far Terrain 5.2 |
| lamp_bay0 | 15.4 | 15.7 | 64 | Scene Pass 13.1, Far Terrain 6.7, VoxFound Preview 3.4, Grass 2.2 |
| lamp_bay1 | 16.8 | 16.8 | 60 | Scene Pass 14.4, Far Terrain 6.3, VoxFound Preview 4.5, Grass 2.8 |
| lamp_bay2 | 17.4 | 17.7 | 56 | Scene Pass 15.0, Far Terrain 6.3, VoxFound Preview 5.2, Grass 2.8 |
| lamp_bay3 | 16.1 | 16.8 | 60 | Scene Pass 13.9, Far Terrain 6.3, VoxFound Preview 4.5, Grass 2.3 |
| materials | 13.8 | 14.2 | 70 | Scene Pass 11.7, VoxFound Preview 5.0, Grass 4.9, GI Probes 1.5 |
| materials_low | 15.8 | 15.7 | 63 | Scene Pass 13.4, Grass 5.2, Far Terrain 4.5, VoxFound Preview 3.0 |
| bays | 16.0 | 15.3 | 62 | Scene Pass 13.6, Far Terrain 5.7, VoxFound Preview 3.6, Grass 3.5 |
| bay_roofed | 15.0 | 20.2 | 49 | Scene Pass 12.6, Far Terrain 6.4, VoxFound Preview 3.1, Grass 2.3 |
| bay_open | 14.9 | 14.9 | 67 | Scene Pass 12.5, Far Terrain 6.3, VoxFound Preview 3.0, Grass 2.4 |
| bay_holed | 14.8 | 15.1 | 66 | Scene Pass 12.4, Far Terrain 6.2, VoxFound Preview 2.9, Grass 2.4 |
| movers | 21.7 | 22.2 | 45 | Scene Pass 19.3, Far Terrain 7.3, Grass 6.0, VoxFound Preview 4.6 |
| overview | 20.1 | 20.1 | 50 | Scene Pass 17.9, Grass 9.5, VoxFound Preview 4.8, Far Terrain 2.7 |

### Ravenmere town

| Pose | GPU frame ms | CPU frame ms | fps | Largest scopes (ms) |
|---|---|---|---|---|
| spawn_looking_east | 28.3 | 28.9 | 35 | Scene Pass 24.4, VoxFound Preview 13.2, Far Terrain 4.7, Grass 4.3 |
| street_from_west | 22.0 | 23.0 | 44 | Scene Pass 18.2, VoxFound Preview 6.4, Grass 5.0, Far Terrain 4.7 |
| interior_stair | 31.4 | 32.8 | 30 | Scene Pass 27.4, VoxFound Preview 16.3, Grass 4.7, Far Terrain 4.3 |

## What the baseline says before any effect is built

1. **The laptop has no headroom.** The one-chunk lab runs at 42 to 70 fps and the town at 30 to 44.
   On this machine the town is already at the 30 tier, so "off costs nothing" (G1) and the tier
   knobs are not optional here.
2. **Far terrain costs 6 to 7 ms inside a sealed room** (lamp bays, roofed bay), where none of it
   can be seen. The far tiers are not in the depth prepass, which the P2a surface prepass is
   planned to change. That is time P2 may give back; measure it then.
3. **One Mirror voxel anywhere costs 6.2 to 19.7 ms** (`looklab/with_mirror/`): the planar reflection
   pass re-draws the scene even when the mirror is out of view. The Mirror was taken out of the lab
   for that reason. In the top-down still of that run the Mirror block's top face is black.
   Neither is touched by P0; both matter to P5.

## Stills and clips

- `looklab/baseline_<pose>.png` (14), `ravenmere/baseline_<pose>.png` (3), and a
  `baseline_contact_sheet.png` in each folder. Poses: `poses.json` in each folder. The frames are
  the whole editor window; the viewport is the rectangle x 245, y 45, 950 x 625. The HP bar and
  compass are in frame (no route to hide the HUD was looked for).
- `looklab/baseline_<path>.mp4`: `posts_strafe`, `posts_walk`, `posts_spin`, `materials_dolly`,
  `movers_door` (door swings open). `ravenmere/baseline_street_walk.mp4`, `baseline_street_turn.mp4`.
  Real-time desktop-duplication capture of the viewport at 60 fps requested; each row of
  `baseline_clips.json` records the fraction of frames that differ from the one before (0.73 to
  0.95 here; a frozen or covered capture is rejected). The capture itself costs frame time: clip
  timings are not perf numbers.
- Defects in frame, for later before/after pairs: stair-stepped post edges and thin-post breakup
  (`posts_*`), the lamp bar's shadow edge for each emitter size (`lamp_bay0..3`), dark metals
  (`materials*`, `bay_*`), a flat interior corner (`ravenmere/interior_stair`).
  **Not in any still yet:** an LOD dither fade, and haze missing on distant grass. Both need a
  large streamed world.

## Scenes still owed

`LookQualityPlan.md` section 3 names six scenes. Two are captured. The other four:

| Scene | State |
|---|---|
| Lighting Lab (StructGenTest) | Not run. Its builder (`tools/lighting_lab.py`) calls the `generate_world` job, which this branch refuses ("today's world generation was removed"), and reads the world back through `/api/world/scan`, which returns nothing for the 1/8 m world. It needs the same port `look_lab.py` got (voxel-unit fills, `scan_micro`). |
| Dense forest | The `DenseForestPerf` project does not exist on this laptop. |
| WorldForge settlement from a hill, lake shore | The `WorldForgeBaseline` world did not come up on this branch on this laptop: the main loop gave no answer for about 2 minutes after boot; after a successful `worldforge_focus` on a built site there was still no terrain there, no resident chunks, 135 far tiles pending and unchanged for 3 minutes, and ~275 ms frames. Raw responses: `worldforge_blocked/responses.txt`. Not investigated further. |

## The tier route

`quality_route_roundtrip.json`: ten checks against the live engine, all passed (default; set tier and
overrides; GET equals the POST echo; override resolved; clamp reported; a bad request applies
nothing; malformed JSON refused; reset changes the state; the echoed state replays exactly; restore).
Unit tests: `QualitySettingsTest`, 9 of 9 pass; with the table and the all-or-nothing rule broken on
purpose, `EveryEffectIsOffInEveryTier` and `ABadRequestAppliesNothing` fail and the other 7 pass.
