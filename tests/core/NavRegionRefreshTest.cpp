#include <gtest/gtest.h>

#include "core/NavGrid.h"
#include "core/NavGraph.h"
#include "core/ChunkManager.h"
#include "core/NPCManager.h"
#include "core/PathService.h"

#include <cstdio>
#include <memory>
#include <vector>

using namespace Phyxel;
using namespace Phyxel::Core;

// ============================================================================
// REGIONAL navigation refresh (O72 / D85 b, pm_chain849).
//
// NPCManager::buildNavGrid() rebuilds the whole grid + graph over the bounding box of
// every loaded chunk, capped at 512 x 512 columns CENTRED on those bounds - so whether a
// site has navigation depended on where it lay among the loaded chunks, and each rebuild
// replaced the path service. refreshNavRegion(min, max) builds / refreshes a site's own
// box instead.
//
//   A. a site outside the old centred box is navigable after a regional refresh
//      (and is NOT after the full build - the red, today's behaviour);
//   B. regional equals full: the grid cells and graph columns of a box are the same
//      whether built in one go or refreshed on top of a build made elsewhere;
//   C. the path service survives a regional refresh.
// ============================================================================

namespace {

constexpr int kFarChunkX = 40;                    // chunk coordinate: world x 1280..1311
constexpr int kFarX = kFarChunkX * 32;

// A headless chunk manager with hand-inserted chunks (the NavGraphMicroTest fixture's
// way). Each chunk: ground cubes at y = 15 (stand at 16). The chunk at the origin can
// carry the "site": a cube wall at local x = 10, y 16..18, the full depth but for a gap
// at z = 15, and a one-cell trench (no ground) at x = 20, z 5..10 - a wall for near-wall
// flags, a gap for the graph to thread, a trench for jump links.
struct RegionWorld {
    ChunkManager cm;
    std::vector<Phyxel::Chunk*> raw;

    explicit RegionWorld(const std::vector<int>& chunkXs, bool siteAtOrigin = true) {
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        for (int cx : chunkXs) {
            auto owned = std::make_unique<Phyxel::Chunk>(glm::ivec3(cx * 32, 0, 0));
            owned->initializeForLoading();
            const bool site = siteAtOrigin && cx == 0;
            for (int x = 0; x < 32; ++x)
                for (int z = 0; z < 32; ++z) {
                    if (site && x == 20 && z >= 5 && z <= 10) continue;   // trench
                    owned->addCube(glm::ivec3(x, 15, z));
                }
            if (site) addWall(owned.get());
            raw.push_back(owned.get());
            cm.chunkMap[glm::ivec3(cx, 0, 0)] = owned.get();
            cm.chunks.push_back(std::move(owned));
        }
    }
    static void addWall(Phyxel::Chunk* c) {
        for (int z = 0; z < 32; ++z) {
            if (z == 15) continue;                                         // the gap
            for (int y = 16; y <= 18; ++y) c->addCube(glm::ivec3(10, y, z));
        }
    }
};

const glm::vec3 kWest(5.5f, 16.0f, 15.5f);     // west of the wall
const glm::vec3 kEast(15.5f, 16.0f, 15.5f);    // east of it, through the gap at z = 15

const glm::ivec2 kSiteMin(0, 0), kSiteMax(31, 31);
const glm::ivec2 kFarMin(kFarX, 0), kFarMax(kFarX + 31, 31);

// Compare grid cells, jump links and graph columns of two managers over an inclusive box.
// Returns the number of differing columns; prints the first few.
int diffOver(const NPCManager& full, const NPCManager& regional, glm::ivec2 lo, glm::ivec2 hi,
             int* cellsCompared, int* surfacesCompared, int* linksCompared) {
    int diffs = 0;
    auto note = [&](int x, int z, const char* what) {
        if (++diffs <= 8) std::printf("[ nav region diff ] (%d,%d): %s\n", x, z, what);
    };
    for (int x = lo.x; x <= hi.x; ++x)
        for (int z = lo.y; z <= hi.y; ++z) {
            const NavCell* a = full.getNavGrid()->getCell(x, z);
            const NavCell* b = regional.getNavGrid()->getCell(x, z);
            if (!a || !b) { note(x, z, !a ? "cell absent in the full build" : "cell absent after the refresh"); continue; }
            ++*cellsCompared;
            if (a->walkable != b->walkable) { note(x, z, "walkable"); continue; }
            if (a->surfaceY != b->surfaceY) { note(x, z, "surfaceY"); continue; }
            if (a->nearWall != b->nearWall) { note(x, z, "nearWall"); continue; }
            const auto* la = full.getNavGrid()->getLinksAt(x, z);
            const auto* lb = regional.getNavGrid()->getLinksAt(x, z);
            const size_t na = la ? la->size() : 0, nb = lb ? lb->size() : 0;
            if (na != nb) { note(x, z, "jump link count"); continue; }
            bool linksEqual = true;
            for (size_t i = 0; i < na; ++i) {
                bool found = false;
                for (size_t j = 0; j < nb; ++j)
                    if ((*la)[i].end == (*lb)[j].end && (*la)[i].cost == (*lb)[j].cost) found = true;
                if (!found) linksEqual = false;
            }
            if (!linksEqual) { note(x, z, "jump link ends"); continue; }
            *linksCompared += static_cast<int>(na);
            const auto& ca = full.getNavGraph()->columnSurfaces(x, z);
            const auto& cb = regional.getNavGraph()->columnSurfaces(x, z);
            if (ca.size() != cb.size()) { note(x, z, "graph surface count"); continue; }
            bool same = true;
            for (size_t i = 0; i < ca.size() && same; ++i) {
                if (ca[i].floorTopMicro != cb[i].floorTopMicro || ca[i].headroomMicro != cb[i].headroomMicro) same = false;
                for (int d = 0; d < 4; ++d)
                    if (ca[i].edge[d] != cb[i].edge[d] || ca[i].slack[d] != cb[i].slack[d]) same = false;
            }
            if (!same) { note(x, z, "graph surface (floor / headroom / edge / slack)"); continue; }
            *surfacesCompared += static_cast<int>(ca.size());
        }
    return diffs;
}

} // namespace

// ----------------------------------------------------------------------------
// A. a site outside the old centred box is navigable.
// ----------------------------------------------------------------------------
TEST(NavRegionRefreshTest, A_SiteOutsideTheCentredBoxIsNavigable) {
    RegionWorld w({0, kFarChunkX});
    NPCManager npc;
    npc.setChunkManager(&w.cm);
    npc.buildNavGrid();
    ASSERT_NE(npc.getNavGrid(), nullptr);
    ASSERT_NE(npc.getNavGraph(), nullptr);

    {
        // Today's full build: loaded chunks span x 0..1311, the cap keeps 399..911 - the
        // site at x 0..31 gets nothing. (This block, with EXPECT_NE / EXPECT_TRUE, was the
        // red of chain 850.)
        const NavCell* cell = npc.getNavGrid()->getCell(5, 15);
        const auto r = npc.getNavGraph()->findPath(kWest, kEast, NavAgentProfile{});
        std::printf("[ nav region A ] after the full build: grid cells %zu, cell (5,15) %s, graph columns %zu, path west->east found=%d\n",
                    npc.getNavGrid()->cellCount(), cell ? (cell->walkable ? "walkable" : "unwalkable") : "ABSENT",
                    npc.getNavGraph()->columnCount(), r.found ? 1 : 0);
        EXPECT_EQ(cell, nullptr) << "the fixture no longer puts the site outside the centred cap";
        EXPECT_FALSE(r.found);
    }

    npc.refreshNavRegion(kSiteMin, kSiteMax);

    const NavCell* cell = npc.getNavGrid()->getCell(5, 15);
    const auto r = npc.getNavGraph()->findPath(kWest, kEast, NavAgentProfile{});
    bool viaGap = false, throughWall = false;
    for (const auto& n : r.nodes) {
        if (n.x == 10 && n.z == 15) viaGap = true;
        if (n.x == 10 && n.z != 15) throughWall = true;
    }
    std::printf("[ nav region A ] after refreshNavRegion(0..31): grid cells %zu, cell (5,15) %s, graph columns %zu, path west->east found=%d nodes=%zu viaGap=%d\n",
                npc.getNavGrid()->cellCount(), cell ? (cell->walkable ? "walkable" : "unwalkable") : "ABSENT",
                npc.getNavGraph()->columnCount(), r.found ? 1 : 0, r.nodes.size(), viaGap ? 1 : 0);
    ASSERT_NE(cell, nullptr) << "the regional refresh did not create the site's grid cells";
    EXPECT_TRUE(cell->walkable);
    ASSERT_TRUE(r.found) << "no path at the site after the regional refresh";
    EXPECT_TRUE(viaGap) << "the only crossing of the wall is the gap at z = 15";
    EXPECT_FALSE(throughWall);
    EXPECT_EQ(npc.getNavGraph()->columnCount(), 32u * 32u - 6u) << "one column per site cell but the 6 trench cells";
    // The grid's own A* agrees (the legacy 2.5D layer grew too).
    ASSERT_NE(npc.getPathfinder(), nullptr);
    EXPECT_NE(npc.getNavGrid()->getCell(31, 31), nullptr);
    EXPECT_EQ(npc.getNavGrid()->getCell(32, 15), nullptr) << "the refresh must not reach outside its box";
}

// A, the other branch: no navigation at all yet -> the build runs over THIS box.
// pm_chain854.txt (the twenty-sixth audit): the DEFAULT first refresh keeps the surroundings the ordinary build covers.
// A compact world: the chunks at chunk x = 0 and 1 (world x 0..63). The site is x 0..31; a cell at x = 40 is outside the
// site's box and inside the loaded chunks. The box-only arm at the end is the CONTROL that the assertion can fail - it is
// what the code committed at 07a220ac did by default.
TEST(NavRegionRefreshTest, A3_FirstRefreshKeepsTheSurroundingsByDefault) {
    RegionWorld w({0, 1});
    NPCManager npc;
    npc.setChunkManager(&w.cm);
    ASSERT_EQ(npc.getNavGrid(), nullptr);
    npc.refreshNavRegion(kSiteMin, kSiteMax);
    ASSERT_NE(npc.getNavGrid(), nullptr);
    const bool site = npc.getNavGrid()->getCell(5, 15) != nullptr, beside = npc.getNavGrid()->getCell(40, 15) != nullptr;
    std::printf("[ nav region A3 ] first refresh, default: grid cells %zu; the site's cell (5,15) %s; a cell beside the site (40,15) %s\n",
                npc.getNavGrid()->cellCount(), site ? "present" : "ABSENT", beside ? "present" : "ABSENT");
    EXPECT_TRUE(site);
    EXPECT_TRUE(beside) << "the first refresh dropped the navigation around the site that the ordinary build covers";
    NPCManager boxOnly;
    boxOnly.setChunkManager(&w.cm);
    boxOnly.refreshNavRegion(kSiteMin, kSiteMax, /*surroundings=*/false);
    ASSERT_NE(boxOnly.getNavGrid(), nullptr);
    const bool besideBoxOnly = boxOnly.getNavGrid()->getCell(40, 15) != nullptr;
    std::printf("[ nav region A3 ] CONTROL, box-only first refresh: grid cells %zu; the cell beside the site %s\n", boxOnly.getNavGrid()->cellCount(), besideBoxOnly ? "present" : "ABSENT");
    EXPECT_FALSE(besideBoxOnly) << "CONTROL: the box-only build covers the cell beside the site - the check above cannot tell the two apart";
}

TEST(NavRegionRefreshTest, A2_FirstRefreshBuildsOverItsOwnBox) {
    RegionWorld w({0, kFarChunkX});
    NPCManager npc;
    npc.setChunkManager(&w.cm);
    ASSERT_EQ(npc.getNavGrid(), nullptr);
    npc.refreshNavRegion(kSiteMin, kSiteMax, /*surroundings=*/false);
    ASSERT_NE(npc.getNavGrid(), nullptr);
    ASSERT_NE(npc.getNavGraph(), nullptr);
    ASSERT_NE(npc.getPathService(), nullptr);
    EXPECT_EQ(npc.getNavGrid()->cellCount(), 32u * 32u);
    const auto r = npc.getNavGraph()->findPath(kWest, kEast, NavAgentProfile{});
    std::printf("[ nav region A2 ] first refresh over 0..31: grid cells %zu, graph columns %zu, path found=%d\n",
                npc.getNavGrid()->cellCount(), npc.getNavGraph()->columnCount(), r.found ? 1 : 0);
    EXPECT_TRUE(r.found);
}

// ----------------------------------------------------------------------------
// B. regional equals full.
// ----------------------------------------------------------------------------
TEST(NavRegionRefreshTest, B_RegionalEqualsFull) {
    RegionWorld w({0, kFarChunkX});

    NPCManager full;                       // the box in one go
    full.setChunkManager(&w.cm);
    full.refreshNavRegion(kSiteMin, kSiteMax, /*surroundings=*/false);

    NPCManager regional;                   // a build made elsewhere, then the box
    regional.setChunkManager(&w.cm);
    regional.refreshNavRegion(kFarMin, kFarMax, /*surroundings=*/false);
    ASSERT_NE(regional.getNavGrid(), nullptr);
    ASSERT_EQ(regional.getNavGrid()->getCell(5, 15), nullptr) << "the elsewhere build must not cover the site";
    regional.refreshNavRegion(kSiteMin, kSiteMax);

    int cells = 0, surfaces = 0, links = 0;
    const int diffs = diffOver(full, regional, kSiteMin + 1, kSiteMax - 1, &cells, &surfaces, &links);
    std::printf("[ nav region B ] box shrunk by 1: %d cells, %d graph surfaces, %d jump links compared, %d columns differ\n",
                cells, surfaces, links, diffs);
    EXPECT_EQ(diffs, 0);
    EXPECT_EQ(cells, 30 * 30);
    EXPECT_GT(surfaces, 800) << "the comparison must not be vacuous";
    EXPECT_GT(links, 0) << "the trench must give jump links to compare";
    // The far region the first build made is still there.
    EXPECT_NE(regional.getNavGrid()->getCell(kFarX + 5, 15), nullptr);
    EXPECT_FALSE(regional.getNavGraph()->columnSurfaces(kFarX + 5, 15).empty());

    // Not asked by the design, measured anyway: the whole box, ring included.
    int c2 = 0, s2 = 0, l2 = 0;
    const int ringDiffs = diffOver(full, regional, kSiteMin, kSiteMax, &c2, &s2, &l2);
    std::printf("[ nav region B ] whole box (ring included): %d columns differ\n", ringDiffs);
}

// B, the stale case: the box ALREADY has navigation, the world then changes (the wall
// goes up, as a settlement's buildings do), and the refresh must land on the full build
// of the changed world - cells updated, stale jump links and graph edges gone.
TEST(NavRegionRefreshTest, B2_RefreshOverStaleNavigationEqualsFull) {
    RegionWorld w({0, kFarChunkX}, /*siteAtOrigin=*/false);   // flat ground, no wall, no trench

    NPCManager regional;
    regional.setChunkManager(&w.cm);
    regional.refreshNavRegion(kSiteMin, kSiteMax);
    const glm::vec3 from(5.5f, 16.0f, 5.5f), to(15.5f, 16.0f, 5.5f);   // straight across where the wall will be
    auto before = regional.getNavGraph()->findPath(from, to, NavAgentProfile{});
    ASSERT_TRUE(before.found);
    bool crossedAtZ5 = false;
    for (const auto& n : before.nodes) if (n.x == 10 && n.z != 15) crossedAtZ5 = true;
    EXPECT_TRUE(crossedAtZ5) << "with no wall the path crosses x = 10 away from z = 15";

    RegionWorld::addWall(w.raw[0]);                           // the world changes
    for (int z = 5; z <= 10; ++z) w.raw[0]->removeCube(glm::ivec3(20, 15, z));   // and a trench opens

    regional.refreshNavRegion(kSiteMin, kSiteMax);

    NPCManager full;
    full.setChunkManager(&w.cm);
    full.refreshNavRegion(kSiteMin, kSiteMax, /*surroundings=*/false);

    int cells = 0, surfaces = 0, links = 0;
    const int diffs = diffOver(full, regional, kSiteMin, kSiteMax, &cells, &surfaces, &links);
    auto after = regional.getNavGraph()->findPath(from, to, NavAgentProfile{});
    bool throughWall = false, viaGap = false;
    for (const auto& n : after.nodes) {
        if (n.x == 10 && n.z != 15) throughWall = true;
        if (n.x == 10 && n.z == 15) viaGap = true;
    }
    std::printf("[ nav region B2 ] whole box after the wall + trench: %d cells, %d surfaces, %d links compared, %d columns differ; path found=%d viaGap=%d throughWall=%d\n",
                cells, surfaces, links, diffs, after.found ? 1 : 0, viaGap ? 1 : 0, throughWall ? 1 : 0);
    EXPECT_EQ(diffs, 0);
    EXPECT_EQ(cells, 32 * 32);
    EXPECT_GT(links, 0);
    ASSERT_TRUE(after.found);
    EXPECT_TRUE(viaGap);
    EXPECT_FALSE(throughWall) << "a stale edge still crosses the new wall";
}

// ----------------------------------------------------------------------------
// C. the path service survives (and so do the grid and graph objects).
// ----------------------------------------------------------------------------
TEST(NavRegionRefreshTest, C_PathServiceSurvivesARegionalRefresh) {
    RegionWorld w({0, kFarChunkX});
    NPCManager npc;
    npc.setChunkManager(&w.cm);
    npc.refreshNavRegion(kFarMin, kFarMax);
    PathService* service = npc.getPathService();
    NavGraph* graph = npc.getNavGraph();
    NavGrid* grid = npc.getNavGrid();
    AStarPathfinder* finder = npc.getPathfinder();
    ASSERT_NE(service, nullptr);

    npc.refreshNavRegion(kSiteMin, kSiteMax);
    std::printf("[ nav region C ] path service %s, graph %s, grid %s, pathfinder %s across the regional refresh\n",
                npc.getPathService() == service ? "same" : "REPLACED", npc.getNavGraph() == graph ? "same" : "REPLACED",
                npc.getNavGrid() == grid ? "same" : "REPLACED", npc.getPathfinder() == finder ? "same" : "REPLACED");
    EXPECT_EQ(npc.getPathService(), service);
    EXPECT_EQ(npc.getNavGraph(), graph);
    EXPECT_EQ(npc.getNavGrid(), grid);
    EXPECT_EQ(npc.getPathfinder(), finder);
    // The refresh took effect on those same objects.
    EXPECT_TRUE(graph->findPath(kWest, kEast, NavAgentProfile{}).found);

    // TEETH: the full rebuild is what replaces it.
    npc.buildNavGrid();
    std::printf("[ nav region C ] control - after buildNavGrid the graph is %s\n",
                npc.getNavGraph() == graph ? "same" : "replaced");
}
