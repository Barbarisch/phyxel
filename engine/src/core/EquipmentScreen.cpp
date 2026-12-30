#include "core/EquipmentScreen.h"

#include "core/EquipmentSystem.h"
#include "core/Inventory.h"
#include "core/ItemRegistry.h"

#include <algorithm>

namespace Phyxel {
namespace Core {

namespace {
bool fail(std::string* error, const std::string& m) {
    if (error) *error = m;
    return false;
}
const EquipSlot kAllSlots[] = {EquipSlot::MainHand, EquipSlot::OffHand, EquipSlot::Head,
                               EquipSlot::Chest,    EquipSlot::Legs,    EquipSlot::Feet};

bool fitsSlot(const ItemDefinition& def, EquipSlot slot) {
    if (def.type != ItemType::Weapon && def.type != ItemType::Tool && def.type != ItemType::Equippable) return false;
    if (def.equipSlot == slot) return true;
    // The off hand also takes a one-hand main-hand item (EquipmentSlots::equipOffHand).
    return slot == EquipSlot::OffHand && def.equipSlot == EquipSlot::MainHand && def.held.hands != 2;
}

std::string displayName(const std::string& id) {
    const auto* def = ItemRegistry::instance().getItem(id);
    return def && !def->name.empty() ? def->name : id;
}
}  // namespace

std::string equipSlotKey(EquipSlot slot) {
    switch (slot) {
        case EquipSlot::MainHand: return "main_hand";
        case EquipSlot::OffHand:  return "off_hand";
        case EquipSlot::Head:     return "head";
        case EquipSlot::Chest:    return "chest";
        case EquipSlot::Legs:     return "legs";
        case EquipSlot::Feet:     return "feet";
        default:                  return "";
    }
}

bool equipSlotFromKey(const std::string& key, EquipSlot& out) {
    for (EquipSlot s : kAllSlots)
        if (equipSlotKey(s) == key) { out = s; return true; }
    return false;
}

std::string equipSlotLabel(EquipSlot slot) {
    switch (slot) {
        case EquipSlot::MainHand: return "Main hand";
        case EquipSlot::OffHand:  return "Off hand";
        case EquipSlot::Head:     return "Head";
        case EquipSlot::Chest:    return "Chest";
        case EquipSlot::Legs:     return "Legs";
        case EquipSlot::Feet:     return "Feet";
        default:                  return "";
    }
}

bool EquipmentScreen::parse(const nlohmann::json& a, nlohmann::json* card, std::string* error) {
    const std::string who = "show_equipment";
    auto str = [&](const char* k) -> bool { return !a.contains(k) || a[k].is_string(); };
    for (const char* k : {"id", "character", "title", "portrait"})
        if (!str(k)) return fail(error, who + ": \"" + k + "\" must be a string");
    nlohmann::json slots = nlohmann::json::array();
    if (a.contains("slots")) {
        if (!a["slots"].is_array() || a["slots"].empty())
            return fail(error, who + ": \"slots\" must be a non-empty array of slot names");
        for (const auto& v : a["slots"]) {
            EquipSlot s;
            if (!v.is_string() || !equipSlotFromKey(v.get<std::string>(), s))
                return fail(error, who + ": unknown slot " + v.dump() +
                                   " (head, chest, legs, feet, main_hand, off_hand)");
            slots.push_back(v.get<std::string>());
        }
    }
    const std::string character = a.value("character", std::string("player"));
    std::string portrait = a.value("portrait", std::string());
    if (a.contains("portraits")) {
        if (!a["portraits"].is_object()) return fail(error, who + ": \"portraits\" must be {character id: image}");
        for (auto it = a["portraits"].begin(); it != a["portraits"].end(); ++it)
            if (!it->is_string()) return fail(error, who + ": portrait of '" + it.key() + "' must be a path");
        if (a["portraits"].contains(character)) portrait = a["portraits"][character].get<std::string>();
    }
    if (card)
        *card = {{"kind", "equipment"}, {"id", a.value("id", std::string())}, {"character", character},
                 {"title", a.value("title", std::string("Equipment"))}, {"portrait", portrait}, {"slots", slots}};
    return true;
}

void EquipmentScreen::open(const nlohmann::json& card, Target target) {
    card_ = card;
    target_ = std::move(target);
    open_ = true;
    const auto shown = shownSlots();
    active_ = shown.empty() ? EquipSlot::None : shown.front();
}

void EquipmentScreen::close() {
    open_ = false;
    target_ = Target{};
}

std::vector<EquipSlot> EquipmentScreen::shownSlots() const {
    std::vector<EquipSlot> out;
    const auto list = card_.value("slots", nlohmann::json::array());
    for (const auto& v : list) {
        EquipSlot s;
        if (v.is_string() && equipSlotFromKey(v.get<std::string>(), s)) out.push_back(s);
    }
    if (out.empty()) out.assign(std::begin(kAllSlots), std::end(kAllSlots));
    return out;
}

bool EquipmentScreen::pickSlot(EquipSlot slot, std::string* error) {
    const auto shown = shownSlots();
    if (std::find(shown.begin(), shown.end(), slot) == shown.end())
        return fail(error, "slot '" + equipSlotKey(slot) + "' is not on this screen");
    active_ = slot;
    return true;
}

bool EquipmentScreen::hostOwns(EquipSlot slot) const {
    return target_.handGet && target_.handSet &&
           std::find(target_.hostSlots.begin(), target_.hostSlots.end(), slot) != target_.hostSlots.end();
}

std::string EquipmentScreen::itemIn(EquipSlot slot) const {
    if (hostOwns(slot)) return target_.handGet(slot);
    if (!target_.slots) return std::string();
    const auto* def = target_.slots->getItem(slot);
    return def ? def->id : std::string();
}

std::vector<EquipmentScreen::Candidate> EquipmentScreen::candidates(const Inventory& inv, EquipSlot slot) const {
    std::vector<Candidate> out;
    for (int i = 0; i < inv.size(); ++i) {
        const auto s = inv.getSlot(i);
        if (!s || s->itemId.empty() || s->count <= 0) continue;
        const auto* def = ItemRegistry::instance().getItem(s->itemId);
        if (!def || !fitsSlot(*def, slot)) continue;
        out.push_back({i, s->itemId, displayName(s->itemId)});
    }
    return out;
}

bool EquipmentScreen::equip(Inventory& inv, int inventoryIndex, nlohmann::json* changed, std::string* error) {
    if (!open_) return fail(error, "the equipment screen is not open");
    const EquipSlot slot = active_;
    const auto s = inv.getSlot(inventoryIndex);
    if (!s || s->itemId.empty() || s->count <= 0)
        return fail(error, "inventory slot " + std::to_string(inventoryIndex) + " is empty");
    const auto* def = ItemRegistry::instance().getItem(s->itemId);
    if (!def || !fitsSlot(*def, slot))
        return fail(error, "'" + s->itemId + "' does not go in the " + equipSlotLabel(slot) + " slot");
    const std::string previous = itemIn(slot);
    if (hostOwns(slot)) {
        if (!target_.handSet(slot, s->itemId, error)) return false;
    } else {
        if (!target_.slots) return fail(error, "this character has no equipment slots");
        // Return the replaced item first, so a full inventory refuses before anything moves.
        ItemStack back;
        if (!previous.empty()) {
            back.itemId = previous;
            back.count = 1;
            back.maxStack = Inventory::stackSizeFor(previous);
            back.instanceUuid = target_.slots->getInstanceUuid(slot);
        }
        // Take ONE out of the inventory slot.
        ItemStack taken = *s;
        taken.count = 1;
        auto rest = *s;
        rest.count -= 1;
        inv.setSlot(inventoryIndex, rest.count > 0 ? std::optional<ItemStack>(rest) : std::nullopt);
        if (!previous.empty() && !inv.addItemStack(back)) {
            inv.setSlot(inventoryIndex, *s);   // undo
            return fail(error, "no room in the inventory for '" + previous + "'");
        }
        const bool ok = slot == EquipSlot::OffHand && def->equipSlot != EquipSlot::OffHand
                            ? target_.slots->equipOffHand(*def)
                            : target_.slots->equip(*def, taken.instanceUuid);
        if (!ok) {   // undo both moves
            if (!previous.empty()) inv.removeItem(previous, 1);
            inv.setSlot(inventoryIndex, *s);
            return fail(error, "'" + s->itemId + "' cannot be equipped");
        }
    }
    if (changed)
        *changed = {{"id", card_.value("id", std::string())}, {"character", target_.id},
                    {"slot", equipSlotKey(slot)}, {"item", s->itemId}, {"previous", previous}};
    return true;
}

bool EquipmentScreen::unequip(Inventory& inv, EquipSlot slot, nlohmann::json* changed, std::string* error) {
    if (!open_) return fail(error, "the equipment screen is not open");
    const std::string item = itemIn(slot);
    if (item.empty()) return fail(error, "the " + equipSlotLabel(slot) + " slot is empty");
    if (hostOwns(slot)) {
        if (!target_.handSet(slot, std::string(), error)) return false;
    } else {
        ItemStack back;
        back.itemId = item;
        back.count = 1;
        back.maxStack = Inventory::stackSizeFor(item);
        back.instanceUuid = target_.slots->getInstanceUuid(slot);
        if (!inv.addItemStack(back)) return fail(error, "no room in the inventory for '" + item + "'");
        target_.slots->unequip(slot);
    }
    if (changed)
        *changed = {{"id", card_.value("id", std::string())}, {"character", target_.id},
                    {"slot", equipSlotKey(slot)}, {"item", item}};
    return true;
}

}  // namespace Core
}  // namespace Phyxel
