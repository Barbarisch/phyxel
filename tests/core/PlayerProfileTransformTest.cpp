// save_player / load_player round-trip the player's transform and camera mode (feedback EndarSpire2 2026-12-26:
// load_player restored health/inventory but left the player and a free camera where they were).
#include <gtest/gtest.h>
#include "core/PlayerProfile.h"

using Phyxel::Core::PlayerProfile;

TEST(PlayerProfileTransform, PlayerTransformAndCameraModeSurviveAJsonRoundTrip) {
    PlayerProfile a;
    a.hasPlayerTransform = true;
    a.playerPosition = glm::vec3(15.42f, 30.75f, 20.12f);
    a.playerYaw = 1.5f;
    a.cameraMode = "third_person";
    a.cameraPosition = glm::vec3(15.4f, 32.6f, 16.3f);
    a.cameraYaw = 90.0f;
    a.cameraPitch = -12.0f;

    PlayerProfile b;
    b.fromJson(a.toJson());
    EXPECT_TRUE(b.hasPlayerTransform);
    EXPECT_FLOAT_EQ(b.playerPosition.x, 15.42f);
    EXPECT_FLOAT_EQ(b.playerPosition.y, 30.75f);
    EXPECT_FLOAT_EQ(b.playerPosition.z, 20.12f);
    EXPECT_FLOAT_EQ(b.playerYaw, 1.5f);
    EXPECT_EQ(b.cameraMode, "third_person");
    EXPECT_FLOAT_EQ(b.cameraYaw, 90.0f);
    EXPECT_FLOAT_EQ(b.cameraPitch, -12.0f);
}

TEST(PlayerProfileTransform, AnOlderSaveHasNoTransformSoALoadLeavesThePlayerAlone) {
    // a save written before 2026-12-26: camera pose without "mode", no "player"
    const nlohmann::json old = {{"camera", {{"x", 1.0}, {"y", 2.0}, {"z", 3.0}, {"yaw", 10.0}, {"pitch", -5.0}}},
                                {"health", 80.0}};
    PlayerProfile p;
    p.hasPlayerTransform = true;          // stale state from an earlier load must not survive
    p.cameraMode = "free";
    p.fromJson(old);
    EXPECT_FALSE(p.hasPlayerTransform);
    EXPECT_TRUE(p.cameraMode.empty());
    EXPECT_FLOAT_EQ(p.cameraYaw, 10.0f);
    EXPECT_FLOAT_EQ(p.health, 80.0f);
}

TEST(PlayerProfileTransform, AProfileWithoutAPlayerSavesNullNotZeroes) {
    PlayerProfile p;   // no character at save time
    const auto j = p.toJson();
    ASSERT_TRUE(j.contains("player"));
    EXPECT_TRUE(j["player"].is_null());
}
