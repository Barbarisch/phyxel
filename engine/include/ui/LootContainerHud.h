#pragma once

namespace Phyxel {
namespace Core { class LootContainerManager; class Inventory; }
namespace UI {

class HudDataContext;

/// The world-container screen on the UISystem (no ImGui): registers the providers and actions the
/// "hud_loot_container" module in resources/ui/default_hud.json binds to. One helper for the editor and the
/// standalone shell, so both show the same screen.
///   loot.open (float)        1 while a container is open
///   loot.name (text)         the open container's display name
///   loot.items (list)        one row per occupied slot: label "Name xN", slot, tooltip
///   loot.buttons (list)      Take all / Close rows (texts["action"])
///   loot.take (action)       take the clicked row's whole stack
///   loot.button (action)     take_all | close
/// The pointers must outlive the context's providers.
void registerLootContainerHud(HudDataContext& hud, Core::LootContainerManager* containers,
                              Core::Inventory* playerInventory);

}  // namespace UI
}  // namespace Phyxel
