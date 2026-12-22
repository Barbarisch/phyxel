# Flora API — reference for agents

How to create, age, damage and inspect **plants** in a Phyxel world from an agent (Claude / Codex) or a script.
Design of record: [`TreeSystemPlan.md`](TreeSystemPlan.md) (§3 model, §4 API). This page is the practical guide.

## The model in five lines

- Every plant is `plant = f(species, seed, age)` — the engine's one flora generator (`core/voxfound/FloraModel`,
  forge-v2). 29 species, forms tree / palm / shrub / herb / fungus / succulent / aquatic (`species` lists them).
- **Biomes plant the world**; you don't have to. Plants are planned deterministically per world position, at an age
  taken from the world's **stand age** (young → old-growth). You change *ages*, *records* and *placements*, not voxels.
- **Records** remember what happened to a plant (placed by hand, felled, notched, branch severed, killed, pinned,
  regional growth offset). The world is regenerated from the generator + records; player edits are kept on top.
- **Growth is off by default** (`frozen`). Owner decision (2026-12-08): choose plant/forest ages when you build a
  world; advance growth only at **controlled moments** (a sleep, a fade, a loading screen) with `scripted` mode — a
  big jump re-stamps every resident chunk in one frame.
- Plant matter (leaves, twigs, herbs, fungi, aquatics) is **passable**; wood is solid.

## Where to call it

Same functions, four doors (fields and returns identical):

| Door | Form |
|---|---|
| HTTP | `POST /api/flora/<action>` with a JSON body (engine on its API port; this repo's sessions use `--port 8471`) |
| MCP | `flora_<action>` tools (`scripts/mcp/phyxel_mcp_server.py`) |
| Python (in-engine) | `phyxel.flora.<action>(**fields)` → dict |
| C++ | `VoxFoundWorld::handleFloraApi(action, json)` |

A refused call returns `{"error": "..."}` with the reason — nothing changed. Units: metres (x, z, heights), years.

## Actions

| Action | Fields | Returns / does |
|---|---|---|
| `species` | — | `species: [{id, form, max_lifespan_yr}]` in table order (the valid `species` ids and the age range) |
| `preview` | `species`, `age` (y; default 0.3 × the species' max lifespan), `seed` (default 1), `state` (`alive`/`dead`), `years_dead` | height_m, crown_radius_m, trunk_diameter_m, nodes, voxels, stage, life_state, generator_version — nothing is placed |
| `place_plant` | `species`, `age` (y; default 0.3 × the species' max lifespan), `x`, `z` (m), `seed` (omitted = hashed from the position), `rate`, `pinned`, `force` | the stored record — or a refusal naming the **blocking plant** when another plant of the same layer is within the species' spacing at that age (`force: true` overrides), or when a placed plant already stands at that exact spot |
| `stand_age` | rectangle `x0,z0,x1,z1` (m, ≤ 4096 m square), `age_min`, `age_max` (y, each clamped to [0, 10 000]; an `age_max` below `age_min` is raised to it), `include_recorded` | paints the age of the **generated** plants inside (each picks its age in the range by hash; the model clamps each to its species' lifespan); stored in the world recipe. Recorded (placed / damaged) plants only with `include_recorded` |
| `state` | `x`, `z` (m) (the nearest plant within 2 m; `radius` 0.5..8, `woody`) | form, species, seed, generation, age0, g0, rate, pinned, age, stage, life_state, decay_stage, cause, felled, cut_height, severed, stunted_stage, recorded, placed, layer |
| `plant` | `x`, `z` + any of `set_age` (y), `rate`, `pinned` | edits one plant's record (age / growth rate / pinned) |
| `damage` | `x`, `z`, `kind` = `stunt` \| `kill` \| `notch` \| `sever` \| `fell` \| `leaf`, `cause`, `notch_fraction` (0–1, notch), `height` (m, notch / fell), `dir` (notch), `node` (sever / leaf) | life_state before → after, the record, decay_stage. A notch ≥ the species' kill fraction (or a full ring) kills; a fell never raises an earlier cut |
| `growth` | `mode` (`frozen`\|`clock`\|`scripted`), `years_per_day`, `max_days_per_step`, `advance_years` (+ optional rectangle `x0,z0,x1,z1` for a regional advance) | mode, rate, `G` (the growth counter, years), plants_advanced, and the re-stamp status: `restamp_pending`, `restamp_held` (plants waiting because a character stands in them), `restamp_last` (chunks, voxels_changed, worker gen_ms, main-thread max_frame_ms, frame breakdown) |

Clamps (reason at each clamp in the code): `age` / `set_age` to [0, the species' max lifespan]; `rate` to [0, 100];
`advance_years` to [0, 10 000] per call; `years_per_day` ≥ 0; `max_days_per_step` ≥ 1; a regional advance and a
`stand_age` rectangle ≤ 4096 m square; `stand_age` ages to [0, 10 000] (`age_max` ≥ `age_min`); `state` / `damage`
pick the nearest stem within `radius` (default 2 m, clamped to [0.5, 8]).

Structures clear their lot through the same records (the `clear_lot` action, `x0,z0,x1,z1`, `cause`): a building
fells every plant whose voxels reach its footprint (felled + noRegrow) — only once the building is placed. Call it
yourself only to clear ground the same way a building would.

## Verify in the world — never trust a reply alone

The plant changes land through a **re-stamp** (a worker rebuilds the affected chunks, then one frame swaps them in).
Wait until `growth` (no fields) reports `restamp_pending: false`, then read the world back:

| Read | Use |
|---|---|
| `POST /api/debug/voxfound_preview {"count_box":{"lo":[x,y,z],"hi":[x,y,z]}}` (1 m cubes, ≤ 4096 a call, main thread) | every material's voxel count AND `generated_materials` (the generator's voxels only — a building's Log trim is not a plant) |
| `POST /api/debug/voxfound_preview {"voxel_column":{"vx":..,"vz":..,"y0":m,"y1":m}}` | one 1/8 m voxel column bottom → top (a plant's stem: `vx = x*8+4`, `vz = z*8+4`) |
| `POST /api/debug/flora_plan {"x":..,"z":..,"radius":..}` | the deterministic plan near a point: species, position, water depth |
| `GET /api/world/voxel?x=&y=&z=` | one 1 m cube's materials (HTTP thread; fine for spot checks) |

Plant materials have a `"flora"` field in `resources/materials.json` (wood / twig / leaf / herb / fungus / aquatic /
succulent) — count plant voxels by that, never by a name prefix.

## Recipes

- **An old forest here:** `stand_age {x0,z0,x1,z1, age_min: 300, age_max: 600}` → wait → `count_box` before/after.
- **A sapling grove:** `species` → pick ids → `place_plant` several times with `age: 3..8` (spacing refusals tell you
  where a plant already stands; `force` only when you mean it).
- **A hero tree:** `preview {species, age}` until the size reads right → `place_plant {…, pinned: true}` (pinned
  plants never grow).
- **Time passes while the player sleeps:** `growth {mode: "scripted"}` once, then `growth {advance_years: N}` during
  the fade; `restamp_last.max_frame_ms` tells you the main-thread cost.
- **Chop a tree down:** `damage {x, z, kind: "fell", height: 0.5}` → a stump stays; the plant decays and (unless
  noRegrow) a new generation grows in its place.
- **Ring-bark (kill slowly):** `damage {kind: "notch", notch_fraction: 1.0}` → dead standing snag, then decay stages.
- **What is this?** `state {x, z}`.

## Limits worth knowing

- **Plants need a generated region.** A plant lands by re-generating its chunks from the world generator, so the
  plant-editing actions (`place_plant`, `plant`, `damage`, `clear_lot`, `stand_age`, `growth` with parameters) are
  refused, with the reason, on a region converted from authored or saved chunks (`region_source` `today` /
  `world_db` - e.g. a game.json with no `world` block). Every flora reply then carries `restamp_blocked` naming why.
  In such a world place trees as templates (`resources/templates_g8/nature/*`), or give game.json a generated
  `world` (`type`, `from`, `to`).
- A re-stamp whose re-generated margin holds terrain materials the region never had (a region that starts at the
  surface has no Dirt in it) adds them to the region palette and runs again (at most three times).
- A whole-forest growth jump costs one long frame (measured worst ~110 ms over 32 forest chunks) — controlled moments
  only. A small change (one plant) costs a few ms of main-thread work plus a water-skin rebuild (recorded, owned by
  the water system).
- Streaming into old-growth forest stalls the stream install (recorded, owned by the streaming system).
- `templates_g8/nature/*.voxel` are an optional asset cache (bake them with `python tools/tree_forge.py --batch
  tools/forge_library.json --outdir …`); world generation never stamps them (only the debug preview's explicit
  `"templates"` list does, for side-by-side comparisons).
- Tools: `python tools/tree_forge.py` is a thin wrapper around the engine's `phyxel_floraforge` CLI (one algorithm
  for tools and engine).
