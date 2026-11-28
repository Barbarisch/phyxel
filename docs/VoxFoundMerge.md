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

- Tag `pre-voxfound-merge` = main's head before the merge: `42ba8dfb` (pushed). If main moves before the merge,
  the tag is moved to the new head and this line updated.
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
