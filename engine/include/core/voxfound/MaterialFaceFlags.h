#pragma once

#include <cstdint>
#include <string>

namespace Phyxel {

/// Packed flags half of a VoxFound face-texture word. The low 16 bits remain
/// the atlas texture index; voxel.frag consumes these flags after vertex unpack.
uint32_t voxFoundMaterialFlags(const std::string& materialName);

/// Bit 11 of the flags half (bit 27 of the word): this (material, face) is not drawn -- a material variant's hidden
/// face (core/MaterialVariant.h). voxfound_face*.vert drops the face and clears the bit before voxel.frag (where bits
/// 11-14 are the damage value).
constexpr uint32_t kVoxFoundHiddenFaceBit = 1u << 27;

/// voxFoundMaterialFlags plus the hidden-face bit for face id `face` (0 +Z, 1 -Z, 2 +X, 3 -X, 4 +Y, 5 -Y).
uint32_t voxFoundFaceFlags(const std::string& materialName, int face);

}  // namespace Phyxel
