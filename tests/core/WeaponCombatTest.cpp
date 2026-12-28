// W3 of docs/WeaponProperties.md: the combat paths resolve hits through the weapon block, read against the
// target's combat traits. Constant dice keep every case exact.
#include <gtest/gtest.h>

#include "core/CombatSystem.h"
#include "core/DiceSystem.h"
#include "core/EntityRegistry.h"
#include "core/GameDefinitionLoader.h"
#include "core/HealthComponent.h"
#include "core/ItemRegistry.h"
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

WeaponProfile blade(const char* extra = "") {
    std::string text = std::string(R"({"damage":[{"dice":"4","type":"Energy"},
                                                  {"dice":"3","type":"Ion","when":{"targetTag":"droid"}}])") + extra + "}";
    WeaponProfile p = WeaponProfile::parse(json::parse(text));
    EXPECT_TRUE(p.valid());
    return p;
}

struct Arena {
    CombatSystem combat;
    EntityRegistry registry;
    Dummy attacker{{0, 0, 0}};
    Dummy human{{0, 0, 1.0f}};
    Dummy droid{{0.3f, 0, 1.0f}};
    Arena() {
        registry.registerEntity(&attacker, "attacker", "test");
        registry.registerEntity(&human, "human", "test");
        registry.registerEntity(&droid, "droid", "test");
        GameDefinitionLoader::applyCombatTraits(&droid, json::parse(
            R"({"tags":["droid"],"species":"droid","resistances":{"vulnerable":["Ion"],"resistant":["Energy"]}})"));
    }
    CombatSystem::AttackParams swing() {
        CombatSystem::AttackParams p;
        p.attackerId = "attacker";
        p.attackerEntity = &attacker;
        p.attackerPos = {0, 0, 0};
        p.attackerForward = {0, 0, 1};
        p.damage = 6.0f;          // the flat damage a block-less item would deal
        p.reach = 2.0f;
        p.coneAngleDeg = 120.0f;
        return p;
    }
};
} // namespace

TEST(WeaponCombatTest, WithoutAWeaponTheFlatDamageIsUnchanged) {
    Arena a;
    auto events = a.combat.performAttack(a.swing(), a.registry);
    ASSERT_EQ(events.size(), 2u);
    for (const auto& e : events) {
        EXPECT_FLOAT_EQ(e.actualDamage, 6.0f);
        EXPECT_TRUE(e.strike.is_null());
    }
}

TEST(WeaponCombatTest, AWeaponBlockResolvesEachTargetAgainstItsTraits) {
    Arena a;
    const WeaponProfile w = blade();
    auto p = a.swing();
    p.weapon = &w;
    std::vector<json> strikes;
    p.strikeLog = &strikes;
    auto events = a.combat.performAttack(p, a.registry);
    ASSERT_EQ(events.size(), 2u);
    for (const auto& e : events) {
        if (e.targetId == "human") EXPECT_FLOAT_EQ(e.actualDamage, 4.0f);        // Energy only
        if (e.targetId == "droid") EXPECT_FLOAT_EQ(e.actualDamage, 2.0f + 6.0f); // Energy resisted, Ion doubled
        EXPECT_FALSE(e.strike.is_null());
    }
    EXPECT_FLOAT_EQ(a.human.m_health.getHealth(), 96.0f);
    EXPECT_FLOAT_EQ(a.droid.m_health.getHealth(), 92.0f);
    EXPECT_EQ(strikes.size(), 2u);
}

TEST(WeaponCombatTest, AHeavySwingScalesTheResolvedTotal) {
    Arena a;
    const WeaponProfile w = blade();
    auto p = a.swing();
    p.weapon = &w;
    p.damageScale = 1.5f;
    a.combat.performAttack(p, a.registry);
    EXPECT_FLOAT_EQ(a.human.m_health.getHealth(), 94.0f);
}

TEST(WeaponCombatTest, ARolledMissDealsNothingAndIsLogged) {
    Arena a;
    GameDefinitionLoader::applyCombatTraits(&a.human, json::parse(R"({"armorClass": 99})"));
    GameDefinitionLoader::applyCombatTraits(&a.droid, json::parse(R"({"armorClass": 99})"));
    const WeaponProfile w = blade(R"(,"realTimeToHit":"roll")");
    auto p = a.swing();
    p.weapon = &w;
    std::vector<json> strikes;
    p.strikeLog = &strikes;
    DiceSystem::setSeed(42);
    int landed = 0, logged = 0;
    for (int i = 0; i < 40; ++i) {
        strikes.clear();
        a.combat.update(10.0f);   // clear i-frames between swings
        auto events = a.combat.performAttack(p, a.registry);
        landed += int(events.size());
        for (const auto& s : strikes) {
            ++logged;
            EXPECT_EQ(s["hit"].get<bool>(), s["d20"].get<int>() == 20);   // only a natural 20 beats AC 99
        }
    }
    DiceSystem::setSeed(0);
    EXPECT_EQ(logged, 80);
    EXPECT_LT(landed, 20);    // ~5% of 80
}

TEST(WeaponCombatTest, TurnBasedStrikeWithAnItemUsesItsBlockOrDeclines) {
    Arena a;
    ItemDefinition item;
    item.id = "w3_test_blade";
    item.type = ItemType::Weapon;
    item.damage = 6.0f;
    item.weapon = json::parse(R"({"damage":[{"dice":"4","type":"Energy"},{"dice":"3","type":"Ion","when":{"targetTag":"droid"}}]})");
    ItemRegistry::instance().registerItem(item);
    ItemDefinition plain;
    plain.id = "w3_plain_blade";
    plain.type = ItemType::Weapon;
    plain.damage = 6.0f;
    ItemRegistry::instance().registerItem(plain);

    // attack bonus 50: every d20 but a natural 1 hits AC 10
    DiceSystem::setSeed(7);
    json s;
    for (int i = 0; i < 10 && (s.is_null() || !s["hit"].get<bool>()); ++i)
        s = CombatSystem::strikeWithItem(&a.combat, "w3_test_blade", &a.attacker, "attacker", &a.droid, "droid", 50, 10);
    DiceSystem::setSeed(0);
    ASSERT_FALSE(s.is_null());
    EXPECT_TRUE(s["hit"].get<bool>());
    EXPECT_EQ(s["total"].get<int>(), 8);   // 4 Energy resisted -> 2, 3 Ion vulnerable -> 6
    EXPECT_EQ(s["item"], "w3_test_blade");

    EXPECT_TRUE(CombatSystem::strikeWithItem(&a.combat, "w3_plain_blade", &a.attacker, "attacker", &a.droid, "droid", 50, 10).is_null());
    EXPECT_TRUE(CombatSystem::strikeWithItem(&a.combat, "no_such_item", &a.attacker, "attacker", &a.droid, "droid", 50, 10).is_null());
}

TEST(WeaponCombatTest, CombatTraitsLoadAndUnknownKeysAreReported) {
    Dummy d{{0, 0, 0}};
    const auto warnings = GameDefinitionLoader::applyCombatTraits(&d, json::parse(
        R"({"tags":"droid","armorClass":14,"saves":{"CON":3},"resistances":{"immune":["Poison"],"absorb":["Fire"]},"mood":"angry"})"));
    EXPECT_EQ(d.combatTraits().tags, std::vector<std::string>{"droid"});
    EXPECT_EQ(d.combatTraits().armorClass, 14);
    ASSERT_EQ(d.combatTraits().saves.size(), 1u);
    EXPECT_EQ(d.combatTraits().immune, std::vector<std::string>{"Poison"});
    ASSERT_EQ(warnings.size(), 2u);   // resistances.absorb and mood
}
