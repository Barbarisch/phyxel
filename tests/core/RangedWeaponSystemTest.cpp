#include <gtest/gtest.h>

#include "core/CombatSystem.h"
#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "core/RangedWeaponSystem.h"
#include "scene/Entity.h"

using namespace Phyxel;
using namespace Phyxel::Core;

namespace {
class ShotEntity final : public Scene::Entity {
public:
    explicit ShotEntity(glm::vec3 at, float hp = 100.0f) : health(hp) { position = at; }
    void update(float) override {}
    void render(Graphics::RenderCoordinator*) override {}
    HealthComponent* getHealthComponent() override { return &health; }
    const HealthComponent* getHealthComponent() const override { return &health; }
    void setMoveVelocity(const glm::vec3& v) override { knockback = v; }
    HealthComponent health;
    glm::vec3 knockback{0.0f};
};

struct ShotRig {
    EntityRegistry registry;
    CombatSystem combat;
    ShotEntity attacker{{0.0f, 0.0f, 0.0f}};
    ShotEntity target{{0.0f, 0.0f, 10.0f}};
    RangedWeaponSystem ranged{&registry, &combat};

    ShotRig() {
        registry.registerEntity(&attacker, "attacker", "animated");
        registry.registerEntity(&target, "target", "npc");
    }
    RangedShot shot() const {
        RangedShot s;
        s.sourceId = "attacker";
        s.targetId = "target";
        s.weaponId = "test_blaster";
        s.position = {0.0f, 0.9f, 0.0f};
        s.initialTarget = {0.0f, 0.9f, 10.0f};
        s.targetOffset = {0.0f, 0.9f, 0.0f};
        s.speed = 10.0f;
        s.maxDistance = 20.0f;
        s.damage = 12.0f;
        s.impactRadius = 0.2f;
        return s;
    }
};
} // namespace

TEST(RangedWeaponSystemTest, DamageArrivesAfterTravelNotAtLaunch) {
    ShotRig r;
    int launchCount = 0;
    r.ranged.setLaunchCallback([&](const RangedShot& s) {
        ++launchCount;
        EXPECT_EQ(s.weaponId, "test_blaster");
        EXPECT_EQ(s.color, glm::vec3(1.0f, 0.18f, 0.08f));
        return std::string("visual_test_1");
    });
    ASSERT_FALSE(r.ranged.fire(r.shot()).empty());
    EXPECT_EQ(launchCount, 1);
    EXPECT_FLOAT_EQ(r.target.health.getHealth(), 100.0f);
    r.ranged.update(0.5f);
    EXPECT_FLOAT_EQ(r.target.health.getHealth(), 100.0f);
    EXPECT_EQ(r.ranged.activeCount(), 1u);
    r.ranged.update(0.5f);
    EXPECT_FLOAT_EQ(r.target.health.getHealth(), 88.0f);
    EXPECT_EQ(r.ranged.activeCount(), 0u);
    const auto events = r.ranged.drainEvents();
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events.front().type, RangedShotEvent::Type::Launched);
    EXPECT_EQ(events.front().visualId, "visual_test_1");
    EXPECT_EQ(events.back().type, RangedShotEvent::Type::Impact);
    EXPECT_FLOAT_EQ(events.back().damage.actualDamage, 12.0f);
}

TEST(RangedWeaponSystemTest, MovingTargetIsTracked) {
    ShotRig r;
    auto shot = r.shot();
    shot.speed = 5.0f;
    ASSERT_FALSE(r.ranged.fire(shot).empty());
    r.ranged.update(1.0f);
    r.target.setPosition({4.0f, 0.0f, 10.0f});
    for (int i = 0; i < 8 && r.ranged.activeCount(); ++i) r.ranged.update(0.5f);
    EXPECT_FLOAT_EQ(r.target.health.getHealth(), 88.0f);
}

TEST(RangedWeaponSystemTest, RangeAndWorldBlockersRefuseOrStopShots) {
    ShotRig r;
    auto tooShort = r.shot();
    tooShort.maxDistance = 4.0f;
    EXPECT_TRUE(r.ranged.fire(tooShort).empty());

    int checks = 0;
    r.ranged.setSegmentClearQuery([&](const glm::vec3&, const glm::vec3&) {
        return ++checks < 3;
    });
    ASSERT_FALSE(r.ranged.fire(r.shot()).empty());
    r.ranged.update(0.2f);
    r.ranged.update(0.2f);
    EXPECT_FLOAT_EQ(r.target.health.getHealth(), 100.0f);
    EXPECT_EQ(r.ranged.activeCount(), 0u);
    const auto events = r.ranged.drainEvents();
    ASSERT_EQ(events.back().type, RangedShotEvent::Type::Blocked);
}

TEST(RangedWeaponSystemTest, CombatInvulnerabilityAppliesToProjectiles) {
    ShotRig r;
    auto first = r.shot();
    first.speed = 100.0f;
    ASSERT_FALSE(r.ranged.fire(first).empty());
    r.ranged.update(0.2f);
    EXPECT_FLOAT_EQ(r.target.health.getHealth(), 88.0f);
    EXPECT_TRUE(r.ranged.fire(first).empty()) << "post-hit i-frames reject a second launch";
    r.combat.update(0.6f);
    EXPECT_FALSE(r.ranged.fire(first).empty());
}

TEST(RangedWeaponSystemTest, TelemetryIsNonDestructiveAndIncremental) {
    ShotRig r;
    auto shot = r.shot();
    shot.speed = 100.0f;
    shot.light = true;
    shot.lightRadius = 4.25f;
    ASSERT_FALSE(r.ranged.fire(shot).empty());

    auto launched = r.ranged.telemetry();
    EXPECT_EQ(launched["active_count"], 1);
    EXPECT_EQ(launched["totals"]["launched"], 1);
    EXPECT_EQ(launched["totals"]["impacts"], 0);
    ASSERT_EQ(launched["events"].size(), 1u);
    EXPECT_EQ(launched["events"][0]["type"], "launched");
    EXPECT_EQ(launched["events"][0]["weapon_id"], "test_blaster");
    EXPECT_EQ(launched["events"][0]["visual_id"], "");
    EXPECT_TRUE(launched["events"][0]["light"].get<bool>());
    EXPECT_TRUE(launched["active"][0]["light"].get<bool>());
    EXPECT_FLOAT_EQ(launched["active"][0]["light_radius"].get<float>(), 4.25f);
    const uint64_t launchSequence = launched["last_sequence"].get<uint64_t>();

    // Reading telemetry must not consume the event stream.
    EXPECT_EQ(r.ranged.telemetry()["events"].size(), 1u);
    r.ranged.update(0.2f);
    auto impact = r.ranged.telemetry(launchSequence);
    EXPECT_EQ(impact["active_count"], 0);
    EXPECT_EQ(impact["totals"]["impacts"], 1);
    EXPECT_FLOAT_EQ(impact["totals"]["damage"].get<float>(), 12.0f);
    ASSERT_EQ(impact["events"].size(), 1u);
    EXPECT_EQ(impact["events"][0]["type"], "impact");
    EXPECT_FLOAT_EQ(
        impact["events"][0]["damage"]["actualDamage"].get<float>(), 12.0f);

    r.ranged.clear();
    auto cleared = r.ranged.telemetry();
    EXPECT_EQ(cleared["last_sequence"], 0);
    EXPECT_EQ(cleared["totals"]["launched"], 0);
}

TEST(RangedWeaponSystemTest, SemanticMuzzleAndAudioCuesAreOrderedTelemetry) {
    ShotRig r;
    r.ranged.recordCue("attacker", "target", "test_blaster", "ranged_draw");
    r.ranged.recordCue("attacker", "target", "test_blaster", "ranged_aim");
    r.ranged.recordCue("attacker", "target", "test_blaster", "ranged_release");
    r.ranged.recordCue("attacker", "target", "test_blaster", "muzzle_flash");
    r.ranged.recordCue("attacker", "target", "test_blaster", "firearm_audio");

    const auto telemetry = r.ranged.telemetry();
    EXPECT_EQ(telemetry["totals"]["cues"], 5);
    ASSERT_EQ(telemetry["events"].size(), 5u);
    EXPECT_EQ(telemetry["events"][0]["cue"], "ranged_draw");
    EXPECT_EQ(telemetry["events"][2]["cue"], "ranged_release");
    EXPECT_EQ(telemetry["events"][3]["cue"], "muzzle_flash");
    EXPECT_EQ(telemetry["events"][4]["cue"], "firearm_audio");
}
