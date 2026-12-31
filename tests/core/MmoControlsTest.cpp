// World of Warcraft-style third-person controls + camera (user direction 2026-09-15:
// "the default for 3rd person camera and controls should mimic World of Warcraft").
// Pins the researched defaults: A/D turn (strafe with the right button held), Q/E
// strafe, both buttons run, NumLock autorun, Numpad-/ walk toggle, left drag orbits,
// right drag steers, the left button never swings, wheel zoom to first person, wall
// collision on the boom, and third_person resolving to this rig + scheme by default.
#include <gtest/gtest.h>

#include "core/GameplayCameraController.h"
#include "core/GameShell.h"
#include "graphics/Camera.h"
#include "graphics/CameraRig.h"
#include "utils/CapsuleOcclusion.h"
#include "input/ControlScheme.h"
#include "input/InputManager.h"
#include "physics/PhysicsWorld.h"
#include "scene/AnimatedVoxelCharacter.h"

#include <GLFW/glfw3.h>
#include <cmath>
#include <algorithm>
#include <memory>

using namespace Phyxel;

namespace {

constexpr float kDt = 1.0f / 60.0f;

// Hold a key/button for the sample and age it afterwards (injected input reads
// through isActionPressed / isMouseButtonPressed like the physical kind).
struct Pad {
    Input::InputManager input;
    Input::MmoScheme scheme;
    void press(int key)      { input.injectKey(key, 10.0f); }
    // injectKey floors a non-positive hold to 0.1 s, so "release" = a hair of hold, then age it out
    // A fresh injection survives its first aging tick by design, so a release = a hair of
    // hold + TWO ticks (the first consumes the freshness, the second expires it).
    void release(int key)    { input.injectKey(key, 0.0001f); input.tickInjection(0.01f); input.tickInjection(0.01f); }
    void button(int b)       { input.injectMouseButton(b, 10.0f); }
    void unbutton(int b)     { input.injectMouseButton(b, 0.0001f); input.tickInjection(0.01f); input.tickInjection(0.01f); }
    void releaseAll()        { input.tickInjection(20.0f); input.tickInjection(20.0f); }   // every 10 s hold expires
    Input::ControlIntent sample() { return scheme.sample(input, kDt); }
};

} // namespace

TEST(MmoControlsTest, ADTurnTheBodyButStrafeWhileTheRightButtonSteers) {
    Pad p;
    p.press(GLFW_KEY_A);
    auto in = p.sample();
    EXPECT_LT(in.turn, 0.0f) << "A turns left";
    EXPECT_FLOAT_EQ(in.strafe, 0.0f);
    p.button(GLFW_MOUSE_BUTTON_RIGHT);
    in = p.sample();
    EXPECT_FLOAT_EQ(in.turn, 0.0f) << "with RMB held A no longer turns";
    EXPECT_LT(in.strafe, 0.0f) << "...it strafes";
    EXPECT_TRUE(in.steerFacingToYaw) << "the body follows the camera while steering";
    EXPECT_FALSE(in.followWhenMoving);
}

TEST(MmoControlsTest, QEStrafeAndBothButtonsRunForward) {
    Pad p;
    p.press(GLFW_KEY_Q);
    EXPECT_LT(p.sample().strafe, 0.0f);
    p.releaseAll();
    p.press(GLFW_KEY_E);
    EXPECT_GT(p.sample().strafe, 0.0f);
    p.releaseAll();
    EXPECT_FLOAT_EQ(p.sample().forward, 0.0f);
    p.button(GLFW_MOUSE_BUTTON_LEFT);
    EXPECT_FLOAT_EQ(p.sample().forward, 0.0f) << "one button alone does not move";
    p.button(GLFW_MOUSE_BUTTON_RIGHT);
    EXPECT_FLOAT_EQ(p.sample().forward, -Input::MmoScheme::kRun) << "both buttons = run forward";
}

TEST(MmoControlsTest, AutorunLatchesUntilManualForwardOrBackInput) {
    Pad p;
    p.press(GLFW_KEY_NUM_LOCK);
    EXPECT_FLOAT_EQ(p.sample().forward, -Input::MmoScheme::kRun) << "NumLock starts autorun";
    p.releaseAll();
    EXPECT_FLOAT_EQ(p.sample().forward, -Input::MmoScheme::kRun) << "...and it latches with nothing held";
    EXPECT_TRUE(p.scheme.autorun());
    p.press(GLFW_KEY_S);
    p.sample();
    p.releaseAll();
    EXPECT_FALSE(p.scheme.autorun()) << "manual S cancels autorun";
    EXPECT_FLOAT_EQ(p.sample().forward, 0.0f);
    // toggling again while running -> off
    p.press(GLFW_KEY_NUM_LOCK); p.sample(); p.releaseAll(); p.sample();
    EXPECT_TRUE(p.scheme.autorun());
    p.press(GLFW_KEY_NUM_LOCK); p.sample(); p.releaseAll();
    EXPECT_FALSE(p.scheme.autorun()) << "a second press (after release) toggles it off";
}

TEST(MmoControlsTest, WalkToggleDropsForwardIntoTheWalkBand) {
    Pad p;
    p.press(GLFW_KEY_W);
    EXPECT_FLOAT_EQ(p.sample().forward, -Input::MmoScheme::kRun) << "default gait is RUN (WoW)";
    p.press(GLFW_KEY_KP_DIVIDE);
    p.sample();
    p.release(GLFW_KEY_KP_DIVIDE);
    const float walk = p.sample().forward;
    EXPECT_FLOAT_EQ(walk, -Input::MmoScheme::kWalk);
    EXPECT_GT(walk, -0.6f); EXPECT_LT(walk, -0.1f) << "inside AnimatedVoxelCharacter's walk band";
}

TEST(MmoControlsTest, LeftDragOrbitsRightDragSteersAndTheLeftButtonNeverSwings) {
    Pad p;
    p.button(GLFW_MOUSE_BUTTON_LEFT);
    auto in = p.sample();
    EXPECT_FALSE(in.attack); EXPECT_FALSE(in.heavy);
    EXPECT_FALSE(in.steerFacingToYaw) << "left drag: camera only, the body keeps its heading";
    EXPECT_FALSE(in.followWhenMoving)  << "no follow while a button holds the view";
    p.unbutton(GLFW_MOUSE_BUTTON_LEFT);
    in = p.sample();
    EXPECT_TRUE(in.followWhenMoving) << "buttons up: the camera may follow the body";
    EXPECT_TRUE(p.scheme.leftButtonLooks());
    p.press(GLFW_KEY_LEFT_SHIFT); p.button(GLFW_MOUSE_BUTTON_LEFT);
    in = p.sample();
    EXPECT_FALSE(in.attack); EXPECT_FALSE(in.heavy) << "shift+LMB is not a heavy either";
}

TEST(MmoControlsTest, TheControllerCapturesTheMouseWhileEitherButtonIsHeldAndDriving) {
    Core::GameplayCameraController ctl;
    Input::InputManager input;
    Graphics::Camera cam;
    ASSERT_TRUE(ctl.setRigByName("third_person"));
    ASSERT_TRUE(ctl.setSchemeByName("wow"));
    ctl.update(kDt, input, nullptr, cam, true, true);
    EXPECT_FALSE(input.isMouseCaptured()) << "no button: the cursor is free (no always-on look)";
    input.injectMouseButton(GLFW_MOUSE_BUTTON_LEFT, 10.0f);
    ctl.update(kDt, input, nullptr, cam, true, true);
    EXPECT_TRUE(input.isMouseCaptured()) << "left drag captures (orbit)";
    ctl.update(kDt, input, nullptr, cam, true, /*drive=*/false);
    EXPECT_FALSE(input.isMouseCaptured()) << "not driving (dialogue/combat): never captured";
    input.tickInjection(20.0f); input.tickInjection(20.0f);
    input.injectMouseButton(GLFW_MOUSE_BUTTON_RIGHT, 10.0f);
    ctl.update(kDt, input, nullptr, cam, true, true);
    EXPECT_TRUE(input.isMouseCaptured()) << "right drag captures (steer)";
    input.tickInjection(20.0f); input.tickInjection(20.0f);
    ctl.update(kDt, input, nullptr, cam, true, true);
    EXPECT_FALSE(input.isMouseCaptured()) << "release frees the cursor";
}

TEST(MmoControlsTest, TheRigPullsInFrontOfAWallAndGoesFirstPersonAtFullZoomIn) {
    Graphics::MmoRig rig;
    // A wall of cubes at z = 5 (x -10..10, y 0..5). Character at z = 8 looking toward -z
    // means the camera boom points toward +z... use a camera looking +z so the boom
    // (behind) crosses the wall at z = 5 when the target sits at z = 7.
    rig.solidAt = [](const glm::ivec3& c) { return c.z == 5 && c.y >= 0 && c.y <= 5 && c.x >= -10 && c.x <= 10; };
    rig.distance = 8.0f;
    rig.eyeHeight = 1.0f;
    Graphics::Camera cam;
    const glm::vec3 target{0.5f, 0.0f, 7.5f};
    // yaw -90 looks along -z (Camera convention: front = (cos yaw, ., sin yaw)); the boom
    // goes +z... we need the wall BEHIND the camera direction: look along +z (yaw 90),
    // so the camera sits at z = 7.5 - 8 = -0.5, crossing the wall at z = 5.
    rig.update(cam, target, 90.0f, 0.0f, kDt);
    const float boomZ = 7.5f - cam.getPosition().z;
    EXPECT_LT(boomZ, 8.0f) << "the wall at z=5 shortens the boom";
    EXPECT_GT(cam.getPosition().z, 5.0f) << "the camera stays on the character's side of the wall";
    EXPECT_NEAR(cam.getPosition().z, 6.0f + rig.collisionPadding, 0.05f) << "pulled in to the wall face minus padding";
    // No wall in the way (look along -z): the full boom.
    rig.update(cam, target, -90.0f, 0.0f, kDt);
    EXPECT_NEAR(cam.getPosition().z, 7.5f + 8.0f, 1e-3f);
    // Full zoom-in = first person: the eye sits AT the track point.
    rig.distance = Graphics::MmoRig::kFirstPersonBelow;
    rig.update(cam, target, -90.0f, 0.0f, kDt);
    EXPECT_NEAR(glm::length(cam.getPosition() - (target + glm::vec3(0.0f, 1.0f, 0.0f))), 0.0f, 1e-4f);
    EXPECT_LE(rig.distanceMin, 0.0f);
    EXPECT_GE(rig.distanceMax, 20.0f) << "WoW zooms out to ~28 yd; the rig allows a long boom";
}

TEST(MmoControlsTest, AuthoredShoulderOffsetFramesTheOwnerOffCentreAndKeepsTheFullBoom) {
    Graphics::MmoRig rig;
    rig.distance = 4.0f;
    rig.eyeHeight = 1.4f;
    rig.shoulderOffset = 0.5f;
    Graphics::Camera cam;
    const glm::vec3 target{2.0f, 3.0f, 7.0f};
    rig.update(cam, target, 90.0f, -12.0f, kDt);

    const glm::vec3 center = target + glm::vec3(0.0f, rig.eyeHeight, 0.0f);
    const glm::vec3 displacement = cam.getPosition() - center;
    EXPECT_NEAR(glm::dot(displacement, cam.getRight()), 0.5f, 1e-3f);
    EXPECT_NEAR(glm::dot(displacement, -cam.getFront()), 4.0f, 1e-3f);
    EXPECT_NEAR(rig.resolvedShoulderOffset(), 0.5f, 1e-3f);
}

TEST(MmoControlsTest, AdaptiveShoulderUsesTheClearSideAndCentresInANarrowSlot) {
    Graphics::MmoRig rig;
    rig.distance = 4.0f;
    rig.eyeHeight = 1.0f;
    rig.shoulderOffset = 1.0f;
    rig.shoulderTransitionSpeed = 1000.0f;
    Graphics::Camera cam;

    // At yaw 90 the positive camera-right shoulder moves toward -X. Block that
    // half-space: the collision-aware rig should use the mirrored shoulder.
    rig.solidAt = [](const glm::ivec3& c) { return c.x < 0; };
    rig.update(cam, glm::vec3(0.5f, 0.0f, 7.5f), 90.0f, 0.0f, kDt);
    EXPECT_NEAR(rig.resolvedShoulderOffset(), -1.0f, 1e-3f);

    // A one-voxel-wide slot blocks both exaggerated shoulder rays almost at
    // once while leaving the centreline open. The safety fallback recentres.
    Graphics::MmoRig narrow;
    narrow.distance = 4.0f;
    narrow.eyeHeight = 1.0f;
    narrow.shoulderOffset = 2.0f;
    narrow.solidAt = [](const glm::ivec3& c) { return c.x < 0 || c.x >= 1; };
    narrow.update(cam, glm::vec3(0.5f, 0.0f, 7.5f), 90.0f, 0.0f, kDt);
    EXPECT_NEAR(narrow.resolvedShoulderOffset(), 0.0f, 1e-3f);
    EXPECT_NEAR(cam.getPosition().x, 0.5f, 1e-3f);
}

TEST(MmoControlsTest, CollisionRecoveryEasesOutButStillCompressesImmediately) {
    Graphics::MmoRig rig;
    rig.distance = 4.0f;
    rig.eyeHeight = 1.0f;
    rig.collisionRecoverySpeed = 2.0f;
    Graphics::Camera cam;
    const glm::vec3 target(0.5f, 0.0f, 7.5f);

    // Looking +Z places the trailing boom toward -Z. Start behind a wall so the
    // first resolved pose is collision-compressed rather than startup-smoothed.
    bool wallPresent = true;
    rig.solidAt = [&wallPresent](const glm::ivec3& c) {
        return wallPresent && c.z <= 5;
    };
    rig.update(cam, target, 90.0f, 0.0f, 0.1f);
    const float compressed = rig.resolvedBoomLength();
    EXPECT_LT(compressed, rig.distance);

    wallPresent = false;
    rig.update(cam, target, 90.0f, 0.0f, 0.1f);
    EXPECT_NEAR(rig.resolvedBoomLength(), compressed + 0.2f, 1e-3f);
    EXPECT_LT(rig.resolvedBoomLength(), rig.distance);

    // A large frame interval can finish the recovery at the authored boom.
    rig.update(cam, target, 90.0f, 0.0f, 2.0f);
    EXPECT_NEAR(rig.resolvedBoomLength(), rig.distance, 1e-3f);

    // Reintroducing the wall must never ease inward through solid geometry.
    wallPresent = true;
    rig.update(cam, target, 90.0f, 0.0f, 0.1f);
    EXPECT_NEAR(rig.resolvedBoomLength(), compressed, 1e-3f);
}

TEST(MmoControlsTest, ThirdPersonDefaultsToTheMmoRigAndScheme) {
    auto rig = Graphics::makeCameraRig("third_person");
    ASSERT_NE(rig, nullptr);
    EXPECT_NE(dynamic_cast<Graphics::MmoRig*>(rig.get()), nullptr) << "third_person is the WoW rig";
    EXPECT_NE(dynamic_cast<Graphics::ThirdPersonRig*>(Graphics::makeCameraRig("chase").get()), nullptr);
    EXPECT_EQ(dynamic_cast<Graphics::MmoRig*>(Graphics::makeCameraRig("chase").get()), nullptr) << "chase = the plain orbit";
    auto scheme = Input::makeControlScheme("third_person");
    ASSERT_NE(scheme, nullptr);
    EXPECT_NE(dynamic_cast<Input::MmoScheme*>(scheme.get()), nullptr);
    EXPECT_NE(dynamic_cast<Input::TankScheme*>(Input::makeControlScheme("tank").get()), nullptr) << "tank stays reachable";
    // A game.json that authors only camera.mode gets the matching scheme, not fps.
    EXPECT_EQ(Core::GameShell::defaultSchemeForRig("third_person", "fps"), "wow");
    EXPECT_EQ(Core::GameShell::defaultSchemeForRig("first_person", "fps"), "fps");
    EXPECT_EQ(Core::GameShell::defaultSchemeForRig("overhead", "fps"), "fps");
}

TEST(MmoControlsTest, GameJsonCameraKnobsConfigureTheResolvedRig) {
    Graphics::MmoRig rig;
    Core::GameShell::applyCameraRigDefinition(rig, nlohmann::json{
        {"distance", 4.0f}, {"distanceMin", 1.0f}, {"distanceMax", 6.0f},
        {"fov", 55.0f}, {"eyeHeight", 1.65f}, {"orthoScale", 12.0f},
        {"pitchClampMin", -60.0f}, {"pitchClampMax", 30.0f},
        {"zoomStep", 0.5f}, {"shoulderOffset", 0.45f},
        {"adaptiveShoulder", false}, {"shoulderTransitionSpeed", 7.0f},
        {"collisionRecoverySpeed", 9.0f},
    });
    EXPECT_FLOAT_EQ(rig.distance, 4.0f);
    EXPECT_FLOAT_EQ(rig.distanceMin, 1.0f);
    EXPECT_FLOAT_EQ(rig.distanceMax, 6.0f);
    EXPECT_FLOAT_EQ(rig.fov, 55.0f);
    EXPECT_FLOAT_EQ(rig.eyeHeight, 1.65f);
    EXPECT_FLOAT_EQ(rig.orthoScale, 12.0f);
    EXPECT_FLOAT_EQ(rig.pitchClampMin, -60.0f);
    EXPECT_FLOAT_EQ(rig.pitchClampMax, 30.0f);
    EXPECT_FLOAT_EQ(rig.zoomStep, 0.5f);
    EXPECT_FLOAT_EQ(rig.shoulderOffset, 0.45f);
    EXPECT_FALSE(rig.adaptiveShoulder);
    EXPECT_FLOAT_EQ(rig.shoulderTransitionSpeed, 7.0f);
    EXPECT_FLOAT_EQ(rig.collisionRecoverySpeed, 9.0f);
}

TEST(MmoControlsTest, TheControllerAppliesAnAuthoredRigFovToTheLiveCamera) {
    Core::GameplayCameraController ctl;
    auto rig = std::make_unique<Graphics::MmoRig>();
    rig->fov = 62.0f;
    ctl.setRig(std::move(rig));
    ctl.setScheme(std::make_unique<Input::MmoScheme>());
    Input::InputManager input;
    Graphics::Camera cam;

    ctl.update(kDt, input, nullptr, cam, false, false);
    EXPECT_FLOAT_EQ(cam.getFovYDegrees(), 62.0f);
}

TEST(MmoControlsTest, EaseYawTakesTheShortArcAndSnapsWithinAStep) {
    using C = Core::GameplayCameraController;
    EXPECT_FLOAT_EQ(C::easeYawToward(10.0f, 350.0f, 5.0f), 5.0f) << "-20 deg is the short way, not +340";
    EXPECT_FLOAT_EQ(C::easeYawToward(350.0f, 10.0f, 5.0f), 355.0f);
    EXPECT_FLOAT_EQ(C::easeYawToward(0.0f, 3.0f, 5.0f), 3.0f) << "inside one step: snap to target";
    EXPECT_FLOAT_EQ(C::easeYawToward(-170.0f, 170.0f, 10.0f), -180.0f) << "wraps through +-180";
}

// The camera follows the body: turning with A swings the InputManager yaw to sit
// behind the character's new heading (WoW keeps the camera behind you when you
// turn with the keys), and a left-drag orbit offset is walked off when moving.
TEST(MmoControlsTest, TheCameraEasesBackBehindTheBodyWhenItTurnsOrMoves) {
    auto physics = std::make_unique<Physics::PhysicsWorld>();
    Scene::AnimatedVoxelCharacter ch(physics.get(), glm::vec3(0.0f, 20.0f, 0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    Core::GameplayCameraController ctl;
    Input::InputManager input;
    Graphics::Camera cam;
    ASSERT_TRUE(ctl.setRigByName("third_person"));
    ASSERT_TRUE(ctl.setSchemeByName("wow"));
    // Body faces +z (yaw 0 rad) -> the camera "behind" it looks along +z = camera yaw 90.
    ch.setFacingYaw(0.0f);
    input.setYawPitch(-45.0f, -20.0f);   // camera parked 135 deg off the body's back
    input.injectKey(GLFW_KEY_W, 10.0f);
    for (int i = 0; i < 120; ++i) ctl.update(kDt, input, &ch, cam, /*advance=*/false, true);
    EXPECT_NEAR(input.getYaw(), 90.0f - glm::degrees(ch.getYaw()), 1.0f)
        << "two seconds of walking swings the camera behind the body";
    // Holding the LEFT button (orbit) freezes the follow.
    input.tickInjection(20.0f); input.tickInjection(20.0f);
    input.setYawPitch(-45.0f, -20.0f);
    input.injectKey(GLFW_KEY_W, 10.0f);
    input.injectMouseButton(GLFW_MOUSE_BUTTON_LEFT, 10.0f);
    for (int i = 0; i < 60; ++i) ctl.update(kDt, input, &ch, cam, false, true);
    EXPECT_NEAR(input.getYaw(), -45.0f, 1e-3f) << "an orbit drag holds the camera where the player put it";
    // Right-button steer: the body turns to the camera yaw.
    input.tickInjection(20.0f); input.tickInjection(20.0f);
    input.setYawPitch(0.0f, -20.0f);       // camera looks along +x
    input.injectMouseButton(GLFW_MOUSE_BUTTON_RIGHT, 10.0f);
    ctl.update(kDt, input, &ch, cam, false, true);
    EXPECT_NEAR(glm::degrees(ch.getYaw()), 90.0f, 1e-2f) << "body faces +x (atan2 convention: yaw 90 deg)";
}

TEST(MmoControlsTest, TheCameraFollowsExternallyDrivenPathMovement) {
    auto physics = std::make_unique<Physics::PhysicsWorld>();
    Scene::AnimatedVoxelCharacter ch(physics.get(), glm::vec3(0.0f));
    Core::GameplayCameraController ctl;
    Input::InputManager input;
    Graphics::Camera cam;
    ASSERT_TRUE(ctl.setRigByName("third_person"));
    ASSERT_TRUE(ctl.setSchemeByName("wow"));

    // The path walker owns locomotion, so the gameplay controller does not
    // drive the body. A moving body facing +Z still pulls a stale orbit back
    // toward the behind-body yaw of +90 degrees.
    ch.setFacingYaw(0.0f);
    ch.setMoveVelocity(glm::vec3(0.0f, 0.0f, 2.0f));
    input.setYawPitch(-45.0f, -12.0f);
    ctl.setFollowExternalMotion(true);
    ctl.update(0.1f, input, &ch, cam, /*advance=*/true, /*drive=*/false);
    EXPECT_NEAR(input.getYaw(), -30.0f, 0.01f);

    // A deliberate mouse orbit still wins over automatic follow.
    input.setYawPitch(-45.0f, -12.0f);
    input.injectMouseButton(GLFW_MOUSE_BUTTON_LEFT, 10.0f);
    ch.setMoveVelocity(glm::vec3(0.0f, 0.0f, 2.0f));
    ctl.update(0.1f, input, &ch, cam, /*advance=*/true, /*drive=*/false);
    EXPECT_FLOAT_EQ(input.getYaw(), -45.0f);
}

// An injected tap must be observable for the whole frame it arrives in, whatever the
// frame rate. RED before: processInput aged a 0.1 s hold by a 0.15 s frame (the town runs
// ~6 FPS on this laptop) BEFORE the scheme sampled it, so a NumLock tap never toggled
// autorun and every sub-frame harness tap was silently lost.
TEST(MmoControlsTest, AnInjectedTapSurvivesTheFrameItArrivesIn) {
    Input::InputManager input;
    input.injectKey(GLFW_KEY_NUM_LOCK, 0.1f);
    input.tickInjection(0.15f);                       // the arrival frame ages it first...
    EXPECT_TRUE(input.isActionPressed("ToggleAutorun")) << "...but it is still seen this frame";
    input.tickInjection(0.15f);
    EXPECT_FALSE(input.isActionPressed("ToggleAutorun")) << "released the frame after";
    input.injectMouseButton(GLFW_MOUSE_BUTTON_RIGHT, 0.1f);
    input.tickInjection(0.15f);
    EXPECT_TRUE(input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT));
    input.tickInjection(0.15f);
    EXPECT_FALSE(input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT));
}

// G-123: in turn-based combat the character is not driven, yet a drag must still orbit
// the tactical camera - the host says when (combat yes, dialogue no). RED before: the
// MMO capture rule required driveCharacter, so no drag ever integrated in combat.
TEST(MmoControlsTest, ADragOrbitsWhileNotDrivingOnlyWhenTheHostAllowsIt) {
    Core::GameplayCameraController ctl;
    Input::InputManager input;
    Graphics::Camera cam;
    ASSERT_TRUE(ctl.setRigByName("tactical"));
    ASSERT_TRUE(ctl.setSchemeByName("wow"));
    input.injectMouseButton(GLFW_MOUSE_BUTTON_RIGHT, 10.0f);
    ctl.update(kDt, input, nullptr, cam, true, /*drive=*/false);
    EXPECT_FALSE(input.isMouseCaptured()) << "default: a drag while not driving is ignored (dialogue)";
    ctl.setLookWhileNotDriving(true);          // the host: combat
    ctl.update(kDt, input, nullptr, cam, true, false);
    EXPECT_TRUE(input.isMouseCaptured()) << "combat: the drag captures and orbits";
    const float yaw0 = input.getYaw();
    input.handleMouseMove(100.0, 300.0);       // latch
    input.handleMouseMove(160.0, 300.0);       // drag right
    EXPECT_NE(input.getYaw(), yaw0) << "the drag turned the view";
    ctl.setLookWhileNotDriving(false);
    ctl.update(kDt, input, nullptr, cam, true, false);
    EXPECT_FALSE(input.isMouseCaptured());
}

// G-118 (manual review 2026-09-16: "side stepping while moving forward plays the forward
// animation which looks weird"). The rig has no diagonal-run clip; the drawn body is
// angled toward the movement direction while running + strafing (WoW does the same),
// and the logical facing is untouched. Pure strafes and walks keep their own clips.
TEST(MmoControlsTest, RunStrafeLeansTheDrawnBodyNotTheLogicalFacing) {
    using C = Scene::AnimatedVoxelCharacter;
    EXPECT_FLOAT_EQ(C::strafeLeanFor(-1.0f, 0.0f), 0.0f) << "plain run: no lean";
    EXPECT_FLOAT_EQ(C::strafeLeanFor(0.0f, 1.0f), 0.0f) << "pure strafe has its own clip";
    EXPECT_FLOAT_EQ(C::strafeLeanFor(-0.45f, 0.45f), 0.0f) << "walk + strafe has WalkStrafe clips";
    EXPECT_NEAR(C::strafeLeanFor(-1.0f, 1.0f), -C::kStrafeLeanMax, 1e-5f) << "run + right strafe: 45 deg toward the body's right (-yaw)";
    EXPECT_NEAR(C::strafeLeanFor(-1.0f, -1.0f), C::kStrafeLeanMax, 1e-5f) << "run + left strafe: 45 deg toward the left (+yaw)";
    EXPECT_NEAR(C::strafeLeanFor(-1.0f, 0.5f), -std::atan2(0.5f, 1.0f), 1e-5f) << "partial strafe: proportional";
    auto physics = std::make_unique<Physics::PhysicsWorld>();
    Scene::AnimatedVoxelCharacter ch(physics.get(), glm::vec3(0.0f, 20.0f, 0.0f));
    ASSERT_TRUE(ch.loadModel("resources/animated_characters/humanoid.anim"));
    ch.setFacingYaw(0.0f);
    EXPECT_FLOAT_EQ(ch.getDrawYaw(), ch.getYaw()) << "no input: drawn = logical";
}


// Feedback 2026-12-16: third person + FPS scheme, A moved the character RIGHT and D moved it LEFT. The camera-relative
// move must put D on the camera's right = cross(cameraForward, +Y) in this right-handed, Y-up world.
TEST(CameraRelativeMove, DStrafesToTheCamerasRightAndWWalksAhead) {
    using C = Phyxel::Core::GameplayCameraController;
    auto expectNear = [](glm::vec2 got, glm::vec2 want, const char* what) {
        EXPECT_NEAR(got.x, want.x, 1e-5f) << what;
        EXPECT_NEAR(got.y, want.y, 1e-5f) << what;
    };
    // Looking down -Z (yaw -90): right is +X.
    expectNear(C::cameraRelativeMove(-1.0f, 0.0f, -90.0f), {0.0f, -1.0f}, "W looking -Z");
    expectNear(C::cameraRelativeMove(0.0f, 1.0f, -90.0f), {1.0f, 0.0f}, "D looking -Z");
    expectNear(C::cameraRelativeMove(0.0f, -1.0f, -90.0f), {-1.0f, 0.0f}, "A looking -Z");
    // Looking down +X (yaw 0): right is +Z.
    expectNear(C::cameraRelativeMove(-1.0f, 0.0f, 0.0f), {1.0f, 0.0f}, "W looking +X");
    expectNear(C::cameraRelativeMove(0.0f, 1.0f, 0.0f), {0.0f, 1.0f}, "D looking +X");
    // Every yaw: right == cross(forward, up).
    for (float yaw = -180.0f; yaw <= 180.0f; yaw += 15.0f) {
        const glm::vec2 f = C::cameraRelativeMove(-1.0f, 0.0f, yaw), r = C::cameraRelativeMove(0.0f, 1.0f, yaw);
        const glm::vec3 cr = glm::cross(glm::vec3(f.x, 0.0f, f.y), glm::vec3(0.0f, 1.0f, 0.0f));
        EXPECT_NEAR(r.x, cr.x, 1e-5f) << "yaw " << yaw;
        EXPECT_NEAR(r.y, cr.z, 1e-5f) << "yaw " << yaw;
    }
}

// Feedback 2026-12-16 (EndarSpire2): in a confined 1/8 m interior the chase camera sat inside the wall. The boom now
// collides against the world's 1/8 m voxels (GameShell::wireCameraCollision, called by the editor AND the standalone),
// so a one-voxel-thick wall stops it at the wall's face; game.json can turn collision off and set its padding.
TEST(MmoControlsTest, TheBoomStopsAtAThinOneEighthMetreWall) {
    Graphics::MmoRig rig;
    // One voxel thick: world z in [5.0, 5.125), as 1/8 m cells z == 40.
    rig.solidAt = [](const glm::ivec3& v) { return v.z == 40 && v.y >= 0 && v.y < 48 && v.x >= -80 && v.x < 80; };
    rig.solidCellSize = 0.125f;
    rig.distance = 8.0f;
    rig.eyeHeight = 1.0f;
    Graphics::Camera cam;
    const glm::vec3 target{0.5f, 0.0f, 7.5f};
    rig.update(cam, target, 90.0f, 0.0f, kDt);   // looking +z: the boom runs back through the wall
    EXPECT_NEAR(cam.getPosition().z, 5.125f + rig.collisionPadding, 0.02f) << "stops at the thin wall's face";

    rig.collisionEnabled = false;
    rig.update(cam, target, 90.0f, 0.0f, kDt);
    EXPECT_NEAR(cam.getPosition().z, 7.5f - 8.0f, 1e-3f) << "collision off: the full boom";
}

TEST(MmoControlsTest, GameJsonCameraCollisionKnobs) {
    Graphics::MmoRig rig;
    Core::GameShell::applyCameraRigDefinition(rig, nlohmann::json{{"collision", false}, {"collisionRadius", 0.6f}});
    EXPECT_FALSE(rig.collisionEnabled);
    EXPECT_FLOAT_EQ(rig.collisionPadding, 0.6f);
    Core::GameShell::applyCameraRigDefinition(rig, nlohmann::json{{"collision", true}, {"collisionPadding", 9.0f}});
    EXPECT_TRUE(rig.collisionEnabled);
    EXPECT_FLOAT_EQ(rig.collisionPadding, 2.0f) << "padding is clamped to 0..2 m";

    // No world: the host's wiring leaves the rig without collision instead of a dangling query.
    rig.solidAt = [](const glm::ivec3&) { return true; };
    Core::GameShell::wireCameraCollision(rig, nullptr);
    EXPECT_FALSE(static_cast<bool>(rig.solidAt));
    EXPECT_TRUE(Core::GameShell::cameraRigMatchesMode(rig, "third_person"));
    EXPECT_FALSE(Core::GameShell::cameraRigMatchesMode(rig, "chase"));
}

// Feedback 2026-12-18 (EndarSpire2): a CENTRED third-person camera behind a column was squeezed to ~1.3 m with the
// player filling the view, and adaptiveShoulder did nothing (it only acts on an authored shoulder offset).
// camera.compressedShoulder slides a squeezed centred boom sideways to the clear side; 0 keeps the old behaviour.
TEST(MmoControlsTest, CompressedShoulderSlidesASqueezedCentredBoomToTheClearSide) {
    // a 1 m column right behind the player: target z 7.5 looking +z (yaw 90), so the boom runs toward -z
    auto column = [](const glm::ivec3& c) { return c.x == 0 && c.z == 5 && c.y >= 0 && c.y <= 5; };
    const glm::vec3 target{0.5f, 0.0f, 7.5f};
    Graphics::Camera cam;

    Graphics::MmoRig off;
    off.distance = 4.0f; off.eyeHeight = 1.0f; off.solidAt = column;
    off.update(cam, target, 90.0f, 0.0f, kDt);
    const float squeezed = 7.5f - cam.getPosition().z;
    EXPECT_LT(squeezed, 1.5f) << "the column squeezes the centred boom";
    EXPECT_NEAR(cam.getPosition().x, 0.5f, 1e-3f) << "compressedShoulder 0: unchanged, centred";

    Graphics::MmoRig on;
    on.distance = 4.0f; on.eyeHeight = 1.0f; on.solidAt = column;
    on.compressedShoulder = 1.5f;   // wide enough for the head-to-camera line to pass the 1 m column (x 0..1)
    on.shoulderTransitionSpeed = 1000.0f;
    on.update(cam, target, 90.0f, 0.0f, kDt);
    EXPECT_NEAR(std::fabs(on.resolvedShoulderOffset()), 1.5f, 1e-3f) << "slid to a clear side";
    EXPECT_GT(std::fabs(cam.getPosition().x - 0.5f), 1.0f) << "the camera itself moved sideways";
    EXPECT_GT(7.5f - cam.getPosition().z, 3.5f) << "and got the boom back";
    // The line from the camera to the head stays clear of the column (the player is never hidden behind it).
    const glm::vec3 head = target + glm::vec3(0.0f, on.eyeHeight, 0.0f);
    for (int i = 0; i <= 100; ++i) {
        const glm::vec3 p = glm::mix(head, cam.getPosition(), float(i) / 100.0f);
        EXPECT_FALSE(column(glm::ivec3(glm::floor(p)))) << "sight line blocked at step " << i;
    }
    // A slide too small to see past the column does nothing (the fade handles that case).
    Graphics::MmoRig small;
    small.distance = 4.0f; small.eyeHeight = 1.0f; small.solidAt = column;
    small.compressedShoulder = 0.3f;
    small.update(cam, target, 90.0f, 0.0f, kDt);
    EXPECT_NEAR(small.resolvedShoulderOffset(), 0.0f, 1e-3f);
    for (int i = 0; i < 30; ++i) {   // stays on that side frame after frame (no flip-flop between equal sides)
        const float side = on.resolvedShoulderOffset();
        on.update(cam, target, 90.0f, 0.0f, kDt);
        EXPECT_EQ(on.resolvedShoulderOffset(), side);
    }

    // open space: never slides
    Graphics::MmoRig open;
    open.distance = 4.0f; open.eyeHeight = 1.0f; open.compressedShoulder = 1.5f;
    open.solidAt = [](const glm::ivec3&) { return false; };
    open.update(cam, target, 90.0f, 0.0f, kDt);
    EXPECT_NEAR(open.resolvedShoulderOffset(), 0.0f, 1e-3f);
    EXPECT_NEAR(cam.ownerFadeDistance(), 0.85f, 1e-6f) << "the default fade distance reaches the camera";

    // the fade distance is authored and travels with the camera to the renderer
    Graphics::MmoRig cfg;
    Core::GameShell::applyCameraRigDefinition(cfg, nlohmann::json{{"compressedShoulder", 0.8f}, {"ownerFadeDistance", 1.6f}});
    EXPECT_FLOAT_EQ(cfg.compressedShoulder, 0.8f);
    EXPECT_FLOAT_EQ(cfg.ownerFadeDistance, 1.6f);
    cfg.update(cam, target, 90.0f, 0.0f, kDt);
    EXPECT_FLOAT_EQ(cam.ownerFadeDistance(), 1.6f);
    // and a short boom now partly fades the player (it was fully opaque with the 0.85 m default)
    const Utils::BodyCapsule body{glm::vec3(0.0f, -1.0f, 1.6f), 1.8f, 0.55f};   // ~1.05 m clear of the body
    EXPECT_EQ(Utils::cameraOwnerOpacity(glm::vec3(0.0f), body, 0.05f, 0.85f), 1.0f);
    EXPECT_LT(Utils::cameraOwnerOpacity(glm::vec3(0.0f), body, 0.05f, 1.6f), 1.0f);
}

// Feedback 2026-12-21 (EndarSpire2): in a narrow corridor the compressed boom left a large translucent player in
// the view. ownerHideDistance is the clear distance at which the player is not drawn at all.
TEST(MmoControls, OwnerHideDistanceDropsThePlayerOnACompressedBoom) {
    Graphics::Camera cam;
    Graphics::MmoRig cfg;
    EXPECT_FLOAT_EQ(cfg.ownerHideDistance, 0.05f) << "default: hidden only at the body, as before";
    Core::GameShell::applyCameraRigDefinition(
        cfg, nlohmann::json{{"ownerFadeDistance", 2.75f}, {"ownerHideDistance", 1.3f}});
    EXPECT_FLOAT_EQ(cfg.ownerHideDistance, 1.3f);
    cfg.update(cam, glm::vec3(0.0f), 90.0f, 0.0f, 1.0f / 60.0f);
    EXPECT_FLOAT_EQ(cam.ownerHideDistance(), 1.3f) << "the hide distance must reach the renderer";
    const Utils::BodyCapsule body{glm::vec3(0.0f, -1.0f, 1.6f), 1.8f, 0.55f};   // ~1.05 m clear of the body
    EXPECT_GT(Utils::cameraOwnerOpacity(glm::vec3(0.0f), body, 0.05f, 2.75f), 0.0f) << "default: still drawn";
    EXPECT_EQ(Utils::cameraOwnerOpacity(glm::vec3(0.0f), body, cam.ownerHideDistance(), cam.ownerFadeDistance()), 0.0f);
    // clamped: a hide distance past the fade distance is the fade distance
    Graphics::MmoRig odd;
    Core::GameShell::applyCameraRigDefinition(odd, nlohmann::json{{"ownerFadeDistance", 1.0f}, {"ownerHideDistance", 4.0f}});
    EXPECT_FLOAT_EQ(odd.ownerHideDistance, 1.0f);
}

// Tank is "tank / chase": the camera must ease back behind the body while it moves or turns (feedback
// 2026-12-30 EndarSpire2: the camera kept its spawn yaw, so W walked the body - which faced elsewhere -
// toward the camera). RMB is the tank orbit hold, so no follow while it is down.
TEST(MmoControlsTest, TankChasesTheBodyUnlessTheRightButtonOrbits) {
    Input::InputManager input;
    Input::TankScheme tank;
    input.injectKey(GLFW_KEY_W, 10.0f);
    EXPECT_TRUE(tank.sample(input, kDt).followWhenMoving) << "no button held: the camera chases the body";
    input.injectMouseButton(GLFW_MOUSE_BUTTON_RIGHT, 10.0f);
    EXPECT_FALSE(tank.sample(input, kDt).followWhenMoving) << "RMB orbits: the camera holds the view";
}

// EndarSpire2 2026-12-30: settings bound R only to StrafeRight, but the tank scheme read R raw as Dodge.
// Saved bindings now win their key; a default action whose key a saved binding takes stays unbound.
TEST(SavedKeybindingsTest, ASavedKeyWinsOverADefaultActionOnTheSameKey) {
    Input::InputManager input;
    Input::TankScheme tank;
    const auto dropped = input.applyKeybindings({{"StrafeLeft", {GLFW_KEY_Q, 0}}, {"StrafeRight", {GLFW_KEY_R, 0}}});
    EXPECT_NE(std::find(dropped.begin(), dropped.end(), "Dodge"), dropped.end()) << "Dodge lost R to the saved StrafeRight";
    input.injectKey(GLFW_KEY_R, 10.0f);
    auto in = tank.sample(input, kDt);
    EXPECT_FALSE(in.dodge) << "R is StrafeRight now, never Dodge";
    EXPECT_GT(in.strafe, 0.0f) << "R strafes right";
    input.tickInjection(20.0f); input.tickInjection(20.0f);
    input.injectKey(GLFW_KEY_Q, 10.0f);
    in = tank.sample(input, kDt);
    EXPECT_LT(in.strafe, 0.0f) << "Q strafes left";
}

TEST(SavedKeybindingsTest, WithNoSavedBindingsRDodgesAndEStaysInteract) {
    Input::InputManager input;
    Input::TankScheme tank;
    input.applyKeybindings({});
    input.injectKey(GLFW_KEY_R, 10.0f);
    EXPECT_TRUE(tank.sample(input, kDt).dodge) << "default Dodge = R";
    input.tickInjection(20.0f); input.tickInjection(20.0f);
    input.injectKey(GLFW_KEY_E, 10.0f);
    EXPECT_FLOAT_EQ(tank.sample(input, kDt).strafe, 0.0f) << "the stock E is Interact, not a strafe, in the tank scheme";
}
