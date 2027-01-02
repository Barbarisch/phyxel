#pragma once

#define GLFW_INCLUDE_VULKAN
#include <optional>
#include <GLFW/glfw3.h>
#include <array>
#include <atomic>
#include <chrono>
#include "core/Types.h"
#include "vulkan/VulkanDevice.h"
#include "vulkan/RenderPipeline.h"
#include "graphics/RenderCoordinator.h"
#include "graphics/RaycastVisualizer.h"
#include "graphics/Camera.h"
#include "graphics/CameraManager.h"
#include "core/GameplayCameraController.h"
#include "core/HostActions.h"
#include "core/CharacterSheet.h"
#include "scene/VoxelInteractionSystem.h"
#include "physics/PhysicsWorld.h"
#include "utils/Timer.h"
#include "utils/PerformanceProfiler.h"
#include "utils/PerformanceMonitor.h"
#include "utils/Frustum.h"
#include "ui/ImGuiRenderer.h"
#include "ui/WindowManager.h"
#include "input/InputManager.h"
#include "input/InputController.h"
#include "core/ChunkManager.h"
#include "core/FaunaSpawner.h"
#include "core/ResidentSpawner.h"
// WorldInitializer now lives in engine/ and is used by EngineRuntime internally
#include "core/ObjectTemplateManager.h"
#include "core/RuntimeEntityStore.h"
#include "core/AudioSystem.h"
#include "core/GameSettings.h"
#include "ui/MenuDefinition.h"
#include "core/SoundRegistry.h"
#include "core/AmbienceDirector.h"
#include "core/ChopManager.h"
#include "scripting/ScriptingSystem.h"
#include "ai/AISystem.h"
#include "ai/AIEnhancer.h"
#include "ai/AIConversationService.h"

#ifdef _WIN32
#include "TerminalPanel.h"
#include "PropertiesPanel.h"
#include "CameraPanel.h"
#include "FloraPanel.h"   // docs/TreeSystemPlan.md phase 5
#include "TextureEditorPanel.h"
#endif
#include "WorldOutlinerPanel.h"
#include "BestiaryHall.h"
#include "BestiaryPanel.h"
#include "MenuEditorPanel.h"
#include "core/EntityRegistry.h"
#include "core/APICommandQueue.h"
#include "core/CommandRegistry.h"
#include "core/EngineAPIServer.h"
#include "core/JobSystem.h"
#include "core/MainThreadJobs.h"
#include "core/Inventory.h"
#include "core/ItemUse.h"
#include "core/LootContainerManager.h"
#include "core/WorldFixtures.h"
#include "core/AmbientEmitters.h"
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
#include "core/RealTimePlayerCombat.h"
#include "core/PartyCommandController.h"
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
#include "core/CharacterHeldItem.h"
#include "core/HeldHands.h"
#include "core/RangedWeaponSystem.h"
#include "core/PathMotion.h"
#include "core/NpcMoveOrders.h"
#include "core/Subtitles.h"
#include "core/PlayerFeedback.h"
#include "core/VideoPlayback.h"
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
#include "core/voxfound/BodyDraw.h"       // F5.3 bodies lab
#include "core/voxfound/BodySim.h"
#include "core/voxfound/BodySimGpu.h"   // F5.5b: the GPU solver live in the bodies lab
#include "core/voxfound/BodyRest.h"
#include "core/voxfound/FractureLab.h"
#include "core/voxfound/VoxFoundWorld.h"
#include "core/water/WadeDrag.h"
#include "core/water/WaterReaders.h"
#include "core/water/ShoreBand.h"
#include "scene/NPCEntity.h"
#include "scene/Entity.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/CharacterTurnBody.h"
#include "ProjectLauncher.h"
#include <map>
#include <unordered_map>
#include <mutex>
#include <future>
#include <unordered_set>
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

class WorldGenerator;   // 51.4 step 2
namespace Core { struct MaterialDef; class EquipmentScreen; class EquipmentSlots; }

/// Editor mode — Edit for development workflow, Play for game testing.
enum class EditorMode {
    Edit,   // Free camera, full panel access, simulation can be paused
    Play    // Game-like behavior, simulation running (future)
};

class Application {
public:
    Application();
    ~Application();

    // Application lifecycle
    bool initialize(const std::string& gameDefinitionPath = "");
    void run();
    void cleanup();
    void quit() { isRunning = false; }

    // Configuration
    void setWindowSize(int width, int height);
    /// G-50: last swapchain size handed to the UISystem, so the HUD canvas is re-placed
    /// only when the window actually changes size.
    glm::uvec2 lastUiWindow_{0, 0};
    void setTitle(const std::string& title);
    void setProjectDir(const std::string& dir) { projectDir_ = dir; }
    
    // Pause control
    void togglePause();
    /// What the last Escape (Pause action) did: "paused", "resumed", "ended_dialogue", "skipped_video".
    void noteEscape(const char* outcome) { m_lastEscapeOutcome = outcome; m_lastEscapeTime = std::chrono::steady_clock::now(); }
    std::string m_lastEscapeOutcome;
    std::chrono::steady_clock::time_point m_lastEscapeTime{};
    /// A video holds the keyboard: true when one plays (the key is consumed); skips it when it is skippable.
    bool videoTakesKey();
    bool isPaused() const { return gamePaused; }
    void setPaused(bool paused);

    // Performance overlay methods
    void togglePerformanceOverlay();
    void toggleScriptingConsole();
    void toggleDebugRendering();
    void cycleDebugVisualizationMode();
    void toggleRaycastVisualization();
    bool isViewportHovered() const { return m_viewportHovered; }
    bool isViewportFocused() const { return m_viewportFocused; }
    void adjustAmbientLight(float delta);
    void toggleLightingControls();
    void toggleProfiler();
    void toggleCharacterCustomizer();
    void toggleInteractionTuner();
    void toggleCameraMode();
    void toggleCharacterControl();

    /// Point the free camera at `target` from `pos`.
    /// The camera is yaw/pitch driven and the free-cam controller re-syncs it
    /// from the InputManager every frame, so setting position alone (or a
    /// look-at vector) is silently reverted â€” this converts to yaw/pitch AND
    /// pushes them into the InputManager, which is what makes the move stick.
    void focusCameraOn(const glm::vec3& pos, const glm::vec3& target);

    /// Stage the Bestiary Hall. When `groundFromTerrain` is true the floor
    /// height is sampled from the world at the origin rather than trusted from
    /// the caller, so the hall stands on real ground in any project.
    bool stageBestiaryHall(const glm::vec3& origin, float groundY, bool groundFromTerrain);

    /// Draw a floating nameplate over every staged creature. Always-on, so a
    /// creature is identifiable without selecting it first â€” selection is for
    /// isolating one, not for finding out what it is.
    void renderBestiaryNameplates();

    Editor::BestiaryHall& bestiaryHall() { return m_bestiaryHall; }
    void cycleCameraSlot();
    void cycleCameraSlotReverse();

    // Character Management
    Scene::AnimatedVoxelCharacter* createAnimatedCharacter(const glm::vec3& pos, const std::string& animFile);
    void setControlTarget(const std::string& targetName);
    void derezCharacter(float duration = 2.0f);
    /// X key: in a real-time (party queue) game it clears the selected member's newest queued action, as packaged
    /// games do; only outside such a game is it the debug derez (EndarSpire2 2026-12-31: X dissolved the player).
    void handleXKey();
    void gatherRubble();   // G: settled debris near the player -> inventory (DebrisInteractionPlan 6b)
    /// Unregister + erase the animated character (both derez completion paths use this).
    void removeAnimatedCharacterFromScene();

    /// Left-click during the player's turn (turn-based): resolve the cursor ray
    /// into a move/attack intent (S6). Returns true if it handled the click
    /// (so the normal break/interact LMB behavior is skipped).
    bool tryCombatClick();

    /// BG3-hybrid combat camera (S7): during a turn-based encounter, frame the
    /// ACTIVE combatant (auto-pans on turn change), orbit via RMB + scroll-zoom,
    /// pulled back for tactical framing. Feeds no character movement input.
    void updateCombatCamera(float dt);
    void renderAnimatedCharPanel();

    // AI NPC Management
    void spawnTestAINPC();
    void toggleAISystem();
    void interactWithNPC();

    // Custom UI menu management
    void toggleGameMenu(const std::string& name);
    Graphics::RenderCoordinator* getRenderCoordinator() const { return renderCoordinator.get(); }

    // Accessors
    UI::WindowManager* getWindowManager() const { return windowManager; }
    ObjectTemplateManager* getObjectTemplateManager() const { return objectTemplateManager.get(); }
    Core::PlacedObjectManager* getPlacedObjectManager() const { return placedObjectManager.get(); }
    RaycastVisualizer* getRaycastVisualizer() const { return raycastVisualizer.get(); }
    VoxelInteractionSystem* getVoxelInteractionSystem() const { return voxelInteractionSystem.get(); }
    ChunkManager* getChunkManager() const { return chunkManager; }
    Input::InputManager* getInputManager() const { return inputManager; }
    ScriptingSystem* getScriptingSystem() const { return scriptingSystem.get(); }
    Core::AudioSystem* getAudioSystem() const { return audioSystem; }
    AI::AISystem* getAISystem() const { return aiSystem.get(); }
    Core::EntityRegistry* getEntityRegistry() const { return entityRegistry.get(); }
    Core::EngineAPIServer* getAPIServer() const { return apiServer.get(); }
    Graphics::CameraManager* getCameraManager() const { return cameraManager; }
    Core::NPCManager* getNPCManager() const { return npcManager.get(); }
    VoxFoundWorld* getVoxFoundWorld() const { return vfw.get(); }   // D3-core
    Core::InteractionManager* getInteractionManager() const { return interactionManager.get(); }
    UI::DialogueSystem* getDialogueSystem() const { return dialogueSystem.get(); }
    Core::DynamicFurnitureManager* getDynamicFurnitureManager() const { return dynamicFurnitureManager.get(); }
    UI::SpeechBubbleManager* getSpeechBubbleManager() const { return speechBubbleManager.get(); }

    // Spell-cast click tool (editor). When spell mode is enabled, left-click casts
    // the selected spell at the hovered voxel (VFX + delayed destruction) instead
    // of breaking it. Driven from InputController's "Break Voxel" mouse action.
    bool isSpellModeEnabled() const { return m_spellModeEnabled; }
    void castSpellAtHover();
    /// Left-click attack vs a settled item prop: ray-test placed item AABBs and
    /// physicalize the nearest with an impulse (static-first explicit revive).
    bool tryHitItemPropAtRay(const glm::vec3& origin, const glm::vec3& dir);

private:
    // ============================================================================
    // ENGINE RUNTIME (owns all core subsystems)
    // ============================================================================
    std::unique_ptr<Core::EngineRuntime> runtime;

    // Engine configuration (loaded from engine.json or defaults)
    Core::EngineConfig engineConfig;

    // Project directory (set via --project flag for dev workflow)
    std::string projectDir_;

    enum class BootPhase : uint8_t {
        Initializing,
        ApiAvailable,
        LauncherReady,
        ProjectLoading,
        WorldLoading,
        Ready,
        Failed
    };
    std::atomic<BootPhase> m_bootPhase{BootPhase::Initializing};
    std::atomic<float> m_bootProgress{0.0f};
    void setBootPhase(BootPhase phase, float progress);

    // Convenience aliases â€” non-owning pointers into EngineRuntime's subsystems.
    // These are set in initialize() after runtime->initialize() succeeds.
    // Using raw pointers keeps existing code unchanged (same -> syntax).
    UI::WindowManager* windowManager = nullptr;
    Vulkan::VulkanDevice* vulkanDevice = nullptr;
    Vulkan::RenderPipeline* renderPipeline = nullptr;
    Vulkan::RenderPipeline* dynamicRenderPipeline = nullptr;
    UI::ImGuiRenderer* imguiRenderer = nullptr;
    Graphics::Camera* camera = nullptr;
    Graphics::CameraManager* cameraManager = nullptr;
    ChunkManager* chunkManager = nullptr;
    Physics::PhysicsWorld* physicsWorld = nullptr;
    Input::InputManager* inputManager = nullptr;
    Timer* timer = nullptr;
    PerformanceProfiler* performanceProfiler = nullptr;
    Utils::PerformanceMonitor* performanceMonitor = nullptr;
    Core::AudioSystem* audioSystem = nullptr;
    Core::LocationRegistry* locationRegistry = nullptr;

    // Game-specific subsystems (still owned by Application)
    // GPU debris (DebrisInteractionPlan Phase 5): DebrisRuntime owns the solver and the mover feeds
    // (shared with shipped games); gpuParticlePhysics is a non-owning alias (null = disabled).
    std::unique_ptr<DebrisRuntime> debrisRuntime;
    GpuParticlePhysics* gpuParticlePhysics = nullptr;
    std::unique_ptr<Core::Water::WaterCoreManager> waterCore;          // WaterCore active volumes (Phase B; docs/WaterCore.md)
    std::unique_ptr<Core::MatSim::MatSimLab> matSimLab;                // MatSim lab box (docs/MaterialSimPlan.md), inert until create
    // docs/VoxelFoundationPlan.md step 7 D3-core: the switched world lives in phyxel_core (VoxFoundWorld);
    // the editor keeps its HTTP dispatch. Host pointers are re-bound every frame (vfwBind).
    std::unique_ptr<VoxFoundWorld> vfw;
    void addMaterialRenderInfo(nlohmann::json& entry, const Core::MaterialDef& mat) const;
    void vfwBind();
    void applyWaterSpanEdit(int x, int y, int z, bool solid);          // Phase D2: edits never create water (docs/WaterCore.md 16.3)
    long m_waterHeldEdits = 0;                                          // Phase D2: edits held because a run reaches into a non-resident chunk
    // Phase G (docs/WaterCore.md 18.5): the shoreline band - solved water along the shore around the camera
    std::unique_ptr<Core::Water::ShoreBand> shoreBand;
    Core::Water::ShoreBandParams shoreParams;
    bool m_shoreOn = false;
    glm::vec2 m_shoreLastTry{0.0f};                                      // where the last siting was attempted (retry after half a radius)
    bool siteShoreBand(std::string* err);                               // (re)site the band at the camera from the voxels + stored spans
    // G4 (docs/WaterCore.md 18.8): the fine band - 1/3 m columns near the camera, nested in the 1 m band
    std::unique_ptr<Core::Water::ShoreBand> fineBand;
    Core::Water::ShoreBandParams fineParams = [] { Core::Water::ShoreBandParams q; q.radius = 16.0f; q.inner = 6; q.ramp = 1.5f; q.cellSize = 1.0f / 3.0f; return q; }();   // 96 x 96 columns, a 2 m ring
    bool m_fineOn = false;
    uint64_t m_fineOuterRev = 0;                                         // the 1 m band's siting the fine band was nested in
    glm::vec2 m_fineLastTry{0.0f};
    bool siteFineBand(std::string* err);
    // Phase E (docs/WaterCore.md 19): coupling - small bodies that respond. ON by default; the route's
    // {enabled:false} is the A/B control.
    bool m_waterCouplingOn = true;
    // 20 (M2) measurement: the drawn surface at a few world points every frame (water_av_watch) - no HTTP
    // sampling jitter (a 25 Hz API poll missed the splash peaks)
    std::vector<glm::vec2> m_watchPoints;
    std::vector<std::vector<float>> m_watchRows;   // per frame: t, then (level, top) per point (NaN = dry)
    double m_watchT0 = 0.0;
    // Frame-exact host-side partial-wake state at measured disturbance coordinates. Kept separate
    // from water_av_watch so its established surface-row contract remains unchanged.
    std::vector<glm::vec2> m_wakeWatchPoints;
    std::vector<std::vector<double>> m_wakeWatchRows;
    double m_wakeWatchT0 = 0.0;
    // Diagnostic-9 measurement: every rendered frame, source-separated connected components with
    // world coordinates. This is deliberately independent of the behavioural water tests: no
    // source-distance or shape heuristic is allowed to hide a visible component.
    struct WaterDisturbanceFrame {
        uint64_t frame = 0;
        float t = 0.0f;
        Core::Water::WaterCoreManager::DisturbanceSnapshot snapshot;
    };
    bool m_waterDisturbanceScanOn = false;
    glm::vec2 m_waterDisturbanceCentre{0.0f};
    float m_waterDisturbanceRadiusM = 16.0f;
    float m_waterDisturbancePhysicalThreshold = 0.0001f;
    float m_waterDisturbanceRippleThreshold = 0.0001f;
    float m_waterDisturbanceFlowThreshold = 0.0001f;
    size_t m_waterDisturbanceMaxFrames = 1800;
    double m_waterDisturbanceT0 = 0.0;
    std::vector<glm::vec3> m_waterDisturbanceSources;
    std::vector<WaterDisturbanceFrame> m_waterDisturbanceFrames;
    bool m_jetScanOn = false;                        // water_jet_scan (21.7 S1): detached runs every frame
    std::vector<std::array<float, 8>> m_jetRows;     // t, bottom x y z, volume m^3, sum f, cells, isolated
    long m_jetFrames = 0;
    std::vector<const Core::Water::RippleLayer*> m_rippleLayers;   // 22: this frame's layers, fed to the renderer
    std::vector<Core::Water::GpuSurfaceDraw> m_gpuSurfaceDraws;    // 29 S1: this frame's device-drawn surfaces, fed to the renderer
    std::vector<const Core::Water::WaterSurfaceField*> m_surfaceFieldsWithSkin;   // 51.4 S3: this frame's fields then the far skin's
    bool m_skinGenCacheOn = true;   // 51.16: the cache setting the source was made with (a change remakes it)
    bool m_skinFarMPinned = false;  // W6.1: water_av_skin set far_m - it no longer follows the far terrain's reach (far_m_follow resumes)
    const char* m_skinFarMSource = "default";   // W6.1: where far_m came from: "far_terrain", "default" (1024, no far terrain) or "api"
    const WorldGenerator* m_skinGenFrom = nullptr; long m_skinGenResets = -1;     // 51.4 step 2: the generator the skin's source copies
    std::unordered_map<uint64_t, uint64_t> m_residentColumns;                      // 51.4: chunk column -> residency stamp
    uint64_t m_residentColumnsSeen = 0; bool m_residentColumnsValid = false;
    void refreshResidentColumns();
    // 20 (M2): debris displaces water WHILE IT MOVES (hysteresis kDisplaceOnSpeed / kDisplaceOffSpeed). Measured
    // 2026-10-10: with every wet piece displacing, ten floaters never settled (9-10 awake for 20 s; displacement
    // off: 1-3 by 7-10 s, the signed-off 19.6 feel) - a slow body and the water drive each other through the
    // two-frame readback (one-way coupling with a delay); a hold of 3 or 11 cm, skipping the body's own
    // columns in the debris reading and in the motion signal, and the wake rule off each did NOT stop it. The
    // cure is the two-way pressure force (20.6 v2, M4); until then a resting / bobbing body is carried by the
    // table law only, and a resting body does not raise the level (~2 mm per 1/3 m stone in a 4 x 4 m pond).
    static constexpr float kDisplaceOnSpeed = 0.6f, kDisplaceOffSpeed = 0.3f;   // m/s
    // A10 (44.2 step 2): body id -> its stroke's decision (WaterDisplaceGate: idle, shoving, ripple only), and the last frame's counts
    std::unordered_map<uint64_t, Core::Water::WaterDisplaceGate::State> m_displaceState;
    struct DisplaceGateCounts { int kept = 0, admitted = 0, refusedSize = 0, refusedBudget = 0, rippleOnly = 0; } m_displaceGateLast;
    struct DisplaceGateTotals { long admitted = 0, refusedSize = 0, refusedBudget = 0, maxShoving = 0; } m_displaceGateTotal;   // the session
    Core::Water::WriteBackRecord m_lastAutoSleep;   // A11 (44.8): the last volume that slept by itself, echoed by water_av_list
    bool m_waterSolidsOn = true;     // 20 (M2): debris inside a volume's box displaces water (moving solids)
    // 31 (M4, docs/WaterCore.md 31.2): debris inside a GPU volume is pushed by the water's PRESSURE over its faces (pressure windows);
    // OFF = the table law everywhere (the A/B control)
    bool m_pressureForceOn = true;   // ON since 2026-10-24 (owner: "that right one should be the default")
    // 34 (A2h): debris DISPLACEMENT is the owner's opt-in (water_coupling {displace}), off by default - the ripple layer draws the
    // splashes either way, and the slept-pond wake reads the moving bodies before this switch
    bool m_displaceOn = Core::Water::WaterCoreManager::kDisplaceByDefault;
    /// WaterCore 39.3 item 6: the longest frame (ms, the main loop's delta) since engine_timing last read it - a sampler can no longer
    /// miss one slow frame between its reads. Written by the main thread, read and reset by the API thread.
    std::atomic<double> m_frameMsMax{0.0};
    void saveWaterMeta();            // 35 (A2c): world_meta water_bodies + water_slept, at every chunk save point
    // A2i (WaterCore 47): the water core across world changes. Leaving: every live volume written back, then the records saved
    // (before the chunks are). Changed: the water core and the editor's water state reset, then (restore) the new world's records.
    void waterWorldLeaving();
    void waterWorldChanged(const char* reason, bool restore);
    // A world's water settings (def["water"]: seaLevel, core.realtime) + the body / flow / camera water readers. Every world load:
    // the single-world game.json AND each world scene of a multi-scene game (58.6: the scene path skipped it - the water never
    // stepped in a multi-scene game). A definition with no water block gets the defaults (realtime on).
    void applyWorldWater(const nlohmann::json& def, const char* from);
    // 58.6 (the owner: "loose pieces are part of a specific scene"): a scene's GPU debris saved into its world (world_meta
    // debris_bodies) and removed when the scene is left; put back exactly when it is entered (and the record emptied - once).
    // 58.6 follow-up (§58 goal item 5): the same rule on EVERY world change - a project switch, the editor scene (File > Open) and a
    // definition load - not only a scene's. `reason` is echoed. Leaving writes a record only when there are pieces (an empty leave never
    // wipes a world's record).
    void debrisSceneLeaving(const char* reason = "scene");
    void debrisSceneEntered(const char* reason = "scene");
    // A definition load that REGENERATED chunks (world.regenerate, or a region the DB did not hold): the live pieces inside those chunks
    // belonged to the terrain just replaced and are removed; every other piece stays (the same world). Returns the count removed.
    uint32_t debrisRegeneratedChunks(const std::vector<glm::ivec3>& chunkCoords);
    // both definition-load paths (the project's game.json and the API's load_game_definition): the region the loader generated, if any
    void debrisAfterDefinitionLoad(const nlohmann::json& def, int chunksGenerated);
    nlohmann::json m_debrisSceneLast;   // echoed by water_coupling.debris_scene
    // A world's restored pieces wait here until their ground and water are there (a project switch streams its chunks in over the
    // next frames: restored at once, the wood fell 36 cm into a basin whose water was not loaded yet, then bobbed and drifted 14-26
    // cm). Each goes into the solver, exactly as recorded, once its chunk (and the one under it) is loaded, the record tiles have
    // nothing pending, and both have held for kDebrisReadyHoldS; after kDebrisPendingMaxS it goes in regardless (logged).
    std::vector<Core::DebrisBodyRecord> m_debrisPending;
    std::vector<double> m_debrisReadySince;   // parallel: when the piece's ground first read ready (< 0 = not yet)
    double m_debrisPendingSince = 0.0;
    void debrisPendingTick();
    static constexpr double kDebrisReadyHoldS = 0.3, kDebrisPendingMaxS = 30.0;
    nlohmann::json m_worldWaterLast;   // the last apply, echoed by water_coupling.world_water
    nlohmann::json m_waterWorldLast;   // the last change, echoed by water_coupling.world
    nlohmann::json m_waterWorldLeft;   // the write-back of the world left, taken by the next change (null = none)
    bool m_debrisWorldOffForTest = false;   // TEST ONLY (water_coupling test_debris_world_off): project / editor-scene / load as before (the red)
    bool m_waterWorldResetOffForTest = false;   // TEST ONLY (water_coupling test_world_reset_off): both no-ops - before 47 (the red)
    // A4 (WaterCore 48): wading. The characters' water hooks read the core (the run the feet are in).
    float wadeDepthAt(const glm::vec3& probe) const;        // m of water above probe.y - 0.05 (the feet)
    glm::vec3 wadeFlowAt(const glm::vec3& probe) const;     // m/s, the water's horizontal velocity there
    // WaterCore 52 W4.1: the column every reader of water reads (CPU bodies, the camera, water_query): the new water - the awake
    // volumes, else the record (the old CA water is deleted, 52 W4.3b). src (optional): "core" | "record" | "none".
    bool readerColumn(int wx, int wz, Core::Water::WaterRunsAt& r, const char** src = nullptr) const;
    mutable std::mutex m_waterReadMutex;   // the CPU-body readers run on the physics workers; see readerColumn
    // WaterCore 54 (W5.1): a recorded river's current (the record holds none) - the generator's riverCurrentAt per column, cached
    // (bounded: cleared at 65,536 columns and at a world change), and the knobs (water_av_river).
    struct RiverCurrentCached { bool river = false; int order = 0; glm::vec2 dir{0.0f}; float slope = 0.0f; };
    RiverCurrentCached riverCurrentColumn(int wx, int wz) const;
    glm::vec2 recordCurrentAt(int wx, int wz, float top, float bottom) const;   // m/s (x, z); 0 off a river
    mutable std::mutex m_riverCurrentMutex;
    mutable std::unordered_map<int64_t, RiverCurrentCached> m_riverCurrentCache;
    Core::Water::RiverKnobs m_riverKnobs;
    std::function<float(const glm::vec3&, const glm::vec3&)> m_bodyWaterQuery;   // what VoxelDynamicsWorld::setWaterQuery was given
    std::function<glm::vec3(const glm::vec3&)> m_bodyFlowQuery;                  // ... setWaterFlowQuery
    std::function<float(const glm::vec3&)> m_cameraDepthQuery;                   // ... RenderCoordinator::setWaterDepthQuery
    std::vector<Scene::AnimatedVoxelCharacter*> waterCharacters() const;   // the player, entities, NPCs (deduplicated)
    bool m_waterCharactersOn = Core::Water::kWadeCharactersByDefault;   // water_coupling {characters}
    std::unordered_map<const Scene::AnimatedVoxelCharacter*, uint32_t> m_waterCharIds;   // never reused (the solid hold's id)
    uint32_t m_waterCharNextId = 1;
    struct WaterCharStats { long fed = 0, limbs = 0, displacing = 0, rippling = 0, waking = 0; };
    WaterCharStats m_waterCharLast, m_waterCharTotal;
    uint32_t m_pressureTag = 0;      // the frame's window tag (written by the water calls, checked by the debris ticks)
    Core::Water::WaterCoreManager::SolidsFeed m_solidsFeed;   // the last frame's feed (water_coupling echo)
    bool m_waterExchangeOn = true;   // E2: debris -> water momentum only (the tiles stay) - a diagnostic split
    struct WaterKickStats { long blasts = 0; int volumes = 0; long faces = 0; long clamped = 0; float speed = 0.0f, reach = 0.0f; glm::vec3 centre{0.0f}; };
    WaterKickStats m_lastKick;
    struct WaterExchangeStats { long frames = 0, records = 0, applied = 0, outside = 0, dry = 0, clamped = 0; glm::vec3 lastTotal{0.0f}; double totalMagnitude = 0.0; };
    WaterExchangeStats m_exchangeStats;   // E2
    // 26.30 step 3: the water's CPU per frame, by part. A3: bodies = the wet-body loops (boxes, ripple bodies, the displacement
    // gate, the slept-pond wake), solids = setMovingSolids (rasterizing the displacing bodies), pressure = the M4 window asks,
    // exchange = the momentum handed back to the water
    struct WaterCpuMs { double total = 0, update = 0, follow = 0, feed = 0, motion = 0, bodies = 0, solids = 0, pressure = 0, exchange = 0;
                        double feedSurf = 0, feedSkin = 0, feedRipples = 0, shore = 0;
                        double followRiver = 0, followShore = 0, feedEdge = 0;   // §0a row 8: the river's frame, by part
                        long skinSummaries = 0, skinCells = 0, skinFieldsWalked = 0; double skinScan = 0, skinRead = 0, skinBuild = 0, skinFields = 0; } m_waterCpu;   // 58 item 1: feed by part; the shore bands; the skin's work   // 58 item 1: feed by part; the shore bands
    WaterCpuMs m_waterCpuAtMax;   ///< 39.3 item 6: the parts of the frame whose water block was longest, since water_av_host_phases reset
    uint64_t m_lastRippleGpuStageSample = 0;
    Core::Water::WaterCoreManager::UpdateCpu m_waterUpdateAtMax;   ///< 58 item 1: that frame's update() split
    uint32_t m_refusedNoWindow = 0;   // 33 (A2g): displacing bodies NOT rasterized this frame because they hold no pressure window
    long m_waterWakes = 0;                 // E2 (19.6): wake requests sent to sleeping debris over moving water
    Core::Water::BedQuery shoreBedQuery();                              // the micro-occupancy bed both bands use
    std::unique_ptr<Graphics::RenderCoordinator> renderCoordinator;    // Coordinates all rendering
    std::unique_ptr<RaycastVisualizer> raycastVisualizer;              // Raycast debug visualization
    std::unique_ptr<VoxelInteractionSystem> voxelInteractionSystem;    // Cube/subcube interaction
    std::unique_ptr<ObjectTemplateManager> objectTemplateManager;      // Voxel object templates
    std::unique_ptr<InputController> inputController;                  // Input bindings and control

    // Scripting System
    std::unique_ptr<ScriptingSystem> scriptingSystem;

    // AI System
    std::unique_ptr<AI::AISystem> aiSystem;
    std::unique_ptr<AI::AIEnhancer> aiEnhancer;
    std::unique_ptr<AI::AIConversationService> aiConversationService;

    // Entity Registry & HTTP API
    std::unique_ptr<Core::EntityRegistry> entityRegistry;
    std::unique_ptr<Core::APICommandQueue> apiCommandQueue;
    // Action -> handler map for API commands (incrementally replacing the giant if-chain in
    // processAPICommands). Registered per domain by registerXCommands(); see CommandRegistry.h.
    Core::CommandRegistry m_commandRegistry;
    std::unique_ptr<Core::EngineAPIServer> apiServer;
    std::chrono::steady_clock::time_point m_apiServerStartTime;
    std::unique_ptr<Core::JobSystem> jobSystem;
    // [no-frozen-engine] main-thread work sliced into per-frame units with visible progress
    // (settlement/structure builds); ticked in update() next to processCompletedJobs.
    std::unique_ptr<Core::MainThreadJobs> mainThreadJobs;
    std::thread m_animWarmThread;  // background pre-parse of the default character .anim into the cache
    std::unique_ptr<Core::Inventory> inventory;
    // Authored world containers (game.json "containers"), the same manager + UI the standalone shell uses.
    std::unique_ptr<Core::LootContainerManager> lootContainers;
    std::unique_ptr<Core::WorldFixtures> worldFixtures;   // game.json "fixtures" (shared with the standalone)
    std::unique_ptr<Core::GameEventLog> gameEventLog;
    std::unique_ptr<Core::TriggerSystem> triggerSystem;
    std::string m_activeEncounterId;        // authored start_combat encounter_id, reported in combat_victory
    Core::GameSubsystems m_sceneSubsystems; // persistent â€” SceneManager keeps a pointer to it
    std::unique_ptr<Core::SnapshotManager> snapshotManager;
    std::unique_ptr<Core::PlacedObjectManager> placedObjectManager;

    // Combat
    std::unique_ptr<Core::CombatSystem> combatSystem;
    std::unique_ptr<Core::RangedWeaponSystem> m_rangedWeapons;   // NPC firearms/bows (Core::RangedWeaponHost)

    // Axe tree-chopping â€” accumulates chop progress per tree (keyed by trunk
    // base) and fires onTreeFelled once. Changes no voxels; the destruction
    // session owns topple/fall + gatherable-log drops (see ChopManager.h).
    Core::ChopManager m_chopManager;

    // D&D RPG Layer (Phase 8)
    Core::Party             m_rpgParty;
    Core::CombatDirector    m_combatDirector;
    Core::PathMotion        m_paths;            // move_along_path (core/PathMotion.h): timed camera / prop / actor routes
    Core::NpcMoveOrders     m_npcMoves;         // walk_npc_to (core/NpcMoveOrders.h): finite NPC move orders
    bool resolveActorPosition(const std::string& id, glm::vec3& out) const;   // "player" | entity id
    Core::PlayerFeedback    m_playerFeedback;   // camera_shake / attach_effect (core/PlayerFeedback.h)
    Core::SubtitleQueue     m_subtitles;        // show_subtitle (core/Subtitles.h): timed non-interactive captions
    Core::VideoPlayback     m_video;            // play_video (core/VideoPlayback.h): full-screen pre-rendered movies
    int                     m_videoStream = -1; // its soundtrack's AudioSystem stream
    int                     m_videoStreamRate = 0;
    bool                    m_videoSkipHeld = false;   // edge-detect the skip keys
    void wirePathMotion();   // single source of truth: mode + initiative + lifecycle
    Core::CombatAISystem    m_combatAI;
    Core::PlayerTurnController m_playerTurn;     // player's turn execution (S5)
    // Real-time-with-pause combat (as packaged games: GameShell host in tools/create_project.py). The party queue
    // owns per-member typed actions and the combat-round clock (game.json combat.round_seconds); each member's
    // attack runs through a RealTimePlayerCombat executor (approach + swing + CombatSystem resolution).
    Core::RealTimePlayerCombat   m_rtPlayerCombat;
    /// A walkable route for a combat approach (NavGraph, smoothed, ends at `to`); empty = no route. Straight line only
    /// when the scene has no navigation at all.
    std::vector<glm::vec3> combatRoute(const glm::vec3& from, const glm::vec3& to) const;
    Core::PartyCommandController m_partyCommands;
    std::unordered_map<std::string, std::unique_ptr<Core::RealTimePlayerCombat>> m_partyCombatants;
    std::unordered_set<uint64_t> m_partyDispatched;
    bool m_partyPlayerInitialized = false;
    bool m_tacticalPaused = false;       // Space in real-time combat / auto-pause rules; freezes the simulation, not the camera
    bool m_tacticalPauseKeyDown = false;
    std::string m_rtSelectedTarget;
    Core::PartyCommandController::ExecutionStatus executePartyCommand(
        const Core::PartyCommandController::Command& command, float dt);
    void applyCombatConfig(const nlohmann::json& gameDef);   // combat.mode + rounds + queue size
    bool roundCombatActive() const;                           // real-time combat with rounds on, in an encounter
    std::string realTimeTargetUnderCursor() const;
    void setTacticalPaused(bool paused, const std::string& reason);
    // HTTP-thread handlers that must touch game-loop state run through this (drained each frame in update()).
    nlohmann::json runOnGameLoop(std::function<nlohmann::json()> fn);
    void drainGameLoopCalls();
    std::mutex m_gameLoopCallsMutex;
    std::vector<std::function<void()>> m_gameLoopCalls;
    // Persistent TurnActor body adapters (one per character), handed to the
    // combat AI's body provider so enemy turns drive live characters (S4).
    std::unordered_map<Scene::AnimatedVoxelCharacter*,
                       std::unique_ptr<Scene::CharacterTurnBody>> m_turnBodies;

    // Pending player turn intent, set by the HTTP combat/player_* handlers
    // (HTTP thread) and drained on the game thread before m_playerTurn.tick.
    struct PendingPlayerIntent {
        enum class Kind { None, Move, Attack, EndTurn, Select, Cast };
        Kind        kind = Kind::None;
        glm::vec3   point{0.0f};
        std::string targetId;
        std::string spellId;
    };

    // Plays the cast animation + VFX for a spell and invokes onRelease at the
    // release frame (reused by the turn-based cast executor). S-spellcasting.
    void playCastVisual(const std::string& spellId, Scene::AnimatedVoxelCharacter* caster,
                        const glm::vec3& targetPos, std::function<void()> onRelease);
    std::mutex          m_playerIntentMutex;
    PendingPlayerIntent m_pendingPlayerIntent;

    // S7 combat camera state.
    bool  m_combatCamWasActive = false;  // detects the enter-combat transition
    float m_combatCamDistance  = 8.0f;   // default pulled-back tactical distance

    // S6 click picking: resolve a world-space ray (from the cursor or an HTTP
    // test) into a player turn intent â€” nearest enemy combatant hit = attack
    // (move toward it if out of reach), otherwise the ground point = move.
    PendingPlayerIntent resolveCombatPick(const glm::vec3& origin, const glm::vec3& dir) const;
    void setPendingPlayerIntent(const PendingPlayerIntent& intent);
    Core::WorldClock        m_rpgWorldClock;
    Core::CampaignJournal   m_rpgJournal;

    // NPC System
    std::unique_ptr<Core::NPCManager> npcManager;
    Core::FaunaSpawner m_faunaSpawner;   // biome-driven wildlife population
    bool m_faunaConfigured = false;
    bool m_faunaPolicy = true;   // the booted world's world.fauna / world.ecology, as last applied
    Core::ResidentSpawner m_residentSpawner;   // settlement residents from persisted Locations
    bool m_residentSpawnerConfigured = false;
    float m_farTreeExclusionPoll = 0.0f;   ///< 1s cadence for far-tree structure exclusions
    std::unique_ptr<Core::InteractionManager> interactionManager;
    std::unique_ptr<Core::InteractionProfileManager> interactionProfileManager;
    std::unique_ptr<Core::InteractionHandlerRegistry> interactionHandlerRegistry;

    // Door / Kinematic Voxel System
    std::unique_ptr<Core::KinematicVoxelManager> kinematicVoxelManager;
    std::unique_ptr<Core::KinematicAnimator>     kinematicAnimator;
    std::unique_ptr<Core::DoorManager> doorManager;
    std::unique_ptr<Core::DynamicFurnitureManager> dynamicFurnitureManager;
    // Coherent world-collapse fragments (docs/DestructionSystemV2.md Â§5.G) â€” owns + ticks
    // physicalize'd slabs from apply_damage's coherent path. Deps set lazily at first use.
    Core::CoherentFragmentManager coherentFragmentManager;

    // Items: world props + held-in-hand presentation + declarative effects
    std::unique_ptr<Core::ItemPropManager> itemPropManager;
    std::unique_ptr<Core::ItemEffectSystem> itemEffectSystem;
    std::string m_heldItemId;            // item currently shown in the player's hand
    bool m_ambientVfxBound = false;      // game.json "ambient_vfx" bound to the renderer (once)
    std::string m_refusedHoldItem;       // selected but its weapon `requires` refuses this player (reported once)
    std::string m_heldKinId;             // kinematic group id of the held visual
    int         m_heldAnchorId = -1;     // invisible grip-bone attachment id
    std::optional<glm::vec3> m_heldSecondGrip;   // H1: the other hand's grip point (template frame); none = one hand
    // H2 (docs/HandAttachments.md): the player's off-hand item (an inventory item id, "" = none),
    // its drawn holder, why it is not drawn ("" = it is), and the item whose grip factors are applied.
    std::string m_playerOffHandItem;
    std::unique_ptr<Core::CharacterHeldItem> m_playerOffHand;
    std::string m_playerOffRefused;
    std::string m_playerOffApplied;
    Core::HeldHands::StrikeAlternator m_playerStrikeHands;   // H3: alternates main/off-hand swings
    std::string playerOffHandRefusal() const;   // the H2 rule for the player, now
    nlohmann::json playerHandsJson() const;     // readback: {main:{item,bone}, off:{item,equipped,bone,refused?}}
    bool        m_heldComboInit = false; // attack combo initialized for the boot-state hand
    void updateHeldItem();               // per-frame: sync held visual with selected hotbar slot
    void dropHeldItem();                 // drop one of the selected item as a world prop

    // Called from the player's melee hit-frame when an axe is equipped: find the
    // tree voxel the swing lands on, accumulate chop progress, spawn wood-chip
    // + sound feedback, and (via ChopManager) fire onTreeFelled when the tree is
    // chopped through. Changes no voxels â€” see m_chopManager / ChopManager.h.
    // Blade-contact chop: computes the held axe head's world position and bites
    // the wood it touches (kerf carve + feedback). Called EVERY FRAME during a
    // swing (contact decides the moment, not a clip fraction); returns true when
    // a bite registered so the caller latches one-bite-per-swing.
    bool tryAxeChopOnHitFrame(const Core::ItemDefinition* heldDef, float yaw);
    bool m_swingBiteDone = false;   // one bite per swing latch

    // Held weapons for combat NPCs â€” same template + grip orientation as the
    // player's held item, but driven per-NPC from CombatBehavior::getWeaponId().
    // What each NPC holds (combat weapon, else a carried item such as a torch), with its
    // effects - the engine class the shipped game uses too (Core::NpcHeldItems).
    std::unique_ptr<Core::NpcHeldItems> m_npcHeldItems;
    void updateNpcHeldItems();           // per-frame: m_npcHeldItems->update

    // Story Engine
    std::unique_ptr<Story::StoryEngine> storyEngine;
    // Shared agent driving Guided/Autonomous NPCs (StoryDrivenBehavior). One instance for all.
    std::unique_ptr<Story::RuleBasedCharacterAgent> m_characterAgent;

    // Dialogue System
    std::unique_ptr<UI::DialogueSystem> dialogueSystem;
    std::unique_ptr<UI::SpeechBubbleManager> speechBubbleManager;
    std::unique_ptr<UI::DialogueTree> m_apiDialogueTree; // Keeps API-started dialogue trees alive

    // Entities â€” the unique_ptrs own the objects; the raw pointers below are
    // non-owning observers. If you add a new raw pointer here, you MUST also
    // null it in resetEditorScene() BEFORE entities.clear(), otherwise the
    // main loop will dereference a dangling pointer after a File > Open switch.
    std::vector<std::unique_ptr<Scene::Entity>> entities;
    Scene::AnimatedVoxelCharacter* animatedCharacter = nullptr;

    // Spawn recipes for RUNTIME-spawned entities (spawn_entity), keyed by uuid, so they
    // persist across save/reload with the same stable id. Authored NPCs/player come from
    // game.json and are NOT tracked here. Positions refreshed from the live entity at save.
    std::unordered_map<std::string, Core::RuntimeEntity> m_runtimeEntities;

    // Shared input->character->camera driver for the animated character (same
    // path the standalone games use). The active rig is derived from CameraMode
    // (V toggle) unless gameplayRigOverride_ names one explicitly (set by the
    // Camera panel or the set_camera MCP tool â€” e.g. "overhead"/"isometric");
    // pressing V clears the override. See docs/CameraControlSystem.md.
    Core::GameplayCameraController cameraCtl_;
    // Authored camera beats (set_camera_pose / release_camera trigger actions, shared Core::HostActions): while
    // active the camera is parked at the pose and the gameplay rig is skipped. The pre-pose projection is restored on
    // release.
    bool m_authoredCameraActive = false;
    Core::HostActions::CameraPose m_authoredCamera;
    Graphics::ProjectionMode m_preAuthoredProjection = Graphics::ProjectionMode::Perspective;
    float m_preAuthoredZoom = 45.0f;
    float m_preAuthoredOrthoHalfHeight = 10.0f;
    nlohmann::json m_lastCameraValidation;
    // set_world_overlays_visible: hides speech bubbles and interaction prompts for camera beats (not the HUD).
    bool m_worldOverlaysVisible = true;
    void releaseAuthoredCamera();
    // game.json "camera" (mode + rig knobs) and the rig it was last applied to (see the Camera Sync block).
    nlohmann::json m_gameCameraDefinition = nlohmann::json::object();
    /// set_camera control_scheme: wins over game.json camera.controlScheme until the next definition load
    /// (EndarSpire2 2026-12-26: the per-frame game.json re-apply undid the API's scheme one frame later).
    std::string m_controlSchemeOverride;
    std::string m_deathPolicy = "respawn";   // game.json player.deathPolicy: respawn | game_over | script
    const Graphics::CameraRig* m_configuredGameRig = nullptr;
    bool m_pendingResume = false;        // pause overlay Resume, applied after the UI input pass
    int m_pendingPauseSettings = 0;      // pause Settings: 1 = open the settings screen, -1 = Back to the pause menu
    void showPauseOverlay();             // the pause menu (game UI) with this host's actions
    void queueWorldOverlayLabels();      // bubbles + interact prompt as UISystem world labels
    bool m_gameLookEngaged = false;      // fps look captures only after a real click into the viewport (feedback 2026-12-20)
    bool m_gameLookButtonsDown = false;  // real mouse buttons last frame (edge detect)
    void setGameLookEngaged(bool engaged);  // also locks / frees the OS cursor
    bool m_mmoInteractBinding = false;   // Interact moved E -> F for the WoW scheme (its Q/E strafe)
public:
    /// "[E] " / "[F] ": the key Interact is bound to, for prompts.
    std::string interactKeyLabel() const {
        return inputManager && inputManager->getActionKey("Interact") == GLFW_KEY_F ? "[F] " : "[E] ";
    }
private:
    std::string gameplayRigOverride_;

    // Player health & respawn
    Core::HealthComponent playerHealth{100.0f};
    Core::RespawnSystem respawnSystem;
    Core::MusicPlaylist musicPlaylist;
    Core::PlayerProfile playerProfile;
    Core::ObjectiveTracker objectiveTracker;

    enum class ControlTarget {
        AnimatedCharacter
    };
    ControlTarget currentControlTarget = ControlTarget::AnimatedCharacter;

    // ============================================================================
    // APPLICATION STATE
    // ============================================================================
    bool isRunning;

    // Frame timing
    float deltaTime;
    int frameCount;
    
    // Cached matrices for performance (used by RenderCoordinator)
    glm::mat4 cachedViewMatrix;
    glm::mat4 cachedProjectionMatrix;
    bool projectionMatrixNeedsUpdate = true;
    
    // Camera state for velocity calculation
    glm::vec3 lastCameraPos = glm::vec3(0.0f);

    // Frame profiling timing
    std::chrono::high_resolution_clock::time_point frameStartTime;
    std::chrono::high_resolution_clock::time_point cpuStartTime;
    double lastFrameTime;
    double fpsTimer;

    // Game state
    EditorMode m_editorMode = EditorMode::Edit;
    bool gamePaused = false;
    // The end-of-game screen a trigger put up in the editor ("victory" | "credits" | "game_over"; empty = none):
    // the same data-driven UISystem screens the standalone shows (feedback 2026-12-19: show_victory drew nothing).
    std::string m_editorGameScreen;
    void showEditorGameScreen(const std::string& name, const std::string& title, const std::string& trigger);
    void closeEditorGameScreen();
    struct PendingGameScreen { std::string name, title, trigger; };
    std::optional<PendingGameScreen> m_pendingGameScreen;   // a button's swap, applied at the start of the next frame
    bool m_pendingGameScreenClose = false;
    // The blocking story / tutorial card a show_narrative / show_tutorial action put up (HostActions::narrativeCard):
    // drawn by the standalone's own "narrative" screen; Enter / Space / its button acknowledge it.
    nlohmann::json m_narrativeCard;
    bool m_pendingNarrativeClose = false;
    // The party-selection screen a show_party_selection action put up (HostActions::partySelectionCard). The pick runs on
    // the next frame (never inside the widget callback): -2 = none pending, -1 = cancelled, >= 0 = the chosen row.
    nlohmann::json m_partySelectCard;
    // Equipment screen (feedback EndarSpire2 2026-12-30): core/EquipmentScreen.h + UI::registerEquipmentHud. The
    // player's armour slots live here; the hands stay the hotbar selection and m_playerOffHandItem.
    std::unique_ptr<Core::EquipmentScreen> m_equipmentScreen;
    std::unique_ptr<Core::EquipmentSlots> m_playerArmor;
    nlohmann::json showEquipmentScreen(const nlohmann::json& a, const std::string& trigger);
    int m_pendingPartyPick = -2;
    bool m_partySelectKeyHeld = false;
    void closePartySelection(int pick);
    bool m_narrativeKeyHeld = false;
    void closeNarrativeCard();
    float m_playtimeSeconds = 0.0f;  // unpaused gameplay time ({{playtime}} in menus)

    // Performance overlay
    bool showPerformanceOverlay = false;
    bool showScriptingConsole = false;
    bool showCharacterCustomizer = false;
    std::string customizerSelectedNPC;
    void renderCharacterCustomizer();

    bool showInteractionTuner = false;
    std::string tunerSelectedTemplate;
    void renderInteractionTuner();

    // Template Spawner panel
    bool showTemplateSpawner = false;
    float spawnerPos[3] = {0.0f, 20.0f, 0.0f};
    int spawnerRotation = 0;
    int spawnerTemplateIdx = 0;
    void renderTemplateSpawner();

    // Click Actions panel
    bool showClickActions = false;
    void renderClickActions();

    // Item Equipper panel â€” GUI equip/give/spawn for registered items
    bool showItemEquipper = false;
    // `POST /api/debug/editor_panels {"tool_panels": false}`: hides EVERY floating ImGui tool
    // panel over the viewport (customizer, tuner, spawner, click actions, spell caster, item
    // equipper) for reference captures. The individual show* flags are untouched, so restoring
    // brings back exactly what was open.
    bool m_hideToolPanels = false;
    char m_itemFilter[64] = {0};
    bool m_itemHoldableOnly = true;
    void renderItemEquipper();

    // Spell Caster panel + state
    bool  showSpellCaster    = false;
    bool  m_spellModeEnabled = false;
    int   m_spellTypeIndex   = 0;
    // Why GPU debris is off (empty = running). Echoed by /api/debug/gpu_physics.
    std::string m_gpuDebrisDisabledReason;
    float m_spellPower       = 500.0f;  // -> DamageSystem blast energy
    float m_spellRadius      = 4.0f;    // -> DamageSystem blast radius
    void renderSpellCaster();
    // Impact-timed destruction: damage is deferred so the wall breaks roughly when
    // the projectile arrives, rather than instantly on click.
    struct PendingSpellHit { float delay; glm::vec3 center; float radius; float energy; };
    std::vector<PendingSpellHit> m_pendingSpellHits;
    void updatePendingSpellHits(float dt);

    // Debug system
    // Debug flags moved to InputController
    
    // New chunk-level frustum culling
    Utils::Frustum cameraFrustum;
    // Render distance configuration - two-tier system.
    //
    // âš ï¸ THIS IS THE ONE THAT ACTUALLY GOVERNS IN THE EDITOR. EngineConfig::maxChunkRenderDistance,
    // WorldInitializer::maxChunkRenderDistance and GameSettings::renderDistance all exist and none
    // of them feed this path â€” Application owns its own copy and pushes it to RenderCoordinator at
    // startup (Application.cpp:349). Changing those three and expecting the editor to follow is a
    // trap; it cost a whole measurement session on 2026-08-01, where a 192-unit far plane clipped
    // every far-terrain tile past 192u and the resulting "far terrain draws almost nothing" reading
    // was misdiagnosed as a regression in far terrain itself. It was the far plane.
    //
    // maxChunkRenderDistance IS the projection far plane
    // (RenderCoordinator: getProjectionMatrix(aspect, 0.1f, maxChunkRenderDistance)), so it must
    // reach past the outermost far tier or that tier is invisible no matter how it is configured.
    // It bounds only what ALREADY-RESIDENT chunks are culled to â€” residency is
    // ChunkManager::loadDistance â€” so raising it does NOT add near-field chunk cost.
    // Measured at 4096 on LodTest (Release): far terrain 9 -> 57 tiles drawn, 17k -> 71.6k
    // triangles, terrain to the horizon, 319 FPS.
    float maxChunkRenderDistance = 4096.0f; // Frustum culling distance == projection far plane
    float chunkInclusionDistance = 6144.0f; // Chunk inclusion bound (kept at the 1.5x the setters use)
    void updateCameraFrustum(const glm::mat4& viewMatrix, const glm::mat4& projectionMatrix);
    std::vector<uint32_t> getVisibleChunks();
    std::vector<uint32_t> getVisibleChunksOptimized(); // Spatial query version for large worlds
    
    // Render distance controls
    float getRenderDistance() const { return maxChunkRenderDistance; }
    float getChunkInclusionDistance() const { return chunkInclusionDistance; }
    void setRenderDistance(float distance);
    void setChunkInclusionDistance(float distance);

    // Main loop
    void update(float deltaTime);
    void render();
    void renderImGui();
    void handleInput();
    void spawnTestDynamicSubcube();  // Spawn a test dynamic subcube above the chunks
    void placeNewCube();            // Place a new cube adjacent to the hovered cube face
    void processAPICommands();       // Process pending HTTP API commands
    // Domain command registrations (CommandRegistry-based, replacing if-chain branches one
    // domain at a time). Called once during init.
    void registerWaterCommands();
    void registerMatSimCommands();       // matsim_*: the MatSim lab (docs/MaterialSimPlan.md)
    void registerSettlementCommands();   // build_settlement: compose a settlement (subdivide+populate+build each)
    void registerWorldForgeCommands();   // worldforge_*: world-scale plan preview/apply/status/map (docs/WorldForge.md)
    void registerDoorCommands();
    /// (Re)load game.json "containers": drops the previous containers and their interaction fixtures first, so a
    /// reload never doubles them. Returns how many were registered.
    int loadContainers(const nlohmann::json& gameDef);
    int loadWorldCollections(const nlohmann::json& def);   // lights, emitters, VFX, fixtures, containers, camera
    bool m_sceneInventorySeeded = false;
    Core::GameSettings m_menuSettings;      // a menu scene's settings widgets (<project>/settings.json)
    bool m_loadingScreenShown = false;
    nlohmann::json m_settingDefaults = nlohmann::json::object();   // game.json "settingDefaults": the game's own options' defaults
    bool m_autoPauseSpellbookWasOpen = false;   // edge detection for the action_menu auto-pause rule
    std::string m_autoPauseLastTarget;          // ... and for target_selected      // the "loading:*" screen of a loading_screen transition is up
    bool m_menuSettingsLoaded = false;
    void bindMenuSettings(UI::MenuActions& acts);
    /// <project>/settings.json controls.keybindings -> the InputManager action map (both project-open paths).
    /// The player's shadows / grass / swapMouseButtons settings, applied live (shared keys with packaged games).
    void applyPlayerDisplaySettings(const Core::GameSettings& s);
    void applyProjectKeybindings(const std::string& projectDir);
    /// A "scenes" definition: manifest + HUD + session, then (re)enter its start scene. Used by both
    /// load_game_definition and the destructive reload (which used to hand it to the single-world loader).
    nlohmann::json loadMultiSceneDefinition(const nlohmann::json& def);
    std::string m_pendingMainMenuScene;   // pause menu "Main Menu" -> this menu scene, next frame   // a multi-scene session applied its first world scene's inventory
    void seedPlayerInventory(const nlohmann::json& player);
    nlohmann::json usePlayerItem(const std::string& itemId);   // core/ItemUse.h: UseItem key + use_item API
    Core::ItemUseCooldowns m_itemUseCooldowns;
    bool m_useItemKeyDown = false;
    // Player teleport watch (EndarSpire2 2027-01-02: the player ended up back at the scene spawn after a fight with
    // no event saying why). A jump of more than 2.5 m in one frame emits "player_teleported" naming the last API
    // command and the last trigger action, so whatever moved it is on record.
    glm::vec3 m_teleportWatchPos{0.0f};
    const void* m_teleportWatchBody = nullptr;
    std::string m_lastApiCommand;
    std::string m_lastTriggerAction;
    // The player inventory screen (UISystem "hud_inventory", provider inventory.open): Tab / ToggleInventory or the
    // inventory_screen API. Packaged games keep it in their ScreenState::Inventory.
    bool m_inventoryScreenOpen = false;
    bool m_inventoryKeyDown = false;
    bool m_spellbookOpen = false;      // ToggleAbilities (P): spellbook.visible, as packaged games publish it
    bool m_abilitiesKeyDown = false;
    bool m_journalOpen = false;        // ToggleJournal (L): journal.visible, as packaged games publish it
    bool m_journalKeyDown = false;
    bool m_characterKeyDown = false;   // ToggleCharacter (C) edge guard
    // The player's progression (game.json "progression"; Core::PlayerProgression, shared with packaged games).
    Core::CharacterSheet m_playerSheet;
    bool m_progressionAutoLevel = true;
    void emitProgressionEvents(const std::vector<std::pair<std::string, nlohmann::json>>& ev);
    // Save slots (core/SaveSlots.h): a slot saved in another scene loads once that scene is ready; a menu that deleted a
    // slot is rebuilt the next frame (outside the widget callback) to refresh its {{save.*}} text.
    std::string m_pendingSlotLoad;
    std::unique_ptr<Core::SceneDefinition> m_pendingMenuReload;
    std::function<void(const Core::SceneDefinition&)> m_menuSceneLoadedHook;
    nlohmann::json runGameStateCommand(const std::string& action, const nlohmann::json& params);
    void startMultiSceneSession(const nlohmann::json& rootDef, const Core::SceneManifest& manifest);
    void registerLightCommands();
    void registerSnapshotCommands();
    void registerProfilingCommands();
    void registerEffectsCommands();
    void registerEnvAudioCommands();
    void registerCameraCommands();
    void registerStoryCommands();
    bool dispatchAnimationAPICommand(const Phyxel::Core::APICommand& cmd, nlohmann::json& response);
    bool dispatchDebugAPICommand(const Phyxel::Core::APICommand& cmd, nlohmann::json& response);
    bool dispatchItemAPICommand(const Phyxel::Core::APICommand& cmd, nlohmann::json& response);
    void autoLoadGameDefinition();   // Auto-load game.json if present
    // The no-project launcher must become usable before the global template
    // library is parsed. Project/asset modes call this before loading content.
    void ensureTemplateLibraryLoaded(bool loadIfMissing = true);
    bool m_templateLibraryLoaded = false;
    bool m_templateInteractionsRegistered = false;
    void setupGameHud(const nlohmann::json& gameDef);  // Load game.json "hud" into the UISystem + register data bindings (docs/HudSystem.md)
    void applyFarTerrainConfig(const nlohmann::json& gameDef);  // world.renderDistance + world.farTerrain (docs/CameraRelativeRendering.md, FarRepresentationProviders.md)
    Core::GameSubsystems buildGameSubsystems(); // Build subsystems struct for GameDefinitionLoader
    void initializeSceneManager();   // Wire SceneCallbacks and configure SceneManager
    // Keep the SceneManager's GameSubsystems pointers current (refreshed each frame
    // before pumping transitions â€” systems can be recreated across project loads).
    void refreshSceneSubsystems();
    void renderScenePanel();         // Dockable ImGui panel for scene management

    // Ray-AABB intersection utility
    bool rayAABBIntersect(const glm::vec3& rayOrigin, const glm::vec3& rayDir, 
                         const glm::vec3& aabbMin, const glm::vec3& aabbMax, 
                         float& distance) const;

    // Utility methods
    void debugCoordinateSystem(); // Debug coordinate conversion and physics positioning
    
    // Color utility methods
    glm::vec3 calculateLighterColor(const glm::vec3& originalColor) const;
    
    // Initialization state
    bool m_initialized = false;
    void renderPerformanceOverlay();

    // Project launcher
    std::unique_ptr<ProjectLauncher> projectLauncher_;
    bool launcherActive_ = false;
    void onLauncherResult(const LauncherResult& result);
    void applyProjectSelection(const std::string& projectPath);

    // Main menu bar
    void renderMainMenuBar();
    void renderStatusBar();
    void renderMaterialHotbar();
    void openFileDialog();             // Show native file open dialog
    void openProjectDialog();          // Show native folder picker to open a project
    void switchToEditorMode(const std::string& filePath); // Detect type & switch mode
    void resetEditorScene();           // Clean up current editor scene state
    std::string m_pendingOpenFile;     // Deferred file open (processed at frame start, not mid-render)
    std::string m_pendingOpenProject;  // Deferred project open (processed at frame start)
    bool m_projectCtrlSPrev = false;   // Edge-detect Ctrl+S for project-mode world save

    // New creation dialogs
    bool m_showNewProjectPopup = false;        // Show the "New Project" name popup
    char m_newProjectNameBuf[256] = {};         // Name buffer for new project popup
    std::string m_newProjectError;              // Validation error message
    std::string m_pendingNewObject;             // Deferred: path for new .voxel to create
    std::string m_pendingNewAnim;               // Deferred: path for new .anim to create
    void newObjectDialog();                     // Show native save dialog for new .voxel
    void newAnimDialog();                       // Show native save dialog for new .anim

    // ============================================================================
    // ASSET EDITOR MODE  (--asset-editor <file>)
    // ============================================================================
    bool m_assetEditorMode = false;
    std::string m_assetEditorFile;                          // Full path to the .voxel template being edited
    glm::ivec3 m_assetTemplateOrigin{13, 16, 13};
    nlohmann::json m_assetEditorLastSpawn;   // D3-core part 3
    std::string m_assetEditorFineKinId;      // a fine (# grid 27/81) item shown as one kinematic group
    nlohmann::json saveAssetTemplateGrid8();          // World position where the template is placed
    std::string m_assetEditorMaterial{"Wood"};              // Currently selected placement material
    bool m_assetRefCharVisible = false;                     // Whether the humanoid reference char is spawned
    Scene::AnimatedVoxelCharacter* m_assetRefChar = nullptr;// Non-owning pointer into entities list
    bool m_assetEditorHPrev = false;                        // Edge-detect H key
    bool m_assetEditorCtrlSPrev = false;                    // Edge-detect Ctrl+S

public:
    void setAssetEditorFile(const std::string& path) {
        m_assetEditorMode = true;
        m_assetEditorFile = path;
    }

    void setAnimEditorFile(const std::string& path) {
        m_animEditorMode = true;
        m_animEditorFile = path;
    }

    void setInteractionEditorFile(const std::string& assetPath, const std::string& charPath = "") {
        m_interactionEditorMode = true;
        m_interactionEditorFile = assetPath;
        m_interactionEditorCharFile = charPath;
    }

    void setApiPortOverride(int port) {
        m_apiPortOverride = port;
    }

private:
    void initAssetEditorScene();
    void renderAssetEditorUI();
    void saveAssetTemplate();

    // ============================================================================
    // ANIM EDITOR MODE  (--anim-editor <file>)
    // ============================================================================
    bool m_animEditorMode = false;
    int m_apiPortOverride = -1;                             // --port override (0 = use engine.json default)
    std::string m_animEditorFile;                           // Full path to the .anim file being edited
    Scene::AnimatedVoxelCharacter* m_animEditorChar = nullptr; // Non-owning pointer into entities list
    int m_animEditorSelectedBone = -1;                     // Currently selected bone index in MODEL list
    // Per-bone scale overrides (boneId -> scale factor, default 1.0)
    std::map<int, float> m_animEditorBoneScale;
    // Body bones to show in the editor (filtered from full skeleton)
    std::vector<std::pair<int,std::string>> m_animEditorBodyBones; // {boneId, boneName}
    int m_animEditorAnimIdx = 0;                           // Currently previewing animation index
    bool m_animEditorCtrlSPrev = false;                    // Edge-detect Ctrl+S
    int m_animEditorRenamingIdx = -1;                      // Index of clip being renamed (-1 = none)
    char m_animEditorRenameBuffer[128] = {};               // ImGui InputText buffer for rename
    float m_animEditorCharPos[3] = {16.0f, 16.0f, 16.0f}; // InputFloat3 buffer for char position UI
    float m_animEditorStartOffset[3] = {0.0f, 0.0f, 0.0f}; // Offset added to dest when testing clips

    void initAnimEditorScene();
    void renderAnimEditorUI();
    void saveAnimModel();
    void renameAnimationInFile(const std::string& oldName, const std::string& newName);

    // ---- Clip Parameter Tuner ----
    struct AnimClipMeta {
        bool  warpEnabled      = false;
        float authoredFallDist = 0.667f;
        float takeoffEnd       = 0.1f;
        float contactFrame     = 0.85f;
        float warpScaleMin     = 0.4f;
        float warpScaleMax     = 2.5f;
        float hitFrameFraction = 0.4f;
        bool  interruptible    = false;
        float interruptAfter   = 0.5f;
        bool  footIKEnabled    = true;   // apply foot IK (terrain planting) during this clip
        float stairStepHeight   = 0.0f;  // world-units to descend per play (0 = disabled)
        float stairStepDepth    = 0.0f;  // world-units of forward travel per play
        float contactFrame1     = 0.0f;  // normalized time (0-1) when first foot contacts step 1
        float contactFrame2     = 0.0f;  // normalized time (0-1) when second foot contacts step 2
        std::string clipType;            // "locomotion"|"jump"|"stair"|"combat"|"transition" (empty = auto)
        // Foot planting IK â€” how far above a surface the foot can be before IK activates,
        // and how much the pelvis can shift to help the legs reach the IK target.
        // Defaults match 1 microcube (0.111 = 1/9) for subtle correction on flat terrain.
        // Stair clips typically need larger values (e.g. 0.333 / 0.222).
        float footIKSurfaceReach = 0.111f;
        float footIKBodyRange    = 0.111f;
    };
    // Live-edited metadata indexed by clip name; populated on scene init, saved on Ctrl+S
    std::map<std::string, AnimClipMeta> m_animClipMeta;

    // Wizard step-through tuner state
    bool  m_animTunerWizard      = false;  // wizard mode active
    int   m_animTunerStep        = 0;      // which parameter step (0-based)
    bool  m_animTunerDirty       = false;  // unsaved changes exist
    // Drop-test anchors (used in authoredFallDist wizard step)
    float m_tunerLandingY        = 16.0f; // world Y where character should land
    float m_tunerLaunchY         = 17.0f; // world Y from which character is dropped
    // Warp preview test height (used by "Test at Height" in playback controls)
    float m_warpTestHeight       = 1.0f;  // fall distance to simulate
    // One-shot play: auto-pause when animation reaches the end
    bool  m_animEditorPlayOnce   = false;
    float m_animEditorPrevProgress = 0.0f; // previous frame's progress (loop-wrap detection)
    bool  m_stairTestActive      = false;  // true while a Test Step Down preview is running
    glm::vec3 m_stairTestReturnPos{0.0f}; // position to restore when the test completes
    float m_stairTestSpeed       = 0.25f; // playback speed for Test Step Down (1=normal)
    float m_stairTestYOffset     = -1.0f; // Y raise before test (-1 = use stairStepHeight)
    float m_stairTestZOffset     = -1.0f; // forward setback before test (-1 = use stairStepDepth)

    void renderClipParameterTuner();           // renders the Clip Settings panel
    void animTunerReplayCurrentClip();         // replays selected clip for visual feedback
    void loadAnimClipMetaFromFile(const std::string& animFile); // parse # clip_meta: comments
    static std::string autoDetectClipType(const std::string& clipName); // infer type from clip name
    void saveAnimClipMetaToFile(const std::string& animFile,
                                std::vector<std::string>& fileLines); // write # clip_meta: lines

    // ============================================================================
    // INTERACTION EDITOR MODE  (--interaction-editor <file> [--character <file>])
    // ============================================================================
    enum class InteractionPreviewState {
        None,           // Character standing idle
        SittingDown,    // sitAt() called, playing sit-down anim
        SittingIdle,    // Seated idle loop (manual or auto-wait)
        StandingUp,     // standUp() called, playing stand-up anim
        AutoIdle        // Auto-preview: waiting in seated idle before auto stand-up
    };

    bool m_interactionEditorMode = false;
    std::string m_interactionEditorFile;                   // Full path to the .voxel template
    std::string m_interactionEditorCharFile;               // Optional .anim path (default: humanoid.anim)
    glm::ivec3 m_ieAssetOrigin{13, 16, 13};               // Where the asset is placed
    Scene::AnimatedVoxelCharacter* m_ieChar = nullptr;     // Non-owning pointer into entities list
    int m_ieSelectedPoint = 0;                             // Currently selected interaction point index
    InteractionPreviewState m_iePreviewState = InteractionPreviewState::None;
    bool m_ieAutoPreview = false;                          // True when auto-preview (sitâ†’waitâ†’stand)
    float m_ieAutoTimer = 0.0f;                            // Timer for auto-preview idle wait
    bool m_ieCtrlSPrev = false;                            // Edge-detect Ctrl+S
    glm::vec3 m_ieCharRestPos{17.0f, 16.0f, 13.0f};       // Stand position for character when not previewing

    // Material palette (same as asset editor)
    std::string m_ieMaterial{"Wood"};                      // Currently selected placement material

    // Interaction point editing
    char m_ieNewPointId[64] = {};                          // Buffer for new point ID input
    char m_ieNewGroupBuf[64] = {};                         // Buffer for adding new supported group

    // Character modification (bone scales + archetype)
    std::vector<std::pair<int,std::string>> m_ieBodyBones; // {boneId, boneName} for bone scale sliders
    std::map<int, float> m_ieBoneScale;                    // Per-bone scale overrides
    int m_ieSelectedBone = -1;                             // Currently selected bone index
    char m_ieArchetypeBuf[64] = {};                        // ImGui InputText buffer for archetype rename
    std::string m_ieProfileArchetype;                      // Currently loaded profile archetype (may differ from character's)

    void initInteractionEditorScene();
    void renderInteractionEditorUI();
    void ieStartPreview(bool autoPlay);
    void ieStopPreview();
    void ieSaveAnimModel();                                // Save modified bone scales to .anim file
    void ieSaveAssetTemplate();                            // Save full .voxel (voxels + interaction defs)

    // ============================================================================
    // DOCKING / VIEWPORT  (editor DockSpace infrastructure)
    // ============================================================================
    VkDescriptorSet m_viewportTextureId = VK_NULL_HANDLE;  // ImGui texture for 3D viewport
    VkImageView m_viewportLastImageView = VK_NULL_HANDLE;  // Track for reregistration on resize
    bool m_dockLayoutInitialized = false;                  // Whether default layout has been set up
    bool m_viewportHovered = false;                        // Whether mouse is over the Viewport window
    bool m_viewportFocused = false;                        // Whether the Viewport window has input focus
    float m_viewportPosX = 0.0f, m_viewportPosY = 0.0f;   // Viewport content top-left in window coords
    float m_viewportSizeW = 1.0f, m_viewportSizeH = 1.0f; // Viewport content size in pixels
    void renderDockableViewport();                         // Render the 3D viewport as an ImGui window
    void setupDefaultDockLayout(unsigned int dockSpaceId); // Set up initial dock layout

    std::unique_ptr<Editor::PropertiesPanel> m_propertiesPanel; // Dockable properties inspector
    bool m_showProperties = true;

    std::unique_ptr<Editor::WorldOutlinerPanel> m_worldOutliner; // Dockable world outliner
    bool m_showWorldOutliner = true;

    std::unique_ptr<Editor::CameraPanel> m_cameraPanel;        // Dockable camera management
    bool m_showCameraPanel = false;
    std::unique_ptr<Editor::FloraPanel> m_floraPanel;          // TreeSystemPlan phase 5: plants, stand age, growth
    bool m_showFloraPanel = false;

    // Bestiary Hall: every creature rig staged at once, labelled in-world, and
    // driveable clip-by-clip. Selection ghosts every OTHER creature (see
    // BestiaryHall.h) so the chosen one is unambiguous at any distance.
    Editor::BestiaryHall                 m_bestiaryHall;
    std::unique_ptr<Editor::BestiaryPanel> m_bestiaryPanel;
    bool m_showBestiaryPanel = false;
    bool m_showBestiaryNameplates = true;

    // World Map panel (WorldForge minimap rendered in-engine): texture + the window it
    // covers (for the hoverâ†’world-coordinate readout). Refresh-driven, never per frame.
    // Per-frame jitter trace (see the update-loop recorder + the "frame_trace" command).
    struct FrameTraceSample {
        uint64_t frame = 0;
        glm::vec3 charPos{0.0f};
        glm::vec3 partPos{0.0f};   // first active ragdoll part (a render input)
        glm::vec3 camPos{0.0f};
        float camYaw = 0.0f;
        float dtMs = 0.0f;   // frame delta in ms - hitch spikes make orbits snap
        // WaterCore D9 (the fps swings after a splash): where each frame's time went
        float apiMs = 0.0f;          // the API drain at the top of this frame (commands run on the main thread)
        float waterMs = 0.0f;        // the editor's water block this frame (m_waterCpu.total)
        float waterUpdateMs = 0.0f;  // of which the manager's update (m_waterCpu.update)
        float gpuMs = -1.0f;         // the GPU's whole command buffer, the last RESOLVED frame (a few frames behind)
    };
    static constexpr size_t kFrameTraceLen = 8192;   // D9: ~20 s at 400 fps (was 240)
    float m_frameApiMs = 0.0f;   // D9: this frame's API drain
    std::array<FrameTraceSample, kFrameTraceLen> m_frameTrace{};
    uint64_t m_frameTraceCounter = 0;

    bool m_showWorldMapPanel = false;
    bool m_showRoomPatchPanel = false;
    bool m_worldMapTried = false;        // gates auto-render to once; failures need Refresh
    void* m_worldMapTex = nullptr;
    int m_worldMapZoom = 0;              // 0 = region, 1 = 4x on camera, 2 = 16x on camera
    float m_worldMapX0 = 0.0f, m_worldMapZ0 = 0.0f, m_worldMapSize = 1.0f;
    // Fill `img` (px*px RGB) with the biome/water/road/site map for the given world
    // window â€” the SAME renderer the worldforge_minimap API serves. False + *err when the
    // world has no hydrology bake.
    bool renderWorldMapImage(int px, float cx, float cz, float radius,
                             std::vector<unsigned char>& img, std::string* err);
    void refreshWorldMapTexture();
    void renderWorldMapPanel();
    void renderRoomPatchPanel();

    std::unique_ptr<Editor::TextureEditorPanel> m_textureEditor; // Dockable texture pixel editor
    bool m_showTextureEditor = false;
    bool m_needsLayoutReset = false;

    bool m_showScenePanel = true;          // Dockable scene management panel
    bool showAnimatedCharPanel = false;    // Animated character inspector panel

    std::unique_ptr<Editor::MenuEditorPanel> m_menuEditorPanel; // Menu scene canvas editor
    bool m_showMenuEditor = false;         // Visible when active scene is type "menu"

    bool m_showGameMenuPreview = false;    // Show full-screen menu preview in editor

#ifdef _WIN32
    std::unique_ptr<Editor::TerminalPanel> m_terminalPanel; // Dockable terminal emulator
    bool m_showTerminal = true;
#endif
};

} // namespace Phyxel
