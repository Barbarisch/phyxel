#include <gtest/gtest.h>

#include "physics/VoxelDynamicsWorld.h"

#include <glm/glm.hpp>

#include <cmath>
#include <cstdio>

// L1/L2 validation for buoyancy + water drag on the CPU rigid-body world (small-scale water
// plan Phase 4.2). The water arrives through the injected submerged-fraction query, so these
// tests drive the physics in isolation with a synthetic flat water level — no WaterManager.

namespace Phyxel {
namespace Physics {
namespace {

// Flat-water AABB submersion: fraction of [mn.y, mx.y] below `level`.
std::function<float(const glm::vec3&, const glm::vec3&)> flatWater(float level) {
    return [level](const glm::vec3& mn, const glm::vec3& mx) {
        const float h = std::max(mx.y - mn.y, 1e-4f);
        return glm::clamp((level - mn.y) / h, 0.0f, 1.0f);
    };
}

VoxelRigidBody* unitBody(VoxelDynamicsWorld& w, const glm::vec3& pos, float buoyancy) {
    VoxelRigidBody* b = w.createVoxelBody(pos, glm::vec3(0.5f), 1.0f);
    b->buoyancy = buoyancy;
    return b;
}

TEST(WaterBuoyancy, DenseBodySinksThroughWater) {
    VoxelDynamicsWorld w;
    w.setThreadCount(1);
    w.setFallThreshold(-1000.0f);
    w.setWaterQuery(flatWater(50.0f));
    VoxelRigidBody* b = unitBody(w, glm::vec3(0.0f, 40.0f, 0.0f), 0.4f); // denser than water
    for (int i = 0; i < 120; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    EXPECT_LT(b->position.y, 39.0f) << "a dense body must keep sinking";
    EXPECT_LT(b->linearVelocity.y, 0.0f);
}

// P-T1 (WaterCore.md 24.9) - small stones sink slower than big ones. A granite cube (b = 0.385) released deep in still
// water reaches its form-drag terminal speed, v^2 = 2 g (1 - b) s / (Cd b), Cd 1.05: side 1/3 m 3.15 m/s, 1/9 m 1.82,
// 1/27 m (4 cm) 1.05 - within 15 % after 4 s. RED before 24.9: one linear drag for every size, 2.6 m/s for all three.
TEST(WaterBuoyancy, SmallStonesSinkSlowerThanBigOnes) {
    for (float side : {1.0f / 3.0f, 1.0f / 9.0f, 1.0f / 27.0f}) {
        VoxelDynamicsWorld w;
        w.setThreadCount(1);
        w.setFallThreshold(-1000.0f);
        w.setWaterQuery(flatWater(100.0f));
        VoxelRigidBody* b = w.createVoxelBody(glm::vec3(0.0f, 90.0f, 0.0f), glm::vec3(0.5f * side), 2600.0f * side * side * side);
        b->buoyancy = 0.385f;
        for (int i = 0; i < 240; ++i) w.stepSimulation(1.0f / 60.0f, 1);
        const float expected = std::sqrt(2.0f * 9.81f * (1.0f - 0.385f) * side / (1.05f * 0.385f));
        std::printf("  stone cube %.3f m: sinking at %.2f m/s after 4 s (form-drag terminal %.2f)\n", side, -b->linearVelocity.y, expected);
        EXPECT_NEAR(-b->linearVelocity.y, expected, 0.15f * expected) << "side " << side;
    }
}

// RiverCarve's sign-off drop: a 1/3 m Wood cube (buoyancy 1.429) is released with
// its centre 1.5 m above a still 90 m lake. It must lose its entry speed near the
// surface. In the rejected live trace it reached 86.2 m, struck the bed, and was
// later launched sideways by pressure, creating detached disturbances far from the
// drop. This isolated law uses the same size, material ratio, height and 60 Hz tick.
TEST(WaterBuoyancy, DroppedWoodDoesNotDiveSeveralMetresBeforeFloating) {
    VoxelDynamicsWorld w;
    w.setThreadCount(1);
    w.setFallThreshold(-1000.0f);
    constexpr float level = 50.0f;
    constexpr float side = 1.0f / 3.0f;
    w.setWaterQuery(flatWater(level));
    VoxelRigidBody* b = w.createVoxelBody(glm::vec3(0.0f, level + 1.5f, 0.0f), glm::vec3(0.5f * side),
                                          700.0f * side * side * side);
    b->buoyancy = 1.429f;
    float minY = b->position.y;
    for (int i = 0; i < 5 * 60; ++i) {
        w.stepSimulation(1.0f / 60.0f, 1);
        minY = std::min(minY, b->position.y);
    }
    std::printf("  1/3 m wood drop: minimum centre %.3f m (%.3f m below surface), final %.3f m at %.3f m/s\n",
                minY, level - minY, b->position.y, b->linearVelocity.y);
    EXPECT_GE(minY, level - 1.0f)
        << "the wood block traversed deep lake water before buoyancy recovered it";
    EXPECT_NEAR(b->position.y, level, 0.25f);
}

TEST(WaterBuoyancy, BuoyantBodyRisesBreaksSurfaceAndComesToRest) {
    VoxelDynamicsWorld w;
    w.setThreadCount(1);
    w.setFallThreshold(-1000.0f);
    const float LEVEL = 50.0f;
    w.setWaterQuery(flatWater(LEVEL));
    VoxelRigidBody* b = unitBody(w, glm::vec3(0.0f, 44.0f, 0.0f), 2.0f); // floats, eq. ~50% under
    // Rise phase: it must climb toward the surface.
    for (int i = 0; i < 180; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    EXPECT_GT(b->position.y, 47.0f) << "floater failed to rise from depth";
    // Settle phase: drag must kill the bob — the body ends still at its equilibrium line
    // (submerged fraction ≈ 1/buoyancy = 0.5 → centre at the water level for a unit cube).
    for (int i = 0; i < 600; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    EXPECT_NEAR(b->position.y, LEVEL, 0.25f)
        << "floater should ride with ~half its height submerged";
    EXPECT_LT(std::abs(b->linearVelocity.y), 0.05f) << "bobbing never decayed to rest";
}

// ─── Current forces (tangible-water Phase E) ─────────────────────────────────────────────────────
// Written RED: setWaterFlowQuery doesn't exist yet. Moving water carries what floats in it — a
// submerged body must drift with the current and converge to a bounded terminal speed ≈ the
// current's own, and a null flow query must change nothing.

TEST(WaterBuoyancy, FloaterDriftsWithTheCurrentToBoundedTerminalSpeed) {
    VoxelDynamicsWorld w;
    w.setThreadCount(1);
    w.setFallThreshold(-1000.0f);
    w.setWaterQuery(flatWater(50.0f));
    w.setWaterFlowQuery([](const glm::vec3&) { return glm::vec3(1.6f, 0.0f, 0.0f); });
    VoxelRigidBody* b = unitBody(w, glm::vec3(0.0f, 49.5f, 0.0f), 2.0f);  // floating at the line
    const float x0 = b->position.x;
    for (int i = 0; i < 240; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    EXPECT_GT(b->position.x, x0 + 2.0f) << "floater did not drift with the current";
    EXPECT_GT(b->linearVelocity.x, 0.8f) << "drift never approached the current's speed";
    EXPECT_LT(b->linearVelocity.x, 2.0f) << "drift overshot the current — coupling is a thruster";
    EXPECT_NEAR(b->linearVelocity.z, 0.0f, 0.05f) << "current is +x only";
}

// WaterCore.md 25.28 (K-T2's finding): a float carried by a current drifts AT the current. The waterline drag acted on the
// ground velocity and held a float at 3 / (3 + 2.3) ~ 0.57 of the current (measured live: 0.24 of 0.50 m/s). Prediction:
// within 10 % of a 0.5 m/s current after 20 s. RED with the old law (~0.57).
TEST(WaterBuoyancy, FloatDriftsAtTheCurrentsSpeed) {
    VoxelDynamicsWorld w;
    w.setThreadCount(1);
    w.setFallThreshold(-1000.0f);
    w.setWaterQuery(flatWater(50.0f));
    w.setWaterFlowQuery([](const glm::vec3&) { return glm::vec3(0.5f, 0.0f, 0.0f); });
    VoxelRigidBody* b = unitBody(w, glm::vec3(0.0f, 49.5f, 0.0f), 2.0f);
    for (int i = 0; i < 1200; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    std::printf("  drift %.3f m/s in a 0.500 m/s current\n", b->linearVelocity.x);
    EXPECT_NEAR(b->linearVelocity.x, 0.5f, 0.05f);
}

// WaterCore.md 26.25: the material damping (air resistance) acts on the velocity RELATIVE TO THE WATER in water. Against the
// ground it held a float below the current (0.490 of 0.500 here), and on pond water - where the debris hands its velocity change
// back to the water - that brake became a momentum sink that slowed the water round every float (live: 0.47 of the current).
// Prediction: within 0.002 m/s of a 0.5 m/s current after 40 s. RED with the ground-relative damping (~0.490).
TEST(WaterBuoyancy, FloatDriftsExactlyAtTheCurrent) {
    VoxelDynamicsWorld w;
    w.setThreadCount(1);
    w.setFallThreshold(-1000.0f);
    w.setWaterQuery(flatWater(50.0f));
    w.setWaterFlowQuery([](const glm::vec3&) { return glm::vec3(0.5f, 0.0f, 0.0f); });
    VoxelRigidBody* b = unitBody(w, glm::vec3(0.0f, 49.5f, 0.0f), 2.0f);
    for (int i = 0; i < 2400; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    std::printf("  drift %.4f m/s in a 0.5000 m/s current\n", b->linearVelocity.x);
    EXPECT_NEAR(b->linearVelocity.x, 0.5f, 0.002f) << "the float is braked below the current it rides";
}

TEST(WaterBuoyancy, NullFlowQueryChangesNothing) {
    VoxelDynamicsWorld a, b;
    for (VoxelDynamicsWorld* w : {&a, &b}) {
        w->setThreadCount(1);
        w->setFallThreshold(-1000.0f);
        w->setWaterQuery(flatWater(50.0f));
    }
    b.setWaterFlowQuery([](const glm::vec3&) { return glm::vec3(0.0f); });  // bound but still
    VoxelRigidBody* ba = unitBody(a, glm::vec3(0.0f, 44.0f, 0.0f), 2.0f);
    VoxelRigidBody* bb = unitBody(b, glm::vec3(0.0f, 44.0f, 0.0f), 2.0f);
    for (int i = 0; i < 240; ++i) {
        a.stepSimulation(1.0f / 60.0f, 1);
        b.stepSimulation(1.0f / 60.0f, 1);
    }
    EXPECT_FLOAT_EQ(ba->position.x, bb->position.x);
    EXPECT_FLOAT_EQ(ba->position.y, bb->position.y);
    EXPECT_FLOAT_EQ(ba->position.z, bb->position.z);
}

TEST(WaterBuoyancy, DryBehaviorIsBitIdenticalWithAndWithoutQuery) {
    // The null-query world and a query-that-says-dry world must produce IDENTICAL motion —
    // the coupling may cost nothing and change nothing on dry land.
    VoxelDynamicsWorld a, b;
    a.setThreadCount(1); b.setThreadCount(1);
    a.setFallThreshold(-1000.0f); b.setFallThreshold(-1000.0f);
    b.setWaterQuery([](const glm::vec3&, const glm::vec3&) { return 0.0f; });
    VoxelRigidBody* ba = unitBody(a, glm::vec3(0.0f, 40.0f, 0.0f), 1.6f);
    VoxelRigidBody* bb = unitBody(b, glm::vec3(0.0f, 40.0f, 0.0f), 1.6f);
    ba->linearVelocity = bb->linearVelocity = glm::vec3(1.0f, 2.0f, -0.5f);
    for (int i = 0; i < 240; ++i) {
        a.stepSimulation(1.0f / 60.0f, 1);
        b.stepSimulation(1.0f / 60.0f, 1);
        ASSERT_EQ(ba->position.x, bb->position.x) << "dry trajectories diverged at step " << i;
        ASSERT_EQ(ba->position.y, bb->position.y) << "dry trajectories diverged at step " << i;
        ASSERT_EQ(ba->position.z, bb->position.z) << "dry trajectories diverged at step " << i;
    }
}

TEST(WaterBuoyancy, WetBodyNeverSleepsAndSleptBodyWakesInRisingWater) {
    // Zero gravity isolates the sleep machinery from free-fall (nothing else keeps a test body
    // "slow" long enough to sleep in open space).
    VoxelDynamicsWorld w;
    w.setThreadCount(1);
    w.setGravity(glm::vec3(0.0f));
    w.setFallThreshold(-1000.0f);
    float level = -100.0f;   // dry world to start
    w.setWaterQuery([&level](const glm::vec3& mn, const glm::vec3& mx) {
        const float h = std::max(mx.y - mn.y, 1e-4f);
        return glm::clamp((level - mn.y) / h, 0.0f, 1.0f);
    });
    VoxelRigidBody* b = unitBody(w, glm::vec3(0.0f, 40.0f, 0.0f), 2.0f);

    // Dry + still → sleeps within the sleep window.
    for (int i = 0; i < 120; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    ASSERT_TRUE(b->isAsleep) << "precondition: a still dry body must sleep";

    // Water rises past the body: the staggered ~1 Hz re-check must wake it.
    level = 45.0f;
    int steps = 0;
    while (b->isAsleep && steps++ < 180) w.stepSimulation(1.0f / 60.0f, 1);
    EXPECT_FALSE(b->isAsleep) << "rising water never woke the slept body";

    // And while wet it must NOT go back to sleep, however still it is.
    for (int i = 0; i < 300; ++i) w.stepSimulation(1.0f / 60.0f, 1);
    EXPECT_FALSE(b->isAsleep) << "a wet body slept — it would hover if the water drained";
}

}  // namespace
}  // namespace Physics
}  // namespace Phyxel
