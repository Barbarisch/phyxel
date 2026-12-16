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
Imported or procedurally authored scenes need persistent point and spot lights, but the project schema/API has no scene-light collection that reloads from `game.json`. Please add persistent scene-light authoring/loading with position, type, color, intensity, range, direction/cone, shadow flag, and stable IDs.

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

## 2026-12-16 — EndarSpire2 — bug
The game-session MCP advertises a persistent loot_containers tool, but the promoted editor binary on the configured project port does not implement the corresponding RPG action even after a verified cold restart. Command: loot_containers {op:"list"}. Raw result: POST /api/rpg/loot_containers HTTP 200 with {"error":"Unknown RPG action: loot_containers"}. Please keep the promoted editor executable and its MCP capability surface version-locked so a listed game tool is callable after restart.

> **Triage 2026-12-16 (kept open): cause found - the engine was relaunched from the repo-root phyxel.exe copy (built 11:24), which the build cannot refresh while an engine runs from it; the feature is in build/editor/Release/phyxel.exe (13:49). Fix wanted: launches use a current binary, or refuse a stale one.**

## 2026-12-16 — EndarSpire2 — gotcha
Persistent sliding-door definitions require a `position` field even though the live `register_door` surface describes the door frame as `origin`. A definition containing `motion: slide`, `origin`, `leaves`, and `speed` was rejected at startup with raw result `[ERROR] [Application] Failed to load game definition: Door at index 0 missing 'position'`. Please document the persistent schema alongside the live API or accept `origin` consistently.

## 2026-12-16 — EndarSpire2 — bug
`restart_engine {}` launched a second editor process but did not terminate the existing port owner. Raw result reported `success: true, pid: 8396`; process inspection showed both old PID 45944 and new PID 8396 running, with PID 45944 still listening on port 8120, and the new editor logged `[ERROR] [EngineAPIServer] Port 8120 is already in use`. `stop_engine {}` then stopped only PID 8396 and reported the engine was not running while PID 45944 remained alive. Restart should verify the old project/port process exits before launching and should fail rather than report success if the new process cannot bind.
