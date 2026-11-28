<!-- Filed 2026-11-28 by the main session. Written by a read-only planning subagent; reviewed only in outline. A PROPOSAL: nothing here is ruled, built or measured. -->

## M6 design check - DRAFT (2026-11-28, read-only survey; a proposal, not a ruling)

Nothing was built, run or measured for this draft. Every claim is a code read at the cited line; anything marked NOT TRACED was not followed to the end.

Root: `C:\Users\bpete\Documents\GitHub\phyxel\`. Abbreviations: **SBS** = `engine\src\core\SettlementBuildService.cpp`, **SBS.h** = `engine\include\core\SettlementBuildService.h`, **WFBS** = `engine\src\core\WorldForgeBuildService.cpp` (+`.h`), **LED** = `engine\include\core\WorldForgeLedger.h`, **MTJ** = `engine\include\core\MainThreadJobs.h` / `engine\src\core\MainThreadJobs.cpp`, **CSM** = `engine\src\core\ChunkStreamingManager.cpp`, **ER** = `engine\src\core\EngineRuntime.cpp`, **SF** = `engine\src\core\StructureForge.cpp`, **POM** = `engine\src\core\PlacedObjectManager.cpp`, **RS** = `engine\src\core\ResidentSpawner.cpp`, **WG** = `engine\src\core\WorldGenerator.cpp`, **APP** = `editor\src\Application.cpp`, **LIVE** = `tests\core\SettlementMapLiveSiteTest.cpp`, **FLOW** = `tests\core\WorldForgeBuildFlowTest.cpp`, **SCAF** = `tools\create_project.py`, **PLAN** = `docs\WorldForgeV2Plan.md`.

**Verdict: NEEDS WORK as contracted ("per lot, on first stream-in"); READY as re-split below.** Three facts in the code falsify the contract as written (section 2); increments M6-1 and M6-2 can start now.

### 1. What is there (read)

| Topic | As built | Where |
|---|---|---|
| Realization shape | `plan()` plans inline and returns ordered `WorkUnit{label, run}` closures; the caller drives them | SBS.h:104-107, 120; SBS:869-873, 3915 |
| Unit order | restore ground under flora -> clearing parcels -> ground check -> terracing parcel i (one per plot) -> terrace physics -> grading + paving ways (or streets) -> building i (one per lot) -> door spurs -> paths -> fencing -> yard props + well -> street sweep -> town wall -> orphaned canopy -> square dressing -> doorsteps -> walkability gate -> nav rebuild -> spawn residents | SBS:1062, 1135, 1201, 1249, 1287, 1660, 1781, 1455, 1822, 1923, 2019, 2221, 2266-2267, 2274, 2353, 2883, 2934, 3024, 3318, 3797, 3819 |
| State shared between units | in-memory `shared_ptr`s only, created in `plan()` and captured by the closures: `sharedPaved`, `sharedWayPaved`, `sharedPadOffset`, `sharedRoadBand`, `sharedPropBoxes`, `sharedFrontDoors`, `sharedBuilt`, `sharedWallCrossings/Gates/Towers`, `sharedStamp`, `sharedSides`, `sharedMarket`, `fordCells`, `approachLevel`, `navDoors` | SBS:879-936, 995-996, 515-530 |
| What a building unit reads | the paving stamp at its door (`sharedStamp`) to seat; the MAP's pad when the lot has a seat (the stamp is then only a check); writes `sharedFrontDoors`, `sharedBuilt` | SBS:1472-1533, 1583, 1589 |
| Gate | ONE unit, settlement-wide, after everything; verdict is the pure `gateOutcome` (passed / blocked / unseated / doorless / empty / overridden) | SBS:3318, 3925-3977 |
| Refused outcome | nav rebuild and the build's own resident spawn are skipped; the ledger row is "refused" with the reason and the map; the world is "NOT checkpointed"; nothing is removed | SBS:3799-3803, 3821; WFBS:187-201 |
| Job system | `MainThreadJobs`: FIFO units, `tick(maxUnitsPerTick = 1)`; a unit is never pre-empted and "may take seconds"; no time budget exists | MTJ.h:48, 57, 66; MainThreadJobs.cpp:99-101 |
| Orchestrator | self-chaining job per site: residency poll -> plan -> the settlement's units -> checkpoint; sites town-first; ledger-"built" sites skipped | WFBS:145-222, 230-266, 303-309, 73-87 |
| Ledger | `SiteEntry{id, tier, status pending/built/refused, error, buildings, lotFailures, residents, map}`; per SITE only; whole ledger is one JSON string in `world_meta["worldforge_ledger"]`; stale-hash guard | LED:18-29, 49, 51-64; APP:14937-14943; WFBS:289-301 |
| Residency | focus walks the streaming anchor <= 64 u per poll and raises load radii; ready = 5 sampled columns (centre + corners); bounded by 120 s | APP:14898-14935; WFBS.h:69; WFBS:225-228, 247-251 |
| Chunk-landing hook | `m_onChunkLoaded(origin)` fires per landed chunk at four sites; its only subscriber syncs water occupancy | CSM:262, 728, 778, 961; `engine\src\core\ChunkManager.cpp`:44-46 |
| Eviction | by distance only; a DIRTY chunk is saved on evict; no pin / hold API found (grep) | CSM:513-521 |
| Sites in generation | NONE. `sampleColumn` reads `roadAt` (grade blend, `roadClass`, flora gate); `sites()` is read only when the civ plan is baked | WG:1737-1779, 2042, 673-721 |
| Map sampler | generator fields (`naturalGroundAt`, `sampleSurface`, `channelHitAt`, `waterLevelAt`) when the world has hydrology; ford ramps read the CHUNKS | SBS:544-553, 579-584, 593-594 |
| Residents | `ResidentSpawner` is engine-core, derives plans from ALL registered Locations (clustered), spawns when the ground voxel under the anchor exists, despawns when it is evicted, re-plans on change; 0.5 s throttle | RS:20-30, 84-123, 129, 144-185 |
| Object identity | legacy id = `base_N` from a per-name counter; uuid = random v4; a structure is removed by `clearRegion(bbox)` (whole cubes), a micro-placed template by re-rasterizing | POM:98-103, 107-110, 938-941 |
| Overlap deletion | the forge removes every `category == "structure"` whose XZ bbox overlaps the new footprint, and placed trees on the lot | SF:536-544, 545-566 |
| Test anchors | FLOW harness (stubbed `planSettlement`, ticks `MainThreadJobs`); `LiveSiteRig` + `realize()` (real generator, real chunks over the site rect, runs every unit) | FLOW:47, 216-389; LIVE:157-229, 376-435 |
| Packaged-game test | none found: `tests\e2e` and `tests\integration` hold no GameShell / packaged test; no `LazyRealizeTest` exists | directory listing |

**Editor-only today vs engine core**

| Piece | Where it lives | Note |
|---|---|---|
| `MainThreadJobs` class | engine core | MTJ.h |
| its one instance and its `tick(1)` | editor | `editor\include\Application.h`:360; APP:754, 3673 |
| `SettlementBuildService`, `WorldForgeBuildService`, `ResidentSpawner`, ledger | engine core | no construction outside the editor except one loader use (`engine\src\core\GameDefinitionLoader.cpp`:884-895, single buildings) |
| the `Deps` factory (item props, keep-clear, undo, point lights) | editor | APP:14619-14643 |
| `worldforge_build` wiring: focus, residency, ledger load/save, checkpoint | editor | APP:14875-14962 |
| `ResidentSpawner` instance + `update` | editor | `Application.h`:420; APP:3979-3984 |
| `restoreLights` on load | editor | APP:2270 |
| streaming pump | engine core, in `beginFrame` | ER:344-349 |
| `LocationRegistry` | owned by `EngineRuntime` | `engine\include\core\EngineRuntime.h`:134, 205 |
| `PlacedObjectManager`, `NPCManager` in a game | owned by the GENERATED game class, not the runtime | SCAF:264, 1148; 335, 1122 |
| `GameShell` | no realizer, no jobs, no spawner; exposes host objects through `api*()` virtuals | `engine\include\core\GameShell.h`:138-160 |
| test API | no placed-object listing, no chunk / voxel query, no `worldforge_*` | command names in `engine\src\core\GameApiService.cpp` |
| loading `placed_objects` / `locations` from world.db in a game | grep of SCAF found only the player profile (SCAF:4807) - NOT TRACED further | |

### 2. Three findings that change the contract

1. **"Identical placed-object UUID set from two directions" (PLAN:1096) cannot hold today.** UUIDs are random v4 and legacy ids are counters (POM:98-110). Two visits, or editor vs packaged, give different sets by construction. Identity must become a function of (plan hash, site, lot, role).
2. **"0 frames > 33 ms during realization" (PLAN:1102, 1223) is not reachable by scheduling alone.** A building is one non-pre-emptible unit (SBS:1455-1613; MainThreadJobs.cpp:99-101) and PLAN:1223 records 0.9 s per furnished tavern. A frame budget can stop a second unit starting; it cannot shorten the first. The gate needs either a split of the forge's stages or a restated number.
3. **"Per lot" is false for most of the pipeline.** Only the building unit is per lot. Terraces read ground the previous terrace changed (`terraceY` is "the median of the parcel's ground when its turn came", `engine\include\core\SettlementMap.h`:66); spurs, paths, fences, sweep, wall, canopy, market, doorsteps and the gate are each one site-wide unit reading in-memory state from all lots (SBS:1822, 1923, 2019, 2274, 2353, 2883, 2934, 3024, 3318). None of that state survives a restart, so "resumable" is also false today beyond the site granularity.

Also found, both by reading, neither reproduced: (i) a refused site is "not checkpointed" (WFBS:183-184) but its dirty chunks ARE saved when they evict (CSM:519-521), while placed-object records and locations save only in the checkpoint (APP:14949-14955) - voxels without records after a restart; (ii) the same gap applies to any lazy realization interrupted by eviction or exit, and a packaged game has no checkpoint caller at all.

### 3. What cannot be made lazy per lot without redesign

| Unit | Why | Proposed contract |
|---|---|---|
| Terraces, ways, fords (D73), plaza | order-dependent ground; fords and the plaza are cut by the ways unit (SBS:1660-1662 captures `fordCells`, `mapPlazas`) | one GROUND stage per site, fixed order, sliced |
| Door spurs, doglegs | planned against the ways' stamp and against other doors and spurs (O39 g2) | CLOSURE stage per site |
| Cluster path network | MST over all realized doors (SBS:1930) | CLOSURE |
| Fences, yard props, well, square dressing | read paved columns, failed plots, prop boxes | CLOSURE |
| Street sweep, orphan canopy | answer debris and canopy left by ALL buildings (SBS:897-901) | CLOSURE |
| Wall ring + towers | one ring, gates derived from ways and the world road | CLOSURE (own ledger row) |
| Walkability gate, nav-graph question | settlement-wide by definition | CLOSURE; verdict recorded (D84) |
| Nav rebuild | `buildNavGrid()` full rebuild (SBS:3805) | CLOSURE; cost unmeasured |

**Honest contract proposed (D83):** plan once per site and store the map at plan time; realize per SITE on first stream-in as three sliced stages - GROUND (site), LOTS (one unit and one ledger row per lot, the only per-lot stage), CLOSURE (site). "Per lot" then means: per-lot ledger rows, per-lot resumability, per-lot refusal reasons - not per-lot triggering. Per-lot triggering stays out of M6.

### 4. The five keys

1. *Voxel aesthetic.* No new geometry. The footprint modifier (M6-8) emits cube ground with the generator's existing shelves; it must follow the MAP's parcels and ways, never the site rectangle - a rectangle of cleared forest is a visible rectangle (the M5d lesson, O28).
2. *Chunk independence.* Realization writes chunks; what it writes must be a function of (plan, site map, lot id), never of which chunk landed first or from which side the player came. Pinned by two equality tests: interrupted-and-resumed == uninterrupted (M6-4), and approach from two directions == identical voxels and identical ids (M6-6). The generation modifier must be a pure function of world position and the map, evaluable per column, reading no chunk, no ledger and no realization state; test in the `FloraMarginTest` shape (per-chunk union == region pass) plus far-mesher sample == chunk surface (`engine\src\graphics\FarTerrainMesher.cpp`:116-134 reads the same `sampleSurface`).
3. *Pipeline stage.* Generation: one new step in `sampleColumn` after the road grade blend (WG:1737-1779), feeding the flora gate (WG:2042). Realization: structures stage, unchanged order inside a site. The modifier disturbs flora (trees leave the footprint), water (fords) and every live record line of every site - it goes LAST and alone.
4. *API surface.* Additive: ledger `lots[]` and `stages{}` under each site (the `site/{id}/ledger` route of PLAN:1175); `worldforge/status` echoes them; a game test-API `placed_objects` listing and `worldforge_ledger` read (PLAN:1556); `worldforge_build` unchanged in meaning. One new knob only if D85 picks a budget: `realize_budget_ms` (ms, echoed, clamped >= 1 so the queue always advances).
5. *Test plan.* Per increment below. Small world throughout: hamlet 3 of the baseline civ world on `LiveSiteRig` (the smallest live site the suite builds, LIVE:590-594); `CityLab` only for the last L4.

### 5. Increments (each one red-green; smallest first)

| # | Increment | Covers | Depth | Why here |
|---|---|---|---|---|
| M6-1 | Ledger rows per lot and per stage, written by today's full build | (e) data half | L2 headless | pure data; everything later reads it |
| M6-2 | Deterministic identity for realized objects | (a) | L2 `LiveSiteRig` | unblocks every equality test |
| M6-3 | Realizer host in engine core, headless | (c) | L2 headless | independent of 4-6; smallest proof a non-editor host realizes |
| M6-4 | Inter-unit state through the ledger: resume == uninterrupted; lot k alone == lot k in the full build | (b) | L2 `LiveSiteRig` | the hard one; needs 1, 2 |
| M6-5 | Queue with a frame budget; per-unit time recorded | (d) | L2 + measured | needs 3; produces the numbers D85 needs |
| M6-6 | Stream-in trigger, residency predicate, site hold | (e) trigger half | L2 + L3 | needs 3, 4 |
| M6-7 | Atomic commit; evict + revisit | (g) | L2 + L3 | needs 6 |
| M6-8 | Footprint modifier in generation (8a flora gate, 8b ground) | (f) | L2 + L3 | moves every pin; last before L4 |
| M6-9 | Packaged game L4 | (h) | L4 | the contract's named red |

**M6-1 - ledger rows.** *Contract:* after a full build of a site the ledger holds `lots[] = {lot, status realized|refused, reason, typology}` with one row per queued building and `stages = {ground, lots, closure}` each `pending|done`; count of rows == `queuedBuilds.size()`; refused rows == `lotFailures` entries with the same reason string; round-trips; an old ledger without the keys still loads. *Red:* `WorldForgeLedgerTest.ASiteCarriesARowPerLot` and `WorldForgeBuildFlowTest.EveryLotOfABuiltSiteHasALedgerRow` on the FLOW harness (stub plan with 3 lots, one failing); prints `lot rows 0 of 3`. *Control:* `WorldForgeLedgerTest.RoundTrip` (FLOW:185) unchanged. *Predictions:* rows 3; refused 1; `BuiltSitesSkippedOnRerun` (FLOW:287) unchanged. *Pins moved:* none (ledger JSON gains keys; plan hash untouched - the ledger is outside it, LED:27). *Numbers:* none. *Risk:* the ledger is one JSON blob rewritten whole (LED:51-64) with each site's full map inside; per-lot writes multiply that cost - size and write time unmeasured (O45).

**M6-2 - identity.** *Contract:* every object a site's realization registers carries a uuid that is a function of (plan hash, site id, lot id or stage, role, ordinal); two builds of the same site in two fresh rigs give the same uuid set. *Red:* `LazyRealizeTest.TheSameSiteBuiltTwiceHasTheSameObjectIds`, two `LiveSiteRig`s on hamlet 3; prints `ids equal 0 of N`. *Control:* object COUNT and bbox set equal between the two builds today (if that is red too, the build is not deterministic and M6 stops there). *Predictions:* count equal before and after; ids 0 of N before, N of N after. *Pins moved:* none expected (uuids are not in any record line - to confirm by grep before the run). *Numbers:* none. *Risks:* which objects have no deterministic ordinal (furniture placed by the furnisher, yard props) is not surveyed; the legacy `base_N` id is the map key and `parentId` reference (`engine\include\core\PlacedObjectManager.h`:168) and stays a counter - the parity check must compare uuids only.

**M6-3 - host in core.** *Contract:* a core `RealizationHost` owns the job queue and the spawner tick and takes a `Deps` provider; with no editor linked, a headless host given a plan and stubs realizes a site and writes its ledger; the editor delegates to it with no behaviour change. *Red:* `RealizationHostTest.AHostWithoutAnEditorBuildsASite` (FLOW harness, the editor's lambdas replaced by the host's); fails to compile / link today - state that as the red, then a first green stub that returns 0 sites to get a counted red `sites built 0 of 1`. *Control:* all FLOW tests unchanged. *Predictions:* 1 of 1; FLOW 13 tests unchanged. *Pins moved:* none. *Numbers:* none. *Risks:* a game's `PlacedObjectManager` and `NPCManager` are the generated class's members (SCAF:264, 335) - the provider must be a `GameShell` virtual like `apiNPCManager()` (`GameShell.h`:139), and already-generated projects need regenerating; undo must be absent on the stream-in path (PLAN:1550); item props, lights and keep-clear are editor services with no game-side equivalent surveyed.

**M6-4 - state through the ledger.** *Contract (two measurable statements):* (i) run units 0..j, drop the `Plan`, rebuild the units from the STORED map and ledger, run the rest: every voxel in the site box and every object id equals the uninterrupted build; (ii) GROUND, then lot k alone: every voxel inside lot k's building bbox equals the full build's. *Red:* `LazyRealizeTest.AnInterruptedSiteResumesToTheSameWorld` and `.LotKAloneIsLotKOfTheFullBuild`, `LiveSiteRig` hamlet 3; prints `voxels differing N, first at (x,y,z)`. *Control:* the same site built twice uninterrupted differs by 0 (M6-2's rig). *Predictions to write before the run:* (i) red because the resumed plan has empty `sharedFrontDoors` / `sharedStamp` - no spurs, no doorsteps, gate "doorless"; (ii) I predict the building bbox is EQUAL for a lot with a map seat and DIFFERENT for a seatless lot (it seats from the stamp, SBS:1472-1523; O21 i says seatless lots are common) - a falsifiable split. *Pins moved:* none if the full build keeps today's unit order (that is the design constraint); the map is stored at plan time instead of at the end (WFBS:209), ledger only. *Numbers:* none. *Risks:* no `units from a stored map` entry exists - units are closures over a freshly planned `siteMap` (SBS:637, 686); whether `SettlementMap` reads back from JSON losslessly was not traced; re-planning instead is unsafe where the plan reads chunks the build has changed (ford ramps, SBS:593-594; the chunks sampler, SBS:567-569); the forge's tree removal acts on a tree's whole bbox (SF:545-566), which can reach a neighbour's lot.

**M6-5 - budget.** *Contract:* the queue starts no new unit once the frame's realization time passes the budget; each unit's wall time is recorded per label. *Red:* `MainThreadJobsTest.NoUnitStartsAfterTheBudgetIsSpent` (synthetic units of known sleep); then a REPORT, not a gate: the per-unit histogram of one hamlet on Release. *Control:* `tick(1)` behaviour unchanged when no budget is set. *Predictions:* building units exceed any budget near 33 ms by an order of magnitude (from PLAN:1223's 0.9 s; machine and build not stated there). *Pins moved:* none. *Numbers:* budget ms - DESIGN (no source; propose it be set from the report); 33 ms - DESIGN (a 30 fps frame, the plan's own gate). *Risk:* finding 2 - the gate stays red until D85 is ruled.

**M6-6 - trigger.** *Contract:* the landing hook only enqueues (a site id into a set); the host, on its tick, starts a site's stages when every column of site rect + margin is resident from pad depth to roof height, holds those chunks until the site commits, and realizes the same world whichever side the player arrives from. *Red:* `LazyRealizeTest.ASiteIsRealizedWhenItsGroundArrives` (a `ChunkManager` rig streaming toward hamlet 3, no `worldforge_build` call; prints `sites realized 0 of 1`) and `.TwoApproachesGiveOneTown` (east vs west: voxels and ids). *Control:* a point where no site is in range realizes nothing and writes no ledger. *Predictions:* 0 before; after, equal voxels and ids from both sides. *Pins moved:* none. *Numbers:* margin and vertical range - the rig uses 24 u below the lowest surface and 64 u above the highest (LIVE:217-220; +64 is GROUNDED there by chain 114's chimney, -24 is a rig choice); the residency timeout 120 s exists (WFBS.h:69). *Risks:* no hold API exists (CSM:513); whether a 160 x 160 city plus margin fits inside the default load radius was not read - if it does not, the trigger never fires without a hold that also loads; `plan()` runs inline on the game loop (WFBS:147-150) and needs resident chunks for its grounding gate (SBS:334-361) - register O3 applies to every first approach.

**M6-7 - commit, evict, revisit.** *Contract:* a stage commits dirty chunks + object records + locations + ledger rows together; after evict and revisit the site is not re-realized, its objects are listed once, its residents return. *Red:* `LazyRealizeTest.ARevisitedSiteIsNotBuiltTwice` (evict all, reload from storage, land again; prints `structures N -> 2N` or `objects with no record N`). *Control:* a site never left. *Predictions:* written against finding (i) above - I expect records missing after an uncommitted evict today. *Pins moved:* none. *Numbers:* evict x 100 is the plan's stress (PLAN:1100), DESIGN. *Risks:* chunk save is a synchronous SQLite write (CSM:948-953); one transaction across chunks, objects and meta was not checked to be possible with the storage API.

**M6-8 - generation modifier.** *8a flora gate:* no flora planted inside the map's parcels, ways and clearing margin. *8b ground:* terrace levels, way grades, ford cuts and the plaza from the map, blended to natural within a stated reach. *Must:* be a function of position and a map baked from generator fields ALONE (no chunks - so the ford-ramp read at SBS:593-594 needs a generator-side equivalent first); bake each site's map once, shared across the worker copies of the generator (`ChunkManager.cpp`:96 copies the generator per snapshot); read the pre-modifier sample for its own input (SBS:553 reads `sampleSurface`, which would otherwise recurse); leave every column beyond rect + reach bit-identical. *Must not:* read the ledger or whether the site is realized; use the site rectangle as a shape. *Red:* `SiteFootprintTest.TheGeneratedGroundIsTheMapsGround` (generated chunks of hamlet 3, no realization: columns where the chunk top != the map's level; prints the count) and `.NoTreeStandsOnAParcel`; seam test in the `FloraMarginTest` shape. *Control:* a box away from every site hashes identically before and after. *Predictions:* the GROUND stage's cut + fill voxel count falls to near 0 on a map site once 8b lands (today's is recorded per site in `Plan::terrace`, SBS.h:146-150) - a number to write down per site before the run. *Pins moved:* every live record line of every site (ground, seats, gate counts may all move) and any chunk-hash pin over a site; the WorldForge plan hash should NOT move (the map is outside it, SBS.h:116) - to assert. *Numbers:* blend reach - NO SOURCE (the realizer's terrace skirt is 4 cubes, SBS:1252, itself unlabelled there; the road shoulder is 3 u, WG:1709). *Risks:* map bake time on first touch (O15: 0.13-3.26 s Release) lands on a generation worker and on the far mesher; O24 (fields) and O23 (rings) hang on this increment and are not designed.

**M6-9 - packaged L4.** *Contract:* a packaged `--test` build walked to one site shows the same object uuid set and counts as the editor on the same world, residents standing at their homes. *Red:* `PackagedGameHasTown` (PLAN:1098) - 0 objects. *Rig:* ONE hamlet, one seed, one approach per run, residents on; short runs only (memory). *Not in it:* 50 sites, evict x 100, the 200-lot city, the frame histogram as a gate - each a later, separate run. *Risk:* `CityLab` exists only as `docs\evidence\worldforge_v2\citylab_game.json`; no project directory was found.

### 6. Proposed decisions (PROPOSED - none ruled)

| # | Decision | Options, recommendation |
|---|---|---|
| D82 | Realized objects get a deterministic uuid from (plan hash, site, lot or stage, role, ordinal) | (a) as stated - recommended; (b) keep random ids and compare by (type, bbox) in the parity check |
| D83 | M6 realizes per SITE in three sliced stages (ground, lots, closure); "per lot" = ledger rows, refusal and resume, not triggering | (a) as stated - recommended; (b) per-lot triggering, which needs spurs, fences, sweep and gate redesigned per lot |
| D84 | In lazy realization the walkability gate is a RECORD: a blocked site stays standing, its row says blocked with the reason, nothing is removed. The refusing authority remains `worldforge_build` (pre-realize) | (a) as stated - recommended (there is no un-build: removal clears bbox cubes, POM:941, and restores no ground); (b) hide residents on a blocked site; (c) design an un-build |
| D85 | The "0 frames > 33 ms" gate | (a) measure per-unit times first (M6-5), then set the gate from the profile - recommended; (b) split the forge's stages into sub-units now; (c) accept a stated hitch per building |
| D86 | Resume reads the map STORED at plan time; a site is never re-planned once any stage has run | (a) as stated - recommended; (b) re-plan and require plan purity from the generator |
| D87 | The footprint modifier goes last and is split: flora gate, then ground | (a) as stated - recommended; (b) first, as the contract text orders it |

**New register rows proposed:** O44 - a refused or interrupted site's dirty chunks reach the DB on evict without their records (WFBS:183-184 vs CSM:519-521; read, not reproduced). O45 - the ledger is one JSON blob holding every site's map; per-lot writes and its size are unmeasured. O46 - a packaged game's loading of `placed_objects`, `locations` and lights from world.db was not found in the scaffold (NOT TRACED). O47 - `plan()` on the game loop at first approach (extends O3).

### 7. Summary

1. Order: M6-1 ledger rows -> M6-2 identity -> M6-3 core host -> M6-4 state through the ledger -> M6-5 budget + timings -> M6-6 trigger -> M6-7 commit / evict -> M6-8 generation modifier -> M6-9 packaged L4.
2. READY now: M6-1 (pure data, FLOW harness) and M6-2 (needs D82, which has an obvious default). M6-3 is ready as a headless increment.
3. NOT ready: M6-4 until D83 and D86 are ruled; M6-5's gate until D85; M6-8 until the map can be baked from generator fields alone.
4. D82 deterministic uuids - recommend yes; without it the contract's L4 parity check is unpassable.
5. D83 per-site stages with per-lot rows - recommend yes; per-lot triggering contradicts eight site-wide units.
6. D84 the gate records, pre-realize refuses - recommend yes; nothing can un-build a town.
7. D85 measure before gating frame time - recommend yes; a building is one 0.9 s unit on the plan's own figure.
8. D86 resume from the stored map; D87 the modifier last - recommend both.
9. No generation-side site modifier exists today, and no packaged-game or lazy test exists; both are greenfield.
10. Biggest risk: persistence atomicity - chunks save on evict while records, locations and the ledger save only at an editor checkpoint, so an interrupted lazy realization can leave buildings with no record and a ledger that says "pending", and the next visit builds on top of them.
