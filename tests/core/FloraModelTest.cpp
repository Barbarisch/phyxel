// docs/TreeSystemPlan.md phase 1b exit criteria (§7.2): age invariants, life-state invariants (pure functions), every
// growth form generates. Negative control: PHYXEL_FLORAMODEL_STUB=1 makes floraPlant return nothing -- every voxel test
// here must then fail.
#include <gtest/gtest.h>

#include <chrono>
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
            if (heightAt(s, age) < 0.125) continue;   // under one voxel: drawn as nothing (FloraModel)
            const double depth = s.form == GrowthForm::Aquatic
                                     ? (s.depthMaxM > 0 ? 0.5 * (std::max(s.depthMinM, 0.1) + s.depthMaxM) : 1.0) : 0;
            const ForgedPlant p = plant(s, age, 0, 7, depth);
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
        const double depth = s.depthMaxM > 0 ? 0.5 * (std::max(s.depthMinM, 0.1) + s.depthMaxM) : 1.0;
        const ForgedPlant p = plant(s, age, 0, 7, depth);
        ASSERT_GT(p.cells, 0u) << id;
        const double H = heightAt(s, age);
        const ForgeStats fs = forgeStats(p);
        EXPECT_GE(fs.heightM, 0.5 * H - 0.125) << id << " voxels " << fs.heightM << " m for a " << H << " m plant";
    }
}

// §7.2 wood nesting at the VOXEL level: the wood of the nodes alive at a AND at b (> a), drawn at a, is a subset of the
// wood drawn at b (positions fixed, radii never shrink). Leaves are not nested (§2.2).
TEST(FloraModel, WoodIsNestedAtTheVoxelLevel) {
    for (const char* id : {"oak", "birch", "scots_pine", "hazel", "acacia"}) {
        const FloraSpecies& s = sp(id);
        const auto ages = stageAges(s);
        for (uint64_t seed : {7ull, 8ull}) {
            for (size_t ia : {3u, 8u, 13u}) {
                const double a = ages[ia], bAge = ages[ia + 4];
                PlantRequest ra;
                ra.species = &s; ra.seed = seed; ra.age = a; ra.onlyNodesAliveAt = bAge;
                PlantRequest rb;
                rb.species = &s; rb.seed = seed; rb.age = bAge; rb.onlyNodesAliveAt = bAge;
                const ForgedPlant pa = floraPlant(ra), pb = floraPlant(rb);
                ASSERT_GT(pa.cells, 0u) << id;
                const auto cb = cellsOf(pb);
                size_t missing = 0;
                for (const auto& c : cellsOf(pa)) if (!cb.count(c)) ++missing;
                EXPECT_EQ(missing, 0u) << id << " seed " << seed << ": wood at age " << a << " not inside age " << bAge;
            }
        }
    }
}

// ---- phase-1b audit findings (red first, then fixed)

// A decay stage never adds a voxel, at ANY age (audit: apple age 2.4 -- the stump cut sat above the snap cut).
TEST(FloraModel, DecayIsSubtractiveAtEveryAge) {
    ASSERT_GE(table().all().size(), 29u) << "species table not loaded";
    for (const auto& s : table().all()) {
        for (double f : {0.002, 0.02, 0.15, 0.6}) {
            const double age = f * s.maxLifespanYr;
            auto prev = cellsOf(plant(s, age, 0, 7, std::max(0.6, 0.5 * (s.depthMinM + s.depthMaxM))));
            for (int k = 1; k <= 8; ++k) {
                const auto cur = cellsOf(plant(s, age, k, 7, std::max(0.6, 0.5 * (s.depthMinM + s.depthMaxM))));
                size_t added = 0;
                for (const auto& c : cur) if (!prev.count(c)) ++added;
                EXPECT_EQ(added, 0u) << s.id << " age " << age << " decay stage " << k;
                prev = cur;
            }
        }
    }
}

// Below the first stage boundary a plant is not drawn bigger than its modelled height (audit: a 1.5 m oak at age 0).
TEST(FloraModel, SeedlingsAreNotBiggerThanTheirHeight) {
    for (const char* id : {"oak", "spruce", "hazel", "redwood"}) {
        const FloraSpecies& s = sp(id);
        for (double a : {0.0, 0.1, 1.0, 0.5 * stageAges(s)[0]}) {
            const ForgedPlant p = plant(s, a);
            const double H = heightAt(s, a);
            const double hv = p.cells ? forgeStats(p).heightM : 0.0;
            EXPECT_LE(hv, H + 0.25) << id << " age " << a << ": " << hv << " m of voxels for H " << H;
        }
    }
}

// Any plant at least one voxel tall at its age generates (audit: barrel cactus empty at 2.6 yr).
TEST(FloraModel, EveryPlantAVoxelTallGenerates) {
    ASSERT_GE(table().all().size(), 29u) << "species table not loaded";
    for (const auto& s : table().all())
        for (double f : {0.02, 0.05, 0.15}) {
            const double age = f * s.maxLifespanYr;
            if (heightAt(s, age) < 0.125) continue;
            const double depth = s.form == GrowthForm::Aquatic ? std::max(0.6, 0.5 * (s.depthMinM + s.depthMaxM)) : 0;
            EXPECT_GT(plant(s, age, 0, 7, depth).cells, 0u) << s.id << " age " << age << " H " << heightAt(s, age);
        }
}

// Generations at very large T (audit: a 2,000,000-generation cap returned generation 0, gone, at T = 1e5).
TEST(FloraModel, GenerationsAtLargeTime) {
    const FloraSpecies& f = sp("fly_agaric");
    PlantClock c;
    c.cellSeed = 99;
    for (double T : {1e3, 1e5, 1e6}) {
        const auto t0 = std::chrono::steady_clock::now();
        const PlantLife q = plantLifeAt(f, c, T);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        EXPECT_GT(q.generation, 1000) << T;
        EXPECT_LE(q.bornT, T) << T;
        EXPECT_LT(ms, 5.0) << "T " << T << " took " << ms << " ms";
    }
}

// The recurrence, checked as an oracle: generation k+1 is born exactly when generation k is gone.
TEST(FloraModel, GenerationRecurrenceOracle) {
    for (const char* id : {"fly_agaric", "foxglove", "cattail", "oak"}) {
        const FloraSpecies& s = sp(id);
        for (uint64_t cell : {1ull, 2ull, 777ull}) {
            PlantClock c;
            c.cellSeed = cell;
            c.age0 = 0.3 * s.maxLifespanYr;
            PlantLife prev = plantLifeAt(s, c, 0);
            const double horizon = 6.0 * (s.maxLifespanYr + decayDurationOf(s, s.maxLifespanYr));
            const double dt = horizon / 4000.0;
            for (double T = dt; T < horizon; T += dt) {
                const PlantLife q = plantLifeAt(s, c, T);
                if (q.generation != prev.generation) {
                    ASSERT_EQ(q.generation, prev.generation + 1) << id;
                    const double deathT = prev.bornT + prev.lifespan / c.rate;
                    const double goneT = deathT + decayDurationOf(s, prev.lifespan);
                    EXPECT_GE(prev.lifespan, s.jitterLo * s.maxLifespanYr - 1e-9) << id;
                    EXPECT_LE(prev.lifespan, s.jitterHi * s.maxLifespanYr + 1e-9) << id;
                    EXPECT_NEAR(q.bornT, goneT, 1e-6 * std::max(1.0, goneT)) << id << " cell " << cell;
                    EXPECT_EQ(q.seed, floraHash(cell, uint64_t(q.generation))) << id;
                }
                prev = q;
            }
        }
    }
}

// A plant whose clock starts after T does not exist yet (audit: Alive at age 0 before its birth).
TEST(FloraModel, UnbornBeforeItsBirth) {
    PlantClock c;
    c.cellSeed = 5;
    c.age0 = 0;
    c.g0 = 100;
    const PlantLife q = plantLifeAt(sp("oak"), c, 50);
    EXPECT_STREQ(lifeStateName(q.state), "unborn");
}

// Aquatic plants refuse water outside their depth band, and need water at all (audit: kelp on dry ground,
// a water lily with a 15 m stem, a cattail drowned at 8.8 m).
TEST(FloraModel, AquaticDepthBand) {
    EXPECT_EQ(plant(sp("giant_kelp"), 1.0, 0, 7, 0.0).cells, 0u);
    EXPECT_EQ(plant(sp("pondweed"), 1.0, 0, 7, 0.0).cells, 0u);
    EXPECT_EQ(plant(sp("water_lily"), 10.0, 0, 7, 15.0).cells, 0u);
    EXPECT_EQ(plant(sp("cattail"), 1.0, 0, 7, 8.8).cells, 0u);
    EXPECT_GT(plant(sp("cattail"), 1.0, 0, 7, 0.5).cells, 0u);
    EXPECT_GT(plant(sp("giant_kelp"), 1.0, 0, 7, 12.0).cells, 0u);
}

// Self-pruning reaches every fork off the main axis below the prune height, including former leader branches
// (audit: 2-9 trunk-flagged forks below 0.9 pruneY at the last stage, never pruned).
TEST(FloraModel, NoForksBelowThePruneHeight) {
    for (const char* id : {"oak", "acacia", "kapok", "maple", "willow", "redwood"})
        for (uint64_t seed : {7ull, 11ull, 12345ull}) {
            const FloraSpecies& s = sp(id);
            const auto sk = plantSkeleton(s, seed);
            // the plan's rule (§2.1.4): limbs ATTACHED TO THE AXIS below the crown base are dead. At the last step the
            // axis flags are current: count axis nodes below the prune height with a live non-axis child.
            const size_t st = 19;
            const double t = sk->stageAges[st];
            const double py = sk->pruneY[st];
            // the axis computed HERE, independently of the generator's flags: from the root, the live child whose
            // subtree reaches highest
            const auto& N = sk->nodes;
            std::vector<double> reach(N.size(), -1e300);
            for (size_t k = N.size(); k-- > 0;) {
                if (!sk->aliveAt(k, t) || N[k].root) continue;
                reach[k] = std::max(reach[k], N[k].pos.y);
                if (N[k].parent >= 0) reach[size_t(N[k].parent)] = std::max(reach[size_t(N[k].parent)], reach[k]);
            }
            std::vector<char> onAxis(N.size(), 0);
            for (int cur = 0;;) {
                onAxis[size_t(cur)] = 1;
                int best = -1;
                for (int c : N[size_t(cur)].children)
                    if (sk->aliveAt(size_t(c), t) && !N[size_t(c)].root && (best < 0 || reach[size_t(c)] > reach[size_t(best)])) best = c;
                if (best < 0) break;
                cur = best;
            }
            int forks = 0;
            for (size_t i = 0; i < N.size(); ++i) {
                if (!onAxis[i] || N[i].pos.y >= py) continue;
                for (int c : N[i].children)
                    if (sk->aliveAt(size_t(c), t) && !N[size_t(c)].root && !onAxis[size_t(c)]) ++forks;
            }
            EXPECT_EQ(forks, 0) << id << " seed " << seed << ": live limbs on the axis below the prune height " << py;
        }
}

// Independent LINEAR stepping of the generation recurrence (the documented rule: generation k >= 1 draws its lifespan
// from hash(cell, 1 + (k - 1) mod 64); its shape seed is hash(cell, k)); compared with plantLifeAt, deep enough to cross
// the closed-form cycle skips, with and without a kill ahead (re-audit defect A: a kill ahead disabled the skip and
// the 1e8 guard returned "gone, generation 0").
namespace {
struct LinearLife { int64_t gen; double born; bool dead; };
LinearLife linearLife(const FloraSpecies& s, const PlantClock& c, double T) {
    double born = c.g0 - c.age0 / c.rate;
    for (int64_t k = 0;; ++k) {
        const uint64_t ls = k == 0 ? floraHash(c.cellSeed, 0) : floraHash(c.cellSeed, uint64_t(1 + (k - 1) % 64));
        const double life = lifespanOf(s, ls);
        double deathT = born + life / c.rate;
        if (c.killed && c.tDeath >= born && c.tDeath < deathT) deathT = c.tDeath;
        const double deathAge = (deathT - born) * c.rate;
        const double goneT = deathT + decayDurationOf(s, deathAge);
        if (T < goneT) return {k, born, T >= deathT};
        born = goneT;
    }
}
}  // namespace

TEST(FloraModel, GenerationSkipEqualsLinearStepping) {
    const FloraSpecies& f = sp("fly_agaric");
    for (bool killAhead : {false, true}) {
        PlantClock c;
        c.cellSeed = 99;
        c.killed = killAhead;
        c.tDeath = 40.0;   // ahead of every T below (~23 generations a year: thousands of generations, many skips)
        for (double T : {0.5, 3.7, 12.25, 19.9, 33.3, 39.0}) {
            const PlantLife q = plantLifeAt(f, c, T);
            const LinearLife l = linearLife(f, c, T);
            EXPECT_EQ(q.generation, l.gen) << "T " << T << " killAhead " << killAhead;
            EXPECT_NEAR(q.bornT, l.born, 1e-9 * std::max(1.0, T)) << T;
            EXPECT_EQ(q.state == LifeState::Dead || q.state == LifeState::Gone, l.dead) << T;
            EXPECT_EQ(q.seed, floraHash(c.cellSeed, uint64_t(q.generation)));
        }
    }
    // the audit's case: a kill far ahead must not stop the skipping
    PlantClock c;
    c.cellSeed = 99;
    c.killed = true;
    c.tDeath = 1e7;
    const auto t0 = std::chrono::steady_clock::now();
    const PlantLife q = plantLifeAt(f, c, 6e6);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    EXPECT_GT(q.generation, 1000);
    EXPECT_NE(q.state, LifeState::Gone);
    EXPECT_LT(ms, 5.0);
}

// Across the seedling -> skeleton switch the wood is nested and the plant does not shrink (re-audit defect B: oak
// 1.88 -> 1.50 m, the seedling stem not inside the skeleton's).
TEST(FloraModel, SeedlingToSkeletonIsContinuous) {
    for (const char* id : {"oak", "maple", "birch", "spruce", "scots_pine", "hazel"})
        for (uint64_t seed : {7ull, 8ull}) {
            const FloraSpecies& s = sp(id);
            const auto ages = stageAges(s);
            size_t first = 0;   // the first skeleton stage drawn as a skeleton (>= 1.5 m)
            while (first + 1 < ages.size() && heightAt(s, ages[first]) < 1.5) ++first;
            const double tSwitch = ages[first];
            const ForgedPlant before = plant(s, tSwitch * 0.999, 0, seed), after = plant(s, tSwitch * 1.001, 0, seed);
            ASSERT_GT(before.cells, 0u) << id;
            ASSERT_GT(after.cells, 0u) << id;
            EXPECT_GE(forgeStats(after).heightM + 1e-9, forgeStats(before).heightM) << id << " seed " << seed;
            auto wood = [](const ForgedPlant& p) {
                std::set<std::tuple<int, int, int>> w;
                for (int x = 0; x < p.dim.x; ++x)
                    for (int y = 0; y < p.dim.y; ++y)
                        for (int z = 0; z < p.dim.z; ++z) {
                            const uint8_t m = p.mat[p.idx({x, y, z})];
                            // wood = log or twig (phase 2b: thin limbs are twig, still wood)
                            if (m && (p.palette[m].rfind("Log", 0) == 0 || p.palette[m].rfind("Twig", 0) == 0))
                                w.insert({x + p.origin.x, y + p.origin.y, z + p.origin.z});
                        }
                return w;
            };
            const auto wa = wood(after);
            size_t missing = 0;
            for (const auto& c : wood(before)) if (!wa.count(c)) ++missing;
            EXPECT_EQ(missing, 0u) << id << " seed " << seed << ": seedling wood not inside the first skeleton stage";
        }
}

// A dead seedling also snaps and shortens to a stump (re-audit C).
TEST(FloraModel, DeadSeedlingSnapsAndStumps) {
    const FloraSpecies& s = sp("oak");
    const double a = 0.8 * stageAges(s)[0];
    const double h0 = forgeStats(plant(s, a, 5)).heightM;
    const double h6 = forgeStats(plant(s, a, 6)).heightM;
    const double h7 = forgeStats(plant(s, a, 7)).heightM;
    EXPECT_LT(h6, h0);
    EXPECT_LE(h7, h6);
}

// No live node hangs off dead wood, at any stage (red: acacia seed 5 -- the pre-grown bole fell off the recomputed
// axis, was pruned, and kept growing from its dead tip; the pipe scale then exploded to a 9,716 m branch radius).
TEST(FloraModel, NoLiveNodeHasADeadParent) {
    for (const auto& s : table().all()) {
        if (s.form != GrowthForm::Tree && s.form != GrowthForm::Shrub) continue;
        for (uint64_t seed = 1; seed <= 12; ++seed) {
            const auto sk = plantSkeleton(s, seed);
            for (size_t st = 0; st < sk->stageAges.size(); ++st) {
                const double t = sk->stageAges[st];
                int orphans = 0;
                float rmax = 0;
                for (size_t i = 0; i < sk->nodes.size(); ++i) {
                    if (!sk->aliveAt(i, t)) continue;
                    const int p = sk->nodes[i].parent;
                    if (p >= 0 && !sk->aliveAt(size_t(p), t)) ++orphans;
                    rmax = std::max(rmax, sk->radius[st][i]);
                }
                EXPECT_EQ(orphans, 0) << s.id << " seed " << seed << " stage " << st;
                EXPECT_LT(rmax, 0.5f * heightAt(s, sk->stageAges.back()) + 1.0f) << s.id << " seed " << seed << " stage " << st;
            }
        }
    }
}

// docs/TreeSystemPlan.md §3.10 (phase 2b): limbs drawn thinner than 0.1 m are TWIG (passable: a character walks through
// a crown's outer twigs, a body does not snag on them), drawn with the bark's texture; trunks and limbs stay solid log.
// A twig never overwrites log: every cell any thick limb covers stays log (no holes at junctions).
TEST(FloraModel, ThinLimbsAreTwigThickWoodStaysLog) {
    for (const char* id : {"oak", "birch", "scots_pine"}) {
        const FloraSpecies* s = table().find(id);
        ASSERT_NE(s, nullptr);
        PlantRequest r;
        r.species = s;
        r.seed = 3;
        r.age = 0.5 * s->maxLifespanYr;
        const ForgedPlant p = floraPlant(r);
        size_t twig = 0, log = 0;
        for (size_t i = 0; i < p.mat.size(); ++i) {
            if (!p.mat[i]) continue;
            const std::string& n = p.palette[p.mat[i]];
            twig += n.rfind("Twig", 0) == 0;
            log += n.rfind("Twig", 0) != 0 && (n.find("Log") != std::string::npos || n == "enchanted_bark");
        }
        std::printf("[twig] %s: %zu twig cells, %zu log cells\n", id, twig, log);
        EXPECT_GT(twig, 0u) << id << ": no twig at all";
        EXPECT_GT(log, twig / 50) << id << ": the trunk must stay log";
        // the trunk base (stem cell, y = 0 row at the origin) is log
        const glm::ivec3 stem = -p.origin;
        ASSERT_TRUE(stem.x >= 0 && stem.y >= 0 && stem.z >= 0 && stem.x < p.dim.x && stem.z < p.dim.z);
        const uint8_t m = p.mat[p.idx(stem)];
        ASSERT_NE(m, 0);
        EXPECT_EQ(p.palette[m].rfind("Twig", 0), std::string::npos) << id << ": the stem base drew as twig";
    }
}
