// W4 of docs/WeaponProperties.md: on-hit conditions land on the target and stop it acting, regeneration heals the
// wielder only while equipped, and `requires` refuses (or penalises) an unqualified wielder.
#include <gtest/gtest.h>

#include "core/CombatSystem.h"
#include "core/EntityRegistry.h"
#include "core/GameDefinitionLoader.h"
#include "core/HealthComponent.h"
#include "core/WeaponProfile.h"
#include "core/WeaponRequirements.h"
#include "scene/Entity.h"

using namespace Phyxel;
using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
class Dummy : public Scene::Entity {
public:
    explicit Dummy(glm::vec3 pos, float hp = 100.0f) : m_health(hp) { position = pos; }
    void update(float) override {}
    void render(Graphics::RenderCoordinator*) override {}
    HealthComponent* getHealthComponent() override { return &m_health; }
    const HealthComponent* getHealthComponent() const override { return &m_health; }
    void setMoveVelocity(const glm::vec3&) override {}
    HealthComponent m_health;
};

WeaponProfile parse(const char* text) {
    WeaponProfile p = WeaponProfile::parse(json::parse(text));
    EXPECT_TRUE(p.valid()) << (p.errors.empty() ? "" : p.errors[0]);
    return p;
}

struct Arena {
    CombatSystem combat;
    EntityRegistry registry;
    Dummy attacker{{0, 0, 0}};
    Dummy target{{0, 0, 1.0f}};
    Arena() {
        registry.registerEntity(&attacker, "attacker", "test");
        registry.registerEntity(&target, "target", "test");
    }
    std::vector<DamageEvent> swing(const WeaponProfile& w, std::vector<json>* log = nullptr) {
        CombatSystem::AttackParams p;
        p.attackerId = "attacker";
        p.attackerEntity = &attacker;
        p.attackerPos = {0, 0, 0};
        p.attackerForward = {0, 0, 1};
        p.damage = 6.0f;
        p.reach = 2.0f;
        p.coneAngleDeg = 120.0f;
        p.weapon = &w;
        p.weaponItemId = "stun_baton";
        p.strikeLog = log;
        return combat.performAttack(p, registry);
    }
};
} // namespace

TEST(WeaponEffects, OnHitStunLandsOnTheTargetAndStopsItActing) {
    Arena a;
    const WeaponProfile baton = parse(R"({"damage":[{"dice":"2","type":"Bludgeoning"}],
                                          "onHit":[{"condition":"Stunned","seconds":3}]})");
    std::vector<json> fired;
    a.combat.setOnCondition([&](const json& e) { fired.push_back(e); });
    std::vector<json> log;
    auto ev = a.swing(baton, &log);
    ASSERT_EQ(ev.size(), 1u);
    EXPECT_TRUE(a.combat.conditions().hasCondition("target", Condition::Stunned));
    EXPECT_TRUE(a.combat.isActionBlocked("target"));
    EXPECT_FALSE(a.combat.isActionBlocked("attacker"));
    ASSERT_EQ(fired.size(), 1u);
    EXPECT_EQ(fired[0]["condition"], "Stunned");
    EXPECT_EQ(fired[0]["sourceId"], "attacker");
    EXPECT_EQ(fired[0]["item"], "stun_baton");
    ASSERT_EQ(log.size(), 1u);
    ASSERT_TRUE(log[0].contains("conditionsApplied"));
    EXPECT_EQ(log[0]["conditionsApplied"].size(), 1u);
    const json shown = a.combat.conditionsJson("target");
    ASSERT_EQ(shown.size(), 1u);
    EXPECT_EQ(shown[0]["type"], "Stunned");

    a.combat.update(2.9f);
    EXPECT_TRUE(a.combat.isActionBlocked("target")) << "still 0.1 s of stun left";
    a.combat.update(0.2f);
    EXPECT_FALSE(a.combat.isActionBlocked("target")) << "the 3 s stun expired";
}

TEST(WeaponEffects, ASavedOnHitAppliesNothing) {
    Arena a;
    GameDefinitionLoader::applyCombatTraits(&a.target, json::parse(R"({"saves":{"CON":40}})"));
    const WeaponProfile baton = parse(R"({"damage":[{"dice":"2","type":"Bludgeoning"}],
                                          "onHit":[{"condition":"Stunned","seconds":3,"save":{"ability":"CON","dc":14}}]})");
    a.swing(baton);
    EXPECT_FALSE(a.combat.conditions().hasCondition("target", Condition::Stunned));
}

TEST(WeaponEffects, AStunnedTargetIsStruckWithAdvantage) {
    Arena a;
    a.combat.conditions().applyCondition("target", ConditionInstance{Condition::Stunned, 5.0f, "", "", "test"});
    StrikeContext ctx;
    a.combat.decorateStrikeContext(ctx, "attacker", "target");
    EXPECT_TRUE(ctx.advantage);
    ASSERT_EQ(ctx.targetConditions.size(), 1u);
    EXPECT_EQ(ctx.targetConditions[0], "Stunned");
}

TEST(WeaponEffects, RegenerationHealsTheWielderUpToMax) {
    Dummy wielder{{0, 0, 0}, 10.0f};
    wielder.m_health.setHealth(5.0f);
    const WeaponProfile w = parse(R"({"damage":[{"dice":"1d6","type":"Slashing"}],
                                      "regeneration":{"wielderHealthPerSecond":0.5}})");
    EXPECT_NEAR(CombatSystem::tickWielderRegeneration(&wielder, w, 2.0f), 1.0f, 1e-4f);
    EXPECT_NEAR(wielder.m_health.getHealth(), 6.0f, 1e-4f);
    CombatSystem::tickWielderRegeneration(&wielder, w, 100.0f);
    EXPECT_NEAR(wielder.m_health.getHealth(), 10.0f, 1e-4f) << "never above max";
    EXPECT_EQ(CombatSystem::tickWielderRegeneration(&wielder, w, 1.0f), 0.0f);
    const WeaponProfile none = parse(R"({"damage":[{"dice":"1d6","type":"Slashing"}]})");
    wielder.m_health.setHealth(5.0f);
    EXPECT_EQ(CombatSystem::tickWielderRegeneration(&wielder, none, 1.0f), 0.0f);
}

TEST(WeaponEffects, RequirementsNameEveryUnmetOne) {
    Dummy wielder{{0, 0, 0}};
    const WeaponProfile saber = parse(R"({"damage":[{"dice":"2d8","type":"Energy"}],
        "requires":{"feats":["lightsaber_proficiency"],"species":["human","twilek"],"abilities":{"DEX":13}}})");
    auto r = checkWeaponRequirements(saber, &wielder, nullptr);
    EXPECT_FALSE(r.met);
    EXPECT_TRUE(r.refuse);
    EXPECT_FALSE(r.penalty);
    ASSERT_EQ(r.unmet.size(), 3u);
    EXPECT_NE(r.unmet[0].find("lightsaber_proficiency"), std::string::npos);

    auto warnings = GameDefinitionLoader::applyCombatTraits(&wielder, json::parse(
        R"({"feats":["Lightsaber_Proficiency"],"species":"Human","abilities":{"DEX":14}})"));
    EXPECT_TRUE(warnings.empty()) << warnings[0];
    r = checkWeaponRequirements(saber, &wielder, nullptr);
    EXPECT_TRUE(r.met) << (r.unmet.empty() ? "" : r.unmet[0]);
    EXPECT_FALSE(r.refuse);
}

TEST(WeaponEffects, PenaltyModeStrikesAtDisadvantage) {
    Dummy wielder{{0, 0, 0}};
    const WeaponProfile heavy = parse(R"({"damage":[{"dice":"1d12","type":"Slashing"}],
        "requires":{"abilities":{"STR":15}},"requiresMode":"penalty"})");
    const auto r = checkWeaponRequirements(heavy, &wielder, nullptr);
    EXPECT_TRUE(r.penalty);
    EXPECT_FALSE(r.refuse);
    StrikeContext ctx;
    const auto unmet = CombatSystem::applyRequirementPenalty(ctx, heavy, &wielder);
    EXPECT_TRUE(ctx.disadvantage);
    ASSERT_EQ(unmet.size(), 1u);

    GameDefinitionLoader::applyCombatTraits(&wielder, json::parse(R"({"abilities":{"STR":16}})"));
    StrikeContext ok;
    EXPECT_TRUE(CombatSystem::applyRequirementPenalty(ok, heavy, &wielder).empty());
    EXPECT_FALSE(ok.disadvantage);
}
