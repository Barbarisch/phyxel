#pragma once
// Where a 1/8 m template lands on the switched world (VoxFoundWorld::voxFoundSpawnTemplate).
//
// snap: the template drops onto the highest solid voxel under its footprint, searched down from 16 m above the
// authored origin to 64 m below it.
//
// reuseExisting (the game-definition loader): if that "ground" is the TOP OF A COPY OF THIS SAME TEMPLATE, the copy
// is the template itself -- placed by an earlier load of the same definition (a reload, or a cold boot over a saved
// world). Snapping onto it stacked a second copy one template-height higher on every reload, and the characters
// authored on the floor started inside the new copy's lower slab (feedback 2026-12-16). The copy is recognised only
// at the one origin that puts its top on the found ground, and only when nearly every cell matches (a player may
// have broken a few), so an intentional stack of different templates is never mistaken for one.
// Header-only (VoxFoundTemplateSnap tests).

#include <algorithm>
#include <cstdint>
#include <functional>
#include <limits>
#include <set>
#include <utility>
#include <vector>

#include <glm/glm.hpp>

namespace Phyxel::Core::VoxFound {

struct TemplateSnapResult {
    glm::ivec3 origin{0};
    bool snapped = false;         ///< moved onto ground below/above the authored origin
    bool reusedExisting = false;  ///< landed on an earlier copy of the same template, not on top of it
};

/// local: the template's cells (already rotated) in template-local voxel coords, with their materials.
/// materialAt: the world's material id at a voxel (0 = air).
inline TemplateSnapResult snapTemplateOrigin(const std::vector<std::pair<glm::ivec3, uint8_t>>& local,
                                             glm::ivec3 origin, bool snap, bool reuseExisting,
                                             const std::function<uint8_t(glm::ivec3)>& materialAt,
                                             int voxelsPerM = 8, float reuseMatchFraction = 0.9f) {
    TemplateSnapResult r;
    r.origin = origin;
    if (!snap || local.empty() || !materialAt) return r;

    int minY = std::numeric_limits<int>::max(), maxY = std::numeric_limits<int>::min();
    std::set<std::pair<int, int>> cols;
    for (const auto& [p, m] : local) {
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
        cols.insert({p.x, p.z});
    }
    int groundTop = std::numeric_limits<int>::min();
    for (const auto& [x, z] : cols)
        for (int y = origin.y + 16 * voxelsPerM; y > origin.y - 64 * voxelsPerM; --y)
            if (materialAt({origin.x + x, y, origin.z + z})) {
                groundTop = std::max(groundTop, y);
                break;
            }
    if (groundTop == std::numeric_limits<int>::min()) return r;   // nothing under it: stays where authored

    if (reuseExisting) {
        const glm::ivec3 copy(origin.x, groundTop - maxY, origin.z);   // the copy whose top is this ground
        const size_t allowed = local.size() - static_cast<size_t>(reuseMatchFraction * float(local.size()));
        size_t misses = 0;
        for (const auto& [p, m] : local)
            if (materialAt(copy + p) != m && ++misses > allowed) break;
        if (misses <= allowed) {
            r.origin = copy;
            r.reusedExisting = true;
            return r;
        }
    }
    r.origin.y = groundTop + 1 - minY;
    r.snapped = true;
    return r;
}

}  // namespace Phyxel::Core::VoxFound
