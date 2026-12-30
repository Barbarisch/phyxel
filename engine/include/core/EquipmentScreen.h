#pragma once
// EquipmentScreen - the data behind a game's equipment screen (feedback EndarSpire2 2026-12-30): which character is
// being equipped, what is in each of its slots, which inventory items fit the slot being chosen, and the equip /
// unequip moves between the inventory and the slots. No drawing: UI::registerEquipmentHud publishes it to a HUD
// module ("hud_equipment" by default; a project replaces that module with its own layout).
//
// A target is a character with an EquipmentSlots (an NPC's six slots, or the player's armour slots). A host may own a
// slot itself instead (the player's main hand is the selected hotbar item, the off hand the host's off-hand item):
// those go through Target::handGet / handSet, and the item stays in the inventory.

#include "core/ItemDefinition.h"

#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace Phyxel {
namespace Core {

class EquipmentSlots;
class Inventory;

/// "head" / "chest" / "legs" / "feet" / "main_hand" / "off_hand" (EquipSlot::None -> "").
std::string equipSlotKey(EquipSlot slot);
/// The reverse; false for an unknown key.
bool equipSlotFromKey(const std::string& key, EquipSlot& out);
/// "Head", "Chest", "Legs", "Feet", "Main hand", "Off hand".
std::string equipSlotLabel(EquipSlot slot);

class EquipmentScreen {
public:
    struct Target {
        std::string id;                       ///< "player" or the NPC's entity id
        std::string name;                     ///< shown as the screen's character name
        EquipmentSlots* slots = nullptr;      ///< slots the screen moves items in and out of
        /// Slots the host owns (player hands). handGet returns the item id there ("" = empty); handSet equips it
        /// ("" = empty the slot), leaving the item in the inventory. Null = the slot lives in `slots`.
        std::function<std::string(EquipSlot)> handGet;
        std::function<bool(EquipSlot, const std::string& itemId, std::string* error)> handSet;
        std::vector<EquipSlot> hostSlots;     ///< which slots handGet/handSet own
    };

    /// Validates and opens: {"id"?, "character"? ("player" default), "title"?, "portrait"? (image path),
    /// "portraits"? {character id: image}, "slots"? [keys]}. The host resolves the character into `target`.
    static bool parse(const nlohmann::json& a, nlohmann::json* card, std::string* error);

    void open(const nlohmann::json& card, Target target);
    void close();
    bool isOpen() const { return open_; }
    const nlohmann::json& card() const { return card_; }
    const Target& target() const { return target_; }

    /// The slots shown, in order (the card's "slots", else all six).
    std::vector<EquipSlot> shownSlots() const;
    /// The slot whose candidates are listed (the first shown slot until pickSlot).
    EquipSlot activeSlot() const { return active_; }
    bool pickSlot(EquipSlot slot, std::string* error);

    /// Item id in a slot ("" = empty).
    std::string itemIn(EquipSlot slot) const;

    struct Candidate { int inventoryIndex; std::string itemId; std::string name; };
    /// Inventory items that fit `slot` (equipSlot == slot; the off hand also takes one-hand main-hand items).
    std::vector<Candidate> candidates(const Inventory& inv, EquipSlot slot) const;

    /// Equip the item at `inventoryIndex` into the active slot. A slot the screen owns takes ONE item out of the
    /// inventory and returns what it replaces (refused, nothing changed, when that does not fit back).
    /// `changed` receives {slot, item, previous} for the item_equipped event.
    bool equip(Inventory& inv, int inventoryIndex, nlohmann::json* changed, std::string* error);
    /// Empty a slot (back into the inventory, refused when it is full).
    bool unequip(Inventory& inv, EquipSlot slot, nlohmann::json* changed, std::string* error);

private:
    bool hostOwns(EquipSlot slot) const;
    bool open_ = false;
    nlohmann::json card_ = nlohmann::json::object();   // never null: HUD providers read it before the first open
    Target target_;
    EquipSlot active_ = EquipSlot::None;
};

}  // namespace Core
}  // namespace Phyxel
