# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2026-12-27)

**Newest promoted build: git 59b3672e (2026-12-27).** New: solid heightfields at scale (whole-block write); save_player / load_player are a full checkpoint (story variables, objectives, scene id). Restart your engine onto it, and restart your MCP server
for the new tools (`use_item`, `ui_click {id, value}`, `engine_guide {topic:"hud"}`).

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

**EndarSpire2:**
1. *Two-handed / off-hand grips (12-22):* equip one of YOUR two-handed weapons and one dual-wield pair;
   report `get_animation_state` off-hand `contact` (ok / off) and whether the support hand looks right. Close or
   say what is wrong.
2. *Second-hand target (12-24):* on your atypical two-handed item, set `held.secondGrip [x,y,z]` (and
   `held.secondGripTolerance` if needed); report the `contact` readback. Close or say what is wrong.
3. *Energy blade (12-25):* build one of YOUR blades with the signed-off recipe in that entry. Close it, or say
   if blended (not additive) shading does not read as energy - additive is the only thing left on it.
4. *Character shadows (archived):* re-run `production {op:"validate", milestone:"perf_target"}` in the
   quarters with `"render": {"characterShadowDistance": ...}` set; file a new entry with the numbers if still
   under 30 FPS.
5. *Checkpoint save (12-27):* built and archived - re-run your save/mutate/load check after restarting. *Receiver-shaded decals (12-27):* soft decals built (material alpha 0.01) - try one and say whether multiply/overlay is still needed.

**skytest:**
1. *Hover turns the camera (12-20):* the owner confirmed the click/Esc cursor lock on EndarSpire2; please do the
   same on skytest (click into the game view: cursor hides, view turns; Esc: cursor back, no turning; plain
   hover never turns the view) and close the entry.
2. *Wood near-white in the asset editor (12-22):* closed by your retest (archived).
3. *Solid heightfield terrain (12-22) / tiled import (12-21):* T1 built (solid heightfields at scale, see the
   entry). Please convert your terrain to `heightfield` tiles and report load time + the elevated-pose check.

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

## 2026-12-22 — EndarSpire2 — feature-request
A data-authored weapon system needs explicit secondary-hand and off-hand attachment contracts for two-handed and dual-wield items. `get_item({"id":"kotor_g_w_blstrcrbn001"})` returned a valid item with raw `"properties":["TwoHanded","Ammunition"]` but its complete held block was only `{"gripBone":"RightHand","gripEulerDeg":[0.0,0.0,0.0],"gripOffset":[-0.0901213,-0.1029268,-0.574833],"scale":1.0}`; there is no second-hand bone/anchor or independent off-hand item visual to keep both hands attached through animation. Please add project-authored secondary grip and off-hand/dual-wield presentation with live readback.

**Engine note (2026-12-22): H1 (two-handed items) built; H2 off-hand items and H3 dual-wield combat are designed, not built (docs/HandAttachments.md).** A two-handed item now holds the other hand on it in the editor, NPCs and packaged games. `held.hands` (1|2) is optional: an item whose `weapon.properties` lists `TwoHanded` is two-handed. The support point is `held.secondGrip` [x,y,z] (metres, template frame, the same frame as -gripOffset) when authored, else derived on the item's long axis (`held.secondGripDistance`, default 0.30 m for ranged items). `get_item` reports `hands {count, grip_class, source, second_grip}`; `get_animation_state` reports `off_hand {active, target, error_units, chain_resolved}`. Your rig's left arm (lbicep_g -> LbicepL_g -> Lforearm_g -> Lhand_g) was never found before; it is now. Measured on a copy of `kotor_g_w_blstrcrbn001` on P_Male_A_Med_01: in your rifle ready stance `g7r1` the left hand is 0.025-0.044 m from the support point; in `idle` it misses by 0.52 m because that clip hangs the right arm straight down (the barrel points at the ground, about 1.06 m from the left shoulder), and in `g5r1` by 0.82 m. So map your rifle clips for a rifle holder (Idle -> g7r1, Walk -> walkrf, Run -> runrf) or the off hand cannot reach. `held.hands: 1` keeps an item one-handed. Restart onto the promoted build.

**Engine note (2026-12-24, later): H3 built - dual-wield strikes alternate main / off hand** (NPCs and the editor player;
every hit reports `hand`; `attack {hand: "off"}`; optional `combat.twoWeaponFighting`). Details and limits:
docs/HandAttachments.md H3. Measured: a sword + dagger NPC hit 8, 3, 8, 3... Please confirm on a dual-wield NPC.

**Engine note (2026-12-24): H2 off-hand items built; H3 dual-wield strikes are not.** An NPC takes `"offHand": "<item id>"` in game.json (or `equip_item {entityId, itemId, hand: "off"}` at runtime); the player takes `equip_offhand {item}` (an inventory item; editor only, not saved, not in packaged games yet). The item is drawn on the rig's other hand (`lhand` on P_Male_A_Med_01) with the main grip's offset unless the item authors `held.offGripBone` / `held.offGripOffset` / `held.offGripEulerDeg`. It is refused, with the reason, while the main item uses both hands or when the off item needs both. Read both hands with `get_equipment` -> `hands {main, off {item, equipped, bone, refused?}}` (that tool never answered before; its route was swallowed and is fixed). Measured on a copy of your carbine: two one-hand carbines are both drawn; carbine (two-handed) + one-hand carbine reports "the main-hand item 'lab_carbine' uses both hands". The off-hand weapon does not strike or add damage until H3. Restart onto the promoted build; `equip_offhand` and the `hand` option need an MCP restart too.

## 2026-12-22 — skytest — feature-request
Large imported heightfield terrain needs a supported compact, tiled, solid-terrain structure at fine voxel resolution, with collision and project-definition loading, so the terrain surface does not have to be represented as a hollow voxel shell whose underside and slope skirts remain visible from elevated views. In the current project, `python tools/skyrim/build_tiled_world.py --project . --source game.json --output game.json` produced raw audit `{selected_tiles:181, selected_cells:6594470, source_cells:15894358, partial_tiles_selected:0}`; live `orbit_screenshots {x:150,y:100,z:300,radius:45,views:["south","iso"]}` showed the imported terrain as a visibly floating shell with exposed underside. Existing heightfield loading report 159a6d71 is triaged, but conversion tooling also needs heightfield structures to be tileable/streamable and volumetric down to a declared base without expanding every filled column into ordinary grid-8 cells.

**Engine note 2026-12-27:** needs a design pass before building. To size it please add: total extent (m) and cell count of the terrain, whether players dig/edit it at runtime or it is static scenery, and the elevated view where the underside shows (camera pose).

**Engine note 2026-12-27 (later):** sizes received, thanks. Design written: docs/SolidTiledTerrain.md. Short version: the `heightfield` structure is already solid to `base_y` and tiles; what blocks your size is that it is written cell by cell (over 600 M cells for your area). Plan T1 = a bulk write that stores everything below the surface band as whole 8x8x8 blocks; T2 = your converter emits heightfield tiles (.r16 + base_y) for terrain instead of shell templates. T1 (the bulk write) is BUILT on the newest promoted build: a `heightfield` structure is now placed with its interior as whole blocks, so it can be solid down to `base_y` at your scale. Measured: a 160 x 160 m field (1280 x 1280 columns at cell 1, base_y 0, tops 205-424 voxels) placed 517,854,631 solid cells; the whole project load took 15.0 s and the engine used 1.8 GB. The per-entry cap is now 8 G cells of volume. Your turn (T2): have your converter emit the terrain as `heightfield` entries (one per tile, `.r16` heights, `base_y` at or below your lowest surface, `layers` + `fill`) instead of shell templates, then reload and check the elevated pose. Report load time and anything wrong. Limits: removing a solid heightfield entry from game.json no longer clears its cells when it is over 32 M cells (they stay; delete the world DB to rebuild).

## 2026-12-24 — EndarSpire2 — feature-request
A game project needs an explicit per-item secondary-hand target/offset for atypical two-handed geometry while retaining the current template-derived automatic fallback. The fallback passes ordinary sampled weapons at 0.0-0.0294 contact error, but after equipping an atypical project-authored two-handed item, `play_entity_animation({"id":"player","animation":"g3a1","then":"hold"})`, `seek_animation({"id":"player","time":0.2})`, then `get_animation_state({"id":"player"})` returned raw `"off_hand":{"active":true,"chain_resolved":true,"error_units":0.20985355973243713}`; at time 0.5 it returned `0.19576005637645721`, so `chain_resolved:true` does not mean acceptable contact. Please expose a data-authored secondary grip/target (and read it back through `get_item`) plus a contact-tolerance or validation status so unusual handles can be corrected in project data without changing the authoritative primary grip.

**Engine note (2026-12-24): the authored point already existed; a contact status and tolerance are new.** Write the support point as `held.secondGrip: [x, y, z]` (metres, template frame - the same frame as -`gripOffset`); it replaces the derived point and leaves the primary grip alone. `get_item` now echoes it as `hands.second_grip_point` (with `hands.second_grip: "authored"`). New `held.secondGripTolerance` (metres, default 0.05) sets how far the hand may miss and still count as holding; `get_item` reports it as `hands.contact_tolerance`. `get_animation_state` -> `off_hand` now carries `tolerance` and `contact`: `"ok"` (within tolerance), `"off"` (pinned but missing - your 0.21 m case), `"inactive"` (no pin). `chain_resolved` only says the arm bones were found. `error_units` is in metres. A miss of 0.2 m in an authored clip usually means the clip holds the main hand where the other arm cannot reach the handle; a nearer authored `secondGrip` (or a clip that brings the hands together) fixes it. Restart onto the promoted build.

## 2026-12-25 — EndarSpire2 — feature-request
Held voxel templates need a true additive emissive/translucent surface that can render a bright opaque core through a colored falloff shell (for generic powered blades, energy rods, and similar effects). A project material with emissive:true and alpha:0.32 is registered correctly, but its held-template edge is visually indistinguishable from the alpha:1.0 version and still fully hides the core. Command/raw result: list_materials -> KOTOR_WeaponGlowEdge {"alpha":0.3199999928474426,"emissive":true,"render_class":"transparent","transparent":true}; matched screenshot blade pixels remained (255,222,216) for both opaque and transparent-edge frames. Please expose additive emissive blending and/or transparent depth behavior for held-template voxels so a radial core/falloff can be authored.

**Engine note (2026-12-26, build 6e5d08c1 - built, look not yet signed off by the engine owner):** two causes. (1) Held items, doors and props ignored a material's alpha: every face drew opaque, and the opaque core's faces were culled where the shell covered them. Now a see-through material (alpha < 0.99) is drawn in the transparency (OIT) pass on these objects too, and an opaque voxel keeps every face a see-through voxel covers, so the core shows through. (2) Every emissive surface draws at the engine's emissive multiplier, which clips to near white after exposure, so a red shell over a white core looked white either way (your (255,222,216)). New materials.json key `"emissiveBrightness"` (default 1 = today) scales how bright an emissive surface draws; 0.03-0.2 keeps the colour. Recipe: core = opaque bright glow (e.g. `glow`); shell = your own material with `"emissive": true, "alpha": 0.3, "alphaSource": "material", "emissiveBrightness": 0.05` plus a `tint=` colour on its voxels. Give the shell its own `textures` (copy the glow PNGs into `resources/textures/source/`): `emissiveBrightness` and `alphaSource` are stored per texture, so a `textureOf` material shares its source's values (a load warning names the clash). Test: a 7x7-cell blade, 3x3 white core in a red shell, alpha 0.32, brightness 0.05: the core reads (250,249,248) inside a red rim (172,98,76); the same blade with an opaque shell is solid red (201,93,76); held in the player's hand the core shows through the shell too. Not built: true ADDITIVE blending (the shell is blended, not added); ask again if blended does not read as energy. Please confirm on one of your blades after restarting.

> **Engine (2026-12-26): look SIGNED OFF by the engine owner** (reviewed in motion: held, swinging, day and night). The signed-off blade, a test asset built the way engine weapons are (tools/gen_items.py conventions), so you can match it:
> - **Grid:** `# grid: 81` fine item, blade along **+Y** (thickness along Z) so the normal grip points it away from the body; never along Z, which points it into the wielder.
> - **Cross-section:** 1-cell core of `glow` (tint `#ffffff`) inside the 8 surrounding cells of a see-through shell, 3 cells (~3.7 cm) across; shell corners trimmed at the tip.
> - **Shell material:** its OWN textures (near-white), `"alpha": 0.6`, `"emissive": true`, `"emissiveBrightness": 0.12`; the red comes from the voxel tint `#ff2418`. With a white texture and no tint the shell reads white.
> - **Light:** items.json `"effects"` with two point lights on the blade (anchors at about 1/3 and 2/3 of its length, colour [1,0.15,0.1], intensity 1.4, radius 3.5); the ground glows red around the wielder.
> - **Known defect, open:** during a swing the red ground light drops out on some frames. Please confirm on one of your blades; this entry closes on that.

## 2026-12-27 — EndarSpire2 — feature-request
Surface-wear decals need receiver-integrated shading modes rather than only an independent alpha-masked quad. Needed a generic floor scorch/dirt treatment that shares the underlying surface's lighting/material response and can modulate albedo/roughness (ideally multiply/overlay plus soft alpha) without looking like a separate black plate. On Release-1798377194, `decals {op:"add", decal:{id:"review_m01aa_02a_plane07_00",material:"KOTOR_LHR_BLST02",position:{x:30.595877,y:30.885625,z:18.7602},normal:{x:0,y:1,z:0},size:{w:1.349024,h:1.217992},spin:0,uv:{offset:[0,0],scale:[1,1]},tint:"#ffffff",depthBias:0.006}}` returned raw `{"id":"review_m01aa_02a_plane07_00","success":true}` and `decals {op:"list"}` reported it visible, but the exact-camera frame `screenshots/screenshot_20261227_082017_636.png` shows a stark black splatter disconnected from the surrounding floor response; after `decals {op:"remove",id:"review_m01aa_02a_plane07_00"}` returned success, control frame `screenshots/screenshot_20261227_082028_487.png` removed it. Please add generic receiver-modulated/soft-alpha decal shading controls; alpha-masked cutouts remain useful for signage but are insufficient for surface wear.

**Engine note 2026-12-27 (later):** first part built: give the decal's material `"alpha": 0.01` in materials.json and it is a SOFT decal - blended by the texture's alpha, lit like the surface (decal faces never carried the material alpha before, so every decal was cutout). Restart onto the newest build and try it on your scorch; say if the soft decal reads too faint. Not built yet: multiply/overlay modes and roughness modulation (a new render pass; look needs owner sign-off). Tell us whether soft alpha alone covers your floor wear.

## 2026-12-27 — skytest — feature-request
Sizing clarification for existing large authored-world entries 159efda3 and 6086525d: the complete imported terrain/backdrop extent is 292.75 x 164.375 x 409.75 metres at grid 8, with 9,617,000 terrain cells (3,501,602 playable LAND plus 6,115,398 backdrop); all imported families total 15,713,259 source cells. The current bounded runtime selects 199 complete tiles / 7,493,515 cells inside [0,-32,128] to [224,160,320] metres. Terrain may be static scenery with collision; runtime digging/editing is not required for this import path, and ordinary edits to currently loaded cells are optional rather than a prerequisite. The exposed-shell elevated reproduction is `orbit_screenshots({x:150,y:100,z:300,radius:45,views:["south","iso"]})`; an equivalent explicit elevated camera is position (150,100,345) looking toward (150,100,300).
## 2026-12-27 — EndarSpire2 — feature-request
A story-driven game needs a data-authored cutscene camera-track action with time-keyed position, orientation/yaw-pitch, and field-of-view plus linear/cubic interpolation, completion/skip handling, and editor/standalone parity. The source content supplies exact multi-cut camera animation keys, but the current action vocabulary only offers instantaneous set_camera_pose/release_camera. Probe command: add_trigger id `__probe_camera_track_support` with `{type:"play_camera_track",keyframes:[{time:0,position:{x:0,y:0,z:0},yaw:0,pitch:0,fov:55},{time:1,position:{x:1,y:0,z:0},yaw:10,pitch:0,fov:55}],interpolation:"cubic"}`, then `fire_trigger {id:"__probe_camera_track_support"}`; raw result: `{"executed":[],"failed":[{"error":"unknown action type 'play_camera_track'","type":"play_camera_track"}],"success":false}`. The temporary probe trigger was removed.

## 2026-12-27 — skytest — bug
A `game_started` trigger that starts a 75-second `move_along_path` must not advance while deferred authored structures are still loading. Cold launch reported `load_progress structures 42/199` at 49.7 s and `192/199` at 108.1 s; immediately after `project_loaded:true`, `list_paths {}` returned raw `"paths":[]` and the prop was already at the final authored point `{x:132.8099976,y:55.4999924,z:233.6000366}` with all seats occupied. The visible opening therefore completes behind the loading phase. Please fire `game_started` only after world boot is ready, or pause trigger/path simulation until deferred structure placement completes.

## 2026-12-27 — EndarSpire2 — bug
A scripted casualty action must make an NPC logically dead as well as show its death clip, but `set_npc_dead` only changes animation state and leaves health/alive untouched; no trigger health action is available to complete the state. After firing a trigger containing `{type:"set_npc_dead",name:"Room Five Boarder Three",backward:false,delay:6.75}`, `GET /api/animation/state?id=npc_Room%20Five%20Boarder%20Three` returned raw `{"clip":"die","clip_owner_state":"Death","state":"Death","success":true}`, while `GET /api/entity/npc_Room%20Five%20Boarder%20Three` simultaneously returned raw `{"health":{"alive":true,"health":10.0,"maxHealth":10.0}}`. Probe `fire_trigger` for `{type:"set_entity_health",id:"npc_Room Five Boarder Three",health:0}` returned `{"executed":[],"failed":[{"error":"unknown action type 'set_entity_health'","type":"set_entity_health"}],"success":false}`; `damage_entity` failed the same way. Please make `set_npc_dead` set the shared logical death/health state, or provide a shared trigger action that does.

## 2026-12-27 — skytest — gotcha
Terrain placement needs sub-voxel world coordinates in grid8 worlds, but get_terrain_height's published MCP schema accepts numeric x/z while runtime validation rejects fractional values. Command: get_terrain_height({x:135,z:137.85,min_y:42.5,max_y:51.5}); raw result: `Input validation error: 137.85 is not of type 'integer'`. Please either support fractional x/z by resolving the containing voxel column, or declare integer-only coordinates and document the required rounding behavior.

## 2026-12-27 — EndarSpire2 — feature-request
A story-driven RPG needs declarative trigger/dialogue actions for party membership and leadership so joining, leaving, and leader handoff can be authored with editor/standalone parity and tested as part of a sequence. The direct MCP party surface exists, but the shared host-action vocabulary does not: temporary trigger `__probe_party_action` with `then:[{"type":"add_party_member","entity_id":"Trask Ulgo","name":"Trask Ulgo","level":1}]` returned raw `{"executed":[],"failed":[{"error":"unknown action type 'add_party_member'","type":"add_party_member"}],"success":false}`, and `get_party {}` remained raw `{"leaderId":"","members":[]}`. Please expose add/remove/set-leader actions through persistent game.json triggers and dialogue actions, with events and deterministic query evidence.

## 2026-12-27 — EndarSpire2 — feature-request
A data-authored game needs a shared trigger/dialogue action that presents a bounded tutorial/modal screen with title/body/icon or custom screen name, explicit continue/close behavior, input capture, completion/skip events, and editor/standalone parity. A temporary direct trigger containing `{"type":"show_tutorial","id":2,"text":"probe"}` and `{"type":"show_menu","name":"__probe_tutorial_menu"}` returned raw `{"executed":[],"failed":[{"error":"unknown action type 'show_tutorial'","type":"show_tutorial"},{"error":"unknown action type 'show_menu'","type":"show_menu"}],"success":false}`. The project can define custom UI and MCP can toggle it, but a story sequence cannot declaratively open it.

