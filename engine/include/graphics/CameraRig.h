#pragma once

#include "Camera.h"
#include "utils/VoxelRayMarch.h"
#include <functional>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <memory>
#include <string>

namespace Phyxel {
namespace Graphics {

// A CameraRig decides how the camera frames a target (the player) for a given
// look orientation, and which projection that framing implies. It is one half of
// the gameplay camera system (see docs/CameraControlSystem.md); the other half is
// Input::ControlScheme. A single GameplayCameraController drives both, so the
// editor and standalone games share one input->character->camera path instead of
// each hand-wiring (and diverging from) it.
//
// Phase 1 ships FirstPersonRig + ThirdPersonRig (perspective). Overhead/Isometric
// (orthographic) land in Phase 2 along with RenderCoordinator calling projection().
class CameraRig {
public:
    virtual ~CameraRig() = default;

    // Position + orient `cam` to frame `target`, given the desired look angles
    // (degrees, same convention as Camera/InputManager yaw/pitch).
    virtual void update(Camera& cam, const glm::vec3& target,
                        float yaw, float pitch, float dt) = 0;

    // Projection this rig implies. Base = perspective(fov); ortho rigs override.
    // REVERSE-Z (graphics/DepthConvention.h): must match the scene pipelines' GREATER depth test,
    // and the projection is infinite, so `farP` is ignored here.
    virtual glm::mat4 projection(float aspect, float nearP, float farP) const {
        (void)farP;
        return DepthConvention::infiniteReverseZPerspective(glm::radians(fov), aspect, nearP);
    }

    // Common tweaks, no subclass required:
    float eyeHeight     = 0.5f;    // eye / track-point vertical offset
    float distance      = 5.0f;    // third-person / iso boom length
    float fov           = 45.0f;   // perspective rigs
    float orthoScale    = 20.0f;   // ortho rigs (half-height in world units)
    float pitchClampMin = -89.0f;
    float pitchClampMax = 89.0f;
    // Wheel zoom range + step (the host applies the wheel: distance -= wheel * zoomStep).
    float distanceMin   = 1.0f;
    float distanceMax   = 30.0f;
    float zoomStep      = 1.0f;
};

// Eye at the target + eyeHeight, looking along yaw/pitch.
class FirstPersonRig : public CameraRig {
public:
    void update(Camera& cam, const glm::vec3& target,
                float yaw, float pitch, float /*dt*/) override {
        // The host owns CameraMode (so e.g. the editor's V toggle isn't fought);
        // the rig only positions/orients and selects the projection.
        cam.setProjectionMode(ProjectionMode::Perspective);
        cam.setYaw(yaw);
        cam.setPitch(pitch);
        cam.setPosition(target + glm::vec3(0.0f, eyeHeight, 0.0f));
    }
};

// Orbit `distance` behind the target at yaw/pitch (the classic over-the-shoulder
// / chase camera; extracts Camera::updatePositionFromTarget's ThirdPerson math).
class ThirdPersonRig : public CameraRig {
public:
    void update(Camera& cam, const glm::vec3& target,
                float yaw, float pitch, float /*dt*/) override {
        // Host owns CameraMode; the rig only positions/orients and selects projection.
        cam.setProjectionMode(ProjectionMode::Perspective);
        cam.setYaw(yaw);
        cam.setPitch(pitch);   // updates cam.getFront()
        const glm::vec3 center = target + glm::vec3(0.0f, eyeHeight, 0.0f);
        cam.setPosition(center - cam.getFront() * distance);
    }
};

// Top-down orthographic view, `distance` above the target. The look is forced
// near-vertical (pitch is clamped just shy of -90deg to avoid the look-at
// gimbal singularity); the input yaw rotates the top-down view. orthoScale
// controls how much of the world is visible.
class OverheadRig : public CameraRig {
public:
    OverheadRig() { distance = 30.0f; orthoScale = 25.0f; }
    void update(Camera& cam, const glm::vec3& target,
                float yaw, float /*pitch*/, float /*dt*/) override {
        cam.setProjectionMode(ProjectionMode::Orthographic);
        cam.setOrthoHalfHeight(orthoScale);
        cam.setYaw(yaw);
        cam.setPitch(-89.0f);   // ~straight down; -90 would make right/up degenerate
        cam.setPosition(target + glm::vec3(0.0f, distance, 0.0f));
    }
};

// Fixed-angle isometric orthographic view (classic ~35.264deg elevation). The
// input yaw rotates the view around the target; pitch is fixed. orthoScale
// controls zoom; `distance` only sets the depth offset (ortho size is scale-only).
class IsometricRig : public CameraRig {
public:
    IsometricRig() { distance = 40.0f; orthoScale = 20.0f; eyeHeight = 0.5f; }
    void update(Camera& cam, const glm::vec3& target,
                float yaw, float /*pitch*/, float /*dt*/) override {
        cam.setProjectionMode(ProjectionMode::Orthographic);
        cam.setOrthoHalfHeight(orthoScale);
        cam.setYaw(yaw);
        cam.setPitch(-35.264f);   // atan(1/sqrt(2)) — true isometric elevation
        const glm::vec3 center = target + glm::vec3(0.0f, eyeHeight, 0.0f);
        cam.setPosition(center - cam.getFront() * distance);
    }
};

// World of Warcraft-style third-person camera (the `third_person` default since
// 2026-09-15; the plain orbit above stays reachable as "chase"):
//   * orbits `distance` behind the track point (a wheel zooms it between distanceMin
//     and distanceMax; WoW: 15 yd x cameraDistanceMaxZoomFactor 1.9 = 28.5 yd max)
//   * zooming all the way in becomes FIRST PERSON (WoW does the same)
//   * WALL COLLISION: the boom is shortened to the first solid cube between the
//     track point and the camera (minus a padding) so the camera never sits inside
//     a wall; the host supplies `solidAt` from the chunk world
//   * an optional SHOULDER OFFSET frames the owner away from screen centre. The
//     collision probe follows the complete diagonal camera displacement, can use
//     the opposite shoulder when it has materially more clearance, and falls back
//     to a centred boom in a very tight slot
//   * pitch is clamped to a playable band (no straight-up / straight-down)
class MmoRig : public ThirdPersonRig {
public:
    static constexpr float kFirstPersonBelow = 1.0f;   // distance at/under this = eye view
    MmoRig() {
        distance      = 8.0f;
        distanceMin   = 0.0f;
        distanceMax   = 24.0f;
        zoomStep      = 1.0f;
        eyeHeight     = 1.4f;    // track the upper torso (GameShell overrides per character)
        pitchClampMin = -85.0f;
        pitchClampMax = 45.0f;
    }
    /// World occupancy for camera collision (is this cell solid?). Null = no collision.
    std::function<bool(const glm::ivec3&)> solidAt;
    /// Called once at the start of each update before any probe (the host refreshes per-frame obstacle data that
    /// solidAt reads, e.g. door leaves). Optional.
    std::function<void()> beforeProbe;
    /// World units per solidAt cell: 1 = metre cubes, 0.125 = the 1/8 m voxels (GameShell::wireCameraCollision), so a
    /// thin interior wall stops the boom at its face rather than at the edge of its 1 m block.
    float solidCellSize = 1.0f;
    /// game.json camera.collision: false lets the boom pass through geometry. On by default whenever solidAt is wired.
    bool collisionEnabled = true;
    /// Distance kept between the camera and the first solid cell (game.json camera.collisionPadding, alias
    /// collisionRadius).
    float collisionPadding = 0.35f;
    /// Signed camera-right displacement in world units. Zero preserves the
    /// classic centred boom; positive frames over the camera's right shoulder.
    float shoulderOffset = 0.0f;
    /// Try the mirrored shoulder, and finally a centred boom, when authored-side
    /// geometry would compress the view. Ignored when shoulderOffset is zero.
    bool adaptiveShoulder = true;
    /// Centred cameras (shoulderOffset 0) in tight interiors (feedback 2026-12-18): when a wall or column squeezes
    /// the boom below 70 % of `distance`, slide up to this many metres sideways toward the side with materially more
    /// room. 0 = off (the default; game.json camera.compressedShoulder).
    float compressedShoulder = 0.0f;
    /// Clear distance from the player's body at which the player starts to fade out (game.json
    /// camera.ownerFadeDistance, default 0.85 m). Raise it so a short boom fades the player before it fills the view.
    float ownerFadeDistance = 0.85f;
    /// Clear distance from the player's body at or below which the player is not drawn (game.json
    /// camera.ownerHideDistance, default 0.05 m): a narrow interior can drop the player once the wall-compressed
    /// boom is this close, instead of filling the view with a translucent body (feedback 2026-12-21).
    float ownerHideDistance = 0.05f;
    /// Maximum lateral slide in world units per second when the selected shoulder
    /// changes. This avoids a one-frame camera pop at corridor corners.
    float shoulderTransitionSpeed = 4.0f;
    /// Maximum outward boom recovery in world units per second after collision
    /// compression. Obstacles still pull the camera inward immediately. Zero
    /// preserves the legacy immediate restore behavior.
    float collisionRecoverySpeed = 0.0f;

    float resolvedShoulderOffset() const { return currentShoulderOffset_; }
    float resolvedBoomLength() const { return currentBoomLength_; }

    /// Boom length actually clear of geometry from `from` looking back along `dir`
    /// (unit), at most `wanted`. Pure; exposed for tests.
    float clearBoom(const glm::vec3& from, const glm::vec3& dir, float wanted) const {
        if (!solidAt || !collisionEnabled || wanted <= 0.0f) return wanted;
        const float cell = solidCellSize > 0.0f ? solidCellSize : 1.0f;
        const Utils::VoxelRayHit h = Utils::marchVoxels(from / cell, dir, wanted / cell, solidAt);
        if (!h.hit) return wanted;
        return std::max(0.0f, h.t * cell - collisionPadding);
    }

    void update(Camera& cam, const glm::vec3& target,
                float yaw, float pitch, float dt) override {
        cam.setProjectionMode(ProjectionMode::Perspective);
        cam.setYaw(yaw);
        cam.setPitch(pitch);
        cam.setOwnerFadeDistance(ownerFadeDistance);
        cam.setOwnerHideDistance(ownerHideDistance);
        const glm::vec3 center = target + glm::vec3(0.0f, eyeHeight, 0.0f);
        if (distance <= kFirstPersonBelow) {
            shoulderInitialized_ = false;
            currentShoulderOffset_ = 0.0f;
            boomInitialized_ = false;
            currentBoomLength_ = 0.0f;
            cam.setPosition(center);
            return;
        }
        if (beforeProbe && solidAt && collisionEnabled) beforeProbe();
        const glm::vec3 back = -cam.getFront();
        const glm::vec3 right = cam.getRight();

        // One straight ray from the head to the camera: whatever it clears, the camera can see the player from.
        // (A sideways-then-back pivot was tried for compressedShoulder and put the column BETWEEN the camera and
        // the player - 2026-12-19, CamTest.)
        auto clearDisplacement = [&](float lateral) {
            const glm::vec3 wanted = back * distance + right * lateral;
            const float wantedLength = glm::length(wanted);
            if (wantedLength <= 1e-5f) return glm::vec3(0.0f);
            const glm::vec3 direction = wanted / wantedLength;
            return direction * clearBoom(center, direction, wantedLength);
        };
        auto backClearance = [&](float lateral) {
            return std::max(0.0f, glm::dot(clearDisplacement(lateral), back));
        };

        float selectedShoulder = shoulderOffset;
        if (adaptiveShoulder && std::abs(shoulderOffset) > 1e-4f && solidAt && collisionEnabled) {
            constexpr float kSwapMargin = 0.25f;
            const float preferredClearance = backClearance(shoulderOffset);
            const float mirroredClearance = backClearance(-shoulderOffset);
            float bestClearance = preferredClearance;
            if (mirroredClearance > preferredClearance + kSwapMargin) {
                selectedShoulder = -shoulderOffset;
                bestClearance = mirroredClearance;
            }

            // Only abandon the over-shoulder composition when both side paths
            // collapse close to the owner and a centred ray recovers useful room.
            const float severeCompression = std::min(distance * 0.45f, 1.75f);
            const float centeredClearance = backClearance(0.0f);
            if (bestClearance < severeCompression &&
                centeredClearance > bestClearance + kSwapMargin) {
                selectedShoulder = 0.0f;
            }
        }

        if (std::abs(shoulderOffset) <= 1e-4f && compressedShoulder > 1e-4f && solidAt && collisionEnabled) {
            constexpr float kSideMargin = 0.25f;
            const float centred = backClearance(0.0f);
            if (centred < distance * 0.7f) {
                float best = centred;
                for (float side : {compressedShoulder, -compressedShoulder}) {
                    const float c = backClearance(side);
                    if (c > best + kSideMargin) { best = c; selectedShoulder = side; }
                }
                // keep the side already in use while it is still as good: no flip-flop between equal sides
                if (std::abs(currentShoulderOffset_) > 1e-4f && selectedShoulder != 0.0f &&
                    backClearance(currentShoulderOffset_ > 0.0f ? compressedShoulder : -compressedShoulder) + 1e-3f >= best)
                    selectedShoulder = currentShoulderOffset_ > 0.0f ? compressedShoulder : -compressedShoulder;
            }
        }

        if (!shoulderInitialized_) {
            currentShoulderOffset_ = selectedShoulder;
            shoulderInitialized_ = true;
        } else {
            const float maxStep = std::max(0.0f, shoulderTransitionSpeed) *
                                  std::max(0.0f, dt);
            const float delta = selectedShoulder - currentShoulderOffset_;
            currentShoulderOffset_ += glm::clamp(delta, -maxStep, maxStep);
        }

        const glm::vec3 clear = clearDisplacement(currentShoulderOffset_);
        const float clearLength = glm::length(clear);
        if (!boomInitialized_ || collisionRecoverySpeed <= 0.0f) {
            currentBoomLength_ = clearLength;
            boomInitialized_ = true;
        } else if (clearLength <= currentBoomLength_) {
            // Never ease through a newly encountered wall: collision compression
            // is immediate, while only the unobstructed outward motion is damped.
            currentBoomLength_ = clearLength;
        } else {
            const float maxStep = collisionRecoverySpeed * std::max(0.0f, dt);
            currentBoomLength_ = std::min(clearLength,
                                          currentBoomLength_ + maxStep);
        }
        if (clearLength <= 1e-5f) {
            cam.setPosition(center);
        } else {
            cam.setPosition(center + clear * (currentBoomLength_ / clearLength));
        }
    }

private:
    float currentShoulderOffset_ = 0.0f;
    bool shoulderInitialized_ = false;
    float currentBoomLength_ = 0.0f;
    bool boomInitialized_ = false;
};

// BG3-style TACTICAL camera: a close, angled, PERSPECTIVE over-the-battle view.
//
// Why not OverheadRig: straight-down orthographic (pitch -89, no perspective)
// flattens the scene — characters read as blobs, height and facing vanish, and
// it is genuinely hard to follow a fight in ("hard to follow", user, 2026-08-31).
// This rig keeps the battle legible:
//   * PERSPECTIVE, so depth/height/facing read normally
//   * an ANGLED elevation (default 52deg) instead of vertical
//   * CLOSE (16 units), so combatants are big enough to identify
//   * yaw orbits freely; pitch stays inside a tactical band via the rig's
//     clamps, so the view can be raised/lowered a little but never flips to
//     straight-down or down to ground level
class TacticalRig : public CameraRig {
public:
    TacticalRig() {
        distance      = 14.0f;   // close enough to read faces/gear
        eyeHeight     = 1.2f;    // frame the torso, not the feet
        fov           = 50.0f;   // a touch wide for surrounding context
        pitchClampMin = -68.0f;  // steepest: near-overhead but still angled
        pitchClampMax = -32.0f;  // shallowest: still looking down on the field
        distanceMin   = 8.0f;    // wheel zoom band (was hard-coded in the shell)
        distanceMax   = 34.0f;
        zoomStep      = 2.0f;
    }

    /// FRAME THE ACTION, not just the player. The host sets this each frame to
    /// whoever is currently acting (or the player's target); the rig anchors
    /// between the player and that point and pulls back far enough to hold
    /// both. Without it the camera stares at the player while an enemy 20
    /// units away takes its turn off-screen — you cannot follow the battle.
    /// weight 0 disables the behavior entirely (plain follow-the-player).
    void setFocus(const glm::vec3& worldPoint, float weight) {
        focusPoint  = worldPoint;
        focusWeight = glm::clamp(weight, 0.0f, 1.0f);
    }
    void clearFocus() { focusWeight = 0.0f; }

    void update(Camera& cam, const glm::vec3& target,
                float yaw, float pitch, float /*dt*/) override {
        cam.setProjectionMode(ProjectionMode::Perspective);
        cam.setYaw(yaw);
        // The controller clamps to [pitchClampMin, pitchClampMax] before this
        // call; default to a good tactical angle when the incoming look is
        // outside the band (e.g. entering combat from a level gaze).
        const float p = (pitch < pitchClampMin || pitch > pitchClampMax) ? -48.0f : pitch;
        cam.setPitch(p);

        glm::vec3 anchor = target;
        float boom = distance;
        if (focusWeight > 0.0f) {
            anchor = glm::mix(target, focusPoint, focusWeight);
            // Pull back so both the player and the focus stay in frame: half
            // the separation, on top of the base boom.
            const glm::vec3 sep = focusPoint - target;
            boom += glm::length(glm::vec2(sep.x, sep.z)) * 0.5f;
        }
        boom = glm::clamp(boom, 8.0f, 40.0f);

        const glm::vec3 center = anchor + glm::vec3(0.0f, eyeHeight, 0.0f);
        cam.setPosition(center - cam.getFront() * boom);
    }

    glm::vec3 focusPoint{0.0f};
    float     focusWeight = 0.0f;
};

// Name -> rig factory for data-driven selection (game.json camera.mode, the
// set_camera MCP tool, the editor camera panel). Returns nullptr for an unknown
// name so callers can fall back to a default. Accepts snake_case / PascalCase /
// short aliases. Custom rigs that subclass CameraRig are used via
// GameplayCameraController::setRig() directly; extend this if one needs a name.
inline std::unique_ptr<CameraRig> makeCameraRig(const std::string& name) {
    if (name == "first_person" || name == "FirstPerson" || name == "first")
        return std::make_unique<FirstPersonRig>();
    if (name == "third_person" || name == "ThirdPerson" || name == "third" ||
        name == "wow" || name == "mmo")
        return std::make_unique<MmoRig>();          // WoW-style is the third-person default
    if (name == "chase" || name == "Chase")
        return std::make_unique<ThirdPersonRig>();  // the plain orbit, no collision
    if (name == "overhead" || name == "Overhead" || name == "top_down")
        return std::make_unique<OverheadRig>();
    if (name == "isometric" || name == "Isometric" || name == "iso")
        return std::make_unique<IsometricRig>();
    if (name == "tactical" || name == "Tactical" || name == "bg3")
        return std::make_unique<TacticalRig>();
    return nullptr;
}

} // namespace Graphics
} // namespace Phyxel
