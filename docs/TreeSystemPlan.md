# Flora System Plan — one age-aware plant generator on the 1/8 m world

**Status: PLAN, revision 6.1, 2026-11-30** (6.1 = review-3 corrections, §10). Branch `feat/tree-unification` in the clone
`C:\Users\bpete\Documents\GitHub\phyxel-trees` (cut from `origin/main` `fbec0706`, which contains the 1/8 m voxel
foundation). Nothing built.

**History.**
- **Revisions 1 and 2:** design-check (`docs/FeatureDesignKeys.md`) → NEEDS WORK with 8 items, resolved in
  revision 1. An independent review against the code then found 8 holes and 3 factual errors, fixed in revision 2.
- **Revisions 3–5:** owner questions added the understory, growth without the calendar, the life cycle, cacti,
  half-chopping, water plants, passable foliage and glow.
- **Revision 6:** a second independent review found 2 more factual errors, 11 holes and 8 inconsistencies.
  Revision 6 rewrites the whole document so that it is consistent. §10 lists every finding and where it is
  fixed.

**For the implementer: this document is the specification.** Where it is silent, decide, then record the decision
and its reason here.

---

## Progress (resume here)

**MERGED WITH origin/main (2026-12-14, on feat/tree-unification; not yet into main).** 10 conflicts resolved (WorldReads: main's materialAt + flora collides reads; NPCManager: main's support oracle reads what COLLIDES; light occupancy: main's native 8^3 cells + the flora fast block read, 8.5x the per-voxel reference; docs/shaders regenerated). Found and fixed: main's patch commit/rollback saved full snapshots (froze plants) -> the edit layer; a JobSystem shutdown lost-wakeup deadlock (pre-existing on main; hung the first suite run); TerrainBiomeTest counted an aquatic on a rocky alpine lakebed as a cliff plant (allowed by the §3.11 gate; main's §60 water moved the plan); APoolThatDropsChunks... relied on a 0-byte default pool main changed. Suite (summary `merge_main_summary.txt`; raw logs local only): part 1 1 fail (fixed), part 2 3,081 pass / 5 fail = 3 owner-waived + the 2 fixed. One run stalled 3.5 h in VoxFoundStorageLab.MeasuredFloraCostOnShippedBiomes at 1 core and did NOT reproduce (alone 290 s; rerun clean) -- recorded, cause unknown. Main's §60 water changes where plants are planned (one test area 69 -> 182 plants) and slows the forest-footprint search ~3x (77 -> 215 s). Live seam rig on the merge (`merge_main_rig_seam.txt`): criteria 1/2/3/5 pass; 4 (small re-stamp <= idle p99 + 4 ms) fails as on the branch (the recorded water-skin hitch), lower than before (worst 41 ms vs 49-58). **Evidence policy (main's docs/evidence/README.md):** 30 flora evidence files that main's policy rejects (JSON, PNG, suite logs > 2 MiB, incl. `p6_final_full_suite.txt`) are untracked in the merge; they stay on disk and in the pushed branch history at `ce8343ec` (`git show ce8343ec:docs/evidence/flora/<file>`). 

**ALL PHASES DONE (2026-12-09).** Final full unit suite (`p6_final_full_suite.txt`): 4,537 passed, 13 skipped, 3 failed -- exactly the owner-WAIVED non-flora tests (RoadFieldSeam graded roads, Bridge8 piers, CharacterStanding barrow floor). **Phase 6 detail:** Deleted: ProceduralTree, the procedural mode, pool-v1 (planner, stamp, far template path, recipe pin), gen_tree.py, tree_library.json, the Python tree algorithm, the forge tier, the dead ObjectTemplateManager flora paths; forge-v2 is the only flora generator (legacy recipes upgraded + persisted); tree_forge.py wraps phyxel_floraforge; docs/FloraAPI.md for agents; asset_index --validate clean; audit fixed (6.5) + nits (6.6). Full unit suite 2026-12-09: 4,535 pass / 13 skipped / 5 fail = 3 owner-WAIVED non-flora + BodyRest F55c (load-sensitive timing, passes alone) -- the LOD test fixed in 6.7 (a test-geometry overflow, not a defect). Owner 2026-12-09: the 3 waived + the load-only timing flake count as done. Open, recorded with their owners: the small-re-stamp hitch (water core's far skin), old-growth streaming stalls. Previous: 4 ( 4.1 the generator write path + 4.2 apply speed (max frame 1,055 -> 29 ms, budget 4 ms still open) + 4.3 audit fixes + far-tier invalidation + 4.4 solid deferral / stand-age re-stamps + 4.5 Rigs C/D/g4 live, stage-6 notch rule + 4.6 audit-5 fixes, unit stress + 4.7/4.8 forest stress -> CHUNK-SWAP re-stamp 2026-12-04..07; next: LIVE verification of 4.9/4.10 (deferral rig + forest stress; paused after a low-memory kill, owner to restart), live stress (§7.5), the spec's Rig B (seam), the 4 ms budget, structure-lot check LIVE (unit done)). 2d default flip DONE (owner 2026-12-04: forge-v2 is the new standard). Phase 2c: DONE (live Rig E PASS 2026-12-08 with a stem-column read-back)** -- water plants from the planned water; audit 2c (7 findings: 3 fixed red-first, 1 corrected here, 3 recorded); live Rig E run 1 FAIL on the pre-fix build (1 m cube read-back); run 2 PASS with the stem-column read-back (voxfound_preview voxel_column) -- no water-system work needed (owner, 2026-12-03: "this is just about plants"). Phase 2b DONE -- passable plant matter, two audits (findings fixed, reds recorded);
Rig F live green + stub red on the final build. Phase 2a DONE (4b378f78). New worlds default to pool-v1 until phase
2d; forge-v2 by asking. Phase 1b DONE (owner accepted 2026-12-01). Phase 1a DONE. Phase 0 DONE. Margin: **28 m**.

- **Last green test:** `build/tests/Release/phyxel_tests.exe --gtest_filter=FloraPlan.*:FloraModel.*:FloraForge.*`
  51/51 (`docs/evidence/flora/p2a_green.txt`, every test named). Full unit suite 2026-12-01 (after the second audit's
  fixes): 4,457 pass, 3 fail -- see "Full unit suite (OPEN items)" below.
- **Build environment (this clone):** configure once with `-DPYTHON_EXECUTABLE=<uv cpython-3.12.10>/python.exe`
  (pybind11 otherwise finds a broken `~/.local/bin/python3` shim); run tests with that Python dir on PATH. The e2e
  target's post-build gtest discovery fails here (unrelated); an empty `worlds/` dir is needed for its copy step.
- **Artifacts (phase 0):**
  - `tools/tree_growth_sources.json` — every number with its source id and quote (curated from four research passes,
    records in `docs/evidence/flora/research/`);
  - `tools/tree_growth_data.py` → `resources/tree_growth.json` (29 species; Chapman-Richards fits with n and rmse);
  - `tools/flora_g8_measure.py` → `docs/evidence/flora/p0_g8_look_anchors.txt` (the forge look: H, crown reach from
    the stem, lowest leaf, per `templates_g8` tree);
  - `tools/test_tree_growth_data.py` (coverage, flags + sources, fits reproduce their points, margin inputs,
    determinism).
- **Decisions taken (phase 0):**
  - **Species ids** (the plan named plants, not ids): trees `oak maple birch kapok scots_pine spruce fir acacia willow
    alder redwood apple elder_oak enchanted_oak`; palm `coconut_palm`; shrubs `hazel glow_bush`; herbs `bracken
    male_fern foxglove`; fungus `fly_agaric`; succulents `saguaro prickly_pear barrel_cactus`; aquatics `common_reed
    cattail water_lily pondweed giant_kelp`. Forge presets map: autumn→maple (*Acer saccharum*, the plan's proxy),
    jungle→kapok (*Ceiba pentandra*), pine→scots_pine, bush→hazel (+ glow_bush). `elder_oak` and `enchanted_oak` use
    the oak growth curve (ART-DIRECTION departures); dead forge trees are a state (§2.7), not species.
  - **Fir = *Abies alba*** (not *A. balsamea*): the plan's §5 note prefers it for the European look, and it now has
    yield-table data (Hausser 1956) while balsam fir has none.
  - **Yield tables are best-site** (oak LK7, birch LK5, alder LK9, pine site 1.0, spruce SI40, fir site 1): the game's
    forests read as good stands. Mean vs dominant height is recorded per curve.
  - **Palm and hazel fits fix the asymptote** at a cited maximum (40 m, 6 m): their points alone extrapolate absurdly
    (225 m palm) or cannot fix three parameters.
  - **Auditor agents:** `.claude/agents/{grounding,solution}-auditor.md` are not in this clone (untracked in
    `../phyxel`, which this session must not touch); audits run as independent general-purpose agents given the
    same "source or stop" / red-before-green brief.
- **Decisions taken (phase 1a):**
  - **Nearest-node search is INCREMENTAL and exact** (each attractor keeps its nearest node, compared only against new
    nodes; same first-minimum tie rule as the Python) instead of the planned spatial hash: exact, deterministic and
    within the §9 budget. Audit: acceptable.
  - **Parity is statistical** (SplitMix64, not Mersenne Twister). Tolerances after the audit: mean height 10 %, reach
    20 %, cells 15 % (giants 20 %), MEDIAN node count 20 % (25 %), leaf fraction 0.03; margins in
    `docs/evidence/flora/p1a_parity_margins.txt` (worst fir_m 0.97 of tolerance, Python seed noise). Resolution limit:
    3-cell leaves on willow (+13 % cells) is NOT detected.
  - **Cells not 6-connected to the stem base are removed** after rasterization (`finishCanvas`); the library needs 0
    removals (asserted per entry; 190 plants + 3 giants measured 0 by the audit).
  - **§9 budget is the FOREST tier**: oak 14.75 m 8.2-8.6 ms (<= 20), redwood 70.9 m 413-421 ms (<= 500)
    (`p1a_cost_go_nogo.txt`). A HERO-tier 60 m tree takes ~810 ms (audit); no library hero entry exceeds ~50 m.
  - `phyxel_floraforge` CLI (root CMakeLists) also runs the age-aware model (`--species --age --decay`) and reports s
    (`--report-s`).
- **Decisions taken (phase 1b):**
  - **Time steps = the 20 stage boundaries** (§2.4): the plant at age a = the skeleton step at or before a.
  - **Attractor schedule**: at each step the cumulative count is topped up to the forge's 12·h(t) inside envelope(t)
    (scattered once, on a fixed schedule), so saplings get a sapling's density.
  - **Envelope(t)** = the forge envelope for h(t) = H(t) / (template H / forge param), stretched so its bottom is the
    forge bottom × the young-to-mature crown-base ramp (0 → mature at 60 % of Hmax).
  - **Main axis** is recomputed each step (follow the highest-reaching child, sticky); **self-pruning** kills limbs
    attached to the axis below the forge's bole top × the same ramp (where today's forge starts its limbs). Pruning at
    the leaf-base height killed whole crowns (diagnosed, `DISABLED_DiagSkeletonPerStage`).
  - **Excurrent leader**: if the top lags, the highest live node is extended to min(envelope top - kill, H(t) - leaf
    radius / 2); cone apexes hold too few attractors otherwise (pine/fir were 20-26 % short).
  - **Trunk factor s (auto, until the owner sets it)**: the smallest forge trunk_r(h(a)) / R_grounded(a) over ages from
    the largest template to maxLifespan, so R(a) = s·R_grounded(a) never exceeds today's forge trunk at any size
    (matching at the template size alone gave spruce/fir 20 m trunks at maturity). Values 3.5-11 (`--report-s`).
  - **Old-age dieback**: a hashed quarter of the axis limbs die in the last 15 % of the individual's lifespan.
  - **ART-DIRECTION constants in code** (owner reviews at the 1b stop): herb/aquatic wilt-to-gone 0.25 yr, fungus
    0.02 yr; snag stump height clamp(0.05 H, 0.5, 1.5) m; top-snap at a hashed 0.5-0.8 H; shrubs 2-5 stems;
    prickly-pear pad half-width 0.15 m (cited 6-12 cm reads as a line at 1/8 m); twig removal radius 0.1 m, small-limb
    0.25 R; DBH >= 50 cm counts as a "large" snag.
  - **Attractor top-up counts only the attractors still inside the current envelope** (above the crown base): the
    first schedule (cumulative 12·h) left mature crowns at ~58 % of the forge's cells, because the sapling-era
    attractors' branches are pruned; now oak 106 k vs forge 102 k cells at 15 m.
  - **The excurrent leader applies to cone / column envelopes only** (it put a spike above dome crowns).
  - **Rasterized radius floor 0.09 m** (`kRasterMin`): r_min = 1/16 m (§2.2) stays the model's pipe minimum, but a
    capsule only yields a 6-connected chain for r >= sqrt(3)/2 - 0.15 cell; at 1/16 m 20 species had stranded cells
    (red `p1b_red_stranded.txt`, 55 failures). Thin parametric stalks run along cell centres; cactus pads are capsule fans.
  - **Phase-1b solution audit (NOT CONFIRMED -> fixed, each red first: `p1b_red_audit.txt`,
    `p1b_red_forks_sticky.txt`):** decay stage 7's stump sat above the snap cut (now min); plants younger than the
    first skeleton step or under 1.5 m are drawn as a SEEDLING (stem + leaf tuft at the true height; the forge's 0.5 m
    step / 0.8 m kill cannot shape smaller plants); plants under one voxel draw nothing; generations >= 1 draw their
    lifespan from hash(cell, 1 + (k-1) mod 64), so whole 64-generation cycles skip in closed form (a fungus at T = 1e6
    yr in < 5 ms; the shape seed stays hash(cell, k)); new life state **Unborn** (T before birth); aquatic plants
    refuse water outside their band and floating/submerged ones need water; the main axis is recomputed fresh each
    step (a sticky trunk flag kept old leader forks alive below the crown base); the palm trunk is drawn uncut then
    cleared above a cut (a cut cap poked past the flare); nearest-node data persists across skeleton steps; the
    skeleton cache key includes the generator and species-table versions; the tests now cover young ages, every
    species x decay stage, an independent axis, voxel-level wood nesting, and a generation-recurrence oracle.
  - **Re-audit (3 findings, each red first in `p1b_red_reaudit.txt`):** a kill dated ahead now bounds the generation
    skip instead of disabling it (tested against an independent LINEAR stepping of the recurrence across many cycle
    skips; equal to rounding); the SEEDLING is now the first >= 1.5 m skeleton stage's own main axis (same positions,
    radii no larger) cleared above the seedling's drawn height (min(H, that axis's top)) plus a leaf tuft -- wood
    nested and no shrink across the switch (tested over 6 species x 2 seeds); dead seedlings snap and stump.
  - **Decisions on life edge cases:** a PIN freezes the plant (no natural death, no regrowth after a kill); a kill
    dated before the plant's birth does not apply; resprouting is a felling feature (phases 3-4).
  - **Model cost (Release, cold, one thread):** oak 60 yr 15-16 ms; redwood at its 60 m age (55.75 m of voxels,
    6.0 M cells) 218-255 ms (<= 500); a full-age 90 m redwood (20 M cells) 0.7-0.95 s -- beyond the budget's size,
    recorded (`p1b_model_cost.txt`).
  - **Engine findings recorded (not flora defects):** the near-field leaf-SPRIG pass dominates the frame with 16
    full-size oaks in view (forge 76 ms, model 67-87 ms of ~90-108 ms GPU on this laptop; voxel faces 9-11 ms)
    -- `p1b_leaves_ab.txt`; spawn_template of a 4.5 M-cell template is not undoable ("Nothing to undo").
  - Decay renders the death-age shape minus parts (subtractive, tested); materials introduced (added to
    materials.json in 2a): Fern, FlowerPurple, MushroomStem, MushroomCap, Cactus, CactusPad, Reed, CattailHead,
    LilyPad, Pondweed, Kelp, LogWeathered, enchanted_bark.
- **Decisions taken (phase 2a):**
  - **Recipe pin**: the recipe JSON gets a `flora` object `{generator, regrowth, growth{mode, yearsPerDay,
    maxDaysPerStep}, species, map}` written ONLY when the generator is not `pool-v1`. A recipe with no `flora` key is
    `pool-v1` (every existing world; byte-identical stamping, pinned by a frozen-biomes digest test). A NEW world
    snapshots `resources/tree_growth.json` and `resources/flora_species_map.json` into its recipe text, so editing
    those files later never changes an existing world (same rule as biomes, §3.8).
  - **`resources/flora_species_map.json`** (new): biome flora entries still name templates; the map turns a template
    into (species, leaf material). Dead templates (`tree_dead*`) become a DEAD state of a live species chosen per biome
    (Desert/Savanna acacia, Tundra/Snow spruce, else oak), aged `lifespan + deadYearsFraction·lifespan`,
    `deadYearsFraction` in [0, 0.6] (ART-DIRECTION). Glow template variants keep their leaf material via `leafMat`.
  - **Stand age** (§3.5): value noise over 160 m cells (ART-DIRECTION), mapped into each layer's `standAge` range as a
    FRACTION of the species' lifespan; defaults canopy [0.05, 0.6], understory [0.2, 1.0]; per-biome overrides in
    `biomes.json` `flora.standAge` (EnchantedForest giants [0.3, 0.95]). All ART-DIRECTION.
  - **Symmetric spacing** (§3.5): a candidate survives if it is the hash-maximum among candidates within
    R = clamp(0.9·crownRadius(age), 0.6·spacing, 2.5·spacing) of EITHER plant (max of the two radii); the search
    window is the largest spacing in the recipe × 2.5, so placement stays order-independent and chunk-free (equality
    test). Factors ART-DIRECTION.
  - **Margin function**: `pool-v1` keeps 24 m (unchanged); `forge-v2` = min(32, ceil(table margin)) = 28 m.
  - **Stamping** is stem-anchored: the plant's origin (its stem base) goes to the column centre at ground top; the
    life state is evaluated at T = 0 (the growth counter arrives in phase 3); Gone/Unborn plants stamp nothing and are
    counted (`FloraStampStats.gone`). Plants are cached by `species|seed|age|decay|leafMat`.
  - **Cacti and understory are FORGE-ONLY additions** in `flora_species_map.json` `biomeAdditions` (Desert layer 0:
    saguaro, prickly_pear, barrel_cactus, weight 3 each; Forest layer 1: bracken 3, foxglove 1, fly_agaric 1; Plains
    layer 1: foxglove 1; Jungle layer 1: bracken 2 -- ART-DIRECTION weights). They were first added to `biomes.json`,
    whose bands an OLD pool-v1 world with an item-less recipe still reads (audit finding 1, red
    `PoolV1RecipeWithoutItemsKeepsThePre2aBands`): `biomes.json` items are now byte-equal to pre-2a (only `standAge`
    added, which pool-v1 never reads).
  - **Textures for the 15 new materials are generated, not fetched** (`tools/gen_flora_textures.py`): recolours of
    CC0 textures already in the repo + procedural cactus/pad/cap/fruit; `fetch_cc0_textures.py` was NOT run because
    its User-Agent carries a personal contact. Photo replacements are listed as WANTED in `MaterialTextureNeeds.md`.
  - **Model fix found by 2a's region test (red `p2a_red_orphans.txt`, test `FloraModel.NoLiveNodeHasADeadParent`):**
    when a crown limb out-reached the pre-grown bole, the bole lost the main axis and was pruned, but the leader kept
    extending from its dead tip -> live wood on dead wood -> orphaned pipe sums -> a 9,716 m branch radius ->
    `bad_alloc` (acacia seed 5). The leader now continues from the highest live main-axis node. (A "bole-first" axis
    rule was tried and rejected: it pruned the crowns the approved 1b look depends on -- `SizeFollowsTheGrowthCurves`
    went red.)
  - **Phase-2a solution audit: NOT CONFIRMED, 12 findings, all fixed, each red first** (`p2a_red_audit.txt`, binary
    built 11:05 on the stubbed API; green `p2a_green.txt`):
    1. item-less pool-v1 recipes read the shipped bands -> forge-only additions (above);
    2. a world.db with saved chunks but no recipe pinned forge-v2 -> `WorldStorage::hasSavedChunks()` (legacy rows,
       blobs, voxfound blobs) feeding the loader's rule (finally `floraGeneratorForNewWorld`, second audit #1);
    3. planning cost (red: 1,806 ms per chunk + margin, 213x pool) -> candidates memoized per `planFlora` call
       (`FloraPlanMemoScope`, thread-local, pure function so results cannot change) and a cheap first pass (a winner
       inside MY radius rejects without its candidate). **Budget decision:** forge-v2 planning of a chunk + margin <=
       1.5x the terrain build of that chunk, measured in the same test (pool-v1 does a fraction of the work and is no
       yardstick; my first bound of 4x pool was arbitrary). Measured 62.6 ms plan vs 64.0 ms terrain (0.98x); cold plant
       GENERATION is the real cost (~1.2 s for the chunk's 60 plants, cached across chunks);
    4. margin and straddles: `MarginCoversEveryPlantsReach` (every species, 3 ages, 3-8 seeds: worst redwood 26.41 m
       <= 28 m) and the equality test now includes redwood, kapok, elder_oak, enchanted_oak (asserted present);
    5. the plant and skeleton caches are keyed by the species TABLE's content hash (FNV-1a), not only its version;
    6. the recipe pins `flora.generatorVersion`; a mismatch warns (`floraVersionMismatch()`), it never drops flora;
    7. **ground footprint gate:** 50 plants had ground-level stem wood (flare, root spurs) on river / water columns
       (red); the planner keeps the disc `floraGroundRadiusM(species, age)` (flared trunk + live root spurs + shrub
       stems, conservative) off river / road / seabed / bake-water columns. Tested on the GENERATED plants against
       `waterSpanAt` + carved channels in 4 river windows (926 river columns, 190 plants, 0 bad).
       `waterSpanAt` itself is not used by the gate: it builds chunk spans per call (38 s per chunk, measured);
    8. a live / dead plant that generates nothing is counted `empty` (a failure), not `gone`; under two voxels tall is
       `gone` by design;
    9. a forge-v2 recipe whose table / map does not load means flora OFF (`floraOff()`), never pool-v1; the broken
       table also THREW out of `applyRecipe` (red) -- `loadText` now catches; unparseable snapshots are kept as strings;
    10. stamping loops over the plant/area intersection only;
    11. a table margin over 32 m is refused at apply (flora OFF, logged);
    12. text: the bad_alloc was seen in `NewWorldsStampEveryPlannedPlant` (acacia age 104.6; CLI repro seed 5); the
        orphan red shows 2,400 failures over 13 species; the equality ages are clamped to maxLifespan (dead plants come
        from the dead items).
  - **Second solution audit (9 findings; reds `p2a_red_audit2.txt`, binary 12:40):**
    1. the loader's first-recipe rule had no test through production code -> ONE pure rule
       `floraGeneratorForNewWorld(requested, hasSavedChunks)` (WorldRecipe.h; its first form took a `persistent` flag, dropped by the third audit) used by the loader, and
       `LoaderPinsTheFloraGeneratorOfANewRecipe` runs the REAL `GameDefinitionLoader::load` on a real world.db (fresh ->
       forge-v2; holding a chunk -> pool-v1 with no flora block; definition asks pool-v1 -> pool-v1).
       `makeRecipeForWorld` deleted;
    2. `floraGroundRadiusM` was proven only near rivers -> gate-free `GroundRadiusBoundsEveryPlantsLowestMetreWood`
       (every non-aquatic species x 3-6 ages x 2-4 decay stages x 1-3 seeds, 1,464 plants): red 17 over (hazel low
       limbs 2.60 > 2.50 m; prickly-pear pads 0.53 > 0.35 m) -> shrubs and succulents bound by their crown radius;
    3. **far tier (OPEN, phase 2d):** `FarTerrainMesher::planTrees` runs `planFlora` per far tile; forge-v2 planning
       is ~9x pool-v1's per area, and impostors still come from `templateName` (forge-only items such as saguaro get
       none; aged / dead / gone plants get the fixed template impostor). Phase 2d owns both (far tiers per plant);
       measured cost in the 2d entry when it lands;
    4. "each red first" overstated: `MarginCoversEveryPlantsReach` passed on the red binary (a guard: worst 26.41 m),
       findings 8 and 10 of the first audit have no red (8: an empty generation never occurred; 10: a pure loop bound);
    5. malformed input: a non-numeric `standAge` threw inside the biome parse and dropped the flora block (forge-v2
       -> pool-v1), short arrays in the species map were read past their end (undefined behaviour) -> every pair is
       checked (`standAgePair`, `numPair`); `MalformedFloraInputIsRefusedNotMisread`. **NOT shown red:** the test was
       left out of the red run because its map half is undefined behaviour on the old code (could crash the run);
       the defect is the audit's code reading, not a captured failure;
    6. pool-v1 recipes gained `standAge` (red) -> `pinFloraPoolV1()` clears every forge-only key; a pool-v1 recipe is
       the pre-2a JSON again (no water-cache invalidation for old worlds);
    7. no oracle for the memoized two-pass planner -> `MemoizedPlannerEqualsTheReference` against the plain
       single-pass, unmemoized planner (`floraPlanReferenceModeForTest`). The region test's plan count rose 400 -> 439
       between the red and green binaries because the forge-only `biomeAdditions` now join the test's rewritten
       layers (they were in `biomes.json` items before, which the test replaced);
    8. **OPEN (phase 5):** the editor's VoxFound region preview (`VoxFoundWorld.cpp:3535`) applies a recipe only from a
       DB, so an inline world that asks for forge-v2 previews as pool-v1;
    9. docs refreshed (this section).
  - **New worlds default to pool-v1 until phase 2d** (decision, third audit; replaces "inline worlds keep pool-v1",
    which keyed on "has no world.db" -- every engine host opens one, so it only ever fired in unit tests). Reason:
    before 2d's per-plant far tiers, a forge-v2 world draws far trees from the old templates (seedlings / dead / gone
    plants as full-size impostors, forge-only species such as saguaro with none) and plans each far tile ~9x slower.
    `floraGeneratorForNewWorld(requested, hasSavedChunks)` (WorldRecipe.h): saved chunks -> pool-v1 always; else the
    game definition's `world.floraGenerator` if given; else `kFloraNewWorldDefault` = "pool-v1". **Phase 2d flips the
    default to forge-v2** (its exit). forge-v2 is fully usable now by asking for it; `WorldGenerator::makeRecipe()`
    (the raw generator API) still pins forge-v2. Tested through the real loader (`LoaderPinsTheFloraGeneratorOfANewRecipe`,
    red `p2a_red_audit3.txt`). Unaffected: existing DBs keep their stored recipe.
  - **Third solution audit (NOT CONFIRMED, narrowly; reds `p2a_red_audit3.txt`, binary 13:31):**
    1. a malformed recipe `flora` block half-parsed (e.g. `growth:"x"` left forge-v2 with no snapshot) and apply then
       read TODAY's global species files (red); a forge-v2 recipe without a `species` snapshot did the same (red) ->
       the flora block is parsed first and on its own (malformed -> `floraInvalid`), and apply refuses any forge-v2
       recipe without both snapshots: flora OFF, never the global files;
    2. the inline-world rule did not hold at runtime -> the new-world default above;
    3. the second audit's #1 had NO red (its failing assertion was my broken `"flora": {` substring check, which
       matched each biome's own block; the generator assertions passed on the red binary): it is a coverage addition;
    4. the far tier: accepted as above (default pool-v1 until 2d);
    5. barrow y 18: still OPEN (below);
    6. the oracle now asserts it compares the forge-v2 planner;
    7. `standAgePair` accepts only finite 0 <= lo <= hi (red: `[-0.5, 0.8]` and `[0.8, 0.2]` were kept).
  - **Fourth solution audit: CONFIRMED with conditions** (reds `p2a_red_audit4.txt`): a malformed flora block is now
    kept VERBATIM through `fromJson`/`toJson` (a rewrite such as `worldforge_apply` destroyed valid snapshots); an
    unknown generator name is flora OFF (it silently ran pool-v1); the "species missing, map present" case is now
    tested from a fresh recipe; stale comments fixed. **Exit-criterion scope:** "missing goes to 0" holds for forge-v2
    worlds (what a definition asking for forge-v2 gets, and the raw `makeRecipe()`); a DEFAULT new world is pool-v1
    until phase 2d flips the default, which delivers it for default worlds.
  - **Full unit suite (OPEN items):** 2026-12-01 after the second audit's fixes: 4,457 pass, 3 fail. Two are main's
    own (`docs/VoxFoundMerge.md`): `RoadFieldSeamTest.GradedRoadsAreStepWalkableOnMountains` (89/28624, identical)
    and `VoxFoundBridge8.PiersReachTheGroundOnALongSpan` ("the fixture has no pier columns").
    `CharacterStandingTest.TheShippedBarrowFloorIsSolidThroughTheRealLoader`: its `chunksGenerated == 9` assertion
    cannot pass at HEAD either (`GameDefinitionLoader` never assigns `chunksGenerated`); its y 17 assertion fails the
    same way BEFORE 2a: run on a build of 4cb87dc0 (2026-12-02 10:23): chunksGenerated 0, character at y 18 --
    **pre-existing, not a flora regression.** All three failures predate this branch's 2a work.
- **Phase 2b design (decided before coding; §3.10 is the spec):**
  - **One field, one predicate.** `materials.json` gains `"flora": wood | twig | leaf | herb | fungus | aquatic |
    succulent` (`MaterialDef::flora`); `MaterialDef::passable()` = leaf, twig, herb, fungus or aquatic (§3.10's list;
    wood and succulent stay solid). Fruit is `leaf` (it hangs in the crown). `glow_green` / `glow_blue` are NOT
    flora: they are general emissive materials also used in structures; the glow bush's leaves stay solid until 2d
    gives flora glow its own leaf materials (recorded open).
  - **One table:** `collidesTable(palette)` (voxfound, the `emitterMaterials` shape): 1 = the id collides (non-air,
    not passable). Read by: `storeBoxes` (the CPU physics occupancy, incl. its uniform-block path), `WorldReads`
    (`collidesTypeAt` / `collidesAt` / `collidesMicro`, which NavGraph's three paths use through ChunkManager), the
    CPU body world (`GridView`), and the GPU body world upload (passable cells uploaded as air -- no shader change).
    "Exists" (`hasVoxelAt`, raycasts, picking, mesher, light occupancy) is untouched.
  - **Twig materials** (one per bark: Twig, TwigBirch, TwigSpruce, TwigPine, TwigJungle, TwigRedwood, TwigWeathered,
    TwigEnchanted) carry `"textureOf": "<its log>"`: they REUSE the log's texture layers (no new atlas layers -- 8
    aliases of 1024 px materials would otherwise cost ~70 MB of VRAM). The model draws a segment as twig when its
    drawn radius is below 0.1 m (ART-DIRECTION: the 0.09 m raster floor class, i.e. the 1-2 voxel limbs a body
    would otherwise snag on). The model's output changes -> `kFloraGeneratorVersion` 2.
  - **Prefix sites -> the category** via `MaterialRegistry` helpers (`floraOf(name)`, `isFloraWood`, `isFlora`), and a
    unit test greps `engine/` and `editor/` for `rfind("Log"` / `rfind("Leaf"`-style plant tests.
- **Phase 2b as built (evidence: `p2b_red.txt`, `p2b_red_nav.txt`, `p2b_red_twig.txt`, `p2b_green.txt`, Rig F
  `p2b_rig_f.txt` / red `p2b_rig_f_red_stub.txt` / runs `p2b_rig_f_run1..3.txt`):**
  - Consumers wired to the one table: `storeBoxes` (+ its uniform-block path) -> VoxFoundWorld's physics grids (the
    character, SpawnGate, overlap tests); `WorldReads::collidesTypeAt / collidesVoxel / collidesMicro` (a live source:
    the palette's table, rebuilt when it grows) -> `ChunkManager::collidesTypeAt / collidesAt / collidesMicro` ->
    NavGraph's three paths AND NavGrid (found by re-grep: a second nav grid read `hasVoxelAt`); CPU bodies (world
    `GridView` with the materials' `passable`); GPU bodies (passable world cells uploaded as air, load + edit). The
    body lab's palette materials now pick wood by category (it used `name.find("Log")`).
  - Prefix sites converted (re-grep found the plan's list + `FloraForge::isWoodName` + `Application.cpp:8323`):
    chop (wood vs foliage), tree-cell test, structure seating, settlements, the legacy-record check, the axe chop, the
    LOD trunk test, the fragment collision skip (now `isPassable`). `Application.cpp:8323` counts fence posts of the
    STRUCTURE material `Log` -- not a plant test: kept exact, via a named constant. `FloraForge::isWoodName` matches
    the generators' own emitted wood (an explicit list, registry-free for the CLI). Python tools in `tools/` still
    test by prefix (offline template analysis; OPEN, phase 6 deletes most of them).
  - `MaterialRegistry::getTextureCount()` = the layers actually assigned (it was materials x 6, wrong with aliases).
  - The model draws limbs with both radii < 0.1 m as twig (never over log): oak 3,488 twig / 258,936 log cells at
    half lifespan; `kFloraGeneratorVersion` 2. `.voxel` output now carries `# origin x y z` (rigs anchor by stem).
  - **Rig F (L4, live, my engine on 8471):** ground measured at 16.5 m (not 16.0 as the 1b rig assumed). The player
    walks through a fern patch (263 fern voxels swept, feet stay at 16.5), a hazel's leaves (600) and a reed bed
    (794), and a pure-Leaf wall (fill API control); an oak trunk stops it at 7.81, a Stone pillar at 9.71 (face 10 -
    half-width 0.25). Red (`PHYXEL_FLORA_PASSABLE_STUB=1`, the old rule): bush stops at 7.86, reeds 8.29, leaf wall
    9.73, the ferns are stepped ONTO (feet 17.125). Rig history, recorded: run 1 predicted the pillar at <= 9.7
    (forgot the half-width) and walked the bush lane 1.2 m off its stem, where its LOG limbs (solid by design) block;
    run 2 (1.8 m) still met one log voxel after the stamp's voxel rounding -- a pure-leaf wall then proved leaves
    pass; run 3 measured ferns only above the step height (0 swept) -> the feet-height metric.
  - OPEN: glow-bush leaves (`glow_green` / `glow_blue`) stay solid until 2d gives flora glow its own leaf materials;
    GPU debris still rests on leaves (the accepted §3.10 v1 limit).
  - Rig F's trunk lane: the oak's ROOT wood stops the player at x 7.81 with its feet up on it (17.75) -- the trunk
    system (roots + bole) is solid; the stop is not at the bole's face.
- **Phase-2b solution audit: NOT CONFIRMED (10 findings), fixed; reds `p2b_red_audit.txt` (binary 12:28):**
  1. the graph NPCs WALK (NPCManager's: NPCs, PathService, click-to-move) built its own reads and still read "exists";
     my nav test exercised `NavGraph(ChunkManager*)`, which production never builds -> ONE shared pair
     `liveNavCellFill` / `liveNavMicro` (NavGraph.h) used by both; `LiveNpcNavReadsPathThroughLeaves` (red);
  2. the walkability probes (settlement gate, doorsteps, `/api/walk/probe`) read "exists" -> `walkOccupiedMicro`
     (what collides); `WalkProbesReadWhatCollides` (red);
  3. data race: physics workers / NavGraph build threads rebuilt the shared collides table -> the tables are rebuilt
     where the palette CHANGES (main thread: an edit's append, a region's replace) and published with
     `std::atomic_store`; readers only `atomic_load`. NOT shown red (a race is not deterministic) -- code reading;
  4. "tree matter" (structure seating, the tree-cell flood, settlement clearing, legacy records, the axe) had widened
     to every plant -> `isTreeMatter` = wood | twig | leaf, the old Log*/Leaf* meaning by category (red); the tree-cell
     test also rebuilt its table per CELL -> it reads the published table;
  5. the character's limb block (`checkSegmentVoxelOverlap`) read "exists" -> `collidesAt`. NOT shown red (no headless
     limb rig) -- code reading;
  6. **decision:** props that use leaf materials as decoration (the barony column's ivy, a bookshelf's plants) are
     passable there too -- they ARE plant matter; a prop that needs solid green must use a non-flora material;
  7. the grep test also matches substring helpers (`has(n, "Log")`), equality with a plant-family name, and every
     plant family (Twig, Fern, Reed, Mushroom, Cactus) -- no hits in engine/ or editor/;
  8. OPEN coverage: the GPU body upload of passable cells and the body lab's palette mapping have no test (GPU
     tests need Vulkan); no real raycast / pick / light-occupancy test of leaves (only `WorldReads::hasVoxelAt` /
     `occupiedMicro`);
  9. `TwigEnchanted` carries the bark's masked emission (`emissiveStrength` 1.5 / 0.6): its cells feed the point
     lights as the bark did (red);
  10. `MaterialRegistry::addMaterial` (runtime) resolves `textureOf` (it gave an alias unbacked slots) (red).
- **Phase-2b second audit: NOT CONFIRMED (all 10 fixes verified; 6 more), fixed; reds `p2b_red_audit2.txt`:**
  1. the widened prefix grep was never shown red -> `PrefixGrepCatchesTheForms` runs the pattern on sample lines
     (`has(m.name, "Leaf")`, `has(palette[m], ..)`, `compare(0, 3, "Log")`, `rfind("Leaf", 0u)`: red), then any
     receiver / compare / 0u are matched; exact-name lookups (`materials["Leaf"]`, LOG tags) are not;
  2. standing / ground reads now take what COLLIDES: TacticalSpace `groundHeight` / `isStandable` (red: the hedge's
     leaf top read as ground, 19 vs 16), item snap-to-ground, transition-marker seating, the MMO camera's wall test.
     **Decision:** line-of-sight reads (TacticalSpace, Patrol, BehaviorTree) keep "exists" -- leaves block sight;
  3. nav build cost MEASURED (`CollidingNavBuildCostIsBounded`, bound <= 2x): 1.07x before, 0.98x after the tables
     moved to plain atomic pointers (every published table kept alive: bounded by the palette) and the colliding
     block scan exits at its first mixed answer;
  4. chop: solid plant matter (wood, twig, cactus) is choppable; passable plant matter is foliage feedback (it took
     cacti as foliage). Not shown red (no headless chop rig) -- code reading;
  5. a runtime `addMaterial` gets real layers in its class and `getTextureCount` counts them;
  6. Rig F re-run on the FINAL build (green `p2b_rig_f.txt`) and its stub red re-run too (`p2b_rig_f_red_stub.txt`).
  `WorldReads.Cost` (subVoxelFloor ns bound, untouched by 2b) failed once at 2,047 > 2,000 ns while another
  session's tests loaded the machine; it passes 3/3 alone -- a load-sensitive timing test, recorded.
- **Phase 2c (water plants) -- decisions and evidence so far (reds `p2c_red.txt`, green `p2c_green.txt`):**
  - **The adapter** (`core/voxfound/PlannedWater.{h,cpp}`): `plannedWaterForBlock(gen, minX, minZ, w, d)` -> per column
    `{hasWater, surfaceY, depth, flowing, distanceToWater}`; `kFloraWaterReach` 16 m (static_assert <= 24).
    `waterSpansForBlock` gained the optional `flowing` output (its existing `river[]`: spans unchanged for every caller),
    carried into the generator's memoized chunk record (`ChunkColumnSpans::flowing`). **The block is COMPOSED from
    those memoized 32x32 chunk tiles** -- the request size the column cache is sized for: one big `waterSpansForBlock`
    thrashed that cache (2.5 s per planning window, measured; the plan's "one block query" is kept as one adapter call,
    built from the engine's own chunk water). Distance: an exact two-pass transform (per row, then per column).
    Planning cost after: 74 ms vs a 64.6 ms terrain build (1.15x, bound 1.5x); a fresh generator's first window pays
    ~3.3 s to warm the water / column caches -- in the engine those are the chunk's own water spans, already computed.
  - **Seam-free / authoritative** (`AdapterMatchesTheAuthoritativeWater`): per column equal to `waterSpanAt` and the
    carved-river flag over a river window (305 wet, 305 flowing), exact distances, two overlapping windows agree.
  - **Rules** (`floraWaterFits`, §3.11): aquatic -> water, depth within `[depth_min_m, depth_max_m]`, flow ("still"
    and "still_or_slow" = still only: the planned water knows still and flowing, not slow -- decision); land -> no
    water, and within `max_distance_to_water_m` when the species has one (willow, alder: riparian 8 m). forge-v2's site
    gate reads water ONLY through the adapter (no sea level, no baked lake); Stone, Snow, river beds and roads stay
    gated for land plants; the ground-footprint gate reads the adapter too.
  - **The aquatic layer** (`flora_species_map.json` `aquatic`: spacing 2, density 0.7, reed 4 / cattail 3 / lily 3 /
    pondweed 3 / kelp 1 -- ART-DIRECTION): each water cell picks by weight among the items whose rules fit its column;
    placements carry the water depth, the model draws at it (`PlantRequest::waterDepthM`).
  - **Rig E (unit)**: the bowl (0 -> 2.5 m, still) + a flowing strip grow cattail 2 / reed 8 / pondweed 16 / lily 6,
    no kelp (needs >= 7 m), no land plant in water; the dry control grows only land plants (red on the stubs: 3 land
    plants in the bowl, no aquatics). Lily pads: a one-voxel layer resting on the water's top cell -- the test checks the
    pad's BOTTOM face within one voxel of the surface (the first assertion took its top: my error, not the model's).
  - Equality with water plants: `AquaticRegionChunksEqualTheRegionGeneratedWhole` (a 2x2 region over a river) --
    a coverage addition (on 2a code there were no aquatic plants: its `aquatic > 0` assertion would fail).
  - **Depth is measured over the ground the stem stands on (decision, found by live Rig E + audit 2c #1):**
    `depth = span top - floraStemGroundVoxelY / 8` -- ONE function (StorageLab.h) that the stamp anchors every forge
    stem with and the adapter measures water over (the terrain's bilinear rule at the stem voxel column x*8+4). The
    span's `depth()` is a whole-metre bottom (live: a 0.82 m span over ground 4 cm below its top, pondweed planned there;
    reds `p2c_red_depth.txt`, `p2c_rig_e_live_river_red_bedheight.txt`); a first fix used a column-centre rule that was
    a voxel off on 23 of 221 sloped wet columns (red `p2c_red_stem_ground.txt`). Pinned against the BUILT terrain
    (buildTerrainArea's voxels): `DepthIsOverTheBuiltGroundAtTheStem`. An aquatic needs >= one voxel (1/8 m) of water
    (`kFloraMinWaterDepthM`; reed / cattail / pondweed have no grounded minimum).
  - **Land rules on placed plants:** `RigEPlacesWaterPlantsByTheirRules` also plans a wider window: 89 land plants, none
    in water. **Riparian (willow, alder) is NOT exercised by the planner** (0 placed in this biome); only the rule
    function is tested (`WaterFitsFollowsTheSpeciesRules`) -- open.
  - **Live Rig E: PASS (2026-12-08, run 2, `p2c_rig_e_live_stemcol.txt`) -- phase 2c CLOSED.** Same spot (the engine's
    seed-7 river at (1024, -448), rect 992..1056 x -480..-416), the rig now reads each plant's STEM column voxel by
    voxel (`voxfound_preview {"voxel_column"}`, main thread; the stamp's anchor column x*8+4, z*8+4) instead of 1 m
    cube counts. Control (flora off) vs forge-v2: unloaded 0, rim_leaks 0 in both; the stored water record identical
    (261 spans, 333.3 m); aquatics 22/22 in fitting water, 22/22 stems read back with plant voxels; land plants dry
    33/33; none planned-but-dropped. (Run 1's 11 unstamped aquatics predate the stem-ground fix below; run 2 is on
    today's code with an honest read-back.)
  - **Live Rig E run 1 (superseded): RESULT FAIL, recorded, not hidden** (`tools/flora_2c_rig_e.py`, Release, port 8471;
    `p2c_rig_e_live_river.txt`, run on the column-centre version, before the stem-ground fix). Engine's own seed-7 river
    at (1024,-448), found with `water_find_river` -- no seed 1..24 has a lake AND a river near the origin (decision: a
    river spot). Control (flora off) vs forge-v2, same square: unloaded 0, rim_leaks 0 in both; stored water record
    IDENTICAL (261 spans, 333.3 m total depth); land plants dry 33/33. Aquatics: 22 planned, 13 fit their water by the
    rig's estimate, 11 stamped (10 in band, 1 cattail whose read-back ground 19.875 sits 0.05 m above the record top
    19.825 while the plan measured 0.32 m); of the 11 not stamped, 8 sit where the read-back ground is at/above the
    record top, 3 "other" (pondweed planned 1.32 m deep where the read-back ground implies ~0.45 m). **Open, flora-
    scoped:** the rig reads ground per 1 m CUBE (one solid count), not at the stem column, so it cannot separate a
    planner ground error from its own estimate -- the stem-ground fix may close some of these; a stem-column read-back
    is needed to re-run it honestly. The record-vs-terrain disagreement in non-carving river columns (water spans over
    ground that is above them) belongs to the water system: recorded, not changed. "Water missing only in plant cells":
    the record is per 1 m column and unchanged by plants (identical spans); displacement happens only where the water
    core simulates a patch -- not measured live (§3.9 limit). `water_validate`'s `wet` counts bake-level columns.
  - Audit 2c (solution-auditor, 7 findings): #1 stem ground (fixed, red first); #2 this Progress overclaimed the live
    rig (corrected here); #3 vacuous land checks (fixed); #4 `kPlanWaterPad` 32 not shown to cover the competition
    radius -- cost only, fallback gives the same answer; #5 land plants also read `riverOrder > 0` outside the adapter
    (kept: it covers order 1-2 creeks with no spans) and bridge-pier columns keep their water in the adapter (an
    aquatic could be planned in a pier -- open); #6 signed shift in the fallback key (fixed); #7 evidence order fine.
- **Phase 2d -- increments (decisions + evidence):**
  - **2d.1 far sizes per plant (green):** `farFloraSize` (FarTerrainMesher.h) -- a forge-v2 placement's far instance at
    the stamp's own life state (`plantLifeAt(..., G = 0)`): species envelope height / crown (`heightAt`,
    `crownRadiusAt`; the far tier has no skeleton -- growing one per far plant is unaffordable), decay 6 snaps the top
    at 0.65 (the model's default snapFrac), decay 7 a <= 1 m stump; decay >= 2 (leaves gone) -> bare shape class 3; gone
    / unborn -> no instance. Far forms: tree, palm, succulent at >= `kFarFloraMinHeightM` 2 m (ART-DIRECTION: shorter
    plants are a few pixels past the resident band, as the bushes / ferns the far tier always skipped). Rows:
    `farRowForFloraSpecies` maps species to template-family rows; 6 rows appended (maple, willow, alder, saguaro,
    barrel cactus, prickly pear; 26 of 64 ids). Test `FarFloraSize.FarInstancesCarryEachPlantsOwnSizeAndLifeState`
    (8 far tiles of seed 7, 234 far-visible plants against the near stamp's VOXELS): red `p2d_red_far_size.txt`
    (constants: height err median 0.69 / p90 0.78, crown 0.72 / 0.78, 13 extra instances), green
    `p2d_green_far_size.txt` (height 0.064 / 0.136, crown 0.084 / 0.147, 0 missing, 0 extra; bounds written before
    the fix: 0.10 / 0.20 height, 0.25 / 0.45 crown). Plants whose stamped height is within 0.5 m of the 2 m cut
    count neither way (10: the cut reads the envelope, the stamp can fall either side). **Thin:** only 2 dead plants
    in the sample; one crown outlier at 1.26. `EveryTreePalmAndSucculentSpeciesHasAFarRow` covers forge-only species
    (none of the 8 tiles is desert).
  - **2d.2 far mesh library per (species, bucket) (green):** `FarFloraBuckets.h` -- buckets 1 young (< 0.15 of the
    max lifespan), 2 mid (< 0.375), 3 mature (< 0.7), 4 old, 5 dead-bare (decay >= 2) (ART-DIRECTION boundaries);
    representative = the bucket's middle age (decay 3 for dead-bare), seed FNV(species). `buildFloraBucketMeshes`
    resamples the model's 1/8 m cells onto the chain's 1/9 micro grid, builds the chain (`buildFromSoup`, treeConfig),
    meshes relative to the instance origin (the stem column centre, as the stamp anchors it) and NORMALIZES by the
    species envelope at the representative age; the instance scales by ITS envelope (the same functions: the ratio is
    exact). Runs keyed (species, bucket) in the instance's former pad word; `baseHeight < 0` = normalized
    (far_tree_mesh.vert + far_tree_mesh_shadow.vert, .spv + manifest regenerated); pool-v1 and structure proxies keep
    baseHeight >= 0 (unscaled, byte-unchanged path). Mesh species table = the process-wide `tree_growth.json`
    (decision: a world's recipe snapshot differs only if the file changed after the world was made; each instance's own
    envelope still sizes it). Found + fixed on the way: (a) the LOD chain's trunk rescue reads plant categories, and a
    saguaro's column is `succulent`, not wood -> succulent stems are rescued too (red: saguaro buckets 2-5 at 0.445 of
    their height); (b) `TemplateLodChainTest.TrunkSurvivesEveryLevel` relied on an earlier test loading the material
    table (red run alone since 2b) -> it loads materials.json. Evidence `p2d_far_mesh.txt`: silhouette IoU (XY, 0.25 m
    px, chain level 1, 20 forge trees vs their near stamps) NEW 0.680 vs OLD (unscaled family template) 0.206; pool-v1
    baseline (a template vs its own far mesh) 0.829 -- the bucket mesh is a different individual, by design. Live
    (`tools/flora_2d_far_live.py`, Release, port 8471, pose (300,150,120) yaw 0 pitch -12; `p2d_far_live.txt`):
    forge-v2 built 14 bucket mesh sets (oak 95,944 tris in 2.4 s off-thread), 72 mesh draws, 0 card draws, no errors;
    the pool-v1 control at the same pose built none. The screenshot is a smoke check (near and far mixed), not a
    tier-isolating capture.
  - **2d.3 flora glow (green):** species `glow {color, strength, part, max_lights}` (tree_growth.json, ART-DIRECTION)
    parsed into `FloraSpecies::glow`; `MaterialDef::floraGlow` parsed; the per-block emitter scan SKIPS floraGlow
    materials (`enchanted_bark`, `TwigEnchanted`, and the new `LeafGlowGreen` / `LeafGlowBlue` -- passable flora leaves
    aliasing glow_green / glow_blue's textures; the glow-bush look variants now use them, closing the 2b open item
    "glow-bush leaves stay solid"; 133 materials). `plantGlowLights` (FloraModel.h): at most `maxLights` lights at the
    centroids of the plant's glowing cells of its glow part, clustered (8 Lloyd steps) from seeds of the plant's own
    RNG; intensity = strength x growth (height over half the final height, clamped [0.25, 1]) x
    `kFloraGlowDecayFade` {1, .8, .6, .4, .2, 0, 0, 0} (ART-DIRECTION); radius 4 + 2 x cluster extent, <= 16 m.
    Registration: `stampFlora(..., lightOwner)` returns the lights of the plants whose STEM BASE voxel lies in the owner
    box -- each chunk owns its stems, so a plant split across chunks registers once; the streaming worker and
    `forEachRegionChunk` pass each chunk's own box; VoxFoundWorld keeps lights by owner chunk (pruned when the chunk
    leaves) and hands them to `RenderCoordinator::setFloraLights` -- its OWN path, keyed (plantId = floraHash(cellSeed,
    generation), index): known keys `updatePointLight` in place (stable ids), new keys add (`LightSource::Flora`),
    missing keys are removed. Tests `FloraGlow.*`: g1 red under `PHYXEL_FLORA_GLOW_STUB=1` (the old per-block rule:
    worst enchanted oak 1,800 lights) -> 4 (`p2d_red_glow_stub.txt`, `p2d_green_glow.txt`); g2 whole region = chunk by
    chunk (78 lights, 36 glowing plants), and its in-test CONTROL (owner = the chunk's area incl. margin) double-registers
    12 -- the owner rule is what keeps one; g3 enchanted oak 6.0 / 4.8 / 3.6 / 2.4 / 1.2 / 0 by decay stage, glow bush
    2.0 then 0 (its leaves wilt to a non-glowing material at decay 1). **g3 has no captured red** (the per-plant fade
    is a new function; nothing to compare). **Not covered:** a chopped / edited glowing plant keeps its lights until
    phase 3's records (the lights come from the plan + stamp); WorldStore's offline save and the single-area lab path do
    not collect lights; g4 (stable ids across a runtime stage change) is phase 4. **Live check NOT done:**
    `tools/flora_2d_glow_live.py` (find an enchanted oak by flora_plan, read /api/debug/light_stats by source) was
    stopped by the host for low system memory during its search, before any result -- open.
  - **2d.4 far-tier planning cost and the default flip -- DEFERRED, owner decision pending:** measured
    (`FarFloraSize.FarTilePlanningCostForgeVsPool`, Release, 3 far tiles each, `p2d_far_cost.txt`): forge-v2 vs pool-v1
    per far tile, first build: step 2 (128 m) 3.2 s vs 0.20 s (16x), step 4 (256 m) 9.7 s vs 0.44 s (22x), step 8
    (512 m) 22.9 s vs 0.32 s (72x) -- after two fixes: (a) `planFlora(..., layerMask)` + `floraFarLayerMask()`: the far
    tier plans only layers that can hold a tree / palm / succulent (no measurable gain alone); (b) windows over 160 m
    read water as direct 112 m `waterSpansForBlock` sub-blocks instead of cold chunk tiles (512 m: 62 -> 23 s;
    `LargeWindowsEqualTheTiledAnswer`: 952 wet columns, 0 differ). Water is ~95 % of it (water stubbed: 128 m 0.12 s,
    512 m 1.9 s): the generator's water spans need ~256 m of terrain context per query, and out in the far tier nothing
    has computed it. **The flip (`kFloraNewWorldDefault` -> forge-v2, §3.8 "new worlds write forge-v2") is held at
    pool-v1** until the owner chooses: (1) flip now and accept slow far-tier fill-in for new worlds; (2) a cheaper far
    water rule (the hydrology bake level vs the bed) -- far placements could then differ from near ones on some shore
    columns; (3) cache the far tiers' water in the world DB; (4) keep pool-v1 the default until a later phase.
  - **Audit 2d (solution-auditor, 9 findings):**
    1. BLOCKER -- streamed chunks lost their glow lights: they were stored at PREPARE, but the chunk joins voxFoundEdit
       only at the swap and the per-frame prune dropped them -> applied after `insertChunk` in the swap. **Fixed by
       code reading; no red captured** (the wiring needs a live engine; the live glow check is still open);
    2. a non-generator region load kept the previous region's lights -> every region load clears them;
    3. dead-bare instances of SNAPPED trees (decay >= 6) scaled a full bare crown to 65 % -> a sixth bucket
       (dead-snapped, representative at decay 6) and one `floraFarHeight` for the instance and the normalization;
    4. the far layer mask now folds layers >= 62 onto bit 62 as planFlora does;
    5. a flora light removed from outside (API / editor) is re-created on the next reconcile;
    6. the LodTierLedger row-6 sentence was stale -> fixed;
    7. `p2d_far_cost.txt` includes a temporary probe's output that is not in the committed test (test-only);
    8. coverage: no saguaro / maple / willow / alder in the far size or silhouette samples (forge-only species are
       covered by the row-existence test only); the 2d.2 "red" is an in-test comparison against the old path;
    9. a stem whose chunk lies outside the streaming Y window while its canopy is inside draws with no lights (never
       duplicated) -- recorded.
    Fix-up run (`p2d_green_suites.txt`, 234 flora / far / LOD / light tests green): the first audit-fix build failed two
    tests caused by today's changes -- the 160 m size threshold also caught CHUNK planning windows (~190 m with the
    flora margin; ForgeV2PlanningCostIsBounded 2.7 s) -> the direct-water path is a generator MODE
    (`setFloraWaterDirect`) set only on FarTerrainMesher's private copy (chunk planning back to 72 ms, 1.15x terrain);
    and saguaro's snapped bucket normalized to 0.45 -> a succulent collapses from decay 4 (the model's heap), so it gets
    no far instance (decision).
- **Phase 4 -- increments (decisions + evidence):**
  - **4.1 the generator write path (2026-12-04).** When G's tick or the records' revision moves past what the resident
    chunks show (`voxFoundFloraAppliedKey`), worker threads generate every resident chunk at the OLD state
    (`voxFoundAppliedG` / `voxFoundAppliedRecords`, kept because the API and the growth tick write the NEW state into
    the region generator at once, so streamed chunks enter new) and at the NEW one; `restampDiff` attributes each
    changed voxel to its plant (`FloraStampStats::placed`, stamp order: the new owner, else the old one -- a plant that
    shrank leaves air or the terrain it covered). The main thread applies WHOLE PLANTS per frame within
    `voxFoundRegenBudgetMs` = 4 ms (ENGINEERING CHOICE; at least one plant per frame, never split) through
    `RegionEdit::applyGenerated`: a voxel the player changed (store != base) is kept, every other is written through
    the exact incremental rebuild, NOT as a player edit (`edited` unchanged; an edited chunk's base takes the new
    value voxel by voxel, so the edit layer is exactly the player's voxels at every moment, also between two plants).
    Lights are replaced when the last plant lands. Decision: a voxel two plants contest (A's old, B's new) lands with
    B -- a one-voxel, one-frame difference, not a seam.
    - Red-before-green (unit, Release): `FloraRuntime.RecomposeKeepsTheEditsAndStreamedChunksMatchResidentOnes` --
      red on a stub (12,263 edits lost; p4_red_recompose.txt), green: 13,799 edits kept, the 40-year tick changes
      158,867 voxels, streamed-after-the-tick == resident (equality (e), 0 differ; p4_green_recompose.txt).
      `FloraRuntime.RestampDiffAttributesEveryChangedVoxelToItsPlant` -- red with attribution off (158,867 orphan
      voxels; p4_red_restamp.txt), then 73 orphans (terrain a plant stopped covering -> old-owner fallback), green:
      16 plants, 0 orphan, 0 misattributed, plant-by-plant == recomposed (p4_green_restamp.txt).
    - Live Rig A (Release, port 8471, FloraGrowthLab = FloraLab's flat streaming world, new DB, `tools/flora_4_rig_a.py`,
      voxels read back per material via `/api/world/voxel` -- which now reports every material of the cube): oak placed
      at 5 y, G advanced so it is 10/20/40/80: plant voxels 21,556 / 24,714 / 33,912 / 100,211 / 266,303 (rises every
      step, PASS); CONTROL pinned birch 54,596 at every step (PASS); empty box: the world's own ferns grow
      (the first run's control drift was those ferns inside the old birch box -- moved). p4_rig_a.txt.
    - Measured frame cost (log "flora re-stamp:"): all-at-once (first version) 315-1,055 ms in one frame; per plant:
      41-102 plants over 7-51 frames, max frame 5-17 ms at small steps BUT **122 / 290 ms** at the 40 / 80-year steps --
      one large oak (~500 k voxels) is atomic and its incremental rebuild is slow. OPEN (4.2): apply speed.
  - **4.2 apply speed (2026-12-04).** Measured split of the slowest whole plant (a 288,339-voxel oak at the 80-year step,
    340 ms in one frame): faces 212 ms, voxel writes 103 ms, LOD / light occupancy / assemble < 1 ms. Fixes, each
    re-measured live on Rig A (same rig, Release): (1) `RegionEdit::applyCells` uses a DENSE lookup over the cells'
    box (<= 32 M cells) instead of a binary search per box voxel; (2) a plant is WRITTEN in slices of
    `voxFoundRegenSliceCells` = 1,024 cells (ENGINEERING CHOICE) over as many frames as it takes, and the drawn lists
    (assemble + light occupancy) are refreshed only at a plant boundary -- decision: atomic per plant ON SCREEN, not
    per frame of work (physics occupancy sees a half-written plant for those frames; a player edit's own assemble in
    that window would show it half-written -- recorded, not handled); (3) cells in 32^3 TILE order (a block-loop-order
    slice spanned 8 x 256 x 256 voxels: 113 ms); (4) grouping + tile sort moved to the worker (it was the 171-278 ms
    frames). Result: max frame **1,055 -> 29 ms** at the 80-year step (937,467 voxels over 391 frames, mean 6.3 ms;
    40-year step max 22 ms), Rig A still PASS (p4_restamp_frames.txt). OPEN: the worst 1,024-cell slices still cost
    21-29 ms (faces ~15-21 ms) -- over the 4 ms budget; the 30 fps tier holds, 60 does not during a big re-stamp.
  - **4.3 audit 4 fixes + far-tier invalidation (2026-12-04).** solution-auditor on 4.1/4.2 (9 findings + 5 proof gaps).
    Fixed: #1 the re-stamp stamps with the region's flora window (bounded regions plant only the 8-column inset, as
    their build did); #2 changed chunks kept as COORDINATES and the stream tick waits while a re-stamp is being applied
    (decision: streaming pauses for the landing, measured ~7 s at an 80-year oak step) -- an explicit shift cancels it;
    #3 a region rebuild cancels a running re-stamp (`voxFoundRegenCancel`; half-written plants converge on the next one,
    which diffs from the unchanged applied state); #4 a failed re-stamp records its key (no endless retry) + LOG_ERROR;
    #5 the undo history follows every generated-value change (`EditHistory::regenerated`), also UNDER kept player
    voxels; #6 a player voxel equal to the new generated value dissolves into the base; #7 one writable base copy per
    chunk per re-stamp (`endGenerated`), not per slice; #9 the job palette refuses > 255 names. Recorded, not fixed:
    #8 (a player edit's own assemble during a landing shows a half-written plant; physics sees it), #9 key collision
    at 2^32 record revisions. Far tier: see LodTierLedger tier 5 (trees re-plan alone on a flora-state change).
    - Red-before-green: `FloraRuntime.ApplyGeneratedKeepsTheEditLayerExactSliceBySlice` drives the REAL
      `RegionEdit::applyGenerated` in 300-cell slices with a player edit in an `EditHistory` -- red with the fixes
      stubbed (dug voxel not dissolved; undo resurrected 286 pre-growth voxels), then red again on the real code (286:
      kept player voxels did not move the base / history -> fixed), green: edit layer exact after all 18 slices, 0 wrong,
      dissolved, never-edited chunk stays unedited with no base, undo restores today's plant with 0 edits left.
      `FarFloraRefresh.ResidentTilesReplanTheirTreesAtTheNewFloraState` -- red with the state hand-off cut (17 trees
      identical to G = 0, placed oak missing), green: re-plan == a tile built from scratch at G = 60 (15 trees), placed
      oak present. 37 flora / far / edit-layer tests pass (p4_red_audit4.txt, p4_green_audit4.txt).
    - Live Rig A (now 3 steps, re-stamp state read from the API: `restamp_pending` / `restamp_last` on flora responses):
      PASS, oak 21,556 / 33,912 / 266,303, pinned birch 54,596 x3, a player 1 m stone cube 512/512 at every step. HONEST
      GAP: `edits_kept` = 0 -- the cube sat where no plant grew, so the live run did not contest it; the unit test does.
      Next rig run puts the cube on the trunk.
    - The first frame cost after 4.3 (80-year step): max 21 ms over 448 frames (4.2's figures hold).
    - Test-loop speed (owner 2026-12-04, "this is taking soooooo long"): `build_project` gained `targets` + `--parallel`
      (active once the MCP server is reconnected); reds now test-first; the attribution test uses an 18 m box (10 s,
      was 14-79 s); Rig A 3 steps.
  - **4.4 solid-only deferral + stand-age re-stamps (2026-12-04).** (a) The host binds `characterBoxes` (each animated
    character = the union of its bone AABBs, `getBoneAABBs`); a plant about to START landing whose changed SOLID voxels
    (collides table; passable plant matter never defers, §3.10) fall in a character box goes to the back of the queue;
    when every plant left is blocked the landing waits a frame. Limitation recorded: only `AnimatedVoxelCharacter`
    entities in the registry count. (b) A stand-age override change bumps `voxFoundFloraStandRev` (part of the key) and
    the old-state generator gets the APPLIED overrides (the API writes the new ones into the region generator at once).
    Recorded open: the far tier does not yet receive stand-age overrides (its generator keeps the configure-time recipe).
    - Live rig `tools/flora_4_rig_b.py` (NOT the spec's Rig B "seam" -- a contested-edit / stand-age / deferral rig; the
      spec's Rig B is still open), one launch, Release, FloraGrowthLab, voxels read back): RED on the pre-change
      binary (p4_rig_b_red*.txt): (1) PASS -- a stone cube on a 30-year oak's trunk kept 512/512 through +50 y with
      edits_kept 4 (the CONTESTED edit Rig A lacked); (2) FAIL -- stand_age caused no re-stamp (key unchanged, fern patch
      4,031 -> 4,031); (3) FAIL -- an oak placed on a standing character landed at once. GREEN (p4_rig_b_green*.txt):
      (1) 512/512, edits_kept 4; (2) re-stamp key moved, 202 voxels changed, patch 4,031 -> 3,987, control cube 512/512;
      (3) did not land in 15 s while the character stood there (656 deferral frames), landed after it moved (1,024 oak
      voxels at the spot).
  - **4.5 Rigs C, D, g4 live + the stage-6 notch rule (2026-12-04).** `tools/flora_4_rig_cd.py`, two launches (the
    second = Rig C's reload), Release, voxels read back, predictions in the script. Run 1 (p4_rig_cd_first.txt) found
    RIG flaws (D's plants placed before C's clock moved G 11 y; a regrown oak's crown entered oak 1's box; the fungus
    "seed" read the record's fixed seed) and one ENGINE gap: §3.2 "a notched dead tree loses everything above its
    notch at decay stage 6" was not implemented. Red first: `FloraDamage.ANotchedDeadTreeLosesItsTopAtDecayStage6`
    (189,495 cells above the notch at stage 6; p4_red_notch6.txt) -> `applyRecordedCuts` clears every cell at or
    above the notch from decay stage 6 (no debris) -> green (stage 6: 0, stump 26,703 cells; p4_green_notch6.txt).
    Run 2 (p4_rig_cd_run2*.txt): Rig C all six steps PASS (frozen 10 days: identical; clock +10 days: ages +10, pinned
    0; wind back 5 / forward 5: identical; +1 day: +1; scripted +25 y over the hazel's rectangle: only the hazel;
    mode switch at the same G: no re-stamp, identical; save + quit + relaunch: identical). g4 PASS (the enchanted oak's
    4 light ids identical across +30 y, positions moved with the crown). Rig D: oak 1 (notch 0.3) stunted and
    voxel-identical at all 11 steps; oak 2 (notch 0.8) dead at once, decay 1 -> 3 -> 4 -> 5 -> 6 never back, voxels
    never up, then regrew as generation 1; the fungus cycled dead / alive across generations 0 -> 1,146; the pinned
    control identical. One assertion FAILED on MEASUREMENT: at stage 6 the box counted 14,352 voxels above 1 m -- the
    same count as right after oak 2 regrew as a 1-year seedling (< 1 m), i.e. neighbouring plants; the rig now takes a
    pre-placement baseline (run 3 pending). Still open: the structure-lot "never regrows" check (needs a real structure
    build: clear_lot is internal), the spec's Rig B (seam), the per-generation seed is not exposed by /api/flora/state.
  - **4.6 audit 5 fixes + unit stress (2026-12-04).** solution-auditor on 4.3-4.5: 2 blockers, 8 should-fix, nits.
    CORRECTION: the 4.5 commit headline said "live Rigs C / D / g4" while its run 2 recorded RESULT: FAIL (one
    measurement assertion) -- the passing run is run 3 below. Fixed: B1 a job WAITING on deferred plants no longer
    pauses streaming (the pause is only while a plant is half-written) and a newer G / records / stand state
    supersedes it (cancel; the next job diffs from the applied state); B2 `FarTerrainManager::unconfigure` drops the
    flora state (red: state survived; green); #3 far re-plans de-duplicated per tile, a records-only change re-plans
    only tiles holding a changed record, re-plans queue after missing tiles; #4 the non-threaded fallback runs
    trees-only re-plans; #5 re-enabling re-queues stale tiles; #6 the far tier applies the stage-6 notch rule (red: 12 /
    30 stage-6 samples drew a snag above the notch; green 0; control: a snag at all 30 earlier samples); #7 the
    deferral test uses each plant's solid-cell box first (computed once); #8 a region rebuild / shift of the same world
    keeps the API's unsaved stand-age overrides and generates with them; #9 `floraPlanBytes()` logged on every flora
    state change (not yet measured on a big far field); #10 the undo history follows a slice in one batch; nit: the
    re-stamp key is a mixed hash. Recorded, not fixed: a character walking into a plant mid-slices; the stage-6 cut
    is a plane (drooping limbs rooted above the notch can float).
    - Unit stress (§7.5): `FloraDamage.StressAThousandSeverFellCyclesOnOneTree` found a REAL bug -- a re-fell above
      the stump raised the cut 889 times (trunk regrown between the cuts; the drawn plant gained voxels 9 times) ->
      the lowest cut wins -> green: 1,000 cycles in 690 ms, 0 grew, 0 raised, 0 duplicate list entries.
      `FloraRuntime.StressSaveLoadAHundredTimesWithGrowthBetween`: 100 save / grow / load cycles, every reload ==
      the resident box (equality (e) at every cycle), 0 of 1,722 player voxels lost (plants changed in 25 cycles --
      old slow plants in the 8 m box; 143 s, excluded from quick runs by the *Stress* name).
    - 133 flora / far / edit-layer tests pass (p4_green_audit5.txt). Live: Rig C / D / g4 run 3 PASS on all 13
      assertions incl. the stage-6 top (oak 2's box above 1 m == its pre-placement oak-material baseline 14,352 at
      stage 6) (p4_rig_cd_run3.txt, p4_audit5_console.txt).
  - **4.7 live stress, first run (2026-12-04) -- FAIL, a real cost finding.** `tools/flora_4_stress.py` (Perlin seed 7
    forest, one launch). S1 (+25 y over the 32 resident chunks): the re-stamp changed 160 plants / 12.5 M voxels;
    worker 40-59 s (off-thread, acceptable), but the main-thread APPLY took 35 s over 4,069 frames, max 307 ms, p50 frame
    206 ms (p4_stress_run2_restamps.txt). Cause: in dense foliage a 1,024-cell slice costs 100-300 ms and slicing has a
    ~20-40x per-voxel overhead vs a whole plant (1.2 us / voxel whole; 20-50 us sliced). The incremental main-thread
    apply cannot meet any frame budget in a real forest. S2-S4 of that run are INVALID (they waited behind S1; S3 used a
    stale build height; S4's resident-chunk field is not the switched world's) -- the rig needs those fixed.
    Only 160 plants are resident in 32 chunks: "1,000 plants at once" needs a bigger region or several.
    **DECISION (2026-12-04): re-stamps move to a CHUNK-SWAP design** -- the worker builds each changed chunk COMPLETE
    (old/new generation, recompose over a snapshot of the store + edit-layer base, faces by the CPU reference mesher
    that the GPU builder must equal exactly) and the main thread swaps every changed chunk in ONE frame (atomic for
    every plant, a superset of "atomic per plant"); a chunk the player edited during the job falls back to the
    incremental path. Reason: the measured main-thread cost above.
  - **4.8 CHUNK-SWAP re-stamp implemented (2026-12-04..07).** Worker pass 1 generates every resident chunk at the new
    state (region ids via a name -> id table taken at the start; every flora material registered first; the
    neighbours' player voxels written into the margin) and diffs it against a SNAPSHOT of the chunk (store + edit-layer
    base + revision): `RegionEdit::diffChunkWhole`. Pass 2 rebuilds WHOLE only the swap set (changed chunks + their 6
    neighbours, whose border planes see the change): `RegionEdit::rebuildChunkWhole` (CPU reference mesher). The main
    thread swaps every chunk of the set in ONE frame (`swapChunk`; history batch; occupancy, LOD, resident GPU copy,
    assemble); a chunk revision that moved during the job (a player edit) sends the whole job down the incremental path.
    - Red/green: `FloraRuntime.WholeChunkRebuildEqualsTheIncrementalPath` -- the whole rebuild of a border pair with a
      player edit at the border equals the incremental path (voxels, faces, sprigs, connectivity, base: 0 differ;
      pass 1's diff == the rebuild's changes); NEGATIVE CONTROL: without the neighbour's player voxels in the margin
      chunk 1 differs (the test catches a border error). First run differed (2 chunks' faces) -- the TEST's region
      edge (air) vs a dirt margin; fixed in the test. 134 flora / far / edit-layer tests pass (p4_green_swap.txt).
    - Live: Rig C / D / g4 PASS on the swap path. Forest stress (Perlin s7, 32 chunks, log
      p4_stress_run3_restamps.txt): +25 y changed 9.8 M voxels, 22 chunks swapped -- main-thread max 19 ms (snapshot 12
      ms, swap 19 ms) vs 307 ms / 35 s of slices before. Worker 47-91 s (pass 1 17-22 s) -- the update LATENCY is now
      the cost (CPU full-chunk meshing); flat FloraGrowthLab: ~43 s (its ferns change every chunk each tick).
    - OPEN (recorded honestly): (1) deferral now holds the WHOLE swap while any changed solid voxel is in a character
      (the spec's per-plant deferral: other plants should keep landing) -- REGRESSION vs 4.4; the fix = stamp the
      blocked plants at their old state in the worker; (2) update latency 40-90 s; (3) the stress script HUNG for
      days in its frame-recorder reader (the route passes from/count as strings -- the offset never advanced), S4
      results lost; reader guarded, re-run pending; (4) "every frame <= 4 ms" not met (swap frames 4-19 ms).
  - **4.9 per-plant deferral under chunk swap + latency (2026-12-07) -- UNIT GREEN, NOT VERIFIED LIVE.** The worker takes
    the character boxes and the collides table at the job start; pass 1 attributes every changed SOLID voxel inside a
    character to the plant that owns it (`FloraStampStats::Placed` now carries what holding needs); those plants are
    HELD: the worker's generator gets their APPLIED record (or none for a plant that did not exist; an implicit record
    for an unrecorded generator plant) with tOffset shifted by (old G - new G), and the chunks they touch run pass 1
    again -- every other plant lands, the held ones retry after 3 s (ENGINEERING CHOICE; `voxFoundRegenHeld`). The
    whole-swap block remains only as a safety net for a character that moved in after the start. Latency: pass 1's
    areas kept compressed (BlockStore) for pass 2 (no second generation); 4-8 worker threads (hardware / 2, bounded
    for memory). 134 flora / far / edit-layer tests pass (p4_green_held.txt) -- none exercises the deferral (it lives in
    the VoxFoundWorld worker); the live deferral rig (tools/flora_4_rig_b.py) and the stress run are pending: the last
    live job was STOPPED by Claude Code for low system memory (2026-12-07) and is not restarted without the owner.
  - **4.10 audit 6 fixes + far stand-age (2026-12-07) -- UNIT GREEN, live pending (owner restart after the memory kill).**
    solution-auditor on 4.8/4.9: 2 blockers, 6 should-fix. Fixed: B1 chunk revisions are renewed when an edit NEXT
    DOOR rebuilds a chunk's border (red: unchanged 2 -> green 2 -> 5); S3 revisions come from a region-wide counter that
    never resets (a re-inserted chunk never repeats one); S2 + S4 any stale snapshot (a swap-set chunk or a neighbour
    whose border it reads moved) or a re-box (`layoutEpoch`) DISCARDS the job, which restarts from the unchanged applied
    state -- the unbounded incremental fallback is gone from the main thread (decision; recorded risk: continuous edits
    next to the swap set can postpone growth; restarts counted in `restamp_last.restarts`); B2 held plants keep what
    they SHOW across jobs (`floraHoldPlants`, pure; red: job 2 held the oak at T 10, green T 0) -- `voxFoundHeld`;
    S1 pass 1b re-runs every chunk within the held plant's REACH (its old shape may reach chunks the new one does not);
    S5 a retry of held plants re-stamps only the chunks within their reach (+ a ring); held state cleared on a world
    reset; S6 the whole worker body is guarded (no std::terminate on bad_alloc) and pass 1 keeps compressed areas only
    for CHANGED chunks (unchanged neighbours regenerate in pass 2). Recorded: N1 rebuildChunkWhole's border planes have
    no clear (glass) bits -- as the region / stream builds, unlike incremental edits; far-tier held plants show the new
    state (near / far disagree while a plant is held); coarse LOD and the far tier change after the swap frame.
    Far stand-age: the far tier now receives the applied overrides; tiles under a changed override rectangle plan their
    flora afresh (`rebuildTrees(.., plan = null)`) -- red: a re-plan with the hand-off cut kept 17 trees vs 12 built
    with the override; green: 12 == 12 (control: the kept, stale plan stays 17).
    - 137 flora / far / edit-layer tests pass (p4_red_audit6.txt, p4_red_far_stand.txt, p4_green_audit6.txt). A
      mid-session crash of ApplyGenerated (SEH) was a build race (a header changed during a compile), gone on a clean
      build -- process note: one build at a time.
  - **Rig D "a structure lot's felled tree never regrows" -- unit (2026-12-07).** `FloraApi.AStructureLotsFelledTreeNeverRegrows`:
    clear_lot, then +400 y: the lot's plant gone, generation 0, noRegrow, 0 tree voxels over its stem; CONTROL: a tree
    felled the ordinary way at the same moment is in generation 2 by then (the test sees regrowth). A verification of
    phase 3's existing rule (no red: the behaviour pre-exists; the control shows detectability). p4_lot_regrowth.txt.
  - **4.11 audit 7 fixes (2026-12-07) -- UNIT GREEN, live pending.** solution-auditor on 4.10: 2 blockers, 5 should-fix,
    over-claims. CORRECTIONS to 4.10's commit message: "retries cover only their area" -- they almost always went stale
    (fixed below); "the far tier follows stand-age overrides" -- it reverted at the next G change (fixed below); "the
    worker body is exception-guarded" -- not the generator copy / thread start (fixed below). Fixed: #1 a stream shift no
    longer discards a re-stamp (kept chunks keep their revisions; entering chunks are generated at the new state); a
    missing neighbour is stale only if it holds player voxels; a discarded job restarts after a 5 s backoff
    (ENGINEERING CHOICE) -- recorded risk remains: continuous edits next to the swap set postpone growth; #2 the far tier
    stores a FRESH plan on the tile, a tile under a changed override is flagged `planStale` until a fresh plan lands, a
    queued re-plan is upgraded to fresh, a tile built before a flora change re-plans fresh; #3 a held-plant retry adds a
    ring of resident chunks; #4 every plant solid in a character is held (overlapping wood); #5 the generator copy and
    the thread start are inside the guards; #6 a region rebuild clears the held state (recorded: held state is NOT
    persisted -- a reload shows held plants at the new state); #7 the staleness scan uses a coordinate map. Not unit-
    tested: #1, #3, #4, #5 live in the VoxFoundWorld worker / tick (the live deferral rig + stress cover them, pending).
    The lot regrowth test now scans the whole 3 x 3 m lot over every chunk the column crosses and checks the control's
    voxels: lot 0, control (regrown) 12,605 (p4_lot_regrowth.txt). 138 flora / far / edit-layer tests pass
    (p4_green_audit7.txt).
  - **Full unit suite (2026-12-07, Release, `*Stress*` excluded):** 4,520 pass, 4 fail -- three PRE-EXISTING non-flora
    failures noted since phase 3 (`RoadFieldSeamTest.GradedRoadsAreStepWalkableOnMountains`,
    `VoxFoundBridge8.PiersReachTheGroundOnALongSpan`, `CharacterStandingTest.TheShippedBarrowFloorIsSolidThroughTheRealLoader`)
    and `WorldReads.Cost`, a timing threshold (57.7 ns vs 50 under load from another session; alone 3 / 3 pass at
    36 ns). The DONE criterion "full unit suite green" needs those three owned or waived -- they are outside the flora
    scope (owner 2026-12-03: "this is just about plants"). p4_full_suite.txt.
  - **4.12 a crash in 4.9's area cache + the worker cost breakdown (2026-12-07).** `FloraRuntime.ReStampWorkerCostBreakdown
    PerForestChunk` hit an ACCESS VIOLATION (p4_red_togrid_crash.txt): `BlockStore::toGrid` left `part` / `fixed`
    empty and `subGrid` / `neighboursOf` read them per voxel -- the re-stamp's pass 2 (which expands pass 1's
    compressed areas, 4.9) would have crashed the ENGINE on its first live run (an SEH fault is not caught by the
    worker's C++ guards). Fixed: toGrid returns a complete grid. Green: the breakdown runs; 310 flora + VoxFound tests
    pass (the one failure is the pre-existing VoxFoundBridge8).
    Measured, one forest chunk (124 plants, single thread, Release): terrain area 138 ms; FLORA STAMP 4,786-9,542 ms
    (every plant's model regenerated: a growth tick changes every age, so the plant cache never hits); diff 32 ms;
    compress 27 ms; pass 2 expand + border 267 ms, faces 2,391 ms, sprigs 23 ms (whole rebuild 2.7 s). The 40-90 s
    latency is plant regeneration first, full-chunk meshing second. Options (NOT decided -- they change how often a
    growing plant visibly changes, owner input): re-stamp a plant only when its age crosses a visual step (e.g. its
    height grows >= 1 voxel), or quantize T for the drawn model; cheaper meshing via the GPU builder on the main
    thread one chunk per frame (as streaming does).
  - **4.13 re-stamp latency: the plant cache thrashed; drawn ages (2026-12-07).** Measured (one forest chunk, 124
    plants, Release): planFlora 0.18 s is NOT the cost; a re-stamp of the SAME state regenerated 127 of 127 plants --
    the cache held 108 entries / 492 MB against its 512 MB cap: dense plant boxes (mostly air) of one forest chunk need
    ~590 MB, so every lookup missed and each plant was regenerated by every chunk it touches (p4_red_cache_thrash.txt).
    Fix: `FloraCache` keeps every entry RUN-LENGTH ENCODED under 512 MB and the dense plants as a hot tier under 96 MB
    (ENGINEERING CHOICE); a hot miss decompresses (exact), a plant held elsewhere is found through a weak pointer; the
    re-stamp worker's stamps keep plant models only when the deferral search needs them (a stamp used to hold every
    plant of its area alive -- hundreds of MB per thread, a likely part of the earlier low-memory stop). Green: the same
    state stamped again 210 ms, 0 regenerations (cache 242 entries, 119 MB); a +0.1 y tick 4.8 s -> 0.77 s per chunk.
    `FloraForge.CacheIsSingleFlightAndCapped` updated to the two tiers (+ a hot drop decompresses exactly, never
    regenerates). DECISION (2026-12-07, the plan is silent; owner may overrule): a living plant is DRAWN at
    `floraDrawnAge` -- the latest age its envelope (height, crown radius, trunk radius, crown base) crossed a whole
    voxel -- so a tick that moves nothing by a voxel redraws nothing: red (stub) 45 / 45 plants redrawn by +0.1 y,
    green 1 / 45; never ahead of the true age, never decreasing, never a voxel behind (3,734 samples)
    (p4_red_drawn_age.txt, p4_green_drawn_age.txt). 311 flora + VoxFound tests pass (VoxFoundBridge8 pre-existing)
    (p4_green_cache.txt). Still to measure LIVE: the whole re-stamp latency (was 40-90 s) and frames.
  - **Rig B (seam) -- unit form on the real generator (2026-12-07).** `FloraRuntime.RigBSeamEditSeverNotchAdvanceUndo`:
    a placed oak straddling the 255 | 256 chunk border; the player's stone beside its trunk in A, touching the border
    plane; the oak notched (0.3) and a branch severed, G + 40 (chunk A changed 487,129 voxels). Both chunks rebuilt
    whole through the re-stamp's path (`rebuildChunkWhole`, the neighbour's player voxels in each margin) and swapped
    == a FRESH region of the new state with the same edit: 0 voxels, 0 face sets, 0 sprig sets, 0 connectivity differ
    on both sides; UNDO -> == the pure new state, 0 differ (p4_rig_b_seam_unit.txt). An equivalence test (no red of
    its own; the control is the 487 k-voxel change; the border-error detectability is shown by
    WholeChunkRebuildEqualsTheIncrementalPath's negative control). The LIVE Rig B (engine, read-back) is still pending.
  - **OWNER DECISIONS (2026-12-07):** (1) live tests approved again after the low-memory stop (one engine at a time);
    (2) the three PRE-EXISTING non-flora unit failures (RoadFieldSeamTest.GradedRoadsAreStepWalkableOnMountains,
    VoxFoundBridge8.PiersReachTheGroundOnALongSpan, CharacterStandingTest.TheShippedBarrowFloorIsSolidThroughTheRealLoader)
    are WAIVED from the flora DONE criterion "full unit suite green" -- the work stays plant-only.
  - **LIVE: the deferral rig on the chunk-swap path (2026-12-07, Release, `tools/flora_4_rig_b.py`).** Run 1 FAILED on the
    RIG: per-plant deferral holds the plant (not the job), so the rig's "settled" (restamp_pending false) came before
    the held oak's 3 s retry; the engine now reports held plants as pending (`restamp_pending`, `restamp_held`) and each
    re-stamp lists the character boxes it saw. Run 2 PASS on all checks (p4_rig_b_live2*.txt): (1) a contested stone
    cube on a growing trunk 512 / 512, edits_kept 4; (2) stand_age re-stamps (200 voxels, fern patch 4,031 -> 3,985);
    (3) an oak placed on a standing character (box x 8.25-8.75, y 16.5-18.1) is HELD (held_plants 1, 0 voxels at the
    spot) while it stands there and lands after it moves (box at x 28.1-28.8; 1,024 voxels at the spot, held 0);
    (3b) meanwhile a fern under the character and a hazel elsewhere land. Live cost: a small re-stamp's worker 1.0-1.5 s,
    main-thread max 2.5-3.3 ms (snapshot) and a swap < 0.1 ms; the +50 y jump: worker 24-29 s, max frame 9.6-10.1 ms.
  - **LIVE forest stress (§7.5) on the chunk-swap path (2026-12-07, Release, Perlin s7, `tools/flora_4_stress.py`).**
    S1 (+25 y over the 32 resident chunks, 12.5 M voxels, 32 chunks swapped): worker 51-55 s, the re-stamp's own
    main-thread frames 17-19 ms (snapshot 17 ms, swap 17-19 ms) -- within the 30 fps tier, NOT the 4 ms budget.
    FINDING: the frame at that pose is ~205 ms WITHOUT any re-stamp (a 5 s baseline): GPU-bound, "Scene Pass/VoxFound
    Sprigs" 191-194 ms -- an old forge-v2 forest seen from above at 56 m renders at ~5 fps on this laptop (leaf sprig
    volume), the re-stamp adds nothing measurable to it (p4_stress_s1_diag.txt). Owner decision needed (render cost of
    the new default flora, not a re-stamp issue). S2 PASS: 40 enchanted oaks register 160 flora lights (= 4 / plant,
    the bound; the renderer uploads at most 32 by construction, LightManager.cpp:250), ids kept 100 % across +30 y.
    S4 PASS (both flights complete; p50 5-10 ms) with STALLS up to 1.0-1.1 s: "VF Stream" 272 ms in the slow frames --
    the streaming path's main-thread chunk builds through old-growth giants (recorded; streaming, not the re-stamp).
    S3 (a structure in an old forest): the build now succeeds (333,431 voxels) inside the loaded region; the rig's plant
    count wrongly included the building's timber / stone (fixed: flora materials only) -- the corrected re-run was
    STOPPED by Claude Code for low system memory (owner restart needed); the unit check (FloraApi.AStructureLots-
    FelledTreeNeverRegrows) covers the rule meanwhile.
  - **OWNER DECISIONS (2026-12-07, later):** (1) the dense-forest render cost (VoxFound Sprigs ~190 ms at an old-forest
    pose) is a FLORA task now, before phase 4 closes; (2) the house-in-forest stress step may be re-run (one engine,
    stopped at once if free memory falls under 4 GB).
  - **S3 house-in-old-forest -- PASS live (2026-12-07, `p4_stress_live8.txt`).** Found a real bug on the way
    (live5-6, red `p4_red_switched_lot_clear.txt`): in the SWITCHED world StructureForge hands the shell to
    `canvasSink` after validate_realized and never runs stagePlace, so `floraLotClear` (§3.2 felled + noRegrow) never
    ran -- a hazel rooted in the lot stayed alive under the shell and regrew through the house (5,940 plant voxels at
    +100 y). Fix: the sink branch clears the lot over the footprint before the hand-over (unless keep_vegetation) and
    reports `flora_plants_felled` (`VegetationGateTest.TheSwitchedWorldBuildFellsTheLotsPlantsThroughTheRecords`,
    red then green). Live after: `flora_plants_felled 5`, the hazel `gone / felled / noRegrow`, generator plant
    voxels in the footprint 40,949 -> 0 -> 0 at +100 y. Decision (rig read-back): plants are counted from the
    GENERATOR's voxels (`generated_materials` on `/api/world/voxel`, store == edit-layer base via
    `RegionEdit::baseAt`): the 712 Log voxels left were the house's own door/window trim (StructureRealizer uses Log
    trim on wooden walls), reported separately as `placed:Log`. Not covered: the switched path still has no
    keep_vegetation REFUSAL (stagePlace's vegetation gate does not run there) -- recorded, not flora-scoped.
    Earlier attempt: stopped by the rig's own memory watchdog at 4.0 GB free (9.5 GB free at the start):
    the Perlin s7 forest stress world takes ~5 GB on this laptop -- a memory-footprint finding to measure (engine
    working set per forest region). Not re-run. Dense-forest render-cost lead (owner: a flora task): the sprig ->
    coarse leaf-mass hand-off (F2.14c) exists but needs a region built with `lod_levels` and `lod_auto` on -- off by
    default; kSprigsPerM2 = 4.5 was tuned against pool-v1 template canopies, forge-v2 forests expose far more leaf area.
  - **Dense-forest sprig cost -- FIXED live (2026-12-07, `tools/flora_4_sprig_cost.py`, `p4_sprig_cost_diag1/2/
    default_on.txt`).** Diagnosis at the S1 old-forest pose (one knob at a time, baseline first and last): the sprig
    pass 189 ms; cardSize /2 (1/4 the pixels) -> 85 ms, cardsPerVoxel 5 -> 1 -> 51 ms, radius 512 -> 64 m -> 169 ms,
    sprigs off -> frame 14 ms -- the cost is near-crown OVERDRAW, every stacked card running the full lighting; a far
    LOD hand-off would not touch it. Decision: a sprig DEPTH PRE-PASS (`foliage.frag` `kDepthOnly` specialization, a
    depth-only pipeline, then the lit pipeline at depth >= with no write; `invariant gl_Position`), default ON. Red /
    green in one run: 191.0 ms (drift control 189.4) -> 28.3 ms, frame p50 203 -> 44 ms; the default build alone: 28.0
    ms / 42.6 ms. Image unchanged: off vs on 0.946 mean abs / 3.2 % px, the off/off control 0.941 / 3.2 % (wind
    frozen). LightingPipeline.md §9 logged. Not measured: other poses / the S4 flight with the pre-pass; the sprig
    density (kSprigsPerM2) untouched (no look change).
  - **Audit of the S3 + sprig fixes (2026-12-08, independent solution-auditor; all fixed or recorded).**
    (1) IMPORTANT: the switched build felled the lot's plants BEFORE the sink could still refuse (no ground, empty
    canvas) -- felled + noRegrow is permanent. Fixed: the records are cleared only after a successful sink (red
    `p4_red_refused_sink.txt`, green `p4_green_refused_sink.txt`). (2) IMPORTANT: the two pre-pass pipelines were
    never destroyed -- fixed in cleanup(). (3) one failure flag for three lazy pipelines (a failed pre-pass would hide
    every sprig or leave canopy-shaped depth holes) -- per-pipeline flags, and the pre-pass falls back to the one lit
    pass unless BOTH of its pipelines exist. (4) only gl_Position was invariant; the outputs the cut-out discards read
    (vTex, vCard, vMaskV, vFade) are now invariant too (no pinholes from a fragment one pass keeps and the other
    drops). (5) `generated_materials` on the HTTP-thread voxel GET read the edit-layer base the main thread
    reassigns (a use-after-free risk) -- removed there; served race-free by `voxfound_preview {"count_box"}` on the
    main thread (one call per 1 m slab; the rigs use it). (6) the image test was weak -- now cropped to the viewport,
    symmetric controls (off/off AND on/on), and counts of pixels > 64: live `p4_sprig_cost_audit1_full.txt`: off->on
    7,848 and on->off 8,442 large-difference pixels vs the controls' 7,892 / 8,703 -- no defect above the scene's own
    motion; default sprig pass 27.9 ms (drift control 27.9). (7) S3 measured only 12 m above the lot -- now 60 m:
    live `p4_stress_live9_full.txt` PASS, generator plant voxels in the column 43,273 -> 0 -> 0 at +100 y.
    RECORDED, not fixed: `keep_vegetation` on the switched path skips the clear instead of REFUSING the build.
  - **The 4 ms budget, first breakdown (2026-12-08, `p4_stress_budget2_full.txt`).** S1 forest +25 y (32 chunks):
    snapshot frame 18.1 ms = copying the 32 chunk stores (17.99; the generator copy 0.01); swap frame 20.5 ms = chunk
    swaps + undo history 10.3, assemble 10.1, occupancy 0.005. And ONE 426 ms frame elsewhere in the re-stamp
    (not the snapshot or the swap) -- being located (the recorder now reports the worst frames individually).
    LOCATED (`p4_stress_budget3_full.txt`, worst frames reported individually): the 442 ms frame (+ 183 ms next) is
    `drawFrame/Light Occupancy` -- the swap bumps 32 chunks' occupancy and the renderer reduced each store on the main
    thread (~15 ms a forest chunk, 24 per frame). FIXED: (a) `lightOccupancyOf` reads a mixed block's materials
    directly through a 729-entry sample table -- equal to the old per-voxel reduction on every cube / micro word of a
    real forest chunk, 7.06 -> 1.44 ms (`FloraRuntime.LightOccupancyOfAForestChunkIsFastAndEqualsTheReference`,
    `p4_occupancy_fast.txt`, 37 occupancy tests green); (b) the re-stamp worker reduces each rebuilt chunk and the
    swap files it under the chunk's new occupancy revision; the renderer takes it at that revision (`takeReady`),
    else reduces the store as before. Live after (`p4_stress_budget4_full.txt`): worst frame 442 -> 106.6 ms.
    Remaining (live, worst frames): `VF Grass Refresh` 71.6 ms (every swapped chunk's grass rebuilt in one frame),
    the occupancy POOL packing 29 ms (24 chunks a frame: a count budget, not a time one), the swap frame 29.3 ms
    (chunks + history 17.3, assemble 11.6), the snapshot 17.7 ms (store copies) -- the next increments.
    NEXT INCREMENT (`p4_stress_budget5_full.txt`, unit `p4_budget5_unit.txt` 92 green): the SNAPSHOT is copied over
    frames (~2.5 ms of chunk copies a frame; each chunk's revision taken at its copy, so the swap's stale check covers
    it; a chunk that leaves the region mid-snapshot restarts it) -- worst snapshot frame 18 -> 3.1 ms; the occupancy
    pool packs blob POINTERS (two copies of every resident blob per repack removed) -- Light Occupancy no longer in
    the worst frames; the grass refresh is time-budgeted per chunk but STILL 75.8 ms in one frame (the cost is not
    the per-chunk rebuild -- the final whole-region upload is the suspect). Worst frame now 102.9 ms: the swap 21 ms
    (old-chunk destruction 9.8 + assemble 10.9; history / forget / marks ~0) + `drawFrame/Record` 45.3 ms (the
    renderer re-uploading the assembled lists). Next: those three.
    DEFERRED FREES (`p4_stress_budget6_full.txt`, unit `p4_budget6_unit.txt`: 257 green + the waived
    VoxFoundBridge8.PiersReachTheGroundOnALongSpan): every runtime buffer growth (grass, sprigs, faces) freed the old
    buffer after `vkDeviceWaitIdle` -- a whole GPU frame of CPU stall; now `RenderCoordinator::retireBuffer` frees it
    MAX_FRAMES_IN_FLIGHT + 1 fence waits later (teardown waits + frees the rest); the grass upload takes chunk
    pointers; the chunks a swap replaces are freed on a background task (`voxFoundChunkFree`). Live: the grass stall
    is gone from the worst frames; old-chunk destruction 9.8 -> 0.01 ms. Worst frame 111.6 ms = the ATOMIC SWAP frame
    itself (VoxFound 45.5: assemble 14.0 + ~11 not yet attributed; drawFrame/Record 50.8: the renderer re-uploading
    the swapped face / sprig lists). Snapshot worst frame 14.0 ms this run (3.1 ms the run before -- variance, not
    chased). One 72 ms frame with no engine phase above 2.2 ms (frame 976, before the re-stamp; an OS-side hitch).
  - **OWNER DECISION (2026-12-08) -- growth is controlled, not continuous.** "i am fine reserving full forest growth
    features to controlled situations and am good calling that aspect for now. i think it is ideal for a game dev to
    be able to select age of trees/plants/forests, but continuous world aging should be something that is normally
    turned off, or reserved for specific grow times (like a player sleeping) so that it doesnt affect gameplay."
    Recorded consequence for §7.5 "every frame under budget": the 4 ms per-frame budget binds SMALL runtime ticks
    (clock mode; measured 2.5-3.3 ms main-thread before this round's changes -- re-measured on the next live small
    re-stamp); a LARGE growth jump (a whole resident forest at once, e.g. +25 y over 32 chunks) is a controlled
    operation -- run under a fade / sleep / loading screen via `scripted` mode -- reported at its measured cost
    (worst frame 111.6 ms, was 442) and NOT held to 4 ms. The default growth mode stays `frozen`; age is selected
    with place_plant age / stand_age / the recipe. CLOSED for phase 4 on these terms.
  - **Rig B (seam) -- PASS LIVE (2026-12-08, `tools/flora_4_rig_seam.py`, `p4_rig_seam_live1.txt`).** FloraGrowthLab,
    Release, one launch; the oak at 60 y on the chunk 0 | 1 border (stem x 31.5); read back per chunk through
    `count_box` (generator vs player voxels). Crown on both sides (A 164,124 / B 147,776 plant voxels); the player's
    stone in A beside the trunk; a sever, a notch (0.3), +40 y: stone 512/512, A's only player voxels are those 512, B
    0, the plant changed on BOTH sides (A -> 33,485, B -> 55,725); undo: 0 player voxels in either chunk, the stone
    gone, the plant standing (A 33,665, B 55,725). SMALL-TICK BUDGET on today's code: the four re-stamps' main-thread
    max frames 2.72 / 2.66 / 2.69 / 2.72 ms -- all <= 4 ms. Caveat: `/api/flora/plant` (a species PREVIEW) returned
    0 nodes for the placed plant, so the rig severed node 1 -- with the notch that cut most of the crown, more than
    "a branch"; the seam claim does not depend on which node.
  - **AUDIT of the budget round (2026-12-08, independent solution-auditor) -- CORRECTIONS to the entries above.**
    (1) OVER-CLAIM: "small re-stamps within the 4 ms budget" (Rig B run 1) is NOT proven -- `restamp_last.max_frame_ms`
    is only the re-stamp's own snapshot / swap work (max(snapMs, swapMs)); it leaves out the renderer's re-upload
    (drawFrame/Record), the grass upload and the occupancy repack in the same or later frames (S1 shows the gap: 26
    ms by that metric vs a 111.6 ms whole frame), and the four 2.66-2.72 ms values sit at the snapshot's 2.5 ms copy
    cut-off. Rig B run 2 measures the WHOLE frame (the recorder around each step vs the idle p99). (2) the snapshot cap
    is checked only between whole-chunk copies: worst snapshot frame 3.1 ms in one run, 14.0 ms in the next -- "18 ->
    3.1 ms" was a single run (the first frame's fixed setup is not split either). (3) Rig B run 1 read once after
    sever + notch + 40 y (the growth alone changes both chunks): run 2 reads after each step and checks the sever in
    the record. Nits fixed: stale `voxFoundOccReady` entries of chunks that left the region are pruned at each swap;
    retired buffers are freed while the window is minimized (no fence wait runs there); a stale comment. Checked
    sound by the auditor: occupancy fast path equal; takeReady revision semantics; the multi-frame snapshot's
    consistency; retireBuffer's F+3 timing; the off-thread chunk free; the grass budget's termination.
  - **S4 streaming flight re-measured (2026-12-08, `p4_stress_s4r1_full.txt`).** Both flights complete; `VF Stream`
    stalls through the old-growth strip: cold worst 526 ms (p99 83), warm worst 2,305 ms (p99 439) -- the switched
    world's streaming install on the main thread, made heavy by old-growth flora volume (worse than the ~1 s recorded
    earlier). Recorded; raised to the owner as a scope question (streaming system vs flora task) at the phase-5 stop.
  - **Small-tick budget, measured honestly (Rig B runs 2-5, 2026-12-08, `p4_rig_seam_live{2,3,4,5stub}_full.txt`).**
    Every seam claim holds step by step (sever in the record 0 -> 1, notch stunts, +40 y changes both chunks, undo
    leaves no player voxel) -- but a SMALL re-stamp's worst whole frame is 28-58 ms vs an idle p99 of 22-24 ms
    (FAIL vs "+4 ms"). Located: (a) the swap handed water / grass / coarse levels the box of the whole swapped chunks
    (32 m + neighbours) -- now the bounds of the voxels that changed (renderer Record left the small steps' worst
    frames); (b) what remains is the WATER CORE's far skin: `feed_skin` 25-37 ms a frame (skin_scan ~14 + skin_fields
    7-10 ms, all 32 resident summaries rebuilt) after each re-stamp -- in a world with NO water (total_mass 0); the
    A/B with `span_edit_stub` (region edits leave the spans alone) does NOT remove it, so it is not the span edit;
    the trigger is inside the water system (summary invalidation), outside flora scope (owner 2026-12-03: "this is
    just about plants") -- raised to the owner at the phase-5 stop. The +40 y step's worst frame (58 ms) is the
    renderer's re-upload (drawFrame/Record 34 ms).
- **Phase 5 -- editor UI (2026-12-08), AT THE OWNER STOP.** `editor/FloraPanel` (Windows > Flora; `/api/ui/panel
    {"panel":"flora"}`): species list + age slider + seed / pinned / force, placement at the crosshair or typed x, z;
    the stand-age brush (a square of N m at the crosshair, or a two-corner rectangle; age range; include recorded);
    growth mode / years-per-day / advance N years with a live status line (G, re-stamp pending / held, the last
    re-stamp's chunks / voxels / worker ms / main-thread ms); inspect the plant at the crosshair (the full state) and
    a species preview at an age. Every action goes through the flora API (`VoxFoundWorld::handleFloraApi`), so the
    panel adds no flora logic. New endpoint `species` (id, form, max_lifespan_yr): red "unknown flora action" ->
    green, wired HTTP / MCP / Python, §4 table updated. Live (`tools/flora_5_panel.py`, `p5_panel_live2.txt`, capture
    `p5_panel_live2.png`): PASS -- 29 species; placement draws the oak (240 -> 52,870 plant voxels); painting the
    lab's fern patch to 200 y changes it (plants_changed 2, 3,301 -> 3,248 voxels); advance moves G by exactly 10;
    state + preview answer. Not automatable here: pressing the panel's buttons (inject_input reaches the game's input
    manager, not ImGui) -- that is the owner's try.
  - **OWNER DECISIONS (2026-12-08, phase-5 stop):** (1) the small-re-stamp hitch (28-58 ms worst frames; the water
    core's far skin rebuilding every summary after a plant change, `feed_skin` 25-37 ms) -- "Record it": left to the
    water work, measured cost recorded here; (2) the old-growth streaming stalls (`VF Stream` 0.5-2.3 s, S4) --
    "Record it": left to the streaming work. Phase 4 is closed on these terms: the flora-owned costs were reduced and
    measured (whole-forest jumps are controlled operations, decision above); the remaining spikes are recorded with
    their owning systems.
  - **OWNER (2026-12-08, end of the phase-5 stop): the panel is accepted as is** -- "the panel could use some work,
    but i dont feel like messing with it now. as long as the api is clear so we can build flora with claude/codex
    agents i dont care as much about the gui." Consequence: phase 5 CLOSED; the AGENT-FACING API is the priority --
    phase 6 adds a flora API reference for agents (endpoints, units, clamps, recipes) and points CLAUDE.md /
    AgentContext at it. Panel polish is deferred (not a phase-6 item).
- **Phase 6 -- increments (2026-12-08).**
  - **6.1** deleted `ProceduralTree.*` (the C++ port of gen_tree.py), the "procedural" flora mode + fullness (placement /
    layer / biome / recipe tunes; an old recipe's mode / fullness keys are ignored on load), the stamp's procedural
    branch, and ObjectTemplateManager's dead flora paths (decorateFlora -- no caller since D4 --, the per-type table,
    the template-footprint flora margin). 221 affected-group tests green (`p6_1_unit.txt`).
  - **6.2 forge-v2 is the ONLY flora generator.** Decisions: (a) a LEGACY recipe -- no flora block, "pool-v1", or one
    built in code -- is upgraded at apply: the species table + map come from today's resource files and the upgraded
    recipe is the world's pin (makeRecipe writes it back); a stored forge-v2 block WITHOUT its snapshot still means
    flora OFF (its plants are that snapshot); (b) missing resource files = flora OFF, never a fall-back; (c) a
    generator with no flora recipe applied plants nothing; (d) the loader no longer chooses (a definition's
    floraGenerator is logged and ignored); (e) the pool-v1 template planner, the stamp's template branch and the far
    tier's template-sized impostor path are deleted -- the `templates_g8` .voxel files stay as an optional asset cache
    (the debug preview's named-template stamp still reads them). Red (`p6_2_red.txt`, old engine + new tests):
    legacy recipes ran pool-v1 with no snapshot, the loader kept pool-v1. Green: `FloraPlan.LegacyRecipesAreUpgradedTo-
    ForgeV2`, `FloraPlan.LoaderPinsForgeV2Always`. Deleted with pool-v1: its byte-identity / pinning tests, the
    pool-v1 biomes fixture, the far forge-vs-pool cost measurement. Tests that planned flora without a recipe now
    apply one (the region chunk-equality test included -- it now pins forge-v2 terrain + flora).
    **Found by it (a real flora bug, fixed red-first):** `TerrainBiomeTest.FloraDoesNotLandOnCliffsSnowOrSeabed`
    found 11 forge-v2 AQUATICS (pondweed, water lily) in an alpine lake whose bed is the permanent snow cap (the
    aquatic layer skipped the ground gate). Decision: the snow-cap gate holds for aquatics too; a rocky (Stone)
    lakebed stays allowed (`p6_2_fix.txt` red: onSnow 11).
  - **6.3** deleted `tools/gen_tree.py`, `tools/tree_library.json`, `tools/test_tree_sharpness.py`, the Python tree
    algorithm (`tools/forge_core.py`, `tools/test_tree_forge.py`), the phase-1a parity reference generator
    (`tools/flora_parity_ref.py`; its stats stay committed evidence) and the forge's forest/hero `tier` (FloraForge,
    the CLI -- `--tier` is ignored with a warning --, `forge_library.json`). Decision: the RNG key keeps the literal
    "forest", so every plant is byte-identical (an oak baked before vs after the removal: identical cells, the header's
    command line aside). The parity tests skip the hero reference entries (a deleted capability). `tools/tree_forge.py`
    is a thin wrapper around `phyxel_floraforge` (§4). 278 Flora / Forge / Recipe / StorageLab tests green
    (`p6_3_unit.txt`), `test_voxgrid.py` 4 / 4 (its tree cases went with the Python algorithm).
  - **6.4 docs:** `docs/FloraAPI.md` -- the agent-facing reference (every action, fields / units / clamps / returns,
    how to verify in the world, recipes, limits; owner 2026-12-08: the API is the priority); CLAUDE.md's flora section
    rewritten (points agents at it); AgentContext, LodTierLedger tier 5, AssetLibrary, TerrainGenerationBiomes,
    WorldModel, README and the game-dev world skill (`phyxel_world` now teaches the flora API, not gen_tree.py)
    updated. Materials: no material changed in phase 6. `python tools/asset_index.py --validate`: clean (exit 0, 241
    templates, catalog unchanged).
  - **6.5 audit (independent solution-auditor, 2026-12-08) -- findings and fixes.** IMPORTANT, fixed red-first:
    (1) a legacy world lost its flora on its first recipe rewrite (toJson wrote a snapshot-less forge-v2 block; the
    flora save and worldforge apply round-trip the stored JSON) -> a legacy recipe without a snapshot now writes NO
    flora block; (2) the legacy upgrade was never persisted (every load re-read today's resources -- the drift the
    snapshot prevents) -> the loader writes the upgraded flora fields (species table + map snapshot) back to world.db,
    nothing else changes; makeRecipe clears floraLegacyUpgrade once it attaches a snapshot. Red (`p6_audit_red.txt`,
    old code): `FloraPlan.LegacyRecipeSurvivesARewriteWithoutItsSnapshot` (flora OFF after the rewrite),
    `FloraPlan.LoaderPersistsTheLegacyUpgrade` (empty snapshot stored) -> green (`p6_audit_green.txt`). Also fixed: the
    debug previews (one-chunk `"flora":true` and the region preview without a world recipe) apply a fresh forge-v2
    recipe (they planted nothing); tests that had gone VACUOUS (planning / stamping flora without a recipe after
    6.2) apply one -- VoxFoundMesher x4, FarTreeImpostor, TerrainGenRate.WorkerThreadsEqualOneThread, the GPU
    integration tests (23 / 23 green); the far-impostor height bound is the tallest tree on record (112.1 m, §5), not
    the old templates' 40 m (old spruce reach 43-44 m); FloraAPI.md corrected against the code (stand_age clamps and
    age_max raise, place_plant's same-spot refusal, the 0.3 x lifespan default age, preview seed 1, clear_lot, the
    debug template stamp). Nits still open (dead code, stale comments): the far tier's bucket-0 template meshes
    (TreeLodMeshRegistry), treeSpeciesFor, FarTerrainMesher's dead ternaries, stampFlora's unused templateDir,
    stale pool-v1 comments in StorageLab.h / WorldGenerator.h / LodTierLedger rows 5-6, place_plant's "pool-v1"
    refusal text, tools/tree_forge.py resolving a relative --out against the repo.
  - **FULL UNIT SUITE (2026-12-09, `p6_5_full_suite2.txt`): 4,535 passed, 13 skipped, 5 failed.** Three are the
    owner-WAIVED non-flora failures (RoadFieldSeamTest.GradedRoadsAreStepWalkableOnMountains,
    VoxFoundBridge8.PiersReachTheGroundOnALongSpan, CharacterStandingTest.TheShippedBarrowFloorIsSolidThroughTheReal-
    Loader). VoxFoundBodyRest.F55cRegionEditEqualsFullRebuild: a timing bound under full-suite load (max pass 3.107 ms
    vs 3.0; 0 mismatches) -- passes alone (max 2.595 ms, `p6_5_bodyrest_alone.txt`): load-sensitive, not flora.
    VoxFoundMesher.LodLevelsAreChunkIndependentAndScaleExactly -- **CORRECTED 2026-12-09:** first reported here as a
    chunk-visibility defect of the coarse LOD levels; that was WRONG -- the chunk-vs-region equality held at every level.
    The failing assertion was the SCALED-FACE check: the test meshed its sub-box over the full ~56 m area height, and
    PackedFace coordinates are 8-bit chunk-local (256 voxels = 32 m); forge-v2's old trees here top out past 32 m above
    the area floor (the old templates did not), so scaled faces overflowed. A test-geometry limit the engine cannot hit
    (it meshes chunk by chunk). Fixed (6.7): the sub-box is chunk-tall; all four LodLevels / MeasuredLod tests green
    (`p6_7_lod_test.txt`).
  - **6.6 nits (2026-12-09, `p6_6_nits.txt`: 195 Far / TreeLod / Flora tests green):** the far tier's dead template
    branch (bucket 0) replaced by a warning, `treeSpeciesFor` deleted, FarTerrainMesher's dead ternaries, stale pool-v1
    comments (StorageLab.h, WorldGenerator.h, TreeLodMeshRegistry.h, LodTierLedger rows 5-6), place_plant's refusal
    text, an orphaned include; `tools/tree_forge.py` resolves --out / --stats / --outdir / --batch against the caller's
    directory (smoke-tested from another directory). Left: stampFlora's now-unused templateDir parameter (a signature
    used across the engine and tests -- harmless).
  - **FINAL (2026-12-09):** the full unit suite on the binary with every phase-6 commit (`p6_final_full_suite.txt`):
    4,537 passed, 13 skipped, 3 failed = the three owner-waived non-flora tests; owner 2026-12-09: the waived failures
    and the load-only BodyRest F55c timing flake (passed in this run) count as done. Open items, recorded with their
    owning systems by owner decision: the small-re-stamp hitch (the water core's far skin), old-growth streaming stalls;
    whole-forest growth jumps are a controlled-moment operation (not held to 4 ms). Panel polish deferred (owner).
    Also: a stress run hung 15 h with the engine idle on 2026-12-07 (cause not caught); the rigs now have a hard
    deadline that dumps every thread's stack and stops the engine.
    - NOT done yet: stream tick capture (a stream job started before a tick shows its chunks at the old stage until the
      next re-stamp -- they ARE re-stamped, equality (e) holds after it), solid-only deferral near characters, far-bucket
      invalidation, the life-cycle rigs (B-D), g4 live. [later: stand-age overrides DO bump the key since 4.4]
- **Phase 3 -- increments (decisions + evidence):**
  - **3.1 growth counter G (green):** `FloraGrowthClock` (`core/voxfound/FloraGrowth.{h,cpp}`, pure): G (years), the clock
    mode's day high-water mark, a tick id; frozen / clock / scripted from the recipe's `flora.growth`; clamps with
    their reasons (advance [0, 10,000]; yearsPerDay >= 0; maxDaysPerStep >= 1 -- a bigger jump counts that many days and
    the mark moves on: dropped days are gone, not owed, logged). `WorldGenerator::floraGrowthG` -- the stamp and the far
    tier compute life at T = G (records add tOffset in 3.2). VoxFoundWorld: restored from `world_meta flora_growth` at
    the region load (with the recipe's params), saved with the world, observes the DayNightCycle day once per frame,
    applies G to the region generator (every stream job copies it). Tests `FloraGrowth.*`: the six clock tests red on a
    stub (`p3_red_growth.txt`); the stamp reads G -- under `PHYXEL_FLORA_GROWTH_STUB=1` (T = 0) G = 0 and G = 120 stamp
    identically (`p3_red_growth_stamp.txt`), green: 17.2 M voxels differ and at G = 120 the region chunk by chunk equals
    the whole (`p3_green_growth.txt`). **Not in 3.1 (phase 4 by the plan):** resident chunks and the far tier's private
    generator are not re-stamped when G moves -- a G change shows in chunks generated afterwards; the FloraSystem
    for the standalone GameShell host; the per-tick stream capture.
  - **3.2 plant records (green):** `FloraRecord` / `FloraRecordIndex` (`core/voxfound/FloraRecords.{h,cpp}`): the §3.3
    fields, keyed (planting cell, layer) or position for placed plants, JSON with the 64-bit seed as a string, a 64 m
    bucket grid for rectangle queries. world.db table `flora_plants` (placed, a, b, c, record JSON) --
    `WorldStorage::saveFloraRecord / deleteFloraRecord / loadFloraRecords`. **One life source:**
    `WorldGenerator::floraLifeOf(placement)` applies the record (seed, age0, g0, rate -- 0 when pinned --, explicit
    death at tDeath, stunting at stuntedAge, noRegrow) at T = G + tOffset; the stamp and the far tier both call it.
    Placed records join `planFlora` in the window holding their stem (forge-v2 only, layer mask respected). Generators
    hold an IMMUTABLE shared snapshot (copies on worker threads stay safe; the host republishes on change).
    VoxFoundWorld loads the records with G at the region load (malformed rows skipped and counted). Tests
    `FloraRecords.*` (`p3_red_records.txt`: the record ignored -> the dead record stays alive, pin / tOffset change
    nothing, the placed plant is missing, 0 voxels differ; `p3_green_records.txt`): a dead record turns the 107-year
    kapok dead at decay 6; pinned keeps its age when G moves 60; tOffset 15 ages only its plant; a dead record + a
    placed oak change 3.1 M voxels and the region chunk by chunk still equals the whole; records round-trip the
    flora_plants table. 143 flora / far / storage / LOD tests green. **Not in 3.2:** record mutation (the API, 3.5),
    notch / sever / fell / leaf-cluster effects on the voxels (3.4), the far tier's private generator gets records only
    at construction (phase 4 refresh).
  - **3.3 the player-edit layer (green):** `kGenSentinel` "@gen"; `encodeEditLayer(current, base, palette)` /
    `composeChunk(blob, base, basePalette)` / `generateChunkBase(gen, chunk, floraDir)` (StorageLab). ONE composition
    point: save, the stream shift, the stream swap, the load and the structure proxies all go through the pair (a
    non-resident proxy chunk's base is generated on demand). `RegionEdit::Chunk::base`: a copy of the store taken just
    before its first change (an edit, or a saved blob's load over the freshly generated chunk) -- the base each encode
    diffs against, so stream-out never regenerates a chunk on the main thread. **Decisions:** (1) only forge-v2 worlds
    save the edit layer (their plants change with time); pool-v1 keeps the full snapshot, byte-for-byte as before;
    (2) the codec names palette entry 0 (air) "" -- composeChunk maps the base's air to index 0 and renames the
    sentinel's slot "air" (the engine's material lookup takes both as air). Tests `FloraEditLayer.*`
    (`p3_edit_layer.txt`): the grep test (red: the rule applied to pre-3.3 VoxFoundWorld.cpp finds 5 calls,
    `p3_red_edit_grep.txt`); legacy blobs compose to their old meaning with or without a base; an edited chunk
    round-trips (601 B vs a 3,620 B snapshot); **equality (b)**: a kapok straddling chunks 255 | 256, chunk 255 edited
    (a dug pit) and saved at G = 0, G advanced 40 years -- the edit layer composed over the base generated at G = 40
    equals the chunk generated at G = 40 with the same edit (0 voxels differ; 169,272 changed by the advance); CONTROL:
    today's full-snapshot save differs by 165,176 (the tree frozen). Blobs 319 B vs 158 KB. 296 flora / VoxFound /
    storage / LOD tests green except main's VoxFoundBridge8.PiersReachTheGroundOnALongSpan (identical message).
    **Not in 3.3:** the generator write path (re-stamps after a stage / record change: phase 4's runtime path, the
    record mutations of 3.4 / 3.5 apply to chunks generated afterwards until then); undo / snapshots across a stage.
  - **3.4a damage through the record -- rules + model + stamp (green):** `applyFloraDamage` (`core/voxfound/FloraDamage.{h,cpp}`,
    pure): stunt / kill / notch / sever / fell / leaf on a plant's record (the implicit record for an unrecorded plant);
    herb / fungus / aquatic: any damage kills; any notch stunts, a notch at the species' notchKillFraction or a full
    ring (girdling) kills, cause "chop"; fell = felled + cut height + dead; a dead plant keeps its first death; sever /
    leaf node lists kept sorted (the plant cache key never depends on order). The model draws the recorded damage:
    `PlantRequest` severed (the node's subtree dropped, trees / shrubs), removedLeafClusters (the node's leaf sphere
    skipped), cutHeightM (felled: every cell at or above the cut cleared, any form) and the notch (a wedge on the side
    facing `dir`, +- 2 cells around its height -- ART-DIRECTION --, to the fraction of the stem diameter measured in that
    band; clamped to 0.95 so a notch alone always leaves a hinge). The stamp passes a plant's record damage into the
    request and the plant cache key. Tests `FloraDamage.*` (red on stubs: `p3_red_damage.txt`; green
    `p3_green_damage.txt`): the rule table; fell leaves only cells below 1 m; a severed branch is a strict subset;
    removed leaf clusters drop leaves and never add wood; a 0.5 notch at 1 m removes 1,696 cells, none outside the band
    or on the far side; **equality (c)**: a severed and a notched tree near the 255 | 256 border change 104,563 voxels
    and the region chunk by chunk equals the whole. 138 flora / far / LOD tests green. **Not in 3.4a (-> 3.4b / 3.5):**
    the engine entry point (`killPlant` / `damagePlant` with persistence), routing the B-key break, the chop notch /
    release and structure builds through records, falling debris from the plant's regenerated voxels.
  - **3.5 the engine-side API, Python and MCP (green):** `floraApi(context, action, params)`
    (`core/voxfound/FloraApi.{h,cpp}`, host-independent): preview, state, damage, plant, growth, place_plant, stand_age
    -- the §4 fields and returns, every clamp with its reason at the clamp. VoxFoundWorld::handleFloraApi binds it to the
    world (region generator, record index, growth clock, recipe; persisted through `flora_plants`, `world_meta recipe`
    and `flora_growth`). Wiring: `reg.on("flora_<action>")` (Application), `POST /api/flora/<action>`
    (EngineAPIServer), MCP tools `flora_preview / _state / _damage / _plant / _growth / _place_plant / _stand_age`,
    Python `phyxel.flora.<action>(**fields)`. **Decisions:** a plant "at (x, z)" = the nearest stem within 2 m
    (ART-DIRECTION picking slop); place_plant spacing = 0.9 x the species' crown radius at that age, layer 0 for tree /
    palm / succulent, 1 otherwise; stand_age is a recipe override rectangle (`flora.standAgeOverrides`, the planner
    re-derives age0 inside it, clamped to each species' maxLifespan; dead-tree items keep their dead age); a regional
    advance records every plant in the rectangle (refused over 4096 x 4096 m). Every mutating response says
    `"restamp": "phase 4"` (resident chunks show it after phase 4's generator write path). Tests `FloraApi.*`
    (`p3_green_api.txt`): echo + effect for all seven actions (set_age refused after a notch, rate clamped, kill reads
    back dead with its cause, place_plant names the blocking tree then accepts with force and joins the plan, regional
    advance writes tOffset, stand_age moves 77 plants into the range and round-trips the recipe). Live: red -- the
    pre-3.5 binary answers 404 (`p3_red_api.txt`); green -- preview / state / damage / growth on port 8471 against a
    real hazel (`p3_green_api_live.txt`). **Not done:** the standalone GameShell host's routes (`GameApiService`), the
    Python functions not run live (compiled; same function as the routes).
  - **3.4b damage routing through records + equality (d) (green):**
    - **Chop:** each swing of `voxFoundChop` records a NOTCH on the plant (fraction = the footprint columns cut through in
      the band, height above its stem ground, facing the chopper; a severed cut records fraction 1 -> dead); a
      released crown records the plant FELLED at the band (`voxFoundFloraChopRecord` -> the flora API). The voxels
      themselves stay the edit layer, consistent with the record on reload (both show the kerf / no crown).
    - **Structures:** `clear_lot` (flora API, core) records every plant whose STAGE VOXELS intersect the lot (a 2 x
      crown + 2 m pre-filter, then the plant drawn as the stamp draws it, its record's damage included) as felled at the
      ground with noRegrow, cause "structure"; StructureForge calls it through `ChunkManager::floraLotClear` (set by
      VoxFoundWorld) after its vegetation gate. **Decision:** the existing voxel clear stays (resident chunks re-stamp
      from records only in phase 4). Found on the way: a felled herb / fungus / aquatic was only killed -- it stood
      wilted on the lot until it decayed -> a fell on any form records felled (rule test extended).
    - Tests: `FloraApi.ClearLotFellsTheLotsPlantsWithNoRegrow` (red: the envelope test left 199 voxels standing,
      `p3_red_lot_envelope.txt`; the exact test still left them -- the herb rule -- then green: 10 plants felled, 0 plant
      voxels above 0.5 m over the lot, `p3_green_lot.txt`); **equality (d)** `TwoGeneratorCopiesOnTwoThreadsStampIdentically`
      (a guard: two copies with records + G stamp a region concurrently, identical; no red -- it never diverged).
    - **Not routed (recorded):** the B-key break's cut-through vs chip split (breaks stay edit-layer voxels; a chip does not
      stunt yet); falling debris from the plant's regenerated voxels (release still floods the crown); settlement
      clearing audited (`SettlementBuildService.cpp:1270-1310`): the orphaned-canopy sweep (`FloraSweep`) finds cells but
      clears none on the 1/8 m world (`cleared = 0` since D4); a settlement's buildings place through StructureForge, so
      they now go through clear_lot -- the sweep is untouched. The chop and
      clear_lot routing have no live run.
  - **Audit 3 (solution-auditor: 2 blockers, 7 should-fix, 4 nits) -- fixes:**
    1. BLOCKER flora state crossed worlds (G, records, recipe of world A applied / saved into world B) -> `voxFoundFloraReset`
       on every boot and scene save; the loaded state is keyed to the WorldStorage it came from;
    2. BLOCKER a record's damage was drawn on the plant's REGROWN generations (a felled tree regrew as a stump forever)
       -> damage applies only when `record.generation == life.generation` (`floraRequestFor`, the one request builder,
       used by the stamp and clear_lot; the far tier too); `freshForGeneration` resets an earlier generation's record
       before new damage;
    3. the API saved a stale whole recipe on every growth call -> the flora fields are MERGED into the recipe as stored
       at save time, and only when they changed;
    4. pin / rate rewrote the plant's past (pinning at G = 100 made a tree 100 years younger) -> rebased to the age now;
    5. set_age revived a naturally dead snag (no record) -> refused unless the LIFE state is alive;
    6. the chop hook took the nearest stem of any layer within 2 m -> the woody plant nearest the notch footprint's
       centroid (6 m reach);
    7. the far tier drew a felled plant as a standing snag -> a felled cut on this generation caps the far height;
    8. records / recipe / G were written at once while voxels wait for the save -> the API marks them dirty and
       `handleVoxFoundSave` writes them with the voxels (a quit without saving loses both together);
    9. equality (b) compared one chunk's codec round-trip -> the edit now takes the straddling tree's OWN voxels in
       chunk A (6,528) and the WHOLE two-chunk region at G = 40 is compared (A composed + B generated vs the region
       generated whole with the edit: 0 / 0 differ; full-snapshot control 165,176);
    10. clock mode lost each restart's days (the DayNightCycle day is not saved) -> **decision:** a session's first
        observation below the saved mark re-baselines it (a new session counts from its own day 1);
    nits: the grep test now catches any code mention (pointers, qualified calls, .hpp / .inl / .cc) with exact
    exemptions; an edited chunk always keeps its base (a loaded blob equal to the generated chunk set none); place_plant
    refuses to overwrite a placed plant without force; a shallower re-notch keeps the deepest notch's position.
    Recorded, not changed: regional advance / stand_age stay bounded (4096^2) on the main thread; the proxy path
    generates a non-resident base on the main thread; stunting of generation >= 1 (plantLifeAt applies a stunt to
    generation 0 only). Also: pin / rate on a plant that is not alive is refused (rebasing it would revive it). Reds
    (pre-fix engine, the fixes stashed): `p3_red_audit.txt` (pin / set_age / overwrite, the restart clock) and
    `p3_red_audit_generation.txt` (a bracken felled in generation 0 shows 0 plant voxels once generation 2+ is alive at
    G = 76.5); green `p3_green_audit.txt` (152 flora / far / storage / LOD tests; the regrown bracken 71 voxels). #1 / #3 / #6 / #7 / #8: fixed by code
    reading (no unit-reachable red: they need the editor host or a live world).
- **OWNER DECISION 2026-12-04 (the 2d.4 default flip):** "i dont care what happens to old test worlds with old flora.
  what we are developing now is the new standard." -> new worlds default to **forge-v2** (`kFloraNewWorldDefault`),
  accepting the measured far-tier fill-in cost (2d.4: 3.0 / 9.5 / 22 s per 128 / 256 / 512 m far tile, a background
  worker). pool-v1 byte-identity is no longer a constraint: phase 6 may remove the pool-v1 flora path outright instead
  of preserving it (an existing DB with old flora keeps loading until then).
- **Open issues:** see the owner list at the phase-0 stop (UNGROUNDED proposals).

---

## 1. Goals and scope

### 1.1 Goals (owner, 2026-11-30)

1. **Keep the tree_forge look**: space colonization, Murray's-law radii and the forge silhouettes, on the 1/8 m grid.
2. **One system.** One C++ flora generator used by streaming, the tools and the editor. `tools/gen_tree.py`,
   `engine/src/core/ProceduralTree.*`, `tools/tree_library.json` and the per-archetype code are deleted.
3. **Deterministic procedural plants** for endless streaming worlds, identical however and whenever chunks load.
4. **Age is a first-class input:** `plant = f(species, seed, age)`. Pre-grown plants at any age.
5. **Growth over time**, through a persistent growth counter that the calendar, a script, the API, or nothing at
   all can drive. Growth is optional per world and per plant.
6. **A full life cycle:** alive, stunted, dead, decaying, gone, and regrowth in the same place.
7. **Biome-driven:** species mix, stand age (young to old-growth) and age-dependent density, persisted in the world
   recipe.
8. **World-building tools:** place a plant with an age slider, paint stand age, control growth, preview. The same
   functions serve live games and development.

### 1.2 Scope: core engine only (owner)

**In scope:**
- generation;
- the plant model and ageing;
- storage;
- physics, navigation, water and rendering integration;
- these engine primitives, exposed over the API and to Python: `placePlant`, `killPlant`, `damagePlant` and growth
  control.

**Out of scope (gameplay):** harvesting and fruit picking, inventory items and player planting, crops and
farming, NPC foresters, animals eating plants. Games build these on the primitives.

### 1.3 What the system covers

**Evidence.**
- `resources/biomes.json` (8 flora layers) places forge trees and forge bushes (`forge_bush_*`, the most common
  layer items).
- It also places five plants with **no** 1/8 m template: `fern`, `bush_flower`, `shrub_flat`, `shrub_round` and
  `tree_apple`. The 1/8 m world counts them as missing and does not stamp them
  (`VoxFoundStorageLabTest.cpp:150-155`).
- Biomes are Snow, Desert, Savanna, Forest, Plains, EnchantedForest, Jungle and Tundra. The Desert biome has no
  cacti, and there are no cactus materials.

| Plant | In scope | How |
|---|---|---|
| Trees, palms, fruit trees (`tree_apple`) | Yes | Growth forms `tree`, `palm` (§2.6). Fruit clusters appear past a fruiting age (visual only, no harvest) |
| Bushes and shrubs (`forge_bush_*`, `shrub_*`) | Yes | Form `shrub` |
| Ferns, flowers | Yes | Form `herb` |
| Mushrooms | Yes | Form `fungus` |
| Cacti | Yes | Form `succulent`, with new materials |
| Water plants: reeds, cattails, water lilies, pondweed, kelp | Yes | Form `aquatic`, placed from the planned water (§3.9) |
| Riverbank trees (willow, alder) | Yes | A placement rule (§3.11) |
| Dead trees (`forge_dead_*`) | Yes, as a **state** | A real species in the `dead` state (§2.7) |
| Stumps (`tree_stump`) | Yes, derived | The base of a felled plant (§3.2) |
| Glowing plants (`enchanted_oak`, glow bushes) | Yes | Glow from the skeleton (§3.12) |
| Grass blades | No | A render-time field (F7.29 `GrassRenderPipeline`) with no identity or age. It already follows plants: a trunk stamped on grass removes the air above it, so the blades go |
| Leaf sprigs | No change | `foliageSprigs` (`Mesher.h:148-170`) derives them at mesh time from the leaf shell, so they follow growth seam-free |
| Hedges (`hedge_section`) | No | A built garden element; it belongs to structures |

**Non-goals v1.** Each of these makes a plant depend on its neighbours, on the camera, or on history, and needs its
own design check:
- competition, shade and self-thinning (density is fixed at world creation);
- seed dispersal to new cells;
- fallen logs lying on the ground created by the world itself (§2.7 explains player-made ones);
- spreading fire;
- seasonal change. The hook for it: a species colour phase as a function of the date, applied at stamp/render
  time. Nothing built now may block it;
- wind animation of static voxels;
- runtime water killing plants (draining a pond does not kill its lilies);
- raising the renderer's 32-light upload budget (§3.12).

## 2. The plant model

### 2.1 Skeleton with birth and death ages (forms `tree`, `shrub`)

Young trees carry low branches. The clear trunk forms later, as the crown base rises and the lower limbs
self-prune. One skeleton therefore serves every age:

1. **Envelope over time.** `envelope(t)` = crown top `H(t)`, crown base `B(t)` (rising with age; the mature value
   is matched to the forge's ~0.34 h; growth data in §5) and crown radius `C(t)`.
2. **Attractors** are scattered once (seeded) over the union of all the envelopes. Their density is weighted by the
   time each region spends inside the envelope, so that low regions get sapling limbs.
3. **Time steps.** Simulated time runs from 0 to the species' `maxLifespan`. At step `t`:
   - attractors inside `envelope(t)` are active;
   - step length, influence and kill distance scale with the current height `H(t)`, never the final height, and
     are floored at one 1/8 m voxel;
   - each step's iterations are capped, because colonization can oscillate (the forge relies on `max_iter`);
   - every node created at step `t` gets `birth = t`.
4. **Death of a node.** A limb attached below `B(t)` is pruned at `t`: its subtree gets `death = t`. Old-age
   dieback (§2.7) also sets death ages.
5. **The plant at age `a`** = the nodes with `birth ≤ a < death`.

`shrub` uses the same procedure with `stems ≥ 2` rooted at the ground and the crown base at the ground (no bole).

### 2.2 Radii, trunk, leaves

- **Pipe model** (Murray's law, today's `murray_n`) over the nodes alive at `a`, then mapped so that the trunk
  reaches the target radius `R(a)`.
- **Wood never shrinks:** a node's radius at `a` is the maximum over all earlier ages.
- **`r_min` = 1/16 m**, half a voxel. Today's 0.09 m is thicker than a sapling's trunk.
- **Trunk thickness is ART-DIRECTION.** The forge's `trunk_r = max(0.9, 0.075 h)` (`tree_forge.py:335`) is several
  times a real trunk. `R(a) = s × R_grounded(a)`, where `s` is a per-species stylization factor matched to today's
  forge trunks. The owner confirms or lowers `s` at the phase-1b stop.
- **Root flare** stays (art). Trunk diameter is measured above the flare, because the flare covers the first
  `max(2, 0.14 h)` m and breast height sits inside it.
- **Leaves** hang on alive nodes thinner than the leaf threshold, drawn from RNG streams forked per node path.
  Twigs that thicken drop their leaves, so leaves are **not** nested by age; only living wood is.

### 2.3 Determinism and identity

- RNG streams forked per skeleton path, for attractors, jitter, leaves, senescence and glow-light placement.
- `seed = hash(planting cell, world seed, generation)`. Today's `posHash` (`ObjectTemplateManager.cpp:522`, deleted
  in phase 6) moves into the flora code first.
- Node ids are stable per (species, seed, generatorVersion).
- Generated plants are stamped anchored on the stem base. Pool templates (`pool-v1`) keep today's `bounds/2`
  centring (`StorageLab.cpp:444`).

### 2.4 Stages

Age is continuous, but rendering is quantized into per-species stages:
- a stage boundary every 5% of maximum height;
- plus one stage per decay stage (§2.7).

A plant is re-stamped only when its stage or its record changes.

### 2.5 Lifespan

- **`maxLifespan`** (species) is the upper bound. The skeleton is grown to it, and every age is clamped to it.
- **An individual's `lifespan`** = `maxLifespan` × a hash-jittered factor in [0.6, 1.0]. The jitter range is
  ART-DIRECTION unless §5 grounds it.
- **Death age** = `lifespan` for a natural death, or the age at the kill. The living shape freezes at the death age.

### 2.6 Growth forms

All forms share §2.3–2.5, §2.7 and the whole of §3.

| Form | Skeleton | Notes |
|---|---|---|
| `tree` | §2.1–2.2 | Optional fruit clusters, gated by a fruiting age |
| `palm` | A single unbranched trunk plus frond arcs (today's `add_fronds`) | No secondary growth: constant trunk diameter |
| `shrub` | §2.1 with several stems from the ground | The forge bush presets become shrub species |
| `herb` | Parametric: fronds (palm-frond arcs) or a stalk plus a head, scaled by `H(t)` | Ferns, flowers |
| `fungus` | Stem plus cap, scaled by age | Fast, short-lived |
| `succulent` | **Columnar** (a trunk; arms past an "arm age"), **pad** (a chain of flat pads), or **barrel** (a ribbed ellipsoid) | No secondary growth. Spines live in the texture. New materials `Cactus` and `CactusPad` (CC0, `tools/fetch_cc0_textures.py`, provenance in `CC0_SOURCES.json`) |
| `aquatic` | **Emergent** (stalks from the bed, rising through and above the surface), **floating-leaved** (a rooted stem to pads on the surface), or **submerged** (upright fronds below the surface) | A depth band per species. Floating-leaved species place only in **still** water |

Small forms (`herb`, `fungus`, `aquatic`) are cheap, need no cache, and never come near the chunk margin.

### 2.7 Life cycle

```
alive ──(notch below kill fraction)──▶ stunted (alive, never grows again)
  │                                         │
  └──(lifespan reached, or killed)──────────┴──▶ dead ──▶ decay stages ──▶ gone ──▶ next generation (if regrowth on)
```

**Every state is a pure function of the species, the seed, the record and the plant's effective time `T`
(§3.4).** There is no stored timer.

- **Decay** is a function of `T − T_death`, is per species family, and is **subtractive only**: it never adds a
  voxel, so the margin and chunk independence are unaffected. The stages:
  1. leaves turn (reusing `LeafAutumn`);
  2. leaves gone;
  3. twigs gone;
  4. small limbs gone;
  5. bark weathers (new `LogWeathered` material);
  6. top snaps;
  7. the snag shortens to a stump;
  8. gone.

  Herbs, fungi and aquatic plants wilt, then are gone. A succulent collapses, then is gone.
- **Killed plants** enter `dead` with `T_death` = now. **In `frozen` mode** they show decay stage 1 (so the kill is
  visible) and stay there until growth advances.
- **Dead trees in biomes** (`forge_dead_*`) become implicit plants of a real species: dead, with years-dead hashed
  from a biome range.
- **Regrowth** is the recipe value `flora.regrowth`, **fixed when the world is created and independent of the
  growth mode**. When a plant reaches `gone`, its cell starts generation `k+1` with
  `seed = hash(cell, world seed, k+1)`, age 0, born at the moment the previous generation went.
  - Each generation's span is a pure function of its own lifespan and decay, so the generation present at any
    `T` is computable for any cell without history, and independently of other cells.
  - Records can stop it: `noRegrow` (set by structure lots, §3.2).
  - Resprouting species (e.g. hazel) start generation `k+1` from the stump at felling instead.
- **With regrowth off,** a generator plant's stand age is clamped below `lifespan` at world creation, so a new world
  never shows a gone or empty cell that the same world with regrowth on would fill.
- **A notched dead tree** loses everything above its notch at decay stage 6, as a decay step: the voxels are
  removed. **No debris is spawned by decay.** Spawning debris only when the chunk is resident would make the
  result depend on what was loaded, because resting debris is baked back into the world grid
  (`BodyRest.h:4-12`). Debris comes only from player actions (§3.2).

## 3. World integration

### 3.1 A chunk is three layers

1. Generated terrain.
2. **Plants:** from the flora plan, the plant records (§3.3) and each plant's stage at its effective time. They are
   stamped in a fixed world order, as `stampFlora` already does.
3. **The player-edit layer:** codec v3 unchanged, plus one palette sentinel name, `@gen` ("take the generated
   value"). A legacy blob has no `@gen`, so it decodes to exactly the old full-snapshot meaning.

**Two write paths.**
- **Player and tool edits** keep today's path: `applyCells` sets `edited` (`RegionEdit.cpp:429`),
  `voxFoundPaintCells` records undo, and `voxFoundLodMark` marks water spans.
- **Generator writes** (re-stamps after a stage or record change) get a **new** path that sets none of those.
  It recomposes the chunk from layers 1–3.

**One composition point.** Every encode and decode of a chunk blob goes through `encodeEditLayer` /
`composeChunk`:
- save (`handleVoxFoundSave`);
- the stream shift (`VoxFoundWorld.cpp:2481`) and the stream swap (`:2688`) into `voxFoundStreamCache`;
- load (`loadVoxFoundSaved`, where stream-cache blobs win over world.db, `:1449`);
- structure proxies (`:2369`, used at `:2158`).

`voxFoundMaterial("@gen")` is never called (`:1466`). A unit test greps the code to confirm that no
`encodeV3`/`decodeV3` call exists outside the pair.

**The edit layer** = a chunk's voxels diffed against the base it was last composed from (cached per resident
chunk, or regenerated from the plan, records and stage it was composed at). The diff runs at every encode and
before every recompose.
- Undo, snapshots and restore operate on the edit layer, so undo across a stage restores an edit, never stale
  plant voxels.
- Copy/paste is a player action and copies voxels as edits.
- A player voxel equal to the base becomes `@gen` (documented edge).

### 3.2 Damage and removal go through the plant's record

| Path | Today | With this plan |
|---|---|---|
| Breaking wood (B key, blasts) | edit-layer air | Two cases, by whether the break **cuts through** the owning segment (nearest alive segment) at that point. **Through:** the segment's whole cross-section there is gone, which is always the case for twigs and branches one voxel thick; the segment is severed in the record and the part beyond it falls as debris bodies (a player action). **A chip:** part of a thicker segment is gone. It is an ordinary edit-layer removal, and the plant is recorded **stunted** (a wound stops growth, like a notch), so the positional chip stays valid |
| Breaking leaves | edit-layer air | The owning node's leaf cluster id is removed in the record, so the hole follows growth |
| Breaking any voxel of a herb, fungus or aquatic plant | edit-layer air | The plant is killed |
| Half-chop: a `voxFoundChop` notch (`VoxFoundWorld.cpp:3043`) | voxels only | The record stores the notch (height, direction, depth as a fraction of trunk cross-section). Any notch → `stunted`. Depth ≥ the species **kill fraction** (ART-DIRECTION), or a full ring (girdling, the grounded rule) → `dead`, cause `chop` |
| Chop release | 26-connected Log+Leaf flood released as bodies, capped at 32 m (`:3192`) | The root is severed (felled record, `cut_height` kept for the stump). The bodies come from the plant's own regenerated voxels, not a flood |
| Structure build on the 1/8 m world (`StructureForge.cpp:904-937`: a ±16 m voxel flood with a 60,000-cell cap that floods through interlocked crowns and never identifies a plant; the placed-object gate at `:745` is skipped when switched, `:754`) | air | Replaced by record-based removal: plants whose stage voxels intersect the lot are recorded felled with `noRegrow`. `keep_vegetation` still refuses |
| Settlement clearing (`FloraSweep`, `SettlementBuildService.cpp:1308`) | cube grid only | Audited in phase 3; moved to records if it touches the 1/8 m world |
| Any other cause (spells, scripts, future fire or water) | none | `killPlant(pos, cause)` / `damagePlant(pos, {stunt \| kill \| notch \| sever \| fell})`: one engine entry point (API + Python) |

- **Debris from player actions is persistent.** It bakes back into the world (`BodyRest`) as edit-layer voxels.
  Baked debris never stunts plants: stunting is triggered only by an explicit placement edit.
- **Stunting by builds:** a player placement inside a plant's **next-stage** envelope stunts it. The plant is found
  through the plan and the record index, never by a cross-chunk scan.
- **Any record change** (sever, fell, stunt, kill, set-age, regional advance, stand-age paint, placement)
  re-stamps every resident chunk the plant touches, in one batch, through the generator write path.

### 3.3 Plant records

A world.db table `flora_plants`, keyed by (planting cell, flora layer); placed plants are keyed by position.
A record exists only for a plant that differs from the plan:

```
{ species, seed, generation, age0, g0, rate, pinned, tOffset,
  state (alive | stunted | dead), T_death, death_cause, noRegrow,
  notch {height, dir, fraction}, felled, cut_height,
  severed[], removed_leaf_clusters[], stunted_stage, placed }
```

- Unrecorded generator plants are implicit.
- Records are loaded into an in-memory spatial index, queried by world rectangle.
- Precedent: the structure registry (`world_meta voxfound_structures`).

### 3.4 Growth time

**Evidence.**
- There are two unrelated day counters, and neither is saved:
  - `DayNightCycle::m_dayNumber` increments on the midnight wrap (`DayNightCycle.h:97`), **decrements** when time is
    wound back (`DayNightCycle.cpp:35-37`), and can be set to any value by the API (`Application.cpp:17206`);
  - `Core::WorldClock::m_totalDays` is an editor member only (`Application.h:529`).
- The standalone game has the DayNightCycle (`GameApiService.cpp` uses it) but no WorldClock.

**Decision: one persistent growth counter `G` (years), saved in `world_meta flora_growth`.**

- **A plant's effective time** `T = G + tOffset` (`tOffset` from its record, 0 if none).
- **Age** = `clamp(age0 + rate × (T − g0), 0, death age)`, where:
  - `age0` = the stand-age field (§3.5) for generator plants, or the slider value for placed ones;
  - `g0` = 0 for generator plants, or the `T` at placement.
- **Decay and generations** are computed from `T` as well, so every time-based quantity moves together.

**What drives `G`** is the recipe's `flora.growth.mode`:

| Mode | `G` advances | Use |
|---|---|---|
| `frozen` (**default**) | only on an explicit API/Python call | world-building, authored levels, static worlds |
| `clock` | by `yearsPerDay` × each **new** day: `G` advances only when the DayNightCycle day counter exceeds the **highest day seen** (a high-water mark persisted in `flora_growth.lastDay`). Winding time back and replaying it never counts twice. A jump (an API set, or a rest/time-skip) counts up to `maxDaysPerStep` (default 3,650); a bigger jump is logged and clamped | living worlds |
| `scripted` | only when game code, Python or the API calls `advanceGrowth(years)` | spells, cut-scenes, editor time-lapse |

**Who observes the day counter.** The DayNightCycle is owned by `RenderCoordinator` (`Application.cpp:17202`; the
standalone reaches the same one, `GameApiService.cpp:514`). A new engine-core `FloraSystem` (in
`engine/src/core/voxfound/`) is updated once per frame by both hosts — the editor's `Application` and the
standalone `GameShell` — and given the day number through a read-only accessor. Flora never owns or advances the
calendar; this is engine plumbing, not gameplay.

**The mode changes only what moves `G`.** At the same `G`, every mode shows the same world, so switching mode never
needs a re-stamp.

**Per-plant overrides** (record):
- `pinned` (rate 0);
- `rate`;
- `set_age`, which rewrites `age0` and `g0`. It is **refused** for a plant with recorded damage, a notch or a
  non-alive state, because it would make the plant younger than its damage.

**Regional advance** `advanceGrowth(years, rectangle)` adds `years` to `tOffset` for every plant in the rectangle,
recording implicit plants as needed. Dead, decaying and regrowing plants advance correctly, since everything keys
on `T`.

**Ticks and threads.**
- Every change of `G` or of a `tOffset` is a **tick**, with an id.
- Streaming jobs record the tick id they generated with. The background stream job captures its generator at
  start (`:2577-2597`) and swaps later (`:2675`). If the tick advanced in between, the incoming chunks' changed
  plants are re-stamped before the swap is shown.
- **Re-stamps are atomic per plant:** every resident chunk the plant touches, up to ~27, in one frame. The
  per-frame budget counts whole plants.
- A plant whose changed **solid** voxels would overlap a character is deferred. Passable voxels never defer
  (§3.10).
- A re-stamp triggers the refreshes an edit triggers: physics occupancy, the navigation inputs, the light
  occupancy, and the coarse LOD levels (the F7.6d dirty path).

### 3.5 Stand age and spacing

- **Stand-age field:** low-frequency noise of world position, mapped into each biome's `[ageMin, ageMax]`.
  - Author-painted override rectangles are persisted in the recipe.
  - Understory layers have their own range (an old forest still has young ferns).
  - A generator plant's `age0` = the field, jittered by its hash (clamped per §2.7 when regrowth is off).
- **Symmetric age-dependent spacing.** Today each cell uses its own radius (`WorldGenerator.cpp:1708-1716`).
  - With radii varying by position, cells A and B compete when their distance ≤ `max(R_A, R_B)`, each radius
    evaluated from the continuous field at that cell's own position.
  - The search window is the global maximum radius.
  - The logic lives in a new flora file that `floraCellLayer` calls, which keeps `WorldGenerator.cpp` edits small
    (§8).
- **Only `forge-v2` worlds use any of this.** `floraCellLayer` branches on the recipe's generator version, so a
  `pool-v1` world places exactly what it does today.

### 3.6 Far tiers

- **Impostor cards** already take per-instance `height`/`canopyR` (`FarTerrainTypes.h:54-55`), but they are filled
  from per-species constants (`FarTerrainMesher.cpp:430-431`). They will take them from the plant's envelope at its
  stage.
- **Life state is visible far away.** A dead or decayed tree uses the existing bare shape class (shape class 3,
  `FarTerrainTypes.h`). A gone plant has no instance, and a regrown one shows its new generation.
- **Far meshes** (one unscaled mesh per species today, `far_tree_mesh.vert:39`) become a library per species ×
  bucket. The buckets are young, mid, mature, old and dead-bare. Each is scaled per instance: Y by the height
  ratio, XZ by the crown ratio. **`far_tree_mesh_shadow.vert`** gets the same scaling.
- **The key widens.** The species id is 6 bits, and draw runs sort by it (`FarTerrainMesher.cpp:436-452`), so the
  run key becomes (species, bucket).
- **Far-tile rebuilds** happen only when a plant inside crosses a far-visible bucket (age bucket, life state, gone
  or regrown).
- **Process:**
  - shader changes run `build_shaders.bat`, and the `.spv` and shader manifest are committed;
  - `docs/LodTierLedger.md` is updated in the same commit;
  - shape match is measured as silhouette overlap at the handoff distance for 20 trees, against the pool-v1
    baseline.

### 3.7 Margin

- **Hardcoded today:** 24 m appears at the default argument (`StorageLab.h:114`), the call that relies on it
  (`VoxFoundWorld.cpp:1211`), `StorageLab.cpp:493`, `VoxFoundWorld.cpp:2591`, and five test calls.
- **Decision:** all of these call `floraMarginMeters(recipe)`.
  - It returns the largest stem-to-crown-edge distance at `maxLifespan` over the recipe's species, measured from
    the stem, not as bbox half-width.
  - The hard cap is 32 m. A species above the cap is refused loudly at load, with the reason written at the check.
- **Cost:** going from 24 to 32 m is 1.44× the planning window, measured in phase 2.

### 3.8 Recipe

- **Already persisted:** flora mode, fullness, density, spacing and layers (`WorldRecipe.h:35-40`).
- **Added:**
  - the species table (generator parameters, growth curves, the `tree_growth.json` version);
  - per-biome and per-layer stand-age ranges, and painted overrides;
  - `flora.growth {mode, yearsPerDay, maxDaysPerStep}`;
  - `flora.regrowth`;
  - `floraGenerator` (`pool-v1 | forge-v2`).
- **`fromJson` defaults a missing `floraGenerator` to `pool-v1`.** New worlds write `forge-v2` explicitly.
- **Precedence over the existing `floraMode` (`"pool"` | `"procedural"`, `WorldRecipe.h:35`):**
  - in a `forge-v2` world `floraMode` is **ignored**: every flora item (template names included) resolves to a
    species and is generated;
  - in a `pool-v1` world `floraMode` keeps today's meaning exactly (`"procedural"` items stay skipped, as
    `StorageLab.cpp:426` does today).
- **A `pool-v1` world** keeps static templates, no ageing and full-snapshot blobs, and stays byte-identical.

### 3.9 Water: plants read the planned water through one adapter

**Evidence.**
- `WorldGenerator::waterSpanAt` is "THE AUTHORITATIVE WATER QUERY" (`WorldGenerator.h:236`). Its batch form,
  `waterSpansForBlock` (`WorldGenerator.cpp:959-1030`), reads the hydrology bake and the carved rivers.
- **Fine ponds (`finePondAt`, `WorldGenerator.h:320`) have no production caller.** Their only caller is
  `tests/core/FinePondTest.cpp`, so in a game they hold no water. Flora ignores them: an aquatic plant must never
  stand in a dry hollow.
- `waterSpansForBlock` exists because a single column costs **3.4 ms**. Its padding (`kWaterBlockMargin`, a fixed
  256, `WorldGenerator.cpp:957`) is load-bearing for seam-free shorelines (`WorldGenerator.h:252-273`).
- `WaterSpan` holds only `bottomY` / `topY` (`WaterOccupancy.h:29-39`). The river/still distinction exists only
  inside the function (`river[i] = cs.riverOrder >= 3`, `WorldGenerator.cpp:1011`).
- Today's land gate is `col.surfaceY < seaLevelY` (`WorldGenerator.cpp:1673`) plus the baked-lake check
  (`:1686-1689`).
- `HydrologyMap` itself is built from the sea level (`HydrologyMap.cpp:27-35`).
- The owner: water is being reworked, and a global sea level must not survive it.

**Decision.** Flora reads water through exactly one block query and nothing else. It never reads `seaLevelY`,
`kSeaLevelY`, `HydrologyMap` or the runtime water:

```
plannedWaterForBlock(minX, minZ, w, d) → per column { hasWater, surfaceY, depth, kind: still | flowing,
                                                      distanceToWater (m, ≤ kFloraWaterReach) }
```

- **Implemented today over `waterSpansForBlock`**, covering lakes, rivers and seas, and whatever `waterSpanAt`
  answers for heightmap and Flat worlds.
  - **`kind`:** `waterSpansForBlock` gains an optional output, a per-column `flowing` flag. It is the `river[i]`
    array the function already computes, so the result is identical for every existing caller.
  - **`distanceToWater`:** computed inside the requested block. The adapter **enlarges the requested block** by
    `kFloraWaterReach` on every side; `kWaterBlockMargin` is untouched. `kFloraWaterReach` (default 16 m, clamped
    ≤ 24 m at the definition, with the reason) bounds the search. A 32 m chunk + 32 m flora margin + 16 m reach is
    a 128 m block, inside the column-cache limit (`WorldGenerator.h:559`).
  - One block query runs per flora planning window, cached by the window, so per-plant calls are free.
- **This adapter is the single seam.** Sea level still exists **inside** today's water code; the adapter does not
  pretend otherwise. When the water rework removes it, only the adapter changes, and the recipe's generator
  version decides whether existing worlds' flora moves.
- **Planned, not runtime.** Plants follow the planned water, so their appearance stays a function of world
  position and persistent state.
- **Land plants:** none where `hasWater`. This replaces the `seaLevelY` gate and the baked-lake gate, for
  `forge-v2` worlds only.
- **Known limit:** outside the hydrology bake region (`WorldGenerator.cpp:133`), the adapter answers whatever
  `waterSpanAt` answers there. Recorded, not solved here.

**Water and plant voxels: aquatic plants displace water in their own cells (v1, recorded limit).**
- The water core takes its solidity from the **light occupancy** (`editor/src/Application.cpp:429-445`,
  `lightOccupancy()->stateAtMicro`, used at `WaterCoreManager.cpp:326,391`). That pool carries no material, and
  the old fluid code refuses fluid in any non-open voxel (`WorldFluid.h:43,52`).
- Letting water fill plant cells would need the occupancy pool split, which is out of scope (§3.10).
- **Decision:** aquatic plant voxels are solid **to water** in v1. The visible effect is small:
  - stems are one voxel wide;
  - lily pads sit on top of their own cell;
  - submerged fronds are inside the water volume.
- **Rig E measures it:** water is missing only in plant cells, and the planned-water rim check still reports
  `rim_leaks == 0` (`water_validate`).
- `waterPermeable` (water fills a plant's cells) is handed to the water-rework owner as a requirement, not built
  here.

### 3.10 Passable plant matter: two predicates, not one

**Evidence.** Every consumer treats any non-air voxel as solid:
- CPU physics occupancy: `OccupancyFromStore.h:5`;
- CPU bodies: `BodySim.cpp:86`, `GridView::solid = mat != 0`;
- GPU bodies: `voxfound_bodies.comp`;
- navigation (`NavGraph.cpp`), in three places:
  - cube classification via `getVoxelTypeAt` (`:41-44`), where a full 1 m block is Solid before any micro
    sampling;
  - the switched world's micro read `r->voxel(micro) != 0` (`:48-49`);
  - `NavGraph::hasVoxel` via `hasVoxelAt` (`:71`);
- the CPU occupancy emits a uniform full block as one 1 m box (`OccupancyFromStore.h:3-5`);
- the light occupancy (`LightOccupancyFromStore.h`), which is the same micro pool GPU debris particles collide
  against (`occupancy.glsl`, `solver_voxel.comp`, `GpuParticlePhysics.cpp:1370`);
- `hasVoxelAt` (~47 call sites: raycasts, picking, terrain height).

**Decision: materials gain two flags, and consumers pick the predicate they mean.**
- **`passable`: "does not collide".** Used by:
  - CPU physics occupancy (`OccupancyFromStore`), and therefore SpawnGate, which goes through it
    (`NPCManager.cpp:80-85`);
  - CPU and GPU **bodies** (`BodySim`, `voxfound_bodies.comp`), so a felled tree does not snag on a neighbour's
    leaves;
  - navigation, in **all three** NavGraph paths: the cube classification counts only colliding voxels (a block
    full of leaves is Empty, not Solid), the micro read uses `collides(material)`, and `hasVoxel` uses a new
    `collidesAt`;
  - the CPU occupancy's **uniform-block** path: a uniform passable block emits no box.

  One shared table, `collidesTable(palette)` (the same shape as `emitterMaterials`), is read by every one of these,
  so they cannot disagree.
- **"Exists"** (any non-air) stays as today for raycasts and picking (`hasVoxelAt`), so leaves can still be
  targeted and broken; for rendering and the mesher; and for the **light occupancy**, so leaves still cast shade.
- **Accepted v1 limit:** GPU debris particles share the light occupancy pool, so small debris can rest on leaves.
  Splitting that pool is a change to the debris solver, which must pass `tools/debris_settle_bench.py`. It is out
  of scope here and recorded.
- **Passable materials:** leaves (`Leaf*`), herb, fungus and aquatic materials, and a new `Twig` wood material for
  segments below a radius threshold (same texture as the species log).
- **Stay solid:** trunks and limbs (`Log*`, `enchanted_log`, `LogWeathered`), `Cactus`, `CactusPad`.

**Replace material-name prefixes with a category.** Plants are identified by `rfind("Log")` / `rfind("Leaf")` in
at least these places:
- `VoxFoundWorld.cpp:3047-48` (chop) — chopping an enchanted oak today returns only `leaf:true` (`:3072`),
  because `enchanted_log` matches neither prefix;
- `:952` (the tree-cell test used by DamageSystem);
- `:1881` (structure seating);
- `SettlementBuildService.cpp:207`;
- `Application.cpp:8557` and `:9774-76`;
- `TemplateLodChain.cpp:52`;
- `CoherentFragmentManager.cpp:178`.

The implementer re-greps (`rfind("Log"`, `rfind("Leaf"`, `"Log"`, `"Leaf"` string tests) before writing the grep
test; any further site found is converted too.

`materials.json` gains `flora: wood | twig | leaf | herb | fungus | aquatic | succulent`. Every one of those sites
moves to the category, and a grep test prevents new prefix checks.

### 3.11 Where a species may grow

Each species declares rules, all evaluated from world position and the generator:
- surface materials;
- slope range;
- altitude band relative to the generator's treeline and snowline;
- water relation, from §3.9: land only, a distance-to-water band, a depth band (aquatic), and still or flowing.

**The defaults keep today's gate SET:** no land plant on water (now via the adapter), on `Stone` cliffs, on alpine
`Snow`, on river beds or on roads (`WorldGenerator.cpp:1677-1683`).

`forge-v2` placement is **allowed to differ** from `pool-v1`, by design: symmetric spacing changes which cells win,
and the adapter replaces the sea-level gate. Two tests pin it instead:
- **`pool-v1` byte-identity** (§3.8);
- **a gate invariant on a real region:** no land plant stands on a water, cliff, snow, river-bed or road column,
  for every plant in a 3×3-chunk Perlin region.

Shade tolerance is excluded (§1.3).

### 3.12 Glowing plants

**Today, measured on this branch:**
- `enchanted_log` is a masked-emissive material (`emissiveStrength` 1.5), drawn by `voxel.frag`: bark lit
  normally, cracks glowing.
- `emitterMaterials` treats any emissive material as an emitter (`EmissiveLights.cpp:15`), and
  `emissiveLightsOfChunk` makes one point light for every 1 m block holding any emitting voxel
  (`EmissiveLights.cpp:58-95`), ignoring the mask.
- The 1/8 m `forge_enchanted_oak` puts `enchanted_log` in **at least 488 distinct 1 m blocks** (241 for `_s`),
  so about 500 lights per tree.
- The renderer uploads the **32 most relevant point lights per frame** (`MAX_POINT_LIGHTS`, `Light.h:10`), chosen
  in `LightManager::getGPUData` (partial sort).
- `RenderCoordinator.cpp:1180-1188` removes and re-adds every emissive light whenever the set's hash changes, so the
  lights get new ids each time.
- Block light no longer exists (`LightingPipeline.md` §0 row H).

**Decision.**
- **Glow is a species property:** colour, strength, and which part glows.
- **Plants use a flora-owned glowing bark material, `enchanted_bark`** (flora category `wood`, flag `floraGlow`).
  The building material `enchanted_log` keeps today's per-block light, so player-placed or built enchanted logs
  are unchanged.
- **The per-block emitter scan skips `floraGlow` materials.** Chopped `enchanted_bark` debris therefore emits
  nothing, which is documented.
- **Flora lights are registered per plant id, not per chunk.** A plant straddling chunks registers exactly once.
  At most `glow.maxLights` per plant (default 4), placed on the major limb clusters by the plant's own RNG stream,
  with intensity scaled by age and life state (fading through decay, gone when the plant is gone).
- **Lights keep stable ids.** A stage change **updates** the light (position, intensity) through
  `LightManager::updatePointLight` (`LightManager.h:38`) instead of removing and re-adding it. Flora lights go
  through their own registration path, not through the emissive-scan set that `RenderCoordinator.cpp:1180-1188`
  rebuilds.
- **Out of scope, recorded:** the 32-light budget. Glowing forests need the renderer to handle more lights.

## 4. Authoring and API

- **`placePlant`** (any form): writes a record `{placed, species, seed, age0 = slider, g0 = T, rate, pinned}`.
  It is refused, with the blocking plant's position in the response, within the species' spacing of a plant in the
  same layer, unless `force`.
- **Paint stand age:** stores an override rectangle in the recipe. Implicit plants inside it re-derive `age0`;
  recorded plants are untouched unless `include_recorded`.
- **Growth controls:** mode, rate, advance (whole world or a rectangle), and per-plant pin, rate and set-age.
- **`phyxel_floraforge` CLI:** a new `add_executable` in the root `CMakeLists.txt` that writes `.voxel` plus JSON
  stats. `tools/tree_forge.py` becomes a thin wrapper around it.
- **Wiring for each endpoint:**
  - a handler registered with `reg.on("…")` like `flora_plan` (`Application.cpp:16520`), or inside a
    `dispatchXxxAPICommand` (MSVC's nesting limit);
  - a route in `EngineAPIServer.cpp` (cf. `:5062`);
  - a tool in `scripts/mcp/phyxel_mcp_server.py`;
  - the same functions exposed to Python.

| Endpoint | Fields (units; omitted = unchanged) | Returns |
|---|---|---|
| `POST /api/flora/preview` | `species`, `seed`, `age` (years), `state`, `years_dead` | height, crown radius, trunk diameter (m); node count; voxel count; stage; generator version |
| `POST /api/flora/place_plant` | `species`, `age` (years), `x`,`z` (m), `seed` (omitted = hashed), `rate`, `pinned`, `force` | the stored record, or the blocking plant |
| `POST /api/flora/stand_age` | rectangle `x0,z0,x1,z1` (m), `age_min`,`age_max` (years), `include_recorded` | plants affected, before → after |
| `POST /api/flora/state` | `x`,`z` (m) | form, species, seed, generation, age0, g0, rate, pinned, tOffset, `T`, current age, stage, **life state, decay stage**, cause, felled, cut height, severed count, stunted stage, noRegrow |
| `POST /api/flora/plant` | `x`,`z` (m) + any of `set_age` (years), `rate`, `pinned` | the record after, or the refusal reason |
| `POST /api/flora/growth` | `mode`, `years_per_day`, `advance_years`, optional rectangle | mode, rate, `G` after, plants that changed stage (applied / queued) |
| `POST /api/flora/species` (phase 5) | none | every species in the world's table, in table order: id, form, `max_lifespan_yr` (the editor's species list and age-slider range) |
| `POST /api/flora/damage` | `x`,`z` (m), `kind` (`stunt`/`kill`/`notch`/`sever`/`fell`), `cause`, `notch_fraction` (0–1), `height` (m) | life state before → after, the record after, decay stage |

**Clamps,** each with its reason written at the clamp:
- `age` and `set_age` to [0, `maxLifespan`];
- `rate` to [0, 100];
- `advance_years` to [0, 10,000] per call: a negative value would make plants younger than their damage, and a
  larger one changes nothing because ages clamp;
- `years_per_day` ≥ 0;
- `maxDaysPerStep` ≥ 1;
- `kFloraWaterReach` ≤ the water block padding;
- species crown reach ≤ the 32 m margin cap;
- attractors ≤ cap (cost grows with attractors × nodes);
- whole plants re-stamped per frame ≤ budget.

## 5. Grounded growth data — phase 0

**First research pass (2026-11-30): mostly UNGROUNDED.** Chapman-Richards parameters are not published per species;
they are fitted to yield tables or site-index curves. Grounded so far:
- **Coast redwood** (USDA Silvics of North America): dominants 30.5–45.7 m at 50 yr and 50.3–67.1 m at 100 yr; height
  growth fastest to ~35 yr; oldest ~2,200 yr; tallest measured 112.1 m.
- **Sugar maple** (Silvics; the `autumn` proxy): ~30 cm/yr for the first 30–40 yr; negligible after 140–150 yr;
  mature 27–37 m, 76–91 cm DBH; stands 300–400 yr; record crown spread 20.1 m.
- **Balsam fir** (Silvics): ≥25 cm DBH in ~50 yr when vigorous; maximum age ~200 yr; typically 12–18 m.

| Item | Source | Method |
|---|---|---|
| Height and DBH vs age; stems/ha by age; crown ratio vs age | Digitised yield tables (R `ForestElementsR`: Wiedemann Scots pine, Assmann-Franz Norway spruce, oak); UK Forestry Commission Booklet 34 (Hamilton & Christie 1971: oak, birch, pine, spruce, fir); Silvics anchor points | Fit Chapman-Richards `H = Hmax(1−e^(−kt))^p` to published points; record residuals; label "fit to published points" |
| Height vs DBH; crown radius vs DBH | **Tallo** (Jucker et al. 2022, Global Change Biology); Evans et al. 2015 (Scientific Data); Schmucker et al. 2022 (oak) | Per-species power-law fits; record n and residuals |
| Lifespan; dieback onset; snag persistence and fall; girdling as a cause of death | Silvics; ancient-tree guidance (Woodland Trust / Ancient Tree Forum); forestry snag-dynamics studies; arboriculture references | Quote; mark ART-DIRECTION where no source exists |
| Tropical and arid species | World Agroforestry *Agroforestree* PDFs (Cocos, Vachellia tortilis, Ceiba); FAO EcoCrop | Read the PDFs, not search snippets |
| Understory | hazel (*Corylus avellana*); apple (*Malus domestica*: height, age at first fruit); bracken / male fern frond length vs age; flower and fungus mature size and lifespan | Same flags |
| Cacti | saguaro (*Carnegiea gigantea*: height vs age, age at first arms; US NPS Saguaro NP); prickly pear (*Opuntia*) pads; barrel cactus (*Ferocactus*) | Same flags |
| Water plants | common reed (*Phragmites australis*), cattail (*Typha latifolia*), white water lily (*Nymphaea alba*), pondweed (*Potamogeton*), giant kelp (*Macrocystis pyrifera*): depth bands, mature size; willow/alder distance to water | Same flags |
| Always ART-DIRECTION | trunk stylization `s`; lifespan jitter (unless grounded); partial-notch kill fraction; glow colour, strength and light count; enchanted/fantasy species' departures from their base species | Owner-approved |

Notes:
- Palms and cacti have no secondary growth.
- European site-index tables use base age 100 and Silvics uses 50; never mix them.
- Fir: *Abies alba* fits a European look better, but only *A. balsamea* has Silvics data so far.

**Output:** `tools/tree_growth_data.py` writes `resources/tree_growth.json`. For each species it records the
parameters, residuals, n, a source per number, and a flag (GROUNDED / UNGROUNDED / ART-DIRECTION). The
grounding-auditor audits it. Every value still UNGROUNDED is dropped or explicitly accepted by the owner. The
margin (§3.7) is finalised from this file.

## 6. Phases

**Every phase:**
- red test shown failing first, then green;
- solution-auditor on every "works" claim;
- evidence captured after the code it certifies;
- Release for anything live or timed;
- builds via the `build_project` MCP tool;
- docs updated in the same commit.

New engine sources go in `engine/src/core/voxfound/` (globbed with `CONFIGURE_DEPENDS`; a new file may still need a
second build). Unit tests go in `tests/core/`.

| # | Delivers | Exit criteria (tests in §7) | Owner stop |
|---|---|---|---|
| 0 | `tools/tree_growth_data.py`, `resources/tree_growth.json` | Grounding-auditor pass | **Yes:** accept or reject every UNGROUNDED / ART-DIRECTION value |
| 1a | Faithful C++ port of today's forge (no age), `phyxel_floraforge` CLI, spatial hash, single-flight shared cache | Statistical parity with the Python per species; every voxel connected to the root; cost go/no-go (§9) | Only if the go/no-go fails |
| 1b | The plant model (§2): envelope over time, birth/death ages, monotone pipe radii, `R(a)`, path RNG, stages, lifespan, the **life-state and decay-stage functions**, and every growth form's skeleton including `succulent` and `aquatic` | Age invariants; life-state invariants (as pure functions); every form generates | **Yes:** the look side by side with `templates_g8` at one pose; leaf size (1- vs 2-cell, with face count/FPS); trunk factor `s`; the decay stages |
| 2a | Recipe (`floraGenerator` pin, species table, stand age, regrowth flag); symmetric spacing; procedural stamping on the 1/8 m world (stem-anchored); margin function; dead trees as a state; cacti in the Desert biome; new materials | Equality (a); `pool-v1` byte-identical; gate invariant; the "missing" count goes from >0 to 0 | No |
| 2b | Material categories + `passable` predicate wired into every consumer in §3.10; prefix checks replaced | Rig F; grep test for prefixes | No |
| 2c | `plannedWaterForBlock` adapter incl. the `flowing` output of `waterSpansForBlock`; aquatic placement; placement rules (§3.11) | Rig E | No |
| 2d | Far tiers per plant (sizes, buckets, life state); flora glow (`enchanted_bark`, per-plant lights through their own registration path) | Far size test; glow g1–g3 | No |
| 3 | Records + index; `@gen` edit layer and the single composition point; generator write path; the damage/removal table (§3.2) incl. notch, chop, `killPlant`/`damagePlant`, StructureForge with `noRegrow`; growth counter `G` and the recipe `growth` block; **the engine-side API and Python functions of §4** | Equality (b)(c)(d); legacy blobs unchanged; encode/decode grep test; API echo tests | No |
| 4 | Runtime growth: the three modes and the day-counter delta rule, `tOffset` regional advance, ticks and stream tick capture, per-plant atomic re-stamps, budget, solid-only deferral, refresh paths, far-bucket invalidation, the runtime life cycle (death, decay, regrowth, resprouting, notch removal) | Rigs A, B, C, D live; equality (e); glow g4; stress | No |
| 5 | Editor UI: age-slider placement, stand-age brush, growth controls, preview panel | Live placement and painting | **Yes:** try the editor UI |
| 6 | Delete `gen_tree.py`, `ProceduralTree.*`, `tree_library.json`, `tier`, the dead flora paths in `ObjectTemplateManager`; `templates_g8` plants become an optional cache | Full build + tests green; `asset_index.py --validate` clean; CLAUDE.md, AgentContext, LodTierLedger, materials docs updated | No |

Phases 0–2 deliver pre-grown, biome-driven, walkable flora (including water plants and cacti) without waiting on
storage or growth.

## 7. Tests

### 7.1 Equality
Extend `VoxFoundStorageLab.RegionChunksEqualTheRegionGeneratedWhole` (F2.8):
- (a) generated plants of every form at mixed ages and life states;
- (b) a growth advance where one chunk of a straddling tree has been edited;
- (c) a severed branch and a notched tree;
- (d) two generator copies on two threads produce identical plants;
- (e) a chunk streamed in after a tick shows the same stage as its resident neighbour.

### 7.2 Model invariants
- **Wood:** living wood at age a is present at b > a unless its node died. Wood radius is non-decreasing.
- **Size:** height within tolerance of `H(a)`; trunk above the flare within tolerance of `R(a)`; the crown inside
  `envelope(a)`.
- **Connectivity:** every voxel connects to the root.
- **Shape:** a sapling has branches; a mature tree has a clear trunk up to about `B(a)`.
- **Decay:** subtractive at every stage, so the voxels at stage k+1 are a subset of those at stage k.
- **Generations:** the generation present at `T` is the same whether computed directly or by stepping.

### 7.3 Red tests (shown failing first)
- (b) under full-snapshot blobs: "chunk (c) voxel (x,y,z) whole Log chunk air".
- Undo across a stage restores plant voxels as edits on today's path.
- Missing understory: the storage-lab `missing` count > 0 today.
- Far size vs near stamp under per-species constants.
- Glow: an enchanted oak registers ~500 lights today.
- Passable: the stamped bush blocks a character today (the only understory plant that is stamped today).
- Water: no aquatic plant exists today. Also: the `flowing` flag is not available to callers today (lilies
  cannot be kept out of rivers).
- Chop: chopping an `enchanted_oak` returns only `leaf:true`.

### 7.4 Test worlds
Each rig writes its prediction before running and reads the voxels back rather than trusting API responses.

- **Rig A (age):** a flat world, one oak at the centre of one chunk (mature crown about 6 m from the trunk, so it
  stays inside the 32 m chunk). Ages 5/10/20/40/80/200 via `place_plant`. Control: a pinned birch, which stays
  bit-identical.
- **Rig B (seam):** the oak on a chunk border. Edit one chunk, sever a branch, notch it, advance growth, then undo.
  Read the voxels back from both chunks.
- **Rig C (growth modes):** one chunk with an oak, a hazel and a fern, plus a pinned oak as the control.
  1. `frozen`, 10 in-game days: nothing changes.
  2. `clock` at 1 year/day, 10 days: each plant at its curve's age +10. Wind the day counter back 5 days, then
     forward 5: nothing changes, because the high-water mark is not exceeded. Then forward 1 more: +1 year.
  3. `scripted`, advance 25 years over a rectangle covering only the hazel: only the hazel changes.
  4. Switch mode at the same `G`: nothing changes.
  5. Save, reload: identical.
- **Rig D (life and death):** one chunk with oak 1 notched below the kill fraction, oak 2 notched past it, and a
  short-lived fungus. Control: a pinned oak. In `scripted` mode:
  - oak 1 stays alive and stunted, identical at every step;
  - oak 2 is dead at once, decays in order, and loses its top at the notch with no debris;
  - the fungus dies, goes, and regrows as generation 2 with a new seed.

  Also: the same across a chunk border; `frozen` mode shows stage 1 and then no change; a structure lot's felled
  tree never regrows.
- **Rig E (water plants):** a unit test feeds the adapter a small pond inside one chunk (a bowl 0 → 2.5 m deep, plus
  a flowing strip):
  - reeds only in their depth band;
  - lilies only in still water and within their band, with pads at the surface;
  - submerged plants never above the surface;
  - no land plant where `hasWater`.

  Control: the same bowl with `hasWater` false grows only land plants. Then live on Release, with a Perlin seed that
  has a lake and a river near the origin:
  - the placement predictions above;
  - water is missing only in plant cells;
  - `water_validate` reports `rim_leaks == 0`, before and after stamping.
- **Gate invariant (phase 2a):** in a 3×3-chunk Perlin region, no land plant stands on a water, cliff, snow,
  river-bed or road column.
- **Rig F (passable):** one chunk with a fern patch, a bush, a reed bed and a stone pillar as the control. Each predicate
  is tested on its own consumer:
  - **physics (L4):** the live player character walks through each, using the input injection / walk-probe API.
    It passes the fern, the bush leaves and the reeds, and is stopped by a trunk and by the pillar;
  - **navigation (L2):** a NavGraph path is found through the fern patch and around the trunk, and a 1 m block full
    of leaves is classified Empty;
  - **bodies:** a felled tree body falls through a neighbour's leaves;
  - **exists:** a raycast still hits a leaf, and the light occupancy still marks it.

- **Glow tests:**
  - **(g1)** an enchanted oak registers ≤ `glow.maxLights` lights (red: ~500 today);
  - **(g2)** the same oak split across chunks registers exactly once, at identical positions;
  - **(g3)** light intensity as a function of life state fades through decay (model level);
  - **(g4)** light ids stay stable across a runtime stage change — **phase 4**, because it needs re-stamps.

### 7.5 Stress
- 1,000 mixed-age plants changing stage at once, with every frame under budget;
- a streaming flight through old-growth giants, cache warm and cold;
- 1,000 sever/fell cycles on one tree;
- save/load ×100 with growth in between;
- a structure built inside an old forest: the exact plants felled, none half-cut, none regrowing;
- a glowing forest: every frame within the light budget, and stable light ids across a stage change.

### 7.6 How the rigs differ from the shipped game
Flat ground, few species, fast growth and N=1. The rigs say nothing about cache or re-stamp cost; only the stress runs
do.

## 8. Risks

- **The forge look under time-stepped growth** (§2.1). Mitigated by phase 1a coming first (an exact port) and by the
  1b owner stop. Fallback: age the mature forge skeleton by pruning only.
- **Generation cost of giants:** the go/no-go and fallback in §9.
- **Storage codec:** `@gen` is additive, and legacy blobs are proven unchanged in phase 3.
- **The water rework:** flora depends on water only through the adapter. Aquatic plants displace water in their
  own cells until the rework provides `waterPermeable` (§3.9).
- **The light budget:** bounded flora lights still compete for 32 uploads. Recorded dependency.
- **GPU debris rests on leaves** (§3.10): recorded v1 limit.
- **Merge collision with `feat/worldforge-v2`.** That branch is 329 commits ahead of `origin/main` and changes
  `WorldGenerator.cpp` by about 1,400 lines, including `floraCellLayer` and the settlement flora gate
  `siteFloraGated`, which **does not exist on main**.
  - Keep `WorldGenerator.cpp` edits small: new flora logic lives in new files.
  - Before phase 2a, check whether that branch has merged to main, and rebase if so.
  - Until then, settlement gating is not relied on.

## 9. Generation cost

- **Evidence:** the Python forge with `--grid 8` (whole process, 2026-11-30) takes 0.66 s for a 14 m oak and 37 s for
  a 58 m redwood. A plant is regenerated in every chunk it overlaps.
- **C++:** a spatial hash for the nearest-node and attractor-kill queries.
- **Cache:** a process-wide LRU with a memory cap. Skeletons are keyed (species, seed, generatorVersion) and
  rasterizations by stage. It is **single-flight**: four stream workers (`:2600`) must not cold-generate the same
  giant at once.
- **Go/no-go in phase 1a:** Release, one worker, cold cache, giants first. A 15 m tree ≤ 20 ms and a 60 m tree
  ≤ 500 ms.
- **Fallback:** N seeds per species, generated at load. Still one algorithm.

## 10. Review findings and where they are fixed

**Review 1 (revision 2):**
- **Fact checks:**
  - StructureForge's tree gate is skipped on the switched world (§3.2).
  - Felling is `voxFoundChop` (§3.2).
  - The 24 m margin is hardcoded in several places (§3.7).
- **Holes:**
  - the forge look under growth (§2.1);
  - trunk, `r_min`, flare, leaves and oscillation (§2.2);
  - `@gen` encode/decode sites (§3.1);
  - re-stamps going through the edit path (§3.1);
  - base changes and positional holes (§3.2);
  - threads and ticks (§3.4);
  - asymmetric spacing (§3.5);
  - removal paths without records (§3.2).
- **Build:** the CLI and API wiring (§4); sources and tests (§6); `posHash` (§2.3); single-flight caching (§9).

**Review 3 (revision 6.1, verdict NOT READY; 27 code claims confirmed, 2 wrong):**
- **Wrong:**
  - Fine ponds were claimed to be covered by `waterSpansForBlock`. They have no production caller and hold no
    water in a game; flora now ignores them (§3.9).
  - Navigation was claimed to read only `occupiedMicro`. It has three paths, and the occupancy has a uniform-block
    path; all are listed and covered (§3.10).
- **Holes:**
  - No source for still vs flowing water; `waterSpansForBlock` now exposes its `flowing` array (§3.9).
  - `waterPermeable` could not be built: the water core reads the light occupancy. Aquatic plants now displace
    water in their own cells (v1, measured by Rig E), and permeability is a requirement on the rework (§3.9).
- **Inconsistent:**
  - "Same placement as today" vs the forge-v2 changes; replaced by `pool-v1` byte-identity plus a gate invariant
    (§3.11).
  - Glow tests were undefined; they are now g1–g4, with g4 in phase 4 (§7.4).
- **Ambiguous:**
  - Who observes the day counter: the `FloraSystem`, updated by both hosts (§3.4).
  - Rewind double-counting: fixed by a high-water mark (§3.4).
  - `floraGenerator` vs `floraMode` precedence (§3.8).
  - Enlarging the block vs the padding (§3.9).
  - Chip vs cut-through when breaking wood (§3.2).
- **Minor:**
  - `CoherentFragmentManager.cpp:178`, plus a re-grep instruction (§3.10).
  - Rig F names the predicate each sub-test proves (§7.4).
  - `StorageLab.cpp:444`.

**Review 2 (revision 6):**
- **Confirmed wrong:**
  - "debris is not persistent": resting debris bakes back into the world. Decay now spawns no debris (§2.7), and
    baked debris never stunts plants (§3.2).
  - Two red tests: lakes are already excluded, and ferns and reeds are not stamped today (§7.3).
- **Passable:**
  - It missed the GPU light/particle occupancy, the bodies and the navigation inputs; it is now two predicates,
    with an accepted debris limit (§3.10).
  - Prefix-based plant identification appears in at least 6 places, and `enchanted_log` chopping is broken; both
    are fixed by the material category (§3.10).
- **Water:**
  - The adapter ignored `waterSpanAt` and fine ponds, the 3.4 ms cost, worlds without hydrology, and
    `distanceToWater`; it now goes over `waterSpansForBlock` (§3.9).
  - Aquatic voxels would have pushed water out (revised again in review 3).
- **Byte-identity:** `pool-v1` byte-identity is now guaranteed by branching on the generator version (§3.5, §3.9).
- **Phases:** reordered — the life state is part of the model (1b), the API moved to 3, the rigs are assigned to
  phases (§6).
- **Holes:**
  - regional advance broke dead and regrowing plants; fixed by `tOffset` (§3.4);
  - regrowth inside structure lots; fixed by `noRegrow` (§3.2);
  - mode switches changed the world; regrowth is now a creation-time recipe value and the mode only moves `G`
    (§2.7, §3.4);
  - far tiers ignored life state (§3.6);
  - glow lights were per chunk, churned their ids and were skipped material-wide (§3.12);
  - the day counter can go backwards or jump, and the standalone has no WorldClock; fixed by the delta rule
    (§3.4).
- **Inconsistencies:**
  - `set_age` vs damage (§3.4);
  - `maxAge` vs lifespan (§2.5);
  - the state endpoint missing fields (§4);
  - `placePlant` naming (§4);
  - "farming" in scope (§3.4);
  - frozen mode vs regrowth (§2.7).
- **Minor:** road and under-lake gates in the defaults (§3.11); pads only in still water (§2.6); the table split.
