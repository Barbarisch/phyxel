#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace Phyxel::Core {

/// Deterministic authored composition hints for third-person interiors.
/// Hints bias the player's current orbit; they never replace its yaw/pitch
/// source, and the MmoRig still performs the final authoritative wall probe.
class InteriorCameraPolicy {
public:
    struct Volume {
        std::string id;
        glm::vec3 min{0.0f};
        glm::vec3 max{0.0f};
        int priority = 0;
        float blendDistance = 0.0f;
        bool hasDistance = false;
        float distance = 0.0f;
        bool hasPitch = false;
        float pitch = 0.0f;
        bool hasSafeHeading = false;
        float safeHeading = 0.0f;
        float headingInfluence = 0.0f;
    };

    struct Result {
        bool active = false;
        std::string id;
        float weight = 0.0f;
        float distance = 0.0f;
        float yaw = 0.0f;
        float pitch = 0.0f;
    };

    /// Accepts the camera.compositionVolumes array. Invalid entries are
    /// skipped; GameDefinitionLoader rejects them in production definitions.
    int load(const nlohmann::json& volumes);
    void clear() { volumes_.clear(); }
    size_t size() const { return volumes_.size(); }

    Result resolve(const glm::vec3& target, float manualDistance,
                   float manualYaw, float manualPitch) const;

private:
    std::vector<Volume> volumes_;
};

} // namespace Phyxel::Core
