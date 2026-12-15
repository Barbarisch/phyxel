// docs/TreeSystemPlan.md phase 2c (§3.9, §3.11, §7.4 Rig E unit part): plants read the PLANNED water through one
// adapter; aquatic plants grow only in their depth band and flow; land plants never where there is water.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/StorageLab.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/PlannedWater.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRoot() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "biomes.json") && fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}

// Rig E's synthetic water plan over chunk (0, 0): a still BOWL centred at (16, 12), radius 12 m, 2.5 m deep at the
// centre (0 at the rim), and a FLOWING strip at z 26..29 (1.0 m deep). The rest is dry, its distance to the nearest
// wet column computed exactly (capped at the reach).
PlannedWaterColumn wetColumn(int x, int z) {
    PlannedWaterColumn c;
    const double r = std::hypot(x + 0.5 - 16.0, z + 0.5 - 12.0);
    if (r < 12.0) {
        c.hasWater = true;
        c.depth = float(2.5 * (1.0 - r / 12.0));
        c.surfaceY = 20.0f;
        c.distanceToWater = 0.0f;
        return c;
    }
    if (z >= 26 && z <= 29 && x >= -64 && x < 96) {
        c.hasWater = true;
        c.flowing = true;
        c.depth = 1.0f;
        c.surfaceY = 20.0f;
        c.distanceToWater = 0.0f;
    }
    return c;
}
PlannedWaterColumn rigWater(int x, int z) {
    PlannedWaterColumn c = wetColumn(x, z);
    if (c.hasWater) return c;
    float best = float(kFloraWaterReach);
    for (int dz = -kFloraWaterReach; dz <= kFloraWaterReach; ++dz)
        for (int dx = -kFloraWaterReach; dx <= kFloraWaterReach; ++dx)
            if (wetColumn(x + dx, z + dz).hasWater) best = std::min(best, float(std::hypot(dx, dz)));
    c.distanceToWater = best;
    return c;
}

struct RigE {
    WorldGenerator gen{WorldGenerator::GenerationType::Perlin, 7u};
    explicit RigE(bool water) {
        const std::string root = repoRoot();
        gen.loadBiomes(root + "/resources/biomes.json");
        gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
        if (water) gen.setPlannedWaterForTest(&rigWater);
        else gen.setPlannedWaterForTest([](int, int) { return PlannedWaterColumn{}; });
    }
};
}  // namespace

// Rig E (unit): the placement predictions on the bowl + strip, and the dry control.
TEST(FloraWater, RigEPlacesWaterPlantsByTheirRules) {
    ASSERT_FALSE(repoRoot().empty());
    RigE rig(true);
    ASSERT_TRUE(rig.gen.floraForgeV2());
    const auto* table = rig.gen.floraSpecies();
    const auto plan = rig.gen.planFlora(0, 0, 31, 31, 0);
    std::map<std::string, int> aquatic, land;
    int bad = 0;
    std::string why;
    auto fail = [&](const std::string& s) { if (bad++ < 8) why += s + "; "; };
    for (const auto& p : plan) {
        const FloraSpecies* sp = table->find(p.species);
        ASSERT_NE(sp, nullptr) << p.species;
        const PlannedWaterColumn w = rigWater(p.worldX, p.worldZ);
        const std::string at = p.species + " at (" + std::to_string(p.worldX) + "," + std::to_string(p.worldZ) + ")";
        if (sp->form == GrowthForm::Aquatic) {
            ++aquatic[p.species];
            if (!w.hasWater) fail(at + " on dry land");
            if (w.depth > sp->depthMaxM + 1e-4 || w.depth < sp->depthMinM - 1e-4) fail(at + " outside its depth band");
            if ((sp->flow == "still" || sp->flow == "still_or_slow") && w.flowing) fail(at + " in flowing water");
            if (std::abs(p.waterDepth - w.depth) > 1e-4f) fail(at + " placement depth != planned water depth");
        } else {
            ++land[p.species];
            if (w.hasWater) fail(at + " (a land plant) in water");
            if (sp->maxDistanceToWaterM > 0 && w.distanceToWater > sp->maxDistanceToWaterM) fail(at + " outside its riparian band");
        }
    }
    std::printf("[rig E] aquatic:");
    for (const auto& [k, v] : aquatic) std::printf(" %s %d", k.c_str(), v);
    std::printf(" | land:");
    for (const auto& [k, v] : land) std::printf(" %s %d", k.c_str(), v);
    std::printf("\n");
    EXPECT_EQ(bad, 0) << why;
    EXPECT_GT(aquatic["common_reed"] + aquatic["cattail"], 0) << "no reeds / cattails in the bowl";
    EXPECT_GT(aquatic["water_lily"], 0) << "no lilies in the bowl";
    EXPECT_EQ(aquatic["giant_kelp"], 0) << "kelp needs >= 7 m: the bowl is 2.5 m";

    // audit 2c #3: the land rules on LAND plants actually placed -- the 32 m chunk is nearly all water, so check a wider
    // window around the same water (none in water; riparian species inside their band)
    int wideLand = 0, riparian = 0, wideBad = 0;
    for (const auto& p : rig.gen.planFlora(-48, -48, 79, 79, 0)) {
        const FloraSpecies* sp = table->find(p.species);
        if (!sp || sp->form == GrowthForm::Aquatic) continue;
        ++wideLand;
        const PlannedWaterColumn w = rigWater(p.worldX, p.worldZ);
        if (w.hasWater) ++wideBad;
        if (sp->maxDistanceToWaterM > 0) {
            ++riparian;
            if (w.distanceToWater > sp->maxDistanceToWaterM) ++wideBad;
        }
    }
    std::printf("[rig E wide] land plants %d (riparian %d), violations %d\n", wideLand, riparian, wideBad);
    EXPECT_GT(wideLand, 20) << "the land rules must be exercised on placed plants";
    EXPECT_EQ(wideBad, 0);

    // the dry control: the same chunk with no water grows land plants only
    RigE dry(false);
    int dryAquatic = 0, dryLand = 0;
    for (const auto& p : dry.gen.planFlora(0, 0, 31, 31, 0))
        (dry.gen.floraSpecies()->find(p.species)->form == GrowthForm::Aquatic ? dryAquatic : dryLand)++;
    EXPECT_EQ(dryAquatic, 0);
    EXPECT_GT(dryLand, 0);
}

// The model at the planned depth: submerged plants never above the surface; lily pads AT the surface.
TEST(FloraWater, AquaticShapesSitRelativeToTheSurface) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(root + "/resources/tree_growth.json"));
    for (double depth : {0.5, 1.2, 2.2}) {
        for (const char* id : {"pondweed", "water_lily"}) {
            const FloraSpecies* s = t.find(id);
            ASSERT_NE(s, nullptr);
            PlantRequest r;
            r.species = s;
            r.seed = 4;
            r.age = 0.6 * s->maxLifespanYr;
            r.waterDepthM = depth;
            const ForgedPlant p = floraPlant(r);
            ASSERT_GT(p.cells, 0u) << id << " depth " << depth;
            double top = -1;
            for (int x = 0; x < p.dim.x; ++x)
                for (int y = 0; y < p.dim.y; ++y)
                    for (int z = 0; z < p.dim.z; ++z)
                        if (p.mat[p.idx({x, y, z})]) top = std::max(top, (y + p.origin.y + 1) / 8.0);
            if (std::string(id) == "pondweed") EXPECT_LE(top, depth + 1e-6) << "submerged pondweed above the surface";
            // a pad is a one-voxel layer resting on the water's top cell: its bottom face within one voxel of the surface
            else EXPECT_NEAR(top - 1.0 / 8.0, depth, 1.0 / 8.0 + 1e-6) << "lily pads not at the surface (top " << top << ")";
        }
    }
}

// The adapter's water relation rules (§3.11), as a pure function.
TEST(FloraWater, WaterFitsFollowsTheSpeciesRules) {
    const std::string root = repoRoot();
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(root + "/resources/tree_growth.json"));
    PlannedWaterColumn still; still.hasWater = true; still.depth = 1.0f; still.distanceToWater = 0;
    PlannedWaterColumn flowing = still; flowing.flowing = true;
    PlannedWaterColumn deep = still; deep.depth = 3.0f;
    PlannedWaterColumn shore; shore.distanceToWater = 3.0f;
    PlannedWaterColumn upland; upland.distanceToWater = 16.0f;
    EXPECT_TRUE(floraWaterFits(*t.find("water_lily"), still));
    EXPECT_FALSE(floraWaterFits(*t.find("water_lily"), flowing)) << "lilies need still water";
    EXPECT_FALSE(floraWaterFits(*t.find("water_lily"), deep)) << "lily band max 2.5 m";
    EXPECT_FALSE(floraWaterFits(*t.find("water_lily"), shore)) << "an aquatic on land";
    EXPECT_TRUE(floraWaterFits(*t.find("pondweed"), flowing));
    EXPECT_FALSE(floraWaterFits(*t.find("oak"), still)) << "a land plant in water";
    EXPECT_TRUE(floraWaterFits(*t.find("oak"), upland));
    EXPECT_TRUE(floraWaterFits(*t.find("willow"), shore));
    // an aquatic needs at least one voxel of water over the real ground (decision, phase 2c: depth_min_m is
    // UNGROUNDED / null for reed, cattail, pondweed; live Rig E planned pondweed over 4 cm of water)
    PlannedWaterColumn film = still; film.depth = 0.04f;
    EXPECT_FALSE(floraWaterFits(*t.find("pondweed"), film)) << "a submerged plant in 4 cm of water";
    EXPECT_FALSE(floraWaterFits(*t.find("common_reed"), film)) << "an aquatic on a water film";
    EXPECT_FALSE(floraWaterFits(*t.find("willow"), upland)) << "willow is riparian (<= 8 m)";
}

// The adapter over the real generator: per column it equals the authoritative single-column query (waterSpanAt) and
// the carved-river flag; its distance is the exact nearest wet column within the reach; and two overlapping windows
// agree on their shared columns (seam-free).
TEST(FloraWater, AdapterMatchesTheAuthoritativeWater) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    // a window around a carved river (deterministic scan)
    glm::ivec2 c(-1);
    for (int z = 0; z < 8192 && c.x < 0; z += 96)
        for (int x = 0; x < 8192 && c.x < 0; x += 96)
            if (gen.sampleSurface(x, z).riverOrder >= 3) c = {x, z};
    ASSERT_GE(c.x, 0) << "no river found";
    const int x0 = c.x - 24, z0 = c.y - 24, n = 48;
    const PlannedWaterBlock b = plannedWaterForBlock(gen, x0, z0, n, n);
    ASSERT_EQ(b.cols.size(), size_t(n) * n);
    int wet = 0, flow = 0, bad = 0, overstated = 0;
    std::string why;
    for (int z = z0; z < z0 + n; ++z)
        for (int x = x0; x < x0 + n; ++x) {
            const PlannedWaterColumn& p = b.at(x, z);
            WaterSpan s;
            const bool has = gen.waterSpanAt(x, z, s) && s.valid();
            wet += p.hasWater;
            flow += p.flowing;
            // depth = the water over the REAL ground (the continuous bed the terrain is built from), not the span's
            // whole-metre bottom: live Rig E found spans 0.82 m deep over ground 4 cm below their top (p2c_rig_e_live)
            const float realDepth = has ? std::max(0.0f, s.topY - float(floraStemGroundVoxelY(gen, x, z)) / kVoxelsPerM) : 0.0f;
            if (has && s.depth() - realDepth > 0.25f) ++overstated;
            if (p.hasWater != has || (has && (std::abs(p.surfaceY - s.topY) > 1e-3f || std::abs(p.depth - realDepth) > 1e-3f)))
                if (bad++ < 4) why += "(" + std::to_string(x) + "," + std::to_string(z) + ") water mismatch (depth " +
                                      std::to_string(p.depth) + " vs real " + std::to_string(realDepth) + "); ";
            if (p.flowing && !(gen.sampleSurface(x, z).riverOrder >= 3))
                if (bad++ < 4) why += "flowing off a river; ";
        }
    // distance: brute force on every dry column, over a WIDER block's wet columns (each checked above against
    // waterSpanAt on the window; the wide block's extra ring agrees by the seam test below)
    const int R = kFloraWaterReach;
    const PlannedWaterBlock wide = plannedWaterForBlock(gen, x0 - R, z0 - R, n + 2 * R, n + 2 * R);
    for (int z = z0; z < z0 + n; ++z)
        for (int x = x0; x < x0 + n; ++x) {
        if (b.at(x, z).hasWater) continue;
        float best = float(R);
        for (int dz = -R; dz <= R; ++dz)
            for (int dx = -R; dx <= R; ++dx)
                if (wide.at(x + dx, z + dz).hasWater) best = std::min(best, float(std::hypot(dx, dz)));
        if (std::abs(b.at(x, z).distanceToWater - best) > 1e-3f)
            if (bad++ < 6) why += "distance at (" + std::to_string(x) + "," + std::to_string(z) + ") " +
                                  std::to_string(b.at(x, z).distanceToWater) + " vs " + std::to_string(best) + "; ";
    }
    // seam-free: a window shifted by 20 m agrees on the overlap
    const PlannedWaterBlock b2 = plannedWaterForBlock(gen, x0 + 20, z0 + 20, n, n);
    for (int z = z0 + 20; z < z0 + n; ++z)
        for (int x = x0 + 20; x < x0 + n; ++x)
            if (b.at(x, z).hasWater != b2.at(x, z).hasWater || std::abs(b.at(x, z).distanceToWater - b2.at(x, z).distanceToWater) > 1e-3f)
                if (bad++ < 8) why += "windows disagree at (" + std::to_string(x) + "," + std::to_string(z) + "); ";
    std::printf("[adapter] window %dx%d at (%d,%d): %d wet columns, %d flowing, %d where the span overstates the real depth by > 0.25 m\n",
                n, n, x0, z0, wet, flow, overstated);
    EXPECT_GT(wet, 20) << "the window must contain water (negative control)";
    EXPECT_GT(flow, 0);
    EXPECT_EQ(bad, 0) << why;
}


// §7.1 (a) with WATER PLANTS (phase 2c): a 2x2-chunk region over a carved river, generated one chunk at a time, equals
// the region generated whole, voxel for voxel -- the planned-water adapter and the aquatic layer are chunk-invisible.
#include <limits>
TEST(FloraWater, AquaticRegionChunksEqualTheRegionGeneratedWhole) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraForgeV2());
    const int cx0 = 936 / 32 - 1, cz0 = 1128 / 32 - 1, cx1 = cx0 + 1, cz1 = cz0 + 1;   // the river window (adapter test)
    float lo = std::numeric_limits<float>::max(), hi = -lo;
    for (int x = cx0 * 32; x < (cx1 + 1) * 32; ++x)
        for (int z = cz0 * 32; z < (cz1 + 1) * 32; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
    const glm::ivec3 cLo(cx0, int(std::floor((std::floor(lo) - 2) / 32.0f)), cz0);
    const glm::ivec3 cHi(cx1, int(std::floor((std::ceil(hi) + 30) / 32.0f)), cz1);
    VoxelArea whole = buildTerrainArea(gen, cLo * kChunkM, (cHi - cLo + 1) * kChunkM);
    const FloraStampStats wf = stampFlora(whole, gen, dir);
    int aquatic = 0;
    for (const auto& [n, c] : wf.stampedByName)
        if (const auto* s = gen.floraSpecies()->find(n); s && s->form == GrowthForm::Aquatic) aquatic += c;
    std::printf("[aquatic region] stamped %zu (aquatic %d) missing %zu empty %zu\n", wf.stamped, aquatic, wf.missing, wf.empty);
    ASSERT_GT(aquatic, 0) << "the region must hold water plants (else equality says nothing about them)";
    EXPECT_EQ(wf.missing, 0u);
    EXPECT_EQ(wf.empty, 0u);
    const int n = kChunkM * kVoxelsPerM;
    size_t bad = 0;
    std::string first;
    forEachRegionChunk(gen, cLo, cHi, &dir, [&](const RegionChunk& rc, const std::vector<std::string>& pal) {
        const glm::ivec3 off = (rc.chunk - cLo) * n;
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z) {
                    const std::string& want = whole.palette[whole.grid.mat[whole.grid.idx(off + glm::ivec3(x, y, z))]];
                    const std::string& got = pal[rc.grid.mat[rc.grid.idx({x, y, z})]];
                    if (want != got && bad++ < 3) first += want + " vs " + got + "; ";
                }
    }, nullptr, 4);
    EXPECT_EQ(bad, 0u) << first;
}

// Audit 2c #1: the adapter's depth is measured over the ground the STAMP stands the stem on -- pinned against the
// terrain actually BUILT (buildTerrainArea's voxels, independent code), at the stem voxel column (x*8+4, z*8+4), over a
// sloped river window. The first version compared plantGroundTopM with itself (circular).
TEST(FloraWater, DepthIsOverTheBuiltGroundAtTheStem) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    const int x0 = 960 - 12, z0 = 1152 - 12, n = 24;   // centred on the adapter test's river (window corner 936,1128)
    float lo = 1e9f, hi = -1e9f;
    for (int x = x0 - 1; x <= x0 + n; ++x)
        for (int z = z0 - 1; z <= z0 + n; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
    const int y0 = int(std::floor(lo)) - 2, ny = int(std::ceil(hi)) + 4 - y0;
    const VoxelArea a = buildTerrainArea(gen, {x0, y0, z0}, {n, ny, n});
    const PlannedWaterBlock b = plannedWaterForBlock(gen, x0, z0, n, n);
    int wet = 0, bad = 0, sloped = 0;
    std::string why;
    for (int z = z0; z < z0 + n; ++z)
        for (int x = x0; x < x0 + n; ++x) {
            const PlannedWaterColumn& c = b.at(x, z);
            if (!c.hasWater) continue;
            ++wet;
            const int vx = (x - x0) * kVoxelsPerM + kVoxelsPerM / 2, vz = (z - z0) * kVoxelsPerM + kVoxelsPerM / 2;
            int vy = 0;
            while (vy < a.grid.dim.y && a.grid.mat[a.grid.idx({vx, vy, vz})] != 0) ++vy;   // first air at the stem
            const float groundM = float(a.originVoxel.y + vy) / kVoxelsPerM;
            const float want = std::max(0.0f, c.surfaceY - groundM);
            {   // the old column-centre rule (h at x + 0.5), for the count of columns it got wrong
                const float h = gen.sampleSurface(x, z).bedHeight;
                if (std::abs(groundM - std::ceil((h + 0.5f) * 8.0f - 0.5f) / 8.0f) > 1e-4f) ++sloped;
            }
            if (std::abs(c.depth - want) > 1e-4f && bad++ < 4)
                why += "(" + std::to_string(x) + "," + std::to_string(z) + ") depth " + std::to_string(c.depth) +
                       " vs over the built ground " + std::to_string(want) + "; ";
        }
    std::printf("[stem ground] %d wet columns, %d where the built stem ground differs from the column-centre rule\n",
                wet, sloped);
    ASSERT_GT(wet, 20);
    EXPECT_EQ(bad, 0) << why;
}

// 2d.4: a LARGE window (the far tier's) reads water as direct waterSpansForBlock sub-blocks; small windows compose the
// memoized chunk tiles. The two paths must give the same answer for every column (wet, surface, depth, flowing, distance).
TEST(FloraWater, LargeWindowsEqualTheTiledAnswer) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    const int x0 = 960 - 100, z0 = 1152 - 100, n = 200;   // around the adapter test's river
    WorldGenerator far = gen;   // the far tier's mode (FarTerrainMesher sets it on its own copy)
    far.setFloraWaterDirect(true);
    const PlannedWaterBlock big = plannedWaterForBlock(far, x0, z0, n, n);
    int wet = 0, bad = 0;
    std::string why;
    for (int bz = 0; bz < n; bz += 50)
        for (int bx = 0; bx < n; bx += 50) {
            const PlannedWaterBlock small = plannedWaterForBlock(gen, x0 + bx, z0 + bz, 50, 50);   // tiled path
            for (int z = z0 + bz; z < z0 + bz + 50; ++z)
                for (int x = x0 + bx; x < x0 + bx + 50; ++x) {
                    const PlannedWaterColumn& a = big.at(x, z);
                    const PlannedWaterColumn& b = small.at(x, z);
                    wet += a.hasWater;
                    if (a.hasWater != b.hasWater || a.flowing != b.flowing || std::abs(a.surfaceY - b.surfaceY) > 1e-4f ||
                        std::abs(a.depth - b.depth) > 1e-4f || std::abs(a.distanceToWater - b.distanceToWater) > 1e-4f)
                        if (bad++ < 4) why += "(" + std::to_string(x) + "," + std::to_string(z) + "); ";
                }
        }
    std::printf("[large window] %dx%d: %d wet columns, %d differ from the tiled path\n", n, n, wet, bad);
    ASSERT_GT(wet, 100);
    EXPECT_EQ(bad, 0) << why;
}
