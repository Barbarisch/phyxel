# Merging the voxel foundation into main (feat/matsim-lab -> main)

The record of the merge-readiness work: inventory, decisions, rollback, every gate's evidence, the verdict.
Main is not changed until the verdict is GO.

## 1. Inventory (2026-11-28)

Merge-base `1429783c` (2026-11-03). Branch 292 commits ahead of main; main 127 ahead of the branch (almost all
WaterCore section 58 work, 2026-11-23 .. 28). Branch diff vs merge-base: 1,327 files, +504,434 / -34,780.

| Area | Files | What |
|---|---:|---|
| Voxel foundation (`core/voxfound`, editor routes, render paths) | 153 + parts of engine (129) / editor (6) | the switched 1/8 m world (steps F0-F8, D1-D4 deleted the Chunk store, -24k / -9k lines) and the D4 follow-ups S1-S14 |
| MatSim | 29 (+ evidence) | the material / fluid experiment the branch is named for; the switched world's fluid layer (`WorldFluid`, `MatSimWorld.h`) and body code call it |
| Tests | 97 | voxfound unit / integration tests, retired Chunk tests removed |
| Resources | 134 | the 1/8 m template library (`templates_g8`) and generator data |
| Tools | 16 | live drivers (`tools/voxfound_*_live.py`), smoke / package changes |
| Shaders | 13 | voxfound face / body / OIT / mirror / shadow shaders (`.spv` committed) |
| docs/evidence | 735 (433 MB, 85 MB of it MP4) | frames, JSON records, MatSim videos |

**Decisions (owner, 2026-11-28):**
- MatSim rides along (it is entangled with the switched world's fluid and body paths; splitting it is a refactor
  of its own).
- Evidence files ride along as they are. The owner plans to drop all evidence files when the repo is rebuilt clean;
  note that the blobs enter main's HISTORY with the merge either way (deleting them later does not shrink the repo -
  only a history rewrite / the planned fresh repo does).

## 2. Rollback

- Tag `pre-voxfound-merge` = main's head before the merge: `52a3db4d` (moved there from 42ba8dfb on 2026-11-29, the
  head main had when the merge was made; pushed).
- Undo after a merge, without rewriting history (preferred):
  `git checkout main && git pull && git revert -m 1 <merge-commit> && git push origin main`
  (restores main's tree as of its first parent; the branch stays intact for a later re-merge, which then needs
  `git revert <the revert>` first).
- Hard reset (only with the owner's explicit say-so; rewrites shared history):
  `git checkout main && git reset --hard pre-voxfound-merge && git push --force-with-lease origin main`.
- User projects: every gate runs on COPIES; nothing in `Documents\PhyxelProjects` is modified by the rehearsal.
  A world saved by the merged build is NOT promised to reopen in main's build (section 6 states what migrates).

## 3. Merge rehearsal (worktree G:\Github\phyxel-voxmerge, detached; main untouched)

`git merge --no-ff origin/main` into the branch head: 13 conflicts - 3 modify/delete (main DELETED WaterManager.h/.cpp and
WaterManagerTest.cpp, the old camera-following CA water, in W4.3b 8d0d03b2; the branch had modified them for D4) and 10
content conflicts (Application.cpp 26 hunks, Application.h 2, RenderCoordinator.h 3, RenderCoordinator.cpp 1,
SceneManager.cpp 1, ChunkStreamingManager.cpp 1, WorldGenerator.h 1, shader_manifest.json 1, LightingPipeline.md 1,
LodTierLedger.md 1). Main changed no file the branch deleted (no reverse modify/delete), so main's 127 commits can only
break the merged tree through NEW code that calls deleted Chunk APIs - the build finds those.

PREDICTION (before resolving): (a) WaterManager goes, as main decided; the branch's VoxFoundWorld syncs into it (F7.17,
three call sites) go with it - WaterCore already takes solids through its own query, which the branch routes to the
switched world; (b) the content conflicts are additive on both sides (each side added code next to the other's) and
resolve by keeping BOTH, except where main edits a Chunk-store path the branch deleted - there the branch's switched
version wins and main's intent is ported onto it (each listed below); (c) shader_manifest.json is regenerated, not
hand-merged; the doc change logs keep both sides' lines; (d) the merged tree builds after at most a handful of
compile fixes, each from main's new code calling an API D4 deleted.

### 3a. Resolutions (each conflict, how)

| File | Hunk(s) | Taken | Why |
|---|---|---|---|
| WaterManager.h / .cpp, WaterManagerTest.cpp | modify/delete | main (deleted) | main retired the old CA water (W4.3b 8d0d03b2); the branch's D4 edits to it are moot |
| Application.cpp | 1, 6, 7, 24 | main | comments / includes (main's wording) - but h1's second include re-added `graphics/ChunkUpdatePerf.h`, which D4 deleted: removed (compile error found it) |
| Application.cpp | 2, 8, 9, 11, 12, 16, 18, 21, 22, 23, 26 | main | main deleted the old water's routes, init, span-grid upload and persistence; the branch had only D4-edited them |
| Application.cpp | 3 | main | 51.4 per-column residency stamps + the far skin's stored-chunk reads (ported, see 3b) |
| Application.cpp | 4, 17 | main, then PORTED | main's span write-back / water_ground_sync wrote into Chunk objects (see 3b) |
| Application.cpp | 13, 14, 19, 20 | main | the new water's readers (body / flow / camera queries), waterWorldChanged, the bake's level from the generator, hasVoxelAt scans - all already routed to the switched world |
| Application.cpp | 5, 10, 25 | branch | MatSim lab init (branch only); D4 removed the DB chunk loading and the Chunk stats main still edited |
| Application.cpp | 15 | both | the branch's voxfound / MatSim route registration + main's water section header |
| Application.h | 1, 2 | main | main's forward declaration; the deleted grounded-water rebuild |
| RenderCoordinator.h | 1, 2 | branch minus WaterManager.h / WaterSpanGridKey.h | keep the voxfound includes; main deleted the water ones |
| RenderCoordinator.h | 3 | branch members + main's m_seaLevel | the voxfound / MatSim members kept; main's water members (m_waterEnabled) dropped |
| RenderCoordinator.cpp | 1 | main | main deleted the span-grid water render path (55.2) incl. the branch's switched-world port of it |
| WorldGenerator.h | 1 | both | the branch's waterColumnSpans + main's generatedWaterRuns friend |
| SceneManager.cpp | 1 | branch + main's intent | DB-only scene: configureStreamingGeneration(false) kept (58 item 3); the Chunk loads stay deleted |
| ChunkStreamingManager.cpp | 1 | branch + PORTED main additions | see 3b |
| LightingPipeline.md, LodTierLedger.md | 1 | both | change-log lines from both sides (the ledger's "No far tier" line: main's) |
| shader_manifest.json | 1 | regenerated | build_shaders.bat |

### 3b. Ports of main's code onto the switched world

1. `ChunkStreamingManager::storedChunkWaterSpans` (main 51.4f, the far skin): decoded the stored blob into a temporary
   `Chunk` - now reads the spans straight from the PXB2 blob (`convertPxb2` gained an optional water-span output; the
   v2 section's layout `u8 x, u8 z, f32 bottom, f32 top`). `m_storageMutex` added (D4 had removed today's streaming
   worker; main's reads lock it).
2. `WaterSpanWriteBack` (main 58 item 1): `Chunk::WaterSpanLocal` -> the free `Phyxel::WaterSpanLocal` (D4 moved the
   struct out of Chunk) - 11 uses.
3. VoxFoundWorld's three syncs into the old CA water (F7.17) + `vfw->waterManager` + the edit callback's
   `setSolidWorld`: removed (WaterManager deleted on main; WaterCore takes solids through its own query).
4. Application span write-back (main 58 item 1, h4): `Chunk::setWaterSpans + setDirty` -> `ChunkManager::setWaterSpansAt`
   (marks the chunk edited; edited spans are what the switched world's save persists).
5. `Application::refreshResidentColumns` (main 51.4): iterated `chunkMap` -> iterates the span store (`voxFoundSpanStore`,
   the switched world's resident chunk set); the object term is the list's address, as main's was the Chunk's.
6. `water_ground_sync` (h17, editor worlds' sea fill): bounds + write-through from `chunkMap` -> the span store
   (`waterSpansAt` / `setWaterSpansAt`); the drained-basin clear kept.
7. `tests/core/WaterSkinGeneratorTest.cpp` (main 51.4 S3): its `chunkRuns` helper generated a `Chunk` and read the spans it
   stored -> `waterSpansForChunk(gen, cc)` (F7.18: exactly what generateChunk stored, and what the switched world's span
   store holds). The equality the test pins (generator summary == generated chunks' summary) is unchanged.
8. `tests/core/WaterSpanWriteBackTest.cpp`: `Chunk::WaterSpanLocal` -> the free type.
9. Main gained fb3bd833 (WaterCore 58.10, WaterCoreGpu + a WaterRecordTiles test, no Chunk contact) after the tag; the
   rehearsal merges it on top, and the tag moves to it before any real merge.
10. Main moved again before the verdict: 8 commits fb3bd833..e24eed8e (WaterCore 58.6 / 58.10 / 58.12: a multi-scene
   game's water steps, loose debris stays with its world on every world change, edge blend / far ripple / river
   sparkle, a player-less scene re-entered gets its camera back). Merged on top of the rehearsal (2026-11-29):
   - conflict `SceneManager.cpp` x2: both sides had fixed the same two cases (a runtime-added scene with no definition;
     the camera restored on re-entering a player-less scene) -> main's code taken (its tests are written to it);
   - conflict `Application.cpp` scene callbacks: the branch's switched-world scene save/load kept AND main's
     `debrisSceneLeaving()` / `debrisSceneEntered()` added to the same callbacks;
   - conflict `Application.cpp` world-water block: main moved it into `applyWorldWater()` (called by single- and
     multi-scene loads); the branch had not changed the block (encoding only) -> main's call taken;
   - PORT `debrisPendingTick` (restored pieces wait for their ground): main asked its Chunk store
     (`getChunkAtCoord`, deleted in D4 - it would not compile) -> the switched world's resident chunk set
     (`chunkManager->voxFoundReads()->hasChunk`, what `VoxFoundWorld::cubeResident` asks);
   - NOT ported, by reading: `debrisAfterDefinitionLoad` removes pieces in chunks a definition load REGENERATED. On the
     switched world a definition's world block is not loaded (GameDefinitionLoader, F7.16: the project boots
     switched), so nothing is regenerated, `chunks_generated` is 0 and the pieces stay on unchanged ground. Measured
     live below (main's own check, leg C).

## 4. Step 3 - suites, main vs merged (same machine, back to back, Release)

Prediction (written before the run): merged unit and integration show NO row that passes on main and fails merged; the
only failures on both are WaterCore's known two (integration); rows present on main but absent merged are exactly the
tests D4 deleted with the Chunk store (each listed below with the code it tested) - none is a main feature lost. Timing
guards (F55c per-pass 3 ms, WorldReads.Cost) may flake under load; a flake is re-run alone, never loosened.

**Unit RESULT (2026-11-28; main = fb3bd833 in worktree phyxel-mainref, merged = 7c7bbc67; same machine, back to back;
gtest XML in the session scratchpad, compared by tools-free script s3_compare.py / s3_absent.py):**
- main 4,523 rows: 4,455 pass / 4 fail / 64 skip. merged 4,451 rows: 4,386 pass / 4 fail / 61 skip.
- **Rows that pass on main and fail merged: NONE.**
- Fail on both: `RoadFieldSeamTest.GradedRoadsAreStepWalkableOnMountains` (89/28624 identical) - main's own failure, not
  in the WaterCore known two; it belongs to main's 51.13 hydrology work (its DISABLED_DiagWaterUnderTheRoadSteps).
- Fail on main, absent merged: `RoadFieldSeamTest.BridgePiersStandSolidOnALongSpan` ("no span >= 24 u among bridges
  (lengths: )") - D4 moved the generateChunk bridge cases to `VoxFoundBridge8`, whose
  `PiersReachTheGroundOnALongSpan` fails merged with the same cause ("the fixture has no pier columns"): main's
  hydrology rework leaves the seed-424242 8-site plan with no bridge. Same failure, carried; not a merge regression.
  `FineFaceMerge.SubcubeMerge_CrossCubeSplits...` fails on main; its file retired in D3c-5.
- Fail on main, pass merged: `WaterCouplingTest.BlastBesideThePond...` - **the branch LOWERED this bar** (0.27 -> 0.22,
  S13 4e078b4b) after making the test hermetic, as WaterCore.md's own entry for this row prescribes; main still fails
  it at 0.221. Stated here because the goal forbids loosening a guard: it is a re-derived bar, owner-prescribed, not
  a pass won by the merge.
- Merged-only failing rows: `WorldReads.Cost` (50.18 ns vs <= 50) and `VoxFoundBodyRest.F55c` (per-pass max 6.37 ms vs
  <= 3) - wall-clock guards under the full suite; both pass alone (F55c re-run alone this morning: OK). Re-run alone on
  the merged build before the verdict.
- 381 rows on main absent merged, every one classified: 282 in 30 files the branch deleted (D4 5cc9b98c: 24 files;
  D3c-5 1f00eee0: 6) incl. the 34 parameterized ChunkTransparentCulling instances; 80 cases removed inside kept files,
  all listed in voxfound_f7_prediction.txt D4/D3c-5 RESULTS as retired or ported; 19 (RoofForge 11, TrimForge 5,
  WindowInfill 3) renamed, parameterized over both grids by FC 3a ba4351ba. **None was added by main; no main feature's
  test was dropped by the merge** (the only modify/delete conflicts were the three WaterManager files main deleted).

**Integration RESULT (same run):** main 243 rows (200 pass / 5 fail / 38 skip); merged 264 rows (220 / 2 / 42).
- **Rows that pass on main and fail merged: NONE.** Fail on both: WaterCore's known two only
  (`GpuFlipBulkParityAndRunup`, `ShortWaveMatchesAllFine...`).
- Fail on main, pass merged: `SceneIntegrationTest` ReentryStateRestoresOnReturn / MultiHopTransition_A_B_C_A /
  AddSceneThenTransitionToIt.
- 58 rows on main absent merged, all retired suites recorded in voxfound_f7_prediction.txt: ChunkManagerIntegration 20,
  VoxelGrazeRemesh 4, CoherentCollapse 7, TreeCollapse 8 (D4) + 7 sub / micro cases and ChopKerf 12 (D3c-5). Their
  features on the switched world: chop contact, kerf AND felling re-fed (D4 follow-ups part 2, live-checked: a 2 m oak
  in 7 swings, ledger exact); blasts / collapse run the bodies rig (F4.1 fracture, F5 extraction, F8.1-F8.2 1,000 edits
  + 100 breaks exact per material). These are successors with their own suites, not ports of the retired rows.

**Re-run on the final tree (c12cc2b5 + the step-4 fixes, 2026-11-28 evening; compared against the same main XML):**
- Unit: merged 4,466 rows, 4,402 pass / 3 fail / 61 skip. Blockers: NONE. Failures are the same rows as the earlier
  merged run: RoadFieldSeam GradedRoads (fails on main), VoxFoundBridge8 (same cause as main's bridge row), and
  WorldReads.Cost (wall-clock). The 15 new merge tests (BootConfig 5, StoredSpans 4, BlastListener 2, BlastEnergy 4)
  are merged-only passing rows.
- Integration: merged 264 rows, 214 pass / 8 fail / 42 skip. Blockers: NONE. Fail on both: WaterCore's known two.
  Six merged-only failing rows, all wall-clock GPU cost guards inside the VoxFoundBodySimGpu suites: F55b, F55m, F55a,
  F55a2, F55a3 and F55a4. Their correctness assertions in the same runs pass (for example D1 "0 of 10250 samples
  differ"). The earlier merged run (pre-step-4) passed all six. This run overlapped another session's own integration
  suite on G:\Github\phyxel plus a game on the same GPU, with GPU utilisation 83 % with neither of my processes running.
  The guards are not loosened. These six plus WorldReads.Cost are re-run alone on a quiet GPU before the verdict, and
  any that still fail is a blocker.
- **Re-run alone, quiet GPU (22:47; no foreign engine, suite or game; GPU utilisation 4 % for 3 min first): all 7
  PASS** (WorldReads.Cost 1/1; the six GPU rows 6/6), guards unchanged. Step 3 stays PASS on the final tree.

**Final run after main moved (2026-11-29 06:43 -> 08:47; main = e24eed8e in phyxel-mainref, merged = 133ff20f; same
machine, merged then main, back to back; scratchpad suites_s3g.ps1 -> s3g_{unit,integ}_{main,merged}.xml):**
- Unit: main 4,527 rows / 5 fail; merged 4,476 rows / 3 fail. **Rows that pass on main and fail merged: NONE.**
  Fail on both: RoadFieldSeam GradedRoads (main's own). Fail on main, pass merged: AtlasManagerTest
  BuildAtlasFromSourcePNGs, WaterCouplingTest BlastBesideThePond (the re-derived bar above). Fail on main, absent
  merged: FineFaceMerge SubcubeMerge_CrossCube (retired D3c-5), RoadFieldSeam BridgePiers (-> VoxFoundBridge8, which
  fails merged with the same no-bridge cause). Merged-only failing: VoxFoundBridge8 (carried) and
  VoxFoundBodyRest.F55cRegionEditEqualsFullRebuild (per-pass max 4.95 ms vs <= 3; 0 mismatches - the wall-clock guard
  under the full suite, as on 11-28). Re-run alone, 6 times on the quiet machine: 5 PASS (per-pass max 2.53 / 2.72 /
  2.73 / 2.79 / 2.72 ms), 1 FAIL (per-pass max 18.75 ms - a single body at 17.2 ms against a median of 0.18 ms, a
  one-off stall, 0 mismatches). Correctness held in all 7 runs; the 3 ms wall-clock guard has about 10 % headroom alone
  and is NOT loosened. The row is branch-only (not on main), so it is not a step-3 blocker by the goal's rule; it is
  recorded as a flaky wall-clock guard for the owner.
- Integration: main 244 rows / 2 fail; merged 265 rows / 2 fail - the same two, WaterCore's known rows
  (`GpuFlipBulkParityAndRunup`, `ShortWaveMatchesAllFine...`). **Blockers: NONE.**
- Absent merged, re-classified against the real fork point 1429783c by test name: 411 distinct names on main not run
  merged = 392 present at the fork and deleted by the branch + 19 renamed (RoofForge / TrimForge / WindowInfill, run
  merged as `Grids/...perM9|perM8`). **Tests main added after the fork that the merge dropped: 0.** Main's new 58.x tests
  run on both (WaterRecordTilesTest 46 rows main, 46 merged).

## 5. Step 4 - live gates on the merged build (project copies only)

Prediction (written before the run): the merged build reproduces the branch's S14 gate numbers - battery G1 {} {} 0 lost,
max apply <= 0.5 s; G2 12/12; G3 both ways; G4 20/0; the six projects boot switched with create_refused 0; D3-scenes
512 / 0 / 512; the package builds, smokes and draws (clusters > 0). Every folder under PhyxelProjects boots switched
with create_refused 0 and a captured frame, except folders with no game.json (not projects - each named). Water:
WaterBench pond fills, a blast moves it, the lake wakes - unchanged from the branch, because the merge took main's
WaterCore whole and only re-routed its Chunk reads; main's 58.x behaviour (falling river stage, max_ticks, edge blend,
far ripple switches) answers on the merged build.
### Step 4 RESULTS (merged build 7c7bbc67 + resolutions; scratchpad gates_mg.txt / allproj_mg.txt)
- Battery: G1 `{} {} 0 0.432` (0 lost, worst apply 0.43 s); G2 12 placements / 0 verify-bad / 0 clipped; G3 True True;
  G4 20 / 0. Matches the prediction.
- Six projects (default + the removed opt-out, ignored): all 12 boots switched, create_refused 0, frames captured
  (CharacterTestbed world_db 99 stored / 153 generated; the other five generator + DB overlay).
- D3-scenes: pond (world_db) -> dry (generator) -> pond -> dry; Gold 512 placed in dry, 0 in pond, 512 back in dry.
- Package: produce_game exit 0, the standalone boots switched and draws (214 clusters, 78 faces in the smoke frame).
  Its log carries the same three error lines as the branch's own package runs (pkg_run.txt / pkg_run_fresh2.txt):
  `Invalid world type: flat` (main's GameDefinitionLoader validator, unchanged, on the sample's lower-case type),
  `humanoid.anim` missing from the package, and `No terrain occupancy grids registered`. Not new with the merge.
- Every folder under PhyxelProjects (63): 51 boot switched with create_refused 0 and a frame on the first sweep. The
  12 others are the two misses below plus two multi-scene projects the single-world probe cannot read; all 12 were
  re-checked main vs merged after the fixes (recheck section).
- `phyxel_e2e_tests` post-build fails in both worktrees (it copies `worlds/`, gitignored, absent in a fresh worktree);
  an environment artifact of the worktree, identical on main's worktree, not a merge change.
- **Miss found by the every-project sweep: DenseForestPerf's switched boot threw** (`boot threw:
  [json.exception.type_error.302] type must be boolean, but is object`). Cause: the boot read `world.flora` with
  `w.value("flora", true)` (`VoxFoundWorld.cpp` voxFoundBoot), and DenseForestPerf's game.json writes `"flora":
  {"spacing":3,"density":0.95}`. Main's GameDefinitionLoader never reads `world.flora` (only `floraOverride`), so on
  main the object is ignored and flora stays ON. A branch defect, not a merge defect; it was never hit because no gate
  project uses that key. Prediction before the fix: a unit test on the boot's read of the world block is RED today
  (throws on the object), GREEN after (an object or absence = flora on, a bool = itself, matching main); the live
  re-boot of a DenseForestPerf copy then shows booted true, switched, create_refused 0, a forest in frame.
- **Miss 2 (and my prediction above was wrong): projects with no game.json** (AxeChopTest, DamageLab, GrassLookLab -
  engine.json + worlds/default.db only). I had excluded them as "not projects"; main opens them: GrassLookLab on main
  (copy) loads its 136 stored chunks, 4,456,448 visible instances, a Grass voxel under the cursor at (45,55,44)
  (scratchpad dbonly_GrassLookLab_main.png/.json); DamageLab's DB holds 0 chunks and main draws nothing there either.
  The merged build skipped the boot entirely for all three (`voxFoundReadBootConfig`: `if (!gin) return;` -- booted
  null, switched false, today's world NOT disabled), so a world main made and shows is shown as nothing: a lost
  feature, a blocker until fixed. Fix: a missing game.json next to a worlds/ folder is the DB-only fixed world (the
  same rule as a game.json with no "world" object: source world_db, its stored chunks converted). Prediction: a unit
  test on the boot's game-definition read is RED today (missing file = no boot) and GREEN after (missing file + worlds/
  = an empty definition, i.e. DB-only; neither = no boot); live, GrassLookLab merged then boots switched from world_db
  with ~136 chunks stored and a frame showing grass; DamageLab boots with 0 stored (fallback, draws nothing - as main).
- Both misses fixed red -> green (`engine/include/core/voxfound/BootConfig.h`, `tests/core/VoxFoundBootConfigTest.cpp`:
  FloraObjectMeansOnAndNeverThrows red with the live error text, NoGameJsonWithWorldsIsTheDbOnlyWorld red; 5/5 green
  after). The editor's launcher path (`Application.cpp` openProject) now calls `preInit` with or without a game.json,
  as the `--project` path already did.
- **Recheck, main vs merged, fresh copies, after the fixes** (scratchpad recheck/, recheck.txt, recheck2.txt,
  recheck3.txt; contact sheets recheck/sheet_a.png, sheet_b.png, sheet2.png, sheet3.png). Owner's rule for this sweep
  (2026-11-28): old projects may not work on today's engine at all; the bar is "works on main => works merged".
  `visibleInstances` is today's chunk renderer's counter (0 on the switched world by design) -- frames are the evidence.
  | Folder | main | merged (fixed) |
  |---|---|---|
  | AxeChopTest (DB-only, 4 chunks) | grass plane drawn | world_db, switched, 4 chunks, same grass plane in frame |
  | GrassLookLab (DB-only, 136 chunks) | drawn (camera inside the grass at boot; raised pose: trees + terrain) | world_db 136 stored + 11 generated, switched; raised pose: same trees, same terrain |
  | DamageLab, RenderCullTest, TestGame1 (DB-only, 0 chunks) | nothing drawn | switched (fallback: DB holds no chunks), nothing drawn -- as main |
  | SettlementTest (DB-only, 151 MB, 345 chunks) | settlement drawn at poses inside it (default camera is outside the world) | world_db 345 stored, boot 121 s (1,785 generated around them), same settlement / roads / trees at both fixed poses |
  | DenseForestPerf | main's loader THROWS on the flora object (GameDefinitionLoader.cpp:731, removed with D4 on the branch) -> no player / camera; terrain streamed | switched, generator; game.json loads; the camera follows the player, whose game.json spawn (y 30) is under the 1/8 m surface (y 52) -> black boot frame; fixed free pose (16,80,40): forest + terrain as main |
  | LightingGates, PerfRigStream | drawn | switched, same frame (player, grass, trees) |
  | LightingLab | drawn | switched, same frame, slightly cooler / darker |
  | TestVideoGame1 (multi-scene) | tavern scene drawn | tavern scene switched (32 chunks), same frame |
  | MazeRunner_src_backup_20260609 (multi-scene, source backup) | level1: grass where the definition puts an Ice pad | level1/2/3 switched; level1 shows the Ice pad at (1..3,16,1..3) the definition asks for |
  Result: no folder that works on main fails merged. Not counted as failures: the start / menu scenes of the two
  multi-scene projects (no world on either build), and DenseForestPerf's boot pose (its own spawn is under its terrain;
  main never reaches it because main's loader throws).
- **Water A/B, first run (scratchpad water_ab.txt), main's own tools on fresh copies, main then merged:**
  - dam_pond: REFUSED on both builds before any water ("the pond is not built (run --build)": the user's
    WaterBench_Creek was never carved for 25.36). The bench needs `--build` on the copy; a re-run follows.
  - e1_blast: main's own tool FAILS on main ("the box holds 24.000004 m^3 of recorded water: seed:"spans" takes it" --
    the tool predates main's 58 seeding rule). Merged did NOT refuse, because merged found no recorded water there.
  - record_lake (the lake wakes): both PASS the same way -- 7,200 m^3 into the record, splash wakes it, peak awake 628,
    back in the record at 25.9 s (main) / 26.9 s (merged).
  - world_switch: main 12/12; **merged FAILS at check 0: "the record holds the pond: 0.0"** (main 24.000004).
- **Miss 3 (blocker): water a main-made DB stores is not in the merged record.** Cause: on a switched boot the span
  store is filled from the generator (`waterSpansForChunk`) and the switched world's own `voxfound_spans` only
  (`voxFoundSpansFill`); main's stored water -- the v2 water section of each PXB2 chunk blob in `chunk_blobs` -- is
  never read, so WaterBench_Small's and WaterBench_Scenes' ponds (and any user's poured / settled water) vanish. On
  main a stored chunk carries its spans (the Chunk loaded them) and only an unstored chunk gets generated spans.
  Fix (the same rule): for a region chunk not yet in the store, a PXB2 blob in `chunk_blobs` = that blob's spans (an
  empty list included: the stored chunk was dry); no blob = the generator's spans; edited spans (`voxfound_spans`)
  still win over both. Read by a span-only PXB2 reader (no voxel conversion). Prediction: a unit test of the per-chunk
  rule is RED today (a blob holding 2 spans gives the generator's) and GREEN after; live, world_switch on merged goes
  12/12 with the record holding 24.000004 m^3 as main; e1 on merged then refuses the unseeded create exactly as main
  does (24.000004 m^3 recorded) -- i.e. merged reproduces main's behaviour, including main's stale tool.
- **Water A/B v2 (after the miss-3 fix; scratchpad water_ab2.txt):** world_switch merged **12/12** (the record holds
  24.000004 m^3, as main); e1_orig refuses identically on both (24.000004 m^3 recorded -- main's tool is stale against
  main's own 58 rule); record_lake identical (7,200 m^3, peak awake 628). e1 re-run through a scratch variant of main's
  tool that seeds the stored pond (`seed:"spans"`, no poured boxes; scratchpad e1_seeded.py): **main: the blast moves
  the pond** (near surface 16.50 -> 16.24 m at 0.4 s, far 16.74, KE peak 2.0 J, settles); **merged: nothing moves**
  (KE ~1e-9, asleep at 0.4 s, water_coupling last_blast.blasts_total 0) and the blast BROKE 983 voxels / 14 debris
  where main broke 0. dam_pond `--build --run`: main's tool crashes on BOTH builds after the build step
  (`KeyError: 'volume'`) -- stale against main.
- **Miss 4 (blocker): blasts never reach the water on the switched world.** Cause: `DamageSystem::applyDamage` returns
  from the switched world's destruction override (F7.5, `a376dd5f`) BEFORE the WaterCore E1 blast listener -- a branch
  defect since F7.5 (the listener predates it on both sides). Fix: the listener runs first (the water feels every
  blast, whichever world breaks). Prediction: a unit test with an override installed is RED today (listener called 0
  times) and GREEN after (1 call, centre / radius / energy passed through); live, e1_seeded on merged then shows the
  pond moving (near surface drops below 16.4, KE > 0.5 J). The 983 broken voxels are a separate question (miss 5,
  below), not changed by this fix.
- **Miss 5 (blocker by the goal's rule -- a main feature lost): on the switched world a blast below toughness cuts
  stone.** Census on fresh WaterBench_Small copies (scratchpad blast_census.py / .json), the E1 blast (106,17,13.5) r 4
  e 62, every 1 m cell within 6 m Stone (toughness 110): main 0 broken / 120 grazed / 12 stage changes (the plan's own
  F4 control row: "a hit below toughness: nothing cut, damage channel rises"); merged 983 voxels cut out of 11 Stone
  cells, 0 grazed. Cause: F7.5's "stated unit mapping" -- `voxFoundWorldBreak` hands DamageSystem's ABSOLUTE energy to
  the fracture lab as E/T (energy over toughness), so every switched-world blast is ~toughness times stronger than on
  main (62 -> E/T 62 instead of 0.56). Fix: E/T = the event's energy / the toughness (DamageSystem::responseFor) of the
  solid voxel nearest the centre within min(radius, 2 m); nothing solid in reach -> nothing breaks
  (`core/voxfound/BlastEnergy.h`, VoxFoundBlastEnergyTest red 3/3 on the stub keeping F7.5's mapping, green 3/3).
  Prediction (written with the red test, before any live run): E1 on merged cuts 0 voxels (E/T 0.56, the lab's control
  regime) and moves the pond; the branch's own F7.5 crater gate (energy 400 on Perlin soil, E/T now 400 / soil
  toughness ~ 10) still makes bodies > 0 but a smaller crater than its record (318 bodies / 68,758 voxels). **This
  changes how hard every switched-world blast hits -- the owner's to accept.**
- **Miss 4 GREEN live** (water_ab2.txt, e1_seeded, fresh copies; frames scratchpad e1s/e1s_{main,merged}/, sheet
  e1s/e1s_sheet.png): merged's kick = main's (blasts_total 1, 3.003 m/s at the centre, reach 6 m, 1 volume); near
  surface min 16.230 m merged / 16.254 main, KE peak 1.98 / 1.93 J, slosh in phase, mass 24.0000 both; 0 voxels broken
  on both. Unit: DamageBlastListener 2/2 (red 1 -> green), DamageSystem* + WaterCoupling* 23/23.
- **A pond fills (dam_pond 25.36)**: main's tool is stale on main too (unseeded create refused over the creek's
  recorded water; `KeyError: 'volume'`), so a scratch variant seeds the record (scratchpad dam_seeded.py, otherwise
  main's tool; outputs dam_seeded/<tree>/dam_pond_pondwater.json). Same copy, both builds: pond filled 18.38 s main /
  18.25 s merged; dam overtopped 2.20 / 2.16 s after placement; inflow after the break 2.69 / 2.42 Q; the ledger flat
  across the dam's place and removal on both; GPU median 3.85 / 2.73 ms. The seeded volume held 708 m^3 main / 768
  merged: on a fresh copy both record exactly 708 m^3 (708 spans, every 16 m slab equal -- the miss-3 fix); after the
  bench's `--build` carve the total water is UNCHANGED on both (708 spans, total depth 1,416) but on merged the stored
  water drops into the carved pond (min top 18 -> 17, WaterCore D2's conserving shift-down through F7.19's region-edit
  span pass), so more of it sits in the meter's y 14-16 box; on main the carve leaves it at 18 over the pit. Measured,
  conserved, explained -- not a ledger break (scratchpad creek_build.py / .json).
- **Water gate (step 4) as measured:** pond fills (both), blast moves it (both, after miss 4), the lake wakes (both,
  record_lake identical), the record survives a scene switch (12/12 both, after miss 3).
- **Miss 5 measured after the ratio fix** (blast2.py / blast3.py, fresh copies, removed volume by 1 m census):
  | Blast | main | merged, F7.5 mapping (as the branch ships) | merged, ratio fix |
  |---|---|---|---|
  | E1: e 62 r 4 by Stone (toughness 110) | 0 m^3, 120 grazed | 983 voxels (~1.9 m^3) cut | 0 m^3 |
  | e 400 r 2 on soil (VoxFoundGate, Grass 54 / Dirt 45) | 8 m^3 (8 cubes, 88 debris) | F7.5's record: 68,758 voxels (~134 m^3), 318 bodies | 0 m^3 |
  The ratio fix restores main's threshold (below toughness: nothing) but undershoots above it: the lab's response
  curve is its own (a stone wall loosens nothing below E/T ~10 and 744 voxels at E/T 80), main's carving removes 8 m^3
  at E/T 7.4. Neither mapping reproduces main; a calibration curve is a design choice -- put to the owner.
- **Miss 5 resolution (owner deferred the choice: "how am I supposed to know which is better?" -- I took "calibrate to
  main", since "the world that worked still works" makes main's blasts the reference):** lab E/T = (energy /
  toughness)^p, applied in the DamageSystem override only (felling's release keeps calling the world break in lab units).
  p fitted on VoxFoundGate copies, energy 400 r 2 at 4 soil spots (scratchpad blast_fit.py, blast_fit_400_*.json):
  broken voxels (1/8 m) per spot -- p 1.5: 14 / 1.75: 323 / 2.0: 2,426 / 2.25: 2,913-7,122 (mean 4,790 = 9.4 m^3) /
  2.3: mean 5,855 / 2.35: 9,534 / 2.55: 17,343; main 8 m^3 (8 cubes) at every spot. **Shipped p = 2.25** (the default,
  verified with no knob: the same 5,617 / 3,507 / 7,122 / 2,913). Live after the fix: E1 by Stone 0 broken (main 0);
  felling (the branch's own d4g gate on a TavernTest copy) unchanged -- severed in 7 contact swings, crown 53,877 voxels
  released as one body through a 13 m window, exactly the branch's S4 record.
  **Recorded gaps, for the owner's acceptance:** (a) one exponent cannot match main across energies -- main is bounded
  by the blast radius, the lab's extent grows with E/T: energy 200: main 4 m^3 vs ~0.08 m^3; 800: main 8 m^3 vs ~140
  m^3 (blast_fit_200.json / blast_fit_800.json); bounding the fracture by main's crater radius is a design task, not a
  merge port. (b) Main's visible damage stages on a graze (E1: 120 grazed, 12 stage changes) have no switched-world
  counterpart (0 / 0) -- the lab's damage channel is not drawn as main's stages. Unit: VoxFoundBlastEnergy 4/4 (red 3
  -> green).
- The two merged-only rows re-run alone: `WorldReads.Cost` OK. `F55c` failed once alone (worst pass 3.39 ms vs <= 3.0;
  median 0.90, 0 mismatches), so an A/B was run, alternating builds (branch, merged, merged, branch), quiet machine:
  all four PASS; per-pass median 0.87-0.91 ms both, worst pass 2.56-2.68 ms both (random rotations), 0 mismatches.
  The merge does not move it; the guard (3.0 ms on the worst of 229 passes) is unchanged and is load-sensitive on
  both builds.
- **Step 3 verdict: PASS** - no row passes on main and fails merged, in either suite.

### Step 4 addendum: main's 58.6-58.12 on the merged build (2026-11-29, merge 133ff20f)
Main's own check `tools/water_world_debris_check.py` (58.6 follow-up: loose pieces belong to their world on every world
change), copied to the scratchpad with only its project root pointed at fresh COPIES of WaterBench_Small / _Dry
(scratchpad dbg_run.py, dbg_tool/; the original writes into the real projects). Prediction (before the run): A and B
pass; C control passes; "C their chunk regenerated: 0 left" FAILS by design (the switched world does not load a runtime
definition's world block: `chunks_generated` 0, the ground is unchanged, the 3 stay). Main passes all 8.

| check | main e24eed8e | merged 133ff20f |
|---|---|---|
| A dropped 3 / none in Dry / the same 3 back in Small | PASS / PASS / PASS (worst 0.0 m) | PASS / PASS / PASS (worst 0.0 m) |
| B none in the editor scene / the same 3 back | PASS / PASS (worst 0.0 m) | the tool's first read timed out (the engine's 5 s game-loop wait); with a retry (diagnostic copy only, the check unchanged) answered at 11 s: PASS / PASS (worst 0.0 m) |
| C dropped 3 / control: another chunk regenerated, the 3 stay | PASS / PASS (chunks_generated 1) | PASS / PASS (chunks_generated 0) |
| C their chunk regenerated: 0 left | PASS (chunks_generated 1) | **FAIL as predicted**: 3 left, chunks_generated 0 |

The C difference is the switched world's boot rule (F7.16), not a lost feature: no ground is replaced, so no piece is
inside replaced ground. It needs the owner's acceptance: a definition load at runtime does not regenerate the switched
world's terrain (the editor / API reload of a world block is a no-op for terrain).

**Miss 7 (found by B's timeout): a 7 s, 3-4 fps stall after RE-opening a project.** scratchpad switch_probe.py
(no debris, no tool): boot Small (copy), settle, open Dry, open Small again; fps once a second.
- merged: Dry open 58-101 fps throughout; Small RE-open: 48, 100, then **3, 4, 4, 4, 4, 3, 4** fps, then 109 and normal.
  load_state reports settled from the first slow second, so it is not the load. Frames 260-315 ms, all in Update outside every
  profiler scope (Water 6 ms, Debris 1 ms). The first boot of the same project has none; Dry (no water) has none.
- branch (feat/matsim-lab, without the merge): the same plateau (4 fps x 5 s after the Small re-open). **The merge does
  not cause it.**
- main: no plateau (re-open 29-85 fps, noisy).
- Located (scratchpad stall_probe.py: engine_timing + frame_pacing + the stream status once a second, merged build):
  1. CPU, not GPU: plateau frames 255-300 ms CPU, gpu_frame_ms 4-5.
  2. Prediction "the 30 boot-pending frames" was WRONG: profiler scopes added around `vfw->tick`'s steps (kept - they
     name the time that was unscoped: VoxFound / VF Bodies / VF LOD Refresh / VF Stream / VF Grass Refresh /
     VF Emissive / VF Boot, plus Jobs Finalize / Main Jobs) put 250-300 ms of each frame in **VF Stream**; the boot
     itself is one 734 ms frame.
  3. The stream status: a fresh Small boot has region chunks [0..6, 0, 0..0], stream off, 0 shifts. After Dry -> Small,
     a background shift is pending from the first frame and lands at 7.8 s as region [-2..1, 0..1, -3..0] - a 4x2x4
     box, Dry's streaming size. **Cause: a boot did not end the last world's streaming.** Dry (typed, streaming) turned
     the stream switch on; Small (DB-only, `stream: false`) never turns it off, so Dry's switch, its in-flight shift
     (sized and generated for Dry's box), its streamed-out cache and S14's focus generator (a copy of Dry's) survived
     into Small. The shift built one entering chunk per frame (~260 ms) and then swapped a 4x2x4 box over Small's region
     - so it was not only slow: the re-opened Small was a different world than the booted Small, with unbounded play
     bounds. The branch has the same code (the branch's own plateau above); main has no switched world.
  - Fix (`VoxFoundWorld::voxFoundBoot`): a boot starts a new world, so it first joins and drops any in-flight shift,
    turns the stream switch off, clears the stream cache and drops the focus generator - as `sceneSave` already did for
    a scene; a boot whose config streams turns it back on. The play bounds follow (the world switch reads the switch).
  - RED (before the fix, stall_merged4): Small re-open 4 fps x 5-6 s, job pending, region -> 4x2x4.
    GREEN (stall_green, same probe): Small re-open 102, 117, 104, 92, 90, 90, 88, 88, 73, 60 fps; region
    [0..6, 0, 0..0] = the fresh boot's; 0 shifts; no job after the boot. Dry still boots its streaming 4x2x4 box.
    Boot / stream / scene suites: unit 58 / 58, integration 17 / 17 pass.
  - Live gates re-run on the fix (scratchpad d4_gates_mg.ps1 -> gates_fix7.txt, 2026-11-29 ~09:20-10:00, project
    copies): battery G1 census diff {} / {} lost 0 apply 0.21 s, G2 12 / 12 placements on a surface 0 bad, G3 both
    ways found, G4 20 furnished 0 refused, create_refused 0 in all four; six projects x 2 modes all booted switched
    (stream on for the five generated, off for CharacterTestbed's DB world); D3-scenes: pond 7 chunks (world_db) ->
    dry 32 (generator) -> gold 512 placed -> pond (0 gold there) -> dry again 512 gold, frames d3s_pond / d3s_dry_again
    viewed; packaged TavernPkg produce exit 0, booted, 214 clusters, screenshot taken (its three logged errors are the
    pre-existing ones recorded under step 4). Unchanged from the pre-fix results.

## 6. Step 5 - performance, main vs merged (tools/perf_harness.py)

Method: a cross-build A/B cannot toggle in one engine, so each launch is one sample: a fresh engine on a fresh copy
of the project, settled (the harness's rule), at a FIXED pose (main's own boot camera on that project, read back once),
perf_harness.py `sample` taking 3 windows of 240 GPU frames (the launch's value = their median). Rows are tagged with
their build and pair index and judged by the harness's own `compare` (paired median + bootstrap 95 % CI, refused under 8
pairs). Noise floor FIRST: A/A, main vs main, 8 pairs per scene (launch-to-launch). Then A/B, main vs merged, ABBA
order, 8 pairs. Scenes: the six gate projects (CharacterTestbed, TavernTest, VillageChat, Emberwake, WorldForgeTest,
WaterBench_Coast). Driver: session scratchpad perf_ab.py.

Prediction (before the run): the merge does not change render cost relative to the BRANCH - main's 127 commits are
water (plus fb3bd833's GPU step). Relative to MAIN the foundation itself changes the scene (the 1/8 m world vs the
1/9 m chunk mesher); the branch's own record is "the world that worked still works" (perf gate memory), not equal
numbers. Expected: scenes within the noise floor or faster merged; any scene slower than the floor is named with its
cause, and needs the owner's acceptance before a GO.

### Step 5 RESULTS (2026-11-28 22:49 -> 11-29 03:22; quiet machine)
Every launch waited for, and found, no foreign engine, suite or game (0 pauses; 0 samples flagged contaminated). The
earlier attempt at 20:10 was discarded because another session's engine was on the GPU. Raw rows are in
docs/evidence/voxmerge_perf_{aa,ab0}_<scene>.jsonl (ab0 = this pre-fix A/B). GPU frame, median of 8 launches each, ms:

| scene | A/A noise (paired median, 95 % CI) | main | merged | merged - main (95 % CI) | verdict |
|---|---|---|---|---|---|
| CharacterTestbed | +0.010 [-0.165, +0.073] | 6.118 | 8.541 | **+2.409 [+2.336, +2.444]** | SLOWER than the floor |
| TavernTest | -0.091 [-0.188, -0.022] | 3.779 | 9.132 | **+5.342 [+5.207, +5.416]** | SLOWER than the floor |
| VillageChat | -0.067 [-0.156, +0.009] | 20.239 | 10.707 | -9.556 [-9.602, -9.485] | faster |
| Emberwake | +0.021 [-0.094, +0.138] | 12.412 | 9.832 | -2.621 [-2.725, -2.563] | faster |
| WorldForgeTest | +0.042 [-0.016, +0.205] | 16.741 | 9.968 | -6.764 [-6.834, -6.711] | faster |
| WaterBench_Coast | +0.018 [-0.144, +0.138] | 14.754 | 11.277 | -3.502 [-3.549, -3.308] | faster |

The prediction is WRONG for two scenes. Tier terms (docs/PerformanceTiers.md, 120 fps = 8.33 ms): CharacterTestbed
goes from 163 to 117 fps, and TavernTest from 265 to 110 fps. Both fall from above the 120 fps line to just below it.
The other four rise, and VillageChat and WorldForgeTest cross upward past the 60 fps line (from 49 / 60 to 93 / 100).
Where the time goes (per-scope medians, scratchpad perf_passes.py):
- CharacterTestbed +2.42: Scene Pass/Grass +2.45 (1.38 -> 3.83), Shadow Mid +0.49, VoxFound Preview +0.40, against
  Static Geometry -0.41 and GI -0.33.
- TavernTest +5.35: GI Probes +3.47 (1.40 -> 4.87), Shadow +1.14 (the VoxFound shadow casters, near + mid +0.57),
  VoxFound Sprigs +0.95, Grass +0.42, VoxFound Preview +0.27, against Foliage -0.50, Static Geometry -0.21 and
  Sky -0.18.
- The four faster scenes: main's Shadow Mid (VillageChat 9.2 ms, Emberwake 4.9 ms) and Foliage are mostly gone.
  The switched world's GI rises in every one of these scenes (+1.5 ms each).

Same-pose frames (scratchpad recheck/perfpose_sheet_{a,b}.png, recheck3.py; the harness poses, both builds):
CharacterTestbed, VillageChat, Emberwake, WorldForgeTest and WaterBench_Coast show the same content on both builds.
**TavernTest does not.** Main draws only its DB's 4 stored chunks (a bare 2 x 2 chunk island in a void). Merged boots
"generator + DB overlay" (step 6 table): the switched world generates the game.json world, which is flat with flora on
by default (main's loader has the same default), as a 4 x 2 x 4-chunk region around the camera. It then overlays the
4 stored chunks. So merged draws more ground plus its trees, and TavernTest's +5.3 ms is largely more world drawn,
not the same world drawn slower. That is a behaviour of the branch's F7.16 boot (a generator world streams around
the camera), not of the merge.

**Miss 6 (found by this step): the switched world's grass.** Both parts are on the branch since F7.29 (06553414);
the merge does not touch them.
- (a) View pass, no frustum cull. Main's chunk grass rode on the frustum-culled static-geometry list. The switched
  world's grass list (RenderCoordinator renderGrass, `if (m_hideWorld)`) is culled by distance only, so every grass
  chunk within the radius is drawn, including the ones behind the camera. That plausibly explains CharacterTestbed's
  +2.45 ms Grass on an identical frame.
- (b) Shadow pass, dead code. F2.8 (d10a896b) wrapped the near-cascade grass caster block in `!m_hideWorld` (an A/B
  hiding today's world). F7.29 then added the switched world's casters INSIDE that block, under `if (m_hideWorld)`,
  so they never run. The switched world's grass casts no shadow, while main's grass does.
- Prediction before the fix: (a) a pure cull helper; a unit test showing a grass chunk behind the camera is dropped
  goes red on today's rule (distance only), then green. Live, CharacterTestbed's Grass pass falls from 3.83 ms to
  main's range (about 1.4 ms) and the frame is unchanged; the blades out of view were never visible. (b) Live
  `POST /api/debug/shadow` shadow_grass_chunks is 0 before and > 0 after on CharacterTestbed. The near shadow cost
  stays small: main's whole Shadow Near on CharacterTestbed, grass casters included, is 0.030 ms, and merged's today
  is 0.028 ms.
- Is the merge the cause? Branch vs merged, same harness, 8 pairs ABBA (docs/evidence/voxmerge_perf_bm_*.jsonl): TavernTest
  merged - branch = -0.182 ms [-0.283, -0.156]; CharacterTestbed -0.165 ms [-0.181, -0.124]. The merged build is
  slightly FASTER than the branch on both. Both losses come from the branch's foundation, not the merge. (My unit-test
  compile overlapped TavernTest pair 2; its values match the other pairs.)
- RESULT (6a + 6b): new engine/include/graphics/VoxFoundGrassCull.h, voxFoundGrassChunkInView (distance + camera
  frustum on the chunk box raised by the 2 m blade reach), used by renderGrass; the `!m_hideWorld` guard is dropped
  from the near grass caster block. Unit VoxFoundGrassCull 6 tests: with the helper on today's rule (distance only),
  exactly ChunkBehindTheCameraIsNotDrawn failed and the control passed (red). With the frustum test, 6/6 pass
  (green). Live, CharacterTestbed copy at the harness pose (scratchpad live_grass.py, one launch each):

  | | branch (unfixed) | merged (fixed) | main (A/B median) |
  |---|---|---|---|
  | Scene Pass/Grass ms | 3.868 | 1.273 | 1.377 |
  | shadow_grass_chunks | 0 | 17 | (casts) |
  | Shadow Near ms | 0.028 | 0.032 | 0.030 |
  | GPU frame ms | 8.684 | 6.486 | 6.118 |
  | grass instances | 63,359 | 63,359 | |

  Frames (scratchpad recheck/grass_fix_sheet.png: main | branch | fixed, the 3D view): same field, same tree shadow.
  Pixel diff on the view (>24/255): fixed vs unfixed 2.3-3.4 %, within the control (two unfixed launches, 3.8 %);
  the blades move in the wind. The blades culled were out of view, as predicted. The A/B is re-run for all six
  scenes on the fixed build (below).

### Step 5 RESULTS on the fixed build (2026-11-29 04:12 -> 06:11; merged = 2fedbc4f)
Same method, same poses, same A/A floor, 8 pairs ABBA per scene. Every launch found no foreign engine, suite or game
(0 rows flagged contaminated); nothing else of mine ran during it. Raw rows: docs/evidence/voxmerge_perf_ab_<scene>.jsonl.
Prediction (before the run): CharacterTestbed falls inside the floor (the live check gave 6.49 vs 6.12 ms on one
launch); TavernTest keeps most of its +5.3 ms (its grass was not the cause); the four faster scenes stay faster.

| scene | A/A noise | main | merged | merged - main (95 % CI) | fps main -> merged | verdict |
|---|---|---|---|---|---|---|
| CharacterTestbed | +0.010 [-0.165, +0.073] | 6.133 | 6.085 | -0.041 [-0.154, +0.261] | 163 -> 164 | **within the floor** |
| TavernTest | -0.091 [-0.188, -0.022] | 3.893 | 8.703 | **+4.823 [+4.700, +4.943]** | 257 -> 115 | SLOWER: content differs (below) |
| VillageChat | -0.067 [-0.156, +0.009] | 20.302 | 10.156 | -10.126 [-10.351, -10.046] | 49 -> 98 | faster |
| Emberwake | +0.021 [-0.094, +0.138] | 12.338 | 9.043 | -3.255 [-3.420, -3.095] | 81 -> 111 | faster |
| WorldForgeTest | +0.042 [-0.016, +0.205] | 16.720 | 9.045 | -7.685 [-7.800, -7.580] | 60 -> 111 | faster |
| WaterBench_Coast | +0.018 [-0.144, +0.138] | 14.749 | 10.504 | -4.262 [-4.362, -4.127] | 68 -> 95 | faster |

The prediction held. Per scope (perf_passes.py): CharacterTestbed's Grass is now 1.204 ms vs main's 1.369 ms, and its
remaining differences cancel (Shadow Mid +0.49, VoxFound Preview +0.40 against Static Geometry -0.41, GI -0.33).
TavernTest's +4.81 ms is GI Probes +3.49 (1.43 -> 4.92), Shadow +1.14 (Shadow Mid +0.88, VoxFound casters near +
mid +0.57) and VoxFound Sprigs +0.95, against Foliage -0.51 and Static Geometry -0.21. Its grass does not appear: the
fix took nothing from it. Every faster scene loses most of main's Shadow Mid (VillageChat -8.6, WorldForgeTest -8.5,
WaterBench_Coast -6.8, Emberwake -4.7 ms); the switched world's GI costs +1.5 ms in each.

**The one remaining loss above the floor is TavernTest, +4.82 ms (257 -> 115 fps, just under the 120 fps line).** The
recorded reason: the scene is not the same scene. Main draws only the DB's 4 stored chunks in a void. Merged boots
"generator + DB overlay" and draws the game.json's flat flora world around the camera, plus the 4 stored chunks
(contact sheet recheck/perfpose_sheet_a.png). The cost is more world drawn (more GI-traced occupancy, more shadow
casters, its sprigs). This is the branch's F7.16 boot rule, not the merge (branch vs merged -0.182 ms). It needs the
owner's acceptance; otherwise the fix is a boot rule that shows only the stored chunks when a DB exists, which would
change what the other "generator + DB overlay" projects boot (VillageChat and WorldForgeTest, step 6 table). **Step 5: PASS on five of six scenes; TavernTest is conditional on that
acceptance.**

## 7. Step 6 - saves

Claim (unchanged): a world made by main opens in the merged build (PXB2 chunks are read by convertPxb2; V1 rows
migrate through the v1 migration); its edits save and reopen in the merged build. NOT claimed: a world saved by the
merged build reopening in main's build.
Prediction: for each copied user DB (TavernTest, VillageChat, Emberwake, WorldForgeTest, WaterBench_Creek): opens
switched, a placed 1 m Gold block and a removal survive save + reopen exactly; the DB's tables before and after are
listed (what is added / rewritten); stored water spans, the hydrology bake row (main 51.17), the recipe and placed
objects survive. Main's build on the merged-saved copy: observed and reported, not asserted.

### Step 6 RESULTS (scratchpad save_mg.py, save_mg_<project>.json, water_keep.py; fresh copies, merged then main)
WaterBench_Creek was swapped for WaterBench_Small (a stored 24 m^3 pond): the owner's other session had Creek open
(a copy of a live DB is torn); the other session was not touched. Edit = a 1 m Gold cube at surface + 1 and a 1 m dig,
through the API, then save_world, then a fresh engine on the saved copy.

| Project (DB made by main) | merged: boot | edit census | reopen in merged | main on its control copy | main on the merged-saved copy |
|---|---|---|---|---|---|
| TavernTest | generator + DB overlay | Gold +512, Grass -512 | Gold there, dig empty -- census = edit census ({} diff) | no Gold (control) | no Gold, dig cube back (edits not visible to main) |
| VillageChat (v1 rows DB) | generator + DB overlay | Gold +512, Default -512 | exact ({} diff) | no Gold | no Gold, dig back; the world (migrated rows) still loads |
| Emberwake | generator | Gold +512, Grass -256 | exact | no Gold | no Gold, dig back |
| WorldForgeTest | generator + DB overlay | Gold +512, Grass -438 | exact | no Gold | no Gold, dig back |
| WaterBench_Small (stored pond) | world_db (7 PXB2 chunks) | Gold +512, Stone -512 | exact | no Gold | no Gold, dig back |

**What migrates / what the merged save writes** (sqlite tables, rows before -> after the merged save):
- Every project: `voxfound_chunk_blobs` (new table, magic 'PXF3') gains one row per edited chunk (1-10) -- the
  switched world's edits live ONLY here; `world_meta` gains the switched world's keys (`voxfound_spans`,
  `voxfound_structures`) plus main's water / location keys (`water_bodies`, `water_slept`, `locations`; VillageChat also
  `recipe`, first persisted); `placed_objects` writes its registry row (`[]` where empty).
- main's `chunk_blobs` (PXB2) are NOT rewritten: WaterBench_Small 7 -> 7, same magic, byte for byte.
- VillageChat was a v1 world (69,637 `cubes` + 15 `subcubes` rows): the merged build's v1 migration rewrote them as 4
  PXB2 `chunk_blobs` (cubes / subcubes rows -> 0) and kept the original as `worlds/default.db.v1.bak`. Main's build
  reads the migrated world (its terrain loads; main has the same v1 -> PXB2 path).
- Stored water: the pond's 24.000004 m^3 is in the record after the merged save, reopened in the merged build AND in
  main's build (water_keep.py) -- the spans stay in main's PXB2 blobs; edited spans go to `voxfound_spans`.
**Claims, as measured:** a main-made world opens, edits, saves and reopens exactly in the merged build (5/5). A
merged-saved world opened in MAIN shows main's world without the merged edits (they are in the table main does not
read) -- consistent with the claim made: backward compatibility of merged saves into main is NOT claimed, and main does
not lose or corrupt anything (its own rows are untouched). Step 6: PASS.

## 8. Step 7 - merge-readiness verdict (2026-11-29; rehearsal head 98d45017 = branch + main 52a3db4d)

| Gate | Result | Evidence |
|---|---|---|
| 1 Inventory, MatSim, rollback | PASS | section 1 (MatSim rides along, owner); section 2 (tag `pre-voxfound-merge` at 42ba8dfb, moved to main's head before the merge) |
| 2 Rehearsal | PASS | sections 3, 3a, 3b: 13 + 3 + 0 conflicts resolved on the switched world; every Chunk-store reader in main's 136 commits ported (3b items 1-10) or not ported with a measured reason (`debrisAfterDefinitionLoad`); no main feature deleted except the old CA water main deleted itself |
| 3 Suites | PASS | section 4: no row passes on main and fails merged (unit 4,476 / integration 265, final run on 133ff20f vs main e24eed8e); integration fails only WaterCore's two known rows on both; 0 tests main added were dropped |
| 4 Live gates | PASS, with two items for acceptance | section 5: G1-G4, six projects, D3-scenes, package + smoke, every project under PhyxelProjects booted switched (create_refused 0, frames); water: pond fills, blast moves it, lake wakes, record survives a scene switch; main's 58.6 debris check 7/8 (leg C by design); re-run after miss 7's fix |
| 5 Performance | PASS on 5 of 6 scenes; TavernTest for acceptance | section 6: A/A floor first, ABBA 8 pairs; four scenes 3-10 ms faster, CharacterTestbed within the floor, TavernTest +4.82 ms (more world drawn) |
| 6 Saves | PASS | section 7: 5/5 main-made worlds open, edit, save, reopen exactly; what migrates listed; merged-to-main compatibility not claimed |

**Misses found and how each ended** (all are branch behaviour the merge exposed; none was caused by main's commits):
DenseForestPerf flora object (fixed); 2 DB-only projects not booted (fixed); 3 stored water missing from the record
(fixed); 4 blasts never reached the water (fixed); 5 blast strength (calibrated to main, p = 2.25; gaps below);
6 the switched world's grass culling and shadow (fixed); 7 the re-open stall / old world swapped in (fixed, e988e22d).

**Not met as main measures it - the owner's acceptance needed before a GO:**
1. Blast extent across energies: one exponent matches main at energy 400 only (200: main 4 m^3 vs ~0.08; 800: main
   8 m^3 vs ~140). Bounding the fracture by main's crater radius is design work.
2. Graze damage stages: main shows stage changes on a graze (12 in E1); the switched world draws none.
3. `WaterCouplingTest.BlastBesideThePond` passes merged because the branch re-derived its bar 0.27 -> 0.22 (S13,
   as WaterCore.md prescribes for that row); main fails it at 0.221.
4. `VoxFoundBridge8` fails merged (main's own bridge row fails with the same cause: its hydrology leaves seed 424242
   with no bridge).
5. TavernTest +4.82 ms (257 -> 115 fps): the switched boot draws the definition's generated world around the stored
   chunks, main draws the 4 chunks in a void.
6. A runtime definition load does not regenerate the switched world's terrain (main's 58.6 leg C: pieces stay on
   unchanged ground).
7. `VoxFoundBodyRest.F55cRegionEdit` (branch-only) is a wall-clock guard with ~10 % headroom alone; it failed 1 of 6
   alone runs on a single 17 ms stall, and under the full suite. Not loosened.

**Verdict: GO, conditional on the owner accepting items 1-7.** Every gate passes; nothing passes on main and fails
merged; no main feature is lost without a recorded cause. Without that acceptance it is NO-GO, and main is not touched.
On GO: move the tag to main's head (52a3db4d unless main moves again, in which case merge and recheck first), bring the
rehearsal commits onto feat/matsim-lab and push it, merge into main with `--no-ff`, push, and keep the tag.

**Owner decision (2026-11-29): items 1-7 accepted - GO.** Tag moved to 52a3db4d and pushed; feat/matsim-lab
fast-forwarded to the rehearsal and pushed; main merged with `--no-ff` (the merge commit is the rollback's `<merge-commit>`).
