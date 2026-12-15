#pragma once
// docs/TreeSystemPlan.md §3.2 / audit 3 #2: the ONE builder of the plant request the stamp draws (StorageLab.cpp).

#include "core/WorldGenerator.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"

namespace Phyxel::Core::VoxFound {

/// The plant request the stamp draws for a forge placement at `life` (species, seed, age, decay, look, water depth, and
/// its record's damage -- ONLY when the record was made on this generation: audit 3 #2). False: unknown species.
bool floraRequestFor(const WorldGenerator& gen, const WorldGenerator::FloraPlacement& p, const PlantLife& life,
                     PlantRequest& out);

}  // namespace Phyxel::Core::VoxFound
