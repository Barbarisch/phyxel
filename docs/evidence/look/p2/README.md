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

1. **Still frames soften.** The plan's gate is "still-frame sharpness not below baseline"; mean gradient
   falls 15-30%. Part of that is aliasing removed, but `materials` is mostly texture and falls 21%. The
   reference resamples the current frame at the unjittered position and has no sharpening pass. A
   comparison switch that skips the resample (`taaPointSample`, `looklab/taa_measure_point.json`, 4 poses)
   recovers about a third of the loss (materials 4.30 -> 4.72) and gives back part of the crawl gain
   (posts_oblique 1.75% -> 2.74%). Not decided.
2. **Movers: marked, lightly tested** (`movers/`). Debris, kinematic groups (doors, furniture, item props),
   fracture bodies and opaque characters write a "do not trust history" value into the scene image's alpha, as
   the reference does for water. `movers/mask_door_closed.png` is the mask view: door, sword and figure white
   (6.7% of the view), the rest black. `movers/swing_compare.png`: the door mid-swing (52-61 degrees, 60 deg/s)
   with the resolve off, on with the mask ignored, on with the mask used. **No trail is visible in either "on"
   crop**, so this test did not show the defect the mask is for; the mask-ignored door is slightly softer.
   Not tested: debris, a walking character, anything faster than the door, blown grass, water. A marked mover
   gets almost no anti-aliasing until it has motion data (P2b).
   With the mask in and the movers spawned: materials crawl 0.84% -> 0.08%, sharpness 5.55 -> 4.45; movers
   pose crawl 8.52% -> 5.47%, flicker 6.8% -> 3.3% / 5.9% -> 4.4% (`movers/taa_measure.json`).
3. **Not done:** the plan's stress list (spin, strafe, door swing, blast, cut, scene change, far
   coordinates), Ravenmere, night, the packaged game, validation layers, RTX 4090, unit tests beyond
   `QualitySettings*` (9 passed).
