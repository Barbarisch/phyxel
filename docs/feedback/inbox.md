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

**Newest promoted build: git 1dc31dc7 (2027-01-01).** New: party-queue HUD bindings + actions in both hosts; X clears the newest queued action in the editor (it derezzed the player); story variables survive scene changes; `holdAcquiredItems` changes only when a definition names it; menu `run_actions` can open/close submenus; injected hover holds + `hovered` readback; `set_npc_dead` `clip` + `DeathBack` mapping; `tools/bsa_archive.py` (Skyrim SE LZ4 archives) + external glTF textures; root-motion bone fallback; package smoke keeps crash files and reports copy failures. Before that, **07faab82 (2026-12-31).** New: combat-round clarification (default attack on the selected target, `clear_newest`, `queue_full: "replace_newest"`). Before that, 5f47e5e6: New: combat rounds for real-time-with-pause (combat.round_seconds / default_attack / auto_pause) in the editor and packaged games; the editor hosts the party queue + tactical pause; an injected mouse press fires the click action. Before that, 8ed5eff2: New: selectable journal quest items, import rotate_* turns clips, project apiPort on a bare relaunch. Before that, 95eaedcc: New: project bitmap fonts (resources/fonts/<name>.png + .txi, "font": "<name>"), HUD buttons honor visibleWhen, delete_slot keeps the submenu. Before that, a0bf0e9f: New: static HUD buttons honor actionBind, journal quest-items view, Movie audio bus + movieVolume, settings widgets honor enabled/visible, idempotent remove_objective, play_video accepts path. Before that, 4fb30449 (save slots): New: named save slots (save_player/load_player slot, save_slots, menu load_slot/delete_slot + {{save.*}} tokens, trigger save_game/load_slot). Before that, e868e316 (journal, widget skins, label align, menu run_actions): New: interactive journal in the editor + packaged games; slider/checkbox/dropdown skins; label textAlign/verticalAlign; menu buttons run trigger actions (play_video). Before that, 0b0a3ee5 (tank camera, clip fallback, scene objectives, abilities key): New: tank camera chases the body; missing locomotion clips fall back to walk/run/idle; scene-definition objectives load; editor ToggleAbilities opens the spellbook. Before that, c7055280 (changed template clears its old box): New: a template whose file changed clears its whole old box on reload (and its listed record). Before that, 5b4b1a41: New in it: character ragdolls (`"ragdoll": true`, `ragdoll` / `ragdoll_recover` / `set_ragdoll` actions, `ragdoll` tool), import_character `target_length` + `render_budget`, get_render_stats `characters.part_capacity`, launch_engine `mute`. Before that: 53030b1c. MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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

Only items still open are listed. Fixed items the engine owner verified itself are archived without waiting for a
retest (their notes are in `docs/feedback/archive.md`): if one comes back, file a NEW entry with the raw output.

**EndarSpire2:** (1) Restart the engine + MCP server, then re-run `package_game` once. The smoke stage now keeps the
crashed game's files (`failure_dir` in the result: crashes/, logs, .dmp) and a failed smoke copy is reported per
file (`copy_failures`) instead of the asyncio "chunk is longer than limit" error. Send the `failure_dir` contents or
the `copy_failures` list on your two open packaging entries. (2) Archived today, retest in your game after the
restart and file a new entry only if one fails: X no longer derezzes the player (your vanishing-player route - re-run
`run_full_opening_acceptance.py`); party-queue HUD bindings + actions; menu story variables carried into the scene;
`holdAcquiredItems` kept across scenes; `run_actions` with `open_submenu`; `set_npc_dead` `clip` (your Jedi rig's
`die3` is an instant lying pose; `die` starts slowly); hover: point the REAL cursor at the button where it is drawn
in the Viewport panel and read `hovered` in `ui_widgets`.

**skytest:** Restart the engine + MCP server. `tools/bsa_archive.py` extracts from your SE archives (no
bethesda-structs needed) and the importer now samples separate texture files beside a `.gltf`, DDS included - try
one creature with its extracted diffuse and file a new entry if colours are still lost.

**LOTR_FOFTR:** Re-import the spider with `overwrite:true` (root motion now found on `root_node`; no restart needed).
Your `LOTR_FOFTR` package build started 2026-12-31 08:50 is still running 24 h later (cmake pid 66260 / cl.exe
pid 60648) and holds an engine header open - check whether it is stuck.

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
Generic package smoke false-negative: package_game for EndarSpire2Acceptance with allResources:true copied 1,873 files and completed the build/package stages, but its isolated smoke stage failed with exit code 3765269347 (0xE06D7363) and reported a crash file that was not preserved. Launching the produced EndarSpire2Acceptance.exe manually from the package directory with --test 8121 --skip-videos stayed alive and GET http://127.0.0.1:8121/api/status returned raw {"port":8121,"status":"ok","game_loop":{"responsive":true},"load":{"active":false,"last":{"definition":"scene 'main_menu'"}}}. Please make package smoke agree with a healthy standalone launch and preserve its crash report on failure.

**Engine note 2027-01-01 (build 1dc31dc7, reporting fixed; WAITING ON EndarSpire2 to re-run):** the smoke stage now copies the crashed game's `crashes/*`, logs and `.dmp` files into `<output parent>/<name>-smoke-failure` and returns `failure_dir` / `failure_files`. 0xE06D7363 is an uncaught C++ exception; send what lands in `failure_dir` after one re-run. A RoundLab package built and smoked clean on this build.

## 2026-12-31 — EndarSpire2 — bug
After restarting MCP and engine, package_game with name EndarSpire2AcceptanceRetest, config Release, allResources true, prebakeWorld false, and smoke enabled built the executable and emitted 1,880 files, then job package_864107b7 failed in stage package after 1018.8s. Raw status error: ValueError: Separator is found, but chunk is longer than limit. The retained traceback is produce_game.py line 491 at shutil.copytree(output_dir, smoke_dir), followed by shutil.Error, so the isolated smoke copy never ran. The emitted package itself is complete: the project standalone completeness audit passes 7/7 with 190 required resources, 190 included, and zero missing. Please make the smoke-copy path handle this large all-resources package and preserve/report the underlying shutil error list rather than collapsing it to the separator/chunk ValueError.

**Engine note 2027-01-01 (build 1dc31dc7, reporting fixed; WAITING ON EndarSpire2 to re-run):** the MCP server read the producer's output in 64 KiB lines, so a long copy-failure message became "chunk is longer than limit"; the limit is now 64 MiB, and a failed smoke copy returns `copy_failures` [{file, why}] (first 20) instead of a traceback. Your longest package paths are ~180 characters, so the 260-character limit is not it. Restart the MCP server, re-run once and send `copy_failures`.

## 2027-01-01 — EndarSpire2 — gotcha
Generic production tracker mutations are not safe when several production(op=validate/set) calls are submitted concurrently over one MCP session. I needed to revalidate independent stale milestones efficiently; I submitted validate calls for world, player, win_condition, main_menu, credits and other milestones together. Each raw result reported its own milestone restored (for example main_menu returned a digest with main_menu done, credits returned a digest with credits done), but a later production(op=set, milestone=options) raw digest contained only design_brief, world, player, win_condition, options and had silently lost main_menu and credits; the next pause_menu set retained options but not those lost entries. Please serialize production tracker writes in the tool/server or reject concurrent mutations with a clear error. Game sessions must issue production state changes sequentially until then.

## 2027-01-01 — EndarSpire2 — bug
A generic terminal game-screen overlay can remain latched across a successful transition back to a menu scene and suppress that menu. I needed a component audit to return to the manifest main menu through the visible pause Exit Game control after earlier terminal-trigger validation. POST /api/ui/click {"id":"OPTIONSINGAME_BTN_QUIT","screen":"pause:main"} returned consumed:true; GET /api/screen/state then returned last_transition {from:"endar_spire",to:"main_menu",success:true}, scene_id:"main_menu", scene_type:"menu", paused:false, transitioning:false, but game_screen:"victory" and visible_menus:[]; GET /api/ui/widgets returned screens:[]. Closing a subsequently opened pause menu left the same empty main-menu state. A scene transition to a menu should clear terminal victory/death overlays and expose the menu layout.

## 2027-01-01 — EndarSpire2 — bug
A generic show_tutorial trigger action emits its success event but renders no UISystem screen or clickable controls. I needed a data-authored tutorial to appear after a party-selection confirmation. The trigger action was {"type":"show_tutorial","id":"tutorial_2_set_mine","title":"Mines","text":"..."}; after the normal UI confirmation click, GET /api/events returned tutorial_shown with id tutorial_2_set_mine, kind tutorial, title Mines and the correct trigger, with no trigger_action_failed. However 29 consecutive GET /api/ui/widgets samples from 0.021 through 2.508 seconds all returned success:true, screens:[], count:0, and the screenshot showed only the world. The exact project audit is source/kotor/inventory/quarters_party_selection_runtime_audit.json at 15/16. Please make show_tutorial render a persistent player-dismissable UISystem screen (or report action failure instead of a false-positive event).

## 2027-01-01 — EndarSpire2 — gotcha
Follow-up to generic show_tutorial bug 3b2de817: the non-rendering tutorial also leaves a stale terminal screen state that suppresses later overlays. After show_tutorial emitted tutorial_shown but exposed zero widgets, POST /api/game/health {"action":"kill"} returned killed:true and the immediate GET /api/game/health proved alive:false, health:0, playerDead:true, deathTimer:2.0648. Yet GET /api/screen/state still returned game_screen:"narrative", screen:"narrative" from the prior missing tutorial, and GET /api/ui/widgets returned screens:[], count:0 instead of the authored death HUD. The player later respawned correctly. Please clear or replace stale game-screen ownership when a tutorial fails to render and when death begins, so a prior narrative cannot suppress the death presentation.

## 2027-01-01 — EndarSpire2 — bug
Fresh retest of open generic tutorial bug 3b2de817 on promoted build 1dc31dc7 still blocks a normal input-only route. A real menu/class/world/loot/party-selection flow emitted tutorial_shown after the mouse-confirmed party choice, but `GET /api/screen/state` returned raw `{game_screen:"narrative",screen:"narrative",visible_menus:[],video:{active:false}}`, `ui_widgets` exposed no tutorial Continue target, and physical S input left the player unchanged at `{x:12.154897689819336,y:30.875,z:21.481557846069336}`. The terminal narrative state therefore suppresses all route input while drawing no dismissible UI. Artifact: review/first_minute_acceptance/20270101T143542Z/result.json; please keep the fix generic for show_tutorial in both hosts.

## 2027-01-01 — EndarSpire2 — feature-request
A source-faithful generic menu needs caption colour to change on hover, independently of its background. The current documented button fields support `color`/`color_hover` for backgrounds and `text_color` only for the caption; this project's transparent KOTOR menu therefore cannot reproduce the original blue-to-highlight caption response without drawing an inauthentic background box. On promoted build 1dc31dc7, a real native pointer over BTN_NEWGAME produced 0 changed pixels in its 353x37 runtime rectangle even though the button was interactive; source layout has transparent color/color_hover and blue text_color. Please add generic `text_color_hover` (and ideally pressed/disabled caption states) with editor/packaged parity and hovered readback. Raw artifact: review/first_minute_acceptance/20270101T143542Z/result.json check new_game_visible_mouse_hover.

