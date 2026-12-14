#include <gtest/gtest.h>

#include <algorithm>
#include <memory>

#include "core/voxfound/VoxFoundWorld.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {

void addLogBody(VoxFoundWorld& world, bool asleep) {
    auto& lab = world.voxFoundBodiesLab;
    lab.worldMode = true;
    lab.useGpu = false;
    lab.world.resize({1, 1, 1});
    lab.mats.resize(2);
    lab.mats[1].name = "Log";
    lab.sim = std::make_unique<BodySimRef>(lab.world, lab.mats);

    Body body;
    body.grid.voxelM = 0.125f;
    body.grid.resize({8, 8, 8});
    std::fill(body.grid.mat.begin(), body.grid.mat.end(), uint8_t{1});
    body.voxels = 512;
    body.mass = 1.0;
    body.com = {4.0, 4.0, 4.0};
    body.inertia = glm::dmat3(1.0);
    const size_t index = lab.sim->add(body);
    lab.sim->bodies()[index].asleep = asleep;
}

}  // namespace

TEST(VoxFoundGatherTest, SleepingBodyConvertsConservedVolumeToInventoryAndIsRemoved) {
    VoxFoundWorld world;
    addLogBody(world, true);

    const auto gathered = world.voxFoundGatherBodies({0.5f, 0.5f, 0.5f}, 2.5f, 1);

    EXPECT_TRUE(gathered.error.empty());
    EXPECT_EQ(gathered.bodies, 1);
    EXPECT_EQ(gathered.voxels, 512u);
    ASSERT_EQ(gathered.items.count("Log"), 1u);
    EXPECT_EQ(gathered.items.at("Log"), 1);
    EXPECT_TRUE(gathered.carried.empty());
    EXPECT_TRUE(world.voxFoundBodiesLab.sim->bodies().empty());
}

TEST(VoxFoundGatherTest, AwakeBodyCannotBeGatheredMidTopple) {
    VoxFoundWorld world;
    addLogBody(world, false);

    const auto gathered = world.voxFoundGatherBodies({0.5f, 0.5f, 0.5f}, 2.5f, 1);

    EXPECT_EQ(gathered.bodies, 0);
    EXPECT_TRUE(gathered.items.empty());
    ASSERT_EQ(world.voxFoundBodiesLab.sim->bodies().size(), 1u);
    EXPECT_FALSE(world.voxFoundBodiesLab.sim->bodies().front().asleep);
}
