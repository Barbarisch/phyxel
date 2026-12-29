#include "scene/behaviors/PatrolBehavior.h"
#include "scene/Entity.h"
#include "core/HealthComponent.h"
#include "core/EntityRegistry.h"
#include "core/ChunkManager.h"
#include "core/AStarPathfinder.h"
#include "core/NavGrid.h"
#include "core/NavGraph.h"
#include "core/PathService.h"
#include "graphics/RaycastVisualizer.h"
#include "ui/SpeechBubbleManager.h"
#include "utils/Logger.h"
#include <glm/gtc/quaternion.hpp>
#include <glm/gtx/compatibility.hpp>
#include <random>
#include <cmath>

namespace Phyxel {
namespace Scene {

PatrolBehavior::PatrolBehavior(const std::vector<glm::vec3>& waypoints, float walkSpeed,
                               float waitTime)
    : m_waypoints(waypoints), m_walkSpeed(walkSpeed), m_waitTime(waitTime) {}

void PatrolBehavior::setFollowMode(const std::string& targetId, float followDist,
                                   float repathDist, float teleportDist,
                                   const glm::vec2& formationOffset) {
    m_follow = true;
    m_followTargetId = targetId;
    m_followDist = followDist;
    m_followRepathDist = repathDist;
    m_followTeleportDist = teleportDist;
    m_followFormationOffset = formationOffset;
    m_wander = false;
    m_waitTime = 0.0f;      // follow never lingers at an "arrived" waypoint
    m_waypoints.clear();    // seeded from the live target each frame
}

void PatrolBehavior::setGoToMode(const glm::vec3& point, const std::string& targetEntityId, float radius) {
    m_goTo = true;
    m_follow = false;
    m_wander = false;
    m_goToEntity = targetEntityId;
    m_goToRadius = std::max(ARRIVAL_THRESHOLD, radius);   // the path itself ends within ARRIVAL_THRESHOLD
    m_goToState = GoToState::Moving;
    m_goToFailure.clear();
    m_waitTime = 0.0f;
    m_waiting = false;
    m_waypoints = {point};
    m_currentWaypoint = 0;
    m_lastFollowGoal = point;
    invalidatePath();
}

bool PatrolBehavior::updateGoTo(NPCContext& ctx, const glm::vec3& pos) {
    if (m_goToState != GoToState::Moving) {
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        return true;
    }
    if (!m_goToEntity.empty()) {
        Entity* target = ctx.entityRegistry ? ctx.entityRegistry->getEntity(m_goToEntity) : nullptr;
        if (!target) {
            m_goToState = GoToState::Failed;
            m_goToFailure = "target entity '" + m_goToEntity + "' is gone";
            ctx.self->setMoveVelocity(glm::vec3(0.0f));
            return true;
        }
        const glm::vec3 goal = target->getPosition();
        if (glm::length(glm::vec2(goal.x - m_lastFollowGoal.x, goal.z - m_lastFollowGoal.z)) > 1.0f) {
            m_waypoints = {goal};   // it moved: repath (not every frame - A* is not free)
            m_lastFollowGoal = goal;
            invalidatePath();
        } else {
            m_waypoints = {goal};
        }
    }
    const glm::vec3 goal = m_waypoints.front();
    if (glm::length(glm::vec2(goal.x - pos.x, goal.z - pos.z)) <= m_goToRadius) {
        m_goToState = GoToState::Arrived;
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        invalidatePath();
        return true;
    }
    if (m_consecutiveFailedPaths >= kGoToMaxFailedPaths) {
        m_goToState = GoToState::Failed;
        m_goToFailure = "no route to the goal (" + std::to_string(m_consecutiveFailedPaths) + " path searches failed)";
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        return true;
    }
    m_waiting = false;   // a go-to never lingers at an intermediate stop
    return false;
}

bool PatrolBehavior::updateFollowTarget(NPCContext& ctx, const glm::vec3& pos) {
    // Registry lookup (NOT ctx.getEntityPosition — that helper returns origin
    // for a missing entity, which would send the follower sprinting to 0,0,0).
    Entity* target = ctx.entityRegistry ? ctx.entityRegistry->getEntity(m_followTargetId)
                                        : nullptr;
    if (!target) {
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        return true;
    }
    const glm::vec3 tpos = target->getPosition();
    const float targetDistXZ = glm::length(glm::vec2(tpos.x - pos.x, tpos.z - pos.z));

    // A party member may own a target-local formation slot instead of piling
    // onto the leader's centreline. Model-forward is +Z; positive slot Y means
    // behind, so subtract it. If that authored slot lands in non-walkable
    // geometry, fall back to the target itself and retain the old robust route.
    const glm::quat targetRotation = target->getRotation();
    const glm::vec3 targetRight = targetRotation * glm::vec3(1.0f, 0.0f, 0.0f);
    const glm::vec3 targetForward = targetRotation * glm::vec3(0.0f, 0.0f, 1.0f);
    glm::vec3 goal = tpos
        + targetRight * m_followFormationOffset.x
        - targetForward * m_followFormationOffset.y;
    if (ctx.navGraph && !ctx.navGraph->surfaceAt(goal).valid()) goal = tpos;
    const float distXZ = glm::length(glm::vec2(goal.x - pos.x, goal.z - pos.z));

    // Left hopelessly behind (failed path, scene geometry): BG3-style catch-up
    // snap to the target's side rather than losing the companion forever.
    if (targetDistXZ > m_followTeleportDist) {
        ctx.self->setPosition(goal + glm::vec3(0.0f, 0.5f, 0.0f));
        invalidatePath();
        m_waypoints.clear();
        m_followHolding = false;
        LOG_WARN("PatrolBehavior", "Follow catch-up: teleported to '{}' ({} units behind)",
                 m_followTargetId, targetDistXZ);
        return true;
    }

    // Deadzone with hysteresis: stop inside followDist, resume only once the
    // target has pulled clearly away — no oscillating start/stop at the rim.
    const float resumeDist = m_followDist + 0.75f;
    if (m_followHolding) {
        if (distXZ < resumeDist) {
            ctx.self->setMoveVelocity(glm::vec3(0.0f));
            glm::vec3 to = tpos - pos;   // stand by facing the target
            if (glm::length(glm::vec2(to.x, to.z)) > 0.01f)
                ctx.self->setRotation(glm::angleAxis(std::atan2(to.x, to.z),
                                                     glm::vec3(0.0f, 1.0f, 0.0f)));
            return true;
        }
        m_followHolding = false;
    } else if (distXZ <= m_followDist) {
        m_followHolding = true;
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        m_waiting = false;
        return true;
    }

    // Chasing: keep the single waypoint pinned to the target, repathing only
    // when it has strayed from the last pathed goal (not every frame — A* is
    // not free and the stuck/probe machinery needs a stable path to validate).
    if (m_waypoints.empty() ||
        glm::length(glm::vec2(goal.x - m_lastFollowGoal.x,
                              goal.z - m_lastFollowGoal.z)) > m_followRepathDist) {
        m_waypoints = { goal };
        m_currentWaypoint = 0;
        m_lastFollowGoal = goal;
        invalidatePath();
    }
    m_waiting = false;
    return false;   // fall through to the shared patrol movement machinery
}

void PatrolBehavior::update(float dt, NPCContext& ctx) {
    if (!ctx.self) return;
    if (m_follow && updateFollowTarget(ctx, ctx.self->getPosition())) return;
    if (m_goTo && updateGoTo(ctx, ctx.self->getPosition())) return;
    if (m_waypoints.empty()) return;

    // The NavGraph (when the host built one) is the router; remember it for wander picks.
    m_usingGraph = (ctx.navGraph != nullptr) || (ctx.pathService != nullptr);
    if (ctx.navGraph) m_lastGraph = ctx.navGraph;
    // The world now continues past the play area with terrain nobody can reach (streamed
    // surround). A wander target out there would march the NPC into the invisible wall and
    // hold it pressed against it, so candidates are kept inside the bounds.
    if (ctx.chunkManager) m_playBounds = ctx.chunkManager->effectivePlayBounds();

    // Derive forward from entity rotation (model faces +Z; atan2(x,z) yaw convention)
    glm::vec3 forward = ctx.self->getRotation() * glm::vec3(0.0f, 0.0f, 1.0f);

    // Update perception (FOV cone, LOS) every frame
    updatePerception(dt, ctx, forward);

    // Phase 1 — Forward terrain probe: every PROBE_INTERVAL frames check upcoming
    // path nodes against the live NavGrid. Invalidates stale paths immediately
    // instead of waiting up to 1.5 s for the stuck timer.
    if (!m_usingGraph && m_pathComputed && !m_pathNodes.empty() && m_pathfinder) {
        if (++m_probeFrameCounter >= PROBE_INTERVAL) {
            m_probeFrameCounter = 0;
            validateAheadOfPath();
        }
    }

    if (m_waiting) {
        m_waitTimer += dt;
        // Stop movement while waiting
        ctx.self->setMoveVelocity(glm::vec3(0.0f));

        // Look-around sweep while waiting at waypoint
        m_lookAroundPhase += dt;
        float sweep = std::sin(m_lookAroundPhase * 2.0f) * 40.0f; // +/- 40 degrees
        float yawRad = glm::radians(m_baseYaw + sweep);
        ctx.self->setRotation(glm::angleAxis(yawRad, glm::vec3(0, 1, 0)));

        if (m_waitTimer >= m_waitTime) {
            m_waiting = false;
            m_waitTimer = 0.0f;
            if (m_wander) {
                // Roam to a fresh random point near the anchor; randomize the
                // next pause so the herd doesn't move in lockstep.
                static thread_local std::mt19937 rng(std::random_device{}());
                std::uniform_real_distribution<float> wDist(m_wanderMinWait, m_wanderMaxWait);
                m_waypoints = { pickWanderTarget() };
                m_currentWaypoint = 0;
                m_waitTime = wDist(rng);
            } else {
                m_currentWaypoint = (m_currentWaypoint + 1) % m_waypoints.size();
            }
            m_pathComputed = false; // Need new path for next waypoint
        }
        return;
    }

    if (m_doorGrace > 0.0f) m_doorGrace -= dt;
    // Path retry cooldown
    if (m_pathRetryTimer > 0.0f) {
        m_pathRetryTimer -= dt;
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        return;
    }

    // Compute path to current waypoint if needed
    glm::vec3 pos = ctx.self->getPosition();
    glm::vec3 target = m_waypoints[m_currentWaypoint];

    if (!m_pathComputed) {
        computePath(ctx, pos, target);
    }
    // Async graph query in flight: hold this frame, poll next.
    if (m_pathPending) {
        if (ctx.pathService) {
            Core::NavGraph::PathResult res;
            if (ctx.pathService->tryGetResult(m_pathHandle, res)) {
                m_pathPending = false;
                m_pathHandle = 0;
                if (res.found && !res.waypoints.empty()) {
                    adoptGraphPath(ctx, std::move(res), pos, target);
                } else {
                    m_pathComputed = false;
                    ++m_consecutiveFailedPaths;
                    if (m_doorGrace > 0.0f) {   // a door we asked for is still opening: not a failure yet
                        m_consecutiveFailedPaths = 0;
                        m_pathRetryTimer = 0.25f;
                    } else if ((m_follow || m_goTo) && ctx.requestDoorTraversal &&
                        ctx.requestDoorTraversal(pos, target)) {
                        m_consecutiveFailedPaths = 0;
                        m_doorGrace = kDoorGraceSeconds;
                        m_pathRetryTimer = 0.25f;
                        LOG_INFO("PatrolBehavior", "Follow route requested a nearby door after async no-path");
                    } else {
                        m_pathRetryTimer = PATH_RETRY_DELAY;
                    }
                }
            }
        } else {
            m_pathPending = false;   // the service went away mid-query
            m_pathComputed = false;
        }
        if (m_pathPending) { ctx.self->setMoveVelocity(glm::vec3(0.0f)); return; }
        if (!m_pathComputed) { ctx.self->setMoveVelocity(glm::vec3(0.0f)); return; }
    }

    // Determine immediate movement target
    glm::vec3 moveTarget;
    float arrivalThreshold;

    if (!m_pathNodes.empty() && m_currentPathNode < m_pathNodes.size()) {
        // Following computed path. Graph routes carry their own arrival radius per
        // waypoint (tight at a door / fence residual, loose on open ground - G-79).
        moveTarget = m_pathNodes[m_currentPathNode];
        arrivalThreshold = (m_currentPathNode < m_pathRadius.size())
                               ? m_pathRadius[m_currentPathNode] : PATH_NODE_THRESHOLD;
        if (m_currentPathNode + 1 >= m_pathNodes.size())
            arrivalThreshold = std::max(arrivalThreshold, ARRIVAL_THRESHOLD);   // the waypoint itself
    } else {
        // Direct-line fallback (no pathfinder or path failed)
        moveTarget = target;
        arrivalThreshold = ARRIVAL_THRESHOLD;
    }

    glm::vec3 diff = moveTarget - pos;
    float distXZ = glm::length(glm::vec2(diff.x, diff.z));

    if (distXZ < arrivalThreshold) {
        if (!m_pathNodes.empty() && m_currentPathNode < m_pathNodes.size()) {
            // Advance to next path node
            ++m_currentPathNode;
            m_linkJumpTriggered = false; // reset for the next node
            if (m_currentPathNode >= m_pathNodes.size()) {
                // A move order's goal is an exact point, but the route ends at its column's centre with a 0.5 m
                // arrival: a goal off that centre stayed outside the order's radius and the NPC stood a cell short
                // until "blocked" (feedback 2026-12-20, walk_npc_to). Finish with a short straight approach.
                const float left = glm::length(glm::vec2(target.x - pos.x, target.z - pos.z));
                if (m_goTo && left > m_goToRadius && left < kFinalApproachMax) {
                    m_pathNodes.clear();   // m_pathComputed stays true: the direct-line branch walks to the goal
                    m_pathNodeTypes.clear();
                    m_currentPathNode = 0;
                    return;
                }
                // Reached end of path = arrived at waypoint
                goto arrived;
            }
            return; // Continue to next node next frame
        }

arrived:
        // Arrived at waypoint — stop moving
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        m_waiting = true;
        m_waitTimer = 0.0f;
        m_lookAroundPhase = 0.0f;
        m_pathComputed = false;
        m_pathNodes.clear();
        m_pathNodeTypes.clear();
        m_currentPathNode = 0;
        m_linkJumpTriggered = false;
        m_consecutiveFailedPaths = 0; // Reached destination — reset failure count

        // Capture base yaw for look-around sweep (face toward next waypoint)
        size_t nextWP = (m_currentWaypoint + 1) % m_waypoints.size();
        glm::vec3 toNext = m_waypoints[nextWP] - pos;
        if (glm::length(glm::vec2(toNext.x, toNext.z)) > 0.01f) {
            m_baseYaw = glm::degrees(std::atan2(toNext.x, toNext.z));
        }

        // Ambient speech bubble
        if (!m_arrivalPhrases.empty() && ctx.speechBubbleManager && !ctx.selfId.empty()) {
            static thread_local std::mt19937 rng(std::random_device{}());
            std::uniform_real_distribution<float> roll(0.0f, 1.0f);
            if (roll(rng) < m_speechChance) {
                std::uniform_int_distribution<size_t> pick(0, m_arrivalPhrases.size() - 1);
                ctx.speechBubbleManager->say(ctx.selfId, m_arrivalPhrases[pick(rng)], 3.0f);
            }
        }
        return;
    }

    // Phase 3 — Jump link execution: trigger jump() once when targeting a LinkJump waypoint.
    if (!m_pathNodeTypes.empty() && m_currentPathNode < m_pathNodeTypes.size() &&
        m_pathNodeTypes[m_currentPathNode] == Core::WaypointType::LinkJump &&
        !m_linkJumpTriggered) {
        ctx.self->jump();
        m_linkJumpTriggered = true;
        LOG_DEBUG("PatrolBehavior", "Jump link triggered toward ({},{},{})",
                  moveTarget.x, moveTarget.y, moveTarget.z);
    }

    // Phase 5 — Arrival deceleration: slow down only when approaching the FINAL
    // destination waypoint, NOT intermediate path nodes. Decelerating at every
    // node made slow NPCs (low walkSpeed) dip to 0.3x speed at each node; when
    // that fell below the walk-vs-idle animation threshold the FSM flickered
    // them into Idle mid-path, freezing the legs every node (live-caught on the
    // mocap wolf at walkSpeed 0.25 -> 0.075). Intermediate nodes are now passed
    // through at full speed; only the last node (the waypoint) decelerates.
    float effectiveSpeed = m_walkSpeed;
    bool finalApproach = m_pathNodes.empty()
                         || (m_currentPathNode + 1 >= m_pathNodes.size());
    if (finalApproach && distXZ < DECEL_RADIUS) {
        effectiveSpeed *= glm::clamp(distXZ / DECEL_RADIUS, 0.3f, 1.0f);
    }

    // Compute XZ direction toward current movement target and set velocity (gravity handles Y).
    // The NPC's capsule collider naturally slides over subcube-height steps (~0.333 blocks).
    glm::vec3 direction = glm::normalize(glm::vec3(diff.x, 0.0f, diff.z));

    // Phase 5 — NPC separation: push away from nearby NPCs to prevent piling up.
    if (ctx.entityRegistry) {
        auto nearby = ctx.entityRegistry->getEntitiesNear(pos, 1.5f);
        glm::vec3 separation(0.0f);
        for (const auto& [id, ent] : nearby) {
            if (ent == ctx.self) continue;
            // A corpse is not someone to keep apart from: steering away from a dead NPC in a corridor pushed the walker
            // into the wall until "blocked: no progress" (feedback 2026-12-28 EndarSpire2, set_npc_dead then walk_npc_to).
            if (const auto* hc = ent->getHealthComponent(); hc && !hc->isAlive()) continue;
            glm::vec3 away = pos - ent->getPosition();
            float dist = glm::length(away);
            if (dist > 0.01f && dist < 1.5f) {
                separation += (away / dist) * (1.0f - dist / 1.5f);
            }
        }
        // Add up to 30% of walk speed as separation offset
        float sepLen = glm::length(glm::vec2(separation.x, separation.z));
        if (sepLen > 0.01f) {
            glm::vec3 sepDir(separation.x / sepLen, 0.0f, separation.z / sepLen);
            direction = glm::normalize(direction + sepDir * 0.3f);
        }
    }

    ctx.self->setMoveVelocity(direction * effectiveSpeed);

    // Stuck detection: if NPC hasn't moved significantly in 1.5s, invalidate path and recompute.
    // After 5s still stuck (e.g. NavGrid has not yet updated), teleport to nearest safe cell.
    float distFromLast = glm::length(pos - m_lastLoggedPos);
    if (distFromLast < 0.1f) {
        m_stuckTimer += dt;
        if (m_stuckTimer > 5.0f && m_pathfinder && !m_usingGraph) {
            // Last-resort (legacy grid only): teleport to nearest non-nearWall cell
            auto* grid = m_pathfinder->getGrid();
            if (grid) {
                const Core::NavCell* safe = grid->findNearestNonWall(pos);
                if (safe) {
                    glm::vec3 safePos(safe->x + 0.5f, safe->surfaceY + 1.0f, safe->z + 0.5f);
                    LOG_WARN("PatrolBehavior", "STUCK RECOVERY (teleport): ({},{},{}) -> ({},{},{})",
                             pos.x, pos.y, pos.z, safePos.x, safePos.y, safePos.z);
                    ctx.self->setPosition(safePos);
                }
            }
            invalidatePath();
            m_stuckTimer = 0.0f;
            m_lastLoggedPos = pos;
        } else if (m_stuckTimer > 1.5f) {
            // Dynamic replan: obstacle may have appeared; recompute path
            LOG_WARN("PatrolBehavior", "STUCK (replan): pos=({},{},{}), pathNode={}/{}, wp={}",
                     pos.x, pos.y, pos.z,
                     m_currentPathNode, m_pathNodes.size(), m_currentWaypoint);
            invalidatePath();
            m_stuckTimer = 0.0f;
            m_lastLoggedPos = pos;
        }
    } else {
        m_stuckTimer = 0.0f;
        m_lastLoggedPos = pos;
    }

    // Phase 5 — Smooth turning: lerp yaw toward movement direction instead of instant snap.
    if (glm::length(glm::vec2(direction.x, direction.z)) > 0.01f) {
        float targetYaw = std::atan2(direction.x, direction.z);
        // Normalize angular difference to [-pi, pi]
        float diff_yaw = targetYaw - m_currentYaw;
        while (diff_yaw >  glm::pi<float>()) diff_yaw -= glm::two_pi<float>();
        while (diff_yaw < -glm::pi<float>()) diff_yaw += glm::two_pi<float>();
        m_currentYaw += diff_yaw * glm::clamp(TURN_SPEED * dt, 0.0f, 1.0f);
        ctx.self->setRotation(glm::angleAxis(m_currentYaw, glm::vec3(0, 1, 0)));
    }

    // Draw active path as cyan lines in F5 debug overlay
    if (ctx.raycastVisualizer && ctx.raycastVisualizer->isEnabled() && !m_pathNodes.empty()) {
        const glm::vec3 pathColor(0.0f, 0.9f, 0.9f);   // Cyan
        const glm::vec3 nodeColor(1.0f, 1.0f, 0.0f);   // Yellow node markers
        const float nodeHalf = 0.1f;
        glm::vec3 prev = pos + glm::vec3(0.0f, 0.5f, 0.0f);
        for (size_t i = m_currentPathNode; i < m_pathNodes.size(); ++i) {
            glm::vec3 node = m_pathNodes[i] + glm::vec3(0.0f, 0.5f, 0.0f);
            ctx.raycastVisualizer->addLine(prev, node, pathColor);
            // Small cross at each node
            ctx.raycastVisualizer->addLine(node - glm::vec3(nodeHalf, 0, 0), node + glm::vec3(nodeHalf, 0, 0), nodeColor);
            ctx.raycastVisualizer->addLine(node - glm::vec3(0, 0, nodeHalf), node + glm::vec3(0, 0, nodeHalf), nodeColor);
            prev = node;
        }
    }
}

void PatrolBehavior::setWanderMode(const glm::vec3& anchor, float radius,
                                   float minWait, float maxWait) {
    m_wander = true;
    m_wanderAnchor = anchor;
    m_wanderRadius = std::max(radius, 2.0f);
    m_wanderMinWait = minWait;
    m_wanderMaxWait = std::max(maxWait, minWait);
    static thread_local std::mt19937 rng(std::random_device{}());
    std::uniform_real_distribution<float> wDist(m_wanderMinWait, m_wanderMaxWait);
    m_waitTime = wDist(rng);
    m_waypoints = { pickWanderTarget() };
    m_currentWaypoint = 0;
    m_waiting = false;
    m_waitTimer = 0.0f;
    invalidatePath();
}

glm::vec3 PatrolBehavior::pickWanderTarget() {
    static thread_local std::mt19937 rng(std::random_device{}());
    std::uniform_real_distribution<float> angDist(0.0f, glm::two_pi<float>());
    std::uniform_real_distribution<float> rDist(0.0f, 1.0f);
    float ang = angDist(rng);
    // uniform-in-disk radius, floored at 2 units so the animal actually travels
    float rmin = std::min(2.0f, m_wanderRadius);
    // With a NavGraph known, only accept a point that stands on a walkable surface
    // (a random point inside a building or a wall is what sent the town's wanderers
    // into the walls - G-124). Up to 8 draws; the last draw is returned regardless.
    // kWanderMargin: a body-width inside the wall, so the target is reachable rather than
    // exactly on the clamp line.
    constexpr float kWanderMargin = 0.5f;
    for (int attempt = 0; attempt < 8; ++attempt) {
        float ang = angDist(rng);
        float r = rmin + (m_wanderRadius - rmin) * std::sqrt(rDist(rng));
        glm::vec3 cand(m_wanderAnchor.x + r * std::cos(ang), m_wanderAnchor.y,
                       m_wanderAnchor.z + r * std::sin(ang));
        if (m_playBounds.valid) {
            const glm::vec3 inside = m_playBounds.clamp(cand, kWanderMargin);
            if (inside != cand && attempt < 7) continue;   // draw again; the last draw is clamped
            cand = inside;
        }
        if (!m_lastGraph || attempt == 7 || m_lastGraph->surfaceAt(cand).valid()) return cand;
    }
    float r = rmin + (m_wanderRadius - rmin) * std::sqrt(rDist(rng));
    glm::vec3 last(m_wanderAnchor.x + r * std::cos(ang), m_wanderAnchor.y,
                   m_wanderAnchor.z + r * std::sin(ang));
    return m_playBounds.valid ? m_playBounds.clamp(last, kWanderMargin) : last;
}

void PatrolBehavior::onInteract(Entity* interactor) {
    LOG_INFO("PatrolBehavior", "NPC on patrol interacted with");
    // Pause patrol briefly on interaction (stop for one wait cycle)
    m_waiting = true;
    m_waitTimer = 0.0f;
}

void PatrolBehavior::onEvent(const std::string& eventType, const nlohmann::json& data) {
    // Could respond to "alarm" events by changing waypoints, etc.
}

void PatrolBehavior::setWaypoints(const std::vector<glm::vec3>& waypoints) {
    m_waypoints = waypoints;
    m_currentWaypoint = 0;
    m_waiting = false;
    m_waitTimer = 0.0f;
    m_pathComputed = false;
    m_pathNodes.clear();
    m_pathRadius.clear();
    m_pathNodeTypes.clear();
    m_currentPathNode = 0;
    m_linkJumpTriggered = false;
}

void PatrolBehavior::adoptGraphPath(NPCContext& ctx, Core::NavGraph::PathResult&& res,
                                    const glm::vec3& from, const glm::vec3& to) {
    const Core::NavAgentProfile agent;
    if (ctx.navGraph && res.waypoints.size() > 2 && res.arriveRadius.empty()) {
        m_pathNodes  = ctx.navGraph->smoothWaypoints(res.waypoints, agent);
        m_pathRadius = ctx.navGraph->arrivalRadii(m_pathNodes);
    } else {
        m_pathNodes  = std::move(res.waypoints);
        m_pathRadius = std::move(res.arriveRadius);
    }
    m_pathNodeTypes.assign(m_pathNodes.size(), Core::WaypointType::Normal);   // no jump links on the graph
    m_currentPathNode = 0;
    m_pathComputed = true;
    m_consecutiveFailedPaths = 0;
    LOG_DEBUG("PatrolBehavior", "NavGraph path: ({},{},{}) -> ({},{},{}), {} waypoints",
              from.x, from.y, from.z, to.x, to.y, to.z, m_pathNodes.size());
}

void PatrolBehavior::computePath(NPCContext& ctx, const glm::vec3& from, const glm::vec3& to) {
    m_pathComputed = true;
    m_pathNodes.clear();
    m_pathRadius.clear();
    m_currentPathNode = 0;

    // G-124: route on the NavGraph when the host built one (async via the PathService
    // when it runs, sync otherwise). The legacy grid below is only the no-graph fallback.
    if (ctx.pathService || ctx.navGraph) {
        const Core::NavAgentProfile agent;
        if (ctx.pathService) {
            if (m_pathPending && m_pathHandle) ctx.pathService->cancel(m_pathHandle);
            m_pathHandle  = ctx.pathService->requestPath(agent, from, to);
            m_pathPending = (m_pathHandle != 0);
            if (m_pathPending) return;        // adopted (or refused) when the result lands
        }
        if (ctx.navGraph) {
            auto res = ctx.navGraph->findPath(from, to, agent);
            if (res.found && !res.waypoints.empty()) { adoptGraphPath(ctx, std::move(res), from, to); return; }
            ++m_consecutiveFailedPaths;
            m_pathComputed = false;
            if (m_doorGrace > 0.0f) {   // a door we asked for is still opening: not a failure yet
                m_consecutiveFailedPaths = 0;
                m_pathRetryTimer = 0.25f;
                return;
            }
            if ((m_follow || m_goTo) && ctx.requestDoorTraversal &&
                ctx.requestDoorTraversal(from, to)) {
                m_consecutiveFailedPaths = 0;
                m_doorGrace = kDoorGraceSeconds;
                m_pathRetryTimer = 0.25f;
                LOG_INFO("PatrolBehavior", "Follow route requested a nearby door after no-path");
                return;
            }
            if (m_wander) {
                // A wander target the graph cannot reach: pick another instead of walking
                // into the wall it sits behind (the town's "NPCs walk into buildings").
                m_waypoints = { pickWanderTarget() };
                m_currentWaypoint = 0;
                m_pathRetryTimer = 0.25f;
                return;
            }
            m_pathRetryTimer = PATH_RETRY_DELAY;
            LOG_WARN("PatrolBehavior", "NavGraph: no route ({}/{}) from ({},{},{}) to ({},{},{})",
                     m_consecutiveFailedPaths, PATH_FAILURE_RETREAT, from.x, from.y, from.z, to.x, to.y, to.z);
            return;
        }
    }

    if (!m_pathfinder) {
        LOG_WARN("PatrolBehavior", "No pathfinder set — direct-line fallback from ({},{},{}) to ({},{},{})",
                 from.x, from.y, from.z, to.x, to.y, to.z);
        return; // No pathfinder = direct-line fallback
    }

    auto result = m_pathfinder->findPath(from, to);
    if (result.found && !result.waypoints.empty()) {
        m_pathNodes = std::move(result.waypoints);
        m_pathNodeTypes = std::move(result.waypointTypes);
        // Ensure types vector is always same length as nodes
        m_pathNodeTypes.resize(m_pathNodes.size(), Core::WaypointType::Normal);
        m_consecutiveFailedPaths = 0; // Reset failure counter on success
        LOG_INFO("PatrolBehavior", "Path found: ({},{},{}) -> ({},{},{}), {} waypoints, {} nodes expanded",
                 from.x, from.y, from.z, to.x, to.y, to.z,
                 m_pathNodes.size(), result.nodesExpanded);
        for (size_t wi = 0; wi < m_pathNodes.size(); ++wi) {
            LOG_DEBUG("PatrolBehavior", "  wp[{}]: ({},{},{})", wi,
                      m_pathNodes[wi].x, m_pathNodes[wi].y, m_pathNodes[wi].z);
        }
    } else {
        ++m_consecutiveFailedPaths;
        m_pathComputed = false;

        // WANDER (world-look D1, "animals not always patrolling"): a wander NPC carries exactly
        // ONE waypoint, so the retreat branch below can never fire — a failed find used to drop
        // into the 2-second retry loop against the SAME random target at zero velocity, forever.
        // Measured live on ProvingGrounds: 40k "findPath failed: startCell=NULL" in 10 minutes
        // with every fauna NPC frozen, because FaunaSpawner follows the camera far outside the
        // once-built ≤512² NavGrid region (which never grows into streamed chunks). Off-grid
        // open terrain is exactly where straight-line steering works — pathfinder-less animals
        // always roamed fine — so walk this leg DIRECT instead: mark the path computed with no
        // nodes and the update loop's direct-line branch takes over; arrival re-rolls a fresh
        // target as usual, and the stuck-recovery teleport stays as the backstop if the straight
        // line meets a wall. Patrol routes (multi-waypoint, hand-authored) keep strict pathing.
        // DEBUG, not WARN: this fires once per wander leg for every animal beyond the nav
        // region — as a WARN it was the dominant line in the log (the TerrainIK lesson).
        if (m_wander) {
            m_pathComputed = true;
            m_consecutiveFailedPaths = 0;
            LOG_DEBUG("PatrolBehavior",
                      "Wander path unavailable — walking leg direct: ({},{},{}) -> ({},{},{})",
                      from.x, from.y, from.z, to.x, to.y, to.z);
            return;
        }

        if (m_consecutiveFailedPaths >= PATH_FAILURE_RETREAT && m_waypoints.size() > 1) {
            // Path is blocked — retreat to previous waypoint and wait before retrying
            size_t prevWP = (m_currentWaypoint + m_waypoints.size() - 1) % m_waypoints.size();
            LOG_WARN("PatrolBehavior",
                     "Path blocked {} times — retreating from wp {} to wp {}",
                     m_consecutiveFailedPaths, m_currentWaypoint, prevWP);
            m_currentWaypoint = prevWP;
            m_consecutiveFailedPaths = 0;
            m_pathRetryTimer = RETREAT_RETRY_DELAY; // Longer pause at retreat point
        } else {
            m_pathRetryTimer = PATH_RETRY_DELAY;
            LOG_WARN("PatrolBehavior", "Path NOT found ({}/{}): ({},{},{}) -> ({},{},{}), {} nodes expanded",
                     m_consecutiveFailedPaths, PATH_FAILURE_RETREAT,
                     from.x, from.y, from.z, to.x, to.y, to.z, result.nodesExpanded);
        }
    }
}

void PatrolBehavior::validateAheadOfPath() {
    if (!m_pathfinder) return;
    const Core::NavGrid* grid = m_pathfinder->getGrid();
    if (!grid) return;

    // Check the next PROBE_LOOKAHEAD nodes against the live NavGrid.
    // If any node's cell is now non-walkable or surfaceY has shifted significantly,
    // invalidate immediately so the path is replanned within PROBE_INTERVAL frames.
    size_t probeEnd = std::min(m_currentPathNode + static_cast<size_t>(PROBE_LOOKAHEAD),
                               m_pathNodes.size());
    for (size_t i = m_currentPathNode; i < probeEnd; ++i) {
        const glm::vec3& wp = m_pathNodes[i];
        int cx = static_cast<int>(std::floor(wp.x));
        int cz = static_cast<int>(std::floor(wp.z));
        const Core::NavCell* cell = grid->getCell(cx, cz);

        bool invalid = !cell ||
                       !cell->walkable ||
                       std::abs(cell->surfaceY - static_cast<int>(wp.y - 1.0f)) > 1;
        if (invalid) {
            LOG_DEBUG("PatrolBehavior",
                      "Probe invalidated path at node {}: cell({},{}) walkable={} surfaceY={}",
                      i, cx, cz,
                      cell ? cell->walkable : false,
                      cell ? cell->surfaceY : -1);
            invalidatePath();
            return;
        }
    }
}

void PatrolBehavior::updatePerception(float dt, NPCContext& ctx, const glm::vec3& forward) {
    if (!ctx.self || !ctx.entityRegistry) return;

    glm::vec3 pos = ctx.self->getPosition();

    // Wire voxel line-of-sight check if ChunkManager is available
    if (ctx.chunkManager && !m_perception.losCheck) {
        m_perception.losCheck = [cm = ctx.chunkManager](const glm::vec3& from, const glm::vec3& to) -> bool {
            glm::vec3 dir = to - from;
            float dist = glm::length(dir);
            if (dist < 0.01f) return true;
            dir /= dist;

            const float step = 0.5f;
            int steps = static_cast<int>(dist / step);
            for (int i = 1; i < steps; ++i) {
                glm::vec3 p = from + dir * (step * static_cast<float>(i));
                glm::ivec3 voxel(static_cast<int>(std::floor(p.x)),
                                 static_cast<int>(std::floor(p.y)),
                                 static_cast<int>(std::floor(p.z)));
                if (cm->hasVoxelAt(voxel)) {
                    return false;
                }
            }
            return true;
        };
    }

    // Wire debug cone visualization if RaycastVisualizer is available and enabled
    if (ctx.raycastVisualizer && ctx.raycastVisualizer->isEnabled() && !m_perception.debugConeDraw) {
        m_perception.debugConeDraw = [viz = ctx.raycastVisualizer](
            const glm::vec3& npcPos, const glm::vec3& npcForward,
            float range, float halfAngleDeg, bool hasThreat)
        {
            glm::vec3 eye = npcPos + glm::vec3(0.0f, 1.5f, 0.0f);
            glm::vec3 color = hasThreat ? glm::vec3(1.0f, 0.2f, 0.2f) : glm::vec3(0.2f, 1.0f, 0.3f);

            glm::vec3 fwd2d(npcForward.x, 0.0f, npcForward.z);
            float fwdLen = glm::length(fwd2d);
            if (fwdLen > 0.001f) fwd2d /= fwdLen;
            else fwd2d = glm::vec3(0, 0, 1);

            float halfRad = glm::radians(halfAngleDeg);
            constexpr int NUM_SEGMENTS = 12;

            std::vector<glm::vec3> edgePoints;
            for (int i = 0; i <= NUM_SEGMENTS; ++i) {
                float t = static_cast<float>(i) / static_cast<float>(NUM_SEGMENTS);
                float angle = -halfRad + t * 2.0f * halfRad;
                float cosA = std::cos(angle);
                float sinA = std::sin(angle);
                glm::vec3 dir(fwd2d.x * cosA + fwd2d.z * sinA,
                              0.0f,
                              -fwd2d.x * sinA + fwd2d.z * cosA);
                edgePoints.push_back(eye + dir * range);
            }

            for (int i = 0; i <= NUM_SEGMENTS; i += 3) {
                viz->addLine(eye, edgePoints[i], color);
            }
            for (int i = 0; i < NUM_SEGMENTS; ++i) {
                viz->addLine(edgePoints[i], edgePoints[i + 1], color);
            }

            glm::vec3 fwdColor = hasThreat ? glm::vec3(1.0f, 0.5f, 0.0f) : glm::vec3(0.5f, 1.0f, 0.5f);
            viz->addLine(eye, eye + fwd2d * range, fwdColor);
        };
    } else if (ctx.raycastVisualizer && !ctx.raycastVisualizer->isEnabled()) {
        m_perception.debugConeDraw = nullptr;
    }

    m_perception.update(dt, pos, forward, ctx.selfId, *ctx.entityRegistry);
}

} // namespace Scene
} // namespace Phyxel
