#include "ui/JournalScreenHud.h"
#include <optional>

#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "core/JournalHud.h"
#include "core/ObjectiveTracker.h"
#include "ui/HudDataContext.h"

#include <algorithm>
#include <memory>

namespace Phyxel {
namespace UI {

namespace {

const char* statusName(Core::Objective::Status s) {
    switch (s) {
        case Core::Objective::Status::Completed: return "completed";
        case Core::Objective::Status::Failed: return "failed";
        default: return "active";
    }
}

// First sentence (up to the first ". ", "! " or "? "), or the whole text.
std::string briefOf(const std::string& t) {
    for (size_t i = 0; i + 1 < t.size(); ++i)
        if ((t[i] == '.' || t[i] == '!' || t[i] == '?') && t[i + 1] == ' ') return t.substr(0, i + 1);
    return t;
}

struct State {
    std::string selected;
    std::string sort = "priority";
    std::string textMode = "full";
    std::string view = "entries";   // "entries" | "quest_items"
    std::string selectedItem;       // quest-items view: the selected item id
};

}  // namespace

std::vector<HudRecord> journalEntryRows(const Core::ObjectiveTracker& tracker, const std::string& sort,
                                        const std::string& textMode, const std::string& selectedId) {
    std::vector<const Core::Objective*> v;
    for (const Core::Objective* o : tracker.getAllObjectives())
        if (o && !o->hidden && o->status != Core::Objective::Status::Failed) v.push_back(o);
    auto rank = [](const Core::Objective* o) { return o->status == Core::Objective::Status::Completed ? 1 : 0; };
    std::stable_sort(v.begin(), v.end(), [&](const Core::Objective* a, const Core::Objective* b) {
        if (sort == "name") return a->title < b->title;
        if (sort == "status") {
            if (rank(a) != rank(b)) return rank(a) < rank(b);
            return a->title < b->title;
        }
        // priority (default): active before completed, main before side, then priority desc, then title
        if (rank(a) != rank(b)) return rank(a) < rank(b);
        const bool am = a->category == "main", bm = b->category == "main";
        if (am != bm) return am;
        if (a->priority != b->priority) return a->priority > b->priority;
        return a->title < b->title;
    });
    std::vector<HudRecord> out;
    out.reserve(v.size());
    for (const Core::Objective* o : v) {
        HudRecord r;
        r.texts["id"] = o->id;
        r.texts["payload"] = o->id;
        r.texts["title"] = o->title;
        r.texts["detail"] = textMode == "brief" ? briefOf(o->description) : o->description;
        r.texts["category"] = o->category;
        r.texts["status"] = statusName(o->status);
        r.floats["selected"] = o->id == selectedId ? 1.0f : 0.0f;
        r.floats["complete"] = o->status == Core::Objective::Status::Completed ? 1.0f : 0.0f;
        out.push_back(std::move(r));
    }
    return out;
}

void registerJournalScreenHud(HudDataContext& hud, JournalScreenHost host) {
    auto st = std::make_shared<State>();
    auto tracker = [host]() -> Core::ObjectiveTracker* {
        return host.trackerGetter ? host.trackerGetter() : host.tracker;
    };
    auto emit = [host](const std::string& e, const nlohmann::json& d) { if (host.emit) host.emit(e, d); };
    auto sections = [tracker]() {
        auto* t = tracker();
        return t ? Core::journalHudSections(*t) : Core::JournalSections{};
    };
    // A selection that no longer exists (removed, hidden, failed) reads as none.
    auto selectedObj = [tracker, st]() -> const Core::Objective* {
        auto* t = tracker();
        if (!t || st->selected.empty()) return nullptr;
        const Core::Objective* o = t->getObjective(st->selected);
        if (!o || o->hidden || o->status == Core::Objective::Status::Failed) return nullptr;
        return o;
    };

    hud.setFloat("journal.visible", [host] { return (host.isOpen && host.isOpen()) ? 1.0f : 0.0f; });
    hud.setList("journal.main", [sections] { return sections().main; });
    hud.setList("journal.side", [sections] { return sections().side; });
    hud.setList("journal.completed", [sections] { return sections().completed; });
    hud.setFloat("journal.mainAny", [sections] { return sections().main.empty() ? 0.0f : 1.0f; });
    hud.setFloat("journal.sideAny", [sections] { return sections().side.empty() ? 0.0f : 1.0f; });
    hud.setFloat("journal.completedAny", [sections] { return sections().completed.empty() ? 0.0f : 1.0f; });

    hud.setList("journal.entries", [tracker, st, selectedObj] {
        auto* t = tracker();
        if (!t) return std::vector<HudRecord>{};
        const auto* sel = selectedObj();
        return journalEntryRows(*t, st->sort, st->textMode, sel ? sel->id : std::string());
    });
    hud.setText("journal.selected", [selectedObj] { const auto* o = selectedObj(); return o ? o->id : std::string(); });
    hud.setText("journal.selectedTitle", [selectedObj] { const auto* o = selectedObj(); return o ? o->title : std::string(); });
    hud.setText("journal.selectedDetail", [selectedObj, st] {
        const auto* o = selectedObj();
        return o ? (st->textMode == "brief" ? briefOf(o->description) : o->description) : std::string();
    });
    hud.setText("journal.selectedCategory", [selectedObj] { const auto* o = selectedObj(); return o ? o->category : std::string(); });
    hud.setText("journal.selectedStatus", [selectedObj] { const auto* o = selectedObj(); return o ? std::string(statusName(o->status)) : std::string(); });
    hud.setFloat("journal.anySelected", [selectedObj] { return selectedObj() ? 1.0f : 0.0f; });
    hud.setText("journal.sort", [st] { return st->sort; });
    // Which list the window shows: a project gates its entries / quest-items panels on these.
    hud.setText("journal.view", [st] { return st->view; });
    hud.setFloat("journal.questItemsOpen", [st] { return st->view == "quest_items" ? 1.0f : 0.0f; });
    hud.setFloat("journal.entriesOpen", [st] { return st->view == "entries" ? 1.0f : 0.0f; });
    // The window's controls as rows (a repeater with actionBind "journal.button"), so an on-screen close / sort /
    // text-mode needs no static-button wiring: texts label, action.
    hud.setList("journal.buttons", [st] {
        std::vector<HudRecord> rows;
        auto add = [&](const std::string& label, const std::string& action) {
            HudRecord r;
            r.texts["label"] = label;
            r.texts["action"] = action;
            r.texts["payload"] = action;
            rows.push_back(std::move(r));
        };
        add("Sort: " + st->sort, "sort_next");
        add(st->textMode == "full" ? "Text: full" : "Text: brief", "text_mode");
        add("Close", "close");
        return rows;
    });
    hud.setText("journal.textMode", [st] { return st->textMode; });

    auto questItems = [host, st] {
        std::vector<HudRecord> rows;
        Core::Inventory* inv = host.inventoryGetter ? host.inventoryGetter() : host.inventory;
        if (!inv) return rows;
        for (int i = 0; i < inv->size(); ++i) {
            const auto s = inv->getSlot(i);
            if (!s || s->itemId.empty()) continue;
            const auto* def = Core::ItemRegistry::instance().getItem(s->itemId);
            if (!def || def->type != Core::ItemType::Quest) continue;
            HudRecord r;
            r.texts["id"] = s->itemId;
            r.texts["payload"] = s->itemId;
            r.texts["name"] = def->name.empty() ? s->itemId : def->name;
            r.texts["detail"] = def->description;
            r.floats["count"] = float(s->count);
            r.floats["selected"] = s->itemId == st->selectedItem ? 1.0f : 0.0f;
            rows.push_back(std::move(r));
        }
        return rows;
    };
    hud.setList("journal.questItems", questItems);
    hud.setFloat("journal.questItemsAny", [questItems] { return questItems().empty() ? 0.0f : 1.0f; });
    // The selected quest item (EndarSpire2 2026-12-31: a two-pane quest-items screen - pick on the left, one
    // description on the right). Defaults to the first item; an item no longer carried falls back the same way.
    auto selectedItemRow = [questItems, st]() -> std::optional<HudRecord> {
        const auto rows = questItems();
        if (rows.empty()) return std::nullopt;
        for (const auto& r : rows)
            if (r.texts.at("id") == st->selectedItem) return r;
        return rows.front();
    };
    auto itemText = [selectedItemRow](const char* key) {
        return [selectedItemRow, key] {
            const auto r = selectedItemRow();
            if (!r) return std::string();
            auto it = r->texts.find(key);
            return it != r->texts.end() ? it->second : std::string();
        };
    };
    hud.setText("journal.selectedQuestItem", itemText("id"));
    hud.setText("journal.selectedQuestItemName", itemText("name"));
    hud.setText("journal.selectedQuestItemDetail", itemText("detail"));
    hud.setFloat("journal.selectedQuestItemCount", [selectedItemRow] {
        const auto r = selectedItemRow();
        return r ? r->floats.at("count") : 0.0f;
    });
    hud.setFloat("journal.anyQuestItemSelected", [selectedItemRow] { return selectedItemRow() ? 1.0f : 0.0f; });

    auto select = [st, tracker, emit](const std::string& id) {
        auto* t = tracker();
        const auto* o = t ? t->getObjective(id) : nullptr;
        if (!o || o->hidden) return;   // an unknown or hidden id never becomes the selection
        st->selected = id;
        emit("journal_selected", {{"id", id}});
    };
    auto sortNext = [st, emit] {
        st->sort = st->sort == "priority" ? "name" : (st->sort == "name" ? "status" : "priority");
        emit("journal_sorted", {{"sort", st->sort}});
    };
    auto setSort = [st, emit](const std::string& s) {
        if (s != "priority" && s != "name" && s != "status") return;
        st->sort = s;
        emit("journal_sorted", {{"sort", st->sort}});
    };
    auto textMode = [st, emit] {
        st->textMode = st->textMode == "full" ? "brief" : "full";
        emit("journal_text_mode", {{"mode", st->textMode}});
    };
    auto setView = [st, emit](const std::string& v) {
        if (v != "entries" && v != "quest_items") return;
        st->view = v;
        emit("journal_view", {{"view", v}});
    };
    auto close = [host, emit] {
        if (host.close) host.close();
        emit("journal_closed", nlohmann::json::object());
    };
    auto field = [](const HudRecord& r, const char* a, const char* b) {
        auto it = r.texts.find(a);
        if (it != r.texts.end() && !it->second.empty()) return it->second;
        it = r.texts.find(b);
        return it != r.texts.end() ? it->second : std::string();
    };
    hud.setAction("journal.select", [select, field](const HudRecord& r) { select(field(r, "payload", "id")); });
    hud.setAction("journal.show_quest_items", [setView](const HudRecord&) { setView("quest_items"); });
    auto selectItem = [st, questItems, emit](const std::string& id) {
        for (const auto& r : questItems())
            if (r.texts.at("id") == id) {
                st->selectedItem = id;
                emit("journal_quest_item_selected", {{"id", id}});
                return;
            }
    };
    hud.setAction("journal.select_quest_item", [selectItem, field](const HudRecord& r) {
        selectItem(field(r, "payload", "id"));
    });
    hud.setAction("journal.show_entries", [setView](const HudRecord&) { setView("entries"); });
    hud.setAction("journal.toggle_quest_items", [setView, st](const HudRecord&) {
        setView(st->view == "quest_items" ? "entries" : "quest_items");
    });
    hud.setAction("journal.sort_next", [sortNext](const HudRecord&) { sortNext(); });
    hud.setAction("journal.set_sort", [setSort, field](const HudRecord& r) { setSort(field(r, "sort", "payload")); });
    hud.setAction("journal.text_mode", [textMode](const HudRecord&) { textMode(); });
    hud.setAction("journal.close", [close](const HudRecord&) { close(); });
    hud.setAction("journal.button", [=](const HudRecord& r) {
        const std::string a = field(r, "action", "payload");
        if (a == "close") close();
        else if (a == "sort_next") sortNext();
        else if (a == "text_mode") textMode();
        else if (a == "quest_items" || a == "entries") setView(a);
        else if (a == "toggle_quest_items") setView(st->view == "quest_items" ? "entries" : "quest_items");
        else if (a.rfind("select:", 0) == 0) select(a.substr(7));
        else if (a.rfind("select_quest_item:", 0) == 0) selectItem(a.substr(18));
        else if (a.rfind("sort:", 0) == 0) setSort(a.substr(5));
    });
}

}  // namespace UI
}  // namespace Phyxel
