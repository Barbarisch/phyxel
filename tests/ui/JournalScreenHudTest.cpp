// The shared journal window's entry list and actions (feedback 2026-12-30 EndarSpire2: a project journal
// screen needs selectable rows, a detail pane, sort / text-mode controls and an on-screen close).
#include <gtest/gtest.h>
#include <tuple>

#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "core/ObjectiveTracker.h"
#include "ui/HudDataContext.h"
#include "ui/JournalScreenHud.h"
#include "ui/MenuDefinition.h"
#include "ui/UIWidget.h"

using namespace Phyxel;

namespace {

Core::ObjectiveTracker makeTracker() {
    Core::ObjectiveTracker t;
    t.addObjective("b_side", "Bravo side job", "Find the part. Then return it.", "side", 0, false);
    t.addObjective("a_main", "Alpha main quest", "Escape the ship.", "main", 5, false);
    t.addObjective("c_done", "Charlie finished", "Done already.", "main", 9, false);
    t.addObjective("secret", "Hidden step", "Spoiler.", "main", 9, true);
    t.completeObjective("c_done");
    return t;
}

std::vector<std::string> ids(const std::vector<UI::HudRecord>& rows) {
    std::vector<std::string> out;
    for (const auto& r : rows) out.push_back(r.texts.at("id"));
    return out;
}

}  // namespace

TEST(JournalScreenHudTest, EntriesSortByPriorityNameOrStatusAndNeverShowHiddenSteps) {
    auto t = makeTracker();
    EXPECT_EQ(ids(UI::journalEntryRows(t, "priority", "full", "")),
              (std::vector<std::string>{"a_main", "b_side", "c_done"})) << "active main, active side, then completed";
    EXPECT_EQ(ids(UI::journalEntryRows(t, "name", "full", "")),
              (std::vector<std::string>{"a_main", "b_side", "c_done"}));
    EXPECT_EQ(ids(UI::journalEntryRows(t, "status", "full", "")),
              (std::vector<std::string>{"a_main", "b_side", "c_done"}));
    for (const auto& r : UI::journalEntryRows(t, "priority", "full", "")) EXPECT_NE(r.texts.at("id"), "secret");
}

TEST(JournalScreenHudTest, SelectionMarksOneRowAndBriefModeKeepsTheFirstSentence) {
    auto t = makeTracker();
    const auto rows = UI::journalEntryRows(t, "priority", "brief", "b_side");
    int selected = 0;
    for (const auto& r : rows) {
        if (r.floats.at("selected") > 0.5f) {
            ++selected;
            EXPECT_EQ(r.texts.at("id"), "b_side");
            EXPECT_EQ(r.texts.at("detail"), "Find the part.");
        }
    }
    EXPECT_EQ(selected, 1);
}

TEST(JournalScreenHudTest, ActionsSelectSortToggleTextModeAndClose) {
    auto t = makeTracker();
    UI::HudDataContext hud;
    bool open = true;
    std::vector<std::string> events;
    UI::JournalScreenHost host;
    host.tracker = &t;
    host.isOpen = [&] { return open; };
    host.close = [&] { open = false; };
    host.emit = [&](const std::string& e, const nlohmann::json&) { events.push_back(e); };
    UI::registerJournalScreenHud(hud, host);

    EXPECT_FLOAT_EQ(*hud.resolveFloat("journal.anySelected"), 0.0f);
    UI::HudRecord pick;
    pick.texts["id"] = "b_side";
    (*hud.resolveAction("journal.select"))(pick);
    EXPECT_EQ(*hud.resolveText("journal.selectedTitle"), "Bravo side job");
    EXPECT_EQ(*hud.resolveText("journal.selectedDetail"), "Find the part. Then return it.");

    UI::HudRecord hidden;
    hidden.texts["id"] = "secret";
    (*hud.resolveAction("journal.select"))(hidden);
    EXPECT_EQ(*hud.resolveText("journal.selected"), "b_side") << "a hidden step never becomes the selection";

    (*hud.resolveAction("journal.text_mode"))(UI::HudRecord{});
    EXPECT_EQ(*hud.resolveText("journal.textMode"), "brief");
    EXPECT_EQ(*hud.resolveText("journal.selectedDetail"), "Find the part.");

    (*hud.resolveAction("journal.sort_next"))(UI::HudRecord{});
    EXPECT_EQ(*hud.resolveText("journal.sort"), "name");

    UI::HudRecord btn;
    btn.texts["action"] = "close";
    (*hud.resolveAction("journal.button"))(btn);
    EXPECT_FALSE(open);
    EXPECT_FLOAT_EQ(*hud.resolveFloat("journal.visible"), 0.0f);
    EXPECT_EQ(events.back(), "journal_closed");
}

// EndarSpire2 2026-12-30: a project journal's own buttons (not repeater rows) with an actionBind did nothing, and
// there was no way to switch the window to its quest-items view.
TEST(JournalScreenHudTest, StaticButtonsInvokeTheirActionBindAndSwitchTheView) {
    UI::HudDataContext hud;
    UI::JournalScreenHost host;
    bool open = true;
    std::vector<std::string> events;
    host.isOpen = [&] { return open; };
    host.close = [&] { open = false; };
    host.emit = [&](const std::string& e, const nlohmann::json&) { events.push_back(e); };
    UI::registerJournalScreenHud(hud, host);

    auto panel = UI::MenuDefinition::buildWidget(nlohmann::json{
        {"type", "panel"}, {"id", "root"},
        {"children", nlohmann::json::array({
            {{"type", "button"}, {"id", "b_sort"}, {"text", "Sort"}, {"actionBind", "journal.sort_next"}},
            {{"type", "button"}, {"id", "b_items"}, {"text", "Quest Items"}, {"actionBind", "journal.button"},
             {"payload", "toggle_quest_items"}},
            {{"type", "button"}, {"id", "b_close"}, {"text", "Close"}, {"actionBind", "journal.close"}}})}});
    ASSERT_TRUE(panel);
    UI::applyHudBindings(panel.get(), hud);
    auto& kids = static_cast<UI::UIPanel*>(panel.get())->children;
    ASSERT_EQ(kids.size(), 3u);
    auto click = [&](size_t i) {
        auto* b = static_cast<UI::UIButton*>(kids[i].get());
        ASSERT_TRUE(b->onClick) << "button " << b->id << " was not wired to its actionBind";
        b->onClick();
    };

    EXPECT_EQ(*hud.resolveText("journal.view"), "entries");
    click(0);
    EXPECT_EQ(*hud.resolveText("journal.sort"), "name");
    click(1);
    EXPECT_EQ(*hud.resolveText("journal.view"), "quest_items");
    EXPECT_FLOAT_EQ(*hud.resolveFloat("journal.questItemsOpen"), 1.0f);
    EXPECT_FLOAT_EQ(*hud.resolveFloat("journal.entriesOpen"), 0.0f);
    click(1);
    EXPECT_EQ(*hud.resolveText("journal.view"), "entries");
    click(2);
    EXPECT_FALSE(open);
    EXPECT_EQ(events.back(), "journal_closed");
}

// EndarSpire2 2026-12-30: two buttons in one place, gated on mutually exclusive views - the hidden one must not be
// visible (it took the click). A button's visibleWhen used to be a known key that was never read.
TEST(JournalScreenHudTest, ButtonVisibleWhenGatesOverlappingButtons) {
    UI::HudDataContext hud;
    UI::JournalScreenHost host;
    host.isOpen = [] { return true; };
    UI::registerJournalScreenHud(hud, host);
    auto panel = UI::MenuDefinition::buildWidget(nlohmann::json{
        {"type", "panel"}, {"id", "root"}, {"freeLayout", true},
        {"children", nlohmann::json::array({
            {{"type", "button"}, {"id", "close"}, {"visibleWhen", "journal.entriesOpen"}, {"actionBind", "journal.close"}},
            {{"type", "button"}, {"id", "back"}, {"visibleWhen", "journal.questItemsOpen"},
             {"actionBind", "journal.show_entries"}}})}});
    ASSERT_TRUE(panel);
    auto& kids = static_cast<UI::UIPanel*>(panel.get())->children;
    UI::applyHudBindings(panel.get(), hud);
    EXPECT_TRUE(kids[0]->visible);
    EXPECT_FALSE(kids[1]->visible) << "the quest-items Back button is hidden in the entries view";
    (*hud.resolveAction("journal.show_quest_items"))(UI::HudRecord{});
    UI::applyHudBindings(panel.get(), hud);
    EXPECT_FALSE(kids[0]->visible) << "Close is hidden in the quest-items view";
    EXPECT_TRUE(kids[1]->visible);
}

// EndarSpire2 2026-12-31: a two-pane quest-items screen - pick an item on the left, one description on the right.
TEST(JournalScreenHudTest, QuestItemsAreSelectableWithOneDetail) {
    auto& reg = Core::ItemRegistry::instance();
    for (auto [id, name, desc] : {std::tuple{"qi_key", "Bridge Key", "Opens the bridge."},
                                  std::tuple{"qi_card", "Access Card", "A worn keycard."}}) {
        Core::ItemDefinition d;
        d.id = id; d.name = name; d.description = desc; d.type = Core::ItemType::Quest;
        reg.registerItem(d);
    }
    Core::Inventory inv(8);
    Core::ItemStack a; a.itemId = "qi_key";
    Core::ItemStack b; b.itemId = "qi_card"; b.count = 2;
    ASSERT_TRUE(inv.addItemStack(a));
    ASSERT_TRUE(inv.addItemStack(b));

    UI::HudDataContext hud;
    UI::JournalScreenHost host;
    std::vector<std::string> events;
    host.inventory = &inv;
    host.isOpen = [] { return true; };
    host.emit = [&](const std::string& e, const nlohmann::json&) { events.push_back(e); };
    UI::registerJournalScreenHud(hud, host);

    EXPECT_EQ(*hud.resolveText("journal.selectedQuestItemName"), "Bridge Key") << "the first item until one is picked";
    UI::HudRecord pick;
    pick.texts["id"] = "qi_card";
    (*hud.resolveAction("journal.select_quest_item"))(pick);
    EXPECT_EQ(events.back(), "journal_quest_item_selected");
    EXPECT_EQ(*hud.resolveText("journal.selectedQuestItemName"), "Access Card");
    EXPECT_EQ(*hud.resolveText("journal.selectedQuestItemDetail"), "A worn keycard.");
    EXPECT_FLOAT_EQ(*hud.resolveFloat("journal.selectedQuestItemCount"), 2.0f);
    const auto rows = *hud.resolveList("journal.questItems");
    ASSERT_EQ(rows.size(), 2u);
    EXPECT_FLOAT_EQ(rows[0].floats.at("selected"), 0.0f);
    EXPECT_FLOAT_EQ(rows[1].floats.at("selected"), 1.0f);

    UI::HudRecord unknown;
    unknown.texts["id"] = "not_carried";
    (*hud.resolveAction("journal.select_quest_item"))(unknown);
    EXPECT_EQ(*hud.resolveText("journal.selectedQuestItem"), "qi_card") << "an item not carried is never selected";
}
