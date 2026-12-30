// core/voxfound/IslandCheck.h: disconnected / unsupported template pieces (feedback 2026-12-22 skytest).
#include <gtest/gtest.h>

#include "core/voxfound/IslandCheck.h"

#include <set>

using namespace Phyxel::Core::VoxFound;

namespace {
void box(std::vector<IslandCell>& out, glm::ivec3 lo, glm::ivec3 hi, uint8_t mat, uint32_t owner) {
    for (int x = lo.x; x <= hi.x; ++x)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int z = lo.z; z <= hi.z; ++z) out.push_back({{x, y, z}, mat, owner});
}
// Terrain the templates did not paint: solid at y < 0.
IslandQuery groundBelowZero() {
    IslandQuery q;
    q.solid = [](const glm::ivec3& p) { return p.y < 0; };
    return q;
}
} // namespace

TEST(IslandCheck, AFloatingPieceIsReportedWithItsGapAndTemplate) {
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {3, 3, 3}, 1, 0);      // a crate on the ground
    box(c, {10, 8, 10}, {11, 8, 11}, 2, 1);  // a lantern 8 voxels up, touching nothing
    const auto r = findIslands(c, {{"crate", false}, {"lantern", false}}, groundBelowZero());
    EXPECT_EQ(r.components, 2u);
    EXPECT_EQ(r.supported, 1u);
    ASSERT_EQ(r.islands.size(), 1u);
    EXPECT_EQ(r.islands[0].cells, 4u);
    EXPECT_EQ(r.islands[0].gapBelow, 8) << "y 8 down to the terrain top at y -1: 8 empty cells";
    EXPECT_EQ(r.islands[0].owners, std::vector<uint32_t>{1});
    EXPECT_EQ(r.islands[0].materials[0].first, 2);
    EXPECT_FALSE(r.islands[0].allowed);
}

TEST(IslandCheck, PiecesSupportedThroughANeighbouringTemplateAreNotIslands) {
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {3, 0, 3}, 1, 0);   // tile A: floor on the ground
    box(c, {4, 0, 0}, {7, 0, 3}, 1, 1);   // tile B touches A's edge
    box(c, {5, 1, 1}, {5, 5, 1}, 3, 1);   // a post on B
    box(c, {5, 6, 1}, {9, 6, 1}, 3, 2);   // a beam from tile C resting on B's post, overhanging into the air
    const auto r = findIslands(c, {{"A", false}, {"B", false}, {"C", false}}, groundBelowZero());
    EXPECT_EQ(r.components, 1u) << "touching tiles join one component across templates";
    EXPECT_TRUE(r.islands.empty()) << "an overhang connected to supported geometry is not floating";
}

TEST(IslandCheck, AnIslandSpanningTemplatesNamesAllOfThem) {
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {3, 0, 3}, 1, 0);
    box(c, {0, 10, 0}, {1, 10, 0}, 4, 1);
    box(c, {2, 10, 0}, {3, 10, 0}, 4, 2);   // continues the first piece in another tile
    const auto r = findIslands(c, {{"ground", false}, {"roofA", false}, {"roofB", false}}, groundBelowZero());
    ASSERT_EQ(r.islands.size(), 1u);
    EXPECT_EQ(r.islands[0].owners, (std::vector<uint32_t>{1, 2}));
    EXPECT_EQ(r.islands[0].gapBelow, 9) << "lands on the ground tile at y 0";
}

TEST(IslandCheck, AllowIslandsAcceptsDeliberateSuspension) {
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {1, 0, 1}, 1, 0);
    box(c, {0, 20, 0}, {0, 20, 0}, 5, 1);   // a hanging sign, deliberate
    box(c, {5, 20, 5}, {5, 20, 5}, 5, 2);   // an accident
    const auto r = findIslands(c, {{"ground", false}, {"sign", true}, {"oops", false}}, groundBelowZero());
    ASSERT_EQ(r.islands.size(), 2u);
    int allowed = 0;
    for (const auto& i : r.islands) allowed += i.allowed;
    EXPECT_EQ(allowed, 1);
    const auto j = islandReportJson(r, {{"ground", false}, {"sign", true}, {"oops", false}}, 8, nullptr, 1, 50);
    EXPECT_EQ(j["islands"].get<int>(), 1);
    EXPECT_EQ(j["allowed_islands"].get<int>(), 1);
}

TEST(IslandCheck, AWorldOfOnlyTemplatesTakesTheLargestPieceAsGround) {
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {15, 1, 15}, 1, 0);   // terrain tile, nothing outside the templates
    box(c, {3, 6, 3}, {3, 6, 3}, 2, 1);     // a floating stone
    IslandQuery q;                         // no outside geometry at all
    q.solid = [](const glm::ivec3&) { return false; };
    const auto r = findIslands(c, {{"terrain", false}, {"stone", false}}, q);
    EXPECT_TRUE(r.groundIsLargest);
    ASSERT_EQ(r.islands.size(), 1u);
    EXPECT_EQ(r.islands[0].owners, std::vector<uint32_t>{1});
    EXPECT_EQ(r.islands[0].gapBelow, 4);
}

TEST(IslandCheck, RegionFloorCountsAsSupport) {
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {0, 0, 0}, 1, 0);
    box(c, {4, 0, 4}, {4, 0, 4}, 1, 1);
    IslandQuery q;
    q.solid = [](const glm::ivec3&) { return false; };
    q.floorY = 0;
    const auto r = findIslands(c, {{"a", false}, {"b", false}}, q);
    EXPECT_TRUE(r.islands.empty());
    EXPECT_FALSE(r.groundIsLargest);
}

TEST(IslandCheck, OverlappingCellsBelongToTheLastWriter) {
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {0, 0, 0}, 1, 0);
    box(c, {0, 5, 0}, {0, 5, 0}, 1, 1);
    box(c, {0, 5, 0}, {0, 5, 0}, 7, 2);   // overwrites the same cell
    const auto r = findIslands(c, {{"g", false}, {"x", false}, {"y", false}}, groundBelowZero());
    EXPECT_EQ(r.totalCells, 2u);
    ASSERT_EQ(r.islands.size(), 1u);
    EXPECT_EQ(r.islands[0].owners, std::vector<uint32_t>{2});
    EXPECT_EQ(r.islands[0].materials[0].first, 7);
}

TEST(IslandCheck, EdgeAndCornerContactJoinPieces) {
    // An imported surface shell: a staircase whose steps meet only at edges, then a corner-only touch.
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {0, 0, 0}, 1, 0);           // on the ground
    for (int i = 1; i < 12; ++i) c.push_back({{i, i, 0}, 1, 1});   // edge-diagonal steps, a second template
    c.push_back({{12, 12, 1}, 1, 2});             // corner-only touch, a third template
    const auto r = findIslands(c, {{"a", false}, {"b", false}, {"c", false}}, groundBelowZero());
    EXPECT_EQ(r.components, 1u);
    EXPECT_TRUE(r.islands.empty());
}

TEST(IslandCheck, ManyCellsAcrossBricksStayConsistent) {
    // 40^3 slab with a hole layer: cells cross many 8^3 bricks, including negative coordinates.
    std::vector<IslandCell> c;
    box(c, {-20, 0, -20}, {19, 3, 19}, 1, 0);
    box(c, {-20, 6, -20}, {19, 7, 19}, 2, 1);   // a second slab 2 cells above, not touching
    const auto r = findIslands(c, {{"lo", false}, {"hi", false}}, groundBelowZero());
    EXPECT_EQ(r.totalCells, 40u * 40u * 4u + 40u * 40u * 2u);
    EXPECT_EQ(r.components, 2u);
    ASSERT_EQ(r.islands.size(), 1u);
    EXPECT_EQ(r.islands[0].cells, 40u * 40u * 2u);
    EXPECT_EQ(r.islands[0].gapBelow, 2);
}

// Feedback 2026-12-29 skytest: a grounded tree's canopy that does not touch its trunk, a grounded pile's separate
// rocks -- pieces of ONE imported object -- were reported as floating. A `# object:` groups them: a supported piece
// supports the rest; an object with no supported piece is still reported.
TEST(IslandCheck, AGroundedObjectSupportsItsSeparatePiecesButAWhollyElevatedObjectIsStillAnIsland) {
    std::vector<IslandCell> c;
    auto obj = [&](glm::ivec3 lo, glm::ivec3 hi, uint8_t mat, uint32_t owner, uint16_t object) {
        for (int x = lo.x; x <= hi.x; ++x)
            for (int y = lo.y; y <= hi.y; ++y)
                for (int z = lo.z; z <= hi.z; ++z) c.push_back({{x, y, z}, mat, owner, islandObjectKey(owner, object)});
    };
    obj({0, 0, 0}, {0, 5, 0}, 1, 0, 1);       // tree 1: trunk on the ground
    obj({-2, 8, -2}, {2, 10, 2}, 2, 0, 1);    // tree 1: canopy, 2 voxels above the trunk top
    obj({20, 12, 0}, {20, 14, 0}, 1, 0, 2);   // tree 2: trunk floating
    obj({18, 17, -2}, {22, 18, 2}, 2, 0, 2);  // tree 2: canopy floating
    obj({40, 9, 0}, {41, 9, 1}, 3, 0, 0);     // a loose piece with no object: still an island
    const auto r = findIslands(c, {{"forest", false}}, groundBelowZero());
    EXPECT_EQ(r.components, 5u);
    EXPECT_EQ(r.supportedByObject, 1u) << "tree 1's canopy, through its trunk";
    EXPECT_EQ(r.islands.size(), 3u) << "tree 2's two pieces and the loose piece";
    for (const auto& isl : r.islands) EXPECT_GE(isl.lo.x, 18) << "no piece of tree 1 is an island";
}

TEST(IslandCheck, WithoutObjectsTheSeparateCanopyIsAnIsland) {   // the control: same cells, no `# object:`
    std::vector<IslandCell> c;
    box(c, {0, 0, 0}, {0, 5, 0}, 1, 0);
    box(c, {-2, 8, -2}, {2, 10, 2}, 2, 0);
    const auto r = findIslands(c, {{"forest", false}}, groundBelowZero());
    EXPECT_EQ(r.supportedByObject, 0u);
    ASSERT_EQ(r.islands.size(), 1u);
    EXPECT_EQ(r.islands[0].cells, 75u);
}

// Feedback 2026-12-30 skytest: separate source records that rest on or hang from each other (a banner on a wall
// tile, bottles on a shelf) declare it: `supported_by=` names objects in any template; `allow_island reason=` is an
// audited allowance. Both are counted and reported; an undeclared elevated record still fails.
namespace {
void objBox(std::vector<IslandCell>& c, glm::ivec3 lo, glm::ivec3 hi, uint32_t owner, uint16_t object) {
    for (int x = lo.x; x <= hi.x; ++x)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int z = lo.z; z <= hi.z; ++z) c.push_back({{x, y, z}, 1, owner, islandObjectKey(owner, object)});
}
IslandOwner ownerWith(const std::string& label, std::vector<IslandObject> objects) {
    IslandOwner o{label, false};
    objects.insert(objects.begin(), IslandObject{});
    o.objects = std::move(objects);
    return o;
}
} // namespace

TEST(IslandCheck, SupportedByNamesAGroundedObjectInAnotherTemplate) {
    std::vector<IslandCell> c;
    objBox(c, {0, 0, 0}, {0, 20, 9}, 0, 1);    // wall tile: the wall, on the ground
    objBox(c, {2, 10, 3}, {2, 15, 6}, 1, 1);   // banner tile: the banner, a voxel off the wall (the source's gap)
    objBox(c, {2, 10, 30}, {2, 15, 33}, 1, 2); // a second banner that names a wall nobody placed
    objBox(c, {9, 30, 0}, {9, 31, 1}, 1, 3);   // a record resting on the floating banner 2: no support chain
    const std::vector<IslandOwner> owners{
        ownerWith("walls", {{"wall_east", {}, false, ""}}),
        ownerWith("dressing", {{"banner_1", {"wall_east"}, false, ""},
                               {"banner_2", {"wall_north"}, false, ""},
                               {"hanger", {"banner_2"}, false, ""}})};
    const auto r = findIslands(c, owners, groundBelowZero());
    EXPECT_EQ(r.supportedByNamed, 1u) << "banner_1, through wall_east";
    ASSERT_EQ(r.islands.size(), 2u) << "banner_2 (no wall_north) and the hanger (its support floats)";
    for (const auto& isl : r.islands) {
        EXPECT_FALSE(isl.allowed);
        ASSERT_EQ(isl.unmetSupport.size(), 1u);
    }
}

TEST(IslandCheck, AllowIslandMarkerAllowsOnlyAFullyMarkedPieceAndKeepsTheReason) {
    std::vector<IslandCell> c;
    objBox(c, {0, 0, 0}, {5, 0, 5}, 0, 0);     // floor
    objBox(c, {1, 6, 1}, {1, 7, 1}, 0, 1);     // bottle on the shelf's gap: allowed, with a reason
    objBox(c, {3, 6, 3}, {3, 7, 3}, 0, 2);     // an unmarked elevated record: still fails
    const std::vector<IslandOwner> owners{ownerWith("shelf", {{"bottle_02", {}, true, "rests in the shelf's gap"},
                                                              {"jug", {}, false, ""}})};
    const auto r = findIslands(c, owners, groundBelowZero());
    ASSERT_EQ(r.islands.size(), 2u);
    EXPECT_EQ(r.allowedByMarker, 1u);
    size_t allowed = 0;
    for (const auto& isl : r.islands)
        if (isl.allowed) {
            ++allowed;
            ASSERT_EQ(isl.reasons.size(), 1u);
            EXPECT_EQ(isl.reasons[0], "bottle_02: rests in the shelf's gap");
        }
    EXPECT_EQ(allowed, 1u);
    const auto j = islandReportJson(r, owners, 8, nullptr, 1, 10);
    EXPECT_EQ(j["islands"], 1) << "only the unmarked record warns";
    EXPECT_EQ(j["allowed_by_marker"], 1);
}
