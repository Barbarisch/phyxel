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
## 2026-12-16 — EndarSpire2 — gotcha
Large authored-level migrations need a documented preflight and cold-load contract: update the importer, project builder, generated game definition, and project templates together; require every project-relative structure path to exist from the project root; back up before global placement; then cold-start and verify the deferred-placement result reports the exact expected structure count with zero failures. Definition parse success alone is insufficient because switched-world structures are applied later. Please promote this workflow into the project/world authoring guide or scaffold validation.

## 2026-12-16 — EndarSpire2 — bug
An Empty authored world reports booted but allocates no editable switched-region storage, and deferred template placement falsely reports success. Reproduction: boot world.type=Empty with region from [0,0,0] to [2,1,6] and 19 valid grid-8 template structures. Boot report shows build_error empty, chunks_missing=0, loaded_chunks=0 and voxels_written=0; logs then say 19 structures placed, 0 failed. Immediately afterward voxfound_preview census returns {census:{},chunks:0}, count_box returns 'needs lo / hi and a switched region', and writer_log is empty. Please allocate empty region chunks/stores for editable Empty worlds and make template placement fail unless the expected cells are actually written (including clipped/zero-change detection).

## 2026-12-16 — EndarSpire2 — gotcha
For generated game definitions and imported content, validate every flattened dependency index against the union of references retained in its detailed records. Normalization can rename source hook fields, so reusing a source-schema traversal on normalized output may silently omit dependencies even while the detailed records look correct. Make regeneration fail on reference-set mismatches and report expected, indexed, missing, and extra counts.

## 2026-12-16 — EndarSpire2 — gotcha
Import pipelines should distinguish metadata family prefixes, concrete loadable resources, and alternative candidates. Resolve concrete dependencies from the consuming asset before reporting files missing, and measure alternative sets at the consumer level (for example, a dialogue node is covered when at least one candidate resolves). Preserve unresolved alternatives for audit, but do not turn valid prefix or fallback semantics into fatal extraction errors.

## 2026-12-16 — EndarSpire2 — bug
On a cold project boot with deferred authored templates, the player begins simulating before the placed cells are collidable and falls indefinitely even though the final template census is valid. Raw evidence after boot: player_state={grounded:false,position:{x:15.4248,y:-3225935.5,z:20.1215},state:'Fall',velocity:{y:-7955.6753}} while the live world census is 42 chunks and 1,633,564 cells with exact template-union/material parity. POST /api/game/respawn with spawn_point {15.4248,30.85,20.1215} then force_respawn yields after 2 s {grounded:true,position:{15.4248,30.75,20.1215},state:'Land',velocity:{0,0,0}}. Please gate player simulation/spawn until deferred structure placement and collision publication complete, or automatically restage the player afterward.

## 2026-12-16 — EndarSpire2 — feature-request
A game project needs a persistent data-driven door mode for paired or multi-leaf linear sliding doors. The running game toolset only exposes register_door with base_rotation, open_angle, swing_speed, hinge, and thickness, so it can rotate one whole voxel object but cannot translate two leaves in opposite local directions. Please add a generic linear/multi-leaf motion schema with per-leaf template/offset/open translation, speed, collision following the moving leaves, lock/open/close/toggle parity, authored game-definition loading, save/load persistence, and list_doors reporting live offset and settled state. Raw result from the available tool schema: register_door required placed_object_id/template_name and offered open_angle/swing_speed/hinge; no translation or leaf fields.

## 2026-12-16 — EndarSpire2 — feature-request
A voxel game project importing one-sided interior surface meshes needs an authorable render-face visibility mask (and independent collision ownership) so an interior wall can render from its intended side without becoming a visible exterior slab. Current surface voxelization necessarily emits ordinary two-sided solid voxel faces; from an out-of-bounds/free-camera exterior view, backfaces that the source renderer culled appear as large walls. Please support a generic template/surface representation for one-sided render-only faces or per-face side masks while retaining a separate collision shell. Raw runtime result: an outside free-camera screenshot showed the backs of otherwise-correct interior wall surfaces as solid slabs; the converted source nodes were render-enabled and required for the playable interior, so filtering them would delete the room walls.

## 2026-12-16 — EndarSpire2 — bug
Project-defined transparent materials on fine-grid authored structures render opaque against a space sky after a cold load. Reproduction: define a project material with top-level alpha 0.02, place fine-grid cells using it in an authored structure, set sky.mode to space, and compare a fixed camera looking through the pane with the same pose moved just beyond it. GET /api/materials reports the material and POST /api/debug/voxfound_preview {"census":true} reports all expected cells; the log reports "OIT transparent pipeline created" and "voxfound OIT (glass) pipeline created". Raw results from the comparison: inside pose POST /api/camera => {"success":true,"path_stopped":false,"control_scheme":"tank","rig":""}, screenshot shows no stars through the pane; outside pose returns the same camera result and the screenshot shows the dense starfield in the identical direction. Please ensure project-merged alpha reaches fine-grid face flags/OIT classification on cold structure placement, and expose alpha/transparent classification in GET /api/materials or a debug readback so game sessions can verify it.

> **Engine triage 2026-12-16 (TABLED by the owner, a priority to come back to):** code read finds alpha parsed, the transparent flag set when alpha < 0.99, opaque + depth-prepass skipping it and the OIT pass drawing it over the sky - nothing visibly wrong. Next step is a runtime repro in a small project (space sky + one 0.02-alpha pane vs engine Glass) - it needs a test engine.

## 2026-12-16 — EndarSpire2 — gotcha
Reusable authored-asset import guidance needs two explicit validation rules. First, base-model render nodes and animation controller nodes can reuse names; a flat parser that continues through animation blocks can overwrite bind-pose meshes, so structural parsing should stop at the first animation block or namespace controllers and assert retained mesh/triangle counts. Second, texture pixels alone do not define the material: embedded blend/transparency metadata may be the only indication that a surface is see-through, so extraction inventories and generated material definitions must preserve and audit it. In the current project, applying those rules changed a parser from animation-overwritten geometry to stable bind-pose geometry and identified two additive surfaces that an RGB-only pass had emitted as opaque. Please incorporate these as generic import-guide checks or converter validation fixtures.

## 2026-12-16 — EndarSpire2 — feature-request
Authored fine-grid structures need a way to preserve continuous source UV mapping across multiple one-metre parent cubes. Current template records accept only B x y z w h d material, and the voxel renderer restarts each material face texture at every parent cube; an imported multi-metre textured surface therefore displays many miniature copies of the complete texture instead of one correctly mapped image. Raw reproduction: voxelize a roughly 5.6 m by 3 m textured architectural panel into a grid-8 template using one material, cold-load it, and inspect the panel; the source image repeats about five times horizontally and three times vertically. The documented kinematic uvOffset/uvScale only slices subvoxels within one parent cube and does not provide authored source UVs for static template faces. Please add a generic structure/import path for per-face UV offset/scale or mesh-baked continuous UVs that survives static placement and can later move as a multi-leaf object, with template validation and runtime readback. Creating one cropped material per parent tile is not scalable and exhausts the material palette.

## 2026-12-16 — EndarSpire2 — feature-request
A scripted opening sequence needs a timer or region trigger to start a named NPC's already-attached dialogue tree without duplicating the tree in the action. Probe: add_trigger accepted {id:"temp_dialogue_start_probe", when:{event:"probe_never"}, then:[{type:"start_dialogue",npc:"Guide"}]}; fire_trigger returned {success:true, executed:["start_dialogue"]}, but get_dialogue_state returned {active:false} and the engine log raw result was `Unknown trigger action type 'start_dialogue'`. Please add a host action that resolves the named NPC and starts its attached provider, with trigger/dialogue action parity and an observable failure result.

## 2026-12-16 — EndarSpire2 — feature-request
Data-driven conversations need authored per-node recorded audio, ideally a node audio/sound field routed to the Voice channel with stop/replace behavior on advance; supporting play_sound in the shared host-action vocabulary would also unblock a temporary data mapping. Probe: add_trigger accepted {then:[{type:"play_sound",file:"voices/line_001.wav",channel:"Voice"}]}; fire_trigger returned {success:true, executed:["play_sound"]}, while the engine log raw result was `Unknown trigger action type 'play_sound'`. The standalone play_sound API already exists, but dialogue/trigger actions cannot invoke it.

## 2026-12-16 — EndarSpire2 — bug
Hot-loading a valid game definition into an already loaded project duplicates the player instead of replacing or reusing it. Command: POST /api/game/load_definition with the current definition returned {action:"load_game_definition",async_id:"1",status:"accepted"}; get_world_state then returned entity_count:3 with `player` and `animated_2` both type `animated` at exactly {x:15.4247999,y:30.75,z:20.1215}, plus the one authored NPC. A definition reload should leave exactly one player, or explicitly reject hot reload when replacement is unsafe.

## 2026-12-16 — EndarSpire2 — feature-request
A data-authored level needs persistent interactable loot containers in the editor and game-definition loader. The engine already contains a LootContainerManager with loadDefinitions, interaction prompts, contents, transfers, open/empty events, and UI, but no game-definition load path or editor host wiring is available. Raw editor probe: `POST /api/rpg/loot_containers {}` returned `{"error":"Unknown RPG action: loot_containers"}`. Please expose a top-level generic container array (stable id, name, position, contents, lock/key, events, optional visual template/animations), register its interaction fixture, render the same container UI in editor and standalone, and make open/empty events available to triggers.

## 2026-12-16 — EndarSpire2 — bug
On a cold project start with deferred grid-8 structures, an authored NPC begins simulating before the final floor collision is usable even when the player stages correctly. Command: get_world_state after the engine became API-responsive. Raw result: player position={x:15.4247999,y:30.75,z:20.1215}, authored NPC position={x:22.8836937,y:29.375,z:20.6108017}, while the NPC definition position was {x:22.883694,y:30.724999,z:20.610802}; entity_count=2. Please stage authored NPC physics only after deferred structure collision publication, or restage them once collision is ready.

