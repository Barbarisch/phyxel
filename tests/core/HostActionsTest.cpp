#include <gtest/gtest.h>
#include <set>

#include "core/HostActions.h"
#include "story/StoryTypes.h"
#include "core/Party.h"
#include "core/ObjectiveTracker.h"
#include "core/NPCManager.h"
#include "core/GameDefinitionLoader.h"
#include "core/SoundRegistry.h"
#include "ui/DialogueSystem.h"
#include "ui/UISystem.h"
#include "ui/UIWidget.h"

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
#include "physics/PhysicsWorld.h"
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

// ---------------------------------------------------------------------------------------------------------------------
// Feedback 2026-12-17 (EndarSpire2): a story beat had no transient visual effect. spawn_effect is a one-shot burst from
// a named preset; an unknown preset must fail with a reason, never silently become sparks.
// ---------------------------------------------------------------------------------------------------------------------
#include "core/VfxSystem.h"

TEST(HostActionsTest, SpawnEffectBurstsAndRefusesWithAReason) {
    VfxSystem vfx;
    std::string err;
    const nlohmann::json pos = {{"x", 1}, {"y", 2}, {"z", 3}};

    for (const char* name : {"explosion", "smoke", "flash", "spark", "sparks", "fireball", "heal"})
        EXPECT_TRUE(VfxSystem::burstPreset(name, nullptr)) << name;
    EXPECT_FALSE(VfxSystem::burstPreset("explosoin", nullptr));

    ASSERT_TRUE(HostActions::spawnEffect({{"effect", "explosion"}, {"position", pos}}, &vfx, &err)) << err;
    const size_t one = vfx.getActiveCount();
    EXPECT_GT(one, 100u);   // the explosion preset is a 160-particle spray (pool permitting)

    // scale 2 = 4x the particles (count by scale^2)
    VfxSystem big;
    ASSERT_TRUE(HostActions::spawnEffect({{"effect", "explosion"}, {"position", pos}, {"scale", 2}}, &big, &err)) << err;
    EXPECT_GT(big.getActiveCount(), one * 3);

    // duration sets the particles' lifetime: after 0.5 s a 0.2 s smoke is gone, a default (3 s) smoke is not
    VfxSystem shortSmoke, longSmoke;
    ASSERT_TRUE(HostActions::spawnEffect({{"effect", "smoke"}, {"position", pos}, {"duration", 0.2}}, &shortSmoke, &err));
    ASSERT_TRUE(HostActions::spawnEffect({{"effect", "smoke"}, {"position", pos}}, &longSmoke, &err));
    for (int i = 0; i < 10; ++i) { shortSmoke.update(0.05f); longSmoke.update(0.05f); }
    EXPECT_EQ(shortSmoke.getActiveCount(), 0u);
    EXPECT_GT(longSmoke.getActiveCount(), 0u);

    VfxSystem none;
    EXPECT_FALSE(HostActions::spawnEffect({{"effect", "explosoin"}, {"position", pos}}, &none, &err));
    EXPECT_NE(err.find("unknown effect 'explosoin'"), std::string::npos) << err;
    EXPECT_NE(err.find("explosion"), std::string::npos) << err;   // the known list
    EXPECT_FALSE(HostActions::spawnEffect({{"position", pos}}, &none, &err));
    EXPECT_NE(err.find("missing 'effect'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::spawnEffect({{"effect", "smoke"}, {"position", {{"x", 1}}}}, &none, &err));
    EXPECT_NE(err.find("numeric x, y, z"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::spawnEffect({{"effect", "smoke"}, {"position", pos}, {"scale", 0}}, &none, &err));
    EXPECT_NE(err.find("'scale'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::spawnEffect({{"effect", "smoke"}, {"position", pos}, {"duration", -1}}, &none, &err));
    EXPECT_NE(err.find("'duration'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::spawnEffect({{"effect", "smoke"}, {"position", pos}}, nullptr, &err));
    EXPECT_NE(err.find("no VFX system"), std::string::npos) << err;
    EXPECT_EQ(none.getActiveCount(), 0u);   // every refusal spawned nothing
}

// Feedback 2026-12-17: fire_trigger listed a failed action under "executed" with success:true. Hosts now report each
// failure to the TriggerSystem, which records it and emits trigger_action_failed; callers read it back by count.
#include "core/TriggerSystem.h"

TEST(HostActionsTest, TriggerSystemRecordsActionFailures) {
    TriggerSystem ts;
    std::vector<std::string> emitted;
    ts.setEventSink([&](const std::string& type, const nlohmann::json& d) { emitted.push_back(type + ":" + d.value("error", "")); });
    ts.setActionExecutor([&](const nlohmann::json& a, const std::string& tid) {
        if (a.value("type", "") == "bad") ts.reportActionFailure("bad", tid, "no such thing");
    });

    const size_t before = ts.actionFailureCount();
    ts.executeHostAction({{"type", "good"}}, "t1");
    EXPECT_TRUE(ts.actionFailuresSince(before).empty());
    ts.executeHostAction({{"type", "bad"}}, "t1");
    const auto f = ts.actionFailuresSince(before);
    ASSERT_EQ(f.size(), 1u);
    EXPECT_EQ(f[0].value("type", ""), "bad");
    EXPECT_EQ(f[0].value("trigger", ""), "t1");
    EXPECT_EQ(f[0].value("error", ""), "no such thing");
    ASSERT_EQ(emitted.size(), 1u);
    EXPECT_EQ(emitted[0], "trigger_action_failed:no such thing");

    // the record is bounded (64) but the count is not; asking past the window returns what is kept
    for (int i = 0; i < 100; ++i) ts.reportActionFailure("bad", "t2", "x");
    EXPECT_EQ(ts.actionFailureCount(), before + 101);
    EXPECT_EQ(ts.actionFailuresSince(before).size(), 64u);
    EXPECT_EQ(ts.actionFailuresSince(ts.actionFailureCount()).size(), 0u);
}

// Feedback 2026-12-17: authors named the NPC with "npc" / "entity_id" and gave top-level x, y, z; only
// name/id + position were read, so the action looked like it did nothing. Every spelling resolves the same NPC
// (here: none exists, so each must reach the "no NPC named" lookup, not the missing-name or bad-position path).
TEST(HostActionsTest, SetNpcPositionAcceptsEveryNpcKeyAndTopLevelCoordinates) {
    NPCManager npcs;
    std::string err;
    for (const char* key : {"name", "npc", "id", "entity_id"}) {
        err.clear();
        EXPECT_FALSE(HostActions::setNpcPosition({{key, "npc_Trask"}, {"x", 1.0}, {"y", 2.0}, {"z", 3.0}}, &npcs, &err));
        EXPECT_NE(err.find("no NPC named 'Trask'"), std::string::npos) << key << ": " << err;
    }
    err.clear();
    EXPECT_FALSE(HostActions::setNpcPosition({{"npc", "Trask"}}, &npcs, &err));
    EXPECT_NE(err.find("numeric x, y, z"), std::string::npos) << err;
}

// Feedback 2026-12-17: spawn_npc reported success while ignoring maxHealth / interactable. A wrongly-typed field is
// now refused before anything is created (no half-made actor).
TEST(HostActionsTest, SpawnNpcRefusesBadlyTypedFieldsBeforeCreatingAnything) {
    NPCManager npcs;
    std::string err;
    const nlohmann::json pos = {{"x", 1}, {"y", 2}, {"z", 3}};
    EXPECT_FALSE(HostActions::spawnNpc({{"name", "A"}, {"position", pos}, {"maxHealth", "twelve"}}, &npcs, &err));
    EXPECT_NE(err.find("'maxHealth' must be a number"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::spawnNpc({{"name", "A"}, {"position", pos}, {"maxHealth", 0}}, &npcs, &err));
    EXPECT_NE(err.find("must be > 0"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::spawnNpc({{"name", "A"}, {"position", pos}, {"interactable", "no"}}, &npcs, &err));
    EXPECT_NE(err.find("'interactable' must be true or false"), std::string::npos) << err;
    EXPECT_EQ(npcs.getNPC("A"), nullptr);
}

// Feedback 2026-12-18: set_spawn_point / respawn_player take {x,y,z} or {"position": {x,y,z}}; anything else is
// refused with a reason, and respawn_player with no player is refused.
TEST(HostActionsTest, SpawnPointParsingAndRespawnWithoutAPlayer) {
    glm::vec3 p(0.0f);
    std::string err;
    EXPECT_TRUE(Phyxel::Core::HostActions::parseSpawnPoint({{"x", 1}, {"y", 2}, {"z", 3}}, p, &err));
    EXPECT_EQ(p, glm::vec3(1, 2, 3));
    EXPECT_TRUE(Phyxel::Core::HostActions::parseSpawnPoint({{"position", {{"x", 4}, {"y", 5}, {"z", 6}}}}, p, &err));
    EXPECT_EQ(p, glm::vec3(4, 5, 6));
    EXPECT_FALSE(Phyxel::Core::HostActions::parseSpawnPoint({{"x", 1}, {"z", 3}}, p, &err));
    EXPECT_NE(err.find("{x, y, z}"), std::string::npos) << err;
    EXPECT_FALSE(Phyxel::Core::HostActions::parseSpawnPoint({{"position", "home"}}, p, &err));
    err.clear();
    EXPECT_FALSE(Phyxel::Core::HostActions::revivePlayerAt(nullptr, p, &err));
    EXPECT_NE(err.find("no player"), std::string::npos) << err;
}

// Feedback 2026-12-19: "set_ambient_emitter_active" failed as just "unknown action type" while the action exists as
// "set_ambient_emitter". The error names the closest known action; an unrelated name gets no guess.
TEST(HostActionsUnknown, NamesTheClosestKnownAction) {
    const std::vector<std::string> known = {"set_ambient_emitter", "set_story_variable", "show_victory", "play_sound"};
    using Phyxel::Core::HostActions::unknownActionError;
    EXPECT_EQ(unknownActionError("set_ambient_emitter_active", known),
              "unknown action type 'set_ambient_emitter_active' - did you mean 'set_ambient_emitter'?");
    EXPECT_NE(unknownActionError("show_vicotry", known).find("did you mean 'show_victory'"), std::string::npos);
    EXPECT_NE(unknownActionError("set_variable", known).find("did you mean 'set_story_variable'"), std::string::npos)
        << unknownActionError("set_variable", known);
    EXPECT_EQ(unknownActionError("teleport_moon", known), "unknown action type 'teleport_moon'");
}

// Feedback 2026-12-19 (EndarSpire2): add_objective was an unknown trigger action in the editor. One shared
// implementation creates, completes, fails, reveals, hides and removes objectives, and refuses with a reason.
TEST(HostActionsObjectives, AddCompleteFailRevealHideRemoveAndRefusals) {
    using Phyxel::Core::HostActions::objectiveAction;
    using json = nlohmann::json;
    ObjectiveTracker t;
    std::string err;
    ASSERT_TRUE(objectiveAction({{"type", "add_objective"}, {"id", "escape_main"}, {"title", "Escape"},
                                 {"description", "Reach the exit"}, {"category", "main"}, {"priority", 100},
                                 {"hidden", true}}, &t, &err)) << err;
    const auto* o = t.getObjective("escape_main");
    ASSERT_NE(o, nullptr);
    EXPECT_EQ(o->title, "Escape");
    EXPECT_EQ(o->priority, 100);
    EXPECT_TRUE(o->hidden);
    EXPECT_FALSE(objectiveAction({{"type", "add_objective"}, {"id", "escape_main"}, {"title", "Again"}}, &t, &err));
    EXPECT_NE(err.find("already exists"), std::string::npos) << err;
    EXPECT_FALSE(objectiveAction({{"type", "add_objective"}, {"id", "no_title"}}, &t, &err));
    EXPECT_NE(err.find("title"), std::string::npos) << err;
    EXPECT_TRUE(objectiveAction({{"type", "reveal_objective"}, {"id", "escape_main"}}, &t, &err)) << err;
    EXPECT_FALSE(t.getObjective("escape_main")->hidden);
    EXPECT_TRUE(objectiveAction({{"type", "complete_objective"}, {"id", "escape_main"}}, &t, &err)) << err;
    EXPECT_EQ(t.getObjective("escape_main")->status, Objective::Status::Completed);
    EXPECT_FALSE(objectiveAction({{"type", "fail_objective"}, {"id", "nope"}}, &t, &err));
    EXPECT_NE(err.find("no objective 'nope'"), std::string::npos) << err;
    EXPECT_TRUE(objectiveAction({{"type", "remove_objective"}, {"id", "escape_main"}}, &t, &err)) << err;
    EXPECT_EQ(t.getObjective("escape_main"), nullptr);
    EXPECT_FALSE(objectiveAction({{"type", "complete_objective"}, {"id", "escape_main"}}, nullptr, &err));
}

// Feedback 2026-12-20 (EndarSpire2): an actor mapped Attack -> g1a1 and Death -> die (both clips present), yet
// play_npc_animation "attack" and set_npc_dead refused with "has no clip". The shared actions must resolve a
// requested state name through the actor's animationMapping, the same table the animation state machine uses.
// The spider rig has no clip literally named "attack" or "death*", only Spider_Armature|Attack / |die.
TEST(HostActionsTest, ActorActionsResolveThroughTheAnimationMapping) {
    Physics::PhysicsWorld physics;
    physics.initialize();
    EntityRegistry registry;
    NPCManager npcs;
    npcs.setPhysicsWorld(&physics);
    npcs.setEntityRegistry(&registry);
    auto* npc = npcs.spawnNPC("Trooper", "resources/animated_characters/character_spider.anim", {0.0f, 16.0f, 0.0f},
                              NPCBehaviorType::Idle);
    ASSERT_NE(npc, nullptr);
    auto* ch = npc->getAnimatedCharacter();
    ASSERT_NE(ch, nullptr);
    std::string err;

    // Unmapped: still refused, naming the request.
    EXPECT_FALSE(HostActions::playNpcAnimation({{"name", "Trooper"}, {"clip", "attack"}}, &npcs, &err));
    EXPECT_NE(err.find("has no clip 'attack'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::setNpcDead({{"name", "Trooper"}}, &npcs, &err));
    ASSERT_NE(npc->getHealthComponent(), nullptr);
    EXPECT_TRUE(npc->getHealthComponent()->isAlive()) << "a refused set_npc_dead changes nothing";

    ch->setAnimationMapping("Attack", "Spider_Armature|Attack");
    ch->setAnimationMapping("Death", "Spider_Armature|die");

    err.clear();
    EXPECT_TRUE(HostActions::playNpcAnimation({{"name", "Trooper"}, {"clip", "attack"}}, &npcs, &err)) << err;
    EXPECT_EQ(ch->getCurrentClipName(), "Spider_Armature|Attack");
    EXPECT_TRUE(HostActions::playNpcAnimation({{"name", "Trooper"}, {"clip", "Attack"}}, &npcs, &err)) << err;

    err.clear();
    EXPECT_TRUE(HostActions::setNpcDead({{"name", "Trooper"}}, &npcs, &err)) << err;
    EXPECT_EQ(ch->clipForState(Scene::AnimatedCharacterState::Death, false), "Spider_Armature|die");
    // Feedback 2026-12-27: dead logically as well as visually.
    EXPECT_FALSE(npc->getHealthComponent()->isAlive());
    EXPECT_EQ(npc->getHealthComponent()->getHealth(), 0.0f);

    // A mapping to a clip the rig lacks is refused and names the mapped clip.
    auto* other = npcs.spawnNPC("Ghost", "resources/animated_characters/character_spider.anim", {4.0f, 16.0f, 0.0f},
                                NPCBehaviorType::Idle);
    ASSERT_NE(other, nullptr);
    other->getAnimatedCharacter()->setAnimationMapping("Death", "no_such_clip");
    EXPECT_FALSE(HostActions::setNpcDead({{"name", "Ghost"}}, &npcs, &err));
    EXPECT_NE(err.find("no_such_clip"), std::string::npos) << err;
}

// EndarSpire2 2026-12-31: a mapped Death clip overrode `backward` and a cinematic could not pick its death clip.
// `backward` now uses the mapping's "DeathBack" entry, and "clip" names the clip (an unknown one is refused).
TEST(HostActionsTest, SetNpcDeadPicksTheBackwardOrNamedDeathClip) {
    Physics::PhysicsWorld physics;
    physics.initialize();
    EntityRegistry registry;
    NPCManager npcs;
    npcs.setPhysicsWorld(&physics);
    npcs.setEntityRegistry(&registry);
    const std::string rig = "resources/animated_characters/character_spider.anim";
    auto spawn = [&](const std::string& name, float x) {
        auto* n = npcs.spawnNPC(name, rig, {x, 16.0f, 0.0f}, NPCBehaviorType::Idle);
        EXPECT_NE(n, nullptr);
        n->getAnimatedCharacter()->setAnimationMapping("Death", "Spider_Armature|die");
        n->getAnimatedCharacter()->setAnimationMapping("DeathBack", "Spider_Armature|die_2");
        return n->getAnimatedCharacter();
    };
    std::string err;
    auto* back = spawn("Back", 0.0f);
    ASSERT_TRUE(HostActions::setNpcDead({{"name", "Back"}, {"backward", true}}, &npcs, &err)) << err;
    EXPECT_EQ(back->clipForState(Scene::AnimatedCharacterState::Death, false), "Spider_Armature|die_2");

    auto* front = spawn("Front", 4.0f);
    ASSERT_TRUE(HostActions::setNpcDead({{"name", "Front"}}, &npcs, &err)) << err;
    EXPECT_EQ(front->clipForState(Scene::AnimatedCharacterState::Death, false), "Spider_Armature|die");

    auto* named = spawn("Named", 8.0f);
    ASSERT_TRUE(HostActions::setNpcDead({{"name", "Named"}, {"clip", "Spider_Armature|fall"}}, &npcs, &err)) << err;
    EXPECT_EQ(named->clipForState(Scene::AnimatedCharacterState::Death, false), "Spider_Armature|fall");

    auto* bad = npcs.spawnNPC("Bad", rig, {12.0f, 16.0f, 0.0f}, NPCBehaviorType::Idle);
    ASSERT_NE(bad, nullptr);
    EXPECT_FALSE(HostActions::setNpcDead({{"name", "Bad"}, {"clip", "no_such_clip"}}, &npcs, &err));
    EXPECT_NE(err.find("no clip 'no_such_clip'"), std::string::npos) << err;
    EXPECT_TRUE(bad->getHealthComponent()->isAlive()) << "a refused set_npc_dead changes nothing";
}

// EndarSpire2 2026-12-27: party membership as shared trigger / dialogue actions.
TEST(HostActionsTest, PartyActionsAddRemoveAndHandOverTheLead) {
    Party party;
    std::string err, evt;
    nlohmann::json data;
    ASSERT_TRUE(HostActions::partyAction({{"type", "add_party_member"}, {"entity_id", "Trask Ulgo"}, {"level", 2}},
                                         &party, 1, &evt, &data, &err)) << err;
    EXPECT_EQ(evt, "party_joined");
    ASSERT_TRUE(party.hasMember("npc_Trask Ulgo")) << "a bare NPC name resolves to its entity id";
    EXPECT_EQ(party.getMember("npc_Trask Ulgo")->name, "Trask Ulgo");
    EXPECT_EQ(party.getLeaderId(), "npc_Trask Ulgo") << "the first member leads";
    ASSERT_TRUE(HostActions::partyAction({{"type", "join_party"}, {"entity_id", "npc_Bastila"}}, &party, 3, &evt, &data, &err));
    EXPECT_EQ(party.getMember("npc_Bastila")->characterLevel, 3);
    ASSERT_TRUE(HostActions::partyAction({{"type", "set_party_leader"}, {"entity_id", "Bastila"}}, &party, 1, &evt, &data, &err));
    EXPECT_EQ(evt, "party_leader_changed");
    EXPECT_EQ(party.getLeaderId(), "npc_Bastila");
    ASSERT_TRUE(HostActions::partyAction({{"type", "remove_party_member"}, {"entity_id", "Bastila"}}, &party, 1, &evt, &data, &err));
    EXPECT_EQ(evt, "party_left");
    EXPECT_EQ(party.getLeaderId(), "npc_Trask Ulgo") << "a removed leader hands over";
    EXPECT_FALSE(HostActions::partyAction({{"type", "set_party_leader"}, {"entity_id", "Nobody"}}, &party, 1, &evt, &data, &err));
    EXPECT_NE(err.find("not in the party"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::partyAction({{"type", "add_party_member"}}, &party, 1, &evt, &data, &err));
    EXPECT_EQ(party.size(), 1);
}

// EndarSpire2 2026-12-27: a story sequence opens a tutorial card or a project menu declaratively, in both hosts.
TEST(HostActionsTest, TutorialCardIsANormalizedNarrativeCard) {
    using Phyxel::Core::HostActions::narrativeCard;
    nlohmann::json card; std::string err;
    ASSERT_TRUE(narrativeCard({{"type", "show_tutorial"}, {"id", 2}, {"text", "Press Space to jump."}}, &card, &err)) << err;
    EXPECT_EQ(card["kind"], "tutorial");
    EXPECT_EQ(card["id"], "2");
    EXPECT_EQ(card["after"], "resume");
    EXPECT_EQ(card["button"], "Got it");
    ASSERT_TRUE(card["text"].is_array());
    EXPECT_EQ(card["text"][0], "Press Space to jump.");

    ASSERT_TRUE(narrativeCard({{"type", "show_narrative"}, {"title", "Act II"}, {"text", {"a", "b"}}, {"after", "credits"}}, &card, &err));
    EXPECT_EQ(card["kind"], "narrative");
    EXPECT_EQ(card["after"], "credits");
    EXPECT_EQ(card["text"].size(), 2u);

    EXPECT_FALSE(narrativeCard({{"type", "show_tutorial"}, {"text", "no id"}}, &card, &err));
    EXPECT_NE(err.find("id"), std::string::npos) << err;
    EXPECT_FALSE(narrativeCard({{"type", "show_narrative"}, {"text", "x"}, {"after", "nowhere"}}, &card, &err));
    EXPECT_NE(err.find("nowhere"), std::string::npos) << err;
    EXPECT_FALSE(narrativeCard({{"type", "show_narrative"}}, &card, &err));
    EXPECT_FALSE(narrativeCard({{"type", "show_narrative"}, {"text", {1, 2}}}, &card, &err));
}

TEST(HostActionsTest, MenuActionsShowAndHideARegisteredMenuAndRefuseAnUnknownOne) {
    using Phyxel::Core::HostActions::menuAction;
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    ui.addScreen("tutorial_jump", std::make_unique<Phyxel::UI::UIPanel>());
    ui.hideScreen("tutorial_jump");
    std::string err, evt; nlohmann::json data;
    ASSERT_TRUE(menuAction({{"type", "show_menu"}, {"name", "tutorial_jump"}}, &ui, &evt, &data, &err)) << err;
    EXPECT_TRUE(ui.isScreenVisible("tutorial_jump"));
    EXPECT_EQ(evt, "menu_shown");
    EXPECT_EQ(data["name"], "tutorial_jump");
    ASSERT_TRUE(menuAction({{"type", "hide_menu"}, {"name", "tutorial_jump"}}, &ui, &evt, &data, &err)) << err;
    EXPECT_FALSE(ui.isScreenVisible("tutorial_jump"));
    EXPECT_EQ(evt, "menu_hidden");

    EXPECT_FALSE(menuAction({{"type", "show_menu"}, {"name", "__probe_tutorial_menu"}}, &ui, &evt, &data, &err));
    EXPECT_NE(err.find("__probe_tutorial_menu"), std::string::npos) << err;
    EXPECT_FALSE(menuAction({{"type", "show_menu"}}, &ui, &evt, &data, &err));
    EXPECT_FALSE(menuAction({{"type", "show_menu"}, {"name", "x"}}, nullptr, &evt, &data, &err));
}

TEST(HostActionsTest, SetNpcActiveTakesTheSameNpcOutAndBringsItBackWithItsState) {
    // EndarSpire2 2026-12-27: a cutscene proxy must leave the world and later return as the same identity.
    Physics::PhysicsWorld physics;
    physics.initialize();
    EntityRegistry registry;
    NPCManager npcs;
    npcs.setPhysicsWorld(&physics);
    npcs.setEntityRegistry(&registry);
    auto* npc = npcs.spawnNPC("Proxy", "resources/animated_characters/character_spider.anim", {1.0f, 16.0f, 2.0f},
                              NPCBehaviorType::Idle);
    ASSERT_NE(npc, nullptr);
    npc->setAuthoredDefinition(R"({"name":"Proxy","animFile":"resources/animated_characters/character_spider.anim"})");
    ASSERT_NE(npc->getHealthComponent(), nullptr);
    npc->getHealthComponent()->setHealth(37.0f);

    nlohmann::json spawned;
    auto spawn = [&](const nlohmann::json& def, std::string*) {
        spawned = def;
        auto* n = npcs.spawnNPC(def["name"].get<std::string>(), def.value("animFile", std::string()),
                                {def["position"]["x"].get<float>(), def["position"]["y"].get<float>(),
                                 def["position"]["z"].get<float>()}, NPCBehaviorType::Idle);
        return n != nullptr;
    };
    std::string err, ev;
    nlohmann::json data;

    ASSERT_TRUE(HostActions::setNpcActive({{"npc", "Proxy"}, {"active", false}}, &npcs, spawn, &ev, &data, &err)) << err;
    EXPECT_EQ(ev, "npc_deactivated");
    EXPECT_EQ(npcs.getNPC("Proxy"), nullptr);
    EXPECT_TRUE(npcs.isInactive("Proxy"));
    // Idempotent, and an unknown NPC is refused with its name.
    EXPECT_TRUE(HostActions::setNpcActive({{"npc", "Proxy"}, {"active", false}}, &npcs, spawn, &ev, &data, &err));
    EXPECT_FALSE(HostActions::setNpcActive({{"npc", "Nobody"}, {"active", true}}, &npcs, spawn, &ev, &data, &err));
    EXPECT_NE(err.find("Nobody"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::setNpcActive({{"npc", "Proxy"}}, &npcs, spawn, &ev, &data, &err));   // no 'active'

    // Back, relocated: the authored definition is what is spawned, at the new place, with the old health.
    ASSERT_TRUE(HostActions::setNpcActive({{"npc", "Proxy"}, {"active", true}, {"position", {{"x", 5}, {"y", 16}, {"z", 6}}}},
                                          &npcs, spawn, &ev, &data, &err)) << err;
    EXPECT_EQ(ev, "npc_activated");
    EXPECT_EQ(spawned.value("animFile", std::string()), "resources/animated_characters/character_spider.anim");
    EXPECT_FLOAT_EQ(spawned["position"]["x"].get<float>(), 5.0f);
    EXPECT_FALSE(spawned.contains("active"));
    ASSERT_NE(npcs.getNPC("Proxy"), nullptr);
    EXPECT_FALSE(npcs.isInactive("Proxy"));
    EXPECT_FLOAT_EQ(npcs.getNPC("Proxy")->getHealthComponent()->getHealth(), 37.0f);

    // Out and back with no position/yaw: it returns where it left, FACING the way it faced.
    npcs.getNPC("Proxy")->setRotation(glm::angleAxis(glm::radians(90.0f), glm::vec3(0.0f, 1.0f, 0.0f)));
    ASSERT_TRUE(HostActions::setNpcActive({{"npc", "Proxy"}, {"active", false}}, &npcs, spawn, &ev, &data, &err)) << err;
    ASSERT_TRUE(HostActions::setNpcActive({{"npc", "Proxy"}, {"active", true}}, &npcs, spawn, &ev, &data, &err)) << err;
    EXPECT_NEAR(spawned["yaw"].get<float>(), 90.0f, 0.01f);
    EXPECT_FLOAT_EQ(spawned["position"]["x"].get<float>(), 5.0f);
}

TEST(HostActionsTest, ValidationRefusesUnknownActionTypesAndABareAction) {
    using GDL = GameDefinitionLoader;
    EXPECT_NE(GDL::unknownActionTypes({{"type", "set_npc_activ"}, {"npc", "x"}, {"active", false}}).find("single action"),
              std::string::npos);
    const nlohmann::json ok = {{"triggers", {{{"when", {{"event", "game_started"}}},
                                              {"then", {{{"type", "set_npc_active"}, {"npc", "a"}, {"active", false}}}}}}}};
    EXPECT_EQ(GDL::unknownActionTypes(ok), "");
    nlohmann::json bad = ok;
    bad["triggers"][0]["then"][0]["on_complete"] = {{{"type", "make_coffee"}}};
    bad["triggers"][0]["then"][0]["type"] = "walk_npc_to";
    const std::string why = GDL::unknownActionTypes(bad);
    EXPECT_NE(why.find("make_coffee"), std::string::npos) << why;
    EXPECT_NE(why.find("triggers[0].then[0].on_complete[0]"), std::string::npos) << why;
    const nlohmann::json scenes = {{"scenes", {{{"id", "s"}, {"definition", {{"triggers", bad["triggers"]}}}}}}};
    EXPECT_NE(GDL::unknownActionTypes(scenes).find("scenes[0].definition.triggers[0]"), std::string::npos);
}

TEST(HostActionsTest, RegionEditRefusesBadInputBeforeTouchingTheWorld) {
    std::string err;
    size_t changed = 0;
    EXPECT_FALSE(HostActions::regionEdit({{"type", "clear_region"}, {"from", {{"x", 0}, {"y", 0}, {"z", 0}}}}, nullptr,
                                         &changed, &err));
    EXPECT_NE(err.find("'from' and 'to'"), std::string::npos) << err;
    const nlohmann::json box = {{"x", 0}, {"y", 0}, {"z", 0}};
    EXPECT_FALSE(HostActions::regionEdit({{"type", "fill_region"}, {"from", box}, {"to", box}}, nullptr, &changed, &err));
    EXPECT_NE(err.find("material"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::regionEdit({{"type", "fill_region"}, {"from", box}, {"to", box}, {"material", "NoSuchStone"}},
                                         nullptr, &changed, &err));
    EXPECT_NE(err.find("NoSuchStone"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::regionEdit({{"type", "clear_region"}, {"from", box}, {"to", {{"x", 500}, {"y", 500}, {"z", 500}}}},
                                         nullptr, &changed, &err));
    EXPECT_NE(err.find("limit"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::regionEdit({{"type", "clear_region"}, {"from", box}, {"to", box}}, nullptr, &changed, &err));
    EXPECT_NE(err.find("no voxel world"), std::string::npos) << err;
}

TEST(HostActionsTest, SetNpcPinnedHoldsAnNpcWithoutGravityAndRefusesBadInput) {
    // EndarSpire2 2026-12-27: a cinematic actor over empty space fell 1000 m; pinned = no gravity / ground snap.
    Physics::PhysicsWorld physics;
    physics.initialize();
    EntityRegistry registry;
    NPCManager npcs;
    npcs.setPhysicsWorld(&physics);
    npcs.setEntityRegistry(&registry);
    auto* npc = npcs.spawnNPC("Stunt", "resources/animated_characters/character_spider.anim", {1.0f, 40.0f, 2.0f},
                              NPCBehaviorType::Idle);
    ASSERT_NE(npc, nullptr);
    auto* body = npc->getAnimatedCharacter();
    ASSERT_NE(body, nullptr);
    std::string err;
    nlohmann::json data;
    ASSERT_TRUE(HostActions::setNpcPinned({{"npc", "Stunt"}, {"pinned", true}}, &npcs, &data, &err)) << err;
    EXPECT_TRUE(body->isKinematicFrozen());
    EXPECT_EQ(data["npc"], "Stunt");
    EXPECT_EQ(data["pinned"], true);
    const float y0 = npc->getPosition().y;
    for (int i = 0; i < 60; ++i) npcs.update(1.0f / 60.0f);
    EXPECT_NEAR(npc->getPosition().y, y0, 1e-3f) << "a pinned NPC over nothing does not fall";
    ASSERT_TRUE(HostActions::setNpcPinned({{"npc", "Stunt"}, {"pinned", false}}, &npcs, &data, &err)) << err;
    EXPECT_FALSE(body->isKinematicFrozen());

    EXPECT_FALSE(HostActions::setNpcPinned({{"pinned", true}}, &npcs, &data, &err));
    EXPECT_FALSE(HostActions::setNpcPinned({{"npc", "Stunt"}, {"pinned", "yes"}}, &npcs, &data, &err));
    EXPECT_FALSE(HostActions::setNpcPinned({{"npc", "Nobody"}, {"pinned", true}}, &npcs, &data, &err));
    EXPECT_NE(err.find("Nobody"), std::string::npos) << err;
}

// show_party_selection (EndarSpire2 2026-12-27): one validation for both hosts, the screen's tokens, and the result.
TEST(HostActionsTest, PartySelectionCardListsTheChosenMembersAndRefusesBadInput) {
    using namespace Phyxel::Core;
    Party party;
    std::string err;
    nlohmann::json card;
    EXPECT_FALSE(HostActions::partySelectionCard({{"type", "show_party_selection"}, {"id", "p"}}, &party, &card, &err));
    EXPECT_NE(err.find("no members"), std::string::npos) << err;

    party.addMember("npc_Trask", "Trask", 1);
    party.addMember("npc_Ilsa", "Ilsa", 1);
    party.addMember("npc_Bo", "", 1);
    EXPECT_FALSE(HostActions::partySelectionCard({{"type", "show_party_selection"}}, &party, &card, &err));
    EXPECT_NE(err.find("\"id\""), std::string::npos) << err;
    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}, {"members", {"npc_Nobody"}}}, &party, &card, &err));
    EXPECT_NE(err.find("'npc_Nobody' is not in the party"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}, {"allowCancel", "no"}}, &party, &card, &err));

    ASSERT_TRUE(HostActions::partySelectionCard({{"id", "scout"}}, &party, &card, &err)) << err;
    ASSERT_EQ(card["options"].size(), 3u);
    EXPECT_EQ(card["options"][2]["name"], "npc_Bo");   // a member without a name shows its id
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.option.0").value(), "1.  Trask");
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.option.3").value(), "");   // unused row: not built
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.cancel").value(), "Cancel");
    EXPECT_FALSE(HostActions::partySelectionToken(card, "narrative.title").has_value());

    ASSERT_TRUE(HostActions::partySelectionCard({{"id", "scout"}, {"members", {"npc_Ilsa"}}, {"allowCancel", false}},
                                                &party, &card, &err)) << err;
    ASSERT_EQ(card["options"].size(), 1u);
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.cancel").value(), "");   // no Cancel button
    nlohmann::json data;
    EXPECT_FALSE(HostActions::partySelectionResult(card, 1, &data));   // key 2 with one row: ignored
    ASSERT_TRUE(HostActions::partySelectionResult(card, 0, &data));
    EXPECT_EQ(data["member"], "npc_Ilsa");
    EXPECT_EQ(data["id"], "scout");

    for (int i = 0; i < 6; ++i) party.addMember("npc_X" + std::to_string(i), "X", 1);   // 9 members
    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}}, &party, &card, &err));
    EXPECT_NE(err.find("at most 8"), std::string::npos) << err;
}

// EndarSpire2 2026-12-28: an actor pinned while its spawn ground hold still ran was unpinned when the hold ended, so a
// teleport between shots let it fall to y=-55. The pin is its own state: it ends the hold and outlives teleports.
TEST(HostActionsTest, APinSetDuringTheSpawnGroundHoldSurvivesTheHoldAndATeleport) {
    Physics::PhysicsWorld physics;
    physics.initialize();
    EntityRegistry registry;
    NPCManager npcs;
    npcs.setPhysicsWorld(&physics);
    npcs.setEntityRegistry(&registry);
    auto* npc = npcs.spawnNPC("Stunt", "resources/animated_characters/character_spider.anim", {1.0f, 40.0f, 2.0f},
                              NPCBehaviorType::Idle);
    ASSERT_NE(npc, nullptr);
    auto* body = npc->getAnimatedCharacter();
    ASSERT_NE(body, nullptr);
    body->holdUntilGround(0.5f);   // the loader's spawn hold, still running when the trigger pins the actor
    std::string err;
    nlohmann::json data;
    ASSERT_TRUE(HostActions::setNpcPinned({{"npc", "Stunt"}, {"pinned", true}}, &npcs, &data, &err)) << err;
    ASSERT_TRUE(HostActions::setNpcPosition({{"npc", "Stunt"}, {"position", {{"x", 17.2}, {"y", 30.8}, {"z", 16.1}}}},
                                            &npcs, &err)) << err;
    body->holdUntilGround();   // a later hold request does not unpin it either
    for (int i = 0; i < 120; ++i) npcs.update(1.0f / 60.0f);   // 2 s: well past the 0.5 s hold
    EXPECT_TRUE(body->isPinned());
    EXPECT_NEAR(npc->getPosition().y, 30.8f, 1e-3f) << "the pinned actor stays at its shot position";
    EXPECT_NEAR(npc->getPosition().x, 17.2f, 1e-3f);
}

// Feedback 2026-12-30 LOTR_FOFTR: in a small room the speaker frame (2.2 m in front) lay beyond the wall, so the
// cinematic camera filmed the speaker from outside the room. The frame is pulled in until its line is clear.
TEST(HostActionsTest, SpeakerFrameStaysInsideASmallRoom) {
    const glm::vec3 eye(0.0f, 1.55f, 0.0f), fwd(0.0f, 0.0f, 1.0f), right(-1.0f, 0.0f, 0.0f);
    // Room: x in (-1, 1), z in (-1, 1.4), floor y 0, ceiling y 2.4; everything else solid.
    auto room = [](const glm::vec3& p) {
        return !(p.x > -1.0f && p.x < 1.0f && p.z > -1.0f && p.z < 1.4f && p.y > 0.0f && p.y < 2.4f);
    };
    const auto f = HostActions::findClearFrame(eye, fwd, right, 2.2f, 0.6f, room);
    EXPECT_TRUE(f.clear);
    EXPECT_FALSE(room(f.position));
    EXPECT_LT(f.position.z, 1.4f - 0.15f);              // inside the far wall, with the margin
    EXPECT_GE(f.distance, 0.6f);
    EXPECT_GT(f.position.z, eye.z);                      // still in front of the speaker
    // Straight on, the far wall allows at most 1.25 m: the turned (corner) view must be longer.
    EXPECT_GT(glm::length(f.position - eye), 1.3f);

    // Control: open space keeps the requested frame exactly.
    auto open = [](const glm::vec3&) { return false; };
    const auto g = HostActions::findClearFrame(eye, fwd, right, 2.2f, 0.6f, open);
    EXPECT_TRUE(g.clear);
    EXPECT_FLOAT_EQ(g.distance, 2.2f);
    EXPECT_NEAR(glm::length(g.position - (eye + fwd * 2.2f + right * 0.6f)), 0.0f, 1e-5f);
}

// show_party_selection skinning (EndarSpire2 2026-12-30): a project layout file and per-member portraits.
TEST(HostActionsTest, PartySelectionTakesAProjectScreenAndPortraits) {
    using namespace Phyxel::Core;
    Party party;
    party.addMember("npc_Trask", "Trask", 1);
    party.addMember("npc_Carth", "Carth", 1);
    std::string err;
    nlohmann::json card;
    ASSERT_TRUE(HostActions::partySelectionCard({{"id", "p"}, {"screen", "es2_party_select.json"},
        {"portraits", {{"npc_Carth", "resources/ui/po_carth.png"}}}}, &party, &card, &err)) << err;
    EXPECT_EQ(card["screen"], "es2_party_select.json");
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.option.1.portrait").value(), "resources/ui/po_carth.png");
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.option.0.portrait").value(), "") << "no portrait given";
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.option.1.name").value(), "Carth");
    EXPECT_EQ(HostActions::partySelectionToken(card, "party_select.option.1").value(), "2.  Carth") << "unchanged";

    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}, {"screen", "../secret.json"}}, &party, &card, &err));
    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}, {"screen", "ui/x.json"}}, &party, &card, &err));
    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}, {"screen", "x.png"}}, &party, &card, &err));
    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}, {"portraits", {{"npc_Nobody", "a.png"}}}}, &party, &card, &err));
    EXPECT_NE(err.find("npc_Nobody"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::partySelectionCard({{"id", "p"}, {"portraits", {{"npc_Carth", 3}}}}, &party, &card, &err));
}

// EndarSpire2 2027-01-01: character-creation +/- buttons with min/max and a point budget, in both hosts.
TEST(HostActionsTest, AdjustStoryVariableRespectsBoundsAndThePool) {
    Story::WorldState ws;
    std::string err;
    ws.setVariable("points_left", 2);
    const nlohmann::json up = {{"name", "str"}, {"delta", 1}, {"start", 10}, {"min", 8}, {"max", 18},
                               {"pool", "points_left"}};
    EXPECT_TRUE(HostActions::adjustStoryVariable(up, &ws, &err)) << err;
    EXPECT_EQ(std::get<int>(ws.getVariable("str")->value), 11) << "a missing variable starts at 'start'";
    EXPECT_EQ(std::get<int>(ws.getVariable("points_left")->value), 1);
    EXPECT_TRUE(HostActions::adjustStoryVariable(up, &ws, &err)) << err;
    EXPECT_FALSE(HostActions::adjustStoryVariable(up, &ws, &err)) << "the pool is empty";
    EXPECT_NE(err.find("points_left"), std::string::npos) << err;
    EXPECT_EQ(std::get<int>(ws.getVariable("str")->value), 12) << "a refused step changes nothing";
    EXPECT_EQ(std::get<int>(ws.getVariable("points_left")->value), 0);

    nlohmann::json down = up;
    down["delta"] = -1;
    for (int i = 0; i < 4; ++i) EXPECT_TRUE(HostActions::adjustStoryVariable(down, &ws, &err)) << err;
    EXPECT_EQ(std::get<int>(ws.getVariable("str")->value), 8);
    EXPECT_EQ(std::get<int>(ws.getVariable("points_left")->value), 4) << "lowering a stat refunds the pool";
    EXPECT_FALSE(HostActions::adjustStoryVariable(down, &ws, &err)) << "at the minimum";
    EXPECT_EQ(std::get<int>(ws.getVariable("str")->value), 8);

    ws.setVariable("name", std::string("Bastila"));
    EXPECT_FALSE(HostActions::adjustStoryVariable({{"name", "name"}, {"delta", 1}}, &ws, &err));
    EXPECT_FALSE(HostActions::adjustStoryVariable({{"name", "str"}}, &ws, &err)) << "no delta";
    EXPECT_FALSE(HostActions::adjustStoryVariable(up, nullptr, &err));
}

// EndarSpire2 2027-01-01: a Random Name button picks one of an authored list into a story string.
TEST(HostActionsTest, RandomChoiceStoresOneOfTheListAndSeedsDeterministically) {
    using namespace Phyxel;
    const nlohmann::json a = {{"type", "set_story_variable_random_choice"}, {"name", "player_name"},
                              {"choices", {"Revan", "Bastila", "Carth", "Mission"}}, {"seed_variable", "name_seed"}};
    auto run = [&](int seed, int clicks) {
        Story::WorldState w;
        w.setVariable("name_seed", seed);
        std::vector<std::string> picks;
        for (int i = 0; i < clicks; ++i) {
            std::string err, chosen;
            EXPECT_TRUE(Core::HostActions::randomChoiceStoryVariable(a, &w, &err, &chosen)) << err;
            picks.push_back(chosen);
            const auto* v = w.getVariable("player_name");
            EXPECT_TRUE(v && std::get<std::string>(v->value) == chosen);
        }
        EXPECT_EQ(std::get<int>(w.getVariable("name_seed")->value), seed + clicks) << "the seed advances per click";
        return picks;
    };
    const auto first = run(7, 12);
    EXPECT_EQ(first, run(7, 12)) << "same seed, same sequence";
    std::set<std::string> seen(first.begin(), first.end());
    EXPECT_GE(seen.size(), 3u) << "the pick varies";
    for (size_t i = 1; i < first.size(); ++i) EXPECT_NE(first[i], first[i - 1]) << "never repeats the stored value";
    for (const auto& p : first) EXPECT_TRUE(p == "Revan" || p == "Bastila" || p == "Carth" || p == "Mission");

    Story::WorldState w;
    std::string err;
    EXPECT_FALSE(Core::HostActions::randomChoiceStoryVariable({{"name", "x"}, {"choices", nlohmann::json::array()}}, &w, &err));
    EXPECT_NE(err.find("choices"), std::string::npos);
    EXPECT_FALSE(Core::HostActions::randomChoiceStoryVariable({{"name", "x"}, {"choices", {"a", 3}}}, &w, &err));
}
