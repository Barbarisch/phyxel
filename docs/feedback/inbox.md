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

**Newest promoted build: 2027-01-01 17:06, git 77a1d3d0 (restart the engine AND the MCP server; `/mcp` -> Reconnect once so the server stops taking the engine down with it on later reconnects).** Also new since the morning: a player authored above open ground is no longer frozen for 15 s after load; New: authored HUD panels (`panel.open|close|toggle:<name>` buttons, `hud_panel` action, game.json `hudKeys`, `panel.<name>` visibility); scripted progression (`award_xp`, `set_xp`, `level_up_player`, `progression.auto_level`, `player.levelPending`, `progression.level_up` button; the editor now keeps a player sheet); `/api/ui/hover {id, screen?}`; combat approach routes on first use in a transitioned scene, Space no longer jumps during a fight, jumps stop at ceilings; C opens the equipment screen; `set_story_variable_random_choice`; `player.appearances`; `tools/font_txi_from_atlas.py`.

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

**EndarSpire2:** Restart the engine + MCP server (`/mcp` -> Reconnect), then: (1) re-run `run_full_opening_acceptance.py` and send the new `player_teleported` event from the post-victory reset (8c48e4bc); (2) re-import every `chargen_*` appearance rig with `rotate_y: 180` - they face -Z, so the player walks backwards (forward-axis entry, 2b8f5742); (3) if the player still covers the view in a close fight, send `GET /api/camera` (`camera_owner_alpha`, `camera_owner_hidden`) and NPC positions from that moment (de5bd75a); (4) rerun `audit_kotor_random_name_runtime.py` (text input refresh) and the `kotor_game_over_ok` click (game-over button transition) - both fixed, not yet checked live; (5) re-save your checkpoint slot once: old slots have no fired-trigger list. Archived as fixed and checked here: set_xp validation, `skip_videos:false`, `party.any`, screen button actions, once-triggers across a slot load, `save.<n>.selected`, `@key` dialogue, `player.deathPolicy`, the equipment->party crash. File a new entry only if one fails.

**skytest:** Restart the engine + MCP server. `tools/bsa_archive.py` extracts from your SE archives (no
bethesda-structs needed) and the importer now samples separate texture files beside a `.gltf`, DDS included - try
one creature with its extracted diffuse and file a new entry if colours are still lost.

**LOTR_FOFTR:** Re-import the spider with `overwrite:true` (root motion now found on `root_node`; no restart needed).
Your `LOTR_FOFTR` package build started 2026-12-31 08:50 is still running 24 h later (cmake pid 66260 / cl.exe
pid 60648) and holds an engine header open - check whether it is stuck.

**Waiting on the owner:** the 12-20 click check, the multiply-decal look (12-27),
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

## 2027-01-02 — EndarSpire2 — bug
A generic real-time combat default-attack route cleanup silently resets the playable actor to the scene spawn immediately after normal victory, breaking continued input-only traversal. Command `py -3 tools/run_full_opening_acceptance.py --port 8120` on promoted Release 77a1d3d0 used only ordinary player input; the child first-minute gate ended with player `{x:43.473991,y:31.25,z:30.238398}`, grounded, normal combat victory, and the forward door open, and the parent immediately passed that exact handoff, but its first movement sample was `{x:15.424800,y:30.75,z:20.121500}` (the authored spawn) before input then moved to `{x:20.110321,y:31.25,z:28.494680}` and remained blocked behind earlier geometry. No death/respawn or player-position event appears between `combat_victory` and the reset. Raw artifacts: `review/full_opening_acceptance/20270102T051405Z/result.json` and `events.json`. The player transform must remain at the resolved combat location after victory/route teardown.

**Engine note 2027-01-02 (build after 77a1d3d0):** Root cause not found yet: your triggers, the respawn path, restaging, the NavGrid build and `load_player_state` are ruled out. This build adds a diagnostic: any jump of the player of more than 2.5 m in one frame now logs a warning and emits `player_teleported` {from, to, distance, last_api_command, last_trigger_action, respawned}. Please rerun `run_full_opening_acceptance.py` after restarting and send that event.

## 2027-01-02 — EndarSpire2 — bug
Generic third-person owner hiding/fading fails during a close combat camera compression and leaves the animated player obscuring most of the view. I needed the authored camera ownerFadeDistance 2.75 and ownerHideDistance 2.5 to fade/hide the owner whenever collision shortened the boom. Command `py -3 tools/run_first_minute_acceptance.py --port 8120` on Release 77a1d3d0 returned raw `Machine verdict: PASS; visual review: pending` and captured `G:/Github/phyxel/screenshots/screenshot_20270102_020054_839.png`; the editor properties in that frame report player camera distance 1.9 while the opaque player fills the viewport. `get_camera` after the route confirms `owner_fade_distance:2.75`, `owner_hide_distance:2.5`, but the observed close frame did not hide/fade the owner. Please make the generic third-person owner alpha/hide threshold apply consistently to imported animated player appearances during collision-compressed combat camera motion.

**Engine note 2027-01-02 (build after 77a1d3d0):** Not reproduced. With your exact camera block (third_person, ownerFadeDistance 2.75, ownerHideDistance 2.5) and the boom compressed to 1.7 m by a wall, the player is hidden: `GET /api/camera` gave `camera_owner_alpha: 0.0, camera_owner_hidden: true`. In your frame the large figure beside the camera may be a companion, which is never faded. Next time it happens, please send `GET /api/camera` (`mode`, `camera_owner_alpha`, `camera_owner_hidden`) and `list_npcs` positions from that moment.

## 2027-01-02 — EndarSpire2 — gotcha
Fresh promoted-build follow-up confirms open generic post-victory reset bug 8c48e4bc is still present after unrelated project regeneration. Command `py -3 tools/run_first_minute_acceptance.py --port 8120` on Release 77a1d3d0 passed ordinary first-corridor strike/victory/door checks and wrote `review/first_minute_acceptance/20270102T065237Z/result.json`; immediately afterward `get_entity {id:"player"}` returned raw position `{x:15.424799919128418,y:30.75,z:20.12150001525879}` (the authored opening spawn) rather than the corridor victory position visible in `screenshot_20270102_020054_839.png`. This is current retest evidence for 8c48e4bc, not a new project workaround.

**Engine note 2027-01-02 (build after 77a1d3d0):** See the note on 8c48e4bc.

## 2027-01-02 — EndarSpire2 — gotcha
Fresh strict first-minute visual retest confirms open generic third-person owner fade/hide bug de5bd75a after the new equipment flow passed mechanically. Command `py -3 tools/run_first_minute_acceptance.py --port 8120` on Release 77a1d3d0 produced machine verdict PASS and frame `G:/Github/phyxel/screenshots/screenshot_20270102_024709_871.png`; the editor properties in that frame report player Distance: 1.9 while the opaque player torso/arm fills most of the view despite authored ownerFadeDistance 2.75 and ownerHideDistance 2.5. The result artifact is `review/first_minute_acceptance/20270102T073747Z/result.json`; visual review remains failed/pending because this obscures combat.

**Engine note 2027-01-02 (build after 77a1d3d0):** See the note on de5bd75a: not reproduced; please send the camera readback from that moment.

## 2027-01-02 — EndarSpire2 — gotcha
Fresh strict input-only follow-up to bug 8c48e4bc on promoted Release 77a1d3d0 confirms the post-victory playable-actor reset occurs after an apparently valid handoff, not necessarily during combat cleanup. I needed the same living actor to continue ordinary navigation after a normal real-time combat victory. Command `py -3 tools/run_full_opening_acceptance.py --port 8120` produced `review/full_opening_acceptance/20270102T085356Z/result.json`: the handoff passed with combat inactive and the player stable for 3.0 s at raw position `(43.5215187,31.125,29.9894180)`, but the next input-only navigation trace began at the scene spawn `(15.4247999,30.75,20.1215000)`, later reached `(20.1004562,31.25,28.4959335)`, then stopped moving 39.259 m from its target; raw result was `[FAIL] phase_grenade_and_room_five`, while the event transcript still records `combat_victory`, route-door unlock/open, and no scene transition. Please use this delayed-boundary reproduction with the original report.

**Engine note 2027-01-02 (build after 77a1d3d0):** See the note on 8c48e4bc: rerun and send the new `player_teleported` event.

## 2027-01-02 — EndarSpire2 — bug
Retest for 2b8f5742 on promoted Release 77a1d3d0 still fails the player-facing result after the requested cold re-import. Command `import_character {path:"source/kotor/converted/character_gltf/P_Male_A_Med_01_Awakening/P_Male_A_Med_01_Awakening.glb",name:"P_Male_A_Med_01_Awakening_ForwardCandidate",target_height:1.825,rotate_y:180,overwrite:true}` returned raw `ok:true,bones:96,voxels:1045,clips:286`; after a cold restart, `py -3 tools/audit_player_forward_axis_runtime.py --project . --port 8120` returned `physical_w_moves_controller_forward:true` and +Z displacement 0.95896, but its fresh player-facing screenshot `G:/Github/phyxel/screenshots/screenshot_20270102_052359_977.png` shows the character's face/chest toward the third-person camera positioned behind the controller, so visible anatomy remains 180 degrees opposite controller facing. Please treat the mechanical dot-product pass as insufficient; the generic importer/runtime orientation still disagrees visually.

**Engine note 2027-01-02 (build after 77a1d3d0):** Same cause as the forward-axis entry: the rendered rig is a `chargen_*` appearance rig, and those face -Z. Re-import them with `rotate_y: 180`.

## 2027-01-02 — EndarSpire2 — gotcha
Fresh continuation evidence strengthens open post-victory reset bug 8c48e4bc/db6ae7c3 and corrects a false-negative acceptance window: the input-only first-minute run sampled the player at corridor position {x:43.502449,y:31.125,z:30.072361} immediately after victory and again after 3 s with drift 0.0, but the legitimate same-runtime continuation later read {x:15.424800,y:30.75,z:20.121500} (scene spawn) while corridor_hostiles_defeated:true, combat.in_combat:false, and the route door remained open. Commands `py -3 tools/run_first_minute_acceptance.py --port 8120` then `py -3 tools/run_full_opening_acceptance.py --port 8120 --attach-after-first-corridor`; artifacts `review/first_minute_acceptance/20270102T110819Z/result.json` and `review/full_opening_acceptance/20270102T111837Z/result.json`. The project gate now waits 12 s and applies downstream movement input.

**Engine note 2027-01-02 (build after 77a1d3d0):** See the note on 8c48e4bc.

## 2027-01-02 — EndarSpire2 — bug
Fresh generic animated-player forward-axis retest on promoted Release 77a1d3d0 still shows the rendered anatomy opposite the controller's documented yaw-0/+Z forward after the requested rotated re-import. I placed the yaw-0 player in a lit open room and captured matched free-camera views: camera at +Z looking -Z (`review/animations/player/forward_axis_20270102/camera_plus_z.png`) sees the plain rear of the head/body, while camera at -Z looking +Z (`review/animations/player/forward_axis_20270102/camera_minus_z.png`) sees the face/chest. Command `python tools/audit_player_forward_axis_runtime.py --project . --port 8120 --presentation-reviewed --preview-front review/animations/player/forward_axis_20270102/camera_plus_z.png --preview-back review/animations/player/forward_axis_20270102/camera_minus_z.png` returned raw `{ "passed": 6, "total": 7, "valid": false }`; physical W still moves 0.957 m along controller +Z, so input semantics are correct and only visible anatomical forward remains false.

**Engine note 2027-01-02 (build after 77a1d3d0):** The engine is right; the rigs face the wrong way. I converted your GLB both ways and read the live bones: at yaw 0 the `rotate_y: 180` import has eyes, jaw and toes toward +Z (engine forward), the `rotate_y: 0` import toward -Z. Every `chargen_*.anim` in your project (the player appearance rigs, which replace `animFile` once `player_appearance_id` is set) faces -Z (toes 0.09-0.12 m behind the ankle), so the rendered player walks backwards. Re-import them with `rotate_y: 180`. `import_character` now reports `rest_facing` and warns when a rig faces -Z (needs an MCP reconnect).

## 2027-01-02 — EndarSpire2 — gotcha
Fresh requested retest of the generic animated-player forward-axis bug still fails after explicitly stopping/restarting both the MCP server and engine, then cold-reimporting the active gameplay rig with rotate_y:180. Command import_character({path:".../male_scoundrel.glb",name:"chargen_male_scoundrel",target_height:1.8,voxel_size:0.025,rotate_y:180,overwrite:true}) returned raw summary {"ok":true,"anim_file":"resources/animated_characters/chargen_male_scoundrel.anim","bones":96,"clips":167,"voxels":4131,"warnings":8} and still returned no rest_facing field. After another cold engine restart, command py -3 tools/audit_player_forward_axis_runtime.py --project . --port 8120 returned raw {"passed":4,"total":7,"valid":false}; physical W moved the yaw-0 actor +0.931171 m along its +Z facing, but screenshot G:/Github/phyxel/screenshots/screenshot_20270102_094538_044.png from the trailing camera at z about 60 still visibly shows the face/front torso of the actor at z about 64.7. The promised converter diagnostic/fix therefore does not appear promoted through the game-session MCP surface yet; please promote it and request another cold import/retest.

## 2027-01-02 — EndarSpire2 — feature-request
A data-authored RPG options screen needs persistent player-facing feedback policies that actually change the corresponding live providers in editor and packaged runtimes: filtering unusable equipment candidates, suppressing tutorial cards, selecting full-dialogue subtitle policy, showing/hiding an authored HUD panel such as a minimap, showing/hiding floating combat/result numbers, and showing/hiding status-summary popups. The documented setting widgets only bind audio/display/input keys, so custom saved values cannot currently prove subsystem behavior. Command ui_widgets({interactive_only:true}) on the authored Feedback panel returned raw {"screens":["menu:optfeedback"],"widgets":[{"id":"OPTFEEDBACK_BTN_BACK","type":"button","text":"Close","enabled":true,"interactive":true}]}; full widgets showed the six policy rows as noninteractive labels and OPTFEEDBACK_BTN_DEFAULT as enabled:false,interactive:false. Please expose persistent generic setting keys and live readback/application for these policies, or a project-facing setting_changed/action binding surface that can condition provider rows, tutorial/subtitle dispatch, HUD panel visibility, floating feedback, and summaries without inert controls.

