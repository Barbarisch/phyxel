# docs/archive — finished plans, ledgers and superseded designs

Nothing here describes the engine as it is today. These docs stay because code comments,
commit messages and live docs cite their section numbers and decision IDs (e.g.
`UnifiedLightingPlan.md D1`, `Water.md sec. 8`). Read them for *why* something is the way it
is; read the live docs for *what* it is. Moved here 2026-12-14 (repo cleanup); no content was
changed apart from relative links.

| Doc | What it was | Current-state doc instead |
|---|---|---|
| [Water.md](Water.md) | Old CA water (WaterManager/WaterSimulation, deleted 2026-11-14) | [WaterCore.md](../WaterCore.md), [WaterHandoff.md](../WaterHandoff.md) |
| [WaterRethink.md](WaterRethink.md) | 2026-10-07 water stock-take + WP0 bench ledger | [WaterCore.md](../WaterCore.md) |
| [VoxelSystem.md](VoxelSystem.md) | Cube / 1/3 subcube / 1/9 microcube tier model (legacy names now) | [VoxelFoundationPlan.md](../VoxelFoundationPlan.md), CLAUDE.md design keys |
| [UnifiedLightingPlan.md](UnifiedLightingPlan.md) | Lighting plan, gates and D/M results (decision IDs cited in code) | [LightingPipeline.md](../LightingPipeline.md) |
| [RenderDensityPlan.md](RenderDensityPlan.md) | Fine greedy-merge / density plan, closed as ContinuousLod M4 | [ContinuousLodPlan.md](../ContinuousLodPlan.md), [RenderOptimization.md](../RenderOptimization.md) |
| [BinaryGreedyMeshingPlan.md](BinaryGreedyMeshingPlan.md) | Meshing plan (done) | [RenderOptimization.md](../RenderOptimization.md) |
| [OffThreadMeshingPlan.md](OffThreadMeshingPlan.md) | Parked; premise invalidated | — |
| [ChunkUpdateHitchPlan.md](ChunkUpdateHitchPlan.md) | Chunk-update hitch investigation (done) | — |
| [DebrisInteractionPlan.md](DebrisInteractionPlan.md) | Debris plan, COMPLETE 2026-10-07 | [DebrisSettlingPlan.md](../DebrisSettlingPlan.md), [DynamicVoxelPhysics.md](../DynamicVoxelPhysics.md) |
| [PhysicsRestOverhaul.md](PhysicsRestOverhaul.md) | CPU rest overhaul; GPU claims corrected later | [DebrisSettlingPlan.md](../DebrisSettlingPlan.md) |
| [VoxFoundMerge.md](VoxFoundMerge.md) | Record of the 1/8 m foundation merge | [VoxelFoundationPlan.md](../VoxelFoundationPlan.md) |
| [CharacterAnimationV2.md](CharacterAnimationV2.md) | Animation v2 plan | [AnimationSystemV3Plan.md](../AnimationSystemV3Plan.md) |
| [LessonsLearned_ProceduralAnimation.md](LessonsLearned_ProceduralAnimation.md) | Why procedural animation lost | [AnimationSystemV3Plan.md](../AnimationSystemV3Plan.md) |
| [HumanoidAnimationMigration.md](HumanoidAnimationMigration.md) | humanoid.anim clip-replacement ledger | [AnimationSystemV3Plan.md](../AnimationSystemV3Plan.md) |
| [MotionBricksIntegrationPlan.md](MotionBricksIntegrationPlan.md) | MotionBricks runtime plan (runtime rejected 2026-10-01) | [MotionBricks.md](../MotionBricks.md) |
| [StoryEngineDesign.md](StoryEngineDesign.md) | Story engine design (fully implemented) | code: `engine/*/story/` |
| [TreeForgeDesign.md](TreeForgeDesign.md), [ProceduralTreeExpansionPlan.md](ProceduralTreeExpansionPlan.md) | Tree generator plans (done) | `tools/tree_forge.py` |
| [EngineArchitectureAudit.md](EngineArchitectureAudit.md), [EngineRobustnessAudit.md](EngineRobustnessAudit.md) | 2026-07 point-in-time audits | — |
| [WorldLookBacklog.md](WorldLookBacklog.md) | Far-LOD / creek / flora backlog | [WorldRenderV2Plan.md](../WorldRenderV2Plan.md) |
| [NoitaGapAnalysis.md](NoitaGapAnalysis.md), [MatterRepresentationReview.md](MatterRepresentationReview.md) | Research notes feeding MatSim | [MaterialSimPlan.md](../MaterialSimPlan.md) |
| [game-production/RavenmereGapLedger.md](game-production/RavenmereGapLedger.md), [game-production/RavenmereTodo.md](game-production/RavenmereTodo.md) | Gap ledger + todo for the Ravenmere test game | [game-production/README.md](../game-production/README.md) |
| [structure-generation/StructureGenerationPlacers.md](structure-generation/StructureGenerationPlacers.md) | Placer catalogue at v2 bring-up | [structure-generation/README.md](../structure-generation/README.md), [ValidationLedger.md](../structure-generation/ValidationLedger.md) |
| [structure-generation/WalkabilityGateAndPlaytestLoop.md](structure-generation/WalkabilityGateAndPlaytestLoop.md), [FinishDetailPlan.md](structure-generation/FinishDetailPlan.md), [ChimneyForgePlan.md](structure-generation/ChimneyForgePlan.md), [ItemPlacementPlan.md](structure-generation/ItemPlacementPlan.md), [TerrainAwareSettlement.md](structure-generation/TerrainAwareSettlement.md), [ClaimsLedger.md](structure-generation/ClaimsLedger.md) | Finished structure-gen plans and their claim ledger | [structure-generation/README.md](../structure-generation/README.md) |
