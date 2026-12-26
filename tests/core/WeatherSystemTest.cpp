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
