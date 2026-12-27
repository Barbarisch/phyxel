#pragma once

// The engine-wide quality tier (docs/PerformanceTiers.md section 5 item 1, docs/LookQualityPlan.md P0).
//
// One setting -- moonshot / 30 / 60 / 120 / above -- and one table of knobs. Every effect reads its
// knobs from QualitySettings::instance().knobs(); nothing else decides how much an effect does.
//
//   value of a knob = its override if one is set, else the table's value for the current tier.
//
// Rules this file keeps (PerformanceTiers.md section 4, LookQualityPlan.md section 2):
//   * A knob changes cost and appearance, never an outcome (where things are, what collides, what a
//     game reads back). Do not add a knob that does.
//   * A knob is a function of the setting alone -- never of a chunk.
//   * G2: an effect's `enabled` knob is false in EVERY tier until its gate has passed. The pin is
//     QualitySettingsTest.EveryEffectIsOffInEveryTier; change it in the same commit as the table.
//   * `wired` says whether any code reads the knob yet. A knob with wired = false does nothing, and
//     the route says so instead of letting a caller believe it took effect.
//
// Main thread only (API commands are drained on the main thread, the renderer reads there too).
//
// Route: GET / POST /api/quality (both hosts, through QualitySettings::describe / apply).

#include <array>
#include <cstdint>
#include <string>

#include <nlohmann/json.hpp>

namespace Phyxel::Core {

enum class QualityTier : uint8_t { Moonshot = 0, T30, T60, T120, Above, Count };

// X(type, field, "json.name", lo, hi, moonshot, t30, t60, t120, above, "unit", "phase", wired, "doc")
// lo / hi clamp numeric knobs where a value enters (ignored for bool). Numbers marked "start" are
// the starting values LookQualityPlan.md names; they are tuned when the effect is measured.
#define PHX_QUALITY_KNOBS(X)                                                                                             \
    X(bool,  bloomEnabled,        "bloom.enabled",           0, 1,   true, true, true, true, true, "",     "P1",  true,  \
      "Bloom pyramid with the per-tap bound. Off = the pyramid is not drawn.")                                           \
    X(float, bloomIntensity,      "bloom.intensity",         0.0f, 2.0f, 0.08f, 0.08f, 0.08f, 0.08f, 0.08f, "x bloom image", "P1", true, \
      "How much of the bloom image is added before the tone map, when bloom.enabled.")                                   \
    X(bool,  exposureAuto,        "exposure.auto",           0, 1,   true, true, true, true, true, "",     "P1",  true,  \
      "Metered exposure. Off = the fixed manual exposure.")                                                              \
    X(bool,  tonemapDither,       "tonemap.dither",          0, 1,   true, true, true, true, true, "",     "P1",  true,  \
      "One output step of dither after the tone map.")                                                                   \
    X(bool,  taaEnabled,          "taa.enabled",             0, 1,   true, true, true, true, false, "",     "P2a", true,  \
      "Temporal resolve (jitter + history). Off = no jitter, no history.")                                               \
    X(float, taaSharpen,          "taa.sharpen",             0.0f, 1.0f, 0.2f, 0.2f, 0.2f, 0.2f, 0.2f, "strength", "P2a", true, \
      "Sharpening of the temporally resolved image (clamped to the neighbourhood, so no halos). Not in the reference: added because blown grass read soft.") \
    X(float, taaSharpenMoving,    "taa.sharpen_moving",      0.0f, 6.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, "strength per reactive share", "P2a", true, \
      "Extra sharpening where the resolve gave up history (wind-moved grass and leaves, untracked movers).") \
    X(int,   taaJitterCount,      "taa.jitter_count",        1, 64,  8,     8,     8,     8,     8,     "samples", "P2a", true,  \
      "Length of the Halton jitter sequence (the reference's 8).")                                                       \
    X(float, taaHistoryWeight,    "taa.history_weight",      0.0f, 0.95f, 0.92f, 0.92f, 0.92f, 0.92f, 0.92f, "share", "P2a", true, \
      "Most history a still, valid pixel keeps (the reference's 0.92, limit 0.95). Lower responds faster, smooths less.") \
    X(bool,  aoEnabled,           "ao.enabled",              0, 1,   true, true, true, false, false, "",     "P3a", true,  \
      "Occupancy-traced ambient occlusion inside phxAmbient.")                                                           \
    X(int,   aoRays,              "ao.rays",                 1, 16,  2,     2,     2,     2,     2,     "rays/pixel", "P3a", true,  \
      "Cosine-weighted rays per half-resolution pixel (start: 2).")                                                      \
    X(float, aoReach,             "ao.reach",                0.25f, 8.0f, 2.4f, 2.4f, 2.4f, 2.4f, 2.4f, "world units (m)", "P3a", true,  \
      "Occlusion ray reach (start: 2.4).")                                                                               \
    X(bool,  lightsTiled,         "lights.tiled",            0, 1,   true, false, false, false, false, "",     "P3b", true,  \
      "Per-tile light lists: receivers skip lights that cannot reach their screen tile. Off = every uploaded light.")                                        \
    X(int,   lightsExtraMax,      "lights.extra_max",        0, 64,  64,    64,    64,    64,    64,    "lights", "P3b", true,  \
      "Point lights past the 32 slots that tiled receivers may use (needs lights.tiled).") \
    X(bool,  lightsDimSampling,   "lights.dim_sampling",     0, 1,   true, false, false, false, false, "",     "P3b", true,  \
      "A light dimmer than 4 display steps at a fragment is shadow-traced only some frames (averaged by the temporal resolve).") \
    X(bool,  lightsSoftShadows,   "lights.soft_shadows",     0, 1,   true, false, false, false, false, "",     "P3c", true,  \
      "Jittered emitter-extent visibility for every light. Off = the two-endpoint filter on one light.")                 \
    X(bool,  ambientFarCascade,   "ambient.far_cascade",     0, 1,   true, false, false, false, false, "",     "P6",  true,  \
      "A second ambient probe grid at twice the spacing: ambient past 48 u, and near rays that leave their reach read it.") \
    X(bool,  ambientRays36,       "ambient.rays_36",         0, 1,   true, false, false, false, false, "",     "P6",  true,  \
      "36 probe ray directions per refresh at half the refresh rate (the cost of 18): small openings are found more steadily.") \
    X(bool,  ambientEditRefresh,  "ambient.edit_refresh",    0, 1,   true, true, false, false, false, "",     "P6",  true,  \
      "After a world edit, the probes around it are re-traced every frame for a short while.")                           \
    X(bool,  weatherEnabled,      "weather.enabled",         0, 1,   false, false, false, false, false, "",     "P7",  true,  \
      "Weather on surfaces and in the air. Off = no cover map, no rain pass, surfaces untouched.")                        \
    X(float, weatherWetness,      "weather.wetness",         0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, "0..1", "P7", true, \
      "How wet exposed surfaces are (darker, glossier). Under cover they take 15% of it.")                               \
    X(float, weatherPuddles,      "weather.puddles",         0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, "0..1", "P7", true, \
      "How much of exposed flat ground is standing water.")                                                              \
    X(float, weatherSnow,         "weather.snow",            0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, "0..1", "P7", true, \
      "Snow cover on exposed tops (and on sides above 0.55).")                                                           \
    X(float, weatherRain,         "weather.rain",            0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, "0..1", "P7", true, \
      "Falling rain, light to heavy.")                                                                                   \
    X(bool,  fogEnabled,          "fog.enabled",             0, 1,   false, false, false, false, false, "",     "P4a", true,  \
      "Height fog composited over the whole scene by one pass. Off = the pass is not drawn.")                            \
    X(float, fogDensity,          "fog.density",             0.0f, 1.0f, 0.01f, 0.01f, 0.01f, 0.01f, 0.01f, "extinction per m", "P4a", true, \
      "Fog extinction at or below fog.height (the reference's 0.03, a misty scene).")                                    \
    X(float, fogHeight,           "fog.height",              -1000.0f, 4000.0f, 16.0f, 16.0f, 16.0f, 16.0f, 16.0f, "world y", "P4a", true, \
      "World height below which the fog is uniform (the reference's 0; here sea level, y 16).")                          \
    X(float, fogFalloff,          "fog.falloff",             0.0f, 4.0f, 0.2f, 0.2f, 0.2f, 0.2f, 0.2f, "per m", "P4a", true, \
      "How fast the fog thins above fog.height (the reference's 0.2).")                                                  \
    X(float, fogAnisotropy,       "fog.anisotropy",          -0.95f, 0.95f, 0.6f, 0.6f, 0.6f, 0.6f, 0.6f, "g", "P4a", true, \
      "Forward scattering of sunlight in the fog (the reference's 0.6).")                                                \
    X(float, fogDistance,         "fog.distance",            1.0f, 5000.0f, 60.0f, 60.0f, 60.0f, 60.0f, 60.0f, "m", "P4a", true, \
      "Fog stops thickening past this distance (the reference's 60).")                                                   \
    X(float, fogAmbient,          "fog.ambient",             0.0f, 8.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, "x", "P4a", true, \
      "How much of the sky ambient the fog itself glows with (the reference's 1).")                                      \
    X(bool,  shaftsEnabled,       "shafts.enabled",          0, 1,   true, true, false, false, false, "",     "P4b", true,  \
      "Sun shafts from the shadow maps.")                                                                                \
    X(bool,  localGlow,           "shafts.local_glow",       0, 1,   true, true, false, false, false, "",     "P4c", true,  \
      "In-scatter around local lights.")                                                                                 \
    X(bool,  reflectEnvironment,  "reflect.environment",     0, 1,   true, false, false, false, false, "",     "P5a", true,  \
      "Sky radiance along the reflected ray for glossy and metal surfaces.")                                             \
    X(bool,  reflectScreen,       "reflect.screen",          0, 1,   true, false, false, false, false, "",     "P5b", true,  \
      "Screen-space reflections.")                                                                                       \
    X(float, reflectRoughnessMax, "reflect.roughness_max",   0.0f, 1.0f, 0.6f, 0.6f, 0.6f, 0.6f, 0.6f, "roughness", "P5b", true,  \
      "Surfaces rougher than this are not traced (start: 0.4).")                                                         \
    X(bool,  reflectFallback,     "reflect.fallback",        0, 1,   true, false, false, false, false, "",     "P5c", true,  \
      "Occupancy-traced reflection where the screen misses.")                                                             \
    X(bool,  motionBlurEnabled,   "motion_blur.enabled",     0, 1,   false, false, false, false, false, "",     "extra", true,  \
      "Camera motion blur in the tone-map pass (the reference's motion_blur.wgsl); off by default, as the reference ships it.") \
    X(float, motionBlurShutter,   "motion_blur.shutter",     0.0f, 1.0f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f, "share of frame", "extra", true, \
      "Share of the frame the shutter stays open.") \
    X(bool,  dofEnabled,          "dof.enabled",             0, 1,   false, false, false, false, false, "",     "extra", true,  \
      "Depth of field in the tone-map pass (the reference's dof shaders); off by default, as the reference ships it.") \
    X(float, dofFocusDistance,    "dof.focus_distance",      0.0f, 1000.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, "m (0 = auto)", "extra", true, \
      "Focus distance; 0 focuses on what the middle of the view sees.") \
    X(float, dofAperture,         "dof.aperture",            0.0f, 0.5f, 0.02f, 0.02f, 0.02f, 0.02f, 0.02f, "m", "extra", true, \
      "Lens aperture; larger blurs more.") \
    X(bool,  cloudsEnabled,       "clouds.enabled",          0, 1,   true, true, true, false, false, "",     "P8",  true,  \
      "Volumetric clouds marched at half resolution. Off = the pass is not drawn; an overcast sky is a flat grey instead.") \
    X(float, cloudsCoverage,      "clouds.coverage",         0.0f, 1.0f, 0.45f, 0.45f, 0.45f, 0.45f, 0.45f, "0..1", "P8", true, \
      "Cloud cover when the world has set no weather (the reference's 0.45). With weather, cover follows its overcast value.") \
    X(int,   cloudsSteps,         "clouds.steps",            8, 128, 96,    64,    48,    48,    48,    "steps", "P8", true,  \
      "Most march steps per ray, at the horizon (the reference's 96); half as many straight up.")                         \
    X(int,   cloudsLightSteps,    "clouds.light_steps",      1, 8,   6,     6,     6,     6,     6,     "steps", "P8", true,  \
      "Steps toward the key light per lit sample (the reference's 6).")                                                   \
    X(float, cloudsSunScale,      "clouds.sun_scale",        0.0f, 64.0f, 2.0f, 2.0f, 2.0f, 2.0f, 2.0f, "x", "P8", true,  \
      "Key light on the clouds (the reference's 2).")                                                                     \
    X(float, cloudsAmbientScale,  "clouds.ambient_scale",    0.0f, 8.0f, 0.7f, 0.7f, 0.7f, 0.7f, 0.7f, "x", "P8", true,   \
      "Sky ambient on the clouds (the reference's 0.7).")

struct QualityKnobs {
#define PHX_Q_FIELD(type, field, name, lo, hi, m, a, b, c, d, unit, phase, wired, doc) type field = m;
    PHX_QUALITY_KNOBS(PHX_Q_FIELD)
#undef PHX_Q_FIELD
};

class QualitySettings {
public:
    // The tier a fresh engine runs: "60", the standard tier of PerformanceTiers.md section 2.
    static constexpr QualityTier kDefaultTier = QualityTier::T60;

    static QualitySettings& instance();

    QualityTier tier() const { return m_tier; }
    // Resolved values: the tier's column with the overrides laid over it.
    const QualityKnobs& knobs() const { return m_resolved; }

    void setTier(QualityTier t);
    // Back to kDefaultTier with no overrides.
    void reset();

    // GET /api/quality: {tier, default_tier, tiers[], overrides{}, knobs{name: {value, source,
    // tier_value, type, unit, phase, wired, doc, min?, max?}}}.
    nlohmann::json describe() const;

    // POST /api/quality {"tier": "moonshot|30|60|120|above", "overrides": {name: value | null},
    // "clear_overrides": bool}. Every field optional (omitted = unchanged); a null override value
    // clears that override. All-or-nothing: an unknown tier, unknown knob, or a value of the wrong
    // type refuses the whole request ({"error", "applied": false} plus the unchanged state). A
    // numeric value outside [min, max] is clamped and its name listed in "clamped". Order within one
    // request: clear_overrides, then tier, then overrides. Returns describe() plus "applied": true.
    nlohmann::json apply(const nlohmann::json& params);

    // The table itself, for tests and for tier tables in docs.
    static QualityKnobs tierValues(QualityTier t);
    static const char* tierName(QualityTier t);
    static bool parseTier(const std::string& s, QualityTier& out);

    static constexpr int kKnobCount = 0
#define PHX_Q_COUNT(...) +1
        PHX_QUALITY_KNOBS(PHX_Q_COUNT)
#undef PHX_Q_COUNT
        ;

private:
    QualitySettings() { resolve(); }
    void resolve();

    QualityTier m_tier = kDefaultTier;
    std::array<bool, kKnobCount> m_hasOverride{};
    std::array<double, kKnobCount> m_override{};
    QualityKnobs m_resolved;
};

}  // namespace Phyxel::Core
