// Scripted XP + manual level-up (EndarSpire2 2027-01-01): a story gate grants an exact XP amount with auto-level
// off, a HUD shows the pending level, and an ordinary button takes it. Shared by the editor and packaged games.
#include <gtest/gtest.h>

#include "core/CharacterProgression.h"
#include "core/ClassDefinition.h"
#include "core/PlayerProgression.h"
#include "core/GameDefinitionLoader.h"
#include "ui/HudDataContext.h"

using namespace Phyxel::Core;
namespace PP = Phyxel::Core::PlayerProgression;

namespace {
CharacterSheet fighter() {
    if (ClassRegistry::instance().count() == 0) ClassRegistry::instance().loadFromDirectory("resources/classes");
    CharacterSheet s;
    EXPECT_TRUE(PP::configure(s, nlohmann::json{{"class", "fighter"}, {"race", "human"}}));
    return s;
}
bool has(const PP::Events& ev, const std::string& name) {
    for (const auto& e : ev) if (e.first == name) return true;
    return false;
}
}  // namespace

TEST(PlayerProgressionTest, AwardWithAutoLevelOffLeavesTheLevelPendingUntilTaken) {
    CharacterSheet s = fighter();
    ASSERT_EQ(s.totalLevel(), 1);
    PP::Events ev;
    std::string err;
    ASSERT_TRUE(PP::runAction({{"type", "award_xp"}, {"amount", 1000}}, &s, /*autoLevel*/ false, &ev, &err, nullptr)) << err;
    EXPECT_EQ(s.experiencePoints, 1000);
    EXPECT_EQ(s.totalLevel(), 1);                     // not taken
    EXPECT_EQ(PP::pendingLevels(s), 2);               // 300 -> L2, 900 -> L3
    EXPECT_TRUE(has(ev, "player_xp_gained"));
    EXPECT_TRUE(has(ev, "player_level_pending"));
    EXPECT_FALSE(has(ev, "player_level_up"));

    ev.clear();
    ASSERT_TRUE(PP::runAction({{"type", "level_up_player"}}, &s, false, &ev, &err, nullptr)) << err;
    EXPECT_EQ(s.totalLevel(), 2);
    EXPECT_EQ(PP::pendingLevels(s), 1);
    EXPECT_TRUE(has(ev, "player_level_up"));
    ASSERT_TRUE(PP::levelUp(s, "", &ev, &err)) << err;
    EXPECT_EQ(s.totalLevel(), 3);
    EXPECT_FALSE(PP::levelUp(s, "", &ev, &err));      // none pending: refused, named
    EXPECT_NE(err.find("no level is pending"), std::string::npos);
}

TEST(PlayerProgressionTest, AutoLevelTakesEveryEarnedLevelAndSetXpIsExact) {
    CharacterSheet s = fighter();
    PP::Events ev;
    std::string err;
    ASSERT_TRUE(PP::setXp(s, 2700, /*autoLevel*/ true, &ev, &err)) << err;
    EXPECT_EQ(s.experiencePoints, 2700);
    EXPECT_EQ(s.totalLevel(), 4);
    EXPECT_EQ(PP::pendingLevels(s), 0);
}

TEST(PlayerProgressionTest, BadActionsAndMissingProgressionAreRefused) {
    CharacterSheet none;
    PP::Events ev;
    std::string err;
    bool handled = false;
    EXPECT_FALSE(PP::runAction({{"type", "award_xp"}, {"amount", 10}}, &none, true, &ev, &err, &handled));
    EXPECT_TRUE(handled);
    EXPECT_NE(err.find("no progression"), std::string::npos);
    CharacterSheet s = fighter();
    EXPECT_FALSE(PP::runAction({{"type", "award_xp"}, {"amount", -5}}, &s, true, &ev, &err, nullptr));
    EXPECT_FALSE(PP::runAction({{"type", "award_xp"}}, &s, true, &ev, &err, nullptr));
    EXPECT_FALSE(PP::runAction({{"type", "set_story_variable"}}, &s, true, &ev, &err, &handled));
    EXPECT_FALSE(handled);
}

TEST(PlayerProgressionTest, HudShowsPendingAndTheButtonTakesALevel) {
    CharacterSheet s = fighter();
    Phyxel::UI::HudDataContext hud;
    PP::Events seen;
    PP::publishHud(hud, [&] { return &s; }, [&](const PP::Events& ev) { seen = ev; });
    EXPECT_EQ(hud.resolveFloat("player.levelPending").value_or(-1), 0.0f);
    std::string err;
    ASSERT_TRUE(PP::awardXp(s, 300, false, nullptr, &err)) << err;
    EXPECT_EQ(hud.resolveFloat("player.levelPending").value_or(-1), 1.0f);
    auto h = hud.resolveAction("progression.level_up");
    ASSERT_TRUE(h.has_value());
    (*h)(Phyxel::UI::HudRecord{});
    EXPECT_EQ(s.totalLevel(), 2);
    EXPECT_EQ(hud.resolveFloat("player.level").value_or(-1), 2.0f);
    EXPECT_EQ(hud.resolveFloat("player.levelPending").value_or(-1), 0.0f);
    EXPECT_TRUE(has(seen, "player_level_up"));
}

// Feedback 2027-01-01: validate_game_definition passed `set_xp {"value":1000}` that the live host refused.
TEST(PlayerProgressionTest, TheValidatorRefusesWhatTheHostRefuses) {
    using Phyxel::Core::GameDefinitionLoader;
    const nlohmann::json bad = {{"triggers", nlohmann::json::array({{{"id", "t"}, {"when", {{"event", "x"}}},
        {"then", nlohmann::json::array({{{"type", "set_xp"}, {"value", 1000}}})}}})}};
    const std::string why = GameDefinitionLoader::unknownActionTypes(bad);
    EXPECT_NE(why.find("amount"), std::string::npos) << why;
    EXPECT_NE(why.find("triggers[0].then[0]"), std::string::npos) << why;
    nlohmann::json good = bad;
    good["triggers"][0]["then"][0] = {{"type", "set_xp"}, {"amount", 1000}};
    EXPECT_EQ(GameDefinitionLoader::unknownActionTypes(good), "");
}

// A project's own cumulative XP table (EndarSpire2 2027-01-02): [0,1000,3000] means level 2 at exactly 1000 XP,
// max level 3; it drives level pending, the XP bar and level-up, and a load without a table restores the PHB one.
TEST(PlayerProgressionTest, AProjectXpTableReplacesTheBuiltInOne) {
    if (ClassRegistry::instance().count() == 0) ClassRegistry::instance().loadFromDirectory("resources/classes");
    CharacterSheet s;
    ASSERT_TRUE(PP::configure(s, nlohmann::json{{"class", "fighter"}, {"xp_thresholds", {0, 1000, 3000}}}));
    PP::Events ev;
    std::string err;
    ASSERT_TRUE(PP::setXp(s, 999, false, &ev, &err)) << err;
    EXPECT_EQ(PP::pendingLevels(s), 0);
    ASSERT_TRUE(PP::setXp(s, 1000, false, &ev, &err)) << err;
    EXPECT_EQ(PP::pendingLevels(s), 1);          // exactly one (the PHB table would give two: level 3 at 900)
    ASSERT_TRUE(PP::setXp(s, 50000, false, &ev, &err)) << err;
    EXPECT_EQ(PP::pendingLevels(s), 2);          // capped at the table's top level (3)
    ASSERT_TRUE(PP::levelUp(s, "", &ev, &err)) << err;
    ASSERT_TRUE(PP::levelUp(s, "", &ev, &err)) << err;
    EXPECT_EQ(s.totalLevel(), 3);
    EXPECT_FALSE(PP::levelUp(s, "", &ev, &err)); // nothing above the table
    EXPECT_EQ(CharacterProgression::maxLevel(), 3);

    // Validation (the host and validate_game_definition share it).
    EXPECT_FALSE(CharacterProgression::thresholdsError(nlohmann::json{100, 1000}).empty());   // first not 0
    EXPECT_FALSE(CharacterProgression::thresholdsError(nlohmann::json{0, 1000, 1000}).empty()); // not increasing
    EXPECT_FALSE(CharacterProgression::thresholdsError(nlohmann::json{0}).empty());            // one level
    EXPECT_TRUE(CharacterProgression::thresholdsError(nlohmann::json{0, 1000, 3000}).empty());
    auto bad = GameDefinitionLoader::validate(nlohmann::json{{"progression", {{"xp_thresholds", {0, 5, 2}}}}});
    EXPECT_FALSE(bad.first);

    // A load without a table restores the PHB one.
    CharacterSheet t;
    ASSERT_TRUE(PP::configure(t, nlohmann::json{{"class", "fighter"}}));
    EXPECT_EQ(CharacterProgression::maxLevel(), 20);
    EXPECT_EQ(CharacterProgression::xpForLevel(2), 300);
}

// EndarSpire2 2027-01-02: a character-record screen binds the sheet's derived values.
TEST(PlayerProgressionTest, SheetValuesAreHudBindings) {
    CharacterSheet s = fighter();
    s.attributes.get(AbilityType::Strength).base = 16;
    s.recalculate();
    Phyxel::UI::HudDataContext hud;
    PP::publishHud(hud, [&] { return &s; }, nullptr);
    const int str = s.attributes.score(AbilityType::Strength), mod = s.attributes.modifier(AbilityType::Strength);
    EXPECT_GE(str, 16);
    EXPECT_EQ(hud.resolveFloat("sheet.str").value_or(-99), float(str));
    EXPECT_EQ(hud.resolveFloat("sheet.str_mod").value_or(-99), float(mod));
    EXPECT_EQ(hud.resolveText("sheet.str_mod_text").value_or(""), "+" + std::to_string(mod));
    EXPECT_EQ(hud.resolveFloat("sheet.ac").value_or(-99), float(s.armorClass));
    EXPECT_EQ(hud.resolveFloat("sheet.defense").value_or(-99), float(s.armorClass));
    EXPECT_EQ(hud.resolveFloat("sheet.save_str").value_or(-99), float(s.savingThrowBonus(AbilityType::Strength)));
    EXPECT_EQ(hud.resolveFloat("sheet.level").value_or(-99), 1.0f);
    EXPECT_NE(hud.resolveText("sheet.class").value_or("").find("fighter 1"), std::string::npos);
    EXPECT_FALSE(hud.resolveFloat("sheet.nonsense").has_value());
}
