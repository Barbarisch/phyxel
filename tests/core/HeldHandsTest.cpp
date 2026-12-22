#include <gtest/gtest.h>

#include "core/GameDefinitionLoader.h"
#include "core/HeldHands.h"
#include "core/ItemDefinition.h"
#include "core/MeleeAnimMapper.h"
#include "core/RpgItem.h"

#include <nlohmann/json.hpp>

using namespace Phyxel::Core;

// ============================================================================
// H1 (docs/HandAttachments.md): a project weapon whose own data says it is two-handed is held
// with two hands, wherever it is held. EndarSpire2 2026-12-22: a blaster carbine with weapon
// properties ["TwoHanded","Ammunition"] and only a RightHand grip was carried one-handed - the
// second-hand pin only switched on for 5e grip classes and hand-written secondGrip points.
// ============================================================================

namespace {

ItemDefinition carbine() {
    // Shaped like their carbine: 0.75 m long along +Z, held 0.57 m back from the muzzle end.
    return ItemDefinition::fromJson(nlohmann::json::parse(R"({
        "id": "test_carbine", "type": 2, "holdable": true,
        "held": {"gripBone": "RightHand", "gripOffset": [-0.09, -0.10, -0.57]},
        "weapon": {"damage": [{"dice": "1d8", "type": "Force"}], "properties": ["TwoHanded", "Ammunition"]}
    })"));
}

std::vector<KinematicVoxel> box(glm::vec3 lo, glm::vec3 hi) {
    KinematicVoxel v;
    v.localPos = (lo + hi) * 0.5f;
    v.scale = hi - lo;
    return {v};
}

class HeldHands_ : public ::testing::Test {
protected:
    void SetUp() override {
        RpgItemRegistry::instance().clear();
        auto& melee = MeleeAnimMapper::instance();
        if (!melee.isLoaded()) melee.loadConfig("resources/rpg_items/anim/melee_anim_families.json");
    }
};

TEST_F(HeldHands_, AProjectWeaponBlockTwoHandedGetsATwoHandedGrip) {
    const ItemDefinition c = carbine();
    const auto gf = MeleeAnimMapper::instance().resolveGripFactors(&c, nullptr);
    EXPECT_EQ(gf.grip, "2h_light");                                   // was "1h"
    EXPECT_EQ(HeldHands::handsFor(c, gf.grip), 2);
}

TEST_F(HeldHands_, TheSecondHandGoesTowardTheFarEndAlongTheLongAxis) {
    const ItemDefinition c = carbine();
    const auto p = HeldHands::secondGripPoint(c, "2h_light", box({0.0f, 0.0f, 0.0f}, {0.18f, 0.20f, 0.75f}));
    ASSERT_TRUE(p.has_value());
    // grip at z 0.57; the far end is z 0 (0.57 m away vs 0.18 m): a ranged item puts the hand 0.30 m along.
    EXPECT_NEAR(p->z, 0.27f, 1e-4f);
    EXPECT_NEAR(p->x, 0.09f, 1e-4f);
    EXPECT_NEAR(p->y, 0.10f, 1e-4f);
}

TEST_F(HeldHands_, AuthoredValuesWin) {
    ItemDefinition one = carbine();
    one.held.hands = 1;
    EXPECT_EQ(HeldHands::handsFor(one, "2h_light"), 1);
    EXPECT_EQ(MeleeAnimMapper::instance().resolveGripFactors(&one, nullptr).grip, "1h");   // carried one-handed
    EXPECT_FALSE(HeldHands::secondGripPoint(one, "2h_light", box({0, 0, 0}, {0.2f, 0.2f, 0.75f})).has_value());

    ItemDefinition pinned = carbine();
    pinned.held.hasSecondGrip = true;
    pinned.held.secondGrip = {0.1f, 0.05f, 0.4f};
    const auto p = HeldHands::secondGripPoint(pinned, "2h_light", {});
    ASSERT_TRUE(p.has_value());
    EXPECT_EQ(*p, glm::vec3(0.1f, 0.05f, 0.4f));

    ItemDefinition tuned = carbine();
    tuned.held.secondGripDistance = 0.2f;
    EXPECT_NEAR(HeldHands::secondGripPoint(tuned, "2h_light", box({0, 0, 0}, {0.2f, 0.2f, 0.75f}))->z, 0.37f, 1e-4f);
}

TEST_F(HeldHands_, AShortOrOneHandedItemHasNoSecondHand) {
    ItemDefinition dagger = ItemDefinition::fromJson(nlohmann::json::parse(R"({
        "id": "test_dagger", "type": 2, "holdable": true,
        "held": {"gripOffset": [0, -0.02, 0]}, "weapon": {"damage": [{"dice": "1d4", "type": "Piercing"}]}})"));
    EXPECT_EQ(HeldHands::handsFor(dagger, "1h"), 1);
    EXPECT_FALSE(HeldHands::secondGripPoint(dagger, "1h", box({0, 0, 0}, {0.03f, 0.25f, 0.03f})).has_value());

    ItemDefinition stub = carbine();                                      // two-handed but only 6 cm long
    EXPECT_FALSE(HeldHands::secondGripPoint(stub, "2h_light", box({0.08f, 0.09f, 0.54f}, {0.1f, 0.11f, 0.6f})).has_value());
}

TEST_F(HeldHands_, HandsKeysRoundTripAndBadValuesAreRefused) {
    ItemDefinition a = ItemDefinition::fromJson(nlohmann::json::parse(
        R"({"id":"x","held":{"hands":2,"secondGrip":"auto","secondGripDistance":0.25}})"));
    EXPECT_EQ(a.held.hands, 2);
    EXPECT_TRUE(a.held.secondGripAuto);
    EXPECT_FLOAT_EQ(a.held.secondGripDistance, 0.25f);
    const auto j = a.held.toJson();
    EXPECT_EQ(j["hands"], 2);
    EXPECT_EQ(j["secondGrip"], "auto");

    auto refused = [](const char* held) {
        nlohmann::json def = {{"items", nlohmann::json::array({{{"id", "x"}, {"held", nlohmann::json::parse(held)}}})}};
        return GameDefinitionLoader::validate(def);
    };
    EXPECT_FALSE(refused(R"({"hands":3})").first);
    EXPECT_FALSE(refused(R"({"secondGrip":[1,2]})").first);
    EXPECT_FALSE(refused(R"({"secondGrip":"left"})").first);
    EXPECT_FALSE(refused(R"({"secondGripDistance":-1})").first);
    EXPECT_TRUE(refused(R"({"hands":2,"secondGrip":"auto"})").first);
    EXPECT_NE(refused(R"({"hands":3})").second.find("held.hands must be 1 or 2"), std::string::npos);
}

}  // namespace
