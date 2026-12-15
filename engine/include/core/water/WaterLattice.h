#pragma once

// Production water shares the voxel foundation's canonical 1/8 m lattice.
// Keep one definition for physics, occupancy, ripples, records, reaches, and shore water.
namespace Phyxel::Core::Water {

inline constexpr int kWaterCellsPerMeter = 8;
inline constexpr float kWaterCellSizeM = 1.0f / static_cast<float>(kWaterCellsPerMeter);

}  // namespace Phyxel::Core::Water
