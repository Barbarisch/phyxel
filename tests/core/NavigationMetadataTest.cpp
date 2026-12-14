#include <gtest/gtest.h>

#include "core/NavigationMetadata.h"
#include "core/NavGraph.h"
#include "core/TraversalProbe.h"
#include "core/voxfound/WorldStore.h"

#include <unordered_set>

using namespace Phyxel::Core;

TEST(NavigationMetadataTest, StructureVolumesOverrideMaterialsAndLaterVolumesWin) {
    NavigationMetadata nav;
    nav.setMaterialPolicy("Decorative", NavSurfacePolicy::Exclude);
    EXPECT_FALSE(nav.permitsSupport({1.0f, 1.0f, 1.0f}, "Decorative"));
    EXPECT_TRUE(nav.permitsSupport({1.0f, 1.0f, 1.0f}, "Floor"));

    nav.addVolume({{0, 0, 0}, {4, 4, 4}, NavSurfacePolicy::Include});
    EXPECT_TRUE(nav.permitsSupport({1.0f, 1.0f, 1.0f}, "Decorative"));
    nav.addVolume({{1, 0, 1}, {2, 4, 2}, NavSurfacePolicy::Exclude});
    EXPECT_FALSE(nav.permitsSupport({1.5f, 1.0f, 1.5f}, "Floor"));
}

TEST(NavigationMetadataTest, ExcludedSolidStillBlocksButDoesNotCreateSurface) {
    auto solid = [](const glm::ivec3& m) { return m.y >= 0 && m.y < 9; };
    auto fill = [](const glm::ivec3& c) {
        return c.y == 0 ? CellFill::Solid : CellFill::Empty;
    };
    NavGraph graph(CellFillFunc(fill), MicroQueryFunc(solid),
        MicroQueryFunc([&](const glm::ivec3& m) {
            return solid(m) && !(m.x >= 9 && m.x < 18);
        }));
    graph.buildRegion({0, 0}, {2, 0}, NavAgentProfile{}, 1);
    EXPECT_FALSE(graph.columnSurfaces(0, 0).empty());
    EXPECT_TRUE(graph.columnSurfaces(1, 0).empty());
    EXPECT_FALSE(graph.columnSurfaces(2, 0).empty());
}

TEST(NavigationMetadataTest, TraversalProbeUsesTheSameSupportPolicy) {
    auto occupied = [](int, int y, int) { return y < 3; };
    TraversalProbe normal(occupied, AgentBox{0, 2, 1});
    EXPECT_EQ(normal.settle(0, 3, 0, 0), 3);

    TraversalProbe excluded(occupied, AgentBox{0, 2, 1},
                            [](int, int, int) { return false; });
    EXPECT_EQ(excluded.settle(0, 3, 0, 0), INT_MIN);
}

TEST(NavigationMetadataTest, DeferredWorldWritesRemainVisibleToMaterialPolicy) {
    Phyxel::Core::VoxFound::WorldStore store;
    auto reads = store.reads(); // mirrors the loader: reads exist before deferred structures
    ASSERT_TRUE(store.fillBox({0, 0, 0}, {0, 0, 0}, "Metal"));
    EXPECT_EQ(reads.materialAt({0, 0, 0}), "Metal");
}
