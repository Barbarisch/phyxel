// W2 of docs/WeaponProperties.md: the one strike resolver. Scripted dice make every case exact.
#include <gtest/gtest.h>

#include "core/DiceSystem.h"
#include "core/WeaponStrike.h"

#include <deque>

using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
// Dice come out of the script in order; running dry is a test bug.
struct Script {
    std::deque<int> dice;
    std::deque<float> chances;
    std::vector<int> sidesAsked;
    void into(StrikeContext& c) {
        c.rollDie = [this](int sides) {
            sidesAsked.push_back(sides);
            EXPECT_FALSE(dice.empty()) << "script ran out of dice (asked for a d" << sides << ")";
            if (dice.empty()) return 1;
            int v = dice.front(); dice.pop_front(); return v;
        };
        c.rollChance = [this]() {
            EXPECT_FALSE(chances.empty()) << "script ran out of chance rolls";
            if (chances.empty()) return 0.99f;
            float v = chances.front(); chances.pop_front(); return v;
        };
    }
};

WeaponProfile profile(const char* text) {
    WeaponProfile p = WeaponProfile::parse(json::parse(text));
    EXPECT_TRUE(p.valid()) << (p.errors.empty() ? "" : p.errors.front());
    return p;
}
} // namespace

TEST(WeaponStrikeTest, RollModeHitsAndMissesAgainstAC) {
    const auto p = profile(R"({"damage":[{"dice":"1d8","type":"Slashing"}],"attackBonus":1,"realTimeToHit":"roll"})");
    StrikeContext c; c.targetAC = 15; c.attackerAttackBonus = 4;
    Script s{{9, 6}}; s.into(c);                  // 9+4+1 = 14 < 15: miss, no damage die rolled
    StrikeResult miss = WeaponStrike::resolve(p, c);
    EXPECT_FALSE(miss.hit);
    EXPECT_EQ(miss.attackTotal, 14);
    EXPECT_TRUE(miss.parts.empty());
    EXPECT_EQ(s.dice.size(), 1u);
    Script h{{10, 6}}; h.into(c);                 // 15 vs 15: hit
    StrikeResult hit = WeaponStrike::resolve(p, c);
    EXPECT_TRUE(hit.hit);
    EXPECT_FALSE(hit.critical);
    ASSERT_EQ(hit.parts.size(), 1u);
    EXPECT_EQ(hit.total, 6);
    Script one{{1}}; one.into(c); c.attackerAttackBonus = 50;   // natural 1 always misses
    EXPECT_FALSE(WeaponStrike::resolve(p, c).hit);
}

TEST(WeaponStrikeTest, ThreatRangeCritsAndOnlyTheDiceAreMultiplied) {
    const auto p = profile(R"({"damage":[{"dice":"1d8+2","type":"Slashing"}],"damageBonus":1,
                               "critical":{"threat":19,"multiplier":3},"realTimeToHit":"roll"})");
    StrikeContext c; c.targetAC = 99; c.attackerDamageBonus = 3;   // AC unreachable: only the threat range hits
    Script s{{19, 4, 5, 6}}; s.into(c);
    StrikeResult r = WeaponStrike::resolve(p, c);
    ASSERT_TRUE(r.hit);
    EXPECT_TRUE(r.critical);
    EXPECT_EQ(r.multiplier, 3);
    ASSERT_EQ(r.parts.size(), 1u);
    EXPECT_EQ(r.parts[0].rolls, (std::vector<int>{4, 5, 6}));    // 1d8 x3 = three d8
    EXPECT_EQ(r.parts[0].modifier, 2 + 1 + 3);                    // flat: dice +2, weapon +1, wielder +3, once
    EXPECT_EQ(r.total, 15 + 6);
    Script n{{18}}; n.into(c);                                    // 18 is outside 19-20: a miss vs AC 99
    EXPECT_FALSE(WeaponStrike::resolve(p, c).hit);
}

TEST(WeaponStrikeTest, ThreatRangeCritsAtTheRightRateOverManyRolls) {
    const auto p = profile(R"({"damage":[{"dice":"1d6"}],"critical":{"threat":19},"realTimeToHit":"roll"})");
    DiceSystem::setSeed(1234);
    StrikeContext c; c.targetAC = 99;
    int crits = 0;
    const int n = 20000;
    for (int i = 0; i < n; ++i) crits += WeaponStrike::resolve(p, c).critical ? 1 : 0;
    DiceSystem::setSeed(0);
    EXPECT_NEAR(static_cast<double>(crits) / n, 0.10, 0.01);     // 19-20 = 2/20
}

TEST(WeaponStrikeTest, RealTimeAlwaysModeLandsOnContactButStillCrits) {
    const auto p = profile(R"({"damage":[{"dice":"2d6","type":"Energy"}],"critical":{"threat":20,"multiplier":2}})");
    StrikeContext c; c.targetAC = 99;                              // realtime + default "always"
    Script s{{3, 2, 4}}; s.into(c);
    StrikeResult r = WeaponStrike::resolve(p, c);
    EXPECT_TRUE(r.hit);
    EXPECT_FALSE(r.rolledToHit);
    EXPECT_EQ(r.total, 6);
    Script cr{{20, 1, 2, 3, 4}}; cr.into(c);
    StrikeResult crit = WeaponStrike::resolve(p, c);
    EXPECT_TRUE(crit.critical);
    EXPECT_EQ(crit.parts[0].rolls.size(), 4u);
    c.mode = "turn";                                               // turn-based always rolls to hit
    Script t{{10}}; t.into(c);
    EXPECT_FALSE(WeaponStrike::resolve(p, c).hit);
}

TEST(WeaponStrikeTest, ConditionalPartsAndBonusesApplyOnlyWhenTheyHold) {
    const auto p = profile(R"({"damage":[{"dice":"1d8","type":"Energy"},
                                          {"dice":"1d6","type":"Ion","when":{"targetTag":"droid"}}],
                               "bonuses":[{"attack":2,"damage":3,"when":{"targetFaction":["sith","rakghoul"]}}]})");
    StrikeContext c;
    Script s{{10, 5}}; s.into(c);                                  // human: Ion part skipped, no bonus
    StrikeResult human = WeaponStrike::resolve(p, c);
    ASSERT_EQ(human.parts.size(), 1u);
    EXPECT_EQ(human.total, 5);
    c.targetTags = {"Droid"}; c.targetFaction = "Sith";            // case-insensitive
    Script d{{10, 5, 4}}; d.into(c);
    StrikeResult droid = WeaponStrike::resolve(p, c);
    ASSERT_EQ(droid.parts.size(), 2u);
    EXPECT_EQ(droid.parts[1].type, "Ion");
    EXPECT_EQ(droid.parts[0].modifier, 3);                         // faction bonus on the primary part
    EXPECT_EQ(droid.total, 5 + 3 + 4);
}

TEST(WeaponStrikeTest, VersatileTwoHandedReplacesThePrimaryDice) {
    const auto p = profile(R"({"damage":[{"dice":"1d8","type":"Slashing"}],"versatile":"1d10"})");
    StrikeContext c; c.twoHanded = true;
    Script s{{10, 9}}; s.into(c);
    StrikeResult r = WeaponStrike::resolve(p, c);
    EXPECT_EQ(r.parts[0].dice, "1d10");
    EXPECT_EQ(s.sidesAsked.back(), 10);
    EXPECT_EQ(r.total, 9);
}

TEST(WeaponStrikeTest, ResistancesApplyPerPartByTypeIncludingCustomTypes) {
    const auto p = profile(R"({"damage":[{"dice":"1d8","type":"Fire"},{"dice":"1d8","type":"Ion"},
                                          {"dice":"1d8","type":"Energy"},{"dice":"1d8","type":"Poison"}]})");
    DamageResistances res; res.addResistance(DamageType::Fire); res.addImmunity(DamageType::Poison);
    StrikeContext c; c.targetResistances = &res; c.customResistances = {{"ion", "vulnerable"}};
    Script s{{10, 7, 5, 6, 8}}; s.into(c);
    StrikeResult r = WeaponStrike::resolve(p, c);
    ASSERT_EQ(r.parts.size(), 4u);
    EXPECT_EQ(r.parts[0].resistance, "resistant"); EXPECT_EQ(r.parts[0].applied, 3);   // 7 / 2
    EXPECT_EQ(r.parts[1].resistance, "vulnerable"); EXPECT_EQ(r.parts[1].applied, 10);
    EXPECT_EQ(r.parts[2].resistance, "normal"); EXPECT_EQ(r.parts[2].applied, 6);
    EXPECT_EQ(r.parts[3].resistance, "immune"); EXPECT_EQ(r.parts[3].applied, 0);
    EXPECT_EQ(r.total, 3 + 10 + 6 + 0);
}

TEST(WeaponStrikeTest, AdvantageAndDisadvantageKeepTheRightD20) {
    const auto p = profile(R"({"damage":[{"dice":"1d4"}],"realTimeToHit":"roll"})");
    StrikeContext c; c.targetAC = 12; c.advantage = true;
    Script s{{5, 14, 2}}; s.into(c);
    StrikeResult adv = WeaponStrike::resolve(p, c);
    EXPECT_EQ(adv.d20, 14); EXPECT_EQ(adv.d20Dropped, 5); EXPECT_TRUE(adv.hit);
    c.advantage = false; c.disadvantage = true;
    Script d{{5, 14}}; d.into(c);
    StrikeResult dis = WeaponStrike::resolve(p, c);
    EXPECT_EQ(dis.d20, 5); EXPECT_FALSE(dis.hit);
}

TEST(WeaponStrikeTest, OnHitEffectsRollChanceAndSaveAndExtraDamageIsAPart) {
    const auto p = profile(R"({"damage":[{"dice":"1d6"}],
        "onHit":[{"condition":"Stunned","seconds":3,"chance":0.25,"save":{"ability":"CON","dc":14}},
                 {"damage":{"dice":"1d4","type":"Poison"}}]})");
    StrikeContext c; c.targetSaves = {{"CON", 2}};
    Script s{{10, 3, 11, 2}, {0.1f}}; s.into(c);                   // chance 0.1 < 0.25; save 11+2=13 < 14: stunned
    StrikeResult r = WeaponStrike::resolve(p, c);
    ASSERT_EQ(r.onHit.size(), 1u);
    EXPECT_TRUE(r.onHit[0].triggered);
    EXPECT_EQ(r.onHit[0].saveRoll, 13);
    ASSERT_EQ(r.parts.size(), 2u);
    EXPECT_EQ(r.parts[1].source, "onHit");
    EXPECT_EQ(r.total, 3 + 2);
    Script saved{{10, 3, 12, 2}, {0.1f}}; saved.into(c);           // 12+2 = 14 >= 14: saved
    EXPECT_FALSE(WeaponStrike::resolve(p, c).onHit[0].triggered);
    Script nochance{{10, 3, 2}, {0.5f}}; nochance.into(c);          // chance fails: no save rolled
    StrikeResult nc = WeaponStrike::resolve(p, c);
    EXPECT_FALSE(nc.onHit[0].triggered);
    EXPECT_EQ(nc.onHit[0].saveRoll, 0);
}

TEST(WeaponStrikeTest, LegacyFlatDamageResolvesExactlyAsBefore) {
    const WeaponProfile p = WeaponProfile::fromLegacyDamage(8.0f);
    StrikeContext c; c.targetAC = 99;
    for (int d20 : {1, 10, 20}) {          // contact = hit; a crit multiplies no dice, so 8 every time
        Script s{{d20}}; s.into(c);
        StrikeResult r = WeaponStrike::resolve(p, c);
        EXPECT_TRUE(r.hit);
        EXPECT_EQ(r.total, 8) << "d20 " << d20;
    }
}

TEST(WeaponStrikeTest, ResultReadbackCarriesEveryDecision) {
    const auto p = profile(R"({"damage":[{"dice":"1d8","type":"Energy"},{"dice":"1d6","type":"Ion","when":{"targetTag":"droid"}}],
                               "critical":{"threat":19}})");
    StrikeContext c;
    Script s{{19, 4, 5}}; s.into(c);
    const json j = WeaponStrike::resolve(p, c).toJson();
    EXPECT_TRUE(j["critical"]);
    EXPECT_EQ(j["parts"][0]["rolls"].size(), 2u);
    EXPECT_EQ(j["parts"][0]["type"], "Energy");
    bool skipNoted = false;
    for (const auto& reason : j["reasons"]) skipNoted |= reason.get<std::string>().find("Ion") != std::string::npos;
    EXPECT_TRUE(skipNoted);
}
