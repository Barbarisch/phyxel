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

**Newest promoted build: git 7181a5f2 (2026-12-31).** New: selectable journal quest items, import rotate_* turns clips, project apiPort on a bare relaunch. Before that, 95eaedcc: New: project bitmap fonts (resources/fonts/<name>.png + .txi, "font": "<name>"), HUD buttons honor visibleWhen, delete_slot keeps the submenu. Before that, a0bf0e9f: New: static HUD buttons honor actionBind, journal quest-items view, Movie audio bus + movieVolume, settings widgets honor enabled/visible, idempotent remove_objective, play_video accepts path. Before that, 4fb30449 (save slots): New: named save slots (save_player/load_player slot, save_slots, menu load_slot/delete_slot + {{save.*}} tokens, trigger save_game/load_slot). Before that, e868e316 (journal, widget skins, label align, menu run_actions): New: interactive journal in the editor + packaged games; slider/checkbox/dropdown skins; label textAlign/verticalAlign; menu buttons run trigger actions (play_video). Before that, 0b0a3ee5 (tank camera, clip fallback, scene objectives, abilities key): New: tank camera chases the body; missing locomotion clips fall back to walk/run/idle; scene-definition objectives load; editor ToggleAbilities opens the spellbook. Before that, c7055280 (changed template clears its old box): New: a template whose file changed clears its whole old box on reload (and its listed record). Before that, 5b4b1a41: New in it: character ragdolls (`"ragdoll": true`, `ragdoll` / `ragdoll_recover` / `set_ragdoll` actions, `ragdoll` tool), import_character `target_length` + `render_budget`, get_render_stats `characters.part_capacity`, launch_engine `mute`. Before that: 53030b1c. MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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

**EndarSpire2:** nothing to retest right now. The engine owner is working on your packaging reports
(missing project resources, `allResources`, menu-start pre-bake), two previews sharing one texture, and a
HUD button that closes the abilities screen. The clean-GPU FPS run is the owner's to arrange.

**skytest:** nothing open on your side except the owner's physical click check (12-20) and your MCP-restart
request (12-31, a feature).

**LOTR_FOFTR:** nothing open.

**Waiting on the owner:** the 12-20 click check, the multiply-decal look (12-27), the character-preview
look (12-30), restarting the sessions' MCP servers when asked.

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
Two simultaneous character-preview image widgets in one temporary menu both reported loaded through GET /api/ui/previews (ids qa_front and qa_back, yaw 0 and 180, 1045 boxes each), but both returned texture:14 and only one preview image rendered in screenshot G:/Github/phyxel/screenshots/screenshot_20261231_030749_752.png. The project needed independent front/back review panes; sequentially reusing one preview widget did render both orientations correctly. Please give each visible preview widget an independent render target or explicitly reject simultaneous previews instead of silently sharing one.

## 2026-12-31 — EndarSpire2 — feature-request
A project-authored HUD needs its visible Abilities Close region to close the built-in spellbook with the mouse while preserving the project layout. After physical P opened hud_spellbook, a transparent button at the recovered Close rectangle with actionBind spellbook.close was drawn; POST /api/ui/click {id:abilities_close,screen:hud_spellbook} returned success:true, consumed:true, enabled:true, but GET /api/ui/widgets still listed hud_spellbook. actionBind ToggleAbilities produced the same no-op. Physical P closes it. Please expose/register a generic spellbook.close HUD action (or allow a HUD button to invoke a bound input action) with editor/packaged parity.

## 2026-12-31 — EndarSpire2 — bug
A Release package produced from an editor project with allResources:true omitted project-local nested UI images and bitmap-font files even though the staged source contains them, so the standalone starts responsively but falls back to engine UI/font assets. Command: package_game {name: EndarSpire2ReleaseFinal, output: C:\Users\jack\Documents\PhyxelProjects\EndarSpire2\dist\EndarSpire2ReleaseFinal, config: Release, prebakeWorld: true, allResources: true, skipSmoke: false, background: false}. Raw package checks: Test-Path dist\EndarSpire2ReleaseFinal\resources\ui\kotor\mainmenu16x12\loadscreen3.png -> False; Test-Path dist\EndarSpire2ReleaseFinal\resources\fonts\dialogfont16x16.png -> False. Raw standalone log: [ERROR] [UIRenderer] Failed to load UI image resources/ui/kotor/mainmenu16x12/loadscreen3.png (cant fopen); [WARN] [UI] Font dialogfont16x16 not loaded (no resources/fonts/dialogfont16x16.png + .txi in the project or the engine). /api/status on the packagers test process returned status ok and game_loop.responsive true, demonstrating a launch-only smoke can miss this packaging loss.

## 2026-12-31 — EndarSpire2 — bug
Clarification for the project-resource packaging loss: the MCP call supplied allResources:true, but the returned raw producer command was `produce_game.py EndarSpire2ReleaseFinal --from-project <project> --config Release --output <output> --prebake-world` with no `--all-resources`. The staging project retained the nested project UI image and bitmap font (Test-Path both True), while the final package omitted both (Test-Path both False). Please ensure package_game forwards allResources to the producer and that the package stage copies project-local nested resources rather than only engine defaults.

## 2026-12-31 — EndarSpire2 — bug
Pre-baking a packaged multi-scene project whose start scene is a menu fails before smoke instead of selecting or waiting for the playable world scene. Command: package_game with prebakeWorld:true on a two-scene project (menu start plus playable world). Raw result: scaffold true, configure true, build true, package true (1277 files), then `prebake: {success:false, errors:[switched world did not become ready for pre-baking], database_bytes:2826240}`; overall success false and no smoke stage. The temporary standalone API later reported status ok, game_loop.responsive true, and scene main_menu loaded, so the pre-bake readiness test appears to be waiting for a world while the manifest intentionally starts at the menu.

## 2026-12-31 — EndarSpire2 — gotcha
The new definition-derived standalone completeness audit shows the package loss is broader than the first log indicated: of 181 existing project resource files referenced by game.json or its bitmap-font sidecar, only 106 are present and 75 are missing. Raw result: python tools/audit_standalone_package.py --package dist\EndarSpire2ReleaseFinal --exe EndarSpire2ReleaseFinal.exe -> passed 5/7, missing_resource_files 75, valid false. Missing classes include the bitmap font PNG/TXI, 47 project UI images, and 26 referenced animated-door leaf templates. The engine smoke still returned success:true, menu_only:true because it only loaded the menu; this package would also lose world door geometry. This is clarification for package reports a5c534ba/01abcea0, not a project request for manual copying.

## 2026-12-31 — EndarSpire2 — bug
The produced standalone has no single complete runtime resource root: the staging project contains project-local UI/font/door files but lacks engine-global resources/rpg_items/anim/melee_anim_families.json, while the final package contains that engine file but omits 75 project-local referenced files. Launching the Release executable with the staging project as working directory, clicking the real New Game button, waiting for the 16.9-second first world load and heartbeat recovery, and skipping the movie reached a grounded player at the authored spawn, but the staging log accumulated 3,432 warnings including repeated `MeleeAnimMapper Could not open config: resources/rpg_items/anim/melee_anim_families.json` and `RpgItemRegistry Error iterating resources/rpg_items: path not found`. Raw paths: staging engine config Test-Path False; final package engine config present; staging project UI/font present; final project UI/font absent. Packaging needs a merged runtime resource tree containing both engine defaults and project overrides before smoke/world validation.

## 2026-12-31 — skytest — feature-request
Project-scoped MCP servers need a supported restart/reconnect command callable from a game-development session. The connected server is exact PID 52420 (`C:\Python\Python314\python.exe G:\Github\phyxel\scripts\mcp\phyxel_mcp_server.py`) with project engine PID 65872 as its job child on port 8123. `phyxel --help` exposes init/where/link/promote/doctor/new/up/status/feedback but no MCP restart. Restarting only the engine does not refresh tool schemas; killing MCP PID 52420 severs the current stdio transport and also kills its engine. Needed: a supervisor/reexec handshake or CLI/client operation that restarts the project MCP and engine then reconnects the active session.

