#pragma once

// Shared helpers for the WorldForge realization tests (RoadFieldSeamTest, BridgeSpanTest):
// generated chunks read as a MICRO-cell occupancy field for TraversalProbe, so a test can
// ask whether a character-box can actually WALK the road, deck or ford the generator emits.
//
// PORT(voxfound): was a map of generated Phyxel::Chunk objects (WorldGenerator::generateChunk) read through
// getCubeAt / hasSubcubeAt / getMicrocubeAt; now main's 1/8 m WorldStore, each engine chunk generated lazily by
// WorldStore::fromRegion (forEachRegionChunk - the switched world's generation path, no flora, as before) and read
// through WorldReads::occupiedMicro (the 1/8 m voxel under a 1/9 m micro cell's centre), because Chunk, Subcube,
// Microcube and generateChunk were deleted on main. The struct keeps its name so its users read as they did.
// genChunkAt (it returned a Chunk) has no successor: its one remaining user, the live-site rig, generates through
// Testing::VoxFoundTestWorld.

#include <set>
#include <tuple>

#include <glm/glm.hpp>

#include "VoxFoundTestWorld.h"
#include "core/WorldGenerator.h"

namespace Phyxel::ForgeTest {

inline int floorDiv32(int a) { return a >= 0 ? a / 32 : (a - 31) / 32; }
inline int floorDivN(int a, int n) { return a >= 0 ? a / n : (a - n + 1) / n; }
inline int floorModN(int a, int n) { return a - floorDivN(a, n) * n; }

// Generated terrain as a MICRO-cell occupancy field (1 cube = 9 micros per axis) for TraversalProbe. Chunks generate
// lazily on first touch and are kept.
struct ChunkMicroWorld {
    WorldGenerator& gen;
    Phyxel::Testing::VoxFoundTestWorld world;
    std::set<std::tuple<int, int, int>> asked;
    explicit ChunkMicroWorld(WorldGenerator& g) : gen(g) {}
    // Makes engine chunk (cx, cy, cz) resident (generated on first touch).
    void ensureChunk(int cx, int cy, int cz) {
        if (!asked.insert(std::make_tuple(cx, cy, cz)).second) return;
        const glm::ivec3 cc(cx, cy, cz);
        world.generate(gen, cc, cc, nullptr);
    }
    bool solidMicro(int mx, int my, int mz) {
        const int wx = floorDivN(mx, 9), wy = floorDivN(my, 9), wz = floorDivN(mz, 9);
        ensureChunk(floorDiv32(wx), floorDiv32(wy), floorDiv32(wz));
        return world.solidMicro(mx, my, mz);
    }
};

}  // namespace Phyxel::ForgeTest
