#include "ui/LootContainerHud.h"

#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "core/LootContainerManager.h"
#include "ui/HudDataContext.h"

#include <string>
#include <vector>

namespace Phyxel {
namespace UI {

void registerLootContainerHud(HudDataContext& hud, Core::LootContainerManager* containers,
                              Core::Inventory* playerInventory) {
    hud.setFloat("loot.open", [containers] {
        return (containers && containers->activeContainer()) ? 1.0f : 0.0f;
    });
    hud.setText("loot.name", [containers] {
        const auto* st = containers ? containers->activeContainer() : nullptr;
        return st ? st->definition.displayName : std::string();
    });
    hud.setList("loot.items", [containers] {
        std::vector<HudRecord> rows;
        const auto* st = containers ? containers->activeContainer() : nullptr;
        if (!st) return rows;
        for (int i = 0; i < st->inventory.size(); ++i) {
            const auto slot = st->inventory.getSlot(i);
            if (!slot || slot->itemId.empty() || slot->count <= 0) continue;
            const auto* def = Core::ItemRegistry::instance().getItem(slot->itemId);
            const std::string name = (def && !def->name.empty()) ? def->name : slot->itemId;
            HudRecord r;
            r.texts["label"] = slot->count > 1 ? name + "  x" + std::to_string(slot->count) : name;
            r.texts["slot"] = std::to_string(i);
            r.texts["tooltip"] = (def && !def->description.empty()) ? name + "\n" + def->description
                                                                     : name + "\nClick to take";
            rows.push_back(std::move(r));
        }
        if (rows.empty()) {
            HudRecord r;
            r.texts["label"] = "(empty)";
            r.floats["enabled"] = 0.0f;
            rows.push_back(std::move(r));
        }
        return rows;
    });
    hud.setList("loot.buttons", [containers] {
        std::vector<HudRecord> rows;
        const auto* st = containers ? containers->activeContainer() : nullptr;
        HudRecord take;
        take.texts["label"] = "Take all";
        take.texts["action"] = "take_all";
        take.floats["enabled"] = (st && !st->empty()) ? 1.0f : 0.0f;
        rows.push_back(std::move(take));
        HudRecord close;
        close.texts["label"] = "Close";
        close.texts["action"] = "close";
        rows.push_back(std::move(close));
        return rows;
    });
    hud.setAction("loot.take", [containers, playerInventory](const HudRecord& r) {
        if (!containers || !playerInventory) return;
        auto it = r.texts.find("slot");
        if (it == r.texts.end() || it->second.empty()) return;
        const int slot = std::stoi(it->second);
        const std::string id = containers->activeContainerId();
        const auto* st = containers->get(id);
        if (!st) return;
        const auto stack = st->inventory.getSlot(slot);
        if (stack) containers->transferToPlayer(id, slot, stack->count, *playerInventory);
    });
    hud.setAction("loot.button", [containers, playerInventory](const HudRecord& r) {
        if (!containers) return;
        auto it = r.texts.find("action");
        const std::string action = it == r.texts.end() ? std::string() : it->second;
        if (action == "take_all" && playerInventory)
            containers->transferAllToPlayer(containers->activeContainerId(), *playerInventory);
        else if (action == "close")
            containers->closeActive();
    });
}

}  // namespace UI
}  // namespace Phyxel
