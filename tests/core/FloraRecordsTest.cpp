// docs/TreeSystemPlan.md §3.3 / §3.4 (phase 3.2): plant records -- persisted form, the spatial index, and the record
// applied wherever a plant's life is computed (WorldGenerator::floraLifeOf, used by the stamp and the far tier).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <string>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraRecords.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRootR() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
constexpr int kCx0 = 255, kCx1 = 256, kCz0 = 3, kCz1 = 4;
struct World {
    WorldGenerator gen{WorldGenerator::GenerationType::Perlin, 7u};
    glm::ivec3 cLo{0}, cHi{0};
    World() {
        const std::string root = repoRootR();
        gen.loadBiomes(root + "/resources/biomes.json");
        gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
        float lo = std::numeric_limits<float>::max(), hi = -lo;
        for (int x = kCx0 * kChunkM; x < (kCx1 + 1) * kChunkM; ++x)
            for (int z = kCz0 * kChunkM; z < (kCz1 + 1) * kChunkM; ++z) {
                const float h = gen.sampleSurface(x, z).bedHeight;
                lo = std::min(lo, h); hi = std::max(hi, h);
            }
        cLo = {kCx0, int(std::floor((std::floor(lo) - 2) / 32.0f)), kCz0};
        cHi = {kCx1, int(std::floor((std::ceil(hi) + 30) / 32.0f)), kCz1};
    }
    /// a live forge TREE placement well inside the region (its record's subject)
    WorldGenerator::FloraPlacement tree() {
        for (const auto& p : gen.planFlora(kCx0 * kChunkM + 16, kCz0 * kChunkM + 16, (kCx1 + 1) * kChunkM - 17,
                                           (kCz1 + 1) * kChunkM - 17, 0)) {
            const FloraSpecies* s = gen.floraSpecies()->find(p.species);
            PlantLife l;
            if (s && s->form == GrowthForm::Tree && gen.floraLifeOf(p, l) && l.state == LifeState::Alive && l.age > 20)
                return p;
        }
        return {};
    }
    VoxelArea whole(const std::string& dir) {
        VoxelArea a = buildTerrainArea(gen, cLo * kChunkM, (cHi - cLo + 1) * kChunkM);
        stampFlora(a, gen, dir);
        return a;
    }
};
size_t differing(const VoxelArea& a, const VoxelArea& b) {
    size_t n = 0;
    for (size_t i = 0; i < a.grid.mat.size(); ++i) n += a.palette[a.grid.mat[i]] != b.palette[b.grid.mat[i]];
    return n;
}
FloraRecord recordOf(const WorldGenerator::FloraPlacement& p) {
    FloraRecord r;
    r.key = FloraRecordKey::generator(p.cellX, p.cellZ, p.layer);
    r.worldX = p.worldX;
    r.worldZ = p.worldZ;
    r.species = p.species;
    r.seed = p.cellSeed;
    r.age0 = p.age0;
    return r;
}
}  // namespace

TEST(FloraRecords, JsonRoundTripsAndRefusesMalformed) {
    FloraRecord r;
    r.key = FloraRecordKey::generator(-3, 7, 1);
    r.worldX = -40; r.worldZ = 90; r.species = "oak"; r.seed = 0xFFFFFFFFFFFF1234ull; r.generation = 2;
    r.age0 = 31.5; r.g0 = 4; r.rate = 0.5; r.tOffset = 12; r.state = "stunted"; r.stuntedAge = 30;
    r.notch = {true, 1.2, 0.7, 0.4}; r.severed = {5, 9}; r.removedLeafClusters = {3};
    FloraRecord b;
    std::string err;
    ASSERT_TRUE(FloraRecord::fromJson(nlohmann::json::parse(r.toJson().dump()), b, &err)) << err;
    EXPECT_EQ(b.toJson(), r.toJson());
    EXPECT_EQ(b.seed, r.seed) << "the 64-bit seed survives (stored as a string)";
    FloraRecord bad;
    EXPECT_FALSE(FloraRecord::fromJson(nlohmann::json::parse(R"({"key":[0,1,2,3],"x":0,"z":0,"seed":"1"})"), bad));
    EXPECT_FALSE(FloraRecord::fromJson(nlohmann::json::parse(
        R"({"key":[0,1,2,3],"x":0,"z":0,"species":"oak","seed":"1","state":"zombie"})"), bad));
    EXPECT_FALSE(FloraRecord::fromJson(nlohmann::json::parse(R"({"key":[0,1],"x":0,"z":0,"species":"oak","seed":"1"})"), bad));
}

TEST(FloraRecords, IndexQueriesByRectangle) {
    FloraRecordIndex idx;
    for (int i = 0; i < 50; ++i) {
        FloraRecord r;
        r.key = FloraRecordKey::generator(i, -i, 0);
        r.worldX = i * 13 - 300;
        r.worldZ = -i * 7 + 100;
        r.species = "oak";
        idx.upsert(r);
    }
    size_t brute = 0;
    for (const auto& [k, r] : idx.all()) brute += r.worldX >= -100 && r.worldX <= 200 && r.worldZ >= -150 && r.worldZ <= 60;
    EXPECT_EQ(idx.query(-100, -150, 200, 60).size(), brute);
    EXPECT_GT(brute, 5u);
    EXPECT_TRUE(idx.erase(FloraRecordKey::generator(20, -20, 0)));
    EXPECT_EQ(idx.find(FloraRecordKey::generator(20, -20, 0)), nullptr);
    EXPECT_EQ(idx.size(), 49u);
}

TEST(FloraRecords, TheRecordDecidesThePlantsLife) {
    World w;
    const auto p = w.tree();
    ASSERT_FALSE(p.species.empty()) << "no live forge tree in the region";
    PlantLife implicit;
    ASSERT_TRUE(w.gen.floraLifeOf(p, implicit));
    auto withRecord = [&](const FloraRecord& r, double G) {
        auto idx = std::make_shared<FloraRecordIndex>();
        idx->upsert(r);
        w.gen.setFloraRecords(idx);
        w.gen.setFloraGrowthG(G);
        PlantLife l;
        EXPECT_TRUE(w.gen.floraLifeOf(p, l));
        w.gen.setFloraRecords(nullptr);
        w.gen.setFloraGrowthG(0);
        return l;
    };
    FloraRecord dead = recordOf(p);
    dead.state = "dead"; dead.tDeath = -20; dead.deathCause = "test";   // dead 20 years before G = 0
    const PlantLife d = withRecord(dead, 0);
    EXPECT_NE(d.state, LifeState::Alive) << "an explicit death in the record";
    EXPECT_GT(d.decayStage, 0);
    FloraRecord pinned = recordOf(p);
    pinned.pinned = true;
    EXPECT_DOUBLE_EQ(withRecord(pinned, 60).age, implicit.age) << "pinned: G moves, the age does not";
    FloraRecord ahead = recordOf(p);
    ahead.tOffset = 15;
    EXPECT_NEAR(withRecord(ahead, 0).age, std::min(implicit.age + 15, w.gen.floraSpecies()->find(p.species)->maxLifespanYr), 1e-6)
        << "a regional advance (tOffset) ages only its plant";
    std::printf("[records] %s at (%d,%d): implicit age %.1f, dead record -> %s decay %d\n", p.species.c_str(), p.worldX,
                p.worldZ, implicit.age, lifeStateName(d.state), d.decayStage);
}

TEST(FloraRecords, RecordsAndPlacedPlantsStampAndChunksStillEqualTheWhole) {
    World w;
    const std::string dir = repoRootR() + "/resources/templates_g8/nature";
    const auto p = w.tree();
    ASSERT_FALSE(p.species.empty());
    const VoxelArea plain = w.whole(dir);
    auto idx = std::make_shared<FloraRecordIndex>();
    FloraRecord dead = recordOf(p);
    dead.state = "dead"; dead.tDeath = -40; dead.deathCause = "test";
    idx->upsert(dead);
    // a placed oak at a column of the region (age 80)
    FloraRecord placed;
    const int px = kCx0 * kChunkM + 31, pz = kCz0 * kChunkM + 33;   // straddles the chunk border at x = 256 * 32
    placed.key = FloraRecordKey::placedAt(px, pz);
    placed.worldX = px; placed.worldZ = pz; placed.species = "oak"; placed.seed = 77; placed.age0 = 80; placed.placed = true;
    idx->upsert(placed);
    w.gen.setFloraRecords(idx);
    bool sawPlaced = false;
    for (const auto& q : w.gen.planFlora(px - 2, pz - 2, px + 2, pz + 2, 0)) sawPlaced |= q.placed && q.species == "oak";
    EXPECT_TRUE(sawPlaced) << "a placed plant is part of the plan";
    const VoxelArea rec = w.whole(dir);
    const size_t diff = differing(plain, rec);
    std::printf("[records] voxels changed by a dead record + a placed oak: %zu\n", diff);
    EXPECT_GT(diff, 500u);
    // chunk by chunk == whole, records present
    const int n = kChunkM * kVoxelsPerM;
    size_t bad = 0;
    forEachRegionChunk(w.gen, w.cLo, w.cHi, &dir, [&](const RegionChunk& rc, const std::vector<std::string>& pal) {
        const glm::ivec3 off = (rc.chunk - w.cLo) * n;
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z)
                    if (rec.palette[rec.grid.mat[rec.grid.idx(off + glm::ivec3(x, y, z))]] != pal[rc.grid.mat[rc.grid.idx({x, y, z})]])
                        ++bad;
    }, nullptr, 4);
    EXPECT_EQ(bad, 0u);
}

// Persistence: records round-trip through the world.db table flora_plants (an in-memory database).
#include "core/WorldStorage.h"
TEST(FloraRecords, PersistThroughTheFloraPlantsTable) {
    Phyxel::WorldStorage ws(":memory:");
    ASSERT_TRUE(ws.initialize());
    FloraRecordIndex idx;
    for (int i = 0; i < 5; ++i) {
        FloraRecord r;
        r.key = i % 2 ? FloraRecordKey::placedAt(i * 10, -i) : FloraRecordKey::generator(i, i + 1, 0);
        r.placed = r.key.placed;
        r.worldX = i * 10; r.worldZ = -i; r.species = "birch"; r.seed = 1000 + i; r.age0 = 5.0 * i;
        if (i == 3) { r.state = "dead"; r.tDeath = 12; r.deathCause = "chop"; }
        idx.upsert(r);
        ASSERT_TRUE(ws.saveFloraRecord(r.key.placed, r.key.a, r.key.b, r.key.c, r.toJson().dump()));
    }
    ASSERT_TRUE(ws.deleteFloraRecord(0, 2, 3, 0));
    idx.erase(FloraRecordKey::generator(2, 3, 0));
    const auto rows = ws.loadFloraRecords();
    ASSERT_EQ(rows.size(), idx.size());
    FloraRecordIndex back;
    for (const auto& s : rows) {
        FloraRecord r;
        ASSERT_TRUE(FloraRecord::fromJson(nlohmann::json::parse(s), r));
        back.upsert(r);
    }
    for (const auto& [k, r] : idx.all()) {
        const FloraRecord* b = back.find(k);
        ASSERT_NE(b, nullptr);
        EXPECT_EQ(b->toJson(), r.toJson());
    }
}

// §7.1 (d): two generator copies on two threads produce identical plants -- a region stamped concurrently by two
// copies (records + G set) equals, voxel for voxel. A guard: the plant cache, the skeleton cache and the record
// snapshot are shared between copies (no red: it never diverged; written to catch a future data race).
#include <thread>
TEST(FloraRecords, TwoGeneratorCopiesOnTwoThreadsStampIdentically) {
    World w;
    const std::string dir = repoRootR() + "/resources/templates_g8/nature";
    auto idx = std::make_shared<FloraRecordIndex>();
    const auto p = w.tree();
    ASSERT_FALSE(p.species.empty());
    FloraRecord r = recordOf(p);
    r.tOffset = 30;
    idx->upsert(r);
    w.gen.setFloraRecords(idx);
    w.gen.setFloraGrowthG(25.0);
    WorldGenerator a = w.gen, b = w.gen;
    VoxelArea va, vb;
    std::thread ta([&] { va = buildTerrainArea(a, w.cLo * kChunkM, (w.cHi - w.cLo + 1) * kChunkM); stampFlora(va, a, dir); });
    std::thread tb([&] { vb = buildTerrainArea(b, w.cLo * kChunkM, (w.cHi - w.cLo + 1) * kChunkM); stampFlora(vb, b, dir); });
    ta.join();
    tb.join();
    ASSERT_EQ(va.grid.mat.size(), vb.grid.mat.size());
    EXPECT_EQ(differing(va, vb), 0u);
}

// audit 6 B2: a plant HELD by a character keeps what it SHOWS across consecutive re-stamps -- the second job (whose
// applied state already moved to the first job's new G) must not hold it at that newer state.
TEST(FloraRecords, AHeldPlantKeepsWhatItShowsAcrossTwoReStamps) {
    FloraHoldRequest q;
    q.key = FloraRecordKey::generator(5, 7, 0);
    q.implicit.key = q.key; q.implicit.worldX = 40; q.implicit.worldZ = 56; q.implicit.species = "oak";
    q.implicit.seed = 99; q.implicit.age0 = 20;
    FloraHoldRequest placed;
    placed.placed = true;
    placed.key = FloraRecordKey::placedAt(12, 12);
    placed.implicit.key = placed.key; placed.implicit.worldX = 12; placed.implicit.worldZ = 12; placed.implicit.species = "oak";
    FloraRecordIndex newRecs;   // the new state: the placed oak exists now
    FloraRecord pr = placed.implicit;
    pr.placed = true; pr.age0 = 50;
    newRecs.upsert(pr);
    // job 1: shown G 0 -> new G 10
    std::map<FloraRecordKey, FloraHeld> held1;
    auto r1 = floraHoldPlants(&newRecs, 10.0, {q, placed}, nullptr, 0.0, {}, held1);
    const FloraRecord* a1 = r1->find(q.key);
    ASSERT_NE(a1, nullptr);
    const double T1 = 10.0 + a1->tOffset;
    // job 2: the applied state moved to G 10 (job 1 finished), new G 20; the oak is still blocked
    std::map<FloraRecordKey, FloraHeld> held2;
    auto r2 = floraHoldPlants(&newRecs, 20.0, {q, placed}, nullptr, 10.0, held1, held2);
    const FloraRecord* a2 = r2->find(q.key);
    ASSERT_NE(a2, nullptr);
    const double T2 = 20.0 + a2->tOffset;
    std::printf("[held] job 1 shows T %.1f, job 2 shows T %.1f (both must be the original 0); placed oak present: %d / %d\n",
                T1, T2, int(r1->find(placed.key) != nullptr), int(r2->find(placed.key) != nullptr));
    EXPECT_DOUBLE_EQ(T1, 0.0);
    EXPECT_DOUBLE_EQ(T2, 0.0) << "the second hold keeps what the plant SHOWS, not the newest applied state";
    EXPECT_EQ(r1->find(placed.key), nullptr) << "a held new placed plant is not there";
    EXPECT_EQ(r2->find(placed.key), nullptr);
    EXPECT_EQ(held2.size(), 2u);
}
