#pragma once
// A game.json "heightfield" structure: authored 1/8 m terrain (and graded roads) as a column heightfield.
//
// Every coordinate is in 1/8 m VOXELS (the canonical world grid), never metres or cubes: the entry must say
// "units": "voxel" so a metre-valued file is refused instead of landing 8x too small.
//
//   origin {x, z}        voxel x / z of sample (0, 0)'s corner
//   size   [w, d]        samples along x and z; index = z * w + x (row-major, x fastest)
//   cell                 voxels per sample along x and z (default 1); sample (i, j) covers cell x cell columns
//   base_y               the lowest solid voxel y of every column (inclusive)
//   heights / heights_file
//                        the column TOP: voxels base_y .. top-1 are solid. Inline array of ints (null = no column), or a
//                        file: .json (the same array) or .r16 / .raw (little-endian uint16, w*d values; `no_data`,
//                        default 65535, = no column). top = height_offset + value * height_scale.
//   layers [{material, depth}]  from the surface down (depth in voxels); below them `fill` (default: the last layer's
//                        material, or Stone)
//   material_palette + material_map / material_map_file
//                        per-sample override of the TOP layer (roads, paths, plazas): 0 = the layers, k = palette[k-1].
//                        Inline ints, or a file: .json array or .r8 (one byte per sample).
//   clear_above          voxels of air written above every column top (default 0) - grades a road down through terrain
//                        that the generator put there.
//
// The cells are a pure function of the entry (and its files): rebuilding from source gives the same world.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel::Core::VoxFound {

struct HeightfieldSpec {
    glm::ivec2 origin{0};
    int w = 0, d = 0, cell = 1;
    int baseY = 0;
    static constexpr int32_t kNoColumn = INT32_MIN;
    std::vector<int32_t> tops;   ///< w*d column tops (exclusive), kNoColumn = none
    struct Layer { std::string material; int depth = 1; };
    std::vector<Layer> layers;
    std::string fill;
    std::vector<std::string> palette;
    std::vector<uint8_t> materialMap;   ///< empty, or w*d indices (0 = layers)
    int clearAbove = 0;
    std::vector<std::string> sources;   ///< absolute paths of the files read (their change = the entry changed)
};

/// Upper bound on the cells one heightfield writes (solid + cleared), and on w*d.
constexpr uint64_t kHeightfieldMaxCells = 32ull * 1024 * 1024;
constexpr uint64_t kHeightfieldMaxSamples = 4096ull * 4096;

/// Parse a structure entry. Relative files resolve against `baseDirs` in order (first existing wins).
/// Returns an error ("" on success) naming the field at fault.
std::string parseHeightfield(const nlohmann::json& j, const std::vector<std::filesystem::path>& baseDirs,
                             HeightfieldSpec& out);

/// The voxel box a parsed field writes (solid + clear_above air), inclusive. False when no column has a top.
bool heightfieldVoxelBox(const HeightfieldSpec& s, glm::ivec3& lo, glm::ivec3& hi);

/// Cells written, counted without generating them (solid + clear_above air).
uint64_t heightfieldCellCount(const HeightfieldSpec& s);

/// Material name -> world palette index (>= 1), or < 0 with *err set.
using HeightfieldMaterialFn = std::function<int(const std::string&, std::string*)>;

/// Emit every cell (position in voxels, palette index; 0 = air for clear_above). Materials are resolved once, before
/// anything is emitted; returns an error ("" on success) and emits nothing on error.
std::string heightfieldCells(const HeightfieldSpec& s, const HeightfieldMaterialFn& material,
                             const std::function<void(glm::ivec3, uint8_t)>& emit);

}  // namespace Phyxel::Core::VoxFound
