# Water - handoff (2026-12-04)

This page is the starting point for whoever picks up the water work next. It says what is finished, what is broken, where
the code is, and how to test it. It is written to be believed: nothing is called fixed here unless the owner watched it fixed.

## Where it lives

- Branch **`feat/water-rethink`** (pushed). `main` is at `b751a1af` and holds none of the water work. Never push or merge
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

1. **Lake patch: the woken water ends up at a different level from the still water.** A splash wakes water well away from the
   drop; the woken water settles a few mm to cm off the frozen water around it; frozen brick columns act as walls and hold the
   step for ever. On screen: stair-stepped dark lines far from the drop, dips, and by the end an obvious gap between woken and
   still water. Cause measured in §58.15. A fix is designed in **§66** (let level pass across the frozen edge without waking
   it) - **not built, not tested.** The edge blend (§0a row 11) does not touch this; it only smooths the patch's outer box edge.
   Clip: `docs/evidence/water_demo/lake.mp4`.
2. **River: the demo's river stop is very stuttery.** Cause **not determined.** What is known (§62): steady state in Release is
   only ~50 fps on that bench, GPU-bound, with the CPU waiting on the water's GPU fence (~8 ms) plus ripples (~3.3 ms) and far
   skin feeding (~4.6 ms) per frame. Separate ~7 fps episodes coincided with another program (a game) using the same GPU; with
   it closed none were seen in 15 min - but the owner still sees the stutter in the clip, so treat the stutter as open. Record
   `nvidia-smi` before and after any frame-rate measurement; the owner runs games on the same GPU.
   Clip: `docs/evidence/water_demo/river.mp4`.
3. **River: square white speckles** on the surface, and a straight line crossing it (§61 stop 3). Not fixed.
4. **Sea at the beach: blocky white foam squares** in the swash, a bright straight line where the shore band meets the drawn
   sea, and the far skin's 4 m cells showing as stair-stepped edges past ~48 m (§61 stop 4, §63, §64). Built but not shown to
   the owner: the far skin's mean-depth change (§64 step 1) and the far terrain kept under the 1/8 m ground (§65.4, which
   removed the white wedges and dark lines at the Coast shore in `w65_shore_before_after.png`). Not signed off.
5. **Far skin: water missing in segments a short way off** (owner, 2026-11-20). Worked on in §58.4, never shown fixed.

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

Run 2026-12-03/04 on HEAD `35b5d347`'s Release build (no source newer than the exes):
- Unit `*Water*:ShoreReach*`: **340 / 340 passed**.
- Integration `*Water*:*Scene*`: **130 / 131 passed. FAILED: `WaterRecordTilesTest.APatchBuiltOverFramesKeepsEachFrameShort`**, a
  frame-time test (it printed: worst frame after a push, staged 126.32 / 122.08 ms, immediate 177.98 / 28.72 ms - a 149 ms spread
  between two identical runs). The GPU was at 100 % during the run (World of Warcraft and another Phyxel engine were open), so
  this result says nothing either way; it has to be re-run with the GPU free before anyone trusts or dismisses it.
