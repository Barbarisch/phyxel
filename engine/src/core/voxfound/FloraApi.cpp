// docs/TreeSystemPlan.md §4 (phase 3.5) -- see FloraApi.h.
#include "core/voxfound/FloraApi.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>

#include "core/WorldGenerator.h"
#include "core/voxfound/FloraDamage.h"
#include "core/voxfound/FloraForge.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"
#include "core/voxfound/FloraRequest.h"

namespace Phyxel::Core::VoxFound {
namespace {

using json = nlohmann::json;
constexpr double kFindRadiusM = 2.0;   // a plant "at (x, z)": the nearest stem within 2 m (ART-DIRECTION: a picking slop)

json refuse(const std::string& why) { return {{"error", why}}; }

/// `woody`: only trees / shrubs / palms / succulents (a chop's plant, audit 3 #6); `radius`: the search radius (m)
std::optional<WorldGenerator::FloraPlacement> plantAt(WorldGenerator& gen, double x, double z, bool woody = false,
                                                      double radius = kFindRadiusM) {
    const int ix = int(std::floor(x)), iz = int(std::floor(z));
    const int win = int(std::ceil(radius)) + 2;
    std::optional<WorldGenerator::FloraPlacement> best;
    double bd = radius * radius;
    for (const auto& p : gen.planFlora(ix - win, iz - win, ix + win, iz + win, 0)) {
        if (!p.forge) continue;
        if (woody) {
            const FloraSpecies* s = gen.floraSpecies()->find(p.species);
            if (!s || s->form == GrowthForm::Herb || s->form == GrowthForm::Fungus || s->form == GrowthForm::Aquatic) continue;
        }
        const double dx = p.worldX + 0.5 - x, dz = p.worldZ + 0.5 - z, d = dx * dx + dz * dz;
        if (d <= bd) { bd = d; best = p; }
    }
    return best;
}

FloraRecordKey keyOf(const WorldGenerator::FloraPlacement& p) {
    return p.placed ? FloraRecordKey::placedAt(p.worldX, p.worldZ) : FloraRecordKey::generator(p.cellX, p.cellZ, p.layer);
}

/// the plant's record, or the record it WOULD have (implicit: everything from the plan)
FloraRecord recordFor(const FloraApiContext& c, const WorldGenerator::FloraPlacement& p) {
    if (const FloraRecord* r = c.records->find(keyOf(p))) return *r;
    FloraRecord r;
    r.key = keyOf(p);
    r.worldX = p.worldX;
    r.worldZ = p.worldZ;
    r.species = p.species;
    r.seed = p.cellSeed;
    r.age0 = p.age0;
    r.placed = p.placed;
    r.leafMat = p.leafMat;
    r.layer = p.layer;
    return r;
}

void publish(FloraApiContext& c) {
    c.gen->setFloraRecords(std::make_shared<const FloraRecordIndex>(*c.records));
    if (c.recordsChanged) c.recordsChanged();
}

void store(FloraApiContext& c, const FloraRecord& r) {
    c.records->upsert(r);
    if (c.saveRecord) c.saveRecord(r);
}

json recordJson(const FloraRecord& r) { return r.toJson(); }

json stateOf(FloraApiContext& c, const WorldGenerator::FloraPlacement& p) {
    const FloraSpecies* sp = c.gen->floraSpecies()->find(p.species);
    const FloraRecord rec = recordFor(c, p);
    PlantLife life;
    c.gen->floraLifeOf(p, life);
    const double T = c.gen->floraGrowthG() + rec.tOffset;
    return {{"x", p.worldX}, {"z", p.worldZ}, {"form", sp ? growthFormName(sp->form) : "?"}, {"species", p.species},
            {"seed", std::to_string(rec.seed)}, {"generation", life.generation}, {"age0", rec.age0}, {"g0", rec.g0},
            {"rate", rec.pinned ? 0.0 : rec.rate}, {"pinned", rec.pinned}, {"tOffset", rec.tOffset}, {"T", T},
            {"age", life.age}, {"stage", life.stage}, {"life_state", lifeStateName(life.state)},
            {"decay_stage", life.decayStage}, {"cause", rec.deathCause}, {"felled", rec.felled},
            {"cut_height", rec.cutHeight}, {"severed", rec.severed.size()},
            {"stunted_stage", rec.state == "stunted" ? json(rec.stuntedAge) : json(nullptr)},
            {"noRegrow", rec.noRegrow}, {"recorded", c.records->find(keyOf(p)) != nullptr}, {"placed", p.placed},
            {"layer", p.layer}};
}

json preview(FloraApiContext& c, const json& p) {
    const FloraSpeciesTable* table = c.gen->floraSpecies();
    const std::string id = p.value("species", std::string());
    const FloraSpecies* sp = table ? table->find(id) : nullptr;
    if (!sp) return refuse("preview: unknown species '" + id + "'");
    // age clamped to [0, maxLifespan]: the model is defined there (an older plant is the max-age shape)
    const double age = std::clamp(p.value("age", 0.3 * sp->maxLifespanYr), 0.0, sp->maxLifespanYr);
    const uint64_t seed = p.contains("seed") ? p["seed"].get<uint64_t>() : 1ull;
    const std::string state = p.value("state", std::string("alive"));
    const double yearsDead = std::max(0.0, p.value("years_dead", 0.0));   // >= 0: a negative time dead is meaningless
    PlantClock clock;
    clock.cellSeed = seed;
    clock.age0 = age;
    clock.rate = 0.0;   // the preview shows the plant AT `age` (no growth over the years dead)
    double T = 0.0;
    if (state == "dead") { clock.killed = true; clock.tDeath = 0.0; T = yearsDead; }
    else if (state != "alive") return refuse("preview: state must be alive | dead");
    const PlantLife life = plantLifeAt(*sp, clock, T);
    PlantRequest r;
    r.species = sp;
    r.seed = seed;
    r.age = life.age;
    r.decayStage = life.decayStage;
    const ForgedPlant plant = floraPlant(r);
    int top = -1;
    double crown = 0;
    for (int x = 0; x < plant.dim.x; ++x)
        for (int y = 0; y < plant.dim.y; ++y)
            for (int z = 0; z < plant.dim.z; ++z) {
                if (!plant.mat[plant.idx({x, y, z})]) continue;
                const glm::ivec3 q = glm::ivec3(x, y, z) + plant.origin;
                top = std::max(top, q.y);
                crown = std::max(crown, std::hypot(double(q.x), double(q.z)));
            }
    double trunk = sp->constantDiameterM;
    if (sp->form == GrowthForm::Tree || sp->form == GrowthForm::Shrub) trunk = plantShapeAt(*sp, seed, life.age).trunkDiameterM;
    return {{"species", id}, {"seed", std::to_string(seed)}, {"age", life.age}, {"life_state", lifeStateName(life.state)},
            {"decay_stage", life.decayStage}, {"stage", life.stage}, {"height_m", (top + 1) / 8.0},
            {"crown_radius_m", (crown + 0.5) / 8.0}, {"trunk_diameter_m", trunk}, {"nodes", plant.nodes},
            {"voxels", plant.cells}, {"generator_version", kFloraGeneratorVersion}};
}

json damage(FloraApiContext& c, const json& p) {
    if (!p.contains("x") || !p.contains("z")) return refuse("damage: x and z (m) are required");
    const auto pl = plantAt(*c.gen, p["x"].get<double>(), p["z"].get<double>(), p.value("woody", false),
                            std::clamp(p.value("radius", kFindRadiusM), 0.5, 8.0));   // [0.5, 8] m: a pick, not a sweep
    if (!pl) return refuse("damage: no plant in reach");
    const FloraSpecies* sp = c.gen->floraSpecies()->find(pl->species);
    PlantLife life;
    c.gen->floraLifeOf(*pl, life);
    // audit 3 #2: damage belongs to the plant's CURRENT generation (a regrown plant starts with a clean record)
    FloraRecord rec = freshForGeneration(recordFor(c, *pl), life.generation);
    FloraDamage d;
    d.kind = p.value("kind", std::string());
    d.cause = p.value("cause", std::string("api"));
    d.notchFraction = p.value("notch_fraction", 0.0);
    d.height = p.value("height", 0.0);
    d.dir = p.value("dir", 0.0);
    d.node = p.value("node", -1);
    const auto res = applyFloraDamage(*sp, rec, d, c.gen->floraGrowthG() + rec.tOffset, life.age);
    if (!res.ok) return refuse("damage: " + res.error);
    store(c, res.record);
    publish(c);
    PlantLife after;
    c.gen->floraLifeOf(*pl, after);
    return {{"state_before", res.stateBefore}, {"state_after", res.stateAfter}, {"life_state", lifeStateName(after.state)},
            {"decay_stage", after.decayStage}, {"record", recordJson(res.record)}, {"restamp", "phase 4"}};
}

json plantEdit(FloraApiContext& c, const json& p) {
    if (!p.contains("x") || !p.contains("z")) return refuse("plant: x and z (m) are required");
    const auto pl = plantAt(*c.gen, p["x"].get<double>(), p["z"].get<double>());
    if (!pl) return refuse("plant: no plant within 2 m");
    const FloraSpecies* sp = c.gen->floraSpecies()->find(pl->species);
    PlantLife life;
    c.gen->floraLifeOf(*pl, life);
    FloraRecord rec = freshForGeneration(recordFor(c, *pl), life.generation);
    const double Tnow = c.gen->floraGrowthG() + rec.tOffset;
    if (p.contains("pinned") || p.contains("rate")) {
        // audit 3 #4: a pin / rate change takes effect FROM NOW -- rebase the clock to the current age, so the plant's
        // past is never rewritten (pinning at G = 100 kept age0 from G = 0: the tree became 100 years younger). A plant
        // that is not alive has no growth to pin or speed up: refused (rebasing a dead plant would revive it).
        if (life.state != LifeState::Alive && life.state != LifeState::Stunted)
            return refuse(std::string("plant: pinned / rate refused -- the plant is ") + lifeStateName(life.state));
        rec.age0 = life.age;
        rec.g0 = Tnow;
    }
    if (p.contains("set_age")) {
        // refused for damage / a notch / a non-alive state: it would make the plant younger than its damage (§3.4);
        // the LIFE state counts (audit 3 #5: a naturally dead snag has no record and must not be revived)
        if (life.state != LifeState::Alive || rec.state != "alive" || rec.notch.has || rec.felled || !rec.severed.empty() ||
            !rec.removedLeafClusters.empty())
            return refuse("plant: set_age refused -- the plant has recorded damage or is not alive (it would be younger "
                          "than its damage)");
        // [0, maxLifespan]: the model is defined there
        rec.age0 = std::clamp(p["set_age"].get<double>(), 0.0, sp->maxLifespanYr);
        rec.g0 = Tnow;   // the age holds from now (T)
    }
    if (p.contains("rate")) rec.rate = std::clamp(p["rate"].get<double>(), 0.0, 100.0);   // [0, 100] (§4 clamps)
    if (p.contains("pinned")) rec.pinned = p["pinned"].get<bool>();
    store(c, rec);
    publish(c);
    return {{"record", recordJson(rec)}, {"state", stateOf(c, *pl)}, {"restamp", "phase 4"}};
}

json growth(FloraApiContext& c, const json& p) {
    const FloraGrowthParams before = c.growth->params();
    FloraGrowthParams gp = before;
    if (p.contains("mode")) {
        const std::string m = p["mode"].get<std::string>();
        if (m != "frozen" && m != "clock" && m != "scripted") return refuse("growth: mode must be frozen | clock | scripted");
        gp.mode = m;
    }
    if (p.contains("years_per_day")) gp.yearsPerDay = p["years_per_day"].get<double>();
    if (p.contains("max_days_per_step")) gp.maxDaysPerStep = p["max_days_per_step"].get<int>();
    c.growth->setParams(gp);   // clamps: yearsPerDay >= 0, maxDaysPerStep >= 1 (FloraGrowth.cpp, reasons there)
    if (c.recipe) {
        c.recipe->floraGrowthMode = c.growth->params().mode;
        c.recipe->floraYearsPerDay = float(c.growth->params().yearsPerDay);
        c.recipe->floraMaxDaysPerStep = c.growth->params().maxDaysPerStep;
    }
    const double years = std::clamp(p.value("advance_years", 0.0), 0.0, FloraGrowthClock::kMaxAdvanceYears);
    size_t advanced = 0;
    const bool rect = p.contains("x0") && p.contains("z0") && p.contains("x1") && p.contains("z1");
    if (years > 0 && rect) {   // regional advance: tOffset += years for every plant in the rectangle
        const int x0 = std::min(p["x0"].get<int>(), p["x1"].get<int>()), x1 = std::max(p["x0"].get<int>(), p["x1"].get<int>());
        const int z0 = std::min(p["z0"].get<int>(), p["z1"].get<int>()), z1 = std::max(p["z0"].get<int>(), p["z1"].get<int>());
        if (int64_t(x1 - x0 + 1) * int64_t(z1 - z0 + 1) > 4096LL * 4096LL)
            return refuse("growth: rectangle over 4096 x 4096 m (records every plant in it)");
        for (const auto& pl : c.gen->planFlora(x0, z0, x1, z1, 0)) {
            if (!pl.forge) continue;
            FloraRecord rec = recordFor(c, pl);
            rec.tOffset += years;
            store(c, rec);
            ++advanced;
        }
        publish(c);
    } else if (years > 0) {
        c.growth->advance(years);
        c.gen->setFloraGrowthG(c.growth->G());
    }
    if (c.saveGrowth) c.saveGrowth();
    const FloraGrowthParams& now = c.growth->params();   // audit 3 #3: the recipe only when its growth fields changed
    if (c.saveRecipe && c.recipe && (now.mode != before.mode || now.yearsPerDay != before.yearsPerDay ||
                                     now.maxDaysPerStep != before.maxDaysPerStep))
        c.saveRecipe(*c.recipe);
    return {{"mode", c.growth->params().mode}, {"years_per_day", c.growth->params().yearsPerDay},
            {"max_days_per_step", c.growth->params().maxDaysPerStep}, {"G", c.growth->G()}, {"tick", c.growth->tick()},
            {"plants_advanced", advanced}, {"applied", 0}, {"restamp", "phase 4"}};
}

json placePlant(FloraApiContext& c, const json& p) {
    if (!c.gen->floraForgeV2()) return refuse("place_plant: this world's flora is off (no forge-v2 species table)");
    const std::string id = p.value("species", std::string());
    const FloraSpecies* sp = c.gen->floraSpecies()->find(id);
    if (!sp) return refuse("place_plant: unknown species '" + id + "'");
    if (!p.contains("x") || !p.contains("z")) return refuse("place_plant: x and z (m) are required");
    const int x = int(std::floor(p["x"].get<double>())), z = int(std::floor(p["z"].get<double>()));
    const double age = std::clamp(p.value("age", 0.3 * sp->maxLifespanYr), 0.0, sp->maxLifespanYr);   // the model's range
    const bool tall = sp->form == GrowthForm::Tree || sp->form == GrowthForm::Palm || sp->form == GrowthForm::Succulent;
    const int layer = tall ? 0 : 1;
    // spacing (§4): refused within the species' crown radius at that age (0.9 x, ART-DIRECTION -- the planner's crown
    // factor) of a plant in the same layer, unless force; the response names the blocking plant
    const double R = std::max(1.0, 0.9 * crownRadiusAt(*sp, age));
    if (!p.value("force", false)) {
        const int r = int(std::ceil(R)) + 1;
        for (const auto& q : c.gen->planFlora(x - r, z - r, x + r, z + r, 0)) {
            if (!q.forge || q.layer != layer || (q.placed && q.worldX == x && q.worldZ == z)) continue;
            PlantLife l;
            if (!c.gen->floraLifeOf(q, l) || l.state == LifeState::Gone || l.state == LifeState::Unborn) continue;
            if (std::hypot(double(q.worldX - x), double(q.worldZ - z)) < R)
                return {{"error", "place_plant: within the spacing of another plant (force to override)"},
                        {"blocking", {{"x", q.worldX}, {"z", q.worldZ}, {"species", q.species}, {"layer", q.layer}}},
                        {"spacing_m", R}};
        }
    }
    if (c.records->find(FloraRecordKey::placedAt(x, z)) && !p.value("force", false))
        return {{"error", "place_plant: a placed plant already stands at this column (force to replace it)"},
                {"blocking", {{"x", x}, {"z", z}}}};
    FloraRecord rec;
    rec.key = FloraRecordKey::placedAt(x, z);
    rec.worldX = x;
    rec.worldZ = z;
    rec.species = id;
    rec.seed = p.contains("seed") ? p["seed"].get<uint64_t>()
                                  : floraHash((uint64_t(uint32_t(x)) << 32) | uint32_t(z), c.gen->getSeed() ^ 0x91ACull);
    rec.age0 = age;
    rec.g0 = c.gen->floraGrowthG();   // placed now: g0 = T at placement
    rec.rate = std::clamp(p.value("rate", 1.0), 0.0, 100.0);   // [0, 100] (§4 clamps)
    rec.pinned = p.value("pinned", false);
    rec.placed = true;
    rec.layer = layer;
    store(c, rec);
    publish(c);
    return {{"record", recordJson(rec)}, {"restamp", "phase 4"}};
}

json standAge(FloraApiContext& c, const json& p) {
    if (!c.recipe) return refuse("stand_age: no world recipe to store the override in");
    for (const char* k : {"x0", "z0", "x1", "z1", "age_min", "age_max"})
        if (!p.contains(k)) return refuse(std::string("stand_age: ") + k + " is required");
    WorldRecipe::FloraStandAgeOverride o;
    o.x0 = std::min(p["x0"].get<int>(), p["x1"].get<int>());
    o.x1 = std::max(p["x0"].get<int>(), p["x1"].get<int>());
    o.z0 = std::min(p["z0"].get<int>(), p["z1"].get<int>());
    o.z1 = std::max(p["z0"].get<int>(), p["z1"].get<int>());
    // [0, 10,000] years: the planner clamps each plant to its species' maxLifespan anyway
    o.minYears = float(std::clamp(p["age_min"].get<double>(), 0.0, 10000.0));
    o.maxYears = float(std::clamp(p["age_max"].get<double>(), double(o.minYears), 10000.0));
    if (int64_t(o.x1 - o.x0 + 1) * int64_t(o.z1 - o.z0 + 1) > 4096LL * 4096LL)
        return refuse("stand_age: rectangle over 4096 x 4096 m");
    std::map<FloraRecordKey, double> before;
    for (const auto& q : c.gen->planFlora(o.x0, o.z0, o.x1, o.z1, 0))
        if (q.forge && !q.placed) before[keyOf(q)] = q.age0;
    c.recipe->floraStandAgeOverrides.push_back(o);
    c.gen->setFloraStandAgeOverrides(*c.recipe);
    size_t changed = 0, recorded = 0;
    json sample = json::array();
    const bool includeRecorded = p.value("include_recorded", false);
    for (const auto& q : c.gen->planFlora(o.x0, o.z0, o.x1, o.z1, 0)) {
        if (!q.forge || q.placed) continue;
        const auto it = before.find(keyOf(q));
        if (it == before.end() || it->second == q.age0) continue;
        ++changed;
        if (sample.size() < 20) sample.push_back({{"x", q.worldX}, {"z", q.worldZ}, {"species", q.species},
                                                  {"age0_before", it->second}, {"age0_after", q.age0}});
        if (includeRecorded) {
            if (const FloraRecord* r = c.records->find(keyOf(q))) {
                FloraRecord rr = *r;
                rr.age0 = q.age0;
                store(c, rr);
                ++recorded;
            }
        }
    }
    if (recorded) publish(c);
    if (c.saveRecipe) c.saveRecipe(*c.recipe);
    return {{"plants_changed", changed}, {"recorded_changed", recorded}, {"sample", sample},
            {"overrides", c.recipe->floraStandAgeOverrides.size()}, {"restamp", "phase 4"}};
}

json clearLot(FloraApiContext& c, const json& p) {
    for (const char* k : {"x0", "z0", "x1", "z1"})
        if (!p.contains(k)) return refuse(std::string("clear_lot: ") + k + " is required");
    const int x0 = std::min(p["x0"].get<int>(), p["x1"].get<int>()), x1 = std::max(p["x0"].get<int>(), p["x1"].get<int>());
    const int z0 = std::min(p["z0"].get<int>(), p["z1"].get<int>()), z1 = std::max(p["z0"].get<int>(), p["z1"].get<int>());
    if (int64_t(x1 - x0 + 1) * int64_t(z1 - z0 + 1) > 1024LL * 1024LL) return refuse("clear_lot: lot over 1024 x 1024 m");
    const std::string cause = p.value("cause", std::string("structure"));
    // the plants whose crown can reach the lot: stems within the flora margin cap (32 m) of it
    constexpr int kReachM = 32;
    size_t felled = 0;
    json sample = json::array();
    for (const auto& pl : c.gen->planFlora(x0 - kReachM, z0 - kReachM, x1 + kReachM, z1 + kReachM, 0)) {
        if (!pl.forge) continue;
        const FloraSpecies* sp = c.gen->floraSpecies()->find(pl.species);
        PlantLife life;
        if (!sp || !c.gen->floraLifeOf(pl, life) || life.state == LifeState::Gone || life.state == LifeState::Unborn) continue;
        // a cheap pre-filter (2 x the crown envelope + 2 m: the forge's crowns scatter past the envelope, measured up to
        // 1.26 x in 2d.1), then the EXACT test (§3.2 "plants whose stage voxels intersect the lot"): the plant drawn as
        // the stamp draws it (its record's damage included), any voxel column inside the lot
        const double reach = 2.0 * std::max(crownRadiusAt(*sp, life.age), floraGroundRadiusM(*sp, life.age)) + 2.0;
        const double cx = pl.worldX + 0.5, cz = pl.worldZ + 0.5;
        const double dx = std::max({double(x0) - cx, 0.0, cx - double(x1 + 1)});
        const double dz = std::max({double(z0) - cz, 0.0, cz - double(z1 + 1)});
        if (dx * dx + dz * dz > reach * reach) continue;
        FloraRecord rec = freshForGeneration(recordFor(c, pl), life.generation);
        {
            PlantRequest req;
            floraRequestFor(*c.gen, pl, life, req);   // as the stamp draws it (damage on this generation only)
            const ForgedPlant plant = floraPlant(req);
            const int vx0 = x0 * 8, vx1 = (x1 + 1) * 8 - 1, vz0 = z0 * 8, vz1 = (z1 + 1) * 8 - 1;
            const int sx = pl.worldX * 8 + 4, sz = pl.worldZ * 8 + 4;   // the stem voxel column (the stamp's anchor)
            bool hits = false;
            for (int x = 0; x < plant.dim.x && !hits; ++x)
                for (int z = 0; z < plant.dim.z && !hits; ++z) {
                    const int wx = sx + x + plant.origin.x, wz = sz + z + plant.origin.z;
                    if (wx < vx0 || wx > vx1 || wz < vz0 || wz > vz1) continue;
                    for (int y = 0; y < plant.dim.y && !hits; ++y) hits = plant.mat[plant.idx({x, y, z})] != 0;
                }
            if (!hits) continue;
        }
        if (rec.felled && rec.noRegrow) continue;
        FloraDamage d;
        d.kind = "fell";
        d.cause = cause;
        d.height = 0.0;   // the lot is built on: nothing of the plant remains, not even a stump
        const auto res = applyFloraDamage(*sp, rec, d, c.gen->floraGrowthG() + rec.tOffset, life.age);
        if (!res.ok) continue;
        FloraRecord out = res.record;
        out.noRegrow = true;   // §3.2: a structure lot never regrows its plants
        store(c, out);
        ++felled;
        if (sample.size() < 20) sample.push_back({{"x", pl.worldX}, {"z", pl.worldZ}, {"species", pl.species}});
    }
    if (felled) publish(c);
    return {{"plants_felled", felled}, {"sample", sample}, {"restamp", "phase 4"}};
}

}  // namespace

json floraApi(FloraApiContext& c, const std::string& action, const json& params) {
    if (!c.gen || !c.records || !c.growth) return refuse("flora api: no world (generator / records / growth)");
    if (!c.gen->floraSpecies()) return refuse("flora api: this world has no flora species table (pool-v1?)");
    try {
        if (action == "preview") return preview(c, params);
        if (action == "state") {
            if (!params.contains("x") || !params.contains("z")) return refuse("state: x and z (m) are required");
            const auto pl = plantAt(*c.gen, params["x"].get<double>(), params["z"].get<double>(), params.value("woody", false),
                                    std::clamp(params.value("radius", kFindRadiusM), 0.5, 8.0));
            if (!pl) return refuse("state: no plant in reach");
            return stateOf(c, *pl);
        }
        if (action == "damage") return damage(c, params);
        if (action == "plant") return plantEdit(c, params);
        if (action == "growth") return growth(c, params);
        if (action == "place_plant") return placePlant(c, params);
        if (action == "stand_age") return standAge(c, params);
        if (action == "clear_lot") return clearLot(c, params);
        if (action == "species") {   // phase 5: the editor's species list + age-slider range (table order)
            json list = json::array();
            for (const FloraSpecies& s : c.gen->floraSpecies()->all())
                list.push_back({{"id", s.id}, {"form", growthFormName(s.form)}, {"max_lifespan_yr", s.maxLifespanYr}});
            return {{"species", list}};
        }
    } catch (const std::exception& e) {
        return refuse(action + ": malformed request (" + e.what() + ")");
    }
    return refuse("unknown flora action '" + action + "'");
}

}  // namespace Phyxel::Core::VoxFound
