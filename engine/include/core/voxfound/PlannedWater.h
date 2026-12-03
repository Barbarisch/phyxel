#pragma once
// docs/TreeSystemPlan.md §3.9 / §3.11 (phase 2c): flora reads water through exactly ONE block query -- the planned
// water (never seaLevelY, kSeaLevelY, HydrologyMap or the runtime water) -- and places each species by its rules.
#include <cstdint>
#include <vector>

namespace Phyxel {
class WorldGenerator;
namespace Core::VoxFound { struct FloraSpecies; }

/// How far the adapter searches for water around a column (m). Bounds the block enlargement: a 32 m chunk + the 28-32 m
/// flora margin + this reach stays inside the column cache (WorldGenerator.h kColumnCacheMax). <= 24 by construction.
constexpr int kFloraWaterReach = 16;
/// 2d.4: windows (the request enlarged by the reach) over this side read water as direct sub-blocks of
/// kFloraWaterSubBlockM (the far tier's tiles); smaller ones compose the generator's memoized chunk tiles.
constexpr int kFloraWaterDirectAboveM = 160;
constexpr int kFloraWaterSubBlockM = 112;
/// an aquatic plant needs at least one voxel (1/8 m) of water over the ground (decision, phase 2c)
constexpr float kFloraMinWaterDepthM = 1.0f / 8.0f;
static_assert(kFloraWaterReach <= 24, "kFloraWaterReach > 24 m outgrows the column cache that waterSpansForBlock "
                                      "relies on (docs/TreeSystemPlan.md §3.9)");

struct PlannedWaterColumn {
    bool hasWater = false;
    float surfaceY = 0.0f;      // the water's surface (world Y), when hasWater
    float depth = 0.0f;         // surface - bed (m), when hasWater
    bool flowing = false;       // a carved river (order >= 3); else still (lake, sea, pond)
    float distanceToWater = float(kFloraWaterReach);   // m to the nearest water column (0 in water), capped at the reach
};

/// The planned water of the columns [minX, minX + w) x [minZ, minZ + d). One waterSpansForBlock over the block
/// enlarged by kFloraWaterReach (the distance search's reach); kWaterBlockMargin is untouched.
struct PlannedWaterBlock {
    int minX = 0, minZ = 0, w = 0, d = 0;
    std::vector<PlannedWaterColumn> cols;
    bool contains(int x, int z) const { return x >= minX && z >= minZ && x < minX + w && z < minZ + d; }
    const PlannedWaterColumn& at(int x, int z) const { return cols[size_t(z - minZ) * size_t(w) + size_t(x - minX)]; }
};
PlannedWaterBlock plannedWaterForBlock(WorldGenerator& gen, int minX, int minZ, int w, int d);

/// §3.11's water relation of a species at a column: aquatic -> in water, inside its depth band, flow allowed ("still"
/// and "still_or_slow" = still water only: the plan's water knows still and flowing, not slow); land -> no water, and
/// within its riparian band if it has one.
bool floraWaterFits(const Core::VoxFound::FloraSpecies& s, const PlannedWaterColumn& w);

}  // namespace Phyxel
