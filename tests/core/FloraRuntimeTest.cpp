// docs/TreeSystemPlan.md phase 4: runtime growth -- the generator write path.
//   recomposeOverBase: a resident chunk recomposed over its base generated at the new G keeps every player edit and
//   takes everything else from the generator; equality (e) (§7.1): a chunk streamed in AFTER a tick (generated at the
//   new G, its saved edit layer composed) equals the same chunk resident through the tick (recomposed).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <string>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraForge.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRootRt() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
/// palette-independent comparison of two stores (names; "" = air)
size_t differ(const BlockStore& a, const std::vector<std::string>& pa, const BlockStore& b, const std::vector<std::string>& pb) {
    auto nm = [](const std::string& n) { return n.empty() ? std::string("air") : n; };
    size_t n = 0;
    const glm::ivec3 d = a.dim();
    for (int x = 0; x < d.x; ++x)
        for (int y = 0; y < d.y; ++y)
            for (int z = 0; z < d.z; ++z) n += nm(pa[a.at({x, y, z})]) != nm(pb[b.at({x, y, z})]);
    return n;
}
/// remaps `s` (ids into `from`) into the palette `to` (appending missing names)
BlockStore remap(const BlockStore& s, const std::vector<std::string>& from, std::vector<std::string>& to) {
    std::vector<uint8_t> map(from.size(), 0);
    for (size_t k = 1; k < from.size(); ++k) {
        auto it = std::find(to.begin(), to.end(), from[k]);
        if (it == to.end()) { to.push_back(from[k]); it = to.end() - 1; }
        map[k] = uint8_t(it - to.begin());
    }
    BlockStore out = s;
    out.remapMaterials(map);
    return out;
}
}  // namespace

TEST(FloraRuntime, RecomposeKeepsTheEditsAndStreamedChunksMatchResidentOnes) {
    const std::string root = repoRootRt();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    // the chunk holding the ground at (8180, 120) -- the edits sit on the REAL surface of each column
    const int g0v = floraStemGroundVoxelY(gen, 8180, 120);
    const int N = kChunkM * kVoxelsPerM;
    const glm::ivec3 A(255, g0v >= 0 ? g0v / N : -((-g0v + N - 1) / N), 3);
    gen.setFloraGrowthG(0.0);
    std::vector<std::string> pal{"air"};   // ONE world palette (as VoxFoundWorld's: id 0 = air)
    std::vector<std::string> p0;
    const BlockStore base0 = remap(generateChunkBase(gen, A, &dir, p0), p0, pal);
    BlockStore cur = base0;
    auto stoneId = [&] {
        auto it = std::find(pal.begin(), pal.end(), "Stone");
        if (it == pal.end()) { pal.push_back("Stone"); return uint8_t(pal.size() - 1); }
        return uint8_t(it - pal.begin());
    };
    const uint8_t stone = stoneId();
    size_t edits = 0;
    // a 5 m x 5 m patch: a 3 m stone column on its corner, the rest dug 1 m below the surface
    for (int x = 100; x < 140; ++x)
        for (int z = 100; z < 140; ++z) {
            const int wx = A.x * kChunkM + x / kVoxelsPerM, wz = A.z * kChunkM + z / kVoxelsPerM;
            const int gy = floraStemGroundVoxelY(gen, wx, wz) - A.y * N;   // first air above the ground, local
            for (int y = std::max(0, gy - 8); y < std::min(N, gy + 24); ++y) {
                const glm::ivec3 p(x, y, z);
                if (x < 108 && z < 108) { if (y >= gy && cur.at(p) != stone) { cur.set(p, stone); ++edits; } }
                else if (y < gy && cur.at(p)) { cur.set(p, 0); ++edits; }
            }
        }
    ASSERT_GT(edits, 1000u);
    // the save, while resident (the edit layer over base0)
    const auto blob = encodeEditLayer(cur, &base0, pal);
    // TICK: G += 40. Resident path: recompose over the base generated now
    gen.setFloraGrowthG(40.0);
    std::vector<std::string> p1;
    const BlockStore base1 = remap(generateChunkBase(gen, A, &dir, p1), p1, pal);
    const BlockStore resident = recomposeOverBase(cur, &base0, base1);
    // Streamed path: the chunk left and came back after the tick -- generated now, its saved layer composed
    BlockStore streamed;
    std::vector<std::string> ns;
    ASSERT_TRUE(composeChunk(blob.data(), blob.size(), &base1, pal, streamed, ns));
    // expected: the base at G = 40 with the same edits
    BlockStore want = base1;
    for (int x = 100; x < 140; ++x)
        for (int z = 100; z < 140; ++z)
            for (int y = 0; y < 256; ++y) {
                const glm::ivec3 p(x, y, z);
                if (cur.at(p) != base0.at(p)) want.set(p, cur.at(p));   // exactly the voxels the player changed
            }
    const size_t grew = differ(base0, pal, base1, pal);
    const size_t residentBad = differ(resident, pal, want, pal);
    const size_t streamedVsResident = differ(streamed, ns, resident, pal);
    const size_t lostEdits = [&] {
        size_t n = 0;
        for (int x = 100; x < 140; ++x)
            for (int z = 100; z < 140; ++z)
                for (int y = 0; y < 256; ++y) {
                    const glm::ivec3 p(x, y, z);
                    n += cur.at(p) != base0.at(p) && resident.at(p) != cur.at(p);
                }
        return n;
    }();
    std::printf("[runtime] edits %zu; the 40-year tick changed %zu voxels; resident recomposed vs expected: %zu differ "
                "(edits lost %zu); streamed-after-tick vs resident: %zu differ\n",
                edits, grew, residentBad, lostEdits, streamedVsResident);
    ASSERT_GT(grew, 1000u) << "the tick must change the chunk";
    EXPECT_EQ(lostEdits, 0u) << "a re-stamp never loses a player edit";
    EXPECT_EQ(residentBad, 0u);
    EXPECT_EQ(streamedVsResident, 0u) << "equality (e): streamed after the tick == resident through it";
    // a never-edited chunk recomposes to exactly its new base
    EXPECT_EQ(differ(recomposeOverBase(base0, nullptr, base1), pal, base1, pal), 0u);
}

// §3.4 phase 4: re-stamps are atomic PER PLANT -- the diff between the chunk at the old and the new G is attributed to
// plants (restampDiff); applying the plants' groups one by one (player edits kept) ends exactly at the recomposed
// chunk, and every attributed voxel is a voxel of its plant (solid in its new grid, or in its old one when it went).
TEST(FloraRuntime, RestampDiffAttributesEveryChangedVoxelToItsPlant) {
    const std::string root = repoRootRt();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const int N = kChunkM * kVoxelsPerM;
    const int g0v = floraStemGroundVoxelY(gen, 8180, 120);
    const glm::ivec3 A(255, g0v >= 0 ? g0v / N : -((-g0v + N - 1) / N), 3);
    auto stamp = [&](double G, FloraStampStats& st) {
        gen.setFloraGrowthG(G);
        VoxelArea a = buildTerrainArea(gen, A * kChunkM - 1, glm::ivec3(kChunkM + 2));
        st = stampFlora(a, gen, dir);
        return a;
    };
    FloraStampStats s0, s1;
    const VoxelArea a0 = stamp(0.0, s0), a1 = stamp(40.0, s1);
    ASSERT_GT(s1.placed.size(), 0u);
    const auto groups = restampDiff(a0, s0.placed, a1, s1.placed, glm::ivec3(kVoxelsPerM), glm::ivec3(N));
    // the chunk stores in one palette
    std::vector<std::string> pal{"air"};
    auto inner = [&](const VoxelArea& a) {
        return remap(BlockStore::fromGrid(subGrid(a.grid, glm::ivec3(kVoxelsPerM), glm::ivec3(N))), a.palette, pal);
    };
    const BlockStore base0 = inner(a0), base1 = inner(a1);
    std::vector<uint8_t> n2w(a1.palette.size(), 0);   // a1 palette -> pal
    for (size_t m = 1; m < a1.palette.size(); ++m)
        n2w[m] = uint8_t(std::find(pal.begin(), pal.end(), a1.palette[m]) - pal.begin());
    // the player's edits: a stone column through the plants at the chunk centre
    BlockStore cur = base0;
    const uint8_t stone = [&] { pal.push_back("Stone"); return uint8_t(pal.size() - 1); }();
    size_t edits = 0;
    for (int x = 120; x < 136; ++x)
        for (int z = 120; z < 136; ++z)
            for (int y = 0; y < N; ++y)
                if (cur.at({x, y, z}) && cur.at({x, y, z}) != stone) { cur.set({x, y, z}, stone); ++edits; }
    // apply plant by plant; attribution checked against the plants' own grids
    std::map<uint64_t, const FloraStampStats::Placed*> oldP, newP;
    for (const auto& p : s0.placed) oldP[p.key] = &p;
    for (const auto& p : s1.placed) newP[p.key] = &p;
    auto solidIn = [](const FloraStampStats::Placed* p, glm::ivec3 q) {
        if (!p) return false;
        const glm::ivec3 c = q - p->base;
        if (glm::any(glm::lessThan(c, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(c, p->plant->dim))) return false;
        return p->plant->mat[p->plant->idx(c)] != 0;
    };
    BlockStore out = cur;
    size_t cells = 0, orphan = 0, misattributed = 0, plants = 0;
    std::set<uint64_t> seen;
    bool repeated = false;
    for (const auto& g : groups) {
        repeated |= !seen.insert(g.plant).second;
        plants += g.plant != 0;
        for (const auto& [p, m] : g.cells) {
            ++cells;
            const glm::ivec3 q = p - a0.originVoxel;   // area voxel
            if (g.plant == 0) ++orphan;
            else if (!solidIn(newP.count(g.plant) ? newP[g.plant] : nullptr, q) &&
                     !solidIn(oldP.count(g.plant) ? oldP[g.plant] : nullptr, q)) ++misattributed;   // its voxel, old or new
            const glm::ivec3 l = p - A * N;
            if (cur.at(l) != base0.at(l)) continue;   // the player's voxel
            out.set(l, n2w[m]);
        }
    }
    const BlockStore want = recomposeOverBase(cur, &base0, base1);
    const size_t bad = differ(out, pal, want, pal);
    std::printf("[restamp] %zu plants stamped at G=40; diff: %zu groups (%zu plants), %zu voxels; orphan %zu, "
                "misattributed %zu; edits %zu; plant-by-plant vs recomposed: %zu differ\n",
                s1.placed.size(), groups.size(), plants, cells, orphan, misattributed, edits, bad);
    ASSERT_GT(cells, 1000u);
    EXPECT_GT(plants, 1u) << "the tick changes several plants";
    EXPECT_FALSE(repeated) << "one group per plant (atomic: a plant's voxels land together)";
    EXPECT_EQ(orphan, 0u) << "G changes plants only: every changed voxel belongs to a plant";
    EXPECT_EQ(misattributed, 0u);
    EXPECT_EQ(bad, 0u) << "plant-by-plant ends at the recomposed chunk";
}
