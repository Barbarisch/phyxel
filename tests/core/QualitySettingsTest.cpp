// The engine-wide quality tier (core/QualitySettings.h; docs/LookQualityPlan.md P0).
// What is pinned here: the route's contract (round trip, all-or-nothing, clamp reported) and
// guardrail G2 (every effect is off in every tier until its gate has passed).

#include <array>
#include <map>
#include <set>
#include "core/QualitySettings.h"

#include <gtest/gtest.h>

#include <string>

using Phyxel::Core::QualityKnobs;
using Phyxel::Core::QualitySettings;
using Phyxel::Core::QualityTier;
using nlohmann::json;

namespace {

class QualitySettingsTest : public ::testing::Test {
protected:
    void SetUp() override { QualitySettings::instance().reset(); }
    void TearDown() override { QualitySettings::instance().reset(); }
    QualitySettings& q() { return QualitySettings::instance(); }
};

const char* const kTiers[] = {"moonshot", "30", "60", "120", "above"};

// The state a caller can compare: everything but the per-request fields.
json stateOf(json r) {
    r.erase("applied");
    r.erase("clamped");
    r.erase("error");
    return r;
}

}  // namespace

TEST_F(QualitySettingsTest, DefaultIsTheStandardTierWithNoOverrides) {
    const json d = q().describe();
    EXPECT_EQ(d["tier"], "60");
    EXPECT_EQ(d["default_tier"], "60");
    EXPECT_TRUE(d["overrides"].empty());
    EXPECT_EQ(d["tiers"], json::array({"moonshot", "30", "60", "120", "above"}));
    EXPECT_EQ(static_cast<int>(d["knobs"].size()), QualitySettings::kKnobCount);
    for (auto it = d["knobs"].begin(); it != d["knobs"].end(); ++it)
        EXPECT_EQ(it.value()["source"], "tier") << it.key();
}

// The tier defaults (LookQualityPlan.md section 7a, measured 2026-12-26). This table is the claim:
// changing a default in the knob table means changing it here in the same commit, with its cost.
// Fog and weather are WORLD state (docs/Weather.md): their stand-in switches are off in every tier.
TEST_F(QualitySettingsTest, TierDefaultsAreTheMeasuredTable) {
    // knob -> on at {moonshot, 30, 60, 120, above}
    const std::map<std::string, std::array<bool, 5>> expected = {
        {"bloom.enabled",        {true, true, true, true, true}},
        {"exposure.auto",        {true, true, true, true, true}},
        {"tonemap.dither",       {true, true, true, true, true}},
        {"taa.enabled",          {true, true, true, true, false}},
        {"ao.enabled",           {true, true, true, false, false}},
        {"lights.tiled",         {true, false, false, false, false}},
        {"clouds.enabled",       {true, true, true, false, false}},
        {"shafts.enabled",       {true, true, false, false, false}},
        {"shafts.local_glow",    {true, true, false, false, false}},
        {"ambient.far_cascade",  {true, false, false, false, false}},
        {"ambient.edit_refresh", {true, true, false, false, false}},
        {"ambient.rays_36",      {true, false, false, false, false}},
        {"lights.dim_sampling",  {true, false, false, false, false}},
        {"lights.soft_shadows",  {true, false, false, false, false}},
        {"reflect.environment",  {true, false, false, false, false}},
        {"reflect.screen",       {true, false, false, false, false}},
        {"reflect.fallback",     {true, false, false, false, false}},
        {"fog.enabled",          {false, false, false, false, false}},
        {"weather.enabled",      {false, false, false, false, false}},
        {"motion_blur.enabled",  {false, false, false, false, false}},
        {"dof.enabled",          {false, false, false, false, false}},
    };
    size_t boolKnobs = 0;
    for (size_t t = 0; t < 5; ++t) {
        const json r = q().apply({{"tier", kTiers[t]}});
        ASSERT_EQ(r["applied"], true) << kTiers[t];
        for (auto it = r["knobs"].begin(); it != r["knobs"].end(); ++it) {
            if (it.value()["type"] != "bool") continue;
            ++boolKnobs;
            const auto e = expected.find(it.key());
            ASSERT_NE(e, expected.end()) << "a new switch must be listed here: " << it.key();
            EXPECT_EQ(it.value()["value"].get<bool>(), e->second[t]) << it.key() << " at tier " << kTiers[t];
        }
    }
    EXPECT_EQ(boolKnobs, expected.size() * 5);   // every listed switch exists
    // A tier never turns on what a costlier tier leaves off (moonshot >= 30 >= 60 >= 120 >= above).
    for (const auto& [name, on] : expected)
        for (size_t t = 1; t < 5; ++t) EXPECT_TRUE(on[t - 1] || !on[t]) << name;
}

// The route says which knobs some code reads. This list is the claim; adding a reader means
// adding the knob here in the same change.
TEST_F(QualitySettingsTest, EveryKnobHasAReader) {
    // Since P7 every knob in the table is read by the renderer; a new knob added as "not wired" must
    // be listed here on purpose.
    const std::set<std::string> unwired = {};
    const json d = q().describe();
    size_t seen = 0;
    for (auto it = d["knobs"].begin(); it != d["knobs"].end(); ++it) {
        EXPECT_EQ(it.value()["wired"].get<bool>(), unwired.count(it.key()) == 0) << it.key();
        ++seen;
    }
    EXPECT_GE(seen, 32u);   // control: the table was actually walked
}

TEST_F(QualitySettingsTest, TierRoundTripsThroughEveryValue) {
    for (const char* tier : kTiers) {
        const json r = q().apply({{"tier", tier}});
        EXPECT_EQ(r["applied"], true);
        EXPECT_EQ(r["tier"], tier);
        EXPECT_EQ(q().describe()["tier"], tier);
        QualityTier parsed;
        ASSERT_TRUE(QualitySettings::parseTier(tier, parsed));
        EXPECT_EQ(q().tier(), parsed);
        EXPECT_STREQ(QualitySettings::tierName(parsed), tier);
    }
}

TEST_F(QualitySettingsTest, OverrideSetsTheResolvedValueAndNullClearsIt) {
    ASSERT_FALSE(q().knobs().reflectScreen);
    json r = q().apply({{"overrides", {{"reflect.screen", true}, {"ao.reach", 1.5}, {"ao.rays", 4}}}});
    ASSERT_EQ(r["applied"], true);
    EXPECT_TRUE(q().knobs().reflectScreen);
    EXPECT_FLOAT_EQ(q().knobs().aoReach, 1.5f);
    EXPECT_EQ(q().knobs().aoRays, 4);
    EXPECT_EQ(r["knobs"]["reflect.screen"]["source"], "override");
    EXPECT_EQ(r["knobs"]["reflect.screen"]["tier_value"], false);
    EXPECT_EQ(r["knobs"]["bloom.enabled"]["source"], "tier");
    EXPECT_EQ(r["overrides"].size(), 3u);

    // An override outlives a tier change.
    r = q().apply({{"tier", "30"}});
    EXPECT_TRUE(q().knobs().reflectScreen);
    EXPECT_EQ(r["knobs"]["reflect.screen"]["source"], "override");

    r = q().apply({{"overrides", {{"reflect.screen", nullptr}}}});
    ASSERT_EQ(r["applied"], true);
    EXPECT_FALSE(q().knobs().reflectScreen);
    EXPECT_EQ(r["knobs"]["reflect.screen"]["source"], "tier");
    EXPECT_EQ(r["overrides"].size(), 2u);

    r = q().apply({{"clear_overrides", true}});
    EXPECT_TRUE(r["overrides"].empty());
    EXPECT_FLOAT_EQ(q().knobs().aoReach, QualitySettings::tierValues(QualityTier::T30).aoReach);
}

// Posting back what the route echoed must reproduce the state exactly.
TEST_F(QualitySettingsTest, EchoedStateRoundTrips) {
    const json first = q().apply({{"tier", "120"},
                                  {"overrides", {{"reflect.roughness_max", 0.3}, {"lights.tiled", true}}}});
    ASSERT_EQ(first["applied"], true);
    q().reset();
    ASSERT_NE(stateOf(q().describe()), stateOf(first));  // control: reset really changed it
    const json second = q().apply({{"tier", first["tier"]}, {"overrides", first["overrides"]}});
    EXPECT_EQ(stateOf(second), stateOf(first));
    EXPECT_EQ(stateOf(q().describe()), stateOf(first));
}

TEST_F(QualitySettingsTest, ABadRequestAppliesNothing) {
    const json before = q().describe();
    const json bad[] = {
        {{"tier", "ultra"}},
        {{"tier", 60}},                                                        // a number, not the string
        {{"tier", "30"}, {"overrides", {{"no.such.knob", true}}}},             // good tier, bad knob
        {{"tier", "30"}, {"overrides", {{"taa.enabled", 1}}}},                 // number for a bool
        {{"overrides", {{"ao.rays", 2.5}}}},                                   // fraction for an int
        {{"overrides", {{"ao.reach", "far"}}}},
        {{"overrides", {{"ao.reach", true}}}},
        {{"overrides", json::array({1, 2})}},
        {{"clear_overrides", "yes"}},
        {{"teir", "30"}},                                                      // misspelt field
        json::array({1}),
    };
    for (const json& body : bad) {
        const json r = q().apply(body);
        EXPECT_EQ(r["applied"], false) << body.dump();
        EXPECT_TRUE(r.contains("error")) << body.dump();
        EXPECT_EQ(stateOf(r), before) << body.dump();
        EXPECT_EQ(q().describe(), before) << body.dump();
    }
}

TEST_F(QualitySettingsTest, OutOfRangeNumbersAreClampedAndReported) {
    json r = q().apply({{"overrides", {{"ao.reach", 500.0}, {"ao.rays", 0}, {"taa.jitter_count", 8}}}});
    ASSERT_EQ(r["applied"], true);
    EXPECT_EQ(r["knobs"]["ao.reach"]["value"], r["knobs"]["ao.reach"]["max"]);
    EXPECT_EQ(r["knobs"]["ao.rays"]["value"], r["knobs"]["ao.rays"]["min"]);
    EXPECT_FLOAT_EQ(q().knobs().aoReach, r["knobs"]["ao.reach"]["max"].get<float>());
    EXPECT_EQ(q().knobs().aoRays, 1);
    EXPECT_EQ(r["clamped"].size(), 2u);  // the in-range one is not listed
    r = q().apply({{"overrides", {{"ao.reach", 1.0}}}});
    EXPECT_TRUE(r["clamped"].empty());
}

// tierValues is the table: resolved knobs with no override must equal it for every tier.
TEST_F(QualitySettingsTest, ResolvedKnobsEqualTheTableWithoutOverrides) {
    for (int i = 0; i < static_cast<int>(QualityTier::Count); ++i) {
        const QualityTier t = static_cast<QualityTier>(i);
        q().setTier(t);
        const QualityKnobs want = QualitySettings::tierValues(t);
        const QualityKnobs& got = q().knobs();
#define PHX_Q_EQ(type, field, ...) EXPECT_EQ(got.field, want.field) << #field;
        PHX_QUALITY_KNOBS(PHX_Q_EQ)
#undef PHX_Q_EQ
    }
}
