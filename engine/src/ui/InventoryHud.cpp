#include "ui/InventoryHud.h"

#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "ui/HudDataContext.h"
#include "ui/BitmapFont.h"
#include "core/Localization.h"

#include <string>
#include <vector>

namespace Phyxel {
namespace UI {

namespace {
constexpr int kCols = 9;
constexpr int kRows = 4;
// A slot button is 77 px wide with 8 px padding and draws its caption at scale 1.2 (default_hud.json "scale"): about
// 8.7 px a character, so 7 characters fit. The HudLayoutMatrix gate measures the longest caption this can produce.
constexpr std::size_t kCaptionChars = 7;
}  // namespace

std::string inventorySlotCaption(const std::string& name, int count, bool selected) {
    const std::string suffix = count > 1 ? " x" + std::to_string(count) : "";
    const std::size_t frame = selected ? 2 : 0;
    const std::size_t used = suffix.size() + frame;
    const std::size_t room = kCaptionChars > used ? kCaptionChars - used : 0;
    // Abbreviate the TRANSLATED name ("@item.x" resolves first), counting codepoints, so a cut never splits a
    // UTF-8 character (docs/Localization.md).
    const std::string full = Core::loc(name);
    auto prefix = [&full](std::size_t cps) {
        std::size_t i = 0, k = 0;
        while (i < full.size() && k < cps) { BitmapFont::nextCodepoint(full, i); ++k; }
        return full.substr(0, i);
    };
    auto cps = [](const std::string& s) {
        std::size_t k = 0;
        for (std::size_t i = 0; i < s.size(); ++k) BitmapFont::nextCodepoint(s, i);
        return k;
    };
    std::string n = full;
    if (cps(full) > room) {
        // Multi-word names keep the first word and add the INITIALS of the rest, so "Stone" and "Stone bricks"
        // never shorten to the same caption and "Power Cell" never ends in a stray space ("Power C", "StB").
        std::string first, initials;
        const std::size_t sp = full.find(' ');
        if (sp != std::string::npos) {
            first = full.substr(0, sp);
            std::size_t i = sp;
            while (i < full.size()) {
                while (i < full.size() && full[i] == ' ') ++i;
                if (i >= full.size()) break;
                const std::size_t b = i;
                BitmapFont::nextCodepoint(full, i);
                std::string ch = full.substr(b, i - b);
                if (ch.size() == 1 && ch[0] >= 'a' && ch[0] <= 'z') ch[0] = static_cast<char>(ch[0] - 'a' + 'A');
                initials += ch;
                while (i < full.size() && full[i] != ' ') ++i;
            }
        }
        const std::size_t ni = cps(initials);
        auto firstPrefix = [&first](std::size_t k) {
            std::size_t i = 0, c = 0;
            while (i < first.size() && c < k) { BitmapFont::nextCodepoint(first, i); ++c; }
            return first.substr(0, i);
        };
        if (!first.empty() && cps(first) + 1 + ni <= room) n = first + " " + initials;
        else if (!first.empty() && ni >= 1 && room > ni) n = firstPrefix(room - ni) + initials;
        else n = room >= 2 ? prefix(room - 1) + "." : prefix(room);
    }
    const std::string c = n + suffix;
    return selected ? "[" + c + "]" : c;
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
                    r.texts["label"] = inventorySlotCaption(name, s->count, selected);
                    std::string tip = s->count > 1 ? name + "  x" + std::to_string(s->count) : name;
                    if (def && !def->description.empty()) tip += "\n" + def->description;
                    if (hotbar) tip += "\nHotbar slot " + std::to_string(idx + 1);
                    r.texts["tooltip"] = tip;
                } else {
                    r.texts["label"] = hotbar ? (selected ? "[" + std::to_string(idx + 1) + "]" : std::to_string(idx + 1)) : "";
                    r.texts["tooltip"] = hotbar ? "Empty hotbar slot " + std::to_string(idx + 1) : "Empty";
                }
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
