#pragma once

#include "graphics/Camera.h"
#include "graphics/CameraRig.h"
#include "input/InputManager.h"
#include "input/ControlScheme.h"
#include "scene/AnimatedVoxelCharacter.h"

#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <string>

namespace Phyxel {
namespace Core {

// The single shared driver for gameplay camera + character control. A host (the
// editor OR a standalone game) picks a CameraRig + ControlScheme and calls
// update() once per frame; this replaces the hand-wired input->character->camera
// loops that used to be copied (and diverge) between hosts. See
// docs/CameraControlSystem.md.
//
// Rig and scheme are hot-swappable on any frame (safe — they hold no per-frame
// state that must persist). Look angles flow from the mouse-driven InputManager
// through the scheme, so look stays single-source.
class GameplayCameraController {
public:
    struct CompositionSample {
        bool active = false;
        std::string id;
        float weight = 0.0f;
        float distance = 0.0f;
        float yaw = 0.0f;
        float pitch = 0.0f;
    };
    using CompositionResolver = std::function<CompositionSample(
        const glm::vec3&, float, float, float)>;

    void setCompositionResolver(CompositionResolver resolver) {
        compositionResolver_ = std::move(resolver);
        activeComposition_ = {};
    }
    const CompositionSample& activeComposition() const { return activeComposition_; }
    void setRig(std::unique_ptr<Graphics::CameraRig> rig)        {
        rig_ = std::move(rig);
        rigName_.clear();
        fovRig_ = nullptr;
    }
    void setScheme(std::unique_ptr<Input::ControlScheme> scheme) { scheme_ = std::move(scheme); schemeName_.clear(); }
    Graphics::CameraRig*  rig()    const { return rig_.get(); }
    Input::ControlScheme* scheme() const { return scheme_.get(); }
    bool ready() const { return rig_ && scheme_; }

    // Name-based switching (live-safe on any frame). Returns false and leaves the
    // current rig/scheme in place if the name is unknown. The name is remembered
    // so hosts (editor panel, MCP) can show and diff the active selection.
    bool setRigByName(const std::string& name) {
        auto r = Graphics::makeCameraRig(name);
        if (!r) return false;
        rig_ = std::move(r);
        rigName_ = name;
        fovRig_ = nullptr;
        return true;
    }
    bool setSchemeByName(const std::string& name) {
        auto s = Input::makeControlScheme(name);
        if (!s) return false;
        scheme_ = std::move(s);
        schemeName_ = name;
        return true;
    }
    const std::string& rigName() const { return rigName_; }
    /// Reapply the active rig's projection on the next update. Hosts call this
    /// after a detached/cinematic camera temporarily overrides Camera::zoom.
    void invalidateAppliedFov() { fovRig_ = nullptr; }
    /// G-123: let a mouse-button DRAG turn the view while the character is not driven
    /// (turn-based combat: the tactical camera should still orbit). Drag-gated look is
    /// safe there - nothing integrates unless a button is held - unlike the always-on
    /// fps look this flag never touches. The host sets it (combat yes, dialogue no).
    void setLookWhileNotDriving(bool v) { lookWhileNotDriving_ = v; }
    bool lookWhileNotDriving() const { return lookWhileNotDriving_; }

    /// G-150: the UI is holding the mouse button for a DRAG, so it is not a look drag.
    /// With an MMO scheme either button held IS the look gesture, so dragging a spell
    /// icon across the screen also orbited the camera. The button belongs to whichever
    /// gesture claimed it first; while the UI owns it, look is off. The host sets this
    /// each frame from UISystem::dragActive().
    void setLookSuppressed(bool v) { lookSuppressed_ = v; }
    /// Space is combat time control (tactical pause / End Turn) while a fight runs: the Jump action must not also
    /// fire (EndarSpire2 2027-01-01: resuming the pause jumped the player 2.5 m, through a 1/8 m ceiling, onto the
    /// roof). The edge is still tracked, so a key held across the switch does not jump when it ends.
    void setJumpSuppressed(bool v) { jumpSuppressed_ = v; }
    /// Feedback 2026-12-20: an editor host asks always-on look (fps) to wait for an explicit engage (a click into
    /// the viewport) instead of capturing on the first driving frame; setLookEngaged(false) releases it (Esc,
    /// focus lost). Standalone games leave it off and capture at once.
    void setAlwaysOnLookNeedsEngage(bool v) { alwaysOnNeedsEngage_ = v; }
    bool alwaysOnLookNeedsEngage() const { return alwaysOnNeedsEngage_; }
    void setLookEngaged(bool v) { lookEngaged_ = v; }
    /// The editor host's engage rule for always-on look: a NEW press of a real mouse button while the pointer is over
    /// the viewport engages; Esc or the window losing focus releases; otherwise it holds. (The host locks the cursor
    /// while engaged, so an engaged look never follows a free pointer around the window.)
    static bool editorLookEngaged(bool wasEngaged, bool buttonDown, bool buttonWasDown, bool viewportHovered,
                                  bool windowFocused, bool escapePressed) {
        if (!windowFocused || escapePressed) return false;
        if (wasEngaged) return true;
        return buttonDown && !buttonWasDown && viewportHovered;
    }
    bool lookEngaged() const { return lookEngaged_; }
    bool lookSuppressed() const { return lookSuppressed_; }
    /// A target/action queue owns attack input while ordinary locomotion and
    /// camera steering remain under this controller.
    void setAttackSuppressed(bool v) { attackSuppressed_ = v; }
    /// A path walker / scripted locomotion owns the body while the gameplay
    /// controller only frames it. MMO follow must still ease behind the body's
    /// live facing, otherwise click-to-move leaves a stale side-on camera.
    void setFollowExternalMotion(bool v) { followExternalMotion_ = v; }
    bool followExternalMotion() const { return followExternalMotion_; }
    const std::string& schemeName() const { return schemeName_; }

    // Sample input -> drive character -> frame the camera. `character` may be null
    // (camera-only); `dt` is the frame delta in seconds.
    //
    // advanceCharacter: when true (default) the controller calls character->update(dt)
    // itself. Hosts that already advance the character elsewhere (e.g. the editor's
    // entity loop) pass false so it isn't double-updated; the control inputs set here
    // then apply on that host's next character update.
    //
    // driveCharacter: when false, the scheme's control intent is NOT applied to the
    // character (no WASD/jump/attack/facing) but the character still advances and
    // the rig still frames it — for turn-based combat, where the TurnActor owns
    // movement and the camera becomes a tactical observer (BG3-style).
    void update(float dt, Input::InputManager& input,
                Scene::AnimatedVoxelCharacter* character, Graphics::Camera& camera,
                bool advanceCharacter = true, bool driveCharacter = true) {
        if (!rig_ || !scheme_) return;

        // Capture is SYMMETRIC with driving. Setting it only on driveCharacter
        // frames (and never clearing) left mouseCaptured latched through
        // turn-based combat and dialogue — the host frees the OS cursor for
        // click-targeting, but that is WindowManager state, so every mouse move
        // made to click an enemy kept integrating into InputManager yaw/pitch
        // until pitch pinned at its +-89 clamp ("camera under the floor" after
        // combat). setMouseCaptured re-latches firstMouse on the false->true
        // edge, so re-capturing after combat does not integrate the cursor-park
        // jump. Pinned by GameplayCameraControllerTest.
        // G-150: a UI drag owns the button; nothing may integrate into yaw/pitch while
        // it does. Checked FIRST so it beats both look models.
        if (lookSuppressed_) input.setMouseCaptured(false);
        else if (scheme_->wantsAlwaysOnLook())
            input.setMouseCaptured(driveCharacter && (!alwaysOnNeedsEngage_ || lookEngaged_));
        // MMO schemes: EITHER mouse button held = a look drag (left orbits, right
        // steers). Symmetric with driving for the same reason as above.
        else if (scheme_->leftButtonLooks())
            input.setMouseCaptured((driveCharacter || lookWhileNotDriving_) &&
                                   (input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT) ||
                                    input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT)));

        Input::ControlIntent in = scheme_->sample(input, dt);

        if (character && driveCharacter) {
            if (in.coupleFacingToYaw && !character->isDodging()) {
                // Action-RPG locomotion (the "characters should face where they
                // walk" rule): the WASD vector is CAMERA-relative; the body
                // TURNS to the world-space move direction and walks forward
                // along it. The old camera-coupled facing made S/A/D backpedal
                // and sidestep — a character moonwalking across town. Idle
                // keeps the last facing (no camera-orbit spin); attacks snap
                // the aim to the camera below. Same face-then-drive-forward
                // pattern CharacterTurnBody uses for combat approaches.
                const float mag = std::min(1.0f, std::sqrt(in.forward * in.forward +
                                                           in.strafe * in.strafe));
                if (mag > 0.05f) {
                    const glm::vec2 move = cameraRelativeMove(in.forward, in.strafe, in.yaw);
                    character->setFacingYaw(std::atan2(move.x, move.y));
                    character->setControlInput(-mag, 0.0f, 0.0f);   // pure forward
                } else {
                    character->setControlInput(0.0f, 0.0f, 0.0f);
                }
            } else if (in.steerFacingToYaw) {
                // WoW right-button steer: the body faces the camera every frame;
                // A/D are strafes now (the scheme already remapped them).
                if (!character->isDodging())
                    character->setFacingYaw(glm::radians(90.0f - in.yaw));
                character->setControlInput(in.forward, 0.0f, in.strafe);
            } else {
                character->setControlInput(in.forward, in.turn, in.strafe);
            }
            character->setSprint(in.sprint);
            character->setCrouch(in.crouch);

            // Edge-trigger jump so holding the key doesn't re-fire every frame
            // (matches the editor's spaceWasPressed guard).
            if (in.jump) { if (!jumpHeld_ && !jumpSuppressed_) character->jump(); jumpHeld_ = true; }
            else         { jumpHeld_ = false; }

            // Attacks are edge-triggered on the MOUSE BUTTON, not on the
            // light/heavy split: in.attack (lmb && !shift) and in.heavy
            // (lmb && shift) are two faces of one press. Guarding them
            // independently let a heavy be followed by a stray light when Shift
            // was released a frame before the button (lmb && !shift briefly
            // true) — "heavy always does a light after it." Latch on the press
            // and pick light/heavy once; a held button is a single attack, and
            // the FSM buffers a fresh press mid-swing for chain links.
            const bool attackPressed = !attackSuppressed_ && (in.attack || in.heavy);
            if (attackPressed) {
                if (!attackHeld_) {
                    // Aim the swing where the player is LOOKING — facing follows
                    // movement now, so the attack edge re-couples to the camera.
                    if (in.coupleFacingToYaw && !character->isDodging())
                        character->setFacingYaw(glm::radians(90.0f - in.yaw));
                    if (in.heavy) character->heavyAttack();
                    else          character->lightAttack();
                }
                attackHeld_ = true;
            } else {
                attackHeld_ = false;
            }

            // Guard is a held stance.
            character->setBlocking(in.block);

            // Dodge is a one-shot roll in the current movement direction (neutral
            // input backsteps). Edge-trigger so a held key fires a single roll.
            if (in.dodge) { if (!dodgeHeld_) character->dodgeFromInput(); dodgeHeld_ = true; }
            else          { dodgeHeld_ = false; }

            // (Facing is handled up top now: movement direction while moving,
            // last facing while idle, camera aim on the attack edge. The old
            // per-frame camera-coupled setFacingYaw lived here.)
        }

        // Suppression EDGE: zero the latched control exactly once when driving
        // stops — setControlInput persists frame-to-frame, so a movement key
        // held at the moment combat started would otherwise keep walking the
        // character through the encounter. Once only: the TurnActor drives the
        // body through the SAME setControlInput during its turns
        // (CharacterTurnBody.h:58), so a per-frame zero would fight it.
        if (character && !driveCharacter && wasDriving_) {
            character->setControlInput(0.0f, 0.0f, 0.0f);
            character->setSprint(false);
        }
        wasDriving_ = driveCharacter;

        // Advance regardless of driveCharacter — animations and TurnActor-driven
        // motion must keep running while the tactical camera merely observes.
        if (character && advanceCharacter) character->update(dt);

        // CAMERA FOLLOW (WoW cameraSmoothStyle 4, "adjust camera only when moving"):
        // while the body moves or turns and no button holds the view, ease the
        // camera yaw back behind the body. Turning with A/D is effectively rigid
        // (the camera turns with the character); walking after a left-drag orbit
        // swings it back at a gentler rate.
        if (character && in.followWhenMoving) {
            const bool turning = driveCharacter && std::abs(in.turn) > 0.05f;
            const bool inputMoving = driveCharacter &&
                (std::abs(in.forward) > 0.05f || std::abs(in.strafe) > 0.05f);
            const glm::vec3 velocity = character->getControllerVelocity();
            const bool externalMoving = followExternalMotion_ &&
                glm::dot(glm::vec2(velocity.x, velocity.z),
                         glm::vec2(velocity.x, velocity.z)) > 0.0025f;
            const bool moving = inputMoving || externalMoving;
            if (turning || moving) {
                const float behind = 90.0f - glm::degrees(character->getYaw());
                const float rate = turning ? kFollowTurnRate : kFollowMoveRate;
                in.yaw = easeYawToward(in.yaw, behind, rate * dt);
                input.setYawPitch(in.yaw, in.pitch);
            }
        }

        const glm::vec3 target = character ? character->getCameraTrackPosition()
                                           : camera.getPosition();
        float authoredDistance = 0.0f;
        Graphics::MmoRig* mmo = dynamic_cast<Graphics::MmoRig*>(rig_.get());
        activeComposition_ = {};
        if (mmo && compositionResolver_) {
            authoredDistance = mmo->distance;
            activeComposition_ = compositionResolver_(
                target, authoredDistance, in.yaw, in.pitch);
            if (activeComposition_.active) {
                mmo->distance = glm::clamp(activeComposition_.distance,
                                           mmo->distanceMin, mmo->distanceMax);
                in.yaw = activeComposition_.yaw;
                in.pitch = activeComposition_.pitch;
            }
        }
        const float pitch = std::clamp(in.pitch, rig_->pitchClampMin, rig_->pitchClampMax);
        // CameraRig::fov is an authored runtime knob, not metadata. Apply it on
        // first use and whenever a host edits the rig. Do not overwrite the
        // camera every frame: the settings menu may deliberately override the
        // live FOV without replacing the rig.
        if (fovRig_ != rig_.get() || appliedRigFov_ != rig_->fov) {
            camera.setZoom(rig_->fov);
            fovRig_ = rig_.get();
            appliedRigFov_ = rig_->fov;
        }
        rig_->update(camera, target, in.yaw, pitch, dt);
        // A volume biases this frame's composition; wheel/manual distance
        // remains the authored base and is restored as soon as the actor exits.
        if (mmo && activeComposition_.active) mmo->distance = authoredDistance;
    }

    static constexpr float kFollowTurnRate = 720.0f;   // deg/s while A/D turn the body
    static constexpr float kFollowMoveRate = 150.0f;   // deg/s while walking after an orbit

    /// World XZ direction (x, z) of a camera-relative stick: `forward` NEGATIVE = forward (W drives forward -= 1),
    /// `strafe` positive = right, `cameraYawDeg` the InputManager yaw (-90 looks down -Z, 0 down +X).
    /// Right is the camera direction turned CLOCKWISE seen from above, cross(forward, +Y) in this right-handed,
    /// Y-up world. It used to be turned +90 deg, i.e. LEFT, so A/D strafed the wrong way in third person with the
    /// FPS scheme (feedback 2026-12-16).
    static glm::vec2 cameraRelativeMove(float forward, float strafe, float cameraYawDeg) {
        const float camYaw = glm::radians(90.0f - cameraYawDeg);   // atan2(x,z) yaw: dir(t) = (sin t, cos t)
        const glm::vec2 fwd(std::sin(camYaw), std::cos(camYaw));
        const glm::vec2 right(std::sin(camYaw - glm::half_pi<float>()), std::cos(camYaw - glm::half_pi<float>()));
        return fwd * (-forward) + right * strafe;
    }

    /// Move `yaw` toward `target` (degrees) by at most `maxStep` along the short arc.
    static float easeYawToward(float yaw, float target, float maxStep) {
        float d = std::fmod(target - yaw + 540.0f, 360.0f) - 180.0f;   // (-180, 180]
        if (std::abs(d) <= maxStep) return target;
        return yaw + (d > 0.0f ? maxStep : -maxStep);
    }

private:
    std::unique_ptr<Graphics::CameraRig>  rig_;
    std::unique_ptr<Input::ControlScheme> scheme_;
    std::string rigName_;     // last name passed to setRigByName (empty if setRig used)
    std::string schemeName_;  // last name passed to setSchemeByName
    bool jumpHeld_   = false;
    bool attackHeld_ = false;
    bool dodgeHeld_  = false;
    bool wasDriving_ = true;   // driveCharacter edge detection (see update)
    bool lookWhileNotDriving_ = false;
    bool alwaysOnNeedsEngage_ = false;   // editor: fps look waits for a viewport click
    bool lookEngaged_ = false;
    bool jumpSuppressed_ = false;   // a fight owns Space (setJumpSuppressed)
    bool lookSuppressed_ = false;   // G-150: the UI is dragging with the button held
    bool attackSuppressed_ = false;
    bool followExternalMotion_ = false;
    const Graphics::CameraRig* fovRig_ = nullptr;
    float appliedRigFov_ = 0.0f;
    CompositionResolver compositionResolver_;
    CompositionSample activeComposition_;
};

} // namespace Core
} // namespace Phyxel
