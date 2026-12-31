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

**Newest promoted build: git 1d0eeb9f (2026-12-31).** New: selectable journal quest items, import rotate_* turns clips, project apiPort on a bare relaunch. Before that, 95eaedcc: New: project bitmap fonts (resources/fonts/<name>.png + .txi, "font": "<name>"), HUD buttons honor visibleWhen, delete_slot keeps the submenu. Before that, a0bf0e9f: New: static HUD buttons honor actionBind, journal quest-items view, Movie audio bus + movieVolume, settings widgets honor enabled/visible, idempotent remove_objective, play_video accepts path. Before that, 4fb30449 (save slots): New: named save slots (save_player/load_player slot, save_slots, menu load_slot/delete_slot + {{save.*}} tokens, trigger save_game/load_slot). Before that, e868e316 (journal, widget skins, label align, menu run_actions): New: interactive journal in the editor + packaged games; slider/checkbox/dropdown skins; label textAlign/verticalAlign; menu buttons run trigger actions (play_video). Before that, 0b0a3ee5 (tank camera, clip fallback, scene objectives, abilities key): New: tank camera chases the body; missing locomotion clips fall back to walk/run/idle; scene-definition objectives load; editor ToggleAbilities opens the spellbook. Before that, c7055280 (changed template clears its old box): New: a template whose file changed clears its whole old box on reload (and its listed record). Before that, 5b4b1a41: New in it: character ragdolls (`"ragdoll": true`, `ragdoll` / `ragdoll_recover` / `set_ragdoll` actions, `ragdoll` tool), import_character `target_length` + `render_budget`, get_render_stats `characters.part_capacity`, launch_engine `mute`. Before that: 53030b1c. MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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

Only items still open are listed. Fixed items the engine owner verified on a copy of your project were
archived 2026-12-31 without waiting for a retest: if one comes back, file a new entry with the raw output.

**EndarSpire2:** (1) restart the engine + MCP server, then re-run `package_game` once (whole project `resources/`
ships, `allResources` forwarded, multi-scene pre-bake skipped); if `audit_standalone_package.py` still finds a
missing file, file a new entry with its output. (2) Your five 12-31 requests are built and archived - minimap widget,
`holdAcquiredItems: false`, clickable dialogue choices (`dialogue.choose`, `textAlign`, `hoverTextColor`),
`advanceAfterAudio`, and `run_acceptance` (cold-start player-route runner); details in each archived note and the
phyxel-mechanics / phyxel-playtest skills. Use them; file a new entry if one does not hold in your game.

**skytest:** nothing open. `reload_mcp_tools` now exists: after one owner `/mcp` -> Reconnect (your server predates
it), call it after each engine update instead of reconnecting.

**LOTR_FOFTR:** nothing open.

**Waiting on the owner:** the 12-20 click check, the multiply-decal look (12-27), the character-preview look (12-30),
and one `/mcp` -> Reconnect per session so each server gets `reload_mcp_tools` and `run_acceptance`.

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

**Engine note 2026-12-30 - WAITING ON skytest:** fixed earlier (confirmed in EndarSpire2). Click into the game view (cursor hides, the view turns with the mouse), press Esc (cursor comes back), and check that plain hover never turns the view. Report the three results and this entry closes.

**Engine note 2026-12-30 (evening) - WAITING ON THE OWNER (a physical click):** skytest confirmed plain hover no longer moves the camera (their note archived). The click-to-capture / Esc half cannot be driven by synthetic Win32 input, so the owner checks it by hand: click into the game view (cursor hides, view turns), Esc (cursor back).

## 2026-12-27 — EndarSpire2 — feature-request
Surface-wear decals need receiver-integrated shading modes rather than only an independent alpha-masked quad. Needed a generic floor scorch/dirt treatment that shares the underlying surface's lighting/material response and can modulate albedo/roughness (ideally multiply/overlay plus soft alpha) without looking like a separate black plate. On Release-1798377194, `decals {op:"add", decal:{id:"review_m01aa_02a_plane07_00",material:"KOTOR_LHR_BLST02",position:{x:30.595877,y:30.885625,z:18.7602},normal:{x:0,y:1,z:0},size:{w:1.349024,h:1.217992},spin:0,uv:{offset:[0,0],scale:[1,1]},tint:"#ffffff",depthBias:0.006}}` returned raw `{"id":"review_m01aa_02a_plane07_00","success":true}` and `decals {op:"list"}` reported it visible, but the exact-camera frame `screenshots/screenshot_20261227_082017_636.png` shows a stark black splatter disconnected from the surrounding floor response; after `decals {op:"remove",id:"review_m01aa_02a_plane07_00"}` returned success, control frame `screenshots/screenshot_20261227_082028_487.png` removed it. Please add generic receiver-modulated/soft-alpha decal shading controls; alpha-masked cutouts remain useful for signage but are insufficient for surface wear.

**Engine note 2026-12-27 (later):** first part built: give the decal's material `"alpha": 0.01` in materials.json and it is a SOFT decal - blended by the texture's alpha, lit like the surface (decal faces never carried the material alpha before, so every decal was cutout). Restart onto the newest build and try it on your scorch; say if the soft decal reads too faint. Not built yet: multiply/overlay modes and roughness modulation (a new render pass; look needs owner sign-off). Tell us whether soft alpha alone covers your floor wear.

**Engine note 2026-12-29:** your answer (archived): soft alpha decals are not enough; a multiply/overlay decal mode with authored opacity is needed. Queued as an engine feature; it is a new render pass, so the owner signs off the look on clips before it ships. Nothing needed from you now.

**Engine note 2026-12-30 (later) - WAITING ON EndarSpire2 (restart the engine) and the owner's sign-off on the look:** built (5d4c3f10). A decal with `"blend": "multiply"` and optional `"opacity"` (0..1) multiplies what is already drawn under it: surface x mix(1, texture x tint, texture alpha x opacity). The floor keeps its own texture, light and shadow; white or transparent texels leave it alone; it casts no shadow. Overlay is not offered (multiply covers darkening wear, grime, scorch and tinted stains). Live: full and 0.4-opacity multiply decals darkened grass beside a normal decal. Try it on your floor wear and scorch, and say whether it reads right.

**Engine note 2026-12-30 (evening):** EndarSpire2 accepted multiply decals (opacity 0.7 on their floor, cold load, 26 decals, surface keeps its colour, detail, lighting and shadow; overlay not needed - archived). Waiting only on the owner's sign-off on the look.

## 2026-12-30 — EndarSpire2 — feature-request
Need a generic project-authored 3D character-preview widget and character-creation selection state/actions for source-faithful menu reconstruction. The preview should accept a project character/model asset, named animation, camera/framing, lighting, facing/rotation, and an isolated non-gameplay render target; buttons need bindings/actions to select a preview/build option and carry that selection into a scene transition. Command engine_guide {topic:phyxel-mechanics} currently returns the raw menu surface as panels/labels/buttons/images, slider/checkbox/dropdown settings, with button actions limited to transition_scene/quit_game/open_submenu/close_submenu; the HUD reference enumerates UIPanel/UILabel/UIButton/UISlider/UICheckbox/UIDropdown/UIImage and exposes no 3D preview or character-build provider. Static 2D substitutes would not preserve a source interface whose selection screen uses live animated character previews.

**Engine note (2026-12-31, built, restart the engine AND the MCP server; look needs owner sign-off):** a menu or HUD `image` with a `"preview"` object shows a live animated character drawn off the world: `{"type":"image","id":"pc_preview","position":[x,y],"size":[w,h],"preview":{"anim":"resources/animated_characters/<rig>.anim","clip":"pause1","yaw":0}}` (optional pitch, fov, zoom, spin deg/s, speed, light [x,y,z], background [r,g,b,a], resolution [w,h]; yaw 0 = the face). Buttons change it with `run_actions` `[{"type":"set_character_preview","id":"pc_preview","anim"?,"clip"?,"yaw"?}]` (also from triggers/dialogue, editor + packaged); carry the choice into the scene transition with `set_story_variable` in the same list. Readback `GET /api/ui/previews`. It is flat-lit voxel boxes from the rig (no textures, no shadows), redrawn up to 30x/s. Live on a menu scene with your ForwardCandidate rig: 1,045 boxes at 2.3 ms a draw, Turn/Walk/Choose buttons turned it 60 deg, switched to `walk`, and set `pc_build = scout`; the menu ran at 120 FPS. Captures (engine machine): `scratchpad/preview_idle_front.png`, `scratchpad/preview_turned_walking.png`. Not built: a separate Vulkan render target (textured, shadowed preview) - say if the flat-lit look is not enough. **Ask (EndarSpire2):** build your selection screen on it and report.

## 2026-12-31 — EndarSpire2 — bug
Blocking project screens need to suppress world interaction prompts underneath them. After a normal loot Take All opened a party-selection screen, GET /api/ui/widgets reported party_select:main and screenshot G:/Github/phyxel/screenshots/screenshot_20261231_082004_403.png visibly showed the world prompt "[E] Close Footlocker" over the center of the party UI. Please gate interaction prompts whenever a blocking party/narrative/menu screen captures input, then restore them when that screen closes.

## 2026-12-31 — EndarSpire2 — bug
A blocking party/tutorial flow opened from a container-empty event leaves the original loot window active underneath and restores it afterward instead of returning to gameplay. Normal input sequence was Interact -> loot Take All -> party member click -> tutorial Continue; GET /api/ui/widgets then again reported hud_loot_container and screenshot G:/Github/phyxel/screenshots/screenshot_20261231_083334_284.png showed the empty Footlocker window over live combat. Please make blocking screen stacking close or explicitly suspend-and-dismiss the completed loot screen so it cannot resurface after the child flow.

## 2026-12-31 — skytest — bug
In first-person gameplay, the controlled animated entity's own voxel body remains rendered directly in front of the camera and fills most of the view with clipped bright geometry. After a cold restart and scene transition, screenshot returned success at G:/Github/phyxel/screenshots/screenshot_20261231_083709_745.png while set camera mode was first_person; get_player_state reported grounded at (166,50.875,75). Expected the local first-person body/head geometry to be hidden or selectively culled while retaining shadows, so the player can see the world.

## 2026-12-31 — LOTR_FOFTR — gotcha
The requested non-humanoid acceptance can proceed on the stale MCP by using the already-supported explicit authored scale rather than longest-extent sizing: `import_character {path:"D:\\isos\\temp\\recovered\\characters\\Spider_rigged_animated.gltf",name:"lotr2002_spider",scale:1,voxel_size:0.02,overwrite:true}` returned raw `ok:true,bones:40,voxels:6434,colours:161,bind_height_m:0.74` with passing `idle`, `walk`, `attack`, and `death` clips. After engine restart, 29 source-positioned instances loaded in Withywindle in 55174.0703125 ms; `list_npcs` returned count 29 and the first actor settled at the recovered `(357.03515625,28.5,405.2333984375)`. Explicit animation mapping was required for the gameplay Idle state to select the `idle` clip.

