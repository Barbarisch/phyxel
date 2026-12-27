// The player inventory screen on the UISystem (UI::registerInventoryHud): the data the
// "hud_inventory" module in resources/ui/default_hud.json binds to. Replaces the deleted ImGui
// renderInventoryScreen.
#include "ui/InventoryHud.h"

#include "core/Inventory.h"
#include "ui/HudDataContext.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <fstream>

using namespace Phyxel;

namespace {

std::vector<UI::HudRecord> list(const UI::HudDataContext& hud, const std::string& key) {
    auto l = hud.resolveList(key);
    EXPECT_TRUE(l.has_value()) << key;
    return l ? *l : std::vector<UI::HudRecord>{};
}

}  // namespace

TEST(InventoryHudTest, RowsShowEverySlotWithTheHotbarFirst) {
    Core::Inventory inv;
    inv.addItem("Stone", 32);
    inv.setSlot(10, Core::ItemStack{"Wood", 1});
    bool open = true;
    UI::HudDataContext hud;
    UI::registerInventoryHud(hud, &inv, [&] { return open; }, nullptr);

    EXPECT_EQ(hud.resolveFloat("inventory.open").value_or(-1.0f), 1.0f);
    open = false;
    EXPECT_EQ(hud.resolveFloat("inventory.open").value_or(-1.0f), 0.0f);

    const auto row0 = list(hud, "inventory.row0");
    const auto row1 = list(hud, "inventory.row1");
    ASSERT_EQ(row0.size(), 9u);
    ASSERT_EQ(row1.size(), 9u);
    EXPECT_EQ(list(hud, "inventory.row3").size(), 9u);
    EXPECT_NE(row0[0].texts.at("label").find("x32"), std::string::npos) << row0[0].texts.at("label");
    EXPECT_EQ(row0[0].texts.at("label").front(), '[') << "slot 1 is the selected hotbar slot";
    EXPECT_EQ(row0[1].texts.at("label"), "2") << "an empty hotbar slot shows its number";
    EXPECT_EQ(row1[1].texts.at("slot"), "10");
    EXPECT_NE(row1[1].texts.at("tooltip").find("Wood"), std::string::npos);
    EXPECT_EQ(row1[1].floats.at("enabled"), 0.0f) << "only hotbar slots do anything on click";
    EXPECT_NE(hud.resolveText("inventory.title").value_or("").find("(2/36)"), std::string::npos);
}

TEST(InventoryHudTest, ClickingAHotbarSlotSelectsItAndCloseCallsBack) {
    Core::Inventory inv;
    bool closed = false;
    UI::HudDataContext hud;
    UI::registerInventoryHud(hud, &inv, [] { return true; }, [&] { closed = true; });

    auto select = hud.resolveAction("inventory.select");
    ASSERT_TRUE(select.has_value());
    (*select)(list(hud, "inventory.row0")[4]);
    EXPECT_EQ(inv.getSelectedSlot(), 4);
    (*select)(list(hud, "inventory.row2")[0]);   // a backpack slot: no hotbar selection
    EXPECT_EQ(inv.getSelectedSlot(), 4);
    EXPECT_EQ(list(hud, "inventory.row0")[4].texts.at("label"), "[5]");

    auto close = hud.resolveAction("inventory.close");
    ASSERT_TRUE(close.has_value());
    (*close)(list(hud, "inventory.buttons")[0]);
    EXPECT_TRUE(closed);
}

TEST(InventoryHudTest, CaptionsFitASlot) {
    EXPECT_EQ(UI::inventorySlotCaption("Stone", 1), "Stone");
    EXPECT_EQ(UI::inventorySlotCaption("Stone", 32), "St. x32");
    EXPECT_EQ(UI::inventorySlotCaption("Cobblestone", 1), "Cobble.");
    EXPECT_EQ(UI::inventorySlotCaption("Cobblestone", 1, true), "[Cobb.]");
    EXPECT_EQ(UI::inventorySlotCaption("Longsword", 99, true), "[L x99]");
    // Multi-word: first word + initials of the rest -- no trailing space, and no two names collapse together.
    EXPECT_EQ(UI::inventorySlotCaption("Power Cell", 1), "Power C");
    EXPECT_EQ(UI::inventorySlotCaption("Stone bricks", 32), "StB x32");
    EXPECT_NE(UI::inventorySlotCaption("Stone bricks", 32), UI::inventorySlotCaption("Stone", 32));
    EXPECT_EQ(UI::inventorySlotCaption("Health Potion", 1), "HealthP");
    for (const char* n : {"Power Cell", "Stone bricks", "Health Potion", "Longsword of the Barrow"})
        for (int c : {1, 32})
            EXPECT_EQ(UI::inventorySlotCaption(n, c).find(" ."), std::string::npos) << n;
    for (const char* n : {"A", "Longsword of the Barrow", "Hollow Relic"})
        for (int c : {1, 9, 99, 999})
            for (bool s : {false, true})
                EXPECT_LE(UI::inventorySlotCaption(n, c, s).size(), 7u) << n << " x" << c << (s ? " selected" : "");
}

TEST(InventoryHudTest, TheDefaultHudHasTheInventoryPanelBoundToTheseProviders) {
    std::ifstream f("resources/ui/default_hud.json");
    ASSERT_TRUE(f.is_open());
    const auto hud = nlohmann::json::parse(f);
    const nlohmann::json* panel = nullptr;
    for (const auto& p : hud) if (p.value("id", "") == "hud_inventory") panel = &p;
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(panel->value("visibleWhen", "").rfind("inventory.open", 0), 0u)
        << "gated on inventory.open (plus the window-priority terms)";
    EXPECT_TRUE(panel->value("modal", false));
    const std::string dump = panel->dump();
    for (const char* key : {"inventory.row0", "inventory.row3", "inventory.select", "inventory.close",
                            "inventory.title", "inventory.buttons"})
        EXPECT_NE(dump.find(key), std::string::npos) << key;
}

// Feedback 2026-12-20: the turn-based combat panels showed in a real-time game. They are gated on the turn order, not
// on "in combat"; the two hosts register combat.turnOrderActive (editor Application, standalone create_project.py).
TEST(InventoryHudTest, TheTurnBasedCombatPanelsShowOnlyWithATurnOrder) {
    std::ifstream f("resources/ui/default_hud.json");
    ASSERT_TRUE(f.is_open());
    const auto hud = nlohmann::json::parse(f);
    int found = 0;
    for (const auto& p : hud) {
        const std::string id = p.value("id", "");
        if (id == "hud_combat_banner" || id == "hud_combat_order" || id == "hud_combat_turn") {
            EXPECT_EQ(p.value("visibleWhen", ""), "combat.turnOrderActive") << id;
            ++found;
        }
    }
    EXPECT_EQ(found, 3);
}
