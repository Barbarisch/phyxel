// The party-queue HUD providers and button actions both hosts register (feedback EndarSpire2 2026-12-31: a project
// HUD could not show or drive the real-time queue in the editor).
#include <gtest/gtest.h>

#include "core/Party.h"
#include "core/PartyCommandController.h"
#include "ui/HudDataContext.h"
#include "ui/PartyQueueHud.h"

using namespace Phyxel;
using PCC = Core::PartyCommandController;

namespace {
struct Rig {
    Core::Party party;
    PCC commands;
    UI::HudDataContext hud;
    bool paused = false;
    Rig() {
        party.addMember("player", "Player", 1);
        party.addMember("npc_trask", "Trask", 1);
        commands.setParty(&party);
        UI::PartyQueueHudHost host;
        host.commands = [this] { return &commands; };
        host.paused = [this] { return paused; };
        host.setPaused = [this](bool on) { paused = on; };
        host.displayName = [](const std::string& id) { return id.rfind("npc_", 0) == 0 ? id.substr(4) : id; };
        UI::registerPartyQueueHud(hud, host);
    }
    void act(const std::string& key, UI::HudRecord r = {}) {
        auto h = hud.resolveAction(key);
        ASSERT_TRUE(h.has_value()) << key;
        (*h)(r);
    }
    float f(const std::string& k) { return hud.resolveFloat(k).value_or(-1.0f); }
    std::string t(const std::string& k) { return hud.resolveText(k).value_or("<none>"); }
};
} // namespace

TEST(PartyQueueHudTest, PublishesMembersSelectionAndWaitingQueue) {
    Rig rig;
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Attack, "", "enemy_a"));
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Attack, "", "enemy_b"));

    EXPECT_EQ(rig.t("party.selected.id"), "player");
    EXPECT_EQ(rig.f("party.selected.queueCount"), 2.0f);
    EXPECT_EQ(rig.f("party.selected.hasCurrent"), 0.0f);

    auto queue = rig.hud.resolveList("party.selected.queue");
    ASSERT_TRUE(queue.has_value());
    ASSERT_EQ(queue->size(), 2u);
    EXPECT_EQ((*queue)[0].texts.at("target"), "enemy_a");
    EXPECT_EQ((*queue)[0].floats.at("slot"), 1.0f);
    EXPECT_EQ((*queue)[1].texts.at("target"), "enemy_b");

    auto members = rig.hud.resolveList("party.members");
    ASSERT_TRUE(members.has_value());
    ASSERT_EQ(members->size(), 2u);
    EXPECT_EQ((*members)[1].texts.at("name"), "Trask");   // the party's own name wins over displayName
    EXPECT_EQ((*members)[0].floats.at("selected"), 1.0f);
    EXPECT_EQ((*members)[0].floats.at("queued"), 2.0f);
}

TEST(PartyQueueHudTest, ActionsDriveTheControllerAndThePause) {
    Rig rig;
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Attack, "", "enemy_a"));
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Attack, "", "enemy_b"));

    rig.act("party.clearNewest");
    ASSERT_EQ(rig.commands.queuedCount("player"), 1u);
    EXPECT_EQ(rig.commands.queue("player").front().targetId, "enemy_a");

    rig.act("party.next");
    EXPECT_EQ(rig.commands.selectedMember(), "npc_trask");
    UI::HudRecord pick;
    pick.texts["id"] = "player";
    rig.act("party.select", pick);
    EXPECT_EQ(rig.commands.selectedMember(), "player");

    rig.act("combat.togglePause");
    EXPECT_TRUE(rig.paused);
    EXPECT_EQ(rig.f("combat.paused"), 1.0f);
    rig.act("combat.resume");
    EXPECT_FALSE(rig.paused);
}

// combat.queue_icons (EndarSpire2 2027-01-02): every queued record carries icon + iconKey; a "<type>:<action>" key
// beats the "<type>" fallback; a bad key or value is reported by the shared parser.
TEST(PartyQueueHudTest, QueuedActionsCarryTheirAuthoredIcon) {
    Rig rig;
    std::string err;
    auto opts = PCC::roundOptionsFromJson(nlohmann::json{{"queue_icons", {
        {"attack", "ui/icons/attack.png"}, {"item", "ui/icons/item.png"}, {"item:medpac", "ui/icons/medpac.png"}}}}, &err);
    EXPECT_TRUE(err.empty()) << err;
    rig.commands.setRoundOptions(opts);
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Attack, "", "enemy_a"));
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Item, "medpac", ""));
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Item, "grenade", "enemy_a"));
    ASSERT_TRUE(rig.commands.queueSelected(PCC::ActionType::Ability, "flurry", "enemy_a"));
    auto q = rig.hud.resolveList("party.selected.queue");
    ASSERT_TRUE(q.has_value());
    ASSERT_EQ(q->size(), 4u);
    EXPECT_EQ((*q)[0].texts.at("icon"), "ui/icons/attack.png");
    EXPECT_EQ((*q)[0].texts.at("iconKey"), "attack");
    EXPECT_EQ((*q)[1].texts.at("icon"), "ui/icons/medpac.png");
    EXPECT_EQ((*q)[1].texts.at("iconKey"), "item:medpac");
    EXPECT_EQ((*q)[2].texts.at("icon"), "ui/icons/item.png");   // fallback to the type
    EXPECT_EQ((*q)[3].texts.at("icon"), "");                    // nothing authored for abilities
    EXPECT_EQ((*q)[3].texts.at("iconKey"), "ability:flurry");

    std::string bad;
    PCC::roundOptionsFromJson(nlohmann::json{{"queue_icons", {{"spell", "x.png"}}}}, &bad);
    EXPECT_NE(bad.find("queue_icons key 'spell'"), std::string::npos) << bad;
}
