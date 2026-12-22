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
  approved; adoption is not. See `docs/archive/MotionBricksIntegrationPlan.md` for the locked architecture,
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
      (`docs/archive/DebrisInteractionPlan.md` Phase 0). `particle_expand.comp` and the grid-sort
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

## Current workstreams (update me at session end - one row each, detail goes in the canonical doc)

Status as of 2026-12-14. The dated per-session ledger that used to live here (219 KB, 2026-07 to
2026-12) is preserved verbatim in [`archive/AgentContext-workstreams-2026.md`](archive/AgentContext-workstreams-2026.md).
**Keep this section short:** a workstream gets one row; its history belongs in its own doc.

| Workstream | Status | Read first |
|---|---|---|
| MatSim (Noita-style material sim) | ACTIVE - plan reassessed 2026-12 ("every voxel is a Noita cell", phases W0-W6); lab code on `feat/matsim-lab` | [`MaterialSimPlan.md`](MaterialSimPlan.md) §0c, owner decisions §9a |
| Flora (one age-aware plant generator) | Merged to `main` 2026-12 (PR #3); forge-v2 is the only flora generator; `tools/tree_forge.py` wraps `phyxel_floraforge` | [`TreeSystemPlan.md`](TreeSystemPlan.md) Progress, [`FloraAPI.md`](FloraAPI.md) for agents |
| Water core | HANDED OFF 2026-12-04; merged to `main` with the 1/8 m integration | [`WaterHandoff.md`](WaterHandoff.md), then [`WaterCore.md`](WaterCore.md) §0a |
| Performance program | Open; city benchmark ladder C-25..C-100, next steps listed | [`PerfProgram2026-09.md`](PerfProgram2026-09.md) §17 |
| 1/8 m voxel foundation | Merged (Chunk store retired in D4) | [`VoxelFoundationPlan.md`](VoxelFoundationPlan.md) |
| Structure generation v2 / settlements / CityForge | Shipped; gaps logged | [`structure-generation/README.md`](structure-generation/README.md), [`CityForgePlan.md`](CityForgePlan.md), [`StructurePipelineGaps.md`](StructurePipelineGaps.md) |
| WorldForge (world-scale siting + roads) | M0-M3 shipped | [`WorldForge.md`](WorldForge.md) |
| WorldForge v2 (planned settlements on 1/8 m) | Stage 1 merged 2026-12: hamlets + villages build in the editor from the map planner (lazy realizer); towns and up are stage 2 on local branch `stage2/worldforge-towns`. Known open: reopening a saved VILLAGE exhausts memory; packaged games use the old build path; opt-in generation gates refuse villages | [`WorldForgeV2Plan.md`](WorldForgeV2Plan.md), stage record `evidence/worldforge_v2/m3c_chains/pm_rehearsal_merge.txt` |
| Lighting / shadows | Current-state reference maintained | [`LightingPipeline.md`](LightingPipeline.md) (read §0 first), [`NearShadowCascade.md`](NearShadowCascade.md) |
| LOD / distance tiers | 8-tier inventory maintained | [`LodTierLedger.md`](LodTierLedger.md), [`ContinuousLodPlan.md`](ContinuousLodPlan.md) |
| GPU debris / destruction | Settling root-caused; gate = `tools/debris_settle_bench.py` on DebrisLab | [`DebrisSettlingPlan.md`](DebrisSettlingPlan.md) §R, [`DestructionSystemV2.md`](DestructionSystemV2.md) |
| Characters, animation, bestiary | Animation v3 runtime; creature forge + SRD bestiary shipped | [`AnimationSystemV3Plan.md`](AnimationSystemV3Plan.md), [`AnimatedCharacter.md`](AnimatedCharacter.md) |
| Glass + voxel cracks | Shipped 2026-09-24, reviewer-signed-off | [`GlassTransparency.md`](GlassTransparency.md), [`VoxelDamageVisualization.md`](VoxelDamageVisualization.md) |
| Fine-voxel items / asset library | Shipped | [`FineVoxelItems.md`](FineVoxelItems.md), [`AssetLibrary.md`](AssetLibrary.md) |
| Repo cleanup | 2026-12-14: tiers 1-2 (dead scripts/evidence/docs) done; open: Goose removal, texture + .anim dedupe, history rewrite (owner decision) | this table's archive note |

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
`GameMenuRenderer` (live ImGui menu path) and host-side dialogue render. (DONE 2026-12-20: the
`GameMenus.cpp` ImGui screens and `renderCountdownHud` are deleted; the editor game view, packaged
games and minimal_game draw every in-game screen on the UISystem.)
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
