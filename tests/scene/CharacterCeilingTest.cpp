#include <gtest/gtest.h>

#include <algorithm>
#include <memory>
#include <vector>
#include <glm/glm.hpp>

#include "core/ChunkManager.h"
#include "physics/PhysicsWorld.h"
#include "physics/VoxelDynamicsWorld.h"
#include "physics/VoxelOccupancyGrid.h"
#include "scene/AnimatedVoxelCharacter.h"

using Phyxel::ChunkManager;
using Phyxel::Scene::AnimatedVoxelCharacter;

// ============================================================================
// CEILING (EndarSpire2 2027-01-01). A jump (7 m/s, ~2.5 m) in a corridor with 2.5 m of headroom carried the player
// through its thin ceiling and onto the roof: upward motion had no ceiling test at all. A rise now stops at solid
// over the head, tested over the whole band the head swept in the frame (no tunnelling at long frames).
// ============================================================================

namespace {

struct CeilingWorld {
    std::unique_ptr<Phyxel::Physics::PhysicsWorld> physics;
    ChunkManager cm;
    std::vector<std::unique_ptr<Phyxel::Physics::VoxelOccupancyGrid>> grids;

    // Floor cubes at y=15 (stand at y=16). With `ceiling`, a 1/3 m slab at the bottom of cube y=19 (3 m clear).
    explicit CeilingWorld(bool ceiling) {
        physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
        physics->initialize();
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        auto g = std::make_unique<Phyxel::Physics::VoxelOccupancyGrid>();
        g->setChunkOrigin(glm::ivec3(0, 0, 0));
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z) {
                g->setCube(glm::ivec3(x, 15, z), true);
                if (!ceiling) continue;
                const glm::ivec3 cube(x, 19, z);
                g->setCube(cube, true);
                g->markSubdivided(cube, true);
                for (int sx = 0; sx < 3; ++sx)
                    for (int sz = 0; sz < 3; ++sz) g->setSubcube(cube, glm::ivec3(sx, 0, sz), true);
            }
        physics->getVoxelWorld()->registerGrid(g.get());
        grids.push_back(std::move(g));
    }

    std::unique_ptr<AnimatedVoxelCharacter> makeCharacter() {
        auto ch = std::make_unique<AnimatedVoxelCharacter>(physics.get(), glm::vec3(16.5f, 16.0f, 16.5f));
        EXPECT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
        ch->setChunkManager(&cm);
        return ch;
    }
};

// Jump once; the highest the feet reach in the next 2 s at the given frame time.
float jumpPeak(AnimatedVoxelCharacter& ch, float dt) {
    ch.setMoveVelocity(glm::vec3(0.0f));
    for (int i = 0; i < 60; ++i) ch.update(1.0f / 60.0f);   // settle on the floor
    ch.requestJump();
    float peak = ch.getPosition().y;
    for (float t = 0.0f; t < 2.0f; t += dt) {
        ch.update(dt);
        peak = std::max(peak, ch.getPosition().y);
    }
    return peak;
}

}  // namespace

// Control: with open sky the jump really rises well over a metre.
TEST(CharacterCeilingTest, OpenSkyJumpRises) {
    CeilingWorld w(/*ceiling=*/false);
    auto ch = w.makeCharacter();
    EXPECT_GT(jumpPeak(*ch, 1.0f / 60.0f), 17.5f);
}

// The head stops at the slab (bottom at y=19): the feet never rise past 19 - body height, and the character comes
// back down to the floor instead of standing on the slab.
TEST(CharacterCeilingTest, JumpStopsAtAThinCeiling) {
    CeilingWorld w(/*ceiling=*/true);
    auto ch = w.makeCharacter();
    const float peak = jumpPeak(*ch, 1.0f / 60.0f);
    EXPECT_LT(peak, 17.3f) << "the head went into or through the ceiling (feet peaked at " << peak << ")";
    EXPECT_NEAR(ch->getPosition().y, 16.0f, 0.15f) << "did not land back on the floor";
}

// A long frame (100 ms, a loaded GPU) moves the head 0.7 m in one step: it must not tunnel the 1/3 m slab.
TEST(CharacterCeilingTest, LongFramesDoNotTunnelTheCeiling) {
    CeilingWorld w(/*ceiling=*/true);
    auto ch = w.makeCharacter();
    jumpPeak(*ch, 0.1f);
    EXPECT_LT(ch->getPosition().y, 18.0f) << "the character ended above the ceiling (y=" << ch->getPosition().y << ")";
}
