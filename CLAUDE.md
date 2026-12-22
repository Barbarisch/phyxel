# CLAUDE.md — Phyxel Voxel Game Engine

> **New session? Read [`docs/AgentContext.md`](docs/AgentContext.md) first.** It holds the
> portable, hard-won working context (operational gotchas, engine ground truth, current
> workstreams + roadmap, user preferences) — the substitute for per-machine agent memory
> when picking up on a different computer.

## 🎯 Current focus — Structure Generation v2 (as of 2026-06-28)

**What we're doing:** building the **structure generator** — the engine procedurally generates
*grounded, validated* buildings & settlements (the engine builds them, not Claude hand-placing voxels).
All on `main` now. Pipeline: `StructureBrief → BuildingProgram → autofillRoomLayout → StructureRealizer
→ place`. Build at runtime via `POST /api/structure/build {"schema":"v2",...}`.

**2026-10-14 — WORLDFORGE v2 is the plan of record: [`docs/WorldForgeV2Plan.md`](docs/WorldForgeV2Plan.md)** (owner-signed; M0 in progress on `feat/worldforge-v2`: blocking walkability gate, lot dressing after buildings, water unbuildable, no placement into un-generated terrain, era reaches buildings, derived canopy margins and biome/program materials, loud raster cap, BlockSmith removed). Read it before touching WorldForge/CityForge/terrain generation.

**2026-08-16 — WORLDFORGE (world-scale layer) M0–M2 built + Release-L4-verified
([`docs/WorldForge.md`](docs/WorldForge.md)):** the engine now PLANS a region (settlement siting
scored on hydrology/relief/biome with derived per-site seeds + inter-settlement roads baked as a
generation-time `ColumnSample.roadClass` field — pure function of world position, flora-gated,
seam-free) and REALIZES it (`worldforge_build` async job: streaming-focus residency → per-site
`SettlementBuildService` → persisted `worldforge_ledger`). Live proof: 3/3 sites built (town + 2
villages, refusals/lot-failures surfaced honestly), idempotent re-run, plan hash stable across
restarts/DB-regen/build-configs. API `/api/worldforge/{plan,apply,status,map,build,focus}` + MCP
tools; recipe-seed authority fixed (the DB now owns the seed). ⚠️ Verify worldforge builds on
RELEASE (Debug streams ~7 chunks/min in forest — looks like the pump-death bug, is crawl);
⚠️ never teleport the player into unstreamed terrain — use `worldforge_focus`. V1 punts (bridges,
road grading, street fusion, live apply, far-road LOD, residents-at-remote-sites) logged in
`docs/StructurePipelineGaps.md` 2026-08-16. **M3 stress COMPLETE 2026-08-17**: 8-site world
built live 8/8 (idempotent), Mountains world degrades honestly, delete-DB road identity
cell-exact, road walkability measured (post-grading re-measure 2026-10-14: 0.069% canonical / 0.46% mountains unclimbable steps, `docs/evidence/worldforge_v2/f7_baseline.json`; the pre-grading M3 figures were 0% / 0.69%). All WorldForge work on `main`, uncommitted.

**Recently shipped (grounded + red-before-green + auditor-verified):** first functional typology — the
`tavern` (taproom/kitchen/service, L3-navigable); **generative multi-story** (inn upstairs guest
chambers + auto-generated stair); **inn asset depth** (grounded bar/stools/back-bar/lighting via
`tools/regen_furniture.py` — the back bar ships EMPTY shelves since 2026-08-07; structure gen stocks
them with ITEM PROPS); silent-furniture-drop fix; all 16 furniture conformant; build-freeze perf fix
(place 13.8s→0.9s). **2026-08-07 — ITEMS EVERYWHERE:** generated interiors are dressed with pickable
fine-voxel item props (tableware on every table/bar/shelf at surface-exact heights from the ACTUAL
placed fixture pose, area-scaled furnishing density, `as:"item"` rug realization, cursor-ray item
clicks) and builds NEVER generate through trees (vegetation gate; `keep_vegetation` refuses instead)
— see the "ITEMS EVERYWHERE" entry in [`docs/archive/AgentContext-workstreams-2026.md`](docs/archive/AgentContext-workstreams-2026.md) for the full ledger +
session TODOs. ⚠️ Direct `schema:"v2"` `/api/structure/build` calls need explicit `"typology"` and
`"footprint":[w,d]` as an ARRAY, or you silently get a hall_house.

**Render density — MEASURED CLOSED 2026-08-17 (ContinuousLodPlan M4 run; was the #1 known
issue).** Fine greedy merging (default ON since 2026-07-07) is now proven at the real operating
point, not just the synthetic flat-grid proxy: a **Perlin-hills 4-settlement / 25-building scene
(engine-generated, seed 7)** measures merge ON **269,618 faces / 135–145 FPS** vs merge OFF
**1,764,780 faces / 27.5 FPS** on Release — 6.5× faces, ~5× FPS, n=15 per point, 135/135 samples
pose-verified (the raw `.jsonl` responses were never tracked; the numbers live in ContinuousLodPlan §7b). The single furnished
tavern: 13,767 faces / ~460–497 FPS merged (137,836 / 246 un-merged). **The historical 3.4M-face /
24–26 ms-shadow operating point is unreachable on today's code** (Phase-1 hidden-face culling is
unconditional) — and the un-merged shadow pass REPRODUCED the old wall at constant draws
(5.2 ms → 25.6 ms at 466 draws), confirming shadow cost tracks **instance volume, not draw
count**, and that fine merge is what retired it. Full result + honest caveats:
[`docs/ContinuousLodPlan.md`](docs/ContinuousLodPlan.md) §7b M4 RESULT. Remaining open visual
defects unchanged (T-junction cracks, sub-pixel speckle below).

**SHADOW STORY RESOLVED (2026-08-06, supersedes the 24–26 ms narrative):** the engine now runs
**three shadow cascades** — near 40 u (blade-resolving), mid 420 u, far 1600 u (the LOD band
casts+receives, on a cadence with coarsest-level casters) — see
[`docs/NearShadowCascade.md`](docs/NearShadowCascade.md). Measured on the dense-forest world
(Release, settled): shadow pass ~5 ms typical / ≤7.4 ms on far-recording frames. **The
"per-draw overhead" theory is DEAD**: draw batching (GPU-driven multidraw, default ON) shows
no measurable win at any operating point — the honest cost is VEGETATION CASTER VOLUME
(foliage cards ~5–6 ms at dense poses; that is the next shadow-perf lever). **M5 settled
empirically**: the 6-index quad breaks the shadow pass (4.785% px vs 0.022% control) because
face quads are camera-convention wound and only the 36-index both-windings draw survives
BACK_BIT relative to the LIGHT — 36 stays required.
⚠️ **Shadow cull-mode (settled 2026-08-05):** the main chunk shadow pipeline **back-culls**
(`VK_CULL_MODE_BACK_BIT`, `ShadowMap.cpp` `createPipeline`); the `CULL_NONE` block belongs to
`buildDepthOnlyPipelineState` (character/kinematic/dynamic only). The stale front-cull comments in
code were corrected 2026-08-05. Still open: the ~1.1% pixel break D1 measured when applying the
6-index quad to all passes has an unknown cause — the shadow pass stays 36-index until M5
re-derives it empirically; do not guess a fourth time.
**LIGHTING / SHADOWS — [`docs/LightingPipeline.md`](docs/LightingPipeline.md) is the CURRENT-STATE
reference and must be updated in the same commit as any change to `lighting.glsl`, `occupancy.glsl`,
`gi_field.glsl`, `gi_probe.comp`, a receiving shader, the cascade fit or the occupancy upload** (§0
receiver matrix + rules, §9 change log, then `python tools/lighting_doc_check.py --update`;
`build_and_test.ps1` runs `--check`). Read §0 BEFORE touching lighting. The model, in one line: direct
sun = the shadow map wherever it covers the fragment; ambient = the probe field (`phxAmbient` in
`gi_field.glsl`, ambient-cube probes traced through the MICRO-resolution occupancy, default ON); no
receiver traces its own sky (the per-fragment 5-ray trace produced both G-135 "low poly shadows" and
the G-141 black wall and is deleted — rule R9, enforced); occlusion never depends on voxel size (rule
R8). Two traps that each cost a day: (1) every screenshot passes through exposure ×8 + AgX, debug
views included — read a debug view only with `POST /api/debug/tonemap {"curve":0}` and one grey
quantity per capture; (2) `gi_probe.comp` had no rule in `build_shaders.bat` for two weeks, so its
`.spv` was stale — `tools/shader_manifest.py --check` must list every shader; (3) GLSL `%` is
undefined for negative operands and gave wrong probe slots on this driver — wrap with floor
division (`phxWrapSlot`). An ambient change runs
`python tools/ambient_model_check.py --check <tag>` (Lighting Lab, red-before-green numbers). A visual
claim needs the defect IN FRAME in before and after captures at the same stated pose.

**LOD/distance tiers: [`docs/LodTierLedger.md`](docs/LodTierLedger.md) is the maintained inventory
of all 8 distance-tiered render systems** (levels, thresholds, transitions, invalidation paths +
the standing rules for touching any tier). Update it with every tier change.
Open visual defects: T-junction cracks at greedy-merge borders, character/grass sub-pixel speckle
(`docs/RenderOptimization.md:489,513`).

**Full state + next steps:** [`docs/AgentContext.md`](docs/AgentContext.md) (workstream table) →
[`docs/structure-generation/README.md`](docs/structure-generation/README.md) (canonical entry) →
`ValidationLedger.md` + generated `DimensionReference.md`. **Discipline (enforced):** ground every
dimension (grounding-auditor); red-before-green + solution-auditor on every "works/fixed" claim
(Stop-hook gate); "reachable" must mean physically walkable.

> **HARD RULE — provenance / no substitution (enforced by the Stop-hook):** When asked to *use the
> engine* to generate something (a town, structure, terrain…), the deliverable is the **engine's
> generator producing it** (e.g. `POST /api/settlement/build` for a town). If the generator errors or
> looks wrong, **say so and fix the generator** — NEVER hand-assemble a lookalike (individual
> `build_structure` calls, hand-placed voxels) and present it as the engine's output. **State exactly
> what produced every artifact** (which generator/route, or "hand-placed") — no burying it. A
> screenshot is never evidence on its own; cite the command run + its raw result. Presenting hand-work
> as generator output is a fabrication, same as a fake test pass.

> **HARD RULE — no ImGui for in-game UI:** every screen, panel, HUD element, menu or prompt a player sees (editor
> game view or standalone) is built on the custom-Vulkan `UISystem` (data-driven `resources/ui/*.json` modules +
> `HudDataContext` providers, [`docs/HudSystem.md`](docs/HudSystem.md)). ImGui is for editor tool panels and
> strippable debug overlays ONLY. A legacy ImGui `UI::render*Screen` is to be ported, never called from new code.

## 🚦 BEFORE ADDING ANY FEATURE — read [`docs/FeatureDesignKeys.md`](docs/FeatureDesignKeys.md)

Standing gate. These must be answered **in the plan**, not discovered during implementation.

**Design keys.** Voxel-based engine — new features must match the voxel aesthetic. Aiming well above
Minecraft on detail (smaller voxels), lighting, and physics. Voxels are static or dynamic; static
world geometry uses the canonical **1/8 m voxel foundation** and is stored/rendered via **chunks**,
which exist for optimization. Dynamic voxels are physics bodies and must behave physically. Names
such as `Subcube`/`Microcube` that remain in old class, shader or asset-schema identifiers are legacy
compatibility names, not current world-resolution tiers and not a basis for new algorithms.

**Before you continue?**
- Does this fit a **procedural generation pipeline**? If so put it there, and check it does not
  disturb other stages.
- Is it exposed over an **API**? Is that interface robust and thought through?
- Does the plan include **how it will be visually tested**?
- Does the test plan include an appropriately **small, simplified test world**?
- Where does it fit in the **performance tiers** (30 / 60 / 120 fps / above)? **Aesthetic first** - build the moonshot
  look, measure its whole-frame cost, then scale it down into the tiers via knobs it keeps from the start; tiers change cost
  and looks, never outcomes. See [`docs/PerformanceTiers.md`](docs/PerformanceTiers.md).

⚠️ **Chunks must not be visible.** Appearance is a pure function of world position + persistent
world state; per-chunk quantities may only bound **cost**, never looks. `bladesForDistance` is the
model (conservative bound from the chunk's nearest corner). Reaching for cross-chunk lookups to
patch a chunk-local dependency is usually wrong — derive it from world position or from the
generator instead. Pin it with a chunked-vs-whole-region equality test (`VoxFoundStorageLab.RegionChunksEqualTheRegionGeneratedWhole` -- terrain + flora; FloraMarginTest retired
with the Chunk store in D4 --,
`FaunaPlanTest`). Known live violation: grass/foliage are skipped entirely at chunk LOD ≠ 0, which
is why distance-driven chunk LOD stays default-OFF.

⚠️ **Test rigs:** small, inside ONE chunk, one variable, a written-down prediction, and a control.
Verify the world, not the API response (`/api/world/fill` is async and returns no placed count).
State how rig settings differ from shipped defaults. Never trust a test run started before your
edits.

## Auto-Context on Startup

When starting a new conversation in the engine terminal, **proactively check engine state** before the user asks. Call `engine_status` — if the engine is running, gather world context by running `/context` (or manually calling the same MCP tools). This saves the user from having to explain what's loaded. If the engine is not running, skip and wait for instructions.

## Project Overview

Phyxel is a voxel game engine built with C++17 and Vulkan. Physics is an in-house stack — a GPU compute solver (`GpuParticlePhysics`, Vulkan AVBD, primary for large-scale debris/destruction) plus a custom CPU rigid-body world (`VoxelDynamicsWorld`, used for furniture, fragments/props and character grounding; it has no break debris — every broken piece is GPU debris). **Bullet Physics has been removed** entirely (the `external/bullet3` submodule was dropped; the `stb_image`/`stb_truetype` headers it used to provide are now vendored at `external/stb`). It features a 32³ chunk system, animated voxel characters, GPU/CPU voxel physics, embedded Python scripting, and an MCP server for AI agent integration.

## Build & Test Pipeline (REQUIRED)

**Always use MCP tools for the build/test/debug cycle. Never run cmake or PowerShell build commands directly.**

### Build
Use `build_project` MCP tool (not cmake in PowerShell). It runs the build off the MCP event loop
and handles the CMake path correctly. **For long/full builds (especially `reconfigure: true`),
call `build_project` with `background: true`, then poll `build_status`** before `launch_engine` —
this returns immediately instead of tying up one tool call for many minutes. The foreground form
(default) still works for quick incremental builds.

### Engine Lifecycle
Use `launch_engine` / `stop_engine` / `restart_engine` / `engine_running`. The linker cannot overwrite `phyxel.exe` while it is running — always `stop_engine` before rebuilding.

### Verifying a Fix — MANDATORY
After applying any code change, you MUST verify it works at runtime, not just that it compiled:
1. `stop_engine` (if running)
2. `build_project`
3. `launch_engine` with appropriate args
4. Poll `engine_running` until `api_responsive: true`
5. Trigger the specific scenario that was broken
6. Capture evidence: `get_visual_diagnostic` (rendering fixes) or `screenshot` + `get_engine_logs` (crash/behavior fixes)
7. `stop_engine` when done (unless engine was pre-running)

**A fix is not done until the engine runs it successfully. "Compiled clean" is not verification.**

### Stress Test Phase — MANDATORY for every new feature

A single happy-path proof (N=1) is **not** verification. Designing the adversarial test that
breaks a feature is the agent's job — the user should never have to invent the esoteric case
(e.g. "build a 10-story tower"). For every feature/increment, **before calling it done**, identify
the dimension along which it scales and push that to the extreme, asserting the invariant holds at
*every* step (not just in aggregate):

- **Count / quantity** — N=1 → N=many (10 stories, 100 NPCs, a full chunk, 1000 entities).
- **Size / extent** — minimal → maximal, especially crossing an internal boundary (a structure
  taller than one chunk, a path across the world).
- **Depth / nesting** — flat → deeply nested (deep object trees, recursion).
- **Repetition / churn** — once → many cycles (spawn+despawn ×1000, rebuild loops).
- **Boundary crossing** — values straddling a hidden limit (the y=31→32 vertical-chunk seam,
  voxel caps, buffer sizes).
- **Degenerate / extreme inputs** — empty, zero, negative, max, malformed.

A good stress test asserts the **invariant at scale** ("every floor reachable", "true placed/failed
counts", "no overlap", "no silent drop") — not merely "it ran". Where practical, encode it as a
deterministic **unit test** (geometric/scale) AND exercise it at **runtime** (functional), then
commit it alongside the feature. The 10-story tower didn't just confirm "a building builds" — it
surfaced three bugs (the silent voxel-cap ghost, the vertical-chunk placement gap, cross-story
furniture stacking) that the N=1 proof hid completely. **Make this a standing phase, not a prompt.**

### Validation Layers — plan the depth up front

Validation is a **planned deliverable, not an afterthought** (the stress-test phase is the *scale*
axis; this is the *depth* axis). For every placer / bit of generation logic, name in the plan:
1. the functional **contract** — what "works" actually means;
2. the **required validation layer**, set by what the output is *used for* — **L1** artifact exists ·
   **L2** structural invariant measured on the real output (no overlap, continuous, clearance —
   validator / canvas scans) · **L3** functional agent simulation (a character-box can *use* it, via
   `TraversalProbe`) · **L4** live-engine runtime;
3. the **red test** that proves it, shown failing first.

Pick depth by use: usability-critical + silent-failure + scaling placers get L3 first; spatial-only →
L2; cosmetic → L1. A placer isn't done until **current layer ≥ required**, red-before-green, auditor-
confirmed. Track every placer's required-vs-current depth in
[`docs/structure-generation/ValidationLedger.md`](docs/structure-generation/ValidationLedger.md);
`place_stairs` is the worked exemplar (L3, geometry + gate + traversal).

### Diagnostics Without a Project
`screenshot`, `get_visual_diagnostic`, `get_engine_logs`, `get_render_stats`, `set_log_level`, `set_debug_overlay`, `stop_engine`, `restart_engine`, and `clear_engine_logs` all work in any engine mode — including `--asset-editor`, `--anim-editor`, and no-project states.

### Rendering / Visual Fixes
Use the `/visual-test` skill — it handles the full lifecycle (build check → launch → scene setup → multi-source capture → report).

### Raw Build Reference (fallback only)
- **CMake is NOT in system PATH**. Add it first:
  ```powershell
  $env:PATH += ";C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
  ```
- **Build commands**:
  ```powershell
  cmake -B build -S .
  cmake --build build --config Debug
  ```
- **Build + test shortcut**: `./build_and_test.ps1 -Config Debug -RunTests`
  - `-UnitOnly`, `-IntegrationOnly`, `-BenchmarkOnly`, `-StressOnly`, `-E2EOnly` flags available
- **Targets**: `phyxel_core` (engine static lib), `phyxel_editor` (editor/dev-tool lib + executable)
- **Test suites**: `tests/`, `tests/integration/`, `tests/benchmark/`, `tests/stress/`, `tests/e2e/`

## Coordinate System

- **Right-handed**: X = right (east), **Y = up**, Z = toward viewer (north)
- **Chunk size**: 32×32×32 = 32,768 voxels per chunk
- **Index formula** (Z-minor, matches X-major loop order):
  ```cpp
  size_t index = z + y*32 + x*1024;   // Z stride=1, Y stride=32, X stride=1024
  ```
- **Conversions**:
  ```cpp
  chunkCoord = worldPos / 32;
  localPos   = worldPos % 32;
  chunkOrigin = chunkCoord * 32;
  ```
- World coordinates can be negative. Local coordinates are always 0–31.
- **Character facing: model-space face = +Z** (`getForwardDirection()` = +Z at yaw 0; face
  features on rigs go at positive Z). Authoritative: `docs/CoordinateSystem.md` §Character
  Facing; pinned by `CharacterFacingTest`. Never read facing off screenshots of patrolling NPCs.

## Materials

Data-driven from `resources/materials.json` (133 materials — the table below is the core subset;
roofing/finish/state materials live in the JSON). Names are **case-sensitive**; an unknown name
renders as a magenta missing-texture checkerboard. Confirm live with the `list_materials` MCP
tool. (Cork and Rubber no longer exist.) CC0 photo sources + asset IDs:
`tools/fetch_cc0_textures.py` (ambientCG) and `tools/fetch_polyhaven.py` (Poly Haven; StoneBricks +
the roof family, with measured course-crops so roof courses land on the ⅓-voxel subcube-step grid) —
provenance in `resources/textures/source/CC0_SOURCES.json`. LogBirch is procedural on top of the
fetched base: re-run `tools/gen_birch_bark.py` after any LogBirch re-fetch. `varied` (per-voxel hash
rotation) is for soft isotropic naturals ONLY — never on coursed/blocky patterns (masonry, layers),
where it breaks pattern continuity at voxel edges.

| Name         | Mass | Friction | Restitution | Notes |
|--------------|------|----------|-------------|-------|
| Default      | 1.0  | 0.5      | 0.3         | Error/fallback indicator |
| Dirt         | 2.0  | 0.7      | 0.1         | Terrain sub-surface |
| Grass        | 1.8  | 0.7      | 0.1         | Grass-topped dirt (terrain surface) |
| GrassForest  | 1.8  | 0.7      | 0.1         | Deep forest grass (biome variant) |
| GrassSavanna | 1.8  | 0.7      | 0.1         | Dry golden savanna grass (biome variant) |
| SnowGrass    | 2.0  | 0.6      | 0.1         | Snow-dusted taiga ground — Snow-biome surface, keeps conifers (matte; white top, snow-crust dirt sides) |
| Snow         | 0.3  | 0.2      | 0.1         | Bare permanent snowpack — alpine cap above the treeline, blocks flora (matte white all faces) |
| Stone        | 6.0  | 0.8      | 0.05        | Dense smooth stone |
| Cobblestone  | 5.0  | 0.9      | 0.05        | Rounded street setts, grassy joints (settlement `dry_stone`) |
| StoneBricks  | 6.0  | 0.8      | 0.05        | Rough-hewn dressed blocks (settlement `ashlar`, Poly Haven, 1024px) |
| StoneTiles   | 6.0  | 0.8      | 0.05        | Smooth rectangular cut-stone floor tiles (interiors) |
| Sand         | 1.5  | 0.5      | 0.1         | Light granular |
| Gravel       | 2.5  | 0.7      | 0.1         | Loose gravel |
| Wood         | 0.7  | 0.6      | 0.2         | Oak planks — FLOOR wood (1024px) |
| WoodPlanks   | 0.7  | 0.6      | 0.2         | Lapped plank siding — building-WALL wood (`timber_frame`, structure/cladding/trim; Poly Haven, 1024px) |
| Log          | 0.7  | 0.6      | 0.2         | Oak bark (all faces — no ring caps yet) |
| LogBirch     | 0.7  | 0.6      | 0.2         | White paper birch + lenticels (procedural, `gen_birch_bark.py`) |
| LogSpruce    | 0.7  | 0.6      | 0.2         | Grey plated spruce bark |
| LogPine      | 0.7  | 0.6      | 0.2         | Scaly-plate pine bark (pine + fir presets) |
| LogJungle    | 0.7  | 0.6      | 0.2         | Smooth green-grey tropical bole |
| LogPalm      | 0.7  | 0.6      | 0.2         | Pale fibrous palm trunk |
| LogRedwood   | 0.7  | 0.6      | 0.2         | Deep-furrowed warm bark (redwood + elder_oak megaflora) |
| Bricks       | 4.0  | 0.8      | 0.05        | Red clay bricks (1024px) |
| Sandstone    | 3.0  | 0.7      | 0.1         | Layered sandstone |
| Glass        | 1.5  | 0.2      | 0.6         | Brittle, transparent |
| Metal        | 4.0  | 0.7      | 0.1         | Heavy iron (metallic) |
| Gold         | 8.0  | 0.4      | 0.2         | Densest, lustrous (metallic) |
| Ice          | 0.9  | 0.1      | 0.4         | Very slippery |
| Leaf         | 0.1  | 0.3      | 0.1         | Light oak foliage |
| LeafBirch    | 0.1  | 0.3      | 0.1         | Birch foliage (biome variant) |
| LeafSpruce   | 0.1  | 0.3      | 0.1         | Spruce needles (biome variant) |
| LeafJungle   | 0.1  | 0.3      | 0.1         | Jungle canopy (biome variant) |
| LeafAutumn   | 0.1  | 0.3      | 0.1         | Orange autumn foliage (biome variant) |
| glow         | 1.0  | 0.5      | 0.5         | Emissive (warm white) |
| glow_blue    | 1.0  | 0.5      | 0.5         | Emissive blue |
| glow_green   | 1.0  | 0.5      | 0.5         | Emissive green |
| Mirror       | 2.5  | 0.4      | 0.1         | Reflective (mirror pass) |
| Fern, FlowerPurple, FlowerWhite, MushroomStem, MushroomCap, Cactus, CactusPad, Reed, CattailHead, LilyPad, Pondweed, Kelp, Fruit, LogWeathered | default | default | default | **Flora materials** (TreeSystemPlan 2a, 2026-12-01): herbs/fungi/succulents/aquatics/fruit + weathered dead wood. Textures by `tools/gen_flora_textures.py` (repo-CC0 recolours + procedural; provenance `resources/textures/source/FLORA_TEXTURES.json`) |
| enchanted_bark | default | default | default | Glowing bark of `enchanted_oak` (`floraGlow: true`; copy of `enchanted_log`, 1024px) |
| LeafGlowGreen, LeafGlowBlue | as Leaf | as Leaf | as Leaf | **Glowing foliage** of the glow-bush looks (TreeSystemPlan 2d.3): `flora: leaf` (passable), `floraGlow: true`, `"textureOf": "glow_green"/"glow_blue"` (no atlas layers of their own). Replaces the general `glow_*` emissives on plants (those stay for structures). |
| Twig, TwigBirch, TwigSpruce, TwigPine, TwigJungle, TwigRedwood, TwigWeathered, TwigEnchanted | as its log | as its log | as its log | **Passable thin limbs** (TreeSystemPlan 2b): `"textureOf": "<log>"` reuses the log's texture layers (no atlas layers of their own) |

**Flora glow (`"floraGlow": true`, TreeSystemPlan §3.12, phase 2d.3):** a plant's glowing material (`enchanted_bark`,
`TwigEnchanted`, `LeafGlowGreen`, `LeafGlowBlue`). Its light is registered PER PLANT (at most the species'
`glow.maxLights`, stable ids, `LightSource::Flora`), so the per-block emitter scan skips it -- chopped glowing debris
emits nothing. `enchanted_log` (building material) keeps one light per block.

**Plant category (`"flora"`, TreeSystemPlan §3.10, phase 2b):** `wood | twig | leaf | herb | fungus | aquatic | succulent`.
`MaterialDef::passable()` (leaf, twig, herb, fungus, aquatic) = does not collide for physics occupancy, bodies and
navigation (one table, `Core::VoxFound::collidesTable`); it still exists for raycasts, picking, rendering and light.
Never test plant materials by name prefix (`rfind("Log")`): use `floraOf` / `isFlora` / `isFloraWood` / `isPassable`
(`core/voxfound/Collides.h`) -- `FloraPassable.NoMaterialNamePrefixTests` greps engine/ and editor/.

Textures are authored per-face per-material (source PNGs in `resources/textures/source/`) and packed
into a **mixed-resolution `sampler2DArray`** (512px terrain / 1024px detail objects, BC7-compressed) —
not a single fixed atlas. Materials with `"resolution": 1024` (e.g. StoneBricks, Wood, Bricks) use the
high-res array. Full design: `docs/TextureSystemOverhaul.md`. Rebuild after texture changes:
`.\build_shaders.bat` (rebuilds every shader, so `#include` changes are covered — **commit the regenerated `.spv`**).
Lookup: `MaterialRegistry::instance().getTextureIndex(materialID, faceID)` — data-driven via `resources/materials.json`

## Voxel Rendering Pipelines

Three separate vertex shaders handle voxels in different states. All share `voxel.frag`.

| Shader | Purpose | Instance Data | Sub-tile UV Method |
|--------|---------|---------------|--------------------|
| `static_voxel.vert` | Chunk voxels (baked into 32³ grid) | `InstanceData` (24B) — packed position/face/scale + texture/flags + tint + 3 per-corner lighting words (skylight + block light) | GPU decodes grid positions per face |
| `dynamic_voxel.vert` | GPU particle debris (compute-expanded) | `DynamicSubcubeInstanceData` (64B) — world pos, scale, rotation, localPosition for grid | GPU decodes localPosition per face |
| `kinematic_voxel.vert` | Moving rigid groups (doors, furniture, fragments) | `KinematicFaceData` (40B) — local pos, scale, pre-computed uvOffset | CPU pre-computes uvOffset in `buildFaces()` |

**Texture mapping for scaled voxel faces:** Each face shows its portion of the parent material tile.
Per-face axis mapping and flips keep adjacent faces seamless. The three shaders reach the same result
through packed positions, local positions, or precomputed offsets. Some instance-structure names still
contain `Subcube`; that is a legacy identifier, not a supported world-grid tier.

**Compiling shaders:** `.\build_shaders.bat` — compiles all `.vert`/`.frag`/`.comp` to SPIR-V in `shaders/*.spv`. The CMake build copies compiled shaders to `build/shaders/`.

> ⚠️ **`shaders/*.spv` are COMMITTED build artifacts, and glslc does NOT track `#include` deps.** Editing a shared include — `lighting.glsl` feeds **eleven** shaders — leaves every dependent `.spv` stale. Committing the `.glsl` alone means *your* machine looks right and **every other checkout keeps rendering the old shader**. That is exactly how the transposed-AgX fix (`20341333`) shipped a pink world to everyone but the author for five days. **Always run `build_shaders.bat` and commit the regenerated `.spv` with your source change.** `tools/shader_manifest.py --check` detects staleness (it hashes each shader plus its transitive includes; run by `build_and_test.ps1`, refreshed automatically by `build_shaders.bat`).

## Entity Types

Spawnable via MCP `spawn_entity` or keybindings. Control mode toggled with **K**.

| Type       | Class                    | Notes |
|------------|--------------------------|-------|
| `physics`  | _(removed)_              | Bullet ragdoll `PhysicsCharacter` was deleted with the Bullet removal (recoverable from git history). The primary character is `animated`. |
| `spider`   | _(removed)_              | `SpiderCharacter` was deleted with the Bullet removal — non-functional. Use `animated`. |
| `animated` | `AnimatedVoxelCharacter` | .anim-based FSM: Idle/Walk/Run/Jump/Fall/Attack/Crouch/etc. Kinematic capsule; grounds against `VoxelDynamicsWorld` occupancy grids. |

Animated: Jump (Space), Attack (Left Click), Crouch (Ctrl), Sprint (Shift), Derez (X).

## Chunk Layout & World Storage

- Chunks positioned by world-space origin (ivec3). Default DB: `worlds/default.db`.
- Initial camera: position (50, 50, 50), looking toward (16, 16, 16), yaw=-135°, pitch=-30°.
- World storage: SQLite. Save with `save_world` MCP tool.

## World Generation

`WorldGenerator` generation types (enum `GenerationType`):

| Type        | Description |
|-------------|-------------|
| `Random`    | 70% fill rate, deterministic from seed |
| `Perlin`    | Height-map terrain, base level Y=16 |
| `Flat`      | Solid below Y=16 |
| `Mountains` | Multi-octave noise, peaks up to ~60 |
| `Caves`     | Perlin terrain with 3D cave carving |
| `City`      | Flat ground, procedural 16×16 buildings |
| `Custom`    | User-supplied generation function |

Demo script: `scripts/world_gen.py` (`generate_pyramid`, `generate_platform`, `generate_glow_pillars`).

### Terrain Generation v2 — procedural mountains, rivers & lakes (`Perlin`/`Mountains` + `world.streaming: true`)

Height-based worlds layer an **art-directable, hydrology-aware terrain system** on top of the base
noise. Full design: [`docs/TerrainGenerationV2.md`](docs/TerrainGenerationV2.md); the water runtime that
fills it is the water core, [`docs/WaterCore.md`](docs/WaterCore.md) (design of record; status in its §0a; the old CA
water it replaced is documented in `docs/archive/Water.md`).
**Picking up the water work? Start at [`docs/WaterHandoff.md`](docs/WaterHandoff.md)** (branch `feat/water-rethink`; what works,
what is broken, how to test - 2026-12-04). Two tiers:

- **Layer-0 CoarseWorldModel** (`engine/{include,src}/core/CoarseWorldModel.*`) — a bounded, pure,
  deterministic coarse model of continentalness + base elevation. **Continentalness** (a third climate
  axis, contrast-expanded) drives landmass size; base elevation runs through a **recipe-overridable
  height `Spline`** (`WorldRecipe::heightSpline`, round-trips through `world.db`) — the "how tall"
  art-direction knob. **Mountains** are **ridged multifractal** (Musgrave), a broad massif band +
  fine detail so peaks slope to the angle of repose instead of forming sheer columns (grandest peaks
  ~384 voxels above sea level). `kSeaLevelY = 16` is the shared sea-level constant
  (`engine/include/core/WorldConstants.h`) — consumed, never re-declared.
- **GOTCHA — the surface is HIGH, so static generation must reach it.** Because the surface can sit
  hundreds of voxels above `kSeaLevelY=16`, **`generate_world` / a `game.json` `world` from/to range
  only fills the chunk range you name** — a shallow *low* range (e.g. chunk `y=0` only, world y 0-31)
  generates the **deep underground** (solid `Stone`, `materialForColumn` depth≥4 = deepMaterial), NOT
  the grass surface, which may be up at y~75-380. Symptoms of this mistake: a "flat stone plane" whose
  `surface_y` equals the top of your generated range. Fixes: use **`world.streaming: true`** (streams
  chunks at the real surface — also required for hydrology), OR generate a tall enough vertical chunk
  range, OR query `get_terrain_height` and spawn/aim the camera at the true `surfaceY`.
- **Hydrology bake** (`HydrologyMap`, `FlowField`, `PriorityFlood` — terrain-v2 §P2) — over a bounded
  256×256-cell / 128 m-per-cell region (~32 km), a Priority-Flood pass computes flat **lake & sea
  water-surface levels** (basins fill to their spill), and flow accumulation + Strahler ordering trace
  the **river network** (drainage → carve valleys → meander; order 5-6 trunk rivers across ~6.7 km
  continents). River channels of **Strahler order ≥ 3** carve a parabolic bed; width/depth by order
  (Doll et al. hydraulic geometry). Read from the live generator via
  `ChunkManager::getStreamingGenerator()->hydrology()` / `->riverNetwork()`. Bake is memoized +
  worker-copy-safe. **Requires `world.streaming: true`** (the bake lives on the streaming generator).
- **Water runtime fills it** (the new water core, `docs/WaterCore.md`) — generation writes the bake's lakes, rivers and
  sea into chunk-resident **water spans** (the record); the core simulates small patches where something disturbs them
  and draws the rest from the record. The old camera-following CA (`WaterManager`/`WaterSimulation`) was DELETED
  2026-11-14 (WaterCore §52 W4.3); the old flat sea SHEET (`water.vert/.frag`, `SeaMesh`) 2026-11-16 (§55.2 W6.1b) -
  game.json `water.enabled` is now ignored. Debug: `water_stats`
  (sea level + camera), `water_query {points, boxes}` (what bodies/camera read), `water_table_level {x,z}`,
  `water_validate {x1,z1,x2,z2,maxY}` (bake-vs-terrain rim-leak check), `water_av_*` (the core's volumes).

### Biomes, Flora & the World Recipe

Height-based terrain (Perlin/Flat/Mountains/Caves) is **biome-aware** and gets **flora**:

- **Biome categories** are data-driven in `resources/biomes.json` (climate ranges, materials,
  per-biome flora). Selected per column by temperature+moisture+continentalness climate fields;
  `params.climateFrequency` sets biome size (lower = bigger). Design: `docs/TerrainGenerationBiomes.md`.
- **Flora** (forge-v2, the ONLY flora generator since TreeSystemPlan phase 6): every plant is
  `plant = f(species, seed, age)` from the engine's one generator (`core/voxfound/FloraModel` + `FloraForge`, 29
  species in `resources/tree_growth.json`; forms tree / palm / shrub / herb / fungus / succulent / aquatic). Biomes
  plan the plants (order-independent local-maxima placement — seam-free per chunk; biome items map to species via
  `resources/flora_species_map.json`), at the world's **stand age** (young → old-growth). Records (placed, felled,
  notched, severed, pinned...) + the edit layer keep what happened to each plant. Growth is `frozen` by default; advance
  it only at controlled moments (`scripted` mode). **Agents: use [`docs/FloraAPI.md`](docs/FloraAPI.md)** (the
  `/api/flora/*` routes, `flora_*` MCP tools, `phyxel.flora.*` Python). Plant matter is passable (wood is solid).
  Old pool-v1 / no-flora-block recipes are upgraded to forge-v2 on load. Design: `docs/TreeSystemPlan.md`.
- **Plant tools:** `python tools/tree_forge.py` is a thin wrapper around the engine's `phyxel_floraforge` CLI
  (`--preset/--height/--seed`, `--species/--age`, `--batch tools/forge_library.json --outdir ...`). The
  `resources/templates_g8/nature/*.voxel` bakes are an optional asset cache — the world never stamps them.
  (`gen_tree.py`, `tree_library.json`, `ProceduralTree` and the pool-v1 templates planner were deleted in phase 6.)
- **World recipe**: each world's generation tuning (seed, biome size, extremeness, flora) is
  persisted in `world.db` (`world_meta` table) on first load — the DB becomes the source of truth,
  so editing global `biomes.json` no longer changes existing worlds. Full design + remaining work:
  `docs/WorldModel.md`.

## Scene System (Multi-Level Games)

Each scene has its own world DB, entities, and NPCs. The story engine persists across scenes.

Multi-scene game definitions use a `"scenes"` array instead of a top-level `"world"` key:
- `worldDatabase`: per-scene SQLite DB (resolved to `worlds/<id>.db` if relative)
- `playerDefaults`: merges into scenes without their own `"player"` key
- `globalStory`: arcs that persist across transitions
- `transitionStyle`: `"cut"` | `"fade"` | `"loading_screen"`
- Detection: `GameDefinitionLoader::isMultiScene(json)` checks for `"scenes"` array

**Sample:** `samples/game_definitions/multi_scene_demo.json`
**MCP tools:** `list_scenes`, `get_active_scene`, `transition_scene`, `add_scene`, `remove_scene`, `save_scene_manifest`

## Object Templates

Files in `resources/templates/<category>/` — **the library taxonomy (2026-08-07):**
`weapons/ items/ furniture/ nature/ architecture/ imported/ test/ generated/`.
**[`docs/AssetLibrary.md`](docs/AssetLibrary.md) is the canonical guide** — layout rules
(stems UNIQUE library-wide, no root strays), the generated index
(`template_catalog.json`, rebuilt+validated by `python tools/asset_index.py [--validate]`),
the aesthetic contract, and the add-an-asset recipes. Engine scan is recursive; templates
resolve by stem or relative path (`items/torch`). Spawnable via **T** (static) /
**Shift+T** (dynamic physics) or MCP `spawn_template`.

> **HARD RULE — detail assets use fine resolution, never coarse one-metre blocks.** Static
> world geometry uses the canonical 1/8 m foundation. Legacy template records may still carry
> old `subcube`/`microcube` field names during migration; do not design new world algorithms around
> those names. **Items (weapons/tools/small props) have a separate finer tier — the
> fine-voxel item class (SHIPPED 2026-08-06, [`docs/FineVoxelItems.md`](docs/FineVoxelItems.md)):**
> `# grid: 81` + `V x y z Mat [tint=]` lines (1 cell ≈ 1.23 cm, kinematic-only, loader
> greedy-merges to arbitrary-scale boxes — detail is nearly free). **Author new items with
> `tools/gen_items.py`** (18-asset library: swords/axes/spear/mace/maul/warhammer/staffs/
> wand/tome/scroll/candlestick/potion + grip manifest for items.json), or import CC0
> MagicaVoxel packs via `tools/vox_import.py --scale fine`. Items are sized at TRUE scale
> (`held.scale` ~1.0). Fine templates never static-bake (refused loudly — spawn via
> `spawn_item`). ⚠️ Steel tints run near-white — tint multiplies dark Metal albedo.
> A handtool built from `C` (full-cube) lines is a **defect** — it renders as an oversized
> blocky plank in the hand (`lint_voxel_detail.py` enforces). **Verify every new/edited
> asset visually** (spawn it, screenshot in-hand at scale) before calling it done.

### Meshy AI model generation (reference + voxelized props)

**BlockSmith was removed 2026-10-14** (owner: not adequate for our uses — `docs/WorldForgeV2Plan.md`
§5 M0 row 11; the submodule, `tools/blocksmith_generate.py`, the six `generate_template`-family MCP
tools and the `/generate` BlockSmith workflow are gone). The model source for voxelized assets is the
owner's **Meshy AI** account (text/image-to-3D meshes), per the plan's §14: era/culture REFERENCE
models and voxelized PROPS via `tools/meshy_import.py` (planned: GLB → trimesh voxelize at the fine-item
or furniture micro grid → material map → `lint_voxel_detail.py` → `asset_index.py --validate` →
in-engine screenshot → catalog provenance `source: meshy`). Buildings still come ONLY from the
structure forge (`build_structure` schema v2 / `build_settlement`); a Meshy building is a reference,
never generator output (provenance rule). Until the import tool lands, author assets with `/asset`,
`tools/gen_items.py` or `tools/regen_furniture.py`.

## Animation Files

Root-level: `character.anim`, `character_box.anim`, `character_complete.anim`

**Authoring new creature species:** `tools/creature_forge/` (SHIPPED 2026-08-21) compiles a
parametric ACS JSON spec (joints/chains/swept volumes/parts/keyframe tracks — anyCreature port,
see `docs/EngineAdvancesResearch.md` §9) into a voxel `.anim` rig with deterministic validation
gates. Batch bestiary: `python tools/creature_forge/gen_creature.py --manifest
tools/creature_forge/bestiary.json [--only <id>]` (12 D&D SRD creatures shipped 2026-08-21 —
quadruped/arachnid/winged forge specs + humanoid variants via
`tools/anim_pipeline/derive_humanoid_variant.py`). Monster→rig bindings:
`resources/monsters/visuals/bindings.json`; spawn hostile packs with the `spawn_encounter` MCP
tool (shared faction, stat-block HP, turn-based stats via `NPCEntity.monsterId`). ⚠️ The engine's
anim parse cache never invalidates — restart the engine after regenerating a rig.

In `resources/animated_characters/`:
- `character_wolf.anim`
- `character_spider.anim`, `character_spider2.anim`, `character_spider3.anim`
- `character_female.anim`, `character_female2.anim`, `character_female3.anim`
- `character_dragon.anim`

## Keybindings

| Key | Action |
|-----|--------|
| ESC | Pause Menu |
| F1 | Performance Overlay |
| F4 | Debug Rendering (Ctrl+F4 cycles mode) |
| F5 | Raycast Vis + NPC FOV cones |
| F6 | Lighting Controls |
| F7 | Profiler |
| ` | Scripting Console |
| V | Toggle Camera Mode (First/Third/Free) |
| C / Ctrl+C / Alt+C | Place Cube / Subcube / Microcube |
| B | Break Voxel (plain Left Click no longer breaks — see below) |
| Middle Click | Subdivide Cube |
| T / Shift+T | Spawn Static / Dynamic Template (via Template Spawner panel or MCP `spawn_template` — not a live keybind) |
| P | Toggle Template Preview |
| -/= | Ambient Light |
| [/] | Spawn Speed |
| K | Toggle Character Control (only one control target — AnimatedCharacter — exists now; effectively a no-op) |
| W/A/S/D | Movement |
| Space | Jump (Animated) |
| Shift | Sprint |
| Ctrl | Crouch (Animated) |
| Left Click | Attack / Cast / Furniture Throw+Activate (Animated) |
| X | Derez character |
| G | Gather settled rubble into the inventory (by volume) |
| N/B | Next/Prev Animation (Preview Mode only — B breaks voxels outside preview mode) |

> Full, authoritative keybinding list (incl. F2/Shift+F5, asset- and anim-editor modes): [`docs/Keybindings.md`](docs/Keybindings.md).

## MCP Server (AI Agent Bridge)

Server: `scripts/mcp/phyxel_mcp_server.py` — HTTP API at `localhost:8090` (default; the server
honors `PHYXEL_API_PORT`/`PHYXEL_API_URL`, and `PHYXEL_API_TIMEOUT` = request timeout in seconds, default 10). **Multiple engines can run at once, each on its own
port** — game projects get a per-project port via the `phyxel` CLI (`.phyxel/config.json` +
`.mcp.json` → `phyxel-mcp`); see `docs/GameDevWorkflow.md`. Don't assume 8090 / don't kill other
sessions' engines.
Requirements: `pip install mcp httpx`. Engine must be running.

**Setup** (Claude Code config):
```json
{
  "mcpServers": {
    "phyxel": {
      "command": "python",
      "args": ["scripts/mcp/phyxel_mcp_server.py"],
      "cwd": "<path-to-phyxel-repo>"
    }
  }
}
```

### AI Game Development Workflow

**Typical workflow:**
1. `build_project` — Build the engine
2. `launch_engine` — Start the engine (`args: ["--project", "<path>"]` for a game project)
3. `engine_running` — Verify it's ready
4. `load_game_definition` — Load full game definition JSON (world + player + camera + npcs + structures + story)
5. `screenshot` — See the result
6. Iterate with `create_game_npc`, `fill_region`, `place_voxel`, etc.
7. `build_game` → `run_game` → `package_game`

### Engine Launch Modes

**`--project <dir>`** — Open a game project for development. Loads `worlds/default.db` + `game.json`. `save_world` writes back to the project DB.

**`--asset-editor <file.voxel>`** — Edit a voxel template on a flat Stone floor. H = reference character, Ctrl+S = save.

**`--anim-editor <file.anim>`** — Inspect/resize character bones. Per-bone scale sliders, Ctrl+S = save MODEL section.

### Game Project Scaffolding & Packaging

```bash
python tools/produce_game.py MyGame --project-dir path/to/MyGame --definition game.json --output path/to/dist/MyGame
```

- `--definition` is only required to scaffold a project that does not exist yet
- The command builds Release, packages, launches, and validates the actual standalone
- Projects link against `phyxel_core`; packages include its Python runtime DLL but no MCP/dev server
- A pre-baked `worlds/default.db` is used when present; otherwise `game.json` generates the world
- See `docs/GameCreationGuide.md` for full workflow

**Standalone test API (`--test`):** a packaged game can optionally host the HTTP API so an automated
harness (the game-production runtime validators / adversarial playtest) drives + observes the **real
shipped build** — not the editor proxy. Run `MyGame.exe --test [port]` (default off; localhost bind;
dev/test builds only — never ship it enabled). Implemented by `Core::GameApiService` (hosted by
`GameShell`, gated on `EngineConfig::testApiEnabled`), which serves the harness subset (`/api/state`,
`inject_input`, `get_screen_state`, `fire_trigger`, `navgrid_*`, `ui_click`, `engine_timing`, …) against
the game's own subsystems. Unlike the editor host, the standalone owns a real `GameScreen`/`ScreenState`,
so win/lose validation can reach genuine L4. Design: `docs/game-production/README.md` §6.6.

## Project Structure

```
engine/          # phyxel_core static library
  include/       # Public headers (core/, graphics/, physics/, scene/, ui/, input/, utils/)
  src/           # Implementation (CMake GLOB_RECURSE: every .cpp on disk is compiled)
editor/          # phyxel_editor lib + phyxel executable (dev tool / world editor)
examples/minimal_game/  # Reference: GameCallbacks + EngineRuntime pattern
tests/           # Unit + integration + benchmark + stress + e2e
tools/           # create_project.py, package_game.py, anim_editor.py, etc.
scripts/mcp/     # MCP server for AI agents
resources/       # Templates, animations, textures, sounds, recipes, rpg/
shaders/         # GLSL shaders + compiled SPIR-V
external/        # Third-party: stb (vendored image/font headers), glfw, glm, imgui, goose, miniaudio, sqlite3
docs/            # Documentation
```

## Key Engine Subsystems

**Core:** ChunkManager (32³ chunks, Vulkan buffers, face culling), ChunkStreamingManager (SQLite persistence), WorldGenerator, SceneManager (multi-scene transitions), EntityRegistry (O(1) lookup), EngineAPIServer (HTTP port 8090; hosted by the editor, and — via `GameApiService`/`GameShell` behind `--test` — optionally by a standalone game), ScriptingSystem (pybind11), PhysicsWorld (thin wrapper over the custom CPU `VoxelDynamicsWorld` — Bullet removed), RenderPipeline/RenderCoordinator (Vulkan instanced)

**Gameplay:** HealthComponent, RespawnSystem, CombatSystem (sphere+cone hit detection), EquipmentSystem (6 slots), DayNightCycle, HazardSystem, AchievementSystem, MusicPlaylist, PlayerProfile, ObjectiveTracker

**NPC/AI:** NPCManager, NavGrid + AStarPathfinder, DialogueSystem, StoryEngine, AIConversationService (Claude/OpenAI/Ollama), BehaviorTree/UtilityAI

**Voxel Physics (NO Bullet — removed):** GpuParticlePhysics (Vulkan compute AVBD, ~10000 cap; the LIVE primary path for large-scale debris/destruction, warm-started; ⚠️ **any change to `solver_*.comp`, `voxel_contact.glsl` or `GpuParticlePhysics` must pass `tools/debris_settle_bench.py` on the DebrisLab project** — the six-month "bubbling debris" bug was contact-generation defects hidden by screenshot-only verification, see `docs/DebrisSettlingPlan.md` §R), VoxelDynamicsWorld (custom CPU sequential-impulse rigid-body world; furniture, static-terrain occupancy grids + character grounding), VoxelManipulationSystem (break routing — see `docs/DynamicVoxelPhysics.md`). **Every broken piece is GPU debris** through `DamageSystem::spawnBreakDebris` (B key, Python breaks, blasts, chops; the CPU single-box debris path `DynamicObjectManager` was deleted in DebrisInteractionPlan 1d); GPU debris collides against the shared micro occupancy pool (`POST /api/debug/occupancy_diff` checks store = grid = pool). Static voxel collision = per-chunk occupancy grids registered in VoxelDynamicsWorld; see `docs/AgentContext.md` for the "every DB-load path must call buildAllChunkPhysics()" rule.

**D&D RPG:** DiceSystem, CharacterAttributes (6 ability scores + modifiers), ProficiencySystem, CharacterSheet/CharacterProgression (class/race/XP/level, data-driven JSON in `resources/rpg/`), ActionEconomy/InitiativeTracker, AttackResolver/ConditionSystem (15 conditions), SpellDefinition/SpellcasterComponent/SpellResolver, RpgItem/CurrencySystem/AttunementSystem/EncumbranceSystem, ReputationSystem/DialogueSkillCheck/SocialInteractionResolver, RestSystem, WorldClock (360-day calendar, lunar cycle), Party, LootTable, EncounterBuilder, CampaignJournal.
⚠️ **Library-only (unit-tested, NOT wired into gameplay/API as of 2026-12-14):** SpellResolver, RestSystem, EncounterBuilder, LootTable, CurrencySystem, AttunementSystem, EncumbranceSystem, SocialInteractionResolver. Don't describe these as features a game gets for free.

## Common Patterns

- **Namespace**: `Phyxel::Core`, `Phyxel::Physics`, `Phyxel::Graphics`, `Phyxel::Scene`, `Phyxel::UI`, `Phyxel::Input`, `Phyxel::Utils`
- **Logging**: `LOG_INFO("Tag", "message")`, `LOG_DEBUG`, `LOG_WARN`, `LOG_ERROR`, `LOG_TRACE_FMT`
- **Entity registration**: `registry.registerEntity(entity, "my_id", "type_tag")`
- **Voxel placement**: `chunkManager->addCube(worldX, worldY, worldZ)` or `addCubeWithMaterial(x, y, z, "Stone")`

## Testing

**Unit tests: use `python tools/run_unit_tests.py`, never the bare exe.** The suite is ~4,500
tests / ~8,300 CPU-seconds even in Release; run serially in Debug it takes hours. The runner runs
it in parallel across all cores, from the repo root (tests load `resources/` by relative path),
with `python312.dll` on PATH, in **Release by default** (hydrology/meshing tests are hundreds of
times slower in Debug). Tiers come from the measured `tests/test_timings.json`:
- `--tier fast` (default): the ~4,200 tests under 1 s; seconds of wall time.
- `--tier slow`: the ~275 world-scale tests, one process each, longest first (~10 min, bounded by
  the longest test). `--tier all` = both.
- `--filter "WaterSkin*"` narrows; failures are re-run alone and reported as LOAD/ORDER-DEPENDENT
  if they pass alone (a wall-clock assert under load, or state leaked from another test). Refresh the tiers after adding heavy tests:
  `--tier all --record-timings`. Build Release first (`build_project` config `Release`).

```powershell
# Unit tests: fast tier (default), slow tier, or both
python tools/run_unit_tests.py
python tools/run_unit_tests.py --tier all

# Integration tests (47)
.\build\tests\integration\Debug\phyxel_integration_tests.exe --gtest_brief=1

# Or use the build script
./build_and_test.ps1 -Config Debug -RunTests
```

Manual standalone game testing: `samples/game_definitions/testing_baseline.json` + checklist in `docs/StandaloneGameTesting.md`.
