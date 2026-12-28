// Project localization contract (docs/Localization.md).
#include "core/Localization.h"
#include "ui/BitmapFont.h"
#include "ui/InventoryHud.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

using namespace Phyxel;
using Core::Localization;
namespace fs = std::filesystem;

namespace {

struct LocDirs {
    fs::path root, engine, project;
    LocDirs() {
        root = fs::temp_directory_path() / ("phyxel_loc_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
                                            "_" + ::testing::UnitTest::GetInstance()->current_test_info()->name());
        fs::remove_all(root);
        engine = root / "engine";
        project = root / "project";
        fs::create_directories(engine / "locale");
        fs::create_directories(project / "locale");
    }
    ~LocDirs() {
        std::error_code ec;
        fs::remove_all(root, ec);
    }
    static void write(const fs::path& p, const std::string& s) {
        std::ofstream o(p, std::ios::binary);
        o << s;
    }
};

class LocalizationTest : public ::testing::Test {
protected:
    void SetUp() override { Localization::instance().reset(); }
    void TearDown() override { Localization::instance().reset(); }
};

}  // namespace

TEST_F(LocalizationTest, KeyResolvesThroughLocaleThenFallbackThenDefault) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json",
                   R"({"name":"English","strings":{"menu.new":"New Game","menu.quit":"Quit","only.en":"English only"}})");
    LocDirs::write(d.project / "locale" / "de.json", R"({"name":"Deutsch","strings":{"menu.new":"Neues Spiel"}})");
    auto& L = Localization::instance();
    EXPECT_TRUE(L.configure({{"default", "en"}, {"locale", "de"}}, d.engine.string(), d.project.string()).empty());
    EXPECT_EQ(L.locale(), "de");
    EXPECT_EQ(L.resolve("@menu.new"), "Neues Spiel");
    EXPECT_EQ(L.resolve("@only.en"), "English only");  // falls back to the default
    EXPECT_EQ(L.resolve("Plain text"), "Plain text");
    EXPECT_EQ(L.resolve("@@menu.new"), "@menu.new");    // escaped literal
    EXPECT_TRUE(L.setLocale("en"));
    EXPECT_EQ(L.resolve("@menu.new"), "New Game");
}

TEST_F(LocalizationTest, AMissingKeyStaysVisibleAndIsReported) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json", R"({"menu.new":"New Game"})");  // flat form
    auto& L = Localization::instance();
    L.configure(nlohmann::json::object(), d.engine.string(), d.project.string());
    EXPECT_EQ(L.resolve("@menu.new"), "New Game");
    EXPECT_EQ(L.resolve("@menu.typo"), "@menu.typo");
    const auto info = L.describe();
    ASSERT_EQ(info["missing_at_runtime"].size(), 1u);
    EXPECT_EQ(info["missing_at_runtime"][0], "menu.typo");
}

TEST_F(LocalizationTest, ProjectCatalogOverridesTheEngineKeyByKey) {
    LocDirs d;
    LocDirs::write(d.engine / "locale" / "en.json", R"({"strings":{"ui.close":"Close","ui.ok":"OK"}})");
    LocDirs::write(d.project / "locale" / "en.json", R"({"strings":{"ui.close":"Dismiss"}})");
    auto& L = Localization::instance();
    L.configure(nlohmann::json::object(), d.engine.string(), d.project.string());
    EXPECT_EQ(L.resolve("@ui.close"), "Dismiss");
    EXPECT_EQ(L.resolve("@ui.ok"), "OK");
}

TEST_F(LocalizationTest, InlineKeysResolveOnlyWhenACatalogHasThem) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json", R"({"npc.bob":"Bob","npc.bob.title":"the Smith"})");
    auto& L = Localization::instance();
    L.configure(nlohmann::json::object(), d.engine.string(), d.project.string());
    EXPECT_EQ(L.resolve("Talk to @npc.bob."), "Talk to Bob.");           // trailing sentence dot is not the key
    EXPECT_EQ(L.resolve("@npc.bob, @npc.bob.title"), "Bob, the Smith");
    EXPECT_EQ(L.resolve("mail me at someone@example"), "mail me at someone@example");
    EXPECT_EQ(L.resolve("price: 5 @@ each"), "price: 5 @ each");
}

TEST_F(LocalizationTest, PseudoLocalePadsCatalogStringsTo135Percent) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json", R"({"menu.new":"New Game"})");
    auto& L = Localization::instance();
    L.configure(nlohmann::json::object(), d.engine.string(), d.project.string());
    ASSERT_TRUE(L.setLocale(Localization::kPseudoLocale));
    const std::string p = L.resolve("@menu.new");
    EXPECT_EQ(p.front(), '[');
    EXPECT_EQ(p.back(), ']');
    EXPECT_EQ(p.size(), 2u + 11u);  // "New Game" (8) padded to ceil(8 * 1.35) = 11
    EXPECT_EQ(L.resolve("Literal"), "Literal");  // not from a catalog: left alone, so it stands out
    EXPECT_EQ(Localization::pseudoExpand("ab\ncd"), "[ab~]\n[cd~]");
}

TEST_F(LocalizationTest, AnUnknownLocaleIsRefusedWithTheIdsThereAre) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json", R"({"a.b":"x"})");
    auto& L = Localization::instance();
    L.configure(nlohmann::json::object(), d.engine.string(), d.project.string());
    std::string err;
    EXPECT_FALSE(L.setLocale("fr", &err));
    EXPECT_NE(err.find("en"), std::string::npos);
    EXPECT_NE(err.find("pseudo"), std::string::npos);
    EXPECT_EQ(L.locale(), "en");
    const auto warn = L.configure({{"locale", "fr"}}, d.engine.string(), d.project.string());
    ASSERT_EQ(warn.size(), 1u);
    EXPECT_NE(warn[0].find("'fr' has no catalog"), std::string::npos);
}

TEST_F(LocalizationTest, ARuntimeChoiceSurvivesASceneReconfigure) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json", R"({"a.b":"x"})");
    LocDirs::write(d.project / "locale" / "de.json", R"({"a.b":"y"})");
    auto& L = Localization::instance();
    L.configure({{"locale", "en"}}, d.engine.string(), d.project.string());
    ASSERT_TRUE(L.setLocale("de"));
    L.configure({{"locale", "en"}}, d.engine.string(), d.project.string());
    EXPECT_EQ(L.locale(), "de");
}

TEST_F(LocalizationTest, AuditNamesKeysNoCatalogHasAndPerLocaleGaps) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json", R"({"menu.new":"New","menu.quit":"Quit"})");
    LocDirs::write(d.project / "locale" / "de.json", R"({"menu.new":"Neu"})");
    const nlohmann::json def = {{"name", "@menu.new"},
                                {"npcs", {{{"name", "@npc.missing"}}, {{"dialogue", "@menu.quit"}}}}};
    const auto w = Localization::auditDefinition(def, d.engine.string(), d.project.string());
    ASSERT_EQ(w.size(), 2u);
    EXPECT_NE(w[0].find("npc.missing"), std::string::npos);
    EXPECT_NE(w[1].find("'de' lacks 2 of the 3"), std::string::npos);
    // No "@key" strings and no block: nothing to say.
    EXPECT_TRUE(Localization::auditDefinition({{"name", "Plain"}}, d.engine.string(), d.project.string()).empty());
}

TEST_F(LocalizationTest, Utf8DecodesOneCodepointPerCharacter) {
    const std::string s = "Gr\xC3\xBC\xC3\x9F" "e \xD0\x9F";  // "Grüße П"
    std::vector<uint32_t> cps;
    for (size_t i = 0; i < s.size();) cps.push_back(UI::BitmapFont::nextCodepoint(s, i));
    ASSERT_EQ(cps.size(), 7u);
    EXPECT_EQ(cps[2], 0xFCu);
    EXPECT_EQ(cps[3], 0xDFu);
    EXPECT_EQ(cps[6], 0x41Fu);
    size_t i = 0;
    const std::string bad = "\xC3";
    EXPECT_EQ(UI::BitmapFont::nextCodepoint(bad, i), 0xFFFDu);
    EXPECT_EQ(i, 1u);
}

TEST_F(LocalizationTest, SlotCaptionsAbbreviateTheTranslatedNameWithoutSplittingACharacter) {
    LocDirs d;
    LocDirs::write(d.project / "locale" / "en.json", R"({"item.cell":"Energiezelle Überladen"})");
    Localization::instance().configure(nlohmann::json::object(), d.engine.string(), d.project.string());
    const std::string c = UI::inventorySlotCaption("@item.cell", 1);
    EXPECT_EQ(c, "Energi\xC3\x9C");  // first word + the initial "U-umlaut" of the second, never a split character
    const std::string u = UI::inventorySlotCaption("\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C", 1);
    EXPECT_EQ(u, "\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C\xC3\x9C.");  // 6 whole "Ü" + "."
}
