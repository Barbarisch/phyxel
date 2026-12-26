#include "core/WeatherSystem.h"

#include <algorithm>
#include <cmath>

namespace Phyxel {
namespace Core {

using json = nlohmann::json;

namespace {
struct NumField { const char* key; float lo, hi; std::optional<float> WeatherSettings::*member; };
const NumField kNumFields[] = {
    {"transitionSeconds", 0.0f, 86400.0f, &WeatherSettings::transitionSeconds},
    {"fog",               0.0f, 1.0f,     &WeatherSettings::fog},
    {"rain",              0.0f, 1.0f,     &WeatherSettings::rain},
    {"snowfall",          0.0f, 1.0f,     &WeatherSettings::snowfall},
    {"wind",              0.0f, 40.0f,    &WeatherSettings::wind},
    {"overcast",          0.0f, 1.0f,     &WeatherSettings::overcast},
    {"wetness",           0.0f, 1.0f,     &WeatherSettings::wetness},
    {"puddles",           0.0f, 1.0f,     &WeatherSettings::puddles},
    {"snowCover",         0.0f, 1.0f,     &WeatherSettings::snowCover},
    {"accumulationScale", 0.0f, 1.0e4f,   &WeatherSettings::accumulationScale},
};
float approach(float v, float target, float step) {
    return v < target ? std::min(v + step, target) : std::max(v - step, target);
}
}  // namespace

WeatherSettings WeatherSettings::fromJson(const json& j) {
    WeatherSettings s;
    if (!j.is_object()) return s;
    if (j.contains("preset") && j["preset"].is_string()) s.preset = j["preset"].get<std::string>();
    for (const auto& f : kNumFields)
        if (j.contains(f.key) && j[f.key].is_number()) s.*(f.member) = j[f.key].get<float>();
    if (j.contains("paused") && j["paused"].is_boolean()) s.paused = j["paused"].get<bool>();
    return s;
}

json WeatherSettings::toJson() const {
    json j = json::object();
    if (preset) j["preset"] = *preset;
    for (const auto& f : kNumFields)
        if (this->*(f.member)) j[f.key] = *(this->*(f.member));
    if (paused) j["paused"] = *paused;
    return j;
}

std::pair<bool, std::string> WeatherSettings::validate(const json& j) {
    if (!j.is_object()) return {false, "'weather' must be an object"};
    if (j.contains("preset")) {
        if (!j["preset"].is_string()) return {false, "'weather.preset' must be a string"};
        const std::string name = j["preset"].get<std::string>();
        if (!WeatherSystem::findPreset(name)) {
            std::string known;
            for (const auto& p : WeatherSystem::presets()) { if (!known.empty()) known += ", "; known += p.name; }
            return {false, "'weather.preset' unknown: '" + name + "' (known: " + known + ")"};
        }
    }
    for (const auto& f : kNumFields) {
        if (!j.contains(f.key)) continue;
        if (!j[f.key].is_number()) return {false, std::string("'weather.") + f.key + "' must be a number"};
        const float v = j[f.key].get<float>();
        if (!(v >= f.lo && v <= f.hi))
            return {false, std::string("'weather.") + f.key + "' out of range: " + std::to_string(v)};
    }
    if (j.contains("paused") && !j["paused"].is_boolean()) return {false, "'weather.paused' must be true or false"};
    return {true, ""};
}

const std::vector<WeatherPreset>& WeatherSystem::presets() {
    // name, fog (extinction per m), rain, snowfall, wind (m/s), overcast. "mist" is the reference
    // engine's default fog density (0.03); every other value is an authored starting point.
    static const std::vector<WeatherPreset> k = {
        {"clear",    0.0f,   0.0f,  0.0f, 2.0f,  0.0f},
        {"overcast", 0.003f, 0.0f,  0.0f, 3.0f,  0.6f},
        {"mist",     0.03f,  0.0f,  0.0f, 1.0f,  0.4f},
        {"fog",      0.08f,  0.0f,  0.0f, 0.5f,  0.6f},
        {"drizzle",  0.006f, 0.25f, 0.0f, 3.0f,  0.55f},
        {"rain",     0.012f, 0.7f,  0.0f, 6.0f,  0.7f},
        {"storm",    0.02f,  1.0f,  0.0f, 14.0f, 0.85f},
        {"snow",     0.012f, 0.0f,  0.6f, 3.0f,  0.6f},
        {"blizzard", 0.06f,  0.0f,  1.0f, 16.0f, 0.8f},
    };
    return k;
}

const WeatherPreset* WeatherSystem::findPreset(const std::string& name) {
    for (const auto& p : presets())
        if (name == p.name) return &p;
    return nullptr;
}

void WeatherSystem::apply(const WeatherSettings& s) {
    if (!s.any()) return;
    m_now.owned = true;
    if (s.accumulationScale) m_accumulationScale = std::max(*s.accumulationScale, 0.0f);
    if (s.paused) m_paused = *s.paused;

    Sky target = m_target;
    bool skyChanged = false;
    if (s.preset) {
        if (const WeatherPreset* p = findPreset(*s.preset)) {
            target = {p->fog, p->rain, p->snowfall, p->wind, p->overcast};
            m_preset = p->name;
            skyChanged = true;
        }
    }
    auto over = [&](const std::optional<float>& v, float& out, float lo, float hi) {
        if (v) { out = std::clamp(*v, lo, hi); skyChanged = true; }
    };
    over(s.fog, target.fog, 0.0f, 1.0f);
    over(s.rain, target.rain, 0.0f, 1.0f);
    over(s.snowfall, target.snowfall, 0.0f, 1.0f);
    over(s.wind, target.wind, 0.0f, 40.0f);
    over(s.overcast, target.overcast, 0.0f, 1.0f);
    if (skyChanged && !s.preset) m_preset = "custom";

    if (skyChanged) {
        m_from = {m_now.fog, m_now.rain, m_now.snowfall, m_now.wind, m_now.overcast};
        m_target = target;
        m_blendSeconds = s.transitionSeconds ? std::max(*s.transitionSeconds, 0.0f) : 0.0f;
        m_blendElapsed = 0.0f;
        if (m_blendSeconds <= 0.0f) {
            m_now.fog = target.fog; m_now.rain = target.rain; m_now.snowfall = target.snowfall;
            m_now.wind = target.wind; m_now.overcast = target.overcast;
        }
    }
    if (s.wetness)   m_now.wetness   = std::clamp(*s.wetness, 0.0f, 1.0f);
    if (s.puddles)   m_now.puddles   = std::clamp(*s.puddles, 0.0f, 1.0f);
    if (s.snowCover) m_now.snowCover = std::clamp(*s.snowCover, 0.0f, 1.0f);
}

void WeatherSystem::reset() { *this = WeatherSystem(); }

void WeatherSystem::advance(float dt) {
    if (!m_now.owned || m_paused || !(dt > 0.0f)) return;
    dt = std::min(dt, 0.25f);

    if (m_blendElapsed < m_blendSeconds) {
        m_blendElapsed = std::min(m_blendElapsed + dt, m_blendSeconds);
        const float t = m_blendElapsed / m_blendSeconds;
        const float k = t * t * (3.0f - 2.0f * t);
        auto mix = [k](float a, float b) { return a + (b - a) * k; };
        m_now.fog = mix(m_from.fog, m_target.fog);
        m_now.rain = mix(m_from.rain, m_target.rain);
        m_now.snowfall = mix(m_from.snowfall, m_target.snowfall);
        m_now.wind = mix(m_from.wind, m_target.wind);
        m_now.overcast = mix(m_from.overcast, m_target.overcast);
    }

    // The ground follows the sky. Rain wets toward its own strength and dries when it stops;
    // puddles fill only on ground that is already more than half wet, so a drizzle never pools.
    const float a = dt * m_accumulationScale;
    if (m_now.rain > 0.0f)
        m_now.wetness = std::max(m_now.wetness, approach(m_now.wetness, std::min(1.0f, 0.3f + m_now.rain), a * kWetPerSecond * (0.25f + m_now.rain)));
    else
        m_now.wetness = approach(m_now.wetness, 0.0f, a * kDryPerSecond);
    const float puddleTarget = std::clamp((m_now.wetness - 0.5f) * 2.0f, 0.0f, 1.0f) * std::min(1.0f, m_now.rain * 1.25f);
    m_now.puddles = m_now.puddles < puddleTarget
        ? approach(m_now.puddles, puddleTarget, a * kPuddleFillPerSecond)
        : approach(m_now.puddles, m_now.rain > 0.0f ? puddleTarget : 0.0f, a * kPuddleDrainPerSecond);
    // Snow lays while it falls and melts otherwise, three times faster under rain.
    if (m_now.snowfall > 0.0f)
        m_now.snowCover = approach(m_now.snowCover, 1.0f, a * kSnowLayPerSecond * m_now.snowfall);
    else
        m_now.snowCover = approach(m_now.snowCover, 0.0f, a * kSnowMeltPerSecond * (m_now.rain > 0.0f ? 3.0f : 1.0f));
}

json WeatherSystem::toJson() const {
    const bool blending = m_blendElapsed < m_blendSeconds;
    json names = json::array();
    for (const auto& p : presets()) names.push_back(p.name);
    return {
        {"owned", m_now.owned}, {"preset", m_preset}, {"paused", m_paused},
        {"fog", m_now.fog}, {"rain", m_now.rain}, {"snowfall", m_now.snowfall},
        {"wind", m_now.wind}, {"overcast", m_now.overcast},
        {"wetness", m_now.wetness}, {"puddles", m_now.puddles}, {"snowCover", m_now.snowCover},
        {"accumulationScale", m_accumulationScale},
        {"transition", {{"active", blending}, {"seconds", m_blendSeconds}, {"elapsed", m_blendElapsed}}},
        {"target", {{"fog", m_target.fog}, {"rain", m_target.rain}, {"snowfall", m_target.snowfall},
                    {"wind", m_target.wind}, {"overcast", m_target.overcast}}},
        {"presets", names},
    };
}

}  // namespace Core
}  // namespace Phyxel
