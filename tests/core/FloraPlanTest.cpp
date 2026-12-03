// docs/TreeSystemPlan.md phase 2a: the forge-v2 flora plan + stamping on the 1/8 m world, and the pool-v1 pin.
#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <limits>
#include <set>
#include <string>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/StorageLab.h"
#include "core/WaterOccupancy.h"
#include "core/WorldStorage.h"
#include "core/ChunkManager.h"
#include "core/GameDefinitionLoader.h"
#include "core/voxfound/FloraPlan.h"
#include "physics/PhysicsWorld.h"
#include "core/voxfound/FloraForge.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRoot() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "biomes.json") && fs::exists(p / "resources" / "templates_g8")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}

uint64_t areaDigest(const VoxelArea& a) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < a.grid.mat.size(); ++i) {
        const std::string& n = a.palette[a.grid.mat[i]];
        for (char c : n) { h ^= uint8_t(c); h *= 1099511628211ull; }
        h ^= 0xFF; h *= 1099511628211ull;
    }
    return h;
}

VoxelArea forestArea(WorldGenerator& gen, int x, int z) {
    float lo = std::numeric_limits<float>::max(), hi = -lo;
    for (int xx = x - 1; xx <= x + 32; ++xx)
        for (int zz = z - 1; zz <= z + 32; ++zz) {
            const float h = gen.sampleSurface(xx, zz).bedHeight;
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
    const int y0 = int(std::floor(lo)) - 4, y1 = int(std::ceil(hi)) + 40;
    return buildTerrainArea(gen, {x, y0, z}, {32, y1 - y0, 32});
}
}  // namespace

// pool-v1 byte identity (§3.8): a world whose recipe has NO floraGenerator key keeps today's flora exactly. The biomes
// are a frozen copy of resources/biomes.json as of phase 2a's start (tests/core/data/flora_pool_v1_biomes.json); the
// golden digest was captured from the code BEFORE phase 2a (docs/evidence/flora/p2a_pool_v1_golden.txt).
TEST(FloraPlan, PoolV1StampingIsByteIdentical) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/tests/core/data/flora_pool_v1_biomes.json"));
    WorldRecipe legacy = WorldRecipe::fromJson(gen.makeRecipe().toJson());
    // a legacy recipe: whatever makeRecipe now writes for new worlds, an OLD world's stored recipe has no generator key
    nlohmann::json j = nlohmann::json::parse(legacy.toJson());
    j.erase("floraGenerator");
    j.erase("flora");
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));
    uint64_t d = 0;
    for (int x : {0, 160, 480}) {
        VoxelArea a = forestArea(gen, x, 96);
        stampFlora(a, gen, root + "/resources/templates_g8/nature");
        d = d * 31 + areaDigest(a);
    }
    std::printf("[pool-v1 digest] %llu\n", (unsigned long long)d);
    EXPECT_EQ(d, 11514005031098679513ull);
}

// §6 2a exit: on the shipped biomes, a forge-v2 world (the generator's own recipe -- what a definition asking for
// forge-v2 gets; new worlds DEFAULT to pool-v1 until phase 2d flips it) stamps every planned plant: no plant is
// "missing" (pool-v1: fern, bush_flower, shrub_flat, shrub_round, tree_apple have no 1/8 m template).
TEST(FloraPlan, NewWorldsStampEveryPlannedPlant) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    size_t placements = 0, missing = 0, empty = 0;
    std::string names;
    for (int x : {0, 160, 480, 960}) {
        VoxelArea a = forestArea(gen, x, 96);
        const FloraStampStats f = stampFlora(a, gen, root + "/resources/templates_g8/nature");
        placements += f.placements;
        missing += f.missing;
        empty += f.empty;
        for (const auto& n : f.missingNames) names += n + " ";
    }
    EXPECT_GT(placements, 20u);
    EXPECT_EQ(missing, 0u) << names;
    EXPECT_EQ(empty, 0u) << "a planned live / dead plant generated nothing (a generator failure, not a gone plant)";
}

namespace {
// A forge-v2 generator whose forest layers carry EVERY land species (§7.1 a: "generated plants of every form at mixed
// ages and life states"): trees, palm, shrubs, herbs, a fungus, succulents, and dead trees, at the stand-age field's
// mixed ages (fungi live ~10 days, so most of their cells show a later generation, a dead or a gone plant).
void allFormsForge(WorldGenerator& gen) {
    WorldRecipe r = WorldRecipe::fromJson(gen.makeRecipe().toJson());
    ASSERT_EQ(r.floraGenerator, "forge-v2");
    const std::vector<WorldRecipe::FloraItem> items = {
        {"oak", 3}, {"birch", 2}, {"scots_pine", 2}, {"spruce", 2}, {"maple", 2}, {"coconut_palm", 1}, {"acacia", 1},
        {"forge_dead_s", 2}, {"apple", 1}, {"redwood", 1}, {"kapok", 1}, {"elder_oak", 1}, {"enchanted_oak", 1}};
    const std::vector<WorldRecipe::FloraItem> under = {
        {"hazel", 2}, {"bracken", 2}, {"male_fern", 2}, {"foxglove", 2}, {"fly_agaric", 2}, {"saguaro", 1},
        {"prickly_pear", 1}, {"barrel_cactus", 1}, {"forge_bush_glow_blue", 1}};
    for (auto& b : r.biomes) {
        b.flora = items;
        b.floraDensity = 0.9f;
        b.floraSpacing = 5;
        b.floraAgeMin = 0.0f;
        b.floraAgeMax = 1.0f;   // up to maxLifespan (the planner clamps there); dead trees via forge_dead_s
        b.extraLayers.clear();
        WorldRecipe::FloraLayerTune L;
        L.density = 0.8f; L.spacing = 3; L.items = under; L.ageMin = 0.0f; L.ageMax = 1.0f;
        b.extraLayers.push_back(L);
    }
    gen.applyRecipe(r);
    ASSERT_TRUE(gen.floraForgeV2());
}
}  // namespace

// §7.1 (a) -- F2.8's invariant on forge-v2: a region of whole chunks generated ONE CHUNK AT A TIME equals the region
// generated whole, voxel for voxel, with generated plants of every land form at mixed ages and life states.
TEST(FloraPlan, ForgeV2RegionChunksEqualTheRegionGeneratedWhole) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    allFormsForge(gen);
    const int cx0 = 255, cx1 = 256, cz0 = 3, cz1 = 4;
    float gLo = std::numeric_limits<float>::max(), gHi = -gLo;
    for (int x = cx0 * kChunkM; x < (cx1 + 1) * kChunkM; ++x)
        for (int z = cz0 * kChunkM; z < (cz1 + 1) * kChunkM; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            gLo = std::min(gLo, h); gHi = std::max(gHi, h);
        }
    const int cy0 = int(std::floor((std::floor(gLo) - 2) / float(kChunkM)));
    const int cy1 = int(std::floor((std::ceil(gHi) + 30) / float(kChunkM)));
    const glm::ivec3 cLo(cx0, cy0, cz0), cHi(cx1, cy1, cz1), nC = cHi - cLo + 1;
    VoxelArea whole = buildTerrainArea(gen, cLo * kChunkM, nC * kChunkM);
    const FloraStampStats wf = stampFlora(whole, gen, dir);
    std::printf("[forge-v2 region] planned %zu stamped %zu gone %zu missing %zu; by species:", wf.placements,
                wf.stamped, wf.gone, wf.missing);
    for (const auto& [n, c] : wf.stampedByName) std::printf(" %s %d", n.c_str(), c);
    std::printf("\n");
    ASSERT_GT(wf.stamped, 30u);
    EXPECT_EQ(wf.missing, 0u);
    EXPECT_GE(wf.stampedByName.size(), 12u) << "most forms present";
    EXPECT_GT(wf.stampedByName.count("redwood") + wf.stampedByName.count("kapok") + wf.stampedByName.count("elder_oak"), 0u)
        << "a giant must be in the region (margin straddle)";
    const int n = kChunkM * kVoxelsPerM;
    size_t bad = 0, solid = 0;
    std::string first;
    forEachRegionChunk(gen, cLo, cHi, &dir, [&](const RegionChunk& rc, const std::vector<std::string>& pal) {
        const glm::ivec3 off = (rc.chunk - cLo) * n;
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z) {
                    const glm::ivec3 p(x, y, z);
                    const std::string& want = whole.palette[whole.grid.mat[whole.grid.idx(off + p)]];
                    const std::string& got = pal[rc.grid.mat[rc.grid.idx(p)]];
                    solid += got != "air";
                    if (want != got && bad++ < 3)
                        first += "chunk (" + std::to_string(rc.chunk.x) + "," + std::to_string(rc.chunk.y) + "," +
                                 std::to_string(rc.chunk.z) + ") voxel (" + std::to_string(x) + "," + std::to_string(y) +
                                 "," + std::to_string(z) + ") whole " + want + " chunk " + got + "; ";
                }
    }, nullptr, 4);
    EXPECT_GT(solid, 0u);
    EXPECT_EQ(bad, 0u) << first;
}

// §3.11 gate invariant (phase 2a): in a 3x3-chunk Perlin region of a NEW (forge-v2) world, no LAND plant stands on a
// water, cliff, snow, river-bed or road column. Checked here from the column itself (sampleColumn / waterSpanAt), not
// through the planner's gate function.
TEST(FloraPlan, ForgeV2GateInvariant) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraForgeV2());
    int checked = 0, bad = 0;
    std::string why;
    for (int ox : {0, 4096})
        for (int oz : {0, 2048}) {
            const auto plan = gen.planFlora(ox, oz, ox + 95, oz + 95, 0);
            for (const auto& p : plan) {
                const WorldGenerator::ColumnSample c = gen.sampleSurface(p.worldX, p.worldZ);
                WaterSpan w;
                const bool water = gen.waterSpanAt(p.worldX, p.worldZ, w) && w.topY > float(c.surfaceY) + 1.0f;
                const bool fail = c.surfaceMat == "Stone" || c.surfaceMat == "Snow" || c.riverOrder > 0 ||
                                  c.roadClass > 0 || water;
                ++checked;
                if (fail && bad++ < 5)
                    why += p.species + " at (" + std::to_string(p.worldX) + "," + std::to_string(p.worldZ) + ") " +
                           c.surfaceMat + (water ? " water" : "") + "; ";
            }
        }
    std::printf("[gate] %d plants checked\n", checked);
    EXPECT_GT(checked, 50);
    EXPECT_EQ(bad, 0) << why;
}

// ======================================================================================= phase-2a solution-audit tests
namespace {
nlohmann::json newRecipeJson(WorldGenerator& gen) { return nlohmann::json::parse(gen.makeRecipe().toJson()); }
}  // namespace

// Audit 1: an OLD pool-v1 world whose stored recipe carries NO items / layers keeps the shipped biomes.json bands
// (WorldGenerator::applyRecipe's C2 guard). Phase 2a's forge-only additions (cacti, understory herbs) must never reach
// those bands, or such a world's understory picks change. Same golden as PoolV1StampingIsByteIdentical: the shipped
// bands must equal the frozen pre-2a copy for pool-v1.
TEST(FloraPlan, PoolV1RecipeWithoutItemsKeepsThePre2aBands) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(gen);
    j.erase("flora");
    for (auto& b : j["biomes"]) {
        b["flora"]["items"] = nlohmann::json::array();
        b["flora"].erase("standAge");
        b["floraLayers"] = nlohmann::json::array();
    }
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));
    ASSERT_FALSE(gen.floraForgeV2());
    uint64_t d = 0;
    for (int x : {0, 160, 480}) {
        VoxelArea a = forestArea(gen, x, 96);
        stampFlora(a, gen, root + "/resources/templates_g8/nature");
        d = d * 31 + areaDigest(a);
    }
    std::printf("[pool-v1 item-less digest] %llu\n", (unsigned long long)d);
    EXPECT_EQ(d, 11514005031098679513ull);
}

// Audit 2: a world.db with saved chunks but no recipe (made before recipes existed) keeps pool-v1; only an empty DB is
// a new world. Read back from a real SQLite file.
TEST(FloraPlan, RecipeForAWorldWithSavedChunksStaysPoolV1) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    const auto path = std::filesystem::temp_directory_path() / "phyxel_flora_legacy_world.db";
    std::filesystem::remove(path);
    {
        WorldStorage ws(path.string());
        ASSERT_TRUE(ws.initialize());
        EXPECT_FALSE(ws.hasSavedChunks());
        EXPECT_EQ(floraGeneratorForNewWorld("forge-v2", ws.hasSavedChunks()), "forge-v2") << "an empty DB is a new world";
        ASSERT_TRUE(ws.saveVoxFoundBlob({0, 0, 0}, {1, 2, 3, 4}));
        EXPECT_TRUE(ws.hasSavedChunks());
        EXPECT_EQ(floraGeneratorForNewWorld("forge-v2", ws.hasSavedChunks()), "pool-v1") << "an existing world";
    }
    std::filesystem::remove(path);
}

// Audit 3: planning one chunk + its margin is bounded by the chunk's OWN terrain build (the work it rides on), measured
// in this process: forge-v2 <= 1.5x the terrain build of that chunk. (The audit measured ~3 s per chunk; the symmetric
// window is the global max radius -- 60 m in the giants layer -- and every neighbour resampled its column. pool-v1's
// planning is printed for reference: it does a fraction of the work and is no budget.) Min of 3 runs each.
TEST(FloraPlan, ForgeV2PlanningCostIsBounded) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator pool(WorldGenerator::GenerationType::Perlin, 7u), forge(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(pool.loadBiomes(root + "/tests/core/data/flora_pool_v1_biomes.json"));
    ASSERT_TRUE(forge.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json pj = newRecipeJson(pool);
    pj.erase("flora");
    pool.applyRecipe(WorldRecipe::fromJson(pj.dump()));
    forge.applyRecipe(WorldRecipe::fromJson(forge.makeRecipe().toJson()));
    ASSERT_TRUE(forge.floraForgeV2());
    ASSERT_FALSE(pool.floraForgeV2());
    const int m = forge.floraMarginMeters();
    auto best3 = [](const std::function<void()>& f) {
        double best = 1e30;
        for (int r = 0; r < 3; ++r) {
            const auto t0 = std::chrono::steady_clock::now();
            f();
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        return best;
    };
    size_t np = 0, nf = 0;
    const double tp = best3([&] { np = pool.planFlora(-24, 96 - 24, 31 + 24, 96 + 31 + 24, 0).size(); });
    const double tf = best3([&] { nf = forge.planFlora(-m, 96 - m, 31 + m, 96 + 31 + m, 0).size(); });
    const double tt = best3([&] { (void)forestArea(forge, 0, 96); });
    std::printf("[plan cost] terrain build %.1f ms; forge-v2 plan %.1f ms (%zu plants, %.2fx terrain); pool-v1 plan "
                "%.1f ms (%zu plants)\n", tt, tf, nf, tf / tt, tp, np);
    EXPECT_GT(nf, 0u);
    EXPECT_LE(tf, 1.5 * tt) << "forge-v2 planning per chunk + margin vs that chunk's terrain build";
}

// Audit 4: the margin covers every plant. Each species at ages up to its maxLifespan over several seeds: no cell lies
// farther from its stem column's centre than floraMarginMeters() (a plant planned just outside a chunk's margin must
// not reach into the chunk).
TEST(FloraPlan, MarginCoversEveryPlantsReach) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraForgeV2());
    const double margin = gen.floraMarginMeters();
    double worst = 0;
    std::string worstWho;
    for (const auto& s : gen.floraSpecies()->all()) {
        const bool giant = s.maxHeightM > 40 || heightAt(s, s.maxLifespanYr) > 40;
        const int seeds = giant ? 3 : 8;
        for (double f : {0.3, 0.6, 1.0})
            for (int seed = 1; seed <= seeds; ++seed) {
                PlantRequest r;
                r.species = &s;
                r.seed = uint64_t(seed) * 7919u;
                r.age = f * s.maxLifespanYr;
                const ForgedPlant p = floraPlant(r);
                for (int x = 0; x < p.dim.x; ++x)
                    for (int y = 0; y < p.dim.y; ++y)
                        for (int z = 0; z < p.dim.z; ++z) {
                            if (!p.mat[p.idx({x, y, z})]) continue;
                            // cell centre relative to the stem column's centre (the stem voxel is at column centre)
                            const double dx = (x + p.origin.x + 0.5) / kVoxelsPerM, dz = (z + p.origin.z + 0.5) / kVoxelsPerM;
                            const double d = std::hypot(dx, dz) + 0.5;   // + half a column: the column, not its centre
                            if (d > worst) { worst = d; worstWho = s.id + " age " + std::to_string(r.age) + " seed " + std::to_string(seed); }
                        }
            }
    }
    std::printf("[margin] worst reach %.2f m (%s), margin %.0f m\n", worst, worstWho.c_str(), margin);
    EXPECT_LE(worst, margin) << worstWho;
}

// Audit 5: the process-wide plant cache is keyed by the species TABLE, not just its version: two worlds whose recipe
// snapshots differ (same version number) never share plants, whatever order they stamp in.
TEST(FloraPlan, PlantCacheKeysTheSpeciesTable) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator a(WorldGenerator::GenerationType::Perlin, 7u), b(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(a.loadBiomes(root + "/resources/biomes.json"));
    ASSERT_TRUE(b.loadBiomes(root + "/resources/biomes.json"));
    allFormsForge(a);
    allFormsForge(b);
    nlohmann::json j = nlohmann::json::parse(b.makeRecipe().toJson());
    for (auto& [id, sp] : j["flora"]["species"]["species"].items())   // every tree 30 % shorter, same table version
        if (sp.contains("height") && sp["height"].contains("hmax"))
            sp["height"]["hmax"] = sp["height"]["hmax"].get<double>() * 0.7;
    b.applyRecipe(WorldRecipe::fromJson(j.dump()));
    ASSERT_TRUE(b.floraForgeV2());
    const std::string dir = root + "/resources/templates_g8/nature";
    auto digestOf = [&](WorldGenerator& g) {
        VoxelArea area = forestArea(g, 160, 96);
        stampFlora(area, g, dir);
        return areaDigest(area);
    };
    FloraCache::global().clear();
    const uint64_t bAlone = digestOf(b);
    FloraCache::global().clear();
    const uint64_t aFirst = digestOf(a);
    const uint64_t bAfterA = digestOf(b);
    EXPECT_NE(aFirst, bAlone) << "the perturbed table must change the plants (control)";
    EXPECT_EQ(bAfterA, bAlone) << "world B's plants depend on whether world A stamped first";
}

// Audit 6: the recipe pins the flora generator version; a world made by another version is flagged at apply (the
// model cannot run an old version: unsaved chunks of such a world may differ from its saved ones -- logged loudly).
TEST(FloraPlan, RecipePinsTheGeneratorVersion) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(gen);
    ASSERT_TRUE(j.contains("flora"));
    EXPECT_EQ(j["flora"].value("generatorVersion", -1), kFloraGeneratorVersion);
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));
    EXPECT_FALSE(gen.floraVersionMismatch());
    j["flora"]["generatorVersion"] = kFloraGeneratorVersion + 1;
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));
    EXPECT_TRUE(gen.floraVersionMismatch());
    EXPECT_TRUE(gen.floraForgeV2()) << "a mismatch warns; it does not drop the world's flora";
}

// Audit 7: no plant's GROUND-LEVEL stem wood (trunk, root flare, stalk; the lowest metre) stands on a river-bed, road or
// water column -- checked on the generated plant itself, not on the stem column alone. Negative control: the windows
// are chosen where such columns exist, and their count is asserted.
TEST(FloraPlan, ForgeV2GroundWoodNeverOnAGatedColumn) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraForgeV2());
    auto gated = [&](int x, int z) {
        const WorldGenerator::ColumnSample c = gen.sampleSurface(x, z);
        WaterSpan w;
        const bool water = gen.waterSpanAt(x, z, w) && w.topY > float(c.surfaceY) + 1.0f;
        return c.riverOrder > 0 || c.roadClass > 0 || water;
    };
    // windows centred on river / water columns (deterministic scan)
    std::vector<glm::ivec2> centres;
    for (int z = 0; z < 8192 && centres.size() < 4; z += 96)
        for (int x = 0; x < 8192 && centres.size() < 4; x += 96) {
            const WorldGenerator::ColumnSample c = gen.sampleSurface(x, z);
            if (c.riverOrder <= 0) continue;
            bool far = true;
            for (const auto& q : centres) far = far && (std::abs(q.x - x) > 512 || std::abs(q.y - z) > 512);
            if (far) centres.push_back({x, z});
        }
    ASSERT_GE(centres.size(), 2u) << "no river found to test against";
    size_t gatedCols = 0, plants = 0, woodCols = 0;
    int bad = 0;
    std::string why;
    for (const auto& c0 : centres) {
        for (int x = c0.x - 40; x <= c0.x + 40; ++x)   // (riverOrder alone: waterSpanAt per column costs minutes)
            for (int z = c0.y - 40; z <= c0.y + 40; ++z) gatedCols += gen.sampleSurface(x, z).riverOrder > 0;
        for (const auto& p : gen.planFlora(c0.x - 40, c0.y - 40, c0.x + 40, c0.y + 40, 0)) {
            const FloraSpecies* sp = gen.floraSpecies()->find(p.species);
            ASSERT_NE(sp, nullptr) << p.species;
            PlantClock clock;
            clock.cellSeed = p.cellSeed;
            clock.age0 = p.age0;
            clock.regrowth = gen.floraRegrowth();
            const PlantLife life = plantLifeAt(*sp, clock, 0.0);
            if (life.state == LifeState::Gone || life.state == LifeState::Unborn) continue;
            PlantRequest r;
            r.species = sp;
            r.seed = life.seed;
            r.age = life.age;
            r.decayStage = life.decayStage;
            r.leafMatOverride = p.leafMat;
            const ForgedPlant fp = floraPlant(r);
            ++plants;
            std::set<std::pair<int, int>> cols;
            for (int x = 0; x < fp.dim.x; ++x)
                for (int y = 0; y < fp.dim.y; ++y) {
                    if (y + fp.origin.y >= kVoxelsPerM) break;   // the lowest metre above the ground only
                    for (int z = 0; z < fp.dim.z; ++z) {
                        const uint8_t m = fp.mat[fp.idx({x, y, z})];
                        if (!m) continue;
                        const std::string& n = fp.palette[m];
                        const bool stem = n.rfind("Log", 0) == 0 || n == "enchanted_bark" || n == "enchanted_log" ||
                                          n.rfind("Cactus", 0) == 0 || n == "MushroomStem";
                        if (!stem) continue;
                        const int vx = kVoxelsPerM / 2 + fp.origin.x + x, vz = kVoxelsPerM / 2 + fp.origin.z + z;
                        cols.insert({p.worldX + int(std::floor(vx / double(kVoxelsPerM))),
                                     p.worldZ + int(std::floor(vz / double(kVoxelsPerM)))});
                    }
                }
            woodCols += cols.size();
            for (const auto& [x, z] : cols)
                if (gated(x, z) && bad++ < 5)
                    why += p.species + " age " + std::to_string(int(life.age)) + " stem (" + std::to_string(p.worldX) +
                           "," + std::to_string(p.worldZ) + ") wood on (" + std::to_string(x) + "," + std::to_string(z) + "); ";
        }
    }
    std::printf("[ground wood] %zu windows, %zu gated columns, %zu plants, %zu wood columns\n", centres.size(),
                gatedCols, plants, woodCols);
    EXPECT_GT(gatedCols, 200u) << "negative control: the windows must contain river columns";
    EXPECT_GT(plants, 30u);
    EXPECT_EQ(bad, 0) << why;
}

// Audit 9: a forge-v2 recipe whose species table does not load means NO flora, never a silent fall-back to pool-v1.
TEST(FloraPlan, BrokenSpeciesTableMeansNoFlora) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(gen);
    j["flora"]["species"] = "{ this is not a species table";
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));
    EXPECT_TRUE(gen.floraOff());
    EXPECT_EQ(gen.planFlora(0, 96, 95, 191, 0).size(), 0u);
}

// Audit 11: a species table whose margin is over the 32 m cap is REFUSED at load (§3.7), loudly: no flora.
TEST(FloraPlan, MarginOverTheCapRefusesFlora) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(gen);
    j["flora"]["species"]["margin_m"]["value"] = 40.0;
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));
    EXPECT_TRUE(gen.floraOff());
    EXPECT_EQ(gen.planFlora(0, 96, 95, 191, 0).size(), 0u);
}


// ======================================================================================= phase-2a second-audit tests
// Audit-2 #2: floraGroundRadiusM (what the planner keeps off rivers / roads / water) bounds every plant's lowest-metre
// stem wood -- every non-aquatic species, young to old, alive and decayed, several seeds. Gate-free: the generated
// plant against the function.
TEST(FloraPlan, GroundRadiusBoundsEveryPlantsLowestMetreWood) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraForgeV2());
    int bad = 0, checked = 0;
    std::string why;
    for (const auto& s : gen.floraSpecies()->all()) {
        if (s.form == GrowthForm::Aquatic) continue;   // aquatic plants stand in water by design (§3.9)
        const bool giant = heightAt(s, s.maxLifespanYr) > 40;
        const std::vector<double> fracs = giant ? std::vector<double>{0.05, 0.3, 1.0}
                                                : std::vector<double>{0.02, 0.05, 0.1, 0.3, 0.6, 1.0};
        const std::vector<int> decays = giant ? std::vector<int>{0, 6} : std::vector<int>{0, 3, 6, 7};
        for (double f : fracs)
            for (int dstage : decays)
                for (int seed = 1; seed <= (giant ? 1 : 3); ++seed) {
                    PlantRequest r;
                    r.species = &s;
                    r.seed = uint64_t(seed) * 104729u;
                    r.age = f * s.maxLifespanYr;
                    r.decayStage = dstage;
                    const ForgedPlant p = floraPlant(r);
                    double worst = 0;
                    for (int x = 0; x < p.dim.x; ++x)
                        for (int y = 0; y < p.dim.y; ++y) {
                            if (y + p.origin.y >= kVoxelsPerM) break;
                            for (int z = 0; z < p.dim.z; ++z) {
                                const uint8_t m = p.mat[p.idx({x, y, z})];
                                if (!m) continue;
                                const std::string& n = p.palette[m];
                                const bool stem = n.rfind("Log", 0) == 0 || n == "enchanted_bark" || n == "enchanted_log" ||
                                                  n.rfind("Cactus", 0) == 0 || n == "MushroomStem";
                                if (!stem) continue;
                                // the cell's far corner from the stem column's centre (the stem voxel's centre)
                                const double dx = (std::abs(x + p.origin.x + 0.5) + 0.5) / kVoxelsPerM;
                                const double dz = (std::abs(z + p.origin.z + 0.5) + 0.5) / kVoxelsPerM;
                                worst = std::max(worst, std::hypot(dx, dz));
                            }
                        }
                    ++checked;
                    const double gr = floraGroundRadiusM(s, r.age);
                    if (worst > gr && bad++ < 8)
                        why += s.id + " age " + std::to_string(int(r.age)) + " decay " + std::to_string(dstage) +
                               ": wood at " + std::to_string(worst) + " m > " + std::to_string(gr) + " m; ";
                }
    }
    std::printf("[ground radius] %d plants checked, %d over the bound\n", checked, bad);
    EXPECT_EQ(bad, 0) << why;
}

// Audit-2 #1: the loader's first-recipe decision, through the REAL loader on a real world.db: a DB that already holds
// chunks keeps pool-v1 (no flora key persisted); a fresh DB pins forge-v2; the definition can ask either way.
namespace {
std::string loaderRecipe(const nlohmann::json& world, bool preSaveChunk) {
    const auto path = std::filesystem::temp_directory_path() / "phyxel_flora_loader_world.db";
    std::filesystem::remove(path);
    std::string recipe;
    {
        if (preSaveChunk) {
            WorldStorage ws(path.string());
            if (!ws.initialize() || !ws.saveVoxFoundBlob({5, 5, 5}, {1, 2, 3, 4})) return "<storage failed>";
        }
        Phyxel::Physics::PhysicsWorld physics;
        if (!physics.initialize()) return "<physics failed>";
        ChunkManager cm;
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        cm.setPhysicsWorld(&physics);
        if (!cm.initializeWorldStorage(path.string())) return "<cm storage failed>";
        Phyxel::Core::GameSubsystems subs;
        subs.chunkManager = &cm;
        const auto r = Phyxel::Core::GameDefinitionLoader::load(nlohmann::json{{"world", world}}, subs);
        if (!r.success) return "<load failed: " + r.error + ">";
        recipe = cm.getWorldStorage()->getMeta("recipe");
    }
    std::filesystem::remove(path);
    return recipe;
}
std::string floraGeneratorOf(const std::string& recipeJson) {
    if (recipeJson.empty() || recipeJson[0] == '<') return recipeJson;
    return WorldRecipe::fromJson(recipeJson).floraGenerator;
}
}  // namespace

TEST(FloraPlan, LoaderPinsTheFloraGeneratorOfANewRecipe) {
    ASSERT_FALSE(repoRoot().empty());
    const nlohmann::json flat = {{"type", "Flat"}, {"seed", 13},
                                 {"from", {{"x", 0}, {"y", 0}, {"z", 0}}}, {"to", {{"x", 0}, {"y", 0}, {"z", 0}}}};
    // until phase 2d (far tiers per plant) a new world defaults to pool-v1; it asks for forge-v2 explicitly
    EXPECT_EQ(floraGeneratorOf(loaderRecipe(flat, false)), "pool-v1") << "new worlds stay pool-v1: the flip waits on the far tier's water cost (2d.4, owner)";
    nlohmann::json askForge = flat;
    askForge["floraGenerator"] = "forge-v2";
    EXPECT_EQ(floraGeneratorOf(loaderRecipe(askForge, false)), "forge-v2") << "the definition asked for forge-v2";
    EXPECT_EQ(floraGeneratorOf(loaderRecipe(askForge, true)), "pool-v1") << "saved pool-v1 chunks win over the ask";
    const std::string legacy = loaderRecipe(flat, true);
    EXPECT_EQ(floraGeneratorOf(legacy), "pool-v1") << "a world.db with chunks but no recipe is an existing world";
    EXPECT_FALSE(legacy.empty() || legacy[0] == '<' || nlohmann::json::parse(legacy).contains("flora"))
        << "a pool-v1 recipe has no (top-level) flora block";
    EXPECT_EQ(legacy.find("standAge"), std::string::npos) << "a pool-v1 recipe carries no forge-only stand ages";
    nlohmann::json askPool = flat;
    askPool["floraGenerator"] = "pool-v1";
    EXPECT_EQ(floraGeneratorOf(loaderRecipe(askPool, false)), "pool-v1") << "the definition asked for pool-v1";
    // the pure rule behind it (no world.db: inline worlds stay pool-v1 unless asked)
    EXPECT_EQ(floraGeneratorForNewWorld("", false), "pool-v1") << "default flip deferred (2d.4): owner decision pending";
    EXPECT_EQ(floraGeneratorForNewWorld("forge-v2", false), "forge-v2");
    EXPECT_EQ(floraGeneratorForNewWorld("forge-v2", true), "pool-v1") << "saved pool-v1 chunks win";
}

// Audit-2 #6: a pool-v1 recipe is the pre-2a JSON -- no flora block and no stand ages (they are forge-only).
TEST(FloraPlan, PoolV1RecipeJsonHasNoForgeKeys) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(gen);
    j.erase("flora");
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));   // an applied pool-v1 world
    const std::string again = gen.makeRecipe().toJson();
    EXPECT_EQ(again.find("standAge"), std::string::npos);
    EXPECT_FALSE(nlohmann::json::parse(again).contains("flora"));
    EXPECT_EQ(WorldRecipe::fromJson(again).floraGenerator, "pool-v1");
}

// Audit-2 #5: malformed input never silently demotes a forge-v2 world, and never reads past an array.
TEST(FloraPlan, MalformedFloraInputIsRefusedNotMisread) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(gen);
    j["biomes"][0]["flora"]["standAge"] = {"x", 1};
    EXPECT_EQ(WorldRecipe::fromJson(j.dump()).floraGenerator, "forge-v2") << "a bad stand age demoted the world";
    FloraSpeciesMapData m;
    EXPECT_FALSE(m.parse(R"({"templates":{},"biomeAdditions":[{"biome":"Desert","layer":0,"items":[["saguaro"]]}]})"));
    EXPECT_FALSE(m.parse(R"({"templates":{},"dead":{"deadYearsFraction":[0.1]}})"));
    EXPECT_FALSE(m.parse(R"({"templates":{},"standAgeDefault":{"layer0":[0.1]}})"));
    EXPECT_TRUE(m.parse(R"({"templates":{}})"));
}

// Audit-2 #7: the memoized two-pass planner equals the plain single-pass, unmemoized reference, placement for placement.
TEST(FloraPlan, MemoizedPlannerEqualsTheReference) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraForgeV2()) << "the oracle must compare the forge-v2 planner, not pool-v1 with itself";
    auto key = [](const std::vector<WorldGenerator::FloraPlacement>& v) {
        std::string s;
        for (const auto& p : v)
            s += p.species + "@" + std::to_string(p.worldX) + "," + std::to_string(p.worldZ) + ":" +
                 std::to_string(p.age0) + ";";
        return s;
    };
    size_t n = 0;
    for (glm::ivec2 o : {glm::ivec2(0, 96), glm::ivec2(4096, 2048)}) {
        floraPlanReferenceModeForTest(false);
        const auto fast = gen.planFlora(o.x, o.y, o.x + 95, o.y + 95, 0);
        floraPlanReferenceModeForTest(true);
        const auto ref = gen.planFlora(o.x, o.y, o.x + 95, o.y + 95, 0);
        floraPlanReferenceModeForTest(false);
        n += fast.size();
        EXPECT_EQ(key(fast), key(ref)) << "window " << o.x << "," << o.y;
    }
    EXPECT_GT(n, 50u);
}

// Audit-3 #1: a forge-v2 recipe whose flora block is malformed, or has no species snapshot, means flora OFF -- never
// a half-parsed recipe that silently reads TODAY's global species files.
TEST(FloraPlan, MalformedOrUnsnapshottedForgeRecipeMeansNoFlora) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(gen);
    j["flora"]["growth"] = "x";
    gen.applyRecipe(WorldRecipe::fromJson(j.dump()));
    EXPECT_TRUE(gen.floraOff()) << "growth:\"x\" half-parsed the flora block";
    WorldGenerator fresh(WorldGenerator::GenerationType::Perlin, 7u);   // a recipe with BOTH snapshots, then drop one
    ASSERT_TRUE(fresh.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json k = newRecipeJson(fresh);
    ASSERT_TRUE(k["flora"].contains("species") && k["flora"].contains("map"));
    k["flora"].erase("species");
    gen.applyRecipe(WorldRecipe::fromJson(k.dump()));
    EXPECT_TRUE(gen.floraOff()) << "a forge-v2 recipe with no species snapshot read the global file";
}

// Audit-3 #7: a stand-age pair is two finite numbers with 0 <= lo <= hi, or it is ignored (never half-kept).
TEST(FloraPlan, StandAgePairIsValidatedOrIgnored) {
    float lo = -1, hi = -1;
    EXPECT_FALSE(WorldRecipe::standAgePair(nlohmann::json{{"standAge", {-0.5, 0.8}}}, lo, hi));
    EXPECT_FALSE(WorldRecipe::standAgePair(nlohmann::json{{"standAge", {0.8, 0.2}}}, lo, hi));
    EXPECT_FALSE(WorldRecipe::standAgePair(nlohmann::json{{"standAge", {"x", 0.2}}}, lo, hi));
    EXPECT_EQ(lo, -1.0f);
    EXPECT_EQ(hi, -1.0f);
    EXPECT_TRUE(WorldRecipe::standAgePair(nlohmann::json{{"standAge", {0.1, 0.9}}}, lo, hi));
    EXPECT_FLOAT_EQ(lo, 0.1f);
    EXPECT_FLOAT_EQ(hi, 0.9f);
}

// Audit-4 #2/#3: a malformed or unknown flora block is kept VERBATIM through a recipe round-trip (a rewrite such as
// worldforge_apply must never destroy a world's valid snapshots), and an unknown generator name is flora OFF -- never
// a silent pool-v1.
TEST(FloraPlan, InvalidFloraBlockSurvivesARoundTripAndIsOff) {
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    WorldGenerator fresh(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(fresh.loadBiomes(root + "/resources/biomes.json"));
    nlohmann::json j = newRecipeJson(fresh);
    ASSERT_TRUE(j["flora"].contains("species"));
    j["flora"]["growth"] = "x";
    const nlohmann::json again = nlohmann::json::parse(WorldRecipe::fromJson(j.dump()).toJson());
    ASSERT_TRUE(again.contains("flora"));
    EXPECT_EQ(again["flora"], j["flora"]) << "the rewrite changed / dropped the malformed flora block";
    nlohmann::json u = newRecipeJson(fresh);
    u["flora"]["generator"] = "forge-v3";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(u.dump()));
    EXPECT_TRUE(gen.floraOff()) << "an unknown flora generator ran as pool-v1";
    EXPECT_EQ(gen.planFlora(0, 96, 95, 191, 0).size(), 0u);
}
