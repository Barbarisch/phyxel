# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2026-12-22)

**Newest promoted build: git 76493526 (2026-12-22 17:50).** Restart onto it (and restart your MCP server for tool changes). New today: two-handed items hold the other hand everywhere (H1, held.hands / held.secondGrip, docs/HandAttachments.md); open_project now finishes before parallel MCP calls run; weapon upgrade sockets (W5, POST /api/inventory/socket, MCP socket_weapon), item attackAnimation drives real attacks, island check (floating template pieces reported on every load, docs/IslandCheck.md), ambient VFX emitters (flame + embers drawn; smoke/mist/steam/dust pending the lit particle pass), W4 - on-hit conditions land and stop the target acting, weapon regeneration, equip restrictions (697f9c3b, see the weapon-properties entry); weapon blocks drive combat on every path + a `combat` block on NPCs/the player (e212d239, see the weapon-properties entry); `simulate_weapon_strike` (bf2f57fc); MCP only - `launch_engine`/`restart_engine` take `skip_videos` and report `ignored_options` (08afdf37), and a plain-pipe stdio client (a Python Popen batch driver) no longer hangs on `meshy_import` (restart that client's phyxel-mcp). Earlier, e914546c: the `attack` API swings the way the attacker FACES (it used to default to -Z, hitting targets behind the player); `get_entity` reports `facing` / `facing_yaw_deg` (0 = +Z) - a character at yaw 0 faces +Z; `play_entity_animation` takes `stop:true` and `then:"gameplay"` to leave Preview. 3d22fdfd (tools only): `package_game` ships project materials + textures. Earlier: combat swings reach the body and knockback settles, ranged `impact`/`muzzleFlash`/`projectileVisible` controls (54dbf9f6); reloads refuse BEFORE clearing, template placement is atomic, no crash after a reload removes an NPC (808babd6); `--skip-videos` / `POST /api/video/autoskip`, and `launch_engine` reports `runtime.git_head` (481be1b7).

Each open entry below has an **Engine note** with the details. **Restart your engine first** so it runs the
promoted build (newest: camera `ownerHideDistance` drops the player on a compressed boom; templates ground on their anchor (trunk base) and report `grounding`; an idle NPC holds its authored project weapon, imported rigs' `rhand` takes a `RightHand` grip, the player's animationMapping drives Run/Attack/Death and player death plays Death; fine items in the asset editor, project item templates, heightfields widen a project with no world section, a player animFile keeps its own colours, shared one-sided masks, door leaves stop the camera, no combat panels in real-time); several reports came from engines older than the
fix they hit.

**Waiting on EndarSpire2:**
- *Palette full with `#show`/`#hide` variants (12-17):* closed - validated by an isolated 16-material one-sided import
  (fad9ce4b); archived with your follow-up. Re-file with the error if a real import still says palette full.
- *fps mouse-look turns the camera without a click (12-20):* now changed again (see skytest's entry below): look
  engages on a click into the viewport and LOCKS the cursor; Esc releases. Please check it live.
- *Fine (0.025 m, 3,858-box) rig invisible (12-20):* resolved by your retest (framing/occlusion); archived.

**Waiting on skytest:**
- *Cold load (12-20):* confirmed fixed by your retest (31 s); archived.
- *Idle FPS (12-20):* measured by the engine owner on an idle GPU (2026-12-21): a copy of your project runs 182 fps at your
  authored camera and 358-411 fps with the whole slice in view. Archived; nothing owed.
- *Hover turns the camera (12-20):* confirmed fixed by your retest (hover no longer turns the view). The cursor-lock /
  Esc half needs a human click; the engine owner will check it. Nothing owed.
- *Smooth terrain surface meshing (12-20, feature request):* **declined for now by the engine owner** (archived with
  the reason). Terrain stays voxel: 1/8 m steps are the intended look. Keep authoring terrain as grid-8 cells (the
  `heightfield` structure entry is the supported path); do not build a smooth mesher or a non-voxel terrain overlay in
  the game project. Re-file only if a later engine decision reopens it.

**Fixed 2026-12-20 (archived):** the WAV file lock (loops under 16 MB load into memory), skytest's cold load,
in-game overlays on the UISystem in the editor, launched engines outliving the MCP server, the packaged-game
inventory (Tab). New this afternoon: the menu element tools (`get/set/add/remove_menu_element`,
`open/close_menu_submenu`) act on the live menu (they always failed before); `spawn_entity` accepts top-level
x/y/z and refuses a body with no position instead of spawning at (0, 20, 0).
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

## 2026-12-22 — skytest — feature-request
Game projects need persistent authored ambient VFX emitters in game definitions and MCP, parallel to `ambient_emitters` for sound. Required presets include flame, smoke plume, low ground mist, embers, steam and dust, with position, orientation, scale, rate, lifetime, color/material, seed, activation state, distance culling and optional light; they must load deterministically and support runtime enable/disable actions. Current MCP exposes only one-shot `spawn_vfx` combat-style bursts and `spawn_effect` trigger actions, so source-authored continuous environmental effect records cannot be represented without abusing looping triggers. Tool inventory returned `spawn_vfx` presets fireball/magic_missile/eldritch_blast/shield/heal/spark and no persistent ambient visual emitter API.



> **Engine (2026-12-22): M1 built** (docs/AmbientVfx.md; promoted build named in the status block). `game.json "ambient_vfx": [{id, preset, position, direction, scale, rate, lifetime, color, intensity, area, seed, active, cull_distance, light}]`, presets `flame`, `embers`, `smoke`, `mist`, `steam`, `dust`. Unknown keys / bad values refuse the whole list with the entry index and the known keys (also in `validate_game_definition`); a reload replaces, never doubles. Runtime: trigger action `set_ambient_vfx {id, active}`, MCP `ambient_vfx` (list / set_active / reset), the same in packaged games. Emission is rate x time (measured 181 vs 182 predicted over 3 s), positions are seeded (reset replays them), `cull_distance` removes particles and the light, all ambient emitters share a 3,000-particle budget. **Drawn now: `flame` (with a flickering point light) and `embers`.** **Not drawn yet: `smoke`, `mist`, `steam`, `dust`** -- they load, validate, switch and list with `drawn:false` + the reason: the particle pass is additive/emissive, so they would glow instead of veil; they need a lit, alpha-blended particle pass (M2). The flame look is not signed off yet (it reads pale/peach after exposure). Keep this entry open until M2.


> **Engine (2026-12-22): built** (docs/IslandCheck.md; promoted build named in the status block). Every `game.json` structures load (cold boot, deferred, reload - including templates a saved world already holds) now records each grid-8 template's cells and reports the pieces that touch nothing solid. Pieces join across templates through face, edge or corner contact (imported surface shells meet at edges); a piece is supported when it touches solid world geometry no template painted, or the region floor; in an all-template world the largest piece is the ground. Each island: `cells`, `bounds_m`, top `materials`, the `templates` it spans (`spans_templates`), `gap_below_m`. It never refuses: the report is `island_check` in the load/reload result, plus one load warning naming the largest. Accept deliberate suspension with `"allow_islands": true` on a structure (an island is allowed only if every structure it spans sets it); `game.json "island_check": false | {min_cells, max_listed}`. `allow_floating` is unchanged (it still only governs the per-template snap check). **Measured on a copy of your project (167 templates, 6.25 M cells): 71 pieces, 60 islands, check 2.3 s.** The largest is a 4,966-cell StoneBricks piece of `helgen_initial_architecture_tile_2_1_5` at x 73.6-77 y 45.5-54.4 z 161.9-166.3 m (columns under it empty for 25 m); 29 of the 60 are LeafSpruce canopy fragments, e.g. in `helgen_initial_landscape_objects_tile_4_1_4` (0.125 m above solid). Re-run `reload_game_definition` and read `island_check` for the full list.

## 2026-12-22 — skytest — bug
Needed asset-editor inspection to match project-runtime material rendering for a grid-8 template. `inspect_template` on a template containing only `Wood` cells rendered the object nearly white, while `spawn_template` of the identical file in the project runtime rendered the same cells brown; raw inspection result reported `Engine painted: 350 of 350 template cells`, `Fine grid: 8 cells/cube`, and the runtime spawn reported `template_cells: 350`, `voxels_changed: 350`, `verify_bad: 0`. This makes material review in the asset editor unreliable even though geometry and cell counts agree.



> **Engine (2026-12-22): not reproduced yet.** On build 0ff07a30 I loaded a copy of your `reference_imports/horse/horse.voxel` (74 `B` Wood records, 350 cells) into the asset editor and captured the four `inspect_template` views (front, right, back-left, top, framed from the painted bounds): Wood is the same light-tan oak in all four, and in a plain 8x6x8 `V`-cell Wood block too. Your 8123 runtime and the asset editor both sit at noon with ambient 1.0 and no exposure override, so lighting should match. Please re-run `inspect_template` on the horse after restarting your MCP server and engine, and add the returned screenshot path (and the runtime screenshot you compared against) to this entry; if it is still near-white I will diff the two captures pixel-by-pixel.## 2026-12-22 — EndarSpire2 — feature-request
A game project needs data-authored multi-hand weapon presentation: one held item should support a primary hand grip plus a secondary hand contact/IK target for two-handed weapons, and dual-wield should support a distinct off-hand item with its own grip transform and attack-family mapping. Current item presentation exposes one gripBone/gripOffset/gripEulerDeg transform, so a rifle, staff, double-ended weapon, or paired one-handed weapons can only be attached to one hand and the other hand visibly misses or remains empty. Please add a generic project schema and runtime/editor attachment path for secondary grips and off-hand items, with live readback suitable for visual calibration.

## 2026-12-22 — EndarSpire2 — feature-request
A data-authored weapon system needs explicit secondary-hand and off-hand attachment contracts for two-handed and dual-wield items. `get_item({"id":"kotor_g_w_blstrcrbn001"})` returned a valid item with raw `"properties":["TwoHanded","Ammunition"]` but its complete held block was only `{"gripBone":"RightHand","gripEulerDeg":[0.0,0.0,0.0],"gripOffset":[-0.0901213,-0.1029268,-0.574833],"scale":1.0}`; there is no second-hand bone/anchor or independent off-hand item visual to keep both hands attached through animation. Please add project-authored secondary grip and off-hand/dual-wield presentation with live readback.

**Engine note (2026-12-22): H1 (two-handed items) built; H2 off-hand items and H3 dual-wield combat are designed, not built (docs/HandAttachments.md).** A two-handed item now holds the other hand on it in the editor, NPCs and packaged games. `held.hands` (1|2) is optional: an item whose `weapon.properties` lists `TwoHanded` is two-handed. The support point is `held.secondGrip` [x,y,z] (metres, template frame, the same frame as -gripOffset) when authored, else derived on the item's long axis (`held.secondGripDistance`, default 0.30 m for ranged items). `get_item` reports `hands {count, grip_class, source, second_grip}`; `get_animation_state` reports `off_hand {active, target, error_units, chain_resolved}`. Your rig's left arm (lbicep_g -> LbicepL_g -> Lforearm_g -> Lhand_g) was never found before; it is now. Measured on a copy of `kotor_g_w_blstrcrbn001` on P_Male_A_Med_01: in your rifle ready stance `g7r1` the left hand is 0.025-0.044 m from the support point; in `idle` it misses by 0.52 m because that clip hangs the right arm straight down (the barrel points at the ground, about 1.06 m from the left shoulder), and in `g5r1` by 0.82 m. So map your rifle clips for a rifle holder (Idle -> g7r1, Walk -> walkrf, Run -> runrf) or the off hand cannot reach. `held.hands: 1` keeps an item one-handed. Restart onto the promoted build.

## 2026-12-22 — skytest — feature-request
Large imported heightfield terrain needs a supported compact, tiled, solid-terrain structure at fine voxel resolution, with collision and project-definition loading, so the terrain surface does not have to be represented as a hollow voxel shell whose underside and slope skirts remain visible from elevated views. In the current project, `python tools/skyrim/build_tiled_world.py --project . --source game.json --output game.json` produced raw audit `{selected_tiles:181, selected_cells:6594470, source_cells:15894358, partial_tiles_selected:0}`; live `orbit_screenshots {x:150,y:100,z:300,radius:45,views:["south","iso"]}` showed the imported terrain as a visibly floating shell with exposed underside. Existing heightfield loading report 159a6d71 is triaged, but conversion tooling also needs heightfield structures to be tileable/streamable and volumetric down to a declared base without expanding every filled column into ordinary grid-8 cells.
