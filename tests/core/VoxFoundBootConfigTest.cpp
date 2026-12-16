// docs/archive/VoxFoundMerge.md step 4: the switched boot reads a project's game.json world block the way main does.
#include <gtest/gtest.h>
#include "core/voxfound/BootConfig.h"

using Phyxel::Core::VoxFound::bootFloraOn;
using Phyxel::Core::VoxFound::defaultBootWorldConfig;

TEST(VoxFoundBootConfig, FloraAbsentOrBoolMatchesMain) {
    EXPECT_TRUE(bootFloraOn(nlohmann::json::object()));
    EXPECT_TRUE(bootFloraOn(nlohmann::json{{"flora", true}}));
    EXPECT_FALSE(bootFloraOn(nlohmann::json{{"flora", false}}));
}

// DenseForestPerf's game.json: "flora": {"spacing":3,"density":0.95}. Main ignores the key (flora on); the boot
// threw type_error.302 on it.
TEST(VoxFoundBootConfig, FloraObjectMeansOnAndNeverThrows) {
    const nlohmann::json w = nlohmann::json::parse(R"({"type":"Perlin","seed":88842,"streaming":true,
        "flora":{"spacing":3,"density":0.95}})");
    bool on = false;
    EXPECT_NO_THROW(on = bootFloraOn(w));
    EXPECT_TRUE(on);
}

TEST(VoxFoundBootConfig, FixedAuthoredWorldUsesItsExactChunkRegion) {
    const nlohmann::json w = {{"type", "flat"}, {"streaming", false},
                              {"from", {{"x", 0}, {"y", 0}, {"z", 0}}},
                              {"to", {{"x", 2}, {"y", 1}, {"z", 5}}}};
    const auto boot = defaultBootWorldConfig(w);
    EXPECT_EQ(boot["type"], "Flat");
    EXPECT_FALSE(boot["voxfound"]["stream"].get<bool>());
    EXPECT_EQ(boot["voxfound"]["region"]["from"], w["from"]);
    EXPECT_EQ(boot["voxfound"]["region"]["to"], w["to"]);
}

TEST(VoxFoundBootConfig, StreamingWorldKeepsCameraCentredResidencyWindow) {
    const nlohmann::json w = {{"type", "perlin"}, {"streaming", true},
                              {"from", {0, 0, 0}}, {"to", {2, 1, 5}}};
    const auto boot = defaultBootWorldConfig(w);
    EXPECT_TRUE(boot["voxfound"]["stream"].get<bool>());
    EXPECT_FALSE(boot["voxfound"].contains("region"));
    EXPECT_EQ(boot["voxfound"]["size"], nlohmann::json({4, 2, 4}));
}

// docs/archive/VoxFoundMerge.md step 4, miss 2: a project folder with engine.json + worlds/ and NO game.json (AxeChopTest,
// DamageLab, GrassLookLab) is opened by main from its DB; the switched boot must read it as the DB-only world (an
// empty definition), not skip the boot. A folder with neither is no project: no boot.
#include "core/voxfound/BootConfig.h"
#include <filesystem>
#include <fstream>
using Phyxel::Core::VoxFound::readBootGameDefinition;

namespace {
std::filesystem::path freshDir(const char* name) {
    auto d = std::filesystem::temp_directory_path() / name;
    std::filesystem::remove_all(d);
    std::filesystem::create_directories(d);
    return d;
}
}  // namespace

TEST(VoxFoundBootConfig, NoGameJsonWithWorldsIsTheDbOnlyWorld) {
    const auto d = freshDir("phyxel_bootcfg_dbonly");
    std::filesystem::create_directories(d / "worlds");
    std::ofstream(d / "worlds" / "default.db") << "";
    const nlohmann::json g = readBootGameDefinition(d / "game.json");
    ASSERT_TRUE(g.is_object()) << g.dump();
    EXPECT_TRUE(g.empty());   // no "world": the DB-only rule (source world_db)
    std::filesystem::remove_all(d);
}

TEST(VoxFoundBootConfig, NoGameJsonNoWorldsIsNoBoot) {
    const auto d = freshDir("phyxel_bootcfg_empty");
    EXPECT_TRUE(readBootGameDefinition(d / "game.json").is_null());
    std::filesystem::remove_all(d);
}

TEST(VoxFoundBootConfig, GameJsonWithBomParses) {
    const auto d = freshDir("phyxel_bootcfg_bom");
    std::ofstream(d / "game.json", std::ios::binary) << "\xEF\xBB\xBF{\"world\":{\"type\":\"Perlin\"}}";
    const nlohmann::json g = readBootGameDefinition(d / "game.json");
    EXPECT_EQ(g["world"]["type"], "Perlin");
    std::filesystem::remove_all(d);
}
