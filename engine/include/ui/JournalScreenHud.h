#pragma once

#include <functional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core { class ObjectiveTracker; class Inventory; }
namespace UI {

class HudDataContext;
struct HudRecord;

/// The journal window's data and actions, shared by the editor and packaged games (feedback 2026-12-30
/// EndarSpire2: a project journal screen needs a selectable quest list, a detail pane for the selected
/// entry, a quest-items view, sort / text-mode controls and an on-screen close action; the editor
/// published no journal at all).
///
/// Providers
///   journal.visible                1 while open
///   journal.main / side / completed   the grouped sections (core/JournalHud.h), unchanged
///   journal.mainAny / sideAny / completedAny
///   journal.entries                every visible entry in the current sort, one row each:
///       texts id, title (plain), detail (full or first sentence per text mode), category, status
///       floats selected (1 on the selected row), complete
///   journal.selected / selectedTitle / selectedDetail / selectedCategory / selectedStatus   (texts)
///   journal.anySelected            1 when an entry is selected
///   journal.sort                   "priority" | "name" | "status"
///   journal.textMode               "full" | "brief"
///   journal.questItems             inventory items of type Quest: texts id, name, detail; floats count
///   journal.questItemsAny
///   journal.buttons                the window's controls as rows (texts label, action): Sort, Text, Close
///   journal.view                   "entries" | "quest_items"; journal.entriesOpen / journal.questItemsOpen (0/1)
///   journal.questItems rows carry floats "selected" (0/1); journal.selectedQuestItem / ...Name / ...Detail (text),
///   journal.selectedQuestItemCount / journal.anyQuestItemSelected (float) - the first item until one is picked
///
/// Actions (a button's "actionBind")
///   journal.select       the row's texts["id"] (or ["payload"])
///   journal.sort_next    cycles priority -> name -> status
///   journal.set_sort     texts["sort"] / ["payload"]
///   journal.text_mode    toggles full / brief
///   journal.close        closes the window
///   journal.show_quest_items / journal.show_entries / journal.toggle_quest_items   switch the view (event journal_view)
///   journal.select_quest_item  picks a quest item (row record id/payload; event journal_quest_item_selected)
///   journal.button       texts["action"] / ["payload"] = "close" | "sort_next" | "text_mode" | "select:<id>"
struct JournalScreenHost {
    Core::ObjectiveTracker* tracker = nullptr;     // read through the getter when set (a scene can swap it)
    std::function<Core::ObjectiveTracker*()> trackerGetter;
    Core::Inventory* inventory = nullptr;
    std::function<Core::Inventory*()> inventoryGetter;   // preferred: the inventory may be created later
    std::function<bool()> isOpen;
    std::function<void()> close;
    std::function<void(const std::string& event, const nlohmann::json& data)> emit;
};

/// The pure part, for tests: every visible entry in `sort` order with `selectedId` marked.
std::vector<HudRecord> journalEntryRows(const Core::ObjectiveTracker& tracker, const std::string& sort,
                                        const std::string& textMode, const std::string& selectedId);

void registerJournalScreenHud(HudDataContext& hud, JournalScreenHost host);

}  // namespace UI
}  // namespace Phyxel
