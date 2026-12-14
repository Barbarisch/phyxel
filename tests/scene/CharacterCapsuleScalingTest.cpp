#include <gtest/gtest.h>
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/AppearancePresetRegistry.h"

using namespace Phyxel::Scene;

// Phase B (docs/CharacterLibraryPlan.md): collision must match the body.
// Capsule half-width was hardcoded 0.25 and step height fixed at 4/9 for every
// character regardless of proportions — a goliath collided like a halfling.
// These tests pin the scaled behavior. Characters are constructed without a
// physics world (loadModel/resizeController don't need one); tests run from
// the repo root so humanoid.anim and the preset JSON load.

namespace {

AnimatedVoxelCharacter* makeCharacter(const char* presetId) {
    auto& presets = AppearancePresetRegistry::instance();
    presets.ensureLoaded();
    auto* ch = new AnimatedVoxelCharacter(nullptr, glm::vec3(0.0f));
    if (presetId) {
        const auto* preset = presets.getPreset(presetId);
        EXPECT_NE(preset, nullptr) << presetId;
        if (preset) ch->setAppearance(*preset);
    }
    EXPECT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
    return ch;
}

} // namespace

TEST(CharacterCapsuleScaling, StandardKeepsLegacyCapsuleAndStep) {
    // Golden: an unproportioned character must keep the exact legacy values —
    // no behavior change for every existing standard human in shipped content.
    std::unique_ptr<AnimatedVoxelCharacter> ch(makeCharacter(nullptr));
    EXPECT_NEAR(ch->getControllerHalfWidth(), 0.25f, 0.01f);
    EXPECT_NEAR(ch->getMaxStepHeight(), 4.0f / 9.0f, 0.01f);
}

TEST(CharacterCapsuleScaling, AppearanceDetailsResolveFriendlyBoneAliases) {
    CharacterAppearance app;
    app.attachments.push_back({"Head", glm::vec3(0.3f), glm::vec3(0.0f),
                               glm::vec4(0.2f, 0.2f, 0.2f, 1.0f), "helmet"});
    app.attachments.push_back({"NoSuchBone", glm::vec3(0.1f), glm::vec3(0.0f),
                               glm::vec4(1.0f), "invalid"});

    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f));
    ch.setAppearance(app);
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    EXPECT_EQ(ch.getAttachmentCount(), 1u)
        << "the namespaced humanoid Head should resolve while an unknown bone is skipped";
}

TEST(CharacterCapsuleScaling, AppearanceDetailAppliesBoneLocalRotation) {
    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    const int baseline = ch.attachToBone(
        "Head", glm::vec3(0.3f), glm::vec3(0.0f), glm::vec4(1.0f),
        "baseline_detail");
    const int attachment = ch.attachToBone(
        "Head", glm::vec3(0.3f), glm::vec3(0.0f), glm::vec4(1.0f),
        "angled_detail", glm::vec3(0.0f, 0.0f, 45.0f));
    ASSERT_GT(baseline, 0);
    ASSERT_GT(attachment, 0);

    ch.update(0.0f);
    glm::vec3 baselinePosition, position;
    glm::quat baselineRotation, rotation;
    ASSERT_TRUE(ch.getAttachmentTransform(
        baseline, baselinePosition, baselineRotation));
    ASSERT_TRUE(ch.getAttachmentTransform(attachment, position, rotation));
    const glm::quat localRotation = glm::inverse(baselineRotation) * rotation;
    const glm::vec3 localX = localRotation * glm::vec3(1.0f, 0.0f, 0.0f);
    EXPECT_NEAR(localX.y, std::sqrt(0.5f), 0.02f);
}

TEST(CharacterCapsuleScaling, TransformOnlyAttachmentUsesTheRenderedBoneFrame) {
    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f, 10.0f, 0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    const int attachment = ch.attachToBone(
        "RightHand", glm::vec3(0.02f), glm::vec3(0.0f), glm::vec4(0.0f),
        "held_item_anchor");
    ASSERT_GT(attachment, 0);

    // With no terrain the controller falls while the visual body spring lags.
    // This is the exact condition that made a held sword move on a different
    // vertical origin from the visible hand.
    ch.update(1.0f / 30.0f);
    ch.update(1.0f / 30.0f);

    glm::vec3 attachmentPos, bonePos;
    glm::quat attachmentRot, boneRot;
    ASSERT_TRUE(ch.getAttachmentTransform(attachment, attachmentPos, attachmentRot));
    ASSERT_TRUE(ch.getBoneWorldTransform("RightHand", bonePos, boneRot));
    EXPECT_NEAR(glm::length(attachmentPos - bonePos), 0.0f, 1.0e-5f)
        << "a transform-only held-item anchor must share the rendered hand frame";
    EXPECT_NEAR(std::abs(glm::dot(attachmentRot, boneRot)), 1.0f, 1.0e-5f);
}

TEST(CharacterCapsuleScaling, TaperedAppearanceDetailBuildsSteppedVoxelForm) {
    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    const size_t baseParts = ch.getParts().size();
    const float baseHalfWidth = ch.getControllerHalfWidth();
    const int attachment = ch.attachToBone(
        "Head", glm::vec3(0.4f, 0.4f, 0.3f), glm::vec3(0.0f),
        glm::vec4(1.0f), "tapered_hair", glm::vec3(0.0f),
        "tapered", glm::vec3(0.5f, 1.0f, 0.6f));
    ASSERT_GT(attachment, 0);

    ASSERT_EQ(ch.getParts().size(), baseParts + 4u);
    const auto& bottom = ch.getParts()[baseParts];
    const auto& top = ch.getParts()[baseParts + 3u];
    EXPECT_FLOAT_EQ(bottom.scale.y, 0.1f);
    EXPECT_FLOAT_EQ(top.scale.y, 0.1f);
    EXPECT_LT(top.scale.x, bottom.scale.x);
    EXPECT_LT(top.scale.z, bottom.scale.z);
    EXPECT_LT(bottom.offset.y, top.offset.y);
    EXPECT_FLOAT_EQ(ch.getControllerHalfWidth(), baseHalfWidth)
        << "visual taper must not change character collision";

    ch.detachFromBone(attachment);
    EXPECT_EQ(ch.getParts().size(), baseParts);
}

TEST(CharacterCapsuleScaling, RoundedAppearanceDetailBuildsCompactVoxelEllipsoid) {
    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    const size_t baseParts = ch.getParts().size();
    const float baseHalfWidth = ch.getControllerHalfWidth();
    const int attachment = ch.attachToBone(
        "Head", glm::vec3(0.30f, 0.50f, 0.30f), glm::vec3(0.0f),
        glm::vec4(0.8f, 0.6f, 0.5f, 1.0f), "rounded_head",
        glm::vec3(0.0f), "rounded");
    ASSERT_GT(attachment, 0);

    ASSERT_EQ(ch.getParts().size(), baseParts + 21u);
    size_t centreCount = 0;
    for (size_t i = baseParts; i < ch.getParts().size(); ++i) {
        const auto& part = ch.getParts()[i];
        EXPECT_EQ(part.boneGroupId, attachment + 1000);
        EXPECT_NEAR(part.scale.x, 0.10f, 1e-6f);
        EXPECT_NEAR(part.scale.y, 0.10f, 1e-6f);
        EXPECT_NEAR(part.scale.z, 0.10f, 1e-6f);
        if (glm::length(part.offset) < 1e-6f) ++centreCount;
    }
    EXPECT_EQ(centreCount, 1u);
    EXPECT_FLOAT_EQ(ch.getControllerHalfWidth(), baseHalfWidth)
        << "rounded visual topology must not change character collision";

    ch.detachFromBone(attachment);
    EXPECT_EQ(ch.getParts().size(), baseParts);
}

TEST(CharacterCapsuleScaling, CapsuleAppearanceDetailBuildsFiveSliceVisualContour) {
    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    const size_t baseParts = ch.getParts().size();
    const float baseHalfWidth = ch.getControllerHalfWidth();
    const int attachment = ch.attachToBone(
        "LeftArm", glm::vec3(0.20f, 0.50f, 0.16f), glm::vec3(0.0f),
        glm::vec4(0.2f, 0.3f, 0.4f, 1.0f), "sleeve",
        glm::vec3(0.0f), "capsule");
    ASSERT_GT(attachment, 0);

    ASSERT_EQ(ch.getParts().size(), baseParts + 5u);
    const auto& first = ch.getParts()[baseParts];
    const auto& middle = ch.getParts()[baseParts + 2u];
    const auto& last = ch.getParts()[baseParts + 4u];
    EXPECT_NEAR(first.scale.x, 0.124f, 1e-6f);
    EXPECT_NEAR(middle.scale.x, 0.20f, 1e-6f);
    EXPECT_NEAR(last.scale.x, first.scale.x, 1e-6f);
    EXPECT_NEAR(first.scale.y, 0.10f, 1e-6f);
    EXPECT_LT(first.offset.y, middle.offset.y);
    EXPECT_LT(middle.offset.y, last.offset.y);
    EXPECT_EQ(first.boneGroupId, last.boneGroupId);
    EXPECT_FLOAT_EQ(ch.getControllerHalfWidth(), baseHalfWidth)
        << "capsule visual contour must not change character collision";

    ch.detachFromBone(attachment);
    EXPECT_EQ(ch.getParts().size(), baseParts);
}

TEST(CharacterCapsuleScaling, FacetedAppearanceDetailBuildsSolidTaperedCrossSections) {
    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    const size_t baseParts = ch.getParts().size();
    const float baseHalfWidth = ch.getControllerHalfWidth();
    const int attachment = ch.attachToBone(
        "Spine2", glm::vec3(0.36f, 0.40f, 0.24f), glm::vec3(0.0f),
        glm::vec4(0.15f, 0.22f, 0.28f, 1.0f), "faceted_tunic",
        glm::vec3(0.0f), "faceted", glm::vec3(1.2f, 1.0f, 0.8f));
    ASSERT_GT(attachment, 0);

    ASSERT_EQ(ch.getParts().size(), baseParts + 25u);
    const auto& bottomCentre = ch.getParts()[baseParts];
    const auto& bottomLeft = ch.getParts()[baseParts + 1u];
    const auto& topCentre = ch.getParts()[baseParts + 20u];
    const auto& topFront = ch.getParts()[baseParts + 24u];
    EXPECT_LT(bottomLeft.offset.x, 0.0f);
    EXPECT_GT(topFront.offset.z, 0.0f);
    EXPECT_LT(bottomCentre.offset.y, topCentre.offset.y);
    EXPECT_GT(topCentre.scale.x, bottomCentre.scale.x);
    EXPECT_LT(topCentre.scale.z, bottomCentre.scale.z);
    EXPECT_EQ(bottomCentre.boneGroupId, topFront.boneGroupId);
    EXPECT_FLOAT_EQ(ch.getControllerHalfWidth(), baseHalfWidth)
        << "faceted visual topology must not change character collision";

    ch.detachFromBone(attachment);
    EXPECT_EQ(ch.getParts().size(), baseParts);
}

TEST(CharacterCapsuleScaling, ClusterAppearanceDetailBuildsOneAnimatedPartGroup) {
    AnimatedVoxelCharacter ch(nullptr, glm::vec3(0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    const size_t baseParts = ch.getParts().size();
    const float baseHalfWidth = ch.getControllerHalfWidth();
    std::vector<AppearanceAttachmentPart> clusterParts = {
        {glm::vec3(0.20f, 0.08f, 0.03f), glm::vec3(-0.08f, 0.05f, -0.16f),
         glm::vec4(0.05f, 0.06f, 0.07f, 1.0f), "eye_bar"},
        {glm::vec3(0.04f, 0.07f, 0.04f), glm::vec3(0.0f, -0.02f, -0.17f),
         glm::vec4(0.7f, 0.5f, 0.4f, 1.0f), "nose"},
    };
    const int attachment = ch.attachToBone(
        "Head", glm::vec3(0.01f), glm::vec3(0.0f), glm::vec4(0.0f),
        "face_cluster", glm::vec3(0.0f), "cluster", glm::vec3(1.0f),
        clusterParts, 0.84f, 0.18f);
    ASSERT_GT(attachment, 0);

    ASSERT_EQ(ch.getParts().size(), baseParts + 2u);
    EXPECT_EQ(ch.getParts()[baseParts].name, "eye_bar");
    EXPECT_EQ(ch.getParts()[baseParts + 1].name, "nose");
    EXPECT_EQ(ch.getParts()[baseParts].color, clusterParts[0].color);
    EXPECT_EQ(ch.getParts()[baseParts + 1].offset, clusterParts[1].offset);
    EXPECT_FLOAT_EQ(ch.getParts()[baseParts].roughness, 0.5f)
        << "explicit cluster-part defaults remain authoritative";
    EXPECT_FLOAT_EQ(ch.getParts()[baseParts].metallic, 0.0f);
    EXPECT_EQ(ch.getParts()[baseParts].boneGroupId,
              ch.getParts()[baseParts + 1].boneGroupId);
    EXPECT_FLOAT_EQ(ch.getControllerHalfWidth(), baseHalfWidth)
        << "visual clusters must not change character collision";

    ch.detachFromBone(attachment);
    EXPECT_EQ(ch.getParts().size(), baseParts);
}

TEST(CharacterCapsuleScaling, GoliathCapsuleWiderThanStandard) {
    std::unique_ptr<AnimatedVoxelCharacter> ch(makeCharacter("goliath"));
    EXPECT_GT(ch->getControllerHalfWidth(), 0.26f)
        << "goliath (1.30 bulk / 1.25 shoulders) must not collide like a standard human";
}

TEST(CharacterCapsuleScaling, HalflingCapsuleNarrowerThanStandard) {
    std::unique_ptr<AnimatedVoxelCharacter> ch(makeCharacter("halfling"));
    EXPECT_LT(ch->getControllerHalfWidth(), 0.24f);
}

TEST(CharacterCapsuleScaling, StepHeightScalesWithLegs) {
    std::unique_ptr<AnimatedVoxelCharacter> goliath(makeCharacter("goliath"));
    std::unique_ptr<AnimatedVoxelCharacter> halfling(makeCharacter("halfling"));
    EXPECT_GT(goliath->getMaxStepHeight(), 4.0f / 9.0f + 0.02f);
    EXPECT_LT(halfling->getMaxStepHeight(), 4.0f / 9.0f - 0.02f);
}

TEST(CharacterCapsuleScaling, StepHeightFlooredAtSubcubeStair) {
    // Structures are built on the 1/3-voxel subcube-step grid — every race,
    // however small, must still climb a 1/3 riser (L3 navigability contract).
    std::unique_ptr<AnimatedVoxelCharacter> halfling(makeCharacter("halfling"));
    EXPECT_GE(halfling->getMaxStepHeight(), 1.0f / 3.0f + 0.005f);
}

TEST(CharacterCapsuleScaling, CapsuleWidthClamped) {
    // Whatever the preset does, width stays inside sane bounds.
    for (const char* id : {"halfling", "gnome", "dwarf", "elf", "tiefling",
                           "half_orc", "dragonborn", "goliath", "giant",
                           "goblin", "ogre"}) {
        std::unique_ptr<AnimatedVoxelCharacter> ch(makeCharacter(id));
        EXPECT_GE(ch->getControllerHalfWidth(), 0.12f) << id;
        EXPECT_LE(ch->getControllerHalfWidth(), 0.60f) << id;
    }
}

TEST(CharacterCapsuleScaling, OgreIsTheWidestAndStepsHighest) {
    // The Large-monster extreme must out-collide the biggest playable race.
    std::unique_ptr<AnimatedVoxelCharacter> ogre(makeCharacter("ogre"));
    std::unique_ptr<AnimatedVoxelCharacter> goliath(makeCharacter("goliath"));
    EXPECT_GT(ogre->getControllerHalfWidth(), goliath->getControllerHalfWidth());
    EXPECT_GE(ogre->getMaxStepHeight(), goliath->getMaxStepHeight());
    EXPECT_LE(ogre->getMaxStepHeight(), 0.70f);   // cap: no gliding over half-walls
}
