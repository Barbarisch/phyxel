#pragma once

#include "InputManager.h"
#include <GLFW/glfw3.h>
#include <memory>
#include <string>

namespace Phyxel {
namespace Input {

// What a control scheme extracts from raw input each frame: movement to feed the
// character, the look angles for the camera, and one-shot action flags. The
// GameplayCameraController consumes this; see docs/CameraControlSystem.md.
//
// Movement sign convention matches the engine (AnimatedVoxelCharacter): NEGATIVE
// `forward` = move forward. `turn` rotates the body; `strafe` sidesteps.
struct ControlIntent {
    float forward = 0.0f;
    float strafe  = 0.0f;
    float turn    = 0.0f;

    // Absolute look (degrees, Camera/InputManager convention). Schemes read this
    // from the mouse-driven InputManager so look stays single-source.
    float yaw   = 0.0f;
    float pitch = 0.0f;

    bool coupleFacingToYaw = false;  // lock body heading to camera yaw (FPS)?
    // MMO (World of Warcraft) semantics — see MmoScheme:
    bool steerFacingToYaw = false;   // RIGHT button held: the body turns with the camera
    bool followWhenMoving = false;   // camera eases back behind the body while it moves/turns

    bool sprint = false;
    bool crouch = false;
    bool jump   = false;   // one-shot: pressed this frame
    bool attack = false;   // light attack (LMB) — edge-guarded by the controller
    bool heavy  = false;   // heavy attack (Shift+LMB) — edge-guarded by the controller
    bool block  = false;   // guard held (RMB in FPS; LEFT_ALT in tank, where RMB orbits)
    bool dodge  = false;   // dodge/roll (R) — one-shot, edge-guarded by the controller
};

// Strategy: maps InputManager state to a ControlIntent.
class ControlScheme {
public:
    virtual ~ControlScheme() = default;
    virtual ControlIntent sample(InputManager& input, float dt) = 0;

    // FPS-style schemes want always-on mouse look (no RMB hold); the controller
    // calls input.setMouseCaptured() accordingly. Editor-style schemes leave it
    // RMB-gated.
    virtual bool wantsAlwaysOnLook() const { return false; }
    // MMO schemes: a LEFT-button drag orbits the camera too (the controller captures
    // the mouse while either button is held).
    virtual bool leftButtonLooks() const { return false; }

    float mouseSensitivity = 0.1f;  // reserved (InputManager owns sensitivity today)

    // Pointer-driven games (turn-based RPGs, BG3-style): the left button is a
    // POINTER click - click-to-move, click-to-interact, click-to-target - and never
    // a light/heavy swing. The host sets this from the game's ruleset
    // (CombatUiBg3 increment 5, 2026-09-15). Look stays RMB-gated as before.
    bool pointerClicks = false;
};

// Classic FPS: mouse turns the view, W/S walk along the look direction, A/D
// strafe, body heading locked to camera yaw. Matches the verified MazeRunner
// controls (2026-06-08).
class FpsScheme : public ControlScheme {
public:
    ControlIntent sample(InputManager& input, float /*dt*/) override {
        ControlIntent in;
        // Movement/jump/sprint/crouch flow through the rebindable action map
        // (InputManager seeds defaults: MoveForward=W, Jump=Space, ...). The
        // esoteric scheme keys (dodge/block) stay raw until they're added to the
        // settings vocabulary.
        if (input.isActionPressed("MoveForward"))  in.forward -= 1.0f;
        if (input.isActionPressed("MoveBackward")) in.forward += 1.0f;
        if (input.isActionPressed("MoveLeft"))     in.strafe  -= 1.0f;
        if (input.isActionPressed("MoveRight"))    in.strafe  += 1.0f;
        in.sprint = input.isActionPressed("Sprint");
        in.crouch = input.isActionPressed("Crouch");
        in.jump   = input.isActionPressed("Jump");
        {
            const bool lmb   = input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT) && !pointerClicks;
            const bool shift = in.sprint;
            in.attack = lmb && !shift;
            in.heavy  = lmb && shift;
        }
        in.block  = input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT);
        in.dodge  = input.isActionPressed("Dodge");
        in.yaw    = input.getYaw();
        in.pitch  = input.getPitch();
        in.coupleFacingToYaw = true;
        return in;
    }
    bool wantsAlwaysOnLook() const override { return true; }
};

// Tank / chase: A/D turn the body, W/S walk forward/back, Q strafes; the camera
// orbits with the mouse only while RMB is held. Matches the editor's animated-
// character control (Application.cpp ~3441) including its 0.5/1.0 walk/sprint
// move magnitude.
class TankScheme : public ControlScheme {
public:
    ControlIntent sample(InputManager& input, float /*dt*/) override {
        ControlIntent in;
        // Rebindable actions via the InputManager action map; A/D become TURN
        // here (vs. strafe in FPS) — same physical "MoveLeft"/"MoveRight" keys,
        // different scheme interpretation. Q strafe stays raw (not yet in the
        // settings vocabulary).
        const bool sprint = input.isActionPressed("Sprint");
        const float mag = sprint ? 1.0f : 0.5f;
        if (input.isActionPressed("MoveForward"))  in.forward -= mag;
        if (input.isActionPressed("MoveBackward")) in.forward += mag;
        if (input.isActionPressed("MoveLeft"))     in.turn    -= 1.0f;
        if (input.isActionPressed("MoveRight"))    in.turn    += 1.0f;
        // Strafes are the rebindable StrafeLeft / StrafeRight actions (default Q / E). StrafeRight only
        // counts when it is not also the Interact key, so the stock E stays "interact" here.
        if (input.isActionPressed("StrafeLeft"))   in.strafe  -= mag;
        if (input.isActionPressed("StrafeRight") &&
            input.getActionKey("StrafeRight") != input.getActionKey("Interact")) in.strafe += mag;
        in.sprint = sprint;
        in.crouch = input.isActionPressed("Crouch");
        in.jump   = input.isActionPressed("Jump");
        {
            const bool lmb = input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT) && !pointerClicks;
            in.attack = lmb && !sprint;
            in.heavy  = lmb && sprint;
        }
        // RMB is the camera-orbit hold in tank mode, so guard goes on ALT.
        in.block  = input.isKeyPressed(GLFW_KEY_LEFT_ALT);
        in.dodge  = input.isActionPressed("Dodge");
        in.yaw    = input.getYaw();
        in.pitch  = input.getPitch();
        in.coupleFacingToYaw = false;
        // CHASE: while the body moves or turns the camera eases back behind it (feedback 2026-12-30
        // EndarSpire2: without this the camera kept its spawn yaw and W walked the body - which faced
        // elsewhere - toward the camera). RMB is the orbit hold, so the view stays put while it is down.
        in.followWhenMoving = !input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT);
        return in;
    }
};

// World of Warcraft-style third-person controls (researched 2026-09-15 — WoW's
// default key bindings + camera: warcraft.wiki.gg "Key Bindings", Blizzard "Basic
// Movement and Combat", frostshock.github.io hotkey table, CVar cameraSmoothStyle):
//   W/S (or Up/Down)   run forward / back      Q / E          strafe
//   A/D (or Left/Right) TURN the body; with the RIGHT button held they STRAFE
//   Space              jump                    NumLock        autorun (any W/S cancels)
//   Numpad /           walk <-> run toggle
//   LEFT drag          orbit the camera, the body keeps its heading
//   RIGHT drag         turn the body WITH the camera ("steer")
//   both buttons       run forward
//   wheel              zoom (host: rig distance); a full zoom-in is first person
// The left button is never an attack in this scheme — it selects/clicks. Camera
// follow (CVar cameraSmoothStyle 4, "adjust camera only when moving"): the camera
// eases back behind the body while it moves or turns unless a button is held.
class MmoScheme : public ControlScheme {
public:
    static constexpr float kRun  = 1.0f;    // full forward = run (AnimatedVoxelCharacter: |fwd| > 0.6)
    static constexpr float kWalk = 0.45f;   // walk band: 0.1 < |fwd| < 0.6

    ControlIntent sample(InputManager& input, float /*dt*/) override {
        ControlIntent in;
        const bool lmb = input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT);
        const bool rmb = input.isMouseButtonPressed(GLFW_MOUSE_BUTTON_RIGHT);
        const bool fwd  = input.isActionPressed("MoveForward");
        const bool back = input.isActionPressed("MoveBackward");

        // NumLock toggles autorun; any manual forward/back input cancels it (WoW).
        const bool autoKey = input.isActionPressed("ToggleAutorun");
        if (autoKey && !autoHeld_) autorun_ = !autorun_;
        autoHeld_ = autoKey;
        if (fwd || back) autorun_ = false;
        // Numpad / toggles walk <-> run.
        const bool walkKey = input.isActionPressed("ToggleWalk");
        if (walkKey && !walkHeld_) walking_ = !walking_;
        walkHeld_ = walkKey;
        const float mag = walking_ ? kWalk : kRun;

        if (fwd || autorun_ || (lmb && rmb)) in.forward -= mag;   // negative = forward
        if (back) in.forward += mag;

        const bool left  = input.isActionPressed("MoveLeft");
        const bool right = input.isActionPressed("MoveRight");
        if (rmb) { if (left) in.strafe -= mag; if (right) in.strafe += mag; }   // steering: A/D strafe
        else     { if (left) in.turn -= 1.0f;  if (right) in.turn += 1.0f; }    // A/D turn the body
        if (input.isActionPressed("StrafeLeft"))  in.strafe -= mag;
        if (input.isActionPressed("StrafeRight")) in.strafe += mag;

        in.jump   = input.isActionPressed("Jump");
        in.crouch = input.isActionPressed("Crouch");
        in.sprint = false;                 // WoW has no sprint; run is the default gait
        in.attack = in.heavy = false;      // the left button is a pointer / the camera
        in.block  = false;
        in.dodge  = false;
        in.yaw    = input.getYaw();
        in.pitch  = input.getPitch();
        in.coupleFacingToYaw = false;
        in.steerFacingToYaw  = rmb;
        in.followWhenMoving  = !rmb && !lmb;
        return in;
    }
    bool leftButtonLooks() const override { return true; }

    bool autorun() const { return autorun_; }
    bool walking() const { return walking_; }

private:
    bool autorun_ = false, autoHeld_ = false;
    bool walking_ = false, walkHeld_ = false;
};

// Name -> scheme factory for data-driven selection (game.json
// camera.controlScheme, the set_camera MCP tool, the editor panel). Returns
// nullptr for an unknown name so callers can fall back to a default.
inline std::unique_ptr<ControlScheme> makeControlScheme(const std::string& name) {
    if (name == "fps" || name == "FPS" || name == "first_person")
        return std::make_unique<FpsScheme>();
    if (name == "tank" || name == "Tank")
        return std::make_unique<TankScheme>();
    // "third_person" defaults to the MMO scheme (user direction 2026-09-15: third-person
    // camera + controls mimic World of Warcraft); "tank" keeps the editor's classic feel.
    if (name == "wow" || name == "mmo" || name == "WoW" || name == "third_person")
        return std::make_unique<MmoScheme>();
    return nullptr;
}

} // namespace Input
} // namespace Phyxel
