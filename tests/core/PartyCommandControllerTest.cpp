#include <gtest/gtest.h>

#include "core/Party.h"
#include "core/PartyCommandController.h"

#include <algorithm>
#include <set>
#include <unordered_map>

using namespace Phyxel::Core;

namespace {
struct PartyCommandRig {
    Party party;
    PartyCommandController commands;

    PartyCommandRig() {
        party.addMember("player", "Player", 1);
        party.addMember("trask", "Trask", 1);
        party.addMember("droid", "Droid", 1);
        commands.setParty(&party);
    }
};
} // namespace

TEST(PartyCommandControllerTest, SelectsOnlyLivingControllableMembersAndCycles) {
    PartyCommandRig rig;
    EXPECT_EQ(rig.commands.selectedMember(), "player");
    EXPECT_TRUE(rig.commands.selectNext());
    EXPECT_EQ(rig.commands.selectedMember(), "trask");
    rig.party.setControllable("droid", false);
    EXPECT_TRUE(rig.commands.selectNext());
    EXPECT_EQ(rig.commands.selectedMember(), "player");
    rig.party.setAlive("trask", false);
    EXPECT_FALSE(rig.commands.selectMember("trask"));
    EXPECT_FALSE(rig.commands.selectMember("missing"));
}

TEST(PartyCommandControllerTest, MaintainsBoundedIndependentTypedQueues) {
    PartyCommandRig rig;
    rig.commands.setMaxQueuedActions(2);
    EXPECT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Attack, "", "enemy"));
    EXPECT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Item, "medpack", "player"));
    EXPECT_FALSE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Ability, "stun", "enemy"));
    ASSERT_TRUE(rig.commands.selectMember("trask"));
    EXPECT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Ability, "power_blast", "enemy"));
    EXPECT_EQ(rig.commands.queuedCount("player"), 2u);
    EXPECT_EQ(rig.commands.queuedCount("trask"), 1u);
    EXPECT_EQ(rig.commands.totalQueuedCount(), 3u);
    EXPECT_EQ(rig.commands.queue("player")[1].actionId, "medpack");
}

TEST(PartyCommandControllerTest, ReordersPendingActionsAndCancelsByStableSequence) {
    PartyCommandRig rig;
    ASSERT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Attack, "", "enemy_a"));
    ASSERT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Ability, "stun", "enemy_b"));
    ASSERT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Item, "grenade", "enemy_c"));
    const uint64_t attack = rig.commands.queue("player")[0].sequence;
    const uint64_t stun = rig.commands.queue("player")[1].sequence;
    const uint64_t grenade = rig.commands.queue("player")[2].sequence;
    EXPECT_TRUE(rig.commands.reorderAction(grenade, 0));
    EXPECT_EQ(rig.commands.queue("player")[0].sequence, grenade);
    EXPECT_TRUE(rig.commands.cancelAction(stun, "Player removed action"));
    EXPECT_FALSE(rig.commands.cancelAction(9999));
    EXPECT_EQ(rig.commands.queuedCount("player"), 2u);
    EXPECT_EQ(rig.commands.queue("player")[1].sequence, attack);
    EXPECT_EQ(rig.commands.events().back().type, "cancelled");
}

TEST(PartyCommandControllerTest, ExecutesPerMemberAndReportsReadableStatus) {
    PartyCommandRig rig;
    ASSERT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Attack, "", "enemy"));
    ASSERT_TRUE(rig.commands.queueSelected(
        PartyCommandController::ActionType::Item, "medpack", "player"));
    int attackTicks = 0;
    rig.commands.setExecutor([&](const PartyCommandController::Command& command, float) {
        if (command.type == PartyCommandController::ActionType::Attack && attackTicks++ == 0)
            return PartyCommandController::ExecutionStatus::Running;
        if (command.type == PartyCommandController::ActionType::Item)
            return PartyCommandController::ExecutionStatus::Failed;
        return PartyCommandController::ExecutionStatus::Succeeded;
    });
    rig.commands.tick(0.1f);
    ASSERT_EQ(rig.commands.queuedCount("player"), 2u);
    EXPECT_TRUE(rig.commands.queue("player").front().started);
    const uint64_t active = rig.commands.queue("player").front().sequence;
    EXPECT_FALSE(rig.commands.reorderAction(active, 1));
    rig.commands.tick(0.1f);
    EXPECT_EQ(rig.commands.queuedCount("player"), 1u);
    rig.commands.tick(0.1f);
    EXPECT_EQ(rig.commands.queuedCount("player"), 0u);
    const auto telemetry = rig.commands.telemetry();
    EXPECT_EQ(telemetry["events"][telemetry["events"].size() - 1]["type"], "failed");
    EXPECT_EQ(telemetry["events"][telemetry["events"].size() - 1]["message"],
              "Item medpack failed");
}

TEST(PartyCommandControllerTest, AssistPolicySuppliesActionsButHoldAndManualDoNot) {
    PartyCommandRig rig;
    rig.commands.setAiPolicy("trask", PartyCommandController::AiPolicy::Assist);
    rig.commands.setAiPolicy("droid", PartyCommandController::AiPolicy::Hold);
    int proposals = 0;
    rig.commands.setAiProvider([&](const std::string& actor,
                                   PartyCommandController::AiPolicy) {
        ++proposals;
        PartyCommandController::Command command;
        command.type = PartyCommandController::ActionType::Attack;
        command.targetId = actor + "_enemy";
        return std::optional<PartyCommandController::Command>(command);
    });
    rig.commands.tick(0.1f);
    EXPECT_EQ(proposals, 1);
    ASSERT_EQ(rig.commands.queuedCount("trask"), 1u);
    EXPECT_EQ(rig.commands.queue("trask").front().targetId, "trask_enemy");
    EXPECT_EQ(rig.commands.queuedCount("player"), 0u);
    EXPECT_EQ(rig.commands.queuedCount("droid"), 0u);
}

TEST(PartyCommandControllerTest, StateRoundTripRestartsQueuedWorkSafely) {
    PartyCommandRig source;
    source.commands.selectMember("trask");
    source.commands.setAiPolicy("trask", PartyCommandController::AiPolicy::Defensive);
    ASSERT_TRUE(source.commands.queueSelected(
        PartyCommandController::ActionType::Ability, "shield", "trask"));
    const auto json = source.commands.toJson();

    PartyCommandRig restored;
    restored.commands.fromJson(json);
    EXPECT_EQ(restored.commands.selectedMember(), "trask");
    EXPECT_EQ(restored.commands.aiPolicy("trask"),
              PartyCommandController::AiPolicy::Defensive);
    ASSERT_EQ(restored.commands.queuedCount("trask"), 1u);
    EXPECT_EQ(restored.commands.queue("trask").front().actionId, "shield");
    EXPECT_FALSE(restored.commands.queue("trask").front().started);
}

TEST(PartyCommandControllerTest, TelemetrySnapshotsKeepNewestEventsAndCursorsPageForward) {
    PartyCommandRig rig;
    rig.commands.setMaxQueuedActions(100);
    for (int i = 0; i < 70; ++i) {
        ASSERT_TRUE(rig.commands.queueSelected(
            PartyCommandController::ActionType::Attack, "", "enemy"));
    }

    const auto snapshot = rig.commands.telemetry();
    ASSERT_EQ(snapshot["events"].size(), 64u);
    EXPECT_EQ(snapshot["events"].front()["sequence"], 7u);
    EXPECT_EQ(snapshot["events"].back()["sequence"], 70u);
    EXPECT_EQ(snapshot["latest_sequence"], 70u);

    const auto page = rig.commands.telemetry(10, 3);
    ASSERT_EQ(page["events"].size(), 3u);
    EXPECT_EQ(page["events"][0]["sequence"], 11u);
    EXPECT_EQ(page["events"][2]["sequence"], 13u);
}

// ---- Combat rounds (EndarSpire2 2026-12-31: real-time-with-pause needs a fixed round clock) ----------------

namespace {
// An executor whose actions each take `seconds` of simulated time; records start order as "actor:target".
struct TimedExecutor {
    float seconds = 0.5f;
    std::vector<std::string> started;
    std::unordered_map<uint64_t, float> elapsed;
    PartyCommandController::Executor fn() {
        return [this](const PartyCommandController::Command& c, float dt) {
            auto [it, fresh] = elapsed.emplace(c.sequence, 0.0f);
            if (fresh) started.push_back(c.actorId + ":" + c.targetId);
            it->second += dt;
            return it->second >= seconds - 1e-4f ? PartyCommandController::ExecutionStatus::Succeeded
                                                 : PartyCommandController::ExecutionStatus::Running;
        };
    }
};
void tickFor(PartyCommandController& c, float seconds, float dt = 0.1f) {
    const int n = static_cast<int>(seconds / dt + 0.5f);
    for (int i = 0; i < n; ++i) c.tick(dt);
}
}  // namespace

TEST(PartyCommandRounds, EachMemberStartsAtMostOneQueuedActionPerRoundInQueueOrder) {
    PartyCommandRig rig;
    TimedExecutor exec;            // a 0.5 s action inside a 3 s round
    rig.commands.setExecutor(exec.fn());
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    rig.commands.setRoundOptions(o);
    rig.commands.setCombatActive(true);
    ASSERT_TRUE(rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "a"));
    ASSERT_TRUE(rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "b"));
    ASSERT_TRUE(rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "c"));

    tickFor(rig.commands, 2.8f);   // round 1: only the first action, even though it finished at 0.5 s
    EXPECT_EQ(rig.commands.round(), 1);
    EXPECT_EQ(exec.started, (std::vector<std::string>{"player:a"}));
    EXPECT_FALSE(rig.commands.telemetry()["members"][0]["may_start"].get<bool>());
    tickFor(rig.commands, 3.0f);   // round 2: the second
    EXPECT_EQ(rig.commands.round(), 2);
    EXPECT_EQ(exec.started, (std::vector<std::string>{"player:a", "player:b"}));
    tickFor(rig.commands, 3.0f);   // round 3: the third
    EXPECT_EQ(exec.started, (std::vector<std::string>{"player:a", "player:b", "player:c"}));
    EXPECT_EQ(rig.commands.queuedCount("player"), 0u);
}

TEST(PartyCommandRounds, OffByDefaultSoActionsChainAsBefore) {
    PartyCommandRig rig;
    TimedExecutor exec;
    rig.commands.setExecutor(exec.fn());
    rig.commands.setCombatActive(true);
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "a");
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "b");
    tickFor(rig.commands, 1.2f);
    EXPECT_EQ(exec.started.size(), 2u);
    EXPECT_EQ(rig.commands.round(), 0);
}

TEST(PartyCommandRounds, AnActionLongerThanARoundFinishesBeforeTheNextStarts) {
    PartyCommandRig rig;
    TimedExecutor exec;
    exec.seconds = 4.0f;           // a long approach + swing
    rig.commands.setExecutor(exec.fn());
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    rig.commands.setRoundOptions(o);
    rig.commands.setCombatActive(true);
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "a");
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "b");
    tickFor(rig.commands, 3.5f);   // round 2 began at 3 s while "a" still runs: "b" waits behind it
    EXPECT_EQ(rig.commands.round(), 2);
    EXPECT_EQ(exec.started, (std::vector<std::string>{"player:a"}));
    tickFor(rig.commands, 1.0f);   // "a" ended at 4 s; round 2 has had no start yet, so "b" takes it
    EXPECT_EQ(exec.started, (std::vector<std::string>{"player:a", "player:b"}));
    EXPECT_EQ(rig.commands.telemetry()["members"][0]["started_round"].get<int>(), 2);
}

TEST(PartyCommandRounds, DefaultAttackRepeatsTheLastTargetOrAsksTheAiAndIsMarked) {
    PartyCommandRig rig;
    TimedExecutor exec;
    rig.commands.setExecutor(exec.fn());
    rig.party.setControllable("trask", false);
    rig.party.setControllable("droid", false);
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    o.defaultAttack = true;
    rig.commands.setRoundOptions(o);
    std::set<std::string> dead;
    rig.commands.setTargetAliveProvider([&](const std::string& id) { return !dead.count(id); });
    rig.commands.setAiProvider([](const std::string& actor, PartyCommandController::AiPolicy) {
        PartyCommandController::Command c;
        c.actorId = actor;
        c.targetId = "nearest";
        return std::optional<PartyCommandController::Command>(c);
    });
    rig.commands.setCombatActive(true);
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "boss");
    tickFor(rig.commands, 3.0f);   // round 1: the queued attack on the boss
    tickFor(rig.commands, 3.0f);   // round 2: nothing queued -> default attack, the boss again
    ASSERT_EQ(exec.started.size(), 2u);
    EXPECT_EQ(exec.started[1], "player:boss");
    dead.insert("boss");
    rig.commands.notifyTargetKilled("boss");
    tickFor(rig.commands, 3.0f);   // round 3: last target dead -> the AI's pick
    ASSERT_EQ(exec.started.size(), 3u);
    EXPECT_EQ(exec.started[2], "player:nearest");
    bool sawDefault = false;
    for (const auto& e : rig.commands.events())
        if (e.type == "queued" && e.command.isDefault) sawDefault = true;
    EXPECT_TRUE(sawDefault);
    // No default attacks outside combat.
    rig.commands.setCombatActive(false);
    tickFor(rig.commands, 6.0f);
    EXPECT_EQ(exec.started.size(), 3u);
}

TEST(PartyCommandRounds, AutoPauseRulesRequestAPauseWithTheReason) {
    PartyCommandRig rig;
    TimedExecutor exec;
    rig.commands.setExecutor(exec.fn());
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    o.pauseOnCombatStart = true;
    o.pauseOnRoundStart = true;
    o.pauseOnQueueEmpty = true;
    o.pauseOnMemberDown = true;
    o.pauseOnTargetKilled = true;
    rig.commands.setRoundOptions(o);
    std::vector<std::string> reasons;
    rig.commands.setPauseRequester([&](const std::string& r) { reasons.push_back(r); });
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "a");
    rig.commands.setCombatActive(true);
    rig.commands.tick(0.1f);
    ASSERT_FALSE(reasons.empty());
    EXPECT_EQ(reasons[0], "combat_start");
    tickFor(rig.commands, 0.6f);
    EXPECT_NE(std::find(reasons.begin(), reasons.end(), "queue_empty:player"), reasons.end());
    tickFor(rig.commands, 2.5f);
    EXPECT_NE(std::find(reasons.begin(), reasons.end(), "round_start"), reasons.end());
    rig.party.setAlive("trask", false);
    rig.commands.tick(0.1f);
    EXPECT_NE(std::find(reasons.begin(), reasons.end(), "member_down:trask"), reasons.end());
    rig.commands.notifyTargetKilled("a");
    EXPECT_EQ(reasons.back(), "target_killed:a");
}

TEST(PartyCommandRounds, EventAutoPauseRulesAreNamedSettableAndFireOnlyInCombat) {
    // EndarSpire2 2027-01-02: an options screen reads and sets each rule by name; enemy sighted, action menu,
    // target selected and the project's own rules (hazard_sighted) pause only when on and in a fight.
    std::string err;
    auto o = PartyCommandController::roundOptionsFromJson(
        {{"auto_pause", {{"round_start", true}, {"enemy_sighted", true}, {"hazard_sighted", true}}}}, &err);
    EXPECT_TRUE(err.empty()) << err;
    auto typo = PartyCommandController::roundOptionsFromJson({{"auto_pause", {{"round_strat", true}}}}, &err);
    EXPECT_NE(err.find("did you mean 'round_start'"), std::string::npos) << err;

    PartyCommandRig rig;
    rig.commands.setRoundOptions(o);
    std::vector<std::string> reasons;
    rig.commands.setPauseRequester([&](const std::string& r) { reasons.push_back(r); });
    EXPECT_TRUE(rig.commands.autoPauseRule("round_start"));
    EXPECT_TRUE(rig.commands.autoPauseRule("hazard_sighted"));
    EXPECT_FALSE(rig.commands.autoPauseRule("action_menu"));

    // Out of combat nothing pauses.
    EXPECT_FALSE(rig.commands.notifyAutoPauseEvent("hazard_sighted"));
    rig.commands.notifyEnemies({"a"});
    EXPECT_TRUE(reasons.empty());

    rig.commands.setCombatActive(true);
    rig.commands.notifyEnemies({"a"});
    ASSERT_EQ(reasons.size(), 1u);
    EXPECT_EQ(reasons[0], "enemy_sighted:a");
    rig.commands.notifyEnemies({"a"});              // the same enemy again: no second pause
    EXPECT_EQ(reasons.size(), 1u);
    rig.commands.notifyEnemies({"a", "b"});         // a new one joins
    EXPECT_EQ(reasons.back(), "enemy_sighted:b");

    EXPECT_FALSE(rig.commands.notifyAutoPauseEvent("action_menu"));   // off
    rig.commands.setAutoPauseRule("action_menu", true);               // the option turned on, live
    EXPECT_TRUE(rig.commands.notifyAutoPauseEvent("action_menu"));
    EXPECT_EQ(reasons.back(), "action_menu");
    rig.commands.setAutoPauseRule("hazard_sighted", false);
    EXPECT_FALSE(rig.commands.notifyAutoPauseEvent("hazard_sighted"));

    const auto state = rig.commands.telemetry();
    EXPECT_EQ(state["rounds"]["auto_pause"]["action_menu"], true);
    EXPECT_EQ(state["rounds"]["auto_pause"]["hazard_sighted"], false);
    EXPECT_EQ(state["rounds"]["auto_pause"]["target_selected"], false);

    // A new fight forgets the enemies already seen.
    rig.commands.setCombatActive(false);
    rig.commands.notifyEnemies({});
    rig.commands.setCombatActive(true);
    rig.commands.notifyEnemies({"a"});
    EXPECT_EQ(reasons.back(), "enemy_sighted:a");
}

TEST(PartyCommandRounds, NothingStartsOnTheFrameACombatStartPauseIsRequested) {
    // Live check 2026-12-31: a default attack began in the same frame as the combat_start auto-pause, so the
    // player's first planned action ran in round 2.
    PartyCommandRig rig;
    TimedExecutor exec;
    rig.commands.setExecutor(exec.fn());
    rig.party.setControllable("trask", false);
    rig.party.setControllable("droid", false);
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    o.defaultAttack = true;
    o.pauseOnCombatStart = true;
    rig.commands.setRoundOptions(o);
    rig.commands.setAiProvider([](const std::string& actor, PartyCommandController::AiPolicy) {
        PartyCommandController::Command c;
        c.actorId = actor;
        c.targetId = "nearest";
        return std::optional<PartyCommandController::Command>(c);
    });
    bool paused = false;
    rig.commands.setPauseRequester([&](const std::string&) { paused = true; });
    rig.commands.setCombatActive(true);
    rig.commands.tick(0.1f);                 // combat starts -> pause requested
    EXPECT_TRUE(paused);
    EXPECT_TRUE(exec.started.empty());
    EXPECT_EQ(rig.commands.queuedCount("player"), 0u);   // no default attack queued ahead of the player
    // The host does not tick while paused; the player plans, then resumes.
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "planned");
    rig.commands.tick(0.1f);
    EXPECT_EQ(exec.started, (std::vector<std::string>{"player:planned"}));
    EXPECT_EQ(rig.commands.telemetry()["members"][0]["started_round"].get<int>(), 1);
}

TEST(PartyCommandRounds, ReorderAndCancelWorkOnActionsWaitingForTheirRound) {
    PartyCommandRig rig;
    TimedExecutor exec;
    rig.commands.setExecutor(exec.fn());
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    rig.commands.setRoundOptions(o);
    rig.commands.setCombatActive(true);
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "a");
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "b");
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "c");
    tickFor(rig.commands, 1.0f);                    // "a" ran in round 1; b and c wait
    ASSERT_EQ(rig.commands.queuedCount("player"), 2u);
    const uint64_t c = rig.commands.queue("player")[1].sequence;
    ASSERT_TRUE(rig.commands.reorderAction(c, 0));  // c ahead of b
    const uint64_t b = rig.commands.queue("player")[1].sequence;
    ASSERT_TRUE(rig.commands.cancelAction(b));
    tickFor(rig.commands, 5.0f);
    EXPECT_EQ(exec.started, (std::vector<std::string>{"player:a", "player:c"}));
}

// EndarSpire2 clarification 2026-12-31: the default attack goes to the SELECTED target; clearing removes the newest
// queued action; a full queue can take a new command in place of a waiting one.
TEST(PartyCommandRounds, DefaultAttackPrefersTheSelectedTarget) {
    PartyCommandRig rig;
    TimedExecutor exec;
    rig.commands.setExecutor(exec.fn());
    rig.party.setControllable("trask", false);
    rig.party.setControllable("droid", false);
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    o.defaultAttack = true;
    rig.commands.setRoundOptions(o);
    std::string selected = "chosen";
    rig.commands.setSelectedTargetProvider([&](const std::string&) { return selected; });
    rig.commands.setCombatActive(true);
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "first");
    tickFor(rig.commands, 3.0f);   // round 1: the queued attack ("first" becomes the last target)
    tickFor(rig.commands, 3.0f);   // round 2: default -> the selection, not the last target
    ASSERT_EQ(exec.started.size(), 2u);
    EXPECT_EQ(exec.started[1], "player:chosen");
    selected.clear();
    tickFor(rig.commands, 3.0f);   // round 3: no selection -> the last target
    ASSERT_EQ(exec.started.size(), 3u);
    EXPECT_EQ(exec.started[2], "player:chosen");
}

TEST(PartyCommandRounds, ClearNewestRemovesTheNewestWaitingActionNeverTheRunningOne) {
    PartyCommandRig rig;
    TimedExecutor exec;
    exec.seconds = 10.0f;
    rig.commands.setExecutor(exec.fn());
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    rig.commands.setRoundOptions(o);
    rig.commands.setCombatActive(true);
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "a");
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "b");
    rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "c");
    rig.commands.tick(0.1f);       // "a" running
    EXPECT_TRUE(rig.commands.cancelNewest("player"));    // removes c
    EXPECT_TRUE(rig.commands.cancelNewest("player"));    // removes b
    EXPECT_FALSE(rig.commands.cancelNewest("player"));   // only the running "a" is left
    ASSERT_EQ(rig.commands.queuedCount("player"), 1u);
    EXPECT_EQ(rig.commands.queue("player")[0].targetId, "a");
}

TEST(PartyCommandRounds, AFullQueueRefusesByDefaultOrReplacesTheNewestWaitingCommand) {
    PartyCommandRig rig;
    TimedExecutor exec;
    exec.seconds = 10.0f;
    rig.commands.setExecutor(exec.fn());
    rig.commands.setMaxQueuedActions(4);   // the running action + three waiting
    PartyCommandController::RoundOptions o;
    o.roundSeconds = 3.0f;
    rig.commands.setRoundOptions(o);
    rig.commands.setCombatActive(true);
    for (const char* t : {"a", "b", "c", "d"})
        ASSERT_TRUE(rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", t));
    rig.commands.tick(0.1f);
    EXPECT_FALSE(rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "e"));
    o.replaceNewestWhenFull = true;
    rig.commands.setRoundOptions(o);
    EXPECT_TRUE(rig.commands.queueSelected(PartyCommandController::ActionType::Attack, "", "e"));
    std::vector<std::string> targets;
    for (const auto& c : rig.commands.queue("player")) targets.push_back(c.targetId);
    EXPECT_EQ(targets, (std::vector<std::string>{"a", "b", "c", "e"}));
    auto parsed = PartyCommandController::roundOptionsFromJson(nlohmann::json::parse(R"({"queue_full": "replace_newest"})"));
    EXPECT_TRUE(parsed.replaceNewestWhenFull);
}

TEST(PartyCommandRounds, ParsesTheGameJsonBlockAndNamesUnknownRules) {
    std::string error;
    auto o = PartyCommandController::roundOptionsFromJson(nlohmann::json::parse(
        R"({"round_seconds": 3, "default_attack": true, "auto_pause": {"round_start": true, "member_down": true}})"),
        &error);
    EXPECT_TRUE(error.empty()) << error;
    EXPECT_FLOAT_EQ(o.roundSeconds, 3.0f);
    EXPECT_TRUE(o.defaultAttack);
    EXPECT_TRUE(o.pauseOnRoundStart);
    EXPECT_TRUE(o.pauseOnMemberDown);
    EXPECT_FALSE(o.pauseOnQueueEmpty);
    // enemy_sighted is a rule since 2027-01-02; a near miss of a rule name is still named.
    PartyCommandController::roundOptionsFromJson(nlohmann::json::parse(
        R"({"auto_pause": {"member_dwn": true}})"), &error);
    EXPECT_NE(error.find("member_dwn"), std::string::npos);
}
