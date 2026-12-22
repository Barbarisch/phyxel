#include <gtest/gtest.h>

#include "core/InteractionManager.h"
#include "core/PlacedObjectManager.h"
#include "core/WorldFixtures.h"
#include "core/interactions/FixtureInteractionHandler.h"

#include <map>

using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {

json terminal(const std::string& extra = "") {
    return json::parse(R"({"id": "bridge_terminal", "name": "Terminal", "prompt": "Use terminal",
        "position": {"x": 0, "y": 0, "z": 1.5}, "radius": 2.0, "speaker": "Ship AI",
        "dialogue": "terminal.json",
        "actions": [{"type": "set_story_variable", "name": "terminal_read", "value": true}])" + extra + "}");
}

struct Rig {
    PlacedObjectManager placed{nullptr, nullptr, nullptr};
    WorldFixtures fixtures;
    std::vector<json> ran;
    std::vector<std::pair<std::string, json>> events;
    std::map<std::string, json> vars;
    Rig() {
        fixtures.setActionRunner([this](const json& a, const std::string& src) {
            json c = a; c["_src"] = src; ran.push_back(c);
        });
        fixtures.setEventSink([this](const std::string& t, const json& d) { events.push_back({t, d}); });
        fixtures.setVariableResolver([this](const std::string& n) -> std::optional<json> {
            auto it = vars.find(n);
            return it == vars.end() ? std::nullopt : std::optional<json>(it->second);
        });
    }
};

} // namespace

TEST(WorldFixtures, UseRunsDialogueThenActionsAndEmitsFixtureUsed) {
    Rig r;
    ASSERT_EQ(r.fixtures.load(json::array({terminal()}), r.placed), 1);
    std::string why;
    ASSERT_TRUE(r.fixtures.use("bridge_terminal", &why)) << why;
    ASSERT_EQ(r.ran.size(), 2u);
    EXPECT_EQ(r.ran[0]["type"], "start_dialogue");
    EXPECT_EQ(r.ran[0]["file"], "terminal.json");
    EXPECT_EQ(r.ran[0]["speaker"], "Ship AI");
    EXPECT_EQ(r.ran[1]["type"], "set_story_variable");
    EXPECT_EQ(r.ran[1]["_src"], "fixture:bridge_terminal");
    ASSERT_EQ(r.events.size(), 1u);
    EXPECT_EQ(r.events[0].first, "fixture_used");
    EXPECT_EQ(r.events[0].second["fixture"], "bridge_terminal");
    EXPECT_EQ(r.events[0].second["uses"], 1);
}

TEST(WorldFixtures, GatesDisabledConditionAndOnceRefuseWithAReason) {
    Rig r;
    ASSERT_EQ(r.fixtures.load(json::array({
        terminal(R"(, "once": true, "enabled_if": {"variable": "power_on", "equals": true})")}), r.placed), 1);
    std::string why;
    EXPECT_FALSE(r.fixtures.use("bridge_terminal", &why));       // power_on unset: fails closed
    EXPECT_NE(why.find("enabled_if"), std::string::npos) << why;
    r.vars["power_on"] = true;
    EXPECT_TRUE(r.fixtures.use("bridge_terminal", &why)) << why;
    EXPECT_FALSE(r.fixtures.use("bridge_terminal", &why));       // single-use
    EXPECT_NE(why.find("single-use"), std::string::npos) << why;
    EXPECT_EQ(r.ran.size(), 2u);                                  // only the one real use ran actions

    Rig r2;
    r2.fixtures.load(json::array({terminal(R"(, "enabled": false)")}), r2.placed);
    EXPECT_FALSE(r2.fixtures.use("bridge_terminal", &why));
    EXPECT_NE(why.find("disabled"), std::string::npos);
    EXPECT_TRUE(r2.fixtures.setEnabled("bridge_terminal", true));
    EXPECT_TRUE(r2.fixtures.use("bridge_terminal", &why)) << why;
    EXPECT_FALSE(r2.fixtures.use("nope", &why));
    EXPECT_NE(why.find("no fixture"), std::string::npos);
}

TEST(WorldFixtures, MalformedEntriesAreRefusedWithReasonsAndNothingRegisters) {
    Rig r;
    std::vector<std::string> warnings;
    const json defs = json::array({
        json::parse(R"({"name": "no id", "position": {"x":0,"y":0,"z":0}, "dialogue": "a.json"})"),
        json::parse(R"({"id": "nopos", "dialogue": "a.json"})"),
        json::parse(R"({"id": "inert", "position": {"x":0,"y":0,"z":0}})"),
        json::parse(R"({"id": "badact", "position": {"x":0,"y":0,"z":0}, "actions": [{"name": "x"}]})"),
        json::parse(R"({"id": "badcond", "position": {"x":0,"y":0,"z":0}, "dialogue": "a.json", "enabled_if": true})"),
        terminal(), terminal()});
    EXPECT_EQ(r.fixtures.load(defs, r.placed, &warnings), 1);
    ASSERT_EQ(warnings.size(), 6u);
    EXPECT_NE(warnings[2].find("does nothing"), std::string::npos) << warnings[2];
    EXPECT_NE(warnings[5].find("duplicate"), std::string::npos) << warnings[5];
}

TEST(WorldFixtures, ReloadReplacesFixturesAndStateRoundTrips) {
    Rig r;
    r.fixtures.load(json::array({terminal()}), r.placed);
    r.fixtures.use("bridge_terminal");
    r.fixtures.setEnabled("bridge_terminal", false);
    const json state = r.fixtures.stateJson();
    for (int i = 0; i < 5; ++i) r.fixtures.load(json::array({terminal()}), r.placed);
    EXPECT_EQ(r.fixtures.size(), 1u);
    size_t anchors = 0;
    for (const auto& o : r.placed.list()) if (o.templateName.rfind("world_fixture_anchor_", 0) == 0) ++anchors;
    EXPECT_EQ(anchors, 1u) << "a reload must not leave old interaction points behind";
    const json fresh = r.fixtures.list();
    EXPECT_EQ(fresh[0]["uses"], 0);
    r.fixtures.applyState(state);
    const json restored = r.fixtures.list();
    EXPECT_EQ(restored[0]["uses"], 1);
    EXPECT_EQ(restored[0]["enabled"], false);
    EXPECT_EQ(restored[0]["available"], false);
}

TEST(WorldFixtures, InteractionOffersOnlyAnAvailableFixture) {
    Rig r;
    r.fixtures.load(json::array({terminal(R"(, "enabled_if": {"variable": "power_on", "equals": true})")}), r.placed);
    InteractionHandlerRegistry handlers;
    handlers.registerHandler("fixture", std::make_unique<FixtureInteractionHandler>(&r.fixtures));
    InteractionManager interactions;
    interactions.setPlacedObjectManager(&r.placed);
    interactions.setHandlerRegistry(&handlers);

    interactions.update(0.016f, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    EXPECT_NE(interactions.getSelectedTargetType(), "fixture") << "an unpowered terminal must not be offered";

    r.vars["power_on"] = true;
    interactions.update(0.016f, glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, 1.0f));
    EXPECT_EQ(interactions.getSelectedTargetType(), "fixture");
    EXPECT_EQ(interactions.getActivePromptText(), "Use terminal");
    interactions.tryInteract(nullptr);
    EXPECT_EQ(r.ran.size(), 2u);
}

TEST(WorldFixtures, ApiListsUsesAndSetsEnabled) {
    Rig r;
    r.fixtures.load(json::array({terminal()}), r.placed);
    json out = r.fixtures.api("fixtures", json::object());
    ASSERT_TRUE(out["success"].get<bool>());
    EXPECT_EQ(out["fixtures"][0]["prompt"], "Use terminal");
    EXPECT_TRUE(r.fixtures.api("fixtures/use", {{"id", "bridge_terminal"}})["success"].get<bool>());
    EXPECT_FALSE(r.fixtures.api("fixtures/set_enabled", {{"id", "bridge_terminal"}})["success"].get<bool>());
    EXPECT_TRUE(r.fixtures.api("fixtures/set_enabled", {{"id", "bridge_terminal"}, {"enabled", false}})["success"].get<bool>());
    out = r.fixtures.api("fixtures/use", {{"id", "bridge_terminal"}});
    EXPECT_FALSE(out["success"].get<bool>());
    EXPECT_NE(out["error"].get<std::string>().find("disabled"), std::string::npos);
    EXPECT_FALSE(r.fixtures.api("fixtures/bogus", json::object())["success"].get<bool>());
}
