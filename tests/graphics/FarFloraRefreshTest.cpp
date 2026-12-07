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
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraRecords.h"
#include "core/voxfound/FloraSpecies.h"
#include "graphics/FarTerrainManager.h"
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

// audit 5 B2: the far tier's flora state belongs to ONE world -- after unconfigure (a scene change) it is gone, so the
// next world's far trees are never planned at the last world's G with its placed plants.
TEST(FarFloraRefresh, TheFloraStateDoesNotOutliveItsWorld) {
    const std::string root = repoRootFr();
    ASSERT_FALSE(root.empty());
    FarTerrainManager mgr(VK_NULL_HANDLE, VK_NULL_HANDLE);   // no tile is uploaded: no Vulkan call is made
    auto rec = std::make_shared<FloraRecordIndex>();
    mgr.setFloraState(60.0, rec);
    auto g = makeGen(root);
    mgr.configure(*g);
    EXPECT_TRUE(mgr.floraStateSet());
    mgr.unconfigure();
    std::printf("[far state] after unconfigure: state set %d, epoch %llu\n", int(mgr.floraStateSet()),
                (unsigned long long)mgr.floraEpoch());
    EXPECT_FALSE(mgr.floraStateSet()) << "a scene change drops the last world's G / records";
}

// audit 5 #6: §3.2's stage-6 rule far away -- a notched dead tree is a stump at its notch from decay stage 6, so the far
// tier draws no snag above it (a 1 m stump is under kFarFloraMinHeightM: no instance at all).
TEST(FarFloraRefresh, ANotchedDeadTreeIsAStumpFarAwayFromDecayStage6) {
    const std::string root = repoRootFr();
    ASSERT_FALSE(root.empty());
    auto gen = makeGen(root);
    const FloraSpeciesTable* table = gen->floraSpecies();
    ASSERT_NE(table, nullptr);
    auto rec = std::make_shared<FloraRecordIndex>();
    FloraRecord r;
    r.key = FloraRecordKey::placedAt(100, 100);
    r.worldX = 100; r.worldZ = 100; r.species = "oak"; r.seed = 77; r.age0 = 120; r.placed = true;
    r.state = "dead"; r.tDeath = 0; r.deathCause = "test";
    r.notch.has = true; r.notch.height = 1.0; r.notch.dir = 0; r.notch.fraction = 0.8;
    rec->upsert(r);
    gen->setFloraRecords(rec);
    WorldGenerator::FloraPlacement p;
    for (const auto& q : gen->planFlora(98, 98, 102, 102, 0)) if (q.placed) p = q;
    ASSERT_TRUE(p.placed);
    int checked = 0, tooTall = 0, sawSnagBefore6 = 0;
    for (double G = 0.0; G < 400.0; G += 0.5) {
        gen->setFloraGrowthG(G);
        PlantLife life;
        if (!gen->floraLifeOf(p, life) || life.generation != 0 || life.state != LifeState::Dead) continue;
        FarFloraSize fs;
        const bool any = farFloraSize(*table, gen->floraRegrowth(), p, fs, G, gen.get());
        if (life.decayStage < 6) { sawSnagBefore6 += any && fs.heightM > 2.0; continue; }
        ++checked;
        tooTall += any && fs.heightM > r.notch.height + 1e-6;
    }
    std::printf("[far notch] dead notched oak: %d G samples at decay >= 6, %d with a far instance above the notch; "
                "%d snag samples before stage 6\n", checked, tooTall, sawSnagBefore6);
    ASSERT_GT(checked, 0) << "the samples reach decay stage 6";
    EXPECT_GT(sawSnagBefore6, 0) << "control: before stage 6 the far snag stands";
    EXPECT_EQ(tooTall, 0) << "from stage 6 nothing stands above the notch, far away too";
}

// 4.10: stand-age overrides reach the far tier. A resident tile planned before an override over it re-plans its flora
// afresh (its kept plan holds the OLD planned ages) and must equal a tile built from scratch with the override; the
// kept plan, re-sized at the new state, would NOT (control: why a fresh plan is needed).
TEST(FarFloraRefresh, AStandAgeOverrideReplansTheTilesUnderIt) {
    const std::string root = repoRootFr();
    ASSERT_FALSE(root.empty());
    const auto resolver = [](const std::string&, int) -> uint16_t { return 0; };
    FarTerrainMesher mesher(makeGen(root), resolver);
    const FarTileKey key{1, 7, 4};
    const int step = 2;
    const FarTileMesh before = mesher.buildTile(key, step);
    ASSERT_TRUE(before.floraPlan);
    WorldRecipe::FloraStandAgeOverride o;
    o.x0 = before.originXZ.x; o.z0 = before.originXZ.y;
    o.x1 = before.originXZ.x + before.tileSize - 1; o.z1 = before.originXZ.y + before.tileSize - 1;
    o.minYears = 300; o.maxYears = 300;
    mesher.setFloraState(0.0, nullptr, 1, {o});
    const FarTileMesh fresh = mesher.rebuildTrees(key, step, before.treeYBias, nullptr);       // plan afresh
    const FarTileMesh kept = mesher.rebuildTrees(key, step, before.treeYBias, before.floraPlan); // the stale plan
    auto g = makeGen(root);
    WorldRecipe withStand;
    withStand.floraStandAgeOverrides = {o};
    g->setFloraStandAgeOverrides(withStand);
    FarTerrainMesher ref(std::move(g), resolver);
    const FarTileMesh want = ref.buildTile(key, step);
    const auto a = treesOf(before), b = treesOf(fresh), c = treesOf(kept), w = treesOf(want);
    std::printf("[far stand age] before %zu trees; with a 300-year override: fresh plan %zu (== from scratch %zu: %s); "
                "kept (stale) plan %zu (== from scratch: %s)\n", a.size(), b.size(), w.size(), b == w ? "yes" : "NO",
                c.size(), c == w ? "yes" : "no");
    EXPECT_NE(a, w) << "the override changes the tile's trees";
    EXPECT_EQ(b, w) << "a fresh re-plan equals a tile built with the override";
    EXPECT_NE(c, w) << "control: the kept plan is stale under a stand-age change";
}
