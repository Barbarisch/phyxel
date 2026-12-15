// docs/TreeSystemPlan.md §3.12 / §7.4 glow tests (phase 2d.3):
//   g1 -- an enchanted oak registers <= glow.maxLights lights (red: ~500 today, one per 1 m block of glowing bark);
//   g2 -- the same oak split across chunks registers exactly once, at identical positions;
//   g3 -- light intensity as a function of life state fades through decay (model level).
// Negative control: PHYXEL_FLORA_GLOW_STUB=1 restores the per-block emitter rule (g1 must fail under it).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include "core/MaterialRegistry.h"
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/EmissiveLights.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRootGlow() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
bool loadAll(const std::string& root, FloraSpeciesTable& t) {
    return Core::MaterialRegistry::instance().loadFromJson(root + "/resources/materials.json") &&
           t.load(root + "/resources/tree_growth.json");
}
ForgedPlant plantAt(const FloraSpecies& s, uint64_t seed, double age, int decay) {
    PlantRequest r;
    r.species = &s;
    r.seed = seed;
    r.age = age;
    r.decayStage = decay;
    return floraPlant(r);
}
/// today's emitter rule over the plant's voxels: ONE light per 1 m block holding any emitting voxel
size_t blockLightsOf(const ForgedPlant& p) {
    const auto em = emitterMaterials(p.palette);
    std::set<std::tuple<int, int, int>> blocks;
    for (int x = 0; x < p.dim.x; ++x)
        for (int y = 0; y < p.dim.y; ++y)
            for (int z = 0; z < p.dim.z; ++z) {
                const uint8_t m = p.mat[p.idx({x, y, z})];
                if (!m || em[m].t <= 0) continue;
                const glm::ivec3 c = glm::ivec3(x, y, z) + p.origin;
                blocks.insert({int(std::floor(c.x / 8.0)), int(std::floor(c.y / 8.0)), int(std::floor(c.z / 8.0))});
            }
    return blocks.size();
}
void glowForge(WorldGenerator& gen) {
    WorldRecipe r = WorldRecipe::fromJson(gen.makeRecipe().toJson());
    ASSERT_EQ(r.floraGenerator, "forge-v2");
    for (auto& b : r.biomes) {
        b.flora = {{"enchanted_oak", 1}};
        b.floraDensity = 0.9f;
        b.floraSpacing = 9;
        b.floraAgeMin = 0.2f;
        b.floraAgeMax = 0.8f;
        b.extraLayers.clear();
        WorldRecipe::FloraLayerTune L;
        L.density = 0.6f; L.spacing = 4; L.items = {{"forge_bush_glow_green", 1}, {"forge_bush_glow_blue", 1}};
        L.ageMin = 0.2f; L.ageMax = 0.8f;
        b.extraLayers.push_back(L);
    }
    gen.applyRecipe(r);
    ASSERT_TRUE(gen.floraForgeV2());
}
}  // namespace

// g1
TEST(FloraGlow, EnchantedOakRegistersAtMostMaxLights) {
    const std::string root = repoRootGlow();
    ASSERT_FALSE(root.empty());
    FloraSpeciesTable t;
    ASSERT_TRUE(loadAll(root, t));
    const FloraSpecies* oak = t.find("enchanted_oak");
    ASSERT_NE(oak, nullptr);
    ASSERT_EQ(oak->glow.maxLights, 4);
    size_t worst = 0, plantTotal = 0, worstBlock = 0;
    for (double frac : {0.15, 0.4, 0.8})
        for (uint64_t seed : {3ull, 11ull, 29ull}) {
            const double age = frac * oak->maxLifespanYr;
            const ForgedPlant p = plantAt(*oak, seed, age, 0);
            ASSERT_GT(p.cells, 0u);
            const size_t block = blockLightsOf(p);
            const size_t plant = plantGlowLights(*oak, p, seed, age, 0).size();
            worst = std::max(worst, block + plant);
            worstBlock = std::max(worstBlock, block);
            plantTotal += plant;
        }
    std::printf("[g1] worst lights per enchanted oak %zu (per-block scan %zu); plant lights over 9 oaks %zu\n", worst,
                worstBlock, plantTotal);
    EXPECT_LE(worst, size_t(oak->glow.maxLights));
    EXPECT_EQ(worstBlock, 0u) << "the per-block emitter scan must skip floraGlow materials";
    EXPECT_GE(plantTotal, 9u) << "every enchanted oak must register at least one light (not vacuous)";
}

// g2
TEST(FloraGlow, LightsRegisterOncePerPlantAcrossChunks) {
    const std::string root = repoRootGlow();
    ASSERT_FALSE(root.empty());
    FloraSpeciesTable t;
    ASSERT_TRUE(loadAll(root, t));
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    glowForge(gen);
    const int cx0 = 255, cx1 = 256, cz0 = 3, cz1 = 4;
    float lo = std::numeric_limits<float>::max(), hi = -lo;
    for (int x = cx0 * kChunkM; x < (cx1 + 1) * kChunkM; ++x)
        for (int z = cz0 * kChunkM; z < (cz1 + 1) * kChunkM; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
    const int cy0 = int(std::floor((std::floor(lo) - 2) / 32.0f)), cy1 = int(std::floor((std::ceil(hi) + 30) / 32.0f));
    const int N = kChunkM * kVoxelsPerM;
    using L = FloraStampStats::PlantLight;
    auto key = [](const L& l) { return std::make_tuple(l.plantId, l.index, l.worldPos.x, l.worldPos.y, l.worldPos.z); };
    // whole region, one owner box
    VoxelArea whole = buildTerrainArea(gen, glm::ivec3(cx0, cy0, cz0) * kChunkM,
                                       glm::ivec3(cx1 - cx0 + 1, cy1 - cy0 + 1, cz1 - cz0 + 1) * kChunkM);
    const std::pair<glm::ivec3, glm::ivec3> wbox{glm::ivec3(cx0, cy0, cz0) * N, glm::ivec3(cx1 + 1, cy1 + 1, cz1 + 1) * N - 1};
    const FloraStampStats ws = stampFlora(whole, gen, dir, -1, nullptr, &wbox);
    std::vector<std::tuple<uint64_t, int, float, float, float>> a, b, control;
    for (const auto& l : ws.lights) a.push_back(key(l));
    // chunk by chunk (each chunk + a 1 m margin, as forEachRegionChunk), each chunk its own owner box
    for (int cx = cx0; cx <= cx1; ++cx)
        for (int cy = cy0; cy <= cy1; ++cy)
            for (int cz = cz0; cz <= cz1; ++cz) {
                VoxelArea ca = buildTerrainArea(gen, glm::ivec3(cx, cy, cz) * kChunkM - 1, glm::ivec3(kChunkM + 2));
                const std::pair<glm::ivec3, glm::ivec3> box{glm::ivec3(cx, cy, cz) * N, glm::ivec3(cx + 1, cy + 1, cz + 1) * N - 1};
                const FloraStampStats cs = stampFlora(ca, gen, dir, -1, nullptr, &box);
                for (const auto& l : cs.lights) b.push_back(key(l));
                // CONTROL: owning by the chunk's whole AREA (chunk + its 1 m margin) instead of the chunk proper --
                // plants whose stem sits in a margin are registered by two chunks
                const std::pair<glm::ivec3, glm::ivec3> areaBox{ca.originVoxel, ca.originVoxel + ca.grid.dim - 1};
                VoxelArea cc = buildTerrainArea(gen, glm::ivec3(cx, cy, cz) * kChunkM - 1, glm::ivec3(kChunkM + 2));
                for (const auto& l : stampFlora(cc, gen, dir, -1, nullptr, &areaBox).lights) control.push_back(key(l));
            }
    std::sort(a.begin(), a.end());
    std::sort(b.begin(), b.end());
    std::map<uint64_t, int> perPlant;
    for (const auto& k : a) ++perPlant[std::get<0>(k)];
    int over = 0;
    for (const auto& [id, n] : perPlant) over += n > 4;
    std::printf("[g2] whole region: %zu lights from %zu glowing plants (stamped %zu); chunk by chunk: %zu lights\n", a.size(),
                perPlant.size(), ws.stamped, b.size());
    ASSERT_GT(perPlant.size(), 3u) << "the region must hold glowing plants";
    EXPECT_EQ(over, 0) << "a plant with more lights than its species' maxLights";
    EXPECT_EQ(a, b) << "chunk-by-chunk registration must equal the whole region's: each plant once, same positions";
    std::printf("[g2] control (owned by chunk area incl. margin): %zu lights (%zd duplicates)\n", control.size(),
                std::ptrdiff_t(control.size()) - std::ptrdiff_t(a.size()));
    EXPECT_GT(control.size(), a.size()) << "the control must double-register margin plants (else the test cannot see it)";
}

// g3
TEST(FloraGlow, IntensityFadesThroughDecay) {
    const std::string root = repoRootGlow();
    ASSERT_FALSE(root.empty());
    FloraSpeciesTable t;
    ASSERT_TRUE(loadAll(root, t));
    for (const char* id : {"enchanted_oak", "glow_bush"}) {
        const FloraSpecies* s = t.find(id);
        ASSERT_NE(s, nullptr) << id;
        const double age = 0.5 * s->maxLifespanYr;
        double prev = 1e9;
        std::string trace;
        for (int d = 0; d <= 8; ++d) {
            PlantRequest r;
            r.species = s; r.seed = 5; r.age = age; r.decayStage = d;
            if (std::string(id) == "glow_bush") r.leafMatOverride = "LeafGlowGreen";
            const ForgedPlant p = floraPlant(r);
            double sum = 0;
            for (const auto& l : plantGlowLights(*s, p, 5, age, d)) sum += l.intensity;
            trace += std::to_string(d) + ":" + std::to_string(sum).substr(0, 5) + " ";
            EXPECT_LE(sum, prev + 1e-9) << id << " decay " << d << " brighter than decay " << d - 1;
            if (d == 0) EXPECT_GT(sum, 0.0) << id << " alive must glow";
            if (d >= 5) EXPECT_EQ(sum, 0.0) << id << " decay " << d << " must not glow";
            prev = sum;
        }
        std::printf("[g3] %s total intensity by decay stage: %s\n", id, trace.c_str());
    }
}
