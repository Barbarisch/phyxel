#pragma once

#include "core/ItemDefinition.h"

#include <string>
#include <unordered_map>
#include <vector>
#include <optional>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

// ============================================================================
// ItemRegistry — central registry of all item definitions
// ============================================================================
class ItemRegistry {
public:
    /// Get the global singleton instance.
    static ItemRegistry& instance();

    /// Register an item definition. Returns false if the ID already exists.
    bool registerItem(const ItemDefinition& def);

    /// Look up an item by ID. Returns nullptr if not found.
    const ItemDefinition* getItem(const std::string& id) const;

    /// Check if an item ID is registered.
    bool hasItem(const std::string& id) const;

    /// Get all items of a specific type.
    std::vector<const ItemDefinition*> getItemsByType(ItemType type) const;

    /// Get all registered item IDs.
    std::vector<std::string> getAllItemIds() const;

    /// Get total count of registered items.
    size_t count() const { return m_items.size(); }

    /// Load item definitions from a JSON file. Returns number of items loaded.
    int loadFromFile(const std::string& filepath);

    /// Load item definitions from a JSON array.
    int loadFromJson(const nlohmann::json& itemsArray);

    /// Clear all registered items.
    void clear();

    /// Ensure all engine materials are registered as Material-type items.
    /// Call this after MaterialRegistry is initialized.
    void registerMaterialItems();

    /// A game's own item definitions (game.json "items": [ItemDefinition JSON, e.g.
    /// {"id","name","stackable","maxStack",...}]). A project item may override an engine item of
    /// the same id. Each call REPLACES the previous call's items (a reload never doubles them, and
    /// overridden engine items come back when a project stops defining them). Returns the number
    /// registered; malformed entries are skipped with a reason in `warnings`.
    int applyProjectItems(const nlohmann::json& items, std::vector<std::string>* warnings = nullptr);

    /// Ids registered by the last applyProjectItems call.
    const std::vector<std::string>& projectItemIds() const { return m_projectIds; }

private:
    ItemRegistry() = default;
    ItemRegistry(const ItemRegistry&) = delete;
    ItemRegistry& operator=(const ItemRegistry&) = delete;

    std::unordered_map<std::string, ItemDefinition> m_items;
    std::vector<std::string> m_projectIds;                          // ids the project layer owns
    std::unordered_map<std::string, ItemDefinition> m_shadowed;     // engine items a project overrode
};

} // namespace Core
} // namespace Phyxel
