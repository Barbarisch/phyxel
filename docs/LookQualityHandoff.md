# Look quality: handoff for final testing on the RTX 4090 box

Written 2026-12-27 on the laptop (RTX 1000 Ada, 6 GB) at the end of the build work. Branch
`feat/look-quality`. Read this first, then `docs/LookQualityPlan.md` section 7a (cost table and tier
defaults) and section 8 (the ledger, which records every decision and what failed).

## What state the branch is in

- **Merged to `main` on 2026-12-28** (`d727d1c6`, a merge of `origin/main` into the branch, then a
  fast-forward of `main`). Checked on the merged build on the laptop: fast unit tier 4775 of 4793 with
  the same failures listed below, Look Lab launched with a clean engine log. Ravenmere and a packaged
  game were NOT re-run after the merge.

- All look effects are built and **on by default per tier** (`engine/include/core/QualitySettings.h`,
  one table; default tier 60). Weather is world state (`docs/Weather.md`), not a quality switch.
- **Every number in the plan was measured on the laptop.** No RTX 4090 number exists. That is the
  main thing this handoff asks for.
- Images, clips and JSON under `docs/evidence/` are git-ignored, so **the evidence pack did not travel
  with the branch**. Only the README files did. Anything to look at must be captured again here.
- The reference engine (the look we follow) is `https://github.com/JoakimCarlsson/voxel` at `8500a96`.
  Clone it into a scratch folder to read; do not run it.

## Rules that still apply

- Do not build, launch or stop anything in another checkout or another session's engine. Use your own
  port (the laptop used 8470 for the editor and 8471 for a packaged game).
- Launch the engine by hand, with output to a file:
  `build/editor/Release/phyxel.exe --project <dir> --port 8470 --skip-videos > engine.log 2>&1`.
  Build with raw `cmake --build build --config Release --target phyxel phyxel_tests`.
- State what produced every artifact. The Look Lab is a hand-placed rig; Ravenmere town is a game
  project's scene. A capture counts only if the scene was checked first (see below).
- A lighting or shader change updates `docs/LightingPipeline.md` and the compiled `.spv` in the same
  commit; `python tools/lighting_doc_check.py --check` and `python tools/shader_manifest.py --check`
  must pass.
- The owner wants building and deciding, not questions: decide, record it in the plan ledger, go on.
  Commit locally at each working step.

## Setup on this machine

1. Build Release (`phyxel` and `phyxel_tests`). If CMake picks a wrong Python from Git Bash, pass
   `-DPYTHON_EXECUTABLE=<real python.exe>` at configure.
2. **Look Lab project.** Make a project folder (the laptop used `PhyxelProjects/LookLab`), copy
   `tools/look_handoff/looklab_project/game.json` and `engine.json` into it, launch the engine on it,
   then `python tools/look_lab.py --api http://127.0.0.1:8470 --build --verify --movers` and save the
   world (`POST /api/world/save`). `--verify` must report every cell matching.
3. **Ravenmere.** It is the owner's game project and is not in this repo. Work on a private copy.
   After launch: `POST /api/scene/transition {"scene_id":"town"}` (retry until accepted), wait about
   90 s on the laptop, then check `GET /api/scene/active` is `town` and
   `GET /api/world/voxel?x=-30&y=17&z=15` is `Cobblestone`. A first run on the laptop captured the
   title menu because this check was skipped.

## What to do, in order

### 1. Cost of each tier on the 4090 (the owed numbers)

For each scene, with nothing else heavy running:

```
python tools/perf_harness.py sample --base http://127.0.0.1:8470 \
  --poses tools/look_handoff/inputs/cost_poses_looklab.json \
  --ab tools/look_handoff/inputs/ab_tiers.json --repeats 4 \
  --out docs/evidence/look/cost/looklab_4090.jsonl --provenance "<what built the scene, machine, commit>"
python tools/look_handoff/cost_table.py docs/evidence/look/cost/looklab_4090.jsonl
```

Use `cost_poses_ravenmere.json` for the town. The `off` row is the old look (every effect off); each
tier row is its delta. Laptop results to compare against are in the plan, section 7a: tier 60 about
+1.6 to +2.1 ms in the town, tier 30 the same, moonshot much more. Add a "RTX 4090" table beside the
laptop one in section 7a.

Then decide whether the tier defaults should change for this class of machine. Likely questions:
does moonshot hold 60 fps here, and should tier 60 or tier 120 carry more (reflections, soft lamp
shadows, far ambient, tiled lights are moonshot-only because of laptop cost). Change the table in
`QualitySettings.h` and `tests/core/QualitySettingsTest.cpp` together, and record why in the ledger.

### 2. The before/after pack for the owner

```
python tools/look_handoff/final_pack.py lab     # engine on the Look Lab
python tools/look_handoff/final_pack.py rav     # engine on Ravenmere town, scene checked
```

It writes old-look against tier stills, side-by-side clips, and one clip per weather preset into
`docs/evidence/look/final/`. It needs `ffmpeg` on PATH and the engine window visible and not covered
(clips are screen recordings; `tools/look_clip.py` rejects a clip whose frames do not change). Keep
the machine awake. Then update `docs/evidence/look/final/README.md`: it describes the laptop capture.
Look at the results yourself, including clips in motion; on the laptop only single frames were viewed.

### 3. Verification on this build

- `python tools/run_unit_tests.py --tier fast`. Laptop result: 4,657 of 4,675 pass. Known failures
  that predate this branch: two `FloraForge` parity tests and
  `CharacterStandingTest.TheShippedBarrowFloorIsSolidThroughTheRealLoader`. `WorldReads.Cost` and
  `PlayerTurnControllerTest.AreaSpellHitsMultipleTargetsInRadius` fail under load and pass alone.
- Packaged game: build one with `tools/produce_game.py` from a Look Lab game project, run it with
  `--test 8471`, then `python tools/look_handoff/packaged_game_check.py http://127.0.0.1:8471 <out dir> <dist dir>`.
  It must start at tier 60 with the default effects on. Known: the packaged game's camera route does
  not move the view, and `package_game.py` copies only `worlds/default.db` (fold the write-ahead log
  into the database first or the world ships empty).
- Ravenmere day, night and storm with a clean engine log
  (`tools/look_handoff/ravenmere_verify.py` is the laptop's script for this).

### 4. Things seen on the laptop and not investigated

- Snow settles on some wall faces in a blocky pattern.
- Mist and drizzle barely differ from clear over a short street.
- A white disc at the end of the street in one Ravenmere day still at tier 60.
- Tree canopies and distant foliage are about 6% softer with anti-aliasing on (grass is level).
- Any debris blast loses the GPU device in the fracture-body physics step, with or without this
  branch's effects, so debris from a real break was never tested under anti-aliasing. Check whether
  it happens on this machine; if it does not, test it.
- The Lighting Lab's micro-thick roof does not build on the 1/8 m world, so one of the four ambient
  invariants in `tools/ambient_model_check.py` is unchecked.
- Tier 30 had about 3 ms unspent on the laptop and differs from tier 60 only in fog-related effects.

## The scripts in `tools/look_handoff/`

They are the laptop session's working scripts, moved here so they travel. They assume the repo root as
the working directory and an engine on `http://127.0.0.1:8470`; the address is a constant at the top
of each. They were not re-run after being moved, so expect to fix a path.

## Not part of this work

Physics and destruction, capture/profiling tooling, lit particles and smoke are on the wider
comparison page but outside this plan (ledger row "Scope decision"). Motion blur and depth of field
are built and off in every tier.
