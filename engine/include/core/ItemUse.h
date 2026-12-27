#pragma once
/// ItemUse - what USING an item does, shared by the editor and packaged games (feedback EndarSpire2 2026-12-27:
/// a potion said "Restores 20 HP" but nothing could use it).
///
/// items.json:  "use": {"heal": 20, "consume": 1, "cooldown": 1.0, "event": "drank_potion"}
///   heal      HP restored (0 = none)
///   consume   how many of the item one use removes (default 1; 0 = reusable)
///   cooldown  seconds before this item can be used again (default 0.5)
///   event     optional game-event name fired alongside item_used (triggers can react to it)
/// A use is REFUSED, with the reason, when the item has no "use" block, the user is dead, it heals and health is
/// already full (nothing would happen and the item would be wasted), its cooldown is running, or there are too few
/// to consume. Hosts fire "item_used" / "item_use_refused" with the result.
#include "core/HealthComponent.h"
#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include <nlohmann/json.hpp>
#include <map>
#include <string>
#include <vector>

namespace Phyxel::Core {

struct ItemUseDef {
    bool present = false;
    float heal = 0.0f;
    int consume = 1;
    float cooldown = 0.5f;
    std::string event;

    /// Parse. Unknown keys and bad values are reported in problems (validation, readback), never silently dropped.
    static ItemUseDef fromJson(const nlohmann::json& j, std::vector<std::string>* problems = nullptr) {
        ItemUseDef d;
        if (!j.is_object()) return d;
        d.present = true;
        auto bad = [&](const std::string& m) { if (problems) problems->push_back(m); };
        for (auto it = j.begin(); it != j.end(); ++it) {
            const std::string& k = it.key();
            if (k == "heal") {
                if (it->is_number() && it->get<float>() >= 0.0f) d.heal = it->get<float>();
                else bad("use.heal must be a number >= 0");
            } else if (k == "consume") {
                if (it->is_number_integer() && it->get<int>() >= 0) d.consume = it->get<int>();
                else bad("use.consume must be an integer >= 0");
            } else if (k == "cooldown") {
                if (it->is_number() && it->get<float>() >= 0.0f) d.cooldown = it->get<float>();
                else bad("use.cooldown must be a number >= 0");
            } else if (k == "event") {
                if (it->is_string()) d.event = it->get<std::string>();
                else bad("use.event must be a string");
            } else {
                bad("use." + k + " is not a supported key (heal, consume, cooldown, event)");
            }
        }
        return d;
    }
};

/// Per-user cooldown clock: item id -> the time its cooldown ends.
using ItemUseCooldowns = std::map<std::string, double>;

/// Use itemId (empty = the inventory's selected slot) from inv, applying it to health. now is seconds on any
/// monotonic clock. Returns {success:true, item, healed, consumed, remaining, health, max_health[, event]} or
/// {success:false, item, error}.
inline nlohmann::json useItem(Inventory& inv, HealthComponent& health, ItemUseCooldowns& cooldowns, double now,
                              std::string itemId = {}) {
    using json = nlohmann::json;
    if (itemId.empty()) itemId = inv.getSelectedMaterial();
    if (itemId.empty()) return {{"success", false}, {"error", "nothing selected to use"}};
    json out = {{"item", itemId}};
    auto refuse = [&](const std::string& why) {
        out["success"] = false;
        out["error"] = why;
        return out;
    };
    const ItemDefinition* def = ItemRegistry::instance().getItem(itemId);
    if (!def) return refuse("'" + itemId + "' is not a registered item");
    std::vector<std::string> problems;
    const ItemUseDef use = ItemUseDef::fromJson(def->use, &problems);
    if (!use.present) return refuse("'" + itemId + "' has no \"use\" block in items.json, so using it does nothing");
    if (!problems.empty()) out["problems"] = problems;
    if (!health.isAlive()) return refuse("the user is dead");
    if (use.consume > 0 && !inv.isCreativeMode() && inv.countItem(itemId) < use.consume)
        return refuse("needs " + std::to_string(use.consume) + " '" + itemId + "', has " +
                      std::to_string(inv.countItem(itemId)));
    if (auto it = cooldowns.find(itemId); it != cooldowns.end() && now < it->second) {
        out["cooldown_remaining"] = it->second - now;
        return refuse("cooldown");
    }
    if (use.heal > 0.0f && health.getHealth() >= health.getMaxHealth()) return refuse("health is already full");
    const float healed = use.heal > 0.0f ? health.heal(use.heal) : 0.0f;
    int consumed = 0;
    if (use.consume > 0 && !inv.isCreativeMode()) consumed = inv.removeItem(itemId, use.consume);
    cooldowns[itemId] = now + use.cooldown;
    out["success"] = true;
    out["healed"] = healed;
    out["consumed"] = consumed;
    out["remaining"] = inv.countItem(itemId);
    out["health"] = health.getHealth();
    out["max_health"] = health.getMaxHealth();
    if (!use.event.empty()) out["event"] = use.event;
    return out;
}

}  // namespace Phyxel::Core
