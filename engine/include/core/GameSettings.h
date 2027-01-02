#pragma once

#include <string>
#include <vector>
#include <unordered_map>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

/// VSync mode matching Vulkan present modes.
enum class VSyncMode {
    Off,            // VK_PRESENT_MODE_IMMEDIATE_KHR  — uncapped FPS
    On,             // VK_PRESENT_MODE_FIFO_KHR       — standard vsync
    Adaptive        // VK_PRESENT_MODE_MAILBOX_KHR    — triple-buffered
};

/// A single keybinding: action name → key + modifiers.
struct Keybinding {
    std::string action;     // e.g. "MoveForward", "TogglePause"
    int key = 0;            // GLFW key code
    int modifiers = 0;      // GLFW modifier flags (SHIFT, CTRL, ALT)

    nlohmann::json toJson() const;
    static Keybinding fromJson(const nlohmann::json& j);
};

/// All user-configurable game settings, serialized to settings.json.
struct GameSettings {

    // -- Display ----------------------------------------------------------
    int         resolutionWidth   = 1600;
    int         resolutionHeight  = 900;
    bool        fullscreen        = false;
    VSyncMode   vsync             = VSyncMode::Off;
    float       fov               = 45.0f;  // degrees, 30–120
    float       brightness        = 1.0f;   // 0.5–2.0

    // -- Audio ------------------------------------------------------------
    float       masterVolume      = 1.0f;   // 0.0–1.0
    float       musicVolume       = 0.8f;
    float       sfxVolume         = 1.0f;
    float       voiceVolume       = 1.0f;   // AudioChannel::Voice (dialogue / TTS)
    float       ambienceVolume    = 1.0f;   // AudioChannel::Ambience (looping environment beds)
    float       movieVolume       = 1.0f;   // AudioChannel::Movie (play_video soundtracks)

    // -- Controls ---------------------------------------------------------
    float       mouseSensitivity  = 0.1f;   // degrees per pixel, 0.01–1.0
    bool        invertY           = false;
    bool        swapMouseButtons  = false;  // "swapMouseButtons": right acts as left (EndarSpire2 2027-01-02)
    std::vector<Keybinding> keybindings;

    // -- Rendering --------------------------------------------------------
    // Doubles as the projection far plane; must reach past the far tiers (see EngineConfig).
    float       renderDistance    = 4096.0f;
    bool        shadows           = true;   // "shadows": sun/moon shadows drawn (EndarSpire2 2027-01-02)
    bool        grass             = true;   // "grass": grass blades + foliage cards drawn

    // -- Gameplay feedback (EndarSpire2 2027-01-02) ---------------------------
    bool        tutorials         = true;   // "tutorials": show_tutorial cards shown (off: skipped, tutorial_closed still sent)
    bool        subtitles         = true;   // "subtitles": show_subtitle captions drawn (off: timed + announced, not drawn)
    bool        hideUnusableEquipment = false;  // "hideUnusableEquipment": the equipment list leaves out items whose usableWhen is false

    // -- AI ---------------------------------------------------------------
    std::string aiProvider        = "anthropic";  // "anthropic", "openai", "ollama"
    std::string aiModel           = "";            // empty = provider default
    std::string aiApiKey          = "";            // API key for cloud providers

    // -- Project-defined ---------------------------------------------------
    /// A game's own options (auto-level, autosave, combat movement...): any "setting" key that is not one of the
    /// engine's (isEngineKey). Saved under "custom" in settings.json; a key absent here was never set, so a widget
    /// shows its authored default (EndarSpire2 2026-12-31).
    std::unordered_map<std::string, float> custom;
    /// The engine's own float setting keys (the ones a menu "setting" widget applies to the engine).
    static bool isEngineKey(const std::string& key);

    // =====================================================================
    // Load / Save
    // =====================================================================

    /// Load settings from a JSON file. Missing keys keep defaults.
    static bool loadFromFile(const std::string& path, GameSettings& out);

    /// Save settings to a JSON file.
    bool saveToFile(const std::string& path) const;

    nlohmann::json toJson() const;
    static void fromJson(const nlohmann::json& j, GameSettings& s);

    // =====================================================================
    // Keybinding helpers
    // =====================================================================

    /// Find the keybinding for an action name. Returns nullptr if not found.
    const Keybinding* findBinding(const std::string& action) const;

    /// Set or add a keybinding for the given action.
    void setBinding(const std::string& action, int key, int modifiers = 0);

    /// Remove a keybinding by action name.
    void removeBinding(const std::string& action);

    /// Get default keybindings for a standard game.
    static std::vector<Keybinding> defaultKeybindings();
};

/// Convert GLFW key code to a human-readable name.
std::string keyToString(int glfwKey);

/// Convert a human-readable key name back to a GLFW key code. Returns -1 if unknown.
int stringToKey(const std::string& name);

/// Convert GLFW modifier flags to a display string (e.g. "Ctrl+Shift").
std::string modifiersToString(int mods);

} // namespace Core
} // namespace Phyxel
