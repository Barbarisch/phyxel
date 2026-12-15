#pragma once

#include <algorithm>
#include <cmath>

// WaterCore.md §60: the voxel foundation's CONTINUOUS ground - ONE definition, used by the 1/8 m terrain (StorageLab
// buildTerrainArea) and by water generation, so the water reads the same ground the terrain is built from. At a 1/8 m sub-column
// centre the ground height h is the bilinear of the four nearest metre-column centres' ground (WorldGenerator::ColumnSample
// bedHeight, or gradedHeight on a graded road column), and every 1/8 m voxel whose centre lies below h + 0.5 is solid.
// Pinned by VoxFoundStorageLab / WaterGeneratedContainment equality tests (the function's top = the grid's top, every sub-column).
namespace Phyxel {

inline constexpr int kContinuousVoxelsPerM = 8;

/// The ground height h at world (x, z): bilinear between metre-column centres (ix + 0.5); ground(ix, iz) = that metre column's.
template <class Ground>
float continuousGroundAt(float x, float z, Ground&& ground) {
    const float fx = x - 0.5f, fz = z - 0.5f;
    const int ix = static_cast<int>(std::floor(fx)), iz = static_cast<int>(std::floor(fz));
    const float tx = fx - static_cast<float>(ix), tz = fz - static_cast<float>(iz);
    const float h00 = ground(ix, iz), h10 = ground(ix + 1, iz), h01 = ground(ix, iz + 1), h11 = ground(ix + 1, iz + 1);
    return (h00 * (1 - tx) + h10 * tx) * (1 - tz) + (h01 * (1 - tx) + h11 * tx) * tz;
}

/// The world y of the top face of the highest solid 1/8 m voxel under ground height h: the voxels whose centre lies below h + 0.5.
inline float continuousSolidTop(float h) {
    constexpr int V = kContinuousVoxelsPerM;
    int top = static_cast<int>(std::floor((h + 0.5f) * V - 0.5f));
    while ((static_cast<float>(top) + 0.5f) / V >= h + 0.5f) --top;
    while ((static_cast<float>(top + 1) + 0.5f) / V < h + 0.5f) ++top;
    return static_cast<float>(top + 1) / V;
}

}  // namespace Phyxel
