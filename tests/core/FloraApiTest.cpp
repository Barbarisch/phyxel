// docs/TreeSystemPlan.md §4 / §6 row 3 (phase 3.5): API echo tests -- every flora endpoint called through the one
// host-independent entry point (floraApi), its response checked AND its effect read back (state / the plan).

#include <gtest/gtest.h>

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
