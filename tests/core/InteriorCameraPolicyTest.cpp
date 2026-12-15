#include <gtest/gtest.h>

#include "core/InteriorCameraPolicy.h"

using Phyxel::Core::InteriorCameraPolicy;

TEST(InteriorCameraPolicyTest, SelectsPriorityThenSmallestVolumeDeterministically) {
    InteriorCameraPolicy policy;
    ASSERT_EQ(policy.load(nlohmann::json::array({
        {{"id", "large"}, {"min", {{"x", 0}, {"y", 0}, {"z", 0}}},
         {"max", {{"x", 10}, {"y", 10}, {"z", 10}}}, {"priority", 2}, {"distance", 6}},
        {{"id", "small"}, {"min", {{"x", 2}, {"y", 2}, {"z", 2}}},
         {"max", {{"x", 8}, {"y", 8}, {"z", 8}}}, {"priority", 2}, {"distance", 4}}
    })), 2);
    const auto result = policy.resolve(glm::vec3(5.0f), 8.0f, 20.0f, -10.0f);
    ASSERT_TRUE(result.active);
    EXPECT_EQ(result.id, "small");
    EXPECT_FLOAT_EQ(result.distance, 4.0f);
}

TEST(InteriorCameraPolicyTest, BlendsAtBoundaryAndRestoresManualOrbitOutside) {
    InteriorCameraPolicy policy;
    policy.load(nlohmann::json::array({{{"id", "corridor"},
        {"min", {{"x", 0}, {"y", 0}, {"z", 0}}},
        {"max", {{"x", 10}, {"y", 4}, {"z", 10}}},
        {"distance", 3.0}, {"pitch", -18.0}, {"safeHeading", 90.0},
        {"headingInfluence", 0.5}, {"blendDistance", 2.0}}}));

    const auto edge = policy.resolve(glm::vec3(1.0f, 2.0f, 5.0f), 5.0f, 0.0f, -10.0f);
    EXPECT_FLOAT_EQ(edge.weight, 0.5f);
    EXPECT_FLOAT_EQ(edge.distance, 4.0f);
    EXPECT_FLOAT_EQ(edge.pitch, -14.0f);
    EXPECT_FLOAT_EQ(edge.yaw, 11.25f);

    const auto outside = policy.resolve(glm::vec3(12.0f, 2.0f, 5.0f), 5.0f, 37.0f, -7.0f);
    EXPECT_FALSE(outside.active);
    EXPECT_FLOAT_EQ(outside.distance, 5.0f);
    EXPECT_FLOAT_EQ(outside.yaw, 37.0f);
    EXPECT_FLOAT_EQ(outside.pitch, -7.0f);
}

TEST(InteriorCameraPolicyTest, SafeHeadingPreservesTheFullManualOrbit) {
    InteriorCameraPolicy policy;
    policy.load(nlohmann::json::array({{{"id", "interior"},
        {"min", {{"x", 0}, {"y", 0}, {"z", 0}}},
        {"max", {{"x", 10}, {"y", 10}, {"z", 10}}},
        {"safeHeading", 90.0}, {"headingInfluence", 1.0}}}));

    const auto opposite = policy.resolve(
        glm::vec3(5.0f), 5.0f, -90.0f, -10.0f);
    EXPECT_NEAR(opposite.yaw, -90.0f, 1.0e-4f);

    const auto left = policy.resolve(
        glm::vec3(5.0f), 5.0f, -90.1f, -10.0f);
    const auto right = policy.resolve(
        glm::vec3(5.0f), 5.0f, -89.9f, -10.0f);
    EXPECT_LT(std::abs(left.yaw - right.yaw), 0.4f);
}

TEST(InteriorCameraPolicyTest, InvalidOrInvertedVolumesAreSkipped) {
    InteriorCameraPolicy policy;
    EXPECT_EQ(policy.load(nlohmann::json::array({
        {{"id", "missing"}},
        {{"id", "inverted"}, {"min", {{"x", 2}, {"y", 0}, {"z", 0}}},
         {"max", {{"x", 1}, {"y", 1}, {"z", 1}}}}
    })), 0);
}
