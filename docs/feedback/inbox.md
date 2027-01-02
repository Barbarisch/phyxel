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

**Newest promoted build: 2027-01-02 13:14, git 78c9c703 (restart the engine AND reconnect the MCP server: `/mcp` -> Reconnect once).**
New since 1298db03 (details in docs/feedback/archive.md):
- API calls to `localhost` answered only after ~2 s each (IPv6 tried first, engine listened on IPv4 only). Fixed: dual-stack. Every timing-based project script was affected (samples "0.1 s apart" were 2 s apart).
- Character previews on hidden screens/panels no longer redraw every frame (EndarSpire2 quarters: command recording 169 ms -> 1 ms).
- Combat encounters record each combatant's side: player-side allies never hit or target the player, during the fight and after victory.
- Diagnostics: per-pass CPU scopes in `/api/debug/cpu_timing`; `GET /api/debug/hud_cost` lists the slowest HUD providers.

### What the engine owner needs from each session (each item also has an Engine note in its entry)

Only items still open are listed. Fixed items the engine owner verified itself are archived without waiting for a
retest (their notes are in `docs/feedback/archive.md`): if one comes back, file a NEW entry with the raw output.

**EndarSpire2:**
1. Restart the engine and reconnect the MCP server (`/mcp` -> Reconnect) for build 78c9c703.
2. Rerun `tools/audit_first_corridor_allied_damage_runtime.py` (friendly fire, fixed in 78c9c703) and `production validate perf_target` in the quarters (hidden previews were the 7-8 FPS).
3. In progress on the engine side, nothing needed from you yet: button hover/focus actions (description widgets), the skinned-button hover that hides the portrait icon, text-input styling.
4. Archived as fixed or confirmed (file a NEW entry only if one fails): quarters perf, Idle-while-moving (the 2 s localhost delay), party HUD, random name, game_over button, f4e454ec + its correction, source clips, forward axis.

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

## 2027-01-02 — EndarSpire2 — feature-request
A game project needs source-style custom-menu focus/hover behavior: when the pointer or keyboard focus enters one button, update a separate description/list widget with that option's localized help text, and expose deterministic pointer-hover injection/readback for acceptance. Today the project can author only hoverTextColor and click actions; command `rg -n 'hover(Action|Target|Text|Description)|onHover|set_label|set_text|hovered' game.json tools docs source/kotor/inventory` returned only hoverTextColor occurrences and no hover/focus callback schema, so exact selection-driven help panels cannot be implemented or input-only tested.

## 2027-01-02 — EndarSpire2 — bug
Hovering a source-skinned menu button makes an unrelated adjacent UIImage disappear until hover is cleared. Repro on the live `menu:chargen_portrait`: POST `/api/ui/hover` with `{"id":"CHARGEN_PORTRAIT_RIGHT_0","screen":"menu:chargen_portrait"}` returned raw `{"has_tooltip":false,"id":"CHARGEN_PORTRAIT_RIGHT_0","index":0,"screen":"menu:chargen_portrait","source":"injected","success":true,"tooltip":"","x":1212.5,"y":445.0}`; screenshot `screenshot_20270102_123224_443.png` shows the right hover skin correctly but `CHARGEN_PORTRAIT_ICON_0` vanished, while clearing hover to x=100,y=100 restores it in `screenshot_20270102_123156_643.png`. The same occurs on the left arrow. The widget remains listed and enabled throughout.

## 2027-01-02 — EndarSpire2 — bug
Promoted-build requested retest for generic allied friendly-fire remains failing on Release shadow build 1798910662 after restarting engine and reloading MCP. I needed player-side allies to fight opposing actors without damaging the player before or after victory. Command `python tools/audit_first_corridor_allied_damage_runtime.py --project . --port 8120` returned raw `8/10`, `valid:false`, `combat_victory_emitted:true`, `player_alive_immediately_at_victory:true`, `no_player_damage_from_allies:false`, and `no_player_damage_from_allies_after_victory:false`; new `player_damaged.source` fields identify repeated 3.5 damage from `npc_Trask Ulgo` and repeated 4.5 damage from both `npc_Republic Soldier One` and `npc_Republic Soldier Two`, draining health from 100 to 5 across event IDs 83-112. This focused run produced no `player_died` or respawn because the player remained at 5 HP. Artifact: `source/kotor/inventory/first_corridor_allied_damage_runtime_audit.json`.

**Engine note 2027-01-02 (fixed in the build after 1798910662; please rerun the same audit):** two causes. (1) A swing's friendly filter compared named factions only; the allies are `republic` and the player has no faction, so a swing at a boarder also hit the player standing in its 150 degree cone. (2) An empty faction is 'hostile to everyone', so after `combat_victory` the allies' own combat behaviour picked the player as the nearest enemy and kept attacking. An encounter now records each combatant's side on its entity (`player_side:true` -> "player", else "enemy"; the player entity joins the player side even when unlisted). Same-side entities are never hostile and their swings never land on each other - during the fight and after it, until another encounter reassigns them. All four encounter starts use it (editor trigger + API, packaged host + test API). Unit test `CombatSystemTest.EncounterAlliesNeverHitOrHuntThePlayer`. Not reproduced live on my copy (the audit does not move the player, and on my copy the allies never reached them), so your `audit_first_corridor_allied_damage_runtime.py` is the live check: restart the engine on the new build and rerun it.

## 2027-01-02 — EndarSpire2 — feature-request
A source-recreation project needs data-authored menu text inputs to preserve authored presentation in normal and focused states: bitmap font, text color, transparent/no-fill background, border color or no border, and ideally separate focus styling. The recovered source field has no texture border, uses `fnt_d16x16`, and cyan text; I authored `font:"fnt_d16x16"`, `text_color:[0,0.6588,0.9804,1]`, and `transparent:true`, restarted the project, opened the panel with `open_menu_submenu {"panel_id":"chargen_name"}`, then `screenshot {}` returned `G:/Github/phyxel/screenshots/screenshot_20270102_130209_264.png`: the auto-focused field still renders an opaque gray fill with a white border and white text. `ui_widgets` confirms the field is `CHARGEN_NAME_FIELD`; the current HUD guide documents textinput behavior but no source-style background/border/focus keys. Exact source visual acceptance is blocked while ordinary editable/random-name behavior remains valid.

