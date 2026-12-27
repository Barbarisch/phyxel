// The world's weather model (docs/Weather.md): presets, transitions, and the ground state the sky drives.
#include <gtest/gtest.h>

#include "core/GameDefinitionLoader.h"
#include "core/WeatherSystem.h"

using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
void run(WeatherSystem& w, float seconds) {
    for (float t = 0.0f; t < seconds; t += 0.1f) w.advance(0.1f);
}
}  // namespace

TEST(WeatherSystem, DefaultIsNoWeatherAndNotOwned) {
    WeatherSystem w;
    run(w, 60.0f);
    const auto& f = w.frame();
    EXPECT_FALSE(f.owned);
    EXPECT_EQ(f.fog, 0.0f);
    EXPECT_FALSE(f.groundOrSky());
}

TEST(WeatherSystem, EveryPresetValidatesAndApplies) {
    for (const auto& p : WeatherSystem::presets()) {
        json j = {{"preset", p.name}};
        EXPECT_TRUE(WeatherSettings::validate(j).first) << p.name;
        WeatherSystem w;
        w.apply(WeatherSettings::fromJson(j));
        EXPECT_TRUE(w.frame().owned);
        EXPECT_FLOAT_EQ(w.frame().fog, p.fog) << p.name;
        EXPECT_FLOAT_EQ(w.frame().rain, p.rain) << p.name;
        EXPECT_FLOAT_EQ(w.frame().snowfall, p.snowfall) << p.name;
        EXPECT_EQ(w.presetName(), p.name);
    }
}

TEST(WeatherSystem, BadBlocksAreRefusedWithTheFieldNamed) {
    auto bad = [](const json& j, const char* needle) {
        auto [ok, err] = WeatherSettings::validate(j);
        EXPECT_FALSE(ok) << j.dump();
        EXPECT_NE(err.find(needle), std::string::npos) << err;
    };
    bad({{"preset", "hurricane"}}, "preset");
    bad({{"rain", 1.5}}, "rain");
    bad({{"fog", -0.1}}, "fog");
    bad({{"wind", "strong"}}, "wind");
    bad({{"paused", 1}}, "paused");
    bad(json::array(), "object");
    auto [ok, err] = GameDefinitionLoader::validate({{"weather", {{"preset", "hurricane"}}}});
    EXPECT_FALSE(ok);
}

TEST(WeatherSystem, TransitionBlendsMonotonicallyAndLandsOnTheTarget) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "clear"}}));
    w.apply(WeatherSettings::fromJson({{"preset", "storm"}, {"transitionSeconds", 10.0}}));
    EXPECT_FLOAT_EQ(w.frame().rain, 0.0f);
    float last = 0.0f;
    for (int i = 0; i < 100; ++i) {
        w.advance(0.1f);
        EXPECT_GE(w.frame().rain, last);
        last = w.frame().rain;
    }
    w.advance(0.1f);
    EXPECT_FLOAT_EQ(w.frame().rain, 1.0f);
    EXPECT_FLOAT_EQ(w.frame().wind, 14.0f);
    EXPECT_FALSE(w.toJson()["transition"]["active"].get<bool>());
}

TEST(WeatherSystem, RainWetsTheGroundThenItDries) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "rain"}}));
    EXPECT_FLOAT_EQ(w.frame().wetness, 0.0f);
    run(w, 120.0f);
    EXPECT_GT(w.frame().wetness, 0.95f);
    EXPECT_GT(w.frame().puddles, 0.2f);
    w.apply(WeatherSettings::fromJson({{"preset", "clear"}}));
    EXPECT_GT(w.frame().wetness, 0.95f) << "the ground does not dry the moment the rain stops";
    run(w, 600.0f);
    EXPECT_FLOAT_EQ(w.frame().wetness, 0.0f);
    EXPECT_FLOAT_EQ(w.frame().puddles, 0.0f);
    EXPECT_FALSE(w.frame().groundOrSky());
}

TEST(WeatherSystem, DrizzleNeverPools) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "drizzle"}}));
    run(w, 1200.0f);
    EXPECT_GT(w.frame().wetness, 0.4f);
    EXPECT_LE(w.frame().wetness, 0.56f);
    EXPECT_LT(w.frame().puddles, 0.05f);
}

TEST(WeatherSystem, SnowLaysAndRainMeltsItFaster) {
    WeatherSystem a, b;
    for (WeatherSystem* w : {&a, &b}) {
        w->apply(WeatherSettings::fromJson({{"preset", "blizzard"}}));
        run(*w, 200.0f);
        EXPECT_FLOAT_EQ(w->frame().snowCover, 1.0f);
    }
    a.apply(WeatherSettings::fromJson({{"preset", "clear"}}));
    b.apply(WeatherSettings::fromJson({{"preset", "rain"}}));
    run(a, 60.0f);
    run(b, 60.0f);
    EXPECT_LT(b.frame().snowCover, a.frame().snowCover);
    EXPECT_GT(a.frame().snowCover, 0.0f);
}

TEST(WeatherSystem, GroundCanBeAuthoredAndPausedHoldsEverything) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "overcast"}, {"wetness", 0.8}, {"puddles", 0.5}, {"paused", true}}));
    run(w, 600.0f);
    EXPECT_FLOAT_EQ(w.frame().wetness, 0.8f);
    EXPECT_FLOAT_EQ(w.frame().puddles, 0.5f);
    w.apply(WeatherSettings::fromJson({{"paused", false}, {"accumulationScale", 100.0}}));
    run(w, 10.0f);
    EXPECT_FLOAT_EQ(w.frame().wetness, 0.0f);
}

TEST(WeatherSystem, OverridesBesideAPresetAndResetReturnsToNone) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "mist"}, {"fog", 0.05}}));
    EXPECT_FLOAT_EQ(w.frame().fog, 0.05f);
    EXPECT_EQ(w.presetName(), "mist");
    w.apply(WeatherSettings::fromJson({{"rain", 0.3}}));
    EXPECT_EQ(w.presetName(), "custom");
    EXPECT_FLOAT_EQ(w.frame().fog, 0.05f) << "a single value leaves the rest of the sky alone";
    w.reset();
    EXPECT_FALSE(w.frame().owned);
    EXPECT_EQ(w.frame().fog, 0.0f);
}

TEST(WeatherSystem, GameDefinitionBlockIsParsed) {
    WeatherSettings s;
    EXPECT_TRUE(GameDefinitionLoader::parseWeather({{"weather", {{"preset", "snow"}, {"transitionSeconds", 5}}}}, s));
    EXPECT_EQ(*s.preset, "snow");
    EXPECT_FALSE(GameDefinitionLoader::parseWeather({{"world", json::object()}}, s));
    EXPECT_FALSE(GameDefinitionLoader::parseWeather({{"weather", {{"preset", "nope"}}}}, s));
}

// ---- Automatic weather and save / restore ---------------------------------------------------------
namespace {
// Runs `w` for `seconds` and returns the presets it passed through, in order (no repeats in a row).
std::vector<std::string> runAndList(WeatherSystem& w, float seconds) {
    std::vector<std::string> seen;
    for (float t = 0.0f; t < seconds; t += 0.25f) {
        w.advance(0.25f);
        if (seen.empty() || seen.back() != w.presetName()) seen.push_back(w.presetName());
    }
    return seen;
}
}  // namespace

TEST(WeatherSystem, AutomaticWeatherChangesByItselfAndRepeatsForTheSameSeed) {
    auto make = [](int seed) {
        WeatherSystem w;
        w.apply(WeatherSettings::fromJson({{"auto", true}, {"autoMinutes", 0.1}, {"autoSeed", seed}}));
        return w;
    };
    WeatherSystem a = make(7), b = make(7), c = make(8);
    EXPECT_TRUE(a.frame().owned);
    EXPECT_TRUE(a.automatic());
    const auto la = runAndList(a, 600.0f), lb = runAndList(b, 600.0f), lc = runAndList(c, 600.0f);
    EXPECT_GE(la.size(), 5u) << "ten minutes at a 6 s period must pass through several weathers";
    EXPECT_EQ(la, lb) << "the same seed and biome give the same sequence";
    EXPECT_NE(la, lc) << "another seed gives another sequence";
    for (const auto& name : la) EXPECT_NE(WeatherSystem::findPreset(name), nullptr) << name;
}

TEST(WeatherSystem, ClimateFollowsTheBiome) {
    EXPECT_STREQ(WeatherSystem::climateFor("Snow").name, "cold");
    EXPECT_STREQ(WeatherSystem::climateFor("Tundra").name, "cold");
    EXPECT_STREQ(WeatherSystem::climateFor("Desert").name, "dry");
    EXPECT_STREQ(WeatherSystem::climateFor("Savanna").name, "dry");
    EXPECT_STREQ(WeatherSystem::climateFor("Jungle").name, "wet");
    EXPECT_STREQ(WeatherSystem::climateFor("Forest").name, "temperate");
    EXPECT_STREQ(WeatherSystem::climateFor("").name, "temperate");

    // A cold place never rains and a dry or wet place never snows, however long it runs.
    auto listFor = [](const char* biome) {
        WeatherSystem w;
        w.setBiome(biome);
        w.apply(WeatherSettings::fromJson({{"auto", true}, {"autoMinutes", 0.05}}));
        return runAndList(w, 1800.0f);
    };
    for (const auto& name : listFor("Tundra")) { EXPECT_NE(name, "rain"); EXPECT_NE(name, "storm"); EXPECT_NE(name, "drizzle"); }
    for (const auto& name : listFor("Desert")) { EXPECT_NE(name, "snow"); EXPECT_NE(name, "blizzard"); }
    for (const auto& name : listFor("Jungle")) { EXPECT_NE(name, "snow"); EXPECT_NE(name, "blizzard"); }
    bool snowed = false;
    for (const auto& name : listFor("Snow")) snowed |= (name == "snow" || name == "blizzard");
    EXPECT_TRUE(snowed) << "half an hour of cold weather at a 3 s period must include snow";
}

TEST(WeatherSystem, AnAuthoredSkyHoldsForOnePeriodBeforeAutomaticTakesOver) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "storm"}, {"auto", true}, {"autoMinutes", 1.0}}));
    EXPECT_EQ(w.presetName(), "storm");
    for (int i = 0; i < 4 * 55; ++i) w.advance(0.25f);   // 55 s of a 60 s period
    EXPECT_EQ(w.presetName(), "storm");
    EXPECT_FLOAT_EQ(w.frame().rain, 1.0f);
}

TEST(WeatherSystem, SaveAndRestoreComeBackToTheSameWeatherMidBlend) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "rain"}, {"wetness", 0.6}, {"puddles", 0.2}}));
    w.apply(WeatherSettings::fromJson({{"preset", "clear"}, {"transitionSeconds", 40}, {"auto", true}, {"autoSeed", 5}}));
    for (int i = 0; i < 40; ++i) w.advance(0.25f);   // 10 s into a 40 s blend
    const json saved = json::parse(w.saveState().dump());   // through text, as the world database stores it

    WeatherSystem r;
    ASSERT_TRUE(r.restoreState(saved));
    EXPECT_TRUE(r.frame().owned);
    EXPECT_EQ(r.presetName(), w.presetName());
    EXPECT_FLOAT_EQ(r.frame().rain, w.frame().rain);
    EXPECT_FLOAT_EQ(r.frame().wetness, w.frame().wetness);
    EXPECT_FLOAT_EQ(r.frame().puddles, w.frame().puddles);
    EXPECT_TRUE(r.automatic());
    // Both carry on identically: the blend finishes and the automatic sequence resumes at the same step.
    for (int i = 0; i < 4 * 900; ++i) { w.advance(0.25f); r.advance(0.25f); }
    EXPECT_EQ(r.presetName(), w.presetName());
    EXPECT_FLOAT_EQ(r.frame().fog, w.frame().fog);
    EXPECT_FLOAT_EQ(r.frame().wetness, w.frame().wetness);
}

TEST(WeatherSystem, RestoreRefusesABadBlobAndChangesNothing) {
    WeatherSystem w;
    w.apply(WeatherSettings::fromJson({{"preset", "snow"}}));
    EXPECT_FALSE(w.restoreState(json::object()));
    EXPECT_FALSE(w.restoreState({{"version", 2}}));
    EXPECT_FALSE(w.restoreState({{"version", 1}, {"now", {1, 2, 3}}}));
    EXPECT_FALSE(w.restoreState(json("text")));
    EXPECT_EQ(w.presetName(), "snow");
    EXPECT_TRUE(w.frame().owned);
}

TEST(WeatherSystem, AutomaticFieldsAreValidated) {
    EXPECT_TRUE(WeatherSettings::validate({{"auto", true}, {"autoMinutes", 8}, {"autoSeed", 3}}).first);
    EXPECT_FALSE(WeatherSettings::validate({{"auto", "yes"}}).first);
    EXPECT_FALSE(WeatherSettings::validate({{"autoMinutes", 0}}).first);
    EXPECT_FALSE(WeatherSettings::validate({{"autoSeed", 1.5}}).first);
}
