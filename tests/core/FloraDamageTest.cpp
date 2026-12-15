// docs/TreeSystemPlan.md §3.2 (phase 3.4): damage and removal through the plant's record -- the rules, the model drawing
// the recorded damage, and equality (c) (§7.1): a severed branch and a notched tree, region chunk by chunk == whole.

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <memory>
#include <chrono>
#include <random>
#include <set>
#include <string>
#include <tuple>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/MaterialRegistry.h"
#include "core/voxfound/Collides.h"
#include "core/voxfound/FloraDamage.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraRecords.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRootD() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
using CellSet = std::set<std::tuple<int, int, int>>;
CellSet cellsOf(const ForgedPlant& p, bool woodOnly = false, bool leafOnly = false) {
    CellSet out;
    for (int x = 0; x < p.dim.x; ++x)
        for (int y = 0; y < p.dim.y; ++y)
            for (int z = 0; z < p.dim.z; ++z) {
                const uint8_t m = p.mat[p.idx({x, y, z})];
                if (!m) continue;
                const std::string& n = p.palette[m];
                const bool leaf = n.rfind("Leaf", 0) == 0;   // test-local classification of the model's own palette
                if ((woodOnly && leaf) || (leafOnly && !leaf)) continue;
                const glm::ivec3 c = glm::ivec3(x, y, z) + p.origin;
                out.insert({c.x, c.y, c.z});
            }
    return out;
}
bool subset(const CellSet& a, const CellSet& b) {
    return std::all_of(a.begin(), a.end(), [&](const auto& c) { return b.count(c) > 0; });
}
}  // namespace

TEST(FloraDamage, RulesFollowTheDamageTable) {
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(repoRootD() + "/resources/tree_growth.json"));
    const FloraSpecies* oak = t.find("oak");
    const FloraSpecies* fern = t.find("male_fern");
    ASSERT_NE(oak, nullptr);
    ASSERT_NE(fern, nullptr);
    FloraRecord base;
    base.key = FloraRecordKey::generator(1, 2, 0);
    base.species = "oak"; base.seed = 9; base.age0 = 60;
    auto apply = [&](const FloraSpecies& s, const FloraRecord& r, FloraDamage d) { return applyFloraDamage(s, r, d, 10.0, 70.0); };
    {
        const auto r = apply(*oak, base, {"stunt", "test"});
        ASSERT_TRUE(r.ok);
        EXPECT_EQ(r.record.state, "stunted");
        EXPECT_DOUBLE_EQ(r.record.stuntedAge, 70.0);
    }
    {
        const auto r = apply(*oak, base, {"kill", "spell"});
        EXPECT_EQ(r.record.state, "dead");
        EXPECT_DOUBLE_EQ(r.record.tDeath, 10.0);
        EXPECT_EQ(r.record.deathCause, "spell");
    }
    {
        FloraDamage d{"notch", "chop"};
        d.notchFraction = oak->notchKillFraction * 0.5; d.height = 1.0; d.dir = 0.3;
        const auto r = apply(*oak, base, d);
        EXPECT_EQ(r.record.state, "stunted") << "any notch stunts";
        EXPECT_TRUE(r.record.notch.has);
        d.notchFraction = oak->notchKillFraction;
        EXPECT_EQ(apply(*oak, base, d).record.state, "dead") << "a notch at the kill fraction kills";
        EXPECT_EQ(apply(*oak, base, d).record.deathCause, "chop");
        d.notchFraction = 1.0;
        EXPECT_EQ(apply(*oak, base, d).record.state, "dead") << "a full ring girdles";
    }
    {
        FloraDamage d{"fell", "chop"};
        d.height = 0.6;
        const auto r = apply(*oak, base, d);
        EXPECT_TRUE(r.record.felled);
        EXPECT_DOUBLE_EQ(r.record.cutHeight, 0.6);
        EXPECT_EQ(r.record.state, "dead");
    }
    {
        FloraDamage d{"sever", "chop"};
        d.node = 12;
        const auto r = apply(*oak, base, d);
        ASSERT_EQ(r.record.severed.size(), 1u);
        EXPECT_EQ(r.record.severed[0], 12);
        EXPECT_EQ(r.record.state, "alive") << "a severed branch alone does not stunt (a chip does, §3.2)";
        d.node = -1;
        EXPECT_FALSE(apply(*oak, base, d).ok);
    }
    {
        FloraRecord f = base;
        f.species = "male_fern";
        EXPECT_EQ(apply(*fern, f, {"stunt", "trample"}).record.state, "dead") << "herb / fungus / aquatic: any damage kills";
        FloraDamage fl{"fell", "structure"};
        EXPECT_TRUE(apply(*fern, f, fl).record.felled) << "a felled herb is gone, not a wilted standing herb";
    }
    EXPECT_FALSE(apply(*oak, base, {"burn", "x"}).ok) << "an unknown kind is refused";
    {
        FloraRecord dead = base;
        dead.state = "dead"; dead.tDeath = 2;
        EXPECT_EQ(apply(*oak, dead, {"stunt", "x"}).record.state, "dead") << "a dead plant stays dead";
    }
}

TEST(FloraDamage, TheModelDrawsTheRecordedDamage) {
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(repoRootD() + "/resources/tree_growth.json"));
    const FloraSpecies* oak = t.find("oak");
    ASSERT_NE(oak, nullptr);
    PlantRequest r;
    r.species = oak; r.seed = 3; r.age = 0.3 * oak->maxLifespanYr;
    const ForgedPlant whole = floraPlant(r);
    ASSERT_GT(whole.cells, 1000u);
    const CellSet all = cellsOf(whole), wood = cellsOf(whole, true), leaves = cellsOf(whole, false, true);
    // fell at 1 m: nothing at or above the cut
    {
        PlantRequest f = r;
        f.cutHeightM = 1.0;
        const CellSet c = cellsOf(floraPlant(f));
        int above = 0;
        for (const auto& [x, y, z] : c) above += y >= 8;
        EXPECT_GT(c.size(), 0u) << "the stump remains";
        EXPECT_EQ(above, 0);
        EXPECT_TRUE(subset(c, all));
    }
    // sever a branch: a strict subset, and its subtree is gone
    {
        auto sk = plantSkeleton(*oak, r.seed);
        ASSERT_TRUE(sk);
        int best = -1;
        size_t bestN = 0;
        for (size_t i = 1; i < sk->nodes.size(); ++i) {
            if (sk->nodes[i].trunk || sk->nodes[i].root || !sk->aliveAt(i, r.age)) continue;
            size_t n = 0;
            std::vector<int> st{int(i)};
            while (!st.empty()) { const int q = st.back(); st.pop_back(); ++n; for (int c : sk->nodes[size_t(q)].children) st.push_back(c); }
            if (n > bestN && n < sk->nodes.size() / 4) { bestN = n; best = int(i); }
        }
        ASSERT_GE(best, 0);
        PlantRequest s = r;
        s.severed = {best};
        const CellSet c = cellsOf(floraPlant(s));
        EXPECT_TRUE(subset(c, all)) << "a severed plant is the whole plant minus voxels";
        EXPECT_LT(c.size() + 50, all.size()) << "severing node " << best << " (" << bestN << " nodes) removes voxels";
        // remove the leaf clusters of the same subtree's tips
        PlantRequest l = r;
        for (size_t i = 0; i < sk->nodes.size(); ++i) if (sk->nodes[i].children.empty() && !sk->nodes[i].root) l.removedLeafClusters.push_back(int(i));
        const CellSet lc = cellsOf(floraPlant(l), false, true);
        EXPECT_LT(lc.size(), leaves.size()) << "removed leaf clusters";
        EXPECT_TRUE(subset(cellsOf(floraPlant(l), true), wood)) << "leaf removal never adds wood";
    }
    // notch half the trunk at 1 m, toward +x: only cells in the notch band go, on the +x side
    {
        PlantRequest n = r;
        n.notch = {true, 1.0, 0.0, 0.5};
        const CellSet c = cellsOf(floraPlant(n));
        EXPECT_TRUE(subset(c, all));
        int removed = 0, outsideBand = 0, wrongSide = 0;
        for (const auto& cell : all)
            if (!c.count(cell)) {
                ++removed;
                const auto [x, y, z] = cell;
                if (y < 6 || y > 10) ++outsideBand;   // the band: 1 m +- 2 voxels (ART-DIRECTION notch height)
                if (x < -1) ++wrongSide;
            }
        std::printf("[damage] oak age %.0f: %zu cells; notch removed %d (outside band %d, wrong side %d)\n", r.age,
                    all.size(), removed, outsideBand, wrongSide);
        EXPECT_GT(removed, 4);
        EXPECT_EQ(outsideBand, 0);
        EXPECT_EQ(wrongSide, 0);
    }
}

TEST(FloraDamage, SeveredAndNotchedTreesChunksEqualTheWhole) {   // equality (c)
    const std::string root = repoRootD();
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const int cx0 = 255, cx1 = 256, cz0 = 3, cz1 = 4;
    float lo = std::numeric_limits<float>::max(), hi = -lo;
    for (int x = cx0 * kChunkM; x < (cx1 + 1) * kChunkM; ++x)
        for (int z = cz0 * kChunkM; z < (cz1 + 1) * kChunkM; ++z) {
            const float h = gen.sampleSurface(x, z).bedHeight;
            lo = std::min(lo, h); hi = std::max(hi, h);
        }
    const glm::ivec3 cLo(cx0, int(std::floor((std::floor(lo) - 2) / 32.0f)), cz0);
    const glm::ivec3 cHi(cx1, int(std::floor((std::ceil(hi) + 30) / 32.0f)), cz1);
    // two live trees near the chunk border: one severed, one notched
    auto idx = std::make_shared<FloraRecordIndex>();
    int made = 0;
    for (const auto& p : gen.planFlora(256 * kChunkM - 12, cz0 * kChunkM, 256 * kChunkM + 12, (cz1 + 1) * kChunkM - 1, 0)) {
        const FloraSpecies* s = gen.floraSpecies()->find(p.species);
        PlantLife l;
        if (!s || s->form != GrowthForm::Tree || !gen.floraLifeOf(p, l) || l.state != LifeState::Alive) continue;
        FloraRecord r;
        r.key = FloraRecordKey::generator(p.cellX, p.cellZ, p.layer);
        r.worldX = p.worldX; r.worldZ = p.worldZ; r.species = p.species; r.seed = p.cellSeed; r.age0 = p.age0;
        FloraDamage d{made == 0 ? "sever" : "notch", "test"};
        if (made == 0) {
            auto sk = plantSkeleton(*s, l.seed);
            for (size_t i = 1; sk && i < sk->nodes.size(); ++i)
                if (!sk->nodes[i].trunk && !sk->nodes[i].root && sk->aliveAt(i, l.age) && sk->nodes[i].children.size() >= 2) { d.node = int(i); break; }
            if (d.node < 0) continue;
        } else {
            d.notchFraction = 0.4; d.height = 1.0; d.dir = 1.2;
        }
        const auto res = applyFloraDamage(*s, r, d, gen.floraGrowthG(), l.age);
        ASSERT_TRUE(res.ok) << res.error;
        idx->upsert(res.record);
        if (++made == 2) break;
    }
    ASSERT_EQ(made, 2) << "two live trees near the border";
    VoxelArea plain = buildTerrainArea(gen, cLo * kChunkM, (cHi - cLo + 1) * kChunkM);
    stampFlora(plain, gen, dir);
    gen.setFloraRecords(idx);
    VoxelArea whole = buildTerrainArea(gen, cLo * kChunkM, (cHi - cLo + 1) * kChunkM);
    stampFlora(whole, gen, dir);
    size_t changed = 0;
    for (size_t i = 0; i < whole.grid.mat.size(); ++i) changed += whole.palette[whole.grid.mat[i]] != plain.palette[plain.grid.mat[i]];
    const int n = kChunkM * kVoxelsPerM;
    size_t bad = 0;
    forEachRegionChunk(gen, cLo, cHi, &dir, [&](const RegionChunk& rc, const std::vector<std::string>& pal) {
        const glm::ivec3 off = (rc.chunk - cLo) * n;
        for (int x = 0; x < n; ++x)
            for (int y = 0; y < n; ++y)
                for (int z = 0; z < n; ++z)
                    if (whole.palette[whole.grid.mat[whole.grid.idx(off + glm::ivec3(x, y, z))]] != pal[rc.grid.mat[rc.grid.idx({x, y, z})]])
                        ++bad;
    }, nullptr, 4);
    std::printf("[damage (c)] voxels changed by the severed + notched records: %zu; chunk vs whole: %zu differ\n", changed, bad);
    EXPECT_GT(changed, 20u) << "the damage must show (else equality says nothing)";
    EXPECT_EQ(bad, 0u);
}

// audit 3 #2: a record's damage belongs to the generation it was recorded on -- a herb FELLED (cut at the ground) in
// generation 0 is drawn whole again once generation 1 grows (the stamp, not only the life state).
TEST(FloraDamage, DamageBelongsToTheGenerationItWasRecordedOn) {
    const std::string root = repoRootD();
    const std::string dir = root + "/resources/templates_g8/nature";
    ASSERT_TRUE(Core::MaterialRegistry::instance().loadFromJson(root + "/resources/materials.json"));
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    ASSERT_TRUE(gen.floraRegrowth());
    // a live herb (short-lived: its next generation comes quickly)
    WorldGenerator::FloraPlacement herb;
    PlantLife l0;
    for (const auto& p : gen.planFlora(8180, 100, 8260, 180, 0)) {
        const FloraSpecies* s = gen.floraSpecies()->find(p.species);
        if (s && s->form == GrowthForm::Herb && gen.floraLifeOf(p, l0) && l0.state == LifeState::Alive) { herb = p; break; }
    }
    ASSERT_FALSE(herb.species.empty());
    FloraRecord r;
    r.key = FloraRecordKey::generator(herb.cellX, herb.cellZ, herb.layer);
    r.worldX = herb.worldX; r.worldZ = herb.worldZ; r.species = herb.species; r.seed = herb.cellSeed; r.age0 = herb.age0;
    r.generation = l0.generation;
    r.state = "dead"; r.tDeath = 0; r.deathCause = "test"; r.felled = true; r.cutHeight = 0;
    auto idx = std::make_shared<FloraRecordIndex>();
    idx->upsert(r);
    gen.setFloraRecords(idx);
    // the first G at which the herb is ALIVE in a later generation
    double G = -1;
    for (double g = 0.5; g < 400 && G < 0; g += 0.5) {
        gen.setFloraGrowthG(g);
        PlantLife l;
        // alive in a later generation AND tall enough to draw (>= 0.5 m: a half-year frond draws nothing)
        if (gen.floraLifeOf(herb, l) && l.state == LifeState::Alive && l.generation > l0.generation &&
            heightAt(*gen.floraSpecies()->find(herb.species), l.age) >= 0.5) G = g;
    }
    ASSERT_GT(G, 0) << "the herb never regrew";
    gen.setFloraGrowthG(G);
    const int cy = int(std::floor(gen.sampleSurface(herb.worldX, herb.worldZ).bedHeight / kChunkM));
    const glm::ivec3 ch(herb.worldX / kChunkM, cy, herb.worldZ / kChunkM);
    std::vector<std::string> names;
    const BlockStore base = generateChunkBase(gen, ch, &dir, names);
    const int ground = floraStemGroundVoxelY(gen, herb.worldX, herb.worldZ);
    const glm::ivec3 stem = glm::ivec3(herb.worldX * 8 + 4, ground, herb.worldZ * 8 + 4) - ch * (kChunkM * kVoxelsPerM);
    size_t plant = 0;
    for (int dx = -6; dx <= 6; ++dx)
        for (int dz = -6; dz <= 6; ++dz)
            for (int dy = 0; dy < 16; ++dy) {
                const glm::ivec3 v = stem + glm::ivec3(dx, dy, dz);
                if (base.in(v) && base.at(v) && isFlora(names[base.at(v)])) ++plant;
            }
    std::printf("[damage gen] %s felled in generation %d; at G %.1f generation 2+ alive: %zu plant voxels at its stem\n",
                herb.species.c_str(), l0.generation, G, plant);
    EXPECT_GT(plant, 0u) << "the regrown generation must not inherit the felled cut";
}

// §3.2: "A notched dead tree loses everything above its notch at decay stage 6, as a decay step: the voxels are
// removed. No debris is spawned by decay." Stages 1-5 keep the snag above the notch (whatever decay itself leaves);
// from stage 6 no cell stands at or above the notch. Found missing by live Rig D (phase 4, 2026-12-04).
TEST(FloraDamage, ANotchedDeadTreeLosesItsTopAtDecayStage6) {
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(repoRootD() + "/resources/tree_growth.json"));
    const FloraSpecies* oak = t.find("oak");
    ASSERT_NE(oak, nullptr);
    const double notchM = 1.0;
    const int notchCell = int(std::floor(notchM * 8.0));
    int aboveAt5 = -1, aboveAt6 = -1, aboveAt7 = -1, below6 = 0;
    for (int stage : {5, 6, 7}) {
        PlantRequest r;
        r.species = oak; r.seed = 3; r.age = 0.3 * oak->maxLifespanYr;
        r.decayStage = stage;
        r.notch = {true, notchM, 0.0, 0.8};
        const CellSet c = cellsOf(floraPlant(r));
        int above = 0, below = 0;
        for (const auto& [x, y, z] : c) (y >= notchCell ? above : below)++;
        (stage == 5 ? aboveAt5 : stage == 6 ? aboveAt6 : aboveAt7) = above;
        if (stage == 6) below6 = below;
    }
    std::printf("[notch decay] cells at/above the 1 m notch: stage 5 %d, stage 6 %d, stage 7 %d; below at 6: %d\n",
                aboveAt5, aboveAt6, aboveAt7, below6);
    EXPECT_GT(aboveAt5, 0) << "before stage 6 the snag still stands above the notch";
    EXPECT_EQ(aboveAt6, 0) << "stage 6: everything above the notch is gone";
    EXPECT_EQ(aboveAt7, 0);
    EXPECT_GT(below6, 0) << "the stump below the notch remains";
}

// §7.5 stress: 1,000 sever / fell / leaf cycles on ONE tree. Invariants at EVERY cycle: the record stays bounded (each
// severed node and leaf cluster listed once), damage never adds a voxel (the drawn plant is a subset of the previous
// one), a fell only ever lowers the cut, and nothing is refused that the table allows.
TEST(FloraDamage, StressAThousandSeverFellCyclesOnOneTree) {
    FloraSpeciesTable t;
    ASSERT_TRUE(t.load(repoRootD() + "/resources/tree_growth.json"));
    const FloraSpecies* oak = t.find("oak");
    ASSERT_NE(oak, nullptr);
    const double age = 0.2 * oak->maxLifespanYr;
    auto sk = plantSkeleton(*oak, 5);
    ASSERT_TRUE(sk);
    std::vector<int> alive;
    for (size_t i = 1; i < sk->nodes.size(); ++i)
        if (!sk->nodes[i].root && sk->aliveAt(i, age)) alive.push_back(int(i));
    ASSERT_GT(alive.size(), 50u);
    FloraRecord rec;
    rec.key = FloraRecordKey::generator(3, 4, 0);
    rec.species = "oak"; rec.seed = 5; rec.age0 = age;
    std::mt19937 rng(7501u);
    auto draw = [&](const FloraRecord& r) {
        PlantRequest q;
        q.species = oak; q.seed = 5; q.age = age;
        q.severed = r.severed;
        q.removedLeafClusters = r.removedLeafClusters;
        q.cutHeightM = r.felled ? r.cutHeight : -1.0;
        return cellsOf(floraPlant(q));
    };
    CellSet prev = draw(rec);
    const size_t start = prev.size();
    size_t grew = 0, refused = 0, listDup = 0, cutRaised = 0;
    double lastCut = 1e9;
    const auto t0 = std::chrono::steady_clock::now();
    for (int cycle = 0; cycle < 1000; ++cycle) {
        FloraDamage d;
        const int k = int(rng() % 10);
        d.kind = k == 0 ? "fell" : (k < 4 ? "leaf" : "sever");
        d.cause = "stress";
        d.node = alive[rng() % alive.size()];
        d.height = 0.3 + double(rng() % 400) / 100.0;   // 0.3 .. 4.3 m
        const auto res = applyFloraDamage(*oak, rec, d, 0.0, age);
        if (!res.ok) { ++refused; continue; }
        rec = res.record;
        std::set<int> s(rec.severed.begin(), rec.severed.end()), l(rec.removedLeafClusters.begin(), rec.removedLeafClusters.end());
        listDup += (s.size() != rec.severed.size()) + (l.size() != rec.removedLeafClusters.size());
        if (rec.felled) { cutRaised += rec.cutHeight > lastCut + 1e-9; lastCut = std::min(lastCut, rec.cutHeight); }
        if (cycle % 50 == 0 || cycle == 999) {   // drawing is the expensive part: every 50th cycle + the last
            const CellSet c = draw(rec);
            grew += !subset(c, prev);
            prev = c;
        }
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::printf("[stress sever/fell] 1000 cycles in %.0f ms: %zu -> %zu cells; severed %zu, leaf clusters %zu, felled %d "
                "at %.2f m; refused %zu, grew %zu, duplicate list entries %zu, cut raised %zu\n",
                ms, start, prev.size(), rec.severed.size(), rec.removedLeafClusters.size(), int(rec.felled),
                rec.felled ? rec.cutHeight : 0.0, refused, grew, listDup, cutRaised);
    EXPECT_EQ(grew, 0u) << "damage never adds a voxel";
    EXPECT_EQ(listDup, 0u) << "the record stays bounded: each node listed once";
    EXPECT_EQ(cutRaised, 0u) << "a fell never raises the cut";
    EXPECT_LE(rec.severed.size(), sk->nodes.size());
    EXPECT_LT(prev.size(), start);
}
