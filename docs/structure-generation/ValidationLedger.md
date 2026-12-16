# Validation Ledger — structure-generation placers

The forward-looking map of **what validation each placer owes vs. what it has**. Complements
`BuildKnownIssues.md` (bugs found) — this tracks the *depth of proof* per placer so validation is a
planned, prioritized deliverable, not an afterthought. Standing rule (see `README.md`): a placer is
not "done" until its **current layer ≥ required layer**, proven **red-before-green** and confirmed
by the `solution-auditor`.

## How to read a row

- **Required layer** — set by what the output is *used for* (the ladder below), not by effort.
- **Current layer** — what real validation exists *today*, each cited to a test (so it's auditable).
  `L0` = none.
- **Score** = `USED + SILENT + SCALE` (0–2 each, max 6) — the priority. Higher = validate first/deepest.
  - **USED** 0 decorative · 1 occupied/seen · 2 traversed/operated by a character
  - **SILENT** 0 loud/visible failure · 2 invisible until use
  - **SCALE** 0 fixed · 2 stacks/repeats/crosses a boundary
- **Gap** — the action to close `current → required`, i.e. the red test owed.

### Layer ladder
`L1` artifact exists/right shape (realizer + `occupiedMicro`) · `L2` structural invariant measured on
the real output (no overlap, continuous, fits, clearance — `BuildingProgramValidator`, canvas scans) ·
`L3` functional agent simulation (`TraversalProbe` — a character can *use* it) · `L4` live-engine runtime.

> ⚠️ **The ladder has a hole, opened 2026-08-28: no rung asks whether the emitted object is
> REGISTERED with the engine system that gives it its function.** That is why row 09 `place_doors`
> reads "L3 ✅ met" while nothing in the world can open a door — L3 measures whether the character
> box fits through the hole, and a hole passes. The missing axis is **W (wired)**: *after a build,
> query the owning manager and assert the object is in it.* Until W rows exist here, treat every
> "L3 ✅" on an object that is supposed to be OPERATED (doors, windows, seats, containers, gates)
> as unproven on that dimension. Backlog + evidence:
> [`../FunctionalWiringBacklog.md`](../FunctionalWiringBacklog.md),
> [`../StructurePipelineGaps.md`](../StructurePipelineGaps.md) § 2026-08-28.

### Build status (from the placer specs): **D** done · **P** partial · **M** not-built.

## Realized-defect detectors (the "no shitty building passes validation" layer, 2026-06-28)

Validation-FIRST response to a batch of crude visible defects: build the DETECTOR (proven red on real
output, with teeth) before touching any generator. `RealizedStructureValidator` (+ `MicroCanvas::materialAt`),
`RealizedStructureValidatorTest` (17 tests):
- **V1 roof-eave-flush** — ✅ REAL (auditor-confirmed): fires on a realized cottage — the realizer's
  `eaveSub = ceil(ceilTop/3)` rounding leaves a **1-micro air row** between the wall/ceiling top and the
  roof (the visible hover). `maxGapMicro=0` (a roof must touch its support).
- **V3 material-monotony** — ✅ REAL: fires on the all-Wood shell (one material >70%).
- **V4 material-plausibility** — ✅ REAL: fires on `bed_single` (21 Sand + 170 Sandstone bedding voxels).
- **V5 footprint-diversity** — detector valid + teeth, but the "all-rectangles" *defect was a STRAWMAN*
  (solution-auditor): `pickBuildingVariant` ALREADY assigns ~1/3 "L" plans, so the settlement generator
  varies (detector passes on it). The all-rect town the user saw came from hand-placed INDIVIDUAL builds
  (footprint_shape unset → rect) — the narrow real finding the detector flags.
- **V2 chimney-hearth contiguity** — ✅ REAL (teeth): chimney from the hearth FLOOR (old) flagged for
  diving through the firebox; resting on the hearth TOP (fixed) passes; floating above flagged.
- **V6 sign clearance / projection / door-head** — ✅ REAL (teeth): `checkSignClearance` fires on a sign
  hung below 8 ft grade clearance, on one projecting past the 48 in cap, on a below-grade sign, AND
  (door-head param) on a board whose bottom is below the lintel (distinct from the grade rule — a 24-micro
  board clears 8 ft but fails a 27-micro lintel). `RealHangingSignProjectionWithinCap` parses the real
  `hanging_sign.voxel` (projection 7 ≤ 11). **Wired as a GATE** in the v2 handler `place_signage` (#47):
  a failing check SKIPS the sign and reports `signage_skipped` — never silently places a bad one
  (solution-auditor caught the original log-only rubber-stamp + the latent below-lintel-on-roof-cap case;
  both fixed, runtime-confirmed "above lintel 4 micro").
> These are RED gates today (the generators genuinely produce the defects V1/V3/V4 catch); the fixes
> (eave-flush realizer, material palettes, cloth bedding) are the green phase, tracked per defect.

## The validation harness (the sign-off instrument)

`tests/core/BuildingHarnessTest.cpp` runs the pipeline across a **corpus** (1/2/3/5/10 stories,
small→large footprints, switchback & straight stairs, slab/crawlspace/basement) and prints a per-layer
PASS/FAIL **matrix** + a pass rate — the number you sign off on. It carries NEGATIVE CONTROLS
(stairless multi-story → unreachable; sealed room → unreachable; generated layout with doors
stripped → unreachable) so the checks have teeth. **Current:
17/20** (only the three controls fail). Layers: `build` (L1), `floors` (L2 room-has-floor), `reach`
(L3 every floor reachable), `rooms` (L3 every room reachable from the entrance — `n/a` for single-room
cases, not a false "ok"). All L3 via `TraversalProbe`. The `rooms` layer (auditor-PASS, red→green)
immediately caught + drove the fix of a real bug: **interior doorways were impassable** (the carve
left a ~1-micro wall sliver) — now fixed. Later placers ADD cases + layers (furniture/KI-2, finer
floor scan, paths…).

> Note: the harness moves several rows' *current* layer up — multi-story **reach (L3) and floor
> continuity (L2) are now corpus-validated**, not single-test. The status (D/P/M) column below is the
> stale placer-spec tag; trust *current layer* + the harness.

---

## Building-scale placers (01–37) — the live set

| # | placer | status | required | current (cite) | score U/S/Sc | gap / red test owed |
|---|--------|:--:|:--:|---|:--:|---|
| 01 | analyze_site | P | L2 | **L2+L4** ✅ (`SiteAnalysisTest`: buildability = footprint RELIEF; classes asserted on synthetic fixtures + **real Perlin/Mountains terrain** (98% vs 60% buildable); relief=0 red-confirmed. **LIVE (L4):** `build_settlement` terrain mode via runtime `groundTopAt` ChunkManager scan — FLAT world `buildable=1.0` vs HILLS `buildable=0.926` (live log), auditor PASS) | 0/2/1 = **3** | ✅ met + glue live |
| 01b | seat_structure (settlement) | P | **L4** | **L4** ✅ (terrain-mode per-building seating `by=groundTopAt(centre)`; **recorded red-before-green** seating invariant `|seatY−ring_median|≤2`: RED `seat_flat` terrain-blind max dev 3.0 FAIL, GREEN max dev 1.0 PASS, same plots; `scripts/verify_terrain_seating.py`, evidence in `scripts/seating_evidence/`) | 1/2/1 = **4** | ✅ floor seats on local ground. Owed (Phase 3): cut/fill flush across footprint (slope corners can clip/float) |
| 02 | prepare_pad | M→P | L2 | **L2** (`PlanPadLevelIsMedian` + runtime cut/fill) | 1/2/1 = **4** | ✅ met (median-seat); add a footprint-leveled invariant |
| 03 | place_foundation | P | L2 | L1 (no test) | 1/1/1 = **3** | L1→L2: supports full footprint, correct depth, no gaps |
| 04 | place_floor | P | L2 | **L2** (`FloorIsContinuousOverFootprint`) | 2/2/1 = **5** | mostly met; gate "holed only at the stairwell" |
| 05 | generate_room_layout | M | **L3** | **L3** ✅ (typology-driven purposed rooms + **NON-RECT winged layouts**; `RoomLayoutTest` tiling/bays/purpose→furniture + `TypologyHouseTraversalTest` (walks service→hall→solar, sealed-door teeth) + **`WingedLayoutTest`: L-plan union is non-rect (notch uncovered), connected, realized L-house walkable wing-to-wing + notch has no floor**, auditor PASS) | 2/2/1 = **5** | ✅ real walkable houses, now incl. **L-plan non-rectangular footprints** (`generateWingedLayout`, `footprint_shape:"L"` → runtime L-house verified: notch empty by voxel-query + screenshot). Remaining: T/U/cross shapes + per-wing gable roof (non-rect roof is flat cap today); multi-story; settlement variety wiring |
| 06 | place_exterior_walls | P | L2 | **L2** (`WallsAreThinNotFullCube`,`ExteriorWallExists…`) | 1/1/2 = **4** | met-ish; gate no-gap continuity across chunk seams |
| 07 | place_interior_walls | P | L2 | L1 (`NoInternalVoxelOverlap` covers overlap only) | 1/2/1 = **4** | L1→L2: partitions don't *seal* a room (would make it unreachable) |
| 08 | cut_openings | **D** (ext doors/windows FRAMED — finish_forge P1, 2026-07-05) | L2 | **L2** (`FinishForgeTest`: jamb/lintel/proud-sill invariants red-before-green + clear-passage guard; `FrontDoorIsCarvedThroughTheWall` re-pinned to the clear span) | 2/2/1 = **5** | interior casings/reveals → finish_forge P3 |
| 09 | place_doors | M | **L3** | **L3** ✅ (`DoorPlacerTest`: gate-min door walkable + sealed/cat-flap teeth; ties door_too_short to head-room on real voxels, auditor PASS) | 2/2/1 = **5** | ✅ met — character-box passes the carved opening; gate ⟺ physical passability |
| 10 | place_windows | P | L1 | **L2** ✅ for autofilled typologies (`OpeningsLayoutTest` 2026-07-06: red-before-green — windows now GENERATED per the grounded room_program.json spec (count 0–2 front-wall, NOSAS/Herefordshire; size 1×1 cube STYLIZED-labeled, NEEDS-RESEARCH), on every story, byre excluded; `AutofilledOpeningsAreCarvedThroughTheRealWall` links portals→real carved voids on the realized canvas; framing itself = FinishForgeTest L2. Cross-passage door pair shipped in the same increment — see 09/20 + FinishDetailPlan findings 1+2. **2026-07-09 — WINDOW INFILL ✅ L2:** open-air holes are gone — every window carries the GROUNDED infill (`WindowSpec.infill`, default "shuttered": glazing unaffordable pre-1558, croft source; threaded WindowSpec→ProgPortal→realizer→`assembly_plan.openings[].infill`). Realizer paints plank shutter leaves (JOINERY wood even on stone walls): CLOSED = 1-micro leaf in the clear reveal, OPEN = panels folded back on the facade (deterministic per-opening hash mixes both); "glass" paints a Glass pane (mechanism proven; no typology declares it yet — manor_hall has NO windows spec). `WindowInfillTest` 3 tests, geometry + glass proven RED against the pre-infill realizer (stash-repro). L4: live village windows show closed leaves / open reveals; plan metadata carries "shuttered") | 0/0/1 = **1** | OWED: grounded window SIZE (Brunskill/HEAG102/Weald & Downland — the 1×1 cube is a disclosed placeholder); middling/shopfront dims (Pantin); sill height (the ~1-cube sill = CONVENIENCE, no source); a GROUNDED manor_hall windows spec incl. glazing (Stokesay part-glazed pattern) so "glass" gets real content |
| 11 | place_ceiling / intermediate_floor | P | L2 | L1/L2 (`CeilingAndRoofExist…`) | 2/2/2 = **6** | inter-story floor continuous + holed at the stair, **per story** |
| 12 | place_stairs | D | **L3** | **L3** ✅ (`AgentCanClimbSwitchbackToTopFloor` + gate + clearance; **M2 2026-08-07 `StairFallShaftTest`**: sp.ok HONORED — a failed plan no longer cuts a fall shaft or silently seals the upper story (it was doing BOTH: the realizer never read `StairPlan::ok` and pushed a StairRecord for unbuilt stairs); one bounded repair with the alternate form in the same well, else the SHELL REFUSES; stairwell-perimeter GUARD CURBS (8-micro ≈ 0.89 m, IRC R312.1.2) emitted from the drop invariant, entry-gated at stacked-well flight mouths so circulation survives (3-story straight reach re-proven); `maxStepMicro` = shared `kCharacterStepUpMicro`, no more realizer literal; StairRecord.form = the form actually BUILT) | 2/2/2 = **6** | ✅ met, no longer overstated: the old “EXEMPLAR” verdict covered only “agent climbs a well-formed switchback” and hid the silent-failure paths. OWED: mid-flight side HANDRAILS (curbs guard the shaft only), validator riser still assumes floor thickness 3 (realizer uses floorTopByStory), L-shaped/newel forms, cellar down-stair (#35), layout-aware well siting (M6) |
| 13 | place_roof | P | L2 | **L2** ✅ for gable (`RoofForgeTest` 2026-07-06: slope-surface step metric on the real canvas — adjacent micro columns ≤2 micro, was 12 at 50° cube-stepped; + coverage + eave-flush guards; red-before-green, auditor PASS incl. independent revert/re-apply reproduction; `VoxelCountIsReasonable` budget respected via subcube-snapped underside) | 0/0/1 = **1** | **Hip DONE 2026-07-06** (`HipRoofSlopesUpFromAllFourEaves` red "35 vs 35" on the flat fallback → green; height = dist-to-nearest-edge × pitch/3, micro-stepped, subcube-snapped underside; auditor PASS incl. independent disable→red→restore→green repro + L4 re-run: stone_manor bboxes rose to y-max 23/22). OWED: eave **overhang** (style `roof.overhang` 0.4/0.6 m) not rasterized; shell thickness grounding (thatch coat depth NEEDS-RESEARCH — currently the legacy pitch+1-subcube vertical depth); L2 scan of PLACED chunk voxels (drop-proofing, same as chimney); non-rectangular (L-shape) footprints still get the flat cap |
| 14 | place_chimney | **D** | L2 | **L2** ✅ (`ChimneyIntegrityTest` — measured on the REALIZED CANVAS, not on a planner's return value. **F1** the flue is CONTINUOUS AIR from firebox to cap, proven by a FLOOD FILL through air (the retired `ChimneyPlannerTest` sampled a column, so it could not see that the stack rested on a SOLID template mantel — there was no fire-to-flue path at all); **F2** clears the ridge measured on the same shell WITHOUT a chimney, by the grounded ≥2 ft (`HearthForge::kRidgeClearanceMicro` = 6 micro, IRC R1003.9, pinned ≥ the 0.610 m floor); **F3** solid masonry ring at every course + open flue inside it; **F4** an upper floor slab YIELDS to the flue (control: intact slab one cell outside the stack); **F5** a stack that would rise through the middle of an upstairs room REFUSES the shell (control: against a wall it builds). RED PROVEN BY MUTATION (the old stamped path no longer exists to fail): throat removed → F1 fails; flue carve skipped → F1/F3/F4 fail; clearance 6→3 → F2 fails; F5 stays green throughout. Plus `HearthForgeTest`: body dims vs the `object_dimensions.json` canon, stack fits its body, siting pose == the furnish pass's pose field-for-field, determinism + idempotence, stack column reserved upstairs) | 0/0/1 = **1** | ✅ The placer MOVED INTO THE SHELL 2026-08-10 (`HearthForge`, [`../ChimneyForgePlan.md`](../archive/structure-generation/ChimneyForgePlan.md)): hearths are sited by the floorplan as program fixtures, and body + stack are painted into the `MicroCanvas` at realize time — so the pass DISPLACES NOTHING (was ~600 cells/tavern) and the canvas detectors can finally see the chimney. The old OWED item ("an L2 scan of the PLACED chunk voxels") is RETIRED: there is no separately stamped artifact any more, the stack IS the shell. STILL OWED: firebox-area + stack-wall-thickness grounding (`GroundingGaps.md` #6/#7); roof-penetration flashing; SMOKE VFX (the plume); the hearth TYPOLOGY family (inglenook / stone / brick by style) — archetype sheet first |
| 15 | place_trim | P | L1 | **L2** ✅ for quoins (`TrimForgeTest` 2026-07-06, increment A: proud-corner + long-short-alternation metrics on the real canvas, red-before-green "0 vs 4", auditor PARTIAL→gaps closed — corner-adjacent-window interaction + narrow-footprint stress tests added at its request, grounding reconciliation note added to TrimGrounding.md; no-flag guard proves no relief invented on plain styles; L4: stone-style bboxes grew by the proud shells — growth is per-side where quoins spill past the footprint, NOT uniformly all four sides — while timber_cottage stayed byte-identical across every run) | 0/0/0 = **0** | OWED: exposed timber framing (needs a daub/plaster infill material — MaterialTextureNeeds), plinth course + string courses (projection dims NEEDS-RESEARCH), eave cornice/fascia, the facade-relief metric across the WHOLE facade (quoins alone move it little), L-plan corners (P2.6) |
| 16 | place_furniture | D | L2 | **L2+** ✅ (KI-2 + footprint-aware + **MICRO-PRECISE no-clip**: pieces no longer snap to cubes — `spawnTemplateMicro`/`placeTemplateMicro` re-rasterize each piece to the micro grid at `microWorldPos` (inset off EVERY abutted wall via geometry-derived `backDir`, on the exact walkable surface). `MicroPlacementOverlapTest` scans real shell `occupiedMicro`: inset = 0 wall overlap, naive cube placement >0 (teeth); caught + fixed a corner perpendicular-wall clip (63→0). +z facing now VERIFIED: all directional assets z-high-front via `mirror_z` (fireplace/counter/bar/back_bar/forge), runtime-confirmed. both auditors PASS). **Increment C (refactor #2, 2026-07-02): settlement furniture-defect batch → 0** on the deterministic 5-house settlement (was 4 chest_facing + 4 drops): (1) **registered-bbox accuracy** — `placeTemplateMicro` now registers `computeMicroPlacedBounds` (mirrors `spawnTemplateMicro`'s micro-AABB+rotation+worldMicro+floorDiv) so reservation==registration==render incl. the sub-cube micro-spill (`PlacedObjectBoundsTest`, teeth; live chest bbox z23-24 matches render); (2) **chest facing** — `gen_chest` was the lone directional asset with NO `mirror_z` (clasp authored at z=0/-Z), so every chest opened into its backing wall; added `mirror_z()`+hinge `front_top` (clasp→+Z), chest_facing 4→ (see C); (3) **over-inset DROP bug** — furniture inset used raw `lround(exterior_wall*9)` (=27 for a stone_keep 3.0 m wall) while the realizer CLAMPS walls to [1,9] micro (`thicknessMicro`), so pieces were inset 3 cubes off a 1-cube wall and their reserved span spilled out of narrow rooms → dropped; now inset = `thicknessMicro(exterior_wall)`; 4 drops→0 (`ThicknessMicroClampsToOneCube` + `OverInsetExtTDropsPieceThatClampedInsetPlaces`); (4) **room norms** — chest prefers the wall opening into the room's longer axis + scans offsets MIDDLE-OUT to avoid corner-abutment (clasp clear); bench SEATS at the table via `placeNear` (footprint touches the table when the surround is free; nearest-free-slot in cramped rooms, recovering the drop) — 3 red-before-green `FurniturePlacerTest` cases; (5) **detector** `checkChestFacing` refined from "back must face the single nearest wall" (false-positive on corner/narrow rooms) to "clasp opens toward a wall NEARER than the back" (fires on a genuinely backwards chest, passes a corner chest opening into the room — `ChestFacingDetectorHasTeeth` corner regression guard). **V8 re-audited:** chimney still centers on the (now render-accurate) hearth bbox — Bricks stack at x51,z2 dead-centre on the rotated fireplace_4 (x51,z1-3), 0 chimney errors. solution-auditor: 5/6 claims REAL first pass; the bench test was re-done to real red-before-green (gap 2 wall-packed → gap 1 touching). Caveats: the over-inset unit test pins `furnish`'s extT-sensitivity (the actual 1-line fix is in `Application.cpp`, proven by the settlement 4→0, not a unit test); `fence_along_cliff` (1) remains but is a terrain/terrace issue orthogonal to furniture. | 1/2/2 = **5** | ✅ bbox-accuracy + chest-facing + drops + room-norms FIXED (red-before-green; settlement furniture defects 0). Remaining: surface-clutter pass not yet micro-precise; spawned-object↔object overlap scan; `placeNear` bench seating picks first-nearest slot (diagonal-adjacent, not always the front-of-table cell) |
| 17 | place_fixtures | P | L2 | L2 (mount heights + tiered recipes unit-pinned; L4 tavern run) | 1/1/1 = **3** | wall/ceiling mounts grounded (FurnitureMountTest); recipes data-driven + wealth-tiered (RecipeDataTest) |
| 16a | furniture_asset_coverage | D | L2 | **L2** ✅ (`FurnitureCatalogTest`: every emittable type maps to a loadable template; teeth + on-disk L2 + red-first chest gap, auditor PASS) | 2/2/2 = **6** | ✅ **silent-drop killed** — `FurnitureCatalog` single source + `validateFurnitureCoverage` flags missing assets by room (`asset_gaps`), not a buried skip count |
| 16c | furniture_dim_conformance | D | L2 | **L2** ✅ (`FurnitureConformanceTest`: per-asset dims vs `object_dimensions.json` canon ±tol; no vacuous "ok"; real audit now pins all 20 tracked types, auditor PASS) | 1/2/1 = **4** | ✅ **regenerate-list** — `checkFurnitureConformance` flags drift/no_metrics/no_canon/no_checkable_dims. Current: 0 of 20 non-conforming ([`AssetConformance.md`](AssetConformance.md)). Remaining: +z-axis caveat; runtime/MCP surface |
| 16b | fixture_semantics (session-edit step 1) | D | L2 | **L2** ✅ (`FixtureLabelTest` ordinal red→green + `PlacedObjectMetadataTest` persistence round-trip, auditor PASS) | 2/1/2 = **5** | ✅ each fixture tagged `metadata.fixture`={structure,room,purpose,purpose_index,type,story} + returned in `response.fixtures` — addressable ("2nd bedroom's bed"). Next: 16c `adjust_furniture` intents |
| 18 | place_lights | **D** | L1 | **L2** ✅ (`LightingPassTest` + L4) | 0/1/1 = **2** | ✅ **CLOSED 2026-08-08 (StructureForge M5)** — was the furnishing tier's only L0 row. Lamps were `glow`-material props that self-lit their own voxels and illuminated NOTHING (zero engine point lights from structure gen; a "lit" tavern was black at night). Now the lighting pass registers a REAL point light per emitting fixture — candle_stand / wall_lantern / chandelier **and the hearth fire** — at its flame height, through a `Deps::addPointLight` callback (core must not link graphics/). `lights_registered` + `dark_rooms` reported. L4: generated tavern registers a chandelier (1.00,0.72,0.42 @ 2.6, r 9.0) and a hearth fire (1.00,0.62,0.32 @ 2.0, r 7.5) — verified via `list_lights`. GROUNDED: flame colour (~1700–1850 K) + relative brightness by candle count. OWED: light PERSISTENCE (LightManager lights do not survive save/load — engine gap), absolute intensity/radius are disclosed engine-unit tuning (no candela/inverse-square in the renderer), daylight is "has a window portal" not a real calculation, and no time-of-day gating. See StructurePipelineGaps.md |
| 19 | place_clutter | M | L1 | **L2** ✅ (2026-08-07, commit `908a911c`: surface clutter converted to **item props** — `ItemPropManager::spawnProp` static-first at MEASURED surface height (`FurniturePlacer::templateTopUnits` over the supporting table's occupied tiers, not `floorY+1`), per-purpose `surface_items` recipe sets, `setParent` cascade. `ItemPlacementTest`: recipe→holdable red-first, measured-height red vs the floor+1 guess, removal-cascade control. L4: tavern tankards ON the taproom table at y=18.12, rebuild-at-origin idempotent — 89 placed objects flat, old items swept with tavern_2) | 0/0/1 = **1** | **`d279683a` closes both owed items:** `as:"item"` recipe realization shipped (rugs → rug_woven props, L4 upstairs chambers) and `placeSurfaceItems` scatters on a min-spacing grid measured from the ACTUAL placed tabletop (rotation-correct, rim-inset — `SurfaceSpotsKeepMinimumSpacing` + on-top/rotation tests). Remaining: candle_stand → item conversion (scale mismatch — floor stand vs table candlestick); barrels/signs stay baked (no fine item equivalents) |
| 20 | place_entry | P | **L3** | L1 (step logic) | 2/2/0 = **4** | L1→L3: the entry threshold is step-up traversable |
| 21 | zone_parcel | M | L2 | **L2** (parcel = plot; yard = plot − building; non-overlap from selectBuildablePlots spacing) | 1/1/1 = **3** | ✅ met-ish via plots; explicit yard region is implicit (the setback ring) |
| 22 | place_fence | M | L2 | **L2+L3 + GROUNDED** ✅ (`planParcelFence`+`ParcelFenceTest`: encloses, gate-only entry, sealed→unreachable teeth. **`planFenceProfile`+`FenceProfileTest`: THIN grounded typed fence from the canon — picket ~0.11 m thick (NOT a 1 m cube wall), 0.9 m tall, posts @1.8 m; picket gaps / privacy solid / post-rail open**, red-before-green; **thinness MEASURED from emitted cell `w`-extent, not the echoed `thickMicro` field** — `ThickProfileMeasuresThick` teeth: a `thickMicro=9` profile measures 9 (>2), so the ≤2 bar is falsifiable; auditor PASS) | 1/1/1 = **3** | ✅ fences are now real: thin picket built from `object_dimensions.json` (fence_picket/privacy/post_rail) as posts+rails+pickets at MICROCUBE res, gate faces the path; wired into `build_settlement` (runtime 12 parcels / 24960 picket µcubes / 8-micro tall, screenshot). Owed: per-parcel type (croft→paling, manor→post-rail); gate precisely on the path edge; fence µcubes add to the render-density (TODO #40). **Fence-post COLLECTOR fix (2026-07-02, solution-auditor PASS): the `validate_world` handler counted Log micros in the FR ring around each structure as fence posts, but a hearth's Log fire-bed INSIDE a building (fireplace_1 11 micros, fireplace_4 14 micros — both ≥ the 10-micro bar) got mis-counted → false-flagged `fence_along_cliff` against the building's OWN wall (checkFenceAgainstRise reads the full-cube wall as a rise vs the interior column). Fix: skip cells inside any structure footprint when collecting fence posts (`insideAnyStruct`) — a fence never runs inside a building. Settlement → `ok:true`, 0 issues; scanned_fence_posts 235→233 (exactly the 2 furniture false-positives; real plot-edge fences Log 42-54 outside all bboxes untouched). CAVEAT (forward): the whole-footprint skip assumes single-envelope typologies — a courtyard/atrium/compound where a fence legitimately sits inside the footprint would need a real-fence-vs-furniture discriminator instead.** |
| 23 | place_boundary_wall | M | L2 | L0 | 0/1/1 = **2** | L0→L2 |
| 24 | place_path | M | **L3** | 🟡 **L3 proven; L4 visible+mostly-walkable; ✅ CUT CELLS CLOSED for street morphologies (2026-07-09)** | 2/2/1 = **5** | `planStraightRamp`/`planSwitchback`/`planSettlementPaths`/**`planTerrainPath`** L3-proven (`PathPlannerTest`+`SettlementPathsTest`; `TerrainPathHugsHillWhereStraightTunnels` tf cut ≤9 vs linear ≥30; teeth+negatives, red-before-green). **`build_settlement` terrain-following grader + LEVEL/FILL paving:** live hills 19/19 edges, **21745 Cobblestone microcubes paved (15758 level caps + 5987 fill), 1454 cut cells (~6%) owed**, stamp 1309 ms — network VISIBLE (screenshot), level/fill cells walkable. **2026-07-09 — `StreetPaver` closes the cut gap on the main-street path:** the applier REMOVES the terrain cubes above a cut column's graded surface then caps (`cut_cells_unpaved` → 0); live hills 17845 columns = 9268 level + 5904 fill + **2673 cut HONORED (49 cubes removed), 0 unpaved**. The MST ribbon (cluster/legacy) still skips cuts — owed there only. Owed: runtime walkability probe over stamped chunks; stamp perf (49k columns ≈ 10 s Debug, and ~30 s on hills — per-stamp cost in populated chunks noted). |
| 25 | place_garden | P | L1 | **L1+ ✅** (2026-07-09: `garden_bed` raised-bed asset — deterministic `gen_garden_bed`, grounded canon 0.3 m INFERRED-flagged, conformance ok — placed in the rear toft by `planYardProps`; `YardPropsTest`: inside plot inset 1, outside building, REAR side, non-overlap, honest empty on no-room, deterministic; red-first vs an empty stub. L4: 22 props / 0 skipped on the seed-3 village, screenshot) | 0/0/1 = **1** | full garden layout (rows/paths/planting variety) still open |
| 26 | place_farm | M | L2 | L0 | 1/0/1 = **2** | L0→L2: plots fit, don't overlap structures |
| 27 | place_outbuildings | M | L2 | L0 | 1/1/1 = **3** | L0→L2 (recurse the building gates per outbuilding) |
| 28 | place_livestock_pens | M | L2 | L0 | 0/1/1 = **2** | L0→L2: enclosed |
| 29 | place_yard_props | P | L1 | **L1+ ✅** (2026-07-09: `planYardProps` pure placer — woodpile against the rear wall + garden bed in the open toft; `well` asset (canon INFERRED-flagged) on the main street's verge at mid-length for `public.well` tiers; `YardPropsTest` 5 tests red-first; `FurnitureCatalog` supplies well/woodpile/garden_bed, conformance ok. L4 verified on the seed-3 village) | 0/0/1 = **1** | more prop variety (cart, trough, beehive); woodpile reads washed at micro scale (Log micro-sampling — asset follow-up) |
| 30 | register_systems | P | data | L1 | 0/2/1 = **3** | assert every door/location/light reference resolves (no dangling) |
| 31 | place_fortifications | M | L2 | L0 | 1/1/1 = **3** | L0→L2 |
| 32 | place_graveyard | M | L2 | L0 | 0/0/1 = **1** | L0→L2 layout |
| 33 | apply_seasonal_state | M | L1 | L0 | 0/0/1 = **1** | dressing |
| 34 | excavate_basement | M | L2 | L2 (runtime cellar-dig verify) | 1/1/1 = **3** | encode the runtime check as a unit invariant (void at depth) |
| 35 | place_basement | M | **L3** | L0 | 2/2/1 = **5** | **L0→L3: cellar rooms reachable via the down-stair** |
| 36 | stack_stories | P | **L3** | **L3** ✅ (`autofillRoomLayout` GROWS to typology stories + generates a connecting switchback stair per floor; `TavernUpstairsTest.CharacterWalksFromTaproomUpIntoGuestChamber` walks ground→stair→upper chamber, `WithoutStairUpstairsIsUnreachable` teeth; auditor PASS) | 2/2/2 = **6** | ✅ gen no longer hard-codes story 0 — multi-story is GENERATED + reach-proven. Owed: per-typology story count beyond the inn; gallery upstairs |
| 37 | place_attic | M | L2 | L0 | 1/1/1 = **3** | L0→L2 (L3 if made accessible) |

## Settlement / Subterranean / Fantasy tiers (38–59) — future, all currently **M / L0**

Validate when each lands; required layer noted so the plan is set up front.

- **Settlement (38–49):** layout placers → **L2** (no overlap, fit): **`site_settlement` 38 — ✅ L2 at
  WORLD scale (2026-08-16, WorldForge — docs/WorldForge.md)**: `WorldForgePlan::bake` scores hydrology-grid
  candidates on footprint-window relief / water proximity / surface hostility with deterministic greedy
  selection + spacing constraints and a derived per-site seed — `WorldForgePlanTest` (13 L2 invariants on
  real bake output over a dendritic-valley fixture, red-before-green vs a stub bake: determinism,
  dry/spacing/region/clamp, road connectivity via union-find, standing-water avoidance, order≥3 crossing
  records, honest degradation on an all-ocean region). Within-footprint street-axis half remains the
  2026-07-09 `chooseStreetAxis` (`MainStreetLayoutTest.ChooseStreetAxisFindsTheFlatValley`); road-arrival
  orientation still M (StructurePipelineGaps 2026-08-16). **NEW row — inter-settlement roads (WorldForge
  M1) — ✅ L2 + L4**: generation-time road field (`ColumnSample.roadClass`, riverOrder pattern) —
  `RoadFieldSeamTest` (stamp invariant, river/sea exclusivity, generator-copy identity, flora gate — all
  red-first) + live gravel-band scan on the WorldForgeTest world. **NEW row — realization ledger
  (WorldForge M2) — ✅ L3**: `WorldForgeBuildFlowTest` (headless state machine: tier-ordered builds,
  refusals recorded not thrown, residency_timeout bounded, idempotent re-run, site filter — red-first vs
  a stub orchestrator). **NEW row — `place_bridges` 44 (WorldForge, docs/WorldForge.md "Bridges") — ✅ L2 +
  L3 + L4 (2026-08-17..20)**: deck emission + carve-accurate crossing detection (`CrossingsGetBridgeSpans`,
  `BridgeDeckEmittedOverOrder3Channel`, both red-first); rails/piers (`BridgeRailsGuardDeckEdgesAndPiersReachTheBed`
  — ≥80% per-side edge coverage + zero walkway intrusions, the intrusion assertion caught the
  endpoint-arc rail bug live; `BridgePiersStandSolidOnALongSpan` — solid at every level, mountain fixture);
  **L3** `BridgeCrossingIsAgentWalkable` (TraversalProbe bank-to-bank with 1-cube hop, STRICT walker between
  the parapets, sensitivity control that must fail on a walkway wall) + `GradedRoadsAreStepWalkableOnMountains`
  (road GRADING with two-sided deck pins: 0/6656 centerline walk-surface steps over 1 cube on the mountain
  8-site network, red-first at 45 → 3 → 1 → 0; superseded the short-lived abutment ramp); **L4** live
  Release scan+screenshots (BridgeVis: 5-wide deck y=65, both parapets, hover probe Subcube/WoodPlanks —
  docs/evidence/bridge_rails_*.png). Owed: >96 u channels undecked, flat decks, parapet post rhythm.
  **`subdivide_plots` 40 — ✅ L2** (`SettlementLayoutTest`: plots no-overlap + street-gap + fit + min;
  street[] artifact tested; auditor PASS), `zone_districts` 41, `place_town_wall` 42, `place_public_spaces`
  43, **`populate_plots` 45 — ✅ L2** (one building/plot inset by yard, composed-world non-overlap, setback=0
  boundary; auditor PASS), `compose_compound` 46. Circulation → **L3** (traversable/connected):
  **`lay_street_network` 39 — ✅ L2 (layout), L3 owed at paving** (2026-07-09 `planMainStreetLayout` — the
  era/tier PROGRAM path, `resources/settlement_program.json` + `SettlementProgramRegistry`: main-street
  burgage morphology, plots on BOTH sides sized FROM their pre-assigned typology (frontage = building
  frontage + 2×setback; "long_wall" dwellings long-wall-to-street, shops/tavern gable-to-street),
  deterministic in seed. `MainStreetLayoutTest` 10 tests — the frontage-from-typology + natural-size/
  orientation invariants proven **red-before-green against the uniform-frontage stub** (the old grid
  defect transplanted: 1 frontage vs varied, 10×17 stretched footprints vs 8×6 croft naturals);
  `SettlementProgramTest` 5 data gates: era/tier resolution, unknown-era REJECTED (no silent default),
  tier-palette referential integrity vs room_program.json, per-tier sources present.
  **✅ SLICE 3 — MARKET TOWN TIER (2026-07-09, `place_public_spaces` #43 → L2+L3):** the `town`
  tier's main street WIDENS into a building-free MARKET SQUARE at mid-length (the common English
  widened-street market form; paved as a plaza, tier well at its centre), and each burgage row
  gets a BACK LANE behind it joined to the main street by end connectors — one connected paved
  circuit. The allocator RESERVES the lane band in its available depth (the form plans the lane).
  `MarketTownLayoutTest` 5 tests — square-straddles-street / building-free / connected-network /
  **L3 probe walks street → square → back lane over the paving plan** — all proven RED against
  the village-only planner first. Flush setback-0 doors count as trivially connected spurs (live
  find: 11/21 read "too steep" on flat ground; `DoorOnTheStreetEdgeCountsAsConnected` pins it).
  L4: 140×60 seed-3 town = 21 buildings, 8 street rects, square+well+lane circuit all visible.
  **✅ SLICE 4 — MARKET DRESSING + MEANDER (2026-08-26, `place_public_spaces` #43 + `lay_street_network`
  #39, CityForgePlan M1/M2):** `planSquareDressing` (pure) dresses the square: civic STATUE at the
  market-cross spot (kept only while every through band retains ≥2 cubes clear each side), the tier
  well centre (town, legacy anchor bit-compatible) or relocated to the largest corner pad (city),
  trestle STALLS flush against the pad street-edges, fronts to the street (rot 0/90/180/270 = +Z/−X/
  −Z/+X). Assets `market_stall` (striped Wool/Linen canopy, counter ships EMPTY — goods are item
  props later) + `statue_hero` (StoneTiles figure over StoneBricks plinth, material A/B'd live) via
  regen_furniture.py, canon rows in object_dimensions.json. `MarketDressingTest` 4 tests red-first
  (inside-square / band-clearance / pairwise ≥1 / centre pin / legacy well anchor / determinism /
  L3 flood: every prop reachable from the street). City secondaries now MEANDER: seeded lateral
  jogs |1..laneWidth−1| per run chain (edge-overlap ≥1 preserved ⇒ connected), pinned red-first by
  `CityLayoutTest.SecondaryLanesMeander` across 4 seeds + existing L3 street walk.
  **⚑ ORDERING:** dressing runs in its own unit AFTER "street sweep" — the square is inside the
  swept road band, and dressing placed before the sweep registers props whose voxels the sweep then
  clears (found live: 5 registered, zero standing; the registry lies, scan the world). L4: seed-7
  160×160 city — statue+well+3 stalls standing on the plaza post-sweep
  (docs/evidence/cityforge_m1_square_{north,iso}.png).
  **✅ SLICE 5 — FENCE POLICY + DENSITY + TRADE SIGNS (2026-08-27, CityForgePlan M3/M3b/M3c):**
  `shouldFencePlot` (core ring never fenced / <1-cube building clearance unfenced / seeded tier
  `fences.fraction`) + `fenceGateWindowAt` (gate tracks the paver's front-door spur anchor) —
  `FencePolicyTest` 4 red-first. `applyDensity` (`density` request param, 0.5–2 clamped+echoed):
  sqrt-scaled blocks/plot-depth + linear buildings — LINEAR block scaling measured 42→33 buildings
  at 1.5 (starves the infill it exists to feed) before sqrt fixed it. **SECONDARY-LANE INFILL
  ROWS**: block interiors host burgage rows fronting each lane segment behind a plotFree occupancy
  guard (axes allocate first) — the city stops being axes-only (33 → 42 base, **65 at density
  1.5**, red-first `DensityRaisesTheBuildingCount` + full-suite no-overlap). **Sign root cause**:
  the settlement path passed NO ItemPropManager, so every sign item (Pony included) silently fell
  back to the blank hanging_sign board and settlement interiors lost ALL item props — deps wired
  (settlement + worldforge callers); five authored trade boards (gen_trade_signs.py symbol-first
  art → gen_items.py → materials/items/room_program) close all 5 asset-request rows
  (`asset_requests.py --check` clean). L4 dense city: 24 painted signs hung / 8 skipped-for-eave
  honestly / 0 blank fallbacks (log-counted), 17 fenced / 48 unfenced-by-policy
  (docs/evidence/cityforge_m3b_dense_{top,core}.png, cityforge_m3c_sign_items.png).
  **✅ SLICE 6 — SIGN MOUNT v2 (2026-08-27, place_signage #47, CityForgePlan M3d):** two-sided
  boards fixed at the RENDER root (a z-projected board's back face drew its art rotated 180° —
  the user's upside-down smithy; the fix is opposite-slice-reversed UVs `{1-fn, -sn}` on the -Z
  face, settled by crop-verified A/B across four mappings — offset-only variants are no-ops on a
  single merged quad and same-slice reversal scrambles multi-quad boards; both photographed).
  Projecting signs HANG from a stamped wrought-iron BRACKET (SignMount.bracketCells → static
  Metal micros, arm anchored in the wall + brace + hanger links; L4 25 micros / displaced 0).
  planSignMount gained a world micro-occupancy probe (`solidAt`, the place()-ledger rule) with
  bounded repairs: blocked projection → flush over door → flush BESIDE the door at door height
  (probe-gated — a blind beside-pose could cover a window) → honest skip. `SignMount` 13 tests
  (4 new red-first: bracket-exists/anchors/reaches, blocked→flush, blocked→beside, final-pose
  self-check). L4 both faces readable on the mounted tavern board
  (docs/evidence/cityforge_m3d_sign_bracket_{north,south}.png). Punts logged: swinging signs
  (hinge constraint gap), window-blind flush check, x-axis surface faces.
  **✅ SLICE 7 — TENEMENT TYPOLOGY + PALETTE CAPS (2026-08-27, CityForgePlan M4):** the city gets
  HOUSING. `tenement` = a grounded DATA commit (archetype sheet first, per the standing rule:
  Our Lady's Row, York 1316 — two storeys, one room per floor; gable-on and 2-bay depth are
  DISCLOSED design decisions, the latter because the documented ~4.5 m depth cannot host the
  forge's generated stair). Reuses the croft `living` + inn `bedchamber` recipes, so
  REFUSE-ON-ANY-GAP holds with ZERO new assets. `typology_caps` bind per-typology COUNTS in
  both planners (weights keep setting flavour), red-first
  `CityLayoutTest.TypologyCapsBoundTheServiceGlut` measuring the real glut (7 taverns / 6
  smithies vs caps 3 / 2, 3 seeds). Wiring bug found + fixed: a typology absent from
  `locationTypeForTypology`'s Home list derives as a Custom location and silently gets NO
  residents. **L4** seed-7 density-1.5 city: 72 buildings / 35 tenements / 0 lot failures /
  every cap honored / 69 residents live incl. all 35 tenement households (baseline: 33
  buildings, 16 smithies, 28 residents) — docs/evidence/cityforge_m4_tenement_*.png.
  **✅ SLICE 2 — STREETS ARE REAL GEOMETRY (2026-07-09, `StreetPaver`):** `planStreetPaving` (pure) grades
  each street's centerline via `planTerrainPath`, broadcasts a LEVEL cross-section across the full width,
  and runs a spur from every front door to the street (meeting the STREET's surface, first-writer);
  CUT columns included. `StreetPaverTest` 7 tests, **coverage + end-to-end TraversalProbe walk proven
  red against a fill/level-only stub** (the old ribbon behavior: ridge cut columns skipped → probe
  blocked) then green. **L4:** flat village = 49k Gravel columns, 11/11 spurs, `cut_cells_unpaved: 0`,
  street-level screenshots; hills = 2673 cut columns honored/0 unpaved. **L4 caught TWO real bugs,
  both fixed red-first:** (a) `chooseStreetAxis` total-relief scoring biased to the SHORT axis + edge
  offsets left no plot room (per-cell scoring + `minPlotDepth` restriction); (b) **flora read as
  terrain** — canopy tops graded as hills, trunks as cliffs (3/11 spurs "too steep" on flat ground!);
  fixed with the flora-blind `terrainTopAt` sampler (elevation decisions: grading/seating/terrace
  targets/buildability/fences) + road-corridor felling (Log*/Leaf* removed above the road surface),
  same family as ghost-validator 523e4d2. Fence gates now open onto the parcel's street. Owed:
  runtime probe over live stamped chunks; grass blades poke through the thin paving cap (cosmetic);
  MST-ribbon cut cells (cluster morphology only)), `place_bridges` 44,
  `link_subterranean` 49. **Inter-building walkability — ✅ L3**
  (`SettlementTraversalTest`: a TraversalProbe walks the street into EVERY building's interior on a
  composed occupancy; sealed-building teeth; auditor PASS) — a generated settlement is *navigable*, not
  just non-overlapping.
  **✅ WALKABLE-BY-CONSTRUCTION GATE (2026-07-28, `SettlementWalkability` + `SettlementWalkabilityTest`,
  5 tests) — the settlement L3 gate on the SHIPPED planners, not a toy grid.** `SettlementTraversalTest`
  proves street→interior on a hand-built 2-plot subdivision with NO fences; this raises it to the real
  thing: the real `planMainStreetLayout` at the real `medieval/village` tier preset, real per-plot
  typologies realized at natural size with the street-facing `front` the build handler assigns, and the
  REAL parcel fences (`planParcelFenceRuns` + `planFenceProfile` + the same cube-aligned gate window the
  `build_settlement` stamper cuts). Proven: every plot enterable from its own frontage, AND the full
  resident round trip (plot-0 interior → street → tavern interior → back). **Teeth (both fire):** a
  GATELESS fence seals all 8 plots (0 reachable — so the positive result is not the probe phasing through
  pickets; the picket's horizontal RAILS are what seal it, since slats alone sit on every even micro and
  would alias against the probe's ±2 footprint sampling), and stripping ONE building's exterior portals
  blocks exactly that building. New instrument: `TraversalProbe::flood` (the reachable SET) so a blocked
  route is LOCATED — flood from both ends, report the two sets' closest approach + `freeWidthMicro` there
  — instead of returning a bare false. `kMinCorridorWidthCubes = 2`, grounded in `AgentBox::halfWidthMicro`
  (0.25 m, = `AnimatedVoxelCharacter::m_originalHalfWidth`) and matching the stamper's existing `gateW = 2`.
  **RESULT — a HYPOTHESIS WAS FALSIFIED, not confirmed:** the prior suspicion that the observed resident
  jam came from the village preset's `side_gap = 1` pinching the plot corridor is **NOT supported** — the
  seed-3 village passes every route on flat ground. The `side_gap` data change was therefore NOT made.
  **HONEST SCOPE — what this does NOT establish:** flat ground only, with the ground top aligned to the
  building floor top (the same composition `SettlementTraversalTest` uses), so terrain grading, terracing
  and the threshold step are all excluded by construction; ground floor only; no furniture in the composed
  occupancy; and this has NOT been solution-auditor reviewed. A runtime jam is now narrowed to terrain
  mode, furniture, or the mover — not flat-ground layout geometry. Dressing → **`place_signage` 47 — ✅ L2+L4** (a `hanging_sign` projecting trade
  sign — Wood/Log board + Metal wrought-iron bracket, deterministic `tools/regen_furniture.py`, grounded
  `object_dimensions 'hanging_sign'`; hung over a BUSINESS typology's ground-floor entry door on the
  correct wall/outward-normal rotation, GATED by V6 `checkSignClearance` (clearance/projection/door-head),
  skips + reports if no room. **L2:** the V6 detector + teeth; **L4:** runtime-built tavern placed
  `hanging_sign_2` one cube outside the −X wall over the door, "clearance 22 micro, above lintel 4 micro,
  rot 90", screenshot shows bracket+board projecting; solution-auditor FAIL→fixed (log-only rubber-stamp
  → real gate; latent below-lintel → door-head check). *OPEN: the board IMAGE = the decal system (backlog,
  F4 — not faked); the placed micro-voxels aren't yet scanned (scan_region is cube-level only).*),
  `dress_street_life` 48. **`build_settlement`
  — ✅ engine-side** (`POST /api/settlement/build`: one call drives subdivide+populate, queues a build per
  plot; runtime-built a 4-house hamlet, 0 overlapping bboxes; `RealizerStaysWithinPlotFootprint` encodes
  no-spill; auditor PASS). *OPEN: HTTP-route e2e test; MCP tool; the queued builds run as a synchronous
  next-frame batch (stalls the frame for a big settlement) — spread over frames is a follow-up.*
  **Terrain-aware settlement (the deployer on real terrain) is the next major arc — roadmap +
  per-phase validation in [`TerrainAwareSettlement.md`](../archive/structure-generation/TerrainAwareSettlement.md): Phase 0 flat
  stress → Phase 1 `analyze_site` buildability map (keystone) → 2 terrain placement → 3 walkable
  paths → 4 terrain stress.**
- **Subterranean (50–57):** traversable spaces → **L3**: `excavate_subterrane` 50, `carve_sewer_network`
  51, `place_crypt` 52, `excavate_dungeon` 53, `place_mine` 54, `connect_underground` 55,
  `place_secret_passages` 56. **57 `validate_crawlability` is itself an L3 validator** (a TraversalProbe
  pass over the dug network) — build it as the gate for this whole tier.
- **Fantasy (58–59):** narrative/dressing, not physical → **L1/data**: `author_world_bible` 58,
  `apply_setting_overlay` 59.

## Functional typology library (the "various structures" track)

A town is its **functional** buildings, not a scatter of identical houses. Typologies are data in
`resources/room_program.json` (bay-driven, grounded) + a furniture recipe per room *purpose*
(`FurniturePlacer::recipeFor`) + a type→template map (`FurnitureCatalog`). Required depth: **L3**
(interior navigable — a character can enter and reach each room), since these are *used* spaces.

- **Residential (shipped):** croft · longhouse · hall_house · manor_hall — L3 via
  `TypologyHouseTraversalTest` + the harness `rooms` layer.
- **`tavern` — ✅ L3 + GROUNDED + MULTI-STORY** (first non-residential typology): ground-floor public
  **taproom** (2 bays) + kitchen + service/storage end, **+ upstairs guest chambers** (`stories`=2,
  `upper_purpose`=bedchamber). `TavernTypologyTest`: canon grounded + taproom recipe places a **bar**
  (`tavern_bar`/`tavern_table` resolve, coverage gate green) + **L3 `CharacterWalksTaproomToKitchen`**
  with sealed teeth. `TavernUpstairsTest`: **L3 `CharacterWalksFromTaproomUpIntoGuestChamber`** (ground
  taproom → generated stair → guest chamber) + `GuestChambersInterconnect` + `WithoutStairUpstairsIsUnreachable`
  teeth. Dimensions grounding-auditor PASS (room program from the medieval-inn record; 4-bay frame an
  honest DESIGN DECISION by analogy to the grounded hall_house; width_max=7 from Rufford Old Hall;
  stories=2 from the New Inn, Gloucester). solution-auditor PASS.
  - **Build-freeze perf — ✅ FIXED (found by the runtime pass):** building one tavern froze the game
    loop ~17 s. Phase timers localized it to `StructureGenerator::place()` (13.8 s for 65k voxels);
    root cause = a per-voxel collision-shape build (`m_addCollision`) at every subcube/microcube/cube,
    pathological in Debug. Fix: `place()` writes straight to chunks bracketed by
    `Chunk::beginBulkOperation()`/`endBulkOperation()` so collision is rebuilt ONCE per chunk; also
    guarded the cube path in `ChunkVoxelManager::addCube` (auditor caught it). **place 13878 ms → 889 ms
    (15.6×)**; collision + render verified intact at runtime; `ChunkVoxelManagerBulkTest` red-before-green;
    both auditors PASS. Follow-up: `addCubesBatch` still unguarded (unused by place()).
  - **Silent furniture drop — ✅ FIXED (found by the runtime pass):** the placer capped at ONE piece per
    wall and dropped the overflow with no record ("0 skipped" lied) — the taproom shipped missing its
    bar_stool/bench/candle_stand/fireplace. Now `furnish()` PACKS along walls (multiple per wall) + takes
    an `unplaced` out-param (honest: any no-fit is reported, never dropped); handler returns
    `fixtures_unplaced` + WARN-logs. `PlacementReportTest` ×4 (full-furnish, packs>5, nothing-vanishes
    teeth, back-compat); RUNTIME-confirmed taproom 3→7 fixtures (engine "placed 19", was 15), back_bar now
    adjacent to the bar. solution-auditor PASS.
  - **Furniture conformance — ✅ ALL 16 grounded (0 non-conforming):** regenerated the 5 that drifted —
    `table_wood`/`tavern_table` (were oversized/no-canon), `counter` (had no metrics), `barrel` (no canon
    → grounded 53-gal cask, modern-standard disclosed), `bench_wood` (no checkable dims → added bounding
    canon). `FurnitureConformanceTest` audit went 5→0 non-conforming; both auditors PASS. The taproom's
    tables + kitchen counter are no longer placeholders.
  - **Asset depth (the "necessary extras") — IN PROGRESS:** mugs + bottles ✅ — `mug` (treen tankard,
    period-appropriate) + `bottle` (750 ml, glass flagged mild-anachronism) micro-floor props, grounded
    + conformance **ok**, both auditors PASS. **NEW surface-placement path** `FurniturePlacer::placeSurfaceClutter`
    (distinct in-footprint cells, on the surface TOP, no overflow, deterministic — `SurfaceClutterTest` ×4
    incl. overflow teeth); build_structure handler scatters mugs/bottles on table tops. NOT runtime-verified
    (handler clutter pass not screenshot-checked); latent edge: a table type missing from the footprint map
    falls back to a 1×1 surface (auditor-noted follow-up).
  - lighting fixtures ✅ — `candle_stand`
    (floor candelabra, placed in the taproom now), `wall_lantern`, `chandelier` — deterministic
    MICROCUBE builds with **`glow` emissive flames**, grounded (sconce mount 60-72″, chandelier dia
    ~½ table width cited; period-appropriate — pricket stands/horn lanterns/candle coronas), all three
    conformance **ok**, both auditors PASS. **CAVEAT: these are emissive FIXTURES (glowing objects), NOT
    room illumination** — `glow` self-lights only. Actual point-light lighting (place_lights #18, the
    32-light `MAX_POINT_LIGHTS` budget) is an unbuilt systems follow-up.
  - **Mounting (quality B, 2026-07-10) ✅ red→green + L4** — `FurniturePlacer::mountFor` +
    `mountedMicroY`: wall_lantern mounts at the grounded 60″ sconce height (surface+14 micro),
    tool_rack at reach height (+9), chandelier hangs from the ceiling (ceiling − tmplH − 1 micro drop,
    floor-lifted to keep ≥18 micro head clearance in low rooms) at the room CENTRE with no floor-cell
    reservation (hangs over the centred table). `FurnitureMountTest` ×3 red→green; L4: tavern_2
    (11×16×2, SettlementTest) — sconce on the taproom wall beside the fireplace, chandelier below the
    ceiling over the table, screenshots + registered bboxes (lantern y18-19 over a y17 floor,
    chandelier y19-20 under a y≈20 ceiling).
  - **Data recipes + wealth tiers (quality B, 2026-07-10) ✅ red→green** — recipes moved to
    `resources/furnishing_recipes.json` (hardcoded map = fallback for unlisted purposes), pieces carry
    `tiers:[humble|middling|high]`; the typology's `wealth_tier` (room_program.json: croft/longhouse
    humble, hall_house/tavern/shops middling, manor_hall high) filters at furnish time. A humble
    chamber gets bed/chest/stool; middling adds wardrobe + rug; taproom adds wall_lantern + chandelier
    at middling+. `RecipeDataTest` ×3 red→green (tier filter, catalog resolution of every tier's
    emission, empty-tier = everything).
  - bar + stools ✅ — deterministic MICROCUBE
    builds (`tools/regen_furniture.py` gen_bar/gen_back_bar/gen_bar_stool, conformant by construction,
    `.metrics.json` from emitted bounds): **`tavern_bar`** (toe-kick counter + overhang + Log rail,
    1.11 m / 42″), **`back_bar`** (3 shelves of Glass bottles — "shelves behind & above"), **`bar_stool`**
    (tall backless + footrest + seat anchor, 0.78 m / 30″). Grounded in `object_dimensions.json`
    (ergonomic heights cited; honestly POST-MEDIEVAL/fantasy-tavern); `FurnitureConformanceTest` pins all
    three **ok**; taproom recipe now places the full bar ensemble. Both auditors PASS. **NOT yet
    runtime-screenshot-verified** ("good looking" is a visual claim). Materials: none new (Wood/Log/Glass);
    mugs/tankards may want Pewter/Ceramic later (recorded, not made).
  - **Owed:** runtime visual check of the taproom; mugs/bottles-as-clutter, lighting (lanterns + point
    lights), varied tables/chairs, private party rooms; per-asset L2 placement test (bar against wall, stools
    fronting it, no nav block); add `tavern` to the `build_settlement` typology palette (#38);
    gallery/corridor upstairs (today the landing is room 0 of a linear plan).
- **`blacksmith` / smithy — ✅ L3 + work-triangle (F2/F3) red→green; grounding re-audit PASS** (2nd
  non-residential typology). 2-bay single-story: **forge floor** (purpose `forge`) + **storefront**
  (service). New grounded MICROCUBE fixtures via `tools/regen_furniture.py` — **forge_hearth** (firepot
  + glow coals + back chimney/hood), **anvil** (on a stump, face ~0.80 m), **bellows** (great
  double-lung), **tool_rack** (wall hammers/tongs); quench = reused `barrel`. `FurnitureConformanceTest`
  pins all 4 **ok** (0 non-conforming of 20). `BlacksmithTypologyTest` (5 tests): canon-grounded;
  forge recipe places forge+anvil, assets resolve; **L3 `CharacterWalksStorefrontToForgeFloor`** +
  sealed-door teeth; **`ForgeAnvilQuenchWorkTriangleHolds`** — the NEW work-triangle placement
  (`FurniturePlacer::placeNear`: anvil hugs the forge, quench hugs the anvil) is **genuine red→green**
  (solution-auditor traced: anvil was cheb=3 from the forge → now 1; F2/F3 flipped). 71/71 across
  furniture/typology/tavern/traversal suites — no regression.
  - **Grounding (auditor history — the gate worked):** first grounding-auditor pass **FAILED** — the
    footprint mis-cited the Anderson shop (Colonial Williamsburg); the "<30 ft / 16×20 ft kitchen" text
    was NOT on the cited page (a WebSearch misattribution), anvil length cited the wrong product, bellows
    was unsourced. **Corrected + re-audited PASS:** footprint now on the EXCAVATED **Jamestown smithy
    16×20 ft = 4.9×6.1 m** (verified live); anvil 0.60 m (Emerson 100 lb / JHM 120 lb); bellows 1.5 m
    relabeled **INFERRED** (open source = 4 ft) → `GroundingGaps.md` #5; `proportion_max` labeled DESIGN;
    sheet status `PARTIALLY GROUNDED`.
  - **Runtime visual build — ✅ DONE** (`POST /api/structure/build {"schema":"v2","typology":"blacksmith",
    "footprint":[8,6]}` on the clean StructGenTest flat world): **19976 voxels, 0 failed, 7 fixtures**;
    the work triangle clustered in-engine exactly as the unit test (forge 12,12 → anvil 12,13 → quench
    barrel 13,14, each cheb-1). Renders correctly — exterior Wood walls + pitched thatch roof; interior
    screenshot shows the Stone forge hearth + chimney with the anvil in front (forge-floor corner).
    **Render density (clean): one furnished smithy = ~125k visible faces @ ~86 FPS** (empty-world
    baseline 80 faces). Healthy for one building; the unmerged sub/micro faces (#40) still cap
    *settlement* density. *(First reading was 537k/38 FPS — contaminated by leftover structures in an
    un-reset default.db; pristine-reset per [[structgen-test-project]] gave the clean number.)*
  - **Owed:** F1 (forge on an exterior wall) is a SANITY invariant, *not* red-tested — tautological for
    the linear 2-bay layout (solution-auditor); a falsifiable F1 needs a courtyard/T-plan where the forge
    room has an interior non-door wall. Period bellows dims (NEEDS-RESEARCH). F4 fire-safe envelope (no
    combustible over the forge) not yet asserted — needs realizer chimney/venting.
- **Commercial-shop batch — ✅ L3 (4 typologies, 2026-06-28):** `general_store` (salesroom + storeroom),
  `bakery` (bakehouse + salesroom), `apothecary` (dispensary + storeroom), `butcher` (shambles shopfront +
  back slaughter/storage). All 2-bay single-story on a **burgage frontage** (grounded: Tait, PSAS 138
  (2009) four-burgh frontage 5–17 m, narrow shop ~5–6 m; front-business/rear-storage split). Recipes
  (`FurniturePlacer::recipeFor`): salesroom→counter+back_bar+barrel+chest; bakehouse→oven_bread+counter+
  barrel; dispensary→counter+back_bar+chest+candle_stand; shambles→counter+chopping_block+meat_rail+barrel.
  **New grounded assets:** `oven_bread` (commercial dome ~0.9 m, vented + chimney-through-roof like the
  forge — runtime-confirmed chimney above the roof), `chopping_block`, `meat_rail` (iron hooks; meat awaits
  a material). 4 test suites (`GeneralStore`/`Bakery`/`Apothecary`/`ButcherTypologyTest`, 20 tests):
  canon-grounded + recipe/assets-resolve + defining-fixture-in-room + **L3 traversal + sealed teeth** each.
  Runtime: all 4 built on StructGenTest, furnished, each auto-signed (see place_signage #47). general_store
  **grounding-auditor PASS** (after correcting a PSAS wrong-article cite + a 5.5 m→5 m one-perch misread).
- **Owed typologies (the work ahead):** ~~smithy/forge~~ ✅ · ~~shop/store~~ ✅ · ~~bakery~~ ✅ ·
  ~~apothecary~~ ✅ · ~~butcher~~ ✅ · market/stalls, temple/shrine, well/fountain, barn/stable, town
  hall, mill, gatehouse. Each: grounded canon + room-purpose recipe + L3 interior nav, red-before-green,
  both auditors.

---

## Prioritized backlog (required > current, by score)

The actual work queue — the placers shipping below their required depth, highest-leverage first.
**Multi-story reach (36) + floor continuity (11) are now corpus-green** (harness 17/20), so they drop
off the top; the real frontier is *automatic interiors* and the remaining usability holes:

1. **24 place_path (5)** — L0 → L3 walkable path entry ↔ gate (parcel scale).
2. **35 place_basement (5)** — L0 → L3 cellar reachable via down-stair (harness already does basement
   substructure; add cellar rooms + a down-stair case).
3. **13 place_roof (KI-1)** — eave-flush L2 (low score: visible, not traversed — cosmetic-correctness).

Done to required depth: **12 place_stairs (L3)**; **09 place_doors (L3)** — `DoorPlacerTest` proves a
character-box crosses the carved opening on real voxels and ties `door_too_short` to physical head-room
(sealed + cat-flap negative controls, auditor PASS); **16 place_furniture (L2)** — KI-2 per-story
floorY; **16a furniture_asset_coverage (L2)** — `FurnitureCatalog` single source + `validateFurnitureCoverage`
flags any furniture a room needs but the catalog can't supply (mapped + loadable), named by room; killed
the silent `chest` drop (red→green, auditor PASS). *Remaining: the v1 `StructureGenerator.cpp` fixture map
+ the spec-path fixtures are a SEPARATE drifting copy not yet under the gate; no runtime e2e forces an
`asset_gaps` response.* multi-story **11/36** circulation (corpus L2+L3);
**05 generate_room_layout** — BSP generator BUILT + harness-validated (tiling, navigable rooms, L3
`rooms` layer with a generated negative control, auditor-PASS) AND WIRED into the build handler via
`autofillRoomLayout` (empty-rooms stories auto-fill; unit + harness enforced, auditor-PASS). *Remaining
for 05: typology-aware autofill (footprint must match the declared typology, else the gate warns
`footprint_too_wide`); multi-story autofill doesn't auto-add stairs; the Application.cpp call site is
runtime-observed only — an e2e test driving the build command is a noted gap.*

**12 place_stairs is the worked exemplar** of a row reaching its required layer (L3, red→green, auditor PASS). Every backlog item closes the same way: write the red test at the required layer, watch it fail, fix, green, audit.
