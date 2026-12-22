// Head-only look (feedback 2026-12-18, EndarSpire2): an NPC turns its head toward a direction or point while the
// body keeps playing its own clip. Two identical characters are stepped in lockstep -- one looks, one does not -- so
// the clip's own head motion cancels and only the look remains.
#include <gtest/gtest.h>
#include "scene/AnimatedVoxelCharacter.h"
#include "core/ChunkManager.h"
#include "physics/PhysicsWorld.h"
#include "physics/VoxelOccupancyGrid.h"
#include "physics/VoxelDynamicsWorld.h"
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <memory>
#include <vector>

using namespace Phyxel;
using namespace Phyxel::Core;
using namespace Phyxel::Scene;

namespace {
constexpr const char* kHumanoid = "resources/animated_characters/humanoid.anim";
constexpr float kDt = 1.0f / 60.0f;

struct LookRig {
    std::unique_ptr<Phyxel::Physics::PhysicsWorld> physics;
    ChunkManager cm;
    std::unique_ptr<Phyxel::Physics::VoxelOccupancyGrid> grid;
    std::unique_ptr<AnimatedVoxelCharacter> looker, control;
    std::string head;

    LookRig() {
        physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
        physics->initialize();
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        grid = std::make_unique<Phyxel::Physics::VoxelOccupancyGrid>();
        grid->setChunkOrigin(glm::ivec3(0, 0, 0));
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z) grid->setCube(glm::ivec3(x, 15, z), true);
        physics->getVoxelWorld()->registerGrid(grid.get());
        looker = make({10.0f, 16.05f, 16.0f});
        control = make({22.0f, 16.05f, 16.0f});
        const int h = looker->headBoneId();
        if (h >= 0) head = looker->getSkeleton().bones[h].name;
    }
    std::unique_ptr<AnimatedVoxelCharacter> make(glm::vec3 pos) {
        auto ch = std::make_unique<AnimatedVoxelCharacter>(physics.get(), pos);
        EXPECT_TRUE(ch->loadModel(kHumanoid));
        ch->setChunkManager(&cm);
        ch->setPhaseJitterSeed(0.0f);
        return ch;
    }
    void run(float seconds) {
        for (int i = 0; i < int(seconds / kDt + 0.5f); ++i) {

            looker->update(kDt);
            control->update(kDt);
        }
    }
    static glm::quat rotOf(AnimatedVoxelCharacter& ch, const std::string& bone) {
        glm::vec3 p; glm::quat q(1, 0, 0, 0);
        EXPECT_TRUE(ch.getBoneWorldTransform(bone, p, q)) << bone;
        return q;
    }
    // The looker's head rotation relative to the control's, as (yaw right, pitch up) degrees of the face (+Z).
    glm::vec2 lookDelta() {
        const glm::quat rel = rotOf(*looker, head) * glm::inverse(rotOf(*control, head));
        const glm::quat base = rotOf(*control, head);
        const glm::vec3 f0 = base * glm::vec3(0, 0, 1);
        const glm::vec3 f1 = rel * f0;
        // body faces +Z (yaw 0): the right hand is -X
        const float yaw = glm::degrees(std::atan2(-f1.x, f1.z) - std::atan2(-f0.x, f0.z));
        const float pitch = glm::degrees(std::asin(glm::clamp(f1.y, -1.0f, 1.0f)) - std::asin(glm::clamp(f0.y, -1.0f, 1.0f)));
        return {yaw, pitch};
    }
    float bodyTwistDeg(const std::string& bone) {
        const float d = std::fabs(glm::dot(rotOf(*looker, bone), rotOf(*control, bone)));
        return glm::degrees(2.0f * std::acos(glm::clamp(d, 0.0f, 1.0f)));
    }
};
} // namespace

TEST(HeadLookTest, TurnsOnlyTheHeadEasedClampedAndTimed) {
    LookRig rig;
    ASSERT_FALSE(rig.head.empty()) << "the humanoid plan declares a head bone";
    rig.run(0.5f);
    EXPECT_NEAR(rig.lookDelta().x, 0.0f, 0.5f) << "lockstep twins start identical";

    rig.looker->setHeadLook(60.0f, 0.0f);
    rig.run(0.1f);
    EXPECT_GT(rig.looker->headLookApplied().x, 5.0f);
    EXPECT_LT(rig.looker->headLookApplied().x, 40.0f) << "eased, never a snap";
    rig.run(1.0f);
    EXPECT_FLOAT_EQ(rig.looker->headLookApplied().x, 60.0f);
    const glm::vec2 d = rig.lookDelta();
    EXPECT_NEAR(d.x, 60.0f, 8.0f) << "the face turned ~60 deg to the character's right";
    EXPECT_NEAR(d.y, 0.0f, 8.0f);

    // The body did not turn: hips identical to the control, the character's facing unchanged.
    const int hips = rig.looker->bodyPlanResolved().rootBoneId;
    ASSERT_GE(hips, 0);
    EXPECT_LT(rig.bodyTwistDeg(rig.looker->getSkeleton().bones[hips].name), 0.5f);
    EXPECT_FLOAT_EQ(rig.looker->getYaw(), rig.control->getYaw());

    rig.looker->setHeadLook(0.0f, 30.0f);
    rig.run(1.0f);
    EXPECT_NEAR(rig.lookDelta().y, 30.0f, 8.0f) << "positive pitch looks up";
    EXPECT_NEAR(rig.lookDelta().x, 0.0f, 8.0f);

    rig.looker->setHeadLook(170.0f, -90.0f);
    rig.run(2.0f);
    EXPECT_FLOAT_EQ(rig.looker->headLookApplied().x, AnimatedVoxelCharacter::kHeadLookMaxYawDeg);
    EXPECT_FLOAT_EQ(rig.looker->headLookApplied().y, -AnimatedVoxelCharacter::kHeadLookMaxPitchDeg);

    rig.looker->setHeadLook(-60.0f, 0.0f, /*hold*/ 0.5f);
    rig.run(0.4f);
    EXPECT_LT(rig.looker->headLookApplied().x, -20.0f);
    rig.run(2.0f);
    EXPECT_EQ(rig.looker->headLookApplied(), glm::vec2(0.0f)) << "a timed look returns to the clip's pose";
    EXPECT_FALSE(rig.looker->headLookActive());
    EXPECT_NEAR(rig.lookDelta().x, 0.0f, 0.5f);
}

TEST(HeadLookTest, LookAtAPointAimsFromTheHead) {
    LookRig rig;
    ASSERT_FALSE(rig.head.empty());
    rig.run(0.5f);
    glm::vec3 headPos; glm::quat q;
    ASSERT_TRUE(rig.looker->getBoneWorldTransform(rig.head, headPos, q));
    // 45 deg to the right (facing +Z, right = -X) at head height
    rig.looker->setHeadLookAt(headPos + glm::vec3(-3.0f, 0.0f, 3.0f));
    rig.run(1.0f);
    EXPECT_NEAR(rig.looker->headLookApplied().x, 45.0f, 3.0f);
    EXPECT_NEAR(rig.looker->headLookApplied().y, 0.0f, 3.0f);
    // straight behind is out of a neck's reach: clamped, not wrapped
    rig.looker->setHeadLookAt(headPos + glm::vec3(-0.5f, 0.0f, -4.0f));
    rig.run(2.0f);
    EXPECT_FLOAT_EQ(rig.looker->headLookApplied().x, AnimatedVoxelCharacter::kHeadLookMaxYawDeg);
    rig.looker->clearHeadLook();
    rig.run(1.5f);
    EXPECT_EQ(rig.looker->headLookApplied(), glm::vec2(0.0f));
}
