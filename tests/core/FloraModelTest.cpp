// docs/TreeSystemPlan.md phase 1b exit criteria (§7.2): age invariants, life-state invariants (pure functions), every
// growth form generates. Negative control: PHYXEL_FLORAMODEL_STUB=1 makes floraPlant return nothing -- every voxel test
// here must then fail.
#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <set>
#include <tuple>

#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"

using namespace Phyxel::Core::VoxFound;

namespace {

const FloraSpeciesTable& table() {
    static FloraSpeciesTable t = [] {
        namespace fs = std::filesystem;
        FloraSpeciesTable x;
        fs::path p = fs::current_path();
        for (int i = 0; i < 6; ++i) {
            if (fs::exists(p / "resources" / "tree_growth.json")) {
                x.load((p / "resources" / "tree_growth.json").string());
                break;
            }
            if (!p.has_parent_path() || p.parent_path() == p) break;
            p = p.parent_path();
        }
        return x;
    }();
    return t;
}

const FloraSpecies& sp(const char* id) {
    const FloraSpecies* s = table().find(id);
    if (!s) throw std::runtime_error(std::string("species missing: ") + id);
    return *s;
}

std::set<std::tuple<int, int, int>> cellsOf(const ForgedPlant& p) {
    std::set<std::tuple<int, int, int>> c;
    for (int x = 0; x < p.dim.x; ++x)
        for (int y = 0; y < p.dim.y; ++y)
            for (int z = 0; z < p.dim.z; ++z)
                if (p.mat[p.idx({x, y, z})]) c.insert({x + p.origin.x, y + p.origin.y, z + p.origin.z});
    return c;
}

ForgedPlant plant(const FloraSpecies& s, double age, int decay = 0, uint64_t seed = 7, double depth = 1.2) {
    PlantRequest r;
    r.species = &s;
    r.seed = seed;
    r.age = age;
    r.decayStage = decay;
    r.waterDepthM = depth;
    return floraPlant(r);
}

}  // namespace

TEST(FloraModel, SpeciesTableLoads) {
    ASSERT_GE(table().all().size(), 29u);
    EXPECT_EQ(table().marginM(), 28.0);
    EXPECT_NEAR(heightAt(sp("oak"), 0), 0.0, 1e-12);
    EXPECT_GT(heightAt(sp("oak"), 100), 20.0);
}

// Every growth form generates, at young / mid / old ages, connected to its base.
TEST(FloraModel, EveryFormGeneratesConnectedAtEveryAge) {
    std::set<GrowthForm> forms;
    for (const auto& s : table().all()) {
        for (double f : {0.15, 0.5, 1.0}) {
            const double age = f * s.maxLifespanYr * 0.9;
            const ForgedPlant p = plant(s, age, 0, 7, s.form == GrowthForm::Aquatic ? std::max(0.6, s.depthMaxM * 0.6) : 0);
            ASSERT_GT(p.cells, 0u) << s.id << " age " << age;
            size_t unreached = 0;
            EXPECT_TRUE(forgeConnected(p, &unreached)) << s.id << " unreached " << unreached;
            EXPECT_EQ(p.origin.y, 0) << s.id << ": nothing below the base";
            // the rasterized skeleton is connected by itself: nothing had to be removed as stranded
            EXPECT_EQ(p.strandedRemoved, 0u) << s.id << " age " << age << ": stranded cells removed";
        }
        forms.insert(s.form);
    }
    EXPECT_EQ(forms.size(), 7u);
}

// Wood: a node alive at a and at b > a is never thinner at b; trunk nodes once born stay alive.
TEST(FloraModel, WoodNeverShrinksAndTrunkPersists) {
    for (const char* id : {"oak", "birch", "scots_pine", "spruce", "hazel", "acacia", "willow", "redwood"}) {
        const FloraSpecies& s = sp(id);
        const auto sk = plantSkeleton(s, 7);
        ASSERT_GT(sk->nodes.size(), 10u) << id;
        for (size_t st = 1; st < sk->radius.size(); ++st)
            for (size_t n = 0; n < sk->nodes.size(); ++n) {
                const float a = sk->radius[st - 1][n], b = sk->radius[st][n];
                if (a > 0 && b > 0) EXPECT_GE(b, a) << id << " node " << n << " stage " << st;
                if (sk->nodes[n].trunk && a > 0) EXPECT_GT(b, 0.0f) << id << " trunk node " << n << " died";
            }
    }
}

// Size: height tracks H(a); the trunk above the flare tracks R(a); the crown stays inside the envelope.
TEST(FloraModel, SizeFollowsTheGrowthCurves) {
    for (const char* id : {"oak", "birch", "scots_pine", "spruce", "maple", "fir"}) {
        const FloraSpecies& s = sp(id);
        const auto ages = stageAges(s);
        for (size_t st : {4u, 9u, 14u, 18u}) {   // 19 = maxLifespan: past most individuals' lifespan (dieback)
            const double a = ages[st];
            const ForgedPlant p = plant(s, a);
            ASSERT_GT(p.cells, 0u);
            const ForgeStats fs = forgeStats(p);
            const double H = heightAt(s, a);
            EXPECT_NEAR(fs.heightM, H, std::max(0.2 * H, 1.0)) << id << " stage " << st;
            EXPECT_LE(fs.reachM, crownRadiusAt(s, a) * 1.35 + 1.5) << id << " stage " << st;
            // trunk diameter at 1/3 of the crown base (above the flare for mature trees): count wood cells in the slice
            // nearest the stem
            const PlantShape sh = plantShapeAt(s, 7, a);
            if (st == 18) {
                // wood cells in the horizontal slice just above the root flare, near the stem
                ForgeParams fp;
                speciesForgeParams(s, H, fp);
                const int y = int((fp.rootFlareH + 0.5) * 8);
                int n = 0;
                for (int x = 0; x < p.dim.x; ++x)
                    for (int z = 0; z < p.dim.z; ++z) {
                        const glm::ivec3 w = glm::ivec3(x, y, z) + glm::ivec3(p.origin.x, 0, p.origin.z);
                        if (std::hypot(w.x + 0.5, w.z + 0.5) > sh.trunkDiameterM * 8.0 + 4) continue;
                        if (y - p.origin.y >= p.dim.y) continue;
                        const uint8_t m = p.mat[p.idx({x, y - p.origin.y, z})];
                        if (m && p.palette[m].rfind("Log", 0) == 0) ++n;
                    }
                const double dMeasured = 2.0 * std::sqrt(n / 3.14159265) / 8.0;
                EXPECT_NEAR(dMeasured, sh.trunkDiameterM, 0.3 * sh.trunkDiameterM + 0.25) << id;
            }
        }
    }
}

// Shape: a sapling carries low branches; a mature tree has a clear trunk to about its crown base.
TEST(FloraModel, SaplingHasLowBranchesMatureHasClearTrunk) {
    for (const char* id : {"oak", "birch", "maple"}) {
        const FloraSpecies& s = sp(id);
        const auto sk = plantSkeleton(s, 7);
        const auto ages = stageAges(s);
        auto lowLimbs = [&](double age, double belowM) {
            int n = 0;
            for (size_t i = 0; i < sk->nodes.size(); ++i) {
                const auto& nd = sk->nodes[i];
                if (nd.trunk || nd.root || !sk->aliveAt(i, age) || nd.parent < 0) continue;
                if (sk->nodes[size_t(nd.parent)].trunk && sk->nodes[size_t(nd.parent)].pos.y < belowM) ++n;
            }
            return n;
        };
        const double young = ages[3], old = ages[19];
        EXPECT_GT(lowLimbs(young, 0.5 * heightAt(s, young)), 0) << id << ": sapling has no low limbs";
        ASSERT_EQ(sk->pruneY.size(), 20u);
        EXPECT_GT(sk->pruneY.back(), 0.2 * heightAt(s, old)) << id << ": the mature bole is too short";
        EXPECT_EQ(lowLimbs(old, 0.9 * sk->pruneY.back()), 0) << id << ": mature trunk not clear below the crown base";
    }
}

// Decay is subtractive: the voxels at decay stage k+1 are a subset of those at k.
TEST(FloraModel, DecayIsSubtractive) {
    for (const char* id : {"oak", "spruce", "coconut_palm", "hazel", "saguaro", "barrel_cactus", "bracken", "fly_agaric",
                           "common_reed"}) {
        const FloraSpecies& s = sp(id);
        const double age = 0.6 * s.maxLifespanYr;
        auto prev = cellsOf(plant(s, age, 0));
        ASSERT_FALSE(prev.empty()) << id;
        for (int k = 1; k <= 8; ++k) {
            const auto cur = cellsOf(plant(s, age, k));
            for (const auto& c : cur) ASSERT_TRUE(prev.count(c)) << id << " decay stage " << k << " added a voxel";
            prev = cur;
        }
        EXPECT_TRUE(prev.empty()) << id << ": stage 8 must be gone";
    }
}

// Life state as pure functions (§2.7).
TEST(FloraModel, LifeStateIsAPureFunctionOfTime) {
    const FloraSpecies& oak = sp("oak");
    PlantClock c;
    c.cellSeed = 99;
    c.age0 = 50;
    const PlantLife a = plantLifeAt(oak, c, 0);
    EXPECT_EQ(a.state, LifeState::Alive);
    EXPECT_NEAR(a.age, 50, 1e-9);
    EXPECT_EQ(a.generation, 0);
    const double L = lifespanOf(oak, a.seed);
    EXPECT_GE(L, 0.6 * oak.maxLifespanYr - 1e-9);
    EXPECT_LE(L, oak.maxLifespanYr + 1e-9);
    // just after the lifespan: dead, decay stage 1, the shape frozen at the death age
    const PlantLife d = plantLifeAt(oak, c, L - 50 + 0.01);
    EXPECT_EQ(d.state, LifeState::Dead);
    EXPECT_EQ(d.decayStage, 1);
    EXPECT_NEAR(d.age, L, 1e-6);
    // decay stages advance in order and end gone, then generation 1 is born with a new seed
    int last = 0;
    for (double y = 0; y < 400; y += 1.0) {
        const PlantLife q = plantLifeAt(oak, c, L - 50 + y);
        if (q.generation != 0) break;
        EXPECT_GE(q.decayStage, last);
        last = q.decayStage;
    }
    const PlantLife g = plantLifeAt(oak, c, L - 50 + 2000);
    EXPECT_GE(g.generation, 1);
    EXPECT_NE(g.seed, a.seed);
    // a kill in frozen time shows decay stage 1 at the kill instant
    PlantClock k = c;
    k.killed = true;
    k.tDeath = 10;
    const PlantLife kd = plantLifeAt(oak, k, 10);
    EXPECT_EQ(kd.state, LifeState::Dead);
    EXPECT_EQ(kd.decayStage, 1);
    EXPECT_NEAR(kd.age, 60, 1e-9);
    // pinned (rate 0): identical at every T
    PlantClock pin = c;
    pin.rate = 0;
    for (double T : {0.0, 100.0, 5000.0}) EXPECT_NEAR(plantLifeAt(oak, pin, T).age, 50, 1e-12);
    // stunted: the age stops
    PlantClock stn = c;
    stn.stunted = true;
    stn.stuntAge = 55;
    EXPECT_NEAR(plantLifeAt(oak, stn, 30).age, 55, 1e-9);
    EXPECT_EQ(plantLifeAt(oak, stn, 30).state, LifeState::Stunted);
    // regrowth off: gone stays gone
    PlantClock nr = c;
    nr.regrowth = false;
    EXPECT_EQ(plantLifeAt(oak, nr, 5000).state, LifeState::Gone);
    EXPECT_EQ(plantLifeAt(oak, nr, 5000).generation, 0);
}

// Generations: the generation present at T is the same computed directly or by stepping through time.
TEST(FloraModel, GenerationsDirectEqualsStepping) {
    const FloraSpecies& fungus = sp("fly_agaric");
    PlantClock c;
    c.cellSeed = 1234;
    int gen = 0;
    double bornT = plantLifeAt(fungus, c, 0).bornT;
    for (double T = 0; T < 2.0; T += 0.001) {
        const PlantLife q = plantLifeAt(fungus, c, T);
        // stepping: the generation only ever advances by one, and only when the previous one is gone
        EXPECT_TRUE(q.generation == gen || q.generation == gen + 1) << T;
        if (q.generation == gen + 1) {
            EXPECT_GT(q.bornT, bornT);
            gen = q.generation;
            bornT = q.bornT;
        }
    }
    EXPECT_GT(gen, 10);
}

// Deterministic: the same (species, seed, age) gives the same voxels; another seed gives another plant.
TEST(FloraModel, Deterministic) {
    const FloraSpecies& s = sp("oak");
    const ForgedPlant a = plant(s, 80), b = plant(s, 80);
    EXPECT_EQ(a.mat, b.mat);
    EXPECT_EQ(a.origin, b.origin);
    const ForgedPlant c = plant(s, 80, 0, 8);
    EXPECT_NE(a.mat, c.mat);
}

// Diagnostic (run explicitly): per-stage target height vs the skeleton's highest live node.
TEST(FloraModel, DISABLED_DiagSkeletonPerStage) {
    for (const char* id : {"oak", "spruce", "scots_pine"}) {
        const FloraSpecies& s = sp(id);
        const auto sk = plantSkeleton(s, 7);
        ForgeParams fp;
        for (size_t st = 0; st < sk->stageAges.size(); ++st) {
            const double t = sk->stageAges[st];
            double maxY = 0, maxR = 0;
            int alive = 0, trunk = 0;
            for (size_t i = 0; i < sk->nodes.size(); ++i)
                if (sk->aliveAt(i, t)) {
                    ++alive;
                    if (sk->nodes[i].trunk) ++trunk;
                    maxY = std::max(maxY, sk->nodes[i].pos.y);
                    maxR = std::max(maxR, double(sk->radius[st][i]));
                }
            speciesForgeParams(s, heightAt(s, t), fp);
            std::printf("%s st %2zu t %7.1f H %6.2f h %6.2f maxY %6.2f alive %5d trunk %4d R %.3f att %d infl %.2f step %.2f env %s cc %.2f hh %.2f\n",
                        id, st, t, heightAt(s, t), sk->forgeH[st], maxY, alive, trunk, maxR, fp.attractors, fp.influence,
                        fp.step, fp.envelope.c_str(), fp.crownCenter.y, fp.canopyH);
        }
    }
}

// Small forms reach their modelled size in voxels (red, recorded before the fix in
// docs/evidence/flora/p1b_preview_set.json: foxglove 0.125 m of voxels for a 0.525 m spike -- a one-voxel stalk whose
// axis ran along cell corners caught no cell centre).
TEST(FloraModel, SmallFormsReachTheirSize) {
    for (const char* id : {"bracken", "male_fern", "foxglove", "saguaro", "prickly_pear", "barrel_cactus", "common_reed",
                           "cattail"}) {
        const FloraSpecies& s = sp(id);
        const double age = 0.5 * s.maxLifespanYr;
        const ForgedPlant p = plant(s, age, 0, 7, 1.0);
        ASSERT_GT(p.cells, 0u) << id;
        const double H = heightAt(s, age);
        const ForgeStats fs = forgeStats(p);
        EXPECT_GE(fs.heightM, 0.5 * H - 0.125) << id << " voxels " << fs.heightM << " m for a " << H << " m plant";
    }
}
