// Ranged weapon presentation controls (feedback 2026-12-21, EndarSpire2): a project's ranged item can hide the bolt,
// tune or disable the impact burst and the muzzle flash. Unset fields keep the shipped look.
#include <gtest/gtest.h>

#include "core/ItemDefinition.h"
#include "core/RangedWeaponHost.h"
#include "core/VfxSystem.h"

using namespace Phyxel;
using namespace Phyxel::Core;
using nlohmann::json;

TEST(RangedPresentation, UnsetFieldsKeepTheShippedLook) {
    const auto r = RangedWeaponInfo::fromJson(json::object());
    EXPECT_TRUE(r.projectileVisible);
    EXPECT_TRUE(r.warnings.empty());
    VfxBurstParams impact, spark;
    ASSERT_TRUE(RangedWeaponHost::impactBurst(r, &impact));
    ASSERT_TRUE(VfxSystem::burstPreset("spark", &spark));
    EXPECT_EQ(impact.count, spark.count);
    EXPECT_FLOAT_EQ(impact.size, spark.size);
    VfxBurstParams flash;
    ASSERT_TRUE(RangedWeaponHost::muzzleFlashBurst(r, &flash));
    EXPECT_EQ(flash.count, 10);
    EXPECT_FLOAT_EQ(flash.size, std::max(0.035f, r.coreSize * 0.65f));
}

TEST(RangedPresentation, AuthoredImpactAndFlashOverrideThePreset) {
    const auto r = RangedWeaponInfo::fromJson(json::parse(R"({
        "projectileVisible": false,
        "impact": {"effect": "flash", "count": 6, "size": 0.03, "lifetime": 0.2, "speed": 1.5,
                   "color": [0.2, 0.4, 1.0], "intensity": 2.0, "gravity": 0},
        "muzzleFlash": {"count": 3, "size": 0.02}
    })"));
    EXPECT_TRUE(r.warnings.empty()) << r.warnings.front();
    EXPECT_FALSE(r.projectileVisible);
    VfxBurstParams p;
    ASSERT_TRUE(RangedWeaponHost::impactBurst(r, &p));
    EXPECT_EQ(p.count, 6);
    EXPECT_FLOAT_EQ(p.size, 0.03f);
    EXPECT_LE(p.sizeVar, 0.03f) << "variation scales with the size, never larger than it";
    EXPECT_FLOAT_EQ(p.lifetime, 0.2f);
    EXPECT_FLOAT_EQ(p.speed, 1.5f);
    EXPECT_FLOAT_EQ(p.gravity, 0.0f);
    EXPECT_FLOAT_EQ(p.color.b, 1.0f);
    EXPECT_TRUE(p.light) << "the 'flash' preset's own light is kept";
    VfxBurstParams f;
    ASSERT_TRUE(RangedWeaponHost::muzzleFlashBurst(r, &f));
    EXPECT_EQ(f.count, 3);
    EXPECT_FLOAT_EQ(f.size, 0.02f);
    // Round-trips through toJson (the items API shows what is in effect).
    const auto back = RangedWeaponInfo::fromJson(r.toJson());
    EXPECT_FALSE(back.projectileVisible);
    EXPECT_EQ(back.impact.count, 6);
    EXPECT_EQ(back.impact.effect, "flash");
}

TEST(RangedPresentation, DisabledBurstsSpawnNothing) {
    const auto r = RangedWeaponInfo::fromJson(json::parse(R"({"impact": false, "muzzleFlash": {"enabled": false}})"));
    EXPECT_TRUE(r.warnings.empty());
    EXPECT_FALSE(RangedWeaponHost::impactBurst(r, nullptr));
    EXPECT_FALSE(RangedWeaponHost::muzzleFlashBurst(r, nullptr));
    // Legacy spelling still works: arrivalEffect "" = no impact.
    const auto legacy = RangedWeaponInfo::fromJson(json::parse(R"({"arrivalEffect": ""})"));
    EXPECT_FALSE(RangedWeaponHost::impactBurst(legacy, nullptr));
}

TEST(RangedPresentation, UnknownKeysAndBadTypesAreReported) {
    const auto r = RangedWeaponInfo::fromJson(json::parse(R"({
        "projectileVisible": "no",
        "impact": {"particles": 5, "size": "big"},
        "muzzleFlash": {"effect": "flash"}
    })"));
    ASSERT_EQ(r.warnings.size(), 4u);
    auto has = [&](const char* s) {
        for (const auto& w : r.warnings) if (w.find(s) != std::string::npos) return true;
        return false;
    };
    EXPECT_TRUE(has("projectileVisible must be a boolean"));
    EXPECT_TRUE(has("ranged.impact: unknown key 'particles'"));
    EXPECT_TRUE(has("ranged.impact.size must be a number"));
    EXPECT_TRUE(has("ranged.muzzleFlash: unknown key 'effect'"));
    EXPECT_TRUE(r.projectileVisible) << "a bad value keeps the default";
}

TEST(RangedPresentation, AnInvisibleProjectileStillArrivesAndSpawnsItsImpact) {
    VfxSystem vfx;
    VfxProjectileParams p;
    p.target = glm::vec3(0.0f, 0.0f, 5.0f);
    p.speed = 50.0f;
    p.visible = false;
    p.light = true;
    p.hasArrivalBurst = true;
    p.arrivalBurst.count = 7;
    int impacts = 0;
    auto drain = [&] { for (const auto& e : vfx.drainEvents()) impacts += e.type == VfxEvent::Type::Impact; };
    vfx.spawnProjectile(glm::vec3(0.0f), p);
    vfx.update(0.02f);
    drain();
    ASSERT_EQ(impacts, 0);
    EXPECT_EQ(vfx.getActiveCount(), 0u) << "no core or trail while in flight";
    for (int i = 0; i < 20 && impacts == 0; ++i) { vfx.update(0.02f); drain(); }
    EXPECT_EQ(impacts, 1);
    EXPECT_EQ(vfx.getActiveCount(), 7u) << "the authored impact burst, not the preset";
}
