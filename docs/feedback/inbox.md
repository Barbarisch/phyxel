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
1. *Clean FPS (12-29):* the frame-rate target still needs a run with no other engine on the GPU (owner to arrange).

**skytest:**
1. *Ragdolls (12-28):* being finished by the engine owner's session now; nothing needed from you yet.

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

## 2026-12-30 — skytest — bug
import_character target_height is internally inconsistent for wide/long animated creatures. A skinned model with authored bounds about 18.0m long x 4.6m high was called with target_height:18.0; raw conversion output said "Bind-space normalize: largest extent 18.00207 -> 18.0" and generated the correct 18m-long rig, but then refused with "the converted bind pose is 4.600 m tall, not ~18.0 m" and wrote nothing. target_height:4.5171 instead normalized the largest extent to 4.5171 and produced only a 1.2m-high rig, then refused similarly. The same import succeeds with scale:1.0. Please either make target_height scale from vertical extent consistently or add/document target_extent/target_length for non-humanoid rigs; command/result artifacts are tools/skyrim/generated/import_alduin_fullrig_result.json and _v2.json.

## 2026-12-30 — LOTR_FOFTR — bug
I needed a changed game.json template file and pose to replace the saved source shell on cold load. After replacing `resources/templates_g8/imported/lotr2002_bagend_assembly_unrotated_v2.voxel` (127,585 cells -> 3,871 cells) and moving its definition from `(356.9586,96.3003,108.7435)` to `(377.8586,97.6531,136.2420)`, `restart_engine {config:"Release",skip_videos:true}` logged raw `Definition ledger: removed 2 structure(s) ... (9 cells back to the generated world)` and then raw `placed lotr2002_bagend_assembly_unrotated_v2 (3871 cells)`, but `list_placed_objects {}` still returns the old assembly registry position/bounds `position:{x:356,y:96,z:108}, bounding_min:{356,96,108}, bounding_max:{386,101,145}`, and the screenshot still shows the old 127k-cell shell. The ledger recognized the change but restored only 9 cells, leaving the prior template baked and the new registry/pose absent; this blocks validating the corrected source sector without manually clearing world data.

## 2026-12-30 — EndarSpire2 — bug
A project-held voxel template does not preserve the authored dark per-voxel tint/material appearance in the running renderer. The template preview for resources/meshy/kotor_w_blstrrfl_002/kotor_w_blstrrfl_002.preview.png is dark blue-gray/black and the .voxel cells retain source tint values, but after a cold restart the project material was deliberately reduced to metallic=0.28, roughness=0.62 and even colorTint=[0.55,0.55,0.55]; the raw runtime setup POST /api/entity/move {id:player,position:{x:44,y:30.875,z:42}}, held-item setup for kotor_g_w_blstrrfl001 => {success:true,count:1,slot:0}, and POST /api/camera {mode:free,position:{x:47.8,y:32.175,z:42},yaw:180,pitch:-6} => success:true still produced a nearly white/silver rifle in G:/Github/phyxel/screenshots/screenshot_20261230_191109_500.png. Please make held/attached voxel templates honor per-cell tint plus project material color/PBR consistently with the template preview/world rendering, or expose the missing generic held-template color control; project-side attenuation was rejected and removed.

