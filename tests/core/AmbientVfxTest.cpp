// docs/AmbientVfx.md: authored persistent environmental effects (game.json "ambient_vfx").
#include <gtest/gtest.h>

#include "core/AmbientVfx.h"
#include "core/VfxSystem.h"

using namespace Phyxel;
using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
struct Rig {
    AmbientVfx av;
    std::vector<glm::vec3> spawned;
    std::vector<float> sizes;
    int nextLight = 1, liveLights = 0;
    std::vector<float> intensities;
    Rig() {
        av.setSink([this](const glm::vec3& p, const VfxBurstParams& b) { spawned.push_back(p); sizes.push_back(b.size); });
        av.setLights([this](const glm::vec3&, const glm::vec3&, float i, float) { ++liveLights; intensities.push_back(i); return nextLight++; },
                     [this](int, const glm::vec3&, const glm::vec3&, float i, float) { intensities.push_back(i); },
                     [this](int) { --liveLights; });
    }
    void run(float seconds, glm::vec3 cam = {0, 0, 0}, float dt = 1.0f / 60.0f) {
        for (float t = 0; t < seconds - 1e-6f; t += dt) av.update(dt, cam);
    }
};
const char* kCampfire = R"([{"id":"campfire","preset":"flame","position":[0,0,0],"rate":30,"seed":7}])";
} // namespace

TEST(AmbientVfx, EmitsRateTimesTimeAndLightsTheFlame) {
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(kCampfire)), "");
    r.run(2.0f);
    EXPECT_NEAR(double(r.spawned.size()), 60.0, 1.0);
    EXPECT_EQ(r.av.find("campfire")->emitted, r.spawned.size());
    EXPECT_EQ(r.liveLights, 1) << "the flame preset carries a light";
    // flicker: the intensity moves, and never above the authored value
    float lo = 1e9f, hi = 0.0f;
    for (float i : r.intensities) { lo = std::min(lo, i); hi = std::max(hi, i); }
    EXPECT_LT(lo, hi);
    EXPECT_LE(hi, 2.2f + 1e-4f);
}

TEST(AmbientVfx, SameSeedSamePositionsAfterReset) {
    Rig a, b;
    const char* def = R"([{"id":"e","preset":"embers","position":[5,1,5],"area":[2,0.5,2],"rate":20,"seed":42}])";
    ASSERT_EQ(a.av.load(json::parse(def)), "");
    ASSERT_EQ(b.av.load(json::parse(def)), "");
    a.run(1.0f, {5, 1, 5});
    b.run(1.0f, {5, 1, 5});
    ASSERT_EQ(a.spawned.size(), b.spawned.size());
    for (size_t i = 0; i < a.spawned.size(); ++i) EXPECT_EQ(a.spawned[i], b.spawned[i]);
    for (const auto& p : a.spawned) {   // inside the authored area
        EXPECT_LE(std::abs(p.x - 5.0f), 2.0f + 1e-4f);
        EXPECT_LE(std::abs(p.y - 1.0f), 0.5f + 1e-4f);
    }
    const auto first = a.spawned;
    a.spawned.clear();
    a.av.reset();
    a.run(1.0f, {5, 1, 5});
    ASSERT_EQ(a.spawned.size(), first.size());
    for (size_t i = 0; i < first.size(); ++i) EXPECT_EQ(a.spawned[i], first[i]) << "reset restarts the sequence";
}

TEST(AmbientVfx, CullDistanceStopsParticlesAndTheLight) {
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(
        R"([{"id":"campfire","preset":"flame","position":[0,0,0],"rate":30,"cull_distance":10}])")), "");
    r.run(1.0f, {50, 0, 0});
    EXPECT_TRUE(r.spawned.empty());
    EXPECT_EQ(r.liveLights, 0);
    EXPECT_FALSE(r.av.find("campfire")->inRange);
    r.run(1.0f, {5, 0, 0});
    EXPECT_FALSE(r.spawned.empty());
    EXPECT_EQ(r.liveLights, 1);
    r.run(0.5f, {50, 0, 0});
    EXPECT_EQ(r.liveLights, 0) << "leaving the range removes the light";
}

TEST(AmbientVfx, SetActiveSwitchesItOffAndOn) {
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(kCampfire)), "");
    r.run(0.5f);
    const size_t before = r.spawned.size();
    EXPECT_TRUE(r.av.setActive("campfire", false));
    EXPECT_EQ(r.liveLights, 0);
    r.run(1.0f);
    EXPECT_EQ(r.spawned.size(), before);
    EXPECT_TRUE(r.av.api("ambient_vfx/set_active", {{"id", "campfire"}, {"active", true}}).value("success", false));
    r.run(1.0f);
    EXPECT_GT(r.spawned.size(), before);
    EXPECT_FALSE(r.av.setActive("nope", true));
}

TEST(AmbientVfx, ScaleGrowsTheParticles) {
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(R"([{"id":"big","preset":"flame","position":[0,0,0],"scale":3,"light":false}])")), "");
    r.run(0.5f);
    ASSERT_FALSE(r.sizes.empty());
    EXPECT_NEAR(r.sizes[0], 0.18f, 1e-4f);
    EXPECT_EQ(r.liveLights, 0) << "light:false";
}

TEST(AmbientVfx, VeilingPresetsLoadButAreNotDrawnAsGlow) {
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(R"([{"id":"chimney","preset":"smoke","position":[0,0,0]}])")), "");
    r.run(1.0f);
    EXPECT_TRUE(r.spawned.empty()) << "smoke must not be drawn by the additive glow pass";
    const json l = r.av.list();
    EXPECT_FALSE(l[0]["drawn"].get<bool>());
    EXPECT_TRUE(l[0].contains("not_drawn_reason"));
    for (const char* p : {"smoke", "mist", "steam", "dust"}) EXPECT_FALSE(AmbientVfx::presetDrawn(p));
    for (const char* p : {"flame", "embers"}) EXPECT_TRUE(AmbientVfx::presetDrawn(p));
}

TEST(AmbientVfx, BadDefinitionsAreRefusedWholeWithTheReason) {
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(kCampfire)), "");
    struct Case { const char* def; const char* expect; };
    for (const Case& c : {
             Case{R"([{"id":"a","preset":"lava","position":[0,0,0]}])", "unknown preset 'lava'"},
             Case{R"([{"id":"a","preset":"flame"}])", "needs a position"},
             Case{R"([{"id":"a","preset":"flame","position":[0,0,0],"rate_hz":3}])", "unknown key 'rate_hz'"},
             Case{R"([{"id":"a","preset":"flame","position":[0,0,0],"scale":0}])", "scale must be > 0"},
             Case{R"([{"id":"a","preset":"flame","position":[0,0,0],"light":{"flicker":2}}])", "flicker must be 0..1"},
             Case{R"([{"id":"a","preset":"flame","position":[0,0,0]},{"id":"a","preset":"embers","position":[1,0,0]}])",
                  "ambient_vfx[1]: duplicate id"},
         }) {
        const std::string err = r.av.load(json::parse(c.def));
        EXPECT_NE(err.find(c.expect), std::string::npos) << c.def << " -> " << err;
        EXPECT_EQ(r.av.size(), 1u) << "a refused load keeps the old emitters";
    }
}

TEST(AmbientVfx, ReloadReplacesAndRemovesOldLights) {
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(kCampfire)), "");
    r.run(0.2f);
    EXPECT_EQ(r.liveLights, 1);
    ASSERT_EQ(r.av.load(json::parse(R"([{"id":"e","preset":"embers","position":[0,0,0]}])")), "");
    EXPECT_EQ(r.liveLights, 0) << "the old flame's light went with it";
    EXPECT_EQ(r.av.size(), 1u);
    ASSERT_EQ(r.av.load(json()), "");
    EXPECT_EQ(r.av.size(), 0u);
}
