// A reloaded game definition placed its template structures again, and the snap took the first copy's top slab for
// the ground: every reload stacked the structure one template-height higher (feedback 2026-12-16).
#include "core/voxfound/TemplateSnap.h"

#include <gtest/gtest.h>

#include <map>
#include <tuple>

using namespace Phyxel::Core::VoxFound;

namespace {
using Cells = std::vector<std::pair<glm::ivec3, uint8_t>>;

struct World {
    std::map<std::tuple<int, int, int>, uint8_t> v;
    uint8_t at(glm::ivec3 p) const {
        auto it = v.find({p.x, p.y, p.z});
        return it == v.end() ? 0 : it->second;
    }
    void paint(const Cells& local, glm::ivec3 o) {
        for (const auto& [p, m] : local) v[{o.x + p.x, o.y + p.y, o.z + p.z}] = m;
    }
};

// Two 4x4 slabs, ten voxels apart: the test project's "two_floors".
Cells twoFloors() {
    Cells c;
    for (int x = 0; x < 4; ++x)
        for (int z = 0; z < 4; ++z) {
            c.push_back({{x, 0, z}, 3});
            c.push_back({{x, 10, z}, 3});
        }
    return c;
}

TemplateSnapResult place(World& w, const Cells& t, glm::ivec3 o, bool reuse) {
    const auto r = snapTemplateOrigin(t, o, true, reuse, [&](glm::ivec3 p) { return w.at(p); });
    w.paint(t, r.origin);
    return r;
}
}  // namespace

TEST(VoxFoundTemplateSnap, NothingUnderneathStaysWhereAuthored) {
    World w;
    const auto r = place(w, twoFloors(), {0, 160, 0}, true);
    EXPECT_EQ(r.origin, glm::ivec3(0, 160, 0));
    EXPECT_FALSE(r.snapped);
}

TEST(VoxFoundTemplateSnap, ReplacingTheSameDefinitionLandsOnItsOwnCopy) {
    World w;
    const Cells t = twoFloors();
    place(w, t, {0, 160, 0}, true);
    const size_t before = w.v.size();
    for (int reload = 0; reload < 5; ++reload) {
        const auto r = place(w, t, {0, 160, 0}, true);
        EXPECT_TRUE(r.reusedExisting) << "reload " << reload;
        EXPECT_EQ(r.origin, glm::ivec3(0, 160, 0)) << "reload " << reload;
    }
    EXPECT_EQ(w.v.size(), before) << "a reload added voxels: the structure was stacked";
}

TEST(VoxFoundTemplateSnap, WithoutReuseTheCopyIsGroundAndTheTemplateStacks) {
    // The old behaviour, kept for spawn_template callers that place a second copy on purpose.
    World w;
    const Cells t = twoFloors();
    place(w, t, {0, 160, 0}, false);
    const auto r = place(w, t, {0, 160, 0}, false);
    EXPECT_TRUE(r.snapped);
    EXPECT_EQ(r.origin.y, 171);
}

TEST(VoxFoundTemplateSnap, ASnappedCopyIsFoundAgainOnTerrain) {
    World w;
    for (int x = -2; x < 8; ++x)
        for (int z = -2; z < 8; ++z) w.v[{x, 100, z}] = 1;   // ground well below the authored origin
    const Cells t = twoFloors();
    const auto first = place(w, t, {0, 160, 0}, true);
    ASSERT_TRUE(first.snapped);
    ASSERT_EQ(first.origin.y, 101);
    const auto again = place(w, t, {0, 160, 0}, true);
    EXPECT_TRUE(again.reusedExisting);
    EXPECT_EQ(again.origin.y, 101);
}

TEST(VoxFoundTemplateSnap, ADamagedCopyIsStillTheSameStructure) {
    World w;
    const Cells t = twoFloors();
    place(w, t, {0, 160, 0}, true);
    w.v.erase({1, 170, 1});   // the player broke one voxel of the top slab
    w.v.erase({2, 160, 2});
    const auto r = place(w, t, {0, 160, 0}, true);
    EXPECT_TRUE(r.reusedExisting);
    EXPECT_EQ(r.origin.y, 160);
}

TEST(VoxFoundTemplateSnap, ADifferentStructureUnderneathIsGround) {
    World w;
    Cells other;
    for (int x = 0; x < 4; ++x)
        for (int z = 0; z < 4; ++z) other.push_back({{x, 0, z}, 5});   // a slab of another material
    w.paint(other, {0, 150, 0});
    const auto r = place(w, twoFloors(), {0, 160, 0}, true);
    EXPECT_FALSE(r.reusedExisting);
    EXPECT_TRUE(r.snapped);
    EXPECT_EQ(r.origin.y, 151);
}

// A 20 MB composite (~11 M footprint columns) took minutes to cold-load: the ground scan walked every column voxel by
// voxel, 640 voxels deep, in an empty world (feedback 2026-12-20, skytest). With a block query the scan skips air a
// block at a time and must land exactly where the voxel-by-voxel scan lands.
TEST(VoxFoundTemplateSnap, BlockSkippingFindsTheSameGroundAsTheVoxelScan) {
    World w;
    auto fd8 = [](int v) { return v >= 0 ? v / 8 : -((-v + 7) / 8); };
    std::map<std::tuple<int, int, int>, bool> solidBlocks;
    for (int x = -40; x < 40; ++x)
        for (int z = -40; z < 40; ++z) {
            const int top = -3 + ((x * 7 + z * 13) & 15) - (x < 0 ? 9 : 0);   // uneven, crosses y = 0 and x = 0
            for (int y = top - 4; y <= top; ++y) {
                w.v[{x, y, z}] = 2;
                solidBlocks[{fd8(x), fd8(y), fd8(z)}] = true;
            }
        }
    Cells slab;
    for (int x = 0; x < 30; ++x)
        for (int z = 0; z < 30; ++z) slab.push_back({{x, 0, z}, 3});
    for (glm::ivec3 o : {glm::ivec3(-37, 20, -35), glm::ivec3(-15, 0, -15), glm::ivec3(5, -30, 9), glm::ivec3(30, 5, 30)}) {
        const auto plain = snapTemplateOrigin(slab, o, true, false, [&](glm::ivec3 p) { return w.at(p); });
        const auto fast = snapTemplateOrigin(
            slab, o, true, false, [&](glm::ivec3 p) { return w.at(p); }, 8, 0.9f,
            [&](glm::ivec3 b) { return solidBlocks.count({b.x, b.y, b.z}) > 0; });
        EXPECT_EQ(plain.origin, fast.origin) << "origin " << o.x << "," << o.y << "," << o.z;
        EXPECT_EQ(plain.snapped, fast.snapped);
    }
}

TEST(VoxFoundTemplateSnap, AHugeFootprintOverEmptyBlocksReadsNoVoxels) {
    Cells big;
    for (int x = 0; x < 1024; ++x)
        for (int z = 0; z < 1024; ++z) big.push_back({{x, 0, z}, 3});
    size_t reads = 0;
    const auto r = snapTemplateOrigin(
        big, {0, 40, 0}, true, false,
        [&](glm::ivec3) {
            ++reads;
            return uint8_t(0);
        },
        8, 0.9f, [](glm::ivec3) { return false; });
    EXPECT_EQ(reads, 0u) << "every block reported empty: no voxel needs reading";
    EXPECT_FALSE(r.snapped);
    EXPECT_EQ(r.origin, glm::ivec3(0, 40, 0));
}

// ---------------------------------------------------------------- grounding on the anchor (feedback 2026-12-21)
namespace {
// A tree: a 1x1 trunk 8 cells tall at the footprint's corner (0,0), a 9x9 canopy above it.
Cells cornerTree(std::vector<glm::ivec3>* trunkBase) {
    Cells c;
    for (int y = 0; y < 8; ++y) c.push_back({{0, y, 0}, 5});
    for (int x = 0; x < 9; ++x)
        for (int z = 0; z < 9; ++z) c.push_back({{x, 8, z}, 6});
    if (trunkBase) trunkBase->push_back({0, 0, 0});
    return c;
}
// A slope rising one cell per cell in +x: ground top at x is 100 + x.
void slope(World& w) {
    for (int x = -2; x < 12; ++x)
        for (int z = -2; z < 12; ++z)
            for (int y = 90; y <= 100 + x; ++y) w.v[{x, y, z}] = 1;
}
}  // namespace

TEST(VoxFoundTemplateSnap, OnASlopeTheWholeFootprintFloatsTheTrunk) {
    World w;
    slope(w);
    const auto r = snapTemplateOrigin(cornerTree(nullptr), {0, 120, 0}, true, false, [&](glm::ivec3 p) { return w.at(p); });
    ASSERT_TRUE(r.groundFound);
    // The highest ground under the canopy is at x = 8 (top 108): the trunk base lands at 109, 8 cells above its
    // own column's ground (top 100). This is the floating tree the anchor fixes.
    EXPECT_EQ(r.origin.y, 109);
}

TEST(VoxFoundTemplateSnap, TheAnchorStandsTheTrunkOnItsOwnColumn) {
    World w;
    slope(w);
    std::vector<glm::ivec3> base;
    const Cells t = cornerTree(&base);
    const auto r = snapTemplateOrigin(t, {0, 120, 0}, true, false, [&](glm::ivec3 p) { return w.at(p); }, 8, 0.9f,
                                      {}, &base);
    ASSERT_TRUE(r.groundFound);
    EXPECT_EQ(r.groundTop, 100);
    EXPECT_EQ(r.origin.y, 101) << "the trunk base must rest on the ground under the trunk";
    EXPECT_EQ(r.restY, 0);
}

TEST(VoxFoundTemplateSnap, AnAnchorOverNothingReportsNoGround) {
    World w;
    for (int x = 3; x < 9; ++x)
        for (int z = 3; z < 9; ++z) w.v[{x, 100, z}] = 1;   // ground under the canopy only, not the trunk
    std::vector<glm::ivec3> base;
    const Cells t = cornerTree(&base);
    const auto r = snapTemplateOrigin(t, {0, 120, 0}, true, false, [&](glm::ivec3 p) { return w.at(p); }, 8, 0.9f,
                                      {}, &base);
    EXPECT_FALSE(r.groundFound) << "the trunk stands over a hole: unsupported";
    EXPECT_EQ(r.origin, glm::ivec3(0, 120, 0));
}

TEST(VoxFoundTemplateSnap, WithAnAnchorAReloadStillLandsOnItsOwnCopy) {
    World w;
    slope(w);
    std::vector<glm::ivec3> base;
    const Cells t = cornerTree(&base);
    auto at = [&](glm::ivec3 p) { return w.at(p); };
    const auto first = snapTemplateOrigin(t, {0, 120, 0}, true, true, at, 8, 0.9f, {}, &base);
    w.paint(t, first.origin);
    const size_t before = w.v.size();
    for (int reload = 0; reload < 3; ++reload) {
        const auto r = snapTemplateOrigin(t, {0, 120, 0}, true, true, at, 8, 0.9f, {}, &base);
        EXPECT_TRUE(r.reusedExisting) << "reload " << reload;
        EXPECT_EQ(r.origin, first.origin) << "reload " << reload;
        w.paint(t, r.origin);
    }
    EXPECT_EQ(w.v.size(), before) << "a reload stacked the tree";
}
