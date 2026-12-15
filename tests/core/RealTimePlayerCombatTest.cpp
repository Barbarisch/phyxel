#include <gtest/gtest.h>

#include "core/CombatDirector.h"
#include "core/CombatSystem.h"
#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "core/RealTimePlayerCombat.h"
#include "scene/Entity.h"

using namespace Phyxel;
using namespace Phyxel::Core;

namespace {
class TestEntity final : public Scene::Entity {
public:
    explicit TestEntity(glm::vec3 position, float hp = 40.0f)
        : health(hp) { setPosition(position); }
    void update(float) override {}
    void render(Graphics::RenderCoordinator*) override {}
    HealthComponent* getHealthComponent() override { return &health; }
    const HealthComponent* getHealthComponent() const override { return &health; }
    HealthComponent health;
};

class TestBody final : public ITurnActorBody {
public:
    explicit TestBody(TestEntity& entity) : entity(entity) {}
    glm::vec3 position() const override { return entity.getPosition(); }
    float stepToward(const glm::vec3& target, float dt) override {
        if (frozen) return 0.0f;
        glm::vec3 from = entity.getPosition();
        glm::vec3 delta = target - from; delta.y = 0.0f;
        const float distance = glm::length(delta);
        const float step = std::min(distance, 4.0f * dt);
        if (distance > 1e-4f) entity.setPosition(from + delta / distance * step);
        return step;
    }
    void stop() override { stopped = true; }
    void beginAttack(const glm::vec3&) override {
        attacking = true;
        attackTicks = 2;
        ++attacks;
    }
    bool isAttacking() const override { return attacking; }
    void animate() {
        if (attackTicks > 0 && --attackTicks == 0) attacking = false;
    }
    TestEntity& entity;
    bool attacking = false;
    bool stopped = false;
    bool frozen = false;
    int attackTicks = 0;
    int attacks = 0;
};

struct CombatRig {
    CombatDirector director;
    EntityRegistry registry;
    CombatSystem damage;
    TestEntity player{{0, 0, 0}, 50.0f};
    TestEntity enemy{{5, 0, 0}, 40.0f};
    TestEntity ally{{2, 0, 0}, 40.0f};
    TestBody body{player};
    RealTimePlayerCombat combat;

    CombatRig() {
        DiceSystem::setSeed(7);
        registry.registerEntity(&player, "player", "animated");
        registry.registerEntity(&enemy, "enemy", "npc");
        registry.registerEntity(&ally, "ally", "npc");
        director.setMode(CombatMode::RealTime);
        director.beginEncounter({{"player", true}, {"ally", true}, {"enemy", false}});
        combat.setCombatDirector(&director);
        combat.setEntityRegistry(&registry);
        combat.setCombatSystem(&damage);
        combat.setBodyProvider([this](Scene::Entity*) -> ITurnActorBody* { return &body; });
        combat.setPlayerEntityId("player");
        combat.setAttackBonus(20);
        combat.setDamageDice("1d4+5");
    }

    void tick(float dt = 0.1f) {
        body.animate();
        combat.tick(dt);
    }
};
} // namespace

TEST(RealTimePlayerCombatTest, QueuedAttackApproachesAnimatesAndDamages) {
    CombatRig rig;
    ASSERT_TRUE(rig.combat.queueAttack("enemy"));
    EXPECT_FALSE(rig.combat.queueAttack("ally"));
    for (int i = 0; i < 100 && rig.enemy.health.getHealth() == 40.0f; ++i) rig.tick();
    EXPECT_EQ(rig.body.attacks, 1);
    EXPECT_LT(rig.enemy.health.getHealth(), 40.0f);
    EXPECT_EQ(rig.combat.state(), RealTimePlayerCombat::State::Idle);
    const auto telemetry = rig.combat.telemetry();
    EXPECT_EQ(telemetry["events"].back()["type"], "hit");
    EXPECT_GT(telemetry["events"].back()["damage"].get<float>(), 0.0f);
}

TEST(RealTimePlayerCombatTest, TacticalPauseAcceptsQueueButFreezesExecution) {
    CombatRig rig;
    ASSERT_TRUE(rig.combat.setPaused(true));
    ASSERT_TRUE(rig.combat.queueAttack("enemy"));
    const glm::vec3 before = rig.player.getPosition();
    for (int i = 0; i < 20; ++i) rig.tick();
    EXPECT_EQ(rig.player.getPosition(), before);
    EXPECT_EQ(rig.body.attacks, 0);
    EXPECT_EQ(rig.combat.queuedCount(), 1u);
    ASSERT_TRUE(rig.combat.setPaused(false));
    for (int i = 0; i < 100 && rig.enemy.health.getHealth() == 40.0f; ++i) rig.tick();
    EXPECT_LT(rig.enemy.health.getHealth(), 40.0f);
}

TEST(RealTimePlayerCombatTest, QueueIsBoundedAndClearedWhenEncounterEnds) {
    CombatRig rig;
    rig.combat.setMaxQueuedActions(2);
    EXPECT_TRUE(rig.combat.queueAttack("enemy"));
    EXPECT_TRUE(rig.combat.queueAttack("enemy"));
    EXPECT_FALSE(rig.combat.queueAttack("enemy"));
    rig.director.endEncounter();
    rig.tick();
    EXPECT_FALSE(rig.combat.active());
    EXPECT_FALSE(rig.combat.paused());
    EXPECT_EQ(rig.combat.queuedCount(), 0u);
}

TEST(RealTimePlayerCombatTest, NearestEnemyAndSelectedAttackUseEncounterSides) {
    CombatRig rig;
    EXPECT_EQ(rig.combat.nearestEnemy(), "enemy");
    rig.combat.setSelectedTarget("ally");
    EXPECT_TRUE(rig.combat.selectedTarget().empty());
    EXPECT_TRUE(rig.combat.queueSelectedAttack());
    EXPECT_EQ(rig.combat.selectedTarget(), "enemy");
}

TEST(RealTimePlayerCombatTest, TemporaryApproachStallReplansAndStillAttacks) {
    CombatRig rig;
    int plans = 0;
    rig.combat.setPathProvider([&](const glm::vec3&, const glm::vec3& to) {
        ++plans;
        return std::vector<glm::vec3>{to};
    });
    rig.body.frozen = true;
    ASSERT_TRUE(rig.combat.queueAttack("enemy"));
    for (int i = 0; i < 40 && plans < 2; ++i) rig.tick();
    ASSERT_EQ(plans, 2) << "the first stall must replan instead of cancelling";
    EXPECT_EQ(rig.combat.state(), RealTimePlayerCombat::State::Approaching);
    rig.body.frozen = false;
    for (int i = 0; i < 100 && rig.enemy.health.getHealth() == 40.0f; ++i) rig.tick();
    EXPECT_LT(rig.enemy.health.getHealth(), 40.0f);
}

TEST(RealTimePlayerCombatTest, PermanentApproachStallHasBoundedReadableFailure) {
    CombatRig rig;
    int plans = 0;
    rig.combat.setPathProvider([&](const glm::vec3&, const glm::vec3& to) {
        ++plans;
        return std::vector<glm::vec3>{to};
    });
    rig.body.frozen = true;
    ASSERT_TRUE(rig.combat.queueAttack("enemy"));
    for (int i = 0; i < 100 && rig.combat.queuedCount() > 0; ++i) rig.tick();
    EXPECT_EQ(plans, 3) << "one initial route plus exactly two retries";
    EXPECT_EQ(rig.combat.state(), RealTimePlayerCombat::State::Idle);
    EXPECT_EQ(rig.combat.queuedCount(), 0u);
    const auto events = rig.combat.telemetry()["events"];
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.back()["type"], "cancelled");
    EXPECT_EQ(events.back()["reason"], "approach stalled after replans");
}

TEST(RealTimePlayerCombatTest, MissingApproachRouteCancelsImmediatelyAndExplainsWhy) {
    CombatRig rig;
    rig.combat.setPathProvider([](const glm::vec3&, const glm::vec3&) {
        return std::vector<glm::vec3>{};
    });
    ASSERT_TRUE(rig.combat.queueAttack("enemy"));
    rig.tick();
    EXPECT_EQ(rig.combat.state(), RealTimePlayerCombat::State::Idle);
    const auto events = rig.combat.telemetry()["events"];
    ASSERT_FALSE(events.empty());
    EXPECT_EQ(events.back()["type"], "cancelled");
    EXPECT_EQ(events.back()["reason"], "no approach route");
}
