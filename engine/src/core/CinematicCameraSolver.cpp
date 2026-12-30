#include "core/CinematicCameraSolver.h"

#include <glm/gtc/constants.hpp>

#include <algorithm>
#include <cmath>

namespace Phyxel::Core {
namespace {

constexpr float kEpsilon = 1e-4f;

void aimAt(const glm::vec3& eye, const glm::vec3& target,
           float& yaw, float& pitch) {
    const glm::vec3 delta = target - eye;
    const float horizontal = std::hypot(delta.x, delta.z);
    yaw = glm::degrees(std::atan2(delta.z, delta.x));
    pitch = glm::degrees(std::atan2(delta.y, horizontal));
}

glm::vec3 frontFrom(float yaw, float pitch) {
    const float y = glm::radians(yaw);
    const float p = glm::radians(pitch);
    return glm::normalize(glm::vec3(std::cos(y) * std::cos(p),
                                    std::sin(p),
                                    std::sin(y) * std::cos(p)));
}

bool pointClear(const glm::vec3& p, float radius,
                const CinematicCameraSolver::OccupancyQuery& occupied) {
    if (!occupied) return true;
    const glm::vec3 offsets[] = {
        {0, 0, 0}, {radius, 0, 0}, {-radius, 0, 0},
        {0, radius, 0}, {0, -radius, 0}, {0, 0, radius}, {0, 0, -radius},
    };
    for (const glm::vec3& offset : offsets)
        if (occupied(p + offset)) return false;
    return true;
}

bool segmentClear(const glm::vec3& from, const glm::vec3& to, float step,
                  const CinematicCameraSolver::OccupancyQuery& occupied) {
    if (!occupied) return true;
    const glm::vec3 delta = to - from;
    const float length = glm::length(delta);
    if (length <= kEpsilon) return false;
    const int samples = std::max(1, static_cast<int>(std::ceil(
        length / std::max(step, 0.02f))));
    // The endpoint may be on an actor or immediately above a floor/wall prop;
    // visibility concerns the open interval between lens and target.
    for (int i = 1; i < samples; ++i) {
        const glm::vec3 p = from + delta * (static_cast<float>(i) / samples);
        if (occupied(p)) return false;
    }
    return true;
}

bool pointInFrame(const glm::vec3& point, const glm::vec3& eye,
                  float yaw, float pitch,
                  CinematicCameraSolver::Projection projection,
                  float fovY, float orthoHalfHeight, float aspect,
                  float padding) {
    const glm::vec3 front = frontFrom(yaw, pitch);
    glm::vec3 right = glm::cross(front, glm::vec3(0, 1, 0));
    if (glm::dot(right, right) <= kEpsilon) right = glm::vec3(1, 0, 0);
    else right = glm::normalize(right);
    const glm::vec3 up = glm::normalize(glm::cross(right, front));
    const glm::vec3 delta = point - eye;
    const float depth = glm::dot(delta, front);
    if (depth <= kEpsilon) return false;
    const float edge = std::clamp(1.0f - 2.0f * padding, 0.05f, 1.0f);
    const float x = std::abs(glm::dot(delta, right));
    const float y = std::abs(glm::dot(delta, up));
    if (projection == CinematicCameraSolver::Projection::Orthographic)
        return y <= orthoHalfHeight * edge &&
               x <= orthoHalfHeight * aspect * edge;
    const float halfY = std::tan(glm::radians(fovY * 0.5f)) * depth * edge;
    const float halfX = halfY * aspect;
    return y <= halfY && x <= halfX;
}

bool actorsInFrame(const CinematicCameraSolver::Request& request,
                   const glm::vec3& eye, float yaw, float pitch,
                   float fovY) {
    for (const auto& actor : request.actors) {
        for (int mask = 0; mask < 8; ++mask) {
            const glm::vec3 corner(
                (mask & 1) ? actor.max.x : actor.min.x,
                (mask & 2) ? actor.max.y : actor.min.y,
                (mask & 4) ? actor.max.z : actor.min.z);
            if (!pointInFrame(corner, eye, yaw, pitch, request.projection,
                              fovY, request.orthoHalfHeight, request.aspect,
                              request.framingPadding)) return false;
        }
    }
    return true;
}

CinematicCameraSolver::Result validatePose(
    const CinematicCameraSolver::Request& request,
    const CinematicCameraSolver::OccupancyQuery& occupied,
    const glm::vec3& position, float fovY) {
    CinematicCameraSolver::Result out;
    out.position = position;
    out.yaw = request.yaw;
    out.pitch = request.pitch;
    out.fovY = fovY;
    out.orthoHalfHeight = request.orthoHalfHeight;
    if (request.aimAtTarget) aimAt(position, request.target, out.yaw, out.pitch);

    out.projectionValid = request.aspect > 0.0f && request.nearPlane > 0.0f &&
        ((request.projection == CinematicCameraSolver::Projection::Perspective &&
          fovY >= 5.0f && fovY <= 120.0f) ||
         (request.projection == CinematicCameraSolver::Projection::Orthographic &&
          request.orthoHalfHeight > 0.0f));
    out.cameraClear = pointClear(position, std::max(0.0f, request.collisionRadius),
                                 occupied);
    out.targetVisible = !request.aimAtTarget ||
        (glm::distance(position, request.target) > request.nearPlane * 2.0f &&
         segmentClear(position, request.target, request.rayStep, occupied));
    out.actorsFramed = actorsInFrame(request, position, out.yaw, out.pitch, fovY);
    if (!out.projectionValid) out.errors.push_back("invalid_projection");
    if (!out.cameraClear) out.errors.push_back("camera_collision");
    if (!out.targetVisible) out.errors.push_back("target_occluded");
    if (!out.actorsFramed) out.errors.push_back("actor_out_of_frame");
    out.valid = out.errors.empty();
    return out;
}

} // namespace

CinematicCameraSolver::Result CinematicCameraSolver::validate(
    const Request& request, const OccupancyQuery& occupied) {
    return validatePose(request, occupied, request.position, request.fovY);
}

CinematicCameraSolver::Result CinematicCameraSolver::solve(
    const Request& request, const OccupancyQuery& occupied) {
    Result authored = validate(request, occupied);
    if (authored.valid) return authored;
    if (!authored.projectionValid || request.maxAdjustment <= 0.0f ||
        request.adjustmentStep <= 0.0f) return authored;

    const glm::vec3 directions[] = {
        {1,0,0}, {-1,0,0}, {0,1,0}, {0,-1,0}, {0,0,1}, {0,0,-1},
        {1,0,1}, {1,0,-1}, {-1,0,1}, {-1,0,-1},
        {1,1,0}, {-1,1,0}, {0,1,1}, {0,1,-1},
    };
    // Distance 0 first: a wider lens at the authored position beats moving the camera (feedback 2026-12-30
    // LOTR_FOFTR - in a small room the solver moved a speaker frame below the eyes and tilted it up before ever
    // trying a wider lens where it stood).
    for (float distance = 0.0f;
         distance <= request.maxAdjustment + kEpsilon;
         distance += request.adjustmentStep) {
        for (const glm::vec3& raw : directions) {
            if (distance == 0.0f && &raw != &directions[0]) break;   // the authored position: one candidate
            const glm::vec3 candidate = request.position + glm::normalize(raw) * distance;
            const float lastFov = request.projection == Projection::Perspective &&
                                  request.allowFovWiden
                ? std::max(request.fovY, request.maxFovY) : request.fovY;
            for (float fov = request.fovY; fov <= lastFov + kEpsilon; fov += 5.0f) {
                Result result = validatePose(request, occupied, candidate,
                                             std::min(fov, lastFov));
                if (!result.valid) continue;
                result.solved = true;
                result.adjustment = glm::distance(candidate, request.position);
                return result;
            }
        }
    }
    return authored;
}

} // namespace Phyxel::Core
