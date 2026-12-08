// docs/TreeSystemPlan.md §4 / §6 row 3 (phase 3.5): API echo tests -- every flora endpoint called through the one
// host-independent entry point (floraApi), its response checked AND its effect read back (state / the plan).

#include <gtest/gtest.h>

#include <map>
#include <tuple>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <string>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraApi.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;
using json = nlohmann::json;

namespace {
std::string repoRootA() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
struct ApiWorld {
    WorldGenerator gen{WorldGenerator::GenerationType::Perlin, 7u};
    FloraRecordIndex records;
    FloraGrowthClock growth;
    WorldRecipe recipe;
    FloraApiContext c;
    int saved = 0, recipeSaves = 0;
    ApiWorld() {
        gen.loadBiomes(repoRootA() + "/resources/biomes.json");
        recipe = WorldRecipe::fromJson(gen.makeRecipe().toJson());
        gen.applyRecipe(recipe);
        c.gen = &gen; c.records = &records; c.growth = &growth; c.recipe = &recipe;
        c.saveRecord = [this](const FloraRecord&) { ++saved; };
        c.saveRecipe = [this](const WorldRecipe&) { ++recipeSaves; };
    }
    json call(const std::string& a, const json& p) { return floraApi(c, a, p); }
    /// a live tree of the plan near (8200, 120)
    WorldGenerator::FloraPlacement tree() {
        for (const auto& p : gen.planFlora(8180, 100, 8240, 160, 0)) {
            const FloraSpecies* s = gen.floraSpecies()->find(p.species);
            PlantLife l;
            if (p.forge && s && s->form == GrowthForm::Tree && gen.floraLifeOf(p, l) && l.state == LifeState::Alive) return p;
        }
        return {};
    }
};
}  // namespace

TEST(FloraApi, PreviewEchoesThePlant) {
    ApiWorld w;
    const json a = w.call("preview", {{"species", "oak"}, {"age", 50}, {"seed", 4}});
    ASSERT_FALSE(a.contains("error")) << a.dump();
    EXPECT_EQ(a["life_state"], "alive");
    EXPECT_GT(a["height_m"].get<double>(), 2.0);
    EXPECT_GT(a["voxels"].get<size_t>(), 100u);
    EXPECT_GT(a["trunk_diameter_m"].get<double>(), 0.0);
    EXPECT_EQ(a["generator_version"], kFloraGeneratorVersion);
    const json d = w.call("preview", {{"species", "oak"}, {"age", 50}, {"seed", 4}, {"state", "dead"}, {"years_dead", 5}});   // oak snags fall in ~30 y
    EXPECT_EQ(d["life_state"], "dead");
    EXPECT_GT(d["decay_stage"].get<int>(), 0);
    EXPECT_TRUE(w.call("preview", {{"species", "unicorn"}}).contains("error"));
    EXPECT_TRUE(w.call("frobnicate", json::object()).contains("error"));
}

TEST(FloraApi, StateDamageAndPlantEditEchoAndTakeEffect) {
    ApiWorld w;
    const auto p = w.tree();
    ASSERT_FALSE(p.species.empty());
    const json at = {{"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}};
    json s = w.call("state", at);
    ASSERT_FALSE(s.contains("error")) << s.dump();
    EXPECT_EQ(s["species"], p.species);
    EXPECT_EQ(s["recorded"], false);
    EXPECT_EQ(s["life_state"], "alive");
    // set_age on a healthy plant: the age holds from now
    json e = w.call("plant", {{"x", at["x"]}, {"z", at["z"]}, {"set_age", 12.5}, {"rate", 250}});
    ASSERT_FALSE(e.contains("error")) << e.dump();
    EXPECT_DOUBLE_EQ(e["record"]["age0"].get<double>(), 12.5);
    EXPECT_DOUBLE_EQ(e["record"]["rate"].get<double>(), 100.0) << "rate clamped to [0, 100]";
    EXPECT_NEAR(w.call("state", at)["age"].get<double>(), 12.5, 1e-6);
    // damage: a notch below the kill fraction stunts; then set_age is refused
    json d = w.call("damage", {{"x", at["x"]}, {"z", at["z"]}, {"kind", "notch"}, {"notch_fraction", 0.1}, {"height", 1.0}});
    ASSERT_FALSE(d.contains("error")) << d.dump();
    EXPECT_EQ(d["state_before"], "alive");
    EXPECT_EQ(d["state_after"], "stunted");
    EXPECT_TRUE(w.call("plant", {{"x", at["x"]}, {"z", at["z"]}, {"set_age", 40}}).contains("error"));
    // kill: the state reads dead
    d = w.call("damage", {{"x", at["x"]}, {"z", at["z"]}, {"kind", "kill"}, {"cause", "spell"}});
    EXPECT_EQ(d["state_after"], "dead");
    s = w.call("state", at);
    EXPECT_EQ(s["life_state"], "dead");
    EXPECT_EQ(s["cause"], "spell");
    EXPECT_EQ(s["recorded"], true);
    EXPECT_GE(w.saved, 3);
    EXPECT_TRUE(w.call("damage", {{"x", at["x"]}, {"z", at["z"]}, {"kind", "melt"}}).contains("error"));
    EXPECT_TRUE(w.call("state", {{"x", -99999}, {"z", -99999}}).contains("error"));
}

TEST(FloraApi, GrowthPlaceAndStandAgeEchoAndTakeEffect) {
    ApiWorld w;
    // growth: a global advance moves G; a regional advance records tOffset on the plants in the rectangle
    json g = w.call("growth", {{"mode", "scripted"}, {"advance_years", 10}});
    ASSERT_FALSE(g.contains("error")) << g.dump();
    EXPECT_EQ(g["mode"], "scripted");
    EXPECT_DOUBLE_EQ(g["G"].get<double>(), 10.0);
    EXPECT_DOUBLE_EQ(w.gen.floraGrowthG(), 10.0);
    EXPECT_DOUBLE_EQ(w.call("growth", {{"advance_years", -5}})["G"].get<double>(), 10.0) << "negative advances clamp to 0";
    g = w.call("growth", {{"advance_years", 7}, {"x0", 8180}, {"z0", 100}, {"x1", 8240}, {"z1", 160}});
    EXPECT_GT(g["plants_advanced"].get<size_t>(), 0u);
    const auto p = w.tree();
    ASSERT_FALSE(p.species.empty());
    EXPECT_DOUBLE_EQ(w.call("state", {{"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}})["tOffset"].get<double>(), 7.0);
    EXPECT_TRUE(w.call("growth", {{"mode", "sometimes"}}).contains("error"));
    // place_plant: refused on top of an existing tree (names it), accepted with force, then it is in the plan
    json r = w.call("place_plant", {{"species", "birch"}, {"age", 20}, {"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}});
    ASSERT_TRUE(r.contains("error"));
    EXPECT_EQ(r["blocking"]["x"], p.worldX);
    r = w.call("place_plant", {{"species", "birch"}, {"age", 20}, {"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}, {"force", true}});
    ASSERT_FALSE(r.contains("error")) << r.dump();
    bool inPlan = false;
    for (const auto& q : w.gen.planFlora(p.worldX - 1, p.worldZ - 1, p.worldX + 1, p.worldZ + 1, 0))
        inPlan |= q.placed && q.species == "birch";
    EXPECT_TRUE(inPlan);
    // stand_age: implicit plants in the rectangle re-derive age0 inside the range
    json sa = w.call("stand_age", {{"x0", 8000}, {"z0", 0}, {"x1", 8100}, {"z1", 100}, {"age_min", 3}, {"age_max", 6}});
    ASSERT_FALSE(sa.contains("error")) << sa.dump();
    EXPECT_GT(sa["plants_changed"].get<size_t>(), 0u);
    for (const auto& q : w.gen.planFlora(8000, 0, 8100, 100, 0)) {
        if (!q.forge || q.placed) continue;
        PlantLife l;
        if (!w.gen.floraLifeOf(q, l) || l.state == LifeState::Dead || l.state == LifeState::Gone) continue;   // dead items keep their dead age
        // the painted range, clamped to the species' maxLifespan (a biennial herb stays <= 2 years)
        const float mx = float(w.gen.floraSpecies()->find(q.species)->maxLifespanYr);
        EXPECT_GE(q.age0, std::min(3.0f, mx) - 1e-4f) << q.species;
        EXPECT_LE(q.age0, std::min(6.0f, mx) + 1e-4f) << q.species;
    }
    EXPECT_EQ(w.recipe.floraStandAgeOverrides.size(), 1u);
    EXPECT_GE(w.recipeSaves, 1);
    EXPECT_EQ(WorldRecipe::fromJson(w.recipe.toJson()).floraStandAgeOverrides.size(), 1u) << "the override round-trips";
    std::printf("[api] G %.1f, regional %zu plants, stand_age changed %zu\n", w.gen.floraGrowthG(),
                g["plants_advanced"].get<size_t>(), sa["plants_changed"].get<size_t>());
}

// §3.2 (phase 3.4b): a structure build removes plants through their RECORDS -- every plant whose crown intersects the
// lot is recorded felled (cut at the ground) with noRegrow; regenerating the region leaves no plant matter standing
// over the lot, and a plant far outside is untouched.
#include "core/voxfound/StorageLab.h"
#include "core/voxfound/Collides.h"
#include "core/MaterialRegistry.h"
TEST(FloraApi, ClearLotFellsTheLotsPlantsWithNoRegrow) {
    ApiWorld w;
    ASSERT_TRUE(Core::MaterialRegistry::instance().loadFromJson(repoRootA() + "/resources/materials.json"));
    const auto p = w.tree();
    ASSERT_FALSE(p.species.empty());
    const int x0 = p.worldX - 3, z0 = p.worldZ - 3, x1 = p.worldX + 3, z1 = p.worldZ + 3;
    const json r = w.call("clear_lot", {{"x0", x0}, {"z0", z0}, {"x1", x1}, {"z1", z1}, {"cause", "structure"}});
    ASSERT_FALSE(r.contains("error")) << r.dump();
    EXPECT_GE(r["plants_felled"].get<size_t>(), 1u);
    const json s = w.call("state", {{"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}});
    EXPECT_EQ(s["felled"], true);
    EXPECT_EQ(s["noRegrow"], true);
    EXPECT_EQ(s["cause"], "structure");
    // the region regenerated: no tree matter above 0.5 m over the lot
    const std::string dir = repoRootA() + "/resources/templates_g8/nature";
    const int cy = int(std::floor(w.gen.sampleSurface(p.worldX, p.worldZ).bedHeight / kChunkM));
    std::vector<std::string> names;
    const glm::ivec3 ch(p.worldX >= 0 ? p.worldX / kChunkM : -((-p.worldX + kChunkM - 1) / kChunkM), cy,
                        p.worldZ >= 0 ? p.worldZ / kChunkM : -((-p.worldZ + kChunkM - 1) / kChunkM));
    const BlockStore base = generateChunkBase(w.gen, ch, &dir, names);
    const int ground = floraStemGroundVoxelY(w.gen, p.worldX, p.worldZ);
    size_t standing = 0;
    for (int x = x0 * 8; x <= x1 * 8 + 7; ++x)
        for (int z = z0 * 8; z <= z1 * 8 + 7; ++z)
            for (int y = ground + 4; y < ground + 256; ++y) {
                const glm::ivec3 local = glm::ivec3(x, y, z) - ch * (kChunkM * kVoxelsPerM);
                if (!base.in(local)) continue;
                if (isTreeMatter(names[base.at(local)])) {
                    if (standing < 6) {   // where the remaining plant matter is, and the plant the API finds there
                        const json st = w.call("state", {{"x", x / 8.0}, {"z", z / 8.0}});
                        std::printf("[clear_lot] left: %s at voxel (%d,%d,%d) -> plant %s\n", names[base.at(local)].c_str(), x, y, z,
                                    st.dump().substr(0, 160).c_str());
                    }
                    ++standing;
                }
            }
    std::printf("[clear_lot] %zu plants felled; tree matter left above 0.5 m over the lot: %zu voxels\n",
                r["plants_felled"].get<size_t>(), standing);
    EXPECT_EQ(standing, 0u);
}

// audit 3 #4 / #5 / place overwrite: pin and rate act from now; set_age never revives a dead plant; a placed plant is
// never silently replaced.
TEST(FloraApi, PinActsFromNowSetAgeNeverRevivesAndPlacedPlantsAreNotOverwritten) {
    ApiWorld w;
    w.call("growth", {{"advance_years", 40}});
    // a tree still ALIVE at G = 40 (a pin acts on a living plant; a dead one is refused below)
    WorldGenerator::FloraPlacement p;
    for (const auto& q : w.gen.planFlora(8180, 100, 8240, 160, 0)) {
        const FloraSpecies* s = w.gen.floraSpecies()->find(q.species);
        PlantLife l;
        if (q.forge && s && s->form == GrowthForm::Tree && w.gen.floraLifeOf(q, l) && l.state == LifeState::Alive) { p = q; break; }
    }
    ASSERT_FALSE(p.species.empty());
    const json at = {{"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}};
    const double ageAt40 = w.call("state", at)["age"].get<double>();
    w.call("plant", {{"x", at["x"]}, {"z", at["z"]}, {"pinned", true}});
    EXPECT_NEAR(w.call("state", at)["age"].get<double>(), ageAt40, 1e-6) << "pinning keeps the age it has NOW";
    w.call("growth", {{"advance_years", 30}});
    EXPECT_NEAR(w.call("state", at)["age"].get<double>(), ageAt40, 1e-6) << "and holds it";
    // a naturally dead plant (no record): find one, set_age must be refused
    bool tested = false;
    for (const auto& q : w.gen.planFlora(7900, -200, 8500, 400, 0)) {
        PlantLife l;
        if (!q.forge || q.placed || !w.gen.floraLifeOf(q, l) || l.state != LifeState::Dead) continue;
        if (w.records.find(FloraRecordKey::generator(q.cellX, q.cellZ, q.layer))) continue;
        const json st = w.call("state", {{"x", q.worldX + 0.5}, {"z", q.worldZ + 0.5}});
        if (st.value("life_state", std::string()) != "dead" || st.value("x", 0) != q.worldX || st.value("z", 0) != q.worldZ) continue;
        const json r = w.call("plant", {{"x", q.worldX + 0.5}, {"z", q.worldZ + 0.5}, {"set_age", 5}});
        EXPECT_TRUE(r.contains("error")) << "set_age revived a dead " << q.species << ": " << r.dump().substr(0, 200);
        EXPECT_TRUE(w.call("plant", {{"x", q.worldX + 0.5}, {"z", q.worldZ + 0.5}, {"pinned", true}}).contains("error"))
            << "pinning a dead plant is refused";
        tested = true;
        break;
    }
    EXPECT_TRUE(tested) << "no naturally dead plant found to test";
    // place twice at one column: the second is refused without force
    json a = w.call("place_plant", {{"species", "birch"}, {"age", 10}, {"x", 8400.5}, {"z", 300.5}, {"force", true}});
    ASSERT_FALSE(a.contains("error")) << a.dump();
    json b = w.call("place_plant", {{"species", "oak"}, {"age", 50}, {"x", 8400.5}, {"z", 300.5}});
    EXPECT_TRUE(b.contains("error"));
    EXPECT_EQ(w.records.find(FloraRecordKey::placedAt(8400, 300))->species, "birch");
}

// §7.5 / Rig D: "a structure lot's felled tree never regrows". After clear_lot, 400 years later the lot's plant is
// still not alive in a later generation and no tree matter stands over the lot. CONTROL: a tree felled the ordinary
// way (regrowth allowed) at the same moment HAS regrown by then -- the test can see regrowth.
TEST(FloraApi, AStructureLotsFelledTreeNeverRegrows) {
    ApiWorld w;
    ASSERT_TRUE(Core::MaterialRegistry::instance().loadFromJson(repoRootA() + "/resources/materials.json"));
    std::vector<WorldGenerator::FloraPlacement> trees;
    for (const auto& p : w.gen.planFlora(8180, 100, 8300, 220, 0)) {
        const FloraSpecies* s = w.gen.floraSpecies()->find(p.species);
        PlantLife l;
        if (p.forge && s && s->form == GrowthForm::Tree && w.gen.floraLifeOf(p, l) && l.state == LifeState::Alive) {
            bool apart = true;   // 12 m from any chosen tree: the lot never covers the control
            for (const auto& q : trees) apart &= std::abs(q.worldX - p.worldX) > 12 || std::abs(q.worldZ - p.worldZ) > 12;
            if (apart) trees.push_back(p);
        }
        if (trees.size() == 2) break;
    }
    ASSERT_EQ(trees.size(), 2u);
    const auto& lot = trees[0];
    const auto& ctl = trees[1];
    const json c = w.call("clear_lot", {{"x0", lot.worldX - 1}, {"z0", lot.worldZ - 1}, {"x1", lot.worldX + 1},
                                        {"z1", lot.worldZ + 1}, {"cause", "structure"}});
    ASSERT_FALSE(c.contains("error")) << c.dump();
    const json f = w.call("damage", {{"x", ctl.worldX + 0.5}, {"z", ctl.worldZ + 0.5}, {"kind", "fell"}, {"height", 0.3}});
    ASSERT_FALSE(f.contains("error")) << f.dump();
    w.call("growth", {{"advance_years", 400}});
    w.gen.setFloraGrowthG(w.growth.G());
    const json a = w.call("state", {{"x", lot.worldX + 0.5}, {"z", lot.worldZ + 0.5}});
    const json b = w.call("state", {{"x", ctl.worldX + 0.5}, {"z", ctl.worldZ + 0.5}});
    // voxels (audit 7): tree matter above 0.5 m over the WHOLE lot and over the control's stem, every chunk the
    // columns cross (regenerated now)
    const std::string dir = repoRootA() + "/resources/templates_g8/nature";
    const int N = kChunkM * kVoxelsPerM;
    auto fdiv = [](int v, int d) { return v >= 0 ? v / d : -((-v + d - 1) / d); };
    std::map<std::tuple<int, int, int>, std::pair<BlockStore, std::vector<std::string>>> cache;
    auto matterOver = [&](int x0, int z0, int x1, int z1) {   // metres, inclusive
        size_t n = 0;
        for (int xm = x0; xm <= x1; ++xm)
            for (int zm = z0; zm <= z1; ++zm) {
                const int ground = floraStemGroundVoxelY(w.gen, xm, zm);
                for (int y = ground + 4; y < ground + 400; ++y)
                    for (int x = xm * 8; x < xm * 8 + 8; ++x)
                        for (int z = zm * 8; z < zm * 8 + 8; ++z) {
                            const glm::ivec3 ch(fdiv(x, N), fdiv(y, N), fdiv(z, N));
                            auto it = cache.find({ch.x, ch.y, ch.z});
                            if (it == cache.end()) {
                                std::vector<std::string> names;
                                BlockStore s = generateChunkBase(w.gen, ch, &dir, names);
                                it = cache.emplace(std::make_tuple(ch.x, ch.y, ch.z), std::make_pair(std::move(s), std::move(names))).first;
                            }
                            const glm::ivec3 l = glm::ivec3(x, y, z) - ch * N;
                            const auto& [s, names] = it->second;
                            if (s.in(l) && isTreeMatter(names[s.at(l)])) ++n;
                        }
            }
        return n;
    };
    const size_t standing = matterOver(lot.worldX - 1, lot.worldZ - 1, lot.worldX + 1, lot.worldZ + 1);
    const size_t controlStanding = matterOver(ctl.worldX, ctl.worldZ, ctl.worldX, ctl.worldZ);
    std::printf("[lot regrowth] +400 y: lot plant %s gen %d (noRegrow %d), tree matter over the 3 x 3 m lot %zu; CONTROL "
                "(an ordinary fell): %s gen %d, tree matter over its stem %zu\n", a.value("life_state", std::string("?")).c_str(),
                a.value("generation", -1), int(a.value("noRegrow", false)), standing,
                b.value("life_state", std::string("?")).c_str(), b.value("generation", -1), controlStanding);
    EXPECT_TRUE(a.value("noRegrow", false));
    EXPECT_FALSE(a.value("life_state", std::string()) == "alive" && a.value("generation", 0) > 0) << "the lot's tree never regrows";
    EXPECT_EQ(standing, 0u);
    EXPECT_GT(b.value("generation", 0), 0) << "control: an ordinary fell regrows within 400 y";
    EXPECT_GT(controlStanding, 0u) << "control: the regrown plant stands (the voxel scan can see plant matter)";
}

// LIVE S3 (2026-12-07) reproduced: a structure built at (8144, 128) [16 x 7] in a stand forced to 400 y left a HAZEL
// with its stem inside the lot alive, not felled, no noRegrow (it regrew into the house). After clear_lot over the
// same lot, EVERY planned plant with a stem in the lot must be felled with noRegrow.
TEST(FloraApi, ClearLotFellsEveryPlantRootedInTheLotOfAnOldStand) {
    ApiWorld w;
    ASSERT_TRUE(Core::MaterialRegistry::instance().loadFromJson(repoRootA() + "/resources/materials.json"));
    const json sa = w.call("stand_age", {{"x0", 8140}, {"z0", 124}, {"x1", 8164}, {"z1", 142}, {"age_min", 400}, {"age_max", 400}});
    ASSERT_FALSE(sa.contains("error")) << sa.dump();
    const int x0 = 8144, z0 = 128, x1 = 8159, z1 = 134;
    // the plants rooted in the lot BEFORE the clear (a felled plant no longer counts as live afterwards)
    std::vector<WorldGenerator::FloraPlacement> lot;
    for (const auto& p : w.gen.planFlora(x0, z0, x1, z1, 0)) {
        if (!p.forge) continue;
        PlantLife l;
        if (w.gen.floraLifeOf(p, l) && l.state != LifeState::Gone && l.state != LifeState::Unborn) lot.push_back(p);
    }
    const json c = w.call("clear_lot", {{"x0", x0}, {"z0", z0}, {"x1", x1}, {"z1", z1}, {"cause", "structure"}});
    ASSERT_FALSE(c.contains("error")) << c.dump();
    size_t rooted = lot.size(), missed = 0;
    std::string misses;
    for (const auto& p : lot) {
        const json s = w.call("state", {{"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}});
        if (!(s.value("felled", false) && s.value("noRegrow", false))) {
            ++missed;
            misses += p.species + "@" + std::to_string(p.worldX) + "," + std::to_string(p.worldZ) + " layer " +
                      std::to_string(p.layer) + " -> " + s.dump().substr(0, 200) + "; ";
        }
    }
    // the live hazel's spot (8146, 134): every placement within 2 m, its life and its state after the clear
    for (const auto& p : w.gen.planFlora(8144, 132, 8148, 136, 0)) {
        PlantLife l;
        const bool ok = w.gen.floraLifeOf(p, l);
        const json s = w.call("state", {{"x", p.worldX + 0.5}, {"z", p.worldZ + 0.5}});
        std::printf("[clear_lot old stand] at (%d, %d) %s layer %d placed %d: life %s gen %d age %.1f; after the clear: "
                    "felled %d noRegrow %d\n", p.worldX, p.worldZ, p.species.c_str(), p.layer, int(p.placed),
                    ok ? lifeStateName(l.state) : "?", l.generation, l.age, int(s.value("felled", false)),
                    int(s.value("noRegrow", false)));
    }
    std::printf("[clear_lot old stand] %zu plants felled by the call; %zu live plants rooted in the lot, %zu not felled: %s\n",
                c.value("plants_felled", size_t(0)), rooted, missed, misses.c_str());
    EXPECT_GT(rooted, 0u);
    EXPECT_EQ(missed, 0u) << "every plant rooted in the lot is felled with noRegrow";
}

// Phase 5 (editor UI): the panel's species list comes from the API -- every species in the world's table, with its
// form and lifespan (the age slider's range), in table order. RED before the action existed ("unknown flora action").
TEST(FloraApi, SpeciesListsEveryTableEntryWithFormAndLifespan) {
    ApiWorld w;
    const json r = w.call("species", json::object());
    ASSERT_FALSE(r.contains("error")) << r.dump().substr(0, 200);
    ASSERT_TRUE(r.contains("species") && r["species"].is_array());
    const auto& all = w.gen.floraSpecies()->all();
    ASSERT_EQ(r["species"].size(), all.size());
    for (size_t i = 0; i < all.size(); ++i) {
        const json& s = r["species"][i];
        EXPECT_EQ(s.value("id", std::string()), all[i].id);
        EXPECT_EQ(s.value("form", std::string()), std::string(growthFormName(all[i].form)));
        EXPECT_DOUBLE_EQ(s.value("max_lifespan_yr", -1.0), all[i].maxLifespanYr);
    }
}
