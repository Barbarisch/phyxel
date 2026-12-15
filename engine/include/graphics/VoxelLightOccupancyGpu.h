#pragma once

// ============================================================================
// VoxelLightOccupancyGpu — the packed occupancy, resident on the GPU.
//
// M1b of the lighting rebuild. Deliberately thin: all the addressing lives in
// VoxelLightOccupancy.h as pure functions with unit tests, so this class only owns Vulkan
// resources and copies two word arrays into them. Nothing here decides anything about geometry.
//
// TWO BUFFERS, matching packOccupancyPool():
//   directory — 2048 uint32, one per chunk in the covered world box (8 KB)
//   pool      — chunk blobs back to back
// Host-coherent and persistently mapped, ONE COPY PER FRAME IN FLIGHT (kSlots). The CPU writes
// straight into GPU-visible memory (no staging copy), but only into the copy of the frame slot
// whose fence has just been waited on (uploadToSlot). The original single shared copy was written
// while the other in-flight frame was still reading it; in a streaming world with dense sub-voxel
// flora a torn directory/pool read hung the GPU (VK_ERROR_DEVICE_LOST ~30 s after launch, every
// launch; docs/PerfProgram2026-09.md section 16.9). Cost: a second pool (64 MB host memory).
//
// REPACK-ON-DIRTY, not incremental. When a chunk changes, the whole pool is rebuilt and re-copied
// at most once per frame. That is O(total resident occupancy) per change and it is the honest
// starting point: correctness first, per the agreed "quality first, optimise after" stance. The
// obvious optimisations — slab allocation, incremental patching, compaction — are deferred until
// the cost is MEASURED rather than guessed at. `stats()` exists to make that measurement possible.
//
// ⚠️ Pool overflow does not truncate silently. Chunks that do not fit are DROPPED and counted in
// stats().droppedChunks, because a half-written blob would read as arbitrary geometry — phantom
// walls carved out of nothing, which is far harder to diagnose than a missing chunk.
// ============================================================================

#include <cstdint>
#include <unordered_map>
#include <vector>

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>

#include "graphics/VoxelLightOccupancy.h"

namespace Phyxel {
namespace Graphics {

class VoxelLightOccupancyGpu {
public:
    static constexpr VkDeviceSize kDefaultPoolBytes = 64ull * 1024 * 1024;

    struct Stats {
        size_t residentChunks = 0;
        size_t mixedCubes = 0;      ///< cells carrying sub-voxel detail
        size_t poolWords = 0;
        size_t poolCapacityWords = 0;
        size_t droppedChunks = 0;   ///< did not fit; NOT silently truncated
        double lastPackMs = 0.0;
        glm::ivec3 boxMinChunk{0};  ///< min corner of the covered box, in chunk coords
    };

    /// Recentre the covered box on the viewer. Chunk-quantised, so ordinary camera motion does not
    /// repack; crossing a chunk boundary does. Chunks that fall outside the new box are forgotten,
    /// which is correct — they are too far away to occlude anything this system lights.
    void setViewCentre(const glm::vec3& worldPos);
    /// The CURRENT box, which moves the instant setViewCentre is called. `stats().boxMinChunk`
    /// reflects the last FLUSH instead, so the two differ for one frame after a move — read this
    /// one when deciding whether a chunk is addressable now.
    glm::ivec3 boxMinChunk() const { return m_boxMinChunk; }
    int microPerAxis() const { return m_packed.microPerAxis; }

    /// `poolBytes` caps total blob storage. Default 64 MB: the exact direct-address table costs
    /// 64 KB per chunk plus mixed masks (the measured river route used about 9.1 MB for 64 chunks).
    bool initialize(VkDevice device, VkPhysicalDevice physicalDevice,
                    VkDeviceSize poolBytes = kDefaultPoolBytes);
    void cleanup();

    /// Register or replace one chunk's occupancy. Returns false if the chunk lies outside the
    /// covered world box (its lighting then degrades to "no occlusion", never to wrong geometry).
    bool setChunk(const glm::ivec3& chunkWorldOrigin, ChunkLightOccupancy blob);
    void removeChunk(const glm::ivec3& chunkWorldOrigin);
    void clear();

    /// One copy per frame in flight; must match VulkanDevice::MAX_FRAMES_IN_FLIGHT.
    static constexpr uint32_t kSlots = 2;

    /// Repack on the CPU if anything changed (a new pack revision). Writes NO GPU memory: that is
    /// uploadToSlot's job, after the slot's fence. Cheap no-op when clean; call once per frame.
    void flushIfDirty();
    bool dirty() const { return m_dirty; }
    /// Copy the latest pack into `slot`'s buffers if that slot does not hold it yet. Call ONLY after
    /// waiting on that frame slot's fence. Every slot receives every pack (possibly coalesced).
    void uploadToSlot(uint32_t slot);
    bool slotNeedsUpload(uint32_t slot) const {
        return slot < kSlots && m_slotRevision[slot] != m_packRevision;
    }
    uint64_t packRevision() const { return m_packRevision; }

    /// WaterCore.md 26.19: an inclusive box of WORLD CUBES whose occupancy may differ from the pack before.
    using CubeBox = OccupancyChangeLog::CubeBox;
    /// The boxes packed after revision `since`, appended to `out`. FALSE means "assume everything changed": the history no
    /// longer reaches back to `since`, a pack in between dropped chunks (the pool was full, so states changed with no chunk
    /// set), or recorded more than OccupancyChangeLog::kMaxBoxesPerPack boxes. A chunk set with unchanged contents records
    /// nothing; a chunk that arrives, leaves or falls out of the box records its whole 32^3.
    bool changesSince(uint64_t since, std::vector<CubeBox>& out) const { return m_changes.changesSince(since, m_packRevision, out); }

    /// Chunks currently held, updated immediately by setChunk/removeChunk/setViewCentre — unlike
    /// stats().residentChunks, which reflects the last flush. Lets residency and eviction be tested
    /// without a Vulkan device (none of those three methods touch Vulkan).
    size_t residentChunks() const { return m_chunks.size(); }

    /// Up to `maxN` WORLD cube positions that carry sub-voxel detail. Exists so a partial-cell
    /// check can be AIMED: sweeping blindly for mixed cells over HTTP costs seconds per cell and
    /// found none, which proved nothing about the case this whole layer exists for.
    std::vector<glm::ivec3> sampleMixedCubes(size_t maxN) const;

    bool         ready()          const { return m_poolMapped[0] != nullptr && m_poolMapped[kSlots - 1] != nullptr; }
    VkBuffer     directoryBuffer(uint32_t slot) const { return slot < kSlots ? m_dirBuffer[slot] : VK_NULL_HANDLE; }
    VkBuffer     poolBuffer(uint32_t slot)      const { return slot < kSlots ? m_poolBuffer[slot] : VK_NULL_HANDLE; }
    VkDeviceSize directoryBytes()  const {
        return static_cast<VkDeviceSize>(PackedOccupancyPool::kDirEntries) * sizeof(uint32_t);
    }
    VkDeviceSize poolBytes()       const { return m_poolBytes; }
    /// TEST ONLY: the pack capacity without a device (the default is kDefaultPoolBytes since main's 52ce38c3).
    void setPoolBytesForTest(VkDeviceSize bytes) { m_poolBytes = bytes; }

    Stats stats() const { return m_stats; }

    /// CPU-side query against the LAST FLUSHED pool, using the same addressing the shader uses.
    /// Exists so a test or a debug endpoint can ask what the GPU can currently see without a
    /// readback — the alternative is inferring it from a screenshot, which has burned this work
    /// repeatedly.
    bool solidAtMicro(const glm::ivec3& worldMicro) const {
        return packedPoolSolidAt(m_packed, worldMicro);
    }

    /// M3 sky access against the last flushed pool — the CPU mirror of phxSkyVisibility.
    /// `reach` and `rays` are exposed because the BAKE (M3-REDESIGN) has a different cost/quality
    /// point than a one-off probe: it runs per cell at chunk-build time, so ray count and reach
    /// are the two knobs that decide whether streaming hitches.
    float skyVisibility(const glm::vec3& surfaceWorld, const glm::vec3& geomNormal,
                        float reach = 24.0f, int rays = 9) const {
        return packedPoolSkyVisibility(m_packed, surfaceWorld, geomNormal, reach, rays);
    }

    /// Cube-level occupancy against the last flushed pool, for the M3 bake's cell gather (D21).
    /// The gather must see SUB-VOXEL walls; the mesher's own `m_solidVis` is cube-only and reports
    /// a 2-micro wall as empty, which left every generated interior untraced.
    CubeOccupancy cubeOccupancy(const glm::ivec3& worldCube) const {
        return packedPoolCubeOccupancy(m_packed, worldCube);
    }

    /// Tri-state at one micro cell (unknown = no resident chunk / outside the box): what debris sees.
    OccupancyState stateAtMicro(const glm::ivec3& worldMicro) const {
        return packedPoolOccupancyState(m_packed, worldMicro);
    }

    /// Tri-state for one canonical 1/8 m world voxel. The packed lighting pool
    /// remains in its legacy 1/9 address space, so this adapter addresses the
    /// legacy cell containing the exact centre of the requested voxel. Packing
    /// used the inverse centre rule, making the round trip one-to-one for all
    /// 1/8 m terrain cells. Water uses this API and never sees micro coordinates.
    OccupancyState stateAtVoxel8(const glm::ivec3& worldVoxel8) const {
        auto microAtCentre = [](int v) {
            const int64_t n = 18ll * static_cast<int64_t>(v) + 9ll;
            int64_t q = n / 16ll;
            if (n < 0 && n % 16ll) --q;
            return static_cast<int>(q);
        };
        return stateAtMicro({microAtCentre(worldVoxel8.x), microAtCentre(worldVoxel8.y), microAtCentre(worldVoxel8.z)});
    }

    /// The M2 visibility march against the last flushed pool — the CPU mirror of the shader's.
    LightVisibility visibility(const glm::vec3& surfaceWorld, const glm::vec3& geomNormal,
                               const glm::vec3& lightWorld, float emitterExtent = 0.866f) const {
        return packedPoolLightVisibility(m_packed, surfaceWorld, geomNormal, lightWorld,
                                         emitterExtent);
    }

private:
    VkDevice       m_device     = VK_NULL_HANDLE;
    VkBuffer       m_dirBuffer[kSlots]  = {};
    VkDeviceMemory m_dirMemory[kSlots]  = {};
    void*          m_dirMapped[kSlots]  = {};
    VkBuffer       m_poolBuffer[kSlots] = {};
    VkDeviceMemory m_poolMemory[kSlots] = {};
    void*          m_poolMapped[kSlots] = {};
    // CPU packing is deliberately usable before Vulkan initialization (tests and debug queries
    // rely on it), so the CPU-side capacity must have the same default as the eventual buffers.
    VkDeviceSize   m_poolBytes  = kDefaultPoolBytes;
    uint64_t       m_packRevision = 0;              // bumped by every flushIfDirty that packed
    uint64_t       m_slotRevision[kSlots] = {};     // the pack revision each slot's buffers hold

    /// Keyed by chunk WORLD ORIGIN, not by directory slot: the box moves, so a slot is not a stable
    /// identity. Keying by slot silently remapped every resident chunk the moment the camera
    /// crossed a chunk boundary.
    struct IVec3Hash {
        size_t operator()(const glm::ivec3& v) const noexcept {
            return (static_cast<size_t>(v.x) * 73856093u) ^ (static_cast<size_t>(v.y) * 19349663u)
                 ^ (static_cast<size_t>(v.z) * 83492791u);
        }
    };
    std::unordered_map<glm::ivec3, ChunkLightOccupancy, IVec3Hash> m_chunks;
    glm::ivec3 m_boxMinChunk{-PackedOccupancyPool::kDirChunksX / 2,
                             -PackedOccupancyPool::kDirChunksY / 2,
                             -PackedOccupancyPool::kDirChunksZ / 2};
    PackedOccupancyPool m_packed;
    bool  m_dirty = false;
    OccupancyChangeLog m_changes;   // 26.19: which cubes each pack changed
    Stats m_stats;

    bool createHostBuffer(VkPhysicalDevice phys, VkDeviceSize size, VkBuffer& buf,
                          VkDeviceMemory& mem, void*& mapped, const char* what);
};

}  // namespace Graphics
}  // namespace Phyxel
