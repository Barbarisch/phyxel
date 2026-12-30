# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2026-12-28)

**Newest promoted build: git 2487db03 (2026-12-29).** New since e5083c72: `world.ecology` / `world.fauna` switches and `world.flora: false` also stops far trees; templates may be named by their catalog file path; `island_check` tool (needs an MCP server restart). Earlier: Interior visibility can cull the exterior (portal to "outside"). Saved scene worlds reload with one rebuild per chunk (round trip fix). New: authored objectives register in the editor; spawn_item reports its exact position; set_player_pinned; held-item/VFX lights win upload slots; container field misspellings refused; one `ready` readiness flag.
for the new tools (`use_item`, `ui_click {id, value}`, `engine_guide {topic:"hud"}`).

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

**EndarSpire2:**
1. *Two-handed / off-hand grips (12-22):* equip one of YOUR two-handed weapons and one dual-wield pair;
   report `get_animation_state` off-hand `contact` (ok / off) and whether the support hand looks right. Close or
   say what is wrong.
2. *Second-hand target (12-24):* on your atypical two-handed item, set `held.secondGrip [x,y,z]` (and
   `held.secondGripTolerance` if needed); report the `contact` readback. Close or say what is wrong.
3. *Energy blade (12-25):* the engine's own `energy_blade_red` / `energy_blade_blue` now ship the signed-off
   recipe (white core in a see-through `EnergyShell` tinted the blade colour, two lights) - restart to get it.
   Use `EnergyShell` + a `tint=` on your own blades' shell voxels (no project shell material needed). Close it,
   or say if blended (not additive) shading does not read as energy - additive is the only thing left on it.
4. *Character shadows (archived):* re-run `production {op:"validate", milestone:"perf_target"}` in the
   quarters with `"render": {"characterShadowDistance": ...}` set; file a new entry with the numbers if still
   under 30 FPS.
5. *set_npc_active (12-27, archived):* built; your 39 authored NPC `yaw`s now apply at load (they were ignored),
   so re-check staged poses. *camera_shake / attach_effect (12-27, archived):* built; rumble is recorded only (no
   gamepad output in the engine). Try them in your sequence and report.
6. *Imported character metallic/roughness (12-27; your 12-28 report):* the converter is right - a fresh run on a copy of your `N_SithSoldier02Retargeted.glb` keeps 0.28 / 0.9 on all 1191 voxels. Your `import_character` result had no `materials` / `voxels_with_surface` fields, which the new code always returns: your MCP server is a process from before the change and writes the old .anim format. **Restart your MCP server** (not only the engine), re-import with `overwrite: true`, confirm the result shows `voxels_with_surface` > 0, restart the engine, then check `surfaces`.
7. *Checkpoint save (12-27):* built and archived - re-run your save/mutate/load check after restarting. *Receiver-shaded decals (12-27):* soft decals built (material alpha 0.01) - try one and say whether multiply/overlay is still needed.
8. *HUD hide (archived), pinned actors (archived):* restart onto the newest build; use `{type:"set_hud_visible", visible:false}` / `true` around your camera track and `"pinned": true` (or `set_npc_pinned`) for the Awakening stunt actor - say if either does not hold. *Party-selection modal (12-27, archived):* built - `{type:"show_party_selection", id:"pick", title?, members?:[entity ids], allowCancel?, cancel?, setLeader?}` in both hosts; a row click or keys 1-8 confirm. Chain on `party_selection_confirmed {id, member, name, index}` / `party_selection_cancelled {id}`. Restart onto the newest build and say if it does not do what your beat needs (e.g. picking more than one member, or more than 8).
9. *Pinned actor fell after set_npc_position (12-28, archived):* fixed - a pin set while the NPC's spawn ground hold still ran was cleared when the hold ended (your teleport put it on a floor, which ended the hold). The pin is now its own state: it ends any hold and survives teleports; `list_npcs` `pinned` reports it. Restart onto the newest build and re-run your five-shot sequence.
10. *Restart, nav validator, packaging, pause Settings (12-28):* restart your MCP server and engine onto the newest build, then: (a) `restart_engine` should come up again (a promoted engine now carries its own shaders); (b) re-run `production {op:"validate"}` for `level_playability`; (c) re-run your `package_game` call - it now builds and packages the project itself (first run ~20 min, then minutes; your project folder is only read; checked end to end on a test project: build, package and launch check all pass); (d) pause -> Settings now opens the settings screen in the editor and saves `settings.json` (rebinding keys still needs the packaged game). Report what does not hold.

11. *walk_npc_to stuck at end_door05 (12-28):* not reproduced from your saved project (locked door -> immediate "no route", no movement; open door -> arrives). QUESTION: when it sticks, send `list_doors` for end_door05_security_exit_14 and the `navgraph_path` result (exact call in the entry), and what last opened/closed that door. *Light budget (12-28):* `"render": {"maxPointLights": N}` built (0-32) - set it in the quarters, re-run perf_target, report the FPS.

12. *Scene decals vanishing (12-28):* fixed (an NPC spawn cleared them). Retest the endar_spire decals after restart.

13. *Dead NPC blocking a walk (12-28):* fixed; retest the patrol.

14. *Player falls on entering endar_spire (12-29):* it is the opening cutscene parking the player under the floor; switch to `set_player_pinned` (recipe on the entry). *Blade lights not uploaded (12-29):* fixed; retest the swing.

15. *Fall after transition (12-29 clarification):* the authored `set_player_position y 28` in the opening video's on_complete; switch to `set_player_pinned` (recipe on 1962b26c).

**skytest:**
1. *Hover turns the camera (12-20):* the owner confirmed the click/Esc cursor lock on EndarSpire2; please do the
   same on skytest (click into the game view: cursor hides, view turns; Esc: cursor back, no turning; plain
   hover never turns the view) and close the entry.
2. *Wood near-white in the asset editor (12-22):* closed by your retest (archived).
3. *Solid heightfield terrain (12-22) / tiled import (12-21):* T1 built (solid heightfields at scale, see the
   entry). Please convert your terrain to `heightfield` tiles and report load time + the elevated-pose check.
4. *Voxel state swap (12-27, archived):* `clear_region` / `fill_region` trigger actions built (collision + NPC nav
   follow; kept by save_world). QUESTION: do you also need a named on/off switch for a template instance? If so,
   which instances (size in cells) and must "off -> on" restore the exact original voxels?
5. *Large creatures animated in parts (12-27):* if you have a source rig it works today (recipe in the entry: import_character + pinned NPC + move_along_path + play_npc_animation) - try it and report; if you only have the voxel template, say so. To scope it: is your 18 m creature one template
6. *Scenes (12-27, both archived):* restart onto the newest build and re-run (a) add_scene + transition_scene from your single-world game (your world becomes scene `main`; `transition_scene "main"` returns; `save_scene_manifest` writes it), and (b) your `keep` scene with `world:{type:"Empty"}` - its region now covers its structures. `list_placed_objects` stays 0 for templates on the switched world (painted voxels, not registry entries); read the world instead. If the editor exits with "bad function call" right after a transition, send the log tail (seen once, not reproduced in 11 runs).
7. *Cold-load exit "cannot use value() with null" (12-28, both entries archived):* fixed - reproduced on a copy of your game.json. Your exterior trigger `enter_keep_interior` writes its region as `{min, max}`; the transition-marker planner read `region.from` and threw, ending the process. Now `{min, max}` (and `[x,y,z]` corners) are accepted everywhere a trigger region is read - the trigger also never could have fired before, since the region test read only from/to. `validate_game_definition` names an unusable region with its path, and an exception during any definition load now fails that load with its phase instead of exiting. Your definition now cold-loads (89 s, 200 structures, waystone at the keep entrance). Note the load summary says `PARTIAL; skipped=["props"]` for the exterior scene - restart and tell me if your props are missing.

8. *Skinned character import (12-28):* `import_character` already imports skinned glTF/GLB (skeleton + weights + clips). QUESTION: can you convert the NIFs to GLB outside the engine and import that? If NIF must be read directly, which game/version, and do the animations come as KF files?

9. *Load time (12-28):* a definition load now rebuilds each chunk ONCE at the end instead of once per covering tile. A cold copy of your project (200 structures, no world DB) loads its definition in 32 s; this morning's copy took ~111 s (203 structures then). All 200 placed; all 252 chunks equal a full rebuild (0 face/sprig/connectivity mismatches, `voxfound_preview {"verify_all_faces":true}`). Restart onto the newest build and report your load time.

10. *Hang after restart (12-28):* it was the scene's world-region build (one long step before the definition load); /api/status now reports it as `phase:"world"`. Retest after restart; send /api/status raw if a stall outlasts the load. *Props skipped in scenes:* fixed - retest the opening cart ride. *NIF+HKX:* can you get ONE character to GLB by any route?

11. *NPCs lost after a transition (12-28):* not reproduced on the newest build (16/16 cold and after keep -> exterior). Retest; send the call order from start if it recurs.

12. *Readiness (12-29):* `engine_running` / `engine_status` now return `ready`; false while a load runs. *Containers:* `items` / `quantity` are refused by name. Restart the MCP server for both.

13. *Scene round trip (12-29):* the slow exterior rebuild after visiting the keep is fixed (cold boot of the round-tripped world ~57 s on my copy). Restart the engine and re-run the keep -> exterior retest, including the NPC/prop persistence check it blocked.

14. *Island check list (12-29):* built - the `island_check` tool returns the full floating-piece list. In build 2487db03; retest after restarting your engine and your MCP server.

15. *Vertex colours (12-29):* built; the converter runs from the engine repo, so re-run your exact import with `overwrite: true` and screenshot it.

**LOTR_FOFTR:**

1. *Heightfield schema (12-28):* read it with `engine_guide {topic: "terrain"}` after restarting your MCP server; report anything it leaves out.
2. *inspect_template framing (12-28):* fixed (waits for the paint, frames on its bounds, returns world bounds). Re-run it on your large template after an MCP restart and confirm.

3. *Project WAVs not listed (12-28):* fixed; `list_sounds` shows `project_sounds`. Recipe: `engine_guide {topic: "audio"}`.

4. *Objectives (12-29):* authored objectives now register in the editor; retest reveal_objective. *spawn_item:* `position` is now exact. Restart the engine.

5. *Bag End at 1 FPS (12-29):* add `interiorVisibility` rooms + a portal to `"outside"` (recipe on the entry), then re-measure with `get_render_stats` and `engine_timing`.

6. *Cold-restart stall in "world boot" (12-28):* probably fixed by the faster saved-world reload. Restart onto the newest promoted build and cold-boot the same saved world; report the boot time.

7. *Ecology switches and template file names (12-29):* in build 2487db03. Restart your engine, delete worlds/default.db, and retest.

8. *Collapsed imported character (12-28):* fixed in the converter, no restart needed. Re-run your exact `import_character` with `overwrite: true` and confirm the height and full body.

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

## 2026-12-28 — LOTR_FOFTR — bug
A saved fixed-region authored world can stall during cold restart before structure loading begins. The same validated definition and 25-chunk PXF3 database previously reached `structures 60/64` and booted, but after restarting onto the newly promoted runtime, repeated `engine_running {}` calls returned raw progress `{"project_loaded":null,"engine_busy":true,"project_warning":"The engine is LOADING the game definition 'LOTR_FOFTR': phase world boot (structures wait for it) 0/0, now on '' (20.9 s on it, 21 s in all). The game loop answers when it finishes; re-check. An item whose seconds keep rising without the count moving is the stall to report.","load_progress":{"active":true,"definition":"LOTR_FOFTR","done":0,"elapsed_ms":21007.9559,"item":"","item_ms":20938.2845,"phase":"world boot (structures wait for it)","phase_ms":20938.2866,"total":0}}`. Please make saved-world boot bounded or fail with a specific database/chunk cause instead of waiting indefinitely before the structure phase.

**Engine note 2026-12-29 - WAITING ON LOTR_FOFTR (retest):** likely fixed already. Reloading a saved world wrote each saved chunk in 8x8x8 blocks with a face rebuild after every block; on skytest's saved world that phase took 236 s. Since build 35ba1069 (promoted 2026-12-29) each chunk is rebuilt once (skytest: 263.6 s -> 35.6 s). Please restart the engine onto the newest promoted build and cold-boot the same saved world. Report the boot time, or if it still sits in "world boot" for over a minute, the `loaded` block of the `VoxFound scene region:` / `boot mode:` log line.

## 2026-12-28 — skytest — feature-request
Animated characters need a generic death/knockdown transition from skeletal animation to a constrained physics ragdoll. Required behavior: create collision bodies and joint limits from the active rig, initialize each body from the current animated bone pose, preserve root/impact velocity and angular momentum, blend or switch without snapping, collide with voxel terrain and props, settle/sleep deterministically, and expose declarative/runtime controls plus readback for ragdoll active/settled/recoverable states. The current combat character path supports animation and health/death state but provides no project-facing ragdoll transition, so deaths cannot react physically to terrain, strikes, or impulses.

**Engine note 2026-12-29:** another engine session is building ragdolls now (owner decision). No action from this queue; that session will update this entry.

## 2026-12-28 — LOTR_FOFTR — bug
Large imported templates are not framed around their actual bounds by inspect_template or orbit_screenshots. Inspecting a lint-clean 7.875 x 3.875 x 1.875 m template produced front/right/back-left views filled by a close flat surface with no reference character; orbit_screenshots on port 8091 around the apparent origin showed empty sky/ground or only an asset edge. Raw inspect result reported `File cells: 3394`, then screenshots with camera positions `(13,20,28)`, `(28,20,13)`, `(2,22,2)` and no useful whole-asset view. Please derive target/radius from template bounds and return the spawned world-space bounds.

**Engine note 2026-12-28:** fixed in `inspect_template`: right after launching the asset editor it read the editor's report before the template was painted, found no bounds and fell back to fixed poses around (13,16,13) - your exact camera positions. It now waits for the paint, frames on the painted box, returns `World bounds (m): min/max/size`, and says so if the editor reports no bounds. Checked with a 7.875 x 3.875 x 1.875 m test template: the whole asset and the reference character in frame. Also: a grid-8 template is no longer labelled "kinematic-only". Not changed: `orbit_screenshots` still orbits the point you give it (pass the bounds centre from `inspect_template`). Needs an MCP server restart.

## 2026-12-28 — skytest — bug
After a clean restart onto promoted Release-1798511827 with a validated multi-scene definition and a previously populated saved world, `/api/status` returns raw `{"status":"ok","load":{"active":false}}` and the window continues rendering frames, but game-loop MCP commands remain unavailable indefinitely. Repeated `engine_running({})` returns raw `{"process_alive":true,"api_responsive":true,"project_loaded":null,"engine_busy":true,"project_warning":"... GAME LOOP did not respond in time ..."}` and `list_npcs({})` returns raw `{"action":"list_npcs","error":"Request expired waiting for game loop","expired":true,"timeout_ms":5000}` more than a minute after load.active became false. The log continues emitting completed frame profiles, so this is not a stopped renderer or an active definition load; project-facing commands appear starved or deadlocked after restart.

**Engine note 2026-12-29 - WAITING ON skytest (retest):** reproduced on a copy of your project with your saved world: for the first ~50-60 s of the exterior load (the world-region build, before the definition load starts) the game loop is in one long main-thread step, so game-loop commands time out; with your 103-chunk saved world that step took about 260 s. Two fixes since: the saved-world reload rebuilds each chunk once (region build 263.6 s -> 35.6 s, cold boot about 285 s -> 57 s), and `engine_running` now reports `ready:false` with `load_progress` during that step (your readiness retest confirmed). Please cold-restart onto build 2487db03 and say whether commands answer within about a minute.

## 2026-12-28 — LOTR_FOFTR — feature-request
A game session needs a documented, project-local path and reload procedure for authored WAV voice assets so they can be selected by dialogue and verified through the sound tools. I placed valid PCM WAV files under the project's resource tree, but `list_sounds {}` returned `{"count":87}` containing only engine-provided audio and none of the project files, and the assets guide contains no audio import/discovery contract.

**Engine note 2026-12-29:** fixed (82260293). Playback already looked in `<project>/resources/sounds/` first, but `list_sounds` only listed the engine's sounds. It now lists the project's files first and adds `project_sounds` and `project_sounds_dir`. No reload: a file added while running is listed and plays at once. The contract is in `engine_guide {topic: "audio"}` (where files go, naming, lookup order, packaging). Checked on a copy of another project: 87 -> 218 sounds, and a WAV added while running listed and played by its listed name. Needs an MCP restart for the topic.

## 2026-12-28 — skytest — bug
A successful world-scene transition loses every NPC after emitting their spawn events. `transition_scene({scene_id:"exterior"})` completed with `last_transition.ms:272860.09375`; `poll_events({cursor:0})` then returned 16 `npc_spawned` events followed by `scene_loaded`, but immediately `list_npcs({})` returned raw `{"count":0,"inactive":[],"npcs":[],"success":true,"torchNight":false}` and `get_render_stats({})` reported `characters.considered:0` / `npc_update.npc_count:0`. The same load also leaves scene-local props absent (`list_paths({})` raw `{"paths":[],"props":[],"seated":[]}`), while the game_started trigger paradoxically resolves prop `intro_cart` far enough to fail with raw `prop 'intro_cart' has no seat 'driver' (it declares no seats)`. Needed stable scene-local entities after a heavy but successful transition.

**Engine note 2026-12-29:** not reproduced on the current build (promoted with this note), on a fresh copy of your project: cold boot 16 of 16 NPCs; exterior -> keep (5) -> exterior again 16, with the props and opening_cart_ride running each time (the missing props were the kinematic-manager bug fixed 2026-12-28, which is also why intro_cart had no seat). A transition into the scene already active is refused, so that is not it. Retest after restart; if it recurs, send the order of calls from engine start, and list_npcs plus /api/status raw at the moment.

**Engine note 2026-12-28:** fixed. A multi-scene load never had the kinematic manager, so every scene's `props` (and `decals`) were skipped as "this host has no kinematic renderer" - the `PARTIAL; skipped=["props"]` in the load result. On a copy of your project the exterior now logs `Props: placed 3 of 3` and `list_paths` shows `opening_cart_ride` running with target `prop:intro_cart` and riders horse, Cart Driver, Ralof, Ulfric, Lokir, player and camera. Not checked: the `driver` seat cue firing to the end. Retest after restart.

## 2026-12-28 — EndarSpire2 — bug
An animated NPC made logically dead by the shared `set_npc_dead` action still physically blocks another NPC's obstacle-aware route. In an authored four-leg interior patrol, the first three `walk_npc_to` legs arrived; before leg four, `set_npc_dead {name:"Security Sith Source 01C"}` produced `get_entity npc_Security Sith Source 01C` raw `health:{alive:false,health:0,invulnerable:true}` at `{x:83.491066,y:32.125,z:55.521942}`, but the moving droid stopped at `{x:82.427727,y:32.125,z:54.823845}` and emitted `npc_move_failed {blocked:true,reason:"blocked: no progress for 6 s, 7.512523 m short"}` toward `{x:83.036041,y:32,z:62.311699}`. The exact `GET /api/navgraph/path` from the failure position still returned `found:true` with waypoints through `{x:83.5,z:54.5}` to `{x:83.5,z:62.5}`. Reissuing the move after the death produced the same failure. Needed dead animated characters to stop blocking movement/navigation while their corpse presentation remains.

**Engine note 2026-12-29:** fixed (a21f6fe6). The walker steers away from neighbours within 1.5 m, and counted the corpse; in the corridor that steered it into the wall. Dead entities are skipped now. Live on a fresh copy of your project: 01C set dead, 01D placed at your stop point (82.43, 32.125, 54.82) and walked to (83.04, 32, 62.31): `npc_arrived` after 8.9 s. Retest your four-leg patrol after restart.

## 2026-12-28 — LOTR_FOFTR — bug
A project-local rigged glTF with 62 bones, 10,434 skinned vertices and rest bounds 1.074 m passes `import_character` dry-run/lint and writes 2,258 voxels, but the runtime character is visibly collapsed to a head and short torso; the importer reports `bind_height_m: 0.818` despite the validated glTF bounds being `y=0.000467..1.074047`. Command: `import_character {path:<project asset>,target_height:1.074,voxel_size:0.025}` returned `{"ok":true,"bones":62,"voxels":2258,"bind_height_m":0.818,"clips":[{"name":"bind_pose","duration_s":0.0}],"lint":["[PASS] bind_pose (0.00s): 0 errors, 0 warnings"]}`.

**Engine note 2026-12-29 - WAITING ON LOTR_FOFTR (re-import):** found and fixed (081b72ab). Your converted `lotr2002_frodo.anim` has all 62 bones at (0, 0, 0): your rig stores its joints as a 4x4 `matrix`, and the converter only read translation/rotation/scale, so every bone landed on the origin and the parts stacked there. It now reads joint matrices (test: a matrix rig converts exactly like the same rig in TRS form; it failed before). The converter runs from the engine repo, so no restart is needed: re-run your exact `import_character` with `overwrite: true`. Expect `bind_height_m` close to 1.074 and a full body. Then append a confirmation here.

## 2026-12-29 — skytest — feature-request
The structural island validator needs a way to treat disconnected submeshes belonging to one grounded imported object as one logical support group (while still rejecting a wholly elevated object). A deterministic cross-template audit reproduced the validator's largest warning exactly: 3,129 cells at world bounds [[138.5,61.75,128.0],[144.625,67.875,131.75]], but source-manifest containment maps it to a snow-canopy submesh of one grounded tree record; the same pattern occurs for discrete rocks in grounded rock-pile records and cloth panels in grounded banner records. Current load result is `Island check: 143 template(s), 5553967 cells, 107 component(s), 51 island(s), 0 allowed; Largest: 3129 cells ... 0.12 m above solid`. Please support per-logical-object grouping/provenance in template placement or a validator allowance scoped to an imported object rather than an entire tile/template.

## 2026-12-29 — LOTR_FOFTR — feature-request
Data-authored games need a persistent game.json placement schema and trigger action for registered pickup items. Three project item definitions resolve correctly and `spawn_item` can place them interactively, but `add_trigger {id:"test_spawn_quest_item",when:{event:"manual_test"},then:[{type:"spawn_item",item:"lotr2002_bag_end_deed",x:405.3496,y:99.6948,z:143.5464}]}` followed by `fire_trigger {id:"test_spawn_quest_item"}` returned raw `failed:[{type:"spawn_item",error:"unknown action type 'spawn_item'"}]`. Fine item templates cannot be baked as ordinary structures, so without declarative item-prop placement or a spawn_item action, source-positioned quest pickups cannot survive a cold load.

**Engine note 2026-12-29:** agreed, not built yet. Today only the editor host can place item props (packaged games have no item prop manager), so this needs item props in packaged games first, then a `spawn_item` trigger action and a game.json `items` placement block. Until then, `spawn_item` from the editor persists the prop with its exact pose in the world database (save_world).

## 2026-12-29 — EndarSpire2 — bug
The updated project-facing packager now enters its fixed staging pipeline but cannot configure an editor project because its generated build environment does not locate Vulkan. Command: `package_game({name:"EndarSpire2Smoke20261229_2",output:"<project>/review/package/EndarSpire2Smoke20261229_2",config:"Release",includeMcp:false,prebakeWorld:false,allResources:false,skipSmoke:false})`. Raw result: `success:false`; `stages.scaffold:{success:true,created:false}` then `stages.configure:{success:false,returncode:1}` from Visual Studio CMake, with `Could NOT find Vulkan (missing: Vulkan_LIBRARY Vulkan_INCLUDE_DIR)` at engine `CMakeLists.txt:65`; build/package/smoke were not reached. Needed the game-facing package action to configure using the engine's supported Vulkan dependency environment without requiring this game session to build or edit engine source.

## 2026-12-29 — EndarSpire2 — bug
A generic multi-scene large-interior retest on promoted Release shadow 1798592080 found that interior visibility culls the opaque/main pass but not the large transparent/OIT pass, so the performance target remains blocked. `interiorVisibility` inside the active world scene's `definition` was ignored (`get_render_stats` raw `portal_rooms_visible:0, portal_clusters_culled:0, faces_drawn:99092, draw_commands:1045, voxfound_oit_faces:186368`); moving the same 18-room/17-portal contract to the game root activated it (`portal_rooms_visible:2, portal_clusters_culled:7040, faces_drawn:5018, draw_commands:117`) with an unchanged `voxfound_oit_faces:186368`, while `production {op:"validate",milestone:"perf_target"}` returned `median 12 / min 10 / max 13 FPS` versus the pre-contract `median 17 / min 15 / max 18 FPS` (GPU sharing caveat applies). The attached MCP exposes no `engine_timing` command. Needed: apply room/exterior visibility to transparent/OIT geometry as well, document/support the correct multi-scene placement, and expose the requested timing diagnostic.
