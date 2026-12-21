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
    bool groundFound = false;     ///< solid ground under the rest columns inside the search window
    int groundTop = 0;            ///< world voxel y of that ground's top cell (valid when groundFound)
    int restY = 0;                ///< template-local y of the cell that rests on the ground
};

/// local: the template's cells (already rotated) in template-local voxel coords, with their materials.
/// materialAt: the world's material id at a voxel (0 = air).
inline TemplateSnapResult snapTemplateOrigin(const std::vector<std::pair<glm::ivec3, uint8_t>>& local,
                                             glm::ivec3 origin, bool snap, bool reuseExisting,
                                             const std::function<uint8_t(glm::ivec3)>& materialAt,
                                             int voxelsPerM = 8, float reuseMatchFraction = 0.9f,
                                             const std::function<bool(glm::ivec3)>& blockMayBeSolid = {},
                                             const std::vector<glm::ivec3>* restCells = nullptr) {
    // restCells (template-local, rotated): the cells that should stand on the ground -- a tree's trunk base, a
    // declared "# anchor:". The ground is then searched under THEIR columns only, and the lowest of them rests on
    // it. Without it the ground is the highest solid under the whole footprint, which floats a tree on a slope by
    // the rise across its canopy (feedback 2026-12-21). Recognising an earlier copy (reuseExisting) always uses
    // the whole footprint: that is how the copy's top was found.
    TemplateSnapResult r;
    r.origin = origin;
    if (!snap || local.empty() || !materialAt) return r;
    if (restCells && !restCells->empty()) {
        std::vector<std::pair<glm::ivec3, uint8_t>> rest;
        rest.reserve(restCells->size());
        for (const auto& c : *restCells) rest.push_back({c, uint8_t(1)});
        if (reuseExisting) {
            const TemplateSnapResult whole =
                snapTemplateOrigin(local, origin, true, true, materialAt, voxelsPerM, reuseMatchFraction, blockMayBeSolid);
            if (whole.reusedExisting) return whole;
        }
        TemplateSnapResult a = snapTemplateOrigin(rest, origin, true, false, materialAt, voxelsPerM,
                                                  reuseMatchFraction, blockMayBeSolid);
        a.reusedExisting = false;
        return a;
    }

    // The ground is the highest non-air voxel over the footprint, scanned from 16 m above the origin down to 64 m
    // below it. blockMayBeSolid(world 8^3 block coordinate) = false lets the scan skip a block that is all air; a
    // 20 MB composite has ~11 M footprint columns and took minutes when every column was walked voxel by voxel
    // (feedback 2026-12-20, skytest cold load). Columns are deduplicated and grouped by 8x8 block column; a column
    // never scans at or below ground already found (only the highest matters).
    int minY = std::numeric_limits<int>::max(), maxY = std::numeric_limits<int>::min();
    struct Col {
        int bx, bz, x, z;   // world block column, world voxel column
    };
    auto floorDiv8 = [](int v) { return v >= 0 ? v / 8 : -((-v + 7) / 8); };
    std::vector<Col> cols;
    cols.reserve(local.size());
    for (const auto& [p, m] : local) {
        minY = std::min(minY, p.y);
        maxY = std::max(maxY, p.y);
        const int wx = origin.x + p.x, wz = origin.z + p.z;
        cols.push_back({floorDiv8(wx), floorDiv8(wz), wx, wz});
    }
    std::sort(cols.begin(), cols.end(), [](const Col& a, const Col& b) {
        return a.bx != b.bx ? a.bx < b.bx : a.bz != b.bz ? a.bz < b.bz : a.x != b.x ? a.x < b.x : a.z < b.z;
    });
    cols.erase(std::unique(cols.begin(), cols.end(),
                           [](const Col& a, const Col& b) { return a.x == b.x && a.z == b.z; }),
               cols.end());
    const int yTop = origin.y + 16 * voxelsPerM, yBottom = origin.y - 64 * voxelsPerM + 1;   // inclusive
    int groundTop = std::numeric_limits<int>::min();
    for (size_t g = 0; g < cols.size();) {
        size_t e = g;
        while (e < cols.size() && cols[e].bx == cols[g].bx && cols[e].bz == cols[g].bz) ++e;
        const int low = std::max(yBottom, groundTop == std::numeric_limits<int>::min() ? yBottom : groundTop + 1);
        for (int by = floorDiv8(yTop); low <= yTop && by >= floorDiv8(low); --by) {
            if (blockMayBeSolid && !blockMayBeSolid({cols[g].bx, by, cols[g].bz})) continue;
            const int yh = std::min(yTop, by * 8 + 7), yl = std::max(low, by * 8);
            int best = std::numeric_limits<int>::min();
            for (size_t c = g; c < e; ++c)
                for (int y = yh; y >= yl && y > best; --y)
                    if (materialAt({cols[c].x, y, cols[c].z})) {
                        best = y;
                        break;
                    }
            if (best != std::numeric_limits<int>::min()) {
                groundTop = std::max(groundTop, best);
                break;
            }
        }
        g = e;
    }
    r.restY = minY;
    if (groundTop == std::numeric_limits<int>::min()) return r;   // nothing under it: stays where authored
    r.groundFound = true;
    r.groundTop = groundTop;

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
