#include "ui/InventoryHud.h"

#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "ui/HudDataContext.h"

#include <string>
#include <vector>

namespace Phyxel {
namespace UI {

namespace {
constexpr int kCols = 9;
constexpr int kRows = 4;
constexpr std::size_t kMaxCaptionName = 9;
}  // namespace

std::string inventorySlotCaption(const std::string& name, int count) {
    std::string n = name.size() > kMaxCaptionName ? name.substr(0, kMaxCaptionName - 1) + "." : name;
    return count > 1 ? n + " x" + std::to_string(count) : n;
}

void registerInventoryHud(HudDataContext& hud, Core::Inventory* inventory,
                          std::function<bool()> isOpen, std::function<void()> onClose) {
    hud.setFloat("inventory.open", [isOpen] { return (isOpen && isOpen()) ? 1.0f : 0.0f; });
    hud.setText("inventory.title", [inventory] {
        if (!inventory) return std::string("Inventory");
        int used = 0;
        for (int i = 0; i < inventory->size(); ++i) {
            const auto s = inventory->getSlot(i);
            if (s && !s->itemId.empty() && s->count > 0) ++used;
        }
        return "Inventory  (" + std::to_string(used) + "/" + std::to_string(inventory->size()) + ")";
    });
    for (int row = 0; row < kRows; ++row) {
        hud.setList("inventory.row" + std::to_string(row), [inventory, row] {
            std::vector<HudRecord> rows;
            for (int col = 0; col < kCols; ++col) {
                const int idx = row * kCols + col;
                HudRecord r;
                r.texts["slot"] = std::to_string(idx);
                const bool hotbar = idx < Core::Inventory::HOTBAR_SIZE;
                const bool selected = inventory && hotbar && inventory->getSelectedSlot() == idx;
                const auto s = (inventory && idx < inventory->size()) ? inventory->getSlot(idx)
                                                                      : std::optional<Core::ItemStack>{};
                if (s && !s->itemId.empty() && s->count > 0) {
                    const auto* def = Core::ItemRegistry::instance().getItem(s->itemId);
                    const std::string name = (def && !def->name.empty()) ? def->name : s->itemId;
                    r.texts["label"] = inventorySlotCaption(name, s->count);
                    std::string tip = s->count > 1 ? name + "  x" + std::to_string(s->count) : name;
                    if (def && !def->description.empty()) tip += "\n" + def->description;
                    if (hotbar) tip += "\nHotbar slot " + std::to_string(idx + 1);
                    r.texts["tooltip"] = tip;
                } else {
                    r.texts["label"] = hotbar ? std::to_string(idx + 1) : "";
                    r.texts["tooltip"] = hotbar ? "Empty hotbar slot " + std::to_string(idx + 1) : "Empty";
                }
                if (selected) r.texts["label"] = "[" + r.texts["label"] + "]";
                r.floats["enabled"] = hotbar ? 1.0f : 0.0f;  // only hotbar slots do anything on click
                rows.push_back(std::move(r));
            }
            return rows;
        });
    }
    hud.setAction("inventory.select", [inventory](const HudRecord& r) {
        if (!inventory) return;
        auto it = r.texts.find("slot");
        if (it == r.texts.end() || it->second.empty()) return;
        const int slot = std::stoi(it->second);
        if (slot < Core::Inventory::HOTBAR_SIZE) inventory->setSelectedSlot(slot);
    });
    hud.setList("inventory.buttons", [] {
        HudRecord close;
        close.texts["label"] = "Close [Tab]";
        return std::vector<HudRecord>{close};
    });
    hud.setAction("inventory.close", [onClose](const HudRecord&) { if (onClose) onClose(); });
}

}  // namespace UI
}  // namespace Phyxel
