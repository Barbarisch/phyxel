# Look quality: final comparison pack (2026-12-26)

Everything here was captured from the engine at commit `fed00f4f` on `feat/look-quality`, on the laptop
(RTX 1000 Ada), by `tools/look_capture.py` (stills) and `tools/look_clip.py` (clips). Every effect is
still **off by default**; "on" means switched on through `POST /api/quality`.

- `looklab/` - the Look Lab project (a hand-built test rig, `tools/look_lab.py`).
- `ravenmere/` - the Ravenmere town scene (scene and a street voxel verified before each capture).
- Images and clips are git-ignored; this README is the only tracked file. `raw/` holds the unjoined
  captures and each one's provenance JSON.

## What to watch first

| File | What it shows |
|---|---|
| `ravenmere/video_all_night_street_walk.mp4` | The town at night, everything off beside everything on. The biggest single difference. |
| `ravenmere/video_all_day_street_turn.mp4` | The town by day, off beside on. |
| `looklab/video_all_day_posts_walk.mp4` | Walking between posts: edge shimmer (off) against the anti-aliased image (on). |
| `ravenmere/all_day_street_from_west.png`, `all_night_spawn_looking_east.png` | The same comparison as stills. |
| `looklab/video_rain_day_posts_walk.mp4`, `ravenmere/video_rain_day_street_turn.mp4` | Rain: everything on, without and with weather. |

File names: `all_<day|night>_<pose>.png` and `video_all_*.mp4` are everything off (left) against
everything on (right). `effect_<name>_*.png` is one effect by itself.

## One pair per effect

| Effect (plan phase) | Look Lab | Ravenmere | Left side is |
|---|---|---|---|
| Bloom (P1) | `effect_bloom_night_glow_3x3.png`, `..._firefly.png` | `effect_bloom_night_spawn_looking_east.png` | everything off |
| Metered exposure (P1) | `effect_exposure_night_overview.png` | `effect_exposure_night_spawn_looking_east.png` | everything off |
| Anti-aliasing (P2) | `effect_taa_day_posts_oblique.png` | `effect_taa_day_street_from_west.png` | everything off |
| Contact shading (P3) | `effect_contact_day_bays.png` | `effect_contact_day_street_from_west.png` | anti-aliasing only |
| Soft lamp shadows (P3) | `effect_softshadow_night_lamp_bay2.png` | `effect_softshadow_night_spawn_looking_east.png` | anti-aliasing only |
| Fog and light shafts (P4) | `effect_fog_day_bay_holed.png`, `effect_fog_night_lamp_bay2.png` | `effect_fog_day_street_from_west.png`, `effect_fog_night_spawn_looking_east.png` | everything off |
| Reflections (P5) | `effect_reflect_day_materials.png` | `effect_reflect_day_street_from_west.png` | everything off |
| Far ambient (P6) | `effect_ambient_day_far_bay_roofed.png` | `effect_ambient_day_street_from_west.png` | everything off |
| Rain, wet ground, puddles (P7) | `effect_rain_day_overview.png`, `..._bay_open.png` | `effect_rain_day_street_from_west.png` | everything on |
| Snow (P7) | `effect_snow_day_overview.png` | `effect_snow_day_street_from_west.png` | everything on |

"Everything on" is bloom, tone-map dither, metered exposure, anti-aliasing, contact shading, soft lamp
shadows, fog with shafts and lamp glow, reflections, and the far ambient cascade. Weather is a state of
the world, not a quality setting, so it is shown separately on top of everything on.

## What I saw, and what to judge

I looked at six of the pairs and one frame from four of the clips; I did not watch any clip in motion.

- **Night town:** lamps now light the air around them and the street reads brighter. The fog also greys
  the night sky and hides the stars; whether that is too much is the main thing to judge.
- **Day:** the fog puts a visible haze over everything beyond about 30 m, using the reference engine's
  default density (0.03). It reads as a misty day, not a clear one. `fog.density` is the knob.
- **Rain:** wet ground, puddles and the dry area under roofs are clear. The falling streaks are sparse and
  a few are drawn too long; this is the weakest effect in the pack.
- **Snow:** covers tops and stops under roofs; grass blades stay green through it (they are not weathered).
- **Reflections and far ambient** are subtle at these poses; the Ravenmere pairs for them may show little.

## P2 leftovers, checked live (`p2_leftovers/`)

Look Lab, anti-aliasing on, read through the mover-mask view (white = history not trusted there).

- **Fracture bodies:** a stone wall rig broken into 28 bodies (`POST /api/debug/voxfound_bodies`, CPU body
  solver). While all 28 were awake 4.39% of the view was marked; once all were asleep it was 0.87%, the same
  as the empty ground before the wall existed. `colour_bodies_asleep.png`, `mask_bodies_moving.png`,
  `mask_bodies_asleep.png`.
- **Translucent character:** a ghost (opacity 0.4, `POST /api/encounter/spawn`) walking on open ground draws
  translucent and its silhouette is marked in the mask (4.56% of the view), nothing else is.
  `colour_ghost.png`, `mask_ghost.png`.
- The same wall rig on the GPU body solver lost the GPU device, as blasts did before; this is the known
  fault in the fracture-body step and is not from this work. The engine log was clean on the CPU-solver run.

## Added after the pack was captured

- **Tiled light lists (P3b, `lights.tiled`)** are built. They change cost, not the image, so there is no
  pair to watch: at night on the Look Lab the lamp bay and emitter poses are pixel-identical off against on,
  with 10 lights per tile on average. The cost itself was not measured. "Everything on" in this pack was
  captured without it.
- **Edit-driven ambient refresh (P6), exercised by an edit** (`p6_edit/`): after the roofed bay's roof was
  removed, the bay reached 90% of its new brightness in 1.44 s with the refresh on, against 9.6-9.7 s with
  it off (two runs each).
- **Ambient model check** with the far cascade off and on: three of its four invariants pass both ways; the
  fourth cannot be judged because its test rig's micro-thick roof does not build on the current world.

## Not in this pack

No frame-time numbers for P3-P7, no RTX 4090 run, no packaged-game check of P3-P7, and no unit-test run on
this build. The first Ravenmere clips recorded a terminal window that was in front of the engine; the
recorder rejected them and they were re-recorded with the engine window kept on top.
