// Using an item (core/ItemUse.h): a consumable with a "use" block heals, is consumed and starts a cooldown; every
// refusal says why (feedback EndarSpire2 2026-12-27: a "Restores 20 HP" potion could not be used at all).
#include <gtest/gtest.h>
#include "core/ItemUse.h"

using namespace Phyxel::Core;

namespace {
void registerPotion(const std::string& id, const nlohmann::json& use) {
    nlohmann::json j = {{"id", id}, {"name", id}, {"type", static_cast<int>(ItemType::Consumable)}, {"maxStack", 8}};
    if (!use.is_null()) j["use"] = use;
    ItemRegistry::instance().registerItem(ItemDefinition::fromJson(j));
}
}  // namespace

TEST(ItemUse, APotionHealsIsConsumedAndStartsItsCooldown) {
    registerPotion("iu_potion", {{"heal", 20}, {"consume", 1}, {"cooldown", 1.0}});
    Inventory inv;
    inv.addItem("iu_potion", 2);
    HealthComponent hp(100.0f);
    hp.takeDamage(30.0f);   // 70 / 100
    ItemUseCooldowns cd;

    auto r = useItem(inv, hp, cd, 10.0, "iu_potion");
    ASSERT_TRUE(r["success"].get<bool>()) << r.dump();
    EXPECT_FLOAT_EQ(r["healed"].get<float>(), 20.0f);
    EXPECT_EQ(r["consumed"], 1);
    EXPECT_EQ(r["remaining"], 1);
    EXPECT_FLOAT_EQ(hp.getHealth(), 90.0f);

    r = useItem(inv, hp, cd, 10.5, "iu_potion");
    EXPECT_FALSE(r["success"].get<bool>());
    EXPECT_EQ(r["error"], "cooldown");
    EXPECT_EQ(inv.countItem("iu_potion"), 1) << "a refused use consumes nothing";

    r = useItem(inv, hp, cd, 11.5, "iu_potion");
    ASSERT_TRUE(r["success"].get<bool>());
    EXPECT_FLOAT_EQ(hp.getHealth(), 100.0f) << "healing caps at max";
    EXPECT_FLOAT_EQ(r["healed"].get<float>(), 10.0f);
    EXPECT_EQ(inv.countItem("iu_potion"), 0);
}

TEST(ItemUse, RefusalsSayWhy) {
    registerPotion("iu_potion2", {{"heal", 20}});
    registerPotion("iu_plain", nullptr);
    Inventory inv;
    inv.addItem("iu_potion2", 1);
    inv.addItem("iu_plain", 1);
    HealthComponent hp(100.0f);
    ItemUseCooldowns cd;

    auto r = useItem(inv, hp, cd, 0.0, "iu_potion2");
    EXPECT_EQ(r["error"], "health is already full");
    EXPECT_EQ(inv.countItem("iu_potion2"), 1) << "not wasted at full health";

    r = useItem(inv, hp, cd, 0.0, "iu_plain");
    EXPECT_NE(r["error"].get<std::string>().find("no \"use\" block"), std::string::npos);

    r = useItem(inv, hp, cd, 0.0, "iu_missing");
    EXPECT_NE(r["error"].get<std::string>().find("not a registered item"), std::string::npos);

    hp.takeDamage(10.0f);
    Inventory empty;
    r = useItem(empty, hp, cd, 0.0, "iu_potion2");
    EXPECT_NE(r["error"].get<std::string>().find("needs 1"), std::string::npos);

    hp.kill();
    r = useItem(inv, hp, cd, 0.0, "iu_potion2");
    EXPECT_EQ(r["error"], "the user is dead");
}

TEST(ItemUse, BadUseKeysAreReportedNotDropped) {
    std::vector<std::string> problems;
    const auto d = ItemUseDef::fromJson({{"heal", -5}, {"consume", 1.5}, {"restore_mana", 10}}, &problems);
    EXPECT_TRUE(d.present);
    EXPECT_EQ(problems.size(), 3u);
}

TEST(ItemUse, AnEmptyRequestUsesTheSelectedSlot) {
    registerPotion("iu_potion3", {{"heal", 5}});
    Inventory inv;
    inv.addItem("iu_potion3", 1);
    for (int i = 0; i < inv.size(); ++i)
        if (auto s = inv.getSlot(i); s && s->itemId == "iu_potion3") inv.setSelectedSlot(i);
    HealthComponent hp(100.0f);
    hp.takeDamage(10.0f);
    ItemUseCooldowns cd;
    const auto r = useItem(inv, hp, cd, 0.0);
    EXPECT_TRUE(r["success"].get<bool>()) << r.dump();
    EXPECT_EQ(r["item"], "iu_potion3");
}
