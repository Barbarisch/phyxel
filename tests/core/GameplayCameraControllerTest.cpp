#include <gtest/gtest.h>
#include <GLFW/glfw3.h>

#include "core/GameplayCameraController.h"
#include "graphics/Camera.h"
#include "input/InputManager.h"

using namespace Phyxel;

// Pins the fix for the post-combat "camera under the floor looking up" defect.
//
// Root cause (found 2026-08-19): with an always-on-look scheme (fps), the
// controller set InputManager::mouseCaptured(true) every driving frame but
// NEVER cleared it when driveCharacter went false (turn-based combat, dialogue).
// The host frees the OS cursor for click-targeting — but that is WindowManager
// state; InputManager::mouseCaptured is a separate flag, so every mouse move
// made to click an enemy kept integrating into yaw/pitch until pitch pinned at
// the +89 clamp. Restoring the exploration rig then framed the camera from
// under the floor. The scaffold masked it with a yaw/pitch snapshot/restore;
// the real fix makes capture symmetric: setMouseCaptured(driveCharacter).
//
// All three tests run headless: InputManager has no GLFW window (key/button
// queries return false before touching GLFW/ImGui), handleMouseMove is the
// public entry the real cursor callback uses, and the rig math is pure.

namespace {

// One captured mouse sweep: establish the cursor position, then move it.
// (First move after capture only latches lastX/lastY via firstMouse.)
void sweep(Input::InputManager& input, double x0, double y0, double x1, double y1) {
    input.handleMouseMove(x0, y0);
    input.handleMouseMove(x1, y1);
}

struct Rig {
    Core::GameplayCameraController ctl;
    Input::InputManager input;
    Graphics::Camera cam;
    Rig() {
        EXPECT_TRUE(ctl.setRigByName("third_person"));
        EXPECT_TRUE(ctl.setSchemeByName("fps"));   // wantsAlwaysOnLook
    }
    void frame(bool drive) { ctl.update(1.0f / 60.0f, input, nullptr, cam, true, drive); }
};

} // namespace

TEST(GameplayCameraControllerTest, LookIntegratesWhileDriving) {
    Rig r;
    r.frame(true);
    ASSERT_TRUE(r.input.isMouseCaptured());

    const float before = r.input.getPitch();
    sweep(r.input, 100.0, 400.0, 100.0, 300.0);   // mouse up 100px
    EXPECT_NE(r.input.getPitch(), before) << "sanity: captured look must integrate";
}

TEST(GameplayCameraControllerTest, LookFrozenWhileNotDriving) {
    Rig r;
    r.frame(true);                                 // exploration: capture on
    ASSERT_TRUE(r.input.isMouseCaptured());

    r.frame(false);                                // combat/dialogue: cursor freed
    EXPECT_FALSE(r.input.isMouseCaptured())
        << "capture must release when the controller stops driving";

    const float yawBefore = r.input.getYaw();
    const float pitchBefore = r.input.getPitch();
    // The click-targeting sweeps that scrambled pitch to +89 in the field:
    sweep(r.input, 640.0, 700.0, 640.0, 100.0);
    sweep(r.input, 100.0, 650.0, 1200.0, 80.0);
    EXPECT_FLOAT_EQ(r.input.getPitch(), pitchBefore)
        << "free-cursor mouse movement must NOT integrate into look";
    EXPECT_FLOAT_EQ(r.input.getYaw(), yawBefore);
}

TEST(GameplayCameraControllerTest, CaptureRestoredWhenDrivingResumes) {
    Rig r;
    r.frame(true);
    r.frame(false);
    // Cursor parked somewhere far away during the tactical phase.
    r.input.handleMouseMove(1200.0, 80.0);

    r.frame(true);                                 // combat over
    ASSERT_TRUE(r.input.isMouseCaptured());

    // firstMouse re-latch: the first move after re-capture must only establish
    // the cursor position, not integrate the parked-position jump.
    const float pitchBefore = r.input.getPitch();
    r.input.handleMouseMove(300.0, 600.0);         // big jump from (1200,80)
    EXPECT_FLOAT_EQ(r.input.getPitch(), pitchBefore)
        << "re-capture must not integrate the cursor-park jump";

    // ...and the NEXT move integrates normally again.
    r.input.handleMouseMove(300.0, 500.0);
    EXPECT_NE(r.input.getPitch(), pitchBefore);
}

TEST(GameplayCameraControllerTest, ProjectionCanBeRestoredAfterDetachedOverride) {
    Rig r;
    r.ctl.rig()->fov = 50.0f;
    r.frame(true);
    ASSERT_FLOAT_EQ(r.cam.getFovYDegrees(), 50.0f);

    // A cinematic/test camera temporarily owns the live projection.
    r.cam.setZoom(55.0f);
    r.frame(true);
    ASSERT_FLOAT_EQ(r.cam.getFovYDegrees(), 55.0f)
        << "ordinary settings overrides remain live while the rig is attached";

    // Handing camera ownership back to the rig must restore authored FOV even
    // though neither the rig pointer nor its fov value changed.
    r.ctl.invalidateAppliedFov();
    r.frame(true);
    EXPECT_FLOAT_EQ(r.cam.getFovYDegrees(), 50.0f);
}

TEST(GameplayCameraControllerTest, CompositionBiasIsFrameLocalAndKeepsManualRigDistance) {
    Rig r;
    auto* mmo = dynamic_cast<Graphics::MmoRig*>(r.ctl.rig());
    ASSERT_NE(mmo, nullptr);
    mmo->distance = 8.0f;
    r.ctl.setCompositionResolver([](const glm::vec3&, float distance,
                                    float yaw, float pitch) {
        Core::GameplayCameraController::CompositionSample sample;
        sample.active = true;
        sample.id = "corridor";
        sample.weight = 1.0f;
        sample.distance = distance * 0.5f;
        sample.yaw = yaw + 10.0f;
        sample.pitch = pitch - 5.0f;
        return sample;
    });
    r.frame(true);
    EXPECT_EQ(r.ctl.activeComposition().id, "corridor");
    EXPECT_FLOAT_EQ(mmo->distance, 8.0f)
        << "volume bias must not overwrite wheel/manual distance";
    EXPECT_NEAR(glm::length(r.cam.getPosition() - glm::vec3(0.0f, mmo->eyeHeight, 0.0f)),
                4.0f, 0.01f);

    r.ctl.setCompositionResolver({});
    r.cam.setPosition(glm::vec3(0.0f));
    r.frame(true);
    EXPECT_FALSE(r.ctl.activeComposition().active);
    EXPECT_NEAR(glm::length(r.cam.getPosition() - glm::vec3(0.0f, mmo->eyeHeight, 0.0f)),
                8.0f, 0.01f);
}

// ============================================================================
// G-150: a UI DRAG owns the mouse button, so it must not also orbit the camera.
// User feedback: "when dragging an icon around it [shouldn't] also move the camera".
// With an MMO scheme either button held IS the look gesture, which is why a drag
// across the screen spun the view.
// ============================================================================

TEST(GameplayCameraControllerTest, AUiDragDoesNotAlsoOrbitTheCamera) {
    Rig r;
    ASSERT_TRUE(r.ctl.setSchemeByName("mmo"));   // leftButtonLooks: a held button = look

    // CONTROL FIRST: the same gesture, with the UI not dragging, MUST orbit. Without
    // this, "pitch unchanged" would also pass for a rig that never looks at all.
    // injectMouseButton, not handleMouseButton: the GLFW callback path asks ImGui whether
    // it wants the event, and there is no ImGui context in a unit test.
    r.input.injectMouseButton(GLFW_MOUSE_BUTTON_LEFT, 60.0f);
    r.frame(true);
    ASSERT_TRUE(r.input.isMouseCaptured()) << "sanity: a held button is the mmo look drag";
    const float pitch0 = r.input.getPitch();
    sweep(r.input, 100.0, 400.0, 100.0, 300.0);
    ASSERT_NE(r.input.getPitch(), pitch0) << "sanity: that gesture orbits when the UI is idle";

    // Now the UI takes the button for a drag.
    r.ctl.setLookSuppressed(true);
    r.frame(true);
    EXPECT_FALSE(r.input.isMouseCaptured()) << "the drag owns the button, not the camera";
    const float pitch1 = r.input.getPitch();
    const float yaw1   = r.input.getYaw();
    sweep(r.input, 100.0, 300.0, 100.0, 150.0);   // a big drag across the screen
    sweep(r.input, 100.0, 150.0, 600.0, 150.0);
    EXPECT_FLOAT_EQ(r.input.getPitch(), pitch1) << "pitch moved while dragging";
    EXPECT_FLOAT_EQ(r.input.getYaw(), yaw1)     << "yaw moved while dragging";

    // Releasing the drag hands the camera back - suppression must not latch.
    r.ctl.setLookSuppressed(false);
    r.frame(true);
    EXPECT_TRUE(r.input.isMouseCaptured()) << "look must come back after the drop";
}

// Feedback 2026-12-20 (EndarSpire2): in the editor, a project whose camera uses an always-on-look scheme (fps)
// captured the mouse on the first driving frame, so the pointer merely crossing the editor window turned the
// game camera. A host can ask that always-on look wait for an explicit engage (a click into the viewport) and
// release on disengage (Esc, focus lost). Standalone games do not set it and keep capturing at once.
TEST(GameplayCameraControllerTest, AlwaysOnLookCanWaitForAnExplicitEngage) {
    Rig r;
    r.ctl.setAlwaysOnLookNeedsEngage(true);
    r.frame(true);
    EXPECT_FALSE(r.input.isMouseCaptured()) << "no capture before the viewport is engaged";
    const float yaw0 = r.input.getYaw(), pitch0 = r.input.getPitch();
    sweep(r.input, 100.0, 400.0, 700.0, 100.0);    // the pointer crossing the window
    EXPECT_FLOAT_EQ(r.input.getYaw(), yaw0);
    EXPECT_FLOAT_EQ(r.input.getPitch(), pitch0);

    r.ctl.setLookEngaged(true);                    // clicked into the viewport
    r.frame(true);
    ASSERT_TRUE(r.input.isMouseCaptured());
    sweep(r.input, 100.0, 400.0, 100.0, 300.0);
    EXPECT_NE(r.input.getPitch(), pitch0) << "engaged look integrates normally";

    r.ctl.setLookEngaged(false);                   // Esc / focus lost
    r.frame(true);
    EXPECT_FALSE(r.input.isMouseCaptured());

    // Default (standalone): capture at once, as before.
    Rig s;
    s.frame(true);
    EXPECT_TRUE(s.input.isMouseCaptured());
}

// Feedback 2026-12-20 (skytest): the editor's engage rule. Hover never engages; only a NEW press over the viewport
// does; a press that started elsewhere (dragged in) does not; Esc and focus loss always release.
TEST(GameplayCameraControllerTest, EditorLookEngagesOnlyOnAFreshPressOverTheViewport) {
    using C = Phyxel::Core::GameplayCameraController;
    // hover, no button: stays off
    EXPECT_FALSE(C::editorLookEngaged(false, false, false, true, true, false));
    // fresh press over the viewport: on
    EXPECT_TRUE(C::editorLookEngaged(false, true, false, true, true, false));
    // fresh press over an editor panel: off
    EXPECT_FALSE(C::editorLookEngaged(false, true, false, false, true, false));
    // a button held from a press elsewhere, dragged over the viewport: off
    EXPECT_FALSE(C::editorLookEngaged(false, true, true, true, true, false));
    // once on, it holds through motion with no button
    EXPECT_TRUE(C::editorLookEngaged(true, false, false, false, true, false));
    // Esc releases, focus loss releases, even with a button held
    EXPECT_FALSE(C::editorLookEngaged(true, true, true, true, true, true));
    EXPECT_FALSE(C::editorLookEngaged(true, false, false, true, false, false));
    // and a press in the same frame as Esc does not re-engage
    EXPECT_FALSE(C::editorLookEngaged(false, true, false, true, true, true));
}
