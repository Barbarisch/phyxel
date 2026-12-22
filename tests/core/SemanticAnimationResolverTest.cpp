#include <gtest/gtest.h>

#include "core/SemanticAnimationResolver.h"

using Phyxel::Core::SemanticAnimationResolver;
using Phyxel::Scene::AnimatedCharacterState;
using Phyxel::Scene::AnimatedVoxelCharacter;
using nlohmann::json;

namespace {
std::unique_ptr<AnimatedVoxelCharacter> humanoid() {
    auto character = std::make_unique<AnimatedVoxelCharacter>(nullptr, glm::vec3(0.0f));
    EXPECT_TRUE(character->loadModel("resources/animated_characters/humanoid.anim"));
    return character;
}
}

TEST(SemanticAnimationResolverTest, LoadsRigIndependentDefinitionsAndFallbacks) {
    SemanticAnimationResolver resolver;
    std::vector<std::string> errors;
    EXPECT_EQ(resolver.loadFromJson({
        {"command_ready", {{"state", "preview"},
                           {"clips", json::array({"missing", "point"})},
                           {"loop", false}, {"exit_state", "idle"}}},
    }, &errors), 1);
    EXPECT_TRUE(errors.empty());
    auto character = humanoid();
    const auto result = resolver.resolve("command-ready", *character);
    EXPECT_TRUE(result.valid);
    EXPECT_EQ(result.clip, "point");
    EXPECT_FALSE(result.loop);
}

TEST(SemanticAnimationResolverTest, WeaponReadyUsesHeldGripAdditiveLayer) {
    SemanticAnimationResolver resolver;
    auto character = humanoid();
    auto factors = character->compositionFactors();
    factors.grip = "1h";
    character->setCompositionFactors(factors);
    const auto result = resolver.resolve("weapon_ready", *character);
    EXPECT_TRUE(result.valid);
    EXPECT_TRUE(result.usesCurrentGripLayer);
    const auto handle = resolver.apply("weapon_ready", *character);
    ASSERT_TRUE(handle.valid);
    character->update(0.25f);
    ASSERT_FALSE(character->activeLayers().empty());
    const auto& clips = character->getAnimationClips();
    EXPECT_EQ(clips[character->activeLayers().front().clipIndex].name, "carry_1h");
}

TEST(SemanticAnimationResolverTest, OneShotPublishesCompletionAndExitRestoresState) {
    SemanticAnimationResolver resolver;
    auto character = humanoid();
    const auto handle = resolver.apply("point", *character);
    ASSERT_TRUE(handle.valid);
    EXPECT_EQ(character->getAnimationState(), AnimatedCharacterState::Preview);
    EXPECT_FALSE(character->previewAnimationLoops());
    character->update(character->getAnimationDuration() + 0.1f);
    EXPECT_TRUE(character->isPreviewAnimationComplete());
    resolver.exit(handle, *character);
    EXPECT_EQ(character->getAnimationState(), AnimatedCharacterState::Idle);
    EXPECT_FALSE(character->isPreviewAnimationComplete());
}

TEST(SemanticAnimationResolverTest, InvalidStatesAreRejectedWithoutReplacingBuiltins) {
    SemanticAnimationResolver resolver;
    std::vector<std::string> errors;
    EXPECT_EQ(resolver.loadFromJson({{"bad", {{"state", "hoverboard"}}}}, &errors), 0);
    EXPECT_FALSE(errors.empty());
    EXPECT_NE(resolver.definition("weapon_ready"), nullptr);
}

TEST(SemanticAnimationResolverTest, RangedSequenceHasRigIndependentBuiltins) {
    SemanticAnimationResolver resolver;
    EXPECT_NE(resolver.definition("ranged_stance"), nullptr);
    EXPECT_NE(resolver.definition("ranged_draw"), nullptr);
    EXPECT_NE(resolver.definition("ranged_aim"), nullptr);
    EXPECT_NE(resolver.definition("ranged_release"), nullptr);
}

// A direct clip Preview must be leavable without a gameplay input: stopPreview() hands the actor back to the state
// machine, and a one-shot played to "return to gameplay" does so by itself when it ends (feedback 2026-12-21: moving
// the actor or releasing injected input left it in Preview indefinitely).
TEST(SemanticAnimationResolverTest, PreviewCanBeStoppedOrReturnToGameplayOnItsOwn) {
    auto character = humanoid();
    ASSERT_TRUE(character->playPreviewAnimation("point", /*loop=*/false));
    character->update(character->getAnimationDuration() + 0.1f);
    character->update(0.1f);
    EXPECT_EQ(character->getAnimationState(), AnimatedCharacterState::Preview);   // a plain one-shot holds
    EXPECT_TRUE(character->stopPreview());
    EXPECT_EQ(character->getAnimationState(), AnimatedCharacterState::Idle);
    EXPECT_FALSE(character->stopPreview());                                        // nothing left to stop

    ASSERT_TRUE(character->playPreviewAnimation("point", /*loop=*/false));
    character->setPreviewReturnsToGameplay(true);
    character->update(0.05f);
    EXPECT_EQ(character->getAnimationState(), AnimatedCharacterState::Preview);   // still playing
    character->update(character->getAnimationDuration() + 0.1f);
    character->update(0.1f);
    EXPECT_EQ(character->getAnimationState(), AnimatedCharacterState::Idle);      // handed back by itself
}
