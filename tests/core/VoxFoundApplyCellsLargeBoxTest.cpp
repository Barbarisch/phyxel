// A 20 MB composite's cells span a 2780 x 19 x 4000 voxel box (211 M) - too large for applyCells' dense table - and the
// fallback binary-searched 11 M keys for every voxel of the box: 30 s of a cold load (feedback 2026-12-20, skytest).
// The large-box path now loads one 8^3 block's cells at a time; it must write exactly what the dense path writes.
#include "core/voxfound/RegionEdit.h"

#include "core/voxfound/Mesher.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <thread>

#include <vector>

using namespace Phyxel::Core::VoxFound;

namespace {
constexpr int kChunkVoxels = kChunkM * kVoxelsPerM;

RegionEdit regionOf(glm::ivec3 lo, glm::ivec3 hi) {   // all air
    RegionEdit e;
    e.begin(lo, hi, 4, true, 0u);
    e.setMaterialSets(CardSet{}, CardSet{});
    for (int cx = lo.x; cx <= hi.x; ++cx)
        for (int cy = lo.y; cy <= hi.y; ++cy)
            for (int cz = lo.z; cz <= hi.z; ++cz) {
        RegionChunk rc;
        rc.chunk = {cx, cy, cz};
        rc.originVoxel = rc.chunk * kChunkVoxels;
        rc.grid.resize({kChunkVoxels, kChunkVoxels, kChunkVoxels});
        rc.border.resize({kChunkVoxels, kChunkVoxels, kChunkVoxels}, false);
        e.addChunk(rc, {});
            }
    return e;
}
// chunks (-1,0,0) and (0,0,0): world voxels x [-256, 256), y, z [0, 256)
RegionEdit twoChunkRegion() { return regionOf({-1, 0, 0}, {0, 0, 0}); }

std::vector<uint64_t> sortedKeys(const std::vector<PackedFace>& v) {
    std::vector<uint64_t> k;
    for (const PackedFace& f : v) k.push_back(f.key());
    std::sort(k.begin(), k.end());
    return k;
}

std::vector<std::pair<glm::ivec3, uint8_t>> pattern() {
    std::vector<std::pair<glm::ivec3, uint8_t>> cells;
    for (int x = -200; x < 200; x += 3)
        for (int z = 1; z < 250; z += 5)
            for (int y = 10; y < 13; ++y) cells.push_back({{x, y + ((x + z) & 3), z}, uint8_t(1 + ((x * 31 + z) & 3))});
    cells.push_back({{-7, 40, 9}, 2});   // listed twice: the larger material wins on both paths
    cells.push_back({{-7, 40, 9}, 4});
    return cells;
}
}  // namespace

TEST(VoxFoundApplyCellsLargeBox, BlockTablePathWritesWhatTheDensePathWrites) {
    const auto cells = pattern();
    RegionEdit dense = twoChunkRegion();
    dense.applyCells(cells);   // box ~400 x 34 x 249 voxels: the dense table

    auto far = cells;          // the same cells plus two outside the region, stretching the box past 32 M voxels
    far.push_back({{9000, 5, 9000}, 1});
    far.push_back({{-9000, 0, -9000}, 1});
    RegionEdit sparse = twoChunkRegion();
    sparse.applyCells(far);

    ASSERT_EQ(dense.chunkCount(), sparse.chunkCount());
    for (size_t i = 0; i < dense.chunkCount(); ++i)
        EXPECT_TRUE(dense.dense(i).mat == sparse.dense(i).mat) << "chunk " << i << " differs between the two paths";
    EXPECT_EQ(sparse.voxelAt({-7, 40, 9}), 4) << "a repeated cell takes its largest material";
    EXPECT_EQ(sparse.voxelAt({-200, 10 + ((-200 + 1) & 3), 1}), uint8_t(1 + ((-200 * 31 + 1) & 3)));
    EXPECT_EQ(sparse.voxelAt({-199, 10, 1}), 0) << "an unlisted voxel stays air";
}

// The rows of many chunks are meshed on worker threads, then applied in chunk order: every chunk's faces must equal a
// full rebuild of its voxels and border, as on the one-by-one path.
TEST(VoxFoundApplyCellsLargeBox, ParallelChunkRowsEqualAFullRebuild) {
    RegionEdit e = regionOf({-1, 0, 0}, {0, 0, 1});   // four chunks
    std::vector<std::pair<glm::ivec3, uint8_t>> cells;
    for (int x = -240; x < 240; x += 2)
        for (int z = 3; z < 500; z += 7)
            for (int y = 250; y < 262; ++y)   // crosses no vertical seam; crosses x = 0 and z = 256
                if (((x + z + y) & 3) != 0) cells.push_back({{x, y - 10, z}, uint8_t(1 + ((x + z) & 1))});
    const RegionEdit::Stats st = e.applyCells(cells);
    EXPECT_EQ(st.chunksRebuilt, 4u);
    if (std::thread::hardware_concurrency() > 1) EXPECT_GT(st.rowsParallel, 1u) << "the rows ran on worker threads";
    for (size_t i = 0; i < e.chunkCount(); ++i) {
        const auto& c = e.chunk(i);
        std::vector<PackedFace> full;
        for (const Quad& q : meshRuns(e.dense(i), Edges(c.border), nullptr)) full.push_back(packFace(q));
        EXPECT_EQ(sortedKeys(c.faces), sortedKeys(full)) << "chunk " << i << ": incremental != full rebuild";
        EXPECT_FALSE(c.faces.empty()) << "chunk " << i;
    }
}
