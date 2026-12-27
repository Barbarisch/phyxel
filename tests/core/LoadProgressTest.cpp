// LoadProgress (feedback 2026-12-26 skytest): what a game-definition load is doing, readable while the loop is busy.
#include "core/LoadProgress.h"

#include <gtest/gtest.h>

using Phyxel::Core::LoadProgress;

TEST(LoadProgress, ReportsPhaseCountAndItemWhileActiveAndTheLastLoadAfter) {
    auto& p = LoadProgress::instance();
    p.begin("Skyrim Intro");
    p.phase("structures", 203);
    p.item("template helgen_tile_3_1_7", 41);
    const auto j = p.json();
    EXPECT_TRUE(j.value("active", false));
    EXPECT_EQ(j.value("definition", ""), "Skyrim Intro");
    EXPECT_EQ(j.value("phase", ""), "structures");
    EXPECT_EQ(j.value("done", 0), 41);
    EXPECT_EQ(j.value("total", 0), 203);
    EXPECT_EQ(j.value("item", ""), "template helgen_tile_3_1_7");
    EXPECT_GE(j.value("item_ms", -1.0), 0.0);
    p.end();
    const auto k = p.json();
    EXPECT_FALSE(k.value("active", true));
    ASSERT_TRUE(k.contains("last"));
    EXPECT_EQ(k["last"].value("definition", ""), "Skyrim Intro");
    EXPECT_FALSE(k.contains("item"));
}

TEST(LoadProgress, ANewPhaseResetsTheCountAndItem) {
    auto& p = LoadProgress::instance();
    p.begin("g");
    p.phase("structures", 5);
    p.item("fill", 4);
    p.phase("npcs", 2);
    const auto j = p.json();
    EXPECT_EQ(j.value("phase", ""), "npcs");
    EXPECT_EQ(j.value("done", 9), 0);
    EXPECT_EQ(j.value("total", 0), 2);
    EXPECT_EQ(j.value("item", "x"), "");
    p.end();
}
