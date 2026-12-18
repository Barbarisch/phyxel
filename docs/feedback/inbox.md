# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
## 2026-12-16 — EndarSpire2 — feature-request
Projects need runtime playback of pre-rendered video sequences with audio, skip handling, completion events, and declarative transitions into gameplay. Please add a packaged-game video surface and `game.json` sequence action supporting at least a common distributable format such as MP4/WebM, with conversion into that format handled by project tooling.

> **Triage 2026-12-16 (kept open):** filed by EndarSpire2, a recreation of an existing game (KOTOR's opening); engine work is not done for that project. Judge this as a general engine feature for original games, on its own merits.

## 2026-12-16 — EndarSpire2 — feature-request
Projects need a documented bridge from common external skeletal-animation interchange data into `.anim`. Please provide an importer or conversion API that preserves skeleton hierarchy, skin weights, named clips, root motion, and material assignments. A format-neutral intermediate representation or support for an established interchange format would let project tooling supply legally obtained source data without requiring engine-specific converters for every source format.

> **Triage 2026-12-16 (kept open):** filed by EndarSpire2, a recreation of an existing game (KOTOR's opening); engine work is not done for that project. Judge this as a general engine feature for original games, on its own merits.

## 2026-12-17 — EndarSpire2 — bug
Large authored interiors that use the documented fine-grid material face variants (`<material>#show=<faces>`) can exceed the switched-world material palette even when they use only a small set of base materials, because each base-material/mask combination consumes palette capacity. Needed to cold-load a deterministic one-sided-surface import while preserving collision and source-facing visibility; the offline template audit retained identical occupancy, but launching the project and running `get_engine_logs {"lines":500}` returned repeated `GameDefinitionLoader] Grid-8 template on the switched world: FAILED {"error":"palette full (256)","success":false,"world":"voxfound"}` and then `Deferred world content applied on the switched world: 3 structures, 47 failed, 5 doors (PARTIAL; skipped=["structures"])`. Please make render-face masks scalable independently of the 256-entry base-material palette, or otherwise support the full documented variant combination space for authored levels.

> **Engine 2026-12-17: confirmed, structural - PARTLY ADDRESSED, OPEN.** The switched world stores one byte per voxel, so the palette holds 256 entries and every distinct `material#mask` name took one. Now (both shipped): (1) every variant name is normalized to one spelling (`#show=+x` and the equivalent `#hide=...` share a slot); (2) when a 1/8 m template is placed, mask bits on faces covered by an opaque solid cell of the same template are dropped (they never draw), and a variant left hiding nothing becomes the plain material. A 3-cell wall authored as all `Stone#show=+x` now uses `Stone` + `Stone#hide=-x` (+ rim masks) instead of one mask per cell, and still renders one-sided (live). "palette full" now says how many slots are materials vs variants. Please re-run the one-sided import and report the new error text if it still overflows: surfaces that genuinely expose many different face combinations (stair-stepped curves) can still exceed 256, and the full fix for that is a per-voxel face-mask layer beside the material byte (storage + save format + GPU face build), which is a design item.

> **Engine 2026-12-17 21:30:** your 21:19 cold load (build with the fix) placed 49 structures, 0 failed - but your current templates use no `#show`/`#hide` variants, so this does not yet exercise the fix. Re-run the one-sided import itself and report the result.

## 2026-12-17 — skytest — gotcha
Frostline Crossing now has a deterministic terrain recipe with 408 generated terrain fills / 75,006 fill cells plus 16 tree templates. After save_world(all:true), restart_engine remains engine_busy for more than 32 seconds before the game loop responds, apparently replaying game.json structures against the already-saved world DB. The level needs a supported pre-baked/static-world workflow that cold-loads the saved chunks without reapplying or rechecking every authored fill/template, while keeping game.json or a generator as source of truth.

## 2026-12-17 — skytest — feature-request
Need a project-authoritative way to import or declare 1/8 m terrain and graded roads from conversion tooling. The current game-definition structures only expose metre-scale fill/template placement, and MCP place_voxel/place_voxels_batch likewise expose only world-coordinate cubes, while the engine's canonical VoxFound world is 1/8 m. For a Skyrim terrain conversion I need a documented game.json schema or MCP batch/patch transaction accepting voxel-unit coordinates plus deterministic persistence, so a heightfield road can be rebuilt rather than living only as opaque DB edits. Current command/tool schemas: fill_region {x1..z2} and place_voxels_batch {voxels:[{x,y,z,material}]} have no units/size parameter.

## 2026-12-17 — skytest — feature-request
Need a horse-drawn cart capability for the Skyrim intro comparison: an animated horse actor, harness/cart attachment, path-follow synchronization, and named passenger/driver seat anchors so characters do not clip into the cart. The current game definition can move one prop with move_along_path and independently place animated NPCs, but exposes no mount/vehicle constraint or seat attachment for moving props. Current scene has prop courier_cart plus NPC Cart Driver, and the independent transforms visibly overlap during motion.

## 2026-12-17 — skytest — gotcha
Needed a native Mountains world with more than 32 m vertical range. A game.json world request from {-2,0,-2} to {2,1,2}, heightScale 34, generated successfully but get_terrain_height returned surface_y:63 at every sampled x/z and the viewport was black/zero visible faces from below; the earlier {-3,0,-3}..{3,0,3} y=0 request returned surface_y:31 everywhere. The generator appears to fill each requested vertical chunk through its ceiling instead of producing one continuous heightfield, and the guide does not warn that Mountains must be limited below a single Y chunk. Raw commands: get_terrain_height {x:0,z:0,min_y:0,max_y:96} => {surface_y:63,spawn_y:64}; at x/z grids all values were 63.

## 2026-12-17 — skytest — bug
Native generated terrain is unusable in this project build: both world.type Mountains and Perlin with from {-3,0,-3} to {3,0,3}, seed 1789 and params {frequency:0.018,heightScale:12,octaves:5,persistence:0.52,lacunarity:2,stoneLevel:10} load without errors but get_terrain_height returns surface_y:31 at every sampled x/z and render stats report zero visible faces from a camera above the world (black viewport). A 5x5x2 Mountains attempt similarly returned surface_y:63 everywhere. Raw command get_terrain_height {x:0,z:0,min_y:0,max_y:64} => {surface_y:31,spawn_y:32}; identical at (-48,-48),(0,-48),(48,0),(0,48). Expected varied natural terrain below the chunk ceiling.

## 2026-12-17 — skytest — gotcha
Needed a horse stand-in and called generate_asset name=skytest_nordic_cart_horse, Release, max_rounds=2, quality_threshold=7 with a grounded Nordic draft-horse prompt. The MCP call timed out after 300 seconds and no matching .voxel file exists under resources/templates, so the pipeline produced no recoverable asset or background job id. Raw result: `tool call failed for phyxel/generate_asset: timed out awaiting tools/call after 300s`. Please make generation async/job-backed or preserve partial output on timeout.
