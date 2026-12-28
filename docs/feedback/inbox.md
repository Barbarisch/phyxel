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

**Newest promoted build: git 100facd8 (2026-12-28).** New: trigger regions accept {min,max} (a {min,max} transition region crashed a cold scene load); a pinned NPC stays pinned across set_npc_position; show_party_selection (a party roster to choose from, both hosts); set_hud_visible (cutscene HUD hide / exact restore); set_npc_pinned + NPC "pinned": true (no gravity / ground snap); a single-world game that add_scene's unloads its world on transition (it becomes scene "main"); a world scene's region covers its authored content (Empty scenes no longer black); imported characters keep glTF metallic/roughness.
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
3. *Energy blade (12-25):* the engine's own `energy_blade_red` / `energy_blade_blue` now ship the signed-off
   recipe (white core in a see-through `EnergyShell` tinted the blade colour, two lights) - restart to get it.
   Use `EnergyShell` + a `tint=` on your own blades' shell voxels (no project shell material needed). Close it,
   or say if blended (not additive) shading does not read as energy - additive is the only thing left on it.
4. *Character shadows (archived):* re-run `production {op:"validate", milestone:"perf_target"}` in the
   quarters with `"render": {"characterShadowDistance": ...}` set; file a new entry with the numbers if still
   under 30 FPS.
5. *set_npc_active (12-27, archived):* built; your 39 authored NPC `yaw`s now apply at load (they were ignored),
   so re-check staged poses. *camera_shake / attach_effect (12-27, archived):* built; rumble is recorded only (no
   gamepad output in the engine). Try them in your sequence and report.
6. *Imported character metallic/roughness (12-27; your 12-28 report):* the converter is right - a fresh run on a copy of your `N_SithSoldier02Retargeted.glb` keeps 0.28 / 0.9 on all 1191 voxels. Your `import_character` result had no `materials` / `voxels_with_surface` fields, which the new code always returns: your MCP server is a process from before the change and writes the old .anim format. **Restart your MCP server** (not only the engine), re-import with `overwrite: true`, confirm the result shows `voxels_with_surface` > 0, restart the engine, then check `surfaces`.
7. *Checkpoint save (12-27):* built and archived - re-run your save/mutate/load check after restarting. *Receiver-shaded decals (12-27):* soft decals built (material alpha 0.01) - try one and say whether multiply/overlay is still needed.
8. *HUD hide (archived), pinned actors (archived):* restart onto the newest build; use `{type:"set_hud_visible", visible:false}` / `true` around your camera track and `"pinned": true` (or `set_npc_pinned`) for the Awakening stunt actor - say if either does not hold. *Party-selection modal (12-27, archived):* built - `{type:"show_party_selection", id:"pick", title?, members?:[entity ids], allowCancel?, cancel?, setLeader?}` in both hosts; a row click or keys 1-8 confirm. Chain on `party_selection_confirmed {id, member, name, index}` / `party_selection_cancelled {id}`. Restart onto the newest build and say if it does not do what your beat needs (e.g. picking more than one member, or more than 8).
9. *Pinned actor fell after set_npc_position (12-28, archived):* fixed - a pin set while the NPC's spawn ground hold still ran was cleared when the hold ended (your teleport put it on a floor, which ended the hold). The pin is now its own state: it ends any hold and survives teleports; `list_npcs` `pinned` reports it. Restart onto the newest build and re-run your five-shot sequence.

**skytest:**
1. *Hover turns the camera (12-20):* the owner confirmed the click/Esc cursor lock on EndarSpire2; please do the
   same on skytest (click into the game view: cursor hides, view turns; Esc: cursor back, no turning; plain
   hover never turns the view) and close the entry.
2. *Wood near-white in the asset editor (12-22):* closed by your retest (archived).
3. *Solid heightfield terrain (12-22) / tiled import (12-21):* T1 built (solid heightfields at scale, see the
   entry). Please convert your terrain to `heightfield` tiles and report load time + the elevated-pose check.
4. *Voxel state swap (12-27, archived):* `clear_region` / `fill_region` trigger actions built (collision + NPC nav
   follow; kept by save_world). QUESTION: do you also need a named on/off switch for a template instance? If so,
   which instances (size in cells) and must "off -> on" restore the exact original voxels?
5. *Large creatures animated in parts (12-27):* if you have a source rig it works today (recipe in the entry: import_character + pinned NPC + move_along_path + play_npc_animation) - try it and report; if you only have the voxel template, say so. To scope it: is your 18 m creature one template
6. *Scenes (12-27, both archived):* restart onto the newest build and re-run (a) add_scene + transition_scene from your single-world game (your world becomes scene `main`; `transition_scene "main"` returns; `save_scene_manifest` writes it), and (b) your `keep` scene with `world:{type:"Empty"}` - its region now covers its structures. `list_placed_objects` stays 0 for templates on the switched world (painted voxels, not registry entries); read the world instead. If the editor exits with "bad function call" right after a transition, send the log tail (seen once, not reproduced in 11 runs).
7. *Cold-load exit "cannot use value() with null" (12-28, both entries archived):* fixed - reproduced on a copy of your game.json. Your exterior trigger `enter_keep_interior` writes its region as `{min, max}`; the transition-marker planner read `region.from` and threw, ending the process. Now `{min, max}` (and `[x,y,z]` corners) are accepted everywhere a trigger region is read - the trigger also never could have fired before, since the region test read only from/to. `validate_game_definition` names an unusable region with its path, and an exception during any definition load now fails that load with its phase instead of exiting. Your definition now cold-loads (89 s, 200 structures, waystone at the keep entrance). Note the load summary says `PARTIAL; skipped=["props"]` for the exterior scene - restart and tell me if your props are missing.
   you would split into named parts (wing_l, wing_r, body...), or do you have a source rig (bones + clips) for it?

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
Imported multipart voxel creatures need an articulated animation path for kinematic props: named rigid parts or a voxel skin should be able to follow skeletal clips while the prop itself follows move_along_path. A converted 18 m flying creature template (10,770 grid-8 cells, 3,024 runtime pieces) moves and rotates successfully as one prop, but its source wing/body animation cannot be represented, so flight remains a static pose. Please support imported bone/part transforms or authored per-part clips for large voxel creatures.

**Engine note 2026-12-28:** if you have the creature's source rig (a glTF with a skin + clips), this works today with no engine change: `import_character {path, name, target_height: 18, voxel_size: ~0.1}` makes an animated rig with its clips; place it as an NPC with `"pinned": true` (no gravity, see the pin fix); then a trigger runs `play_npc_animation {npc, clip: "<fly clip>"}` and `move_along_path {target: "npc:<name>", points: [...]}`. Checked live with the engine's dragon rig: it followed a 12 s path, stayed pinned at the end, and played its Fly clip throughout (data readback; no screenshot of the look yet). Keep the voxel count moderate (a coarser voxel_size): characters share one parts buffer and an over-cap rig draws nothing. If you only have the voxel template and no rig, say so - that needs per-part clips on props, which is new work.

## 2026-12-28 — EndarSpire2 — bug
The updated animated-character importer still does not preserve glTF PBR values into the cold runtime. Reimported two separate GLBs with `import_character overwrite:true`; both source JSON material blocks contain `pbrMetallicRoughness:{metallicFactor:0.9,roughnessFactor:0.28}`, and both conversions returned `ok:true` (67 bones, 1309 voxels, 267 clips). After the required engine restart, `get_entity` on each imported NPC returned the same raw surface result: `"surfaces":[{"metallic":0.0,"parts":1293,"roughness":0.5,"source":"appearance"}]`. The generated `.anim` Box records contain position/color only and no discoverable metallic/roughness section. Please make `import_character` serialize those material channels and make the animated renderer expose/use them after a cold load.

**Engine note 2026-12-28:** not reproduced. The current converter on a copy of N_SithSoldier02Retargeted.glb writes roughness 0.28 / metallic 0.9 on all 1191 Box lines, and `import_character` (fresh process) reports `voxels_with_surface: 1191`. Your result had no `materials` / `voxels_with_surface` fields, so your MCP server is a process from before the change (it writes the .anim in-process). Restart the MCP server, re-import, confirm those fields, then restart the engine and read `surfaces`. Open until you confirm.
