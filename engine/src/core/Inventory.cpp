#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "core/WeaponProfile.h"
#include <algorithm>

#include "core/Uuid.h"

namespace Phyxel {
namespace Core {

Inventory::Inventory(int size) : m_slots(size), m_selectedSlot(0), m_creative(false) {}

namespace { bool g_holdAcquired = true; }
void Inventory::setHoldAcquiredItems(bool hold) { g_holdAcquired = hold; }
bool Inventory::holdAcquiredItems() { return g_holdAcquired; }

int Inventory::freeSlotForNewStack() const {
    int selectedFree = -1;
    for (int i = 0; i < static_cast<int>(m_slots.size()); ++i) {
        if (m_slots[i]) continue;
        if (!g_holdAcquired && i == m_selectedSlot) { selectedFree = i; continue; }
        return i;
    }
    return selectedFree;   // the selected slot only when it is the last free one
}

std::optional<ItemStack> Inventory::getSlot(int index) const {
    if (index < 0 || index >= static_cast<int>(m_slots.size())) return std::nullopt;
    return m_slots[index];
}

bool Inventory::setSlot(int index, const std::optional<ItemStack>& item) {
    if (index < 0 || index >= static_cast<int>(m_slots.size())) return false;
    m_slots[index] = item;
    return true;
}

void Inventory::clearSlot(int index) {
    if (index >= 0 && index < static_cast<int>(m_slots.size())) {
        m_slots[index] = std::nullopt;
    }
}

int Inventory::stackSizeFor(const std::string& itemId) {
    const ItemDefinition* def = ItemRegistry::instance().getItem(itemId);
    return (def && def->stackable) ? std::max(1, def->maxStack) : 1;
}

int Inventory::addItem(const std::string& material, int count) {
    if (count <= 0) return 0;
    int remaining = count;

    // First pass: merge into existing stacks of the same item
    for (auto& slot : m_slots) {
        if (remaining <= 0) break;
        if (slot && slot->itemId == material && slot->count < slot->maxStack) {
            int toAdd = std::min(remaining, slot->spaceLeft());
            slot->count += toAdd;
            remaining -= toAdd;
        }
    }

    // Second pass: fill empty slots. The stack size is the item DEFINITION's (one per
    // slot when the item is unknown to the registry) - the old literal 64 was Minecraft's.
    const int stackMax = stackSizeFor(material);
    while (remaining > 0) {
        const int i = freeSlotForNewStack();
        if (i < 0) break;
        int toAdd = std::min(remaining, stackMax);
        m_slots[i] = ItemStack{material, toAdd, stackMax};
        remaining -= toAdd;
    }

    return remaining; // Items that couldn't fit
}

bool Inventory::addItemStack(const ItemStack& stack) {
    ItemStack s = stack;
    // A stack is an individual if the item is unique OR it already carries an instance uuid
    // (e.g. one restored on pickup) — either way it must keep its own slot and its identity.
    if (s.isUnique() || !s.instanceUuid.empty()) {
        // Unique items each occupy their own slot and carry a stable instance uuid. A uuid-less "stack" whose
        // count is above its max (an old save) is several individuals: one slot each, all or nothing.
        if (s.instanceUuid.empty() && s.count > std::max(1, s.maxStack)) {
            const int per = std::max(1, s.maxStack);
            const int need = (s.count + per - 1) / per;
            int freeSlots = 0;
            for (const auto& slot : m_slots) if (!slot) ++freeSlots;
            if (freeSlots < need) return false;  // inventory full - nothing moved
            for (int left = s.count; left > 0;) {
                ItemStack one = s;
                one.count = std::min(left, per);
                one.instanceUuid = Uuid::generate();
                if (const int i = freeSlotForNewStack(); i >= 0) m_slots[i] = one;
                left -= one.count;
            }
            return true;
        }
        if (s.instanceUuid.empty()) s.instanceUuid = Uuid::generate();
        if (const int i = freeSlotForNewStack(); i >= 0) { m_slots[i] = s; return true; }
        return false;  // inventory full
    }
    // Fungible: merge into existing stacks, then fill empties (uuid stays empty).
    int remaining = s.count;
    for (auto& slot : m_slots) {
        if (remaining <= 0) break;
        if (slot && slot->canMerge(s)) {
            int toAdd = std::min(remaining, slot->spaceLeft());
            slot->count += toAdd;
            remaining -= toAdd;
        }
    }
    while (remaining > 0) {
        const int i = freeSlotForNewStack();
        if (i < 0) break;
        int toAdd = std::min(remaining, s.maxStack);
        m_slots[i] = ItemStack{s.itemId, toAdd, s.maxStack};
        remaining -= toAdd;
    }
    return remaining == 0;
}

int Inventory::removeItem(const std::string& material, int count) {
    if (count <= 0) return 0;
    int toRemove = count;

    // Remove from last slots first (preserve hotbar)
    for (int i = static_cast<int>(m_slots.size()) - 1; i >= 0; --i) {
        if (toRemove <= 0) break;
        if (m_slots[i] && m_slots[i]->itemId == material) {
            int take = std::min(toRemove, m_slots[i]->count);
            m_slots[i]->count -= take;
            toRemove -= take;
            if (m_slots[i]->count <= 0) {
                m_slots[i] = std::nullopt;
            }
        }
    }

    return count - toRemove; // Number actually removed
}

int Inventory::countItem(const std::string& material) const {
    int total = 0;
    for (const auto& slot : m_slots) {
        if (slot && slot->itemId == material) {
            total += slot->count;
        }
    }
    return total;
}

bool Inventory::hasItem(const std::string& material, int count) const {
    return countItem(material) >= count;
}

void Inventory::clear() {
    for (auto& slot : m_slots) {
        slot = std::nullopt;
    }
}

bool Inventory::setSelectedSlot(int slot) {
    // The selected slot is a HOTBAR slot (0..HOTBAR_SIZE-1), not any inventory slot — bound by the
    // hotbar size, not the full 36-slot store. (Also guard the backing store for sub-hotbar sizes.)
    if (slot < 0 || slot >= HOTBAR_SIZE || slot >= static_cast<int>(m_slots.size())) return false;
    m_selectedSlot = slot;
    return true;
}

std::string Inventory::getSelectedMaterial() const {
    if (m_selectedSlot < 0 || m_selectedSlot >= static_cast<int>(m_slots.size())) return "";
    const auto& slot = m_slots[m_selectedSlot];
    return slot ? slot->itemId : "";
}

bool Inventory::consumeSelected() {
    if (m_creative) return true; // Never consume in creative mode
    if (m_selectedSlot < 0 || m_selectedSlot >= static_cast<int>(m_slots.size())) return false;
    auto& slot = m_slots[m_selectedSlot];
    if (!slot || slot->count <= 0) return false;
    slot->count--;
    if (slot->count <= 0) {
        slot = std::nullopt;
    }
    return true;
}

nlohmann::json Inventory::toJson() const {
    nlohmann::json j;
    j["size"] = m_slots.size();
    j["selected_slot"] = m_selectedSlot;
    j["creative"] = m_creative;

    nlohmann::json slotsArr = nlohmann::json::array();
    for (int i = 0; i < static_cast<int>(m_slots.size()); ++i) {
        if (m_slots[i]) {
            nlohmann::json slotJ = m_slots[i]->toJson();
            slotJ["slot"] = i;
            slotsArr.push_back(slotJ);
        }
    }
    j["slots"] = slotsArr;

    // Hotbar summary
    nlohmann::json hotbar = nlohmann::json::array();
    for (int i = 0; i < HOTBAR_SIZE && i < static_cast<int>(m_slots.size()); ++i) {
        if (m_slots[i]) {
            nlohmann::json h = m_slots[i]->toJson();
            h["slot"] = i;
            h["selected"] = (i == m_selectedSlot);
            hotbar.push_back(h);
        } else {
            hotbar.push_back({{"slot", i}, {"empty", true}, {"selected", (i == m_selectedSlot)}});
        }
    }
    j["hotbar"] = hotbar;
    return j;
}

void Inventory::fromJson(const nlohmann::json& j) {
    if (j.contains("size")) {
        m_slots.resize(j["size"].get<int>());
    }
    m_selectedSlot = j.value("selected_slot", 0);
    m_creative = j.value("creative", false);

    // Clear and load
    for (auto& slot : m_slots) slot = std::nullopt;
    if (j.contains("slots")) {
        for (const auto& slotJ : j["slots"]) {
            int idx = slotJ.value("slot", -1);
            if (idx >= 0 && idx < static_cast<int>(m_slots.size())) {
                ItemStack stack;
                stack.itemId = slotJ.value("material", "Default");
                stack.count = slotJ.value("count", 1);
                stack.maxStack = slotJ.value("max_stack", 64);
                if (slotJ.contains("durability")) {
                    stack.durability = slotJ.value("durability", -1);
                }
                stack.instanceUuid = slotJ.value("uuid", "");
                if (slotJ.contains("sockets") && slotJ["sockets"].is_array())
                    for (const auto& s : slotJ["sockets"]) stack.sockets.push_back(s.is_string() ? s.get<std::string>() : "");
                // Lazy backfill: a unique item saved before instance uuids existed gets one on load.
                if (stack.instanceUuid.empty() && stack.isUnique()) stack.instanceUuid = Uuid::generate();
                m_slots[idx] = stack;
            }
        }
    }
}

// ---- Weapon upgrade sockets (W5, docs/WeaponProperties.md) -------------------------------------------------

nlohmann::json Inventory::setSocket(int slot, int socket, const std::string& upgradeItemId) {
    using nlohmann::json;
    if (slot < 0 || slot >= size() || !m_slots[slot]) return {{"error", "slot " + std::to_string(slot) + " is empty"}};
    ItemStack weapon = *m_slots[slot];
    const ItemDefinition* def = ItemRegistry::instance().getItem(weapon.itemId);
    if (!def || !def->weapon.is_object())
        return {{"error", "'" + weapon.itemId + "' in slot " + std::to_string(slot) + " has no weapon block"}};
    const WeaponProfile prof = WeaponProfile::parse(def->weapon);
    if (socket < 0 || socket >= static_cast<int>(prof.sockets.size()))
        return {{"error", "'" + weapon.itemId + "' has " + std::to_string(prof.sockets.size()) + " socket(s); no socket " +
                          std::to_string(socket)}, {"sockets", prof.sockets}};
    const std::string type = prof.sockets[socket];
    if (!upgradeItemId.empty()) {
        if (std::string why = WeaponProfile::upgradeFits(upgradeItemId, type); !why.empty())
            return {{"error", why}, {"socket", socket}, {"type", type}};
        if (!m_creative && countItem(upgradeItemId) < 1)
            return {{"error", "the inventory holds no '" + upgradeItemId + "'"}};
    }
    weapon.sockets.resize(prof.sockets.size());
    const std::string previous = weapon.sockets[socket];
    if (previous == upgradeItemId) return {{"success", true}, {"unchanged", true}, {"slot", slot}, {"sockets", weapon.sockets}};

    // A socketed weapon is an individual: split it off its stack, take the upgrade, return the one it replaces.
    // Any failure restores the inventory exactly.
    const std::vector<std::optional<ItemStack>> before = m_slots;
    auto undo = [&](const std::string& why) { m_slots = before; return json{{"error", why}}; };
    int target = slot;
    if (weapon.count > 1) {
        ItemStack rest = *m_slots[slot];
        rest.count -= 1;
        m_slots[slot] = rest;
        weapon.count = 1;
        target = -1;
        for (int i = 0; i < size(); ++i) if (!m_slots[i]) { target = i; break; }
        if (target < 0) return undo("no free slot to split one '" + weapon.itemId + "' off its stack");
    }
    weapon.maxStack = 1;
    if (weapon.instanceUuid.empty()) weapon.instanceUuid = Uuid::generate();
    weapon.sockets[socket] = upgradeItemId;
    while (!weapon.sockets.empty() && weapon.sockets.back().empty()) weapon.sockets.pop_back();
    m_slots[target] = weapon;
    if (!upgradeItemId.empty() && !m_creative && removeItem(upgradeItemId, 1) != 1)
        return undo("could not take '" + upgradeItemId + "' from the inventory");
    if (!previous.empty() && !m_creative && addItem(previous, 1) != 0)
        return undo("no room to return '" + previous + "'");
    json r = {{"success", true}, {"slot", target}, {"socket", socket}, {"type", type},
              {"upgrade", upgradeItemId}, {"sockets", weapon.sockets}};
    if (!previous.empty()) r["returned"] = previous;
    return r;
}

std::vector<std::string> Inventory::socketsOf(const std::string& itemId) const {
    if (itemId.empty()) return {};
    if (m_selectedSlot >= 0 && m_selectedSlot < size() && m_slots[m_selectedSlot] &&
        m_slots[m_selectedSlot]->itemId == itemId)
        return m_slots[m_selectedSlot]->sockets;
    for (const auto& s : m_slots)
        if (s && s->itemId == itemId && !s->sockets.empty()) return s->sockets;
    return {};
}

} // namespace Core
} // namespace Phyxel
