// game.json "render" (character shadow / cull / LOD distances): validate_game_definition refuses a distance that is
// not a number >= 0 metres (feedback EndarSpire2 2026-12-27: 35 rigs = 1337 shadow draws, no project control).
#include <gtest/gtest.h>
#include "core/GameDefinitionLoader.h"

using Phyxel::Core::GameDefinitionLoader;

TEST(RenderSettingsValidation, GoodDistancesPassAndBadOnesAreRefusedWithTheKey) {
    EXPECT_TRUE(GameDefinitionLoader::validate({{"render", {{"characterShadowDistance", 25}, {"characterCullDistance", 120}}}}).first);
    auto r = GameDefinitionLoader::validate({{"render", {{"characterShadowDistance", -1}}}});
    EXPECT_FALSE(r.first);
    EXPECT_NE(r.second.find("characterShadowDistance"), std::string::npos);
    r = GameDefinitionLoader::validate({{"render", {{"characterCullDistance", "far"}}}});
    EXPECT_FALSE(r.first);
    EXPECT_FALSE(GameDefinitionLoader::validate({{"render", 5}}).first);
}
