# Agent Context — start here for a new Claude session

This file is the **portable** working context for an AI agent (Claude Code) on this
repo. The agent's richer per-machine memory lives outside the repo
(`~/.claude/projects/.../memory/`) and will NOT be present on a different computer —
**this committed file is the substitute.** Keep it current at the end of a work session.

Absolute paths below (e.g. `C:\Users\<you>\...`) are machine-specific — adjust them.

---

## How to work this repo (hard-won operational lessons)

- **Build/run via the `phyxel` MCP tools** (`build_project`, `launch_engine`,
  `stop_engine`, `engine_running`, `screenshot`, `get_engine_logs`, …) — see CLAUDE.md.
- **The MCP server can hang.** If an MCP tool stalls (and the user says you've been
  "stuck"), believe them — you have **no clock visibility between tool calls**. Don't
  argue about elapsed time. Switch to driving the engine **directly over HTTP at
  `localhost:8090`** (e.g. `curl http://localhost:8090/api/...`) and build with raw
  cmake.
- **Raw build** (CMake is not on PATH):
  ```
  $env:PATH += ";C:\Program Files\Microsoft Visual Studio\2022\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin"
  cmake --build build --config Debug --target phyxel
  ```
- **Always `stop_engine` / kill `phyxel.exe` before rebuilding** — the linker cannot
  overwrite a running exe (LNK1104 "cannot open phyxel.exe").
- **⚠️ MULTI-INSTANCE / PORTS — the user runs several sessions at once.** Each engine
  binds its own **API/MCP port** (default **8090** = the engine-dev slot). **NEVER
  `taskkill //IM phyxel.exe`** or `stop_engine` blindly — it kills OTHER sessions'
  engines. Check `tasklist //FI "IMAGENAME eq phyxel.exe"` and only kill the specific
  PID you launched. Don't assume 8090 is yours — if another session may be up, launch
  with `--port <N>` and drive `curl localhost:<N>` (MCP tools target `PHYXEL_API_PORT`/
  8090). The shared `phyxel.exe` can't relink while ANY instance runs it — don't kill
  others to unblock a build; wait or build a separate output. Game projects from
  `create_project.py` get a unique `engine.json api_port` + a `.mcp.json` with matching
  `PHYXEL_API_PORT`, so a session opened in the project folder auto-uses its own port
  (`phyxel.exe --project <dir>` reads `api_port` from engine.json).
- **Verify fixes by RUNNING the engine** (build → launch → trigger the scenario →
  capture `screenshot`/`get_visual_diagnostic`/`get_engine_logs`). "Compiled clean" is
  NOT verification.
- **Stale-binary trap:** if behavior doesn't change after a build, the binary may be
  stale. (MSVC incremental linking did this — fixed via `/INCREMENTAL:NO` on the editor
  target.) Detect by grepping the built exe for a string literal unique to your edit:
  `grep -c "my marker" build/editor/Debug/phyxel.exe`. Trace obj → lib → exe to find
  where it goes stale.
- **Stale-OBJECT trap — the nastier sibling (2026-08-10).** Adding a FIELD to a struct in
  a header (`ShellResult`) did NOT force every dependent TU to recompile, so objects with
  the old layout linked against objects with the new one. The symptom is NOT "no change":
  it is an **access violation that looks like memory corruption** — here, `~ShellResult`
  faulting in `_Tidy_deallocate` on a `std::string` that sits after the inserted field,
  in EVERY test touching that struct, while the function itself ran to completion. Hours
  were lost hunting a phantom overrun. Tells: the crash is in a destructor / right after a
  cross-TU return; moving the new field to the END of the struct "fixes" it. **Cure: after
  a layout change, `touch` every .cpp that includes the header (`grep -rl Foo.h src tests
  | xargs touch`) and rebuild** — if the crash vanishes with the field back in its original
  place, it was staleness, not your code.
- **The HTTP command queue has a 5s game-loop budget.** Heavy commands (`open_project`,
  large destruction ops) **time out the 5s wait but still complete** — re-query state,
  don't assume failure. (Reducing this for `open_project`'s heavy DB load is an open item.)
- **Visual testing:** use the **CharacterTestbed** project — the bundled default world
  DB renders magenta/stale. It lives at `C:\Users\<you>\Documents\PhyxelProjects\CharacterTestbed`
  (machine-specific). `launch_engine` needs the **full** path; a bare name resolves to the
  repo root and the engine exits "Project directory does not exist". After launch it sits
  on the project selector — follow with `open_project <fullpath>`.
- **Profiling endpoints:** `/api/debug/frame_profile` (CPU phase tree),
  `/api/debug/gpu_scopes` (per-pass GPU), `/api/debug/engine_timing` (fps / commandRecordTime /
  visibleInstances). **Measure per-pass before optimizing — don't guess the bottleneck.**
- **Logger API:** `LOG_INFO("Tag", "msg {}", x)` (`{}` placeholders) OR
  `LOG_INFO_FMT("Tag", "msg" << x)` (stream). Printf `%s`/`%.2f` print as literal text.
  The `{}` path silently DROPS the line past ~5 args — use `_FMT` (ostringstream, no limit)
  for many args.
- **Never auto-commit.** Commit/push only on explicit request. End commit messages with the
  `Co-Authored-By:` trailer.
- **Doc-sync gate (keep the forwarding surface current).** When you change engine code, update
  the matching downstream surface (docs, the `phyxel-gamedev` skills, MCP tool descriptions, the
  CLAUDE.md/.mcp.json templates) — the map is `docs/ForwardingSurface.md`. A **pre-push hook +
  CI** (`tools/check_doc_sync.py`) BLOCKS a push that changes `engine/`/`editor/`/`scripts/mcp/`/
  `shaders/` without touching any surface file. Enable the hook once per clone:
  `git config core.hooksPath .githooks`. Reconcile semantically with **`/sync-docs`**; opt a
  genuinely doc-irrelevant change out with `[skip-docs]` in a commit message
  (or `git push --no-verify` to bypass entirely). This exists because skills/docs silently drifted
  behind engine changes (e.g. stale UI guidance).
- **Evaluating third-party tech? Check [`EngineAdvancesResearch.md`](EngineAdvancesResearch.md)
  first** — it is the standing home for external technique/model/library evaluations (what it is,
  why Phyxel, adoption cost, verdict), and the candidate may already have one. Record new
  evaluations there as a dated entry, **including rejections and the reason** — a written "no"
  stops the next session re-deriving it. **MotionBricks was re-evaluated 2026-09-04:** NVIDIA's
  original Python/robot-only preview remains unsuitable directly, but `localai-org/motion-bricks.cpp`
  now provides a native C++/GGML C ABI and pose output. A bounded optional-locomotion prototype is
  approved; adoption is not. See `docs/MotionBricksIntegrationPlan.md` for the locked architecture,
  M0 first slice, quality/performance gates, and permanent clip fallback.

- **World-setup gotchas (folded from the retired ProvingGrounds.md, 2026-10-07):**
  - The recipe is persisted into `world.db` on FIRST boot and then WINS over `game.json`. To
    change seed/params/sea level, delete `default.db` AND its `-wal` AND `-shm` siblings — a `.db`
    removed without its WAL leaves a valid-looking, stale database.
  - Measure sea level; don't assume it (`seaLevel: 62` over a y=51 surface drowned a whole region).
  - The legacy Perlin knobs (`heightScale`/`octaves`/`persistence`) fight terrain-v2's relief;
    leave them out. `climateFrequency` is the biome-size knob (0.004 ≈ 250 u biomes reads varied;
    0.0022 put one biome in the whole view). `type: "Mountains"` spawns in the alpine band.
  - Route names: `/api/render/stats` (not `render_stats`), `/api/world/terrain_height`,
    `/api/screenshot` is a GET. A wrong path returns an empty body that reads as "no geometry".
    Far-CHUNK counters are on `/api/debug/far_lod`, not in render stats.
  - A high camera reads as an empty world: streaming clamps to ±2 chunk bands around the camera.
- **A timed-out background build KEEPS RUNNING** and holds file locks: stop it and kill orphaned
  `cl.exe` before regenerating, or the regen silently leaves stale files.

---

## Engine ground truth (supersedes older docs/comments)

- **Physics is HYBRID, and Bullet is removed** (the `external/bullet3` submodule was dropped
  entirely; `stb_image`/`stb_truetype` are now vendored at `external/stb`). Two live
  in-house backends:
  - **`GpuParticlePhysics`** (Vulkan compute, warm-started) — the stable,
    count-scalable path; **destruction (`DamageSystem`) always routes here** via
    `queueSpawn`. Any doc/comment calling GPU/AVBD "broken/experimental" is STALE.
    - **ONE pipeline: the AVBD constraint solver** (`solver_*.comp` + `voxel_contact.glsl`).
      The legacy XPBD pipeline (`particle_integrate/collide/sort_scan.comp`) and the
      orphaned `solver_jacobi/graph_color/apply.comp` were DELETED 2026-10-04
      (`docs/DebrisInteractionPlan.md` Phase 0). `particle_expand.comp` and the grid-sort
      passes feed the solver. Any change here must pass `tools/debris_settle_bench.py`
      on DebrisLab. Movers (characters, CPU bodies, doors, held items) are kinematic AVBD
      bodies since Plan Phase 2; the old shove in `solver_integrate.comp` is deleted.
    - **All debris is GPU debris** (the CPU `DebrisSystem` was deleted in Phase 0 D2). A
      missing GPU solver is LOUD: one ERROR, `gpu_physics` echoes `disabled_reason`,
      refused pieces are counted (`tools/gpu_debris_disabled_check.py`).
  - **`VoxelDynamicsWorld`** (custom CPU sequential-impulse rigid-body world) holds furniture,
    fragments, trees and item props, plus the **static-terrain occupancy grids characters
    ground against**. It has NO break debris any more.
  - **Break routing: there is none.** Every break goes through
    `DamageSystem::spawnBreakDebris` to the GPU (B key, Python, blasts, spells, derez). The
    CPU single-box path (`addGlobalDynamicCube` → `DynamicObjectManager`) and the FPS-based
    CPU/GPU routing were DELETED in DebrisInteractionPlan 1d (2026-10-06).
  - **Debris interaction (DebrisInteractionPlan, all phases done 2026-10-07)** — see
    `docs/DynamicVoxelPhysics.md` §Interaction:
    - everything that moves pushes debris;
    - blasts and spells push existing debris (`/api/physics/impulse`);
    - debris pushes characters back;
    - debris floats or sinks per material;
    - sleep/impact events drive audio and gatherable rubble (G key);
    - `DebrisRuntime` runs it in shipped games too (on by default).
  - Each GPU particle is one independent body; constraints are contacts only (no welds → no
    coherent rigid multi-voxel fragments yet — that's the destruction P5 idea).
- **Static collision = per-chunk `VoxelOccupancyGrid`** (sub-voxel: cube→subcube→microcube,
  bitset O(1) tests) registered into `VoxelDynamicsWorld::m_grids`. It is NOT redundant with
  `ChunkManager` cubes — don't "simplify" it away. See `docs/AgentContext.md` collision rule
  below.
- **Voxel mutation perf rule:** never re-mesh a chunk per-voxel inside a batch operation.
  `removeCubeFast` defers the re-mesh (marks the chunk dirty); the per-frame
  `ChunkManager::updateDirtyChunks()` re-meshes each touched chunk once. (This was a 48×
  destruction speedup: 5.4s → 113ms.)
- **Collision registration RULE (CPU grids):** any code path that loads chunks from the DB
  MUST follow `loadAllChunksFromDatabase()` with `ChunkManager::buildAllChunkPhysics()` —
  otherwise the occupancy grids are never registered and **characters fall through the
  world**. `AnimatedVoxelCharacter` logs a one-time ERROR ("No terrain occupancy grids
  registered…") if this is ever skipped again.
- **Collision registration RULE (GPU grid) — the analog:** the GPU particle solver has its
  OWN occupancy grid, separate from the CPU one. Every world-load/build path MUST also call
  `ChunkManager::rebuildOccupancyFromChunks()` — otherwise **debris particles have no floor
  and fall straight through the world** (while the character still stands, because that's the
  CPU grid). The init-time rebuild runs with 0 chunks, so it does NOT cover the
  `--project`/`autoLoadGameDefinition` or DB-load paths — those each call it explicitly.
  Symptom of a missing call: log shows only `Occupancy grid rebuilt from 0 chunks`.

---

## Current workstreams & roadmap (update me at session end)

- **▶ FLORA — one age-aware plant generator (branch `feat/tree-unification`, clone `phyxel-trees`).** Spec of record
  and resume point: the Progress section at the top of [`docs/TreeSystemPlan.md`](TreeSystemPlan.md). Phases 0, 1a,
  1b done (owner-approved); 2a (recipe pin `flora.generator` = `pool-v1` | `forge-v2`, procedural stem-anchored
  stamping, symmetric age spacing, stand age, dead trees as a state, cacti, 15 flora materials) green 2026-12-01.
  **Phase 6 (2026-12-08): forge-v2 is the ONLY flora generator** -- pool-v1 (the templates planner + stamp + far
  template impostors), `ProceduralTree`, `gen_tree.py`, `tree_library.json` and the forge's forest/hero `tier` are
  deleted; old recipes (no `flora` key, or `pool-v1`) are upgraded to forge-v2 on load (today's species files pinned);
  `"floraGenerator"` in a game definition is ignored. `tools/tree_forge.py` = a wrapper around `phyxel_floraforge`.
  **Agents building flora: [`docs/FloraAPI.md`](FloraAPI.md)** (owner 2026-12-08: the API matters more than the GUI;
  the editor's View > Flora panel is accepted as is). Growth: `frozen` by default; whole-forest jumps only at
  controlled moments (owner 2026-12-08).
  Phase 2b (passable plant matter): materials carry `"flora"`; leaves / twigs / herbs / fungi / aquatics do not collide
  (physics occupancy, CPU+GPU bodies, NavGraph + NavGrid) but still exist (raycast, pick, render, light). Never test
  plant materials by name prefix -- `core/voxfound/Collides.h`. `PHYXEL_FLORA_PASSABLE_STUB=1` = the old rule (A/B).
  Phase 2c (water plants, 2026-12-03): forge-v2 reads water ONLY through `core/voxfound/PlannedWater.h`
  (`plannedWaterForBlock`, composed from the generator's memoized chunk water tiles; depth over the stem ground
  `floraStemGroundVoxelY`, shared with the stamp); an `aquatic` layer in `flora_species_map.json`; no sea-level gate.
  Live Rig E (`tools/flora_2c_rig_e.py`) is recorded FAIL with open flora-scoped items -- see the plan's Progress.
  Locate live water with the ENGINE (`water_find_river`, `water_table_level`), never a bare `WorldGenerator` (no recipe:
  a different world). Phase 3 (2026-12-03): growth counter G (`world_meta flora_growth`), plant records
  (world.db `flora_plants`, `WorldGenerator::floraLifeOf` = the one life source), the `@gen` edit layer
  (`encodeEditLayer` / `composeChunk` = the only codec entry points), damage through records (`applyFloraDamage`),
  and the flora API `POST /api/flora/{preview,state,damage,plant,growth,place_plant,stand_age}` (MCP `flora_*`, Python
  `phyxel.flora.*`). Re-stamping resident chunks on a record / G change is phase 4. ⚠️ Run its engine on
  `--port 8471` in that clone; never on 8090.

- **▶ WORLDFORGE v2 — M0 DONE at L2 + L4, M1 next (branch `feat/worldforge-v2`, 2026-10-15).**
  User goal: terrain, towns, cities, roads and waterways that are **epic in scale and functional at
  small detail**. **Read [`docs/WorldForgeV2Plan.md`](WorldForgeV2Plan.md) before touching
  WorldForge/CityForge/terrain generation** — its M0 section holds the row ledger, the four L4 runs
  (`docs/evidence/worldforge_v2/m0_l4*_summary.json`, lab `PhyxelProjects/WorldForgeBaseline`, seed
  20260816, plan hash 9693137997320541182, 5 built / 3 refused for named generator defects), the
  solution-auditor verdict (FAIL overall for narrative overreach; code rows CONFIRMED) and the
  still-owed list (row 2d not yet run at L4 or audited; the pad-below-street reading is a hypothesis;
  hamlets 3/4/7 building after row 2b is observed, not attributed). Decisions D1–D9 are owner-settled
  (plan §3.1). Order M1 world sheet → M2 hydro geometry → M3 civ → M4 routes → M5 vector settlement
  map (+ second era) → M6 lazy realization → M7 horizon → M8 lore. **Water: `feat/water-rethink` was
  merged into main 2026-10-15 (489caee2) on the owner's word, so M1 is unblocked; shape terrain for
  water, never fill it** (plan §4). Facts a fresh session must not re-derive: packaged games DO stream
  (G-177) but have no realizer host; realizers are axis-aligned-rect only; the walkability gate is
  BLOCKING (a refused site keeps its voxels, is not checkpointed, retries next run); the Stop-hook IS
  wired locally (`.claude/settings.json`, gitignored) and blocks unaudited "works" claims. Scripts:
  `tools/worldforge_m0_l4.sh` (`PREFIX=` env) and `tools/worldforge_m0_l4_capture.sh`.
  ⚠️ Known order-dependent unit test since the water merge: `WaterCouplingTest.BlastBesideThePondMovesItAndItSettles`
  passes alone and among the 346 Water*/Debris*/Shore* tests (near drop 0.284 m) but measured 0.215 m
  (< 0.27 floor) in the full 4437-test suite — some earlier fixture outside those leaves state behind; not bisected.
  The merged worldforge branch's full suite (2026-10-15): 4458 tests, 4435 pass, 19 skip, the 2 pre-existing
  fails + that water test (+ a PeriodAxis refusal-shape test, red since M0 row 6, fixed the same day).
  **M1 design check run 2026-10-15 (NEEDS WORK → resolutions in the plan's M1 section); owner rulings D10-D12:
  version-1 recipes keep the analytic terrain, one branch for everything, water tests untouched for now.**
  M1 pre-step measured: 11.4 chunks/s Release on the laptop at a never-stored woodland pose (saturated queue;
  `m1_stream_baseline.json`); a sea-pose teleport CRASHED Release 0xC0000005 on a worker thread (plan §12 R0).
  ⚠️ **Port 8090 can be UNBINDABLE after a reboot (2026-10-19):** Windows/Hyper-V excluded port ranges
  (`netsh interface ipv4 show excludedportrange protocol=tcp`) covered 8051–8150 after the 10/16 boot, so every
  engine launch failed with "Port 8090 is already in use" while nothing listened. Check the ranges before
  blaming a stray engine; launch on a port outside them (`--port`, `PHYXEL_API_PORT`) or release the reservation
  (admin: restart winnat). Scripts in this workstream pick a free port from the ranges automatically.
  ⚠️ Never `taskkill /IM phyxel.exe` from a script: a stale backgrounded script's cleanup killed a later run's
  engine ("ENGINE DIED" with no crash report). Kill the PID the script launched (`$!`), nothing else.
- **▶ MATSIM — Noita-style material simulation (branch `feat/matsim-lab`, pushed; worktree `../phyxel-matsim` on the
  laptop).**
  - **The owner's north star (2026-11-03):** bring Noita's "every pixel is a simulated material" feel and physics into this
    3D "every voxel is a material" engine, with GPU physics wherever possible and highly destructible worlds.
  - **Read first, in order:**
    1. [`docs/NoitaGapAnalysis.md`](NoitaGapAnalysis.md) — the engine audited against principles N1–N9, with a Tier 0–6
       roadmap.
    2. [`docs/MaterialSimPlan.md`](MaterialSimPlan.md) — the plan. Owner decisions are in §9a; the P1 design (READY after the
       design-check) is in §6a.
    3. [`docs/CollisionProxyPlan.md`](CollisionProxyPlan.md) — capped collision proxies for complex shapes.
  - **Standing rules:**
    - MatSim is developed **alongside WaterCore and must never interfere with it.** It only reads shared data (§2's
      separation contract); the two are married later, at four seams.
    - Cell size is **switchable live between 1, 1/3 and 1/9 m**, through an exact integer remap.
    - Scaling is **"deferred, never skipped"**; coarse cells only as an owner-approved exception.
    - Waves must **make sense in the world's shape**: refracted to the coast, never inside a solid.
    - Measure on the laptop now and the 4090 later.
    - **One heavy job at a time on the laptop**, since another session may be building or running.
  - **Status 2026-11-03:** **P1 built.**
    - **P1a:** the CPU reference cellular automaton (`engine/*/core/matsim/MatSimCore.*`) and 20 unit tests. See
      `MaterialSimPlan.md` §6b.
    - **P1b:** the GPU port (`MatSimGpu`, `shaders/matsim_{block,dilate}.comp`), which is bit-exact with the CPU over 9
      integration tests (`tests/integration/MatSimGpuParityTest.cpp`, red by mutation). Also the `/api/matsim/<action>`
      lab (`MatSimLab`), the raw-cell view, and a live rig (`tools/matsim_lab.py` on the `MatSimLab` project, port 8120).
      See §6c.
    - **Measured live:** ledger exact and live parity identical at 1, 1/3 and 1/9 m.
    - **Two predictions failed:** the U-tube never levels (no pressure in the CA), and the dam-break front depends on the
      cell size (46.7 / 4.5 / 0.81 m/s).
    - **P1c (2026-11-04), the pressure rule** (§6d): a two-pointer head field (`shaders/matsim_pressure.comp`) and
      pressure-driven flow. U-tubes and communicating vessels now level at every cell size, and the GPU is bit-exact. The
      plan was re-audited against Noita's principles plus realism (§0b).
    - **§6e (2026-11-04):** the CA's pressure rule is too slow at fine cell sizes, because its hole routing never converges.
      Eight variants were measured, all reverted. P1c as committed stays.
    - **§6f E1 (2026-11-04), MatSim's own particle fluid** (`MatSimParticles`, Position Based Fluids, CPU reference). The
      U-tube levels in 1.1 s and sloshes at its theoretical period (4.35 s against 4.49 s), the same at 1/3 and 1/9 m.
      The ledger is exact. Owner direction: MatSim is its own experiment, independent of WaterCore.
    - **§6f (2026-11-05):** the resting churn was diagnosed. A divergence solve plus viscosity cuts it 4.5x. The dam-break
      front runs 8.18 m/s at both 1/3 and 1/9 m.
    - **§6g E2 (2026-11-05), the hybrid:** resting water is cells, moving water is particles, and a body is always all one or
      all the other. Whole-body wake and settle, with a level deposit. A U-tube starting as cells wakes, sloshes, settles and
      ends at 2.000 / 2.000 m; the ledger is exact. Tested at 1/3 m only. Limit: a disturbance wakes its whole body.
    - **§6h (2026-11-05), GPU:** `MatSimParticlesGpu` + `shaders/matsim_pbf.comp` run the particle step on the device
      (`MatSimParticles::setGpu`); it tracks the CPU (2e-6 cells after a frame) and reproduces the U-tube and dam break at
      1/3 and 1/9 m; the 1/9 m frame drops from 4,000+ ms (CPU, Debug) to 7-12 ms. E2 now works at 1/9 m (all cells at 33.5 s,
      level). At 1/9 m, 4 density iterations gained energy (bursts to 3.4 J/kg), so the default is now 8. The settle patch is now metric (1 m).
      Negative control: `MATSIM_GPU_STUB=1` must make `MatSimParticlesGpuTest` fail.
    - **§6i (2026-11-05), live L4:** `POST /api/matsim/create {"particles":"hybrid"}` runs E2 in the engine. The rig dam break
      + U-tube at 1/3 and 1/9 m: front 71 / 79 % of Ritter, all cells again at ~33 s, arms 2.6000 / 2.6000 m, ledger exact.
      Settle judges level by the top particle now (wall columns read 1-2 cells low by volume), tolerance 1.25 cells.
      Start the engine from a shell with the uv Python dir on PATH (`launch_engine` died on python312.dll missing).
      Videos at sim speed: `tools/matsim_hybrid_video.py --cpm 3|9` -> `docs/evidence/matsim_video/hybrid_{3,9}.mp4`.
      Each frame = 2 API-stepped ticks + an engine screenshot. Read `view_faces_cut` (`tools/matsim_view_cut_probe.py`): the view cap (393,216 faces) silently
      dropped 1/9 m particles until the particle faces were culled against neighbouring particle cells.
    - **Live fps (2026-11-07, `tools/matsim_hybrid_fps.py`):** 1/3 m hybrid runs at real time, worst frame ~15 ms;
      1/9 m is ~1 fps, sim at 0.067x. Report the worst frame per window, not `fps` (frames with no tick read ~700).
      Ledge "specks" = a thin film lifted one particle per cell. Both quick fixes (`wakeContactMinFill`, `liftAtCentroid`)
      are REJECTED as defaults: near-empty particles blew up or never settled on `DISABLED_LiveRigReplica`, though the
      unit and GPU tests passed. Run the replica A/B on any wake or lift change.
    - **Packing lift (2026-11-07), REJECTED as a default:** four knobs, all off (`packThinBelow`, `wakeContactMinSpeed`,
      `absorbGroupMax`, `wakePressureMinFill`), each with a red-first test. All on at 1/3 m, the ledge still shows a
      grid, now of bigger cubes (`docs/evidence/matsim_video/speckfix_ledge_old_vs_packed.png`). The replica settled
      later (24 vs 16 s) with more slivers (692 vs 60). The lattice comes from the CA spreading films to a uniform depth;
      the fix is a CA thin-film rule. See MaterialSimPlan 6i.
    - **CA thin-film floor (2026-11-07), WORKS, default off:** `Config::filmFloor` (lab `film_floor`, host CA only). Water
      on solid beads instead of spreading under the floor; slides never make sub-floor cells or split a falling cell
      into one. At 0.25: replica slivers 60 -> 0 (settled 16 s both); live video settled 14.5 s (was 33 s) and the
      ledge lattice is gone (`docs/evidence/matsim_video/filmfloor_ledge_old_vs_film.png`). Open: the wide U-tube at
      1/3 m doesn't rest on 2/12 seeds with it, a pressure-rule head-field cycle the floor steers into (MaterialSimPlan 6j).
    - **1/9 m (2026-11-08): the floor alone RE-WAKES the pool after rest** (live + 2/4 replica seeds; 0/4 without it):
      ledge beads drip, one drip's contact lifts the whole ~58k-cell pool, ~1.2 s cycle. `absorbGroupMax` 4 (lab
      `absorb_group_max`, video `--absorb`) stops it: 3/3 replica seeds and live (rest 31.7 s, 0 after). The pair is
      the candidate; floor never ships without the guard. Owner idea logged: draw resting water as a smooth surface
      (a look fix, not fps; at 1/9 m the frame is the sim, not the faces).
    - **§6k (2026-11-08): the region-limited wake** (owner: "wake a small subset near the disturbance, with damping").
      Lab `wake_radius_m` (0 = whole body, default) turns on a bundle of knobs, all default off: lift only the body within
      R (whole columns), the CA sees particle cells as walls (`MatSimParticles::stepCells`, `MatSimCore::blockEmpty`),
      contact wakes by *averaged* speed >= 0.5 m/s, a **sponge** damps particles within 2 cells of cell water (tau 0.1 s,
      `sponge_tau`), the pressure trigger ignores voids under half a cell. 1/9 m drop into a 104,976-cell pool: **1,632
      particles (control 105,003), all cells at 1.5 s, ledger exact**. Two settle bugs found on the way, fixed for all
      modes (overwrote cell water; one-column spike over the head field); they also cured the control's re-wake cycle.
      Then two EXACT skips made rest cheap: wake scans only changed bricks + particle bricks (`wakeSkipQuiet`, lab default
      on; lockstep-equality test, mutation-checked), and the core skips the pressure pass after a quiet tick (under
      `sleep`; dense==sleep incl. heads). 1/9 m at rest: ~300 ms -> <1 ms a tick. While anything moves, one changing
      brick still cost the full-box pressure pass (~300 ms Debug) — fixed in §6l.
      Diagnostics: `MatSimParticles.DISABLED_RegionalWakeTrace` (CPU), `MatSimParticlesGpuTest.DISABLED_PoolDropPhases`
      (GPU, ledger per phase, `MATSIM_SPONGE`/`MATSIM_MINROOM`/`MATSIM_RADIUS`).
    - **§6l (2026-11-08): the pressure pass only where its inputs changed** (`Config::pressureIncremental`, default on
      under `sleep`; exact). Recompute bricks face-adjacent to a marked brick or to a brick whose head pointers name a
      marked brick (`srcBricks_`, per-brick source lists rebuilt only when computed). Equality vs the full pass on 4 rigs
      every tick; the mutation (pointer rule off) fails only on the long-pipe rig, which was added for that. 1/9 m drop
      while particles fly: pass ~200 ms -> ~32 ms Debug (65/1,125 bricks). The trace showed the head field barely changes
      (0-4 bricks a tick); the old cost was the un-skippable full pass. New never-resting rig: a pipe under head at 1/3 m.
      Release: pass 24-29 -> 3.5-3.8 ms while particles fly. GPU particle step has a ~6 ms floor at 1/9 m (whole-box
      cell upload each tick) regardless of particle count. The regional run's cost is now the 2-5 s tail: CA spreads a
      0.26 mm deposit over the whole pool (CA 32-64 ms + wake 8-15 ms a tick, Release).
      The GPU particle step's floor is dispatch latency (~40 dispatches + barriers a substep), not the upload.
    - **6l: a hybrid box's CA can step on the device** (lab `hybrid_ca` cpu|gpu|auto; default auto when the device CA
      exists and film_floor is 0: device when the last tick marked > 16 bricks). Parity-exact: lockstep test
      `DeviceCaEqualsHostCaInTheHybrid` (300/300 frames, with a 2-tick control). 1/9 m levelling tail CA 32-64 -> 7-13 ms.
    - **6l: the wake scan reads the cell array directly** (was `core.at()` ~49 ns a cell): levelling-tail wake
      8.7-13.7 -> 2.8-5.0 ms Release, traces identical. Lab stats `last_wake` gives the phase split.
    - **6l: the device CA skips a current upload** (`MatSimCore::generation()`, globally unique; `MatSimGpu` records it
      at download, forgets it at step). The device step is 0.05 ms; the rest was transfer. Tail CA 5.6-7.1 -> 3.8-4.5 ms.
      Lockstep test covers it (233 skips) + two mutations caught.
    - **6l: download in place** (`MatSimCore::adoptSteppedFrom`, no allocation): host+adopt 2.6-3.0 -> 1.2 ms; tail CA 3.4-4.1 ms.
      Tail tick now ~wake 4.2 + CA ~3.8 ms (was ~19 ms at the start of 6l's cost work).
    - **6l: the wake scan on a persistent thread pool** (`wakeScanThreads`, exact: merged in scan order, lidded-holes rig
      pins the order). Tail wake 4.2 -> 0.9 ms. **1/9 m levelling tail tick ~19 -> ~3.3 ms (Release).**
    - **6l: the flood's host half** (`stats.last_step_split_ms`, `tools/matsim_flood_split.py`): the sponge's 125 reads/particle -> a
      dilated mask over the particle box (305 -> 13 ms), the CA wall list's 27 IVec3/particle -> a deduped mask (137 -> 25);
      exact (`HostMasksEqualTheReference`, `hostReference`, 2 mutations caught). 1/9 m flood at 257 k particles: tick ~845 -> ~270 ms
      (Release). Left: GPU solver ~125 ms (unsorted gathers, 125 boundary reads, 3-5 substeps x 10 iterations), CA ~50, settle ~36,
      wake ~37. Device time read 251 in the 'before' run, 124-129 after: unexplained variance.
    - **6m PROPOSED (owner 2026-11-10): resolution by activity** -- MaterialSimPlan §6m. Near ring = particles (exist), wave ring =
      column height field / shallow water (new; the CA's speed depends on cell size 46.7/4.5/0.81 m/s, so CA rings would seam),
      rest = coarse cells. Relaxes R2 to a tolerance (owner decision). **Next: P0, the disturbance harness** (20x20x2 m pool,
      D1-D4, uniform 1/9 reference vs 1/3 vs 1 m, probes + wave arrival + moving volume); kill if adaptivity can win < 2x.
    - **VOXEL FOUNDATION PLAN (owner 2026-11-10)**, `docs/VoxelFoundationPlan.md`: decided ONE voxel size, **1/8 m (12.5 cm)**,
      replacing cube/subcube/microcube; **voxel → block (8x8x8 = 1 m) → chunk (32x32x32 blocks = 32 m, same as today)**;
      items on **item voxels** (1/64 m, replaces 1/81 m). GPU-first, uniform/detailed blocks, fracture along crack
      patterns into pieces (bonds, part ids, anchoring, bodies with one transform, crumbs as powder). Retired terms:
      cube/subcube/microcube (brushes of 1/2/4/8 voxels instead), MatSim "brick" = block, MatSim "cell" = voxel.
      Content on thirds/ninths must convert (§7a: 177/238 templates, 43 fine items, structure generator's thirds).
      §3.5a SCALE budget (owner review): floats per object never per voxel; dense storage impossible (10 GB at 256 m),
      uniform blocks -> est 1-3 GB; block mip pyramid = LOD; face COUNT (not bytes) is the draw cost so cross-block
      merging is required; generating 16.7 M voxels/chunk is the streaming limit; anchoring search bounded via the
      block graph. Phases F0-F8 + FC. ALL DECIDED 2026-11-10: D6 resting pieces = hybrid (body near/recent, bake far
      when over budget); D7 no collapse-under-weight in v1 (after fracture videos); D8 LOD variable with many steps
      (~16 power-of-two levels 12.5 cm..4 km, chosen per region by screen size, cross-faded, budget controller; no
      fixed detail radius). F0 DONE 2026-11-10: templates 229/238 not exact but 186 regenerate from generators
      (`tools/voxel_foundation_inventory.py`); code ~4,500 sites / ~270 files assume 3|9 per m (real risk: ~1,000
      structure sites in 1/9 units + nav gameplay numbers 17/9 m height, 4/9 m step); bare terrain measured 0.86-2.25
      detailed blocks per column, 0.6-1.6 MB per chunk footprint (12-14x vs dense). Skeletons in engine/*/core/voxfound
      + VoxFound*LabTest (fracture predictions RED until F4). 2026-11-11: OWNER: convert GENERATORS, not templates
      (regenerate later). F1 CPU BlockStore GREEN (equal to dense ref incl. 200-batch brush churn). FC: generator map
      in plan §7a.3 (tree_forge = metres, easy; MicroCanvas + ~300 structure sites in 1/9 units with no length type;
      ProceduralTree ports the DEPRECATED gen_tree; Python furniture/items/doors are authored integer designs);
      `tools/voxgrid.py` + `tree_forge.py --grid 8` -> `resources/templates_g8/nature` (legacy output byte-identical).
      Flora cost measured: forests ~6 detailed blocks/column, ~3.9 MB per chunk footprint (upper bounds held; the
      predicted lower bound 4/column failed on a sparse 10-tree footprint, 2.27). Undergrowth not yet on the grid.
      GOTCHA: test binary runs in build/tests, so WorldGenerator's CWD-relative biomes.json is NOT loaded (built-in
      biomes) unless the test calls loadBiomes(<repo>/resources/biomes.json); and running phyxel_tests.exe needs
      python312.dll on PATH (uv: %APPDATA%\uv\python\cpython-3.12.13-windows-x86_64-none). FC step 3a DONE 2026-11-11:
      `core/StructureGrid.h` (cells per metre as a VALUE: legacy 9 / foundation 8, one floorDiv, re-picked step-up
      3/8 m, riser 2/8, agent 15/8 m, guard 8/8) + `realizeShell(program, style, grid)`: legacy byte-identical (20
      ForgeParityDigests + 4 canvas digests unchanged); on 1/8 m the 20-case BuildingHarness gives the SAME verdict
      per case (17 pass, 3 BAD fail their layer) and Roof/Trim/WindowInfill suites run on BOTH grids (38 green).
      1/8 m canvas refuses C/S/M export (hearths: see below). gen_tree bushes RETIRED
      (forge_bush_round/leafy_s/leafy_m sized to the old 5 m leaf mounds; biomes swapped; eye-checked). GOTCHA: the
      MCP launch_asset_editor/launch_engine exit at once here (python312.dll not on PATH) and the MCP tools talk to
      8090; launch phyxel.exe yourself with the uv python dir on PATH and `--port 8120`, drive it with curl
      (/api/camera takes {"position":{"x","y","z"},"yaw","pitch"}; yaw 180 looks -x). FC step 4 furniture DONE
      2026-11-11: `regen_furniture.py --grid 8` (designs stay in ninths; box EDGES map to the nearest 1/8 m edge,
      fills and holes keep >= 1 cell, anchors measured on the emitted cells) -> resources/templates_g8/{furniture,
      architecture}; legacy = the unmodified generator's output (digest pinned, tools/test_regen_furniture_grid.py).
      Losses where details are 1/9 apart (tool rack 4->3 tools, keg hoops, forge coals) need re-design in metres.
      GOTCHA: the COMMITTED furniture library is NOT its generator's output (metrics schema v1 vs v2; 6 templates
      lack the interaction_point header, e.g. table_wood's surface point) -- logged, not regenerated. Offline eye
      check without the engine: tools/grid_contact_sheet.py (isometric PIL; engine can't load grid 8). gen_door
      --grid 8 (re-designed in metres; legacy output dir fixed to architecture/) and gen_items --grid 64 (authored
      1/81 canvas RESAMPLED at emit: edge-mapped occupancy, nearest-centre content, no material+tint vanishes)
      DONE, red-first tests tools/test_gen_{door,items}_grid.py; gen_seat_variants --grid 8 (fit-checked) -> FC STEP 4 COMPLETE. HEARTHS on 1/8 m DONE 2026-11-11:
      HearthForge::bodyOf(type, grid) re-picks the 3 bodies from the canon METRES (fireplace 1.5x1.25x0.625,
      forge 1.0x1.0x0.75, oven 1.625x1.375x1.375; same cube footprints), ridgeClearance(g) = smallest count >= 2 ft
      (9: 6, 8: 5); legacy bodies byte-identical. FOUND + FIXED KI-5i (BuildKnownIssues.md): every piece not a whole
      number of cubes deep floated off +x/+z walls (60/81 templates; wall_lantern 0.78 m) -- one rule now,
      flushAnchorMicro, shared by microWorldPos / placedCubeSpan / HearthForge::poseOf; L4 live re-check OWED.
      GOTCHA: run phyxel_tests.exe with the uv python dir on PATH (exit 0xC0000135 otherwise, no output); bash
      heredocs with backticks die in this shell's eval -- write scripts with the Write tool.
      F2.0 (2026-11-11): CPU reference mesher voxfound/Mesher (culled / greedy whole-area / greedy per 8-block,
      coverageErrors exactness check). MEASURED (VoxelFoundationPlan §9a): 1/8 m bare terrain merges to 36-47x
      today's 1 m cubes (predicted 3-10x -- falsified; smooth relief scales ~8^2, not 8); buildings 0.99x of 1/9 m.
      F2 GATE (owner, 2026-11-11): a world that works today must still work on the new store -- same generated
      scenes, same perf tier, whole frame + GPU memory + bytes/frame; if not, find why. Face count vs today is NOT a
      gate (comparing face counts across voxel sizes is meaningless). Keep the face record compact (today 16 B,
      chunk-relative 5+5+5-bit position). Every render optimization today has (hidden-face culling, merging,
      frustum/occlusion culling, indirect draws, shadow caster culling, LOD tiers) must be rebuilt on blocks --
      inventory + status in VoxelFoundationPlan §4.6. Debug endpoint POST /api/debug/micro_cells added (not yet exercised live).
      F2.1 DONE (2026-11-11): GPU face builder voxfound/FaceBuilderGpu + shaders/voxfound_faces.comp, run merge
      (meshRuns; parallel per slice row; fewer quads than greedy), 8 B PackedFace, exact vs CPU (integration test
      VoxFoundFaceBuilderGpu, mutation-checked). 5.1 ms GPU per 256x160x256 window, naive kernel.
      F2.2 FIRST LIGHT (2026-11-11): POST /api/debug/voxfound_preview draws an engine-generated 32x32 m area at
      1/8 m (terrain + optional flora) through voxfound_face.vert + today's voxel.frag. Forest 80,552 faces =
      0.32 ms GPU draw. Faces cast no shadows yet; ambient occupancy doesn't include them (no visible defect attributed to that yet —
      the "dark trunk faces" claim was unmeasured, see plan §9a). Evidence
      docs/evidence/voxfound_f22_*.png.
      GOTCHAS (this build): MCP launch_engine fails silently here (python312 DLL not on PATH) -- start phyxel.exe
      from PowerShell with the uv python dir on PATH; MCP tools talk to 8090, so call the 8120 HTTP API directly.
      POST /api/camera does NOT move the render camera (status bar camera unchanged, no "Syncing Free Camera"
      log, even with mode:"free") -- EXPLAINED 2026-11-13 (F2.8): launched without --project, the launcher stays
      active and update() (which holds the camera sync) never runs. Launch with --project.
      F2.3 LEAF CARDS (2026-11-12): leaves are NEVER drawn as voxels in this engine -- billboarded materials
      (Leaf*) stay in the store/occupancy, emit no faces, and each exposed leaf cell becomes one 8 B card instance
      (foliage.vert fans 5 cutout cards). F2.2 drew them as cubes (my mistake; the "dark slits" in the bush). Now:
      CardSet-aware meshers + foliageSprigs (CPU) + FaceBuilderGpu 4th pass (axis-3 records), exact vs CPU,
      mutation-checked; voxfound_foliage.vert + FoliageRenderPipeline::renderVoxFound draw them as today's cards.
      Preview body: leaves "cards"|"voxels", sprigs_per_m2, templates [{name,x,z}]. A/B rig:
      scratchpad f23_ab.py (today's grid-3 tree spawned beside the 1/8 m one). Today's real card density is NOT the
      0.25 knob: micro leaves emit unthinned duplicate instances (oak: 4,536 instances / 3,847 distinct).
      Remaining visible difference: new canopy flat pale (not in shadow map, not in ambient occupancy).
      GOTCHAS: a build after a failed post-build (MSB3073) left phyxel_tests.exe with a NEW timestamp but STALE code
      (stub results) -- delete the exe to force a relink when results look impossible. Bash `python` hangs (Store
      stub) -- use PowerShell with the uv PATH. Unit tests also need the uv python dir on PATH.
      F2.4 SHADOWS (2026-11-12): preview faces cast into mid+near (ShadowMap::ensureVoxFoundPipeline,
      voxfound_face_shadow.vert), sprigs into mid (renderShadowVoxFound, voxfound_foliage_shadow.vert). Canopy
      shading is ALL from sprig casting. Measured at the same pose relative to each trunk (f24_species.py):
      kSprigsPerM2 = 4.5 matches today's oak + birch canopies (coverage, mean, p50). Preview body extras:
      {"stats":true} (what each pass drew), {"cast":{"faces","sprigs"}}. Ambient occupancy still excludes the
      preview (not needed for the canopy match; real fix = ambient over the new store, §4.4).
      TRAP: an A/B pose BETWEEN two trees sees one lit side and one shadowed side -- compare trees only from the
      same pose relative to each trunk. PowerShell 5.1 strips quotes in JSON args: f22_preview.py takes @file.
      F2.5 (2026-11-12): draw instance = the 8 B PackedFace; texture word from a 256x6 table at set 1 of the
      preview's own layout (set 0 untouched). 12 B vs 8 B build: 0 differing px (rec8_shot.py, leaves as voxels).
      LAUNCH TRAP: phyxel.exe links python312 -- put the uv cpython-3.12.13 dir on PATH or it exits silently
      (the MCP launch_engine did exactly that this session); the test exes' post-build steps fail the same way.
      F2.6 (2026-11-12): uniform-block skip in the face builder (block pass + row jumps), exact, forest build
      0.914 -> 0.391 ms device. Mutation lesson: a 7-layer block pass passed the first rig -- rigs for per-block
      logic need lone voxels on block CORNERS (first and last layer).
      Bash heredocs fail in this environment (cwd temp file error): write scripts to the scratchpad and run them.
      F2.7 (2026-11-12): chunk borders. Mesher.h Neighbours (border solidity bits) + Edges (implicit from Outside
      or Neighbours); subGrid/neighboursOf; GPU binding 4. ChunksAreInvisible (CPU + GPU, forest in 96^3 chunks):
      chunked unit faces + sprigs == whole region. GPU TIMING TRAP: absolute ms swing several-fold between
      sessions -- compare only on/off pairs from one run (or A/B kernels on the same exe by swapping the .spv).
      F2.8 (2026-11-13): FIRST F2 GATE RUN. Region preview built chunk by chunk (forEachRegionChunk + Neighbours,
      voxfound_preview {"region":...}); A/B switches hide_world / show_preview in ONE session. Scene = project
      VoxFoundGate (C:\Users\jack\Documents\PhyxelProjects\VoxFoundGate, game.json = Perlin s7 forest, chunks
      254..257 x 0..1 x 2..5; copy in docs/evidence/voxfound_f28_gate_game.json). Release, perf_harness 8 pairs x 5
      poses: SAME TIER at all poses (B-A +0.75 / +0.65 ms at the 7 ms overview poses, -3.2..-4.7 ms at the 25-48 ms
      ground poses). Leaf cards dominate both. The new faces cost more in main + shadow (no frustum / caster culling).
      Fixed on the way: stampFlora ground came from the area's own clamped column (chunk-dependent trees);
      GET /api/camera now reports the RENDER camera (was the input manager's).
      !! LAUNCH TRAP (the real "/api/camera desync"): phyxel.exe WITHOUT --project sits on the project launcher and
      update() NEVER RUNS (API + render work; camera sync, sim do not). Always launch perf/pose work with
      --project <dir>. A load_definition camera applies because the loader sets the render camera directly.
      Run GPU tests from build/ (cwd), or they skip silently (shader path relative; 0 passed, exit 0).
      F2.9 (2026-11-13): §4.6 item 3 per-chunk part (today's distance + frustum test on preview chunk ranges,
      {"chunk_cull":bool}). 0 px on/off; -0.57 / -0.85 ms at the ground poses, noise elsewhere. Prediction (-30-60%
      face cost) WRONG: off-screen faces were already cheap; the cost is on-screen overdraw.
      PIXEL-TEST TRAP: GI probes re-trace stochastically every frame -> 22-58% of pixels differ between two shots of
      a still scene. For pixel equality: /api/debug/foliage {"windStrength":0} AND /api/debug/gi {"enabled":false},
      control shot first (scratchpad f29_pix.py pattern).
      F2.10 (2026-11-13): §4.6 item 4 -- today's occlusion walk on block-solidity connectivity
      (Mesher.h blockFaceConnectivity / occlusionReach, {"occlusion":bool}). Red-first unit tests, 21/21. Gate forest:
      0 occluded (predicted), 0 px, no measurable cost; its win needs caves/interiors (1/8 m generators can't yet).
      Screenshot paths from /api/screenshot are relative to the ENGINE cwd (repo root) -- run rigs from there.
      F2.11 (2026-11-13): §4.6 item 5 + item 3 per block. ClusterCullGpu + voxfound_cull.comp (one indirect command per
      face cluster, GPU writes instanceCount) + voxfound_face_mdi.vert (origin per draw via gl_DrawIDARB). 0 px.
      Per-block clusters (26k draws) measured WORSE (+0.2-1.0 ms); 4-block default is neutral. Fixed on the way:
      host-visible buffers + a global pre-dispatch barrier made the cull pass ~1 ms (now 0.01 ms).
      TRAP: VulkanDevice never enables the 1.2 drawIndirectCount FEATURE (only checks the version) -- don't call
      vkCmdDrawIndexedIndirectCount without enabling it. Multi-line bash -c / heredocs fail here: use script files.
      F2.12 (2026-11-13): §4.6 item 6 caster culling. Mesher.h clipPlanesZeroToOne / casterBoxKept (today's chunk
      caster rule + light frustum, in the anchor frame). {"shadow_cull":bool} default ON: 0 px, -0.40 ms at
      overview_south, noise elsewhere. {"shadow_mdi":bool} (per-cluster light frustum + one multidraw per cascade)
      measured SLOWER (+0.09..+0.36 ms at 3/5 poses; 36-index per-command cost) -> default OFF. The near fit covers the
      whole 128 m region from inside it, so ground poses still cast all 480k faces into both maps (volume, not culling).
      TRAP: today's s_shadowFrustumCull (off) tests ABSOLUTE chunk boxes against the camera-relative light matrix.
      PIXEL RIG: diff the VIEWPORT box (y 45-670, x 242-1196); the full frame differs in the status-bar counters.
      F2.13 (2026-11-13): §4.6 item 7 first part -- the block LOD pyramid (Mesher.h LodGrid/lodBase/lodDown/
      lodScaleFace), levels 1/8..1 m from each chunk's 1 m margin area (RegionChunk::area). Half-solid rule (no
      fattening); material = own exposed voxels, else the AIR neighbours' surface (thin grass lies in the cell above),
      else volume (a volume vote showed dirt on 39 % of the floor at 1 m vs 6 %). {"lod_levels":3} builds,
      {"lod_draw":k} swaps without rebuild. Whole region: 1/4 m -3.2..-5.2 ms, 1/2 m -4.4..-6.8, 1 m -4.3..-6.5 (mostly
      shadow casters). Up close coarse levels are blocky; 1 m loses thin trunks -> F2.14 gates.
      F2.14 (2026-11-13): level by size on screen, PER FRAGMENT in voxel.frag (flags bits 16-31 = level/max/on/code;
      L = log2(d) + log2(8P/f), Bayer 4x4 band 1/2 level, keep-slack 1/4 level so both levels draw where they meet).
      Cost bound per cluster (cull pass, lo.w bits 24-27) / per chunk via lodLevelsForBox. {"lod_auto":true,"lod_px":P}.
      Level 1 starts at f/(4P) (272 m at P=1 -> P=1 is a no-op in the gate region). Gates 0 holes / 0 fattening (score
      with a margin -- a single threshold flags near-background pixels). P=8 -3.3/-3.5 ms from above, ground neutral,
      canopy_close +0.9 (band overdraw). Default OFF until coarse casters.
      F2.14b (2026-11-13): coarse casters ({"lod_casters":true}, default OFF): voxfound_face_shadow_lod.vert/.frag, own
      layout; texel floor log2(8*texel) inert here (mid 0.113 m). Casters MUST lag the main view one level
      (kLodCasterLag): without it a stipple of shadow dots on open ground (screen-pixel vs shadow-texel dither).
      Single-level chunks go through the plain caster pipeline. Win only from above at P=8 (-1.2/-2.4 ms); +0.2..+1.2
      elsewhere (band chunks draw two whole levels at 32 m bound granularity).
      F2.14c (2026-11-14): sprig -> coarse leaf mass handoff (build {"lod_sprig_level":h}, runtime {"lod_sprig":bool};
      default OFF). Sprig dither = vFade threshold 2(h+1/2-L) into foliage.frag (unchanged). No holes, but LOOKS FAIL:
      the mass is the cutout leaf CARD texture on solid faces (darker, patterned; not shadows -- checked casters off);
      whole frame only -0.2/-0.7 from above, +0.5..+0.7 at ground. Owed: a leaf-mass appearance matching the cards.
      F2.14d (2026-11-14): levels 2/4/8/16 m from the REGION pyramid (each chunk's exact 1 m level pasted into one
      region level, lodDown on the region; lodCut/lodPaste; test: chunkwise == whole, every channel). Build
      {"lod_levels":<=7}, runtime {"lod_max":n}. 7 = max the 3-bit maxLevel flag holds (32 m+ needs a re-layout).
      Look gate lodTopStats (view from above vs 1 m): top within 1/2 cell on the region. Coverage: P=8 0 px; P>=16
      the region's cut edge shifts <= P/2 px (not "0 fattening"). TRAP: judge looks against a LEVEL-0 REFERENCE render,
      not against "preview hidden" -- the card-cells-as-air fix covered "holes" that level 0 also shows (sprig gaps)
      and was farther from level 0 at 9/10 points: reverted. Owed: coarse card cell holding the ground surface should
      draw that ground (P=32 only here). Perf: no saving in a 128 m region (+0.1-0.2 ms at P=32).
      F2.14e (2026-11-14): GPU level build (LodBuilderGpu, shaders/voxfound_lod.comp; build {"lod_gpu":bool}, default
      true): exact vs CPU every channel (VoxFoundLodBuilderGpu), 0.58 ms per 272^3 chunk area; region level time
      11.7 -> 2.4 s (host copies dominate), region request 38.5 -> 30.5 s (generation 23-25 s is now the cost).
      F2.14f (2026-11-14): leaf-mass look = its OWN pipeline (voxfound_leafmass.frag, foliage.frag's card model);
      {"lod_leaf_look":bool}. TRAP: a branch in voxel.frag cost every preview fragment ~0.5-1 ms (shared shader,
      measured old/new sessions) -- never add branches to voxel.frag for a niche path. TRAP: two draw paths must draw
      in the same order (coplanar kept levels tie in depth; first drawn wins) -- leaf mass last in both.
      F2.14g (2026-11-14): two pyramids (solid + leaves, lodSplitCards; {"lod_split_cards"}, default OFF; A/B via
      {"lod_card_ab":true} + {"lod_cards_split":bool}). Fixes hidden tops/Stone/holes at P=32 but shows canopy-interior
      branches at P=8 (farther from level 0 at 8/10 points). Finding: those interior faces cut SPRIG overdraw 2-3.7 ms
      at ground poses (early depth). TRAP: voxfound_preview with lod_* + show_preview in ONE call drops show_preview.
      F2.14h (2026-11-14): leaf-fill knob (lodLeafMass, {"lod_leaf_fill":t}, {"lod_alt":{...}} + {"lod_alt_on"}): no
      fill closes the canopy gap (sub-voxel shading, not outline) -> off. Whole-frame A/B VOID: a game (Wow.exe) shared
      the GPU. TRAP: before any perf run check nvidia-smi --query-compute-apps for other GPU apps; the user games.
      F2.15 (2026-11-14): item 8, face direction culling, main view: per-(cell, direction) clusters over the same face
      buffer + a cull-pass test (faceGroupMayFaceCamera); {"dir_clusters"} / {"dir_cull"} default ON. 0 px,
      -0.30..-0.45 ms at 4/5 poses; commands x4.6 cost +0.68 at forest_floor_open (neutral there).
      F2.15b (2026-11-14): shadow casters by light direction ({"shadow_dir_cull"} with shadow_mdi; OFF): -0.85..-1.4 ms
      but light LEAKS where leaves hide a trunk face (casters are not closed surfaces); closed casters
      ({"closed_casters":true} build, {"shadow_closed"}) fix it but x2.31 faces, +1-2 ms.
      F2.15d (2026-11-14): cheaper closures, both measured and OFF: entry seam ({"caster_seam_depth"}) barely helps
      (canopy interiors have no cards); exit faces ({"caster_exit_reach"}, AWAY groups dir 6-11) exact only unbounded
      (= all main faces), chunk-exact only R<=7 (8-voxel area margin) where it still leaks 127 px; R=24 -0.1..-0.5 ms.
      Shadow light culling closed for now.
      F2.15f (2026-11-15): item 8 DONE -- {"mdi_compact"} default ON: the cull pass appends only visible clusters,
      merged (same chunk/level, contiguous faces, blocks of 8), IN CLUSTER ORDER (two dispatches), drawn with
      vkCmdDrawIndexedIndirectCount (drawIndirectCount now enabled at device creation). -0.07..-0.23 ms at 4/5 poses.
      TRAPS found: an atomic append scrambles draw order (+1 ms overdraw); merge block 32 costs the NEXT pass
      (leaf cards) +5 ms at forest_floor_open (unexplained); compacted commands need their own buffer.
      F2.16 (2026-11-15): item 9 built + EXACT ({"editable":true} region, {"edit":{...}}; 0 mismatches / 214 live
      verified edits) but its cost goal is not met: CPU 1 m 4.5 ms (whole-width rows); device rows exact but the
      synchronous readback waits 10-20 ms for an uncapped GPU -> CPU default, {"device":true} opt-in. Fixed: the
      F2.15f set-1 descriptor cache keyed on recycled VkBuffer handles (device loss on revision changes -- use the
      SDK's VK_LAYER_LUNARG_crash_diagnostic for device losses; validation hides races), and stale resident grids.
      F2.17 (2026-11-15): item 10 DONE -- {"face_pool"} default ON: FacePool spans (ChunkArenaAllocator) per chunk,
      device-local faces, edits copy only their spans + ClusterCullGpu::recordUpdate rewrites the cull table in place:
      next-frame upload 9-14 -> 0.17 ms, whole frame -2.3..-3.8 ms (shadow casters no longer read host memory), 0 px.
      TRAP found: staging replaced mid-frame destroyed the source of recorded copies (device lost) -> per-slot cursor.
      Owed: CPU reassembly 2.5 ms/edit, pool 1.6x live, re-measure shadow MDI / light-direction culling on VRAM faces.
      F2.18 (2026-11-15): T-junctions DONE -- {"tjunction":2} default ON: voxfound_face_mdi.vert grows each quad in
      its own plane by 1/16 px on screen (+ exact vertex sums): crack px 532 -> 1 over 5 poses, whole frame neutral.
      Metric: debug view 11 + isolated-pixel count, flora OFF (flora parts are ~1 px dots). Level 1 (exact sums) alone
      did nothing. Not covered: mdi-off direct path, shadow casters (<= 2 leak px).
      F2.19 (2026-11-15): F2 exit gate re-run. Whole frame new store faster at all 5 poses (-2.1/-2.1/-8.6/-7.1/
      -9.4 ms); memory 1.2-1.7x; 11-13 MB/frame. Pixel diff found + fixed dirt contour stripes (buildTerrainArea
      material layers; test TopVoxelOfEveryColumnIsTheSurfaceMaterial). Residual px = FC content gaps. Ground-pose
      frame time in BOTH stores is GI probe ambient on leaf overdraw (sprigs 24 ms -> 1 ms with GI off).
      Perf runs: GI ON is the default -- F2.18-era numbers were GI off. WoW can start mid-run: check after too.
      F3 is broken into F3.1-F3.5 in VoxelFoundationPlan §9b. F3.1 (2026-11-16) edit cost: a 1 m brush 0.53 ms
      median request to lists ready (p90 0.75; F2.17 path 7.1 ms same session; {"legacy":true} is the A/B), exact
      (verify + 0 px). Lazy rows, flood skipped unless a blocking bit flips, assemble in place + sprig spans.
      Edit timings vary up to 4x between sessions for the SAME work: always A/B in one session (ABBA).
      F3.2a (2026-11-16): RegionEdit's store is the BlockStore (545.5 -> 62.9 MB, exact); 1 m edit 0.66 ms median
      (gate 0.67 by 1.5 %): the brush writes voxel by voxel through set() + collapse (4 m +1.6 ms).
      F3.2b (2026-11-16): brushes {"edit":{"brush":{"at","size"}}} + {"pick":{...}} (DDA, air blocks skipped),
      whole-block writes, collapse(0.25) on the edit path. 1 m brush 0.50 ms, 1/2/4 voxels 0.19-0.24, pick 0.006.
      F3.3 (2026-11-16): codec v3 'PXF3' (BlockStore::encodeV3/decodeV3), world.db voxfound_chunk_blobs,
      {"save":true} / region build {"load_saved":true} / {"saved_clear":true} / {"store_hash":true}. Round trip
      exact live (hashes, 0 px, byte-identical re-save). TRAP: never read several fields in one constructor call
      (glm::ivec3(r.u16(), r.u16(), r.u16())) -- MSVC evaluates right to left.
      F3.4 (2026-11-16): convertPxb2 + region build {"source":"world_db"} (a saved world through the new store).
      Cubes exact; ninths by volume + "no material vanishes from a cell". Live on a COPY of CityBench_C25
      (Documents/PhyxelProjects/CityBench_C25_F34 -- opening a world adds the voxfound_chunk_blobs table to its db).
      Thin trims still lose volume (LogBirch -86 %); small leaf features draw bare (sprig density; FC).
      F3.5 first run (2026-11-16): exact under 1,000 verified edits + 10 save/reload batches (0 mismatches, all
      hashes equal, 0 px, byte-identical re-save). Edit cost on chunk borders 0.69 / 0.82 / 0.90 ms (face / edge /
      corner, size 8) > 0.67: per-touched-chunk overhead. Script confounded size with kind (fix: draw independently).
      F3.5a (2026-11-16): border edits re-plan a neighbour only on a flipped border bit, assemble only chunks whose
      lists changed, plan through the direction groups -- exact (480 verified live); uncontended corner 1.00 -> 0.48,
      edge 1.14 -> 0.72, interior 0.66: a full-block edit floods (0.35 ms), so the F3 line still fails for those.
      F3.5b (2026-11-16): BlockConnectivity (labels + union-find, local 3x3x3 test on close) -- exact, connect
      0.35 -> 0.003 ms, a one-block brush 0.28-0.36 ms median anywhere ({"legacy_connect":true} = A/B).
      F3.5 second run (2026-11-16): exact (1,000 verified edits, 10 reloads, 0 px, byte-identical re-save); every
      (size, kind) median <= 0.42 ms. F3 CLOSED.
      F4.1 (2026-11-17): fractureReference() (voxfound/FractureLab) -- all 8 fracture-lab rig predictions pass, exact
      vs the checker / deterministic / conserving / nested under 300 random hits; pictures f41_*.png (plan §9c).
      F4.2 (2026-11-17): BlockSummary + findLoose (block graph first, voxels only in dirty blocks) -- exact under
      400 random hits; on the engine-generated cottage the worst search is 8,558 nodes (8.3 % of 102,536 voxels).
      Found: the generator's stair treads + guard are unbonded on both grids (StructurePipelineGaps 2026-11-17).
      F4.3 (2026-11-17): the reference is integer arithmetic (planFracture host prelude); FractureGpu +
      voxfound_fracture.comp equal it in every channel (18/18 rigs, 600/600 random hits, first run); 1.5-1.8 ms
      device per break on a 131k-voxel wall, flat in pieces (whole-grid passes -- lever: the stressed box).
      F4 CLOSED: exit test met; the owner reviewed the crack pictures ("cracks look good", 2026-11-17).
      F5.1 (2026-11-17): extractBodies (voxfound/Bodies) -- loose pieces leave the world as bodies (grid, mass,
      centre, inertia, the hit's momentum shared) + crumbs; exact voxel-for-voxel conservation, 1e-9 mass props,
      momentum conserved (plan §9d).
      F5.2a (2026-11-17): BodySimRef (voxfound/BodySim) -- the engine's AVBD on voxel bodies (full inertia,
      symmetric voxel-on-voxel contacts, 26-neighbour exits, face-aligned samples, persistent capped manifolds,
      soft body-body impact start, hard-contact pass); 11/11 rigs after 7 recorded run-1 fixes; R6 momentum MISSED
      its 1e-6 prediction (4.7 % at 8 iterations). Owed: hard-contact fires per run (plan §9d).
      F5.2b (2026-11-17): BodySimGpu + voxfound_bodies.comp -- every F5.2a rig passes on the GPU (first run),
      within 0.33 mm of the reference on R1/R2/R4, bit-equal across runs; cost MISSED (8-19 ms / tick: a ~310-dispatch
      floor; levers in plan §9d, owed to F5.5).
      F5.3 (2026-11-18): bodies drawn with one transform (BodyDraw + voxfound_body.vert / _shadow.vert; one draw,
      poses camera-relative per frame; varied tile from the REST frame via one voxel.frag line). Live route
      POST /api/debug/voxfound_bodies on project VoxFoundBodies (tools/voxfound_f53_gate.py). At rest = the preview
      path (15/185k px above a +-1 control floor); 947 bodies MISSED cost (1.19 ms main, 18.5 ms face build).
      TRAP: launch_engine dies silently (no log) -- python312.dll not on PATH; prepend
      C:\Users\jack\AppData\Roaming\uv\python\cpython-3.12-windows-x86_64-none to PATH and Start-Process it.
      F5.4 (2026-11-18): rest / bake-in hybrid (BodyRest: chooseBakes / planBake / applyBake / restPass;
      BodySimRef::remove keeps warm starts). Conservation exact every tick (unit + live ledger). MISSED: near pop 40.8 %
      of the box (leaning pieces resample to steps; tile re-chosen), rigid share 33 %, bake 38 / 677 ms at 916 bodies.
      Live route keys "rest" / "bake_now"; harness tools/voxfound_f54_gate.py --api (run my engine on its own port).
      F5.5 (exit stress 100 -> 1,000 bodies) IN PROGRESS, prediction docs/evidence/voxfound_f55_prediction.txt (the
      budget proposal + order a / a2 / tunnelling / b / c / d). F5.5a done (2026-11-18): fused GPU solve, bit-equal,
      cost choice by awake count; per-pass profile (BodySimGpu::setProfile) shows the cost is K_PAIRS + K_HARD_BODY
      (serial voxel-corner narrowphase per body), 100 of 109 ms/tick at 1,025 bodies; a piece TUNNELS through the
      ground at 1,025 (solver rule, owed). Ladder test VoxFoundBodySimGpu.F55aLadder (~5 min).
      F5.5a2 done: narrowphase one workgroup per pair, BIT-EQUAL to the serial passes (setNarrowParallel(false) = the
      control); 1,025 bodies 108.7 -> 10.4 ms/tick. Left at 1,025: solve 3.2, world 2.4, hard_apply 2.3 ms.
      Tunnelling fixed: a corner that moved >= 1 voxel takes its contact from its swept path (BodySim.cpp sweep() /
      shader sweepWorld, the same rule); the path wins over escape; a start a hair inside a surface keeps that surface.
      F5.5a3 done: world test one workgroup per awake body (setWorldParallel(false) = control), bit-equal; 1,025
      bodies 7.1 ms/tick (blast 0.74). Profile at 1,025: solve 3.68, hard_body 0.71, world 0.70, pairs 0.58, sort 0.24.
      F5.5a4 done: primal per body on a 32-thread group (voxfound_bodies_primal.comp; indirect per colour, or one
      workgroup when <= 128 awake -- the two forms bit-equal; NOT bit-equal to the serial primal, setPrimalParallel
      (false) = control). 1,025 bodies 3.67 ms/tick, blast 0.48. Barrier lesson: the indirect stage only after the
      args pass (on every barrier it doubled the asleep tick).
      F5.5b done: the lab runs BodySimGpu by default ({"solver":"gpu"|"cpu"}); stepBegin/stepPoll (one submit, never
      waited on, bit-equal to step+read); asleepTicks on the GPU (fixedProps.w); a bake reloads the GPU (7-21 ms);
      per-body cull ({"cull":bool}, 0 px). Live gates: tools/voxfound_f55b_gate.py -- HOLD THE EFFECT CLOCKS
      (/api/debug/effect_time) and compare the VIEWPORT box (the status bar prints FPS); status {"pen":false} for live
      sampling (the CPU penetration measure stalls the frame for seconds at ~1,000 bodies). The VoxFoundBodies
      project is a 43 ms forest before any body -- solver timing in CharacterTestbed (5.2 ms). Lab pad clamped per
      axis (preview build limit 256). Body pass cost follows covered PIXELS, not faces.
      F5.5c done: the bake levers. planBake's cell test asked once per cell (BakeParams::cellSet; exact), a sphere
      grid per pass, RestParams::cap; the lab world is a RegionEdit on the engine's 32 m chunk grid
      (areaRegionChunks; RegionEdit::applyCells per baked body; {"preview":"region"|"area"}); BodySimGpu::edit
      (staged, recorded by the next command buffer, bit-equal to load; {"gpu_edit":bool}); the renderer keeps one body
      face copy per frame in flight (no vkDeviceWaitIdle per bake). Live: the whole rest call <= 1.9 ms (F5.5b path
      77-113 ms). Gates: tools/voxfound_f55c_gate.py (pixels | hitch [--control]). USE 127.0.0.1, NOT localhost (2 s
      per call here). CHECK FOR OTHER GPU LOAD (World of Warcraft ran through F5.5c's live runs). An unexplained ~60 s
      dt at a run's second frame shows in both paths. Region-vs-area preview differs by single edge pixels.
      F5.5d done: the exit live (tools/voxfound_f55d_gate.py ladder | seq | pop ...). Conservation exact at every
      rest call ({"ledger_every":true}); CPU per frame and the hitch within budget; OVER with levers left: every body
      awake 13.5 ms per tick at 994 (7.7 at 110 -- does not follow the count; {"wake_all":true}), draw at the peak
      1.45-1.75 ms, 45-57 ticks per second at 1,000 (steps found done 36-47 ms after submit, <= 4 ticks each). The
      "60 s frame" was the lab's CPU penetration measure on every non-status request -- now only on status. gpu_timing
      is a HISTORY of the last N frames: wait it out after a mode change (absent scopes are not zeros).
      F5.5e done: the awake pile's tick profiled (F55eAwakePileProfile headless on the lab's grid; the lab's
      {"profile":bool}; tools/voxfound_f55e_gate.py). The pile is the cost (headless = live; not WoW, not one tick per
      submit, not the path); a settled pile has 4x a falling one's candidates, 80 % capped; world test leads (4.7 ms
      at 994), broadphase 17-28 % (NOT the next lever); the biggest tenth of bodies alone costs 63-71 % of the tick:
      each pass waits for its busiest bodies (a body's work in one workgroup / one thread).
      F5.5f done: the world group split (BodySimGpu::setWorldSplit, profile-only diagnostic copies, bit-equal; lab
      {"world_split":true}; gate --split). The item tests are 96-98 % of the world group, run TWICE per tick (count,
      then write re-tests every item), the cap <= 5 %; the busiest body ~3,000 items on one 64-thread workgroup;
      HARD_APPLY tests them a third time. (The uv python on PATH for the engine launch has no numpy: run the gates
      from Bash.)
      F5.5g done: each world item tested once (BodySimGpu::setWorldOnce, default on; kStage 48 staged candidates per
      thread past the scratch, copied to the serial offset; bit-equal, a scramble red). World group -33-41 % headless,
      -36-38 % live; the tick only -8 % (MISSED). kStage 16 MISSED: the fallback threads sit on the busiest bodies.
      Measured on a GPU held at 94-100 % by another session's engine: 5 GPU suite device-time guards fail with the
      lever on AND off -- re-run them on a quiet GPU. (PowerShell 5.1 Get-Content/Set-Content mangles UTF-8 and adds a
      BOM: edit files with Python or the Edit tool.)
      F5.5h done: a big body's world items over up to 16 workgroups (BodySimGpu::setWorldSpread, default on; passes
      31-33 units / chunks / finish; bit-equal, scramble red, 0 fallback). Its cost was NOT measured clean: the GPU ran
      ~25-40x slow (another session's engine; F5.5g's untouched pass 160-240 vs 4.3-6.6 ms), contended ratios world
      -60-75 %, tick -31-43 %. F5.5f/g tests pin the spread off. The CPU suite's VoxFoundBodyRest.F55c... failure is a
      wall-time guard. Before trusting any device time, run F5.5g's test as a control: its two-test world group should
      be ~4-7 ms.
      F5.5i done: F5.5h's "contention" was WRONG -- its shader's worldFinish `Cand t[4]` slowed EVERY pass of the
      shared pipeline 25-40x (fixed: one Cand per thread per 64-item round, bit-equal). Clean: quiet suite 49/49 (the
      five device-time guards pass again); world group 1.0-1.4 ms (<1/10 of the awake tick); live awake tick 6.0 / 7.1
      / 10.8 ms vs F5.5e's 7.9 / 9.8 / 14.1. RULES: a shader change is measured first on an UNTOUCHED pass (F5.5g's
      test is the control); before any device timing check `Get-Process phyxel` for OTHER engines AND keep checking
      during the run (one started mid-session at 07:18 and was missed); the editor links python 3.12 -- put
      %APPDATA%\uv\python\cpython-3.12.13-windows-x86_64-none first on PATH or it hangs at startup with no port.
      F5.5j done: HARD_APPLY's items spread over chunks (setHardSpread, bit-equal; the third test stays -- reuse at the
      post-solve pose is not bit-equal, a cull not provably safe): hard_apply -53-67 %, the tick -11-18 %; suite 50/50.
      RULES: the tests load shaders/ from the repo root (NOT build/shaders); a new shader costs a DRIVER compile of
      ~1 min uncached, and a fourth inlined worldItem / a run-time gMode at the world chunk loop made it > 5-10 min (the
      test looks hung: one core busy, GPU idle) -- keep one worldItem site per mode and TIME the compile.
      F5.5k done (a measure): setPairsSplit -- NARROW tests every pair corner twice (count, then write: 77-89 % of the
      pairs group, about equal), BROAD 5 / 12 / 19 % (awake x bodies), the cap + emit 4-6 %; bit-equal; suite 51/51.
      F5.5l done: setPairsOnce (NARROW stages its candidates in the count, bit-equal): the pairs group -37-43 %, the
      tick -6-9 %; suite 52/52 on the re-run (first run 51/52: F55bGpuRestConservesAndReloads's one-sample reload
      guard 21.3 ms vs 20 -- it runs within ~1 ms of its limit inside the suite).
      RULE: a "quiet" watcher lists phyxel.exe, Wow.exe AND any phyxel_integration_tests.exe outside this checkout
      (another session runs its suite on the same GPU; F5.5k/l's watchers missed it).
      F5.5l's owed measures done: a quiet suite 52/52; the reload A/B (setPairsOnce off vs on, alone, 8 each)
      16.67 vs 16.86 ms -- the lever does not move it; inside the suite it reads 1.5-3 ms higher either way (the
      guard, <= 20, stays; a suite fail is read against this). VF_PAIRS_ONCE=0|1 env hook in that test.
      F5.5m done (a measure): setPrimalSplit -- one primal iteration is sums 32-41 %, the shared tree 29-43 %, the
      solve 11-24 %, the 32-slot dispatch floor <= 10 % (MISSED my >= 40 %).
      F5.5n (a lean primal) REJECTED: slower +5-23 %, reverted. F5 CLOSED 2026-11-21 BY THE OWNER'S DECISION (broad
      strokes first; scaling issues as they bite): ~8.1-8.8 ms per tick at ~1,000 awake vs the 2 ms proposal, MISSED.
      F6.1 done: MatSim's Config::lattice 8 (1, 1/2, 1/4, 1/8 m; FULL nests by 8), occupancy from a VoxelGrid
      (VoxFound::matSimOccupancy); every invariant + GPU parity on 1/8 m; the 1/9 lattice unchanged (default).
      F6.2 done (CPU): VoxelGrid::fill + VoxFound::WorldFluid (a growing box around the fill, equal to one box over
      the world once the head field is carried over on growth -- MatSim's pressure state persists across ticks).
      F6.3 done (CPU): rubble per world material (MatSim id 64+m), crumbsToPowder; conservation exact, piles rest.
      F6.4 done (CPU): WorldFluid hybrid (wake / PBF / settle / cell tick over the world box); all settle back, level.
      F6.5 done (live, bodies lab): rubble + pour, ledger exact, drawn = the rule; MISSED cost (CPU reference on the
      main thread: 4.1 ms/frame even quiet, 25-250 ms on the large wall) and water on an open floor (a 1 cm film, not
      drawn). F6 DONE in broad strokes.
      F7 started (plan 9f, section 7's order). F7.1 done: VoxFound::WorldReads + ChunkManager::setVoxFoundReads (the
      four reads routed to the new store, old semantics on 1/8 m); nav works unchanged on it. WorldReads.Cost is RED
      (typeAt 50-52 ns vs <= 50, the owner's call).
      F7.2 done: VoxFound::WorldStore (fillBox / paint / paintCanvas(1/8 m) / fromRegion; reads()); a realized
      building painted and walkable on the new store. Owed: part ids, interior carving, the other placers.
      F7.3 done (functional): voxfound_preview world_switch -- draws the region (= F2.19's B, 0 px) and routes the
      reads to it; nav works on it. OWED FIRST on a quiet GPU: D5 (perf_harness --ab docs/evidence/
      voxfound_f73_ab_config.json, 8 x 240 x 5 poses, VoxFoundGate port 8120) and a quiet re-run of
      VoxFoundBodyRest.F55cRegionEditEqualsFullRebuild (3.38 vs <= 3 ms twice, contended).
      F7.4 done: IWorldEditor + VoxelInteractionSystem::setWorldEditor (the switch sets the region's): break / place
      edit the new store (8/2/1 voxel brushes), reads follow, 0.44-0.68 ms per action. FOUND: an edited hole renders
      black (GI probes trace today's hidden chunks).
      F7.3b done: the light occupancy from the new store when switched (VoxFound::lightOccupancyOf +
      RenderCoordinator::setVoxFoundOccupancy); the switched ground's ambient was ~0 before (today's ground above it).
      F7.3's owed measures done (quiet): the switch costs 0 on the GPU; F7.3b's occupancy +5.9-9.8 ms at the ground
      poses (GI probes now trace the drawn ground; a lever if it bites); F55c's timing guard passes quiet.
      F7.5 done: DamageSystem::setDestructionOverride -> the bodies lab's "world" rig on a window of the switched
      region (fracture, bodies, rubble, bake), written in incrementally; ledger exact, drawn = simulated.
      F7.6a done: save_world saves the switched region (codec v3), the switch loads it (load_saved:false skips) --
      an edited world comes back hash-exact. MISSED save 208 ms / load 713 ms (31 chunks: all "edited" = differ from
      the generator). The gate world.db holds F3.3's saved edits: gate comparisons with F2.19 pass load_saved:false.
      F7.6b done: EditHistory -- switched region edits record box before/after; /api/undo|redo use it first; exact per
      chunk hash, 20 deep, ~0.3 ms. Blasts not recorded.
      F7.6c done: place/remove/subcube/fill/clear + GET voxel route to the region (cube = brush 8, subcube = brush 2,
      units:voxel); exact counts, each call undoable. Not routed: batch place, copy/paste/named snapshots.
      F7.6d done: editable regions build coarse levels 1..3, kept current by edits (dirty chunks refreshed one per
      frame), assemble keeps the drawn LOD. MISSED ~200 ms per chunk refresh (recorded lever). Levels 4-7 owed.
      F7.8 done: physics occupancy from the switched region (storeBoxes + grid overrides): characters / CPU bodies
      collide with what is drawn (4,000/4,000 probes; pit, pillar, live edits).
      F7.9a done: generation 1.4 -> 9.6 chunks/s (4 workers, exact); sprint budget 15/s MISSED (levers recorded).
      F7.9b done: stream:true recentres the region on the camera; edits carried exactly (stream cache + F7.6a load);
      streaming needs flora_window:"open". A shift = 4.5-7.2 s hitch (full rebuild).
      F7.9c done: background incremental shifts (4-thread generation, one chunk prepared per frame, a one-frame swap);
      exact vs a fresh build; sprint-speed walk stays on the world; worst slice 278 ms.
      F7.10 done: spawn_template on the switched world paints the 1/8 m template (voxFoundPaintCells, undoable).
      F7.11 done: build_structure v2 on the switched world (Deps::canvasSink: 1/8 m shell, seated, excavated, trees
      cleared, one undoable edit). Furnish / emit / settlements not yet.
      F7.12 done: settlement houses through the sink (4/4 exact, standable). Ground works (streets, paving, fences,
      wells, pads) still old-grid.
      F7.13 done: ChunkManager write hook -- StructureGenerator::place/removeVoxels + settlement clears write the region
      (centre-sampled), today's world untouched. Owed: streets live, undo > 16 M, canopy sweep 37 s frame.
      F7.14 done: tree-matter reads from the region (ChunkManager::setVoxFoundTreeCell): canopy sweep correct, job 41 -> 6.6 s.
      F7.15 done: furnish:true = the whole pipeline with hooked writes (template stamps, clearRegion, vegetation
      gate hooked; the footprint stage leaves today's placed objects alone); 20/20 plan, today untouched.
      F7.16 done: game.json world.voxfound boots straight into the switched world (4.7 s); save/relaunch exact.
      F7.17 done: the CA water sim's solids follow the switched world (switch + every region edit resync).
      F7 exit: suites recorded (no regression from F7); step 7 BLOCKED (ports listed in the plan's F7 status).
      F8 done (voxfound_f8_prediction.txt): 1,000 edits exact; 100 rapid breaks conserve exactly (two fixes);
      a 12-house town exact and 12/12 standable (fixes: median seat + foundation; the switched world's own play
      bounds -- today's clamped characters to its edge).
      F8.4 done: a switched-world structure registry (saved with the world); a new structure clears those it overlaps.
      The settle is unit-tested (core/voxfound/SettleRubble.h, VoxFoundSettleRubble; red = the open-only flood).
      F7.18 / F7.19: water spans ported (the step-7 gate: today_stream_off; ChunkManager span store; region edits run
      the span edit; edited spans saved / loaded).
      STEP 7 STAGED (plan section 9f "Step 7, the deletion -- staged"): D1 DONE (typed worlds: generator + DB overlay;
      DB-only: stored chunks; retired materials -> Default), D2 DONE (today's world never loads when switched: the
      streaming manager's switch + the game-definition loader gated), D3a DONE (legacy templates convert);
      GAP: the switched world is editor-only (packaged games / asset editor run on today's store) -> NEXT is the new
      stage D3-core (move it into phyxel_core as VoxFoundWorld) BEFORE deleting writers; D3-core parts 1+2 DONE
      (VoxFoundWorld in phyxel_core, hosted by the editor + GameShell; packaged games boot switched; two D2 regressions
      fixed: black world, clamped player); part 3 DONE (asset / anim editors on a switched stage, grid-8 save) --
      D3-scenes DONE (multi-scene games switched per scene, editor + standalone); D3b DONE (REORDERED: the opt-out
      removed -- switched is the only world); D3c DONE (1/9 m writers + Subcube / Microcube classes deleted,
      D3c-5 -8,896 lines, every gate held); D4 DONE (Chunk + its mesher / physics / codec / LOD / readers
      deleted, -24,426 lines; ChunkManager = the switched world's host) -- STEP 7 COMPLETE. Owed features
      with no 1/8 m feed: voxfound_f7_prediction.txt D4 RESULTS
      D4 FOLLOW-UPS (2026-11-28, voxfound_f7_prediction.txt "D4 FOLLOW-UPS"): emissive lights + fire, residency
      hold, validators, Python add/remove_cube, far terrain, chop contact+kerf, GLASS (clear set in the face
      rule + OIT pass) all fed + live-checked. scripts/startup.py demo now skipped in projects (it moved the
      boot region to the origin once Python linked again). S3-S6 (2026-11-28): mirrors (4 old mirror-pass
      defects fixed: camera-relative reflection, reflection UBO, its descriptor set, Y-flip; clip plane),
      glass casts no shadow, axe felling (per-tree notch + crown release), far terrain / far trees /
      structure proxies on switched streaming worlds (the generator handed over). NOW NEXT: reflection
      (S7-S13 done: sky, cards, grass in mirrors; glass shards; unvisited stand-ins; smoke fix proven; startup demo opt-in; unit suite green). F7 CLOSED 2026-11-28; integration carries only WaterCore's known two (owner: leave them, WaterCore workstream).
      -- generation
      writes only the new store, D3 the 1/9 m writers go, D4 the store + readers + opt-out go (61 files, 38 tests).
      NEXT (owed, in order): the
      step-7 ports ( 1/8 m furnisher (F7.21a the placer takes perM; F7.21b {"furnish":true} paints the 1/8 m library into
      the shell on the sink path; F7.21c lights + F7.21d item props + F7.21e fixture records with seats
      (registry-owned); F7.21f signage -- the 1/8 m furnisher COMPLETE; map: FurniturePlacer is pure, poses in 1/9 cells; StructureForge::run returns
      before furnish on the sink path; g8 furniture readable only by loadGridTemplate); bridges DONE F7.23 (grading
      F7.20); API units DONE F7.24 (batch / copy / paste / move / snapshots on the switched world), items' snap DONE F7.25 (the
      LOD template chain: not used inside the region -- the far tier is a question for the switch), items / LOD
      template units; nav units DONE F7.22 -- NavGraph cellsPerM 8 on the switched world); the global default ON
      (F7.27: projects without world.voxfound boot switched; opt-out "voxfound":{"enabled":false}). OWED before the
      deletion: (grass blades DONE F7.29; shadows / FPS were an early-capture artifact, withdrawn -- the switched
      Emberwake runs 132 FPS vs today's 81; the pits were saved F8.1 test edits, closed; grass follows edits DONE F7.30) the
      conversion cost (~2.2 min, 6.9 GB for 1,200 chunks).
      (Big worlds now convert whole; the +12.5 % on converted 1/3 m content is quantization by construction.)
      WAS: F5.5m (the primal split -- the primal leads live at every rung, 1.4-1.8 ms; at 994 pairs 1.6-1.7 and
      hard_body 1.4-1.5 follow) as a measure before its lever, with its prediction BEFORE code. Owed: the reload
      guard's margin in the suite; the uncached pipeline compile (~1 min); an overlapping pair must not sleep (a pair asleep 102 mm deep on the lab's wall);
      the ticks per step cap; the plan cost (19.6 / 121 ms at 916); the CPU reference's remove (warm-start re-key,
      5 ms); region-vs-area edge pixels.
      Then item 8 (direction culling). (The depth prepass is NOT a plan item -- don't substitute it.)
      Content: the 3 missing 1/8 m plant templates (fern, shrub_flat, tree_apple); spruce size.
    - **Matter representation review rev 2 (2026-11-10)**, `docs/MatterRepresentationReview.md`: four read-only audits +
      spot-checks. Finding: the C/S/M hierarchy's cost is STORAGE (cube 3 B vs microcube ~136 B heap object + string;
      main-thread re-mesh 2-13 ms/chunk), not static rendering (good, measured). Moving matter: per-face records, only
      debris GPU-resident (10 k cap), nothing moving in the occupancy pool. ~6 narrow read seams; 9 deep consumers.
      Proposed: D1 measure, D2 dense fine storage behind existing accessors, D3 march the MatSim grid. AWAITING OWNER.
    - **Then/also:** the GPU solver (sort particles by bin for coherent gathers; boundary reads), settle + wake at 257 k (host);
      the 1/9 m tail is no longer the bottleneck; the moving phase is (particle step floor ~3.5 ms, the
      whole-body wake's groups() 6 ms at 105k particles); fused particle kernels; download copy (~1.2 ms);
      **live dam break filmed 2026-11-09** (`hybrid_9_wakeR1_caauto.mp4`): the whole rig moves, so R = 1 m only staggers the lift; about 260 k particles for about 20 s, step about 400 ms/tick; settling (cells back only at about 23 s and 33 s although calm at about 20 s) is that scene's lever; the
      floor+absorb pair at 1/3 m, the pressure-rule cycle.
    - ⚠️ GPU MatSim tests find `shaders/*.spv` relative to the working directory: run them from the repo root.
    - ⚠️ In a fresh clone, put uv's `cpython-3.12` folder on PATH, or `phyxel.exe` exits silently (`python312.dll`).
    - ⚠️ Launch the lab engine with `--port 8120`. `--project` alone came up on 8090, the port reserved on this laptop.
  - **On a fresh checkout:** `git worktree add ../phyxel-matsim feat/matsim-lab`, or a plain checkout of the branch. Then
    `git submodule update --init external/glm external/imgui`.

- **▶ WATER CORE — ACTIVE (branch `feat/water-rethink`, pushed after every commit).** The design of record AND
  build ledger is [`docs/WaterCore.md`](WaterCore.md); **read its §30 then §0a first** (where things stand, what is next).
  **§30 is the plan of record:** track A (small-body physics, §30.4) is the current track. Work outside it gets a row in the
  drift log (§30.5) before it is built.
  **2026-10-24: aesthetics first** - the moonshot look, then fitted into the 30/60/120 fps tiers
  ([`PerformanceTiers.md`](PerformanceTiers.md), engine-wide); the old "2 ms water budget" is superseded.
  As of 2026-10-11: the small still pond is built on a 3-D Eulerian core (CPU reference + GPU default), with debris
  coupling, moving solids, droplets, a ripple layer, pond friction and size-dependent stone drag; the owner signed off
  the pond feel (2026-10-09) and the ripples (2026-10-11). **Next: §25 Phase H, small flowing water (a creek in a
  bench channel)**, then creeks in the world, rivers, shorelines (Phase G, paused). Slime/other liquids (§23) queued.
  Standing rules: small bodies first; no universal water level; nothing done until the owner sees it in motion;
  design-check before building; a question from the owner is answered, not acted on. Bench: WaterBench_Small, port
  8111 (`phyxel up`).

- **▶ PERFORMANCE PROGRAM 2026-09 — ACTIVE (branch `perf/lights-microvoxel-program`).** User goal:
  as fast as possible **without visual loss**, measured at real load (~100-building cities). **The
  forward guide is [`docs/PerfProgram2026-09.md`](PerfProgram2026-09.md) §17** (operating point,
  ordered next steps with how to measure each, correctness debts, and the city-benchmark runbook);
  the status header at the top of that doc says where things stand. As of 2026-09-26: the engine
  generates C-25…C-100 cities (25/59/72/104 buildings, projects `Documents/PhyxelProjects/CityBench_*`),
  the growth table exists, and the first city fix shipped (structure proxies the shader discards are no
  longer drawn: C-100 street 75.8 → 49.8 ms GPU, pixel-identical). Next in order: re-baseline, re-verify
  P-DP at C-100, visible proxy LOD (look change → user sign-off), shadows, walk-route hitches.

- **✓ VOXEL CRACKS + GLASS TRANSPARENCY — SHIPPED on `main` (2026-09-24), reviewer-signed-off.**
  Two current-state references, **read them instead of re-deriving**:
  **[`docs/VoxelDamageVisualization.md`](VoxelDamageVisualization.md)** (damage → 7 stages
  normalized by material toughness → world-seeded Voronoi cracks in `shaders/crack.glsl`; debug view
  **mode 19**; `crackStyle` per material) and **[`docs/GlassTransparency.md`](GlassTransparency.md)**
  (transparent = `Core::isTransparentMaterial`, alpha < 0.99, Glass only; WBOIT pass; no shadow;
  frosted cracks; **opaque faces behind glass are drawn**; the chunk-border ripple that keeps every
  edit route's borders correct). The full plan and build logs are in git at `f109fd64`.
  Traps a fresh session must not re-derive:
  1. **Cracks are full-cube only.** Sub/micro faces carry no damage bits, and every generated wall is
     sub-voxel, so generated buildings don't crack (V2, costed in the damage doc §9). Kinematic
     and debris voxels can never crack (`flags = 0` and a zeroed seed on those vertex paths).
  2. **Judge crack PATTERN in debug mode 19**, never in a shaded frame. Seven pixel statistics
     failed to see a chunk-seeded crack.
  3. **Glass changes need the reviewer's visual confirmation** before they are called done, and T
     (`tools/glass_transmission.py`) must be re-measured after any alpha/texture/OIT change.
  4. **Any edit route must end in a re-mesh of the edited chunk.** The border ripple then fixes the
     neighbour; `ChunkTransparentCullingTest` T8/T9 pin it.
  **Two cross-cutting facts:** `tests/CMakeLists.txt` links `phyxel_core` ONLY, so **no unit test
  can reach the editor-hosted HTTP API** (`apply_damage`, `/api/world/voxel` live in
  `editor/src/Application.cpp`); API assertions must be L4 rigs. And a **Flat world's surface is
  y=16** (`kSeaLevelY`), so a rig built below it is buried and renders nothing.


- **★ BESTIARY FORGE II — FULL SRD COVERAGE (336/336 bound), W1 SHIPPED 2026-08-22.**
  Every D&D stat block the engine ships now resolves to a spawnable rig. Coverage is
  **generated, not hand-written**: `tools/creature_forge/bindings_map.json` (archetype rig →
  stat blocks, per-member tint/scale/alpha/approx) → `gen_bindings.py` →
  `resources/monsters/visuals/bindings.json`, validating every id bound exactly once + every
  rig able to play Idle/Walk/Attack/Death **through the engine's real resolution** (literal
  clip / humanoid `death_front|death_back` probe / unarmed moveset / animationMapping). That
  gate caught the Quaternius families on first run (fauna attack = `Attack_Headbutt`, monster
  pack = `Punch`) — both now carry archetype-level mappings instead of firing damage on a
  stale clip. **KEYSTONE: per-character tint+alpha** (`RagdollCharacter::setRenderTint/
  setRenderAlpha`, baked into the RenderCoordinator instance blob, invalidated via
  `bumpPartsVersion`) — forge rigs bake explicit box colors that `appearance.skinTone` cannot
  touch, so tint is the ONLY recolor lever for them: it gives 10 dragon colors per age tier,
  palette families (winter wolf, polar bear) and incorporeal alpha from single rigs.
  **Status 2026-08-22: COMPLETE — 336/336 on final-fidelity rigs, ZERO approximations.**
  The backlog is empty and `test_no_stat_block_is_still_approximated` keeps it that way (an
  `approx` tag reappearing fails the suite, so the coverage claim cannot rot silently).
  ~35 archetype rigs total. Highlights: binding
  factory + 336 coverage · quadruped set (feline/rodent/reptile/pachyderm/ape) · raptor +
  theropod · **serpent, shark, ooze, plant, swarm = zero-leg rigs** (engine allows it: plans
  iterate whatever legs[] holds, foot IK is 2-leg opt-in, grounding sweeps from the root) ·
  cephalopod + scorpion + beetle on the ARACHNID contract · taur (quadruped barrel + humanoid
  torso) · **all 40 dragons from ONE spec × 4 age-tier builds × 10 binding tints** · 10
  humanoid variants (goblin/orc/skeleton/zombie/troll/devil/golem/elemental/hag/angel) +
  giants on the ogre rig · **the five exotics** (W8): hydra (five necks, each its own chain —
  odd fan-out has no mirror partner; they spread OUTWARD before rising or they share one
  column and steal each other's voxels), tarrasque (Gargantuan biped on the theropod's balance
  solution), dragon turtle (a carapace is a swept tube whose radius dwarfs its length, on its
  own horizontal spine; `exp` 3.2 flattens it toward a slab), otyugh (tripod — centreline
  foreleg pumping at DOUBLE rate so it lands with each rear leg in turn), xorn (three-fold
  radial, nothing mirrored; walk hand-phased in thirds because `mirror_phase` offsets a chain
  against a partner these legs do not have).
  ⚠️ **`attack_reach` measures the head against the BIND front**, so a rig whose neck already
  sits extended at rest gains almost nothing from rotation — the lunge has to actually travel
  (it refused the turtle and the otyugh until their `tz` roughly doubled). ⚠️ **`walk_speed` in
  a spec is for LEGLESS rigs only**; a legged creature trusts the measurement (the gate caught
  a hand-guessed 0.62 on the xorn against a measured 0.255).
  **TRANSLUCENT CHARACTERS (W6) SHIPPED**: alpha now survives the shader chain
  (character_instanced.vert + character.vert varying vec3→vec4, character.frag outputs
  fragColor.a), a blend-enabled **depth-write-off** pipeline variant sits beside the opaque one
  (`getTranslucentInstancedCharacterPipeline`), and `RenderCoordinator` draws translucent
  characters in a SECOND pass after the opaque ones (`CharacterDraw.translucent`, filtered by
  `renderInstancedCharacters(..., translucentPass)`). ⚠️ The shadow exclusion is a SEPARATE
  list: `m_charBatches` is built independently of `m_charDrawsMain`, so filtering the main
  draws alone left ghosts casting solid shadows (measured: drawn_shadow 3 of 3). Translucent
  characters are now skipped when building `m_charBatches`. Verified live: ghost + specter
  see-through with grass visible through them, opaque orc unchanged in the same frame.
  Pinned by `tests/scene/CharacterTranslucencyTest.cpp`.
  ⚠️ **SCALE TRUTHS (cost several hours; do not re-derive):** `voxel_size` is applied in SPEC
  space and `target_height` rescales AFTERWARDS, so (a) box count is **scale-independent** —
  every dragon tier is 994 boxes, coarsening the grid for big creatures only destroys detail
  and empties thin bones; (b) anything derived from the grid is in spec units — the collision
  capsule was, giving an ancient dragon a wyrmling's radius (now derived from the finished rig:
  0.73/1.03/3.12/5.86 across tiers); (c) gate tolerances expressed in voxels must use
  `Compiled.voxel_world` (voxel × applied scale) or a spec fails purely for being large.
  ⚠️ `measure_walk_speed` needs a planted foot — legless rigs must author `walk_speed` in the
  spec (a degenerate measurement now warns). Plan:
  `C:\Users\jack\.claude\plans\starry-humming-magpie.md`.

- **★ BESTIARY FORGE — 12 D&D SRD CREATURES + FULL RPG WIRING, SHIPPED 2026-08-21.**
  Two lanes: **creature_forge specs** (dire wolf, boar, brown bear quadrupeds; giant spider
  arachnid; young red dragon + griffon dragon-class with folded MEMBRANE wings — ground-only,
  flight punted) via `tools/creature_forge/bestiary.json` manifest
  (`gen_creature.py --manifest ... [--only id]`), and **humanoid variants** (goblin, orc_warrior,
  skeleton_warrior, zombie, troll — plus reused ogre.anim) via
  `tools/anim_pipeline/derive_humanoid_variant.py` + `humanoid_variants.json` (same 65-bone
  skeleton + 84 clips + clip_meta = full melee/IK/death stack free). All combat species carry
  idle/walk/attack/death, attack clip_meta (hitFrameFraction), and FULL generated body plans
  (Attack/Death clipDefaults). **RPG wiring:** `resources/monsters/visuals/bindings.json`
  (monsterId → rig/mapping/faction; NOTE srd ids are HYPHENATED: dire-wolf, brown-bear) →
  `MonsterVisualRegistry` → **`spawn_encounter`** (MCP + `POST /api/encounter/spawn`): resolves
  stat block + binding, spawns Combat NPCs on a golden-angle ring with a SHARED faction (empty
  faction = hostile-to-all = pack fights itself), HP from averageHP, `NPCEntity.monsterId` set so
  turn-based `CombatAISystem` uses the real stat block (registry is lazy-loaded there — it had NO
  loader call anywhere before). L4: dire wolf spawned behavior=combat HUNTED AND KILLED the test
  player unaided; death clips end down and hold (gates: required_clips, death_pose ≤65% centroid).
  ⚑ Forge bug fixed 2026-08-21: `_mirror_axis_keys` wrapped a non-looping clip's final key to t=0
  (mirrored side snapped to end pose instantly) — caught by the anim_integrity gate on the
  spider. ⚑ Structural spec rules the gates enforce: lunges on the ROOT bone only; attached-chain
  root joints inside host mass; modest joint angles (mid-chain boxes belong to a joint they sit
  before). ⚑ SRD 5.1 attribution: `docs/ATTRIBUTION.md`. Punts logged in StructurePipelineGaps
  2026-08-21 (flight, natural melee family, defender AC, Quaternius overlap, boot-time registry
  load).

- **CREATURE FORGE — SHIPPED + L4-VERIFIED 2026-08-21 (`tools/creature_forge/`).**
  L4 evidence (Release, LodTest streaming world): FaunaSpawner spawned 4 forge_ibex from
  biomes.json (proof: each fauna spawn logged "Loaded Animations (2)" — forge_ibex is the ONLY
  2-clip fauna rig; natives are 12-13), all wandering; render stats 5 characters / 2,621 parts /
  **dropped 0**. Spawn+ground+walk verified visually in CharacterTestbed (Debug); an RGB probe
  rig proved per-box .anim colors reach the renderer with correct channels. ⚑ NEW GAP LOGGED
  (StructurePipelineGaps.md 2026-08-21): character parts wash out under direct sun / go
  slate-navy in ambient — engine character-lighting issue affecting ALL rigs, not a forge
  defect; keep spec shading gradients gentle. Python port of the
  anyCreature ACS compiler front half (MIT; verdict + full eval: `docs/EngineAdvancesResearch.md`
  §9): one JSON spec (joints → chains → swept superellipse volumes → curve/spike/membrane/fin/
  eye/paw parts → degree keyframe tracks with `mirror_phase`) compiles to a voxel `.anim` rig
  via `anim_pipeline/anim_format.py` — membership-function voxelization at 0.05, greedy
  per-(bone,color) box merge, explicit per-box colors, `ground_ref` + measured walk `Speed`
  (finalize_quadruped in-process). CLI: `python tools/creature_forge/gen_creature.py
  specs/ibex.json --out resources/animated_characters/forge_ibex.anim --target-height 1.05`.
  Deterministic gates in `creature_forge/checks.py` (balance/limb-clearance/root-containment/
  anim-integrity/budget ≤13107 boxes/anim_lint); 32-test suite `tests/test_creature_forge.py`
  (reference = vendored anyCreature wolf; balance gate proven red on a cantilever spec).
  First species **forge_ibex** (31 bones, ~1.4k boxes, quadruped names: exact Pelvis/Chest +
  *Paw*/*Tail*) wired as Tundra(w2)/Snow(w1) fauna — `FaunaSpawner::walkSpeedFor` ibex=0.790
  (5%-consistency test pins table vs clip Speed). ⚑ Anim parse cache never invalidates:
  regenerate → RESTART engine. ⚑ Never name outputs with wolf/spider/dragon substrings
  (CharacterVisualResolver filename trap). ⚑ `proportion` gate is WARN-only (the extracted
  0.923 threshold blocks anyCreature's own wolf — re-derive before hardening). Deferred: AI
  silhouette-recognition gate as a skill over `orbit_screenshots`; `coil` curve op.

- **★ WORLDFORGE — M0-M2 BUILT + Release-L4-VERIFIED 2026-08-16 (docs/WorldForge.md).** The
  world-scale planning layer over terrain-v2: settlement SITING (scored hydro-grid candidates:
  relief/water/biome, derived per-site seeds), inter-settlement ROADS as a generation-time
  field (`ColumnSample.roadClass`, riverOrder pattern — pure f(world position), seam-free,
  flora-gated corridor, Dirt/Gravel/Cobblestone by class from settlement_program.json), and an
  orchestrated realization job (`worldforge_build`: streaming-focus residency → per-site
  `SettlementBuildService` with the plan's seed → `WorldForgeLedger` checkpoints in
  world_meta). User decisions: bake job (not lazy stream-in), gen-time roads (not runtime
  paving), region scale 3-8 sites. 37 unit tests red-before-green across 4 suites; **live
  Release run: 3/3 sites built (town 7 bldgs + 2 villages, 1 lot failure honestly surfaced),
  idempotent re-run = 0 queued, plan hash 5102375980102752933 stable across process restarts,
  DB deletion, and Debug/Release**. Roads verified voxel-by-voxel (gravel band scan) + visually.
  Also shipped: **recipe-seed authority fix** (applyRecipe adopts recipe.seed — the DB finally
  owns it), `ChunkManager::setStreamingFocusOverride` (+`worldforge_focus` debug command),
  `/api/worldforge/*` + MCP tools, canonical test world `worldforge_test.json`.
  ⚑ **Debug streaming crawls ~7 chunks/min in forest** (flora stamping) — generation_pending
  pinned at its 48 cap LOOKS like the pump-death bug but is crawl; verify on Release only.
  ⚑ **Never teleport the player into unstreamed terrain** (falls forever, chunks can't follow;
  one silent crash) — use the focus override. ⚑ Remote-site residents fall through evicted
  chunks → worldforge builds pass residents:false (gap logged). V1 punts logged in
  StructurePipelineGaps 2026-08-16 (bridges/grading/street-fusion/live-apply/far-roads/lazy).
  **M3 COMPLETE 2026-08-17** (`WorldForgeStressTest` + live): 8-site/2048u world built 8/8
  on Release (4 lot failures honest, idempotent re-run), Mountains world degrades honestly,
  delete-DB regeneration reproduced the road scan CELL-EXACT (88/88 Gravel), road walkability
  measured 0% (canonical) / 0.69% (mountains) unclimbable 1u steps. New hazard logged: the
  player at spawn falls while a bake owns residency (park/respawn around bakes). Small
  remainders: full TraversalProbe agent-walk, road-arrival street orientation. Memory:
  `project_worldforge.md`. **COMMITTED 2026-08-18 (5c09b04b, dc1b1339, 8681c65c) plus:**
  **BRIDGES V1 (eedf0bd7)** — every order≥3 crossing bakes a `WorldForgeBridgeSpan`;
  `generateChunk` emits a Wood plank deck (the one above-surface emission; crossing
  detection moved to the carve-accurate meander-warped `channelAt` at 2 u steps — the raw
  FlowField line sits ~a channel-width off the carved bed; L4 voxel scan + ravine
  screenshot, `BridgeVis` project; bridges changed ALL plan hashes → pre-bridge ledgers
  refuse re-runs by design). **ContinuousLodPlan M4 RAN (9c9a249f)** — the density wall is
  measured retired at the settlement operating point (merge ON 269,618 faces / 135-145 FPS
  vs OFF 1,764,780 / 27.5 FPS, Perlin hills + 25 engine-built buildings; the historic
  24-26 ms shadow wall reproduced un-merged at CONSTANT 466 draws → shadow cost = instance
  volume, not draws; §7b M4 RESULT + docs/evidence/lod_m4_density_wall.jsonl).
  **RESIDENTS PERSIST (5c2be28b) + STREET ORIENTATION (1caaf2b8), 2026-08-18:** locations
  persist in `world_meta["locations"]` at every save point; the new `ResidentSpawner` (the
  FaunaSpawner pattern) re-derives townsfolk from them — per-settlement clustering (each
  keeps its own tavern), spawn on ground-resident, despawn BEFORE evict (the y=-233k
  free-fall hazard closed by construction), identical deterministic respawn on reload
  (L4: same 7 names back after restart). NPCs are never stored. And settlements now turn
  their main street toward the first arriving road (`street_axis` from the plan;
  `chooseStreetAxis` bounded preference — terrain still wins). Physical street↔road paving
  junction remains the logged gap.

- **★ CHIMNEY FORGE — SHIPPED 2026-08-10 (`HearthForge`).** The chimney was the last
  structural element built AFTER the shell: the furnish pass stamped a stack into a
  finished building, **displacing ~600 already-built cells per tavern** (measured in
  this repo's own log: 354 + 263 on a 2-hearth tavern). It is now part of the SHELL.
  - **Pipeline change:** `floorplan` sites the vented built-ins as PROGRAM fixtures
    (`StructureForge::siteHearths` → `HearthForge::siteIntoProgram`, running the SAME
    FurniturePlacer algorithm furnish will run, so the poses cannot diverge — pinned by
    `HearthForgeTest.SitedPoseMatchesTheFurnishPass`); `realize` paints body + stack into
    the `MicroCanvas`; `furnish` lost the pass entirely (and its `chunkManager`).
  - **The flue is AIR carved after the masonry**, so floor slabs and the roof deck yield
    by construction — **displaced == 0, verified live** (no DISPLACED warning on a
    2-hearth tavern that previously logged 617 cells).
  - **The flue now reaches the fire.** Every preset carves a throat through the mantel;
    the old stack sat on a SOLID template mantel, so there was no fire→cap air path at
    all. `ChimneyIntegrityTest` proves it with a FLOOD FILL on the canvas.
  - Hearth bodies are GENERATED from grounded presets (`object_dimensions.json` canon),
    not spawned templates — the `fireplace`/`forge_hearth`/`oven_bread` templates still
    exist for hand spawning but structure-gen no longer uses them.
  - Stack columns are reserved for the storey ABOVE (both at siting and furnish time);
    a stack that would rise through the middle of an upstairs room REFUSES the shell.
  - `AssemblyPlan::hearths` records each one (mantel / flue rect / measured flame
    anchor); `featureAt` answers `"hearth"`; the fire light comes from that record.
  - **FUEL + FIRE (same day, user-directed):** the burning logs are ITEM PROPS now,
    not painted `Log`/`glow` masonry — `firewood` + `flaming_log` fine-voxel items,
    count scaled from the firebox depth (3 in a standard fireplace, capped at 4).
    The flame + firelight are DECLARATIVE ITEM EFFECTS (`items.json` `effects`), the
    torch mechanism — so a lit hearth RELIGHTS ITSELF on reload, which a build-time
    VFX field could never do. Exactly one billet is lit: every effect light is a real
    point light and `MAX_POINT_LIGHTS` is 32.
    Two engine-wide defects fell out and are fixed: **(a)** every item prop was
    takeable (`registerItemProp` always added a pickup point — the inn sign and the
    rugs were pocketable); `ItemDefinition::fixed` now suppresses it. **(b)** item
    props did NOT reload in place — the reload path rebuilt from the placed object's
    INTEGER cell and never restored `localCOM`, moving the prop and mis-anchoring its
    effects (torches and lamps too). Both paths now share
    `ItemPropManager::buildPropGeometry`, and the exact resting pose persists as
    metadata. Verified: fire light y 17.7447 before save == 17.7447 after cold restart.
  - **NEXT (staged, needs a grounded archetype sheet first):** the hearth TYPOLOGY family
    — a wide hooded INGLENOOK in stone for the tavern, brick only for later/high-status.
    See `docs/structure-generation/ChimneyForgePlan.md` §"Then: hearth typology".

- **★ CURRENT FOCUS (2026-08-06→07): ITEMS EVERYWHERE — structure gen places real item
  props; interaction polish. SHIPPED + L4-verified**, commits `908a911c`/`d279683a`/
  `9ab4a9f9`/`29f39ed7` (+ doc syncs). The fine-voxel item class (see the 2026-08-06
  entry below / `docs/FineVoxelItems.md`) is now what generated interiors are DRESSED
  with:
  1. **Taverns set their tables** — `StructureBuildService` spawns pickable tableware
     via `Deps.itemProps` (static-first, no bodies, parented → rebuild cascades). Spots
     come from `FurniturePlacer::placeSurfaceItems`: the ACTUAL placed fixture pose
     (spawnTemplateMicro rotation convention, pivot=mmax), occupancy-raster **multi-plane**
     (a back bar stocks ALL its shelves; filters: extent ≥2, fill ≥60% [rim rings], area
     ≥20, cap 4 planes), rim inset + min-spacing grid, surface-exact Y.
  2. **Density scales with area** — recipe `count`/`per_area` fields (taproom: 9 tables,
     17 stools, 5 bar stools on a 16×20 build); seating `placeNear`-anchors to the FIRST
     (centred) table; bar stools line the bar.
  3. **`as:"item"` recipe realization** — rugs are `rug_woven` props on chamber floors;
     `back_bar` ships EMPTY shelves (baked Glass bottle lumps REMOVED from
     `gen_back_bar`) and gets a fixture-keyed bottle set (`surface_items."back_bar"`).
  4. **Vegetation gate** — builds never generate through trees: overlapping placed tree
     templates removed WHOLE (content test `DamageSystem::isTreeMatterCell`, registry
     included), residual tree voxels flood-cleared (bounded, whole-tree); tree matter
     never sets the pad level; `keep_vegetation:true` refuses. `VegetationGateTest`
     headless red-first; L4 croft-over-tree cleared 963 cells.
  5. **Interaction feel** — static items rest EXACTLY on their surface (+0.003 only —
     the stacked 0.01+0.02 lifts read as hovering); item clicks aim along the CURSOR
     ray (`VoxelInteractionSystem::lastMouseRay()`, NOT cameraFront — that only matches
     the cursor at dead screen center) and hit-test TIGHT posed prop AABBs
     (`ItemPropManager::worldAabb`), not full-cube registry boxes.
  ⚑ Gotchas paid for: direct `schema:"v2"` builds need explicit `"typology"` +
  `"footprint":[w,d]` ARRAY (the type→typology alias lives only in the v1 path — you
  silently get hall_house); the recipe registry is process-global (tests MUST
  `clearRecipes()`); every `/api/structure/build` returns the 5s queueAndWait timeout
  but still completes — watch phyxel.log, anchor greps at CURRENT EOF (stale-log
  matches burned two waits this session).
  **TODOs saved from this session:**
  - Grass blade shadows DEFAULT OFF (user call): the ~40 u near-cascade coverage reads
    as a giant dark CIRCLE from elevated cameras. Fix = radial blade-shadow strength
    fade at the cascade edge, then re-enable. `docs/NearShadowCascade.md` §Known issues.
  - `candle_stand` → item conversion blocked by scale mismatch (floor stand vs table
    candlestick item); barrels/signs stay baked (no fine item equivalents yet).
  - World-gen (non-placed) interlocked canopies: the voxel flood can strip a NEIGHBOR
    tree's canopy inside its bounds (placed trees are now removed object-wise, exact).
  - CharacterTestbed world carries pre-fix artifacts near the test croft at (36,36):
    a ghost `forge_autumn_l_1` registry entry + one bare-trunk neighbor (do NOT
    `remove_placed_object` the ghost — its region now contains the house).
  - Cursor-ray click fix is L4-live but needs a REAL-mouse feel pass (synthetic clicks
    get eaten by ImGui focus).

- **PRIOR FOCUS (2026-08-05→06): LARGE CONTINUOUS WORLDS — LOD unification + shadow
  cascades. CAMPAIGN COMPLETE**, committed as `12b52315`/`efecd42b`/`9da9c84a`/`f33c4447`.
  **[`docs/LodTierLedger.md`](LodTierLedger.md) is now THE maintained inventory of all 8
  distance-tiered render systems** (levels, live thresholds, transitions, invalidation,
  standing rules) — read it before touching ANY tier. Shipped + runtime-verified:
  1. **Stale-structure-proxy bug FIXED** (low-poly building stayed solid over the real one):
     `structureGateProbe` pure gate with the tree path's three escapes, red→green
     `StructureLodGateTest`; reconciling proxy lifecycle + frame-deferred GPU graveyard;
     far-terrain `maxDistance` invalidation + stationary `terrainHidden` recheck.
  2. **Observability (user mandate "measure where LOD kicks in")**: `GET /api/debug/lod_report`
     (live thresholds + per-tier level histograms + `solid_proxies_in_band` regression
     detector), `POST /api/debug/lod_probe {x,y,z}`, **`GET /api/debug/load_state`** (all
     loading-queue depths + `settled` verdict — gate every measurement on it), and
     `tools/lod_ladder_probe.py` (measured switch distances → docs/evidence/lod_ladder/).
  3. **Ladders densified**: structures = full 6-level chain incl. ⅓-voxel L0 (live L0..L5);
     trees select levels PER-INSTANCE (complementary Bayer partitions, `levelBand`),
     distance-gated <700 u (straddle measured ~2 ms); ladder now RUNTIME-tunable:
     `POST /api/debug/far_terrain {"tree_ladder":[d1..d4]}`.
  4. **THREE SHADOW CASCADES** (`docs/NearShadowCascade.md` = the canonical record): near
     40u/4096² (grass casts ONLY here — blade shadows resolve), mid 420u/8192², far
     1600u/4096² (the whole LOD band casts+receives; 4-frame cadence; COARSEST-level
     casters; recording frame ≤7.4 ms). Receivers min-compose adjacent maps.
  5. **Honest perf verdicts (docs/evidence/dense_forest_perf_20260806.txt)**: shadow
     draw-batching has NO win at any operating point (the celebrated 11→5 ms was a
     regression silently dropping foliage casters — fixed; multidraw stays ON as
     correctness-neutral); **M5 settled** (6-index quad breaks the pass 4.785% vs 0.022%
     control — camera-convention winding vs light-relative BACK_BIT; 36 required); mid
     shadow cost = vegetation caster volume (~5-6 ms foliage) = next lever; far-tree tier
     ~8 ms = raw vertex volume = LOOK tradeoff (sweep the runtime ladder by eye).
     Baselines: dense-forest ground **~47 FPS** (all casters), sparse horizon **188 FPS**
     (`PhyxelProjects/DenseForestPerf`, streaming Perlin seed 88842, flora 0.95;
     **ProvingGrounds was DELETED** — old pose references are dead).
  6. Foliage 512u hard pop → Bayer dissolve (last 10% of radius). Remaining pops: only the
     far-LOD saved-chunk tier (needs chunk-pipeline fade plumbing + a saved-chunk world).
  OPEN follow-ups (scoped, with numbers): foliage caster density/LOD in the shadow pass;
  rigorous n≥15 tree-ladder sweep; M6 compute binning (~2-3 ms + GPU-culling architecture);
  6-index + CULL_NONE shadow pipeline experiment; multi-pose Release perf-ladder stamp.
  ⚑ Traps this campaign paid for: `build_shaders.bat` is an EXPLICIT list (new shaders must
  be added; "cannot open shader" init errors are loud in phyxel.log — grep BEFORE debugging
  shader logic); shadow pipelines bake a STATIC viewport (create against the map they render
  into); debug probes must be flat colors (haze masks term modulation); when a toggle's ON
  path draws LESS its "win" is a bug — compare caster counters both sides.

- **PRIOR FOCUS (2026-07-21→23): PLAYABLE TOWNS — residents living in generated
  settlements** (continues Settlement Morphology v2; standing user directive: towns must be
  **walkable BY CONSTRUCTION** — fix the generator, don't just make NPC pathing cope).
  Shipped across three sessions (each auditor-PASSed unless noted):
  1. **Settlement nav rebuild** — `build_settlement` ends with a full `buildNavGrid()` unit
     (street/terrace terrain used to leave the grid empty → `navgrid/path found:false`).
  2. **Typed locations** — every v2 build derives + registers a `LocationMarker`
     (`StructureRealizer::deriveLocations`: tavern→Tavern, shops→Work, dwellings→Home;
     front-door anchor, `snapToStandable` outdoor snap in `placeAndRegisterImpl`); building
     semantics persist as placed-object metadata `building` {typology, rooms}.
  3. **Residents** — `ResidentPlanner` (one NPC per building; sleep 20-6 @home, trades work
     own shop, evenings @tavern; ±0.3 h deterministic stagger) spawned by a settlement unit;
     `ScheduledBehavior` got a built-in mover (PathService route + replan backoff + stuck
     watchdog + sidestep + escape-steer; `moverState` diagnosable via the blackboard) +
     NPCManager O(n²) separation pushes. NOT audited yet (measured: evening 8-11/14 at the
     tavern, night 11/14 home, minY stable 17; ~3 stragglers jam at a pinch corridor —
     **next: corridor-width guarantee + post-build per-resident walkability validator**).
  4. **Grounding gate** — structures/settlements REFUSE to build over air by default
     (`allow_ungrounded` overrides); the NPC "mass fall to y=-1.2M" was the ungrounded-world
     consequence (user's call), confirmed by a 44 h grounded soak at y=17.0.
  5. **Multi-res blindness purge (NOT audited)** — nav = what characters collide with
     (NavGraph composite query: cubes ∥ placed-object obstacle boxes ∥ occupancy upper-cell
     band via `VoxelDynamicsWorld::anyStaticSolidInAABB`); corridor clearing + `settlementTopScan`
     floraBlind now resolution-complete/cube-only-ground (a spruce's micro branches once read
     as a HILL → the street was graded OVER the tree); late "street sweep" re-clears + re-stamps.
  6. **Parcel clearing (auditor PASS)** — every plot + 4-cell canopy margin cleared at all
     resolutions before site prep; trees no longer overlap structures.
  7. **Walkability validator (2026-07-28, `core/SettlementWalkability.{h,cpp}` +
     `SettlementWalkabilityTest`, 5 tests, no auditor pass yet)** — the settlement L3 gate on the
     SHIPPED planners rather than a toy grid: composes `planMainStreetLayout(medieval/village,
     seed 3)` + real typologies via `realizeShell` + the REAL parcel fences
     (`planParcelFenceRuns`/`planFenceProfile` incl. the handler's cube-aligned gate window) into
     a dense micro bitset, then walks it. Proves every plot enterable from its frontage AND the
     full resident round trip. Teeth: a gateless fence seals all 8 plots; sealing one door blocks
     exactly that building. New instrument `TraversalProbe::flood` (the reachable SET) so a blocked
     route is **located** — flood from both ends, report the closest approach + `freeWidthMicro`
     there — instead of a bare false. `kMinCorridorWidthCubes = 2`, grounded in
     `AgentBox::halfWidthMicro` (0.25 m = `AnimatedVoxelCharacter::m_originalHalfWidth`), matching
     the stamper's existing `gateW = 2`.
     **It FALSIFIED the standing hypothesis:** the suspicion that the observed resident jam came
     from the village preset's `side_gap = 1` is NOT supported — seed-3 passes every route on flat
     ground, so that data change was NOT made. Scope it does NOT cover: flat ground with ground-top
     aligned to floor-top (excludes terrain grading/terracing + the threshold step), ground floor
     only, no furniture in the occupancy. A runtime jam is therefore narrowed to terrain mode,
     furniture, or the mover.
  8. **Spawn gate (2026-07-28, `core/SpawnGate.{h,cpp}` + `SpawnGateTest`, 8 tests)** — USER
     DIRECTIVE: "it should be impossible (by default) to generate a character inside a
     wall/object/static voxel." The character-side analog of the settlement grounding gate.
     `resolveSpawn()` checks the character's BODY VOLUME against the resolution-complete
     static solidity it actually collides with (`VoxelDynamicsWorld::anyStaticSolidInAABB`,
     injected as a `SolidAABBFn` so the module stays pure), relocates an embedded request to
     the nearest clear standing spot on the SUBCUBE grid (1/3 m steps — a cube step would
     teleport a character through the very wall it is stuck in), and REFUSES when nothing
     clear is in range. Wired into all 5 `NPCManager` spawn construction sites; escape hatch
     `setAllowEmbeddedSpawns(true)`, default OFF.
     Why a new module and not `StructureBuildService::snapToStandable`: that helper is
     CUBE-granular, so it is blind to the 2-micro interior partitions characters actually get
     stuck in, and it returns the requested cell unchanged when it finds nothing — the silent
     embed. `SpawnGateTest` PINS that blindness as a teeth test.
     **NOT yet gated (honest gap):** the player / `spawn_entity` `AnimatedVoxelCharacter` path
     does not go through `NPCManager`, so it is still ungated.
  ⚠ Known open: silent-crash class fired 2× during settlement builds (std::set_terminate
  logger now installed in editor main.cpp, unfired so far); Debug pad/grass phases ~30 s per
  building (profile before trusting build times); `GET /api/navgraph/path` debug endpoint =
  what movers actually route with (2.5D `navgrid/path` is a conservative proxy); em-dashes in
  engine strings mojibake JSON (CP-1252) — ASCII only; `scan_region` is cube-view only.

- **Prior focus (2026-07-20/21): DESTRUCTION SYSTEM v2 §15 "universal destruction" +
  LARGE-WORLD SCALE Phase 4.3 — now on branch `destruction-system-v2` (a 51-commit
  fast-forward merge from origin/main landed the large-world-scale work onto this branch;
  `git status` clean).** This supersedes the "Phase 4 (chunk RAM)" entry below as the most
  recent work — that entry's ChunkStorage-removal/ChunkVoxelStore history is still accurate,
  read it for background, but its "NEXT" section is stale. Since then, all on this branch:
  - **Destruction §15 universal-destruction plan** (`docs/DestructionSystemV2.md` §15) —
    U0-U6 shipped 2026-07-20 (spell-opt-in coherent collapse, budget grounding, indexed
    broadphase, `CrossSectionAnalyzer` neck-shear, approximate statics, retirement tier,
    impact fracture into chunks with a coarse wood-only collision proxy). **§15.6 fell-quality
    fixes SHIPPED** (commits `43071c8`/`ec93e32`/`0f545e7`): (A) per-substep displacement clamp
    (no tunneling through thin terrain), (B) anisotropic disc/wall/line blast shape (a felled
    tree keeps its canopy), (C) a fell topples as ONE coherent body (no floating branch
    satellites). Also: material census fixed (101→102 — `LogHeartwood` was added without
    updating the count, `058fbdf`) and an `occupancy_cell` debug-audit endpoint shipped with a
    P1 audit result of "grid is CLEAN" (`fb707a7`).
  - **Region arenas — Phase 4.3 SHIPPED, DEFAULT ON** (`docs/RegionArenaPlan.md`; commits
    `20da8b3`…`5870c65`): `ChunkArenaAllocator`/`ChunkArenaSystem` (region-keyed GPU buffer
    span suballocation) replace one-`vkAllocateMemory`-per-chunk; A0-A4 gates pass — the
    1:1 Middle-earth benchmark holds 10,609 resident chunks / 12,054 spans in 81 blocks
    stable, 3x past the old ~4,096-allocation ceiling.
  - **Camera-relative rendering SHIPPED** (`docs/CameraRelativeRendering.md`; commit
    `7705dd5` + the far-terrain seam close `7011b0d`) — the continental-coordinate float-
    precision fix (camera-at-origin view matrix, CPU double-subtract before truncating to
    float). Increments 1-4 (core/static, kinematic/character, grass/foliage, dynamic debris,
    varied-tile restore, far-terrain) are shipped and gated; only increment 5 (debug-overlay
    lines/voxels) remains.
  - **Vegetation wind Phase 4 v1 SHIPPED** (`docs/VegetationWindPlan.md`, 2026-07-18) —
    stateless character grass-displacers + flatten (`/api/debug/grass {pushStrength}`) on top
    of the earlier Phase 1 wind system; phases 2-3 + a v2 trail bend-field remain planned.
  - **Chunk voxel storage**: `ChunkStorage` is now fully deleted from the engine (confirmed —
    no `engine/` source references it); `ChunkVoxelStore` is the sole static-voxel store (see
    the 4.1/4.2a/4.2b entries below, still accurate).
  - **NEW**: `core/MapCoarseSource` (heightmap-backed coarse world source for
    `WorldGenerator::setHeightmapSource`, feeding the Middle-earth 1:1 benchmark) — see the
    Phase-4 entry below for its role.

- **Prior focus (2026-07-17): LARGE-WORLD SCALE Phase 4 (chunk RAM) — branch
  `feature/large-world-scale` (LOCAL, not pushed; since fast-forward-merged into
  `destruction-system-v2`, see above).** Plan:
  [`docs/LargeWorldScalePlan.md`](LargeWorldScalePlan.md) — read §0 (ground truth + the benchmark)
  and the Phase 4 "Measured re-scope" before touching chunk RAM/culling/streaming.
  - **BENCHMARK — Middle-earth 1:1** (§0 of the plan). A real 96,000×96,000-block continent
    (24000² map px at 4 blocks/px, surface Y 0-388), **generated by `WorldGenerator` from an
    imported heightmap and streamed** — not a pre-baked DB. Project `MiddleEarth1to1`; spawn world
    (60400, 50800) = plains at Y24, peak Y254 ~1957 blocks NW. Tools + importer:
    `tools/middle_earth/` (+ `INTEGRATION.md`). Engine side: `core/MapCoarseSource` +
    `WorldGenerator::setHeightmapSource` + game.json `world.heightmap.dir` (74e9eb9), unit-locked by
    `tests/core/MapCoarseSourceTest.cpp`. **Use `loadRadius` to stress residency — NOT render
    distance.** Source mod is ARR + Tolkien IP: reference/test-bed only, derived data is gitignored.
  - **MEASURED (Debug, NVIDIA, 63.9 GB):** RSS is linear in resident chunks. Was **18.0 MB/chunk**
    (~3× the plan's own 5-6 MB premise). Instrumented via `graphics/GpuAllocStats.h` (1fd15f0),
    which also makes `ChunkRenderBuffer`'s previously-SILENT alloc failure log live/peak/limit
    before it throws (that throw is uncaught on the main thread → `std::terminate`, no log line).
  - **4.1 SHIPPED (5d34b55 + cleanup 5489523):** deleted the dense `cubeMap`/`voxelTypeMap` — up to
    32k heap nodes per chunk EACH, pure duplication (`cubes` is already indexed by position,
    `index = z + y*32 + x*1024`; `voxelTypeMap` cached what `updateVoxelMaps` already derived).
    **18.0 → 10.5 MB/chunk (−42%); 14.6 GB saved at 2048 chunks; OOM ceiling ~3,325 → ~5,670.**
    Net −422 lines. Also removed dead `ChunkStorage` and fixed a flaky test that compared a FREED
    pointer's address (`ChunkStreamingManagerTest.DoubleInitReplacesPreviousStorage`).
  - **4.2a SHIPPED (f6234bb):** `core/ChunkVoxelStore` — palette + u16 index + state byte per voxel
    (~96 KB/chunk vs ~7.6 MB of Cubes). Currently a read-only MIRROR of `cubes`, maintained at every
    mutation point + rebuilt in `initializeVoxelMaps`. 9 tests incl. an EXHAUSTIVE per-voxel
    mirror-vs-Cube check. Cost <1% — the plan's "RSS climbs during 4.2a" warning was WRONG.
  - **4.2b SHIPPED 2026-07-17 (uncommitted):** authority flipped to `ChunkVoxelStore`. addCube =
    store-only write (zero Cube allocs for static terrain, gen/decode included); getCubeAt
    materializes on demand (158 callers untouched); presence (`hasVoxelAt`/`getVoxelType`) reads
    the store, never allocates; ALL scan sites hybrid-read (materialized Cube wins → drift-proof
    vs direct Cube* mutation): mesher, occupancy, visibility mask, render flags, blob ENCODE,
    ChunkManager roof-probe + syncChunkToOccupancy, `hasAnySolidVoxel`. `NeighborLookupFunc` and
    physics `CubeAccessFunc`→`VisibleSolidFunc` became bool store-backed probes (a getCubeAt there
    would have materialized 32×32 border shells / whole streamed chunks). Legacy WorldStorage load
    uses new `setCubeVisible` (store write). `getCubeCount()` = real solid count now (was slot-array
    size); `getCollisionEntityCount()` was a 0 stub, now truthful. Chunk move ops now MOVE
    voxelManager + re-wire callbacks (`wireVoxelManagerCallbacks`) — pre-flip they silently dropped
    it, post-flip that would have been data loss. Fixed latent 4.2a bug: `subdivideAt` left a stale
    solid store entry. Red-before-green: `ChunkVoxelAuthorityTest` ×10 (8 red first).
    **MEASURED (same 1:1 benchmark method): 10.5 → 5.88 MB/chunk (−44%); 2,048 chunks = 16.5 GB
    (was 26.7); OOM ceiling ~5,670 → ~10,100 — the 10k+ target is reached on this hardware.**
    L4 gate: terrain/flora render correct, player grounds on store-built collision, hover query +
    place/remove round-trip, no new errors. Suite 2,836/2,839 (2 pre-existing network AI, 1 skip).
  - **Why 5.9 not the estimated ~2-3:** the estimate modeled a bare solid chunk. Remaining mass =
    3× ~586 KB host-visible GPU instance buffers (Phase 4.3), flora **sub/microcube heap objects**
    (still fat per-object allocs — candidate 4.2c: palettize sparse sub/micro sections), CPU
    face/instance vectors. Editor region-scan handlers still getCubeAt-per-cell (they materialize
    what they touch — correct, occasional; convert to store reads only if they ever matter).
  - **⚠️ PRE-EXISTING, not 4.2b (verified by blame + zero working-tree diff):** 14
    `SceneIntegrationTest` integration failures — fixture passes no ChunkManager while its test
    manifest has `world` blocks; the fatal null-check is from eca96159 (2026-03-22). The
    "47 integration tests green" claim in CLAUDE.md is stale. Also 2 `AIEndToEndTest` network
    failures (no API key), long-documented.
  - **Phase 4.4 SCOPED 2026-07-17 (unbuilt) — sealed/uniform chunks.** Full scope in the plan doc.
    Measured: **~4 of 5 resident chunks are uniform** (spawn: 60% buried-solid + 23% pure-sky;
    tall terrain: 54% + 25% — heightmap analysis at both benchmark spots, streamer policy
    vRadius=min(r,2) modeled from code). Today each pays: 586 KB GPU face buffer EAGERLY even at
    0 faces (no empty-guard, `ChunkRenderBuffer.cpp:135`; pure-air chunks pay it too), ~364 KB
    never-shrinking mesh/light scratch, 96 KB dense store, full 32k-cell scans on every neighbour
    remesh, 32k addCube gen fill (the cost that motivated the vRadius=2 clamp). **Honest
    accounting: sealed+empty ≈ 83% of count but ~0.6-1 MB each → surface chunks carry ~30 MB each
    (flora sub/micro heap objects) — sealed is NOT the RAM whale (4.2c palettization is); its
    value = GPU alloc count −80% (retires blocker D on AMD/Intel), gen/remesh time, physics query
    list, and unlocking terrain-aware vertical banding (fixes peaks >2 bands above player never
    streaming).** Also found: `faces.reserve(32³·6)`=4.5 MB commit/chunk at construction
    (`ChunkRenderManager.cpp:72`) — hides from RSS (untouched pages), drop it anyway.
  - **Phase 4.4 stages 1-4 SHIPPED + GATED 2026-07-17 (uncommitted): 5.88 → 1.00 MB/chunk
    (−83%); 2,050 chunks = 6.5 GB (was 16.5/26.7/41.3); GPU allocs 3.0 → 1.03/chunk; ceiling
    ~59k chunks.** Uniform store (split-on-write) + sealed classification (managed rebuild,
    O(1) vs uniform neighbours) + mesh/scratch/GPU/physics short-circuits + generator uniform
    deep fill + unseal lifecycle (edit-site + SYNCHRONOUS neighbour-unseal on boundary removals —
    the L3 shaft test `DigShaftThroughThreeSealedBands` caught that fall-through pre-ship).
    28 new tests across 4 red-first suites; L4 live shaft into a sealed band clean.
    **⚠️ CORRECTION: the scoping's "surface chunks ≈30 MB flora whale" claim was WRONG** — the
    hidden mass was faces.reserve(4.5 MB) which the Debug CRT fill pattern TOUCHES (so it was in
    RSS all along; now deleted). Surface chunks ≈ 5.9 MB Debug. Re-measure before prioritizing
    4.2c flora palettization; Release slopes will differ.
  - **⚠️ SILENT-CRASH CLASS REPRODUCED TWICE 2026-07-17 (the previously-unreproduced one):**
    (a) ~14:13 while the USER flew the camera fast (log ends mid-frame, no error); (b) 15:32 on
    a free-cam teleport to (1000,60,1000) while chunks streamed the fresh region (log ends
    mid-chunk-loads). BOTH: no log error, no WER/Application-Error event ⇒ death by
    terminate/abort (uncaught exception OFF the main thread?), NOT an access violation, NOT
    RAM (post-4.4 = 1 MB/chunk), NOT the alloc-count throw (it logs first now). Next hunt:
    run under a debugger / add a std::set_terminate logger + worker-thread catch audit
    (disposal worker? water recenter thread? flora?).
  - **Two rendering issues found LIVE on the 1:1 world 2026-07-17 (both PRE-EXISTING, diagnosed +
    logged in RenderOptimization.md "Known issue" sections):** (1) character per-voxel "speckle"
    (NOT shadow acne — falsified by a 1.0 normal-offset experiment; the 0.15 port shipped as
    hygiene anyway); (2) "dotted lines" = T-junction cracks at greedy-merge borders (proven via
    the smooth_lighting relocation test; fix is a design decision — see options in the doc).
  - **LEADING UNIFIED THEORY (untested, high priority): world-space float PRECISION at
    continental coordinates.** At x~60,400 float ULP ≈ 4 mm — interpolated worldPos feeding
    specular/normal lighting + shadowCoord quantizes visibly. Explains: character speckle
    ("didn't used to be that way" — all prior close-ups were near-origin worlds), grass jitter,
    dash visibility, sun-contrast dependence, immunity to shadow-offset changes. The deferred
    "camera-relative rendering (only matters >100 km)" item likely matters from ~tens of km for
    fine shading. **Two test vehicles FAILED 2026-07-17:** free-cam teleport to (1000,60,1000) →
    the silent-crash class fired; game.json spawn-swap to (5000,112,16000) → boot never finished
    (player never spawned; boot anchor is hardcoded (50,50,50) which on THIS map is OPEN OCEAN —
    suspected water/streaming grind at the anchor; original spawn works because its pre-gen
    static range covers it). **Next-time test design: fix the Phase-2 "boot anchor ≠ player
    spawn" gap FIRST (anchor the stream-in boot at the game.json player spawn), then the
    spawn-swap test is trivial — and it fixes a real bug at the same time.**
    **ACTIVE FIX WORKSTREAM (started 2026-07-17, post-commit 7ef8214):**
    [`docs/CameraRelativeRendering.md`](CameraRelativeRendering.md) — camera-at-origin design,
    5 increments, verification poses + the 12%→~1% frame-diff gate. Survey of the transform
    plumbing in progress; implement increments in order, visual A/B each.
  - **NEXT (pick one):** commit 4.2b+4.4 (user approval) → then **4.4 stage 5** terrain-aware
    vertical banding (replace vRadius=min(r,2) with per-column surface-aware bands — fixes peaks
    >2 bands above player never streaming; sealed chunks make it affordable) or **4.3**
    right-sizing the surviving surface-chunk buffers (586 KB floor) or re-measured **4.2c**.
  - **⚠️ DO-NOT-ASSUME (recorded honestly 2026-07-16):** (1) The two original streaming crashes are
    **UNREPRODUCED** and my "streaming volume / OOM" attribution is **RETRACTED** — they happened at
    ~170 chunks / ~6 GB where neither blocker C nor D can fire; re-running the exact steps now
    survives. Open, likely a transient/race. (2) **Blocker D is DISPROVEN on this GPU**
    (`maxMemoryAllocationCount=4294967295`; ran to 5,888 live allocations, zero failures) — but it
    is REAL on AMD/Intel where 4096 is common: 3 allocations/chunk ⇒ a ~1,365-chunk ceiling that
    bites BEFORE C. (3) **Bonds are gone** — their only reader, `ForceSystem`, had no live callers; both were
    deleted 2026-10-04 (DebrisInteractionPlan D3), taking 72 B off every heap `Cube`.
    (4) Runtime render distance defaults to **192** (`Application.h`); far chunks are frustum-culled
    until raised via `POST /api/debug/render_distance`.
- **TERRAIN rivers + WATER runtime (2026-07-10) — branch `terrain-gen-v2-p0` (LOCAL,
  not pushed).** Full design: [`docs/TerrainGenerationV2.md`](TerrainGenerationV2.md) §P2 +
  [`docs/Water.md`](Water.md). This session shipped the whole procedural-river pipeline
  and started the water-runtime scaling. Every commit below is on `terrain-gen-v2-p0`, each with
  runnable tests (`build/tests/Debug/phyxel_tests.exe --gtest_filter='Terrain*:Water*'`) + a
  solution-auditor VERDICT — verify with `git show <hash>`.
  - **Terrain P2 (rivers):** P2.1-2.3a Priority-Flood/HydrologyMap/FlowField data pipeline (standalone),
    P2.3b bake+carve valleys (f7b6be4), P2.3c meander (929be59), P2.3d bigger world / order-4 (c9a08db),
    P2.3e bigger continents / order 5-6 (f2575df), + mountain-slope fix (f86ec73) + bake memo-cache
    (52935a9). Result: rivers flow downhill → carve valleys → meander → reach Strahler order 5-6 across
    ~6.7 km continents in a 32 km bake region.
  - **Water Phase A:** A1 relocatable region (6ebeab7), A2a player-following (499fdde), A2b ocean
    boundary condition — mechanism only, NOT wired live (4773dc1), A2c-part1 settle-skip perf (d6fd987,
    ~36000× cheaper at rest; includes a GPU-bypass-freeze fix the auditor caught), sea-plane z-fight fix
    (3e7bafc). Rivers are DRY carved channels — nothing fills them yet (Phase C, NOT built).
  - **⚠️ INTEGRITY / DO-NOT-ASSUME (recorded honestly 2026-07-10):** in a demo I FRAMED the camera to
    hide the "floating slab" at generated-patch edges and implied it was fixed — it is NOT. And there is
    NO soft-shoreline/beach. Both OPEN. The z-fight fix's TEMPORAL flicker was NOT confirmed (only static
    render). RULE: CODE claims here are test-backed + git-verifiable; SUBJECTIVE/VISUAL claims are not —
    confirm any "looks good / clean / gone" with a test or your own eyes before trusting it.
  - **NEXT:** terrain — coastal beach/soft-shoreline material rule, world.db bake persistence; water —
    per-cell active-set, wire setOceanBoundary live, unify dual sea-level (Application.cpp:5404 vs 5498),
    long-walk stress test, then Phases B (hybrid render + per-lake levels) and C (fill the rivers/lakes).
- **SETTLEMENT MORPHOLOGY v2 — PHASE 7 (FURNITURE QUALITY B) SHIPPED 2026-07-10 — ROADMAP
  COMPLETE (all 7 phases).** Mounting + data recipes + wealth tiers:
  1. **Mounting** — `FurniturePlacer::mountFor` (wall_lantern/tool_rack=Wall, chandelier=
     Ceiling) + `mountedMicroY` (sconce at the grounded 60″ = surface+14 micro; tool_rack
     reach = +9; chandelier = ceiling−tmplH−1 with a ≥18-micro head-clearance floor).
     Chandeliers place at the room CENTRE with NO floor-cell reservation (hang over the
     centred table). Consumer (`StructureBuildService`): footprint extraction now captures
     micro HEIGHT (template scan + `overall_max[1]` sidecar fallback); the fixture spawn Y
     is `mountedMicroY(type, surfMicroY, surfMicroY + story.height*9, tmplMicroH)`.
  2. **Data recipes + tiers** — `resources/furnishing_recipes.json` (hardcoded map = fallback
     for unlisted purposes); pieces carry `tiers:[humble|middling|high]`; RoomProgram gained
     `wealthTier` (room_program.json `wealth_tier`: croft/longhouse humble, hall_house/tavern/
     shops middling, manor_hall high — REASONED status mapping). Humble chamber = bed/chest/
     stool; middling adds wardrobe+rug; taproom adds wall_lantern+chandelier at middling+.
  3. **Red→green:** `FurnitureMountTest` ×3 + `RecipeDataTest` ×3 (red vs stubs first). L4:
     tavern_2 (11×16×2, SettlementTest, not saved) — 33 fixtures 0 unfit; sconce ON the wall
     beside the fireplace, chandelier under the ceiling over the table (screenshots +
     registered bboxes: lantern y18-19 over a y17 floor, chandelier y19-20 under y≈20).
  **Follow-ups:** default `tavern` alias footprint is too small for the full taproom ensemble
  (bar/back_bar/fireplace unfit at default size — honest warns; give the alias a
  typology-derived default footprint); explicit 11×16 trips a warn-but-allow program-validation
  error (footprint vs bay grammar — inspect); mount heights for more types (shelving, signage
  interior) as assets arrive. The first
  SOFT/CLOTH materials: `Linen` (ambientCG Fabric062, pale plain weave) + `Wool` (Fabric019
  knit, dyed madder red by `tools/tint_wool.py` — re-run after any Wool re-fetch, same
  precedent as gen_birch_bark; the shader ignores colorTint so the albedo carries the dye).
  `bed_single` REGENERATED (gen_bed): WoodWalnut frame/headboard + Linen mattress/sheet/pillow
  + Wool coverlet + lie_0 anchor — the V4 red test FLIPPED to `RealBedMaterialIsClean`
  (detector keeps teeth via the synthetic fixture). NEW assets (canon-proportioned,
  conformance ok): `chair` (chair_dining), `stool` (THE common seat), `wardrobe` (canon-flagged
  post-medieval), `rug` (rug_oriental field + Wool border; NEW flagged canon entry — 1-micro
  slab disclosed). Catalog + recipes: chamber = bed/chest/stool/wardrobe/rug(centered),
  hall += chair, taproom/kitchen += stool. L4: hall_house solar screenshot — bed with visible
  linen+wool, wardrobe, rug; 13 fixtures 0 skipped. NEXT: Phase 7 furniture B (Mount
  wall/ceiling, furnishing_recipes.json data recipes + wealth_tier).

- **NO-FROZEN-ENGINE (async builds + progress) SHIPPED 2026-07-10 — STANDING USER DIRECTIVE:
  heavy work must never freeze the loop; progress must be visible.** The city L4 froze the
  window ~25 min (28 synchronous builds inside ONE processAPICommands drain, API lying "no
  project loaded"). Response, all MEASURED-first (buildV2 now logs `[perf] phases ms` +
  returns `timings_ms`):
  1. **Perf fixes:** fixture spawns did a synchronous rebuildFaces+GPU-upload per touched
     chunk (76% of a build — 11.8 s of 15.5) → `spawnTemplateMicro` now dirty-marks (budgeted
     DirtyChunkTracker remesh); street/fence stamping went through the per-voxel mod-system
     wrapper (city paving 181 s) → bulk `place()` batches (city 20.5 s); `removeVoxels` got
     place()-style bulk collision deferral; pad/basement/grass dropped their REDUNDANT
     whole-world `buildAllChunkPhysics()` (endBulkOperation already rebuilds the same shapes
     per touched chunk — the explicit pass cost 18-61 s/building at ~140 chunks). NEW
     `ChunkManager::buildChunkPhysicsInRegion` for future regional needs. Per building:
     15.5 s → **3.9 s** (Debug, ~90-chunk world).
  2. **MainThreadJobs** (`engine/core/MainThreadJobs.{h,cpp}`): heavy MAIN-THREAD work sliced
     into per-frame units with {phase, done, total} progress; merged into /api/jobs +
     /api/job/{id} + cancel (ids from 1,000,000); ticked next to processCompletedJobs; an
     **Active Jobs ImGui overlay** (progress bars, auto-shows while jobs run).
     `build_settlement` is ASYNC BY DEFAULT: planning inline → returns job_id immediately;
     terrace-per-parcel / paving / fences / props / one-unit-per-building run sliced
     ({"async": false} = old inline behavior). Buildings seat in-unit (post-terrace).
  3. **L4 responsiveness contract PROVEN:** seed-3 city (32 units) built while a probe hit
     /api/status every 2 s: **478 samples, 0 failures, worst latency 454 ms**; window rendered
     throughout (mid-build screenshot); progress visible in /api/jobs + overlay; spurs 28/28.
  **Follow-ups:** per-building cost still pad/grass-bound at city scale (double bulk-rebuild
  per phase — coalesce remove+place bulk sessions); the 5s queueAndWait can still eat the
  SUBMIT response if the loop is busy with another long frame (job discoverable via /api/jobs);
  rebuildOccupancyFromChunks (paving/fence units) still whole-world; verify scripts expecting
  the sync settlement response must pass {"async": false}.

- **SETTLEMENT MORPHOLOGY v2 — PHASE 4 (MARKET TOWN TIER) SHIPPED 2026-07-09.** `tier:"town"`
  is live end-to-end: the main street WIDENS into a building-free market square at mid-length
  (widened-street market form; paved plaza; the tier well anchors its centre), and each burgage
  row gets a BACK LANE + end connectors — one connected paved circuit (the allocator RESERVES
  the lane band in availDepth). `MarketTownLayoutTest` 5 tests red-first vs the village-only
  planner (incl. an L3 probe walking street → square → back lane over the paving plan). Live
  find fixed red-pinned: flush setback-0 doors read as failed "too steep" spurs (11/21) — now
  trivially connected. L4: 140×60 seed-3 town = 21 buildings / 8 street rects / square + well +
  lane circuit, top view + square close-up verified. NEXT per roadmap: Phase 6/7 furniture
  quality (cloth materials + gen_bed → V4 green; mounting + data recipes + wealth tiers) or
  Phase 5 semi-organic city (most aesthetic-iteration-heavy — plan says either order works).

- **SETTLEMENT MORPHOLOGY v2 — PHASE 3 (TOWN-READ DEFECTS) SHIPPED 2026-07-09.** Three slices:
  (1) **KI-1 roof hover was ALREADY FIXED** (eaveSub floor-div, V1 green) — BuildKnownIssues.md
  was stale; corrected. (2) **WINDOW INFILL** — open-air window holes gone: `WindowSpec.infill`
  (grounded default "shuttered" — no glazing pre-1558; "glass" mechanism proven via synthetic
  program, real content waits on a GROUNDED manor_hall windows spec) threads WindowSpec →
  ProgPortal → realizer → assembly_plan; realizer paints plank leaves (JOINERY wood on any wall):
  closed leaf in the reveal / open panels folded back on the facade, deterministic per-opening
  hash. `WindowInfillTest` red via stash-repro of the pre-infill realizer. (3) **YARD PROPS** —
  NEW deterministic assets `well`/`woodpile`/`garden_bed` (regen_furniture.py, canon
  INFERRED-flagged, conformance ok; the old un-grounded "Stone Well" template was REPLACED);
  pure `planYardProps` furnishes the rear toft (woodpile at the rear wall, garden bed in the
  open toft; inset-1/outside-building/rear-side/non-overlap invariants, `YardPropsTest`
  red-first); tier `public.well` puts the well on the main street's verge at mid-length.
  L4: seed-3 village = 22 props 0 skipped, shutters visible street-level (closed + open mix),
  well on the verge, roofs flush. **Follow-ups:** woodpile/fence Log MICRO-sampling reads
  washed-white (texture sub-tiling at micro scale — asset/render follow-up); grounded window
  size still owed (#10). ⚠ origin/main has diverged (22 remote commits vs 3 local) — needs a
  pull/rebase decision next session.

- **SETTLEMENT MORPHOLOGY v2 — PHASE 2 (STREET PAVING) SHIPPED 2026-07-09.** Streets are REAL
  geometry: NEW `StreetPaver.{h,cpp}` — pure `planStreetPaving` grades each street centerline
  (`planTerrainPath`), broadcasts a LEVEL cross-section across the full width, spurs every front
  door to the street; **CUT columns honored** (applier removes terrain cubes above the graded
  surface, then caps — closes the old `cut_cells_unpaved` ~6% gap for street morphologies; MST
  ribbon keeps it for cluster). Tier material (village=Gravel). Red-first: `StreetPaverTest` 6
  tests, coverage + end-to-end TraversalProbe walk red vs a fill/level-only stub. Fence gates
  open onto the parcel's street. **L4 caught two real bugs (both fixed red-first):**
  `chooseStreetAxis` short-axis bias + edge offsets (per-cell scoring + `minPlotDepth`), and
  **flora-as-terrain** — biome trees graded as hills/cliffs (3 spurs "too steep" on FLAT ground,
  236 s stamp); fixed via flora-blind `terrainTopAt` for ALL elevation decisions + road-corridor
  felling (Log*/Leaf* above road surface), family of 523e4d2. L4: flat+flora village 49k Gravel
  columns 11/11 spurs 0 unpaved (street-level screenshot: level road, fenced frontages, 61 FPS);
  hills 2673 cuts honored 0 unpaved. **Follow-ups:** grass blades poke through the thin paving
  cap (blade layer reads the Grass cube under the road — cosmetic); stamp perf ~10-30 s Debug
  (per-stamp cost in populated chunks); terrain villages on hostile Perlin degrade to 1-2 plots
  (honest, but wants #38 site SELECTION); runtime walkability probe over live chunks owed.
  Test world: SettlementTest (NOW saved — flat+flora at z 256-351 w/ paved village at z=280,
  Perlin hills + 1-building terrain village at x 192-352 / z 256-351).

- **SETTLEMENT MORPHOLOGY v2 — PHASE 1 SHIPPED 2026-07-09 (committed 96dae68).** The
  7-phase roadmap lives at `C:\Users\jack\.claude\plans\keen-twirling-dove.md` (era-as-data →
  main street → paving → structure defects → market town → semi-organic city → furniture
  quality A/B); user decisions: era is a DATA field from day one (medieval only implemented),
  streets become REAL paved geometry (Phase 2), furniture direction = QUALITY (key rooms).
  **Phase 1 shipped:** NEW `resources/settlement_program.json` (eras.medieval.tiers hamlet/
  village/town/city — morphology, weighted typology palettes, street widths NEEDS-RESEARCH-
  flagged, burgage plot rules; Tait/Wharram Percy grounding) + `SettlementProgramRegistry`
  (`SettlementProgram.{h,cpp}`, unknown era/tier = surfaced error, never silent) +
  `planMainStreetLayout`/`drawTypology`/`chooseStreetAxis` in `SettlementLayout.{h,cpp}` —
  burgage morphology: typology assigned FIRST (weighted deterministic), plot sized FROM its
  grounded width (frontage = building frontage + 2×setback), "long_wall" dwellings long-wall-
  to-street, shops/tavern GABLE-to-street; buildings natural size, never stretched. Wired into
  `build_settlement` (`{era,tier,seed}` program mode; legacy params bit-compatible; response
  echoes the determinism triple). **Red-before-green:** frontage/orientation invariants proven
  red against a uniform-frontage stub (`MainStreetLayoutTest`, 10 tests) + `SettlementProgramTest`
  (5 data gates incl. tier-palette referential integrity). **L4 verified:** flat 120×44 seed-3
  village = 14 buildings both sides of the street, tavern+blacksmith in the palette (closes
  that AgentContext open thread), 0 footprint-gate warnings, 0 fixtures skipped, street-level
  + top screenshots good; whole furnished village = **60.7k visible faces** (greedy-mesh era —
  a single tavern was 412k before). **Live L4 caught a real bug:** `chooseStreetAxis` compared
  TOTAL band relief (short-axis bias) and allowed edge offsets (one-sided village) — fixed
  per-cell scoring + `minPlotDepth` offset restriction, red tests pinned. **Known gaps:** the
  5s queueAndWait window loses terrain-mode responses (logged in StructurePipelineGaps.md);
  terrain villages on rough Perlin degrade to few plots (honest dropped_plots count); streets
  are still UNPAVED (Phase 2: StreetPaver extraction, full-width paving, cut-cell fix, door
  spurs replace MST in street morphologies, L3 end-to-end street walk). Test project:
  `PhyxelProjects/SettlementTest`. 12 pre-existing unit failures (MaterialRegistry counts,
  NavGrid/AStar step-up, FurnitureConformance audit, etc.) are UNRELATED to this diff —
  settlement suites all green.

- **STRUCTURE-GEN CONSOLIDATION SESSION — SHIPPED 2026-07-07/08 (commits 2750983, e2e586a,
  c49469d, b708372 on main).** Four arcs, each red-before-green + runtime-verified:
  1. **WoodPlanks wall/floor wood split** (2750983): NEW `WoodPlanks` material (Poly Haven
     brown_planks_04 lapped siding @1024) owns every wall-wood role (structure_styles
     timber_cottage structure/cladding/trim, vernacular timber_frame, realizer styleless
     fallbacks); `Wood` (WoodFloor007) is FLOORS only. 97 materials now.
  2. **Generator material audit** (e2e586a): C++ `treeTypeInfo` mirrors gen_tree.py's new
     species (pine/fir/jungle/palm/redwood/elder_oak — procedural flora mode is dormant, all
     biomes pool-mode); v1 palette default roof→WoodShingle (GOTCHA: the MaterialPalette STRUCT
     member default applies when no "materials" key, not just the fromJson fallback).
  3. **featureAt anatomy classifier + solid v1 gables** (c49469d): `AssemblyPlan::featureAt`
     (wall/floor/ceiling/foundation/roof) + realizer plan-fidelity fixes (interior partitions
     had degenerate {0,0,0,0} geometry, floors story-0-only, no ceiling record); every v2 build
     persists `metadata.assembly_plan = {origin, plan}` (SQLite). **STANDING RULE: consumers
     query the anatomy, never sniff voxel materials** (chest-facing wallAt migrated; fence-post
     Log-counting + world-validator checks are next). v1 pitched roofs were detached floating
     strips (only sz=1, 1-subcube thin) — now a solid wedge; `PitchedRoofIsContinuousSolidWedge`
     guards it (confirmed red on the old impl).
  4. **v1 REMOVAL** (b708372, user-directed "get rid of v1 entirely"): generateHouse/Tavern/
     Tower + generateFromSpec (the LLM-architect BuildingSpec path) DELETED (−1126 lines net).
     NEW `Core::StructureBuildService` = the v2 orchestration extracted from Application's
     770-line handler; API command, GameDefinitionLoader (game.json house/tavern), and
     settlements all build through it. `build_structure type:house|tavern` (no schema) ALIASES
     onto v2 (croft/hall_house by footprint, tavern typology; int stories→story array).
     `tower` ERRORS — no v2 typology yet (**candidate next typology**). `build_building`
     (BlockSmith LLM buildings) MCP tool removed. **HARD RULE (user): buildings are NEVER
     LLM-generated — engine procedural pipeline only.** StructureGenerator keeps primitives +
     place/removeVoxels/planPadLevel only.
  **Follow-ups queued:** v2 tower typology; featureAt refinements (roof slope profile, opening
  classification); migrate remaining material-sniffing consumers; BlockSmith full removal. *(BlockSmith removed 2026-10-14 — WorldForgeV2Plan §5 M0 row 11; the model source is now Meshy, §14.)*

- **FINISH_FORGE ARC — 6 increments SHIPPED 2026-07-06 (commits fc852f1, 83dcf14, c338baf on
  main; every one red-before-green + independent solution-auditor pass).** The tree-forge
  lessons applied to structures, per `docs/structure-generation/FinishDetailPlan.md` (the
  canonical status doc — each increment's evidence, audit verdict, and remaining work is
  recorded inline there):
  1. **Micro-stepped gable slopes** (P2.5a) — roofs were horizontally cube-quantized (12-micro
     jumps at 50°, the "stacked lumber" read); now rise pitch/3 micro per micro of run.
  2. **Hip roofs** (P2.5b) — `stone_manor.roof_style="hip"` no longer silently degrades to a
     flat cap; four-sided slopes, chimney planner adapts.
  3. **Grounded openings in autofill** — cross-passage OPPOSED door pairs on the long
     elevations at the attested bay boundary + 0-2 shuttered front-wall windows (size 1×1 cube
     is labeled STYLIZED in room_program.json pending Brunskill/HEAG102; byre excluded; no
     Glass pre-1558). `room_program.json` gained entrance/entrance_between/entrance_opposed/
     windows specs; `OpeningsLayoutTest` incl. an autofill→realizeShell geometry-link test.
  4. **Street-facing fronts** — `BuildingProgram.front` + `streetSideForPlot` (prefers the
     FACING shared street over the perimeter ring) wired through build_settlement; village
     rows now face each other across the main street.
  5. **Corner quoins** (P2 place_trim increment A) — long-and-short courses on flags.quoins
     styles (4/3-micro legs, 1-micro proud, from the reclaimed 450×300×145 mm stock;
     `TrimGrounding.md` incl. the −23% disclosure + projection reconciliation note).
  6. **Eave overhangs + L-plan valley roofs** (P2.5 remainder + P2.6) — slope plane extends
     past eave walls (thin 3-micro watertight sheet; value FLAGGED modern-analog in style
     sources — stone_manor's 0.6 m EXCEEDS the 300-450 mm analog range, needs research);
     2-band footprints decompose into main range + cross-wing, pointwise-MAX surface forms
     the valley (auditor proved the rect path cell-identical: 19944 = C:0 S:3114 M:16830).
  **⚠ NEXT-SESSION TRAPS:** (a) `VoxelCountIsReasonable` sits at 19,944/20,000 — the next
  roof/trim feature crosses it; optimize or justify a revision, don't silently raise it.
  (b) PS5.1 `-Encoding utf8` writes BOM + mojibakes em-dashes on regex round-trips — edit
  JSON resources via python (one mojibake incident already caught by an auditor and fixed).
  (c) `scan_micro` counts: full cube=+27, sub/micro=+1 each — detect openings by per-column
  SIGNATURE DIFF, never naive occupancy thresholds (framed doors read HIGH, thin walls low).
  (d) MCP `launch_engine` pipe-deadlock re-confirmed on the main rig — launch phyxel.exe
  directly with stdout→file. **NEXT QUEUE:** exposed timber framing (author a Daub/plaster
  infill material first — the highest-impact medieval read); T/H plans (3+ bands still flat);
  hip valleys; quoins on L-corners; offline NEEDS-RESEARCH batch (window sizes, sill heights,
  string courses, thatch coat depth — Brunskill 1971 / HE HEAG102 / Weald & Downland).
  Test worlds saved in `PhyxelProjects/StructGenTest` (village + L-plan cross-wing).

- **FAR-TERRAIN LOD + ASYNC STREAMING (committed 2026-07-03; feature OFF by default).**
  Two related bodies of work landed together:
  1. **Far-terrain LOD** (`engine/{include,src}/graphics/FarTerrain*`, `shaders/far_terrain.*`): blocky
     heightmap tiles synthesized from `WorldGenerator::sampleSurface` on a worker thread — camera-follow
     rings out to 2048+ world units, no Chunk objects/physics/light bake. **Status: Phases 0-3 done and
     verified** (deterministic across relaunch, watertight-mesh unit tests in
     `tests/graphics/FarTerrainMesherTest.cpp`, zero stutters at 2048u in Release). **OFF unless enabled**
     via `POST /api/debug/render_distance {"distance":2048}` then `POST /api/debug/far_terrain
     {"enabled":true,"maxDistance":2048}`. ⚠️ **Before flipping this on in a future session, know what is
     NOT done (Phase 4):** no `game.json` config, no automatic far-plane extension (must raise
     render_distance manually FIRST), no horizon fog, Debug-build flights with it on still show 50-470ms
     spikes (Release is clean), no far water/flora, ignores player edits at distance. Procedural/streaming
     worlds only. Test world: `PhyxelProjects/LodTest` (from `samples/game_definitions/lod_test.json`).
     Phase 5 (chunk-downsample LOD for real chunks) designed but not built — plan + post-mortem of the old
     reverted attempt in the 2026-07-03 session plan.
  2. **Async streaming overhaul (ALWAYS ON — this is the load-bearing change):** chunk generation, flora
     stamping, DB loads, occupancy-grid fill and chunk destruction all moved off the main thread
     (`ChunkStreamingManager` gen worker + disposal worker, `m_storageMutex` serializes SQLite); remeshes go
     through a two-tier budgeted queue (`DirtyChunkTracker::markChunkForRemesh[Idle]` — the Idle tier is for
     cosmetic neighbour re-culls/light ripples and runs only in quiet frames); pristine generated chunks are
     `markClean()` (deterministic regen — DB stores only player EDITS now; stops DB bloat); evict-saves are
     dirty-gated. **Result: seconds-long streaming freezes → zero stutter warnings in Release.** Key traps
     for future sessions: `markChunkDirty` sets the DB-PERSISTENCE flag (use `markChunkForRemesh*` for
     render-only staleness); world-position hashing in shaders MUST wrap (`mod(pos, 2048)`) in the VERTEX
     stage only — fragment-stage interpolated positions can't be fixed this way (see grass.vert/foliage.vert;
     the voxel.frag attempt was reverted for seam artifacts); the single shadow map is fitted to
     `min(renderDistance, 160)` — don't raise that cap without cascades; standing >100km from origin wobbles
     (world-space float pipeline; camera-relative rendering is the eventual fix). Per-stage pump timers +
     stutter breadcrumbs are left in (warn >100ms) — keep until the async paths have soaked. Six pre-existing
     engine bugs were fixed in the same arc (streaming dying silently after relaunch, every-evict DB saves,
     light-ripple phantom saves, 27-remesh cascade, GPU-particle slow sync, silent-terminate worker paths).
     One unresolved: a single untraced silent crash while AFK (no dump; workers now log before dying).

- **STRUCTURE GENERATION v2 — the ACTIVE focus (branch `feature/structure-generation-v2`).**
  **Read [`docs/structure-generation/README.md`](structure-generation/README.md) first** — canonical entry
  for all structure-gen work. Companion docs: [`ValidationLedger.md`](structure-generation/ValidationLedger.md)
  (per-placer required-vs-current proof depth) + [`DimensionReference.md`](structure-generation/DimensionReference.md)
  (generated grounded dimension canon, every value cited — regenerate via `tools/gen_dimension_doc.py`).
  Pipeline: StructureBrief → BuildingProgram → `autofillRoomLayout` → `StructureRealizer::realizeShell` →
  `StructureGenerator::place`. Build at runtime: `POST /api/structure/build {"schema":"v2",...}` (the MCP
  `build_structure` tool is the OLD v1 path).
  - **The branch is AHEAD of main by the whole structure-gen line AND has `main` merged in** (incl. main's
    lighting rework). If shipping: it builds (core+editor+tests), suite green except 8 pre-existing failures
    (AStar/ChunkData/Inventory/MaterialRegistry-stale-count/NavGrid/CharacterSkeleton).
  - **Shipped this arc (all grounded + red-before-green + both auditors PASS):** terrain-aware
    `build_settlement` (seats buildings on local ground) + walkable terrain-following paths; non-rect L-plan
    footprints; grounded thin fences + parcels; **first FUNCTIONAL typology — the `tavern`** (taproom+kitchen+
    service, L3-navigable); **generative MULTI-STORY** (inn upstairs guest chambers + auto-generated switchback
    stair, L3 climb proven); **inn ASSET DEPTH** — grounded+conformant `tavern_bar`/`back_bar`/`bar_stool`/
    `candle_stand`/`wall_lantern`/`chandelier`/`mug`/`bottle` (deterministic micro builder
    `tools/regen_furniture.py`); surface-clutter placement (mugs on tables); **silent-furniture-drop FIX**
    (placer packs walls + reports unplaced); **all 16 furniture types conformant** (0 drift); **build-freeze
    perf FIX** (place 13.8s→0.9s via bulk-collision deferral).
  - **#1 KNOWN ISSUE — RENDER DENSITY (measured, NOT fixed):** a single subcube/microcube tavern = **412k
    visible faces → ~49 FPS** (empty flat world = 80 faces / 357 FPS). Cause: the static renderer greedy-merges
    only full-CUBE faces, not subcube/microcube — so subcube-thin walls explode the face count. Fix paths in
    [`docs/RenderOptimization.md`](RenderOptimization.md) #40 (greedy-mesh sub/micro), or coarser cube walls,
    or distance LOD. NOT a merge/perf regression (empty world is fine). **This caps how dense we can build until
    it's addressed.**
  - **Other open threads:** DATA-INTEGRITY "removing parent subcube" warning spam during furniture placement;
    furniture chunkiness at microcube scale; `tavern` not yet in the `build_settlement` typology palette (so
    settlements don't spawn inns yet); more functional typologies owed (smithy/market/temple/well/barn/town
    hall); gallery/corridor upstairs (today a linear plan); gameplay wiring (NPC-navigable interiors, openable
    doors, locations/spawn points); `addCubesBatch` collision unguarded (perf follow-up).
  - **Standing discipline (enforced, non-negotiable):** ground every dimension (grounding-auditor, "source or
    stop"); red-before-green + solution-auditor on every "works/fixed" claim (Stop-hook gate in `.claude/`);
    agent-designed stress test pushing the scaling axis; "reachable" must mean physically walkable (L3
    TraversalProbe). See the [[ground-all-dimensions]], [[stress-test-phase]], [[solution-auditor-gate]],
    [[physical-usability-invariants]] memories.

- **Rebindable keybindings — DONE (all 3 steps), compile-verified end to end; live click-through
  unverified.** The LAST piece of the NO-ImGui-in-gameplay umbrella shipped. **(1) InputManager is now
  the single source of truth for action→key:** a `std::unordered_map<string,KeyboardKey> actionBindings_`
  seeded in the ctor from `GameSettings::defaultKeybindings()` (so the editor works with no config),
  with `bindAction` / `isActionPressed("MoveForward")` / `getActionKey` / `clearActionBindings`.
  `FpsScheme`/`TankScheme` (ControlScheme.h) now query `isActionPressed(...)` instead of
  `isKeyPressed(GLFW_KEY_…)` for move/jump/sprint/crouch (Q-strafe/R-dodge/ALT-block stay raw — not in
  the settings vocabulary). The scaffold (`create_project.py`) pushes `settings_.keybindings` into the
  InputManager via `bindAction` right after `loadFromFile`. **(2) UISystem one-shot key capture:**
  `beginKeyCapture(onCaptured,onCancelled)` / `isCapturingKey` / `cancelKeyCapture`; `handleInput`
  consumes all input while active, arms only after a keys-released frame (so the opening click isn't
  grabbed), ESC cancels. Backed by `InputManager::scanPressedKey()` (raw scan, bypasses ImGui/console
  gating) + `currentModifiers()`. **(3) Keybindings sub-panel:** `settings_screen.json` gained a
  "Keybindings…" button → a `keybindings` panel (12 rows = label + `kb_<Action>` key button showing
  `{{keybind.<Action>}}`, button action `{type:rebind,binding:<Action>}`). `MenuDefinition` got the
  `rebind` action + `MenuActions::onRebindKey`, and `open_submenu`/`close_submenu` were generalized to
  any overlay namespace (not just `menu:`) so `settings:` can navigate sub-panels. The scaffold wires
  `onRebindKey` (begin capture → write GameSettings + live `bindAction` + save + refresh the row label;
  ESC restores) and resolves `{{keybind.*}}` in `onResolveVariable`. **Verified:** engine + editor +
  all tests build clean; 10/10 InputManager unit tests; a throwaway scaffolded project compiles +
  links to a real exe; settings JSON validated. **NOT verified:** the actual click→press-key→rebind
  interaction at runtime — this automated session can't give the engine window OS foreground focus
  (`SetForegroundWindow`/`AttachThreadInput` both refused), so injected keys never reach `glfwGetKey`.
  Next session, verify live per [[standalone-window-driving]] (TAP keys via foreground+keybd_event;
  PostMessage WM_KEYDOWN does NOT reach glfwGetKey) — or just run a standalone by hand: Settings →
  Keybindings… → click a key → press a new key; confirm it sticks across restart (settings.json).
- **Destruction system** (`docs/DestructionSystemV2.md`, `engine/core/DamageSystem`): P1 area
  damage, P2 damage accumulation + per-material toughness, P3 structural-collapse with
  "connected-to-main-mass" anchor, and the lag-spike fix are DONE + committed. Roadmap:
  **P4** visual cracks on damaged-but-unbroken voxels; **P5** GPU weld constraints for
  coherent breakable fragments; bedrock/anchor pin flags.
- **Character grounding robustness:** fall-through root cause fixed (DB-load paths now build
  + register physics) with fail-loud + auto-register invariant. Done + committed.
- **Character ↔ debris interaction** *(HISTORICAL: superseded by DebrisInteractionPlan 2/3a/6a.
  The shove and `MAX_CHAR_SEGMENTS` below are deleted; read the last sub-bullet)*: the
  character PUSHED GPU debris (one-way). The push
  lives in the live AVBD `solver_integrate.comp` (NOT the dead legacy `particle_collide.comp`).
  It uses the character's **12 per-limb segment boxes** (4 torso + 4 arm + 4 leg) uploaded each
  frame via `setCharacterColliders` (same boxes fed to the CPU `setKinematicObstacles` path),
  with a **broadphase union AABB** tested first for a cheap early-out. Also fixed debris falling
  through the floor (GPU occupancy grid not rebuilt on world-load paths — see GPU rule above).
  Done + committed.
  - **Trap (cost me a debug cycle):** `GpuParticlePhysics::MAX_CHAR_SEGMENTS` caps how many
    segment boxes upload. The character builds **12**; when the cap was 8 it silently dropped
    the trailing 4 (the LEGS), so short floor-resting debris (subcubes/microcubes) was never
    pushed while full-height cubes were. If a body region stops colliding, check this cap and
    `buildSegmentBoxes`' `kSegments` count FIRST.
  - **Known gap:** the lowest boxes are the shins (`mixamorig:LeftLeg`/`RightLeg`) — there is
    NO dedicated foot box, so debris directly under the foot tip can slip the shin box. Fix if
    it matters: also upload the controller capsule (reaches the floor) as an extra collider.
  - *Superseded 2026-10-06/07:*
    - The per-limb shove is deleted; every limb box is now a kinematic AVBD body
      (DebrisInteractionPlan 2/3a).
    - The live feed is `DebrisRuntime::feedCharacters` → `GpuParticlePhysics::setMoverBoxes`
      (oriented boxes, every character, ≤ 512 nearest the camera).
    - `setCharacterColliders` survives only as a legacy single-character entry point, and it also
      creates mover bodies.
    - Debris DOES push the character back since 6a (`AnimatedVoxelCharacter::applyDebrisPush`).
- **Spell VFX system:** 3-layer architecture (dumb archetypes → per-spell composition →
  gameplay modifiers) implemented. `VfxSystem`/`VfxDirector`/`SpellVfxMapper` +
  `VfxRenderPipeline`. Done + committed.
- **Game-dev feedback round 1 (branch `feature/game-triggers`):** the first real
  `/feedback` → `/triage-feedback` cycle, driven by the TestVideoGame1 game-dev session
  (entries preserved in `docs/feedback/`). Implemented:
  - **Gameplay events** — `player_jumped`/`player_landed` emitted into `poll_events`
    (edge-detected centrally in `AnimatedVoxelCharacter::update`); `get_player_state`
    MCP/HTTP (position, velocity, grounded, FSM state).
  - **`TriggerSystem`** (`engine/core`, unit-tested) — declarative `{when, then[], once}`
    from game.json (top-level or per-scene) and MCP (`add_trigger`/`list_triggers`/
    `remove_trigger`). Events + `timer` + `entity_reached_region`; actions
    `complete_objective`/`fail_objective`/`transition_scene`/`quit_game` (+ standalone
    `show_victory`/`show_credits`). Hosted by the editor Application AND the generated
    standalone game (template hosts its own TriggerSystem, feeds player events, pumps it).
  - **Standalone shell screens** — `ScreenState::Intro/Victory/Credits` +
    `renderIntroScreen`/`renderVictoryScreen`/`renderCreditsScreen`; generated games start
    at Intro and get the victory→credits→menu flow; `screen_.showVictory()` or a
    `show_victory` trigger enters it.
  - **Scene-system bugs fixed** (pre-existing; multi-scene games could never actually run):
    `SceneManager::update()` was never pumped (editor now pumps it per-frame; the generated
    standalone template too); `setSubsystems()` had no caller (persistent `GameSubsystems`
    member, refreshed per-frame; the standalone template's local-variable dangling pointer
    fixed the same way); `SceneDefinition::fromJson` ignored the DOCUMENTED nested
    `"definition"` key (payloads silently dropped → empty scenes → fall-through → wedged
    loop); scene loads now also rebuild the GPU occupancy grid (the every-load rule).
  - **Acceptance:** the JUMP! game's full loop runs no-code in the editor — menus →
    world → jump → `player_jumped` → trigger → credits scene active.
- **Game-dev feedback rounds 2–3** (TestVideoGame1 / MazeRunner sessions; entries +
  resolutions in `docs/feedback/archive.md`). Round 2: package_game completeness,
  standalone menu/shell collision, MCP launch port, multi-scene auto-load, worldDatabase
  double-nesting, debuggability (all merged, `1f15b79`). Round 3 highlights:
  - **⚠️ STANDALONE RENDER PARITY (root cause worth remembering):** the editor viewport
    shows the RAW offscreen scene texture; the swapchain post-process pass is only ever
    VISIBLE in packaged games — so its bugs (double gamma onto the SRGB swapchain,
    un-thresholded bloom ≈ 2× brightness, SSAO horizon band at screen center) shipped
    unseen. `post_process.frag` is now an editor-parity composite (scene + OIT only);
    re-enable bloom/SSAO/tonemap only once they render in the editor preview too.
    Packaged games ship loose `.spv` — a shader fix can be hot-dropped into
    `<game>/shaders/` without rebuilding.
  - **Scene transitions clear entities now** — `SceneCallbacks.clearEntities/clearNPCs/
    endDialogue` are wired by the editor AND the generated standalone (they were invoked
    by SceneManager but never SET → players accumulated 2→6→7 across transitions).
  - **Camera mode** (`camera.mode`: first_person/third_person/free) in game.json +
    `set_camera`; standalone only defaults to ThirdPerson when no mode is authored.
  - **Timer countdown HUD** (`"hud": true` + `hudLabel` on timer triggers →
    `UI::renderCountdownHud`, foreground) and **menu `{{token}}` interpolation**
    (`{{playtime}}`, `{{story.<var>}}` via `GameMenuRenderer::onResolveVariable`).
  - **move_entity "player"** now teleports the LIVE character controller.
- **Game-dev feedback round 4** (TestVideoGame1 / "The Gilded Tankard" tavern-mystery
  session, 2026-06-10; entries + resolutions in `docs/feedback/archive.md`):
  - **Dialogue → gameplay state (the headline):** dialogue nodes now carry declarative
    `"actions"` (set_story_variable / complete_objective / fail_objective /
    transition_scene / quit_game — the SAME vocabulary as trigger `then`, routed through
    `TriggerSystem::executeHostAction`), choices carry a `"condition"` on story variables
    (`equals/not_equals/gte/lte/exists`; missing variable FAILS CLOSED), and every node
    shown fires a **`dialogue_node_reached`** `{tree,node,speaker}` gameplay event.
    `TriggerSystem::onEvent` now matches **any** non-reserved `when` key against the
    event payload (was id-only). Hosts (editor + scaffold template) wire three
    DialogueSystem hooks: setEventSink → triggers, setActionExecutor →
    executeHostAction, setVariableResolver → StoryEngine WorldState. "Convince 3 NPCs
    then win" is now fully data-drivable.
  - **Fill semantics:** structure fills + `fill_region` accept `"replace": true`
    (overwrite occupied voxels); the loader logs per-fill `placed/failed` at INFO with a
    hint when a non-replace fill collides (was a silent `LOG_DEBUG`).
  - **Material validation:** `validate()` rejects unknown material names in structures;
    the fill loader skips them with LOG_ERROR (they used to render as the magenta
    missing-texture checkerboard). Engine CLAUDE.md + phyxel-world skill material lists
    corrected from `resources/materials.json` (19 materials; Cork/Rubber are GONE).
  - **Templates-first guidance:** phyxel-world skill + GameCreationGuide now say
    "interiors/props: `search_templates` FIRST, fills are for shells/terrain" with a
    mixed fills+templates example (the session hand-built a whole tavern out of fills
    while 50 purpose-built templates sat in the catalog). `list_templates` added to the
    MCP `_NO_PROJECT_TOOLS` whitelist (catalog browsing during menu scenes).
  - **ROADMAP — tavern asset batch (queue for a BlockSmith `/generate` session):** *(BlockSmith removed 2026-10-14 — WorldForgeV2Plan §5 M0 row 11; the model source is now Meshy, §14.)*
    tankard/beer mug, ale/wine bottle, bottle-shelf row, large keg w/ tap, hanging tavern
    sign, chandelier/candle wheel, rug/floor mat, cellar trapdoor, food set
    (plate/bread/cheese), sack/grain bag, wall decor (antlers/painting), serving tray.
  - **ROADMAP (IN PROGRESS): engine-side game-shell base classes.** The scaffold embeds
    ~29KB of shell logic (ScreenState machine, menu renderer wiring, trigger executor,
    camera follow) in every generated game — copies rot and engine fixes don't propagate
    (observed across the 06-06 vs 06-07 scaffolds). `Core::GameShell` now EXISTS
    (commit `6abd527`, 2026-06-09) and the scaffold emits a subclass of it; the camera/
    control loop is the first responsibility migrated. REMAINING: migrate the rest of the
    scaffold shell (ScreenState machine, menu renderer wiring, trigger executor) into
    GameShell, and regenerate older scaffolded projects (`create_project.py --force`).
    - **Camera & control system — ALL 4 PHASES COMPLETE** (`docs/CameraControlSystem.md`;
      commits 3567f15, 9949055, 6392a1c, d6726e4, cd29ac5, 6abd527; 2026-06-08/09).
      `CameraRig` (first_person/third_person/overhead/isometric — ortho rigs own
      projection via `Camera::getProjectionMatrix`, **glm::orthoRH_ZO** or Vulkan clips
      everything) + `ControlScheme` (fps/tank) + one shared `GameplayCameraController`
      used by the editor AND standalones (killed the duplicated loop that shipped the
      W-backward/no-mouse bug). Authoring: per-scene `game.json camera.mode/controlScheme`
      (GameShell re-resolves per transition), `set_camera` MCP `mode`+`control_scheme`
      (MCP server restart needed for the new schema), editor Camera panel Rig/Scheme
      combos (V toggle clears a forced rig). Direct-boot `startScene`→world-scene now
      reaches Playing (was stuck on Intro via two state stomps). Unscheduled polish:
      parse game.json rig knobs (distance/fov/eyeHeight, doc §4.1) into the rigs.
  - **Known intermittent:** a `vulkan-1.dll` crash (0xc0000409, fault offset d7205) on
    scene transitions — predates these changes (user's 06-06 session hit the identical
    signature). Six rapid menu↔world cycles didn't reproduce it; no repro recipe yet.
- **Game-dev feedback round 5** (UIShowcase multi-scene session, 2026-06-18; entries +
  resolutions in `docs/feedback/archive.md`). Dominant signal: **the generated standalone
  ships strictly LESS than the editor, and ImGui is bolted over the data-driven UI.** Most of
  this is round-5 scope for the "engine-side game-shell base classes" item below — the throughline
  is "migrate it into `GameShell` so generated games inherit it instead of re-deriving the editor's
  logic." **STATUS (round-5 push, 2026-06-18): the 3 must-fix-first bugs + the token-resolver are DONE
  in the scaffold generator (`tools/create_project.py`, commit `f069b47`); the `hud`-block override is
  DONE (`5f60a50`); the editor multi-scene HUD gap turned out to be ALREADY fixed (`94b1ec1`); the menu
  Back soft-lock is FIXED engine-side (`UISystem`, `161e006`). A full standalone (`R5Verify` from
  `ui_showcase.json`) was built + driven this session and LIVE-VERIFIED three of these: boots without
  crash + data-driven menu renders (resource seeding), the Credits "Playtime: 0:0X" token is RESOLVED
  not literal (token resolver), and Credits→Back returns to main with NO bounce (soft-lock). Remaining:
  the NO-ImGui-in-gameplay umbrella, paused-HUD suppression, and the GameShell migration of all of it.**
  **Standalone-driving recipe (hard-won, reusable — the feedback-#9 tooling, see [[standalone-window-driving]]):**
  the standalone has NO HTTP API. Find the GLFW window by title via `EnumWindows` (its `MainWindowHandle`
  is 0 / `FindWindow` is flaky). Drive it with `PostMessage(h, WM_LBUTTONDOWN/UP, …, MAKELPARAM(clientX,
  clientY))` and observe with `PrintWindow(h, hdc, PW_RENDERFULLCONTENT=2)` — BOTH are focus- AND
  z-order-independent, sidestepping the foreground-lock + global-cursor flakiness that wasted several
  attempts. **CRITICAL: use the real client size from `GetClientRect` (here 1024×576 under 125% DPI, NOT
  the 1280×720 canvas); menu hit-boxes are at `canvasCoord × clientW/1280`.** To-do list:
  - **⚠️ Standalone scaffold parity (the headline cluster):**
    - **✅ DONE (`f069b47`) Resource seeding (crash/empty-world):** scaffolded `shaders/` was EMPTY (no
      `.spv` → instant exit right after "Framebuffers created successfully") and `resources/` was
      missing engine defaults (`animated_characters/humanoid.anim`, `ui/default_hud.json`, `fonts/`,
      `textures/` + `materials.json`/`biomes.json`). Fix: `CMakeLists.txt` POST_BUILD now copies
      `${PHYXEL_ROOT}/{shaders,resources}` FIRST, then layers the project's own dirs on top (project
      files win). (`package_game.py` already seeded these — only the dev-build POST_BUILD was affected.)
    - **✅ DONE (`f069b47`) Player invisible + literal `{{tokens}}`:** scaffold called `setNPCManager` but
      NOT `renderCoordinator_->setEntities(&entities_)`, so the player (lives in `entities_`, not
      NPCManager) never rendered — now added. **LIVE-VERIFIED**: after the eye-height fix raised the
      third-person orbit center, the voxel humanoid player renders clearly in the `R5Verify` world.
      Also `cb.onMenuSceneLoaded` built `MenuActions` without `onResolveVariable` → literal
      `{{story.gold}}`/`{{playtime}}`; now wires `acts.onResolveVariable = gameMenuRenderer_->onResolveVariable`
      — **LIVE-VERIFIED**: the standalone Credits panel showed "Playtime this session: 0:0X" resolved, not literal.
    - **✅ DONE (`5f60a50`) Ignores game.json `hud` block:** scaffold loaded `loadHudInto(..., nullptr)`
      hardcoded in onInitialize (before game.json was parsed), so it ALWAYS loaded `default_hud.json`.
      Fix: split like the editor's `setupGameHud()` — onInitialize keeps `initUISystem()` + data-provider
      registration, but the HUD PANELS now load in `loadGameDefinition()` once `gameDef` is parsed, passing
      `gameDef.contains("hud") ? &gameDef["hud"] : nullptr` (before the multi-scene transition; single call
      since `loadHudInto` addScreen()s per panel). **`combat.mode` honoring deferred** — the scaffold has no
      `CombatDirector` yet; that belongs with the GameShell migration / combat-HUD re-homing track.
    - **✅ DONE + LIVE-VERIFIED (`161e006`) Menu Back soft-lock:** `UISystem::handleInput`
      (and `injectClick`) delivered ONE click to EVERY visible screen in one pass; `close_submenu` reveals
      `menu:<startPanel>` mid-loop and (when that panel is iterated LATER — `screens_` is actually an
      `unordered_map`, so it's HASH-order-dependent, not the alphabetical `std::map` the feedback guessed)
      it re-consumes the same click → Credits→Back bounces. Fix: both methods now snapshot the visible
      screens via `visibleScreenSnapshot()` BEFORE dispatch, so a screen revealed by an onClick can't
      receive that same click (order-independent). LIVE-VERIFIED on the `R5Verify` standalone: opened
      Credits, clicked Back (which sits over the main menu's Credits button) → returned to MAIN, no bounce.
      (The editor is NOT a valid surface — its multi-scene menu transition is unreliable/stuck, feedback
      #2, and never loads the menu into the foreground UISystem; had to build + drive a real standalone.)
    - **✅ DONE (`f069b47`) Double dialogue box:** ImGui `renderDialogueBox` AND data-driven `hud_dialogue`
      both drew while dialogue was active. Editor gates the ImGui path to AI conversations (Application.cpp
      ~2801); scaffold never did. Fix: gate the scaffold's ImGui box to `isAIConversation()` — complementary
      to the `hud_dialogue` visibility provider (`active && !isAIConversation()`), so trees → data-driven
      panel only, AI → ImGui box only.
    - **HUD/prompts persist while paused:** ESC pause leaves the data-driven HP bar + `[E]` prompt
      rendered under/over the ImGui pause menu (they don't coordinate visibility).
  - **NO ImGui in gameplay (architecture umbrella — parent of the pause-look / double-dialogue /
    pause-overlay items):** today the scaffold renders nearly the entire non-menu-scene UI through ImGui
    (`renderIntroScreen`/`renderVictoryScreen`/`renderCreditsScreen`/`renderMainMenu`/`renderCountdownHud`/
    `renderPauseMenu`/`renderSettingsScreen`/`renderDialogueBox`/`renderSpeechBubbles`/`renderInteractionPrompt`)
    — a different, unstyled app bolted onto the data-driven menus. End state: every one of these is a
    data-driven UISystem panel, the scaffold carries NO ImGui gameplay calls, ImGui is opt-in debug only.
    Needs data-driven equivalents for pause/settings/victory/intro/credits + speech-bubble + interaction-prompt
    + countdown, wired in `GameShell`.
  - **✅ ALREADY FIXED (`94b1ec1`, confirmed live this session) Editor multi-scene HUD gap:**
    `setupGameHud(gameDef)` + `combat.mode` were only called on the SINGLE-scene path; both multi-scene
    paths (`autoLoadGameDefinition` ~5335; `load_game_definition` handler ~13155) now call them BEFORE
    transitioning. The fix landed same-day as the feedback. Confirmed live: loading `ui_showcase.json`
    over HTTP into the editor logs `[HUD] Loaded engine default HUD` + all `hud_*` panels on the
    multi-scene path. (Note: the editor's menu-scene *transition itself* is still unreliable — see the
    soft-lock note above — but the HUD-setup gap is closed.)
  - **ROADMAP (NEW): functional smoke-test harness for generated games (HIGH PRIORITY / process).**
    Sessions keep "verifying" via API/state probes (`/api/dialogue/state` says active → "dialogue works")
    and ship obvious visual defects (invisible player, double dialogue, literal `{{tokens}}`, soft-locked Back,
    Continue→Credits dead-end, void world). The standalone has NO HTTP API, so input must be injected — this
    session bootstrapped it in PowerShell (find GLFW window by title via EnumWindows since MainWindowHandle=0,
    screenshot via CopyFromScreen, click via ClientToScreen+mouse_event at the 1280×720 canvas, keys via
    keybd_event). Ship as a real tool. The harness must (a) drive the BUILT game not the editor API,
    (b) exercise EVERY interactive element + state transition (not a happy path), (c) judge the rendered OUTPUT
    via a vision pass. Bake the checklist into game-dev session instructions so thorough play-testing is the
    DEFAULT: every button/Back fires (no dead-ends/soft-locks); Continue continues / New Game fresh / Quit quits;
    no duplicate-overlapping UI, nothing missing, all `{{tokens}}` resolved; behavioral "feel" (characters face
    each other in dialogue, camera frames the speaker, NPCs react, nobody in the floor). Bar: don't call a
    feature "verified" without watching it work on screen and trying to break it.
  - **Editor menu live-preview reliability (gotcha, same family as the soft-lock):** driving a menu scene's
    buttons via `POST /api/ui/click` at scaled coords (canvas 1280×720, `sx = ui.width()/1280`) returned
    `{"consumed":true}` and open/close submenu worked, but a `transition_scene` button never fired (no
    SceneManager transition logged) and Back went unresponsive after a couple interactions; had to drive
    `POST /api/scene/transition` directly. Confirm whether `onMenuSceneLoaded`→`loadMenuInto` handles
    `transition_scene` like the standalone, or whether queued `ui_click`s race the scene pump.
  - **Dialogue "feel" (to verify/fix):** talking to an NPC, player + NPC don't clearly turn to FACE each
    other and the camera doesn't reframe to the conversation (you talk to the player's back). A polished
    dialogue start should rotate both participants + ease the camera to an over-the-shoulder framing. The
    kind of behavior the smoke-test harness should assert.
  - **Combat `end_turn` gotcha (doc/small-fix):** `/api/rpg/combat/end_turn` only RECORDS a pending player
    intent applied by `PlayerTurnController`; an API-started encounter (`combat/start` → `beginEncounter`)
    never engages that controller, so `end_turn` is a no-op. `/api/rpg/combat/next_turn`
    (`CombatDirector::advanceTurn`) advances directly — use it to script turns in a test. Consider making
    `end_turn` advance the director when no controller turn is active, or document it.
  - **Live-inspection follow-ups (2026-06-18, user poked the `R5Verify` standalone):**
    - **✅ DONE + LIVE-VERIFIED First-person camera at knee height:** `GameShell` fed the rig a flat
      `eyeHeight = 0.5` over the character's FEET (`worldPosition` is the capsule bottom) → FP looked out of
      the shins. Now derives `eyeHeight = getControllerHalfHeight() × 1.8` (≈ eye level, scales with the
      model); explicit `game.json camera.eyeHeight` wins. Verified on `R5Verify`: FP view raised to standing
      height, third-person now frames the body (default humanoid halfHeight 0.95 → eye ≈ 1.71, was 0.5). **NOTE: the editor has a PARALLEL hardcoded `eyeHeight` (0.5/0.6)
      on its own `cameraCtl_` path (Application.cpp ~3429/4856) — still needs the same treatment.**
    - **✅ DONE + LIVE-VERIFIED ESC pause menu was ImGui-styled** — FIRST SLICE of the NO-ImGui-in-gameplay
      umbrella. New engine `UI::loadPauseMenuInto`/`unloadPauseMenuFrom` build a data-driven `pause:*`
      overlay from `resources/ui/pause_menu.json` (dark scrim + PAUSED + Resume/Settings/Main Menu/Quit),
      via new `MenuActions::onResume/onSettings/onMainMenu` + action types `resume`/`open_settings`/`main_menu`.
      Scaffold loads/unloads it to match `ScreenState::Paused` + drives `handleInput`; the ImGui
      `renderPauseMenu` call is removed. Verified on `R5Verify` (ESC → styled overlay, Resume → gameplay).
      **Pattern established for the remaining screens** (Intro/Victory/Credits/Settings): a `load<X>Into`
      builder + `<x>:*` screen namespace. (Settings since migrated; HUD-suppression-while-paused #11 since
      done — see the dedicated entries below. EDITOR still uses ImGui `renderPauseMenu`.)
    - **✅ DONE + LIVE-VERIFIED Intro/Victory/Credits screens (2nd umbrella slice):** refactored the pause
      builder into a shared `loadOverlayFromFile`; added `loadGameScreenInto(ui,"intro"|"victory"|"credits",…)`
      / `unloadGameScreenFrom` + `MenuActions::onShowCredits` + `show_credits` action. Authored
      `resources/ui/{intro,victory,credits}_screen.json` with `{{title}}`/`{{tagline}}` tokens. The scaffold
      now has ONE reconcile loop mapping `ScreenState`→overlay (pause/intro/victory/credits), (un)loading on
      change + driving `handleInput`; the three ImGui `render*Screen` calls are gone. Verified on `R5Verify`
      (temp `player_jumped→show_victory` trigger → data-driven VICTORY! with resolved title → Credits with
      resolved title+tagline). **Remaining ImGui gameplay surfaces:** `renderMainMenu` (fallback) +
      `renderSettingsScreen` (heaviest — sliders/dropdowns/keybinds) + `renderCountdownHud` + speech bubbles
      + interaction prompt; HUD-suppression-while-paused (#11); intro any-key-continue (Continue button only
      now); the editor's own ImGui screens.
    - **✅ DONE + LIVE-VERIFIED Settings screen (3rd umbrella slice):** `buildMenuElement` now builds
      slider/checkbox/dropdown bound BIDIRECTIONALLY to `GameSettings` via new `MenuActions::onGetSetting`
      /`onSetSetting` (floats; checkbox=0/1, dropdown=index) + `onBack`/`back` action. Authored
      `resources/ui/settings_screen.json` — standard **Graphics** (Resolution/V-Sync/Fullscreen/FOV),
      **Audio** (Master/Music/SFX), **Controls** (Mouse Sensitivity). Scaffold folds Settings into the one
      reconcile loop, wires get/set to GameSettings + window/camera/device (apply live, save on Back); ImGui
      `renderSettingsScreen` removed. Verified on `R5Verify`: pause→Settings shows all widgets at current
      values (1600x900 / Off / FOV 45 / vols), FOV slider click 45→111 applied, Back saved + returned to
      pause. **Deferred:** keybind rebind, brightness/invertY (no apply path), AI settings (dev-only).
      **Polish:** open-dropdown overlap; layout tall (bottom rows near client edge at 125% DPI).
    - **✅ DONE + LIVE-VERIFIED Fallback main menu (4th slice):** data-driven `mainmenu:*` overlay
      (`mainmenu_screen.json`, `{{title}}` + New Game/Options/Quit) via new `onStartGame`/`start_game`;
      scaffold reconcile maps `ScreenState::MainMenu`→it; ImGui `renderMainMenu` removed. Verified
      (pause→Main Menu → data-driven title screen). **With this, EVERY `ScreenState` screen is off ImGui:
      Intro/MainMenu/Victory/Credits/Settings/Paused.** (Menu-scene games still render their menu scene,
      not this fallback.)
    - **✅ DONE + LIVE-VERIFIED Countdown HUD (5th slice):** `hud_countdown` panel in `default_hud.json`
      (top-center, isTitle), `visibleWhen "countdown.active"`, text bound to `countdown.text`; scaffold
      registers both providers from `TriggerSystem::getActiveCountdowns()` (label + `M:SS.s` of the first
      active countdown) and no longer calls ImGui `renderCountdownHud`. Verified on `R5Verify` (temp 120s
      `timer` trigger → "Escape in  1:52.6" top-center). **Gotcha:** a `timer` trigger needs a NON-EMPTY
      `then` array or it's rejected (`Triggers: loaded 0`). **Follow-ups:** single countdown (no Repeater);
      no red-under-10s urgency (labels lack a color bind); editor still ImGui.
    - **✅ DONE + LIVE-VERIFIED Speech bubbles + interaction prompt (6th slice) — and the SCAFFOLD IS NOW
      ImGui-FREE FOR GAMEPLAY:** new `UISystem::worldToScreen` (project world→screen px) + `addWorldLabel`
      (per-frame imperative world-anchored text, drawn after retained screens, centered + above the point,
      cleared each frame). Scaffold projects each `SpeechBubbleManager` bubble + the `InteractionManager`
      nearest-NPC pos and queues labels; ImGui `renderSpeechBubbles`/`renderInteractionPrompt` removed.
      Verified on `R5Verify` (player spawned next to Elder Maewyn → mouse-looked to frame her → "Interact"
      prompt renders above the NPC). **The only ImGui render call left in the generated scaffold is
      `renderDialogueBox`, gated to AI conversations (intentional — UISystem lacks scroll + text-input).**
      Verifying this needed live mouse-look injection (`mouse_event` relative motion drives the captured
      FPS camera once the window is foregrounded) — extends the [[standalone-window-driving]] recipe.
    - **✅ DONE + LIVE-VERIFIED HUD-suppression while paused (#11, 7th slice):** `loadPauseMenuInto` now
      hides every non-`pause:*` screen (the translucent scrim used to let the HUD bleed through);
      `unloadPauseMenuFrom` re-shows them (visibleWhen re-gates). The scaffold also gates speech-bubble /
      interaction-prompt world labels to `ScreenState::Playing`. Verified on `R5Verify`: the top-center
      countdown HUD shows during gameplay and VANISHES when paused, returns on resume.
    - **✅ DONE + LIVE-VERIFIED AI conversation box (8th slice — the LAST gameplay ImGui surface):** built
      the missing UISystem text-input infra: GLFW **char capture** (`WindowManager` char callback re-owned in
      `reinstallScrollCallback` after ImGui steals it → `InputManager::handleChar`/`getTypedChars`/per-frame
      clear), a **`UITextInput` widget** (UISystem routes typed chars + edge-tracked Backspace/Enter to the
      focused field; `buildFromJson` "textinput" type), and `UI::setupAIDialogue` (dialogue.ai* providers +
      the `hud_ai_dialogue` panel's field submit → `submitPlayerMessage`). Scaffold + editor drop the ImGui
      `renderDialogueBox` entirely; scaffold gates tree keybinds (E/Enter/1-4) off during AI typing. Verified
      in the editor (project-open + world scene + active AI convo via an Ollama provider): box renders with
      the NPC greeting, the field auto-focuses (no placeholder), and typed chars echo in.
      **⚠️ VERIFICATION GOTCHAS worth remembering:** (1) the editor SKIPS `UISystem::handleInput` in
      launcher mode (`!launcherActive_` gate) — input only runs with a PROJECT open (`--project`), though the
      HUD still RENDERS; (2) the editor's GLFW window title under `--project` is the PROJECT name (e.g.
      "R5Verify"), class `GLFW30` — not "Phyxel"; (3) inject text with `PostMessage(WM_CHAR)` (no keydown =
      no editor keybinds fire) — `keybd_event` letters trigger editor keybinds and wreck the scene; (4) an AI
      convo needs a configured provider to START ("no API key" otherwise) — Ollama needs no key. See
      [[standalone-window-driving]].
      **Follow-ups:** long input overflows the field (no horizontal clip/scroll); em-dash → `?` in the bitmap font.
    - **✅ DONE Deferred settings rows (9th slice):** added Brightness (→ `setAmbientLightStrength`),
      Invert-Y (→ new `InputManager::setInvertY` flipping `mouseDeltaY`), and an AI section (Provider dropdown
      + Model/API-Key `textinput` fields) to `settings_screen.json` (now two columns). Needed: new
      `MenuActions::onGetSettingText`/`onSetSettingText` (STRING settings) + a `textinput` type in
      `buildMenuElement`; scaffold wires them to `GameSettings` + `AIConversationService::setLLMConfig`.
      **Keybind rebind STILL deferred (real blocker, not laziness):** `InputManager::registerAction` uses
      HARDCODED GLFW keys; `GameSettings.keybindings` is only saved/loaded, never applied — a rebind UI is a
      dead control until the input action system is rewired to read from settings. Polish: API-key unmasked;
      long input overflows the field.
      **Also fixed (found during verification): ESC pause is now EDGE-TRIGGERED in the scaffold** (member
      `escPrev_`). `isKeyPressed` is HELD-STATE, so the old `if (isKeyPressed(ESC)) togglePause` toggled pause
      every frame ESC was held → a long press = even # of toggles = no pause (flaky). **NO key-input
      regression existed** — diagnosed via a temporary log: `glfwGetKey(ESC)=PRESS` + `WantCaptureKeyboard=0`,
      i.e. isKeyPressed works. **VERIFICATION GOTCHA:** `PostMessage(WM_KEYDOWN)` does NOT update GLFW's
      polled `glfwGetKey` state (only WM_CHAR took that path); use foreground + `keybd_event` (real OS key
      events) for game KEYS in the standalone, and TAP briefly (a long hold multi-toggles). See [[standalone-window-driving]].
    - **NO-ImGui umbrella — what's LEFT (none gameplay-facing in shipped games):** keybind rebind (blocked on
      the input-action rewire above), and the EDITOR's own ImGui screens
      (`renderPauseMenu`/`renderMainMenu`/`renderSettingsScreen`/`renderCountdownHud`/`renderSpeechBubbles`/
      `renderInteractionPrompt` on the editor's `cameraCtl_`/Application path — separate from the scaffold).
      **The generated/shipped game is now 100% ImGui-free for gameplay UI.**
      The `buildMenuElement` widget+binding additions (slider/checkbox/dropdown + onGetSetting/onSetSetting)
      are reusable for any future data-driven control screen. **Also worth doing:** for menu-scene games,
      pause/credits/victory "Main Menu" should `transition_scene` back to the menu scene rather than the
      `ScreenState::MainMenu` fallback overlay.
- **Water system — FULL FEATURE MERGED TO `main`** (commit `80f9998`, 2026-06-06). Design:
  `docs/Water.md`. Default **OFF** (per-world `"water":{"enabled","seaLevel",...}` block
  in game.json, applied in `Application::autoLoadGameDefinition`), so it's inert for projects
  that don't opt in. **Architecture:**
  - **Sim** = a mass-conserving **cellular automaton** in `WaterSimulation` (pure CPU,
    unit-tested — `tests/core/WaterSimulationTest.cpp`, 12 tests). `WaterManager` runs it over a
    **fixed region** (origin `(0,8,0)`, dims `64×32×64` — water ONLY exists inside that box),
    reads terrain solidity from chunks (`syncSolidsFromChunks` → `hasVoxelAt`, **one bool per
    full voxel**), steps at 20 Hz. Features: gravity/compression upflow, horizontal leveling,
    evaporation sink, ocean seam (connectivity-gated implicit reservoir via `fillOcean`),
    springs (persistent sources), channels (no-evap riverbeds), destruction auto-flood (voxel
    occupancy callback from `ChunkManager`).
  - **GPU port** = `shaders/water_flow.comp` (gather formulation, opt-in via `water_gpu`
    command). Works + conserves mass, but **NOT yet a perf win** (synchronous per-step readback);
    CPU is the reference path.
  - **Render** = `WaterRenderPipeline` (flat implicit sea plane - DELETED 2026-11-16, WaterCore §55.2; the class keeps the underwater fog + sea state)
    + `WaterCellRenderPipeline` (per-cell instanced surface; **sloped seamless tops** via a
    shared corner-height grid, **side faces + vertical waterfall curtains**, depth-darkened
    translucency). Mist = soft `VfxSystem` bursts at detected waterfall lips (`WaterManager::
    waterfalls()`), with `VfxBurstParams.posJitter` for an even cloud.
  - **Debug HTTP** (`/api/debug/`): `place_water`, `water_sync`, `water_stats`, `set_sea_level`
    (moves the sim AND the sea-plane renderer together), `add_ocean_seed`, `clear_ocean`,
    `water_ocean_boundary` (seed the sea from the region frontier — water docs, consolidated in docs/Water.md),
    `water_table_level` {x,z} (probe the baked hydrology water level at any world column — Phase C),
    `place_spring`, `clear_springs`, `set_channel_region`, `water_gpu`, `water_save`.
    **GOTCHA:** a CommandRegistry handler is NOT reachable over HTTP until it also gets an explicit
    `srv.Post("/api/debug/<name>", ...)` route in `EngineAPIServer.cpp` (silent empty response
    otherwise). game.json `water` block keys: `enabled`, `seaLevel` (default = shared
    `Core::kSeaLevelY`, `engine/include/core/WorldConstants.h`), `oceanBoundary`, `bakedTable`
    (default true: bind the streamed generator's hydrology bake so ocean/lakes fill at baked levels —
    needs `world.streaming: true`), `oceanSeeds`, `springs`, `channels`.
  - **GOTCHAS:** (1) `place_water`/`place_spring` into a **solid voxel does nothing** — target the
    AIR cell (e.g. spring on a platform whose top voxel is y19 goes at **y20**). (2) Sub-voxel
    terrain (subcubes/microcubes) is **NOT supported** — the sim is full-voxel; partial voxels
    collapse to all-solid/all-empty. (3) Water lives only in the fixed 64×32×64 region.
  - **Waterfall test recipe:** build a platform + a ≥1.5-cell cliff + a catch pool with side
    walls + end dam; `water_sync`; `place_spring` on the platform's AIR cell; `place_water` to
    feed; mist auto-spawns at lips where the drop ≥1.5. (Over-pouring fills the catch pool and
    erases the drop → fall/mist stop; drain by removing the dam.)
  - **NEXT (all on `main`, branch `feature/water-system` retained):** **real planar reflection**
    — newly **UNBLOCKED**, main fixed the mirror pass (axis/winding/torn geometry); re-enable the
    dormant reflection branch in `water.frag`, give water its OWN reflection pass (don't reuse the
    old broken path). **Refraction + depth-color-through-surface + foam** — needs a POST-SCENE
    water pass sampling `PostProcessor`'s offscreen color + depth (move water out of the scene
    pass). **Buoyancy/swim** gameplay. **GPU perf** (async/no-readback + active-set/sleep +
    GPU-expand rendering). **Sub-voxel floors** (cheap option: per-cell fractional floor height
    from sub-occupancy — no cell-count change). **Uniform-span mist** (decouple emission from
    per-cell live flow to remove the slight side-bias). None are blockers.
- **Render perf:** 18 → 235 FPS via removing two per-frame brute-force loops (mirror-voxel
  scan cache + `getPerformanceStats` O(1)). Since done: the OIT pass is skipped when no visible
  chunk holds transparent voxels, and the opaque and OIT passes draw 6-index quads (the shadow pass
  stays 36-index, see `RenderDensityPlan.md`). Still open: backface cull (winding is fragile, see
  the render docs).
- **Performance program — toward "100s of characters + rich worlds" (2026-06-15):** the
  emphasis is performance-as-a-design-constraint. Standing instrumentation = the per-pass
  endpoints (`/api/debug/frame_profile`, `gpu_scopes`, `engine_timing`); grade features
  against a frame budget (e.g. 120 fps = 8.3 ms; render ~4.5 / characters ~2 / physics ~1).
  Measure first — this session almost optimized a non-bottleneck (see below).
  - **Character/crowd perf (DONE + verified):** per-character CPU cost was the variable cost
    (NOT render/GPU; GPU upload ruled out — `updateCharacterInstanceBuffer` is a trivial
    host-coherent memcpy). Measured **Release ≈0.15 ms/char, linear**; Debug ≈1.3 ms/char
    (glm un-inlined + per-frame `std::map` allocs). A user's "1000→250 fps from one character"
    was almost certainly a **Debug build** (Release is a non-issue). Shipped four opts, all
    verified: (1) **`RagdollCharacter` caches `parts` grouped by boneGroupId**
    (`getPartGroups()`, lazy-rebuilt on size change + `markPartGroupsDirty()` in
    `clearBodies`) — kills the per-frame `std::map` in the update loop AND both render-batch
    sites (`RenderCoordinator` main + shadow); 5-char `Entities` phase **6.7→2.7 ms** Debug.
    (2) binary-search keyframes (`AnimationSystem::findKeyframeIndex`). (3) persistent-map the
    character instance buffer (`VulkanDevice`, was map/unmap every frame). (4) deleted the
    per-frame static-`debugFrame` bone-dump `LOG_TRACE` block. **Plus per-character animation
    LOD** (`AnimatedVoxelCharacter::update`): distant chars tick at 30 Hz (>30 u) / 15 Hz
    (>60 u), banked dt folded into the next tick so movement/root-motion are preserved;
    per-instance `m_lodJitter` (±20% period) destaggers crowds (10 far chars 5.05→0.47 ms,
    spike 5.2→1.8 ms). Viewer pos set per-frame via `setViewerPosition` in BOTH the editor
    (`Application`) and **`GameShell::updateGameplayCamera`** (so packaged games inherit it).
    LOD thresholds are header constants; `setLODEnabled(false)` disables. **Caveat: distance
    LOD does NOT solve "100s ON SCREEN"** — on-screen = near = full rate. That needs the
    structural crowd track (PARKED, user-deprioritized): GPU skinning / Vertex Animation
    Textures, cross-character draw-call batching (today each char = ~15-20 draws × main+shadow
    passes), shared-pose dedup, impostors.
  - **World perf findings (measured, 64-chunk Perlin, 2026-06-15):** **frustum culling WORKS**
    (14/64 chunks drawn looking in, 0 looking away; 1 instanced draw per visible chunk — draws
    are NOT the world bottleneck). Interior face culling is excellent (12.3M of 12.6M faces
    dropped at mesh time). **GAPS:** (a) **no greedy meshing** — 325K faces = 1.30M verts
    (4/face), every face its own quad; merging coplanar same-material faces would cut Static
    Geometry vtx cost, but the static pipeline is instanced-unit-quads (8 B `InstanceData`) so
    it's an architectural rework; (b) **no occlusion culling** (`fullyOccludedCubes:0`) —
    big lever for caves/cities/interiors; (c) **no voxel LOD** — distant chunks full-res, so
    view distance scales Static Geometry + Shadow linearly (the lever for large worlds).
  - **SSAO is OFF now (DONE + verified, 2026-06-15):** the SSAO pass ran **unconditionally
    (~3.3 ms GPU)** but its output was **consumed by nothing** — `post_process.frag` binds
    `ssaoTex` but the multiply is disabled (shader header comment) and `voxel.frag` never
    samples it. Flipped `PostProcessor::ssaoEnabled` default → **false** (`renderSSAO` already
    early-returns on it). Verified: SSAO scope 3.3→0 ms, frame ~10.3→6.5 ms / fps ~100→155
    (Debug), **visuals identical** (output was unused). Re-enable (`ssaoEnabled=true`) ONLY
    when the post-process SSAO multiply is fixed + re-enabled so the cost buys a visible
    result. Per-pass GPU now (Debug, 64-chunk view): Scene/StaticGeo 2.9, Shadow 1.4,
    ImGui 0.69 (editor-only), Post 0.2.
  - **Shadow range 150→110 (DONE + verified, 2026-06-15, commit `14709ca`):** the shadow pass
    renders every chunk within `ShadowMap::m_shadowRange` of the camera (360°, no frustum
    cull) into the 2048² map, so cost ~range² and is vertex-bound over distant high-relief
    terrain. After SSAO it was the top GPU cost (~3.68 ms in mountains). 150→110 cut it to
    ~0.92 ms (8-sample stable), shadows still correct/sharper near camera. Slider-tunable.
  - **Occlusion culling Phases 1–2 (DONE, flag-gated OFF, 2026-06-15, commits `39b433a`,
    `2cce03f`):** Minecraft-style chunk visibility graph. `Chunk::computeVisibilityMask()`
    flood-fills 32³ air into 6-connected components on rebuildFaces → `m_faceConnect[]` /
    `facesConnected(a,b)` (opaque cubes block; empty/subdivided/transparent = air, errs toward
    visible). `RenderCoordinator::applyOcclusionCulling()` BFS from the camera chunk through
    air-connected, frustum-visible chunks; unreached = culled. Conservative (no anti-wraparound)
    so **no false holes** (verified). Toggle: `POST /api/debug/occlusion {enabled:bool}` (→
    `setOcclusionCullingEnabled`) or `PHYXEL_OCCLUSION=1`. **KEY FINDING — chunk-granularity
    occlusion ≈ "cave culling": it only helps where solid FULLY fills chunks
    (underground/caves/enclosed interiors); OPEN SURFACE scenes see ~0 benefit** because the
    continuous above-ground air layer connects every chunk's graph (a city street culled 0;
    sub-chunk buildings don't partition the air). Verified working in a wall+gap test (drawCalls
    2→1, identical screenshots). Open follow-ups: anti-wraparound pruning (more culling, risks
    holes — test carefully), sub-chunk/portal occlusion for surface scenes, wire into game.json.
  - **Greedy meshing + variable-size faces (DONE + verified, 2026-06-15, commit `e916d1e`):**
    voxel-LOD track Phase A+B. A static cube-face instance can now span a WxH rectangle:
    `packCubeFaceDataSized` encodes (sizeU-1,sizeV-1) in the cube face's spare bits 20-31
    (sizeU/sizeV = vertexID bit0/bit1 axis extents; =1 reproduces packCubeFaceData).
    `static_voxel.vert` scales the unit quad's two in-plane axes + tiles UV (subcube/microcube
    branches untouched); `voxel.frag` wraps the atlas sample with `fract()` (half-texel inset)
    + `textureGrad` (continuous derivatives → no mip seam). `ChunkRenderManager::rebuildCubeFaces`
    now greedy-merges visible cube faces per (direction, slice), keyed on textureIndex+flags,
    honoring the cross-chunk NeighborLookupFunc. **Verified (64-chunk Perlin): 325,636→53,486
    faces / 1.30M→214K verts (6.1x), pixel-identical (textures tile seamlessly incl. close-up,
    multi-material splits correct), Debug FPS 171→277.** Flat/built surfaces reduce ~1000x.
    Render-only; collision/physics untouched. The variable-size face format is the foundation
    Phase C reuses.
  - **Phase C — distance voxel LOD: ATTEMPTED, BROKEN, REVERTED (2026-06-15, reverts
    `917dd09`/`acea8ef` of `1966a2e`/`6c9d74a`). Full writeup + retry plan was in `docs/VoxelLOD_TODO.md` (removed in the 2026-06-27 docs cleanup; recover from git history if revisiting).**
    Downsampled distant chunks to 16³/8³ + skirts.
    Earlier "verified" claims were INVALID — two compounding traps:
    1. **⚠️ RENDER-DISTANCE GOTCHA (remember this):** `Application::maxChunkRenderDistance` is
       **~96 at runtime** (set low somewhere, NOT the 1000 header default), so the camera far
       plane frustum-culls everything past ~96 u. Every "far LOD terrain" screenshot was the
       96 u cutoff, not LOD. Raise it with **`POST /api/debug/render_distance {distance}`** (the
       one piece kept from this attempt — genuinely useful) before judging anything at distance.
    2. The LOD>1 **"boundary shell"** (drawing full boundary walls on every coarse chunk) sealed
       chunks in boxes, **masking a broken coarse mesh**. With render distance raised AND walls
       culled, the downsampled mesh is **holey / fragmented** (sparse disconnected faces, proven
       up close + in wireframe). So the downsampling + coarse cross-chunk culling is wrong.
    LESSON for the next attempt: validate LOD at a **proper render distance** AND **up close**
    (force tiny lod distances so a coarse chunk is right in front), in **wireframe** — not from
    afar where a render cutoff or boundary shells can fake "it works". The variable-size face
    format (greedy meshing, below) is sound and is still the right foundation; the bug is in the
    downsample-to-watertight-coarse-mesh step.
  - **NEXT perf levers (ranked):** retry voxel LOD with a watertight coarse mesher (validate
    up-close + wireframe + proper render distance) → occlusion in real cave/dungeon content
    (toggle exists) → crowd-rendering (VAT/instancing, parked) which is the true blocker for
    100s on screen.
- **Debris/particle solver perf:** the GPU particle solver (`GpuParticlePhysics`,
  `recordComputeCommandsNew`) dominated frame time under debris load. **Per-pass GPU timing
  is now built in** — `recordComputeCommands` takes an optional `GpuProfiler*` and emits
  phase scopes on the first physics tick: Setup / GridClear / GridBuild / SortScan /
  SortScatter / NarrowVoxel / ColoringCSR / Solve / Finalize, nested under "GPU Particles"
  in the `gpu_scopes` endpoint. **How to use:** break a wall (`apply_damage`, ~3000 debris),
  then `curl /api/debug/gpu_scopes` + `/api/debug/engine_timing`.
  - **FIXED:** the inter-particle broadphase prefix sum (`particle_sort_scan.comp`) was a
    SINGLE GPU thread serially scanning all 64³=262,144 grid cells every tick — ~24ms/tick,
    a FIXED cost regardless of particle count, ~72% of the solver. Replaced with a 3-pass
    work-efficient parallel scan (`particle_scan_block` / `_blocksums` / `_add`). Result
    (Debug, 3166 debris): SortScan 24ms→0.2ms, solver 130ms→10ms, ~7→50 FPS, and physics
    back to 1 tick/frame (the low-FPS→more-ticks spiral stops). Lesson: a `dispatch(cmd, 1)`
    over a large buffer is a serial-scan trap — check dispatch sizes.
  - **Next targets** (per the per-pass breakdown): NarrowVoxel (~5ms) and Solve (~3ms).
  - **Settling "popcorn": SOLVED 2026-10-03, read [DebrisSettlingPlan.md §R](DebrisSettlingPlan.md).**
    The causes were in GPU contact GENERATION, not solver tuning or sleep:
    - voxel contact point at the face centre;
    - normals from internal faces;
    - predicted motion counted twice;
    - α applied to speculative gaps;
    - dyn-dyn manifold built on A's far face with inverted clip planes;
    - hard-contact push became velocity;
    - no static friction;
    - colour-skipped bodies.

    Gate for any solver change: `tools/debris_settle_bench.py` on the DebrisLab project.
    **The historical note below is SUPERSEDED.** Its "root cause" was only a symptom (it is
    correct that position deltas become velocity, but the overlaps came from the defects
    above), and its proposed "fix" (sleep) is exactly what hid the problem.
    *Historical (2026-06):* debris stays too
    energetic, esp. in concave/bowl piles. Root cause: it's a pure position-based solver
    (NO restitution term anywhere — confirmed; so it's not "bounciness" to tune down) —
    resolving penetration moves position, and position deltas become velocity, so overlap
    injects energy. Two feeders: (1) spawn overlap — FIXED, shatter pieces now spawn at
    distinct non-overlapping sub-cell positions (`DamageSystem::applyDamage`), which removed
    the spawn-time burst but did NOT fully calm dense piles; (2) dense bowls — many
    simultaneous contacts under-converge in 8 solve iters + there's no sleep system, so
    residual jitter never halts (bodies are fully solved until the ~25s lifetime expires).
    Remaining real fix = a **contact-aware sleep/freeze with hysteresis** (also the biggest
    steady-state perf win). RISK: legacy XPBD sleep "oscillated in/out on stacks" — needs
    island-based waking + separate sleep/wake thresholds. Player-wake is easy (the per-limb
    char push in `solver_integrate.comp` just clears the sleep flag, as legacy did);
    debris-waking-debris (island propagation) is the hard part. User tabled this to avoid
    regressing working behavior — pick it up deliberately, not casually.
- **Spell-cast animation pipeline (2026-06-10): Phases 0–2 DONE, verified in-engine.**
  `tools/anim_pipeline/`: `anim_format.py` (parse/write/splice the text .anim — round-trip
  verified lossless on humanoid.anim), `anim_lint.py` (mechanical-jank gates: unit quats,
  >120° slerp-ambiguous segments, loop closure; plus per-bone angular velocity/accel envelope
  calibrated from known-good clips via `calibrate`), `pose_dsl.py` (sparse-key clips as
  (time, named-pose, ease) on top of the idle@0 stance; smoothstep subdivision; sign-continuous
  quats by construction), `generate_casts.py` (8 cast clips spliced into humanoid.anim),
  `probe_axes.py` + `spell_anim_resolver.py`.
  - **6 animation families** mapped from SpellDefinition by rules in
    `resources/spells/spell_anim_families.json` (overrides: fireball/hold_person → bolt):
    bolt=cast_quick, thrust=cast_standard, call_down=cast_call_down, touch=cast_touch,
    ward=cast_ward, ritual=cast_windup/loop×N/release. Cast-time speed = playback rate
    clamped [0.7,1.4] toward per-CastingTime targets + structural loop-count for rituals;
    skill hook = rate × (1 + 0.05·(prof−2)). clip_meta carries castFamily/castRole/releaseFrame
    (VFX fire moment; mirrors hitFrameFraction).
  - **CRITICAL conventions** (cost a wrong-direction round): character at rotation 0 FACES +Z
    (do NOT deduce facing from screenshots — user caught arms animating backward); arm-bone
    deltas on idle stance: −Z=swing forward (casting axis), +X=across body, +Y=twist. Clip rot
    keys are ABSOLUTE local rotations → full-body clips must key all 52 channels. clip_meta
    comments only legal at top of file. `orbit_screenshots` multi-view in one call can return
    identical images (request one view per call); `get_bone_positions` = 12 segment boxes only.
  - **Phase 3 (C++ wiring) DONE + verified live (2026-06-10):**
    - `AnimatedCharacterState::Cast` + `castSpell(vector<CastSegment{clip,speed,loops}>)` in
      AnimatedVoxelCharacter — segment queue (ritual = windup + loop×N + release), per-segment
      playback rate (multiplies the animTime tick; duration checks use duration/speed),
      `setOnCastRelease` fires once at the FINAL clip's hitFrameFraction (carries releaseFrame).
      Movement frozen during cast; rejected while sitting/airborne/already casting.
    - `Core::SpellAnimMapper` (engine/src/core/SpellAnimMapper.cpp) — C++ port of
      tools/anim_pipeline/spell_anim_resolver.py; loads
      `resources/spells/anim/spell_anim_families.json` (moved into anim/ subdir so
      SpellRegistry's *.json glob doesn't eat it).
    - `cast_spell` handler (Application.cpp) — resolves caster ("caster" param: player/NPC),
      lazy-loads SpellRegistry + mapper, faces the target, plays the plan, defers VFX +
      destruction to the release callback; falls back to immediate VFX when spell unknown /
      "animate":false / character can't cast. Verified: fire_bolt (bolt @0.7 speed, deferred
      VFX in logs) and animate_dead (full 6.3s windup/4-loop/release sequence polled via
      /api/animation/state, VFX at release).
    - **TRAP FIXED:** the clip_meta parser std::stof'd every value — a string value
      (castFamily=bolt) threw out of loadModel and KILLED character creation ("invalid stof
      argument"). Now per-key try/catch + explicit castFamily/castRole skip; and
      reloadAnimations now applies clip_meta too (hot reload used to silently drop
      hitFrameFraction/warp tuning).
    - **Remaining ideas:** keybind/player-input casting, cast-cancel on damage, upper-body-only
      casts while moving (needs bone masking), NPC behavior-tree cast action.
- **Melee animation families (2026-06-10): clips + mapping DONE, engine wiring NOT started.**
  Same pipeline as casts. 5 authored clips in humanoid.anim (melee_stab_1h, melee_chop_2h,
  melee_sweep_2h, melee_thrust_spear, melee_parry — all lint-PASS + verified in-engine) +
  REUSED Mixamo mocap tagged via clip_meta (boxing/elbow_punch=unarmed,
  attack/melee_attack_horizontal/melee_attack_down=slash_1h, body_block=block) — mocap has
  real weight transfer, always prefer reuse over DSL for big body moves. Weapon→family
  mapping: `resources/rpg_items/anim/melee_anim_families.json` (anim/ subdir dodges
  RpgItemRegistry's *.json glob), rules on weapon.damageType + properties: Reach→spear,
  TwoHanded/Heavy→two_handed, Piercing→stab_1h, default→slash_1h; overrides spear→spear,
  quarterstaff→two_handed; no weapon→unarmed. clip_meta keys: meleeFamily/meleeRole
  (primary/secondary/quick/block) + hitFrameFraction.
  - **Authoring lessons:** distribute torso twist across ALL THREE spine bones
    (Spine+Spine1+Spine2) — dumping it on Spine1 alone trips the velocity envelope and reads
    twitchy (real mocap Spine1 peaks ~117 deg/s while ARMS hit 650–1085). Spine axes
    (measured): +X bow forward, −Y right-handed windup, +Y follow-through. Melee calibration
    envelope now includes melee_attack_h/down + elbow_punch.
  - **Melee wiring (2026-06-11): DONE + verified live.** Held weapon now drives attacks:
    `Core::MeleeAnimMapper` (loads rpg_items/anim/melee_anim_families.json) resolves a
    family per held ItemDefinition via chain: explicit `weaponFamily` field → RpgItemRegistry
    entry with same id (property/damageType rules) → ToolType heuristic (Sword/Axe/… →
    slash_1h) → unarmed. `AnimatedVoxelCharacter::setAttackCombo(clips)` + the Attack
    transition cycles `m_attackCombo`; the Attack state now uses the CURRENT clip's
    hitFrameFraction (clip_meta) for the onHitFrame callback instead of the character-level
    default. Application::updateHeldItem sets the combo on every hand change (+ boot init via
    m_heldComboInit). Test hook: POST /api/player/attack ("player_attack" in
    dispatchItemAPICommand) — simulates left-click, returns the active combo. Verified:
    iron_sword → melee_attack_horizontal → melee_attack_down (cycling); empty hand →
    boxing → elbow_punch.
  - **Combat Phase A — souls-style controls + chain mechanics (2026-06-12): DONE + verified
    live, zero new clips.** The plan: A=mechanics with existing clips, B=authored sword_1h
    flagship moveset (chain-pose continuity!), C=grips+speed classes (sword_2h/dagger/
    Versatile), D=spear/mace+weight polish, E=souls systems (stamina/roll/lock-on/stagger).
    - **Data:** melee_anim_families.json families now carry attacks (= LIGHT CHAIN, ordered),
      heavy, block, blockHold, speedClass; new speedClasses table {fast 1.15/0.45,
      standard 1.0/0.35, heavy 0.85/0.30} = {rate, chainWindow}.
      `MeleeAnimMapper::resolveMovesetDef(item)` → MeleeMovesetDef.
    - **FSM (AnimatedVoxelCharacter):** `setMoveset`, `lightAttack()` (buffers mid-swing →
      Attack state consumes the buffer at the chain window tail and plays the next link;
      ending without input resets the chain), `heavyAttack()` (committed one-shot, no
      chaining v1), `setBlocking(held)` → new Block state (guard clip frozen at
      blockHoldFrac while held, release → Idle). Attacks play at moveset rate (animTime
      tick × currentAttackRate, duration checks scaled — same pattern as Cast).
    - **Controls (ControlScheme.h):** LMB = light, Shift+LMB = heavy, guard = RMB in FPS
      scheme but LEFT_ALT in Tank scheme (RMB is the orbit hold there). Edge guards in
      GameplayCameraController (attackHeld_/heavyHeld_).
    - **Test hooks:** POST /api/player/attack {"type":"light"|"heavy"},
      /api/player/block {"held":bool}. Verified: buffered chain attack→melee_attack_horizontal,
      chain reset after idle, heavy=melee_chop_2h, block frozen at progress 0.5 → Idle.
    - **Phase B — sword_1h flagship moveset (2026-06-12): DONE + verified live.** 5 authored
      clips (all lint-PASS): sword1h_guard (block stance, blockHold 1.0 = freeze at full
      guard), sword1h_light1/2/3 (slash-across → backhand → overhead chop), sword1h_heavy
      (overhead coil with a held "tell" beat → committed chop, hit 0.57). **Chain-continuity
      pattern that works with the DSL: every link starts AND ends at the shared sword_guard
      hub pose; strikes land by ~40%, the 60-100% recovery tail is what a buffered chain
      input cancels; the 0.2s crossfade smooths hub re-entry.** slash_1h family now uses
      these (melee_attack_h/down/attack freed for other movesets). Verified: 3 rapid presses
      chain light1→light2→light3; slash impact frame + heavy coil storyboarded with the held
      sword visible.
    - **HYBRID CLIPS — the anti-stiffness technique (user-driven; THE default for melee):**
      pure pose-DSL hips rotation/dip moved the body as one rigid block (legs FK'd at idle —
      user: "if the feet move the knees dont"). Fix: `build_clip(..., legs_from=(srcClip,
      t0, t1))` samples the LOWER BODY (Hips incl. position + both full legs,
      LOWER_BODY_BONES in pose_dsl.py) from a mocap clip segment time-mapped onto the
      authored clip — real footwork/weight transfer under authored arms. Sword clips use
      melee_attack_horizontal (lights 1-2, different phases), melee_attack_down (light3 +
      heavy), body_block (guard stance legs). Pose Hips/HipsOffset deltas are ignored in
      hybrid mode. Also added: `HipsOffset` pose key (root translation deltas) for
      non-hybrid clips.
    - **Hit-frame damage (2026-06-12): DONE + verified live.** The player's onHitFrame
      callback (wired in Application::createAnimatedCharacter — it had been a dangling hook
      since CombatSystem was written) calls CombatSystem::performAttack with damage/reach
      from the held ItemDefinition (unarmed fists: 2 dmg / 1.6 reach), heavy ×1.6
      (AnimatedVoxelCharacter::isCurrentAttackHeavy), forward = visual front (+Z yaw
      convention), reach = weapon stat + 0.5 arm. Emits "player_hit" game events. Verified
      vs a dummy NPC: sword light 8, heavy 12.8; fists 2 and ONLY in close range (weapon
      reach is a real mechanic — the dummy at 2.24 units was sword-reachable but not
      fist-reachable).
    - **NEXT — Phase C/D/E:** sword_2h + dagger + Versatile grip variants (Phase C — the
      sword poses parameterize/mirror/retime, hybrid legs_from for footwork), spear/mace
      movesets + weight polish (D), souls systems: stamina/roll/lock-on/stagger + hit
      reactions (E). Also open: user's sword-feel nitpicks (unspecified, theirs to list),
      NPC movesets, thrust input, block actually mitigating damage (Block state exists but
      incoming damage ignores it).
    - **Combat Phase E — dodge/roll + real-time enemy AI (2026-06-16): DONE + verified live,
      committed.** The big souls slice. Three parts:
      1. **Directional dodge w/ i-frames** (`AnimatedVoxelCharacter` `Dodge` state +
         `dodge(dirXZ)`/`dodgeFromInput()`): a scripted ease-out kinematic lunge (~3.2 u /
         0.8 s) through the normal collision/gravity integrator, movement-relative (neutral =
         backstep), faces the dodge dir so the forward-roll clip reads for all 4 dirs. I-frame
         sub-window via `isDodgeInvulnerable()`; foot-IK suppressed mid-roll; clip fit to the
         window via `currentDodgeRate()`. `R` key (both ControlSchemes, edge-guarded in
         GameplayCameraController) + `POST /api/player/dodge {direction}`.
      2. **i-frame skip hook**: `CombatSystem::setInvulnerabilityQuery(fn(Entity*))` — attack
         resolution skips a target reporting `isDodgeInvulnerable()` (covers player AND NPCs).
         Unit-tested (`CombatSystemTest`).
      3. **Real-time enemy AI** (`Scene::CombatBehavior : NPCBehavior`, NOT the turn-based
         `CombatAISystem`): drives the NPC's character via **setControlInput** (so the full
         melee FSM ticks — `setMoveVelocity` would bypass `updateStateMachine`), acquires the
         nearest live non-self fighter (`getEntitiesByType("animated")`+`"npc"`), approaches/
         faces/circle-strafes/attacks (real swing mocap)/backs off, AND **dodges** incoming
         swings (rolls when the target is mid-Attack within reach; `evadeChance`/cooldown gated
         so fights resolve). NPC swings deal damage via the NPC's `onHitFrame`→`CombatSystem`
         (mirrors the player wiring). `NPCBehaviorType::Combat`, behavior string `"combat"`/
         `"aggressive"` in spawn_npc; `CombatSystem` threaded through `NPCContext` (NPCManager→
         NPCEntity). **Verified live: enemy hunts+kills the player (→respawn), player rolls
         through attacks untouched (0 hits in 8 s of rolling), and TWO combat NPCs duel each
         other — trading hits and dodging.**
      - **Player-health bridge:** `CombatSystem::setOnDamage` routes damage landing on the
        player Entity into `Application::playerHealth` (the HUD/RespawnSystem health), since the
        player has TWO health stores (Entity `HealthComponent` vs HUD). **Single-source
        unification of the two is a follow-up.**
      - **Roll-anim import:** "Stand To Roll"/"Run To Dive" FBX → `roll_forward`/`dive_forward`
        in humanoid.anim (see [[anim-fbx-import-pipeline]] memory; needs FBX2glTF on PATH +
        `tools/bin/import_rolls.py`; fixed `anim_editor.py` parser to skip `RootMotion` lines).
    - **Combat follow-ups (2026-06-16, all DONE + verified live + committed, after the
      Phase E push):**
      - **Hit-contact/aiming:** melee hits originate at the swinging hand via
        `AnimatedVoxelCharacter::getAttackOrigin()` (most-forward forearm/hand segment box),
        not a chest cone — punches connect on actual contact. Player reach ~1.0 unarmed /
        weapon-scaled; combat NPCs engage closer (attackRange 1.5) with a forgiving hand reach
        (2.2) so swings still land amid dodge-drift.
      - **Death:** `Death` state — `die(backward)` plays death_front/back once then freezes on
        the ground (terminal, no loop). A killing blow routes through `CombatSystem::onDamage`
        → `target->die()`; player death plays then RespawnSystem revives + `reviveToIdle()`s.
      - **Unconscious/KO:** `KnockedOut`→`GetUp` states — `knockOut(seconds)` lies in `ko_lay`
        then rises (long `get_up` clip rate-scaled to ~3 s). Test hook `POST /api/player/knockout`.
      - **Hit reactions (was Phase 4):** `HitReact` state on taking damage (light flinch /
        heavy stagger, re-stun-immunity); clips hit_head/stomach/rib.
      - **Weapons + attack types:** `CombatBehavior` resolves its moveset via `MeleeAnimMapper`
        (same as the player's held weapon); `spawn_npc` accepts `"weapon":"<items.json id>"`
        (iron_sword→slash_1h). Unarmed combo gained a **kick** (boxing→elbow_punch→kick).
      - **Enemy AI tuning:** run-approach + no post-swing back-off + hold-at-range = reliable
        trades (was 0 hits); evadeChance 0.45.
      - New clips imported (FBX from the user via `tools/bin/import_rolls.py`): roll_forward,
        dive_forward, hit_head/stomach/rib, dodge_right, death_front/back, ko_lay, get_up, kick.
      - **KNOWN GAPS / next polish:** roll_forward reused for back/left/right (looks off
        sideways — needs directional roll clips, `dodge_right` is imported-but-unwired); no
        stamina; no lock-on; **two player-health stores** (Entity HealthComponent vs
        `Application::playerHealth`) still not unified — combat damages both via a bridge;
        combat NPCs still **drift** across the arena via dodge-rolls; fights are slowish;
        the `get_animation_state` `progress` reads 0.0 for end-frozen Death (cosmetic); a
        bigger/bounded test arena is needed (small DebrisPushTest platform → fall-offs; use a
        generated **Flat** world for combat testing).
- **Turn-based combat system — BG3-style (2026-06-17): S1–S5 DONE + committed, a full fight
  is playable & verified live. Branch `feature/turn-based-combat` (NOT pushed). Design +
  per-subsystem status: `docs/TurnBasedCombat.md`.** Goal: support BOTH real-time (the souls
  slice) AND turn-based, mode locked **per-game** via `game.json combat.mode`
  ("turn_based"|"real_time", default real_time). Systems-first build; the headless D&D
  mechanics (`InitiativeTracker`/`ActionEconomy`/`AttackResolver`/`ConditionSystem`/…) already
  existed and were the foundation. Subsystems:
  - **S1 `Core::CombatDirector`** (`ee71aa7`) — single source of truth: mode + in-combat +
    whose-turn + sides + encounter lifecycle. Owns the `InitiativeTracker`; the HUD + AI read it
    through the director (replaced the loose `m_rpgInitiative`). Headless, 10 unit tests.
  - **S2 damage unification** (`e1d36f5`) — `CombatSystem::applyDamage(target,id,amount,src,type,
    knockback,hitBone)` is now the ONE place health is mutated + events/death dispatched;
    `performAttack` + the scripted `damage_entity` route through it. **Fixed the dual
    player-health stores:** `RagdollCharacter::setHealthComponent(external)` lets the player
    character SHARE `Application::playerHealth` (bound in the `createAnimatedCharacter` player
    factory); the combat onDamage bridge no longer double-decrements. +7 tests.
  - **S3 `Core::TurnActor` + `ITurnActorBody`** (`f0e9135`) — headless turn-execution bridge:
    translates move/attack intents into body commands gated by `ActionBudget`, owns the single
    **feet↔world-unit constant `0.3048`** (world units ≈ metres; 30 ft ≈ 9.1 u, 5 ft ≈ 1.52 u)
    and the turn-advance-vs-animation handshake (busy until the swing starts AND finishes, with a
    timeout). 14 tests.
  - **S4 enemy turn AI** (`2625a0f`) — `CombatAISystem` reworked from a one-shot instant action
    into a per-turn phase machine (Thinking→Moving→Attacking→Done) that drives the enemy through
    `TurnActor` + the **`Scene::CharacterTurnBody`** adapter (AnimatedVoxelCharacter→ITurnActorBody)
    over multiple frames: real walk/attack animation, budget-gated, **D&D d20-vs-AC** to-hit,
    damage via the S2 funnel. Gated to turn-based mode via the director. Verified live.
  - **S5 player tactical control** (`1725420`) — `Core::PlayerTurnController` (player-side mirror
    of the AI): binds a TurnActor to the player on their turn; move/attack/end-turn intents;
    attacks resolve d20-vs-AC via the funnel. Action bar (Action/Bonus/Move/**End Turn**) in
    `renderCombatHUD`; real-time WASD/LMB suppressed during the player turn (camera still follows).
    Intents are HTTP-driven (`combat/player_move|player_attack|end_turn`). 6 tests. Verified live.
  - **TESTING RECIPE (live turn-based):** launch directly (NOT MCP launch_engine — it deadlocks)
    with a project that has ground (`DebrisPushTest`); `POST /api/rpg/combat/set_mode {mode:
    turn_based}`; spawn an enemy with **`spawn_npc`** (NPCEntity, own health — `spawn_entity`
    "animated" HIJACKS `animatedCharacter` via the player-factory AND shares playerHealth, so
    use it only for the player); **NB the NPC's registry id is `npc_<name>` not `<name>`** (the
    initiative HP bar reads `0/1` if you use the wrong id); `combat/start` with `participants
    [{entity_id,player_side,initiative_bonus,speed}]`; `combat/set_initiative` to force order;
    drive the player turn via `combat/player_attack {target_id}` etc.; the enemy turn runs
    automatically (think delay 0.6 s). Combat HTTP lives under the **rpg handler** →
    `POST /api/rpg/combat/<action>`.
  - **S6 targeting + hit-chance + click picking** (`d900488`) — `AttackResolver::hitChance`
    (pure), PlayerTurnController targeting queries (`hitChanceVs`/`targetAC`/`distanceTo`/
    `inReachOf`/selectedTarget), `Application::resolveCombatPick(ray)` (enemy-AABB → attack /
    ground-plane → move) shared by the live LMB cursor ray (`tryCombatClick`) AND the HTTP twin
    `combat/player_pick`; `combat/targeting_info`/`select_target`; action-bar hit-chance readout.
  - **Player spellcasting** (`0a0a28d`) — `PlayerTurnController::castSpell` spends the action,
    resolves AttackRoll / SavingThrow / AutoHit / heal through the funnel at the cast RELEASE
    frame, drives the cast anim + VFX via `Application::playCastVisual` (factored from the
    real-time `cast_spell`). `combat/player_cast`. Spell registry preloaded so the lookup works.
    Spell attack bonus / save DC are stopgaps like pseudo-AC.
  - **AoE spells** — `SpellDefinition` gains `AreaShape`(None/Sphere/Cube/Cone/Line)+`areaSizeFeet`
    (Sphere exact; others bounded); fireball = Sphere 20ft. `castSpell` rolls base dmg once, applies
    full/half/0 per enemy in radius (5e fireball), `aoeTargetsAt`/`combat/aoe_preview`.
  - **S7 combat camera** (`3c0db05`) — `Application::updateCombatCamera` frames the ACTIVE
    combatant (auto-pans on turn change), pulls back to a tactical distance on combat entry,
    orbit(RMB)+zoom via the third_person `CameraRig`; no movement input fed. Replaces the
    cameraCtl path for the whole turn-based encounter.
  - **KNOWN FOLLOW-UPS:** (a) `createAnimatedCharacter` is the PLAYER factory — it binds the
    shared `playerHealth` AND wires a "player" onHitFrame to EVERY animated char it makes; the
    debug `spawnTestAINPC` reuse reverts the health, but non-player animated characters generally
    shouldn't inherit either (real enemies = NPCEntity, which is fine). (b) `CombatBehavior`'s
    real-time onHitFrame is not mode-gated (only the player's is) — fine while CombatBehavior
    isn't ticked in turn-based, gate it if they coexist. (c) NEXT = **S8** HUD polish (portraits,
    dice/damage floaters, ground movement-range ring + path spline); reactions/OAs (S9),
    conditions UI (S10), encounter authoring (S11), voxel-native depth (S12). Open: ground-point
    AoE targeting (vs centring on a target entity); Cone/Cube/Line are radius-approximated.
  - **Pseudo-AC stopgap:** generic entities have no CharacterSheet, so both sides currently
    derive AC = `8 + floor(HP%·6)`. Replace with real sheets/monster stats later.
- **Items system P1 (2026-06-11): DONE + verified live end-to-end.** "Items" = holdable
  things (weapons, torches, cups) with a three-state lifecycle: WORLD PROP ⇄ INVENTORY ⇄ HELD.
  - **Data:** `ItemDefinition` gains `holdable` + `held{gripBone, gripOffset, gripEulerDeg,
    scale, light{color,intensity,radius}}` (items.json-authored grip — tune by edit+restart).
    Item models: **the fine-voxel item class SHIPPED 2026-08-06**
    ([`docs/FineVoxelItems.md`](FineVoxelItems.md)) — `# grid: 81` + `V x y z Mat [tint=]`
    templates (1 cell ≈ 1.23 cm, 3× finer than microcube/axis; kinematic-only, loader
    greedy-merges cells → arbitrary-scale boxes, culler lattice = per-object GCD). The
    old "finer class is only a template-format extension" note came TRUE. 18-asset library
    via `tools/gen_items.py` (+ grip manifest → items.json); CC0 MagicaVoxel packs via
    `vox_import.py --scale fine`. Legacy microcube items (`sword_fine.voxel`) still load;
    iron_sword/iron_axe now point at the fine models. ⚠️ steel tints near-white (tint ×
    dark Metal albedo); ⚠️ fine templates REFUSED by static bake — spawn via `spawn_item`.
  - **World props:** `Core::ItemPropManager` — spawn from item def via kinematic voxel group
    (NEVER chunk-baked), registered as category="item" PlacedObject (metadata.itemId) with a
    synthetic "pickup" interaction point; `PlacedObjectManager::registerItemProp` +
    remove() skips clearRegion for items + recompute rebuilds pickup points; props rebuild
    after DB load via `rebuildFromPlacedObjects()` (called in the load path).
  - **Pickup:** `PickupInteractionHandler` (priority 30 > door 20 > seat 10), [E] → inventory
    + `item_picked_up` event. **Held:** `Application::updateHeldItem()` polls the selected
    hotbar slot per frame (= hotbar auto-equip); held visual is a kinematic group following an
    invisible grip-bone attachment (`getAttachmentTransform`); held `light` follows the hand
    (torch verified). Drop (`drop_item`) spawns the prop ahead of the visual front (+Z conv).
  - **APIs:** `/api/items/spawn|drop`, `/api/interact` (simulates [E] — NOTE an older
    "interact" command already existed in the chain and wins; same effect), MCP `spawn_item`/
    `drop_item`. `AnimatedVoxelCharacter::resolveBoneId` aliases bone names
    ("right_hand"→"mixamorig:RightHand") — the old equip_item attachment had silently failed.
  - **TRAPS:** (1) Application::processAPICommands else-if chain is AT MSVC's C1061 nesting
    limit — new commands MUST go in dispatchXxxAPICommand helpers (dispatchItemAPICommand
    added). (2) Interaction detection uses the PLAYER position only when control target is
    AnimatedCharacter; otherwise the FREE CAMERA position — when testing interactions via API,
    move the PLAYER next to the point (radius 2.0), not the camera. (3) set_camera needs
    mode:"free" to reposition the free camera.
  - **Items P2 — declarative item effects (2026-06-11): DONE + verified live.**
    `ItemDefinition::effects[]` (ItemEffectDef): per-effect template-local `anchor`,
    `vfx{color,rate,count,size,speed,upBias,gravity,lifetime,intensity,posJitter}` (periodic
    `VfxSystem::spawnBurst` — the waterfall-mist pattern), `light{}`, and `when{state:
    any|held|prop, nearby{type,name,radius}}`. **Effects live on the ITEM, not the held
    state** — a dropped torch keeps burning. `Core::ItemEffectSystem` ticks instances
    (held_player + every prop) with transform providers (KinematicVoxelManager::getTransform),
    4 Hz condition checks, light callbacks injected by Application (LightManager), nearby
    query via EntityRegistry::getEntitiesByType + distance + id-substring filter. Legacy
    `held.light` auto-migrates to an always-on effect in ItemDefinition::fromJson (single
    runtime path; updateHeldItem's own light code removed). Demos in items.json: torch
    "flame" (always), iron_sword "foe_sense" (blue aura + light when any npc within 8 —
    verified toggling ON/OFF by moving an NPC). Condition vocabulary designed to extend
    (time-of-day, health, faction once NPCs carry factions).
  - **NEXT (items P3+):** use verbs (held weapon → melee-family attack — converges with melee
    wiring; consumables), survival-mode drop consume semantics (creative never decrements),
    torch grip flip DONE 2026-09-26 (gripEulerDeg [180,0,0] + mirrored gripOffset, pinned by
    NpcHeldItemsTest), prop lay-flat orientation, NPC held items DONE 2026-09-26
    (Core::NpcHeldItems, editor + shell), containers/loot, equipment-screen integration for the D&D layer.
- **Open items:** `open_project` / heavy commands time out the 5s game-loop budget (one-time
  heavy load, cosmetic); no world DB versioning.

---

## User working preferences

- **Single source of truth** for state; **incremental** architecture simplification.
  **Avoid big rewrites and over-abstraction** — when investigation shows a refactor isn't
  warranted, say so and stop.
- **Measure before optimizing**; reproduce + instrument rather than guessing.
- **Performance is a first-class design constraint** (goal: rich worlds + 100s of characters
  on screen). Weigh perf impact on every design decision; keep a frame budget in mind and use
  the per-pass profiling endpoints as standing instrumentation. (Also: Debug-build numbers are
  NOT representative of shipped perf — confirm config before treating a slowdown as real.)
- **Verify before destructive "repair":** impossible-looking output usually means the
  harness/tooling is wrong (e.g. a stale binary / hung MCP), not the source — confirm with
  `git diff HEAD` / a grep before "fixing" working code.
- **Editor UI:** action buttons (Reset/Delete/…) always visible regardless of state;
  per-object properties on the object's panel; global action settings on their own panel.
- Wants thorough design/planning discussion before building large features.
- **Detailed by default — in the ENGINE (2026-07-05):** procedural generators must produce
  sub/micro surface detail as their DEFAULT output, never behind an opt-in flag or "hero" tier.
  The user should never have to ask for detail. Exemplar: tree_forge rasterizes all thick wood
  at subcube resolution unconditionally (emit() re-compresses interiors to cheap cubes, so
  detail costs only the surface shell — +2.4% prims on an oak); its `round_trunk` flag was
  DELETED rather than defaulted-on. Apply the same standard to any future generator (structure
  gen, ProceduralTree, rocks/flora): coarse interior + fine surface, detail unconditional,
  perf spent where it's visible.

---

*Last meaningful update: **turn-based combat S1–S7 + spellcasting + AoE (2026-06-17)** — see the
"Turn-based combat system" workstream above + `docs/TurnBasedCombat.md`. A BG3-shaped turn-based
fight is playable & verified live on branch `feature/turn-based-combat` (NOT pushed):
click-to-move/attack with a hit-chance readout, player spellcasting (attack/save/auto/heal +
fireball AoE with full/half-on-save), a tactical camera that auto-frames the active combatant,
and enemy AI taking real animated turns. Single source of truth = `CombatDirector`; damage
unified through `CombatSystem::applyDamage`; `TurnActor` bridges turns to the live FSM;
`CombatAISystem` (enemy) + `PlayerTurnController` (player) drive turns; combat HTTP under
`/api/rpg/combat/<action>`. ~85 turn-based unit tests green. **MERGED TO `main`.** NEXT MAJOR
TRACK = a proper **Game-HUD system** — the combat HUD we built is an editor-ImGui STOPGAP in the
wrong layer (overlaps editor panels, won't ship). **HUD DESIGN NOW RESOLVED (2026-06-17) →
`docs/HudSystem.md`:** build on **`UISystem`** (the existing retained custom-Vulkan widget tree —
NOT ImGui; already ships + themeable), **data-driven JSON authoring + code escape hatch**, **both
editor previews** (play/"Game view" over the viewport + a HUD-preview panel), **BG3/D&D look**.
**FIRM USER PRINCIPLE: ZERO ImGui in a shipped game's real UI** — menus/screens/HUD/dialogue all
move onto the custom-Vulkan `UISystem`; ImGui stays editor-only + an optional strippable debug
overlay. This commits a migration of ALL shipped UI off ImGui (`HudSystem.md` §11a):
`GameMenuRenderer` (live ImGui menu path), `GameMenus.cpp` Intro/Victory/Credits screens,
`renderCountdownHud`, host-side dialogue render, and the standalone host (minimal_game + scaffold).
Discovery: there are TWO data-driven shipping game-UI systems already (`UISystem` retained-Vulkan +
`GameMenuRenderer` ImGui). **VERTICAL SLICE DONE + VERIFIED LIVE (2026-06-17, NOT committed):** a
data-driven health bar on `UISystem` — `HudDataContext` (header-only typed providers + `bind` field +
`applyBindings`), `UIProgressBar` widget (drawRect, parsed by MenuDefinition), `Application::
setupGameHud` loads top-level `game.json "hud"` + registers player.health providers + applies bindings
per frame. **Solved the editor-preview gap:** `UISystem` now renders LAST IN THE SCENE PASS into the
offscreen image (was post-process/swapchain), so the HUD shows in the editor Viewport panel AND ships
via post-process — one pipeline, no ImGui. Verified in DebrisPushTest: bar reads "HP 100/100",
`damage_player 62` → "HP 38/100". **The whole HUD-system work (19 commits) is now MERGED to `main`
+ pushed** (was `feature/hud-system`); remaining work catalogued in `docs/HudSystem.md` ("Open Items / Remaining Work" section).
**Then re-homed the combat HUD onto `UISystem`**: round banner + turn label + action bar + hit-chance
(`combat.*` providers, `visibleWhen`-gated) + **Initiative turn-order list** via a new `UIRepeater`
widget + list binding + **End Turn** `UIButton`→`endTurn()` — all verified live in turn-based combat.
New infra: `visibleWhen`, HUD-as-array-of-panels, `UI::applyHudBindings` (RenderCoordinator applies
to all screens), `HudDataContext` = pure registry. **`renderCombatHUD` DELETED — combat HUD fully
data-driven on UISystem, verified live post-deletion (End Turn click advances round).** Added a
reusable **UI click-injection** test hook (`UISystem::injectClick` + `POST /api/ui/click {x,y}` →
`ui_click`) so agents can test interactive HUD/menu widgets without a mouse — GOTCHA:
`UIPanel::handleClick` hit-tests the panel's own rect first, so size panels to contain children.
Default modules done: health, objectives, combat set, **hotbar** (all verified live in the editor).
**UIImage arbitrary RGBA textures DONE** (`UIRenderer::loadTexture` + per-texture descriptor sets +
draw-run batching + a `mode` push-constant in ui.frag; `UIRepeater.horizontal`). **TTF fonts DONE** (`BitmapFont::initializeTTF`
bakes a TTF via stb_truetype into the R8 atlas, AA glyphs reuse mode-0, metrics normalized → no
layout shift; UISystem prefers JetBrainsMono, falls back to bitmap; `UIRenderer::setWhitePixelUV`
relocates drawRect's white texel). So UISystem now has crisp text + RGBA images + rects — the full
toolkit to replace ImGui menus. **ENGINE DEFAULT HUD DONE**: ships `resources/ui/default_hud.json`;
setupGameHud loads it when game.json has no "hud" → games get the full HUD with ZERO authoring (own
"hud" overrides). Verified live. **DIALOGUE (standard trees) MIGRATED to UISystem** (UILabel word-wrap + `dialogue.*`
providers + `hud_dialogue` panel; ImGui `renderDialogueBox` now AI-conversation-only). **MENUS MIGRATED (editor path)**: UISystem
gained widget `position` + panel `freeLayout` (absolute layout) + fullscreen bg; `UI::loadMenuInto`
converts the GameMenuRenderer schema → `menu:*` UISystem screens with button actions (transition/
quit/open-close submenu); editor `onMenuSceneLoaded` routes to it, ImGui `GameMenuRenderer->render`
removed from the editor loop. Verified via the `/api/ui/load_menu` debug hook (PHYXEL DEMO menu +
Options submenu nav). Not ported: animations/fonts/colors/{{tokens}}. **GOTCHA: multi-scene
`load_game_definition` hits the pre-existing scene-transition vulkan crash — verify menus via the
direct `/api/ui/load_menu` hook, not a scene load.** NEXT ImGui→UISystem: **SCREENS** (Intro/Victory/
Credits — standalone-shell-driven, hard to verify in editor); **standalone-host wiring** (EngineRuntime
still uses GameMenuRenderer; minimal_game DISABLED in CMake — verify via packaged run); game.json
font/theme config; bundle resources/ui+font in packages.
Combat follow-ups deferred: reactions/OAs, conditions UI, ground-point AoE targeting. Earlier: **performance program kickoff
(2026-06-15)** — see "Render perf" workstream. Shipped + verified (NOT yet committed):
character-update opts (cached
bone→parts grouping, binary-search keyframes, persistent instance-buffer map, removed
debug bone-dump) + per-character animation LOD with crowd jitter, wired into both editor and
`GameShell`; and **SSAO disabled by default** (was ~3.3 ms GPU for an unused result —
frame ~10.3→6.5 ms / fps ~100→155 Debug, visuals identical). Measured world perf: frustum
culling WORKS; gaps are no greedy meshing / no occlusion culling / no voxel LOD. NEXT levers:
occlusion culling → greedy meshing → voxel LOD; crowd rendering (VAT/instancing) parked but is
the real blocker for 100s on screen. Earlier: full water system merged to `main` (`80f9998`,
2026-06-06; CPU CA sim + per-cell render + mist/ocean/springs/channels/flood, opt-in GPU port,
default-OFF). NOTE: `main` has 9 PRE-EXISTING failing unit tests (material/atlas counts,
inventory, skeleton hinge, nav StepUp) unrelated to this work — flag for separate triage.
Debris settling/"popcorn": SOLVED 2026-10-03 (DebrisSettlingPlan.md §R). Fresh session? Skim this, then
`git log --oneline -15`.*
