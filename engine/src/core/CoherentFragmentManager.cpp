#include "core/CoherentFragmentManager.h"
#include "core/voxfound/Collides.h"
#include "core/CoherentFragmentService.h"
#include "core/KinematicVoxelManager.h"
#include "core/MaterialRegistry.h"
#include "physics/VoxelDynamicsWorld.h"
#include "physics/VoxelRigidBody.h"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include "utils/Logger.h"
#include <algorithm>
#include <unordered_set>
#include <cmath>
#include <limits>

namespace Phyxel {
namespace Core {

namespace {
glm::mat4 bodyToTransform(const Physics::VoxelRigidBody* b) {
    return glm::translate(glm::mat4(1.0f), b->position) * glm::mat4_cast(b->orientation);
}
}

uint32_t CoherentFragmentManager::spawn(
    const std::string& idHint,
    std::vector<KinematicVoxel> voxels,
    const glm::mat4& objectTransform,
    const glm::vec3& initialLinVel,
    const glm::vec3& initialAngVel,
    const std::function<float(const KinematicVoxel&)>& voxelMass)
{
    if (!ready()) return 0;

    auto pf = CoherentFragmentService::physicalize(
        m_world, m_kinematic, idHint, std::move(voxels), objectTransform,
        initialLinVel, initialAngVel, voxelMass, /*finalizeTotalMass*/ nullptr);
    if (!pf.ok()) return 0;

    // Persistent: never auto-expire (the 2026-07-14 "permanent settled object" decision).
    pf.body->lifetime = std::numeric_limits<float>::max();

    m_frags.push_back({ pf.body->id, pf.kineticObjId });
    return pf.body->id;
}

uint32_t CoherentFragmentManager::spawn(
    const std::string& idHint,
    std::vector<KinematicVoxel> renderVoxels,
    const std::vector<KinematicVoxel>& collisionVoxels,
    const glm::mat4& objectTransform,
    const glm::vec3& initialLinVel,
    const glm::vec3& initialAngVel,
    const std::function<float(const KinematicVoxel&)>& voxelMass)
{
    if (!ready()) return 0;

    auto pf = CoherentFragmentService::physicalize(
        m_world, m_kinematic, idHint, std::move(renderVoxels), collisionVoxels,
        objectTransform, initialLinVel, initialAngVel, voxelMass,
        /*finalizeTotalMass*/ nullptr);
    if (!pf.ok()) return 0;

    // Persistent: never auto-expire (the 2026-07-14 "permanent settled object" decision).
    pf.body->lifetime = std::numeric_limits<float>::max();

    m_frags.push_back({ pf.body->id, pf.kineticObjId });
    return pf.body->id;
}

void CoherentFragmentManager::update(float dt) {
    if (!m_world || !m_kinematic) return;

    // Diagnostics: fragment bodies are few and their behavior (topple/settle/jam) is
    // hard to observe externally — log state ~every 2 s while any fragment is awake.
    m_logTimer += dt;
    const bool logNow = (m_logTimer >= 2.0f);
    if (logNow) m_logTimer = 0.0f;

    // Sync live bodies; reap fragments whose body the world has removed.
    m_frags.erase(
        std::remove_if(m_frags.begin(), m_frags.end(), [&](const Frag& f) {
            Physics::VoxelRigidBody* b = m_world->getBodyById(f.bodyId);
            if (!b) {
                m_kinematic->remove(f.kinId);   // body gone -> drop its render
                return true;
            }
            m_kinematic->setTransform(f.kinId, bodyToTransform(b));
            if (logNow) {
                glm::vec3 bodyUp = b->orientation * glm::vec3(0.0f, 1.0f, 0.0f);
                float tiltDeg = glm::degrees(std::acos(glm::clamp(bodyUp.y, -1.0f, 1.0f)));
                LOG_INFO_FMT("CoherentFragment", "body " << f.bodyId
                             << " pos(" << b->position.x << "," << b->position.y << "," << b->position.z
                             << ") tilt=" << tiltDeg << "deg |w|=" << glm::length(b->angularVelocity)
                             << " |v|=" << glm::length(b->linearVelocity)
                             << (b->isAsleep ? " ASLEEP" : " awake"));
            }
            return false;
        }),
        m_frags.end());

    // U6 IMPACT FRACTURE. A hard landing (sharp velocity drop × mass = impulse) splits a
    // fragment at overloaded cross-sections. Runs AFTER the sync/reap so indices are stable;
    // tryImpactFracture may APPEND new fragments (so scan only the pre-existing prefix and use
    // indices, never references, across the call) and marks the fractured one dead (bodyId 0).
    const size_t nBefore = m_frags.size();
    for (size_t i = 0; i < nBefore; ++i) {
        Physics::VoxelRigidBody* b = m_world->getBodyById(m_frags[i].bodyId);
        if (!b) continue;
        if (!m_frags[i].primed) { m_frags[i].prevVel = b->linearVelocity; m_frags[i].primed = true; continue; }
        const glm::vec3 dv = b->linearVelocity - m_frags[i].prevVel;
        m_frags[i].prevVel = b->linearVelocity;
        if (b->isAsleep || m_frags[i].gen >= kMaxFractureGen) continue;
        const float mass    = (b->invMass > 0.0f) ? 1.0f / b->invMass : 0.0f;
        const float impulse = glm::length(dv) * mass;
        if (impulse >= kImpactImpulse) tryImpactFracture(i, b, impulse);
    }
    // Reap fragments that fracture consumed.
    m_frags.erase(std::remove_if(m_frags.begin(), m_frags.end(),
                                 [](const Frag& f) { return f.bodyId == 0; }),
                  m_frags.end());
}

void CoherentFragmentManager::tryImpactFracture(size_t index, Physics::VoxelRigidBody* b, float impulse) {
    // Copy what we need before anything mutates m_frags / removes the body.
    const std::string kinId = m_frags[index].kinId;
    const int newGen = m_frags[index].gen + 1;
    const auto& objs = m_kinematic->getObjects();
    auto oit = objs.find(kinId);
    if (oit == objs.end()) return;
    const std::vector<KinematicVoxel> voxels = oit->second.voxels;   // LOCAL frame
    if (voxels.size() < 24) return;                                  // too small to bother chunking

    // Impact point (local) ≈ the voxel that struck lowest in world; lever-arm is measured from it.
    const glm::mat4 xf = bodyToTransform(b);
    glm::vec3 impactLocal = voxels[0].localPos;
    float lowest = 1e9f;
    for (const auto& v : voxels) {
        const float wy = (xf * glm::vec4(v.localPos, 1.0f)).y;
        if (wy < lowest) { lowest = wy; impactLocal = v.localPos; }
    }

    auto shear = [](const std::string& m) -> float {
        const auto* def = Core::MaterialRegistry::instance().getMaterial(m);
        return def ? std::max(0.1f, def->physics.mass) : 1.0f;   // density as a shear-strength proxy
    };
    auto parts = CoherentFragmentService::computeImpactFracture(voxels, impactLocal, impulse, shear,
                                                                kFractureBreakK, /*minChunkLen*/ 2.0f,
                                                                kMaxCutsPerHit);
    if (parts.size() <= 1) return;   // not overloaded enough to break

    // Fracture: retire the whole body + render, then respawn each chunk where it was, inheriting
    // the parent's motion (the cut gap + solver push the chunks apart).
    const glm::vec3 lin = b->linearVelocity, ang = b->angularVelocity;
    m_world->removeBody(b);
    m_kinematic->remove(kinId);
    m_frags[index].bodyId = 0;   // mark dead (reaped after the loop)

    auto voxelMass = [](const KinematicVoxel& v) {
        const float vol = v.scale.x * v.scale.y * v.scale.z;
        const auto* def = Core::MaterialRegistry::instance().getMaterial(v.materialName);
        return std::max((def ? std::max(0.05f, def->physics.mass) : 1.0f) * vol, 0.001f);
    };
    int spawned = 0;
    for (auto& part : parts) {
        if (part.size() < 4) continue;   // dust — drop (would be a scatter candidate later)
        // COLLISION PROXY (mirrors the original fell, F2): the render voxels include ~18k
        // canopy MICRO leaves that don't greedy-merge — feeding them as collision makes a
        // thousands-of-box body that hangs the solver. Collide on a COARSE wood-only proxy
        // (one unit box per wood cell, leaves are render-only cargo); pure-leaf chunks get a
        // single bbox box so they still land.
        std::vector<KinematicVoxel> collision;
        std::unordered_set<int64_t> seenCell;
        glm::vec3 pmin(1e9f), pmax(-1e9f);
        for (const auto& v : part) {
            pmin = glm::min(pmin, v.localPos);
            pmax = glm::max(pmax, v.localPos);
            if (Core::VoxFound::isPassable(v.materialName)) continue;   // §3.10: passable plant matter: no collision
            const glm::ivec3 c(glm::floor(v.localPos));
            const int64_t key = (int64_t(c.x + 4096) << 42) ^ (int64_t(c.y + 4096) << 21) ^ int64_t(c.z + 4096);
            if (seenCell.insert(key).second) {
                KinematicVoxel cv;
                cv.localPos = glm::vec3(c) + glm::vec3(0.5f);
                cv.scale = glm::vec3(1.0f);
                cv.materialName = v.materialName;
                collision.push_back(cv);
            }
        }
        if (collision.empty()) {   // pure-canopy chunk: one box covering it, so it still collides
            KinematicVoxel cv;
            cv.localPos = (pmin + pmax) * 0.5f;
            cv.scale = glm::max(pmax - pmin, glm::vec3(0.5f));
            cv.materialName = "Leaf";
            collision.push_back(cv);
        }
        uint32_t id = spawn("frac", std::move(part), collision, xf, lin, ang, voxelMass);
        if (id != 0) { m_frags.back().gen = newGen; ++spawned; }
    }
    LOG_INFO_FMT("CoherentFragment", "impact fracture: impulse=" << impulse
                 << " -> " << spawned << " chunks (gen " << newGen << ")");
}

CoherentFragmentManager::GatherResult CoherentFragmentManager::gather(
    const glm::vec3& center, float radius, int maxFragments) {
    GatherResult out;
    if (!ready() || maxFragments <= 0) return out;
    struct Candidate { float distance = 0.0f; size_t index = 0; };
    std::vector<Candidate> candidates;
    const float reach = std::clamp(radius, 0.0f, 16.0f);
    for (size_t i = 0; i < m_frags.size(); ++i) {
        const auto* body = m_world->getBodyById(m_frags[i].bodyId);
        if (!body || !body->isAsleep) continue;
        const float d = glm::distance(body->position, center);
        if (d <= reach) candidates.push_back({d, i});
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        return a.distance != b.distance ? a.distance < b.distance : a.index < b.index;
    });

    std::vector<size_t> gathered;
    for (const Candidate& c : candidates) {
        if (out.fragments >= maxFragments) break;
        Frag& f = m_frags[c.index];
        auto* body = m_world->getBodyById(f.bodyId);
        const auto it = m_kinematic->getObjects().find(f.kinId);
        if (!body || !body->isAsleep || it == m_kinematic->getObjects().end()) continue;
        for (const KinematicVoxel& v : it->second.voxels) {
            const float volume = std::max(v.scale.x * v.scale.y * v.scale.z, 0.0f);
            if (volume <= 0.0f || v.materialName.empty()) continue;
            m_gatherRemainder[v.materialName] += volume;
            ++out.voxels;
        }
        m_world->removeBody(body);
        m_kinematic->remove(f.kinId);
        gathered.push_back(c.index);
        ++out.fragments;
    }
    std::sort(gathered.rbegin(), gathered.rend());
    for (size_t i : gathered) m_frags.erase(m_frags.begin() + static_cast<std::ptrdiff_t>(i));
    for (auto& [material, owed] : m_gatherRemainder) {
        const int whole = static_cast<int>(std::floor(owed + 1.0e-4f));
        if (whole > 0) {
            out.items[material] += whole;
            owed = std::max(owed - static_cast<float>(whole), 0.0f);
        }
        if (owed > 1.0e-4f) out.carried[material] = owed;
    }
    return out;
}

void CoherentFragmentManager::clear() {
    for (const auto& f : m_frags) {
        if (m_world) {
            if (Physics::VoxelRigidBody* b = m_world->getBodyById(f.bodyId)) {
                m_world->removeBody(b);
            }
        }
        if (m_kinematic) m_kinematic->remove(f.kinId);
    }
    m_frags.clear();
    m_gatherRemainder.clear();
}

} // namespace Core
} // namespace Phyxel
