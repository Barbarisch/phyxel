#pragma once
// WaterCoreManager — the engine's owner of WaterCore active volumes (docs/WaterCore.md §5, §15.1).
//
// Phase B scope: volumes are created over a world box by debug routes, stepped explicitly by the
// harness (or every frame when realtime is on), read back by world position, and fed to the
// existing cell renderer at 1-voxel column resolution so Phase B has eyes without new rendering.
// Solids come from a three-state query on the canonical 1/8 m voxel lattice
// (Empty / Solid / Unknown); Unknown is a hold wall (§5.1).
#include "core/water/EdgeBlend.h"   // 58.11
#include "core/water/WaterCore.h"
#include "core/water/WaterLocality.h"   // 40 (L1): the viewer distances
#include "core/water/WaterLattice.h"
#include "core/water/WaterDisplaceGate.h"   // 44 (A10): who shoves the water
#include "core/water/WaterCoreGpu.h"   // Phase C backend (optional; CPU reference without it)
#include "core/water/WaterBodyTable.h"   // Phase D Tier A records
#include "core/water/SeaSwell.h"          // 55.4 W6.2a: the swell the shore band is driven by
#include "core/water/SeaDraw.h"           // 55.5 W6.2b: the swell drawn on the record's sea
#include "core/water/WaterSurfaceMesh.h"   // Phase F surface field
#include "core/water/WaterGpuSurfaceDraw.h" // 29 S1: the surface drawn from the device
#include "core/water/WaterDroplets.h"      // 21: the droplet crown
#include "core/water/RippleLayer.h"        // 22: ripples
#include "core/water/RippleGpu.h"          // 25.34: the ripple step on the GPU
#include "core/water/WaterSkin.h"          // 51.4 S3: the far skin
#include "core/water/RiverReach.h"         // 54.2 W5.2: the reach's edge columns
#include "core/water/ShoreReach.h"         // 55.4 W6.2a: the shore band's follow search
#include <unordered_map>
#include <future>
#include <map>
#include <set>
#include <glm/glm.hpp>
#include <array>
#include <climits>
#include <functional>
#include <limits>
#include <memory>
#include <string>
#include <vector>

namespace Phyxel {
namespace Core {
namespace Water {

/// 0 = Empty (known air), 1 = Solid, 2 = Unknown — mirrors Graphics::OccupancyState.
using WaterVoxelStateQuery = std::function<int(const glm::ivec3& worldVoxel8)>;
using MicroStateQuery = WaterVoxelStateQuery;  // temporary source compatibility for older test helpers
/// 51.3: one 1 m world column block at once - 0 every 1/8 m voxel empty, 1 every one solid,
/// 2 every one unknown (its chunk not resident), 3 mixed (ask the 1/8 m query cell by cell).
/// Optional: without it every cell is asked alone.
using CubeStateQuery = std::function<int(const glm::ivec3& worldCube)>;
/// The occupancy pool's pack revision (any monotonic counter that changes when solids change).
using SolidsRevisionQuery = std::function<uint64_t()>;
/// 26.19: an inclusive box of WORLD voxels (cubes) whose solids may have changed.
struct SolidsChangeBox { glm::ivec3 lo, hi; };
/// 26.19: the boxes changed after revision `since` (appended to `out`), or false = "assume everything changed" (the occupancy
/// pool's VoxelLightOccupancyGpu::changesSince).
using SolidsChangesQuery = std::function<bool(uint64_t since, std::vector<SolidsChangeBox>& out)>;

struct AvRecord {
    int id = 0;
    glm::ivec3 minVoxel{0}, maxVoxel{0};   ///< world voxel box, inclusive
    float cellSize = 1.0f;
    std::string transport;                 ///< the solver's CURRENT transport ("eulerian"; WaterCore.md 58.13 removed "flip")
    std::string backend = "cpu";          ///< Phase C: "cpu" (the reference) or "gpu" (WaterCoreGpu, parity-gated)
    float rbgsResidual = 0.0f;             ///< GPU backend: max |A p - b| after the last substep's sweeps (0 on the CPU)
    int   gpuSweeps = 0;
    double gpuMs = 0.0;                    ///< wall time of the last GPU step call (all its ticks)
    double gpuDeviceMs = 0.0;              ///< 26.15: of it, the GPU's own time (timestamps round the main submission)
    bool partialWake = false;              ///< 26.31: quiet brick columns freeze (GPU, sparse)
    float tallBandM = 0.0f;                ///< 27.22: the fine band over the tall cells (m); 0 = all fine
    bool tallActive = false;               ///< 27.22: tall cells in use now
    float tallFloorY = 0.0f;               ///< 27.22: the floor (world Y, m) - the top of the tall layer
    float tallRestY = 0.0f;                ///< 27.22: the rest level the floor was taken from (world Y, m)
    int tallColumns = 0;                   ///< 27.22: columns with a tall cell
    long tallRegrids = 0;                  ///< 27.22: collapses + expands
    long tallExpandHeld = 0;               ///< 49 item 4: expand bricks the pool could not store (invariant 0)
    std::string tallReason;                ///< 27.22: why the floor is where it is, or why there are no tall cells
    long tallOffs = 0;                     ///< 27.22d: times the rules turned the tall cells off
    long writesInPlace = 0, writesRoundTrip = 0;   ///< 27.23 W1d.2: impulses / blasts applied on the device vs through the CPU mirror
    std::string tallLastOff;               ///< 27.22d: the last reason they did
    bool recordTiles = false;              ///< §27 W1b: frozen 8 m tiles sleep into the record (and wake from it)
    double recordedM3 = 0.0;               ///< §27 W1b: this volume's water now in the record (m^3, the spans' unit)
    int recordedTiles = 0;                 ///< §27 W1b: tiles in the record now
    long tilesRecorded = 0, tilesWoken = 0;   ///< §27 W1b: since creation
    long gpuWakeAll = 0;                   ///< whole-volume wakes of the GPU volume since creation (diagnostic)
    float recordSpreadMmMax = 0.0f;        ///< §27 W1b: the largest sub-column surface spread inside a 1 m column a tile recorded with (mm)
    float recordJumpMmMax = 0.0f;          ///< §27 W1b: the largest jump a wake will make (woken surface vs the surface it had, mm)
    int tilesHeldByNeighbours = 0;         ///< §50 W1g.1: tiles frozen long enough that wait for an awake neighbour (the last step)
    long tilesWokenByWrite = 0;            ///< §27 W1b: of the wakes, by a write (push, placed water, momentum, a body, a droplet) - the rest by moving water's margin
    double lastRecordMs = 0.0, lastWakeMs = 0.0, seedUnplacedM3 = 0.0;   ///< §27 W1b: the last tile record / wake (ms); seeded water the capacity refused
    int awakeColumns = 0, frozenColumns = 0, movingColumns = 0;   ///< 26.31: the last call's (WaterCoreGpu GpuStepStats)
    long levelExchangeFaces = 0; double levelExchangeFill = 0.0; float levelExchangeMax = 0.0f;   ///< 66: booked faces / fill units / largest per-subcolumn delta
    int seedFloorColumns = 0;            ///< 66 L8: live fine columns retaining their stored-run floor
    bool isPatch = false; glm::ivec3 patchParentLo{0}, patchParentHi{0};   ///< 51 S2: a patch of a slept pond (its parent box)
    bool isReach = false;                  ///< 54.2 W5.2: a simulated river reach (fed and drained at its edges from the record)
    int boundaryColumns = 0;               ///< 54.2: prescribed-surface columns
    int boundaryInflow = 0;                ///< 54.2: of them, inflow edges (level + velocity); the rest level only
    double boundaryExchange = 0.0;         ///< 54.2: m^3 the boundaries put in (+) / took out (-) since the volume was made
    int settlingColumns = 0;   ///< 50.6f: the last call's settling (damped) columns
    double carryBodyM3 = 0.0, carryRateM3 = 0.0, carryFlowM3 = 0.0, carryParkedM3 = 0.0;   ///< 26.32: the over-full carry since creation (m^3): made in a body's cells without / with a displacement rate, made elsewhere, parked at a ceiling
    int stepSlots = 0, partitionMoves = 0;                        ///< 26.31 step 2: slots the step dispatched (0 = all); bricks moved
    double gpuHostMs = 0.0;                ///< 26.15: of it, the host's residency work before recording
    double gpuWaitMs = 0.0;                ///< 26.15: of it, submission + fence wait (device time + queue contention + overhead)
    int gpuTicks = 0;                      ///< 26.15: ticks the last call stepped
    bool gpuAsync = false;                 ///< 26.16: the call is collected next frame (realtime) - the gpu_* numbers are the previous call's
    long gpuPoolGrows = 0;                 ///< 27.23 W1d.1: times the GPU slot pool grew (it starts small and follows the water)
    int gpuReduceSlots = 0;                ///< 27.23 W1e: brick slots the last call's rest reductions ran over
    bool gpuReduceCached = false;          ///< 27.23 W1e: ... the frozen columns' sums kept on the device (only the awake bricks reduced)
    int gpuDispatches = 0, gpuBarriers = 0;   ///< 28: the last GPU call's compute dispatches and barriers (all substeps)
    int gpuBricks = 0;                     ///< 26.12: bricks the GPU volume steps (stored: water + its halo); 0 = not on the GPU
    int gpuBrickCapacity = 0;              ///< 26.12: bricks it could store (the whole box)
    int gpuBrickHeight = 0;                ///< 26.17: cells per brick along y (bricks are 8 x h x 8); 0 = not on the GPU
    int gpuGroundBricks = 0;               ///< 26.18: halo bricks read as ground (all Solid at the last re-read), not stepped
    double gpuUploadMs = 0.0;              ///< 26.18: the last re-read after a world change (download + occupancy + upload), ms
    int gpuUploads = 0;                    ///< 26.18: re-reads since the volume was made
    double occRefreshMs = 0.0;             ///< 26.18: the last re-sample of the box's occupancy from the world, ms
    long occFullRefreshes = 0;             ///< 26.19: whole-box re-reads since the volume was made (creation is one)
    long occLocalRefreshes = 0;            ///< 26.19: re-reads of only the changed cubes' cells
    long occCellsResampled = 0;            ///< 26.19: cells the last re-read sampled
    long occCellsChanged = 0;              ///< 26.19: of them, cells whose occupancy changed
    double gpuPatchMs = 0.0;               ///< 26.19: the last in-place GPU occupancy patch, ms (0 = none needed)
    int gpuPatches = 0;                    ///< 26.19: in-place patches since the volume was made
    double surfaceAgeMs = -1.0;            ///< Phase F: age of the surface field the renderer last read (ms since the step that produced it; -1 = never)
    size_t cells = 0;
    bool asleep = false;
    double mass = 0.0;                     ///< m^3
    double kineticEnergy = 0.0;
    float maxDeltaF = 0.0f;                 ///< GPU: largest per-cell fill change in the last collected call
    int lastSubsteps = 0;
    int lastPcgIterations = 0;
    double lastPcgResidual = 0.0;
    int quietTicks = 0;
    double sourceUnplaced = 0.0;
    double residueDropped = 0.0;           ///< m^3 dropped by the residue sweep over the volume's life
    double sourcePlaced = 0.0;             ///< m^3 all sources actually added (negative = removed) over the volume's life
    int    sourceCount = 0;
    double sourceIn = 0.0;                 ///< 26.13: m^3 the pumps put in (placed)
    double outfallOut = 0.0;               ///< 26.13: m^3 the outfalls took (positive)
    int    outfalls = 0;                   ///< 26.13
    float  manningN = 0.0f;                ///< 26.13: the bed roughness (0 = pond friction)
    bool   autoSleep = true;               ///< Phase D: in realtime the volume writes back and frees itself when it sleeps
    double seededMass = 0.0;               ///< Phase D: m^3 the volume was seeded with from spans (0 = placed by hand)
};

/// Phase D (docs/WaterCore.md 16.2): the record of a write-back.
struct WriteBackRecord {
    bool ok = false; std::string error;
    int  id = 0;
    long columns = 0, runs = 0, heldColumns = 0, unwrittenColumns = 0, chunksTouched = 0;
    double massWritten = 0.0, massSeeded = 0.0, heldMass = 0.0;
    double thinDropped = 0.0;   ///< m^3 of sub-millimetre-only columns not stored (residue, counted: only when the box holds no run at all)
    double filmJoined = 0.0;    ///< m^3 of sub-millimetre-only columns folded into the nearest column with a run (A11, 44.8)
    long   filmColumns = 0;     ///< columns that held only film
    float  filmJoinMaxM = 0.0f; ///< the farthest a film travelled to its column, m
    double massStored = 0.0;   ///< sum of the written runs' depths as the chunks STORE them (float32 tops) - the body record's unit, so A.mass = sum of B exactly; differs from massWritten by float rounding (~2e-6 per column at Y 17)
    float surfaceVsMassMm = 0.0f, spreadMm = 0.0f;
    bool forced = false;
    int bodyId = 0;
};

struct ProbeResult {
    bool inVolume = false;
    int avId = -1;
    float fill = 0.0f;
    glm::vec3 velocity{0.0f};
    float surfaceY = 0.0f;                 ///< NaN when the column is dry
    double pressure = 0.0;
    int occupancy = 0;                     ///< Occ of the cell (0 air, 1 solid, 2 unknown)
    float solidFraction = 0.0f;            ///< 20: the moving-solid fraction s of the cell (0 = no body)
};

struct ColumnSample {
    int x = 0, z = 0;
    bool inVolume = false;
    float surfaceY = 0.0f;                 ///< NaN when dry
    double mass = 0.0;                     ///< m^3 in this 1x1 world column
};

/// Phase D: the application's chunk I/O. The writer receives world-column runs (held columns
/// carry `held = true` and must be skipped), replaces the spans intersecting [yLo, yHi) in
/// RESIDENT chunks, marks them dirty, and reports how many non-held columns it could not write
/// (a non-resident chunk) and how many chunks it touched. The reader returns the stored runs of
/// the box's columns clipped to [yLo, yHi) from resident chunks.
using SpanWriter = std::function<void(const std::vector<ColumnRuns>& runs, float yLo, float yHi, long* unwritten, long* chunksTouched)>;
using SpanReader = std::function<void(const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, std::vector<ColumnRuns>& out)>;
using RecordAvailableQuery = std::function<bool()>;
using BakeBodyQuery = std::function<int(int x, int z)>;   ///< bake body id of a world column, -1 = none

class WaterCoreManager {
public:
    explicit WaterCoreManager(WaterVoxelStateQuery state, SolidsRevisionQuery revision = nullptr);
    /// 26.19: where solids changed between revisions. Without it (or when it answers false) every change re-reads the whole box.
    void setSolidsChangesQuery(SolidsChangesQuery q) { m_changes = std::move(q); }
    /// 26.19 TEST ONLY: ignore the change list (every change re-reads the whole box), so the two can be compared.
    static inline bool s_forceFullRefreshForTest = false;
    /// 39 (A2f step 1b): the state query may be called from several threads at once (it only reads, and nothing changes what it
    /// reads while a refresh runs) - a whole-box occupancy read is then split over `threads` workers (0 = the hardware's count
    /// less two, 1..8; clamped 1..16). Off (the default, one thread): a query that is not safe to share is never shared. The result is
    /// the same cell for cell either way: each cell is read on its own and written to its own slot (WaterWakeSame pins it).
    void setStateQueryThreadSafe(bool on, int threads = 0);
    /// 51.3: the cube-at-once query. A 1/8 m volume asks once per uniform metre cube instead of 512
    /// times (a patch's 3.5 M cells: 61 ms of its ~120 ms wake in a test world, measured; far more against the real pool). Must agree
    /// with the 1/8 m query everywhere - pinned by WaterCubeOccupancy.TheCubeReadEqualsTheMicroRead.
    void setCubeStateQuery(CubeStateQuery q) { m_cubeState = std::move(q); }
    static inline bool s_cubeOccupancyOffForTest = false;   ///< TEST: every cell asked alone (the equality test's reference)
    int occupancyThreads() const { return m_occThreads; }

    /// Create a volume over an inclusive metre box. Production `cellSize` is 1/8 m;
    /// legacy power-of-three sizes remain accepted for saved-data migration and reference tests.
    /// Refuses (returns 0, fills `err`) when the cell count would exceed `maxCells`.
    int create(const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, float cellSize,
               const std::string& transport, std::string* err, const std::string& backend = "auto" /* auto: gpu for fills when ready, else cpu */, int gpuSweeps = 0 /* <= 0: auto, 1.5 x the longest dimension */,
               int brickHeight = 0 /* 26.17: GPU brick height 2 / 4 / 8; 0 = WaterCoreGpu::s_brickHeight */,
               int groundBricks = -1 /* 26.18: 1 / 0; -1 = WaterCoreGpu::s_groundBricks */);
    /// Phase C: give the manager a device; GPU volumes are refused until this succeeds (loudly).
    bool initGpu(VkDevice device, VkPhysicalDevice physical, VkQueue queue, uint32_t queueFamily, const std::string& shaderDir, std::string* err);
    bool initGpuAsync(VkDevice device, VkPhysicalDevice physical,
                      VkQueue waterQueue, uint32_t waterQueueFamily,
                      VkQueue graphicsQueue, uint32_t graphicsQueueFamily, VkSemaphore graphicsTimeline,
                      const std::string& shaderDir, std::string* err);
    bool gpuReady() const { return m_gpu && m_gpu->ready(); }
    static constexpr int kGpuSweeps = 40;   ///< default red-black SOR sweeps per projection (15.12: omega 1.85; 26.35: 40 -> 20; 50.6g: 20 -> 40, the owner's calls) - create() sets every volume's own count
    static constexpr int kGpuSweepsMin = 8, kGpuSweepsMax = 160;   ///< fewer never converges a 26 m basin; more is the whole dispatch budget (15.11)
    /// 26.23: the AUTOMATIC count's ceiling (an explicit `sweeps` may still ask for up to kGpuSweepsMax). Measured one-step velocity
    /// error vs a 640-sweep solve: free-surface water is within 0.4 % at 40 whatever the box's length (12-540 cells) - the surface
    /// pins the pressure along the top - and water pressed under a solid lid does not converge at 160 either (14-80 % off).
    /// 1.5 x longest up to 160 cost the dam & pond bench 3.17 ms where 40 gave the same answer at 1.73 ms.
    /// 26.35: 40 -> 20, the owner's call 2026-10-19 (the creek clips side by side: "i honestly cant tell the difference"). Measured
    /// the same as 40 within run noise: waves 1-8 m from a push, volume and level at rest (1 m and 3 m deep), the creek's depth and
    /// speed; 10 is broken (a false wave six times the real one at 4 m). Saves ~0.35 ms a call on the creek, ~0.9 on a full pond.
    /// 50.6g: 20 -> 40, the owner's call 2026-11-02 ("Yes, 40"). 26.35 measured waves and rest; it did not measure SETTLING - at 20 the
    /// solve leaves a disturbed pond enough divergence to keep itself moving (the transport makes mist, compaction and carry-up clean
    /// it, the surface pressure re-drives it): the 4 m pond never quiet (the CPU reference quiet by 22 s), the 60 m lake awake as a
    /// whole to ~46 s after a visible push (40: ~26 s); +~20 % a call while the water moves, nothing at rest (frozen columns cost 0).
    static constexpr int kGpuSweepsAutoMax = 40;
    /// The RAW free: the volume and its cells go, the record is not touched. Internal (sleep's last step) and the red control of
    /// remove(): on a volume with recorded tiles it keeps the recorded water and deletes the rest (27.25: 256 m^3, two tiles).
    bool destroy(int id);
    /// 27.25 removing a volume never creates or deletes water by accident. keep (discard = false): the cells are written back to the
    /// record (a forced sleep: the recorded tiles are already there) - the world holds exactly the water it held. discard: every
    /// drop in the box goes - the cells AND the record's water in the box (the spans cleared, the bodies debited), counted. Without
    /// a span writer (no record) both free the volume and report its water as discarded.
    struct RemoveResult { bool ok = false; double keptM3 = 0.0, discardedM3 = 0.0, heldM3 = 0.0; long unwrittenColumns = 0; std::string error; };
    RemoveResult remove(int id, bool discard);
    // ── Phase D (16.2): rest, write-back, wake ────────────────────────────────────────────
    void setSpanIo(SpanWriter writer, SpanReader reader) { m_spanWriter = std::move(writer); m_spanReader = std::move(reader); }
    /// Optional cheap world-level predicate for recorded water. When installed and false, the
    /// record surface path skips probing every nearby tile. Omitting it preserves the legacy
    /// reader-driven discovery used by standalone WaterCore tests and non-switched worlds.
    void setRecordAvailableQuery(RecordAvailableQuery query) { m_recordAvailable = std::move(query); }
    void setBakeBodyQuery(BakeBodyQuery q) { m_bakeBodyAt = std::move(q); }
    /// G3: the look of the body owning a world column (generation body, else av pond; unset = derived).
    WaterLook lookAt(int x, int z, float topY = std::numeric_limits<float>::quiet_NaN()) const { return m_bodies.lookAt(x, z, m_bakeBodyAt, topY); }
    int bodyAt(int x, int z, float topY = std::numeric_limits<float>::quiet_NaN()) const { return m_bodies.bodyAt(x, z, m_bakeBodyAt, topY); }
    WaterBodyTable& bodies() { return m_bodies; }
    const WaterBodyTable& bodies() const { return m_bodies; }
    /// Phase D2: rule 3 - a solid displaced `m3` of span water in column (x, z); debit its body.
    void displaceAt(int x, int z, double m3) { m_bodies.displace(x, z, m3, m_bakeBodyAt); }
    /// Phase D2: does a live volume own column (x, z) at height y (then IT applies the edit)?
    bool volumeOwns(int x, int y, int z) const { for (const auto& b : m_boxes) if (x >= b.first.x && x <= b.second.x && y >= b.first.y && y <= b.second.y && z >= b.first.z && z <= b.second.z) return true; return false; }
    /// Write the volume back to spans + body records and destroy it. Refuses an awake volume
    /// unless `force` (then the record says so), and refuses - keeping the volume - when any
    /// column could not be written (Unknown occupancy or a non-resident chunk) unless `force`.
    WriteBackRecord sleep(int id, bool force);
    /// Fill the volume from the chunk spans of its box (replace); returns m^3 seeded, < 0 without a reader.
    double seedFromSpans(int id);
    /// 54.2 (W5.2): the record's current at a world column (the Application installs W5.1's recordCurrentAt; the manager does not
    /// know the generator). Without it no reach is made.
    void setRecordCurrent(RecordCurrentFn f) { m_recordCurrent = std::move(f); }
    struct RiverReachResult {
        int id = 0; glm::ivec3 lo{0}, hi{0};
        int columns = 0, inflow = 0, levelOnly = 0;   ///< ring columns given a boundary, of them inflow / level-only
        double qIn = 0.0, qOut = 0.0;                 ///< the record's discharge across the ring (m^3/s)
        double seeded = 0.0;                          ///< m^3 seeded from the record
        double createMs = 0.0;                        ///< the whole make (create + seed + boundaries), ms
        std::string error;
    };
    /// 54.2 (W5.2): a simulated REACH round world (x, z): a box of 8 m record tiles (k = clamp(floor(halfM / 8), 1, 3) tiles each
    /// side of the centre's tile: 24 / 40 / 56 m), its height from the record read round `yHint` (the lowest bed - 1 to the highest
    /// surface + 3: room for a dam's rise), at 1/8 m, seeded from the record, Manning n 0.035 at the bed, no partial wake, no tall
    /// cells, no recording, never auto-sleeps; every ring column the record holds water in becomes a boundary at the record's
    /// level - inflow edges with the record's current, the rest level only (A1). Refused (error, nothing made) without the span
    /// reader or the current, with no recorded water in the box, or while any chunk under it is not resident (A3: the record
    /// would read dry there).
    RiverReachResult makeRiverReach(const glm::vec2& centre, float halfM, float yHint, const std::string& backend = "auto");
    /// 54.3 (W5.2b): a reach FOLLOWS the viewer along a river - the plan's "flowing water near the player is simulated". Each check
    /// (every checkS): the nearest river column within radiusM of the viewer (nearestRiverPoint: a record column with water and a
    /// non-zero record current, on a 2 m world lattice); a follow reach whose box shrunk by marginM holds that point stays; else it
    /// is released (written back, no slept box) and a reach of halfM made centred on the point. No river point and the viewer more
    /// than radiusM + kFollowLeaveM beyond the reach's box: released. A refused make (live water there, a chunk not resident) is
    /// retried after kFollowRetryS. One follow reach at a time; a reach made through the API is not the follow's (overlap refuses).
    struct RiverFollow { bool on = true; float radiusM = 24.0f, halfM = 20.0f, marginM = 8.0f, checkS = 0.5f; };
    struct RiverFollowState {
        int id = 0; glm::ivec3 lo{0}, hi{0};
        int makes = 0, releases = 0, refusals = 0;
        std::string lastError;
        double lastMakeMs = 0.0, maxMakeMs = 0.0;
        double exchangedM3 = 0.0, residueM3 = 0.0, thinDroppedM3 = 0.0;   ///< the released reaches' edge exchange, dropped residue and write-back residue, summed (the books)
        double lastCheckS = -1e30, nextTryS = -1e30;
        bool pointFound = false; glm::ivec2 point{0};
    };
    static constexpr float kFollowLeaveM = 16.0f;   ///< hysteresis: a reach is released this far past the radius, not at it
    static constexpr double kFollowRetryS = 2.0;
    void setRiverFollow(const RiverFollow& f) { m_follow = f; }
    const RiverFollow& riverFollow() const { return m_follow; }
    const RiverFollowState& riverFollowState() const { return m_followState; }
    /// Call once a frame with the viewer (world m) and a clock (s): throttled to m_follow.checkS inside.
    void followRiver(const glm::vec3& viewer, double nowS);
    /// 55.4 (W6.2a): the SHORE BAND near the player - a simulated box where the sea meets the land, driven by the swell all round
    /// its sea edge. makeShoreBand: makeRiverReach's box rule with one tile each side (a 24 m box: its 1 m drive strip's 7,452
    /// columns fit kMaxBoundaries), centred on the tile `landwardM` beyond `centre` along `landward` (the swash runs up the beach);
    /// GPU only; seeded from the record at rest; Manning n kShoreBedManning; every grid column of the box's outer 1 m strip whose
    /// record water is the SEA (bodyAt -> class "ocean") becomes a swell column (A2: 1 m, inflow-only - the sea's mean level held
    /// within 1 cm); a ring column of other water (a lake at the edge) holds its level. Refusals: makeRiverReach's.
    struct ShoreBandResult {
        int id = 0; glm::ivec3 lo{0}, hi{0};
        int swellColumns = 0, levelColumns = 0, seaColumns = 0, dryColumns = 0;
        double seeded = 0.0, createMs = 0.0;
        std::string error;
    };
    ShoreBandResult makeShoreBand(const glm::vec2& centre, const glm::vec2& landward, float yHint);
    static constexpr float kShoreBedManning = 0.025f;   ///< sand (step 0's rig, 55.3)
    static constexpr int kShoreStripCells = kWaterCellsPerMeter; ///< A2 (55.4): the one-metre drive strip
    /// The follow (followRiver's rules): the nearest shore point within radiusM (nearestShorePoint: a sea column with a dry column
    /// within 4 m, 2 m lattice); kept while the point stays marginM inside the band's box; released past radiusM + kFollowLeaveM.
    /// ON by default (pinned: ShoreFollowIsOnByDefault) - it does nothing in a world with no ocean body. Release = the SEA RULE
    /// (A3, see releaseShoreBand): the sea's columns and the swash-wet dry ones at EXACTLY the still level, the rest as any patch;
    /// the water that takes is counted (returnedM3: + taken back to the sea).
    struct ShoreFollow { bool on = true; float radiusM = 24.0f, landwardM = 4.0f, marginM = 6.0f, checkS = 0.5f; };   // landward 4 m (L4): the box is tile-aligned, so the waterline lands 4-12 m inside its seaward edge (8 m: 0-8, 1 m of sea at Coast x 174)
    struct ShoreFollowState {
        int id = 0; glm::ivec3 lo{0}, hi{0};
        int makes = 0, releases = 0, refusals = 0, swellColumns = 0;
        std::string lastError;
        double lastMakeMs = 0.0, maxMakeMs = 0.0;
        double exchangedM3 = 0.0, residueM3 = 0.0, thinDroppedM3 = 0.0, returnedM3 = 0.0;   ///< the books (released bands, summed)
        double lastCheckS = -1e30, nextTryS = -1e30;
        bool pointFound = false, seaPresent = false; glm::ivec2 point{0};
        /// L4: the last release's cost, ms - the download (settles the call in flight), the sea rule's pass, the write-back (sleep)
        double releaseSyncMs = 0.0, releaseRuleMs = 0.0, releaseWriteMs = 0.0, maxReleaseMs = 0.0;
    };
    void setShoreFollow(const ShoreFollow& f) { m_shoreFollow = f; }
    const ShoreFollow& shoreFollow() const { return m_shoreFollow; }
    const ShoreFollowState& shoreFollowState() const { return m_shoreState; }
    void followShore(const glm::vec3& viewer, double nowS);
    /// 55.4: the swell the band's sea edge is driven by (the renderer's water_waves) and its clock (the renderer's waveTime, s) -
    /// the clock is handed to the band's next GPU call (A4: the call runs about one frame behind the draw)
    void setSeaSwell(const SeaSwellParams& p) { m_seaSwell = p; }
    const SeaSwellParams& seaSwell() const { return m_seaSwell; }
    void setSeaSwellTime(double t) { m_seaSwellTime = t; m_seaSwellTimeSet = true; }
    double seaSwellTime() const { return m_seaSwellTime; }   ///< 58.11 probe: the clock the band and the drawn sea share
    /// 55.4 (L4 found): WHICH water is the sea - `at` gives the sea's level for a world column (false: no sea there); record water
    /// whose top is within 5 cm of it is the sea (the app: generation's rule - water at the bake's sea level is the ocean). The body
    /// table only learns generation bodies when a write-back credits them (as "lake"), so on a live world it never named the sea.
    /// `anywhere`: the bake has an ocean body at all (the follow does nothing without one).
    /// Without a query the table's class "ocean" decides (the tests' FakeRecord rigs).
    using SeaLevelQuery = std::function<bool(int x, int z, float& level)>;
    void setSeaQuery(SeaLevelQuery at, std::function<bool()> anywhere) { m_seaAt = std::move(at); m_seaAnywhere = std::move(anywhere); }
    /// 55.5 (W6.2b): the sea's still depth per voxel column over [lo, hi] (x, z) plus the halo D needs (kSeaDrawHaloVoxels), read
    /// from the record between lo.y and hi.y: a column is the sea's by isSeaColumn; its depth the top run's top - bottom. One function
    /// for the record's tiles (their corners) and the band's ring (its swell columns' depth), so the two meet on the same number
    SeaDepthGrid seaDepthGridFor(const glm::ivec3& lo, const glm::ivec3& hi) const;
    /// 55.5 TEST ONLY: the red control - the grid read without its halo (a tile's edge corners then depend on the tile)
    static inline bool s_seaDrawNoHaloForTest = false;
    /// 55.5 TEST ONLY: the red state - record tiles drop a live volume's columns (their mesher walls the box) and carry no sea depth
    static inline bool s_seaDrawOffForTest = false;
    /// §56 TEST ONLY: the red state - a write by the core re-reads every far-skin summary in reach (the rule before the sweep)
    static inline bool s_skinAllStaleForTest = false;
    /// 54.4 (W5.3): ONE ripple layer over the RIVER near the viewer - the record's river and any reach over it alike, so the ripples
    /// do not stop at a reach's edge and are not remade at every swap (the owner on w52b_clip: "it takes a while for the ripples to
    /// show up as the camera moves. and the line between ripples and not is very obvious"). Its window follows the viewer (the reach
    /// rule's side, rippleWindowSide(rippleM), on the 4 m lattice); its cells: a reach volume's surface where one holds the column
    /// (the awake volume wins), else the record (riverRippleFromRecord); its forcing: the bed shear of the water's current
    /// (bedShearRippleImpulse - the volume's formula) within rippleM of the viewer. Alive while river water (a non-zero record
    /// current, or a reach) lies in the window. A reach takes no layer of its own while this is on; ponds keep theirs. Appearance
    /// only: it moves no water. ON by default (WaterRippleTest pins it).
    struct RiverRipple { bool on = true; };
    struct RiverRippleStats {
        bool active = false; int slot = -1; glm::ivec2 origin{0}; int side = 0;
        int wetCells = 0, riverCells = 0, reachCells = 0, forcedCells = 0, kinematicCells = 0;
        long overlayVisitedCells = 0;   ///< candidate cells inspected by the overlay/forcing/count pass this frame
        int rebuilds = 0, made = 0, dropped = 0, waiting = 0;   ///< the record part rebuilt (window moved / record changed); layers made / dropped; no free slot
        double ms = 0.0, rebuildMs = 0.0;
        /// the step split (this step) and the session's worst of each: the window's move (the GPU levels synced back), the record
        /// part's rebuild, the reaches' overlay + forcing + bodies, the layer's step (record / submit)
        double shiftMs = 0.0, overlayMs = 0.0, stepMs = 0.0;
        double copyMs = 0.0, reachMs = 0.0, forceMs = 0.0, forceBuildMs = 0.0, forceApplyMs = 0.0,
               bodiesMs = 0.0, countMs = 0.0;
        /// Opt-in diagnostic replay of the live force inputs. It does not feed the layer; it only
        /// separates the build pass into filtering, shear/cbrt and hash/output costs.
        bool forceMeasureEnabled = false;
        uint32_t forceMeasureFrame = 0;
        int forceMeasureActive = 0, forceMeasureCandidates = 0, forceMeasureProduced = 0;
        int forceMeasureReachCandidates = 0, forceMeasureRecordCandidates = 0;
        int forceMeasureDepthFirst = 0, forceMeasureDepthUnchanged = 0, forceMeasureDepthChanged = 0;
        double forceMeasureFilterMs = 0.0, forceMeasureShearMs = 0.0,
               forceMeasureHashMs = 0.0, forceMeasureTotalMs = 0.0;
        double msMax = 0.0, shiftMsMax = 0.0, rebuildMsMax = 0.0, overlayMsMax = 0.0, stepMsMax = 0.0;
    };
    void setRiverRipple(const RiverRipple& r) { m_river = r; }
    const RiverRipple& riverRipple() const { return m_river; }
    const RiverRippleStats& riverRippleStats() const { return m_riverStats; }
    void setRiverForceMeasure(bool on) { m_measureRiverForce = on; }
    bool riverForceMeasure() const { return m_measureRiverForce; }
    const RippleLayer* riverRippleLayer() const { return m_riverLayer.get(); }
    /// 54.2: the volume's prescribed-surface columns (replaces the list; CPU and GPU). False for an unknown id or a GPU refusal.
    bool setBoundaries(int id, const std::vector<BoundarySpec>& b, std::string* err);
    bool setAutoSleep(int id, bool on);
    /// 26.31 the partial wake for one volume (GPU, sparse; false = no such volume or not one) and the default for new volumes.
    bool setPartialWake(int id, bool on);
    /// 27.22 TALL CELLS: the fine band B (m) over the tall cells of a GPU fill volume; 0 = off (all fine). Clamped at the API
    /// (0 or [4/9, 8] m). The floor follows (WaterCoreManager::updateTall). False = no such volume.
    bool setTallBand(int id, float metres);
    /// 27.22: the engine default for new volumes (m; 0 = off). 0.5 m: the owner's call 2026-10-23 on tall_look_grid.mp4 ("visually the
    /// water looks the same across all of it" ... "yes turn it on at 0.5 m"). 58.14 (2026-11-29): 1.1 m - at 0.5 m the floor sat inside
    /// the reach of a stone's 2-4 m waves (one sideways speed under the floor flattened them: the 3 m ring 28 % low in a 2 m pond against
    /// converged all-fine); at 1.1 m within 5 % in 2 / 3 / 4 m ponds (WaterTallCellTest.ShortWaveMatchesAllFine...); live +0.2-0.3 ms a
    /// call against 0.5 m (tall_l4_band58.json), still -5 % (2 m) / -32 % (3 m) against off.
    static inline float s_tallBandDefault = 1.1f;
    /// 27.23 W1d.2 TEST ONLY: impulses and blasts take the old whole-volume round trip (download, CPU rule, upload) - the comparison run
    static inline bool s_writesRoundTripForTest = false;
    /// 27.22f: the shallowest median tall layer (cells) worth making - below it the volume stays all fine (measured: a 3-cell layer
    /// costs more in its own sweeps than it saves)
    static constexpr int kTallMinCells = 6;
    /// §27 W1b: frozen 8 m tiles of a GPU volume sleep into the record after `s_recordAfterS` frozen and wake from it when the awake
    /// margin or a wake box reaches them (27.10). Needs the partial wake and the span I/O. OFF by default until the owner has seen it.
    bool setRecordTiles(int id, bool on);
    /// §27 W1b TEST: world voxel column (wx, wz) is in a recorded tile of volume `id`.
    bool columnWaterRecordedForTest(int id, int wx, int wz) const {
        for (const auto& av : m_avs) if (av->id == id) return columnRecorded(*av, wx, wz);
        return false;
    }
    static inline bool s_recordTilesDefault = false;
    static inline float s_recordAfterS = 2.0f;        ///< s a tile stays frozen before it records (50.6: 10 s measured, no better - kept 2)
    static inline bool s_measureRecordJump = false;   ///< measurement: per record, the jump a wake will make (an extra seed + two extractions)
    /// m beyond a write's own radius within which recorded tiles wake BEFORE the write (a push, placed water, momentum, a body, a
    /// droplet). 8 and 16 m were tried against 27.12's agitation and did not change it - its cause was the life cycle's ORDER
    /// (s_recordAfterStepForTest, 27.13), not the walls. 2 m: a write's first waves meet cells.
    static inline float s_writeWakeReachM = 2.0f;
    /// §27 W1c TEST ONLY - the red control: the tile life cycle after the GPU call (W1b's order). A record or wake then collects the
    /// call just submitted; live, a pushed pond never settled (27.13). Shipped: before the call.
    static inline bool s_recordAfterStepForTest = false;
    /// §27 W1c TEST ONLY - 27.13's open item: collect the call right after submitting it. With recording OFF the energy settles but
    /// 500-600 columns stay "moving" (the freeze test never passes) - so does an API census every 0.1 s. Cause not found yet.
    static inline bool s_settleAfterStepForTest = false;
    /// §27 27.15/27.16 TEST ONLY - the red controls of the draw hand-over, one bit per fix undone: 1 = recordTile clears the tile's
    /// columns to DRY (27.16), 2 = no full surface after a seed (A), 4 = no seed patch re-applied (B), 8 = recorded columns not
    /// marked the record's in surfaceFields (C). Shipped: 0.
    static inline int s_handoverRevertForTest = 0;
    /// 27.19 measurement: where a tile's record / wake call spends its time (ms; last call and max since reset). Record: 0 read the
    /// tile's cells from the GPU, 1 the runs (+ the jump measurement when on), 2 the span read + write + body credit, 3 the GPU
    /// recorded flags, 4 the record tiles drawn + the field marked. Wake: 0 span read, 1 occupancy refresh + copy, 2 seed + surface
    /// patch, 3 the GPU seed upload, 4 the span clear + body debit, 5 the record tiles drawn. Wake slots 6 and 7 are not timings:
    /// they report the physical seed surface's maximum and RMS distance from the stored rest surface, in millimetres. Slots 8 and 9
    /// are the live diagnostic's compact off-source visible-flow island count and maximum rendered speed (m/s); slots 10 and 11
    /// classify how many of those islands touch an 8 m record-tile seam or a local bed step. Slots 12-18 diagnose the surviving
    /// cells: maximum rest-height departure (mm), cells with no rest/body contact/blended/full departure, and worst world x/z.
    struct TilePhases { double rec[5]{}, recMax[5]{}, wake[19]{}, wakeMax[19]{}, prep[5]{}, prepMax[5]{}; long recN = 0, wakeN = 0; double build[4]{};
                        long askWaitMaxCalls = 0, askWaitedWakes = 0; };   // 58.3: calls from the margin's first ask for a tile to its wake (worst), wakes that waited >= 1 call   // build: the last record tile built - span read + owned, occupancy, surface, sea marks + owned (57.7)
    static inline TilePhases s_tilePhases;
    /// §50 W1g measurement: every tile record ('R') and wake - 'M' the awake water's margin reached it, 'L' a droplet landed on it,
    /// 'W' a write (push, placed water, a body) - with the seconds since the tile last recorded (or woke, for 'R'; -1 = never) and
    /// the 8 neighbouring tiles holding an awake (not frozen) stored column at that moment. Debug only; nothing reads it.
    struct TileEvent { double t = 0.0; int vol = 0, tx = 0, tz = 0; char cause = '?'; float sinceS = -1.0f; int awakeNbrs = 0; double ms = 0.0; };
    static inline std::vector<TileEvent> s_tileEvents;
    static inline bool s_tileEventLog = false;
    /// §50 W1g.1: TEST ONLY - the old rule (a tile records once its own columns froze, whatever its neighbours do): the red control
    static inline bool s_recordIgnoresNeighboursForTest = false;
    /// §50 W1g.1: TEST ONLY (a bisection) - the awake water's margin never wakes a recorded tile (it stays a wall); writes still do
    static inline bool s_noMarginWakeForTest = false;
    static constexpr int kRecordTilesPerStep = 2;     ///< bounds a frame's cost when many tiles freeze at once
    /// ON by default since 2026-10-19 (the owner: "yeah. default"); a volume created with an explicit partial_wake keeps its own.
    static inline bool s_partialWakeDefault = true;
    /// 26.31 measurement: the GPU volume's last unit map (WaterCoreGpu::s_unitCapture), per 8 x 2 x 8 cells: x = KE sum, y = max
    /// |df| (last tick), z = mass (cells). dims = units (x, y, z); cellOffset = unit (0,0,0)'s first cell in grid cells. false =
    /// no GPU volume, not bricked, or nothing captured yet.
    bool unitMap(int id, std::vector<glm::vec4>& units, glm::ivec3& dims, glm::ivec3& cellOffset, float& h) const;
    static void setUnitCapture(bool on);
    /// 26.31 measurement: the GPU's per-stage timestamps (WaterCoreGpu::s_kernelTiming; single-tick, single-substep calls) -
    /// {label, ms summed} and the calls summed; reset clears them.
    static void setKernelTiming(bool on, bool reset);
    static std::vector<std::pair<std::string, double>> kernelTiming(long& calls);
    /// D9 (§53): the per-call log (WaterCoreGpu::s_callLog) - on / reset, the rows, a stage's name.
    static void setCallLog(bool on, bool reset);
    static bool callLogOn();
    static const std::vector<WaterCoreGpu::CallLogRow>& callLog();
    static const char* kernelStageName(int label);
    static bool unitCapture();
    /// Phase D (16.2): every auto-sleep volume at rest (no droplets in flight, no rings running, past its wake grace) writes back and
    /// frees itself. update() runs it each realtime frame; a synced harness that steps volumes itself (step()) calls it after the
    /// steps (51.15: with realtime off, update() steps nothing and sleeps nothing).
    void sleepRested();
    /// Realtime auto-sleep records since the last drain (the application logs them).
    std::vector<WriteBackRecord> drainAutoSleepRecords() { std::vector<WriteBackRecord> r; r.swap(m_autoSlept); return r; }
    std::vector<AvRecord> list() const;
    /// TEST ONLY (26.19): a volume's grid as the solver reads it (its occupancy is the refreshed cache), or null.
    /// 39: the last GPU createVolume's parts (zeros without a device) - the reuse test reads pipelinesReused
    WaterCoreGpu::CreateSplit gpuCreateSplitForTest() const { return m_gpu ? m_gpu->lastCreateSplit() : WaterCoreGpu::CreateSplit{}; }
    /// 39.8: the last GPU upload's parts (any volume's; after a wake, the first step's is the seeded grid's)
    WaterCoreGpu::UploadSplit gpuUploadSplit() const { return m_gpu ? m_gpu->lastUploadSplit() : WaterCoreGpu::UploadSplit{}; }
    WaterCoreGpu::ResidencySplit gpuResidencySplit() const { return m_gpu ? m_gpu->lastResidencySplit() : WaterCoreGpu::ResidencySplit{}; }
    WaterCoreGpu::GrowSplit gpuGrowSplit() const { return m_gpu ? m_gpu->lastGrowSplit() : WaterCoreGpu::GrowSplit{}; }   // L3 (41)
    const WaterGrid* gridForTest(int id) const { for (const auto& av : m_avs) if (av->id == id) return av->grid.get(); return nullptr; }
    /// 58.3 TEST: WaterCoreGpu::scatterParityForTest on a volume (withGrid: the upload's form, f / u / v / w too)
    bool scatterParityForTest(int id, bool withGrid, long& differ, long& compared) {
        for (auto& av : m_avs) if (av->id == id && av->gpuVol && m_gpu) { m_gpu->settle(*av->gpuVol); return m_gpu->scatterParityForTest(*av->gpuVol, withGrid ? av->grid.get() : nullptr, differ, compared); }
        return false;
    }
    /// 51.9 TEST: a GPU volume's device fills (f, fPrev, dense cells) and its brick map - the seed parity test compares two runs
    bool deviceStateForTest(int id, std::vector<float>& f, std::vector<float>& fPrev, std::vector<int>& map) {
        for (auto& av : m_avs) if (av->id == id && av->gpuVol && m_gpu) {
            m_gpu->gatherDenseForTest(*av->gpuVol, av->gpuVol->f, f);
            m_gpu->gatherDenseForTest(*av->gpuVol, av->gpuVol->fPrev, fPrev);
            map.assign(av->gpuVol->map.begin(), av->gpuVol->map.begin() + static_cast<long>(av->gpuVol->mapCount));
            return true;
        }
        return false;
    }
    bool solidStoragePreparedForTest(int id) const {
        for (const auto& av : m_avs) if (av->id == id) {
            const bool host = av->solver && av->solver->solidFieldsPrepared();
            const bool gpu = !av->gpuVol || av->gpuVol->hostSolid.capacity() >= av->gpuVol->dCells * 4;
            return host && gpu;
        }
        return false;
    }
    bool solverSolidStoragePreparedForTest(int id) const {
        for (const auto& av : m_avs) if (av->id == id) return av->solver && av->solver->solidFieldsPrepared();
        return false;
    }
    const AvRecord* find(int id) const;
    /// §0a row 8: is volume id live - no record built (find() sums the whole grid: ~6 ms a frame on the river reach)
    bool has(int id) const;

    /// Step one volume `ticks` times (explicit, simulation time).
    bool step(int id, int ticks, float dt, AvRecord* out);
    /// Realtime: step every awake volume once per call (Application::update) when enabled.
    void update(float dt);
    /// 27.26 THE FIXED WATER TICK: > 0 = update(frame dt) steps the water in ticks of this many seconds from an accumulator (0, 1, 2 ...
    /// a frame, at most kMaxTicksPerFrame - a longer backlog is dropped and counted), so the water moves the same at any frame rate
    /// and the same live as in the tests. 0 = one tick of the frame's dt (until 2026-10-23: a 30 fps frame let the 60 x 60 m lake
    /// slosh for ever - the solver's dissipation is per step). §50 W1f: THE DEFAULT since 2026-11-01 (the owner: "60hz water sounds
    /// fine"); above 60 fps the surface moves at 60 Hz. The rate is never a tier knob - 1/30 s ticks change the outcome (27.26).
    static constexpr float kFixedTickDefaultS = 1.0f / 60.0f;
    static inline float s_fixedTickS = kFixedTickDefaultS;
    static constexpr int kMaxTicksPerFrame = 4;
    /// 58.10 (item 1): the ticks a frame's call may take, 1..kMaxTicksPerFrame (default 4 = before) - a lower cap bounds a call's device
    /// time in a splash's burst (a long frame stepped 2-3 ticks x 6 substeps: 28-41 ms) at the cost of the water running slower than
    /// real time while frames are long (the backlog dropped, counted in ticksDropped). A BEHAVIOUR trade: the owner's call from a clip.
    static inline int s_maxTicksPerFrame = kMaxTicksPerFrame;
    long ticksDropped() const { return m_ticksDropped; }
    /// 62.14 diagnostic A/B. While enabled, a realtime volume whose previous async call is
    /// still queued retains this frame's fixed ticks and submits them on its next ready call.
    /// Kept opt-in until the measured river route establishes the production default.
    static inline bool s_deferBusyAsync = false;
    struct AsyncDeferralStats {
        long busyFrames = 0;       ///< volume-frames that did not enter a fence wait
        long deferredTicks = 0;    ///< fixed ticks retained (cumulative)
        long recoveredTicks = 0;   ///< retained ticks later submitted (cumulative)
        long backlogTicks = 0;     ///< retained ticks still waiting across live volumes
        long maxBacklogTicks = 0;
    };
    AsyncDeferralStats asyncDeferralStats() const;
    void setRealtime(bool on) { m_realtime = on; }
    bool realtime() const { return m_realtime; }
    /// The world changed: every volume re-samples its solids before its next tick.
    void markSolidsDirty();

    /// Set f for every cell inside the world voxel box (replace, not add); wakes the volume.
    /// Returns the number of cells set. Cells outside every volume are ignored (reported).
    long placeBox(const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, float fill, long* outsideCells);
    bool addSource(int id, const glm::vec3& world, float rate, std::string* err, bool outfall = false);
    bool setBedManning(int id, float n);   ///< 26.13: Manning n at the bed (0 = pond friction); CPU and GPU   ///< 26.13: outfall = take what arrives (rate unused)
    bool clearSources(int id);   ///< stop every source on the volume (the pump is switched off)
    bool addImpulse(const glm::vec3& world, float radius, float deltaSpeed, const glm::vec3& dir);
    /// Phase E1: a blast's radial kick into every volume its reach touches (both backends).
    struct KickReport { int volumes = 0; long faces = 0; long clamped = 0; };
    KickReport addRadialImpulse(const glm::vec3& centre, float reach, float speedAtCentre, float upBias);
    /// Phase E2: a frame's momentum exchange from wet debris. Each record gives the water `momentum`
    /// (m^3 * m/s) near `pos`; records outside every volume are counted, not applied. One GPU sync and
    /// one upload per touched volume.
    struct MomentumRecord { glm::vec3 pos{0.0f}; float radius = 0.0f; glm::vec3 momentum{0.0f}; };
    struct MomentumReport { long records = 0, applied = 0, outside = 0, dry = 0, clamped = 0; int volumes = 0; glm::vec3 total{0.0f}; };
    MomentumReport applyMomentum(const std::vector<MomentumRecord>& records);
    /// docs/WaterCore.md 20 (M2): the bodies taking up room this frame (world space; T = the frame). Each volume
    /// gets the bodies inside its box; a CPU volume runs WaterSolver::setMovingSolids, a GPU volume the host half
    /// (updateSolidFields) + WaterCoreGpu::setSolids (the device computes the rates from its own fill). A volume
    /// keeps being fed while its fields or wake are non-zero, so a body leaving clears them.
    struct SolidsFeed { int volumes = 0; long bodies = 0, rasterCells = 0, freshCells = 0, rateCells = 0, clamped = 0, wakeCells = 0; double bodyVolume = 0.0, rate = 0.0; };
    SolidsFeed setMovingSolids(const std::vector<MovingSolid>& bodies, float frameSeconds);
    /// 31 (M4, docs/WaterCore.md 31.2 / 31.6): a wet body asking for a pressure window - its predicted centre, half extents (any
    /// rotation fits the bounding sphere), speed, and its debris solver slot.
    struct PressureAsk { glm::vec3 centre{0.0f}, halfExtents{0.0f}; float speed = 0.0f; uint32_t slot = 0; };
    struct PressureWindowStats { uint32_t asked = 0, windows = 0, cells = 0, outside = 0, tooBig = 0, overBudget = 0, tag = 0; };
    /// The windows the volumes' next calls write (into the debris solver's buffers, setPressureWindowTargets): one per ask inside a
    /// GPU volume's box - its bounding sphere + max(3 cells, speed x 0.1 s) (the centre is predicted from a record 2-3 frames old).
    /// Refused, counted: outside every GPU volume, wider than PRESSURE_WINDOW_MAX_DIM, past MAX_PRESSURE_WINDOWS or
    /// PRESSURE_WINDOW_FLOATS. An empty list clears every volume's windows.
    /// `granted` (optional) receives the solver slot of every ask that got a window: 33 (A2g) - only those bodies may be rasterized,
    /// since a body that pumps the water under the table law is lifted by its own cap (31.1's launch).
    PressureWindowStats setPressureWindows(const std::vector<PressureAsk>& asks, uint32_t tag, std::vector<uint32_t>* granted = nullptr);
    void setPressureWindowTargets(uint32_t frameSlot, VkBuffer wins, VkDeviceSize winsBytes, VkBuffer data,
                                  VkDeviceSize dataBytes, VkBuffer of, VkDeviceSize ofBytes) {
        if (m_gpu) m_gpu->setPressureWindowTargets(frameSlot, wins, winsBytes, data, dataBytes, of, ofBytes);
    }
    void setPressureWindowTargets(VkBuffer wins, VkDeviceSize winsBytes, VkBuffer data, VkDeviceSize dataBytes,
                                  VkBuffer of, VkDeviceSize ofBytes) {
        setPressureWindowTargets(0, wins, winsBytes, data, dataBytes, of, ofBytes);
    }
    bool pressureWindowTargetsSet(uint32_t frameSlot) const { return m_gpu && m_gpu->pressureWindowTargetsSet(frameSlot); }
    bool pressureWindowTargetsSet() const { return m_gpu && m_gpu->pressureWindowTargetsSet(); }
    void beginGraphicsFrame(uint64_t completedGraphicsSerial, uint64_t nextGraphicsSerial) {
        if (m_gpu) m_gpu->beginGraphicsFrame(completedGraphicsSerial, nextGraphicsSerial);
    }
    uint32_t pressureWriteSlot() const { return m_gpu ? m_gpu->pressureWriteSlot() : 0u; }
    uint32_t pressureReadSlot() const { return m_gpu ? m_gpu->pressureReadSlot() : 0u; }
    uint32_t pressureReadTag() const { return m_gpu ? m_gpu->pressureReadTag() : 0u; }
    VkSemaphore waterTimelineSemaphore() const { return m_gpu ? m_gpu->waterTimelineSemaphore() : VK_NULL_HANDLE; }
    uint64_t graphicsWaitValue() const { return m_gpu ? m_gpu->graphicsWaitValue() : 0; }
    bool makePressureTargetsForTest(std::string* err) { return m_gpu && m_gpu->makePressureTargetsForTest(err); }
    bool readPressureWindowForTest(uint32_t k, int32_t origin[4], int32_t dims[4], float meta[4], std::vector<float>& map) const {
        return m_gpu && m_gpu->readPressureWindowForTest(k, origin, dims, meta, map);
    }
    const PressureWindowStats& pressureWindowStats() const { return m_pwStats; }
    /// A body (with an id) is rasterized at a HELD centre that moves only when the body has moved more than
    /// this from it. Measured 2026-10-10 (M2): with every pose rasterized, a single floating wood piece never
    /// rested - it bobbed +-2.5 cm at up to 0.2 m/s forever (without solids it sleeps): its displacement moved
    /// the surface it reads two frames later (a delayed one-way loop is an oscillator). A tenth of a 1/3 m
    /// cell is below what the grid resolves; entries and real motion still displace in full. The cure for the
    /// loop itself is the two-way pressure force (20.6 v2, M4).
    static constexpr float kSolidHoldDistance = 0.03f;   // m
    /// The wake rule (air a body drags rises back out, 20.5) on GPU volumes: off uploads a zero wake (A/B).
    void setSolidWakeRule(bool on) { m_solidWakeRule = on; }
    bool solidWakeRule() const { return m_solidWakeRule; }

    ProbeResult probe(const glm::vec3& world);   // refreshes the solids cache first
    /// Per world column (x, z): the highest surface and the mass over cells whose world y lies in
    /// [yMin, yMax] (voxel units; the default spans everything). The y range lets a probe tell a
    /// cavity under a floor from the pool above it (S5).
    std::vector<ColumnSample> probeColumns(int x1, int z1, int x2, int z2, int yMin = INT_MIN, int yMax = INT_MAX) const;
    double totalMass() const;
    /// 54.2 TEST: a GPU volume's fill remainders (fLo) as m^3 - left out of totalMass() (the download reads f only)
    double gpuFLoM3ForTest(int id) { for (auto& a : m_avs) if (a->id == id && a->gpuVol && m_gpu) return m_gpu->sumFLoForTest(*a->gpuVol) * a->grid->cellVolume(); return 0.0; }
    size_t totalCells() const;

    /// Phase F (17.1): one surface field per volume, from the last step (GPU: the field the step
    /// wrote into its staging ring, a memcpy; CPU: extracted from the grid). Rebuilt on every call
    /// that follows a step; a volume that did not step since the last call keeps its field.
    /// 26.30 step 3: the volumes' own fields (pointers, parallel to the volumes; valid until a volume is destroyed - destroy()
    /// drops its pointer at once). Was a copy of every field, made on every call (4.6 MB a 32 x 28 m pond, ~1 ms a frame awake).
    const std::vector<const WaterSurfaceField*>& surfaceFields();
    /// 29 S1: the volumes the device draws (WaterCoreGpu::s_gpuSurface, once their mesh has been built) - their fields carry
    /// gpuDrawn (the host's tiler skips them). Rebuilt on each call (cheap: a few handles per volume).
    std::vector<GpuSurfaceDraw> gpuSurfaceDraws();
    void setCompletedGraphicsSerial(uint64_t serial) { if (m_gpu) m_gpu->setCompletedGraphicsSerial(serial); }
    void markGpuSurfacesDrawn(uint64_t serial) { if (m_gpu) m_gpu->markSurfaceGraphicsUse(serial); }
    /// 29 S1 TEST ONLY: the device mesh (expanded through the vertex shader's own function) against buildWaterSurfaceMesh of the
    /// host's field, as multisets of quads. `pos` / `other`: the worst differences (m; normal, depth, flow...).
    struct MeshParity {
        bool ok = false;
        long hostQuads = 0, deviceQuads = 0, unmatched = 0;
        float worstPos = 0.0f, worstOther = 0.0f;
        glm::vec3 worstHostWorld{0.0f}, worstDeviceWorld{0.0f};
        float worstTopPos = 0.0f, worstSidePos = 0.0f;
        glm::vec3 worstTopHostWorld{0.0f}, worstTopDeviceWorld{0.0f};
        long sideQuads = 0, multiRunQuads = 0;
    };
    MeshParity surfaceMeshParityForTest(int id);
    /// 29 S2 TEST ONLY: the tall floor's numbers from the device against the host field's scan (lowest wet top m, water m^3)
    bool tallStatsParityForTest(int id, float& devMin, float& hostMin, double& devWater, double& hostWater);
    /// 29 S2 TEST ONLY: the device's motion for the collected call against takeMotion's scan of the host field (its own references,
    /// kept by this hook - call it after every step): the rising columns, their box, the largest move
    struct MotionParity { bool ok = false; int devRise = 0, hostRise = 0; bool boxSame = true; float riseDiff = 0.0f; };
    MotionParity motionParityForTest(int id);
    /// §27 W1a (the owner's choice A, 2026-10-20): RECORDED water near the camera is drawn with the pond surface built from the
    /// record - 8 m world-aligned tiles within `radiusM` of the view point that hold stored water outside every live volume get a
    /// field (recordSurfaceField: the record woken into a scratch grid, the surface extracted), appended to surfaceFields() after
    /// the volumes' own. Rebuilt when the record, the ground or the volumes change; at most kRecordBuildsPerCall a call. Beyond the
    /// radius the span sheet / far tiles draw it (W2). The span sheet leaves these tiles to the pond surface (recordTileBoxes()).
    /// 40 (L1): the radius is WaterLocality::drawM (s_locality) - one value; `on` stays here
    /// 57.8 (the spread hand-over): handoverTilesPerFrame = the record tiles a patch's return builds a frame. The patch RETIRES at
    /// its write-back (out of every reader: the record holds its water from that frame) and keeps drawing its last surface while its
    /// box's tiles are built, held, this many a frame; the last one built, all go live and the patch is freed in ONE frame (51.3c:
    /// every point of the box drawn by exactly one drawer, every frame). 0 = the one-frame return (all tiles at once - 57.7's
    /// 50-55 ms). Cost only: the water, the books and what bodies read are the record from the write-back on at any value.
    struct RecordDraw { bool on = true; int handoverTilesPerFrame = 4; };
    static constexpr int kHandoverTilesMax = 64;   ///< clamp: past ~36 (a 40 m patch's tiles) it is one frame again - the knob would do nothing
    static inline RecordDraw s_recordDraw;
    /// §40 (L1): the viewer distances every water system reads - one process-wide setting, like the tiers will be; never saved
    static inline WaterLocality s_locality;
    static constexpr int kRecordTile = 8;               ///< m: 64 cells = 8 brick columns = 8 record columns
    static constexpr int kRecordBuildsPerCall = 4;      ///< bounds a frame's cost when many tiles change at once
    static constexpr int kRecordBandVoxels = 64;        ///< the record is read within +-64 voxels of the view point's height
    /// a record draw tile's field.source carries this bit (never a volume id: those count up from 1). L6 (§40.4): the draw tiles
    /// exist only within drawM of the viewer and read only kRecordBandVoxels round its height, so what a BODY reads skips them and
    /// reads the record itself - the viewer never picks which water a body is in (§30.0b rule 2)
    static constexpr int kRecordDrawSourceBit = 0x40000000;
    static bool isRecordDrawField(const WaterSurfaceField& f) { return f.source >= 0 && (f.source & kRecordDrawSourceBit) != 0; }
    struct RecordDrawStats { int tiles = 0, wetTiles = 0, builtLastCall = 0, pending = 0; double buildMsLastCall = 0.0, buildMsMax = 0.0, buildMsOnSleepLast = 0.0;
                             int retiring = 0, handoverFramesLast = 0, handoverTilesMaxPerFrame = 0; long sleepTilesBuilt = 0, handovers = 0;   // 57.8
                             long occStaledByPlace = 0, occAllStale = 0;
                             long tileBuilds = 0, rippleBumps = 0; };   ///< 58.3: record tile fields built / version bumps for the ripple slot only   ///< 58.3: tiles an occupancy change staled where it happened; revisions with no change list (every tile stale)
    /// 58.3 item 1: TEST ONLY - every record tile stale at any occupancy revision (the rule before; 52.5's periodic freeze)
    static inline bool s_recordOccAllStaleForTest = false;
    const RecordDrawStats& recordDrawStats() const { return m_recordStats; }
    void setSpanRevisionQuery(std::function<uint64_t()> q) { m_spanRevision = std::move(q); }
    /// The wet record tiles drawn by the pond surface (inclusive voxel boxes) and their revision - the span sheet's mask.
    const std::vector<std::pair<glm::ivec3, glm::ivec3>>& recordTileBoxes() const { return m_recordBoxes; }
    uint64_t recordRevision() const { return m_recordRevision; }
    /// 25.26 RC: where the viewer is - a volume's ripple window (s_locality.rippleWindowCells lattice cells square) follows it, and
    /// the record's draw tiles are those within s_locality.drawM of it. 40 (L1): the editor passes the camera, or water_locality's
    /// test viewer.
    void setViewPoint(const glm::vec3& p) { m_view = p; }
    const glm::vec3& viewPoint() const { return m_view; }
    static constexpr int kColumnRippleWindow = WaterLocality::kRippleWindowCellsDefault;   ///< approximately 43 m at 1/8 m; atlas <= 512 per axis
                                                      ///< are sub-pixel well before 40 m, so a window - not the whole creek - is drawn
    /// 25.26 RC flow forcing: the turbulence moving water feeds into its own ripple layer - an impulse per unit area per step
    /// C_f rho u*^2 dt xi (xi a deterministic hash in [-1, 1] of the world lattice cell and the step; u* the bed shear velocity
    /// u n sqrt(g) / d^(1/6), Manning's friction the column solver applies). Still water: u* = 0, nothing. `water_ripples
    /// {flow_forcing}` tunes C_f live (0 = off, the A/B control).
    void setRippleFlowForcing(float c) { m_flowForcing = c < 0.0f ? 0.0f : c; }
    float rippleFlowForcing() const { return m_flowForcing; }
    /// A12 v2 (WaterCore.md 45.3) PROTOTYPE, TEST ONLY: the wind's gusts pushing on a POND's ripple layer - a pressure pattern
    /// (value noise, `lengthM` across, changing over `evolveS`) carried downwind at `mps`, `pa` its amplitude (Pa; 0 = off). The rings
    /// make the waves from it, so they travel downwind, pile at the lee bank and reflect off every shore (the owner: water "laps" up
    /// against the banks - a pattern over the whole pond is "off", 45.2). Keeps the layer awake: only for an awake pond (auto_sleep off).
    struct RippleWind { float pa = 0.0f, deg = 30.0f, mps = 0.5f, lengthM = 0.4f, evolveS = 1.5f; };
    void setRippleWind(const RippleWind& w) { m_rwind = w; }
    const RippleWind& rippleWind() const { return m_rwind; }
    /// E2: one world voxel column's water from the last surface fields - the highest top over the
    /// column's sub-columns and the mean surface velocity of the wet ones (what GPU debris reads).
    bool columnWater(int wx, int wz, float& surfaceY, glm::vec2& flow) const;
    /// 37 (A2e): the same column as its two highest water RUNS (top-down) - overlapping sub-column runs merged into one, the rest
    /// counted in `more` - so a body reads the run it is in (solver_shared.h phxWaterRunSurface), not the column's top: read by its
    /// top alone, a dry cave or room under a pond was under the pond's level, and a wood block there would rise through the air. top[0]
    /// equals columnWater's surface wherever that is wet (pinned by WaterRunRead.TheTopRunIsColumnWatersSurface). Flow = columnWater's.
    struct ColumnLevels { int n = 0; float top[2] = {-1e30f, -1e30f}; float bottom[2] = {-1e30f, -1e30f}; int more = 0; glm::vec2 flow{0.0f}; };
    bool columnRuns(int wx, int wz, ColumnLevels& out, bool* fromRecord = nullptr) const;   ///< 52 W4.1: fromRecord = the record answered
    bool recordColumnRuns(int wx, int wz, ColumnLevels& out) const;   ///< 37: the record's (the chunk spans') runs, cached like recordColumnWater
    /// 27.21: a signature of what columnWater reads over world columns [x0, x1] x [z0, z1] - the (source, version) of every surface
    /// field that owns a column there, in order. Equal signatures = the same answers (the tiler trusts the same version: an asleep
    /// volume's stands). 0 = a field there carries no version (unknown - the caller must rebuild). The debris water tiles' cache key.
    uint64_t fieldsSignature(int x0, int z0, int x1, int z1) const;
    static constexpr uint64_t kNoFieldsSignature = 1;   ///< 27.21: no field owns a column there (columnWater answers false for all of them)
    /// 32 (docs/WaterCore.md 32): RECORDED water read straight from the record (the chunk spans) - the highest run's top at world
    /// column (wx, wz) - wherever the camera is. columnWater falls back to it where no field owns the column (the record's draw
    /// tiles exist only near the camera: a floater thrown into a slept pond 100 m from the camera sank). Cached per 32 x 32 chunk
    /// column, re-read when the span revision moves or the entry is older than kRecordColumnTtlS (chunks stream in without a bump).
    bool recordColumnWater(int wx, int wz, float& surfaceY) const;
    /// The cache's age limit: chunks stream in and out without a span-revision bump. Since 32.4 residency changes re-read at once,
    /// so this only bounds how long a missed change can stand (37 / A2e item 5: stated at the site, recordCol).
    static constexpr double kRecordColumnTtlS = 2.0;
    /// 37 (A2e item 5): the heights the record read covers, world voxels - a run outside [kRecordMinY, kRecordMaxY] is not read
    /// (the reader's span window per chunk column; the world's water lives well inside it - surfaces reach ~400 m above sea level,
    /// TerrainGenerationV2). Water above or below it reads dry to debris.
    static constexpr int kRecordMinY = -128, kRecordMaxY = 1023;
    /// 32.4 (A2b): the record cache follows chunk residency. `global` = a hash of the whole resident set (cheap, every update());
    /// `column(cx, cz)` = a hash of the resident chunks in that chunk column (0 = none). When `global` moves, update() compares each
    /// cached entry's column: changed = stale + queued, none resident = evicted + queued. Null = no residency tracking (the 2 s age only).
    void setRecordResidency(std::function<uint64_t()> global, std::function<uint64_t(int cx, int cz)> column) {
        m_resGlobal = std::move(global); m_resColumn = std::move(column);
    }
    /// the chunk columns whose record entry changed by residency since the last call (the debris drops those water tiles)
    std::vector<glm::ivec2> takeRecordChanged() { std::vector<glm::ivec2> o; o.swap(m_recordChanged); return o; }
    struct RecordCacheStats { long checks = 0, markedStale = 0, evicted = 0; };
    const RecordCacheStats& recordCacheStats() const { return m_recordCacheStats; }
    size_t recordCacheEntries() const { return m_recordCols.size(); }
    /// the residency check alone (update() runs it first, realtime or not)
    void checkRecordResidency();
    static constexpr double kRecordIdleEvictS = 10.0;   ///< 32.4: an entry for a column with nothing resident, unasked this long, is dropped
    /// 32: a volume that slept into the record remembers its box and its settings; a body moving through the box, or a blast that
    /// reaches it, wakes it again from the record (the same box and settings, seeded from the spans) - the splash, the ripples and
    /// the water's push need a volume. Forgotten when the box is destroyed by hand or woken with nothing in it.
    struct SleptVolume { glm::ivec3 lo{0}, hi{0}; float cellSize = kWaterCellSizeM; std::string transport, backend; int sweeps = 0;
                         bool partialWake = true, recordTiles = false; float tallBandM = 0.0f;
                         double retryAfter = 0.0;   ///< 35: not persisted - a wake deferred for non-resident chunks retries after this (steady s)
                         double touchedAt = -1.0;   ///< 39.4 TEST: not persisted - when a body first touched it under s_wakeDelaySForTest (steady s)
                         bool waking = false;       ///< L4 (42): a paced wake is building it - still a slept box (saved, drawn, read) until live
                         bool generated = false;    ///< 58 item 2: made on demand over GENERATED record water for a touch - never saved, dropped once no patch of it lives
                       };
    const std::vector<SleptVolume>& sleptVolumes() const { return m_slept; }
    /// 35 (A2c): the slept boxes persist with the world (world_meta.water_slept, next to water_bodies) - a pond asleep when saved
    /// still wakes after the reload (P7). serializeSlept() is versioned JSON; loadSlept() REPLACES the list (a load is the world's
    /// state, never a merge): "" = no boxes; malformed or an unknown version = no boxes and false. Boxes it cannot take are skipped
    /// and counted (sleptLoadStats).
    std::string serializeSlept() const;
    bool loadSlept(const std::string& json);
    /// 51 S2: a lake STRAIGHT INTO THE RECORD - spans from `bottomY` to `topY` over the voxel columns lo.x..hi.x, lo.z..hi.z (the caller
    /// says the ground is under bottomY: the seed fills air cells only, so water placed into rock is never simulated), and one slept box
    /// over them with `sv`'s non-lattice settings. The slept box always uses the canonical 1/8 m model. No live volume or per-cell
    /// memory is allocated here. Returns the m^3 written (-1 = no span writer).
    double recordLake(const glm::ivec3& lo, const glm::ivec3& hi, float bottomY, float topY, const SleptVolume& settings, long* unwritten = nullptr);
    struct SleptLoadStats { long restored = 0, skipped = 0; std::string error; };
    const SleptLoadStats& sleptLoadStats() const { return m_sleptLoad; }
    /// A2i (47): the world is leaving (a scene transition saves it next) - every live volume is written back (sleep, forced) so the
    /// record holds the water as it is now, not as it was when it woke. Held columns (Unknown occupancy) cannot be written: their
    /// water is reported as lost (heldLostM3), never silently. A volume the writer refused is counted (failed) and dropped by the
    /// reset that follows.
    struct WorldWriteBack { int volumes = 0, failed = 0; double storedM3 = 0.0, heldLostM3 = 0.0; long unwrittenColumns = 0; std::string error; };
    WorldWriteBack writeBackAll();
    /// A2i (47): the world changed (another scene's, project's or editor scene's storage is attached) - drop every per-world thing:
    /// the volumes (GPU memory freed), droplets, slept boxes, body rows, kept GPU sets, paced wakes, the record cache and tiles, the
    /// solid holds and the motion caches. Engine wiring (span IO, GPU, queries) and the settings stay; ids keep counting. The caller
    /// restores the new world's records after (loadSlept, bodies().load).
    struct WorldReset { int volumes = 0, slept = 0, bodies = 0, kept = 0, jobs = 0, recordTiles = 0; double ms = 0.0; };
    WorldReset resetWorld();
    long worldResets() const { return m_worldResets; }
    long patchesWoken() const { return m_patchesWoken; }   ///< 51 S2: patches woken in slept ponds since the manager was made
    static inline bool s_resetWorldOffForTest = false;   ///< TEST ONLY: resetWorld() does nothing (before 47 - the unit red)
    static constexpr double kSleptRetryS = 1.0;   ///< 35: a wake that found the box's chunks not resident waits this long to retry
    /// the slept boxes as (lo, hi + 1) world corners - handed to the debris solver with the live ones, so a body inside one reports
    std::vector<std::pair<glm::vec3, glm::vec3>> sleptBoxesWorld() const;
    /// 58 item 2: one box over the wet record tiles near the viewer - the debris integrator reports bodies inside it (generated water)
    std::vector<std::pair<glm::vec3, glm::vec3>> recordReachBoxesWorld() const;
    /// wake every slept volume a moving body overlaps / a blast reaches; returns the ids made
    /// `bodies`: the moving bodies (they start wakes); `inBoxes`: every body in the water's boxes, moving or not (L4, 42.4 item 5:
    /// a paced wake is due when ANY of them can reach the water). Paced wakes (s_wakePace) are pumped here, under s_wakeBudgetMs.
    std::vector<int> wakeSleptTouching(const std::vector<MovingSolid>& bodies, const std::vector<MovingSolid>* inBoxes = nullptr);
    /// L4 (42.4 item 4): the bodies' clock - the debris solver's ticks so far and one tick's length. A paced wake's deadline is in
    /// these ticks (a long frame runs several at once), never wall time. Without a clock (tickS <= 0) every wake is immediate.
    void setPhysicsClock(uint64_t ticks, double tickS) { m_physTicks = ticks; m_physTickS = tickS; }
    /// L4 (42.3): seconds until a body's lowest point can fall to `top` (free fall, g = 9.81; 0 if it is there already). Its lowest
    /// point is centre.y - |halfExtents| (any orientation); velocity.y > 0 is up.
    static double secondsToWater(const MovingSolid& b, float top);
    /// L4 (42.3): pace wakes over frames, due before the first body can reach the water. ON by default since 2026-10-29 (the owner:
    /// "go with your recommendations"; L5 6 of 6, record byte-equal, 42.5) - every wake, near or far (D7).
    static constexpr bool kWakePaceByDefault = true;
    /// A10 (44.2 step 2): who shoves the water - the size floor and the budget (WaterDisplaceGate.h); one setting at every tier
    static inline WaterDisplaceGate s_displaceGate{};
    static inline bool s_wakePace = kWakePaceByDefault;
    static constexpr double kWakeBudgetMsDefault = 2.0, kWakeBudgetMsMin = 0.5, kWakeBudgetMsMax = 33.0;   ///< the frame's wake budget, ms
    static inline double s_wakeBudgetMs = kWakeBudgetMsDefault;
    /// 42.4 item 2 TEST (the red): a paced wake goes live no sooner than 0.3 s AFTER its bodies can reach the water
    static inline bool s_paceLateForTest = false;
    struct PacedStats { long started = 0, live = 0, forcedByDeadline = 0, immediate = 0, rebuilt = 0, cancelled = 0, stages = 0;
                        double maxStageMs = 0.0, lastJobMs = 0.0; int building = 0; double lastDueS = 0.0; };
    PacedStats pacedStats() const { PacedStats s = m_paced; s.building = static_cast<int>(m_jobs.size()); return s; }
    /// 58.3 (WaterCore §58 item 1): a PATCH wake built over frames too - create's CPU part, the GPU volume, the upload's host part,
    /// its submit, adopt, then live (the disturbance's tile woken, the held pushes applied), one stage at least a frame under
    /// s_wakeBudgetMs. A push or a blast while it builds is HELD and applied when it goes live (it is late by the stages); a body
    /// gives lead time (L4's deadline: due when it reaches the water; ordinary pumps use
    /// the whole fall, then contact holds the input while unfinished stages remain budgeted). ON by default since the owner
    /// watched the clip (2026-11-21): "basically left and right look identical to me". Echoed by water_coupling {patch_pace}.
    static inline bool s_patchPace = true;
    struct PatchPaceStats { long started = 0, live = 0, forced = 0, held = 0, applied = 0, empty = 0, refused = 0, cancelled = 0, stages = 0;
                            double maxStageMs = 0.0, lastJobMs = 0.0, maxFrameMs = 0.0; int maxStage = -1, lastFrames = 0, building = 0;
                            double stageMaxMs[7] = {0, 0, 0, 0, 0, 0, 0}; long tilesWoken = 0;
                            long coldGrids = 0, coldSteps = 0, coldAdopted = 0, uploadPolls = 0; long stageFrames[7] = {0, 0, 0, 0, 0, 0, 0};
                            double coldMaxMs[4] = {0, 0, 0, 0}; };   ///< stageFrames: frames a job began in each stage   ///< 58.3: the cold path - grids allocated on a worker, pipeline / buffer steps, kept sets adopted   ///< stageMaxMs: 0 cpu, 1 occupancy rows, 2 gpu, 3 prepare/queue, 4 poll, 5 adopt, 6 a tile / the pushes   ///< coldMaxMs: pipeline warm, begin buffer set, one buffer/clear step, buildCpu   ///< maxFrameMs: the most one frame's pump spent
    PatchPaceStats patchPaceStats() const { PatchPaceStats s = m_patchPaced; s.building = static_cast<int>(m_patchJobs.size()); return s; }
    void resetPatchPaceStats() { m_patchPaced = PatchPaceStats{}; }
    /// Measurement-only lifecycle of a generated-water patch. Times are steady-clock seconds
    /// since startPatchTrace(); bodyBottom is the conservative orientation-safe bottom used by
    /// the wake deadline, while bodyAabbBottom is the visible axis-aligned bottom.
    struct PatchTraceEvent {
        double t = 0.0, stageMs = 0.0;
        uint64_t tick = 0;
        std::string event;
        int id = 0, stage = -1, frames = 0, tilesTotal = 0, tilesPending = 0, tilesRecorded = 0, held = 0;
        glm::vec3 bodyCentre{0.0f};
        float bodyBottom = 0.0f, bodyAabbBottom = 0.0f, surface = 0.0f, eta = 0.0f;
    };
    void startPatchTrace();
    void stopPatchTrace() { m_patchTraceOn = false; }
    bool patchTraceOn() const { return m_patchTraceOn; }
    const std::vector<PatchTraceEvent>& patchTraceEvents() const { return m_patchTraceEvents; }
    std::vector<int> wakeSleptNear(const glm::vec3& centre, float radius);
    struct SleptWakeStats { long woken = 0, wokenEmpty = 0, refused = 0, deferredNotResident = 0; double lastMs = 0.0, maxMs = 0.0; std::string lastError;
                            /// A2f: the last wake's parts, ms - create's (grid + solver allocation, occupancy read, solids, GPU create + upload)
                            /// and the seed's (span read, occupancy read again, seed); cells = the box's
                            double allocMs = 0.0, occMs = 0.0, solidsMs = 0.0, gpuMs = 0.0, spanReadMs = 0.0, seedOccMs = 0.0, seedMs = 0.0; long cells = 0;
                            double gpuOccCopyMs = 0.0, gpuCreateVolumeMs = 0.0, gpuUploadMs = 0.0;
                            long adoptQueuedColumns = 0;   ///< 58.2: surface columns a patch's adopt queued one by one
                            /// 39.3 item 5: createVolume's own parts (WaterCoreGpu::CreateSplit)
                            double gpuBuffersMs = 0.0, gpuPipelinesMs = 0.0, gpuFillMs = 0.0; int gpuPipelines = 0, gpuPipelinesReused = 0;
                            /// 51.3d: a patch wake's own parts - the pool sizing's span reads, create, adopting the record's tiles, the first tile's wake
                            double patchSizeMs = 0.0, patchCreateMs = 0.0, patchAdoptMs = 0.0, patchWakeTileMs = 0.0;
                            /// L3 (41): what the last volume to sleep held when it slept, and gave back (device-local / host-visible bytes)
                            unsigned long long lastSleptDeviceBytes = 0, lastSleptHostBytes = 0; size_t lastSleptBuffers = 0; size_t lastSleptSlots = 0; };
    const SleptWakeStats& sleptWakeStats() const { return m_sleptWake; }
    /// L3 (41): kept memory - ponds whose GPU buffers wait for their next wake (by box), and what happened to them
    struct KeptMemoryStats { size_t ponds = 0; unsigned long long heldBytes = 0, releasingBytes = 0; long kept = 0, hits = 0, misses = 0,
                             releasedFar = 0, releasedCap = 0, releasedOrphan = 0, releasedOom = 0, buffersAdopted = 0, buffersAllocated = 0;
                             bool lastWakeHit = false; double lastSleepFreeMs = 0.0, maxPumpMs = 0.0;
                             // 58 item 1 (D9's cut): the patch spare - held now, kept / adopted / given back (far from any slept box, OOM, reset)
                             bool patchSpareHeld = false; unsigned long long patchSpareBytes = 0; size_t patchSpareSlots = 0; long patchSpareKept = 0, patchSpareAdopted = 0,
                             patchSpareReleased = 0; bool lastPatchAdopted = false;
                             // 58 item 1: the patch's host grid kept with its buffers - kept / adopted, cleared and held now
                             long gridSpareKept = 0, gridSpareAdopted = 0; bool gridSpareHeld = false, gridSpareClear = false; };
    KeptMemoryStats keptMemoryStats() const;
    /// 58 item 1 (D9's cut; the owner 2026-11-20: "obviously we cant have stutter"): ONE patch's GPU buffers kept, still allocated,
    /// when it goes back to the record, for the next patch anywhere (a create takes each kept buffer big enough for what it asks;
    /// the rest it allocates) - the create's buffers were 16.3-16.6 ms of the splash frame (53.2). ~390 MB of device memory held
    /// OUTSIDE memoryCapMb (the owner allowed the memory, 53.3); given back when no slept box is within memoryM of the viewer, on
    /// out-of-memory, and at a world reset. Cost only: a patch on kept buffers is the same volume (the create zero-fills them).
    struct PatchSpare { bool on = true; };
    static inline PatchSpare s_patchSpare;
    /// 58.3 item 1: TEST ONLY - a staged patch with no spare builds its grid, pipelines and buffers in one stage as before (the red:
    /// the session's first patch, 30 ms in the GPU stage + 12 ms in the CPU stage, live)
    static inline bool s_patchColdAtOnceForTest = false;
    /// 58.3: TEST ONLY - the asleep branch wakes the GPU's margin tiles at once with no call following (the rule before the squares
    /// fix's second part); with WaterCoreGpu::s_surfaceOnlyOffForTest, P7's deterministic red
    static inline bool s_tileWakeWithoutCallForTest = false;
    /// 58.3: TEST ONLY - a sleeping volume with host surface writes queued keeps the asleep branch (no step, no surface-only call)
    static inline bool s_surfQueuedStaysAsleepForTest = false;
    /// 58.3: a record tile's rise is found when it is BUILT (against its field before), not by takeMotion scanning every record field
    /// (the first live frame after a lake's tiles were built scanned ~560k columns, ~4 ms). TEST ONLY: takeMotion scans them as before
    static inline bool s_recordMotionScanForTest = false;
    /// 58.3: TEST ONLY - a ripple layer's mask by the float lookup per lattice cell (the reference for buildRippleMask's integer walk)
    static inline bool s_rippleMaskByFloatForTest = false;
    /// 58.3: TEST ONLY - a tile wake's seed in its own blocking submission (the reference for the deferred seed)
    static inline bool s_seedDeferOffForTest = false;
    /// 58.3 TEST: lattice cells where volume id's ripple mask by the integer walk differs from the float lookup (-1 = no layer)
    long rippleMaskDiffersForTest(int id, long* dryCells = nullptr);   ///< dryCells: the reference mask's dry cells (the edges it holds)
    static constexpr float kRecordMotionMoveM = 0.015f;   ///< takeMotion's default threshold (a record tile is not passed one)
    /// L3 (41): how long a frame may spend freeing given-up kept buffers (ms); 41.4 item 3
    static constexpr double kKeptFreeMsPerFrame = 1.0;
    /// L3 (41): the release rule run now (also run by update) - orphans, beyond memoryM, over the cap; then the paced free
    void updateKeptMemory(double freeBudgetMs = kKeptFreeMsPerFrame);
    /// 32 / 36 (A2d): the shipped default - a body moving into a slept pond wakes it (A1's push then works in a pond that slept).
    /// Pinned by WaterWakeDefault.TouchingASleptPondWakesItByDefault.
    static constexpr bool kWakeOnTouchByDefault = true;
    /// 32: OFF = a slept volume stays in the record whatever touches it (the A/B control). One flag for the process, never saved,
    /// and NOT reset by a world load (an engine control, not world state): water_coupling echoes it next to the default.
    static inline bool s_wakeOnTouch = kWakeOnTouchByDefault;
    /// 51 S2 (owner 2026-11-02, water at scale): a slept pond larger than a patch wakes a PATCH round the disturbance, never whole -
    /// the simulated box is the disturbance's, so a lake of any size costs a patch. false = the whole-pond wake (before 51 S2).
    static inline bool s_patchWake = true;
    /// 58 item 2: a touch (a body, a blast) on GENERATED record water - the bake's spans, no slept box - makes a slept box over the
    /// record round it (generatedBoxFor) so the patch path runs as over a recorded lake; generated water woke nothing before. ON by
    /// default; off = the red control. Never a whole-box wake: a generated box only ever wakes patches.
    static inline bool s_generatedWake = true;
    /// 58.11: the edge blend - the live volumes that border the record (patch / reach / shore band) publish their drawn edge tops;
    /// the record's drawn surface within s_edgeBlendM of their boxes is lifted toward them (draw only). A look switch: ON by default since 58.17
    /// (the owner accepted w58_seen_patch_side_by_side.mp4, 2026-11-29).
    static inline bool s_edgeBlendOn = true;
    static inline float s_edgeBlendM = 3.0f;
    /// TEST ONLY (§58 goal, 2026-11-28): a border cell's top = its whole-metre mean (the rule before; the inflow edge's 90-102 mm)
    static inline bool s_edgeMeanAtBorderForTest = false;
    std::vector<EdgeProfile> edgeProfiles() const;
    /// 58.8: the far ripple's fields - a lake's record tiles carry its live patch's ripple slot (set with water_ripples {far: {on}})
    static inline bool s_farRippleTiles = true;   // ON with s_farRippleOn since 58.17
    int recordTilesWithRippleLayer() const { int n = 0; for (const auto& [k, t] : m_recordTiles) n += (t.wet && t.field.rippleLayer >= 0) ? 1 : 0; return n; }   ///< 58.8
    /// 58.5: TEST ONLY - record tiles drawn with no flow (u = w = 0: before 58.5; the red control of the record's current drawn)
    static inline bool s_recordFlowOffForTest = false;
    static constexpr int kGeneratedBoxTiles = 4;        ///< the box is the touch's 8 m record tile and this many each side (9 x 9 tiles, 72 m): strictly wider than a patch (k = 2)
    static constexpr float kGeneratedWakeLeadM = 2.0f;  ///< vertical reach above stored water used both to report a falling body and to accept its generated box
    static constexpr float kGeneratedMaxCurrent = 0.05f;   ///< m/s: record water faster than this is a river (a reach owns it) - refused, counted
    static constexpr int kGeneratedChecksPerCall = 16;  ///< bodies' columns read a call (a body not read this call is read the next: it is still falling)
    struct GeneratedWakeStats { long made = 0, refusedCurrent = 0, refusedOverlap = 0, dropped = 0, checks = 0; };
    const GeneratedWakeStats& generatedWakeStats() const { return m_genWake; }
    void resetGeneratedWakeStats() { m_genWake = {}; }
    int makeGeneratedBoxForTest(const glm::vec3& c, float bottomY, float topY) { return makeGeneratedBox(c, bottomY, topY); }   ///< TEST ONLY
    /// the box a touch at `c` (a body spanning [bottomY, topY]) would make over generated record water; false (and why, counted)
    /// when the column is dry there, a slept box or a live volume already holds it, the water runs (a river) or clipping left no room.
    /// A pure function of the touch's record tile, the record and the boxes present (world-aligned tiles: no chunk enters it)
    bool generatedBoxFor(const glm::vec3& c, float bottomY, float topY, glm::ivec3& lo, glm::ivec3& hi, bool count = true);
    static constexpr float kPatchMarginM = 2.0f;   ///< the patch's box reaches this far past the disturbance radius (the band ends inside it)
    static constexpr int kPatchMaxM = 64;          ///< two overlapping patches merge into one no wider than this; past it they are clipped apart
    /// 51.3: recorded tiles a volume wakes in one call (the margin's asks; nearest a live disturbance first, the rest the next call). A
    /// tile wake is one tile's span read, seed and upload (8-19 ms on the host, 27.19); the margin runs metres ahead of the waves
    static inline int s_tileWakesPerCall = 2;
    static inline int s_patchTileWakeCapForTest = 0;   ///< TEST ONLY: > 0 replaces a preparation job's shipped two-tile cap
    /// 58.10: tile seeds prefetched on a frame with no tile wake (one a frame: a recorded tile beside awake water, a queued wake
    /// first), used by the wake when still exact - the seed's fill + surface (~1.3 ms) and occupancy copy (~0.6) leave the wake frame
    static inline bool s_seedPrefetch = true;
    static constexpr int kSeedCacheMax = 6;   ///< seeds kept a volume (a tile grid ~72 x 72 x ny cells each)
    struct SeedPrefetchStats { long built = 0, hits = 0, misses = 0, dropped = 0, parallelBuilt = 0; double lastMs = 0.0, maxMs = 0.0, parallelMs = 0.0; };
    static inline SeedPrefetchStats s_seedPrefetchStats;
    static inline bool s_seedPrefetchIgnoreForTest = false;   ///< TEST ONLY: the wake builds its own seed even when one was prefetched
    static inline bool s_seedPrefetchCorruptForTest = false;  ///< TEST ONLY (the red): a used prefetched seed loses all wet cells
    /// 58.10: one tile seed built ahead (update() calls it on a frame that woke no tile; public for the parity test). Returns built.
    bool prefetchTileSeeds();
    /// TEST ONLY (51.3b control): any volume change makes every record draw tile stale (the rule before 51.3b)
    static inline bool s_drawStaleOnAnyBoxForTest = false;
    /// 51.4d TEST ONLY: a record tile wakes its water's WHOLE height into the scratch grid (the control of the top-only build)
    static inline bool s_recordTileWholeDepthForTest = false;
    static constexpr float kRecordTileDepthWindowM = 2.0f;   ///< 51.4d: a record tile wakes only this much below its lowest run top
    /// TEST ONLY (51.3b control): a patch's pool starts at the default kInitialSlots (grown as its tiles wake)
    static inline bool s_patchPoolUnsizedForTest = false;
    /// 51.9b: a patch's pool at its wake = this x the recorded bricks the S1 disc can wake (+ halo). 51.3b's 0.75 came from a rig
    /// without droplets (peak 0.72 of the count); live, and in the rig with droplets, the peak is 0.86-0.99 of the count - the pool
    /// grew once every splash (38-64 ms in one frame), DOUBLING to 1.5x (or the whole box, 665 MB). At 1.0 it holds the peak with
    /// no grow and less memory than the grown pool. Cost only: past it the pool still grows. Pinned by ASplashPatchsPoolNeverGrows.
    // Waking the complete inert disturbance area adds the horizontal halo around the
    // intersecting edge tiles.  The column-run estimate counts the vertical halo but not
    // that perimeter; 1.0 was measured 17% short and forced a 40-60 ms pool grow just
    // before impact.  Reserve that bounded perimeter with the patch instead.
    static constexpr double kPatchPoolFactor = 1.25;
    static inline double s_patchPoolFactorForTest = 0.0;   ///< TEST ONLY (the red of ASplashPatchsPoolNeverGrows): > 0 replaces kPatchPoolFactor
    /// TEST ONLY (51.3c control): a sleeping patch's record draw tiles are built BEFORE it is destroyed (its woken columns still its
    /// own - the tiles built dry there; the order before 51.3c)
    static inline bool s_patchSleepDrawFirstForTest = false;
    /// 58.3 item 1 (H3): a sleep with every tile of the box recorded reads no grid back (the volume holds no cells). TEST ONLY: read
    /// and write back as before (the parity's reference and the cost's red)
    static inline bool s_sleepReadsAllForTest = false;
    long sleepsAllRecorded() const { return m_sleepsAllRecorded; }
    /// 58.3 TEST: wake the recorded tile holding world (x, z) of volume id now, between frames (as an API write's wakeRecordedNear does)
    bool wakeTileAtForTest(int id, float x, float z);
    long sleepsByTiles() const { return m_sleepsByTiles; }
    int lastSleepTiles() const { return m_lastSleepTiles; }
    int lastSleepLiveTiles() const { return m_lastSleepLiveTiles; }
    /// TEST ONLY (57.8 controls): HeldOff - a retiring patch's tiles go live as they are built (beside its still-drawn surface: points
    /// drawn twice); GhostOff - the patch stops drawing at its write-back (its box's tiles not built yet: holes); GhostOwns - the
    /// tiles are built with the retiring patch still an owner of its columns (built dry: 51.3c's defect, and T4's red)
    static inline bool s_handoverHeldOffForTest = false, s_handoverGhostOffForTest = false, s_handoverGhostOwnsForTest = false;
    static inline bool s_handoverFreesAtOnceForTest = false;   ///< TEST/bench (57.8 H2's control): the patch's buffers freed in the switch frame
    /// 57.8: how many fields draw water at (x, z) - every field, as the renderer meshes each on its own (1 = right, 0 = a hole,
    /// 2+ = a point drawn twice)
    int drawnClaimsAtWorld(float x, float z) const;
    /// 58.3 (the owner: "squares of non rendered water"): woken tiles drawn by NOBODY this frame - a seed on a field the renderer draws
    /// from the GPU mesh (gpuDrawn) that no submitted call has carried yet (the record stopped drawing the tile at its wake). Counted
    /// after update + surfaceFields, as the renderer would draw. The claims count above cannot see it (the host field holds the seed)
    int seedsUndrawn() const;
    uint64_t callsSubmittedForTest(int id) const;
    /// 57.8 T4: the live record tiles over [lo, hi] against tiles built fresh now (the one-frame path's build): columns that differ
    long recordTilesDifferFromFreshForTest(const glm::ivec3& lo, const glm::ivec3& hi);
    int retiringCount() const { return static_cast<int>(m_retiring.size()); }
    /// 51.3b: the slot count the last patch's pool started with (0 = the default kInitialSlots)
    size_t lastPatchSlots() const { return m_lastPatchSlots; }
    static inline bool s_refuseWindowsForTest = false;   ///< 33 (A2g) TEST: every pressure ask refused as over budget (forces the fallback)
    /// 39.4 (A2f look preview) TEST: a touched slept pond wakes this many seconds after the first touch, not at once - what step 2's
    /// wake built across frames would look like (the body reads the record meanwhile). The wake still runs whole when it fires (the
    /// stall moves, it does not shrink). Blasts (wakeSleptNear) still wake at once. 0 = shipped behaviour; never saved, echoed.
    static inline double s_wakeDelaySForTest = 0.0;
    /// 39.7 TEST: a wake's create uploads its empty grid as before step 1e (the seed's upload follows at the first step) - the
    /// control the single-upload wake is compared with, byte for byte
    static inline bool s_wakeUploadsTwiceForTest = false;
    /// 39.10 TEST: the frame after an upload downloads the grid before drawing its surface on the CPU, as before (the control)
    static inline bool s_uploadFallbackSyncsForTest = false;
    /// 40.1 item 7 (L5's red) TEST: the WRONG distance saving L5 must catch - recorded water farther than s_locality.drawM from the
    /// water's viewer reads DRY to debris, and a slept pond that far never wakes (a woken one would read wet again and lift a sunk
    /// block: a rise, the owner's rule). A wood block in a far pond then sinks to the bed; nothing rises. Never saved; echoed.
    static inline bool s_testFarRecordDry = false;
    /// true when the test switch is on and the box [lo, hi] (x, z) lies beyond the record's drawn reach from the water's viewer
    bool farRecordDryForTest(const glm::vec2& lo, const glm::vec2& hi) const {
        return s_testFarRecordDry && WaterLocality::horizontalDistanceSqToBox(m_view, lo, hi) > s_locality.drawM * s_locality.drawM;
    }
    /// 34 (A2h, owner 2026-10-25: "keep the more chaotic feature as a turn on, but not by default"): the shipped default of debris
    /// DISPLACEMENT (20 - a moving body rasterized into the volume, shoving its water: heaving waves, thrown water, rocking). Off, the
    /// ripple layer (22) still draws the small splashes and rings; the slept-pond wake does not depend on it. The editor's
    /// water_coupling {displace} starts from this; pinned by WaterDisplaceDefault.ItIsOnByDefault. ON since 2026-10-29 (44.6: the
    /// owner preferred it in a2h's video, "On, but measure first" - measured, and gated by size and budget, WaterDisplaceGate).
    static constexpr bool kDisplaceByDefault = true;
    static constexpr double kWokenNoSleepS = 2.0;   ///< 32: a woken volume does not sleep again for this long (it woke still: the body
    static inline double s_wokenNoSleepSForTest = -1.0;   ///< TEST ONLY: >= 0 replaces the steady-clock grace
                                                    ///< that woke it is still falling in, and re-sleeping first would wake it again)
    /// 27.21 TEST ONLY (the red control): the signature leaves out the fields' versions - moving water keeps stale debris tiles.
    static inline bool s_signatureIgnoresVersionForTest = false;
    /// 26.20 measurement: the same column's top run over its WET sub-columns - the mean, the lowest and the highest top, and how
    /// many sub-columns are wet. A depth gauge reads the mean; the highest (columnWater's) reads a sloped or rippled surface high.
    struct ColumnSurfaceStats { float mean = 0.0f, lowest = 0.0f, highest = 0.0f; int wet = 0, sub = 0; };
    bool columnSurfaceStats(int wx, int wz, ColumnSurfaceStats& out) const;
    /// 26.20 measurement: the water IN world voxel column (wx, wz) as a depth (m^3 over its 1 m^2) - the quantity a mass
    /// gauge reads, not a surface. Reads a GPU volume back (rate-limited to once a second in realtime): a debug cost.
    bool columnMassDepth(int wx, int wz, double& depthM);
    /// Measurement (the spiky stone, 2026-10-18): the cells of the sub-column at world (x, z) - water fill f and body fraction s,
    /// bottom-up from the grid's floor at world y0. A GPU read-back - debug only.
    bool columnCells(float wx, float wz, std::vector<glm::vec2>& fs, float& y0, float& h);
    /// §27 W1 step 0 measurement: where a volume's water is - in air, inside ground (a seed that ignored occupancy), in cells of
    /// unknown occupancy, and above a full cell. m^3. A whole-volume GPU read-back - debug only.
    struct Census { double massM3 = 0, inAirM3 = 0, inSolidM3 = 0, inUnknownM3 = 0, overFullM3 = 0, recordM3 = -1; long wetCells = 0, inSolidCells = 0, inUnknownCells = 0, overFullCells = 0; glm::vec4 sentinel{0.0f}; };   ///< recordM3: the record over the volume's box, read in the same call (-1 = no reader)
    bool census(int id, Census& out);
    /// Measurement (20, M2): the drawn surface of the volume sub-column under world (x, z) from the last
    /// surfaceFields(): `level` = the top of the run that starts lowest (the pond itself), `top` = the highest
    /// run's top (a splash thrown above it). False when no volume owns the column or it is dry.
    bool surfaceAtWorld(float x, float z, float& level, float& top) const;
    /// 27.15: what the renderer DRAWS at (x, z) - every field (the volumes' and the record tiles'), as the surface tiler meshes
    /// each on its own: the highest drawn top (false = no field draws water here - a hole), and whether a live volume holds
    /// the column in its record (recorded = 1).
    bool drawnAtWorld(float x, float z, float& top, bool& recorded) const;
    /// 51.4 S3: the far SKIN - recorded water beyond the record tiles drawn as coarse surface fields on clipmap rings (WaterSkin.h).
    /// The renderer's only: never in surfaceFields(), so no body or probe reads it (30.0b rule 2). Refreshes on each call (a budget
    /// of chunk-column summaries, nearest first; the fields only when the view, the summaries or the volumes moved). Ships OFF.
    using SkinSettings = WaterSkin::Settings;
    static inline SkinSettings s_skin;
    static constexpr int kSkinYLo = WaterSkin::kYLo, kSkinYHi = WaterSkin::kYHi;
    const std::vector<const WaterSurfaceField*>& skinFields();
    bool skinDrawnAtWorld(float x, float z, float& top, int* claims = nullptr) const { return m_skin.drawnAt(x, z, top, claims); }
    const WaterSkin::Stats& skinStats() const { return m_skin.stats(); }
    /// 51.4 step 2: chunk columns with no resident chunk are summarized from the generator, on the skin's worker (WaterSkin.h)
    void setSkinGeneratorSource(WaterSkin::GeneratorFactory factory, WaterSkin::GeneratorFactory sampled = nullptr) {
        m_skin.setGeneratorSource(std::move(factory), s_skin.generatorThreads, std::move(sampled));
    }
    bool hasSkinSampledSource() const { return m_skin.hasSampledSource(); }
    bool hasSkinGeneratorSource() const { return m_skin.hasGeneratorSource(); }
    /// 51.16: the generator summaries' per-world cache file (WaterSkin::setGeneratorCache); empty path = off
    void setSkinGeneratorCache(const std::string& path, uint64_t key) { m_skin.setGeneratorCache(path, key); }
    void flushSkinGeneratorCache() { m_skin.flushGeneratorCache(); }
    const WaterSkin::GenCacheStats& skinGenCacheStats() const { return m_skin.genCacheStats(); }
    /// 51.4f: the world's stored (edited) chunks - a non-resident chunk column's water there is the store's, not the generator's
    using SkinStoredChunks = std::function<void(int, int, int, int, std::vector<glm::ivec3>&)>;
    using SkinStoredRuns = std::function<void(int, int, int, std::vector<ColumnRuns>&)>;
    void setSkinStoredChunks(SkinStoredChunks list, SkinStoredRuns runs) { m_skinStoredList = std::move(list); m_skinStoredRuns = std::move(runs); }
    bool skinCellForTest(int cx, int cz, SkinCell& out) const { return m_skin.cellAt(cx, cz, out); }
    const SpanReader& skinReaderForTest() const { return m_spanReader; }
    /// 27.18: the water the world's record (chunk spans) holds in a voxel box, m^3 (-1 with no span reader) - a create over it
    /// that does not seed from it would book the same water twice (27.14 finding 3)
    double recordedWaterIn(const glm::ivec3& lo, const glm::ivec3& hi) const;
    int dryRecordedColumns() const;   // 27.16: recorded-tile columns a volume's field draws as dry (walls) - 0 when correct
    /// Measurement (21.7 S1): every DETACHED run of water in every fill volume now (WaterDroplets.h) - world
    /// position of its bottom cell's centre, its water (m^3), length and whether it is isolated. A GPU volume
    /// is read back (two submit-and-waits): a debug cost, called only while `water_jet_scan` records.
    struct JetRun { glm::vec3 bottom{0.0f}; float volume = 0.0f, sumF = 0.0f; int cells = 0; bool isolated = false; };
    std::vector<JetRun> scanDetachedRuns();

    // ── 21: the droplet crown (WaterDroplets.h) ─────────────────────────────────────────────────
    /// 51.11 (the owner's decision, 2026-10-11): droplets are COSMETIC. Water the grid cannot hold (scraps, spray off a fast-rising
    /// surface) is SHOWN as droplets every tick; they fly (gravity, air drag) and land on the water or ground of their own volume,
    /// where a landing kicks the ripple layer. They carry no water: the grid keeps it (a scrap falls down its own column the same
    /// tick, WaterDroplets.h). A volume with droplets in flight does not auto-sleep (its rings are still coming); sleep, destroy and
    /// a world reset just drop them.
    struct DropletStats {
        // size: a droplet's edge as a fraction of the volume's cell. 1 = one production cell (12.5 cm).
        // The owner's pick, 2026-10-18 (tools/water_splash_variants_video.py: 375 droplets at a 1 m stone's peak against
        // 11,304 at the old 1/9 - "way too round and numerous"); the burst stays isotropic (DropletPool::s_lateralSpread 1).
        bool on = true; float size = 1.0f; int alive = 0;
        double bornM3 = 0.0, landedM3 = 0.0, refusedM3 = 0.0;   // the volume SHOWN (51.11: no water moves with a droplet)
        long births = 0, landings = 0; int scraps = 0, sprays = 0;   // scraps / sprays: CPU volumes (the GPU counts per column record)
    };
    void setDroplets(bool on) { m_dstats.on = on; }
    /// Droplet edge as a fraction of the volume's cell (21.11 default 1); clamped [1/27, 1] where it is used (DropletPool::spawn).
    void setDropletSize(float k) { m_dstats.size = k; }
    /// Test hook (D-T4): lower the pool cap; a refused birth is shown by no droplet (counted).
    void setDropletCap(size_t c) { m_pool.setCap(c); }
    const DropletStats& dropletStats() { m_dstats.alive = static_cast<int>(m_pool.droplets().size()); return m_dstats; }
    /// Droplet cubes for the renderer (xyz centre, w edge), rebuilt every update.
    const std::vector<glm::vec4>& dropletDrawList() const { return m_dropletDraw; }

    // ── 22: ripples (RippleLayer) ─────────────────────────────────────────────────────────────────
    /// Every wet body this frame (moving or resting) - the bodies crossing the surface drive the ripple layer with
    /// the sharp-edge remainder of their footprint (22.3.2), floaters bobbing included (they do not displace: M2's gate).
    void setRippleBodies(std::vector<MovingSolid> bodies) { m_rippleBodies = std::move(bodies); }
    /// slopeHist: water cells by facet slope |grad r| (the shader's central difference, 22.4), bin edges kSlopeEdges -
    /// bin i counts slopes in [edge[i-1], edge[i]), the last bin everything from the top edge up (22.11).
    static constexpr int kSlopeBins = 12;
    static constexpr float kSlopeEdges[kSlopeBins - 1] = {0.05f, 0.1f, 0.2f, 0.3f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f, 3.0f, 5.0f};
    /// L2 (43.3 item 5): slotsHeld / waiting (ponds within reach without a free slot, this frame), made / dropped (layers, the
    /// session; dropped counts the rule's drops - a layer that goes with its volume is not counted), gpuStates (RippleGpu's device
    /// states held), windowSide (the derived side with the reach on; else rippleWindowCells)
    struct RippleStats { bool on = true, smooth = false; int layers = 0, awake = 0, refused = 0; long cells = 0, kinematicCells = 0, impulses = 0, kinematicCellsTotal = 0;   /* 48: the session total (kinematicCells is per step) */ double ms = 0.0; float maxAbs = 0.0f;
                         int slotsHeld = 0, waiting = 0, gpuStates = 0, windowSide = 0; long made = 0, dropped = 0;
                         float maxSlope = 0.0f; long slopeHist[kSlopeBins] = {};
                         float breakSlope = RippleLayer::kBreakSlope;   ///< 22.12 B1 (0 = off, the A/B control)
                         double brokenM3 = 0.0;                         ///< height the limit removed, summed over the run (m^3)
                         bool gpu = false;                              ///< 25.34: the layers stepped on the GPU this frame
                         double gpuMs = 0.0, gpuWaitMs = 0.0, gpuRecordMs = 0.0, gpuCollectMs = 0.0; int gpuDispatches = 0, gpuLayers = 0;
                         uint64_t gpuStageSampleId = 0;
                         double gpuStageWholeMs = 0.0;
                         double gpuStageSetupMs = 0.0, gpuStageAdvectMs = 0.0, gpuStagePropagationMs = 0.0;
                         double gpuStageComponentsMs = 0.0, gpuStageSlopeLimitMs = 0.0, gpuStageReadbackMs = 0.0;
                         int handingOver = 0; long handovers = 0; float lastHandoverS = 0.0f; };   ///< A12 (45.1): layers fading now; hand-overs begun (session); the last one's start to the rings' sleep (s)
    /// A12 (WaterCore.md 45.1) - the rings hand over before a pond sleeps: once the volume's own test says asleep and the rings'
    /// largest height is under `heightM`, they fade as e^(-a t) with a = ln(heightM / kSleepHeight) / seconds, so they reach
    /// the 0.2 mm sleep height in `seconds` and the pond sleeps. heightM 0 = off (today: the pond waits for the rings).
    struct RippleHandover {
        static constexpr float kHeightMmDefault = 1.5f;   ///< ON since 2026-10-29 (the owner: "sure", 45.5; L5 passed with it, 45.2)
        static constexpr float kHeightMmMin = 0.3f, kHeightMmMax = 5.0f;   ///< at or under the 0.2 mm sleep height the fade could never start
        static constexpr float kSecondsDefault = 1.5f, kSecondsMin = 0.25f, kSecondsMax = 10.0f;
        float heightM = kHeightMmDefault * 1e-3f, seconds = kSecondsDefault;
        float rate() const { return heightM > RippleLayer::kSleepHeight ? std::log(heightM / RippleLayer::kSleepHeight) / seconds : 0.0f; }
    };
    void setRippleHandover(const RippleHandover& h) { m_handover = h; }
    const RippleHandover& rippleHandover() const { return m_handover; }
    /// Measurement only (22.11): pin every layer to a uniform tilt - slope (rise per run) toward azimuth (degrees,
    /// 0 = +x, 90 = +z) - instead of stepping it, so one frame shows exactly one facet tilt. slope < 0 = off.
    struct RipplePattern { float slope = -1.0f, azimuthDeg = 0.0f; };
    void setRipplePattern(const RipplePattern& p) { m_rpattern = p; }
    const RipplePattern& ripplePattern() const { return m_rpattern; }
    void setRipples(bool on) { m_rstats.on = on; }
    void setRippleSmooth(bool on) { m_rstats.smooth = on; }
    void setRippleBreakSlope(float s) { m_rstats.breakSlope = s; }
    /// 25.34: step the ripple layers on the GPU (asynchronous, one frame late) or the CPU. On by default when initGpu made
    /// the device; turning it off pulls every layer's levels back first, so the CPU continues exactly where the GPU was.
    void setRippleGpu(bool on);
    bool rippleGpuOn() const { return m_rgpuOn && m_rgpu && m_rgpu->ready(); }
    /// 25.34: a layer steps on the GPU only from this many lattice cells - below it the GPU's fixed cost per frame (record,
    /// uploads, readback) outweighs the arithmetic. Measured 2026-10-12: the pond bench's layer 0.137 ms CPU vs 0.238 ms
    /// GPU; the creek's 384 x 54 window (20,736 cells) 0.57 ms CPU vs 0.35 ms GPU.
    static constexpr int kRippleGpuMinCells = 8192;
    bool rippleGpuAvailable() const { return m_rgpu && m_rgpu->ready(); }
    long ripplePipelinesBuiltForTest() const { return m_rgpu ? m_rgpu->pipelinesBuilt() : -1; }   ///< 58.3
    const std::string& rippleGpuError() const { return m_rgpuErr; }
    /// 24.7 pond friction (1/s) for every volume, now and created later.
    void setPondFriction(float perSecond) { m_pondFriction = std::max(0.0f, perSecond); for (auto& av : m_avs) av->solver->setPondFriction(m_pondFriction); }
    float pondFriction() const { return m_pondFriction; }
    /// 26.21: the session's volume correction (applied to every volume now and to new ones)
    void setVolumeCorrection(float seconds, float band) { m_vcTime = std::max(0.0f, seconds); m_vcBand = std::clamp(band, 0.0f, 1.0f); for (auto& av : m_avs) av->solver->setVolumeCorrection(m_vcTime, m_vcBand); }
    float volumeCorrectionTime() const { return m_vcTime; }
    float volumeCorrectionBand() const { return m_vcBand; }
    const RippleStats& rippleStats() const { return m_rstats; }
    /// 25.34: the SHAPE stats (max |r|, max slope, the slope histogram) are measurement only - computed when asked (the
    /// water_ripples route), not every frame (0.15 ms per frame on the creek window, measured).
    void refreshRippleShapeStats();
    static constexpr int kRippleMaxCells = 512;   ///< per axis (a 57 m pond); a larger volume gets no layer - refused, counted (22.5)
    static constexpr int kRippleMaxLayers = 4;    ///< the renderer's atlas holds four 512 x 512 layers
    /// The layers by SLOT (kRippleMaxLayers entries, null = none); a field's rippleLayer is its volume's slot (L2, 43.3 item 2: was
    /// the volume's index, so a ninth volume never drew its ripples).
    std::vector<const RippleLayer*> rippleLayers() const;
    /// L2 (43.2): the draw's fade - (viewer x, viewer z, near, far); far < 0 = no fade (the reach off, or ripples off)
    glm::vec4 rippleFade() const;
    /// L2: who holds which slot (volume id, its layer's origin and side in lattice cells)
    struct RippleSlotInfo { int slot = -1, volumeId = 0; glm::ivec2 origin{0}; int nx = 0, nz = 0; };
    std::vector<RippleSlotInfo> rippleSlots() const;
    /// Measurement-only twin of water_surface.frag diagnostic 9. It samples the surfaces that the
    /// renderer is given, rasterises them onto the canonical 1/8 m water lattice, and returns every connected
    /// component above the caller's raw threshold. Nothing is classified as "source" or "remote"
    /// here: distance is evidence attached by the caller, never a reason to discard a component.
    struct DisturbanceComponent {
        enum class Channel : uint8_t { Physical, Ripple, Flow } channel = Channel::Physical;
        glm::vec3 centroid{0.0f};
        glm::vec3 peakWorld{0.0f};
        glm::vec2 boundsMin{0.0f}, boundsMax{0.0f};
        float peakRaw = 0.0f;       ///< slope for physical/ripple; m/s for flow
        float peakDisplay = 0.0f;   ///< diagnostic-9 signal before its 0.035 black floor
        float areaM2 = 0.0f;
        int cells = 0;
    };
    struct DisturbanceSnapshot {
        float pitch = RippleLayer::kPitch;
        int nx = 0, nz = 0;
        std::vector<DisturbanceComponent> components;
    };
    DisturbanceSnapshot measureDrawnDisturbances(const glm::vec2& centre, float radiusM,
                                                 float physicalSlopeThreshold,
                                                 float rippleSlopeThreshold,
                                                 float flowMpsThreshold) const;
    /// Measurement-only view of the host-side partial-wake decision at exact world points. No GPU
    /// readback is performed. `transition` is +1 for frozen->awake, -1 for awake->frozen, 0 otherwise.
    struct WakeColumnState {
        bool inVolume = false;
        int volumeId = 0, bx = 0, bz = 0;
        glm::vec2 boundsMin{0.0f}, boundsMax{0.0f};
        uint64_t serial = 0;
        int quiet = 0, transition = 0;
        bool frozen = false, explicitWake = false, moving = false, awake = false;
        bool recorded = false, energyQuiet = false, wakeAll = false;
        bool partialWake = false, retiring = false;
    };
    std::vector<WakeColumnState> wakeColumnStates(const std::vector<glm::vec2>& points) const;
    /// 44.5 TEST: volume `id`'s bodies' fields on the device (dense, 4 floats a cell: s, q, wake, ledger) and the CPU solver's wake
    bool readSolidsForTest(int id, std::vector<float>& device, std::vector<float>& cpuWake);
    /// TEST: a droplet's impulse (RippleLayer::addImpulse, as a landing applies it) into every layer over world (x, z); the
    /// layers that took it. On a production 1/8 m volume the grid holds a body itself, so the kinematic remainder is 0 - a test needs this.
    int kickRipplesForTest(float x, float z, float impulse) {
        int n = 0;
        for (auto& av : m_avs) if (av->ripple) { av->ripple->addImpulse(x, z, impulse); ++n; }
        if (m_riverLayer) { m_riverLayer->addImpulse(x, z, impulse); ++n; }   // 54.4
        return n;
    }
    /// E2 (docs/WaterCore.md 19.6): where the water is still MOVING since the last call - per volume, a
    /// sphere (world centre, radius) around the columns whose surface has moved more than `moveM` from
    /// where it last counted as moved (a held reference: sub-mm jitter never adds up, a real slosh does,
    /// and calm water stops reporting). Sleeping debris inside it must wake (a floater frozen while its
    /// water moves hangs in air or sinks into the water). Reads the last surfaceFields(). Surface FLOW is
    /// reported in the stats but does not count: the top-cell velocity of a still pond reads 0.08-0.10
    /// m/s on GPU (19.6, logged) while its surface moves < 1 mm.
    /// moveM 1.5 cm: a piece frozen while its water moves less than that is off by ~5% of a 1/3 m voxel - not
    /// visible; 5 mm tripped forever on the floaters' own stirring (live: 0-2 columns per sample, 20 s).
    std::vector<std::pair<glm::vec3, float>> takeMotion(float moveM = 0.015f);
    /// The last takeMotion(): largest per-column rise/fall (m) and surface flow (m/s), columns over each bar.
    struct MotionStats { float maxRise = 0.0f, maxFlow = 0.0f; int riseCols = 0, flowCols = 0, spheres = 0; float lastRadius = 0.0f;
                         int hostFields = 0, hostVolumeFields = 0; long hostCols = 0; };   ///< 58.3: what the host scanned this call (fields, of them a volume's, columns)
    struct MotionScanMax { int fields = 0, volumeFields = 0; long cols = 0; };   ///< 58.3: the most one takeMotion scanned on the host since a reset
    static inline MotionScanMax s_motionScanMax;
    const MotionStats& motionStats() const { return m_motionStats; }
    /// 26.30 step 3: the last update()'s CPU by part (ms): occupancy refresh, the volumes' steps, droplets, ripples
    struct UpdateCpu { double occupancy = 0, step = 0, prefetch = 0, droplets = 0, ripples = 0, sleep = 0;
                       double stepCall = 0, births = 0;                                  // of step: the GPU call, the births read
                       double rCollect = 0, rMask = 0, rLayer = 0, rSubmit = 0;          // of ripples: collect, the mask, the layer's step, submit
                       double rRiverCopy = 0, rRiverReach = 0, rRiverForce = 0, rRiverBodies = 0, rRiverCount = 0;
                       double residency = 0, kept = 0, retiring = 0;                    // 58: work before the realtime return
                       double generatedCleanup = 0, pipelineWarm = 0, patchPump = 0; };
    const UpdateCpu& updateCpu() const { return m_updateCpu; }
    /// GPU calls collected during this update. Device/record values describe the identified call;
    /// fenceWait and hostCollect are CPU time paid by THIS frame while collecting it. A call is
    /// counted once even though async step() continues returning its last result until another
    /// call completes.
    struct GpuFrameTiming {
        int calls = 0, ticks = 0, dispatches = 0;
        uint64_t firstCallId = 0, lastCallId = 0;
        double device = 0, fenceWait = 0, hostCollect = 0, hostRecord = 0, submitToCollect = 0;
        double inFlightBeforeWait = 0, queueBeforeDevice = 0;
    };
    const GpuFrameTiming& gpuFrameTiming() const { return m_gpuFrameTiming; }

    static constexpr size_t kMaxCellsPerVolume = 2'000'000;   ///< CPU reference ceiling (§15.4)
    static constexpr size_t kMaxCellsPerGpuVolume = 16'000'000;   ///< 27.23 W1d: a GPU fill volume - its CPU mirror's ceiling until W1d.3
    static bool snapCellSize(float requested, float* snapped);  ///< canonical pitch plus legacy saved/test pitches
    /// Phase D (16.4): the world voxel boxes of every live volume (awake or not - a volume draws its
    /// own surface until it is destroyed), and a revision that changes on create/destroy, so the
    /// span render grid can leave those columns to the volume and rebuild when the set changes.
    const std::vector<std::pair<glm::ivec3, glm::ivec3>>& volumeBoxes() const { return m_boxes; }
    uint64_t avRevision() const { return m_avRevision; }

private:
    struct Av {
        int id = 0;
        float h = 1.0f;
        int per = 1;                       ///< cells per voxel per axis
        glm::ivec3 minVoxel{0}, maxVoxel{0};
        std::string transport;
        std::unique_ptr<WaterGrid> grid;
        std::unique_ptr<WaterSolver> solver;
        std::vector<Occ> occCache;         ///< per grid cell, refreshed when dirty
        bool occDirty = true;
        uint64_t occRevision = ~0ull;   // pack revision the cache was sampled at
        uint64_t occGen = 0;            ///< 58.10: bumped by every write to occCache (a prefetched tile seed holds only at its generation)
        /// 58.10: a recorded tile's seed built ahead of its wake (the tile grid seeded from the runs + its surface) - a pure function of
        /// the grid's spec, its occupancy and the runs; used by the wake only when all three are unchanged (bit-identical to building it)
        struct SeedCache { int tx = 0, tz = 0; glm::ivec3 origin{0}, dims{0}; uint64_t occGen = 0; std::vector<ColumnRuns> runs; std::unique_ptr<WaterGrid> g; WaterSurfaceField sf; WaterCoreGpu::SeedNeed need;
                           bool deviceSeeded = false; };
        std::vector<SeedCache> seedCache;
        struct SeedAhead { std::vector<std::pair<int, int>> tiles; std::future<std::vector<SeedCache>> job; };
        std::vector<SeedAhead> seedAhead;   ///< L14: patch seeds built during the upload wait, before any record tile can wake
        int brickHeightReq = 0, groundBricksReq = -1; long cellsReq = 0;   // L4 (42): create's GPU options, for buildGpu
        StepReport last;
        double residueDropped = 0.0;   // cumulative
        std::string backend = "cpu";
        WaterCoreGpu::Volume* gpuVol = nullptr;
        bool gpuDirty = true;          // the grid (fills, velocities or occupancy) is newer than the GPU copy
        GpuStepStats gpuLast;
        uint64_t gpuTimingCallId = 0;      ///< last call included in m_gpuFrameTiming
        // §27 W1b: 8 m tiles (world-aligned: 9 brick columns = 8 voxel columns) recorded into / woken from the record
        bool recordTiles = false;
        float tallBand = 0.0f;           // 27.22: the fine band (m); 0 = off
        float tallRestY = std::numeric_limits<float>::quiet_NaN();   // 27.22: the rest level (world m), taken while the water sleeps
        std::string tallReason;          // 27.22
        long tallOffs = 0;               // 27.22d: times the rules turned the tall cells off (with the reason)
        long writesInPlace = 0, writesRoundTrip = 0;   // 27.23 W1d.2: impulses / blasts applied on the device vs through the CPU mirror
        double tallRestArea = 0.0;       // 49 item 2: the WET area (m^2) at the rest read - the re-read tolerance is half a cell over it
        uint64_t tileMassMovedCall = 0;  // 51.3: the call count when a tile last woke / recorded (its water moved between the record and the cells)
        double tallRestMass = 0.0;       // 27.22d: the water (m^3) when the rest level was read - a change of more than half a cell over
                                         // the surface (water added or taken) means a new rest level
        float tallDrop = 0.0f;           // 27.22d: metres the floor sits below rest - B after troughs (back to 0 at the next rest)
        std::string tallLastOff;         // 27.22d
        double recordedM3 = 0.0;
        std::vector<std::pair<int, int>> recordedTileList;   ///< tile (x, z) indices in the record now
        /// The highest authoritative stored run in each 1 m column while its tile is recorded.
        /// A generated patch owns its box one frame before any tile wakes; these markers keep that
        /// adopted field readable without depending on the camera-local record draw cache.
        std::map<std::pair<int, int>, std::pair<float, float>> recordedSurfaceRuns; ///< column -> {bottom, top}
        std::vector<std::pair<int, int>> pendingTileWakes;   ///< tiles whose wake 51.3's pace held back - woken at a later call (51.11: landings no longer wake tiles)
        int tileWakeCap = 0;   ///< 58.3: > 0 - at most this many tile wakes a call; 0 = s_tileWakesPerCall
        std::map<std::pair<int, int>, uint64_t> tileAskedAt;   ///< 58.3 measurement: the call a queued tile was first asked for
        std::map<std::pair<int, int>, double> tileChangedAt;   ///< §50 W1g measurement: when each tile last recorded or woke (steady s)
        std::map<std::pair<int, int>, float> tileFrozenSeconds;   ///< s each tile has had every stored column frozen (counted here: a
                                                             ///< body whose columns all froze is asleep and runs no call to count them)
        long tilesRecorded = 0, tilesWoken = 0, tilesWokenByWrite = 0;
        int tilesHeldByNeighbours = 0;   ///< §50 W1g.1: tiles held back by an awake neighbour (the last record pass)
        double lastRecordMs = 0.0, lastWakeMs = 0.0;
        float lastRecordSpreadMm = 0.0f, recordSpreadMmMax = 0.0f;   ///< the recorded tile's surface spread inside a 1 m column (mm)
        float recordJumpMmMax = 0.0f;   ///< the largest |surface woken from the record - surface the tile had| (mm; s_measureRecordJump)
        double carryBodyM3 = 0.0, carryRateM3 = 0.0, carryFlowM3 = 0.0, carryParkedM3 = 0.0;   // 26.32: the over-full carry since the volume was made (m^3)
        double gpuUploadMs = 0.0; int gpuUploads = 0;   ///< 26.18: the last re-read's time, and how many
        double occRefreshMs = 0.0;                      ///< 26.18: the last occupancy re-sample of the box, ms
        long occFullRefreshes = 0, occLocalRefreshes = 0, occCellsResampled = 0, occCellsChanged = 0;   ///< 26.19
        double gpuPatchMs = 0.0; int gpuPatches = 0;    ///< 26.19
        int gpuSweeps = kGpuSweeps;
        bool gpuStale = false;         // the GPU copy is newer than the grid (a step ran, no download yet)
        double gpuLastDownloadSec = -1.0;
        bool autoSleep = true;         // Phase D
        double noSleepBefore = 0.0;    // 32: a woken volume's grace (steady seconds) - auto-sleep waits for it
        bool isPatch = false;          // 51 S2: a PATCH of a slept pond (its box a disturbance's disc, the pond stays slept around it)
        bool isReach = false;          // 54.2 W5.2: a river REACH (boundaries from the record; released by releaseRiverReach)
        bool isShoreBand = false;      // 55.4 W6.2a: a SHORE BAND (swell columns from the sea; released by the sea rule)
        std::map<std::pair<int, int>, float> shoreSea;   // 55.4: the band's world columns that held SEA when made -> the still level (world m)
        std::set<std::pair<int, int>> shoreDry;          // 55.4: ... that held no water when made
        glm::ivec3 patchParentLo{0}, patchParentHi{0};   // 51 S2: the slept box it belongs to
        double seededMass = 0.0;
        std::map<std::pair<int, int>, std::vector<float>> seededRunBottoms;   ///< off-lattice record bottoms removed while a tile is live
        std::map<std::pair<int, int>, std::vector<float>> seededRunTops;      ///< prior local levels disambiguate solver-top vs mass-top after §66 exchange
        std::map<std::pair<int, int>, std::vector<uint64_t>> seededRunBedHashes;   ///< occupancy beside each saved bottom; only an unchanged bed may reuse it
        std::vector<WaterBodyTable::ColumnMass> seededColumns;   // per-column seed for the body credit
        WaterSurfaceField field;        // Phase F: the last surface field
        /// 27.15: a woken tile's surface drawn from its seed, re-applied over every GPU surface read until the surface comes from a
        /// call submitted after the seed (the read right after a wake is of the call before it: the tile drew nothing for a frame,
        /// and with the partial surface kept nothing for 0.4 s - holes in the pond, live)
        struct SeedPatch { int x0 = 0, z0 = 0, nx = 0, nz = 0; std::vector<SurfaceColumn> cols; uint64_t afterCall = 0; };
        std::vector<SeedPatch> seedPatches;
        uint64_t fieldStep = ~0ull;     // the step counter the field was built from
        uint64_t stepCount = 0;         // steps taken (CPU ticks or GPU calls)
        int deferredTicks = 0;          ///< 62.14 fixed ticks retained while the prior async call is busy
        uint64_t uploadedAtStep = ~0ull;   // 39.10: stepCount when the grid was last uploaded (the CPU grid is that state until a download)
        double fieldStepSec = -1.0;     // wall time of that step
        bool hadSolids = false;         // 20: fed bodies (or a wake) last frame - keep feeding until it clears
        std::unique_ptr<RippleLayer> ripple;  // 22: the sub-cell wave layer (null = none / refused); 26.13: a window following the camera
        uint64_t rippleMaskVersion = 0;       // 26.30 step 3: the field version the ripple mask was built from
        glm::ivec4 rippleMaskKey{0};          //   and the window (origin x/z, nx, nz)
        std::vector<uint8_t> rippleWet;       //   and which of the field's columns held water
        uint32_t rippleFrame = 0;             // 26.13: the forcing's hash frame (as a region's)
        bool rippleRefused = false;
        int rippleSlot = -1;                  // L2 (43.3 item 2): the renderer's slot this layer draws in (0..kRippleMaxLayers-1)
        bool rippleReachMade = false;         // L2: the layer was made under the reach rule (a switch either way remakes it)
        bool rippleHandingOver = false;       // A12 (45.1): the rings are fading before the pond sleeps
        double rippleHandoverStart = 0.0;     //   since (steady clock, s)
        bool hasPendingDeposit = false;
    };
    // 21: droplets
    DropletPool m_pool;
    DropletStats m_dstats;
    uint32_t m_dropletTick = 0;
    std::vector<glm::vec4> m_dropletDraw;
    // 22: ripples
    RippleHandover m_handover;   // A12 (45.1)
    RippleWind m_rwind;          // A12 v2 (45.3) prototype
    double m_rwindT = 0.0;       //   its clock (s)
    std::vector<MovingSolid> m_rippleBodies;
    RippleStats m_rstats;
    RipplePattern m_rpattern;
    bool m_rippleReachLast = WaterLocality::kRippleReachByDefault;   // L2: the rule the slots were last given under
    float m_pondFriction = SolverParams{}.pondFriction;   // 24.7
    float m_vcTime = SolverParams{}.volumeCorrectionTime, m_vcBand = SolverParams{}.volumeCorrectionBand;   // 26.21
    void stepRipples(float dt);
    void collectBirths(Av& av, float dt);          // after a step: births -> the pool
    void stepDroplets(float dt);                   // flight + landing for every volume
    Av* volumeById(int id) { for (auto& a : m_avs) if (a->id == id) return a.get(); return nullptr; }
    bool isAsleep(const Av& av) const { return av.backend == "gpu" ? av.gpuLast.asleep : av.solver->asleep(); }
    void refreshOccupancy(Av& av);
    uint64_t runBedHash(const Av& av, int vx, int vz, float bottomY) const;
    bool runTopForMass(const Av& av, int vx, int vz, float bottomY, double mass, float& topY) const;
    void anchorRunsToPrior(const Av& av, std::vector<ColumnRuns>& runs) const;
    Occ sampleOccupancy(const Av& av, const glm::ivec3& cellLocal) const;
    AvRecord record(const Av& av) const;
    void pullBoundaryTotals(Av& av);   ///< 54.2: the GPU's collected exchanges into the solver's list
    void pullSourceTotals(Av& av);   ///< 26.16: the GPU's collected source totals into the solver's list
    const Av* volumeAtVoxel(int x, int y, int z) const;

    WaterVoxelStateQuery m_state;
    CubeStateQuery m_cubeState;   // 51.3
    int m_occThreads = 1;   ///< 39: setStateQueryThreadSafe
    bool m_createLeavesUploadToStep = false;   ///< 39.7: set by wakeSlept around its create (the seed follows)
    struct KeptEntry { glm::ivec3 lo{0}, hi{0}; int handle = 0; };   ///< L3 (41): a slept box's kept GPU set (WaterCoreGpu handle)
    std::vector<KeptEntry> m_kept;
    int m_patchSpare = 0;       ///< 58 item 1: the kept patch set's handle (0 = none)
    int m_patchPrewarm = 0;     ///< L15: generated water's first patch set, allocated and cleared while the nearby record is idle
    std::unique_ptr<WaterGrid> m_gridSpare;   ///< 58 item 1: the last patch's host grid, cleared a slice a frame for the next patch
    size_t m_gridSpareCursor = 0; bool m_gridSpareClear = false, m_gridForCreate = false;
    static constexpr size_t kGridClearPerFrame = size_t(2) << 20;   ///< elements a frame (~8 MB of floats, ~1 ms)
    void releasePatchSpare();
    bool patchRecordNearView() const;
    void startPatchPrewarm();
    int m_adoptForCreate = 0;   ///< L3 (41): set by wakeSlept around its create: the kept set the new volume takes its buffers from
    size_t m_slotsForCreate = 0;   ///< L3 (41): ... and the slot count to start at (the set's); 51.3b: a patch's estimate
    size_t m_lastPatchSlots = 0;   ///< 51.3b: the slot count the last patch started with (0 = the default)
    KeptMemoryStats m_keptMem;
    SolidsRevisionQuery m_revision;
    SolidsChangesQuery m_changes;   // 26.19
    /// 26.19: re-sample only the cells of the changed boxes; patch what differs (grid, cache, GPU in place)
    void refreshOccupancyLocal(Av& av, const std::vector<SolidsChangeBox>& boxes);
    void releaseChangedSeedFloors(Av& av);
    std::unique_ptr<WaterCoreGpu> m_gpu;
    PressureWindowStats m_pwStats;   // 31: the last setPressureWindows
    std::vector<SleptVolume> m_slept;   // 32
    SleptWakeStats m_sleptWake;         // 32
    struct CreateSplit { double allocMs = 0.0, occMs = 0.0, solidsMs = 0.0, gpuMs = 0.0; long cells = 0; };
    struct SeedSplit { double spanReadMs = 0.0, occMs = 0.0, seedMs = 0.0; };
    CreateSplit m_createSplit;          // A2f: the last create()'s parts
    struct { double occCopyMs = 0.0, createVolumeMs = 0.0, uploadMs = 0.0; } m_createGpuSplit;   // A2f: create()'s GPU part, split
    SeedSplit m_seedSplit;              // A2f: the last seedFromSpans()'s parts
    SleptLoadStats m_sleptLoad;         // 35
    // 32: `lv` = per world column (lx + 32 lz) kRecordLevels floats: top1, bottom1, top2, bottom2, more (37; top1 -1e30 = dry)
    static constexpr int kRecordLevels = 5;
    struct RecordCol { uint64_t rev = ~0ull; double t = -1.0; uint64_t gen = 0; bool any = false; std::vector<float> lv;
                       uint64_t res = 0; };   // 32.4: the chunk column's residency signature at the read
    std::function<uint64_t()> m_resGlobal;
    std::function<uint64_t(int, int)> m_resColumn;
    uint64_t m_resGlobalSeen = 0;
    std::vector<glm::ivec2> m_recordChanged;
    RecordCacheStats m_recordCacheStats;
    mutable std::unordered_map<uint64_t, RecordCol> m_recordCols;
    mutable uint64_t m_recordGen = 0;
    const RecordCol& recordCol(int cx, int cz) const;
    int wakeSlept(size_t i);
    /// 51 S2: a disturbance at world `c` in slept pond i wakes a PATCH - a box of half-width (the disturbance radius + kPatchMarginM),
    /// snapped outward to the 8 m record tiles and clipped to the pond, seeded from the record; the pond stays slept. Inside a live
    /// patch it is a disturbance centre on it; overlapping one, the two merge (written back, the union woken, at most kPatchMaxM).
    /// Returns the patch's id, or -1 when the pond is no bigger than a patch (the caller wakes it whole, as before).
    int wakePatch(size_t i, const glm::vec3& c);
    bool patchBoxFor(const SleptVolume& sv, const glm::vec3& c, glm::ivec3& lo, glm::ivec3& hi) const;
    bool m_createKeepsSlept = false;   ///< 51 S2: create() leaves the slept boxes it overlaps (a patch's parent pond stays slept)
    // L4 (42): create() in its parts - a paced wake runs them in later frames, the immediate path in a row
    std::unique_ptr<Av> buildCpu(const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, float cellSize, const std::string& transport, std::string* err,
                                 const std::string& backend, int gpuSweeps, int brickHeight, int groundBricks, bool eraseSlept);
    bool buildGpu(Av& av, std::string* err);
    void applyNewVolumeDefaults(Av& av);
    void applySleptSettings(Av& av, const SleptVolume& sv);   ///< what wakeSlept set by id after create (partial wake, tall band, tiles)
    int adopt(std::unique_ptr<Av> av, bool applyDefaults);
    void eraseSleptOverlapping(const glm::ivec3& lo, const glm::ivec3& hi);
    double seedAv(Av& av, std::vector<ColumnRuns>* seeded = nullptr);
    std::chrono::steady_clock::time_point m_createT[4];
    struct WakeJob { glm::ivec3 lo{0}, hi{0}; SleptVolume sv; std::unique_ptr<Av> av; int stage = 0; uint64_t startTick = 0, dueTick = 0,
                     contactTick = 0; std::vector<ColumnRuns> seeded; uint64_t occRev = ~0ull; int keptHandle = 0; size_t keptSlots = 0;
                     float top = 0.0f; double ms = 0.0; bool forced = false; };
    std::vector<WakeJob> m_jobs;
    PacedStats m_paced;
    uint64_t m_physTicks = 0; double m_physTickS = 0.0;
    bool startWakeJob(size_t i, const std::vector<MovingSolid>& bodies, const std::vector<MovingSolid>* inBoxes);
    void dueFromBodies(WakeJob& j, const std::vector<MovingSolid>& bodies);
    void pumpWakeJobs();
    bool runWakeStage(WakeJob& j);   ///< false = the job ended (refused, empty, deferred, cancelled, or live)
    void endWakeJob(WakeJob& j);     ///< frees a job's half-built volume
    // 58.3: a patch built over frames (s_patchPace). One staging job per parent pond at a time (a second disturbance elsewhere in the
    // same pond finishes it first), so no two patches over the same water are ever in flight; the record is read at adopt and at the
    // tile wake (stages 4-5), never earlier, so a record changed while it built is read as it is then
    struct PatchHeld { int kind = 0; glm::vec3 at{0.0f}, dir{0.0f}; float radius = 0.0f, speed = 0.0f, upBias = 0.0f; };   ///< 0 impulse, 1 radial
    struct PatchSolidStorage { WaterSolver::PreparedSolidFields solver; std::vector<float> gpu; };
    struct PatchJob { glm::ivec3 parentLo{0}, parentHi{0}, lo{0}, hi{0}; SleptVolume sv; glm::vec3 centre{0.0f}; size_t slots = 0;
                      std::unique_ptr<Av> av; int id = 0, stage = 0, frames = 0; uint64_t dueTick = ~0ull; float top = 0.0f; double ms = 0.0;
                      bool forced = false, listed = false, first = true, waiting = false; int occRow = 0; std::vector<PatchHeld> held; std::vector<std::pair<int, int>> toWake;
                      uint64_t lastProbeTick = ~0ull; bool contactSeen = false;
                      // 58.3 item 1, the cold path (no spare): the host grid allocated on a worker, the pipelines and a kept set built a
                      // few a stage before the GPU stage adopts them
                      std::future<std::unique_ptr<WaterGrid>> gridAhead; std::future<PatchSolidStorage> solidAhead;
                      bool pipesWarm = false, coldKeptReady = false; int coldKept = 0; };
    std::vector<PatchJob> m_patchJobs;
    PatchPaceStats m_patchPaced;
    bool m_patchTraceOn = false;
    double m_patchTraceT0 = 0.0;
    std::vector<PatchTraceEvent> m_patchTraceEvents;
    void patchTrace(const char* event, const PatchJob* job = nullptr, double stageMs = 0.0,
                    const MovingSolid* body = nullptr, float eta = 0.0f);
    bool m_recordPipelinesWarm = false, m_recordPipelineWarmFailed = false;   ///< cold patch pipelines warmed a step/frame while recorded water is idle
    void pumpPatchJobs(int mode = 0);   ///< 0 a frame's pump, 1 every job to live now, 2 due jobs only
    bool runPatchStage(PatchJob& j);   ///< false = the job ended (live, empty, refused, cancelled)
    void buildRippleMask(const RippleLayer& L, const WaterSurfaceField& f, const std::vector<uint8_t>& wet, std::vector<uint8_t>& mask) const;   // 58.3
    void endPatchJob(PatchJob& j);
    bool holdForPatchJobs(const PatchHeld& h);   ///< a push into a box still building: kept for its live frame
    void patchSettle(Av& av, const SleptVolume& sv, const glm::vec3& c);   ///< wakePatch's settings + adopt of the recorded tiles
    bool m_createSkipsOccupancy = false;   ///< 58.3: buildCpu leaves the occupancy read to the staged patch (a band of rows a stage)
    static constexpr int kPatchOccRowsPerStage = 12;   ///< 58.3: cube rows (1 m) of a patch's occupancy read per stage
    bool occupancyByCube(const Av& av) const;
    int occupancyRows(const Av& av) const;              ///< the read's rows: cube rows (1 m) or cell rows
    void readOccupancyRows(Av& av, int r0, int r1);     ///< rows [r0, r1) of the box into occCache (threaded)
    void finishOccupancyRead(Av& av);                   ///< the cache mirrored into the grid, occDirty cleared
    long sleptIndex(const glm::ivec3& lo, const glm::ivec3& hi) const;
    std::unique_ptr<RippleGpu> m_rgpu;   // 25.34 (declared after m_gpu: torn down first)
    bool m_rgpuOn = true;
    std::string m_rgpuErr;
    std::vector<RippleLayer*> liveRippleLayers();
    void stepLayer(RippleLayer& L, float dt, const std::vector<glm::vec2>* vel);
    /// 26.13: THE ripple window of every volume (25.26 RC): min(kColumnRippleWindow, the box) lattice
    /// cells per axis, centred on the camera and clamped to the box, moved in 4 m steps; created on first use; its border absorbs
    /// (RippleLayer's default, as every layer always had).
    RippleLayer& rippleWindow(std::unique_ptr<RippleLayer>& layer, const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, bool gpu, bool reach);
    void assignRippleSlots();   // L2 (43.2): make / drop layers by the reach, slots nearest first
    void stepGpu(Av& av, int ticks, float dt);
    bool pushSourcesToGpu(Av& av, std::string* err);
    void syncFromGpu(Av& av, bool rateLimited = false);   // download when stale (realtime: at most once a second unless forced)
    void markWritten(Av& av, const glm::vec3* wakeCentre = nullptr, float wakeRadius = 0.0f);   // Phase E1: a CPU-side write to a volume's grid: upload it, wake it (26.31: only the columns round wakeCentre when given - the partial wake)
    std::vector<std::unique_ptr<Av>> m_avs;
    glm::vec3 m_view{0.0f};       // 25.26 RC
    float m_flowForcing = 200.0f; // 25.26 RC: C_f - calibrated live 2026-10-12 (25.29): facet slope p95 0.1-0.2 on the 100 L/s bench creek
    SpanWriter m_spanWriter; SpanReader m_spanReader; RecordAvailableQuery m_recordAvailable; BakeBodyQuery m_bakeBodyAt;
    RecordCurrentFn m_recordCurrent;   // 54.2
    RiverFollow m_follow;              // 54.3
    RiverFollowState m_followState;
    void releaseFollowReach();
    ShoreFollow m_shoreFollow;         // 55.4
    ShoreFollowState m_shoreState;
    SeaSwellParams m_seaSwell;
    double m_seaSwellTime = 0.0; bool m_seaSwellTimeSet = false;
    SeaLevelQuery m_seaAt; std::function<bool()> m_seaAnywhere;
    void releaseShoreBand();
    bool isSeaColumn(int wx, int wz, float top) const;
    // 54.4 (W5.3): the river ripple layer
    RiverRipple m_river;
    RiverRippleStats m_riverStats;
    bool m_measureRiverForce = false;
    std::vector<uint32_t> m_riverMeasureDepthBits;
    std::vector<uint8_t> m_riverMeasureDepthSeen;
    glm::ivec2 m_riverMeasureOrigin{std::numeric_limits<int>::min()};
    std::unique_ptr<RippleLayer> m_riverLayer;
    int m_riverSlot = -1;
    RiverRippleRecord m_riverRec;                 // the record part (rebuilt when the window moves or the record changes)
    glm::ivec4 m_riverRecKey{0};                  //   its window (origin x, z, side) and
    uint64_t m_riverRecRev = ~0ull;               //   the span revision it read
    std::vector<glm::vec2> m_riverVel;            // the cells' current this step (the record's, a reach's where one holds the column)
    std::vector<float> m_riverDepth, m_riverTop;  //   and depth / surface
    std::vector<uint8_t> m_riverIsReach;          //   1 where a reach's surface gave the cell
    std::vector<uint32_t> m_riverActive;          // row-major wet cells; the expensive forcing pass skips the dry window
    uint32_t m_riverFrame = 0;                    // the forcing's hash frame
    uint64_t m_riverSpanWrites = 0;               // writeSpans calls (a reach's release, a sleep): the record part reads again
    glm::ivec2 riverWindowOrigin(bool has, const glm::ivec2& cur, int side) const;
    void refreshRiverRecord(const glm::ivec2& origin, int side);
    bool riverCoversReaches() const { return m_river.on && m_rstats.on; }
    void stepRiverRipple(float dt, bool gpu);
    WaterBodyTable m_bodies;
    std::vector<WriteBackRecord> m_autoSlept;
    long m_worldResets = 0;   // A2i (47)
    long m_patchesWoken = 0;  // 51 S2
    long m_sleepsAllRecorded = 0;   // 58.3: sleeps that read no grid (every tile recorded)
    GeneratedWakeStats m_genWake;       // 58 item 2
    int makeGeneratedBox(const glm::vec3& c, float bottomY, float topY);   // 58 item 2: the box pushed, its index; -1 none
    void dropIdleGeneratedBoxes();      // 58 item 2: a generated box with no live patch, no patch job and no retire left is dropped
    uint64_t m_recordOccSeen = ~0ull;   // 58.3: the occupancy revision the record tiles were last checked at
    bool m_seedDefer = false;           // 58.3: a tile wake right before the volume's call - its seed rides that call
    long m_sleepsByTiles = 0;       // 58.3: sleeps that read only the tiles still in cells
    int m_lastSleepTiles = 0, m_lastSleepLiveTiles = 0;   // 58.3: the last GPU volume's sleep - its tiles, those still in cells
    int m_nextId = 1;
    uint64_t m_avRevision = 0;
    std::vector<std::pair<glm::ivec3, glm::ivec3>> m_boxes;   // mirrors m_avs (16.4)
    std::vector<std::pair<glm::ivec3, glm::ivec3>> m_skinBoxes;   // 57.8: m_boxes + the retiring patches' (the skin's mask only)
    void refreshBoxes();
    bool m_realtime = false;
    double m_tickAccum = 0.0;   ///< 27.26: frame time not yet stepped (s)
    AsyncDeferralStats m_asyncDeferral;
    long m_ticksDropped = 0;   ///< 27.26: ticks a frame's backlog dropped (over kMaxTicksPerFrame)
    std::vector<const WaterSurfaceField*> m_fields;   // Phase F, parallel to m_avs (26.30 step 3: each volume's own field); then the record tiles (§27 W1a)
    struct RecordTile { WaterSurfaceField field; uint64_t spanRev = ~0ull, occRev = ~0ull, avRev = ~0ull; bool wet = false;
                        // 58.3: a rebuild's rise against the field before it (takeMotion's rule at build time): pending until takeMotion emits it
                        bool risePending = false; int riseCols = 0; glm::vec2 riseLo{0.0f}, riseHi{0.0f}; float riseYLo = 0.0f, riseYHi = 0.0f;
                        float yLo = 1e30f, yHi = -1e30f; };   // 58 item 2: the water's y range when built
    std::map<std::pair<int, int>, RecordTile> m_recordTiles;   // §27 W1a, by tile (x, z) index
    std::vector<std::pair<glm::ivec3, glm::ivec3>> m_recordBoxes;
    uint64_t m_recordRevision = 0, m_recordBuilds = 0;
    std::function<uint64_t()> m_spanRevision;
    RecordDrawStats m_recordStats;
    WaterSkin m_skin;   // 51.4 S3
    SkinStoredChunks m_skinStoredList; SkinStoredRuns m_skinStoredRuns;   // 51.4f
    std::vector<std::pair<int, int>> m_skinRecordDrawn;   // 51.5: the record tiles that draw (the skin's level-0 mask)
    void refreshRecordTiles();
    void buildRecordTile(int tx, int tz, RecordTile& t);
    // §27 W1b: the tile life cycle of a GPU volume (after each step): wakes first, then tiles frozen long enough are recorded
    void recordTilesStep(Av& av, float seconds, bool stepFollows = true);   ///< 58.3 stepFollows false: wakes queued, not done (no call would carry them)
    bool recordTile(Av& av, int tx, int tz);
    /// 27.22: decide the floor and the heights before a call (WaterCoreManager.cpp, updateTall)
    void updateTall(Av& av);
    /// 27.22: the rest level (the median top of the wet columns of the volume's surface field) - read while the volume sleeps
    bool captureTallRest(Av& av);
    void markRecordedColumns(Av& av, int tx, int tz);   // 27.15/27.16: a recorded tile's columns in the volume's field -> the record's (runs -1)
    void rememberRecordedSurface(Av& av, const glm::ivec3& lo, const glm::ivec3& hi, const std::vector<ColumnRuns>& runs);
    void queueTileSurface(Av& av, int tx, int tz);      // 29 S1: the tile's columns of the volume's field -> the device's field (next call)
    void remarkRecordedTile(int tx, int tz);            // 29 S1: a record tile rebuilt - its marks again, in every volume holding it
    /// 29 S4: every write the manager makes to the record goes through here. The record tiles drawn near the camera were rebuilt on
    /// ANY change of the record's revision - every tile in range stale after one tile recorded (2-3 ms a frame on the lake, four
    /// rebuilds a call while a hundred waited). Now: a tile the write did not touch, up to date before it, stays up to date (its
    /// revision advanced); a change the manager did not make (another writer) still marks every tile stale.
    void writeSpans(const std::vector<ColumnRuns>& runs, float yLo, float yHi, long* unwritten, long* chunks);
    static inline bool s_recordTilesAllStaleForTest = false;   ///< TEST ONLY: the old rule (every tile stale on any write)
    /// 29 S4: a recorded tile's columns are re-marked only after a FULL read of the surface (it reset them; a partial read keeps them).
    /// TEST ONLY: on every refresh (the old cost: 1-2 ms a frame on the lake)
    static inline bool s_markEveryRefreshForTest = false;
    /// 29 S2: the tall floor reads the field's lowest wet top and its water from the device. TEST ONLY: the host's scan (the control)
    static inline bool s_tallHostScanForTest = false;
    bool wakeTile(Av& av, int tx, int tz, char cause = 'M');
    /// 58.10: a tile's voxel box and its cells in the volume (clipped); false when it is outside
    bool tileSeedBox(const Av& av, int tx, int tz, glm::ivec3& vLo, glm::ivec3& vHi, int& x0, int& x1, int& z0, int& z1) const;
    /// 58.10: the tile grid seeded from the runs (occupancy copied from occCache, which must be current) and its surface
    void buildTileSeed(Av& av, const std::vector<ColumnRuns>& runs, int x0, int x1, int z0, int z1, std::unique_ptr<WaterGrid>& g, WaterSurfaceField& sf,
                       WaterCoreGpu::SeedNeed* need = nullptr);   // 58.10: + the seed's need walk, when built ahead
    /// 58.10: the seeds of the tiles one call wakes, built on threads at once (2+ not yet cached; s_seedPrefetch) into the seed cache
    void prebuildSeeds(Av& av, const std::vector<std::pair<int, int>>& tiles);
    void beginSeedPrebuilds(Av& av, const std::vector<std::pair<int, int>>& tiles);
    void collectSeedPrebuilds(Av& av, bool waitAll, const std::vector<std::pair<int, int>>* required = nullptr);
    /// L12: two edge-adjacent cached tile grids share one residency walk, allocation and pending GPU command setup.
    bool seedCachedTileBatch(Av& av, const std::vector<std::pair<int, int>>& tiles);
    /// 51.3: every tile of a new (empty) volume taken as RECORDED - the state recordTile leaves: the record holds the water, the volume
    /// no cells, its columns walls (setColumnsRecorded), drawn by the record. A patch is made this way and wakes only the tiles its
    /// disturbance reaches (wakeTile: one tile's seed and upload) - never the whole box's seed and upload (260-280 ms, measured).
    void adoptRecordedTiles(Av& av);
    void logTileEvent(Av& av, int tx, int tz, char cause, double ms);   ///< §50 W1g measurement (s_tileEventLog)
    /// wake the recorded tiles a write at `world` touches (+ s_writeWakeReachM); deferred = before the next call (a write that
    /// lands then too - a droplet's deposit), not now (a collect between two calls breaks the freeze test, 27.13)
    void wakeRecordedNear(Av& av, const glm::vec3& world, float radius);
    bool tileBricks(const Av& av, int tx, int tz, glm::ivec2& bLo, glm::ivec2& bHi) const;   ///< the tile's brick-box columns (clipped)
    bool columnRecorded(const Av& av, int wx, int wz) const;   ///< world voxel column (wx, wz) is in a recorded tile of this volume
    uint64_t m_fieldBumps = 0;
    void buildRecordTilesNow(const glm::ivec3& lo, const glm::ivec3& hi);
    // 57.8: a patch returning to the record over frames - out of m_avs (no reader, no step, no books), still drawn until the switch
    struct Retiring { std::unique_ptr<Av> av; glm::ivec3 lo{0}, hi{0}; std::vector<std::pair<int, int>> todo;
                      std::map<std::pair<int, int>, RecordTile> held; int frames = 0; };
    std::vector<Retiring> m_retiring;
    void beginRetire(int id, const glm::ivec3& lo, const glm::ivec3& hi);
    void stepRetiring();
    void buildRetiringTile(Retiring& r, const std::pair<int, int>& key);
    void switchRetiring(Retiring& r);
    void finishRetiringOverlapping(const glm::ivec3& lo, const glm::ivec3& hi);
    bool retiringHolds(const std::pair<int, int>& key) const;
    std::unordered_map<uint64_t, glm::vec3> m_solidHold;   // 20: body id -> the centre it is rasterized at
    bool m_solidWakeRule = true;
    MotionStats m_motionStats;
    struct MotionSeen { int source = 0; uint64_t version = 0; float maxFlow = 0.0f; int flowCols = 0; };
    std::vector<MotionSeen> m_motionSeen;   // 26.30 step 3: the field each takeMotion() slot last scanned
    UpdateCpu m_updateCpu;
    GpuFrameTiming m_gpuFrameTiming;
    std::vector<std::vector<float>> m_motionPrevTops;
    std::vector<float> m_motionTestRef;   // 29 S2: motionParityForTest's host references   // E2: per field, the held reference top per column (NaN = dry)
};

} // namespace Water
} // namespace Core
} // namespace Phyxel
