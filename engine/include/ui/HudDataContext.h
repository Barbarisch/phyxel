#pragma once

#include <chrono>
#include <set>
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
        if (it != actionHandlers_.end() && it->second) return it->second;
        // Authored panels (EndarSpire2 2027-01-01: a project's full-screen map had no open/close route):
        // "panel.open:<name>" / "panel.close:<name>" / "panel.toggle:<name>" from any button's actionBind.
        for (const char* op : {"panel.open:", "panel.close:", "panel.toggle:"}) {
            const std::string p = op;
            if (key.size() > p.size() && key.compare(0, p.size(), p) == 0) {
                const std::string name = key.substr(p.size());
                const char mode = p[6];   // 'o'pen / 'c'lose / 't'oggle
                auto* self = const_cast<HudDataContext*>(this);
                return ActionHandler([self, name, mode](const HudRecord&) {
                    self->setPanelOpen(name, mode == 'o' ? true : mode == 'c' ? false : !self->panelOpen(name));
                });
            }
        }
        return std::nullopt;
    }

    // ---- Authored panels: a HUD module gated "visibleWhen": "panel.<name>" is shown while the panel is open. ----
    bool panelOpen(const std::string& name) const { return openPanels_.count(name) != 0; }
    bool anyPanelOpen() const { return !openPanels_.empty(); }
    const std::set<std::string>& openPanels() const { return openPanels_; }
    /// Returns true when the state changed; a change calls onPanelChanged (hosts free the cursor, emit events).
    bool setPanelOpen(const std::string& name, bool open) {
        if (name.empty() || panelOpen(name) == open) return false;
        if (open) openPanels_.insert(name); else openPanels_.erase(name);
        if (onPanelChanged) onPanelChanged(name, open);
        return true;
    }
    void closeAllPanels() {
        const auto open = openPanels_;
        for (const auto& n : open) setPanelOpen(n, false);
    }
    std::function<void(const std::string&, bool)> onPanelChanged;
    /// Keys bound to HUD actions (game.json "hudKeys": {"M": "panel.toggle:map"}): glfw key -> action key.
    void setHudKeys(std::vector<std::pair<int, std::string>> keys) {
        hudKeys_ = std::move(keys);
        hudKeysDown_.assign(hudKeys_.size(), false);
    }
    const std::vector<std::pair<int, std::string>>& hudKeys() const { return hudKeys_; }
    /// Fire each bound action on its key's press edge. `held(key)` is the host's key query; `blocked` (a dialogue
    /// owns the keyboard, say) still tracks the edge but fires nothing. Returns how many actions fired.
    int pollHudKeys(const std::function<bool(int)>& held, bool blocked = false) {
        int fired = 0;
        for (size_t i = 0; i < hudKeys_.size(); ++i) {
            const bool down = held(hudKeys_[i].first);
            if (down && !hudKeysDown_[i] && !blocked)
                if (auto h = resolveAction(hudKeys_[i].second)) { (*h)(HudRecord{}); ++fired; }
            hudKeysDown_[i] = down;
        }
        return fired;
    }

    void clear() {
        floatProviders_.clear(); textProviders_.clear(); listProviders_.clear();
        prefixFloat_.clear(); prefixText_.clear();
        openPanels_.clear();
        registerWindowStateDefaults();
    }

    /// Provider cost readback (off by default): while on, every resolve* times its provider per key; the host calls
    /// beginProfileFrame() once per frame, and lastFrameCost() is the previous frame's {ms, calls} per key. Found
    /// EndarSpire2's 167 ms/frame of HUD bindings (2027-01-02). GET /api/debug/hud_cost.
    void setProfiling(bool on) const { profiling_ = on; costNow_.clear(); costLast_.clear(); }
    bool profiling() const { return profiling_; }
    /// True while the widget being bound is actually drawn (its screen and every parent panel visible). Costly
    /// providers (the CPU-rasterised character preview) skip their redraw when false and keep their last image.
    /// Set by UI::applyHudBindings; true outside a binding walk. EndarSpire2 2027-01-02: 19 previews on hidden
    /// menu screens redrew every frame, ~117 ms of a 167 ms frame in the quarters.
    void setBindingShown(bool shown) const { bindingShown_ = shown; }
    bool bindingShown() const { return bindingShown_; }
    void beginProfileFrame() const { if (profiling_) { costLast_.swap(costNow_); costNow_.clear(); } }
    const std::unordered_map<std::string, std::pair<double, int>>& lastFrameCost() const { return costLast_; }

    std::optional<float> resolveFloat(const std::string& key) const {
        if (profiling_) return timed(key, [&] { return resolveFloatImpl(key); });
        return resolveFloatImpl(key);
    }
    std::optional<std::string> resolveText(const std::string& key) const {
        if (profiling_) return timed(key, [&] { return resolveTextImpl(key); });
        return resolveTextImpl(key);
    }
    std::optional<std::vector<HudRecord>> resolveList(const std::string& key) const {
        if (profiling_) return timed(key, [&] { return resolveListImpl(key); });
        return resolveListImpl(key);
    }

private:
    template <class F> auto timed(const std::string& key, F&& f) const {
        const auto t0 = std::chrono::steady_clock::now();
        auto r = f();
        auto& c = costNow_[key];
        c.first += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ++c.second;
        return r;
    }
    std::optional<float> resolveFloatImpl(const std::string& key) const {
        auto it = floatProviders_.find(key);
        if (it != floatProviders_.end() && it->second) return it->second();
        if (key.size() > 6 && key.compare(0, 6, "panel.") == 0) return panelOpen(key.substr(6)) ? 1.0f : 0.0f;
        for (const auto& [prefix, f] : prefixFloat_)
            if (f && key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0)
                return f(key.substr(prefix.size()));
        return std::nullopt;
    }
    std::optional<std::string> resolveTextImpl(const std::string& key) const {
        auto it = textProviders_.find(key);
        if (it != textProviders_.end() && it->second) return it->second();
        for (const auto& [prefix, t] : prefixText_)
            if (t && key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0)
                return t(key.substr(prefix.size()));
        return std::nullopt;
    }
    std::optional<std::vector<HudRecord>> resolveListImpl(const std::string& key) const {
        auto it = listProviders_.find(key);
        if (it == listProviders_.end() || !it->second) return std::nullopt;
        return it->second();
    }
public:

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
    std::set<std::string> openPanels_;
    std::vector<std::pair<int, std::string>> hudKeys_;
    std::vector<bool> hudKeysDown_;
    mutable bool profiling_ = false;
    mutable bool bindingShown_ = true;
    mutable std::unordered_map<std::string, std::pair<double, int>> costNow_, costLast_;
};

} // namespace UI
} // namespace Phyxel
