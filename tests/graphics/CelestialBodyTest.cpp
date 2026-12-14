// CelestialBodyTest.cpp — does the data-driven sky behave like a sky?
//
// The point of the body list is that "two moons" or "a binary sun" becomes configuration rather than
// code. These tests pin the properties that has to preserve: the default two-body sky must behave
// exactly like the hardcoded sun+moon it replaces, phases must fall out of GEOMETRY rather than a
// parameter, and only one body may ever own the shadow cascades.

#include <gtest/gtest.h>

#include "graphics/CelestialBody.h"
#include "graphics/Atmosphere.h"
#include "graphics/DayNightCycle.h"

#include <cmath>

using namespace Phyxel::Graphics;

namespace {
float luma(const glm::vec3& c) { return 0.2126f * c.r + 0.7152f * c.g + 0.0722f * c.b; }
float elevationDeg(const glm::vec3& d) { return glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f))); }
}  // namespace

// ── The default sky must not change how the engine looks ─────────────────────────────────────────

TEST(CelestialBody, DefaultSkyIsASunAndAMoon) {
    const SkyBodies s = SkyBodies::defaultSky();
    ASSERT_EQ(s.bodies.size(), 2u);
    EXPECT_TRUE(s.bodies[0].emissive) << "the first body should be the star";
    EXPECT_FALSE(s.bodies[1].emissive) << "the second should be lit by it";
    EXPECT_EQ(s.bodies[1].litBy, 0);
}

// The sun must be overhead at noon and below the horizon at midnight — the single most basic thing a
// sky can get wrong, and the thing a refactor of the orbit math would break first.
TEST(CelestialBody, SunIsUpAtNoonAndDownAtMidnight) {
    SkyBodies s = SkyBodies::defaultSky();

    s.update(12.0f, 0);
    EXPECT_GT(elevationDeg(s.directions[0]), 30.0f) << "the sun should be high at noon";
    EXPECT_GT(luma(s.lightColors[0]), 0.5f) << "and delivering strong light";

    s.update(0.0f, 0);
    EXPECT_LT(elevationDeg(s.directions[0]), -30.0f) << "and well below the horizon at midnight";
    EXPECT_LT(luma(s.lightColors[0]), 1e-6f) << "delivering none";
}

// ── Phases come from geometry, not a parameter ───────────────────────────────────────────────────

// Over a lunar cycle the moon must pass through new and full, and the illuminated fraction must be
// the angle to its light source — never a number someone set.
TEST(CelestialBody, MoonPhaseFollowsItsAngleToTheSun) {
    SkyBodies s = SkyBodies::defaultSky();
    float minLit = 2.0f, maxLit = -1.0f;
    for (int day = 0; day < 28; ++day) {
        s.update(0.0f, day);
        const float lit = s.litFractions[1];
        // The defining relationship: lit fraction IS (1 - cos(separation)) / 2.
        const float cosSep = glm::dot(s.directions[1], s.directions[0]);
        EXPECT_NEAR(lit, 0.5f * (1.0f - cosSep), 1e-4f) << "day " << day;
        minLit = std::min(minLit, lit);
        maxLit = std::max(maxLit, lit);
    }
    EXPECT_LT(minLit, 0.05f) << "the cycle should reach new moon";
    EXPECT_GT(maxLit, 0.95f) << "and full moon";
}

// A new moon delivers nothing however high it sits. This is what makes the phase mechanically real
// rather than decorative.
TEST(CelestialBody, NewMoonGivesNoLight) {
    SkyBodies s = SkyBodies::defaultSky();
    // Day 14 midnight: the default moon starts FULL (G-164), so half a cycle later it is new.
    s.update(0.0f, 14);
    ASSERT_LT(s.litFractions[1], 0.05f) << "test premise: this should be a new moon";
    EXPECT_LT(luma(s.lightColors[1]), 1e-7f);
}

// ── Configuration, not code: the cases the whole refactor exists for ─────────────────────────────

// TWO MOONS on different orbits must sit in different places. If plane tilt and period did nothing,
// extra bodies would just stack on top of each other and the feature would be pointless.
TEST(CelestialBody, TwoMoonsOnDifferentOrbitsSeparate) {
    SkyBodies s = SkyBodies::defaultSky();
    CelestialBody second = s.bodies[1];
    second.name = "second_moon";
    second.periodDays = 0.6f;          // a fast inner moon
    second.phaseOffset = 0.3f;
    second.planeTilt = 0.5f;           // ~29 degrees out of the sun's plane
    s.bodies.push_back(second);

    bool everApart = false;
    for (int day = 0; day < 8; ++day) {
        for (float h : {0.0f, 6.0f, 12.0f, 18.0f}) {
            s.update(h, day);
            const float cosSep = glm::dot(s.directions[1], s.directions[2]);
            if (cosSep < 0.9f) everApart = true;   // more than ~26 degrees apart
        }
    }
    EXPECT_TRUE(everApart) << "two moons with different periods, offsets and tilts never separated — "
                              "the orbit parameters are not doing anything";
}

// A SECOND SUN must light the world, which is the thing that would look wrong if extra bodies were
// visual-only.
TEST(CelestialBody, SecondSunContributesLight) {
    SkyBodies s = SkyBodies::defaultSky();
    CelestialBody companion;
    companion.name = "companion";
    companion.emissive = true;
    companion.periodDays = 1.0f;
    companion.phaseOffset = 0.15f;     // trails the primary, so both are up together for a while
    companion.tint = glm::vec3(1.0f, 0.7f, 0.5f);
    s.bodies.push_back(companion);

    s.update(12.0f, 0);
    ASSERT_GT(elevationDeg(s.directions[2]), 0.0f) << "test premise: the companion is above the horizon";
    EXPECT_GT(luma(s.lightColors[2]), 0.0f) << "a second sun above the horizon must light the world";
    EXPECT_GT(s.lightColors[2].r, s.lightColors[2].b) << "and carry its own tint";
}

// castsLight=false is the escape hatch for a purely decorative body.
TEST(CelestialBody, DecorativeBodyGivesNoLight) {
    SkyBodies s = SkyBodies::defaultSky();
    CelestialBody deco;
    deco.emissive = true;
    deco.castsLight = false;
    deco.phaseOffset = 0.15f;
    s.bodies.push_back(deco);
    s.update(12.0f, 0);
    EXPECT_LT(luma(s.lightColors[2]), 1e-9f);
}

// ── Only one body owns the shadow cascades ───────────────────────────────────────────────────────

// The cascades are fitted to a single direction, so the dominant-light rule is load-bearing: the
// brightest body currently UP wins, and it must be the sun by day and the moon by night.
TEST(CelestialBody, DominantLightIsTheSunByDayAndTheMoonAtNight) {
    SkyBodies s = SkyBodies::defaultSky();

    s.update(12.0f, 0);
    EXPECT_EQ(s.dominantLightIndex(), 0) << "the sun should own the cascades at noon";

    // Day 0 puts the moon opposite the sun (full, G-164), so at midnight it is high and the sun is not.
    s.update(0.0f, 0);
    const int dom = s.dominantLightIndex();
    ASSERT_GE(dom, 0) << "a full moon at midnight should be lighting the world";
    EXPECT_EQ(dom, 1) << "the moon should own the cascades when the sun is down";
}

// With nothing above the horizon there is no shadow caster, and the caller must be told so rather
// than handed a body that would fit the cascades to a light below the ground.
TEST(CelestialBody, NoDominantLightOnAMoonlessNight) {
    SkyBodies s = SkyBodies::defaultSky();
    s.update(0.0f, 14);  // new moon at midnight (day 14 since G-164): sun down, moon down and dark
    EXPECT_EQ(s.dominantLightIndex(), -1);
}

// A body below the horizon may never be chosen, whatever its nominal brightness.
TEST(CelestialBody, DominantLightIgnoresBodiesBelowTheHorizon) {
    SkyBodies s = SkyBodies::defaultSky();
    s.update(0.0f, 0);
    const int dom = s.dominantLightIndex();
    if (dom >= 0) {
        EXPECT_GT(s.directions[dom].y, 0.0f) << "the chosen shadow caster is below the horizon";
    }
}


// ── Configuration round-trip ─────────────────────────────────────────────────────────────────────

// Size is authored as an angular DIAMETER IN DEGREES because radians are unreadable in a config
// file. The conversion is the thing most likely to be silently wrong, so it is pinned by value.
TEST(CelestialBody, SizeIsAuthoredInDegreesOfDiameter) {
    const nlohmann::json j = {{"bodies", {{{"name", "big"}, {"angularDiameterDeg", 10.0}}}}};
    const SkyBodies s = SkyBodies::fromJson(j);
    ASSERT_EQ(s.bodies.size(), 1u);
    EXPECT_NEAR(s.bodies[0].angularRadius, glm::radians(5.0f), 1e-6f)
        << "a 10 degree DIAMETER must become a 5 degree RADIUS in radians";
}

// A world with no sun is never what was meant, so bad or empty input falls back rather than
// producing a black sky with nothing in it.
TEST(CelestialBody, MissingOrEmptyConfigFallsBackToTheDefaultSky) {
    EXPECT_EQ(SkyBodies::fromJson(nlohmann::json::object()).bodies.size(), 2u);
    EXPECT_EQ(SkyBodies::fromJson({{"bodies", nlohmann::json::array()}}).bodies.size(), 2u);
    EXPECT_EQ(SkyBodies::fromJson("not an object").bodies.size(), 2u);
}

TEST(CelestialBody, SpaceModeIsFullSphereAndVisualOnlyByDefault) {
    const SkyBodies space = SkyBodies::fromJson({{"mode", "space"}});
    EXPECT_TRUE(space.fullSphereSpace);
    EXPECT_FALSE(space.lightsWorld)
        << "a star backdrop must not silently relight an authored interior";

    const SkyBodies lit = SkyBodies::fromJson({{"mode", "space"}, {"lightsWorld", true}});
    EXPECT_TRUE(lit.fullSphereSpace);
    EXPECT_TRUE(lit.lightsWorld);
    EXPECT_EQ(SkyBodies::fromJson(space.toJson()).toJson().at("mode"), "space");

    const SkyBodies graded = SkyBodies::fromJson({{"exposure", 10.0f}, {"tonemapCurve", 0}});
    EXPECT_FLOAT_EQ(graded.exposure, 10.0f);
    EXPECT_EQ(graded.tonemapCurve, 0);
}

// Round-tripping must preserve every field, or a game.json written back out would quietly drift.
TEST(CelestialBody, ConfigRoundTripsThroughJson) {
    SkyBodies original = SkyBodies::defaultSky();
    CelestialBody extra;
    extra.name = "second_moon";
    extra.emissive = false;
    extra.litBy = 0;
    extra.periodDays = 0.6f;
    extra.phaseOffset = 0.3f;
    extra.planeTilt = glm::radians(25.0f);
    extra.tint = glm::vec3(1.0f, 0.8f, 0.7f);
    original.bodies.push_back(extra);
    original.fullSphereSpace = true;
    original.lightsWorld = false;

    const SkyBodies back = SkyBodies::fromJson(original.toJson());
    ASSERT_EQ(back.bodies.size(), original.bodies.size());
    EXPECT_EQ(back.fullSphereSpace, original.fullSphereSpace);
    EXPECT_EQ(back.lightsWorld, original.lightsWorld);
    for (size_t i = 0; i < back.bodies.size(); ++i) {
        const auto& a = original.bodies[i];
        const auto& b = back.bodies[i];
        EXPECT_EQ(b.name, a.name);
        EXPECT_NEAR(b.angularRadius, a.angularRadius, 1e-6f) << "body " << i;
        EXPECT_EQ(b.emissive, a.emissive) << "body " << i;
        EXPECT_EQ(b.litBy, a.litBy) << "body " << i;
        EXPECT_NEAR(b.periodDays, a.periodDays, 1e-5f) << "body " << i;
        EXPECT_NEAR(b.phaseOffset, a.phaseOffset, 1e-5f) << "body " << i;
        EXPECT_NEAR(b.planeTilt, a.planeTilt, 1e-5f) << "body " << i;
        EXPECT_NEAR(b.tint.g, a.tint.g, 1e-5f) << "body " << i;
    }
}

// The one-knob answer to "make them bigger" must not disturb anything else.
TEST(CelestialBody, ScaleAllSizesOnlyChangesSize) {
    SkyBodies s = SkyBodies::defaultSky();
    const float r0 = s.bodies[0].angularRadius;
    const float r1 = s.bodies[1].angularRadius;
    const float period = s.bodies[1].periodDays;
    s.scaleAllSizes(3.0f);
    EXPECT_NEAR(s.bodies[0].angularRadius, r0 * 3.0f, 1e-7f);
    EXPECT_NEAR(s.bodies[1].angularRadius, r1 * 3.0f, 1e-7f);
    EXPECT_NEAR(s.bodies[1].periodDays, period, 1e-7f) << "scaling size must not touch the orbit";
    s.scaleAllSizes(0.0f);   // rejected, not applied
    EXPECT_NEAR(s.bodies[0].angularRadius, r0 * 3.0f, 1e-7f);
}


// G-164: a new world's moon is VISIBLE on its first night - full, and above the horizon late in
// the evening. The old default (phaseOffset 0) started every world at new moon: the moon sat with
// the sun, unlit, and a player saw no moon for the first several nights of any game.
TEST(CelestialBody, TheDefaultMoonIsUpAndFullOnTheFirstNight) {
    SkyBodies s = SkyBodies::defaultSky();
    s.update(23.0f, 0);
    EXPECT_GT(elevationDeg(s.directions[1]), 20.0f) << "the moon should be well up at 23:00 on day 0";
    EXPECT_GT(s.litFractions[1], 0.9f) << "and (nearly) full";
    EXPECT_LT(elevationDeg(s.directions[0]), 0.0f) << "with the sun down";
}


// G-164: the default sun culminates at 90 - latitude degrees IN THE SOUTH (-Z), not overhead -
// a third-person camera never looks at the zenith, and a zenith sun at noon casts no shadow.
// The rise and set points do not move, and the day/night cycle's light agrees with the disc.
TEST(CelestialBody, TheNoonSunStandsInTheSouthAtNinetyMinusLatitude) {
    SkyBodies s = SkyBodies::defaultSky();
    EXPECT_FLOAT_EQ(s.latitudeDeg, kDefaultLatitudeDeg);
    s.update(12.0f, 0);
    EXPECT_NEAR(elevationDeg(s.directions[0]), 90.0f - kDefaultLatitudeDeg, 1.0f) << "noon elevation";
    EXPECT_LT(s.directions[0].z, -0.3f) << "the noon sun must stand to the SOUTH (-Z)";
    // rise/set on the horizon, as before
    s.update(6.0f, 0);
    EXPECT_NEAR(elevationDeg(s.directions[0]), 0.0f, 1.0f);
    // an authored latitude of 0 restores the zenith sun
    SkyBodies eq = SkyBodies::fromJson({{"bodies", {{{"name", "sun"}}}}, {"latitudeDeg", 0.0f}});
    eq.update(12.0f, 0);
    EXPECT_GT(elevationDeg(eq.directions[0]), 89.0f);
    // the day/night cycle's lit direction is the same arc (travel = -toward)
    DayNightCycle cycle;
    cycle.setTimeOfDay(12.0f);
    s.update(12.0f, 0);
    const glm::vec3 lit = -cycle.getSunDirection();
    EXPECT_NEAR(glm::dot(lit, s.directions[0]), 1.0f, 1e-4f) << "the light and the disc disagree";
}


// G-164 follow-up: a moonless night still gets ambient light - half a full moon's ambient share -
// and it is negligible by day.
TEST(CelestialBody, AMoonlessNightStillGetsAmbientButNotEnoughToMatterByDay) {
    SkyBodies full = SkyBodies::defaultSky();
    full.update(0.0f, 0);   // full moon, midnight
    const float fullAmbient = luma(full.lightColors[1] * kMoonSkyShare);
    ASSERT_GT(fullAmbient, 0.0f);
    // at night (sun at midnight, far below): half the full moon's ambient share
    EXPECT_NEAR(luma(SkyBodies::moonlessNightFill(full.directions[0])) / fullAmbient, kMoonlessNightShare, 1e-3f);
    // by day: none at all - at full strength it would be ~38% of the noon sky's ambient
    SkyBodies noon = SkyBodies::defaultSky();
    noon.update(12.0f, 0);
    EXPECT_EQ(luma(SkyBodies::moonlessNightFill(noon.directions[0])), 0.0f) << "the fill must not light the day";
    // twilight blends: sun on the horizon = half
    const glm::vec3 horizon = glm::normalize(glm::vec3(0.7f, 0.0f, 0.3f));
    EXPECT_NEAR(luma(SkyBodies::moonlessNightFill(horizon)) / (fullAmbient * kMoonlessNightShare), 0.5f, 0.01f);
}


// ---- The sky block is the per-game baseline (2026-09-26, user: "as long as the length of things
// like day/night, moon cycle, and whatever is easily configurable in a game file"). Each knob
// must work ON ITS OWN - a game should never have to restate the whole sky to change one thing.

// A sky block with only a latitude must apply it (it used to return the default sky before the
// latitude was read, so {"latitudeDeg": 10} was silently ignored).
TEST(CelestialBody, ALatitudeAloneIsHonoured) {
    const SkyBodies s = SkyBodies::fromJson({{"latitudeDeg", 10.0f}});
    EXPECT_FLOAT_EQ(s.latitudeDeg, 10.0f);
    EXPECT_EQ(s.bodies.size(), 2u) << "and the default sun and moon stay";
}

// A body named "sun" or "moon" starts from the DEFAULT sun or moon, so one field can be changed
// without restating the rest. (It used to start from a bare star: a moon given only a tint became
// a second sun - emissive, no phases, full star brightness.)
TEST(CelestialBody, NamedBodiesStartFromTheDefaultSunAndMoon) {
    const SkyBodies def = SkyBodies::defaultSky();
    const SkyBodies s = SkyBodies::fromJson(
        {{"bodies", {{{"name", "sun"}}, {{"name", "moon"}, {"tint", {1.0f, 0.5f, 0.4f}}}}}});
    ASSERT_EQ(s.bodies.size(), 2u);
    const CelestialBody& moon = s.bodies[1];
    EXPECT_FALSE(moon.emissive) << "a moon is lit by the sun, not a star";
    EXPECT_FLOAT_EQ(moon.lightScale, def.bodies[1].lightScale);
    EXPECT_FLOAT_EQ(moon.albedo, def.bodies[1].albedo);
    EXPECT_FLOAT_EQ(moon.periodDays, def.bodies[1].periodDays);
    EXPECT_FLOAT_EQ(moon.phaseOffset, def.bodies[1].phaseOffset);
    EXPECT_FLOAT_EQ(moon.angularRadius, def.bodies[1].angularRadius);
    EXPECT_FLOAT_EQ(moon.tint.g, 0.5f) << "the one field given is applied";
    EXPECT_FLOAT_EQ(s.bodies[0].discBrightness, def.bodies[0].discBrightness);
}

// "lunarCycleDays": N - the moon goes full -> new -> full in N days. On its own, and on a listed
// moon without its own periodDays; an explicit periodDays wins; nonsense is refused.
TEST(CelestialBody, LunarCycleDaysSetsTheMoonsCycle) {
    auto litAtMidnight = [](const SkyBodies& sky, int day) {
        SkyBodies s = sky;
        s.update(0.0f, day);
        return s.litFractions[1];
    };
    const SkyBodies eight = SkyBodies::fromJson({{"lunarCycleDays", 8}});
    EXPECT_FLOAT_EQ(eight.lunarCycleDays, 8.0f);
    EXPECT_GT(litAtMidnight(eight, 0), 0.95f) << "full on the first night";
    EXPECT_LT(litAtMidnight(eight, 4), 0.05f) << "new half a cycle later";
    EXPECT_GT(litAtMidnight(eight, 8), 0.95f) << "full again after 8 days";
    // the default 28-day moon is still well lit on day 4
    EXPECT_GT(litAtMidnight(SkyBodies::defaultSky(), 4), 0.7f);

    const SkyBodies listed = SkyBodies::fromJson(
        {{"lunarCycleDays", 8}, {"bodies", {{{"name", "sun"}}, {{"name", "moon"}}}}});
    EXPECT_LT(litAtMidnight(listed, 4), 0.05f) << "a listed moon follows lunarCycleDays";
    const SkyBodies explicitPeriod = SkyBodies::fromJson(
        {{"lunarCycleDays", 8}, {"bodies", {{{"name", "sun"}}, {{"name", "moon"}, {"periodDays", 28.0f / 27.0f}}}}});
    EXPECT_GT(litAtMidnight(explicitPeriod, 4), 0.7f) << "an explicit periodDays wins";

    EXPECT_FLOAT_EQ(SkyBodies::fromJson({{"lunarCycleDays", 1}}).lunarCycleDays, 28.0f)
        << "a 1-day cycle has no period (N/(N-1)); refused, the default stays";
    EXPECT_FLOAT_EQ(SkyBodies::fromJson(SkyBodies::fromJson({{"lunarCycleDays", 8}}).toJson()).lunarCycleDays, 8.0f)
        << "round-trips";
}

// "nightFill": how bright a moonless night is, as a multiple of the default (0 = as dark as the
// physics has it). Night light only - it must not change noon.
TEST(CelestialBody, NightFillScalesTheMoonlessNight) {
    const glm::vec3 midnightSun = glm::normalize(glm::vec3(0.0f, -1.0f, 0.1f));
    const glm::vec3 noonSun = glm::normalize(glm::vec3(0.0f, 1.0f, -0.5f));
    const float base = SkyBodies::defaultSky().nightFillAmbient(midnightSun).g;
    ASSERT_GT(base, 0.0f);
    EXPECT_FLOAT_EQ(SkyBodies::fromJson({{"nightFill", 0.0f}}).nightFillAmbient(midnightSun).g, 0.0f);
    EXPECT_NEAR(SkyBodies::fromJson({{"nightFill", 2.0f}}).nightFillAmbient(midnightSun).g, 2.0f * base, 1e-6f);
    EXPECT_FLOAT_EQ(SkyBodies::fromJson({{"nightFill", 2.0f}}).nightFillAmbient(noonSun).g, 0.0f);
    EXPECT_FLOAT_EQ(SkyBodies::fromJson({{"nightFill", -1.0f}}).nightFill, 1.0f) << "negative light is refused";
}
