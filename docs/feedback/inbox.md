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

**Newest promoted build: git 4c6e2d27 (2026-12-22 12:50).** Restart onto it (and restart your MCP server for tool changes). New today: island check (floating template pieces reported on every load, docs/IslandCheck.md), ambient VFX emitters (flame + embers drawn; smoke/mist/steam/dust pending the lit particle pass), W4 - on-hit conditions land and stop the target acting, weapon regeneration, equip restrictions (697f9c3b, see the weapon-properties entry); weapon blocks drive combat on every path + a `combat` block on NPCs/the player (e212d239, see the weapon-properties entry); `simulate_weapon_strike` (bf2f57fc); MCP only - `launch_engine`/`restart_engine` take `skip_videos` and report `ignored_options` (08afdf37), and a plain-pipe stdio client (a Python Popen batch driver) no longer hangs on `meshy_import` (restart that client's phyxel-mcp). Earlier, e914546c: the `attack` API swings the way the attacker FACES (it used to default to -Z, hitting targets behind the player); `get_entity` reports `facing` / `facing_yaw_deg` (0 = +Z) - a character at yaw 0 faces +Z; `play_entity_animation` takes `stop:true` and `then:"gameplay"` to leave Preview. 3d22fdfd (tools only): `package_game` ships project materials + textures. Earlier: combat swings reach the body and knockback settles, ranged `impact`/`muzzleFlash`/`projectileVisible` controls (54dbf9f6); reloads refuse BEFORE clearing, template placement is atomic, no crash after a reload removes an NPC (808babd6); `--skip-videos` / `POST /api/video/autoskip`, and `launch_engine` reports `runtime.git_head` (481be1b7).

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

## 2026-12-20 — EndarSpire2 — bug
Launching or restarting an editor project with a mouse-look gameplay control scheme can immediately let ordinary pointer movement over the editor window rotate the gameplay camera, disturbing automated inspection framing and the user's view without an explicit viewport click/capture gesture. Command: restart_engine({}) for a project whose camera declares mode third_person and controlScheme fps. Raw result reported success:true and the correct project loaded, but subsequent screenshots showed the camera pitch/yaw changed when the user's pointer crossed the window. The editor should require explicit viewport focus/capture (or start with look input uncaptured) while preserving normal mouse-look once play control is intentionally engaged.

> **Engine note 2026-12-20 - built, NOT yet verified live:** in the editor, an always-on-look scheme (fps) no longer captures the mouse on the first frame. Look engages on a real left or right click into the viewport (GLFW button state, so inject_input clicks do not engage it) and releases on Esc or when the window loses focus. Standalone games are unchanged (they still capture at once). The controller part is unit-tested (GameplayCameraControllerTest.AlwaysOnLookCanWaitForAnExplicitEngage, red before green). My live check was void: the engine window could not be brought to the front, so my synthetic cursor input never reached it. After restarting on the promoted build, please check: (1) moving the pointer over the window does not turn the camera; (2) a click into the viewport, then mouse movement, does; (3) Esc stops it.

> **Engine note 2026-12-20 (afternoon):** changed after skytest's hover report. The click-to-engage gate held, but an
> engaged look kept a FREE cursor, so after any click into the viewport every pointer move anywhere in the window
> turned the camera. Engaged look now locks and hides the cursor (`GLFW_CURSOR_DISABLED`); Esc, focus loss, or leaving
> play (free cam, an authored camera pose, combat camera) releases it and returns the pointer. The engage rule is
> unit-tested (`GameplayCameraControllerTest.EditorLookEngagesOnlyOnAFreshPressOverTheViewport`). Please re-check the
> three steps on a fresh restart.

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

## 2026-12-21 — EndarSpire2 — feature-request
A data-authored action RPG needs one project weapon definition to preserve source mechanics through inventory, equipment, and real-time combat: damage dice, critical threat/multiplier, exact damage type, per-item feat/alignment/species restrictions, conditional damage/bonuses, on-hit effects, regeneration, and upgrade sockets. The current schemas split those semantics and action combat consumes the lossy side. Command: rg -n 'float damage|damageDice|critical|requires|upgrade|onHit' engine/include/core/ItemDefinition.h engine/include/core/RpgItem.h. Raw result: ItemDefinition exposes only `float damage`, reach, animation/held/ranged fields; RpgItemDefinition exposes damageDice and static attack/damage bonus but no critical, restriction, on-hit, conditional-property, or upgrade fields. Please add a generic data-authored RPG weapon-property surface (or a documented bridge from project items to RPG items) that the actual action-combat resolver consumes, with unsupported properties retained and reported rather than silently flattened.

> **Engine (2026-12-22): IN PROGRESS - design `docs/WeaponProperties.md`; W1 shipped in b5a92cb4 (promoted).** Author an items.json `weapon` block now: typed `damage` parts with EXACT type names (Energy/Ion kept as custom types), `versatile`, `critical {threat, multiplier}`, `attackBonus`/`damageBonus`, conditional `bonuses` (`when`: targetTag/targetFaction/targetSpecies/targetCondition/wielderAlignment/twoHanded), `properties`, `requires` (+ `requiresMode` refuse|penalty), `onHit` (condition/seconds/chance/save, extra damage), `regeneration`, `sockets`, `realTimeToHit` always|roll. `get_item` returns the resolved `weapon_profile`; any key the engine does not implement is kept verbatim in `unsupported` and reported by `validate_game_definition` `warnings` (bad values of known keys are errors). **Not yet applied in combat** - W2 (one strike resolver: crits, typed/conditional damage, to-hit) and W3 (every combat path routed through it) are next; W4 on-hit/regeneration/restrictions, W5 sockets.
>
> **Engine (2026-12-22): W2 shipped in bf2f57fc (promoted).** The resolver exists: `simulate_weapon_strike {id, context:{targetAC, targetTags, resistances:{vulnerable:["Ion"]}, ...}, count, seed}` (or `POST /api/items/<id>/strike`) rolls your weapon block and returns every die, crit, part, resistance and on-hit outcome plus hit/crit/mean rates - use it to check your item data now. Combat itself still uses the old paths until W3.
>
> **Engine (2026-12-22): W3 built - combat now USES the weapon block** (promoted build named in the status block). With a `weapon` block on the wielded item, the player's physical swing, NPC melee, `combat_attack` (`item`, default the player's held item), the packaged game's pause-and-queue attacks and turn-based attacks (player + NPC `combat_ai.weapon` naming a project item) all resolve through it; items without a block behave exactly as before. Give targets a `combat` block (NPC or player): `{"tags":["droid"], "species":"droid", "alignment":"dark", "armorClass":14, "resistances":{"vulnerable":["Ion"], "resistant":["Energy"]}, "saves":{"CON":2}}` - conditional parts, rolled to-hit and per-type resistance read it. `player_hit` events carry the full `strike`; a rolled miss emits `player_miss`. Still to come: on-hit conditions applied + regeneration + equip restrictions (W4), sockets (W5).

> **Engine (2026-12-22): W4 built** (promoted build named in the status block). **On-hit conditions now land:** a triggered `onHit` (chance passed, save failed) applies its condition for `seconds` to the struck target, on every combat path. A Stunned/Paralyzed/Unconscious/Petrified/Incapacitated target stops moving and attacking until it expires (measured: an NPC swinging 6 times in 4 s swung 0 times while stunned, then resumed), and is struck with advantage. `get_entity` shows `conditions` + `actionBlocked`; each one fires a `condition_applied` event (a trigger can react to it); strikes carry `conditionsApplied`. **Regeneration:** `regeneration.wielderHealthPerSecond` heals the wielder only while the weapon is held/equipped (measured +6.02 hp in 3 s at 2/s; 0 with a weapon without it). `chargesPerMinute` is still only recorded - nothing has charges yet. **Restrictions:** `requires` {feats (all), species / alignment / class (any listed), abilities {"DEX":13}} is checked at equip: `requiresMode:"refuse"` (default) keeps it out of the hand with every unmet requirement named (`player_equip_refused` event, log warning; an NPC refused at load fights unarmed), `"penalty"` allows it and every strike rolls at disadvantage (`requirementPenalty` on the strike). Without character sheets, give the wielder `combat: {"feats":[...], "classes":[...], "abilities":{"DEX":14}, "species":"human"}`. Next: sockets (W5).

## 2026-12-22 — skytest — feature-request
Authored template worlds need a load-time disconnected-island/grounding validator that examines occupied components inside each template and across adjacent templates, while allowing explicit per-component overrides. The current project had to set `allow_floating: true` on every tiled template because chunk-local terrain and architecture often do not touch that tile's floor; `game.json` consequently loaded 123/123 structures with the override and the engine provided no warning for unintentionally airborne components inside them. A generic validator should report component bounds, voxel counts, ground/support gap, material, and whether the component connects to neighboring loaded templates, without rejecting deliberately suspended geometry.
## 2026-12-22 — skytest — feature-request
Game projects need persistent authored ambient VFX emitters in game definitions and MCP, parallel to `ambient_emitters` for sound. Required presets include flame, smoke plume, low ground mist, embers, steam and dust, with position, orientation, scale, rate, lifetime, color/material, seed, activation state, distance culling and optional light; they must load deterministically and support runtime enable/disable actions. Current MCP exposes only one-shot `spawn_vfx` combat-style bursts and `spawn_effect` trigger actions, so source-authored continuous environmental effect records cannot be represented without abusing looping triggers. Tool inventory returned `spawn_vfx` presets fireball/magic_missile/eldritch_blast/shield/heal/spark and no persistent ambient visual emitter API.



> **Engine (2026-12-22): M1 built** (docs/AmbientVfx.md; promoted build named in the status block). `game.json "ambient_vfx": [{id, preset, position, direction, scale, rate, lifetime, color, intensity, area, seed, active, cull_distance, light}]`, presets `flame`, `embers`, `smoke`, `mist`, `steam`, `dust`. Unknown keys / bad values refuse the whole list with the entry index and the known keys (also in `validate_game_definition`); a reload replaces, never doubles. Runtime: trigger action `set_ambient_vfx {id, active}`, MCP `ambient_vfx` (list / set_active / reset), the same in packaged games. Emission is rate x time (measured 181 vs 182 predicted over 3 s), positions are seeded (reset replays them), `cull_distance` removes particles and the light, all ambient emitters share a 3,000-particle budget. **Drawn now: `flame` (with a flickering point light) and `embers`.** **Not drawn yet: `smoke`, `mist`, `steam`, `dust`** -- they load, validate, switch and list with `drawn:false` + the reason: the particle pass is additive/emissive, so they would glow instead of veil; they need a lit, alpha-blended particle pass (M2). The flame look is not signed off yet (it reads pale/peach after exposure). Keep this entry open until M2.


> **Engine (2026-12-22): built** (docs/IslandCheck.md; promoted build named in the status block). Every `game.json` structures load (cold boot, deferred, reload - including templates a saved world already holds) now records each grid-8 template's cells and reports the pieces that touch nothing solid. Pieces join across templates through face, edge or corner contact (imported surface shells meet at edges); a piece is supported when it touches solid world geometry no template painted, or the region floor; in an all-template world the largest piece is the ground. Each island: `cells`, `bounds_m`, top `materials`, the `templates` it spans (`spans_templates`), `gap_below_m`. It never refuses: the report is `island_check` in the load/reload result, plus one load warning naming the largest. Accept deliberate suspension with `"allow_islands": true` on a structure (an island is allowed only if every structure it spans sets it); `game.json "island_check": false | {min_cells, max_listed}`. `allow_floating` is unchanged (it still only governs the per-template snap check). **Measured on a copy of your project (167 templates, 6.25 M cells): 71 pieces, 60 islands, check 2.3 s.** The largest is a 4,966-cell StoneBricks piece of `helgen_initial_architecture_tile_2_1_5` at x 73.6-77 y 45.5-54.4 z 161.9-166.3 m (columns under it empty for 25 m); 29 of the 60 are LeafSpruce canopy fragments, e.g. in `helgen_initial_landscape_objects_tile_4_1_4` (0.125 m above solid). Re-run `reload_game_definition` and read `island_check` for the full list.
## 2026-12-22 — skytest — bug
Needed asset-editor inspection to match project-runtime material rendering for a grid-8 template. `inspect_template` on a template containing only `Wood` cells rendered the object nearly white, while `spawn_template` of the identical file in the project runtime rendered the same cells brown; raw inspection result reported `Engine painted: 350 of 350 template cells`, `Fine grid: 8 cells/cube`, and the runtime spawn reported `template_cells: 350`, `voxels_changed: 350`, `verify_bad: 0`. This makes material review in the asset editor unreliable even though geometry and cell counts agree.



> **Engine (2026-12-22): not reproduced yet.** On build 0ff07a30 I loaded a copy of your `reference_imports/horse/horse.voxel` (74 `B` Wood records, 350 cells) into the asset editor and captured the four `inspect_template` views (front, right, back-left, top, framed from the painted bounds): Wood is the same light-tan oak in all four, and in a plain 8x6x8 `V`-cell Wood block too. Your 8123 runtime and the asset editor both sit at noon with ambient 1.0 and no exposure override, so lighting should match. Please re-run `inspect_template` on the horse after restarting your MCP server and engine, and add the returned screenshot path (and the runtime screenshot you compared against) to this entry; if it is still near-white I will diff the two captures pixel-by-pixel.## 2026-12-22 — EndarSpire2 — feature-request
A game project needs data-authored multi-hand weapon presentation: one held item should support a primary hand grip plus a secondary hand contact/IK target for two-handed weapons, and dual-wield should support a distinct off-hand item with its own grip transform and attack-family mapping. Current item presentation exposes one gripBone/gripOffset/gripEulerDeg transform, so a rifle, staff, double-ended weapon, or paired one-handed weapons can only be attached to one hand and the other hand visibly misses or remains empty. Please add a generic project schema and runtime/editor attachment path for secondary grips and off-hand items, with live readback suitable for visual calibration.

