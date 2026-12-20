#include <gtest/gtest.h>

#include <memory>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <filesystem>

#include "core/ChunkManager.h"
#include "physics/PhysicsWorld.h"
#include "physics/VoxelDynamicsWorld.h"
#include "physics/VoxelOccupancyGrid.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "../core/CubeWorldReads.h"

using Phyxel::ChunkManager;
using Phyxel::Scene::AnimatedVoxelCharacter;

// ============================================================================
// DOORWAY FUNNEL (Ravenmere run 31, 2026-09-09). A generated door is a 0.78 m clear
// reveal (7 micro: jambs at offsets 0 and 8 of the door cube); the controller is 0.52 m
// wide. With the axis-separated resolve, a walk-in a few centimetres off the reveal's
// centre clipped a jamb and the whole move was reverted: the player stood pinned in
// front of an open door, aligned to 12 cm (`steer_stuck (-24.62, 11.33)` at the
// tavern's street door). The controller now shifts up to a quarter body width sideways
// to free a blocked move - the slide a real body makes off a door frame.
// RED on the old code: the off-centre walk stalls before the wall line.
// ============================================================================

namespace {

struct DoorWorld {
    std::unique_ptr<Phyxel::Physics::PhysicsWorld> physics;
    ChunkManager cm;
    std::vector<std::unique_ptr<Phyxel::Physics::VoxelOccupancyGrid>> grids;

    // Floor cubes at y=15 (stand at y=16) across chunk (0,0,0); a wall band 6 micro thick
    // along x at cube z=20 (micro z offsets 0..5), 2 cubes tall (3 with `realizerLintel`),
    // with an optional 7-micro reveal in cube x=16 (offsets 1..7) - the realizer's framed door.
    explicit DoorWorld(bool withDoor, bool raisedFloorInside = false, bool realizerLintel = false) {
        physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
        physics->initialize();
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);

        auto g = std::make_unique<Phyxel::Physics::VoxelOccupancyGrid>();
        g->setChunkOrigin(glm::ivec3(0, 0, 0));
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z) g->setCube(glm::ivec3(x, 15, z), true);
        // The grid is hierarchical: queryAABB visits a cube only if its cube bit is set,
        // then its subcube bits only if it is marked subdivided, then a subcube's micro
        // bits only if that subcube is marked subdivided.
        const int wallTop = realizerLintel ? 18 : 17;   // 3 cubes when a lintel must sit above a 2-cube door
        for (int x = 8; x < 24; ++x)
            for (int y = 16; y <= wallTop; ++y) {
                const glm::ivec3 cube(x, y, 20);
                g->setCube(cube, true);            // the cube bit gates every finer level in queryAABB
                g->markSubdivided(cube, true);
                for (int sx = 0; sx < 3; ++sx)
                    for (int sy = 0; sy < 3; ++sy)
                        for (int sz = 0; sz < 2; ++sz) {
                            g->setSubcube(cube, glm::ivec3(sx, sy, sz), true);   // filled bit gates the micro mask
                            g->markSubcubeSubdivided(cube, glm::ivec3(sx, sy, sz), true);
                        }
                for (int mx = 0; mx < 9; ++mx)
                    for (int my = 0; my < 9; ++my)
                        for (int mz = 0; mz < 6; ++mz) {
                            bool inReveal = withDoor && x == 16 && mx >= 1 && mx <= 7;
                            // The realizer's door (2026-09-09): a 2-cube opening, 18 micro
                            // (2.0 m) clear above the slab top, the 2-micro lintel painted in
                            // the wall ABOVE it (canon: door_interior clear_h 2.03 m). It used to
                            // sit inside the opening (1.78 m clear) - too low for the humanoid.
                            if (inReveal && realizerLintel) {
                                const int my_abs = y * 9 + my;
                                const int floorTop = raisedFloorInside ? 16 * 9 + 3 : 16 * 9;
                                if (my_abs >= floorTop + 18) inReveal = false;   // lintel + wall above
                            }
                            if (inReveal) continue;
                            g->setMicrocube(cube, glm::ivec3(mx / 3, my / 3, mz / 3),
                                            glm::ivec3(mx % 3, my % 3, mz % 3), true);
                        }
            }
        // A 1/3 floor slab from the door cell inward (the realizer's ground-floor slab sits
        // flush with the outer wall face): the walk-in must STEP UP 3 micro as it enters.
        if (raisedFloorInside)
            for (int x = 8; x < 24; ++x)
                for (int z = 20; z < 28; ++z) {
                    const glm::ivec3 cube(x, 16, z);
                    g->setCube(cube, true);
                    g->markSubdivided(cube, true);
                    for (int sx = 0; sx < 3; ++sx)
                        for (int sz = 0; sz < 3; ++sz)
                            g->setSubcube(cube, glm::ivec3(sx, 0, sz), true);   // solid 1/3 slab
                }
        physics->getVoxelWorld()->registerGrid(g.get());
        grids.push_back(std::move(g));
    }

    std::unique_ptr<AnimatedVoxelCharacter> makeCharacter(const glm::vec3& pos) {
        auto ch = std::make_unique<AnimatedVoxelCharacter>(physics.get(), pos);
        EXPECT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
        ch->setChunkManager(&cm);
        return ch;
    }
};

// Walk +z at 1.5 m/s for `seconds`; returns the final z.
float walkNorth(AnimatedVoxelCharacter& ch, float seconds) {
    ch.setMoveVelocity(glm::vec3(0.0f));
    for (int i = 0; i < 30; ++i) ch.update(1.0f / 60.0f);      // settle on the floor
    const int frames = static_cast<int>(seconds * 60.0f);
    for (int i = 0; i < frames; ++i) {
        ch.setMoveVelocity(glm::vec3(0.0f, 0.0f, 1.5f));
        ch.update(1.0f / 60.0f);
    }
    return ch.getPosition().z;
}

}  // namespace

// Centred in the reveal (x = 16.5): the door has always been passable - the control.
TEST(CharacterDoorFunnelTest, CentredWalkPassesTheDoor) {
    DoorWorld w(/*withDoor=*/true);
    auto ch = w.makeCharacter(glm::vec3(16.5f, 16.0f, 18.0f));
    const float z = walkNorth(*ch, 4.0f);
    EXPECT_GT(z, 21.5f) << "a centred walk did not pass the 0.78 m reveal (z=" << z << ")";
}

// 12 cm off the reveal's centre - the Ravenmere alignment - must still get through.
TEST(CharacterDoorFunnelTest, OffCentreWalkIsFunnelledThroughTheDoor) {
    DoorWorld w(/*withDoor=*/true);
    auto ch = w.makeCharacter(glm::vec3(16.5f - 0.12f, 16.0f, 18.0f));
    const float z = walkNorth(*ch, 4.0f);
    EXPECT_GT(z, 21.5f) << "12 cm off-centre: pinned in front of the open door (z=" << z << ")";
    auto ch2 = w.makeCharacter(glm::vec3(16.5f + 0.12f, 16.0f, 18.0f));
    const float z2 = walkNorth(*ch2, 4.0f);
    EXPECT_GT(z2, 21.5f) << "12 cm off-centre the other way (z=" << z2 << ")";
}

// TEETH: the same wall with no reveal is still a wall - the funnel must not tunnel.
TEST(CharacterDoorFunnelTest, SolidWallStillBlocks) {
    DoorWorld w(/*withDoor=*/false);
    auto ch = w.makeCharacter(glm::vec3(16.5f, 16.0f, 18.0f));
    const float z = walkNorth(*ch, 4.0f);
    EXPECT_LT(z, 20.0f) << "the funnel pushed the character through a solid wall (z=" << z << ")";
}


// The Ravenmere tavern: the ground-floor slab (3 micro) starts at the door plane, so the
// walk-in is a step-up taken while crossing the reveal. Run 32 stopped 6 cm short of the
// door plane at (-24.56, 11.32) with the funnel already in place - the step, not the jamb.
TEST(CharacterDoorFunnelTest, RaisedSlabBehindTheDoorIsSteppedInto) {
    DoorWorld w(/*withDoor=*/true, /*raisedFloorInside=*/true);
    auto ch = w.makeCharacter(glm::vec3(16.5f, 16.0f, 18.0f));
    const float z = walkNorth(*ch, 4.0f);
    EXPECT_GT(z, 21.5f) << "the 3-micro slab at the door plane stopped the walk-in (z=" << z << ")";
    EXPECT_NEAR(ch->getPosition().y, 16.0f + 3.0f / 9.0f, 0.1f) << "did not end up standing on the slab";
    // Off-centre as well (funnel + step together).
    auto ch2 = w.makeCharacter(glm::vec3(16.5f - 0.10f, 16.0f, 18.0f));
    const float z2 = walkNorth(*ch2, 4.0f);
    EXPECT_GT(z2, 21.5f) << "off-centre + step-up (z=" << z2 << ")";
}


// The realizer's REAL door: 18 micro (2.0 m) clear over a 3-micro slab, lintel above.
// RED before 2026-09-09 on both counts: the realizer cut 16 micro (1.78 m) and the
// controller box was 2.12 m (model 1.82 m + 0.3 m margin) - the character stopped at
// z=20.4 under the lintel. Canon: door_interior clear_h = 2.03 m (DimensionCanonTest).
TEST(CharacterDoorFunnelTest, RealizerHeightDoorAdmitsTheCharacter) {
    DoorWorld w(/*withDoor=*/true, /*raisedFloorInside=*/true, /*realizerLintel=*/true);
    auto ch = w.makeCharacter(glm::vec3(16.5f, 16.0f, 18.0f));
    const float z = walkNorth(*ch, 4.0f);
    EXPECT_GT(z, 21.5f) << "the character does not fit a 1.78 m door (z=" << z
                        << "); controller half-height " << ch->getControllerHalfHeight();
}


// Ravenmere run 33 (G-81): the town re-entry after the cellar stalled the frame for ~7 s
// (NavGraph build behind the loading screen) while the harness's walk key was still
// held. The shipped runtime hands the character the RAW wall-clock delta, so one update
// integrated seconds of motion in a single axis step, carried the body clean through
// the town into unstreamed terrain, and it fell for ever (y = -1.98 million). A single
// update must never tunnel, whatever dt it is given: RED on the old code (the end point
// of a 7 s step lies beyond the wall in free air, so the overlap test never fires).
TEST(CharacterDoorFunnelTest, ALongFrameNeverTunnelsThroughAWall) {
    DoorWorld w(/*withDoor=*/false);
    auto ch = w.makeCharacter(glm::vec3(16.5f, 16.0f, 18.0f));
    ch->setMoveVelocity(glm::vec3(0.0f));
    for (int i = 0; i < 30; ++i) ch->update(1.0f / 60.0f);
    ch->setMoveVelocity(glm::vec3(0.0f, 0.0f, 1.5f));
    ch->update(7.0f);
    const float z = ch->getPosition().z;
    EXPECT_LT(z, 20.0f) << "a 7 s frame carried the character through the wall (z=" << z << ")";
    EXPECT_GT(z, 18.0f) << "the long frame moved nothing at all (z=" << z << ")";
}

// ============================================================================
// STANDING ON THE FLOOR (Ravenmere manual test, 2026-09-11: "all characters are
// clipped into the ground"). The rig grounds worldPosition on the lowest BONE for
// non-imported rigs, but voxel boxes hang BELOW the lowest bone, so the drawn feet
// sink by the bone-to-sole gap. Contract: after settling on a flat floor, the lowest
// drawn voxel box of the posed model meets the floor top within one microcube.
// Measured the way the renderer places boxes (visualOrigin = worldPosition -
// footOffset, yaw, bone globalTransform, shape offset, half size, rotation-aware).
// ============================================================================
namespace {
float lowestDrawnBoxY(const AnimatedVoxelCharacter& ch) {
    const auto& skel = ch.getSkeleton();
    const auto& model = ch.getVoxelModel();
    // exactly the renderer's origin: worldPosition - footOffset + the 0.05 visual lift
    const glm::vec3 visualOrigin = ch.getPosition() - glm::vec3(0.0f, ch.getSkeletonFootOffset(), 0.0f)
                                 + glm::vec3(0.0f, 0.05f, 0.0f);
    glm::mat4 modelMatrix = glm::translate(glm::mat4(1.0f), visualOrigin);
    modelMatrix = glm::rotate(modelMatrix, ch.getYaw(), glm::vec3(0, 1, 0));
    float lowest = 1e9f;
    for (const auto& s : model.shapes) {
        if (s.boneId < 0 || s.boneId >= static_cast<int>(skel.bones.size())) continue;
        const glm::mat4 t = modelMatrix * skel.bones[s.boneId].globalTransform;
        const glm::vec3 c = glm::vec3(t * glm::vec4(s.offset, 1.0f));
        const glm::mat3 r(t);
        const glm::vec3 he = s.size * 0.5f;
        const float ext = std::fabs(r[0][1]) * he.x + std::fabs(r[1][1]) * he.y + std::fabs(r[2][1]) * he.z;
        lowest = std::min(lowest, c.y - ext);
    }
    return lowest;
}
}  // namespace

TEST(CharacterStandingTest, DrawnFeetMeetTheFloorForEveryShippedRig) {
    // Ravenmere's cast: player/cultist/priest (humanoid), skeletons, wolves, rats.
    const char* rigs[] = {
        "resources/animated_characters/humanoid.anim",
        "resources/animated_characters/skeleton_warrior.anim",
        "resources/animated_characters/wolf_meshy.anim",
        "resources/animated_characters/forge_rodent.anim",
    };
    const float floorTop = 16.0f;   // DoorWorld: solid cubes at y = 15
    for (const char* rig : rigs) {
        DoorWorld w(false);
        auto ch = std::make_unique<AnimatedVoxelCharacter>(w.physics.get(), glm::vec3(16.0f, floorTop + 0.3f, 10.0f));
        ASSERT_TRUE(ch->loadModel(rig)) << rig;
        ch->setChunkManager(&w.cm);
        ch->setMoveVelocity(glm::vec3(0.0f));
        for (int i = 0; i < 90; ++i) ch->update(1.0f / 60.0f);   // settle, idle
        const float feet = ch->getPosition().y;
        const float sole = lowestDrawnBoxY(*ch);
        EXPECT_NEAR(feet, floorTop, 0.02f) << rig << ": the controller must stand ON the floor";
        EXPECT_NEAR(sole, floorTop, 1.0f / 9.0f) << rig << ": lowest drawn voxel box vs floor top - a negative gap is the sink the player sees"
                                                 << " (sole - floor = " << (sole - floorTop) << ")";
    }
}

// ============================================================================
// The SHIPPED shape (GameShell + SceneManager for a scene with an inline `world`
// block): chunks come from ChunkManager::createChunk, the generator fills them, the
// loader finalizes each with forcePhysicsRebuild - and NOBODY calls the bulk pass
// (buildAllChunkPhysics / rebuildAllChunkFaces run only on the no-world-block path).
// Then the definition's `fill` lays a StoneTiles floor one cube higher. Measured in
// the shipped barrow 2026-09-11: every character at y 16.0 on a 17.0 floor - the fill
// never reached collision. Prediction: RED (16.0) until generated chunks leave bulk
// mode / the fill updates the registered grid.
// ============================================================================
#include "core/WorldGenerator.h"

// ============================================================================
// THE REAL BARROW through the REAL loader (GameDefinitionLoader::load on Ravenmere's
// barrow definition: inline Flat world + flora + the replace-fill floor + walls). This
// is the code the shipped GameShell runs; the shipped instance measured every
// character at y 16.0 on a 17.0 floor (2026-09-11 11:40, port 8104). Prediction: RED.
// ============================================================================
#include "core/GameDefinitionLoader.h"
#include "core/ObjectTemplateManager.h"
#include <fstream>
TEST(CharacterStandingTest, TheShippedBarrowFloorIsSolidThroughTheRealLoader) {
    std::ifstream in("C:/Users/bpete/Documents/PhyxelProjects/Ravenmere/game.json");
    if (!in.is_open()) { GTEST_SKIP() << "Ravenmere project not present on this machine"; }
    nlohmann::json game; in >> game;
    nlohmann::json def;
    for (const auto& sc : game["scenes"]) if (sc["id"] == "barrow") def = sc["definition"];
    ASSERT_FALSE(def.is_null());
    def.erase("npcs"); def.erase("player"); def.erase("triggers"); def.erase("story"); def.erase("camera");
    Phyxel::Physics::PhysicsWorld physics;
    ASSERT_TRUE(physics.initialize());
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    cm.setPhysicsWorld(&physics);
    Phyxel::ObjectTemplateManager templates(&cm);
    templates.loadTemplates("resources/templates");
    Phyxel::Core::GameSubsystems subs; subs.chunkManager = &cm; subs.templateManager = &templates;
    const auto r = Phyxel::Core::GameDefinitionLoader::load(def, subs);
    ASSERT_TRUE(r.success) << r.error;
    EXPECT_EQ(r.chunksGenerated, 9);
    // the antechamber spawn: (16, 18, 44) over the StoneTiles floor whose top is 17.0
    auto ch = std::make_unique<AnimatedVoxelCharacter>(&physics, glm::vec3(16.0f, 18.0f, 44.0f));
    ASSERT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
    ch->setChunkManager(&cm);
    ch->setMoveVelocity(glm::vec3(0.0f));
    for (int i = 0; i < 120; ++i) ch->update(1.0f / 60.0f);
    EXPECT_NEAR(ch->getPosition().y, 17.0f, 0.02f)
        << "shipped barrow: the character stands one cube INSIDE the StoneTiles floor";
}


// Feedback 2026-12-16: a character staged into a world whose floor is still being written fell before the floor
// existed. holdUntilGround keeps it exactly where it was put (no gravity) until there is ground under its feet or the
// timeout runs out; then gravity resumes as normal. Here there is no switched world, so only the timeout releases it.
TEST(CharacterStageHold, HoldsInPlaceUntilGroundOrTimeout) {
    auto physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
    physics->initialize();
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    auto ch = std::make_unique<AnimatedVoxelCharacter>(physics.get(), glm::vec3(5.0f, 40.0f, 5.0f));
    ASSERT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
    ch->setChunkManager(&cm);
    ch->setPosition(glm::vec3(5.0f, 40.0f, 5.0f));
    ch->holdUntilGround(1.0f);
    EXPECT_FALSE(ch->groundUnderFeet());
    for (int i = 0; i < 45; ++i) ch->update(1.0f / 60.0f);   // 0.75 s: still held
    EXPECT_TRUE(ch->isHoldingForGround());
    EXPECT_NEAR(ch->getPosition().y, 40.0f, 1e-4f);
    for (int i = 0; i < 60; ++i) ch->update(1.0f / 60.0f);   // past the timeout: gravity resumes
    EXPECT_FALSE(ch->isHoldingForGround());
    EXPECT_FALSE(ch->isKinematicFrozen());
    EXPECT_LT(ch->getPosition().y, 39.9f);
}


// Feedback 2026-12-16 (reopened): the floor's VOXELS exist before its COLLISION is published (a large deferred
// interior), and the hold released on the voxels - the NPC fell through and landed 1.35 m low. The hold must wait for
// the collision the body will stand on.
TEST(CharacterStageHold, WaitsForTheFloorsCollisionNotJustItsVoxels) {
    auto physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
    physics->initialize();
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    Phyxel::Testing::CubeWorldReads reads;   // the voxels: a floor of cubes at y = 15 (top 16)
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z) reads.addCube(glm::ivec3(x, 15, z));
    reads.install(cm);
    auto ch = std::make_unique<AnimatedVoxelCharacter>(physics.get(), glm::vec3(5.5f, 16.0f, 5.5f));
    ASSERT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
    ch->setChunkManager(&cm);
    ch->setPosition(glm::vec3(5.5f, 16.0f, 5.5f));
    ch->holdUntilGround(5.0f);
    for (int i = 0; i < 60; ++i) ch->update(1.0f / 60.0f);   // 1 s: voxels there, no collision yet
    EXPECT_TRUE(ch->isHoldingForGround()) << "released on voxels that cannot be stood on";
    EXPECT_NEAR(ch->getPosition().y, 16.0f, 1e-3f);

    auto g = std::make_unique<Phyxel::Physics::VoxelOccupancyGrid>();   // collision published
    g->setChunkOrigin(glm::ivec3(0, 0, 0));
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z) g->setCube(glm::ivec3(x, 15, z), true);
    physics->getVoxelWorld()->registerGrid(g.get());
    for (int i = 0; i < 60; ++i) ch->update(1.0f / 60.0f);
    EXPECT_FALSE(ch->isHoldingForGround());
    EXPECT_NEAR(ch->getPosition().y, 16.0f, 0.02f) << "stands on the floor once it is solid";
    physics->getVoxelWorld()->unregisterGrid(g.get());
}


// A spawn authored a few cm inside its floor is lifted out by the spawn gate (one 1/3 m step), and the hold then saw no
// ground "under its feet" and kept the character floating for the full 5 s before it dropped (StageTest Guide,
// 2026-12-16). Ground a spawn-gate step below counts; a floor a storey down still does not.
TEST(CharacterStageHold, ReleasesWhenTheFloorIsASpawnGateStepBelow) {
    auto physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
    physics->initialize();
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    auto g = std::make_unique<Phyxel::Physics::VoxelOccupancyGrid>();
    g->setChunkOrigin(glm::ivec3(0, 0, 0));
    for (int x = 0; x < 32; ++x)
        for (int z = 0; z < 32; ++z) g->setCube(glm::ivec3(x, 15, z), true);   // floor top at y = 16
    physics->getVoxelWorld()->registerGrid(g.get());

    auto lifted = std::make_unique<AnimatedVoxelCharacter>(physics.get(), glm::vec3(5.5f, 16.0f + 1.0f / 3.0f, 5.5f));
    ASSERT_TRUE(lifted->loadModel("resources/animated_characters/humanoid.anim"));
    lifted->setChunkManager(&cm);
    lifted->setPosition(glm::vec3(5.5f, 16.0f + 1.0f / 3.0f, 5.5f));
    lifted->holdUntilGround(5.0f);
    for (int i = 0; i < 6; ++i) lifted->update(1.0f / 60.0f);
    EXPECT_FALSE(lifted->isHoldingForGround()) << "held in the air above a floor 1/3 m down";

    auto storey = std::make_unique<AnimatedVoxelCharacter>(physics.get(), glm::vec3(20.5f, 17.25f, 20.5f));
    ASSERT_TRUE(storey->loadModel("resources/animated_characters/humanoid.anim"));
    storey->setChunkManager(&cm);
    storey->setPosition(glm::vec3(20.5f, 17.25f, 20.5f));
    storey->holdUntilGround(5.0f);
    for (int i = 0; i < 6; ++i) storey->update(1.0f / 60.0f);
    EXPECT_TRUE(storey->isHoldingForGround()) << "a floor 1.25 m down is not the floor it was authored on";
    physics->getVoxelWorld()->unregisterGrid(g.get());
}

// Feedback 2026-12-20 (EndarSpire2): an NPC authored 4 cm below a deck's top (y 31.9575, deck top 32) cold-loaded,
// was restaged there once the world was in, and fell forever (y -24,281; grounding probe_ok [false, false]). The log:
// "No ground under (75.9826, 32.2075, 66.5973) after the stage hold" < 1 s after the restage - the hold timed out on
// one long frame before the deck's collision existed. A stalled frame must not spend the hold.
TEST(CharacterStageHold, ACharacterAuthoredJustInsideItsFloorStandsOnIt) {
    auto physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
    physics->initialize();
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    // A deck one 1/8 m voxel thick (y 15.875..16), answered the way the live world answers it (external query of
    // 1/8 m boxes), with nothing under it - the shape of a ship's deck over open space.
    auto g = std::make_unique<Phyxel::Physics::VoxelOccupancyGrid>();
    g->setChunkOrigin(glm::ivec3(0, 0, 0));
    g->setExternalQuery([](const glm::vec3& lo, const glm::vec3& hi, std::vector<Phyxel::Physics::OccupiedBox>& out) {
        const float e = 1.0f / 8.0f;
        if (hi.y < 15.875f || lo.y > 16.0f) return;
        for (int ix = std::max(0, int(std::floor(lo.x / e))); ix <= std::min(255, int(std::floor(hi.x / e))); ++ix)
            for (int iz = std::max(0, int(std::floor(lo.z / e))); iz <= std::min(255, int(std::floor(hi.z / e))); ++iz)
                out.push_back({glm::vec3((ix + 0.5f) * e, 15.9375f, (iz + 0.5f) * e), glm::vec3(e * 0.5f)});
    });
    const glm::vec3 authored(5.98f, 16.0f - 0.0425f, 6.6f);
    auto ch = std::make_unique<AnimatedVoxelCharacter>(physics.get(), authored);
    ASSERT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
    ch->setChunkManager(&cm);
    ch->setPosition(authored);   // the restage: exactly where it was authored
    ch->holdUntilGround(5.0f);
    // The cold boot: placing the level stalls the main thread, so the first frame after the restage is seconds long,
    // and the deck's collision is published only after it. In the live log all 34 restaged NPCs timed out < 1 s after
    // the restage; the hold spent its 5 s on that one frame.
    ch->update(6.0f);
    EXPECT_TRUE(ch->isHoldingForGround()) << "one stalled frame used up the whole hold";
    EXPECT_NEAR(ch->getPosition().y, authored.y, 1e-3f);
    physics->getVoxelWorld()->registerGrid(g.get());   // the deck's collision is published
    for (int i = 0; i < 180; ++i) ch->update(1.0f / 60.0f);   // 3 s
    EXPECT_FALSE(ch->isHoldingForGround());
    EXPECT_NEAR(ch->getPosition().y, 16.0f, 0.02f) << "fell through the floor it was authored 4 cm inside";
    EXPECT_NEAR(ch->getPosition().x, authored.x, 1e-3f);
    EXPECT_NEAR(ch->getPosition().z, authored.z, 1e-3f);
    physics->getVoxelWorld()->unregisterGrid(g.get());
}

// Feedback 2026-12-20 (EndarSpire2, second report): an actor authored 0.17 m into a deck (two 1/8 m voxels thick) was
// released by the hold and fell forever (y -92,322); authored 0.25 m higher it stood. The hold's probe starts 0.1 m
// above the feet, so a top higher than that was never found. A held character within 0.35 m under a floor's top is
// stood on that top when the floor is there.
TEST(CharacterStageHold, ACharacterAuthoredDeeperInsideItsDeckIsStoodOnItsTop) {
    auto physics = std::make_unique<Phyxel::Physics::PhysicsWorld>();
    physics->initialize();
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    auto g = std::make_unique<Phyxel::Physics::VoxelOccupancyGrid>();
    g->setChunkOrigin(glm::ivec3(0, 0, 0));
    g->setExternalQuery([](const glm::vec3& lo, const glm::vec3& hi, std::vector<Phyxel::Physics::OccupiedBox>& out) {
        const float e = 1.0f / 8.0f;
        for (int iy = 126; iy <= 127; ++iy) {   // y 15.75..16
            const float y0 = iy * e;
            if (hi.y < y0 || lo.y > y0 + e) continue;
            for (int ix = std::max(0, int(std::floor(lo.x / e))); ix <= std::min(255, int(std::floor(hi.x / e))); ++ix)
                for (int iz = std::max(0, int(std::floor(lo.z / e))); iz <= std::min(255, int(std::floor(hi.z / e))); ++iz)
                    out.push_back({glm::vec3((ix + 0.5f) * e, y0 + 0.5f * e, (iz + 0.5f) * e), glm::vec3(e * 0.5f)});
        }
    });
    physics->getVoxelWorld()->registerGrid(g.get());
    for (float depth : {0.1675f, 0.3f}) {
        const glm::vec3 authored(5.98f, 16.0f - depth, 6.6f);
        auto ch = std::make_unique<AnimatedVoxelCharacter>(physics.get(), authored);
        ASSERT_TRUE(ch->loadModel("resources/animated_characters/humanoid.anim"));
        ch->setChunkManager(&cm);
        ch->setPosition(authored);
        ch->holdUntilGround(5.0f);
        for (int i = 0; i < 180; ++i) ch->update(1.0f / 60.0f);
        EXPECT_FALSE(ch->isHoldingForGround()) << "depth " << depth;
        EXPECT_NEAR(ch->getPosition().y, 16.0f, 0.02f) << "authored " << depth << " m inside the deck";
    }
    physics->getVoxelWorld()->unregisterGrid(g.get());
}

// Feedback 2026-12-19 (EndarSpire2): an imported rig (its own bone names - the humanoid body plan resolves no legs)
// rendered crumpled into the floor, or not at all, while the same rig with foot IK switched off was fine. The foot
// IK update returned early for a rig without resolvable legs BEFORE snapping the visual body to the capsule, so the
// model stayed drawn where the body was last set (its spawn) instead of where the capsule came to rest.
TEST(CharacterDoorFunnelTest, ARigWithoutResolvableLegsIsDrawnAtTheCapsule) {
    const std::filesystem::path dir = std::filesystem::temp_directory_path() / "phyxel_unnamed_legs_rig";
    std::filesystem::create_directories(dir);
    const std::string file = (dir / "imported.anim").string();
    {
        std::ofstream o(file);
        o << "SKELETON\nBoneCount 3\n"
             "Bone 0 armature -1 0 0 0 0 0 0 1 1 1 1\n"
             "Bone 1 pelvis_g 0 0 1.0 0 0 0 0 1 1 1 1\n"
             "Bone 2 lfoot_g 1 0 -0.9 0 0 0 0 1 1 1 1\n"
             "MODEL\nBoxCount 2\n"
             "Box 1 0.3 0.4 0.2 0 0 0 0.8 0.8 0.8\n"
             "Box 2 0.1 0.1 0.2 0 0 0 0.8 0.8 0.8\n"
             "ANIMATION idle\nDuration 1.0\nBoneChannelCount 1\nChannel 1 2 2 0\n"
             "PosKey 0.0 0 1.0 0\nPosKey 1.0 0 1.0 0\nRotKey 0.0 0 0 0 1\nRotKey 1.0 0 0 0 1\n";
    }
    DoorWorld w(false);
    const float floorTop = 16.0f;
    auto ch = std::make_unique<AnimatedVoxelCharacter>(w.physics.get(), glm::vec3(10.0f, floorTop + 1.5f, 5.0f));
    ASSERT_TRUE(ch->loadModel(file));
    ch->setChunkManager(&w.cm);
    for (int i = 0; i < 180; ++i) ch->update(1.0f / 60.0f);   // fall 1.5 m and settle
    ASSERT_NEAR(ch->getPosition().y, floorTop, 0.2f) << "the capsule rests on the floor";
    glm::vec3 pelvis;
    glm::quat rot;
    ASSERT_TRUE(ch->getBoneWorldTransform("pelvis_g", pelvis, rot));
    // The pelvis sits ~its bind height above the floor - not 1.5 m higher where the character was spawned.
    EXPECT_LT(std::abs((pelvis.y - ch->getPosition().y) - 1.0f), 0.4f)
        << "pelvis " << pelvis.y << " capsule " << ch->getPosition().y;
    std::filesystem::remove_all(dir);
}
