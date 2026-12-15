#pragma once

#include <glm/glm.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace Phyxel::Core {

/// Whether solid geometry may contribute a standable navigation surface.
/// Excluded geometry remains collision: this policy only controls support.
enum class NavSurfacePolicy { Inherit, Include, Exclude };

struct NavigationVolume {
    glm::vec3 min{0.0f};       ///< inclusive, world metres
    glm::vec3 max{0.0f};       ///< exclusive, world metres
    NavSurfacePolicy surface = NavSurfacePolicy::Inherit;
};

/// Authored navigation semantics shared by graph generation and validation.
/// Structure volumes override material rules; later volumes override earlier
/// ones so a small authored include can reopen part of a broad exclusion.
class NavigationMetadata {
public:
    void clear();
    void setMaterialPolicy(std::string material, NavSurfacePolicy policy);
    void addVolume(const NavigationVolume& volume);

    NavSurfacePolicy policyAt(const glm::vec3& worldPoint,
                              const std::string& material = {}) const;
    bool permitsSupport(const glm::vec3& worldPoint,
                        const std::string& material = {}) const {
        return policyAt(worldPoint, material) != NavSurfacePolicy::Exclude;
    }

    const std::vector<NavigationVolume>& volumes() const { return volumes_; }
    const std::unordered_map<std::string, NavSurfacePolicy>& materials() const {
        return materials_;
    }

private:
    std::unordered_map<std::string, NavSurfacePolicy> materials_;
    std::vector<NavigationVolume> volumes_;
};

}  // namespace Phyxel::Core
