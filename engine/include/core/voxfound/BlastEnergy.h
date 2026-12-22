#pragma once
// docs/archive/VoxFoundMerge.md step 4, miss 5: an engine blast (DamageSystem::applyDamage: absolute energy, compared with each
// material's toughness -- main's rule "a hit below toughness cuts nothing") handed to the fracture lab, which works in
// E/T (energy over the hit material's toughness; the lab's own control: E/T 0.5 cuts nothing, the damage rises).
#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>
#include <string>
#include <glm/glm.hpp>

namespace Phyxel::Core::VoxFound {

struct BlastRatio {
    float eOverT = 0.0f;     // what the lab's "energy" takes
    std::string material;    // the hit material ("" = nothing solid within reach)
    float toughness = 0.0f;  // its toughness (DamageSystem::responseFor)
};

// materialAt(voxel) -> the material name of a world 1/8 m voxel ("" = air). The hit material is the solid voxel
// nearest the blast centre within min(radius, 2 m).
inline BlastRatio blastEnergyRatio(const glm::vec3& centreMetres, float radiusMetres, float energy, int voxelsPerMetre,
                                   const std::function<std::string(const glm::ivec3&)>& materialAt,
                                   const std::function<float(const std::string&)>& toughnessOf, float exponent = 1.0f) {
    BlastRatio r;
    const float reachM = std::min(std::max(radiusMetres, 0.0f), 2.0f);
    const int reach = int(std::ceil(reachM * float(voxelsPerMetre)));
    const glm::vec3 c = centreMetres * float(voxelsPerMetre);   // in voxels
    const glm::ivec3 c0(glm::floor(c));
    float best = std::numeric_limits<float>::max();
    for (int dx = -reach; dx <= reach; ++dx)
        for (int dy = -reach; dy <= reach; ++dy)
            for (int dz = -reach; dz <= reach; ++dz) {
                const glm::ivec3 v = c0 + glm::ivec3(dx, dy, dz);
                const glm::vec3 d = glm::vec3(v) + 0.5f - c;
                const float d2 = glm::dot(d, d);
                if (d2 > float(reach * reach) || d2 >= best) continue;
                std::string m = materialAt(v);
                if (m.empty()) continue;
                best = d2;
                r.material = std::move(m);
            }
    if (r.material.empty()) return r;   // nothing solid within reach: E/T 0
    r.toughness = std::max(toughnessOf(r.material), 1e-3f);
    // (E/T)^p: below toughness stays below 1 (nothing cut, main's threshold) for any p > 0; p scales the lab's response
    // above it to main's carving (the lab's own curve is far gentler: docs/archive/VoxFoundMerge.md miss 5)
    r.eOverT = std::pow(std::max(energy, 0.0f) / r.toughness, std::max(exponent, 1e-3f));
    return r;
}

}  // namespace Phyxel::Core::VoxFound
