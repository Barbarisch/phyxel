# P2 evidence — temporal anti-aliasing (LookQualityPlan P2)

**Status: first increment only, default OFF, NOT ready for sign-off.** 2026-12-25, laptop (RTX 1000 Ada),
first increment `15395764`, mover mask in the working tree on it. Everything here is the Look Lab (hand-placed rig, `tools/look_lab.py`).
Images, clips and JSON in this folder are git-ignored; the numbers below are the tracked record.

## What was built

The temporal resolve, following the reference engine's `taa.wgsl` and its constants: 8-sample Halton
jitter, history weight 0.92, Catmull-Rom history, velocity-scaled neighbourhood clamp, depth disocclusion
at 5-10%. Reprojection is from depth and the camera only. Switch: `POST /api/quality
{"overrides":{"taa.enabled":true}}`. The surface-class attachment and per-object motion are not built.

## What to look at

- `looklab/pair_<pose>.png` — full frame, off left, on right (7 poses, 14:00).
- `looklab/zoom_<pose>.png` — the same pair, a 240x160 px area at 4x.
- `looklab/pair_clip_posts_walk.mp4`, `pair_clip_materials_dolly.mp4`, `pair_clip_movers_hold.mp4` —
  side-by-side clips. Recorded and joined; **not watched by the author.**

## Measured (`tools/look_taa.py`, `looklab/taa_measure.json`)

Off -> on. Crawl = share of viewport pixels changing by more than 24/255 per 4 mm sideways camera step
(12 steps, effect time frozen). Flicker = share changing by more than 8/255 between stills 0.25 s apart,
camera still, effect time running. Sharpness = mean luma gradient of a still.

| Pose | Crawl | Flicker | Sharpness |
|---|---|---|---|
| posts_oblique | 5.98% -> 1.75% | 0.94% -> 0.15% | 9.86 -> 7.98 |
| posts_corridor | 9.41% -> 6.84% | 0.31% -> 0.12% | 8.96 -> 7.51 |
| grass_low | 7.26% -> 3.81% | 3.67% -> 1.14% | 5.49 -> 4.36 |
| materials | 0.70% -> 0.03% | 0.74% -> 0.05% | 5.42 -> 4.30 |
| materials_low | 7.72% -> 5.62% | 1.67% -> 0.38% | 8.26 -> 6.94 |
| overview | 2.25% -> 0.19% | 1.38% -> 0.09% | 6.55 -> 4.62 |
| movers | 7.32% -> 4.18% | 6.53% -> 1.80% | 9.38 -> 7.46 |

Controls (each config measured twice): crawl and sharpness repeat within 0.4 points and 0.2; flicker does
not repeat well on grass_low (off 3.67 / 2.35, on 1.14 / 0.48) or movers (on 1.80 / 4.10) — read flicker
there as a direction, not a number.

**Cost** (`looklab/perf8_taa.jsonl`, 8 interleaved pairs): overview +0.243 ms (95% CI +0.194..+0.293),
glow_3x3 +0.193 ms (+0.184..+0.229), on a 28 ms frame.

## Open problems

1. **Still-frame softening: measured against a ground truth, and mostly closed** (`truth/`,
   `tools/look_taa_truth.py`). The engine is held on each of the eight jitter samples in turn
   (`taaPinSample`, no resample) and the eight raw stills are averaged: that is the supersampled image an
   ideal resolve converges to. Mean gradient, Look Lab 14:00, effect time frozen:

   | Pose | Off | Truth | Reference (bilinear current) | Shipped (Catmull-Rom current) |
   |---|---|---|---|---|
   | posts_corridor | 8.93 | 8.12 | 7.39 | 8.01 |
   | posts_oblique | 9.84 | 8.69 | 7.99 | 8.56 |
   | materials | 5.42 | 4.85 | 4.33 | 4.70 |
   | materials_low | 8.24 | 7.56 | 6.83 | 7.43 |
   | bays | 6.34 | 5.56 | 5.06 | 5.43 |

   So 8-12% of the drop is aliasing leaving (truth against off); the reference's bilinear resample of the
   current frame cost a further 9-11%; the Catmull-Rom resample, now the default, is 1-3% below truth.
   RMS difference from truth (8-bit steps): off 3.0-5.4, reference 1.6-3.4, shipped 1.3-3.2. Controls: off
   against off 0.2-0.8, a pinned sample against itself 0.06-0.19, pinned sample 1 against 2 5.2-8.6.
   `overview` and `grass_low` were also run but their controls are noisy (3.0-10 steps between repeats;
   something in view moves with effect time frozen), so they are not in the table.
   - Slow-move edge change with the shipped resample (`truth/taa_measure_sharp.json`): posts_oblique 5.7% ->
     2.55%, posts_corridor 9.4% -> 8.0%, materials 0.70% -> 0.05%, materials_low 7.6% -> 6.9%, overview
     2.3% -> 0.20%. A little higher than with the softer reference image (posts_oblique 1.75-1.97%).
   - Cost over the bilinear fetch: +0.19 to +0.22 ms (`truth/cost_sharp.jsonl`, 8 pairs, three poses).
   - The plan's gate is restated against the truth image (within 3%). Limits: stills are 8-bit and
     tone-mapped, so truth is a mean of tone-mapped frames; no pose is measured in continuous motion;
     the tables under "Measured" above and the Ravenmere and packaged numbers predate this change.
2. **Movers: marked, and a trail found and fixed** (`movers/`, `stress/`). Debris, kinematic groups (doors,
   furniture, item props), fracture bodies and opaque characters write a "do not trust history" value into the
   scene image's alpha, as the reference does for water. `movers/mask_door_closed.png` is the mask view.
   - **Door** (`movers/swing_compare.png`, 60 deg/s): no trail with or without the mask.
   - **Running figure** (`stress/`, a patrol NPC at 4 m/s crossing grass 17.5 m away, camera still, wind frozen
     for the measurement). With the resolve on the figure left a speckled trail on the grass, and the mask as
     first built did NOT remove it: the trail is on the ground the figure uncovers, not on the figure. Fixed by
     counting a marked mover as moving (see LightingPipeline, Temporal resolve, Movers).
     Trail pixels per still, median of 10 (`stress/fix_walker_trail.json`; raised blue against the empty scene
     within 110 px of the figure): resolve off **11** and **12** (noise floor), on with movers not marked **73**
     (35-125), on with movers marked **0** and **2**. `stress/walker_compare.png` shows two positions in the
     three configurations. Clips: `stress/pair_clip_walker_marked.mp4` (not marked | marked),
     `stress/pair_clip_walker_offon.mp4` (off | on).
   - **Still true:** a marked mover gets almost no anti-aliasing until it has motion data (P2b).
   - **Wind-blown grass goes soft** with the resolve on; it is visible in every `stress/` walker image. This is
     the plan's "vegetation turns soft" risk and is not addressed.
   With the mask in and the movers spawned: materials crawl 0.84% -> 0.08%, sharpness 5.55 -> 4.45; movers
   pose crawl 8.52% -> 5.47%, flicker 6.8% -> 3.3% / 5.9% -> 4.4% (`movers/taa_measure.json`, taken before the
   trail fix; the fix does not touch still surfaces).
3. **Stress list, part done** (`stress/`):
   - Fast strafe past the posts and a fast full turn, 12 m/s (`pair_clip_posts_strafe_fast.mp4`,
     `pair_clip_posts_spin_fast.mp4`, off | on): three view-matched mid-motion frames of each looked at
     (`motion_frames.png`), no ghosting seen; the clips were not watched in motion.
   - Camera cuts (`cuts.json`, first still after the cut against the settled still, share of pixels over 8
     steps apart): 33 m cut 0.80%, 40 degree turn in place 0.37%, 3 m hop 0.07%; 0.00% with the resolve off.
     The first still may be a few frames after the cut.
   - **Blast: blocked.** `POST /api/damage/apply` on a 1x3x1 m Bricks pillar loses the GPU device
     (`vkQueueSubmit` -4, "bodies GPU step: BodySimGpu: fence -4") within 1-20 s, three times out of three,
     also with a 0.5 m radius, also with the resolve off, and also with the previous commit's shaders, so it is
     not from the mover mask. Not investigated; not checked on `main`.
   - Not done: scene transition, far coordinates, debris, water.
4. **Ravenmere town, day and night** (`ravenmere/`, scene verified before and after: active scene `town`,
   street voxel Cobblestone; resolve is the only setting changed; commit 375b730a).
   `pair_<day|night>_<pose>.png` for three poses, `pair_day_street_turn.mp4`, `pair_night_street_turn.mp4`,
   `pair_night_street_walk.mp4`. Two pairs looked at by eye (day street_from_west, night spawn_looking_east):
   roof and cobble moire is gone, no artefact seen, cobbles a little softer. Clips not watched.
   Measured at 14:00 (`ravenmere/taa_measure.json`, off -> on, repeats in brackets):

   | pose | crawl | flicker | sharpness |
   |---|---|---|---|
   | street_from_west | 2.06% -> 0.09% (2.05 -> 0.09) | 1.47% -> 0.40% (2.02 -> 0.44) | 7.52 -> 5.49 |
   | spawn_looking_east | 1.47% -> 0.62% (1.56 -> 1.06) | 0.68% -> 3.05% (2.93 -> 0.71) | 5.04 -> 4.20 |
   | interior_stair | 0.91% -> 0.70% (0.93 -> 0.66) | 0.23% -> 0.35% (0.42 -> 0.42) | 3.31 -> 2.83 |

   Flicker at spawn_looking_east does not repeat (townsfolk walk through that view), so it says nothing
   there. Sharpness falls 15-27%, as on the Look Lab.
5. **Packaged game (G7)** (`packaged/`): `LookLabGame.exe --test 8471`, rebuilt by `tools/produce_game.py`
   from commit fe5d3c0e (a copy of the hand-placed Look Lab world), 1280x720, 14:00, effect time frozen, the
   game's start view. With `taa.enabled` the game's own host reports the pass running with a non-zero jitter
   and valid history; off it reports it not running. On against off: 33.8% of pixels over 2 steps apart;
   off against off again 0.00%; on against on again 5.05% (two different jitter phases).
   `packaged/game_overview_pair.png` is off | on: post edges smooth, grass softer, nothing broken. The game's
   log has no error lines. Limits: one view (the packaged camera route still does not move the view), no
   editor-against-game pixel comparison, movers not present in the game.
6. **Not done:** validation layers, RTX 4090, Look Lab night, unit tests beyond
   `QualitySettings*` (9 passed, before the mover work).