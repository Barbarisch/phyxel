#pragma once

#include "core/SceneDefinition.h"
#include "core/GameDefinitionLoader.h"
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <memory>

namespace Phyxel {
namespace Core {

/// State of the SceneManager's transition state machine.
enum class SceneState {
    Idle,           ///< No scene loaded or steady state with active scene
    Unloading,      ///< Currently unloading the active scene
    Loading,        ///< Currently loading the target scene
    Ready           ///< Scene loaded and running
};

/// Callbacks that the SceneManager uses to communicate with the host
/// (Application or standalone game). These decouple the SceneManager
/// from editor-specific state like the entity vector and player pointer.
struct SceneTransitionResult;

struct SceneCallbacks {
    /// Called during unload to clear all application-owned entities.
    /// Should clear entity vectors, null player pointers, etc.
    std::function<void()> clearEntities;

    /// Called during unload to end any active dialogue.
    std::function<void()> endDialogue;

    /// Called during unload to remove all NPCs.
    std::function<void()> clearNPCs;

    /// Called during unload to clear scene-local story characters
    /// (but NOT global arcs or world state).
    std::function<void()> clearSceneStoryCharacters;

    /// Called during unload to reset lighting/day-night to defaults.
    std::function<void()> resetLighting;

    /// Called during unload to stop and clear music playlist.
    std::function<void()> clearMusic;

    /// Called during unload to clear objectives.
    std::function<void()> clearObjectives;

    /// Called when the loading screen should be shown/hidden.
    std::function<void(bool show, const std::string& sceneName)> setLoadingScreen;

    /// Called after loading completes to rebuild navigation grids.
    std::function<void()> rebuildNavGrid;

    /// Called to execute a Python script by path.
    std::function<void(const std::string& scriptPath)> runScript;

    /// Called when a scene transition completes (for GameCallbacks notification).
    std::function<void(const std::string& sceneId)> onSceneReady;

    /// Called as soon as a transition is accepted, before the old scene unloads
    /// (the runtime drops injected input here so nothing is "held" across scenes).
    std::function<void()> onTransitionBegin;

    /// Called when an accepted transition fails to load its target (the previous scene stays active). The result names
    /// the scenes and the reason; hosts emit `scene_transition_failed` (EndarSpire2 2026-12-27: a transition API call
    /// said success and the game silently stayed on the menu).
    std::function<void(const SceneTransitionResult& result)> onTransitionFailed;

    /// Called when a Menu-type scene has been activated.
    /// The host uses this to build and show the menu UI from the scene's menuLayout.
    std::function<void(const SceneDefinition& scene)> onMenuSceneLoaded;

    /// Called just before the leaving world's chunks are saved (both load paths): world state kept outside the chunks (the
    /// editor's water core, WaterCore 47) writes itself into them and its records first. Optional.
    std::function<void()> beforeWorldSave;

    /// Called once the new scene's world storage is attached (or failed to attach - then none is): state that belongs to one world
    /// resets and restores the new world's (WaterCore 47). Optional.
    std::function<void()> onWorldStorageChanged;

    /// docs/VoxelFoundationPlan.md D3-scenes: the switched (1/8 m) world across scenes, set by a host whose game boots
    /// switched. Save: the leaving scene's region into its DB (before it disconnects). Load: the arriving scene's
    /// region (after its DB attached) from its definition's "world" (null = the DB's stored chunks). Optional.
    std::function<void()> switchedWorldSave;
    std::function<void(const nlohmann::json& world)> switchedWorldLoad;
};

/// Result of a scene transition attempt.
struct SceneTransitionResult {
    bool success = false;
    std::string error;
    std::string fromScene;
    std::string toScene;
    float transitionTimeMs = 0.0f;
    /// The loaded scene's respawn point: its player.spawnPoint, else where its player starts (as a single-world load
    /// sets it). Hosts apply it to their RespawnSystem on scene-ready (feedback EndarSpire2 2026-12-27).
    bool playerSpawnPointSet = false;
    glm::vec3 playerSpawnPoint{0.0f};
};

// ============================================================================
// SceneManager
//
// Engine-level orchestrator for multi-scene games. Manages the scene registry,
// active scene, and transition lifecycle (unload → loading screen → load).
//
// The StoryEngine and player state (health, inventory, equipment) persist
// across scene transitions. Per-scene state (chunks, entities, NPCs, lights,
// objectives, locations) is destroyed and recreated during transitions.
//
// Lives in EngineRuntime so standalone games can use it too.
// ============================================================================
class SceneManager {
public:
    SceneManager();
    ~SceneManager();

    // ========================================================================
    // Configuration
    // ========================================================================

    /// Load a scene manifest (parsed from game.json with "scenes" key).
    /// Registers all scenes but does not load any yet.
    void loadManifest(const SceneManifest& manifest);

    /// Set the worlds directory for resolving scene database paths.
    void setWorldsDir(const std::string& worldsDir) { worldsDir_ = worldsDir; }

    /// Set the subsystems pointer used for GameDefinitionLoader.
    void setSubsystems(GameSubsystems* subsystems) { subsystems_ = subsystems; }

    /// Set callbacks for host-specific operations.
    void setCallbacks(const SceneCallbacks& callbacks) { callbacks_ = callbacks; }

    // ========================================================================
    // Scene transitions
    // ========================================================================

    /// A host-supplied VETO on scene transitions. Return false to refuse, filling `reason`
    /// for the log line. Every path into a scene change goes through transitionTo -- region
    /// triggers, menu buttons, the test API -- so a guard here holds for all of them, which is
    /// why the refusal lives in the engine and only the POLICY lives in the host.
    /// Ravenmere G-139: a combat move near the farm's west edge walked the player through the
    /// `back_to_town` region mid-fight and the scene changed with the encounter still running.
    using TransitionGuard = std::function<bool(const std::string& sceneId, std::string& reason)>;
    void setTransitionGuard(TransitionGuard g) { transitionGuard_ = std::move(g); }
    bool hasTransitionGuard() const { return static_cast<bool>(transitionGuard_); }

    /// Begin a transition to the named scene. Returns false if the scene ID
    /// is unknown or a transition is already in progress.
    /// reloadIfActive: a transition into the ACTIVE scene rebuilds it (a reloaded game definition whose start scene is
    /// already up, feedback EndarSpire2 2026-12-30) instead of refusing. Why a false return happened: lastTransitionError().
    bool transitionTo(const std::string& sceneId, bool reloadIfActive = false);
    const std::string& lastTransitionError() const { return lastTransitionError_; }

    /// A single-world game that gains scenes at runtime (add_scene, skytest 2026-12-27): its already-loaded world is
    /// recorded as a manifest scene and made ACTIVE without reloading it, so the next transition unloads it like any
    /// scene (entities, NPCs, its region saved) instead of loading on top of it. False when a transition runs or the
    /// scene is not in the manifest.
    bool adoptLoadedScene(const std::string& sceneId);

    /// The world JSON a scene's switched-world load receives: its "world" (or null for a DB-only scene) plus, unless it
    /// streams, "_content_box" = the chunk box of its authored content, so the built region covers its structures /
    /// player / NPCs (VoxFoundWorld::sceneLoad turns it into the boot's content_box).
    static nlohmann::json sceneWorldWithContentBox(const nlohmann::json& definition);
    static nlohmann::json sceneWorldContentBoxOnly(const nlohmann::json& definition);

    /// Load the manifest's start scene. Convenience for initial startup.
    bool loadStartScene();

    /// Drive the transition state machine. Call once per frame.
    void update(float deltaTime);

    // ========================================================================
    // Queries
    // ========================================================================

    /// Current state of the transition state machine.
    SceneState getState() const { return state_; }

    /// True if a transition is in progress (Unloading or Loading).
    bool isTransitioning() const {
        return state_ == SceneState::Unloading || state_ == SceneState::Loading;
    }

    /// ID of the currently active scene (empty if none).
    const std::string& getActiveSceneId() const { return activeSceneId_; }

    /// The active scene definition, or nullptr if none.
    const SceneDefinition* getActiveScene() const;

    /// All registered scene IDs.
    std::vector<std::string> getSceneIds() const;

    /// Find a scene by ID. Returns nullptr if not found.
    const SceneDefinition* findScene(const std::string& id) const;

    /// The loaded manifest.
    const SceneManifest& getManifest() const { return manifest_; }

    /// True if a manifest has been loaded.
    bool hasManifest() const { return !manifest_.scenes.empty(); }

    /// Result of the most recent transition.
    const SceneTransitionResult& getLastTransitionResult() const { return lastResult_; }

    // ========================================================================
    // Runtime scene management
    // ========================================================================

    /// Add a new scene to the manifest at runtime.
    void addScene(const SceneDefinition& scene);

    /// Remove a scene from the manifest. Cannot remove the active scene.
    bool removeScene(const std::string& sceneId);

    /// Get a mutable reference to the manifest for editing.
    SceneManifest& getManifestMutable() { return manifest_; }

    /// Per-scene re-entry data: last player position when leaving a scene.
    struct SceneReentryState {
        bool visited = false;
        float lastPlayerX = 0, lastPlayerY = 0, lastPlayerZ = 0;
    };

    /// Get re-entry state for a scene.
    const SceneReentryState* getReentryState(const std::string& sceneId) const;
    /// G-170: on re-entry the PLAYER spawns where they left. Overrides `def["player"]["position"]`
    /// with the recorded position when the state says the scene was visited; a first visit keeps
    /// the authored entry. Pure, so it is unit-tested without a world.
    static void applyReentryPosition(nlohmann::json& def, const SceneReentryState& rs);
    /// A scene definition's respawn point: player.spawnPoint (or spawn_point), else player.position. Read from the
    /// AUTHORED definition, so re-entering a scene (which moves the player's start to where they left) keeps the
    /// level's respawn point. False when the definition has no player block.
    static bool authoredSpawnPoint(const nlohmann::json& def, glm::vec3& out);
    /// Forget every scene's re-entry state (a NEW game must not resume old positions).
    void clearReentryStates() { reentryStates_.clear(); }

private:
    // Transition implementation
    void executeUnload();
    void executeLoad();
    void resolveScenePaths();

    // State
    SceneManifest manifest_;
    std::string activeSceneId_;
    std::string lastTransitionError_;
    std::string targetSceneId_;
    SceneState state_ = SceneState::Idle;
    SceneTransitionResult lastResult_;
    /// G-115: the Loading step first PRESENTS the loading screen (one update returns
    /// right after setLoadingScreen(true)) and only executes the synchronous load on the
    /// following update, so the host renders at least one frame with the overlay. Before
    /// this the show and hide landed inside one update on the frame that froze for the
    /// load - the "loading_screen" style authored in game.json was never seen.
    bool loadingFramePresented_ = false;

    // Configuration
    std::string worldsDir_;
    GameSubsystems* subsystems_ = nullptr;
    SceneCallbacks callbacks_;
    TransitionGuard transitionGuard_;

    // Per-scene re-entry tracking
    std::unordered_map<std::string, SceneReentryState> reentryStates_;
};

} // namespace Core
} // namespace Phyxel
