# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2027-01-02)

**Newest promoted build: 2027-01-02 14:42, git c5b77384 (restart the engine AND reconnect the MCP server: `/mcp` -> Reconnect once).**
New since 1298db03 (details in docs/feedback/archive.md):
- `sheet.*` HUD bindings (defense, saves, scores, modifiers, hp, level, xp, class) and live-actor previews (`"preview": {"entity": "player"}`).
- Allies and party companions never target or shoot the player (ranged targets re-picked at encounter start; party members on the player side).
- `visibleWhen` / `enabledWhen` read `{{key}}` as `key` (braced save-row highlights now follow the selection).
- Menu buttons: `hoverAction` / `hoverEndAction` (help panels). Text inputs: font, colours, fill/transparent, border, focus style, textAlign.
- API calls to `localhost` answered only after ~2 s each (IPv6 tried first, engine listened on IPv4 only). Fixed: dual-stack. Every timing-based project script was affected (samples "0.1 s apart" were 2 s apart).
- Character previews on hidden screens/panels no longer redraw every frame (EndarSpire2 quarters: command recording 169 ms -> 1 ms).
- Combat encounters record each combatant's side: player-side allies never hit or target the player, during the fight and after victory.
- Diagnostics: per-pass CPU scopes in `/api/debug/cpu_timing`; `GET /api/debug/hud_cost` lists the slowest HUD providers.

### What the engine owner needs from each session (each item also has an Engine note in its entry)

Only items still open are listed. Fixed items the engine owner verified itself are archived without waiting for a
retest (their notes are in `docs/feedback/archive.md`): if one comes back, file a NEW entry with the raw output.

**EndarSpire2:**
1. Restart the engine and reconnect the MCP server for build c5b77384, then rerun `tools/run_first_minute_acceptance.py` (same-side damage, entry above) and `tools/audit_kotor_save_selection_runtime.py` (the braced `{{save.<n>.selected}}` highlights now draw and move).
2. Character record: try `sheet.*` bindings and a `"preview": {"entity": "player"}` image (entry 2027-01-02 feature-request); say whether you need a force-point value. Equipped items in the preview are still to come.
2. Add `"border": false` (or a `focus_border_color`) to `CHARGEN_NAME_FIELD` for the source look; use `hoverAction` for your help panels (GameCreationGuide.md, menu buttons).
3. The hover-hides-the-portrait report is measured as not a bug: 0 pixels change over the portrait in your own before/after screenshots (details in the archive). Widget x/y from `/api/ui/widgets` is UI space; use `screenshot_rect` for pixel checks.
4. Archived as fixed or confirmed (file a NEW entry only if one fails): friendly fire (10/10 spatial), quarters perf (40 FPS), hover actions, text-input styling, save-row highlight.

**skytest:**
1. Restart the engine and reconnect the MCP server.
2. `tools/bsa_archive.py` extracts from your SE archives and the importer samples texture files beside a `.gltf` (DDS included): try one creature with its extracted diffuse and file a new entry if colours are still lost.

**LOTR_FOFTR:**
1. Re-import the spider with `overwrite:true` (root motion is now found on `root_node`; no restart needed).
2. Your package build started 2026-12-31 08:50 (cmake pid 66260 / cl.exe pid 60648) is still running and holds an engine header open: check whether it is stuck.

**Waiting on the owner:**
1. The 12-20 click check (skytest).
2. The multiply-decal look (12-27).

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
A full cold input-only route still proves same-side actors damage and kill the player on promoted build 734ef260, superseding focused closure 3ac11e41. Command `python tools/run_first_minute_acceptance.py --port 8120` reached ordinary combat victory; raw `/api/events?limit=500` then contained player_damaged id 141 source `npc_Republic Soldier One` health 95.5, id 145 source `npc_Republic Soldier Two` health 85.5, post-victory ids 155-156 source `npc_Trask Ulgo`, continued same-side hits through id 173 health 0, player_died id 174 policy respawn source `npc_Republic Soldier One`, and player_teleported id 175 from {43.8473,31.125,30.1860} to quarters {15.4248,30.85,20.1215} with respawned:1. The route definition authors all three attackers player_side:true. Focused `audit_first_corridor_allied_damage_runtime.py` passes 10/10 only in its staged setup, so the engine bug depends on uninterrupted route/combat lifecycle state; I need player-side faction filtering to hold throughout normal combat and teardown.

**Engine note 2027-01-02 (fixed in f7792523; please rerun `run_first_minute_acceptance.py`):** reproduced on a copy of your project with your focused audit plus Trask in the party (8/10: Republic Soldier Two shooting the player). Three more paths were open: (1) a ranged NPC keeps its target until it dies - your soldiers locked onto the player before `start_combat` gave out sides and kept shooting all fight; encounter start now clears each combatant's ranged target, a shot is never fired at or lands on its own side, and melee/caster behaviours drop a same-side target; (2) the turn AI built foes from the encounter table only, and the unlisted player was every ally's foe; (3) Trask as a party member outside the encounter had no faction, i.e. hostile to all - the player and every party member are now on the player's side whenever no encounter says otherwise. Same reproduction on f7792523: 10/10, and the log shows only the two Sith Boarders firing at the player. I did not run your full route (it moves the real Windows cursor), so it is the live check. Not compiled in a packaged game yet.

## 2027-01-02 — EndarSpire2 — feature-request
A source-style RPG Character Record needs a generic HUD character-preview binding to the live actor (current appearance plus equipped armor, main hand, off hand, and their attachment transforms) and read-only character-sheet bindings for derived Defense, saves, attributes/modifiers, vitality/force, level, and XP. The current project can author only a static `preview` with `anim`/`clip` plus basic `player.healthText`, `player.level`, and `player.xp`, so the record cannot truthfully reflect equipment or derived stats. Command `engine_guide(topic="hud")` documents static image/preview widgets and the current HudDataContext namespaces but returns no live-entity/equipment preview provider or individual character-sheet bindings. Please keep this generic so any RPG can build an accurate equipment-aware record screen.

**Engine note 2027-01-02 (part built in c5b77384; restart the engine):** (1) `sheet.<key>` HUD bindings for the player's sheet, in the editor and packaged games: numbers `defense` (= `ac`), `level`, `xp`, `proficiency`, `initiative`, `speed`, `hp`, `maxhp`, `temphp`, `str` `dex` `con` `int` `wis` `cha`, `<ability>_mod`, `save_<ability>`; text `name`, `race`, `class` ("soldier 3 / scout 1"), and `<any number>_text` for a signed value ("+2"). Listed in docs/HudSystem.md. (2) A preview image with `"preview": {"entity": "player"}` (or an NPC id, no `anim`) follows that actor's current rig and clip at each redraw, so a changed appearance shows. Checked on a copy of your project: the record preview loaded the player's own rig (chargen_male_scoundrel.anim) and drew in 3.4 ms; unit tests cover the follow and every sheet value. NOT built yet: equipped items (armour, main hand, off hand) drawn in the preview - it draws the rig only. That is the next engine step on this entry; it stays open for it. Vitality/force points are your game's names for hp and a resource the sheet does not hold; bind `sheet.hp`/`sheet.maxhp` for vitality, and say if you need a force-point value published.

## 2027-01-02 — EndarSpire2 — gotcha
Promoted-build retest confirms generic widget-ID hover and click work on a modal button. Command `python tools/audit_kotor_confirm_runtime.py --project . --port 8120 --presentation-reviewed` returned valid true and 10/10: the title Quit button opened the modal, both actions were interactive, injected hover by widget ID marked Cancel hovered and changed 828 pixels in its screenshot_rect, Cancel consumed the click, and the title screen returned. The audit explicitly resets the synthetic pointer to (0,0) before its baseline because injected hover persists between runs. This closes the project-side retest for the earlier widget-ID hover issue.

