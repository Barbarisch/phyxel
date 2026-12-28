// W5 of docs/WeaponProperties.md: weapon upgrade sockets. An upgrade item ("upgrade": {"socket": type, ...}) socketed
// into a weapon folds into its profile; the player's upgrades live on its inventory stack (saved with it), anyone
// else's in combat.weaponUpgrades. Constant dice keep every case exact.
#include <gtest/gtest.h>

#include "core/CombatSystem.h"
#include "core/DiceSystem.h"
#include "core/GameDefinitionLoader.h"
#include "core/HealthComponent.h"
#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "core/WeaponProfile.h"
#include "scene/Entity.h"

using namespace Phyxel;
using namespace Phyxel::Core;
using json = nlohmann::json;

namespace {
class Dummy : public Scene::Entity {
public:
    explicit Dummy(float hp = 100.0f) : m_health(hp) {}
    void update(float) override {}
    void render(Graphics::RenderCoordinator*) override {}
    HealthComponent* getHealthComponent() override { return &m_health; }
    const HealthComponent* getHealthComponent() const override { return &m_health; }
    void setMoveVelocity(const glm::vec3&) override {}
    HealthComponent m_health;
};

void registerItem(const std::string& id, const char* weapon, const char* upgrade, int maxStack = 1) {
    ItemDefinition d;
    d.id = id;
    d.type = weapon ? ItemType::Weapon : ItemType::Material;
    d.maxStack = maxStack;
    d.stackable = maxStack > 1;
    if (weapon) d.weapon = json::parse(weapon);
    if (upgrade) d.upgrade = json::parse(upgrade);
    ItemRegistry::instance().registerItem(d);
}

// A saber with a lens and a cell socket; a lens adding Ion dice + attack and widening the crit range; a cell adding
// regeneration; a cell that claims to be a lens (wrong socket); a plain rock.
void registerKit() {
    registerItem("w5_saber", R"({"damage":[{"dice":"4","type":"Energy"}],"critical":{"threat":20,"multiplier":2},
                                "sockets":[{"type":"lens"},{"type":"energy_cell"}]})", nullptr);
    registerItem("w5_lens", nullptr, R"({"socket":"lens","damage":[{"dice":"3","type":"Ion"}],"attackBonus":2,
                                         "critical":{"threat":18}})", 8);
    registerItem("w5_cell", nullptr, R"({"socket":"energy_cell","regeneration":{"wielderHealthPerSecond":1.5}})", 8);
    registerItem("w5_rock", nullptr, nullptr, 8);
}
} // namespace

TEST(WeaponSocketsTest, AnUpgradeFoldsIntoTheProfileAndAWrongSocketIsNamedNotApplied) {
    registerKit();
    const WeaponProfile base = WeaponProfile::parse(ItemRegistry::instance().getItem("w5_saber")->weapon);
    ASSERT_TRUE(base.valid());
    ASSERT_EQ(base.sockets.size(), 2u);

    const WeaponProfile up = base.withUpgrades({"w5_lens", "w5_cell"});
    ASSERT_EQ(up.damage.size(), 2u);
    EXPECT_EQ(up.damage[1].type, "Ion");
    EXPECT_EQ(up.attackBonus, 2);
    EXPECT_EQ(up.critical.threat, 18);      // widened
    EXPECT_EQ(up.critical.multiplier, 2);   // kept
    EXPECT_FLOAT_EQ(up.wielderHealthPerSecond, 1.5f);
    EXPECT_TRUE(up.socketed[0]["applied"].get<bool>());
    EXPECT_TRUE(up.socketed[1]["applied"].get<bool>());

    // A lens in the cell socket, a rock, and an unknown id: none applied, each named.
    const WeaponProfile bad = base.withUpgrades({"w5_rock", "w5_lens", "w5_extra"});
    EXPECT_EQ(bad.damage.size(), 1u);
    EXPECT_EQ(bad.attackBonus, 0);
    EXPECT_FALSE(bad.socketed[0]["applied"].get<bool>());
    EXPECT_NE(bad.socketed[0]["problem"].get<std::string>().find("not an upgrade"), std::string::npos);
    EXPECT_NE(bad.socketed[1]["problem"].get<std::string>().find("fits a 'lens' socket, not 'energy_cell'"), std::string::npos);
    EXPECT_EQ(bad.warnings.size(), 3u);     // two refused sockets + one beyond the weapon's sockets
    EXPECT_EQ(base.withUpgrades({}).damage.size(), 1u);
}

TEST(WeaponSocketsTest, SocketingTakesTheUpgradeReturnsTheOldOneAndRefusesWhatDoesNotFit) {
    registerKit();
    Inventory inv;
    ASSERT_TRUE(inv.setSlot(0, ItemStack{"w5_saber", 1, 1}));
    inv.addItem("w5_lens", 2);
    inv.addItem("w5_rock", 1);

    json r = inv.setSocket(0, 0, "w5_lens");
    ASSERT_TRUE(r.value("success", false)) << r.dump();
    EXPECT_EQ(inv.countItem("w5_lens"), 1);
    EXPECT_EQ(inv.getSlot(0)->sockets, std::vector<std::string>({"w5_lens"}));
    EXPECT_EQ(inv.socketsOf("w5_saber"), std::vector<std::string>({"w5_lens"}));

    EXPECT_TRUE(inv.setSocket(0, 1, "w5_lens").contains("error"));   // a lens in the cell socket
    EXPECT_TRUE(inv.setSocket(0, 0, "w5_rock").contains("error"));   // not an upgrade
    EXPECT_TRUE(inv.setSocket(0, 5, "w5_lens").contains("error"));   // no such socket
    EXPECT_TRUE(inv.setSocket(0, 1, "w5_cell").contains("error"));   // none in the inventory
    EXPECT_EQ(inv.countItem("w5_lens"), 1);                          // refusals change nothing

    r = inv.setSocket(0, 0, "");                                      // unsocket: the lens comes back
    ASSERT_TRUE(r.value("success", false)) << r.dump();
    EXPECT_EQ(r["returned"], "w5_lens");
    EXPECT_EQ(inv.countItem("w5_lens"), 2);
    EXPECT_TRUE(inv.getSlot(0)->sockets.empty());
}

TEST(WeaponSocketsTest, SocketsSurviveSaveAndLoadAndASocketedWeaponNeverMerges) {
    registerKit();
    Inventory inv;
    inv.setSlot(0, ItemStack{"w5_saber", 1, 1});
    inv.addItem("w5_lens", 1);
    ASSERT_TRUE(inv.setSocket(0, 0, "w5_lens").value("success", false));

    Inventory back;
    back.fromJson(inv.toJson());
    ASSERT_TRUE(back.getSlot(0).has_value());
    EXPECT_EQ(back.getSlot(0)->sockets, std::vector<std::string>({"w5_lens"}));

    ItemStack a{"w5_saber", 1, 4};
    ItemStack b{"w5_saber", 1, 4};
    EXPECT_TRUE(a.canMerge(b));
    a.sockets = {"w5_lens"};
    EXPECT_FALSE(a.canMerge(b));
    EXPECT_FALSE(b.canMerge(a));
}

TEST(WeaponSocketsTest, CombatReadsThePlayersInventoryAndAnNpcsAuthoredUpgrades) {
    registerKit();
    Inventory inv;
    inv.setSlot(0, ItemStack{"w5_saber", 1, 1});
    inv.addItem("w5_cell", 1);
    ASSERT_TRUE(inv.setSocket(0, 1, "w5_cell").value("success", false));

    CombatSystem combat;
    Dummy player, npc;
    combat.setSocketsProvider([&](const Scene::Entity* w, const std::string& id) {
        if (w == &player) return inv.socketsOf(id);
        return w ? w->combatTraits().weaponUpgrades : std::vector<std::string>{};
    });
    const auto warnings = GameDefinitionLoader::applyCombatTraits(&npc, json::parse(R"({"weaponUpgrades":["w5_lens"]})"));
    EXPECT_TRUE(warnings.empty());

    const WeaponProfile pw = combat.weaponFor(&player, "w5_saber");
    EXPECT_FLOAT_EQ(pw.wielderHealthPerSecond, 1.5f);
    EXPECT_EQ(pw.damage.size(), 1u);
    const WeaponProfile nw = combat.weaponFor(&npc, "w5_saber");
    EXPECT_EQ(nw.damage.size(), 2u);
    EXPECT_FLOAT_EQ(nw.wielderHealthPerSecond, 0.0f);

    // The cell's regeneration heals the player while held.
    player.m_health.takeDamage(10.0f);
    const float before = player.m_health.getHealth();
    combat.tickItemRegeneration(&player, "w5_saber", 2.0f);
    EXPECT_NEAR(player.m_health.getHealth() - before, 3.0f, 1e-3f);

    // A turn-based strike with the NPC's lens: 4 Energy + 3 Ion on a hit (AC 1, +50).
    Dummy target;
    DiceSystem::setSeed(3);
    json s;
    for (int i = 0; i < 10 && (s.is_null() || !s["hit"].get<bool>()); ++i)
        s = CombatSystem::strikeWithItem(&combat, "w5_saber", &npc, "npc", &target, "target", 50, 1);
    DiceSystem::setSeed(0);
    ASSERT_FALSE(s.is_null());
    ASSERT_TRUE(s["hit"].get<bool>());
    if (s["critical"].get<bool>()) EXPECT_GE(s["total"].get<int>(), 7);
    else EXPECT_EQ(s["total"].get<int>(), 7);
}
