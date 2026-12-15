#pragma once
// docs/VoxelFoundationPlan.md F7.1 (section 7 step 1; prediction docs/evidence/voxfound_f7_prediction.txt R1-R6, N1) --
// the engine's voxel read interfaces answered from the new store.
//
// The store: one BlockStore of 256^3 voxels (1/8 m) per engine chunk (32 m); one 8^3 block = one old 1 m cube. The OLD
// semantics, restated on 1/8 m voxels:
//   typeAt(cube)        no solid voxel in the block -> EMPTY, all 512 -> CUBE, else SUBDIVIDED (O(1): the directory entry
//                       or the detailed block's solid-mask count); hasVoxelAt = not EMPTY.
//   subVoxelFloor(cube) empty -> 0; full -> -1 (solid); else the full voxel layers from the bottom, all the content in
//                       them -> layers / 8, otherwise -1 (the old rule, 8 layers instead of 3).
//   occupiedMicro(m)    compatibility read for legacy 1/9-m callers: the 1/8-m voxel under that sample centre is solid.
//                       Lighting no longer uses this resampling; it packs the native 8^3 BlockStore cells exactly.
// A chunk the store does not have reads empty / 0 / false, as an unloaded chunk does today.

#include <functional>
#include <memory>
#include <vector>

#include <glm/glm.hpp>

#include "core/Types.h"
#include "core/voxfound/StorageLab.h"

namespace Phyxel::Core::VoxFound {

class WorldReads {
public:
    static constexpr int kChunkVoxels = 256;   // an engine chunk (32 m) in 1/8 m voxels
    /// The store of engine chunk c (kChunkVoxels^3, its voxel (0,0,0) = world voxel c * 256), or nullptr.
    using StoreOf = std::function<const BlockStore*(glm::ivec3 chunk)>;
    using MaterialOf = std::function<std::string(uint8_t material)>;

    WorldReads(StoreOf storeOf, std::vector<glm::ivec3> chunks,
               MaterialOf materialOf = {})
        : m_storeOf(std::move(storeOf)), m_chunks(std::move(chunks)),
          m_materialOf(std::move(materialOf)) {}

    VoxelLocation::Type typeAt(glm::ivec3 cube) const;
    bool hasVoxelAt(glm::ivec3 cube) const { return typeAt(cube) != VoxelLocation::EMPTY; }
    float subVoxelFloor(glm::ivec3 cube) const;
    bool occupiedMicro(glm::ivec3 micro) const;
    /// The material of world voxel v (air where the store has no chunk).
    uint8_t voxel(glm::ivec3 v) const;
    std::string materialAt(glm::ivec3 v) const;

    // docs/TreeSystemPlan.md §3.10: the COLLIDING reads (navigation, through ChunkManager). Passable plant matter
    // (the collides table of the store's palette) reads as air; "exists" (typeAt / hasVoxelAt) is unchanged.
    /// The collides table (palette id -> 1 collides); unset = every non-air id collides. A source is asked on every
    /// colliding read (the engine's palette grows as edits add materials).
    /// The source returns a table that stays valid for the reads' lifetime (the engine keeps every table it publishes;
    /// a plain pointer load -- no shared_ptr atomics, which MSVC implements with a global lock, on millions of reads).
    using CollidesOf = std::function<const std::vector<uint8_t>*()>;
    void setCollides(std::vector<uint8_t> table) {
        auto t = std::make_shared<const std::vector<uint8_t>>(std::move(table));
        m_collidesOf = [t] { return t.get(); };
    }
    void setCollidesSource(CollidesOf f) { m_collidesOf = std::move(f); }
    VoxelLocation::Type collidesTypeAt(glm::ivec3 cube) const;
    bool collidesAt(glm::ivec3 cube) const { return collidesTypeAt(cube) != VoxelLocation::EMPTY; }
    bool collidesMicro(glm::ivec3 micro) const;
    bool collidesVoxel(glm::ivec3 v) const;
    /// The chunks the store has (engine chunk coordinates): what "loaded" means for the routed reads.
    const std::vector<glm::ivec3>& chunks() const { return m_chunks; }
    /// Is engine chunk `chunk` resident (the store has it, air included)? The switched world's residency.
    bool hasChunk(glm::ivec3 chunk) const { return m_storeOf && m_storeOf(chunk) != nullptr; }

private:
    StoreOf m_storeOf;
    std::vector<glm::ivec3> m_chunks;
    MaterialOf m_materialOf;
    CollidesOf m_collidesOf;
};

}  // namespace Phyxel::Core::VoxFound
