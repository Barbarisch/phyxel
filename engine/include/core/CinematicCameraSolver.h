#pragma once

#include <glm/glm.hpp>

#include <functional>
#include <string>
#include <vector>

namespace Phyxel::Core {

/// Geometry-aware validation and deterministic repair for authored story
/// cameras. The solver is renderer-neutral: hosts provide the same integer-cell
/// occupancy used by gameplay collision and supply actor bounds from their live
/// scene representation.
class CinematicCameraSolver {
public:
    enum class Projection { Perspective, Orthographic };

    struct ActorBounds {
        std::string id;
        glm::vec3 min{0.0f};
        glm::vec3 max{0.0f};
    };

    struct Request {
        glm::vec3 position{0.0f};
        float yaw = -90.0f;
        float pitch = 0.0f;
        Projection projection = Projection::Perspective;
        float fovY = 50.0f;
        float orthoHalfHeight = 10.0f;
        float aspect = 16.0f / 9.0f;
        float nearPlane = 0.05f;

        bool aimAtTarget = false;
        glm::vec3 target{0.0f};
        std::vector<ActorBounds> actors;

        float framingPadding = 0.08f;  ///< fraction of each screen edge
        float collisionRadius = 0.15f;
        float rayStep = 0.10f;
        float maxAdjustment = 2.0f;
        float adjustmentStep = 0.25f;
        bool allowFovWiden = true;
        float maxFovY = 70.0f;
    };

    struct Result {
        bool valid = false;
        bool solved = false;
        glm::vec3 position{0.0f};
        float yaw = -90.0f;
        float pitch = 0.0f;
        float fovY = 50.0f;
        float orthoHalfHeight = 10.0f;
        float adjustment = 0.0f;
        bool projectionValid = false;
        bool cameraClear = false;
        bool targetVisible = false;
        bool actorsFramed = false;
        std::vector<std::string> errors;
    };

    /// True when the precise world point lies in solid geometry. Hosts should
    /// route this to their finest authoritative occupancy representation.
    using OccupancyQuery = std::function<bool(const glm::vec3&)>;

    static Result validate(const Request& request,
                           const OccupancyQuery& occupied = {});
    static Result solve(const Request& request,
                        const OccupancyQuery& occupied = {});
};

} // namespace Phyxel::Core
