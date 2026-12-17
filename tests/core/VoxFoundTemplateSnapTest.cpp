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
