#pragma once

#include "ui/UIWidget.h"
#include <nlohmann/json.hpp>
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <unordered_map>
#include <optional>

namespace Phyxel {
namespace UI {

/**
 * @brief Builds UIPanel widget trees from JSON definitions.
 *
 * JSON format:
 * {
 *   "id": "settings_menu",
 *   "title": "Settings",
 *   "anchor": "Center",
 *   "size": [400, 500],
 *   "offset": [0, 0],
 *   "children": [
 *     { "type": "label", "id": "title", "text": "Graphics", "isTitle": true },
 *     { "type": "slider", "id": "fov", "label": "FOV ", "value": 70, "min": 30, "max": 120, "size": [380, 32] },
 *     { "type": "checkbox", "id": "fullscreen", "label": "Fullscreen", "checked": false, "size": [380, 32] },
 *     { "type": "dropdown", "id": "quality", "label": "Quality ", "options": ["Low","Medium","High"], "selected": 1, "size": [380, 40] },
 *     { "type": "button", "id": "back", "text": "Back", "size": [380, 40] }
 *   ]
 * }
 */
class MenuDefinition {
public:
    /// Callback registry: maps widget IDs to actions.
    /// Set callbacks before or after building — they're wired during build
    /// or can be wired after via the panel's findChild().
    using CallbackMap = std::unordered_map<std::string, std::function<void()>>;
    using SliderCallbackMap = std::unordered_map<std::string, std::function<void(float)>>;
    using CheckboxCallbackMap = std::unordered_map<std::string, std::function<void(bool)>>;
    using DropdownCallbackMap = std::unordered_map<std::string, std::function<void(int)>>;

    /// Build a UIPanel from a JSON definition string.
    static std::unique_ptr<UIPanel> buildFromJson(const std::string& jsonStr);

    /// Build from a parsed JSON object.
    static std::unique_ptr<UIPanel> buildFromJson(const nlohmann::json& j);

    /// Build and wire callbacks.
    static std::unique_ptr<UIPanel> buildFromJson(
        const nlohmann::json& j,
        const CallbackMap& buttonCallbacks,
        const SliderCallbackMap& sliderCallbacks = {},
        const CheckboxCallbackMap& checkboxCallbacks = {},
        const DropdownCallbackMap& dropdownCallbacks = {}
    );

    /// Serialize a UIPanel to JSON.
    static nlohmann::json toJson(const UIPanel& panel);

    /// Build a single widget from its JSON definition (also used to expand Repeater
    /// item templates).
    static std::unique_ptr<UIWidget> buildWidget(const nlohmann::json& j);

private:
    static Anchor parseAnchor(const std::string& str);
    /// Per-type construction. buildWidget wraps it to apply the fields every widget
    /// shares regardless of type (G-148: the tooltip), instead of repeating them in
    /// each of the twelve type branches.
    static std::unique_ptr<UIWidget> buildWidgetTyped(const nlohmann::json& j);
};

class HudDataContext;  // forward decl

/// `visibleWhen` grammar (G-183): terms joined by "&&", each an optional "!" and a float
/// provider key; true iff every term resolves and holds. Fail-closed on a missing provider
/// or a malformed expression. `visibleWhenKeys` lists the keys an expression reads.
bool evalVisibleWhen(const std::string& expr, const HudDataContext& ctx);
std::vector<std::string> visibleWhenKeys(const std::string& expr);

/// Apply a HudDataContext to a HUD widget tree: scalar value binds, `visibleWhen`
/// visibility, and Repeater list-expansion. Call once per frame before rendering.
/// Lives here (not in HudDataContext) because repeater expansion needs JSON building.
/// shown = whether root's screen is visible; binds under a hidden screen or panel run with HudDataContext::bindingShown() false.
void applyHudBindings(UIWidget* root, const HudDataContext& ctx, bool shown = true);

class UISystem;  // forward decl

/// G-182: after applyHudBindings ran on every screen, enforce MODAL overlays: if any
/// un-namespaced HUD root panel with `modal` is visible, hide every other non-modal HUD root
/// (their own visibleWhen re-gates them next frame, so closing the overlay restores them)
/// and suppress the world-space name labels for this frame. Returns whether a modal is up.
/// Ravenmere 2026-09-24: with the journal open, 4-6 HUD panels and the player's name label
/// drew straight through it.
bool applyModalOverlays(UISystem& ui);

/// Host actions a menu button can invoke (wired by the loader).
struct MenuActions {
    std::function<void(const std::string& sceneId)> onTransitionScene;
    std::function<void()> onQuit;
    std::function<void()> onLoadGame;
    /// Pause/screen-overlay actions (button action types "resume" /
    /// "open_settings" / "main_menu" / "show_credits"). Left null on menu-scene
    /// loads; wired by the loadPauseMenuInto / loadGameScreenInto host.
    std::function<void()> onResume;
    std::function<void()> onSettings;
    std::function<void()> onMainMenu;
    std::function<void()> onShowCredits;
    std::function<void()> onStartGame;  // fallback main menu "New Game" (action "start_game")
    std::function<void()> onBack;   // settings/sub-screen "Back" (action "back")
    std::function<void(int index)> onSelectOption;   // a list screen's row (action "select_option" with "index"):
                                                     // the party-selection screen (HostActions::partySelectionCard)
    /// A button that runs game actions (action type "run_actions" {"actions": [...]} or one action as
    /// {"type": "run_action", "action": {...}}; shorthand {"type": "play_video", ...} runs that action): the
    /// same vocabulary as trigger "then" lists, executed by the host's trigger action executor. A host that
    /// leaves this unset shows such buttons disabled (feedback 2026-12-30 EndarSpire2: a movie browser).
    std::function<void(const nlohmann::json& action)> onHostAction;
    /// Save slots (core/SaveSlots.h): button actions {"type":"load_slot","slot":"<name>"} or {"index":<n>} (list
    /// order, newest first) and {"type":"delete_slot", same}. Text tokens {{save.count}} / {{save.<n>.name}} etc.
    std::function<void(const std::string& slotOrIndex)> onLoadSlot;
    std::function<void(const std::string& slotOrIndex)> onDeleteSlot;
    /// {"type":"select_slot","index":<n>} highlights a save row: {{save.selected.*}} / {{save.<n>.selected}} then
    /// follow it, and load_slot / delete_slot with neither "slot" nor "index" act on it. The host refreshes the menu.
    std::function<void(int index)> onSelectSlot;
    std::function<void()> onContinue;   // a blocking card's acknowledgement (action "continue"): the
                                        // narrative screen's button (G-116); the host decides what follows
    /// Settings widgets (slider/checkbox/dropdown carrying a "setting" key):
    /// read the current value to initialize the widget (onGetSetting) and apply a
    /// change (onSetSetting). Floats throughout — checkbox is 0/1, dropdown is the
    /// selected index. Wired by the settings screen's host.
    std::function<float(const std::string& key)> onGetSetting;
    std::function<void(const std::string& key, float value)> onSetSetting;
    /// Does the host hold a value for this key? A project-defined key never set yet answers false, and the widget
    /// shows its authored "value" / "checked" / "selected" instead. Unset hook = every key has a value.
    std::function<bool(const std::string& key)> onHasSetting;
    /// String-valued settings (textinput widgets carrying a "setting" key, e.g.
    /// AI model / API key). Read the current value to initialize, apply on edit.
    std::function<std::string(const std::string& key)> onGetSettingText;
    std::function<void(const std::string& key, const std::string& value)> onSetSettingText;
    /// Keybinding rebind: a button with action {"type":"rebind","binding":"<Action>"}
    /// invokes this with the action name. The host starts UISystem key capture and,
    /// on a captured key, writes the binding (GameSettings + InputManager) and
    /// refreshes the row's "kb_<Action>" key button text. See settings_screen.json's
    /// keybindings panel.
    std::function<void(const std::string& action)> onRebindKey;
    /// Resolve a {{token}} in label/button text to a display string (e.g.
    /// "playtime", "story.<var>"). Return nullopt to leave the token literal.
    /// Applied once at menu load (static).
    std::function<std::optional<std::string>(const std::string& token)> onResolveVariable;
};

/// Convert a GameMenuRenderer-style menu layout (position-based 1280x720 canvas,
/// panels/submenus, solid/image background, label/button/image elements, button
/// actions) into UISystem fullscreen screens named "menu:<panelKey>", and show the
/// start panel. Replaces the ImGui GameMenuRenderer for menu scenes (no ImGui).
/// Not yet ported: per-element animations, fonts, {{token}} interpolation.
void loadMenuInto(UISystem& ui, const nlohmann::json& layout, const MenuActions& actions);

/// Load the data-driven pause overlay (resources/ui/pause_menu.json) into UISystem
/// screens named "pause:<panelKey>" and show the start panel. Replaces the ImGui
/// renderPauseMenu (docs/HudSystem.md §11a). Buttons use action types "resume" /
/// "open_settings" / "main_menu" (wired via MenuActions) plus the shared
/// "quit_game". Idempotent. Call unloadPauseMenuFrom on resume.
void loadPauseMenuInto(UISystem& ui, const MenuActions& actions);

/// Remove the pause overlay screens ("pause:*") added by loadPauseMenuInto.
void unloadPauseMenuFrom(UISystem& ui);

/// Load a full-screen data-driven game screen (intro / victory / credits — the
/// ScreenState screens migrated off ImGui, docs/HudSystem.md §11a) from
/// resources/ui/<name>_screen.json into UISystem screens named "<name>:<panel>".
/// Opaque background (covers the view). Dynamic text ({{title}}/{{tagline}}/…) is
/// resolved via actions.onResolveVariable; buttons use action types
/// "main_menu" / "show_credits" / "quit_game". Call unloadGameScreenFrom to remove.
/// file: the layout to load instead of "<name>_screen.json" (show_party_selection "screen"). Either is looked up in the
/// open project's resources/ui first, then the engine's.
void loadGameScreenInto(UISystem& ui, const std::string& name, const MenuActions& actions, const std::string& file = "");

/// Remove the "<name>:*" screens added by loadGameScreenInto.
void unloadGameScreenFrom(UISystem& ui, const std::string& name);

/// G-179: "back one level" inside a "<name>:*" namespace. If a sub-panel other than the
/// namespace's start panel is visible, show the start panel instead (what a close_submenu
/// button does) and return true; return false when the start panel (or nothing) is up, so
/// the caller can leave the whole screen. The start panel is the layout's `start_panel`
/// (default "main"), remembered when the namespace was loaded.
bool backOutOfSubmenu(UISystem& ui, const std::string& name);

class HudDataContext;     // forward decl
class DialogueSystem;     // forward decl

/// Wire the data-driven AI conversation box (the hud_ai_dialogue panel in
/// default_hud.json). Registers the dialogue.aiActive/aiSpeaker/aiHistory
/// providers on `hud` and the ai_input text field's submit ->
/// DialogueSystem::submitPlayerMessage. Call AFTER loadHudInto. Replaces the
/// ImGui renderDialogueBox AI branch (docs/HudSystem.md §11a).
void setupAIDialogue(UISystem& ui, HudDataContext& hud, DialogueSystem* dialogue);

/// Remove all "menu:*" screens previously added by loadMenuInto.
void unloadMenuFrom(UISystem& ui);

/// The live menu's elements (the "menu:*" screens loadMenuInto built), for the get/set/add/remove_menu_element and
/// open/close_menu_submenu tools. They used to act on the retired ImGui GameMenuRenderer, which never held a layout,
/// so every call failed while a menu was on screen. Each returns "" on success or the reason it did nothing.
bool menuLoaded(UISystem& ui);
/// {id, type, panel, visible, text?, color?} of the element, or null when no menu element has that id.
nlohmann::json menuElementInfo(UISystem& ui, const std::string& id);
/// params: visible (bool), text (string), color [r,g,b,a] (label/button text, image tint).
std::string setMenuElement(UISystem& ui, const std::string& id, const nlohmann::json& params);
/// Builds `element` (the menu layout's element schema) into panel `panelId` ("" = the visible menu panel), with the
/// actions the menu was loaded with.
std::string addMenuElement(UISystem& ui, const std::string& panelId, const nlohmann::json& element);
std::string removeMenuElement(UISystem& ui, const std::string& id);
/// Shows panel `panelId` alone; closeMenuSubmenu goes back to the start panel (false when it is already up).
std::string openMenuSubmenu(UISystem& ui, const std::string& panelId);
/// The shown screens whose names start with `prefix` ("menu:"), and putting exactly that set back after a rebuild
/// (a menu refreshed by delete_slot stays on its submenu - EndarSpire2 2026-12-30).
std::vector<std::string> shownScreensWithPrefix(UISystem& ui, const std::string& prefix);
void restoreShownScreens(UISystem& ui, const std::string& prefix, const std::vector<std::string>& shown);
bool closeMenuSubmenu(UISystem& ui);

/// Load HUD panels into the UISystem as shown screens. Uses `gameHud` if non-null
/// (a game.json "hud" object or array of panels), else the engine default HUD
/// (resources/ui/default_hud.json). Shared by the editor and standalone hosts —
/// the host registers data providers separately on the RenderCoordinator hudData().
void loadHudInto(UISystem& ui, const nlohmann::json* gameHud);
/// True for a screen loadHudInto built (the game's HUD panels, whatever their ids). Screen-state readbacks count these
/// as HUD, not as open menus - a project HUD panel not named "hud_*" made play read "menu_overlay".
bool isHudScreen(const std::string& name);

/// Apply a UI theme to the system's global UITheme. `spec` is either a preset
/// name (loads resources/ui/themes/<name>.json, cwd-relative like all UI
/// resources) or an inline object of theme keys (colors [r,g,b(,a)] 0-1 +
/// dimension numbers); missing keys keep their current values. menuLayout /
/// game screens call this automatically for their "theme" key; hosts may also
/// call it directly (e.g. a game.json top-level ui.theme).
void applyTheme(UISystem& ui, const nlohmann::json& spec);

} // namespace UI
} // namespace Phyxel
