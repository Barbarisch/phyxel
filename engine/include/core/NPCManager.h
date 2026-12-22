#pragma once

#include "core/SpawnGate.h"

#include "scene/NPCEntity.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/CharacterAppearance.h"
#include "ai/RelationshipManager.h"
#include "ai/SocialInteraction.h"
#include "graphics/Animation.h"
#include "core/NavGrid.h"
#include "core/NavGraph.h"
#include "core/NavigationMetadata.h"
#include "core/PathService.h"
#include "core/AStarPathfinder.h"
#include <string>
#include <vector>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <memory>
#include <glm/glm.hpp>

namespace Phyxel {

namespace Physics { class PhysicsWorld; }
namespace Graphics { class LightManager; class DayNightCycle; }
namespace UI { class SpeechBubbleManager; }
namespace Core { class EntityRegistry; class LocationRegistry; class CombatSystem; }
class ChunkManager;
class RaycastVisualizer;

namespace Scene {
class NPCBehavior;
}

namespace Core {

/// Behavior type enum for NPC creation.
enum class NPCBehaviorType {
    Idle,
    Patrol,
    Wander,          ///< Roam random points near the spawn anchor (fauna/wildlife)
    Follow,          ///< Follow the player entity (party companions in exploration)
    BehaviorTree,    ///< AI-driven via BehaviorTree / UtilityAI
    Scheduled,       ///< Schedule-driven: time-aware behavior tree
    Combat,          ///< Real-time melee enemy (CombatBehavior): approach/strafe/attack/back-off
    RangedCaster,    ///< Real-time spellcaster (RangedCasterBehavior): hold range, cast on cooldown
    RangedWeapon     ///< Real-time bow/firearm user (RangedWeaponBehavior)
};

/// NPCManager owns NPC entities and manages their lifecycle.
/// NPCs are also registered in the EntityRegistry with type tag "npc".
class NPCManager {
public:
    NPCManager() = default;
    ~NPCManager();

    /// Set the physics world for creating NPC physics bodies.
    void setPhysicsWorld(Physics::PhysicsWorld* world) { m_physicsWorld = world; }
    /// Set the entity registry for NPC registration and spatial queries.
    void setEntityRegistry(EntityRegistry* registry) { m_entityRegistry = registry; }
    /// Set the light manager for NPC-attached lights.
    void setLightManager(Graphics::LightManager* lightManager) { m_lightManager = lightManager; }
    /// Set the speech bubble manager for NPC ambient chatter.
    void setSpeechBubbleManager(UI::SpeechBubbleManager* mgr) { m_speechBubbleManager = mgr; }
    /// Set the day/night cycle for schedule-aware behaviors.
    void setDayNightCycle(Graphics::DayNightCycle* cycle) { m_dayNightCycle = cycle; }
    /// Set the location registry for NPC navigation.
    void setLocationRegistry(LocationRegistry* registry) { m_locationRegistry = registry; }
    /// Set the chunk manager for NPC line-of-sight raycasting.
    void setChunkManager(ChunkManager* mgr) { m_chunkManager = mgr; }

    /// Game-wide torch default (game.json "npcDefaults": {"torch": ...}); Default = "night".
    /// Hostile NPCs and monsters without their own "torch" never carry one. See NpcTorchPolicy.
    void setDefaultTorchPolicy(TorchPolicy p) { m_defaultTorch = p; }
    TorchPolicy getDefaultTorchPolicy() const { return m_defaultTorch; }
    /// The latched night flag the torch policy uses (sun below -2 deg; off above +2 deg).
    bool isTorchNight() const { return m_torchNight; }
    /// The policy that applies to one NPC after defaults (for the test API echo).
    TorchPolicy resolvedTorchPolicy(const Scene::NPCEntity& npc) const;
    /// Provider of obstacle boxes for things characters collide with that are NOT chunk
    /// voxels — kinematic item props, activated dynamic furniture. Without this the
    /// NavGraph routes straight through them and characters treadmill against their
    /// collision (measured: village residents orbiting the street well for minutes).
    /// Boxes are PRECISE world-space AABBs (min inclusive, max exclusive, metres) and are
    /// rasterized at 1/9 m into the micro-mode graph at each buildNavGrid(): a tavern sign
    /// hanging 2 m over a doorway no longer costs the door a whole cube of headroom (the
    /// cube-rounded overlay did exactly that in the Ravenmere town, G-54). Static-stamped
    /// templates must NOT be fed here — their voxels are in the chunks and sampled directly
    /// — or a stale registry record (G-62) becomes a phantom wall.
    using ObstacleBoxProvider =
        std::function<std::vector<std::pair<glm::vec3, glm::vec3>>()>;
    void setNavObstacleProvider(ObstacleBoxProvider p) { m_obstacleProvider = std::move(p); }

    /// Package-authored navigation semantics. They affect only whether static
    /// solids may support surfaces; collision remains authoritative.
    NavigationMetadata& navigationMetadata() { return m_navigationMetadata; }
    const NavigationMetadata& navigationMetadata() const { return m_navigationMetadata; }

    using DoorTraversalRequest =
        std::function<bool(const glm::vec3& from, const glm::vec3& to)>;
    /// Wire companion no-path recovery to the host's door system. Existing and
    /// future NPCs receive the same request hook.
    void setDoorTraversalRequest(DoorTraversalRequest request);

    /// Resnapshot non-voxel obstacles and incrementally rebuild only graph
    /// columns touched by boxes that appeared, disappeared, or changed. Use for
    /// doors and other runtime fixtures; a full buildNavGrid() is unnecessary.
    /// Returns the number of changed obstacle boxes.
    size_t refreshNavObstacles();

    /// SPAWN GATE (user directive 2026-07-28: "it should be impossible (by default) to
    /// generate a character inside a wall/object/static voxel"). Every NPC spawn resolves
    /// its position against the RESOLUTION-COMPLETE static solidity the character actually
    /// collides with; an embedded request is relocated to the nearest clear standing spot,
    /// and REFUSED (nullptr, logged) if nothing clear is nearby. Set true only for callers
    /// that genuinely want the old unchecked behaviour (the escape hatch, off by default).
    void setAllowEmbeddedSpawns(bool allow) { m_allowEmbeddedSpawns = allow; }
    bool allowEmbeddedSpawns() const { return m_allowEmbeddedSpawns; }

    /// The static solidity predicate the spawn gate uses: chunk voxels at every
    /// resolution via VoxelDynamicsWorld, plus the placed-object obstacle overlay.
    /// Empty (inactive gate) when no physics world is wired.
    SolidAABBFn staticSolidQuery() const;
    /// Set the combat system so real-time combat NPCs can deal damage.
    void setCombatSystem(CombatSystem* combatSystem) { m_combatSystem = combatSystem; }
    /// Set the raycast visualizer for NPC FOV debug cone rendering.
    void setRaycastVisualizer(RaycastVisualizer* viz) { m_raycastVisualizer = viz; }

    /// Spawn an NPC with the given behavior type.
    /// @param name       Unique name for this NPC.
    /// @param animFile   Animation file to load (e.g. "character.anim").
    /// @param position   World spawn position.
    /// @param behaviorType  Behavior to attach.
    /// @param waypoints  For Patrol behavior: ordered waypoints.
    /// @param walkSpeed  For Patrol behavior: movement speed.
    /// @param waitTime   For Patrol behavior: wait time at each waypoint.
    /// @param appearance Character appearance (colors + proportions).
    /// @return Pointer to the spawned NPC, or nullptr on failure.
    /// The behavior spawnNPC would give a new NPC of this type (hooks attached: ranged fire/pose, caster cast).
    /// Used to switch a live NPC's behavior (set_npc_behavior) through the same construction as a spawn.
    std::unique_ptr<Scene::NPCBehavior> makeBehavior(NPCBehaviorType behaviorType,
                                                     const std::vector<glm::vec3>& waypoints,
                                                     float walkSpeed, float waitTime,
                                                     const glm::vec3& anchor);

    Scene::NPCEntity* spawnNPC(const std::string& name, const std::string& animFile,
                               const glm::vec3& position, NPCBehaviorType behaviorType,
                               const std::vector<glm::vec3>& waypoints = {},
                               float walkSpeed = 2.0f, float waitTime = 2.0f,
                               const Scene::CharacterAppearance& appearance = Scene::CharacterAppearance{});

    /// Spawn an NPC with a custom behavior.
    Scene::NPCEntity* spawnNPCWithBehavior(const std::string& name, const std::string& animFile,
                                            const glm::vec3& position,
                                            std::unique_ptr<Scene::NPCBehavior> behavior,
                                            const Scene::CharacterAppearance& appearance = Scene::CharacterAppearance{});

    /// Spawn a procedural NPC using a cached .anim template + unique appearance.
    /// Loads the template .anim file once (cached), then applies per-NPC appearance variations.
    /// If role is non-empty, appearance is auto-generated from name+role via generateFromSeed.
    Scene::NPCEntity* spawnProceduralNPC(const std::string& name, const std::string& seedAnimFile,
                                          const glm::vec3& position, NPCBehaviorType behaviorType,
                                          const std::string& role = "",
                                          const std::vector<glm::vec3>& waypoints = {},
                                          float walkSpeed = 2.0f, float waitTime = 2.0f,
                                          const Scene::CharacterAppearance& appearance = Scene::CharacterAppearance{});

    /// Spawn a physics-driven NPC (active ragdoll with PID-controlled joints).
    /// Uses VoxelCharacter in Physics drive mode. Animations become motor targets.
    Scene::NPCEntity* spawnPhysicsNPC(const std::string& name, const std::string& animFile,
                                       const glm::vec3& position, NPCBehaviorType behaviorType,
                                       const std::vector<glm::vec3>& waypoints = {},
                                       float walkSpeed = 2.0f, float waitTime = 2.0f,
                                       const Scene::CharacterAppearance& appearance = Scene::CharacterAppearance{});

    /// Spawn a physics-driven NPC from a cached template.
    Scene::NPCEntity* spawnPhysicsProceduralNPC(const std::string& name, const std::string& seedAnimFile,
                                                  const glm::vec3& position, NPCBehaviorType behaviorType,
                                                  const std::string& role = "",
                                                  const std::vector<glm::vec3>& waypoints = {},
                                                  float walkSpeed = 2.0f, float waitTime = 2.0f,
                                                  const Scene::CharacterAppearance& appearance = Scene::CharacterAppearance{});

    /// Water hooks copied onto EVERY spawned NPC's character (tangible-water Phase E — closes
    /// the "wading/current forces were player-only" gap). Set once at world wiring; applied at
    /// each spawn construction site. NPCs already alive when this is set are not retrofitted
    /// (the world wiring runs before any NPC spawns in every load path).
    void setCharacterWaterHooks(Scene::AnimatedVoxelCharacter::WaterHooks hooks) {
        m_waterHooks = std::move(hooks);
    }

    /// Remove an NPC by name. Returns false if not found.
    bool removeNPC(const std::string& name);

    /// Get an NPC by name. Returns nullptr if not found.
    Scene::NPCEntity* getNPC(const std::string& name) const;

    /// Get all NPC names.
    std::vector<std::string> getAllNPCNames() const;

    /// Get total NPC count.
    size_t getNPCCount() const { return m_npcs.size(); }

    /// Cast hook handed to every RangedCasterBehavior this manager spawns, so
    /// real-time spell damage goes through the host's cast visual + damage
    /// funnel instead of the raw-damage fallback. Set once at startup.
    using CasterCastHook = std::function<void(const std::string& casterId,
                                              const std::string& spellId,
                                              const std::string& targetId,
                                              const glm::vec3& targetPos,
                                              float damage)>;
    void setCasterCastHook(CasterCastHook hook) { m_casterCastHook = std::move(hook); }

    using RangedWeaponFireHook = std::function<bool(const std::string& sourceId,
                                                     const std::string& weaponId,
                                                     const std::string& targetId)>;
    void setRangedWeaponFireHook(RangedWeaponFireHook hook) {
        m_rangedWeaponFireHook = std::move(hook);
    }
    using RangedWeaponPoseHook = std::function<void(const std::string& sourceId,
                                                     const std::string& weaponId,
                                                     const std::string& targetId,
                                                     const std::string& semantic)>;
    void setRangedWeaponPoseHook(RangedWeaponPoseHook hook) {
        m_rangedWeaponPoseHook = std::move(hook);
    }

    /// Visit every live NPC (suspension sweeps on combat edges, bulk queries).
    void forEachNPC(const std::function<void(Scene::NPCEntity&)>& fn) {
        for (auto& [name, npc] : m_npcs) if (npc) fn(*npc);
    }

    /// Update all NPCs (called from main update loop).
    void update(float deltaTime);

    /// Per-frame CPU breakdown of the NPC update. At n=1024 the frame is CPU-bound on
    /// this path, so it needs to be attributable rather than guessed at
    /// (docs/CharacterPipelineScaling.md Tier 3).
    struct UpdateStats {
        double   separationMs = 0.0;   ///< spatial-hash separation pass
        double   behaviorMs   = 0.0;   ///< NPCBehavior::update — NOT update-LOD gated
        double   characterMs  = 0.0;   ///< AnimatedVoxelCharacter::update (LOD gated)
        uint32_t npcCount     = 0;
        uint32_t fullCharacterTicks = 0;  ///< characters that passed the update-LOD gate
    };
    const UpdateStats& getUpdateStats() const { return m_updateStats; }

    // --- Social Simulation Subsystems (shared across all NPCs) ---

    /// Pairwise NPC-NPC relationship manager.
    AI::RelationshipManager& getRelationships() { return m_relationships; }
    const AI::RelationshipManager& getRelationships() const { return m_relationships; }

    /// Social interaction system (detects & runs NPC encounters).
    AI::SocialInteractionSystem& getSocialSystem() { return m_socialSystem; }
    const AI::SocialInteractionSystem& getSocialSystem() const { return m_socialSystem; }

    /// Build (or rebuild) the navigation grid from all loaded chunks.
    /// Call after world generation or significant terrain changes.
    void buildNavGrid();

    /// Build or refresh navigation over ONE inclusive XZ box (a settlement's site), not the
    /// loaded chunks' bounding box. No navigation yet -> the full build, over this box.
    /// Navigation exists -> the obstacle overlay is refreshed, the grid's cells in the box
    /// are created / rebuilt, the graph's columns in the box are rebuilt, and cached paths
    /// and NPC paths crossing the box are invalidated; the grid, graph and path service
    /// objects are KEPT (pointers held elsewhere stay valid, pending path requests survive).
    /// Unlike buildNavGrid it does not relocate NPCs standing on an unwalkable cell.
    /// `surroundings` (pm_chain854.txt): with NO navigation yet, true (the default) runs the ordinary
    /// build first and then makes sure the box is covered; false builds over the box only.
    void refreshNavRegion(const glm::ivec2& minXZ, const glm::ivec2& maxXZ, bool surroundings = true);

    // --- Navigation that follows a walker (pm_chain879.txt) ---
    /// REASONED cost dials, NOT grounded dimensions (pm_chain879.txt): how far ahead of the
    /// focus navigation is prepared (cells, a square of 2r+1 columns a side = 1,681), and how
    /// long one update() may spend preparing it. They bound COST only - never whether a loaded
    /// place near the walker becomes navigable, only how soon.
    static constexpr int kNavFocusRadius = 20;
    static constexpr double kNavFocusBudgetMs = 2.0;

    /// The host says where the walker is (the player's position, each frame before update()).
    /// When the focus's cell changes - or ground it was still waiting for has loaded since, or
    /// the grid was replaced - every column within kNavFocusRadius cells whose chunk column is
    /// loaded and that has no grid cell (or a cell that found no ground: one built while its
    /// chunk was not loaded) is queued, nearest first. Columns with no chunk loaded are NOT
    /// queued; they are looked at again on a later call once the loaded chunk count has changed.
    /// update() drains the queue under kNavFocusBudgetMs (at least one column a call): the grid
    /// cell is created and the graph column rebuilt - what refreshNavRegion does over a box.
    /// A manager never given a focus does none of this.
    void setNavFocus(const glm::vec3& worldPos);
    /// Columns still waiting to be built round the focus (tests / status).
    size_t navFocusQueuedColumns() const { return m_navFocusQueue.size(); }
    /// Columns built by the last update() call (tests / status).
    size_t navFocusLastDrained() const { return m_navFocusLastDrained; }
    /// pm_run71.txt: how many focus batches have completed and the slowest single drain call so far (ms)
    size_t navFocusBatchesDone() const { return m_navFocusBatchesDone; }
    double navFocusSlowestCallMs() const { return m_navFocusSlowestCallEverMs; }
    /// True while some column within the radius has no loaded chunk (it will be retried).
    bool navFocusWaitingForGround() const { return m_navFocusIncomplete; }

    /// Get the navigation grid (may be null if not built yet).
    NavGrid* getNavGrid() const { return m_navGrid.get(); }

    /// Get the 3D navigation graph (Layer 1; may be null if not built yet).
    NavGraph* getNavGraph() const { return m_navGraph.get(); }

    /// Diagnostic: is this world cube blocked by the placed-object obstacle overlay
    /// (snapshotted at the last buildNavGrid)? Lets a column dump explain WHY a cell
    /// has no surface — chunk voxels or a prop's bounding box.
    bool isNavObstacleCell(const glm::ivec3& cube) const;
    /// Obstacle overlay alone, by cube: 0 none, 1 partial, 2 fully covered.
    int navObstacleFill(const glm::ivec3& cube) const;
    /// Obstacle overlay alone, at world MICRO coordinates (cube*9 + 0..8).
    bool navObstacleMicro(const glm::ivec3& micro) const;
    /// Diagnostic: the obstacle boxes (micro coords, lo inclusive / hi exclusive) touching a cube.
    std::vector<std::pair<glm::ivec3, glm::ivec3>> navObstacleBoxesAt(const glm::ivec3& cube) const;

    /// Get the async path service (Layer 1 cross-cutting; may be null if not built yet).
    PathService* getPathService() const { return m_pathService.get(); }

    /// Get the A* pathfinder (may be null if not built yet).
    AStarPathfinder* getPathfinder() const { return m_pathfinder.get(); }

    /// Notify the nav grid that a voxel changed at the given world position.
    void onVoxelChanged(const glm::ivec3& worldPos);

    /// Notify the nav grid that a region of voxels changed (e.g. template spawn, batch placement).
    void onRegionChanged(const glm::ivec3& minPos, const glm::ivec3& maxPos);

private:
    void rasterizeNavObstacles();

    Physics::PhysicsWorld* m_physicsWorld = nullptr;
    EntityRegistry* m_entityRegistry = nullptr;
    Graphics::LightManager* m_lightManager = nullptr;
    UI::SpeechBubbleManager* m_speechBubbleManager = nullptr;
    Graphics::DayNightCycle* m_dayNightCycle = nullptr;
    LocationRegistry* m_locationRegistry = nullptr;
    ChunkManager* m_chunkManager = nullptr;
    TorchPolicy m_defaultTorch = TorchPolicy::Default;
    bool m_torchNight = false;
    void updateTorches(float deltaTime);
    /// Everything buildNavGrid does once the bounds are known: new grid, graph, path service.
    void buildNavOver(glm::ivec2 minXZ, glm::ivec2 maxXZ);
    /// The graph + path half of a region change: rebuild the graph's columns in the box,
    /// drop cached paths and NPC paths crossing it (+1). The grid is the caller's.
    void refreshGraphAndPathsIn(const glm::ivec2& minXZ, const glm::ivec2& maxXZ);
    /// Rebuild the focus queue from scratch round m_navFocusCell (see setNavFocus).
    void scanNavFocus();
    /// Build queued columns under the time budget (called first thing in update()).
    void drainNavFocus();
    bool m_navFocusSet = false;                 ///< false until a focus has been scanned
    glm::ivec2 m_navFocusCell{0};
    std::vector<glm::ivec2> m_navFocusQueue;    ///< sorted FARTHEST first: the nearest is at the back
    bool m_navFocusIncomplete = false;          ///< the last scan saw columns with no chunk loaded
    bool m_navFocusOverlayStale = false;        ///< refresh the obstacle overlay before the next in-place drain
    size_t m_navFocusChunkCount = 0;            ///< loaded chunk count at the last scan
    const NavGrid* m_navFocusGrid = nullptr;    ///< the grid the last scan read (a full rebuild replaces it)
    size_t m_navFocusLastDrained = 0;
    // pm_run71.txt: one batch = from a queue becoming non-empty to its emptying (logged then)
    size_t m_navFocusBatchColumns = 0, m_navFocusBatchCalls = 0;
    double m_navFocusBatchMs = 0.0, m_navFocusBatchSlowestMs = 0.0;
    size_t m_navFocusBatchesDone = 0; double m_navFocusSlowestCallEverMs = 0.0;
    bool m_allowEmbeddedSpawns = false;                     ///< spawn-gate escape hatch (see setter)
    ObstacleBoxProvider m_obstacleProvider;                 ///< non-voxel nav obstacles (see setter)
    NavigationMetadata m_navigationMetadata;
    DoorTraversalRequest m_doorTraversalRequest;            ///< follower recovery through unlocked doors
    std::unordered_set<int64_t> m_navObstacles;             ///< cubes touched by any box (rebuilt per buildNavGrid)
    /// Obstacle boxes in MICRO coordinates (lo inclusive, hi exclusive) + a cube -> box index,
    /// so the micro sampler answers "is this 1/9-m cell inside a prop" in O(boxes in cube).
    struct NavObstacleBox { glm::ivec3 lo{0}; glm::ivec3 hi{0}; };
    std::vector<NavObstacleBox> m_navObstacleBoxes;
    std::unordered_map<int64_t, std::vector<uint32_t>> m_navObstacleIndex;
    RaycastVisualizer* m_raycastVisualizer = nullptr;
    CombatSystem* m_combatSystem = nullptr;

    /// Owns all NPC entities. Key = NPC name.
    std::unordered_map<std::string, std::unique_ptr<Scene::NPCEntity>> m_npcs;
    CasterCastHook m_casterCastHook;   ///< handed to RangedCasterBehavior on spawn
    RangedWeaponFireHook m_rangedWeaponFireHook;
    RangedWeaponPoseHook m_rangedWeaponPoseHook;
    Scene::AnimatedVoxelCharacter::WaterHooks m_waterHooks;  // copied onto each spawn (Phase E)

    /// Cached .anim templates: animFile -> {skeleton, voxelModel, clips}
    struct AnimTemplate {
        Phyxel::Skeleton skeleton;
        Phyxel::VoxelModel voxelModel;
        std::vector<Phyxel::AnimationClip> clips;
    };
    std::unordered_map<std::string, AnimTemplate> m_templateCache;

    /// Load or retrieve a cached anim template.
    const AnimTemplate* getOrLoadTemplate(const std::string& animFile);

    // Navigation / pathfinding
    std::unique_ptr<NavGrid> m_navGrid;
    std::unique_ptr<NavGraph> m_navGraph;   ///< 3D surface graph (Layer 1), built alongside m_navGrid
    /// Async path queries over m_navGraph. Declared after m_navGraph so it is destroyed
    /// first — the worker is joined before the graph it reads is freed.
    std::unique_ptr<PathService> m_pathService;
    std::unique_ptr<AStarPathfinder> m_pathfinder;

    // Social simulation (shared)
    AI::RelationshipManager m_relationships;
    AI::SocialInteractionSystem m_socialSystem;
    UpdateStats m_updateStats;
    float m_socialTickTimer = 0.0f;
    static constexpr float SOCIAL_TICK_INTERVAL = 1.0f; // Check social interactions every 1s
};

} // namespace Core
} // namespace Phyxel
