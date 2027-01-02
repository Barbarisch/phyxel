#include "ui/KeybindingHud.h"

#include "core/GameSettings.h"
#include "input/InputManager.h"
#include "ui/HudDataContext.h"
#include "ui/UISystem.h"

#include <memory>
#include <optional>
#include <vector>

namespace Phyxel {
namespace UI {

namespace {
struct State {
    KeybindingHost host;
    std::string capturing;                                   // action waiting for a key, or ""
    std::optional<std::vector<Core::Keybinding>> snapshot;   // bindings before the unsettled changes
};
std::shared_ptr<State> g_state;   // one host per process (the editor or the packaged game)

std::string labelFor(const Core::GameSettings& s, const std::string& action) {
    const auto* b = s.findBinding(action);
    if (!b || b->key == 0) return "(unbound)";
    std::string k = Core::keyToString(b->key);
    return b->modifiers ? Core::modifiersToString(b->modifiers) + "+" + k : k;
}

// Push every binding into the live action map (the same rule a load uses).
void applyAll(State& st, const Core::GameSettings& s) {
    auto* in = st.host.input ? st.host.input() : nullptr;
    if (!in) return;
    std::vector<std::pair<std::string, std::pair<int, int>>> list;
    for (const auto& kb : s.keybindings) list.push_back({kb.action, {kb.key, kb.modifiers}});
    in->applyKeybindings(list);
}

void remember(State& st, const Core::GameSettings& s) {
    if (!st.snapshot) st.snapshot = s.keybindings;
}

void notify(State& st, const char* ev, const std::string& action) {
    if (st.host.notify) st.host.notify(ev, action);
}

// The engine's own settings screen names its key buttons "kb_<Action>" and fills them once from a token; refresh
// those directly (a project's own buttons bind "keybinding.<Action>" instead).
void refreshRow(State& st, const std::string& action, const std::string& text) {
    UISystem* ui = st.host.ui ? st.host.ui() : nullptr;
    if (!ui) return;
    ui->forEachDrawnWidget([&](const std::string&, UIWidget& w) {
        if (w.id == "kb_" + action && w.type() == WidgetType::Button) static_cast<UIButton&>(w).text = text;
    });
}

std::string actionOf(const HudRecord& r) {
    for (const char* k : {"payload", "action", "binding"})
        if (auto it = r.texts.find(k); it != r.texts.end() && !it->second.empty()) return it->second;
    return {};
}
}  // namespace

void beginRebind(const std::string& action) {
    auto st = g_state;
    if (!st || action.empty()) return;
    UISystem* ui = st->host.ui ? st->host.ui() : nullptr;
    Core::GameSettings* s = st->host.settings ? st->host.settings() : nullptr;
    if (!ui || !s) return;
    st->capturing = action;
    refreshRow(*st, action, "< press a key >");
    notify(*st, "keybinding_capture_started", action);
    ui->beginKeyCapture(
        [st, action](int key, int mods) {
            st->capturing.clear();
            Core::GameSettings* s = st->host.settings ? st->host.settings() : nullptr;
            if (!s) return;
            remember(*st, *s);
            s->setBinding(action, key, mods);
            if (auto* in = st->host.input ? st->host.input() : nullptr) in->bindAction(action, key, mods);
            if (st->host.save) st->host.save();
            refreshRow(*st, action, labelFor(*s, action));
            notify(*st, "keybinding_changed", action);
        },
        [st, action]() {
            st->capturing.clear();
            if (Core::GameSettings* s = st->host.settings ? st->host.settings() : nullptr)
                refreshRow(*st, action, labelFor(*s, action));
            notify(*st, "keybinding_capture_cancelled", action);
        });
}

void registerKeybindingHud(HudDataContext& hud, KeybindingHost host) {
    auto st = std::make_shared<State>();
    st->host = std::move(host);
    g_state = st;

    hud.setPrefix("keybinding.",
        [st](const std::string& key) -> std::optional<float> {
            if (key == "pending") return st->snapshot ? 1.0f : 0.0f;
            Core::GameSettings* s = st->host.settings ? st->host.settings() : nullptr;
            if (!s) return std::nullopt;
            const auto* b = s->findBinding(key);
            return (b && b->key != 0) ? 1.0f : 0.0f;
        },
        [st](const std::string& key) -> std::optional<std::string> {
            if (key == "capturing") return st->capturing;
            if (!st->capturing.empty() && key == st->capturing) return std::string("< press a key >");
            Core::GameSettings* s = st->host.settings ? st->host.settings() : nullptr;
            if (!s) return std::nullopt;
            return labelFor(*s, key);
        });

    hud.setAction("keybindings.rebind", [](const HudRecord& r) { beginRebind(actionOf(r)); });
    hud.setAction("keybindings.reset_defaults", [st](const HudRecord&) {
        Core::GameSettings* s = st->host.settings ? st->host.settings() : nullptr;
        if (!s) return;
        remember(*st, *s);
        s->keybindings = Core::GameSettings::defaultKeybindings();
        applyAll(*st, *s);
        if (st->host.save) st->host.save();
        for (const auto& kb : s->keybindings) refreshRow(*st, kb.action, labelFor(*s, kb.action));
        notify(*st, "keybindings_reset", "");
    });
    hud.setAction("keybindings.accept", [st](const HudRecord&) {
        st->snapshot.reset();
        if (st->host.save) st->host.save();
        notify(*st, "keybindings_accepted", "");
    });
    hud.setAction("keybindings.cancel", [st](const HudRecord&) {
        Core::GameSettings* s = st->host.settings ? st->host.settings() : nullptr;
        if (s && st->snapshot) {
            s->keybindings = *st->snapshot;
            applyAll(*st, *s);
            if (st->host.save) st->host.save();
            for (const auto& kb : s->keybindings) refreshRow(*st, kb.action, labelFor(*s, kb.action));
        }
        st->snapshot.reset();
        notify(*st, "keybindings_cancelled", "");
    });
}

}  // namespace UI
}  // namespace Phyxel
