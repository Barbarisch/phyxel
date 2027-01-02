#include <gtest/gtest.h>
#include "core/CombatSystem.h"
#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "scene/Entity.h"

using namespace Phyxel;
using namespace Phyxel::Core;

namespace {

// Simple test entity with health and position
class TestEntity : public Scene::Entity {
public:
    TestEntity(glm::vec3 pos, float maxHP = 100.0f) : m_health(maxHP) {
        position = pos;
    }
    void update(float) override {}
    void render(Graphics::RenderCoordinator*) override {}
    HealthComponent* getHealthComponent() override { return &m_health; }
    const HealthComponent* getHealthComponent() const override { return &m_health; }
    void setMoveVelocity(const glm::vec3& v) override { lastKnockback = v; }

    HealthComponent m_health;
    glm::vec3 lastKnockback{0};
};

} // anonymous namespace

// ============================================================================
// Basic Attack
// ============================================================================

TEST(CombatSystemTest, AttackHitsNearbyEntity) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));
    auto* targetPtr = target.get();

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 25.0f;
    params.reach = 3.0f;
    params.coneAngleDeg = 90.0f;

    auto events = combat.performAttack(params, registry);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].targetId, "target");
    EXPECT_FLOAT_EQ(events[0].amount, 25.0f);
    EXPECT_FLOAT_EQ(events[0].actualDamage, 25.0f);
    EXPECT_FALSE(events[0].killed);
    EXPECT_FLOAT_EQ(targetPtr->m_health.getHealth(), 75.0f);
}

TEST(CombatSystemTest, AttackDoesNotHitSelf) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    registry.registerEntity(attacker.get(), "attacker", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 50.0f;
    params.reach = 5.0f;

    auto events = combat.performAttack(params, registry);
    EXPECT_EQ(events.size(), 0u);
}

// ============================================================================
// Cone Check
// ============================================================================

TEST(CombatSystemTest, AttackMissesOutsideCone) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    // Target is behind the attacker
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, 2.0f));

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1); // facing -Z
    params.damage = 25.0f;
    params.reach = 5.0f;
    params.coneAngleDeg = 90.0f;

    auto events = combat.performAttack(params, registry);
    EXPECT_EQ(events.size(), 0u);
}

TEST(CombatSystemTest, AttackMissesOutOfRange) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -10.0f));

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 25.0f;
    params.reach = 3.0f; // Target is 10 away, reach is only 3

    auto events = combat.performAttack(params, registry);
    EXPECT_EQ(events.size(), 0u);
}

// A real swing starts at the hand or chest, about a metre above the attacker's feet; the target's position is its
// feet. A target one metre ahead must be hit by a 1 m reach from chest height (feedback 2026-12-21: the physical
// player attack played its clip and dealt nothing while the feet-origin API attack killed the same target).
TEST(CombatSystemTest, ChestHeightSwingReachesTheBodyNotTheFeet) {
    CombatSystem combat;
    EntityRegistry registry;
    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, 1.0f), 10.0f);
    auto* targetPtr = target.get();
    registry.registerEntity(attacker.get(), "player", "test");
    registry.registerEntity(target.get(), "hostile", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "player";
    params.attackerEntity = attacker.get();
    params.attackerPos = glm::vec3(0, 1.0f, 0);   // chest height, as the player's hit frame sends it
    params.attackerForward = glm::vec3(0, 0, 1);
    params.damage = 10.0f;
    params.reach = 1.0f;
    params.coneAngleDeg = 150.0f;

    auto events = combat.performAttack(params, registry);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_TRUE(events[0].killed);
    EXPECT_FLOAT_EQ(targetPtr->m_health.getHealth(), 0.0f);
}

// The body column must not stretch reach: the same swing still misses a target 1.5 m ahead, and one standing on a
// ledge whose feet are 3 m above the swing.
TEST(CombatSystemTest, BodyColumnDoesNotStretchReach) {
    CombatSystem combat;
    EntityRegistry registry;
    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto far = std::make_unique<TestEntity>(glm::vec3(0, 0, 1.5f));
    auto high = std::make_unique<TestEntity>(glm::vec3(0, 4.0f, 0.5f));
    registry.registerEntity(attacker.get(), "player", "test");
    registry.registerEntity(far.get(), "far", "test");
    registry.registerEntity(high.get(), "high", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "player";
    params.attackerEntity = attacker.get();
    params.attackerPos = glm::vec3(0, 1.0f, 0);
    params.attackerForward = glm::vec3(0, 0, 1);
    params.damage = 10.0f;
    params.reach = 1.0f;
    params.coneAngleDeg = 150.0f;
    EXPECT_TRUE(combat.performAttack(params, registry).empty());
}

// ============================================================================
// Invulnerability
// ============================================================================

TEST(CombatSystemTest, InvulnerabilityPreventsSecondHit) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 20.0f;
    params.reach = 3.0f;

    auto events1 = combat.performAttack(params, registry);
    EXPECT_EQ(events1.size(), 1u);

    auto events2 = combat.performAttack(params, registry);
    EXPECT_EQ(events2.size(), 0u); // Invulnerable
}

TEST(CombatSystemTest, InvulnerabilityExpiresAfterUpdate) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 20.0f;
    params.reach = 3.0f;

    combat.performAttack(params, registry);

    // Expire invulnerability
    combat.update(1.0f);

    auto events = combat.performAttack(params, registry);
    EXPECT_EQ(events.size(), 1u);
}

// ============================================================================
// External invulnerability query (dodge i-frames)
// ============================================================================

TEST(CombatSystemTest, InvulnerabilityQuerySkipsTarget) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));
    auto* targetPtr = target.get();

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    // Mid-dodge: the target reports invulnerable → hit is skipped.
    bool invulnerable = true;
    combat.setInvulnerabilityQuery(
        [&](const Scene::Entity* e) { return e == targetPtr && invulnerable; });

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 20.0f;
    params.reach = 3.0f;

    auto blocked = combat.performAttack(params, registry);
    EXPECT_EQ(blocked.size(), 0u);
    EXPECT_FLOAT_EQ(targetPtr->m_health.getHealth(), 100.0f);

    // i-frames end → the same attack now connects.
    invulnerable = false;
    auto hit = combat.performAttack(params, registry);
    ASSERT_EQ(hit.size(), 1u);
    EXPECT_FLOAT_EQ(targetPtr->m_health.getHealth(), 80.0f);
}

TEST(CombatSystemTest, InvulnerabilityQueryReceivesCandidateEntity) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));
    auto* targetPtr = target.get();

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    const Scene::Entity* seen = nullptr;
    combat.setInvulnerabilityQuery([&](const Scene::Entity* e) {
        seen = e;
        return false;  // don't block; just observe
    });

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 5.0f;
    params.reach = 3.0f;

    combat.performAttack(params, registry);
    EXPECT_EQ(seen, targetPtr);  // the query is consulted with the real target
}

// ============================================================================
// Kill
// ============================================================================

TEST(CombatSystemTest, KillSetsKilledFlag) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f), 20.0f);

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 50.0f;
    params.reach = 3.0f;

    auto events = combat.performAttack(params, registry);
    ASSERT_EQ(events.size(), 1u);
    EXPECT_TRUE(events[0].killed);
}

TEST(CombatSystemTest, DeadEntitiesAreSkipped) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));
    target->m_health.kill();

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 25.0f;
    params.reach = 3.0f;

    auto events = combat.performAttack(params, registry);
    EXPECT_EQ(events.size(), 0u);
}

// ============================================================================
// Knockback
// ============================================================================

TEST(CombatSystemTest, KnockbackApplied) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));
    auto* targetPtr = target.get();

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 10.0f;
    params.reach = 3.0f;
    params.knockbackForce = 5.0f;

    combat.performAttack(params, registry);
    // Knockback should be nonzero
    EXPECT_NE(glm::length(targetPtr->lastKnockback), 0.0f);
}

// ============================================================================
// Callback
// ============================================================================

TEST(CombatSystemTest, OnDamageCallbackFired) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(target.get(), "target", "test");

    int callCount = 0;
    combat.setOnDamage([&](const DamageEvent&) { callCount++; });

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 10.0f;
    params.reach = 3.0f;

    combat.performAttack(params, registry);
    EXPECT_EQ(callCount, 1);
}

// ============================================================================
// DamageEvent JSON
// ============================================================================

TEST(CombatSystemTest, DamageEventToJson) {
    DamageEvent e;
    e.attackerId = "a";
    e.targetId = "b";
    e.amount = 10.0f;
    e.actualDamage = 10.0f;
    e.type = DamageType::Physical;
    e.knockback = glm::vec3(1, 2, 3);
    e.killed = false;

    auto j = e.toJson();
    EXPECT_EQ(j["attackerId"], "a");
    EXPECT_EQ(j["targetId"], "b");
    EXPECT_FLOAT_EQ(j["amount"].get<float>(), 10.0f);
    EXPECT_FALSE(j["killed"].get<bool>());
}

// ============================================================================
// applyDamage — the single damage entry point (S2)
// ============================================================================

TEST(CombatSystemTest, ApplyDamageMutatesHealthAndReturnsEvent) {
    CombatSystem combat;
    TestEntity target(glm::vec3(0, 0, 0), 50.0f);

    auto ev = combat.applyDamage(&target, "target", 20.0f, "src");
    EXPECT_FLOAT_EQ(ev.actualDamage, 20.0f);
    EXPECT_FALSE(ev.killed);
    EXPECT_EQ(ev.attackerId, "src");
    EXPECT_EQ(ev.targetId, "target");
    EXPECT_FLOAT_EQ(target.m_health.getHealth(), 30.0f);
}

TEST(CombatSystemTest, ApplyDamageFiresOnDamageOnce) {
    CombatSystem combat;
    TestEntity target(glm::vec3(0, 0, 0));
    int calls = 0;
    combat.setOnDamage([&](const DamageEvent&) { calls++; });

    combat.applyDamage(&target, "target", 5.0f, "src");
    EXPECT_EQ(calls, 1);
}

TEST(CombatSystemTest, ApplyDamageKillSetsKilledFlag) {
    CombatSystem combat;
    TestEntity target(glm::vec3(0, 0, 0), 10.0f);

    auto ev = combat.applyDamage(&target, "target", 25.0f, "src");
    EXPECT_TRUE(ev.killed);
    EXPECT_FALSE(target.m_health.isAlive());
}

TEST(CombatSystemTest, ApplyDamageOnDeadOrNullIsNoOp) {
    CombatSystem combat;
    int calls = 0;
    combat.setOnDamage([&](const DamageEvent&) { calls++; });

    // Null target: safe no-op, no dispatch.
    auto evNull = combat.applyDamage(nullptr, "none", 5.0f, "src");
    EXPECT_FLOAT_EQ(evNull.actualDamage, 0.0f);

    // Already-dead target: no dispatch, no further damage.
    TestEntity dead(glm::vec3(0, 0, 0), 10.0f);
    dead.m_health.kill();
    auto evDead = combat.applyDamage(&dead, "dead", 5.0f, "src");
    EXPECT_FLOAT_EQ(evDead.actualDamage, 0.0f);
    EXPECT_FALSE(evDead.killed);

    EXPECT_EQ(calls, 0);
}

TEST(CombatSystemTest, ApplyDamageKnockbackOptional) {
    CombatSystem combat;
    TestEntity target(glm::vec3(0, 0, 0));

    // No knockback by default → velocity untouched.
    combat.applyDamage(&target, "target", 5.0f, "src");
    EXPECT_FLOAT_EQ(glm::length(target.lastKnockback), 0.0f);

    // Explicit knockback is applied.
    combat.update(1.0f);  // clear i-frames so the second hit lands
    combat.applyDamage(&target, "target", 5.0f, "src",
                       DamageType::Physical, glm::vec3(0, 0, 3.0f));
    EXPECT_NE(glm::length(target.lastKnockback), 0.0f);
}

// Shared health store: two "entities" pointing at one HealthComponent (the
// player + HUD/respawn unification) take damage once, not twice.
TEST(CombatSystemTest, SharedHealthStoreIsSingleSource) {
    CombatSystem combat;
    HealthComponent shared(100.0f);

    // A second entity whose health is the SAME object (mirrors the player
    // character sharing Application::playerHealth via setHealthComponent).
    class SharedEntity : public Scene::Entity {
    public:
        explicit SharedEntity(HealthComponent* h) : m_h(h) {}
        void update(float) override {}
        void render(Graphics::RenderCoordinator*) override {}
        HealthComponent* getHealthComponent() override { return m_h; }
        const HealthComponent* getHealthComponent() const override { return m_h; }
        HealthComponent* m_h;
    } ent(&shared);

    combat.applyDamage(&ent, "player", 30.0f, "goblin");
    EXPECT_FLOAT_EQ(shared.getHealth(), 70.0f);  // decremented exactly once
}

// ============================================================================
// Multiple Targets
// ============================================================================

TEST(CombatSystemTest, HitsMultipleTargetsInCone) {
    CombatSystem combat;
    EntityRegistry registry;

    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto t1 = std::make_unique<TestEntity>(glm::vec3(-0.5f, 0, -1.0f));
    auto t2 = std::make_unique<TestEntity>(glm::vec3(0.5f, 0, -1.0f));

    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(t1.get(), "t1", "test");
    registry.registerEntity(t2.get(), "t2", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 15.0f;
    params.reach = 5.0f;
    params.coneAngleDeg = 120.0f;

    auto events = combat.performAttack(params, registry);
    EXPECT_EQ(events.size(), 2u);
}

// ============================================================================
// Combat audio — real PCM through the real AudioSystem + SoundRegistry +
// CombatSystem chain (deviceless render; the AudioSystemTest instrument).
// Damage must SOUND: impact+grunt on a survivable hit, death scream on a kill,
// all 3D at the target. No registry wired = silent, no crash (old behavior).
// ============================================================================

#include "core/AudioSystem.h"
#include "core/SoundRegistry.h"
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <vector>

namespace {
std::string combatCatalogPath() {
    for (const char* p : {"resources/sounds/sounds.json", "../resources/sounds/sounds.json",
                          "../../resources/sounds/sounds.json", "../../../resources/sounds/sounds.json"}) {
        if (std::filesystem::exists(p)) return p;
    }
    return "";
}

double stereoRmsOf(AudioSystem& audio, double seconds) {
    const size_t frames = static_cast<size_t>(seconds * 48000);
    std::vector<float> buf(frames * 2, 0.0f);
    size_t done = 0;
    while (done < frames) {
        size_t got = audio.renderFrames(buf.data() + done * 2, std::min<size_t>(480, frames - done));
        if (got == 0) break;
        done += got;
    }
    double sum = 0.0;
    for (size_t i = 0; i < done * 2; ++i) sum += double(buf[i]) * double(buf[i]);
    return done ? std::sqrt(sum / double(done * 2)) : 0.0;
}
} // namespace

TEST(CombatSystemTest, DamageEmitsAudibleImpactAndDeathScream) {
    std::string catalog = combatCatalogPath();
    ASSERT_FALSE(catalog.empty()) << "sounds.json not found from test cwd";

    AudioSystem audio;
    AudioSystemConfig cfg;
    cfg.deviceless = true; cfg.sampleRate = 48000; cfg.channels = 2;
    ASSERT_TRUE(audio.initialize(cfg));
    audio.update(glm::vec3(0.0f), glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));

    SoundRegistry registry;
    registry.setAudioSystem(&audio);
    ASSERT_TRUE(registry.load(catalog));
    ASSERT_TRUE(registry.hasEvent("combat.impact.flesh"));
    ASSERT_TRUE(registry.hasEvent("combat.death.scream"));

    CombatSystem combat;
    combat.setSoundRegistry(&registry);
    EntityRegistry entities;

    auto target = std::make_unique<TestEntity>(glm::vec3(-3.0f, 0, 0), 100.0f);
    entities.registerEntity(target.get(), "victim", "test");

    // Survivable hit: impact + pain grunt must render real signal.
    combat.applyDamage(target.get(), "victim", 30.0f, "attacker",
                       DamageType::Physical, glm::vec3(0.0f), "");
    EXPECT_GT(stereoRmsOf(audio, 0.6), 1e-5) << "survivable hit rendered silence";

    // Drain, then the kill: death scream must render.
    stereoRmsOf(audio, 3.0);
    audio.update(glm::vec3(0.0f), glm::vec3(0, 0, -1), glm::vec3(0, 1, 0));
    combat.applyDamage(target.get(), "victim", 999.0f, "attacker",
                       DamageType::Physical, glm::vec3(0.0f), "");
    EXPECT_GT(stereoRmsOf(audio, 0.8), 1e-5) << "kill rendered silence (no death scream)";

    audio.shutdown();
}

TEST(CombatSystemTest, NoSoundRegistryMeansSilentCombatNotCrash) {
    CombatSystem combat;  // no registry wired
    EntityRegistry entities;
    auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, -1), 50.0f);
    entities.registerEntity(target.get(), "t", "test");
    auto ev = combat.applyDamage(target.get(), "t", 60.0f, "a",
                                 DamageType::Physical, glm::vec3(0.0f), "");
    EXPECT_TRUE(ev.killed);  // combat itself unaffected by absent audio
}

// Feedback 2026-12-17: a fighter's swing killed its own squad-mate standing beside the player.
TEST(CombatSystemTest, AttackSkipsSameFactionAlliesButHitsOthers) {
    CombatSystem combat;
    EntityRegistry registry;
    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto ally = std::make_unique<TestEntity>(glm::vec3(0.3f, 0, -1.0f));
    auto enemy = std::make_unique<TestEntity>(glm::vec3(-0.3f, 0, -1.0f));
    auto bystander = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.2f));
    attacker->setFaction("boarders");
    ally->setFaction("boarders");
    enemy->setFaction("crew");
    bystander->setFaction(Scene::Entity::kNeutralFaction);
    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(ally.get(), "ally", "test");
    registry.registerEntity(enemy.get(), "enemy", "test");
    registry.registerEntity(bystander.get(), "bystander", "test");

    CombatSystem::AttackParams params;
    params.attackerId = "attacker";   // no attackerEntity pointer: the faction comes from the registry
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 25.0f;
    params.reach = 3.0f;
    params.coneAngleDeg = 120.0f;
    auto events = combat.performAttack(params, registry);
    std::vector<std::string> hit;
    for (const auto& e : events) hit.push_back(e.targetId);
    EXPECT_EQ(std::count(hit.begin(), hit.end(), "ally"), 0);
    EXPECT_EQ(std::count(hit.begin(), hit.end(), "enemy"), 1);
    EXPECT_EQ(std::count(hit.begin(), hit.end(), "bystander"), 1);   // "neutral" is no side: still strikable
    EXPECT_FLOAT_EQ(ally->m_health.getHealth(), 100.0f);
}

// An unaligned attacker (no faction) is hostile to everyone, its own kind included -- unchanged.
TEST(CombatSystemTest, UnalignedAttackerStillHitsUnalignedNeighbour) {
    CombatSystem combat;
    EntityRegistry registry;
    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto other = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));
    registry.registerEntity(attacker.get(), "attacker", "test");
    registry.registerEntity(other.get(), "other", "test");
    CombatSystem::AttackParams params;
    params.attackerId = "attacker";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 10.0f;
    params.reach = 3.0f;
    params.coneAngleDeg = 90.0f;
    EXPECT_EQ(combat.performAttack(params, registry).size(), 1u);
}

// An attack with no given direction swings the way the attacker FACES -- the direction a physical swing goes -- and the
// entity readback reports that facing, so a harness placing a target "in front" puts it where a swing reaches
// (feedback 2026-12-21: the API attack defaulted to -Z, hit a target behind the player that a real click missed).
TEST(CombatSystemTest, FacingDrivesTheDefaultSwingAndIsReported) {
    CombatSystem combat;
    EntityRegistry registry;
    auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    attacker->setRotation(glm::angleAxis(glm::radians(90.0f), glm::vec3(0, 1, 0)));   // turned to face +X
    auto ahead  = std::make_unique<TestEntity>(glm::vec3(1.0f, 0, 0));
    auto behind = std::make_unique<TestEntity>(glm::vec3(0, 0, -1.0f));
    auto* aheadPtr = ahead.get();
    auto* behindPtr = behind.get();
    auto* attackerPtr = attacker.get();
    registry.registerEntity(attackerPtr, "attacker", "test");
    registry.registerEntity(aheadPtr, "ahead", "test");
    registry.registerEntity(behindPtr, "behind", "test");

    const glm::vec3 f = attackerPtr->getFacing();
    EXPECT_NEAR(f.x, 1.0f, 1e-4f);
    EXPECT_NEAR(f.z, 0.0f, 1e-4f);
    const auto j = registry.entityToJson("attacker");
    ASSERT_TRUE(j.contains("facing"));
    EXPECT_NEAR(j["facing"]["x"].get<float>(), 1.0f, 1e-4f);
    EXPECT_NEAR(j["facing_yaw_deg"].get<float>(), 90.0f, 1e-3f);

    CombatSystem::AttackParams p;
    p.attackerId = "attacker";
    p.attackerEntity = attackerPtr;
    p.attackerPos = attackerPtr->getPosition();
    p.attackerForward = attackerPtr->getFacing();
    p.damage = 5.0f;
    p.reach = 1.5f;
    p.coneAngleDeg = 90.0f;
    const auto hits = combat.performAttack(p, registry);
    ASSERT_EQ(hits.size(), 1u);
    EXPECT_EQ(hits[0].targetId, "ahead");
    EXPECT_FLOAT_EQ(behindPtr->getHealthComponent()->getHealth(), 100.0f);

    registry.unregisterEntity("attacker");
    registry.unregisterEntity("ahead");
    registry.unregisterEntity("behind");
}

// A swing's hand can stay near the chest (EndarSpire2's g2a1 sword clip, feedback 2026-12-24): the hand sphere
// misses a target the item's authored reach covers from the body. The body test lands it; without it, a miss.
TEST(CombatSystemTest, TheItemsReachFromTheBodyLandsWhenTheHandStaysBack) {
    for (const bool withBody : {false, true}) {
        CombatSystem combat;
        EntityRegistry registry;
        auto attacker = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
        auto target = std::make_unique<TestEntity>(glm::vec3(0, 0, 1.1f), 20.0f);
        registry.registerEntity(attacker.get(), "attacker", "test");
        registry.registerEntity(target.get(), "target", "test");

        CombatSystem::AttackParams p;
        p.attackerId = "attacker";
        p.attackerEntity = attacker.get();
        p.attackerPos = glm::vec3(-0.24f, 1.05f, 0.02f);   // the hand at the hit frame, beside the chest
        p.attackerForward = glm::vec3(0, 0, 1);
        p.damage = 2.0f;
        p.reach = 1.08f;                                   // 0.6 x the sword's 1.8 m, from the hand
        p.coneAngleDeg = 150.0f;
        if (withBody) { p.bodyOrigin = glm::vec3(0, 1.0f, 0); p.bodyReach = 1.8f; }

        const auto events = combat.performAttack(p, registry);
        EXPECT_EQ(events.size(), withBody ? 1u : 0u) << (withBody ? "body reach" : "hand only");
    }
}

// EndarSpire2 2027-01-02: "republic" allies listed player_side:true hit the faction-less player beside them, then
// hunted and killed them after combat_victory. An encounter records each combatant's side on the entity; same side
// never hits and is never hostile, during the fight and after it.
#include "core/HostActions.h"
#include "core/Party.h"
TEST(CombatSystemTest, EncounterAlliesNeverHitOrHuntThePlayer) {
    CombatSystem combat;
    EntityRegistry registry;
    auto ally = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto player = std::make_unique<TestEntity>(glm::vec3(0.3f, 0, -1.0f));
    auto boarder = std::make_unique<TestEntity>(glm::vec3(-0.3f, 0, -1.0f));
    ally->setFaction("republic");        // the player has no faction: "hostile to all" on factions alone
    boarder->setFaction("boarders");
    registry.registerEntity(ally.get(), "npc_Trask", "test");
    registry.registerEntity(player.get(), "player", "test");
    registry.registerEntity(boarder.get(), "npc_Boarder", "test");

    EXPECT_TRUE(ally->hostileTo(*player)) << "before any encounter the factions alone decide (unchanged)";

    CombatDirector::Combatant a; a.entityId = "npc_Trask"; a.isPlayerSide = true;
    CombatDirector::Combatant e; e.entityId = "npc_Boarder"; e.isPlayerSide = false;
    HostActions::assignCombatSides({a, e}, &registry);   // the player is unlisted: it still joins the player side
    EXPECT_EQ(player->combatSide(), "player");
    EXPECT_FALSE(ally->hostileTo(*player)) << "an ally never targets the player";
    EXPECT_FALSE(player->hostileTo(*ally));
    EXPECT_TRUE(ally->hostileTo(*boarder));

    CombatSystem::AttackParams params;
    params.attackerId = "npc_Trask";
    params.attackerPos = glm::vec3(0, 0, 0);
    params.attackerForward = glm::vec3(0, 0, -1);
    params.damage = 25.0f;
    params.reach = 3.0f;
    params.coneAngleDeg = 150.0f;
    std::vector<std::string> hit;
    for (const auto& ev : combat.performAttack(params, registry)) hit.push_back(ev.targetId);
    EXPECT_EQ(std::count(hit.begin(), hit.end(), "player"), 0) << "the swing at the boarder spares the player beside it";
    EXPECT_EQ(std::count(hit.begin(), hit.end(), "npc_Boarder"), 1);
    EXPECT_FLOAT_EQ(player->m_health.getHealth(), 100.0f);
}

// EndarSpire2 2027-01-02 (full cold route): a party companion outside any encounter has no faction, so it was
// "hostile to everyone" and kept attacking the player after victory. Party members join the player's side.
TEST(CombatSystemTest, PartyMembersAreOnThePlayersSideOutsideEncounters) {
    EntityRegistry registry;
    auto trask = std::make_unique<TestEntity>(glm::vec3(0, 0, 0));
    auto player = std::make_unique<TestEntity>(glm::vec3(1, 0, 0));
    auto boarder = std::make_unique<TestEntity>(glm::vec3(2, 0, 0));
    boarder->setFaction("boarders");
    registry.registerEntity(trask.get(), "npc_Trask", "test");
    registry.registerEntity(player.get(), "player", "test");
    registry.registerEntity(boarder.get(), "npc_Boarder", "test");
    EXPECT_TRUE(trask->hostileTo(*player)) << "no faction, no side: hostile to everyone (the bug)";

    Party party;
    party.addMember("player", "Player", 1);
    party.addMember("npc_Trask", "Trask", 1);
    HostActions::syncPartySides(party, &registry, "player");
    EXPECT_FALSE(trask->hostileTo(*player));
    EXPECT_FALSE(player->hostileTo(*trask));
    EXPECT_TRUE(trask->hostileTo(*boarder)) << "still fights the other side";

    // An encounter's own assignment is kept: the sync only fills an empty side.
    boarder->setCombatSide("enemy");
    party.addMember("npc_Boarder", "Turncoat", 1);
    HostActions::syncPartySides(party, &registry, "player");
    EXPECT_EQ(boarder->combatSide(), "enemy");
}
