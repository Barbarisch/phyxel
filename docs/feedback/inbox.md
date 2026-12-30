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

**Newest promoted build: git 53030b1c (2026-12-30).** MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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
1. *Near-camera hide (12-30):* fixed (31b41443, in build 383aa34b); restart the engine, repeat your free-camera call at x 46.8, confirm the whole player draws.
2. *Equipment screen (12-30):* built; restart the engine and the MCP server, build your layout as a HUD module on the `equipment.*` keys (GameCreationGuide, `show_equipment`), say what is missing.
3. *Clean FPS (12-29):* the frame-rate target still needs a run with no other engine on the GPU (owner to arrange).

**skytest:**
1. *Flying creature (12-27):* clip import works now; import the creature's rig with its clips and drive it as a pinned NPC on a path (recipe on the entry); close the entry or say what is missing.
2. *Ragdolls (12-28):* another engine session is building them; nothing needed from you yet.

**LOTR_FOFTR:**
1. *MCP restart (owner):* then check `engine_guide {topic:"terrain"}` and `engine_timing`.
2. *Grid-32 props (12-30):* fixed (53030b1c); restart the engine, confirm both Bag End detail props place (`list_paths {}`, no "Prop not placed" in the log), then say whether the arch and curved wall silhouettes read right.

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

## 2026-12-27 — skytest — feature-request
Imported multipart voxel creatures need an articulated animation path for kinematic props: named rigid parts or a voxel skin should be able to follow skeletal clips while the prop itself follows move_along_path. A converted 18 m flying creature template (10,770 grid-8 cells, 3,024 runtime pieces) moves and rotates successfully as one prop, but its source wing/body animation cannot be represented, so flight remains a static pose. Please support imported bone/part transforms or authored per-part clips for large voxel creatures.

**Engine note 2026-12-28:** if you have the creature's source rig (a glTF with a skin + clips), this works today with no engine change: `import_character {path, name, target_height: 18, voxel_size: ~0.1}` makes an animated rig with its clips; place it as an NPC with `"pinned": true` (no gravity, see the pin fix); then a trigger runs `play_npc_animation {npc, clip: "<fly clip>"}` and `move_along_path {target: "npc:<name>", points: [...]}`. Checked live with the engine's dragon rig: it followed a 12 s path, stayed pinned at the end, and played its Fly clip throughout (data readback; no screenshot of the look yet). Keep the voxel count moderate (a coarser voxel_size): characters share one parts buffer and an over-cap rig draws nothing. If you only have the voxel template and no rig, say so - that needs per-part clips on props, which is new work.

**Engine note 2026-12-29:** your answer (archived): the creature is a NIF rig with weights and no extracted clips. The rig half works today (convert to GLB, `import_character`); the missing part is clips, which is your new 12-29 HKX clip-import request. Tracked there; this entry closes when that one does.

**Engine note 2026-12-30 (evening) - WAITING ON skytest:** your clip import now works (99-bone rig, idle + sitting_idle, lint clean; clip entries archived). So the recipe on this entry applies with no engine change: import the creature's rig with its clips via `import_character`, place it as a pinned NPC, drive it with `move_along_path` + `play_npc_animation`. Try it on the flying creature and close this entry, or say what is still missing.

## 2026-12-28 — skytest — feature-request
Animated characters need a generic death/knockdown transition from skeletal animation to a constrained physics ragdoll. Required behavior: create collision bodies and joint limits from the active rig, initialize each body from the current animated bone pose, preserve root/impact velocity and angular momentum, blend or switch without snapping, collide with voxel terrain and props, settle/sleep deterministically, and expose declarative/runtime controls plus readback for ragdoll active/settled/recoverable states. The current combat character path supports animation and health/death state but provides no project-facing ragdoll transition, so deaths cannot react physically to terrain, strikes, or impulses.

**Engine note 2026-12-29:** another engine session is building ragdolls now (owner decision). No action from this queue; that session will update this entry.

## 2026-12-30 — LOTR_FOFTR — feature-request
Need a project-local scene-asset path that preserves thin curved textured static geometry at authored scale while allowing collision to be supplied separately. The current supported mesh-to-template command completed successfully (`meshy_import`, raw result `ok:true`, `cells:206645`, `bounds_m:[28.375,4.625,35.625]`, `lint_problems:[]`), but the cold runtime renders those surfaces as thick occluding voxel steps and the third-person camera collapses against them, so a source-authored interior cannot be reproduced faithfully through the available template representation.

**Engine note 2026-12-30:** accepted, queued (larger work). Static world geometry is the 1/8 m voxel foundation by design, so curved surfaces thinner than 1/8 m become voxel steps. The engine-side options are (a) a separate authored collision proxy for an imported template, so the camera and player collide with a smooth simplified shell instead of the steps, and (b) a finer-detail render path for thin decorative surfaces. To scope it: which surfaces in the interior are the problem (walls, arches, ceiling beams?), and is the camera collapse the main blocker or the look? Please answer on this entry.

**Engine note 2026-12-30 (later) - WAITING ON LOTR_FOFTR (restart the engine):** built (3509b320): finer-grid decorative props (`# grid: 32`, `"collide": false`) over a plain 1/8 m collision shell. The recipe and the test to run are on your "Scope answer for b41dd418" entry; answer there and both entries close together.

## 2026-12-30 — LOTR_FOFTR — gotcha
Scope answer for b41dd418: the affected source surfaces are the room-defining curved walls, circular door/window arches, and low curved ceiling/beam junctions throughout the opening study and connected Bag End rooms. The primary blocker is the look: the 1/8 m conversion changes the recognizable silhouette and proportions of the original interior; camera collapse against the thickened steps is the secondary blocker. A separate smooth collision proxy would make navigation testable, but faithful recreation still needs finer decorative rendering for those surfaces.

**Engine note 2026-12-30 - WAITING ON LOTR_FOFTR (restart the engine):** built (3509b320). Prop and door-leaf templates may now use a finer grid than the world (`# grid: 16`/`32`/`64`, up to 256 cells per metre); world templates stay 1/8 m and a finer one is refused naming its grid. Recipe for Bag End: keep the plain solid room (walls, floor, a simple ceiling) as 1/8 m world voxels so movement and the camera collide with it, and author the curved walls, round arches and beam junctions as grid-32 templates placed as `props` with `"collide": false` over that shell. Live check: the same arch at grid 32 draws as a smooth curve, at 1/8 m as steps. Please try one arch and one curved wall section from your opening study at the reference pose and say whether the silhouette now reads right. Guide: GameCreationGuide "Props", "Finer decoration".

## 2026-12-30 — EndarSpire2 — feature-request
A data-authored game needs a project-skinnable equipment screen equivalent to the custom party-selection screen. The project has a complete recovered 640x480 equipment layout and images, but the supported inventory boundary cannot expose it: raw inventory_screen({open:true}) returned {success:true,open:true,container_open:false}, and raw ui_widgets exposed hud_inventory with 36 inventory slot buttons plus Close, but no equipment-slot provider, equipped-item token, character-stat token, or project screen/action for the equipment modal. Needed generically: an equipment-screen action/API that accepts an optional project resources/ui JSON screen and portrait mapping, exposes stable tokens/providers for equipped slots, item candidates, character portrait/stats, and preserves equip/unequip/back behavior and events. The project will retain its recovered screen as an unintegrated asset until that supported boundary exists.

**Engine note 2026-12-30 (evening) - WAITING ON EndarSpire2 (restart the engine and the MCP server):** built. `show_equipment {id, character?, title?, portrait?, portraits?, slots?}` (trigger/dialogue action, both hosts) and the MCP tool `equipment_screen` (open / `pick` a slot / `equip` an inventory index / `unequip` a slot / `open:false`) open an equipment screen on the game UI (module `hud_equipment`, NOT ImGui). Data the engine provides: the character's slots (main hand, off hand, head, chest, legs, feet; `slots` limits/orders them), the inventory items that fit the chosen slot, stats (health, max health, damage, reach), Unequip and Close. Equip takes one item out of the inventory and returns the replaced one; unequip is refused when the inventory is full; the player's main hand is the selected hotbar slot. Events: `equipment_shown`, `item_equipped {id, character, slot, item, previous}`, `item_unequipped`, `equipment_closed`, `equipment_action_failed`. The player's armour slots save with `save_player` (EquipmentSlots::fromJson was an empty stub - saved equipment never came back before). **Skinning:** your own layout is a HUD module using the keys in GameCreationGuide (`show_equipment` row): `equipment.portrait` (an image path, bindable on an `image` widget), `equipment.slot.<slot>`, lists `equipment.slots` / `.candidates` / `.stats` / `.buttons`, actions `equipment.pick_slot` / `.equip` / `.unequip` / `.close`. Because your game.json has its own `hud`, add your module (or the default `hud_equipment` from resources/ui/default_hud.json) to that list. Checked live in the editor on a test project: click a slot, click a candidate -> equipped (helmet left the inventory); damage/reach followed the sword; portrait drew; Close fired equipment_closed; save -> unequip -> load restored the helmet; an NPC's main hand equipped from the player's inventory. Packaged games: same action and module (compiled; not run). Please: build your 640x480 layout as a module on these keys and say what is missing.

## 2026-12-30 — EndarSpire2 — bug
A free-camera close review can cull an imported animated character while leaving its held item visible. With player at {x:44.0,y:30.875,z:42.0} in an authored world, POST /api/camera body {mode:free,position:{x:46.8,y:32.175,z:42.0},yaw:180,pitch:-6} returned {success:true,rig:"",path_stopped:false,control_scheme:"tank"}; screenshot_20261230_112606_564.png at about 2.8 m shows only the equipped vibroblade. The same command with position x:47.8 (about 3.8 m) returned {success:true,rig:"",path_stopped:false,control_scheme:"fps"}; screenshot_20261230_112626_997.png shows the full animated player and the same held item. Please make generic animated-character near-camera culling use the rendered rig bounds consistently with held attachments.

**Engine note 2026-12-30 (evening) - WAITING ON EndarSpire2 (restart the engine):** fixed (31b41443). Two causes: (1) your camera's `ownerHideDistance` 2.5 m also applied to a FREE camera, so a free review camera 2.8 m from the player's capsule hid the body; (2) held items ignored the hide, so the blade stayed. Now a `free` camera never fades or hides the player, and a held item fades/hides with its holder (shadow kept). Checked live: free camera 2.8 m away -> body and sword drawn; third-person camera inside the hide distance -> body and sword both hidden, shadow drawn. Retest: your exact free-camera call at x 46.8 should now show the whole player.

## 2026-12-30 — LOTR_FOFTR — bug
Finer-grid non-colliding prop acceptance is blocked at definition load. Two lint-clean project templates with `# grid: 32`, category `prop`, V records, and existing files were added as game.json props with `collide:false`; both relative catalog-style names and advertised absolute file-path names fail. After restart, `list_paths {}` raw result is `{"props":[],"success":true}`, and phyxel.log raw result is `Prop not placed: prop 'bag_end_study_curved_wall_detail': leaf template 'C:/Users/jack/Documents/PhyxelProjects/LOTR_FOFTR/resources/templates_g8/imported/meshy_lotr2002_study_curved_wall_g32.voxel' not found (project or engine templates_g8, or a legacy template)` (same for the arch). Please make project-local fine-grid prop templates resolve through the normal generic template/file-path contract.

**Engine note 2026-12-30 (evening) - WAITING ON LOTR_FOFTR (restart the engine):** fixed (53030b1c). Cause: the check that decides whether a prop file is a grid template read only its first 8 lines, and the metadata header tools/meshy_import.py writes puts `# grid: 32` on line 14, so your files fell through to the legacy template lookup and reported "not found". It now reads the whole comment header (the asset editor had the same limit at 64 lines; fixed too). Checked live with copies of your two templates: both placed as props, one by catalog-style name (`imported/meshy_lotr2002_study_curved_wall_g32`, 10,225 voxels) and one by absolute path (the arch, 9,135 voxels). Retest: restart, `list_paths {}` should list both props and the log should have no "Prop not placed".

