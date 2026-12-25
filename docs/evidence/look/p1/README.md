# Look quality P1 — bloom, metered exposure, tone-map dither: AWAITING OWNER SIGN-OFF

Built 2026-12-22 on the `feat/look-quality` worktree, **reshaped the same day to the reference engine's
design and constants** (JC Voxel at `8500a96`) on the owner's direction. Everything here was captured
on the **RTX 1000 Ada laptop**, Release editor, 1600x900. **All three effects are off in every tier.**

Images, clips and JSON beside this file are git-ignored and exist on the capturing machine only.

## Read this first

- **Bloom and dither are ready to judge.** Bloom is now subtle: a thin soft edge on emitters and a faint
  sideways streak on small bright sources.
- **Metered exposure is calibrated and ready to judge, in `exposure/`.** It now uses key 0.12 and a range of
  1x to 1.5x the authored exposure (the reference's 0.5 and 1x to 5x washed out our daylight and turned
  night into day). Each `exposure/sheet_*.png` shows one pose four ways, left to right: off, the fit,
  maximum 2, and (Look Lab only) the reference's values; Ravenmere sheets show off, 1.5, 2 and 3. Start
  with `exposure/sheet_rav_t22_street_from_west.png`, `exposure/sheet_rav_t14_interior_stair.png` and
  `exposure/sheet_lab_t22_overview.png`. The maximum (how much night and interiors brighten) is a look
  choice: 1.5 is my pick, 2 is the alternative.
- **The `pair_*` files were re-taken 2026-12-25 with the calibrated exposure** (commit `e81d2124`): 32 in
  `looklab/`, 9 in `ravenmere/`. Left = all effects off, right = bloom + dither + metered exposure.
  `diagnosis/ref_*_ab.png` remain the bloom-alone views (off | on | difference).
- `first_version/` keeps three pairs from the version before the reshape (bloom about 8x stronger).

Exposure each pose settles at (authored exposure 8; `exposure/stills/*_stills.json`):

| Pose | reference values (key 0.5, 1x to 5x) | calibrated (key 0.12, 1x to 1.5x) |
|---|---|---|
| Look Lab overview, 14:00 | 18.1 | 8.0 |
| Look Lab grass_low, 14:00 | 25.4 | 8.0 |
| Look Lab materials, 14:00 | 25.2 | 8.0 |
| Look Lab lamp_bay0 (sealed room) | 40 | 12 |
| Look Lab glow_3x3 (emitter in frame) | 8 | 8 |
| Look Lab overview, 22:00 | 40 | 12 |
| Ravenmere street, 14:00 | not taken | 8.0 to 9.0 |
| Ravenmere interior stair, 14:00 | not taken | 12 |
| Ravenmere street, 22:00 | not taken | 12 |

How the fit was made (metered brightness of every pose at eight times of day, and the stills at each
candidate maximum) is in `LightingPipeline.md` section 6. Provenance: the Look Lab is a hand-placed rig
(`tools/look_lab.py`); Ravenmere is the engine-loaded town scene of a private copy of that project, the
active scene and a street voxel checked before metering (a first run that metered the title menu was
discarded). Tool: `tools/look_exposure.py`.

Turning the knob off returned the exposure to 8.0.

## Bloom alone, measured on this version (`diagnosis/ref_*_ab.json`, effect time frozen)

| Pose | pixels changed | largest change | off-vs-off control |
|---|---|---|---|
| glow_3x3, day | 3.74% | 45 steps | 0.00% |
| glow_1x1, night | 2.25% | 61 | 0.00% |
| overview, day | 1.92% | 171 | 0.18% |
| grass_low, day | 1.08% | 200 | 0.30% |
| firefly, night, ceiling 0.5 | 0.81% | 91 | 0.04% |
| firefly, night, ceiling removed | 2.23% | 211 | 0.05% |

The last two rows are the ceiling shown failing and then passing on a one-pixel source.

## Measured on this version (2026-12-25, Look Lab, laptop, commit `e81d2124`)

**Cost** (`looklab/perf8_cal.jsonl`, 8 interleaved pairs, GPU frame):

| Pose | all off | all three on | paired difference |
|---|---|---|---|
| overview | 27.65 ms | 27.77 ms | +0.13 ms, 95% CI [+0.07, +0.16] |
| glow_3x3 | 27.54 ms | 27.68 ms | +0.14 ms, 95% CI [+0.13, +0.16] |

The off column is 7 to 9 ms slower than on 2026-12-22 (20.4 and 18.0 ms) for a reason not found; only the
paired difference is to be read.

**Dither** (`looklab/dither_measure.json`, effect time frozen, off-versus-off control 0 steps):

| | largest change | mean band height, blue | mean colour (R, G, B) |
|---|---|---|---|
| day sky, off -> on | 1 step | 16.5 px -> 4.4 px | 95.526, 118.498, 141.991 -> 95.525, 118.498, 141.991 |
| dusk sky (near black), off -> on | 1 step | 19.0 px -> 11.4 px | 3.018, 2.552, 2.411 -> 3.031, 2.568, 2.431 |

The reference's half-step noise breaks dusk bands less than the first version's full step did (4.7 px)
and shifts the near-black mean less (0.02 of a step against 0.1).

**Clipped pixels** (`looklab/clipped_fraction_cal.json`; share of viewport pixels at 255 in all channels,
off versus all three on, 27 still poses): within 0.05 percentage points at 25. Two night poses rise with
the exposure lift: `night_firefly` 0.011% -> 0.140%, `night_overview` 0.011% -> 0.111%. So "clipped
fraction unchanged" holds by day and for bloom and dither, and not quite for metered exposure at night.

**Clips.** Two "before" clips (`glow_turn`, day and night) scored 0.495 and 0.48 on the recorder's
moving-frame check (threshold 0.5) with the engine at about 28 fps on that path; they were joined into
their pairs anyway and have not been watched.

**Unit tests** (fast tier, Release, 2026-12-25): 4,639 of 4,659 passed; 3 failed
(`FloraForge.ParityDetectsPortingFaults`, `FloraForge.StatisticalParityWithThePythonForge`,
`CharacterStandingTest.TheShippedBarrowFloorIsSolidThroughTheRealLoader`), 2 hung, 2 passed alone only,
13 skipped. None is in code this branch touches; not compared against `main`.

**Sun in frame** (`sun/`, 2026-12-25; camera at y 70 above the treeline, aimed along the reported sun
direction, effect time frozen, off-versus-off control 0 steps):

| Time | exposure with all three on | bloom alone vs off | sun disc (pixels at 255) |
|---|---|---|---|
| 12:00 | 8.0 (meter reads 0.74) | 0.10% of pixels, at most 11 steps | 0.15% |
| 16:00 | 8.0 (meter reads 0.81) | 0.06% of pixels, at most 8 steps | 0.15% |

`sun/sun_t*_off_bloom_all.png` is off | bloom only | all three. The exposure holds at the authored value
(nothing darkens) and bloom adds a faint rim to the disc; the wide glow in all three frames is the sky's
own. A first try from ground level had a tree in front of the sun and was discarded.

**Window resize with the effects on** (`resize/resize.json`, 2026-12-25): the editor window was resized
through 1000x640, 1900x1000, 700x500, 1280x800 and back with all three on. At every size the frame came
back at the new size, bloom (0.08) and dither reported applied, on-versus-off still differed (1.2% to
2.3% of pixels, an emitter in frame), a repeat of "on" matched to 0.06% or better, and the log shows no
Vulkan validation message or error. Validation layers themselves were not enabled.

**Packaged game (G7)** (`packaged/`, 2026-12-25): a standalone game built by `tools/produce_game.py` from
a copy of the Look Lab definition and world (`LookLabGame.exe --test`, the game's own API host), 1280x720,
22:00, effect time frozen, one view (the game's start camera, the rig and its emitters in frame):

| | exposure | bloom applied | dither applied | pixels changed by > 2 steps | largest change |
|---|---|---|---|---|---|
| off | 8.0 | 0 | 0 | | |
| all three on | 12.0 | 0.08 | 1 | 95.3% vs off | 82 steps |
| off again / on again (controls) | 8.0 / 12.0 | | | 0.00% / 0.00% | |

`packaged/game_overview_pair.png` is off | on. So the same switches drive the same passes in the shipped
host. Limits of this check: one view only, because `POST /api/camera` answered ok in the packaged game
but the view did not move (frames at three requested poses differed by at most 1 step); and no editor
versus game pixel comparison was made. Three things found on the way, none fixed here:
- `tools/package_game.py` copies `worlds/default.db` alone. The Look Lab's world was still in its
  write-ahead log, so the first package held an empty database and the game regenerated a bare flat
  world without saying so. Folding the log into the database in the project copy fixed the package.
- `produce_game.py`'s configure step failed until `PYTHON_EXECUTABLE` was given: CMake's old Python
  finder picked a `python3` shim on PATH.
- Its smoke stage reports failure on this project ("injected forward input did not move the gameplay
  camera horizontally"); not looked into.

The sections further down ("Metered exposure", "Dither", "Cost", "The gate's clipped-pixel check") are
the FIRST version's measurements, kept as a record. The old-pass bloom diagnosis still stands.

## What to look at

Each `pair_*` file is the same pose or the same camera path, **left = effects off (the P0 frame),
right = all three on** (`bloom.enabled`, `exposure.auto`, `tonemap.dither` through `POST /api/quality`).

| Folder | Stills | Clips |
|---|---|---|
| `looklab/` | `pair_day_<pose>.png` (18 poses, 14:00), `pair_night_<pose>.png` (9 poses, 22:00) | `pair_day_posts_walk.mp4`, `pair_day_glow_turn.mp4`, `pair_day_materials_dolly.mp4`, `pair_night_glow_turn.mp4`, `pair_night_posts_strafe.mp4` |
| `ravenmere/` | `pair_day_<pose>.png`, `pair_night_<pose>.png` (3 poses each) | `pair_day_street_turn.mp4`, `pair_night_street_walk.mp4`, `pair_night_street_turn.mp4` |

Where to look first:
- `looklab/pair_day_glow_3x3.png`, `pair_night_glow_1x1.png`: the glow around an emitter, and how far it reaches.
- `looklab/pair_night_firefly.png`: one glowing 1/8 m voxel at 56 m. It should gain a small soft point, not a blob.
- `looklab/pair_night_overview.png`, `ravenmere/pair_night_*.png`: metered exposure lifts a night scene by
  half (exposure 8 to 12). **This is the part most worth an opinion**; the alternatives are in `exposure/`.
- `looklab/pair_*_glow_turn.mp4`: turning to face a large emitter; the exposure eases down over about a second.
- `looklab/dither_day_sky_off.png` / `_on.png`: sky banding. The difference is one output step; zoom in.

"Before" for the four poses added in this phase (`glow_1x1`, `glow_3x3`, `firefly`, `grass_low`) was
captured in the same session with the effects off. That is the P0 frame: with the knobs off, the frame
matches the P0 baseline stills as closely as two captures of the baseline match each other
(`looklab/off_vs_p0_baseline.json`; static interiors 0.2 mean steps, grass and movers more, from wind
and animation).

Ravenmere: the active scene (`town`) and a street voxel were checked before capture and the scene again
after (`ravenmere/scene_check.txt`); the world was given 90 s to stream in first.

## What was wrong with bloom, measured

The old pass (`blur.frag`, ten gaussian passes at one resolution) reached about 14 screen pixels. A
bright thing kept its shape and gained a tight rim: the reported "spots, not a glow". Measured at a
3 x 3 m emitter, bloom-on minus bloom-off in display steps, by distance from the emitter's edge:

| | 5 px | 20 px | 60 px | 120 px |
|---|---|---|---|---|
| old pass (`diagnosis/old_bloom_glow_3x3_ab.png`) | 120 | 0 | 1 | 0 |
| pyramid (`diagnosis/new_bloom_glow_3x3_ab.png`) | 97 | 61 | 23 | 2 |

The two suspects the old notes named are not the cause: on the night sky bloom-on minus bloom-off is
exactly zero (stars do not clear the threshold), and on grass it equals the off-versus-off control.

**The per-tap bound, red before green.** One `glow` voxel seen from 56 m (about one pixel):

| | pixels raised within 30 px of it | summed difference |
|---|---|---|
| bound removed (`diagnosis/firefly_unbounded_ab.png`) | 2,425 | 28,402 |
| bound 2.0, shipped (`diagnosis/firefly_bounded_ab.png`) | 237 | 6,269 |

## Metered exposure

Centre-weighted mean luminance from the bloom pyramid's smallest level, read back a few frames late.
Target = 0.22 / luminance, clamped to one stop either side of the world's authored exposure (8 here, so
4 to 16), eased over about 0.6 s. Readings in the Look Lab with it on:

| Pose | 12:00 | 14:00 | 23:00 |
|---|---|---|---|
| overview (open, daylight) | 5.8 | 5.9 | 16 (clamped) |
| grass_low | 6.3 | 7.0 | 16 (clamped) |
| materials (top-down) | 7.1 | 8.3 | 16 (clamped) |
| posts_corridor (shaded) | 16 (clamped) | 16 (clamped) | 16 (clamped) |
| lamp_bay0 (sealed room, one lamp) | 16 (clamped) | 16 (clamped) | 16 (clamped) |
| glow_3x3 (emitter fills a third of the frame) | 4 (clamped) | 4 (clamped) | 4 (clamped) |

So today it mostly sits on a clamp: interiors and night go a full stop brighter, a frame-filling emitter
a full stop darker. Whether that is wanted is a look decision, not a defect.

## Dither

One 8-bit step of fixed triangular noise after the tone map, in the display-encoded domain
(`looklab/dither_measure.json`, effect time frozen, off-versus-off control = 0 steps):

| | largest change | mean band height, blue channel | mean colour (R, G, B) |
|---|---|---|---|
| day sky, off -> on | 1 step | 16.5 px -> 3.3 px | 95.526, 118.498, 141.991 -> 95.525, 118.498, 141.991 |
| dusk sky (near black), off -> on | 1 step | 19.0 px -> 4.7 px | 3.018, 2.552, 2.411 -> 3.098, 2.641, 2.507 |

Near black the mean rises by about 0.1 of a step, because noise cannot go below zero.
A first version used a `pow(2.2)` stand-in for the display curve and left the dusk bands at 19 px; the
shipped one uses the exact sRGB pair.

## Cost (Look Lab, laptop, interleaved pairs, `looklab/perf8_p1.jsonl`)

| Pose | all off | all three on | paired difference, 8 pairs |
|---|---|---|---|
| overview, GPU frame | 20.37 ms | 20.55 ms | +0.20 ms, 95% CI [+0.04, +0.21] |
| glow_3x3, GPU frame | 18.00 ms | 18.18 ms | +0.11 ms, 95% CI [+0.05, +0.22] |
| "Post Process" scope | 0.06 ms | 0.22 ms | +0.16 ms |

Bloom alone is 0.18 ms in the Post Process scope (`looklab/perf_p1.jsonl`, 4 pairs, five poses).
"Off costs nothing" (G1): with the knobs off the pyramid is not drawn and the scope reads 0.06 ms, as
before. The off column was not paired against the P0 build; the P0 overview number was 20.1 ms in a
different session.

| Tier table (G4) | moonshot | 30 | 60 | 120 | above |
|---|---|---|---|---|---|
| `bloom.enabled` | off | off | off | off | off |
| `bloom.intensity` | 0.08 | 0.08 | 0.08 | 0.08 | 0.08 |
| `exposure.auto` | off | off | off | off | off |
| `tonemap.dither` | off | off | off | off | off |
| measured GPU cost when on | 0.16 ms (all three, laptop, 1600x900) | same | same | same | same |
| what the player gives up when off | glow around lights and emitters; night and interior lift; smooth sky gradients | | | | |

At 0.16 ms there is no reason for the tiers to differ; the table is one column wide in practice.

## The gate's clipped-pixel check

Share of viewport pixels with a channel at 255, effects off versus all three on, at all 27 Look Lab
still poses (`looklab/clipped_fraction.json`): within 0.05 percentage points at 24. It rose at three
night poses, where metered exposure lifts the frame a stop: `night_firefly` 0.012% -> 0.224%,
`night_overview` 0.012% -> 0.180%, `night_movers` 0.022% -> 0.075%. So the gate's "clipped fraction
unchanged" holds for bloom and dither and does not hold for metered exposure at night.

## Not done, not checked

- **RTX 4090.** No numbers.
- **Window resize** with bloom on was not exercised (the pyramid is rebuilt on resize by the same path
  the old blur images used).
- **Sun in frame.** No pose looks at the sun disc, the largest bright source the engine has.
- **Glass and water with bloom on** were not looked at specifically; the composite order is unchanged
  (bloom is added after the OIT blend, before the tone map), and the bloom source is the scene image
  before the OIT blend, so glass highlights do not bloom.
- **Vulkan validation layers** were not run on the new passes.
- The bloom threshold, knee, bound and intensity are first values that look reasonable, not tuned.
- White objects in the distance of the Look Lab's surroundings (pale tree shapes) bloom strongly in
  `grass_low`. That is those objects being far above white in the scene image, which bloom now shows.
