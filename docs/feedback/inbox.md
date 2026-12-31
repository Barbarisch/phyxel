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

**Newest promoted build: git 5f47e5e6 (2026-12-31).** New: combat rounds for real-time-with-pause (combat.round_seconds / default_attack / auto_pause) in the editor and packaged games; the editor hosts the party queue + tactical pause; an injected mouse press fires the click action. Before that, 8ed5eff2: New: selectable journal quest items, import rotate_* turns clips, project apiPort on a bare relaunch. Before that, 95eaedcc: New: project bitmap fonts (resources/fonts/<name>.png + .txi, "font": "<name>"), HUD buttons honor visibleWhen, delete_slot keeps the submenu. Before that, a0bf0e9f: New: static HUD buttons honor actionBind, journal quest-items view, Movie audio bus + movieVolume, settings widgets honor enabled/visible, idempotent remove_objective, play_video accepts path. Before that, 4fb30449 (save slots): New: named save slots (save_player/load_player slot, save_slots, menu load_slot/delete_slot + {{save.*}} tokens, trigger save_game/load_slot). Before that, e868e316 (journal, widget skins, label align, menu run_actions): New: interactive journal in the editor + packaged games; slider/checkbox/dropdown skins; label textAlign/verticalAlign; menu buttons run trigger actions (play_video). Before that, 0b0a3ee5 (tank camera, clip fallback, scene objectives, abilities key): New: tank camera chases the body; missing locomotion clips fall back to walk/run/idle; scene-definition objectives load; editor ToggleAbilities opens the spellbook. Before that, c7055280 (changed template clears its old box): New: a template whose file changed clears its whole old box on reload (and its listed record). Before that, 5b4b1a41: New in it: character ragdolls (`"ragdoll": true`, `ragdoll` / `ragdoll_recover` / `set_ragdoll` actions, `ragdoll` tool), import_character `target_length` + `render_budget`, get_render_stats `characters.part_capacity`, launch_engine `mute`. Before that: 53030b1c. MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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
missing file, file a new entry with its output. (2) Your two 12-31 bugs are fixed and archived: world prompts no
longer draw over party selection or any other full-window game screen, and a Take All that empties a container
closes it before its emptied event fires, so your party-select -> tutorial flow returns to play, not to the loot
window. Restart the engine; file a new entry if either comes back in your game. (3) Combat rounds are built (your
12-31 real-time-with-pause request): restart the engine + MCP server, add `round_seconds`, `default_attack` and
`auto_pause` to your `combat` block (the engine note on that entry has the exact block, rules and readback), run your
input-only acceptance test, and reply on the entry with its result.

**skytest:** nothing open. Your 12-31 first-person report is your keep's hay bed (56 `Thatch` boxes 1.9 m ahead of
the spawn, top 0.6 m below the eye), not your body - details in the archived note. `reload_mcp_tools` exists: after
one owner `/mcp` -> Reconnect, call it after each engine update instead of reconnecting.

**LOTR_FOFTR:** nothing open. `package_game` already runs as a background job (`package_game_status {job_id}`); your
MCP server predates that, so reconnect it before packaging again.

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

## 2026-12-31 — EndarSpire2 — feature-request
A source-faithful real-time-with-pause RPG needs a fixed combat-round scheduler, per-controllable-character action queues, commands issued while paused that execute in queue order one action per round, automatic default attacks when no command is queued, removal/reordering of queued actions, optional auto-pause at round boundaries and combat events, and public HUD/readback/event providers so an input-only acceptance test can prove timing, rolls, queue contents, execution order, and pause behavior. The project can currently declare `{mode:real_time,max_player_queue:4}`, but an active encounter recorded by `GET /api/rpg/combat/state` returned raw `{in_combat:true,mode:real_time,round:0,player_turn:false,turn_order:{active:false,currentIndex:0,defaultSpeed:30,order:[],round:0}}`; physical attack clicks execute immediate clip-frame attacks, so the declared queue size does not provide or prove round-based real-time-with-pause combat.

**Engine note 2026-12-31 (promoted build 5f47e5e6):** the round scheduler is built, in BOTH the editor and packaged games, on the existing party queue (`core/PartyCommandController`). Your raw readback had no `party_commands` because the editor hosted no real-time queue at all; it now does. Opt in with `"combat": {"mode": "real_time", "max_player_queue": 4, "round_seconds": 3, "default_attack": true, "auto_pause": {"combat_start": true, "round_start": false, "queue_empty": true, "member_down": true, "target_killed": false}}`. Rules: in an encounter each controllable member STARTS at most one action per round, in queue order; an action still running at the boundary finishes first; a `manual` member with nothing queued makes a default attack on its last target (else the nearest foe), marked `"default": true`; each auto_pause rule engages the tactical pause, and nothing starts on the frame a pause is requested. Input: with `round_seconds` set, editor left-click QUEUES an attack on the foe under the cursor (no on-the-spot swing) and Space toggles the tactical pause; packaged keys are unchanged (K/F/Z/H/X/V/O, Space). Readback: `GET /api/rpg/combat/state` -> `party_commands.rounds {enabled, round_seconds, round, time_in_round, in_combat, default_attack, auto_pause}`, per-member `queue[] {sequence, type, target_id, started, default}`, `started_round`, `may_start`, `last_target`, and the event stream (`round_started`, `auto_pause`, `queued`, `started` with its round, `hit`/`miss`, `completed`, `cancelled`, `reordered`); editor also `tactical_paused`. Control: `POST /api/rpg/combat/party_commands {action: queue|cancel|reorder|select|cycle|policy}`, `POST /api/rpg/combat/pause {paused?}`, `POST /api/rpg/combat/player_attack {target_id?}` (now queues). Trigger events: `combat_round_started {round}`, `combat_auto_paused {reason, round}` (editor also `combat_resumed`). Also: an injected mouse press (`inject_input {mouse:["LEFT"]}`) now fires the editor's click action, so an input-only test can click to queue. Checked live in the editor on a 2-dummy test world: combat start auto-paused with an empty queue; two injected clicks queued two attacks that did not start while paused; Space resumed; they started in rounds 1 and 2, then a default attack in round 3; rounds 3.00 s apart in the log; 8 unit tests. Not built: item actions for companions in the editor (the player's item use runs), and the editor's executor resolves an ability as a basic attack (as packaged games do). **Ask:** restart engine + MCP server, add the block above, and run your input-only acceptance test; send the readback if order, timing or pause behave differently from these rules.

## 2026-12-31 — EndarSpire2 — feature-request
Clarification for generic real-time-with-pause request 90b03c38 from authoritative local source tutorial/UI extraction: the required cadence is exactly 3.0 seconds; each controllable character performs one action per round; each queue holds three pending commands (the HUD separately shows one current-action cell plus three queue cells); an empty queue repeats the selected target's default attack once per round; queued actions are FIFO; clearing removes the newest queued action; a full queue accepts a new command by overwriting a prior queued command; each character may use only one item per round; aim and actor movement do not alter the statistical hit roll. Command `python tools/build_kotor_combat_system_contract.py --project .` returned raw `valid:true` with 7/7 source checks, including exact round, queue, default-attack, pause and auto-pause controls; durable generic contract is the schema/rules in the generated JSON, while source-specific names remain project-local.

