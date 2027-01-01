#pragma once

#include <string>
#include <unordered_map>
#include <functional>
#include <optional>
#include <vector>
#include <utility>

namespace Phyxel {
namespace UI {

/// One row of list data for a Repeater. Fields are looked up by an item's
/// "item.<field>" bind / visibleWhen keys (floats for progressbars/visibility,
/// texts for labels; a float falls back to text).
struct HudRecord {
    std::unordered_map<std::string, float>       floats;
    std::unordered_map<std::string, std::string> texts;
};

/**
 * @brief Typed data-binding registry for HUD widgets.
 *
 * Hosts (editor Application, standalone GameShell) register named providers that
 * read live game state; widgets reference a provider via their `bind` key. Each
 * frame, before render, applyBindings() walks the widget tree and pulls the
 * current provider values into the widgets. Widgets do NOT store gameplay state
 * — the provider remains the single source of truth (a HUD widget merely mirrors
 * the latest value for drawing).
 *
 * v1 providers (see docs/HudSystem.md §6): player.health, ... — extend by
 * registering more providers. This generalizes GameMenuRenderer's `{{token}}`
 * resolver into typed (float / text) bindings usable by bars and labels.
 */
class HudDataContext {
public:
    using FloatProvider = std::function<float()>;
    using TextProvider  = std::function<std::string()>;
    using ListProvider  = std::function<std::vector<HudRecord>()>;
    /// A click on a data-driven button (JSON "actionBind": "<key>") calls the handler
    /// with the row's record (CombatUiBg3 increment 4: the action bar's rows carry
    /// texts["action"] = "attack" | "spell:<id>" | "end_turn" | "use:<item>").
    using ActionHandler = std::function<void(const HudRecord&)>;

    /// Window / overlay state keys the shipped HUD's window-priority gates read ("inventory.open && !journal.visible
    /// && !player.dead"). A host that has no journal (or no death screen, no loot...) never registers the key, and
    /// visibleWhen fails closed on a missing provider - so every gate naming it would hide. These start as "off";
    /// a host's setFloat replaces the default whatever the order. Positive gates on them stay hidden, exactly as a
    /// missing provider would. (2026-12-26.)
    static const std::vector<std::string>& windowStateKeys() {
        static const std::vector<std::string> k = {"player.dead", "journal.visible", "dialogue.active",
                                                   "dialogue.aiActive", "inventory.open", "loot.open",
                                                   "actionbar.visible", "combat.turnOrderActive", "subtitle.active"};
        return k;
    }
    HudDataContext() { registerWindowStateDefaults(); }
    void registerWindowStateDefaults() {
        for (const auto& k : windowStateKeys())
            if (!floatProviders_.count(k)) floatProviders_[k] = [] { return 0.0f; };
    }

    void setFloat(const std::string& key, FloatProvider p) { floatProviders_[key] = std::move(p); }
    void setText (const std::string& key, TextProvider  p) { textProviders_[key]  = std::move(p); }
    void setList (const std::string& key, ListProvider  p) { listProviders_[key]  = std::move(p); }
    void setAction(const std::string& key, ActionHandler h) { actionHandlers_[key] = std::move(h); }
    /// Keys under a prefix answered by one resolver ("story." -> any story variable), used when no exact provider
    /// exists. The resolver gets the key WITHOUT the prefix. (EndarSpire2 2027-01-01: menus bind story variables.)
    using PrefixFloat = std::function<std::optional<float>(const std::string&)>;
    using PrefixText  = std::function<std::optional<std::string>(const std::string&)>;
    void setPrefix(const std::string& prefix, PrefixFloat f, PrefixText t) {
        prefixFloat_[prefix] = std::move(f);
        prefixText_[prefix] = std::move(t);
    }
    std::optional<ActionHandler> resolveAction(const std::string& key) const {
        auto it = actionHandlers_.find(key);
        if (it == actionHandlers_.end() || !it->second) return std::nullopt;
        return it->second;
    }

    void clear() {
        floatProviders_.clear(); textProviders_.clear(); listProviders_.clear();
        prefixFloat_.clear(); prefixText_.clear();
        registerWindowStateDefaults();
    }

    std::optional<float> resolveFloat(const std::string& key) const {
        auto it = floatProviders_.find(key);
        if (it != floatProviders_.end() && it->second) return it->second();
        for (const auto& [prefix, f] : prefixFloat_)
            if (f && key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0)
                return f(key.substr(prefix.size()));
        return std::nullopt;
    }
    std::optional<std::string> resolveText(const std::string& key) const {
        auto it = textProviders_.find(key);
        if (it != textProviders_.end() && it->second) return it->second();
        for (const auto& [prefix, t] : prefixText_)
            if (t && key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0)
                return t(key.substr(prefix.size()));
        return std::nullopt;
    }
    std::optional<std::vector<HudRecord>> resolveList(const std::string& key) const {
        auto it = listProviders_.find(key);
        if (it == listProviders_.end() || !it->second) return std::nullopt;
        return it->second();
    }

    // The widget-tree application (scalars, visibleWhen, repeaters) lives in
    // MenuDefinition (UI::applyHudBindings) where JSON item-template building is
    // available — keeps this header light (it's pulled in widely via RenderCoordinator).

private:
    std::unordered_map<std::string, FloatProvider> floatProviders_;
    std::unordered_map<std::string, TextProvider>  textProviders_;
    std::unordered_map<std::string, ListProvider>  listProviders_;
    std::unordered_map<std::string, ActionHandler> actionHandlers_;
    std::unordered_map<std::string, PrefixFloat>   prefixFloat_;
    std::unordered_map<std::string, PrefixText>    prefixText_;
};

} // namespace UI
} // namespace Phyxel
