#include "core/InteriorCameraPolicy.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Phyxel::Core {
namespace {

bool readVec3(const nlohmann::json& value, glm::vec3& out) {
    if (!value.is_object()) return false;
    for (const char* key : {"x", "y", "z"})
        if (!value.contains(key) || !value[key].is_number()) return false;
    out = glm::vec3(value["x"].get<float>(), value["y"].get<float>(),
                    value["z"].get<float>());
    return std::isfinite(out.x) && std::isfinite(out.y) && std::isfinite(out.z);
}

float shortAngleDelta(float from, float to) {
    return std::fmod(to - from + 540.0f, 360.0f) - 180.0f;
}

} // namespace

int InteriorCameraPolicy::load(const nlohmann::json& definitions) {
    volumes_.clear();
    if (!definitions.is_array()) return 0;
    for (const auto& item : definitions) {
        if (!item.is_object()) continue;
        Volume volume;
        volume.id = item.value("id", "");
        if (volume.id.empty() || !readVec3(item.value("min", nlohmann::json{}), volume.min) ||
            !readVec3(item.value("max", nlohmann::json{}), volume.max) ||
            glm::any(glm::lessThanEqual(volume.max, volume.min))) continue;
        volume.priority = item.value("priority", 0);
        volume.blendDistance = std::max(0.0f, item.value("blendDistance", 0.0f));
        if (item.contains("distance") && item["distance"].is_number()) {
            volume.hasDistance = true;
            volume.distance = glm::clamp(item["distance"].get<float>(), 0.0f, 50.0f);
        }
        if (item.contains("pitch") && item["pitch"].is_number()) {
            volume.hasPitch = true;
            volume.pitch = glm::clamp(item["pitch"].get<float>(), -89.0f, 89.0f);
        }
        if (item.contains("safeHeading") && item["safeHeading"].is_number()) {
            volume.hasSafeHeading = true;
            volume.safeHeading = item["safeHeading"].get<float>();
            volume.headingInfluence = glm::clamp(item.value("headingInfluence", 0.0f), 0.0f, 1.0f);
        }
        volumes_.push_back(std::move(volume));
    }
    return static_cast<int>(volumes_.size());
}

InteriorCameraPolicy::Result InteriorCameraPolicy::resolve(
        const glm::vec3& target, float manualDistance,
        float manualYaw, float manualPitch) const {
    Result out;
    out.distance = manualDistance;
    out.yaw = manualYaw;
    out.pitch = manualPitch;

    const Volume* selected = nullptr;
    float selectedSize = std::numeric_limits<float>::max();
    for (const auto& volume : volumes_) {
        if (glm::any(glm::lessThan(target, volume.min)) ||
            glm::any(glm::greaterThan(target, volume.max))) continue;
        const glm::vec3 extent = volume.max - volume.min;
        const float size = extent.x * extent.y * extent.z;
        if (!selected || volume.priority > selected->priority ||
            (volume.priority == selected->priority && size < selectedSize) ||
            (volume.priority == selected->priority && size == selectedSize &&
             volume.id < selected->id)) {
            selected = &volume;
            selectedSize = size;
        }
    }
    if (!selected) return out;

    out.active = true;
    out.id = selected->id;
    const glm::vec3 toMin = target - selected->min;
    const glm::vec3 toMax = selected->max - target;
    const float edge = std::min({toMin.x, toMin.y, toMin.z,
                                 toMax.x, toMax.y, toMax.z});
    out.weight = selected->blendDistance > 0.0f
        ? glm::clamp(edge / selected->blendDistance, 0.0f, 1.0f) : 1.0f;
    if (selected->hasDistance)
        out.distance = glm::mix(manualDistance, selected->distance, out.weight);
    if (selected->hasPitch)
        out.pitch = glm::mix(manualPitch, selected->pitch, out.weight);
    if (selected->hasSafeHeading) {
        const float influence = out.weight * selected->headingInfluence;
        // A linear pull along the shortest arc has a discontinuity opposite the
        // safe heading: the two sides jump apart and leave a yaw band the
        // player can never reach.  A sinusoidal bias is circularly continuous,
        // remains bounded to 45 degrees at full influence, and falls to zero
        // both at the preferred heading and at its exact opposite.  The manual
        // orbit therefore remains capable of covering the full circle.
        const float headingDelta = shortAngleDelta(
            manualYaw, selected->safeHeading);
        out.yaw = manualYaw + 45.0f * std::sin(glm::radians(headingDelta)) * influence;
    }
    return out;
}

} // namespace Phyxel::Core
