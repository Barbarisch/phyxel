// docs/archive/VoxFoundMerge.md step 4, miss 4: the water feels EVERY blast (WaterCore E1, DamageSystem::setBlastListener),
// whichever world breaks. Red on the merge rehearsal: the switched world's destruction override (F7.5) returned first,
// so on the switched world the listener never ran and a blast beside a pond moved no water.
#include <gtest/gtest.h>
#include "core/ChunkManager.h"
#include "core/DamageSystem.h"

using namespace Phyxel;

namespace {
struct Restore {   // global hooks: leave them as found
    ~Restore() {
        DamageSystem::setBlastListener(nullptr);
        DamageSystem::setDestructionOverride(nullptr);
    }
};
}  // namespace

TEST(DamageBlastListener, FiresWhenTheSwitchedWorldBreaks) {
    Restore restore;
    ChunkManager cm;
    int overrideCalls = 0, listenerCalls = 0;
    glm::vec3 seenCentre(0.0f);
    float seenRadius = 0.0f, seenEnergy = 0.0f;
    DamageSystem::setDestructionOverride([&](const glm::vec3&, float, float, const glm::vec3&, DamageResult& r) {
        ++overrideCalls;
        r.voxelsBroken = 7;
        return true;   // the switched world broke; today's carving does not run
    });
    DamageSystem::setBlastListener([&](const glm::vec3& c, float radius, float energy) {
        ++listenerCalls;
        seenCentre = c;
        seenRadius = radius;
        seenEnergy = energy;
    });
    DamageSystem dmg(&cm, nullptr);
    const DamageResult res = dmg.applyDamage(glm::vec3(106.0f, 17.0f, 13.5f), 4.0f, 62.0f);
    EXPECT_EQ(overrideCalls, 1);
    EXPECT_EQ(res.voxelsBroken, 7);
    ASSERT_EQ(listenerCalls, 1);
    EXPECT_EQ(seenCentre, glm::vec3(106.0f, 17.0f, 13.5f));
    EXPECT_FLOAT_EQ(seenRadius, 4.0f);
    EXPECT_FLOAT_EQ(seenEnergy, 62.0f);
}

TEST(DamageBlastListener, PushOffKeepsTheWaterOut) {   // the test control (push:false) stays a control
    Restore restore;
    ChunkManager cm;
    int listenerCalls = 0;
    DamageSystem::setDestructionOverride([](const glm::vec3&, float, float, const glm::vec3&, DamageResult&) { return true; });
    DamageSystem::setBlastListener([&](const glm::vec3&, float, float) { ++listenerCalls; });
    DamageSystem dmg(&cm, nullptr);
    dmg.setPushExisting(false);
    dmg.applyDamage(glm::vec3(0.0f), 4.0f, 62.0f);
    EXPECT_EQ(listenerCalls, 0);
}
