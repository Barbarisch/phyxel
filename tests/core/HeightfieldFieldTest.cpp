// SolidTiledTerrain T1 (skytest 2026-12-21/22): a heightfield is placed as a FIELD -- its interior as whole 8^3 blocks,
// the surface band per voxel -- instead of a cell list. It must write exactly the world the cell writer writes,
// faces included, across a chunk border, with layers, a material map, clear_above and missing columns.
#include "core/voxfound/Heightfield.h"
#include "core/voxfound/RegionEdit.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <vector>

using namespace Phyxel::Core::VoxFound;

namespace {
constexpr int kChunkVoxels = kChunkM * kVoxelsPerM;

RegionEdit regionOf(glm::ivec3 lo, glm::ivec3 hi, uint8_t groundMat, int groundTop) {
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
    // pre-existing "generated" ground under part of the field, so clear_above and keep are exercised
    e.applyBox({-60, 0, 0}, {-1, groundTop, 70}, groundMat);
    return e;
}

HeightfieldSpec field() {
    HeightfieldSpec s;
    s.origin = {-45, 3};   // not block aligned, crosses the x = 0 chunk border
    s.w = 50; s.d = 41; s.cell = 2;
    s.baseY = 5;
    s.tops.resize(size_t(s.w) * size_t(s.d));
    for (int j = 0; j < s.d; ++j)
        for (int i = 0; i < s.w; ++i)
            s.tops[size_t(j) * s.w + i] = 60 + ((i * 7 + j * 3) % 13) + (i > 30 ? 20 : 0);
    s.tops[5] = HeightfieldSpec::kNoColumn;   // a hole
    s.tops[s.w * 20 + 20] = HeightfieldSpec::kNoColumn;
    s.layers = {{"Grass", 1}, {"Dirt", 3}};
    s.fill = "Stone";
    s.palette = {"Gravel"};
    s.materialMap.assign(s.tops.size(), 0);
    for (int i = 0; i < s.w; ++i) s.materialMap[size_t(10) * s.w + i] = 1;   // a road row
    s.clearAbove = 4;
    return s;
}

int materialIndex(const std::string& n, std::string*) {
    if (n == "Grass") return 1;
    if (n == "Dirt") return 2;
    if (n == "Stone") return 3;
    if (n == "Gravel") return 4;
    return -1;
}
}  // namespace

TEST(HeightfieldField, EqualsTheCellWriterVoxelForVoxelAndFaceForFace) {
    const HeightfieldSpec s = field();
    RegionEdit cells = regionOf({-1, 0, 0}, {0, 0, 0}, 2, 70);
    std::vector<std::pair<glm::ivec3, uint8_t>> list;
    ASSERT_EQ(heightfieldCells(s, materialIndex, [&](glm::ivec3 p, uint8_t m) { list.push_back({p, m}); }), "");
    cells.applyCells(list);

    RegionEdit bulk = regionOf({-1, 0, 0}, {0, 0, 0}, 2, 70);
    HeightfieldField f;
    ASSERT_EQ(heightfieldField(s, materialIndex, f), "");
    glm::ivec3 lo, hi;
    ASSERT_TRUE(heightfieldVoxelBox(s, lo, hi));
    const RegionEdit::Stats st = bulk.applyField(lo, hi, f.voxel, f.block);
    EXPECT_GT(st.blocksFilled, 50u) << "the interior is written as whole blocks";

    ASSERT_EQ(cells.chunkCount(), bulk.chunkCount());
    for (size_t i = 0; i < cells.chunkCount(); ++i) {
        EXPECT_TRUE(cells.dense(i).mat == bulk.dense(i).mat) << "chunk " << i << " voxels differ";
        EXPECT_EQ(cells.chunk(i).faces.size(), bulk.chunk(i).faces.size()) << "chunk " << i << " faces differ";
    }
}

TEST(HeightfieldField, EveryColumnIsSolidFromBaseToTop) {
    const HeightfieldSpec s = field();
    RegionEdit bulk = regionOf({-1, 0, 0}, {0, 0, 0}, 2, 0);
    HeightfieldField f;
    ASSERT_EQ(heightfieldField(s, materialIndex, f), "");
    glm::ivec3 lo, hi;
    ASSERT_TRUE(heightfieldVoxelBox(s, lo, hi));
    bulk.applyField(lo, hi, f.voxel, f.block);
    for (int j = 0; j < s.d; j += 3)
        for (int i = 0; i < s.w; i += 3) {
            const int32_t top = s.tops[size_t(j) * s.w + i];
            if (top == HeightfieldSpec::kNoColumn) continue;
            const int x = s.origin.x + i * s.cell, z = s.origin.y + j * s.cell;
            for (int y = s.baseY; y < top; ++y) ASSERT_NE(bulk.voxelAt({x, y, z}), 0) << x << "," << y << "," << z;
            EXPECT_EQ(bulk.voxelAt({x, top, z}), 0);
        }
}

// Deferred faces (feedback 2026-12-26 skytest: a chunk under N overlapping tiles was re-meshed N times during a
// definition load). Overlapping edits with the rebuild deferred, then one flush, must give exactly the world that
// rebuilding after every edit gives: voxels, faces (as a set), connectivity -- across a chunk border, adds AND removals.
TEST(HeightfieldField, DeferredFaceRebuildEqualsRebuildingAfterEveryEdit) {
    auto edits = [](RegionEdit& e) {
        e.applyBox({-40, 10, 5}, {20, 40, 30}, 3);    // a slab across x = 0
        e.applyBox({-30, 20, 10}, {10, 35, 25}, 0);   // a hollow carved into it
        std::vector<std::pair<glm::ivec3, uint8_t>> cells;
        for (int x = -35; x <= 15; x += 3)
            for (int z = 0; z <= 40; z += 2) cells.push_back({{x, 41, z}, uint8_t(1 + (x & 1))});
        e.applyCells(cells);                           // a scatter on top, partly overlapping
        e.applyBox({-5, 0, 0}, {5, 60, 60}, 4);        // a wall through all of it
    };
    RegionEdit now = regionOf({-1, 0, 0}, {0, 0, 0}, 2, 70);
    edits(now);
    RegionEdit later = regionOf({-1, 0, 0}, {0, 0, 0}, 2, 70);
    later.setDeferFaces(true);
    const size_t facesBefore = later.chunk(0).faces.size() + later.chunk(1).faces.size();
    edits(later);
    EXPECT_EQ(later.chunk(0).faces.size() + later.chunk(1).faces.size(), facesBefore)
        << "nothing is re-meshed while deferred";
    EXPECT_EQ(later.deferredChunks(), 2u);
    const RegionEdit::Stats st = later.flushDeferredFaces();
    EXPECT_EQ(st.chunksRebuilt, 2u) << "each chunk is rebuilt once";
    EXPECT_FALSE(later.deferFaces());
    EXPECT_EQ(later.deferredChunks(), 0u);

    ASSERT_EQ(now.chunkCount(), later.chunkCount());
    for (size_t i = 0; i < now.chunkCount(); ++i) {
        EXPECT_TRUE(now.dense(i).mat == later.dense(i).mat) << "chunk " << i << " voxels differ";
        std::vector<uint64_t> a, b;
        for (const auto& f : now.chunk(i).faces) a.push_back(f.key());
        for (const auto& f : later.chunk(i).faces) b.push_back(f.key());
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        EXPECT_EQ(a, b) << "chunk " << i << " faces differ";
        EXPECT_TRUE(now.chunk(i).connect == later.chunk(i).connect) << "chunk " << i << " connectivity differs";
    }
}
