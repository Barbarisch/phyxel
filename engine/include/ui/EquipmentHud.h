#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core { class EquipmentScreen; class Inventory; }
namespace UI {

class HudDataContext;

/// The equipment screen on the UISystem (no ImGui; feedback EndarSpire2 2026-12-30). Publishes a
/// Core::EquipmentScreen to the "hud_equipment" module in resources/ui/default_hud.json; a project replaces that
/// module (same id, in its own HUD) to lay the screen out its own way, binding the same keys:
///   equipment.open (float)            1 while the screen is open
///   equipment.title / .character / .portrait (text)   title, character name, portrait image path
///   equipment.active / .active_label (text)            the slot being chosen ("head"...), its label
///   equipment.slot.<slot> (text)      item name in a slot ("" = empty); <slot> = head, chest, legs, feet,
///   equipment.slot.<slot>.id (text)   main_hand, off_hand
///   equipment.slots (list)            one row per shown slot: slot, label ("Head: Iron helm"), name, item, active
///   equipment.candidates (list)       inventory items that fit the active slot: index, item, label
///   equipment.stats (list)            label, value (from the host's stats callback)
///   equipment.stat.<key> (text)       one stat by key
///   equipment.buttons (list)          Unequip + Close rows
/// Actions: equipment.pick_slot (row "slot"), equipment.equip (row "index"), equipment.unequip (row "slot", else the
/// active slot), equipment.close. Each result goes to `emit` as item_equipped / item_unequipped / equipment_closed /
/// equipment_action_failed {reason}.
struct EquipmentHudHost {
    Core::EquipmentScreen* screen = nullptr;
    Core::Inventory* inventory = nullptr;
    /// Character stats shown on the screen: {key, label, value} rows. Optional.
    std::function<std::vector<std::vector<std::string>>()> stats;
    std::function<void(const std::string& event, const nlohmann::json& data)> emit;
    /// Called after the screen closes (the host may restore input / the cursor).
    std::function<void()> onClosed;
    /// The player's "hideUnusableEquipment" option: leave items whose usableWhen is false out of the candidate list.
    std::function<bool()> hideUnusable;
};

void registerEquipmentHud(HudDataContext& hud, EquipmentHudHost host);

}  // namespace UI
}  // namespace Phyxel
