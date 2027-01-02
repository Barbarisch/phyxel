// The equipment screen's data (feedback EndarSpire2 2026-12-30): parse, candidates, equip/unequip between the
// inventory and the slots, host-owned hands, and refusals that change nothing.
#include <gtest/gtest.h>

#include "core/EquipmentScreen.h"
#include "core/EquipmentSystem.h"
#include "core/Inventory.h"
#include "core/ItemRegistry.h"

using namespace Phyxel::Core;

namespace {
void registerTestItems() {
    auto& reg = ItemRegistry::instance();
    auto add = [&](const char* id, EquipSlot slot, ItemType type) {
        if (reg.hasItem(id)) return;
        ItemDefinition d;
        d.id = id;
        d.name = id;
        d.type = type;
        d.equipSlot = slot;
        d.maxStack = 1;
        reg.registerItem(d);
    };
    add("eqs_helm_a", EquipSlot::Head, ItemType::Equippable);
    add("eqs_helm_b", EquipSlot::Head, ItemType::Equippable);
    add("eqs_boots", EquipSlot::Feet, ItemType::Equippable);
    add("eqs_blade", EquipSlot::MainHand, ItemType::Weapon);
}

int indexOf(const Inventory& inv, const std::string& id) {
    for (int i = 0; i < inv.size(); ++i) {
        const auto s = inv.getSlot(i);
        if (s && s->itemId == id) return i;
    }
    return -1;
}
}  // namespace

TEST(EquipmentScreenTest, ParseValidatesSlotsAndPicksTheCharactersPortrait) {
    nlohmann::json card;
    std::string err;
    ASSERT_TRUE(EquipmentScreen::parse({{"character", "npc_a"}, {"portraits", {{"npc_a", "ui/a.png"}}},
                                        {"slots", {"head", "feet"}}}, &card, &err)) << err;
    EXPECT_EQ(card["portrait"], "ui/a.png");
    EXPECT_EQ(card["character"], "npc_a");
    EXPECT_FALSE(EquipmentScreen::parse({{"slots", {"hat"}}}, &card, &err));
    EXPECT_NE(err.find("unknown slot"), std::string::npos) << err;
    EXPECT_FALSE(EquipmentScreen::parse({{"portraits", {{"x", 3}}}}, &card, &err));
}

TEST(EquipmentScreenTest, EquipMovesOneItemOutAndTheReplacedOneBack) {
    registerTestItems();
    Inventory inv(36);
    inv.addItem("eqs_helm_a", 1);
    inv.addItem("eqs_helm_b", 1);
    inv.addItem("eqs_boots", 1);
    EquipmentSlots slots;
    EquipmentScreen screen;
    nlohmann::json card;
    ASSERT_TRUE(EquipmentScreen::parse({{"id", "t"}, {"slots", {"head", "feet"}}}, &card, nullptr));
    EquipmentScreen::Target t;
    t.id = "player";
    t.slots = &slots;
    screen.open(card, t);
    ASSERT_EQ(screen.activeSlot(), EquipSlot::Head);

    const auto heads = screen.candidates(inv, EquipSlot::Head);
    ASSERT_EQ(heads.size(), 2u) << "only the two helms fit the head";

    nlohmann::json changed;
    std::string err;
    ASSERT_TRUE(screen.equip(inv, indexOf(inv, "eqs_helm_a"), &changed, &err)) << err;
    EXPECT_EQ(screen.itemIn(EquipSlot::Head), "eqs_helm_a");
    EXPECT_EQ(inv.countItem("eqs_helm_a"), 0);
    EXPECT_EQ(changed["slot"], "head");

    // Replacing returns the old helm to the inventory.
    ASSERT_TRUE(screen.equip(inv, indexOf(inv, "eqs_helm_b"), &changed, &err)) << err;
    EXPECT_EQ(screen.itemIn(EquipSlot::Head), "eqs_helm_b");
    EXPECT_EQ(inv.countItem("eqs_helm_a"), 1);
    EXPECT_EQ(changed["previous"], "eqs_helm_a");

    // Boots do not go on the head.
    EXPECT_FALSE(screen.equip(inv, indexOf(inv, "eqs_boots"), &changed, &err));
    EXPECT_EQ(inv.countItem("eqs_boots"), 1);

    ASSERT_TRUE(screen.unequip(inv, EquipSlot::Head, &changed, &err)) << err;
    EXPECT_EQ(screen.itemIn(EquipSlot::Head), "");
    EXPECT_EQ(inv.countItem("eqs_helm_b"), 1);
    EXPECT_FALSE(screen.unequip(inv, EquipSlot::Head, &changed, &err)) << "already empty";
}

TEST(EquipmentScreenTest, AFullInventoryRefusesTheSwapAndChangesNothing) {
    registerTestItems();
    Inventory inv(2);
    inv.addItem("eqs_helm_a", 1);
    EquipmentSlots slots;
    EquipmentScreen screen;
    nlohmann::json card;
    ASSERT_TRUE(EquipmentScreen::parse({{"slots", {"head"}}}, &card, nullptr));
    EquipmentScreen::Target t;
    t.id = "player";
    t.slots = &slots;
    screen.open(card, t);
    std::string err;
    ASSERT_TRUE(screen.equip(inv, indexOf(inv, "eqs_helm_a"), nullptr, &err)) << err;
    inv.addItem("eqs_helm_b", 1);
    inv.addItem("eqs_boots", 1);   // inventory now full (2 slots)
    // Swapping helms takes one slot out and puts one back: room appears, so this succeeds.
    ASSERT_TRUE(screen.equip(inv, indexOf(inv, "eqs_helm_b"), nullptr, &err)) << err;
    EXPECT_EQ(inv.countItem("eqs_helm_a"), 1);
    // Unequipping into a full inventory is refused and the helm stays on.
    EXPECT_FALSE(screen.unequip(inv, EquipSlot::Head, nullptr, &err));
    EXPECT_EQ(screen.itemIn(EquipSlot::Head), "eqs_helm_b");
    EXPECT_NE(err.find("no room"), std::string::npos) << err;
}

TEST(EquipmentScreenTest, HostOwnedHandsGoThroughTheHostAndKeepTheItem) {
    registerTestItems();
    Inventory inv(36);
    inv.addItem("eqs_blade", 1);
    EquipmentSlots slots;
    std::string mainHand;
    EquipmentScreen screen;
    nlohmann::json card;
    ASSERT_TRUE(EquipmentScreen::parse({{"slots", {"main_hand"}}}, &card, nullptr));
    EquipmentScreen::Target t;
    t.id = "player";
    t.slots = &slots;
    t.hostSlots = {EquipSlot::MainHand};
    t.handGet = [&](EquipSlot) { return mainHand; };
    t.handSet = [&](EquipSlot, const std::string& item, std::string*) { mainHand = item; return true; };
    screen.open(card, t);
    std::string err;
    ASSERT_TRUE(screen.equip(inv, indexOf(inv, "eqs_blade"), nullptr, &err)) << err;
    EXPECT_EQ(mainHand, "eqs_blade");
    EXPECT_EQ(inv.countItem("eqs_blade"), 1) << "the host's hand keeps the item in the inventory";
    EXPECT_FALSE(slots.hasItem(EquipSlot::MainHand));
    ASSERT_TRUE(screen.unequip(inv, EquipSlot::MainHand, nullptr, &err)) << err;
    EXPECT_EQ(mainHand, "");
}

// The HUD reads the screen before it is ever opened (a null card threw out of every frame, 2026-12-30).
TEST(EquipmentScreenTest, AnUnopenedScreenReadsSafely) {
    EquipmentScreen screen;
    EXPECT_FALSE(screen.isOpen());
    EXPECT_EQ(screen.card().value("title", std::string("x")), "x");
    EXPECT_EQ(screen.shownSlots().size(), 6u);
    EXPECT_EQ(screen.itemIn(EquipSlot::Head), "");
}

// EquipmentSlots::fromJson was an empty stub, so saved equipment never came back (2026-12-30).
TEST(EquipmentScreenTest, SavedSlotsRestoreThroughFromJson) {
    registerTestItems();
    EquipmentSlots a;
    ASSERT_TRUE(a.equip(*ItemRegistry::instance().getItem("eqs_helm_a")));
    ASSERT_TRUE(a.equip(*ItemRegistry::instance().getItem("eqs_boots")));
    EquipmentSlots b;
    b.fromJson(a.toJson());
    ASSERT_NE(b.getItem(EquipSlot::Head), nullptr);
    EXPECT_EQ(b.getItem(EquipSlot::Head)->id, "eqs_helm_a");
    ASSERT_NE(b.getItem(EquipSlot::Feet), nullptr);
    EXPECT_EQ(b.getItem(EquipSlot::Feet)->id, "eqs_boots");
    b.fromJson({{"Head", "no_such_item"}});   // unknown id: skipped, existing slot kept
    EXPECT_EQ(b.getItem(EquipSlot::Head)->id, "eqs_helm_a");
}

// RPG feedback options (EndarSpire2 2027-01-02): an item's usableWhen expression marks its candidate row, the
// player's "hideUnusableEquipment" option leaves it out, and equipping it is refused.
#include "ui/EquipmentHud.h"
#include "ui/HudDataContext.h"

TEST(EquipmentScreenTest, UsableWhenMarksHidesAndRefusesUnusableCandidates) {
    using namespace Phyxel::UI;
    auto& reg = ItemRegistry::instance();
    if (!reg.hasItem("eqs_heavy_helm")) {
        ItemDefinition d;
        d.id = d.name = "eqs_heavy_helm";
        d.type = ItemType::Equippable;
        d.equipSlot = EquipSlot::Head;
        d.usableWhen = "story.can_heavy";
        reg.registerItem(d);
    }
    registerTestItems();
    Inventory inv(36);
    inv.addItem("eqs_helm_a", 1);
    inv.addItem("eqs_heavy_helm", 1);
    EquipmentSlots slots;
    EquipmentScreen screen;
    nlohmann::json card;
    ASSERT_TRUE(EquipmentScreen::parse({{"id", "t"}, {"slots", {"head"}}}, &card, nullptr));
    EquipmentScreen::Target t;
    t.id = "player";
    t.slots = &slots;
    screen.open(card, t);

    float canHeavy = 0.0f;
    bool hide = false;
    std::vector<std::string> events;
    HudDataContext hud;
    hud.setFloat("story.can_heavy", [&] { return canHeavy; });
    EquipmentHudHost host;
    host.screen = &screen;
    host.inventory = &inv;
    host.hideUnusable = [&] { return hide; };
    host.emit = [&](const std::string& e, const nlohmann::json&) { events.push_back(e); };
    registerEquipmentHud(hud, host);

    auto rows = [&] { return *hud.resolveList("equipment.candidates"); };
    auto usableOf = [&](const std::string& id) {
        for (const auto& r : rows()) if (r.texts.at("item") == id) return r.floats.at("usable");
        return -1.0f;
    };
    ASSERT_EQ(rows().size(), 2u);
    EXPECT_EQ(usableOf("eqs_helm_a"), 1.0f);
    EXPECT_EQ(usableOf("eqs_heavy_helm"), 0.0f);

    hide = true;
    ASSERT_EQ(rows().size(), 1u) << "the option hides the unusable helm";
    EXPECT_EQ(rows()[0].texts.at("item"), "eqs_helm_a");

    HudRecord heavy;
    heavy.texts["index"] = std::to_string(indexOf(inv, "eqs_heavy_helm"));
    heavy.texts["item"] = "eqs_heavy_helm";
    (*hud.resolveAction("equipment.equip"))(heavy);
    EXPECT_EQ(screen.itemIn(EquipSlot::Head), "");
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.back(), "equipment_action_failed");

    canHeavy = 1.0f;   // the character learned the feat
    EXPECT_EQ(rows().size(), 2u);
    (*hud.resolveAction("equipment.equip"))(heavy);
    EXPECT_EQ(screen.itemIn(EquipSlot::Head), "eqs_heavy_helm");
}
