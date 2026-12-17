#include <gtest/gtest.h>

#include "core/HostActions.h"
#include "core/NPCManager.h"
#include "core/SoundRegistry.h"
#include "ui/DialogueSystem.h"

using namespace Phyxel;
using namespace Phyxel::Core;

// Feedback 2026-12-16 (EndarSpire2): start_dialogue and play_sound were "Unknown trigger action type" in the editor
// while fire_trigger still reported them executed. Core::HostActions is the one implementation both hosts call; every
// failure comes back as false + a reason (the host logs it and emits "trigger_action_failed"). The success paths
// (an NPC's attached tree starts, a Voice-channel file plays) are exercised live in the engine.

TEST(HostActionsTest, StartDialogueRefusesWithAReason) {
    NPCManager npcs;
    UI::DialogueSystem dialogue;
    std::string err;
    EXPECT_FALSE(HostActions::startNpcDialogue({{"type", "start_dialogue"}}, &npcs, &dialogue, &err));
    EXPECT_NE(err.find("missing 'npc'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::startNpcDialogue({{"npc", "npc_Guide"}}, &npcs, &dialogue, &err));
    EXPECT_NE(err.find("no NPC named 'Guide'"), std::string::npos) << "the npc_ prefix is accepted: " << err;
    EXPECT_FALSE(HostActions::startNpcDialogue({{"npc", "Guide"}}, nullptr, &dialogue, &err));
    EXPECT_FALSE(dialogue.isActive());
}

TEST(HostActionsTest, PlaySoundRefusesWithAReason) {
    SoundRegistry registry;
    std::string err;
    EXPECT_FALSE(HostActions::playSound({{"type", "play_sound"}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("'file' or 'event'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playSound({{"event", "no.such.event"}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("unknown sound event 'no.such.event'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playSound({{"file", "voices/line_001.wav"}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("no audio system"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playSound({{"event", "x"}, {"position", {{"x", 1}}}}, nullptr, &registry, &err));
    EXPECT_NE(err.find("needs x, y and z"), std::string::npos) << err;
}

// ---------------------------------------------------------------------------------------------------------------------
// Feedback 2026-12-16 (EndarSpire2): set_camera_pose, release_camera, set_world_overlays_visible, equip_npc_item,
// play_npc_animation, set_npc_dead and start_combat were standalone-only ("Unknown trigger action type" in the editor),
// so a scripted encounter could not be playtested before packaging. They now live here, called by both hosts.
// ---------------------------------------------------------------------------------------------------------------------

#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "scene/Entity.h"

namespace {
struct FakeActor : Scene::Entity {
    Core::HealthComponent health{10.0f};
    void update(float) override {}
    void render(Graphics::RenderCoordinator*) override {}
    Core::HealthComponent* getHealthComponent() override { return &health; }
};
}  // namespace

TEST(HostActionsTest, ActorActionsRefuseWithAReason) {
    NPCManager npcs;
    std::string err;
    const nlohmann::json pos = {{"x", 1}, {"y", 2}, {"z", 3}};

    EXPECT_FALSE(HostActions::setNpcPosition({{"name", "npc_Guard"}, {"position", pos}}, &npcs, &err));
    EXPECT_NE(err.find("no NPC named 'Guard'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::setNpcPosition({{"name", "Guard"}, {"position", {{"x", 1}}}}, &npcs, &err));
    EXPECT_NE(err.find("numeric x, y, z"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::equipNpcItem({{"name", "Guard"}, {"item", "sword"}}, &npcs, &err));
    EXPECT_NE(err.find("no NPC named 'Guard'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::unequipNpcItem({{"name", "Guard"}}, nullptr, &err));
    EXPECT_NE(err.find("no NPC manager"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playNpcAnimation({{"name", "Guard"}}, &npcs, &err));
    EXPECT_NE(err.find("missing 'clip'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playNpcAnimation({{"name", "Guard"}, {"clip", "point"}}, &npcs, &err));
    EXPECT_NE(err.find("no NPC named 'Guard'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::setNpcDead({{"type", "set_npc_dead"}}, &npcs, &err));
    EXPECT_NE(err.find("missing 'name'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::spawnNpc({{"name", "Guard"}}, &npcs, &err));
    EXPECT_NE(err.find("numeric x, y, z"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::removeNpc({{"name", "Guard"}}, &npcs, &err));
    EXPECT_NE(err.find("no NPC named 'Guard'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::setPlayerPosition({{"position", pos}}, nullptr, &err));
    EXPECT_NE(err.find("no player character"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::seatPlayer({{"type", "seat_player"}}, nullptr, &err));
    EXPECT_NE(err.find("numeric x, y, z"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::playPlayerAnimation({{"clip", "wave"}}, nullptr, &err));
    EXPECT_NE(err.find("no player character"), std::string::npos) << err;
}

TEST(HostActionsTest, CameraPoseResolvesAndValidates) {
    HostActions::CameraContext ctx;
    HostActions::CameraPose pose;
    std::string err;

    // Plain pose: the authored values, unchanged.
    ASSERT_TRUE(HostActions::resolveCameraPose({{"position", {{"x", 4}, {"y", 5}, {"z", 6}}}, {"yaw", -90}, {"pitch", -10},
                                                {"fov", 50}},
                                               ctx, &pose, nullptr, &err))
        << err;
    EXPECT_EQ(pose.position, glm::vec3(4, 5, 6));
    EXPECT_FLOAT_EQ(pose.yaw, -90.0f);
    EXPECT_FLOAT_EQ(pose.pitch, -10.0f);
    EXPECT_TRUE(pose.perspective);
    EXPECT_FLOAT_EQ(pose.fov, 50.0f);

    ASSERT_TRUE(HostActions::resolveCameraPose({{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"projection", "Orthographic"},
                                                {"ortho_scale", 12}},
                                               ctx, &pose, nullptr, &err));
    EXPECT_FALSE(pose.perspective);
    EXPECT_FLOAT_EQ(pose.orthoHalfHeight, 12.0f);

    EXPECT_FALSE(HostActions::resolveCameraPose({{"yaw", 0}}, ctx, &pose, nullptr, &err));
    EXPECT_NE(err.find("numeric x, y, z"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::resolveCameraPose({{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"projection", "fisheye"}}, ctx,
                                                &pose, nullptr, &err));
    EXPECT_NE(err.find("projection must be"), std::string::npos) << err;

    // Validation inside solid rock: rejected (required by default) with the solver's report; accepted when optional.
    ctx.occupied = [](const glm::vec3&) { return true; };
    const nlohmann::json buried = {{"position", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"validation", {{"solve", false}}}};
    nlohmann::json report;
    EXPECT_FALSE(HostActions::resolveCameraPose(buried, ctx, &pose, &report, &err));
    EXPECT_NE(err.find("rejected"), std::string::npos) << err;
    EXPECT_FALSE(report.value("camera_clear", true)) << report.dump();
    nlohmann::json optional = buried;
    optional["validation"]["required"] = false;
    EXPECT_TRUE(HostActions::resolveCameraPose(optional, ctx, &pose, &report, &err)) << err;
}

TEST(HostActionsTest, EncounterKeepsTheLivingAndRefusesWithoutAnEnemy) {
    EntityRegistry reg;
    FakeActor player, rat, deadRat, ally;
    reg.registerEntity(&player, "player");
    reg.registerEntity(&rat, "npc_Rat");
    reg.registerEntity(&deadRat, "npc_DeadRat");
    reg.registerEntity(&ally, "npc_Bram");
    deadRat.health.kill();

    const nlohmann::json action = {{"participants",
                                    {{{"entity_id", "player"}, {"player_side", true}},
                                     {{"entity_id", "npc_Rat"}, {"initiative_bonus", 2}},
                                     {{"entity_id", "npc_DeadRat"}},
                                     {{"entity_id", "npc_Missing"}}}}};
    std::vector<CombatDirector::Combatant> out;
    std::string err;
    ASSERT_TRUE(HostActions::buildEncounter(action, &reg, {"npc_Bram", "player"}, &out, &err)) << err;
    std::vector<std::string> ids;
    for (const auto& c : out) ids.push_back(c.entityId);
    EXPECT_EQ(ids, (std::vector<std::string>{"player", "npc_Rat", "npc_Bram"}))
        << "the dead and the missing are dropped; an ally is added once, on the player's side";
    EXPECT_EQ(out[1].initiativeBonus, 2);
    EXPECT_TRUE(out[2].isPlayerSide);

    rat.health.kill();
    EXPECT_FALSE(HostActions::buildEncounter(action, &reg, {}, &out, &err));
    EXPECT_NE(err.find("no living enemy"), std::string::npos) << err;
    EXPECT_NE(err.find("npc_Missing"), std::string::npos) << "a missing participant is named: " << err;
    EXPECT_FALSE(HostActions::buildEncounter(action, nullptr, {}, &out, &err));
}
