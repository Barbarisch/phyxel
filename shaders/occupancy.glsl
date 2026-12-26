// ============================================================================================
// occupancy.glsl — THE sub-voxel occupancy query and light-visibility trace, shared by every
// shader that shades a light. Sibling of lighting.glsl.
//
// WHY THIS EXISTS (docs/UnifiedLightingPlan.md U2 / D14). The visibility term lived inside
// voxel.frag alone, while THREE shaders shade point lights: voxel, character and
// transparent_voxel. So a lantern sealed inside a stone room correctly stopped lighting the
// world's voxels — and went right on lighting any CHARACTER standing outside it, and shining
// through GLASS. The reported bug was reported fixed while two thirds of the surfaces that can
// be lit still had no occlusion at all.
//
// CONTRACT, deliberately narrower than lighting.glsl's. lighting.glsl is pure functions with no
// implicit reads of anything. That is impossible here: the occupancy IS two storage buffers, so
// this file declares bindings 11 and 12. What it does NOT do is read any shader's UBO — the
// `occBox` value is passed in as a parameter, because voxel.frag, character.frag and
// transparent_voxel.frag each declare a different prefix of the shared uniform block and none of
// them can be assumed to have reached the same field.
//
// Include this ONLY from a shader whose pipeline uses the shared set-0 layout (every scene
// pipeline does — they all take vulkanDevice.getDescriptorSetLayout()).
//
// occBox: xyz = the covered box's min corner in CHUNK coords (it follows the viewer),
//         w   = bitfield — bit0 occupancy readable, bit1 light tracing on, bit2 sky tracing on.
// ============================================================================================

#ifndef PHYXEL_OCCUPANCY_GLSL
#define PHYXEL_OCCUPANCY_GLSL

// Binding slots default to the scene layout (set 0, bindings 11/12). A pipeline with its OWN
// descriptor layout — the debris compute passes (DebrisInteractionPlan 1c) — #defines these
// before including this file to map the same two buffers onto its next free bindings.
#ifndef PHX_OCC_SET
#define PHX_OCC_SET 0
#endif
#ifndef PHX_OCC_BINDING_DIR
#define PHX_OCC_BINDING_DIR 11
#endif
#ifndef PHX_OCC_BINDING_POOL
#define PHX_OCC_BINDING_POOL 12
#endif
layout(std430, set = PHX_OCC_SET, binding = PHX_OCC_BINDING_DIR)  readonly buffer OccDirectory { uint occDir[]; };
layout(std430, set = PHX_OCC_SET, binding = PHX_OCC_BINDING_POOL) readonly buffer OccPool      { uint occPool[]; };

const uint  PHX_OCC_NO_CHUNK        = 0xFFFFFFFFu;
const int   PHX_OCC_DIR_X           = 32;
const int   PHX_OCC_DIR_Y           = 16;
const int   PHX_OCC_DIR_Z           = 32;
const int   PHX_OCC_ADDRESS_WORDS   = 16384;  // one uint16 direct address per cube, two per word
const int   PHX_OCC_MICRO_WORDS     = 23;     // 729 bits

// bits 8..11 of occBox.w carry the cells/metre for this packed pool. Older producers wrote zero,
// which remains the legacy 9/m grid. VoxFound writes 8 so its 1/8-m rendered voxels and occluders
// share exact boundaries.
int phxOccMicroPerAxis(ivec4 occBox) {
    int density = (occBox.w >> 8) & 15;
    return density == 8 ? 8 : 9;
}

// Floor-divide. GLSL's / truncates toward zero exactly like C++'s, so this must exist for the same
// reason floorDiv does in VoxelLightOccupancy.cpp: world coordinates go negative, and truncation
// folds the two chunks either side of zero onto one directory slot.
int phxFloorDiv(int a, int b) {
    int q = a / b;
    int r = a - q * b;
    return (r != 0 && ((r < 0) != (b < 0))) ? q - 1 : q;
}

/// Is this world MICRO position (world unit * the density encoded in occBox) inside solid matter?
/// THE line-for-line mirror of Phyxel::Graphics::packedPoolSolidAt — that C++ function exists
/// precisely so this addressing is unit-tested before it ever runs on a GPU, where a mistake
/// produces a picture nobody can debug. If you change one, change BOTH.
/// Returns false outside the covered box or when occupancy is absent — degrading to "no
/// occlusion", never to invented geometry.
bool phxOccupancySolid(ivec3 worldMicro, ivec4 occBox) {
    if ((occBox.w & 1) == 0) return false;
    int density = phxOccMicroPerAxis(occBox);
    int microPerChunk = 32 * density;

    ivec3 chunkCoord = ivec3(phxFloorDiv(worldMicro.x, microPerChunk),
                             phxFloorDiv(worldMicro.y, microPerChunk),
                             phxFloorDiv(worldMicro.z, microPerChunk));
    ivec3 c = chunkCoord - occBox.xyz;
    if (c.x < 0 || c.x >= PHX_OCC_DIR_X ||
        c.y < 0 || c.y >= PHX_OCC_DIR_Y ||
        c.z < 0 || c.z >= PHX_OCC_DIR_Z) return false;

    uint base = occDir[c.x + c.y * PHX_OCC_DIR_X + c.z * PHX_OCC_DIR_X * PHX_OCC_DIR_Y];
    if (base == PHX_OCC_NO_CHUNK) return false;

    // Chunk-local micro coords. Positive modulo, same reason as phxFloorDiv.
    ivec3 local = worldMicro - chunkCoord * microPerChunk;

    ivec3 cube = local / density;
    int ci = cube.z + cube.y * 32 + cube.x * 1024;

    uint addressBase = base + 1u;
    uint pair = occPool[addressBase + uint(ci >> 1)];
    uint address = (ci & 1) != 0 ? (pair >> 16u) : (pair & 0xffffu);
    if (address == 0xffffu) return true;
    if (address == 0u) return false;

    // Mixed addresses are one-based mask slots. A corrupt count or address costs one empty answer,
    // never an OOB read.
    uint n = occPool[base];
    if (n > 32768u) return false;
    uint microBlocksBase = addressBase + uint(PHX_OCC_ADDRESS_WORDS);
    if (microBlocksBase + n * uint(PHX_OCC_MICRO_WORDS) > uint(occPool.length())) return false;
    uint rank = address - 1u;
    if (rank >= n) return false;

    ivec3 inCube = local - cube * density;
    int bit = inCube.x + inCube.y * density + inCube.z * density * density;
    uint microBase = microBlocksBase + rank * uint(PHX_OCC_MICRO_WORDS);
    return ((occPool[microBase + uint(bit >> 5)] >> uint(bit & 31)) & 1u) != 0u;
}

/// What the pool KNOWS about a micro cell (DebrisInteractionPlan 1c). phxOccupancySolid answers
/// "not solid" both for known-empty space and for cells it has no data for — right for light
/// (no occlusion), wrong for debris (it would fall through the world). This tells them apart.
/// Known cells defer to phxOccupancySolid, so the mask decode exists once.
/// CPU mirror: packedPoolOccupancyState. If you change one, change BOTH.
const int PHX_OCC_EMPTY   = 0;
const int PHX_OCC_SOLID   = 1;
const int PHX_OCC_UNKNOWN = 2;
int phxOccupancyState(ivec3 worldMicro, ivec4 occBox) {
    if ((occBox.w & 1) == 0) return PHX_OCC_UNKNOWN;   // occupancy not readable this frame
    int microPerChunk = 32 * phxOccMicroPerAxis(occBox);
    ivec3 chunkCoord = ivec3(phxFloorDiv(worldMicro.x, microPerChunk),
                             phxFloorDiv(worldMicro.y, microPerChunk),
                             phxFloorDiv(worldMicro.z, microPerChunk));
    ivec3 c = chunkCoord - occBox.xyz;
    if (c.x < 0 || c.x >= PHX_OCC_DIR_X ||
        c.y < 0 || c.y >= PHX_OCC_DIR_Y ||
        c.z < 0 || c.z >= PHX_OCC_DIR_Z) return PHX_OCC_UNKNOWN;          // outside the box
    if (occDir[c.x + c.y * PHX_OCC_DIR_X + c.z * PHX_OCC_DIR_X * PHX_OCC_DIR_Y] == PHX_OCC_NO_CHUNK)
        return PHX_OCC_UNKNOWN;                                             // chunk not resident
    return phxOccupancySolid(worldMicro, occBox) ? PHX_OCC_SOLID : PHX_OCC_EMPTY;
}

/// Cube-level decode once the containing chunk and its pool base are already known. Short GI
/// receiver rays stay inside one 32 u chunk almost all the time; resolving the directory address
/// once per segment avoids repeating three signed floor-divides and the same uncached directory
/// load at every cube crossed. PHX_OCC_NO_CHUNK means the entire cached chunk is empty.
int phxCubeOccupancyAtBase(ivec3 worldCube, ivec3 chunkCoord, uint base) {
    if (base == PHX_OCC_NO_CHUNK) return 0;
    ivec3 cube = worldCube - chunkCoord * 32;
    int ci = cube.z + cube.y * 32 + cube.x * 1024;
    uint pair = occPool[base + 1u + uint(ci >> 1)];
    uint address = (ci & 1) != 0 ? (pair >> 16u) : (pair & 0xffffu);
    if (address == 0xffffu) return 2;
    return address == 0u ? 0 : 1;
}

/// Resolve one cube's chunk and directory entry. Receiver GI traces all start at the same point;
/// exposing this lets that loop pay the signed divisions and directory read once for up to eight
/// neighbours without changing the general cross-chunk traversal.
uint phxChunkBaseForCube(ivec3 worldCube, ivec4 occBox, out ivec3 chunkCoord) {
    chunkCoord = ivec3(phxFloorDiv(worldCube.x, 32),
                       phxFloorDiv(worldCube.y, 32),
                       phxFloorDiv(worldCube.z, 32));
    if ((occBox.w & 1) == 0) return PHX_OCC_NO_CHUNK;
    ivec3 c = chunkCoord - occBox.xyz;
    if (c.x < 0 || c.x >= PHX_OCC_DIR_X ||
        c.y < 0 || c.y >= PHX_OCC_DIR_Y ||
        c.z < 0 || c.z >= PHX_OCC_DIR_Z) return PHX_OCC_NO_CHUNK;
    return occDir[c.x + c.y * PHX_OCC_DIR_X + c.z * PHX_OCC_DIR_X * PHX_OCC_DIR_Y];
}

/// Cube-level state of one CUBE cell: 0 = empty, 1 = MIXED (carries sub-voxel detail), 2 = solid.
/// The first half of phxOccupancySolid, addressed through the same micro path so there is ONE
/// addressing implementation to be wrong. CPU mirror: packedPoolCubeOccupancy.
int phxCubeOccupancy(ivec3 worldCube, ivec4 occBox) {
    ivec3 chunkCoord;
    uint base = phxChunkBaseForCube(worldCube, occBox, chunkCoord);
    return phxCubeOccupancyAtBase(worldCube, chunkCoord, base);
}

// --------------------------------------------------------------------------------------------
// THE TRAVERSAL — Amanatides & Woo DDA in MICRO space. Visits every micro cell the segment
// crosses, in order, and cannot skip one. CPU mirror: ddaHitsSolid() in VoxelLightOccupancy.cpp.
//
// This replaced a fixed-step march, which was structurally wrong rather than mistuned (D0): a
// fixed step is only safe when it is smaller than the thinnest feature; at 8-9 cells/u, covering
// a 24 u ray safely costs hundreds of samples. The two-rate compromise that made that
// affordable coarsened beyond 3 u and stepped straight over 1-micro roofs — a sealed room read
// 0.536 sky instead of 0, at the ONE wall thickness a hand-built rig had not used.
// --------------------------------------------------------------------------------------------
/// `testEndCell` = does the cell containing the END point count? Normally NO: callers stop
/// one cell short of a light on purpose and that cell is inside the emitter. The light march
/// passes true, because its stop-short is now bounded by the emitter's measured extent, so
/// the end cell is the first thing BEYOND the emitter -- the wall a sconce is mounted on
/// (G-157). Skipping it let a flush sconce light through a one-micro wall.
bool phxDdaHitsSolidEx(vec3 fromWorld, vec3 toWorld, int maxCells, ivec4 occBox,
                       bool testEndCell) {
    float density = float(phxOccMicroPerAxis(occBox));
    vec3 a = fromWorld * density, b = toWorld * density;
    vec3 d = b - a;
    float len = length(d);
    if (len < 1e-6) return false;
    vec3 dir = d / len;

    ivec3 cell = ivec3(floor(a));
    ivec3 last = ivec3(floor(b));

    ivec3 stp;
    vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9) {
            stp[i] = 1;
            tMax[i] = (float(cell[i] + 1) - a[i]) / dir[i];
            tDelta[i] = 1.0 / dir[i];
        } else if (dir[i] < -1e-9) {
            stp[i] = -1;
            tMax[i] = (a[i] - float(cell[i])) / -dir[i];
            tDelta[i] = 1.0 / -dir[i];
        } else {
            stp[i] = 0;
            tMax[i] = 3.4e38;
            tDelta[i] = 3.4e38;
        }
    }

    for (int n = 0; n < maxCells; ++n) {
        if (phxOccupancySolid(cell, occBox)) return true;
        if (cell == last) return false;
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += stp.x; tMax.x += tDelta.x; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; }
        } else {
            if (tMax.y < tMax.z) { cell.y += stp.y; tMax.y += tDelta.y; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; }
        }
        if (tMax.x > len && tMax.y > len && tMax.z > len)
            return testEndCell && phxOccupancySolid(cell, occBox);
    }
    return false;
}

/// The long-standing form: END CELL NOT TESTED. Every caller but the light march wants this.
bool phxDdaHitsSolid(vec3 fromWorld, vec3 toWorld, int maxCells, ivec4 occBox) {
    return phxDdaHitsSolidEx(fromWorld, toWorld, maxCells, occBox, false);
}

/// TWO-LEVEL segment test: does ANY solid matter lie on the segment? Walks CUBE cells (1 u) with
/// the same Amanatides & Woo stepping, answering each cube from its two bits: solid -> blocked,
/// empty -> continue, MIXED -> run the micro DDA over just this cube's slice of the segment.
/// Exactly the answer phxDdaHitsSolid gives (the CPU mirror packedPoolSegmentBlocked is tested
/// against the micro march on random segments), at a fraction of the cell visits: a 3.5 u segment
/// costs ~10 cube queries instead of ~80 micro ones, and a 16 u ray ~48 instead of 288 -- which is
/// what made the probe field's per-fragment leak guard affordable (G-141: 69.6 ms -> see §7).
/// The micro slice starts 1e-4 u inside its cube so float rounding at a cube boundary cannot
/// start it in a neighbour the segment never enters; see the note on end-cell semantics below.
bool phxSegmentBlockedAtStartBase(vec3 fromWorld, vec3 toWorld, ivec4 occBox,
                                  ivec3 firstChunk, uint firstBase) {
    vec3 d = toWorld - fromWorld;
    float len = length(d);
    if (len < 1e-6) return false;
    vec3 dir = d / len;
    float density = float(phxOccMicroPerAxis(occBox));

    ivec3 cell = ivec3(floor(fromWorld));
    ivec3 last = ivec3(floor(toWorld));

    // A chunk is convex: when both endpoints occupy the same chunk, every cube visited by the
    // segment is in that chunk. Resolve its directory entry once, then decode only the two cube
    // bitsets in the loop. Cross-chunk segments retain the general address path below.
    ivec3 lastChunk = ivec3(phxFloorDiv(last.x, 32),
                             phxFloorDiv(last.y, 32),
                             phxFloorDiv(last.z, 32));
    bool oneChunk = all(equal(firstChunk, lastChunk));

    ivec3 stp;
    vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9) {
            stp[i] = 1;
            tMax[i] = (float(cell[i] + 1) - fromWorld[i]) / dir[i];
            tDelta[i] = 1.0 / dir[i];
        } else if (dir[i] < -1e-9) {
            stp[i] = -1;
            tMax[i] = (fromWorld[i] - float(cell[i])) / -dir[i];
            tDelta[i] = 1.0 / -dir[i];
        } else {
            stp[i] = 0;
            tMax[i] = 3.4e38;
            tDelta[i] = 3.4e38;
        }
    }

    // SEMANTICS, mirrored exactly. phxDdaHitsSolid tests its START cell, then every cell it steps
    // into EXCEPT the one containing the END point (its callers stop one cell short of a light on
    // purpose). So, per cube on the path (n = 0 is the cube the segment starts in):
    //   solid, not the last cube            -> hit (every micro cell of it on the path is tested);
    //   solid, last cube, n == 0            -> hit (the start cell is tested);
    //   solid, last cube, n > 0             -> hit unless the ONLY micro cell of it on the path is the
    //                                          end cell (first cell inside == end cell);
    //   mixed                               -> run the micro march over this cube's slice. The slice
    //                                          starts AT the segment start for n == 0 (so the start
    //                                          cell is the same cell) and 1e-4 u inside the cube for
    //                                          n > 0; it ends 1e-4 u past the cube's exit so the slice's
    //                                          own last cell is tested, and at `len` in the last cube
    //                                          so only the global end cell is skipped. In the last
    //                                          cube with n > 0 a slice whose first cell IS the end cell
    //                                          is skipped outright (the march would test it as a start).
    float tEnter = 0.0;
    int maxCubes = int(3.0 * len) + 4;
    ivec3 endMicro = ivec3(floor(toWorld * density));
    for (int n = 0; n < maxCubes; ++n) {
        int st = oneChunk ? phxCubeOccupancyAtBase(cell, firstChunk, firstBase)
                          : phxCubeOccupancy(cell, occBox);
        float tExit = min(min(tMax.x, tMax.y), min(tMax.z, len));
        float a = (n == 0) ? 0.0 : tEnter + 1e-4;
        vec3 aPos = fromWorld + dir * a;
        bool firstIsEnd = (n > 0) && (cell == last) && all(equal(ivec3(floor(aPos * density)), endMicro));
        if (st == 2) {
            if (cell != last || n == 0) return true;
            return !firstIsEnd;
        }
        if (st == 1 && !firstIsEnd) {
            float b = min(tExit + 1e-4, len);
            if (b > a && phxDdaHitsSolid(aPos, fromWorld + dir * b, 64, occBox)) return true;
        }
        if (cell == last || tExit >= len) return false;
        tEnter = tExit;
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += stp.x; tMax.x += tDelta.x; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; }
        } else {
            if (tMax.y < tMax.z) { cell.y += stp.y; tMax.y += tDelta.y; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; }
        }
    }
    return false;
}

bool phxSegmentBlocked(vec3 fromWorld, vec3 toWorld, ivec4 occBox) {
    ivec3 firstChunk;
    uint firstBase = phxChunkBaseForCube(ivec3(floor(fromWorld)), occBox, firstChunk);
    return phxSegmentBlockedAtStartBase(fromWorld, toWorld, occBox, firstChunk, firstBase);
}

/// As phxDdaHitsSolid, but reports the hit. M5 needs it: a bounce has to know what it hit and
/// which way that surface faces, and re-deriving either from a boolean is impossible.
///
/// `hitWorld`  = centre of the micro cell that was hit, in world units.
/// `hitNormal` = the face normal, taken from the axis the DDA last stepped along. That is exact
///               for voxel geometry, which is the one place a stepped normal is not an
///               approximation -- every surface really is axis-aligned.
/// `axis` IN = the axis of the step that entered the START cell (it seeds the normal when the start
/// cell itself is solid; 1 for a fresh ray). OUT on a miss = the axis of the step that entered the
/// segment's END cell, the one cell this march never tests -- the seed a continuation needs.
bool phxDdaTraceFrom(vec3 fromWorld, vec3 toWorld, int maxCells, ivec4 occBox, inout int axis,
                     out vec3 hitWorld, out vec3 hitNormal) {
    hitWorld = toWorld;
    hitNormal = vec3(0.0, 1.0, 0.0);

    float density = float(phxOccMicroPerAxis(occBox));
    vec3 a = fromWorld * density, b = toWorld * density;
    vec3 d = b - a;
    float len = length(d);
    if (len < 1e-6) return false;
    vec3 dir = d / len;

    ivec3 cell = ivec3(floor(a));
    ivec3 last = ivec3(floor(b));

    ivec3 stp;
    vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9) {
            stp[i] = 1;  tMax[i] = (float(cell[i] + 1) - a[i]) / dir[i];  tDelta[i] = 1.0 / dir[i];
        } else if (dir[i] < -1e-9) {
            stp[i] = -1; tMax[i] = (a[i] - float(cell[i])) / -dir[i];     tDelta[i] = 1.0 / -dir[i];
        } else {
            stp[i] = 0;  tMax[i] = 3.4e38;                                tDelta[i] = 3.4e38;
        }
    }

    // `axis`: which axis produced the most recent step; seeds the face normal
    for (int n = 0; n < maxCells; ++n) {
        if (phxOccupancySolid(cell, occBox)) {
            hitWorld = (vec3(cell) + 0.5) / density;
            vec3 nrm = vec3(0.0);
            nrm[axis] = (stp[axis] > 0) ? -1.0 : 1.0;   // face points back along the step
            hitNormal = nrm;
            return true;
        }
        if (cell == last) return false;
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += stp.x; tMax.x += tDelta.x; axis = 0; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; axis = 2; }
        } else {
            if (tMax.y < tMax.z) { cell.y += stp.y; tMax.y += tDelta.y; axis = 1; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; axis = 2; }
        }
        if (tMax.x > len && tMax.y > len && tMax.z > len) return false;
    }
    return false;
}

bool phxDdaTrace(vec3 fromWorld, vec3 toWorld, int maxCells, ivec4 occBox,
                 out vec3 hitWorld, out vec3 hitNormal) {
    int axis = 1;
    return phxDdaTraceFrom(fromWorld, toWorld, maxCells, occBox, axis, hitWorld, hitNormal);
}

/// GI-2 (docs/PerfProgram2026-09.md section 15): phxDdaTrace's answer -- the same hit micro cell and
/// the same face normal -- from a CUBE-cell walk that descends to the micro march only inside MIXED
/// cubes, the way phxSegmentBlocked answers phxDdaHitsSolid. A 16 u probe ray costs ~48 cube queries
/// instead of up to 288 micro ones. The cube walk and its end-cell cases are phxSegmentBlocked's;
/// what is added is WHICH micro cell was hit:
///   solid cube -> the first micro cell of the segment inside it (the start cell for n == 0),
///                 entered along the cube step's axis (axis 1 for n == 0, as the micro march);
///   mixed cube -> the micro march over this cube's slice, seeded with that same entry axis.
/// `seedAxis` = the axis of the step that entered the START micro cell (1 for a fresh ray).
/// NOT exact on its own for a ray that starts ON a cube corner (every probe ray does): its 1e-4 slice
/// offset resolves the zero-length corner steps differently from the micro march. The probe pass
/// therefore calls phxDdaTraceProbe, which covers the start with the micro march.
/// CPU mirror: packedPoolTraceTwoLevel (traceTwoLevelFrom), pinned by OccupancyTraversalTest.
/// Change one, change both.
bool phxDdaTraceTwoLevelFrom(vec3 fromWorld, vec3 toWorld, ivec4 occBox, int seedAxis,
                             out vec3 hitWorld, out vec3 hitNormal) {
    hitWorld = toWorld;
    hitNormal = vec3(0.0, 1.0, 0.0);
    vec3 d = toWorld - fromWorld;
    float len = length(d);
    if (len < 1e-6) return false;
    vec3 dir = d / len;
    int densityI = phxOccMicroPerAxis(occBox);
    float density = float(densityI);

    ivec3 cell = ivec3(floor(fromWorld));
    ivec3 last = ivec3(floor(toWorld));
    ivec3 stp;
    vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dir[i] > 1e-9) {
            stp[i] = 1;  tMax[i] = (float(cell[i] + 1) - fromWorld[i]) / dir[i];  tDelta[i] = 1.0 / dir[i];
        } else if (dir[i] < -1e-9) {
            stp[i] = -1; tMax[i] = (fromWorld[i] - float(cell[i])) / -dir[i];     tDelta[i] = 1.0 / -dir[i];
        } else {
            stp[i] = 0;  tMax[i] = 3.4e38;                                        tDelta[i] = 3.4e38;
        }
    }

    float tEnter = 0.0;
    int cubeAxis = seedAxis;
    int maxCubes = int(3.0 * len) + 4;
    ivec3 endMicro = ivec3(floor(toWorld * density));
    for (int n = 0; n < maxCubes; ++n) {
        int st = phxCubeOccupancy(cell, occBox);
        float tExit = min(min(tMax.x, tMax.y), min(tMax.z, len));
        float a = (n == 0) ? 0.0 : tEnter + 1e-4;
        vec3 aPos = fromWorld + dir * a;
        ivec3 aMicro = ivec3(floor(aPos * density));
        bool firstIsEnd = (n > 0) && (cell == last) && all(equal(aMicro, endMicro));
        if (st == 2) {
            if (cell != last || n == 0 || !firstIsEnd) {
                // The entry cell, located AT the face crossing rather than 1e-4 u past it (the
                // offset can cross a micro boundary on another axis and report the neighbour): on
                // the entry axis it is the cube's boundary micro cell, on the others the crossing.
                ivec3 e = aMicro;
                if (n > 0) {
                    e = ivec3(floor((fromWorld + dir * tEnter) * density));
                    e[cubeAxis] = (stp[cubeAxis] > 0) ? cell[cubeAxis] * densityI
                                                      : cell[cubeAxis] * densityI + densityI - 1;
                }
                hitWorld = (vec3(e) + 0.5) / density;
                vec3 nrm = vec3(0.0);
                nrm[cubeAxis] = (stp[cubeAxis] > 0) ? -1.0 : 1.0;   // as phxDdaTraceFrom
                hitNormal = nrm;
                return true;
            }
            return false;
        }
        if (st == 1 && !firstIsEnd) {
            float b = min(tExit + 1e-4, len);
            vec3 hw, hn;
            int sliceAxis = cubeAxis;
            if (b > a && phxDdaTraceFrom(aPos, fromWorld + dir * b, 64, occBox, sliceAxis, hw, hn)) {
                hitWorld = hw;
                hitNormal = hn;
                return true;
            }
        }
        if (cell == last || tExit >= len) return false;
        tEnter = tExit;
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { cell.x += stp.x; tMax.x += tDelta.x; cubeAxis = 0; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; cubeAxis = 2; }
        } else {
            if (tMax.y < tMax.z) { cell.y += stp.y; tMax.y += tDelta.y; cubeAxis = 1; }
            else                 { cell.z += stp.z; tMax.z += tDelta.z; cubeAxis = 2; }
        }
    }
    return false;
}

/// GI-2: the probe pass's primary trace. The micro march over the first PHX_PROBE_EXACT_REACH units --
/// exact through the corner neighbourhood a lattice-started ray begins in -- then the cube walk from
/// the micro march's untested end cell, seeded with the axis that entered it. Reports the micro
/// march's hit (OccupancyTraversalTest, probe-shaped and random rays). CPU mirror:
/// packedPoolTraceProbe; PHX_PROBE_EXACT_REACH mirrors kProbeExactReach. Change one, change both.
const float PHX_PROBE_EXACT_REACH = 1.0;
bool phxDdaTraceProbe(vec3 fromWorld, vec3 toWorld, ivec4 occBox, out vec3 hitWorld, out vec3 hitNormal) {
    vec3 d = toWorld - fromWorld;
    float len = length(d);
    int axis = 1;
    if (len <= PHX_PROBE_EXACT_REACH)
        return phxDdaTraceFrom(fromWorld, toWorld, 64, occBox, axis, hitWorld, hitNormal);
    vec3 mid = fromWorld + d * (PHX_PROBE_EXACT_REACH / len);
    if (phxDdaTraceFrom(fromWorld, mid, 64, occBox, axis, hitWorld, hitNormal)) return true;
    return phxDdaTraceTwoLevelFrom(mid, toWorld, occBox, axis, hitWorld, hitNormal);
}

/// How far the contiguous SOLID run containing a light extends, measured outward from the light
/// along `dirOut`, in world units. 0.0 when the light sits in air -- which is the common case and
/// costs a single cell lookup.
///
/// This is how the emitter's own body gets excluded from its own shadow test. That body is whatever
/// solid the light is embedded in, so it is found by walking, not assumed to be some fixed size: a
/// glow block reports its own half-extent, a flame in a firebox reports 0, and the masonry around
/// that firebox is therefore NOT excluded and still blocks.
///
/// Bounded to `maxCells` because an emitter is small; a light genuinely buried deep in rock stops
/// at the bound and lights nothing, which is the right answer for a buried light.
float phxEmitterRunLength(vec3 lightWorld, vec3 dirOut, int maxCells, ivec4 occBox) {
    float density = float(phxOccMicroPerAxis(occBox));
    vec3 a = lightWorld * density;                 // micro space
    ivec3 cell = ivec3(floor(a));

    ivec3 stp;
    vec3 tMax, tDelta;
    for (int i = 0; i < 3; ++i) {
        if (dirOut[i] > 1e-9) {
            stp[i] = 1;  tMax[i] = (float(cell[i] + 1) - a[i]) / dirOut[i];  tDelta[i] = 1.0 / dirOut[i];
        } else if (dirOut[i] < -1e-9) {
            stp[i] = -1; tMax[i] = (a[i] - float(cell[i])) / -dirOut[i];     tDelta[i] = 1.0 / -dirOut[i];
        } else {
            stp[i] = 0;  tMax[i] = 3.4e38;                                   tDelta[i] = 3.4e38;
        }
    }

    float t = 0.0;   // micro units travelled so far
    for (int n = 0; n < maxCells; ++n) {
        if (!phxOccupancySolid(cell, occBox)) return t / density;   // reached air: the run ends here
        if (tMax.x < tMax.y) {
            if (tMax.x < tMax.z) { t = tMax.x; cell.x += stp.x; tMax.x += tDelta.x; }
            else                 { t = tMax.z; cell.z += stp.z; tMax.z += tDelta.z; }
        } else {
            if (tMax.y < tMax.z) { t = tMax.y; cell.y += stp.y; tMax.y += tDelta.y; }
            else                 { t = tMax.z; cell.z += stp.z; tMax.z += tDelta.z; }
        }
    }
    return t / density;
}

/// Visibility between a surface point and a light, both in ABSOLUTE world units.
/// 1.0 = nothing solid between them, 0.0 = something is.
///
/// ⚠️ `geomNormal` must be the GEOMETRIC face normal, NOT a normal-mapped one: offsetting the ray
/// origin along a tilted normal can slide it along the surface, or back into it, instead of
/// clearing it.
///
/// Two guards: start 2 micro cells along the normal (or the surface shadows itself and every lit
/// face goes black), and stop short of the light by the MEASURED extent of the emitter's own body
/// rather than by a fixed distance (see phxEmitterRunLength).
float phxLightVisibility(vec3 surfaceWorld, vec3 geomNormal, vec3 lightWorld,
                         float emitterExtent, ivec4 occBox) {
    if ((occBox.w & 2) == 0) return 1.0;   // light tracing off / no occupancy
    if (emitterExtent < 0.0) return 1.0;   // the light opted out of shadows (PointLight::castsShadows)
    float density = float(phxOccMicroPerAxis(occBox));

    // Centre of the adjacent air cell: robust to interpolated surface error without skipping a
    // one-cell-thick corner occluder (the old two-cell jump did).
    vec3 start = surfaceWorld + geomNormal * (0.5 / density);
    vec3 delta = lightWorld - start;
    float dist = length(delta);
    if (dist < 1e-4) return 1.0;
    vec3 dir = delta / dist;

    // STOP SHORT BY THE EMITTER'S OWN SIZE -- measured, not a constant.
    //
    // The problem: U3.2 made emissive voxels real lights, and an emissive voxel is SOLID with its
    // light at the cell CENTRE, so a march running all the way to the light always hits the emitter
    // itself and a glow block lit nothing at all (measured: blades around it were silhouettes).
    //
    // The first fix stopped the march a flat HALF VOXEL short. That worked for a free-standing glow
    // block and opened a hole for everything else: a light within 0.5 u of a wall never had the wall
    // tested and shone straight through it. Not hypothetical -- a generated hearth's flame sits in a
    // firebox cut into a masonry wall, and its firelight was landing on the lawn OUTSIDE the house.
    // The sealed-box gates missed it because those rigs put the light in open interior air, never in
    // a cavity with masonry inside half a voxel of the flame.
    //
    // So measure the emitter instead of guessing it: walk outward from the light while cells are
    // solid, and stop the shadow ray where that run ends. A glow block excludes exactly itself; a
    // flame in air excludes nothing and the masonry around it blocks normally.
    //
    // The measuring walk runs light-to-surface, but the SHADOW ray still runs surface-to-light. That
    // direction matters: reversing it spends the cell budget crossing the empty distance first, so a
    // distant light stopped finding a wall standing right next to the receiver (caught by
    // ADistantLightStillGetsOccludedRatherThanRunningOutOfSteps). The measuring walk is bounded to a
    // few cells, so it cannot run out.
    //
    // Remaining ambiguity, deliberately accepted: an emissive voxel placed flush against a wall
    // shares one solid run with that wall and still lights through it. That is the one case where
    // "the emitter's own body" is genuinely not separable from the occluder by geometry alone.
    // G-157: BOUND THE WALK BY THE EMITTER'S OWN SIZE.
    //
    // Walking an unbounded solid run is what let a wall-mounted sconce light through its
    // wall: the emitter and the wall it touches are ONE run, so excluding "the emitter"
    // excluded the wall too, at every thickness measured (1, 2, 3, 6 and 9 micro cells).
    // The light now carries the half-extent of its own emitting body, so the walk can
    // cover the emitter and stop. It still ENDS EARLY at air, so a free-standing emitter
    // excludes exactly itself; the bound only decides how far it may keep going through
    // solid, and the answer is "no further than the emitter actually is".
    int runCells = clamp(int(ceil(max(emitterExtent, 0.0) * density)), 1, 32);
    float runEnd = phxEmitterRunLength(lightWorld, -dir, runCells, occBox);
    vec3 target = start + dir * max(dist - runEnd - (0.1 / density), 0.0);
    // L3a (docs/PerfProgram2026-09.md section 16.11): the TWO-LEVEL walk (cube cells, micro only
    // inside mixed cubes), which answers exactly what the micro march answers
    // (OccupancyTraversalTest; LightVisibilityTwoLevelEqualsTheMicroMarch pins THIS use of it). The
    // flat micro march (phxDdaHitsSolid, up to 512 cells) cost up to 32 lights x ~300 cells per
    // fragment, and in a lit city with dense foliage, while occupancy was still filling at load
    // (unloaded chunks read as open air, so every march ran to full length), one frame outran the
    // driver's timeout: VK_ERROR_DEVICE_LOST ~10-15 s after launch (2/2 with tracing on, 0/2 off).
    // G-157 keeps the END CELL tested. phxSegmentBlocked mirrors phxDdaHitsSolid and skips the cell
    // containing the target on purpose (its other callers stop one cell short of a light), but THIS
    // march stops short by the emitter's measured extent, so the target cell is the first thing
    // BEYOND the emitter: the wall a flush sconce is mounted on. Skipping it let that sconce light
    // through a one-micro wall. Same answer as phxDdaHitsSolidEx(..., true): blocked on the way, or
    // solid at the end. CPU mirror: packedPoolLightVisibleTwoLevel.
    if (phxSegmentBlocked(start, target, occBox)) return 0.0;
    return phxOccupancySolid(ivec3(floor(target * density)), occBox) ? 0.0 : 1.0;
}

/// Two deterministic visibility samples across the selected physical area emitter (or sparse
/// lobe). A single nearest-point ray makes a one-cell occluder switch an entire extended fixture
/// from fully visible to fully hidden. The nearest and mirrored-far samples instead form a
/// bounded penumbra while retaining phxLightVisibility's exact wall and endpoint safety for every
/// ray. Point emitters have no usable area and keep the original one-trace path.
float phxAreaLightVisibility(vec3 surfaceWorld, vec3 geomNormal, vec3 primaryLightWorld,
                             vec3 areaCenterWorld, vec3 areaHalfExtent, float emitterExtent,
                             ivec4 occBox) {
    if (emitterExtent < 0.0) return 1.0;   // no-shadow light: no primary or secondary march
    float primary = phxLightVisibility(surfaceWorld, geomNormal, primaryLightWorld,
                                       emitterExtent, occBox);
    vec3 usableHalf = max(areaHalfExtent - vec3(0.5 / 8.0), vec3(0.0));
    if (max(usableHalf.x, max(usableHalf.y, usableHalf.z)) <= 1.0e-5) return primary;

    vec3 mirrored = areaCenterWorld - (primaryLightWorld - areaCenterWorld);
    mirrored = clamp(mirrored, areaCenterWorld - usableHalf, areaCenterWorld + usableHalf);
    float farSide = phxLightVisibility(surfaceWorld, geomNormal, mirrored,
                                       emitterExtent, occBox);
    return (primary + farSide) * 0.5;
}

// phxSkyVisibility / PHX_SKY_DIRS (the M3 per-fragment 5-ray sky trace) were DELETED 2026-09-19
// (Ravenmere G-141). Ambient is the probe field (gi_field.glsl); the probe pass bounces off the
// field itself. The CPU mirror (VoxelLightOccupancy::skyVisibility) survives for the per-cell bake
// that CPU debris still reads -- LightingPipeline.md §8.

#endif // PHYXEL_OCCUPANCY_GLSL
