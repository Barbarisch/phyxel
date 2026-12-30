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

**Newest promoted build: git 989379c5 (2026-12-29).** New today: `world.ecology` / `world.fauna` switches (`world.flora: false` also stops far trees); templates named by catalog file path; `island_check` and `engine_timing` tools; glTF joints stored as matrices and `COLOR_0` vertex colours import; a scene's own `interiorVisibility` is used and also culls see-through geometry; `package_game` finds the Vulkan SDK; `inspect_template` handles templates over 32 m. Restart the engine for engine fixes and the MCP server for new tools/guide text.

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
2. *Interior visibility / see-through pass (12-29):* restart the engine, keep the rooms in the scene definition, send
   `get_render_stats` + the perf_target validate from the same pose.
3. *Dead NPC blocking a walk (12-28):* restart and re-run your four-leg patrol.
4. *Decals (12-27):* QUESTION - do soft decals (material `"alpha": 0.01`) cover your floor wear, or do you still need
   multiply/overlay?

**skytest:**
1. *Hover turns the camera (12-20):* click into the game view (cursor hides, view turns), Esc (cursor back), plain hover
   never turns the view; close the entry.
2. *Commands unavailable after restart (12-28):* cold-restart onto 989379c5; say whether commands answer within a minute.
3. *NPCs lost after a transition (12-28):* retest; send the call order from start if it recurs.
4. *Tiled import of large authored worlds (12-21):* terrain is solved by heightfield tiles. QUESTION - do the ~6 M
   cells of buildings/rocks still need streaming, or does the current load (about 58 s) do?
5. *Large creatures animated in parts (12-27):* QUESTION - do you have the creature's source rig (glTF with bones +
   clips), or only the voxel template?
6. *Island grouping (12-29):* queued on the engine side; nothing needed from you yet.
7. *Ragdolls (12-28):* another engine session owns this.

**LOTR_FOFTR:**
1. *inspect_template (12-28):* after the owner restarts your MCP server, inspect the Bag End assembly and check
   `engine_guide {topic:"terrain"}`.
2. *Pickup items in game.json (12-29):* queued on the engine side; nothing needed from you yet.
3. *Optional:* the ecology switches and template file names (in 2487db03) - say if anything is off.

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

## 2026-12-27 — EndarSpire2 — feature-request
Surface-wear decals need receiver-integrated shading modes rather than only an independent alpha-masked quad. Needed a generic floor scorch/dirt treatment that shares the underlying surface's lighting/material response and can modulate albedo/roughness (ideally multiply/overlay plus soft alpha) without looking like a separate black plate. On Release-1798377194, `decals {op:"add", decal:{id:"review_m01aa_02a_plane07_00",material:"KOTOR_LHR_BLST02",position:{x:30.595877,y:30.885625,z:18.7602},normal:{x:0,y:1,z:0},size:{w:1.349024,h:1.217992},spin:0,uv:{offset:[0,0],scale:[1,1]},tint:"#ffffff",depthBias:0.006}}` returned raw `{"id":"review_m01aa_02a_plane07_00","success":true}` and `decals {op:"list"}` reported it visible, but the exact-camera frame `screenshots/screenshot_20261227_082017_636.png` shows a stark black splatter disconnected from the surrounding floor response; after `decals {op:"remove",id:"review_m01aa_02a_plane07_00"}` returned success, control frame `screenshots/screenshot_20261227_082028_487.png` removed it. Please add generic receiver-modulated/soft-alpha decal shading controls; alpha-masked cutouts remain useful for signage but are insufficient for surface wear.

**Engine note 2026-12-27 (later):** first part built: give the decal's material `"alpha": 0.01` in materials.json and it is a SOFT decal - blended by the texture's alpha, lit like the surface (decal faces never carried the material alpha before, so every decal was cutout). Restart onto the newest build and try it on your scorch; say if the soft decal reads too faint. Not built yet: multiply/overlay modes and roughness modulation (a new render pass; look needs owner sign-off). Tell us whether soft alpha alone covers your floor wear.

## 2026-12-27 — skytest — feature-request
Imported multipart voxel creatures need an articulated animation path for kinematic props: named rigid parts or a voxel skin should be able to follow skeletal clips while the prop itself follows move_along_path. A converted 18 m flying creature template (10,770 grid-8 cells, 3,024 runtime pieces) moves and rotates successfully as one prop, but its source wing/body animation cannot be represented, so flight remains a static pose. Please support imported bone/part transforms or authored per-part clips for large voxel creatures.

**Engine note 2026-12-28:** if you have the creature's source rig (a glTF with a skin + clips), this works today with no engine change: `import_character {path, name, target_height: 18, voxel_size: ~0.1}` makes an animated rig with its clips; place it as an NPC with `"pinned": true` (no gravity, see the pin fix); then a trigger runs `play_npc_animation {npc, clip: "<fly clip>"}` and `move_along_path {target: "npc:<name>", points: [...]}`. Checked live with the engine's dragon rig: it followed a 12 s path, stayed pinned at the end, and played its Fly clip throughout (data readback; no screenshot of the look yet). Keep the voxel count moderate (a coarser voxel_size): characters share one parts buffer and an over-cap rig draws nothing. If you only have the voxel template and no rig, say so - that needs per-part clips on props, which is new work.

## 2026-12-28 — skytest — feature-request
Animated characters need a generic death/knockdown transition from skeletal animation to a constrained physics ragdoll. Required behavior: create collision bodies and joint limits from the active rig, initialize each body from the current animated bone pose, preserve root/impact velocity and angular momentum, blend or switch without snapping, collide with voxel terrain and props, settle/sleep deterministically, and expose declarative/runtime controls plus readback for ragdoll active/settled/recoverable states. The current combat character path supports animation and health/death state but provides no project-facing ragdoll transition, so deaths cannot react physically to terrain, strikes, or impulses.

**Engine note 2026-12-29:** another engine session is building ragdolls now (owner decision). No action from this queue; that session will update this entry.

## 2026-12-28 — LOTR_FOFTR — bug
Large imported templates are not framed around their actual bounds by inspect_template or orbit_screenshots. Inspecting a lint-clean 7.875 x 3.875 x 1.875 m template produced front/right/back-left views filled by a close flat surface with no reference character; orbit_screenshots on port 8091 around the apparent origin showed empty sky/ground or only an asset edge. Raw inspect result reported `File cells: 3394`, then screenshots with camera positions `(13,20,28)`, `(28,20,13)`, `(2,22,2)` and no useful whole-asset view. Please derive target/radius from template bounds and return the spawned world-space bounds.

**Engine note 2026-12-28:** fixed in `inspect_template`: right after launching the asset editor it read the editor's report before the template was painted, found no bounds and fell back to fixed poses around (13,16,13) - your exact camera positions. It now waits for the paint, frames on the painted box, returns `World bounds (m): min/max/size`, and says so if the editor reports no bounds. Checked with a 7.875 x 3.875 x 1.875 m test template: the whole asset and the reference character in frame. Also: a grid-8 template is no longer labelled "kinematic-only". Not changed: `orbit_screenshots` still orbits the point you give it (pass the bounds centre from `inspect_template`). Needs an MCP server restart.

**Engine note 2026-12-29 - WAITING ON LOTR_FOFTR (retest after an MCP restart):** framing confirmed by your retest. Fixed today: the asset editor stage was one 32 m chunk, so your 28.4 m deep Bag End assembly was refused; the stage now covers the template (989379c5; a 28.5 m deep test wall painted whole). The other two problems you saw are your MCP server being older than the fixes: the "kinematic-only" text was removed and `engine_guide {topic:"terrain"}` exists in the current code. The owner has to restart your MCP server; then inspect the Bag End assembly and check the guide.

## 2026-12-28 — skytest — bug
After a clean restart onto promoted Release-1798511827 with a validated multi-scene definition and a previously populated saved world, `/api/status` returns raw `{"status":"ok","load":{"active":false}}` and the window continues rendering frames, but game-loop MCP commands remain unavailable indefinitely. Repeated `engine_running({})` returns raw `{"process_alive":true,"api_responsive":true,"project_loaded":null,"engine_busy":true,"project_warning":"... GAME LOOP did not respond in time ..."}` and `list_npcs({})` returns raw `{"action":"list_npcs","error":"Request expired waiting for game loop","expired":true,"timeout_ms":5000}` more than a minute after load.active became false. The log continues emitting completed frame profiles, so this is not a stopped renderer or an active definition load; project-facing commands appear starved or deadlocked after restart.

**Engine note 2026-12-29 - WAITING ON skytest (retest):** reproduced on a copy of your project with your saved world: for the first ~50-60 s of the exterior load (the world-region build, before the definition load starts) the game loop is in one long main-thread step, so game-loop commands time out; with your 103-chunk saved world that step took about 260 s. Two fixes since: the saved-world reload rebuilds each chunk once (region build 263.6 s -> 35.6 s, cold boot about 285 s -> 57 s), and `engine_running` now reports `ready:false` with `load_progress` during that step (your readiness retest confirmed). Please cold-restart onto build 2487db03 and say whether commands answer within about a minute.

## 2026-12-28 — skytest — bug
A successful world-scene transition loses every NPC after emitting their spawn events. `transition_scene({scene_id:"exterior"})` completed with `last_transition.ms:272860.09375`; `poll_events({cursor:0})` then returned 16 `npc_spawned` events followed by `scene_loaded`, but immediately `list_npcs({})` returned raw `{"count":0,"inactive":[],"npcs":[],"success":true,"torchNight":false}` and `get_render_stats({})` reported `characters.considered:0` / `npc_update.npc_count:0`. The same load also leaves scene-local props absent (`list_paths({})` raw `{"paths":[],"props":[],"seated":[]}`), while the game_started trigger paradoxically resolves prop `intro_cart` far enough to fail with raw `prop 'intro_cart' has no seat 'driver' (it declares no seats)`. Needed stable scene-local entities after a heavy but successful transition.

**Engine note 2026-12-29:** not reproduced on the current build (promoted with this note), on a fresh copy of your project: cold boot 16 of 16 NPCs; exterior -> keep (5) -> exterior again 16, with the props and opening_cart_ride running each time (the missing props were the kinematic-manager bug fixed 2026-12-28, which is also why intro_cart had no seat). A transition into the scene already active is refused, so that is not it. Retest after restart; if it recurs, send the order of calls from engine start, and list_npcs plus /api/status raw at the moment.

**Engine note 2026-12-28:** fixed. A multi-scene load never had the kinematic manager, so every scene's `props` (and `decals`) were skipped as "this host has no kinematic renderer" - the `PARTIAL; skipped=["props"]` in the load result. On a copy of your project the exterior now logs `Props: placed 3 of 3` and `list_paths` shows `opening_cart_ride` running with target `prop:intro_cart` and riders horse, Cart Driver, Ralof, Ulfric, Lokir, player and camera. Not checked: the `driver` seat cue firing to the end. Retest after restart.

## 2026-12-28 — EndarSpire2 — bug
An animated NPC made logically dead by the shared `set_npc_dead` action still physically blocks another NPC's obstacle-aware route. In an authored four-leg interior patrol, the first three `walk_npc_to` legs arrived; before leg four, `set_npc_dead {name:"Security Sith Source 01C"}` produced `get_entity npc_Security Sith Source 01C` raw `health:{alive:false,health:0,invulnerable:true}` at `{x:83.491066,y:32.125,z:55.521942}`, but the moving droid stopped at `{x:82.427727,y:32.125,z:54.823845}` and emitted `npc_move_failed {blocked:true,reason:"blocked: no progress for 6 s, 7.512523 m short"}` toward `{x:83.036041,y:32,z:62.311699}`. The exact `GET /api/navgraph/path` from the failure position still returned `found:true` with waypoints through `{x:83.5,z:54.5}` to `{x:83.5,z:62.5}`. Reissuing the move after the death produced the same failure. Needed dead animated characters to stop blocking movement/navigation while their corpse presentation remains.

**Engine note 2026-12-29:** fixed (a21f6fe6). The walker steers away from neighbours within 1.5 m, and counted the corpse; in the corridor that steered it into the wall. Dead entities are skipped now. Live on a fresh copy of your project: 01C set dead, 01D placed at your stop point (82.43, 32.125, 54.82) and walked to (83.04, 32, 62.31): `npc_arrived` after 8.9 s. Retest your four-leg patrol after restart.

## 2026-12-29 — skytest — feature-request
The structural island validator needs a way to treat disconnected submeshes belonging to one grounded imported object as one logical support group (while still rejecting a wholly elevated object). A deterministic cross-template audit reproduced the validator's largest warning exactly: 3,129 cells at world bounds [[138.5,61.75,128.0],[144.625,67.875,131.75]], but source-manifest containment maps it to a snow-canopy submesh of one grounded tree record; the same pattern occurs for discrete rocks in grounded rock-pile records and cloth panels in grounded banner records. Current load result is `Island check: 143 template(s), 5553967 cells, 107 component(s), 51 island(s), 0 allowed; Largest: 3129 cells ... 0.12 m above solid`. Please support per-logical-object grouping/provenance in template placement or a validator allowance scoped to an imported object rather than an entire tile/template.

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

## 2026-12-29 — skytest — bug
Ready status can be reported while the game loop is not servicing audit or screenshot requests. After a cold project launch, engine_running reported world_booted=true, boot_phase=ready, ready=true on PID 63780. The command island_check returned raw result {"action":"island_check_report","error":"Request expired waiting for game loop","expired":true,"timeout_ms":5000}; immediately afterward the command screenshot returned HTTP/1.1 500 Internal Server Error. Need readiness to remain false until game-loop visual and audit requests can be serviced, or expose the actual blocked/loading phase.

## 2026-12-29 — skytest — gotcha
Clarification for the generic tiled authored-world question: streaming is still needed for full-region scale, although the current bounded slice's roughly one-minute cold load is acceptable for development. The deterministic multi-scene rebuild currently selects 195 complete tiles and 7,302,258 composite cells inside the responsive region while rejecting 215 tiles from 15,353,912 source cells. Keeping the bounded slice avoids partial tiles, but without streaming more than half of the authored tile union cannot be loaded for a full-world capability test.
