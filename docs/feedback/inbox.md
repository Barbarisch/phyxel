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

## 2026-12-17 — EndarSpire2 — bug
Large authored interiors that use the documented fine-grid material face variants (`<material>#show=<faces>`) can exceed the switched-world material palette even when they use only a small set of base materials, because each base-material/mask combination consumes palette capacity. Needed to cold-load a deterministic one-sided-surface import while preserving collision and source-facing visibility; the offline template audit retained identical occupancy, but launching the project and running `get_engine_logs {"lines":500}` returned repeated `GameDefinitionLoader] Grid-8 template on the switched world: FAILED {"error":"palette full (256)","success":false,"world":"voxfound"}` and then `Deferred world content applied on the switched world: 3 structures, 47 failed, 5 doors (PARTIAL; skipped=["structures"])`. Please make render-face masks scalable independently of the 256-entry base-material palette, or otherwise support the full documented variant combination space for authored levels.

> **Engine 2026-12-17: confirmed, structural - OPEN (design).** The switched world stores one byte per voxel, so a palette holds 256 entries and every distinct `material#mask` pair takes one. The fix is a per-voxel face-mask layer stored beside the material byte (masks stop costing palette slots), not a bigger palette; it touches storage, save format, meshing and collision, so it needs a design pass first. Workaround until then: reuse a few masks (e.g. `#show=+x`/`-x`/`+z`/`-z`) instead of per-surface combinations.

## 2026-12-17 — skytest — feature-request
Frostline Crossing needs a repeatable opening ride authored in game.json: interpolate a camera and a kinematic voxel prop along a timed route, keep seated actors and the player camera attached to the prop, fire dialogue cues at timeline markers, and hand camera/input back to the player at arrival. The MCP tool catalog currently exposes set_camera as a single pose setter and cutscene scene transitions, but no timeline or moving-platform attachment authoring tool. Please provide an engine-native sequence usable in packaged projects.
