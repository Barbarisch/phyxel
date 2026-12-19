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

> Engine note 2026-12-18: built - a load over a saved world now skips game.json structures the save already holds (the definition ledger; see the archived 2026-12-18 skytest gotcha). On a 302-entry test the placement phase was only 0.1 s, so the 32 s you saw was likely spent elsewhere (your world was reset at 07:42, so it could not be re-measured). After updating: load once, save_world, then restart_engine and report the time to the first responsive call and the "Deferred world content applied" line from the log.

## 2026-12-17 — skytest — feature-request
Need a horse-drawn cart capability for the Skyrim intro comparison: an animated horse actor, harness/cart attachment, path-follow synchronization, and named passenger/driver seat anchors so characters do not clip into the cart. The current game definition can move one prop with move_along_path and independently place animated NPCs, but exposes no mount/vehicle constraint or seat attachment for moving props. Current scene has prop courier_cart plus NPC Cart Driver, and the independent transforms visibly overlap during motion.

> Engine note 2026-12-17: what exists today -- move_along_path `riders` carry NPCs/the camera at fixed offsets from the prop and turn with it, so a driver authored as a rider at a seat offset does not drift from the cart. Not built: seat anchors declared on a prop, sitting poses held on a moving prop, a harness/draft-animal constraint. Building it as a general vehicle/seat feature, not to match a specific existing game.

## 2026-12-18 — skytest — bug
Needed to cold-load an extended authored valley after deterministic audit. Expanding game.json from 993 terrain fill structures / 61,311 fill voxels to 2,079 compact fill structures / 134,507 fill voxels caused launch_engine to return `{ "success": true, "pid": 47072 }`, but `engine_running {}` remained `{ "process_alive": true, "api_responsive": false, "pid": 47072 }` for more than 150 seconds; Windows reported Responding=True, CPU~6s, working set~1.38GB. The prior 993-structure world reached API readiness in about 30-60s. Please add progress/limits or optimize authored game.json structure loading so a modest 65x191m valley cannot silently stall startup.

> Engine note 2026-12-18: could not reproduce on the current build - a cold load of 2,079 fills (124,740 cube voxels, random 5x3x4 boxes over a 64 x 192 m valley) placed all of them in 14 s (~7 ms each) and the API answered. The heightfield structure (built today) replaces thousands of fills with one entry. If it still stalls after restarting on the promoted build, attach the game.json and the time of the launch.

## 2026-12-18 — EndarSpire2 — feature-request
A third-person interior camera needs an occlusion-quality fallback after collision shortens the boom. At a tight column checkpoint, `set_camera {mode:"third_person",control_scheme:"fps",yaw:90,pitch:-12}` followed by `get_camera` returned player `(34,33,147)` and camera `(34,34.455482482910156,145.09234619140625)` (about 2.4 m), correctly preventing wall penetration but leaving the player model and column across most of the viewport; a second checkpoint compressed to about 1.3 m. Cold A/B with `adaptiveShoulder:false` versus `true` returned the identical camera position at the same pose. Please add an occlusion-aware lateral/shoulder solve and/or near-camera player fade so collision-safe cameras remain readable in narrow interiors.

## 2026-12-18 — skytest — feature-request
Need a first-class Meshy.ai asset pipeline in the Phyxel MCP for higher-quality Skyrim-comparison stand-ins. The current `phyxel-assets` guide only offers BlockSmith text→bbmodel→voxel for small props, and searching the callable toolset found no Meshy, GLB/GLTF/FBX/OBJ import, or mesh-to-voxel endpoint. Please add MCP operations such as `meshy_generate` (text/image-to-3D using a user-provided Meshy API key stored securely, never echoed), `meshy_job_status`/cancel, `meshy_import` (download selected GLB/FBX/OBJ result plus textures), and `voxelize_mesh`/`meshy_generate_voxel` with target world size, grid resolution (including grid-8), orientation/up-axis, material or texture-color quantization, hollow/solid option, decimation, project-local output path, metadata/bounds, and automatic `inspect_template` screenshots. It should support async jobs, caching by Meshy task ID, attribution/license metadata, retries, and produce authoritative project-local `.voxel` assets usable from game.json without modifying engine-global resources.

## 2026-12-18 — EndarSpire2 — feature-request
A reusable finite NPC sequence needs a head-only look/turn action that does not rotate or replace the full-body locomotion pose. The source choreography requests left/right head turns, but `list_entity_animations({"id":"Starboard Sith Runner"})` returned `{"success":true,"animations":[...,{"name":"left_turn","duration":1.1666666},{"name":"right_turn","duration":1.1666666},... ]}` with no head-only turn clip, so `play_npc_animation` can only substitute a visibly different full-body turn. Please add a generic declarative action such as `look_npc_at` / `turn_npc_head` with NPC, direction or target, duration, and head-vs-body mode, or support an additive head-look layer addressable from trigger actions.
