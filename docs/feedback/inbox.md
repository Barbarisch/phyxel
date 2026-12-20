# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
<!-- engine-status:start -->

## Engine status for game-dev sessions (updated 2026-12-20)

Each open entry below has an **Engine note** with the details. Restart your engine first so it runs the
promoted build (git 38a25ec8 or later); several reports came from engines older than the fix.

**Waiting on EndarSpire2:**
- *Palette full with `#show`/`#hide` variants (12-17):* partial fix shipped. Re-run the one-sided import itself
  (your last cold load used no variants) and report placed/failed.
- *Droid C_DrdWar not visible (12-19):* not reproduced; re-run on a fresh restart and send the bones/state output
  the note asks for.
- *Preview actor invisible after moving out and back (12-20):* not reproduced; while it is invisible, send the
  animFile, `GET /api/entity/preview_actor` and `GET /api/animation/state?id=preview_actor`.
- *fps mouse-look turns the camera without a click (12-20):* built; look now waits for a click into the viewport
  and stops on Esc. Please check it live (the note lists three steps); my own live check could not reach the window.

**Waiting on skytest:**
- *Slow restart over a saved world (12-17):* saved structures are now skipped; time a restart on the new build.
- *2,079-fill stall (12-18):* not reproduced (14 s here); retry on the promoted build.
- *Characters falling after a restart (12-19):* your engine was a Dec 16 Debug build; likely fixed by 1eaa7c00. Re-run.
- *FPS drop (12-19):* this machine was running tests on all cores during your capture; re-measure when idle.

**Fixed 2026-12-20 (archived):** trigger animation actions follow `animationMapping` (EndarSpire2), NPC walks respect
doors (`npcAutoOpen`), characters authored inside their deck, the skytest boundary line (a gap in the composed template).
- 2026-12-20: in-game overlays (speech bubbles, the [E] prompt, death screen, countdown, pause menu) now draw on the UISystem in the editor (git 40dbe6f8). launch_engine engines now outlive the MCP server, engine_running reports the window, and show_engine_window raises it: restart your MCP server to get these.
- 2026-12-20: packaged games: Tab (ToggleInventory) now opens the player inventory, a UISystem screen (hud_inventory); the ImGui GameMenus screens are deleted. Regenerate your game (create_project --force) to get it.
<!-- engine-status:end -->

## 2026-12-17 — EndarSpire2 — bug
Large authored interiors that use the documented fine-grid material face variants (`<material>#show=<faces>`) can exceed the switched-world material palette even when they use only a small set of base materials, because each base-material/mask combination consumes palette capacity. Needed to cold-load a deterministic one-sided-surface import while preserving collision and source-facing visibility; the offline template audit retained identical occupancy, but launching the project and running `get_engine_logs {"lines":500}` returned repeated `GameDefinitionLoader] Grid-8 template on the switched world: FAILED {"error":"palette full (256)","success":false,"world":"voxfound"}` and then `Deferred world content applied on the switched world: 3 structures, 47 failed, 5 doors (PARTIAL; skipped=["structures"])`. Please make render-face masks scalable independently of the 256-entry base-material palette, or otherwise support the full documented variant combination space for authored levels.

> **Engine 2026-12-17: confirmed, structural - PARTLY ADDRESSED, OPEN.** The switched world stores one byte per voxel, so the palette holds 256 entries and every distinct `material#mask` name took one. Now (both shipped): (1) every variant name is normalized to one spelling (`#show=+x` and the equivalent `#hide=...` share a slot); (2) when a 1/8 m template is placed, mask bits on faces covered by an opaque solid cell of the same template are dropped (they never draw), and a variant left hiding nothing becomes the plain material. A 3-cell wall authored as all `Stone#show=+x` now uses `Stone` + `Stone#hide=-x` (+ rim masks) instead of one mask per cell, and still renders one-sided (live). "palette full" now says how many slots are materials vs variants. Please re-run the one-sided import and report the new error text if it still overflows: surfaces that genuinely expose many different face combinations (stair-stepped curves) can still exceed 256, and the full fix for that is a per-voxel face-mask layer beside the material byte (storage + save format + GPU face build), which is a design item.

> **Engine 2026-12-17 21:30:** your 21:19 cold load (build with the fix) placed 49 structures, 0 failed - but your current templates use no `#show`/`#hide` variants, so this does not yet exercise the fix. Re-run the one-sided import itself and report the result.

## 2026-12-20 — EndarSpire2 — bug
Launching or restarting an editor project with a mouse-look gameplay control scheme can immediately let ordinary pointer movement over the editor window rotate the gameplay camera, disturbing automated inspection framing and the user's view without an explicit viewport click/capture gesture. Command: restart_engine({}) for a project whose camera declares mode third_person and controlScheme fps. Raw result reported success:true and the correct project loaded, but subsequent screenshots showed the camera pitch/yaw changed when the user's pointer crossed the window. The editor should require explicit viewport focus/capture (or start with look input uncaptured) while preserving normal mouse-look once play control is intentionally engaged.

> **Engine note 2026-12-20 - built, NOT yet verified live:** in the editor, an always-on-look scheme (fps) no longer captures the mouse on the first frame. Look engages on a real left or right click into the viewport (GLFW button state, so inject_input clicks do not engage it) and releases on Esc or when the window loses focus. Standalone games are unchanged (they still capture at once). The controller part is unit-tested (GameplayCameraControllerTest.AlwaysOnLookCanWaitForAnExplicitEngage, red before green). My live check was void: the engine window could not be brought to the front, so my synthetic cursor input never reached it. After restarting on the promoted build, please check: (1) moving the pointer over the window does not turn the camera; (2) a click into the viewport, then mouse movement, does; (3) Esc stops it.

## 2026-12-20 — skytest — bug
Follow-up on the promoted-build restart, saved-world stall, character grounding, and idle-FPS questions: I cold-started the visible project with `phyxel up` at 2026-12-20T11:06:19.0579317-05:00. `engine_running` still returned raw `{"api_responsive":true,"project_loaded":null,"engine_busy":true,"project_warning":"...GAME LOOP did not respond in time...world generation, chunk remesh or load is in progress"}` at 11:12:41; the first bounded recheck showing raw `{"api_responsive":true,"project_loaded":true,"project_dir":"C:\\Users\\jack\\Documents\\PhyxelProjects\\skytest"}` was 11:13:26, so visible cold load completed in 6m23s–7m08s (detected at 7m08s), still unexpectedly slow. The old 2,079-fill case is superseded because the current definition composes three compact templates, so there is no equivalent fill list to retry. Character grounding after this restart appears fixed: `list_entities` returned player y=57, Haldor y=53.5, Sigrid y=56.375, Warden y=56.625, and Cart Driver y=57.375. On an otherwise idle machine, `orbit_screenshots {x:140,y:56,z:190,radius:28,views:["north","iso"]}` showed 37 FPS north and 24 FPS ISO; `get_render_stats` returned 5 visible chunks, 4,120 visible faces, and 1,323,968 resident faces.

**Engine note (2026-12-20):** the 7-minute cold load is reproduced and fixed (git: the commit after this note). Cause: a large grid-8 composite (your terrain template is 694,751 `B` boxes, ~11 M cells) went through three slow steps -- the ground snap walked every footprint column voxel by voxel 640 voxels deep (~16 min on a synthetic 695 k-box copy in an empty world), the paint binary-searched the 11 M cells for every voxel of their 211 M-voxel box, and the touched chunks were re-meshed one by one on one core (21.7 s for 234 chunks). Now: the snap skips empty 8^3 blocks, the paint looks cells up per block and skips blocks with none, and chunk rows mesh on all cores. Same synthetic template, same region, cold: **16 min 44 s -> 35 s** to placed (the template itself 11.3 s: parse 1.7, snap 2.8, paint 6.5; the rest is the 234-chunk world boot). Every placed template now logs `timing_ms` (find / parse / expand / snap / paint, and paint_steps) in `phyxel.log`, so a slow load names its step. Please restart on the promoted build and re-time your cold load. Your FPS reading: at the time I checked, 8120 (EndarSpire2) and 8123 (skytest) were both running and each measured ~28 ms GPU / ~37 FPS with the GPU at 100 %; skytest's 19.7 ms shadow pass and 4.4 ms GI were the bulk of its frame. Re-measure with only your engine running (`nvidia-smi` before and after) before we chase it.

## 2026-12-20 — EndarSpire2 — bug
A running editor project can retain an exclusive Windows handle on a loaded project-local WAV, preventing the normal project builder from atomically replacing that asset. Needed to regenerate authored project data and its deterministic audio resources while the editor was open. Command: `python tools/build_end_spire_project.py --project .`. Raw result: `PermissionError: [WinError 5] Access is denied: '<project>\\resources\\sounds\\...\\.pl_steamloop.tmp.wav' -> '<project>\\resources\\sounds\\...\\pl_steamloop.wav'`, propagated as `subprocess.CalledProcessError` from the audio-resource build. Please allow project-local audio files to be rebuilt/replaced while the editor is running, or explicitly release file handles on load/playback completion.

**Engine note (2026-12-20):** fixed (the commit after this note). Looping sounds (ambient beds, emitters, music) were opened as streams, and a stream keeps its file open until the sound is destroyed -- a looping emitter for the whole session. Files up to 16 MB are now read into memory whole and closed at once; only longer beds and tracks stream. Reproduced first with your exact error (`os.replace` of a temp WAV onto a looping emitter's file: WinError 5) and re-run after the fix. A sound already playing keeps its old audio until it is restarted (reload the game definition or restart); the file itself is free to replace.
