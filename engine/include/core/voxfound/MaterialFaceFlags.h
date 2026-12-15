#pragma once

#include <cstdint>
#include <string>

namespace Phyxel {

/// Packed flags half of a VoxFound face-texture word. The low 16 bits remain
/// the atlas texture index; voxel.frag consumes these flags after vertex unpack.
uint32_t voxFoundMaterialFlags(const std::string& materialName);

}  // namespace Phyxel
