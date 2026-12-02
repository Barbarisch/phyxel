#include <gtest/gtest.h>

#include <utility>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

#include "core/voxfound/StorageLab.h"   // PORT(voxfound): forEachRegionChunk, the switched world's chunk generation
#include "core/WaterOccupancy.h"   // WaterSpan (PORT(voxfound): the rig's cache warm-up)
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"

using namespace Phyxel;

// ============================================================================
// ColumnCacheTest: the streaming workers' column-cache behaviour, reproduced without the engine.
// MEASURED in the engine (docs/evidence/worldforge_v2/m1e_cpu_profile_summary.json, 2026-10-20):
// each generated chunk sampled 32.06 FRESH 32x32 column blocks (column-cache misses), cpu/wall
// 0.96, meso bakes 0 — the whole 100 ms/chunk of column time was cache thrash, not slow columns
// (the bench measures 1.9 us per column). Cause: the water-span batch pads a chunk by
// kWaterExtentSteps (256) on every side = a 19x19-block neighbourhood per chunk, the column cache is a
// 512-entry FIFO, and under the camera-priority wanted order split across three workers the FIFO
// evicts the hot centre blocks first (WorldGenerator.cpp's own comment predicted the failure).
//
// Rig: a worker's view of streaming — the 17x17 chunk columns around the gate pose, 3 vertical
// bands, sorted by distance from the camera (the manager's priority), every third chunk to THIS
// worker. Fresh blocks per generated chunk must stay near 1 (its own column, first time) plus the
// padded frontier; the first version of the cache measured ~32.
// ============================================================================
namespace {
WorldRecipe baselineRecipe() {
    WorldRecipe r;
    r.version = 2;
    r.type = "Perlin";
    r.seed = 20260816u;
    r.worldforge.enabled = true;
    r.worldforge.siteCount = 8;
    r.worldforge.regionRadius = 2048;
    r.worldforge.minSpacing = 400;
    r.creekCarve = true;
    return r;
}

// PORT(voxfound): was `Chunk c; c.initializeForLoading(); gen.generateChunk(c, cc);` compared by Chunk::getCubeCount();
// now ONE engine chunk generated through forEachRegionChunk (what WorldStore::fromRegion and the switched world call)
// and compared by its 256^3 material grid, because Chunk and WorldGenerator::generateChunk were deleted on main.
// "Generates the same chunk" is now voxel-for-voxel equality of the grid - stricter than the cube count it replaces.
struct GeneratedChunk {
    std::vector<uint8_t> mat;
    std::vector<std::string> palette;
    long long solid = 0;
    bool operator==(const GeneratedChunk& o) const { return mat == o.mat && palette == o.palette; }
};
GeneratedChunk generateOne(WorldGenerator& gen, const glm::ivec3& cc) {
    GeneratedChunk out;
    Core::VoxFound::forEachRegionChunk(gen, cc, cc, nullptr,
                                       [&](const Core::VoxFound::RegionChunk& rc, const std::vector<std::string>& pal) {
                                           out.mat = rc.grid.mat;
                                           out.palette = pal;
                                       });
    for (const uint8_t m : out.mat) if (m) ++out.solid;
    // PORT(voxfound), after run 1 of the ported file (all three tests below stopped at their own control: "the rig did
    // not populate the column cache", sizes 0 and 0): main's region generation samples the terrain WITHOUT the
    // generator's column / surface LRU caches, which the deleted generateChunk went through. The caches still exist and
    // still have live users on main - columnsForChunk (the column cache; reached here through main's own test hook
    // columnsForChunkForTest, as WaterGeneratedContainmentTest does) and waterSpansForBlock (the surface-block cache) -
    // so the rig now touches both for the chunk's column after generating it. The subject of the tests is unchanged:
    // a copied / assigned / moved generator owns every cache iterator it holds.
    (void)gen.columnsForChunkForTest(glm::ivec2(cc.x, cc.z));
    std::vector<WaterSpan> spans;
    std::vector<uint8_t> hasSpan;
    gen.waterSpansForBlock(cc.x * 32, cc.z * 32, 32, 32, spans, hasSpan);
    return out;
}
}  // namespace

// PORT-TODO(voxfound): DISABLED. It asserted that a streaming WORKER calling WorldGenerator::generateChunk samples
// at most the analytic floor of fresh 32 x 32 column blocks per chunk - (17 x 17 own columns + the 33 x 33 area the
// per-chunk WATER-SPAN batch pads by kWaterExtentSteps) / chunks generated. generateChunk and its per-chunk water-span
// batch were deleted on main (D4); the switched world generates by region (forEachRegionChunk: the chunk + a 1 m
// margin) and the analytic floor above describes a code path that no longer exists. It needs: the column-block
// arithmetic of main's region generation derived afresh, and a new floor. The original body is kept below, uncompiled.
TEST(ColumnCacheTest, DISABLED_AWorkerStreamingTheGatePoseSamplesFewFreshBlocksPerChunk) {
#if 0   // PORT-TODO(voxfound): the original body (uses the deleted Chunk / generateChunk)
    WorldGenerator base(WorldGenerator::GenerationType::Perlin, 20260816u);
    base.applyRecipe(baselineRecipe());
    WorldGenerator worker = base;   // the worker's private copy, its own column cache
    const int ccx = 300 / 32, ccz = -1400 / 32;
    const int bandY = 69 / 32;      // the gate pose's surface band
    std::vector<glm::ivec3> wanted;
    for (int dz = -8; dz <= 8; ++dz)
        for (int dx = -8; dx <= 8; ++dx)
            for (int dy = -1; dy <= 1; ++dy) wanted.emplace_back(ccx + dx, bandY + dy, ccz + dz);
    std::sort(wanted.begin(), wanted.end(), [&](const glm::ivec3& a, const glm::ivec3& b) {
        const float da = std::hypot(float(a.x - ccx), float(a.z - ccz)), db = std::hypot(float(b.x - ccx), float(b.z - ccz));
        return da < db;
    });
    const uint64_t blocks0 = WorldGenerator::columnBlocksThisThread();
    int generated = 0;
    for (size_t i = 0; i < wanted.size(); i += 3) {   // worker 0 of 3
        auto chunk = std::make_unique<Chunk>(wanted[i] * 32);
        chunk->initializeForLoading();
        worker.generateChunk(*chunk, wanted[i]);
        ++generated;
    }
    const double perChunk = static_cast<double>(WorldGenerator::columnBlocksThisThread() - blocks0) / generated;
    // The floor is ANALYTIC, not fitted: every block this worker touches is sampled exactly once by a
    // working cache — its own 17x17 columns plus the water-span padding (kWaterExtentSteps = 256 u =
    // 8 blocks each side -> 33x33 padded area) — divided by the chunks it generates. With the FIFO
    // the measured figure was 32 in the engine; a cache that keeps the padded neighbourhood resident
    // can only pay the floor. 10 % slack for the band-interleaved order.
    const double floorBlocks = (17.0 * 17.0 + 33.0 * 33.0) / generated;
    std::printf("[ column cache ] %d chunks generated by one of three workers: %.2f fresh column blocks per chunk (analytic floor %.2f)\n",
                generated, perChunk, floorBlocks);
    EXPECT_LE(perChunk, floorBlocks * 1.1) << perChunk << " fresh blocks per chunk vs the floor " << floorBlocks
                                           << ": the column cache is thrashing (engine measured 32.06 with the FIFO)";
#endif
    FAIL() << "PORT-TODO(voxfound): not ported - see the comment above this test";
}

// The Release editor died in L4 run 12 (2026-11-10, crashes/crash_20261110_103834.txt): an access violation in
// list::splice <- surfaceBlockForChunk <- generateChunk on a streaming WORKER. The LRU caches keep a list iterator in
// each map entry and the worker generators are member-wise copies of the live one - a copy taken while the source's
// cache is populated holds iterators into the SOURCE's lists. The invariant: a copy owns every iterator it holds (it
// starts empty), and it generates the same chunk as its source after the source is gone. Controls: the rig does
// populate the source's caches, and the check passes on the source itself.
TEST(ColumnCacheTest, ACopiedGeneratorOwnsItsCacheIterators) {
    auto base = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
    base->applyRecipe(baselineRecipe());
    const glm::ivec3 cc(300 / 32, 69 / 32, -1400 / 32);
    const GeneratedChunk first = generateOne(*base, cc);   // PORT(voxfound): see generateOne
    ASSERT_GT(first.solid, 0) << "the rig generated an empty chunk - the equality below would say nothing";
    std::printf("[ column cache ] source after one chunk: column cache %zu, surface cache %zu\n", base->columnCacheSize(), base->surfaceCacheSize());
    ASSERT_GT(base->columnCacheSize(), 0u) << "the rig did not populate the column cache";
    ASSERT_GT(base->surfaceCacheSize(), 0u) << "the rig did not populate the surface cache";
    ASSERT_TRUE(base->cachesSelfConsistent()) << "control: the source owns its own iterators";

    WorldGenerator copy = *base;
    std::printf("[ column cache ] the copy: column cache %zu, surface cache %zu, self-consistent %d\n", copy.columnCacheSize(), copy.surfaceCacheSize(), copy.cachesSelfConsistent() ? 1 : 0);
    ASSERT_TRUE(copy.cachesSelfConsistent()) << "the copy holds " << copy.columnCacheSize() << " column / " << copy.surfaceCacheSize()
                                             << " surface entries whose LRU iterators point into the SOURCE's lists";
    WorldGenerator assigned(WorldGenerator::GenerationType::Perlin, 1u);
    assigned = *base;
    ASSERT_TRUE(assigned.cachesSelfConsistent()) << "copy ASSIGNMENT carries the source's iterators";

    base.reset();   // the source is gone: anything the copy still held of it would dangle
    for (int pass = 0; pass < 3; ++pass) {   // miss, then two hits (the splice path)
        const GeneratedChunk again = generateOne(copy, cc);
        EXPECT_TRUE(again == first) << "pass " << pass << ": the copy generates a different chunk (solid voxels " << again.solid << " vs " << first.solid << ")";   // PORT(voxfound): was getCubeCount() equality, now the whole voxel grid
        EXPECT_TRUE(copy.cachesSelfConsistent()) << "pass " << pass;
    }
    EXPECT_GT(copy.columnCacheSize(), 0u);
}

// Audit 2026-11-10: the copy-ASSIGNMENT check above sits behind the copy's ASSERT, so it was never seen red. Its own
// test: an assigned-to generator that already holds entries of its own must end owning every iterator it holds.
TEST(ColumnCacheTest, ACopyAssignedGeneratorOwnsItsCacheIterators) {
    auto base = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
    base->applyRecipe(baselineRecipe());
    const glm::ivec3 cc(300 / 32, 69 / 32, -1400 / 32);
    const GeneratedChunk first = generateOne(*base, cc);   // PORT(voxfound): see generateOne
    ASSERT_GT(first.solid, 0) << "the rig generated an empty chunk - the equality below would say nothing";
    ASSERT_GT(base->surfaceCacheSize(), 0u) << "the rig did not populate the surface cache";

    WorldGenerator assigned(WorldGenerator::GenerationType::Perlin, 20260816u);
    assigned.applyRecipe(baselineRecipe());
    const glm::ivec3 other(cc.x + 3, cc.y, cc.z);
    (void)generateOne(assigned, other);   // the target holds its own entries before the assignment
    ASSERT_TRUE(assigned.cachesSelfConsistent());
    assigned = *base;
    std::printf("[ column cache ] assigned: column cache %zu, surface cache %zu, self-consistent %d\n", assigned.columnCacheSize(), assigned.surfaceCacheSize(), assigned.cachesSelfConsistent() ? 1 : 0);
    ASSERT_TRUE(assigned.cachesSelfConsistent()) << "copy ASSIGNMENT left " << assigned.surfaceCacheSize()
                                                 << " surface entries whose LRU iterators point into the SOURCE's lists";
    base.reset();
    for (int pass = 0; pass < 2; ++pass) {
        const GeneratedChunk again = generateOne(assigned, cc);
        EXPECT_TRUE(again == first) << "pass " << pass << " (solid voxels " << again.solid << " vs " << first.solid << ")";   // PORT(voxfound): was getCubeCount() equality, now the whole voxel grid
        EXPECT_TRUE(assigned.cachesSelfConsistent()) << "pass " << pass;
    }
}

// ...and a MOVED generator (the header says a move keeps the caches: list nodes and map values move with their
// owners). Whatever it keeps, it must own, and it must generate the source's chunk.
TEST(ColumnCacheTest, AMovedGeneratorKeepsAConsistentCache) {
    auto base = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 20260816u);
    base->applyRecipe(baselineRecipe());
    const glm::ivec3 cc(300 / 32, 69 / 32, -1400 / 32);
    const GeneratedChunk first = generateOne(*base, cc);   // PORT(voxfound): see generateOne
    ASSERT_GT(first.solid, 0) << "the rig generated an empty chunk - the equality below would say nothing";
    const size_t surfaceBefore = base->surfaceCacheSize();
    ASSERT_GT(surfaceBefore, 0u);

    WorldGenerator moved(std::move(*base));
    std::printf("[ column cache ] moved: column cache %zu, surface cache %zu (source held %zu), self-consistent %d\n", moved.columnCacheSize(), moved.surfaceCacheSize(), surfaceBefore, moved.cachesSelfConsistent() ? 1 : 0);
    ASSERT_TRUE(moved.cachesSelfConsistent()) << "the moved generator holds iterators it does not own";
    base.reset();
    for (int pass = 0; pass < 2; ++pass) {
        const GeneratedChunk again = generateOne(moved, cc);
        EXPECT_TRUE(again == first) << "pass " << pass << " (solid voxels " << again.solid << " vs " << first.solid << ")";   // PORT(voxfound): was getCubeCount() equality, now the whole voxel grid
        EXPECT_TRUE(moved.cachesSelfConsistent()) << "pass " << pass;
    }
}

