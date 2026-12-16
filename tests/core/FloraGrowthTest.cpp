// docs/TreeSystemPlan.md §3.4 (phase 3): the persistent growth counter G and its three modes.
#include <gtest/gtest.h>

#include <cmath>

#include "core/voxfound/FloraGrowth.h"

using namespace Phyxel::Core::VoxFound;

TEST(FloraGrowth, FrozenMovesOnlyOnAnExplicitAdvance) {
    FloraGrowthClock c;
    c.setParams({"frozen", 1.0, 3650});
    c.observeDay(0);
    c.observeDay(500);
    EXPECT_EQ(c.G(), 0.0) << "frozen: days never move G";
    const auto s = c.advance(12.5);
    EXPECT_TRUE(s.changed);
    EXPECT_DOUBLE_EQ(c.G(), 12.5);
    EXPECT_EQ(c.tick(), 1u);
}

TEST(FloraGrowth, ClockCountsOnlyNewDaysAboveTheHighWaterMark) {
    FloraGrowthClock c;
    c.setParams({"clock", 0.5, 3650});
    EXPECT_FALSE(c.observeDay(10).changed) << "the first observation sets the mark, counts nothing";
    c.observeDay(14);   // +4 days
    EXPECT_DOUBLE_EQ(c.G(), 2.0);
    c.observeDay(12);   // wound back: nothing
    c.observeDay(14);   // replayed: nothing
    EXPECT_DOUBLE_EQ(c.G(), 2.0) << "winding back and replaying never counts twice";
    c.observeDay(15);
    EXPECT_DOUBLE_EQ(c.G(), 2.5);
    EXPECT_EQ(c.dayMark(), 15);
}

TEST(FloraGrowth, ClockClampsABigJump) {
    FloraGrowthClock c;
    c.setParams({"clock", 1.0, 100});
    c.observeDay(0);
    const auto s = c.observeDay(1000);
    EXPECT_EQ(s.daysCounted, 100);
    EXPECT_EQ(s.daysClamped, 900);
    EXPECT_DOUBLE_EQ(c.G(), 100.0);
    EXPECT_EQ(c.dayMark(), 1000) << "the mark moves to the observed day: the dropped days are gone, not owed";
}

TEST(FloraGrowth, ScriptedMovesOnlyOnAdvanceAndAdvanceIsClamped) {
    FloraGrowthClock c;
    c.setParams({"scripted", 1.0, 3650});
    c.observeDay(0);
    c.observeDay(40);
    EXPECT_EQ(c.G(), 0.0);
    c.advance(-5);
    EXPECT_EQ(c.G(), 0.0) << "a negative advance would make plants younger than their damage";
    c.advance(1e9);
    EXPECT_DOUBLE_EQ(c.G(), FloraGrowthClock::kMaxAdvanceYears);
}

TEST(FloraGrowth, ParamsAreClamped) {
    FloraGrowthClock c;
    c.setParams({"clock", -3.0, 0});
    EXPECT_EQ(c.params().yearsPerDay, 0.0);
    EXPECT_EQ(c.params().maxDaysPerStep, 1);
}

TEST(FloraGrowth, PersistsAndRestores) {
    FloraGrowthClock a;
    a.setParams({"clock", 2.0, 3650});
    a.observeDay(5);
    a.observeDay(8);
    a.advance(1.5);
    FloraGrowthClock b;
    ASSERT_TRUE(b.fromJson(a.toJson()));
    EXPECT_DOUBLE_EQ(b.G(), a.G());
    EXPECT_EQ(b.dayMark(), 8);
    EXPECT_TRUE(b.hasDayMark());
    EXPECT_EQ(b.tick(), a.tick());
    b.setParams({"clock", 2.0, 3650});
    b.observeDay(8);
    EXPECT_DOUBLE_EQ(b.G(), a.G()) << "the restored mark: day 8 again counts nothing";
    FloraGrowthClock m;
    EXPECT_FALSE(m.fromJson("{not json"));
    EXPECT_FALSE(m.fromJson("{\"G\": \"x\"}"));
    EXPECT_EQ(m.G(), 0.0);
}

// The stamp reads G: a region stamped at G = 120 years differs from G = 0 (the plants are older), and at G = 120 the
// region generated chunk by chunk still equals the region generated whole (§7.1: time never makes chunks visible).
#include <filesystem>
#include <limits>
#include <string>
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/StorageLab.h"
namespace {
std::string repoRootG() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
}  // namespace
TEST(FloraGrowth, StampsAtTheGrowthCounterAndChunksStillEqualTheWhole) {
    using namespace Phyxel;
    const std::string root = repoRootG();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraForgeV2());
    const int cx0 = 255, cx1 = 256, cz0 = 3, cz1 = 4;
    float lo = std::numeric_limits<float>::max(), hi = -lo;
    for (int x = cx0 * kChunkM; x < (cx1 + 1) * kChunkM; ++x)
        for (int z = cz0 * kChunkM; z < (cz1 + 1) * kChunkM; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
    const glm::ivec3 cLo(cx0, int(std::floor((std::floor(lo) - 2) / 32.0f)), cz0);
    const glm::ivec3 cHi(cx1, int(std::floor((std::ceil(hi) + 30) / 32.0f)), cz1);
    auto whole = [&](double G) {
        gen.setFloraGrowthG(G);
        VoxelArea a = buildTerrainArea(gen, cLo * kChunkM, (cHi - cLo + 1) * kChunkM);
        stampFlora(a, gen, dir);
        return a;
    };
    const VoxelArea at0 = whole(0.0), at120 = whole(120.0);
    size_t differ = 0;
    for (size_t i = 0; i < at0.grid.mat.size(); ++i)
        if (at0.palette[at0.grid.mat[i]] != at120.palette[at120.grid.mat[i]]) ++differ;
    std::printf("[growth] voxels differing between G = 0 and G = 120: %zu\n", differ);
    EXPECT_GT(differ, 1000u) << "the stamp must read G (plants 120 years older)";
    // at G = 120, chunk by chunk == whole
    gen.setFloraGrowthG(120.0);
    const int n = kChunkM * kVoxelsPerM;
    size_t bad = 0;
    forEachRegionChunk(gen, cLo, cHi, &dir, [&](const RegionChunk& rc, const std::vector<std::string>& pal) {
        const glm::ivec3 off = (rc.chunk - cLo) * n;
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z)
                    if (at120.palette[at120.grid.mat[at120.grid.idx(off + glm::ivec3(x, y, z))]] !=
                        pal[rc.grid.mat[rc.grid.idx({x, y, z})]]) ++bad;
    }, nullptr, 4);
    EXPECT_EQ(bad, 0u);
}

// audit 3 #10: the DayNightCycle day is not saved (it restarts at 1); a new session's first observation below the saved
// mark re-baselines the mark, so the new session's days count from its own day 1 (decision).
TEST(FloraGrowth, ANewSessionContinuesFromItsOwnDayOne) {
    FloraGrowthClock a;
    a.setParams({"clock", 1.0, 3650});
    a.observeDay(1);
    a.observeDay(30);   // a session that ended on day 30: G = 29
    FloraGrowthClock b;
    ASSERT_TRUE(b.fromJson(a.toJson()));
    b.setParams({"clock", 1.0, 3650});
    b.observeDay(1);    // the restarted DayNightCycle
    b.observeDay(11);
    EXPECT_DOUBLE_EQ(b.G(), 29.0 + 10.0) << "days 1-11 of the new session count (they were lost before)";
    b.observeDay(5);    // a wind-back inside the session never counts
    b.observeDay(11);
    EXPECT_DOUBLE_EQ(b.G(), 39.0);
}
