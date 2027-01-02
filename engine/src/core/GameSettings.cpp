#include "core/GameSettings.h"
#include "utils/Logger.h"
#include <GLFW/glfw3.h>
#include <fstream>
#include <cstdlib>

namespace Phyxel {
namespace Core {

// ============================================================================
// Keybinding JSON
// ============================================================================

nlohmann::json Keybinding::toJson() const {
    nlohmann::json j;
    j["action"] = action;
    j["key"] = keyToString(key);
    if (modifiers != 0)
        j["modifiers"] = modifiersToString(modifiers);
    return j;
}

Keybinding Keybinding::fromJson(const nlohmann::json& j) {
    Keybinding b;
    b.action = j.value("action", "");
    b.key = stringToKey(j.value("key", ""));
    std::string modStr = j.value("modifiers", "");
    b.modifiers = 0;
    if (modStr.find("Shift") != std::string::npos)   b.modifiers |= GLFW_MOD_SHIFT;
    if (modStr.find("Ctrl") != std::string::npos)    b.modifiers |= GLFW_MOD_CONTROL;
    if (modStr.find("Alt") != std::string::npos)     b.modifiers |= GLFW_MOD_ALT;
    if (modStr.find("Super") != std::string::npos)   b.modifiers |= GLFW_MOD_SUPER;
    return b;
}

// ============================================================================
// GameSettings JSON
// ============================================================================

static std::string vsyncToString(VSyncMode m) {
    switch (m) {
        case VSyncMode::Off:      return "off";
        case VSyncMode::On:       return "on";
        case VSyncMode::Adaptive: return "adaptive";
    }
    return "off";
}

static VSyncMode stringToVSync(const std::string& s) {
    if (s == "on")       return VSyncMode::On;
    if (s == "adaptive") return VSyncMode::Adaptive;
    return VSyncMode::Off;
}

nlohmann::json GameSettings::toJson() const {
    nlohmann::json j;

    // Display
    j["display"]["resolution_width"]  = resolutionWidth;
    j["display"]["resolution_height"] = resolutionHeight;
    j["display"]["fullscreen"]        = fullscreen;
    j["display"]["vsync"]             = vsyncToString(vsync);
    j["display"]["fov"]               = fov;
    j["display"]["brightness"]        = brightness;

    // Audio
    j["audio"]["master_volume"] = masterVolume;
    j["audio"]["music_volume"]  = musicVolume;
    j["audio"]["sfx_volume"]    = sfxVolume;
    j["audio"]["voice_volume"]  = voiceVolume;
    j["audio"]["ambience_volume"] = ambienceVolume;
    j["audio"]["movie_volume"] = movieVolume;

    // Controls
    j["controls"]["mouse_sensitivity"] = mouseSensitivity;
    j["controls"]["invert_y"]          = invertY;
    j["controls"]["swap_mouse_buttons"] = swapMouseButtons;

    // Keybindings
    nlohmann::json bindings = nlohmann::json::array();
    for (const auto& kb : keybindings) {
        bindings.push_back(kb.toJson());
    }
    j["controls"]["keybindings"] = bindings;

    // Rendering
    j["rendering"]["render_distance"] = renderDistance;
    j["rendering"]["shadows"] = shadows;
    j["rendering"]["grass"] = grass;

    // Gameplay feedback
    j["gameplay"]["tutorials"] = tutorials;
    j["gameplay"]["subtitles"] = subtitles;
    j["gameplay"]["hide_unusable_equipment"] = hideUnusableEquipment;

    // AI (api_key intentionally excluded from serialization for security)
    j["ai"]["provider"] = aiProvider;
    j["ai"]["model"]    = aiModel;

    if (!custom.empty()) {
        nlohmann::json c = nlohmann::json::object();
        for (const auto& [k, v] : custom) c[k] = v;
        j["custom"] = c;
    }
    return j;
}

void GameSettings::fromJson(const nlohmann::json& j, GameSettings& s) {
    // Display
    if (j.contains("display")) {
        auto& d = j["display"];
        s.resolutionWidth  = d.value("resolution_width",  s.resolutionWidth);
        s.resolutionHeight = d.value("resolution_height", s.resolutionHeight);
        s.fullscreen       = d.value("fullscreen",        s.fullscreen);
        s.vsync            = stringToVSync(d.value("vsync", "off"));
        s.fov              = d.value("fov",               s.fov);
        s.brightness       = d.value("brightness",        s.brightness);
    }

    // Audio
    if (j.contains("audio")) {
        auto& a = j["audio"];
        s.masterVolume = a.value("master_volume", s.masterVolume);
        s.musicVolume  = a.value("music_volume",  s.musicVolume);
        s.sfxVolume    = a.value("sfx_volume",    s.sfxVolume);
        s.voiceVolume  = a.value("voice_volume",  s.voiceVolume);
        s.ambienceVolume = a.value("ambience_volume", s.ambienceVolume);
        s.movieVolume = a.value("movie_volume", s.movieVolume);
    }

    // Controls
    if (j.contains("controls")) {
        auto& c = j["controls"];
        s.mouseSensitivity = c.value("mouse_sensitivity", s.mouseSensitivity);
        s.invertY          = c.value("invert_y",          s.invertY);
        s.swapMouseButtons = c.value("swap_mouse_buttons", s.swapMouseButtons);

        if (c.contains("keybindings") && c["keybindings"].is_array()) {
            s.keybindings.clear();
            for (const auto& kb : c["keybindings"]) {
                s.keybindings.push_back(Keybinding::fromJson(kb));
            }
            // A file written by an older build knows nothing about actions added since
            // (ToggleCharacter, Ravenmere G-133 - every existing install showed it
            // "(unbound)"). Merge the defaults for the missing actions; the file's own
            // bindings, rebinds included, stay as written.
            // A default whose key the player REBOUND another action onto stays unbound: the player's
            // own binding wins (EndarSpire2 2026-12-30: StrafeRight moved to R, default Dodge=R). Keys two
            // actions share in the defaults themselves (Interact / StrafeRight on E) still merge.
            const auto defs = defaultKeybindings();
            auto defaultKey = [&](const std::string& a) {
                for (const auto& d : defs) if (d.action == a) return d.key;
                return -1;
            };
            for (const auto& d : defs) {
                if (s.findBinding(d.action)) continue;
                bool taken = false;
                for (const auto& kb : s.keybindings) taken = taken || (kb.key == d.key && defaultKey(kb.action) != kb.key);
                if (!taken) s.keybindings.push_back(d);
            }
        }
    }

    // Rendering
    if (j.contains("rendering")) {
        s.renderDistance = j["rendering"].value("render_distance", s.renderDistance);
        s.shadows = j["rendering"].value("shadows", s.shadows);
        s.grass = j["rendering"].value("grass", s.grass);
    }
    if (j.contains("gameplay") && j["gameplay"].is_object()) {
        s.tutorials = j["gameplay"].value("tutorials", s.tutorials);
        s.subtitles = j["gameplay"].value("subtitles", s.subtitles);
        s.hideUnusableEquipment = j["gameplay"].value("hide_unusable_equipment", s.hideUnusableEquipment);
    }

    // AI
    if (j.contains("ai")) {
        auto& ai = j["ai"];
        s.aiProvider = ai.value("provider", s.aiProvider);
        s.aiModel    = ai.value("model",    s.aiModel);
        // api_key loaded from env var, not file — but accept it if present
        s.aiApiKey   = ai.value("api_key",  s.aiApiKey);
    }
    // Project-defined settings
    if (j.contains("custom") && j["custom"].is_object())
        for (const auto& [k, v] : j["custom"].items())
            if (v.is_number()) s.custom[k] = v.get<float>();
            else if (v.is_boolean()) s.custom[k] = v.get<bool>() ? 1.0f : 0.0f;
    // Env var override for API key (highest priority)
    if (const char* envKey = std::getenv("PHYXEL_AI_API_KEY"); envKey && envKey[0] != '\0') {
        s.aiApiKey = envKey;
    }
}

bool GameSettings::loadFromFile(const std::string& path, GameSettings& out) {
    std::ifstream file(path);
    if (!file.is_open()) {
        LOG_INFO("GameSettings", "No settings file found at '{}', using defaults", path);
        return true; // not an error — just use defaults
    }
    try {
        nlohmann::json j = nlohmann::json::parse(file);
        fromJson(j, out);
        LOG_INFO("GameSettings", "Loaded settings from '{}'", path);
        return true;
    } catch (const std::exception& e) {
        LOG_ERROR("GameSettings", "Failed to parse settings '{}': {}", path, e.what());
        return false;
    }
}

bool GameSettings::saveToFile(const std::string& path) const {
    try {
        std::ofstream file(path);
        if (!file.is_open()) {
            LOG_ERROR("GameSettings", "Cannot open '{}' for writing", path);
            return false;
        }
        file << toJson().dump(2);
        LOG_INFO("GameSettings", "Saved settings to '{}'", path);
        return true;
    } catch (const std::exception& e) {
        LOG_ERROR("GameSettings", "Failed to save settings '{}': {}", path, e.what());
        return false;
    }
}

// ============================================================================
// Keybinding helpers
// ============================================================================

const Keybinding* GameSettings::findBinding(const std::string& action) const {
    for (const auto& kb : keybindings) {
        if (kb.action == action) return &kb;
    }
    return nullptr;
}

void GameSettings::setBinding(const std::string& action, int key, int modifiers) {
    for (auto& kb : keybindings) {
        if (kb.action == action) {
            kb.key = key;
            kb.modifiers = modifiers;
            return;
        }
    }
    keybindings.push_back({action, key, modifiers});
}

void GameSettings::removeBinding(const std::string& action) {
    keybindings.erase(
        std::remove_if(keybindings.begin(), keybindings.end(),
                        [&](const Keybinding& kb) { return kb.action == action; }),
        keybindings.end());
}

std::vector<Keybinding> GameSettings::defaultKeybindings() {
    return {
        {"MoveForward",    GLFW_KEY_W,      0},
        {"MoveBackward",   GLFW_KEY_S,      0},
        {"MoveLeft",       GLFW_KEY_A,      0},
        {"MoveRight",      GLFW_KEY_D,      0},
        {"Jump",           GLFW_KEY_SPACE,   0},
        {"Sprint",         GLFW_KEY_LEFT_SHIFT, 0},
        {"Crouch",         GLFW_KEY_LEFT_CONTROL, 0},
        {"TogglePause",    GLFW_KEY_ESCAPE,  0},
        {"ToggleInventory",GLFW_KEY_TAB,     0},
        // "PlaceCube" was removed 2026-09-22: it was bound to C, which is ALSO
        // ToggleCharacter, and nothing in engine/, editor/ or any generated game ever read
        // the action - it existed only to collide. A creative game that wants it binds it.
        {"Attack",         GLFW_KEY_F,       0},
        {"Interact",       GLFW_KEY_E,       0},
        {"UseItem",        GLFW_KEY_U,       0},   // use the selected item: drink a potion (core/ItemUse.h)
        {"ToggleCharacter",GLFW_KEY_C,       0},   // character sheet (Ravenmere G-133)
        // MMO (World of Warcraft) defaults, read by Input::MmoScheme. Q/E strafe there;
        // hosts running that scheme move Interact off E (GameShell::applyMmoBindings).
        {"StrafeLeft",     GLFW_KEY_Q,       0},
        {"StrafeRight",    GLFW_KEY_E,       0},
        {"ToggleAutorun",  GLFW_KEY_NUM_LOCK, 0},
        {"ToggleWalk",     GLFW_KEY_KP_DIVIDE, 0},
        // ACTION BAR (G-150). Twelve slots on the WoW row, plus the abilities panel you
        // drag from. Named actions rather than raw key checks, so they are rebindable in
        // Settings -> Keybindings like everything else - and so a game that wants the
        // number row for something else can simply move them.
        {"ActionSlot1",    GLFW_KEY_1,       0},
        {"ActionSlot2",    GLFW_KEY_2,       0},
        {"ActionSlot3",    GLFW_KEY_3,       0},
        {"ActionSlot4",    GLFW_KEY_4,       0},
        {"ActionSlot5",    GLFW_KEY_5,       0},
        {"ActionSlot6",    GLFW_KEY_6,       0},
        {"ActionSlot7",    GLFW_KEY_7,       0},
        {"ActionSlot8",    GLFW_KEY_8,       0},
        {"ActionSlot9",    GLFW_KEY_9,       0},
        {"ActionSlot10",   GLFW_KEY_0,       0},
        {"ActionSlot11",   GLFW_KEY_MINUS,   0},
        {"ActionSlot12",   GLFW_KEY_EQUAL,   0},
        {"ToggleAbilities",GLFW_KEY_P,       0},
        {"ToggleJournal",  GLFW_KEY_L,       0},   // G-168: the quest journal window
        // Dodge/roll (FPS + tank schemes). Was a raw R check that a saved binding could never move or
        // free (EndarSpire2 2026-12-30: R bound to StrafeRight still rolled).
        {"Dodge",          GLFW_KEY_R,       0},
    };
}

// ============================================================================
// Key name conversion
// ============================================================================

std::string keyToString(int glfwKey) {
    // Letters
    if (glfwKey >= GLFW_KEY_A && glfwKey <= GLFW_KEY_Z) {
        return std::string(1, static_cast<char>('A' + (glfwKey - GLFW_KEY_A)));
    }
    // Digits
    if (glfwKey >= GLFW_KEY_0 && glfwKey <= GLFW_KEY_9) {
        return std::string(1, static_cast<char>('0' + (glfwKey - GLFW_KEY_0)));
    }
    // F-keys
    if (glfwKey >= GLFW_KEY_F1 && glfwKey <= GLFW_KEY_F12) {
        return "F" + std::to_string(glfwKey - GLFW_KEY_F1 + 1);
    }
    // Common keys
    switch (glfwKey) {
        case GLFW_KEY_SPACE:         return "Space";
        case GLFW_KEY_NUM_LOCK:      return "NumLock";
        case GLFW_KEY_KP_DIVIDE:     return "NumpadDivide";
        case GLFW_KEY_KP_0:          return "Numpad0";
        case GLFW_KEY_ESCAPE:        return "Escape";
        case GLFW_KEY_ENTER:         return "Enter";
        case GLFW_KEY_TAB:           return "Tab";
        case GLFW_KEY_BACKSPACE:     return "Backspace";
        case GLFW_KEY_LEFT_SHIFT:    return "LShift";
        case GLFW_KEY_RIGHT_SHIFT:   return "RShift";
        case GLFW_KEY_LEFT_CONTROL:  return "LCtrl";
        case GLFW_KEY_RIGHT_CONTROL: return "RCtrl";
        case GLFW_KEY_LEFT_ALT:      return "LAlt";
        case GLFW_KEY_RIGHT_ALT:     return "RAlt";
        case GLFW_KEY_UP:            return "Up";
        case GLFW_KEY_DOWN:          return "Down";
        case GLFW_KEY_LEFT:          return "Left";
        case GLFW_KEY_RIGHT:         return "Right";
        case GLFW_KEY_DELETE:        return "Delete";
        case GLFW_KEY_INSERT:        return "Insert";
        case GLFW_KEY_HOME:          return "Home";
        case GLFW_KEY_END:           return "End";
        case GLFW_KEY_PAGE_UP:       return "PageUp";
        case GLFW_KEY_PAGE_DOWN:     return "PageDown";
        case GLFW_KEY_GRAVE_ACCENT:  return "Grave";
        case GLFW_KEY_MINUS:         return "Minus";
        case GLFW_KEY_EQUAL:         return "Equal";
        case GLFW_KEY_LEFT_BRACKET:  return "LBracket";
        case GLFW_KEY_RIGHT_BRACKET: return "RBracket";
        case GLFW_KEY_SEMICOLON:     return "Semicolon";
        case GLFW_KEY_APOSTROPHE:    return "Apostrophe";
        case GLFW_KEY_COMMA:         return "Comma";
        case GLFW_KEY_PERIOD:        return "Period";
        case GLFW_KEY_SLASH:         return "Slash";
        case GLFW_KEY_BACKSLASH:     return "Backslash";
        default: return "Key" + std::to_string(glfwKey);
    }
}

int stringToKey(const std::string& name) {
    if (name.empty()) return GLFW_KEY_UNKNOWN;

    // Single letter
    if (name.size() == 1 && name[0] >= 'A' && name[0] <= 'Z') {
        return GLFW_KEY_A + (name[0] - 'A');
    }
    // Single digit
    if (name.size() == 1 && name[0] >= '0' && name[0] <= '9') {
        return GLFW_KEY_0 + (name[0] - '0');
    }
    // F-keys
    if (name[0] == 'F' && name.size() >= 2 && name.size() <= 3) {
        int n = std::stoi(name.substr(1));
        if (n >= 1 && n <= 12) return GLFW_KEY_F1 + n - 1;
    }
    // Named keys
    if (name == "Space")      return GLFW_KEY_SPACE;
    if (name == "Escape")     return GLFW_KEY_ESCAPE;
    if (name == "Enter")      return GLFW_KEY_ENTER;
    if (name == "Tab")        return GLFW_KEY_TAB;
    if (name == "Backspace")  return GLFW_KEY_BACKSPACE;
    if (name == "LShift")     return GLFW_KEY_LEFT_SHIFT;
    if (name == "RShift")     return GLFW_KEY_RIGHT_SHIFT;
    if (name == "LCtrl")      return GLFW_KEY_LEFT_CONTROL;
    if (name == "RCtrl")      return GLFW_KEY_RIGHT_CONTROL;
    if (name == "LAlt")       return GLFW_KEY_LEFT_ALT;
    if (name == "RAlt")       return GLFW_KEY_RIGHT_ALT;
    if (name == "Up")         return GLFW_KEY_UP;
    if (name == "Down")       return GLFW_KEY_DOWN;
    if (name == "Left")       return GLFW_KEY_LEFT;
    if (name == "Right")      return GLFW_KEY_RIGHT;
    if (name == "Delete")     return GLFW_KEY_DELETE;
    if (name == "Insert")     return GLFW_KEY_INSERT;
    if (name == "Home")       return GLFW_KEY_HOME;
    if (name == "End")        return GLFW_KEY_END;
    if (name == "PageUp")     return GLFW_KEY_PAGE_UP;
    if (name == "PageDown")   return GLFW_KEY_PAGE_DOWN;
    if (name == "Grave")      return GLFW_KEY_GRAVE_ACCENT;
    if (name == "Minus")      return GLFW_KEY_MINUS;
    if (name == "Equal")      return GLFW_KEY_EQUAL;
    if (name == "LBracket")   return GLFW_KEY_LEFT_BRACKET;
    if (name == "RBracket")   return GLFW_KEY_RIGHT_BRACKET;
    if (name == "Semicolon")  return GLFW_KEY_SEMICOLON;
    if (name == "Apostrophe") return GLFW_KEY_APOSTROPHE;
    if (name == "Comma")      return GLFW_KEY_COMMA;
    if (name == "Period")     return GLFW_KEY_PERIOD;
    if (name == "Slash")      return GLFW_KEY_SLASH;
    if (name == "NumLock")    return GLFW_KEY_NUM_LOCK;      // WoW autorun
    if (name == "NumpadDivide" || name == "KP_Divide") return GLFW_KEY_KP_DIVIDE;   // WoW walk toggle
    if (name == "Numpad0" || name == "KP_0") return GLFW_KEY_KP_0;                  // WoW jump alias
    if (name == "Backslash")  return GLFW_KEY_BACKSLASH;

    // Fallback: try "Key###" format
    if (name.substr(0, 3) == "Key") {
        try { return std::stoi(name.substr(3)); }
        catch (...) {}
    }
    return GLFW_KEY_UNKNOWN;
}

std::string modifiersToString(int mods) {
    std::string result;
    if (mods & GLFW_MOD_CONTROL) result += "Ctrl+";
    if (mods & GLFW_MOD_SHIFT)   result += "Shift+";
    if (mods & GLFW_MOD_ALT)     result += "Alt+";
    if (mods & GLFW_MOD_SUPER)   result += "Super+";
    if (!result.empty()) result.pop_back(); // remove trailing +
    return result;
}

} // namespace Core
} // namespace Phyxel

bool Phyxel::Core::GameSettings::isEngineKey(const std::string& k) {
    static const char* const keys[] = {"masterVolume", "musicVolume", "sfxVolume", "voiceVolume", "ambienceVolume",
                                       "movieVolume", "fov", "mouseSensitivity", "invertY", "brightness", "fullscreen",
                                       "vsync", "resolution", "aiProvider", "shadows", "grass",
                                       "swapMouseButtons", "resolutionWidth", "resolutionHeight", "tutorials",
                                       "subtitles", "hideUnusableEquipment"};
    for (const char* e : keys) if (k == e) return true;
    // "autoPause.<rule>": the live combat auto-pause policy - always has a value (the player's, else game.json's).
    return k.rfind("autoPause.", 0) == 0 && k.size() > 10;
}
