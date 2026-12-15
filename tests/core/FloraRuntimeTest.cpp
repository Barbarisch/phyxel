// docs/TreeSystemPlan.md phase 4: runtime growth -- the generator write path.
//   recomposeOverBase: a resident chunk recomposed over its base generated at the new G keeps every player edit and
//   takes everything else from the generator; equality (e) (§7.1): a chunk streamed in AFTER a tick (generated at the
//   new G, its saved edit layer composed) equals the same chunk resident through the tick (recomposed).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <tuple>
#include <random>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <set>
#include <string>

#include "core/MaterialRegistry.h"
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/Collides.h"
#include "core/voxfound/EditHistory.h"
#include "core/voxfound/FloraDamage.h"
#include "core/voxfound/FloraForge.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/Mesher.h"
#include "core/voxfound/RegionEdit.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"
#include "core/voxfound/LightOccupancyFromStore.h"   // phase 4 budget: the occupancy of a forest chunk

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
    // fast-test-loop (owner 2026-12-04): an 18 m box at the chunk's centre, not the whole 34 m chunk area -- the
    // property (attribution) is per voxel; the box still holds several plants and the chunk's stone-column edit
    constexpr int kBoxM = 16;
    const glm::ivec3 boxO = A * kChunkM + glm::ivec3(8, 0, 8);
    auto stamp = [&](double G, FloraStampStats& st) {
        gen.setFloraGrowthG(G);
        VoxelArea a = buildTerrainArea(gen, boxO - 1, glm::ivec3(kBoxM + 2, kChunkM + 2, kBoxM + 2));
        st = stampFlora(a, gen, dir);
        return a;
    };
    FloraStampStats s0, s1;
    const VoxelArea a0 = stamp(0.0, s0), a1 = stamp(40.0, s1);
    ASSERT_GT(s1.placed.size(), 0u);
    const glm::ivec3 innerN(kBoxM * kVoxelsPerM, N, kBoxM * kVoxelsPerM);
    const auto groups = restampDiff(a0, s0.placed, a1, s1.placed, glm::ivec3(kVoxelsPerM), innerN);
    // the box stores in one palette
    std::vector<std::string> pal{"air"};
    auto inner = [&](const VoxelArea& a) {
        return remap(BlockStore::fromGrid(subGrid(a.grid, glm::ivec3(kVoxelsPerM), innerN)), a.palette, pal);
    };
    const BlockStore base0 = inner(a0), base1 = inner(a1);
    std::vector<uint8_t> n2w(a1.palette.size(), 0);   // a1 palette -> pal
    for (size_t m = 1; m < a1.palette.size(); ++m)
        n2w[m] = uint8_t(std::find(pal.begin(), pal.end(), a1.palette[m]) - pal.begin());
    // the player's edits: a stone column through the plants at the chunk centre
    BlockStore cur = base0;
    const uint8_t stone = [&] { pal.push_back("Stone"); return uint8_t(pal.size() - 1); }();
    size_t edits = 0;
    for (int x = 56; x < 72; ++x)
        for (int z = 56; z < 72; ++z)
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
            const glm::ivec3 l = p - boxO * kVoxelsPerM;
            if (cur.at(l) != base0.at(l)) continue;   // the player's voxel
            out.set(l, n2w[m]);
        }
    }
    const BlockStore want = recomposeOverBase(cur, &base0, base1);
    const size_t bad = differ(out, pal, want, pal);
    std::printf("[restamp] %zu plants stamped at G=40; diff: %zu groups (%zu plants), %zu voxels; orphan %zu, "
                "misattributed %zu; edits %zu; plant-by-plant vs recomposed: %zu differ\n",
                s1.placed.size(), groups.size(), plants, cells, orphan, misattributed, edits, bad);
    ASSERT_GT(cells, 500u);
    EXPECT_GT(plants, 1u) << "the tick changes several plants";
    EXPECT_FALSE(repeated) << "one group per plant (atomic: a plant's voxels land together)";
    EXPECT_EQ(orphan, 0u) << "G changes plants only: every changed voxel belongs to a plant";
    EXPECT_EQ(misattributed, 0u);
    EXPECT_EQ(bad, 0u) << "plant-by-plant ends at the recomposed chunk";
}

// audit 4 (phase 4): the ENGINE write path itself -- RegionEdit::applyGenerated in slices over a real RegionEdit, with a
// player edit recorded in an EditHistory. After EVERY slice the edit layer (store != base) is exactly the player's
// voxels; a chunk never edited stays unedited with no base; a player voxel equal to the new generated value dissolves;
// an undo after the re-stamp restores today's plant (no pre-growth voxel comes back as an edit).
TEST(FloraRuntime, ApplyGeneratedKeepsTheEditLayerExactSliceBySlice) {
    constexpr int N = 256;
    const uint8_t kDirt = 1, kLeaf = 4, kStone = 6, kLog = 5;
    // the generated world at the OLD and NEW state: flat ground + a "plant" (log column + leaf ball) that grows
    auto gen = [&](glm::ivec3 w, int leafR, int logH) -> uint8_t {
        if (w.y < 100) return kDirt;
        const glm::ivec3 stem(N - 4, 100, 128);   // the stem stands near chunk 0's +x border: the crown spans both
        if (w.x == stem.x && w.z == stem.z && w.y < 100 + logH) return kLog;
        const glm::ivec3 c(stem.x, 100 + logH, stem.z);
        const glm::ivec3 d = w - c;
        return d.x * d.x + d.y * d.y + d.z * d.z <= leafR * leafR ? kLeaf : 0;
    };
    auto oldGen = [&](glm::ivec3 w) { return gen(w, 6, 10); };
    auto newGen = [&](glm::ivec3 w) { return gen(w, 11, 18); };
    CardSet cards;
    cards.set(kLeaf);
    std::vector<RegionChunk> rcs(2);
    for (int c = 0; c < 2; ++c) {
        RegionChunk& rc = rcs[size_t(c)];
        rc.chunk = {c, 0, 0};
        rc.originVoxel = {c * N, 0, 0};
        rc.grid.resize({N, N, N});
        for (int x = 0; x < N; ++x)
            for (int y = 90; y < 140; ++y)
                for (int z = 100; z < 160; ++z) rc.grid.set({x, y, z}, oldGen(rc.originVoxel + glm::ivec3(x, y, z)));
        for (int x = 0; x < N; ++x)
            for (int y = 0; y < 90; ++y)
                for (int z = 0; z < N; ++z) rc.grid.set({x, y, z}, kDirt);
        for (int x = 0; x < N; ++x)
            for (int y = 90; y < 100; ++y)
                for (int z = 0; z < N; ++z) rc.grid.set({x, y, z}, kDirt);
        rc.border.resize({N, N, N}, false);
    }
    RegionEdit edit;
    edit.begin({0, 0, 0}, {1, 0, 0}, 4, true, 1u << 23);
    edit.setMaterialSets(cards, cards);
    for (int c = 0; c < 2; ++c) {
        const Edges e(rcs[size_t(c)].border);
        std::vector<PackedFace> faces;   // the level-0 faces, as the mesher test's packedRuns
        for (const Quad& q : meshRuns(rcs[size_t(c)].grid, e, &cards)) faces.push_back(packFace(q));
        edit.addChunk(rcs[size_t(c)], faces);
    }
    rcs.clear();
    // the PLAYER (chunk 0 only): a stone box through the old crown + a dug hole in leaves the new crown also leaves air
    EditHistory hist;
    const auto read = [&](glm::ivec3 p) { return edit.voxelAt(p); };
    // over the stem: the old crown's leaves where the new trunk rises (leaf -> log) and air the new crown fills
    const glm::ivec3 sLo(N - 7, 106, 124), sHi(N - 1, 117, 132);
    size_t boxChanges = 0;   // the box must hold voxels the re-stamp changes, or the undo check proves nothing
    EditHistory::forEach(sLo, sHi, [&](glm::ivec3 w) { boxChanges += oldGen(w) != newGen(w); });
    ASSERT_GT(boxChanges, 20u);
    ASSERT_TRUE(hist.begin("stone", sLo, sHi, read));
    edit.apply(sLo, sHi, [](glm::ivec3) { return true; }, kStone);
    hist.commit(read);
    // a leaf voxel of the old crown that is OUTSIDE the new crown -> the player digs it; the new generated value is air
    glm::ivec3 dug(-1);
    for (int y = 100; y < 140 && dug.x < 0; ++y)
        for (int x = N - 12; x < N && dug.x < 0; ++x)
            for (int z = 120; z < 136 && dug.x < 0; ++z)
                if (oldGen({x, y, z}) == kLeaf && newGen({x, y, z}) == 0) dug = {x, y, z};
    ASSERT_GE(dug.x, 0) << "the test world has a leaf the new crown drops";
    edit.apply(dug, dug, [](glm::ivec3) { return true; }, 0);
    auto isPlayer = [&](glm::ivec3 w) {   // what the player wrote, as it stands
        if (glm::all(glm::greaterThanEqual(w, sLo)) && glm::all(glm::lessThanEqual(w, sHi))) return true;
        return w == dug;
    };
    // the re-stamp's cells: every voxel whose generated value changes (old -> new), applied in 300-cell slices
    std::vector<std::pair<glm::ivec3, uint8_t>> cells;
    for (int x = 0; x < 2 * N; ++x)
        for (int y = 95; y < 140; ++y)
            for (int z = 100; z < 160; ++z)
                if (oldGen({x, y, z}) != newGen({x, y, z})) cells.push_back({{x, y, z}, newGen({x, y, z})});
    ASSERT_GT(cells.size(), 2000u);
    size_t layerBad = 0, slices = 0, kept = 0;
    for (size_t s = 0; s < cells.size(); s += 300) {
        const std::vector<std::pair<glm::ivec3, uint8_t>> slice(cells.begin() + s, cells.begin() + std::min(cells.size(), s + 300));
        size_t k = 0;
        std::vector<RegionEdit::GenWrite> written;
        edit.applyGenerated(slice, &k, nullptr, &written);
        for (const auto& w : written) hist.regenerated(w.p, w.from, w.to);
        kept += k;
        ++slices;
        // the edit layer of chunk 0 after this slice: store != base exactly at the player's surviving voxels
        const auto& c0 = edit.chunk(size_t(edit.indexOf({0, 0, 0})));
        ASSERT_TRUE(c0.base);
        for (int x = N - 16; x < N; ++x)
            for (int y = 100; y < 122; ++y)
                for (int z = 116; z < 136; ++z) {
                    const glm::ivec3 w(x, y, z);
                    const bool layer = c0.store.at(w) != c0.base->at(w);
                    const bool want = isPlayer(w) && !(w == dug && s + 300 >= cells.size() && newGen(w) == 0);
                    if (w == dug) continue;   // checked after the last slice (it dissolves when its slice lands)
                    layerBad += layer != want;
                }
    }
    edit.endGenerated();
    const auto& c0 = edit.chunk(size_t(edit.indexOf({0, 0, 0})));
    const auto& c1 = edit.chunk(size_t(edit.indexOf({1, 0, 0})));
    size_t wrong = 0;   // final: store = player's value at the stone box, else the NEW generated world
    for (int c = 0; c < 2; ++c)
        for (int x = 0; x < N; ++x)
            for (int y = 95; y < 140; ++y)
                for (int z = 100; z < 160; ++z) {
                    const glm::ivec3 w(c * N + x, y, z);
                    const uint8_t want = (glm::all(glm::greaterThanEqual(w, sLo)) && glm::all(glm::lessThanEqual(w, sHi))) ? kStone : newGen(w);
                    wrong += edit.voxelAt(w) != want;
                }
    const bool dissolved = c0.store.at(dug) == c0.base->at(dug);
    // undo the stone box: today's plant comes back, not the old crown -- and no voxel of the box stays an edit
    const auto undoCells = hist.undo(read);
    edit.applyCells(undoCells);
    size_t afterUndoBad = 0, afterUndoLayer = 0;
    EditHistory::forEach(sLo, sHi, [&](glm::ivec3 w) {
        afterUndoBad += edit.voxelAt(w) != newGen(w);
        afterUndoLayer += c0.store.at(w) != c0.base->at(w);
    });
    std::printf("[apply generated] %zu cells in %zu slices; edit-layer mismatches over all slices %zu; kept %zu; final "
                "wrong %zu; dug voxel dissolved: %s; chunk 1 edited %d base %d; after undo: %zu voxels not today's plant, "
                "%zu still edits\n",
                cells.size(), slices, layerBad, kept, wrong, dissolved ? "yes" : "NO", int(c1.edited), int(bool(c1.base)),
                afterUndoBad, afterUndoLayer);
    EXPECT_EQ(layerBad, 0u) << "the edit layer is exactly the player's voxels after every slice";
    EXPECT_EQ(wrong, 0u);
    EXPECT_TRUE(dissolved) << "a player voxel equal to the new generated value stops being an edit";
    EXPECT_FALSE(c1.edited) << "a chunk the player never edited is not marked edited by the generator";
    EXPECT_FALSE(bool(c1.base));
    EXPECT_EQ(afterUndoBad, 0u) << "undo after a re-stamp restores today's plant";
    EXPECT_EQ(afterUndoLayer, 0u) << "... and leaves no pre-growth voxel as an edit";
}

// §7.5 stress: save / load x100 with growth in between. A box with plants and a player edit added every cycle; each
// cycle saves the edit layer, advances G, and LOADS it over the box generated at the new G (a chunk streamed back in),
// which must equal the resident box recomposed through the tick (equality (e)) and keep every player voxel -- at EVERY
// cycle, not only at the end. fast-test-loop: an 8 x 24 x 8 m box (the property is per voxel).
TEST(FloraRuntime, StressSaveLoadAHundredTimesWithGrowthBetween) {
    const std::string root = repoRootRt();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const int g0v = floraStemGroundVoxelY(gen, 8180, 120);
    const glm::ivec3 boxO(8176, g0v / kVoxelsPerM - 8, 116), boxM(8, 24, 8);
    const glm::ivec3 dims = boxM * kVoxelsPerM;
    std::vector<std::string> pal{"air"};
    auto inner = [&](double G) {
        gen.setFloraGrowthG(G);
        VoxelArea a = buildTerrainArea(gen, boxO - 1, boxM + 2);
        stampFlora(a, gen, dir);
        return remap(BlockStore::fromGrid(subGrid(a.grid, glm::ivec3(kVoxelsPerM), dims)), a.palette, pal);
    };
    double G = 10.0;
    BlockStore base = inner(G), cur = base;
    const uint8_t stone = [&] { pal.push_back("Stone"); return uint8_t(pal.size() - 1); }();
    std::map<std::tuple<int, int, int>, uint8_t> player;   // every player voxel, as the player left it
    std::mt19937 rng(100u);
    size_t badLoad = 0, lostEdits = 0, plantChanges = 0, maxBytes = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int cycle = 0; cycle < 100; ++cycle) {
        // the player: a 3^3 voxel box of stone or air somewhere in the box
        const glm::ivec3 p(int(rng() % (dims.x - 3)), int(rng() % (dims.y - 3)), int(rng() % (dims.z - 3)));
        const uint8_t m = (rng() & 1) ? stone : 0;
        for (int x = 0; x < 3; ++x)
            for (int y = 0; y < 3; ++y)
                for (int z = 0; z < 3; ++z) {
                    const glm::ivec3 q = p + glm::ivec3(x, y, z);
                    cur.set(q, m);
                    if (m != base.at(q)) player[{q.x, q.y, q.z}] = m;   // equal to the generator: not an edit
                    else player.erase({q.x, q.y, q.z});
                }
        const auto blob = encodeEditLayer(cur, &base, pal);   // SAVE
        maxBytes = std::max(maxBytes, blob.size());
        G += 0.5 + double(rng() % 100) / 50.0;                 // growth between saves: 0.5 .. 2.5 y
        const BlockStore nb = inner(G);
        plantChanges += differ(base, pal, nb, pal) > 0;
        BlockStore loaded;                                     // LOAD (streamed back in at the new G)
        std::vector<std::string> ln;
        ASSERT_TRUE(composeChunk(blob.data(), blob.size(), &nb, pal, loaded, ln)) << "cycle " << cycle;
        const BlockStore resident = recomposeOverBase(cur, &base, nb);
        badLoad += differ(loaded, ln, resident, pal) != 0;
        for (const auto& [k, v] : player) {
            const glm::ivec3 q(std::get<0>(k), std::get<1>(k), std::get<2>(k));
            const std::string want = v ? pal[v] : std::string("air");
            const std::string got = loaded.at(q) < ln.size() && !ln[loaded.at(q)].empty() ? ln[loaded.at(q)] : std::string("air");
            lostEdits += got != want;
        }
        cur = resident;
        base = nb;
        // §3.1 / audit 4 #6: a player voxel the generator now produces itself is no longer an edit (it dissolves)
        for (auto it = player.begin(); it != player.end();)
            it = base.at({std::get<0>(it->first), std::get<1>(it->first), std::get<2>(it->first)}) == it->second
                     ? player.erase(it) : std::next(it);
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[stress save/load] 100 cycles in %.1f s, G 10 -> %.1f: plants changed in %zu cycles; load != resident in "
                "%zu cycles; player voxels lost %zu (of %zu); largest edit layer %zu bytes\n",
                s, G, plantChanges, badLoad, lostEdits, player.size(), maxBytes);
    EXPECT_GE(plantChanges, 20u) << "growth really changes the box between the saves (measured 25 / 100: slow old plants)";
    EXPECT_EQ(badLoad, 0u) << "every reload equals the resident chunk";
    EXPECT_EQ(lostEdits, 0u) << "no player voxel is ever lost";
}

// 4.7 CHUNK-SWAP: a chunk rebuilt WHOLE off the main thread (RegionEdit::rebuildChunkWhole: the new generated voxels with
// a margin that carries the neighbours' player voxels, the chunk's own player voxels kept, the CPU reference mesher)
// equals the chunk the incremental path produces -- voxels, faces, sprigs, connectivity -- for both chunks of a border
// pair. NEGATIVE CONTROL: built WITHOUT the neighbour's player voxels in its margin, chunk 1 differs (the test sees a
// border-plane error).
TEST(FloraRuntime, WholeChunkRebuildEqualsTheIncrementalPath) {
    constexpr int N = 256;
    const uint8_t kDirt = 1, kLeaf = 4, kStone = 6, kLog = 5;
    auto gen = [&](glm::ivec3 w, int leafR, int logH) -> uint8_t {
        if (w.y < 100) return kDirt;
        const glm::ivec3 stem(N - 4, 100, 128);
        if (w.x == stem.x && w.z == stem.z && w.y < 100 + logH) return kLog;
        const glm::ivec3 d = w - glm::ivec3(stem.x, 100 + logH, stem.z);
        return d.x * d.x + d.y * d.y + d.z * d.z <= leafR * leafR ? kLeaf : 0;
    };
    auto oldGen = [&](glm::ivec3 w) { return gen(w, 6, 10); };
    auto newGen = [&](glm::ivec3 w) { return gen(w, 11, 18); };
    CardSet cards;
    cards.set(kLeaf);
    auto region = [&](RegionEdit& edit) {
        std::vector<RegionChunk> rcs(2);
        for (int c = 0; c < 2; ++c) {
            RegionChunk& rc = rcs[size_t(c)];
            rc.chunk = {c, 0, 0};
            rc.originVoxel = {c * N, 0, 0};
            rc.grid.resize({N, N, N});
            for (int x = 0; x < N; ++x)
                for (int y = 0; y < 140; ++y)
                    for (int z = 0; z < N; ++z) rc.grid.set({x, y, z}, oldGen(rc.originVoxel + glm::ivec3(x, y, z)));
            rc.border.resize({N, N, N}, false);
        }
        for (int y = 0; y < N; ++y)   // the border planes between the two chunks (the generated world)
            for (int z = 0; z < N; ++z) {
                rcs[0].border.set(0, 1, y, z, rcs[1].grid.mat[rcs[1].grid.idx({0, y, z})] != 0);
                rcs[1].border.set(0, -1, y, z, rcs[0].grid.mat[rcs[0].grid.idx({N - 1, y, z})] != 0);
            }
        edit.begin({0, 0, 0}, {1, 0, 0}, 4, true, 1u << 23);
        edit.setMaterialSets(cards, cards);
        for (int c = 0; c < 2; ++c) {
            const Edges e(rcs[size_t(c)].border);
            std::vector<PackedFace> faces;
            for (const Quad& q : meshRuns(rcs[size_t(c)].grid, e, &cards)) faces.push_back(packFace(q));
            SprigParams sp = edit.sprigParamsFor(rcs[size_t(c)].originVoxel);
            const auto spr = foliageSprigs(rcs[size_t(c)].grid, e, sp);
            faces.insert(faces.end(), spr.begin(), spr.end());
            edit.addChunk(rcs[size_t(c)], faces);
        }
        // the player: a stone box in chunk 0 touching the border with chunk 1 (x 249..255)
        edit.apply({N - 7, 106, 124}, {N - 1, 117, 132}, [](glm::ivec3) { return true; }, kStone);
    };
    RegionEdit inc, whole;
    region(inc);
    region(whole);
    // A: the incremental path -- every changed generated voxel through applyGenerated
    std::vector<std::pair<glm::ivec3, uint8_t>> cells;
    for (int x = 0; x < 2 * N; ++x)
        for (int y = 95; y < 140; ++y)
            for (int z = 100; z < 160; ++z)
                if (oldGen({x, y, z}) != newGen({x, y, z})) cells.push_back({{x, y, z}, newGen({x, y, z})});
    inc.applyGenerated(cells);
    inc.endGenerated();
    // B: both chunks rebuilt whole from a snapshot, then swapped
    const int M = 8;
    auto area = [&](int c, bool withNeighbourEdits) {
        VoxelGrid a;
        a.resize(glm::ivec3(N + 2 * M));
        const glm::ivec3 o = glm::ivec3(c * N, 0, 0) - M;
        for (int x = 0; x < N + 2 * M; ++x)
            for (int y = 0; y < N + 2 * M; ++y)
                for (int z = 0; z < N + 2 * M; ++z) {
                    const glm::ivec3 w = o + glm::ivec3(x, y, z);
                    // outside the 2-chunk region: AIR, as the region's own border planes say (rc.border all clear but
                    // the shared planes) -- in the engine the region's outer margin is the generated world on both paths
                    const bool inRegion = w.x >= 0 && w.x < 2 * N && w.y >= 0 && w.y < N && w.z >= 0 && w.z < N;
                    a.set({x, y, z}, inRegion ? newGen(w) : uint8_t(0));
                    if (!withNeighbourEdits) continue;
                    const int nc = w.x >= 0 && w.x < 2 * N ? w.x / N : -1;
                    if (nc < 0 || nc == c || w.y < 0 || w.y >= N || w.z < 0 || w.z >= N) continue;
                    const auto& ch = whole.chunk(size_t(whole.indexOf({nc, 0, 0})));
                    const glm::ivec3 l = w - ch.originVoxel;
                    if (ch.base && ch.store.at(l) != ch.base->at(l)) a.set({x, y, z}, ch.store.at(l));
                }
        return a;
    };
    std::vector<RegionEdit::Chunk> built(2);
    std::vector<std::shared_ptr<const BlockStore>> bases(2);
    std::vector<std::vector<RegionEdit::GenWrite>> changes(2);
    for (int c = 0; c < 2; ++c) {
        const auto& ch = whole.chunk(size_t(whole.indexOf({c, 0, 0})));
        auto s = whole.wholeChunkSettings(ch.originVoxel);
        const VoxelGrid ar = area(c, true);
        built[size_t(c)] = RegionEdit::rebuildChunkWhole(ar, M, ch.store, ch.base.get(), ch.chunk, ch.originVoxel,
                                                         s, &bases[size_t(c)], &changes[size_t(c)]);
        // the re-stamp's cheap first pass lists exactly the same changes (it decides which chunks are meshed)
        std::vector<RegionEdit::GenWrite> d;
        RegionEdit::diffChunkWhole(ar, M, ch.store, ch.base.get(), ch.originVoxel, d);
        auto key = [](const RegionEdit::GenWrite& w) { return std::make_tuple(w.p.x, w.p.y, w.p.z, int(w.from), int(w.to)); };
        std::vector<std::tuple<int, int, int, int, int>> a, b;
        for (const auto& w : d) a.push_back(key(w));
        for (const auto& w : changes[size_t(c)]) b.push_back(key(w));
        std::sort(a.begin(), a.end());
        std::sort(b.begin(), b.end());
        EXPECT_EQ(a, b) << "diffChunkWhole == rebuildChunkWhole's changes, chunk " << c;
    }
    // negative control: chunk 1 without chunk 0's player voxels in its margin
    RegionEdit::Chunk control;
    {
        const auto& ch = whole.chunk(size_t(whole.indexOf({1, 0, 0})));
        control = RegionEdit::rebuildChunkWhole(area(1, false), M, ch.store, ch.base.get(), ch.chunk, ch.originVoxel,
                                                whole.wholeChunkSettings(ch.originVoxel), nullptr, nullptr);
    }
    for (int c = 0; c < 2; ++c) whole.swapChunk(size_t(whole.indexOf({c, 0, 0})), std::move(built[size_t(c)]), bases[size_t(c)]);
    auto keys = [](const std::vector<PackedFace>& v) {
        std::vector<uint64_t> k;
        for (const auto& f : v) k.push_back(f.key());
        std::sort(k.begin(), k.end());
        return k;
    };
    size_t voxBad = 0, faceBad = 0, sprigBad = 0, connBad = 0, baseBad = 0;
    for (int c = 0; c < 2; ++c) {
        const auto& a = inc.chunk(size_t(inc.indexOf({c, 0, 0})));
        const auto& b = whole.chunk(size_t(whole.indexOf({c, 0, 0})));
        for (int x = 0; x < N; ++x)
            for (int y = 90; y < 145; ++y)
                for (int z = 90; z < 170; ++z) voxBad += a.store.at({x, y, z}) != b.store.at({x, y, z});
        faceBad += keys(a.faces) != keys(b.faces);
        sprigBad += keys(a.sprigs) != keys(b.sprigs);
        connBad += a.connect != b.connect;
        if (a.base || b.base)
            for (int x = 0; x < N; ++x)
                for (int y = 90; y < 145; ++y)
                    for (int z = 90; z < 170; ++z) baseBad += !a.base || !b.base || a.base->at({x, y, z}) != b.base->at({x, y, z});
    }
    const auto& inc1 = inc.chunk(size_t(inc.indexOf({1, 0, 0})));
    bool bordersDiffer = false;
    for (int k = 0; k < 6; ++k) bordersDiffer |= control.border.bits[k] != inc1.border.bits[k];
    const bool controlDiffers = keys(control.faces) != keys(inc1.faces) || bordersDiffer;
    std::printf("[whole chunk] %zu changed cells; incremental vs whole: voxels %zu, chunks with face sets differing %zu, "
                "sprig sets %zu, connectivity %zu, base voxels %zu; changes listed %zu + %zu; control (no neighbour edits "
                "in the margin) differs: %s\n",
                cells.size(), voxBad, faceBad, sprigBad, connBad, baseBad, changes[0].size(), changes[1].size(),
                controlDiffers ? "yes" : "NO");
    EXPECT_EQ(voxBad, 0u);
    EXPECT_EQ(faceBad, 0u) << "the whole rebuild's faces equal the incremental path's";
    EXPECT_EQ(sprigBad, 0u);
    EXPECT_EQ(connBad, 0u);
    EXPECT_EQ(baseBad, 0u) << "the edit-layer base moves the same way";
    EXPECT_TRUE(controlDiffers) << "negative control: the test sees a missing neighbour edit in the border";
    EXPECT_FALSE(whole.chunk(size_t(whole.indexOf({1, 0, 0}))).edited) << "the generator never marks a chunk edited";
}

// audit 6 B1 / S3: a chunk's revision is renewed when an edit NEXT DOOR rebuilds its border, and a chunk made again
// (a stream shift re-inserts it) never repeats an earlier revision -- the re-stamp's staleness test relies on both.
TEST(FloraRuntime, ChunkRevisionsSeeEditsNextDoorAndNeverRepeat) {
    constexpr int N = 256;
    CardSet cards;
    std::vector<RegionChunk> rcs(2);
    for (int c = 0; c < 2; ++c) {
        rcs[size_t(c)].chunk = {c, 0, 0};
        rcs[size_t(c)].originVoxel = {c * N, 0, 0};
        rcs[size_t(c)].grid.resize({N, N, N});
        for (int x = 0; x < N; ++x)
            for (int y = 0; y < 64; ++y)
                for (int z = 0; z < N; ++z) rcs[size_t(c)].grid.set({x, y, z}, 1);
        rcs[size_t(c)].border.resize({N, N, N}, false);
    }
    for (int y = 0; y < N; ++y)
        for (int z = 0; z < N; ++z) {
            rcs[0].border.set(0, 1, y, z, y < 64);
            rcs[1].border.set(0, -1, y, z, y < 64);
        }
    RegionEdit edit;
    edit.begin({0, 0, 0}, {1, 0, 0}, 4, true, 1u << 23);
    edit.setMaterialSets(cards, cards);
    for (int c = 0; c < 2; ++c) {
        std::vector<PackedFace> faces;
        for (const Quad& q : meshRuns(rcs[size_t(c)].grid, Edges(rcs[size_t(c)].border), &cards)) faces.push_back(packFace(q));
        edit.addChunk(rcs[size_t(c)], faces);
    }
    const uint64_t y0 = edit.chunk(size_t(edit.indexOf({1, 0, 0}))).revision;
    // the player digs the LAST voxel column of chunk 0 at the border (chunk 1's border plane changes)
    edit.apply({N - 1, 60, 100}, {N - 1, 63, 100}, [](glm::ivec3) { return true; }, 0);
    const uint64_t y1 = edit.chunk(size_t(edit.indexOf({1, 0, 0}))).revision;
    // a chunk made again (as a stream shift re-inserts it) never repeats a revision
    std::set<uint64_t> seen;
    for (int c = 0; c < 2; ++c) seen.insert(edit.chunk(size_t(edit.indexOf({c, 0, 0}))).revision);
    auto again = edit.makeChunk(rcs[1], {});
    edit.insertChunk(std::move(again));
    const uint64_t fresh = edit.chunk(edit.chunkCount() - 1).revision;
    std::printf("[revision] chunk 1 before %llu, after an edit next door %llu; a re-inserted chunk %llu (seen before: %d)\n",
                (unsigned long long)y0, (unsigned long long)y1, (unsigned long long)fresh, int(seen.count(fresh)));
    EXPECT_NE(y0, y1) << "an edit next door renews the neighbour's revision (its border plane changed)";
    EXPECT_EQ(seen.count(fresh), 0u) << "revisions never repeat";
}

// 4.12 measurement (no assertion beyond sanity): where one FOREST chunk's re-stamp worker time goes -- terrain area,
// flora stamp, the pass-1 diff, and pass 2's whole rebuild split into faces (meshRuns), sprigs (foliageSprigs) and the
// chunk assembly (groups / blocking / connectivity). The live forest re-stamp measured 40-90 s for 32 chunks.
TEST(FloraRuntime, ReStampWorkerCostBreakdownPerForestChunk) {
    const std::string root = repoRootRt();
    ASSERT_FALSE(root.empty());
    ASSERT_TRUE(Core::MaterialRegistry::instance().loadFromJson(root + "/resources/materials.json"));   // isFloraLeaf
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const int N = kChunkM * kVoxelsPerM;
    const int g0v = floraStemGroundVoxelY(gen, 8180, 120);
    const glm::ivec3 A(255, g0v >= 0 ? g0v / N : -((-g0v + N - 1) / N), 3);
    auto ms = [](auto t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
    gen.setFloraGrowthG(0.0);
    auto t = std::chrono::steady_clock::now();
    VoxelArea a0 = buildTerrainArea(gen, A * kChunkM - 1, glm::ivec3(kChunkM + 2));
    const double terrainMs = ms(t);
    t = std::chrono::steady_clock::now();
    const auto st0 = stampFlora(a0, gen, dir);
    const double stampMs0 = ms(t);
    gen.setFloraGrowthG(25.0);
    VoxelArea a1 = buildTerrainArea(gen, A * kChunkM - 1, glm::ivec3(kChunkM + 2));
    t = std::chrono::steady_clock::now();
    const auto st1 = stampFlora(a1, gen, dir);
    const double stampMs1 = ms(t);
    // 4.13: a SMALL growth tick (+0.1 y) -- the case drawn ages target (most plants hit the model cache)
    gen.setFloraGrowthG(25.1);
    VoxelArea aTick = buildTerrainArea(gen, A * kChunkM - 1, glm::ivec3(kChunkM + 2));
    t = std::chrono::steady_clock::now();
    const auto stTick = stampFlora(aTick, gen, dir);
    const double stampTickMs = ms(t);
    {   // what the stamp spends: the PLAN of the area + margin (its water adapter) vs the rest
        const int mg = gen.floraMarginMeters();
        const glm::ivec3 oM = aTick.originVoxel / kVoxelsPerM, szM = aTick.grid.dim / kVoxelsPerM;
        t = std::chrono::steady_clock::now();
        const auto plan = gen.planFlora(oM.x - mg, oM.z - mg, oM.x + szM.x - 1 + mg, oM.z + szM.z - 1 + mg, 0);
        const double planMs = ms(t);
        std::fprintf(stderr, "[worker cost] +0.1 y tick: planFlora over the area + %d m margin %.0f ms (%zu plants); "
                     "stamped %zu\n", mg, planMs, plan.size(), stTick.stamped);
        // the plant cache: does a re-stamp at the same drawn ages hit it, or do the plants not fit (512 MB cap)?
        auto& cache = FloraCache::global();
        const size_t g0 = cache.generations();
        VoxelArea again = buildTerrainArea(gen, A * kChunkM - 1, glm::ivec3(kChunkM + 2));
        t = std::chrono::steady_clock::now();
        stampFlora(again, gen, dir);
        const double againMs = ms(t);
        std::fprintf(stderr, "[worker cost] the SAME state stamped again: %.0f ms, %zu plant generations (cache: %zu "
                     "entries, %.0f MB)\n", againMs, cache.generations() - g0, cache.entries(), double(cache.bytes()) / 1048576.0);
        // 4.13: red before the compressed cache -- 127 of 127 plants regenerated (dense plants did not fit 512 MB)
        EXPECT_EQ(cache.generations() - g0, 0u) << "a re-stamp of the same state never regenerates a plant";
    }
    std::printf("[worker cost] +0.1 y tick: flora stamp %.0f ms (vs %.0f ms for the 25-year jump)\n", stampTickMs, stampMs1);
    gen.setFloraGrowthG(25.0);
    // one palette for both (as the region's name -> id map)
    std::vector<std::string> pal{"air"};
    auto toIds = [&](VoxelArea& a) {
        std::vector<uint8_t> map(a.palette.size(), 0);
        for (size_t m = 1; m < a.palette.size(); ++m) {
            auto it = std::find(pal.begin(), pal.end(), a.palette[m]);
            if (it == pal.end()) { pal.push_back(a.palette[m]); it = pal.end() - 1; }
            map[m] = uint8_t(it - pal.begin());
        }
        for (uint8_t& v : a.grid.mat) v = map[v];
    };
    toIds(a0);
    toIds(a1);
    std::fprintf(stderr, "[checkpoint] A stamps done\n"); std::fflush(stderr);
    const BlockStore cur = BlockStore::fromGrid(subGrid(a0.grid, glm::ivec3(kVoxelsPerM), glm::ivec3(N)));
    std::fprintf(stderr, "[checkpoint] B cur built\n"); std::fflush(stderr);
    std::vector<RegionEdit::GenWrite> changes;
    t = std::chrono::steady_clock::now();
    RegionEdit::diffChunkWhole(a1.grid, kVoxelsPerM, cur, nullptr, A * N, changes);
    const double diffMs = ms(t);
    std::fprintf(stderr, "[checkpoint] C diff\n"); std::fflush(stderr);
    t = std::chrono::steady_clock::now();
    const BlockStore compressed = BlockStore::fromGrid(a1.grid);
    const double compressMs = ms(t);
    std::fprintf(stderr, "[checkpoint] D compress\n"); std::fflush(stderr);
    // pass 2, split
    CardSet cards;
    for (size_t m = 1; m < pal.size(); ++m)
        if (isFloraLeaf(pal[m])) cards.set(uint8_t(m));
    t = std::chrono::steady_clock::now();
    VoxelGrid g;
    compressed.toGrid(g);
    VoxelGrid inner = subGrid(g, glm::ivec3(kVoxelsPerM), glm::ivec3(N));
    const Neighbours border = neighboursOf(g, glm::ivec3(kVoxelsPerM), glm::ivec3(N), Outside::Air);
    const double expandMs = ms(t);
    std::fprintf(stderr, "[checkpoint] E expand+border\n"); std::fflush(stderr);
    t = std::chrono::steady_clock::now();
    std::vector<PackedFace> faces;
    for (const Quad& q : meshRuns(inner, Edges(border), &cards)) faces.push_back(packFace(q));
    const double facesMs = ms(t);
    std::fprintf(stderr, "[checkpoint] F faces\n"); std::fflush(stderr);
    SprigParams sp;
    sp.cards = cards;
    sp.worldOriginVoxel = A * N;
    sp.threshold24 = 1u << 23;
    t = std::chrono::steady_clock::now();
    const auto spr = foliageSprigs(inner, Edges(border), sp);
    const double sprigMs = ms(t);
    std::fprintf(stderr, "[checkpoint] G sprigs\n"); std::fflush(stderr);
    RegionEdit::WholeChunkSettings s;
    s.cards = cards;
    s.seeThrough = cards;
    s.sprig = sp;
    t = std::chrono::steady_clock::now();
    const auto whole = RegionEdit::rebuildChunkWhole(g, kVoxelsPerM, cur, nullptr, A, A * N, s, nullptr, nullptr);
    const double wholeMs = ms(t);
    std::fprintf(stderr, "[checkpoint] H whole\n"); std::fflush(stderr);
    std::printf("[worker cost] forest chunk (%zu plants at G 25, %zu changed voxels): terrain area %.0f ms; flora stamp %.0f "
                "ms (G 0) / %.0f ms (G 25); diff %.0f ms; compress %.0f ms; pass 2: expand+border %.0f ms, faces %.0f ms "
                "(%zu), sprigs %.0f ms (%zu), whole rebuild total %.0f ms\n",
                st1.placed.size(), changes.size(), terrainMs, stampMs0, stampMs1, diffMs, compressMs, expandMs, facesMs,
                faces.size(), sprigMs, spr.size(), wholeMs);
    EXPECT_GT(whole.faces.size(), 0u);
    EXPECT_GT(st0.placed.size(), 0u);
}

// 4.13 (decision 2026-12-07): a plant is DRAWN at floraDrawnAge -- the latest age at which its envelope crossed a whole
// voxel. (1) never ahead of the true age, never decreasing; (2) the drawn envelope is never a voxel or more behind the
// true one; (3) a 0.1-year tick redraws only a minority of a forest's plants (the rest hit the model cache) -- the
// re-stamp latency's dominant cost (4.12: every plant regenerated per tick).
TEST(FloraRuntime, PlantsAreRedrawnOnlyWhenTheirEnvelopeCrossesAVoxel) {
    const std::string root = repoRootRt();
    ASSERT_FALSE(root.empty());
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(root + "/resources/tree_growth.json"));
    size_t ahead = 0, backwards = 0, lagging = 0, samples = 0;
    for (const char* id : {"oak", "birch", "redwood", "hazel", "male_fern", "saguaro"}) {
        const FloraSpecies* s = t.find(id);
        if (!s) continue;
        double prev = -1;
        for (double a = 0.0; a < std::min(400.0, s->maxLifespanYr); a += 0.37) {
            const double d = floraDrawnAge(*s, a);
            ++samples;
            ahead += d > a + 1e-9;
            backwards += d < prev - 1e-9;
            prev = d;
            for (auto f : {&heightAt, &crownRadiusAt, &trunkRadiusAt, &crownBaseAt})
                lagging += std::floor(f(*s, a) * 8.0) - std::floor(f(*s, d) * 8.0) >= 1.0;
        }
    }
    // a forest: the plants of the unit tests' area, ticked by 0.1 y at G 25
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    size_t plants = 0, redrawn = 0;
    for (const auto& p : gen.planFlora(8160, 96, 8224, 160, 0)) {
        if (!p.forge) continue;
        const FloraSpecies* s = gen.floraSpecies()->find(p.species);
        if (!s) continue;
        PlantLife l0, l1;
        gen.setFloraGrowthG(25.0);
        if (!gen.floraLifeOf(p, l0) || l0.state != LifeState::Alive) continue;
        gen.setFloraGrowthG(25.1);
        if (!gen.floraLifeOf(p, l1) || l1.state != LifeState::Alive) continue;
        ++plants;
        redrawn += floraDrawnAge(*s, l0.age) != floraDrawnAge(*s, l1.age);
    }
    std::printf("[drawn age] %zu samples: ahead %zu, backwards %zu, a voxel behind %zu; forest +0.1 y: %zu of %zu live "
                "plants redrawn\n", samples, ahead, backwards, lagging, redrawn, plants);
    EXPECT_EQ(ahead, 0u);
    EXPECT_EQ(backwards, 0u);
    EXPECT_EQ(lagging, 0u) << "never a voxel behind the true envelope";
    ASSERT_GT(plants, 30u);   // the area holds 45 live plants (red run)
    EXPECT_LT(redrawn * 4, plants) << "a 0.1-year tick redraws under a quarter of the plants";
}

// §7.4 Rig B (seam), unit form on the REAL generator and the re-stamp's swap path: an oak whose crown straddles the
// border of chunks A | B; the player puts stone beside its trunk in A; then the oak is notched and a branch severed and
// G moves 40 y. Both chunks rebuilt whole (rebuildChunkWhole: the new generation, the neighbour's player voxels in the
// margin) and swapped must equal a FRESH region of the new state with the same edit -- voxels, faces, sprigs,
// connectivity on BOTH sides of the border (no seam) -- and after UNDO they must equal the pure new state.
TEST(FloraRuntime, RigBSeamEditSeverNotchAdvanceUndo) {
    const std::string root = repoRootRt();
    ASSERT_FALSE(root.empty());
    ASSERT_TRUE(Core::MaterialRegistry::instance().loadFromJson(root + "/resources/materials.json"));
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const int N = kChunkM * kVoxelsPerM;
    const FloraSpecies* oak = gen.floraSpecies()->find("oak");
    ASSERT_NE(oak, nullptr);
    // the oak: stem in chunk 255's last column, at the A | B border (x 8192 = chunk 256)
    const int sx = 8191, sz = 120;
    const int gv = floraStemGroundVoxelY(gen, sx, sz);
    const int cy = gv >= 0 ? gv / N : -((-gv + N - 1) / N);
    const glm::ivec3 cA(255, cy, 3), cB(256, cy, 3);
    FloraRecord rec;
    rec.key = FloraRecordKey::placedAt(sx, sz);
    rec.worldX = sx; rec.worldZ = sz; rec.species = "oak"; rec.seed = 31; rec.age0 = 60; rec.placed = true;
    auto recs0 = std::make_shared<FloraRecordIndex>();
    recs0->upsert(rec);
    // the state AFTER: notched (0.3, stunts) + a severed branch, G + 40
    FloraRecord dmg = rec;
    {
        auto sk = plantSkeleton(*oak, floraHash(rec.seed, 0));
        ASSERT_TRUE(sk);
        int node = -1;
        for (size_t i = 1; i < sk->nodes.size() && node < 0; ++i)
            if (!sk->nodes[i].trunk && !sk->nodes[i].root && sk->aliveAt(i, 60.0) && sk->nodes[i].children.size() > 1) node = int(i);
        FloraDamage sev{"sever", "test"};
        sev.node = node;
        dmg = applyFloraDamage(*oak, dmg, sev, 0.0, 60.0).record;
        FloraDamage n{"notch", "test"};
        n.notchFraction = 0.3; n.height = 1.0; n.dir = 0.5;
        dmg = applyFloraDamage(*oak, dmg, n, 0.0, 60.0).record;
    }
    auto recs1 = std::make_shared<FloraRecordIndex>();
    recs1->upsert(dmg);
    std::vector<std::string> pal{"air"};
    auto areaAt = [&](glm::ivec3 c, double G, std::shared_ptr<FloraRecordIndex> r) {
        gen.setFloraGrowthG(G);
        gen.setFloraRecords(r);
        VoxelArea a = buildTerrainArea(gen, c * kChunkM - 1, glm::ivec3(kChunkM + 2));
        stampFlora(a, gen, dir);
        std::vector<uint8_t> map(a.palette.size(), 0);
        for (size_t m = 1; m < a.palette.size(); ++m) {
            auto it = std::find(pal.begin(), pal.end(), a.palette[m]);
            if (it == pal.end()) { pal.push_back(a.palette[m]); it = pal.end() - 1; }
            map[m] = uint8_t(it - pal.begin());
        }
        for (uint8_t& v : a.grid.mat) v = map[v];
        return a;
    };
    const uint8_t stone = [&] { pal.push_back("Stone"); return uint8_t(pal.size() - 1); }();
    CardSet cards;
    auto cardsFor = [&] { for (size_t m = 1; m < pal.size(); ++m) if (isFloraLeaf(pal[m])) cards.set(uint8_t(m)); };
    auto build = [&](RegionEdit& e, const VoxelArea& aA, const VoxelArea& aB) {
        cardsFor();
        e.begin(glm::min(cA, cB), glm::max(cA, cB), 4, true, 1u << 23);
        e.setMaterialSets(cards, cards);
        for (const VoxelArea* a : {&aA, &aB}) {
            RegionChunk rc;
            rc.chunk = (a == &aA) ? cA : cB;
            rc.originVoxel = rc.chunk * N;
            rc.grid = subGrid(a->grid, glm::ivec3(kVoxelsPerM), glm::ivec3(N));
            rc.border = neighboursOf(a->grid, glm::ivec3(kVoxelsPerM), glm::ivec3(N), Outside::Air);
            std::vector<PackedFace> f;
            for (const Quad& q : meshRuns(rc.grid, Edges(rc.border), &cards)) f.push_back(packFace(q));
            const auto spr = foliageSprigs(rc.grid, Edges(rc.border), e.sprigParamsFor(rc.originVoxel));
            f.insert(f.end(), spr.begin(), spr.end());
            e.addChunk(rc, f);
        }
    };
    // the player's stone: beside the trunk, in A, touching the A | B border plane
    const glm::ivec3 sLo(cB.x * N - 6, gv + 2, sz * 8 + 10), sHi(cB.x * N - 1, gv + 30, sz * 8 + 18);
    // OLD state, resident, edited
    VoxelArea oA = areaAt(cA, 20.0, recs0), oB = areaAt(cB, 20.0, recs0);
    RegionEdit live;
    build(live, oA, oB);
    EditHistory hist;
    const auto read = [&](glm::ivec3 p) { return live.voxelAt(p); };
    ASSERT_TRUE(hist.begin("stone", sLo, sHi, read));
    live.apply(sLo, sHi, [](glm::ivec3) { return true; }, stone);
    hist.commit(read);
    // NEW state: the re-stamp's way -- the new generation with the neighbour's player voxels in each margin
    VoxelArea nA = areaAt(cA, 60.0, recs1), nB = areaAt(cB, 60.0, recs1);
    cardsFor();
    auto inject = [&](VoxelArea& a, glm::ivec3 nc) {   // nc's player voxels into a's margin
        const auto& ch = live.chunk(size_t(live.indexOf(nc)));
        if (!ch.base) return;
        const glm::ivec3 o = a.originVoxel;
        for (int x = 0; x < a.grid.dim.x; ++x)
            for (int y = 0; y < a.grid.dim.y; ++y)
                for (int z = 0; z < a.grid.dim.z; ++z) {
                    const glm::ivec3 w = o + glm::ivec3(x, y, z), l = w - nc * N;
                    if (glm::any(glm::lessThan(l, glm::ivec3(0))) || glm::any(glm::greaterThanEqual(l, glm::ivec3(N)))) continue;
                    if (ch.store.at(l) != ch.base->at(l)) a.grid.mat[a.grid.idx({x, y, z})] = ch.store.at(l);
                }
    };
    VoxelArea mA = nA, mB = nB;
    inject(mB, cA);
    inject(mA, cB);
    for (const glm::ivec3 c : {cA, cB}) {
        const size_t i = size_t(live.indexOf(c));
        const auto& ch = live.chunk(i);
        auto s = live.wholeChunkSettings(ch.originVoxel);
        s.cards = cards; s.seeThrough = cards; s.sprig.cards = cards;
        std::shared_ptr<const BlockStore> nb;
        std::vector<RegionEdit::GenWrite> ch_changes;
        RegionEdit::Chunk built = RegionEdit::rebuildChunkWhole((c == cA ? mA : mB).grid, kVoxelsPerM, ch.store, ch.base.get(), c,
                                                                ch.originVoxel, s, &nb, &ch_changes);
        hist.regeneratedBatch(ch_changes);
        live.swapChunk(i, std::move(built), nb);
    }
    // the reference: a FRESH region of the new state with the same edit
    RegionEdit ref;
    build(ref, nA, nB);
    ref.apply(sLo, sHi, [](glm::ivec3) { return true; }, stone);
    auto keys = [](const std::vector<PackedFace>& v) {
        std::vector<uint64_t> k;
        for (const auto& f : v) k.push_back(f.key());
        std::sort(k.begin(), k.end());
        return k;
    };
    auto compare = [&](const RegionEdit& a, const RegionEdit& b, size_t& vox, size_t& faces, size_t& sprigs, size_t& conn) {
        vox = faces = sprigs = conn = 0;
        for (const glm::ivec3 c : {cA, cB}) {
            const auto& x = a.chunk(size_t(a.indexOf(c)));
            const auto& y = b.chunk(size_t(b.indexOf(c)));
            for (int i = 0; i < N; ++i)
                for (int j = 0; j < N; ++j)
                    for (int k = 0; k < N; ++k) vox += x.store.at({i, j, k}) != y.store.at({i, j, k});
            faces += keys(x.faces) != keys(y.faces);
            sprigs += keys(x.sprigs) != keys(y.sprigs);
            conn += x.connect != y.connect;
        }
    };
    size_t v1, f1, s1, c1;
    compare(live, ref, v1, f1, s1, c1);
    // UNDO the stone: both chunks = the pure new state
    live.applyCells(hist.undo(read));
    RegionEdit pure;
    build(pure, nA, nB);
    size_t v2, f2, s2, c2;
    compare(live, pure, v2, f2, s2, c2);
    size_t grew = 0;   // control: the state really changed (G + 40, sever, notch)
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
            for (int k = 0; k < N; ++k) grew += oA.grid.mat[oA.grid.idx(glm::ivec3(i, j, k) + kVoxelsPerM)] != nA.grid.mat[nA.grid.idx(glm::ivec3(i, j, k) + kVoxelsPerM)];
    std::printf("[rig B] the oak's chunk A changed %zu voxels (G + 40, sever, notch); swapped vs fresh-with-edit: voxels %zu, "
                "chunks with face sets differing %zu, sprigs %zu, connectivity %zu; after undo vs pure new state: voxels %zu, "
                "faces %zu, sprigs %zu, connectivity %zu\n", grew, v1, f1, s1, c1, v2, f2, s2, c2);
    EXPECT_GT(grew, 1000u);
    EXPECT_EQ(v1, 0u); EXPECT_EQ(f1, 0u); EXPECT_EQ(s1, 0u); EXPECT_EQ(c1, 0u);
    EXPECT_EQ(v2, 0u); EXPECT_EQ(f2, 0u); EXPECT_EQ(s2, 0u); EXPECT_EQ(c2, 0u);
}

// TreeSystemPlan phase 4 budget (2026-12-08, live S1: "drawFrame/Light Occupancy" 385 ms for 24 forest chunks, ~15 ms
// each). The REFERENCE is the per-voxel lookup lightOccupancyOf used before (kept here verbatim); the shipped one reads
// a mixed block's materials directly. PREDICTION: equal on every cube and micro word, the shipped one >= 3x faster.
namespace {
Graphics::ChunkLightOccupancy lightOccupancyRef(const BlockStore& s) {
    using Graphics::ChunkLightOccupancy;
    ChunkLightOccupancy out;
    out.microPerAxis = ChunkLightOccupancy::kVoxFoundMicroPerAxis;   // main's native 8^3 cells (merge 2026-12-14)
    auto setBit = [](std::array<uint32_t, ChunkLightOccupancy::kCubeWords>& w, int i) { w[size_t(i) >> 5] |= 1u << (i & 31); };
    std::array<uint32_t, ChunkLightOccupancy::kMicroWordsPerCube> micro{};
    for (int x = 0; x < 32; ++x)
        for (int y = 0; y < 32; ++y)
            for (int z = 0; z < 32; ++z) {
                const glm::ivec3 b(x, y, z);
                const int n = s.blockSolidCount(b);
                if (n == 0) continue;
                const int ci = ChunkLightOccupancy::cubeIndex(b);
                if (n == 512) { setBit(out.solid, ci); continue; }
                micro.fill(0u);
                bool any = false;
                const glm::ivec3 o = b * 8;
                for (int mx = 0; mx < 8; ++mx)
                    for (int my = 0; my < 8; ++my)
                        for (int mz = 0; mz < 8; ++mz)
                            if (s.at(o + glm::ivec3(mx, my, mz))) {
                                const int bit = ChunkLightOccupancy::microIndex({mx, my, mz}, out.microPerAxis);
                                micro[size_t(bit) >> 5] |= 1u << (bit & 31);
                                any = true;
                            }
                if (!any) continue;
                setBit(out.mixed, ci);
                out.mixedCubeIdx.push_back(uint32_t(ci));
                out.microWords.insert(out.microWords.end(), micro.begin(), micro.end());
            }
    return out;
}
}  // namespace

TEST(FloraRuntime, LightOccupancyOfAForestChunkIsFastAndEqualsTheReference) {
    const std::string root = repoRootRt();
    ASSERT_FALSE(root.empty());
    ASSERT_TRUE(Core::MaterialRegistry::instance().loadFromJson(root + "/resources/materials.json"));
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const int N = kChunkM * kVoxelsPerM;
    const int g0v = floraStemGroundVoxelY(gen, 8180, 120);
    const glm::ivec3 A(255, g0v >= 0 ? g0v / N : -((-g0v + N - 1) / N), 3);
    gen.setFloraGrowthG(25.0);
    VoxelArea a = buildTerrainArea(gen, A * kChunkM, glm::ivec3(kChunkM));
    stampFlora(a, gen, root + "/resources/templates_g8/nature");
    const BlockStore st = BlockStore::fromGrid(a.grid);
    ASSERT_EQ(st.dim(), glm::ivec3(N));
    auto ms = [](auto t) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); };
    double refMs = 1e9, fastMs = 1e9;
    Graphics::ChunkLightOccupancy ref, fast;
    for (int rep = 0; rep < 3; ++rep) {   // best of 3
        auto t = std::chrono::steady_clock::now();
        ref = lightOccupancyRef(st);
        refMs = std::min(refMs, ms(t));
        t = std::chrono::steady_clock::now();
        fast = Core::VoxFound::lightOccupancyOf(st);
        fastMs = std::min(fastMs, ms(t));
    }
    std::printf("[occupancy] forest chunk (%zu mixed cubes): reference %.2f ms, shipped %.2f ms (%.1fx)\n",
                ref.mixedCubeIdx.size(), refMs, fastMs, refMs / std::max(fastMs, 1e-6));
    EXPECT_GT(ref.mixedCubeIdx.size(), 1000u) << "the rig chunk holds a forest";
    EXPECT_EQ(fast.solid, ref.solid);
    EXPECT_EQ(fast.mixed, ref.mixed);
    EXPECT_EQ(fast.mixedCubeIdx, ref.mixedCubeIdx);
    EXPECT_EQ(fast.microWords, ref.microWords);
    EXPECT_LT(fastMs * 3.0, refMs) << "the shipped reduction is >= 3x faster than the per-voxel lookup";
}
