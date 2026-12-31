#include <gtest/gtest.h>

#include "physics/VoxelDynamicsWorld.h"
#include "physics/VoxelRigidBody.h"
#include "physics/VoxelOccupancyGrid.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <vector>
#include <glm/glm.hpp>

using namespace Phyxel::Physics;

TEST(RagdollConstraint, KeepsCapturedAnchorsTogether) {
    VoxelDynamicsWorld world;
    world.setGravity(glm::vec3(0.0f));
    auto* parent = world.createVoxelBody(glm::vec3(0.0f), glm::vec3(0.2f), 2.0f);
    auto* child = world.createVoxelBody(glm::vec3(0.0f, -1.0f, 0.0f), glm::vec3(0.2f), 1.0f);
    ASSERT_NE(parent, nullptr);
    ASSERT_NE(child, nullptr);
    parent->lifetime = child->lifetime = FLT_MAX;

    const uint32_t id = world.createBallSocket(parent, child,
        glm::vec3(0.0f, -0.5f, 0.0f), glm::vec3(0.0f, 0.5f, 0.0f), 0.75f);
    ASSERT_NE(id, 0u);
    EXPECT_EQ(world.constraintCount(), 1u);

    child->linearVelocity = glm::vec3(5.0f, 0.0f, 0.0f);
    for (int i = 0; i < 120; ++i)
        world.stepSimulation(1.0f / 60.0f, 1, 1.0f / 60.0f);

    const glm::vec3 parentAnchor = parent->position + parent->orientation * glm::vec3(0.0f, -0.5f, 0.0f);
    const glm::vec3 childAnchor = child->position + child->orientation * glm::vec3(0.0f, 0.5f, 0.0f);
    EXPECT_LT(glm::length(parentAnchor - childAnchor), 0.08f);
}

TEST(RagdollConstraint, BodyRemovalAlsoRemovesItsConstraints) {
    VoxelDynamicsWorld world;
    auto* a = world.createVoxelBody(glm::vec3(0.0f), glm::vec3(0.2f), 1.0f);
    auto* b = world.createVoxelBody(glm::vec3(0.0f, 1.0f, 0.0f), glm::vec3(0.2f), 1.0f);
    ASSERT_NE(world.createBallSocket(a, b, glm::vec3(0.0f), glm::vec3(0.0f)), 0u);
    ASSERT_EQ(world.constraintCount(), 1u);
    world.removeBody(a);
    EXPECT_EQ(world.constraintCount(), 0u);
}

// Bodies in one nonzero collision group never collide (a ragdoll's limbs overlap at the joints); a control pair
// with different groups is pushed apart from the same overlap.
TEST(RagdollConstraint, ACollisionGroupKeepsOverlappingLimbsFromPushingApart) {
    auto separation = [](uint32_t groupA, uint32_t groupB, bool ignorePair) {
        VoxelDynamicsWorld world;
        world.setGravity(glm::vec3(0.0f));
        auto* a = world.createVoxelBody(glm::vec3(0.0f), glm::vec3(0.2f), 1.0f);
        auto* b = world.createVoxelBody(glm::vec3(0.1f, 0.0f, 0.0f), glm::vec3(0.2f), 1.0f);
        a->lifetime = b->lifetime = FLT_MAX;
        a->collisionGroup = groupA;
        b->collisionGroup = groupB;
        if (ignorePair) world.ignoreCollision(a, b);
        for (int i = 0; i < 60; ++i) world.stepSimulation(1.0f / 60.0f, 1, 1.0f / 60.0f);
        return glm::length(b->position - a->position);
    };
    EXPECT_NEAR(separation(7, 7, true), 0.1f, 1e-3f) << "an ignored pair in one group stays overlapped";
    EXPECT_GT(separation(7, 7, false), 0.15f) << "the rest of the group still collides (no limbs through the body)";
    EXPECT_GT(separation(7, 8, true), 0.15f) << "different groups always collide";
}

// A chain of small bodies jointed FAR from their centres (long levers, small inertia), kicked hard: every joint
// must hold and no body may run away. The first solver used a linear-only effective mass and blew an imported
// humanoid's ragdoll apart within 0.1 s (head at ~2e7 m/s, 2026-12-30).
TEST(RagdollConstraint, ALongLeverChainStaysTogetherWhenKicked) {
    VoxelDynamicsWorld world;
    world.setGravity(glm::vec3(0.0f));   // no ground here: with gravity the chain falls below the world floor
    std::vector<VoxelRigidBody*> links;
    for (int i = 0; i < 5; ++i) {
        auto* b = world.createVoxelBody(glm::vec3(0.0f, -0.4f * i, 0.0f), glm::vec3(0.06f), 0.3f);
        ASSERT_NE(b, nullptr);
        b->lifetime = FLT_MAX;
        b->collisionGroup = 99;
        links.push_back(b);
    }
    for (int i = 0; i + 1 < 5; ++i)
        ASSERT_NE(world.createBallSocket(links[i], links[i + 1], glm::vec3(0.0f, -0.2f, 0.0f),
                                         glm::vec3(0.0f, 0.2f, 0.0f), 0.6f), 0u);
    links[4]->linearVelocity = glm::vec3(12.0f, 3.0f, -7.0f);
    links[2]->angularVelocity = glm::vec3(30.0f, -20.0f, 10.0f);
    float worstSpeed = 0.0f, worstGap = 0.0f;
    for (int step = 0; step < 240; ++step) {
        world.stepSimulation(1.0f / 60.0f, 1, 1.0f / 60.0f);
        for (auto* b : links) worstSpeed = std::max(worstSpeed, glm::length(b->linearVelocity));
        if (step > 30)
            for (int i = 0; i + 1 < 5; ++i) {
                const glm::vec3 pa = links[i]->position + links[i]->orientation * glm::vec3(0.0f, -0.2f, 0.0f);
                const glm::vec3 pb = links[i + 1]->position + links[i + 1]->orientation * glm::vec3(0.0f, 0.2f, 0.0f);
                worstGap = std::max(worstGap, glm::length(pa - pb));
            }
    }
    EXPECT_LT(worstSpeed, 40.0f) << "no body runs away";
    EXPECT_LT(worstGap, 0.05f) << "every joint holds";
}

// A light body made of many small boxes (a ragdoll limb at 1/8 m) resting on the terrain grid stays at rest: a
// stability guard. It does NOT reproduce the 2026-12-30 warm-start bug (it passes without that fix too); that fix
// is pinned by the live ragdoll run, where a limb went NaN within 0.3 s before it and the body settles after it.
TEST(RagdollConstraint, AManyBoxBodyRestsWithoutGainingEnergy) {
    VoxelDynamicsWorld world;
    world.setThreadCount(1);
    world.setFallThreshold(-1000.0f);
    world.setGravity(glm::vec3(0.0f, -9.81f, 0.0f));
    VoxelOccupancyGrid floor;
    floor.setChunkOrigin(glm::ivec3(0));
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z) floor.setCube(glm::ivec3(x, 0, z), true);   // top at y = 1
    world.registerGrid(&floor);

    std::vector<LocalBox> limb;
    for (int x = 0; x < 6; ++x)
        for (int z = 0; z < 3; ++z)
            limb.push_back({glm::vec3(0.03f * x, 0.0f, 0.03f * z), glm::vec3(0.015f), 0.05f});
    auto* body = world.createBody(limb, glm::vec3(16.0f, 1.016f, 16.0f), glm::quat(1, 0, 0, 0), 0.05f, 0.75f, 0.1f, 0.2f);
    ASSERT_NE(body, nullptr);
    body->lifetime = FLT_MAX;
    float worstLin = 0.0f, worstAng = 0.0f;
    for (int step = 0; step < 300; ++step) {
        world.stepSimulation(1.0f / 60.0f, 4, 1.0f / 240.0f);
        ASSERT_TRUE(std::isfinite(body->position.y + body->linearVelocity.y + body->angularVelocity.x));
        if (step > 30) {
            worstLin = std::max(worstLin, glm::length(body->linearVelocity));
            worstAng = std::max(worstAng, glm::length(body->angularVelocity));
        }
    }
    EXPECT_LT(worstLin, 0.5f) << "a resting body must not be pumped";
    EXPECT_LT(worstAng, 5.0f);
    EXPECT_NEAR(body->position.y, 1.015f, 0.05f) << "it rests on the floor";
}
