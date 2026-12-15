// docs/TreeSystemPlan.md §3.5 / §3.7 / §3.8 (phase 2a): the forge-v2 flora planner (a WorldGenerator member defined
// here so WorldGenerator.cpp stays small, §8), the species map, the stand-age field, recipe make/apply, the margin.
#include "core/voxfound/FloraPlan.h"
#include "core/voxfound/FloraRecords.h"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <cmath>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <memory>
#include <unordered_map>

#include <nlohmann/json.hpp>

#include "core/CorridorGraph.h"
#include "core/HydrologyMap.h"
#include "core/WaterSpansForChunk.h"
#include "core/WorldForgePlan.h"
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"
#include "utils/Logger.h"

namespace Phyxel {

using json = nlohmann::json;
using Core::VoxFound::FloraSpecies;
using Core::VoxFound::FloraSpeciesTable;

namespace {
// [lo, hi] when `a` is exactly two numbers, else throws (parse() reports it): never reads past a short array
void numPair(const json& a, float& lo, float& hi, const char* what) {
    if (!a.is_array() || a.size() != 2 || !a[0].is_number() || !a[1].is_number())
        throw std::runtime_error(std::string(what) + " must be [number, number]");
    lo = a[0].get<float>();
    hi = a[1].get<float>();
}
}  // namespace

bool FloraSpeciesMapData::parse(const std::string& jsonText, std::string* err) {
    try {
        const json d = json::parse(jsonText);
        text = jsonText;
        templates.clear();
        additions.clear();
        const json tm = d.value("templates", json::object());   // a local: items() of a temporary dangles
        for (const auto& [k, v] : tm.items()) {
            Entry e;
            if (v.is_string()) e.species = v.get<std::string>();
            else { e.species = v.value("species", ""); e.leafMat = v.value("leafMat", ""); }
            templates[k] = e;
        }
        const json dead = d.value("dead", json::object());
        deadTemplates = dead.value("templates", std::vector<std::string>{});
        deadSpeciesByBiome = dead.value("speciesByBiome", std::map<std::string, std::string>{});
        deadDefaultSpecies = dead.value("defaultSpecies", std::string("oak"));
        if (dead.contains("deadYearsFraction")) numPair(dead["deadYearsFraction"], deadYearsLo, deadYearsHi, "deadYearsFraction");
        const json add = d.value("biomeAdditions", json::array());
        for (const auto& a : add) {
            Addition x;
            x.biome = a.value("biome", "");
            x.layer = a.value("layer", 0);
            for (const auto& it : a.value("items", json::array())) {
                if (!it.is_array() || it.size() != 2 || !it[0].is_string() || !it[1].is_number_integer())
                    throw std::runtime_error("biomeAdditions items must be [species, weight]");
                x.items.emplace_back(it[0].get<std::string>(), it[1].get<int>());
            }
            additions.push_back(std::move(x));
        }
        aquatic = AquaticLayer{};
        if (d.contains("aquatic")) {
            const json& a = d["aquatic"];
            aquatic.spacing = a.value("spacing", 0);
            aquatic.density = a.value("density", 0.0f);
            for (const auto& it : a.value("items", json::array())) {
                if (!it.is_array() || it.size() != 2 || !it[0].is_string() || !it[1].is_number_integer())
                    throw std::runtime_error("aquatic items must be [species, weight]");
                aquatic.items.emplace_back(it[0].get<std::string>(), it[1].get<int>());
            }
        }
        const json sa = d.value("standAgeDefault", json::object());
        if (sa.contains("layer0")) numPair(sa["layer0"], layer0AgeLo, layer0AgeHi, "standAgeDefault.layer0");
        if (sa.contains("understory")) numPair(sa["understory"], understoryAgeLo, understoryAgeHi, "standAgeDefault.understory");
        const json sr = d.value("spacingRadius", json::object());
        crownFactor = sr.value("crownFactor", crownFactor);
        minFactor = sr.value("minFactor", minFactor);
        maxFactor = sr.value("maxFactor", maxFactor);
        ageFieldCellM = d.value("standAgeField", json::object()).value("cellMeters", ageFieldCellM);
        return true;
    } catch (const std::exception& e) {
        if (err) *err = e.what();
        return false;
    }
}

const std::vector<std::pair<std::string, int>>* FloraSpeciesMapData::additionsFor(const std::string& biome,
                                                                                  int layer) const {
    for (const auto& a : additions)
        if (a.layer == layer && a.biome == biome) return &a.items;
    return nullptr;
}

FloraSpeciesMapData::Entry FloraSpeciesMapData::resolve(const std::string& item, const std::string& biome,
                                                         bool& dead) const {
    dead = std::find(deadTemplates.begin(), deadTemplates.end(), item) != deadTemplates.end();
    if (dead) {
        auto it = deadSpeciesByBiome.find(biome);
        return {it != deadSpeciesByBiome.end() ? it->second : deadDefaultSpecies, ""};
    }
    auto it = templates.find(item);
    if (it != templates.end()) return it->second;
    return {item, ""};   // a species id used directly (e.g. "saguaro")
}

namespace {
uint32_t hash2(int a, int b, uint32_t s) {
    uint32_t h = static_cast<uint32_t>(a) * 374761393u + static_cast<uint32_t>(b) * 668265263u + s * 2246822519u;
    h = (h ^ (h >> 13)) * 1274126177u;
    h ^= h >> 16;
    return h;
}
float u01(uint32_t h) { return (h & 0xFFFFFFu) / float(0x1000000); }
float smooth(float t) { return t * t * (3.0f - 2.0f * t); }

std::string readText(const std::string& path) {
    std::ifstream f(path);
    if (!f) return {};
    return std::string((std::istreambuf_iterator<char>(f)), {});
}

// A cell's forge-v2 candidate: biome layer config at its site, species pick, age at G = 0, competition radius.
struct Cand {
    bool ok = false;
    int jx = 0, jz = 0;
    float density = 0;
    int spacing = 6;
    std::string item, species, leafMat, biome;
    bool dead = false;
    float age0 = 0, radius = 0;
    uint64_t cellSeed = 0;
    float waterDepth = 0;   // the aquatic layer: the planned water's depth at the site
};

struct CellKey {
    int x, z, layer;
    bool operator==(const CellKey& o) const { return x == o.x && z == o.z && layer == o.layer; }
};
struct CellKeyHash {
    size_t operator()(const CellKey& k) const {
        return size_t(hash2(k.x, k.z, uint32_t(k.layer) * 0x9E3779B1u + 0x51u));
    }
};
struct Memo {
    std::unordered_map<CellKey, Cand, CellKeyHash> cells;
    bool hasWindow = false;
    int x0 = 0, z0 = 0, x1 = -1, z1 = -1;
    std::unique_ptr<PlannedWaterBlock> water;                     // the window's planned water (lazy)
    std::unordered_map<int64_t, PlannedWaterColumn> waterFallback;  // columns outside it (rare)
};
thread_local Memo* t_memo = nullptr;
}  // namespace

FloraPlanMemoScope::FloraPlanMemoScope() {
    if (!t_memo) { t_memo = new Memo(); m_owner = true; }   // an outer scope owns it (nested calls share one memo)
}
FloraPlanMemoScope::FloraPlanMemoScope(int x0, int z0, int x1, int z1) : FloraPlanMemoScope() {
    if (m_owner) {
        t_memo->hasWindow = true;
        t_memo->x0 = x0; t_memo->z0 = z0; t_memo->x1 = x1; t_memo->z1 = z1;
    }
}
FloraPlanMemoScope::~FloraPlanMemoScope() {
    if (!m_owner) return;
    delete t_memo;
    t_memo = nullptr;
}

namespace { std::atomic<bool> g_floraPlanReference{false}; }
void floraPlanReferenceModeForTest(bool on) { g_floraPlanReference = on; }

float floraStandAgeField(float x, float z, uint32_t worldSeed, float cellM) {
    const float gx = x / cellM, gz = z / cellM;
    const int ix = int(std::floor(gx)), iz = int(std::floor(gz));
    const float tx = smooth(gx - ix), tz = smooth(gz - iz);
    const uint32_t s = worldSeed ^ 0x57A11Du;
    const float a = u01(hash2(ix, iz, s)), b = u01(hash2(ix + 1, iz, s));
    const float c = u01(hash2(ix, iz + 1, s)), d = u01(hash2(ix + 1, iz + 1, s));
    return (a * (1 - tx) + b * tx) * (1 - tz) + (c * (1 - tx) + d * tx) * tz;
}

// ------------------------------------------------------------------------------------------- recipe (§3.8)
void WorldGenerator::makeFloraRecipe(WorldRecipe& r) const {
    if (m_floraApplied && m_floraAppliedRecipe) {
        // this generator runs a world: its recipe is THAT world's pin, never what the resource files say today
        const WorldRecipe& a = *m_floraAppliedRecipe;
        r.floraGenerator = a.floraGenerator;
        r.floraRegrowth = a.floraRegrowth;
        r.floraGrowthMode = a.floraGrowthMode;
        r.floraYearsPerDay = a.floraYearsPerDay;
        r.floraMaxDaysPerStep = a.floraMaxDaysPerStep;
        r.floraSpeciesJson = a.floraSpeciesJson;
        r.floraSpeciesMapJson = a.floraSpeciesMapJson;
        r.floraGeneratorVersion = a.floraGeneratorVersion;
        r.floraStandAgeOverrides = a.floraStandAgeOverrides;
        r.floraLegacyUpgrade = a.floraLegacyUpgrade;   // the applied pin (an upgraded legacy world: false + its snapshot)
        return;
    }
    // New worlds pin forge-v2 and snapshot the species table + map; without them (missing files) the recipe carries
    // no snapshot and the world's flora is OFF at apply (phase 6: there is no pool-v1 to fall back to).
    const std::string species = readText(m_floraResourceDir + "/tree_growth.json");
    const std::string map = readText(m_floraResourceDir + "/flora_species_map.json");
    if (species.empty() || map.empty()) {
        LOG_WARN_FMT("WorldGenerator", "flora: " << m_floraResourceDir
                     << "/tree_growth.json or flora_species_map.json missing -- this world's flora is OFF");
        r.floraGenerator = "forge-v2";
        return;
    }
    r.floraGenerator = "forge-v2";
    r.floraRegrowth = true;
    r.floraSpeciesJson = species;
    r.floraSpeciesMapJson = map;
    r.floraGeneratorVersion = Core::VoxFound::kFloraGeneratorVersion;
    r.floraLegacyUpgrade = false;   // it carries its own snapshot now
}

void WorldGenerator::applyFloraRecipe(const WorldRecipe& r) {
    m_floraForgeV2 = false;
    m_floraOff = false;
    m_floraVersionMismatch = false;
    m_floraTable.reset();
    m_floraMap.reset();
    m_floraRegrowth = r.floraRegrowth;
    m_floraApplied = true;
    m_floraAppliedRecipe = std::make_shared<const WorldRecipe>(r);
    // TreeSystemPlan phase 6: a LEGACY recipe (pool-v1, or no flora block -- a world made before forge-v2) is upgraded:
    // the species table + map come from today's resource files, and the upgraded recipe becomes this world's pin
    // (makeRecipe writes it back). Owner 2026-12-04: old pool-v1 worlds need not be preserved.
    if (r.floraLegacyUpgrade && !r.floraInvalid) {
        WorldRecipe up = r;
        up.floraGenerator = "forge-v2";
        up.floraLegacyUpgrade = false;
        up.floraSpeciesJson = readText(m_floraResourceDir + "/tree_growth.json");
        up.floraSpeciesMapJson = readText(m_floraResourceDir + "/flora_species_map.json");
        up.floraGeneratorVersion = Core::VoxFound::kFloraGeneratorVersion;
        LOG_INFO_FMT("WorldGenerator", "flora: a pre-forge recipe -- upgraded to forge-v2 from " << m_floraResourceDir);
        applyFloraRecipe(up);
        return;
    }
    if (r.floraInvalid || r.floraSpeciesJson.empty() || r.floraSpeciesMapJson.empty()) {
        // a forge-v2 world's plants are its SNAPSHOT; reading today's resource files instead would silently change them
        LOG_ERROR("WorldGenerator", r.floraInvalid ? "flora: the recipe's flora block is malformed -- flora OFF"
                                                   : "flora: forge-v2 recipe without its species / map snapshot -- flora OFF");
        m_floraOff = true;
        return;
    }
    // From here every failure is "flora OFF" (m_floraOff), NEVER a fall-back to pool-v1: that would put other plants
    // in the world than the ones its saved chunks hold.
    auto table = std::make_shared<FloraSpeciesTable>();
    std::string err;
    const std::string& species = r.floraSpeciesJson;
    if (!table->loadText(species, &err)) {
        LOG_ERROR_FMT("WorldGenerator", "flora: forge-v2 recipe but the species table does not load (" << err
                      << ") -- flora OFF for this world");
        m_floraOff = true;
        return;
    }
    // §3.7: the margin is capped at 32 m; a species table whose largest reach exceeds it is refused here, loudly
    if (table->marginM() > 32.0) {
        LOG_ERROR_FMT("WorldGenerator", "flora: species table margin " << table->marginM()
                      << " m is over the 32 m cap (§3.7: a plant would reach past the chunk margin and show chunk "
                         "seams) -- flora OFF for this world");
        m_floraOff = true;
        return;
    }
    auto map = std::make_shared<FloraSpeciesMapData>();
    const std::string& mapText = r.floraSpeciesMapJson;
    if (!map->parse(mapText, &err)) {
        LOG_ERROR_FMT("WorldGenerator", "flora: forge-v2 species map does not load (" << err << ") -- flora OFF");
        m_floraOff = true;
        return;
    }
    if (r.floraGeneratorVersion != Core::VoxFound::kFloraGeneratorVersion) {
        // the model cannot run an older version: chunks generated from now on may differ from the saved ones
        m_floraVersionMismatch = true;
        LOG_WARN_FMT("WorldGenerator", "flora: this world was made by flora generator v" << r.floraGeneratorVersion
                     << ", this build is v" << Core::VoxFound::kFloraGeneratorVersion
                     << " -- newly generated chunks may not match the saved ones at their borders");
    }
    m_floraTable = std::move(table);
    m_floraMap = std::move(map);
    m_floraForgeV2 = true;
}

int WorldGenerator::floraMarginMeters() const {
    if (!m_floraForgeV2 || !m_floraTable) return 24;   // no flora table (flora off): the historical margin
    // §3.7: the largest stem-to-crown reach at maxLifespan over the species (tree_growth.json margin_m); a table over
    // the 32 m cap never gets here (refused in applyFloraRecipe). Pinned by FloraPlan.MarginCoversEveryPlantsReach.
    return int(std::ceil(m_floraTable->marginM()));
}

bool WorldGenerator::floraFootprintGated(int x, int z) {
    if (plannedWaterAt(x, z).hasWater) return true;   // §3.9: water read only through the planned-water adapter
    const ColumnSample col = sampleColumn(x, z);
    if (col.riverOrder > 0 || col.roadClass > 0) return true;                    // river bed, road (+ shoulder)
    if (m_worldForge) {
        const WorldForgePlan::RoadHit rh = m_worldForge->roadAt(static_cast<float>(x), static_cast<float>(z));
        if (rh.cls > 0 && rh.dist <= WorldForgePlan::roadHalfWidth(rh.cls)) return true;   // the road itself
    }
    // NOT waterSpanAt: it builds a chunk's spans per call (38 s per chunk of planning, measured); the bake's levels and
    // the carved channels above cover it -- FloraPlan.ForgeV2GroundWoodNeverOnAGatedColumn checks against waterSpanAt
    return false;
}

// ------------------------------------------------------------------------------------------- planned water (§3.9)
// The planning window's block covers every column the planner asks about: the window, the aquatic layer's search
// window and the ground footprints (kPlanWaterPad). A column outside it (a direct floraCellLayer call) gets a small
// block of its own -- the same answer (the adapter is seam-free: FloraWater.AdapterMatchesTheAuthoritativeWater).
namespace { constexpr int kPlanWaterPad = 32; }

PlannedWaterColumn WorldGenerator::plannedWaterAt(int x, int z) {
    if (m_plannedWaterTest) return m_plannedWaterTest(x, z);
    if (t_memo && t_memo->hasWindow) {
        if (!t_memo->water) {
            const int x0 = t_memo->x0 - kPlanWaterPad, z0 = t_memo->z0 - kPlanWaterPad;
            t_memo->water = std::make_unique<PlannedWaterBlock>(plannedWaterForBlock(
                *this, x0, z0, t_memo->x1 + kPlanWaterPad - x0 + 1, t_memo->z1 + kPlanWaterPad - z0 + 1));
        }
        if (t_memo->water->contains(x, z)) return t_memo->water->at(x, z);
        const int64_t k = int64_t((uint64_t(uint32_t(x)) << 32) | uint64_t(uint32_t(z)));   // no signed shift (audit 2c #6)
        auto it = t_memo->waterFallback.find(k);
        if (it != t_memo->waterFallback.end()) return it->second;
        const PlannedWaterColumn c = plannedWaterForBlock(*this, x, z, 1, 1).at(x, z);
        t_memo->waterFallback.emplace(k, c);
        return c;
    }
    return plannedWaterForBlock(*this, x, z, 1, 1).at(x, z);
}

// ------------------------------------------------------------------------------------------- planner (§3.5)
void WorldGenerator::setFloraStandAgeOverrides(const WorldRecipe& withOverrides) {
    auto r = std::make_shared<WorldRecipe>(m_floraAppliedRecipe ? *m_floraAppliedRecipe : WorldRecipe{});
    r->floraStandAgeOverrides = withOverrides.floraStandAgeOverrides;
    m_floraAppliedRecipe = r;
}

const Core::VoxFound::FloraRecord* WorldGenerator::floraRecordOf(const FloraPlacement& p) const {
    using namespace Core::VoxFound;
    if (!m_floraRecords) return nullptr;
    return m_floraRecords->find(p.placed ? FloraRecordKey::placedAt(p.worldX, p.worldZ)
                                         : FloraRecordKey::generator(p.cellX, p.cellZ, p.layer));
}

bool WorldGenerator::floraLifeOf(const FloraPlacement& p, Core::VoxFound::PlantLife& out) const {
    using namespace Core::VoxFound;
    const FloraSpecies* sp = m_floraTable ? m_floraTable->find(p.species) : nullptr;
    if (!sp) return false;
    PlantClock clock;
    clock.cellSeed = p.cellSeed;
    clock.age0 = p.age0;
    clock.regrowth = m_floraRegrowth;
    // §3.4: T = G + tOffset. Negative control: PHYXEL_FLORA_GROWTH_STUB=1 computes every life at T = 0 (3.1's red)
    static const bool kGrowthStub = std::getenv("PHYXEL_FLORA_GROWTH_STUB") != nullptr;
    double T = kGrowthStub ? 0.0 : m_floraG;
    // §3.3: the plant's record, when it differs from the plan
    const FloraRecord* rec = floraRecordOf(p);
    if (rec) {
        clock.cellSeed = rec->seed;
        clock.age0 = rec->age0;
        clock.g0 = rec->g0;
        clock.rate = rec->pinned ? 0.0 : rec->rate;   // pinned = rate 0 (the age never moves)
        clock.noRegrow = rec->noRegrow;
        if (rec->state == "dead") { clock.killed = true; clock.tDeath = rec->tDeath; }
        if (rec->state == "stunted") { clock.stunted = true; clock.stuntAge = std::max(rec->stuntedAge, 0.0); }
        if (!kGrowthStub) T += rec->tOffset;
    }
    out = plantLifeAt(*sp, clock, T);
    return true;
}

uint64_t WorldGenerator::floraFarLayerMask() const {
    if (!m_floraForgeV2 || !m_floraTable || !m_floraMap) return ~0ull;
    const FloraSpeciesTable& table = *m_floraTable;
    const FloraSpeciesMapData& map = *m_floraMap;
    auto far = [&](const std::vector<std::pair<std::string, int>>& items, const std::string& biome) {
        for (const auto& [item, w] : items) {
            if (w <= 0) continue;
            bool dead = false;
            const FloraSpecies* s = table.find(map.resolve(item, biome, dead).species);
            if (s && (s->form == Core::VoxFound::GrowthForm::Tree || s->form == Core::VoxFound::GrowthForm::Palm || s->form == Core::VoxFound::GrowthForm::Succulent))
                return true;
        }
        return false;
    };
    uint64_t mask = 0;
    for (const auto& b : m_biomes) {
        const int layers = 1 + int(b.extraFloraLayers.size());
        for (int L = 0; L < layers; ++L) {   // planFlora folds layers >= 62 onto bit 62 (audit 2d #4): the same here
            const auto& items = L == 0 ? b.flora : b.extraFloraLayers[size_t(L - 1)].items;
            bool hit = far(items, b.name);
            if (const auto* add = map.additionsFor(b.name, L); add && !hit) hit = far(*add, b.name);
            if (hit) mask |= 1ull << std::min(L, 62);
        }
    }
    for (const auto& [item, w] : map.aquatic.items)   // aquatic species are never far forms today; kept general
        if (const FloraSpecies* s = table.find(item);
            s && (s->form == Core::VoxFound::GrowthForm::Tree || s->form == Core::VoxFound::GrowthForm::Palm || s->form == Core::VoxFound::GrowthForm::Succulent))
            mask |= 1ull << kLayerMaskAquaticBit;
    return mask;
}

bool WorldGenerator::floraCellLayerForge(int cx, int cz, int layerIdx, FloraPlacement& out) {
    if (!m_floraTable || !m_floraMap) return false;
    const FloraSpeciesTable& table = *m_floraTable;
    const FloraSpeciesMapData& map = *m_floraMap;
    // the same per-layer salts and site jitter as the pool planner (so a cell's site is where pool-v1 would put it)
    const uint32_t lsalt = static_cast<uint32_t>(layerIdx) * 0x9E3779B1u;
    auto siteOf = [&](int x, int z, int& jx, int& jz) {
        jx = x * kFloraGrid + static_cast<int>(hash2(x, z, seed ^ (0xA1u + lsalt)) % kFloraGrid);
        jz = z * kFloraGrid + static_cast<int>(hash2(x, z, seed ^ (0xB2u + lsalt)) % kFloraGrid);
    };
    // Pure in (cell, layer, recipe) -- never reads another cell's RESULT, so chunks agree with the whole region.
    auto candidate = [&](int x, int z) -> Cand {
        Cand c;
        siteOf(x, z, c.jx, c.jz);
        const ColumnSample col = sampleColumn(c.jx, c.jz);
        const Biome& biome = m_biomes[col.biomeIndex];
        c.biome = biome.name;
        const std::vector<std::pair<std::string, int>>* items;
        float ageLo, ageHi;
        std::vector<std::pair<std::string, int>> fitting;   // the aquatic layer: the items whose water rules fit
        if (layerIdx == kAquaticLayer) {
            c.density = map.aquatic.density; c.spacing = map.aquatic.spacing;
            const PlannedWaterColumn w = plannedWaterAt(c.jx, c.jz);
            c.waterDepth = w.depth;
            if (w.hasWater)
                for (const auto& it : map.aquatic.items)
                    if (const FloraSpecies* s = table.find(it.first); s && floraWaterFits(*s, w)) fitting.push_back(it);
            items = &fitting;
            ageLo = map.understoryAgeLo;
            ageHi = map.understoryAgeHi;
        } else if (layerIdx == 0) {
            c.density = biome.floraDensity; c.spacing = biome.floraSpacing; items = &biome.flora;
            ageLo = biome.floraAgeMin >= 0 ? biome.floraAgeMin : map.layer0AgeLo;
            ageHi = biome.floraAgeMax >= 0 ? biome.floraAgeMax : map.layer0AgeHi;
        } else {
            const int i = layerIdx - 1;
            if (i >= static_cast<int>(biome.extraFloraLayers.size())) return c;
            const FloraLayer& L = biome.extraFloraLayers[size_t(i)];
            c.density = L.density; c.spacing = L.spacing; items = &L.items;
            ageLo = L.ageMin >= 0 ? L.ageMin : map.understoryAgeLo;
            ageHi = L.ageMax >= 0 ? L.ageMax : map.understoryAgeHi;
        }
        c.spacing = std::max(2, c.spacing);
        const std::vector<std::pair<std::string, int>>* extra =
            layerIdx == kAquaticLayer ? nullptr : map.additionsFor(biome.name, layerIdx);
        if ((items->empty() && !extra) || c.density <= 0.0f) return c;
        // weighted pick (the pool planner's hash) over the biome's items + the map's forge-only additions
        int total = 0;
        for (const auto& f : *items) total += f.second;
        if (extra) for (const auto& f : *extra) total += f.second;
        if (total <= 0) return c;
        int pick = static_cast<int>(u01(hash2(c.jx, c.jz, seed ^ (0xD4u + lsalt))) * total);
        c.item = items->empty() ? extra->front().first : items->front().first;
        bool picked = false;
        for (const auto& f : *items) { pick -= f.second; if (pick < 0) { c.item = f.first; picked = true; break; } }
        if (!picked && extra)
            for (const auto& f : *extra) { pick -= f.second; if (pick < 0) { c.item = f.first; break; } }
        const FloraSpeciesMapData::Entry e = map.resolve(c.item, c.biome, c.dead);
        c.species = e.species;
        c.leafMat = e.leafMat;
        c.cellSeed = Core::VoxFound::floraHash(Core::VoxFound::floraHash((uint64_t(uint32_t(x)) << 32) | uint32_t(z),
                                                                          uint64_t(layerIdx) + 1), seed);
        const FloraSpecies* sp = table.find(c.species);
        if (sp) {
            // stand age (§3.5): the field mapped into the layer's range, jittered by the plant's hash
            const float f = floraStandAgeField(float(c.jx), float(c.jz), seed, map.ageFieldCellM);
            const float frac = ageLo + (ageHi - ageLo) * f;
            const float jit = 0.85f + 0.3f * float(Core::VoxFound::floraHash01(c.cellSeed, 0xA6Eu));
            c.age0 = float(sp->maxLifespanYr) * std::clamp(frac * jit, 0.0f, 1.0f);
            // §4 paint stand age: an override rectangle holding the site sets the age range (years; later wins)
            if (m_floraAppliedRecipe)
                for (const auto& o : m_floraAppliedRecipe->floraStandAgeOverrides)
                    if (c.jx >= o.x0 && c.jx <= o.x1 && c.jz >= o.z0 && c.jz <= o.z1)
                        c.age0 = std::clamp(o.minYears + (o.maxYears - o.minYears) *
                                                float(Core::VoxFound::floraHash01(c.cellSeed, 0x5A6Eu)),
                                            0.0f, float(sp->maxLifespanYr));
            const double life0 = Core::VoxFound::lifespanOf(*sp, Core::VoxFound::floraHash(c.cellSeed, 0));
            if (c.dead) {
                // a dead tree (§2.7): dead for a hashed part of its decay time
                const double yd = (map.deadYearsLo + (map.deadYearsHi - map.deadYearsLo) *
                                   Core::VoxFound::floraHash01(c.cellSeed, 0xDEADu)) *
                                  Core::VoxFound::decayDurationOf(*sp, life0);
                c.age0 = float(life0 + yd);
            } else if (!m_floraRegrowth) {
                // §2.7: with regrowth off a new world never shows a gone / empty cell the same world with regrowth
                // on would fill -- the stand age stays below this individual's lifespan
                c.age0 = std::min(c.age0, float(life0 * 0.999));
            }
            c.radius = std::clamp(map.crownFactor * float(Core::VoxFound::crownRadiusAt(*sp, std::min<double>(c.age0, life0))),
                                  map.minFactor * c.spacing, map.maxFactor * c.spacing);
        } else {
            c.radius = float(c.spacing);
        }
        c.ok = true;
        return c;
    };
    // memoized within one planFlora call (FloraPlanMemoScope): a pure function, so a cache cannot change results
    Cand scratch;
    auto cand = [&](int x, int z) -> const Cand& {
        if (!t_memo || g_floraPlanReference) { scratch = candidate(x, z); return scratch; }
        const CellKey k{x, z, layerIdx};
        auto it = t_memo->cells.find(k);
        if (it == t_memo->cells.end()) it = t_memo->cells.emplace(k, candidate(x, z)).first;
        return it->second;
    };

    // O65 (pm_chain720.txt, merged onto forge-v2): a caller that keeps only some plants says which BEFORE the column
    // is sampled. Exact: a placement's position is this jittered site, and no other cell reads this cell's RESULT.
    if (m_floraKeepAt) {
        int kjx = 0, kjz = 0;
        siteOf(cx, cz, kjx, kjz);
        if (!(*m_floraKeepAt)(kjx, kjz)) return false;
    }
    const Cand me = cand(cx, cz);
    if (!me.ok) return false;
    {
        // §3.11: forge-v2's site gate -- today's gate SET (no cliff Stone, alpine Snow, road), with water read ONLY
        // through the planned-water adapter (no sea level, no baked lake); each species' own water relation decides
        const ColumnSample col = sampleColumn(me.jx, me.jz);
        const FloraSpecies* sp = table.find(me.species);
        const PlannedWaterColumn w = plannedWaterAt(me.jx, me.jz);
        if (col.roadClass > 0) return false;
        if (m_worldForge) {
            const WorldForgePlan::RoadHit rh = m_worldForge->roadAt(float(me.jx), float(me.jz));
            if (rh.cls > 0 && rh.dist <= WorldForgePlan::roadHalfWidth(rh.cls) + 2.0f) return false;
        }
        if (m_corridors) {   // M4a: the macro-fidelity corridor stamp keeps its shoulder clear too (merged from the port)
            int cls = 0;
            const float d = m_corridors->distanceToCorridorU(float(me.jx), float(me.jz), &cls);
            if (cls > 0 && d <= WorldForgePlan::roadHalfWidth(cls) + 2.0f) return false;
        }
        if (siteFloraGated(me.jx, me.jz)) return false;   // M6-8a: a planned settlement's parcels and ways (recipe opt-in)
        if (layerIdx != kAquaticLayer) {
            if (col.surfaceMat == "Stone" || col.surfaceMat == "Snow" || col.riverOrder > 0) return false;
        } else if (col.surfaceMat == "Snow") {
            // phase 6 (found by TerrainBiomeTest once pool-v1 was gone): an alpine lake ON the permanent snow cap
            // (above the treeline) grows no lilies / pondweed -- the snow-cap gate holds for aquatics too; a rocky
            // (Stone) lakebed stays allowed
            return false;
        }
        if (sp && !floraWaterFits(*sp, w)) return false;   // land: no water (+ riparian band); aquatic: depth + flow
    }
    // SYMMETRIC age-dependent spacing (§3.5): A and B compete when their distance <= max(R_A, R_B); the higher
    // priority wins (ties: the pool planner's order). The search window is the largest possible radius.
    const uint32_t psalt = (seed ^ 0x9E3779B9u) + lsalt;
    const uint32_t p = hash2(cx, cz, psalt);
    // the search window: the largest radius ANY biome's layer can produce (so a neighbour in a sparser biome that can
    // reach this cell is always looked at -- the rule stays symmetric across biome borders)
    int maxSpacing = 2;
    if (layerIdx == kAquaticLayer) maxSpacing = std::max(maxSpacing, map.aquatic.spacing);
    else for (const auto& b : m_biomes) {
        if (layerIdx == 0) maxSpacing = std::max(maxSpacing, b.floraSpacing);
        else if (layerIdx - 1 < int(b.extraFloraLayers.size()))
            maxSpacing = std::max(maxSpacing, b.extraFloraLayers[size_t(layerIdx - 1)].spacing);
    }
    const float rMax = map.maxFactor * float(maxSpacing);
    const int W = int(std::ceil((rMax + kFloraGrid) / kFloraGrid));
    auto beats = [&](int nx, int nz) {
        const uint32_t q = hash2(nx, nz, psalt);
        return q > p || (q == p && (nz < cz || (nz == cz && nx < cx)));
    };
    if (g_floraPlanReference) {
        // the reference: one pass over the window, every neighbour's candidate computed afresh (no memo)
        for (int nz = cz - W; nz <= cz + W; ++nz)
            for (int nx = cx - W; nx <= cx + W; ++nx) {
                if ((nx == cx && nz == cz) || !beats(nx, nz)) continue;
                int njx, njz;
                siteOf(nx, nz, njx, njz);
                const float d = std::hypot(float(njx - me.jx), float(njz - me.jz));
                if (d <= me.radius) return false;
                if (d > rMax) continue;
                const Cand n = candidate(nx, nz);
                if (n.ok && d <= n.radius) return false;
            }
    } else {
    // pass 1 (cheap: no candidate): a higher-priority neighbour inside MY radius
    const int Wme = int(std::ceil((me.radius + kFloraGrid) / kFloraGrid));
    for (int nz = cz - Wme; nz <= cz + Wme; ++nz)
        for (int nx = cx - Wme; nx <= cx + Wme; ++nx) {
            if ((nx == cx && nz == cz) || !beats(nx, nz)) continue;
            int njx, njz;
            siteOf(nx, nz, njx, njz);
            if (std::hypot(float(njx - me.jx), float(njz - me.jz)) <= me.radius) return false;
        }
    // pass 2: a higher-priority neighbour whose OWN radius reaches me (its candidate, from its own position)
    for (int nz = cz - W; nz <= cz + W; ++nz)
        for (int nx = cx - W; nx <= cx + W; ++nx) {
            if ((nx == cx && nz == cz) || !beats(nx, nz)) continue;
            int njx, njz;
            siteOf(nx, nz, njx, njz);
            const float d = std::hypot(float(njx - me.jx), float(njz - me.jz));
            if (d <= me.radius || d > rMax) continue;   // inside my radius was pass 1
            const Cand& n = cand(nx, nz);
            if (n.ok && d <= n.radius) return false;
        }
    }
    // density thinning of the spacing-separated winners (the pool planner's hash)
    if (u01(hash2(me.jx, me.jz, seed ^ (0xC3u + lsalt))) >= me.density) return false;
    // ground footprint (§3.11): the stem column passed the full gate above; the plant's ground-level wood (flared
    // trunk, root spurs, shrub stems) must not stand in a river, on a road or in water either
    if (const FloraSpecies* sp = layerIdx == kAquaticLayer ? nullptr : table.find(me.species)) {
        const double gr = Core::VoxFound::floraGroundRadiusM(*sp, std::min<double>(me.age0, sp->maxLifespanYr));
        const double reach = gr + 0.75;   // a wood cell within gr of the stem centre lies in a column whose centre is
        const int ri = int(std::ceil(reach));   // within gr + sqrt(2)/2
        for (int dz = -ri; dz <= ri; ++dz)
            for (int dx = -ri; dx <= ri; ++dx) {
                if ((dx == 0 && dz == 0) || double(dx * dx + dz * dz) > reach * reach) continue;
                if (floraFootprintGated(me.jx + dx, me.jz + dz)) return false;
            }
    }

    const ColumnSample col = sampleColumn(me.jx, me.jz);
    out = FloraPlacement{me.item, me.jx, col.surfaceY, me.jz};
    out.forge = true;
    out.species = me.species;
    out.leafMat = me.leafMat;
    out.cellSeed = me.cellSeed;
    out.age0 = me.age0;
    out.cellX = cx;
    out.cellZ = cz;
    out.layer = layerIdx;
    out.waterDepth = me.waterDepth;
    return true;
}

}  // namespace Phyxel
