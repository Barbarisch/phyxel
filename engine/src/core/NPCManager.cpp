#include "core/NPCManager.h"
#include "core/NavGrid.h"
#include "core/AStarPathfinder.h"
#include "core/ChunkManager.h"
#include "core/voxfound/WorldReads.h"
#include "scene/NPCEntity.h"
#include "scene/AnimatedVoxelCharacter.h"
#include <chrono>
#include "scene/behaviors/IdleBehavior.h"
#include "scene/behaviors/PatrolBehavior.h"
#include "scene/behaviors/BehaviorTreeBehavior.h"
#include "scene/behaviors/ScheduledBehavior.h"
#include "scene/behaviors/StoryDrivenBehavior.h"
#include "scene/behaviors/CombatBehavior.h"
#include "scene/behaviors/RangedCasterBehavior.h"
#include "scene/behaviors/RangedWeaponBehavior.h"
#include "ai/Schedule.h"
#include "core/EntityRegistry.h"
#include "physics/PhysicsWorld.h"
#include "graphics/LightManager.h"
#include "graphics/DayNightCycle.h"
#include "graphics/AnimationSystem.h"
#include "utils/Logger.h"
#include <limits>
#include <cmath>
#include <algorithm>
#include <array>
#include <iterator>
#include <set>

namespace Phyxel {
namespace Core {

NPCManager::~NPCManager() = default;

void NPCManager::setDoorTraversalRequest(DoorTraversalRequest request) {
    m_doorTraversalRequest = std::move(request);
    for (auto& [name, npc] : m_npcs)
        npc->setDoorTraversalRequest(m_doorTraversalRequest);
}

namespace {
/// Shared by both spawn paths. Returns false when the caller must NOT spawn.
/// Mutates `position` to the resolved one when the request was embedded.
bool applySpawnGate(const SolidAABBFn& solid, bool allowEmbedded, const std::string& name,
                    glm::vec3& position) {
    if (allowEmbedded || !solid) return true;   // escape hatch, or no world to check against
    const SpawnResult sr = resolveSpawn(solid, position);
    if (!sr.ok()) {
        LOG_ERROR("NPCManager", "Refusing to spawn NPC '{}': {}", name, sr.reason);
        return false;
    }
    if (sr.outcome == SpawnOutcome::Relocated) {
        LOG_WARN("NPCManager", "NPC '{}' spawn adjusted: {}", name, sr.reason);
        position = sr.position;
    }
    return true;
}

/// SECOND PASS, with the body that actually exists. applySpawnGate necessarily runs
/// BEFORE construction, so it can only assume the humanoid default -- but a species'
/// real capsule is resolved by resizeController() during construction, from the loaded
/// skeleton. For fauna (BodyPlan clamps half-width to [0.12, 0.60]) that default is
/// wrong by up to 2.4x, so a gap a humanoid fits can leave a wolf or dragon embedded in
/// the walls either side. Re-check here and reposition; refuse only if the real body
/// cannot be placed at all. No-op for anything close to humanoid.
bool verifySpawnForRealBody(const SolidAABBFn& solid, bool allowEmbedded,
                            const std::string& name, Scene::NPCEntity* npc) {
    if (allowEmbedded || !solid || !npc) return true;
    auto* ch = npc->getAnimatedCharacter();
    if (!ch) return true;
    CharacterBounds body;
    body.halfWidth = ch->getControllerHalfWidth();
    body.height = ch->getControllerHalfHeight() * 2.0f;
    const glm::vec3 at = npc->getPosition();
    const SpawnResult sr = verifyPlacedBody(solid, at, body);
    if (sr.outcome == SpawnOutcome::Clear) return true;   // the common case: nothing to do
    if (!sr.ok()) {
        LOG_ERROR("NPCManager", "Refusing to spawn '{}': its REAL body ({}m half-width, {}m "
                  "tall) is inside static geometry and no clear position was found",
                  name, body.halfWidth, body.height);
        return false;
    }
    LOG_WARN("NPCManager", "'{}' re-placed for its real body ({}m half-width): {}",
             name, body.halfWidth, sr.reason);
    npc->setPosition(sr.position);
    return true;
}

}  // namespace

SolidAABBFn NPCManager::staticSolidQuery() const {
    Physics::VoxelDynamicsWorld* vw = m_physicsWorld ? m_physicsWorld->getVoxelWorld() : nullptr;
    if (!vw) return {};   // no world to check against -> the gate stands down (see SpawnGate.h)
    return [vw](const glm::vec3& lo, const glm::vec3& hi) {
        return vw->anyStaticSolidInAABB(lo, hi);
    };
}

std::unique_ptr<Scene::NPCBehavior> NPCManager::makeBehavior(NPCBehaviorType behaviorType,
                                                           const std::vector<glm::vec3>& waypoints,
                                                           float walkSpeed, float waitTime,
                                                           const glm::vec3& anchor) {
    std::unique_ptr<Scene::NPCBehavior> behavior;

    switch (behaviorType) {
        case NPCBehaviorType::Patrol:
            behavior = std::make_unique<Scene::PatrolBehavior>(waypoints, walkSpeed, waitTime);
            break;
        case NPCBehaviorType::Wander: {
            // Roam near the spawn anchor. Default radius here; FaunaSpawner
            // overrides per-species via spawnNPCWithBehavior.
            auto patrol = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, walkSpeed, waitTime);
            patrol->setWanderMode(anchor, 12.0f);
            behavior = std::move(patrol);
            break;
        }
        case NPCBehaviorType::Follow: {
            // Party companion: follow the player entity. Speed 4.5 outruns the
            // default walk pace so the follower closes distance (convergence is
            // measured at L4, and the follow-mode catch-up teleport backstops a
            // sprinting player); waitTime is irrelevant in follow mode.
            auto follow = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, 4.5f, 0.0f);
            follow->setFollowMode("player");
            behavior = std::move(follow);
            break;
        }
        case NPCBehaviorType::BehaviorTree:
            behavior = std::make_unique<Scene::BehaviorTreeBehavior>();
            break;
        case NPCBehaviorType::Scheduled:
            behavior = std::make_unique<Scene::ScheduledBehavior>(AI::Schedule::defaultSchedule());
            break;
        case NPCBehaviorType::Combat:
            behavior = std::make_unique<Scene::CombatBehavior>();
            break;
        case NPCBehaviorType::RangedCaster: {
            // Loadout (spells/faction/tuning) is applied by the host after
            // spawn via getBehavior() — same pattern as CombatBehavior's
            // weapon + faction. The cast hook is attached HERE so every caster
            // routes damage through the host funnel by default.
            auto rc = std::make_unique<Scene::RangedCasterBehavior>();
            if (m_casterCastHook) rc->setCastHook(m_casterCastHook);
            behavior = std::move(rc);
            break;
        }
        case NPCBehaviorType::RangedWeapon: {
            auto ranged = std::make_unique<Scene::RangedWeaponBehavior>();
            if (m_rangedWeaponFireHook) ranged->setFireHook(m_rangedWeaponFireHook);
            if (m_rangedWeaponPoseHook) ranged->setPoseHook(m_rangedWeaponPoseHook);
            behavior = std::move(ranged);
            break;
        }
        case NPCBehaviorType::Idle:
        default:
            behavior = std::make_unique<Scene::IdleBehavior>();
            break;
    }

    return behavior;
}

Scene::NPCEntity* NPCManager::spawnNPC(const std::string& name, const std::string& animFile,
                                        const glm::vec3& position, NPCBehaviorType behaviorType,
                                        const std::vector<glm::vec3>& waypoints,
                                        float walkSpeed, float waitTime,
                                        const Scene::CharacterAppearance& appearance) {
    auto behavior = makeBehavior(behaviorType, waypoints, walkSpeed, waitTime, position);
    return spawnNPCWithBehavior(name, animFile, position, std::move(behavior), appearance);
}

Scene::NPCEntity* NPCManager::spawnNPCWithBehavior(const std::string& name, const std::string& animFileIn,
                                                     const glm::vec3& position,
                                                     std::unique_ptr<Scene::NPCBehavior> behavior,
                                                     const Scene::CharacterAppearance& appearance) {
    // Default an empty anim file exactly like the game.json loader does — the
    // two spawn paths had two conventions, and an ""-spawned NPC has NO RIG,
    // which silently stalls turn-based combat when the TurnActor can't bind
    // its body (the Hearthvale companion-respawn hunt, 2026-08-19).
    const std::string animFile = animFileIn.empty()
        ? std::string("resources/animated_characters/humanoid.anim") : animFileIn;
    if (m_npcs.count(name)) {
        LOG_WARN("NPCManager", "NPC '{}' already exists", name);
        return nullptr;
    }

    if (!m_physicsWorld) {
        LOG_ERROR("NPCManager", "Cannot spawn NPC '{}': PhysicsWorld not set", name);
        return nullptr;
    }

    // SPAWN GATE: never create a character inside static geometry (see SpawnGate.h).
    glm::vec3 spawnPos = position;
    if (!applySpawnGate(staticSolidQuery(), m_allowEmbeddedSpawns, name, spawnPos))
        return nullptr;

    auto npc = std::make_unique<Scene::NPCEntity>(m_physicsWorld, spawnPos, name, animFile, appearance);
    if (auto* ch = npc->getAnimatedCharacter()) ch->setWaterHooks(m_waterHooks);  // tangible-water E
    npc->setBehavior(std::move(behavior));

    // Wire pathfinder to PatrolBehavior if available
    if (m_pathfinder) {
        if (auto* patrol = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
            patrol->setPathfinder(m_pathfinder.get());
        }
    }

    // Register with EntityRegistry
    std::string entityId = "npc_" + name;
    if (m_entityRegistry) {
        m_entityRegistry->registerEntity(npc.get(), entityId, "npc");
    }

    // Desynchronise this NPC's looping locomotion from every other NPC's.
    // Hashed from the id so it is STABLE across re-entries into Walk (and
    // across runs) rather than random per state change — a character whose
    // phase jumped every time it started walking would twitch. Without this a
    // crowd that changes state together marches in perfect lockstep and reads
    // as one puppet driving every body.
    if (auto* ch = npc->getAnimatedCharacter())
        ch->setPhaseJitterSeed(
            Scene::AnimatedVoxelCharacter::phaseSeedForId(entityId));

    // Wire context
    npc->setContext(m_entityRegistry, m_lightManager, m_speechBubbleManager, entityId, m_dayNightCycle, m_locationRegistry, m_chunkManager, m_raycastVisualizer);
    npc->setDoorTraversalRequest(m_doorTraversalRequest);
    npc->setCombatSystem(m_combatSystem);
    if (m_navGraph) npc->setNavGraph(m_navGraph.get());
    if (m_pathService) npc->setPathService(m_pathService.get());

    auto* rawPtr = npc.get();
    m_npcs[name] = std::move(npc);

    // The gate ran pre-construction against the humanoid default; the species' real
    // capsule exists only now, so check the body that actually got built.
    if (!verifySpawnForRealBody(staticSolidQuery(), m_allowEmbeddedSpawns, name, rawPtr)) {
        // removeNPC, NOT a bare m_npcs.erase: registerEntity() was handed this entity's
        // raw pointer ABOVE, so erasing the unique_ptr alone frees the object while
        // EntityRegistry keeps pointing at it -- a use-after-free for any registry
        // lookup/iteration, and it also poisons the id (registerEntity rejects
        // duplicates, and its return is unchecked here). removeNPC unregisters, drops
        // the attached light, then erases. (solution-auditor, round 7.)
        removeNPC(name);
        return nullptr;
    }

    LOG_INFO("NPCManager", "Spawned NPC '{}' at ({}, {}, {})", name, spawnPos.x, spawnPos.y, spawnPos.z);
    return rawPtr;
}

bool NPCManager::removeNPC(const std::string& name) {
    auto it = m_npcs.find(name);
    if (it == m_npcs.end()) return false;

    // Unregister from EntityRegistry
    std::string entityId = "npc_" + name;
    if (m_entityRegistry) {
        m_entityRegistry->unregisterEntity(entityId);
    }

    // Remove attached light
    if (it->second->getAttachedLightId() >= 0 && m_lightManager) {
        m_lightManager->removeLight(it->second->getAttachedLightId());
    }

    m_npcs.erase(it);
    LOG_INFO("NPCManager", "Removed NPC '{}'", name);
    return true;
}

Scene::NPCEntity* NPCManager::getNPC(const std::string& name) const {
    auto it = m_npcs.find(name);
    return (it != m_npcs.end()) ? it->second.get() : nullptr;
}

std::vector<std::string> NPCManager::getAllNPCNames() const {
    std::vector<std::string> names;
    names.reserve(m_npcs.size());
    for (const auto& [name, _] : m_npcs) {
        names.push_back(name);
    }
    return names;
}

void NPCManager::update(float deltaTime) {
    drainNavFocus();   // navigation round the walker (pm_chain879.txt); nothing without a focus
    using Clock = std::chrono::high_resolution_clock;
    const auto tSepStart = Clock::now();
    m_updateStats = UpdateStats{};
    m_updateStats.npcCount = static_cast<uint32_t>(m_npcs.size());
    Scene::AnimatedVoxelCharacter::consumeFullUpdateCount();   // reset for this frame
    Scene::AnimatedVoxelCharacter::beginFrame(
        Scene::AnimatedVoxelCharacter::getUpdateTickBudget());

    // Separation pushes: NPCs have no local avoidance, so simultaneous schedule
    // transitions pile bodies into pinch points (measured: an 11-NPC jam at the
    // tavern-corner fence). XZ repulsion published to each behavior's blackboard
    // ("sepPush"); movers blend it into their steering.
    //
    // This was O(n²), which the original comment flagged as needing "a spatial grid
    // before city-scale populations". Measured at n=1024: 524k pairs/frame cost ~42 ms
    // — by far the largest single cost in the frame, and completely invisible at the
    // village scale (n≈14) it was written for. Now a uniform XZ hash grid at the
    // interaction radius, so each NPC only tests the 3x3 cells around it: O(n) for
    // realistic densities, and identical results (same pairs, same pushes).
    {
        constexpr float kSepRadius = 1.4f;
        const size_t n = m_npcs.size();

        std::vector<Scene::NPCEntity*> ents;
        std::vector<glm::vec3> pos;
        std::vector<glm::vec3> push(n, glm::vec3(0.0f));
        ents.reserve(n); pos.reserve(n);
        for (auto& [name, npc] : m_npcs) {
            ents.push_back(npc.get());
            pos.push_back(npc->getPosition());
        }

        // Cell size == radius, so any pair within kSepRadius shares or neighbours a cell.
        auto cellKey = [](int cx, int cz) -> int64_t {
            return (static_cast<int64_t>(cx) << 32) ^ static_cast<uint32_t>(cz);
        };
        std::unordered_map<int64_t, std::vector<int>> grid;
        grid.reserve(n * 2);
        std::vector<std::pair<int,int>> cell(n);
        for (size_t i = 0; i < n; ++i) {
            const int cx = static_cast<int>(std::floor(pos[i].x / kSepRadius));
            const int cz = static_cast<int>(std::floor(pos[i].z / kSepRadius));
            cell[i] = {cx, cz};
            grid[cellKey(cx, cz)].push_back(static_cast<int>(i));
        }

        for (size_t i = 0; i < n; ++i) {
            const auto [cx, cz] = cell[i];
            for (int dx = -1; dx <= 1; ++dx) {
                for (int dz = -1; dz <= 1; ++dz) {
                    auto it = grid.find(cellKey(cx + dx, cz + dz));
                    if (it == grid.end()) continue;
                    for (int j : it->second) {
                        if (static_cast<size_t>(j) <= i) continue;   // each pair once
                        glm::vec2 d(pos[i].x - pos[j].x, pos[i].z - pos[j].z);
                        float dist = glm::length(d);
                        if (dist >= kSepRadius) continue;
                        const glm::vec2 dir = dist > 0.01f
                            ? d / dist
                            : glm::vec2(((i * 2654435761u) % 7) / 3.5f - 1.0f, 1.0f);  // coincident: split deterministically
                        const float p = (kSepRadius - dist) / kSepRadius;              // 0..1
                        push[i] += glm::vec3(dir.x, 0.0f, dir.y) * p;
                        push[j] -= glm::vec3(dir.x, 0.0f, dir.y) * p;
                    }
                }
            }
        }

        for (size_t i = 0; i < n; ++i)
            if (auto* bt = dynamic_cast<Scene::BehaviorTreeBehavior*>(ents[i]->getBehavior()))
                bt->getBlackboard().set("sepPush", push[i]);
    }

    m_updateStats.separationMs =
        std::chrono::duration<double, std::milli>(Clock::now() - tSepStart).count();

    // Split behaviour from character update: the behaviour tick is NOT update-LOD
    // gated, so a distant crowd can still cost full price there even when every
    // character defers its pose evaluation.
    const auto tUpdStart = Clock::now();
    for (auto& [name, npc] : m_npcs) {
        npc->update(deltaTime);
    }
    m_updateStats.characterMs =
        std::chrono::duration<double, std::milli>(Clock::now() - tUpdStart).count();
    m_updateStats.fullCharacterTicks = Scene::AnimatedVoxelCharacter::consumeFullUpdateCount();

    // Social simulation tick (runs at reduced frequency)
    m_socialTickTimer -= deltaTime;
    if (m_socialTickTimer <= 0.0f) {
        m_socialTickTimer = SOCIAL_TICK_INTERVAL;

        // Convert real seconds to game hours for social system update
        float deltaHours = 0.0f;
        if (m_dayNightCycle) {
            float dayLen = m_dayNightCycle->getDayLengthSeconds();
            if (dayLen > 0.0f) {
                deltaHours = SOCIAL_TICK_INTERVAL * (24.0f / dayLen) * m_dayNightCycle->getTimeScale();
            }
        }

        if (deltaHours > 0.0f) {
            // Update per-NPC needs and worldview decay
            for (auto& [name, npc] : m_npcs) {
                npc->getNeeds().update(deltaHours);
                npc->getWorldView().update(deltaHours);
            }

            // Decay relationships toward neutral
            m_relationships.update(deltaHours);

            // Build participant list and run social interactions
            std::vector<AI::SocialParticipant> participants;
            for (auto& [name, npc] : m_npcs) {
                AI::SocialParticipant p;
                p.id = name;
                p.position = npc->getPosition();
                p.needs = &npc->getNeeds();
                p.worldView = &npc->getWorldView();
                // Read currentActivity from behavior blackboard if available
                if (auto* btBehavior = dynamic_cast<Scene::BehaviorTreeBehavior*>(npc->getBehavior())) {
                    p.currentActivity = btBehavior->getBlackboard().getString("currentActivity", "Wander");
                }
                participants.push_back(p);
            }
            m_socialSystem.update(deltaHours, participants, m_relationships);
        }
    }

    updateTorches(deltaTime);
}

TorchPolicy NPCManager::resolvedTorchPolicy(const Scene::NPCEntity& npc) const {
    return NpcTorchPolicy::resolve(npc.torchState().policy, m_defaultTorch, npc.isHostile(),
                                   !npc.getMonsterId().empty());
}

// Torches (NpcTorchPolicy): light or put out each NPC's torch from the SUN'S ELEVATION and a
// world-state shelter scan. Only the carried item changes here; NpcHeldItems draws it and
// registers its flame + light. A carried item other than the torch is never touched.
void NPCManager::updateTorches(float deltaTime) {
    if (m_dayNightCycle) {
        const glm::vec3 toSun = -m_dayNightCycle->getSunDirection();
        const float elev = glm::degrees(std::asin(glm::clamp(toSun.y, -1.0f, 1.0f)));
        m_torchNight = NpcTorchPolicy::updateNight(m_torchNight, elev);
    } else {
        m_torchNight = false;   // no clock, no night
    }
    ChunkManager* cm = m_chunkManager;
    const NpcTorchPolicy::MicroSampler solid = cm
        ? NpcTorchPolicy::MicroSampler([cm](const glm::ivec3& m) { return cm->occupiedMicro(m); })
        : NpcTorchPolicy::MicroSampler();
    for (auto& [name, npc] : m_npcs) {
        if (!npc) continue;
        Core::NpcTorchState& ts = npc->torchState();
        const TorchPolicy p = resolvedTorchPolicy(*npc);
        // The shelter only matters when it can change the answer: "night" by night, "dark"
        // always. Otherwise stop scanning and forget the latch, so the next scan is taken as-is
        // (an NPC already inside at nightfall does not light up for the latch time).
        const bool needShelter = (p == TorchPolicy::Dark) || (p == TorchPolicy::Night && m_torchNight);
        if (needShelter) {
            ts.scanTimer -= deltaTime;
            if (!ts.known || ts.scanTimer <= 0.0f) {
                const float since = NpcTorchPolicy::kScanInterval - ts.scanTimer;
                ts.scanTimer = NpcTorchPolicy::kScanInterval;
                const bool raw = NpcTorchPolicy::scanShelter(solid, npc->getPosition()).indoors();
                NpcTorchPolicy::updateIndoors(ts, raw, since);
            }
        } else {
            ts.known = false;
            ts.pending = 0.0f;
            ts.indoors = false;
        }
        const bool want = NpcTorchPolicy::wantsTorch(p, m_torchNight, ts.indoors);
        // The policy only puts out a torch it lit: a torch a script or a game.json handed the
        // NPC stays in its hand at noon, and anything else carried is never replaced.
        const std::string& carried = npc->getCarriedItem();
        if (ts.lit && carried != NpcTorchPolicy::kTorchItemId) ts.lit = false;   // taken away elsewhere
        if (want && carried.empty()) {
            npc->setCarriedItem(NpcTorchPolicy::kTorchItemId);
            ts.lit = true;
        } else if (!want && ts.lit) {
            npc->setCarriedItem("");
            ts.lit = false;
        }
    }
}

void NPCManager::buildNavGrid() {
    if (!m_chunkManager) {
        LOG_WARN("NPCManager", "Cannot build NavGrid: ChunkManager not set");
        return;
    }

    // Determine XZ bounds from all loaded chunk origins (F7.1: the new store's chunks when the reads are routed to it)
    std::vector<glm::ivec3> coords;
    if (const auto* reads = m_chunkManager->voxFoundReads()) coords = reads->chunks();   // (no Chunk store since D4)
    if (coords.empty()) {
        LOG_WARN("NPCManager", "Cannot build NavGrid: no chunks loaded");
        return;
    }

    glm::ivec2 minXZ(std::numeric_limits<int>::max());
    glm::ivec2 maxXZ(std::numeric_limits<int>::min());
    for (const glm::ivec3& coord : coords) {
        glm::ivec3 origin = ChunkManager::chunkCoordToOrigin(coord);
        minXZ.x = std::min(minXZ.x, origin.x);
        minXZ.y = std::min(minXZ.y, origin.z);
        maxXZ.x = std::max(maxXZ.x, origin.x + 31);
        maxXZ.y = std::max(maxXZ.y, origin.z + 31);
    }

    // Guard against an unbounded build. Streaming persists chunks across the whole
    // explored world, so the bounding box of all loaded chunks can span thousands of cells
    // per axis; NavGrid + NavGraph build one cell per (x,z) column, making this O(area) —
    // it effectively hangs (e.g. a streamed world spanning ~1500x1300 columns never
    // finishes). Cap the region to a sane extent centred on the bounds so the build stays
    // bounded. NPCs outside the capped region get no nav until per-region/streamed nav lands.
    constexpr int kMaxNavHalfExtent = 256; // -> at most 512x512 columns
    const glm::ivec2 span = maxXZ - minXZ;
    if (span.x > 2 * kMaxNavHalfExtent || span.y > 2 * kMaxNavHalfExtent) {
        const glm::ivec2 center = (minXZ + maxXZ) / 2;
        minXZ = center - glm::ivec2(kMaxNavHalfExtent);
        maxXZ = center + glm::ivec2(kMaxNavHalfExtent);
        LOG_WARN_FMT("NPCManager", "NavGrid region clamped to [" << minXZ.x << "," << minXZ.y
                     << "]..[" << maxXZ.x << "," << maxXZ.y << "] - loaded chunks span too far "
                     "(streamed world?); NPCs outside this region have no nav");
    }

    buildNavOver(minXZ, maxXZ);
}

void NPCManager::refreshNavRegion(const glm::ivec2& minIn, const glm::ivec2& maxIn, bool surroundings) {
    if (!m_chunkManager) {
        LOG_WARN("NPCManager", "Cannot refresh the nav region: ChunkManager not set");
        return;
    }
    const glm::ivec2 minXZ = glm::min(minIn, maxIn);
    const glm::ivec2 maxXZ = glm::max(minIn, maxIn);
    if (!m_navGrid || !m_navGraph || !m_pathService) {
        if (!surroundings) {
            // Box-only: the ordinary build, over THIS box and nothing else.
            buildNavOver(minXZ, maxXZ);
            return;
        }
        // The default (pm_chain854.txt): nothing exists yet, so the ORDINARY build runs first - the
        // coverage every caller had before this method existed (the loaded chunks' capped box).
        // The box is then refreshed in place below only if that build did not cover it.
        buildNavGrid();
        if (!m_navGrid || !m_navGraph || !m_pathService) { buildNavOver(minXZ, maxXZ); return; }
        if (m_navGrid->getCell(minXZ.x, minXZ.y) && m_navGrid->getCell(maxXZ.x, maxXZ.y) &&
            m_navGrid->getCell(minXZ.x, maxXZ.y) && m_navGrid->getCell(maxXZ.x, minXZ.y))
            return;   // the ordinary build read this same world over the whole box
    }
    const auto t0 = std::chrono::high_resolution_clock::now();
    // The overlay first, so the columns rebuilt below sample the current props. Safe with
    // the path worker running: the occupancy callbacks are only invoked from the build
    // paths (this thread); queries read stored surfaces and edges.
    rasterizeNavObstacles();
    m_navGrid->rebuildRegion(minXZ.x, minXZ.y, maxXZ.x, maxXZ.y, /*insertMissing=*/true);
    refreshGraphAndPathsIn(minXZ, maxXZ);
    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::high_resolution_clock::now() - t0).count();
    LOG_INFO("NPCManager", "Refreshed nav region XZ [{},{}] to [{},{}] in {} ms: grid {} cells, graph {} columns",
             minXZ.x, minXZ.y, maxXZ.x, maxXZ.y, static_cast<int>(ms),
             m_navGrid->cellCount(), m_navGraph->columnCount());
}

// ---------------------------------------------------------------------------------------
// Navigation that follows a walker (pm_chain879.txt).
// ---------------------------------------------------------------------------------------
// PORTED (voxfound): "which chunks are loaded" is the switched world's residency (WorldReads). The rescan
// trigger was the loaded chunk COUNT; WorldReads offers no revision or change signal, so it is a signature of
// its chunk list - the count mixed with the list's first and last coordinates (a region shift that keeps the
// count moves both ends). Not a proof of change: a shift that keeps count and both ends is missed.
static size_t navResidencySignature(const ChunkManager* cm) {
    const VoxFound::WorldReads* reads = cm ? cm->voxFoundReads() : nullptr;
    if (!reads) return 0;
    const std::vector<glm::ivec3>& cs = reads->chunks();
    size_t h = cs.size();
    auto mix = [&h](const glm::ivec3& c) {
        for (int k = 0; k < 3; ++k) h = h * 1000003u + static_cast<size_t>(static_cast<unsigned>(c[k]));
    };
    if (!cs.empty()) { mix(cs.front()); mix(cs.back()); }
    return h;
}

void NPCManager::setNavFocus(const glm::vec3& worldPos) {
    if (!m_chunkManager) return;   // nothing to read; the next call scans
    const glm::ivec2 cell(static_cast<int>(std::floor(worldPos.x)), static_cast<int>(std::floor(worldPos.z)));
    const bool rescan = !m_navFocusSet || cell != m_navFocusCell || m_navGrid.get() != m_navFocusGrid ||
                        (m_navFocusIncomplete && navResidencySignature(m_chunkManager) != m_navFocusChunkCount);
    if (!rescan) return;
    m_navFocusSet = true;
    m_navFocusCell = cell;
    scanNavFocus();
}

void NPCManager::scanNavFocus() {
    m_navFocusQueue.clear();
    m_navFocusIncomplete = false;
    m_navFocusGrid = m_navGrid.get();
    m_navFocusChunkCount = navResidencySignature(m_chunkManager);   // (the member keeps its name: now a signature)

    const int r = kNavFocusRadius;
    const glm::ivec2 lo = m_navFocusCell - glm::ivec2(r), hi = m_navFocusCell + glm::ivec2(r);
    // Which chunk COLUMNS (any y) under the square are loaded: one pass over the loaded chunks.
    auto chunkOf = [](int v) { return v >= 0 ? v / 32 : -((-v + 31) / 32); };
    const glm::ivec2 clo(chunkOf(lo.x), chunkOf(lo.y)), chi(chunkOf(hi.x), chunkOf(hi.y));
    const int cw = chi.x - clo.x + 1, cd = chi.y - clo.y + 1;
    std::vector<char> loaded(static_cast<size_t>(cw) * static_cast<size_t>(cd), 0);
    if (const VoxFound::WorldReads* reads = m_chunkManager->voxFoundReads())
        for (const glm::ivec3& coord : reads->chunks()) {
            if (coord.x < clo.x || coord.x > chi.x || coord.z < clo.y || coord.z > chi.y) continue;
            if (!reads->hasChunk(coord)) continue;   // the list is the reads' snapshot; the store is asked
            loaded[static_cast<size_t>(coord.x - clo.x) * static_cast<size_t>(cd) + static_cast<size_t>(coord.z - clo.y)] = 1;
        }
    for (int x = lo.x; x <= hi.x; ++x)
        for (int z = lo.y; z <= hi.y; ++z) {
            const NavCell* cell = m_navGrid ? m_navGrid->getCell(x, z) : nullptr;
            // A cell that found ground is done. A cell with NO ground is either a true hole or
            // one built while its chunk was not loaded (the boot build makes cells over its whole
            // box) - the grid cannot tell them apart, so it is built again once a chunk is there.
            if (cell && cell->surfaceY >= 0) continue;
            const bool isLoaded = loaded[static_cast<size_t>(chunkOf(x) - clo.x) * static_cast<size_t>(cd) +
                                         static_cast<size_t>(chunkOf(z) - clo.y)] != 0;
            if (!isLoaded) { m_navFocusIncomplete = true; continue; }   // retried by a later setNavFocus
            m_navFocusQueue.push_back({x, z});
        }
    // Farthest first, so the nearest is popped from the back. Ties broken by (x, z): the
    // order is a pure function of the focus cell and the columns.
    const glm::ivec2 c = m_navFocusCell;
    std::sort(m_navFocusQueue.begin(), m_navFocusQueue.end(), [c](const glm::ivec2& a, const glm::ivec2& b) {
        const int da = (a.x - c.x) * (a.x - c.x) + (a.y - c.y) * (a.y - c.y);
        const int db = (b.x - c.x) * (b.x - c.x) + (b.y - c.y) * (b.y - c.y);
        if (da != db) return da > db;
        if (a.x != b.x) return a.x > b.x;
        return a.y > b.y;
    });
    if (!m_navFocusQueue.empty()) m_navFocusOverlayStale = true;
}

void NPCManager::drainNavFocus() {
    m_navFocusLastDrained = 0;
    if (m_navFocusQueue.empty() || !m_chunkManager) return;
    using Steady = std::chrono::steady_clock;
    const auto t0 = Steady::now();
    size_t done = 0;
    if (!m_navGrid || !m_navGraph || !m_pathService) {
        // No navigation yet: the ordinary build, box-only, over the nearest queued column
        // (the focus's own cell whenever its chunk is loaded). It refreshes the overlay itself.
        const glm::ivec2 c = m_navFocusQueue.back();
        m_navFocusQueue.pop_back();
        buildNavOver(c, c);
        m_navFocusGrid = m_navGrid.get();
        m_navFocusOverlayStale = false;
        ++done;
        if (!m_navGrid || !m_navGraph || !m_pathService) { m_navFocusLastDrained = done; return; }
    } else if (m_navFocusOverlayStale) {
        // As refreshNavRegion: the overlay first, so the columns built below sample the
        // current props. Once per scan that queued work, not once per column.
        rasterizeNavObstacles();
        m_navFocusOverlayStale = false;
    }
    while (!m_navFocusQueue.empty()) {
        if (done > 0 &&
            std::chrono::duration<double, std::milli>(Steady::now() - t0).count() >= kNavFocusBudgetMs)
            break;
        const glm::ivec2 c = m_navFocusQueue.back();
        m_navFocusQueue.pop_back();
        // The same two operations refreshNavRegion does over a box, over this one column.
        m_navGrid->rebuildRegion(c.x, c.y, c.x, c.y, /*insertMissing=*/true);
        refreshGraphAndPathsIn(c, c);
        ++done;
    }
    m_navFocusLastDrained = done;
    // pm_run71.txt: the batch's figures, logged when its queue empties (the overlay rebuild and the first-drain build
    // above are inside the timed call; the scan in setNavFocus is not)
    const double callMs = std::chrono::duration<double, std::milli>(Steady::now() - t0).count();
    m_navFocusBatchColumns += done; ++m_navFocusBatchCalls; m_navFocusBatchMs += callMs;
    m_navFocusBatchSlowestMs = std::max(m_navFocusBatchSlowestMs, callMs);
    m_navFocusSlowestCallEverMs = std::max(m_navFocusSlowestCallEverMs, callMs);
    if (m_navFocusQueue.empty()) {
        LOG_INFO("NPCManager", "nav focus: {} column(s) built round ({}, {}) in {} update call(s), {} ms in all, slowest call {} ms",
                 m_navFocusBatchColumns, m_navFocusCell.x, m_navFocusCell.y, m_navFocusBatchCalls,
                 static_cast<int>(m_navFocusBatchMs), static_cast<int>(m_navFocusBatchSlowestMs * 10.0) / 10.0);
        ++m_navFocusBatchesDone;
        m_navFocusBatchColumns = 0; m_navFocusBatchCalls = 0; m_navFocusBatchMs = 0.0; m_navFocusBatchSlowestMs = 0.0;
    }
}

void NPCManager::buildNavOver(glm::ivec2 minXZ, glm::ivec2 maxXZ) {
    m_navGrid = std::make_unique<NavGrid>(m_chunkManager);
    m_navGrid->buildFromRegion(minXZ, maxXZ);
    m_pathfinder = std::make_unique<AStarPathfinder>(m_navGrid.get());

    // 3D surface graph (Layer 1) over the same region — used by path-following behaviors
    // (StoryDrivenBehavior) so autonomous/routine NPCs route around obstacles + edges.
    // Stop any prior path service before replacing the graph it reads, then bring up a
    // fresh one pointing at the new graph.
    if (m_pathService) m_pathService->stop();

    // Rasterize NON-VOXEL obstacles (kinematic item props, activated dynamic furniture)
    // into a MICRO-precise overlay the graph samples like sub-cube geometry. Rebuilt here —
    // AFTER the old path service stopped, BEFORE the new graph builds — so no worker
    // reads the set while it changes. Oversized boxes are skipped, not truncated.
    rasterizeNavObstacles();

    // Composite nav solidity = what characters actually collide with:
    //   1. chunk voxels at SUB-CUBE resolution — the graph classifies each cube as
    //      Empty / Solid / Partial and samples Partial cubes at 1/9 m against the
    //      agent's footprint (NavGraph micro mode). This is what makes a framed
    //      door (1-micro jambs + 2-micro lintel inside open cubes) passable and a
    //      6-micro wall band, a parcel fence's rails or a shutter leaf solid —
    //      the earlier "any non-EMPTY cube is solid" rule made every generated
    //      door a wall (Ravenmere G-54, measured: street -> tavern `found:false`).
    //      Thin FLOOR sheets (paving / 1/3 slabs) become exact standing heights
    //      instead of a full-cube step. The former static-occupancy-grid
    //      "upper-cell" rule is retired: those grids mirror the same chunk voxels.
    //   2. the NON-VOXEL obstacle overlay (kinematic item props, activated dynamic
    //      furniture), rasterized at MICRO precision so a hanging sign or a stool is
    //      exactly as big as its body. Without it the graph routed straight through
    //      props and NPCs treadmilled against their collision (measured live, 6/14
    //      never converged); as a cube-rounded overlay it sealed doorways instead.
    {
        ChunkManager* cm = m_chunkManager;
        // docs/TreeSystemPlan.md §3.10: the shared live reads (what COLLIDES) + this graph's non-voxel overlay
        m_navGraph = std::make_unique<NavGraph>(
            liveNavCellFill(cm, [this](const glm::ivec3& p) { return navObstacleFill(p); }),
            liveNavMicro(cm, [this] { return m_navGraph ? m_navGraph->cellsPerM() : NavGraph::MICRO; },
                         [this](const glm::ivec3& m) { return navObstacleMicro(m); }),
            MicroQueryFunc([this, cm](const glm::ivec3& micro) {
                // Dynamic obstacle boxes block motion but never create floors.
                // Static support is filtered by the package-authored policy.
                const int perM = m_navGraph ? m_navGraph->cellsPerM() : NavGraph::MICRO;
                bool solid = false;
                std::string material;
                if (perM == 8) {
                    if (const auto* reads = cm->voxFoundReads()) {
                        solid = reads->collidesVoxel(micro);   // §3.10: leaves are no floor
                        material = reads->materialAt(micro);
                    }
                } else {
                    solid = cm->collidesMicro(micro);      // §3.10
                    if (const auto* reads = cm->voxFoundReads()) {
                        auto to8 = [](int v) {
                            return static_cast<int>(std::floor((v + 0.5) * 8.0 / 9.0));
                        };
                        material = reads->materialAt({to8(micro.x), to8(micro.y), to8(micro.z)});
                    }
                }
                if (!solid) return false;
                const glm::vec3 point = (glm::vec3(micro) + glm::vec3(0.5f)) / float(perM);
                return m_navigationMetadata.permitsSupport(point, material);
            }));
        m_navGraph->setCellsPerM(cm->voxFoundReads() ? 8 : NavGraph::MICRO);   // F7.22
    }
    {
        const auto t0 = std::chrono::high_resolution_clock::now();
        m_navGraph->buildRegion(minXZ, maxXZ, NavAgentProfile{});
        const double ms = std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - t0).count();
        LOG_INFO("NPCManager", "Built NavGraph ({} mode): {} columns, {} surfaces in {} ms on {} threads",
                 m_navGraph->microMode() ? "micro" : "cube",
                 m_navGraph->columnCount(), m_navGraph->surfaceCount(), static_cast<int>(ms),
                 m_navGraph->lastBuildThreads());
    }
    m_pathService = std::make_unique<PathService>(m_navGraph.get());
    m_pathService->start();

    // Re-wire all PatrolBehaviors to the new pathfinder and invalidate stale paths.
    // If an NPC is on a nearWall cell (physics body would clip the wall), 
    // relocate it to the nearest safe cell center.
    for (auto& [name, npc] : m_npcs) {
        npc->setNavGraph(m_navGraph.get());
        npc->setPathService(m_pathService.get());
        if (auto* patrol = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
            patrol->setPathfinder(m_pathfinder.get());
            patrol->invalidatePath();
        }

        // Check if the NPC stands somewhere the walker graph has no surface and relocate.
        glm::vec3 pos = npc->getPosition();
        if (m_navGraph && m_navGraph->microMode()) {
            // MICRO mode (Ravenmere G-86): decide on the sub-cube NavGraph, never on the
            // legacy 2.5D grid. The grid's nearWall rule flagged every cell beside anything
            // tall (a tree trunk at the street edge) and its "safe" cell carried the
            // TOPMOST voxel as the surface - Gerrit was lifted from the street onto the
            // canopy 5 m up, where no walker could reach him. Here: if the NPC's own cell
            // has a surface within a cube of his feet he stays; otherwise the nearest
            // column (spiral, <= 3 cells) with such a surface takes him, at ITS feet level.
            if (!m_navGraph->surfaceAt(pos).valid()) {
                const int cx = static_cast<int>(std::floor(pos.x));
                const int cz = static_cast<int>(std::floor(pos.z));
                const int navPerM = m_navGraph->cellsPerM();   // F7.22: the graph's grid
                const int feetMicro = static_cast<int>(std::floor(pos.y * navPerM));
                bool moved = false;
                for (int r = 1; r <= 3 && !moved; ++r)
                    for (int dx = -r; dx <= r && !moved; ++dx)
                        for (int dz = -r; dz <= r && !moved; ++dz) {
                            if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                            for (const NavSurface& sf : m_navGraph->columnSurfaces(cx + dx, cz + dz)) {
                                if (std::abs(sf.floorTopMicro - feetMicro) > navPerM) continue;   // same storey only
                                glm::vec3 safePos(static_cast<float>(cx + dx) + 0.5f,
                                                  static_cast<float>(sf.floorTopMicro) / static_cast<float>(navPerM),
                                                  static_cast<float>(cz + dz) + 0.5f);
                                npc->setPosition(safePos);
                                LOG_INFO("NPCManager", "Relocated NPC '{}' from an unwalkable cell ({},{}) to ({},{},{})",
                                         name, cx, cz, safePos.x, safePos.y, safePos.z);
                                moved = true;
                                break;
                            }
                        }
                if (!moved)
                    LOG_WARN("NPCManager", "NPC '{}' stands at ({},{},{}) with no walkable surface within 3 cells",
                             name, pos.x, pos.y, pos.z);
            }
        } else {
            const NavCell* cell = m_navGrid->getCell(
                static_cast<int>(std::floor(pos.x)),
                static_cast<int>(std::floor(pos.z)));
            if (cell && cell->nearWall) {
                const NavCell* safe = m_navGrid->findNearestNonWall(pos);
                if (safe) {
                    glm::vec3 safePos(
                        static_cast<float>(safe->x) + 0.5f,
                        static_cast<float>(safe->surfaceY) + 1.0f,
                        static_cast<float>(safe->z) + 0.5f);
                    npc->setPosition(safePos);
                    LOG_INFO("NPCManager", "Relocated NPC '{}' from nearWall ({},{}) to ({},{},{})",
                             name, cell->x, cell->z, safePos.x, safePos.y, safePos.z);
                }
            }
        }
    }

    LOG_INFO("NPCManager", "Built NavGrid: XZ [{},{}] to [{},{}], {} cells ({} walkable)",
             minXZ.x, minXZ.y, maxXZ.x, maxXZ.y,
             m_navGrid->cellCount(), m_navGrid->walkableCellCount());
}

void NPCManager::rasterizeNavObstacles() {
    m_navObstacles.clear();
    m_navObstacleBoxes.clear();
    m_navObstacleIndex.clear();
    if (!m_obstacleProvider) return;

    constexpr int64_t kMaxBoxCells = 32768;   // a 32^3 box; bigger = likely a structure, skip
    auto packCell = [](const glm::ivec3& p) -> int64_t {
        return (static_cast<int64_t>(static_cast<uint16_t>(p.y)) << 48) |
               (static_cast<int64_t>(static_cast<uint32_t>(p.x) & 0xFFFFFF) << 24) |
               static_cast<int64_t>(static_cast<uint32_t>(p.z) & 0xFFFFFF);
    };
    auto divFloor = [](int a) { return a >= 0 ? a / 9 : -((-a + 8) / 9); };
    int skipped = 0;
    for (const auto& [lo, hi] : m_obstacleProvider()) {
        NavObstacleBox b;
        b.lo = glm::ivec3(static_cast<int>(std::floor(lo.x * 9.0f)),
                          static_cast<int>(std::floor(lo.y * 9.0f)),
                          static_cast<int>(std::floor(lo.z * 9.0f)));
        b.hi = glm::ivec3(static_cast<int>(std::ceil(hi.x * 9.0f)),
                          static_cast<int>(std::ceil(hi.y * 9.0f)),
                          static_cast<int>(std::ceil(hi.z * 9.0f)));
        if (b.hi.x <= b.lo.x || b.hi.y <= b.lo.y || b.hi.z <= b.lo.z) { ++skipped; continue; }
        const glm::ivec3 cl(divFloor(b.lo.x), divFloor(b.lo.y), divFloor(b.lo.z));
        const glm::ivec3 ch(divFloor(b.hi.x - 1), divFloor(b.hi.y - 1), divFloor(b.hi.z - 1));
        const int64_t vol = static_cast<int64_t>(ch.x - cl.x + 1) *
                            (ch.y - cl.y + 1) * (ch.z - cl.z + 1);
        if (vol <= 0 || vol > kMaxBoxCells) { ++skipped; continue; }
        const uint32_t id = static_cast<uint32_t>(m_navObstacleBoxes.size());
        m_navObstacleBoxes.push_back(b);
        for (int x = cl.x; x <= ch.x; ++x)
            for (int y = cl.y; y <= ch.y; ++y)
                for (int z = cl.z; z <= ch.z; ++z) {
                    const int64_t k = packCell(glm::ivec3(x, y, z));
                    m_navObstacles.insert(k);
                    m_navObstacleIndex[k].push_back(id);
                }
    }
    if (!m_navObstacles.empty() || skipped > 0)
        LOG_INFO_FMT("NPCManager", "nav obstacles: " << m_navObstacleBoxes.size() << " boxes over "
                     << m_navObstacles.size() << " cubes, micro-precise (" << skipped
                     << " degenerate/oversized boxes skipped)");
}

size_t NPCManager::refreshNavObstacles() {
    using BoxKey = std::array<int, 6>;
    auto keyOf = [](const NavObstacleBox& b) {
        return BoxKey{b.lo.x, b.lo.y, b.lo.z, b.hi.x, b.hi.y, b.hi.z};
    };
    std::set<BoxKey> before;
    for (const auto& b : m_navObstacleBoxes) before.insert(keyOf(b));

    rasterizeNavObstacles();

    std::set<BoxKey> after;
    for (const auto& b : m_navObstacleBoxes) after.insert(keyOf(b));
    std::vector<BoxKey> changed;
    std::set_symmetric_difference(before.begin(), before.end(), after.begin(), after.end(),
                                  std::back_inserter(changed));
    if (changed.empty() || !m_navGraph || !m_navGrid) return changed.size();

    auto divFloor = [](int a) { return a >= 0 ? a / 9 : -((-a + 8) / 9); };
    for (const BoxKey& b : changed) {
        const glm::ivec3 lo(divFloor(b[0]), divFloor(b[1]), divFloor(b[2]));
        const glm::ivec3 hi(divFloor(b[3] - 1), divFloor(b[4] - 1), divFloor(b[5] - 1));
        onRegionChanged(lo, hi);
    }
    LOG_INFO("NPCManager", "Refreshed dynamic nav obstacles: {} changed box(es)", changed.size());
    return changed.size();
}

int NPCManager::navObstacleFill(const glm::ivec3& cube) const {
    if (m_navObstacleIndex.empty()) return 0;
    const int64_t key = (static_cast<int64_t>(static_cast<uint16_t>(cube.y)) << 48) |
                        (static_cast<int64_t>(static_cast<uint32_t>(cube.x) & 0xFFFFFF) << 24) |
                         static_cast<int64_t>(static_cast<uint32_t>(cube.z) & 0xFFFFFF);
    auto it = m_navObstacleIndex.find(key);
    if (it == m_navObstacleIndex.end()) return 0;
    const glm::ivec3 clo = cube * 9, chi = cube * 9 + 9;
    for (uint32_t id : it->second) {
        const NavObstacleBox& b = m_navObstacleBoxes[id];
        if (b.lo.x <= clo.x && b.lo.y <= clo.y && b.lo.z <= clo.z &&
            b.hi.x >= chi.x && b.hi.y >= chi.y && b.hi.z >= chi.z) return 2;   // covers the cube
    }
    return 1;
}

bool NPCManager::navObstacleMicro(const glm::ivec3& micro) const {
    if (m_navObstacleIndex.empty()) return false;
    auto divFloor = [](int a) { return a >= 0 ? a / 9 : -((-a + 8) / 9); };
    const glm::ivec3 cube(divFloor(micro.x), divFloor(micro.y), divFloor(micro.z));
    const int64_t key = (static_cast<int64_t>(static_cast<uint16_t>(cube.y)) << 48) |
                        (static_cast<int64_t>(static_cast<uint32_t>(cube.x) & 0xFFFFFF) << 24) |
                         static_cast<int64_t>(static_cast<uint32_t>(cube.z) & 0xFFFFFF);
    auto it = m_navObstacleIndex.find(key);
    if (it == m_navObstacleIndex.end()) return false;
    for (uint32_t id : it->second) {
        const NavObstacleBox& b = m_navObstacleBoxes[id];
        if (micro.x >= b.lo.x && micro.x < b.hi.x && micro.y >= b.lo.y && micro.y < b.hi.y &&
            micro.z >= b.lo.z && micro.z < b.hi.z) return true;
    }
    return false;
}

std::vector<std::pair<glm::ivec3, glm::ivec3>> NPCManager::navObstacleBoxesAt(const glm::ivec3& cube) const {
    std::vector<std::pair<glm::ivec3, glm::ivec3>> out;
    const int64_t key = (static_cast<int64_t>(static_cast<uint16_t>(cube.y)) << 48) |
                        (static_cast<int64_t>(static_cast<uint32_t>(cube.x) & 0xFFFFFF) << 24) |
                         static_cast<int64_t>(static_cast<uint32_t>(cube.z) & 0xFFFFFF);
    auto it = m_navObstacleIndex.find(key);
    if (it == m_navObstacleIndex.end()) return out;
    for (uint32_t id : it->second) out.push_back({m_navObstacleBoxes[id].lo, m_navObstacleBoxes[id].hi});
    return out;
}

bool NPCManager::isNavObstacleCell(const glm::ivec3& cube) const {
    if (m_navObstacles.empty()) return false;
    const int64_t key = (static_cast<int64_t>(static_cast<uint16_t>(cube.y)) << 48) |
                        (static_cast<int64_t>(static_cast<uint32_t>(cube.x) & 0xFFFFFF) << 24) |
                         static_cast<int64_t>(static_cast<uint32_t>(cube.z) & 0xFFFFFF);
    return m_navObstacles.count(key) > 0;
}

namespace {
// XZ distance² from cell-center (cx,cz) to the polyline `wps`. Used to tell whether a
// terrain change crosses a route the NPC is actually walking (smoothed waypoints can be
// far apart, so we test segments, not just vertices).
float pathDist2ToColumn(const std::vector<glm::vec3>& wps, int cx, int cz) {
    if (wps.empty()) return 1e30f;
    const float px = cx + 0.5f, pz = cz + 0.5f;
    if (wps.size() == 1) {
        const float dx = px - wps[0].x, dz = pz - wps[0].z;
        return dx * dx + dz * dz;
    }
    float best = 1e30f;
    for (size_t i = 1; i < wps.size(); ++i) {
        const float ax = wps[i - 1].x, az = wps[i - 1].z;
        const float bx = wps[i].x,     bz = wps[i].z;
        const float dx = bx - ax, dz = bz - az;
        const float len2 = dx * dx + dz * dz;
        float t = len2 > 1e-6f ? ((px - ax) * dx + (pz - az) * dz) / len2 : 0.0f;
        t = std::max(0.0f, std::min(1.0f, t));
        const float qx = ax + t * dx, qz = az + t * dz;
        const float ex = px - qx, ez = pz - qz;
        best = std::min(best, ex * ex + ez * ez);
    }
    return best;
}
constexpr float kReplanRadius = 1.5f;   // cells; route within this of a change → replan
} // namespace

void NPCManager::onVoxelChanged(const glm::ivec3& worldPos) {
    if (!m_navGrid) return;
    m_navGrid->rebuildCell(worldPos.x, worldPos.z);
    if (m_navGraph) m_navGraph->rebuildColumn(worldPos.x, worldPos.z, NavAgentProfile{});
    // Cached paths through the changed column are now stale.
    if (m_pathService) m_pathService->invalidateCacheNear(worldPos.x, worldPos.z, 1);

    // Phase 2 — Immediate path invalidation: any NPC whose current path passes
    // within ~1 block of the changed cell is stale and must replan now, not after 1.5s.
    // Phase 6 TODO: also post WorldEvent::TerrainChanged(worldPos) to WorldEventBus here
    // so the stimulus-response layer can react behaviourally before the path replan.
    for (auto& [name, npc] : m_npcs) {
        if (auto* patrol = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
            for (const glm::vec3& wp : patrol->getPathNodes()) {
                int wx = static_cast<int>(std::floor(wp.x));
                int wz = static_cast<int>(std::floor(wp.z));
                if (std::abs(wx - worldPos.x) <= 1 && std::abs(wz - worldPos.z) <= 1) {
                    patrol->invalidatePath();
                    break;
                }
            }
        } else if (auto* story = dynamic_cast<Scene::StoryDrivenBehavior*>(npc->getBehavior())) {
            if (pathDist2ToColumn(story->getPathWaypoints(), worldPos.x, worldPos.z)
                    <= kReplanRadius * kReplanRadius) {
                story->invalidatePath();
            }
        }
    }
}

void NPCManager::onRegionChanged(const glm::ivec3& minPos, const glm::ivec3& maxPos) {
    if (!m_navGrid) return;
    m_navGrid->rebuildRegion(minPos.x, minPos.z, maxPos.x, maxPos.z);
    refreshGraphAndPathsIn({minPos.x, minPos.z}, {maxPos.x, maxPos.z});
}

void NPCManager::refreshGraphAndPathsIn(const glm::ivec2& minXZ, const glm::ivec2& maxXZ) {
    // Same statements as before the split; the names keep the old spelling.
    const glm::ivec3 minPos(minXZ.x, 0, minXZ.y), maxPos(maxXZ.x, 0, maxXZ.y);
    if (m_navGraph) {
        for (int x = minPos.x; x <= maxPos.x; ++x)
            for (int z = minPos.z; z <= maxPos.z; ++z)
                m_navGraph->rebuildColumn(x, z, NavAgentProfile{});
    }
    // Drop cached paths crossing the changed box (+1 margin).
    if (m_pathService)
        m_pathService->invalidateCacheRegion({minPos.x, minPos.z}, {maxPos.x, maxPos.z}, 1);

    // Phase 2 — Invalidate paths for any NPC whose waypoints cross the changed region.
    for (auto& [name, npc] : m_npcs) {
        if (auto* patrol = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
            for (const glm::vec3& wp : patrol->getPathNodes()) {
                int wx = static_cast<int>(std::floor(wp.x));
                int wz = static_cast<int>(std::floor(wp.z));
                if (wx >= minPos.x - 1 && wx <= maxPos.x + 1 &&
                    wz >= minPos.z - 1 && wz <= maxPos.z + 1) {
                    patrol->invalidatePath();
                    break;
                }
            }
        } else if (auto* story = dynamic_cast<Scene::StoryDrivenBehavior*>(npc->getBehavior())) {
            // Replan if any followed waypoint falls in the expanded box.
            for (const glm::vec3& wp : story->getPathWaypoints()) {
                int wx = static_cast<int>(std::floor(wp.x));
                int wz = static_cast<int>(std::floor(wp.z));
                if (wx >= minPos.x - 1 && wx <= maxPos.x + 1 &&
                    wz >= minPos.z - 1 && wz <= maxPos.z + 1) {
                    story->invalidatePath();
                    break;
                }
            }
        } else if (auto* sched = dynamic_cast<Scene::ScheduledBehavior*>(npc->getBehavior())) {
            // Same contract for the scheduled built-in mover.
            for (const glm::vec3& wp : sched->getPathWaypoints()) {
                int wx = static_cast<int>(std::floor(wp.x));
                int wz = static_cast<int>(std::floor(wp.z));
                if (wx >= minPos.x - 1 && wx <= maxPos.x + 1 &&
                    wz >= minPos.z - 1 && wz <= maxPos.z + 1) {
                    sched->invalidatePath();
                    break;
                }
            }
        }
    }
}

const NPCManager::AnimTemplate* NPCManager::getOrLoadTemplate(const std::string& animFile) {
    auto it = m_templateCache.find(animFile);
    if (it != m_templateCache.end()) {
        return &it->second;
    }

    // Load from file
    AnimTemplate tmpl;
    Phyxel::AnimationSystem animSys;
    if (!animSys.loadFromFile(animFile, tmpl.skeleton, tmpl.clips, tmpl.voxelModel)) {
        LOG_ERROR("NPCManager", "Failed to load template anim file: {}", animFile);
        return nullptr;
    }

    LOG_INFO("NPCManager", "Cached anim template '{}' ({} bones, {} shapes, {} clips)",
             animFile, tmpl.skeleton.bones.size(), tmpl.voxelModel.shapes.size(), tmpl.clips.size());

    auto [insertIt, _] = m_templateCache.emplace(animFile, std::move(tmpl));
    return &insertIt->second;
}

Scene::NPCEntity* NPCManager::spawnProceduralNPC(const std::string& name, const std::string& seedAnimFile,
                                                   const glm::vec3& position, NPCBehaviorType behaviorType,
                                                   const std::string& role,
                                                   const std::vector<glm::vec3>& waypoints,
                                                   float walkSpeed, float waitTime,
                                                   const Scene::CharacterAppearance& appearance) {
    if (m_npcs.count(name)) {
        LOG_WARN("NPCManager", "NPC '{}' already exists", name);
        return nullptr;
    }
    if (!m_physicsWorld) {
        LOG_ERROR("NPCManager", "Cannot spawn NPC '{}': PhysicsWorld not set", name);
        return nullptr;
    }

    const AnimTemplate* tmpl = getOrLoadTemplate(seedAnimFile);
    if (!tmpl) {
        return nullptr;
    }

    // Generate appearance: use provided appearance, or auto-generate from name+role
    Scene::CharacterAppearance finalAppearance = appearance;
    if (!role.empty()) {
        auto morph = Scene::detectMorphology(tmpl->skeleton);
        finalAppearance = Scene::CharacterAppearance::generateFromSeed(name, role, morph);
    }

    // Create NPC entity with procedural skeleton (no file re-read)
    // SPAWN GATE: never create a character inside static geometry (see SpawnGate.h).
    glm::vec3 spawnPos = position;
    if (!applySpawnGate(staticSolidQuery(), m_allowEmbeddedSpawns, name, spawnPos))
        return nullptr;

    auto npc = std::make_unique<Scene::NPCEntity>(m_physicsWorld, spawnPos, name, finalAppearance,
                                                   tmpl->skeleton, tmpl->voxelModel, tmpl->clips);
    if (auto* ch = npc->getAnimatedCharacter()) ch->setWaterHooks(m_waterHooks);  // Phase E

    // Set behavior
    std::unique_ptr<Scene::NPCBehavior> behavior;
    switch (behaviorType) {
        case NPCBehaviorType::Patrol:
            behavior = std::make_unique<Scene::PatrolBehavior>(waypoints, walkSpeed, waitTime);
            break;
        case NPCBehaviorType::Wander: {
            // Roam near the spawn anchor. Default radius here; FaunaSpawner
            // overrides per-species via spawnNPCWithBehavior.
            auto patrol = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, walkSpeed, waitTime);
            patrol->setWanderMode(position, 12.0f);
            behavior = std::move(patrol);
            break;
        }
        case NPCBehaviorType::Follow: {
            // Party companion: follow the player entity. Speed 4.5 outruns the
            // default walk pace (convergence measured at L4; the follow-mode
            // catch-up teleport backstops a sprinting player).
            auto follow = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, 4.5f, 0.0f);
            follow->setFollowMode("player");
            behavior = std::move(follow);
            break;
        }
        case NPCBehaviorType::BehaviorTree:
            behavior = std::make_unique<Scene::BehaviorTreeBehavior>();
            break;
        case NPCBehaviorType::Scheduled:
            behavior = std::make_unique<Scene::ScheduledBehavior>(AI::Schedule::defaultSchedule());
            break;
        case NPCBehaviorType::Combat:
            behavior = std::make_unique<Scene::CombatBehavior>();
            break;
        case NPCBehaviorType::RangedCaster: {
            // Loadout (spells/faction/tuning) is applied by the host after
            // spawn via getBehavior() — same pattern as CombatBehavior's
            // weapon + faction. The cast hook is attached HERE so every caster
            // routes damage through the host funnel by default.
            auto rc = std::make_unique<Scene::RangedCasterBehavior>();
            if (m_casterCastHook) rc->setCastHook(m_casterCastHook);
            behavior = std::move(rc);
            break;
        }
        case NPCBehaviorType::RangedWeapon: {
            auto ranged = std::make_unique<Scene::RangedWeaponBehavior>();
            if (m_rangedWeaponFireHook) ranged->setFireHook(m_rangedWeaponFireHook);
            if (m_rangedWeaponPoseHook) ranged->setPoseHook(m_rangedWeaponPoseHook);
            behavior = std::move(ranged);
            break;
        }
        case NPCBehaviorType::Idle:
        default:
            behavior = std::make_unique<Scene::IdleBehavior>();
            break;
    }
    npc->setBehavior(std::move(behavior));

    // Wire pathfinder to PatrolBehavior if available
    if (m_pathfinder) {
        if (auto* patrol = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
            patrol->setPathfinder(m_pathfinder.get());
        }
    }

    // Register with EntityRegistry
    std::string entityId = "npc_" + name;
    if (m_entityRegistry) {
        m_entityRegistry->registerEntity(npc.get(), entityId, "npc");
    }

    // Desynchronise this NPC's looping locomotion from every other NPC's.
    // Hashed from the id so it is STABLE across re-entries into Walk (and
    // across runs) rather than random per state change — a character whose
    // phase jumped every time it started walking would twitch. Without this a
    // crowd that changes state together marches in perfect lockstep and reads
    // as one puppet driving every body.
    if (auto* ch = npc->getAnimatedCharacter())
        ch->setPhaseJitterSeed(
            Scene::AnimatedVoxelCharacter::phaseSeedForId(entityId));
    npc->setContext(m_entityRegistry, m_lightManager, m_speechBubbleManager, entityId, m_dayNightCycle, m_locationRegistry, m_chunkManager, m_raycastVisualizer);
    npc->setDoorTraversalRequest(m_doorTraversalRequest);
    npc->setCombatSystem(m_combatSystem);
    if (m_navGraph) npc->setNavGraph(m_navGraph.get());
    if (m_pathService) npc->setPathService(m_pathService.get());

    auto* rawPtr = npc.get();
    m_npcs[name] = std::move(npc);

    // The gate ran pre-construction against the humanoid default; the species' real
    // capsule exists only now, so check the body that actually got built.
    if (!verifySpawnForRealBody(staticSolidQuery(), m_allowEmbeddedSpawns, name, rawPtr)) {
        // removeNPC, NOT a bare m_npcs.erase: registerEntity() was handed this entity's
        // raw pointer ABOVE, so erasing the unique_ptr alone frees the object while
        // EntityRegistry keeps pointing at it -- a use-after-free for any registry
        // lookup/iteration, and it also poisons the id (registerEntity rejects
        // duplicates, and its return is unchecked here). removeNPC unregisters, drops
        // the attached light, then erases. (solution-auditor, round 7.)
        removeNPC(name);
        return nullptr;
    }

    LOG_INFO("NPCManager", "Spawned procedural NPC '{}' (role='{}') at ({}, {}, {})",
             name, role, position.x, position.y, position.z);
    return rawPtr;
}

Scene::NPCEntity* NPCManager::spawnPhysicsNPC(const std::string& name, const std::string& animFile,
                                                const glm::vec3& position, NPCBehaviorType behaviorType,
                                                const std::vector<glm::vec3>& waypoints,
                                                float walkSpeed, float waitTime,
                                                const Scene::CharacterAppearance& appearance) {
    if (m_npcs.count(name)) {
        LOG_WARN("NPCManager", "NPC '{}' already exists", name);
        return nullptr;
    }
    if (!m_physicsWorld) {
        LOG_ERROR("NPCManager", "Cannot spawn NPC '{}': PhysicsWorld not set", name);
        return nullptr;
    }

    // SPAWN GATE: never create a character inside static geometry (see SpawnGate.h).
    glm::vec3 spawnPos = position;
    if (!applySpawnGate(staticSolidQuery(), m_allowEmbeddedSpawns, name, spawnPos))
        return nullptr;

    auto npc = std::make_unique<Scene::NPCEntity>(m_physicsWorld, spawnPos, name, animFile, appearance, true);
    if (auto* ch = npc->getAnimatedCharacter()) ch->setWaterHooks(m_waterHooks);  // tangible-water E

    std::unique_ptr<Scene::NPCBehavior> behavior;
    switch (behaviorType) {
        case NPCBehaviorType::Patrol:
            behavior = std::make_unique<Scene::PatrolBehavior>(waypoints, walkSpeed, waitTime);
            break;
        case NPCBehaviorType::Wander: {
            // Roam near the spawn anchor. Default radius here; FaunaSpawner
            // overrides per-species via spawnNPCWithBehavior.
            auto patrol = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, walkSpeed, waitTime);
            patrol->setWanderMode(position, 12.0f);
            behavior = std::move(patrol);
            break;
        }
        case NPCBehaviorType::Follow: {
            // Party companion: follow the player entity. Speed 4.5 outruns the
            // default walk pace (convergence measured at L4; the follow-mode
            // catch-up teleport backstops a sprinting player).
            auto follow = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, 4.5f, 0.0f);
            follow->setFollowMode("player");
            behavior = std::move(follow);
            break;
        }
        case NPCBehaviorType::BehaviorTree:
            behavior = std::make_unique<Scene::BehaviorTreeBehavior>();
            break;
        case NPCBehaviorType::Scheduled:
            behavior = std::make_unique<Scene::ScheduledBehavior>(AI::Schedule::defaultSchedule());
            break;
        case NPCBehaviorType::Combat:
            behavior = std::make_unique<Scene::CombatBehavior>();
            break;
        case NPCBehaviorType::RangedCaster: {
            // Loadout (spells/faction/tuning) is applied by the host after
            // spawn via getBehavior() — same pattern as CombatBehavior's
            // weapon + faction. The cast hook is attached HERE so every caster
            // routes damage through the host funnel by default.
            auto rc = std::make_unique<Scene::RangedCasterBehavior>();
            if (m_casterCastHook) rc->setCastHook(m_casterCastHook);
            behavior = std::move(rc);
            break;
        }
        case NPCBehaviorType::RangedWeapon: {
            auto ranged = std::make_unique<Scene::RangedWeaponBehavior>();
            if (m_rangedWeaponFireHook) ranged->setFireHook(m_rangedWeaponFireHook);
            if (m_rangedWeaponPoseHook) ranged->setPoseHook(m_rangedWeaponPoseHook);
            behavior = std::move(ranged);
            break;
        }
        case NPCBehaviorType::Idle:
        default:
            behavior = std::make_unique<Scene::IdleBehavior>();
            break;
    }
    npc->setBehavior(std::move(behavior));

    // Wire pathfinder to PatrolBehavior if available
    if (m_pathfinder) {
        if (auto* patrol = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
            patrol->setPathfinder(m_pathfinder.get());
        }
    }

    std::string entityId = "npc_" + name;
    if (m_entityRegistry) {
        m_entityRegistry->registerEntity(npc.get(), entityId, "npc");
    }
    npc->setContext(m_entityRegistry, m_lightManager, m_speechBubbleManager, entityId, m_dayNightCycle, m_locationRegistry, m_chunkManager, m_raycastVisualizer);
    npc->setDoorTraversalRequest(m_doorTraversalRequest);
    npc->setCombatSystem(m_combatSystem);
    if (m_navGraph) npc->setNavGraph(m_navGraph.get());
    if (m_pathService) npc->setPathService(m_pathService.get());

    auto* rawPtr = npc.get();
    m_npcs[name] = std::move(npc);

    // The gate ran pre-construction against the humanoid default; the species' real
    // capsule exists only now, so check the body that actually got built.
    if (!verifySpawnForRealBody(staticSolidQuery(), m_allowEmbeddedSpawns, name, rawPtr)) {
        // removeNPC, NOT a bare m_npcs.erase: registerEntity() was handed this entity's
        // raw pointer ABOVE, so erasing the unique_ptr alone frees the object while
        // EntityRegistry keeps pointing at it -- a use-after-free for any registry
        // lookup/iteration, and it also poisons the id (registerEntity rejects
        // duplicates, and its return is unchecked here). removeNPC unregisters, drops
        // the attached light, then erases. (solution-auditor, round 7.)
        removeNPC(name);
        return nullptr;
    }

    LOG_INFO("NPCManager", "Spawned physics NPC '{}' at ({}, {}, {})", name, position.x, position.y, position.z);
    return rawPtr;
}

Scene::NPCEntity* NPCManager::spawnPhysicsProceduralNPC(const std::string& name, const std::string& seedAnimFile,
                                                          const glm::vec3& position, NPCBehaviorType behaviorType,
                                                          const std::string& role,
                                                          const std::vector<glm::vec3>& waypoints,
                                                          float walkSpeed, float waitTime,
                                                          const Scene::CharacterAppearance& appearance) {
    if (m_npcs.count(name)) {
        LOG_WARN("NPCManager", "NPC '{}' already exists", name);
        return nullptr;
    }
    if (!m_physicsWorld) {
        LOG_ERROR("NPCManager", "Cannot spawn NPC '{}': PhysicsWorld not set", name);
        return nullptr;
    }

    const AnimTemplate* tmpl = getOrLoadTemplate(seedAnimFile);
    if (!tmpl) {
        return nullptr;
    }

    Scene::CharacterAppearance finalAppearance = appearance;
    if (!role.empty()) {
        auto morph = Scene::detectMorphology(tmpl->skeleton);
        finalAppearance = Scene::CharacterAppearance::generateFromSeed(name, role, morph);
    }

    // SPAWN GATE: never create a character inside static geometry (see SpawnGate.h).
    glm::vec3 spawnPos = position;
    if (!applySpawnGate(staticSolidQuery(), m_allowEmbeddedSpawns, name, spawnPos))
        return nullptr;

    auto npc = std::make_unique<Scene::NPCEntity>(m_physicsWorld, spawnPos, name, finalAppearance,
                                                   tmpl->skeleton, tmpl->voxelModel, tmpl->clips, true);
    if (auto* ch = npc->getAnimatedCharacter()) ch->setWaterHooks(m_waterHooks);  // Phase E

    std::unique_ptr<Scene::NPCBehavior> behavior;
    switch (behaviorType) {
        case NPCBehaviorType::Patrol:
            behavior = std::make_unique<Scene::PatrolBehavior>(waypoints, walkSpeed, waitTime);
            break;
        case NPCBehaviorType::Wander: {
            // Roam near the spawn anchor. Default radius here; FaunaSpawner
            // overrides per-species via spawnNPCWithBehavior.
            auto patrol = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, walkSpeed, waitTime);
            patrol->setWanderMode(position, 12.0f);
            behavior = std::move(patrol);
            break;
        }
        case NPCBehaviorType::Follow: {
            // Party companion: follow the player entity. Speed 4.5 outruns the
            // default walk pace (convergence measured at L4; the follow-mode
            // catch-up teleport backstops a sprinting player).
            auto follow = std::make_unique<Scene::PatrolBehavior>(
                std::vector<glm::vec3>{}, 4.5f, 0.0f);
            follow->setFollowMode("player");
            behavior = std::move(follow);
            break;
        }
        case NPCBehaviorType::BehaviorTree:
            behavior = std::make_unique<Scene::BehaviorTreeBehavior>();
            break;
        case NPCBehaviorType::Scheduled:
            behavior = std::make_unique<Scene::ScheduledBehavior>(AI::Schedule::defaultSchedule());
            break;
        case NPCBehaviorType::Combat:
            behavior = std::make_unique<Scene::CombatBehavior>();
            break;
        case NPCBehaviorType::RangedCaster: {
            // Loadout (spells/faction/tuning) is applied by the host after
            // spawn via getBehavior() — same pattern as CombatBehavior's
            // weapon + faction. The cast hook is attached HERE so every caster
            // routes damage through the host funnel by default.
            auto rc = std::make_unique<Scene::RangedCasterBehavior>();
            if (m_casterCastHook) rc->setCastHook(m_casterCastHook);
            behavior = std::move(rc);
            break;
        }
        case NPCBehaviorType::RangedWeapon: {
            auto ranged = std::make_unique<Scene::RangedWeaponBehavior>();
            if (m_rangedWeaponFireHook) ranged->setFireHook(m_rangedWeaponFireHook);
            if (m_rangedWeaponPoseHook) ranged->setPoseHook(m_rangedWeaponPoseHook);
            behavior = std::move(ranged);
            break;
        }
        case NPCBehaviorType::Idle:
        default:
            behavior = std::make_unique<Scene::IdleBehavior>();
            break;
    }
    npc->setBehavior(std::move(behavior));

    // Wire pathfinder to PatrolBehavior if available
    if (m_pathfinder) {
        if (auto* patrol = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
            patrol->setPathfinder(m_pathfinder.get());
        }
    }

    std::string entityId = "npc_" + name;
    if (m_entityRegistry) {
        m_entityRegistry->registerEntity(npc.get(), entityId, "npc");
    }
    npc->setContext(m_entityRegistry, m_lightManager, m_speechBubbleManager, entityId, m_dayNightCycle, m_locationRegistry, m_chunkManager, m_raycastVisualizer);
    npc->setDoorTraversalRequest(m_doorTraversalRequest);
    npc->setCombatSystem(m_combatSystem);
    if (m_navGraph) npc->setNavGraph(m_navGraph.get());
    if (m_pathService) npc->setPathService(m_pathService.get());

    auto* rawPtr = npc.get();
    m_npcs[name] = std::move(npc);

    // The gate ran pre-construction against the humanoid default; the species' real
    // capsule exists only now, so check the body that actually got built.
    if (!verifySpawnForRealBody(staticSolidQuery(), m_allowEmbeddedSpawns, name, rawPtr)) {
        // removeNPC, NOT a bare m_npcs.erase: registerEntity() was handed this entity's
        // raw pointer ABOVE, so erasing the unique_ptr alone frees the object while
        // EntityRegistry keeps pointing at it -- a use-after-free for any registry
        // lookup/iteration, and it also poisons the id (registerEntity rejects
        // duplicates, and its return is unchecked here). removeNPC unregisters, drops
        // the attached light, then erases. (solution-auditor, round 7.)
        removeNPC(name);
        return nullptr;
    }

    LOG_INFO("NPCManager", "Spawned physics procedural NPC '{}' (role='{}') at ({}, {}, {})",
             name, role, position.x, position.y, position.z);
    return rawPtr;
}


} // namespace Core
} // namespace Phyxel
