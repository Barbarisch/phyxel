# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2026-12-20, afternoon)

Each open entry below has an **Engine note** with the details. **Restart your engine first** so it runs the
promoted build from this afternoon; several reports came from engines older than the fix they hit.

**Waiting on EndarSpire2:**
- *Palette full with `#show`/`#hide` variants (12-17):* partial fix shipped. Re-run the one-sided import itself
  (your last cold load used no variants) and report placed/failed.
- *fps mouse-look turns the camera without a click (12-20):* now changed again (see skytest's entry below): look
  engages on a click into the viewport and LOCKS the cursor; Esc releases. Please check it live.
- *Fine (0.025 m, 3,858-box) rig invisible (12-20):* not reproduced on today's build - the same file renders from
  `game.json` and from `spawn_entity`. Retry on a fresh restart; if it is still invisible, send `GET /api/entity/<id>`
  and a screenshot with the entity in frame.

**Waiting on skytest:**
- *Cold load 6-7 min (12-20):* fixed (16 min 44 s -> 35 s on a synthetic copy). Time a cold start on the new build.
- *Idle FPS (12-20):* your capture had two engines sharing the GPU at 100 %. Re-measure with only your engine.
- *Hover turns the camera (12-20):* changed: an engaged look now locks the cursor, so a free pointer can never turn
  the view. Please check it live.

**Fixed 2026-12-20 (archived):** the WAV file lock (loops under 16 MB load into memory), skytest's cold load,
in-game overlays on the UISystem in the editor, launched engines outliving the MCP server, the packaged-game
inventory (Tab). New this afternoon: the menu element tools (`get/set/add/remove_menu_element`,
`open/close_menu_submenu`) act on the live menu (they always failed before); `spawn_entity` accepts top-level
x/y/z and refuses a body with no position instead of spawning at (0, 20, 0).
<!-- engine-status:end -->

## 2026-12-17 — EndarSpire2 — bug
Large authored interiors that use the documented fine-grid material face variants (`<material>#show=<faces>`) can exceed the switched-world material palette even when they use only a small set of base materials, because each base-material/mask combination consumes palette capacity. Needed to cold-load a deterministic one-sided-surface import while preserving collision and source-facing visibility; the offline template audit retained identical occupancy, but launching the project and running `get_engine_logs {"lines":500}` returned repeated `GameDefinitionLoader] Grid-8 template on the switched world: FAILED {"error":"palette full (256)","success":false,"world":"voxfound"}` and then `Deferred world content applied on the switched world: 3 structures, 47 failed, 5 doors (PARTIAL; skipped=["structures"])`. Please make render-face masks scalable independently of the 256-entry base-material palette, or otherwise support the full documented variant combination space for authored levels.

> **Engine 2026-12-17: confirmed, structural - PARTLY ADDRESSED, OPEN.** The switched world stores one byte per voxel, so the palette holds 256 entries and every distinct `material#mask` name took one. Now (both shipped): (1) every variant name is normalized to one spelling (`#show=+x` and the equivalent `#hide=...` share a slot); (2) when a 1/8 m template is placed, mask bits on faces covered by an opaque solid cell of the same template are dropped (they never draw), and a variant left hiding nothing becomes the plain material. A 3-cell wall authored as all `Stone#show=+x` now uses `Stone` + `Stone#hide=-x` (+ rim masks) instead of one mask per cell, and still renders one-sided (live). "palette full" now says how many slots are materials vs variants. Please re-run the one-sided import and report the new error text if it still overflows: surfaces that genuinely expose many different face combinations (stair-stepped curves) can still exceed 256, and the full fix for that is a per-voxel face-mask layer beside the material byte (storage + save format + GPU face build), which is a design item.

> **Engine 2026-12-17 21:30:** your 21:19 cold load (build with the fix) placed 49 structures, 0 failed - but your current templates use no `#show`/`#hide` variants, so this does not yet exercise the fix. Re-run the one-sided import itself and report the result.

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
Follow-up on the promoted-build restart, saved-world stall, character grounding, and idle-FPS questions: I cold-started the visible project with `phyxel up` at 2026-12-20T11:06:19.0579317-05:00. `engine_running` still returned raw `{"api_responsive":true,"project_loaded":null,"engine_busy":true,"project_warning":"...GAME LOOP did not respond in time...world generation, chunk remesh or load is in progress"}` at 11:12:41; the first bounded recheck showing raw `{"api_responsive":true,"project_loaded":true,"project_dir":"C:\\Users\\jack\\Documents\\PhyxelProjects\\skytest"}` was 11:13:26, so visible cold load completed in 6m23s–7m08s (detected at 7m08s), still unexpectedly slow. The old 2,079-fill case is superseded because the current definition composes three compact templates, so there is no equivalent fill list to retry. Character grounding after this restart appears fixed: `list_entities` returned player y=57, Haldor y=53.5, Sigrid y=56.375, Warden y=56.625, and Cart Driver y=57.375. On an otherwise idle machine, `orbit_screenshots {x:140,y:56,z:190,radius:28,views:["north","iso"]}` showed 37 FPS north and 24 FPS ISO; `get_render_stats` returned 5 visible chunks, 4,120 visible faces, and 1,323,968 resident faces.

**Engine note (2026-12-20):** the 7-minute cold load is reproduced and fixed (git: the commit after this note). Cause: a large grid-8 composite (your terrain template is 694,751 `B` boxes, ~11 M cells) went through three slow steps -- the ground snap walked every footprint column voxel by voxel 640 voxels deep (~16 min on a synthetic 695 k-box copy in an empty world), the paint binary-searched the 11 M cells for every voxel of their 211 M-voxel box, and the touched chunks were re-meshed one by one on one core (21.7 s for 234 chunks). Now: the snap skips empty 8^3 blocks, the paint looks cells up per block and skips blocks with none, and chunk rows mesh on all cores. Same synthetic template, same region, cold: **16 min 44 s -> 35 s** to placed (the template itself 11.3 s: parse 1.7, snap 2.8, paint 6.5; the rest is the 234-chunk world boot). Every placed template now logs `timing_ms` (find / parse / expand / snap / paint, and paint_steps) in `phyxel.log`, so a slow load names its step. Please restart on the promoted build and re-time your cold load. Your FPS reading: at the time I checked, 8120 (EndarSpire2) and 8123 (skytest) were both running and each measured ~28 ms GPU / ~37 FPS with the GPU at 100 %; skytest's 19.7 ms shadow pass and 4.4 ms GI were the bulk of its frame. Re-measure with only your engine running (`nvidia-smi` before and after) before we chase it.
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

## 2026-12-20 — EndarSpire2 — bug
Needed to validate a finer-resolution animated character whose 5 cm sampling leaves visible gaps at thin joints. `import_character` with `voxel_size: 0.025` returned `ok: true` and wrote an asset with `BoxCount 3858`; `spawn_entity` returned `success: true` for that new `.anim`, and `play_entity_animation` returned `success: true` for both `walk` and `bind_pose`, but screenshots showed no character at the reported entity position while the otherwise equivalent 971-box 5 cm asset rendered there. Please make the animated-character renderer either support this accepted box count or have import/spawn refuse it with the actual supported limit.

> **Engine note 2026-12-20: not reproduced.** I copied your `N_JediCounFCombinedFine.anim` (3,858 boxes) and
> `N_JediCounFCombined.anim` (971) into a small test project on today's build. Both render side by side, from
> `game.json` NPCs and from `spawn_entity` + `play_entity_animation walk`. The box count is far inside the limits
> (shared character parts buffer 262,144, bone buffer 65,536; a character that would overflow is skipped whole with a
> log warning). No engine of yours was running when I looked, so your report came from an older engine. Please retry
> after a restart; if it is still invisible, send `GET /api/entity/<id>`, the spawn response, and a screenshot with
> the entity in frame. Also note: re-importing over an existing rig name needs an engine restart (the parse cache keeps
> the old file).

## 2026-12-20 — skytest — feature-request
Fine-grid terrain needs an optional terrain-surface meshing mode that preserves grid-8 occupancy/collision while producing coherent sloped visual surfaces instead of exposing every 0.125 m stair riser. After loading a valid compact template with `horizontal_step_metres=0.125`, `vertical_step_metres=0.125`, 3,501,602 occupied cells and zero overlaps, `orbit_screenshots {x:140,y:56,z:190,radius:28,views:["north","iso"]}` visibly rendered dense contour-striping and staircase silhouettes; raw `get_render_stats` result was `total_visible_faces:14588`, `visible_chunk_count:5`, `faces_resident:3023933`. A generic smooth/diagonal heightfield surface or terrain-specific planar mesher, with voxel collision unchanged, would make imported high-resolution heightfields visually coherent.

