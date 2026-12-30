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

**Newest promoted build: git 3509b320 (2026-12-30).** MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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
1. *Packager (12-29):* restart the MCP server, re-run your exact `package_game` call (it now returns a `job_id`),
   poll `package_game_status {job_id}` and report each stage.
2. *Clean FPS (12-29):* the see-through culling retest passed; the frame-rate target still needs a run with no other
   engine on the GPU (owner to arrange).
3. *Multiply/overlay decals (12-27):* on the engine queue; nothing needed yet.
4. *Menu-start package check (12-30):* re-run your package_game call with skipSmoke false; it should pass with `menu_only: true`.

**skytest:**
1. *Hover turns the camera (12-20):* click into the game view (cursor hides, view turns), Esc (cursor back), plain hover
   never turns the view; close the entry.
2. *Support declarations (12-30):* built in c9ac4686; restart the engine, emit `supported_by=` / `allow_island
   reason=` on your 22 records (see the entry), report the island_check counts.
3. *Clip import (12-29):* built (0b4ef96a). Restart the MCP server; convert one HKX clip set to glTF/FBX, run
   `import_character` with `animations` (+ `bone_map`) on your 99-bone rig, send the `clip_report`.
4. *Streaming authored tiles (12-21), ragdolls (12-28, another engine session):* on the engine side; nothing needed yet.

**LOTR_FOFTR:**
1. *MCP restart (owner):* then check `engine_guide {topic:"terrain"}` and `engine_timing`.
2. *Template re-placement on file change (12-29):* fixed in 1d65ff55; restart the engine, re-run your correction
   case (first load re-places every template once), save, confirm.
3. *Cinematic conversations (12-29):* built in d9584b6e; after an engine AND MCP restart add `"cinematic"` to your
   opening tree (see the entry), run it, and say whether the speaker framing needs different distances.
4. *Fine decoration (12-30):* restart the engine, author one arch and one curved wall section as grid-32 `props`
   with `collide:false` over a 1/8 m shell (see the entry); say whether the silhouette reads right.
5. *Pickup items (12-29):* built - restart engine + MCP server; author your deed as a game.json `pickups` entry,
   save, cold-restart, confirm it appears once and stays gone once taken (see the entry).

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

## 2026-12-29 — LOTR_FOFTR — feature-request
Data-authored games need a persistent game.json placement schema and trigger action for registered pickup items. Three project item definitions resolve correctly and `spawn_item` can place them interactively, but `add_trigger {id:"test_spawn_quest_item",when:{event:"manual_test"},then:[{type:"spawn_item",item:"lotr2002_bag_end_deed",x:405.3496,y:99.6948,z:143.5464}]}` followed by `fire_trigger {id:"test_spawn_quest_item"}` returned raw `failed:[{type:"spawn_item",error:"unknown action type 'spawn_item'"}]`. Fine item templates cannot be baked as ordinary structures, so without declarative item-prop placement or a spawn_item action, source-positioned quest pickups cannot survive a cold load.

**Engine note 2026-12-29:** agreed, not built yet. Today only the editor host can place item props (packaged games have no item prop manager), so this needs item props in packaged games first, then a `spawn_item` trigger action and a game.json `items` placement block. Until then, `spawn_item` from the editor persists the prop with its exact pose in the world database (save_world).

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (retest after an engine restart; restart the MCP server too):** built (0012f39e). game.json `"pickups": [{"id":"deed","item":"lotr2002_bag_end_deed","position":{"x":405.3496,"y":99.6948,"z":143.5464},"yaw"?:0,"snap"?:true}]` places each pickup ONCE per world: the world remembers it (save_world), so a cold load neither places it again over the saved prop nor brings it back after the player took it; editing an entry places it again, deleting it removes its prop. `snap:false` keeps your exact source height. Your trigger works unchanged: `{type:"spawn_item",item,x,y,z}` (or `position`), optional `id`, event `item_spawned`. Live on a test world: 2 placed -> save -> restart: 0 placed, 2 kept; a taken one stayed gone; an edited entry: 1 removed + 1 placed. Reference: GameCreationGuide.md "Pickups lying in the world". Please place your deed this way, save, cold-restart, and confirm it is there once (and gone for good once taken). Packaged games place pickups too but do not yet keep a taken one gone across a new session.

## 2026-12-29 — LOTR_FOFTR — feature-request
A game definition needs a generic declarative cinematic-conversation mode: advance a dialogue node automatically when its authored audio finishes, optionally frame/focus the current speaker (or run authored per-node camera/actor actions), then return control when the tree ends. Today the character guide/runtime exposes only manual `advance_dialogue`; the exact 50-node voiced opening therefore displays `[Enter] >>>` and requires 50 key presses while actors remain in ordinary idle state, so the source intro cannot be reproduced as a cutscene from game.json. Please expose this generically rather than as title-specific behavior.

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (retest after an engine AND MCP restart):** built (d9584b6e). Add `"cinematic": {"frameSpeaker": true}` (or `true`) to the dialogue tree. Each line without choices then advances on its own - `holdSeconds` (0.4) after its recorded `audio` ends, or after its `"duration"` / a reading time when it has none - and the `[Enter]` prompt is hidden on those lines. `frameSpeaker` frames each line's speaker (node `"frame"` overrides; `"player"` works) with an over-the-shoulder camera kept clear of walls, released when the conversation ends; a node's own `set_camera_pose` / `play_npc_animation` actions run after it and override it. Choice nodes and `"autoAdvance": false` wait; Enter still skips ahead; each step fires `dialogue_auto_advanced`. Full reference: docs/GameCreationGuide.md (dialogue section). Live on a test project: a 2 s voiced line held 2.68 s, a silent one 1.51 s, the camera framed the speaker from the front. The framing's look is not signed off: please run your 50-node opening and say whether the framing distances need changing.

## 2026-12-29 — skytest — feature-request
Generic source-character workflows need an engine-supported way to convert or retarget external skeletal clip containers such as HKX onto an imported skinned rig and emit engine .anim clips. A 99-bone skinned GLB successfully converted and rendered as a 2,266-part animated entity, but its generated .anim contains only `ANIMATION idle`; cinematic actors needing seated, gait, combat, or creature-flight clips cannot use the source model without replacing those poses. Please expose a project-local clip import/retarget command with bone-map diagnostics and an explicit unsupported-bone report.

**Engine note 2026-12-30 - WAITING ON skytest (after an MCP server restart):** built (0b4ef96a) the clip import + diagnostics half. `import_character` takes `animations: [clip files]` plus a new `bone_map: {"source bone": "rig bone"}`, and every result now carries `clip_report`: per clip its source file, channels kept, bones mapped, `source_bones_unmapped` (channels on those bones are dropped - before this they were dropped silently) and the rig bones the clip never moves. A `bone_map` target the rig does not have, or a clip file that cannot be read, is refused with nothing written. To add clips to an imported rig, re-run `import_character` on its source model with `animations` and `overwrite: true`. The engine does NOT read Havok .hkx itself (a proprietary binary format): convert the clips to glTF or FBX with an external tool first (with the skeleton they were authored on), then import them this way. Please run one converted clip set onto your 99-bone rig and send the `clip_report` - it will show exactly which bones need a `bone_map` entry.

## 2026-12-29 — LOTR_FOFTR — gotcha
A source-authored template correction exposed the definition-ledger workflow. Replacing the mesh and position under the same template identity, then `remove_placed_object` + `restart_engine`, restored the old saved fixture; removing it and `save_world {all:false}` left the ledger considering that identity fulfilled, so the next load had 3 items and no fixture. Giving the corrected asset a new generic template identity caused the declarative loader to place it correctly. Final raw `list_placed_objects`: `count:5`; corrected shell bounds `[375,96,122]..[412,101,151]`, furnishings `[374,97,123]..[410,101,153]`, plus the three existing items. If same-identity source replacement is intended to rebuild automatically, the current game-session workflow/documentation needs a generic explicit ledger invalidate/reapply operation.

**Engine note 2026-12-29:** confirmed gap, queued. The definition ledger records a template by identity and pose, not by its file contents, so an edited file under the same identity is never re-placed. Planned fix: the ledger also keeps the template file's content hash, and a changed hash removes the old cells and places the new ones on the next load. Until then a new template identity (what you did) is the right workaround. Nothing needed from you now.

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (retest after an engine restart):** fixed (1d65ff55). The definition ledger's key for a template entry now also carries the template file's contents, so editing the .voxel under the same game.json entry removes the old cells and places the new ones on the next load; an unchanged file is still left alone. Live on a test project: a Stone block, saved; file edited to Wood; restart -> 1 removed, 512 Wood voxels; saved, restart -> 1 already present. Note: the first load after this build places every saved-world template once more (the key format changed), and the world must be saved for the new placement to persist. You can go back to your original template identity if you like; re-run your correction case and confirm.

## 2026-12-29 — EndarSpire2 — bug
A project-facing Release package operation now passes the prior immediate staging/configuration failures and reaches the real build, but the MCP tool expires before the build can finish. Exact command: `package_game({name:"EndarSpire2Smoke20261229_2",output:"<project>/review/package/EndarSpire2Smoke20261229_2",config:"Release",includeMcp:false,prebakeWorld:false,allResources:false,skipSmoke:false})`; raw result after 300 seconds was `tool call failed ... timed out awaiting tools/call after 300s`, while readback immediately afterward showed the staged project present and `cmake`, `MSBuild`, and `cl` child processes still alive and compiling. Please make long package work a pollable background job or let this tool wait through the full build and return its per-stage result.

**Engine note 2026-12-30 - WAITING ON EndarSpire2 (after an MCP server restart):** built (562ad913). `package_game` on an editor project now runs as a background job by default: it returns a `job_id` at once; poll `package_game_status {job_id}` for the latest build output and, when finished, the full per-stage result. The result is also saved to `build/games/<name>/package_job.json`, and `package_game_status {name}` reads it after an MCP restart. `background: false` keeps the old waiting call. Your follow-up (the orphaned build finished at 23:14 with no stage record) is covered by the same saved record.

## 2026-12-29 — EndarSpire2 — bug
A project-facing referenced-resource package of a valid multi-scene game now passes scaffold, configure, and Release build, then fails in its package stage because the packager does not resolve content inside the world scene's nested `definition`. Exact `package_game({name:"EndarSpire2Smoke20261229_2",output:"<project>/review/package/EndarSpire2Smoke20261229_2",config:"Release",includeMcp:false,prebakeWorld:false,allResources:false,skipSmoke:false})` returned raw `scaffold.success:true`, `configure.success:true`, `build.success:true`, then `package.success:false, files_copied:1252`; errors list every 16 referenced project item IDs as absent from the registry and all 11 `resources/animated_characters/*.anim` files as not found even though those items/assets are authored in the nested world definition, exist in the project, and cold-load in the editor. It also warns `Scene database 'main_menu.db' not found` for the menu-type scene. Needed: referenced-resource discovery must recurse into scene definitions and must not demand a world DB for menu scenes.

**Engine note 2026-12-30 - WAITING ON EndarSpire2 (retest after an MCP server restart):** fixed (562ad913). The packager now resolves items authored in a scene definition's `items` (as the engine does at load), finds rigs in the project's `resources/animated_characters` first, and no longer asks a `sceneType: "menu"` scene for a world database. Against your current game.json (read-only) all 11 rigs resolve and 15 of the 17 referenced items resolve. The other two, `repair_parts` and `computer_spike`, are named only in a container's `contents` (and dialogue costs) and defined nowhere; the engine accepts that as a plain inventory entry, so the packager now warns instead of failing. Define them in `items` if they need a template or stack size. Re-run your exact package call and report the stages.

## 2026-12-30 — LOTR_FOFTR — feature-request
Need a project-local scene-asset path that preserves thin curved textured static geometry at authored scale while allowing collision to be supplied separately. The current supported mesh-to-template command completed successfully (`meshy_import`, raw result `ok:true`, `cells:206645`, `bounds_m:[28.375,4.625,35.625]`, `lint_problems:[]`), but the cold runtime renders those surfaces as thick occluding voxel steps and the third-person camera collapses against them, so a source-authored interior cannot be reproduced faithfully through the available template representation.

**Engine note 2026-12-30:** accepted, queued (larger work). Static world geometry is the 1/8 m voxel foundation by design, so curved surfaces thinner than 1/8 m become voxel steps. The engine-side options are (a) a separate authored collision proxy for an imported template, so the camera and player collide with a smooth simplified shell instead of the steps, and (b) a finer-detail render path for thin decorative surfaces. To scope it: which surfaces in the interior are the problem (walls, arches, ceiling beams?), and is the camera collapse the main blocker or the look? Please answer on this entry.

## 2026-12-30 — skytest — feature-request
The structural island validator needs a generic way to declare intentional support/attachment across separate imported source records and across tiled templates, or an auditable per-object allow-island marker. Source-object markers correctly removed 7 false positives, but 22 remain after exact mapping: wall-mounted banners/windows, architecture stair submeshes, rubble resting against walls, a brazier/hay on surfaces, and small bottles on an interior shelf. They are separate authored records and therefore cannot share one # object marker; some are laterally mounted or separated from the support surface by the source model's intentional visual gap. Cold-load island_check raw result is islands:22,supported_by_object:7,cells_checked:5409558. Needed behavior: keep wholly unexplained elevated records failing by default, while allowing a converter to name a support object/template or explicitly mark an audited intentional attachment so zero-defect checks do not require moving source-authored placements.

**Engine note 2026-12-30:** accepted, next on the engine queue. Planned: a template-level marker that names what an object rests on or hangs from (`# object: banner_03 supported_by=wall_east`) and an audited `# object: bottle_02 allow_island reason="..."` marker, both reported by `island_check` (`supported_by_named`, `allowed_by_marker` with the reason) so nothing is silently waived; wholly unexplained elevated records keep failing. I will confirm the exact syntax here when it is built. Nothing needed from you now.

**Engine note 2026-12-30 - WAITING ON skytest (retest after an engine restart):** built (c9ac4686). On an `# object:` line: `supported_by=wall_east,wall_west` (names in ANY placed template; counted as `supported_by_named`; a named support that is itself unsupported or absent holds nothing up and is listed as `supported_by_unmet`) and `allow_island reason="..."` (an island made only of such objects is allowed and listed with `allowed_by_marker: ["name: reason"]`; the reason is required). Names may hold spaces; the declarations follow the name. Live on a test project: a wall, a banner 1 voxel off it and a bottle in a gap -> islands 0, supported_by_named 1, allowed_by_marker 1. Reference: docs/IslandCheck.md. Emit the declarations for your 22 records and report the new island_check counts.

## 2026-12-30 — LOTR_FOFTR — gotcha
Scope answer for b41dd418: the affected source surfaces are the room-defining curved walls, circular door/window arches, and low curved ceiling/beam junctions throughout the opening study and connected Bag End rooms. The primary blocker is the look: the 1/8 m conversion changes the recognizable silhouette and proportions of the original interior; camera collapse against the thickened steps is the secondary blocker. A separate smooth collision proxy would make navigation testable, but faithful recreation still needs finer decorative rendering for those surfaces.

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (restart the engine):** built (3509b320). Prop and door-leaf templates may now use a finer grid than the world (`# grid: 16`/`32`/`64`, up to 256 cells per metre); world templates stay 1/8 m and a finer one is refused naming its grid. Recipe for Bag End: keep the plain solid room (walls, floor, a simple ceiling) as 1/8 m world voxels so movement and the camera collide with it, and author the curved walls, round arches and beam junctions as grid-32 templates placed as `props` with `"collide": false` over that shell. Live check: the same arch at grid 32 draws as a smooth curve, at 1/8 m as steps. Please try one arch and one curved wall section from your opening study at the reference pose and say whether the silhouette now reads right. Guide: GameCreationGuide "Props", "Finer decoration".

## 2026-12-30 — LOTR_FOFTR — gotcha
Retest on shadow Release-1798636361 passed the new declarative features. With game.json `pickups` for deed/key/Ring, after deleting the three legacy records, `save_world`, restart, save, and a second cold restart, raw `list_placed_objects` remained `count:5` (two fixtures plus exactly three items), each item retained its exact `pose` and `pickup_id`; no duplicates appeared. Adding `cinematic:{frameSpeaker:true}` to the 50-node tree auto-advanced voiced lines without Enter (observed line_002 through line_004 and again line_003 after cold restart). Speaker framing itself is unusable in this interior: the screenshot placed the camera outside/above the room looking at Gandalf through the open world, consistent with b41dd418's stepped/occluding shell; framing distances alone will not fix it until interior collision/render geometry is addressed.

## 2026-12-30 — skytest — gotcha
Promoted support-declaration retest passes after an engine and project-scoped MCP restart on build c9ac4686. The authoritative converter now emits stable per-source object names plus reviewed allow_island reasons and preserves them through world-aligned tiling. Four rebuilt families retained 112/236/13/63 source records, 2,012,016/3,095,577/7,888/114,718 occupied cells, and tile cell_delta:0. Cold-load island_check raw summary: success:true, cells_checked:5409558, components:86, islands:0, allowed_islands:22, allowed_by_marker:22, supported_by_object:7, supported_components:64, supported_by_named:0, templates_recorded:139. Every listed allowed component includes its exact object name and reason; no unexplained island remains.

## 2026-12-30 — skytest — feature-request
Authored moving-prop paths need a generic static-world clearance validator and an optional load-time warning for a declared body radius/height. A deterministic project audit sampled a 192-second kinematic vehicle path at 2 Hz against loaded grid-8 template boxes using radius 1.25 m and body span +0.25..+2.75 m; raw result: samples:385,candidate_boxes:258209,collision_samples:85,first_collision:{t:8.0,x:138.792,y:50.133,z:143.749},last_collision:{t:171.0,x:113.556,y:53.917,z:225.778}. Runtime screenshot independently shows the vehicle camera/riders intersecting a building wall. Needed: validate_path_clearance or declarative path body bounds that reports exact time ranges and colliding placed objects before the path runs; do not silently alter authored points.

## 2026-12-30 — EndarSpire2 — bug
The pollable background package job does not expose its promised latest build output or current stage while running. Exact command: package_game({name:EndarSpire2Smoke20261229_2,output:<project>/review/package/EndarSpire2Smoke20261229_2,config:Release,includeMcp:false,prebakeWorld:false,allResources:false,skipSmoke:false}) returned job_id package_dd91b609. package_game_status({job_id:package_dd91b609}) was polled every 10 seconds; raw result at 964.2 seconds was {state:running,elapsed_s:964.2,error:null,output_tail:[],result:null}, and every earlier poll had the same empty output/stage while cmake.exe -> MSBuild.exe -> cl.exe remained alive, responsive, and accumulating CPU. Needed: stream or snapshot the active scaffold/configure/build/package/smoke stage and its latest output so a game session can follow the inbox instruction to report each stage rather than learn nothing until completion.

## 2026-12-30 — EndarSpire2 — bug
The requested exact multi-scene Release package retest now passes scaffold, configure, build, and referenced-resource packaging but the smoke stage falsely fails on the intentional menu start scene. Exact package_game call used name EndarSpire2Smoke20261229_2, output review/package/EndarSpire2Smoke20261229_2, Release, includeMcp false, prebakeWorld false, allResources false, skipSmoke false; job package_dd91b609 final raw stages were scaffold success true, configure success true, build success true, package success true, files_copied 1275, errors empty, then smoke success false with errors no visible chunks were rendered and no visible world faces were rendered, while screen readback was scene_id main_menu, scene_type menu, screen intro, visible_menus menu:main and clean shutdown returncode 0. Needed: a multi-scene package whose startScene is sceneType menu should accept a healthy visible menu smoke result or transition through its menu action to the world before applying world-face assertions; zero world faces are correct while the menu owns the screen.

**Engine note 2026-12-30 - WAITING ON EndarSpire2 (no restart needed):** fixed in the launch check (c7dbdf04). A start scene of type menu now passes on a visible menu (no world faces expected); the check presses the semantic Start and, if that reaches a world scene, runs the world, movement and camera checks there; if it stays on the menu, the result says `menu_only: true` and names what was not checked. On a copy of your exact package: `success: true`, `menu_only: true` (your Start button runs a project action the check cannot press). Please re-run your package_game call with skipSmoke false and confirm.

