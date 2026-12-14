#pragma once
// docs/VoxelFoundationPlan.md F7.3b (section 4.4; prediction docs/evidence/voxfound_f7_prediction.txt O1-O5) -- the
// light occupancy (LightingPipeline.md D / F, R8: the micro-resolution pool the probe field and the light visibility walk
// read) built from the new store.
//
// One engine chunk's BlockStore (256^3 voxels of 1/8 m) -> ChunkLightOccupancy (32^3 cubes, 8^3 native cells each):
// a cube (one 8^3 block) with 512 solid voxels is SOLID, 0 is empty, otherwise MIXED with one occupancy bit per source
// voxel. There is no 8-to-9 resampling: a rendered 1/8-m voxel is exactly one lighting occluder cell.

#include "core/voxfound/StorageLab.h"
#include "graphics/VoxelLightOccupancy.h"

namespace Phyxel::Core::VoxFound {

Graphics::ChunkLightOccupancy lightOccupancyOf(const BlockStore& store);

}  // namespace Phyxel::Core::VoxFound
