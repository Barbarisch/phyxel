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

**Newest promoted build: git 5b4b1a41 (2026-12-30).** New in it: character ragdolls (`"ragdoll": true`, `ragdoll` / `ragdoll_recover` / `set_ragdoll` actions, `ragdoll` tool), import_character `target_length` + `render_budget`, get_render_stats `characters.part_capacity`, launch_engine `mute`. Before that: 53030b1c. MCP-side changes since: 562ad913 (packager; MCP restart). Also new: room culling now covers the see-through pass per cluster. New today: HUD images resolve in the project first; `/api/status` `game_loop` heartbeat and `ready` waits for it; `# object:` lines group a template's pieces for the island check; `package_game` skips dev dot-folders and nested `.git`; paths can be paused / resumed (`path_control`, `pause_path` / `resume_path`) and `orbit_screenshots` pauses running paths. Earlier today: ecology switches, template file-path names, `island_check` / `engine_timing` tools, glTF matrix joints and vertex colours, scene `interiorVisibility`, Vulkan SDK for the packager, inspect_template over 32 m. Restart the engine for engine fixes and the MCP server for new tools.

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
1. *Clean FPS (12-29):* the frame-rate target still needs a run with no other engine on the GPU (owner to arrange).

**skytest:**
1. *Ragdolls (12-28):* built (build 5b4b1a41). Restart engine + MCP server, put `"ragdoll": true` on a character, kill or knock it down, and say whether the fall reads right.
2. *Click check (12-20):* click into the game view (cursor hides), Esc (cursor back), plain hover never turns the view.
3. *target_length (12-30):* after an MCP restart, re-import the long creature with `target_length` instead of `target_height` and confirm the size.
4. *Invisible large rig (12-30):* not reproduced - your creature at 0.10 and at 0.035 both draw. Send get_render_stats `characters`, get_entity on the creature and your exact import_character call at the moment it is invisible.

**LOTR_FOFTR:**
1. *MCP restart (owner):* then check `engine_guide {topic:"terrain"}` and `engine_timing`.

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

## 2026-12-28 — skytest — feature-request
Animated characters need a generic death/knockdown transition from skeletal animation to a constrained physics ragdoll. Required behavior: create collision bodies and joint limits from the active rig, initialize each body from the current animated bone pose, preserve root/impact velocity and angular momentum, blend or switch without snapping, collide with voxel terrain and props, settle/sleep deterministically, and expose declarative/runtime controls plus readback for ragdoll active/settled/recoverable states. The current combat character path supports animation and health/death state but provides no project-facing ragdoll transition, so deaths cannot react physically to terrain, strikes, or impulses.

**Engine note 2026-12-29:** another engine session is building ragdolls now (owner decision). No action from this queue; that session will update this entry.

**Engine note 2026-12-30 (build 5b4b1a41, built - WAITING ON skytest to retest after an engine + MCP server restart):** ragdolls are in. Put `"ragdoll": true` on the player or an NPC in game.json; killing that character (set_npc_dead, damage, kill_player) drops it into a jointed ragdoll instead of the death clip. Trigger actions: `ragdoll {npc, impulse?}` (knockdown; npc "player" for the player), `ragdoll_recover {npc}` (stand back up once settled), `set_ragdoll {npc, enabled}`; events `ragdolled` / `ragdoll_recovered`. MCP tool `ragdoll {entity|npc, action: status|ragdoll|ragdoll_recover|set_ragdoll}`; get_entity reports `ragdoll {active, settled, recoverable, bodies, joints, max_speed}`. Checked live: a 20-body / 19-joint humanoid settles on the ground in ~4 s with legs extended (no folding, no explosion), the player recovers to standing, and a control NPC without the flag still plays its death clip. Please try it on one of your own characters (your 99-bone rig included) and say whether the fall reads right. Also: launch_engine now takes `mute: true` (after an MCP restart).

## 2026-12-30 — skytest — bug
import_character target_height is internally inconsistent for wide/long animated creatures. A skinned model with authored bounds about 18.0m long x 4.6m high was called with target_height:18.0; raw conversion output said "Bind-space normalize: largest extent 18.00207 -> 18.0" and generated the correct 18m-long rig, but then refused with "the converted bind pose is 4.600 m tall, not ~18.0 m" and wrote nothing. target_height:4.5171 instead normalized the largest extent to 4.5171 and produced only a 1.2m-high rig, then refused similarly. The same import succeeds with scale:1.0. Please either make target_height scale from vertical extent consistently or add/document target_extent/target_length for non-humanoid rigs; command/result artifacts are tools/skyrim/generated/import_alduin_fullrig_result.json and _v2.json.

**Engine note 2026-12-30 (build 5b4b1a41, needs an MCP server restart - WAITING ON skytest to retest):** target_height sizes the LARGEST dimension (the converter cannot know which axis is up), so on your 18 m-long creature it made an 18 m-long, 4.65 m-high model and then refused it for not being 18 m tall. New `target_length` (metres, largest dimension) is meant for creatures like this: `target_length: 18` on alduin_fullrig.glb gives 18.1 x 4.6 x 13.5 m. target_height on such a model now refuses with the measured size and points to target_length. Every reply reports `bind_size_m {x, y_height, z}`.

## 2026-12-30 — LOTR_FOFTR — bug
I needed a changed game.json template file and pose to replace the saved source shell on cold load. After replacing `resources/templates_g8/imported/lotr2002_bagend_assembly_unrotated_v2.voxel` (127,585 cells -> 3,871 cells) and moving its definition from `(356.9586,96.3003,108.7435)` to `(377.8586,97.6531,136.2420)`, `restart_engine {config:"Release",skip_videos:true}` logged raw `Definition ledger: removed 2 structure(s) ... (9 cells back to the generated world)` and then raw `placed lotr2002_bagend_assembly_unrotated_v2 (3871 cells)`, but `list_placed_objects {}` still returns the old assembly registry position/bounds `position:{x:356,y:96,z:108}, bounding_min:{356,96,108}, bounding_max:{386,101,145}`, and the screenshot still shows the old 127k-cell shell. The ledger recognized the change but restored only 9 cells, leaving the prior template baked and the new registry/pose absent; this blocks validating the corrected source sector without manually clearing world data.

## 2026-12-30 — EndarSpire2 — bug
A project-held voxel template does not preserve the authored dark per-voxel tint/material appearance in the running renderer. The template preview for resources/meshy/kotor_w_blstrrfl_002/kotor_w_blstrrfl_002.preview.png is dark blue-gray/black and the .voxel cells retain source tint values, but after a cold restart the project material was deliberately reduced to metallic=0.28, roughness=0.62 and even colorTint=[0.55,0.55,0.55]; the raw runtime setup POST /api/entity/move {id:player,position:{x:44,y:30.875,z:42}}, held-item setup for kotor_g_w_blstrrfl001 => {success:true,count:1,slot:0}, and POST /api/camera {mode:free,position:{x:47.8,y:32.175,z:42},yaw:180,pitch:-6} => success:true still produced a nearly white/silver rifle in G:/Github/phyxel/screenshots/screenshot_20261230_191109_500.png. Please make held/attached voxel templates honor per-cell tint plus project material color/PBR consistently with the template preview/world rendering, or expose the missing generic held-template color control; project-side attenuation was rejected and removed.

## 2026-12-30 — skytest — feature-request
Large animated voxel rigs need a documented/queryable parts-buffer budget plus import/load-time enforcement, and ideally a higher or streamed/skinned capacity. Controlled retest: the same valid 95-bone rig and nine lint-clean clips at voxel_size 0.10 produced 17,160 voxels; runtime entity/clip/path readbacks all succeeded but the actor drew zero pixels in orbit captures. Reimport at voxel_size 0.15 produced 7,359 voxels and immediately rendered/animated. Nothing in import_character or cold-load output identified the cap or predicted invisibility. Please expose the current maximum, refuse or warn before writing/loading an over-cap rig, and support source-scale large creatures at finer voxel density when practical.

**Engine note 2026-12-30 (build 5b4b1a41, needs engine + MCP server restart - WAITING ON skytest for the numbers below):** Budget is now queryable: get_render_stats `characters.part_capacity` (262,144 parts shared by every character drawn in a frame; one voxel box = one part at full detail, fewer at distance) beside `characters.dropped` (characters skipped whole because they did not fit). import_character reports `render_budget {parts_at_full_detail, default_shared_part_capacity, share}` and warns above a quarter of the capacity. BUT I could not reproduce "17,160 voxels at 0.10 draws nothing": your alduin_fullrig.glb imported at target_length 18 / voxel_size 0.10 (17,157 parts) draws fine, and two copies at 0.035 (152,697 parts each, 9x larger) also both draw, dropped 0. So the budget was not what hid your rig. Please send, at the moment it is invisible: get_render_stats `characters` (considered, drawn_main, dropped, parts_batched), get_entity on the creature (position, scale), and the exact import_character call - a wrong target_height (see the 12-30 target_height entry) or a position under the ground are the likeliest causes.

## 2026-12-30 — EndarSpire2 — feature-request
Source-faithful menu reconstruction needs bitmap-font atlas support and explicit horizontal/vertical text alignment for labels, matching the centering already used by buttons. The menu layout used a label with align:"center", position:[370,60], size:[546,32], but the cold screenshot at screenshots/screenshot_20261230_195237_106.png drew the caption at the label left edge; ui_widgets only reports interactive buttons, so there is no label alignment state to verify, and the documented menu font declaration exposes a font file/size but no bitmap atlas and glyph-metrics input. Please add generic menu/HUD bitmap-font atlas metadata plus label alignment that can be queried or visually deterministic; raw command/result: screenshot({}) -> {success:true,path:"screenshots/screenshot_20261230_195237_106.png",width:1600,height:900}.

## 2026-12-30 — EndarSpire2 — feature-request
Source-faithful settings screens need project skins for slider and checkbox widgets, equivalent to the existing button skin/skinSlice/transparent support. Recovered interfaces provide separate slider track/thumb and checkbox unchecked/checked images, but the current menu schema draws fixed engine-native widgets: the cold frame screenshots/screenshot_20261230_195855_916.png shows a beige/gray slider and two blank gray checkbox rectangles over the authored canvas, and checkbox text is not drawn even though each element has text/font. Raw commands/results: ui_widgets({interactive_only:true}) on menu:optgraphics returned OPTGRAPHICS_SLI_GAMMA type=slider value=1.0 and OPTGRAPHICS_CB_SHADOWS/CB_GRASS type=checkbox value=0.0; screenshot({}) returned {success:true,path:"screenshots/screenshot_20261230_195855_916.png",width:1600,height:900}. Please add generic normal/hover/active/disabled image skins (and nine-slice where applicable), optional transparency, and text/color support to slider/checkbox/dropdown widgets.

## 2026-12-30 — EndarSpire2 — feature-request
Data-authored menu scenes need first-class save-slot and movie-browser behavior without replacing the project screen: a list provider for save slots (name, screenshot, area, playtime, party portraits) with load/delete actions, and a menu button action that can invoke the existing play_video host action. The source-faithful panels and hit regions can be authored now, but their rows must remain actionless because the documented menu action surface does not expose either behavior. Raw command/result: engine_guide({topic:"phyxel-mechanics"}) -> Menus lists button action = transition_scene / quit_game / open_submenu / close_submenu, while the shared trigger surface already supports play_video; ui_widgets on the authored menu can enumerate ordinary buttons but has no save-list provider. Please keep these generic project UI providers/actions usable in editor and packaged games.

## 2026-12-30 — EndarSpire2 — feature-request
Need a generic project-HUD journal provider/action surface for a source-faithful selectable quest list, selected-entry detail pane, quest-items view, sort/text-mode controls, and an on-screen close action. The current grouped journal provider preserves quest content but exposes no interactive rows or controls: after restart_engine(skip_videos=true), transition_scene endar_spire, and inject_input {keys:[L],hold:0.1}, ui_widgets {interactive_only:true} returned {"count":5,"screens":["menu:main"],"widgets":[{"center":{"x":928.75,"y":438.125},"enabled":true,"h":36.25,"id":"BTN_NEWGAME","index":0,"interactive":true,"screen":"menu:main","text":"New Game","type":"button","w":352.5,"x":752.5,"y":420.0},{"center":{"x":928.75,"y":483.125},"enabled":true,"h":36.25,"id":"BTN_LOADGAME","index":0,"interactive":true,"screen":"menu:main","text":"Load Game","type":"button","w":352.5,"x":752.5,"y":465.0},{"center":{"x":928.75,"y":529.375},"enabled":true,"h":36.25,"id":"BTN_MOVIES","index":0,"interactive":true,"screen":"menu:main","text":"Movies","type":"button","w":352.5,"x":752.5,"y":511.25},{"center":{"x":928.75,"y":575.625},"enabled":true,"h":36.25,"id":"BTN_OPTIONS","index":0,"interactive":true,"screen":"menu:main","text":"Options","type":"button","w":352.5,"x":752.5,"y":557.5},{"center":{"x":928.75,"y":620.625},"enabled":true,"h":36.25,"id":"BTN_EXIT","index":0,"interactive":true,"screen":"menu:main","text":"Quit","type":"button","w":352.5,"x":752.5,"y":602.5}]} while get_journal_entries returned 0 entries.

## 2026-12-30 — EndarSpire2 — gotcha
Correction to feedback 694c3c5f: its cited probe inspected menu:main after transition_scene returned success:false, so that raw result is invalid. The valid rerun waited for BTN_NEWGAME, then transition_scene returned success:true with active_scene=endar_spire. After inject_input {keys:[L],hold:0.1}, ui_widgets {interactive_only:true} returned {"count":0,"screens":["hud_action_bar","hud_ai_dialogue","hud_combat_action","hud_combat_banner","hud_combat_order","hud_combat_turn","hud_compass","hud_countdown","hud_death","hud_death_scrim","hud_dialogue","hud_equipment","hud_health","hud_hotbar","hud_inventory","hud_journal","hud_loot_container","hud_objectives","hud_party","hud_spellbook","hud_subtitle","hud_video","hud_xp"],"widgets":[]} and get_journal_entries returned 0 entries. Use only this corrected raw result when evaluating the generic journal-provider request.

## 2026-12-30 — EndarSpire2 — feature-request
Need a generic project-authored 3D character-preview widget and character-creation selection state/actions for source-faithful menu reconstruction. The preview should accept a project character/model asset, named animation, camera/framing, lighting, facing/rotation, and an isolated non-gameplay render target; buttons need bindings/actions to select a preview/build option and carry that selection into a scene transition. Command engine_guide {topic:phyxel-mechanics} currently returns the raw menu surface as panels/labels/buttons/images, slider/checkbox/dropdown settings, with button actions limited to transition_scene/quit_game/open_submenu/close_submenu; the HUD reference enumerates UIPanel/UILabel/UIButton/UISlider/UICheckbox/UIDropdown/UIImage and exposes no 3D preview or character-build provider. Static 2D substitutes would not preserve a source interface whose selection screen uses live animated character previews.

## 2026-12-30 — EndarSpire2 — bug
Need the documented project-authored Abilities HUD to open through the normal rebind-safe action. In a loaded world after dialogue ended, movement and inventory proved input/UI were live: `inject_input {keys:[MoveForward],hold:1.0}` moved z 20.1215->21.1589 and `inject_input {keys:[ToggleInventory],hold:0.1}` exposed hud_inventory widgets; after closing it, `inject_input {keys:[ToggleAbilities],hold:0.1}` returned raw `{success:true,injected:[ToggleAbilities],active_injections:1}`, but `ui_widgets {interactive_only:false}` returned zero widgets from hud_spellbook even though that screen is registered and settings.json binds ToggleAbilities to P. Please make ToggleAbilities toggle the spellbook.visible provider consistently like ToggleInventory toggles inventory.open, in editor and packaged hosts.

## 2026-12-30 — LOTR_FOFTR — feature-request
Large authored scenery needs a supported conversion/placement path when a foundation-grid surface voxelization exceeds the importer's working-volume cap. `python tools/meshy_import_grid32.py <local.obj> --kind building --tier g8 --fill shell ...` reported `grid 494x359x510 = 90,446,460 cells exceeds the 16,000,000 cap` and automatically emitted a subcube template; loading that template as a declarative world structure then returned raw `Grid-8 template on the switched world: FAILED {"error":"line not on the foundation grid (only B/V allowed): S ...","success":false}`. Please provide a generic way to place large coarse static scenery on a world, or make the importer produce a bounded foundation-grid representation rather than an output the world loader rejects.

