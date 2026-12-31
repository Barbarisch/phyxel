#pragma once

#include <string>
#include <vector>
#include <optional>
#include <algorithm>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

// ============================================================================
// ItemStack — a stack of items in a single inventory slot
// ============================================================================
struct ItemStack {
    std::string itemId;         // Item identifier (material name or item definition ID)
    int count = 1;              // Quantity in the stack
    int maxStack = 64;          // Maximum stack size
    int durability = -1;        // Current durability (-1 = not applicable / indestructible)
    std::string instanceUuid;   // Stable per-instance id for UNIQUE items (empty for fungible stacks)
    /// Upgrade items socketed into this weapon, one per socket of its "weapon" block ("" = empty socket).
    /// docs/WeaponProperties.md W5.
    std::vector<std::string> sockets;

    /// Backward-compat alias: treat itemId as material name.
    const std::string& material() const { return itemId; }

    /// A distinguishable individual (non-stackable or durability-bearing) that should carry a stable
    /// instance uuid — as opposed to a fungible commodity that merges by itemId. Drives when a uuid is
    /// minted (give/spawn/pickup) and, via canMerge, guarantees such a stack keeps its own slot.
    bool isUnique() const { return maxStack <= 1 || durability >= 0; }

    bool canMerge(const ItemStack& other) const {
        // A stack carrying an instance uuid NEVER merges — merging would silently collapse identity.
        return itemId == other.itemId && count < maxStack && durability < 0 && other.durability < 0
            && instanceUuid.empty() && other.instanceUuid.empty() && sockets.empty() && other.sockets.empty();
    }

    int spaceLeft() const { return maxStack - count; }

    nlohmann::json toJson() const {
        nlohmann::json j = {{"material", itemId}, {"count", count}, {"max_stack", maxStack}};
        if (durability >= 0) j["durability"] = durability;
        if (!instanceUuid.empty()) j["uuid"] = instanceUuid;
        if (!sockets.empty()) j["sockets"] = sockets;
        return j;
    }
};

// ============================================================================
// Inventory — slot-based container with hotbar selection
// ============================================================================
class Inventory {
public:
    static constexpr int DEFAULT_SIZE = 36;     // 4 rows of 9
    static constexpr int HOTBAR_SIZE = 9;       // First 9 slots = hotbar

    explicit Inventory(int size = DEFAULT_SIZE);

    // --- Slot access ---

    /// Get the item in a slot (nullopt if empty).
    std::optional<ItemStack> getSlot(int index) const;

    /// Set a slot directly (use nullopt to clear).
    bool setSlot(int index, const std::optional<ItemStack>& item);

    /// Clear a slot.
    void clearSlot(int index);

    /// Get total slot count.
    int size() const { return static_cast<int>(m_slots.size()); }

    // --- Item operations ---

    /// Add items to inventory. Returns the number of items that couldn't fit.
    int addItem(const std::string& material, int count = 1);
    /// Stack size for an item id: its definition's maxStack when stackable, else 1
    /// (unknown ids are one per slot). Coins never enter an inventory (CurrencySystem).
    static int stackSizeFor(const std::string& itemId);

    /// Add a specific stack (carrying durability / instance uuid). If the stack is unique
    /// (isUnique) and lacks an instance uuid, one is minted. Unique stacks take their own empty
    /// slot and never merge. Returns true if placed, false if the inventory is full.
    bool addItemStack(const ItemStack& stack);

    /// Remove items from inventory. Returns the number actually removed.
    int removeItem(const std::string& material, int count = 1);

    /// Count total items of a material across all slots.
    int countItem(const std::string& material) const;

    /// Check if inventory has at least `count` of a material.
    bool hasItem(const std::string& material, int count = 1) const;

    /// Clear all slots.
    void clear();

    // --- Weapon upgrade sockets (docs/WeaponProperties.md W5) ---

    /// Put `upgradeItemId` into socket `socket` of the weapon in `slot` ("" = take it out). Socketing takes one upgrade
    /// from this inventory (unless creative) and returns any upgrade it replaces; unsocketing returns it. Refused, with
    /// the reason in "error", when the slot holds no weapon with that socket, the upgrade does not fit the socket's
    /// type, the inventory has none of it, or a returned upgrade has no room. The weapon is split off its stack first.
    nlohmann::json setSocket(int slot, int socket, const std::string& upgradeItemId);
    /// The upgrades in this inventory's copy of `itemId`: the selected slot's stack when it holds that item, else the
    /// first stack of it that has any socketed. Empty when none.
    std::vector<std::string> socketsOf(const std::string& itemId) const;

    // --- Hotbar ---

    /// Get the currently selected hotbar slot index (0-8).
    int getSelectedSlot() const { return m_selectedSlot; }

    /// Set the selected hotbar slot (0 to HOTBAR_SIZE-1).
    bool setSelectedSlot(int slot);

    /// Get the material in the currently selected hotbar slot (empty if slot is empty).
    std::string getSelectedMaterial() const;

    /// Consume one item from the selected hotbar slot. Returns true if an item was consumed.
    bool consumeSelected();

    // --- Creative mode ---

    /// Creative mode is OPT-IN (off by default): items are never consumed, so using or
    /// throwing an item hands out a copy. Finite items are the engine default.
    bool isCreativeMode() const { return m_creative; }
    void setCreativeMode(bool creative) { m_creative = creative; }

    /// game.json root `"holdAcquiredItems": false` (feedback EndarSpire2 2026-12-31): the selected hotbar slot is
    /// what the player holds, so an item that lands in an EMPTY selected slot is held at once. When false, new
    /// items go to another empty slot while one exists (the selected slot stays empty, nothing is held). One
    /// player inventory per process, so this is process-wide; default true (the old behaviour).
    static void setHoldAcquiredItems(bool hold);
    static bool holdAcquiredItems();

    // --- Serialization ---
    nlohmann::json toJson() const;
    void fromJson(const nlohmann::json& j);

private:
    /// The empty slot a new stack goes to (-1 when full), honouring holdAcquiredItems().
    int freeSlotForNewStack() const;
    std::vector<std::optional<ItemStack>> m_slots;
    int m_selectedSlot = 0;
    bool m_creative = false;  // Items are finite by default; creative (infinite supply) is opt-in
};

} // namespace Core
} // namespace Phyxel
