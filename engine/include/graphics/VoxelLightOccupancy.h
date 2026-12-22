#pragma once

// ============================================================================
// VoxelLightOccupancy — the chunk's geometry, flattened into a form a shader can walk.
//
// M1 of the lighting rebuild (docs/archive/UnifiedLightingPlan.md). Every part of the replacement asks the
// same question — "is there solid matter between this surface and that light" — and answering it
// needs voxel occupancy the GPU can traverse. This is that representation.
//
// WHY NOT THE PHYSICS OCCUPANCY BITFIELD (GpuParticlePhysics, 512x256x512) even though it is
// already GPU-resident:
//   * it is CUBE resolution only, so it cannot see the 2-micro walls and 3-micro floors that
//     produced every defect this rebuild exists to fix;
//   * its two population paths disagree — rebuildOccupancyFromChunks marks a cell solid if it holds
//     ANY sub-voxel content, while the streaming path skips sub-voxel-only cells entirely;
//   * it does not exist at all if GPU physics fails to initialise, and lighting must not inherit
//     that as a prerequisite.
//
// SOURCE OF TRUTH is Physics::VoxelOccupancyGrid — per chunk, persistent, already maintained on
// damage and on load, and already three-level. This flattens it; it does not re-derive it, so the
// CPU and GPU cannot drift apart.
//
// GPU LAYOUT, chosen so every cube classification costs one indexed read:
//   cubeAddress[] — one uint16 per cube, packed two per uint32. 0 is empty, 0xffff is fully solid,
//                   and every other value is the one-based slot of a mixed cube's micro mask.
//   microWords[]  — one 729-bit mask (23 words) for each mixed cube. The fixed 23-word stride
//                   holds legacy 9^3 masks; VoxFound uses 8^3 native masks in the same slot.
//
// The direct table costs 64 KB/chunk. That is deliberately larger than the old solid/mixed/rank
// bitfields, but removes two or three scattered reads plus popcount from every cube crossed by a
// lighting ray. The live river holds 32 chunks, so the whole exact representation remains under
// 5 MB of the 64 MB pool.
//
// A dense legacy micro bitfield for a whole chunk would be 32^3 x 729 bits = 3 MB. Carrying detail only
// for mixed cubes is what makes sub-voxel-accurate occupancy affordable at all.
// ============================================================================

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include <glm/glm.hpp>

namespace Phyxel {
namespace Physics { class VoxelOccupancyGrid; }
namespace Graphics {

struct ChunkLightOccupancy {
    static constexpr int kChunk            = 32;
    static constexpr int kCubeCells        = kChunk * kChunk * kChunk;   // 32768
    static constexpr int kCubeWords        = kCubeCells / 32;            // 1024 (4 KB)
    static constexpr int kLegacyMicroPerAxis = 9;
    static constexpr int kVoxFoundMicroPerAxis = 8;
    // Storage is sized for the larger legacy grid. Native 8/m VoxFound masks use the first 16
    // words; retaining one fixed stride keeps the packed GPU blob layout stable.
    static constexpr int kMicroPerAxis     = kLegacyMicroPerAxis;
    static constexpr int kMicroBitsPerCube = 729;
    static constexpr int kMicroWordsPerCube = (kMicroBitsPerCube + 31) / 32;   // 23 (92 B)

    std::array<uint32_t, kCubeWords> solid{};   ///< cube is fully solid
    std::array<uint32_t, kCubeWords> mixed{};   ///< cube carries sub-voxel detail
    int microPerAxis = kLegacyMicroPerAxis;     ///< 9 for legacy occupancy, 8 for VoxFound

    /// Cube indices with detail, ASCENDING — the shader binary-searches this.
    std::vector<uint32_t> mixedCubeIdx;
    /// kMicroWordsPerCube words per entry in mixedCubeIdx, in the same order.
    std::vector<uint32_t> microWords;

    /// Cube linear index, matching Physics::VoxelOccupancyGrid exactly: z + y*32 + x*1024.
    static int cubeIndex(const glm::ivec3& localCube) {
        return localCube.z + localCube.y * 32 + localCube.x * 1024;
    }
    /// Micro index inside a cube. `density` is uniform for an entire packed pool.
    static int microIndex(const glm::ivec3& microInCube, int density = kLegacyMicroPerAxis) {
        return microInCube.x + microInCube.y * density + microInCube.z * density * density;
    }

    bool cubeIsSolid(int cubeIdx) const {
        return (solid[static_cast<size_t>(cubeIdx) >> 5] >> (cubeIdx & 31)) & 1u;
    }
    bool cubeIsMixed(int cubeIdx) const {
        return (mixed[static_cast<size_t>(cubeIdx) >> 5] >> (cubeIdx & 31)) & 1u;
    }

    /// Slot of `cubeIdx` in mixedCubeIdx, or -1. Binary search — the same walk the shader does.
    int mixedSlot(int cubeIdx) const;

    /// THE query the tracer makes: is this micro cell solid?
    /// `microLocal` is in chunk-local MICRO coordinates, 0..(32*9-1) per axis.
    bool solidAtMicro(const glm::ivec3& microLocal) const;

    size_t bytes() const {
        return sizeof(solid) + sizeof(mixed) +
               mixedCubeIdx.size() * sizeof(uint32_t) + microWords.size() * sizeof(uint32_t);
    }
};

/// Flatten one chunk's occupancy grid. Mirrors `VoxelOccupancyGrid::queryAABB`'s traversal
/// exactly: a cube counts only if its cube bit is set; if it is not subdivided it is fully solid;
/// otherwise its set-and-not-subdivided subcubes are solid, and subdivided subcubes fall through
/// to their microcube mask.
ChunkLightOccupancy buildLightOccupancy(const Physics::VoxelOccupancyGrid& grid);

/// WaterCore.md 26.19: the cubes whose occupancy differs between two blobs of one chunk, as the box of them in chunk-local
/// cube coordinates (inclusive). False when nothing differs - a chunk re-set with the same contents. Conservative: a cube
/// whose ENCODING changed (solid bit, mixed bit, or a mixed cube's micro mask) counts even if it holds the same matter.
bool diffChunkOccupancy(const ChunkLightOccupancy& before, const ChunkLightOccupancy& after, glm::ivec3& lo, glm::ivec3& hi);

/// WaterCore.md 26.19: which world cubes changed in each pack, for a short history of packs. Pure (no Vulkan) so it is
/// unit-tested; VoxelLightOccupancyGpu owns one. Boxes are recorded between packs; `pack` closes them under a revision.
class OccupancyChangeLog {
public:
    struct CubeBox { glm::ivec3 lo, hi; };   ///< inclusive, world cubes
    static constexpr size_t kHistoryPacks = 64, kMaxBoxesPerPack = 4096;

    void note(const glm::ivec3& lo, const glm::ivec3& hi) { m_pending.push_back({lo, hi}); }
    void noteWholeChunk(const glm::ivec3& origin) { note(origin, origin + glm::ivec3(31)); }
    void noteEverything() { m_pendingEverything = true; }
    /// Closes the boxes noted since the last pack under `revision` (consecutive revisions). `droppedChunks` > 0 (a full pool:
    /// states changed with no chunk set) or too many boxes make the pack "everything".
    void pack(uint64_t revision, size_t droppedChunks);
    /// The boxes packed after `since`, appended to `out`; FALSE = "assume everything changed" (history gone, or a pack in
    /// between was "everything", or `since` is from before a reset). `since == current` is true with nothing.
    bool changesSince(uint64_t since, uint64_t current, std::vector<CubeBox>& out) const;
    void reset() { m_pending.clear(); m_pendingEverything = false; m_history.clear(); }

private:
    struct Pack { uint64_t revision = 0; bool everything = false; std::vector<CubeBox> boxes; };
    std::vector<CubeBox> m_pending;
    bool m_pendingEverything = false;
    std::vector<Pack> m_history;   ///< oldest first, at most kHistoryPacks
};

// ---------------------------------------------------------------------------------------------
// THE PACKED POOL — what actually reaches the GPU.
//
// Two buffers. A DIRECTORY covering a world box of chunks (one uint32 per chunk: the word offset
// of that chunk's blob in the pool, or kNoChunk), and a POOL holding the blobs back to back. The
// directory is deliberately tiny — 32x16x32 chunks = 16384 entries = 64 KB — so a shader resolves
// world position to blob in one indexed read with no hashing and no search.
//
// ⚠️ THE BOX FOLLOWS THE VIEWER; IT IS NOT WORLD-FIXED. It was fixed at x,z in [-256,256) at first,
// which was measured to be unusable: this repo's own worlds/default.db has placed objects at
// x ~ 611-635, already outside it, and a WorldForge world spans kilometres. Chunks outside the box
// occlude NOTHING, so a settlement built past the edge would light as though it had no walls.
// `boxMinChunk` is therefore recentred on the camera each repack — the same player-following-region
// pattern the water sim uses — and every index function takes it explicitly so no caller can
// silently assume the old world-fixed constants. Outside the box, queries report NOT solid, which
// degrades to "no occlusion" rather than to a wrong answer.
//
// The box spans 1024 x 512 x 1024 world units, comfortably larger than the far shadow cascade
// (1600 u is the cascade; light tracing operates far nearer), so the edge is not reachable by any
// light this feeds. `RenderCoordinator` reports occupancy coverage numerically
// (`GET /api/debug/light_occupancy` -> loaded / resident / out_of_box) so a box that IS being
// outrun shows up as a number rather than as an unexplained bright interior.
//
// Packing and sampling are PURE FUNCTIONS on plain word arrays, with no Vulkan in sight, because
// the addressing is the part that silently goes wrong. Getting it wrong inside a shader produces a
// picture nobody can debug; getting it wrong here fails a unit test. The GPU class is then only a
// memcpy of these two arrays.
// ---------------------------------------------------------------------------------------------

struct PackedOccupancyPool {
    static constexpr int kDirChunksX = 32, kDirChunksY = 16, kDirChunksZ = 32;
    static constexpr int kDirEntries = kDirChunksX * kDirChunksY * kDirChunksZ;   // 16384 (64 KB)
    static constexpr uint32_t kNoChunk = 0xFFFFFFFFu;

    /// Min corner of the covered box, in CHUNK coordinates (world origin / 32). Moves with the
    /// viewer. A default-constructed pool covers the box around the world origin.
    glm::ivec3 boxMinChunk{-kDirChunksX / 2, -kDirChunksY / 2, -kDirChunksZ / 2};
    int microPerAxis = ChunkLightOccupancy::kLegacyMicroPerAxis;

    std::vector<uint32_t> directory;   ///< kDirEntries word offsets into `pool`, or kNoChunk
    std::vector<uint32_t> pool;        ///< blobs, back to back

    /// The box min corner that centres coverage on `centreWorld`. Snapped to chunk coordinates so
    /// the box only moves in whole-chunk steps — a box that slid continuously would repack on every
    /// camera nudge, and chunk-quantised motion is also what keeps the mapping stable frame to frame.
    static glm::ivec3 boxMinChunkFor(const glm::vec3& centreWorld);

    /// Directory slot for a chunk's WORLD origin, or -1 if outside the covered box.
    static int directoryIndex(const glm::ivec3& chunkWorldOrigin, const glm::ivec3& boxMinChunk);
    /// Directory slot containing a world MICRO position, or -1 if outside the box.
    static int directoryIndexForMicro(const glm::ivec3& worldMicro, const glm::ivec3& boxMinChunk,
                                      int microPerAxis = ChunkLightOccupancy::kLegacyMicroPerAxis);

    /// World origin of the chunk occupying `slot`. Inverse of directoryIndex.
    static glm::ivec3 chunkOriginForSlot(int slot, const glm::ivec3& boxMinChunk);

    size_t bytes() const {
        return (directory.size() + pool.size()) * sizeof(uint32_t);
    }
};

/// Pack chunk blobs into the two GPU arrays. `chunks` maps a chunk's WORLD origin to its blob.
/// `boxMinChunk` is the covered box's min corner in chunk coordinates; chunks outside it are
/// skipped (they then read as "not solid" = no occlusion, never as wrong geometry).
PackedOccupancyPool packOccupancyPool(
    const std::vector<std::pair<glm::ivec3, ChunkLightOccupancy>>& chunks,
    const glm::ivec3& boxMinChunk);
/// TreeSystemPlan phase 4 budget (2026-12-08): the same pack over blob POINTERS -- the pool's flush copied every resident
/// blob twice per repack. The value overload above delegates here (one implementation).
using ChunkBlobRef = std::pair<glm::ivec3, const ChunkLightOccupancy*>;
PackedOccupancyPool packOccupancyPool(const std::vector<ChunkBlobRef>& chunks, const glm::ivec3& boxMinChunk);

/// Words this blob occupies in the pool. Must match packOccupancyPool's layout exactly — it is the
/// basis of the overflow decision, and under-counting would truncate a blob.
size_t blobWords(const ChunkLightOccupancy& blob);

/// Choose which chunks fit in `capacityWords`, in the order given, and report how many were left
/// out. Pure, so the overflow policy is testable without a Vulkan device.
///
/// ⚠️ Chunks are DROPPED WHOLE, never truncated. A half-written blob would be read by the shader as
/// arbitrary geometry — phantom walls carved out of open air — whereas an absent chunk simply
/// reports "not solid", i.e. no occlusion. Wrong-and-bright is diagnosable; wrong-and-solid is not.
std::vector<std::pair<glm::ivec3, ChunkLightOccupancy>> selectChunksThatFit(
    const std::vector<std::pair<glm::ivec3, ChunkLightOccupancy>>& chunks,
    size_t capacityWords, size_t& droppedOut);
/// The pointer form (same policy; the value overload delegates here).
std::vector<ChunkBlobRef> selectChunksThatFit(const std::vector<ChunkBlobRef>& chunks, size_t capacityWords,
                                              size_t& droppedOut);

/// A chunk whose occupancy revision changed since it was last packed (DebrisInteractionPlan 1c).
struct RepackCandidate {
    glm::ivec3 origin;
    bool alreadyResident = false;   ///< already in the pool, i.e. an EDIT; false = first-time residency
};

struct RepackPlan {
    std::vector<size_t> order;      ///< indices into the candidate list, in pack order (<= budget)
    size_t editBacklog = 0;         ///< edited resident chunks left for a later frame
    size_t residencyBacklog = 0;    ///< first-time chunks left for a later frame
};

/// Which changed chunks to repack this frame. EDITS FIRST: a blasted chunk must reach the pool
/// before newly streamed ones, or GPU debris spawned into the fresh hole collides with the stale
/// solid cells it was carved out of. Within each class the given order is kept. Pure, so the
/// policy is testable without a device; `budget` <= 0 packs nothing.
RepackPlan chooseRepackOrder(const std::vector<RepackCandidate>& changed, int budget);

/// Result of a light-visibility march. `firstHitMicro` is meaningful only when blocked.
struct LightVisibility {
    bool  visible = true;
    int   steps = 0;            ///< cells actually sampled
    /// The march ALWAYS reaches the light; this says the step had to coarsen past micro resolution
    /// to do so, i.e. a very thin distant occluder could have been stepped over.
    /// The traversal ran out of its CELL budget before reaching the light. Distinct from `visible`:
    /// a capped ray reports visible because it found nothing, which on a long ray may be wrong.
    /// (Under the old fixed-step march this also meant "the step coarsened"; a DDA has no step
    /// length — it visits every cell it crosses — so that meaning is gone.)
    bool  cappedOut = false;
    glm::ivec3 firstHitMicro{0};
};

/// THE M2 visibility term, and the CPU mirror of `phxLightVisibility` in voxel.frag — step for
/// step, including the half-cell start offset along the GEOMETRIC normal, measured emitter
/// endpoint exclusion, and the step cap. It exists for the same reason `packedPoolSolidAt` does: a march
/// that is wrong inside a shader produces an image nobody can attribute, whereas a march that is
/// wrong here fails a test and can be queried point-by-point over HTTP.
/// All positions are ABSOLUTE world units.
/// `emitterExtent` is the half-extent of the emitter's own body in world units (see
/// PointLight::extent). It bounds how much solid the march may exclude around the light, which is
/// what stops a flush-mounted sconce from excluding the wall it is mounted on (G-157). The default
/// is half a cube's diagonal: the largest single emissive voxel there is.
LightVisibility packedPoolLightVisibility(const PackedOccupancyPool& packed,
                                          const glm::vec3& surfaceWorld,
                                          const glm::vec3& geomNormal,
                                          const glm::vec3& lightWorld,
                                          float emitterExtent = 0.866f,
                                          int maxSteps = 192);

/// L3a: the shader's phxLightVisibility since 2026-09-25 -- the same start, emitter run and target as
/// packedPoolLightVisibility (which stays the micro-march REFERENCE the lighting tests assert against),
/// walked two-level (packedPoolSegmentBlocked). True = the light reaches the surface.
/// OccupancyTraversalTest.LightVisibilityTwoLevelEqualsTheMicroMarch pins the two equal.
/// `emitterExtent` as in packedPoolLightVisibility (G-157): it bounds the emitter run, and the cell
/// containing the target IS tested (packedPoolSegmentBlocked alone skips it, like the micro march
/// its other callers want) - the target cell is the first thing beyond the emitter.
bool packedPoolLightVisibleTwoLevel(const PackedOccupancyPool& packed, const glm::vec3& surfaceWorld,
                                    const glm::vec3& geomNormal, const glm::vec3& lightWorld,
                                    float emitterExtent = 0.866f);

/// CPU mirror of `phxAreaLightVisibility`: nearest and mirrored-far samples across a
/// bounded area emitter. A zero usable half-extent preserves binary point-light visibility.
float packedPoolAreaLightVisibility(const PackedOccupancyPool& packed,
                                    const glm::vec3& surfaceWorld,
                                    const glm::vec3& geomNormal,
                                    const glm::vec3& primaryLightWorld,
                                    const glm::vec3& areaCenterWorld,
                                    const glm::vec3& areaHalfExtent,
                                    float emitterExtent = 0.866f);

/// M3 — SKY VISIBILITY. What fraction of the sky hemisphere above a surface is unoccluded,
/// cosine-weighted. This replaces the deleted per-cell skylight flood: instead of a number stored
/// per cube cell and decayed 1-per-cell from the nearest opening, "how much sky can this surface
/// see" is answered by tracing the real geometry, at sub-voxel resolution.
///
/// Returns 0.0 for a sealed interior, 1.0 for open ground, and something in between near an opening
/// — and the falloff comes out of the geometry rather than out of a decay constant.
///
/// ⚠️ HORIZON: rays are finite (`reach` world units), and this is the number that decides whether a
/// room reads as SEALED. A ray that runs out of reach inside a closed room hits nothing and is
/// counted as sky. MEASURED: with a 10 u reach, a diagonal ray inside a 9x7x9 sealed room escaped
/// the budget and the corner read 0.077 instead of 0. The default is therefore sized for real
/// interiors, not for the cheapest march. Raise it if large halls read as lit; that is the knob.
float packedPoolSkyVisibility(const PackedOccupancyPool& packed,
                              const glm::vec3& surfaceWorld,
                              const glm::vec3& geomNormal,
                              float reach = 24.0f,
                              int rays = 9);

/// THE query, exactly as the shader will perform it, on the packed words.
/// `worldMicro` is a world position in the pool's MICRO units
/// (`world unit * packed.microPerAxis`).
/// This is the CPU mirror of the GLSL; the two must stay identical, and the test suite is what
/// keeps them honest before any GLSL exists.
bool packedPoolSolidAt(const PackedOccupancyPool& packed, const glm::ivec3& worldMicro);

/// What the pool KNOWS about a micro cell. DebrisInteractionPlan 1c.
enum class OccupancyState : uint8_t {
    Empty   = 0,   ///< a resident chunk says there is nothing here
    Solid   = 1,   ///< a resident chunk says this is solid
    Unknown = 2,   ///< outside the covered box, chunk not resident, or the pool was never packed
};

/// THE three-state query, CPU mirror of phxOccupancyState (occupancy.glsl). "Not solid" is the
/// right answer for LIGHT (no occlusion) and the wrong one for DEBRIS, which would fall through
/// the world wherever the pool simply has no data — so debris must tell known-empty from unknown.
/// Known cells answer exactly what packedPoolSolidAt answers; only the unknown cases differ.
OccupancyState packedPoolOccupancyState(const PackedOccupancyPool& packed, const glm::ivec3& worldMicro);

/// Cube-level occupancy of one CUBE cell. Three states, because the bake needs to tell them apart.
enum class CubeOccupancy : uint8_t {
    Empty = 0,   ///< nothing at all: neither a full cube nor any sub-voxel content
    Mixed = 1,   ///< carries sub-voxel detail — a 2-micro wall, a 3-micro floor
    Solid = 2,   ///< the whole cube is filled
};

/// Cube-resolution occupancy for the M3 bake's CELL GATHER (docs/archive/UnifiedLightingPlan.md D21).
///
/// The gather used `m_solidVis`, which is cube-level ONLY — it records "a visible CUBE occupies this
/// cell" and knows nothing about sub-voxel content. Generated buildings are built from subcubes and
/// microcubes, so their walls registered as EMPTY: cells beside them failed the "touches something
/// solid" test, were never traced, and kept full sky. Measured symptom: `last_sky_bake_cells` pinned
/// at exactly 1024 (the flat ground layer, the only full-cube geometry) while every interior of an
/// engine-generated building read sky = 15.
///
/// This asks the packed pool instead, which carries the sub-voxel truth and — per the M3-REDESIGN
/// ordering rule — is already flushed before `updateDirtyChunks()` runs. That sidesteps the
/// `buildSubMicroOccupancy`-after-`rebuildCubeFaces` inversion (D5) that makes the mesher's own
/// sub-voxel data unavailable at bake time.
///
/// `worldCube` is a world position in CUBE units. One packed direct-address read after the directory
/// lookup classifies it; no micro-mask decode is needed when scanning all 32768 cells of a chunk.
CubeOccupancy packedPoolCubeOccupancy(const PackedOccupancyPool& packed, const glm::ivec3& worldCube);

/// The MICRO march over a segment (absolute world units): true if any micro cell on it is solid,
/// EXCEPT the cell containing the end point, which is never tested (the stop-short convention the
/// light-visibility callers rely on; pinned by OccupancyTraversalTest). This is the traversal every
/// trace uses (the CPU mirror of phxDdaHitsSolid), exposed so the two-level variant below can be
/// proven equal to it. `maxCells` caps the walk.
bool packedPoolSegmentHitsSolid(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                                const glm::vec3& toWorld, int maxCells = 4096);

/// TWO-LEVEL segment test, the CPU mirror of phxSegmentBlocked (occupancy.glsl): walks CUBE cells
/// and descends to the micro march only inside MIXED cubes. Must return exactly what
/// packedPoolSegmentHitsSolid returns for the same segment -- OccupancyTraversalTest pins that on
/// random segments through solid, subcube, microcube and thin-wall geometry across a negative
/// chunk origin. It exists because the receiver-side probe visibility test (G-141) was 8 micro
/// marches per fragment and cost 56 ms/frame on the laptop GPU.
bool packedPoolSegmentBlocked(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                              const glm::vec3& toWorld);

/// The micro march that REPORTS its hit: the CPU mirror of phxDdaTrace (occupancy.glsl), the probe
/// pass's primary ray. On a hit, `hitCell` = the first solid micro cell on the segment and `hitAxis`
/// = the axis of the step that entered it (1 when the start cell itself is solid) -- the face normal
/// is -sign(dir[hitAxis]) along that axis. Same end-cell convention as packedPoolSegmentHitsSolid.
bool packedPoolTraceMicro(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                          const glm::vec3& toWorld, int maxCells, glm::ivec3& hitCell, int& hitAxis);

/// GI-2 (docs/PerfProgram2026-09.md section 15): the TWO-LEVEL version of packedPoolTraceMicro, the
/// CPU mirror of phxDdaTraceTwoLevel. Walks cube cells like packedPoolSegmentBlocked and descends to
/// the micro march only inside MIXED cubes, but reports the same hit cell and axis the micro march
/// reports. OccupancyTraversalTest pins the equality on random rays.
bool packedPoolTraceTwoLevel(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                             const glm::vec3& toWorld, glm::ivec3& hitCell, int& hitAxis);

/// How far the probe trace runs the exact micro march before handing over to the cube walk.
/// Probe rays start ON the 2 u lattice, i.e. exactly on a cube corner, where the micro march
/// resolves zero-length steps in its fixed tie order; the cube walk's 1e-4 slice offset resolves
/// them differently (OccupancyTraversalTest: 49 of 41,850 probe-shaped rays). One unit clears the
/// corner neighbourhood; beyond it a rotated ray sits at a generic position.
constexpr float kProbeExactReach = 1.0f;

/// GI-2: the probe pass's primary trace, the CPU mirror of phxDdaTraceProbe. The micro march over
/// the first kProbeExactReach units, then packedPoolTraceTwoLevel's cube walk from the micro
/// march's (untested) end cell, seeded with the axis that entered it. Reports the micro march's hit.
bool packedPoolTraceProbe(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                          const glm::vec3& toWorld, glm::ivec3& hitCell, int& hitAxis);

}  // namespace Graphics
}  // namespace Phyxel
