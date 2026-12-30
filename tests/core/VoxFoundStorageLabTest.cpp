// VoxFoundStorageLabTest — docs/VoxelFoundationPlan.md §3 + §8 storage lab (F0 skeleton).
//
// Areas: the engine's terrain generator (WorldGenerator Perlin / Mountains, fixed seeds) sampled at 1/8 m by
// buildTerrainArea — engine-generated, not hand-placed; flora and structures are not in it yet (they are on
// thirds today and arrive with the content conversion, FC). Each area is one chunk footprint (32 x 32 m).
//
// Green now: the area is built as specified, and its block statistics are MEASURED (the §3.5a memory
// estimate was a guess; this replaces it with data for bare terrain). Prediction written in §3.5a before
// measuring: ~1-3 detailed blocks per block column on terrain.
// F1 (written red against the F0 stub, then built): the BlockStore equals the dense reference, collapses
// uniform blocks like the reference says it should, stays within the memory estimate, and keeps all of that
// under random edit churn.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <set>

#include "core/ChunkBlobCodec.h"
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"
#include "core/voxfound/RegionEdit.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {

// An area covering the terrain surface of the 32 x 32 m footprint at (x0, z0), 8 m below the lowest ground to
// 8 m above the highest.
VoxelArea surfaceArea(WorldGenerator& gen, int x0, int z0) {
    float lo = std::numeric_limits<float>::max(), hi = -lo;
    for (int x = x0 - 1; x <= x0 + 32; ++x)
        for (int z = z0 - 1; z <= z0 + 32; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            lo = std::min(lo, h);
            hi = std::max(hi, h);
        }
    const int y0 = int(std::floor(lo)) - 8;
    const int y1 = int(std::ceil(hi)) + 8;
    return buildTerrainArea(gen, {x0, y0, z0}, {32, y1 - y0, 32});
}

TEST(VoxFoundStorageLab, EmptyWorldProducesOnlyAirAtAnyElevation) {
    WorldGenerator gen(WorldGenerator::GenerationType::Empty, 7u);
    for (const glm::ivec3 origin : {glm::ivec3{-32, -2000000, 64}, glm::ivec3{0, 0, 0},
                                    glm::ivec3{96, 1000000, -32}}) {
        const VoxelArea area = buildTerrainArea(gen, origin, {2, 2, 2});
        EXPECT_EQ(area.palette, std::vector<std::string>{"air"});
        EXPECT_TRUE(std::all_of(area.grid.mat.begin(), area.grid.mat.end(),
                                [](uint8_t material) { return material == 0; }));
    }
    EXPECT_LT(gen.sampleSurface(0, 0).bedHeight, -999999.0f);
}

TEST(VoxFoundStorageLab, EmptyAuthoredRegionStartsSparseWithoutDenseGeneration) {
    RegionEdit region;
    const glm::ivec3 lo{0, 0, 0};
    const glm::ivec3 hi{3, 1, 3};
    region.begin(lo, hi, 4, true, 0);

    for (int x = lo.x; x <= hi.x; ++x)
        for (int y = lo.y; y <= hi.y; ++y)
            for (int z = lo.z; z <= hi.z; ++z)
                region.addEmptyChunk({x, y, z});

    ASSERT_EQ(region.chunkCount(), 32u);
    EXPECT_LT(region.bytes(), 64u * 1024u * 1024u);
    for (size_t i = 0; i < region.chunkCount(); ++i) {
        const auto& chunk = region.chunk(i);
        EXPECT_EQ(chunk.store.dim(), glm::ivec3(256));
        EXPECT_EQ(chunk.store.detailedBlocks(), 0u);
        EXPECT_EQ(chunk.store.get({0, 0, 0}), 0);
        EXPECT_EQ(chunk.store.get({255, 255, 255}), 0);
        EXPECT_EQ(chunk.connect,
                  connectivityFromBlocking(chunk.store.dim() / kBlock, chunk.blocking));
    }
}

TEST(VoxFoundStorageLab, EmptyAuthoredRegionAcceptsEditsAcrossChunkBorders) {
    RegionEdit region;
    region.begin({0, 0, 0}, {1, 0, 0}, 4, true, 0);
    region.addEmptyChunk({0, 0, 0});
    region.addEmptyChunk({1, 0, 0});

    const RegionEdit::Stats stats = region.applyBox({255, 1, 1}, {256, 1, 1}, 1);

    EXPECT_EQ(stats.voxelsChanged, 2u);
    EXPECT_TRUE(region.chunk(0).border.solid(0, 1, 1, 1));
    EXPECT_TRUE(region.chunk(1).border.solid(0, -1, 1, 1));
}

struct Named {
    const char* name;
    WorldGenerator::GenerationType type;
    uint32_t seed;
    int x, z;
};
const Named kAreas[] = {
    {"perlin s7 (0,0)", WorldGenerator::GenerationType::Perlin, 7u, 0, 0},
    {"perlin s7 (512,-256)", WorldGenerator::GenerationType::Perlin, 7u, 512, -256},
    {"perlin s12345 (-1024,768)", WorldGenerator::GenerationType::Perlin, 12345u, -1024, 768},
    {"mountains s7 (0,0)", WorldGenerator::GenerationType::Mountains, 7u, 0, 0},
    {"mountains s7 (2048,1024)", WorldGenerator::GenerationType::Mountains, 7u, 2048, 1024},
};

}  // namespace

TEST(VoxFoundStorageLab, TerrainAreaFollowsTheEngineGround) {
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    const VoxelArea a = surfaceArea(gen, 0, 0);
    ASSERT_GT(a.grid.solidCount(), 0u);
    ASSERT_GE(a.palette.size(), 2u);
    // at every metre column centre the 1/8 m ground top is within half a metre (+ one voxel) of today's cube top
    const glm::ivec3 o = a.originVoxel / kVoxelsPerM;
    double worst = 0;
    for (int mx = 0; mx < 32; ++mx)
        for (int mz = 0; mz < 32; ++mz) {
            const auto c = gen.sampleSurface(o.x + mx, o.z + mz);
            const int vx = mx * 8 + 4, vz = mz * 8 + 4;
            int top = -1;
            for (int vy = 0; vy < a.grid.dim.y; ++vy)
                if (a.grid.mat[a.grid.idx({vx, vy, vz})] != 0) top = vy;
            ASSERT_GE(top, 0);
            const double ourTop = double(o.y) + double(top + 1) / kVoxelsPerM;
            const double todayTop = double(c.surfaceY + 1);
            worst = std::max(worst, std::abs(ourTop - todayTop));
        }
    std::printf("[storage lab] worst |1/8 m ground top - today's cube top| at column centres: %.3f m\n", worst);
    EXPECT_LE(worst, 0.5 + 1.0 / kVoxelsPerM + 1e-6);
}

// F2.19 (the F2 gate re-run found it): the top 1/8 m voxel of every column is the column's SURFACE material, as
// today's top cube is. Red before the fix: where the smooth ground had just crossed a whole metre, the top voxels sat
// in the metre below floor(h + 0.5) and counted depth 1 (Dirt): dirt stripes along every contour line.
TEST(VoxFoundStorageLab, TopVoxelOfEveryColumnIsTheSurfaceMaterial) {
    for (const Named& n : kAreas) {
        WorldGenerator gen(n.type, n.seed);
        const VoxelArea a = surfaceArea(gen, n.x, n.z);
        const glm::ivec3 o = a.originVoxel / kVoxelsPerM;
        size_t wrong = 0, columns = 0;
        for (int vx = 0; vx < a.grid.dim.x; ++vx)
            for (int vz = 0; vz < a.grid.dim.z; ++vz) {
                int top = -1;
                for (int vy = a.grid.dim.y - 1; vy >= 0; --vy)
                    if (a.grid.mat[a.grid.idx({vx, vy, vz})] != 0) { top = vy; break; }
                ASSERT_GE(top, 0);
                const auto c = gen.sampleSurface(o.x + vx / kVoxelsPerM, o.z + vz / kVoxelsPerM);
                ++columns;
                if (a.palette[a.grid.mat[a.grid.idx({vx, top, vz})]] != c.surfaceMat) ++wrong;
            }
        std::printf("[storage lab] %s: top voxel not the surface material in %zu of %zu columns\n", n.name, wrong,
                    columns);
        EXPECT_EQ(wrong, 0u) << n.name;
    }
}

TEST(VoxFoundStorageLab, MeasuredBlockStatisticsOnGeneratedTerrain) {
    for (const Named& n : kAreas) {
        WorldGenerator gen(n.type, n.seed);
        const VoxelArea a = surfaceArea(gen, n.x, n.z);
        const BlockStats s = blockStats(a.grid);
        const double perCol = double(s.detailed) / double(s.blockColumns);
        const double dense = double(a.grid.size());
        std::printf("[storage lab] %-26s %3d m tall: %6zu blocks, %5zu detailed (%.2f per block column), %6zu air, "
                    "%6zu solid; est %.2f MB vs dense %.2f MB (%.1fx); materials %zu\n",
                    n.name, a.grid.dim.y / kVoxelsPerM, s.blocks, s.detailed, perCol, s.uniformAir, s.uniformSolid,
                    s.estimatedBytes() / 1e6, dense / 1e6, dense / double(s.estimatedBytes()), a.palette.size() - 1);
        EXPECT_EQ(s.blocks, s.uniformAir + s.uniformSolid + s.detailed);
        EXPECT_GT(s.detailed, 0u);
    }
}

// The §3.5a prediction was "~1-3 detailed blocks per block column". First run (2026-11-10, this file):
// Perlin 0.86 / 0.98 / 1.06, Mountains 1.42 / 2.25 — the LOWER bound was wrong (bare terrain is cheaper than
// predicted); recorded in the plan. What the memory budget relies on is the UPPER bound, which held, so that is
// what stays asserted, on every area. Bare terrain only: flora, structures and water will raise it (FC/F1).
// F2.19 (material layers counted from the metre holding the top voxel): 1.06 / 0.96 / 0.75, Mountains 1.46 / 2.30.
// (Counting depth continuously below the smooth top instead took them to 2.0-4.0: the layer boundaries left the
// metre planes and cut through blocks.)
TEST(VoxFoundStorageLab, PredictionTerrainHasAtMostThreeDetailedBlocksPerColumn) {
    for (const Named& n : kAreas) {
        WorldGenerator gen(n.type, n.seed);
        const BlockStats s = blockStats(surfaceArea(gen, n.x, n.z).grid);
        const double perCol = double(s.detailed) / double(s.blockColumns);
        EXPECT_GT(perCol, 0.5) << n.name;
        EXPECT_LE(perCol, 3.0) << n.name;
    }
}

// ---- Flora (FC generators -> storage cost) ----------------------------------------------------
// The shipped biomes (resources/biomes.json, found by walking up from the working directory: the test binary
// runs in build/tests, where the generator's CWD-relative load finds nothing and falls back to built-in biomes;
// the F0 terrain numbers above were measured that way). Trees: the engine's planFlora, stamped from the
// tree_forge --grid 8 library (resources/templates_g8/nature, generator output). Pooled plants with no grid-8
// template yet (gen_tree.py bushes, hand-authored fern/apple/flower, "voxel matrix" shrubs) are counted as
// missing and NOT stamped, so these numbers are a lower bound for undergrowth.
//
// PREDICTION (written 2026-11-11 before the first run): in a footprint holding >= 10 stamped trees, flora
// raises detailed blocks per column from ~1 to 4-10, and the estimated store for the chunk footprint stays
// <= 6 MB (which keeps a 256 m radius, ~200 footprints, near 1.2 GB: inside the §3.5a 3 GB budget).

namespace {
std::string repoRoot() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "biomes.json") && fs::exists(p / "resources" / "templates_g8")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
}  // namespace

TEST(VoxFoundStorageLab, MeasuredFloraCostOnShippedBiomes) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty()) << "repo root (resources/biomes.json + resources/templates_g8) not found from cwd";
    const std::string dir = root + "/resources/templates_g8/nature";
    struct Spot { std::string name; WorldGenerator::GenerationType type; uint32_t seed; int x, z; };
    std::vector<Spot> spots;
    for (const Named& n : kAreas) spots.push_back({n.name, n.type, n.seed, n.x, n.z});
    // plus the first footprints along a line (every 160 m) whose plan holds >= 10 pool trees (selected on the
    // INPUT: tree count; the measured cost is not looked at when choosing)
    {
        WorldGenerator g(WorldGenerator::GenerationType::Perlin, 7u);
        ASSERT_TRUE(g.loadBiomes(root + "/resources/biomes.json"));
        g.applyRecipe(WorldRecipe::fromJson(g.makeRecipe().toJson()));   // TreeSystemPlan phase 6: forge-v2 is the only flora generator -- a generator plants only with its recipe applied
        int found = 0;
        for (int k = 0; k < 64 && found < 3; ++k) {
            const int x = k * 160, z = 96;
            const auto plan = g.planFlora(x, z, x + 31, z + 31, 0);
            int trees = 0;
            // phase 6: forge-v2 plants (no pool templates); a footprint is "forested" at >= 5 TREES by species form --
            // forge-v2's age-dependent spacing holds fewer per 32 m than pool-v1 did (selection input, not a claim)
            for (const auto& p : plan) {
                const auto* sp = g.floraSpecies() ? g.floraSpecies()->find(p.species) : nullptr;
                trees += sp && sp->form == Phyxel::Core::VoxFound::GrowthForm::Tree;
            }
            if (trees >= 5) {


                spots.push_back({"perlin s7 forest (" + std::to_string(x) + "," + std::to_string(z) + ")",
                                 WorldGenerator::GenerationType::Perlin, 7u, x, z});
                ++found;
            }
        }
        EXPECT_GE(found, 1) << "no forested footprint found along the search line";
    }
    for (const Spot& s : spots) {
        WorldGenerator gen(s.type, s.seed);
        ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
        gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));   // TreeSystemPlan phase 6: forge-v2 is the only flora generator -- a generator plants only with its recipe applied
        // headroom: the tallest template the plan stamps here, + 2 m
        int tallM = 0;
        for (const auto& p : gen.planFlora(s.x - 24, s.z - 24, s.x + 55, s.z + 55, 0)) {
            const GridTemplate t = loadGridTemplate(dir + "/" + p.templateName + ".voxel");
            if (t.error.empty()) tallM = std::max(tallM, (t.bounds.y + kVoxelsPerM - 1) / kVoxelsPerM);
        }
        float lo = std::numeric_limits<float>::max(), hi = -lo;
        for (int x = s.x - 1; x <= s.x + 32; ++x)
            for (int z = s.z - 1; z <= s.z + 32; ++z) {
                const float h = gen.sampleSurface(x, z).bedHeight;
                lo = std::min(lo, h);
                hi = std::max(hi, h);
            }
        const int y0 = int(std::floor(lo)) - 8, y1 = int(std::ceil(hi)) + 8 + tallM;
        VoxelArea a = buildTerrainArea(gen, {s.x, y0, s.z}, {32, y1 - y0, 32});
        const BlockStats bare = blockStats(a.grid);
        const FloraStampStats f = stampFlora(a, gen, dir);
        const BlockStats with = blockStats(a.grid);
        const double cols = double(with.blockColumns);
        std::string miss;
        for (const auto& m : f.missingNames) miss += m + " ";
        std::printf("[storage lab] %-30s trees/plants planned %zu (stamped %zu, missing %zu: %s)\n"
                    "              detailed per column bare %.2f -> with flora %.2f; est %.2f MB -> %.2f MB per chunk "
                    "footprint (%d m tall area)\n",
                    s.name.c_str(), f.placements, f.stamped, f.missing, miss.c_str(), bare.detailed / cols,
                    with.detailed / cols, bare.estimatedBytes() / 1e6, with.estimatedBytes() / 1e6, y1 - y0);
        // The prediction is about TREES. First run gated on all stamped plants (f.stamped), so a footprint of
        // 10 mostly-bush plants was held to the forest bound; corrected to count trees (forge_*, not bushes).
        int trees = 0;
        for (const auto& [name, n] : f.stampedByName)
            if (name.rfind("forge_", 0) == 0 && name.find("bush") == std::string::npos) trees += n;
        std::printf("              stamped trees %d\n", trees);
        // Second run: the LOWER bound was wrong for a sparse footprint (Perlin s7 (512,-256): 10 trees, 2.27 per
        // column); it held in the two forests (59 and 65 trees: 5.84 and 6.04). Recorded in the plan (§3.5a). The
        // budget relies on the UPPER bounds, which held everywhere, so those stay asserted.
        if (trees >= 10) {
            EXPECT_LE(with.detailed / cols, 10.0) << s.name;
            EXPECT_LE(with.estimatedBytes(), size_t(6e6)) << s.name;
        }
    }
}

// ---- F1: the block store against the dense reference ---------------------------------------
// Written red against the F0 stub before BlockStore had a body. collapse() was added to the interface in F1
// (2026-11-11): it ends an edit batch (the per-tick changed-block list of §3.2).

TEST(VoxFoundStorageLab, BlockStoreEqualsTheDenseReference) {
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    const VoxelArea a = surfaceArea(gen, 0, 0);
    BlockStore store(a.grid.dim);
    for (size_t i = 0; i < a.grid.size(); ++i) store.set(a.grid.pos(i), a.grid.mat[i]);
    store.collapse();
    std::string why;
    EXPECT_EQ(compareToReference(store, a.grid, &why), 0u) << why;
}

TEST(VoxFoundStorageLab, BlockStoreCollapsesUniformBlocks) {
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    const VoxelArea a = surfaceArea(gen, 0, 0);
    const BlockStats s = blockStats(a.grid);
    BlockStore store(a.grid.dim);
    for (size_t i = 0; i < a.grid.size(); ++i) store.set(a.grid.pos(i), a.grid.mat[i]);
    store.collapse();
    EXPECT_EQ(store.uniformBlocks(), s.uniformAir + s.uniformSolid);
    EXPECT_EQ(store.detailedBlocks(), s.detailed);
}

TEST(VoxFoundStorageLab, BlockStoreMemoryWithinTheEstimate) {
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    const VoxelArea a = surfaceArea(gen, 0, 0);
    const BlockStats s = blockStats(a.grid);
    BlockStore store(a.grid.dim);
    for (size_t i = 0; i < a.grid.size(); ++i) store.set(a.grid.pos(i), a.grid.mat[i]);
    store.collapse();
    EXPECT_GT(store.memoryBytes(), 0u);
    EXPECT_LE(double(store.memoryBytes()), 1.1 * double(s.estimatedBytes()));
}

TEST(VoxFoundStorageLab, BlockStoreOutOfRangeReadsAir) {
    BlockStore store({16, 16, 16});
    store.set({3, 3, 3}, 7);
    store.collapse();
    EXPECT_EQ(store.get({3, 3, 3}), 7);
    EXPECT_EQ(store.get({-1, 0, 0}), 0);
    EXPECT_EQ(store.get({16, 0, 0}), 0);
    EXPECT_EQ(store.get({0, 0, 99}), 0);
}

// Stress (churn): random brush edits (1, 2, 4, 8 voxels, aligned and unaligned, including erasing to air) on a
// 64^3 area of engine terrain. After every batch the store must equal the reference voxel for voxel, its
// uniform/detailed counts must equal blockStats(reference), the solidity summary must be right for every
// block, and memory must stay within the estimate. 200 batches x 40 edits.
// Prediction: holds at every batch (the store is exact, not approximate).
TEST(VoxFoundStorageLab, BlockStoreChurnMatchesReferenceAtEveryBatch) {
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    const float ground = gen.sampleSurface(4, 4).bedHeight;
    const VoxelArea src = buildTerrainArea(gen, {0, int(std::floor(ground)) - 4, 0}, {8, 8, 8});
    VoxelGrid ref = src.grid;
    ASSERT_GT(ref.solidCount(), 0u);
    ASSERT_LT(ref.solidCount(), ref.size());
    BlockStore store(ref.dim);
    for (size_t i = 0; i < ref.size(); ++i) store.set(ref.pos(i), ref.mat[i]);
    store.collapse();

    std::mt19937 rng(12345u);
    const int sizes[] = {1, 2, 4, 8};
    const glm::ivec3 nb = ref.dim / kBlock;
    for (int batch = 0; batch < 200; ++batch) {
        for (int e = 0; e < 40; ++e) {
            const int s = sizes[rng() % 4];
            const bool aligned = (rng() % 2) == 0;
            glm::ivec3 o{int(rng() % 64), int(rng() % 64), int(rng() % 64)};
            if (aligned) o = (o / s) * s;
            const uint8_t m = uint8_t(rng() % 4);   // 0 = erase
            for (int x = 0; x < s; ++x)
                for (int y = 0; y < s; ++y)
                    for (int z = 0; z < s; ++z) {
                        const glm::ivec3 p = o + glm::ivec3(x, y, z);
                        if (!ref.in(p)) continue;
                        ref.mat[ref.idx(p)] = m;
                        store.set(p, m);
                    }
        }
        store.collapse();
        std::string why;
        ASSERT_EQ(compareToReference(store, ref, &why), 0u) << "batch " << batch << ": " << why;
        const BlockStats st = blockStats(ref);
        ASSERT_EQ(store.uniformBlocks(), st.uniformAir + st.uniformSolid) << "batch " << batch;
        ASSERT_EQ(store.detailedBlocks(), st.detailed) << "batch " << batch;
        for (int bx = 0; bx < nb.x; ++bx)
            for (int by = 0; by < nb.y; ++by)
                for (int bz = 0; bz < nb.z; ++bz) {
                    bool any = false;
                    for (int i = 0; i < kBlock * kBlock * kBlock && !any; ++i)
                        any = ref.at({bx * kBlock + i / 64, by * kBlock + (i / 8) % 8, bz * kBlock + i % 8}) != 0;
                    ASSERT_EQ(store.blockSolidAny({bx, by, bz}), any) << "batch " << batch;
                }
        ASSERT_LE(double(store.memoryBytes()), 1.1 * double(st.estimatedBytes())) << "batch " << batch;
    }
}


// ---- F2.8: a region generated chunk by chunk equals the region generated whole ------------------
// CLAUDE.md "chunks must not be visible": the live preview generates one 32 m chunk (+1 m margin) at a time.
// Every voxel of every chunk, and every chunk's border solidity, must equal the same region generated as ONE
// area. Engine content: WorldGenerator Perlin seed 7 (the F2.2 forest, chunks x 255..256, z 3..4) + the
// engine's flora plan stamped from resources/templates_g8/nature.
TEST(VoxFoundStorageLab, RegionChunksEqualTheRegionGeneratedWhole) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));   // TreeSystemPlan phase 6: forge-v2 is the only flora generator -- a generator plants only with its recipe applied
    const int cx0 = 255, cx1 = 256, cz0 = 3, cz1 = 4;
    float gLo = std::numeric_limits<float>::max(), gHi = -gLo;
    for (int x = cx0 * kChunkM; x < (cx1 + 1) * kChunkM; ++x)
        for (int z = cz0 * kChunkM; z < (cz1 + 1) * kChunkM; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            gLo = std::min(gLo, h);
            gHi = std::max(gHi, h);
        }
    const int cy0 = int(std::floor((std::floor(gLo) - 2) / float(kChunkM)));
    const int cy1 = int(std::floor((std::ceil(gHi) + 26) / float(kChunkM)));
    const glm::ivec3 cLo(cx0, cy0, cz0), cHi(cx1, cy1, cz1), nC = cHi - cLo + 1;
    std::printf("[region] ground %.1f..%.1f m -> chunks y %d..%d (%d chunks)\n", gLo, gHi, cy0, cy1,
                nC.x * nC.y * nC.z);

    VoxelArea whole = buildTerrainArea(gen, cLo * kChunkM, nC * kChunkM);
    const FloraStampStats wf = stampFlora(whole, gen, dir);
    ASSERT_GT(wf.stamped, 10u) << "the forest has trees";
    const int n = kChunkM * kVoxelsPerM;
    const glm::ivec3 wd = whole.grid.dim;
    auto wholeSolid = [&](glm::ivec3 p) { return whole.grid.mat[whole.grid.idx(p)] != 0; };
    size_t badVox = 0, badBorder = 0, checkedBorder = 0, solidSeen = 0;
    std::string first;
    const RegionBuild rb = forEachRegionChunk(gen, cLo, cHi, &dir, [&](const RegionChunk& rc,
                                                                       const std::vector<std::string>& pal) {
        const glm::ivec3 off = (rc.chunk - cLo) * n;
        EXPECT_EQ(rc.originVoxel, rc.chunk * n);
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z) {
                    const glm::ivec3 p(x, y, z);
                    const std::string& want = whole.palette[whole.grid.mat[whole.grid.idx(off + p)]];
                    const std::string& got = pal[rc.grid.mat[rc.grid.idx(p)]];
                    solidSeen += got != "air";
                    if (want != got && badVox++ < 3)
                        first += "chunk (" + std::to_string(rc.chunk.x) + "," + std::to_string(rc.chunk.y) + "," +
                                 std::to_string(rc.chunk.z) + ") voxel (" + std::to_string(x) + "," +
                                 std::to_string(y) + "," + std::to_string(z) + ") whole " + want + " chunk " + got +
                                 "; ";
                }
        // border planes that face another chunk of the region: the outside voxel is in `whole`
        for (int axis = 0; axis < 3; ++axis)
            for (int dir = -1; dir <= 1; dir += 2) {
                const int a = (dir < 0 ? -1 : n) + off[axis];
                if (a < 0 || a >= wd[axis]) continue;
                const int ua = (axis + 1) % 3, va = (axis + 2) % 3;
                for (int u = 0; u < n; ++u)
                    for (int v = 0; v < n; ++v) {
                        glm::ivec3 q;
                        q[axis] = a;
                        q[ua] = off[ua] + u;
                        q[va] = off[va] + v;
                        ++checkedBorder;
                        badBorder += rc.border.solid(axis, dir, u, v) != wholeSolid(q);
                    }
            }
    });
    std::printf("[region] %zu chunks, %zu solid voxels, whole-region flora stamped %zu; voxel mismatches %zu, "
                "border mismatches %zu of %zu\n",
                rb.chunks, solidSeen, wf.stamped, badVox, badBorder, checkedBorder);
    EXPECT_EQ(rb.chunks, size_t(nC.x * nC.y * nC.z));
    EXPECT_GT(checkedBorder, 0u);
    EXPECT_EQ(badVox, 0u) << first;
    EXPECT_EQ(badBorder, 0u);
}

// F3.2b: a block a brush covers entirely is written as one directory entry. fillBlock must equal 512 set() calls +
// collapse(): the same voxels (dense reference), the same detailed-block count, and the returned count = the voxels
// that changed. 2,000 random fills over a store with uniform and detailed blocks, some of them broken up voxel by
// voxel just before the fill (a detailed block still pending in the changed list).
TEST(VoxFoundStorageLab, FillBlockEqualsVoxelWrites) {
    std::mt19937 rng(3202u);
    auto rnd = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    VoxelGrid ref;
    ref.resize({32, 24, 40});
    for (size_t i = 0; i < ref.size(); ++i) {
        const glm::ivec3 p = ref.pos(i);
        ref.mat[i] = p.y < 8 ? 1 : (p.y < 16 ? uint8_t(rnd(0, 3) == 0 ? rnd(0, 3) : 2) : 0);
    }
    BlockStore a = BlockStore::fromGrid(ref), b = BlockStore::fromGrid(ref);
    const glm::ivec3 nb = ref.dim / 8;
    size_t partial = 0;
    for (int it = 0; it < 2000; ++it) {
        const glm::ivec3 blk(rnd(0, nb.x - 1), rnd(0, nb.y - 1), rnd(0, nb.z - 1));
        if (rnd(0, 2) == 0)
            for (int k = 0; k < 20; ++k) {
                const glm::ivec3 p = blk * 8 + glm::ivec3(rnd(0, 7), rnd(0, 7), rnd(0, 7));
                const uint8_t q = uint8_t(rnd(0, 3));
                ref.mat[ref.idx(p)] = q;
                a.set(p, q);
                b.set(p, q);
            }
        const uint8_t m = uint8_t(rnd(0, 3));
        int changed = 0;
        for (int x = 0; x < 8; ++x)
            for (int y = 0; y < 8; ++y)
                for (int z = 0; z < 8; ++z) {
                    const glm::ivec3 p = blk * 8 + glm::ivec3(x, y, z);
                    changed += ref.mat[ref.idx(p)] != m ? 1 : 0;
                    ref.mat[ref.idx(p)] = m;
                    b.set(p, m);
                }
        partial += (changed > 0 && changed < 512) ? 1 : 0;
        ASSERT_EQ(a.fillBlock(blk, m), changed) << "fill " << it;
        if (it % 100 == 99) {
            a.collapse();
            b.collapse();
            std::string why;
            ASSERT_EQ(compareToReference(a, ref, &why), 0u) << "fill " << it << " " << why;
            ASSERT_EQ(compareToReference(b, ref, &why), 0u) << "fill " << it << " " << why;
            ASSERT_EQ(a.detailedBlocks(), b.detailedBlocks()) << "fill " << it;
        }
    }
    EXPECT_GT(partial, 200u);   // fills of detailed blocks happened
}

// ---- F3.3: codec v3 ------------------------------------------------------------------------------------------
namespace {
std::vector<std::string> paletteOf(size_t n) {
    std::vector<std::string> p{"air"};
    for (size_t i = 1; i < n; ++i) p.push_back("Mat" + std::to_string(i));
    return p;
}
// decode(encode(s)) == s voxel for voxel with the same names, and the encoding is canonical
void expectRoundTrip(const BlockStore& s, const VoxelGrid& ref, const std::vector<std::string>& pal,
                     const std::string& what, size_t* bytesOut = nullptr) {
    std::string err;
    const std::vector<uint8_t> blob = s.encodeV3(pal, &err);
    ASSERT_FALSE(blob.empty()) << what << " " << err;
    BlockStore d;
    std::vector<std::string> names;
    ASSERT_TRUE(BlockStore::decodeV3(blob.data(), blob.size(), d, names, &err)) << what << " " << err;
    ASSERT_EQ(d.dim(), ref.dim) << what;
    // the decoded materials index `names`; map them back to the palette by name
    std::vector<uint8_t> map(names.size(), 0);
    for (size_t k = 0; k < names.size(); ++k) {
        const auto it = std::find(pal.begin(), pal.end(), names[k]);
        ASSERT_TRUE(it != pal.end() || k == 0) << what << " name " << names[k];
        map[k] = k == 0 ? 0 : uint8_t(it - pal.begin());
    }
    d.remapMaterials(map);
    ASSERT_EQ(compareToReference(d, ref, &err), 0u) << what << " " << err;
    ASSERT_EQ(d.encodeV3(pal), blob) << what << " (not canonical)";
    if (bytesOut) *bytesOut = blob.size();
}
}  // namespace

TEST(VoxFoundStorageLab, CodecV3RoundTripsExactly) {
    std::mt19937 rng(3301u);
    auto rnd = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    // 1. engine terrain + leaf blobs + random churn (block-aligned and voxel edits)
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    VoxelArea a = buildTerrainArea(gen, {0, 0, 0}, {32, 32, 32});
    std::vector<std::string> pal = a.palette;
    pal.push_back("Leaf");
    const uint8_t leaf = uint8_t(pal.size() - 1);
    for (int b = 0; b < 8; ++b) {
        const glm::ivec3 c(rnd(10, 245), rnd(10, 245), rnd(10, 245));
        const int r = rnd(3, 9);
        for (int x = -r; x <= r; ++x)
            for (int y = -r; y <= r; ++y)
                for (int z = -r; z <= r; ++z)
                    if (x * x + y * y + z * z <= r * r && a.grid.in(c + glm::ivec3(x, y, z)))
                        a.grid.set(c + glm::ivec3(x, y, z), leaf);
    }
    BlockStore s = BlockStore::fromGrid(a.grid);
    size_t terrainBytes = 0;
    expectRoundTrip(s, a.grid, pal, "terrain", &terrainBytes);
    for (int it = 0; it < 60; ++it) {
        const int size = rnd(0, 1) ? 8 : rnd(1, 12);
        glm::ivec3 lo(rnd(0, a.grid.dim.x - size), rnd(0, a.grid.dim.y - size), rnd(0, a.grid.dim.z - size));
        if (size == 8) lo = lo / 8 * 8;
        const uint8_t m = uint8_t(rnd(0, int(pal.size()) - 1));
        for (int x = lo.x; x < lo.x + size; ++x)
            for (int y = lo.y; y < lo.y + size; ++y)
                for (int z = lo.z; z < lo.z + size; ++z) {
                    a.grid.set({x, y, z}, m);
                    s.set({x, y, z}, m);
                }
        if (it % 3 == 0) s.collapse();   // round trips with and without pending detailed-but-uniform blocks
        if (it % 10 == 9) expectRoundTrip(s, a.grid, pal, "churn " + std::to_string(it));
    }
    // 2. degenerate stores
    {
        VoxelGrid g;
        g.resize({256, 256, 256});
        size_t bytes = 0;
        expectRoundTrip(BlockStore::fromGrid(g), g, paletteOf(2), "all air", &bytes);
        EXPECT_LE(bytes, 64u);
        for (uint8_t& v : g.mat) v = 1;
        expectRoundTrip(BlockStore::fromGrid(g), g, paletteOf(2), "all one material", &bytes);
        EXPECT_LE(bytes, 64u);
    }
    {
        VoxelGrid g;
        g.resize({64, 40, 24});   // every block detailed, random voxels, 255 materials (air + 254)
        for (uint8_t& v : g.mat) v = uint8_t(rnd(0, 254));
        expectRoundTrip(BlockStore::fromGrid(g), g, paletteOf(256), "all detailed, 255 materials");
        g.mat[0] = 255;   // a 256th material: refused (tag 255 marks detailed runs)
        std::string err;
        EXPECT_TRUE(BlockStore::fromGrid(g).encodeV3(paletteOf(256), &err).empty());
        EXPECT_FALSE(err.empty());
    }
    {
        VoxelGrid g;
        g.resize({8, 8, 8});
        g.set({3, 4, 5}, 7);
        expectRoundTrip(BlockStore::fromGrid(g), g, paletteOf(8), "one block");
    }
    std::printf("[f33 codec] terrain area %dx%dx%d: %zu B (store %.2f MB, dense %.2f MB)\n", a.grid.dim.x, a.grid.dim.y,
                a.grid.dim.z, terrainBytes, BlockStore::fromGrid(a.grid).memoryBytes() / 1048576.0,
                a.grid.mat.size() / 1048576.0);
}

TEST(VoxFoundStorageLab, CodecV3RejectsMalformedBlobs) {
    std::mt19937 rng(3302u);
    auto rnd = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    VoxelGrid g;
    g.resize({16, 16, 24});
    for (size_t i = 0; i < g.size(); ++i) g.mat[i] = g.pos(i).y < 6 ? 1 : (rnd(0, 9) == 0 ? uint8_t(rnd(1, 3)) : 0);
    const std::vector<std::string> pal = paletteOf(4);
    const std::vector<uint8_t> blob = BlockStore::fromGrid(g).encodeV3(pal);
    ASSERT_GT(blob.size(), 16u);
    BlockStore out;
    std::vector<std::string> names;
    std::string err;
    ASSERT_TRUE(BlockStore::decodeV3(blob.data(), blob.size(), out, names, &err)) << err;
    for (size_t n = 0; n < blob.size(); ++n)
        EXPECT_FALSE(BlockStore::decodeV3(blob.data(), n, out, names, &err)) << "truncated to " << n;
    std::vector<uint8_t> extra = blob;
    extra.push_back(0);
    EXPECT_FALSE(BlockStore::decodeV3(extra.data(), extra.size(), out, names, &err)) << "trailing byte";
    std::vector<uint8_t> bad = blob;
    bad[0] ^= 0xFF;
    EXPECT_FALSE(BlockStore::decodeV3(bad.data(), bad.size(), out, names, &err)) << "magic";
    bad = blob;
    bad[4] = 99;
    EXPECT_FALSE(BlockStore::decodeV3(bad.data(), bad.size(), out, names, &err)) << "version";
    size_t accepted = 0;
    for (int it = 0; it < 2000; ++it) {
        std::vector<uint8_t> f = blob;
        for (int k = rnd(1, 4); k > 0; --k) f[size_t(rnd(0, int(f.size()) - 1))] = uint8_t(rnd(0, 255));
        if (BlockStore::decodeV3(f.data(), f.size(), out, names, &err)) {
            ++accepted;   // a valid blob of other voxels: it must be a whole store
            ASSERT_EQ(out.dim() % 8, glm::ivec3(0));
            for (int x = 0; x < out.dim().x; x += 5)
                for (int y = 0; y < out.dim().y; y += 5)
                    for (int z = 0; z < out.dim().z; z += 5) ASSERT_LT(out.get({x, y, z}), names.size());
        }
    }
    std::printf("[f33 malformed] %zu B blob: every truncation refused; %zu of 2000 random corruptions decode to a "
                "valid store, the rest refused\n",
                blob.size(), accepted);
}

// ---- F3.4: the converter from PXB2 (§3.6, §7a) -------------------------------------------------------------------
namespace {
// What a test put into a cube cell below the cube level: ninth-grid materials by name ("" = air).
struct NinthCell {
    std::string ninth[9][9][9];
};
// The reference resampler, written apart from the converter: volumes in doubles from the content, the voxel takes
// the material with the most volume (air counted); ties (within 1e-12) go to a solid material, then to the lower
// index in `order` (the blob's palette).
std::string referenceVoxel(const NinthCell& c, glm::ivec3 v, const std::vector<std::string>& order) {
    std::map<std::string, double> vol;
    for (int a = 0; a < 9; ++a)
        for (int b = 0; b < 9; ++b)
            for (int d = 0; d < 9; ++d) {
                auto ov = [](int i, int n) {   // overlap of voxel i (1/8) and ninth n (1/9), in cube units
                    return std::max(0.0, std::min((i + 1) / 8.0, (n + 1) / 9.0) - std::max(i / 8.0, n / 9.0));
                };
                const double w = ov(v.x, a) * ov(v.y, b) * ov(v.z, d);
                if (w > 0) vol[c.ninth[a][b][d]] += w;
            }
    std::string best;
    double bestV = -1.0;
    auto rank = [&](const std::string& m) {
        const auto it = std::find(order.begin(), order.end(), m);
        return it == order.end() ? 1 << 20 : int(it - order.begin());
    };
    for (const auto& [m, w] : vol) {
        if (w > bestV + 1e-12) {
            best = m;
            bestV = w;
        } else if (std::abs(w - bestV) <= 1e-12) {
            const bool mSolid = !m.empty(), bSolid = !best.empty();
            if ((mSolid && !bSolid) || (mSolid == bSolid && rank(m) < rank(best))) best = m;
        }
    }
    return best;
}
// The whole cell: the vote, then §7a step 4's "no detail vanishes" -- every material present in the ninths (air excepted)
// with no voxel left takes the voxel where it has the most volume (ties: lower x, y, z); a voxel that is the last one
// of another material, or already taken, is skipped. Materials in `order`'s order.
std::vector<std::string> referenceCell(const NinthCell& c, const std::vector<std::string>& order) {
    std::vector<std::string> out(512);
    std::map<std::string, int> count;
    for (int i = 0; i < 512; ++i) {
        out[size_t(i)] = referenceVoxel(c, {i >> 6, (i >> 3) & 7, i & 7}, order);
        ++count[out[size_t(i)]];
    }
    std::vector<std::string> present;
    for (const std::string& m : order) {
        if (m.empty() || count[m] > 0) continue;
        bool in = false;
        for (int a = 0; a < 729 && !in; ++a) in = c.ninth[a / 81][(a / 9) % 9][a % 9] == m;
        if (in) present.push_back(m);
    }
    std::vector<char> taken(512, 0);
    for (const std::string& m : present) {
        std::vector<std::pair<double, int>> cand;
        for (int i = 0; i < 512; ++i) {
            double v = 0;
            const int x = i >> 6, y = (i >> 3) & 7, z = i & 7;
            for (int a = 0; a < 9; ++a)
                for (int b = 0; b < 9; ++b)
                    for (int d = 0; d < 9; ++d) {
                        if (c.ninth[a][b][d] != m) continue;
                        auto ov = [](int k, int n) {
                            return std::max(0.0, std::min((k + 1) / 8.0, (n + 1) / 9.0) - std::max(k / 8.0, n / 9.0));
                        };
                        v += ov(x, a) * ov(y, b) * ov(z, d);
                    }
            if (v > 0) cand.push_back({v, i});
        }
        std::stable_sort(cand.begin(), cand.end(), [](const auto& l, const auto& r) { return l.first > r.first + 1e-12; });
        for (const auto& [v, i] : cand) {
            const std::string& cur = out[size_t(i)];
            if (taken[size_t(i)] || (!cur.empty() && count[cur] == 1)) continue;
            --count[cur];
            out[size_t(i)] = m;
            count[m] = 1;
            taken[size_t(i)] = 1;
            break;
        }
    }
    return out;
}
}  // namespace

TEST(VoxFoundStorageLab, ConverterCubesAreExact) {
    std::mt19937 rng(3401u);
    auto rnd = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    const char* mats[] = {"Stone", "Dirt", "Grass", "Wood", "Bricks"};
    // D4: the PXB2 blob is written WITHOUT a Chunk (encodePxb2FromRows, same format as the deleted
    // ChunkBlobCodec::encode) -- the Chunk store went with D4.
    std::map<int, std::string> placed;   // cube index z + 32y + 1024x -> material
    for (int k = 0; k < 6000; ++k) {
        const glm::ivec3 p(rnd(0, 31), rnd(0, 31), rnd(0, 31));
        placed[p.z + 32 * p.y + 1024 * p.x] = mats[rnd(0, 4)];
    }
    Phyxel::Core::VoxFound::V1ChunkRows rows;
    for (const auto& [ci, m] : placed)
        rows.cubes.push_back({glm::ivec3(ci / 1024, (ci / 32) % 32, ci % 32), m});
    const std::vector<uint8_t> blob = Phyxel::Core::VoxFound::encodePxb2FromRows(rows);
    BlockStore s;
    std::vector<std::string> names;
    Pxb2ConvertStats st;
    std::string err;
    ASSERT_TRUE(convertPxb2(blob.data(), blob.size(), s, names, &st, &err)) << err;
    ASSERT_EQ(s.dim(), glm::ivec3(256));
    EXPECT_EQ(st.cubes, placed.size());
    size_t bad = 0;
    for (int x = 0; x < 32; ++x)
        for (int y = 0; y < 32; ++y)
            for (int z = 0; z < 32; ++z) {
                const auto it = placed.find(z + 32 * y + 1024 * x);
                const std::string want = it == placed.end() ? std::string() : it->second;
                uint8_t m = 0;
                ASSERT_TRUE(s.uniformBlock({x, y, z}, m)) << "cube " << x << "," << y << "," << z << " not one block";
                bad += names[m] != want ? 1 : 0;
            }
    EXPECT_EQ(bad, 0u);
    // a whole uniform chunk
    Phyxel::Core::VoxFound::V1ChunkRows fullRows;
    for (int x = 0; x < 32; ++x)
        for (int y = 0; y < 32; ++y)
            for (int z = 0; z < 32; ++z) fullRows.cubes.push_back({glm::ivec3(x, y, z), "Stone"});
    const std::vector<uint8_t> fb = Phyxel::Core::VoxFound::encodePxb2FromRows(fullRows);
    ASSERT_TRUE(convertPxb2(fb.data(), fb.size(), s, names, &st, &err)) << err;
    EXPECT_EQ(st.cubes, 32768u);
    EXPECT_EQ(s.detailedBlocks(), 0u);
    EXPECT_EQ(names[s.get({100, 200, 7})], "Stone");
}

TEST(VoxFoundStorageLab, ConverterResamplesByVolume) {
    std::mt19937 rng(3402u);
    auto rnd = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    const char* mats[] = {"Stone", "Wood", "Bricks", "Glass"};
    // The PXB2 blob is written WITHOUT a Chunk (encodePxb2FromRows, the v1 migration encoder, same format as
    // ChunkBlobCodec::encode): the Chunk 1/9 m subcube/microcube store was deleted in D3c-5.
    Phyxel::Core::VoxFound::V1ChunkRows rows;
    std::map<int, NinthCell> cells;   // cube index -> what was put below the cube level
    size_t subs = 0, micros = 0, tinted = 0;
    for (int k = 0; k < 120; ++k) {
        const glm::ivec3 p(rnd(0, 31), rnd(0, 31), rnd(0, 31));
        const int ci = p.z + 32 * p.y + 1024 * p.x;
        if (cells.count(ci)) continue;
        NinthCell& c = cells[ci];
        const int kind = rnd(0, 3);   // 0: all 27 subcubes one material; 1: random subcubes; 2: micros; 3: mixed
        for (int sx = 0; sx < 3; ++sx)
            for (int sy = 0; sy < 3; ++sy)
                for (int sz = 0; sz < 3; ++sz) {
                    const glm::ivec3 sp(sx, sy, sz);
                    const bool sub = kind == 0 || (kind == 1 && rnd(0, 2) > 0) || (kind == 3 && rnd(0, 2) == 0);
                    const bool mic = !sub && (kind == 2 || kind == 3);
                    if (sub) {
                        const std::string m = kind == 0 ? "Wood" : mats[rnd(0, 3)];
                        (void)rnd(0, 5);   // (was the tint draw: v1 rows carry no tint)
                        const uint32_t tint = 0xFFFFFFu;
                        rows.subs.push_back({p, sp, m});
                        (void)rnd(0, 6);   // (was the state draw)
                        tinted += tint != 0xFFFFFFu ? 1 : 0;
                        ++subs;
                        for (int a = 0; a < 3; ++a)
                            for (int b = 0; b < 3; ++b)
                                for (int d = 0; d < 3; ++d) c.ninth[3 * sx + a][3 * sy + b][3 * sz + d] = m;
                    } else if (mic) {
                        for (int a = 0; a < 3; ++a)
                            for (int b = 0; b < 3; ++b)
                                for (int d = 0; d < 3; ++d) {
                                    if (rnd(0, 2) == 0) continue;
                                    const std::string m = mats[rnd(0, 3)];
                                    rows.micros.push_back({p, sp, glm::ivec3(a, b, d), m});
                                    ++micros;
                                    c.ninth[3 * sx + a][3 * sy + b][3 * sz + d] = m;
                                }
                    }
                }
    }
    const std::vector<uint8_t> blob = Phyxel::Core::VoxFound::encodePxb2FromRows(rows);
    BlockStore s;
    std::vector<std::string> names;
    Pxb2ConvertStats st;
    std::string err;
    ASSERT_TRUE(convertPxb2(blob.data(), blob.size(), s, names, &st, &err)) << err;
    EXPECT_EQ(st.subcubes, subs);
    EXPECT_EQ(st.microcubes, micros);
    EXPECT_EQ(st.tinted, tinted);
    EXPECT_EQ(st.waterSpans, 0u);   // the rows encoder writes an empty water section
    size_t bad = 0, uniformCells = 0, wholeWood = 0;
    double volIn = 0, volOut = 0;
    for (const auto& [ci, c] : cells) {
        const glm::ivec3 p(ci / 1024, (ci / 32) % 32, ci % 32);
        bool allWood = true;
        for (int a = 0; a < 9; ++a)
            for (int b = 0; b < 9; ++b)
                for (int d = 0; d < 9; ++d) {
                    allWood = allWood && c.ninth[a][b][d] == "Wood";
                    volIn += c.ninth[a][b][d].empty() ? 0.0 : 1.0 / 729.0;
                }
        const std::vector<std::string> want = referenceCell(c, names);
        for (int x = 0; x < 8; ++x)
            for (int y = 0; y < 8; ++y)
                for (int z = 0; z < 8; ++z) {
                    const std::string got = names[s.get(p * 8 + glm::ivec3(x, y, z))];
                    bad += got != want[size_t(x * 64 + y * 8 + z)] ? 1 : 0;
                    volOut += got.empty() ? 0.0 : 1.0 / 512.0;
                }
        uint8_t m = 0;
        if (allWood) {
            ++wholeWood;
            if (s.uniformBlock(p, m) && names[m] == "Wood") ++uniformCells;
        }
    }
    EXPECT_EQ(bad, 0u);
    EXPECT_GT(wholeWood, 10u);
    EXPECT_EQ(uniformCells, wholeWood);   // a cell subdivided into one material converts to one block
    std::printf("[f34 resample] %zu cells (%zu subcubes, %zu microcubes): solid volume %.2f -> %.2f m^3 (%+.2f %%)\n",
                cells.size(), subs, micros, volIn, volOut, 100.0 * (volOut - volIn) / volIn);
}

// §7a step 4 "no detail vanishes", applied per cube cell: isolated single microcubes of several materials, in cells of
// air and in cells half filled with Stone subcubes, all straddling voxel edges somewhere: every material present in a
// cell keeps at least one voxel of it after the conversion. Red on the vote alone (a lone ninth loses to air).
TEST(VoxFoundStorageLab, ConverterKeepsEveryMaterialOfACell) {
    std::mt19937 rng(3403u);
    auto rnd = [&](int lo, int hi) { return std::uniform_int_distribution<int>(lo, hi)(rng); };
    const char* mats[] = {"Leaf", "Metal", "glow", "LogBirch", "Glass"};
    // The PXB2 blob is written WITHOUT a Chunk (encodePxb2FromRows, the v1 migration encoder, same format as
    // ChunkBlobCodec::encode): the Chunk 1/9 m subcube/microcube store was deleted in D3c-5.
    Phyxel::Core::VoxFound::V1ChunkRows rows;
    std::map<int, std::set<std::string>> want;   // cube index -> materials put in it
    for (int k = 0; k < 300; ++k) {
        const glm::ivec3 p(rnd(0, 31), rnd(0, 31), rnd(0, 31));
        const int ci = p.z + 32 * p.y + 1024 * p.x;
        if (want.count(ci)) continue;
        std::set<std::string>& w = want[ci];
        std::set<int> usedSub, usedMicro;
        if (rnd(0, 1)) {   // half the cells: the lower subcube layer Stone
            for (int sx = 0; sx < 3; ++sx)
                for (int sz = 0; sz < 3; ++sz) {
                    rows.subs.push_back({p, glm::ivec3(sx, 0, sz), "Stone"});
                    usedSub.insert(sx + 9 * sz);
                }
            w.insert("Stone");
        }
        for (int q = rnd(1, 4); q > 0; --q) {   // lone microcubes in subcube slots above
            const glm::ivec3 sp(rnd(0, 2), rnd(1, 2), rnd(0, 2));
            const glm::ivec3 mp(rnd(0, 2), rnd(0, 2), rnd(0, 2));
            const std::string m = mats[rnd(0, 4)];
            // a slot taken twice is skipped, as Chunk::addMicrocube refused it
            if (usedMicro.insert(((sp.x * 3 + sp.y) * 3 + sp.z) * 27 + (mp.x * 3 + mp.y) * 3 + mp.z).second) {
                rows.micros.push_back({p, sp, mp, m});
                w.insert(m);
            }
        }
    }
    const std::vector<uint8_t> blob = Phyxel::Core::VoxFound::encodePxb2FromRows(rows);
    BlockStore s;
    std::vector<std::string> names;
    std::string err;
    ASSERT_TRUE(convertPxb2(blob.data(), blob.size(), s, names, nullptr, &err)) << err;
    size_t lost = 0, kept = 0;
    for (const auto& [ci, ms] : want) {
        const glm::ivec3 p(ci / 1024, (ci / 32) % 32, ci % 32);
        std::set<std::string> got;
        for (int i = 0; i < 512; ++i) got.insert(names[s.get(p * 8 + glm::ivec3(i >> 6, (i >> 3) & 7, i & 7))]);
        for (const std::string& m : ms) (got.count(m) ? kept : lost) += 1;
    }
    std::printf("[f34 keep] %zu cells: %zu materials kept, %zu lost\n", want.size(), kept, lost);
    EXPECT_EQ(lost, 0u);
}

TEST(VoxFoundStorageLab, ConverterRejectsMalformedPxb2) {
    // The PXB2 blob is written WITHOUT a Chunk (encodePxb2FromRows, the v1 migration encoder, same format as
    // ChunkBlobCodec::encode): the Chunk 1/9 m subcube/microcube store was deleted in D3c-5.
    Phyxel::Core::VoxFound::V1ChunkRows rows;
    rows.cubes.push_back({glm::ivec3(1, 2, 3), "Stone"});
    rows.subs.push_back({glm::ivec3(4, 5, 6), glm::ivec3(1, 0, 2), "Wood"});
    rows.micros.push_back({glm::ivec3(7, 8, 9), glm::ivec3(0, 1, 2), glm::ivec3(2, 2, 0), "Glass"});
    const std::vector<uint8_t> blob = Phyxel::Core::VoxFound::encodePxb2FromRows(rows);
    BlockStore s;
    std::vector<std::string> names;
    std::string err;
    ASSERT_TRUE(convertPxb2(blob.data(), blob.size(), s, names, nullptr, &err)) << err;
    for (size_t n = 0; n < blob.size(); ++n)
        EXPECT_FALSE(convertPxb2(blob.data(), n, s, names, nullptr, &err)) << "truncated to " << n;
    std::vector<uint8_t> bad = blob;
    bad[0] ^= 0xFF;
    EXPECT_FALSE(convertPxb2(bad.data(), bad.size(), s, names, nullptr, &err)) << "magic";
    bad = blob;
    bad[4] = 9;
    EXPECT_FALSE(convertPxb2(bad.data(), bad.size(), s, names, nullptr, &err)) << "version";
    std::vector<uint8_t> extra = blob;
    extra.push_back(0);
    EXPECT_FALSE(convertPxb2(extra.data(), extra.size(), s, names, nullptr, &err)) << "trailing byte";
}

// "# anchor: x y z" -- the cell a template stands on (TemplateSnap grounding, feedback 2026-12-21).
TEST(VoxFoundStorageLab, AGridTemplateCarriesItsDeclaredAnchorAndRefusesAMalformedOne) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "phyxel_anchor_test";
    fs::create_directories(dir);
    {
        std::ofstream(dir / "a.voxel") << "# grid: 8\n# anchor: 2 0 3\nB 0 0 0 4 4 4 Stone\n";
        std::ofstream(dir / "b.voxel") << "# grid: 8\nB 0 0 0 4 4 4 Stone\n";
        std::ofstream(dir / "c.voxel") << "# grid: 8\n# anchor: 2 x\nB 0 0 0 4 4 4 Stone\n";
    }
    const auto a = Phyxel::Core::VoxFound::loadGridTemplate((dir / "a.voxel").string());
    ASSERT_TRUE(a.error.empty()) << a.error;
    EXPECT_TRUE(a.hasAnchor);
    EXPECT_EQ(a.anchor, glm::ivec3(2, 0, 3));
    const auto b = Phyxel::Core::VoxFound::loadGridTemplate((dir / "b.voxel").string());
    EXPECT_FALSE(b.hasAnchor);
    const auto c = Phyxel::Core::VoxFound::loadGridTemplate((dir / "c.voxel").string());
    EXPECT_NE(c.error.find("anchor"), std::string::npos) << c.error;
    fs::remove_all(dir);
}

// Feedback 2026-12-29 skytest: `# object: <name>` groups the boxes after it into one logical object (island check).
TEST(VoxFoundStorageLab, GridTemplateObjectLinesGroupTheBoxesAfterThem) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "phyxel_object_lines";
    fs::create_directories(dir);
    std::ofstream(dir / "o.voxel") << "# grid: 8\nB 0 0 0 1 1 1 Stone\n# object: tree_1\nB 0 1 0 1 4 1 Log\n"
                                      "V 0 8 0 Leaf\n# object:   rock_2  \nV 4 0 4 Stone\n# object: tree_1\n"
                                      "V 1 8 0 Leaf\n# object:\nV 9 0 9 Stone\n";
    const auto t = Phyxel::Core::VoxFound::loadGridTemplate((dir / "o.voxel").string());
    ASSERT_TRUE(t.error.empty()) << t.error;
    ASSERT_EQ(t.objects.size(), 3u);   // "", tree_1, rock_2
    EXPECT_EQ(t.objects[1], "tree_1");
    EXPECT_EQ(t.objects[2], "rock_2") << "the name is trimmed";
    ASSERT_EQ(t.boxes.size(), 6u);
    const std::vector<uint16_t> want{0, 1, 1, 2, 1, 0};   // before any object, tree_1 x2, rock_2, tree_1 again, ended
    for (size_t i = 0; i < want.size(); ++i) EXPECT_EQ(t.boxes[i].object, want[i]) << "box " << i;
    fs::remove_all(dir);
}

// Feedback 2026-12-30 skytest: declarations on an `# object:` line - support across records, audited allowances.
TEST(VoxFoundStorageLab, GridTemplateObjectLinesCarrySupportAndAllowanceDeclarations) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "phyxel_object_decls";
    fs::create_directories(dir);
    std::ofstream(dir / "d.voxel") << "# grid: 8\n# object: banner 03 supported_by=wall_east,wall_west\nV 0 0 0 Stone\n"
                                      "# object: bottle_02 allow_island reason=\"rests in the shelf's visual gap\"\n"
                                      "V 1 0 0 Glass\n";
    const auto t = Phyxel::Core::VoxFound::loadGridTemplate((dir / "d.voxel").string());
    ASSERT_TRUE(t.error.empty()) << t.error;
    ASSERT_EQ(t.objects.size(), 3u);
    EXPECT_EQ(t.objects[1], "banner 03") << "a name may hold spaces; the declarations are cut off";
    ASSERT_EQ(t.objectDecls.size(), 3u);
    EXPECT_EQ(t.objectDecls[1].supportedBy, (std::vector<std::string>{"wall_east", "wall_west"}));
    EXPECT_FALSE(t.objectDecls[1].allowIsland);
    EXPECT_EQ(t.objects[2], "bottle_02");
    EXPECT_TRUE(t.objectDecls[2].allowIsland);
    EXPECT_EQ(t.objectDecls[2].reason, "rests in the shelf's visual gap");

    std::ofstream(dir / "bad.voxel") << "# grid: 8\n# object: bottle allow_island\nV 0 0 0 Glass\n";
    const auto bad = Phyxel::Core::VoxFound::loadGridTemplate((dir / "bad.voxel").string());
    EXPECT_NE(bad.error.find("reason"), std::string::npos) << "an allowance without a reason is refused";
    fs::remove_all(dir);
}

// Feedback 2026-12-30 LOTR_FOFTR: curved decoration finer than the 1/8 m world. A prop / door leaf template (not
// baked into the world) may use a finer grid; a world template still may not.
TEST(VoxFoundStorageLab, KinematicTemplatesMayBeFinerThanTheWorldGridButWorldTemplatesMayNot) {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "phyxel_fine_props";
    fs::create_directories(dir);
    std::ofstream(dir / "arch32.voxel") << "# grid: 32\nB 0 0 0 2 40 8 Stone\nV 1 40 0 Stone\n";
    std::ofstream(dir / "coarse4.voxel") << "# grid: 4\nB 0 0 0 1 1 1 Stone\n";
    const auto fine = Phyxel::Core::VoxFound::loadKinematicGridTemplate((dir / "arch32.voxel").string());
    EXPECT_TRUE(fine.error.empty()) << fine.error;
    EXPECT_EQ(fine.cellsPerM, 32);
    EXPECT_EQ(fine.boxes.size(), 2u);
    const auto world = Phyxel::Core::VoxFound::loadGridTemplate((dir / "arch32.voxel").string());
    EXPECT_NE(world.error.find("not the world grid"), std::string::npos) << world.error;
    const auto coarse = Phyxel::Core::VoxFound::loadKinematicGridTemplate((dir / "coarse4.voxel").string());
    EXPECT_NE(coarse.error.find("outside"), std::string::npos) << "coarser than the world is refused: " << coarse.error;
    fs::remove_all(dir);
}
