#include <gtest/gtest.h>

#include "core/EntityRegistry.h"
#include "core/InteractionManager.h"
#include "core/ObjectTemplateManager.h"
#include "core/PlacedObjectManager.h"
#include "core/interactions/DoorInteractionHandler.h"
#include "core/interactions/NPCInteractionHandler.h"
#include "scene/NPCEntity.h"

using namespace Phyxel;
using namespace Phyxel::Core;

namespace {

struct TargetingRig {
    ObjectTemplateManager templates{nullptr};
    PlacedObjectManager placed{nullptr, &templates, nullptr};
    EntityRegistry entities;
    InteractionHandlerRegistry handlers;
    InteractionManager interactions;
    Scene::NPCEntity companion{nullptr, glm::vec3(11.0f, 1.35f, 9.5f),
                               "Companion", "__interaction_targeting__.anim"};
    std::string doorId;
    int doorInteractions = 0;
    int npcInteractions = 0;

    TargetingRig() {
        EXPECT_TRUE(templates.loadTemplate(
            "resources/templates/architecture/door_ship_bulkhead.voxel",
            "targeting_bulkhead"));
        const auto* doorTemplate = templates.getTemplate("targeting_bulkhead");
        EXPECT_NE(doorTemplate, nullptr);
        if (doorTemplate)
            placed.registerTemplateDefs("targeting_bulkhead", doorTemplate->interactionPoints);
        doorId = placed.registerKinematicTemplate(
            "targeting_bulkhead", glm::vec3(10.0f, 0.0f, 10.0f), 0);
        EXPECT_FALSE(doorId.empty());

        entities.registerEntity(&companion, "npc_companion", "npc");
        handlers.registerHandler(
            "npc", std::make_unique<NPCInteractionHandler>(&entities));
        handlers.registerHandler(
            "door_handle", std::make_unique<DoorInteractionHandler>(nullptr));

        interactions.setEntityRegistry(&entities);
        interactions.setPlacedObjectManager(&placed);
        interactions.setHandlerRegistry(&handlers);
        interactions.setInteractCallback(
            [this](Scene::NPCEntity*) { ++npcInteractions; });
        interactions.setDoorCallback(
            [this](const std::string&, const std::string&) { ++doorInteractions; });
    }
};

} // namespace

// KES-F15 red contract: the thing named by the prompt and executed by Interact
// is selected spatially. A nearby companion beside the player must not steal a
// door directly under the reticle merely because NPC handlers have priority 50
// and door handlers have priority 20.
TEST(InteractionTargetingTest, FacedDoorBeatsCloserLateralCompanionAndExecutesThatDoor) {
    TargetingRig rig;
    rig.interactions.update(1.0f / 60.0f,
                            glm::vec3(11.0f, 1.35f, 10.0f),
                            glm::vec3(1.0f, 0.0f, 0.0f));

    EXPECT_EQ(rig.interactions.getSelectedTargetType(), "door_handle");
    EXPECT_EQ(rig.interactions.getSelectedTargetId(), rig.doorId);
    EXPECT_EQ(rig.interactions.getActivePromptText(), "Open / Close");

    rig.interactions.tryInteract(nullptr);
    EXPECT_EQ(rig.doorInteractions, 1);
    EXPECT_EQ(rig.npcInteractions, 0);
}

TEST(InteractionTargetingTest, OccludedCandidateIsRejected) {
    TargetingRig rig;
    rig.interactions.setOcclusionTest([](const glm::vec3&, const glm::vec3& target) {
        return target.x > 12.0f; // the door latch is behind a wall; companion is not
    });
    rig.interactions.update(1.0f / 60.0f,
                            glm::vec3(11.0f, 1.35f, 10.0f),
                            glm::vec3(1.0f, 0.0f, 0.0f));

    EXPECT_EQ(rig.interactions.getSelectedTargetType(), "npc");
    EXPECT_EQ(rig.interactions.getSelectedTargetId(), "npc_companion");
}

TEST(InteractionTargetingTest, ExplicitCycleLocksTargetUntilClearedOrInvalid) {
    TargetingRig rig;
    const glm::vec3 player(11.0f, 1.35f, 10.0f);
    rig.interactions.update(1.0f / 60.0f, player, glm::vec3(1.0f, 0.0f, 0.0f));
    ASSERT_EQ(rig.interactions.getSelectedTargetType(), "door_handle");

    ASSERT_TRUE(rig.interactions.cycleTarget(1));
    EXPECT_TRUE(rig.interactions.isTargetLocked());
    EXPECT_EQ(rig.interactions.getSelectedTargetType(), "npc");
    EXPECT_EQ(rig.interactions.getSelectedTargetId(), "npc_companion");

    // Even though the door remains the automatic winner, the explicit choice
    // is stable while it stays valid.
    rig.interactions.update(1.0f / 60.0f, player, glm::vec3(1.0f, 0.0f, 0.0f));
    EXPECT_EQ(rig.interactions.getSelectedTargetId(), "npc_companion");

    rig.interactions.clearTargetLock();
    rig.interactions.update(1.0f / 60.0f, player, glm::vec3(1.0f, 0.0f, 0.0f));
    EXPECT_EQ(rig.interactions.getSelectedTargetType(), "door_handle");
}

// Feedback 2026-12-16 (EndarSpire2): a hostile encounter actor with no dialogue still showed "[E] Talk to Republic
// Soldier One". An NPC authored "interactable": false never becomes a candidate (no prompt, E does nothing for it),
// while an interactable one beside it still does.
TEST(InteractionTargetingTest, NonInteractableNpcIsNeverATarget) {
    TargetingRig rig;
    rig.interactions.setOcclusionTest([](const glm::vec3&, const glm::vec3& target) {
        return target.x > 12.0f;  // hide the door so only the companion could be chosen
    });
    rig.companion.setInteractable(false);
    rig.interactions.update(1.0f / 60.0f, glm::vec3(11.0f, 1.35f, 10.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    EXPECT_TRUE(rig.interactions.getSelectedTargetId().empty()) << rig.interactions.getSelectedTargetId();
    EXPECT_FALSE(rig.interactions.shouldShowPrompt());
    rig.interactions.tryInteract(nullptr);
    EXPECT_EQ(rig.npcInteractions, 0);

    rig.companion.setInteractable(true);
    rig.interactions.update(1.0f / 60.0f, glm::vec3(11.0f, 1.35f, 10.0f), glm::vec3(1.0f, 0.0f, 0.0f));
    EXPECT_EQ(rig.interactions.getSelectedTargetId(), "npc_companion");
}

// A removed NPC must not stay the prompt target: a reload destroyed the NPC under the prompt and the
// editor's next prompt label read the freed NPC and crashed (2026-12-21). NPCManager::setOnNpcRemoved
// routes every removal to forgetNPC.
TEST(InteractionTargetingTest, ForgetNpcDropsTheDestroyedPromptTarget) {
    TargetingRig rig;
    rig.interactions.update(1.0f / 60.0f, glm::vec3(11.0f, 1.35f, 10.6f), glm::vec3(0.0f, 0.0f, -1.0f));
    ASSERT_EQ(rig.interactions.getNearestInteractableNPC(), &rig.companion) << "rig must select the NPC first";
    rig.interactions.forgetNPC(nullptr);
    EXPECT_EQ(rig.interactions.getNearestInteractableNPC(), &rig.companion) << "null is a no-op";
    rig.interactions.forgetNPC(&rig.companion);
    EXPECT_EQ(rig.interactions.getNearestInteractableNPC(), nullptr);
    rig.interactions.tryInteract(nullptr);
    EXPECT_EQ(rig.npcInteractions, 0) << "interact must not reach the forgotten NPC";
}
