#pragma once

#include "graphics/DepthConvention.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <cmath>
#include <vector>

namespace Phyxel {
namespace Graphics {

enum class CameraMode {
    FirstPerson,
    ThirdPerson,
    Free
};

// How the camera projects the scene. Perspective for first/third-person; the
// overhead and isometric camera rigs switch this to Orthographic. The renderer
// reads it via getProjectionMatrix(). See docs/CameraControlSystem.md.
enum class ProjectionMode {
    Perspective,
    Orthographic
};

class Camera {
public:
    /// Vertical field of view, degrees. Single source of truth: the projection matrix below
    /// AND Core::LodService's screen-space metric both read this, so if FOV ever becomes
    /// configurable the LOD correction tracks it automatically instead of silently keeping
    /// the old constant. (Before this, 45 was hardcoded inline in getProjectionMatrix and
    /// RenderCoordinator::updateLodView just defaulted to the same number by coincidence.)
    static constexpr float kFovYDegrees = 45.0f;
    /// Live vertical FOV. `kFovYDegrees` remains the default/reference value,
    /// while authored rigs and the settings menu update `zoom` through setZoom().
    float getFovYDegrees() const { return zoom; }

    // Constructor with vectors
    Camera(glm::vec3 position = glm::vec3(0.0f, 0.0f, 0.0f), glm::vec3 up = glm::vec3(0.0f, 1.0f, 0.0f), float yaw = -90.0f, float pitch = 0.0f);

    // Returns the view matrix calculated using Euler Angles and the LookAt Matrix
    glm::mat4 getViewMatrix() const;
private:
    glm::vec3 shakePos{0.0f};
    float shakeYaw = 0.0f, shakePitch = 0.0f;
    glm::vec3 shakenFront() const;
public:

    // Camera-relative rendering (docs/CameraRelativeRendering.md): rotation-only view with
    // the eye at the ORIGIN. All world translations handed to the GPU must then be
    // (worldPos - cameraPos), computed in doubles via relativeTo(). At continental
    // coordinates (~60k units, float ULP ~4 mm) the classic eye-at-world lookAt cancels
    // catastrophically in world->clip; this keeps every GPU-side magnitude within render
    // distance where float is exact to sub-micron.
    glm::mat4 getRelativeViewMatrix() const {
        return glm::lookAt(shakePos, shakenFront(), up);
    }
    /// Render-only camera shake (Core::PlayerFeedback camera_shake): the VIEW matrices move; position, front,
    /// picking, aiming and readback do not. Zero = no shake.
    void setShake(const glm::vec3& posOffset, float yawDeg, float pitchDeg) {
        shakePos = posOffset; shakeYaw = yawDeg; shakePitch = pitchDeg;
    }
    glm::vec3 shakeOffset() const { return shakePos; }
    // (worldPos - cameraPos) with the subtraction in double precision, truncated last.
    glm::vec3 relativeTo(const glm::dvec3& worldPos) const {
        return glm::vec3(worldPos - glm::dvec3(position));
    }
    glm::vec3 relativeTo(const glm::vec3& worldPos) const {
        return relativeTo(glm::dvec3(worldPos));
    }

    // Processes input received from any keyboard-like input system
    void processKeyboard(int direction, float deltaTime);

    // Processes input received from a mouse input system
    void processMouseMovement(float xoffset, float yoffset, bool constrainPitch = true);

    // Processes input received from a mouse scroll-wheel event
    void processMouseScroll(float yoffset);

    // Updates the camera position based on a target (for ThirdPerson/FirstPerson attached to player)
    void updatePositionFromTarget(const glm::vec3& targetPosition, float offsetHeight = 0.0f);

    // Getters
    glm::vec3 getPosition() const { return position; }
    glm::vec3 getFront() const { return front; }
    glm::vec3 getUp() const { return up; }
    glm::vec3 getRight() const { return right; }
    float getYaw() const { return yaw; }
    float getPitch() const { return pitch; }
    CameraMode getMode() const { return mode; }
    float getZoom() const { return zoom; }
    float getDistanceFromTarget() const { return distanceFromTarget; }
    ProjectionMode getProjectionMode() const { return projectionMode; }
    float getOrthoHalfHeight() const { return orthoHalfHeight; }

    // The projection matrix for the current mode, with the Vulkan Y-flip already
    // applied (so it matches the renderer's existing convention). Perspective
    // keeps the engine's fixed 45deg FOV; orthographic uses orthoHalfHeight as the
    // visible half-height in world units (width follows the aspect ratio).
    /// REVERSE-Z (see graphics/DepthConvention.h for the full rationale and the scope limits).
    ///
    /// `farP` is IGNORED for the perspective path — the projection is infinite, which is the
    /// point: there is no far plane to clip against, so render distance stops being a geometric
    /// limit. Callers still pass it (it remains meaningful for the orthographic rigs, and callers
    /// use the value for their own culling radii), so the parameter stays rather than silently
    /// changing every call site's signature.
    ///
    /// This replaced `glm::perspective`, which — with no GLM_FORCE_DEPTH_ZERO_TO_ONE anywhere in
    /// this build — emits OpenGL [-1,1] clip depth into a Vulkan [0,1] pipeline: Vulkan clipped
    /// everything between the near plane and ~2x near, and half the depth buffer went unused.
    glm::mat4 getProjectionMatrix(float aspect, float nearP, float farP) const {
        if (projectionMode == ProjectionMode::Orthographic) {
            const float h = orthoHalfHeight;
            const float w = h * aspect;
            // _ZO = [0,1] depth (Vulkan). Plain glm::ortho gives OpenGL [-1,1]; ortho depth is
            // LINEAR, so with [-1,1] everything nearer than the mid-plane lands at z<0 and Vulkan
            // clips it (the whole scene goes black).
            // SWAPPED near/far reverses the linear mapping, so the orthographic rigs agree with the
            // same GREATER depth test the perspective path needs. Ortho gains no precision from
            // reverse-Z (its depth is linear) — this is purely so one compare op serves both.
            glm::mat4 proj = DepthConvention::kReverseZ
                                 ? glm::orthoRH_ZO(-w, w, -h, h, farP, nearP)
                                 : glm::orthoRH_ZO(-w, w, -h, h, nearP, farP);
            proj[1][1] *= -1;   // Vulkan flips Y vs OpenGL
            return proj;
        }
        // Y-flip is already baked into infiniteReverseZPerspective.
        return DepthConvention::infiniteReverseZPerspective(glm::radians(zoom), aspect, nearP);
    }

    // Setters
    void setPosition(const glm::vec3& newPosition) { position = newPosition; }
    void setFront(const glm::vec3& newFront) { front = newFront; updateCameraVectors(); } // Recalculate right/up
    void setMode(CameraMode newMode) { mode = newMode; }
    void setYaw(float newYaw) { yaw = newYaw; updateCameraVectors(); }
    void setPitch(float newPitch) { pitch = newPitch; updateCameraVectors(); }
    void setDistanceFromTarget(float dist) { distanceFromTarget = dist; }
    void setProjectionMode(ProjectionMode m) { projectionMode = m; }
    /// Clear distance (metres outside the body) at which the camera's own character starts to fade; it is fully
    /// gone at ~0.05 m. Set every frame by the third-person rig (game.json camera.ownerFadeDistance).
    void setOwnerFadeDistance(float d) { ownerFadeDistance_ = d; }
    float ownerFadeDistance() const { return ownerFadeDistance_; }
    /// Clear distance at or below which the camera's own character is not drawn at all (default 0.05 m;
    /// game.json camera.ownerHideDistance). Raise it to drop the player once a compressed boom is that close.
    void setOwnerHideDistance(float d) { ownerHideDistance_ = d; }
    float ownerHideDistance() const { return ownerHideDistance_; }
    void setOrthoHalfHeight(float h) { orthoHalfHeight = h; }
    void setZoom(float fov) { zoom = fov; if (zoom < 1.0f) zoom = 1.0f; if (zoom > 120.0f) zoom = 120.0f; }
    void setMouseSensitivity(float s) { mouseSensitivity = s; }

private:
    // Calculates the front vector from the Camera's (updated) Euler Angles
    void updateCameraVectors();

    // Camera Attributes
    glm::vec3 position;
    glm::vec3 front;
    glm::vec3 up;
    glm::vec3 right;
    glm::vec3 worldUp;

    // Euler Angles
    float yaw;
    float pitch;

    // Camera options
    float movementSpeed;
    float mouseSensitivity;
    float zoom;
    
    // Third Person options
    float distanceFromTarget = 5.0f;

    CameraMode mode;
    ProjectionMode projectionMode = ProjectionMode::Perspective;
    float ownerFadeDistance_ = 0.85f;
    float ownerHideDistance_ = 0.05f;
    float orthoHalfHeight = 20.0f;  // visible half-height (world units) in ortho mode
};

} // namespace Graphics
} // namespace Phyxel
