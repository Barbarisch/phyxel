#include "ui/EquipmentHud.h"

#include "core/EquipmentScreen.h"
#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "ui/HudDataContext.h"
#include "ui/MenuDefinition.h"

#include <memory>

namespace Phyxel {
namespace UI {

namespace {
std::string nameOf(const std::string& id) {
    if (id.empty()) return std::string();
    const auto* def = Core::ItemRegistry::instance().getItem(id);
    return def && !def->name.empty() ? def->name : id;
}
const Core::EquipSlot kSlots[] = {Core::EquipSlot::MainHand, Core::EquipSlot::OffHand, Core::EquipSlot::Head,
                                  Core::EquipSlot::Chest,    Core::EquipSlot::Legs,    Core::EquipSlot::Feet};
}  // namespace

void registerEquipmentHud(HudDataContext& hud, EquipmentHudHost hostIn) {
    auto host = std::make_shared<EquipmentHudHost>(std::move(hostIn));
    auto open = [host] { return host->screen && host->screen->isOpen(); };
    auto emit = [host](const std::string& e, const nlohmann::json& d) { if (host->emit) host->emit(e, d); };

    hud.setFloat("equipment.open", [open] { return open() ? 1.0f : 0.0f; });
    hud.setText("equipment.title", [host] {
        return host->screen ? host->screen->card().value("title", std::string("Equipment")) : std::string();
    });
    hud.setText("equipment.character", [host] {
        if (!host->screen) return std::string();
        const auto& t = host->screen->target();
        return t.name.empty() ? t.id : t.name;
    });
    hud.setText("equipment.portrait", [host] {
        return host->screen ? host->screen->card().value("portrait", std::string()) : std::string();
    });
    hud.setText("equipment.active", [host] {
        return host->screen ? Core::equipSlotKey(host->screen->activeSlot()) : std::string();
    });
    hud.setText("equipment.active_label", [host] {
        return host->screen ? Core::equipSlotLabel(host->screen->activeSlot()) : std::string();
    });
    for (Core::EquipSlot s : kSlots) {
        const std::string key = "equipment.slot." + Core::equipSlotKey(s);
        hud.setText(key, [host, s] { return host->screen ? nameOf(host->screen->itemIn(s)) : std::string(); });
        hud.setText(key + ".id", [host, s] { return host->screen ? host->screen->itemIn(s) : std::string(); });
    }
    hud.setList("equipment.slots", [host] {
        std::vector<HudRecord> rows;
        if (!host->screen || !host->screen->isOpen()) return rows;
        for (Core::EquipSlot s : host->screen->shownSlots()) {
            HudRecord r;
            const std::string item = host->screen->itemIn(s);
            const bool active = s == host->screen->activeSlot();
            r.texts["slot"] = Core::equipSlotKey(s);
            r.texts["item"] = item;
            r.texts["name"] = nameOf(item);
            r.texts["label"] = (active ? "> " : "") + Core::equipSlotLabel(s) + ": " +
                               (item.empty() ? std::string("(empty)") : nameOf(item));
            r.floats["active"] = active ? 1.0f : 0.0f;
            r.floats["selected"] = active ? 1.0f : 0.0f;
            rows.push_back(std::move(r));
        }
        return rows;
    });
    // An item's "usableWhen" HUD expression (story.player_class_soldier...) decides whether the current character can
    // use it (EndarSpire2 2027-01-02). Each candidate carries usable 0/1; the player's option hides the unusable ones.
    const HudDataContext* ctx = &hud;
    auto usable = [ctx](const std::string& itemId) {
        const auto* def = Core::ItemRegistry::instance().getItem(itemId);
        return !def || def->usableWhen.empty() || evalVisibleWhen(def->usableWhen, *ctx);
    };
    hud.setList("equipment.candidates", [host, usable] {
        std::vector<HudRecord> rows;
        if (!host->screen || !host->screen->isOpen() || !host->inventory) return rows;
        const bool hide = host->hideUnusable && host->hideUnusable();
        for (const auto& c : host->screen->candidates(*host->inventory, host->screen->activeSlot())) {
            const bool ok = usable(c.itemId);
            if (!ok && hide) continue;
            HudRecord r;
            r.texts["index"] = std::to_string(c.inventoryIndex);
            r.texts["item"] = c.itemId;
            r.texts["label"] = c.name;
            r.texts["tooltip"] = ok ? c.name : c.name + " (can't use)";
            r.floats["usable"] = ok ? 1.0f : 0.0f;
            r.floats["enabled"] = ok ? 1.0f : 0.0f;
            rows.push_back(std::move(r));
        }
        if (rows.empty()) {
            HudRecord none;
            none.texts["label"] = "(nothing to equip here)";
            none.floats["enabled"] = 0.0f;
            rows.push_back(std::move(none));
        }
        return rows;
    });
    hud.setList("equipment.stats", [host] {
        std::vector<HudRecord> rows;
        if (!host->stats) return rows;
        for (const auto& st : host->stats()) {
            if (st.size() < 3) continue;
            HudRecord r;
            r.texts["key"] = st[0];
            r.texts["label"] = st[1] + ": " + st[2];
            r.texts["value"] = st[2];
            rows.push_back(std::move(r));
        }
        return rows;
    });
    for (const char* key : {"health", "max_health", "level", "damage", "reach"}) {
        const std::string k = key;
        hud.setText("equipment.stat." + k, [host, k] {
            if (!host->stats) return std::string();
            for (const auto& st : host->stats())
                if (st.size() >= 3 && st[0] == k) return st[2];
            return std::string();
        });
    }
    hud.setList("equipment.buttons", [] {
        HudRecord un, close;
        un.texts["label"] = "Unequip";
        un.texts["action"] = "unequip";
        close.texts["label"] = "Close";
        close.texts["action"] = "close";
        return std::vector<HudRecord>{un, close};
    });

    hud.setAction("equipment.pick_slot", [host, emit](const HudRecord& r) {
        if (!host->screen || !host->screen->isOpen()) return;
        auto it = r.texts.find("slot");
        Core::EquipSlot s;
        std::string err;
        if (it == r.texts.end() || !Core::equipSlotFromKey(it->second, s) || !host->screen->pickSlot(s, &err))
            emit("equipment_action_failed", {{"action", "pick_slot"}, {"reason", err.empty() ? "no slot" : err}});
    });
    hud.setAction("equipment.equip", [host, emit, usable](const HudRecord& r) {
        if (!host->screen || !host->screen->isOpen() || !host->inventory) return;
        auto it = r.texts.find("index");
        if (it == r.texts.end() || it->second.empty()) return;   // the "(nothing to equip here)" row
        if (auto item = r.texts.find("item"); item != r.texts.end() && !usable(item->second)) {
            emit("equipment_action_failed", {{"action", "equip"}, {"item", item->second},
                                             {"reason", "this character can't use '" + item->second + "'"}});
            return;
        }
        nlohmann::json changed;
        std::string err;
        int index = -1;
        try { index = std::stoi(it->second); } catch (...) {}
        if (host->screen->equip(*host->inventory, index, &changed, &err)) emit("item_equipped", changed);
        else emit("equipment_action_failed", {{"action", "equip"}, {"reason", err}});
    });
    auto unequip = [host, emit](const HudRecord& r) {
        if (!host->screen || !host->screen->isOpen() || !host->inventory) return;
        Core::EquipSlot s = host->screen->activeSlot();
        auto it = r.texts.find("slot");
        if (it != r.texts.end()) Core::equipSlotFromKey(it->second, s);
        nlohmann::json changed;
        std::string err;
        if (host->screen->unequip(*host->inventory, s, &changed, &err)) emit("item_unequipped", changed);
        else emit("equipment_action_failed", {{"action", "unequip"}, {"reason", err}});
    };
    auto closeFn = [host, emit](const HudRecord&) {
        if (!host->screen || !host->screen->isOpen()) return;
        const nlohmann::json d = {{"id", host->screen->card().value("id", std::string())},
                                  {"character", host->screen->target().id}};
        host->screen->close();
        emit("equipment_closed", d);
        if (host->onClosed) host->onClosed();
    };
    hud.setAction("equipment.unequip", unequip);
    hud.setAction("equipment.close", closeFn);
    // One action for the button row: "action" picks unequip or close.
    hud.setAction("equipment.button", [unequip, closeFn](const HudRecord& r) {
        auto it = r.texts.find("action");
        if (it != r.texts.end() && it->second == "close") closeFn(r);
        else unequip(r);
    });
}

}  // namespace UI
}  // namespace Phyxel
