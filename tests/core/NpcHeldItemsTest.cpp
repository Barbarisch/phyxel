// NpcHeldItems: what an NPC holds is drawn at its hand, and a held torch's flame light rides
// the hand (torch feature, increment 1, 2026-09-26). Headless: real NPCManager + humanoid rig,
// real ItemRegistry (resources/items.json), real ItemEffectSystem with a recording light sink.
#include <gtest/gtest.h>

#include "core/ChunkManager.h"
#include "CubeWorldReads.h"   // D4: rig terrain in the switched store
#include "core/CharacterHeldItem.h"
#include "core/ItemDefinition.h"
#include "core/ItemEffectSystem.h"
#include "core/ItemRegistry.h"
#include "core/KinematicVoxelManager.h"
#include "core/NPCManager.h"
#include "core/NpcHeldItems.h"
#include "core/ObjectTemplateManager.h"
#include "physics/PhysicsWorld.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/NPCEntity.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

using namespace Phyxel;
using namespace Phyxel::Core;

namespace {
struct Rig {
    Phyxel::Testing::CubeWorldReads terrain;
    ChunkManager cm;
    Phyxel::Physics::PhysicsWorld physics;
    NPCManager npcs;
    KinematicVoxelManager kin;
    ObjectTemplateManager templates{nullptr};
    ItemEffectSystem effects;
    std::map<int, glm::vec3> lights;   // live point lights by id
    int nextLight = 1;
    std::unique_ptr<NpcHeldItems> held;

    Rig() {
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        for (int x = 0; x < 32; ++x)   // D4: the floor in the switched store (was an empty Chunk)
            for (int z = 0; z < 32; ++z) terrain.addCube(glm::ivec3(x, 15, z));
        terrain.install(cm);
        physics.initialize();
        npcs.setChunkManager(&cm);
        npcs.setPhysicsWorld(&physics);
        ItemRegistry::instance().loadFromFile("resources/items.json");
        effects.setLightCallbacks(
            [this](const glm::vec3& p, const glm::vec3&, float, float) { lights[nextLight] = p; return nextLight++; },
            [this](int id, const glm::vec3& p) { lights[id] = p; },
            [this](int id) { lights.erase(id); });
        ObjectTemplateManager* t = &templates;
        held = std::make_unique<NpcHeldItems>(&kin, [t](const ItemDefinition& d) -> const VoxelTemplate* {
            if (const VoxelTemplate* v = t->getTemplate(d.id)) return v;
            t->loadTemplate("resources/templates/" + d.templateFile, d.id);
            return t->getTemplate(d.id);
        }, &effects);
    }
    Scene::NPCEntity* spawn(const std::string& name, glm::vec3 at) {
        return npcs.spawnNPC(name, "resources/animated_characters/humanoid.anim", at, NPCBehaviorType::Idle);
    }
    void tick(int frames = 3) {
        for (int i = 0; i < frames; ++i) {
            npcs.update(1.0f / 30.0f);
            held->update(npcs);
            effects.update(1.0f / 30.0f);
        }
    }
};
}  // namespace

TEST(CharacterHeldItemTest, PoseTelemetryTracksTheRenderedGripFrame) {
    ItemRegistry::instance().loadFromFile("resources/items.json");
    KinematicVoxelManager kinematic;
    ObjectTemplateManager templates(nullptr);
    CharacterHeldItem held(
        "player_main_hand", &kinematic,
        [&templates](const ItemDefinition& definition) -> const VoxelTemplate* {
            if (const VoxelTemplate* found = templates.getTemplate(definition.id)) return found;
            templates.loadTemplate("resources/templates/" + definition.templateFile,
                                   definition.id);
            return templates.getTemplate(definition.id);
        });
    Scene::AnimatedVoxelCharacter character(nullptr, glm::vec3(0.0f, 10.0f, 0.0f));
    ASSERT_TRUE(character.loadModel("resources/animated_characters/humanoid.anim"));
    held.setCharacter(&character);
    held.setItem("short_sword");

    float maximumGripError = 0.0f;
    for (int frame = 0; frame < 8; ++frame) {
        character.update(1.0f / 30.0f);
        held.update();
        maximumGripError = std::max(maximumGripError, held.poseTelemetry().gripError);
    }

    ASSERT_EQ(held.heldItem(), "short_sword");
    const auto& pose = held.poseTelemetry();
    ASSERT_TRUE(pose.valid);
    EXPECT_EQ(pose.samples, 8u);
    EXPECT_LT(maximumGripError, 1.0e-4f)
        << "the authored item grip must remain on the rendered hand while the visual spring moves; "
        << "boneGrip=(" << pose.boneGripWorld.x << ',' << pose.boneGripWorld.y << ','
        << pose.boneGripWorld.z << ") itemGrip=(" << pose.itemGripWorld.x << ','
        << pose.itemGripWorld.y << ',' << pose.itemGripWorld.z << ')';
    EXPECT_NEAR(glm::length(pose.longAxisWorld), 1.0f, 1.0e-5f);
    EXPECT_TRUE(std::isfinite(pose.axisDeltaDegrees));
}

// The contract: a townsperson given a torch holds it at the right hand, and the torch's flame
// light sits at the torch's flame anchor - within half a unit of the hand, not at the body or the
// world origin. Taking the torch away removes the mesh AND the light.
TEST(NpcHeldItemsTest, ACarriedTorchIsDrawnAtTheHandAndItsLightRidesIt) {
    Rig r;
    Scene::NPCEntity* ada = r.spawn("Ada", glm::vec3(16.5f, 16.0f, 16.5f));
    ASSERT_NE(ada, nullptr) << "run from the repo root";
    r.tick();
    EXPECT_EQ(r.held->heldItem("Ada"), "") << "empty hands by default";
    EXPECT_TRUE(r.lights.empty());

    ada->setCarriedItem("torch");
    r.tick();
    ASSERT_EQ(r.held->heldItem("Ada"), "torch");
    ASSERT_EQ(r.lights.size(), 1u) << "the torch's flame must light: 0 lights means its effects were never registered";
    glm::vec3 heldMin(0.0f), heldMax(0.0f);
    ASSERT_TRUE(r.held->heldWorldAabb("Ada", heldMin, heldMax));
    EXPECT_TRUE(glm::all(glm::lessThan(heldMin, heldMax)));
    EXPECT_FALSE(r.held->heldWorldAabb("missing", heldMin, heldMax));
    const glm::vec3 light = r.lights.begin()->second;
    const glm::mat4 mesh = r.kin.getTransform(r.held->heldMeshId("Ada"));
    const glm::vec3 handGrip(mesh[3]);
    glm::vec3 queriedPoint(0.0f);
    ASSERT_TRUE(r.held->heldWorldPoint("Ada", glm::vec3(0.0f), queriedPoint));
    EXPECT_LT(glm::length(queriedPoint - handGrip), 1e-4f);
    EXPECT_FALSE(r.held->heldWorldPoint("missing", glm::vec3(0.0f), queriedPoint));
    EXPECT_LT(glm::length(light - handGrip), 0.5f) << "the light must sit on the torch, not at the body";
    const glm::vec3 body = ada->getPosition();
    EXPECT_GT(light.y, body.y + 0.3f) << "a hand-held flame is above the feet";
    EXPECT_LT(glm::length(glm::vec2(light.x - body.x, light.z - body.z)), 1.2f) << "and beside the body";
    // The flame is at the torch's HEAD: it must stand above the hand, or the torch is carried
    // upside down (a burning head below the fist).
    const glm::vec3 shaftUp = glm::normalize(glm::vec3(mesh * glm::vec4(0, 1, 0, 0)));
    std::printf("[held] grip=(%.3f,%.3f,%.3f) light=(%.3f,%.3f,%.3f) body=(%.3f,%.3f,%.3f) shaftUp=(%.2f,%.2f,%.2f)\n",
                handGrip.x, handGrip.y, handGrip.z, light.x, light.y, light.z, body.x, body.y, body.z,
                shaftUp.x, shaftUp.y, shaftUp.z);
    const glm::vec3 handle(mesh * glm::vec4(0.0185f, 0.1049f, 0.0185f, 1.0f));
    std::printf("[held] handle=(%.4f,%.4f,%.4f)\n", handle.x, handle.y, handle.z);
    EXPECT_GT(light.y, handGrip.y + 0.15f) << "the flame hangs below the hand: the torch is upside down";
    EXPECT_GT(shaftUp.y, 0.7f) << "an idle torch-bearer holds the shaft roughly upright";

    ada->setCarriedItem("");
    r.tick();
    EXPECT_EQ(r.held->heldItem("Ada"), "");
    EXPECT_TRUE(r.lights.empty()) << "putting the torch away must remove its light";
}

// H2 (docs/HandAttachments.md): an off-hand item is drawn on the OTHER hand, refused (with the
// reason) while the main item needs both hands, drawn again when it does not, and leaves with
// the NPC.
TEST(NpcHeldItemsTest, AnOffHandItemIsDrawnOnTheOtherHandUnlessTheMainItemNeedsBoth) {
    Rig r;
    Scene::NPCEntity* cass = r.spawn("Cass", glm::vec3(16.5f, 16.0f, 16.5f));
    ASSERT_NE(cass, nullptr) << "run from the repo root";
    const ItemDefinition* sword = ItemRegistry::instance().getItem("short_sword");
    const ItemDefinition* dagger = ItemRegistry::instance().getItem("dagger");
    const ItemDefinition* maul = ItemRegistry::instance().getItem("maul");
    ASSERT_TRUE(sword && dagger && maul);
    ASSERT_TRUE(cass->getEquipment().equip(*sword));
    ASSERT_TRUE(cass->getEquipment().equipOffHand(*dagger));
    r.tick();
    ASSERT_EQ(r.held->heldItem("Cass"), "short_sword");
    ASSERT_EQ(r.held->heldOffItem("Cass"), "dagger") << "refused: " << r.held->offHandRefusal("Cass");
    EXPECT_EQ(r.held->offHandRefusal("Cass"), "");
    const std::string offBone = r.held->offHandBone("Cass");
    EXPECT_FALSE(offBone.empty());
    EXPECT_NE(offBone, sword->held.gripBone) << "the off item is on the other hand";

    // The off item sits at the off hand: its grip origin is the off bone + its grip offset.
    auto* body = cass->getAnimatedCharacter();
    glm::vec3 offPos, mainPos;
    glm::quat offRot, mainRot;
    ASSERT_TRUE(body->getBoneWorldTransform(offBone, offPos, offRot));
    ASSERT_TRUE(body->getBoneWorldTransform(sword->held.gripBone, mainPos, mainRot));
    const glm::vec3 offGrip(r.kin.getTransform(r.held->heldOffMeshId("Cass"))[3]);
    const glm::vec3 mainGrip(r.kin.getTransform(r.held->heldMeshId("Cass"))[3]);
    const glm::vec3 wantOff = offPos + offRot * dagger->held.offOffset();
    std::printf("[offhand] offBone=%s offGrip=(%.3f,%.3f,%.3f) want=(%.3f,%.3f,%.3f) mainGrip=(%.3f,%.3f,%.3f)\n",
                offBone.c_str(), offGrip.x, offGrip.y, offGrip.z, wantOff.x, wantOff.y, wantOff.z,
                mainGrip.x, mainGrip.y, mainGrip.z);
    EXPECT_LT(glm::length(offGrip - wantOff), 0.03f) << "the off item follows the off hand";
    EXPECT_GT(glm::length(offGrip - mainGrip), 0.2f) << "the two items are in different hands";
    EXPECT_FALSE(body->offHandPinActive()) << "a one-hand main item pins nothing";

    // A two-handed main item: the off item is put away, with the reason.
    ASSERT_TRUE(cass->getEquipment().equip(*maul));
    r.tick();
    ASSERT_EQ(r.held->heldItem("Cass"), "maul");
    EXPECT_EQ(r.held->heldOffItem("Cass"), "");
    EXPECT_EQ(r.held->heldOffMeshId("Cass"), "");
    EXPECT_NE(r.held->offHandRefusal("Cass").find("uses both hands"), std::string::npos)
        << r.held->offHandRefusal("Cass");

    // Back to one hand: drawn again.
    ASSERT_TRUE(cass->getEquipment().equip(*sword));
    r.tick();
    EXPECT_EQ(r.held->heldOffItem("Cass"), "dagger");
    EXPECT_EQ(r.held->offHandRefusal("Cass"), "");

    const size_t meshes = r.kin.count();
    r.npcs.removeNPC("Cass");
    r.tick();
    EXPECT_EQ(r.held->heldOffItem("Cass"), "");
    EXPECT_EQ(r.kin.count(), meshes - 2) << "both hands' meshes leave with the NPC";
}

// An unknown item draws nothing, and a despawned
// NPC takes its item and its light with it.
TEST(NpcHeldItemsTest, UnknownItemsDrawNothingAndADespawnTakesTheLight) {
    Rig r;
    Scene::NPCEntity* bram = r.spawn("Bram", glm::vec3(10.5f, 16.0f, 10.5f));
    ASSERT_NE(bram, nullptr);
    bram->setCarriedItem("no_such_item");
    r.tick();
    EXPECT_EQ(r.held->heldItem("Bram"), "");
    bram->setCarriedItem("torch");
    r.tick();
    ASSERT_EQ(r.held->heldItem("Bram"), "torch");
    ASSERT_EQ(r.lights.size(), 1u);
    r.npcs.removeNPC("Bram");
    r.tick();
    EXPECT_EQ(r.held->count(), 0u);
    EXPECT_TRUE(r.lights.empty()) << "a despawned NPC's torch light must go with it";
}
