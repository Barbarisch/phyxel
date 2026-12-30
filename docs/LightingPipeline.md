# Lighting Pipeline

**Last updated: 2026-12-13.** THE current-state reference for how this engine lights a frame.
Current switched-world clarification: VoxFound occupancy is native 8 cells/m (legacy occupancy
remains 9 cells/m), emissive material faces carry an explicit self-lit flag on every orientation,
and `voxel.frag` gives the strongest finite-area emitter at each fragment a nearest/far two-endpoint
visibility filter capped at one extra occupancy march. The GI probe update also injects a bounded,
visibility-tested share of the strongest local point/area source as diffuse room bounce; direct
local lighting remains owned by the forward fragment pass.
Every change to a lighting or shadow shader, to the cascade fit, to the occupancy traces, or to
the probe field **updates this document in the same commit** (see §0.4 — the check in
`tools/lighting_doc_check.py` fails the build otherwise). Plans and their history live in
[`UnifiedLightingPlan.md`](archive/UnifiedLightingPlan.md) and [`NearShadowCascade.md`](NearShadowCascade.md);
those are narratives with superseded sections. **This file states only what is true now.**

> **Why this rewrite (2026-09-17).** The previous version (2026-08-11) still described the deleted
> flood-fill skylight and block light, said the sun was "sky-gated", and called the character shader
> "not on the shared model". Reading it, an agent concluded the wrong things three times in one day
> and shipped a wrong shadow fix (Ravenmere G-135). The per-receiver matrix in §0 is derived from the
> shader source, function by function, and is the thing to keep true.

---

## 0. The model — what each term answers, who computes it, who consumes it

### 0.1 The questions a lit pixel asks, and the ONE answer to each

| # | Question | The answer (function, file) | Resolution / range | Who may NOT answer it |
|---|---|---|---|---|
| A | What colour is the sun / sky fill / haze / moon right now? | Atmosphere model (§1), `Atmosphere.cpp` ↔ `atmosphere.glsl`, into `ubo.sunColor / ambientColor / haze* / moonColor` | per frame | any hand-tuned ramp |
| B | **Is the straight line to the sun blocked?** (direct sun) | The **shadow map**: `phxShadowPCSS` / `phxShadowFast` in `lighting.glsl`, near ∪ mid cascades (`min`), far cascade for far LOD meshes | near 0.02 u, mid 0.11 u, far ~0.9 u texels; 40 / 420 / 1600 u | any sky/enclosure scalar. Inside shadow coverage `phxSunGate` returns 1 — see rule R1; beyond it the probe field's enclosure gate (`phxSkyAccessOf`) stands in |
| C | Where does the sun fall once nothing blocks it? | `pbrBRDF` (ground, Cook-Torrance) or Lambert/Blinn-Phong (vegetation, characters, glass) × `ubo.sunColor` | per fragment | — |
| D | **How much indirect light (sky + bounces) arrives here, per direction?** | The **probe field**: `gi_probe.comp` traces 18 directions per probe through the **micro-resolution occupancy** at its active density (legacy 9/u, VoxFound 8/u; reach 16 u; since GI-2 `phxDdaTraceProbe`: the micro march for the first unit, then cube cells with micro only inside mixed cubes; same hit and normal as the micro march), adds a bounded visibility-tested local-light fill, and stores an **ambient cube** (six cosine lobes ±X ±Y ±Z); `phxGiIrradiance` in `gi_field.glsl` samples it trilinearly (buried and back-facing probes weighted out) for the receiver's normal | 55,296 probes, 48×24×48 at 2 u around the viewer, 1/8 refreshed per frame; outside the grid = open sky | **no receiver traces its own sky** (rule R9). `phxSkyVisibility` is deleted from GLSL; the probe pass bounces off the field itself. Direct point/spot light stays in the forward pass; the probe injection is later-bounce fill only |
| E | What is the ambient fill? | `phxAmbient(worldPos, N, occBox, grid, ubo.ambientColor)` in `gi_field.glsl`: the probe field's answer (D) + the floor `kAmbientFloorAtmos`, faded into the analytic open-sky hemisphere `phxAmbientAtmos(N, 1.0, …)` over the grid's outer 4 probes and wherever the field is off | per fragment (ground, glass, foliage, characters), per blade vertex (grass) | a second ambient formula anywhere; `phxAmbientAtmos` with a sky scalar ≠ 1.0 (rule R9) |
| F | Does a point/spot light reach here? | `phxLightVisibility` (`occupancy.glsl`): one walk from the surface to the emitter, emitter run-length excluded; since L3a (2026-09-25) the TWO-LEVEL walk (`phxSegmentBlocked`: cube cells, micro only inside mixed cubes), equal to the micro march (`LightVisibilityTwoLevelEqualsTheMicroMarch`) | per fragment, 32 point + 16 spot, forward loop | — |
| G | Moonlight | same directional path as C, **unshadowed**, scaled by the probe field's enclosure gate `phxSkyAccessOf` (no moon shadow map) | — | — |
| H | Emission | material emissive tint (`isEmissive` path in `voxel.frag`); block light **no longer exists** (U7 stage 2) | — | — |
| I | Distance haze | `phxAerialPerspective` | per fragment | — |
| J | Tone map / exposure | **once**, `phxTonemap` in `post_process.frag` (AgX, exposure 8.0) | per frame | scene shaders (none call it any more) |


### 0.2 Receiver matrix — every shader that lights a surface (from the source, 2026-09-17)

| Shader (pipeline) | Sky access (D) | Ambient (E) | Direct sun (B × C) | Shadow filter / cascades | Moon | Point/spot (F) | Haze | Notes |
|---|---|---|---|---|---|---|---|---|
| `voxel.frag` — static chunks, kinematic voxels (doors, furniture), GPU debris | probe field, shading normal (`phxSkyAccessOf` for the gates) | `phxAmbient` | `pbrBRDF × shadow × phxSunGate` | PCSS, mid ∪ near | yes, × enclosure gate | yes, with visibility trace | yes | `vSkyLight` varying is a dead constant 1.0; the kinematic `setLightSampler` feed is not read here. **Surface modifier (P4 damage cracks, `crack.glsl`):** on damaged STATIC CHUNK faces only, albedo and roughness are modified BEFORE lighting — crack pixels darken ×0.18 and go fully rough. It consumes no lighting input and feeds none; it is a material-state treatment in the same class as `vState` charred/wet. Reachable only on `static_voxel.vert` — the kinematic and dynamic paths hardcode `flags = 0u`, so damage bits and the world-position seed are both unavailable there. **Transparent faces (instance bit 1) are DISCARDED here** — they are drawn by the OIT pass only (2026-09-23, `docs/GlassTransparency.md` §1). Transparency is decided by the material's bit, never by texture alpha. **Also fed by `voxfound_face.vert`** (the 1/8 m voxel-foundation preview, `docs/VoxelFoundationPlan.md` F2.2): same outputs as `static_voxel.vert`, `vSkyLight` 1.0, normal-offset 0.15 for the shadow coord; its faces cast into mid ∪ near through `voxfound_face_shadow.vert` (F2.4; casters culled per chunk by today's rule + the light frustum, F2.12, with an optional per-cluster multidraw path that reads the origin from the shadow layout's set 0); texture word from the set-1 material/face table, instance = the 8 B record (F2.5). **And by `voxfound_face_mdi.vert`** (F2.11): identical outputs; only the chunk origin differs in source (per indirect draw from a set-1 table via `gl_DrawIDARB`, camera split into whole metres + rest). **LOD discard (F2.14):** a fragment whose flags have bit 23 set (only the two voxfound face shaders set it; static faces' flags are 16 bits) is discarded unless its pyramid level is the one picked for its own distance and pixel (4x4 Bayer over a half-level band, quarter-level slack; CPU reference `VoxFound::lodKeeps`). It reads no lighting input and changes none. The preview's casters are level 0 unless `{"lod_casters":true}` (F2.14, off by default): then `voxfound_face_shadow_lod.vert/.frag` (own layout: set 0 = chunk data, 92 B push, vertex + fragment) apply the same test at each CASTER fragment (its own camera distance, Bayer of the shadow texel), with the level floored at `lodTexelFloor` = log2(8 x the cascade's texel) |
| `transparent_voxel.frag` — glass (OIT) | probe field, face normal | `phxAmbient` | Blinn-Phong × shadow × `phxSunGate` | PCSS, mid ∪ near | no | yes, with visibility trace | — | **LIVE since 2026-09-23. From `7a36910f` until then `main()` opened with an unconditional `discard`, so every column of this row described DEAD CODE** — glass was drawn by `voxel.frag` and was see-through only through texture cutout holes (`docs/GlassTransparency.md` §11). Samples albedo through the class-aware atlas path shared with `voxel.frag` (`voxel_world.glsl`; before, every 1024-class material fell to the placeholder). Each face is drawn ONCE (6 indices; the 36-index draw with `cullMode NONE` composited every surface twice). **Surface modifier (damage cracks on glass):** same `crack.glsl` field and world-position seed as stone, opposite tone — frosted: colour lifts toward white and coverage rises along the crack. `vSkyLight` varying is a dead constant 1.0 |
| `grass.frag` (+`grass.vert`) — blades | probe field per **blade vertex** (up normal): `vAmbient`, gate `vSky` | `vAmbient` (= **`phxAmbientUp`**, the up-facing fast path — see §2) | `0.85 × shadow × phxSunGate` | **Fast 4-tap**, mid ∪ near | no | yes, with visibility trace | no | wind sheen also × `vSky`; `grass_shadow.vert` computes neither (caster only) |
| `foliage.frag` — leaf cards | probe field per fragment (up) | `phxAmbient` (up) | `0.7 × shadow × phxSunGate` + backlit translucency × (0.25+0.75·phxSunGate) | **Fast 4-tap**, mid ∪ near | no | yes, with visibility trace | no | Also fed by `voxfound_foliage.vert` (1/8 m leaf sprigs, VoxelFoundationPlan F2.3) — `foliage.vert` with only the position decode changed; its casters are `voxfound_foliage_shadow.vert` (mid, like today's cards). Their leaves are NOT in the occupancy yet, so `phxAmbient` sees open sky around them |
| `voxfound_leafmass.frag` — the 1/8 m preview's coarse leaf mass (`docs/VoxelFoundationPlan.md` F2.14f) | probe field per fragment (up) | `phxAmbient` (up) | `0.7 × shadow × phxSunGate` + backlit translucency × (0.25+0.75·phxSunGate) — `foliage.frag`'s card model line for line, × 0.91 (the mean card shade) | **Fast 4-tap**, mid ∪ near | no | yes, with visibility trace | no | Its own pipeline pair (`voxfound_face.vert` / `voxfound_face_mdi.vert` + this; `RenderPipeline::ensureVoxFoundLeafPipelines`): the leaf-mass faces of a chunk range / the leaf-mass clusters (ordered last, a second multidraw with its own origin table) never go through `voxel.frag`. Albedo = the leaf texture's opaque average (16 taps at mip 1, alpha ≥ 0.5). Keeps `voxel.frag`'s LOD discard (flags bit 23). A branch inside `voxel.frag` was tried first and measured ~+0.5-1 ms at the ground poses with no leaf mass drawn (the shared shader's cost), so it is a separate shader |
| `character.frag` — animated characters | probe field per fragment, vertex normal | `phxAmbient` (N) | Blinn-Phong × shadow × `phxSunGate` | PCSS, mid ∪ near | yes, × enclosure gate | yes, with visibility trace | no | block-light term from the bake is 0 |
| `far_terrain.frag`, `far_tree_mesh.frag` — far LOD | open sky (outside the probe grid by definition) | `phxAmbientAtmos(N, 1.0, …)` = the field's own fallback | `ndl × shadow` | Fast 4-tap, **far cascade only** | no | no | yes | — |
| `water_surface.frag` — simulated (small-body) water, its in-scatter only | probe field at the surface point, up normal (`phxSkyAccessOf` for the gate) | `phxAmbient` (up) x the water's reflectance R | Lambert 1/pi x `ubo.sunColor` x shadow x `phxSunGate`, x R | **Fast 4-tap**, mid ∪ near | no | no | no | `waterLightAt` in `water_common.glsl` (WaterCore.md 21.3): deep water returns R = 0.02 (G, clear) .. 0.08 (turbid) of the light it receives (Mobley, Ocean Optics Web Book). The REFLECTION stays the atmosphere along the reflected ray (17.3), the specular the sun disc - both unshadowed. `water_render_core {scatter: "legacy"}` draws the pre-21.3 constant for A/B |
| `water.frag`, `water_cell.frag`, `water_underwater.frag` | none | own constants | unshadowed | none | — | — | — | own model. They compile `waterLightAt` (shared include) but pass `scatterLit = 0`: the sea keeps its constant in-scatter until large bodies are taken up (owner: small bodies first) |
| `sky.frag` | — | — | — | — | — | — | — | emits the atmosphere |

**Not a receiver:** `voxel_depth.frag` — the static depth prepass (P-DP, `docs/PerfProgram2026-09.md`),
**default ON since 2026-09-27** (§9), `POST /api/debug/depth_prepass`. It computes no light; it only decides which static
fragments exist, from `voxel_surface.glsl`, which `voxel.frag` shares (flag skips + the
`PHX_CUTOUT_ALPHA` cutout + the varied-tiling sample coordinates). **Changing any discard in
`voxel.frag` means changing it in `voxel_surface.glsl`**, or the prepass writes depth for a fragment
the shaded pass drops, and whatever lies behind it disappears.

Shared code: `lighting.glsl` (analytic hemisphere, shadow filters, `phxSunGate`, haze, tone map),
`occupancy.glsl` (occupancy query, DDA, light visibility; sky visibility for the probe pass only) and
`gi_field.glsl` (the probe field: `phxAmbient`, `phxGiIrradiance`, `phxSkyAccessOf`). **Never
re-inline any of it into a single shader** — five hand-synced copies is how grass went its whole life
with no shadow lookup, and `voxel.frag`'s private copy of the probe sampler is how the field stayed
a ground-only experiment for two weeks.

`phxGiIrradiance`'s general receiver rejects buried and back-facing probe neighbours, then uses a
short receiver-to-probe occupancy segment to reject a neighbour across a wall. Diagnostic scene mode
16 calls `phxAmbientNoVisibility`, which retains the same field, validity and interpolation but skips
only those segments; diagnostic mode 20 skips them only for geometric top faces. Production mode 0
always calls `phxAmbient` and keeps them. `phxSegmentBlocked` resolves the occupancy directory/pool
base once when both endpoints are in the same 32 u chunk, then reuses that exact address while walking
the cubes; a cross-chunk segment uses the general lookup. This is an address cache, not an occlusion
approximation: the mixed-cube micro DDA and all hit/miss answers are unchanged.

### 0.3 Rules — each one was a shipped defect

- **R1. Direct sun is the shadow map's answer wherever the map covers the fragment.** `phxSunGate`
  returns 1 inside the fitted volume (blending through the map's 12 % border fade) and the sky
  gate only outside it. Multiplying the sun by `skyVis²` on top of the map stamped a canopy's
  five-ray vertical footprint onto the ground as hard 1-m blocks beside the correct shadow —
  Ravenmere G-135, 2026-09-17. Beyond the maps the probe field's enclosure gate stands in.
- **R2. One ambient owner.** Every receiver calls `phxAmbient` (`gi_field.glsl`); the analytic
  hemisphere `phxAmbientAtmos` is called with sky = 1.0 only, as the field's fallback (enforced, R9).
  A receiver with its own ambient maths is a second lighting model.
- **R3. Near and mid cascades are min-composed, never selected.** `min(near, mid)` is the union of
  shadows, so a caster recorded in only one map still shades. The near map's border fade is the blend.
- **R10. Transparent materials cast NO shadow** (reviewer decision, 2026-09-23). `shadow.vert` reads
  the instance flags (location 3 — always bound, previously undeclared) and collapses faces with the
  transparent bit to a point outside the clip volume, in every cascade. A pane that passes ~80% of
  the light must not throw a solid shadow. Measured: ground under a glass roof 88.8 = no roof 88.8,
  Stone roof 60.6 (`tools/glass_phase4_checks.py shadow`).
- **R4. Grass casts into the near cascade only, and `GrassRenderPipeline::s_castShadows` is
  `false` by default** (a camera-following dark disc from above).
- **R5. Shadow-caster pipelines bake a static viewport: create them against the map they render
  into; `VK_COMPARE_OP_LESS`, never the scene's reverse-Z compare.**
- **R6. Occupancy flags gate every trace.** `ubo.occupancyBox.w`: bit0 occupancy readable, bit1
  light tracing (`VulkanDevice::setLightTracingEnabled`, default ON), bit2 sky tracing for the
  probe pass's bounce estimate (`setSkyTracingEnabled`, default ON), bit3 probe field readable
  (`POST /api/debug/gi`, **default ON** since G-141 — the kill switch, not a feature flag). With a
  bit clear the corresponding function returns 1.0 / false and the fallback buffer must not be read.
- **R11. The CPU never writes an occupancy buffer a frame in flight may read** (2026-09-25). The
  directory and pool exist once per frame slot; `VoxelLightOccupancyGpu::flushIfDirty` only repacks
  on the CPU, and `uploadToSlot(currentFrame)` copies into that slot AFTER its fence wait. Any new
  GPU-read buffer the CPU rewrites per frame follows the same rule. Lookups over that data must
  stay bounded on ANY input (the hardened search in `phxOccupancySolid`): a torn or corrupt word may
  cost a wrong answer, never the device.
- **R7. Measure, never eyeball — and never through the tone map.** Shadow-only view (debug mode 1)
  and per-term views (3 enclosure gate, 5 forward lights, 6 direct, 7 ambient) exist so a term can
  be isolated; `tools/lighting_stats.py` and `tools/ambient_model_check.py` for numbers. Every
  screenshot passes through exposure ×8 + AgX (`post_process.frag`), debug views included, which
  crushes, clamps and cross-contaminates channel values: read a debug view only with
  `POST /api/debug/tonemap {"curve":0,"exposure":…}` and one grey quantity per capture (that
  omission cost most of a day on G-141). A frame that does not contain the defect proves nothing.
- **R8. Occlusion is a property of matter, not of the voxel size that stores it.** Every light
  query — shadow casters, the point-light trace, the probe traces — is answered against the
  **micro-resolution** occupancy at the source density (legacy chunks: 9/u; VoxFound: native 8/u);
  a one-source-cell roof seals a room exactly as a cube roof does
  (`ambient_model_check.py` A3). No lighting path may introduce a per-cube approximation (the last
  survivor, CPU debris reading the per-cell bake, was deleted 2026-10-04).
  **The occupancy's SOURCE (2026-11-22, `docs/VoxelFoundationPlan.md` F7.3b):** today's chunks (chunkMap, the
  default); with the voxel-foundation world switch on (`voxfound_preview {"world_switch":true}`), the switched region's
  1/8 m BlockStores (`VoxFound::lightOccupancyOf`: a 1 m cube solid / empty from its 8^3 block, mixed cubes carry
  the exact 512 source bits with no 8-to-9 resampling), fed through `RenderCoordinator::setVoxFoundOccupancy` with
  a per-chunk edit revision. The fixed packed stride supports both densities; `occupancyBox` tells every reader which
  density is active.
- **R9. No receiver traces its own sky.** `phxSkyVisibility` (five rays fanned around the surface
  NORMAL, so they hug the horizon on any wall) is deleted from GLSL. Used as a receiver term it made an exterior wall facing a neighbour 13 u away read
  0.39 sky, squared into a 5.6× darker ambient — black — while the same wall with nothing within
  16 u read 1.0 (Ravenmere G-141, 2026-09-17). `tools/lighting_doc_check.py` fails the build on
  any `.frag`/`.vert` that calls it or `phxSkyGate`.

### 0.4 Change discipline (enforced)

1. Any change under `shaders/lighting.glsl`, `shaders/occupancy.glsl`, `shaders/gi_field.glsl`,
   the receiver shaders in §0.2, `RenderCoordinator::fitShadowVolume` / `renderShadowPass`,
   `gi_probe.comp` / `GiProbeField`, or the occupancy upload **updates §0 (matrix + rules) and
   appends a line to §9 in the same commit.**
2. Then run `python tools/lighting_doc_check.py --update`, which stamps the fingerprint of the three
   shared includes into §9. `build_and_test.ps1` runs `--check`: a shared-include change without a
   doc update fails the build, and so does any direct-sun term that multiplies a sky gate without
   going through `phxSunGate` (R1), any receiver calling `phxSkyVisibility` / `phxSkyGate` (R9), any
   receiver calling `phxAmbientAtmos` with a sky scalar other than 1.0 (R2/R9), and any
   lighting-model shader missing from the matrix.
4. An ambient-model change runs `python tools/ambient_model_check.py --check <tag>` on the Lighting
   Lab (editor on StructGenTest) and quotes its five numbers: continuity (A1), sealed (A2),
   micro-roof resolution (A3), opening (A4).
3. A visual claim about lighting needs the defect **in frame** in both the before and the after
   capture, at the same pose, with the pose stated.

---

## 1. The atmosphere is the source of truth for light

`engine/include/graphics/Atmosphere.h` + `engine/src/graphics/Atmosphere.cpp` (CPU) and
`shaders/atmosphere.glsl` (GPU). Rayleigh + Mie + ozone single scattering, ray-marched through a
spherical shell at Earth scale, with quadratic step spacing.

It answers four questions that used to be four independently hand-tuned constant ramps in
`DayNightCycle` and `lighting.glsl`:

| Question | Function | Feeds |
|---|---|---|
| What colour is the sun? | `sunlightColor(toSun)` | `ubo.sunColor` |
| What colour is the sky fill? | `skyIrradiance(toSun)` | `ubo.ambientColor` |
| What colour is the distance haze? | `hazeHorizon` / `hazeZenith` | `ubo.hazeHorizonColor` / `hazeZenithColor` |
| What colour is moonlight? | `moonlightColor(toMoon, phase)` | `ubo.moonColor` |

Because they share one transmittance, a warm sun always arrives with a warm horizon and cool
shadows. **There is no sunset colour ramp and there should never be one again** — a horizon sun
measures R/B > 10 purely because the long slant path scatters blue away.

⚠️ **Direction convention.** `Atmosphere::` and `atmosphere.glsl` take `toSun` / `toMoon` pointing
**at** the body. `ubo.sunDirection` / `ubo.moonDirection` are the opposite — the direction light
*travels*, downward at noon. Passing one unflipped renders a permanent midnight. Pinned by
`AtmosphereTest.DirectionConventionIsTowardTheBody`.

⚠️ **Two implementations, one set of constants.** `AtmosphereTest.ShaderConstantsMatchTheCppModel`
parses `atmosphere.glsl` and asserts all 17 shared constants equal the C++ ones. Keep the GLSL
declarations in the plain `const float kName = <number>;` form the regex reads.

### The sky pass
`shaders/sky.{vert,frag}`, built by `RenderPipeline::createSkyPipeline`, drawn first in the scene
pass by `RenderCoordinator::drawSky`. Push constants only — no descriptor sets, no vertex buffer,
three vertices from `gl_VertexIndex` — with **depth test and write OFF**, so it fills the frame and
geometry draws over it. This replaced the flat clear colour; `PostProcessor::setSkyColor` is now
only a fallback for when the sky pipeline fails to build.

The view ray comes from **camera basis vectors** scaled by the projection's focal terms (signed, so
the Vulkan Y-flip rides inside `camUp`), deliberately not from `inverse(viewProj)`: the scene uses
reverse-Z with an infinite far plane, and un-projecting a clip point is three chances to get a
convention wrong.

### Apparent size of the sun and moon — a stylized choice
Both bodies are drawn at **5× life size** (`kSunSizeScale`), i.e. ~2.7° across instead of ~0.5°. At
true size each is a ten-pixel dot and the moon's phase is invisible; oversizing is the near-universal
game convention for exactly that reason.

⚠️ **Drawn size must not affect light timing.** The horizon fade — how fast direct sunlight dies as
the sun dips — uses `kSunPhysicalAngularRadius`, not the stylized radius, because it models the real
disc crossing the real horizon. Deriving it from the drawn size would leave the sun lighting the
world ~2.7° below the horizon (shadows at dusk). Pinned by
`AtmosphereTest.StylizedDiscSizeDoesNotAffectLightTiming` and `NoDirectSunlightBelowTheHorizon`.

⚠️ Disc edge softening (`kDiscEdgeAngle`) is an **absolute angle**, not a fraction of the radius. As
a fraction it scaled with the disc, so at 5× the antialiasing band was 5× wider and the sun read as a
soft blob.

### Configuring the sky — multiple suns and moons
Celestial bodies are **data**, not two hardcoded cases (`graphics/CelestialBody.h`). A body is a
disc with a size, an orbit, and a way of getting its light: it either **emits** (a star) or
**reflects** another body's light (a moon, which therefore has phases).

Author it in `game.json`:

```json
"sky": { "bodies": [
  { "name": "sun",  "angularDiameterDeg": 2.7, "emissive": true,  "periodDays": 1.0 },
  { "name": "luna", "angularDiameterDeg": 7.0, "emissive": false, "litBy": 0,
    "albedo": 0.12, "lightScale": 0.25,
    "periodDays": 1.037, "phaseOffset": 0.5,  "tint": [0.62, 0.78, 1.0] },
  { "name": "rust", "angularDiameterDeg": 4.5, "emissive": false, "litBy": 0,
    "albedo": 0.18, "lightScale": 0.25,
    "periodDays": 0.7,  "phaseOffset": 0.62, "planeTiltDeg": 28.0,
    "tint": [1.0, 0.45, 0.30] }
]}
```

| Field | Meaning |
|---|---|
| `angularDiameterDeg` | Drawn size. Real bodies are ~0.5°; the default 2.68 is 5× life, deliberately. |
| `discBrightness` | Disc brightness. Defaults to 24 for a star, **2.2 for a reflective body** — a star's value on a moon clips the disc to white and destroys its tint. |
| `tint` | Colour of both the disc and the light it gives. |
| `emissive` / `litBy` | A star, or lit by body index `litBy` (`-1` = the first star). |
| `albedo`, `lightScale` | Reflectance, and the honest cheat knob for how much light it delivers. |
| `castsLight` | `false` = drawn but contributes no light at all. |
| `periodDays` | Days per circuit. 1.0 = once per in-game day. |
| `phaseOffset` | Where in the circuit it starts, in turns. At `periodDays: 1`, this **is** the phase. |
| `planeTiltDeg` | Tilt out of the sun's plane, so a body traces a visibly different arc. |

Live tuning, no rebuild — `POST /api/debug/sky`:
`{"reset": true}` · `{"sizeScale": 2.0}` · `{"bodies": [...]}`. Always responds with the resulting
list, so it also serves as a query.

⚠️ **Only ONE body can cast shadows.** The cascades are fitted to a single direction, so the
brightest light-contributing body currently *above the horizon* owns them and every other body adds
**unshadowed** light. On a moonless night there is no caster and the cascades are left alone rather
than fitted to a light below the ground.

⚠️ **The sky's scattering follows the primary STAR, never the dominant light.** "What lights the
ground right now" becomes the moon at night; "what illuminates the atmosphere" is always the sun.
Conflating them renders a full daylight sky at midnight.

⚠️ Missing, empty or malformed `sky` falls back to the default sun + moon. A world with no sun is
never what was meant.

### The moon
`DayNightCycle` places the moon by lagging the sun's hour angle by `2*pi*phase`, with the phase from
WorldClock's 28-day cycle — so a **full moon rises at sunset because the geometry says so**. The
disc's terminator is not a parameter either: `phxMoonDisc` reconstructs the sphere normal per pixel
and tests it against the sun, so the drawn phase always agrees with the orbit.

⚠️ `setDayNumber` **must** call `recalculate()`. The day number drives the phase, hence the moon's
position and light. While it was an inert setter, the API (which sets `timeOfDay` first, and
`setTimeOfDay` does recalculate) rendered every moon with the *previous* day's phase.

---

## 2. Ambient — the probe field (and what it replaced)

The flood-filled skylight and the RGB block light of the original engine are **gone** (U7 stage 2
deleted block light; `static_voxel.vert` emits `vSkyLight = 1.0` as a placeholder). Since
2026-09-19 (G-141) there is **one** ambient source for every receiver in §0.2:

- **The probe field** (`gi_probe.comp` → SSBO binding 13, `GiProbeField.cpp`, `gi_field.glsl`).
  48×24×48 probes at 2 u spacing snapped to a lattice around the viewer, 1/8 of them refreshed per
  frame. Each probe traces 18 fixed directions (6 axes + 12 edge midpoints) through the sub-voxel
  occupancy (DDA at the active 8/u or 9/u source density, reach 16 u): an escaping ray contributes the sky radiance
  `ubo.ambientColor`; a hit contributes the light **leaving the hit surface**,
  `0.30 × (indirect + sun × N·L × sunVisible / π)`, where `indirect` is **this field's own value at
  the hit point** (last refresh, sampled with `phxGiIrradiance`) and `sunVisible` is one DDA from
  the hit point toward the sun. Light therefore hops probe to probe: a doorway's light reaches the
  far wall after a few refreshes (2 u per hop, 8 frames per hop) and interreflection converges
  geometrically (gain 0.30 per bounce). Separately, each refreshed probe selects the strongest
  uploaded point/area source in range, tests the probe-to-emitter segment with
  `phxLightVisibility`, and adds `0.20 × 0.30 × light × attenuation` to all six lobes. This is a
  low-frequency later-bounce approximation for local-lit rooms, not a second direct-light path:
  the forward fragment loop still owns direct point/spot light, and the visibility test keeps the
  fill on the emitter's side of sealed walls. It costs one additional occupancy trace at most per
  refreshed probe, independent of authored fixture count. The 18-direction set is **rotated by a per-probe,
  per-refresh random rotation** and the new estimate is **blended into the stored value**
  (`kBlend` 0.05 — the DDGI recipe), so the field integrates hundreds of directions over time
  and a 1-wide doorway on an odd coordinate is found even though probes sit on the even lattice.
  Each direction's radiance is deposited into the six **ambient-cube lobes** it faces (weight =
  cosine to the axis), so a probe stores irradiance per hemisphere, not one scalar. A probe buried
  in solid is marked invalid; a freshly valid probe takes the estimate outright.
- **World-stable (scrolling) addressing.** The grid follows the viewer by re-snapping its origin
  to the lattice, but a probe is addressed by its world lattice coordinate wrapped into the slot
  array (`phxWrapSlot`, floor-division — **never GLSL `%`, whose result is undefined for negative
  operands and was measurably wrong here**), and each slot carries its lattice coordinate as a tag
  (lobes 2–4 `.a`). A probe therefore keeps its slot and its blended history while it stays inside
  the grid; a slot that has just scrolled in is recognised by its stale tag, read as invalid until
  the probe pass rewrites it, and starts fresh. Without this (the first G-141 build, one day) every
  2 u of camera travel shifted the whole buffer under every surface and the temporal blend spent
  ~3 s fading the wrong light out: Lighting Lab door-room wall after a camera trip +33 % then
  −56 % over 3 s; with scrolling the same trips leave it within the field's own noise.
- **Receivers** call `phxAmbient(worldPos, N, occBox, grid, sky)`: trilinear over the 8 surrounding
  probes, evaluated as `Σ N_axis² × lobe(sign N_axis)`; a neighbour counts only if it is in air,
  in front of the surface plane, and **visible from the surface** (one short DDA ≤ 2√3 u through
  the micro occupancy — the rule-R8 guard that stops light leaking through a wall). The result plus
  the floor `kAmbientFloorAtmos × sky` is faded into the analytic open-sky hemisphere over the
  grid's outer four probes; outside the grid, or with bit 3 clear, the analytic open-sky term is
  the answer; inside the grid with no reachable probe (a pocket narrower than the 2 u lattice) the
  floor alone. Grass evaluates it per blade vertex (`grass.vert` → `vAmbient`); everything else per
  fragment. Debug view 4 shows the validity outcome per pixel.
- **The up-facing fast path** `phxAmbientUp(worldPos, occBox, grid, sky)`, used by `grass.vert`
  only. Identical field, lattice and fallbacks, specialised for N = (0,1,0) and with no
  per-neighbour visibility trace. Grass evaluates ambient 24 times per blade, so its cost follows
  blade COUNT rather than screen coverage: the general `phxAmbient` there measured +20 to +22 ms
  per frame in Ravenmere town at every pose (§7, G-146). Dropping the X and Z lobes is EXACT for an
  up normal, since their ambient-cube weights are zero; dropping the visibility trace is the one
  approximation, and it measured at 0.1 % on the indoor-grass band of all three enclosed lab rooms.
- **The enclosure gate** `phxSkyAccessOf(ambient, N, sky)` (ambient luminance over the open-sky
  answer for the same normal, 0..1, unsquared) is the only "how enclosed is this point" scalar left.
  Two consumers: unshadowed moonlight, and direct sun beyond the shadow cascades' coverage.

**What it replaced, and why (the G-141 record).** `phxSkyVisibility` is **deleted from GLSL**
(a CPU mirror survives for the per-cell bake). From M3 (2026-08) to G-141 every receiver traced
its own sky: five rays fanned around the surface *normal* (the normal, then four at 30° off it),
cosine-weighted, early-out 1.0 when the normal ray escaped. That set was chosen to make a *sealed
room* read 0 — which it did — but for a vertical exterior wall it is the wrong estimator: the
downward ray always hits the ground and the normal and side rays hug the horizon, so a building
13 u away blocked them and nothing sampled the upper sky where a wall's light comes from. Measured
raw (tone map off, `docs/evidence/ravenmere/rv_black_wall_diagnosis_2026-09-17.md`): sky 0.385 on
the wall, 1.0 on a test cube two cells away; `skyVis²` then made the ambient 5.6× darker and the
AgX toe made it black. It was also discontinuous (a wall with nothing within 16 u read 1.0) and
per-fragment expensive, and the same scalar had gated direct sun until G-135. The lab check that
now pins the model (`tools/ambient_model_check.py`) failed on it 4/5.

**The per-cell bake** (`ChunkManager::sampleBakedLight`, one value per cube cell, traced at bake
time) is read by no lighting shader since CPU debris was deleted (2026-10-04); characters and
kinematic voxels still upload it but no shader reads the value.

The occupancy the probe pass reads is the same sub-voxel occupancy the mesher builds (subcube and
microcube leaf-accurate, `m_subOcc` / `m_microOcc`), uploaded as two SSBOs (bindings 11/12) and
kept current with edits; `POST /api/debug/light_occupancy` reports per-micro counts. Bindings
11–13 are visible to the vertex, fragment and compute stages. Binding 3 (the light SSBO) is visible
to fragment and compute stages; omitting compute visibility makes the probe local-light count read
as zero even though the forward pass still lights normally.

---

## 3. Shadows — three cascades, one rule

Created in `RenderCoordinator` (`fitShadowVolume`, `renderShadowPass`); design record in
[`NearShadowCascade.md`](NearShadowCascade.md).

| Cascade | Resolution | Fit distance | Texel | Casters | Receivers | Update |
|---|---|---|---|---|---|---|
| Near | 4096² | 40 u (`s_nearShadowDistance`) | 0.0195 u (fit sphere + 48 u caster margin ⇒ coarser in practice) | chunks, characters, kinematic, dynamic, grass (off by default) | everything within 40 u of the camera, min-composed with mid | every frame |
| Mid | 8192² | 420 u (`s_shadowDistance`) | 0.1125 u | chunks (GPU-driven multidraw), characters, kinematic, dynamic, foliage | ground, glass, grass, foliage, characters | every frame |
| Far | 4096² | 1600 u (`s_farShadowDistance`) | ~0.9 u | far terrain tiles + far tree/structure LOD meshes **only** | `far_terrain.frag`, `far_tree_mesh.frag` only | every `s_farShadowCadence` = 4 frames; the sampling matrix is latched to the render |

**Fit:** the view-frustum slice's bounding sphere (rotation-invariant, no shimmer when turning),
`+48 u` caster margin on the radius, `kCasterBack = 120 u` pulled toward the light so casters
between the sun and the volume register, texel-snapped in the absolute light frame,
`glm::orthoRH_ZO` with the Vulkan Y flip. Chunk casters are culled by the fitted sphere and then
by the light frustum (`s_shadowFrustumCull`).

**Filters:** contact-hardening **PCSS** (8-tap blocker search, 16-tap Poisson filter whose radius
scales with occluder distance, per-pixel dither rotation) on ground, glass and characters;
**Fast 4-tap** on grass, foliage and the far LOD. Bias is authored in world units and divided by the
volume's depth span so it means the same distance at every fit. Both filters fade to lit over the
outer 12 % of the map (`phxShadowBorderFade`).

**Composition:** `shadow = min(mid, near)` inside 40 u (R3). Then **direct sun =
BRDF × shadow × phxSunGate(skyGate, midCoord)** — and `phxSunGate` is 1 wherever the mid coord is
inside the volume (R1). The far cascade is not composed with the others: it serves receivers the
near/mid maps never see.

⚠️ Shadow multiplies **only** the sun term. Ambient, point/spot lights, emission and moonlight are
unshadowed (moon: gap §8).

**Known:** grass blades cast only into the near cascade, whose camera-following coverage reads from
an elevated camera as a dark disc gliding with the view — `GrassRenderPipeline::s_castShadows`
defaults **false**.

---

## 4. Dynamic point and spot lights

`Light.h` / `LightManager`: **32 point, 16 spot**, an SSBO, a forward loop per receiver.
Since M2 every consumer (ground, glass, grass, foliage, characters) runs `phxLightVisibility`
first: one DDA from the surface toward the emitter, with the emitter's own run-length excluded so a
lamp inside its own fixture still lights out. A lantern sealed in a stone room no longer lights the
character outside it or shines through glass. Attenuation is `(1 - d/r)²` on vegetation and a
`1/(1+ld+qd²)` with hard cutoff on the ground — still not photometric. Emissive chunk voxels are
registered as real lights (U3.2, "emissive voxel lights registered" at scene load).

The same uploaded point/area table feeds the probe update's bounded local-bounce fill described in
§2. That contribution is visibility-tested once per refreshed probe and diffuse; it does not
replace, bypass, or weaken the per-fragment direct-light visibility test.

Open: no shadow maps for point lights (occlusion is the binary trace), intensities authored before
the Lambert `1/π` was restored (2026-08-10) read π× dim, lights are not world-persisted.

---

## 5. Composition and exposure

Order in `voxel.frag`: ambient (probe field or analytic) → direct sun (`pbrBRDF`, shadowed, sun-gated
per R1) → moon (× skyVis²) → forward point/spot lights (visibility-traced) → masked emission →
aerial perspective. `post_process.frag` composites scene + OIT and applies **the frame's single
tone map** (`phxTonemap`, AgX, exposure 8.0 — `POST /api/debug/tonemap`). No scene shader tone-maps
any more; the editor viewport samples the same grade image as a packaged game.

A physical atmosphere returns radiance (a lit diffuse surface ~0.1), so exposure is required, not
polish. AgX rather than ACES because ACES bleaches the warm sun the atmosphere produces.
`phxTonemap` returns linear; the `B8G8R8A8_SRGB` swapchain applies the sRGB encode — never add a
manual `pow(1/2.2)`.

**Debug views** (`ubo.debugShadowMode`, `POST /api/debug/shadow {"mode": N}`, Ctrl+F4 cycles):
1 shadow-only · 2 grass wind ramp · 3 traced sky visibility · 4 (retired, black) · 5 forward
point/spot · 6 direct sun + moon · 7 ambient · 8 occupancy cells · 9 occupancy classes · 10 wind
field map (grass hidden).

---

## 6. Post-processing

**The grade pass (shipped 2026-08-15, `94927b07`).** `shaders/post_process.frag` composites scene
colour + OIT transparency **and applies the frame's single tone map**, rendering into an offscreen
*grade image* rather than straight to the swapchain. The swapchain pass is then a plain blit
(`shaders/blit.frag`), and the **editor viewport samples the same grade image**
(`PostProcessor::getGradeImageView()`), so the editor and a packaged game show identical composited
pixels. That permanently retires the class of bug where a post-process defect shipped invisible to
the editor — which is why bloom, SSAO and the tone map sat disabled for so long.

The swapchain is `B8G8R8A8_SRGB`, so hardware applies the linear→sRGB encode — **do not add a manual
`pow(1/2.2)`** anywhere in this pass. Double gamma was a real shipped bug.

⚠️ **The editor does NOT call `PostProcessor::draw()`.** `RenderCoordinator` inlines the sequence so
it can slot ImGui into the swapchain pass, so the composite must be driven via
`compositeToGrade()` + `drawBlit()`. This trap bit twice: first leaving the grade image unwritten
(blank viewport), then leaving `renderBloom` uncalled (bloom a silent no-op at any intensity).
`compositeToGrade()` therefore **owns** the bloom pass, so both call sites are correct by
construction. Do not move it back out.

### Bloom, metered exposure, dither (LookQualityPlan P1, 2026-12-22) — built, default OFF

All three hang from the quality setting (`GET`/`POST /api/quality`: `bloom.enabled`, `bloom.intensity`,
`exposure.auto`, `tonemap.dither`), are off in every tier until the owner signs off, and are decided in ONE
place for both hosts (`RenderCoordinator`, just before `compositeToGrade`). `POST /api/debug/tonemap`
(`PerfApi::setTonemap`, the same handler in the editor and the packaged-game test host) can override bloom
and dither and echoes what the last composite applied.

**Measurement rule (G5).** While the tone curve is 0 or a debug view is on, bloom and dither from the
quality setting are dropped and metered exposure does not run. A debug override of `bloom` is honoured.

**The reference engine's look is the target** (owner, 2026-12-22): the shape and every constant below are
those of JC Voxel at `8500a96` (`bloom_down` / `bloom_up` / `bloom_streak` / `exposure` / `composite.wgsl`,
defaults in `voxel_document/src/settings.rs`). A first version of this phase used general technique and its
own values (13-tap downsamples, bound 2.0, intensity 0.5) and bloomed about eight times stronger; it is in
`62edb74c` and was replaced.

**Bloom is a pyramid** (`shaders/bloom.frag`; `blur.frag` is deleted). Five levels, each half the one above.
- *Extract* (scene to half resolution): the BRIGHTEST of each block of four, scaled by how far its strongest
  channel lies over the threshold (1.0) and by no more than the ceiling (`bloomClamp`, 0.5), times a gain of
  3. A lamp blooms as much as a white wall in the sun; a source however bright does not flood the image.
- *Downsample:* the mean of each block of four. *Upsample:* each level is mixed half and half with the
  tent-filtered level below it.
- *Streak:* the finished bloom smeared sideways (eight taps, red less far than green, blue further), mixed
  half and half with the bloom it was made from. The composite adds this image times `bloom.intensity` (0.08).
- Threshold and ceiling are authored in post-exposure units and divided by exposure.
- *What the old pass did wrong, measured:* ten gaussian passes at one resolution reach about 14 screen
  pixels, a tight rim that reads as a spot.
- *The ceiling, red before green* on the Look Lab's firefly (one 1/8 m `glow` voxel at 56 m, night, bloom
  0.08): ceiling removed, 2.23% of pixels change, largest change 211 display steps; ceiling 0.5, 0.81% and 91.
- The level images are RGBA16F. Alpha carries the metered brightness (weights 0.3, 0.4, 0.3; each sample
  capped) down the chain.

**Metered exposure** reads that alpha. The smallest level is copied to a mapped buffer each metered frame and
read a few frames late on the CPU: five patches a quarter of the image on a side, the middle one counting
0.4 and those in the middles of the four quarters 0.15 each. The mean is of brightness, not its logarithm.
The form is the reference's: factor = clamp(key / brightness, minimum, maximum), exposure = the world's
authored exposure x factor (the authored value compensates on top, so a world that authors a darker look
keeps it), moving `1 - exp(-3 dt)` of the way per frame, the first reading snapping. `brightness` is the
metered luminance x 8 (the engine's default exposure), which puts it in the units the key is written in.
With the knob off the exposure is the authored value exactly.
A debug exposure or curve (`/api/debug/tonemap`) holds it; `{"clearExposureOverride": true}` releases it.
The same route takes `autoKey`, `autoMin`, `autoMax` and reports `brightness` and `factor`.

**Calibration (2026-12-22): key 0.12, minimum 1, maximum 1.5.** The reference's defaults are key 0.5,
1 to 5, written for its scene brightness; with them our daylight went to exposure 18 to 26 and night to
40. What is kept from the reference is the form, the minimum of 1 (nothing is ever darkened) and its
stated intent for the maximum ("keeping it low leaves night looking dark rather than lifted to daylight").
What was measured, exposure held at the authored 8 (`tools/look_exposure.py meter`; rows in
`docs/evidence/look/p1/exposure/meter_*.json`):

| View | brightness, 10:00 to 14:00 | brightness, 22:00 to 02:00 |
|---|---|---|
| Look Lab, open sunlit ground | 0.16 to 0.27 | 0.01 to 0.03 |
| Ravenmere town street | 0.10 to 0.13 | 0.02 to 0.06 |
| Ravenmere interior stair | 0.045 | 0.045 |
| Look Lab, shaded or roofed | 0.01 to 0.09 | 0.002 to 0.007 |
| Look Lab, lamp-lit sealed bays | 0.05 to 0.07 | 0.05 to 0.07 |
| Look Lab, emitter filling the view | 3.2 to 7.7 | 3.2 to 7.7 |

- **Key 0.12** is the low end of a daylit game scene (the town street), so daylight keeps the authored
  exposure: Ravenmere at 14:00 settles at 8.0 to 9.0 and the lab's open poses at 8.0 (they were 18 to 26).
- **Maximum 1.5** because every view darker than about 0.08 sits ON the maximum, so the maximum is simply
  how much night and interiors brighten. Judged on stills at 1.5, 2 and 3: at 3 the night town reads as
  day, at 2 the lamp pool in the alley nears white, at 1.5 night is still night and a dark interior opens
  up (8 to 12). This one is a look choice and is the owner's to confirm.
- A view looking at the sun (12:00, 16:00) meters 0.74 to 0.81 and stays at the authored exposure.
- Not covered: a cave or dungeon scene, and a world with a non-default
  authored exposure (the form handles it; nothing was measured).

**Dither** adds one uniform value of half an 8-bit step either way, the same for the three channels, after
the tone map, in the display-encoded domain (the swapchain encode is in hardware, so the composite encodes,
adds, decodes). The pattern cycles over eight frames; it is held while effect time is frozen
(`/api/debug/effect_time`), so captures taken that way are equal.

### Temporal resolve (LookQualityPlan P2a, 2026-12-25) — first increment built, default OFF

`shaders/taa.frag`, `PostProcessorTaa.cpp`; knobs `taa.enabled`, `taa.jitter_count` (8), `taa.history_weight`
(0.92). The design and every constant are the reference engine's (`taa.wgsl` at `8500a96`).

- **Jitter.** `RenderCoordinator` offsets `cachedProjectionMatrix` by a Halton(2,3) sub-pixel amount each frame,
  so every pass of the frame shifts together. Not applied, and the pass not drawn, when the knob is off, with
  `tonemap {"curve":0}`, or with a debug shadow view up.
- **Where it runs.** First thing in `compositeToGrade`: it reads scene colour, scene depth and the OIT images,
  composites transparency itself, and writes one of two colour + depth targets (the other is the history). Bloom's
  first downsample and the composite then read the resolved target (`GradePush.oitDone` tells the composite
  not to add transparency twice).
- **Reprojection** is from depth and the camera only: `prevViewProj * translate(camera movement) * inverse(viewProj)`,
  built in doubles because the view is camera-relative. A camera jump over 16 m in a frame, a resize, or turning
  the knob on drops the history.
- **Movers (added 2026-12-25).** The scene image's ALPHA now means "how far the resolve may trust history here":
  a still surface writes exactly 1, a surface that moves by itself writes 0.15 (the reference's `WATER_REACTIVE`
  0.85, kept in its colour alpha the same way). Writers: `voxel.frag` when flag bit 30 is set, which
  `dynamic_voxel.vert` (debris), `kinematic_voxel.vert` (doors, furniture, item props) and `voxfound_body.vert`
  (fracture bodies) set; `character.frag` for an opaque character. Transparent coverage from the OIT images
  counts too. Opaque pipelines do not blend, so nothing else used that alpha. `voxel.frag` no longer passes the
  texture's alpha through (block compression left it a few steps under 1, which marked every wall faintly).
  **A marked mover also counts as moving at full speed** (it has no motion data): its accumulated-motion value
  is 1, which decays by 0.1 a frame on the ground it uncovers and keeps the neighbourhood clamp on there. Before
  this the ground behind a running figure kept a tenth of the figure's colour and lost it at 4% a frame: a
  speckled trail, with or without the mask (`docs/evidence/look/p2/stress/`: 73 trail pixels unmarked, 0-2
  marked, 11-12 with the resolve off). The reference gets the same from its per-object velocity.
- **What it does NOT know yet:** how a mover moved, so a mover gets almost no history (no anti-aliasing on it)
  until P2b gives it motion; wind-blown grass and leaves and the water surface are not marked (not looked at).
  The plan's class + normal attachment is not built: nothing reads a normal before P3.
- **A kinematic object is marked only while it moves** (`KinematicVoxelPipeline` compares each object's transform
  with last frame's on the main pass; marked on a frame it changed and for two frames after; pushed as
  `motion.x` to `kinematic_voxel.vert`). At rest, camera-only reprojection is exact for it, so a closed door,
  furniture and item props are anti-aliased like the world.
- **A debris piece is marked only while it moves** (`particle_expand.comp` writes 1 into the face instance's
  `reserved1` when the piece is asleep or moved less than 2 mm in the last tick; `dynamic_voxel.vert` reads it at
  location 8). Fracture bodies are still marked every frame.
- **Opaque characters carry real motion (P2b).** Just before the resolve, and only while it is on, a pass clears
  an RGBA16F image and draws each visible opaque character again (`mover_velocity.vert/.frag`,
  `RenderCoordinatorMoverVelocity.cpp`) against the scene depth (read-only, GREATER_OR_EQUAL, nudged 0.05% toward
  the camera). It writes rg = screen motion in pixels with both jitters removed, b = the surface's depth last
  frame, a = 1. Last frame's bone matrices are kept per character and bone group (`buildCharacterFrameData`) and
  ride in the same bone buffer: `[0,n)` current, `[n,2n)` previous, then last frame's viewProj and a row of jitter
  and extent. `taa.frag` (binding 6) follows a tracked pixel by that motion instead of by the camera, tests
  disocclusion against b, and gives it no reactive share and no mover mark. A bone with no record (new character
  or LOD group) counts as still in the world. Translucent characters are not tracked. If the doubled bone set
  does not fit the buffer, or after a camera cut, the pass draws nothing and characters fall back to the mark.
- **Debug:** `POST /api/debug/tonemap` reports `taa{on, jitter_clip, ran_last_frame, history_valid_last_frame}`;
  `taaReset: true` drops the history; `taaDebug` 1 shows the mover mask, 2 resamples the current colour bilinearly (the reference's way), 4 ignores the mask,
  8 ignores the mover velocity image; the route reports `tracked_characters_last_frame`;
  `taaPointSample: true` takes the current colour with no resample; `taaPinSample: k` holds the jitter on sample k of
  the cycle (0 = cycle). All comparison switches, not shipped settings.
- **Current-colour resample (differs from the reference):** the current frame is fetched at the unjittered position
  with the same range-limited Catmull-Rom filter as the history, not bilinearly. Measured against the supersampled
  image (`tools/look_taa_truth.py`: mean of the eight raw jitter frames, Look Lab, five poses with clean controls):
  mean gradient of a still is 9-11% below that image with the bilinear fetch and 0-3% below with this one; RMS
  difference from it 1.6-3.4 steps against 1.3-3.2. Costs +0.19 to +0.22 ms a frame over the bilinear fetch
  (laptop, 8 pairs, three poses). Slow-move edge change is a little higher than with the softer image
  (posts_oblique 2.55% against 1.75-1.97%; off 5.7%).

Measured on the Look Lab, laptop, 14:00 (`tools/look_taa.py`, `docs/evidence/look/p2/README.md`): edge crawl
under a slow sideways move falls at every pose (materials 0.70% -> 0.03% of pixels changing hard per step,
overview 2.25% -> 0.19%, posts corridor 9.41% -> 6.84%), still-camera flicker falls 60-90%, and the frame costs
+0.19 to +0.24 ms (8 pairs). **Mean gradient of a still falls 15-30%** (materials 5.42 -> 4.30): part is
removed aliasing, part is real softening of texture, and the reference has no sharpening pass.

### Screen effects (LookQualityPlan P3-P7, 2026-12-26) — built, default OFF

Passes that run on the finished opaque scene and feed NEXT frame's forward shaders, or blend into this
frame's scene colour. Host: `PostProcessorScreenFx.cpp` (one fullscreen pipeline per effect; set 0 = the
scene's shared set, set 1 = scene depth, own history, scene colour, this frame's contact image). Knobs and
last frame's matrices travel in the **ScreenFx block, set 0 binding 14** (`VulkanDevice::ScreenFxUBO`,
`shaders/screenfx.glsl`); bindings 15 / 16 / 17 are the contact image, the reflection image and the weather
cover map. Contact / reflection / shafts write half-resolution ping-pong pairs (frame f writes index f, the
scene of frame f samples 1-f, so the binding is static). A forward shader reads last frame's image at the
fragment's position in last frame's clip space and keeps a tap only if its stored distance matches (2% +
half a voxel): for the static world that is exact, for a new or moving surface it is "no data" and the
effect is left out. All knobs are off at every tier; a measuring view (curve 0, shadow debug) turns every
effect off; a pass that is off is not drawn (G1).

- **Contact occlusion (P3a, `ao.enabled`, `ao.rays`, `ao.reach`).** `contact_ao.frag`, after the reference's
  ambient-occlusion rays (`diffuse_light.wgsl`): per half-resolution pixel, 2 cosine-weighted rays through the
  occupancy pool to 2.4 m; a hit contributes hit distance / reach, a miss 1; linear, no floor; the reference's
  per-frame R2 noise; history share 0.94; 8 rays where a pixel has no history. The normal comes from depth.
  Consumed in `phxAmbient` (`gi_field.glsl`) as a multiplier on AMBIENT only, by shaders that define
  `PHX_CONTACT_RECEIVER` (`voxel.frag`, `character.frag`); grass, foliage, water, far terrain and the probe pass
  do not. Deviations from the reference: no "from below is dimmer" ray weight (the probe field already carries
  direction) and no 16-tap spatial filter (the reader's distance-matched bilinear taps and the temporal resolve
  stand in). Smoke check, Look Lab roofed bay 14:00, laptop: corners and block bases darken, the sunlit floor
  does not move, engine log clean. Not measured: cost, Lighting Lab numbers, Ravenmere.

- **Soft shadows from local lights (P3c, `lights.soft_shadows`, default OFF).** After the reference (`diffuse_light.wgsl`): the visibility ray of a point or spot light ends at a point jittered inside the emitter's body (its grouped half extent, or half its own extent), a different point each frame; ray 2 goes to the mirrored point and two more are traced only where the first two disagree (a penumbra). `phxSoftLightVisibility` in `voxel.frag`; `vis` becomes a fraction. An emitter with no body keeps a hard shadow. The result is noisy per frame and relies on the temporal resolve (`taa.enabled`) to average; with the resolve off it shows as stipple. Off = the old binary paths, untouched.

- **Fog that carries light (P4, `fog.enabled`, `shafts.enabled`, `shafts.local_glow`; default OFF).** After the reference (`fog.wgsl`, `fog_light.wgsl`, `composite.wgsl`) with its constants as the knob defaults (density 0.03, falloff 0.2, anisotropy 0.6, distance 60 m, ambient 1, colour (0.82, 0.86, 0.92)); `fog.height` defaults to sea level (y 16). `fog_composite.frag` is ONE full-resolution blend into the scene colour straight after the scene pass: `colour * T + light`, T = the closed-form transmittance of the height fog (`phxFogDepth` in `screenfx.glsl`). It replaces nothing: `phxAerialPerspective` still runs in the surface shaders. With `shafts.enabled`, `fog_shafts.frag` (half resolution, history share 0.88 with a 5-tap reach-matched read) supplies the light: 8 samples along the ray in proportion to transmittance, each asking the MID SHADOW CASCADE whether the sun reaches it (the reference traces a voxel ray; the map is this engine's one answer for the sun), plus the fog's own glow from the PROBE FIELD (`phxAmbientUp`) at two of them, so fog in a sealed room is as dark as the room (the reference uses one ambient for the frame). `shafts.local_glow` adds point lights by equiangular sampling with one occupancy segment each. With shafts off the composite uses the reference's constant glow. Limits: water and glass are drawn after it and are not fogged; beyond the mid cascade a sample counts as lit; spot lights do not glow. **Trap:** an fx pass must sample the scene depth in the early stage only - after the water/transparency passes re-attach it, reads return garbage on an 8-pixel lattice.

- **Reflections on ordinary surfaces (P5, `reflect.environment`, `reflect.screen`, `reflect.fallback`, `reflect.roughness_max`; default OFF).** After the reference (`reflection.wgsl`). `phxReflect` (`screenfx.glsl`, called by `voxel.frag` before haze) mixes a fragment's lit colour toward what lies along its mirror direction by the reference's reflectivity (metals by gloss; others only at grazing angles and only when glossy; below 0.03 nothing happens, so matte materials are untouched). What it sees: the sky gradient (`phxSkyEnv`), and for roughness below `reflect.roughness_max` (0.4, fading over 0.15) the traced image. `reflection_trace.frag` (half resolution, one mirror ray per pixel through the micro occupancy, 32 m, history share 0.8) returns the lit scene colour where the hit is on screen, else (`reflect.fallback`) half the probe ambient plus the shadow-mapped sun on mid-grey, else the sky; it fades to sky over the last of its reach and is clamped to 1.5 exposed units. Differences from the reference: no per-pixel roughness exists outside the forward shader, so every pixel traces the exact mirror ray (no roughness bend, no skipping matte pixels - the pass costs the same on a matte scene); characters, grass, water and glass do not call it; the Mirror material keeps its own planar pass.

- **Ambient that reaches and responds (P6, `ambient.far_cascade`, `ambient.edit_refresh`; default OFF).** *Far cascade:* the probe buffer holds a second 48×24×48 grid after the first, at 4 u spacing (192×96×192 u) around the same viewer, written by the same `gi_probe.comp` (push `dispatch.z` = cascade; rays keep their reach in probes, so 32 u; 1/32 of it per frame). `phxGiCascadeBase` (`gi_field.glsl`) selects the grid for the slot functions. Readers that have the screen-effects block (`voxel.frag`, `character.frag`) ask it where the near grid does not reach or is in its fade band, before open sky (`phxAmbientBeyondNear`); a near-grid probe ray that leaves its 16 u reach takes the far field's light arriving along it. Grass, leaf cards and water keep the old open-sky rule. The spacing is 2×, not the plan's 4×, because the occupancy the rays trace is 128×64×128 u - a wider grid would hold only open sky; the real limit on ambient reach is now the occupancy box. *Edit refresh:* when the occupancy's change log reports boxes that together span no more than 48 u (an edit, not streaming), probes within 16 u of them are re-traced EVERY frame for 16 frames at a 0.3 blend (the other round-robin phases are dispatched early with everything outside the sphere returning before its first ray). The reference retraces the dirty box the same frame with no blend; ours keeps a blend because 18 rotating rays per probe are noisy. The plan's third item (36 directions) is not built.

- **Weather (P7, `weather.*`, default off).** State = the knobs `weather.enabled/wetness/puddles/snow/rain` (the engine does not decide the weather). `weather_cover.frag` writes a 256x256 cover map each frame (highest solid height per column over 96 m around the viewer, one downward ray through the micro occupancy; drawn into the corner of a half-resolution target, read at binding 17 one frame late). `phxWeatherSurface` (screenfx.glsl, called by voxel.frag BEFORE lighting) applies the reference's wet / puddle / snow treatment to albedo, roughness and metalness with its constants; a puddle takes the face normal and is mirrored by P5. Under cover a surface takes 15% of the wetness and no puddles or snow. `weather_rain.frag` draws falling rain as one full-screen blend over five camera-centred cylinder shells (a deviation from the reference's particle quads: this engine has no scene particle pipeline), culled under the cover map. Limits: only voxel.frag surfaces are weathered (not grass blades, foliage cards, characters, far terrain); leaves, characters, debris and doors do not shelter; no splashes, falling snow, wind slant, presets or persistence. The mirrored sky of P5 is now scaled by the fragment's sky access, so metal in a sealed room no longer turns sky-blue.

- **Tiled light lists (P3b, `lights.tiled`, default off).** `RenderCoordinator::updateLightTiles` bins each uploaded light's bounding sphere (radius plus emitter extent and lobes) into a fixed 64 x 36 screen grid each frame, on the CPU, after the light selection; the masks ride at the end of the screen-effects block (`fx.lightTiles`, with the view-projection they were built with). `phxLightTileMask` (screenfx.glsl) finds a fragment's tile through the MAIN camera, so mirror passes are right and off-screen fragments get every light; voxel.frag's point, area-pick and spot loops skip lights whose bit is clear. A bit is only ever a reason to skip, and the per-fragment distance test still runs, so the image cannot change. Deviations from the plan, stated: CPU-built from the sphere alone (no depth range, no compute pass), 64 x 36 tiles and not 8 x 8 pixels, the 32 + 16 upload cap stays, and only voxel.frag reads the tiles (character, foliage, grass, transparent and probe loops are unchanged). Status: `light_tiles` in the `POST /api/debug/tonemap` reply.

- **Weather is world state (`Core::WeatherSystem`, [`Weather.md`](Weather.md), 2026-12-26).** Once a world's
  `game.json` "weather" block or `POST /api/weather` sets it, the weather system is the ONLY source of the
  fog density and of the wetness / puddles / snow cover / rain amounts; the `fog.density` and `weather.*`
  knobs are then ignored, and `fog.enabled` / `weather.enabled` are not needed (the tier decides cost, not
  whether the world's weather exists). With no weather set, nothing is drawn and the knobs act as before.
  It also scales the key light (`sunColor *= 1 - 0.85 * overcast`, sun or moon; the sky fill is untouched),
  drives `WindSystem` speed and gustiness and the water wind speed, and leans the rain. `weather_rain.frag`
  now also draws falling snow (slow round flakes on the same shells) and fades rain streaks in steep
  downward views. Not affected by weather: the sky dome (no clouds), the far-terrain tiers' brightness under
  overcast beyond what the fog covers, characters, grass and foliage surfaces.

- **Tier defaults are ON since 2026-12-26 (LookQualityPlan section 7a).** The per-tier columns of
  `QualitySettings.h` now turn effects on, from the measured whole-frame costs: bloom, dither and metered
  exposure at every tier; the temporal resolve down to 120; contact occlusion and clouds down
  to 60; shafts, lamp glow and edit refresh down to 30; tiled lights (with their extra lights, `lights.extra_max`), the far ambient cascade, reflections, soft local shadows,
  dim-light sampling and 36-direction ambient at moonshot only. `fog.enabled` and `weather.enabled` are off
  in every tier: fog and weather are world state. "All knobs are off at every tier" above no longer holds;
  a measuring view still turns every effect off. `QualitySettingsTest.TierDefaultsAreTheMeasuredTable` pins
  the table.

- **Volumetric clouds (P8, `clouds.*`, on down to tier 60).** After the reference (`clouds.wgsl`,
  `cloud_march.wgsl`, `cloud_noise.wgsl`) with its constants: a layer 1500 m up and 2500 m thick over a
  flat ground plane, density = weather map x height profile x shape noise, eroded by detail noise; extinction
  0.06; two-lobe phase (0.7 / -0.25, weight 0.3); three scattering octaves; 6 light steps; sun scale 2,
  ambient scale 0.7; history blend 0.1. `cloud_march.frag` marches at half resolution, only where a pixel is
  sky or next to sky; `cloud_composite.frag` blends the result over sky pixels (after the contact,
  reflection and shaft passes, before fog). Noise is generated on the CPU on worker threads at first use
  (128^3 shape, 32^3 detail, 512^2 weather) and uploaded once. Lit by the key body's light BEFORE the
  weather's overcast dimming, and at a quarter strength at night (this engine's night light is raised for
  play; at full strength the clouds glowed against a black sky). Cover = `clouds.coverage` (0.45) with no
  weather, `mix(0.2, 1.0, min(overcast / 0.8, 1))` once weather is set (full cover from overcast 0.8, so a storm
  shows no blue gaps); the layer drifts with the wind. Deviations from
  the reference: one image where it keeps two, no cloud shadow on the ground, no curved planet, steps 96 /
  64 / 48 by tier. Clouds do not shade the terrain: the weather's overcast value does that.
- **Sharpening after the temporal resolve (`taa.sharpen` 0.2, `taa.sharpen_moving` 2.0; runs only when the
  resolve ran).** In the tone-map pass, before depth of field, bloom and the tone map: a 4-neighbour
  unsharp step clamped to the neighbourhood's own range. Strength = `taa.sharpen` + `taa.sharpen_moving`
  x the pixel's reactive share (capped at 1.5), the share read from the scene target's alpha through
  binding 5 of that pass. Not in the reference: added because wind-moved grass read soft (it halves the
  loss; LookQualityPlan ledger). Off in a measuring view (G5) and with the linear control curve.
- **Motion blur and depth of field (`motion_blur.*`, `dof.*`, OFF in every tier, as the reference ships
  them).** Both run inside the tone-map pass (`post_process.frag`), on scene radiance before bloom and
  the tone map, so they add no pass and cost no taps when off. Binding 2 of that pass, which held the
  disabled SSAO image, now carries the scene depth. Motion blur: camera motion only (reprojection of
  the pixel's depth through last frame's view-projection), 8 taps each way, shutter 0.5, capped at 4% of
  the image height; off on the frame after a camera cut. Depth of field: the reference's spiral gather
  with its occlusion rule (near blur spreads over what is behind, far blur never bleeds onto what is in
  focus), aperture 0.02, 12 px cap; auto focus reads 24 depth samples in the middle of the view per
  pixel where the reference keeps an eased value. Deviations: one pass where the reference has four,
  no per-object motion (a moving character is not blurred), no eased focus, and a pixel that depth of
  field blurred takes no motion blur. Neither runs in a measuring view (G5).

- **Overcast sky and air (weather).** Under overcast the sky fill and the distance haze lose their blue
  (the fill keeps its strength) and the haze darkens to 0.55. With the cloud volume off, `sky.frag` draws
  a flat grey deck from `push.camUp.w` = overcast and hides the sun disc. Rain and snow add extinction at
  every height (`fx.air`: 0.004 /m at full precipitation, counted over at most 400 m) that fades terrain
  into the deck's brightness; the sky itself is not hazed. Ours, not the reference's.

- **Fog on surfaces drawn after the fog composite.** Water (`water_surface.frag`) and glass
  (`transparent_voxel.frag`) take the same closed-form fog and precipitation haze themselves
  (`phxFogForward`, `screenfx.glsl`), without the shaft image. Before this they stayed crisp in fog.

- **Tiled lights: 64 more point lights, and dim-light sampling (P3b).** With `lights.tiled` on, the light
  buffer carries up to 64 point lights past the first 32 (`extraPointLights`, appended, so the nine other
  shaders that declare the buffer are unchanged) and `voxel.frag` reaches them only through its tile's bits
  (a tile is now four words: point 0-31, spot, extra 0-63). Extras have no fade envelope. With
  `lights.dim_sampling` (moonshot) a light worth under 4 display steps at a fragment is shadow-traced with
  chance = share / threshold and weighted by 1 / chance: same expected light, fewer marches, noise for the
  temporal resolve. Other receivers (characters, foliage, grass, water) still see 32 + 16.

- **36-direction ambient (P6, `ambient.rays_36`, moonshot).** `gi_probe.comp` traces its 18-direction set
  twice per refresh, the second turned by a fixed rotation, at half the refresh rate and twice the blend:
  the cost of 18, the same fade time, and a small opening found twice as often per refresh.

- **Temporal resolve and blown grass.** `grass.frag` and `foliage.frag` now write a reactive share in alpha
  (grass: up to 0.45 at a blade tip that is leaning in the wind; leaf cards 0.3), so the resolve trusts
  history less there and moving blades stop smearing into a soft mat.

### SSAO — still disabled
Depth-derivative normals degenerate at grazing angles and draw a dark band across screen centre.
`PostProcessor.h ssaoEnabled = false`, and nothing consumes its output. A forward renderer has no
normal buffer; fixing it properly means adding a normal attachment to the scene pass.

---

## 7. Measuring lighting changes

Use the rig; do not judge by eye.

- `tools/lighting_stats.py` — region-mean luminance, percentiles, and the **clipped-pixel fraction**.
  Measure the **viewport rect** (`docs/evidence/viewport_regions.json`), not the whole window: editor
  chrome pins the median otherwise.
- `tools/lighting_lab.py` — builds the LightingLab world (five one-variable rooms with written
  predictions and controls at both ends), drives fixed poses and a day/night sweep, and verifies by
  reading the world back.
- `POST /api/debug/shadow {"mode": 1}` — shadow-only view (white = lit, black = shadowed). Thin
  casters are unreadable against textured ground without it.

⚠️ Identical statistics across *different* scene states mean a **stale frame**, not a result. Settle
≥ 2.5 s and take two screenshots, keeping the second.

### What the probe-field ambient costs — measured in the REAL SCENE (2026-09-20)

The 2026-09-19 figures below were taken in the Lighting Lab, which is nearly empty. They are not
representative and should not be quoted as the cost. Measured in Ravenmere town instead, with
`tools/ambient_cost.py` reading the engine's own per-pass GPU timings
(`GET /api/debug/gpu_scopes`, which already reports a `GI Probes` scope), field ON vs OFF at three
fixed poses, noon, medians of 14-20 frames. Laptop RTX 1000 Ada.

| pose | frame ON | frame OFF | ambient costs | of which probe pass | of which Grass | of which Static Geometry |
|---|---|---|---|---|---|---|
| player spawn, down the street | 132.1 | 88.5 | **43.6** | 5.2 | 20.7 | 19.5 |
| nose to a wall | 87.7 | 35.3 | **52.4** | 5.3 | 20.1 | 7.7 |
| elevated, west end | 65.2 | 26.2 | **39.0** | 5.1 | 22.3 | 11.5 |

**After the grass fast path** (`phxAmbientUp`, same rig and poses, 2026-09-20). Grass ambient is
essentially gone; the whole frame drops 18 to 21 ms:

| pose | frame ON | ambient costs | of which probe pass | of which Grass | of which Static Geometry |
|---|---|---|---|---|---|
| player spawn | 113.7 (was 132.1) | **29.3** (was 43.6) | 5.6 | **0.9** (was 20.7) | 19.8 |
| nose to a wall | 68.7 (was 87.7) | **32.6** (was 52.4) | 5.6 | **-0.4** (was 20.1) | 8.1 |
| elevated, west end | 43.9 (was 65.2) | **18.2** (was 39.0) | 5.4 | **1.0** (was 22.3) | 11.6 |

Verified not to change the picture: outdoor grass luminance at two town poses moved -0.09 % to
+2.03 % (`docs/evidence/grass_look_{before,after}.json`, tone map off), the indoor-grass floor band
of all three enclosed lab rooms moved 0.1 %, and `ambient_model_check.py` stayed green on all five
invariants. **`Static Geometry` at +8 to +20 ms is now the largest remaining item.**

**The probe compute pass is 10-13% of it. The other 87-90% is per-fragment and per-vertex work in
the receivers**, i.e. the trilinear probe fetch (up to 8 neighbours x 4 SSBO reads) plus the
`phxSegmentBlocked` visibility test (up to 8 short traces), paid at every shading point.

**Grass alone is +20 to +22 ms in every pose, including the pose with almost no grass on screen.**
`grass.vert` calls `phxAmbient` per BLADE VERTEX (24 vertices per blade), so the cost tracks blade
count rather than screen coverage. That is the single largest item and it is a design error in how
G-141 wired grass up, not a tuning problem.

Implication for optimisation: skipping buried probes before tracing (the probe pass computes
`valid` *after* its 18 rays) can save at most about half of 5.2 ms out of ~45 ms. Not worth doing
on its own.

### What the probe-field ambient costs — Lighting Lab only, NOT representative (2026-09-19)

Lighting Lab, `in_door` pose (inside the door room looking at its far wall, grass and rooms in
frame), frame time via `/api/debug/engine_timing`, ON/OFF interleaved 4 rounds × 8 samples,
medians. The 4090 target has not been measured yet.

| Configuration | frame ms | Δ vs field off |
|---|---|---|
| field OFF (`/api/debug/gi` false: no probe pass, receivers on the open-sky fallback) | 6.5 | — |
| field ON, receivers with **no** visibility test (leaks through walls) | 13.9 | +7.4 |
| field ON, visibility test as 8 **micro** marches per fragment | 69.6 | +63 |
| field ON, visibility test as `phxSegmentBlocked` (cube-stepped, micro inside mixed cubes) — **shipped** | 17.0 | +10.5 |

The remaining +10.5 ms is the probe pass (18 micro-marched primary rays + a sun ray per hit, 1/8
of 55,296 probes per frame) plus 8 probe reads and ≤ 8 short segment tests per fragment. Next
levers, in order: primary rays through the two-level traversal (`phxDdaTrace` is still a micro
march), then 36 rays at 1/16 of the grid per frame.

### What the sky pass costs — measured, RELEASE
Toggle it with `POST /api/debug/sky {"enabled": false}`; that toggle exists **to make this
measurable**, since the pass otherwise always draws and there is nothing to subtract.

LightingLab, Release, 1600×900, median of 20 samples per state, sky ON minus sky OFF:

| Pose | Δ frame time |
|---|---|
| Looking up (most of the frame is raymarched sky) | **+0.10 ms** |
| Horizon (realistic gameplay mix) | **+0.15 ms** |
| Looking down (geometry covers nearly all sky pixels) | **+0.03 ms** |

**≈0.1 ms — negligible.** A full-screen 12-step view march with a 5-step inner sun march was the
obvious thing to suspect, and it is not worth optimising: a sky-view LUT would buy back a tenth of a
millisecond. If the LUT is ever built it should be for **accuracy** (multiple scattering, the blue
hour), not for speed.

⚠️ `/api/debug/engine_timing` reports identical `cpuFrameTime` and `gpuFrameTime`, so these are
frame times, **not** an isolated GPU measurement. Treat the split as unmeasured.

**Reference measurements** (LightingLab, exposure 8, AgX, viewport region): noon exterior mean 0.145
with 0.00 % clipped; golden hour 0.160; hearth interior 0.245 with 0.00 % clipped (was **29.72 %**
before the tone map); full moon 0.0094 > first quarter 0.0053 > new moon 0.0043.

---

## 8. Known gaps

| Gap | Detail |
|---|---|
| **Blue hour** | Single scattering cannot produce it — the twilight zenith measures B/R = 0.94. Needs a multiple-scattering LUT. Pinned as `DISABLED_TwilightZenithIsBlue_NeedsMultipleScattering`. |
| **Moon shadows** | Moonlight is unshadowed; the cascades are fitted to the sun. Fitting to the dominant body earns real moon shadows. |
| ~~No stars / airglow~~ | SHIPPED — stars + airglow render. (Measured 2026-12-22: they do not clear the bloom threshold.) |
| **No real AO** | The per-corner skylight nibbles that gave implicit AO are gone (U7); nothing replaced them. SSAO is disabled (§6). |
| ~~Bloom produces spots~~ | REBUILT 2026-12-22 as the reference engine's pyramid (ceiling on the bright-pass, streak) (§6). Default off, awaiting owner sign-off. |
| **No AA** | The grade pass now exists, so FXAA/TAA is unblocked but not built. |
| **Point lights** | See §4 — occluded by a binary trace but no shadow maps, intensities π× dim since the Lambert fix, not persisted. |
| ~~CPU debris reads the per-cell bake~~ | RESOLVED 2026-10-04 — the CPU `DebrisSystem` and its `DebrisRenderPipeline` were deleted (`docs/archive/DebrisInteractionPlan.md` D2); all debris is GPU debris, lit by `voxel.frag`. |
| **Geometry beyond the probe grid gets a WRONG answer, not a coarse one** | The field covers ±48 u (x/z) and ±24 u (y) around the viewer; outside it `phxAmbient` returns the open-sky hemisphere, which is wrong in BOTH directions. Measured 2026-09-20 with a stationary camera by toggling the field, which takes the identical fallback path (`tools/coverage_gap.py`, `docs/evidence/coverage_gap.json`): a sealed room 2.11× too bright, a room sealed by a 1-micro roof 2.09×, a wall lit only through a 1-wide door 5.75×, an exterior wall 0.23× (4.3× too DARK, because the fallback carries no sun bounce off the lit ground); an open-roof room's sunlit floor moves 0.94×, i.e. only fully-open surfaces are unaffected. How much of a real frame this touches (`tools/town_coverage.py`): Ravenmere town, player spawn looking down the street 97% of geometry inside the grid, an elevated vantage from the town's west end 80%. Direct sweep (`tools/ceiling_sweep.py`, `docs/evidence/ceiling_sweep.json`): a fixed enclosed ceiling with the camera flying up beneath it reads the fallback EXACTLY while uncovered (field on vs off identical to 4 dp at 24, 26 and 30 u) and departs once covered (×1.02 at 22 u → ×1.87 at 6 u). Coverage ends at viewer + 22 u vertically, as the grid arithmetic predicts. The boundary is **not** a hard seam: `PHX_GI_EDGE_FADE_PROBES` cross-fades over the outer 8 u, so the error ramps rather than jumping. Fix = a far cascade (sparse probes, many directions, per `EngineAdvancesResearch.md` §4) so the near field's edge lands inside a coarse field instead of on an assumption, converting the boundary from a brightness error into a resolution difference. |
| **Probe bounce albedo is a constant** | `gi_probe.comp` bounces with `kBounceAlbedo = 0.30` for every surface (the occupancy stores solidity, not material), so a white wall and a dark floor bounce alike. A material id in the occupancy pool is the fix. |
| **Probe angular resolution** | 18 fixed directions per probe: a 1-wide opening is seen only by the probes right at it; the rest of the room fills in by the probe-to-probe bounce, which is what `ambient_model_check.py` A4 measures. |
| **Small-opening flicker** | A surface lit only through a 1-wide doorway (≈1 % of a probe's sphere) still drifts over seconds even with the camera still: measured ±25–50 % around a value 2× the ambient floor (blend 0.05). Invisible under the AgX toe at game exposure so far, but the fix is more rays per probe (36 at 1/16 of the grid per frame costs the same as 18 at 1/8). |
| **Probe refresh latency** | 1/8 of the grid per frame and a 0.05 temporal blend: a world edit takes ~20 refreshes (~160 frames, ~2.5 s at 60 fps) to reach 2/3 of its final effect; moving fast re-snaps the grid and the fresh band starts from an unblended single estimate. A surface lit only through a 1-wide doorway (≈1% of a probe's sphere) still drifts over seconds — measured ±27% at blend 0.08; 0.05 is shipped and not yet re-measured. More rays per probe is the real fix. |
| **Grass under a roof at noon is sunlit** | Lighting Lab sealed room: blades on the floor read 0.041 linear (exposure 16) against 0.0018 on the wall, in both the old and the new ambient model — the sun term, not ambient. Ravenmere G-142. |
| **Glass pane reads black from inside a sealed room, before and after the sky-trace change** | Lighting Lab window room, pane at eye height in the -Z wall, camera 5 u inside looking at it: mean luminance 0.008 with the constant-1.0 sky AND with the traced sky. Either the glass's own lit term is negligible next to its alpha or the transparent pass does not composite there; the exterior should show through. Untested from outside. Open — measure the OIT composite of a lit pane before changing the glass model again. |
| **Far LOD sees full sky** | `far_terrain.frag` / `far_tree_mesh.frag` use the open-sky hemisphere — no interiors at that range, and it is exactly the field's own out-of-grid fallback. |
| **Metals** | No environment/IBL term, so they read dark except in direct light. |
| **T-junction cracks / character speckle** | Open render defects at greedy-merge borders; see `RenderOptimization.md`. |

## 9. Change log (append a line per lighting/shadow change; the fingerprint line is written by `tools/lighting_doc_check.py --update`)

- 2026-12-26 - **no-shadow point lights (`occupancy.glsl` `phxLightVisibility` / `phxAreaLightVisibility`).** A point light with `PointLight::castsShadows = false` uploads a NEGATIVE `extentAndPad.x`; both visibility functions return 1 for it before any march, in every receiver (one include). Only emissive-voxel lights set it, from a material's `"emissiveLight": {"castShadows": false}`; the same block adds `enabled`, `radiusScale`, `maxRadius` for the light a glow material generates (not its glow). Every existing light keeps a positive extent, so lighting is unchanged unless a project opts in. Census: `/api/debug/light_stats` `no_shadow_point[_uploaded]`.
- 2026-12-22 - **post: metered exposure calibrated** - reference form (factor x authored exposure, first reading snaps), key 0.12, 1x to 1.5x, fitted to metered Look Lab and Ravenmere readings; runtime `autoKey`/`autoMin`/`autoMax` on `/api/debug/tonemap`. Still default OFF.
- 2026-12-22 - **post: P1 reshaped to the reference engine (JC Voxel 8500a96)** on the owner's direction: five levels, brightest-of-four extract with ceiling 0.5 and gain 3, half-and-half upsample, sideways streak, intensity 0.08; meter patches 0.4 / 0.15; exposure key 0.5 within 1x to 5x authored, speed 3; dither half a step, one value per pixel, eight-frame cycle. Still default off.
- 2026-12-22 - **post: bloom rebuilt as a pyramid, metered exposure, tone-map dither (LookQualityPlan P1); all default OFF.**
  No change to `lighting.glsl` or to any receiver: the scene image is the same. `blur.frag` (ten gaussian passes at one
  resolution, reach about 14 px) is replaced by `bloom.frag` (six-level downsample / upsample, bright-pass bounded per tap).
  `post_process.frag` gains a dither term after the tone map. Exposure can follow a centre-weighted luminance meter within
  one stop of the authored value. All read the quality setting; `/api/debug/tonemap` is now one handler for both hosts.
  With the knobs off the composite is the old expression with bloom 0. Section 6; `docs/evidence/look/p1/README.md`.

- 2026-12-17 - **glass: opt-in clear model (`"alphaSource": "material"`), `transparent_voxel.frag` only.** A material
  that sets it gets coverage = its own alpha (floor one alpha step, 1/255, instead of 0.01; the texture alpha adds nothing),
  shows its diffusely lit colour only in that fraction, and reflects lights with a polished highlight (exponent 512, sun +
  point lights, same shadow / sun gate / light visibility) that does NOT scale with alpha (premultiplied into the WBOIT
  layer). Engine Glass does not set it: its path is the unchanged expression, measured equal before/after (lamp, space sky,
  same pose: median 43, max 180). Opt-in pane at alpha 0.004: median 6 (open sky 0) with a tight lamp reflection.
  GlassTransparency.md section 10.

- 2026-12-14 - **merge (feat/tree-unification <- main): the flora fast occupancy read on main's native 8^3 cells.** No lighting math changes. `lightOccupancyOf` keeps main's layout (one bit per 1/8 m voxel, `microPerAxis` 8) and reads a mixed block's 512 materials directly through a fixed table instead of one store lookup per voxel (TreeSystemPlan phase 4 re-stamp budget); `FloraRuntime.LightOccupancyOfAForestChunkIsFastAndEqualsTheReference` compares it bit for bit with main's per-voxel loop (equal; 1.23 vs 10.45 ms on a forest chunk). `packOccupancyPool` keeps main's density check and the flora branch's single reserve. `foliage.frag` (the sprig depth pre-pass) regenerated on the merged sources.

- 2026-12-13 - **merge: native 8 cells/m occupancy on the direct-address pool layout.** The Endar Spire branch's
  density-carrying readers (occBox.w bits 8..11, `packed.microPerAxis`) were merged onto main's one-read uint16 cube-address
  table. Addressing is main's. Every micro decode (cube split, in-cube bit, world<->micro scale) uses the pool density. The
  per-chunk directory and cube classification are density-independent (cube units). The GI probe push block carries both
  main's batched `dispatch` word and the branch's camera-relative `cameraWorld` (8 x 16 B = the 128 B budget), so the local-light
  bounce runs inside the batched dispatch. The receiver start offset is the branch's 0.01 native cell, combined with main's
  same-chunk directory cache.

- 2026-12-12 - **diagnostic mode 16 isolates the general GI receiver's visibility marches.** `phxGiIrradiance` now takes an
  explicit `traceVisibility` parameter; every production `phxAmbient` call passes true and the probe writer retains its existing
  no-receiver-trace path. `phxAmbientNoVisibility` passes false and is reachable only from `voxel.frag` debug-shadow mode 16,
  returning at the same point as mode 14. Thus mode 16 versus 14 keeps the probe field, validity, hemisphere/trilinear weights,
  textures and shadows identical and removes only the up-to-eight short surface-to-probe occupancy marches. This is measurement
  instrumentation, not a lighting change or shipped fast path; the RiverFallOn route is pending a free GPU.

- 2026-12-12 - **probe refresh scheduling is live and recorded; total lighting work is unchanged.**
  `/api/debug/gi_probe` exposes `phases` and `batch_groups`; route evidence records both the planned and the last actually recorded
  probes/groups/commands. Phase-count controls proved that phase 16 cannot materially shorten the dispatch, so refresh remains 1/8.
  The same 6,912 probes / 108 groups / 18 rays are now recorded in commands of at most eight groups (14 commands) so the independent
  water queue can run between scheduling boundaries. Two restored-world pairs reduced frame p99 from 29.394/36.531 to
  25.536/28.291 ms without changing the ~4.1 ms probe work. Zero keeps the old one-command A/B. At frozen effect time and a fixed
  LightingLab camera, both the repeated control and one-command-to-eight-group comparisons changed 0 of 587,384 pixels (maximum
  channel delta 0). The ambient rig reproduced A1/A2/A4; A3 failed identically because its saved micro-roof room is already
  open/bright in the baseline. The water owner's same-camera river-clip review remains required before final sign-off.

- 2026-12-07 — **switched-world leaf sprigs: depth pre-pass (`docs/TreeSystemPlan.md` phase 4, dense-forest render cost).** No lighting math changes. `foliage.frag` gains a specialization constant `kDepthOnly` (constant_id 0, default false): true ends the fragment right after the cut-out discards (clip plane, radius fade, mask), so its pipeline writes depth only. The switched world's sprigs (`RenderCoordinator::renderVoxFoundSprigs`) draw every visible range with that pre-pass pipeline, then again with the lit pipeline at depth `>=` (reverse-Z `sceneDepthCompareOpEqual`) and no depth write -- the lighting runs once per pixel instead of once per stacked card. `voxfound_foliage.vert` declares `invariant gl_Position` (the two pipelines must rasterize the same depth). Other `foliage.frag` users (today's cards, kinematic, mirror pass) keep the default (one lit pass). Measured (Release, FloraStressLab old forest, S1 pose, `tools/flora_4_sprig_cost.py`, `docs/evidence/flora/p4_sprig_cost_diag2.txt`): sprig pass 191.0 / 189.4 ms (drift control) -> 28.3 ms, frame p50 203 -> 44 ms; image off vs on 0.946 mean abs / 3.2 % px > 8, the off/off control 0.941 / 3.2 % (wind frozen) -- the same image. Knob: `/api/debug/foliage {"prepass":bool}` (default true).

- 2026-12-05: **local lights now contribute bounded indirect room fill.** `gi_probe.comp` selects
  the strongest in-range uploaded point/area source per refreshed air probe, evaluates one
  `phxLightVisibility` segment, and injects a 0.20 share of its 0.30-albedo bounce into the six
  ambient-cube lobes. The light SSBO descriptor (binding 3) is now compute-visible as well as
  fragment-visible; without that stage flag the new compute declaration read no usable lights.
  Direct point/spot lighting and its wall occlusion remain in the forward pass. At the fixed
  Endar Spire review pose `(29,32,65)`, debug mode 16's ceiling-region mean rose 12.616 -> 29.877
  and the fraction below two 8-bit luma steps fell 76.20% -> 7.92%; the ceiling remains darker
  than the directly lit floor. A blocked probe-to-emitter control across the adjacent wall stays
  blocked. Debug GPU timing over 120 distinct frames: GI probes mean 5.153 ms, p90 6.003 ms.

- 2026-12-05: **native VoxFound light occupancy, emissive faces, and bounded area penumbrae.** The switched
  1/8-m world now packs one occupancy bit per source voxel instead of centre-resampling 8^3 geometry into the
  legacy 9^3 lattice; the active density is encoded in the occupancy control word and used by every CPU/GPU reader.
  Local-light rays start half a native cell outside the geometric face. Finite area emitters use nearest and
  mirrored-far visibility samples only when they are the strongest area source at that fragment, capping the filter
  at one extra march; sealed-corner and exterior-leak contracts remain binary-safe. VoxFound face flags carry
  material emission independently of uploaded-light selection, so every exposed `glow` face remains luminous even
  in debug mode 15. Runtime audit: 64/64 mixed cells agreed at density 8, zero dropped chunks; exact review pose
  `(29,32,65)` held 58 FPS in Debug mode 16. Focused result: 50/50 tests; all 120 shaders compile.

- 2026-11-28 — **leaf cards + grass in mirrors (`docs/VoxelFoundationPlan.md` D4 follow-up S11).** No lighting math changes. `grass.frag` and `foliage.frag` declare the trailing UBO fields (windDebugA/B, reflectClipPlane) and discard behind the reflection pass’s mirror plane (a no-op elsewhere); the reflection pass redraws the switched world’s cards and blades with the reflection descriptor set. Also S9: glass shards (loose bodies) through the OIT pass, body / LOD casters skip clear materials.
- 2026-11-28 — **glass casts no shadow (`docs/VoxelFoundationPlan.md` D4 follow-up S5).** No receiving shader touched. `voxfound_face_shadow.vert` collapses a clear (transparent) material’s faces; the clear bits ride the shadow push constants (range 84 -> 128 B, `clear0/clear1` at offset 96). The LOD-caster path and loose bodies still cast glass.
- 2026-11-28 — **glass + mirrors on the switched world (`docs/VoxelFoundationPlan.md` D4 follow-ups S2 / S3).** No lighting math changes. `voxel.frag` gains one discard: fragments behind the reflection pass’s mirror plane (UBO trailing field `reflectClipPlane`, camera-relative; (0,0,0,1) = no clip, every other pass). The REFLECTION UBO now starts from the frame’s main UBO (it set only view / proj / sun / ambient, so exposure, atmosphere, cascades and GI were zero) and the reflection descriptor set copies set-0 bindings 1-13 from the main set each frame (only 0-4 were ever written): reflections were black. Voxfound face words carry the old static flag packing (bit 1 transparent + alpha byte bits 2-9, bit 10 mirror); `transparent_voxel.frag` draws the voxfound faces in the OIT pass; the new `mirror_voxel_vf.frag` is `mirror_voxel.frag` with the reflection sampler at set 2. Known: glass still casts a full shadow (the voxfound shadow pass has no face table); the reflection draws no sky, grass, leaf cards or characters’ lighting match.
- 2026-11-22 — **the light occupancy from the voxel-foundation store when the world switch is on (`docs/VoxelFoundationPlan.md` F7.3b, section 4.4).** No shader or lighting math changes; the pool layout and every reader (probe field, light visibility, debris) unchanged. `RenderCoordinator::setVoxFoundOccupancy(source)`: while set, the residency pass packs the switched region's chunks (`VoxFound::lightOccupancyOf`, micro bits sampled at 1/9 m centres from 1/8 m voxels) with per-chunk edit revisions instead of chunkMap's; off (the default) = today's pool. Found by F7.4: with today's hidden chunks feeding the pool, the switched 1/8 m ground read ~0 ambient (view 7, curve 0: 1.14 / 255) because today's 1/9 m ground sits above it; with the new source 33.5, an edited hole 55.9. Pixels at F2.19's 5 poses vs the switch with today's occupancy: GI off 0 px; GI on 0 % at the overviews, 38.9 / 9.1 / 23.0 % at the ground poses (the probe ambient now from the drawn ground).
- 2026-11-18 — **voxel-foundation bodies drawn with one transform (`docs/VoxelFoundationPlan.md` F5.3).** No lighting math changes. A new feeder of `voxel.frag`, `voxfound_body.vert` (loose bodies: the 8 B face record + a body index; one rotation + camera-relative translation per body; normals rotated, `shadowCoord` from the true world position), and a new caster, `voxfound_body_shadow.vert` (mid + near cascades, same layout and state as the preview casters). `voxel.frag`: one change, in the varied-tile sampling only -- a body face (flags bit 16 with the LOD bit 23 clear) takes its varied-tile coordinates from `texCoord`, which carries the REST-frame world-face coordinates, so the tile is chosen where the voxel was when it broke off and moves with the piece (the engine's other moving voxels turn varied off instead). Every other receiver path is unchanged: bit 16 is read only with bit 23 clear, and no other feeder sets it. Gate: bodies vs the same voxels through the preview at rest differ in 15 of 185,000 box px above the +-1 control floor (`docs/evidence/voxfound_f53_live.jsonl`).
- 2026-11-14 — **voxel-foundation preview: the leaf-mass appearance (`docs/VoxelFoundationPlan.md` F2.14f).** A new receiver, `voxfound_leafmass.frag` (own pipeline pair; `voxel.frag` untouched): the coarse leaf mass is lit with `foliage.frag`'s card model (up-facing `phxAmbient`, `0.7 × phxShadowFast × phxSunGate` with no N·L, backlit transmission, lamps, × 0.91, no aerial perspective) on the leaf texture's opaque average colour. Runtime A/B `voxfound_preview {"lod_leaf_look":bool}` (default true; false = through `voxel.frag`, the F2.14c look); the handoff itself stays off by default. Numbers in the plan.
- 2026-11-14 — **voxel-foundation preview: sprig → leaf-mass handoff (`docs/VoxelFoundationPlan.md` F2.14c).** No lighting math changes; `foliage.frag` untouched. `voxfound_foliage.vert` (feeds `foliage.frag`) may lower its `vFade` output to 2(h + ½ − L) when the preview was built with `lod_sprig_level` h and `lod_auto` is on (push block +lodC +lodHandoff, 80 B; `foliage.vert` and the foliage shadow shaders read the 72 B prefix only), so sprigs dither out by size on screen; the coarse leaf mass at levels ≥ h is drawn by `voxel.frag` as ordinary solid faces of the leaf material (measured: darker and patterned vs the cards, −28 luma with no preview casters — the mass appearance is owed). Default off.
- 2026-11-13 — **voxel-foundation preview: coarse face casters (`docs/VoxelFoundationPlan.md` F2.14b).** No lighting math changes; no receiving shader touched. A new caster pair, `voxfound_face_shadow_lod.vert/.frag` (`ShadowMap::ensureVoxFoundLodPipeline`, own layout: set 0 = chunk data, 92 B push for vertex + fragment, same state as the chunk caster: 36-index under back cull, same depth bias), draws the preview's pyramid levels into mid ∪ near when `voxfound_preview {"lod_casters":true}` (default OFF). Each caster fragment keeps the level the main view shows at its distance ONE LEVEL LATER (`kLodCasterLag`; without the lag a coarse caster above the fine surface shadowed it in a stipple, screen-pixel vs shadow-texel dither), floored at log2(8 × the cascade texel). Chunks whose box allows one level use the plain caster pipeline. Same pose, wind 0, GI off: ≤ 0.055 % of viewport pixels change vs level-0 casters (controls 0 %, casters off 0.84-5.98 %).
- 2026-11-13 — **voxel-foundation preview: pyramid level chosen per fragment by size on screen (`docs/VoxelFoundationPlan.md`
  F2.14).** No lighting math changes. `voxel.frag` gains a discard that only the voxfound face shaders can reach (flags
  bit 23, which static faces never set): a fragment is kept only if its level is the one picked for its distance, dithered
  over half a level with the 4x4 Bayer of tiers 5/8b. `voxfound_face.vert` / `voxfound_face_mdi.vert` OR the level bits
  into `flags`. Casters unchanged (level 0, mid ∪ near). Off by default (`voxfound_preview {"lod_auto":true}` turns it on).
- 2026-11-13 — **voxel-foundation preview: shadow-caster culling (`docs/VoxelFoundationPlan.md` F2.12).** No lighting
  math changes; no receiving shader touched. The preview's casters (faces mid ∪ near, sprigs mid) are culled per chunk
  by today's chunk caster rule (fitted radius + margin) plus the cascade's light frustum (default on).
  `voxfound_face_shadow.vert` gains a multidraw path (`useChunkDataSsbo` = 1: origin = push offset +
  `origins[drawIndexBase + gl_DrawIDARB]`), used only by the per-cluster light-frustum cull, which is OFF by default
  (measured slower). Same pose, wind 0, GI probes off, viewport box: none vs per-chunk vs per-cluster equal to the
  shot-to-shot control at 5 poses; face casters off changes 7.4-9.8 % (the rig sees the casters).
- 2026-11-13 — **voxel-foundation preview: GPU-culled indirect multidraw (`docs/VoxelFoundationPlan.md` F2.11).** No
  lighting math changes; `voxel.frag` untouched. A new receiving vertex shader, `voxfound_face_mdi.vert`, draws the
  preview's faces in the main pass with one `vkCmdDrawIndexedIndirect`; it is `voxfound_face.vert` with the chunk origin
  read per draw (set 1 binding 1) instead of from push constants, same outputs to `voxel.frag`. Shadow casting is
  unchanged (per-chunk, F2.4). Same pose, wind 0, GI probes off: 0 differing pixels against the per-chunk path at 5 poses.
- 2026-11-13 — **voxel-foundation preview drawn per chunk; A/B switch for today's casters (`docs/VoxelFoundationPlan.md` F2.8).** No lighting math changes, no shader touched. The preview's faces and sprigs are now drawn per chunk range at each chunk's own origin, in the main pass and both of their shadow casters (mid ∪ near faces, mid sprigs), same pipelines as F2.4. A debug switch (`renderCoordinator->setHideWorld`, `voxfound_preview {"hide_world":true}`) stops today's world from drawing AND casting (chunk casters single-draw and multidraw, foliage cards, grass), so the 1/8 m store's whole frame is measured alone in the same session; off by default. Same-pose check: the forest region reads as the same scene in both configs (`docs/evidence/voxfound_f28_*.png`).
- 2026-11-12 — **voxel-foundation preview draws the 8 B face record (`docs/VoxelFoundationPlan.md` F2.5).** No lighting math changes. `voxfound_face.vert` no longer takes a host-looked-up texture word per instance: it reads the texture word from a 256 × 6 table at set 1 (its own pipeline layout, set 0 shared and bound as before), so `voxel.frag` receives the same `textureIndex`/`flags`. `voxfound_face_shadow.vert` drops its unused third attribute (stride 8). Same pose, leaves as voxels: 0 differing pixels against the 12 B path over 696 × 625 px of preview; a wrong-face-slot mutation changes 36.6%.
- 2026-11-12 — **voxel-foundation preview casts shadows (`docs/VoxelFoundationPlan.md` F2.4).** No lighting math changes, no shared include touched. `renderShadowPass` gains two debug-preview casters, only while `POST /api/debug/voxfound_preview` has a preview: its 1/8 m faces into mid ∪ near (`ShadowMap::ensureVoxFoundPipeline` = the chunk caster's layout + state, `voxfound_face_shadow.vert`, 36-index both-windings under back cull per M5), and its leaf sprigs into mid next to today's cards (`FoliageRenderPipeline::renderShadowVoxFound`, `voxfound_foliage_shadow.vert` = `foliage_shadow.vert` with a 1/8 m decode). Measured at the same pose relative to each trunk (today's grid-3 oak vs the 1/8 m oak, canopy-only box): canopy luma mean 130.6 vs 128.9 (2.25 sprigs/m²) / 131.9 (4.5), p50 130.5 vs 129.5 at 4.5; with the sprigs NOT casting the 1/8 m canopy reads 207 — the flat-pale look F2.3 showed. Evidence `docs/evidence/voxfound_f24_*.png`.
- 2026-11-23 - **`water_surface.vert` / `.frag`: the edge blend** (WaterCore.md 58.11, OFF by default: `water_ripples {edge_blend: {on, m}}`): a record top-face vertex within M of a live volume's box is lifted toward the volume's drawn edge (EdgeBlend.h line for line); the Ripples buffer gains the edge block and is visible to the vertex stage. Geometry only; no lighting term changes.
- 2026-11-23 - **`water_surface.frag`: the far ripple** (WaterCore.md 58.8, a look switch, OFF by default: `water_ripples {far: {on, gain}}`): where a ripple layer's rings fade or end, a procedural slope (FarRipple.h, line for line) tilts the top normal; the Ripples buffer gains `vec4 far[8]`. Off, the shading is unchanged; the lighting model and every other receiver untouched.
- 2026-11-22 - **`water_surface_pull.vert`: an optional smoothed top normal** (WaterCore.md 58.5, a look switch, OFF by default: `water_render_core {top_normal_smooth: k}` shades the device-drawn top quads with the surface's normal over +-k cells; k = 0 is the quad's own normal, unchanged). The lighting model and every receiver are untouched; the record's tiles now also carry the record's current in u / w (`WaterCoreManager::buildRecordTile`) - the flow the shader already read, not a lighting change.
- 2026-11-15 - **`water_surface.frag`: a ripple layer reads 0 outside its window** (WaterCore.md 54.4, W5.3: the river ripple layer is drawn on record tiles that reach past its window; `rippleAt` clamped to the edge row before). No lighting, shadow or ambient change: the ripple only tilts the water's normal, as before.
- 2026-10-19 — **FIXED: GPU debris no longer shadows its own sunlit faces.** `dynamic_shadow.vert` placed every caster at `centre + inScale * 0.5` while `dynamic_voxel.vert` draws the body at `centre` — a half-voxel +X+Y+Z shift present since the shadow pass was born (`7a36910f`, 2026-05-11). The shifted caster covered the real top face, so a resting debris cube read as a hard-edged black slab locked to the face (near + mid cascades both use this shader). The term is deleted; caster and receiver positions now agree. Red→green at one pinned pose in DebrisPushTest (shadow-only view, mode 13, curve 0): aligned debris top 0.6 luma / 99.1% black → 199.1 / 0.0%; static-block top control 176.6 → 177.0. Kinematic casters (`kinematic_shadow.vert`) already matched their receiver and were checked unchanged. Evidence `docs/evidence/dynamic_shadow/`, probe `tools/debris_self_shadow_probe.py`. Limits: N=1 (one pose, one sun angle); before/after were separate engine sessions with the rig re-spawned (the measured aligned lattice has no spin, control matched); ground shadows after the fix are visually present and anchored at the body base but not measured numerically (grass blades move between frames). No lighting-model change.
- 2026-10-14 — **Merge of the two mains: the light march keeps the G-157 end-cell test on the L3a two-level walk, and emitters keep G-158's one-light-per-cube model.** `phxLightVisibility` now runs `phxSegmentBlocked` (L3a, cube cells) and then tests the target cell itself, because the stop-short is the emitter's measured extent and that cell is the wall a flush sconce sits on; CPU mirror `packedPoolLightVisibleTwoLevel(..., emitterExtent)` identical, `OccupancyTraversal.LightVisibilityTwoLevelEqualsTheMicroMarch` pins it at varied extents (20000 segments, 0 differ). Upstream's L1 coincident-emitter merge (Σt) is a no-op guard behind G-158 (brightest constituent, power-weighted centroid) - see `PerfProgram2026-09.md` §13 note. Point lights carry both `LightSource` (upstream) and `extent` (G-157). The per-frame occupancy buffers (upstream `d7c697d0`) replace the G-177 `deviceWaitIdle` guard. All `.spv` rebuilt from the merged sources.
- 2026-10-10 - **simulated water's in-scatter is lit by the shared model** (`water_common.glsl` `waterLightAt`, WaterCore.md 21.3): `phxAmbient` (up) + the sun x the near ∪ mid fast shadow x `phxSunGate`, Lambert 1/pi, times the water's irradiance reflectance R (0.02 clear / 0.08 turbid in G, Mobley; the shipped per-channel shape kept). Replaces an unlit constant radiance that, after the x8 exposure, made the Small pond glow ~3x brighter than its floor (floor 21 % of the picture; now the floor's detail survives 0.775 vs 0.349, `tools/water_clarity_probe.py`, `docs/evidence/water_core_e/s0_clarity.json`). `water_surface.frag` only; the sea (`water.frag`), `water_cell.frag` and `water_underwater.frag` unchanged (`scatterLit = 0`). Every water includer's std140 UBO prefix now reaches `giProbeGrid`. New receiver row in §0.2.
- 2026-10-09 - **water reflects the atmosphere** (`water_common.glsl` `waterSkyReflection`: `phxSkyRadiance` + `phxSunDisc` along the reflected ray, replacing a hardcoded daylight gradient that read white after exposure; WaterCore Phase F2, docs/WaterCore.md 17.3). New receiver `water_surface.frag` (the simulated water's own surface mesh) shares the water model; `shoreFoam` input gates the sheet's waterline/surf foam off for simulated water. Ambient/sun/shadow model unchanged.
- 2026-10-05 — **`occupancy.glsl` gains `phxOccupancyState` (empty / solid / UNKNOWN) and overridable
  binding slots** (`docs/archive/DebrisInteractionPlan.md` 1c, step 1). GPU debris is about to read this
  occupancy, and for debris "not solid" outside the box or in a non-resident chunk means falling
  through the world, so it needs the third state; the lighting answer (`phxOccupancySolid` → no
  occlusion) is untouched. `PHX_OCC_SET` / `PHX_OCC_BINDING_DIR` / `PHX_OCC_BINDING_POOL` default to
  0 / 11 / 12 so a pipeline with its own layout can bind the same two buffers. **No receiver
  changed: every lighting `.spv` rebuilt byte-identical.** CPU mirror `packedPoolOccupancyState`,
  pinned by `VoxelLightOccupancy.OccupancyStateIsSolidOrEmptyWhereKnownAndUnknownElsewhere`.
- 2026-10-04 — **CPU debris receiver deleted** (`docs/archive/DebrisInteractionPlan.md` D2): `debris.vert/frag`,
  `DebrisRenderPipeline` and its CPU light sampler (`ambient + sun × 0.5 × sky²` from the per-cell
  bake) are gone with the CPU `DebrisSystem`. Its only producer was the no-GPU derez fallback,
  which now removes the character without debris. All debris is GPU debris through `voxel.frag`;
  §0.2 loses a row, R8 loses its logged exception, the §8 gap is resolved. No shader changed.
- 2026-09-25 — **A moonless night is dark, not black (G-186).** User, after a long session: "it is very very very dark ... this is too dark". Measured on the shipped exe (`tools/rv_night_l4.py`, settle mode, 60 s per case): world luma new moon 2.6, full moon 12.7, noon 69 - nothing but the moon lit a night, and 20-minute days put a new moon ~4.7 h into a session (the moon is also below the horizon for part of every night). Added `SkyBodies::moonlessNightFill(toSun)` to the world's ambient (`a.ambientColor`, NOT the sky dome, whose airglow twilight bounds from above): `kMoonlessNightShare` (0.5, a LOOK constant) of the default full moon's ambient share (`kMoonSkyShare`, now shared in `CelestialBody.h`), faded by sun elevation - full below -6 deg, zero above +6 deg. The first cut had no fade and was ~38% of the noon sky's ambient (caught by its unit test; noon measured 69 -> 74). After: new moon ~6, full moon ~18, noon 68.7 (unchanged). `ambient_model_check` measures at noon, where the fill is zero by construction. Test `CelestialBody.AMoonlessNightStillGetsAmbientButNotEnoughToMatterByDay`. Also measured: the probe field takes ~60 s to settle after a jump in time of day - invisible in play (the clock moves slowly), visible to any rig that jumps the clock.
- 2026-09-26 — **The night fill and the lunar cycle are per-game settings.** The moonless-night fill in `a.ambientColor` is now `m_skyBodies.nightFillAmbient(toSun)` = `moonlessNightFill(toSun) * sky.nightFill` (game.json `sky.nightFill`, default 1.0 = unchanged; 0 = physically black moonless nights). `sky.lunarCycleDays` (default 28 = unchanged) sets the period of every reflective body without its own `periodDays` (N/(N-1) days) and the DayNightCycle fallback moon. No shader change; with no `sky` block the frame is bit-for-bit the same computation. Tests `CelestialBody.NightFillScalesTheMoonlessNight`, `CelestialBody.LunarCycleDaysSetsTheMoonsCycle`.
- 2026-09-25 — **The sun crosses the SOUTHERN sky; the moon starts full (Ravenmere G-164).** Every body's daily arc now comes from ONE function, `Graphics::skyArcDirection(hourAngle, latitudeRad)` (`CelestialBody.cpp`), used by both `SkyBodies` (the discs, the dominant light, the shadow cascades) and `DayNightCycle` (the ambient ramp, `isNight`, the fallback moon) - they had duplicate copies of the arc. The arc is the engine's original swing tipped about the rise-set axis by an observer latitude (`SkyBodies::latitudeDeg`, JSON `sky.latitudeDeg`, default `kDefaultLatitudeDeg` = 40: noon elevation 90 - 40 = 50 deg, to the south, -Z); the original passed through the zenith, so the noon sun stood straight overhead - outside every third-person frame - and noon shadows vanished. Rise and set points are unchanged. **Consequences for lighting:** noon shadows now have length (the cascades fit a 50 deg sun), noon sun and sky irradiance drop to their 50-deg values (`Atmosphere::sunlightColor` / `skyIrradiance` of the new direction), and `DayNightCycle`'s ambient ramp peaks at sin 50 deg = 0.77 of its old noon input. `sky.latitudeDeg: 0` restores the old arc. The default moon's `phaseOffset` is 0.5 (full on day 0; it was new, i.e. unlit, for a world's first nights), and the renderer takes the moon's direction from the sky bodies (`RenderCoordinator::skyMoonToward`), not the cycle's duplicate. No shader changed. Tests: `CelestialBody.TheNoonSunStandsInTheSouthAtNinetyMinusLatitude`, `TheDefaultMoonIsUpAndFullOnTheFirstNight`; L4 `tools/rv_sky_l4.py`.
- 2026-09-23 — **Glass is blended again: the OIT pass is re-enabled, and glass casts no shadow**
  (`docs/GlassTransparency.md`). `transparent_voxel.frag` had opened with an unconditional `discard`
  since `7a36910f`; the validation error it was blamed on fires identically with the pass disabled
  (`GlassTransparency.md` §10). Changes: `voxel.frag` discards transparent faces (bit 1) so they are drawn by OIT only;
  the OIT shader samples through the class-aware atlas (`voxel_world.glsl`, shared — it had been
  sampling the placeholder for every 1024-class material), draws each face once (6 indices, not 36 —
  every surface had been composited twice under `cullMode NONE`), and draws damage cracks as frosted
  lines seeded from the exact world position; `shadow.vert` collapses transparent faces (R10).
  Measured (curve 0, exposure 1.0): transmission T 0.021 → 0.804 at the calibrated Glass alpha 0.02;
  glass roof shadow R = 1.000; cracked pane +30.8 vs floor 0.24, brighter (frosted); pane tracks its
  own texture (green test texture: green excess 89.9 vs backdrop 4.8). **Open, not explained:** T fits
  ~0.86·(1−a)^3.4 rather than the (1−a)^2 a two-surface pane predicts — ~14% of the backdrop's
  change is lost independent of alpha, and it is not the probe field (GI off: 0.818) nor a shadow
  (R = 1.000).

- 2026-09-22 — **FIXED: a light no longer excludes the wall it is mounted on (G-157).**
  `phxLightVisibility` stops its shadow ray short by the length of the contiguous SOLID RUN
  around the light, so an emissive voxel does not shadow itself. A sconce mounted flush on a
  wall shares ONE solid run with that wall, so the exclusion swallowed the wall and the light
  reached straight through it — reproduced at every thickness from 1 micro to a 3-cube stone
  keep wall, with the one-cell-off control correctly blocked at all of them. The fix is the
  quantity the G-158 merge made available: each light now knows the half-extent of its own
  emitting body (the bounding-sphere radius of the voxels it was merged from), and the outward
  walk is bounded by it — `runCells = clamp(ceil(extent * activeDensity), 1, 32)` in both `occupancy.glsl`
  and its CPU mirror. A one-microcube flame reports 0.096 u and may exclude ONE micro cell, so a
  wall one cell behind it is still tested; a full glow cube reports 0.866 u and excludes exactly
  itself. The walk still ends early at air, so a free-standing emitter is unchanged. Carrying the
  extent to the GPU widened `PointLightGPU` from 32 to 48 bytes (`extentAndPad.x`), which had to
  change in `Light.h` and in all seven shaders that declare it — voxel, character, foliage,
  grass, mirror_voxel, transparent_voxel and gi_probe — in lockstep, because a layout mismatch
  reads garbage rather than failing to link. Spot lights use the padding they already had
  (`outerConeAndPadding.y`). Rules R8/R9 untouched. `LightWallMatrixTraced.M4_ALightMountedFlush...`
  is now enabled and is the definition of done.
- 2026-09-22 — **FIXED: one emissive light per fixture, at the emitting voxel (G-158).**
  `ChunkRenderManager::rebuildAllFaces` now accumulates emissive voxels per PARENT CUBE and emits
  a single `EmissiveLight` at the power-weighted centroid of the emitting cells, instead of one
  light per sub-voxel at the cube centre. Brightness is the brightest constituent, not the sum.
  Reach is derived from emitting VOLUME — and the shipped per-resolution constants already
  encoded exactly that rule (cube 1.0, subcube 0.75, microcube 0.5 are linear in log27(volume),
  because 1, 1/27, 1/729 map to 0, -1, -2), so this makes them continuous rather than inventing a
  curve: a single-voxel emitter keeps its shipped reach, a cube packed with glow microcubes
  reaches exactly like a glow cube, a bed of coals lands between. Merging per parent cube keeps
  the result chunk-local and seam-free by construction. **Measured on the shipped exe, same poses,
  same tone curve, machine idle for both runs:** registered lights 143 → 38, distinct positions
  among the 32 uploaded 1 → 32, Static Geometry 266.9 → 80.0 ms looking down (4.0 → 11.4 FPS)
  and 86.2 → 49.3 ms on the street (10.1 → 15.8 FPS), marches per lit pixel 31.3 → 17.1.
  The lit-pixel fraction ROSE at both poses (0.916 → 0.966, 0.434 → 0.725): more of the screen is
  lit for a third of the cost, because the lights that were starved out of the cap now reach their
  rooms. Rules R8/R9 untouched; no shader changed. Red/green `g158_red.txt` → `g158_green.txt`
  (10 tests, 7 red first), L4 `g158_before.json` / `g158_after.json`.
- 2026-09-22 — **ROOT CAUSE FOUND, and it is not the cost of lighting: THE SAME LIGHT IS
  UPLOADED 32 TIMES (G-158).** Runs 7-8 dumped the light buffer instead of reasoning about it.
  All 32 uploaded point lights in the Ravenmere town are at the IDENTICAL position
  (rel (1.500, -0.311, 5.500), r=7.5, i=1.0) — 32 rows, **one distinct position**
  (`docs/evidence/ravenmere/rv_perf8.json`). The emissive walk in
  `ChunkRenderManager::rebuildAllFaces` emits one point light per emissive SUB-VOXEL but
  positions it at the PARENT CUBE (`sc->getPosition()`, `mc->getParentCubePosition()`, beside a
  flaming-voxel push that correctly uses `getWorldPosition()`), so every emissive sub-voxel in a
  cube becomes a co-located duplicate. Across the shipped asset library that is **3518 emitted
  lights from 199 distinct parent cubes (17.7x; worst `forge_bush_glow_green` 1270 from 38 = 33x,
  `oven_bread` 64 from 4, `forge_hearth`/`chandelier` 8 from 1)**. Independently confirmed by the
  shader: with one distinct light a pixel's light count can only be 0 or 32, and probe 19 reports
  max exactly 32.00 at both poses with means 21.30 (66.6% of lit pixels) and 11.03 (34.5%).
  THREE consequences, only the first of which was visible as "perf": ~31 of the 32 marches per
  pixel are exact duplicates, so the 236 ms light bill is ~97% redundant work; the 32-slot budget
  is entirely consumed by ONE fixture, so every other light in the town is starved out and does
  not light anything; and 32 copies SUM, so that fixture is ~32x over-bright — which is also
  what makes the G-157 wall leak so conspicuous. **This supersedes run 6's stated fix direction**
  ("per-tile/per-cluster light culling"): clustering cannot help lights that share one position
  and therefore one tile. It also invalidates run 7's contribution-gate survivor counts, which
  measured duplicates and must be re-taken after dedup. No lighting behaviour changed in this
  commit; rules R8/R9 untouched.
- 2026-09-22 — **TWO DEFECTS IN ONE FUNCTION: `phxLightVisibility` is 90% of the frame AND
  leaks through walls (G-18 + G-157).** Drilling into the light loops: the MARCH alone is 237.5
  of 263.6 ms, and a probe that counts marches shows **31.3 of the 32-light cap running at 91.6%
  of screen pixels** — roughly 59 million marches a frame. Each march is cheap (~4–9 ns); there
  are simply far too many, because the radius and facing gates cull almost nothing once 32
  lights are uploaded near the camera. Separately, the run-length exclusion that stops an
  emissive voxel shadowing itself swallows any wall the emitter touches, so a sconce mounted
  flush on a wall lights the far side — reproduced at EVERY thickness from 1 micro to a 3-cube
  stone keep wall (`LightWallMatrixTraced.DISABLED_M4_...`), with the one-cell-off control
  correctly blocked at all of them. These are the same code, so the approach is what needs
  revisiting: patching the exclusion would entrench a 237 ms algorithm. Rules R8/R9 are
  untouched; no lighting behaviour changed in this commit.
- 2026-09-22 — **MEASURED: the forward point/spot light loops are 79-91% of the frame
  (Ravenmere G-18/G-52).** `voxel.frag` gained shader-cost bisect probes on `debugShadowMode`
  11-16 - each returns early with a flat or partial colour, adding no lighting behaviour and
  costing nothing at mode 0. Shipped Release, Ravenmere town, RTX 1000 Ada. Static Geometry
  at the worst pose is 260.7 ms and breaks down as: rasterise 0.04, textureGrad x2 0.21,
  shadow PCSS 0.55, ambient probe 23.49, sun+moon PBR 0.07, **point/spot lights 236.27
  (90.6%)**, fog/tonemap 0.04. On the street: 84.6 ms total, point/spot 66.63 (78.8%),
  ambient 17.52 (20.7%). The cause is `phxLightVisibility` - an occupancy ray march run PER
  LIGHT PER FRAGMENT, up to 32 point + 16 spot - and this town registers 143 emissive voxel
  lights. Two consequences for this document's assumptions: the shadow pass is a FLAT 1.6 ms
  at every pose and PCSS is 0.2-1.0% of the fragment cost, so "shadows are the cost" is dead;
  and the ambient probe field, while second, is under a quarter of the bill. No fix yet - the
  point of the exercise was to stop guessing. Rig: `tools/perf_town_profile.py`, evidence
  `docs/evidence/ravenmere/rv_perf*.json`.
- 2026-09-20 — **Grass gets an up-facing ambient fast path (`phxAmbientUp`, Ravenmere G-146).**
  `grass.vert` ran the general `phxAmbient` per blade vertex, 24 per blade, costing +20 to +22 ms
  per frame in the town at every pose, including one with almost no grass on screen. The fast path
  drops the zero-weighted X and Z lobes (exact) and the per-neighbour visibility trace (the one
  approximation): grass ambient falls to about 1 ms and the frame drops 18 to 21 ms. Gated on
  outdoor pixels (≤2 %), the indoor-grass band (0.1 %) and the five ambient invariants (green).
  Measured with `tools/ambient_cost.py` against the engine's own per-pass GPU timings.
- 2026-09-19 (later) — **World-stable probe addressing (Ravenmere G-143).** Slots are addressed by wrapped world lattice coordinate with a per-slot tag, so camera motion no longer shifts the field under surfaces; `phxWrapSlot` uses floor division after GLSL `%` on negative operands produced wrong slots (walls darker and jittery, a micro-roofed room leaking, all cured by the floor form alone). Lab door-room wall after camera trips: +33 % / −56 % → within noise; ambient check still green.
- 2026-09-19 — **The probe field is THE ambient source; the per-fragment sky trace is deleted (Ravenmere G-141).** Lab: `tools/ambient_model_check.py` RED on the trace (A1 0.37) → GREEN on the field (A1 1.00, A2 0.067, A3 0.99, A4 2.06). Cost table in §7. Also: `phxSegmentBlocked` two-level traversal (+ CPU mirror `packedPoolSegmentBlocked`, `OccupancyTraversalTest`) for every short visibility test; **`gi_probe.comp` gained the `build_shaders.bat` rule it never had (stale .spv since 2026-09-03).** `gi_field.glsl` (new, shared): ambient-cube probes (6 cosine lobes, `GiProbeField::kLobes`), `phxAmbient` / `phxSkyAccessOf`; `gi_probe.comp` deposits its 18 traced directions into the lobes; voxel/transparent_voxel/character/foliage/grass(.vert) call `phxAmbient`; the probe pass bounces off the field (multi-bounce by iteration) with a sun-visibility DDA, rotates its ray set per refresh and blends temporally (finds 1-wide doorways), and receivers keep only probes visible from the surface (no leak through walls); `phxSkyGate` deleted from `lighting.glsl`, `phxSkyVisibility` deleted from `occupancy.glsl`; `gi_probe.comp` gets the `build_shaders.bat` rule it never had (its `.spv` had been stale since 2026-09-03); `grass_shadow.vert` no longer traces (dead work); bindings 11–13 visible to vertex stages; `m_giEnabled` default ON (`/api/debug/gi` = kill switch). Rules R8 (micro-resolution occlusion) and R9 (no receiver traces) added and enforced by the doc check. New rig `tools/ambient_model_check.py` (lab rooms + exterior wall pair 13 u apart + a room sealed by a 1-micro roof, measured with the tone map off at noon). Numbers in the ledger row and in `docs/evidence/ambient_{red_trace,green_probes}.json`.
- 2026-09-25 — **L3a: point/spot light visibility walks two-level (fixes a second `VK_ERROR_DEVICE_LOST`, in a lit city; `docs/PerfProgram2026-09.md` §16.11).** No lighting math changes. `phxLightVisibility` keeps its start offset, measured emitter run and target, and replaces `phxDdaHitsSolid(start, target, 512)` with `phxSegmentBlocked(start, target)` (cube cells; micro only inside mixed cubes; proven equal to the micro march on random segments). In the generated C-25 city (147 lights) the device was lost ~10-15 s after launch with light tracing on (2/2) and never with it off (0/2): up to 32 lights x ~300 micro cells per fragment, and while occupancy is still filling every march runs to full length. The CPU reference `packedPoolLightVisibility` stays the micro march that the lighting tests assert against; its new twin `packedPoolLightVisibleTwoLevel` mirrors the shader and `OccupancyTraversalTest.LightVisibilityTwoLevelEqualsTheMicroMarch` pins them equal on 20,000 random surface/light pairs (lights in solid included). Recompiled: voxel, foliage, grass.frag, character, transparent_voxel.
- 2026-09-25 — **occupancy: one directory/pool copy per frame in flight + a hardened lookup (fixes a GPU hang, `VK_ERROR_DEVICE_LOST`, in streaming worlds; `docs/PerfProgram2026-09.md` §16.9).** No lighting math changes. `VoxelLightOccupancyGpu` rewrote its ONE shared, persistently mapped directory+pool from `updateLightOccupancy()`, which runs BEFORE `drawFrame`'s fence wait, while another in-flight frame (MAX_FRAMES_IN_FLIGHT = 2) could still be reading it. In a streaming Perlin world with dense sub-voxel flora (CityBench) a torn read gave `phxOccupancySolid` a garbage mixed-cube count, its binary search (`(lo + hi) >> 1`) overflowed and never converged, and the device was lost ~30 s after every launch (5/5). Bisected live: lost with the pre-change probe shader too (not GI-2); not lost with GI off, nor with foliage off (foliage fragments query the leaf microcubes' mixed cubes through `phxAmbient`); not lost with a `vkDeviceWaitIdle` before the copy (diagnostic only). Fix: `flushIfDirty` repacks on the CPU only; `uploadToSlot(currentFrame)` copies the latest pack into that slot's buffers right AFTER its fence; each frame slot's descriptor set binds its own copy (bindings 11/12). The box uniform is the latest pack's, which the slot holds before recording. Hardening, exact on valid data (in both `phxOccupancySolid` and `packedPoolSolidAt`): mixed count clamped to 32^3, overflow-free midpoint, and the index list + micro blocks bounds-checked against the pool. Recompiled: voxel, foliage, grass.frag, character, transparent_voxel, gi_probe. Cost: a second 64 MB host-visible pool. Tests: `VoxelLightOccupancyTest.CorruptMixedCountIsAnsweredNotSolidNeverReadPastThePool`, `EveryPackIsOwedToEveryFrameSlot`.
- 2026-09-25 — **probe pass: GI-2 probe trace and GI-1 buried-probe skip, both default ON (`docs/PerfProgram2026-09.md` §15).** No lighting math changes. `occupancy.glsl`: `phxDdaTrace`'s body becomes `phxDdaTraceFrom` (the start cell's entry axis is `inout`: in = seed, out on a miss = the axis that entered the untested end cell; `phxDdaTrace` passes 1, identical behaviour); new `phxDdaTraceTwoLevelFrom` (cube walk like `phxSegmentBlocked`, micro only inside mixed cubes, reporting hit cell + normal) and `phxDdaTraceProbe` = the micro march over the first `PHX_PROBE_EXACT_REACH` (1 u), then the cube walk. The first unit is micro on purpose: probe rays start ON cube corners, where a bare cube walk resolves the zero-length steps differently (49 of 41,850 probe-shaped rays); the hybrid differs on 1 (a float tie, hit/miss identical). CPU mirrors `packedPoolTraceMicro` / `packedPoolTraceTwoLevel` / `packedPoolTraceProbe`, pinned by `OccupancyTraversalTest`. `gi_probe.comp`: bit 1 of the option word (`sunColor.w`, `GiProbeField::optionBits`) selects the probe trace; bit 0 makes a buried probe write validity 0 + its lattice tag and skip its 18 traces (every reader gates on validity before colour). `POST /api/debug/gi_probe` flips both live. Only `gi_probe.comp.spv` changed among the 83 binaries. Measured (4090, S-1 tavern): probe pass 3.9 → 2.1 ms against HEAD across processes, of which ~0.77 ms is the trace (in-process A/B) and the rest came with the rewritten shader (cause unverified, codegen-sensitive). Lighting Lab GREEN with the options on and off; A1-A3 identical to 3 decimals; A4 is too noisy to resolve this (§15).
- 2026-09-27 — **P-DP depth prepass default ON** (`RenderCoordinator::s_depthPrepass`, pinned by `RenderDefaultsTest.DepthPrepassDefault`). No shader or lighting change. Re-verified at the 104-building C-100 city (PerfProgram §16.13): −7..−8 ms GPU at eye level, 0..+2 ms from above; frozen pixel gates (no-pause freeze, camera pose read back) show 1 changed pixel at street and 3 at the overview, noon and night, rooftop identical at night; user approved after a live on/off look.
- 2026-09-25 — **static depth prepass (P-DP, `docs/PerfProgram2026-09.md`), default OFF.** No lighting math changes. `voxel.frag`'s fragment-existence logic (transparent/mirror flag skips, the alpha-0.1 cutout, the varied-tiling sample coordinates and the albedo sample) moves to the new include `voxel_surface.glsl`, shared with the new depth-only `voxel_depth.frag`; `hash21` moves with it. With the prepass on, static geometry is drawn depth-only first, then shaded with depth writes OFF and an or-equal test. Measured (4090, tavern interior): Static Geometry fragment invocations per covered pixel ×2.53 → ×1.05. Pixel gates: identical in albedo mode (mode 12, paused) at the tavern poses, and on a Glass + Mirror + wall rig from 6 orbit angles (control and test both 0 px over 8/255).
- 2026-09-22 — **damage cracks (P4, `shaders/crack.glsl`, new include).** `voxel.frag` gains a progressive fracture field on damaged static chunk faces: a Voronoi edge-distance network seeded from ABSOLUTE WORLD POSITION (never `texCoord`/`sizeU`/`sizeV`, which are tied to the greedy-merge rectangle and therefore terminate at chunk borders — `docs/VoxelDamageVisualization.md` §4). It is a pre-lighting surface modifier — albedo ×0.18 and roughness → 1.0 inside crack pixels, plus a small whole-face wear term — and consumes no lighting input, so the shared model is unchanged. Replaces the previous flat `mix(1.0, 0.55, dmg)` whole-face darkening, which read as grime rather than fracture. Gated on `dmg > 0` as a COST bound (pristine is ~100% of voxels), never as a quality tier. Measured at 16 units on the damage-ladder rig: stage steps 5.69 / 3.78 / 3.83 luminance against a within-stage noise floor of 2.91.
- 2026-09-17 — glass (`transparent_voxel.frag`) and characters (`character.frag`) trace sky visibility per fragment like the ground; the constant-1.0 glass sky and the one-value-per-body character bake are retired as lighting inputs. Lighting Lab A/B (editor on StructGenTest, `docs/evidence/lab_skysrc_{before,after}_*.png`): a character standing in the door room's doorway — torso seen from INSIDE the dark room mean luminance 0.208 → 0.001, from outside 0.192 → 0.084 (its outward face keeps its p90 0.28). The glass pane seen from inside the sealed window room read 0.008 both before and after — the change did not measurably alter that pose (see §8).
- 2026-09-17 — foliage translucency (transmitted sun) also goes through `phxSunGate`; caught by the new R1 check on its first run.
- 2026-09-17 — `phxSunGate`: direct sun is the shadow map's answer inside its coverage; the sky gate only outside it. Applied in voxel/grass/foliage/character/transparent_voxel (Ravenmere G-135). Doc rewritten to the current state; §0 matrix and rules added; check script added.
- 2026-09-02 — M5 one-bounce probe field working, default OFF (`/api/debug/gi`).
- 2026-09-01 — U7 stage 2: block light deleted from the engine; vegetation sky transport retired (grass/foliage trace their own sky).
- 2026-08-30 — M2 point/spot visibility trace on every consumer; M3-REDESIGN per-cell traced bake for non-chunk receivers.
- 2026-09-23 — `occupancy.glsl` mixed-cube binary search GUARDED (count clamped to 32768, overflow-free midpoint): the directory/pool are one host-mapped copy repacked before the frame fence, and a torn read handed the loop a garbage count → infinite loop → VK_ERROR_DEVICE_LOST (Ravenmere G-177 surround, and G-127 before it). `RenderCoordinator::updateLightOccupancy` now drains the GPU before a pending repack; the proper fix (per-frame-in-flight directory/pool) is open on the G-177 row. No lighting-model change.
- 2026-08-15 — single tone map moved to `post_process.frag` (grade pass).
- 2026-08-06 — near shadow cascade (40 u) shipped; receivers min-compose.
- 2026-12-12 — **Receiver visibility cost isolated and exact same-chunk address cache retained.** RiverFallOn mode 14/16 proves the
  up-to-eight receiver-to-probe marches cost 4.857 ms of VoxFound Preview and 5.843 ms of GPU Frame; GI refresh is unchanged. The
  retained `phxSegmentBlocked` fast path resolves one occupancy directory/pool base when both endpoints lie in the same convex 32 u
  chunk and decodes all crossed cubes from it; cross-chunk traversal and every blocked/unblocked answer are unchanged. River mode 14:
  VoxFound 5.040 -> 3.884 ms, GPU Frame 16.559 -> 15.302 ms. `OccupancyTraversal.*` remains green on random rays, one-micro walls
  and light pairs. A top-face no-visibility path is diagnostic mode 20 only because it changes pixels and the door-room measurement;
  a mixed-mask specialization hung the fine-voxel lab and was removed. Applying the cache to the longer probe-ray cube walk regressed
  GI 3.898 -> 4.155 ms and was also removed. WaterCore §62.14 owns the full A/B record.
- **2026-12-25 — temporal resolve, first increment (LookQualityPlan P2a), default OFF.** New pass `taa.frag` ahead of bloom
  and the composite; projection jitter in `RenderCoordinator`; `post_process.frag` skips its OIT composite when the resolve
  did it (`GradePush.oitDone`). No lighting term changes; with `taa.enabled` off the frame is the frame as before (the pass
  is not drawn, the projection is not offset). Numbers in §6 and `docs/evidence/look/p2/README.md`.
- **2026-12-25 — scene-image alpha carries the temporal resolve's mover mask.** `voxel.frag` and `character.frag` write
  alpha 1 for a still surface and 0.15 for a mover (flag bit 30 from the debris, kinematic and body vertex shaders). No
  colour or lighting term changes; alpha of the scene image was unread before. Look Lab mask view: door, item prop and
  figure marked (6.7% of the view), everything else 0.
- **2026-12-25 — marked movers count as moving in the temporal resolve.** `taa.frag` only: a mover pixel's
  accumulated-motion value is 1, so the ground it uncovers is clamped for the next ten frames. Removes the
  trail behind a running figure (Look Lab stress rig, 10 stills a configuration: 73 -> 0-2 trail pixels; noise
  floor with the resolve off 11-12). Still surfaces are untouched (mover = 0 there).
- **2026-12-25 — temporal resolve resamples the current colour with Catmull-Rom.** `taa.frag` only. The reference's
  bilinear fetch left stills 9-11% softer than the supersampled image; this leaves them 0-3% softer, for about
  0.2 ms. `taaDebug` 2 restores the bilinear fetch for comparison; new debug switch `taaPinSample`.
- **2026-12-26 — kinematic objects at rest are no longer marked as movers.** `kinematic_voxel.vert` gets a third
  push-constant vector (`motion`, 96 bytes in all); bit 30 is set only while the object's transform is changing.
  Look Lab `movers` pose: mask share 9.6% -> 3.3% with the door closed, 4.4% mid-swing; on the door and sword,
  two stills of the same view differed by 1.52 steps before and 0.38 after, and RMS difference from the
  supersampled image went 4.40 -> 3.61 (resolve off: 3.74).
- **2026-12-26 — debris at rest is no longer marked as a mover.** `particle_expand.comp` (render-side face
  expansion only; no solver shader touched) and `dynamic_voxel.vert`; `DynamicSubcubeInstanceData` gains an
  eighth vertex attribute over the existing `reserved1` field. Twelve pieces dropped on the Look Lab: marked
  while falling, unmarked by 3 s after landing and still unmarked at 20 s.
- **2026-12-26 — mover velocity pass: opaque characters are reprojected by their own motion (LookQualityPlan P2b).**
  New shaders `mover_velocity.vert/.frag`, new pass and image in `PostProcessorTaa.cpp`, `taa.frag` binding 6.
  Look Lab: the idle figure's mask goes from the whole silhouette to a one-pixel outline; a figure running at
  4 m/s leaves 1-3 trail pixels (resolve off: 10-13) and loses the speckle it had on the mover mark. The whole
  resolve, this pass included, costs +0.49 to +0.53 ms a frame on the laptop (8 pairs, two poses).
- **2026-12-26 — screen-effects host + contact occlusion (LookQualityPlan P3a).** Set 0 gains bindings 14-17
  (ScreenFx block, contact image, reflection image, cover map); `PostProcessorScreenFx.cpp` hosts the passes;
  `contact_ao.frag` + `screenfx.glsl` + `frame_ubo.glsl`; `phxAmbient` multiplies ambient by the contact share
  in `voxel.frag` and `character.frag`. Default off. Smoke-checked on the Look Lab only.
- 2026-12-26 — P3c soft local-light shadows (`lights.soft_shadows`, default off): jittered emitter target in `voxel.frag`'s point and spot loops, 2 rays + 2 in penumbrae. Smoke check Look Lab night `lamp_bay2`: 89% of pixels change, log clean.
- 2026-12-26 — P4 fog (`fog.*`, `shafts.enabled`, `shafts.local_glow`, default off): `fog_composite.frag` + `fog_shafts.frag`; all screen-effect passes now run in the early stage (a late depth read was garbage). `phxFxRand2` is now a scrambling hash. Smoke check Look Lab 14:00 `bay_holed`, `posts_oblique`, `overview`: shaft through the roof hole visible, distant trees hazed, log clean.
- 2026-12-26 — P5 reflections (`reflect.*`, default off): `reflection_trace.frag`, `phxReflect` in `voxel.frag`. Smoke check Look Lab 14:00 `materials`: the Metal and Glass blocks take the sky and their surroundings; matte blocks unchanged (5-10% of pixels change), log clean.
- 2026-12-26 — P6 ambient far cascade + edit refresh (`ambient.far_cascade`, `ambient.edit_refresh`, default off): second probe grid in the same buffer, `phxAmbientBeyondNear`, boost dispatches. Smoke check Look Lab 14:00 from 53 u: the gaps between far posts darken (they read open sky before); near poses change ~15% of pixels slightly; log clean. The edit refresh was not exercised by an edit; `ambient_model_check.py` not run.
- 2026-12-26 P7 weather (cover map, wet/puddle/snow surfaces, rain), default off; P5 sky reflection scaled by sky access; P2: fracture bodies asleep in the solver are no longer marked as movers, translucent characters lower history trust by their opacity.
- 2026-12-26 P3b tiled light lists (CPU-binned 64 x 36 screen tiles, voxel.frag only), default off. P6 edit refresh exercised by an edit; `ambient_model_check` run with the far cascade off and on (A1, A2, A4 pass both ways; A3 cannot be judged, its micro-roof rig does not build on the 1/8 m world). `tools/lighting_lab.py` honours `PHYXEL_API_URL`.
- 2026-12-26 — Weather system: fog density and the wet/snow/rain amounts come from `Core::WeatherSystem` once set (presets, transitions, ground state integrated from the sky); overcast dims the key light; wind follows the weather; `weather_rain.frag` gains falling snow, wind lean and a steep-view fade. Default: no weather, nothing drawn.
- 2026-12-26 — Tier defaults ON (LookQualityPlan 7a cost table); volumetric clouds (P8); overcast sky deck, grey haze and precipitation haze; fog on water and glass (`phxFogForward`); 64 extra point lights behind the tile lists and dim-light sampling; 36-direction ambient; reactive alpha on grass and leaf cards; rain streaks straight under wind (space shear, 8 shells); `reflect.roughness_max` 0.4 -> 0.6 (our materials are authored rougher than the reference's); `fog.density` stand-in 0.03 -> 0.01. Smoke check on the Look Lab (stills looked at, engine log 0 errors); cost of the new parts in LookQualityPlan 7a.
- 2026-12-30 — **Multiply decals** (feedback EndarSpire2 2026-12-27/29). `decal_multiply.frag` computes no lighting: it outputs the multiplier mix(1, texture x tint, texture alpha x opacity) and the pipeline blends dst x src, so the decal scales the receiver's LIT colour (= its albedo under any light) after all opaque geometry of the scene pass, before the OIT pass. It is not a receiver (§0 matrix unchanged); multiply decals cast no shadow. `KinematicVoxelPipeline::renderMultiply`, core/Decals.h `"blend"` / `"opacity"`.
- 2026-12-27 — Sharpening after the temporal resolve (`taa.sharpen`, `taa.sharpen_moving`); the tone-map pass gains binding 5 (the scene target, for its reactive alpha).
- 2026-12-27 — Tiled lights are moonshot only (3.9 ms in the town's interior stair, more than they save); `lights.extra_max` sets how many lamps past 32 they may use.
- 2026-12-27 — The far ambient cascade is moonshot only (tier 30 was 6.65 ms at the Lab overview against a 5 ms share); rain streaks fade in from 1.5 to 5 m.
- 2026-12-27 — Motion blur and depth of field in the tone-map pass (default off); binding 2 of that pass is now the scene depth; storm cloud cover reaches 100% from overcast 0.8.
- 2026-12-26 — **See-through kinematic faces + `emissiveBrightness`** (feedback EndarSpire2 2026-12-25, energy blades). No
  change to the lighting model. Kinematic objects (held items, doors, props) now carry a material's alpha (face word bits
  28-31, 1/16 steps): `voxel.frag` discards those faces (flags & 2, as static glass) and `transparent_voxel.frag` draws them in
  the OIT pass through a kinematic OIT pipeline. `transparent_voxel.frag` now multiplies the per-voxel tint (`vTint`, location
  8 -- tinted glass drew untinted) and draws an EMISSIVE see-through face self-lit (albedo x emissiveMultiplier, no sun or
  ambient), like `voxel.frag`'s emissive path. Both emissive paths scale by the material's `emissiveBrightness` (AtlasUV
  props[1].z, default 1 = unchanged). BladeLab: a white `glow` core in a red shell (alpha 0.32, brightness 0.05) shows the core
  (250,249,248) inside a red rim (172,98,76); the opaque-shell control is solid red (201,93,76). Look not yet signed off.

<!-- lighting-model-fingerprint: 1f1e115ccf1797f2 -->

## Related

- [`NearShadowCascade.md`](NearShadowCascade.md) — the canonical cascade record.
- [`WorldRenderV2Plan.md`](WorldRenderV2Plan.md) — §3.3 and §7c designed much of the atmosphere work.
- [`EngineAdvancesResearch.md`](EngineAdvancesResearch.md) §4 — radiance cascades, the GI option.
- [`VoxelRenderPipelines.md`](VoxelRenderPipelines.md) — the three voxel vertex shaders and
  `InstanceData`, which carries the baked light words.
