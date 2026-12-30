#include "core/EquipmentSystem.h"
#include "core/ItemRegistry.h"
#include "utils/Logger.h"

namespace Phyxel {
namespace Core {

bool EquipmentSlots::equip(const ItemDefinition& item) {
    return equip(item, "");
}

bool EquipmentSlots::equip(const ItemDefinition& item, const std::string& instanceUuid) {
    if (item.equipSlot == EquipSlot::None) {
        LOG_WARN("Equipment", "Item '{}' has no equip slot", item.id);
        return false;
    }

    // Validate item type allows equipping
    if (item.type != ItemType::Weapon && item.type != ItemType::Tool &&
        item.type != ItemType::Equippable) {
        LOG_WARN("Equipment", "Item '{}' (type {}) cannot be equipped",
                 item.id, itemTypeToString(item.type));
        return false;
    }

    m_slots[item.equipSlot] = item;
    if (instanceUuid.empty()) m_instanceUuids.erase(item.equipSlot);
    else m_instanceUuids[item.equipSlot] = instanceUuid;
    if (m_onChanged) m_onChanged(item.equipSlot, item.id);
    return true;
}

bool EquipmentSlots::equipOffHand(const ItemDefinition& item) {
    if (item.equipSlot != EquipSlot::MainHand && item.equipSlot != EquipSlot::OffHand) {
        LOG_WARN("Equipment", "Item '{}' is not a hand item; it cannot go in the off hand", item.id);
        return false;
    }
    if (item.type != ItemType::Weapon && item.type != ItemType::Tool &&
        item.type != ItemType::Equippable) {
        LOG_WARN("Equipment", "Item '{}' (type {}) cannot be equipped",
                 item.id, itemTypeToString(item.type));
        return false;
    }
    m_slots[EquipSlot::OffHand] = item;
    m_instanceUuids.erase(EquipSlot::OffHand);
    if (m_onChanged) m_onChanged(EquipSlot::OffHand, item.id);
    return true;
}

std::string EquipmentSlots::getInstanceUuid(EquipSlot slot) const {
    auto it = m_instanceUuids.find(slot);
    return (it != m_instanceUuids.end()) ? it->second : std::string();
}

std::optional<std::string> EquipmentSlots::unequip(EquipSlot slot) {
    auto it = m_slots.find(slot);
    if (it == m_slots.end()) return std::nullopt;

    std::string itemId = it->second.id;
    m_slots.erase(it);
    m_instanceUuids.erase(slot);
    if (m_onChanged) m_onChanged(slot, "");
    return itemId;
}

const ItemDefinition* EquipmentSlots::getItem(EquipSlot slot) const {
    auto it = m_slots.find(slot);
    return (it != m_slots.end()) ? &it->second : nullptr;
}

bool EquipmentSlots::hasItem(EquipSlot slot) const {
    return m_slots.find(slot) != m_slots.end();
}

void EquipmentSlots::clear() {
    m_slots.clear();
    m_instanceUuids.clear();
}

std::unordered_map<EquipSlot, std::string> EquipmentSlots::getAllEquipped() const {
    std::unordered_map<EquipSlot, std::string> result;
    for (const auto& [slot, item] : m_slots) {
        result[slot] = item.id;
    }
    return result;
}

float EquipmentSlots::getTotalDamage() const {
    float total = 0.0f;
    for (const auto& [slot, item] : m_slots) {
        // H2: a main-hand weapon carried in the off hand adds no damage until dual-wield
        // strikes exist (H3); a true off-hand item (shield) counts as before.
        if (slot == EquipSlot::OffHand && item.equipSlot == EquipSlot::MainHand) continue;
        total += item.damage;
    }
    return total;
}

float EquipmentSlots::getTotalSpeed() const {
    float total = 1.0f;
    for (const auto& [slot, item] : m_slots) {
        if (item.speed != 1.0f) total *= item.speed;
    }
    return total;
}

float EquipmentSlots::getTotalReach() const {
    // Use the longest reach from equipped weapons/tools
    float maxReach = 1.5f; // default fist reach
    for (const auto& [slot, item] : m_slots) {
        if (item.reach > maxReach) maxReach = item.reach;
    }
    return maxReach;
}

nlohmann::json EquipmentSlots::toJson() const {
    nlohmann::json j = nlohmann::json::object();
    for (const auto& [slot, item] : m_slots) {
        j[equipSlotToString(slot)] = item.id;
    }
    return j;
}

void EquipmentSlots::fromJson(const nlohmann::json& j) {
    // {"Head": "iron_helmet", ...} as toJson writes it; item ids resolve through the ItemRegistry. This was an empty
    // stub until the equipment screen saved the player's slots (2026-12-30). Unknown ids are skipped with a warning.
    if (!j.is_object()) return;
    for (auto it = j.begin(); it != j.end(); ++it) {
        const EquipSlot slot = equipSlotFromString(it.key());
        if (slot == EquipSlot::None || !it->is_string()) continue;
        const auto* def = ItemRegistry::instance().getItem(it->get<std::string>());
        if (!def) {
            LOG_WARN("Equipment", "Saved {} item '{}' is not registered; slot left empty", it.key(),
                     it->get<std::string>());
            continue;
        }
        if (slot == EquipSlot::OffHand && def->equipSlot != EquipSlot::OffHand) equipOffHand(*def);
        else if (def->equipSlot == slot) equip(*def);
    }
}

} // namespace Core
} // namespace Phyxel
