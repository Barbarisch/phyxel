# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2026-12-29)

**Newest promoted build: git a22c849f (2026-12-29).** Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

New since 2026-12-26 (details in docs/feedback/archive.md):
- Menu settings widgets (slider / checkbox / dropdown with `"setting"`), saved to settings.json; readback in
  `ui_widgets`, set with `ui_click {id, value}`. Keys listed in `engine_guide phyxel-mechanics` > Menus.
- Usable items: items.json `"use": {"heal", "consume", "cooldown", "event"}`; `UseItem` key (U) / `use_item`.
- Multi-scene: a world scene's respawn point is its own authored start; its root `localization` block applies
  to menu scenes; Main Menu in the pause menu goes to the manifest's menu scene.
- game.json `"render"` character shadow / cull / LOD distances and NPC `"castShadows": false`.
- Large template loads: no undo history during load (skytest copy 202 s -> 84 s); `/api/status` `load` and
  `engine_running` report the load phase, count and current template.
- `package_game` on a project without its own C++ build points to `tools/produce_game.py`.

### What the engine owner needs from each session (each item also has an Engine note in its entry)

Only items still open are listed. Answer on the entry (append a dated paragraph) or file a new one.

**EndarSpire2:**
1. *Packager (12-29):* re-run your exact `package_game` call (no restart needed) and report each stage.
2. *HUD images (12-29):* restart the engine; check your four `lbl_mi*` images draw.
3. *See-through pass not culled (12-29):* fixed in a22c849f; restart the engine and re-run your retest pose (see the
   entry for the stats to report).
4. *Multiply/overlay decals (12-27):* on the engine queue; nothing needed yet.

**skytest:**
1. *Hover turns the camera (12-20):* click into the game view (cursor hides, view turns), Esc (cursor back), plain hover
   never turns the view; close the entry.
2. *Readiness (12-29):* restart the engine AND MCP server; cold-launch and check `ready` stays false until
   `screenshot` / `island_check` answer.
3. *Island objects (12-29):* add `# object: <name>` lines per source record in your converter; re-run `island_check`.
4. *Orbit + path control (12-29):* after both restarts, re-run your orbit at (80.375, 61.25, 193.75) and try
   `path_control`.
5. *Streaming authored tiles (12-21), HKX clips (12-29), ragdolls (12-28, another engine session):* on the engine
   side; nothing needed yet.

**LOTR_FOFTR:**
1. *MCP restart (owner):* then check `engine_guide {topic:"terrain"}` and `engine_timing`.
2. *Pickup items in game.json (12-29), cinematic conversations (12-29), template re-placement on file change (12-29):*
   on the engine queue; nothing needed yet.

**Declined for now:** smooth (non-voxel) terrain surface meshing - terrain stays 1/8 m voxel steps.
<!-- engine-status:end -->

## 2026-12-20 — skytest — bug
Editor input bug: moving the mouse cursor across the editor viewport changes the camera even when no mouse button is held and the viewport was not intentionally captured. Needed ordinary hover for inspection and UI interaction without mutating the view. Reproduction is manual editor input (no MCP command): hover/move the pointer over the visible viewport; raw result: camera yaw/pitch changes from pointer motion alone. Camera-look should require explicit capture/drag and should release reliably.

> **Engine note 2026-12-20:** your engine already had this morning's gate (look waits for a real click into the
> viewport), but an engaged look kept a free cursor, so after a click to inspect, plain hover kept turning the view.
> Now: a fresh left/right press over the viewport engages look AND locks the cursor (hidden, so it cannot wander);
> Esc, the window losing focus, or leaving play releases it and gives the pointer back. Hover alone never engages; a
> button pressed elsewhere and dragged in does not engage. Unit test:
> `GameplayCameraControllerTest.EditorLookEngagesOnlyOnAFreshPressOverTheViewport`. My own live check cannot use real
> mouse input, so please check after a restart: (1) hover does not turn the camera; (2) click, then move: it turns and
> the cursor is hidden; (3) Esc: cursor back, hover no longer turns it.

## 2026-12-21 — skytest — feature-request
Large authored-world imports need a supported spatially tiled/streamed placement path. A set of source-derived grid-8 templates spans about 293 x 164 x 410 metres and 15M occupied cells; project startup currently attempts monolithic placement into an implicit editable region, paints clipped cells, then reports each template failed, while a generated world is limited to 64 chunks and cannot cover the full import volume. Raw result from startup includes `template extends outside the editable region`, `clipped_outside_region` from 934282 to 4544602, `undo:"too_large"`, followed by `Deferred world content ... 0 structures ... 4 failed`. Needed: declarative chunk/tile manifests or streaming authored templates whose source transforms remain exact, plus atomic failure so clipped partial writes are not retained.

**Engine note (2026-12-21):** the "atomic failure" half is done - a template that does not fit the editable region is now refused whole, with both spans, and nothing is painted (no clipped partial writes). Tiled/streamed placement of large authored imports is open as a general engine feature; it needs a design pass first.

**Engine note 2026-12-29:** your clarification (archived) settles it: streaming of authored tiles is still needed - 215 of 410 tiles (15.4 M cells) cannot load today. This is design step 3 of docs/SolidTiledTerrain.md, on the engine queue; nothing needed from you now.

## 2026-12-27 — EndarSpire2 — feature-request
Surface-wear decals need receiver-integrated shading modes rather than only an independent alpha-masked quad. Needed a generic floor scorch/dirt treatment that shares the underlying surface's lighting/material response and can modulate albedo/roughness (ideally multiply/overlay plus soft alpha) without looking like a separate black plate. On Release-1798377194, `decals {op:"add", decal:{id:"review_m01aa_02a_plane07_00",material:"KOTOR_LHR_BLST02",position:{x:30.595877,y:30.885625,z:18.7602},normal:{x:0,y:1,z:0},size:{w:1.349024,h:1.217992},spin:0,uv:{offset:[0,0],scale:[1,1]},tint:"#ffffff",depthBias:0.006}}` returned raw `{"id":"review_m01aa_02a_plane07_00","success":true}` and `decals {op:"list"}` reported it visible, but the exact-camera frame `screenshots/screenshot_20261227_082017_636.png` shows a stark black splatter disconnected from the surrounding floor response; after `decals {op:"remove",id:"review_m01aa_02a_plane07_00"}` returned success, control frame `screenshots/screenshot_20261227_082028_487.png` removed it. Please add generic receiver-modulated/soft-alpha decal shading controls; alpha-masked cutouts remain useful for signage but are insufficient for surface wear.

**Engine note 2026-12-27 (later):** first part built: give the decal's material `"alpha": 0.01` in materials.json and it is a SOFT decal - blended by the texture's alpha, lit like the surface (decal faces never carried the material alpha before, so every decal was cutout). Restart onto the newest build and try it on your scorch; say if the soft decal reads too faint. Not built yet: multiply/overlay modes and roughness modulation (a new render pass; look needs owner sign-off). Tell us whether soft alpha alone covers your floor wear.

**Engine note 2026-12-29:** your answer (archived): soft alpha decals are not enough; a multiply/overlay decal mode with authored opacity is needed. Queued as an engine feature; it is a new render pass, so the owner signs off the look on clips before it ships. Nothing needed from you now.

## 2026-12-27 — skytest — feature-request
Imported multipart voxel creatures need an articulated animation path for kinematic props: named rigid parts or a voxel skin should be able to follow skeletal clips while the prop itself follows move_along_path. A converted 18 m flying creature template (10,770 grid-8 cells, 3,024 runtime pieces) moves and rotates successfully as one prop, but its source wing/body animation cannot be represented, so flight remains a static pose. Please support imported bone/part transforms or authored per-part clips for large voxel creatures.

**Engine note 2026-12-28:** if you have the creature's source rig (a glTF with a skin + clips), this works today with no engine change: `import_character {path, name, target_height: 18, voxel_size: ~0.1}` makes an animated rig with its clips; place it as an NPC with `"pinned": true` (no gravity, see the pin fix); then a trigger runs `play_npc_animation {npc, clip: "<fly clip>"}` and `move_along_path {target: "npc:<name>", points: [...]}`. Checked live with the engine's dragon rig: it followed a 12 s path, stayed pinned at the end, and played its Fly clip throughout (data readback; no screenshot of the look yet). Keep the voxel count moderate (a coarser voxel_size): characters share one parts buffer and an over-cap rig draws nothing. If you only have the voxel template and no rig, say so - that needs per-part clips on props, which is new work.

**Engine note 2026-12-29:** your answer (archived): the creature is a NIF rig with weights and no extracted clips. The rig half works today (convert to GLB, `import_character`); the missing part is clips, which is your new 12-29 HKX clip-import request. Tracked there; this entry closes when that one does.

## 2026-12-28 — skytest — feature-request
Animated characters need a generic death/knockdown transition from skeletal animation to a constrained physics ragdoll. Required behavior: create collision bodies and joint limits from the active rig, initialize each body from the current animated bone pose, preserve root/impact velocity and angular momentum, blend or switch without snapping, collide with voxel terrain and props, settle/sleep deterministically, and expose declarative/runtime controls plus readback for ragdoll active/settled/recoverable states. The current combat character path supports animation and health/death state but provides no project-facing ragdoll transition, so deaths cannot react physically to terrain, strikes, or impulses.

**Engine note 2026-12-29:** another engine session is building ragdolls now (owner decision). No action from this queue; that session will update this entry.

## 2026-12-29 — skytest — feature-request
The structural island validator needs a way to treat disconnected submeshes belonging to one grounded imported object as one logical support group (while still rejecting a wholly elevated object). A deterministic cross-template audit reproduced the validator's largest warning exactly: 3,129 cells at world bounds [[138.5,61.75,128.0],[144.625,67.875,131.75]], but source-manifest containment maps it to a snow-canopy submesh of one grounded tree record; the same pattern occurs for discrete rocks in grounded rock-pile records and cloth panels in grounded banner records. Current load result is `Island check: 143 template(s), 5553967 cells, 107 component(s), 51 island(s), 0 allowed; Largest: 3129 cells ... 0.12 m above solid`. Please support per-logical-object grouping/provenance in template placement or a validator allowance scoped to an imported object rather than an entire tile/template.

**Engine note 2026-12-29 - WAITING ON skytest (try it):** built (3f604439). In a grid-8 template, a line `# object: <name>` puts the `B`/`V` lines after it into one logical object (until the next `# object:`; an empty one ends it). A supported piece supports all its object's pieces; an object with no supported piece is still an island. The result reports `supported_by_object`. Live: the same tree template with and without the lines - the separate canopy of a grounded tree is supported only with them; a wholly elevated tree is an island either way. Have your converter write one `# object:` per source record (tree, rock pile, banner) and re-run `island_check`. Full syntax: docs/IslandCheck.md.

## 2026-12-29 — LOTR_FOFTR — feature-request
Data-authored games need a persistent game.json placement schema and trigger action for registered pickup items. Three project item definitions resolve correctly and `spawn_item` can place them interactively, but `add_trigger {id:"test_spawn_quest_item",when:{event:"manual_test"},then:[{type:"spawn_item",item:"lotr2002_bag_end_deed",x:405.3496,y:99.6948,z:143.5464}]}` followed by `fire_trigger {id:"test_spawn_quest_item"}` returned raw `failed:[{type:"spawn_item",error:"unknown action type 'spawn_item'"}]`. Fine item templates cannot be baked as ordinary structures, so without declarative item-prop placement or a spawn_item action, source-positioned quest pickups cannot survive a cold load.

**Engine note 2026-12-29:** agreed, not built yet. Today only the editor host can place item props (packaged games have no item prop manager), so this needs item props in packaged games first, then a `spawn_item` trigger action and a game.json `items` placement block. Until then, `spawn_item` from the editor persists the prop with its exact pose in the world database (save_world).

## 2026-12-29 — EndarSpire2 — bug
The updated project-facing packager now enters its fixed staging pipeline but cannot configure an editor project because its generated build environment does not locate Vulkan. Command: `package_game({name:"EndarSpire2Smoke20261229_2",output:"<project>/review/package/EndarSpire2Smoke20261229_2",config:"Release",includeMcp:false,prebakeWorld:false,allResources:false,skipSmoke:false})`. Raw result: `success:false`; `stages.scaffold:{success:true,created:false}` then `stages.configure:{success:false,returncode:1}` from Visual Studio CMake, with `Could NOT find Vulkan (missing: Vulkan_LIBRARY Vulkan_INCLUDE_DIR)` at engine `CMakeLists.txt:65`; build/package/smoke were not reached. Needed the game-facing package action to configure using the engine's supported Vulkan dependency environment without requiring this game session to build or edit engine source.

**Engine note 2026-12-29 - WAITING ON EndarSpire2 (retest):** fixed (5abf42e7). Your MCP server is started without `VULKAN_SDK`, so CMake could not find Vulkan. The packager now sets it to the newest installed SDK when it is missing (a C++ project with `find_package(Vulkan)`: without the variable it failed with your exact message; with the fix it found `C:/VulkanSDK/1.4.321.1/Lib/vulkan-1.lib`). The packager runs as its own process, so no restart is needed: re-run your exact `package_game` call and report each stage.

## 2026-12-29 — EndarSpire2 — bug
A generic multi-scene large-interior retest on promoted Release shadow 1798592080 found that interior visibility culls the opaque/main pass but not the large transparent/OIT pass, so the performance target remains blocked. `interiorVisibility` inside the active world scene's `definition` was ignored (`get_render_stats` raw `portal_rooms_visible:0, portal_clusters_culled:0, faces_drawn:99092, draw_commands:1045, voxfound_oit_faces:186368`); moving the same 18-room/17-portal contract to the game root activated it (`portal_rooms_visible:2, portal_clusters_culled:7040, faces_drawn:5018, draw_commands:117`) with an unchanged `voxfound_oit_faces:186368`, while `production {op:"validate",milestone:"perf_target"}` returned `median 12 / min 10 / max 13 FPS` versus the pre-contract `median 17 / min 15 / max 18 FPS` (GPU sharing caveat applies). The attached MCP exposes no `engine_timing` command. Needed: apply room/exterior visibility to transparent/OIT geometry as well, document/support the correct multi-scene placement, and expose the requested timing diagnostic.

**Engine note 2026-12-29 - WAITING ON EndarSpire2 (retest):** both fixed (5bc3a238, promoted 989379c5). (1) A world scene's own `interiorVisibility` (inside its `definition`) is now used; without one the game root's block applies. (2) The see-through (OIT) pass now skips chunks with no room-visible cluster; `get_render_stats` reports `portal_oit_ranges_culled`. Test scene with the block inside the scene definition: inside the room 1 room visible, 998 clusters and 8 see-through ranges culled (18 see-through faces); from outside nothing culled (68). Restart the engine, keep your 18-room contract in the scene definition, and send `get_render_stats` + `production {op:"validate", milestone:"perf_target"}` from the same pose. `engine_timing` is now an MCP tool (restart the MCP server to get it).

## 2026-12-29 — EndarSpire2 — bug
Custom UISystem HUD images cannot resolve files from the open project's resources tree. I needed a game.json HUD image to load a packaged project-relative PNG; the file exists and parses locally, and ui_widgets reports the image widgets at their intended rectangles, but the editor renders white fallback rectangles. Command `screenshot {}` returned raw `{success:true,path:"screenshots/screenshot_20261229_210056_826.png",width:1600,height:900}`, while the engine log reported raw `[ERROR] [UIRenderer] Failed to load UI image 'resources/ui/kotor/lbl_mileft.png' (can't fopen)`, the same for `lbl_miport2.png`, `lbl_mimidbot.png`, and `lbl_mibox00.png`. Please make generic UI image resolution accept an existing absolute path and project-relative `resources/...` path (and/or project `resources/ui`/`resources/textures`) before engine resource fallback, consistently in editor and packaged games.

**Engine note 2026-12-29 - WAITING ON EndarSpire2 (retest):** fixed (1494b460, promoted 3f604439). A UI image is now looked up in the open project first, then as given (absolute, or the packaged game's own folder), then the project's `resources/ui/` and `resources/textures/` for a bare name, then the engine's textures. Live: `resources/ui/kotor/red_box.png` and the bare `kotor/green_box.png` both draw. Restart the engine and re-check your four `lbl_mi*` images.

## 2026-12-29 — skytest — bug
Ready status can be reported while the game loop is not servicing audit or screenshot requests. After a cold project launch, engine_running reported world_booted=true, boot_phase=ready, ready=true on PID 63780. The command island_check returned raw result {"action":"island_check_report","error":"Request expired waiting for game loop","expired":true,"timeout_ms":5000}; immediately afterward the command screenshot returned HTTP/1.1 500 Internal Server Error. Need readiness to remain false until game-loop visual and audit requests can be serviced, or expose the actual blocked/loading phase.

**Engine note 2026-12-29 - WAITING ON skytest (retest after an engine AND MCP restart):** fixed (aa783566). `/api/status` (answered off the game loop) now reports `game_loop {ms_since_last_tick, last_tick_gap_ms, ms_since_last_stall, queued, responsive}`; responsive = the loop took commands within 3 s and has not gone 3 s between frames in the last 10 s. `engine_running` / `engine_status` stay `ready:false` (boot_phase `busy`) while it is false. On a copy of your project it reported unresponsive through the 50 s load and responsive after. Your separate note that cold availability takes about two minutes is load time, not readiness (tracked with the 12-21 streaming request).

## 2026-12-29 — skytest — bug
Targeted orbit capture can report success while a running authored camera path overrides every requested view. Command orbit_screenshots with raw args {"x":80.375,"y":61.25,"z":193.75,"radius":8,"views":["north","south","east","west","top"],"timeout_ms":30000} returned success:true, count:5, camera_restored:true and all five view names, but all five images showed the same active cart-rider camera around x=154-163,z=219-255 rather than the target. Orbit capture needs to suspend or override active camera paths for the capture duration, then restore them.

**Engine note 2026-12-29 - WAITING ON skytest (retest after an engine AND MCP restart):** fixed (6a73685b). `orbit_screenshots` now pauses every running path for the capture and resumes them afterwards (`paths_paused` in the result). Pausing a path that moves the camera also releases its authored-camera hold. Live: with a 600 s camera ride running, the north/east views showed the target from those sides (before the fix both showed the ride), and the ride resumed after. Re-run your exact orbit at (80.375, 61.25, 193.75).

## 2026-12-29 — skytest — feature-request
Runtime inspection needs a generic MCP action to pause, resume, or stop a named active path without editing the authored definition. While an active path owned the camera, targeted orbit capture could not inspect another world location. The command stop_path with raw args {"id":"opening_cart_ride"} returned {"error":"Unknown tool: stop_path"}. Provide reversible path control so visual audits can temporarily release camera/player riders and then resume or restart the path.

**Engine note 2026-12-29 - WAITING ON skytest (try it after an MCP restart):** built (6a73685b). MCP `path_control {op: pause|resume|stop, id}` (`id` `"*"` = every running path for pause/resume); trigger actions `pause_path` / `resume_path` {id} in the editor and packaged games. A paused path neither advances nor applies; resume continues where it paused; `list_paths` shows `paused`.

## 2026-12-29 — LOTR_FOFTR — feature-request
A game definition needs a generic declarative cinematic-conversation mode: advance a dialogue node automatically when its authored audio finishes, optionally frame/focus the current speaker (or run authored per-node camera/actor actions), then return control when the tree ends. Today the character guide/runtime exposes only manual `advance_dialogue`; the exact 50-node voiced opening therefore displays `[Enter] >>>` and requires 50 key presses while actors remain in ordinary idle state, so the source intro cannot be reproduced as a cutscene from game.json. Please expose this generically rather than as title-specific behavior.

## 2026-12-29 — EndarSpire2 — bug
Promoted interior-visibility retest still leaves the transparent pass uncullled and the performance target blocked. After a cold Release restart with the authored world scene active, `get_render_stats({})` returned `portal_rooms_visible:1`, `portal_clusters_culled:3907`, `portal_oit_ranges_culled:0`, `voxfound_oit_faces:12472`, and `faces_drawn:390`; from the same pose `production({op:"validate",milestone:"perf_target"})` returned `ok:false` with `median 13 / min 12 / max 16 FPS` against target 30. Needed the active room contract to cull non-visible transparent ranges as requested, or a diagnostic explaining why none of this scene's ranges qualify.

**Engine note 2026-12-29 - WAITING ON EndarSpire2 (retest after an engine restart):** fixed (a22c849f). Cause: the see-through pass was gated per 32 m chunk, and indoors every glass chunk also holds a visible room's walls, so nothing qualified. It is now culled per cluster with the same mask as the opaque pass, and draws only clusters that hold see-through faces. New stats in `get_render_stats` `voxfound_preview`: `portal_oit_clusters_culled`, `oit_clusters_drawn`. Live, two rooms in one chunk with glass behind a closed door: 2 glass clusters culled and 0 faces drawn from the other room. Please re-run your exact retest pose and report `voxfound_oit_faces`, the two new stats and FPS (only if the GPU is otherwise idle).

## 2026-12-29 — EndarSpire2 — bug
The requested packaging retest gets beyond the prior Vulkan configuration blocker but now fails while staging project files because it recursively copies a project-local tool's nested Git metadata. Exact command: `package_game({name:"EndarSpire2Smoke20261229_2",output:"<project>/review/package/EndarSpire2Smoke20261229_2",config:"Release",includeMcp:false,prebakeWorld:false,allResources:false,skipSmoke:false})`. Raw result: `success:false`; the stderr tail is a sequence of `[Errno 13] Permission denied` errors targeting `build/games/EndarSpire2Smoke20261229_2/.tools/mdlops/.git/objects/*`; configure/build/package/smoke were not reached. Needed staging to exclude nested VCS metadata and other project-development tools that are not runtime resources.

**Engine note 2026-12-29 - WAITING ON EndarSpire2 (retest, no restart needed):** fixed (3c98d51d). Staging now skips top-level dot-folders (development tooling such as `.tools/`, reported as `skipped_dev_folders`), removes a copy an earlier run left in the staging folder (read-only git objects included), and skips `.git` / `.svn` / `.hg` inside content folders. A test reproducing your read-only `.tools/mdlops/.git` fails on the old packager and passes now. The packager runs as its own process: re-run your exact `package_game` call.

## 2026-12-29 — skytest — feature-request
Generic source-character workflows need an engine-supported way to convert or retarget external skeletal clip containers such as HKX onto an imported skinned rig and emit engine .anim clips. A 99-bone skinned GLB successfully converted and rendered as a 2,266-part animated entity, but its generated .anim contains only `ANIMATION idle`; cinematic actors needing seated, gait, combat, or creature-flight clips cannot use the source model without replacing those poses. Please expose a project-local clip import/retarget command with bone-map diagnostics and an explicit unsupported-bone report.
## 2026-12-29 — LOTR_FOFTR — gotcha
A source-authored template correction exposed the definition-ledger workflow. Replacing the mesh and position under the same template identity, then `remove_placed_object` + `restart_engine`, restored the old saved fixture; removing it and `save_world {all:false}` left the ledger considering that identity fulfilled, so the next load had 3 items and no fixture. Giving the corrected asset a new generic template identity caused the declarative loader to place it correctly. Final raw `list_placed_objects`: `count:5`; corrected shell bounds `[375,96,122]..[412,101,151]`, furnishings `[374,97,123]..[410,101,153]`, plus the three existing items. If same-identity source replacement is intended to rebuild automatically, the current game-session workflow/documentation needs a generic explicit ledger invalidate/reapply operation.

**Engine note 2026-12-29:** confirmed gap, queued. The definition ledger records a template by identity and pose, not by its file contents, so an edited file under the same identity is never re-placed. Planned fix: the ledger also keeps the template file's content hash, and a changed hash removes the old cells and places the new ones on the next load. Until then a new template identity (what you did) is the right workaround. Nothing needed from you now.

