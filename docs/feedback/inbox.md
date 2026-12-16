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

## 2026-12-16 — EndarSpire2 — feature-request
A voxel game project importing one-sided interior surface meshes needs an authorable render-face visibility mask (and independent collision ownership) so an interior wall can render from its intended side without becoming a visible exterior slab. Current surface voxelization necessarily emits ordinary two-sided solid voxel faces; from an out-of-bounds/free-camera exterior view, backfaces that the source renderer culled appear as large walls. Please support a generic template/surface representation for one-sided render-only faces or per-face side masks while retaining a separate collision shell. Raw runtime result: an outside free-camera screenshot showed the backs of otherwise-correct interior wall surfaces as solid slabs; the converted source nodes were render-enabled and required for the playable interior, so filtering them would delete the room walls.

## 2026-12-16 — EndarSpire2 — bug
Project-defined transparent materials on fine-grid authored structures render opaque against a space sky after a cold load. Reproduction: define a project material with top-level alpha 0.02, place fine-grid cells using it in an authored structure, set sky.mode to space, and compare a fixed camera looking through the pane with the same pose moved just beyond it. GET /api/materials reports the material and POST /api/debug/voxfound_preview {"census":true} reports all expected cells; the log reports "OIT transparent pipeline created" and "voxfound OIT (glass) pipeline created". Raw results from the comparison: inside pose POST /api/camera => {"success":true,"path_stopped":false,"control_scheme":"tank","rig":""}, screenshot shows no stars through the pane; outside pose returns the same camera result and the screenshot shows the dense starfield in the identical direction. Please ensure project-merged alpha reaches fine-grid face flags/OIT classification on cold structure placement, and expose alpha/transparent classification in GET /api/materials or a debug readback so game sessions can verify it.

> **Engine triage 2026-12-16 (TABLED by the owner, a priority to come back to):** code read finds alpha parsed, the transparent flag set when alpha < 0.99, opaque + depth-prepass skipping it and the OIT pass drawing it over the sky - nothing visibly wrong. Next step is a runtime repro in a small project (space sky + one 0.02-alpha pane vs engine Glass) - it needs a test engine.

## 2026-12-16 — EndarSpire2 — feature-request
Authored fine-grid structures need a way to preserve continuous source UV mapping across multiple one-metre parent cubes. Current template records accept only B x y z w h d material, and the voxel renderer restarts each material face texture at every parent cube; an imported multi-metre textured surface therefore displays many miniature copies of the complete texture instead of one correctly mapped image. Raw reproduction: voxelize a roughly 5.6 m by 3 m textured architectural panel into a grid-8 template using one material, cold-load it, and inspect the panel; the source image repeats about five times horizontally and three times vertically. The documented kinematic uvOffset/uvScale only slices subvoxels within one parent cube and does not provide authored source UVs for static template faces. Please add a generic structure/import path for per-face UV offset/scale or mesh-baked continuous UVs that survives static placement and can later move as a multi-leaf object, with template validation and runtime readback. Creating one cropped material per parent tile is not scalable and exhausts the material palette.

> **Triage 2026-12-16 (kept open, owner decision pending): one image stretched over many 1 m cubes goes against the per-cube tile look; recommended archive unless the owner wants it.**

## 2026-12-16 — EndarSpire2 — gotcha
A game project opened in the editor cannot playtest loot transfer by default because the shared player inventory is initialized with all 36 slots filled by 64-count building-material stacks. Command: loot_containers {action:"take_all",id:"test_container"} returned raw result {success:false,moved:0,empty:false,error:"the player's inventory is full"}; get_inventory then showed size:36 with slots 0-35 all occupied by editor materials. Clearing two slots made the same container transfer succeed. Please separate the editor build palette from gameplay inventory, or reserve free gameplay slots / provide a documented playtest inventory mode so project containers work without manual destructive setup.

## 2026-12-16 — EndarSpire2 — feature-request
A data-authored sequence needs to lock a persistent door initially and unlock it from a story/container trigger after an objective is satisfied. Door definitions expose locked:true/false and the live surface exposes open/close/toggle, but there is no lock/unlock tool or documented shared trigger action. Commands lock_door {} and unlock_door {} returned raw result {error:"Unknown tool: lock_door"} and {error:"Unknown tool: unlock_door"}. Please add persistent lock_door/unlock_door host actions and matching MCP tools that address a stable door ID, emit success/failure events, and work in editor and standalone so gameplay gates do not require replacing the door or scripting engine internals.

## 2026-12-16 — EndarSpire2 — bug
The UISystem loot-container modal displays enabled Take all and Close buttons but left-clicking either button in the editor does nothing, leaving the modal stuck and gameplay input blocked. Runtime evidence screenshot screenshots/screenshot_20261216_151843_492.png shows the active empty container modal after repeated clicks. Command loot_containers {action:"close",id:"end_locker01"} returned raw result {success:true} and immediately dismissed it, so container state is responsive but mouse button activation/hit-testing is not. Please make container buttons receive pointer clicks in editor and standalone and allow Escape as a reliable close path.

## 2026-12-16 — EndarSpire2 — feature-request
JSON-authored third-person camera rigs need built-in wall/ceiling collision so the chase camera shortens its boom instead of entering solid level geometry and obscuring the player view. In a confined interior, screenshot screenshots/screenshot_20261216_151843_492.png shows most of the viewport covered by the wall containing the camera. Command get_camera returned raw mode:"third_person", position:{x:8.894227981567383,y:32.703643798828125,z:21.244037628173828}, pitch:-19.39996337890625, yaw:-358.8003234863281. The game-session guide currently says wall-aware cameras require a custom C++ rig, which leaves JSON-only projects unable to solve this. Please add declarative collision/boom radius, minimum distance, recovery smoothing, and obstruction filtering to the built-in third-person rig.

## 2026-12-16 — EndarSpire2 — feature-request
Imported levels need render-only decal/overlay primitives for authored damage, scorch, dirt, signage, and similar alpha-masked surfaces, with continuous source UVs and no collision ownership. Converting an overlay plane into ordinary fine-grid structural cells repeats the entire damage texture on each one-metre parent face and can replace or interfere with the underlying floor. Current audit evidence found 7,618 cells using two damage-overlay materials across six structures, while the existing template format carries only box geometry plus a material. Please add project-owned decal definitions or render-only textured faces with transform, UV offset/scale, alpha/blend mode, depth bias, and optional projection so importers can preserve damage marks without voxelizing them as solids.
