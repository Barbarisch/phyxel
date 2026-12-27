#include "core/ItemUse.h"
#include "core/WeaponProfile.h"
#include <algorithm>
#include "core/ItemRegistry.h"
#include "core/MaterialRegistry.h"
#include "physics/Material.h"
#include "utils/Logger.h"

#include <fstream>

namespace Phyxel {
namespace Core {

ItemRegistry& ItemRegistry::instance() {
    static ItemRegistry s_instance;
    return s_instance;
}

bool ItemRegistry::registerItem(const ItemDefinition& def) {
    if (def.id.empty()) {
        LOG_WARN("ItemRegistry", "Cannot register item with empty ID");
        return false;
    }
    auto [it, inserted] = m_items.emplace(def.id, def);
    if (!inserted) {
        LOG_WARN("ItemRegistry", "Item '{}' already registered — skipping", def.id);
    }
    return inserted;
}

const ItemDefinition* ItemRegistry::getItem(const std::string& id) const {
    auto it = m_items.find(id);
    return (it != m_items.end()) ? &it->second : nullptr;
}

bool ItemRegistry::hasItem(const std::string& id) const {
    return m_items.find(id) != m_items.end();
}

std::vector<const ItemDefinition*> ItemRegistry::getItemsByType(ItemType type) const {
    std::vector<const ItemDefinition*> result;
    for (const auto& [id, def] : m_items) {
        if (def.type == type) {
            result.push_back(&def);
        }
    }
    return result;
}

std::vector<std::string> ItemRegistry::getAllItemIds() const {
    std::vector<std::string> ids;
    ids.reserve(m_items.size());
    for (const auto& [id, def] : m_items) {
        ids.push_back(id);
    }
    return ids;
}

int ItemRegistry::loadFromFile(const std::string& filepath) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        LOG_WARN("ItemRegistry", "Could not open items file: {}", filepath);
        return 0;
    }

    try {
        nlohmann::json j = nlohmann::json::parse(file);
        if (j.contains("items") && j["items"].is_array()) {
            return loadFromJson(j["items"]);
        } else if (j.is_array()) {
            return loadFromJson(j);
        }
        LOG_WARN("ItemRegistry", "Items file has no 'items' array: {}", filepath);
        return 0;
    } catch (const nlohmann::json::exception& e) {
        LOG_ERROR("ItemRegistry", "Failed to parse items file {}: {}", filepath, e.what());
        return 0;
    }
}

int ItemRegistry::loadFromJson(const nlohmann::json& itemsArray) {
    int loaded = 0;
    for (const auto& itemJson : itemsArray) {
        try {
            ItemDefinition def = ItemDefinition::fromJson(itemJson);
            for (const auto& w : def.ranged.warnings) LOG_WARN("ItemRegistry", "item '{}': {}", def.id, w);
            if (registerItem(def)) {
                ++loaded;
            }
        } catch (const nlohmann::json::exception& e) {
            LOG_WARN("ItemRegistry", "Failed to parse item definition: {}", e.what());
        }
    }
    LOG_INFO("ItemRegistry", "Loaded {} item definitions", loaded);
    return loaded;
}

void ItemRegistry::clear() {
    m_items.clear();
    m_projectIds.clear();
    m_shadowed.clear();
}

int ItemRegistry::applyProjectItems(const nlohmann::json& items, std::vector<std::string>* warnings) {
    // Undo the previous project layer: drop its items, restore any engine item it overrode.
    for (const auto& id : m_projectIds) m_items.erase(id);
    for (auto& [id, def] : m_shadowed) m_items[id] = def;
    m_projectIds.clear();
    m_shadowed.clear();
    if (items.is_null()) return 0;
    auto warn = [&](const std::string& w) {
        LOG_WARN("ItemRegistry", "game.json items: {}", w);
        if (warnings) warnings->push_back(w);
    };
    if (!items.is_array()) { warn("'items' must be an array"); return 0; }
    int loaded = 0;
    for (size_t i = 0; i < items.size(); ++i) {
        const auto& j = items[i];
        if (!j.is_object() || !j.contains("id") || !j["id"].is_string() || j["id"].get<std::string>().empty()) {
            warn("items[" + std::to_string(i) + "] has no string 'id' - skipped");
            continue;
        }
        ItemDefinition def;
        try { def = ItemDefinition::fromJson(j); }
        catch (const nlohmann::json::exception& e) {
            warn("items[" + std::to_string(i) + "] ('" + j["id"].get<std::string>() + "'): " + e.what());
            continue;
        }
        for (const auto& w : def.ranged.warnings) warn("item '" + def.id + "': " + w);
        if (def.weapon.is_object()) {   // docs/WeaponProperties.md: report, never silently flatten
            const WeaponProfile wp = WeaponProfile::parse(def.weapon);
            for (const auto& e : wp.errors) warn("item '" + def.id + "': " + e);
            for (const auto& w : wp.warnings) warn("item '" + def.id + "': " + w);
        }
        if (!def.use.is_null()) {   // core/ItemUse.h: bad or unknown "use" keys are reported, never dropped
            std::vector<std::string> problems;
            ItemUseDef::fromJson(def.use, &problems);
            if (!def.use.is_object()) problems.push_back("use must be an object like {\"heal\": 20}");
            for (const auto& p : problems) warn("item '" + def.id + "': " + p);
        }
        if (std::find(m_projectIds.begin(), m_projectIds.end(), def.id) != m_projectIds.end()) {
            warn("items[" + std::to_string(i) + "]: duplicate id '" + def.id + "' - the first definition is kept");
            continue;
        }
        if (auto it = m_items.find(def.id); it != m_items.end()) m_shadowed[def.id] = it->second;
        m_items[def.id] = def;
        m_projectIds.push_back(def.id);
        ++loaded;
    }
    LOG_INFO("ItemRegistry", "game.json items: registered {} project item(s)", loaded);
    return loaded;
}

void ItemRegistry::registerMaterialItems() {
    auto& reg = Phyxel::Core::MaterialRegistry::instance();
    auto names = reg.getAllMaterialNames();
    int registered = 0;
    for (const auto& name : names) {
        // Skip if already registered (user-defined items take priority)
        if (hasItem(name)) continue;

        ItemDefinition def;
        def.id = name;
        def.name = name;
        def.type = ItemType::Material;
        def.stackable = true;
        def.maxStack = 64;
        def.description = name + " material";

        if (registerItem(def)) {
            ++registered;
        }
    }
    if (registered > 0) {
        LOG_INFO("ItemRegistry", "Auto-registered {} materials as items", registered);
    }
}

} // namespace Core
} // namespace Phyxel
