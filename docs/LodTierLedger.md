# LOD Tier Ledger — every distance-tiered system, in one place

> **Status: LIVING DOCUMENT — created 2026-08-05.** Update this table whenever a tier's levels,
> thresholds, transition, or invalidation path changes. `ContinuousLodPlan.md` §0.3 recorded the
> recurring failure this doc exists to stop: nobody could state how many LOD/distance systems the
> engine has (counts of "four", "nine", "ten" were all undercounts). The answer is maintained
> here, or it is wrong.
>
> Companion docs: [`WorldRenderV2Plan.md`](WorldRenderV2Plan.md) (the active north star),
> [`ContinuousLodPlan.md`](ContinuousLodPlan.md) (C-series architecture),
> [`NearShadowCascade.md`](NearShadowCascade.md) (shadow cascades).
> Observability: `GET /api/debug/lod_report` + `POST /api/debug/lod_probe` +
> `tools/lod_ladder_probe.py` (Phase 0.5 of the 2026-08-05 campaign) measure where each tier is
> actually active at runtime — cite measured switch distances, not header defaults.

## The tiers (code-verified 2026-08-05)

There is no single LOD ladder. There are **8 independent distance-tiered render systems** plus
non-render distance systems (streaming residency, sim LOD) listed below the line.

| # | System | Code | Levels | Distance thresholds (defaults) | Transition | Invalidation / handoff path | Default |
|---|---|---|---|---|---|---|---|
| 1 | Chunk fine mesh (greedy-merged) | `ChunkRenderManager` (`s_fineGreedyMerge`) | 1 (L0) | residency: `ChunkManager::loadDistance` 256 / `unloadDistance` 352 | — | chunk eviction | ON |
| 2 | Distance-driven resident-chunk LOD (C5) | `RenderCoordinator::updateChunkLod`, `LodService::levelForDistance` | 4 (cells 1/2/4/8 cubes; ladder to 5, capped by `s_lodMaxLevel=3` for the fattening defect) | window ~136–352 u (`s_lodTargetPixels=8`) | **POP** (full remesh, 1-level hysteresis) | per-frame re-select, 2 chunks/frame budget | **OFF** (grass conflict + unmeasurable win) |
| 3 | Far-LOD chunk tier (C3.3 — saved chunks/structures past residency) | `RenderCoordinator::updateFarLodChunks/drawFarLodChunks`, `LodPyramidService` | 5 | to `RenderCoordinator::chunkInclusionDistance` 2000 | **POP (still — the last un-dithered transition).** Deferred 2026-08-06: needs push-constant fade plumbing through the main chunk pipeline AND a saved-chunk world to verify on (inactive in the current test worlds) | robust: any entry with a resident chunk dropped per frame. ⚠️ pyramid refreshed only on save; `invalidate()` has no production caller | ON |
| 4 | Far terrain heightmap tiles | `FarTerrainManager/Mesher/RenderPipeline` | 4 rings, steps {2,4,8,16} (tile 128/256/512/1024 u) | bands 0-512-1024-2048-4096 × viewScale | depth-arbitrated underlay (0.5 u below-surface bias); no fog fade beyond the aerial haze. **2026-12-03 (WaterCore 65.4):** the near rings (step 2 / 4) are also bounded by the 1/8 m CONTINUOUS ground (ContinuousGround.h, the lowest metre-centre ground of the footprint grown 1 m, as its solid top) - the whole-cube bound stood up to 0.625 m above it at steps and showed through (the Coast shore's wedges); pinned by `FarTerrainMesherTest.NearRingCellsStayUnderTheEighthMetreGround`. **Reach (2026-09-23):** configures only from the streaming generator - shipped fixed-region scenes never had it until streaming became the default (Ravenmere G-166/G-177); a `streaming:false` scene still has no tier 4 | wanted-set refresh after 64 u camera travel, on viewScale change, **and on maxDistance change (fixed 2026-08-05, live-verified 62→39→62 resident with a stationary camera)**; `terrainHidden` also re-checked every 15 frames while stationary (`recheckTerrainHidden`) so meshed chunks stop being papered over | ON |
| 5 | Far-tree instanced LOD meshes | `TreeLodRenderPipeline`, `TreeLodMeshRegistry`, `TemplateLodChain::treeConfig` | 6 (cells {4,6,9,13,18,27} micros). **forge-v2 (TreeSystemPlan 2d.2, 2026-12-03): one mesh set per (species, bucket)** -- buckets young / mid / mature / old / dead-bare (`FarFloraBuckets.h`), built off-thread from the plant model (`buildFloraBucketMeshes`: representative individual resampled to the micro grid, NORMALIZED to unit height + crown); runs keyed (species, bucket) (`FarTreeInstance::bucket`, `TreeSpeciesRange::bucket`); `baseHeight < 0` makes `far_tree_mesh.vert` + `_shadow.vert` scale each instance by its own height / canopyR. Silhouette IoU vs the near stamp (20 trees, level 1): 0.680 vs 0.206 for the old unscaled family template; pool-v1 baseline 0.829 (`FarFloraMesh.*`). Succulent stems are trunk-rescued by the chain (were cut to ~45 %). **Invalidation on a flora-state change (phase 4, 2026-12-04):** every resident far tile keeps its GENERATED flora plan (`FarTileMesh::floraPlan`, G- and record-independent); when the near field's APPLIED G / records move (`VoxFoundWorld` -> `FarTerrainManager::setFloraState`), each re-plans its TREES ALONE on the worker (`FarTerrainMesher::rebuildTrees`: instance sizes / buckets at the new life state + the records' placed plants; no terrain, no water) and swaps its tree buffer (frame-deferred retire); a tile built before the change re-plans when it lands (epoch). Re-plan == a tile built from scratch at the new state (`FarFloraRefresh.ResidentTilesReplanTheirTreesAtTheNewFloraState`; red with the hand-off cut). Before phase 4 the far tier's generator never received G / records (far trees stayed at G = 0, felled trees stood). | **PER-INSTANCE** (2026-08-05): `kTreeMeshLevelDist` {360,560,820,1150}; a tile straddling a boundary draws both bracketing levels and each instance dithers to exactly one (`levelBand` complementary partition, ±25 u crossfade) — boundaries cross one TREE at a time, never one tile | 4×4 Bayer dither; fade band `loadDistance→min(load+90, unload−6)` | residency-gated `tileHandoffMinFade` with 3 escapes (distance early-out, `terrainHidden` bypass, out-of-band quadrants don't vote) + residency hold per INSTANCE via the same `FarTreeResidencyMask` (2026-09-23, G-178) | ON **Phase 6 (2026-12-08): forge-v2 plants only** -- the pool-v1 template-sized far path (bucket 0 fed from the old templates) gets no plants any more; the far tier draws each plant at its own forge-v2 size (bucket 1..5). |
| 6 | Far-tree impostor cards | `FarTreeRenderPipeline` | 1 | 1600 → fade out 1850–2050 | dither | same near-gate; horizon fade distance-driven. **forge-v2 flora (TreeSystemPlan 2d.1, 2026-12-03):** each card carries ITS plant's height / crown at its life state (`farFloraSize`: species envelope at the stamp's life state, decay snaps the top; dead ≥ decay 2 → bare class 3; gone / unborn / under `kFarFloraMinHeightM` 2 m → no instance; non-tree forms none) instead of the per-template-family constant (`FarFloraSize.FarInstancesCarryEachPlantsOwnSizeAndLifeState`: height err median 6.4 % / p90 13.6 %, was 69 % / 78 %); forge species → rows by `farRowForFloraSpecies` (6 rows appended). Tier 5 meshes: the per-(species, bucket) library since 2d.2 (row 5). **Residency hold per CARD since 2026-09-23** (`FarTreeResidencyMask`, 22×22 chunk-column bits in the push constants; a card over a column with uploaded faces dissolves by distance, over an unrendered column stays solid; the per-tile quadrant readiness is the out-of-grid fallback) - Ravenmere G-178 | ON |
| 7 | Structure LOD proxies | `RenderCoordinator::tickStructureLod`, `TemplateLodChain::structureConfig` | **6** (cells {3,6,9,13,18,27} micros, L0 selected — densified 2026-08-05) | `kStructureLevelDist` {360,500,700,900,1200}, cull 1600 | dither + residency gate (`structureGateProbe`, test-pinned) | **FIXED 2026-08-05**: gate got the 3 tree escapes (`StructureLodGateTest` red→green — out-of-band columns don't vote, votes==0 releases, full-Y-span probe); `setStructureLodTargets` reconciles (removed structures retire via graveyard; live-verified: build→proxy→remove→gone). `solid_proxies_in_band` on `lod_report` is the regression detector. **2026-09-26 COST FIX:** a proxy's MAIN-VIEW draw is skipped when the shader would discard every fragment (`minFade` 0 and instance base < `fadeNear0` − 1 u; `s_structureLodSkipInvisible`, default ON). A city at street level drew ALL its proxies at L0 only to discard them: C-100 (104 buildings) street 75.8 → 49.8 ms GPU, overview 59.7 → 43.1 ms; frozen pixel gate identical at street/outside, ≤ 3/255 (= control) at overview (PerfProgram §16.12). Far-cascade casters unchanged. Knobs: `POST /api/debug/far_terrain {"structures", "structures_skip_invisible"}`; `lod_report.structures.skipped_invisible_last_frame` | ON |
| 8a | Grass blades | `GrassRenderPipeline` | continuous | radius 224, density `1/(1+140u²)`, floor 1/18 | continuous thin-out + height fade | per-frame | ON |
| 8b | Foliage leaf cards | `FoliageRenderPipeline` | 1 | radius 512 + 27.8 | **Bayer-dither dissolve over the last 10% of radius (2026-08-06** — was a hard whole-chunk pop; evidence: `docs/evidence/foliage_radius_dither_fade.png`) | per-frame | ON |
| 8c | Characters | `LodService::characterLodLevel` | 3 (full / lod1 35 u / lod2 80 u) + cull 400 u | world-unit, viewScale-corrected | pop | per-frame | ON |
| 8d | Kinematic objects (items/furniture/doors) | `RenderCoordinator::buildKinematicVisibility` + `KinematicCulling.h` | 1 + cull (camera frustum + 128 u main; light frustum, no distance cap, shadow) | bounding sphere cached at `add()` | pop (cull only — no LOD levels yet) | per-frame | ON (2026-08-07 — previously the ONLY unculled geometry class; drawn in up to 4 passes unconditionally) |
| 9 | Water: record tiles + far skin (WaterCore 51.4 S3) | `WaterCoreManager::refreshRecordTiles` (8 m tiles, the pond surface) + `WaterSkin` (`skinFields()`) | record tiles (1/9 m surface) to `s_locality.drawM`; skin: clipmap levels of cells 4 (or 8) x 2^k m, N=64 per side, as many as reach `far_m` | drawM 48 m; skin far_m = the far terrain's reach (maxDistance x viewScale; 1024 m with no far terrain - W6.1, WaterCore 55.1), gen_m 1024 m | record/volume->skin: exact complement (51.7: the skin masks the sub-cells a live volume DRAWS - not its recorded tiles; 51.5: the skin masks the record tiles that DRAW - built ones; a pending tile stays the skin's - no overlap, no hole in motion; corners meet the record's level); skin level->level: the shore by 4 x 4 sub-cells (51.6) - a step swaps a cell/4 shore for a cell/2 one: ~1,000 px over a 35 s flight, worst frame 64 px (fade hook not built; the owner judges) | skin summaries per chunk column: span revision (a write by the core re-reads only the chunk columns it touched - the record tiles' 29 S4 rule, WaterCore 56.3; any other writer: all), residency stamp (32.4), a budget per call nearest first; a never-loaded column SAMPLED first (one generator column per 4 m cell against the bake, 55.1), the generator's flood replacing it within gen_m (never the reverse); fields only when view/summaries/volumes moved | record tiles ON; **skin ON, SIGNED OFF** (owner 2026-11-11: on by default, the sub-cell shore, no fade for the level steps - WaterCore 51.7c) |
| 9b | Water: the sea's swell DRAWN on the record tiles (WaterCore 55.5, W6.2b) | `water_surface.vert` (`seaDrawnOffsetG`), `SeaDraw.h`, `WaterCoreManager::seaDepthGridFor` | 1 (vertical displacement of the record's 1/9 m sea vertices; the skin beyond is flat) | `water_sea_draw` reach_m 48 (clamped to the record tiles' drawM), fade_m 8 | smooth fade to 0 over [reach - fade, reach] by horizontal distance (a world distance; never a chunk count) | none: a pure function of world position, the record (D, read with a 2-voxel halo across tile edges) and the clock | ON (`SeaSwellIsDrawnByDefault`), not signed off |

**Voxel-foundation block pyramid (2026-11-13, `docs/VoxelFoundationPlan.md` F2.13) — NOT a tier yet.** The 1/8 m
store's LOD pyramid (`VoxFound::LodGrid`, levels 1/8 → 1 m, half-solid rule, surface material, chunk-independent) is
built for the debug region preview only (`voxfound_preview {"lod_levels":3}` builds, `{"lod_draw":k}` draws one level
for the whole region). F2.14 added selection by size on screen with a dithered cross-fade, preview only
(`{"lod_auto":true,"lod_px":P}`, default OFF): per fragment, L = log2(d) + log2(8P/f), Bayer band 1/2 level, keep-slack
1/4 level (both levels draw where they meet; gates 0 holes / 0 fattening); level 1 starts at f/(4P) (272 m at P=1,
34 m at P=8, f = 1086 px). Coarse face casters (F2.14b, `{"lod_casters":true}`, default OFF) run the same test one
level behind the main view (kLodCasterLag = 1) floored at the cascade texel; they save 1.2-2.4 ms only from above at
P=8 and cost elsewhere. Occlusion uses level 0. Sprig → coarse leaf mass handoff (F2.14c, build
`lod_sprig_level`, default OFF): sprigs dither out by the same test through foliage.frag's vFade; no holes, but the
mass (the leaf card texture on solid faces, like tier 2's) looks wrong, and it saves ≤ 0.7 ms. Levels 2/4/8/16 m
(F2.14d, `{"lod_levels":7}`, runtime cap `{"lod_max":n}`) come from a region pyramid built from each chunk's exact
1 m level; outside the region is air (the residency edge, where the half-solid silhouette shifts ≤ P/2 px); 32 m and
above need a flags re-layout. No grass on the preview. Still not a tier and it
touches none of the 8 tiers above; it gets a row when it ships ON with coarse casters (candidate knob P=4 / P=8),
meant to replace tier 2 (§3.5a point 3).

**No far tier exists for:** kinematic voxel LOD (water: see row 9 - the skin ships ON)
(8d is cull-only — no face coarsening at distance), GPU debris, VFX.
**WorldForge BRIDGE DECKS render in the far-terrain tiles since 2026-11-28 (WorldForgeV2Plan M7-I2,
`docs/evidence/worldforge_v2/m3c_chains/pm_chain712.txt`; decision D95 PROPOSED, not ruled):** tier 4 gains one
extra TOP quad per cell whose centre lies within a span's half width + half a cell of its deck line, at the deck's
TRUE height (`deckY + 1`, never floored to the ring's step) in the deck's material. Deck only - no pier, no rail,
no water under it. **Cube-as-atomic for far content:** a far proxy of built or planned geometry (a deck, later a
building's massing) sits on whole-cube planes at its true level; only TERRAIN is quantized to the ring's step.
Headless only so far (`FarTerrainMesherTest.RoadAndBridgeDrawn`): the deck is the first tile geometry ABOVE the
sampled surface and its depth arbitration against a resident real deck is unverified in the engine (plan O63);
at step 16 the deck is drawn 16 u cells wide for a narrower bridge - the same widening roads already take.

**Tier 4 carries building MASSING (WorldForgeV2Plan M7-I4 / I6; wired 2026-11-29,
`docs/evidence/worldforge_v2/m3c_chains/pm_chain771.txt`) - WIRED; SEEN ONCE, ONLY WITH THE FAR-CHUNK TIER OFF (L4 run 32):**
`FarTerrainMesher::setMassingBoxes` takes axis-aligned boxes in whole cubes; a tile draws the part of each inside
it (a top, and a wall on every side of the box that lies inside the tile) into its own section
(`FarTileMesh::massVertices`), at the box's true levels - cube-as-atomic, never the ring's step. The editor's 1 s
poll hands `WorldForgeMassing::boxesFor(ledger)` (BUILT lots only, top = the built extent) to
`FarTerrainManager::setMassingBoxes` when the ledger text changes; the manager uploads the section in its own
buffers and `RenderCoordinator` draws it BY DISTANCE ONLY - when the tile's farthest corner is at least
`massingFromDist` (1600 u = tier 7's band end; debug `{"massing_from": d}`, `{"massing": false}` on
`/api/debug/far_terrain`) from the camera. No dither, no residency gate; a tile straddling 1600 u overlaps tier 7.
L4 run 32 is the first frame of a box - and only with the FAR-CHUNK tier (C3.3, `updateFarLodChunks`, on by
default) switched off: that tier already draws a saved, unloaded town from ~350 u outwards, as a LATTICE (its
fattening rule), and the boxes stand inside it. The two tiers conflict over a built town; neither is right there
today (plan O71 / D96).

**Far-chunk tier and the eviction cache - the level-0 volume's sub-voxel cells, changed 2026-11-29 (later the same day;
`docs/evidence/worldforge_v2/m3c_chains/pm_chain836.txt`):** `LodChunkMesh::volumeFromChunk` put a subcube at its 0..2 slot
inside its parent cube and a microcube at its parent's WORLD position, where it needed the parent cube's cell in the chunk.
Every subcube of a chunk was piled into the chunk's corner cells and every microcube of a chunk away from the world's origin
was dropped - a chunk's coarse look depended on which chunk it was. Both now use parent position minus the chunk's origin
(as `ChunkBlobCodec` does). Unit level only (red then green on the level-0 cells with negative origins and edge cells; the stored path and the eviction cache by the level-1 faces' CELLS, red then green at pm_chain842.txt; levels 2 and 3 by count); NOT seen in the
engine. STALE DATA: coarse levels already stored in a world (`chunk_lod_blobs`) were built by the old rule and stay so until
their chunk is saved again - there is no version that retires them. The any-child fattening (M2) and refine-only are unchanged.

**Far-chunk tier (C3.3, `RenderCoordinator::updateFarLodChunks`) - changed 2026-11-29
(`docs/evidence/worldforge_v2/m3c_chains/pm_chain776.txt`):** the level it picks is now capped at `s_lodMaxLevel`
(it used the ladder's 5, past the cap that exists because of the fattening defect), and an entry coarser than its
distance now asks for is dropped and rebuilt (REFINE only; never coarsened on retreat). Before, the level was
chosen once when the chunk was first seen. L4 run 33: 42 chunks, 5,832 instances at 1750 u -> 21,296 at 300 u.
The lattice is finer and still a lattice; the cost of the finer entries is not measured; a rebuilt entry's buffer
is freed at once (as it already was when a chunk became resident).
REPAIRED the same day (`pm_chain778.txt`, after an audit): refinement is ATOMIC - the coarser entry stays drawn until
the finer one is built, the replaced entry is destroyed 4 frames later, a finer level that will not load is not
asked for again. Measured at one pose (L4 run 34b, 42 chunks / 21,296 instances, n = 12 per arm): GPU frame
34.53 ms with the tier on, 34.54 off, 35.06 on again - WITHDRAWN as "no cost" (`pm_chain783.txt`): the measure was
never shown able to see the tier (no positive control; a GPU-bound 34 ms frame; fps hitches the GPU time does not
show). The tier's cost at that instance count is NOT established. The massing section also goes into the
far SHADOW pass (it shares the far tiles' draw list).
A change of the box list rebuilds only the tiles a changed box touches, in place (`setMassingBoxes`, `m_massRebuild`;
`pm_chain780.txt`, L4 run 36: -120 triangles for four boxes off, 236 tiles resident before and after).
`setTreeExclusions` still retires every tile.

**WorldForge roads DO render in the far-terrain tiles (corrected 2026-08-18 — the
2026-08-16 "no far tier for roads" entry here was WRONG):** tile columns sample
`sampleSurface`, which stamps road material, and the mesher's private generator copy
carries the baked plan — P-DERIVED holds with zero far-terrain code (pinned by
`FarTerrainMesherTest.RoadsShowInFarTiles`, steps 2 and 4; live-corroborated from an
elevated camera). The coarse-ring thinning residual was RESOLVED same day: the mesher
tests each far column's cell centre against roadAt widened by step/2, so the ribbon is
continuous at every ring (the RoadsShowInFarTiles continuity assertion pins ≥ 0.8× the
centerline arc length in road columns per step, 2 through 16).

### Non-render distance systems (for completeness — do not confuse with render LOD)

| System | Values | Where |
|---|---|---|
| Chunk streaming residency | load 256 / unload 352 | `ChunkManager.h` |
| Character update LOD | >120 u = 6 Hz, >220 u = 2 Hz | `AnimatedVoxelCharacter` |
| NPC update gate | `fullCharacterTicks` | `NPCManager` |
| Occlusion BFS bound | 512 (cost bound, not a fade) | `RenderCoordinator::applyOcclusionCulling` |
| Shadow reach | **3 cascades (2026-08-06)**: near 40 u (blade-resolving) / mid 420 u (multidraw) / far 1600 u (LOD band casts+receives, cadence 4) — `docs/NearShadowCascade.md` | `RenderCoordinator` |
| Water sim region | player-following CA | `WaterManager` |

### The render-distance config trap (still true)

Only **`Application::maxChunkRenderDistance`** (4096) governs the editor — it feeds the culling
radius (post reverse-Z it is no longer the far plane, but it still bounds what draws).
`EngineConfig` / `WorldInitializer` / `GameSettings` copies are inert. game.json
`world.renderDistance` overrides. See `Application.h` comment block at the declaration.

### Shadow casters of the 1/8 m world's canopies (2026-12-02) — not a distance tier

Leaf cards never cast. Each sprig's leaf CELL casts as a solid light-facing disc of radius `cardSize`, inset `cardSize`
(`voxfound_leafcell_shadow.vert`), the SAME shape in the near (40 u) and mid (420 u) cascades; far cascade = nothing
(unchanged). So nothing switches at the 40 u near boundary: inside it the same silhouette is sampled from the near map at
0.0195 u a texel instead of 0.1125 u, through the near map's own 12 % border fade. Captures at 33 u and 45 u from one bush
show the same shadow outline before and after the change (shadow-only view, 2.1 % / 3.0 % of pixels differ in shadow
state); a camera walked across the boundary has NOT been measured for a pop. Chunks stay invisible: both passes draw the
same per-chunk sprig ranges, culled by the fitted sphere + the cascade's caster margin (48 u near / 160 u mid), which
bounds cost only. Numbers and cost: `LightingPipeline.md` §9, 2026-12-02.

## Standing rules for touching any tier

1. **Fades are dither discards, never geometry scaling** (user-settled; tiers 5/6/7).
2. **Fade-out must be residency-gated, never distance-only** — streaming is async; distance-only
   fades produce "nothing there" gaps (tier 5's three escapes are the reference implementation).
3. **A proxy's fade gate must be able to reach 0** — every veto condition needs an escape for
   out-of-band/unknowable probes, or the proxy pins solid (tier 7's 2026-08-05 bug).
4. **Correspondence**: a far instance is the same template at the same anchor — no jitter, no
   scale, `stampAnchorFor` anchor math (pinned by `TreeLodMeshTest.AnchorMatchesTheNearStamp`).
5. **Never key deferred per-chunk work by vector index** — coord-keyed only (DirtyChunkTracker
   lesson).
6. **Elevated cameras mandatory** for far-field look verification; ground poses hide the mid band.
7. **Measure switch distances with the harness**, not from header defaults — several thresholds
   are overwritten per frame from live config (e.g. tree fade bands from `loadDistance`).
8. Chunks must not be visible (CLAUDE.md): per-chunk quantities bound cost, never looks.

## Ladder density target (2026-08-05 direction)

User: LOD should be *mostly invisible* and needs **way more than 3 effective levels**. Direction:
densify per-tier ladders (structures {3,9,18,27} → add intermediate steps; trees per-instance
level selection instead of per-tile-centre) until the ladder harness measures no visible pop at
any switch distance under the dither band. Record measured switch distances here as they land.
