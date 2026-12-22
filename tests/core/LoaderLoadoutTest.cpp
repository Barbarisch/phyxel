// LoaderLoadoutTest.cpp -- what the game.json loader hands a character beyond its body.
//
// Feedback 2026-12-20 (EndarSpire2):
//  * an idle NPC authored with weapon: <project item> stood empty-handed - only the fighter
//    behaviors read the field, so nothing reached the hand;
//  * a custom player rig ran, attacked and died on its "idle" clip - player.animationMapping was
//    never applied (NPCs got it), and Walk only looked right because the default name is "walk".

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <vector>

#include "core/GameDefinitionLoader.h"
#include "core/ItemRegistry.h"
#include "core/NPCManager.h"
#include "core/NpcHeldItems.h"
#include "physics/PhysicsWorld.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/NPCEntity.h"

using namespace Phyxel;
using json = nlohmann::json;

namespace {
// The shape of EndarSpire2's project item (type 2 = weapon, equipSlot 1 = main hand).
json saberItem(const std::string& id) {
    return json::array({{{"id", id}, {"name", "Test saber"}, {"type", 2}, {"equipSlot", 1},
                         {"templateFile", "weapons/" + id + ".voxel"},
                         {"held", {{"gripBone", "RightHand"}}}}});
}
}  // namespace

TEST(LoaderLoadout, AnIdleNpcWithAnAuthoredWeaponHoldsItInItsMainHand) {
    const std::string id = "_loadout_test_idle_saber";
    ASSERT_EQ(Core::ItemRegistry::instance().loadFromJson(saberItem(id)), 1);
    Scene::NPCEntity npc(nullptr, glm::vec3(0.0f), "Bandon", "__loadout_test_missing__.anim");
    Core::GameSubsystems subs;
    Core::GameDefinitionLoader::applyCombatLoadout(&npc, Core::NPCBehaviorType::Idle,
                                                   json{{"weapon", id}, {"behavior", "idle"}}, subs);
    const auto* held = npc.getEquipment().getItem(Core::EquipSlot::MainHand);
    ASSERT_NE(held, nullptr) << "an idle NPC's authored weapon never reached its hand";
    EXPECT_EQ(held->id, id);
    EXPECT_EQ(Core::NpcHeldItems::desiredItem(npc), id) << "the held-item drawer must want it too";
}

TEST(LoaderLoadout, AnUnknownWeaponOnAnIdleNpcLeavesTheHandEmpty) {
    Scene::NPCEntity npc(nullptr, glm::vec3(0.0f), "Nobody", "__loadout_test_missing__.anim");
    Core::GameSubsystems subs;
    Core::GameDefinitionLoader::applyCombatLoadout(&npc, Core::NPCBehaviorType::Idle,
                                                   json{{"weapon", "_loadout_test_no_such_item"}}, subs);
    EXPECT_EQ(npc.getEquipment().getItem(Core::EquipSlot::MainHand), nullptr);
}

TEST(LoaderLoadout, ThePlayersAnimationMappingReachesItsBody) {
    Physics::PhysicsWorld physics;
    std::vector<std::unique_ptr<Scene::AnimatedVoxelCharacter>> bodies;
    Core::GameSubsystems subs;
    subs.entitySpawner = [&](const std::string&, const glm::vec3& pos, const std::string& anim) -> Scene::Entity* {
        auto ch = std::make_unique<Scene::AnimatedVoxelCharacter>(&physics, pos);
        if (!ch->loadModel(anim.empty() ? "resources/animated_characters/humanoid.anim" : anim)) return nullptr;
        bodies.push_back(std::move(ch));
        return bodies.back().get();
    };
    const json def = {{"player", {{"type", "animated"},
                                  {"animFile", "resources/animated_characters/humanoid.anim"},
                                  {"position", {{"x", 0}, {"y", 20}, {"z", 0}}},
                                  {"animationMapping", {{"Run", "_mapped_run"}, {"Attack", "_mapped_attack"},
                                                        {"Death", "_mapped_death"}}}}}};
    const auto r = Core::GameDefinitionLoader::load(def, subs);
    ASSERT_TRUE(r.success) << r.error;
    ASSERT_EQ(bodies.size(), 1u);
    auto& ch = *bodies[0];
    using S = Scene::AnimatedCharacterState;
    EXPECT_EQ(ch.clipForState(S::Run, false), "_mapped_run");
    EXPECT_EQ(ch.clipForState(S::Attack, false), "_mapped_attack");
    EXPECT_EQ(ch.clipForState(S::Death, false), "_mapped_death");
}

TEST(LoaderLoadout, AProjectWeaponDefinedOnlyInTheDefinitionIsRegisteredBeforeItsNpcLoads) {
    // The item exists ONLY in this definition's "items": the loader must register it before the NPC
    // equips it. (The hosts registered project items after load() returned.)
    const std::string id = "_loadout_test_def_only_saber";
    ASSERT_EQ(Core::ItemRegistry::instance().getItem(id), nullptr);
    const json def = {{"items", saberItem(id)}};
    Core::GameSubsystems subs;
    ASSERT_TRUE(Core::GameDefinitionLoader::load(def, subs).success);
    const auto* item = Core::ItemRegistry::instance().getItem(id);
    ASSERT_NE(item, nullptr) << "load() did not register the definition's items";
    Scene::NPCEntity npc(nullptr, glm::vec3(0.0f), "Bandon2", "__loadout_test_missing__.anim");
    Core::GameDefinitionLoader::applyCombatLoadout(&npc, Core::NPCBehaviorType::Idle, json{{"weapon", id}}, subs);
    ASSERT_NE(npc.getEquipment().getItem(Core::EquipSlot::MainHand), nullptr);
    Core::ItemRegistry::instance().applyProjectItems(json());   // leave no project layer behind
}

TEST(LoaderLoadout, AGripBoneNamedRightHandFindsAnImportedRigsShortHandBone) {
    // An imported rig names its hand "rhand" (parent "Rhand_g"); items author gripBone "RightHand".
    const auto path = std::filesystem::temp_directory_path() / "phyxel_loadout_rhand.anim";
    {
        std::ofstream f(path);
        f << "SKELETON\nBoneCount 4\n"
             "Bone 0 root -1 0 1 0 0 0 0 1 1 1 1\n"
             "Bone 1 Rhand_g 0 0.2 0 0 0 0 0 1 1 1 1\n"
             "Bone 2 rhand 1 0.1 0 0 0 0 0 1 1 1 1\n"
             "Bone 3 hand_l 0 -0.3 0 0 0 0 0 1 1 1 1\n"
             "MODEL\nBoxCount 1\nBox 0 0.1 0.1 0.1 0 0 0\n";
    }
    Physics::PhysicsWorld physics;
    Scene::AnimatedVoxelCharacter ch(&physics, glm::vec3(0.0f, 20.0f, 0.0f));
    ASSERT_TRUE(ch.loadModel(path.string()));
    EXPECT_EQ(ch.resolveBoneId("RightHand"), 2) << "must find 'rhand', not its '_g' parent or nothing";
    EXPECT_EQ(ch.resolveBoneId("rhand"), 2);
    EXPECT_EQ(ch.resolveBoneId("LeftHand"), 3) << "the suffix form 'hand_l'";
    EXPECT_EQ(ch.resolveBoneId("RightFoot"), -1) << "no foot: still not found";
    EXPECT_GE(ch.attachToBone("RightHand", glm::vec3(0.02f), glm::vec3(0.0f), glm::vec4(0.0f), "t"), 0);
    std::filesystem::remove(path);
}

// Positions may be written [x, y, z] (as world from/to always are). They were read with json::value(), which throws on
// an array, so one "position": [x, y, z] aborted the WHOLE definition (found 2026-12-21 while testing feedback).
TEST(LoaderLoadout, ArrayPositionsLoadInsteadOfAbortingTheDefinition) {
    Physics::PhysicsWorld physics;
    std::vector<std::unique_ptr<Scene::AnimatedVoxelCharacter>> bodies;
    std::vector<glm::vec3> spawnedAt;
    Core::GameSubsystems subs;
    subs.entitySpawner = [&](const std::string&, const glm::vec3& pos, const std::string& anim) -> Scene::Entity* {
        auto ch = std::make_unique<Scene::AnimatedVoxelCharacter>(&physics, pos);
        if (!ch->loadModel(anim.empty() ? "resources/animated_characters/humanoid.anim" : anim)) return nullptr;
        spawnedAt.push_back(pos);
        bodies.push_back(std::move(ch));
        return bodies.back().get();
    };
    const json def = {{"player", {{"type", "animated"},
                                  {"animFile", "resources/animated_characters/humanoid.anim"},
                                  {"position", json::array({3.5, 21, -4})}}},
                      {"camera", {{"position", json::array({19, 18.2, 13})}, {"yaw", 120}, {"pitch", -12}}}};
    const auto r = Core::GameDefinitionLoader::load(def, subs);
    ASSERT_TRUE(r.success) << r.error;
    ASSERT_EQ(spawnedAt.size(), 1u);
    EXPECT_FLOAT_EQ(spawnedAt[0].x, 3.5f);
    EXPECT_FLOAT_EQ(spawnedAt[0].z, -4.0f);
}
