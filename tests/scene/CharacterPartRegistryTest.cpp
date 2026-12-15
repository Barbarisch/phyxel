#include <gtest/gtest.h>

#include "core/CharacterVisualResolver.h"
#include "scene/CharacterPartRegistry.h"
#include "scene/AnimatedVoxelCharacter.h"

using namespace Phyxel;

class CharacterPartRegistryTest : public ::testing::Test {
protected:
    void SetUp() override { Scene::CharacterPartRegistry::instance().clear(); }
    void TearDown() override { Scene::CharacterPartRegistry::instance().clear(); }
};

TEST_F(CharacterPartRegistryTest, RejectsPartsThatCanChangeCollisionOrBypassAutomaticLod) {
    auto& registry = Scene::CharacterPartRegistry::instance();
    const nlohmann::json attachment = {{"bone", "Head"}, {"size", {0.1, 0.1, 0.1}}};
    EXPECT_EQ(registry.loadFromJson({{"templates", {
        {{"id", "solid"}, {"collision", "solid"}, {"attachments", {attachment}}},
        {{"id", "no_lod"}, {"lod", "disabled"}, {"attachments", {attachment}}}
    }}}), 0);
    EXPECT_EQ(registry.count(), 0u);
}

TEST_F(CharacterPartRegistryTest, ResolverComposesReferencesAndMaterialInstances) {
    auto& registry = Scene::CharacterPartRegistry::instance();
    ASSERT_EQ(registry.loadFromJson({{"templates", {{
        {"id", "badge"}, {"collision", "visual_only"}, {"lod", "automatic"},
        {"attachments", {{{"bone", "Spine2"}, {"label", "badge_plate"},
                          {"size", {0.2, 0.1, 0.02}}, {"color", {0.5, 0.5, 0.5, 1.0}},
                          {"roughness", 0.8}, {"metallic", 0.1}}}}
    }}}}), 1);

    const nlohmann::json def = {{"appearance", {
        {"attachments", nlohmann::json::array()},
        {"partRefs", {{{"id", "badge"},
                       {"material", {{"tint", {0.4, 0.8, 1.0}}, {"metallic", 0.9}}},
                       {"materials", {{"badge_plate", {{"roughness", 0.25}}}}}}}}
    }}};
    const auto visual = Core::CharacterVisualResolver::resolve(def, "Officer");
    ASSERT_EQ(visual.appearance.attachments.size(), 1u);
    const auto& badge = visual.appearance.attachments.front();
    EXPECT_EQ(badge.label, "badge_plate");
    EXPECT_NEAR(badge.color.r, 0.2f, 1e-6f);
    EXPECT_NEAR(badge.color.g, 0.4f, 1e-6f);
    EXPECT_NEAR(badge.color.b, 0.5f, 1e-6f);
    EXPECT_FLOAT_EQ(badge.roughness, 0.25f);
    EXPECT_FLOAT_EQ(badge.metallic, 0.9f);
}

TEST_F(CharacterPartRegistryTest, ReferencedPartsRemainCollisionNeutralAndEnterCharacterLod) {
    auto& registry = Scene::CharacterPartRegistry::instance();
    registry.ensureLoaded();
    nlohmann::json def = {{"appearance", {{"partRefs", {"humanoid_face_features",
                                                           "humanoid_soft_boots"}}}}};
    const auto visual = Core::CharacterVisualResolver::resolve(def, "Crew");

    Scene::AnimatedVoxelCharacter character(nullptr, glm::vec3(0.0f));
    character.setAppearance(visual.appearance);
    ASSERT_TRUE(character.loadModel("resources/animated_characters/humanoid.anim"));
    const float width = character.getControllerHalfWidth();
    ASSERT_GE(character.getAttachmentCount(), 3u);
    EXPECT_FLOAT_EQ(character.getControllerHalfWidth(), width);
    const auto& lod = character.getLodLevel(1);
    EXPECT_FALSE(lod.parts.empty());
    bool sawVisualGroup = false;
    for (const auto& group : lod.groups) sawVisualGroup |= group.boneGroupId >= 1000;
    EXPECT_TRUE(sawVisualGroup);
}
