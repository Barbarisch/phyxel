#include "core/NavigationMetadata.h"

#include <utility>

namespace Phyxel::Core {

void NavigationMetadata::clear() {
    materials_.clear();
    volumes_.clear();
}

void NavigationMetadata::setMaterialPolicy(std::string material, NavSurfacePolicy policy) {
    if (material.empty()) return;
    if (policy == NavSurfacePolicy::Inherit) materials_.erase(material);
    else materials_[std::move(material)] = policy;
}

void NavigationMetadata::addVolume(const NavigationVolume& volume) {
    if (volume.surface == NavSurfacePolicy::Inherit) return;
    if (volume.max.x <= volume.min.x || volume.max.y <= volume.min.y ||
        volume.max.z <= volume.min.z) return;
    volumes_.push_back(volume);
}

NavSurfacePolicy NavigationMetadata::policyAt(const glm::vec3& p,
                                               const std::string& material) const {
    for (auto it = volumes_.rbegin(); it != volumes_.rend(); ++it) {
        if (p.x >= it->min.x && p.x < it->max.x &&
            p.y >= it->min.y && p.y < it->max.y &&
            p.z >= it->min.z && p.z < it->max.z)
            return it->surface;
    }
    const auto found = materials_.find(material);
    return found == materials_.end() ? NavSurfacePolicy::Inherit : found->second;
}

}  // namespace Phyxel::Core
