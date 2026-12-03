// docs/TreeSystemPlan.md §3.6 / §7.3, phase 2d: far tiers per plant. In a forge-v2 world every far-visible plant (tree,
// palm, succulent form, at least kFarFloraMinHeightM tall, not gone) has a far instance whose size is ITS OWN size at
// its life state -- not a per-species constant -- and a dead plant shows the bare shape class.
//
// The near reference is the stamp itself: floraPlant at the same life state the stamp uses (StorageLab stampFlora:
// plantLifeAt(species, {cellSeed, age0, regrowth}, G = 0)), measured from its voxels: height = top cell, crown = the
// farthest cell from the stem axis.
//
// RED before 2d: planTrees keys far rows by template-name prefix, so a forge oak of any age is the 9 m constant oak,
// and forge-only species (saguaro, maple, willow, ...) have no far instance at all.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/PlannedWater.h"
#include "graphics/FarTerrainMesher.h"
#include "graphics/FarTerrainTypes.h"

using namespace Phyxel;
using namespace Phyxel::Graphics;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRootFar() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}

struct NearSize { double heightM = 0, crownM = 0; bool drawn = false; };

NearSize nearStampSize(const FloraSpecies& sp, const PlantLife& life, const std::string& leafMat) {
    PlantRequest r;
    r.species = &sp;
    r.seed = life.seed;
    r.age = life.age;
    r.decayStage = life.decayStage;
    r.leafMatOverride = leafMat;
    const ForgedPlant p = floraPlant(r);
    NearSize n;
    if (!p.cells) return n;
    n.drawn = true;
    int top = -1 << 30;
    double crown = 0;
    for (int x = 0; x < p.dim.x; ++x)
        for (int y = 0; y < p.dim.y; ++y)
            for (int z = 0; z < p.dim.z; ++z) {
                if (!p.mat[p.idx({x, y, z})]) continue;
                const glm::ivec3 c = glm::ivec3(x, y, z) + p.origin;   // relative to the stem cell
                top = std::max(top, c.y);
                crown = std::max(crown, std::hypot(double(c.x), double(c.z)));
            }
    n.heightM = double(top + 1) / 8.0;
    n.crownM = (crown + 0.5) / 8.0;
    return n;
}
}  // namespace

TEST(FarFloraSize, FarInstancesCarryEachPlantsOwnSizeAndLifeState) {
    const std::string root = repoRootFar();
    ASSERT_FALSE(root.empty());
    auto gen = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen->loadBiomes(root + "/resources/biomes.json"));
    gen->applyRecipe(WorldRecipe::fromJson(gen->makeRecipe().toJson()));
    ASSERT_TRUE(gen->floraForgeV2());
    WorldGenerator ref = *gen;   // the same world, for the plan + the near reference
    const FloraSpeciesTable* table = ref.floraSpecies();
    ASSERT_NE(table, nullptr);
    FarTerrainMesher mesher(std::move(gen), [](const std::string&, int) -> uint16_t { return 0; });

    // forest / savanna / desert tiles (step 2: every tree kept, no subsampling)
    std::map<std::string, int> missingBySpecies, instBySpecies;
    std::vector<double> hErr, cErr;
    int eligible = 0, matched = 0, deadNotBare = 0, extra = 0, boundary = 0, deadBare = 0;
    for (const FarTileKey key : {FarTileKey{1, 2, 0}, FarTileKey{1, 7, 4}, FarTileKey{1, -6, 9}, FarTileKey{1, 12, -3},
                                 FarTileKey{1, -20, -14}, FarTileKey{1, 25, 18}, FarTileKey{1, -31, 22}, FarTileKey{1, 9, -27}}) {
        const FarTileMesh mesh = mesher.buildTile(key, 2);
        std::map<std::pair<int, int>, const FarTreeInstance*> byPos;
        for (const auto& t : mesh.trees)
            byPos[{mesh.originXZ.x + int(std::floor(t.localX)), mesh.originXZ.y + int(std::floor(t.localZ))}] = &t;
        const auto plan = ref.planFlora(mesh.originXZ.x, mesh.originXZ.y, mesh.originXZ.x + mesh.tileSize - 1,
                                        mesh.originXZ.y + mesh.tileSize - 1, 0);
        size_t used = 0;
        for (const auto& p : plan) {
            if (!p.forge) continue;
            const FloraSpecies* sp = table->find(p.species);
            if (!sp) continue;
            PlantClock clock;
            clock.cellSeed = p.cellSeed;
            clock.age0 = p.age0;
            clock.regrowth = ref.floraRegrowth();
            const PlantLife life = plantLifeAt(*sp, clock, 0.0);
            const bool form = sp->form == GrowthForm::Tree || sp->form == GrowthForm::Palm ||
                              sp->form == GrowthForm::Succulent;
            if (!form || life.state == LifeState::Gone || life.state == LifeState::Unborn) continue;
            const NearSize n = nearStampSize(*sp, life, p.leafMat);
            // the 2 m cut is decided on the species envelope (the far tier has no voxels); near it the stamp's own
            // height can fall either side -- those plants count neither as missing nor as extra
            if (n.drawn && std::abs(n.heightM - kFarFloraMinHeightM) < 0.5) {
                ++boundary;
                if (byPos.count({p.worldX, p.worldZ})) ++used;
                continue;
            }
            if (!n.drawn || n.heightM < kFarFloraMinHeightM) continue;
            ++eligible;
            const auto it = byPos.find({p.worldX, p.worldZ});
            if (it == byPos.end()) { ++missingBySpecies[p.species]; continue; }
            ++matched;
            ++used;
            ++instBySpecies[p.species];
            const FarTreeInstance& t = *it->second;
            hErr.push_back(std::abs(t.height - n.heightM) / n.heightM);
            cErr.push_back(std::abs(t.canopyR - n.crownM) / std::max(n.crownM, 0.25));
            if (life.state == LifeState::Dead && life.decayStage >= 2) {
                ++deadBare;
                if ((t.packed & 0x3u) != 3u) ++deadNotBare;
            }
        }
        extra += int(mesh.trees.size()) - int(used);
    }
    auto pct = [](std::vector<double> v, double q) {
        if (v.empty()) return 0.0;
        std::sort(v.begin(), v.end());
        return v[size_t(std::min<double>(v.size() - 1, q * (v.size() - 1)))];
    };
    std::printf("[far size] eligible %d, matched %d, extra far instances %d, dead-not-bare %d, within 0.5 m of the 2 m cut %d\n", eligible,
                matched, extra, deadNotBare, boundary);
    std::printf("[far size] height rel. error median %.3f p90 %.3f max %.3f | crown median %.3f p90 %.3f max %.3f\n",
                pct(hErr, 0.5), pct(hErr, 0.9), pct(hErr, 1.0), pct(cErr, 0.5), pct(cErr, 0.9), pct(cErr, 1.0));
    std::string miss;
    for (const auto& [k, v] : missingBySpecies) miss += k + " " + std::to_string(v) + "; ";
    std::printf("[far size] missing by species: %s\n", miss.c_str());
    std::string seen;
    for (const auto& [k, v] : instBySpecies) seen += k + " " + std::to_string(v) + "; ";
    std::printf("[far size] matched by species: %s\n", seen.c_str());
    EXPECT_GT(eligible, 150) << "the tiles must hold far-visible forge plants";
    EXPECT_EQ(matched, eligible) << "far-visible plants with no far instance: " << miss;
    EXPECT_EQ(extra, 0) << "far instances with no far-visible plant (gone / too small / not a tree form)";
    std::printf("[far size] dead (decay >= 2) far plants checked: %d\n", deadBare);
    EXPECT_GT(deadBare, 0) << "the sample must hold dead plants for the bare-shape check";
    EXPECT_EQ(deadNotBare, 0) << "dead plants (decay >= 2, leaves gone) must show the bare shape class";
    // PREDICTION (written before the fix, ART-DIRECTION bound on a card / scaled mesh standing in for one stamp):
    // height within 10% for the median and 20% at p90; crown within 25% median and 45% p90 (the forge's crowns
    // scatter around the species envelope; the far tier has no skeleton to measure).
    EXPECT_LE(pct(hErr, 0.5), 0.10);
    EXPECT_LE(pct(hErr, 0.9), 0.20);
    EXPECT_LE(pct(cErr, 0.5), 0.25);
    EXPECT_LE(pct(cErr, 0.9), 0.45);
}

// Every far-tier form in the species file has a far row (forge-only species -- saguaro, maple, willow, alder, the
// cacti -- had none before 2d), and the row table still fits the instance's 6-bit species id.
#include "graphics/TreeSpeciesTable.h"
TEST(FarFloraSize, EveryTreePalmAndSucculentSpeciesHasAFarRow) {
    const std::string root = repoRootFar();
    ASSERT_FALSE(root.empty());
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(root + "/resources/tree_growth.json"));
    size_t n = 0;
    treeSpeciesTable(n);
    EXPECT_LE(n, 64u) << "FarTreeInstance::packed holds a 6-bit species id";
    int checked = 0;
    std::string missing;
    for (const FloraSpecies& sp : t.all()) {
        const FloraSpecies* s = &sp;
        const std::string& id = sp.id;
        if (s->form != GrowthForm::Tree && s->form != GrowthForm::Palm && s->form != GrowthForm::Succulent) continue;
        ++checked;
        if (farRowForFloraSpecies(id) < 0) missing += id + " ";
    }
    EXPECT_GE(checked, 18);
    EXPECT_TRUE(missing.empty()) << "no far row: " << missing;
}

// docs/TreeSystemPlan.md 2d.4: the far tier's planning cost, forge-v2 vs pool-v1 (FarTerrainMesher::buildTile, which runs
// planFlora per far tile on the far-terrain worker). Measured and recorded, not bounded (the plan asks for the number).
#include <chrono>
TEST(FarFloraSize, FarTilePlanningCostForgeVsPool) {
    const std::string root = repoRootFar();
    ASSERT_FALSE(root.empty());
    auto make = [&](bool forge) {
        auto g = std::make_unique<WorldGenerator>(WorldGenerator::GenerationType::Perlin, 7u);
        EXPECT_TRUE(g->loadBiomes(root + "/resources/biomes.json"));
        WorldRecipe r = WorldRecipe::fromJson(g->makeRecipe().toJson());
        if (!forge) r.pinFloraPoolV1();
        g->applyRecipe(r);
        return g;
    };
    for (const int step : {2, 4, 8}) {
        double ms[2] = {0, 0};
        size_t trees[2] = {0, 0};
        for (int f = 0; f < 2; ++f) {
            FarTerrainMesher mesher(make(f == 1), [](const std::string&, int) -> uint16_t { return 0; });
            mesher.buildTile(FarTileKey{1, 1, 1}, step);   // warm the hydrology / caches
            const auto t0 = std::chrono::steady_clock::now();
            for (const FarTileKey k : {FarTileKey{1, 3, 0}, FarTileKey{1, -4, 5}, FarTileKey{1, 6, -2}})
                trees[f] += mesher.buildTile(k, step).trees.size();
            ms[f] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 3.0;
        }
        std::printf("[far cost] step %d (tile %d m): pool-v1 %.1f ms/tile (%zu trees), forge-v2 %.1f ms/tile (%zu trees), %.1fx\n",
                    step, 64 * step, ms[0], trees[0], ms[1], trees[1], ms[1] / std::max(ms[0], 1e-3));
    }
}

