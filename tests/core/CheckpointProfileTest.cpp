// Checkpoint save (EndarSpire2 2026-12-27): the player profile carries story state, objectives and the scene
// id, so load_player restores progression with the player. Old saves without them load as "not present".
#include <gtest/gtest.h>
#include "core/PlayerProfile.h"
#include "core/ObjectiveTracker.h"

using namespace Phyxel::Core;

TEST(CheckpointProfile, StoryObjectivesAndSceneRoundTripThroughJson) {
    ObjectiveTracker t;
    t.addObjective("equip_for_escape", "Equip for escape");
    PlayerProfile p;
    p.storyData = {{"worldState", {{"variables", nlohmann::json::object()}}}};
    p.objectiveData = t.toJson();
    p.sceneId = "endar_spire";

    PlayerProfile q;
    q.fromJson(p.toJson());
    EXPECT_EQ(q.sceneId, "endar_spire");
    EXPECT_TRUE(q.storyData.is_object());
    ObjectiveTracker r;
    r.fromJson(q.objectiveData);
    ASSERT_NE(r.getObjective("equip_for_escape"), nullptr);

    // Completing after the save and restoring brings back the saved (active) status.
    t.completeObjective("equip_for_escape");
    t.fromJson(q.objectiveData);
    EXPECT_FALSE(t.getObjective("equip_for_escape")->status == Objective::Status::Completed);
}

TEST(CheckpointProfile, AnOldSaveHasNoCheckpointFields) {
    PlayerProfile q;
    q.storyData = {{"x", 1}};
    q.fromJson({{"health", 50.0}});
    EXPECT_TRUE(q.storyData.is_null());
    EXPECT_TRUE(q.objectiveData.is_null());
    EXPECT_TRUE(q.sceneId.empty());
}
