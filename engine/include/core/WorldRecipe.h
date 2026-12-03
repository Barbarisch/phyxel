#pragma once

#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>
#include <cstdint>
#include <nlohmann/json.hpp>

#include "core/WorldConstants.h"
#include "core/WorldForgeParams.h"

namespace Phyxel {

/// Per-world generation recipe, persisted in world.db (world_meta key "recipe").
/// Captures the per-world TUNING — seed, biome size, extremeness, flora — that overrides
/// the shared biome *category* library (resources/biomes.json). Once written, the DB is the
/// runtime source of truth for a world (reproducible, immune to global config edits).
/// See docs/WorldModel.md. Header-only so the engine glob needs no reconfigure.
struct WorldRecipe {
    struct FloraItem {
        std::string templateName;
        int weight = 1;
    };
    // An additional vegetation band with its own spacing/density (sparse giants over a dense
    // understory). Mirrors WorldGenerator::Biome::FloraLayer for persistence.
    struct FloraLayerTune {
        float density = 0.0f;
        int   spacing = 6;
        std::string mode = "pool";
        float fullness = 0.85f;
        std::vector<FloraItem> items;
        float ageMin = -1.0f, ageMax = -1.0f;   // forge-v2 stand age, fraction of the species' maxLifespan (-1 = default)
    };
    struct BiomeTune {
        std::string name;
        float heightScale = 1.0f;          // terrain extremeness for this biome
        std::string floraMode = "pool";    // "pool" (stamp templates) | "procedural" (generate)
        float floraFullness = 0.85f;       // canopy density for procedural generation
        float floraDensity = 0.0f;
        int   floraSpacing = 6;
        std::vector<FloraItem> flora;            // layer 0
        std::vector<FloraLayerTune> extraLayers; // additional bands
        float floraAgeMin = -1.0f, floraAgeMax = -1.0f;   // layer 0 stand age (forge-v2), -1 = default
    };

    // A control point of the continentalness → base-elevation shaping spline (the "how tall"
    // art-direction curve; see WorldGenerator::m_continentalHeightSpline). x = continentalness [0,1],
    // y = base world-Y. Empty heightSpline → the engine's default ramp.
    struct SplinePoint {
        float x = 0.0f;
        float y = 0.0f;
    };

    int version = 1;
    uint32_t seed = 0;
    std::string type = "Perlin";
    float climateFrequency = 0.002f;       // biome size (lower = bigger biomes)
    // Sea level the world was BAKED against (hydrology outlet + seabed/altitude material gates).
    // Sourced from game.json `water.seaLevel` on first load, then persisted here — the terrain
    // carve and the water table are only coherent with the level they were generated for, so the
    // stored value wins over a later game.json edit (the loader WARNs on a mismatch).
    float seaLevelY = Core::kSeaLevelY;
    std::vector<BiomeTune> biomes;
    std::vector<SplinePoint> heightSpline; // continentalness → base elevation; empty = engine default
    // WorldForge world-scale plan params (docs/WorldForge.md). Disabled by default; a
    // disabled block writes NO key, so legacy recipe JSON stays byte-identical.
    WorldForgeParams worldforge;
    // WaterCore.md 25.22 (H1c): creek beds carved to the 1/3 m grid by ROUNDING DOWN the continuous height (the water
    // flows on that height, option (a), 25.21). A world made before the carve has no key -> false, so its unsaved chunks
    // regenerate with the shelf its saved ones have; new worlds get it from makeRecipe(). Written only when true.
    bool creekCarve = false;
    // WaterCore.md 51.12: a carved (order >= 3) channel drains the bake basin it crosses - the basin's level becomes the river's
    // surface where the channel leaves it. Changes the bake's lake levels, so a world made before it has no key -> false (its
    // unsaved chunks must agree with its saved lakes); new worlds get it from makeRecipe(). Written only when true.
    bool carveDrainsBasins = false;
    // WaterCore.md 51.13 (step 2): NO WALL OF WATER. The hydrology bake floods each cell's MINIMUM of the generated surface
    // (sampled every bakeMinStride m) instead of the coarse base + relief, and the terrain gets the SHORE GUARANTEE: a column in a
    // dry cell beside water whose top is below that water is raised to it. Changes lakes and terrain, so absent -> false (old
    // worlds keep what they saved); new worlds get it from makeRecipe(). Written only when true. (Step 1's corner sample, which
    // never shipped on, was this flag's first meaning.)
    bool bakeFloodsTerrain = false;
    // 51.13: the spacing (m) of the samples a cell's minimum is taken from. Persisted: it decides lake levels and how much the shore
    // guarantee lifts, so a later default must never silently change an existing world. Written with bakeFloodsTerrain.
    int bakeMinStride = 8;
    // WaterCore.md 51.14: RIVERS HOLD LEVEL WATER. A carved channel's water stands at the relief-free valley floor (level across the
    // channel, smooth along it) and its bed is carved at least 1/3 m below that, instead of D4's film draped 1 m over the ground. It
    // changes terrain (river beds, a few banks) and the bake (the cell minima see the beds), so absent -> false; new worlds get it
    // from makeRecipe(). Written only when true.
    bool levelRivers = false;
    // WaterCore.md 58.5 (54.2's call): a generated river's stage FALLS downstream (never rises) - the running minimum of the valley
    // floor along the channel from its sources. Changes river levels (a few tenths of a metre in places), so absent -> false; new
    // worlds get it from makeRecipe(). Written only when true.
    bool fallingRiverStage = false;
    // docs/TreeSystemPlan.md §3.8: the flora generator. A recipe WITHOUT the "flora" key is "pool-v1" (static templates,
    // byte-identical to the worlds made before it); new worlds write "forge-v2" (the age-aware model). The species table is
    // snapshotted into the recipe (resources/tree_growth.json text) so editing the global file never changes a world.
    // regrowth is a creation-time value (§2.7), independent of the growth mode.
    std::string floraGenerator = "pool-v1";
    bool floraRegrowth = true;
    std::string floraGrowthMode = "frozen";      // frozen | clock | scripted (§3.4)
    float floraYearsPerDay = 1.0f;
    int floraMaxDaysPerStep = 3650;
    std::string floraSpeciesJson;                // tree_growth.json text (forge-v2)
    std::string floraSpeciesMapJson;             // resources/flora_species_map.json text (forge-v2)
    bool floraInvalid = false;                   // the recipe's flora block did not parse: flora OFF
    std::string floraRawJson;                    // that block VERBATIM: toJson writes it back (a rewrite never destroys it)
    int floraGeneratorVersion = 0;               // kFloraGeneratorVersion the world was made with (forge-v2)
    /// docs/TreeSystemPlan.md §4 (phase 3.5) "paint stand age": rectangles (world metres, inclusive) whose implicit
    /// plants take their age at G = 0 from [minYears, maxYears] (the plant's own hash picks within it); later wins.
    struct FloraStandAgeOverride { int x0 = 0, z0 = 0, x1 = 0, z1 = 0; float minYears = 0, maxYears = 0; };
    std::vector<FloraStandAgeOverride> floraStandAgeOverrides;

    /// pool-v1: no flora block and no forge-only stand ages -- a pool-v1 recipe is the pre-2a JSON
    void pinFloraPoolV1() {
        floraGenerator = "pool-v1";
        floraSpeciesJson.clear();
        floraSpeciesMapJson.clear();
        floraGeneratorVersion = 0;
        floraStandAgeOverrides.clear();
        for (auto& b : biomes) {
            b.floraAgeMin = b.floraAgeMax = -1.0f;
            for (auto& L : b.extraLayers) L.ageMin = L.ageMax = -1.0f;
        }
    }

    std::string toJson() const {
        nlohmann::json root;
        root["version"] = version;
        root["seed"] = seed;
        root["type"] = type;
        root["climateFrequency"] = climateFrequency;
        root["seaLevelY"] = seaLevelY;
        nlohmann::json barr = nlohmann::json::array();
        for (const auto& b : biomes) {
            nlohmann::json items = nlohmann::json::array();
            for (const auto& f : b.flora)
                items.push_back({{"template", f.templateName}, {"weight", f.weight}});
            nlohmann::json layers = nlohmann::json::array();
            for (const auto& L : b.extraLayers) {
                nlohmann::json litems = nlohmann::json::array();
                for (const auto& f : L.items)
                    litems.push_back({{"template", f.templateName}, {"weight", f.weight}});
                nlohmann::json lj = {{"mode", L.mode}, {"fullness", L.fullness},
                                     {"density", L.density}, {"spacing", L.spacing},
                                     {"items", litems}};
                if (L.ageMin >= 0.0f) lj["standAge"] = {L.ageMin, L.ageMax};   // forge-v2 only (pinFloraPoolV1 clears it)
                layers.push_back(lj);
            }
            nlohmann::json bj = {
                {"name", b.name},
                {"extremeness", {{"heightScale", b.heightScale}}},
                {"flora", {{"mode", b.floraMode}, {"fullness", b.floraFullness},
                           {"density", b.floraDensity}, {"spacing", b.floraSpacing},
                           {"items", items}}},
                {"floraLayers", layers},
            };
            if (b.floraAgeMin >= 0.0f) bj["flora"]["standAge"] = {b.floraAgeMin, b.floraAgeMax};
            barr.push_back(bj);
        }
        root["biomes"] = barr;
        if (!heightSpline.empty()) {
            nlohmann::json sp = nlohmann::json::array();
            for (const auto& p : heightSpline) sp.push_back({{"x", p.x}, {"y", p.y}});
            root["heightSpline"] = sp;
        }
        if (worldforge.enabled) root["worldforge"] = worldforge.toJson();
        if (creekCarve) root["creekCarve"] = true;
        if (carveDrainsBasins) root["carveDrainsBasins"] = true;
        if (bakeFloodsTerrain) { root["bakeFloodsTerrain"] = true; root["bakeMinStride"] = bakeMinStride; }
        if (levelRivers) root["levelRivers"] = true;
        if (fallingRiverStage) root["fallingRiverStage"] = true;
        if (floraGenerator != "pool-v1") {   // pool-v1 writes no key: legacy recipes stay byte-identical
            nlohmann::json fl = {{"generator", floraGenerator}, {"regrowth", floraRegrowth},
                                 {"growth", {{"mode", floraGrowthMode}, {"yearsPerDay", floraYearsPerDay},
                                             {"maxDaysPerStep", floraMaxDaysPerStep}}}};
            if (floraGeneratorVersion > 0) fl["generatorVersion"] = floraGeneratorVersion;
            if (!floraStandAgeOverrides.empty()) {
                nlohmann::json ov = nlohmann::json::array();
                for (const auto& o : floraStandAgeOverrides) ov.push_back({o.x0, o.z0, o.x1, o.z1, o.minYears, o.maxYears});
                fl["standAgeOverrides"] = ov;
            }
            // an unparseable snapshot is kept as a STRING (never dropped: dropping it made apply read the global file)
            if (!floraSpeciesJson.empty()) {
                try { fl["species"] = nlohmann::json::parse(floraSpeciesJson); } catch (...) { fl["species"] = floraSpeciesJson; }
            }
            if (!floraSpeciesMapJson.empty()) {
                try { fl["map"] = nlohmann::json::parse(floraSpeciesMapJson); } catch (...) { fl["map"] = floraSpeciesMapJson; }
            }
            root["flora"] = fl;
        }
        if (floraInvalid && !floraRawJson.empty())   // a malformed block round-trips verbatim (still flora OFF)
            root["flora"] = nlohmann::json::parse(floraRawJson);
        return root.dump(2);
    }

    /// `o.standAge` when it is two numbers (malformed: ignored -- it must never throw out of the biome parse, which
    /// would drop the flora block and demote a forge-v2 world to pool-v1)
    static bool standAgePair(const nlohmann::json& o, float& lo, float& hi) {
        if (!o.contains("standAge")) return false;
        const auto& a = o["standAge"];
        if (!a.is_array() || a.size() != 2 || !a[0].is_number() || !a[1].is_number()) return false;
        const float l = a[0].get<float>(), h = a[1].get<float>();
        if (!std::isfinite(l) || !std::isfinite(h) || l < 0.0f || l > h) return false;   // 0 <= lo <= hi, or ignored
        lo = l;
        hi = h;
        return true;
    }

    static WorldRecipe fromJson(const std::string& s) {
        WorldRecipe r;
        try {
            nlohmann::json root = nlohmann::json::parse(s);
            // docs/TreeSystemPlan.md §3.8: the flora block FIRST, on its own -- absent -> pool-v1; present but
            // malformed -> forge-v2 marked invalid (flora OFF at apply), never a half-parsed recipe
            if (root.contains("flora")) {
                const auto& fl = root["flora"];
                try {
                    r.floraGenerator = fl.at("generator").get<std::string>();
                    if (r.floraGenerator != "pool-v1" && r.floraGenerator != "forge-v2")
                        throw std::runtime_error("unknown flora generator " + r.floraGenerator);
                    r.floraRegrowth = fl.value("regrowth", true);
                    if (fl.contains("growth")) {
                        r.floraGrowthMode = fl["growth"].value("mode", std::string("frozen"));
                        r.floraYearsPerDay = fl["growth"].value("yearsPerDay", 1.0f);
                        r.floraMaxDaysPerStep = fl["growth"].value("maxDaysPerStep", 3650);
                    }
                    r.floraGeneratorVersion = fl.value("generatorVersion", 0);
                    if (fl.contains("standAgeOverrides"))
                        for (const auto& o : fl.at("standAgeOverrides")) {
                            if (!o.is_array() || o.size() != 6) throw std::runtime_error("standAgeOverrides entry");
                            r.floraStandAgeOverrides.push_back({o[0].get<int>(), o[1].get<int>(), o[2].get<int>(),
                                                                o[3].get<int>(), o[4].get<float>(), o[5].get<float>()});
                        }
                    if (fl.contains("species"))
                        r.floraSpeciesJson = fl["species"].is_string() ? fl["species"].get<std::string>() : fl["species"].dump();
                    if (fl.contains("map"))
                        r.floraSpeciesMapJson = fl["map"].is_string() ? fl["map"].get<std::string>() : fl["map"].dump();
                } catch (...) {
                    r.floraGenerator = "forge-v2";
                    r.floraInvalid = true;
                    r.floraRawJson = fl.dump();
                    r.floraSpeciesJson.clear();
                    r.floraSpeciesMapJson.clear();
                }
            }
            r.version = root.value("version", 1);
            r.seed = root.value("seed", 0u);
            r.type = root.value("type", std::string("Perlin"));
            r.climateFrequency = root.value("climateFrequency", 0.002f);
            // Missing key (recipes persisted before seaLevel plumbing) → the engine default the
            // old bake actually used, so legacy worlds keep byte-identical behavior.
            r.seaLevelY = root.value("seaLevelY", Core::kSeaLevelY);
            if (root.contains("biomes") && root["biomes"].is_array()) {
                for (const auto& b : root["biomes"]) {
                    BiomeTune bt;
                    bt.name = b.value("name", "");
                    if (b.contains("extremeness"))
                        bt.heightScale = b["extremeness"].value("heightScale", 1.0f);
                    if (b.contains("flora")) {
                        const auto& f = b["flora"];
                        bt.floraMode = f.value("mode", std::string("pool"));
                        bt.floraFullness = f.value("fullness", 0.85f);
                        bt.floraDensity = f.value("density", 0.0f);
                        bt.floraSpacing = f.value("spacing", 6);
                        if (f.contains("items") && f["items"].is_array())
                            for (const auto& it : f["items"])
                                bt.flora.push_back({it.value("template", ""), it.value("weight", 1)});
                        if (standAgePair(f, bt.floraAgeMin, bt.floraAgeMax)) {}   // ignored unless two numbers
                    }
                    if (b.contains("floraLayers") && b["floraLayers"].is_array()) {
                        for (const auto& lj : b["floraLayers"]) {
                            FloraLayerTune L;
                            L.mode = lj.value("mode", std::string("pool"));
                            L.fullness = lj.value("fullness", 0.85f);
                            L.density = lj.value("density", 0.0f);
                            L.spacing = lj.value("spacing", 6);
                            if (lj.contains("items") && lj["items"].is_array())
                                for (const auto& it : lj["items"])
                                    L.items.push_back({it.value("template", ""), it.value("weight", 1)});
                            if (standAgePair(lj, L.ageMin, L.ageMax)) {}
                            if (!L.items.empty()) bt.extraLayers.push_back(std::move(L));
                        }
                    }
                    r.biomes.push_back(std::move(bt));
                }
            }
            if (root.contains("heightSpline") && root["heightSpline"].is_array())
                for (const auto& p : root["heightSpline"])
                    r.heightSpline.push_back({p.value("x", 0.0f), p.value("y", 0.0f)});
            if (root.contains("worldforge"))
                r.worldforge = WorldForgeParams::fromJson(root["worldforge"]);
            r.creekCarve = root.value("creekCarve", false);
            r.carveDrainsBasins = root.value("carveDrainsBasins", false);
            r.bakeFloodsTerrain = root.value("bakeFloodsTerrain", false);
            r.bakeMinStride = root.value("bakeMinStride", 8);
            r.levelRivers = root.value("levelRivers", false);
            r.fallingRiverStage = root.value("fallingRiverStage", false);
        } catch (...) {
            // Bad/empty input -> caller falls back to synthesizing from the category library.
        }
        return r;
    }
};

/// The flora generator a NEW world gets when its definition does not ask. pool-v1 until phase 2d (far tiers per plant)
/// lands: before it, forge-v2 worlds draw far trees from the old templates (seedlings / dead / gone plants as full-size
/// impostors, forge-only species with none) -- docs/TreeSystemPlan.md Progress, phase-2a decisions. Phase 2d flips it.
inline constexpr const char* kFloraNewWorldDefault = "pool-v1";

/// docs/TreeSystemPlan.md §3.8: the flora generator of a world's FIRST recipe. `requested`: the game definition's
/// world.floraGenerator ("" = the default). `hasSavedChunks`: the world.db already holds generated chunks (a world made
/// before recipes existed -- they carry pool-v1 flora, so it stays pool-v1 whatever is asked).
inline std::string floraGeneratorForNewWorld(const std::string& requested, bool hasSavedChunks) {
    if (hasSavedChunks) return "pool-v1";
    if (requested == "pool-v1" || requested == "forge-v2") return requested;
    return kFloraNewWorldDefault;
}

} // namespace Phyxel
