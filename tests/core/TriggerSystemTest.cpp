#include <gtest/gtest.h>
#include "core/TriggerSystem.h"

using Phyxel::Core::TriggerSystem;
using nlohmann::json;

namespace {

// Collects executed actions for assertions.
struct ActionLog {
    std::vector<std::pair<std::string, std::string>> executed; // (type, triggerId)
    std::vector<json> payloads;
    TriggerSystem::ActionExecutor executor() {
        return [this](const json& a, const std::string& tid) {
            executed.emplace_back(a.value("type", ""), tid);
            payloads.push_back(a);
        };
    }
};

json basicTrigger(const std::string& id, const std::string& event, bool once = true) {
    return {
        {"id", id},
        {"when", {{"event", event}}},
        {"then", json::array({{{"type", "quit_game"}}})},
        {"once", once}
    };
}

} // namespace

TEST(TriggerSystemTest, EventTriggerFiresOnceByDefault) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    ASSERT_NE(ts.addTrigger(basicTrigger("t1", "player_jumped")), "");

    ts.onEvent("player_jumped");
    ts.onEvent("player_jumped"); // second event before update — still once
    ts.update(0.016f);
    ts.onEvent("player_jumped"); // after firing — suppressed
    ts.update(0.016f);

    ASSERT_EQ(log.executed.size(), 1u);
    EXPECT_EQ(log.executed[0].first, "quit_game");
    EXPECT_EQ(log.executed[0].second, "t1");
}

TEST(TriggerSystemTest, ActionsAreQueuedUntilUpdate) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    ts.addTrigger(basicTrigger("t1", "player_landed"));

    ts.onEvent("player_landed");
    EXPECT_TRUE(log.executed.empty()) << "actions must not run inside onEvent";
    ts.update(0.016f);
    EXPECT_EQ(log.executed.size(), 1u);
}

TEST(TriggerSystemTest, PerActionDelayStagesActionsInAuthoredOrder) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    ASSERT_NE(ts.addTrigger({
        {"id", "staged_exit"},
        {"when", {{"event", "player_arrived"}}},
        {"then", json::array({
            {{"type", "play_npc_animation"}, {"name", "Trask"}, {"clip", "point"}},
            {{"type", "play_sound"}, {"event", "combat.impact.metal"}, {"delay", 1.1f}},
            {{"type", "remove_npc"}, {"name", "Trask"}, {"delay", 1.5f}}
        })}
    }), "");

    ts.onEvent("player_arrived");
    EXPECT_TRUE(log.executed.empty());
    ts.update(0.0f);
    ASSERT_EQ(log.executed.size(), 1u);
    EXPECT_EQ(log.executed[0].first, "play_npc_animation");

    ts.update(1.0f);
    EXPECT_EQ(log.executed.size(), 1u);
    ts.update(0.11f);
    ASSERT_EQ(log.executed.size(), 2u);
    EXPECT_EQ(log.executed[1].first, "play_sound");
    ts.update(0.40f);
    ASSERT_EQ(log.executed.size(), 3u);
    EXPECT_EQ(log.executed[2].first, "remove_npc");
    EXPECT_EQ(log.executed[2].second, "staged_exit");

    for (const auto& payload : log.payloads)
        EXPECT_FALSE(payload.contains("delay")) << "delay is trigger metadata, not a host action field";
}

TEST(TriggerSystemTest, ClearCancelsDelayedActions) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    ts.addTrigger({
        {"id", "leave_later"},
        {"when", {{"event", "leave"}}},
        {"then", json::array({{{"type", "remove_npc"}, {"delay", 1.0f}}})}
    });
    ts.onEvent("leave");
    ts.update(0.0f);
    ts.clear();
    ts.update(2.0f);
    EXPECT_TRUE(log.executed.empty());
}

TEST(TriggerSystemTest, DelayedHostActionUsesTheSameScheduler) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    ts.executeHostAction({{"type", "play_sound"}, {"delay", 0.25f}}, "dialogue:farewell");
    EXPECT_TRUE(log.executed.empty());
    ts.update(0.2f);
    EXPECT_TRUE(log.executed.empty());
    ts.update(0.06f);
    ASSERT_EQ(log.executed.size(), 1u);
    EXPECT_EQ(log.executed[0].second, "dialogue:farewell");
}

TEST(TriggerSystemTest, RepeatsWhenOnceFalse) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    ts.addTrigger(basicTrigger("t1", "player_jumped", /*once=*/false));

    ts.onEvent("player_jumped");
    ts.update(0.016f);
    ts.onEvent("player_jumped");
    ts.update(0.016f);
    EXPECT_EQ(log.executed.size(), 2u);
}

TEST(TriggerSystemTest, PayloadIdMatching) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    json t = {
        {"id", "obj_win"},
        {"when", {{"event", "objective_complete"}, {"id", "win"}}},
        {"then", json::array({{{"type", "transition_scene"}, {"target", "credits"}}})}
    };
    ASSERT_NE(ts.addTrigger(t), "");

    ts.onEvent("objective_complete", {{"id", "other"}});
    ts.update(0.016f);
    EXPECT_TRUE(log.executed.empty());

    ts.onEvent("objective_complete", {{"id", "win"}});
    ts.update(0.016f);
    ASSERT_EQ(log.executed.size(), 1u);
    EXPECT_EQ(log.executed[0].first, "transition_scene");
}

TEST(TriggerSystemTest, TimerFiresAfterElapsed) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    json t = {
        {"id", "timed"},
        {"when", {{"event", "timer"}, {"seconds", 1.0f}}},
        {"then", json::array({{{"type", "complete_objective"}, {"id", "survive"}}})}
    };
    ASSERT_NE(ts.addTrigger(t), "");

    for (int i = 0; i < 9; ++i) ts.update(0.1f); // 0.9s
    EXPECT_TRUE(log.executed.empty());
    ts.update(0.2f); // 1.1s
    ASSERT_EQ(log.executed.size(), 1u);
    EXPECT_EQ(log.executed[0].first, "complete_objective");
}

TEST(TriggerSystemTest, RegionFiresOnEnterEdgeOnly) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    json t = {
        {"id", "reach"},
        {"when", {{"event", "entity_reached_region"}, {"entity", "player"},
                  {"region", {{"from", {{"x", 0}, {"y", 0}, {"z", 0}}},
                              {"to",   {{"x", 10}, {"y", 10}, {"z", 10}}}}}}},
        {"then", json::array({{{"type", "quit_game"}}})},
        {"once", false}
    };
    ASSERT_NE(ts.addTrigger(t), "");

    glm::vec3 pos(50.0f, 5.0f, 5.0f); // outside
    auto resolver = [&](const std::string& id, glm::vec3& out) {
        if (id != "player") return false;
        out = pos;
        return true;
    };

    ts.update(0.016f, resolver);
    EXPECT_TRUE(log.executed.empty());

    pos = glm::vec3(5.0f, 5.0f, 5.0f); // enter
    ts.update(0.016f, resolver);
    EXPECT_EQ(log.executed.size(), 1u);

    ts.update(0.016f, resolver); // still inside — no re-fire (edge-triggered)
    EXPECT_EQ(log.executed.size(), 1u);

    pos = glm::vec3(50.0f, 5.0f, 5.0f); // leave
    ts.update(0.016f, resolver);
    pos = glm::vec3(5.0f, 5.0f, 5.0f);  // re-enter (once=false)
    ts.update(0.016f, resolver);
    EXPECT_EQ(log.executed.size(), 2u);
}

TEST(TriggerSystemTest, ValidationRejectsBadDefinitions) {
    TriggerSystem ts;
    std::string err;
    EXPECT_EQ(ts.addTrigger(json::object(), &err), "");
    EXPECT_EQ(ts.addTrigger({{"when", {{"event", ""}}}, {"then", json::array()}}, &err), "");
    EXPECT_EQ(ts.addTrigger({{"when", {{"event", "timer"}}},
                             {"then", json::array({{{"type", "quit_game"}}})}}, &err), "")
        << "timer without seconds must be rejected";
    EXPECT_EQ(ts.count(), 0u);
}

TEST(TriggerSystemTest, LoadListRemove) {
    TriggerSystem ts;
    json arr = json::array({
        basicTrigger("a", "player_jumped"),
        basicTrigger("b", "player_landed"),
        json::object() // invalid — skipped
    });
    EXPECT_EQ(ts.loadFromJson(arr), 2);
    EXPECT_EQ(ts.count(), 2u);
    EXPECT_EQ(ts.listTriggers().size(), 2u);

    EXPECT_TRUE(ts.removeTrigger("a"));
    EXPECT_FALSE(ts.removeTrigger("a"));
    EXPECT_EQ(ts.count(), 1u);

    // Re-adding the same id replaces, not duplicates.
    ts.addTrigger(basicTrigger("b", "player_jumped"));
    EXPECT_EQ(ts.count(), 1u);
}

TEST(TriggerSystemTest, EventSinkReportsTriggerFired) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    std::vector<std::string> sinkEvents;
    ts.setEventSink([&](const std::string& type, const json& data) {
        sinkEvents.push_back(type + ":" + data.value("id", ""));
    });
    ts.addTrigger(basicTrigger("t1", "player_jumped"));
    ts.onEvent("player_jumped");
    ts.update(0.016f);
    ASSERT_EQ(sinkEvents.size(), 1u);
    EXPECT_EQ(sinkEvents[0], "trigger_fired:t1");
}

TEST(TriggerSystemTest, HudCountdownExposesRemainingTime) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());

    // A hud timer, a non-hud timer, and a hud event trigger (not a countdown).
    ts.addTrigger({{"id", "escape"},
                   {"when", {{"event", "timer"}, {"seconds", 10.0f}}},
                   {"then", json::array({{{"type", "quit_game"}}})},
                   {"hud", true}, {"hudLabel", "Escape!"}});
    ts.addTrigger({{"id", "silent"},
                   {"when", {{"event", "timer"}, {"seconds", 5.0f}}},
                   {"then", json::array({{{"type", "quit_game"}}})}});
    ts.addTrigger({{"id", "jump_hud"},
                   {"when", {{"event", "player_jumped"}}},
                   {"then", json::array({{{"type", "quit_game"}}})},
                   {"hud", true}});

    auto cds = ts.getActiveCountdowns();
    ASSERT_EQ(cds.size(), 1u);             // only the hud TIMER counts down
    EXPECT_EQ(cds[0].id, "escape");
    EXPECT_EQ(cds[0].label, "Escape!");
    EXPECT_FLOAT_EQ(cds[0].total, 10.0f);
    EXPECT_FLOAT_EQ(cds[0].remaining, 10.0f);

    ts.update(4.0f);
    cds = ts.getActiveCountdowns();
    ASSERT_EQ(cds.size(), 1u);
    EXPECT_FLOAT_EQ(cds[0].remaining, 6.0f);

    // After firing (once=true default), the countdown disappears.
    ts.update(6.0f);
    EXPECT_TRUE(ts.getActiveCountdowns().empty());

    // listTriggers carries the hud fields for MCP visibility.
    bool sawHud = false;
    for (const auto& t : ts.listTriggers())
        if (t.value("id", "") == "jump_hud") sawHud = t.value("hud", false);
    EXPECT_TRUE(sawHud);
}

// WalkabilityGateAndPlaytestLoop increment 7 (Ravenmere G-80): a scene transition on a floor
// plate fired the moment anyone milling about the storeroom stepped on it. With
// `when.interact: true` the region fires only on an "interact" event whose position lies
// inside it - never on entry. RED on the old code: entry fired it.
TEST(TriggerSystemTest, InteractGatedRegionFiresOnlyOnTheInteractKeyInside) {
    Phyxel::Core::TriggerSystem ts;
    int fired = 0;
    ts.setActionExecutor([&](const nlohmann::json&, const std::string&) { ++fired; });
    ts.loadFromJson(nlohmann::json::parse(R"([{"id":"to_cellar","when":{"event":"entity_reached_region","entity":"player",
        "interact":true,"marker":"trapdoor","region":{"from":{"x":-27,"y":16,"z":9},"to":{"x":-26,"y":21,"z":10}}},
        "then":[{"type":"transition_scene","target":"cellar"}],"once":true}])"));
    glm::vec3 pos(-26.5f, 17.5f, 9.5f);
    auto resolver = [&](const std::string&, glm::vec3& out) { out = pos; return true; };
    ts.update(0.016f, resolver); ts.update(0.016f, resolver);
    EXPECT_EQ(fired, 0) << "an interact-gated region must not fire on entry";
    ts.onEvent("interact", {{"entity", "player"}, {"x", -24.5f}, {"y", 17.5f}, {"z", 8.5f}});
    ts.update(0.016f, resolver);
    EXPECT_EQ(fired, 0) << "an interact outside the region must not fire it";
    ts.onEvent("interact", {{"entity", "player"}, {"x", -26.5f}, {"y", 17.5f}, {"z", 9.5f}});
    ts.update(0.016f, resolver);
    EXPECT_EQ(fired, 1) << "an interact inside the region fires it";
    ts.onEvent("interact", {{"entity", "player"}, {"x", -26.5f}, {"y", 17.5f}, {"z", 9.5f}});
    ts.update(0.016f, resolver);
    EXPECT_EQ(fired, 1) << "once";
}


// Run 52 (2026-09-15): the player halted 8 cm outside a one-cube-deep exit region and the
// scene transition never fired. A region contains a BODY (half-width 2 microcubes = 0.22 m),
// not a point: standing on the edge counts. RED before: the point test.
TEST(TriggerSystemTest, RegionCountsTheBodyNotThePoint) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    json t = {
        {"id", "exit"},
        {"when", {{"event", "entity_reached_region"}, {"entity", "player"},
                  {"region", {{"from", {{"x", 14}, {"y", 16}, {"z", 46}}},
                              {"to",   {{"x", 18}, {"y", 22}, {"z", 47}}}}}}},
        {"then", json::array({{{"type", "quit_game"}}})},
        {"once", false}
    };
    ASSERT_NE(ts.addTrigger(t), "");
    // G-170: a region trigger ARMS on its first evaluation (the baseline), so the player walks
    // up from clearly outside first, as they did in run 52.
    glm::vec3 pos(16.67f, 17.0f, 40.0f);
    auto resolver = [&](const std::string& id, glm::vec3& out) { if (id != "player") return false; out = pos; return true; };
    ts.update(0.016f, resolver);
    pos = glm::vec3(16.67f, 17.0f, 45.92f);   // 8 cm short of the z=46 edge, as in run 52
    ts.update(0.016f, resolver);
    EXPECT_EQ(log.executed.size(), 1u) << "a body 8 cm outside the box overlaps it";
    // ...but a body a full 40 cm away does not
    TriggerSystem ts2; ActionLog log2; ts2.setActionExecutor(log2.executor());
    ASSERT_NE(ts2.addTrigger(t), "");
    pos = glm::vec3(16.67f, 17.0f, 40.0f);
    ts2.update(0.016f, resolver);
    pos = glm::vec3(16.67f, 17.0f, 45.6f);
    ts2.update(0.016f, resolver);
    EXPECT_TRUE(log2.executed.empty());
}

// skytest 2026-12-28: {min, max} is accepted as a region, and an unusable region is refused naming the trigger.
TEST(TriggerSystemTest, AMinMaxRegionIsAcceptedAndABadRegionIsRefusedWithTheTriggerId) {
    TriggerSystem ts;
    std::string err;
    const std::string id = ts.addTrigger(json::parse(R"({"id":"enter_keep_interior","when":{"event":"entity_reached_region",
        "entity":"player","region":{"min":{"x":130,"y":50,"z":174},"max":{"x":141,"y":62,"z":185}}},
        "then":[{"type":"transition_scene","target":"keep"}]})"), &err);
    EXPECT_EQ(id, "enter_keep_interior") << err;
    EXPECT_TRUE(TriggerSystem::regionContains(json::parse(R"({"min":{"x":130,"y":50,"z":174},"max":{"x":141,"y":62,"z":185}})"),
                                              {135.0f, 55.0f, 180.0f}));
    EXPECT_TRUE(TriggerSystem::regionContains(json::parse(R"({"min":[0,0,0],"max":[2,2,2]})"), {1, 1, 1}));
    EXPECT_FALSE(TriggerSystem::regionContains(json::parse(R"({"min":[0,0,0],"max":[2,2,2]})"), {5, 1, 1}));
    err.clear();
    EXPECT_TRUE(ts.addTrigger(json::parse(R"({"id":"broken","when":{"event":"entity_reached_region","region":{"min":{"x":1}}},
        "then":[{"type":"transition_scene","target":"keep"}]})"), &err).empty());
    EXPECT_NE(err.find("'broken'"), std::string::npos) << err;
}

// EndarSpire2 2027-01-02: a save slot keeps its consumed once:true triggers consumed. A slot loaded into another scene
// re-registers the triggers (clear + add) and then fires game_started - the opening replayed over the checkpoint.
TEST(TriggerSystemTest, ASavedFiredOnceTriggerDoesNotReplayAfterTheSceneReloads) {
    TriggerSystem ts;
    ActionLog log;
    ts.setActionExecutor(log.executor());
    ts.addTrigger(basicTrigger("opening", "game_started"));
    ts.addTrigger(basicTrigger("every_start", "game_started", /*once*/ false));
    ts.addTrigger(basicTrigger("later", "door_opened"));
    ts.onEvent("game_started");
    ts.update(0.016f);
    ASSERT_EQ(log.executed.size(), 2u);

    const std::vector<std::string> saved = ts.firedOnceIds();   // what the slot records
    ASSERT_EQ(saved, std::vector<std::string>{"opening"});      // repeating triggers are not recorded

    // Load the slot: preset, then the scene re-registers its triggers and starts.
    ts.presetFired(saved);
    ts.clear();
    ts.addTrigger(basicTrigger("opening", "game_started"));
    ts.addTrigger(basicTrigger("every_start", "game_started", false));
    ts.addTrigger(basicTrigger("later", "door_opened"));
    log.executed.clear();
    ts.onEvent("game_started");
    ts.onEvent("door_opened");
    ts.update(0.016f);
    ts.clearPresetFired();

    ASSERT_EQ(log.executed.size(), 2u);                         // every_start + later; the opening stays consumed
    for (const auto& [type, id] : log.executed) EXPECT_NE(id, "opening");

    // After the load, a later definition reload is unaffected by the finished preset.
    ts.clear();
    ts.addTrigger(basicTrigger("opening", "game_started"));
    log.executed.clear();
    ts.onEvent("game_started");
    ts.update(0.016f);
    EXPECT_EQ(log.executed.size(), 1u);
}
