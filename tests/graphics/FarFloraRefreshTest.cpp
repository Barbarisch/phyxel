// docs/TreeSystemPlan.md phase 4 (far-bucket invalidation): when the flora state moves (G, the records), a RESIDENT far
// tile re-plans its trees from the generated plan it kept (FarTerrainMesher::rebuildTrees -- no terrain, no water) and
// the result must be exactly the trees a tile built from scratch at the new state carries. A placed plant (a record)
// appears in the re-plan without the tile being rebuilt.
//
// RED before phase 4: the far tier's generator never received G or the records (only the region generator did), so a
// far tile kept G = 0 forever.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraRecords.h"
#include "graphics/FarTerrainMesher.h"
#include "graphics/FarTerrainTypes.h"

using namespace Phyxel;
using namespace Phyxel::Graphics;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRootFr() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
using Tree = std::tuple<float, float, float, float, float, uint32_t, uint32_t>;
std::vector<Tree> treesOf(const FarTileMesh& m) {
    std::vector<Tree> v;
    for (const auto& t : m.trees) v.emplace_back(t.localX, t.localZ, t.worldY, t.height, t.canopyR, t.packed, t.bucket);
    std::sort(v.begin(), v.end());
    return v;
}
std::unique_ptr<WorldGenerator> makeGen(const std::string& root) {
    auto g = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 7u);
    EXPECT_TRUE(g->loadBiomes(root + "/resources/biomes.json"));
    g->applyRecipe(WorldRecipe::fromJson(g->makeRecipe().toJson()));
    return g;
}
}  // namespace

TEST(FarFloraRefresh, ResidentTilesReplanTheirTreesAtTheNewFloraState) {
    const std::string root = repoRootFr();
    ASSERT_FALSE(root.empty());
    const auto resolver = [](const std::string&, int) -> uint16_t { return 0; };
    FarTerrainMesher mesher(makeGen(root), resolver);
    ASSERT_TRUE(makeGen(root)->floraForgeV2());
    const FarTileKey key{1, 7, 4};   // a forested step-2 tile (FarFloraSize's set)
    const int step = 2;
    // resident at G = 0
    const FarTileMesh at0 = mesher.buildTile(key, step);
    ASSERT_TRUE(at0.floraPlan) << "a tile in tree range keeps its generated plan";
    ASSERT_GT(at0.trees.size(), 5u);
    // the world moves: G = 60 and a placed 120-year oak in the tile
    auto rec = std::make_shared<FloraRecordIndex>();
    FloraRecord placed;
    const int px = at0.originXZ.x + 37, pz = at0.originXZ.y + 51;
    placed.key = FloraRecordKey::placedAt(px, pz);
    placed.worldX = px; placed.worldZ = pz; placed.species = "oak"; placed.seed = 4242; placed.age0 = 120; placed.placed = true;
    rec->upsert(placed);
    mesher.setFloraState(60.0, rec, 1);
    const FarTileMesh replanned = mesher.rebuildTrees(key, step, at0.treeYBias, at0.floraPlan);
    // reference: a tile built from scratch by a mesher whose generator is at the new state
    auto g60 = makeGen(root);
    g60->setFloraGrowthG(60.0);
    g60->setFloraRecords(rec);
    FarTerrainMesher fresh(std::move(g60), resolver);
    const FarTileMesh want = fresh.buildTile(key, step);
    const auto a = treesOf(at0), b = treesOf(replanned), c = treesOf(want);
    size_t sameAs0 = 0;
    for (size_t i = 0; i < std::min(a.size(), b.size()); ++i) sameAs0 += a[i] == b[i];
    bool sawPlaced = false;
    for (const auto& t : replanned.trees)
        sawPlaced |= at0.originXZ.x + int(t.localX) == px && at0.originXZ.y + int(t.localZ) == pz;
    std::printf("[far refresh] G=0: %zu trees; re-planned at G=60 + a placed oak: %zu (%zu identical to G=0); "
                "from scratch at G=60: %zu; equal: %s; placed oak present: %s; epoch %llu\n",
                a.size(), b.size(), sameAs0, c.size(), b == c ? "yes" : "NO", sawPlaced ? "yes" : "NO",
                (unsigned long long)replanned.floraEpoch);
    EXPECT_TRUE(replanned.treesOnly);
    EXPECT_EQ(replanned.floraEpoch, 1u);
    EXPECT_NE(a, b) << "60 years change the far trees";
    EXPECT_EQ(b, c) << "a re-plan equals a tile built from scratch at the new state";
    EXPECT_TRUE(sawPlaced) << "a placed plant joins the re-plan";
    EXPECT_TRUE(replanned.vertices.empty()) << "trees only: no terrain rebuilt";
}
