// LightOccupancyFromStoreTest -- docs/VoxelFoundationPlan.md F7.3b O1 (prediction docs/evidence/voxfound_f7_prediction.txt):
// the light occupancy built from the new store equals the rule on every cube, and through the packed pool (the
// layout the shaders read) every micro cell equals WorldReads::occupiedMicro -- what blocks light is what NPCs read.

#include <gtest/gtest.h>

#include <cstdio>

#include "core/voxfound/LightOccupancyFromStore.h"
#include "graphics/VoxelLightOccupancy.h"

using namespace Phyxel;
using Phyxel::Core::VoxFound::BlockStore;
using Phyxel::Graphics::ChunkLightOccupancy;

namespace {
uint32_t h3(int x, int y, int z) {
    uint32_t h = uint32_t(x) * 73856093u ^ uint32_t(y) * 19349663u ^ uint32_t(z) * 83492791u;
    h ^= h >> 13;
    h *= 0x5bd1e995u;
    return h ^ (h >> 15);
}
// mixed content in cubes [0, 8)^3 of one chunk: air, uniform, full detailed, one voxel, slabs, random half, holes
void fill(BlockStore& s) {
    for (int cx = 0; cx < 8; ++cx)
        for (int cy = 0; cy < 8; ++cy)
            for (int cz = 0; cz < 8; ++cz) {
                const uint32_t h = h3(cx, cy, cz);
                const int kind = int(h % 7), k = 1 + int((h >> 8) % 7);
                const glm::ivec3 o(cx * 8, cy * 8, cz * 8);
                for (int x = 0; x < 8; ++x)
                    for (int y = 0; y < 8; ++y)
                        for (int z = 0; z < 8; ++z) {
                            const glm::ivec3 v = o + glm::ivec3(x, y, z);
                            bool on = false;
                            switch (kind) {
                                case 1: case 2: on = true; break;
                                case 3: on = x == int(h >> 4) % 8 && y == int(h >> 7) % 8 && z == int(h >> 10) % 8; break;
                                case 4: on = y < k; break;
                                case 5: on = (h3(v.x, v.y, v.z) & 1) != 0; break;
                                case 6: on = !(x == 3 && y == 4 && z == 5); break;
                            }
                            if (on) s.set(v, uint8_t(1 + kind % 3));
                        }
                if (kind == 1) s.fillBlock({cx, cy, cz}, 2);   // uniform entry
            }
}
}  // namespace

TEST(LightOccupancyFromStore, EqualsTheRuleAndTheReadsSampling) {
    BlockStore s(glm::ivec3(256));
    fill(s);
    const glm::ivec3 chunk(-1, 0, 2);   // negative coordinates
    const ChunkLightOccupancy occ = Core::VoxFound::lightOccupancyOf(s);
    // per cube: solid = 512 solid voxels, mixed = some, nothing = none (or a mixed block whose micro samples are all air)
    size_t bad = 0, solid = 0, mixed = 0;
    for (int x = 0; x < 32; ++x)
        for (int y = 0; y < 32; ++y)
            for (int z = 0; z < 32; ++z) {
                const int n = s.blockSolidCount({x, y, z}), ci = ChunkLightOccupancy::cubeIndex({x, y, z});
                const bool wantSolid = n == 512, isMixed = occ.cubeIsMixed(ci);
                bad += occ.cubeIsSolid(ci) != wantSolid;
                bad += isMixed && (n == 0 || n == 512);
                bad += (n > 0 && n < 512 && !isMixed && occ.cubeIsSolid(ci));
                solid += wantSolid;
                mixed += isMixed;
            }
    for (size_t i = 1; i < occ.mixedCubeIdx.size(); ++i) bad += occ.mixedCubeIdx[i] <= occ.mixedCubeIdx[i - 1];
    // Through the packed pool, every native 1/8-m occupancy cell equals its source voxel exactly.
    const auto pool = Graphics::packOccupancyPool({{chunk * 32, occ}}, chunk - glm::ivec3(2, 0, 2));
    size_t microBad = 0, microSolid = 0, checked = 0;
    for (int mx = 0; mx < 64; ++mx)
        for (int my = 0; my < 64; ++my)
            for (int mz = 0; mz < 64; ++mz) {
                const glm::ivec3 m = chunk * 32 * 8 + glm::ivec3(mx, my, mz);
                const bool want = s.at({mx, my, mz}) != 0, got = Graphics::packedPoolSolidAt(pool, m);
                microBad += want != got;
                microSolid += want;
                ++checked;
            }
    std::printf("[LightOccupancyFromStore] cubes: %zu solid, %zu mixed, %zu wrong; micro: %zu checked (%zu solid), %zu "
                "differ from WorldReads::occupiedMicro\n", solid, mixed, bad, checked, microSolid, microBad);
    EXPECT_EQ(bad, 0u);
    EXPECT_EQ(microBad, 0u);
    EXPECT_GT(solid, 0u);
    EXPECT_GT(mixed, 0u);
    EXPECT_GT(microSolid, 0u);
}

// Regression for the 1/8-voxel corner lighting artifact (2026-12-05). VoxFound geometry is
// natively eight cells per metre. Resampling it onto the legacy 9^3 lighting grid duplicates the
// centre source voxel (index 4 maps to micro cells 4 and 5 on every axis), so one rendered voxel
// becomes an eight-cell lighting occluder. At thin wall/ceiling corners that dilation changes as a
// ray crosses cell boundaries and produces the jagged visible/not-visible patches seen in modes
// 16 and 17. The lighting occupancy must preserve one source voxel as one occupancy cell.
TEST(LightOccupancyFromStore, OneEighthVoxelIsNotDilatedByLegacyNineCellResampling) {
    BlockStore s(glm::ivec3(256));
    s.set({4, 4, 4}, 1);

    const ChunkLightOccupancy occ = Core::VoxFound::lightOccupancyOf(s);
    int occupied = 0;
    for (int x = 0; x < 8; ++x)
        for (int y = 0; y < 8; ++y)
            for (int z = 0; z < 8; ++z)
                occupied += occ.solidAtMicro({x, y, z}) ? 1 : 0;

    EXPECT_EQ(occupied, 1)
        << "a rendered 1/8 voxel must not be dilated by the lighting occupancy grid";
}

TEST(LightOccupancyFromStore, SealedOneEighthCornerHasStableInteriorAndNoExteriorLeak) {
    BlockStore s(glm::ivec3(256));
    // Interior is x < 1 m and y < 2 m. One source-voxel wall and ceiling meet at the corner;
    // z is kept well away from open edges so this isolates wall/ceiling traversal.
    for (int y = 0; y <= 16; ++y)
        for (int z = 0; z < 24; ++z)
            s.set({8, y, z}, 1);                  // x = [1, 1.125]
    for (int x = 0; x <= 8; ++x)
        for (int z = 0; z < 24; ++z)
            s.set({x, 16, z}, 1);                 // y = [2, 2.125]

    const auto occ = Core::VoxFound::lightOccupancyOf(s);
    const auto pool = Graphics::packOccupancyPool({{glm::ivec3(0), occ}},
        Graphics::PackedOccupancyPool::boxMinChunkFor({0.5f, 1.5f, 1.5f}));
    ASSERT_EQ(pool.microPerAxis, 8);

    const glm::vec3 light{0.5f, 1.5f, 1.5f};
    int interiorVisible = 0, exteriorVisible = 0;
    const float phases[] = {-1.0f / 512.0f, 0.0f, 1.0f / 512.0f};
    for (float phase : phases) {
        // Move across several native cell boundaries and perturb each point by a small subcell
        // phase. Every inward-facing point has a clear line to the same interior light.
        for (int i = 2; i <= 14; ++i) {
            const float y = static_cast<float>(i) / 8.0f + phase;
            interiorVisible += Graphics::packedPoolLightVisibleTwoLevel(
                pool, {1.0f, y, 1.5f}, {-1, 0, 0}, light, 0.01f) ? 1 : 0;
            // The matching outward face must never see the interior light through the 1/8 wall.
            exteriorVisible += Graphics::packedPoolLightVisibleTwoLevel(
                pool, {1.125f, y, 1.5f}, {1, 0, 0}, light, 0.01f) ? 1 : 0;
        }
        for (int i = 1; i <= 7; ++i) {
            const float x = static_cast<float>(i) / 8.0f + phase;
            interiorVisible += Graphics::packedPoolLightVisibleTwoLevel(
                pool, {x, 2.0f, 1.5f}, {0, -1, 0}, light, 0.01f) ? 1 : 0;
            exteriorVisible += Graphics::packedPoolLightVisibleTwoLevel(
                pool, {x, 2.125f, 1.5f}, {0, 1, 0}, light, 0.01f) ? 1 : 0;
        }
    }

    EXPECT_EQ(interiorVisible, 60) << "interior visibility must not form jagged cell-boundary patches";
    EXPECT_EQ(exteriorVisible, 0) << "a sealed 1/8 wall/ceiling corner must not leak to exterior faces";
}

TEST(LightOccupancyFromStore, AreaEmitterProducesABoundedPenumbraAtAThinOccluder) {
    BlockStore s(glm::ivec3(256));
    // A single native voxel intercepts the nearest sample of the area light, but not its centre or
    // mirrored far side. Binary nearest-point visibility would jump straight from one to zero.
    s.set({11, 8, 4}, 1);
    const auto occ = Core::VoxFound::lightOccupancyOf(s);
    const auto pool = Graphics::packOccupancyPool({{glm::ivec3(0), occ}},
        Graphics::PackedOccupancyPool::boxMinChunkFor({1.0f, 1.0f, 0.5f}));

    const glm::vec3 surface{2.0f, 0.0f, 0.5f};
    const glm::vec3 normal{0.0f, 1.0f, 0.0f};
    const glm::vec3 centre{0.0f, 2.0f, 0.5f};
    const glm::vec3 halfExtent{1.0f, 0.0625f, 0.0625f};
    const glm::vec3 primary{0.9375f, 2.0f, 0.5f};

    EXPECT_FALSE(Graphics::packedPoolLightVisibleTwoLevel(
        pool, surface, normal, primary, 0.01f));
    const float visibility = Graphics::packedPoolAreaLightVisibility(
        pool, surface, normal, primary, centre, halfExtent, 0.01f);
    EXPECT_NEAR(visibility, 0.5f, 1.0e-6f)
        << "a thin corner should form a finite penumbra, not a binary polygon edge";
}
