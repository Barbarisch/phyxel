<!-- Filed 2026-11-28 by the main session. Written by a read-only planning subagent; reviewed only in outline. A PROPOSAL: nothing here is ruled, built or measured. -->

# DESIGN CHECK DRAFT - M7 Horizon (proposal, not a ruling)

Read-only survey, 2026-11-28, HEAD 7238f741. Nothing was built, run or measured. Every number below is either quoted from a doc or counted from the code, and is labelled as such.

## 1. Code as built

Paths are under `C:\Users\bpete\Documents\GitHub\phyxel\`. `FTM` = `engine/src/graphics/FarTerrainMesher.cpp`, `WG` = `engine/src/core/WorldGenerator.cpp`, `Mgr` = `engine/src/graphics/FarTerrainManager.cpp`.

### 1.1 Far tile mesher

| Topic | Finding | Cite |
|---|---|---|
| What a tile samples | `sampleSurface` at 67x67 corners, at 66x66 cell centres, plus an exact footprint scan when step <= 4. Cell height is the minimum of those, then `quantizeTop`. | FTM:110-138 |
| Samples per tile (counted, not measured) | Step 2: 26,269. Step 4: 78,541. Step 8 and 16: 8,845. Plan 13.7 says "21k-37k"; that does not match the loops for step 4 or for steps 8/16. | FTM:113-137; plan:1586 |
| Quantization | The plane `surfaceY + 1` is floored to a multiple of step. All vertices then drop 0.5 u, plus 0.01 u per ring. | FTM:18-23, 353-356; `FarTerrainMesher.h:30` |
| Rings | Steps {2,4,8,16}, bands 0-512-1024-2048-4096 x viewScale; the last ring extends to `maxDistance`. 768-tile LRU, one worker. | `FarTerrainManager.h:65-70`; Mgr:119-140, 53 |
| Seams | +X/+Z border walls come from the sampled neighbour column. Skirts 2 x step deep hang on all four edges. A coarser ring reaches one tile inward. | FTM:223-338; Mgr:171-179 |
| Hiding under chunks | Depth-arbitrated underlay. `terrainHidden` only for well-interior tiles fully covered by chunk columns; the tile stays resident for its trees. | Mgr:180-199, 217-245, 273-290 |
| Roads | Two paths. `sampleColumn` stamps the road material. The mesher also widens: cell centre against `roadAt`, within halfWidth + step/2. | FTM:98, 141-149 |
| Bridges | **Not drawn.** The only use of `bridgeDeckY` in the mesher is to exclude the widening (FTM:142). No deck, rail or pier quad is emitted. The top stays the carved bed, so the ribbon breaks at the channel. `bridgePierTopY` is never read. | FTM:141-150; fields at `WorldGenerator.h:184-191`; stamped at WG:1771-1780; chunks emit at WG:916-929 |
| Rivers and water | Bed only: the channel column's `surfaceMat` (Sand) and the carved height. No water quad exists. `waterLevelAt` is never called by the mesher. | FTM (no call); WG:1583; `WorldGenerator.h:336` |
| Mesh format | Plain quads (position + packed tex/face), tree instances, Y bounds. An emitter can add quads of any face id. | `FarTerrainTypes.h:80-91`; FTM:30-71 |
| Owner and schedule | `RenderCoordinator` owns the manager and pipeline. It configures from the streaming generator, reconfigures when the Layer-0 epoch moves, and updates per frame. The manager makes a private generator copy. | `RenderCoordinator.cpp:395-412, 1639-1680, 1716`; Mgr:36-48 |
| Mesh time accounting | **None.** No timer surrounds `buildTile` at the worker or the synchronous path. | Mgr:102, 394, 423 |
| Runs without Vulkan | **Yes.** The mesher is pure CPU with an injectable resolver. The manager is not: it creates host buffers. | `FarTerrainTypes.h:93-95`; Mgr:460-466 |
| Existing unit tests | `tests/graphics/FarTerrainMesherTest.cpp`: 8 tests, including `CellsNeverRiseAboveTheGroundTheyCover` (:153) and `RoadsShowInFarTiles` (:382). `tests/graphics/FarTreeImpostorTest.cpp`: 6 tests, including `ExclusionZonesDropTreesInsideStructureFootprints` (:169). `tests/core/LodServiceTest.cpp:314, 328` pin the ring defaults. | as cited |

### 1.2 Far flora and the phantom-tree defect

- Tree positions come from `planTrees`, which calls `WorldGenerator::planFlora` over the tile rect (FTM:382-438). It applies only for step <= 8 (`FarTerrainMesher.h:47`).
- Cards and LOD meshes both draw from `mesh.trees` (Mgr:460-466; `RenderCoordinator.cpp:1870-1930`).
- Today's fix for the defect is editor-side. `editor/src/Application.cpp:3911-3950` polls placed structures every second, pads each by 20 u, merges them into blobs and calls `setTreeExclusions`. A change retires every resident tile (Mgr:58-77).
- That fix only exists after a build, and only in the editor loop. The defect is recorded at `docs/WorldLookBacklog.md:84-85`.

### 1.3 What the two recipe switches already give the far view

| Switch | Gives the far view, by code | Does not give |
|---|---|---|
| `worldforge.siteFloraGate` | `floraCellLayer` returns false on masked cells (WG:2210, 2162-2173). `planFlora` is the far trees' only source. The mask is shared across generator copies (`WorldGenerator.h:521`; WG:2033-2034). So far tiles carry no tree on parcels (+4 margin, WG:2073-2077) or ways (+2 shoulder, WG:2104-2117) of a **planned** site, built or not. | Off by default. The mask is keyed to the plan, not the ledger, so a refused lot's parcel is cleared with nothing on it. Gaps between parcels, the plaza and the wall ring keep their trees. Near and far agree only because both read `planFlora`. |
| `worldforge.siteGroundGate` | `sampleColumn` sets `surfaceY` to the terrace level (WG:1790-1797, 2136-2153). The mesher reads `sampleSurface`, so tile heights follow the terraces. | Only as min-over-footprint floored to step, so a terrace reads up to step - 1 low. Columns on a road, in a channel or under water are left as generated. No ways, fords or plaza ground (D90 open). |

Both switches make the far worker pay the site's map bake on first touch: `SettlementBuildService::plan` runs inside `call_once` (WG:2051-2059). That cost is unmeasured on the far worker.

### 1.4 Settlement map for a massing proxy

- **Available without any chunk:** `siteMapJson(siteId)` (WG:2155-2160) gives lots with footprint rect, typology, stories, style, pad and terrace levels (`engine/include/core/SettlementMap.h:43-81`); ways with widths (:34-38); wall, gates and towers (:110-133); and a site-level refusal (:155).
- **Ledger:** site status pending / built / refused, plus per-lot built flags and the stored map (`engine/include/core/WorldForgeLedger.h:17-55`).
- **Cannot know:** roof form, wall and roof materials, and the storey height in cubes. `RoomProgram.h:93-95` says 0 means "the caller's". Whether a lot will be refused at realization is knowable only from the ledger, after the fact. Player edits are invisible to it.
- **Existing tier 7 proxies** come from placed objects only (`Application.cpp:3952-3960`), so they exist only after a build.

### 1.5 Far water

**It does not exist.** The plan's contract leans on something not built.

- `docs/LodTierLedger.md:35`: "No far tier exists for: water".
- `docs/WaterCore.md:487`: phase G is paused, with far tiles listed as later work; `:436` puts far tiles last in order.
- `docs/Water.md:294-304, 331-337` records a failed flat far plane and states per-column levels are mandatory.
- No `FarWater` or `WaterFar` symbol exists in `engine/`.

### 1.6 Meso sheet

- On a version-2 recipe, `sampleColumn` already reads the meso pager for climate, height and gradient (WG:1396-1400, 1467). Far tiles therefore already sample the sheet, through `sampleSurface`, at 18.6 noise evals per column (plan:1239).
- Version-1 worlds are per-column noise at 136.6 evals.
- No tile-level direct read exists. The `heightAt/materialAt/roadAt/bridgeAt` set named in plan 13.7 is not an API today; `MesoPager` offers `heightAt/climateAt/gradientAt` (`engine/include/core/WorldSheet.h:188-195`) and `naturalGroundAt` exists (`WorldGenerator.h:260`).
- Meso cell is 32 u and macro cell is 512 u (`WorldSheet.h:29-31`). A "32 u ring from macro" is a meso-resolution step, not a macro one.
- Cost quoted from plan:1245 is 1.7 us per fresh column (laptop, Release, gate pose). By arithmetic only, that puts a step-4 tile near 130 ms and a step-8 tile near 15 ms, before `planFlora`. Not measured.

## 2. Feature Design Keys

| Key | Assessment |
|---|---|
| Voxel aesthetic | Tiles are axis-aligned quantized columns, which is fine. Massing and bridges must be axis-aligned boxes on integer cube planes: no scaling, no sloped roofs. Ledger rule 1 applies. The "cube-as-atomic-LOD" rule is not in the ledger (plan:1588) and must be added in the same commit as the first massing or bridge quad. |
| Chunk independence | The mesher is keyed by world position through tile keys. Hazards: (1) massing gated on the ledger makes appearance depend on persistent state, which is allowed, but tiles need invalidating when it changes; (2) a box spanning a tile border must be clipped per tile from world coordinates, never owned by one tile; (3) the footprint-min rule lowers terraces by ring, a tier-visible difference that needs a number. |
| Pipeline stage | Bridges, terraces, flora and river bed are Layer-0, pure from the plan and safe on the worker. Massing reads the baked site map, and its first touch runs a planner on the far worker. Built-state is main-thread state and must be pushed like `setTreeExclusions`. |
| API surface | Headless: a `FarTileMesh` inspection helper in tests only. Engine: `lod_report` gets massing counts and per-tile build ms; the `far_terrain` debug route gets a massing toggle. No new MCP tool is needed for the headless increments. |
| Test plan | L2 is fully available in `phyxel_tests` for (a), (b), (c), the geometry half of (d) and the timer half of (g). L4 pixel A/B, residency dither, 20 km stress and frame time need the engine and are **blocked now**. |

**Verdict: NEEDS WORK** as one milestone. Three contract clauses rest on things that do not exist (far water tiles, a tile-level meso read, the atomic-cube rule), and the engine-bound half cannot be validated today. Split as below, increments I1-I3 are READY headless, and I4 is ready once D92/D93 are decided.

## 3. Increments, smallest first

| # | Increment | Layer | Headless now | Red test | Blocked on |
|---|---|---|---|---|---|
| I1 | Harness + tile-vs-column silhouette measure | L2 | Yes | `FarTileSilhouetteTest.TileTopsTrackColumnsWithinOneStep` | nothing |
| I2 | Bridges in far tiles | L2 | Yes | `FarTileTest.RoadAndBridgeDrawn` | nothing |
| I3 | Gated site: terraces show, no trees on parcels | L2 | Yes | `FarTileTest.GatedSiteShowsTerracesAndNoParcelTrees` | nothing |
| I4 | Massing boxes, geometry only | L2 | Yes | `FarTileTest.SiteMassingBoxesMatchTheMap` | D92, D93 |
| I5 | Per-tile build time | L2 timer, L4 number | Half | `FarTileTest.BuildTimeIsRecorded` | engine for the real-scene number |
| I6 | Massing hand-off, residency-gated dither | L4 | No | `StructureLodGateTest` extension + pixel A/B | engine |
| I7 | River water in far tiles | L2 then L4 | Half | `FarTileTest.RiverCarriesWater` | D91 |
| I8 | Fifth ring beyond 4096 u | L2 then L4 | Half | `LodServiceTest` ring pin moves | D94, I5 numbers |

### I1 - harness and silhouette measure (test-only)

- **Contract:** for a tile at each step {2,4,8,16}, every cell top t satisfies `min(footprint surfaceY) + 1 - step < t + bias <= min + 1`. The harness prints the distribution of (true mean surface - tile top) per step, in cubes.
- **Rig:** extend `FarTerrainMesherTest.cpp` helpers (`extractQuads`, :64) into a shared header. Use one version-1 and one version-2 generator. No chunks are needed for the silhouette; the generator column is what a chunk's surface is.
- **Red:** this is a characterization, so there is no honest red. State that. Its value is the measure that I3 and I4 reuse.
- **Control:** the existing `CellsNeverRiseAboveTheGroundTheyCover` must stay green.
- **Predictions to write first:** mean under-read per step is roughly (step - 1)/2 on slopes and near 0 on flats; maximum is below step.
- **Pinned outputs moved:** none. **Numbers:** none new.
- **Ledger:** no tier change, no ledger edit.
- **Risk:** calling this "tile vs resident chunk" overstates it. It compares against the column sampler, not chunk meshes; structures and flora are absent from both sides.

### I2 - bridges (the plan's named red)

- **Contract:** on a tile containing a planned bridge, deck-plank top area is at least 0.8 x span length x step per step in {2,4,8,16}. The deck sits at `quantizeTop(deckY, 1)` with no step flooring. No deck quad lies outside the span. Pier and rail are omitted at this tier.
- **Rig:** the `BridgeWorld` fixture in `tests/core/RoadFieldSeamTest.cpp:200-207`. It skips when the seed has no order >= 3 channel within 5 km, so the test must assert the fixture is live rather than skip silently.
- **Red prints:** "step-N tile draws 0 deck columns for X u of span".
- **Control:** a tile with a road and no bridge keeps the identical road area; `RoadsShowInFarTiles` stays green.
- **Predictions:** red at all four steps today (FTM:141-150). After: deck area is positive, tile bounds `maxY` rises on bridge tiles, vertex count rises by tens of quads.
- **Pinned outputs moved:** `BuildTile_NonEmptyAndDeterministic` is unaffected (no bridge on its seed). `BuildTile_EveryColumnCoveredOnceAtQuantizedHeight` assumes one top per column, so the deck needs a distinguishable class or the test's filter changes.
- **Numbers:** deck thickness 1 cube, DESIGN. The 0.8 continuity factor is reused from `RoadsShowInFarTiles` and is REASONED there.
- **Ledger:** a tier 4 content change. Update the tier 4 row and the "roads DO render" paragraph in the same commit.
- **Risks:** a deck above the surface breaks the "tile always below real geometry" invariant (FTM:340-353). When chunks are resident the far deck sits 0.5 u under the real deck and depth-loses, which is believed fine but is unmeasured without the engine. A one-cell-wide deck at step 16 is 16 u wide, wider than the bridge; that widening is the same choice already made for roads.

### I3 - gated worlds

- **Contract:** with both switches on, over a site rect: (1) `mesh.trees` has 0 instances on masked cells where the ungated control has n > 0; (2) cells whose whole footprint is terrace target read `quantizeTop(terraceY, step)`; (3) tiles not touching any site are bit-identical with the gates on and off.
- **Rig:** the six-site world used by `SettlementMapLiveSiteTest.GenerationEmitsASitesTerraces` (`tests/core/SettlementMapLiveSiteTest.cpp:4705`), with `siteTerraceTargets` (WG:2122) as the oracle.
- **Red:** expected **green on first run** by code. Say so; it is a pin, not a fix. If (2) is red at steps 8/16 that is a finding: terraces narrower than a cell vanish under footprint-min.
- **Control:** gates off gives n > 0 trees on parcels. This is the phantom-tree defect reproduced headless.
- **Predictions:** trees on parcels n -> 0 at steps 2/4/8. Terrace-exact cells are a majority at step 2 and a minority at step 16.
- **Pinned outputs moved:** none. **Numbers:** none new.
- **Ledger:** no tier change, but tiers 5/6 rows gain a note on the plan-side gate.
- **Risks:** proves nothing about the default (gates-off) world or about trees between parcels. The first-touch bake cost lands on the far worker, unmeasured.

### I4 - massing boxes (geometry only; needs D92 and D93)

- **Contract:** for each lot of a site's map, one axis-aligned box. Its XZ is the footprint snapped outward to whole cubes, never to step. Its base is the pad or terrace level. Its height is stories x storey cubes. It is emitted in a separate `FarTileMesh` section so it can be dithered independently. A box crossing a tile edge is clipped by world coordinates in both tiles, with total area conserved.
- **Rig:** as I3; the oracle is `SettlementMap::fromJson(siteMapJson(id))`.
- **Red prints:** "0 massing quads for N lots".
- **Control:** a tile with no site yields zero massing quads and a terrain section bit-identical to before.
- **Predictions:** box count equals lot count per site; cross-tile area is conserved to 0.
- **Pinned outputs moved:** `FarTileMesh` layout, therefore the manager's upload path. That is engine code that will compile but cannot be run now.
- **Numbers:** storey height in cubes, NO SOURCE in the map (`RoomProgram.h:95` allows 0); it must be read from the typology or declared. Massing material, NO SOURCE (style can be empty, `SettlementMap.h:59`). Maximum massing step, DESIGN.
- **Ledger:** this is a new tier or a tier 7 extension, so a new row plus the atomic-cube rule in the same commit. Rule 4 (correspondence) applies: same anchor as the built footprint.
- **Risks:** a box for a lot the realizer later refuses is a phantom building, the same class of defect as the phantom trees. Double-draw with tier 7 once the site is built. Until I6 lands this must stay off in the engine by default.

### I5 - per-tile build time

- **Contract:** `FarTileMesh` carries `buildUs`, with a split for sampling, meshing and flora. A headless bench prints it per step on version-1 and version-2 recipes.
- **Red prints:** "no build time recorded".
- **Predictions:** step 4 is the slowest, about 9x step 8, from the counted samples in 1.1.
- **Numbers:** any gate value is NO SOURCE until measured. Record first, gate after.
- **Honest limit:** the headless figure is a lab number. Project rule says benchmark the real scene, so it can be reported but **cannot close the perf gate**; that needs the engine at the stated pose on both machines.

### I6 - massing hand-off (engine only, blocked)

- **Contract:** proxy dither is residency-gated with the three escapes (ledger rules 2 and 3). No frame has both proxy and real building solid, and none has neither. Proxies appear only per D92.
- **Validation:** L4 at elevated poses (rule 6), switch distances measured with the harness (rule 7), `solid_proxies_in_band` equal to 0.
- **Cannot proceed now.**

### I7 - river water (needs D91)

- **Headless half:** a top quad at `waterLevelAt` for channel and lake cells where the level exceeds the bed.
- **Red prints:** "0 water quads over an order-N reach".
- **Risks:** `Water.md:331-337` records two failed far-water attempts. `waterLevelAt` on the far worker triggers a lazy rim correction per basin (`WorldGenerator.h:332-336`). Colour and look are L4, and the water branch owns it.

### I8 - fifth ring (needs D94 and I5)

- **Headless half:** `computeRingsFor` with five steps, and a tile at step 32 is bit-seamed to its neighbour.
- **Moves a pinned output:** `LodServiceTest.cpp:314-328` pin the four-ring defaults, so the ledger tier 4 row changes in the same commit.
- **Risks:** tile count and worker latency (one worker, 768 LRU); the 20 km stress is engine-only. At step 32 a tile is 2048 u and its 8,845 samples are spaced wider than a road, so only the widening rule keeps roads visible.

## 4. Proposed decisions

| ID | PROPOSED | Recommendation |
|---|---|---|
| D91 | Far water is not part of M7 until the water branch ships far body tiles. M7 draws the bed colour only. Alternatives: (a) a mesher-emitted flat quad at `waterLevelAt` as a stand-in; (b) wait. | (b). Strike "the water branch's far body tiles" from the M7 contract and reopen it as its own increment. Two earlier attempts failed and none is measured. |
| D92 | Which lots get a massing box: (a) every planned lot; (b) only lots the ledger marks built; (c) planned lots of sites not refused, dropped when a lot is refused. | (b) for built sites. Unbuilt sites show terraces and cleared parcels only. It is the only option that cannot draw a phantom building. Cost: a town appears on first approach unless lazy realization (D89) covers it. |
| D93 | Massing height and material source: typology's declared storey height x stories, one neutral material per style. Roof form is omitted (flat top). | Accept, with the storey height read from `room_program.json` and a refusal when it is 0. Never a hardcoded default. |
| D94 | "Tiles render from the meso sheet" is already true on version-2 worlds through `sampleSurface`. A direct tile read becomes a perf lever taken only if I5's measurement shows sampling dominates. | Accept. Reword the M7 contract; do not build a second sampling path that can disagree with the first. |
| D95 | Bridge far representation: deck only at true height, cell-wide, no piers or rails; add the atomic-cube rule to the ledger with it. | Accept. |

## 5. New open items

| ID | Item |
|---|---|
| O59 | Plan 13.7's "21k-37k column evals per tile" does not match the loops (26,269 / 78,541 / 8,845 by count). Correct after I5 measures. |
| O60 | The far worker pays a site's settlement-map bake on first touch when a gate is on. Its duration and its effect on tile latency are unmeasured. |
| O61 | Footprint-min makes terraces and graded roads read up to step - 1 low by ring. Whether that is visible as a tier band is an L4 question. |
| O62 | With the flora gate on, trees are cleared for planned and refused sites alike; with it off, the editor's 20 u blobs clear a different area. Near and far agree in both cases, but the two masks differ from each other. |
| O63 | A far deck above the surface is the first tile geometry that can stand above real chunk geometry; depth arbitration against a resident real deck is unverified. |
| O64 | `setTreeExclusions` retires every resident tile on any change (Mgr:58-77). A ledger-driven massing update through the same path would rebuild the whole far field per built site. |

## 6. Summary

1. Recommended order: I1 -> I2 -> I3 -> I5 (timer half) -> I4 -> then, with the engine, I6 -> I7 -> I8.
2. READY headless now: I1 (harness and silhouette), I2 (bridges, the plan's named red), I3 (gated-site pin), and the timer half of I5.
3. I4 (massing geometry) is headless but waits on D92 and D93. I6 is engine-only. I7 and I8 have headless halves but wait on D91 and D94.
4. D91: drop far water from M7 until the water branch has far tiles; recommend accept.
5. D92: massing only for lots the ledger marks built; recommend (b).
6. D93: storey height from the typology, flat top, one material per style; recommend accept with refusal on 0.
7. D94: treat "from the meso sheet" as already met on version-2; a direct read only if I5 shows sampling dominates; recommend accept.
8. D95: bridges as deck-only at true height, plus the atomic-cube rule written into the ledger; recommend accept.
9. Biggest risk: massing proxies for buildings that are never built or are later refused, which repeats the phantom-tree defect at building scale; D92(b) is the guard.
10. Nothing here was run. I3 is expected green on first run, I1 has no honest red, and no perf or pixel claim can close without the engine on both machines.
