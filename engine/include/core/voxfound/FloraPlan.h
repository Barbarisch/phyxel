#pragma once
// docs/TreeSystemPlan.md §3.5 / §3.8 (phase 2a): forge-v2 flora planning data -- the template -> species map, the
// stand-age field and the symmetric age-dependent spacing. The planner itself is WorldGenerator::floraCellLayerForge
// (defined in voxfound/FloraPlan.cpp so WorldGenerator.cpp stays small, §8).
#include <cstdint>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace Phyxel {

/// resources/flora_species_map.json, parsed (snapshotted into a forge-v2 world's recipe).
struct FloraSpeciesMapData {
    struct Entry { std::string species, leafMat; };
    std::map<std::string, Entry> templates;          // biomes.json item -> species (+ look override)
    std::vector<std::string> deadTemplates;          // items that are a DEAD plant of the biome's dead species
    std::map<std::string, std::string> deadSpeciesByBiome;
    std::string deadDefaultSpecies = "oak";
    float deadYearsLo = 0.0f, deadYearsHi = 0.6f;    // fraction of the species' decay duration
    float layer0AgeLo = 0.05f, layer0AgeHi = 0.6f;   // stand age, fraction of maxLifespan (ART-DIRECTION)
    float understoryAgeLo = 0.2f, understoryAgeHi = 1.0f;
    float crownFactor = 0.9f, minFactor = 0.6f, maxFactor = 2.5f;   // spacing radius (ART-DIRECTION)
    float ageFieldCellM = 160.0f;
    /// forge-v2-only items appended to a biome layer's weighted pick (layer 0 = the biome's own flora)
    struct Addition { std::string biome; int layer = 0; std::vector<std::pair<std::string, int>> items; };
    std::vector<Addition> additions;
    /// §3.9 the aquatic layer (forge-v2 only): its own spacing / density; each cell picks among the items whose water
    /// rules fit its column (floraWaterFits), by the items' weights
    struct AquaticLayer { int spacing = 0; float density = 0.0f; std::vector<std::pair<std::string, int>> items; };
    AquaticLayer aquatic;
    const std::vector<std::pair<std::string, int>>* additionsFor(const std::string& biome, int layer) const;
    std::string text;
    bool parse(const std::string& jsonText, std::string* err = nullptr);
    /// item -> (species, leafMat, dead). Unknown item: species = the item name itself (a species id used directly).
    Entry resolve(const std::string& item, const std::string& biome, bool& dead) const;
};

/// One planFlora call's memo of forge-v2 cell candidates on this thread (a candidate is pure in (cell, layer, recipe);
/// the symmetric spacing reads every neighbour's within the window, so without it each column is resampled hundreds
/// of times). Scoped to the call: no state survives it.
struct FloraPlanMemoScope {
    FloraPlanMemoScope();
    /// the planning window (columns, inclusive): the planned water is fetched ONCE for it (enlarged), §3.9
    FloraPlanMemoScope(int x0, int z0, int x1, int z1);
    ~FloraPlanMemoScope();
    FloraPlanMemoScope(const FloraPlanMemoScope&) = delete;
    FloraPlanMemoScope& operator=(const FloraPlanMemoScope&) = delete;
private:
    bool m_owner = false;
};

/// Test hook: plan with the plain single-pass, unmemoized reference planner (FloraPlan.MemoizedPlannerEqualsTheReference).
void floraPlanReferenceModeForTest(bool on);

/// The stand-age field (§3.5): smooth value noise of world position in [0, 1], seeded by the world seed. Pure.
float floraStandAgeField(float x, float z, uint32_t worldSeed, float cellM);

}  // namespace Phyxel
