#include "graphics/CelestialBody.h"

#include "graphics/Atmosphere.h"

#include <algorithm>
#include <cmath>

#include <glm/gtc/constants.hpp>

namespace Phyxel {
namespace Graphics {

namespace {

/// Place a body on its orbit. The base swing matches DayNightCycle's original sun so a
/// period-1 body with zero offset and zero tilt is EXACTLY the sun the engine always had:
///   hourAngle = (t/24)*2pi - pi/2, and the sun rides (-cos*0.7, -sin, -cos*0.3) as a travel
///   direction, i.e. (cos*0.7, sin, cos*0.3) pointing TOWARD it.
/// Period and phase offset advance that angle; plane tilt rotates the resulting arc about the axis
/// the sun travels along, so a tilted body crosses the sky at a different angle rather than sliding
/// along the same rail.
glm::vec3 orbitDirection(const CelestialBody& b, float timeOfDayHours, int dayNumber, float latitudeRad) {
    const float twoPi = glm::two_pi<float>();
    // Continuous time in DAYS, so a period other than 1.0 drifts across days instead of resetting
    // at midnight — which is exactly what makes a moon's phase advance.
    const float days = static_cast<float>(dayNumber) + timeOfDayHours / 24.0f;
    const float turns = (b.periodDays > 1e-6f) ? (days / b.periodDays) : days;
    const float hourAngle = turns * twoPi - glm::half_pi<float>() - twoPi * b.phaseOffset;

    glm::vec3 dir = skyArcDirection(hourAngle, latitudeRad);

    if (std::fabs(b.planeTilt) > 1e-6f) {
        // Rotate about the horizontal axis the base arc runs along, so the tilt opens the arc out of
        // the sun's plane rather than just spinning it in place.
        const glm::vec3 axis = glm::normalize(glm::vec3(0.3f, 0.0f, -0.7f));
        const float ct = std::cos(b.planeTilt), st = std::sin(b.planeTilt);
        dir = dir * ct + glm::cross(axis, dir) * st + axis * glm::dot(axis, dir) * (1.0f - ct);
        dir = glm::normalize(dir);
    }
    return dir;
}

float luma(const glm::vec3& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }

}  // namespace

SkyBodies SkyBodies::defaultSky() {
    SkyBodies s;

    CelestialBody sun;
    sun.name = "sun";
    sun.angularRadius = Atmosphere::kSunAngularRadius;
    sun.discBrightness = 24.0f;
    sun.tint = glm::vec3(1.0f);
    sun.emissive = true;
    sun.periodDays = 1.0f;
    sun.phaseOffset = 0.0f;
    s.bodies.push_back(sun);

    CelestialBody moon;
    moon.name = "moon";
    moon.angularRadius = Atmosphere::kMoonAngularRadius;
    moon.discBrightness = 2.2f;
    moon.tint = Atmosphere::kMoonlightTint;
    moon.emissive = false;
    moon.litBy = 0;
    moon.albedo = Atmosphere::kMoonAlbedo;
    moon.lightScale = Atmosphere::kMoonlightScale;
    // Shares the sun's period, so its phase offset IS its lunar phase and it advances across days
    // only because dayNumber advances. A period of exactly 1 would freeze the phase, so the moon
    // runs very slightly slow — one full synodic cycle per LUNAR_CYCLE_DAYS.
    constexpr float kLunarCycleDays = 28.0f;
    moon.periodDays = kLunarCycleDays / (kLunarCycleDays - 1.0f);
    // Half a turn behind the sun = FULL on day 0: it rises as the sun sets on a new world's first
    // night. 0.0 started every world at NEW moon - an unlit disc with the sun, invisible for the
    // first several nights of every game (Ravenmere G-164: "i dont see a sun" / no moon either).
    moon.phaseOffset = 0.5f;
    s.bodies.push_back(moon);

    return s;
}

void SkyBodies::update(float timeOfDayHours, int dayNumber, float altitudeM) {
    const size_t n = bodies.size();
    directions.assign(n, glm::vec3(0.0f, 1.0f, 0.0f));
    lightColors.assign(n, glm::vec3(0.0f));
    litFractions.assign(n, 1.0f);

    for (size_t i = 0; i < n; ++i) {
        directions[i] = orbitDirection(bodies[i], timeOfDayHours, dayNumber, glm::radians(latitudeDeg));
    }

    for (size_t i = 0; i < n; ++i) {
        const CelestialBody& b = bodies[i];

        if (b.emissive) {
            litFractions[i] = 1.0f;
            if (b.castsLight) {
                lightColors[i] = Atmosphere::sunlightColor(directions[i], altitudeM)
                               * b.tint * b.lightScale;
            }
            continue;
        }

        // Reflective: the phase falls out of the ANGLE to whatever lights it. No phase parameter,
        // so the drawn terminator and the light delivered can never disagree with the sky positions.
        int src = b.litBy;
        if (src < 0 || src >= static_cast<int>(n)) {
            src = -1;
            for (size_t j = 0; j < n; ++j) {
                if (bodies[j].emissive) { src = static_cast<int>(j); break; }
            }
        }
        if (src < 0) { litFractions[i] = 0.0f; continue; }

        const float cosSep = glm::clamp(glm::dot(directions[i], directions[src]), -1.0f, 1.0f);
        // Facing the same way as its light source = new (dark); opposite = full.
        const float lit = 0.5f * (1.0f - cosSep);
        litFractions[i] = lit;

        if (b.castsLight && lit > 0.0f) {
            // ⚠️ The light falling on a reflective body is sunlight IN SPACE — top-of-atmosphere
            // irradiance — NOT sunlightColor(), which is what survives the trip down to the viewer.
            // Using the latter zeroes the moon precisely at night, when the sun is below OUR horizon
            // but is still perfectly well illuminating the moon. (Caught by
            // DominantLightIsTheSunByDayAndTheMoonAtNight: a full moon at midnight went black.)
            // Only the reflected light's own trip down through the atmosphere is attenuated, via
            // this body's transmittance.
            const glm::vec3 incident = Atmosphere::kSolarIrradiance
                                     * bodies[src].tint * bodies[src].lightScale;
            lightColors[i] = incident * b.albedo * lit * b.lightScale * b.tint
                           * Atmosphere::transmittanceToSun(directions[i], altitudeM);
        }
    }
}

namespace {

glm::vec3 readVec3(const nlohmann::json& j, const char* key, const glm::vec3& fallback) {
    if (!j.contains(key)) return fallback;
    const auto& a = j.at(key);
    if (a.is_array() && a.size() >= 3) {
        return glm::vec3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>());
    }
    return fallback;
}

}  // namespace

glm::vec3 skyArcDirection(float hourAngle, float latitudeRad) {
    const float s = std::sin(hourAngle);
    const float c = std::cos(hourAngle);
    glm::vec3 dir = glm::normalize(glm::vec3(c * 0.7f, s, c * 0.3f));
    if (std::fabs(latitudeRad) > 1e-6f) {
        // Rodrigues about the rise-set axis e. Rotating +up by +angle tips it toward e x up, which is
        // mostly +Z (north); a northern observer's sun culminates in the SOUTH, hence -latitude.
        const glm::vec3 e = glm::normalize(glm::vec3(0.7f, 0.0f, 0.3f));
        const float ct = std::cos(-latitudeRad), st = std::sin(-latitudeRad);
        dir = dir * ct + glm::cross(e, dir) * st + e * glm::dot(e, dir) * (1.0f - ct);
        dir = glm::normalize(dir);
    }
    return dir;
}

glm::vec3 SkyBodies::moonlessNightFill(const glm::vec3& toSun) {
    static const glm::vec3 fill = [] {
        SkyBodies ref = defaultSky();
        ref.update(0.0f, 0);   // midnight, day 0: the default moon is full and high
        glm::vec3 moon(0.0f);
        for (size_t i = 0; i < ref.bodies.size(); ++i)
            if (!ref.bodies[i].emissive) { moon = ref.lightColors[i]; break; }
        return moon * kMoonSkyShare * kMoonlessNightShare;
    }();
    const float s6 = std::sin(glm::radians(6.0f));
    const float night = 1.0f - glm::smoothstep(-s6, s6, glm::normalize(toSun).y);
    return fill * night;
}

SkyBodies SkyBodies::fromJson(const nlohmann::json& j) {
    // A world with no sun is never what was meant, so anything missing or empty falls back to the
    // default sun+moon rather than to an empty sky.
    // The sky-wide knobs apply on their own, with or without a body list (2026-09-26: a lone
    // {"latitudeDeg": 10} used to fall through to the default sky and be ignored).
    auto applySkyWide = [&j](SkyBodies& s, const std::vector<bool>& explicitPeriod) {
        if (!j.is_object()) return;
        if (j.contains("latitudeDeg") && j.at("latitudeDeg").is_number())
            s.latitudeDeg = glm::clamp(j.at("latitudeDeg").get<float>(), -89.0f, 89.0f);
        // N >= 2: the period is N / (N - 1) days, which a 1-day cycle would divide by zero.
        if (j.contains("lunarCycleDays") && j.at("lunarCycleDays").is_number()) {
            const float n = j.at("lunarCycleDays").get<float>();
            if (n >= 2.0f && n <= 100000.0f) s.lunarCycleDays = n;
        }
        // Negative light is not a thing; 0 = physically black moonless nights.
        if (j.contains("nightFill") && j.at("nightFill").is_number()) {
            const float f = j.at("nightFill").get<float>();
            if (f >= 0.0f && f <= 100.0f) s.nightFill = f;
        }
        if (j.contains("mode") && j.at("mode").is_string()) {
            s.fullSphereSpace = j.at("mode").get<std::string>() == "space";
            s.lightsWorld = s.fullSphereSpace ? false : true;
        }
        if (j.contains("lightsWorld") && j.at("lightsWorld").is_boolean())
            s.lightsWorld = j.at("lightsWorld").get<bool>();
        if (j.contains("exposure") && j.at("exposure").is_number()) {
            const float e = j.at("exposure").get<float>();
            if (e >= 0.05f && e <= 64.0f) s.exposure = e;
        }
        if (j.contains("tonemapCurve") && j.at("tonemapCurve").is_number_integer()) {
            const int c = j.at("tonemapCurve").get<int>();
            if (c == 0 || c == 1) s.tonemapCurve = c;
        }
        const float period = s.lunarCycleDays / (s.lunarCycleDays - 1.0f);
        for (size_t i = 0; i < s.bodies.size(); ++i)
            if (!s.bodies[i].emissive && !(i < explicitPeriod.size() && explicitPeriod[i]))
                s.bodies[i].periodDays = period;
    };

    if (!j.is_object() || !j.contains("bodies") || !j.at("bodies").is_array() ||
        j.at("bodies").empty()) {
        SkyBodies s = defaultSky();
        applySkyWide(s, {});
        return s;
    }

    // A body named like one of the default sky's ("sun", "moon") starts FROM that body, so a game
    // changes one field without restating the rest; any other name starts from a bare star
    // (CelestialBody's defaults), as before.
    const SkyBodies defaults = defaultSky();
    SkyBodies s;
    std::vector<bool> explicitPeriod;
    for (const auto& e : j.at("bodies")) {
        if (!e.is_object()) continue;
        const std::string name = e.value("name", CelestialBody{}.name);
        CelestialBody proto{};
        bool fromDefault = false;
        for (const auto& d : defaults.bodies)
            if (d.name == name) { proto = d; fromDefault = true; break; }
        CelestialBody b = proto;
        b.name = name;
        // Authored as an angular DIAMETER in DEGREES; stored as a radius in radians.
        if (e.contains("angularDiameterDeg")) {
            b.angularRadius = glm::radians(e.at("angularDiameterDeg").get<float>()) * 0.5f;
        }
        if (e.contains("tint")) b.tint = readVec3(e, "tint", proto.tint);
        b.emissive       = e.value("emissive", proto.emissive);
        // The disc-brightness default depends on what KIND of body this is. CelestialBody's own
        // default (24) is a STAR's value; applying it to a moon drives every channel far past 1.0,
        // so the tone map clips the disc to white and the body's tint is lost entirely — a rust-red
        // moon rendered as a white one. Reflective bodies default to the moon's 2.2 instead.
        constexpr float kReflectiveDiscBrightness = 2.2f;
        b.discBrightness = e.value("discBrightness",
                                   fromDefault ? proto.discBrightness
                                   : (b.emissive ? proto.discBrightness : kReflectiveDiscBrightness));
        b.litBy          = e.value("litBy", proto.litBy);
        b.albedo         = e.value("albedo", proto.albedo);
        b.lightScale     = e.value("lightScale", proto.lightScale);
        b.castsLight     = e.value("castsLight", proto.castsLight);
        b.periodDays     = e.value("periodDays", proto.periodDays);
        b.phaseOffset    = e.value("phaseOffset", proto.phaseOffset);
        if (e.contains("planeTiltDeg")) {
            b.planeTilt = glm::radians(e.at("planeTiltDeg").get<float>());
        }
        s.bodies.push_back(b);
        explicitPeriod.push_back(e.contains("periodDays"));
    }
    if (s.bodies.empty()) {
        s = defaultSky();
        explicitPeriod.clear();
    }
    applySkyWide(s, explicitPeriod);
    return s;
}

nlohmann::json SkyBodies::toJson() const {
    nlohmann::json arr = nlohmann::json::array();
    for (const auto& b : bodies) {
        arr.push_back({
            {"name", b.name},
            {"angularDiameterDeg", glm::degrees(b.angularRadius * 2.0f)},
            {"discBrightness", b.discBrightness},
            {"tint", {b.tint.x, b.tint.y, b.tint.z}},
            {"emissive", b.emissive},
            {"litBy", b.litBy},
            {"albedo", b.albedo},
            {"lightScale", b.lightScale},
            {"castsLight", b.castsLight},
            {"periodDays", b.periodDays},
            {"phaseOffset", b.phaseOffset},
            {"planeTiltDeg", glm::degrees(b.planeTilt)},
        });
    }
    return nlohmann::json{{"bodies", arr}, {"latitudeDeg", latitudeDeg},
                          {"lunarCycleDays", lunarCycleDays}, {"nightFill", nightFill},
                          {"mode", fullSphereSpace ? "space" : "atmosphere"},
                          {"lightsWorld", lightsWorld}, {"exposure", exposure},
                          {"tonemapCurve", tonemapCurve}};
}

void SkyBodies::scaleAllSizes(float scale) {
    if (!(scale > 0.0f)) return;
    for (auto& b : bodies) b.angularRadius *= scale;
}

int SkyBodies::dominantLightIndex() const {
    int best = -1;
    float bestLuma = 0.0f;
    for (size_t i = 0; i < lightColors.size(); ++i) {
        if (i < directions.size() && directions[i].y <= 0.0f) continue;   // below the horizon
        const float l = luma(lightColors[i]);
        if (l > bestLuma) { bestLuma = l; best = static_cast<int>(i); }
    }
    return best;
}

}  // namespace Graphics
}  // namespace Phyxel
