#pragma once

#include "scene/NPCBehavior.h"
#include "core/AStarPathfinder.h"
#include "core/NavGraph.h"
#include "core/PlayBounds.h"
#include "ai/PerceptionSystem.h"
#include <vector>
#include <glm/glm.hpp>

namespace Phyxel {
namespace Core { class AStarPathfinder; }
namespace Scene {

/// NPC walks between a list of waypoints in order.
/// Uses A* pathfinding when available, falls back to direct-line movement.
/// Pauses at each waypoint. Includes perception system with FOV cone visualization.
class PatrolBehavior : public NPCBehavior {
public:
    /// @param waypoints  Ordered list of world positions to visit.
    /// @param walkSpeed  Movement speed in units/second.
    /// @param waitTime   Seconds to wait at each waypoint before advancing.
    PatrolBehavior(const std::vector<glm::vec3>& waypoints, float walkSpeed = 2.0f,
                   float waitTime = 2.0f);

    void update(float dt, NPCContext& ctx) override;
    void onInteract(Entity* interactor) override;
    void onEvent(const std::string& eventType, const nlohmann::json& data) override;
    std::string getBehaviorName() const override {
        return m_goTo ? "GoTo" : (m_follow ? "Follow" : (m_wander ? "Wander" : "Patrol"));
    }
    /// GO-TO mode (a finite move order, core/NpcMoveOrders.h): walk once to `point`, or to the live entity
    /// `targetEntityId` when it is not empty, through the full patrol nav stack; done when within `radius` (XZ) of
    /// the goal. Then it stands still (goToState() == Arrived). It fails - and stands still - when no route is found
    /// kGoToMaxFailedPaths times running, or the target entity disappears.
    enum class GoToState { Moving, Arrived, Failed };
    void setGoToMode(const glm::vec3& point, const std::string& targetEntityId, float radius);
    GoToState goToState() const { return m_goToState; }
    const std::string& goToFailure() const { return m_goToFailure; }
    glm::vec3 goToGoal() const { return m_waypoints.empty() ? glm::vec3(0.0f) : m_waypoints.front(); }

    /// Enable WANDER mode (fauna roaming): instead of cycling a fixed waypoint
    /// list, roam to random points within `radius` of `anchor`, pausing a
    /// random [minWait,maxWait]s at each. Reuses the full patrol nav stack
    /// (A*, stuck recovery, separation, decel). Seeds an initial target now.
    void setWanderMode(const glm::vec3& anchor, float radius,
                       float minWait = 1.5f, float maxWait = 5.0f);

    /// Enable FOLLOW mode (party companions): continuously walk toward the
    /// entity `targetId`, stopping inside `followDist` and resuming past a
    /// small hysteresis. Repaths when the target strays `repathDist` from the
    /// last pathed goal; snap-teleports to the target's side when left more
    /// than `teleportDist` behind (BG3-style catch-up so a companion can never
    /// be lost to a failed path). Reuses the full patrol nav stack.
    /// followDist 3.0 ≈ two body-widths behind the player; teleportDist 40
    /// is beyond the overhead tactical camera's framing, i.e. "genuinely lost".
    void setFollowMode(const std::string& targetId, float followDist = 3.0f,
                       float repathDist = 2.0f, float teleportDist = 40.0f,
                       const glm::vec2& formationOffset = glm::vec2(0.0f));
    /// Local-space party slot relative to the followed entity: X is lateral
    /// (positive target-right), Y is trailing distance (positive behind).
    /// Zero preserves the legacy radial follow behavior.
    const glm::vec2& getFollowFormationOffset() const { return m_followFormationOffset; }

    // Runtime modification
    void setWaypoints(const std::vector<glm::vec3>& waypoints);
    const std::vector<glm::vec3>& getWaypoints() const { return m_waypoints; }
    size_t getCurrentWaypointIndex() const { return m_currentWaypoint; }
    float getWalkSpeed() const { return m_walkSpeed; }
    void setWalkSpeed(float speed) { m_walkSpeed = speed; }

    /// Set phrases the NPC may say when arriving at a waypoint.
    void setArrivalPhrases(const std::vector<std::string>& phrases) { m_arrivalPhrases = phrases; }
    void setSpeechChance(float chance) { m_speechChance = chance; }

    /// Set pathfinder for obstacle-aware navigation (may be null for direct-line fallback).
    void setPathfinder(Core::AStarPathfinder* pathfinder) { m_pathfinder = pathfinder; }

    /// Invalidate the currently computed path, forcing a recompute on next update.
    /// (An in-flight PathService query is cancelled by the next computePath.)
    void invalidatePath() {
        m_pathComputed = false;
        m_pathNodes.clear();
        m_pathNodeTypes.clear();
        m_pathRadius.clear();
        m_currentPathNode = 0;
        m_linkJumpTriggered = false;
    }
    /// True while the behaviour routes on the context's NavGraph (the 3D, sub-cube-aware
    /// graph) rather than the legacy 2.5D grid. Set per update from the context.
    bool usesNavGraph() const { return m_usingGraph; }

    /// Expose the current path waypoints for external inspection (e.g. NPCManager path invalidation).
    const std::vector<glm::vec3>& getPathNodes() const { return m_pathNodes; }

    /// Access perception for external queries (e.g. API)
    AI::PerceptionComponent& getPerception() { return m_perception; }
    const AI::PerceptionComponent& getPerception() const { return m_perception; }

private:
    void updatePerception(float dt, NPCContext& ctx, const glm::vec3& forward);
    void computePath(NPCContext& ctx, const glm::vec3& from, const glm::vec3& to);
    /// Adopt a NavGraph route (smoothed, with per-waypoint arrival radii).
    void adoptGraphPath(NPCContext& ctx, Core::NavGraph::PathResult&& res, const glm::vec3& from, const glm::vec3& to);

public:
    /// Pick a random roam target within m_wanderRadius of m_wanderAnchor, inside the play bounds.
    /// Public so the clip is measurable in a unit test; update() is the normal caller.
    glm::vec3 pickWanderTarget();
    /// The scene's play bounds (normally read from ctx.chunkManager each update; settable for tests).
    void setPlayBounds(const Core::PlayBounds& b) { m_playBounds = b; }
private:

    // Go-to mode (a finite move order)
    bool m_goTo = false;
    std::string m_goToEntity;
    float m_goToRadius = 0.6f;
    GoToState m_goToState = GoToState::Moving;
    std::string m_goToFailure;
    static constexpr int kGoToMaxFailedPaths = 3;
    /// Per-frame go-to bookkeeping. Returns true when it fully handled the frame (done, failed, or just arrived).
    bool updateGoTo(NPCContext& ctx, const glm::vec3& pos);
    // Wander mode (fauna roaming)
    bool m_wander = false;
    glm::vec3 m_wanderAnchor{0.0f};
    float m_wanderRadius = 8.0f;
    float m_wanderMinWait = 1.5f;
    float m_wanderMaxWait = 5.0f;

    // Follow mode (party companions)
    bool m_follow = false;
    /// Seconds left in which a no-route search does not count as a failure: a door this walker asked to open
    /// (requestDoorTraversal) stays a planner barrier until its leaves are fully open (DoorManager::navObstacleBoxes).
    float m_doorGrace = 0.0f;
    static constexpr float kDoorGraceSeconds = 8.0f;
    std::string m_followTargetId;
    float m_followDist = 3.0f;
    float m_followRepathDist = 2.0f;
    float m_followTeleportDist = 40.0f;
    glm::vec2 m_followFormationOffset{0.0f}; ///< target-local (right, behind) slot
    glm::vec3 m_lastFollowGoal{0.0f};   ///< target pos we last pathed toward
    bool m_followHolding = false;       ///< inside followDist, standing by

    /// Follow-mode per-frame steering. Returns true when it fully handled the
    /// frame (holding in the deadzone / teleport catch-up / target missing).
    bool updateFollowTarget(NPCContext& ctx, const glm::vec3& pos);

    /// Check the next PROBE_LOOKAHEAD path nodes against the live NavGrid.
    /// Calls invalidatePath() if any node's cell is no longer valid.
    void validateAheadOfPath();

    std::vector<glm::vec3> m_waypoints;
    size_t m_currentWaypoint = 0;
    float m_walkSpeed;
    float m_waitTime;
    float m_waitTimer = 0.0f;
    bool m_waiting = false;
    static constexpr float ARRIVAL_THRESHOLD = 0.5f;
    /// A move order whose route ended this close to its exact goal walks the rest in a straight line.
    static constexpr float kFinalApproachMax = 1.5f;
    static constexpr float PATH_NODE_THRESHOLD = 0.3f; ///< Tighter threshold for path sub-waypoints

    // Pathfinding. G-124 (2026-09-16): the context's NavGraph (micro mode - sees doors and
    // sub-cube walls) is the primary router, async through the PathService when present,
    // sync otherwise; the legacy 2.5D AStarPathfinder/NavGrid is only the fallback for
    // hosts without a graph. A route's arrival radii come from the graph (tight at
    // crossings, loose on open ground), like ScheduledBehavior.
    Core::AStarPathfinder* m_pathfinder = nullptr;
    bool m_usingGraph = false;                      ///< this update routes on ctx.navGraph
    const Core::NavGraph* m_lastGraph = nullptr;    ///< remembered for wander-target validation
    Core::PlayBounds m_playBounds;                  ///< the scene's wall; wander never aims past it
    std::vector<float> m_pathRadius;               ///< parallel to m_pathNodes (graph routes)
    bool     m_pathPending = false;                 ///< PathService query in flight
    uint64_t m_pathHandle  = 0;
    std::vector<glm::vec3> m_pathNodes;            ///< Current computed sub-waypoints
    std::vector<Core::WaypointType> m_pathNodeTypes; ///< Parallel to m_pathNodes — Normal or LinkJump
    size_t m_currentPathNode = 0;                  ///< Index into m_pathNodes
    bool m_pathComputed = false;                   ///< True if we have a path for current waypoint
    float m_pathRetryTimer = 0.0f;                 ///< Cooldown before retrying failed pathfind
    static constexpr float PATH_RETRY_DELAY = 2.0f;

    // Jump link execution
    bool m_linkJumpTriggered = false;  ///< True after jump() called for current LinkJump waypoint

    // Terrain probe (Phase 1)
    int m_probeFrameCounter = 0;
    static constexpr int PROBE_INTERVAL  = 5;  ///< Check ahead every N frames
    static constexpr int PROBE_LOOKAHEAD = 3;  ///< Number of path nodes to inspect ahead

    // Ambient speech bubble config
    std::vector<std::string> m_arrivalPhrases;
    float m_speechChance = 0.3f; // 30% chance to speak at waypoint

    // Perception (FOV + LOS)
    AI::PerceptionComponent m_perception;

    // Smooth turning (Phase 5)
    float m_currentYaw = 0.0f;  ///< Smoothly interpolated yaw in radians
    static constexpr float TURN_SPEED  = 8.0f;  ///< Yaw lerp rate (rad/s)
    static constexpr float DECEL_RADIUS = 1.5f; ///< Start decelerating within this distance (blocks)

    // Look-around sweep during waypoint waits
    float m_baseYaw = 0.0f;        // yaw when arriving at waypoint
    float m_lookAroundPhase = 0.0f; // sweep oscillator

    // Stuck detection and retreat
    glm::vec3 m_lastLoggedPos{0.0f};
    float m_stuckTimer = 0.0f;
    int m_consecutiveFailedPaths = 0;         ///< How many times in a row A* returned no path
    static constexpr int PATH_FAILURE_RETREAT = 3; ///< Retreat to prev waypoint after this many consecutive failures
    static constexpr float RETREAT_RETRY_DELAY = 5.0f; ///< Pause at retreat waypoint before trying again
};

} // namespace Scene
} // namespace Phyxel
