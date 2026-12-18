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

> Engine note 2026-12-17: confirmed that every load re-places all game.json structures, also over a saved world. A boot-time measurement on a 401-fill test project was void (the GPU was at 99% from other engines), so the cost per structure is not measured yet. Next: measure on a quiet machine, then skip structures whose cells the saved world already holds.

## 2026-12-17 — skytest — feature-request
Need a project-authoritative way to import or declare 1/8 m terrain and graded roads from conversion tooling. The current game-definition structures only expose metre-scale fill/template placement, and MCP place_voxel/place_voxels_batch likewise expose only world-coordinate cubes, while the engine's canonical VoxFound world is 1/8 m. For a Skyrim terrain conversion I need a documented game.json schema or MCP batch/patch transaction accepting voxel-unit coordinates plus deterministic persistence, so a heightfield road can be rebuilt rather than living only as opaque DB edits. Current command/tool schemas: fill_region {x1..z2} and place_voxels_batch {voxels:[{x,y,z,material}]} have no units/size parameter.

## 2026-12-17 — skytest — feature-request
Need a horse-drawn cart capability for the Skyrim intro comparison: an animated horse actor, harness/cart attachment, path-follow synchronization, and named passenger/driver seat anchors so characters do not clip into the cart. The current game definition can move one prop with move_along_path and independently place animated NPCs, but exposes no mount/vehicle constraint or seat attachment for moving props. Current scene has prop courier_cart plus NPC Cart Driver, and the independent transforms visibly overlap during motion.

> Engine note 2026-12-17: what exists today -- move_along_path `riders` carry NPCs/the camera at fixed offsets from the prop and turn with it, so a driver authored as a rider at a seat offset does not drift from the cart. Not built: seat anchors declared on a prop, sitting poses held on a moving prop, a harness/draft-animal constraint. Building it as a general vehicle/seat feature, not to match a specific existing game.

## 2026-12-18 — EndarSpire2 — feature-request
Data-authored RPG dialogue needs a choice condition and action contract for a dynamic consumable cost derived from a player skill: calculate a cost from authored DC/skill/divisor/minimum rules, interpolate the resulting count into choice text, require that inventory count, and atomically consume it when the choice succeeds. This must work in editor and standalone without project code or hidden proxy actors. Command: engine_guide({"topic":"phyxel-mechanics"}) after engine_guide({"topic":"phyxel-characters"}). Raw result: the mechanics guide exposes give_item/get_inventory/set_inventory_slot and the character guide exposes only story-variable equals/not_equals/gte/lte/exists choice conditions plus story/objective node actions; neither documents player skill queries, inventory-count dialogue conditions, dynamic numeric dialogue tokens, or an inventory-consume dialogue action.

## 2026-12-18 — EndarSpire2 — feature-request
Needed persistent authored ambient emitters for a game scene: each emitter has an active/continuous flag, a sound list, randomized selection and position, interval plus interval variation, pitch and volume variation, positional attenuation, and min/max distance. Command: tools/list filtered for names containing sound|audio|music|emitter. Raw result: only get_music_state, list_sounds, and play_sound were exposed; play_sound is documented as a single sound effect with optional x/y/z and channel, so it cannot represent or persist the emitter contract. Please add a generic game-definition/runtime ambient-emitter schema and MCP readback with deterministic seed/control suitable for cold-load verification.

## 2026-12-18 — skytest — bug
Tree Forge is exposed and accepts flora records in this authored non-streaming world, but the phase-4 restamp never executes. `flora_place_plant {species:"spruce",age:12,x:9,z:10,seed:910,rate:1,pinned:true,force:true}` returned a valid placed record and `restamp_pending:true`; after 13+ seconds, `flora_growth {}` still returns `{mode:"frozen",G:0,restamp_pending:true,restamp_waiting:false,restamp_held:0,restamp_last:null}`, and flora_state shows the record but no completed restamp. Please either run restamps for authored worlds, refuse placement up front with a clear reason, or expose a deterministic project recipe path for placed flora.

## 2026-12-18 — skytest — gotcha
Needed cold reloads of an authored game.json to reproduce exactly the current structure list while iterating the settlement. After removing all legacy fill structures and reducing settlement_templates from 5 to 3, `restart_engine {}` returned success but the screenshot still showed the removed gate/house spanning the road, demonstrating that prior static game-definition placements remained baked in worlds/default.db and accumulated across restarts. Raw restart result: `{ "success": true, "pid": 33556, "args": ["--project","C:\\Users\\jack\\Documents\\PhyxelProjects\\skytest","--port","8123"] }`; subsequent screenshot path was `screenshots/screenshot_20261218_074146_972.png`. Please document/provide an exact reload/reset mode for authored worlds that clears prior definition-owned voxels without requiring manual DB restoration.

## 2026-12-18 — EndarSpire2 — feature-request
Data-authored multi-room interiors need persistent lighting beyond a single global 32-point-light cap, preferably via per-room/per-scene activation or camera-proximity culling while keeping the complete authored collection in game data. This project has 183 exact rigid-room point-light nodes across 14 connected rooms; arbitrarily retaining 32 would leave most rooms incorrectly lit. Command: tools/list inspection for add_point_light. Raw result: description `Add a point light to the scene. Returns the light ID. Max 32 point lights.` Please expose a persistent streamed/culled contract with deterministic list/readback and editor/standalone parity.
