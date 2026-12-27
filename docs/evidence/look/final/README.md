# Final look pack: the old look against the new defaults

Captured 2026-12-27, all of it in one run, on the code this README is committed with (tiled lights and the far ambient cascade at moonshot only, sharpening after anti-aliasing, full storm cover). Release, laptop RTX 1000 Ada (no RTX 4090 capture exists).
Every file is a side-by-side pair with the setting named in each half. Images and clips are
git-ignored and exist only on this laptop.

**What produced it.** Look Lab: a hand-built test rig (`tools/look_lab.py`), loaded by the editor.
Ravenmere: the town scene of a private copy of the project, loaded by the editor; the scene id and a
street voxel were checked before capture and the scene id after. Stills come from the engine's own
screenshot route; clips are screen recordings of the editor flying a fixed camera path. "Old look" =
every effect switched off by override. Tiers were set through `POST /api/quality {"tier": ...}`,
weather through `POST /api/weather {"preset": ...}`. Engine logs: 0 errors in every run.
I looked at one frame from six of the clips and at two of the still pairs of this capture (and at one
frame of each of the nine Ravenmere weather clips of the capture before it), not at every file, and
watched no clip in motion. The first recording of the Ravenmere clips captured a terminal window
instead of the game (the recorder flagged it); they were deleted and re-recorded. It happened once more on the
weather re-record; the recorder now accepts only a window owned by an engine process.

## Watch these first

| File | What it shows |
|---|---|
| `ravenmere/video_tier-60_day_street_turn.mp4` | The town, old look beside what players now get by default |
| `ravenmere/video_tier-60_night_street_walk.mp4` | The same at night |
| `ravenmere/weather_storm_day_street_turn.mp4` | Default clear day beside a storm |
| `looklab/video_tier-60_day_posts_walk.mp4` | Walking between posts: edge shimmer old vs default |
| `looklab/weather_*_day_weather_pan.mp4`, `ravenmere/weather_*_day_street_turn.mp4` | One clip per weather preset (nine) in each scene, beside the clear default |
| `ravenmere/still_tier-moonshot_day_interior_stair.png` | A dark interior, old look beside moonshot (much brighter and more even) |

## What is in each folder

- `looklab/still_tier-<tier>_<day|night>_<pose>.png`: old look beside that tier. Tier 60 and moonshot
  at six day poses and three night poses; "above", 120 and 30 at two day poses.
- `looklab/video_tier-60_*`, `video_tier-moonshot_*`: old look beside that tier, in motion.
- `ravenmere/still_tier-60_*`, `still_tier-moonshot_*`: the three town poses, day and night.
- `ravenmere/weather_storm_*`, `weather_snow_*`: default clear beside storm or snow, stills and clips.
- `packaged/`: the standalone Look Lab game (`LookLabGame.exe --test`). It came up at tier 60 with
  bloom, dither, metered exposure, anti-aliasing, contact shading and clouds on, and raining, from the
  `"weather"` block in its own `game.json`. Default against old look: 37% of pixels differ; default
  against itself: 18% (clouds and anti-aliasing move between captures). One view only.
- `earlier_all_on_vs_off/`: the pack from 2026-12-26 (everything on against everything off, per
  effect). Kept for reference; it predates clouds, the storm sky and the tier defaults.

## What each tier turns on

| | above | 120 | 60 (default) | 30 | moonshot |
|---|---|---|---|---|---|
| Bloom, dither, metered exposure | yes | yes | yes | yes | yes |
| Anti-aliasing | | yes | yes | yes | yes |
| Contact shading, clouds | | | yes | yes | yes |
| Light shafts, lamp glow in fog, ambient edit refresh | | | | yes | yes |
| Tiled lights (+64 lamps), far ambient, reflections, soft lamp shadows, 36-direction ambient | | | | | yes |

Fog, rain, snow and wet ground are weather, set by the world, and are drawn at every tier.
Measured cost per tier: `docs/LookQualityPlan.md` section 7a.

## Things to judge, and things I saw

- **Clouds are on by default.** Every world now has scattered cloud on a clear day. If you would
  rather a clear sky be empty, that is one number (`clouds.coverage`).
- **Storm darkness.** The storm takes most of the direct sun and hazes the distance. Is it dark enough,
  or too dark, for a daytime storm?
- **Night is a little brighter** at every tier (metered exposure, capped at 1.5x as agreed).
- **Grass in wind** is now as sharp as with anti-aliasing off (measured on the grass alone), thanks to
  a sharpening step after anti-aliasing. Tree canopies and distant foliage are still about 6% softer.
- **Possible smear in motion:** in `looklab/video_tier-60_day_posts_walk.mp4` the post nearest the
  camera shows a streaky patch at tier 60 in one frame I pulled. I could not tell anti-aliasing smear
  from video compression from one frame; watch for it.
- **Night clouds** are drawn at a quarter strength so they do not glow against the black sky; they
  read as dim grey shapes.
- In the night storm clip a lamp is mirrored in a puddle on the street; that is the wet-ground
  response at the default tier, with no reflection effect on.
- In the Ravenmere weather clips, mist and drizzle barely differ from clear over a short street, and
  snow settles on some wall faces in a blocky pattern.
- The Ravenmere day clips are short (3 s turns); the night walk is 12 s.

## Not in this pack

- RTX 4090 captures or timings.
- Water or glass in fog (built; no pose here has either in fog).
- Blown grass measured in motion after the anti-aliasing change (stills only).
