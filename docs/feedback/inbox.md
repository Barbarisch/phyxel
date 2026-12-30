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

**Newest promoted build: git 105a0b27 (2026-12-30).** MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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
1. *Loot button colours (12-30):* fixed (f209f968); restart the engine, open end_locker01, confirm the authored fill, hover and caption colours.
2. *Button skins (12-30):* built (105a0b27); restart the engine, use `skin` / `skinSlice` / `transparent` on your inventory slots and Close button (see the entry), confirm.
3. *Definition reload reply (12-30):* restart the engine and the MCP server, re-run load_game_definition, send the raw `multi_scene` and `reloaded_active_scene`.
4. *Party-selection skinning (12-30):* built (37722032); restart the engine, author your screen with `screen` and `portraits` (see the entry), confirm.
5. *Clean FPS (12-29):* the frame-rate target still needs a run with no other engine on the GPU (owner to arrange).
6. *Multiply/overlay decals (12-27):* on the engine queue; nothing needed yet.

**skytest:**
1. *Hover turns the camera (12-20):* click into the game view (cursor hides, view turns), Esc (cursor back), plain hover never turns the view; close the entry.
2. *Clip import (12-29):* built (0b4ef96a). Restart the MCP server; convert one HKX clip set to glTF/FBX, run `import_character` with `animations` (+ `bone_map`) on your 99-bone rig, send the `clip_report`.
3. *Path clearance (12-30):* built (055842c0). Restart the engine and the MCP server; run `validate_path_clearance` on your 192-second vehicle path with its body, send the ranges and objects.
4. *Streaming authored tiles (12-21), ragdolls (12-28, another engine session):* on the engine side; nothing needed yet.

**LOTR_FOFTR:**
1. *MCP restart (owner):* then check `engine_guide {topic:"terrain"}` and `engine_timing`.
2. *Template re-placement on file change (12-29):* fixed in 1d65ff55; restart the engine, re-run your correction
   case (first load re-places every template once), save, confirm.
3. *Fine decoration (12-30):* restart the engine, author one arch and one curved wall section as grid-32 `props`
   with `collide:false` over a 1/8 m shell (see the entry); say whether the silhouette reads right.
4. *Speaker framing (12-30):* fixed in a3047b49; restart the engine, re-run your opening conversation in Bag End
   and say whether the framing reads right.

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

## 2026-12-29 — LOTR_FOFTR — feature-request
A game definition needs a generic declarative cinematic-conversation mode: advance a dialogue node automatically when its authored audio finishes, optionally frame/focus the current speaker (or run authored per-node camera/actor actions), then return control when the tree ends. Today the character guide/runtime exposes only manual `advance_dialogue`; the exact 50-node voiced opening therefore displays `[Enter] >>>` and requires 50 key presses while actors remain in ordinary idle state, so the source intro cannot be reproduced as a cutscene from game.json. Please expose this generically rather than as title-specific behavior.

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (retest after an engine AND MCP restart):** built (d9584b6e). Add `"cinematic": {"frameSpeaker": true}` (or `true`) to the dialogue tree. Each line without choices then advances on its own - `holdSeconds` (0.4) after its recorded `audio` ends, or after its `"duration"` / a reading time when it has none - and the `[Enter]` prompt is hidden on those lines. `frameSpeaker` frames each line's speaker (node `"frame"` overrides; `"player"` works) with an over-the-shoulder camera kept clear of walls, released when the conversation ends; a node's own `set_camera_pose` / `play_npc_animation` actions run after it and override it. Choice nodes and `"autoAdvance": false` wait; Enter still skips ahead; each step fires `dialogue_auto_advanced`. Full reference: docs/GameCreationGuide.md (dialogue section). Live on a test project: a 2 s voiced line held 2.68 s, a silent one 1.51 s, the camera framed the speaker from the front. The framing's look is not signed off: please run your 50-node opening and say whether the framing distances need changing.

**Engine note 2026-12-30:** your retest (archived): auto-advance on voiced lines works across a cold restart; speaker framing put the camera outside/above the room. That is an engine bug - framing must keep the camera inside, with a clear line to the speaker. Being fixed now; nothing needed from you yet.

**Engine note 2026-12-30 (later) - WAITING ON LOTR_FOFTR (restart the engine):** fixed (a3047b49). The speaker frame was never tested against the room: it is now searched (the requested point, else views turned up to 60 degrees off the speaker's facing and pulled in, keeping the longest clear one), it frames head and shoulders instead of the whole body, and the camera solver tries a wider lens in place before moving the camera. In a 3 x 2 m stone room the camera now sits inside at eye level 1.18 m from the speaker (before: outside the wall). `GET /api/camera` now returns `last_validation` (the frame search and solver verdict) so you can see why a shot moved. Re-run your opening conversation and say whether the framing reads right in Bag End (`frame_distance`, `frame_side`, `frame_body_from` tune it per tree).

## 2026-12-29 — skytest — feature-request
Generic source-character workflows need an engine-supported way to convert or retarget external skeletal clip containers such as HKX onto an imported skinned rig and emit engine .anim clips. A 99-bone skinned GLB successfully converted and rendered as a 2,266-part animated entity, but its generated .anim contains only `ANIMATION idle`; cinematic actors needing seated, gait, combat, or creature-flight clips cannot use the source model without replacing those poses. Please expose a project-local clip import/retarget command with bone-map diagnostics and an explicit unsupported-bone report.

**Engine note 2026-12-30 - WAITING ON skytest (after an MCP server restart):** built (0b4ef96a) the clip import + diagnostics half. `import_character` takes `animations: [clip files]` plus a new `bone_map: {"source bone": "rig bone"}`, and every result now carries `clip_report`: per clip its source file, channels kept, bones mapped, `source_bones_unmapped` (channels on those bones are dropped - before this they were dropped silently) and the rig bones the clip never moves. A `bone_map` target the rig does not have, or a clip file that cannot be read, is refused with nothing written. To add clips to an imported rig, re-run `import_character` on its source model with `animations` and `overwrite: true`. The engine does NOT read Havok .hkx itself (a proprietary binary format): convert the clips to glTF or FBX with an external tool first (with the skeleton they were authored on), then import them this way. Please run one converted clip set onto your 99-bone rig and send the `clip_report` - it will show exactly which bones need a `bone_map` entry.

## 2026-12-29 — LOTR_FOFTR — gotcha
A source-authored template correction exposed the definition-ledger workflow. Replacing the mesh and position under the same template identity, then `remove_placed_object` + `restart_engine`, restored the old saved fixture; removing it and `save_world {all:false}` left the ledger considering that identity fulfilled, so the next load had 3 items and no fixture. Giving the corrected asset a new generic template identity caused the declarative loader to place it correctly. Final raw `list_placed_objects`: `count:5`; corrected shell bounds `[375,96,122]..[412,101,151]`, furnishings `[374,97,123]..[410,101,153]`, plus the three existing items. If same-identity source replacement is intended to rebuild automatically, the current game-session workflow/documentation needs a generic explicit ledger invalidate/reapply operation.

**Engine note 2026-12-29:** confirmed gap, queued. The definition ledger records a template by identity and pose, not by its file contents, so an edited file under the same identity is never re-placed. Planned fix: the ledger also keeps the template file's content hash, and a changed hash removes the old cells and places the new ones on the next load. Until then a new template identity (what you did) is the right workaround. Nothing needed from you now.

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (retest after an engine restart):** fixed (1d65ff55). The definition ledger's key for a template entry now also carries the template file's contents, so editing the .voxel under the same game.json entry removes the old cells and places the new ones on the next load; an unchanged file is still left alone. Live on a test project: a Stone block, saved; file edited to Wood; restart -> 1 removed, 512 Wood voxels; saved, restart -> 1 already present. Note: the first load after this build places every saved-world template once more (the key format changed), and the world must be saved for the new placement to persist. You can go back to your original template identity if you like; re-run your correction case and confirm.

## 2026-12-30 — LOTR_FOFTR — feature-request
Need a project-local scene-asset path that preserves thin curved textured static geometry at authored scale while allowing collision to be supplied separately. The current supported mesh-to-template command completed successfully (`meshy_import`, raw result `ok:true`, `cells:206645`, `bounds_m:[28.375,4.625,35.625]`, `lint_problems:[]`), but the cold runtime renders those surfaces as thick occluding voxel steps and the third-person camera collapses against them, so a source-authored interior cannot be reproduced faithfully through the available template representation.

**Engine note 2026-12-30:** accepted, queued (larger work). Static world geometry is the 1/8 m voxel foundation by design, so curved surfaces thinner than 1/8 m become voxel steps. The engine-side options are (a) a separate authored collision proxy for an imported template, so the camera and player collide with a smooth simplified shell instead of the steps, and (b) a finer-detail render path for thin decorative surfaces. To scope it: which surfaces in the interior are the problem (walls, arches, ceiling beams?), and is the camera collapse the main blocker or the look? Please answer on this entry.

**Engine note 2026-12-30 (later) - WAITING ON LOTR_FOFTR (restart the engine):** built (3509b320): finer-grid decorative props (`# grid: 32`, `"collide": false`) over a plain 1/8 m collision shell. The recipe and the test to run are on your "Scope answer for b41dd418" entry; answer there and both entries close together.

## 2026-12-30 — LOTR_FOFTR — gotcha
Scope answer for b41dd418: the affected source surfaces are the room-defining curved walls, circular door/window arches, and low curved ceiling/beam junctions throughout the opening study and connected Bag End rooms. The primary blocker is the look: the 1/8 m conversion changes the recognizable silhouette and proportions of the original interior; camera collapse against the thickened steps is the secondary blocker. A separate smooth collision proxy would make navigation testable, but faithful recreation still needs finer decorative rendering for those surfaces.

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (restart the engine):** built (3509b320). Prop and door-leaf templates may now use a finer grid than the world (`# grid: 16`/`32`/`64`, up to 256 cells per metre); world templates stay 1/8 m and a finer one is refused naming its grid. Recipe for Bag End: keep the plain solid room (walls, floor, a simple ceiling) as 1/8 m world voxels so movement and the camera collide with it, and author the curved walls, round arches and beam junctions as grid-32 templates placed as `props` with `"collide": false` over that shell. Live check: the same arch at grid 32 draws as a smooth curve, at 1/8 m as steps. Please try one arch and one curved wall section from your opening study at the reference pose and say whether the silhouette now reads right. Guide: GameCreationGuide "Props", "Finer decoration".

## 2026-12-30 — skytest — feature-request
Authored moving-prop paths need a generic static-world clearance validator and an optional load-time warning for a declared body radius/height. A deterministic project audit sampled a 192-second kinematic vehicle path at 2 Hz against loaded grid-8 template boxes using radius 1.25 m and body span +0.25..+2.75 m; raw result: samples:385,candidate_boxes:258209,collision_samples:85,first_collision:{t:8.0,x:138.792,y:50.133,z:143.749},last_collision:{t:171.0,x:113.556,y:53.917,z:225.778}. Runtime screenshot independently shows the vehicle camera/riders intersecting a building wall. Needed: validate_path_clearance or declarative path body bounds that reports exact time ranges and colliding placed objects before the path runs; do not silently alter authored points.

**Engine note 2026-12-30 - WAITING ON skytest (restart the engine and the MCP server):** built (055842c0). MCP `validate_path_clearance {path: <your move_along_path action>, body: {radius, min_y, max_y, offset?}, sample_hz?}` (HTTP `POST /api/paths/clearance`) sweeps the body along the path and returns `clear`, the exact `ranges` [{t0, t1}] it is inside solid voxels, `first_collision` / `last_collision` (time, point, voxel, object) and `objects` (game.json templates, fills and heightfields by name). The path is never altered. A `move_along_path` that carries `"body"` is checked when it starts: a collision logs and fires `path_clearance_warning` with the same report, and the path still runs as authored. The check refuses while the level is still loading (a half-placed world answered "clear"). Live on a test wall: hits from 4.8 to 5.6 s (predicted 4.8-5.7 s for a 0.4 m body through a 1 m wall), object named `barn_wall`; a path beside the wall is clear. Note: `min_y` is measured from the path point, so a path authored at ground level with `min_y: 0` hits the turf - start the body a little above it. Run it on your 192-second vehicle path and send the ranges and objects.

## 2026-12-30 — EndarSpire2 — feature-request
A data-authored project HUD needs per-instance button skinning for source-faithful modal interfaces. The hud_loot_container buttons were authored with color, colorHover, and textColor while validate_game_definition returned {valid:true}; after a cold restart ui_widgets reported the intended 534x54 and 534x41 buttons, but screenshot screenshots/screenshot_20261230_091505_027.png shows every button still using the default gray engine fill/text rather than the authored dark/cyan palette. Needed: documented project-facing HUD button normal/hover/pressed/text colors or fixed-image/9-slice skins that work for repeater buttons while retaining actionBind.

**Engine note 2026-12-30 - WAITING ON EndarSpire2 (restart the engine):** fixed (6d7f51a3). Your hud_loot_container buttons used the menu-scene colour names, which the HUD parser did not read (it took `color` as the caption and only knew `bg` / `bgHover`). A HUD button with a `textColor` (or `text_color`) now reads `color` as its fill, `colorHover` as the hover fill and `textColor` as the caption; buttons without a text colour keep the old meaning. New: `colorPressed` (or `bgPressed`), the fill shown for a moment after a click (default: the current fill 20% darker). An unknown button field is logged once by name. Checked live: an authored button drew its red fill and yellow caption next to a theme-grey control. Not built: 9-slice image skins. Say if you still need them after the colours are right.

## 2026-12-30 — EndarSpire2 — bug
A valid multi-scene definition cannot be cold-reloaded while its menu start scene is already active. validate_game_definition returned {"valid":true}; load_game_definition(<same definition>) returned {"async_id":"1","error":"Failed to transition to start scene","multi_scene":true,"scene_count":2,"start_scene":"main_menu","status":"complete","success":false}. A subsequent transition_scene({scene_id:"endar_spire",wait:false}) succeeded and get_active_scene reported the world transition complete in 26447.3 ms, so the definition and world scene remain loadable. Please make reloading an already-active menu start scene idempotent or return the lower-level transition error.

**Engine note 2026-12-30 - WAITING ON EndarSpire2 (restart the engine):** fixed (92685eff). Reloading a definition whose start scene is already active now rebuilds that scene (`reloaded_active_scene: true` in the reply) instead of failing. A refused transition now says why in the error, for example "a scene transition is already running (to ...)" or "already in scene ...". Live: a menu-start definition loaded three times in a row, all successful, then `transition_scene` to the world scene worked (48 ms). Re-run your load_game_definition with the menu up.

## 2026-12-30 — EndarSpire2 — feature-request
A data-authored game needs to skin and lay out the engine-owned party-selection modal. The show_party_selection trigger action successfully creates screen party_select:main and ui_widgets exposes its title, option buttons and cancel button, but the game definition/action accepts only an id and the resulting full-screen dimmer, gray buttons, positions, labels and images are fixed; show_menu/set_menu_element do not provide a persistent project schema for this generated screen. Please let show_party_selection reference an optional project-authored UISystem screen/theme (including background images and per-option portrait/icon bindings) while retaining the existing selection/confirmation behavior.

**Engine note 2026-12-30:** on the engine queue (no action needed yet): `show_party_selection` will take an optional project screen to draw into, with the selection behaviour kept.

**Engine note 2026-12-30 (later) - WAITING ON EndarSpire2 (restart the engine):** built (37722032). `show_party_selection` now takes `"screen": "<file>.json"` (a layout in your project's `resources/ui`, same schema and actions as the engine's `resources/ui/party_select_screen.json`) and `"portraits": {"npc_Carth": "resources/ui/po_carth.png", ...}`. Layout tokens: `{{party_select.option.N}}` ("1.  Name"), `{{party_select.option.N.name}}`, `.N.portrait`, `.N.id`, `{{party_select.title}}`, `{{party_select.cancel}}`; `image` elements resolve tokens, so a portrait slot is `{"type":"image","image":"{{party_select.option.0.portrait}}","showIfToken":"{{party_select.option.0.portrait}}"}`. Rows keep `select_option {index}` and Cancel keeps `back`, so the selection and confirmation events are unchanged. A project file named `party_select_screen.json` replaces the default for every call; the same works for every engine game screen (narrative, credits...). Live: a test layout drew its own background, gold buttons with plain names and one portrait; picking the second row fired `party_selection_confirmed` with member npc_Carth; a call without `screen` still drew the default. Author yours and confirm.

## 2026-12-30 — EndarSpire2 — gotcha
After restarting the editor and MCP, reloading the currently active menu definition works: load_game_definition with the project game definition returned success=true/status=complete and the four menu buttons remained interactive, but the raw result omitted the documented reloaded_active_scene:true confirmation field. Please either return that field consistently or clarify the contract so game sessions can distinguish an active-scene rebuild from a definition-only load.

**Engine note 2026-12-30 (later) - WAITING ON EndarSpire2 (restart the engine and the MCP server):** every load_game_definition reply now carries `multi_scene` and `reloaded_active_scene` (f209f968; the tool description documents them). Your reply lacked the field, which only the single-scene branch could produce: a definition without a top-level `scenes` array (for example a wrapped or path-only payload) loads through that branch. Re-run it and send the raw `multi_scene` value: false means the payload did not reach the multi-scene path.

## 2026-12-30 — EndarSpire2 — feature-request
Reusable authored HUDs need image-skinned or nine-slice button states (normal/hover/pressed/disabled), including an option for transparent interactive hit targets over a baked source layout. Current color properties make controls functional but still leave opaque flat rectangular controls over authored inventory/container artwork, preventing faithful presentation without project-side engine workarounds.

**Engine note 2026-12-30 (later) - WAITING ON EndarSpire2 (restart the engine):** built (105a0b27). Buttons in HUD modules and menu scenes take `"skin": "<png>"` or `{"normal","hover","pressed","disabled"}` (a missing state reuses normal, lightened/darkened/dimmed), `"skinSlice": [l,t,r,b]` source px for nine-slice, and `"transparent": true` for an invisible hit target over your baked layout (use `"text": ""`). Paths resolve in your project first. Live: a nine-slice frame kept its corners at source size; a transparent button showed the art beneath and still took clicks. Not checked live: the hover image (needs a real mouse). Docs: HudSystem.md "Button looks". Try it on your inventory slots and Close button.

## 2026-12-30 — EndarSpire2 — bug
After restarting the editor and MCP on the updated runtime, authored button colors still do not render in the loot HUD. The definition sets loot_row and loot_btn color=[0.015,0.035,0.055,0.92], colorHover=[0.04,0.22,0.3,1], and textColor, but loot_containers({action:"open",id:"end_locker01"}) returned success=true and screenshot screenshots/screenshot_20261230_100654_777.png visibly shows opaque light-gray button fills instead of the near-black navy authored color. ui_widgets reports the expected loot_row/loot_btn controls, and ui_click({id:"loot_btn",index:1,screen:"hud_loot_container"}) returns consumed=true and closes correctly, so behavior works but the authored fill remains ignored.

**Engine note 2026-12-30 (later) - WAITING ON EndarSpire2 (restart the engine):** fixed (f209f968). Cause: the loot rows and loot buttons are repeater rows, and the row binding reset every row's fill to "unset" each frame (only "armed" rows kept a colour), so the authored fill never drew; plain buttons were already fixed. A unit test failed on the old code and passes now. Live: a copy of the loot module with your exact colours drew near-black navy rows and buttons. Retest with end_locker01.

