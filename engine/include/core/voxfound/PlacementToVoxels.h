#pragma once
// docs/VoxelFoundationPlan.md F7.13 (section 7a: thirds / ninths onto the 1/8 m grid) -- the 1/8 m voxels of an old-grid
// placement by CENTRE SAMPLING: a voxel belongs to the cube / subcube / microcube box its centre lies in (half-open
// boxes). Because the boxes of one level tile a cube, its 27 subcubes (or 729 microcubes) give each of the cube's 512
// voxels to exactly one of them -- a partition, nothing doubled or dropped. A lone subcube is 2 or 3 voxels per axis
// (1/3 m = 2.67 voxels), a microcube 0 or 1. Exact integer arithmetic in 1/144 m (centres at (2v + 1) * 9).
// Header-only (VoxFoundPlacementToVoxels tests).

#include <vector>

#include <glm/glm.hpp>

#include "core/voxfound/MicroVoxelRelation.h"

namespace Phyxel::Core::VoxFound {

/// level: 0 cube, 1 subcube (sub = 0..2 per axis), 2 microcube (micro = 0..2 inside the subcube).
/// coverEmptyAxis (rehearsal run r8, decision (b)): see placementVoxelsForPlacing below. false = the partition.
inline void placementVoxelsImpl(glm::ivec3 cube, int level, glm::ivec3 sub, glm::ivec3 micro, std::vector<glm::ivec3>& out,
                                bool coverEmptyAxis) {
    // box in 1/72 m units: a cube 72, a subcube 24, a microcube 8
    glm::ivec3 lo = cube * 72;
    int size = 72;
    if (level >= 1) {
        lo += sub * 24;
        size = 24;
    }
    if (level >= 2) {
        lo += micro * 8;
        size = 8;
    }
    // voxel v (1/8 m = 9 units) has its centre at 9v + 4.5 units, i.e. (18v + 9) half-units; inside iff
    // 2 lo <= 18 v + 9 < 2 (lo + size)  <=>  ceil((2 lo - 9) / 18) <= v <= floor((2 (lo + size) - 10) / 18)
    auto ceilDiv = [](int a, int b) { return a >= 0 ? (a + b - 1) / b : -((-a) / b); };
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    glm::ivec3 v0, v1;
    for (int k = 0; k < 3; ++k) {
        v0[k] = ceilDiv(2 * lo[k] - 9, 18);
        v1[k] = floorDiv(2 * (lo[k] + size) - 10, 18);
        // no voxel centre inside the box on this axis (a microcube at index 4 of 9 in its cube: [32, 40) units holds
        // neither 31.5 nor 40.5): the voxel under the box's OWN centre (lo + size / 2 units = (2 lo + size) half-units)
        // (only a microcube can hold none: lo / size is then its world micro index, and the voxel is the one
        // WorldReads::occupiedMicro samples for it - the SAME function, MicroVoxelRelation.h; = floor((2 lo + size) / 18))
        if (coverEmptyAxis && v0[k] > v1[k]) v0[k] = v1[k] = voxelUnderMicroCentre(floorDiv(lo[k], size));
    }
    for (int x = v0.x; x <= v1.x; ++x)
        for (int y = v0.y; y <= v1.y; ++y)
            for (int z = v0.z; z <= v1.z; ++z) out.push_back({x, y, z});
}

/// CENTRE SAMPLING, the exact partition described at the top of this file: a box holding no voxel centre on an axis
/// gives NOTHING. This is what REMOVAL / erase uses (ObjectTemplateManager's micro erase) and what the
/// VoxFoundPlacementToVoxels tests pin (every voxel of a cube covered exactly once). UNCHANGED by run r8's decision (b).
inline void placementVoxels(glm::ivec3 cube, int level, glm::ivec3 sub, glm::ivec3 micro, std::vector<glm::ivec3>& out) {
    placementVoxelsImpl(cube, level, sub, micro, out, /*coverEmptyAxis=*/false);
}

/// PLACEMENT (rehearsal run r8, decision (b)). Measured in run r7: under the partition a microcube whose index in its
/// cube is 4 (of 0..8) holds no voxel centre on that axis and wrote nothing - every ninth row / column of a 1/9
/// placement (a door spur's centre column, one-micro-thick paving rows, fence slats) was missing from the world.
/// Here such a box writes, on that axis, the voxel under its OWN centre (voxel 4 of its cube - the voxel the
/// neighbouring index-5 microcube owns, and the one WorldReads::occupiedMicro samples for index 4). The result is a
/// UNION with the neighbours' voxels: every voxel the partition gives is still given, nothing is lost; the placement
/// is no longer a partition (a voxel may be given by two microcubes). Cubes and subcubes always hold a centre on
/// every axis and are identical under both functions.
/// REMOVAL / CLEAR SEMANTICS ARE NOT CHANGED: erasing goes through placementVoxels above, so erasing a lone index-4
/// microcube still erases nothing (its voxel is erased with its index-5 neighbour's). Left exactly as it was.
inline void placementVoxelsForPlacing(glm::ivec3 cube, int level, glm::ivec3 sub, glm::ivec3 micro, std::vector<glm::ivec3>& out) {
    placementVoxelsImpl(cube, level, sub, micro, out, /*coverEmptyAxis=*/true);
}

}  // namespace Phyxel::Core::VoxFound
