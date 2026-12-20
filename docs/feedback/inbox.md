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
<!-- engine-status:end -->

## 2026-12-17 — EndarSpire2 — bug
Large authored interiors that use the documented fine-grid material face variants (`<material>#show=<faces>`) can exceed the switched-world material palette even when they use only a small set of base materials, because each base-material/mask combination consumes palette capacity. Needed to cold-load a deterministic one-sided-surface import while preserving collision and source-facing visibility; the offline template audit retained identical occupancy, but launching the project and running `get_engine_logs {"lines":500}` returned repeated `GameDefinitionLoader] Grid-8 template on the switched world: FAILED {"error":"palette full (256)","success":false,"world":"voxfound"}` and then `Deferred world content applied on the switched world: 3 structures, 47 failed, 5 doors (PARTIAL; skipped=["structures"])`. Please make render-face masks scalable independently of the 256-entry base-material palette, or otherwise support the full documented variant combination space for authored levels.

> **Engine 2026-12-17: confirmed, structural - PARTLY ADDRESSED, OPEN.** The switched world stores one byte per voxel, so the palette holds 256 entries and every distinct `material#mask` name took one. Now (both shipped): (1) every variant name is normalized to one spelling (`#show=+x` and the equivalent `#hide=...` share a slot); (2) when a 1/8 m template is placed, mask bits on faces covered by an opaque solid cell of the same template are dropped (they never draw), and a variant left hiding nothing becomes the plain material. A 3-cell wall authored as all `Stone#show=+x` now uses `Stone` + `Stone#hide=-x` (+ rim masks) instead of one mask per cell, and still renders one-sided (live). "palette full" now says how many slots are materials vs variants. Please re-run the one-sided import and report the new error text if it still overflows: surfaces that genuinely expose many different face combinations (stair-stepped curves) can still exceed 256, and the full fix for that is a per-voxel face-mask layer beside the material byte (storage + save format + GPU face build), which is a design item.

> **Engine 2026-12-17 21:30:** your 21:19 cold load (build with the fix) placed 49 structures, 0 failed - but your current templates use no `#show`/`#hide` variants, so this does not yet exercise the fix. Re-run the one-sided import itself and report the result.

## 2026-12-17 — skytest — gotcha
Frostline Crossing now has a deterministic terrain recipe with 408 generated terrain fills / 75,006 fill cells plus 16 tree templates. After save_world(all:true), restart_engine remains engine_busy for more than 32 seconds before the game loop responds, apparently replaying game.json structures against the already-saved world DB. The level needs a supported pre-baked/static-world workflow that cold-loads the saved chunks without reapplying or rechecking every authored fill/template, while keeping game.json or a generator as source of truth.

> Engine note 2026-12-17: confirmed that every load re-places all game.json structures, also over a saved world. A boot-time measurement on a 401-fill test project was void (the GPU was at 99% from other engines), so the cost per structure is not measured yet. Next: measure on a quiet machine, then skip structures whose cells the saved world already holds.

> Engine note 2026-12-18: built - a load over a saved world now skips game.json structures the save already holds (the definition ledger; see the archived 2026-12-18 skytest gotcha). On a 302-entry test the placement phase was only 0.1 s, so the 32 s you saw was likely spent elsewhere (your world was reset at 07:42, so it could not be re-measured). After updating: load once, save_world, then restart_engine and report the time to the first responsive call and the "Deferred world content applied" line from the log.

## 2026-12-18 — skytest — bug
Needed to cold-load an extended authored valley after deterministic audit. Expanding game.json from 993 terrain fill structures / 61,311 fill voxels to 2,079 compact fill structures / 134,507 fill voxels caused launch_engine to return `{ "success": true, "pid": 47072 }`, but `engine_running {}` remained `{ "process_alive": true, "api_responsive": false, "pid": 47072 }` for more than 150 seconds; Windows reported Responding=True, CPU~6s, working set~1.38GB. The prior 993-structure world reached API readiness in about 30-60s. Please add progress/limits or optimize authored game.json structure loading so a modest 65x191m valley cannot silently stall startup.

> Engine note 2026-12-18: could not reproduce on the current build - a cold load of 2,079 fills (124,740 cube voxels, random 5x3x4 boxes over a 64 x 192 m valley) placed all of them in 14 s (~7 ms each) and the API answered. The heightfield structure (built today) replaces thousands of fills with one entry. If it still stalls after restarting on the promoted build, attach the game.json and the time of the launch.

## 2026-12-19 — skytest — bug
After `restart_engine {config:"Debug"}` and polling until `engine_running {}` returned `process_alive:true`, `api_responsive:true`, `project_loaded:true`, all physics entities were below the world and continuing to fall. `list_entities {}` returned player Y `-241669.625`, Cart Driver Y `-241667.53125`, and three other NPCs near Y `-241670.6875`, despite authored spawn elevations around Y 16–19. A completed project load must establish terrain/collision before enabling entity gravity, or hold entities until their spawn region is collision-ready; otherwise a successful cold load destroys the playable state and prevents runtime verification.

> **Engine note 2026-12-19:** that restart ran build/editor/Debug/phyxel.exe from 2026-12-16, which predates the spawn hold fixes (and /api/paths). launch_engine/restart_engine now warn about such a stale binary. Please re-run on the promoted runtime (no `config`) or Release and report whether entities still fall; kept open until then. Separately found: a fill whose from/to were written as [x,y,z] arrays threw and placed nothing (a floorless level) - fixed, both forms are accepted now. Also seen 2026-12-19 10:58 (read-only check, not reported): the EndarSpire2 engine (promoted runtime 09:27) had its PLAYER at y -31,624 while all 24 NPCs stood at y 30.9; the floor under the authored spawn (15.42, 30.85, 20.12) is present. A rig with the same spawn over a one-voxel (1/8 m) floor holds both the player and a control NPC at 30.875. EndarSpire2: if the player was not moved by your session (teleport, path, reload), please log the steps.

> **Engine note 2026-12-20 - likely cause found and fixed (1eaa7c00):** the editor passed raw, uncapped frame time to character updates, so the hold that keeps a character in place until its floor's collision exists was spent by a few long frames. Debug frames after a cold load are seconds long, which matches everything falling here (and the EndarSpire2 player at y -31,624, and EndarSpire2's restaged NPCs timing out 1 s after the restage). The hold now counts at most 0.1 s per frame. Please restart on the promoted runtime (or Release) and report whether anything still falls; kept open until then.

## 2026-12-19 — EndarSpire2 — bug
A project needs an imported articulated character built from rigid-jointed mesh parts rather than a conventional weighted humanoid skin. A self-contained GLB was accepted by import_character and returned ok:true, bones:72, voxels:1533, colours:374, bind_height_m:1.95, 36 lint-clean clips; spawn_entity({type:"animated",id:"rigid_joint_audit",animFile:"resources/animated_characters/C_DrdWar.anim",x:19.5,y:34.375,z:20.1}) returned success:true and grounded to y=35, play_entity_animation({id:"rigid_joint_audit",animation:"bind_pose",loop:true}) returned success:true, and get_animation_state reported state:"Preview", clip:"bind_pose", skeleton_root:"C_DrdWar", but screenshots framed at the entity and separately around world Y=0 showed no character geometry. The same runtime draws a conventional imported skinned rig. Please make accepted rigid-jointed glTF imports render at their entity transform, or reject them with an actionable importer diagnostic instead of producing an invisible valid-looking .anim.

> **Engine note 2026-12-19 (not reproduced):** your C_DrdWar.anim is sound (72 bones, 1533 voxels on 30 bones, a 1.9 m body) and on the current build it draws at its entity transform: spawned with that file in a small test level it stands upright on the floor in Idle and in bind_pose (screenshots 2026-12-19 23:35). The earlier rigid-rig bug - a rig whose legs the humanoid body plan cannot resolve was drawn at y 0 - was fixed at 12:19 (2497c084); your engine booted at 13:09, so please restart once more and re-run. New: `/api/entity/<id>/bones` (MCP get_bone_positions) now reports every voxel-carrying bone of an imported rig (`source: "bones"`, world joint + world box bounds of what is drawn) instead of []; if the droid is still invisible, attach that output and get_entity's position so we can see where it is drawn.

## 2026-12-19 — skytest — bug
Needed to visually verify a cold-loaded large grid-8 scene after a Release engine update. On Release-1797741071, orbit screenshots reported 17–23 FPS where the preceding Release build showed roughly 49–127 FPS for the same views; `get_render_stats {}` returned `visible_chunk_count:5`, `voxfound_preview:{chunks_total:144,chunks_drawn:5,clusters:72120,draw_commands:119,faces_drawn:3741,faces_resident:1179223}`, while `get_engine_logs {level:"warn",lines:80}` continuously returned `STUTTER DETECTED!` with frame times 41.2608–69.5149 ms and input latency up to 66.9014 ms. Please profile the persistent per-frame cost/regression for large compact grid-8 templates after load.

> **Engine note 2026-12-19 23:50:** almost certainly not the build. During your capture this machine was running engine builds and a 4,500-test unit run on all cores (the same CPU starvation that showed 13 FPS earlier); 3,741 faces drawn is a trivial load. Read-only check of your engine at 23:50 on a quiet machine: 184 FPS, 5.45 ms CPU / 5.73 ms GPU per frame. Please re-measure the same views now and report if it is still slow.

## 2026-12-20 — EndarSpire2 — bug
Animated preview entities can remain permanently invisible after being moved outside the authored world and then returned, and removing/re-spawning with the same ID preserves the invisible state; only a brand-new entity ID renders again. Commands: move_entity({id: preview_actor, x: 92, y: 34, z: 60}) then move_entity({id: preview_actor, x: 84, y: 32.125, z: 60}), remove_entity({id: preview_actor}), spawn_entity({type: animated, id: preview_actor, ...}), play_entity_animation({id: preview_actor, animation: bind_pose, loop: true}). Raw results for every call reported success:true and the properties panel showed the expected position/clip, but screenshots contained no model; spawning identical content as preview_actor_b immediately rendered it.

> Engine note 2026-12-20: NOT reproduced yet on the current build (git 12bf56dd, promoted). In a small editor project I ran the exact sequence twice, with the default humanoid and with an imported rig (character_spider.anim): spawn preview_actor, move to (92,34,60), wait up to 15 s (it fell to y -1700), move back, remove, spawn again as preview_actor, play a looping pose. Every capture showed the model. No "Character instance buffer" overflow lines in the log. To find it, please re-run on a fresh restart (your engine may predate today's builds) and, while the actor is invisible, send: the animFile used; the raw output of GET /api/entity/preview_actor and GET /api/animation/state?id=preview_actor; the entity count; and whether the region covers x 92.
## 2026-12-20 — EndarSpire2 — bug
Launching or restarting an editor project with a mouse-look gameplay control scheme can immediately let ordinary pointer movement over the editor window rotate the gameplay camera, disturbing automated inspection framing and the user's view without an explicit viewport click/capture gesture. Command: restart_engine({}) for a project whose camera declares mode third_person and controlScheme fps. Raw result reported success:true and the correct project loaded, but subsequent screenshots showed the camera pitch/yaw changed when the user's pointer crossed the window. The editor should require explicit viewport focus/capture (or start with look input uncaptured) while preserving normal mouse-look once play control is intentionally engaged.

> **Engine note 2026-12-20 - built, NOT yet verified live:** in the editor, an always-on-look scheme (fps) no longer captures the mouse on the first frame. Look engages on a real left or right click into the viewport (GLFW button state, so inject_input clicks do not engage it) and releases on Esc or when the window loses focus. Standalone games are unchanged (they still capture at once). The controller part is unit-tested (GameplayCameraControllerTest.AlwaysOnLookCanWaitForAnExplicitEngage, red before green). My live check was void: the engine window could not be brought to the front, so my synthetic cursor input never reached it. After restarting on the promoted build, please check: (1) moving the pointer over the window does not turn the camera; (2) a click into the viewport, then mouse movement, does; (3) Esc stops it.

## 2026-12-20 — skytest — feature-request
Need MCP-driven game development to provide a durable user-visible graphical engine window, not only a transient/background process plus screenshots. `launch_engine {config:"Release"}` returned `success:true`, PID 54516 and the correct project/port, but the process was gone on the next check; `Get-Process -Id 54516` returned `Cannot find a process with the process identifier 54516`. Launching the same project with visible `phyxel up` produced a persistent engine process with `MainWindowTitle:"skytest"` and nonzero `MainWindowHandle:17303454`. Please add an MCP launch/show/focus mode that keeps the graphical window alive across tool turns and reports its window state, while retaining headless/background mode as an option.

