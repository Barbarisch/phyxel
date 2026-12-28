# Look Quality Plan — lighting, reflections, atmosphere

**Status: PLAN (2026-12-22). Nothing built.** Written against `origin/main` `d4542a43`; the work
branch `feat/look-quality` (worktree `../phyxel-look`) starts at `706a9622`, 19 commits later, none of
which change lighting or shaders.
Source of the comparison: a source-level read of JoakimCarlsson/voxel at `8500a96` ("JC Voxel" below).
Neither engine was built or run for that read; every JC Voxel number here is a starting value to tune,
never a target.

**Owner's direction (2026-12-22): the look of JC Voxel is the guide.** For each phase, read its source
first and take its design and its constants as the starting point; deviate only for a stated reason
(a different radiance scale, a different tone curve, this engine's guardrails). P1 was first built
from general technique with its own values and had to be redone.

**Owner's direction (2026-12-26): build all six gaps first, compare at the end.** Per-phase sign-off
packs, repeated re-takes and per-step measurement made P1 and P2 take a week. From here each phase gets
one live smoke check (it runs, the engine log is clean, one before/after still looked at) and its
guardrails (default off, off costs nothing, docs and `.spv` in the same commit), then the next phase
starts. The full before/after pack (G9), the stress list, the packaged-game check and timing are done
ONCE, after P3-P7 are built. Commit locally at each working step without asking.

**Owner's brief (2026-12-22):** improve the look, above all lighting, reflections and atmosphere,
without damaging performance or features.

Related, and not replaced by this plan: [`LightingPipeline.md`](LightingPipeline.md) (current state and
rules R1-R11), [`PerformanceTiers.md`](PerformanceTiers.md), [`FeatureDesignKeys.md`](FeatureDesignKeys.md),
[`RayTracingPlan.md`](RayTracingPlan.md), [`WorldRenderV2Plan.md`](WorldRenderV2Plan.md).

### Picking this up in a new session

> **2026-12-27: start with [`LookQualityHandoff.md`](LookQualityHandoff.md).** The build work is done and
> the branch was merged to `main` on 2026-12-28 (`d727d1c6`); what is left is final testing on the RTX 4090 box. The bullets below date from
> 2026-12-22, describe the laptop, and are kept for their environment notes only.

- **Work only in this worktree** (`C:/Users/bpete/Documents/GitHub/phyxel-look`, branch
  `feat/look-quality`, no upstream set). Other sessions are working in
  `C:/Users/bpete/Documents/GitHub/phyxel`; do not edit, build or launch from there, and do not stop
  an engine this session did not start. Use a port of your own for the engine.
- **Standing owner rules and environment notes** are in the main checkout's session memory. A session
  started here may not load them, so read the index first:
  `C:/Users/bpete/.claude/projects/C--Users-bpete-Documents-GitHub-phyxel/memory/MEMORY.md`.
- **Read before touching lighting:** `docs/LightingPipeline.md` section 0, `docs/PerformanceTiers.md`,
  `docs/FeatureDesignKeys.md`.
- **The comparison this plan came from** (feature tables, the other engine's constants, the static
  and dynamic voxel section): <https://claude.ai/artifact/NNEtj8bBoo1MU6Q8fKK7ao>. The other engine's
  source may still be at
  `C:/Users/bpete/AppData/Local/Temp/claude/s/840897695220/scratchpad/jc_voxel/repo`; if not, clone
  `https://github.com/JoakimCarlsson/voxel` at `8500a96` into a scratch folder. Read it, do not run it.
- **State of the copy (2026-12-22):** `build/` holds a Release editor and Release unit tests. CMake
  finds the wrong Python from a Git Bash shell; configure with
  `-DPYTHON_EXECUTABLE=C:/Users/bpete/AppData/Local/Programs/Python/Python313/python.exe`.
  Build with raw `cmake --build build --config Release --target phyxel` (or `phyxel_tests`).
- **Launch the engine by hand, not through the MCP `launch_engine` tool** (that tool belongs to
  the main checkout): from this folder, `build/editor/Release/phyxel.exe --project <dir> --port 8470
  --skip-videos`, output to a file. The tools here take `--api` / `--base http://127.0.0.1:8470`.
- **The world is the 1/8 m voxel world.** `generate_world` jobs are refused and `/api/world/scan`
  returns nothing; fill with `"units":"voxel"` and read back with `POST /api/world/scan_micro`.
  The Flat ground surface is at y = 16.5 m.
- **One heavy job at a time on the laptop.** Do not time anything while a build runs.
- **P0 is done except for four reference scenes** (`docs/evidence/look/p0/README.md`). **P1 is built,
  default off, and waits for the owner to look at its pack** (`docs/evidence/look/p1/README.md`); do
  not change a default before that. Next to build is P2. The ledger in section 8 is the record.
- **Tools for a phase:** `tools/look_ab.py` (where a setting changes the frame, against an off-off
  control; `--freeze` holds wind), `tools/look_capture.py` (stills), `tools/look_clip.py` (clips,
  `join` for side-by-side). They wait 12 s after a time-of-day change: a still taken at once is of
  the lighting mid-change. In Git Bash pass routes without the leading slash (`--route api/debug/tonemap`).

---

## 0. The decision

Phyxel keeps rasterised faces for what the camera sees, keeps the shadow-map cascades for the sun, and
keeps the probe field as the one ambient owner. The look gap is closed by adding the part of the frame
Phyxel does not have:

1. a temporal resolve (anti-aliasing),
2. contact shading and soft local-light shadows,
3. fog that carries light, and weather,
4. reflections on ordinary surfaces,
5. a working bloom and metered exposure,
6. ambient that reaches past 48 u and follows edits.

None of this needs a ray-marched primary pass. Phyxel already traces through a GPU occupancy pool at
8 cells per metre over a 1024 x 512 x 1024 box that follows the viewer, which is the same scale as the
structure JC Voxel traces its lighting through.

**Not in this plan, on purpose:**
- Ray-marched primary visibility. `RayTracingPlan.md` Phase 1 stays the place for that experiment.
- Traced sun shadows. The cascades already serve every caster, including grass, leaf cards and moving
  bodies, none of which are in the occupancy pool. Their cost is a performance topic, not a look topic.
- Hardware ray tracing.
- Any change to what a voxel stores.

---

## 1. Every kind of surface, and what each phase does to it

The engine draws eleven kinds of lit surface. A phase is not done until every row has an answer, even
when the answer is "unchanged, and here is why".

| Surface | Shader today | In occupancy pool | In depth prepass today |
|---|---|---|---|
| Static voxel faces (1/8 m world) | `voxfound_face_mdi.vert` + `voxel.frag` | yes | yes |
| Kinematic groups: doors, active furniture, held and dropped items | `kinematic_voxel.vert` + `voxel.frag` | no while moving; baked furniture yes | no |
| GPU debris (legacy single boxes) | `dynamic_voxel.vert` + `voxel.frag` | no | no |
| Fracture bodies | `voxfound_body.vert` + `voxel.frag` | no (plan F7.5: "not yet") | no |
| Characters | `character.frag` | no | no |
| Grass blades | `grass.vert/.frag` | no | no |
| Leaf cards and coarse leaf mass | `foliage.frag`, `voxfound_leafmass.frag` | no | leaf cards yes (own prepass) |
| Far terrain, far trees, impostors, structure proxies | `far_terrain.frag`, `far_tree*.frag` | no | no |
| Glass | `transparent_voxel.frag` (OIT) | not as an occluder | no (transparent) |
| Water | `water_surface.frag` | no | no (transparent) |
| VFX particles | `vfx.frag` (unlit, additive) | no | no |

What each phase gives each surface (`full` = receives and contributes, `receives` = is affected but
does not affect others, `-` = unchanged):

| Surface | P2 anti-aliasing | P3 contact shade | P3 tiled lights, soft shadows | P4 fog and shafts | P5 reflections (shows / appears in) | P6 far ambient | P7 wetness, snow |
|---|---|---|---|---|---|---|---|
| Static faces | full | full | full | full | shows / appears | full | full |
| Kinematic groups | full, true motion in P2b | receives | full | full | shows / on-screen only | receives | receives |
| GPU debris | reactive in P2a, true motion in P2b | receives | full | full | no / on-screen only | receives | - |
| Fracture bodies | reactive in P2a, true motion in P2b | receives | full | full | shows / on-screen only | receives | receives |
| Characters | reactive in P2a, true motion in P2b | receives | full | full | no / on-screen only | receives | - |
| Grass | full, sway not tracked | - (keeps `phxAmbientUp`) | tiled list only | full | no / on-screen only | receives | snow tint later |
| Leaf cards, leaf mass | full, sway not tracked | - | tiled list only | full | no / on-screen only | receives | - |
| Far tiers | full | - | - (no local lights there today) | full | no / on-screen only | - | - |
| Glass | resolved after OIT composite | - | tiled list | per fragment | sky and sun as today | receives | - |
| Water | reactive | - | - | per fragment | shows (P5b) / no | - | rain rings later |
| VFX particles | reactive | - | - | per fragment | no / on-screen only | - | - |

"On-screen only" means the surface appears in a reflection only when the reflected ray lands on a
pixel that is on screen. The off-screen fallback traces the occupancy pool, which holds static voxels.

**The static and dynamic split is respected in one specific way.** Static voxels both receive and cast
every new effect, because they are in the occupancy pool. Dynamic voxels receive every effect and cast
only what a shadow map or the screen can see. Putting bodies into the pool is plan entry F7.5 of
`VoxelFoundationPlan.md`; when it lands, every "receives" in the contact-shade column becomes "full"
with no change here.

---

## 2. Guardrails — how performance and features are protected

These apply to every phase.

**G1. Off costs nothing.** Each effect has a debug route and a quality-setting field. With the effect
off, whole-frame time on the reference poses must equal the baseline within measurement noise (paired
runs, `tools/perf_harness.py`). An effect that costs time while off does not merge.

**G2. Default off until the gate passes.** A phase lands dark. It is switched on by default only after
its gate in section 4 is met and the owner has seen it in motion. This is the order `PerformanceTiers.md`
sets: build the best look, measure it whole-frame, then fit it to the tiers.

**G3. Tiers change cost and look, never outcome.** Every effect here is appearance only. None changes
where anything is, what collides, or what a game reads back.

**G4. Each effect carries its tier table** (`PerformanceTiers.md` 4a) with its knobs named before it is
built and its numbers filled in when measured. Phase 0 builds the engine-wide tier setting those knobs
hang from, which `PerformanceTiers.md` section 5 item 1 already owes.

**G5. Measurement stays possible.** Temporal effects make frames depend on history. So:
- `POST /api/debug/tonemap {"curve":0}` and every debug view (`/api/debug/shadow` modes) bypass the
  temporal resolve, bloom and auto exposure.
- A capture can pin the jitter index and wait for convergence (`settle_frames`), so two captures of
  one pose are equal.
- `tools/lighting_stats.py`, `tools/ambient_model_check.py` and the Lighting Lab keep reading the
  pre-resolve scene image by default.

**G6. The lighting rules hold.** `LightingPipeline.md` section 0 is updated in the same commit as each
change, the receiver matrix gains the new columns, `tools/lighting_doc_check.py --update` is run, and
`build_shaders.bat` output is committed. Two rule clarifications this plan needs are in section 5.

**G7. Both hosts draw the same frame.** The editor inlines the post sequence instead of calling
`PostProcessor::draw()`. Every new pass is owned by `compositeToGrade()` or a function both call sites
share, so the editor viewport and a packaged game cannot diverge. Each phase is verified in a packaged
game once, not only in the editor.

**G8. Chunks stay invisible.** Every new quantity is a function of world position, screen position and
persistent state. Nothing is keyed on a chunk.

**G9. Every phase ships a before and after pack the owner signs off on** (owner, 2026-12-22).
- Stills: the same fixed poses before and after, defect in frame, joined side by side
  (`tools/look_capture.py`; poses are files under `docs/evidence/look/`).
- Video: the same scripted camera path (`POST /api/camera/path`) recorded in real time from the
  engine window before and after, joined side by side. Real time, because trails and shimmer only
  show in motion.
- The P0 baseline is the "before" for every phase. A phase whose change invalidates it (a new rig
  station, a new pose) re-captures the before on the commit just ahead of its own.
- One pack per phase under `docs/evidence/look/<phase>/` with an index naming each pair, its pose
  and what to look for. The ledger says "awaiting sign-off" until the owner has seen it; only then
  "done", and only then may a default change (G2).

**Features that each phase must show still work:** the planar mirror pass, glass through the OIT pass,
water refraction capture, the 36-index shadow draw, the depth prepass and its shared discards in
`voxel_surface.glsl`, LOD dither fades on all tiers, masked emission, damage cracks, camera-relative
rendering at far coordinates, screenshots and `get_visual_diagnostic`.

---

## 3. Reference scenes

Design key: a small test world for the mechanism, the real scene for the cost.

| Scene | Purpose |
|---|---|
| **Lighting Lab** (StructGenTest, one chunk, five one-variable rooms) | mechanism checks with written predictions and controls |
| **Look Lab** (new, one chunk): a corridor of posts for aliasing, a row of lamps of rising size for penumbra, a strip of materials from rough to polished and metal, a roofed and an open bay for weather, one door on a hinge, one dropped item, one character | every surface kind of section 1 in frame for each effect |
| **Ravenmere town**, the three recorded poses | real interior and street cost, many local lights |
| **Dense forest** pose | vegetation cost and shimmer |
| **A WorldForge settlement from a hill** | far tiers, fog depth, sky |
| **A lake shore** | water, reflections |

**State on 2026-12-22** (`docs/evidence/look/p0/README.md`): the Look Lab and Ravenmere are captured. The
Lighting Lab's builder does not work against the 1/8 m world yet, the dense-forest project is not on the
laptop, and the WorldForge world did not come up on this branch there. The Look Lab holds no Mirror: one
Mirror voxel turns on the planar reflection pass at 6 to 20 ms on the laptop.

Cost is reported as `engine_timing` CPU frame, `gpu_timing` GPU frame, fps and the pass's own scope, on
the RTX 4090 and on the RTX 1000 Ada laptop, Release.

---

## 4. Phases

Order is by look gained per unit of risk. P1 and P2 are independent of each other. P3, P4b and P5
depend on P2, because their noise is resolved by the temporal pass.

### P0 — Baseline, tier setting, Look Lab

- Record the baseline on the six scenes: timings, raw responses, and stills with the defects in frame
  (stair-stepped edges, dither on an LOD fade, a flat interior corner, a lamp with no shadow softness,
  a dark metal, haze missing on grass).
- Build the Look Lab.
- Build the tier setting: one struct, one route that echoes the resulting knob values, read by every
  effect below.

- Record the motion clips of G9 on the same scenes, so later phases have a "before" in motion.

**Done when:** the baseline file exists under `docs/evidence/look/`, the Look Lab loads, and the tier
route round-trips.

### P1 — Finish the frame: bloom, exposure, dither

No new geometry work; every surface is affected alike.

- **Bloom.** `LightingPipeline.md` section 6 names the suspect (single very bright pixels) and the first
  thing to try (clamp each bright-pass tap). JC Voxel's extraction is that clamp:
  `color * clamp(peak - threshold, 0, 0.5 / exposure) / peak * 3`, taking the brightest of each 2 x 2.
  One pixel can then add only a bounded amount. Diagnose as the doc requires: measure where the
  bloom-on minus bloom-off difference lands, against a control.
- **Metered exposure.** Five patches (centre weighted), mean luminance, eased toward a key value, read
  back a frame late. Clamped to a range around today's fixed 8 so no scene the engine has now gets
  darker or brighter than a stated bound. Manual stays the default for the editor and for every rig.
- **Tone-map dither** at one output step, to remove banding in sky and fog gradients.

**Red before green:** bloom spot count on the star field and on grass, before and after the clamp.
**Gate:** no spots at the reference poses at the chosen intensity; clipped-pixel fraction unchanged.

**What was found (2026-12-22).** The star field and grass were not the cause: neither clears the
threshold. The defect was reach (about 14 px at one resolution), so the fix is a pyramid, and the clamp
was proven on a purpose-built source instead (the Look Lab's `firefly`, one glow voxel at 56 m).
Clipped-pixel fraction: unchanged at 24 of 27 lab poses; up by 0.05 to 0.21 points at three
night poses, from the exposure lift. See `docs/evidence/look/p1/README.md`.

### P2 — Surface prepass and temporal anti-aliasing

The largest single change in how the image reads. It also hides three recorded defects (character and
grass speckle, residual T-junction pixels, visible dither on every LOD fade) and is what lets P3 to P5
run at half resolution with few samples.

**P2a — surface prepass.** The depth prepass gains one thin attachment and covers every opaque surface
that later phases shade by screen position:

- Contents per pixel: a surface class (the rows of section 1) and a normal. For static faces the normal
  is the face's axis and direction, a flat value the vertex shader already has. This is exact, which is
  what the disabled SSAO lacked ("depth-derivative normals draw a dark band").
- Coverage: static faces (already there), then kinematic groups, fracture bodies, GPU debris and
  characters, each through its own small prepass shader, with the normal rotated by the body transform.
  Grass and leaf cards are classed but write no normal.
- Every discard stays shared through `voxel_surface.glsl`.

**P2a — the resolve.** After the OIT composite and before bloom:

- Sub-pixel jitter on the projection, an 8-sample Halton sequence.
- History fetched with a Catmull-Rom filter, clamped to the neighbourhood range in proportion to
  motion, so a still image is not clamped at all and keeps full sharpness.
- Reprojection from depth and last frame's camera. That is exact for everything that does not move.
- **Movers are handled by class, not by guesswork.** A pixel whose class is kinematic, body, debris,
  character, water or particle is "reactive": it keeps little history, so it cannot ghost. It is
  anti-aliased less than the static world until P2b.
- Sky pixels reproject by rotation only.

**P2b — true motion for movers.** Each mover prepass shader also writes screen velocity from its
previous transform (previous bone matrices for characters, previous pose for bodies, debris and
kinematic groups). Classes come over one at a time, in the order ghosting or shimmer is worst in the
Look Lab. Vegetation sway is not tracked, as in JC Voxel; it stays on the neighbourhood clamp.

**Knobs:** history weight, jitter count, reactive weight per class, off.
**Red before green:** edge-gradient energy on the post corridor while the camera pans; changed-pixel
fraction on a still frame of grass and of a character (the speckle measure already used in
`RenderOptimization.md`).
**Stress:** a 360 degree spin, a fast strafe past the posts, a door swinging, a blast with bodies in
flight, a camera cut and a scene transition (history must reset), far coordinates.
**Gate:** no visible trail on any mover class in the stress clips; still-frame sharpness not below the
supersampled image of the same view (`tools/look_taa_truth.py`; restated 2026-12-25: the aliased baseline
is sharper than a correct image by 8-18% on the Look Lab, so it cannot be the bar) by more than 3%; cost stated whole-frame on both machines.

### P3 — Contact shading and local lights

**P3a — ambient occlusion from the occupancy pool.** A half-resolution pass between the prepass and
the main pass:

- Two cosine-weighted rays per pixel from the prepass position and normal, through
  `occupancy.glsl`, to a short reach (JC Voxel's default is 2.4 m; tune in the Lighting Lab).
- The result is not hit or miss. It is the hit distance over the reach, so a near blocker darkens and a
  far one barely does.
- Blurred across pixels of the same class and plane, blended with reprojected history.
- Consumed inside `phxAmbient`, as a multiplier on the ambient term only, through one shared function.
  A forward shader uses the value only where its own depth matches the prepass depth; otherwise 1.
- Static voxels cast and receive. Dynamic surfaces receive from the static world. Grass keeps
  `phxAmbientUp` unchanged.

This also answers a gap the probe field cannot: pockets narrower than the 2 u lattice currently get
the ambient floor alone.

**P3b — tiled light lists.** One compute pass builds a bitmask of lights per 8 x 8 pixel tile from the
prepass depth range. The forward loop in every receiver walks its tile's bits instead of the nearest
32 + 16. The fixed cap goes away, and receivers stop paying for lights that cannot reach them. On the
laptop the forward light loop was once 79 to 91% of the Ravenmere frame, so this phase is expected to
return time. Measure it; do not assume it.

**P3c — soft shadows from every light.** Today one area light per fragment gets a two-endpoint
visibility. Instead, each light's visibility segment ends at a point jittered inside the emitter's
extent, a different point each frame, and the temporal resolve averages them. The number of marches per
light does not rise. Dim lights are sampled with probability proportional to their contribution and
reweighted, so many faint lamps cost little.

**Knobs:** rays per pixel, reach, resolution, per-tile light budget, penumbra on or off.
**Red before green:** `ambient_model_check.py` five numbers unchanged with the effect off; with it on,
a written prediction per Lighting Lab room (the sealed room's corners darken, the open bay's floor
centre does not move). Lamp row: penumbra width rises with emitter size and is zero for a point.
**Stress:** 200 lights in one room; a light inside its own fixture; a lamp behind a one-voxel wall;
the 1-wide doorway room.
**Gate:** no black wall anywhere in Ravenmere (the G-141 defect class); whole-frame cost with P3b alone
not above baseline.

### P4 — Atmosphere

**P4a — one fog owner.** Aerial perspective is applied per fragment today and is missing on grass,
foliage, characters and glass. Move it to the composite, applied by depth to every opaque pixel with
the same closed-form function, and have the transparent passes call that function per fragment. Add a
height term: density falling off exponentially above a base height, integrated in closed form along
the view ray, so valleys hold mist. No noise, no samples.

**P4b — sun shafts.** Per half-resolution pixel, one point chosen along the view ray with an
exponential distribution, one lookup in the existing mid and near shadow maps at that point, a forward
scattering phase toward the sun, then a spatial blur keyed on depth and a blend with history. Shafts
through canopies, windows and doorways come from shadow maps the frame already has, so vegetation and
moving bodies cut shafts correctly.

**P4c — local-light glow.** The same sample, placed by equi-angular sampling toward each tile light and
tested with `phxLightVisibility`. A tier knob; the moonshot setting.

**P4d — sky.** A multiple-scattering lookup table, which is the recorded fix for the blue-hour gap
(`DISABLED_TwilightZenithIsBlue_NeedsMultipleScattering`). Built for accuracy, not speed: the sky pass
measures 0.1 ms.

**Knobs:** fog density and height (per world, in the recipe or `game.json`), shaft resolution and
sample count, local glow on or off.
**Red before green:** haze on grass and characters at 300 u equals haze on the ground beside them;
a shaft is present below a roof hole in the Look Lab and absent below a closed roof.
**Gate:** the hilltop settlement still, judged by the owner; far-tier seams no more visible than today.

### P5 — Reflections

**P5a — an environment term.** Metals read dark outside direct light because nothing supplies a
reflection. For glossy and metallic surfaces, add the sky radiance along the reflected direction from
the atmosphere model, scaled by the probe field's enclosure gate `phxSkyAccessOf`, so a metal object
indoors does not reflect open sky. One function in `lighting.glsl`, used by `voxel.frag` and
`character.frag`. No new pass.

**P5b — screen-space reflections.** Half resolution, for surfaces under a roughness limit (JC Voxel
traces below 0.4 and fades to the environment term from 0.25):

- March the reflected ray against prepass depth, read last frame's resolved colour at the hit.
- Fade by roughness, by screen edge, and by distance; fall back to P5a on a miss.
- Turn on the march that already exists in `water_common.glsl` (`inp.ssr` is fixed at 0 today), so water
  reflects the shore.
- The planar Mirror pass is untouched.

**P5c — off-screen fallback.** On a screen miss, trace the reflected ray through the occupancy pool
and shade the hit with the probe field's irradiance there plus the sun through the shadow map. The
hit needs a material; the pool stores none. The same missing id is the recorded cause of the constant
0.30 bounce albedo. So P5c starts with a design step: carry a material id for surface cells, or read
it from the GPU block data the face builder already holds. Go or no-go after that step is measured.

**Knobs:** roughness limit, range, resolution, fallback on or off.
**Red before green:** the material strip under a lamp and under open sky; a metal block indoors and
outdoors; the lake shore.
**Gate:** no reflection of things that are behind the reflecting surface; no swimming on a still frame.

### P6 — Ambient that reaches and responds

The three defects are recorded in `LightingPipeline.md` section 8, with the fix named for the first.

- **A second cascade.** The same probe grid at four times the spacing around the first. A first-cascade
  ray that leaves its reach takes the coarse field's value at its end instead of open sky. A receiver
  beyond the first grid samples the coarse one. The boundary becomes a change in resolution instead of
  a brightness error (measured today: a sealed room 2.11 times too bright, an exterior wall 0.23 times).
- **Edit-driven refresh.** The occupancy already carries a per-chunk edit revision. Probes within reach
  of an edit are re-traced that frame, up to a budget, ahead of the round-robin. Today an edit takes
  about 160 frames to reach two thirds of its effect.
- **More directions for small openings.** 36 rays at 1/16 of the grid per frame costs what 18 at 1/8
  does; the doc already names this as the fix for the doorway flicker.

**Red before green:** `tools/coverage_gap.py` ratios; frames to two thirds after breaking a roof;
drift on the doorway wall.
**Gate:** all five `ambient_model_check.py` numbers green; probe pass scope not above today's.

### P7 — Weather

- **Cover map.** A 256 x 256 height texture around the viewer, one downward trace per texel through
  the occupancy pool, storing the highest solid voxel. Rebuilt on a cadence and when edits land.
- **Wetness, puddles, snow** as a material-state treatment at shading time, in the same class as the
  existing damage-crack and wet-state modifiers: darker and glossier where wet, near-mirror patches on
  exposed up-facing ground, white on exposed tops. Skipped where the cover map says "under a roof".
  P5 makes wet ground reflect.
- **Rain and snow** as stateless particles: position is a closed-form function of index and time in
  the vertex shader, in a box that follows the camera, culled against the cover map.
- **State** is a small weather record (wetness, snow, wind, intensity) set over the API and by
  `game.json`, persisted with the world. The engine does not decide the weather.

Limits to state, not hide: leaves and moving bodies are not in the pool, so a tree does not shelter
the ground and a fallen slab does not either, until F7.5.

**Gate:** dry under every roof in Ravenmere; a broken roof wets the floor within the stated cadence.

### P8 — Clouds (decide after P4)

Volumetric clouds with a ground shadow map are the largest single item and the least certain in cost.
Decide after P4 has been seen: a cloud shadow map that modulates the sun and the fog may give most of
the mood for a fraction of the work.

---

## 5. Two rule clarifications for `LightingPipeline.md`

**R2 (one ambient owner).** The occlusion factor of P3a is part of `phxAmbient`, applied by one shared
function. No receiver computes its own.

**R9 (no receiver traces its own sky).** P3a is not a sky estimate. It is short-range, measured in
distance instead of hit or miss, and computed once per pixel by a shared pass. The black-wall defect
came from horizon-hugging rays with a 16 u reach being read as sky access; a neighbour 13 u away must
have no effect on P3a, and the Lighting Lab pins that with a wall-facing-a-wall case.

---

## 6. Feature design keys

| Key | Answer |
|---|---|
| Procedural pipeline | Appearance only. P4 fog parameters and P7 weather state are world settings stored with the recipe; no generation stage changes. |
| API | One tier route; one debug route per effect returning its knobs and its scope timing; weather and fog settable per world. |
| Visual test | The Look Lab, with a written prediction and a control per effect, plus the before and after stills at fixed poses with the defect in frame. |
| Small test world | Lighting Lab and Look Lab, one chunk each. |
| Performance tiers | Section 2 (G1 to G4). Each phase fills the 4a table when measured. |
| Chunks invisible | G8. |
| Validation depth | L2 for every pass (a measured invariant on the real image), L4 in the live engine and in one packaged game per phase. |

---

## 7. Risks

| Risk | Mitigation |
|---|---|
| Ghosting or smear on movers | Reactive class in P2a, true motion per class in P2b, stress clips as the gate |
| Vegetation turns soft under the temporal pass | Motion-scaled clamp, sharpness measured against baseline, weight is a knob |
| The prepass grows and costs more than it saves | Added class by class, each measured; the static prepass alone saved 7 to 8 ms |
| Occlusion darkens walls the way the old sky trace did | Section 5, the wall-facing-a-wall case, `ambient_model_check.py` |
| Jittered light visibility is noisy where history is thin | Off by knob falls back to today's two-endpoint filter |
| Rigs and tests read a different image than before | G5 |
| Editor and packaged game diverge | G7 |
| Fog applied twice during the move to the composite | One commit removes the per-fragment call and adds the composite call; haze equality is the red test |
| Laptop cannot afford the moonshot | That is what the tier knobs are for; the 30 tier is defined by what the laptop shows |

---

## 7a. Measured cost and the tier defaults (2026-12-26)

**What was measured.** Commit `153ea991`, Release, laptop RTX 1000 Ada (6 GB), 14:00, by
`tools/perf_harness.py sample` (settled, pose-verified, 240 GPU frames per sample, 4 interleaved repeats
per pose). Each row is one effect switched on alone and is the median of the four paired differences
against everything off at the same pose, in ms of GPU frame. Rows and raw samples:
`docs/evidence/look/cost/{ab.json,looklab.jsonl,ravenmere.jsonl}` (git-ignored). Ravenmere is the town
scene (scene id and a street voxel checked before, scene id after; engine log 0 errors).

| Effect (alone, against everything off) | Lab overview | Lab bays | Lab lamp bay | Town street | Town spawn | Town interior stair |
|---|---|---|---|---|---|---|
| **Everything off: GPU frame, ms** | **19.5** | **16.7** | **16.8** | **21.8** | **28.1** | **31.2** |
| P1 bloom + dither + metered exposure | +0.12 | +0.12 | +0.13 | +0.11 | -0.01 | +0.15 |
| P2 temporal anti-aliasing | +0.54 | +0.47 | +0.55 | +0.49 | +0.53 | +0.61 |
| P3a contact shading | +1.04 | +0.56 | +0.86 | +1.01 | +1.19 | +1.15 |
| P3b tiled light lists | +0.05 | +0.15 | +0.05 | -0.49 | -0.48 | +1.38 |
| P3c soft local-light shadows | +5.10 | +2.44 | +10.62 | +9.83 | +21.78 | +46.28 |
| P4a fog (reference density) | +0.12 | -0.03 | +0.02 | +0.03 | +0.02 | +0.07 |
| P4 fog + shafts + lamp glow | +0.56 | +0.16 | +0.49 | +0.94 | +1.85 | +1.43 |
| P5 reflections (all three) | +1.74 | +0.82 | +0.51 | +1.95 | +2.61 | +2.08 |
| P6 far ambient + edit refresh | +4.01 | +0.43 | +0.17 | +1.57 | +0.72 | +0.52 |
| P7 weather: storm preset | +0.27 | +0.29 | +0.44 | +0.26 | -0.44 | -0.03 |
| Everything on, clear sky | +21.39 | +7.80 | +15.12 | +21.85 | +35.59 | +64.08 |
| Everything on, storm | +21.14 | +8.31 | +15.26 | +21.37 | +32.41 | +63.21 |

**Reading it.**
- Soft local-light shadows are the outlier: 2 to 46 ms, growing with the number of lamps in view (the
  interior stair has the most). Nothing else exceeds 3 ms at a town pose.
- Everything together costs more than the rows add up to (Lab overview: 13.4 summed, 21.4 measured).
  The cause was not isolated; soft shadows are the likely multiplier.
- Tiled light lists save about 0.5 ms outdoors in the town and cost 1.4 ms on the interior stair.
- The far ambient cascade costs 4 ms at the Lab overview and 0.5 to 1.6 ms in the town.
- Repeat spread at the town spawn pose is wide (townsfolk walk through it); read that column as +-1 ms.
- **Not in this table:** volumetric clouds, dim-light sampling, the 64 extra lights, 36-direction
  ambient (built after it; see the rows below the table when measured), CPU frame time, and any
  RTX 4090 number (**owed**; the tier names are frame-rate targets on the target machine, and the
  laptop does not reach 60 fps in the town with everything off).

**The rule used to set the defaults.** A tier may spend about 15% of its frame on these effects, at the
worst town pose: 5 ms at 30, 2.5 ms at 60, 1.25 ms at 120, 0.6 ms above. Moonshot takes everything.
Fog and weather are world state (`docs/Weather.md`) and are in no tier column: a tier decides whether
shafts and lamp glow are drawn in the fog a world asks for, never whether the fog exists.

| Effect | moonshot | 30 | 60 | 120 | above |
|---|---|---|---|---|---|
| Bloom, dither, metered exposure (max 1.5x) | on | on | on | on | on |
| Temporal anti-aliasing | on | on | on | on | off |
| Contact shading | on | on | on | off | off |
| Tiled light lists (+64 lights) | on | off | off | off | off |
| Light shafts, lamp glow in fog | on | on | off | off | off |
| Far ambient cascade | on | off | off | off | off |
| Ambient edit refresh | on | on | off | off | off |
| Reflections | on | off | off | off | off |
| Soft local-light shadows, dim-light sampling | on | off | off | off | off |
| 36-direction ambient | on | off | off | off | off |
| Volumetric clouds | on | on | on | off | off |
| Measured total, worst town pose (ms) | 46 | 2.1 (fourth run) | 2.1 (fourth run) | 0.8 | 0.3 |

The engine's default tier is 60.

**Second run: what was built after the first table, and each tier's total.**

| Second run, commit `4d15dc56` (3 repeats) | Lab overview | Lab sky | Lab lamp bay | Town street | Town spawn | Town interior stair |
|---|---|---|---|---|---|---|
| **Everything off: GPU frame, ms** | **19.8** | **13.2** | **25.6** | **23.2** | **29.3** | **32.0** |
| P8 clouds, 96 steps | +0.03 | +0.91 | +0.05 | +0.34 | -0.43 | +0.02 |
| P8 clouds, 48 steps | +0.02 | +0.53 | -0.04 | -0.05 | -0.39 | -0.02 |
| P3b tiled lists + 64 extra lights | +0.57 | +0.00 | -0.11 | +0.61 | +1.41 | +3.55 |
| Soft shadows + tiled + anti-aliasing | +5.80 | +0.51 | +11.18 | +10.85 | +23.16 | +50.66 |
| the same + dim-light sampling | +5.28 | +0.52 | +9.92 | +5.55 | +12.01 | +33.52 |
| P6 36-direction ambient | +0.60 | +0.74 | +0.55 | +0.73 | +1.30 | +0.64 |
| **Tier "above" defaults** | +0.24 | +0.20 | +0.15 | +0.25 | -0.27 | +0.07 |
| **Tier 120 defaults** | +0.70 | +0.68 | +0.64 | +0.75 | +0.78 | +0.57 |
| **Tier 60 defaults** (as measured: with tiled lights) | +3.12 | +1.76 | +1.44 | +2.67 | +3.65 | +5.65 |
| **Tier 30 defaults** | +7.36 | +2.07 | +2.09 | +4.54 | +3.97 | +5.71 |
| **Moonshot defaults** | +22.63 | +3.48 | +12.67 | +16.24 | +22.36 | +45.97 |
| Tier 60 defaults, storm | +3.60 | +2.50 | +1.86 | +2.71 | +3.06 | +5.46 |

- Clouds cost under 1 ms even with the sky filling the view; they stay on down to tier 60.
- **Tiled lights moved from tier 60 to tier 30 after this run.** With the 64 extra lights they light
  more lamps, and that costs 3.5 ms on the town's interior stair (1.4 ms before the extras). The tier 60
  row above was measured WITH them (5.7 ms at the stair, over its 2.5 ms share); without them the
  first table gives about 2.2 ms there. Tier 60 was not re-measured after the move.
- Dim-light sampling takes a third to a half off soft shadows in the town (50.7 to 33.5 ms on the
  stair, 23.2 to 12.0 at spawn). Soft shadows remain a moonshot-only effect on this machine.
- **Third run, 2026-12-27, on the final defaults** (3 repeats, fresh launches; `cost/looklab3.jsonl`,
  `looklab4.jsonl`, `ravenmere5.jsonl`). Tier 60 after tiled lights moved: +1.6 to +1.9 ms on the Lab,
  +1.65 / +1.95 / +1.99 ms in the town (stair, spawn, street), inside its 2.5 ms share. Tier 30 measured
  +6.65 ms at the Lab overview, so **the far ambient cascade moved to moonshot only**; after that tier
  30 is +2.3 to +3.0 ms on the Lab and +5.36 / +3.73 / +2.94 ms in the town. The stair is 0.4 ms over
  the 5 ms guide; kept, because the lifted light cap is what tier 30 buys there. Depth of field adds
  +1.2 to +1.4 ms at tier 60. Motion blur read +0.0 ms, but the camera was still, so it took no taps:
  its cost in motion is not measured. Both are off in every tier.
- **Fourth run, 2026-12-27: tiled lights are moonshot only.** Tier 30 still read +5.3 to +5.5 ms on
  the town's interior stair. Removing one effect at a time there (`cost/ravenmere7.jsonl`): without
  tiled lights +1.42 ms; without shafts +5.19; without lamp glow +5.31; without edit refresh +5.35. The
  extra-lamp count is not the cost (`lights.extra_max` 0 / 24 / 64: +5.01 / +5.53 / +5.55,
  `ravenmere6.jsonl`): walking the tile lists costs about 3.9 ms in that room, more than the lights
  it skips save, so its only value is the lifted lamp cap. With it at moonshot only, on the final
  defaults (`ravenmere8.jsonl`, 3 repeats): tier 60 +1.59 / +2.14 / +1.91 ms and tier 30 +1.55 / +2.14 /
  +2.01 ms (stair, spawn, street). Tier 30 now differs from tier 60 by light shafts, lamp glow in fog
  and the ambient edit refresh, and has about 3 ms of its share unspent on this machine.
- **Sharpening after the resolve** (`cost/looklab9.jsonl`, 3 repeats): +0.00 / +0.08 / +0.05 ms at tier
  60 on the Lab (bays, lamp bay, overview). Tier 60 with it against the old look: +2.0 / +2.3 / +1.8 ms.
- **Motion blur with the camera moving** (shuttling 3 m at 10 u/s in front of the Lab posts, 8
  interleaved 360-frame windows): +0.08 ms at shutter 0.5, +0.11 ms at shutter 1.0.
- Moonshot costs 16 to 46 ms in the town on the laptop. That is its definition (the best look,
  measured), not a tier to play at here.
- "Everything off" drifted between the runs (Lab lamp bay 16.8 then 25.6 ms): each row is a paired
  difference inside its own run, so the rows hold; the absolute baselines do not compare across runs.

## 8. Ledger

| Phase | State | Evidence |
|---|---|---|
| P0 baseline, tier setting, Look Lab | **done on the laptop, four scenes owed** (2026-12-22). Tier setting: `Core::QualitySettings`, `GET`/`POST /api/quality`, both hosts. Look Lab: `tools/look_lab.py` + `LookLab` project, loads from its saved world and verifies cube for cube. Baseline: Look Lab (14 poses, 5 clips) and Ravenmere town (3 poses, 2 clips), laptop only. Owed: RTX 4090 numbers; Lighting Lab, forest, WorldForge hill and lake-shore scenes; the tier saved in `GameSettings` and shown in the settings UI; one packaged-game check of the route (G7) | `docs/evidence/look/p0/README.md`; `QualitySettingsTest` (9) |
| P1 bloom, exposure, dither | **built, default off, AWAITING OWNER SIGN-OFF** (2026-12-22). Reshaped to JC Voxel's design and constants after the owner's direction (first version in `62edb74c`): five-level pyramid, brightest-of-four extract with a ceiling, sideways streak, intensity 0.08; its meter and adaptation; its dither. All three are ready to judge. Metered exposure was calibrated to our worlds (key 0.12, 1x to 1.5x the authored exposure; the reference's 0.5 and 1x to 5x washed out daylight and turned night to day) - the maximum is a look choice for the owner, sheets in `docs/evidence/look/p1/exposure/`. Pack re-taken and cost (+0.13 ms), dither and clipped-pixel fraction re-measured on this version 2026-12-25. Packaged-game check (G7) done at one view: same switches, same passes, off/on controls clean (the packaged game's camera route did not move the view, so one view only). Sun in frame checked (exposure holds at 8, bloom adds a faint rim). Window resize with the effects on checked (five sizes). Owed: RTX 4090 | `docs/evidence/look/p1/README.md`; `LightingPipeline.md` section 6 |
| P2a surface prepass, temporal resolve | **resolve built, default off; surface prepass not started** (2026-12-25). Built in this order (resolve first, from depth and camera only) so the trail on movers is measured before the class attachment that removes it. Reference design and constants (`taa.wgsl`): Halton 8 jitter, history 0.92, Catmull-Rom history, velocity-scaled clamp, 5-10% depth disocclusion. Look Lab, laptop: edge crawl and flicker fall at all 7 poses, +0.19 to +0.24 ms. Movers are marked the reference's way (a reactive value in the scene image's alpha: debris, kinematic groups, fracture bodies, opaque characters; mask view verified on the Look Lab) in place of the planned class + normal attachment, which waits for P3, the first phase that reads a normal. A door swinging at 60 deg/s showed no visible trail with the mask ignored or used (one mid-swing still each). **Open: still frames soften (mean gradient -15 to -30%), which the gate forbids and the reference does not correct.** Stress 2026-12-25: a figure running at 4 m/s left a speckled trail the first mask did not remove (73 trail px against a noise floor of 11-12); fixed by counting a marked mover as moving (0-2 px). Fast strafe, fast spin and three camera cuts show no ghosting. **Wind-blown grass goes visibly soft with the resolve on (not addressed).** **A blast loses the GPU device on the stress rig (BodySimGpu fence -4), with or without this branch's shader changes: the blast test is blocked and the fault is not investigated.** Ravenmere town day and night captured (crawl 2.06% -> 0.09% on the street, sharpness -15 to -27%, no artefact seen in two pairs). Packaged game checked (one view: the pass runs in the game's own host, 33.8% of pixels change, controls 0.00% / 5.05%). Not done: debris, water, scene transition, far coordinates. Pack: `docs/evidence/look/p2/README.md` | |
| P2b mover motion | **built for kinematic objects, debris and opaque characters; default off with the resolve** (2026-12-26). Kinematic objects and debris are marked only while they move (at rest the camera reprojection is exact). Opaque characters get a mover velocity pass from last frame's bone matrices. Not done: fracture bodies (still on the mark), translucent characters, a real break (blocked by the fracture-body device loss), crowds, packaged game, RTX 4090. | `docs/evidence/look/p2/README.md` (movers, tracked) |
| P3a occlusion | **built, default off, smoke-checked on the Look Lab** (2026-12-26). Reference design: 2 cosine rays, 2.4 m reach, linear hit-distance share, ambient only. Decisions: read by next frame's forward shaders through a distance-matched reprojection instead of a prepass; no spatial filter. Owed at the end: pack, cost, Ravenmere | `docs/LightingPipeline.md` section 6, Screen effects |
| P3b tiled lights | BUILT 2026-12-26, default off (supersedes the same-day deferral). CPU-binned 64 x 36 screen tiles read by voxel.frag; deviations from the plan stated in LightingPipeline.md. Smoke check, Look Lab night: 10.0 lights per tile on average; lamp bay and emitter poses 0.0% of pixels changed off vs on; the two poses that changed (overview 4.3%, movers 24.2%) differ only on blowing grass and the animated figure, which do not read the tiles. Cost not measured. | `docs/LightingPipeline.md` section 6, Screen effects |
| P3c soft local shadows | BUILT 2026-12-26, default off. Reference design (jittered target inside the emitter, 2 rays + more in penumbrae; here +2, not +4). Needs the temporal resolve on to look smooth. Smoke-checked on the Look Lab at night. | `docs/LightingPipeline.md` section 6, Screen effects |
| P4 fog, shafts, sky | BUILT 2026-12-26, default off. Height fog + sun shafts from the shadow map + probe-field glow + local-light glow. Sky model untouched (the existing sky stays). Water/glass not fogged. Smoke-checked on the Look Lab by day; the night local-glow check predates the depth-read fix. | `docs/LightingPipeline.md` section 6, Screen effects |
| P5 reflections | BUILT 2026-12-26, default off. Sky reflection + half-res mirror-ray trace through the occupancy with screen colour at on-screen hits and an ambient+sun estimate elsewhere. Every pixel traces (no roughness outside the forward shader). Visible on metal, glass, ice and (P7) wet ground. Smoke-checked on the Look Lab. | `docs/LightingPipeline.md` section 6, Screen effects |
| P6 ambient cascade, edit refresh | BUILT 2026-12-26, default off. Far cascade (4 u spacing, 192 u wide, limited in practice by the 128 u occupancy box) read by voxel/character fragments and by near probe rays; edit boost (16 frames, every-frame retrace near the edit). NOT built: 36 ray directions. Edit refresh and the ambient check were run 2026-12-26 (next column). | `docs/LightingPipeline.md` section 6, Screen effects **Exercised 2026-12-26:** opening the roofed bay's roof (Look Lab, far cascade on), the bay reached 90% of its new brightness in 1.44 s with `ambient.edit_refresh` on against 9.58 s and 9.71 s with it off (two runs each; `docs/evidence/look/final/p6_edit/series.json`). `ambient_model_check.py --check` on the lighting-lab project with the far cascade off then on: A1 1.22 / 1.08, A2 0.074 / 0.073, A4 2.78 / 2.40 all PASS both ways; A3 FAILS both ways because the rig's one-micro roof does not build on the 1/8 m world (0 of 3969 cells), so A3 is not a reading of the model. |
| P7 weather | BUILT 2026-12-26, default off, smoke-checked on the Look Lab only (rain+wet+puddles and snow; log clean). Reference surface constants; rain is a screen-space shell pass, not particles (deviation, stated). Not built: presets, game.json/world persistence, splashes, falling snow, wind slant, weathering of grass/foliage/characters/far terrain. | `docs/LightingPipeline.md` section 6, Screen effects |
| Weather system | BUILT 2026-12-26 after the owner asked for general weather support: weather is world state (`docs/Weather.md`), set by `game.json` "weather", `/api/weather` or MCP; nine presets, transitions, wet ground / puddles / snow cover that build and clear over time, overcast sun dimming, wind, falling snow. Unit tests `WeatherSystemTest` (10) pass; live on the Look Lab: every preset, a 4 s transition read mid-blend, wetting then drying, bad input refused, reset returns the image to within grass-sway noise of the start; log clean. Preset values and rates are mine, untuned. NOT done: sky clouds, far terrain stays sunlit under overcast, automatic weather, save/load of current weather, sound, packaged-game check (scaffold edited, not regenerated), Ravenmere. | `docs/Weather.md` |
| P2 leftovers | DONE 2026-12-26 (`fed00f4f`), checked live on the Look Lab: fracture bodies are marked as movers only while awake (4.39% of the view awake, 0.87% asleep = the empty-ground baseline; CPU body solver, because the GPU body solver still loses the device); a translucent ghost draws translucent and is marked by its silhouette. Numbers and images: `docs/evidence/look/final/README.md`. |
| Tier defaults | **ON 2026-12-26** from the 7a cost table (default tier 60: bloom, dither, metered exposure, anti-aliasing, contact shading, tiled lights, clouds). Decided by me under the owner's goal; the table is the place to change it. | `QualitySettingsTest.TierDefaultsAreTheMeasuredTable` |
| P8 clouds | BUILT 2026-12-26 from the reference's design and constants; cover follows the weather's overcast. Decisions: one image not two, no ground shadow, CPU noise, quarter strength at night. Smoke check Look Lab day / night / storm / snow, log clean. | `docs/LightingPipeline.md` Screen effects |
| Look defects | 2026-12-26: storm sky and far terrain grey and hazed (was blue and sunlit); rain streaks straight under wind and denser (8 shells); grass and leaf cards write a reactive share for the resolve; stand-in fog density 0.03 -> 0.01 and fog comes from weather only; water and glass take fog. Each seen in a still on the Look Lab; grass softness not re-measured in motion. | `docs/evidence/look/smoke/` (git-ignored) |
| Owed items | 2026-12-26: 64 extra point lights behind the tile lists + dim-light sampling (P3b); `reflect.roughness_max` 0.6 (P5; the reference's 0.4 left our Metal untraced); 36-direction ambient (P6); weather saved with the world + automatic per-biome weather (unit-tested; live: automatic weather stepped through presets on the Look Lab). Not exercised live: a save / reopen round trip, a scene with more than 32 lamps. | `docs/Weather.md` |
| Lens extras | BUILT 2026-12-27, off in every tier as the reference ships them: camera motion blur (`motion_blur.*`) and depth of field (`dof.*`) inside the tone-map pass, from the reference's `motion_blur.wgsl` / `dof_*.wgsl` and constants. Smoke check on the Look Lab: focus at 3 m blurs the far posts and sky, focus at 60 m blurs the near grass, auto focus keeps the middle of the view sharp; a 10 u/s forward dolly streaks the frame edges and keeps the centre sharp. Decisions: one pass where the reference has four; no per-object motion; auto focus has no easing. Cost not measured. Also: storm cloud cover now reaches 100% (was 88%, blue gaps). Lit particles and smoke: not built. | `docs/evidence/look/smoke/lens/` |
| Finish checks | 2026-12-27, Look Lab unless said: rain fades in from 1.5 to 5 m (the long bright near streaks are gone in stills from above and level); blown grass under anti-aliasing is 9% softer on the gradient measure (10.57 to 9.64, three stills each; it was 16%), which is the size of the aliasing the pass removes, and no more is planned; 48 lamps on open ground at night light visibly more of the rig with the lifted cap (tier 30) than with 32 (22% of pixels differ, bright pixels 297k against 275k); reflections on the wet Ravenmere street in a storm change 20% of pixels at moonshot and show sky and buildings in the road, and roughness limit 0.6 against the old 0.4 changes 5.6%; storm sky solid with full cover. Seen and not looked into: a white disc at the end of the street in one Ravenmere day still at tier 60. | `docs/evidence/look/smoke/finish/` |
| Finish checks 2 | 2026-12-27: **weather saved with the world, live** - storm set, `POST /api/world/save`, engine restarted, `GET /api/weather` returned the storm (owned, rain 1.0, overcast 0.85); reset, saved and restarted again returned no weather. **Blown grass against ground truth** (`tools/look_taa_truth.py`, grass pose, wind frozen): gradient off 7.43, supersampled truth 7.36, pass on 7.45; error against truth 4.36 off, 4.32 on - the pass is within 1.2% of the truth and closer to it than no anti-aliasing, so the softness seen with wind running (9% on the gradient measure) is aliasing removed, not blur. **All nine weather presets recorded in Ravenmere** as well as the Look Lab; seen in them: mist and drizzle barely differ from clear over a 40 m street, and snow settles on some wall faces in a blocky pattern (not looked into). | `docs/evidence/look/smoke/finish2/`, `final/ravenmere/weather_*` |
| Scope decision: the three bullets pasted after the goal | 2026-12-27, decided by me: they are EXCLUSIONS. The pasted text is my own "left out on purpose" list and keeps its reasons ("other sessions own that code... doing it here would collide", "they are not the look"). Not built here: physics and destruction (deep-dive items 7 to 11), tooling (headless capture, profile regression compare, generated tool verbs), lit particles, smoke. Built anyway from the third bullet, default off: motion blur and depth of field. If the owner meant them as added work, physics needs agreement with the sessions working in the main checkout and the material-simulation worktree first. | this ledger |
| Blown grass under anti-aliasing: RESULT | **FIXED 2026-12-27, measured on the grass itself.** The row below measured the whole viewport, which at that pose is half trees and sky; that hid where the loss was. On a grass-only crop (lower 45% of the view), wind running, six stills per setting, two rounds, gradient relative to anti-aliasing off: resolve without sharpening 0.951 and 0.953; **shipped (with the sharpening step) 0.988 and 1.001**; the supersampled truth of the same pose is 0.972. So blown grass was 2% softer than the truth and 5% softer than no anti-aliasing, and is now level with no anti-aliasing. Wind is not the cause: with effect time frozen the unsharpened resolve reads the same (0.962), and making blades give up all their history only moved the whole-view number by 4% while adding shimmer. The remaining whole-view difference (about 6%) is in the tree canopy and distant foliage, not the grass. | `docs/evidence/look/smoke/finish2/sharpen_shipped/grass_crop.json` |
| Blown grass under anti-aliasing (first, whole-view measure) | 2026-12-27, superseded by the row above. Added a sharpening step on the resolved image in the tone-map pass (`taa.sharpen` 0.2; 4-neighbour unsharp clamped to the neighbourhood, so no halos), stronger where the resolve gave up history (`taa.sharpen_moving` 2.0, read from the scene target's alpha through a new binding 5). Not in the reference. Measured on the Look Lab grass pose with wind running, gradient against anti-aliasing off (10.66): no sharpening 9.63 (-9.6%), shipped 10.00 (-6.1%), `sharpen_moving` 5: 10.18 (-4.5%). Walls and posts come level with anti-aliasing off (6.14 against 6.17; 10.36 against 10.39). What failed: a global strength high enough to close the grass gap over-sharpens walls (0.7: grass -2.3%, materials +4.7%); letting blades give up 75% of their history where they give up 45% changed nothing (9.67); the motion-weighted term is limited by the clamp. With wind frozen the pass matches the supersampled truth (row above), so the remaining 5% is blades that moved between the frames being blended. Left there. | `docs/evidence/look/smoke/finish2/sharpen/` |
| Final pack v3 | RE-CAPTURED WHOLE 2026-12-27 on the final code (64 pairs: Look Lab 37, Ravenmere 27; every clip accepted by the recorder; both logs 0 errors; town scene verified before and after). Replaces v2. Unit tier (4657 of 4675, the same 3 older failures) and the packaged game (tier 60, defaults on, rain from its `game.json`, 36.9% of pixels against the old look, log 0 errors) re-run on the same build. | `docs/evidence/look/final/README.md` |
| Verify, final defaults | 2026-12-27 on the build with tiled lights at moonshot only: fast unit tier 4657 of 4675 pass, the same 3 older failures, 13 skipped, 2 pass alone; packaged LookLabGame rebuilt: tier 60, default effects on, rain from its `game.json`, default against old look 37.2% of pixels, log 0 errors; Ravenmere day, storm, night, scene verified before and after, log 0 errors. | `final/packaged/game_check.json`, `smoke/finish/ravenmere/` |
| Verify, final code | 2026-12-27 on the far-cascade-moved build: fast unit tier 4657 of 4675 pass, 3 failed (the two FloraForge parity tests and the barrow-floor test, which predate this branch), 13 skipped, 2 pass alone (`WorldReads.Cost`, `PlayerTurnControllerTest.AreaSpellHitsMultipleTargetsInRadius`); packaged LookLabGame rebuilt: tier 60, default effects on, rain from its `game.json`, default against old look 37.1% of pixels, log 0 errors; Ravenmere day, storm, night with the town scene verified before and after, log 0 errors. | `docs/evidence/look/final/packaged/game_check.json`, `smoke/finish/ravenmere/` |
| Verify (goal item 6) | 2026-12-27: fast unit tier 4658 of 4675 pass, the 3 failures (two FloraForge parity, CharacterStanding barrow floor) predate this branch; packaged LookLabGame came up at tier 60 with the default effects on and in rain from its own `game.json` weather block, log 0 errors; Ravenmere town captured day, night and storm, scene verified before and after, log 0 errors. | `docs/evidence/look/final/packaged/game_check.json` |
| Final pack v2 | CAPTURED 2026-12-27 at `16ab351a`: old look vs each tier (Look Lab all five, Ravenmere 60 and moonshot), nine weather preset clips, storm and snow in the town. Supersedes the row below, whose files moved to `final/earlier_all_on_vs_off/`. Open: storm sky shows blue gaps with clouds on; a possible smear in the posts walk; neither investigated. | `docs/evidence/look/final/README.md` |
| Final pack | CAPTURED 2026-12-26 at `fed00f4f`: `docs/evidence/look/final/` (Look Lab + Ravenmere town; everything off vs on, one pair per effect, clips), index in its README. Owner comparison 2026-12-26: the combined look is better than off (the bloom / foggy light is the most visible change and is liked); the rain clip "showed promise". No per-knob values were ruled on (fog density, exposure maximum still mine). Decisions taken without asking: weather shown on top of "everything on", not inside it; contact shading and soft shadows compared against anti-aliasing alone. |
| P8 clouds | undecided | |
