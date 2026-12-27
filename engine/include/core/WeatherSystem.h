#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace Phyxel {
namespace Core {

/// The authored weather block of a game definition, and the body of POST /api/weather:
///
///   "weather": { "preset": "rain", "transitionSeconds": 20,
///                "fog": 0.02, "rain": 0.7, "snowfall": 0, "wind": 6, "overcast": 0.5,
///                "wetness": 0.4, "puddles": 0.1, "snowCover": 0, "accumulationScale": 1,
///                "paused": false }
///
/// Every field is optional. `preset` names a row of WeatherSystem::presets() and sets the five
/// SKY values (fog, rain, snowfall, wind, overcast); a sky value given beside it overrides that
/// one value. `wetness`, `puddles` and `snowCover` are the GROUND state: normally the system
/// integrates them from the sky (rain wets, clear dries), and giving one sets it directly, e.g.
/// to open a scene on ground that is already wet.
///
/// Weather is WORLD state, not a quality setting: it decides what the place looks like. The
/// quality tier decides only how expensively it is drawn (QualitySettings), never whether it
/// exists.
struct WeatherSettings {
    std::optional<std::string> preset;
    std::optional<float> transitionSeconds;   ///< time to blend the sky to the new values; >= 0
    std::optional<float> fog;                 ///< extinction per metre, 0..1
    std::optional<float> rain;                ///< 0..1
    std::optional<float> snowfall;            ///< 0..1
    std::optional<float> wind;                ///< m/s, 0..40
    std::optional<float> overcast;            ///< 0..1: how much of the direct sun the cloud takes
    std::optional<float> wetness;             ///< 0..1, sets the ground state directly
    std::optional<float> puddles;             ///< 0..1, sets the ground state directly
    std::optional<float> snowCover;           ///< 0..1, sets the ground state directly
    std::optional<float> accumulationScale;   ///< speeds or slows the ground state; >= 0
    std::optional<bool>  paused;              ///< freezes transitions and accumulation
    std::optional<bool>  automatic;           ///< "auto": the weather changes by itself, by the local biome's climate
    std::optional<float> autoMinutes;         ///< mean real minutes one automatic weather lasts (default 8); 0.05..1440
    std::optional<int>   autoSeed;            ///< seeds the automatic sequence (default 1)

    bool any() const {
        return preset || transitionSeconds || fog || rain || snowfall || wind || overcast ||
               wetness || puddles || snowCover || accumulationScale || paused || automatic || autoMinutes || autoSeed;
    }

    static WeatherSettings fromJson(const nlohmann::json& j);
    nlohmann::json toJson() const;
    /// {ok, error}. Refused, not clamped, with a message naming the field (as DayNightSettings).
    static std::pair<bool, std::string> validate(const nlohmann::json& j);
};

/// One named sky. The values are authored starting points, not measurements.
struct WeatherPreset {
    const char* name;
    float fog;        ///< extinction per metre
    float rain;       ///< 0..1
    float snowfall;   ///< 0..1
    float wind;       ///< m/s
    float overcast;   ///< 0..1
};

/// How often each preset comes up where a climate holds: weights, in presets() order
/// (clear, overcast, mist, fog, drizzle, rain, storm, snow, blizzard). Authored, not measured.
struct WeatherClimate {
    const char* name;
    float weight[9];
};

/// What the renderer reads each frame.
struct WeatherFrame {
    bool  owned = false;   ///< a world or a caller has set the weather; false = the engine default (none)
    float fog = 0.0f, rain = 0.0f, snowfall = 0.0f, wind = 0.0f, overcast = 0.0f;
    float wetness = 0.0f, puddles = 0.0f, snowCover = 0.0f;

    /// True when a surface or precipitation pass has anything to draw.
    bool groundOrSky() const { return wetness > 0.0f || puddles > 0.0f || snowCover > 0.0f || rain > 0.0f || snowfall > 0.0f; }
};

/// The world's weather: a sky that blends toward a target, and a ground state the sky drives.
/// Pure state and arithmetic (no graphics), so the whole model is unit-tested.
class WeatherSystem {
public:
    static const std::vector<WeatherPreset>& presets();
    static const WeatherPreset* findPreset(const std::string& name);

    /// Apply a block. Only what it sets changes. Sets `owned`.
    void apply(const WeatherSettings& s);
    /// Back to the engine default: no weather, not owned.
    void reset();
    /// Advance the blend and the ground state by `dt` real seconds (clamped to 0.25 s a call).
    void advance(float dt);

    /// Automatic weather (docs/Weather.md). The climates, and which one a biome name maps to (by
    /// substring, case-insensitive: snow/tundra -> cold, desert/savanna -> dry, jungle -> wet,
    /// anything else -> temperate).
    static const std::vector<WeatherClimate>& climates();
    static const WeatherClimate& climateFor(const std::string& biome);
    /// The biome under the viewer; the host calls this now and then. "" = unknown (temperate).
    void setBiome(const std::string& biome) { m_biome = biome; }
    const std::string& biome() const { return m_biome; }
    bool automatic() const { return m_auto; }

    /// Everything needed to come back to this weather after a save and a load (sky, where the
    /// blend is going, ground state, automatic settings). restoreState returns false, changing
    /// nothing, on a malformed or empty blob.
    nlohmann::json saveState() const;
    bool restoreState(const nlohmann::json& j);

    const WeatherFrame& frame() const { return m_now; }
    const std::string& presetName() const { return m_preset; }
    bool paused() const { return m_paused; }
    nlohmann::json toJson() const;

    // Ground-state rates, per real second at accumulationScale 1 (authored, not measured).
    static constexpr float kWetPerSecond      = 1.0f / 30.0f;    ///< full rain wets dry ground in 30 s
    static constexpr float kDryPerSecond      = 1.0f / 240.0f;   ///< wet ground dries in 4 min of no rain
    static constexpr float kPuddleFillPerSecond  = 1.0f / 90.0f;
    static constexpr float kPuddleDrainPerSecond = 1.0f / 300.0f;
    static constexpr float kSnowLayPerSecond  = 1.0f / 120.0f;   ///< full snowfall covers the ground in 2 min
    static constexpr float kSnowMeltPerSecond = 1.0f / 300.0f;

private:
    struct Sky { float fog = 0, rain = 0, snowfall = 0, wind = 0, overcast = 0; };
    WeatherFrame m_now;
    Sky m_from, m_target;
    float m_blendSeconds = 0.0f, m_blendElapsed = 0.0f;
    float m_accumulationScale = 1.0f;
    bool m_paused = false;
    std::string m_preset = "none";
    // Automatic weather: when m_autoLeft runs out the next preset is drawn from the biome's climate
    // with a counter-based hash (the same seed and the same biomes give the same sequence).
    bool m_auto = false;
    float m_autoMinutes = 8.0f, m_autoLeft = 0.0f;
    uint32_t m_autoSeed = 1, m_autoStep = 0;
    std::string m_biome;
    void drawAutomatic();
};

}  // namespace Core
}  // namespace Phyxel
