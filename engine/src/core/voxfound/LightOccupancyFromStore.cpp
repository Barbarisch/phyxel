// docs/VoxelFoundationPlan.md F7.3b -- see LightOccupancyFromStore.h.
#include "core/voxfound/LightOccupancyFromStore.h"

namespace Phyxel::Core::VoxFound {

using Graphics::ChunkLightOccupancy;

Graphics::ChunkLightOccupancy lightOccupancyOf(const BlockStore& s) {
    ChunkLightOccupancy out;
    auto setBit = [](std::array<uint32_t, ChunkLightOccupancy::kCubeWords>& w, int i) {
        w[size_t(i) >> 5] |= 1u << (i & 31);
    };
    // the voxel (0..7) under micro cell m's centre (0..8) inside one block: floor((m + 0.5) / 9 * 8)
    int under[9];
    for (int m = 0; m < 9; ++m) under[m] = (16 * m + 8) / 18;
    // TreeSystemPlan phase 4 (re-stamp budget, 2026-12-08): a forest chunk took ~15 ms here (729 store lookups per mixed
    // block; the swap of a 32-chunk re-stamp cost one 385 ms frame). A mixed block is read from its 512 materials
    // directly through a fixed table of the 729 sample indices (same samples, same order -- LightOccupancyFastEqualsRef)
    static const auto kSample = [] {
        std::array<std::pair<uint16_t, uint16_t>, 729> t{};   // (material index in the block, micro bit)
        int u[9];
        for (int m = 0; m < 9; ++m) u[m] = (16 * m + 8) / 18;
        size_t k = 0;
        for (int mx = 0; mx < 9; ++mx)
            for (int my = 0; my < 9; ++my)
                for (int mz = 0; mz < 9; ++mz)
                    t[k++] = {uint16_t(u[mz] + 8 * (u[my] + 8 * u[mx])), uint16_t(ChunkLightOccupancy::microIndex({mx, my, mz}))};
        return t;
    }();
    std::array<uint32_t, ChunkLightOccupancy::kMicroWordsPerCube> micro{};
    for (int x = 0; x < 32; ++x)   // x, y, z order: ascending cube index (z + y*32 + x*1024), as the shader requires
        for (int y = 0; y < 32; ++y)
            for (int z = 0; z < 32; ++z) {
                const glm::ivec3 b(x, y, z);
                const int n = s.blockSolidCount(b);
                if (n == 0) continue;
                const int ci = ChunkLightOccupancy::cubeIndex(b);
                if (n == 512) {
                    setBit(out.solid, ci);
                    continue;
                }
                micro.fill(0u);
                bool any = false;
                if (const uint8_t* mat = s.detailedMaterials(b)) {
                    for (const auto& [vi, bit] : kSample)
                        if (mat[vi]) {
                            micro[size_t(bit) >> 5] |= 1u << (bit & 31);
                            any = true;
                        }
                } else {   // a uniform entry holding 1..511 solid voxels cannot happen; kept exact anyway
                    const glm::ivec3 o = b * 8;
                    for (int mx = 0; mx < 9; ++mx)
                        for (int my = 0; my < 9; ++my)
                            for (int mz = 0; mz < 9; ++mz)
                                if (s.at(o + glm::ivec3(under[mx], under[my], under[mz]))) {
                                    const int bit = ChunkLightOccupancy::microIndex({mx, my, mz});
                                    micro[size_t(bit) >> 5] |= 1u << (bit & 31);
                                    any = true;
                                }
                }
                if (!any) continue;
                setBit(out.mixed, ci);
                out.mixedCubeIdx.push_back(uint32_t(ci));
                out.microWords.insert(out.microWords.end(), micro.begin(), micro.end());
            }
    return out;
}

}  // namespace Phyxel::Core::VoxFound
