// W1 of docs/WeaponProperties.md: one data-authored weapon block, parsed and validated; unknown keys kept and
// reported, never silently flattened; bridges from rpg_items and the legacy flat damage.
#include <gtest/gtest.h>

#include "core/GameDefinitionLoader.h"
#include "core/ItemDefinition.h"
#include "core/RpgItem.h"
#include "core/WeaponProfile.h"

using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
json fullBlock() {
    return json::parse(R"({
      "damage": [ {"dice": "2d8", "type": "Energy"},
                  {"dice": "1d6+1", "type": "fire", "when": {"targetTag": "droid"}} ],
      "versatile": "1d10",
      "critical": {"threat": 19, "multiplier": 3},
      "attackBonus": 1, "damageBonus": 2,
      "bonuses": [ {"attack": 2, "when": {"targetFaction": "sith"}} ],
      "properties": ["Finesse", "Versatile"],
      "requires": {"feats": ["lightsaber_proficiency"], "abilities": {"STR": 13}},
      "requiresMode": "penalty",
      "onHit": [ {"condition": "Stunned", "seconds": 3, "chance": 0.25, "save": {"ability": "CON", "dc": 14}},
                 {"damage": {"dice": "1d4", "type": "Poison"}} ],
      "regeneration": {"wielderHealthPerSecond": 0.5, "chargesPerMinute": 1},
      "sockets": [ {"type": "lens"}, "emitter" ],
      "realTimeToHit": "roll"
    })");
}

bool hasUnsupported(const WeaponProfile& p, const std::string& path) {
    for (const auto& u : p.unsupported) if (u.value("path", "") == path) return true;
    return false;
}
} // namespace

TEST(WeaponProfileTest, EveryImplementedFieldParsesAndReadsBack) {
    const WeaponProfile p = WeaponProfile::parse(fullBlock());
    ASSERT_TRUE(p.valid()) << p.errors.front();
    EXPECT_TRUE(p.unsupported.empty());
    ASSERT_EQ(p.damage.size(), 2u);
    EXPECT_EQ(p.damage[0].expr.count, 2);
    EXPECT_EQ(p.damage[0].expr.die, DieType::D8);
    EXPECT_EQ(p.damage[1].expr.modifier, 1);
    EXPECT_EQ(p.damage[1].when["targetTag"], "droid");
    EXPECT_EQ(p.versatile, "1d10");
    EXPECT_EQ(p.critical.threat, 19);
    EXPECT_EQ(p.critical.multiplier, 3);
    EXPECT_EQ(p.attackBonus, 1);
    EXPECT_EQ(p.damageBonus, 2);
    ASSERT_EQ(p.bonuses.size(), 1u);
    EXPECT_EQ(p.bonuses[0].attack, 2);
    EXPECT_EQ(p.properties.size(), 2u);
    EXPECT_EQ(p.requirements["abilities"]["STR"], 13);
    EXPECT_EQ(p.requiresMode, "penalty");
    ASSERT_EQ(p.onHit.size(), 2u);
    EXPECT_EQ(p.onHit[0].condition, "Stunned");
    EXPECT_FLOAT_EQ(p.onHit[0].chance, 0.25f);
    EXPECT_TRUE(p.onHit[1].hasDamage);
    EXPECT_FLOAT_EQ(p.wielderHealthPerSecond, 0.5f);
    EXPECT_EQ(p.sockets, (std::vector<std::string>{"lens", "emitter"}));
    EXPECT_EQ(p.realTimeToHit, "roll");

    const json r = p.toJson();
    EXPECT_EQ(r["critical"]["threat"], 19);
    EXPECT_EQ(r["damage"][0]["type"], "Energy");
    EXPECT_EQ(r["requires"]["feats"][0], "lightsaber_proficiency");
    EXPECT_EQ(r["source"], "items.json");
}

TEST(WeaponProfileTest, DamageTypeNamesAreKeptExactlyAndCustomTypesAreMarked) {
    const WeaponProfile p = WeaponProfile::parse(fullBlock());
    EXPECT_EQ(p.damage[0].type, "Energy");      // not a 5e type: kept verbatim
    EXPECT_FALSE(p.damage[0].knownType);
    EXPECT_EQ(p.damage[1].type, "fire");        // authored spelling kept
    EXPECT_TRUE(p.damage[1].knownType);         // ...and recognised (resistances apply)
}

TEST(WeaponProfileTest, UnknownKeysAreKeptAndReportedNeverApplied) {
    json b = fullBlock();
    b["ionDamageVsDroids"] = 7;                                  // unknown top-level key
    b["damage"].push_back({{"dice", "1d4"}, {"type", "Ion"}, {"when", {{"targetMood", "angry"}}}});
    b["requires"]["gender"] = "female";                          // unknown requirement
    b["properties"].push_back("Lightweight");                    // not a 5e property
    b["onHit"].push_back({{"condition", "Slowed"}});             // unknown condition
    const WeaponProfile p = WeaponProfile::parse(b);
    ASSERT_TRUE(p.valid()) << p.errors.front();                  // unsupported is not an error
    EXPECT_TRUE(hasUnsupported(p, "ionDamageVsDroids"));
    EXPECT_TRUE(hasUnsupported(p, "damage[2].when.targetMood"));
    EXPECT_TRUE(hasUnsupported(p, "requires.gender"));
    EXPECT_TRUE(hasUnsupported(p, "properties[2]"));
    EXPECT_TRUE(hasUnsupported(p, "onHit[2].condition"));
    EXPECT_EQ(p.damage.size(), 2u);                              // the part with an unknown condition is NOT applied
    EXPECT_FALSE(p.requirements.contains("gender"));             // nor is the unknown requirement enforced
    EXPECT_EQ(p.onHit.size(), 2u);
    EXPECT_EQ(p.warnings.size(), p.unsupported.size());
    for (const auto& u : p.unsupported) EXPECT_TRUE(u.contains("value"));   // kept verbatim
}

TEST(WeaponProfileTest, BadValuesOfImplementedKeysAreErrors) {
    for (const char* bad : {
             R"({"damage": [{"dice": "2d0"}]})",
             R"({"damage": [{"dice": "1d5000"}]})",
             R"({"damage": [{"dice": "two"}]})",
             R"({"damage": [{"dice": "1d8"}], "critical": {"threat": 25}})",
             R"({"damage": [{"dice": "1d8"}], "onHit": [{"condition": "Stunned", "chance": 2}]})",
             R"({"damage": [{"dice": "1d8"}], "realTimeToHit": "maybe"})",
             R"({"damage": [{"dice": "1d8"}], "requiresMode": "sometimes"})",
             R"({"critical": {"threat": 19}})"}) {
        const WeaponProfile p = WeaponProfile::parse(json::parse(bad));
        EXPECT_FALSE(p.valid()) << bad;
    }
}

TEST(WeaponProfileTest, ItemRoundTripKeepsTheWholeBlockIncludingUnknownKeys) {
    json item = {{"id", "saber"}, {"type", 2}, {"weapon", fullBlock()}};
    item["weapon"]["futureKey"] = {{"x", 1}};
    const ItemDefinition def = ItemDefinition::fromJson(item);
    const json back = def.toJson();
    EXPECT_EQ(back["weapon"], item["weapon"]);
    const WeaponProfile p = WeaponProfile::forItem(def);
    EXPECT_EQ(p.source, "items.json");
    EXPECT_TRUE(hasUnsupported(p, "futureKey"));
}

TEST(WeaponProfileTest, BridgesFromRpgItemsAndFromLegacyDamage) {
    RpgItemDefinition rpg;
    rpg.id = "longsword";
    rpg.isWeapon = true;
    rpg.damageDice = DiceExpression::parse("1d8");
    rpg.weaponDamageType = DamageType::Slashing;
    rpg.weaponProperties.insert(WeaponProperty::Versatile);
    rpg.versatileDamage = DiceExpression::parse("1d10");
    rpg.attackBonus = 1;
    const WeaponProfile r = WeaponProfile::fromRpg(rpg);
    EXPECT_EQ(r.source, "rpg_items");
    ASSERT_EQ(r.damage.size(), 1u);
    EXPECT_EQ(r.damage[0].dice, "1d8");
    EXPECT_EQ(r.damage[0].type, "Slashing");
    EXPECT_EQ(r.versatile, "1d10");
    EXPECT_EQ(r.attackBonus, 1);

    const WeaponProfile legacy = WeaponProfile::fromLegacyDamage(8.0f);
    EXPECT_EQ(legacy.source, "legacy damage");
    ASSERT_EQ(legacy.damage.size(), 1u);
    EXPECT_EQ(legacy.damage[0].expr.count, 0);
    EXPECT_EQ(legacy.damage[0].expr.modifier, 8);
    EXPECT_EQ(legacy.realTimeToHit, "always");                 // today's behaviour: contact = hit
    EXPECT_FALSE(WeaponProfile::fromLegacyDamage(0.0f).isWeapon());
}

TEST(WeaponProfileTest, GameDefinitionValidationRefusesBadBlocksAndWarnsOnUnknownKeys) {
    json def = {{"items", json::array({
        {{"id", "ok_blade"}, {"weapon", {{"damage", json::array({{{"dice", "1d8"}}})}, {"hum", true}}}},
    })}};
    auto [valid, err] = GameDefinitionLoader::validate(def);
    EXPECT_TRUE(valid) << err;
    const auto warnings = GameDefinitionLoader::weaponWarnings(def);
    ASSERT_EQ(warnings.size(), 1u);
    EXPECT_NE(warnings[0].find("ok_blade"), std::string::npos);
    EXPECT_NE(warnings[0].find("hum"), std::string::npos);

    def["items"].push_back({{"id", "bad_blade"}, {"weapon", {{"damage", json::array({{{"dice", "3d0"}}})}}}});
    auto [valid2, err2] = GameDefinitionLoader::validate(def);
    EXPECT_FALSE(valid2);
    EXPECT_NE(err2.find("bad_blade"), std::string::npos);
    EXPECT_NE(err2.find("3d0"), std::string::npos);
}

TEST(WeaponProfileTest, AnyDieFromD1ToD1000IsValidAndRollsInRange) {
    // EndarSpire2 2026-12-27: a constant "1d1" refused the whole world scene. Games are not all D&D.
    for (const char* d : {"1d1", "2d3", "1d7", "3d30+2", "d1000"}) {
        DiceExpression e;
        ASSERT_TRUE(WeaponProfile::parseDice(d, e)) << d;
        const int faces = static_cast<int>(e.die);
        for (int i = 0; i < 50; ++i) {
            const int v = DiceSystem::rollExpression(e).total;
            EXPECT_GE(v, e.count + e.modifier) << d;
            EXPECT_LE(v, e.count * faces + e.modifier) << d;
        }
        EXPECT_EQ(DiceExpression::parse(d).toString(), e.toString()) << d;
    }
    EXPECT_EQ(DiceSystem::rollExpression(DiceExpression::parse("1d1")).total, 1);
}
