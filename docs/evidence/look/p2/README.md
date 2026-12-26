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

- `looklab/pair_<pose>.png` — full frame, off left, on right (7 poses, 14:00; re-taken at 95e800af).
- `looklab/zoom_<pose>.png` — a 240x160 px area at 4x, **from the first increment (softer bilinear resample), not re-taken.**
- `looklab/pair_clip_posts_walk.mp4`, `pair_clip_materials_dolly.mp4`, `pair_clip_movers_hold.mp4` —
  side-by-side clips. Recorded and joined; **not watched by the author.**

## Measured (`tools/look_taa.py`, `looklab/taa_measure_v2.json`, commit 95e800af)

Off -> on, with the Catmull-Rom resample of the current frame (the shipped pass; the first increment's
numbers, with the reference's bilinear resample, are in `looklab/taa_measure.json`). Crawl = share of
viewport pixels changing by more than 24/255 per 4 mm sideways camera step (12 steps, effect time frozen).
Flicker = share changing by more than 8/255 between stills 0.25 s apart, camera still, effect time running.
Sharpness = mean luma gradient of a still; see Open problems 1 for what it should be compared with.

| Pose | Crawl | Flicker | Sharpness |
|---|---|---|---|
| posts_oblique | 5.83% -> 2.57% | 0.71% -> 0.23% | 9.82 -> 8.62 |
| posts_corridor | 9.35% -> 7.95% | 0.26% -> 0.22% | 8.95 -> 8.15 |
| grass_low | 6.47% -> 4.03% | 2.29% -> 0.53% | 5.50 -> 4.62 |
| materials | 0.83% -> 0.09% | 0.63% -> 0.23% | 5.51 -> 4.79 |
| materials_low | 7.92% -> 6.46% | 0.30% -> 0.87% | 8.33 -> 7.47 |
| overview | 2.18% -> 0.06% | 1.42% -> 0.18% | 6.57 -> 5.02 |
| movers | 8.43% -> 6.08% | 3.42% -> 4.98% | 9.28 -> 7.92 |

Controls (each config measured twice): crawl and sharpness repeat within 0.4 points and 0.1. Flicker does
not repeat on posts_oblique off (0.71 / 1.45), materials_low (off 0.30 / 0.89, on 0.87 / 0.51), overview off
(1.42 / 0.70) or movers (off 3.42 / 6.52, on 4.98 / 3.09) - read flicker as a direction at best; at
materials_low and movers it shows no difference.

**Running-figure trail re-checked on this version** (`stress/v2_walker_trail.json`, 10 stills a config,
median trail pixels): off 12 and 15; on with the mover mask ignored 138; on with it used 1 and 2.

**Cost** of the first increment (`looklab/perf8_taa.jsonl`, 8 interleaved pairs): overview +0.243 ms (95% CI
+0.194..+0.293), glow_3x3 +0.193 ms (+0.184..+0.229), on a 28 ms frame. The Catmull-Rom resample adds
+0.19 to +0.22 ms to that (`truth/cost_sharp.jsonl`).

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
     the Ravenmere and packaged numbers predate this change.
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
   - **What marking costs a mover that is standing still** (`truth/movers_aa.json`, `truth/movers_*.png`; Look Lab
     `movers` pose: closed door, sword, idle figure; effect time frozen; RMS difference from the supersampled
     truth in 8-bit steps, over mover-mask pixels that hold still between repeats, 8.6% of the view): resolve off
     3.77, on with the mask used (shipped) 4.40, on with the mask ignored 3.75. Two stills of the same
     configuration differ by 0.13 with the resolve off and by 1.52 with the mask used: a marked mover shows the
     sub-pixel jitter from frame to frame, so with the pass on it is slightly worse than with it off. Ignoring
     the mask removes that but brings a still mover no closer to truth than off at this close-up pose (not
     understood; the rest of the view goes 6.25 -> 5.1-5.3). One pose, one run of each; an earlier run that
     filtered pixels on the shipped configuration's own repeatability was biased and is discarded.
   - **Fixed for kinematic objects (doors, furniture, item props): marked only while moving**
     (`truth/movers_aa_after.json`, `movers/rest_*.png`, `movers/rest_mask.json`). Same pose, same pixels (the
     pre-change mask): two stills of the same configuration now differ by 0.38 (was 1.52); RMS difference from
     truth 3.61 (was 4.40; resolve off 3.74). Mover-mask share of the view: door closed 3.34%, mid-swing 4.36%,
     open at rest 3.30%, closed again 3.30% (before the change 9.6% with the door closed); in
     `movers/rest_swinging.png` the door and figure are marked and the sword is not. Debris, fracture bodies
     and characters are still marked every frame. Not checked: a trail behind the door on this version (none
     was seen before, with or without the mask), furniture being pushed, a thrown item.
   - **Same for debris** (`movers/debris_*.png`, `movers/debris_rest.json`): twelve Bricks pieces spawned with
     `POST /api/debug/spawn_gpu_particle` (a debug route, not a break) and dropped on open ground. Mover-mask
     share of the view: 2.38% before (the HUD overlay, which the threshold picks up), 20.9% while falling, 2.38%
     at 3, 6, 10, 15 and 20 s after. `movers/debris_colour_settled.png` shows the settled pile still there.
     Not measured: a trail behind falling pieces on this version, pieces from a real break (blocked by the
     device loss below), `tools/debris_settle_bench.py` (the change is in the face expansion, not the solver).
   - **Characters carry real motion (P2b)** (`tracked/`). A pass before the resolve draws each opaque character
     with this frame's and last frame's bone matrices; the resolve follows those pixels by their own motion.
     `tracked/figure_sheet.png` (3x zoom; mask without / with tracking, colour without / with): the idle
     figure's mask shrinks from the whole silhouette to a one-pixel outline on background pixels beside it
     (mask share of the view 3.33% -> 2.55%, most of the rest being the HUD), and the figure is smoother.
     Running figure, same rig and metric as above (`stress/v3_walker_trail.json`, median trail pixels, two
     runs each): resolve off 10 and 13; on, untracked (`taaDebug` 8) 1 and 1; on, tracked 3 and 1.
     `tracked/walker_sheet.png` (off / untracked / tracked, two positions): the untracked figure is speckled,
     the tracked one is not; it is a little softer than with the resolve off. Cost of the whole resolve with
     this pass (`tracked/cost_onoff.jsonl`, 8 pairs): movers +0.525 ms (95% CI +0.470..+0.572), overview +0.489
     ms (+0.477..+0.556). Not checked: many characters, a character at LOD change, translucent characters, the
     player character in third person, clips in motion, Ravenmere townsfolk, the packaged game.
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
   - **Re-taken at 84d75cb1** (Catmull-Rom current, at-rest movers unmarked; scene verified `town` before and
     after; `ravenmere/taa_measure.json`, the earlier file is in `ravenmere_v1/`). Off -> on at 14:00:
     street_from_west crawl 2.09% -> 0.13%, sharpness 7.54 -> 5.95; spawn_looking_east crawl 2.64% -> 2.22%,
     sharpness 5.17 -> 4.54; interior_stair crawl 0.99% -> 0.88%, sharpness 3.42 -> 3.17. Flicker does not
     repeat at the spawn pose (townsfolk in view). Pairs and clips re-recorded; not viewed by the author.
     This run predates the mover velocity pass.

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