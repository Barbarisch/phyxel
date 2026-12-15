#include <gtest/gtest.h>
#include "scene/CharacterAppearance.h"
#include <nlohmann/json.hpp>

using namespace Phyxel::Scene;

// ============================================================================
// Default / Factory
// ============================================================================

TEST(CharacterAppearanceTest, DefaultAppearanceMatchesOriginalColors) {
    auto app = CharacterAppearance::defaultAppearance();
    EXPECT_FLOAT_EQ(app.skinColor.r, 1.0f);
    EXPECT_FLOAT_EQ(app.skinColor.g, 0.8f);
    EXPECT_FLOAT_EQ(app.skinColor.b, 0.6f);
    EXPECT_FLOAT_EQ(app.torsoColor.r, 0.8f);
    EXPECT_FLOAT_EQ(app.torsoColor.g, 0.2f);
    EXPECT_FLOAT_EQ(app.legColor.b, 0.8f);
    EXPECT_FLOAT_EQ(app.heightScale, 1.0f);
    EXPECT_FLOAT_EQ(app.bulkScale, 1.0f);
    EXPECT_FLOAT_EQ(app.headScale, 1.0f);
    EXPECT_FLOAT_EQ(app.roughness, 0.5f);
    EXPECT_FLOAT_EQ(app.metallic, 0.0f);
}

// ============================================================================
// Bone → Color mapping
// ============================================================================

TEST(CharacterAppearanceTest, GetColorForBoneHead) {
    CharacterAppearance app;
    app.skinColor = glm::vec4(0.9f, 0.7f, 0.5f, 1.0f);
    EXPECT_EQ(app.getColorForBone("Head"), app.skinColor);
    EXPECT_EQ(app.getColorForBone("LeftHand"), app.skinColor);
    EXPECT_EQ(app.getColorForBone("RightHand"), app.skinColor);
}

TEST(CharacterAppearanceTest, GetColorForBoneArm) {
    CharacterAppearance app;
    app.armColor = glm::vec4(0.1f, 0.2f, 0.3f, 1.0f);
    EXPECT_EQ(app.getColorForBone("LeftArm"), app.armColor);
    EXPECT_EQ(app.getColorForBone("RightShoulder"), app.armColor);
}

TEST(CharacterAppearanceTest, GetColorForBoneLeg) {
    CharacterAppearance app;
    app.legColor = glm::vec4(0.4f, 0.5f, 0.6f, 1.0f);
    EXPECT_EQ(app.getColorForBone("LeftLeg"), app.legColor);
    EXPECT_EQ(app.getColorForBone("RightFoot"), app.legColor);
    EXPECT_EQ(app.getColorForBone("LeftThigh"), app.legColor);
}

TEST(CharacterAppearanceTest, GetColorForBoneTorso) {
    CharacterAppearance app;
    app.torsoColor = glm::vec4(0.7f, 0.8f, 0.9f, 1.0f);
    EXPECT_EQ(app.getColorForBone("Spine"), app.torsoColor);
    EXPECT_EQ(app.getColorForBone("Torso"), app.torsoColor);
    EXPECT_EQ(app.getColorForBone("Hips"), app.torsoColor);
    EXPECT_EQ(app.getColorForBone("Chest"), app.torsoColor);
    EXPECT_EQ(app.getColorForBone("Neck"), app.torsoColor);
}

TEST(CharacterAppearanceTest, GetColorForBoneCaseInsensitive) {
    CharacterAppearance app;
    auto headColor = app.getColorForBone("head");
    EXPECT_EQ(headColor, app.skinColor);
    auto armColor = app.getColorForBone("LEFTARM");
    EXPECT_EQ(armColor, app.armColor);
}

TEST(CharacterAppearanceTest, GetColorForBoneUnknownReturnsDefault) {
    CharacterAppearance app;
    app.defaultColor = glm::vec4(0.1f, 0.1f, 0.1f, 1.0f);
    EXPECT_EQ(app.getColorForBone("SomeBone"), app.defaultColor);
    EXPECT_EQ(app.getColorForBone("Root"), app.defaultColor);
}

// ============================================================================
// Seed-based generation
// ============================================================================

TEST(CharacterAppearanceTest, GenerateFromSeedIsDeterministic) {
    auto a1 = CharacterAppearance::generateFromSeed("Alice");
    auto a2 = CharacterAppearance::generateFromSeed("Alice");
    EXPECT_EQ(a1.skinColor, a2.skinColor);
    EXPECT_EQ(a1.torsoColor, a2.torsoColor);
    EXPECT_EQ(a1.armColor, a2.armColor);
    EXPECT_EQ(a1.legColor, a2.legColor);
    EXPECT_FLOAT_EQ(a1.heightScale, a2.heightScale);
    EXPECT_FLOAT_EQ(a1.bulkScale, a2.bulkScale);
}

TEST(CharacterAppearanceTest, DifferentNamesDifferentAppearances) {
    auto a = CharacterAppearance::generateFromSeed("Alice");
    auto b = CharacterAppearance::generateFromSeed("Bob");
    // At least one color should differ (extremely unlikely to collide)
    bool anyDiff = (a.torsoColor != b.torsoColor) ||
                   (a.armColor != b.armColor) ||
                   (a.legColor != b.legColor) ||
                   (a.skinColor != b.skinColor);
    EXPECT_TRUE(anyDiff);
}

TEST(CharacterAppearanceTest, RoleAffectsAppearance) {
    auto plain = CharacterAppearance::generateFromSeed("Guard1");
    auto guard = CharacterAppearance::generateFromSeed("Guard1", "guard");
    // Guard role should override the palette selection, so at least one color differs
    bool anyDiff = (plain.torsoColor != guard.torsoColor) ||
                   (plain.bulkScale != guard.bulkScale);
    EXPECT_TRUE(anyDiff);
}

TEST(CharacterAppearanceTest, BlacksmithIsBulky) {
    auto smith = CharacterAppearance::generateFromSeed("Olaf", "blacksmith");
    EXPECT_GT(smith.bulkScale, 1.0f);
}

// ============================================================================
// JSON round-trip
// ============================================================================

TEST(CharacterAppearanceTest, JsonRoundTrip) {
    CharacterAppearance original;
    original.skinColor = glm::vec4(0.9f, 0.7f, 0.5f, 1.0f);
    original.torsoColor = glm::vec4(0.1f, 0.2f, 0.3f, 1.0f);
    original.armColor = glm::vec4(0.4f, 0.5f, 0.6f, 1.0f);
    original.legColor = glm::vec4(0.7f, 0.8f, 0.9f, 1.0f);
    original.heightScale = 1.1f;
    original.bulkScale = 0.9f;
    original.headScale = 1.2f;
    original.roughness = 0.82f;
    original.metallic = 0.06f;
    original.attachments.push_back({
        "Head",
        glm::vec3(0.32f, 0.28f, 0.30f),
        glm::vec3(0.0f, 0.12f, -0.1f),
        glm::vec4(0.2f, 0.1f, 0.1f, 1.0f),
        "helmet_shell",
        glm::vec3(8.0f, -12.0f, 4.0f),
        "tapered",
        glm::vec3(0.55f, 1.0f, 0.7f)
    });
    original.attachments[0].roughness = 0.28f;
    original.attachments[0].metallic = 0.74f;

    auto j = original.toJson();
    auto restored = CharacterAppearance::fromJson(j);

    EXPECT_EQ(restored.skinColor, original.skinColor);
    EXPECT_EQ(restored.torsoColor, original.torsoColor);
    EXPECT_EQ(restored.armColor, original.armColor);
    EXPECT_EQ(restored.legColor, original.legColor);
    EXPECT_FLOAT_EQ(restored.heightScale, original.heightScale);
    EXPECT_FLOAT_EQ(restored.bulkScale, original.bulkScale);
    EXPECT_FLOAT_EQ(restored.headScale, original.headScale);
    EXPECT_FLOAT_EQ(restored.roughness, original.roughness);
    EXPECT_FLOAT_EQ(restored.metallic, original.metallic);
    ASSERT_EQ(restored.attachments.size(), 1u);
    EXPECT_EQ(restored.attachments[0].bone, "Head");
    EXPECT_EQ(restored.attachments[0].size, original.attachments[0].size);
    EXPECT_EQ(restored.attachments[0].offset, original.attachments[0].offset);
    EXPECT_EQ(restored.attachments[0].color, original.attachments[0].color);
    EXPECT_EQ(restored.attachments[0].label, "helmet_shell");
    EXPECT_EQ(restored.attachments[0].rotationDegrees,
              original.attachments[0].rotationDegrees);
    EXPECT_EQ(restored.attachments[0].shape, "tapered");
    EXPECT_EQ(restored.attachments[0].tipScale,
              original.attachments[0].tipScale);
    EXPECT_FLOAT_EQ(restored.attachments[0].roughness,
                    original.attachments[0].roughness);
    EXPECT_FLOAT_EQ(restored.attachments[0].metallic,
                    original.attachments[0].metallic);
}

TEST(CharacterAppearanceTest, AttachmentArrayReplacesBaseAndClampsUnsafeExtents) {
    CharacterAppearance base;
    base.attachments.push_back({"Head", glm::vec3(0.1f), glm::vec3(0.0f),
                                glm::vec4(1.0f), "old"});
    nlohmann::json j = {
        {"attachments", nlohmann::json::array({
            {
                {"bone", "Spine2"},
                {"size", {4.0f, 0.0f, 0.25f}},
                {"offset", {8.0f, -8.0f, 0.0f}},
                {"rotation", {270.0f, -361.0f, 45.0f}},
                {"shape", "cone"},
                {"tipScale", {0.0f, 4.0f, -1.0f}},
                {"roughness", 4.0f},
                {"metallic", -1.0f},
                {"color", {0.1f, 0.2f, 0.3f, 1.0f}},
                {"label", "chest_plate"}
            },
            {{"label", "missing_bone"}}
        })}
    };

    auto app = CharacterAppearance::fromJson(j, base);
    ASSERT_EQ(app.attachments.size(), 1u);
    EXPECT_EQ(app.attachments[0].bone, "Spine2");
    EXPECT_EQ(app.attachments[0].size, glm::vec3(2.0f, 0.01f, 0.25f));
    EXPECT_EQ(app.attachments[0].offset, glm::vec3(4.0f, -4.0f, 0.0f));
    EXPECT_EQ(app.attachments[0].rotationDegrees,
              glm::vec3(180.0f, -180.0f, 45.0f));
    EXPECT_EQ(app.attachments[0].shape, "box");
    EXPECT_EQ(app.attachments[0].tipScale, glm::vec3(0.05f, 1.0f, 0.05f));
    EXPECT_EQ(app.attachments[0].color, glm::vec4(0.1f, 0.2f, 0.3f, 1.0f));
    EXPECT_FLOAT_EQ(app.attachments[0].roughness, 1.0f);
    EXPECT_FLOAT_EQ(app.attachments[0].metallic, 0.0f);
}

TEST(CharacterAppearanceTest, RoundedAttachmentShapeParsesAndRoundTrips) {
    nlohmann::json j = {
        {"attachments", nlohmann::json::array({{
            {"bone", "Head"},
            {"size", {0.24f, 0.30f, 0.22f}},
            {"shape", "RoUnDeD"},
            {"label", "rounded_head"}
        }})}
    };

    const auto app = CharacterAppearance::fromJson(j);
    ASSERT_EQ(app.attachments.size(), 1u);
    EXPECT_EQ(app.attachments[0].shape, "rounded");

    const auto restored = CharacterAppearance::fromJson(app.toJson());
    ASSERT_EQ(restored.attachments.size(), 1u);
    EXPECT_EQ(restored.attachments[0].shape, "rounded");
    EXPECT_EQ(restored.attachments[0].size, glm::vec3(0.24f, 0.30f, 0.22f));
}

TEST(CharacterAppearanceTest, CapsuleAttachmentShapeParsesAndRoundTrips) {
    nlohmann::json j = {
        {"attachments", nlohmann::json::array({{
            {"bone", "LeftArm"},
            {"size", {0.14f, 0.28f, 0.14f}},
            {"shape", "CAPSULE"},
            {"label", "sleeve"}
        }})}
    };

    const auto app = CharacterAppearance::fromJson(j);
    ASSERT_EQ(app.attachments.size(), 1u);
    EXPECT_EQ(app.attachments[0].shape, "capsule");

    const auto restored = CharacterAppearance::fromJson(app.toJson());
    ASSERT_EQ(restored.attachments.size(), 1u);
    EXPECT_EQ(restored.attachments[0].shape, "capsule");
    EXPECT_EQ(restored.attachments[0].size, glm::vec3(0.14f, 0.28f, 0.14f));
}

TEST(CharacterAppearanceTest, FacetedAttachmentShapeParsesAndRoundTrips) {
    nlohmann::json j = {
        {"attachments", nlohmann::json::array({{
            {"bone", "Spine2"},
            {"size", {0.36f, 0.40f, 0.22f}},
            {"shape", "FaCeTeD"},
            {"tipScale", {1.12f, 1.0f, 0.88f}},
            {"label", "tunic"}
        }})}
    };

    const auto app = CharacterAppearance::fromJson(j);
    ASSERT_EQ(app.attachments.size(), 1u);
    EXPECT_EQ(app.attachments[0].shape, "faceted");

    const auto restored = CharacterAppearance::fromJson(app.toJson());
    ASSERT_EQ(restored.attachments.size(), 1u);
    EXPECT_EQ(restored.attachments[0].shape, "faceted");
    EXPECT_EQ(restored.attachments[0].tipScale,
              glm::vec3(1.12f, 1.0f, 0.88f));
}

TEST(CharacterAppearanceTest, ClusterAttachmentRoundTripsColoredBoundedParts) {
    nlohmann::json j = {
        {"attachments", nlohmann::json::array({{
            {"bone", "Head"},
            {"shape", "cluster"},
            {"offset", {0.0f, 0.1f, -0.1f}},
            {"color", {0.2f, 0.3f, 0.4f, 1.0f}},
            {"roughness", 0.76f},
            {"metallic", 0.12f},
            {"label", "face"},
            {"parts", nlohmann::json::array({
                {{"size", {0.04f, 0.02f, 0.01f}},
                 {"offset", {-0.07f, 0.04f, -0.16f}},
                 {"color", {0.05f, 0.06f, 0.07f, 1.0f}},
                 {"roughness", 0.91f},
                 {"metallic", 0.02f},
                 {"label", "left_eye"}},
                {{"size", {3.0f, 0.0f, 0.03f}},
                 {"offset", {8.0f, -8.0f, 0.0f}},
                 {"label", "nose"}}
            })}
        }})}
    };

    const auto app = CharacterAppearance::fromJson(j);
    ASSERT_EQ(app.attachments.size(), 1u);
    const auto& cluster = app.attachments.front();
    EXPECT_EQ(cluster.shape, "cluster");
    ASSERT_EQ(cluster.parts.size(), 2u);
    EXPECT_EQ(cluster.parts[0].label, "left_eye");
    EXPECT_EQ(cluster.parts[0].color, glm::vec4(0.05f, 0.06f, 0.07f, 1.0f));
    EXPECT_FLOAT_EQ(cluster.parts[0].roughness, 0.91f);
    EXPECT_FLOAT_EQ(cluster.parts[0].metallic, 0.02f);
    EXPECT_EQ(cluster.parts[1].size, glm::vec3(2.0f, 0.01f, 0.03f));
    EXPECT_EQ(cluster.parts[1].offset, glm::vec3(4.0f, -4.0f, 0.0f));
    EXPECT_EQ(cluster.parts[1].color, cluster.color)
        << "a cluster part without a color inherits the attachment color";
    EXPECT_FLOAT_EQ(cluster.parts[1].roughness, cluster.roughness);
    EXPECT_FLOAT_EQ(cluster.parts[1].metallic, cluster.metallic);

    const auto restored = CharacterAppearance::fromJson(app.toJson());
    ASSERT_EQ(restored.attachments.size(), 1u);
    ASSERT_EQ(restored.attachments[0].parts.size(), 2u);
    EXPECT_EQ(restored.attachments[0].parts[0].size, cluster.parts[0].size);
    EXPECT_EQ(restored.attachments[0].parts[0].offset, cluster.parts[0].offset);
    EXPECT_EQ(restored.attachments[0].parts[0].color, cluster.parts[0].color);
    EXPECT_EQ(restored.attachments[0].parts[0].label, "left_eye");
    EXPECT_FLOAT_EQ(restored.attachments[0].parts[0].roughness,
                    cluster.parts[0].roughness);
    EXPECT_FLOAT_EQ(restored.attachments[0].parts[0].metallic,
                    cluster.parts[0].metallic);
}

TEST(CharacterAppearanceTest, FromJsonPartialFields) {
    nlohmann::json j = {
        {"skinColor", {{"r", 0.5f}, {"g", 0.5f}, {"b", 0.5f}, {"a", 1.0f}}},
        {"heightScale", 1.3f}
    };
    auto app = CharacterAppearance::fromJson(j);
    EXPECT_FLOAT_EQ(app.skinColor.r, 0.5f);
    EXPECT_FLOAT_EQ(app.heightScale, 1.3f);
    // Unspecified fields should use defaults
    EXPECT_FLOAT_EQ(app.torsoColor.r, 0.8f); // default
    EXPECT_FLOAT_EQ(app.bulkScale, 1.0f);    // default
}

TEST(CharacterAppearanceTest, FromJsonEmpty) {
    auto app = CharacterAppearance::fromJson(nlohmann::json::object());
    auto def = CharacterAppearance::defaultAppearance();
    EXPECT_EQ(app.skinColor, def.skinColor);
    EXPECT_EQ(app.torsoColor, def.torsoColor);
    EXPECT_FLOAT_EQ(app.heightScale, def.heightScale);
}
