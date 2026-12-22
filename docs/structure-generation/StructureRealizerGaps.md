# Structure Realizer — Asset / Capability Gaps

> Renamed from `StructurePipelineGaps.md` 2026-12-14 to stop clashing with the engine-wide
> [`docs/StructurePipelineGaps.md`](../StructurePipelineGaps.md).

Running log of things we *want* while building structures that the engine or the
realizer doesn't support yet. Add an entry the moment we hit a wall; clear it when
implemented. Newest first.

Format: **[area] short title** — what's missing · why it matters · rough fix.

---

## Open

### [engine] NavGrid refresh after runtime edits — MOSTLY RESOLVED (re-audited 2026-07-21)
The original claim ("NavGrid built once at world load, never refreshed") is stale. At current
HEAD every voxel-mutation and structure path refreshes nav: `fill_region`/`clear_region` do a
full `buildNavGrid()` (Application.cpp), `build_structure`/`spawn_template`/batch placements
call `NPCManager::onRegionChanged`, single voxel edits call `onVoxelChanged`
(StructureBuildService.cpp:200, NPCManager.cpp:296/326).
Residual found + fixed 2026-07-21: `build_settlement` street paving / terraces / fence spurs
mutated terrain with NO nav refresh, and on a fresh world the pre-settlement grid could be
near-empty (region refreshes only touch cells already in the grid) — measured live: after a
seed-3 village build, `navgrid/cell` on the street = "Cell not in grid", `navgrid/path`
`found:false, 0 nodes`. Fix: a final "nav rebuild" work unit in the settlement job calls
`buildNavGrid()` after all site prep + buildings.
Still open (narrow): `onRegionChanged`-based paths can't add cells outside the initial grid
bounds (NavGrid.cpp rebuildRegion guards `it != m_cells.end()`) — a lone `build_structure` far
outside the original bounds still gets no nav cells until something triggers a full rebuild.


### [realize] No pitched / hipped roof over non-rectangular (L / U / T) outlines
Pitched roofs only trigger when a footprint is a **true rectangle**; L/U/T get a flat
roof with coping instead. The mansion only got a pitch because its *upper* story happened
to tile a clean rectangle.
- *Why it matters:* real manors/cottages want a pitched roof that follows the articulated
  plan — hips at outer corners, valleys at reentrant corners.
- *Fix:* a hip-roof generator over an arbitrary outline (medial-axis / straight-skeleton
  ridge, sloped slabs to each eave, valleys where wings meet). Bigger task.

### [content/pipeline] No "boarded / shuttered" window infill
Window openings are framed reveals left **open**. Curse of Strahd specifically calls for
**boarded-up** windows; taverns want shutters; nice homes want glass.
- *Why it matters:* mood + correctness for specific scenes; an open hole reads as ruined.
- *Fix:* a window-infill style on the portal (`open | glass | boarded | shuttered`) and
  realizer support to fill the reveal with Glass / crossed Wood planks / subcube shutters.

### [content] No courtyard / yard props (fountain, well, garden)
**Partially resolved (2026-07-09) at the settlement/parcel level:** `planYardProps` (pure placer,
`SettlementLayout.cpp`) now places a `garden_bed` + `woodpile` in a plot's rear toft and a `well` on
the main street's verge for `public.well`-tier settlements (`YardPropsTest`, L4-verified on a seed-3
village; see `ValidationLedger.md` #25/#29). A `barony_fountain.voxel` template also exists on disk
but is NOT wired into `FurnitureCatalog` or any placer — still unused. Still open: a single
building's own interior/rear COURTYARD (the original mansion case — a multi-wing footprint's
enclosed open cell, distinct from a settlement parcel's toft) has no placer at all.
- *Why it matters:* courtyards and yards are dead space without features.
- *Fix:* wire `barony_fountain` into the catalog; add a courtyard-open-region prop pass for
  multi-wing single buildings (the settlement-parcel case is now covered).

---

---

## Asset generation backlog (things to generate / acquire so structures can use them)

> Update 2026-06-20: chair/table/bed regenerated as detailed multi-res via
> `tools/structure_pipeline/furniture.py` (chair 16->138, table 17->254, bed 47->416 voxels,
> clean Wood, correct scale, sit-point preserved). Still TODO below: stool/bench/bookshelf/etc.

### [engine] Surface clutter should be PICKUPABLE items, not static templates
Clutter props (candlestick/goblet/bottle/plate/books) are generated and placed on surfaces (the
realizer drops them one cube up on a table/desk/shelf; `clutter_on_surface_report` verifies it).
But they spawn as static placed templates — the user wants clutter you can **pick up from a desk/
table**. Needs engine integration: route clutter through `ItemPropManager` (or the item system) so
each prop is a grabbable item with a pickup interaction, not baked geometry.
- *Fix:* a `pickable: true` flag on clutter placements + spawn them as items/props with a grab verb.

### [realize] Wall-mounted props (shelf, sconce, torch) need height + wall placement
**Partially resolved (2026-07-10):** `FurniturePlacer::mountFor` + `mountedMicroY` now mount
`wall_lantern` (the sconce replacement) and `tool_rack` at the wall at a grounded height (60 in
sconce convention / reach height), and hang `chandelier` from the ceiling over the room centre with
no floor-cell reservation — `FurnitureMountTest` (red→green) + L4 (tavern_2: sconce on the wall
beside the fireplace, chandelier under the ceiling; see `ValidationLedger.md`). `wall_shelf` is
still a low FLOOR console (not migrated to `Mount::Wall`), and `torch` is not in the current
`FurnitureCatalog` type list — those two remain open.

### [engine] Furniture detail capped by microcube resolution (0.11 m)
The smallest voxel is a microcube = 1/9 cube = 0.11 m. A 0.5 m chair is only ~5 micro-cells
across, so small furniture is inherently blocky no matter how carefully authored — curves, thin
turned legs, and fine ornament aren't expressible. To get genuinely smooth furniture the engine
would need a finer voxel tier (or per-template mesh assets). Note, not necessarily fix.

### [materials] No soft/cloth materials for bedding & upholstery
Beds use Sandstone (mattress) + Sand (pillow) as stand-ins; there's no linen/cloth/wool/cushion
material. Upholstered chairs, drapes, rugs all want this. Belongs with the materials/textures item.


From manual inspection of the Burgomaster's Mansion (2026-06-20). The user wants this list kept
current — when a structure needs an asset we don't have, add it here.

### Furniture — regenerate as detailed multi-resolution (CURRENT ONES LOOK BAD)
`chair_wood` (16 subcubes), `bed_single` (47), `table_wood` (17) are crude subcube-only blocks
with ZERO microcube detail — they violate the "exploit subcubes/microcubes, never full-cube" rule
and read as ugly/overlapping. Regenerate via the DetailCanvas (turned legs, beveled edges, seat
back slats, mattress + pillow + blanket relief, table aprons) or BlockSmith. Needed set: chair, *(BlockSmith removed 2026-10-14 — WorldForgeV2Plan §5 M0 row 11; the model source is now Meshy, §14.)*
stool, bench, table, desk, bed, wardrobe, dresser, bookshelf, chest, cabinet, barrel, rug.

### Door variety — LIBRARY + DETERMINISTIC SELECTION DONE (2026-06-21)
`tools/structure_pipeline/doors.py`: a door catalog (door_plank/door_wood/door_iron/door_wood_wide/
door_grand/gate_timber) with a deterministic `select_door(width, purpose, lockable, exterior)` that
the realizer AND the checks share. Variable openings: the selected door drives the carved opening
size (grand entrance = 2x3, bedroom = 1x2 plank, cellar = iron, courtyard = 3x3 gate, lockable
bedroom = panel). Checks: `opening_fit_report` (opening == selected door, in carved air),
`door_selection_report` (fits the wall; lockable portal gets a lockable door). Tests: test_doors.py.

Remaining door work (OPEN):
- **[engine] Free-swinging (physics) doors.** Catalog marks door_grand/gate_timber `swing="free"`,
  but DoorManager only does kinematic open/close. Need physics free-swing (push, momentum, settle).
- **Door handedness / MIRRORING.** All leaves hinge at local X=0 (left-hung). Need: the realizer to
  choose the hinge side so the leaf swings into the clear side (deterministic, vs the current swing
  check that just asks "is SOME side clear"), and mirrored (right-hung) templates (or an engine flip
  flag — engine has rotation but not mirror). Plus a `door_handedness_report` deterministic check.
- More sizes (very wide gates >3, arched-top doors, portcullis) + per-door art polish.

### Lighting fixtures + emission — ✅ CLOSED 2026-08-08 (StructureForge M5), with caveats
Was: lamp props existed but were `glow`-material only — `glow` self-lights its own voxels and
illuminates NOTHING, so structure gen registered zero engine point lights and a "lit" tavern was
black at night. Now: the furnishing LIGHTING pass places the lamps and a lighting pass registers a
REAL point light per emitting fixture (candle_stand / wall_lantern / chandelier **and the hearth
fire**) at its flame height, via a `Deps::addPointLight` callback (engine/core must not link
graphics/). `response.lights_registered` reports the count; rooms with no window, hearth or lamp
are reported as `dark_rooms`. L4: a generated tavern registers a chandelier (1.00,0.72,0.42 @ 2.6)
and a hearth fire (1.00,0.62,0.32 @ 2.0). `LightingPassTest`.

STILL OWED:
- **Persistence.** `LightManager` lights are NOT world-persisted, so generated lighting does not
  survive save/load. The light id is recorded in the fixture's `light` metadata so a rebuild can
  tear it down, but nothing re-creates lights on load. This is an ENGINE gap, not a generator one.
- **Absolute photometry.** Colour (flame ~1700–1850 K) and RELATIVE brightness (candle ≈ 1 cd by
  definition; lantern/chandelier by candle count) are grounded. The absolute `intensity` and the
  hard-cutoff `radius` are ENGINE-UNIT tuning values — the renderer's point light has neither
  candela units nor inverse-square falloff. Flagged NEEDS-RESEARCH rather than dressed up.
- Daylight is approximated by "does the room have a window portal", not by a real daylight
  calculation; no time-of-day gating (lamps burn at noon).

### Materials / textures (user wants more + better)
Candidate additions for interiors/manors: dark/stained wood, plaster/stucco wall, wallpaper,
marble/tile floor, carpet/rug, slate or wood-shingle roof, drapery/curtain. Current 19 materials
skew exterior/terrain. (Adding a material = source PNG in resources/textures/source/ + materials.json
+ rebuild atlas via build_shaders.bat.)

### [realize] Mansion/grand-building SCALE too small
Rooms read cramped: 6-wide rooms + 3-cube ceilings for a "grand" manor. Grand buildings should use
taller ceilings (4-5 cubes) and larger rooms. Fix in the author prompt (per-function scale guidance)
and/or canon (a "grand" ceiling target). Not an engine limit — a tuning/prompt gap.

## Resolved (verified by deterministic checks in tools/structure_pipeline/geometry.py, not by eye)
- **Stair-top blocked** — root cause: the realizer carved the stairwell hole during the lower
  story, then the upper story's floor slab refilled it. Fixed by deferring all stairwell-hole
  carving until after every floor is placed. Caught + confirmed by `stair_clearance_report`
  (per-step headroom).
- **Floating furniture (table top detached)** — caught by `connectivity_report`; table legs now
  reach the underside of the top. Furniture generator self-checks connectivity on write.
- **Door openings too wide for the leaf** — the realizer placed one leaf in any opening; now it
  TILES leaves (`door_leaves_for_width`) so a width-4 grand door is two 2-wide leaves, no gap.
  Confirmed by `opening_fit_report`.
- **Windows at floor level** — realizer now sets a 1-cube sill.
- **Roof didn't cover single-story wings** — realizer now caps EVERY column at the top of the
  highest story occupying it (stepped roof: pitched/flat over the top level, flat-coped over lower
  wings). Caught + confirmed by `roof_coverage_report`.
- **Fixtures clipping walls / overlapping (real sizes)** — `fixture_placement_report` measures the
  actual rotated template footprint (not the spec's f.rect) and checks room-fit + wall-clip +
  fixture-overlap. Caught a real 4x2 counter poking through a wall in examples/house_L.

New deterministic checks now in the build gate (geometry.py, tested in test_geometry.py):
stair per-step headroom, door opening↔leaf fit, floating-component connectivity, real-world
dimensions (BED_SIZES/REFERENCE_DIMS), fixture placement (real footprints), roof coverage,
per-cell room headroom.

> Materials/textures needs moved to a dedicated, actively-maintained doc: **docs/MaterialTextureNeeds.md**.
