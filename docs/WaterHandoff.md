# Water - handoff (updated 2026-12-06)

This page is the starting point for whoever picks up the water work next. It says what is finished, what is broken, where
the code is, and how to test it. It is written to be believed: nothing is called fixed here unless the owner watched it fixed.

## Where it lives

- Branch **`feat/water-rethink`**. `main` is at `b751a1af` and holds none of the water work. Never push or merge
  water work to `main` without the owner saying so.
- Design of record and build log: [`WaterCore.md`](WaterCore.md). Its §0a table is the one-page status; sections §58-§66 are
  the most recent work. The file is long (~17k lines); read §0a, then the section a defect points to.
- Engine code: `engine/include/core/water/`, `engine/src/core/water/` (the core: `WaterCoreManager`, the solver, the record
  readers, `WaterSkin` for far water), water shaders in `shaders/water_*`. Editor wiring and timers: `editor/src/Application.cpp`.
- Tools: `tools/water_*.py` (bench driving, clips, measurements). The demo: `tools/water_demo_tour.py`.

## What the owner has signed off (works, seen in motion)

Pond physics; splashes and floating wood; near ripples; wading and scene changes; lake patches' cost rule (a splash costs the
same on any size of lake); the stored water's surface at shores (§60); level rivers' look; the sea to the horizon; far ripple;
the edge blend at a patch's box edge; water on the 1/8 m terrain. Each has its clip in §0a.

## What is broken (seen by the owner, NOT fixed)

1. **Lake patch level gap and wake squares: BUILT, NOT SIGNED OFF (§66, 2026-12-06).** Frozen brick columns used to act as permanent walls: the
   focused red control holds a 21.86 mm sharp step. The new conservative fine-column exchange passes level across those frozen
   bricks without waking or allocating them; the step is 1.75 mm (1.90 mm with editor-style tick batching). It is explicitly
   limited to 1.5-50 mm resting seams, so decimetre/metre wave and terrain profiles remain the solver's job. Flat water is
   bit-identical, absent sparse air is untouched, and disconnected 1 m/5 m pools exchange nothing. The owner then rejected the
   2026-12-06 lake clip because activating stored grid-8 water launched ~49 mm square-edge disturbances away from the falling
   blocks. The cause was compaction treating the unsampled part of an off-lattice 1/8 m bed cell as an air void. The GPU now keeps
   the exact record-run floor per fine column and does not compact a fresh seed until physical transport changes it. Release red/
   green tests pin both halves: a no-input whole-patch wake has a 0.01 mm worst adjacent step (0.97 mm uniform adjustment), while
   the real impact moves the source 333 mm and stays within 1.28 mm / 1.85 mm beyond 3 m. Re-record the same camera with the GPU
   free and have the owner watch it before calling this fixed.
2. **River cadence: invalid old evidence, replacement pending (§62.8).** The rejected clip has only 105 frames in 14.1 s—7.45
   actual fps—matching the external-GPU-load state, not the clean ~50 fps engine state. The recorder now hard-fails under 27 real
   fps or 95% duration. Re-record with no other GPU program and retain `nvidia-smi` before/after; continue engine-side work only if
   that valid take still stutters.
3. **River speckles/line: BUILT, NOT SIGNED OFF.** The measured draw-only gain 0.35 previously produced zero near-white pixels
   while preserving ripple motion; it is now the default (red at 1.0, green at 0.35). Needs the same-camera river clip.
4. **Beach artifacts: BUILT, NOT SIGNED OFF (§63.1).** Foam and skin depth now interpolate continuously at shared mesh corners;
   the far-terrain underlay and mean-depth fixes remain. Thirteen focused mesh/skin/no-hole tests pass. Needs the same-camera Coast
   clip to judge foam blocks, the bright handoff and 4 m colour steps in motion.
5. **Far-skin missing segments: test-covered, NOT SIGNED OFF.** Camera flights at 40 and 120 m/s report zero motion holes and zero
   double-drawn points. Re-run the original moving-camera path and let the owner watch it before closing the complaint.

The demo tour that shows all of this: `docs/evidence/water_demo/water_demo_tour.mp4` (not signed off - the owner: "all the
old issues seem to be present").

## How to test

- Always **Release**. Debug is ~300x slower for the water suites.
- Put the uv Python on PATH first (the exes link `python312.dll`):
  `export PATH="/c/Users/jack/AppData/Roaming/uv/python/cpython-3.12-windows-x86_64-none:$PATH"`
- Unit: `build/tests/Release/phyxel_tests.exe --gtest_filter='*Water*:ShoreReach*'`
- Integration (GPU water; run from the repo root, no bench engine running):
  `build/tests/integration/Release/phyxel_integration_tests.exe --gtest_filter='*Water*:*Scene*'`
- Result at handoff: see "Test state" below.
- Bench worlds: `C:\Users\jack\Documents\PhyxelProjects\WaterBench_*` (Coast = sea/beach, RiverFallOn = river, RiverCarve =
  generated lake, Creek = pond). Copy a bench's `worlds/` folder before a run and restore it after; runs change the stored
  water. All four used in the last work were restored and match their backups at handoff.
- Run a bench engine: `phyxel up <bench dir>` with the uv Python on PATH; drive it over HTTP on the project's port
  (`tools/water_bench.py`). Engine screenshots (`/api/screenshot`) omit some water layers; clips use gdigrab.

## Rules the owner set (keep them)

- Nothing is done until the owner sees it in motion and says so. Status words: "built, not signed off".
- Never commit `tools/meshy.local.json`.
- Docs change in the same commit as the code; a failing test first, then the fix.
- One water model (the pond's 1/9 m cells) for everything simulated; no universal water level; edits and digging never create
  water; no voxel ever floats up as if gravity were off; camera distance may change cost and detail, never outcomes.

## Test state at handoff

Latest run 2026-12-06 on the current Release build:
- Unit `*Water*:ShoreReach*`: **343 / 343 passed** in 16 min 17 s. This includes the new river-look, foam-corner,
  skin-depth-corner and all existing far-skin flight tests.
- Capture-quality Python contract: **2 / 2 passed**.
- Focused integration regressions: **11 / 11 passed**: the seam and deep uneven lake pair, three exchange-scope controls, mesh
  parity, and five lifecycle tests that failed in the earlier clean full run. The required full integration gate
  `*Water*:*Scene*` then passed **134 / 134** in 25 min 08 s. In that full run,
  `APatchBuiltOverFramesKeepsEachFrameShort` was green; the worst observed staged phase was 5.56 ms.
- The aggregate MCP Release build is green. Its earlier failure was not water or test discovery: the e2e post-build unconditionally
  copied a repository-root `worlds/` directory that does not exist. The copy is now conditional; e2e discovery also has an explicit
  60 s allowance (the executable currently enumerates in 58 ms).
