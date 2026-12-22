#pragma once
// Merge miss 6a (docs/archive/VoxFoundMerge.md section 6): which of the switched world's grass chunks the view pass draws.
// Main's chunk grass rode on the static-geometry chunks that survived the frustum cull; the switched world's grass has
// its own per-chunk list, so it is culled here by the same two tests: the padded grass radius (distance from the chunk
// centre) and the camera frustum against the chunk's 32 m box, raised by the blades' reach.
#include "utils/Frustum.h"
#include <glm/glm.hpp>
#include <cmath>

namespace Phyxel {
namespace Graphics {

// Blades stand on the chunk's top ground and lean in the wind: the box is raised and widened by this much (metres).
constexpr float kVoxFoundGrassReach = 2.0f;

// True when the grass of the chunk whose world-space origin (metres) is chunkOrigin is drawn in the view pass.
// paddedRadius is the grass radius plus the chunk half-diagonal (the caller's existing pad); frustum may be null
// (no camera frustum: distance only). centerDist, when given, receives the distance from the camera to the centre.
inline bool voxFoundGrassChunkInView(const glm::vec3& chunkOrigin, const glm::vec3& cameraPos, float paddedRadius,
                                     const Utils::Frustum* frustum, float* centerDist = nullptr) {
    const glm::vec3 center = chunkOrigin + glm::vec3(16.0f);
    const float distSq = glm::dot(center - cameraPos, center - cameraPos);
    if (distSq > paddedRadius * paddedRadius) return false;
    if (frustum && !frustum->intersects(Utils::AABB(chunkOrigin - glm::vec3(kVoxFoundGrassReach),
                                                    chunkOrigin + glm::vec3(32.0f + kVoxFoundGrassReach)))) return false;
    if (centerDist) *centerDist = std::sqrt(distSq);
    return true;
}

}  // namespace Graphics
}  // namespace Phyxel
