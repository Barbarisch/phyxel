// H3 of docs/HandAttachments.md: dual-wield strikes alternate hands, report the hand, and follow the 5e
// two-weapon rule (an off-hand strike adds no positive ability modifier unless the wielder has the style).
#include <gtest/gtest.h>

#include "core/CombatSystem.h"
#include "core/EntityRegistry.h"
#include "core/GameDefinitionLoader.h"
#include "core/HealthComponent.h"
#include "core/HeldHands.h"
#include "core/ItemDefinition.h"
#include "core/WeaponProfile.h"
#include "core/WeaponStrike.h"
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

WeaponProfile dagger() {
    WeaponProfile p = WeaponProfile::parse(json::parse(R"({"damage":[{"dice":"1d4","type":"Piercing"}]})"));
    EXPECT_TRUE(p.valid());
    return p;
}

StrikeContext fixedContext(int abilityBonus) {
    StrikeContext c;
    c.mode = "realtime";
    c.attackerDamageBonus = abilityBonus;
    c.rollDie = [](int) { return 3; };
    c.rollChance = [] { return 0.5f; };
    return c;
}
}  // namespace

TEST(DualWieldTest, StrikesAlternateOnlyWhileTheOffHandCanStrike) {
    HeldHands::StrikeAlternator a;
    std::vector<std::string> seq;
    for (int i = 0; i < 4; ++i) seq.push_back(a.next(true));
    EXPECT_EQ(seq, (std::vector<std::string>{"main", "off", "main", "off"}));
    EXPECT_STREQ(a.next(false), "main");     // the off item is gone: main only...
    EXPECT_STREQ(a.next(false), "main");
    EXPECT_STREQ(a.next(true), "main");      // ...and a new off item starts the cycle on the main hand
    EXPECT_STREQ(a.next(true), "off");

    ItemDefinition shield;
    shield.id = "shield";
    EXPECT_FALSE(HeldHands::canStrike(shield));   // no damage, no weapon block: never takes a swing
    ItemDefinition knife;
    knife.id = "knife";
    knife.damage = 3.0f;
    EXPECT_TRUE(HeldHands::canStrike(knife));
}

TEST(DualWieldTest, TheOffHandDropsAPositiveAbilityModifierUnlessTheWielderHasTheStyle) {
    const WeaponProfile w = dagger();
    StrikeContext mainCtx = fixedContext(3);
    EXPECT_EQ(WeaponStrike::resolve(w, mainCtx).total, 6);          // 3 rolled + 3 ability

    StrikeContext offCtx = fixedContext(3);
    offCtx.offHand = true;
    const StrikeResult off = WeaponStrike::resolve(w, offCtx);
    EXPECT_EQ(off.total, 3);                                        // the +3 is not added
    bool said = false;
    for (const auto& r : off.reasons) said |= r.find("two-weapon rule") != std::string::npos;
    EXPECT_TRUE(said);

    StrikeContext styled = fixedContext(3);
    styled.offHand = true;
    styled.twoWeaponFighting = true;
    EXPECT_EQ(WeaponStrike::resolve(w, styled).total, 6);           // the fighting style keeps it

    StrikeContext penalty = fixedContext(-1);
    penalty.offHand = true;
    EXPECT_EQ(WeaponStrike::resolve(w, penalty).total, 2);          // a negative modifier still applies

    DamageResistances res;
    StrikeContext parsed = WeaponStrike::contextFromJson(json::parse(R"({"hand":"off","twoWeaponFighting":true})"), res);
    EXPECT_TRUE(parsed.offHand);
    EXPECT_TRUE(parsed.twoWeaponFighting);
}

TEST(DualWieldTest, EveryHitReportsItsHandAndTheTraitIsReadFromGameJson) {
    CombatSystem combat;
    combat.setInvulnerabilityDuration(0.0f);
    EntityRegistry registry;
    Dummy attacker{{0, 0, 0}};
    Dummy target{{0, 0, 1.0f}};
    registry.registerEntity(&attacker, "attacker", "test");
    registry.registerEntity(&target, "target", "test");
    const auto warnings = GameDefinitionLoader::applyCombatTraits(&attacker, json::parse(R"({"twoWeaponFighting":true})"));
    EXPECT_TRUE(warnings.empty());
    EXPECT_TRUE(attacker.combatTraits().twoWeaponFighting);

    const WeaponProfile w = dagger();
    CombatSystem::AttackParams p;
    p.attackerId = "attacker";
    p.attackerEntity = &attacker;
    p.attackerPos = {0, 0, 0};
    p.attackerForward = {0, 0, 1};
    p.damage = 6.0f;
    p.reach = 2.0f;
    p.coneAngleDeg = 120.0f;
    auto mainEvents = combat.performAttack(p, registry);
    ASSERT_EQ(mainEvents.size(), 1u);
    EXPECT_EQ(mainEvents[0].hand, "main");
    EXPECT_EQ(mainEvents[0].toJson().value("hand", std::string()), "main");

    // (invulnerability frames are off: setInvulnerabilityDuration(0) above)
    p.hand = "off";
    p.weapon = &w;
    p.weaponItemId = "dagger";
    auto offEvents = combat.performAttack(p, registry);
    ASSERT_EQ(offEvents.size(), 1u);
    EXPECT_EQ(offEvents[0].hand, "off");
    EXPECT_EQ(offEvents[0].strike.value("hand", std::string()), "off");
}
