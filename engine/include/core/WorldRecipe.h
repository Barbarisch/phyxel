#pragma once

#include "core/WorldSheet.h"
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
    // M2e: mean annual runoff (mm/yr) turning a catchment into a spring discharge (Q = R·A). The
    // humid eastern-US range is ~250–1400 mm/yr (USGS HA-710 / WRI 88-4094, §10 F4f, range only);
    // 500 is a DESIGN default inside it, a recipe field so a world owns its climate.
    float runoffMmPerYear = 500.0f;
    // M1 World Sheet (docs/WorldForgeV2Plan.md 5 M1, D10): a version >= 2 recipe serves Layer-0 from
    // the macro/meso sheet; version 1 keeps the analytic source byte-for-byte. Written only at
    // version >= 2 so legacy recipe JSON stays identical. Units in SheetParams' field comments.
    SheetParams sheet;
    static nlohmann::json sheetToJson(const SheetParams& s) {
        return {{"macroCellU", s.macroCellU}, {"continentCells", s.continentCells},
                {"mesoCellU", s.mesoCellU}, {"mesoTileCells", s.mesoTileCells},
                {"mesoSteps", s.mesoSteps}, {"diffusion", s.diffusion},
                {"talusSlope", s.talusSlope}, {"thermalRate", s.thermalRate},
                {"pagerTiles", s.pagerTiles},
                {"erosionSteps", s.erosionSteps}, {"erosionDt", s.erosionDt}, {"erosionK", s.erosionK},
                {"erosionM", s.erosionM}, {"erosionUpliftMax", s.erosionUpliftMax},
                {"erosionMaxSlope", s.erosionMaxSlope},
                {"upliftMask", upliftMaskToJson(s)}};
    }
    static nlohmann::json upliftMaskToJson(const SheetParams& s) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& b : s.upliftMask)
            arr.push_back({{"x", b.x}, {"z", b.z}, {"radiusU", b.radiusU}, {"deltaU", b.deltaU}});
        return arr;
    }
    static SheetParams sheetFromJson(const nlohmann::json& j) {
        SheetParams s;
        s.macroCellU     = j.value("macroCellU", s.macroCellU);
        s.continentCells = j.value("continentCells", s.continentCells);
        s.mesoCellU      = j.value("mesoCellU", s.mesoCellU);
        s.mesoTileCells  = j.value("mesoTileCells", s.mesoTileCells);
        s.mesoSteps      = j.value("mesoSteps", s.mesoSteps);
        s.diffusion      = j.value("diffusion", s.diffusion);
        s.talusSlope     = j.value("talusSlope", s.talusSlope);
        s.thermalRate    = j.value("thermalRate", s.thermalRate);
        s.pagerTiles     = j.value("pagerTiles", s.pagerTiles);
        s.erosionSteps     = j.value("erosionSteps", s.erosionSteps);
        s.erosionDt        = j.value("erosionDt", s.erosionDt);
        s.erosionK         = j.value("erosionK", s.erosionK);
        s.erosionM         = j.value("erosionM", s.erosionM);
        s.erosionUpliftMax = j.value("erosionUpliftMax", s.erosionUpliftMax);
        s.erosionMaxSlope  = j.value("erosionMaxSlope", s.erosionMaxSlope);
        if (j.contains("upliftMask") && j["upliftMask"].is_array())
            for (const auto& b : j["upliftMask"]) {
                SheetParams::UpliftBump u;
                u.x = b.value("x", 0.0f); u.z = b.value("z", 0.0f);
                u.radiusU = b.value("radiusU", u.radiusU); u.deltaU = b.value("deltaU", 0.0f);
                s.upliftMask.push_back(u);
            }
        return SheetParams::clamped(s);   // the clamped copy is what the generator runs with
    }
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
                layers.push_back({{"mode", L.mode}, {"fullness", L.fullness},
                                  {"density", L.density}, {"spacing", L.spacing},
                                  {"items", litems}});
            }
            barr.push_back({
                {"name", b.name},
                {"extremeness", {{"heightScale", b.heightScale}}},
                {"flora", {{"mode", b.floraMode}, {"fullness", b.floraFullness},
                           {"density", b.floraDensity}, {"spacing", b.floraSpacing},
                           {"items", items}}},
                {"floraLayers", layers},
            });
        }
        root["biomes"] = barr;
        if (!heightSpline.empty()) {
            nlohmann::json sp = nlohmann::json::array();
            for (const auto& p : heightSpline) sp.push_back({{"x", p.x}, {"y", p.y}});
            root["heightSpline"] = sp;
        }
        if (worldforge.enabled) root["worldforge"] = worldforge.toJson();
        if (creekCarve) root["creekCarve"] = true;
        if (runoffMmPerYear != 500.0f) root["runoffMmPerYear"] = runoffMmPerYear;
        if (version >= 2) root["sheet"] = sheetToJson(sheet);
        if (carveDrainsBasins) root["carveDrainsBasins"] = true;
        if (bakeFloodsTerrain) { root["bakeFloodsTerrain"] = true; root["bakeMinStride"] = bakeMinStride; }
        if (levelRivers) root["levelRivers"] = true;
        if (fallingRiverStage) root["fallingRiverStage"] = true;
        return root.dump(2);
    }

    static WorldRecipe fromJson(const std::string& s) {
        WorldRecipe r;
        try {
            nlohmann::json root = nlohmann::json::parse(s);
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
            r.runoffMmPerYear = root.value("runoffMmPerYear", 500.0f);
            if (root.contains("sheet") && root["sheet"].is_object()) {
                r.sheet = sheetFromJson(root["sheet"]);
                if (r.version < 2) r.version = 2;   // a sheet block IS the version-2 contract
            }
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

} // namespace Phyxel
