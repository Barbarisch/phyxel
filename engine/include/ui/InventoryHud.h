#pragma once

#include <functional>
#include <string>

namespace Phyxel {
namespace Core { class Inventory; }
namespace UI {

class HudDataContext;

/// The player inventory screen on the UISystem (no ImGui): registers the providers and actions the
/// "hud_inventory" module in resources/ui/default_hud.json binds to. One helper for packaged games and
/// the example game, so both show the same screen.
///   inventory.open (float)      1 while isOpen() says the screen is up
///   inventory.row0..row3 (list) nine slot records per row (row0 = hotbar): label, tooltip, slot
///   inventory.title (text)      "Inventory  (n/36)"
///   inventory.select (action)   select the clicked slot when it is a hotbar slot
///   inventory.buttons (list)    the Close row
///   inventory.close (action)    calls onClose
/// The inventory pointer must outlive the context's providers.
void registerInventoryHud(HudDataContext& hud, Core::Inventory* inventory,
                          std::function<bool()> isOpen, std::function<void()> onClose);

/// Short slot caption, at most 7 characters (a slot's width at its caption scale): the item's display name cut to fit,
/// " xN" for a stack, "[...]" round the selected hotbar slot. The full name is the slot's tooltip.
std::string inventorySlotCaption(const std::string& name, int count, bool selected = false);

}  // namespace UI
}  // namespace Phyxel
