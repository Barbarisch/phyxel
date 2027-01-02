#pragma once

#include <functional>
#include <string>

namespace Phyxel {
namespace Core { struct GameSettings; }
namespace Input { class InputManager; }
namespace UI {

class HudDataContext;
class UISystem;

/// Key rebinding for a project's own key-map screen, shared by the editor and packaged games
/// (EndarSpire2 2027-01-02: a rebind button was disabled in the editor, and the packaged host only refreshed its own
/// settings screen's "kb_<Action>" buttons).
struct KeybindingHost {
    std::function<Core::GameSettings*()> settings;
    std::function<Input::InputManager*()> input;
    std::function<UISystem*()> ui;
    std::function<void()> save;                                              ///< write settings.json
    std::function<void(const std::string& event, const std::string& action)> notify;   ///< keybinding_* events
};

/// Publishes
///   texts  keybinding.<Action> (the bound key, e.g. "W" or "Ctrl+S"; "< press a key >" while capturing it;
///          "(unbound)"), keybinding.capturing (the action being captured or "")
///   floats keybinding.pending (1 while there are changes Accept / Cancel have not settled)
///   actions (actionBind) keybindings.rebind (record payload/action = the action name),
///          keybindings.reset_defaults, keybindings.accept, keybindings.cancel
/// Changes are live and saved at once. The first change after an Accept/Cancel remembers the bindings;
/// Cancel restores (and saves) them, Accept forgets them.
void registerKeybindingHud(HudDataContext& hud, KeybindingHost host);

/// Start one-shot capture for `action` (what a {"type":"rebind","binding":...} button and keybindings.rebind run).
void beginRebind(const std::string& action);

}  // namespace UI
}  // namespace Phyxel
