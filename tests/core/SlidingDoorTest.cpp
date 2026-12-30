#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "core/DoorManager.h"
#include "core/HostActions.h"
#include "core/GameDefinitionLoader.h"
#include "core/KinematicVoxelManager.h"
#include "core/ObjectTemplateManager.h"
#include "core/PlacedObjectManager.h"
#include "core/GameShell.h"
#include "core/ChunkManager.h"
#include "graphics/Camera.h"
#include "graphics/CameraRig.h"
#include "CubeWorldReads.h"

using namespace Phyxel;
using namespace Phyxel::Core;

// ============================================================================
// Sliding / multi-leaf doors (feedback 2026-12-16): a door of one or more leaves, each translating in the door's
// local frame -- a paired door is two leaves moving apart. Leaves are 1/8 m templates (the world's grid), split at
// 1 m so each piece textures like the world. Contract pinned here:
//   * both leaves reach closed + openTranslation together, in travel / speed seconds, and come back exactly;
//   * a leaf blocks characters only while the door is settled CLOSED; navigation stays blocked until fully open;
//   * locks gate opening exactly as for swing doors; persistence restores a half-open door where it was;
//   * bad specs are refused with a reason (no leaves, unknown template, no travel, speed <= 0).
// RED before the feature: registerSlidingDoor did not exist (this file did not compile).
// ============================================================================

namespace {

// A 1 m wide x 2 m tall x 1/8 m thick leaf on the 1/8 m grid.
std::string writeLeafTemplate() {
    const auto dir = std::filesystem::temp_directory_path() / "phyxel_sliding_door_test";
    std::filesystem::create_directories(dir);
    const auto path = dir / "slide_leaf.voxel";
    std::ofstream(path) << "# grid: 8\n# test leaf 1 x 2 x 0.125 m\nB 0 0 0 8 16 1 Metal\n";
    return path.string();
}

struct SlideRig {
    ObjectTemplateManager templates{nullptr};
    PlacedObjectManager placed{nullptr, &templates, nullptr};
    KinematicVoxelManager kinematic;
    DoorManager doors;
    std::string id;
    std::string leaf = writeLeafTemplate();

    // Two leaves meeting at x = 10 (door origin), each sliding 1 m outward along local X.
    explicit SlideRig(int rotation = 0) {
        doors.setKinematicVoxelManager(&kinematic);
        doors.setPlacedObjectManager(&placed);
        doors.setObjectTemplateManager(&templates);
        id = placed.registerFixture("sliding_door_test", glm::vec3(9, 0, 10), rotation,
                                    glm::ivec3(9, 0, 10), glm::ivec3(11, 2, 11));
        EXPECT_FALSE(id.empty());
        std::string err;
        EXPECT_TRUE(doors.registerSlidingDoor(
            id, glm::vec3(10, 0, 10), rotation,
            {{leaf, glm::vec3(-1, 0, 0), glm::vec3(-1, 0, 0)},
             {leaf, glm::vec3(0, 0, 0), glm::vec3(1, 0, 0)}},
            2.0f, &err))
            << err;
    }
    const DoorState& door() const { return doors.getDoors().at(id); }
    glm::vec3 leafMin(size_t i) const {
        glm::vec3 lo, hi;
        EXPECT_TRUE(kinematic.worldAabb(door().leaves.at(i).kineticObjId, lo, hi));
        return lo;
    }
    void run(float seconds) {
        for (int i = 0; i < int(seconds * 60.0f + 0.5f); ++i) doors.update(1.0f / 60.0f);
    }
};

}  // namespace

TEST(SlidingDoorTest, LeavesBuildFromTheEighthMetreTemplate) {
    SlideRig rig;
    ASSERT_EQ(rig.door().motion, DoorMotion::Slide);
    ASSERT_EQ(rig.door().leaves.size(), 2u);
    glm::vec3 lo, hi;
    ASSERT_TRUE(rig.kinematic.worldAabb(rig.door().leaves[1].kineticObjId, lo, hi));
    EXPECT_NEAR(hi.x - lo.x, 1.0f, 1e-3f);
    EXPECT_NEAR(hi.y - lo.y, 2.0f, 1e-3f);
    EXPECT_NEAR(hi.z - lo.z, 0.125f, 1e-3f);
    EXPECT_NEAR(lo.x, 10.0f, 1e-3f) << "the right leaf's closed edge sits at the door origin";
    EXPECT_NEAR(rig.leafMin(0).x, 9.0f, 1e-3f) << "the left leaf closes against it";
}

TEST(SlidingDoorTest, PairedLeavesSlideApartTogetherAndCloseExactly) {
    SlideRig rig;
    rig.doors.open(rig.id);
    rig.run(0.25f);   // half the 1 m travel at 2 m/s
    EXPECT_NEAR(rig.door().progress, 0.5f, 0.02f);
    EXPECT_NEAR(rig.leafMin(0).x, 8.5f, 0.02f);
    EXPECT_NEAR(rig.leafMin(1).x, 10.5f, 0.02f);
    EXPECT_FALSE(rig.door().settled);

    rig.run(0.3f);
    EXPECT_TRUE(rig.door().settled);
    EXPECT_TRUE(rig.doors.isOpen(rig.id));
    EXPECT_NEAR(rig.leafMin(0).x, 8.0f, 1e-3f);
    EXPECT_NEAR(rig.leafMin(1).x, 11.0f, 1e-3f);

    rig.doors.close(rig.id);
    rig.run(0.6f);
    EXPECT_FALSE(rig.doors.isOpen(rig.id));
    EXPECT_NEAR(rig.leafMin(0).x, 9.0f, 1e-3f);
    EXPECT_NEAR(rig.leafMin(1).x, 10.0f, 1e-3f);
}

TEST(SlidingDoorTest, BaseRotationTurnsTheTravel) {
    SlideRig rig(90);   // local +X becomes world -Z
    rig.doors.open(rig.id);
    rig.run(1.0f);
    glm::vec3 lo, hi;
    ASSERT_TRUE(rig.kinematic.worldAabb(rig.door().leaves[1].kineticObjId, lo, hi));
    EXPECT_NEAR(hi.z, 10.0f - 1.0f, 1e-3f) << "the right leaf slid 1 m along world -Z";
    EXPECT_NEAR(lo.x, 10.0f, 1e-3f) << "its thickness (local +Z) now runs along world +X";
    EXPECT_NEAR(hi.x, 10.125f, 1e-3f);
}

TEST(SlidingDoorTest, CollisionAndNavigationFollowTheLeaves) {
    SlideRig rig;
    for (const auto& l : rig.door().leaves)
        EXPECT_TRUE(rig.kinematic.getObjects().at(l.kineticObjId).blocksCharacters);
    EXPECT_EQ(rig.doors.navObstacleBoxes().size(), 2u) << "both closed leaves block the doorway";

    rig.doors.open(rig.id);
    rig.run(0.1f);
    for (const auto& l : rig.door().leaves)
        EXPECT_FALSE(rig.kinematic.getObjects().at(l.kineticObjId).blocksCharacters)
            << "a moving leaf must not pin a character";
    EXPECT_EQ(rig.doors.navObstacleBoxes().size(), 2u) << "planning stays blocked while the leaves move";

    rig.run(1.0f);
    EXPECT_TRUE(rig.doors.navObstacleBoxes().empty()) << "fully open: the doorway is clear";

    rig.doors.close(rig.id);
    rig.run(1.0f);
    for (const auto& l : rig.door().leaves)
        EXPECT_TRUE(rig.kinematic.getObjects().at(l.kineticObjId).blocksCharacters);
}

TEST(SlidingDoorTest, LocksAndInteractionMatchSwingDoors) {
    SlideRig rig;
    rig.doors.setLocked(rig.id, true, "bridge_key");
    rig.doors.open(rig.id);
    EXPECT_TRUE(rig.door().settled) << "a locked door does not open from script";
    EXPECT_EQ(rig.doors.interact(rig.id, [](const std::string&) { return false; }), DoorInteractionResult::Locked);
    EXPECT_EQ(rig.doors.interact(rig.id, [](const std::string& k) { return k == "bridge_key"; }),
              DoorInteractionResult::UnlockedAndOpening);
    rig.run(1.0f);
    EXPECT_TRUE(rig.doors.isOpen(rig.id));
    EXPECT_EQ(rig.doors.interact(rig.id), DoorInteractionResult::Closing);
    rig.doors.toggle(rig.id);
    EXPECT_EQ(rig.door().targetProgress, 1.0f) << "toggle mid-close heads back open";
}

TEST(SlidingDoorTest, PersistenceRestoresAHalfOpenDoor) {
    SlideRig rig;
    rig.doors.open(rig.id);
    rig.run(0.25f);
    rig.doors.persistStates();
    const float saved = rig.door().progress;

    DoorManager reloaded;
    reloaded.setKinematicVoxelManager(&rig.kinematic);
    reloaded.setPlacedObjectManager(&rig.placed);
    reloaded.setObjectTemplateManager(&rig.templates);
    rig.doors.unregisterDoor(rig.id);
    reloaded.restoreStates();
    ASSERT_EQ(reloaded.getDoors().count(rig.id), 1u);
    const DoorState& d = reloaded.getDoors().at(rig.id);
    EXPECT_EQ(d.motion, DoorMotion::Slide);
    ASSERT_EQ(d.leaves.size(), 2u);
    EXPECT_NEAR(d.progress, saved, 1e-4f);
    glm::vec3 lo, hi;
    ASSERT_TRUE(rig.kinematic.worldAabb(d.leaves[1].kineticObjId, lo, hi));
    EXPECT_NEAR(lo.x, 10.0f + saved, 1e-3f) << "the leaf is drawn where it was saved";
}

TEST(SlidingDoorTest, BadSpecsAreRefusedWithAReason) {
    SlideRig rig;
    std::string err;
    const auto id2 = rig.placed.registerFixture("sliding_door_bad", glm::vec3(0), 0, glm::ivec3(0), glm::ivec3(1));
    EXPECT_FALSE(rig.doors.registerSlidingDoor(id2, glm::vec3(0), 0, {}, 1.0f, &err));
    EXPECT_FALSE(err.empty());
    err.clear();
    EXPECT_FALSE(rig.doors.registerSlidingDoor(id2, glm::vec3(0), 0,
                                               {{"no_such_leaf_xyz", glm::vec3(0), glm::vec3(1, 0, 0)}}, 1.0f, &err));
    EXPECT_NE(err.find("no_such_leaf_xyz"), std::string::npos);
    err.clear();
    EXPECT_FALSE(rig.doors.registerSlidingDoor(id2, glm::vec3(0), 0,
                                               {{rig.leaf, glm::vec3(0), glm::vec3(0)}}, 1.0f, &err));
    EXPECT_FALSE(err.empty()) << "a door whose leaves never move";
    err.clear();
    EXPECT_FALSE(rig.doors.registerSlidingDoor(id2, glm::vec3(0), 0,
                                               {{rig.leaf, glm::vec3(0), glm::vec3(1, 0, 0)}}, 0.0f, &err));
    EXPECT_FALSE(err.empty());
    EXPECT_EQ(rig.doors.getDoors().count(id2), 0u);
}


// Found live 2026-12-16: reloading a definition stacked another copy of each of its doors in the same frame
// (4 "bay_door" fixtures after 3 reloads). A reload replaces the definition's doors; a door made through the API
// (no source_id) is left alone.
TEST(SlidingDoorTest, ReloadingTheDefinitionReplacesItsDoors) {
    SlideRig rig;   // rig.id: an API-style door, no source_id
    GameSubsystems sub;
    sub.doorManager = &rig.doors;
    sub.placedObjectManager = &rig.placed;
    sub.templateManager = &rig.templates;
    const nlohmann::json def = {{"doors", nlohmann::json::array({{
        {"id", "bay_door"}, {"motion", "slide"}, {"origin", {{"x", 20}, {"y", 0}, {"z", 10}}},
        {"leaves", nlohmann::json::array({{{"template", rig.leaf}, {"offset", {{"x", 0}, {"y", 0}, {"z", 0}}},
                                            {"open", {{"x", 1}, {"y", 0}, {"z", 0}}}}})}}})}};
    GameDefinitionLoader::setSwitchedReady(true);
    for (int load = 1; load <= 3; ++load) {
        const auto r = GameDefinitionLoader::load(def, sub);
        EXPECT_EQ(r.doorsPlaced, 1) << "load " << load;
        EXPECT_EQ(rig.doors.getDoors().size(), 2u) << "load " << load << ": the API door + ONE definition door";
    }
    EXPECT_EQ(rig.doors.getDoors().count(rig.id), 1u);
    GameDefinitionLoader::setSwitchedReady(false);
}


// Feedback 2026-12-16: lock and unlock a door by its AUTHORED id from a trigger / API, with events triggers can chain
// on. A miss is reported, not a silent success; the key survives an unlock-relock unless one is given.
TEST(SlidingDoorTest, LockUnlockByAuthoredIdEmitsEventsAndReportsMisses) {
    SlideRig rig;
    rig.placed.setMetadata(rig.id, "source_id", "bay_door");
    std::vector<std::pair<std::string, nlohmann::json>> events;
    rig.doors.setEventSink([&](const std::string& e, const nlohmann::json& d) {
        if (e.rfind("door_lock", 0) == 0 || e == "door_unlocked") events.emplace_back(e, d);
    });

    std::string err;
    ASSERT_TRUE(Phyxel::Core::HostActions::setDoorLock(
        {{"type", "lock_door"}, {"door", "bay_door"}, {"key_item_id", "bridge_key"}}, &rig.doors, &err)) << err;
    EXPECT_TRUE(rig.doors.isLocked(rig.id));
    ASSERT_EQ(events.size(), 1u);
    EXPECT_EQ(events[0].first, "door_locked");
    EXPECT_EQ(events[0].second.value("door", ""), "bay_door");
    EXPECT_EQ(events[0].second.value("placed_object_id", ""), rig.id);

    rig.doors.open(rig.id);
    EXPECT_FALSE(rig.door().targetProgress > 0.0f) << "locked: a script open does nothing";

    ASSERT_TRUE(Phyxel::Core::HostActions::setDoorLock({{"type", "unlock_door"}, {"door", "bay_door"}}, &rig.doors,
                                                       &err)) << err;
    EXPECT_FALSE(rig.doors.isLocked(rig.id));
    ASSERT_EQ(events.size(), 2u);
    EXPECT_EQ(events[1].first, "door_unlocked");
    rig.doors.open("bay_door");   // the authored id opens it too (it used to be a silent no-op)
    rig.run(1.0f);
    EXPECT_TRUE(rig.doors.isOpen(rig.id)) << "unlocked: it opens";

    // Re-lock without a key keeps the door's key; locking an already-locked door emits nothing.
    ASSERT_TRUE(Phyxel::Core::HostActions::setDoorLock({{"type", "lock_door"}, {"door", rig.id}}, &rig.doors, &err));
    EXPECT_EQ(rig.door().keyItemId, "bridge_key");
    ASSERT_TRUE(Phyxel::Core::HostActions::setDoorLock({{"type", "lock_door"}, {"door", rig.id}}, &rig.doors, &err));
    EXPECT_EQ(events.size(), 3u) << "no event for a door that was already locked";

    EXPECT_FALSE(Phyxel::Core::HostActions::setDoorLock({{"type", "unlock_door"}, {"door", "nope"}}, &rig.doors, &err));
    EXPECT_NE(err.find("no door 'nope'"), std::string::npos) << err;
    EXPECT_FALSE(Phyxel::Core::HostActions::setDoorLock({{"type", "unlock_door"}}, &rig.doors, &err));
    EXPECT_FALSE(Phyxel::Core::HostActions::setDoorLock({{"type", "unlock_door"}, {"door", "bay_door"}}, nullptr, &err));
    EXPECT_FALSE(rig.doors.setLocked("nope", true)) << "the manager reports a miss too";
    EXPECT_EQ(events.size(), 3u);
}

// Feedback 2026-12-17: "open_door" was an unknown trigger action in the editor host, so an unlock-then-open chain
// unlocked the door and left it shut. The shared action opens/closes/toggles by the authored id, and a locked door
// or an unknown id is a reported failure (never a silent success).
TEST(SlidingDoorTest, MoveDoorActionOpensClosesTogglesAndRefusesLocked) {
    SlideRig rig;
    rig.placed.setMetadata(rig.id, "source_id", "end_door01");
    std::string err;

    rig.doors.setLocked(rig.id, true, "k");
    EXPECT_FALSE(HostActions::moveDoor({{"type", "open_door"}, {"door", "end_door01"}}, &rig.doors, &err));
    EXPECT_NE(err.find("locked"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::moveDoor({{"type", "toggle_door"}, {"door", "end_door01"}}, &rig.doors, &err));
    EXPECT_FALSE(rig.door().targetProgress > 0.0f);

    rig.doors.setLocked(rig.id, false);
    ASSERT_TRUE(HostActions::moveDoor({{"type", "open_door"}, {"door", "end_door01"}}, &rig.doors, &err)) << err;
    rig.run(1.0f);
    EXPECT_TRUE(rig.doors.isOpen(rig.id));
    ASSERT_TRUE(HostActions::moveDoor({{"type", "toggle_door"}, {"id", "end_door01"}}, &rig.doors, &err)) << err;
    rig.run(1.0f);
    EXPECT_FALSE(rig.doors.isOpen(rig.id)) << "toggle from open closes";
    ASSERT_TRUE(HostActions::moveDoor({{"type", "toggle_door"}, {"door_id", "end_door01"}}, &rig.doors, &err)) << err;
    rig.run(1.0f);
    EXPECT_TRUE(rig.doors.isOpen(rig.id)) << "toggle from closed opens";
    ASSERT_TRUE(HostActions::moveDoor({{"type", "close_door"}, {"door", rig.id}}, &rig.doors, &err)) << err;
    rig.run(1.0f);
    EXPECT_FALSE(rig.doors.isOpen(rig.id));
    rig.doors.setLocked(rig.id, true);
    EXPECT_TRUE(HostActions::moveDoor({{"type", "close_door"}, {"door", rig.id}}, &rig.doors, &err))
        << "closing a locked (already shut) door is fine";

    EXPECT_FALSE(HostActions::moveDoor({{"type", "open_door"}, {"door", "nope"}}, &rig.doors, &err));
    EXPECT_NE(err.find("no door 'nope'"), std::string::npos) << err;
    EXPECT_FALSE(HostActions::moveDoor({{"type", "open_door"}}, &rig.doors, &err));
    EXPECT_FALSE(HostActions::moveDoor({{"type", "open_door"}, {"door", "end_door01"}}, nullptr, &err));
}


// Feedback 2026-12-18 (EndarSpire2): a door the PLAYER opened (interact) fired no door_opened, so OnOpen triggers never
// ran. Every open and close - player, API or trigger - reports when it starts moving and when it arrives, with both ids.
TEST(SlidingDoorTest, OpenAndCloseEmitLifecycleEventsWithBothIds) {
    SlideRig rig;
    rig.placed.setMetadata(rig.id, "source_id", "bay_door");
    std::vector<std::pair<std::string, nlohmann::json>> events;
    rig.doors.setEventSink([&](const std::string& e, const nlohmann::json& d) { events.emplace_back(e, d); });
    auto names = [&] { std::string s; for (auto& e : events) s += e.first + " "; return s; };

    EXPECT_EQ(rig.doors.interact(rig.id), DoorInteractionResult::Opening);
    ASSERT_EQ(events.size(), 1u) << names();
    EXPECT_EQ(events[0].first, "door_opening");
    rig.run(0.05f);
    EXPECT_EQ(events.size(), 1u) << "nothing more while it moves: " << names();
    rig.run(2.0f);
    ASSERT_EQ(events.size(), 2u) << names();
    EXPECT_EQ(events[1].first, "door_opened");
    EXPECT_EQ(events[1].second.value("door", ""), "bay_door");
    EXPECT_EQ(events[1].second.value("placed_object_id", ""), rig.id);

    rig.doors.open("bay_door");   // already open: no event
    EXPECT_EQ(events.size(), 2u) << names();

    rig.doors.close("bay_door");
    rig.run(2.0f);
    ASSERT_EQ(events.size(), 4u) << names();
    EXPECT_EQ(events[2].first, "door_closing");
    EXPECT_EQ(events[3].first, "door_closed");

    // Reversed mid-swing: no arrival for the abandoned direction.
    rig.doors.open(rig.id);
    rig.run(0.1f);
    rig.doors.close(rig.id);
    rig.run(2.0f);
    EXPECT_EQ(names(), "door_opening door_opened door_closing door_closed door_opening door_closing door_closed ");

    // A locked door that refuses to open says nothing.
    rig.doors.setLocked(rig.id, true, nullptr, false);
    rig.doors.open(rig.id);
    EXPECT_EQ(events.size(), 7u) << names();
}

// Feedback 2026-12-20 (EndarSpire2): a closed door is a kinematic object, not world voxels, so the third-person boom
// passed through it and the door filled the view. GameShell::wireCameraCollision now counts door leaves as solid.
TEST(SlidingDoorTest, AClosedDoorStopsTheThirdPersonCameraBoom) {
    SlideRig rig;                                      // leaves x [9, 11), y [0, 2), z [10, 10.125)
    ChunkManager chunks;
    Testing::CubeWorldReads world;                     // no voxels at all: only the door is in the way
    world.addChunk(glm::ivec3(0, 0, 0));
    world.install(chunks);
    const glm::vec3 target{10.0f, 0.0f, 12.0f};

    auto boomEnd = [&](const DoorManager* doors) {
        Graphics::MmoRig cam;
        cam.distance = 8.0f;
        cam.eyeHeight = 1.0f;
        GameShell::wireCameraCollision(cam, &chunks, doors);
        Graphics::Camera c;
        cam.update(c, target, 90.0f, 0.0f, 1.0f / 60.0f);   // looking +z: the boom runs back through the door
        return c.getPosition();
    };
    EXPECT_NEAR(boomEnd(nullptr).z, 12.0f - 8.0f, 1e-3f) << "without doors the boom passes through (the old bug)";
    const glm::vec3 p = boomEnd(&rig.doors);
    EXPECT_GT(p.z, 10.125f) << "the camera stays on the player's side of the closed door";

    rig.doors.open(rig.id);
    rig.run(1.5f);                                     // the leaves slide 1 m apart: the doorway x [9, 11) is clear
    EXPECT_NEAR(boomEnd(&rig.doors).z, 12.0f - 8.0f, 1e-3f) << "an open door lets the boom through";
}

// A grid template whose "# grid:" line sits below a long metadata header (tools/meshy_import.py writes it on line 14)
// was not recognised: the check read only 8 lines, so LOTR_FOFTR's grid-32 props failed as "not found" (2026-12-30).
TEST(SlidingDoorTest, AGridDeclaredBelowALongHeaderStillLoads) {
    const auto path = std::filesystem::temp_directory_path() / "phyxel_sliding_door_test" / "long_header_g32.voxel";
    std::filesystem::create_directories(path.parent_path());
    {
        std::ofstream f(path);
        for (int i = 0; i < 13; ++i) f << "# metadata line " << i << "\n";
        f << "# grid: 32\nV 0 0 0 Stone\nV 1 0 0 Stone\n";
    }
    DoorManager doors;
    std::string err;
    const auto voxels = doors.leafVoxels(path.string(), &err);
    EXPECT_FALSE(voxels.empty()) << err;
    float width = 0.0f;
    for (const auto& v : voxels) width += v.scale.x;
    EXPECT_NEAR(width, 2.0f / 32.0f, 1e-4f) << "two 1/32 m cells";
}
