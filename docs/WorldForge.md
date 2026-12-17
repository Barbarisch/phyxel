# WorldForge — world-scale settlement & road planning

> **2026-10-14: V1 record.** The plan of record for what comes next is
> [`WorldForgeV2Plan.md`](WorldForgeV2Plan.md) (owner-signed). Its M0 already changed V1
> behaviour: the walkability gate BLOCKS a build (every morphology; `allow_unwalkable` overrides)
> and a blocked site is refused and not checkpointed; lot dressing (spurs, fences, props, paths)
> runs AFTER the buildings and skips refused lots; water columns are unbuildable; placement into
> un-generated terrain refuses; the era reaches every building; canopy margins and terrace/
> fence/path materials come from the biome and the tier program; the road-raster cap is loud.

**Status (2026-08-16): M0 + M1 + M2 BUILT and Release-L4-verified** — 37 unit tests
(red-before-green) across `WorldForgePlanTest` / `WorldForgeRecipeTest` / `RoadFieldSeamTest` /
`WorldForgeBuildFlowTest`+`WorldForgeLedgerTest`; live proof on the canonical test world:
roads verified voxel-by-voxel (gravel band scan at the planned centerline) and
`worldforge_build` realized **3/3 sites** (town 7 buildings + 2 villages, one lot failure
surfaced honestly), idempotent re-run, plan hash `5102375980102752933` stable across process
restarts, DB regeneration, and Debug/Release. **M3 (stress axis + TraversalProbe road walk)
remains.** Plan of record: `~/.claude/plans/compressed-twirling-star.md`; user decisions
settled 2026-08-16. ⚠️ Operational: verify builds on **Release** (Debug streams ~7 chunks/min
in forest and a full 48-slot generation queue mimics the recorded pump-death bug); never
teleport the player into unstreamed terrain — use `worldforge_focus`. Worldforge settlements
ship **without residents** in V1 (remote-site residents fall through evicted chunks and are
not persisted — `docs/StructurePipelineGaps.md` 2026-08-16).

WorldForge is the world-scale planning layer that sits between the hydrology bake and
per-column generation: it decides **where settlements go** (scored siting against
relief/water/biome), **how roads connect them** (slope-averse routing on the hydrology
grid), and — via the `worldforge_build` job (M2) — drives the existing
`SettlementBuildService` to realize each site. It fills the P8–P10 territory named in
`docs/structure-generation/StructureGenerationV2.md` at region scale (V1: 3–8 settlements
across a few km²).

## Architecture

```
WorldGenerator::rebuildCoarseModel()
  coarse model → hydrology bake (HydrologyMap/FlowField/WaterBodyIndex)
              → WorldForgePlan bake             engine/src/core/WorldForgePlan.cpp
                 = pure f(worldSeed, WorldForgeParams, heightAt, hydrology, biome probe)
                 immutable, shared_ptr → worker-generator copies share it (m_hydro contract)
        │
        ├─ M1: sampleColumn reads plan->roadAt(x,z) → ColumnSample.roadClass
        │      (the riverOrder pattern): road surface material + flora/fauna gates.
        │      Roads are a pure function of world position — seam-free, exist in
        │      never-visited terrain (WorldRenderV2 P-DERIVED).
        │
        └─ M2: worldforge_build async job → per site: residency focus → grounding →
               SettlementBuildService::plan(seed = site.seed) → ledger checkpoint.
```

Key decisions (user-settled 2026-08-16):
1. **Settlement realization = orchestrated bake job** (lazy on-stream-in is a later phase).
2. **Inter-settlement roads = generation-time field** (never runtime paving between towns).
3. **V1 scale = region** (3–8 settlements; the plan format must scale later).

Requires **`world.streaming: true`** — hydrology and the plan live on the streaming
generator. Heightmap-sourced and Flat worlds have no hydrology bake and therefore no plan
(surfaced as an error; logged gap).

## Params (`WorldForgeParams`, persisted in the world recipe)

Stored in `world.db world_meta["recipe"]` under `"worldforge"`; a **disabled block writes
no key**, so legacy recipe JSON is byte-identical
(`WorldForgeRecipeTest.LegacyRecipeDisabledAndKeyless`). game.json `world.worldforge {…}`
seeds the recipe on first load (presence implies `enabled` unless it says otherwise); the
stored recipe wins on every later load, like all recipe fields.

| Param | Default | Clamp | Meaning |
|---|---|---|---|
| `siteCount` | 5 | 3–8 | settlements to site |
| `regionRadius` | 2048 | 512–8192 | world units from the hydrology-region centre |
| `minSpacing` | 400 | 64–2·radius | hard minimum between site centres |
| `maxSpacing` | 1500 | ≥ minSpacing | soft: farther-than-this candidates score ×0.5 |
| `sitePins` | [] | — | user-pinned centres, seated verbatim first |

Clamps are echoed (the plan JSON carries the clamped params).

### Recipe-seed authority (prerequisite fix, shipped with M0)

`applyRecipe` now **adopts `recipe.seed`** (0 = unowned → keep the constructor seed), and
the loader re-reads `generator.getSeed()` before configuring streaming. Before this,
editing game.json's seed silently re-seeded an existing world — a drift the plan (keyed on
the world seed) could not survive. Pinned by `WorldForgeRecipeTest.RecipeSeedAuthority`
(shown red first).

## Algorithms

**Siting.** Candidates = hydrology cells (128 u production / bake-grid geometry generally)
within `regionRadius` of the region centre. Rejected outright: wet cells, cells below
`seaLevel+2`, cells on an order≥3 channel. Score =
`0.45·relief + 0.30·water + 0.25·biome`:
- *relief*: stddev of the full rendered surface over a 5×5 sample of a village footprint
  window, scored to 0 at sd 8 — the `analyzeSite` footprint-window-relief notion.
- *water*: distance to nearest channel (any order) or water-body bbox; 0.25 inside 40 u
  (flood plain), 1.0 to 300 u, exp decay (scale 400 u) beyond.
- *biome*: resolved surface material (with the generator's physical overrides): Grass*/Dirt
  1.0, Sand/SnowGrass 0.5, Snow/Stone 0.15, other 0.7.

Selection is greedy argmax with hard `minSpacing` / soft `maxSpacing`, deterministic
tie-break by cell index; pins seat first, verbatim. Tiers by score rank: best = town, next
two = villages, rest = hamlets. Non-pinned positions refine on an 8×8 grid of 16 u offsets
minimizing footprint relief (offsets that leave the region, get wet, or violate
`minSpacing` against the other sites' current positions are skipped —
`SitesRespectMinSpacing` caught exactly that drift). Site seed =
`WorldForgePlan::siteSeed(worldSeed, pos)` — the canonical settlement seed (closes the
"settlement seed is caller-supplied" gap; same derivation idiom as structure floorplans).

**Routing.** A* per site pair (≤28 pairs) on the bake-cell grid, 8-connected. Step cost =
`len · (1 + 15·grade)²` (grade = rise/run); standing-water cells impassable; +30 per
order≥3 channel cell (bridge-worthy crossing), +10 per order 1–2 cell (fordable creek),
+5 shore-adjacent (keeps smoothed lines off wet cells). Network = MST over pair path costs
plus any direct edge whose cost beats the tree detour by 1.4× (classic detour-factor
relaxation). Road class = min of endpoint tier ranks. Centerlines: cell path → 2 Chaikin
passes → 16 u resample → trimmed at each endpoint's footprint edge. Crossings: one record
per contiguous run of channel cells along the line, labeled with the run's max order.

**Road query.** `plan->roadAt(x,z)`: O(1) — an 8 u raster over the network bbox stores the
nearest segment index per cell (uint16 + class byte, ~3 B/cell, capped 2048² cells);
exact point-segment distance against that segment ±1 refines. This is the per-column hook
`sampleColumn` uses (M1).

**Per-class road spec** (grounded in `resources/settlement_program.json` street entries):

| class | name | material | width (cubes) | from |
|---|---|---|---|---|
| 1 | track | Dirt | 3 | hamlet (unpaved rural way; width = lane_width) |
| 2 | road | Gravel | 5 | village main street |
| 3 | highway | Cobblestone | 6 | town main street |

## Determinism contract

Same (worldSeed, params, terrain/hydrology inputs) → **byte-identical `toJson()`** and
`planHash()` (FNV-1a over the dump). There is deliberately **no process-wide plan
memoization** (unlike the hydro bake): the bake is ~100 ms and its identity depends on
biome tuning the `HydroBakeKey` cannot see — a wrongly shared cache is a worse failure
than a duplicate bake. This also makes `PlanDeterminism` (two independent generators) a
genuine comparison, not a shared-pointer tautology. During the bake the generator's own
plan pointer is reset, so biome probing sees no roads — the plan cannot feed back into its
own siting.

## API

| Route | Command | Notes |
|---|---|---|
| `POST /api/worldforge/plan` | `worldforge_plan` | pure preview bake; `{}` → the applied plan |
| `POST /api/worldforge/apply` | `worldforge_apply` | persist into the recipe; **refuses** if world.db has saved chunks unless `force:true`; applies LIVE (restreams the world, `live_applied` + `evicted_chunks` — shipped 2026-08-21, see "Live apply"); `restart_required` only when a live apply is refused (a build job is active / deferred DB loads pending) |
| `GET /api/worldforge/status` | `worldforge_status` | enabled/applied/hash/counts (+ ledger, M2; + `site_list` = the applied plan's sites with x/z/tier/surfaceY, 2026-10-14 — the ledger and job result carry ids only) |
| `GET /api/worldforge/map?step=4` | `worldforge_map` | ASCII map: `~` water, `r` order≥3 river, `=` road, `T/V/H` sites |
| `GET /api/worldforge/civ?step=2` | `worldforge_civ` | **WorldForge v2 M3a** (version-2 recipe + `worldforge.civ: true`): the continent-wide civ plan — per-tier targets vs counts, every site (x/z/tier/scores/pinned), refusals — and an ASCII map of the WHOLE macro sheet (`~` sea, `b` basin, `.` land, `+` hydrology-box corners, `C/T/V/H/O` city/town/village/hamlet/outpost, lowercase = abandoned (M3b, `civEpochs` > 0); one char per `step` macro cells). M3b adds per site `founded/peak/state/population/history[]` and `provinces[]`; M4a adds `corridors{routes[] {a, b, class, length_u, max_grade, cost, reused_fraction, polyline}, total_length_u, shared_cells, junction_cells, unroutable, refusals}` to both `worldforge_plan` and `worldforge_civ`, and the civ map draws `#` highway / `=` road / `-` track. The applied `worldforge_plan` response carries the same plan under `civ`; `worldforge_minimap` draws the civ sites (city magenta-red, outpost grey). **M4c (D31/D32, 2026-10-27)** — corridor-driven plans decide every crossing as a routing edge: recipe keys `bridgeMaxSpanU` (25, clamp 3..96), `bridgeSingleSpanU` (6), `pierSpacingU` (10), `fordMaxDepthU` (0.5 = the river/creek class split); each `roads[].crossings[]` carries `kind` (`ford` / `bridge`; `refused` never survives on a realized road), `width_u`, `depth_u` and for a bridge `span_u` / `bank_step_u`; `bridges[]` carries `span_u`, `pier_spacing_u`, `single_span_u`; `refused_demands[] {a, b, class, x, z, reason, bank_low_u, bank_high_u, rim_u, deck_u, span_a_u, span_b_u, tx, tz}` lists the corridor runs no crossable route could realize, with the numbers the last refusal was judged on (−1e30 where not reached) and the deck line's direction. A deck's OVERALL length (bank to bank plus the 2 u shoulders) must be within `bridgeMaxSpanU`; it sits 1 u above the lower bank, the channel's emitted rim and the water level along the span; the higher bank is cut and the lower filled within the bank limit `WorldForgePlan::bankLimit()` (8.4 u = the widest repose shoulder × repose), the approach checked 48 u along the road, else the crossing is refused and the demand re-routed (3×3 cells closed, 4 tries). The minimap draws a bridge as a white bar and a ford as a cyan dot. **M4b-4 (D33–D35, 2026-10-28)** — on corridor-driven plans a cut deeper than the bank limit (`WorldForgePlan::bankLimit()` 8.4 u) is an earthwork section: a dry-stone tier of at most `wallTierU` (recipe key, default 3, clamp 0..6) at the road edge, ⌈0.67 × height⌉ u thick, `Cobblestone` with a 2/3-height coping course set back one subcube on the road side; the column past it carries the rock face (`Stone`) up to natural − 8.4 u; the bank above stands at repose over the 12 u shoulder. A walkable line that would cut deeper than bank limit + `wallTierU` + `rockCutMaxU` (recipe key, default 36 = the Pisco Montano precedent, clamp 0..96) is a refused edge like a crossing: re-routed, else in `refused_demands[]` with the reason `a walkable line needs a cut face of N u at (x,z) ...`. `ColumnSample` carries `wallBaseY/wallTopY/rockBaseY/rockTopY/wallFace`; each `roads[]` entry reports `walled_u` (road length carrying an emitted dry-stone wall on either side), `rock_u` (an emitted rock face on either side), `section_u` (an earthwork section on either side: wall, rock or a repose bank where the face exceeds the bank limit), `deepest_cut_u` (the deepest FACE on the final profile), `deepest_cut_x/z` — all six reported, none hashed (the plan hash is identity; a census change moved an unchanged plan's hash once, 2026-10-29) — the lengths are the generator's own section function (`gradeBlendAt`) sampled at every road vertex on both sides at every band column, half a segment credited per end that carries the feature (checked against a 1 u walk of the emitted terrain: x0.99 walls, x0.99 rock, x1.00 sections — `EarthworkTest.CensusMatchesTheEmittedTerrain`; a vertex-vs-1 u consistency check of the same section function on one road, bounds 10 % / 25 % / 10 %). Version-1 plans are unchanged (pinned hashes) |
| `POST /api/worldforge/lazy` | `worldforge_lazy` | WorldForge v2 M6-6c: lazy realization ON/OFF (`{"enabled": bool}`, OFF by default; enabling again keeps the SAME realizer), `margin_u` (0..96, default 24) and `sample_stride` (1..32, default 4) read when it is created; replies with the realizer status (`margin_u`, `sample_stride`, `look_every_updates`, `above_u`, `below_u`, `active_site`, `started`, `outcomes`, `holds`) + `enabled`. A built site is checkpointed to world.db when it completes (voxels + placed objects + locations), so a restart reloads it - it is not rebuilt (stage-1 rehearsal, 2026-12-17); no MCP tool |
| `POST /api/worldforge/voxel_sum` | `worldforge_voxel_sum` | `{"min":[x,y,z],"max":[x,y,z]}` in world cubes, inclusive: an order-free hash over every SOLID 1/8 m voxel in the box (world coordinates + material NAME). Keys: `success`, `sum` (16 hex), `voxels`, `voxel_m` (0.125), `material_names`, `chunks_present`, `chunks_missing`, `min`, `max`. Same code in the editor and a `--test` game (`WorldForgeRuntimeHost::voxelSum`); no MCP tool |

MCP tools of the same names mirror these. All multi-settlement realization (M2) is an
async job — never `queueAndWait` (the 5 s window already loses single terrain-settlement
responses, `docs/StructurePipelineGaps.md`).

## Grounding notes (REASONED items — no direct historical dataset)

- Score weights 0.45/0.30/0.25, relief-sd cap 8, water bell 40/300/400 u: REASONED.
  Relief dominates because unbuildable sites refuse at realization; near-water-not-in-water
  is the classic siting driver.
- Slope aversion 15, crossing penalties 30/10, shore 5: REASONED via the implied detour
  horizon (a few dozen cells ≈ a few km at 128 u cells — bridges are normal; roads prefer
  fewer/narrower crossings).
- Detour factor 1.4: the classic route-directness threshold.
- Hamlet footprint 40×32: REASONED smaller than the smallest L4-tested village (80×48);
  village/town footprints are the L4-tested sizes (80×48, 140×60).
- Tier presets/materials/widths: grounded in `resources/settlement_program.json`.

## Validation (ValidationLedger rows pending)

`tests/core/WorldForgePlanTest.cpp` — L2 invariants on real bake output over a synthetic
dendritic-valley fixture (ocean outlet + inland lake + order-3 stem, self-checked by
`FixtureTerrainIsHydrologicallyViable`); all shown red against a stub bake first.
Determinism, siting invariants (dry/spacing/region/clamp), connectivity (union-find),
roads-avoid-standing-water, continuity, crossings, pins, roadAt, honest degradation
(all-ocean region → 0 sites). `tests/core/WorldForgeRecipeTest.cpp` — recipe round-trip,
legacy byte-identity, seed authority (red first), generator wiring determinism.

## M3 stress results (2026-08-17) — MILESTONE COMPLETE

Live (Release, `WorldForgeStress` project, 8 sites / 2048 u): **8/8 sites built** (town 8
buildings + villages 4 & 10 + five hamlets; 4 lot failures surfaced honestly; 40,953 job
units), idempotent re-run queued 0, live plan hash == the unit-test bake's hash.
**Delete-DB voxel identity:** the canonical world's DB was deleted and regenerated (4th
independent generation); the road cross-section scan matched 2026-08-16 **cell-for-cell (88/88
Gravel columns identical)** — the only delta was 9 corner columns unloaded during the earlier
mid-streaming scan (coverage, not content). Remaining niceties: a full TraversalProbe
agent-walk (width/obstacles) — the 1 u step-profile below covers grade; road-arrival street
orientation (logged gap).

### Stress measurements (`WorldForgeStressTest`)

- **8 sites / 2048 u radius (V1 maximum, canonical seed):** all 8 seat with every pairwise
  invariant intact (spacing/dry/connectivity); tier mix 1 town + 2 villages + 5 hamlets;
  18 roads, bake 285–365 ms (over the 250 ms target, under the 1 s test bound — noted);
  plan hash `8322367767805600407`, byte-identical across independent generators.
- **Mountains world (seed 424242, 8 sites):** seats all 8 honestly on genuinely dry,
  non-river land; 10 roads.
- **Road walkability (draped roads, measured at 1 u steps along every centerline):**
  canonical world **0/1320 steps unclimbable (0.0%)**; mountains world **45/6496 (0.69%)**.
  *(Re-measured 2026-10-14 on the post-grading code (grading shipped 2026-08-20): canonical
  1/1440 = 0.069 %, mountains 31/6722 = 0.46 % — `docs/evidence/worldforge_v2/f7_baseline.json`.)*
  The slope-averse router does most of the grading gap's work — the gap stands (those 45
  steps are real cliffs a character cannot climb), but V1 roads are ~99.3% step-walkable
  even on mountain terrain. Bounds pinned at 6% / 50% so only real regression fails.

## Bridges — V1 SHIPPED 2026-08-17 (placer #44)

Every order≥3 crossing bakes a `WorldForgeBridgeSpan`: endpoints marched off the
**carve-accurate** channel onto the banks (3 consecutive dry 1 u steps + 2 u shoulder), flat
deck at the higher bank's REAL `surfaceY`. `ColumnSample.bridgeDeckY` makes `generateChunk`
emit a Wood plank deck — the one thing generation ever places above the surface, pure
per-column like the road field. Crossing DETECTION also moved to the warp-accurate
`channelAt` at 2 u steps: the raw `FlowField` cell line sits ~a channel-width off the carved
bed, and 16 u point sampling straddled the ~5 u channel — **both defects caught red** by
`CrossingsGetBridgeSpans` / `BridgeDeckEmittedOverOrder3Channel`. L4: the deck scanned
voxel-by-voxel spanning a carved gorge on the canonical seed (68 Wood cubes, 5 wide, banks
met flush at y=65 over a bed at y≈52) + in-ravine screenshot; `BridgeVis` project pins the
scene. **Note: adding bridges to the plan JSON changes every plan hash** — existing
realization ledgers correctly flag stale on re-run (the designed drift guard).
**Railings + piers SHIPPED 2026-08-20:** deck-EDGE columns (true lateral distance in
`(halfWidth-1, halfWidth]`, span INTERIOR only) raise a 2/3-voxel WoodPlanks subcube
parapet at `deckY+1` (the creek-bed-shelf pattern — sub-voxel per the detail rule); spans
≥ 2× `kPierSpacing` (24 u) get solid Stone piers from the carved bed to under the deck at
interior stations every ~12 u, and pier columns emit NO water span (the pier displaces the
water). Both derived per query in `bridgeAt` — **no baked data changed, plan hashes are
unchanged** (the mountain fixture re-baked to the identical pre-pier hash), so existing
ledgers stay valid. Red-first: `BridgeRailsGuardDeckEdgesAndPiersReachTheBed` (≥80%
edge-rail coverage per side, zero walkway intrusions, physically a 2-subcube-tall shelf
and not a full cube) + `BridgePiersStandSolidOnALongSpan` (solid at EVERY level, mountain
8-site fixture). The walkway-intrusion assertion caught a real defect mid-implementation:
clamped segment distance wrapped the rail band around the span endpoints as an arc — a
parapet ACROSS the bridge entrance; rails now use unclamped lateral distance.
**L3 agent walk + abutment ramps SHIPPED 2026-08-20:** `BridgeCrossingIsAgentWalkable`
(the M3-owed L3) drives a TraversalProbe character-box bank-to-bank over the deck (1-cube
hop, the M3 climbability bound), a STRICT walker (engine auto-step only) end-to-end
between the parapets, and a sensitivity control that overlays a parapet-height wall
across the walkway and must break — proving the test can catch a rail intrusion. Two
emission changes fell out: (1) the deck used clamped segment distance, which grew a
floating ~2.5 u deck DISC beyond each endpoint — decks are now strictly span-interior;
(2) span ends whose bank sits genuinely below the deck get a stepped Stone **abutment
ramp** (1 cube per 2 u, ≤ `kRampLength` 8 u, filled only where the ramp line clears
terrain) so the deck is mountable ALONG THE ROAD LINE — pinned by
`BridgeAbutmentRampStepsTheLowBankUp` on the mountain gorge fixture (red with
kRampLength=0), since the canonical fixture's "low bank" is a one-column lip under the
deck end where no ramp applies. Provenance note, recorded honestly: the crossing test's
first red was a TEST bounds bug (vertical bound below the approach terrain), not the
mount step — the agent crosses even without the ramp by detouring over bank terrain; the
ramp's own test is what pins the feature. Ramps/rails/piers are all query-derived: plan
hashes unchanged throughout (mountain fixture re-baked identical).
Still open (logged): channels wider than 96 u get NO deck (surfaced in the bake log, never
a half-bridge), decks are flat (no arc), parapets have no openings/posts rhythm.

## Live apply + the world minimap — SHIPPED 2026-08-21

**Live apply.** `worldforge_apply` on a world with NO saved chunks now applies the plan
LIVE: `ChunkManager::restreamWorldLive()` stops the async gen workers (their private
generator snapshots are stale; fresh copies are re-taken from the live generator on the
next pump), evicts every resident chunk through the deferred-deletion teardown — dirty
chunks are **discarded, not saved** (saving them persisted old-plan content that reloaded
as stale islands) — clears the surface-band and evicted-LOD caches, and the far-terrain
mesher re-configures its private generator copy. The pump re-streams the world under the
new plan; the recipe write makes it durable across restarts. Guards: an in-flight
`worldforge_build` (it holds a RAW plan pointer for its whole job — re-baking under it is
a use-after-free) and a draining boot DB backlog. Saved-chunk worlds keep the honest
refusal / `force` + restart_required path. Pinned by `WorldForgeLiveApplyTest` on the
real async streaming pipeline: a bare apply provably changes nothing resident (the old
restart rationale, now a regression guard), the restream picks up the new plan, and the
re-streamed surface matches a fresh generator column-for-column.

**Minimap** (`worldforge_minimap` command, `GET /api/worldforge/minimap`, MCP tool): a
PNG world map rendered pure from the generator (`sampleSurface` per pixel — the whole
planned world, chunk residency irrelevant): biome-colored terrain with NW hillshade,
depth-shaded water and rivers, roads (centerline-marked at coarse zooms where a 5 u road
is sub-pixel), bridge decks, tier-colored site markers (red town / orange village /
yellow hamlet), and a camera cross. 384 px over the full 32 km region samples in ~1.3 s
on Release. Params: `px` (64–1024), `x`/`z`/`radius` window, `filename`.
⚠️ API response strings must be ASCII — an em-dash literal compiles to CP-1252 0x97 under
MSVC's ANSI source charset and poisons the whole JSON dump (the recorded mojibake gotcha).

## Road grading — SHIPPED 2026-08-20 (supersedes both the drape gap AND the abutment ramp)

Every road bakes a **slope-limited grade profile** (per centerline vertex): the lower
envelope of the real emitted surface with ascent capped at `kMaxRoadGrade` (0.5/u) in both
walk directions, junction-reconciled (where two corridors overlap, both profiles take the
lower height — the emitted surface is single-valued, so disagreement was a measured 2-cube
step at a mountain junction), then clamped to **two-sided bridge-deck pins**: vertices
between the banks sit exactly at deckY, with a fill cone (max) raising low banks and a cut
cone (min) lowering high rims, both at the grade limit. `sampleColumn` pulls corridor
`surfaceY` to the interpolated profile (3 u shoulder blend; carved channels / below-sea /
standing-water columns never grade) — cut and fill both fall out of moving `surfaceY`
before emission. **The same-day abutment ramp is REMOVED** — deck pins subsume it (once
grading lifts an approach, the ramp condition never fired). Invariant, pinned red-first on
the steepest fixture (`GradedRoadsAreStepWalkableOnMountains`, Mountains 424242 8-site):
consecutive 1 u centerline walk-surface steps (graded ground, or deck over a channel)
never exceed 1 cube — progression 45 tall steps ungraded → 3 (short-span pin miss +
junction disagreement) → 1 (high rim 5 above deck) → **0/6656**. planHash changes (roads
carry a grade summary in toJson): pre-grading ledgers correctly flag stale. **L4 look
(Release, BridgeVis fresh-streamed):** the roadway descends its slope as evenly spaced
1-cube terrace steps between grass-bank shoulders — an engineered cutting, not draped
terrain — `docs/evidence/road_grading_{terraces,cutting}.png`.

## Known gaps (V1) — reconciled 2026-10-14

> **Superseded as a roadmap by [`WorldForgeV2Plan.md`](WorldForgeV2Plan.md)** (owner-signed
> 2026-10-14). This section only records what V1 did and did not do; the V2 plan says what comes next.

Resolved in V1 (sections above): **road grading** (2026-08-20), **live apply** (2026-08-21),
**roads at distance** (far tiles repaint road material; bridges still pop in — V2 M7).

Still true of V1 (carried into the V2 plan):
- **Road-to-street fusion**: roads stop at the settlement footprint edge; every arriving route
  becomes a street spur only in V2 M4/M5 (M0 registers every arriving road as a spur).
- **Heightmap/Flat worlds**: no hydrology bake → no plan (V2 M1 gives them a trivial sheet).
- **Lazy realization on stream-in**: V1 is the orchestrated build job (V2 M6 retires it — owner
  decision D6).
- **Preview feedback**: a preview on a world with an applied plan can deviate microscopically in
  biome scores near existing roads; fresh bakes reset the plan first.
- **Clamps**: 3–8 sites, 512–8192 u radius, 3 tiers, 128 u routing grid, 96 u bridge horizon,
  grade cap 0.5 — all retired by V2 M3/M4 (grade cap is a MISMATCH against every source, V2 §10).
- **Residents**: worldforge sites build with `residents:false`; the editor's `ResidentSpawner`
  spawns them from persisted locations on load.
