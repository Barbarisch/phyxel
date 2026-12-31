#include "physics/VoxelDynamicsWorld.h"
#include "utils/Logger.h"
#include "solver_shared.h"   // shaders/: phxImpulseWeight + IMPULSE_* (one impulse law, Phase 4)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <future>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace Phyxel {
namespace Physics {

// ---- Parallel helper --------------------------------------------------------
// Splits [0, count) into m_threadCount chunks.
// Calls func(begin, end) on each chunk — chunk 0 runs on the calling thread,
// the rest run as std::async tasks so MSVC's concrt thread pool is reused.
namespace {
template<typename F>
void parallelRange(size_t count, int threadCount, F&& func) {
    if (count == 0) return;
    size_t tc = static_cast<size_t>(std::max(1, threadCount));
    if (tc == 1 || count <= tc) {
        func(0, count);
        return;
    }
    size_t chunk = (count + tc - 1) / tc;
    std::vector<std::future<void>> futures;
    futures.reserve(tc - 1);
    for (size_t t = 1; t < tc; ++t) {
        size_t b = t * chunk;
        size_t e = std::min(b + chunk, count);
        if (b >= count) break;
        futures.push_back(std::async(std::launch::async, [b, e, &func] { func(b, e); }));
    }
    func(0, std::min(chunk, count));  // main thread handles chunk 0
    for (auto& f : futures) f.get();
}
} // namespace

// ---- Construction -----------------------------------------------------------

VoxelDynamicsWorld::VoxelDynamicsWorld() {
    unsigned int hw = std::thread::hardware_concurrency();
    m_threadCount = hw > 0 ? static_cast<int>(hw) : 4;
}

// ---- Terrain ----

bool VoxelDynamicsWorld::anyStaticSolidInAABB(const glm::vec3& lo, const glm::vec3& hi) const {
    std::vector<OccupiedBox> hits;
    std::vector<const VoxelOccupancyGrid*> all;   // F7.8: the overrides replace their chunk's grid
    for (const auto* g : m_grids) {
        if (!g) continue;
        const glm::ivec3 o = g->getChunkOrigin();
        if (!m_gridOverride.count(chunkKey(o.x >> 5, o.y >> 5, o.z >> 5))) all.push_back(g);
    }
    for (const auto& kv : m_gridOverride) all.push_back(kv.second);
    for (const auto* g : all) {
        if (!g) continue;
        const glm::vec3 cLo = g->chunkWorldMin(), cHi = g->chunkWorldMax();
        if (hi.x < cLo.x || lo.x > cHi.x || hi.y < cLo.y || lo.y > cHi.y ||
            hi.z < cLo.z || lo.z > cHi.z)
            continue;
        g->queryAABB(lo, hi, hits);
        if (!hits.empty()) return true;
    }
    return false;
}

void VoxelDynamicsWorld::registerGrid(VoxelOccupancyGrid* grid) {
    if (!grid) return;
    // U1a: dedup via the chunk-coord map — O(1), so re-registering on an air→content
    // transition is cheap (it happens on the edit/rebuild path, not just once at load).
    const glm::ivec3 o = grid->getChunkOrigin();
    auto [it, inserted] = m_gridByChunk.try_emplace(chunkKey(o.x >> 5, o.y >> 5, o.z >> 5), grid);
    if (inserted) {
        m_grids.push_back(grid);
        LOG_DEBUG_FMT("VoxelDynamicsWorld", "registerGrid into world=" << static_cast<const void*>(this)
                      << " grid=" << static_cast<const void*>(grid) << " total=" << m_grids.size());
    } else if (it->second != grid) {
        // Two grids claim one chunk coord — the 1-grid-per-chunk invariant broke. Keep the
        // incumbent (don't silently swap the collision surface) and flag it.
        LOG_WARN("VoxelDynamicsWorld", "registerGrid: chunk-coord collision, keeping incumbent grid");
    }
}

void VoxelDynamicsWorld::setGridOverride(const glm::ivec3& c, VoxelOccupancyGrid* grid) {   // F7.8
    if (grid) m_gridOverride[chunkKey(c.x, c.y, c.z)] = grid;
    else m_gridOverride.erase(chunkKey(c.x, c.y, c.z));
}

void VoxelDynamicsWorld::unregisterGrid(VoxelOccupancyGrid* grid) {
    if (!grid) return;
    m_grids.erase(std::remove(m_grids.begin(), m_grids.end(), grid), m_grids.end());
    const glm::ivec3 o = grid->getChunkOrigin();
    auto it = m_gridByChunk.find(chunkKey(o.x >> 5, o.y >> 5, o.z >> 5));
    if (it != m_gridByChunk.end() && it->second == grid)   // erase only if it's ours
        m_gridByChunk.erase(it);
}

void VoxelDynamicsWorld::gatherGridsOverlapping(const glm::vec3& mn, const glm::vec3& mx,
                                                std::vector<VoxelOccupancyGrid*>& out) const {
    out.clear();
    if (m_gridByChunk.empty() && m_gridOverride.empty()) return;
    // Chunk-coord span the AABB touches. floorDiv by 32 (grids live at multiples of 32);
    // shifting a negative int is fine here because we want arithmetic floor, so use a
    // branch to floor toward -inf.
    auto floorDiv32 = [](float v) -> int {
        return static_cast<int>(std::floor(v / 32.0f));
    };
    const int x0 = floorDiv32(mn.x), x1 = floorDiv32(mx.x);
    const int y0 = floorDiv32(mn.y), y1 = floorDiv32(mx.y);
    const int z0 = floorDiv32(mn.z), z1 = floorDiv32(mx.z);
    for (int cx = x0; cx <= x1; ++cx)
    for (int cy = y0; cy <= y1; ++cy)
    for (int cz = z0; cz <= z1; ++cz) {
        const uint64_t k = chunkKey(cx, cy, cz);
        auto ov = m_gridOverride.find(k);   // F7.8
        if (ov != m_gridOverride.end()) {
            out.push_back(ov->second);
            continue;
        }
        auto it = m_gridByChunk.find(k);
        if (it != m_gridByChunk.end()) out.push_back(it->second);
    }
}


// ---- Body management --------------------------------------------------------

VoxelRigidBody* VoxelDynamicsWorld::createBody(const std::vector<LocalBox>& boxes,
                                                const glm::vec3& worldPos,
                                                const glm::quat& orientation,
                                                float restitution, float friction,
                                                float linearDamp, float angularDamp) {
    auto body = std::make_unique<VoxelRigidBody>(m_nextId++);
    for (const auto& b : boxes)
        body->addLocalBox(b);
    body->finalizeShape();

    body->position      = worldPos;
    body->orientation   = glm::normalize(orientation);
    body->restitution   = restitution;
    body->friction      = friction;
    body->linearDamping = linearDamp;
    body->angularDamping= angularDamp;

    VoxelRigidBody* raw = body.get();
    m_bodies.push_back(std::move(body));
    return raw;
}

VoxelRigidBody* VoxelDynamicsWorld::createVoxelBody(const glm::vec3& worldPos,
                                                      const glm::vec3& halfExtents,
                                                      float mass,
                                                      float restitution,
                                                      float friction) {
    LocalBox box;
    box.offset      = glm::vec3(0.0f);
    box.halfExtents = halfExtents;
    box.mass        = mass;
    return createBody({box}, worldPos, glm::quat(1,0,0,0), restitution, friction);
}

int VoxelDynamicsWorld::applyImpulse(const glm::vec3& center, float radius, float impulse, float upBias,
                                     const glm::vec3& axis, float cosHalf) {
    using namespace Phyxel::DebrisShared;
    if (!(impulse > 0.0f) || !(radius > 0.0f)) return 0;
    int pushed = 0;
    for (auto& up : m_bodies) {
        VoxelRigidBody* b = up.get();
        if (!b || b->isDead) continue;
        const glm::vec3 off = b->position - center;
        const float d = glm::length(off);
        if (d < radius * IMPULSE_WAKE_SCALE) b->wake();   // same wake reach as the GPU half
        const float w = phxImpulseWeight(d, radius);
        if (w <= 0.0f) continue;
        const glm::vec3 radial = (d > 1e-4f) ? off / d : glm::vec3(0.0f, 1.0f, 0.0f);
        if (cosHalf != IMPULSE_RADIAL && glm::dot(radial, axis) < cosHalf) continue;
        const glm::vec3 blended = glm::mix(radial, glm::vec3(0.0f, 1.0f, 0.0f), glm::clamp(upBias, 0.0f, 1.0f));
        const float bl = glm::length(blended);
        const glm::vec3 dir = (bl > 1e-4f) ? blended / bl : glm::vec3(0.0f, 1.0f, 0.0f);
        glm::vec3 dv = dir * (impulse * w / std::max(b->getTotalMass(), 1e-3f));
        const float s = glm::length(dv);
        if (s > IMPULSE_MAX_DV) dv *= IMPULSE_MAX_DV / s;
        b->linearVelocity += dv;
        b->wake();
        ++pushed;
    }
    return pushed;
}

void VoxelDynamicsWorld::removeBody(VoxelRigidBody* body) {
    removeConstraintsForBody(body);
    for (auto pit = m_ignoredPairs.begin(); pit != m_ignoredPairs.end();) {
        const uint64_t k = *pit;
        if (static_cast<uint32_t>(k >> 32) == body->id || static_cast<uint32_t>(k) == body->id) pit = m_ignoredPairs.erase(pit);
        else ++pit;
    }
    if (!body) return;
    auto it = std::find_if(m_bodies.begin(), m_bodies.end(),
                           [body](const auto& u) { return u.get() == body; });
    if (it != m_bodies.end()) {
        const uint32_t id = body->id;
        m_bodies.erase(it);
        wakeSleepersTouching(id);   // support vanished → dependents must resettle
    }
}

uint32_t VoxelDynamicsWorld::createBallSocket(VoxelRigidBody* bodyA, VoxelRigidBody* bodyB,
                                               const glm::vec3& localAnchorA,
                                               const glm::vec3& localAnchorB,
                                               float maxSwingRadians) {
    if (!bodyA || !bodyB || bodyA == bodyB) return 0;
    BallSocketConstraint c;
    c.id = m_nextConstraintId++;
    c.bodyA = bodyA;
    c.bodyB = bodyB;
    c.localAnchorA = localAnchorA;
    c.localAnchorB = localAnchorB;
    c.restRelative = glm::normalize(glm::inverse(bodyA->orientation) * bodyB->orientation);
    c.maxSwing = std::max(0.0f, std::min(maxSwingRadians, 3.14159265f));
    m_constraints.push_back(c);
    return c.id;
}

void VoxelDynamicsWorld::removeConstraint(uint32_t constraintId) {
    m_constraints.erase(std::remove_if(m_constraints.begin(), m_constraints.end(),
        [constraintId](const BallSocketConstraint& c) { return c.id == constraintId; }),
        m_constraints.end());
}

void VoxelDynamicsWorld::removeConstraintsForBody(VoxelRigidBody* body) {
    m_constraints.erase(std::remove_if(m_constraints.begin(), m_constraints.end(),
        [body](const BallSocketConstraint& c) { return c.bodyA == body || c.bodyB == body; }),
        m_constraints.end());
}

void VoxelDynamicsWorld::removeAllBodies() {
    m_constraints.clear();
    m_ignoredPairs.clear();
    m_bodies.clear();
    m_contacts.clear();
    m_manifoldCache.clear();
}

size_t VoxelDynamicsWorld::getActiveCount() const {
    size_t count = 0;
    for (const auto& b : m_bodies)
        if (!b->isAsleep) ++count;
    return count;
}

VoxelRigidBody* VoxelDynamicsWorld::getBodyById(uint32_t id) const {
    for (const auto& b : m_bodies)
        if (b->id == id) return b.get();
    return nullptr;
}

// ---- Simulation -------------------------------------------------------------

void VoxelDynamicsWorld::stepSimulation(float deltaTime, int maxSubsteps, float fixedStep) {
    // Frame-accumulated observability (2026-08-07): the per-substep snapshot
    // fields lie once substeps multiply, so substep count and total wall time
    // are accumulated across THIS call and reset at entry.
    m_broadphaseStats.substeps = 0;
    m_broadphaseStats.stepTotalMs = 0.0;
    m_broadphaseStats.solverMs = 0.0;
    const auto stepStart = std::chrono::high_resolution_clock::now();

    m_accumulator += deltaTime;
    int steps = 0;
    while (m_accumulator >= fixedStep && steps < maxSubsteps) {
        substep(fixedStep);
        m_accumulator -= fixedStep;
        ++steps;
    }
    if (steps == maxSubsteps)
        m_accumulator = 0.0f;

    m_broadphaseStats.substeps = steps;
    m_broadphaseStats.stepTotalMs =
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - stepStart).count();
}

void VoxelDynamicsWorld::substep(float dt) {
    integrateVelocities(dt);

    m_contacts.clear();
    generateContacts();

    // Fast impacts wake sleeping bodies BEFORE prepare, so a woken body is solved as
    // dynamic this very substep (a slow touch leaves the sleeper static — restable).
    wakeFromImpacts();

    // prepareContacts — each contact is independent (no body writes). Only fan
    // out for LARGE contact sets: at typical counts (a few hundred) the
    // std::async task-launch overhead exceeds the work (2026-08-07 perf plan).
    constexpr size_t kPrepareParallelThreshold = 4096;
    if (m_contacts.size() < kPrepareParallelThreshold) {
        for (auto& c : m_contacts)
            VoxelContactSolver::prepareContact(c, dt);
    } else {
        parallelRange(m_contacts.size(), m_threadCount, [&](size_t b, size_t e) {
            for (size_t i = b; i < e; ++i)
                VoxelContactSolver::prepareContact(m_contacts[i], dt);
        });
    }

    // Soft-step solve (docs/archive/PhysicsRestOverhaul.md): warm start → biased iterations →
    // integrate positions → bias-free relax (removes injected correction energy) →
    // restitution pass → persist impulses for next step's warm start.
    const auto solveStart = std::chrono::high_resolution_clock::now();
    warmStartContacts();
    const auto sp = VoxelContactSolver::makeParams(dt);
    VoxelContactSolver::solvePass(m_contacts, sp, /*useBias=*/true,
                                  VoxelContactSolver::SOLVER_ITERATIONS);
    solveConstraints(dt, 10);
    integratePositions(dt);
    projectConstraints(4);
    VoxelContactSolver::solvePass(m_contacts, sp, /*useBias=*/false,
                                  VoxelContactSolver::RELAX_ITERATIONS);
    VoxelContactSolver::applyRestitution(m_contacts);
    storeManifolds();
    m_broadphaseStats.solverMs +=
        std::chrono::duration<double, std::milli>(
            std::chrono::high_resolution_clock::now() - solveStart).count();

    updateSleepState(dt);
    cleanupDead();
}

static uint64_t ignoredPairKey(uint32_t a, uint32_t b) {
    if (a > b) std::swap(a, b);
    return (static_cast<uint64_t>(a) << 32) | b;
}

void VoxelDynamicsWorld::ignoreCollision(const VoxelRigidBody* a, const VoxelRigidBody* b) {
    if (a && b && a != b) m_ignoredPairs.insert(ignoredPairKey(a->id, b->id));
}

bool VoxelDynamicsWorld::collisionIgnored(uint32_t idA, uint32_t idB) const {
    return !m_ignoredPairs.empty() && m_ignoredPairs.count(ignoredPairKey(idA, idB)) != 0;
}

void VoxelDynamicsWorld::projectConstraints(int iterations) {
    // Joint drift is removed by moving the bodies (mass-weighted, linear + angular), never by adding velocity: a
    // velocity-level (Baumgarte) correction stays in the body as kinetic energy and flung ragdoll limbs at the
    // 240 Hz substep rate (2026-12-30). Same idea as Box2D's position solver.
    if (m_constraints.empty()) return;
    constexpr float kFraction = 0.5f;      // of the remaining error, per iteration
    constexpr float kMaxStep = 0.05f;      // m per iteration: a deep initial error is walked out, not snapped
    auto skew = [](const glm::vec3& v) {
        return glm::mat3(0.0f, v.z, -v.y,  -v.z, 0.0f, v.x,  v.y, -v.x, 0.0f);
    };
    auto rotateBy = [](VoxelRigidBody* b, const glm::vec3& rot) {
        const float a = glm::length(rot);
        if (a < 1e-7f || !std::isfinite(a)) return;
        b->orientation = glm::normalize(glm::angleAxis(std::min(a, 0.25f), rot / a) * b->orientation);
        b->updateInertiaTensorWorld();
    };
    for (int iteration = 0; iteration < iterations; ++iteration) {
        for (auto& c : m_constraints) {
            VoxelRigidBody* A = c.bodyA;
            VoxelRigidBody* B = c.bodyB;
            if (!A || !B || A->isDead || B->isDead || (A->isAsleep && B->isAsleep)) continue;
            const float imA = A->isAsleep ? 0.0f : A->invMass, imB = B->isAsleep ? 0.0f : B->invMass;
            const glm::mat3 iiA = A->isAsleep ? glm::mat3(0.0f) : A->invInertiaTensorWorld;
            const glm::mat3 iiB = B->isAsleep ? glm::mat3(0.0f) : B->invInertiaTensorWorld;

            const glm::vec3 rA = A->orientation * c.localAnchorA;
            const glm::vec3 rB = B->orientation * c.localAnchorB;
            glm::vec3 error = (B->position + rB) - (A->position + rA);
            const float el = glm::length(error);
            if (el > 1e-5f && std::isfinite(el)) {
                if (el * kFraction > kMaxStep) error *= kMaxStep / (el * kFraction);
                const glm::mat3 sA = skew(rA), sB = skew(rB);
                const glm::mat3 K = glm::mat3(imA + imB) - sA * iiA * sA - sB * iiB * sB;
                if (std::abs(glm::determinant(K)) > 1e-12f) {
                    const glm::vec3 P = glm::inverse(K) * (-error * kFraction);   // positional impulse on B
                    if (std::isfinite(P.x + P.y + P.z)) {
                        A->position -= P * imA;
                        rotateBy(A, iiA * glm::cross(rA, -P));
                        B->position += P * imB;
                        rotateBy(B, iiB * glm::cross(rB, P));
                    }
                }
            }

            if (c.maxSwing >= 3.1415f) continue;
            const glm::quat restWorldB = A->orientation * c.restRelative;
            glm::quat delta = glm::normalize(B->orientation * glm::inverse(restWorldB));
            if (delta.w < 0.0f) delta = -delta;
            const float angle = 2.0f * std::acos(glm::clamp(delta.w, -1.0f, 1.0f));
            if (angle <= c.maxSwing) continue;
            glm::vec3 axis(delta.x, delta.y, delta.z);
            const float axisLen = glm::length(axis);
            if (axisLen < 1e-6f) continue;
            axis /= axisLen;
            const float k = glm::dot(axis, (iiA + iiB) * axis);
            if (k < 1e-9f) continue;
            const float L = -(angle - c.maxSwing) * kFraction / k;   // angular positional impulse on B
            rotateBy(A, iiA * (axis * -L));
            rotateBy(B, iiB * (axis * L));
        }
    }
}

void VoxelDynamicsWorld::solveConstraints(float dt, int iterations) {
    // Sequential-impulse ball sockets with a swing-cone limit (character ragdolls). The point constraint uses the
    // full 3x3 effective mass -- linear AND angular terms -- because the joint sits off each body's centre: a
    // linear-only mass (the first version) overshot on long limbs and blew a ragdoll apart within 0.1 s.
    if (dt <= 0.0f || m_constraints.empty()) return;
    auto skew = [](const glm::vec3& v) {
        return glm::mat3(0.0f, v.z, -v.y,  -v.z, 0.0f, v.x,  v.y, -v.x, 0.0f);   // column-major [v]x
    };
    for (int iteration = 0; iteration < iterations; ++iteration) {
        for (auto& c : m_constraints) {
            VoxelRigidBody* A = c.bodyA;
            VoxelRigidBody* B = c.bodyB;
            if (!A || !B || A->isDead || B->isDead) continue;
            if (!std::isfinite(A->position.x + A->linearVelocity.x + A->angularVelocity.x + A->orientation.w) ||
                !std::isfinite(B->position.x + B->linearVelocity.x + B->angularVelocity.x + B->orientation.w)) {
                static bool loggedIn = false;   // the NaN arrived from outside this solver
                if (!loggedIn) {
                    loggedIn = true;
                    LOG_WARN("VoxelDynamicsWorld", "ball socket {}: a body was already non-finite on entry "
                             "(A asleep {}, B asleep {})", c.id, A->isAsleep, B->isAsleep);
                }
                continue;
            }
            if (A->isAsleep && B->isAsleep) continue;
            // A sleeping body acts as fixed for this joint (waking it would let neighbouring limbs wake each other
            // forever and the ragdoll would never settle).
            const float imA = A->isAsleep ? 0.0f : A->invMass, imB = B->isAsleep ? 0.0f : B->invMass;
            const glm::mat3 iiA = A->isAsleep ? glm::mat3(0.0f) : A->invInertiaTensorWorld;
            const glm::mat3 iiB = B->isAsleep ? glm::mat3(0.0f) : B->invInertiaTensorWorld;

            // ---- point: anchors coincide ----
            const glm::vec3 rA = A->orientation * c.localAnchorA;
            const glm::vec3 rB = B->orientation * c.localAnchorB;
            const glm::vec3 error = (B->position + rB) - (A->position + rA);
            const glm::vec3 vRel = (B->linearVelocity + glm::cross(B->angularVelocity, rB)) -
                                   (A->linearVelocity + glm::cross(A->angularVelocity, rA));
            const glm::mat3 sA = skew(rA), sB = skew(rB);
            const glm::mat3 K = glm::mat3(imA + imB) - sA * iiA * sA - sB * iiB * sB;
            (void)error;
            if (std::abs(glm::determinant(K)) > 1e-12f) {
                const glm::vec3 lambda = glm::inverse(K) * (-vRel);   // impulse on B; -lambda on A
                if (!std::isfinite(lambda.x + lambda.y + lambda.z)) {
                    static bool logged = false;
                    if (!logged) {
                        logged = true;
                        LOG_WARN("VoxelDynamicsWorld", "ball socket {}: non-finite impulse (det {}, vRel {} {} {}, "
                                 "posA {} {} {}, posB {} {} {}) - skipped", c.id, glm::determinant(K), vRel.x, vRel.y,
                                 vRel.z, A->position.x, A->position.y, A->position.z, B->position.x, B->position.y,
                                 B->position.z);
                    }
                    continue;
                }
                A->linearVelocity  -= lambda * imA;
                A->angularVelocity -= iiA * glm::cross(rA, lambda);
                B->linearVelocity  += lambda * imB;
                B->angularVelocity += iiB * glm::cross(rB, lambda);
            }

            // ---- swing cone: B's rotation relative to A stays within maxSwing of the captured rest ----
            if (c.maxSwing >= 3.1415f) continue;
            const glm::quat restWorldB = A->orientation * c.restRelative;          // where B would be at rest
            glm::quat delta = glm::normalize(B->orientation * glm::inverse(restWorldB));   // world-frame deviation
            if (delta.w < 0.0f) delta = -delta;
            const float angle = 2.0f * std::acos(glm::clamp(delta.w, -1.0f, 1.0f));
            if (angle <= c.maxSwing) continue;
            glm::vec3 axis(delta.x, delta.y, delta.z);
            const float axisLen = glm::length(axis);
            if (axisLen < 1e-6f) continue;
            axis /= axisLen;   // world axis; positive relative spin about it opens the angle further
            const float k = glm::dot(axis, (iiA + iiB) * axis);
            if (k < 1e-9f) continue;
            const float current = glm::dot(B->angularVelocity - A->angularVelocity, axis);
            const float desired = 0.0f;                // stop opening further; projectConstraints closes the excess
            if (current <= desired) continue;          // already closing: one-sided
            const float lambda = (desired - current) / k;   // < 0
            if (!std::isfinite(lambda)) continue;
            A->angularVelocity -= iiA * (axis * lambda);
            B->angularVelocity += iiB * (axis * lambda);
        }
    }
}

// ---- Rest overhaul helpers (docs/archive/PhysicsRestOverhaul.md) ------------------------

void VoxelDynamicsWorld::wakeChain(VoxelRigidBody* body) {
    std::vector<VoxelRigidBody*> stack{body};
    while (!stack.empty()) {
        VoxelRigidBody* cur = stack.back();
        stack.pop_back();
        if (!cur->isAsleep) continue;
        cur->isAsleep      = false;
        cur->sleepTimer    = 0.0f;
        cur->sleepPosTimer = 0.0f;
        cur->sleepRefPos   = cur->position;
        for (uint32_t id : cur->touchingAtSleep) {
            VoxelRigidBody* nb = getBodyById(id);
            if (nb && nb->isAsleep) stack.push_back(nb);
        }
        cur->touchingAtSleep.clear();
    }
}

void VoxelDynamicsWorld::wakeSleepersTouching(uint32_t bodyId) {
    // A body vanished (died / removed): anything that slept resting against it must
    // wake or it would float on the memory of its support.
    for (auto& b : m_bodies) {
        if (!b->isAsleep) continue;
        const auto& t = b->touchingAtSleep;
        if (std::find(t.begin(), t.end(), bodyId) != t.end())
            wakeChain(b.get());
    }
}

void VoxelDynamicsWorld::wakeFromImpacts() {
    for (const auto& cp : m_contacts) {
        if (!cp.bodyB) continue;                       // terrain/kinematic handled elsewhere
        const bool aS = cp.bodyA->isAsleep;
        const bool bS = cp.bodyB->isAsleep;
        if (aS == bS) continue;                        // both awake (or, impossibly, both asleep)
        VoxelRigidBody* sleeper = aS ? cp.bodyA : cp.bodyB;
        VoxelRigidBody* mover   = aS ? cp.bodyB : cp.bodyA;
        // Approach speed of the awake body along the contact normal (sleeper is still).
        glm::vec3 vm = mover->linearVelocity +
                       glm::cross(mover->angularVelocity,
                                  cp.worldPos - mover->position);
        // normal points B→A; approaching means relVn = dot(vA - vB, n) < 0 either way.
        float relVn = (mover == cp.bodyA) ? glm::dot(vm, cp.normal)
                                          : -glm::dot(vm, cp.normal);
        if (relVn < -WAKE_IMPACT_SPEED)
            wakeChain(sleeper);
    }
}

void VoxelDynamicsWorld::warmStartContacts() {
    if (m_manifoldCache.empty()) return;
    constexpr float kMatchTolSq = 0.04f * 0.04f;   // 4 cm point-identity tolerance
    // Each cached point warm-starts ONE contact. A body made of many small boxes (a ragdoll limb at 1/8 m) has
    // dozens of contacts within the tolerance of the same cached point; re-applying its impulse to every one of
    // them multiplied it and launched the limb at hundreds of rad/s (2026-12-30).
    std::unordered_map<uint64_t, uint8_t> usedPoints;
    for (auto& cp : m_contacts) {
        auto it = m_manifoldCache.find(cp.pairKey);
        if (it == m_manifoldCache.end()) continue;
        uint8_t& used = usedPoints[cp.pairKey];
        const glm::vec3 localPosA =
            glm::inverse(cp.bodyA->orientation) * (cp.worldPos - cp.bodyA->position);
        const CachedManifold& m = it->second;
        for (int i = 0; i < m.count; ++i) {
            if (used & (1u << i)) continue;
            const glm::vec3 d = m.pts[i].localPosA - localPosA;
            if (glm::dot(d, d) > kMatchTolSq) continue;
            used |= static_cast<uint8_t>(1u << i);
            cp.lambdaN  = m.pts[i].lambdaN;
            cp.lambdaT1 = m.pts[i].lambdaT1;
            cp.lambdaT2 = m.pts[i].lambdaT2;
            const glm::vec3 imp = cp.lambdaN  * cp.normal
                                + cp.lambdaT1 * cp.tangent1
                                + cp.lambdaT2 * cp.tangent2;
            if (!cp.bodyA->isAsleep) cp.bodyA->applyImpulse(imp, cp.worldPos);
            if (cp.bodyB && !cp.bodyB->isAsleep) cp.bodyB->applyImpulse(-imp, cp.worldPos);
            break;
        }
    }
}

void VoxelDynamicsWorld::storeManifolds() {
    std::unordered_map<uint64_t, CachedManifold> next;
    next.reserve(m_contacts.size());
    for (const auto& cp : m_contacts) {
        if (cp.lambdaN == 0.0f && cp.lambdaT1 == 0.0f && cp.lambdaT2 == 0.0f) continue;
        CachedManifold& m = next[cp.pairKey];
        if (m.count >= 4) continue;
        CachedContactPoint& pt = m.pts[m.count++];
        pt.localPosA =
            glm::inverse(cp.bodyA->orientation) * (cp.worldPos - cp.bodyA->position);
        pt.lambdaN  = cp.lambdaN;
        pt.lambdaT1 = cp.lambdaT1;
        pt.lambdaT2 = cp.lambdaT2;
    }
    m_manifoldCache = std::move(next);
}

// ---- Parallel physics phases ------------------------------------------------

void VoxelDynamicsWorld::integrateVelocities(float dt) {
    size_t n = m_bodies.size();
    parallelRange(n, m_threadCount, [&](size_t b, size_t e) {
        for (size_t i = b; i < e; ++i) {
            auto& body = m_bodies[i];
            if (body->isDead || body->isAsleep || body->invMass == 0.0f) continue;
            body->updateInertiaTensorWorld();
            body->linearVelocity += m_gravity * dt;
            // Buoyancy + water drag (small-scale water plan Phase 4.2): enters exactly where
            // gravity does. Anti-gravity scales with the submerged fraction × the body's density
            // ratio, so a floater settles bobbing around its equilibrium line (~1/buoyancy under)
            // and a dense body just falls slower; the extra damping is what kills the bob into a
            // rest instead of a perpetual oscillator. Query is read-only + thread-safe (see
            // setWaterQuery); null query = bit-identical dry behavior.
            float wet = 0.0f;
            glm::vec3 dampRef(0.0f);   // 26.25: what the material damping pulls toward - the ground, or (touching water) the current
            if (m_waterQuery) {
                glm::vec3 mn, mx;
                body->getWorldAABB(mn, mx);
                wet = m_waterQuery(mn, mx);
                if (wet > 0.0f) {
                    if (m_waterFlowQuery) { const glm::vec3 fl = m_waterFlowQuery(0.5f * (mn + mx)); dampRef = glm::vec3(fl.x, 0.0f, fl.z); }
                    body->linearVelocity -= m_gravity * (wet * body->buoyancy) * dt;
                    // One water law for both worlds (solver_shared.h, Phase 6c).
                    constexpr float kWaterLinearDrag  = Phyxel::DebrisShared::WATER_LINEAR_DRAG;
                    constexpr float kWaterAngularDrag = Phyxel::DebrisShared::WATER_ANGULAR_DRAG;
                    // 24.9: the waterline's radiation damping only - relative to the water (25.28: against the ground it braked a
                    // float riding a current to ~0.57 of it)
                    if (wet < 1.0f) {
                        glm::vec3 wv(0.0f);
                        if (m_waterFlowQuery) { const glm::vec3 fl = m_waterFlowQuery(0.5f * (mn + mx)); wv = glm::vec3(fl.x, 0.0f, fl.z); }
                        body->linearVelocity = wv + (body->linearVelocity - wv) * std::pow(1.0f - kWaterLinearDrag, dt * wet);
                    }
                    {   // 24.9: form drag on the velocity RELATIVE TO THE WATER, k = Cd (A / V) b f / 2 (solver_shared.h) - against
                        // the ground it braked a floater riding a current (FloaterDrifts...: 0.78 of 1.6 m/s)
                        glm::vec3 water(0.0f);
                        if (m_waterFlowQuery) { const glm::vec3 fl = m_waterFlowQuery(0.5f * (mn + mx)); water = glm::vec3(fl.x, 0.0f, fl.z); }
                        const glm::vec3 rel = body->linearVelocity - water;
                        const float sp = glm::length(rel);
                        if (sp > 1e-4f) {
                            const glm::vec3 u = glm::abs(rel) / sp;
                            const glm::vec3 he = glm::max(0.5f * (mx - mn), glm::vec3(1e-4f));   // the world AABB (the GPU uses its local box)
                            const float areaOverVol = 4.0f * (he.y * he.z * u.x + he.x * he.z * u.y + he.x * he.y * u.z) / (8.0f * he.x * he.y * he.z);
                            const float k = Phyxel::DebrisShared::WATER_FORM_CD * areaOverVol * body->buoyancy * wet * 0.5f;
                            body->linearVelocity = water + rel / (1.0f + k * sp * dt);
                        }
                    }
                    body->angularVelocity *= std::pow(1.0f - kWaterAngularDrag, dt * wet);
                    // Current force (tangible-water Phase E): moving water carries what floats
                    // in it — a relative drag pulling the body's horizontal velocity toward the
                    // current's, scaled by how submerged it is. Applied AFTER the water damp so
                    // the drift converges to a stable terminal speed ≈ the current's own (the
                    // damp erodes velocity, the coupling restores it toward the flow each step).
                    if (m_waterFlowQuery) {
                        const glm::vec3 flow = m_waterFlowQuery(0.5f * (mn + mx));
                        if (flow.x != 0.0f || flow.z != 0.0f) {
                            constexpr float kCurrentCouple = Phyxel::DebrisShared::WATER_CURRENT_COUPLE;
                            const float k = std::min(1.0f, kCurrentCouple * wet * dt);
                            body->linearVelocity.x += (flow.x - body->linearVelocity.x) * k;
                            body->linearVelocity.z += (flow.z - body->linearVelocity.z) * k;
                        }
                    }
                }
                body->wetLastStep = wet > 0.0f;
            }
            float ld = std::pow(1.0f - body->linearDamping,  dt);
            float ad = std::pow(1.0f - body->angularDamping, dt);
            // 26.25: in water the air resistance acts on the velocity RELATIVE TO THE WATER (the 25.28 / 24.10 rule, a third time):
            // against the ground it held a float at 0.490 of a 0.5 m/s current, and on the GPU - where the body's velocity change
            // goes back into the pond water - it made every float a momentum sink that slowed its own patch of water (0.47 of the
            // creek). The WHOLE damping, not a submerged share: weighted by f a half-sunk float kept half the brake (0.4952 of 0.5)
            // - and air drag on a slow float is negligible beside the water's own laws above. Dry: dampRef = 0, the old law exactly.
            body->linearVelocity  = dampRef + (body->linearVelocity - dampRef) * ld;
            body->angularVelocity *= ad;
            // Anti-tunneling (docs/DestructionSystemV2.md §15.6 A): this solver integrates
            // plain Euler and generates terrain contacts only from a body's current AABB —
            // there is NO CCD. A body moving > ~1 voxel/substep therefore skips clean through
            // a 1-voxel-thick surface (a floating platform, a thin roof) into the void and
            // free-falls to the fall threshold. Cap the per-substep displacement to < the
            // terrain cell size so the discrete contact check can't be jumped. Speed above
            // this is unphysical for CPU rigid bodies (furniture, fells, fracture chunks).
            constexpr float kMaxStepVoxels = 0.9f;
            const float     maxSpeed = kMaxStepVoxels / std::max(dt, 1e-4f);
            const float     sp = glm::length(body->linearVelocity);
            if (sp > maxSpeed) body->linearVelocity *= (maxSpeed / sp);
        }
    });
}

void VoxelDynamicsWorld::integratePositions(float dt) {
    size_t n = m_bodies.size();
    parallelRange(n, m_threadCount, [&](size_t b, size_t e) {
        for (size_t i = b; i < e; ++i) {
            auto& body = m_bodies[i];
            if (body->isDead || body->isAsleep || body->invMass == 0.0f) continue;
            body->position += body->linearVelocity * dt;
            float omegaLen = glm::length(body->angularVelocity);
            if (omegaLen > 1e-6f) {
                float angle = omegaLen * dt;
                glm::vec3 axis = body->angularVelocity / omegaLen;
                glm::quat dq   = glm::angleAxis(angle, axis);
                body->orientation = glm::normalize(dq * body->orientation);
            }
        }
    });
}

void VoxelDynamicsWorld::generateContacts() {
    using Clock = std::chrono::high_resolution_clock;
    const auto tGen0 = Clock::now();   // §15.5 broadphase profiling

    size_t n  = m_bodies.size();
    int    tc = std::max(1, m_threadCount);

    // Build the candidate list and cache each AABB once — awake bodies first ([0, na)),
    // then SLEEPING bodies appended ([na, end)). Sleeping bodies skip the terrain phase
    // (they cannot move) but MUST stay body-body collision candidates: an awake body
    // rests against them (sleeper solved as static) or wakes them on impact. Excluding
    // them entirely let falling bodies tunnel clean through slept piles
    // (docs/archive/PhysicsRestOverhaul.md diagnosis #4).
    struct AwakeBody { VoxelRigidBody* body; glm::vec3 mn, mx; };
    std::vector<AwakeBody> awake;
    awake.reserve(n);
    for (auto& b : m_bodies) {
        if (b->isDead || b->isAsleep || b->invMass == 0.0f) continue;
        AwakeBody ab;
        ab.body = b.get();
        b->getWorldAABB(ab.mn, ab.mx);
        awake.push_back(ab);
    }
    size_t na = awake.size();
    for (auto& b : m_bodies) {
        if (b->isDead || !b->isAsleep || b->invMass == 0.0f) continue;
        AwakeBody ab;
        ab.body = b.get();
        b->getWorldAABB(ab.mn, ab.mx);
        awake.push_back(ab);
    }
    const size_t nAll = awake.size();

    // §15.5: the terrain broadphase visits Σ(boxes) × gridCount grids per substep — cost that
    // scales with WORLD SIZE, not the falling object. Count the calls arithmetically (rather than
    // atomically inside the parallel hot loop, which would distort the timing beside it).
    size_t awakeBoxes = 0;
    for (size_t i = 0; i < na; ++i) awakeBoxes += awake[i].body->getLocalBoxes().size();
    const auto tTerrain0 = Clock::now();

    // ---- Body vs terrain (parallel, per-thread contact buffers) ----
    // Terrain is queried PER COLLISION BOX, not per body: a multi-box body's
    // whole-body AABB spans the entire object (a fallen tree ≈ 10x15x10 m →
    // ~1500 occupied voxels), and pairing every one of those with every body
    // box was terrainBoxes × bodyBoxes narrow-phase tests per substep
    // (~225k for a 150-box fell — the "FPS ≈ 0 while the tree falls" hang;
    // 870 ms/frame measured at 46 boxes). Each box only overlaps a handful of
    // voxels, so per-box queries are O(boxes × ~4) instead.
    std::vector<uint64_t> threadCalls(tc, 0);   // §15.5: actual queryAABB calls (U1a proof)
    if ((!m_gridByChunk.empty() || !m_gridOverride.empty()) && na > 0) {
        std::vector<std::vector<ContactPoint>> threadBufs(tc);
        const float expand = 0.01f;

        parallelRange(na, tc, [&](size_t b, size_t e) {
            size_t chunk = (na + static_cast<size_t>(tc) - 1) / static_cast<size_t>(tc);
            size_t slot  = (chunk > 0) ? (b / chunk) : 0;
            slot = std::min(slot, static_cast<size_t>(tc) - 1);
            auto& buf = threadBufs[slot];
            std::vector<OccupiedBox> terrainBoxes;         // scratch, reused across boxes
            std::vector<VoxelOccupancyGrid*> localGrids;   // grids overlapping THIS body (U1a)

            for (size_t i = b; i < e; ++i) {
                const AwakeBody& ab = awake[i];
                // U1a: gather the few grids under this body's AABB ONCE, reuse across its
                // boxes — a fragment's boxes are all near each other, so this replaces the
                // full m_grids scan (O(worldSize)) with O(chunksTheBodyTouches). Widen by a
                // margin (> the per-box `expand`) so a box whose face sits on a chunk border
                // and expands into the neighbour still sees that neighbour's grid.
                gatherGridsOverlapping(ab.mn - glm::vec3(0.5f), ab.mx + glm::vec3(0.5f), localGrids);
                if (localGrids.empty()) continue;

                const glm::mat3 rot = glm::mat3_cast(ab.body->orientation);
                const glm::mat3 absRot(glm::abs(rot[0]), glm::abs(rot[1]), glm::abs(rot[2]));
                const auto& localBoxes = ab.body->getLocalBoxes();

                for (size_t bi = 0; bi < localBoxes.size(); ++bi) {
                    // Conservative world AABB of THIS box only.
                    const glm::vec3 c  = ab.body->position + rot * localBoxes[bi].offset;
                    const glm::vec3 he = absRot * localBoxes[bi].halfExtents + glm::vec3(expand);
                    for (VoxelOccupancyGrid* grid : localGrids) {
                        terrainBoxes.clear();
                        grid->queryAABB(c - he, c + he, terrainBoxes);
                        ++threadCalls[slot];
                        for (const OccupiedBox& tb : terrainBoxes)
                            VoxelContactSolver::generateOBBvsAABB(ab.body, bi, tb, buf);
                    }
                }
            }
        });

        for (auto& buf : threadBufs)
            m_contacts.insert(m_contacts.end(), buf.begin(), buf.end());
    }

    // §15.5: snapshot the terrain-broadphase cost (written at function end below).
    const double terrainMs =
        std::chrono::duration<double, std::milli>(Clock::now() - tTerrain0).count();

    // ---- Body vs kinematic obstacles (sequential — writes isAsleep) ----
    // Flatten every owner's boxes into the scratch buffer so dynamic bodies are deflected by the
    // UNION of all characters' segment boxes (not just the last one to call setKinematicObstacles).
    m_kinematicObstacles.clear();
    for (const auto& kv : m_obstaclesByOwner)
        m_kinematicObstacles.insert(m_kinematicObstacles.end(), kv.second.begin(), kv.second.end());
    if (!m_kinematicObstacles.empty()) {
        for (auto& body : m_bodies) {
            if (body->isDead || body->invMass == 0.0f) continue;

            glm::vec3 bMin, bMax;
            body->getWorldAABB(bMin, bMax);

            for (const KinematicObstacle& obs : m_kinematicObstacles) {
                glm::vec3 oMin = obs.center - obs.halfExtents;
                glm::vec3 oMax = obs.center + obs.halfExtents;
                if (bMax.x < oMin.x || bMin.x > oMax.x ||
                    bMax.y < oMin.y || bMin.y > oMax.y ||
                    bMax.z < oMin.z || bMin.z > oMax.z) continue;

                OccupiedBox box{obs.center, obs.halfExtents};
                size_t before = m_contacts.size();
                for (size_t bi = 0; bi < body->getLocalBoxes().size(); ++bi)
                    VoxelContactSolver::generateOBBvsAABB(body.get(), bi, box, m_contacts);

                // Wake ONLY on a real generated contact from a MOVING obstacle.
                // The old rule woke (and reset the sleep timer of) any body whose
                // AABB merely overlapped an obstacle — a character standing near a
                // felled tree held its huge fragment awake forever, and the awake
                // body's per-frame contact generation ate ~870 ms/frame.
                const bool touched = m_contacts.size() > before;
                const bool obsMoving = glm::dot(obs.velocity, obs.velocity) > 1e-4f;
                if (touched && body->isAsleep && obsMoving) {
                    wakeChain(body.get());   // wake what rested on/under it too
                }
                if (body->isAsleep) {
                    m_contacts.resize(before);   // sleeping body: discard, nothing to solve
                    continue;
                }
                for (size_t k = before; k < m_contacts.size(); ++k)
                    m_contacts[k].obstacleVelocity = obs.velocity;
            }
        }
    }

    // §15.5: record the substep snapshot (both this early-out and the natural end below).
    // queryAABBCalls is now the ACTUAL count from the indexed path (U1a) — post-fix it is
    // ~boxes × (chunks the body touches), NOT boxes × gridCount. gridCount stays reported as
    // context so the regression test can assert calls do NOT scale with it.
    uint64_t actualCalls = 0;
    for (uint64_t c : threadCalls) actualCalls += c;
    auto recordStats = [&]() {
        m_broadphaseStats.terrainBroadphaseMs = terrainMs;
        m_broadphaseStats.generateContactsMs  =
            std::chrono::duration<double, std::milli>(Clock::now() - tGen0).count();
        m_broadphaseStats.queryAABBCalls    = actualCalls;
        m_broadphaseStats.gridCount         = m_grids.size();
        m_broadphaseStats.awakeBodies       = na;
        m_broadphaseStats.awakeBoxes        = awakeBoxes;
        m_broadphaseStats.contactsGenerated = m_contacts.size();
    };

    // ---- Body vs body: spatial hash broadphase ----
    // Buckets bodies into 3-D cells of CELL_SIZE. Only pairs sharing a cell are
    // tested, reducing average complexity from O(N²) to O(N) for sparse scenes.
    // Candidates include sleeping bodies; pairs where BOTH sleep are skipped.
    if (na == 0 || nAll < 2) { recordStats(); return; }
    {
        static constexpr float CELL_SIZE = 2.0f;
        static constexpr float INV_CELL  = 1.0f / CELL_SIZE;

        // Pack 3 signed cell coords into a uint64 key (21 bits each, offset to positive).
        auto cellKey = [](int x, int y, int z) -> uint64_t {
            uint64_t ux = static_cast<uint64_t>(static_cast<uint32_t>(x + (1 << 20)) & 0x1FFFFF);
            uint64_t uy = static_cast<uint64_t>(static_cast<uint32_t>(y + (1 << 20)) & 0x1FFFFF);
            uint64_t uz = static_cast<uint64_t>(static_cast<uint32_t>(z + (1 << 20)) & 0x1FFFFF);
            return ux | (uy << 21) | (uz << 42);
        };

        // Insert each body into every cell its AABB overlaps (usually 1–8 cells).
        std::unordered_map<uint64_t, std::vector<uint32_t>> spatialHash;
        spatialHash.reserve(nAll * 4);
        for (uint32_t i = 0; i < static_cast<uint32_t>(nAll); ++i) {
            const AwakeBody& ab = awake[i];
            int x0 = static_cast<int>(std::floor(ab.mn.x * INV_CELL));
            int y0 = static_cast<int>(std::floor(ab.mn.y * INV_CELL));
            int z0 = static_cast<int>(std::floor(ab.mn.z * INV_CELL));
            int x1 = static_cast<int>(std::floor(ab.mx.x * INV_CELL));
            int y1 = static_cast<int>(std::floor(ab.mx.y * INV_CELL));
            int z1 = static_cast<int>(std::floor(ab.mx.z * INV_CELL));
            for (int cx = x0; cx <= x1; ++cx)
            for (int cy = y0; cy <= y1; ++cy)
            for (int cz = z0; cz <= z1; ++cz)
                spatialHash[cellKey(cx, cy, cz)].push_back(i);
        }

        // Test each unique pair that shares at least one cell.
        std::unordered_set<uint64_t> testedPairs;
        testedPairs.reserve(nAll * 4);

        for (auto& [key, indices] : spatialHash) {
            size_t nc = indices.size();
            if (nc < 2) continue;
            for (size_t a = 0; a < nc; ++a) {
                for (size_t b = a + 1; b < nc; ++b) {
                    uint32_t ia = indices[a], ib = indices[b];
                    if (ia > ib) std::swap(ia, ib);
                    if (ia >= na) continue;   // both asleep — nothing to solve or wake
                    uint64_t pairKey = (static_cast<uint64_t>(ia) << 32) | static_cast<uint64_t>(ib);
                    if (!testedPairs.insert(pairKey).second) continue;

                    const AwakeBody& A = awake[ia];
                    const AwakeBody& B = awake[ib];
                    // AABB overlap (quick reject using cached extents)
                    if (A.mx.x < B.mn.x || A.mn.x > B.mx.x ||
                        A.mx.y < B.mn.y || A.mn.y > B.mx.y ||
                        A.mx.z < B.mn.z || A.mn.z > B.mx.z) continue;
                    if (A.body->collisionGroup != 0 && A.body->collisionGroup == B.body->collisionGroup &&
            collisionIgnored(A.body->id, B.body->id))
            continue;

                    // PER-BOX AABB pre-reject before the full 15-axis SAT
                    // (2026-08-07 perf plan): compound-vs-compound was a raw
                    // M×N SAT sweep — 3 touching 37-box items = 4,107 SAT
                    // tests/substep. World-space per-box AABBs are computed
                    // ONCE per body pair (also hoisting the toMat3 the SAT
                    // path would otherwise redo M×N times), then only the
                    // overlapping box pairs pay for SAT.
                    const auto& boxesA = A.body->getLocalBoxes();
                    const auto& boxesB = B.body->getLocalBoxes();
                    auto boxAabbs = [](const VoxelRigidBody* body,
                                       std::vector<std::pair<glm::vec3, glm::vec3>>& out) {
                        const glm::mat3 rot = glm::mat3_cast(body->orientation);
                        const auto& boxes = body->getLocalBoxes();
                        out.resize(boxes.size());
                        for (size_t k = 0; k < boxes.size(); ++k) {
                            const glm::vec3 c = body->position + rot * boxes[k].offset;
                            const glm::vec3 he = boxes[k].halfExtents;
                            // Conservative rotated-box AABB: |R| * halfExtents.
                            const glm::vec3 ext(
                                std::abs(rot[0][0]) * he.x + std::abs(rot[1][0]) * he.y + std::abs(rot[2][0]) * he.z,
                                std::abs(rot[0][1]) * he.x + std::abs(rot[1][1]) * he.y + std::abs(rot[2][1]) * he.z,
                                std::abs(rot[0][2]) * he.x + std::abs(rot[1][2]) * he.y + std::abs(rot[2][2]) * he.z);
                            out[k] = {c - ext, c + ext};
                        }
                    };
                    thread_local std::vector<std::pair<glm::vec3, glm::vec3>> aabbsA, aabbsB;
                    boxAabbs(A.body, aabbsA);
                    boxAabbs(B.body, aabbsB);

                    for (size_t bi = 0; bi < boxesA.size(); ++bi) {
                        const auto& [amn, amx] = aabbsA[bi];
                        for (size_t bj = 0; bj < boxesB.size(); ++bj) {
                            const auto& [bmn, bmx] = aabbsB[bj];
                            if (amx.x < bmn.x || amn.x > bmx.x ||
                                amx.y < bmn.y || amn.y > bmx.y ||
                                amx.z < bmn.z || amn.z > bmx.z) continue;
                            VoxelContactSolver::generateOBBvsOBB(A.body, bi, B.body, bj, m_contacts);
                        }
                    }
                }
            }
        }
    }

    recordStats();   // §15.5 broadphase profiling
}

void VoxelDynamicsWorld::updateSleepState(float dt) {
    ++m_stepCounter;
    size_t n = m_bodies.size();

    // Water/sleep interaction (Phase 4.2), sequential because waking chains across
    // bodies: a SLEPT body re-checks the water ~once a second (staggered by id) —
    // rising water must wake what it reaches, including whatever rests on it.
    if (m_waterQuery) {
        for (auto& body : m_bodies) {
            if (!body->isAsleep || body->invMass == 0.0f || body->isDead) continue;
            if ((m_stepCounter + body->id) % 60 != 0) continue;
            glm::vec3 mn, mx;
            body->getWorldAABB(mn, mx);
            if (m_waterQuery(mn, mx) > 0.0f) {
                wakeChain(body.get());
                body->wetLastStep = true;
            }
        }
    }

    // Phase A (parallel): per-body sleep QUALIFICATION timers only — nothing sleeps
    // here. Sleeping is decided per contact ISLAND below, so a body mid-pile can't
    // freeze while its neighbours still move; the pile freezes together (Box3D model).
    parallelRange(n, m_threadCount, [&](size_t b, size_t e) {
        for (size_t i = b; i < e; ++i) {
            auto& body = m_bodies[i];
            if (body->invMass == 0.0f || body->isAsleep || body->isDead) continue;
            // A WET body never sleeps — a floater that slept would hover mid-air when
            // its water drained (sleep freezes position and skips integration).
            if (m_waterQuery && body->wetLastStep) {
                body->sleepTimer    = 0.0f;
                body->sleepPosTimer = 0.0f;
                body->sleepRefPos   = body->position;
                continue;
            }
            float vSq  = glm::dot(body->linearVelocity,  body->linearVelocity);
            float wSq  = glm::dot(body->angularVelocity, body->angularVelocity);
            bool  slow = vSq < VoxelRigidBody::SLEEP_VELOCITY_SQ
                      && wSq < VoxelRigidBody::SLEEP_ANGULAR_SQ;
            if (slow) body->sleepTimer += dt;
            else      body->sleepTimer = 0.0f;
            // Position fallback: a body that has not MOVED for SLEEP_POS_TIME counts as
            // qualified even if something keeps spiking its velocity — but it now feeds
            // the island decision instead of unilaterally freezing mid-pile.
            const glm::vec3 d = body->position - body->sleepRefPos;
            if (glm::dot(d, d) < VoxelRigidBody::SLEEP_POS_EPS * VoxelRigidBody::SLEEP_POS_EPS) {
                body->sleepPosTimer += dt;
                if (body->sleepPosTimer >= VoxelRigidBody::SLEEP_POS_TIME)
                    body->sleepTimer = std::max(body->sleepTimer, VoxelRigidBody::SLEEP_TIME);
            } else {
                body->sleepRefPos   = body->position;
                body->sleepPosTimer = 0.0f;
            }
        }
    });

    // Phase B (sequential): island sleep. Union-find over this substep's
    // dynamic-dynamic contacts among awake bodies; an island sleeps only when EVERY
    // member qualifies — all freeze together with exactly-zero velocities, each
    // recording who it was touching (incl. already-sleeping neighbours,
    // bidirectionally) so wakeChain can un-freeze the pile transitively.
    std::unordered_map<VoxelRigidBody*, int> index;
    std::vector<VoxelRigidBody*> awakeBodies;
    for (auto& b : m_bodies) {
        if (b->isDead || b->isAsleep || b->invMass == 0.0f) continue;
        index.emplace(b.get(), static_cast<int>(awakeBodies.size()));
        awakeBodies.push_back(b.get());
    }
    if (awakeBodies.empty()) return;

    std::vector<int> parent(awakeBodies.size());
    for (size_t i = 0; i < parent.size(); ++i) parent[i] = static_cast<int>(i);
    auto find = [&](int x) {
        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
        return x;
    };
    for (const auto& cp : m_contacts) {
        if (!cp.bodyB) continue;
        auto ia = index.find(cp.bodyA);
        auto ib = index.find(cp.bodyB);
        if (ia == index.end() || ib == index.end()) continue;   // sleeping side: no union
        int ra = find(ia->second), rb = find(ib->second);
        if (ra != rb) parent[ra] = rb;
    }

    std::unordered_map<int, bool> islandCanSleep;
    for (size_t i = 0; i < awakeBodies.size(); ++i) {
        const bool q = awakeBodies[i]->sleepTimer >= VoxelRigidBody::SLEEP_TIME;
        auto [it, inserted] = islandCanSleep.try_emplace(find(static_cast<int>(i)), q);
        if (!inserted) it->second = it->second && q;
    }

    std::unordered_set<VoxelRigidBody*> justSlept;
    for (size_t i = 0; i < awakeBodies.size(); ++i) {
        if (!islandCanSleep[find(static_cast<int>(i))]) continue;
        VoxelRigidBody* b = awakeBodies[i];
        b->isAsleep        = true;
        b->linearVelocity  = glm::vec3(0.0f);
        b->angularVelocity = glm::vec3(0.0f);
        b->touchingAtSleep.clear();
        justSlept.insert(b);
    }
    if (justSlept.empty()) return;

    auto link = [](VoxelRigidBody* from, uint32_t toId) {
        auto& v = from->touchingAtSleep;
        if (std::find(v.begin(), v.end(), toId) == v.end()) v.push_back(toId);
    };
    for (const auto& cp : m_contacts) {
        if (!cp.bodyB) continue;
        VoxelRigidBody* A = cp.bodyA;
        VoxelRigidBody* B = cp.bodyB;
        if (justSlept.count(A)) {
            link(A, B->id);
            // Slept resting against a PRE-EXISTING sleeper: link back too, so waking
            // that sleeper later also wakes us (its own list predates our arrival).
            if (B->isAsleep && !justSlept.count(B)) link(B, A->id);
        }
        if (justSlept.count(B)) {
            link(B, A->id);
            if (A->isAsleep && !justSlept.count(A)) link(A, B->id);
        }
    }
}

// ---- Queries ----------------------------------------------------------------

float VoxelDynamicsWorld::findGroundY(const glm::vec3& feetPos, float halfWidth, float maxSearchDown) const {
    // Subtract a tiny epsilon so the Y upper bound is exclusive: a voxel whose
    // bottom face sits exactly at feetPos.y (i.e. a wall beside the character)
    // is not treated as ground.  Without this, floor(feetPos.y) includes the
    // cell starting AT feetPos.y, causing upward snap ghosts when the character
    // stands adjacent to a wall whose base equals the current surface height.
    glm::vec3 queryMin(feetPos.x - halfWidth, feetPos.y - maxSearchDown, feetPos.z - halfWidth);
    glm::vec3 queryMax(feetPos.x + halfWidth, feetPos.y - 1e-4f,         feetPos.z + halfWidth);

    float best = -std::numeric_limits<float>::max();
    bool  found = false;
    std::vector<VoxelOccupancyGrid*> grids;                 // U1a: only chunks under the column
    gatherGridsOverlapping(queryMin, queryMax, grids);
    for (auto* grid : grids) {
        std::vector<OccupiedBox> boxes;
        grid->queryAABB(queryMin, queryMax, boxes);
        for (const auto& b : boxes) {
            float surfY = b.center.y + b.halfExtents.y;
            if (surfY > best) { best = surfY; found = true; }
        }
    }
    return found ? best : -std::numeric_limits<float>::max();
}

float VoxelDynamicsWorld::groundHeight(const glm::vec3& feetPos, float halfWidth, float maxSearchDown) const {
    // Static terrain answer first, then raise it if a dynamic body supports higher.
    float best = findGroundY(feetPos, halfWidth, maxSearchDown);

    const float yLo  = feetPos.y - maxSearchDown;
    const float yHi  = feetPos.y - 1e-4f;            // matches findGroundY's exclusive top
    const float xMin = feetPos.x - halfWidth, xMax = feetPos.x + halfWidth;
    const float zMin = feetPos.z - halfWidth, zMax = feetPos.z + halfWidth;

    // Dynamic rigid bodies ONLY (furniture, debris). NOT kinematic obstacles —
    // those are character segment boxes; including them lets a character detect
    // its own body as ground. The character is kinematic (never in m_bodies), so
    // this can never self-detect.
    //
    // Per ORIENTED box, via exact down-rays: neither the whole-body AABB roof
    // (crown-height phantom over a fallen tree) nor per-box conservative AABBs
    // (upright-merged slabs inflate into multi-meter platforms once the body
    // rotates — live: characters levitating 3.7m over a fallen birch) give the
    // real standing surface. Five vertical rays through the character column
    // (center + corners) against each OBB in its local frame.
    const glm::vec2 rayXZ[5] = {
        {feetPos.x, feetPos.z},
        {xMin, zMin}, {xMin, zMax}, {xMax, zMin}, {xMax, zMax}
    };
    for (const auto& body : m_bodies) {
        if (body->isDead) continue;
        glm::vec3 bMin, bMax;
        body->getWorldAABB(bMin, bMax);
        if (bMax.x < xMin || bMin.x > xMax) continue;       // XZ column overlap (broad reject)
        if (bMax.z < zMin || bMin.z > zMax) continue;
        if (bMin.y >= yHi || bMax.y <= yLo) continue;       // straddles the band below the feet
        const glm::mat3 rot    = glm::mat3_cast(body->orientation);
        const glm::mat3 rotInv = glm::transpose(rot);
        for (const auto& lb : body->getLocalBoxes()) {
            const glm::vec3 c = body->position + rot * lb.offset;
            const glm::vec3& he = lb.halfExtents;
            for (const auto& xz : rayXZ) {
                // Ray from the top of the band straight down, in OBB local space.
                const glm::vec3 o = rotInv * (glm::vec3(xz.x, yHi, xz.y) - c);
                const glm::vec3 d = rotInv * glm::vec3(0.0f, -1.0f, 0.0f);
                float t0 = 0.0f, t1 = yHi - yLo;    // search band length
                bool hit = true;
                for (int a = 0; a < 3 && hit; ++a) {
                    if (std::fabs(d[a]) < 1e-8f) {
                        if (o[a] < -he[a] || o[a] > he[a]) hit = false;
                        continue;
                    }
                    float ta = (-he[a] - o[a]) / d[a];
                    float tb = ( he[a] - o[a]) / d[a];
                    if (ta > tb) std::swap(ta, tb);
                    t0 = std::max(t0, ta);
                    t1 = std::min(t1, tb);
                    if (t0 > t1) hit = false;
                }
                if (!hit) continue;
                const float top = yHi - t0;          // world y where the ray enters the box
                if (top > best && top > yLo) best = top;
            }
        }
    }
    return best;
}

bool VoxelDynamicsWorld::overlapsTerrain(const glm::vec3& center, const glm::vec3& halfExtents) const {
    glm::vec3 queryMin = center - halfExtents;
    glm::vec3 queryMax = center + halfExtents;
    std::vector<VoxelOccupancyGrid*> grids;                 // U1a: only overlapping chunks
    gatherGridsOverlapping(queryMin, queryMax, grids);
    for (auto* grid : grids) {
        std::vector<OccupiedBox> boxes;
        grid->queryAABB(queryMin, queryMax, boxes);
        if (!boxes.empty()) return true;
    }
    return false;
}

bool VoxelDynamicsWorld::overlapsAnyBody(const glm::vec3& center, const glm::vec3& halfExtents) const {
    glm::vec3 qMin = center - halfExtents;
    glm::vec3 qMax = center + halfExtents;
    std::vector<ContactPoint> scratch;
    for (const auto& body : m_bodies) {
        if (body->isDead || body->invMass == 0.0f) continue;
        glm::vec3 bMin, bMax;
        body->getWorldAABB(bMin, bMax);
        // Whole-body AABB is only the BROAD reject. Blocking on it stops the
        // character at a multi-box body's invisible envelope — a fallen tree's
        // AABB spans trunk + branches, and the player was stopped ~2m from the
        // visible wood in open air (live). And per-box CONSERVATIVE AABBs are
        // not enough either: greedy-merged slabs on a ROTATED (fallen) body
        // inflate into multi-meter phantom platforms (live: an invisible 6x3m
        // floor 5m up, measured via /api/debug/body_boxes — he 3.68x1.46x3.69
        // from an upright-merged crown slab). Use the solver's exact
        // OBB-vs-AABB test per box.
        if (qMax.x <= bMin.x || qMin.x >= bMax.x ||
            qMax.y <= bMin.y || qMin.y >= bMax.y ||
            qMax.z <= bMin.z || qMin.z >= bMax.z)
            continue;
        const glm::mat3 rot = glm::mat3_cast(body->orientation);
        const glm::mat3 absRot(glm::abs(rot[0]), glm::abs(rot[1]), glm::abs(rot[2]));
        const OccupiedBox query{center, halfExtents};
        for (size_t bi = 0; bi < body->getLocalBoxes().size(); ++bi) {
            const auto& lb = body->getLocalBoxes()[bi];
            const glm::vec3 c  = body->position + rot * lb.offset;
            const glm::vec3 he = absRot * lb.halfExtents;
            // cheap conservative pre-reject, then the exact oriented test
            if (qMax.x <= c.x - he.x || qMin.x >= c.x + he.x ||
                qMax.y <= c.y - he.y || qMin.y >= c.y + he.y ||
                qMax.z <= c.z - he.z || qMin.z >= c.z + he.z)
                continue;
            scratch.clear();
            if (VoxelContactSolver::generateOBBvsAABB(body.get(), bi, query, scratch) > 0)
                return true;
        }
    }
    return false;
}

bool VoxelDynamicsWorld::overlapsCharacterBlockingObstacle(
    const glm::vec3& center, const glm::vec3& halfExtents) const {
    const glm::vec3 qMin = center - halfExtents;
    const glm::vec3 qMax = center + halfExtents;
    for (const auto& [owner, obstacles] : m_obstaclesByOwner) {
        (void)owner;
        for (const auto& obstacle : obstacles) {
            if (!obstacle.blocksCharacters) continue;
            const glm::vec3 oMin = obstacle.center - obstacle.halfExtents;
            const glm::vec3 oMax = obstacle.center + obstacle.halfExtents;
            if (qMax.x > oMin.x && qMin.x < oMax.x &&
                qMax.y > oMin.y && qMin.y < oMax.y &&
                qMax.z > oMin.z && qMin.z < oMax.z)
                return true;
        }
    }
    return false;
}

void VoxelDynamicsWorld::setKinematicObstacles(const void* owner, std::vector<KinematicObstacle> obstacles) {
    if (obstacles.empty()) m_obstaclesByOwner.erase(owner);
    else                   m_obstaclesByOwner[owner] = std::move(obstacles);
}

void VoxelDynamicsWorld::removeKinematicObstacles(const void* owner) {
    m_obstaclesByOwner.erase(owner);
}

void VoxelDynamicsWorld::cleanupDead() {
    // Sequential: expiry marking is trivial, and a death must wake whatever slept
    // resting on the dead body (or it would float on the memory of its support).
    std::vector<uint32_t> newlyDead;
    for (auto& body : m_bodies) {
        body->lifetime -= 1.0f / 60.0f;
        if (!body->isDead && (body->lifetime <= 0.0f || body->position.y < m_fallThreshold)) {
            body->isDead = true;
            newlyDead.push_back(body->id);
        }
    }
    for (uint32_t id : newlyDead)
        wakeSleepersTouching(id);
}

} // namespace Physics
} // namespace Phyxel
