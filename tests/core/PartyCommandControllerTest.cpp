#include <gtest/gtest.h>

#include "core/Party.h"
#include "core/PartyCommandController.h"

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
