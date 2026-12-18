# Feedback inbox

Lessons learned and feature requests captured during Phyxel **game-dev** sessions, usually via
`phyxel feedback`. **Engine-dev** sessions consume this via `/triage-feedback`: summarize, fold
actionable items into the engine roadmap, then move handled entries to `archive.md`.

Entry format:

    ## <date> - <project> - <bug|gotcha|feature-request>
    <description>

---
## 2026-12-16 — EndarSpire2 — feature-request
Projects need runtime playback of pre-rendered video sequences with audio, skip handling, completion events, and declarative transitions into gameplay. Please add a packaged-game video surface and `game.json` sequence action supporting at least a common distributable format such as MP4/WebM, with conversion into that format handled by project tooling.

> **Triage 2026-12-16 (kept open):** filed by EndarSpire2, a recreation of an existing game (KOTOR's opening); engine work is not done for that project. Judge this as a general engine feature for original games, on its own merits.

## 2026-12-16 — EndarSpire2 — feature-request
Projects need a documented bridge from common external skeletal-animation interchange data into `.anim`. Please provide an importer or conversion API that preserves skeleton hierarchy, skin weights, named clips, root motion, and material assignments. A format-neutral intermediate representation or support for an established interchange format would let project tooling supply legally obtained source data without requiring engine-specific converters for every source format.

> **Triage 2026-12-16 (kept open):** filed by EndarSpire2, a recreation of an existing game (KOTOR's opening); engine work is not done for that project. Judge this as a general engine feature for original games, on its own merits.

## 2026-12-16 — EndarSpire2 — bug
Project-defined transparent materials on fine-grid authored structures render opaque against a space sky after a cold load. Reproduction: define a project material with top-level alpha 0.02, place fine-grid cells using it in an authored structure, set sky.mode to space, and compare a fixed camera looking through the pane with the same pose moved just beyond it. GET /api/materials reports the material and POST /api/debug/voxfound_preview {"census":true} reports all expected cells; the log reports "OIT transparent pipeline created" and "voxfound OIT (glass) pipeline created". Raw results from the comparison: inside pose POST /api/camera => {"success":true,"path_stopped":false,"control_scheme":"tank","rig":""}, screenshot shows no stars through the pane; outside pose returns the same camera result and the screenshot shows the dense starfield in the identical direction. Please ensure project-merged alpha reaches fine-grid face flags/OIT classification on cold structure placement, and expose alpha/transparent classification in GET /api/materials or a debug readback so game sessions can verify it.

> **Engine triage 2026-12-16 (TABLED by the owner, a priority to come back to):** code read finds alpha parsed, the transparent flag set when alpha < 0.99, opaque + depth-prepass skipping it and the OIT pass drawing it over the sky - nothing visibly wrong. Next step is a runtime repro in a small project (space sky + one 0.02-alpha pane vs engine Glass) - it needs a test engine.

> **Engine triage 2026-12-17 (REPRODUCED, cause found, fix needs owner sign-off):** project-merged alpha DOES reach the world: the new `GET /api/materials` readback (`alpha`, `transparent`, `render_class`, and `world` = the live palette slot, the face words' transparent bit + alpha byte, the mesher's clear mark) shows a project-only 0.02 material and engine Glass identical (transparent, alpha byte 5, clear). The pane hides the stars only when LIT: unlit (space sky = no sun) it is invisible and the stars show; under a point light it reads as a grey wall (pane mean 88/255 vs the lit stone floor 174, open sky 0.4). Cause: engine glass is calibrated to transmit ~80% (GlassTransparency.md §2, reviewer target 0.75-0.85), set by the smudge texture's own alpha (up to 53/255, which wins over the material alpha via max()), a 0.01 floor and an unexplained ~14% loss (§10) - not by the material alpha. Against black space the ~20% lit glass colour drowns faint stars, so a project alpha cannot make glass clearer than that today. Fix options (owner to choose; glass looks need reviewer sign-off): make transmission follow the material alpha (and find the 14%), or add a per-material `transmission` knob.

> **Engine 2026-12-17 21:45 (partly addressed, OPEN for the look decision):** your project `Glass` override can now add `"alphaSource": "material"` - coverage is then exactly your `alpha` (0.02) and the texture smudges add nothing. Engine Glass is unchanged. Measured (lamp, space sky, same pose): with it the smudge spots are gone (brightest pixel 106 vs 180 on engine Glass), but the base grey is identical (median 43/255) because the smudge texture is alpha 0 over 99% of the pane - both are already at 2% coverage. The remaining grey is 2% of the lit colour (diffuse + specular, after exposure); making a lit pane clearer than that is a glass lighting change that needs the owner's sign-off. Unlit (no lamp), a 0.02 pane was already invisible.

## 2026-12-17 — EndarSpire2 — bug
Large authored interiors that use the documented fine-grid material face variants (`<material>#show=<faces>`) can exceed the switched-world material palette even when they use only a small set of base materials, because each base-material/mask combination consumes palette capacity. Needed to cold-load a deterministic one-sided-surface import while preserving collision and source-facing visibility; the offline template audit retained identical occupancy, but launching the project and running `get_engine_logs {"lines":500}` returned repeated `GameDefinitionLoader] Grid-8 template on the switched world: FAILED {"error":"palette full (256)","success":false,"world":"voxfound"}` and then `Deferred world content applied on the switched world: 3 structures, 47 failed, 5 doors (PARTIAL; skipped=["structures"])`. Please make render-face masks scalable independently of the 256-entry base-material palette, or otherwise support the full documented variant combination space for authored levels.

> **Engine 2026-12-17: confirmed, structural - PARTLY ADDRESSED, OPEN.** The switched world stores one byte per voxel, so the palette holds 256 entries and every distinct `material#mask` name took one. Now (both shipped): (1) every variant name is normalized to one spelling (`#show=+x` and the equivalent `#hide=...` share a slot); (2) when a 1/8 m template is placed, mask bits on faces covered by an opaque solid cell of the same template are dropped (they never draw), and a variant left hiding nothing becomes the plain material. A 3-cell wall authored as all `Stone#show=+x` now uses `Stone` + `Stone#hide=-x` (+ rim masks) instead of one mask per cell, and still renders one-sided (live). "palette full" now says how many slots are materials vs variants. Please re-run the one-sided import and report the new error text if it still overflows: surfaces that genuinely expose many different face combinations (stair-stepped curves) can still exceed 256, and the full fix for that is a per-voxel face-mask layer beside the material byte (storage + save format + GPU face build), which is a design item.

> **Engine 2026-12-17 21:30:** your 21:19 cold load (build with the fix) placed 49 structures, 0 failed - but your current templates use no `#show`/`#hide` variants, so this does not yet exercise the fix. Re-run the one-sided import itself and report the result.
## 2026-12-17 — skytest — feature-request
Frostline Crossing needs nonblocking timed subtitles on two path cues. With move_along_path cues using start_dialogue, /api/paths reported cues_fired:2, but get_dialogue_state after arrival still showed the first line active in waiting_for_input. Please add an auto-expiring subtitle action that leaves player input and subsequent cues available.

## 2026-12-17 — EndarSpire2 — bug
A clean project reset needed to stop and relaunch the editor, but restart_engine raced its own shutdown and misclassified the just-stopped engine process as foreign. Command: restart_engine({}). Raw result: {"success":false,"error":"port 8120 is held by an unknown process (pid 36080), not a Phyxel engine; not stopping it"}. Immediately afterward engine_identity reported engine_reachable:false and engine_running reported process_alive:false, so the port was no longer actually held. Please make restart_engine tolerate this shutdown race and continue to launch the pinned project when the old process exits.

## 2026-12-17 — skytest — gotcha
Frostline Crossing cold-start screenshot before the 1-second timer starts opening_ride shows the camera clipping through the cart floor and the unposed driver's legs. The authored camera position is (31.85,18.45,12.76), but the screenshot camera readout was (32,18,12); once the timed path takes camera ownership, the seated/offset shot is clear. What supported scene-start action or initial rig setting can apply the cinematic pose before the first render?

