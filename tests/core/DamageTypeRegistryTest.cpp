// Project-defined damage types (core/DamageTypeRegistry.h, feedback 2026-12-24 EndarSpire2).
#include <gtest/gtest.h>
#include "core/DamageTypeRegistry.h"
#include "core/GameDefinitionLoader.h"
#include "core/WeaponProfile.h"
#include "core/WeaponStrike.h"

using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
struct RegistryReset {
    ~RegistryReset() { DamageTypeRegistry::instance().clear(); }
};
}

TEST(DamageTypeRegistry, NamesResolveAsBuiltinProjectAliasOrUnregistered) {
    RegistryReset reset;
    auto& r = DamageTypeRegistry::instance();
    const auto errors = r.load(json::parse(R"(["Energy", {"id":"Ion","label":"Ion burst","aliases":["EMP"]}])"));
    EXPECT_TRUE(errors.empty());
    std::string c;
    EXPECT_EQ(r.resolve("slashing", c), "builtin");    EXPECT_EQ(c, "Slashing");
    EXPECT_EQ(r.resolve("energy", c), "project");      EXPECT_EQ(c, "Energy");
    EXPECT_EQ(r.resolve("emp", c), "project");         EXPECT_EQ(c, "Ion");
    EXPECT_EQ(r.resolve("Sonic", c), "unregistered");  EXPECT_EQ(c, "Sonic");
    ASSERT_EQ(r.entries().size(), 2u);
    EXPECT_EQ(r.entries()[1].label, "Ion burst");
}

TEST(DamageTypeRegistry, ClashesAreRefusedWithTheReasonAndTheRestLoad) {
    RegistryReset reset;
    auto& r = DamageTypeRegistry::instance();
    const auto errors = r.load(json::parse(
        R"(["Fire", "Energy", "energy", {"id":"Ion","aliases":["Energy","Cold","EMP"]}, {"label":"no id"}, 7])"));
    // Fire = built-in; "energy" = duplicate; alias Energy taken; alias Cold built-in; missing id; not a name.
    EXPECT_EQ(errors.size(), 6u);
    ASSERT_EQ(r.entries().size(), 2u);
    EXPECT_EQ(r.entries()[0].id, "Energy");
    EXPECT_EQ(r.entries()[1].id, "Ion");
    EXPECT_EQ(r.entries()[1].aliases, std::vector<std::string>{"EMP"});
}

TEST(DamageTypeRegistry, AWeaponKeepsTheProjectTypeAndAliasesFoldOntoItsId) {
    RegistryReset reset;
    const auto unregistered = WeaponProfile::parse(json::parse(R"({"damage":[{"dice":"1d6","type":"Energy"}]})"));
    ASSERT_EQ(unregistered.damage.size(), 1u);
    EXPECT_EQ(unregistered.damage[0].typeSource, "unregistered");

    DamageTypeRegistry::instance().load(json::parse(R"([{"id":"Energy","aliases":["Blaster"]}])"));
    const auto p = WeaponProfile::parse(json::parse(R"({"damage":[{"dice":"1d6","type":"blaster"}]})"));
    ASSERT_EQ(p.damage.size(), 1u);
    EXPECT_EQ(p.damage[0].type, "Energy");
    EXPECT_EQ(p.damage[0].typeSource, "project");
    EXPECT_FALSE(p.damage[0].knownType);
    EXPECT_EQ(p.damage[0].toJson()["typeSource"], "project");

    // A target resistant to the alias resists the id: 6 rolled -> 3 applied.
    StrikeContext c;
    c.rollDie = [](int) { return 6; };
    c.customResistances = json::parse(R"({"BLASTER":"resistant"})");
    const StrikeResult s = WeaponStrike::resolve(p, c);
    ASSERT_EQ(s.parts.size(), 1u);
    EXPECT_EQ(s.parts[0].typeSource, "project");
    EXPECT_EQ(s.parts[0].resistance, "resistant");
    EXPECT_EQ(s.parts[0].applied, 3);
}

TEST(DamageTypeRegistry, ValidatingADefinitionUsesItsTypesWithoutReplacingTheLiveOnes) {
    RegistryReset reset;
    DamageTypeRegistry::instance().load(json::parse(R"(["Live"])"));
    const json def = json::parse(R"({"damageTypes":["Energy"],
        "items":[{"id":"gun","weapon":{"damage":[{"dice":"1d6","type":"Energy"},{"dice":"1d4","type":"Sonci"}]}}]})");
    EXPECT_TRUE(GameDefinitionLoader::validate(def).first);
    const auto warnings = GameDefinitionLoader::weaponWarnings(def);
    int typo = 0;
    for (const auto& w : warnings) if (w.find("'Sonci'") != std::string::npos) ++typo;
    EXPECT_EQ(typo, 1);   // the typo is named; the declared Energy is not
    for (const auto& w : warnings) EXPECT_EQ(w.find("'Energy'"), std::string::npos) << w;
    ASSERT_EQ(DamageTypeRegistry::instance().entries().size(), 1u);
    EXPECT_EQ(DamageTypeRegistry::instance().entries()[0].id, "Live");
    EXPECT_FALSE(GameDefinitionLoader::validate(json::parse(R"({"damageTypes":"Energy"})")).first);
}
