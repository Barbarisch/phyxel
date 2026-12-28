#include <gtest/gtest.h>

#include "core/EquipmentSystem.h"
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

// ============================================================================
// H2: off-hand items. The rule, the equip, the data and the validation.
// ============================================================================

ItemDefinition oneHand(const char* id) {
    return ItemDefinition::fromJson(nlohmann::json::parse(std::string(R"({"id":")") + id +
        R"(","type":2,"equipSlot":1,"damage":5,"holdable":true,"templateFile":"weapons/dagger.voxel"})"));
}

TEST_F(HeldHands_, AnOffHandItemIsRefusedWhenEitherItemNeedsBothHands) {
    const ItemDefinition dagger = oneHand("test_dagger");
    const ItemDefinition sword = oneHand("test_sword");
    ItemDefinition rifle = carbine();
    rifle.templateFile = "weapons/x.voxel";
    EXPECT_EQ(HeldHands::offHandRefusal(&sword, "1h", dagger, "1h"), "") << "two one-hand items: both drawn";
    EXPECT_EQ(HeldHands::offHandRefusal(nullptr, "", dagger, "1h"), "") << "an empty main hand";
    const std::string mainBusy = HeldHands::offHandRefusal(&rifle, "2h_light", dagger, "1h");
    EXPECT_NE(mainBusy.find("uses both hands"), std::string::npos) << mainBusy;
    EXPECT_NE(mainBusy.find("test_carbine"), std::string::npos) << "the reason names the main item";
    const std::string offBig = HeldHands::offHandRefusal(&sword, "1h", rifle, "2h_light");
    EXPECT_NE(offBig.find("needs both hands"), std::string::npos) << offBig;
    ItemDefinition noModel = oneHand("test_nomodel");
    noModel.templateFile.clear();
    EXPECT_NE(HeldHands::offHandRefusal(&sword, "1h", noModel, "1h").find("no held model"), std::string::npos);
}

TEST_F(HeldHands_, AOneHandWeaponGoesInTheOffHandAndAddsNoDamageYet) {
    EquipmentSlots eq;
    ASSERT_TRUE(eq.equip(oneHand("test_sword")));
    ASSERT_TRUE(eq.equipOffHand(oneHand("test_dagger")));
    ASSERT_NE(eq.getItem(EquipSlot::OffHand), nullptr);
    EXPECT_EQ(eq.getItem(EquipSlot::OffHand)->id, "test_dagger");
    EXPECT_EQ(eq.getItem(EquipSlot::MainHand)->id, "test_sword") << "the main hand is untouched";
    EXPECT_FLOAT_EQ(eq.getTotalDamage(), 5.0f) << "no dual-wield strikes until H3";
    ItemDefinition helmet = ItemDefinition::fromJson(nlohmann::json::parse(
        R"({"id":"test_helmet","type":5,"equipSlot":3})"));
    EXPECT_FALSE(eq.equipOffHand(helmet)) << "armor is not a hand item";
}

TEST_F(HeldHands_, OffHandGripKeysRoundTripAndBadValuesAreRefused) {
    ItemDefinition a = ItemDefinition::fromJson(nlohmann::json::parse(
        R"({"id":"x","held":{"gripOffset":[1,2,3],"gripEulerDeg":[0,90,0],
             "offGripBone":"Lhand_g","offGripOffset":[-1,2,3]}})"));
    EXPECT_EQ(a.held.offGripBone, "Lhand_g");
    EXPECT_EQ(a.held.offOffset(), glm::vec3(-1, 2, 3));
    EXPECT_EQ(a.held.offEulerDeg(), glm::vec3(0, 90, 0)) << "no offGripEulerDeg: the main grip's rotation";
    const auto j = a.held.toJson();
    EXPECT_EQ(j["offGripBone"], "Lhand_g");
    EXPECT_FALSE(j.contains("offGripEulerDeg"));
    const ItemDefinition b = ItemDefinition::fromJson(nlohmann::json::parse(
        R"({"id":"y","held":{"gripOffset":[1,2,3]}})"));
    EXPECT_EQ(b.held.offOffset(), glm::vec3(1, 2, 3)) << "unauthored: the off hand uses the main grip";

    auto refusedItem = [](const char* held) {
        nlohmann::json def = {{"items", nlohmann::json::array({{{"id", "x"}, {"held", nlohmann::json::parse(held)}}})}};
        return GameDefinitionLoader::validate(def);
    };
    EXPECT_FALSE(refusedItem(R"({"offGripOffset":[1,2]})").first);
    EXPECT_FALSE(refusedItem(R"({"offGripEulerDeg":"left"})").first);
    EXPECT_FALSE(refusedItem(R"({"offGripBone":""})").first);
    EXPECT_TRUE(refusedItem(R"({"offGripBone":"LeftHand","offGripOffset":[0,0,0]})").first);
    EXPECT_FALSE(refusedItem(R"({"secondGripTolerance":0})").first);
    EXPECT_TRUE(refusedItem(R"({"secondGripTolerance":0.1})").first);
    const ItemDefinition tol = ItemDefinition::fromJson(nlohmann::json::parse(
        R"({"id":"t","held":{"secondGripTolerance":0.12}})"));
    EXPECT_FLOAT_EQ(tol.held.contactTolerance(), 0.12f);
    EXPECT_EQ(tol.held.toJson()["secondGripTolerance"], 0.12f);
    EXPECT_FLOAT_EQ(b.held.contactTolerance(), 0.05f) << "default contact tolerance";
    auto refusedNpc = [](const char* npc) {
        nlohmann::json def = {{"npcs", nlohmann::json::array({nlohmann::json::parse(npc)})}};
        return GameDefinitionLoader::validate(def);
    };
    EXPECT_FALSE(refusedNpc(R"({"name":"a","offHand":3})").first);
    EXPECT_NE(refusedNpc(R"({"name":"a","offHand":3})").second.find("offHand must be an item id"), std::string::npos);
    EXPECT_TRUE(refusedNpc(R"({"name":"a","offHand":"dagger"})").first);
}

}  // namespace
