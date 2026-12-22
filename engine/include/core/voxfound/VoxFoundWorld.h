#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
// docs/VoxelFoundationPlan.md step 7 D3-core -- the switched world (the 1/8 m region: boot, build,
// switch, stream, save / load, edits, undo, LOD, grass, water spans, structures, the bodies) in phyxel_core.
// Moved verbatim from the editor's Application (members and methods keep their names); the host subsystems are
// same-named pointers the host binds. Hosted by the editor (Application) and, next, by GameShell.
#include <functional>
#include <future>
#include "core/voxfound/WorldReads.h"
#include "core/voxfound/SiteSnapshot.h"
#include "core/voxfound/EmissiveLights.h"
#include <array>
#include <chrono>
#include "core/Types.h"
#include "vulkan/VulkanDevice.h"
#include "vulkan/RenderPipeline.h"
#include "graphics/RenderCoordinator.h"
#include "graphics/VoxelLightOccupancy.h"
#include "graphics/RaycastVisualizer.h"
#include "graphics/Camera.h"
#include "graphics/CameraManager.h"
#include "core/GameplayCameraController.h"
#include "scene/VoxelInteractionSystem.h"
#include "physics/PhysicsWorld.h"
#include "utils/Timer.h"
#include "utils/PerformanceProfiler.h"
#include "utils/PerformanceMonitor.h"
#include "utils/Frustum.h"
#include "ui/ImGuiRenderer.h"
#include "ui/WindowManager.h"
#include "input/InputManager.h"
#include "core/ChunkManager.h"
#include "core/voxfound/FloraGrowth.h"
#include "core/voxfound/FloraRecords.h"
#include "core/WorldRecipe.h"
#include "core/FaunaSpawner.h"
#include "core/ResidentSpawner.h"
#include "core/ObjectTemplateManager.h"
#include "core/RuntimeEntityStore.h"
#include "core/AudioSystem.h"
#include "core/SoundRegistry.h"
#include "core/AmbienceDirector.h"
#include "core/ChopManager.h"
#include "scripting/ScriptingSystem.h"
#include "ai/AIEnhancer.h"
#include "ai/AIConversationService.h"
#include "core/EntityRegistry.h"
#include "core/APICommandQueue.h"
#include "core/CommandRegistry.h"
#include "core/EngineAPIServer.h"
#include "core/JobSystem.h"
#include "core/MainThreadJobs.h"
#include "core/Inventory.h"
#include "core/HealthComponent.h"
#include "core/RespawnSystem.h"
#include "core/MusicPlaylist.h"
#include "core/PlayerProfile.h"
#include "core/ObjectiveTracker.h"
#include "core/GameEventLog.h"
#include "core/TriggerSystem.h"
#include "core/SnapshotManager.h"
#include "core/PlacedObjectManager.h"
#include "core/CombatSystem.h"
#include "core/Party.h"
#include "core/InitiativeTracker.h"
#include "core/CombatDirector.h"
#include "core/CombatAISystem.h"
#include "core/PlayerTurnController.h"
#include "core/WorldClock.h"
#include "core/CampaignJournal.h"
#include "core/NPCManager.h"
#include "scene/IWorldEditor.h"
#include "core/InteractionManager.h"
#include "core/InteractionProfileManager.h"
#include "core/InteractionHandler.h"
#include "core/interactions/SeatInteractionHandler.h"
#include "core/interactions/DoorInteractionHandler.h"
#include "core/interactions/NPCInteractionHandler.h"
#include "core/interactions/PickupInteractionHandler.h"
#include "core/KinematicVoxelManager.h"
#include "core/KinematicAnimator.h"
#include "core/DoorManager.h"
#include "core/DynamicFurnitureManager.h"
#include "core/CoherentFragmentManager.h"
#include "core/ItemPropManager.h"
#include "core/ItemEffectSystem.h"
#include "core/NpcHeldItems.h"
#include "core/LocationRegistry.h"
#include "ui/DialogueSystem.h"
#include "ui/SpeechBubbleManager.h"
#include "ui/HudDataContext.h"
#include "story/StoryEngine.h"
#include "story/RuleBasedCharacterAgent.h"
#include "core/EngineConfig.h"
#include "core/EngineRuntime.h"
#include "core/SceneManager.h"
#include "core/GpuParticlePhysics.h"
#include "core/DebrisRuntime.h"
// (merge: core/WaterManager.h went with the old CA water, deleted on main W4.3b)
#include "core/water/WaterCoreManager.h"
#include "core/matsim/MatSimLab.h"
#include "core/voxfound/WorldFluid.h"
#include "core/voxfound/FaceBuilderGpu.h"
#include "core/voxfound/LodBuilderGpu.h"
#include "core/voxfound/Preview.h"
#include "core/voxfound/RegionEdit.h"
#include "core/voxfound/EditHistory.h"
#include "physics/VoxelOccupancyGrid.h"
#include "core/MicroCanvas.h"
#include <set>
#include "core/WorldGenerator.h"
#include "core/voxfound/BodyDraw.h"
#include "core/voxfound/BodySim.h"
#include "core/voxfound/BodySimGpu.h"
#include "core/voxfound/BodyRest.h"
#include "core/voxfound/FractureLab.h"
#include "core/water/WadeDrag.h"
#include "core/water/ShoreBand.h"
#include "scene/NPCEntity.h"
#include "scene/Entity.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/CharacterTurnBody.h"
#include <map>
#include <unordered_map>
#include <mutex>
#include <memory>
#include <string>
#include <vector>
#include <array>
#include <chrono>
#include <thread>
#include <atomic>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace Phyxel {

class VoxFoundWorld {
public:
    // ---- the host (bound by the hosting app every frame; null = absent)
    Core::EngineRuntime* runtime = nullptr;
    Vulkan::VulkanDevice* vulkanDevice = nullptr;
    Graphics::Camera* camera = nullptr;
    ChunkManager* chunkManager = nullptr;
    PerformanceProfiler* profiler = nullptr;   // merge miss 7: tick's sub-steps are scoped (null = not timed)
    Physics::PhysicsWorld* physicsWorld = nullptr;
    Graphics::RenderCoordinator* renderCoordinator = nullptr;
    VoxelInteractionSystem* voxelInteractionSystem = nullptr;
    Core::PlacedObjectManager* placedObjectManager = nullptr;
    Core::NPCManager* npcManager = nullptr;
    Core::ItemPropManager* itemPropManager = nullptr;
    std::function<void(int, int, int, bool)> applyWaterSpanEdit;   // the host's water-span edit hook (may be empty)
    std::function<void()> processAPICommands;                     // the host's API pump (long jobs keep it alive)
    /// docs/TreeSystemPlan.md §3.4 (phase 4, solid-only deferral): the host's characters as world-metre boxes (min, max)
    /// -- the union of each animated character's bone AABBs. Empty function = no characters known.
    std::function<std::vector<std::pair<glm::vec3, glm::vec3>>()> characterBoxes;
    void tick(float dt);                                          // D3-core: per frame (every host)
    bool preInit(const std::string& gameJsonPath);                 // D3-core: before EngineRuntime::initialize
    // D3-core part 3: the special editors (asset / anim / interaction) on the switched world
    nlohmann::json buildEditorStage();
    // D3-scenes: multi-scene games
    bool voxFoundMultiScene = false;
    nlohmann::json defaultBootConfig(const nlohmann::json& worldOrNull) const;   // the single-scene default rule
    void sceneSave();                              // the region's edits into the attached DB, then off + cleared
    void sceneLoad(const nlohmann::json& world);   // the arriving scene's region (the default rule, boot now)
    nlohmann::json voxFoundSceneLog = nlohmann::json::array();   // an editable region over chunk (0,0,0): Flat, no flora, switched on
    /// the cells in [loVox, hiVox) (1/8 m voxels) as a `# grid: 8` template (z runs as B lines), rebased to 0
    nlohmann::json saveGrid8Template(const std::string& outPath, glm::ivec3 loVox, glm::ivec3 hiVox,
                                     const std::string& name);

    WorldEditHit voxFoundPick(const glm::vec3& origin, const glm::vec3& dir, float maxMetres) const;
    /// How the LIVE switched world draws a material (feedback 2026-12-16, glass readback): its region palette slot,
    /// and from the uploaded face words the transparent bit + alpha byte the OIT pass reads, plus the mesher's clear
    /// (seen-through) mark. {"in_palette":false} when no voxel of the region has used it yet.
    nlohmann::json voxFoundMaterialRenderInfo(const std::string& name) const;
    size_t voxFoundBrush(const glm::ivec3& voxel, int size, const std::string& material);
    std::unique_ptr<Core::VoxFound::FaceBuilderGpu> voxFoundBuilder;   // F2.2 1/8 m face preview builder (lazy)
    std::unique_ptr<Core::VoxFound::LodBuilderGpu> voxFoundLodBuilder;   // F2.14e GPU level build (lazy)
    Core::VoxFound::Preview voxFoundPreview;                           // F2.2 what the renderer draws (setVoxFoundPreview)
    Core::VoxFound::RegionEdit voxFoundEdit;                           // F2.16 editable region store ({"editable":true})
    std::vector<std::string> voxFoundPalette;                          // F2.16 the region palette (edits may append)
    // docs/TreeSystemPlan.md §3.10: the palette's collides table (physics occupancy, the colliding reads), rebuilt
    // when the palette grows or is replaced
    // published lock-free (plain atomic pointers); every published table is kept alive here (at most one per palette
    // size: bounded), so a reader's pointer never dangles
    std::vector<std::shared_ptr<const std::vector<uint8_t>>> voxFoundTablesKeep;
    std::atomic<const std::vector<uint8_t>*> voxFoundCollides{nullptr};
    std::atomic<const std::vector<uint8_t>*> voxFoundTreeMatter{nullptr};
    void voxFoundFloraTablesRefresh();
    const std::vector<uint8_t>* voxFoundCollidesNow() const { return voxFoundCollides.load(std::memory_order_acquire); }
    std::vector<uint16_t> voxFoundLeafTex;                             // F2.16 sprig texture per palette material
    // F7.3: the world switch -- the region drawn AND ChunkManager's reads routed to its stores (WorldReads)
    std::unique_ptr<Core::VoxFound::WorldReads> voxFoundWorldReads;
    bool voxFoundWorldSwitchStub = false;                               // tests: hide + draw, do not route (the red)
    // F7.4: the region as the player's editor (IWorldEditor: RegionEdit::pick + the F2.16 / F3 brush edit path)
    std::unique_ptr<IWorldEditor> voxFoundWorldEditor;
    bool voxFoundEditStub = false;                                      // tests: switched, editor not set (the red)
    bool voxFoundEditVerify = false;                                    // F7.4: the player's brushes verified (edit_verify)
    nlohmann::json voxFoundLastEdit;                                    // the last brush's edit response
    // F7.3b: the switched world's light occupancy source (RenderCoordinator::setVoxFoundOccupancy) + per-chunk edit
    // revisions (bumped by every handleVoxFoundEdit for the chunks it rebuilt)
    Graphics::RenderCoordinator::VoxFoundOccupancySource voxFoundOccSource;
    std::map<std::tuple<int, int, int>, uint32_t> voxFoundOccRevision;
    /// TreeSystemPlan phase 4 budget: a re-stamp's swapped chunks' light occupancy, computed by its worker, filed under
    /// the occupancy revision the swap gave them -- the renderer takes it instead of reducing the store on the main
    /// thread (a forest chunk ~15 ms; a 32-chunk swap cost a 385 ms frame). A stale entry (edited since) is dropped.
    std::map<std::tuple<int, int, int>, std::pair<uint32_t, Graphics::ChunkLightOccupancy>> voxFoundOccReady;
    bool voxFoundOccStub = false;
    bool voxFoundDamageStub = false;                                    // F7.5 (tests): the destruction override ignored
    // merge miss 5: lab E/T = (energy / toughness)^p. 2.25 = fitted to main at the default blast (energy 400 r 2 on soil:
    // main 8 m^3, switched 9.4 m^3 mean of 4 spots); below toughness stays below 1 (main's threshold) for any p.
    // Not matched across energies (200: 4 vs ~0.1 m^3; 800: 8 vs ~140 m^3) -- docs/archive/VoxFoundMerge.md miss 5.
    float voxFoundBlastExponent = 2.25f;
    bool voxFoundSaveStub = false;                                      // F7.6a (tests): save_world skips the region
    Core::VoxFound::EditHistory voxFoundHistory;                        // F7.6b: undo / redo of switched-world edits
    bool voxFoundUndoStub = false;                                      // F7.6b (tests): /api/undo ignores the history
    bool voxFoundApiStub = false;                                       // F7.6c (tests): the voxel API not routed
    // F7.6d: coarse levels 1..3 of an editable region kept current with its edits (the default variant only)
    int voxFoundLodEditLevels = 0;
    int voxFoundLodClusterBlocks = 4;
    bool voxFoundLodDirOctant = true;
    glm::ivec3 voxFoundLodRegionLo{0};
    std::set<size_t> voxFoundLodDirty;
    bool voxFoundLodStub = false;                                       // F7.6d (tests): edits mark nothing dirty
    // F7.8: the switched region's physics occupancy -- one grid per region chunk answering queryAABB from its store,
    // set as VoxelDynamicsWorld overrides while switched
    std::vector<std::unique_ptr<Physics::VoxelOccupancyGrid>> voxFoundPhysGrids;
    bool voxFoundPhysStub = false;                                      // F7.8 (tests): no overrides (the red)
    // F7.9b: the switched world follows the focus (the camera): when it leaves the region's inner chunks the region is
    // rebuilt around it; edited chunks that leave are kept (codec v3, by chunk) and load back when they re-enter
    std::map<std::tuple<int, int, int>, std::vector<uint8_t>> voxFoundStreamCache;
    nlohmann::json voxFoundRegionRequest;   // the last editable region build's request
    bool voxFoundStreamOn = false, voxFoundStreamStub = false;
    bool voxFoundSwitchLoadSaved = true;
    bool voxFoundTemplateStub = false;   // F7.10 (tests): spawn_template not routed
    bool voxFoundStructStub = false;     // F7.11 (tests): build_structure not routed
    nlohmann::json voxFoundCanvasLog = nlohmann::json::array();   // F7.12: every new-store placement's result
    bool voxFoundWriterStub = false;                             // F7.13 (tests): the old-grid writers not routed
    bool voxFoundTreeStub = false;                               // F7.14 (tests): tree-matter reads not routed
    nlohmann::json voxFoundLastPrevBake;                         // F8.2: the pre-bake's report
    nlohmann::json voxFoundLastBreak;                            // F8.2
    nlohmann::json voxFoundSettleRubble();                       // F8.2: a world rig's rubble into whole voxels
    // F8.4: the switched world's structures (box in world voxels, floor surface voxel) -- a new one clears those it
    // overlaps; saved in world_meta "voxfound_structures"
    // (the 32nd audit: the record, the registry's read and the site snapshot live in core/voxfound/SiteSnapshot.h, where
    // a test can run them; lights F7.21c, item props' ids F7.21d, fixture records' ids F7.21e)
    using VoxFoundStructure = Core::VoxFound::StructureRecord;
    void voxFoundStructureAttachLights(int structureId, const nlohmann::json& lights);   // F7.21c
    /// PORT(voxfound) the building record: registry entry `structureId` removed through this store (the remover of
    /// PlacedObjectManager::remove for a sink-built building's record); false = refused, nothing changed.
    bool voxFoundRemoveStructure(int structureId);
    void voxFoundWireStructureRemover();   ///< hands the above to the placed-object manager (idempotent)
    std::vector<VoxFoundStructure> voxFoundStructures;
    int voxFoundStructureNext = 1;
    bool voxFoundOverlapStub = false;
    nlohmann::json voxFoundStructuresJson() const;
    void voxFoundStructuresLoad();
    /// Rehearsal (defect: point lights doubled on restart): the registry is read from world_meta ONCE per world. Every
    /// stream shift switches the world off and on again, and each switch-on used to read the registry again - adding
    /// every saved structure's lights a second time and replacing the in-memory registry (entries made since the last
    /// save were lost). The 32nd audit: decided per DATABASE and only once a store is attached
    /// (Core::VoxFound::RegistryReadGate - a first ask without a store used to mean the registry was never read);
    /// forgotten where a new world begins (voxFoundBoot, sceneSave), and a different database is read without a reset.
    Core::VoxFound::RegistryReadGate voxFoundStructuresGate;
    // Rehearsal (a refused site's undo; ChunkManager::VoxFoundBoxUndo): the box's chunks as the region held them
    // before the site's job (and, the 32nd audit, each chunk of the box that ENTERS the region during the job, as it
    // arrives), their "edited" marks, and the structure registry's ids. The logic is Core::VoxFound::SiteSnapshot.
    using VoxFoundSiteSnapshot = Core::VoxFound::SiteSnapshot;
    VoxFoundSiteSnapshot voxFoundSiteSnapshot;
    Core::VoxFound::SiteSnapshotHost voxFoundSiteSnapshotHost(bool* anyWritten);
    int voxFoundSiteSnapshotTake(const glm::ivec3& minCube, const glm::ivec3& maxCube);
    ChunkManager::VoxFoundBoxUndoStats voxFoundSiteSnapshotRestore();
    bool voxFoundBoundsStub = false;
    // F7.18: the water span store (step-7 port 1)
    bool voxFoundTodayStreamOff = false;   // the step-7 gate: today's streaming off while switched
    bool voxFoundSpanStoreStub = false;
    bool voxFoundStreamSwapping = false;
    void voxFoundSpansFill();
    void voxFoundGrassFill();   // F7.29
    // D1b: the DB's stored chunks overlaid on a generated region
    bool voxFoundOverlayDb = false;
    bool voxFoundTodayKeep = false;
    bool voxFoundLegacyTemplateStub = false;   // D3a (tests): legacy templates refused (the red)   // D2: game.json world.voxfound.today_world:true keeps today's world loading (A/B)
    size_t voxFoundOverlaidTotal = 0;
    nlohmann::json voxFoundOverlayStored(const std::vector<glm::ivec3>& coords);
    // F7.30: per-chunk grass, refreshed after edits
    std::vector<std::vector<GrassInstanceData>> voxFoundGrassPerChunk;
    std::set<size_t> voxFoundGrassDirty;
    std::chrono::steady_clock::time_point voxFoundGrassLastEdit{};
    bool voxFoundGrassRefreshStub = false;
    size_t voxFoundGrassRefreshes = 0;
    std::vector<GrassInstanceData> voxFoundGrassOf(size_t i, const std::vector<int16_t>& grassTex) const;
    std::vector<int16_t> voxFoundGrassTex() const;
    void voxFoundGrassUpload();
    void voxFoundGrassRefreshTick();
    bool voxFoundGrassStub = false;
    size_t voxFoundGrassCount = 0;
    // F7.24 (step-7 port: the API's units): batch / copy / paste / move / named snapshots on the switched world
    struct VoxFoundBox {
        glm::ivec3 lo{0}, size{0};
        std::vector<uint8_t> mats;   // 1/8 m voxels, x-major
        int64_t createdAtMs = 0;
        bool persistent = false;
    };
    VoxFoundBox voxFoundClip;
    bool voxFoundClipSet = false;
    std::map<std::string, VoxFoundBox> voxFoundSnapshots;
    mutable std::mutex voxFoundSnapshotsMutex;
    bool voxFoundSnapshotsPersistLocked(std::string* error = nullptr);
    void voxFoundSnapshotsLoad();
    bool voxFoundApiRegion(const std::string& action, const nlohmann::json& p, nlohmann::json& response);
    struct VoxFoundPatchTransaction {
        std::string id, room, snapshot;
        glm::ivec3 lo{0}, hi{-1};
        std::string state = "open";
        int64_t createdAtMs = 0, committedAtMs = 0;
    };
    std::map<std::string, VoxFoundPatchTransaction> voxFoundPatches;
    bool voxFoundPatchesPersist(std::string* error = nullptr);
    void voxFoundPatchesLoad();
    bool voxFoundApiPatch(const std::string& action, const nlohmann::json& p, nlohmann::json& response);
    // F7.19 (W2): span edits from region edits; edited spans saved / loaded
    bool voxFoundSpanEditStub = false;
    bool voxFoundSpansLoadPending = false, voxFoundSpansRestored = false;
    size_t voxFoundSpansLoaded = 0, voxFoundSpanEditCells = 0;
    void voxFoundSpanEdit(const Core::VoxFound::RegionEdit::Stats& st);                             // F8.3b (tests): the switched bounds not set
    bool voxFoundRapidStub = false;                              // F8.2 (tests): a new world rig drops the previous bodies
    bool voxFoundWaterSyncStub = false;                          // F7.17 (tests): the water sim's resyncs skipped
    // F7.16: game.json world.voxfound -- the switched world as a boot mode
    nlohmann::json voxFoundBootConfig;   // the world block (type, seed, flora) + its "voxfound" object
    Core::VoxFound::PortalVisibility voxFoundPortalVisibility;
    bool voxFoundBootPending = false;
    int voxFoundBootFrames = 0;
    nlohmann::json voxFoundBootReport;
    void voxFoundBoot();
    void voxFoundReadBootConfig(const std::string& gameJsonPath);
    std::map<std::string, std::pair<size_t, size_t>> voxFoundWriterLog;   // F7.13: label -> (calls, voxels changed)
    std::set<std::tuple<int, int, int>> voxFoundLastCanvasCells;   // F7.11: the last shell's cells (struct_check)
    /// seatBaseEighth: the world 1/8 m voxel Y of the canvas's local y = 0, or Core::kCanvasSinkNoSeat (INT_MIN) =
    /// seat story 0's floor on the median ground top under the footprint.
    nlohmann::json voxFoundPlaceCanvas(const Core::MicroCanvas& canvas, int floorTopCell, int originX, int originZ,
                                       int seatBaseEighth);
    /// F7.10: one undoable edit of listed cells (world voxels, palette ids) on the region -- what placers write through
    /// verifyFull: also rebuild every touched chunk fully on the device and report mismatches against the edit's
    /// incremental lists ("verify" in the result) -- the A/B check for the device rows path big paints take.
    nlohmann::json voxFoundPaintCells(const std::string& label, const std::vector<std::pair<glm::ivec3, uint8_t>>& cells,
                                      bool verifyFull = false);
    /// The full-rebuild check of chunks `rebuilt` (FaceBuilderGpu over each chunk's current voxels vs its lists).
    nlohmann::json voxFoundVerifyFull(const std::vector<size_t>& rebuilt, bool replaceWithFull = false);
    nlohmann::json voxFoundSpawnTemplate(const nlohmann::json& params);
    // The definition ledger (world_meta "definition_ledger", saved with the voxels): every game.json structure this
    // world holds, by the loader's key -> {kind, how it was placed}. A load over a saved world skips the entries it
    // already holds and clears the cells of entries game.json no longer has (back to the generated world).
    nlohmann::json voxFoundDefLedger = nlohmann::json::object();
    std::vector<std::pair<glm::ivec3, uint8_t>> voxFoundDryCells;   // spawn_template dry_run output
    nlohmann::json voxFoundDefinitionPrune(const nlohmann::json& keep);
    /// A game.json "heightfield" structure (core/voxfound/Heightfield.h): params {def, base_dirs, ledger_key, dry_run}.
    /// dry_run fills voxFoundDryCells instead of painting.
    nlohmann::json voxFoundPaintHeightfield(const nlohmann::json& params);
    static std::string voxFoundFileSig(const std::string& path);
    // F7.9c: background shifts -- the entering chunks generated off-thread, prepared one per frame, swapped in one
    struct VoxFoundStreamJob {
        glm::ivec3 lo{0}, hi{0};
        std::vector<glm::ivec3> entering;
        std::vector<Core::VoxFound::VoxelArea> areas;
        std::vector<std::vector<Core::VoxFound::FloraStampStats::PlantLight>> lights;   // §3.12: per entering chunk
        std::vector<Core::VoxFound::RegionEdit::Chunk> ready;
        std::thread worker;
        std::atomic<bool> done{false};
        std::string error;
        size_t prepared = 0;
        double genMs = 0.0, maxSliceMs = 0.0, swapMs = 0.0;
        std::chrono::steady_clock::time_point start;
    };
    std::unique_ptr<VoxFoundStreamJob> voxFoundStreamJob;
    std::shared_ptr<WorldGenerator> voxFoundRegionGen;   // a copy of the region build's generator (recipe applied)
    bool voxFoundStreamBg = true;
    double voxFoundStreamMaxSliceMs = 0.0;
    nlohmann::json voxFoundStreamLastBg;
    void voxFoundStreamBgTick(glm::ivec3 newLo);
    nlohmann::json voxFoundStreamSwap();   // the last switch-on's load_saved (a shift reuses it)
    size_t voxFoundStreamShifts = 0;
    double voxFoundStreamLastMs = 0.0, voxFoundStreamMaxMs = 0.0;
    nlohmann::json voxFoundStreamShift(glm::ivec3 newLo);
    void voxFoundStreamTick();
    void voxFoundPhysSwitch(bool on);
    double voxFoundLodMaxChunkMs = 0.0, voxFoundLodLastSelectMs = 0.0, voxFoundLodSumChunkMs = 0.0;
    size_t voxFoundLodRefreshed = 0;
    void voxFoundLodMark(const Core::VoxFound::RegionEdit::Stats& st);
    bool voxFoundLodChunkFaces(size_t i, std::vector<std::vector<Core::VoxFound::PackedFace>>& perLevel,
                               std::string* err);
    nlohmann::json voxFoundLodRefresh(size_t maxChunks);   // 0 = every dirty chunk now
    nlohmann::json voxFoundLodCheck();
    /// F7.6c: place_voxel / remove_voxel / place_subcube / fill_region / clear_region on the switched world (false:
    /// not switched -- today's path answers)
    bool voxFoundApiEdit(const std::string& action, const nlohmann::json& params, nlohmann::json& response);
    /// F7.6c: GET /api/world/voxel on the switched world -- the 8^3 block of cube (x, y, z)
    nlohmann::json voxFoundQuery(int x, int y, int z) const;
    // D4 follow-up: the editor's probes and realized-world validators read the switched world (they read today's
    // Chunk cubes until D4). A cube = its 8^3 block of 1/8 m voxels.
    struct CubeContent {
        size_t solid = 0;                              // solid voxels of 512
        std::map<std::string, size_t> byMaterial;      // material name -> voxels
        std::string majority;                          // the most common material ("" if empty)
    };
    CubeContent cubeContent(const glm::ivec3& cube) const;
    /// The region holds the cube's engine chunk (resident: its content is known, air included).
    bool cubeResident(const glm::ivec3& cube) const;
    /// The highest FULL cube (512 solid voxels) in column (x, z) within the region's vertical extent; INT_MIN if none.
    int surfaceCubeY(int x, int z) const;
    /// The material of world 1/8 m voxel v ("" = air or not resident).
    std::string voxelMaterial(const glm::ivec3& v) const;
    /// D4 follow-up (U3.2 on the switched world): the region's emissive lights, recomputed when the drawn revision
    /// changes (throttled to 4 Hz) and handed to the renderer. Reports the last scan's cost.
    void voxFoundEmissiveTick();
    /// docs/TreeSystemPlan.md §3.12 (2d.3): flora glow lights by owner chunk (the chunk holding the plant's stem base);
    /// pruned to the resident chunks and handed to RenderCoordinator::setFloraLights (its own path, stable ids).
    std::map<std::array<int, 3>, std::vector<Core::VoxFound::FloraStampStats::PlantLight>> voxFoundFloraLights;
    uint64_t voxFoundFloraLightsRev = 0, voxFoundFloraLightsSent = ~0ull;
    void voxFoundFloraLightsSet(const std::vector<Core::VoxFound::FloraStampStats::PlantLight>& lights, bool clearFirst);
    /// docs/TreeSystemPlan.md §3.4 (phase 3): the world's growth counter G (world_meta "flora_growth"), its mode from the
    /// recipe's flora.growth; observed once per frame (the DayNightCycle day number); applied to the region generator
    /// (every stream job copies it). Resident chunks are NOT re-stamped when G moves -- that is phase 4's runtime path.
    Core::VoxFound::FloraGrowthClock voxFoundGrowth;
    bool voxFoundGrowthLoaded = false;
    void voxFoundGrowthLoad(const WorldRecipe* recipe);
    /// §3.1 (3.3): the base an edited chunk's edit layer is diffed against (forge-v2 worlds), null = a full snapshot.
    const Core::VoxFound::BlockStore* voxFoundEditLayerBase(const Core::VoxFound::RegionEdit::Chunk& c) const;
    /// §3.3 (phase 3.2): the plant records (world.db flora_plants), loaded with G; generators get an immutable snapshot
    /// (voxFoundFloraRecordsSnapshot), republished whenever a record changes (phase 3.5's API).
    Core::VoxFound::FloraRecordIndex voxFoundFloraRecords;
    std::shared_ptr<const Core::VoxFound::FloraRecordIndex> voxFoundFloraRecordsSnapshot;
    /// §4 (phase 3.5): the flora API (preview, state, damage, plant, growth, place_plant, stand_age) on this world --
    /// the editor's /api/flora/* routes and the Python flora module both call it. Main thread.
    nlohmann::json handleFloraApi(const std::string& action, const nlohmann::json& params);
    /// §3.2 (phase 3.4b): a chop swing / release recorded on the plant (notch fraction, or felled at the band height)
    nlohmann::json voxFoundFloraChopRecord(const glm::vec3& contact, float bandY, const glm::vec3& toward, double fraction,
                                           bool felled);
    WorldRecipe voxFoundFloraRecipe;   // the world's recipe as loaded with G (stand-age overrides, growth params)
    bool voxFoundFloraRecipeLoaded = false;
    /// audit 3 #1: the world the flora state above belongs to (a new world / scene resets it) and #8: what the flora
    /// API changed since the last save (written with the voxels by handleVoxFoundSave -- never on its own)
    const void* voxFoundFloraWorld = nullptr;
    std::set<Core::VoxFound::FloraRecordKey> voxFoundFloraDirty;
    bool voxFoundFloraRecipeDirty = false;
    void voxFoundFloraReset();
    void voxFoundFloraSave(WorldStorage* ws);
    void voxFoundGrowthTick();
    /// docs/TreeSystemPlan.md §3.4 / phase 4: the RE-STAMP. When G's tick or the records' revision moves past what the
    /// resident chunks were built at, worker threads generate every resident chunk at the OLD and the NEW state (copies
    /// of the region generator) and attribute each changed voxel to its plant (restampDiff). The main thread then applies
    /// WHOLE PLANTS per frame within a time budget (atomic per plant: all of a plant's voxels, in every chunk it touches,
    /// change in one frame) through RegionEdit::applyGenerated (player edits kept), with the refreshes an edit
    /// triggers; the flora lights are replaced when the last plant lands (stable ids, g4).
    /// 4.7 CHUNK-SWAP: per resident chunk, the snapshot the worker rebuilds it from, and the rebuilt result.
    struct VoxFoundRegenJob {
        uint64_t key = 0;
        std::vector<std::string> missingMaterials;   // names the worker met outside the region palette
        int paletteRetried = 0;                      // how many palette-add retries came before this run (max 3)
        double g = 0;                                                     // the state it applies
        std::vector<WorldRecipe::FloraStandAgeOverride> stand;
        std::shared_ptr<const Core::VoxFound::FloraRecordIndex> records;
        std::vector<glm::ivec3> chunks;
        struct Snap { Core::VoxFound::BlockStore store; std::shared_ptr<const Core::VoxFound::BlockStore> base;
                      uint64_t revision = 0; Core::VoxFound::RegionEdit::WholeChunkSettings settings; };
        std::vector<Snap> snaps;                                          // main thread, at the start
        std::map<std::string, uint8_t> nameToId;                          // the region palette at the start
        std::vector<Core::VoxFound::RegionEdit::Chunk> built;             // the worker's whole chunks
        std::vector<Graphics::ChunkLightOccupancy> occ;   // phase 4 budget: each built chunk's light occupancy (worker)
        std::vector<std::shared_ptr<const Core::VoxFound::BlockStore>> newBases;
        std::vector<std::vector<Core::VoxFound::RegionEdit::GenWrite>> changes;
        std::vector<size_t> keptPlayer;              // per chunk: player voxels the generated value moved under
        // 4.9 per-plant deferral: character boxes (world 1/8 m voxels) + the collides table, both taken at the start;
        // the APPLIED (old) state the held plants keep; the plants held this time
        std::vector<std::pair<glm::ivec3, glm::ivec3>> chars;
        std::vector<uint8_t> collides;
        double oldG = 0;
        std::shared_ptr<const Core::VoxFound::FloraRecordIndex> oldRecords;
        size_t heldPlants = 0;
        std::map<Core::VoxFound::FloraRecordKey, Core::VoxFound::FloraHeld> heldIn, heldOut;   // audit 6 B2
        uint64_t layoutEpoch = 0;                    // audit 6 S2: a re-box during the job restarts it
        bool retryOnly = false;
        std::vector<Core::VoxFound::BlockStore> areas;   // 4.9 latency: pass 1's areas, compressed, for pass 2
        std::vector<uint8_t> meshed;                 // per chunk: rebuilt whole in pass 2 (the swap set)
        double pass1Ms = 0;
        std::vector<std::vector<Core::VoxFound::FloraStampStats::PlantLight>> lights;
        size_t deferrals = 0, deferWaitFrames = 0;   // §3.4: frames the swap waited on a character
        bool waiting = false;                        // blocked by a character (a newer state supersedes the job)
        double snapMs = 0, swapMs = 0;
        // phase 4 budget: where the two main-thread frames go (snapshot: generator copy / stores; swap: chunk swaps +
        // undo history / occupancy / assemble)
        double snapGenMs = 0, snapStoreMs = 0, swapChunksMs = 0, swapOccMs = 0, swapAssembleMs = 0;
        double swapMoveMs = 0, swapHistoryMs = 0, swapForgetMs = 0, swapMarkMs = 0;   // the parts of swapChunksMs
        // phase 4 budget: the snapshot is copied over several frames (snapNext = the next chunk to copy); gen = the
        // generator copy the worker will use; snapFrames = frames the snapshot took
        size_t snapNext = 0;
        int snapFrames = 0;
        std::shared_ptr<WorldGenerator> gen;
        std::thread worker;
        std::atomic<bool> done{false};
        std::string error;
        double genMs = 0;
        ~VoxFoundRegenJob() { if (worker.joinable()) worker.join(); }   // never destroyed with a running worker
    };
    int voxFoundRegenPaletteTries = 0;
    std::string voxFoundRegionSource = "generator";   // where the resident region came from (generator | today | world_db)
    bool voxFoundRegenPaletteRetry = false;   // the next re-stamp is the retry after a palette add
    std::unique_ptr<VoxFoundRegenJob> voxFoundRegenJob;
    /// phase 4 budget (2026-12-08): a re-stamp whose snapshot is still being copied (~2.5 ms of chunk copies a frame;
    /// a 32-chunk forest snapshot was one 18 ms frame). Each chunk's revision is taken when it is copied, so the swap's
    /// stale check covers a chunk edited after its copy exactly as before.
    std::unique_ptr<VoxFoundRegenJob> voxFoundRegenSnapping;
    /// phase 4 budget: the chunks a swap replaced, freed on a background task (destroying 32 forest chunks' stores and
    /// face / sprig lists cost ~10 ms of the swap frame). Waited for before the next swap and at teardown.
    std::future<void> voxFoundChunkFree;
    // 4.9: plants held at their old state by the last re-stamp (a character in the way) -- retried after a backoff
    bool voxFoundRegenHeld = false;
    std::map<Core::VoxFound::FloraRecordKey, Core::VoxFound::FloraHeld> voxFoundHeld;   // what held plants SHOW
    size_t voxFoundRegenRestarts = 0;   // audit 6: jobs discarded because the world moved under them
    std::chrono::steady_clock::time_point voxFoundRegenNotBefore{};   // audit 7 #1: backoff after a discarded job
    std::chrono::steady_clock::time_point voxFoundRegenRetryAt{};
    uint64_t voxFoundFloraAppliedKey = 0;   // the (tick, records revision) the resident chunks are built at
    // ... and that state itself: the API and the growth tick write the NEW state into voxFoundRegionGen at once (so
    // streamed chunks come in new); the re-stamp regenerates the OLD state from these to attribute what changed
    double voxFoundAppliedG = 0;
    std::shared_ptr<const Core::VoxFound::FloraRecordIndex> voxFoundAppliedRecords;
    nlohmann::json voxFoundRegenLast;       // the last re-stamp's report (load_state / flora debug)
    // 4.7: the slice-era knobs (per-frame budget, slice cells) are gone -- the main thread swaps whole chunks in one frame
    // phase 4: stand-age overrides (recipe) re-stamp too -- their revision, and the overrides the chunks show
    uint64_t voxFoundFloraStandRev = 0;
    std::vector<WorldRecipe::FloraStandAgeOverride> voxFoundAppliedStand;
    uint64_t voxFoundFloraKey() const {   // audit 5: mixed, so two changes never cancel (was XOR of shifted terms)
        auto mix = [](uint64_t h, uint64_t v) {
            h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
            h ^= h >> 31; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 29;
            return h;
        };
        return mix(mix(mix(0x51ull, voxFoundGrowth.tick()), voxFoundFloraRecords.revision()), voxFoundFloraStandRev) | 1ull;
    }
    void voxFoundRegenTick();
    /// audit 4 #2/#3: a re-stamp being APPLIED (worker done, plants landing) -- the region must not be re-boxed under it
    /// audit 5 B1: only while a plant is half-written (between its slices) -- a job WAITING on deferred plants (a
    /// character standing in their way) never pauses streaming
    bool voxFoundRegenApplying() const { return false; }   // 4.7: the swap is one frame -- nothing is ever half-written
    /// Cancels a running re-stamp (joins its worker). Plants half-written stay as they are; the applied state is unchanged,
    /// so the next re-stamp diffs from it again and converges (writes of the new value over itself are no-ops).
    void voxFoundRegenCancel();
    /// S12: a chunk's voxels + palette names for the structure proxies: resident, else the stream cache / saved switched
    /// blob (V3), else the DB's stored chunk (PXB2). false = stored nowhere.
    bool voxFoundChunkForProxy(const glm::ivec3& chunk, Core::VoxFound::BlockStore& out, std::vector<std::string>& names);
    /// D4 follow-up: the axe chop on the switched world (today's carveChopKerf went with the Chunk store). blade = the
    /// axe head (world metres); fwd = the swing's horizontal direction; depthM = this swing's bite. Contact = the
    /// nearest Log / Leaf voxel within 0.3 m of the blade (Leaf: feedback only). The kerf: Log voxels in a blade-
    /// sized channel from that frontier along fwd (depth, +-0.15 m tall, +-0.2 m wide) become air. Severed (a bounded
    /// Log flood from just above the kerf no longer reaches below it) -> the crown is released through the switched
    /// world's break at near-zero energy (extraction lifts the unanchored crown out as a body).
    nlohmann::json voxFoundChop(const glm::vec3& blade, const glm::vec3& fwd, float depthM, bool release = true);
    /// Harvest sleeping switched-world rigid bodies near the player. Fine-voxel
    /// volume is conserved into whole material inventory units; fractions carry
    /// between calls. Awake/toppling bodies are never eligible.
    struct VoxFoundGatherResult {
        int bodies = 0;
        size_t voxels = 0;
        std::map<std::string, int> items;
        std::map<std::string, float> carried;
        std::string error;
    };
    VoxFoundGatherResult voxFoundGatherBodies(const glm::vec3& center, float radius, int maxBodies = 16);
    struct VoxFoundChopNotch {   // S4: one tree's notch -- the band height (first contact) and the footprint so far
        int bandY = 0;
        std::set<std::pair<int, int>> foot;
    };
    std::vector<VoxFoundChopNotch> voxFoundChopNotches;
    /// RegionEdit::assemble on the region preview, recording which chunks changed (null = all) for the incremental
    /// emissive rescan -- every assemble of voxFoundEdit into voxFoundPreview goes through here.
    void voxFoundAssemble(const std::vector<uint16_t>& leafTex, const std::vector<size_t>* changed = nullptr);
    std::map<std::array<int, 3>, std::vector<Core::VoxFound::EmissiveLight>> voxFoundEmissiveByChunk;
    std::set<std::array<int, 3>> voxFoundEmissiveDirty;
    bool voxFoundEmissiveFull = true;
    std::vector<glm::ivec3> voxFoundEmissiveCoords;
    std::vector<float> voxFoundEmissiveTable;   // the palette's emitter t's at the last scan (a change = full)
    std::vector<Core::VoxFound::EmissiveCircuit> voxFoundLightCircuits;
    size_t voxFoundEmissiveChunksScanned = 0;
    uint64_t voxFoundEmissiveRevision = ~0ull;
    std::chrono::steady_clock::time_point voxFoundEmissiveLast{};
    double voxFoundEmissiveScanMs = 0.0;
    size_t voxFoundEmissiveCount = 0;
    // S14: the vertical stream window -- the surface under the focus, from a private generator copy
    std::unique_ptr<WorldGenerator> voxFoundFocusGen;
    glm::ivec2 voxFoundFocusCol{INT_MIN, INT_MIN};
    int voxFoundFocusSurface = 0;
    // S3: the mirror plane (exposed Mirror faces per chunk, the emissive scan's cadence and dirty set)
    std::map<std::array<int, 3>, Core::VoxFound::MirrorFaces> voxFoundMirrorByChunk;
    bool voxFoundMirrorHas = false;
    uint64_t voxFoundMirrorFaces = 0;
    glm::vec3 voxFoundMirrorPoint{0.0f}, voxFoundMirrorNormal{0.0f, 0.0f, 1.0f};
    /// F7.6b: undo (true) / redo (false) the switched world's last edit; false when the history has none
    bool voxFoundUndoRedo(bool undo, nlohmann::json& r);
    // F5.3 bodies lab (POST /api/debug/voxfound_bodies, editor/src/VoxFoundBodiesLab.cpp)
    struct VoxFoundBodiesLab {
        Core::VoxFound::VoxelGrid world;                    // what stays in the world (the sim holds a reference)
        std::vector<Core::VoxFound::FractureMaterial> mats;
        std::unique_ptr<Core::VoxFound::BodySimRef> sim;
        Core::VoxFound::BodyDrawList draw;                  // what the renderer draws (setVoxFoundBodies)
        glm::dvec3 areaOriginM{0.0};                        // world metres of grid voxel (0,0,0)
        std::string rigName;
        size_t crumbs = 0, refused = 0, previewFaces = 0;
        long tick = 0;
        double accum = 0.0, lastStepMs = 0.0;
        bool running = false, asWorld = false;
        // F5.4 rest / bake-in (D6): the policy runs after every tick when restOn (GPU path: after every read)
        // (each body's face range lives in draw.first / draw.count -- F5.5b's cull reads it; compacted on a bake)
        std::vector<size_t> crumbMat;                       // crumbs per material (the conservation ledger)
        Core::VoxFound::RestParams rest;
        bool restOn = false;
        Core::VoxFound::RestStats restTotal, restLast;
        double lastBakeMs = 0.0, lastRebuildMs = 0.0, lastCompactMs = 0.0;
        size_t bakePasses = 0;
        // F5.5b: the GPU solver (the shipped path, default) -- sim then only HOLDS the bodies + world for the policy and
        // the measuring functions; poses come from BodySimGpu one frame behind the solve (stepBegin / stepPoll)
        std::unique_ptr<Core::VoxFound::BodySimGpu> gpu;
        bool useGpu = true, gpuLoaded = false;
        size_t reloads = 0;
        double lastReloadMs = 0.0, maxReloadMs = 0.0, gpuMsPerTick = 0.0;
        std::vector<float> simCpuMs;                        // the solver path's CPU ms per frame, last 600 frames (ring)
        size_t simCpuNext = 0;
        std::chrono::steady_clock::time_point runStart{};   // wall clock + tick when "run" last turned on
        long runStartTick = 0;
        // F5.5c: the bake levers -- the preview kept as a RegionEdit and edited per baked body ({"preview":"region"},
        // default; "area" = F5.5b's whole-area build), the GPU solver edited instead of reloaded ({"gpu_edit":bool})
        bool regionPreview = true, gpuEdit = true, lastRebuildIncremental = false;
        glm::ivec3 originVoxel{0};                          // world 1/8 m voxel of grid voxel (0,0,0)
        std::vector<uint16_t> leafTex;                      // assemble's sprig texture per material (no sprigs here)
        size_t regionChunks = 0, fullRebuilds = 0, incrementalPasses = 0, gpuEdits = 0;
        double lastHitchMs = 0.0, maxHitchMs = 0.0, maxEditMs = 0.0, lastGpuEditMs = 0.0;
        std::vector<float> hitchMs;                         // every baking pass's whole rest call (since the rig)
        std::vector<float> frameMs;                         // the frame interval while running (ring of 3,600)
        size_t frameNext = 0;
        // F5.5d: the exit's measures
        bool ledgerEvery = false;                           // {"ledger_every":true}: the ledger after every rest call
        std::vector<size_t> ledger0;                        // per material at the rig's setup (world + bodies + crumbs)
        size_t ledgerChecks = 0, ledgerBad = 0, wakeAlls = 0;
        long ledgerFirstBadTick = -1;
        double ledgerMsMax = 0.0;                           // the check's own cost (not in the hitch)
        std::vector<float> restIdleMs;                      // rest calls that baked nothing (ring of 3,600)
        size_t restIdleNext = 0;
        size_t pollsDone = 0, pollsWaiting = 0;             // live GPU polls that found the step done / still running
        std::chrono::steady_clock::time_point stepSubmitAt{};
        std::vector<float> stepLatencyMs;                   // submit -> found done, wall ms (ring of 600)
        size_t stepLatencyNext = 0;
        double frameMaxMs = 0.0, frameMaxAtS = -1.0;        // the largest frame interval of the run and when (s)
        // F6.5: rubble (the crumbs, F6.3) and poured water in the lab's world (WorldFluid, F6.2, the CPU reference)
        std::unique_ptr<Core::VoxFound::WorldFluid> fluid;  // attached to `world`
        bool fluidDisplay = true;                           // false = the red: the fill steps, the preview is not edited
        double fluidAccum = 0.0;
        long fluidQuietTick = -1;                           // the first tick (since the run) the fluid was quiet twice
        bool fluidPrevQuiet = false;
        std::vector<uint8_t> fluidDrawn;                    // per lab voxel: the material drawn for its fill (0 = none)
        std::vector<float> fluidMs;                         // fluid step + display edit per frame that ticked (ring)
        size_t fluidNext = 0, fluidEdits = 0, fluidCellsChanged = 0;
        double fluidMaxMs = 0.0;
        // F7.5: the "world" rig -- the lab runs on a window of the switched region (no region rebuild; every change
        // goes into the region with applyCells at originVoxel)
        bool worldMode = false;
        glm::ivec3 worldWindowSize{0};
        size_t worldRemoved = 0;
    } voxFoundBodiesLab;
    std::map<std::string, float> voxFoundGatherRemainder;
    std::vector<size_t> voxFoundBodiesLedger() const;   // F5.4/F5.5d: per material world + bodies + crumbs
    bool voxFoundBodiesBuildRegion(const Core::VoxFound::VoxelGrid& g, std::string* err);
    bool voxFoundBodiesGpuLoad(std::string* err);
    void voxFoundBodiesGpuStep(float dt);
    void voxFoundFluidStep(float dt);                         // F6.5
    size_t voxFoundFluidEdit(bool all);                       // F6.5: the display rule into the preview; cells changed
    size_t voxFoundFluidCheck() const;                        // F6.5: drawn vs the rule, mismatching voxels
    void voxFoundOccBump(const std::vector<size_t>& rebuiltChunks);   // F7.3b/F7.5: light occupancy revisions
    bool voxFoundWorldBreak(const glm::vec3& centre, float radius, float energy, const glm::vec3& dir,
                            nlohmann::json* report);           // F7.5: DamageSystem's override on the switched world
    void voxFoundBodiesGpuDone(int ticks);
    bool voxFoundBodiesRest(bool force, const Core::VoxFound::RestParams* override, std::string* err);
    bool voxFoundBodiesRestPass(bool force, const Core::VoxFound::RestParams* override, std::string* err);
    void handleVoxFoundBodies(const Core::APICommand& cmd, nlohmann::json& response);
    void stepVoxFoundBodies(float dt);
    void voxFoundBodiesPublish();
    bool voxFoundBodiesRebuildWorld(std::string* err);
    void handleVoxFoundPreview(const Core::APICommand& cmd, nlohmann::json& response);   // F2.2 1/8 m preview
    void handleVoxFoundRegion(const Core::APICommand& cmd, int generationType, const std::string& typeName,
                              uint32_t seed, nlohmann::json& response);   // F2.8 (type = WorldGenerator::GenerationType)
    void handleVoxFoundEdit(const nlohmann::json& edit, nlohmann::json& response);   // F2.16 incremental rebuild
    /// F3.3: the region palette index of a material (appended with its textures and card / see-through sets when
    /// new); -1 + `err` for an unknown material or a full palette. "air" / "" = 0.
    int voxFoundMaterial(const std::string& name, std::string* err);
    void handleVoxFoundSave(nlohmann::json& response);   // F3.3: the edited chunks, codec v3, world.db
    nlohmann::json loadVoxFoundSaved(bool fromDb = true);   // F7.9b: false = the stream cache only                  // F3.3: saved chunks into the editable region
};

}  // namespace Phyxel
