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

**Newest promoted build: 2027-01-02 11:40, git 1298db03 (restart the engine AND reconnect the MCP server: `/mcp` -> Reconnect once).**
New since 77a1d3d0 (details in docs/feedback/archive.md):
- `player_damaged` {amount, source, health, max_health} on every hit; `player_died` carries `source` (the last attacker, or "kill").
- `spawn_entity` animated no longer takes over the controlled player; `update_entity` rotation turns an animated body / NPC.
- Menu scenes: closing the loading screen no longer shows every menu panel; a game's own HUD panels read as HUD in screen_state.
- An editor on a non-default port logs to `phyxel_<port>.log` (`get_engine_logs` reads it).
- Settings `tutorials`, `subtitles`, `hideUnusableEquipment`; `setting.<key>` HUD values + game.json `settingDefaults`; item `usableWhen`.
- `reload_mcp_tools` reloads the helper modules too (the old server kept running old import code).

### What the engine owner needs from each session (each item also has an Engine note in its entry)

Only items still open are listed. Fixed items the engine owner verified itself are archived without waiting for a
retest (their notes are in `docs/feedback/archive.md`): if one comes back, file a NEW entry with the raw output.

**EndarSpire2:**
1. Restart the engine and reconnect the MCP server (`/mcp` -> Reconnect) for build 1298db03.
2. The post-victory "reset" (8c48e4bc) was a real death 23 s after victory plus the normal respawn: your own events.json shows `player_died`. Re-run your acceptance and read the new `player_damaged` / `player_died.source` events to see who kills the player. On a copy of your project two Sith boarders hit the player during the battle intro, before `start_combat`.
3. Nothing needed yet on the 7-8 FPS quarters (command recording 114-117 ms, fbaa7bae): it is next on the engine list.
4. Archived as fixed or measured here (file a NEW entry only if one fails): forward axis (your live bones face +Z), rest_facing (reconnect once), Idle-while-moving (not reproduced with your rig), spawn_entity probe hijack, entity rotation, readback divergence, every-menu-panel-visible, lost HUD, options screen, owner fade (not reproduced; send `GET /api/camera` if it recurs).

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
Requested sole-renderer performance retest for fd58367d/fc9b3914 on promoted Release-1798906085: process inspection showed exactly one `phyxel.exe` (PID 32860, this project). `get_render_stats {}` at the authored quarters pose proves visibility fixes are active (`portal_rooms_visible:2`, `portal_clusters_culled:7040`, `portal_oit_clusters_culled:172`, opaque faces 5018, OIT faces 2074, draw_commands 117), but `production {op:"validate",milestone:"perf_target"}` returned raw `ok:false`, `median 8 / min 8 / max 8 FPS over 12 samples, 3.0 s window after 5.0 s settle; target 30`. Five steady `engine_timing {}` samples were 7.38-7.80 FPS with CPU frame 128-136 ms, GPU reported frame 128-136 ms (`gpu_frame_ms` 51-57 ms), and `commandRecordTime` 113.7-117.0 ms. OIT culling is no longer the missing feature, but this generic large-interior command-record/frame cost remains a hard runtime blocker.

