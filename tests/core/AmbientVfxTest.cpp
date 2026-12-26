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
    std::vector<VfxBurstParams> params;
    std::vector<float> sizes;
    int nextLight = 1, liveLights = 0;
    std::vector<float> intensities;
    Rig() {
        av.setSink([this](const glm::vec3& p, const VfxBurstParams& b) { spawned.push_back(p); sizes.push_back(b.size); params.push_back(b); });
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

TEST(AmbientVfx, VeilingPresetsEmitVeilParticlesNotGlow) {
    // M2: smoke/mist/steam/dust are drawn by the lit, alpha-blended pass -- every particle they emit is a veil
    // (albedo colour, mid-life peak opacity, growth); flame/embers stay additive glow.
    Rig r;
    ASSERT_EQ(r.av.load(json::parse(R"([{"id":"chimney","preset":"smoke","position":[0,0,0]},
                                        {"id":"fire","preset":"flame","position":[5,0,0],"light":false}])")), "");
    r.run(1.0f);
    int veil = 0, glow = 0;
    for (const auto& b : r.params) (b.veil ? veil : glow)++;
    EXPECT_NEAR(double(veil), 14.0, 1.0) << "smoke rate 14/s";
    EXPECT_NEAR(double(glow), 60.0, 1.0) << "flame rate 60/s";
    for (const auto& b : r.params)
        if (b.veil) { EXPECT_GT(b.peakAlpha, 0.0f); EXPECT_LE(b.peakAlpha, 1.0f); EXPECT_GE(b.growth, 1.0f); }
    const json l = r.av.list();
    EXPECT_TRUE(l[0]["drawn"].get<bool>());
    EXPECT_EQ(l[0]["blend"], "veil");
    EXPECT_EQ(l[1]["blend"], "glow");
    for (const char* p : {"smoke", "mist", "steam", "dust"}) { EXPECT_TRUE(AmbientVfx::presetDrawn(p)); EXPECT_TRUE(AmbientVfx::presetVeil(p)); }
    for (const char* p : {"flame", "embers"}) { EXPECT_TRUE(AmbientVfx::presetDrawn(p)); EXPECT_FALSE(AmbientVfx::presetVeil(p)); }
}

TEST(AmbientVfx, VeilParticlesFadeInAndOutAndGrow) {
    VfxSystem v;
    VfxBurstParams b;
    b.count = 1; b.speed = 0; b.speedVar = 0; b.gravity = 0; b.drag = 0;
    b.lifetime = 2.0f; b.lifetimeVar = 0; b.size = 0.2f; b.sizeVar = 0;
    b.veil = true; b.peakAlpha = 0.6f; b.growth = 3.0f; b.color = {0.4f, 0.4f, 0.4f};
    v.spawnBurst({0, 0, 0}, b);
    const VfxParticle* p = nullptr;
    for (const auto& q : v.getParticles()) if (q.active) p = &q;
    ASSERT_NE(p, nullptr);
    EXPECT_TRUE(p->veil);
    EXPECT_NEAR(p->color.r, 0.4f, 0.04f) << "albedo, not emissive*intensity";
    v.update(0.05f);
    EXPECT_LT(p->color.a, 0.15f) << "a puff starts nearly clear (no pop-in)";
    v.update(0.95f);   // mid-life
    EXPECT_NEAR(p->color.a, 0.6f, 0.02f);
    EXPECT_NEAR(p->scale.x, 0.4f, 0.02f) << "half-way from 0.2 to 0.6";
    v.update(0.95f);   // near the end
    EXPECT_LT(p->color.a, 0.15f) << "and fades out (no pop-out)";
    EXPECT_GT(p->scale.x, 0.55f);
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
