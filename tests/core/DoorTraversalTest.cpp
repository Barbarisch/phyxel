#include <gtest/gtest.h>

#include "core/DoorManager.h"
#include "core/KinematicVoxelManager.h"
#include "core/ObjectTemplateManager.h"
#include "core/PlacedObjectManager.h"

using namespace Phyxel;
using namespace Phyxel::Core;

namespace {
struct DoorRig {
    ObjectTemplateManager templates{nullptr};
    PlacedObjectManager placed{nullptr, &templates, nullptr};
    KinematicVoxelManager kinematic;
    DoorManager doors;
    std::string id;

    DoorRig() {
        EXPECT_TRUE(templates.loadTemplate(
            "resources/templates/architecture/door_ship_bulkhead.voxel",
            "test_bulkhead"));
        doors.setKinematicVoxelManager(&kinematic);
        doors.setPlacedObjectManager(&placed);
        doors.setObjectTemplateManager(&templates);
        id = placed.registerKinematicTemplate("test_bulkhead", glm::vec3(10, 0, 10), 0);
        EXPECT_FALSE(id.empty());
        EXPECT_TRUE(doors.registerDoor(id, "test_bulkhead", glm::vec3(10, 0, 10),
                                       0, 90.0f, 120.0f, 2));
    }
};
} // namespace

TEST(DoorTraversalTest, NearbyUnlockedDoorOpensForOppositeSideRoute) {
    DoorRig rig;
    rig.doors.setNpcAutoOpen(rig.id, true);
    EXPECT_TRUE(rig.doors.requestTraversal(glm::vec3(11.5f, 1, 8.5f),
                                            glm::vec3(11.5f, 1, 11.5f)));
    const auto& opening = rig.doors.getDoors().at(rig.id);
    EXPECT_FALSE(opening.settled);
    EXPECT_FLOAT_EQ(opening.targetAngle, 90.0f);

    rig.doors.update(1.0f);
    EXPECT_TRUE(rig.doors.isOpen(rig.id));
    EXPECT_FALSE(rig.doors.requestTraversal(glm::vec3(11.5f, 1, 8.5f),
                                             glm::vec3(11.5f, 1, 11.5f)))
        << "an already-open leaf does not start another transition";
}

TEST(DoorTraversalTest, DoesNotOpenRemoteSameSideOrLockedDoor) {
    DoorRig rig;
    rig.doors.setNpcAutoOpen(rig.id, true);
    EXPECT_FALSE(rig.doors.requestTraversal(glm::vec3(11.5f, 1, 8.5f),
                                             glm::vec3(12.5f, 1, 8.0f)))
        << "both endpoints are on the same side";
    EXPECT_FALSE(rig.doors.requestTraversal(glm::vec3(11.5f, 1, 0.0f),
                                             glm::vec3(11.5f, 1, 12.0f)))
        << "a follower cannot remotely open a far-away door";

    rig.doors.setLocked(rig.id, true, "bridge_key");
    EXPECT_FALSE(rig.doors.requestTraversal(glm::vec3(11.5f, 1, 8.5f),
                                             glm::vec3(11.5f, 1, 11.5f)))
        << "NPC traversal never bypasses a lock";
    EXPECT_TRUE(rig.doors.isLocked(rig.id));
    EXPECT_TRUE(rig.doors.getDoors().at(rig.id).settled);
}

TEST(DoorTraversalTest, OrdinaryPlayerDoorDoesNotAutoOpenForFollower) {
    DoorRig rig;
    EXPECT_FALSE(rig.doors.requestTraversal(glm::vec3(11.5f, 1, 8.5f),
                                             glm::vec3(11.5f, 1, 11.5f)));
    const auto& door = rig.doors.getDoors().at(rig.id);
    EXPECT_TRUE(door.settled);
    EXPECT_FLOAT_EQ(door.targetAngle, 0.0f);
}

TEST(DoorTraversalTest, MovingLeafCannotPinCharacter) {
    DoorRig rig;
    const auto kineticId = rig.doors.getDoors().at(rig.id).kineticObjId;
    ASSERT_TRUE(rig.kinematic.getObjects().at(kineticId).blocksCharacters);

    rig.doors.open(rig.id);
    EXPECT_FALSE(rig.kinematic.getObjects().at(kineticId).blocksCharacters);
    rig.doors.update(1.0f);
    EXPECT_FALSE(rig.kinematic.getObjects().at(kineticId).blocksCharacters);

    rig.doors.close(rig.id);
    EXPECT_FALSE(rig.kinematic.getObjects().at(kineticId).blocksCharacters);
    rig.doors.update(1.0f);
    EXPECT_TRUE(rig.kinematic.getObjects().at(kineticId).blocksCharacters);
}

TEST(DoorTraversalTest, PlayerInteractionRequiresAndUsesAuthoredKey) {
    DoorRig rig;
    rig.doors.setLocked(rig.id, true, "bridge_key");

    EXPECT_EQ(rig.doors.interact(rig.id, [](const std::string&) { return false; }),
              DoorInteractionResult::Locked);
    EXPECT_TRUE(rig.doors.isLocked(rig.id));
    EXPECT_TRUE(rig.doors.getDoors().at(rig.id).settled);

    std::string requested;
    EXPECT_EQ(rig.doors.interact(rig.id, [&](const std::string& key) {
                  requested = key;
                  return key == "bridge_key";
              }),
              DoorInteractionResult::UnlockedAndOpening);
    EXPECT_EQ(requested, "bridge_key");
    EXPECT_FALSE(rig.doors.isLocked(rig.id));
    EXPECT_FLOAT_EQ(rig.doors.getDoors().at(rig.id).targetAngle, 90.0f);
}

TEST(DoorTraversalTest, PlayerInteractionClosesAnOpenLockedLeaf) {
    DoorRig rig;
    rig.doors.open(rig.id);
    rig.doors.update(1.0f);
    rig.doors.setLocked(rig.id, true, "bridge_key");

    EXPECT_EQ(rig.doors.interact(rig.id), DoorInteractionResult::Closing);
    EXPECT_FLOAT_EQ(rig.doors.getDoors().at(rig.id).targetAngle, 0.0f);
    EXPECT_TRUE(rig.doors.isLocked(rig.id));
}

TEST(DoorTraversalTest, AuthoredSourceIdResolvesToRuntimePlacedObject) {
    DoorRig rig;
    rig.placed.setMetadata(rig.id, "source_id", "opening_bridge_door");
    EXPECT_EQ(rig.doors.resolveDoorId(rig.id), rig.id);
    EXPECT_EQ(rig.doors.resolveDoorId("opening_bridge_door"), rig.id);
    EXPECT_TRUE(rig.doors.resolveDoorId("missing_door").empty());
}
