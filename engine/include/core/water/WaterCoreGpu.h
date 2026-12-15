// WaterCoreGpu — the WaterCore fill solver as Vulkan compute (docs/WaterCore.md §15.11, Phase C).
//
// The CPU reference (WaterSolver, WaterCore.h) stays the oracle; this class runs the SAME rules as
// kernels (shaders/wc_*.comp) on a grid uploaded from a WaterGrid and is accepted on parity rows,
// never on looks. Slice 3: device-local buffers behind one host-visible staging buffer, ONE fenced
// submission per step() call (all ticks, all substeps), reductions (rest, residual, residue) folded
// on the device, and the grid downloaded only when the caller asks (download()). Raw Vulkan handles
// so the same class runs under the integration test fixture and under the engine's VulkanDevice.
#pragma once

#include "core/water/WaterCore.h"
#include "core/water/WaterSurfaceMesh.h"   // 29 S1: SurfaceColumn / WaterSurfaceField (the host writes into the device field)
#include "core/water/WaterOutputSlots.h"
#include "vulkan/ComputePipeline.h"
#include <vulkan/vulkan.h>
#include <chrono>
#include <climits>
#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace Phyxel { namespace Core { namespace Water {

/// Push block shared by every kernel (shaders/water_core.glsl WcPush).
struct WcPush {
    int32_t nx = 0, ny = 0, nz = 0, mode = 0;
    float dt = 0.0f, h = 1.0f, thr = 0.5f, gravity = 9.81f;
    float filmHold = 0.01f, param0 = 0.0f, param1 = 0.0f;
    int32_t iparam = 0;
    float thetaMin = 0.01f;   ///< SolverParams::thetaMin (WaterCore.md 24.1)
    // 26.6 P2a: brick storage (shaders/water_core.glsl)
    int32_t bricked = 0, slotsUsed = 0, ox = 0, oy = 0, oz = 0, bnx = 0, bny = 0, bnz = 0;
    int32_t slotTableOff = 0, colTableOff = 0, counterOff = 0, colCount = 0;
    /// 27.22: three small switches packed into one int so the block stays within the guaranteed 128 bytes - bit 0 the hydrostatic
    /// ghost at a clamped surface (26.9, WaterSolver::surfaceGhost); bits 1-2 the partial wake's frozen columns (26.31: 0 off, 1 a
    /// wall, 2 the test's open interface); bit 3 count the over-full carry (26.32, WaterCoreGpu::s_carryMeasure)
    int32_t flags = 1;
    float quietRise = 0.0f;     ///< 26.9: m/s under which a partial cell's surface rises by filling (EulerianTransport::s_quietRiseFraction)
    int32_t bly = 3;            ///< 26.17: log2 of the brick height (bricks are 8 x (1 << bly) x 8)
    float vcBand = 0.02f;       ///< 26.21: SolverParams::volumeCorrectionBand (wc_classify mode 0)
    int32_t tallY = -1;         ///< 27.22: the tall layer's grid y (the cell under the band's floor); -1 = no tall cells
    int32_t tallOff = 0;        ///< 27.22: Bricks[] offset of the per-column tall heights (dense column x + nx z)
    int32_t worldOy = 0;        ///< world-cell y of local row zero (seeded record floors are stored in world metres)
    void setSurfaceGhost(bool on) { flags = (flags & ~1) | (on ? 1 : 0); }
    void setFrozenOn(int v) { flags = (flags & ~6) | ((v & 3) << 1); }
    void setCarryMeasure(bool on) { flags = (flags & ~8) | (on ? 8 : 0); }
    void setOwnTopAtRecord(bool on) { flags = (flags & ~16) | (on ? 16 : 0); }   // 58.11: the mesher's corners keep the field's own top at a recorded neighbour
    int frozenOn() const { return (flags >> 1) & 3; }
};
static_assert(sizeof(WcPush) == 128, "WcPush must match the GLSL push block");

/// A pump or sink on the device (shaders/wc_sources.comp GpuSource, 32 bytes).
struct GpuSource {
    int32_t cell = 0;          ///< grid-local cell index
    float rate = 0.0f;         ///< m^3/s, negative = sink
    float pending = 0.0f;      ///< m^3 owed
    float placedTotal = 0.0f;  ///< m^3 placed (negative = removed)
    float unplaced = 0.0f;
    float kind = 0.0f;         ///< 26.13: 0 = pump / sink, 1 = outfall (takes what arrives: SourceSpec::outfall)
    float placedLo = 0.0f;     ///< 26.15: placedTotal's rounding remainder (two-sum) - the books stay exact past 100 m^3 through
    float pad2 = 0.0f;
    double total() const { return static_cast<double>(placedTotal) + static_cast<double>(placedLo); }
    void setTotal(double t) { placedTotal = static_cast<float>(t); placedLo = static_cast<float>(t - static_cast<double>(placedTotal)); }
};
static_assert(sizeof(GpuSource) == 32, "GpuSource must match the GLSL struct");

/// 54.2 (W5.2): a PRESCRIBED-SURFACE grid column on the device (shaders/wc_boundary.comp GpuBoundary, 32 bytes) - the CPU's
/// BoundarySpec with the uniform profile (k = 0). `rows` = the target surface in cell rows above the grid's floor; the exchange
/// is kept in FILL units (x h^3 = m^3) with its two-sum remainder. 48 bytes (54.2: + qn, the inflow).
struct GpuBoundary {
    int32_t col = 0;           ///< grid-local column x + nx z
    float rows = 0.0f;         ///< target surface, cell rows above the grid floor
    float ux = 0.0f, uz = 0.0f, wy = 0.0f;   ///< the column's velocity (m/s), written where freeVel is 0
    float exHi = 0.0f, exLo = 0.0f;           ///< fills written in (+) or taken out (-) over its life, and the rounding remainder
    float freeVel = 0.0f;      ///< 1 = the level only (W5.2 A1: an outflow edge), the velocity left to the solver - and FIXED (open)
    float qn = 0.0f;           ///< m/s INTO the box through the column's outer face (an inflow edge: the projection's divergence term)
    // 55.4 (W6.2a, amendment A1 - the push block is full): a SWELL column (swellAmp > 0) - the sea's still level plus the swell at
    // the column, each tick: rows = stillRows + eta / h, (ux, uz) the depth-averaged velocity (SeaSwell's seaSwellColumn, the GLSL
    // port in sea_swell.glsl), qn the inflow through the box's outer face; the tick's time is the push's param0 (setSwellTime)
    float swellAmp = 0.0f, swellLambda = 14.0f, swellWind = 0.0f;   ///< the swell's parameters (SeaSwellParams); amplitude 0 = not a swell column
    float worldX = 0.0f, worldZ = 0.0f;   ///< the column's centre, world m (the swell is a function of world position)
    float stillRows = 0.0f;    ///< the sea's still level, cell rows above the grid floor
    float depth = 0.0f;        ///< the record's still depth there (m): the swell's depth limit and transport
    double exchanged() const { return static_cast<double>(exHi) + static_cast<double>(exLo); }
    void setExchanged(double e) { exHi = static_cast<float>(e); exLo = static_cast<float>(e - static_cast<double>(exHi)); }
};
static_assert(sizeof(GpuBoundary) == 64, "GpuBoundary must match the GLSL struct (wc_boundary.comp)");

struct GpuStepStats {
    uint64_t callId = 0;              ///< submitted call these measurements belong to (per volume; 0 = none collected)
    int    ticks = 0;
    int    substepsLast = 0;         ///< the substep count used for every tick of the call (CFL from the last known max speed, see step())
    int    sweeps = 0;
    int    momentumRecords = 0;     ///< 26.26: debris momentum records applied on the device this call
    float  rbgsResidualMax = 0.0f;   ///< max |A p - b| over liquid cells after the last substep's sweeps
    double kineticEnergy = 0.0;
    double maxDeltaF = 0.0;          ///< over the LAST tick of the call
    double totalMass = 0.0;          ///< m^3 (from the fill reduction)
    double maxSpeed = 0.0;
    double residueDropped = 0.0;     ///< m^3 this call (sweep; downward merge only on the GPU, see wc_column_ops)
    int    quietTicks = 0;
    bool   asleep = false;
    double gpuMs = 0.0;              ///< wall time of the fenced submission (GPU time + submit/fence overhead)
    double hostResidencyMs = 0.0;    ///< 26.6: of gpuMs, the host's residency work before recording (sparse volumes)
    double hostAfterMs = 0.0;        ///< 26.6: after the fence (the halo check)
    double submitWaitMs = 0.0;       ///< 26.6: of gpuMs, the submission and the fence wait (the GPU's own time + overhead)
    double deviceMs = 0.0;           ///< 26.15: the GPU's own time for the call's main submission (timestamps; 0 = unsupported)
    uint64_t deviceStartTick = 0, deviceEndTick = 0; ///< raw device clock, for cross-queue overlap attribution
    // Low-perturbation attribution: host clocks plus the whole-call timestamp pair that is already
    // recorded on every call. Per-stage timestamps also add no synchronization.
    double hostRecordMs = 0.0;        ///< CPU from beginning command construction through vkQueueSubmit
    double fenceWaitMs = 0.0;         ///< CPU blocked while collecting this asynchronous call
    double hostCollectMs = 0.0;       ///< all CPU time inside finishCall, including fenceWaitMs
    double submitToCollectMs = 0.0;   ///< wall age when collected; may include queue delay, so not GPU device time
    double inFlightBeforeWaitMs = 0.0;///< wall time from submit until the host entered its fence wait
    double queueBeforeDeviceMs = 0.0; ///< submit-to-signal minus timestamped device work: GPU work/queueing ahead of this call
    double queueBeforeDeviceCalibratedMs = 0.0; ///< calibrated device clock: submit start to the command's TOP_OF_PIPE timestamp
    double calibrationMaxDeviationMs = 0.0; ///< Vulkan's uncertainty bound for the calibrated timestamp (0 = unavailable)
    bool queueCalibrationAvailable = false;
    // 26.6 P2a: brick storage
    int    bricks = 0;               ///< bricks stored after this call (a dense volume: all of its brick box)
    int    brickHeight = 8;          ///< 26.17: cells per brick along y (a brick is 8 x brickHeight x 8)
    int    groundBricks = 0;         ///< 26.18: bricks of the halo that are all ground, read from the GROUND sentinel (not stepped)
    int    capacity = 0;             ///< slots (bricks) the volume can hold
    int    allocated = 0, freed = 0; ///< bricks allocated / freed by this call's residency update
    int    haloRings = 0;            ///< neighbour rings the residency took (1 unless the water is fast)
    int    compacted = 0;            ///< bricks moved to lower slots this call (fragmentation repair)
    long   fluxIntoAbsent = 0;       ///< faces where water would have moved into a brick that is not stored (must be 0)
    double carryBodyM3 = 0.0;        ///< 26.32: the over-full carry this call - excess made in a body's cells (its fill over 1 - s) WITHOUT a displacement rate, m^3
    double carryRateM3 = 0.0;        ///< 26.32: the same in a body's cells WITH a rate (q > 0: the projection was to shed it), m^3
    double carryFlowM3 = 0.0;        ///< 26.32: the same in cells without a body (the transport over-filled them), m^3
    double carryParkedM3 = 0.0;      ///< 26.32: carry that reached a ceiling or the box top and parked over full there, m^3
    long   heldByCapacity = 0;       ///< bricks the residency wanted but the capacity refused (their faces stay closed)
    long   haloShort = 0;            ///< after the call: bricks within 4 cells of water that are NOT stored, from one distance per brick face - an UPPER bound (two films in different cells can read as one in a corner; WaterBrickTest checks by cell, 26.28)
    double unstoredWater = 0.0;      ///< m^3 the last upload could not store (capacity smaller than the water itself; must be 0)
    bool   sentinelDirty = false;    ///< something wrote into the absent brick (must be false)
    int    awakeColumns = 0;         ///< 26.31: brick columns stepped by this call (the partial wake; all stored columns without it)
    int    frozenColumns = 0;        ///< 26.31: brick columns frozen this call (not stepped; a wall to the awake ones)
    int    movingColumns = 0;        ///< 26.31: of the awake, those failing the sleep test themselves (the rest is the margin)
    int    settlingColumns = 0;      ///< 50.6f: of the awake, those quiet by energy and damped (only their level still moves)
    int    stepSlots = 0;            ///< 26.31 step 2: slots the step dispatched (the awake bricks + the two sentinels; 0 = all)
    int    dispatches = 0;           ///< 28: compute dispatches this call recorded (all substeps), and the barriers between them
    int    barriers = 0;
    int    partitionMoves = 0;       ///< 26.31 step 2: bricks moved to keep the awake ones first
    int    reduceSlots = 0;          ///< 27.23 W1e: slots the rest reductions ran over (the awake ones when the unit map is cached)
    bool   reduceCached = false;     ///< 27.23 W1e: the frozen columns' units came from the kept unit map
};

/// 26.6 P2a: how a volume stores its cells. Dense = every brick of its box kept (the engine default); sparse = only the
/// bricks holding water or within reach of it (residency follows the water each call).
struct BrickOptions {
    bool   sparse = false;
    size_t capacity = 0;             ///< slots for bricks (0 = every brick of the box: never full)
    bool   freezeForTest = false;    ///< TEST ONLY (the equality test's red control): residency never follows the water
    int    height = 0;               ///< 26.17: brick height in cells (2, 4 or 8; 0 = WaterCoreGpu::s_brickHeight); x and z are 8
    int    ground = -1;              ///< 26.18: halo bricks that are all ground read the GROUND sentinel (1 on, 0 off, -1 = s_groundBricks); sparse only
    bool   groundAsAirForTest = false;   ///< TEST ONLY (the red control): the ground sentinel's occupancy left as air
    /// L3 (41): a growable volume's first slot count (0 = kInitialSlots). It stays growable - unlike `capacity`, which fixes the size.
    /// The wake of a pond that kept its memory starts at the slots it slept with, so the kept buffers fit and nothing grows.
    size_t initialSlots = 0;
    /// L3 (41): a kept set (WaterCoreGpu::keepVolume's handle) whose buffers this volume takes instead of allocating; 0 = none.
    /// Whatever it does not take is queued for release.
    int    adoptKept = 0;
};

/// 27.28 THE WATER'S CPU, BY PHASE. Every lap adds the time since the last lap (or the caller's start) to its key; WaterCoreManager::
/// update() counts the frames. Read and reset with water_av_host_phases. Always on: ~30 map adds a frame.
struct WaterHostProfile {
    using Clock = std::chrono::steady_clock;
    static inline std::map<std::string, double> ms;
    static inline std::map<std::string, long> calls;
    static inline std::map<std::string, double> maxMs;   ///< 39.3 item 6: the longest single call of each phase since reset
    static inline long frames = 0;
    static void lap(const char* key, Clock::time_point& t) {
        const auto now = Clock::now();
        const double d = std::chrono::duration<double, std::milli>(now - t).count();
        ms[key] += d; ++calls[key];
        double& mx = maxMs[key]; if (d > mx) mx = d;
        t = now;
    }
    static void add(const char* key, double d) { ms[key] += d; ++calls[key]; double& mx = maxMs[key]; if (d > mx) mx = d; }   // a measured span
    static void reset() { ms.clear(); calls.clear(); maxMs.clear(); frames = 0; }
};

/// 31 (M4): one pressure window a volume's call writes (wc_body_pressure.comp's Req, std430): a dense box of cells round a wet body.
struct PressureWindowReq {
    glm::ivec3 originVol{0}; int32_t dataOffset = 0;    ///< origin in the VOLUME's cells; the window's first float in the data buffer
    glm::ivec3 dims{0};      int32_t index = 0;         ///< cells a side (<= PRESSURE_WINDOW_MAX_DIM); the window's index (< MAX_PRESSURE_WINDOWS)
    glm::ivec3 originWorld{0}; uint32_t slot = 0;       ///< origin in WORLD cells (floor(x / h)); the body's debris solver slot
    float h = 0.0f; uint32_t tag = 0; float pad0 = 0.0f, pad1 = 0.0f;   ///< the volume's cell size; the frame tag; pad0 = the body's
                                                                        ///< footprint radius, pad1 = its top (31.7: the level map's ring and run)
};
static_assert(sizeof(PressureWindowReq) == 64, "wc_body_pressure.comp Req");

class WaterCoreGpu {
public:
    /// Packed host readback for the overwhelmingly common single-run surface column:
    /// top, bottom, u, w, body-at-surface and dense-column index. The recorded rest top
    /// already has an authoritative host mirror and is restored by readSurface().
    static constexpr VkDeviceSize kOneRunSurfaceRecordBytes = 6 * sizeof(float);
    struct Buffer {
        VkBuffer       buf = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        VkDeviceSize   bytes = 0;
        void*          mapped = nullptr;   // staging only
        VkDeviceSize   made = 0;           ///< L3 (41): the VkBuffer's own size (>= bytes when a kept buffer was adopted)
        VkDeviceSize   held = 0;           ///< L3 (41): the device memory it holds (the driver's size for `made`)
        VkDeviceSize   zeroed = 0;         ///< 58 item 1: a KEPT buffer's bytes [0, zeroed) cleared, or scheduled on the pending clear fence
    };
    struct Volume {
        GridSpec spec;
        /// STORAGE counts (what the buffers hold and the kernels address): dense volumes - the grid's own sizes; bricked
        /// volumes - capacity x bc for cells and every lattice, column capacity x 64 for columns (26.6).
        size_t cells = 0, nu = 0, nv = 0, nw = 0, latticeMax = 0, columns = 0, groups = 0;
        size_t dCells = 0, dNu = 0, dNv = 0, dNw = 0, dColumns = 0;   ///< the grid's own (dense) counts - the host API's layout
        // 26.6 P2a bricks
        bool bricked = false, sparse = false;
        glm::ivec3 o{0}, bn{0};          ///< origin offset in its first brick (cells); the brick box (bricks)
        int by = 8, bly = 3;             ///< 26.17: brick height (cells) and its log2; bricks are 8 x by x 8
        size_t bc = 512, nuy = 0;        ///< 26.17: cells per brick; the unit map's y count (units are 8 x 2 x 8, the reductions')
        // 26.18: slot 1 is the GROUND sentinel (every cell Solid, nothing else, never written); a map entry of 1 = "this brick is
        // all ground". Which bricks are is read from the CURRENT occupancy at every upload (the world is destructible).
        bool groundOn = false, groundAsAir = false;
        std::vector<char> allSolid;      ///< per map entry: every cell Solid at the last upload (out-of-box cells count as Solid)
        int groundCount = 0;             ///< map entries that are ground
        glm::ivec3 bs() const { return glm::ivec3(8, by, 8); }
        size_t mapCount = 0, capacity = 0, colCap = 0;   ///< capacity counts slot 0 (the absent brick)
        int slotsUsed = 1, colCount = 0;
        std::vector<int> map, slotBrick, colEntries;   ///< host mirrors: map entry -> slot (0 absent); slot -> packed brick (-1 free)
        size_t slotTableOff = 0, colTableOff = 0, counterOff = 0, infoOff = 0, brickInts = 0;
        Buffer bricks;                   ///< [map | slot table | column table | counters 2 | water record per slot]
        VkDeviceSize offBricks = 0;      ///< staging region of the bricks buffer
        bool recordValid = false;        ///< staging holds the water record of the last call (sparse residency reads it)
        bool freezeForTest = false;
        std::vector<int32_t> hostInfo;   ///< the last call's water records (2 per slot), copied once from staging after the fence
        bool tablesDirty = true;         ///< the map / slot / column tables changed since they were last uploaded
        int storedCount = 0;             ///< bricks stored (kept by applyResidency)
        std::vector<uint32_t> hostOcc;   ///< dense occupancy from the last upload (new bricks are filled from it)
        std::vector<float> hostSolid;    ///< boxed (s, q, wake, ledger) from the last setSolids; x-fastest in hostSolidLo..hostSolidHi
        glm::ivec3 hostSolidLo{0}, hostSolidHi{-1};
        bool hostSolidIndex(const glm::ivec3& c, size_t& i) const {
            if (hostSolidHi.x < hostSolidLo.x || hostSolidHi.y < hostSolidLo.y || hostSolidHi.z < hostSolidLo.z ||
                c.x < hostSolidLo.x || c.y < hostSolidLo.y || c.z < hostSolidLo.z ||
                c.x > hostSolidHi.x || c.y > hostSolidHi.y || c.z > hostSolidHi.z) return false;
            const glm::ivec3 d = hostSolidHi - hostSolidLo + glm::ivec3(1), q = c - hostSolidLo;
            i = static_cast<size_t>(q.x) + static_cast<size_t>(d.x) * (q.y + static_cast<size_t>(d.y) * q.z);
            return i * 4 + 3 < hostSolid.size();
        }
        std::vector<int> sourceCells;    ///< dense indices of the pumps (their bricks stay stored)
        Buffer bnd;                      ///< 54.2: HOST-VISIBLE GpuBoundary array (allocated by setBoundaries; empty = none)
        int boundaryCount = 0;           ///< 54.2: prescribed-surface columns run each tick
        bool swellBoundaries = false;    ///< 55.5: some are SWELL columns - their level pinned again at the call's end (wc_boundary modes 5 / 6)
        std::vector<int> boundaryCells;  ///< 54.2: dense index of each column's cell at its target row (its brick stays stored, as a pump's)
        double swellTime = 0.0;          ///< 55.4: the swell's clock at the next call's first tick (s)
        std::vector<GpuBoundary> hostBoundaries;   ///< 54.2: their exchanges as the last collected call left them
        int lastAllocated = 0, lastFreed = 0, lastRings = 0, lastCompacted = 0; long lastHeld = 0;
        std::vector<int> liquidAtStartForTest;
        int lastTravelForTest = 0;   ///< 26.23 diagnostic: the travel the residency allowed this call (cells)   ///< 26.23 diagnostic: packed bricks holding LIQUID at the call's start
        double unstoredM3 = 0.0;          ///< water the last upload could not store (counted, never silent)
        Buffer f, fOrig, fPrev, u, v, w, uOld, vOld, wOld, occ, src, liq, diag, rhs, p, res;
        Buffer seedFloor;              ///< 66 L6: exact physical bottom of the seeded surface run per dense column (0 = none/aligned)
        bool anySeedFloor = false;      ///< 66 L8: at least one seeded column still has its activation-only floor barrier
        int seedFloorColumns = 0;       ///< 66 L8: exact count, for dispatch gating and measurable activation diagnostics
        Buffer pg;                       ///< 50.6d: per cell, this substep's still-water guess (scratch); the sweeps solve p - pg
        Buffer fLo;                      ///< 26.10: per cell, the part of the transport's fill change the float store could not hold
        Buffer valA, valB, knownA, knownB, first, keep, dropped, part, part2, out;
        Buffer levelDelta;                ///< 66: host-written fill change per real (production 1/8 m) water column (applied without waking it)
        bool levelExchangePending = false;
        bool levelCapacityValid = false;  ///< levelDelta holds the previous fenced call's exact device-side upward room
        double levelExchangeElapsed = 0.0;
        long levelExchangeFaces = 0; double levelExchangeFill = 0.0; float levelExchangeMax = 0.0f;   ///< 66: cumulative diagnostics
        VkDeviceSize stagingEnd = 0;     ///< the staging buffer's size (the end of the bricks region)
        Buffer sources;                  ///< GpuSource array (device-local; kMaxSources)
        Buffer momentum;                 ///< 26.26: HOST-VISIBLE, 2 vec4 per record (pos rel. to the origin, radius | momentum, max speed)
        std::vector<float> pendingMomentum;   ///< 26.26: records queued since the last call (8 floats each), applied at its start
        long momentumApplied = 0, momentumDropped = 0;   ///< 26.26: records dispatched / refused past kMaxMomentum, since create
        Buffer surf;                     ///< Phase F: the surface field, 26.11 PACKED - only the columns holding water: [one-run records, 32 B x
                                         ///< columns | multi-run records, 64 B x columns]; a dry column is rebuilt on the host (ground at hostSolidTop)
        Buffer birthsPacked, lists;      ///< 26.11: the columns with droplet births (8 floats, the dense column index in slot 7); [one-run, births, multi-run] counts
        std::vector<float> hostSolidTop; ///< 26.11: per dense column, the top face of its highest solid cell (-1e30 none) - from the upload's occupancy
        std::array<uint32_t, 3> lastCount{}, copied{};   ///< 26.11: per list (one-run, births, multi-run): last call's length (the next copy is
                                                         ///< predicted from it) and how many entries the staging holds
        bool listsSized = false;         ///< 26.11: false until a first call measured the lists (the first copy takes every column)
        long listCompletionSubmits = 0;  ///< Calls that needed a second, synchronous list copy after their main fence.
        Buffer solid;                    ///< 20 (moving solids): vec4 per cell = (s, q m^3/s, wake seconds, ledger 0/1); all zero = no body (every rule as before)
        VkDeviceSize offSolid = 0;       ///< staging region of the solid buffer (cells x 16 B)
        bool  solidRatesPending = false; ///< setSolids uploaded new fields: the next step computes q and the ledger marks first (wc_classify mode 1)
        float solidFrame = 0.0f;         ///< the frame (s) the uploaded bodies cover - q's T
        bool  hasSolids = false;         ///< the buffer holds anything nonzero
        /// 44.2 step 1(a): the bodies' box waiting for the next step to upload it (hostSolid holds its values), the union of every
        /// setSolidsBox since that step; the step uploads it after its settle (no fence wait of its own) and re-applies the wake
        bool  solidUpPending = false;
        glm::ivec3 solidUpLo{0}, solidUpHi{-1};
        bool  solidWakePending = false;
        /// 44.5: the T of every setSolidsBox since the last upload - the device ages the wake by each, in order (wc_classify mode 3),
        /// so only the cells a body changed are copied; a full upload (uploadPrepare) carries the CPU's aged values and clears it
        std::vector<float> pendingWakeAges;
        glm::ivec3 solidWakeLo{0}, solidWakeHi{-1};   ///< the bodies' whole box (s, wake, fresh): the partial wake's columns
        int   solidLowY = 1 << 30;       ///< 27.22e: the lowest grid y a body (or its wake) holds (1 << 30 = none) - the tall floor stays under it
        Buffer stageCap;                 ///< 26.10 test hook: f after each stage of the last tick (host-visible, s_stageCapture)
        Buffer stagePointCap;            ///< targeted live diagnostic: selected x/z columns after each fill stage
        std::vector<glm::ivec2> stagePointCells;
        bool stagePointRecording = false;
        int stagePointSlots = 0, stagePointBase = 0;
        static constexpr int kStagePointChannels = 7;   ///< f, then the -/+ u, v and w faces surrounding each captured cell
        Buffer unitCap;                  ///< 26.31 measurement: the unit map (per 8 x 2 x 8 unit: KE, max |df|, mass) of the last call (s_unitCapture)
        bool unitPending = false;        ///<   the call in flight copies it
        std::vector<glm::vec4> hostUnits; ///<   the collected call's map (bn.x x nuy x bn.z, x fastest), empty = none
        // 27.23 W1e: the unit map kept on the device between calls (bricked volumes) - a frozen column's units are read from it
        // instead of recomputed (wc_reduce mode 6); unitsFullNext = something wrote frozen cells, the next call computes every unit
        Buffer unitMap;
        bool unitMapValid = false, unitsFullNext = true;
        bool lastSpeedLane = false;      ///<   the recorded call's max speed is mode 0's w lane (mode 1 not run)
        int lastReduceSlots = 0; bool lastReduceCached = false;
        // 26.31 THE PARTIAL WAKE (docs/WaterCore.md 26.31): per brick column of the brick box (bn.x x bn.z)
        bool partialWake = false;        ///< on: quiet columns away from moving ones freeze (sparse volumes only)
        bool unitsFresh = false;         ///< hostUnits holds a call not yet counted
        int unitsTicks = 0;              ///<   its ticks
        std::vector<int> colQuiet;       ///< QUIET UNITS (1/600 s, 27.26) each column has passed the freeze test in a row
        std::vector<int> colStepCalls, colLevelCool;   ///< 58.15: calls in a row a frozen column sat beside settled water at another level; its re-arm countdown
        long levelWakes = 0;                            ///< 58.15: columns the level rule has woken (echoed)
        int levelSpreadCalls = 0;                       ///< 58.15: > 0 while a level step spreads - the disturbance disc does not cap the wake
        float unitsDt = 1.0f / 60.0f;    ///< 27.26: the collected call's tick (s)
        double quietRef = 0.0;           ///< 27.26: the volume's quiet time in 1/60 s ticks (quietTicks = its integer part)
        std::vector<char> colFrozen, colWake;   ///< frozen now; a wake asked for since the last call
        // Measurement-only host state from the most recent partial-wake update. These arrays do
        // not affect residency or solver inputs; they let a frame-exact diagnostic distinguish a
        // direct wake from the grown awake margin at a visible disturbance coordinate.
        std::vector<char> colWokeLast, colMovingLast, colAwakeLast, colTransitionLast;
        uint64_t partialWakeSerial = 0;
        bool wakeAllLast = false;
        /// 50.6f SETTLING: a stored, awake column whose energy passes the freeze test's KE bound (only its level still moves) - its
        /// faces are damped at restDamping (FaceOps mode 11). Bricks[tallOff + dColumns + bx + bn.x bz] holds the flags on the device.
        std::vector<char> colEnergyQuiet, colSettle;
        bool settleDirty = false, anySettle = false;
        int settleCols = 0;
        /// 50.7 MGPCG: the coarse levels (dense, world-aligned 2 x 2 x 2 boxes of the level below; level 0 = the stored cells).
        /// Coef vec4 per coarse cell, X / B one float; Info the level table (wc_mg.comp); Scal the CG scalars + dot partials.
        struct MgLevel { glm::ivec3 dims{0}, origin{0}; size_t off = 0; };
        std::vector<MgLevel> mgLevels;   ///< [0] = level 1
        Buffer mgCoef, mgX, mgB, mgInfo, mgScal;
        bool mgReady = false;
        size_t mgPartials = 0;           ///< Scal's partial slots (>= the stored cells / 256)
        std::string mgReason;            ///< why the volume solves with SOR when MGPCG is asked for (50.7 amendment C)
        /// 51 S1: the live disturbance centres (volume-local cells, x / z) - waves fade within s_disturbanceRadiusM of them (FaceOps
        /// mode 13); a centre expires when no stored column within the radius is awake. discBuf = (count, Rd, B, 0) + the centres.
        std::vector<glm::vec2> discCentres;
        Buffer discBuf;
        bool discDirty = true;
        int discExpired = 0;             ///< centres dropped since the volume was made (a read-out)
        std::vector<int> newlyFrozen;            ///< §50.6b: columns that froze this call - their velocities zeroed in it (s_freezeZeroesVelocity)
        bool wakeAllPending = false, anyFrozen = false;
        // §27 W1b: RECORDED brick columns - the record (chunk spans + bodies) holds their water. Every brick of such a column reads the
        // GROUND sentinel (Solid: a wall to the awake water, as a frozen column is) and residency never stores it until it is woken;
        // a wake that reaches one (the partial wake's margin, a wake box) is queued for the manager, which seeds its tile.
        std::vector<char> colRecorded;  ///< per brick column (bn.x x bn.z)
        bool anyRecorded = false;
        /// 27.15: a seed changed frozen columns' cells - the next call's surface covers EVERY column (the partial surface keeps a
        /// frozen column's last surface, which for a tile just woken from the record is empty: the tile drew nothing, 0.4 s live)
        bool surfaceFullNext = false;
        std::vector<int> recordedWakes; ///< brick columns (index bx + bn.x bz) a wake reached since the manager last took them
        double seedUnplacedM3 = 0.0;    ///< seeded water whose brick the capacity refused (m^3, cumulative) - reported, never silent
        long wakeAllCount = 0;          ///< whole-volume wakes since creation (diagnostic)
        int awakeCols = 0, frozenCols = 0, movingCols = 0;
        // 26.31 step 2: the awake bricks held in slots [kFirstSlot, stepSlots) and the awake column entries first (stepCols) - the
        // step's dispatches and copies cover only those (frozen bricks get no threads); 0 = every stored brick (no partial wake)
        int stepSlots = 0, stepCols = 0;
        int lastPartitionMoves = 0;      ///< bricks moved by the last call's partition
        Buffer scratch;                  ///< the partition's swap space (grown on demand)
        double stageLast = -1.0;         ///< 26.10: the last captured call's end sum (cells), -1 = none
        VkQueryPool tsPool = VK_NULL_HANDLE;   ///< 26.11 test hook: GPU timestamps per stage (s_kernelTiming)
        // 27.22 TALL CELLS: with tallActive, the cell at grid y = tallY of a tall column holds that column's water from its bed up
        // (tallH cells high; its f is a VOLUME in cells), the bricks under the tall layer read the ground sentinel
        size_t tallOff = 0;            ///< Bricks[] offset of the heights (dense columns)
        bool tallActive = false;
        int tallY = -1;
        std::vector<int> tallH;        ///< host copy, dense columns (1 = an ordinary cell)
        int tallPending = 0;           ///< 1 = collapse at the next call (tallY / tallH set), 2 = expand at the next call
        long tallRegrids = 0;          ///< collapses + expands done
        long tallExpandHeld = 0;       ///< 49 item 4: bricks under the floor an expand wanted and could not store (their water stays packed - invariant 0)
        int lastDispatches = 0, lastBarriers = 0;   ///< 28: the last submitted call's launches
        // 27.23 W1d.1: the slot pool sized by the WATER - a growable (sparse, no fixed capacity) volume starts small and doubles when the
        // residency needs more (growPool); an explicit BrickOptions capacity stays fixed (the capacity test's backstop)
        bool growable = false;
        size_t growWant = 0;            ///< slots a call could not store - the next call grows to hold them (held one call, counted)
        long poolGrows = 0;
        bool uploadPrepared = false;   ///< L4 (42): uploadPrepare wrote the staging; uploadSubmit has not sent it yet
        std::array<VkCommandBuffer, 2> uploadCmds{VK_NULL_HANDLE, VK_NULL_HANDLE};   ///< 58.3: a paced upload's submitted buffers, reclaimed when uploadFence signals
        uint32_t uploadCmdCount = 0;
        VkFence uploadFence = VK_NULL_HANDLE;   ///< the paced upload is queued, but the volume is not live until this signals
        int tallColumns = 0;           ///< columns with H > 1 while active
        VkQueryPool callTs = VK_NULL_HANDLE;   ///< 26.15: two timestamps round every step call - the device's own time, live
        int tsCount = 0;                 ///< stamps written this call
        std::array<int, 512> tsLabel{};   ///< the stage each stamp closes (D9: 512 - a call log row stamps every tick and substep)
        std::array<uint8_t, 512> tsBegin{}; ///< sampled call log: 1 = this query begins tsLabel, 0 = it ends it
        int tsSelected = 0;              ///< 0 = full legacy timing; >0 = only this stage is sampled
        Buffer births;                   ///< 21 (droplets): per column 8 floats (wc_column_ops mode 4 records, mode 5 returns a scrap; 51.11)
        VkDeviceSize offBirths = 0;
        bool dropletsOn = false;         ///< run the birth pass after every tick
        bool birthsFresh = false;        ///< staging holds birth records no one has read (a sleeping volume does not step: its old records must not be read twice)
        VkDeviceSize offSurf = 0;        ///< staging region of the surface field
        int sourceCount = 0;
        Buffer staging;                  ///< host-visible: [f | u | v | w | occ | src | out | p | sources]
        VkDeviceSize offU = 0, offV = 0, offW = 0, offOcc = 0, offSrc = 0, offOut = 0, offP = 0, offSources = 0;
        std::array<std::unique_ptr<Vulkan::ComputePipeline>, 32> pipes;   // >= KernelCount (static_assert below): 16 overflowed into quietTicks/asleep when the FLIP kernels arrived, 2026-10-08
        int quietTicks = 0;
        bool asleep = false;
        bool quietBefore = false;
        double lastMaxSpeed = 0.0;       ///< from the last call's reduction (or the upload), drives the CFL count
        long lastHaloShort = 0;          ///< 29 S3: the last measured haloShort (live calls measure it once a second)
        std::chrono::steady_clock::time_point lastHaloCheck{};
        bool surfaceValid = false;       ///< Phase F: staging holds a surface field from the last step
        // 26.16: one call in flight (ASYNC) - what the host reads of a call is copied out of staging when it is collected
        bool async = false, inFlight = false;
        bool preparationHold = false;       ///< patch tiles may seed/draw, but no water tick runs before held input is released
        VkFence callFence = VK_NULL_HANDLE;
        VkCommandBuffer callCmd = VK_NULL_HANDLE;
        struct Pending {
            int n = 1, ticks = 0; bool capture = false, stagePoints = false, surfaceOnly = false;
            SolverParams params;
            std::chrono::steady_clock::time_point t0, tResidency, tSubmit;
            GpuStepStats st;
            std::vector<int> surfCols;   ///< 26.33: the column entries this call's surface covered (empty = every column)
            std::vector<float> stageMomentum; ///< targeted diagnostic: the eight-float records applied before this call
            uint64_t callId = 0;         ///< 27.15: this call's number (callsSubmitted when it was submitted)
            uint64_t readyValue = 0;      ///< async-compute timeline value signalled by this call
            uint64_t graphicsWaitValue = 0, graphicsCounterAtSubmit = 0;
             uint64_t calibratedDeviceTick = 0, calibrationMaxDeviationNs = 0;
             double calibrationToSubmitMs = 0.0;
             bool calibrated = false;
             std::array<uint32_t, 3> surfaceCopied{}; ///< entries requested from one-run, births and multi-run lists
            float dt = 1.0f / 60.0f;     ///< 27.26: the call's tick
            bool speedLane = false;      ///< 27.23 W1e: read the max speed from out[0].w
            // D9 performance diagnosis: the exact surface workload recorded into this
            // call.  These are observation-only host counters; no solver input reads them.
            int fullColumns = 0, stepColumns = 0, denseColumns = 0, surfaceColumns = 0;
            int surfaceKernelDispatches = 0, surfaceMeshDispatches = 0, surfaceMeshPrimaryThreads = 0;
            int hostSurfaceWrites = 0;
            bool surfacePartial = false, surfaceFullRequested = false;
            bool meshFull = false, meshFullRequested = false, outputMeshFull = false;
            bool levelExchangeApplied = false;
        } pend;
        uint64_t callsSubmitted = 0;                     ///< 27.15: calls submitted so far
        long surfaceOnlyCalls = 0;                       ///< 58.3: calls an asleep volume submitted only to carry host surface writes
        uint64_t surfCallId = 0;                         ///< 27.15: the call whose surface hostSurf holds (0 = none yet)
        uint64_t surfaceReadyValue = 0;                  ///< timeline value of the current versioned draw output
        GpuStepStats lastStats; bool haveLast = false;   ///< the last collected call's stats (ASYNC returns them)
        std::vector<char> hostSurf;                      ///< the collected call's packed surface lists (one-run, multi-run records)
        std::vector<Core::Water::SurfaceColumn> hostSurfaceDense; ///< 66: last collected whole surface, partial calls patched in place
        bool hostSurfaceDenseValid = false;              ///< true after its first every-column surface collection
        std::vector<char> hostBirths;                    ///< the collected call's packed birth list
        std::array<uint32_t, 3> hostCount{};             ///< their lengths (one-run, births, multi-run)
        std::vector<int> hostSurfCols;                   ///< 26.33: the column entries the collected surface covers (empty = every column)
        uint64_t surfCollected = 0;                      ///< 26.33: calls collected; readSurface keeps the rest of a field only if it read the call before
        mutable uint64_t surfReadAt = 0;                 ///< 26.33: the collected call the host last read the surface of
        std::vector<GpuSource> hostSources;              ///< the sources' totals as the collected call left them (or as set)
        // 29 S1 THE SURFACE ON THE DEVICE (docs/WaterCore.md 29): the dense surface field (a SurfaceColumn per dense column, written by
        // wc_surface for every column it covers), the host's solid tops it reads, the mesh wc_surface_mesh makes from it (corners
        // 16 floats + a meta word per column, the extras list, the indirect draw's args), the host's writes (surfUp: [records | solid tops])
        static constexpr int kSurfaceOutputSlots = 3;
        Buffer surfDense, solidTopD, surfaceRestTop, meshArgsHost, surfUp;
        std::array<Buffer, kSurfaceOutputSlots> surfDraw, meshCorners, meshMeta, meshList, meshArgs;
        WaterOutputSlots surfaceSlots{kSurfaceOutputSlots};
        int surfaceWriteSlot = -1;
        std::vector<float> hostSurfaceRestTop;   ///< per dense column; 0 means no recorded activation reference
        int prepMeshX0 = INT_MAX, prepMeshZ0 = INT_MAX, prepMeshX1 = -1, prepMeshZ1 = -1;
        uint32_t meshListCap = 0;
        uint64_t serial = 0;             ///< unique per volume (WaterCoreGpu lifetime) - the renderer's descriptor sets are keyed by it
        std::vector<std::pair<uint32_t, Core::Water::SurfaceColumn>> surfPending;   ///< host writes for the next call (later ones win)
        std::vector<std::pair<uint32_t, uint32_t>> surfRows;   ///< 58.2: column runs (first, count) already written into surfUp for the next call
        bool solidTopDirty = true;       ///< hostSolidTop changed - re-sent to solidTopD
        bool meshFullNext = true;        ///< the next mesh pass covers every column (host writes, a template)
        bool meshValid = false;          ///< the device field and mesh are whole (false: the first call, the switch was off - the next call builds them whole)
        uint32_t lastMeshEntries = 0, lastMeshDropped = 0;   ///< the collected call's extras list (wanted, dropped past the capacity)
        // 29 S2: the field's numbers the tall floor reads, made on the device (per brick column, folded): the lowest wet top and the water
        Buffer colAgg;
        float fieldMinTop = 0.0f; double fieldWaterSum = 0.0; bool fieldStatsValid = false;
        // 29 S2: motion on the device (takeMotion): the per-column reference tops, the call's result
        Buffer motionRef, motionOut, motionOutHost;
        // 31 (M4): this call's pressure windows (the host's requests, written into winReq at submit; wc_body_pressure.comp)
        Buffer winReq;
        std::vector<PressureWindowReq> windows;
        uint32_t lastWindows = 0;   // the windows the last recorded call wrote
        struct Motion { bool fresh = false; int riseCols = 0, flowCols = 0; float maxRise = 0.0f, maxFlow = 0.0f; int x0 = 0, x1 = -1, z0 = 0, z1 = -1; float y0 = 0.0f, y1 = 0.0f; } motion;
    };
    enum Kernel : int { FillAdvect = 0, VelAdvectU, VelAdvectV, VelAdvectW, FaceOpsU, FaceOpsV, FaceOpsW,
                        ColumnOps, Classify, Rbgs, ExtrapU, ExtrapV, ExtrapW, Reduce, Sources, Surface, SurfaceReadback, Bricks, Momentum, Tall, RbgsLine, SurfaceMesh, BodyPressure, Mg, Boundary, KernelCount };   // 54.2: + Boundary (prescribed-surface columns)   // 50.7: + Mg (MGPCG)   // 31: + BodyPressure   // 28: + RbgsLine (zebra line sweeps)   // 27.22: + Tall (collapse / expand)   // 29 S1: + SurfaceMesh
    static constexpr size_t kMaxMapEntries = 4u << 20;   ///< 26.6: brick-map cap (16 MB) - a larger box is refused (world scale is P5)
    static constexpr int kMaxSources = 64;
    static constexpr int kMaxMomentum = 256;   ///< 26.26: momentum records a call can take (more are counted as dropped)
    static_assert(KernelCount <= 32, "Volume::pipes must hold every kernel");

    WaterCoreGpu() = default;
    ~WaterCoreGpu();
    WaterCoreGpu(const WaterCoreGpu&) = delete;
    WaterCoreGpu& operator=(const WaterCoreGpu&) = delete;

    bool init(VkDevice device, VkPhysicalDevice physical, VkQueue queue, uint32_t queueFamily,
              const std::string& shaderDir, std::string* err);
    bool initAsync(VkDevice device, VkPhysicalDevice physical, VkQueue queue, uint32_t queueFamily,
                   uint32_t graphicsQueueFamily, VkSemaphore graphicsTimeline,
                   const std::string& shaderDir, std::string* err);
    void shutdown();
    bool ready() const { return m_device != VK_NULL_HANDLE && m_pool != VK_NULL_HANDLE; }
    /// 26.9: the projection starts from the still-water pressure of the water as it is now (classify mode 2), not 0.
    /// 26.32 measurement: count the over-full carry by kind (water_av_list carry_*_m3). Off by default - the step's atomics on
    /// four shared words cost it when a splash over-fills thousands of cells. water_transport {carry_measure}.
    static inline bool s_carryMeasure = false;
    /// 44.2 step 1(a) TEST: setSolidsBox uploads at once in a call of its own, waiting twice (settle + submitAndWait) - the path before
    /// the fold; the equality test's control
    static inline bool s_solidUploadSyncForTest = false;
    /// 44.5 TEST (the red): the folded upload copies only the changed cells but the device does NOT age the wake
    static inline bool s_skipWakeAgeForTest = false;
    /// 50.6d: the sweeps solve the DEVIATION from the still-water guess (p - pg), the right-hand side less A pg from exact neighbour
    /// differences, and the velocity update adds the guess's differences back. In float the absolute pressure (g x depth, 20 m2/s2
    /// at 2 m) left a biased residual: every still column drifted up, 0 at the bed to 1.1e-5 m/s at the surface of a 2 m pond
    /// (depth squared, sweep-independent; the CPU, in double, exactly still). ON; false only for the red run of the test.
    static inline bool s_pressureDeviation = true;
    /// 50.6e TEST: the trapped-air rule (a buried void under a full cell rises out at 0.25 m/s) everywhere, not only in a body's wake
    static inline bool s_airRisesEverywhereForTest = false;
    /// 50.6f (owner 2026-11-02, "damp tiny sloshes"): under the partial wake, a column quiet by ENERGY (the freeze test's KE bound)
    /// whose level still moves is damped at restDamping until it freezes. Measured (50.6e): after a visible push every column of the
    /// 60 m lake failed the freeze test only on its level for ~40 s - a sub-mm wave field the transport turned into mist and
    /// compaction cleaned up every tick (net 0) - the whole lake simulated at 20-32 ms a call. MEASURED, DID NOT HELP (50.6f): in that
    /// phase the volume is already in its own settle band (rest damping on every face, compaction at free fall) - the motion is
    /// re-driven by the fill churn, not left over. OFF (a measurement switch); kept for the loop's later bisection.
    static inline bool s_columnSettle = false;
    /// 51 S1 THE AREA THRESHOLD (owner 2026-11-02): a disturbance's waves fade to nothing between (radius - band) and radius of where it
    /// happened, so a splash simulates about pi radius^2 of water whatever the body's size. NOT a tier knob - it decides how far waves
    /// reach (an outcome): the owner's value. Standing water only (no pumps, no creek bed friction): a sponge would also slow a current.
    /// radius <= 0 = off (waves reach the whole body - the behaviour before 51).
    static inline float s_disturbanceRadiusM = 12.0f;
    static inline float s_disturbanceBandM = 4.0f;   ///< the fade's width (m); the radius is clamped to at least band + 2 m
    static inline float s_spongeRate = 8.0f;         ///< 1/s at the band's outer edge and beyond
    static constexpr int kMaxDisturbances = 64;      ///< centres a volume holds (a new one merges into the nearest past it)
    void noteDisturbance(Volume& vol, const glm::vec3& worldPos);   ///< 51 S1: a centre at a world position (merged within 2 m)
    /// 50.7: the pressure solver - 0 the red-black SOR sweeps (the default until the owner looks), 1 MGPCG (CG preconditioned by an
    /// aggregation multigrid V-cycle; WaterCore.md 50.7). MGPCG runs on bricked fill volumes; a particle volume, a dense one or a box
    /// whose coarse levels would pass kMgMaxBytes keeps the sweeps (Volume::mgReason).
    static inline int s_pressureSolver = 0;
    static inline int s_mgIterations = 8;        ///< CG iterations a substep (fixed: no host sync)
    static inline int s_mgCoarsePairs = 30;      ///< the coarsest level's symmetric red-black sweep pairs (one workgroup)
    static constexpr size_t kMgMaxBytes = 256u << 20;   ///< 50.7 amendment C: the dense coarse levels scale with the BOX, not the water
    static constexpr int kMgCoarsest = 1024;     ///< a level this small (cells, dense) is the coarsest
    /// 50.7 TEST hooks (the build gates): a dense vector in, the fine matrix-vector product / one V-cycle / the coarse coefficients out
    bool mgSpmvForTest(Volume& vol, const std::vector<float>& sDense, std::vector<float>& qDense);
    bool mgVcycleForTest(Volume& vol, const std::vector<float>& rDense, std::vector<float>& zDense);
    bool mgCoefForTest(Volume& vol, int level, std::vector<float>& coefDense4, glm::ivec3& dims, glm::ivec3& origin);
    /// 50.6e TEST: compaction's speed in moving water (m/s; < 0 = SolverParams::compactionSpeed)
    static inline float s_compactionSpeedOverrideForTest = -1.0f;
    static inline bool s_stillWaterGuess = true;    // ON (26.10): the resting-body loss was float rounding in the fill store, fixed (fLo)
    /// 26.17: the brick height (cells) a volume gets when its BrickOptions name none - 2, 4 or 8 (bricks are 8 x h x 8). 2 since
    /// 26.17's bench run: the creek at q 0.2 stored 691,200 -> 457,984 cells, GPU 1.83 -> 1.57 ms a call, the water identical
    static inline int s_brickHeight = 2;
    /// 26.18: sparse volumes read halo bricks that are all ground from the GROUND sentinel instead of stepping them. ON since the
    /// bench run: the creek at q 0.2 stored 456,192 -> 282,240 cells, GPU 1.56 -> 1.35 ms a call, the water identical
    static inline bool s_groundBricks = true;
    /// 26.19 TEST ONLY (the red control): updateOccupancy leaves the bricks' all-ground flags as they were (a dug ground brick
    /// stays ground)
    static inline bool s_patchStaleGroundForTest = false;
    /// 26.23 diagnostic (WaterBrickTest): each halo-short brick by the record that needed it - a LIQUID record in a brick that
    /// held liquid at the call's start (water moved past the travel allowance), one that held only film then (film became liquid
    /// in place), or a FILM record
    static inline long s_haloShortLiquidOldForTest = 0, s_haloShortLiquidNewForTest = 0, s_haloShortFilmForTest = 0;
    static inline std::string s_haloShortDetailForTest;   ///< 26.23: per short brick - the film brick's offset, its face distances, the call's travel
    /// 29 S3: the halo check (haloShortAfterCall - a DIAGNOSTIC, nothing steps on it) redoes the whole residency over every stored brick:
    /// ~2.5 ms a call on the 60 x 60 m lake. A synchronous call (the tests, the harness) measures it every call; a live (async) call
    /// once a second, reporting the last value between. true = every call (the old behaviour).
    static inline bool s_haloCheckEveryCall = false;
    /// 29 S3: the residency recomputed only round the AWAKE water - the awake brick columns dilated by the rings a call's reach can
    /// cross (R = ceil(reach / 8)); the marks read from the slots within R of those. Every other entry keeps its state: a frozen
    /// column's water does not move, so its need is what it was. Off = every stored brick (the old way, ~3 ms on the lake).
    static inline bool s_residencyAwakeOnly = true;
    /// TEST ONLY: compute the full residency too and count the entries whose outcome (absent / ground / stored) differs; and the
    /// red control - nothing recomputed, every entry kept (the check must see the water's own residency changes). Measured: the
    /// dilation itself was not needed on the test pond (the partial wake's 2-column margin already keeps quiet awake columns
    /// between the moving water and the frozen ones) - it stays as a margin of safety (cheap: a few thousand flags)
    static inline bool s_residencyCheckForTest = false, s_residencyCopyAllForTest = false;
    static inline long s_residencyMismatchForTest = 0, s_residencyCallsCheckedForTest = 0, s_residencyRestrictedCallsForTest = 0;
    static inline long s_residencyFirstMismatchCallForTest = -1;
    static inline int s_residencyFirstMismatchMapForTest = -1, s_residencyFirstMismatchNeedForTest = -1, s_residencyFirstMismatchFullForTest = -1;
    static inline int s_residencyFirstMismatchActiveForTest = -1, s_residencyFirstMismatchFrozenForTest = -1;
    static inline int s_residencyFirstMismatchBxForTest = -1, s_residencyFirstMismatchByForTest = -1, s_residencyFirstMismatchBzForTest = -1;
    static inline int s_residencyFirstMismatchSourceBxForTest = -1, s_residencyFirstMismatchSourceByForTest = -1, s_residencyFirstMismatchSourceBzForTest = -1;
    static inline int s_residencyFirstMismatchSourceActiveForTest = -1, s_residencyFirstMismatchSourceFrozenForTest = -1;
    static inline int s_residencyFirstMismatchSourceRecord0ForTest = 0, s_residencyFirstMismatchSourceRecord1ForTest = 0;
    /// 26.10 test hook: copy f after every stage of each single-tick, single-substep call and sum it on the host in double -
    /// exact per-stage mass changes (the device's own sums are float). s_stageDm[k] accumulates stage k's change in cell
    /// fractions: 0 between calls, 1 sources, 2 transport gather, 3 transport carry, 4 ledger, 5 compaction, 6 rest of the
    /// substep, 7 residue sweep, 8 droplet births. s_stageCalls counts the calls captured (multi-substep calls are skipped).
    static constexpr int kStages = 9;
    static inline bool s_stageCapture = false;
    static inline double s_stageDm[kStages] = {};
    /// 50.6e: the same stages' GROSS change - the largest |df| of a cell (max over the captured calls) and the sum of |df|
    static inline double s_stageAbsMax[kStages] = {}, s_stageAbsSum[kStages] = {};
    static inline long s_stageCalls = 0;
    /// Targeted live counterpart to s_stageCapture. It copies only the selected columns after
    /// each fill stage, avoiding the full-volume nine-copy probe that changes the lake timing.
    struct StagePointRow {
        double t = 0.0;
        uint64_t call = 0;
        glm::ivec3 origin{0}, dims{0};
        float h = 0.0f;
        int ticks = 0, substeps = 0, slots = 0, momentumRecords = 0;
        int disturbanceCentres = 0, sourceCount = 0;
        float bedManning = 0.0f, pondFriction = 0.0f;
        std::vector<float> top, sumF;   ///< slot-major, then point; each tick has between, 6 per substep, residue, births
        std::vector<float> surfaceFaces; ///< slot-major, point, then u-, u+, v-, v+, w-, w+ at that slot's top wet cell
        std::vector<float> maxFaceSpeed; ///< slot-major, point, then max |u|, |v|, |w| over the captured column
        std::vector<float> maxFaceValue; ///< signed face value that supplied maxFaceSpeed
        std::vector<int> maxFaceY;       ///< local y of that signed face value
        std::vector<float> momentum;     ///< eight floats per record: local xyz, radius, momentum xyz, max-speed/type
    };
    static inline bool s_stagePointCapture = false;
    static inline double s_stagePointT0 = 0.0;
    static inline std::vector<glm::vec2> s_stagePointWorld;
    static inline std::vector<StagePointRow> s_stagePointRows;
    /// 26.11 test hook: GPU time per stage of single-tick, single-substep calls (timestamps; ms accumulated in s_tsMs[label]).
    enum TsLabel : int { TsStart = 0, TsResidency, TsSources, TsTransport, TsVelAdvect, TsCompaction, TsForces, TsClassify, TsSweeps,
                         TsVelUpdate, TsExtrapolate, TsSettle, TsSweepBirths, TsBrickRecord, TsReduce, TsSurfaceKernel, TsSurfaceCopy,
                         TsSurfaceDrawCopy, TsSurfaceMesh, TsSurfaceHostCopy, TsReduceSurface, TsLabelCount };
    static inline bool s_kernelTiming = false;
    /// D9 (WaterCore §53): when on, every call's collection appends a row - the host's fence wait, submit-to-signal, the device's own
    /// time, ticks / substeps / bricks / dispatches, and the device ms per stage (the stamps are armed on EVERY call while on; each
    /// timestamp is observation-only and adds no synchronization. tMs = steady clock at the collection.
    struct CallLogRow { uint64_t callId = 0; double tMs = 0.0, waitMs = 0.0, submitToSignalMs = 0.0, inFlightMs = 0.0, deviceMs = 0.0;
                        uint64_t deviceStartTick = 0, deviceEndTick = 0;
                        double queueBeforeDeviceCalibratedMs = 0.0, calibrationMaxDeviationMs = 0.0;
                        bool queueCalibrationAvailable = false;
                        uint64_t graphicsWaitValue = 0, graphicsCounterAtSubmit = 0;
                        uint64_t waterReadyValue = 0, waterCounterAtCollect = 0;
                        bool fenceReadyAtCollect = false;
                        std::array<uint32_t, 3> surfaceCopied{}, surfaceLists{};
                        uint64_t surfaceCopiedBytes = 0, surfaceListBytes = 0;
                        int ticks = 0, substeps = 0, sweeps = 0, bricks = 0, stepSlots = 0;
                        int awakeColumns = 0, frozenColumns = 0, movingColumns = 0, settlingColumns = 0;
                        uint64_t volumeSerial = 0; glm::ivec3 volumeOrigin{0}, volumeDims{0};
                        int fullColumns = 0, stepColumns = 0, denseColumns = 0, surfaceColumns = 0;
                        int surfaceKernelDispatches = 0, surfaceMeshDispatches = 0, surfaceMeshPrimaryThreads = 0;
                        int hostSurfaceWrites = 0;
                        bool surfacePartial = false, surfaceFullRequested = false;
                        bool meshFull = false, meshFullRequested = false, outputMeshFull = false;
                        bool levelExchangeApplied = false;
                        int dispatches = 0, barriers = 0, stamps = 0, sampledStage = 0;
                        uint64_t sampledStageStartTick = 0, sampledStageEndTick = 0;
                        std::array<double, TsLabelCount> stageMs{}; };
    static inline bool s_callLog = false;
    static inline std::vector<CallLogRow> s_callLogRows;
    static inline int s_callLogNextStage = 1;
    /// 26.31 measurement: copy each call's unit map (the rest reductions' per-unit partials: x = sum f |v|^2 / 2, y = max |f - fPrev|
    /// over the call's last tick, z = sum f; per 8 x 2 x 8 cells, world-aligned) to the host - what a partial wake would read.
    static inline bool s_unitCapture = false;
    /// The last collected unit map; dims = (bn.x, nuy, bn.z), cellOffset = the grid cell of unit (0, 0, 0)'s first cell (-o).
    bool readUnits(const Volume& vol, std::vector<glm::vec4>& out, glm::ivec3& dims, glm::ivec3& cellOffset) const;
    /// 26.31 the partial wake: on/off per volume (sparse only; off = every stored brick steps, as before). The margin (brick
    /// columns grown round the moving ones) is kPartialWakeMargin.
    void setPartialWake(Volume& vol, bool on);
    static constexpr int kPartialWakeMargin = 2;    /// TEST ONLY (WaterPartialWakeTest's red control): frozen columns are skipped but NOT a wall - their awake neighbours read them as water.
    static inline bool s_partialWakeOpenInterfaceForTest = false;
    /// 26.33: with the partial wake, the surface kernel and its copy to the host cover the AWAKE columns only (a frozen column's
    /// surface cannot change); false = every column every call (the A/B, water_av_partial_wake {surface}).
    static inline bool s_partialSurface = true;
    /// 29 S1: the surface mesh made and drawn on the device (water_render_core {gpu_surface}). Off = the host's tiler draws every
    /// volume (the A/B control). TEST ONLY: the mesh pass without its one-column ring (the parity test's red control).
    static inline bool s_gpuSurface = true;    // ON since 29 S1 passed (mesh parity, red control, live pixels)
    static inline bool s_meshNoRingForTest = false;
    static inline bool s_meshOwnTopAtRecord = true;    ///< (ON with the edge blend since 58.17) 58.11: with the edge blend on - the record meets the volume, so its corners keep their own top (27.15's other-drawer level off)
    static inline bool s_tallAggNoFullForTest = false;
    static inline bool s_motionHalfThresholdForTest = false;   ///< 29 S2 TEST ONLY: the device's motion at half moveM (the red control)
    static inline float s_motionMoveM = 0.015f;   ///< 29 S2: the surface move (m) a column must exceed to count as rising (takeMotion's moveM)   ///< 29 S2 TEST ONLY: the brick-column numbers never redone whole (the red control)
    /// 27.23 W1e: the rest reductions follow the awake water - frozen columns' units kept in the unit map, mode 1's three face
    /// passes folded into mode 0's speed lane. Off = every stored brick reduced every call (today's path, the parity test's A).
    static inline bool s_unitCache = true;
    /// 27.26 THE FREEZE AND SLEEP TESTS IN TIME, NOT TICKS. A live tick is a frame: at 30 fps the same wave moves the level twice
    /// as far a tick and failed |df| < 3e-5 a tick (the 60 x 60 m lake stayed awake for ever, its own cost slowing the frame); at
    /// 600 fps 30 quiet ticks were 50 ms. Now |df| is compared as a RATE (the threshold x dt / (1/60 s)) and the quiet run counts
    /// seconds (restTicks x 1/60 s) - at 60 fps exactly as before. TEST ONLY (the red control): the old per-tick tests.
    static inline bool s_freezePerTickForTest = false;
    /// §50.6b: a column that freezes has its face velocities zeroed (it is declared at rest: its sub-threshold kinetic energy is dropped,
    /// never stored). Kept, a column frozen at a standing wave's node (level still, flow fastest) held its velocity behind a wall and
    /// released it out of phase when it woke - still water gained energy (50.6a). MEASUREMENT switch while the fix is judged.
    static inline bool s_freezeZeroesVelocity = false;
    /// 50.6b TEST ONLY (bisecting): bits skip a fill stage of the GPU substep - 1 compaction, 2 settle (both), 4 the transport's carry-up
    /// pass (FillAdvect mode 5), 8 the residue sweep, 16 the still-water first guess. Never shipped on.
    static inline uint32_t s_disableStagesForTest = 0;
    /// 50.6c TEST ONLY: >= 0 overrides SolverParams::compactionBand on the device (the measurement); < 0 = the params' own
    static inline float s_compactionBandOverride = -1.0f;
    static constexpr int kQuietUnitsPerTick = 10;   ///< colQuiet counts 1/600 s
    /// TEST ONLY (the parity test's red control): the cache ignores unitsFullNext - a write to frozen cells is not seen
    static inline bool s_unitCacheStaleForTest = false;
    /// 26.34: the per-column FREEZE test's thresholds as a multiple of the volume's sleep test (keWake, maxDeltaFQuiet). 1 = the
    /// same test (26.31). Measured: at 1 a waking column lets sub-0.1 mm waves in, they count as moving, and the awake patch creeps
    /// over the pond (66-79 % awake 11-20 s after a push whose waves were 0.5 mm at 8 m); at 10 nothing moves after ~11 s. A look
    /// decision (a frozen column is a wall: the waves too small to wake it reflect). water_av_partial_wake {quiet_scale}.
    /// Default 3: the owner's call on pw_look5 (2026-10-19, "multiplier 3 looks fine").
    static constexpr float kColumnQuietScaleDefault = 10.0f;   // owner 2026-10-23: x10 (was x3, 26.34) - a stone's lake records ~10 s after its waves (27.24)
    static inline float s_columnQuietScale = kColumnQuietScaleDefault;
    /// 58.15: a level step wakes the frozen side - a frozen column beside SETTLED awake water whose level differs by more than this (mm)
    /// for s_levelWakeCalls calls in a row becomes moving; 0 = off (the red: the step held for ever). Re-arms after s_levelWakeCooldown.
    static inline float s_levelWakeMm = 0.0f;   ///< 58.16: OFF by default - every splash in a recorded lake leaves 2-10 mm steps of its own at its frozen walls for > 3 s; waking them lifted splash patches past their disc (pools grew, 5 record-tile gates). Opt-in (2 mm: the hole's line 21.9 -> 2.4 mm); the next design step is a wall that passes level without waking
    static inline int   s_levelWakeCalls = 180;   ///< 58.16: 3 s - a passing wave's level lasts well under that
    static inline int   s_levelWakeCooldown = 1 << 30;   ///< 58.16: once per column per disturbance (an explicit wake re-arms it)
    static inline int   s_levelWakeHold = 60;   ///< 58.15: calls the disc stays lifted after the last level step was seen
    /// 66: pass a resting level difference through frozen brick columns without waking them. TEST may turn it off for the red
    /// control; shipped on. The transfer is conservative and does not alter the disturbance disc or brick residency.
    static inline bool  s_levelExchange = true;
    static inline float s_levelExchangeHalfS = 0.35f;  ///< local half-time; the frozen network spreads the step into a wider slope
    static inline float s_levelExchangeStopMm = 1.5f;  ///< below this neighbouring difference the slope is continuous enough to rest
    static inline float s_levelExchangeMaxMm = 50.0f;  ///< larger profiles are waves/terrain mismatches for the solver, not a frozen seam
    static inline float s_levelExchangeIntervalS = 0.05f;   ///< batch conservative writes and frozen-surface refreshes at 20 Hz
    /// 27.14 measurement: ticks a column must stay quiet before it freezes (0 = the volume's restTicks, 30 = 0.5 s). A pond-wide
    /// slosh (46 m, 1 m deep: ~30 s period) is still at its turn for longer than 0.5 s. water_av_partial_wake {rest_ticks}.
    static inline int s_columnRestTicks = 0;
    /// 26.33 measurement: surface reads that kept the frozen columns (WaterPartialWakeTest asserts they happened).
    static inline long s_partialSurfaceReads = 0;
    /// Performance contract: once collect built the authoritative dense host surface, readSurface must copy it rather than decode
    /// the same packed records a second time. Test counters are charged once per call, not in the hot per-record loop.
    static inline long s_surfaceDenseCopiesForTest = 0, s_surfacePackedRecordsDecodedForTest = 0;
    /// Entries transferred by fixed-size DMA for a packed surface list. The dense one-run
    /// list keeps the known bound; sparse births and multi-run records use wc_surface_readback's
    /// count-aware writes into host staging. Public for the transfer-policy regression.
    static uint32_t plannedListDmaEntries(int list, uint32_t bound) {
        return list == 0 ? bound : 0u;
    }
    /// TEST ONLY (the red control): a partial read resets every column it did not cover, as the whole read does - frozen ones too.
    static inline bool s_partialSurfaceResetAllForTest = false;
    /// 58.3 TEST ONLY (the red control): an asleep volume submits no call for queued host surface writes (the pre-58.3 behaviour)
    static inline bool s_surfaceOnlyOffForTest = false;
    /// 26.31: wake the brick columns touching grid cells [lo, hi] (the margin grows round them next call) / every column.
    /// Every wake stays capped by 51 S1's disturbance disc (cost; 51.11 removed 51.10's landing exemption - droplets carry no water).
    void wakeBox(Volume& vol, const glm::ivec3& lo, const glm::ivec3& hi);
    void wakeAll(Volume& vol);
    /// §27 W1b: the cells of the brick columns [bLo, bHi] (brick-box x, z; inclusive) read back - only those bricks cross - into `out`
    /// (spec in world cells: origin = the columns' first cell, every y of the volume; occupancy from the host copy, Solid where
    /// unknown). Settles the call in flight. False when the volume is not bricked.
    bool readColumns(Volume& vol, const glm::ivec2& bLo, const glm::ivec2& bHi, WaterGrid& out);
    /// 58.3: several brick rectangles in one settle and one submission; one grid each (as readColumns)
    bool readColumnsMulti(Volume& vol, const std::vector<std::pair<glm::ivec2, glm::ivec2>>& rects, std::vector<WaterGrid>& outs);
    /// 27.22 TALL CELLS: from the next call, the cell at grid y `tallY` of every column with heights[x + nx z] > 1 holds that column's
    /// water from tallY - H + 1 up (gathered exactly), and the bricks under the tall layer's brick read the ground sentinel. `tallY`
    /// must be the bottom cell of a brick ((tallY + o.y) % brick height == 0) and every column of height H open (no solid) from
    /// tallY - H + 1 to tallY - the caller's rule (WaterCoreManager). Refused (false + err) on a dense or particle
    /// volume, without ground bricks, or while tall cells are active (clear first). 27.22 TC4: recorded tiles combine - readColumns
    /// spreads a tall cell back into the record's columns, seedColumns collapses a woken tile's columns into their tall cells.
    /// 49: the bricks an expand from tall layer `tallY` would store (under a stored tall-layer brick); a collapse there would strand water
    size_t tallExpandBricks(const Volume& vol, int tallY) const;
    bool tallStrandsWater(const Volume& vol, int tallY) const;
    bool setTall(Volume& vol, int tallY, const std::vector<int>& heights, std::string* err);
    /// 27.22: every tall cell back to ordinary cells at the next call (exact; the bricks under the floor stored again).
    void clearTall(Volume& vol);
    /// §27 W1b: the brick columns [bLo, bHi] are RECORDED from the next call (their bricks freed, read as ground - a wall).
    void setColumnsRecorded(Volume& vol, const glm::ivec2& bLo, const glm::ivec2& bHi);
    /// 51.3d: many rectangles at once - one residency pass and one submission (a patch adopts its 25 tiles: 25 of each cost 17.6 ms).
    /// `defer` appends the table copy to the command stream consumed by the next water call; patch preparation uses it so adoption
    /// never waits behind the renderer merely to install a table that no GPU work can read before that call.
    void setColumnsRecorded(Volume& vol, const std::vector<std::pair<glm::ivec2, glm::ivec2>>& rects, bool defer = false);
    /// §27 W1b measurement: the ground sentinel's largest |f|, |u|, |v|, |w| (must stay 0 - every ground and recorded brick reads it).
    glm::vec4 sentinelMaxAbs(Volume& vol);
    /// §27 W1b: wake recorded columns [bLo, bHi] with the cells in `cells` (spec in world cells, the volume's h): their bricks (and a
    /// ring of halo) are stored and these fills uploaded NOW (one submission), the columns at rest (frozen unless motion reaches them).
    /// defer (58.3): record the seed's copies into the pending command buffer the next submission sends first (a wake right before the
    /// volume's call) instead of one blocking submission of its own
    /// 58.10 item 1: a seed's nearest-wet record per brick (the need walk of seedColumns), a pure function of the seed's cells and the
    /// volume's brick geometry - built ahead with the seed (off the frame) and used by seedColumns when the geometry still matches
    struct SeedNeed {
        bool valid = false;
        glm::ivec3 off{0}, vo{0}, dims{0}, bLo3{0}, bn3{0};
        int by = 0;
        std::vector<int> rec;   ///< bn3 bricks x 7: [0] wet, [1..6] the nearest wet cell's distance to each face
        bool tall = false;      ///< walked as the seed's tall collapse leaves the cells (seedColumns' rule)
        int tallY = -1;
        std::vector<int> tallH; ///< the tall heights of the seed's columns it was walked with (row-major over the cells' x, z)
    };
    static void seedNeedWalk(const Volume& vol, const WaterGrid& cells, SeedNeed& out, int redSkipBx = -1);
    /// 58.10 TEST ONLY: seedColumns ignores a prebuilt need record (walks its own - the reference)
    static inline bool s_seedNeedPrebuiltOffForTest = false;
    struct SeedNeedStats { long used = 0, walked = 0; };
    static inline SeedNeedStats s_seedNeedStats;
    void seedColumns(Volume& vol, WaterGrid cells, const glm::ivec2& bLo, const glm::ivec2& bHi, bool defer = false, const SeedNeed* pre = nullptr);
    /// L12: two adjacent record tiles share the fixed map walk, residency update and command setup while retaining their separate exact seeds.
    void seedColumnPair(Volume& vol, WaterGrid first, WaterGrid second, const glm::ivec2& bLo, const glm::ivec2& bHi, bool defer = false,
                        const SeedNeed* firstNeed = nullptr, const SeedNeed* secondNeed = nullptr);
    /// L13: prepare several exact record-tile rectangles with one residency walk and one command setup.  `rects` names only
    /// the columns owned by the supplied grids; unlike a bounding union, disconnected adjacent pairs cannot open a tile between them.
    void seedColumnBatch(Volume& vol, std::vector<WaterGrid> cells,
                         const std::vector<std::pair<glm::ivec2, glm::ivec2>>& rects, bool defer,
                         const std::vector<const SeedNeed*>& pre);
    /// 58.3: send a pending (deferred) command buffer now and wait for it - destroy / keep / cleanup, or a caller about to read the device
    void flushPending();
    /// §27 W1b: the recorded brick columns a wake reached since the last take (index bx + bn.x * bz).
    std::vector<int> takeRecordedWakes(Volume& vol) { std::vector<int> out; out.swap(vol.recordedWakes); return out; }
    /// §27 W1b TEST ONLY: recorded columns NOT walled - the halo stores their bricks as air and they are not frozen, so awake water
    /// beside them pours in (the water then sits in cells AND in the record): the red control.
    static inline bool s_recordedOpenForTest = false;
    static inline bool s_swellEndPinOffForTest = false;   ///< 55.5 TEST: no end-of-call pin of the swell columns (the red control)
    static inline bool s_boundariesOffForTest = false;   ///< 54.2 TEST: the boundary kernel not dispatched (the red control: today's GPU)
    /// §27 W1b TEST ONLY: the seed leaves fPrev at 0 (the live cascade's cause) - the red control of the wake-speed bound.
    static inline bool s_seedSkipsFPrevForTest = false;
    /// 51.9 TEST ONLY (the parity control): a tile seed walks the WHOLE brick map for its bricks' need and the tile's cells three times
    /// (the path before 51.9); off = the need over the seed's own bricks only, one cell walk. Both leave the same device state.
    static inline bool s_seedWholeMapForTest = false;
    /// 58.3 item 1: scatterSlots walks a brick's cells a row of 8 at a time (the per-cell walk, 2.9 ms of a live tile wake's ~1,140 new
    /// slots, is kept as the reference). TEST ONLY: the row walk one cell short in x (the parity test's red)
    static inline bool s_scatterRowShortForTest = false;
    /// 58.10 item 1: partitionSlots copies its moves as RUNS of adjacent slots (one region a run). TEST ONLY: one region a brick, as
    /// before (the reference - the same bytes move either way)
    static inline bool s_partitionPerBrickForTest = false;
    struct PartitionRegions { long moves = 0, regions = 0; };   ///< 58.10 measurement: bricks moved vs copy regions recorded
    static inline PartitionRegions s_partitionRegions;
    /// 58.3 item 1: TEST ONLY - host surface writes queued a column at a time as before (queueSurfaceColumns) - the reference path
    static inline bool s_surfaceWritesAsColumnsForTest = false;
    /// 58.3 measurement (updatePartialWake): calls in which a MOVING brick column was beside (Chebyshev 1) a column still recorded -
    /// a wall to it: the wave reached the record before the margin's tile wake did - and the column count summed over them
    struct MovingAtRecorded { long calls = 0, columns = 0; };
    /// 58.3: a recorded brick column asks for its tile's seed when moving water is within this many columns (Chebyshev; below the
    /// awake margin kPartialWakeMargin it is that margin - today's rule). Wider: the ask runs ahead, so paced tile wakes are not late
    static inline int s_recordAskMargin = kPartialWakeMargin;
    static inline MovingAtRecorded s_movingAtRecorded;
    /// 58.3 TEST: every stored slot of vol scattered by the per-cell walk and by the row walk (with grid g, or occupancy and bodies
    /// only when g is null); the staging bytes each writes over those slots compared. hostOcc / hostSolid given a pattern for the
    /// run when the volume has none (restored). Returns false when the volume has no slots
    bool scatterParityForTest(Volume& vol, const WaterGrid* g, long& differ, long& compared);
    /// 51.9 TEST ONLY (the red control of the parity test): the narrowed brick range one brick short in x - the seed's cells in its
    /// last brick column are neither marked nor written (the off-by-one a narrowed range can have)
    static inline bool s_seedNarrowShortForTest = false;
    /// 27.19 measurement (ms, last call): a tile wake's seed upload / a record's cell read, split into the wait for the call in
    /// flight (settle), the host work, and the blocking submission
    struct TileGpuMs { double seedSettle = 0, seedHost = 0, seedSubmit = 0, readSettle = 0, readSubmit = 0, readHost = 0; double seedPart[5]{};
                       double seedSettleMax = 0, seedHostMax = 0, seedSubmitMax = 0, seedPartMax[5]{}; long seedGrows = 0, seeds = 0; int seedFresh = 0, seedTouched = 0; long seedsDeferred = 0; };   // seedFresh / seedTouched: the last seed's new slots / slots written   // 51.9b: maxima since a reset + pool grows in a seed   // seedPart: flags+need, residency, fresh uploads, fills, tables
    static inline TileGpuMs s_tileGpuMs;
    /// 28 (the launch count): dispatches / barriers recorded since the last reset (step() resets at its start, reports at its end)
    mutable long m_dispatchCount = 0, m_barrierCount = 0;
    /// 27.22: red-black sweep pairs of the tall layer alone after the band's sweeps (one cell a column - cheap)
    static inline int s_tallSweeps = 20;
    /// 28 (the launch count): ZEBRA LINE sweeps of the pressure (wc_rbgs_line.comp - every column solved exactly along y, the columns
    /// in a checkerboard) in place of the point sweeps: 0 = off (the point sweeps, the default until the owner looks), N = N line
    /// sweeps (2N dispatches); omega their over-relaxation. Volumes taller than 64 cells keep the point sweeps.
    /// 27.22d TEST ONLY (the red control): upload clears the tall state only at its end - its residency then reads the bricks under the
    /// floor as ground and the grid's water there is lost
    static inline bool s_uploadKeepsTallForTest = false;
    /// 27.22 TC4 TEST ONLY (the red control): a woken tile's seed is NOT collapsed into its tall cells - its water under the floor lands
    /// in bricks that read the ground, and is lost
    static inline bool s_seedSkipsTallCollapseForTest = false;
    static inline int s_lineSweeps = 0;
    /// 28 TEST ONLY: the GPU time (ms) of `n` dispatches of the brick-record kernel over `groups` workgroups each, with a barrier after
    /// each (`barriers`) or none - what a launch and a barrier cost by themselves
    double diagLaunchCost(Volume& vol, int n, int groups, bool barriers);
    /// Measurement calibration: median device time between consecutive bottom-of-pipe timestamp writes.
    double diagTimestampCost(int gaps, int repetitions = 9);
    bool ensureMg(Volume& vol);                                           ///< 50.7: the coarse levels allocated and bound (before recording)
    void recordMgBuild(VkCommandBuffer cmd, Volume& vol, WcPush push);   ///< 50.7: every level's coefficients (after classify)
    void recordMgPrecond(VkCommandBuffer cmd, Volume& vol, WcPush push); ///< 50.7: z = M r, one symmetric V-cycle
    void recordMgSolve(VkCommandBuffer cmd, Volume& vol, WcPush push);   ///< 50.7: s_mgIterations of MGPCG on A p = rhs (p starts at 0)
    void recordMgDot(VkCommandBuffer cmd, Volume& vol, WcPush push, int which, int slot);
    void scatterDenseForTest(Volume& vol, const std::vector<float>& dense, Buffer& to);
    void gatherDenseForTest(Volume& vol, const Buffer& from, std::vector<float>& dense);
    static inline float s_lineOmega = 1.0f;
    static constexpr int kLineMaxNy = 64;
    /// 27.23 W1d.1: the slots a growable volume starts with (~8 MB at 2-tall bricks)
    static constexpr size_t kInitialSlots = 510;
    static inline double s_tsMs[TsLabelCount] = {};
    static inline long s_tsCalls = 0;
    void setOmega(float w) { m_omega = w; }
    float omega() const { return m_omega; }

    Volume* createVolume(const WaterGrid& g, std::string* err, const BrickOptions& bricks = BrickOptions{});
    /// 39 (A2f, 39.3 item 5): the last createVolume's parts, ms - the buffers (create + allocate + bind, ~45 of them), the compute
    /// pipelines (read from disk, built, descriptors written), the zero fill (one submit, waited) and the dense residency (0 for sparse)
    struct CreateSplit { double buffersMs = 0.0, pipelinesMs = 0.0, fillMs = 0.0, residencyMs = 0.0; int pipelines = 0, pipelinesReused = 0; };
    const CreateSplit& lastCreateSplit() const { return m_lastCreateSplit; }
    /// 39.10: host-side work of an upload (host copies, the all-ground marking, scatterSlots) split over this many threads (1..16;
    /// 1 = the default). Each range writes its own slots, so the uploaded bytes are the same for any count.
    void setHostThreads(int n) { m_hostThreads = std::clamp(n, 1, 16); }
    int hostThreads() const { return m_hostThreads; }
    /// 39.8: the last upload's parts, ms - settle (the call in flight), host (max speed, host occupancy, solid tops), residency (which
    /// bricks: the need, ground, capacity, slots), clear (the unstored count, staging zeroed), scatter (scatterSlots), tables, and
    /// submit (the copies and fills recorded and waited); bricks = the bricks stored
    struct UploadSplit { double settleMs = 0.0, hostMs = 0.0, residencyMs = 0.0, clearMs = 0.0, scatterMs = 0.0, tablesMs = 0.0, submitMs = 0.0; long bricks = 0; };
    const UploadSplit& lastUploadSplit() const { return m_lastUploadSplit; }
    /// 39.8: the residency's parts, ms - need (the bricks the water needs), ground (all-ground bricks), grow (ensureCapacity), apply
    struct ResidencySplit { double needMs = 0.0, groundMs = 0.0, growMs = 0.0, applyMs = 0.0; };
    const ResidencySplit& lastResidencySplit() const { return m_lastResidencySplit; }
    /// L3 (41): the last pool grow's parts, ms - alloc (the new buffers created, allocated, bound; staging mapped and zeroed), copy
    /// (the zero fill and the old contents copied, one submit, waited), free (the old buffers destroyed), tables (the moved tables
    /// re-sent, waited), rebind (every pipeline's descriptors); bytes = the volume's device + host bytes after it
    struct GrowSplit { double allocMs = 0.0, copyMs = 0.0, freeMs = 0.0, tablesMs = 0.0, rebindMs = 0.0; unsigned long long bytesAfter = 0; long grows = 0; };
    const GrowSplit& lastGrowSplit() const { return m_lastGrowSplit; }
    /// L3 (41): the bytes a volume holds, device-local and host-visible (requested sizes; the driver rounds each up a little)
    struct VolumeBytes { unsigned long long device = 0, host = 0; size_t buffers = 0; };
    VolumeBytes volumeBytes(Volume& vol) const;

    /// L3 (41): destroy a volume but KEEP its buffers, still allocated, as a set for a later createVolume (BrickOptions::adoptKept).
    /// Returns the set's handle (> 0), or 0 when the volume cannot be kept (a particle volume, or not sparse and growable) - then it
    /// is destroyed as by destroyVolume. The device is idle on return (as destroyVolume), so no kept buffer is in use.
    int keepVolume(Volume* vol);
    /// 58.3 item 1: the cold patch path built over frames. A kept set for a volume of this spec built ahead of its create, a few
    /// buffers a call (host buffers left for the paced clear, pumpKeptClear); the create then adopts every buffer (allocates none).
    /// beginKeptAlloc returns a pending handle (0 = refused, err says why); stepKeptAlloc allocates until budgetMs is spent (at least
    /// one buffer) and returns the buffers left (0 = ready: the handle is a kept set; -1 = refused, the pending set given back)
    int beginKeptAlloc(const GridSpec& spec, const BrickOptions& opts, std::string* err);
    int stepKeptAlloc(int handle, double budgetMs, std::string* err);
    /// 58.3 item 1: one fill-volume pipeline built into the spares (a cold first create built all 24 in one frame, ~15 ms); returns
    /// the kernels still without a spare (0 = a create reuses every pipeline)
    int warmPipelineStep(std::string* err);
    /// L3 (41): a kept set's held device memory, bytes (0 if no such set)
    unsigned long long keptHeldBytes(int handle) const;
    size_t keptSlots(int handle) const;
    /// L3 (41): give a kept set up: queued, freed by pumpRelease a few buffers at a time
    void releaseKept(int handle);
    /// L3 (41): free queued buffers for up to `budgetMs` (at least one buffer when any is queued). `budgetMs` < 0 frees them all.
    /// Returns the buffers freed.
    size_t pumpRelease(double budgetMs);
    /// 58 item 1: clear the kept sets' host buffers for up to `budgetMs` (8 MB slices), so an adopting create clears only what is left
    /// (a patch's ~170 MB staging cleared at adoption was 8.6 ms of the splash frame). Returns the bytes cleared.
    size_t pumpKeptClear(double budgetMs);
    struct KeptStats { size_t sets = 0, queuedBuffers = 0; unsigned long long heldBytes = 0, queuedBytes = 0; long kept = 0, adopted = 0,
                       buffersAdopted = 0, buffersAllocated = 0, released = 0, freed = 0; double lastFreeMs = 0.0, maxFreeMs = 0.0; };
    KeptStats keptStats() const;
    /// L3 (41) TEST (the red control of the equality test): an adopted device buffer keeps its last life's contents (no zero fill)
    static inline bool s_keptSkipsClearForTest = false;
    /// Allocation only (no upload): refuses with the byte count when the device cannot hold it. Every volume is bricked (26.6).
    Volume* createVolume(const GridSpec& spec, std::string* err, const BrickOptions& bricks = BrickOptions{});
    /// paced (57.8): the buffers are queued for pumpRelease's per-frame budget instead of freed now (after the same device-idle wait,
    /// so no frame in flight still reads them) - 57.8 step 0 measured the frees at 19.5 ms of a 25 ms destroy, the idle wait 0.06 ms
    void destroyVolume(Volume* vol, bool paced = false);
    void upload(Volume& vol, const WaterGrid& g);                              ///< f, u, v, w, occ -> GPU (fenced)
    /// L4 (42): upload in two halves, for a wake paced over frames - the host work into staging (max speed, host occupancy,
    /// residency, clear, scatter, tables), then the copies and fills (one submit, waited). upload() is exactly the two in a row;
    /// nothing may touch the volume's staging between them.
    void uploadPrepare(Volume& vol, const WaterGrid& g, bool knownEmpty = false);   ///< 58.3 knownEmpty: no water, no velocity in g (not scanned)
    void uploadSubmit(Volume& vol, bool asynchronous = false);
    bool uploadSubmitReady(Volume& vol);   ///< false while an asynchronous upload is still queued; reclaims its command buffers on completion
    /// docs/WaterCore.md 20 (M1): the fields of the bodies in this volume for the next `frameSeconds` - s and
    /// the wake from WaterSolver::updateSolidFields, `fresh` its fresh-body marks. The rates (q and the
    /// walled-in / body-filled ledger marks) are computed on the device at the next step, from the GPU's own
    /// fill (wc_classify mode 1, the same rule as WaterSolver::computeSolidRates). All-zero inputs after a
    /// zero buffer upload nothing. Wakes the volume when anything is or was there.
    void setSolids(Volume& vol, const std::vector<float>& s, const std::vector<float>& wake, const std::vector<uint8_t>& fresh, float frameSeconds);
    /// 26.12: setSolids where only the inclusive grid-cell box [lo, hi] may have changed (WaterSolver::solidActiveBox): the host
    /// copy is updated there and only the stored bricks it touches are uploaded. The device's solid buffer ends identical to
    /// setSolids' (WaterCoreGpuParityTest.GpuBoxedSolidsEqualTheWhole).
    /// 44.5 TEST: the device's bodies' fields (s, q, wake, ledger) per dense cell, after the call in flight and any pending upload
    /// (absent bricks: 0) - what the step reads, to compare with the CPU's
    bool readSolidForTest(Volume& vol, std::vector<float>& dense);
    /// 44.5: `chLo`..`chHi` = the cells whose s, fresh or wake mark this call changed (WaterSolver::solidChangedBox) - with the fold
    /// only they are copied (the device ages the wake itself); `lo`..`hi` = every nonzero cell (host copy, wake, the any test)
    void setSolidsBox(Volume& vol, const std::vector<float>& s, const std::vector<float>& wake, const std::vector<uint8_t>& fresh, float frameSeconds,
                      const glm::ivec3& chLo, const glm::ivec3& chHi,
                      const glm::ivec3& lo, const glm::ivec3& hi);
    /// 26.19: the world changed under the water at `cells` (dense grid indices; `g` holds their new occupancy). Patched IN
    /// PLACE: the host copy, the all-ground flags of their bricks, the solid top of their columns, and the occupancy of the
    /// stored bricks among them on the device. Nothing else is touched - the water, faces, pressure and remainders keep their
    /// values; the next call's residency stores a dug ground brick (dry) or lets a filled one become ground. Wakes the volume.
    /// A volume never uploaded (no host copy yet) is left for its first upload.
    void updateOccupancy(Volume& vol, const WaterGrid& g, const std::vector<int>& cells);
    /// 66 L8: release record-derived floors only where the physical bed changed after seeding.
    void releaseSeedFloors(Volume& vol, const std::vector<int>& columns);
    /// Replace the volume's pumps/sinks (fenced); the projection's per-cell rate buffer is reset.
    bool setSources(Volume& vol, const std::vector<GpuSource>& sources, std::string* err);
    /// 26.26: give the water `momentum` (m^3 x m/s - density 1) inside a sphere at `pos` (world metres) - WaterSolver::addMomentum's
    /// rule, applied ON THE DEVICE at the start of the volume's next call (no read-back, no re-upload). Wakes the volume.
    void queueMomentum(Volume& vol, const glm::vec3& pos, float radius, const glm::vec3& momentum, float maxSpeed = 20.0f);
    /// 27.23 W1d.2: WaterSolver::addImpulse / addRadialImpulse ON THE DEVICE, applied at the start of the next call (world metres) - in
    /// place of the manager's whole-volume round trip (download, the CPU rule, upload: ~200 ms on a 46 x 28 m pond)
    void queueImpulse(Volume& vol, const glm::vec3& worldPos, float radius, const glm::vec3& deltaV);
    void queueRadialImpulse(Volume& vol, const glm::vec3& worldCentre, float reach, float speedAtCentre, float upBias, float maxSpeed);
    /// TEST ONLY (26.26 parity): apply the queued records now - only them, no substep - and wait.
    int applyQueuedMomentumForTest(Volume& vol);
    /// 54.2 (W5.2): the volume's prescribed-surface columns (replaces the list; their exchanges carried as given). Refused past
    /// kMaxBoundaries or for a particle volume. Wakes the volume (a boundary moves water).
    bool setBoundaries(Volume& vol, const std::vector<GpuBoundary>& b, std::string* err);
    void readBoundaries(Volume& vol, std::vector<GpuBoundary>& out) const;   ///< 54.2: exchanges as the last collected call left them
    /// 55.4 (W6.2a A4): the swell's clock for the volume's NEXT call - its tick k runs at t + k dt (the boundary kernel's param0); the
    /// clock then runs on by the call's ticks. No wait (unlike setBoundaries): the manager passes the renderer's waveTime each call.
    void setSwellTime(Volume& vol, double t) { vol.swellTime = t; }
    static constexpr int kMaxBoundaries = 8192;   ///< 54.2: a 56 m reach's ring at 1/8 m is 1,792 columns; >4x headroom
    void readSources(Volume& vol, std::vector<GpuSource>& out) const;         ///< placedTotal/pending as the last collected call left them (26.16: no submission)
    /// Phase F: the surface field as the last step() left it in the staging ring (no submission: a memcpy).
    /// `out` must hold columns * 16 floats (SurfaceColumn). Returns false when no step has run since the upload.
    /// `keep`: `out` already holds this volume's whole field (the caller's last read). With the partial wake (26.33) a call's surface
    /// covers only its awake columns; they are written over `out` and the rest kept - refused (false: the caller extracts the whole
    /// field) without `keep` or if a collected call's surface was never read (its columns would be lost).
    bool readSurface(const Volume& vol, float* out, bool keep = false) const;
    /// Rendering-only per-column activation levels. These are exact record levels, independent of
    /// the rough-bed surface reconstructed by the solver. A zero entry opts the column out.
    void setSurfaceRestTops(Volume& vol, const std::vector<float>& tops);
    void setSurfaceRestTopRect(Volume& vol, const Core::Water::WaterSurfaceField& field,
                               int x0, int z0, int x1, int z1);
    bool surfaceReady(const Volume& vol) const { return vol.surfaceValid; }
    /// 29 S4: the readable surface covers only the awake columns (a partial read keeps every other column - a recorded tile's marks too)
    /// Whether readSurface() preserved columns outside the last GPU collection.  Once the
    /// authoritative dense host surface exists, readSurface() replaces every output column
    /// even when that surface was patched by a partial collection; callers must therefore
    /// restore their recorded-column ownership marks after the read.
    bool surfacePartial(const Volume& vol) const { return !vol.hostSurfaceDenseValid && !vol.hostSurfCols.empty(); }
    /// 31 (M4, docs/WaterCore.md 31.2): where the windows go - the debris solver's buffers (GpuParticlePhysics::pressureWindowTargets).
    /// Unset (null) = no window is ever written (every wet body keeps the table law).
    void setPressureWindowTargets(uint32_t frameSlot, VkBuffer wins, VkDeviceSize winsBytes,
                                  VkBuffer data, VkDeviceSize dataBytes, VkBuffer of, VkDeviceSize ofBytes);
    void setPressureWindowTargets(VkBuffer wins, VkDeviceSize winsBytes, VkBuffer data, VkDeviceSize dataBytes,
                                  VkBuffer of, VkDeviceSize ofBytes) {
        setPressureWindowTargets(0, wins, winsBytes, data, dataBytes, of, ofBytes);
    }
    bool pressureWindowTargetsSet(uint32_t frameSlot) const {
        return m_pwWins[frameSlot % WaterFrameSync::kFrameSlots].buf != VK_NULL_HANDLE;
    }
    bool pressureWindowTargetsSet() const { return pressureWindowTargetsSet(m_frameSync.pressureWriteSlot()); }
    void beginGraphicsFrame(uint64_t completedGraphicsSerial, uint64_t nextGraphicsSerial) {
        m_frameSync.beginFrame(completedGraphicsSerial, nextGraphicsSerial);
    }
    uint32_t pressureWriteSlot() const { return m_frameSync.pressureWriteSlot(); }
    uint32_t pressureReadSlot() const { return m_frameSync.pressureReadSlot(); }
    uint32_t pressureReadTag() const { return m_frameSync.pressureReadTag(); }
    VkSemaphore waterTimelineSemaphore() const { return m_waterTimeline; }
    uint64_t graphicsWaitValue() const;
    /// The windows this volume's NEXT call writes (after its last substep): replaces the last frame's. Indices and data offsets are
    /// global across the volumes (the host assigns them inside the budgets of solver_shared.h).
    void setPressureWindows(Volume& vol, std::vector<PressureWindowReq> w) { vol.windows = std::move(w); }
    /// TEST (31): window targets owned here, host-visible (no debris solver in the test), and a window's header + map read back
    bool makePressureTargetsForTest(std::string* err);
    bool readPressureWindowForTest(uint32_t k, int32_t origin[4], int32_t dims[4], float meta[4], std::vector<float>& map) const;
    /// TEST (31): the RED control - every window's volume origin one column off in x (the map then is not the column it says)
    static inline bool s_pwShiftForTest = false;
    /// 29 S2: the collected call's motion (the rising columns' box in the volume's cells, their tops' range, the counts) - `take`
    /// consumes it (once per call); false when the device surface is off for this volume
    bool motionResult(Volume& vol, Volume::Motion& out, bool take) const {
        if (!s_gpuSurface || !vol.bricked || !vol.meshValid) return false;
        out = vol.motion; if (take) vol.motion.fresh = false; return true;
    }
    /// 29 S2: the collected call's lowest wet top (m; +inf = no water) and its field's water (m^3: the runs' heights x h^2) - what
    /// updateTall scanned the host's field for. False until the device surface has run.
    bool surfaceStats(const Volume& vol, float& minTop, double& waterM3) const {
        if (!vol.fieldStatsValid) return false;
        minTop = vol.fieldMinTop; waterM3 = vol.fieldWaterSum * static_cast<double>(vol.spec.h) * vol.spec.h; return true;
    }
    /// 29 S1: host writes into the device's surface field - the columns [x0, x1) x [z0, z1) of `field` (the volume's own lattice), sent
    /// in the next call's command buffer before its surface pass (a recorded tile's marks, a woken tile's seed)
    void queueSurfaceColumns(Volume& vol, const Core::Water::WaterSurfaceField& field, int x0, int z0, int x1, int z1);
    /// 58.2: the same for a whole rectangle, copied row by row into the upload buffer now (no per-column entries, no sort at the step).
    /// Only for a volume with nothing queued one by one (a patch's adopt, right after its create); otherwise it falls back to
    /// queueSurfaceColumns (the order of writes kept: later ones win)
    void queueSurfaceRows(Volume& vol, const Core::Water::WaterSurfaceField& field, int x0, int z0, int x1, int z1);
    /// 29 S1: the next call starts the device field from the dry template (an upload, the first call, the switch turned on) - the
    /// host's own writes (the recorded tiles' marks) must be queued again for it
    bool surfaceTemplatePending(const Volume& vol) const { return s_gpuSurface && vol.bricked && !vol.meshValid; }
    /// 29 S1: what the renderer draws a volume from (valid: the switch on and a mesh pass has run)
    struct SurfaceView { VkBuffer surf = VK_NULL_HANDLE, corners = VK_NULL_HANDLE, meta = VK_NULL_HANDLE, list = VK_NULL_HANDLE, args = VK_NULL_HANDLE;
                         VkDeviceSize surfBytes = 0, cornersBytes = 0, metaBytes = 0, listBytes = 0; glm::ivec3 origin{0}; int nx = 0, nz = 0; float h = 0.0f; uint64_t serial = 0; bool ok = false; };
    SurfaceView surfaceView(const Volume& vol) const;
    void setCompletedGraphicsSerial(uint64_t serial) { m_completedGraphicsSerial = serial; }
    void markSurfaceGraphicsUse(uint64_t serial);
    /// 29 S1 TEST ONLY: every quad of the device mesh expanded through wspQuad (what the vertex shader draws) - 4 vertices of 12 floats
    /// each (WaterSurfaceVertex) per quad; settles the volume first. False if the device surface is off for it.
    bool expandSurfaceForTest(Volume& vol, std::vector<float>& vertices);
    /// 27.15: the call the readable surface came from, and how many calls were submitted - a write applied now (a seed) shows in
    /// the surface of call callsSubmitted() + 1 and later
    uint64_t surfaceCallId(const Volume& vol) const { return vol.surfCallId; }
    uint64_t callsSubmitted(const Volume& vol) const { return vol.callsSubmitted; }
    /// 21 (droplets): births on/off for the next steps.
    void setDroplets(Volume& vol, bool on) { vol.dropletsOn = on; }
    /// 21: the last step's birth records (columns x 8 floats, see wc_column_ops mode 4): a memcpy of the staging copy.
    bool readBirths(Volume& vol, std::vector<float>& out) const;
    /// 26.30 step 3: the same births as the packed list (8 floats a column WITH births, its dense column index in slot 7 as
    /// uint bits) - readBirths spreads them over every column (2.3 MB zeroed and scanned a step on a 32 x 28 m pond, 0.44 ms).
    bool readBirthRecords(Volume& vol, std::vector<float>& out) const;
    void download(Volume& vol, WaterGrid& g) const;                            ///< f, u, v, w -> grid (fenced)
    /// 54.2 TEST: the sum of every cell's fill remainder (fLo, fill units) - the water the float store could not hold, which
    /// download() leaves out. The books of a long run on the GPU = the downloaded fills + this (x h^3).
    double sumFLoForTest(Volume& vol);
    void readPressure(Volume& vol, std::vector<float>& p) const;               ///< the last projection's pressure (fenced; tests)
    /// Diagnostics: a per-cell buffer by name ("f", "p", "liq", "rhs", "diag", "res", "occ") as floats (fenced).
    void readCells(Volume& vol, const char* which, std::vector<float>& out) const;

    /// Runs `ticks` ticks of `dt` in ONE submission. The CFL substep count is taken from the last
    /// known max speed plus the gravity this call can add (ticks x g x dt), so it is conservative
    /// rather than per-tick exact; rest bookkeeping advances by `ticks` when the final state is
    /// quiet (exact for realtime's one tick per call).
    GpuStepStats step(Volume& vol, const SolverParams& params, float dt, int ticks, int sweeps);
    /// 26.16: ASYNC - step() submits its call and returns the stats of the call before it (collected first); nothing waits on
    /// the GPU in the frame. The water is bit-identical to SYNC (the default); what the host reads lags one call
    /// (WaterCoreGpuParityTest.GpuAsyncEqualsSync). Turning it off finishes the call in flight.
    void setAsync(Volume& vol, bool on) { if (!on) settle(vol); vol.async = on; }
    /// Realtime scheduling probe: false only while an async call's fence has not signalled.
    /// This never waits and never mutates the volume; the manager uses it to retain a fixed
    /// tick for a later call instead of blocking the main thread on queue contention.
    bool readyForStep(const Volume& vol) const {
        return !vol.inFlight || vkGetFenceStatus(m_device, vol.callFence) == VK_SUCCESS;
    }
    /// 26.16: finish the call in flight, if any (wait on its fence, collect its results) - every host entry that touches the
    /// staging buffer or the device state does this first.
    void settle(Volume& vol) { if (vol.inFlight) finishCall(vol); }

private:
    bool createBuffer(Buffer& b, VkDeviceSize bytes, bool hostVisible, std::string* err, bool clearHost = true);   // clearHost false: [0, zeroed) cleared later (58.3)
    void destroyBuffer(Buffer& b);
    bool createPipelines(Volume& vol, std::string* err);
    uint32_t findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags props) const;
    void barrier(VkCommandBuffer cmd) const;
    void dispatchNoBarrier(VkCommandBuffer cmd, Vulkan::ComputePipeline& pipe, const WcPush& push, size_t threads, uint32_t local = 64) const;
    void dispatch(VkCommandBuffer cmd, Vulkan::ComputePipeline& pipe, const WcPush& push, size_t threads, uint32_t local = 64) const;
    void copy(VkCommandBuffer cmd, const Buffer& from, const Buffer& to, VkDeviceSize bytes, VkDeviceSize srcOff = 0, VkDeviceSize dstOff = 0) const;
    void recordSubstep(VkCommandBuffer cmd, Volume& vol, WcPush push, const SolverParams& params, int sweeps, bool quietBefore);
    void captureStagePoints(VkCommandBuffer cmd, Volume& vol, int stage);
    void recordExtrapolate(VkCommandBuffer cmd, Volume& vol, WcPush push);
    void beginStamp(VkCommandBuffer cmd, Volume& vol, int label) const; ///< sampled call log: observation at a stage's start
    void stamp(VkCommandBuffer cmd, Volume& vol, int label) const;   ///< 26.11 test hook (no-op unless the volume's pool is armed)
    void recordReductions(VkCommandBuffer cmd, Volume& vol, WcPush push);
    VkCommandBuffer beginCommands() const;
    void submitAndWait(VkCommandBuffer cmd) const;
    mutable VkCommandBuffer m_pendingCmd = VK_NULL_HANDLE;   ///< 58.3: deferred seed commands; the next submission sends them first
    void finishCall(Volume& vol);   ///< 26.16: wait on the call in flight and collect it (everything step did after its fence)
    // 26.6 P2a bricks (host side)
    long storageIndex(const Volume& vol, int x, int y, int z) const;   ///< -1 = absent / outside the brick box
    void fillPushBricks(const Volume& vol, WcPush& push) const;
    /// 27.23 W1d.1: the descriptor bindings of every kernel (createPipelines; again after a pool grows)
    void bindPipelines(Volume& vol);
    void bindSurfaceOutput(Volume& vol);
    /// 27.23 W1d.1: grow the slot pool to hold at least `slots` stored bricks (doubling): new device buffers, every stored slot copied
    /// across (slot numbers unchanged), the tables rewritten, the kernels rebound. Between calls only (settles first). False = no change.
    bool growPool(Volume& vol, size_t slots);
    /// 51.3b: the cells an upload writes - a bricked volume's addressed slots (slotsUsed), not its whole capacity
    static size_t uploadCells(const Volume& vol) { return vol.bricked ? std::min(vol.cells, static_cast<size_t>(std::max(vol.slotsUsed, 0)) * vol.bc) : vol.cells; }
    /// 27.23 W1d.1: grow before a residency that would need more slots than the pool has (upload, seed)
    void ensureCapacity(Volume& vol, const std::vector<char>& need);
    void updatePartialWake(Volume& vol, const SolverParams& params);   // 26.31: the columns' state from the last unit map + wakes
    int partitionSlots(VkCommandBuffer cmd, Volume& vol);              // 26.31 step 2: awake bricks into the low slots (returns moves)
    size_t liveCells(const Volume& vol) const { return vol.bricked ? static_cast<size_t>(vol.slotsUsed) * vol.bc : vol.cells; }
    size_t liveLattice(const Volume& vol, int L) const { return vol.bricked ? liveCells(vol) : (L == 0 ? vol.nu : (L == 1 ? vol.nv : vol.nw)); }
    size_t liveColumns(const Volume& vol) const { return vol.bricked ? static_cast<size_t>(vol.colCount) * 64 : vol.columns; }
    long columnStorage(const Volume& vol, int x, int z) const;          ///< storage index of a column's thread, -1 = none
    /// Residency: `need` (per map entry: 2 = holds water, 1 = within reach of it, 0 = not needed) -> slots. Bricks holding
    /// water are stored FIRST, then the halo; returns the new slots (to be zeroed and filled); counts refusals.
    std::vector<int> applyResidency(Volume& vol, const std::vector<char>& need);
    void markNeed(const Volume& vol, std::vector<char>& need, const glm::ivec3& brick, const int dist[6], int reach) const;
    void needFromDenseFill(const Volume& vol, const std::vector<float>& f, std::vector<char>& need, int reach) const;
    long haloShortAfterCall(const Volume& vol) const;   ///< from the staging water record: bricks within 4 cells of water not stored
    void writeTablesToStaging(Volume& vol) const;
    void scatterSlots(Volume& vol, const std::vector<int>& slots, const WaterGrid* g) const;   ///< staging <- grid / host copies
    void scatterSlotsPerCell(Volume& vol, const std::vector<int>& slots, const WaterGrid* g) const;   ///< 58.3: the reference (the walk before)
    /// 44.2 step 1(a): the pending bodies' box into staging and its copies into `cmd` (the call in flight settled); clears the pending
    void recordSolidUpload(VkCommandBuffer cmd, Volume& vol);
    /// the same in a call of its own (a step that returns without recording, or the sync control)
    void flushSolidUpload(Volume& vol);
    void applySolidWake(Volume& vol);   ///< the bodies' wake, after a settle's collect (as setSolidsBox did after its own settle)
    void recordSlotUploads(VkCommandBuffer cmd, Volume& vol, const std::vector<int>& slots, bool zero) const;
    void recordOccupancyUploads(VkCommandBuffer cmd, Volume& vol, std::vector<int> slots) const;
    /// Move the highest stored bricks into the lowest free slots when the addressed range has grown past the stored count
    /// (the dispatches walk every slot up to the highest used). Records the device copies; returns the bricks moved.
    int compactSlots(VkCommandBuffer cmd, Volume& vol);

    VkDevice         m_device = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical = VK_NULL_HANDLE;
    VkQueue          m_queue = VK_NULL_HANDLE;
    uint32_t         m_queueFamily = 0;
    uint32_t         m_graphicsQueueFamily = 0;
    VkSemaphore      m_graphicsTimeline = VK_NULL_HANDLE;   ///< borrowed from VulkanDevice
    VkSemaphore      m_waterTimeline = VK_NULL_HANDLE;      ///< owned; async water completion
    PFN_vkGetCalibratedTimestampsEXT m_getCalibratedTimestamps = nullptr; ///< optional direct queue-start measurement
    uint64_t         m_nextWaterValue = 0;
    WaterFrameSync   m_frameSync;
    uint64_t         m_completedGraphicsSerial = 0;
    VkCommandPool    m_pool = VK_NULL_HANDLE;
    VkFence          m_fence = VK_NULL_HANDLE;
    std::string      m_shaderDir;
    float            m_omega = 1.85f;   // measured: residual 0.14 at 40 sweeps on the 10 m column (1.6 at 1.7, 8.2 at 1.0); see GpuRbgsConvergenceScan
    std::vector<Volume*> m_volumes;
    CreateSplit m_lastCreateSplit;   // 39
    int m_hostThreads = 1;           // 39.10
    UploadSplit m_lastUploadSplit;   // 39.8
    ResidencySplit m_lastResidencySplit;   // 39.8
    GrowSplit m_lastGrowSplit;             // L3 (41)
    std::chrono::steady_clock::time_point m_upT[7];   // L4 (42): uploadPrepare's part times, for uploadSubmit's split
    struct KeptSet { std::vector<Buffer> bufs; size_t slots = 0; };
    std::map<int, KeptSet> m_kept;         // L3 (41): by handle
    struct PendingKept {
        KeptSet set;
        std::vector<std::pair<VkDeviceSize, bool>> todo;
        VkCommandBuffer clearCmd = VK_NULL_HANDLE;   ///< one device-clear batch submitted without a main-thread wait
        VkFence clearFence = VK_NULL_HANDLE;
    };
    std::map<int, PendingKept> m_keptPending;   // 58.3: kept sets being built ahead (beginKeptAlloc)
    struct BufSpec { Buffer* buf; VkDeviceSize bytes; bool host; };
    bool layoutVolume(Volume* vol, const GridSpec& spec, const BrickOptions& opts, std::string* err) const;
    std::vector<BufSpec> bufferSpecs(Volume* vol) const;
    int m_nextKept = 1;
    std::vector<Buffer> m_releaseQueue;    // L3 (41): released kept buffers, freed by pumpRelease
    KeptSet* m_adopting = nullptr;         // L3 (41): set by createVolume while it creates buffers; createBuffer takes from it
    std::vector<Buffer*> m_adoptedDevice;  // L3 (41): device buffers this create adopted (cleared by its zero fill)
    KeptStats m_keptStats;
    static std::vector<Buffer*> allBuffers(Volume& vol);   ///< every buffer a volume can own (destroyVolume frees these)
    /// 39 (A2f step 1d): a destroyed volume's compute pipelines, kept per kernel for the next volume (a wake built the same 22 from
    /// disk, ~8 ms). bindPipelines rewrites every binding of every kernel at each create, so a kept pipeline is the fresh one with
    /// its new volume's buffers. At most kPipeSpareSets per kernel (one set ~ 22 small pipeline objects); freed at shutdown.
    static constexpr size_t kPipeSpareSets = 2;
    std::array<std::vector<std::unique_ptr<Vulkan::ComputePipeline>>, 32> m_pipeSpare;
    long m_pipesReused = 0, m_pipesBuilt = 0;
    std::array<Buffer, WaterFrameSync::kFrameSlots> m_pwWins, m_pwData, m_pwOf;   // 31: not owned (the debris solver's); buf + bytes only
    Buffer m_pwTest[3];                   // 31 TEST: owned host-visible targets (makePressureTargetsForTest)
};

}}} // namespace Phyxel::Core::Water
