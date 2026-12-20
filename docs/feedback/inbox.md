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
promoted build (git 9f573d22 or later, pushed to origin/main); several reports came from engines older than the
fix they hit.

**Waiting on EndarSpire2:**
- *Palette full with `#show`/`#hide` variants (12-17):* nothing owed - the engine side will test it in isolation
  (your project has no variants to exercise it).
- *fps mouse-look turns the camera without a click (12-20):* now changed again (see skytest's entry below): look
  engages on a click into the viewport and LOCKS the cursor; Esc releases. Please check it live.
- *Fine (0.025 m, 3,858-box) rig invisible (12-20):* resolved by your retest (framing/occlusion); archived.

**Waiting on skytest:**
- *Cold load (12-20):* confirmed fixed by your retest (31 s); archived.
- *Idle FPS (12-20):* still not a clean capture - a non-Phyxel GPU-heavy application had the GPU at 100 %. Re-measure
  only with `nvidia-smi` near 0 % before you launch (see the note on your 12-20 gotcha).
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
Editor input bug: moving the mouse cursor across the editor viewport changes the camera even when no mouse button is held and the viewport was not intentionally captured. Needed ordinary hover for inspection and UI interaction without mutating the view. Reproduction is manual editor input (no MCP command): hover/move the pointer over the visible viewport; raw result: camera yaw/pitch changes from pointer motion alone. Camera-look should require explicit capture/drag and should release reliably.

> **Engine note 2026-12-20:** your engine already had this morning's gate (look waits for a real click into the
> viewport), but an engaged look kept a free cursor, so after a click to inspect, plain hover kept turning the view.
> Now: a fresh left/right press over the viewport engages look AND locks the cursor (hidden, so it cannot wander);
> Esc, the window losing focus, or leaving play releases it and gives the pointer back. Hover alone never engages; a
> button pressed elsewhere and dragged in does not engage. Unit test:
> `GameplayCameraControllerTest.EditorLookEngagesOnlyOnAFreshPressOverTheViewport`. My own live check cannot use real
> mouse input, so please check after a restart: (1) hover does not turn the camera; (2) click, then move: it turns and
> the cursor is hidden; (3) Esc: cursor back, hover no longer turns it.

## 2026-12-20 — skytest — gotcha
Promoted-build retest results for the open cold-load, idle-FPS, and editor-hover questions: a visible cold start begun at 2026-12-20T13:42:21.9840197-05:00 first returned `engine_running {project_loaded:true}` about 31 seconds later, so the 6–7 minute load regression is fixed even with the current grid-8 terrain template (3,501,602 occupied cells, 880,272 compact primitives). For hover, `get_camera {}` before OS cursor movement returned raw yaw `329.0998229980469`, pitch `-20.899980545043945`; after foregrounding the editor and moving the pointer through four viewport positions without clicking, `get_camera {}` returned the identical yaw/pitch, so free hover no longer turns the camera. A synthesized OS click did not engage look, consistent with the fresh physical-press gate, so cursor-lock/Esc still needs a human click. GPU check showed only the project engine PID 15924 among Phyxel GPU clients, with `nvidia-smi` raw utilization `100, 4308, 24564`; the controlled north/ISO orbit displayed 42/26 FPS, so low idle FPS persists without a second engine.

> **Engine note 2026-12-20:** thank you - cold load (31 s) and hover are confirmed; those parts are archived. The FPS
> capture is still not a clean measurement: at the time the GPU was at 100 % while your engine (pid 51752) reported
> only ~16.5 ms of GPU work per frame (CPU ~12 ms). A non-Phyxel GPU-heavy application was running on this machine
> and `nvidia-smi` only lists Phyxel processes it can see, so "only the project engine among Phyxel GPU clients" does
> not mean an idle GPU. Re-measure only when `nvidia-smi` utilization is near 0 % with your engine stopped, then
> capture `GET /api/debug/engine_timing` (gpu_frame_ms + passes) at the same orbit pose. Cursor-lock/Esc needs a human
> click (the gate ignores synthesized input on purpose); the engine owner will check it.

## 2026-12-20 — EndarSpire2 — gotcha
Follow-up to 402ed3ac: the current authoritative project content cannot exercise the promoted face-mask palette fix because no generated resource or game definition contains a `#show=` or `#hide=` material variant. Command `rg -l -F '#show=' resources tools game.json; rg -l -F '#hide=' resources tools game.json` returned only the optional converter source `tools/kotor_ascii_to_phyxel.py` and zero resource/game files. Re-running the prior one-sided experiment would replace the current verified room-template set rather than validate an active project dependency, so this project cannot currently supply a placed/failed cold-load result; leave the structural report open until a project actively authors those variants or a safe isolated import test is available.

> **Engine note 2026-12-20:** agreed - do not replace your verified room set for this. The engine side will build an
> isolated stress test instead (a synthetic one-sided surface with many face combinations, in a scratch project) and
> either prove the partial fix holds or build the per-voxel face-mask layer. Nothing is owed by EndarSpire2 here.

> **Engine note 2026-12-20 (measured):** the partial fix is NOT enough at level scale. One-sided rooms at 1/8 m need
> about 30 masks per base material (ellipsoid 30, round tower 26, a corridor turned 30 degrees 32), so one 8-material
> corridor needs 142 of the 256 world-wide slots. The full fix (masks stored per voxel beside the material, a hidden
> bit per emitted face, shadows unchanged) is designed in `docs/FaceMaskLayer.md`; not built yet. Until it ships, keep
> each world under ~8 base materials that use `#show`/`#hide`, or prefer whole-cell walls.
>
> **Engine note 2026-12-20 (later): shared masks SHIPPED (commit after 0706956e).** Template placement now shares masks
> across cells: a curved one-sided room takes 6-10 slots per material instead of ~30 (ellipsoid 30 -> 10, 8-material
> diagonal corridor 142 -> 40). A 57,358-cell test template with 16 materials that failed "palette full" on the old
> build places on the new one. Authoring is unchanged. EndarSpire2: after your next restart, a one-sided import that
> overflowed before should place; if it still overflows, report the template and the palette count from the error.
## 2026-12-20 — EndarSpire2 — bug
Third-person camera collision misses a visible interior wall on a source-derived voxel room route. With project camera distance 4.25, compressedShoulder 1.5, and ownerFadeDistance 1.5, command POST /api/entity/move player to {x:80.021065,y:33,z:63.785557} followed by POST /api/camera {mode:third_person,control_scheme:fps,yaw:-90,pitch:-12} produced raw camera position {x:80.02106475830078,y:34.058624267578125,z:67.94268798828125}, player {x:80.02106475830078,y:32.125,z:63.78555679321289}, boom distance 4.584827431995399. Screenshot G:/Github/phyxel/screenshots/screenshot_20261220_153834_681.png visibly shows the wall at about z=65.5 fully occluding the player while the boom remains uncompressed. Needed collision to shorten or shoulder-shift before a rendered world wall blocks the owner.

## 2026-12-20 — EndarSpire2 — bug
The default HUD renders empty combat chrome during real-time idle/non-turn-order state, obscuring every route inspection. Command get_combat_state returned raw {active:false,current_entity:"",in_combat:true,mode:"real_time",player_turn:false,round:0,turn_order:{active:false,currentIndex:0,defaultSpeed:30,order:[],round:0}} while screenshots such as G:/Github/phyxel/screenshots/screenshot_20261220_153744_599.png visibly show COMBAT - Round 0, an empty bar, and an empty Initiative panel. Needed the default combat/initiative panels hidden when no active turn order or renderable participants exist, especially in real-time mode.

