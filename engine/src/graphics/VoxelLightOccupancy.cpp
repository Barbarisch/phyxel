#include "graphics/VoxelLightOccupancy.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "physics/VoxelOccupancyGrid.h"

namespace Phyxel {
namespace Graphics {

int ChunkLightOccupancy::mixedSlot(int cubeIdx) const {
    const auto it = std::lower_bound(mixedCubeIdx.begin(), mixedCubeIdx.end(),
                                     static_cast<uint32_t>(cubeIdx));
    if (it == mixedCubeIdx.end() || *it != static_cast<uint32_t>(cubeIdx)) return -1;
    return static_cast<int>(it - mixedCubeIdx.begin());
}

bool ChunkLightOccupancy::solidAtMicro(const glm::ivec3& microLocal) const {
    if (microLocal.x < 0 || microLocal.y < 0 || microLocal.z < 0) return false;
    if (microLocal.x >= kChunk * microPerAxis || microLocal.y >= kChunk * microPerAxis ||
        microLocal.z >= kChunk * microPerAxis) return false;

    const glm::ivec3 cube{microLocal.x / microPerAxis, microLocal.y / microPerAxis,
                          microLocal.z / microPerAxis};
    const int ci = cubeIndex(cube);

    // Fully solid cube: one bit test, and this is the common case for terrain.
    if (cubeIsSolid(ci)) return true;
    if (!cubeIsMixed(ci)) return false;

    const int slot = mixedSlot(ci);
    if (slot < 0) return false;                     // mixed bit with no detail = empty, not solid

    const glm::ivec3 inCube{microLocal.x % microPerAxis, microLocal.y % microPerAxis,
                            microLocal.z % microPerAxis};
    const int bit = microIndex(inCube, microPerAxis);
    const size_t base = static_cast<size_t>(slot) * kMicroWordsPerCube;
    return (microWords[base + static_cast<size_t>(bit >> 5)] >> (bit & 31)) & 1u;
}

namespace {
int lowestBit(uint32_t m) {   // m != 0 (C++17: no std::countr_zero)
    int i = 0;
    while (!(m & 1u)) { m >>= 1; ++i; }
    return i;
}

}  // namespace

bool diffChunkOccupancy(const ChunkLightOccupancy& before, const ChunkLightOccupancy& after, glm::ivec3& lo, glm::ivec3& hi) {
    if (before.microPerAxis != after.microPerAxis) {
        lo = glm::ivec3(0);
        hi = glm::ivec3(ChunkLightOccupancy::kChunk - 1);
        return true;
    }
    bool any = false;
    auto add = [&](int ci) {
        const glm::ivec3 c(ci / 1024, (ci / 32) % 32, ci % 32);   // the inverse of cubeIndex: z + y*32 + x*1024
        if (!any) { lo = hi = c; any = true; return; }
        lo = glm::min(lo, c); hi = glm::max(hi, c);
    };
    for (int w = 0; w < ChunkLightOccupancy::kCubeWords; ++w) {
        // a cube whose solid or mixed bit changed
        uint32_t d = (before.solid[w] ^ after.solid[w]) | (before.mixed[w] ^ after.mixed[w]);
        // a cube mixed (and not solid) in both: its micro mask decides
        const uint32_t both = before.mixed[w] & after.mixed[w] & ~before.solid[w] & ~after.solid[w] & ~d;
        for (uint32_t m = both; m != 0; m &= m - 1) {
            const int ci = w * 32 + lowestBit(m);
            const int sa = before.mixedSlot(ci), sb = after.mixedSlot(ci);
            bool same = sa < 0 && sb < 0;
            if (sa >= 0 && sb >= 0)
                same = std::equal(before.microWords.begin() + static_cast<ptrdiff_t>(sa) * ChunkLightOccupancy::kMicroWordsPerCube,
                                  before.microWords.begin() + static_cast<ptrdiff_t>(sa + 1) * ChunkLightOccupancy::kMicroWordsPerCube,
                                  after.microWords.begin() + static_cast<ptrdiff_t>(sb) * ChunkLightOccupancy::kMicroWordsPerCube);
            if (!same) d |= m & (~m + 1);
        }
        for (; d != 0; d &= d - 1) add(w * 32 + lowestBit(d));
    }
    return any;
}

void OccupancyChangeLog::pack(uint64_t revision, size_t droppedChunks) {
    Pack p;
    p.revision = revision;
    p.everything = m_pendingEverything || droppedChunks > 0 || m_pending.size() > kMaxBoxesPerPack;
    if (!p.everything) p.boxes.swap(m_pending);
    m_pending.clear(); m_pendingEverything = false;
    m_history.push_back(std::move(p));
    if (m_history.size() > kHistoryPacks) m_history.erase(m_history.begin(), m_history.begin() + static_cast<ptrdiff_t>(m_history.size() - kHistoryPacks));
}

bool OccupancyChangeLog::changesSince(uint64_t since, uint64_t current, std::vector<CubeBox>& out) const {
    if (since == current) return true;                                               // nothing packed since
    if (since > current) return false;                                               // from before a reset
    if (m_history.empty() || m_history.front().revision > since + 1) return false;   // the history no longer reaches back
    for (const Pack& p : m_history) {
        if (p.revision <= since) continue;
        if (p.everything) return false;
        out.insert(out.end(), p.boxes.begin(), p.boxes.end());
    }
    return true;
}

ChunkLightOccupancy buildLightOccupancy(const Physics::VoxelOccupancyGrid& grid) {
    ChunkLightOccupancy out;

    auto setBit = [](std::array<uint32_t, ChunkLightOccupancy::kCubeWords>& words, int idx) {
        words[static_cast<size_t>(idx) >> 5] |= (1u << (idx & 31));
    };

    std::array<uint32_t, ChunkLightOccupancy::kMicroWordsPerCube> micro{};
    auto setMicro = [&micro](int bit) {
        micro[static_cast<size_t>(bit) >> 5] |= (1u << (bit & 31));
    };

    for (int x = 0; x < ChunkLightOccupancy::kChunk; ++x)
    for (int y = 0; y < ChunkLightOccupancy::kChunk; ++y)
    for (int z = 0; z < ChunkLightOccupancy::kChunk; ++z) {
        const glm::ivec3 lp{x, y, z};
        // The cube bit is "has content at all" — a SUBDIVIDED cube still has it set. Matching
        // queryAABB: `if (!m_cubes.test(cidx)) continue;` comes before the subdivision check.
        if (!grid.isCubeFilled(lp)) continue;
        const int ci = ChunkLightOccupancy::cubeIndex(lp);

        if (!grid.isSubdivided(lp)) {
            setBit(out.solid, ci);
            continue;
        }

        micro.fill(0u);
        bool any = false;
        for (int sx = 0; sx < 3; ++sx)
        for (int sy = 0; sy < 3; ++sy)
        for (int sz = 0; sz < 3; ++sz) {
            const glm::ivec3 sp{sx, sy, sz};
            if (!grid.isSubcubeFilled(lp, sp)) continue;

            if (!grid.isSubcubeSubdivided(lp, sp)) {
                // Whole subcube solid -> its 27 micro cells.
                for (int mx = 0; mx < 3; ++mx)
                for (int my = 0; my < 3; ++my)
                for (int mz = 0; mz < 3; ++mz) {
                    setMicro(ChunkLightOccupancy::microIndex(
                        {sx * 3 + mx, sy * 3 + my, sz * 3 + mz}));
                    any = true;
                }
                continue;
            }
            for (int mx = 0; mx < 3; ++mx)
            for (int my = 0; my < 3; ++my)
            for (int mz = 0; mz < 3; ++mz) {
                if (!grid.isMicrocubeFilled(lp, sp, {mx, my, mz})) continue;
                setMicro(ChunkLightOccupancy::microIndex(
                    {sx * 3 + mx, sy * 3 + my, sz * 3 + mz}));
                any = true;
            }
        }
        if (!any) continue;   // subdivided but empty — carry nothing rather than a zero block

        setBit(out.mixed, ci);
        out.mixedCubeIdx.push_back(static_cast<uint32_t>(ci));
        out.microWords.insert(out.microWords.end(), micro.begin(), micro.end());
    }

    // The x/y/z loop order above already produces ascending cube indices (z fastest, x slowest,
    // matching z + y*32 + x*1024), so mixedCubeIdx is sorted by construction — which the shader's
    // binary search depends on. Asserted in the tests rather than assumed here.
    return out;
}

// ---------------------------------------------------------------------------------------------
// Packed pool
// ---------------------------------------------------------------------------------------------

namespace {
/// Floor-divide, because world coordinates go negative and C++ integer division truncates toward
/// zero — which would fold -1 and 0 into the same chunk and silently corrupt the directory for
/// every chunk west or south of the origin.
int floorDiv(int a, int b) {
    const int q = a / b, r = a % b;
    return (r != 0 && ((r < 0) != (b < 0))) ? q - 1 : q;
}
}  // namespace

glm::ivec3 PackedOccupancyPool::boxMinChunkFor(const glm::vec3& centreWorld) {
    // Chunk containing the centre, then step back by half the box on each axis. floorDiv again,
    // because a camera west or below the origin has negative coordinates and truncation would fold
    // the two chunks either side of zero together.
    const glm::ivec3 c{floorDiv(static_cast<int>(std::floor(centreWorld.x)), ChunkLightOccupancy::kChunk),
                       floorDiv(static_cast<int>(std::floor(centreWorld.y)), ChunkLightOccupancy::kChunk),
                       floorDiv(static_cast<int>(std::floor(centreWorld.z)), ChunkLightOccupancy::kChunk)};
    return {c.x - kDirChunksX / 2, c.y - kDirChunksY / 2, c.z - kDirChunksZ / 2};
}

int PackedOccupancyPool::directoryIndex(const glm::ivec3& chunkWorldOrigin,
                                        const glm::ivec3& boxMinChunk) {
    const int cx = floorDiv(chunkWorldOrigin.x, ChunkLightOccupancy::kChunk) - boxMinChunk.x;
    const int cy = floorDiv(chunkWorldOrigin.y, ChunkLightOccupancy::kChunk) - boxMinChunk.y;
    const int cz = floorDiv(chunkWorldOrigin.z, ChunkLightOccupancy::kChunk) - boxMinChunk.z;
    if (cx < 0 || cx >= kDirChunksX || cy < 0 || cy >= kDirChunksY || cz < 0 || cz >= kDirChunksZ)
        return -1;
    return cx + cy * kDirChunksX + cz * kDirChunksX * kDirChunksY;
}

int PackedOccupancyPool::directoryIndexForMicro(const glm::ivec3& worldMicro,
                                                const glm::ivec3& boxMinChunk,
                                                int microPerAxis) {
    const int mpc = ChunkLightOccupancy::kChunk * microPerAxis;
    const glm::ivec3 origin{floorDiv(worldMicro.x, mpc) * ChunkLightOccupancy::kChunk,
                            floorDiv(worldMicro.y, mpc) * ChunkLightOccupancy::kChunk,
                            floorDiv(worldMicro.z, mpc) * ChunkLightOccupancy::kChunk};
    return directoryIndex(origin, boxMinChunk);
}

glm::ivec3 PackedOccupancyPool::chunkOriginForSlot(int slot, const glm::ivec3& boxMinChunk) {
    const int cx = slot % kDirChunksX;
    const int cy = (slot / kDirChunksX) % kDirChunksY;
    const int cz = slot / (kDirChunksX * kDirChunksY);
    return {(boxMinChunk.x + cx) * ChunkLightOccupancy::kChunk,
            (boxMinChunk.y + cy) * ChunkLightOccupancy::kChunk,
            (boxMinChunk.z + cz) * ChunkLightOccupancy::kChunk};
}

PackedOccupancyPool packOccupancyPool(
    const std::vector<std::pair<glm::ivec3, ChunkLightOccupancy>>& chunks,
    const glm::ivec3& boxMinChunk) {
    std::vector<ChunkBlobRef> refs;
    refs.reserve(chunks.size());
    for (const auto& [origin, blob] : chunks) refs.emplace_back(origin, &blob);
    return packOccupancyPool(refs, boxMinChunk);
}

PackedOccupancyPool packOccupancyPool(const std::vector<ChunkBlobRef>& chunks, const glm::ivec3& boxMinChunk) {
    PackedOccupancyPool out;
    out.boxMinChunk = boxMinChunk;
    out.directory.assign(PackedOccupancyPool::kDirEntries, PackedOccupancyPool::kNoChunk);
    bool densitySet = false;
    size_t words = 0;   // phase 4 budget: one allocation for the whole pool
    for (const auto& [origin, bp] : chunks)
        if (PackedOccupancyPool::directoryIndex(origin, boxMinChunk) >= 0) words += blobWords(*bp);
    out.pool.reserve(words);

    for (const auto& [origin, bp] : chunks) {
        const ChunkLightOccupancy& blob = *bp;
        const int slot = PackedOccupancyPool::directoryIndex(origin, boxMinChunk);
        if (slot >= 0 && !densitySet) {
            out.microPerAxis = blob.microPerAxis;
            densitySet = true;
        }
        if (slot < 0) continue;   // outside the covered box — reports "not solid", never wrong data

        // A traversal has one density for the whole frame. Never reinterpret a differently encoded
        // chunk; absent data degrades safely to no occlusion instead of invented geometry.
        if (blob.microPerAxis != out.microPerAxis) continue;
        out.directory[static_cast<size_t>(slot)] = static_cast<uint32_t>(out.pool.size());

        // Blob layout, word for word — the shader reads it in this order:
        //   [0]                          mixed-cube count N
        //   [1 .. 16385)                 packed uint16 cube addresses (two per word)
        //   [16385 .. 16385+N*23)        micro masks, 23 words per mixed cube
        // Address 0 is empty, 0xffff is solid, and 1..N are one-based mask slots.
        out.pool.push_back(static_cast<uint32_t>(blob.mixedCubeIdx.size()));
        std::vector<uint16_t> addresses(ChunkLightOccupancy::kCubeCells, 0u);
        for (size_t i = 0; i < blob.mixedCubeIdx.size(); ++i) {
            const uint32_t ci = blob.mixedCubeIdx[i];
            if (ci >= ChunkLightOccupancy::kCubeCells || !blob.cubeIsMixed(static_cast<int>(ci)) ||
                blob.cubeIsSolid(static_cast<int>(ci)) || addresses[ci] != 0u) continue;
            addresses[ci] = static_cast<uint16_t>(i + 1u);
        }
        for (int ci = 0; ci < ChunkLightOccupancy::kCubeCells; ++ci)
            if (blob.cubeIsSolid(ci)) addresses[static_cast<size_t>(ci)] = 0xffffu;
        for (int pair = 0; pair < ChunkLightOccupancy::kCubeCells / 2; ++pair) {
            const uint32_t lo = addresses[static_cast<size_t>(pair) * 2];
            const uint32_t hi = addresses[static_cast<size_t>(pair) * 2 + 1];
            out.pool.push_back(lo | (hi << 16));
        }
        out.pool.insert(out.pool.end(), blob.microWords.begin(), blob.microWords.end());
    }
    return out;
}

// ---------------------------------------------------------------------------------------------
// THE TRAVERSAL. An Amanatides & Woo DDA in MICRO space: it visits every micro cell the segment
// passes through, in order, and cannot skip one.
//
// This replaced a fixed-step march, which was measured to be structurally wrong rather than merely
// mistuned (docs/archive/UnifiedLightingPlan.md D0): a fixed step is only safe when it is smaller than the
// thinnest feature, the thinnest feature is 1/9 u, and sampling that finely over a 24 u sky ray
// costs ~432 samples per ray. The compromise that made it affordable — coarsening beyond 3 u — is
// exactly what made a 1-micro roof invisible, so a sealed room read 0.536 sky instead of 0.
//
// A DDA has no such trade: cost is the number of cells actually crossed, and correctness does not
// depend on feature thickness at all.
// ---------------------------------------------------------------------------------------------
namespace {

/// Walk micro cells from `from` to `to` (absolute world units). Returns true if any is solid.
/// `skipCells` ignores that many cells at the start — how a surface avoids shadowing itself.
/// `testEndCell` - see phxDdaHitsSolidEx in occupancy.glsl. False reproduces the long-standing
/// semantics (the cell containing the end point is NOT tested); the light march passes true.
bool ddaHitsSolid(const PackedOccupancyPool& packed, const glm::vec3& from, const glm::vec3& to,
                  int skipCells, int maxCells, int* cellsOut, glm::ivec3* firstHitOut,
                  bool testEndCell = false) {
    const float density = static_cast<float>(packed.microPerAxis);
    const glm::vec3 a = from * density, b = to * density;          // micro space
    const glm::vec3 d = b - a;
    const float len = glm::length(d);
    if (cellsOut) *cellsOut = 0;
    if (len < 1e-6f) return false;
    const glm::vec3 dir = d / len;

    glm::ivec3 cell{static_cast<int>(std::floor(a.x)), static_cast<int>(std::floor(a.y)),
                    static_cast<int>(std::floor(a.z))};
    const glm::ivec3 last{static_cast<int>(std::floor(b.x)), static_cast<int>(std::floor(b.y)),
                          static_cast<int>(std::floor(b.z))};

    glm::ivec3 step;
    glm::vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9f) {
            step[i] = 1;
            tMax[i] = (static_cast<float>(cell[i] + 1) - a[i]) / dir[i];
            tDelta[i] = 1.0f / dir[i];
        } else if (dir[i] < -1e-9f) {
            step[i] = -1;
            tMax[i] = (a[i] - static_cast<float>(cell[i])) / -dir[i];
            tDelta[i] = 1.0f / -dir[i];
        } else {
            step[i] = 0;
            tMax[i] = std::numeric_limits<float>::max();
            tDelta[i] = std::numeric_limits<float>::max();
        }
    }

    for (int n = 0; n < maxCells; ++n) {
        if (n >= skipCells && packedPoolSolidAt(packed, cell)) {
            if (cellsOut) *cellsOut = n;
            if (firstHitOut) *firstHitOut = cell;
            return true;
        }
        if (cell == last) { if (cellsOut) *cellsOut = n; return false; }

        // Advance across the nearest cell boundary.
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += step.x; tMax.x += tDelta.x; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; }
        } else {
            if (tMax.y < tMax.z) { cell.y += step.y; tMax.y += tDelta.y; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; }
        }
        if (tMax.x > len && tMax.y > len && tMax.z > len) {
            if (testEndCell && n + 1 >= skipCells && packedPoolSolidAt(packed, cell)) {
                if (cellsOut) *cellsOut = n + 1;
                if (firstHitOut) *firstHitOut = cell;
                return true;
            }
            if (cellsOut) *cellsOut = n;
            return false;
        }
    }
    if (cellsOut) *cellsOut = maxCells;
    return false;
}

/// World-unit length of the contiguous SOLID run containing `lightWorld`, measured outward along
/// `dirOut`. 0.0 when the light sits in air. Mirrors occupancy.glsl's phxEmitterRunLength exactly —
/// see it for why the emitter's body is measured rather than assumed to be a fixed size.
float emitterRunLength(const PackedOccupancyPool& packed, const glm::vec3& lightWorld,
                       const glm::vec3& dirOut, int maxCells) {
    const float density = static_cast<float>(packed.microPerAxis);
    const glm::vec3 a = lightWorld * density;   // micro space
    glm::ivec3 cell{static_cast<int>(std::floor(a.x)), static_cast<int>(std::floor(a.y)),
                    static_cast<int>(std::floor(a.z))};

    glm::ivec3 step;
    glm::vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dirOut[i] > 1e-9f) {
            step[i] = 1;
            tMax[i] = (static_cast<float>(cell[i] + 1) - a[i]) / dirOut[i];
            tDelta[i] = 1.0f / dirOut[i];
        } else if (dirOut[i] < -1e-9f) {
            step[i] = -1;
            tMax[i] = (a[i] - static_cast<float>(cell[i])) / -dirOut[i];
            tDelta[i] = 1.0f / -dirOut[i];
        } else {
            step[i] = 0;
            tMax[i] = std::numeric_limits<float>::max();
            tDelta[i] = std::numeric_limits<float>::max();
        }
    }

    float t = 0.0f;   // micro units travelled so far
    for (int n = 0; n < maxCells; ++n) {
        if (!packedPoolSolidAt(packed, cell)) return t / density;   // reached air: the run ends here
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { t = tMax.x; cell.x += step.x; tMax.x += tDelta.x; }
            else                 { t = tMax.z; cell.z += step.z; tMax.z += tDelta.z; }
        } else {
            if (tMax.y < tMax.z) { t = tMax.y; cell.y += step.y; tMax.y += tDelta.y; }
            else                 { t = tMax.z; cell.z += step.z; tMax.z += tDelta.z; }
        }
    }
    return t / density;
}

}  // namespace

LightVisibility packedPoolLightVisibility(const PackedOccupancyPool& packed,
                                          const glm::vec3& surfaceWorld,
                                          const glm::vec3& geomNormal,
                                          const glm::vec3& lightWorld,
                                          float emitterExtent,
                                          int maxSteps) {
    LightVisibility out;

    const float density = static_cast<float>(packed.microPerAxis);
    // Start at the centre of the air cell adjacent to the receiver face: far enough to absorb
    // raster/interpolation error, but never far enough to skip a one-cell-thick corner occluder.
    const glm::vec3 start = surfaceWorld + geomNormal * (0.5f / density);
    const glm::vec3 delta = lightWorld - start;
    const float dist = glm::length(delta);
    if (dist < 1e-4f) return out;
    const glm::vec3 dir = delta / dist;

    // Stop short of the light by the MEASURED extent of the emitter's own body — must stay identical
    // to occupancy.glsl's phxLightVisibility, which carries the full reasoning. Briefly: an emissive
    // voxel is solid with its light at the cell centre, so it occludes its own light; stopping a flat
    // half voxel short fixed that and let ANY light within 0.5 u of a wall shine through the wall (a
    // hearth's flame sits in a firebox cut into masonry, and lit the lawn outside the house).
    // Measuring the run excludes exactly the emitter and nothing else.
    // G-157: bounded by the emitter's OWN size, so the run cannot continue past the
    // emitter into the wall it is mounted on. Must stay identical to occupancy.glsl.
    const int runCells = std::min(std::max(static_cast<int>(
        std::ceil(std::max(emitterExtent, 0.0f) * density)), 1), 32);
    const float runEnd = emitterRunLength(packed, lightWorld, -dir, runCells);
    const glm::vec3 target = start + dir * std::max(dist - runEnd - (0.1f / density), 0.0f);

    int cells = 0;
    glm::ivec3 hit{0};
    const bool blocked = ddaHitsSolid(packed, start, target, /*skipCells=*/0, maxSteps,
                                      &cells, &hit, /*testEndCell=*/true);
    out.steps = cells;
    out.cappedOut = cells >= maxSteps;
    if (blocked) {
        out.visible = false;
        out.firstHitMicro = hit;
    }
    return out;
}

bool packedPoolLightVisibleTwoLevel(const PackedOccupancyPool& packed, const glm::vec3& surfaceWorld,
                                    const glm::vec3& geomNormal, const glm::vec3& lightWorld,
                                    float emitterExtent) {
    // Line for line the GLSL phxLightVisibility since L3a: the same start, emitter run and target as
    // packedPoolLightVisibility above (the reference), then the two-level walk instead of the micro march.
    const float density = static_cast<float>(packed.microPerAxis);
    const glm::vec3 start = surfaceWorld + geomNormal * (0.5f / density);
    const glm::vec3 delta = lightWorld - start;
    const float dist = glm::length(delta);
    if (dist < 1e-4f) return true;
    const glm::vec3 dir = delta / dist;
    // G-157: the run is bounded by the emitter's own size (see the reference above).
    const int runCells = std::min(std::max(static_cast<int>(
        std::ceil(std::max(emitterExtent, 0.0f) * density)), 1), 32);
    const float runEnd = emitterRunLength(packed, lightWorld, -dir, runCells);
    const glm::vec3 target = start + dir * std::max(dist - runEnd - (0.1f / density), 0.0f);
    // G-157: the target cell is tested too. packedPoolSegmentBlocked skips it (it mirrors the micro
    // march's stop-one-short); here the stop-short is the emitter's extent, so that cell is the first
    // thing beyond the emitter - the wall a flush sconce sits on. Same as ddaHitsSolid(testEndCell=true).
    if (packedPoolSegmentBlocked(packed, start, target)) return false;
    return !packedPoolSolidAt(packed, glm::ivec3(glm::floor(target * density)));
}

float packedPoolAreaLightVisibility(const PackedOccupancyPool& packed,
                                    const glm::vec3& surfaceWorld,
                                    const glm::vec3& geomNormal,
                                    const glm::vec3& primaryLightWorld,
                                    const glm::vec3& areaCenterWorld,
                                    const glm::vec3& areaHalfExtent,
                                    float emitterExtent) {
    const float primary = packedPoolLightVisibleTwoLevel(
        packed, surfaceWorld, geomNormal, primaryLightWorld, emitterExtent) ? 1.0f : 0.0f;
    const glm::vec3 usableHalf = glm::max(areaHalfExtent - glm::vec3(0.5f / 8.0f), glm::vec3(0.0f));
    if (std::max(usableHalf.x, std::max(usableHalf.y, usableHalf.z)) <= 1.0e-5f) return primary;

    const glm::vec3 mirrored = glm::clamp(
        areaCenterWorld - (primaryLightWorld - areaCenterWorld),
        areaCenterWorld - usableHalf, areaCenterWorld + usableHalf);
    const float farSide = packedPoolLightVisibleTwoLevel(
        packed, surfaceWorld, geomNormal, mirrored, emitterExtent) ? 1.0f : 0.0f;
    return (primary + farSide) * 0.5f;
}

namespace {
/// Fixed hemisphere directions in TANGENT space (z = surface normal): one straight up, then two
/// rings. Deterministic and shared with the shader — a random or per-frame-jittered set would make
/// the result noisy and impossible to compare between captures, which is exactly what the M3 gates
/// need to do.
const glm::vec3 kSkyDirsTangent[9] = {
    { 0.000f,  0.000f, 1.000f},
    { 0.500f,  0.000f, 0.866f}, {-0.500f,  0.000f, 0.866f},
    { 0.000f,  0.500f, 0.866f}, { 0.000f, -0.500f, 0.866f},
    { 0.612f,  0.612f, 0.500f}, {-0.612f,  0.612f, 0.500f},
    { 0.612f, -0.612f, 0.500f}, {-0.612f, -0.612f, 0.500f},
};
}  // namespace

float packedPoolSkyVisibility(const PackedOccupancyPool& packed, const glm::vec3& surfaceWorld,
                              const glm::vec3& geomNormal, float reach, int rays) {
    const glm::vec3 Ng = glm::normalize(geomNormal);
    // Stable tangent basis. Voxel faces are axis-aligned, so this is exact rather than approximate.
    const glm::vec3 up = (std::abs(Ng.y) < 0.999f) ? glm::vec3(0, 1, 0) : glm::vec3(1, 0, 0);
    const glm::vec3 T = glm::normalize(glm::cross(up, Ng));
    const glm::vec3 B = glm::cross(Ng, T);

    const float density = static_cast<float>(packed.microPerAxis);
    const glm::vec3 start = surfaceWorld + Ng * (0.01f / density);
    const int n = std::min(rays, 9);

    // TWO-RATE MARCH. Measured why: at a uniform 1/9 step a 96-step ray reaches only ~10.7 u, and
    // a diagonal ray inside a 9x7x9 SEALED room then ran out of reach without hitting anything and
    // was counted as sky — a sealed room reading 0.077 instead of 0. Reach, not resolution, is what
    // decides whether a room reads as enclosed, so the march keeps micro resolution close in (where
    // 2-micro walls and ledges live) and coarsens beyond it to buy the range a room needs.
    // DDA per ray — exact regardless of how thin the roof is. The previous two-rate march coarsened
    // beyond 3 u and therefore stepped over 1-micro roofs, which is what made a sealed room read
    // 0.536 sky instead of 0 (D0). Cost is now cells-crossed, capped.
    const int kMaxCells = static_cast<int>(reach * density) * 2;

    float lit = 0.0f, total = 0.0f;
    for (int r = 0; r < n; ++r) {
        const glm::vec3 d = kSkyDirsTangent[r];
        const glm::vec3 dir = glm::normalize(T * d.x + B * d.y + Ng * d.z);
        const float w = std::max(0.0f, glm::dot(dir, Ng));   // cosine weight
        total += w;
        if (!ddaHitsSolid(packed, start, start + dir * reach, 0, kMaxCells, nullptr, nullptr))
            lit += w;
    }
    return total > 0.0f ? lit / total : 1.0f;
}

size_t blobWords(const ChunkLightOccupancy& blob) {
    // 1 count word + one packed uint16 direct address per cube + micro masks.
    // Kept beside packOccupancyPool so the two cannot drift; a smaller number here would let a
    // blob be admitted that does not fit, and the tail would be truncated.
    return 1 + static_cast<size_t>(ChunkLightOccupancy::kCubeCells) / 2
             + blob.microWords.size();
}

std::vector<std::pair<glm::ivec3, ChunkLightOccupancy>> selectChunksThatFit(
    const std::vector<std::pair<glm::ivec3, ChunkLightOccupancy>>& chunks,
    size_t capacityWords, size_t& droppedOut) {
    std::vector<ChunkBlobRef> refs;
    refs.reserve(chunks.size());
    for (const auto& [origin, blob] : chunks) refs.emplace_back(origin, &blob);
    std::vector<std::pair<glm::ivec3, ChunkLightOccupancy>> kept;
    for (const auto& [origin, bp] : selectChunksThatFit(refs, capacityWords, droppedOut)) kept.emplace_back(origin, *bp);
    return kept;
}

std::vector<ChunkBlobRef> selectChunksThatFit(const std::vector<ChunkBlobRef>& chunks, size_t capacityWords,
                                              size_t& droppedOut) {
    std::vector<ChunkBlobRef> kept;
    kept.reserve(chunks.size());
    size_t used = 0;
    droppedOut = 0;
    for (const auto& entry : chunks) {
        const size_t w = blobWords(*entry.second);
        // Strictly whole chunks: if it does not fit, skip it and keep trying the rest — a later
        // chunk may be small enough. Never admit a partial blob.
        if (used + w > capacityWords) { ++droppedOut; continue; }
        used += w;
        kept.push_back(entry);
    }
    return kept;
}

bool packedPoolSolidAt(const PackedOccupancyPool& packed, const glm::ivec3& worldMicro) {
    if (packed.directory.empty()) return false;   // never packed — no occluders, not garbage
    const int slot = PackedOccupancyPool::directoryIndexForMicro(worldMicro, packed.boxMinChunk,
                                                                  packed.microPerAxis);
    if (slot < 0) return false;
    const uint32_t base = packed.directory[static_cast<size_t>(slot)];
    if (base == PackedOccupancyPool::kNoChunk) return false;

    constexpr int MW = ChunkLightOccupancy::kMicroWordsPerCube;     // 23
    constexpr size_t addressWords = ChunkLightOccupancy::kCubeCells / 2;
    const int mpc = ChunkLightOccupancy::kChunk * packed.microPerAxis;

    // Chunk-local micro coords. Positive modulo, for the same reason floorDiv exists.
    auto mod = [mpc](int v) { const int m = v % mpc; return m < 0 ? m + mpc : m; };
    const glm::ivec3 local{mod(worldMicro.x), mod(worldMicro.y), mod(worldMicro.z)};

    const glm::ivec3 cube{local.x / packed.microPerAxis,
                          local.y / packed.microPerAxis,
                          local.z / packed.microPerAxis};
    const int ci = ChunkLightOccupancy::cubeIndex(cube);

    const size_t addressBase = base + 1;
    const uint32_t pair = packed.pool[addressBase + static_cast<size_t>(ci) / 2];
    const uint32_t address = (ci & 1) ? (pair >> 16) : (pair & 0xffffu);
    if (address == 0xffffu) return true;
    if (address == 0u) return false;

    // A mixed address is the one-based micro-mask slot. A corrupt count or address costs one
    // empty answer, never an out-of-bounds read.
    const uint32_t n = packed.pool[base];
    if (n > 32768u) return false;
    const size_t microBlocksBase = addressBase + addressWords;
    if (microBlocksBase + static_cast<size_t>(n) * MW > packed.pool.size()) return false;
    const uint32_t rank = address - 1u;
    if (rank >= n) return false;

    const glm::ivec3 inCube{local.x % packed.microPerAxis,
                            local.y % packed.microPerAxis,
                            local.z % packed.microPerAxis};
    const int bit = ChunkLightOccupancy::microIndex(inCube, packed.microPerAxis);
    const size_t microBase = microBlocksBase + static_cast<size_t>(rank) * MW;
    return (packed.pool[microBase + static_cast<size_t>(bit >> 5)] >> (bit & 31)) & 1u;
}

RepackPlan chooseRepackOrder(const std::vector<RepackCandidate>& changed, int budget) {
    RepackPlan plan;
    const size_t cap = budget > 0 ? static_cast<size_t>(budget) : 0;
    for (int pass = 0; pass < 2; ++pass) {               // pass 0: edits, pass 1: first-time residency
        const bool wantResident = (pass == 0);
        for (size_t i = 0; i < changed.size(); ++i) {
            if (changed[i].alreadyResident != wantResident) continue;
            if (plan.order.size() < cap) { plan.order.push_back(i); continue; }
            ++(wantResident ? plan.editBacklog : plan.residencyBacklog);
        }
    }
    return plan;
}

OccupancyState packedPoolOccupancyState(const PackedOccupancyPool& packed, const glm::ivec3& worldMicro) {
    // The three ways the pool can know nothing — the same three packedPoolSolidAt folds into
    // "not solid". Mirrors phxOccupancyState line for line.
    if (packed.directory.empty()) return OccupancyState::Unknown;
    const int slot = PackedOccupancyPool::directoryIndexForMicro(worldMicro, packed.boxMinChunk,
                                                                  packed.microPerAxis);
    if (slot < 0) return OccupancyState::Unknown;
    if (packed.directory[static_cast<size_t>(slot)] == PackedOccupancyPool::kNoChunk)
        return OccupancyState::Unknown;
    return packedPoolSolidAt(packed, worldMicro) ? OccupancyState::Solid : OccupancyState::Empty;
}

CubeOccupancy packedPoolCubeOccupancy(const PackedOccupancyPool& packed,
                                      const glm::ivec3& worldCube) {
    if (packed.directory.empty()) return CubeOccupancy::Empty;   // never packed — no occluders

    // Address through the micro path so there is ONE addressing implementation to be wrong.
    // A cube's min corner in micro units lands inside that cube by construction.
    const glm::ivec3 worldMicro = worldCube * packed.microPerAxis;
    const int slot = PackedOccupancyPool::directoryIndexForMicro(worldMicro, packed.boxMinChunk,
                                                                  packed.microPerAxis);
    if (slot < 0) return CubeOccupancy::Empty;                   // outside the resident box
    const uint32_t base = packed.directory[static_cast<size_t>(slot)];
    if (base == PackedOccupancyPool::kNoChunk) return CubeOccupancy::Empty;

    const int mpc = ChunkLightOccupancy::kChunk * packed.microPerAxis;
    auto mod = [mpc](int v) { const int m = v % mpc; return m < 0 ? m + mpc : m; };
    const glm::ivec3 local{mod(worldMicro.x), mod(worldMicro.y), mod(worldMicro.z)};
    const glm::ivec3 cube{local.x / packed.microPerAxis,
                          local.y / packed.microPerAxis,
                          local.z / packed.microPerAxis};
    const int ci = ChunkLightOccupancy::cubeIndex(cube);

    const uint32_t pair = packed.pool[base + 1 + static_cast<size_t>(ci) / 2];
    const uint32_t address = (ci & 1) ? (pair >> 16) : (pair & 0xffffu);
    if (address == 0xffffu) return CubeOccupancy::Solid;
    return address == 0u ? CubeOccupancy::Empty : CubeOccupancy::Mixed;
}


bool packedPoolSegmentHitsSolid(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                                const glm::vec3& toWorld, int maxCells) {
    return ddaHitsSolid(packed, fromWorld, toWorld, /*skipCells=*/0, maxCells, nullptr, nullptr);
}

bool packedPoolSegmentBlocked(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                              const glm::vec3& toWorld) {
    // Line for line the GLSL phxSegmentBlocked. Change one, change both.
    const glm::vec3 d = toWorld - fromWorld;
    const float len = glm::length(d);
    if (len < 1e-6f) return false;
    const glm::vec3 dir = d / len;
    const float density = static_cast<float>(packed.microPerAxis);

    glm::ivec3 cell{static_cast<int>(std::floor(fromWorld.x)), static_cast<int>(std::floor(fromWorld.y)),
                    static_cast<int>(std::floor(fromWorld.z))};
    const glm::ivec3 last{static_cast<int>(std::floor(toWorld.x)), static_cast<int>(std::floor(toWorld.y)),
                          static_cast<int>(std::floor(toWorld.z))};

    glm::ivec3 step;
    glm::vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9f) {
            step[i] = 1;
            tMax[i] = (static_cast<float>(cell[i] + 1) - fromWorld[i]) / dir[i];
            tDelta[i] = 1.0f / dir[i];
        } else if (dir[i] < -1e-9f) {
            step[i] = -1;
            tMax[i] = (fromWorld[i] - static_cast<float>(cell[i])) / -dir[i];
            tDelta[i] = 1.0f / -dir[i];
        } else {
            step[i] = 0;
            tMax[i] = std::numeric_limits<float>::max();
            tDelta[i] = std::numeric_limits<float>::max();
        }
    }

    // End-cell semantics mirrored from the micro march, case by case -- see the comment on
    // phxSegmentBlocked in occupancy.glsl. Change one, change both.
    float tEnter = 0.0f;
    const int maxCubes = static_cast<int>(3.0f * len) + 4;
    const glm::ivec3 endMicro{static_cast<int>(std::floor(toWorld.x * density)), static_cast<int>(std::floor(toWorld.y * density)),
                              static_cast<int>(std::floor(toWorld.z * density))};
    for (int n = 0; n < maxCubes; ++n) {
        const CubeOccupancy st = packedPoolCubeOccupancy(packed, cell);
        const float tExit = std::min(std::min(tMax.x, tMax.y), std::min(tMax.z, len));
        const float a = (n == 0) ? 0.0f : tEnter + 1e-4f;
        const glm::vec3 aPos = fromWorld + dir * a;
        const glm::ivec3 aMicro{static_cast<int>(std::floor(aPos.x * density)), static_cast<int>(std::floor(aPos.y * density)),
                                static_cast<int>(std::floor(aPos.z * density))};
        const bool firstIsEnd = (n > 0) && (cell == last) && (aMicro == endMicro);
        if (st == CubeOccupancy::Solid) {
            if (cell != last || n == 0) return true;
            return !firstIsEnd;
        }
        if (st == CubeOccupancy::Mixed && !firstIsEnd) {
            const float b = std::min(tExit + 1e-4f, len);
            if (b > a && ddaHitsSolid(packed, aPos, fromWorld + dir * b, 0, 64, nullptr, nullptr))
                return true;
        }
        if (cell == last || tExit >= len) return false;
        tEnter = tExit;
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += step.x; tMax.x += tDelta.x; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; }
        } else {
            if (tMax.y < tMax.z) { cell.y += step.y; tMax.y += tDelta.y; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; }
        }
    }
    return false;
}

namespace {

/// Micro march with hit reporting, line for line the GLSL phxDdaTraceFrom. `axis` is IN: the axis of
/// the step that entered the start cell (1 for a fresh ray, as in phxDdaTrace), and OUT on a miss:
/// the axis of the step that entered the segment's END cell (the cell this march never tests), which
/// is what a continuation starting there needs as its seed.
bool ddaTraceFrom(const PackedOccupancyPool& packed, const glm::vec3& from, const glm::vec3& to,
                  int maxCells, int& axis, glm::ivec3& hitCell, int& hitAxis) {
    const float density = static_cast<float>(packed.microPerAxis);
    const glm::vec3 a = from * density, b = to * density;
    const glm::vec3 d = b - a;
    const float len = glm::length(d);
    if (len < 1e-6f) return false;
    const glm::vec3 dir = d / len;

    glm::ivec3 cell{static_cast<int>(std::floor(a.x)), static_cast<int>(std::floor(a.y)),
                    static_cast<int>(std::floor(a.z))};
    const glm::ivec3 last{static_cast<int>(std::floor(b.x)), static_cast<int>(std::floor(b.y)),
                          static_cast<int>(std::floor(b.z))};
    glm::ivec3 step;
    glm::vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9f) {
            step[i] = 1;  tMax[i] = (static_cast<float>(cell[i] + 1) - a[i]) / dir[i]; tDelta[i] = 1.0f / dir[i];
        } else if (dir[i] < -1e-9f) {
            step[i] = -1; tMax[i] = (a[i] - static_cast<float>(cell[i])) / -dir[i];    tDelta[i] = 1.0f / -dir[i];
        } else {
            step[i] = 0;  tMax[i] = std::numeric_limits<float>::max();                 tDelta[i] = std::numeric_limits<float>::max();
        }
    }
    for (int n = 0; n < maxCells; ++n) {
        if (packedPoolSolidAt(packed, cell)) { hitCell = cell; hitAxis = axis; return true; }
        if (cell == last) return false;
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += step.x; tMax.x += tDelta.x; axis = 0; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; axis = 2; }
        } else {
            if (tMax.y < tMax.z) { cell.y += step.y; tMax.y += tDelta.y; axis = 1; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; axis = 2; }
        }
        if (tMax.x > len && tMax.y > len && tMax.z > len) return false;
    }
    return false;
}

/// The cube walk, line for line the GLSL phxDdaTraceTwoLevelFrom. `seedAxis` = the axis of the step
/// that entered the START micro cell (1 for a fresh ray).
bool traceTwoLevelFrom(const PackedOccupancyPool& packed, const glm::vec3& fromWorld, const glm::vec3& toWorld,
                       int seedAxis, glm::ivec3& hitCell, int& hitAxis) {
    // The cube walk and its end-cell cases are packedPoolSegmentBlocked's; what is added is WHICH
    // micro cell was hit:
    //   solid cube -> the first micro cell of the segment inside it (the start cell for n == 0),
    //                 entered along the cube step's axis (the seed for n == 0, as the micro march);
    //   mixed cube -> the micro march over this cube's slice, seeded with that same entry axis.
    const glm::vec3 d = toWorld - fromWorld;
    const float len = glm::length(d);
    if (len < 1e-6f) return false;
    const glm::vec3 dir = d / len;
    const float density = static_cast<float>(packed.microPerAxis);
    const int densityI = packed.microPerAxis;

    glm::ivec3 cell{static_cast<int>(std::floor(fromWorld.x)), static_cast<int>(std::floor(fromWorld.y)),
                    static_cast<int>(std::floor(fromWorld.z))};
    const glm::ivec3 last{static_cast<int>(std::floor(toWorld.x)), static_cast<int>(std::floor(toWorld.y)),
                          static_cast<int>(std::floor(toWorld.z))};
    glm::ivec3 step;
    glm::vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9f) {
            step[i] = 1;  tMax[i] = (static_cast<float>(cell[i] + 1) - fromWorld[i]) / dir[i]; tDelta[i] = 1.0f / dir[i];
        } else if (dir[i] < -1e-9f) {
            step[i] = -1; tMax[i] = (fromWorld[i] - static_cast<float>(cell[i])) / -dir[i];    tDelta[i] = 1.0f / -dir[i];
        } else {
            step[i] = 0;  tMax[i] = std::numeric_limits<float>::max();                         tDelta[i] = std::numeric_limits<float>::max();
        }
    }

    float tEnter = 0.0f;
    int cubeAxis = seedAxis;
    const int maxCubes = static_cast<int>(3.0f * len) + 4;
    const glm::ivec3 endMicro{static_cast<int>(std::floor(toWorld.x * density)), static_cast<int>(std::floor(toWorld.y * density)),
                              static_cast<int>(std::floor(toWorld.z * density))};
    for (int n = 0; n < maxCubes; ++n) {
        const CubeOccupancy st = packedPoolCubeOccupancy(packed, cell);
        const float tExit = std::min(std::min(tMax.x, tMax.y), std::min(tMax.z, len));
        const float a = (n == 0) ? 0.0f : tEnter + 1e-4f;
        const glm::vec3 aPos = fromWorld + dir * a;
        const glm::ivec3 aMicro{static_cast<int>(std::floor(aPos.x * density)), static_cast<int>(std::floor(aPos.y * density)),
                                static_cast<int>(std::floor(aPos.z * density))};
        const bool firstIsEnd = (n > 0) && (cell == last) && (aMicro == endMicro);
        if (st == CubeOccupancy::Solid) {
            if (cell != last || n == 0 || !firstIsEnd) {
                // The entry cell, located AT the face crossing rather than 1e-4 u past it (the
                // offset can cross a micro boundary on another axis and report the neighbour): on
                // the entry axis it is the cube's boundary micro cell, on the others the crossing.
                glm::ivec3 e = aMicro;
                if (n > 0) {
                    const glm::vec3 p = (fromWorld + dir * tEnter) * density;
                    e = glm::ivec3{static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)),
                                   static_cast<int>(std::floor(p.z))};
                    e[cubeAxis] = step[cubeAxis] > 0 ? cell[cubeAxis] * densityI
                                                     : cell[cubeAxis] * densityI + densityI - 1;
                }
                hitCell = e; hitAxis = cubeAxis; return true;
            }
            return false;
        }
        if (st == CubeOccupancy::Mixed && !firstIsEnd) {
            const float b = std::min(tExit + 1e-4f, len);
            int sliceAxis = cubeAxis;
            if (b > a && ddaTraceFrom(packed, aPos, fromWorld + dir * b, 64, sliceAxis, hitCell, hitAxis))
                return true;
        }
        if (cell == last || tExit >= len) return false;
        tEnter = tExit;
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += step.x; tMax.x += tDelta.x; cubeAxis = 0; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; cubeAxis = 2; }
        } else {
            if (tMax.y < tMax.z) { cell.y += step.y; tMax.y += tDelta.y; cubeAxis = 1; }
            else                 { cell.z += step.z; tMax.z += tDelta.z; cubeAxis = 2; }
        }
    }
    return false;
}

}  // namespace

bool packedPoolTraceMicro(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                          const glm::vec3& toWorld, int maxCells, glm::ivec3& hitCell, int& hitAxis) {
    int axis = 1;
    return ddaTraceFrom(packed, fromWorld, toWorld, maxCells, axis, hitCell, hitAxis);
}

bool packedPoolTraceTwoLevel(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                             const glm::vec3& toWorld, glm::ivec3& hitCell, int& hitAxis) {
    return traceTwoLevelFrom(packed, fromWorld, toWorld, 1, hitCell, hitAxis);
}

bool packedPoolTraceProbe(const PackedOccupancyPool& packed, const glm::vec3& fromWorld,
                          const glm::vec3& toWorld, glm::ivec3& hitCell, int& hitAxis) {
    // Line for line the GLSL phxDdaTraceProbe. The first kProbeExactReach units are the micro march
    // (exact through the corner neighbourhood a lattice-started ray begins in); the rest is the cube
    // walk, starting on the micro march's untested end cell with its entry axis.
    const glm::vec3 d = toWorld - fromWorld;
    const float len = glm::length(d);
    int axis = 1;
    if (len <= kProbeExactReach)
        return ddaTraceFrom(packed, fromWorld, toWorld, 64, axis, hitCell, hitAxis);
    const glm::vec3 mid = fromWorld + d * (kProbeExactReach / len);
    if (ddaTraceFrom(packed, fromWorld, mid, 64, axis, hitCell, hitAxis)) return true;
    return traceTwoLevelFrom(packed, mid, toWorld, axis, hitCell, hitAxis);
}

}  // namespace Graphics
}  // namespace Phyxel
