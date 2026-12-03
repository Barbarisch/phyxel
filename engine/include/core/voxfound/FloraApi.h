#pragma once
// docs/TreeSystemPlan.md §4 (phase 3.5): the engine-side flora API, host-independent -- the editor (Application ->
// VoxFoundWorld), the standalone test host and Python call the same function. Endpoints (action names):
//   preview, state, damage, plant, growth, place_plant, stand_age   (fields and returns: the §4 table)
// Mutations update the record index, persist through the context's callbacks, and republish the records snapshot to
// the generator. Resident chunks are NOT re-stamped here (phase 4's generator write path): every response that
// changes a plant says so ("restamp": "phase 4").

#include <functional>
#include <string>

#include <nlohmann/json.hpp>

#include "core/WorldRecipe.h"
#include "core/voxfound/FloraGrowth.h"
#include "core/voxfound/FloraRecords.h"

namespace Phyxel {
class WorldGenerator;
}

namespace Phyxel::Core::VoxFound {

struct FloraApiContext {
    WorldGenerator* gen = nullptr;          // the world's generator (records / G / stand-age overrides are set on it)
    FloraRecordIndex* records = nullptr;
    FloraGrowthClock* growth = nullptr;
    WorldRecipe* recipe = nullptr;          // stand_age: the world's recipe (its override list is updated)
    std::function<void(const FloraRecord&)> saveRecord;      // persist one record (may be empty: tests)
    std::function<void(const WorldRecipe&)> saveRecipe;       // persist the recipe (may be empty)
    std::function<void()> saveGrowth;                         // persist G / params (may be empty)
    std::function<void()> recordsChanged;                     // host hook: republish to other generators
};

/// Runs one action; the response carries "error" on refusal (unknown action, missing field, no plant, ...).
nlohmann::json floraApi(FloraApiContext& c, const std::string& action, const nlohmann::json& params);

}  // namespace Phyxel::Core::VoxFound
