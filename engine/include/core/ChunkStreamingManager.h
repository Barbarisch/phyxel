#pragma once
#include <string>
#include <tuple>

#include "Types.h"
#include "Chunk.h"
#include <glm/glm.hpp>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace Phyxel {
    class WorldStorage;   // Forward declaration
    class WorldGenerator; // Forward declaration (async generation worker)
}

namespace Phyxel {

// Custom hash function for glm::ivec3 to use as key in unordered_map
struct ChunkCoordHash2D {
    std::size_t operator()(const glm::ivec2& coord) const {
        return std::hash<int>()(coord.x) ^ (std::hash<int>()(coord.y) << 1);
    }
};

struct ChunkCoordHash {
    std::size_t operator()(const glm::ivec3& coord) const {
        // Combine X, Y, Z coordinates into a single hash
        // Using prime numbers to reduce hash collisions
        return std::hash<int>()(coord.x) ^
               (std::hash<int>()(coord.y) << 1) ^
               (std::hash<int>()(coord.z) << 2);
    }
};

/**
 * ChunkStreamingManager - Handles chunk loading, unloading, and world persistence
 * 
 * EXTRACTED FROM CHUNKMANAGER.CPP (November 2025)
 * Original ChunkManager: 1,414 lines → 1,201 lines after extraction
 * ChunkStreamingManager: 313 lines total (103 header + 210 implementation)
 * Reduction: -213 lines (-15%) from ChunkManager
 * 
 * PURPOSE:
 * Manages the lifecycle of chunks in an infinite voxel world:
 * - Dynamic loading of chunks based on player position
 * - Automatic unloading of distant chunks to save memory
 * - Persistent world storage via WorldStorage integration
 * - Chunk generation fallback when storage doesn't exist
 * 
 * RESPONSIBILITIES:
 * 1. Chunk Streaming: Load/unload chunks based on player proximity
 * 2. World Persistence: Save/load chunks to/from database
 * 3. Chunk Generation: Generate new chunks when not in storage
 * 4. Coordinate Conversion: World ↔ Chunk coordinate transformations
 * 
 * DESIGN PATTERN:
 * Uses callbacks to access ChunkManager's internal state without tight coupling:
 * - ChunkCreationFunc: Create new chunks in ChunkManager
 * - ChunkMapAccessFunc: Access chunk spatial hash map
 * - ChunkVectorAccessFunc: Access chunk vector for iteration
 * - DeviceAccessFunc: Get Vulkan device handles for chunk initialization
 * 
 * USAGE:
 * ChunkStreamingManager streamingManager;
 * streamingManager.setCallbacks(
 *     [this](const glm::ivec3& origin) { createChunk(origin); },
 *     [this]() -> auto& { return chunkMap; },
 *     [this]() -> auto& { return chunks; },
 *     [this]() { return std::make_pair(device, physicalDevice); }
 * );
 * streamingManager.initializeWorldStorage("worlds/default.db");
 * streamingManager.updateStreaming(playerPosition, loadDistance, unloadDistance);
 */
class ChunkStreamingManager {
public:
    // Callback types for accessing ChunkManager state
    using ChunkCreationFunc = std::function<void(const glm::ivec3& origin)>;
    using ChunkMapAccessFunc = std::function<std::unordered_map<glm::ivec3, Chunk*, ChunkCoordHash>&()>;
    using ChunkVectorAccessFunc = std::function<std::vector<std::unique_ptr<Chunk>>&()>;
    using DeviceAccessFunc = std::function<std::pair<VkDevice, VkPhysicalDevice>()>;
    /// Called after each chunk is added (loaded or generated). Argument is the chunk's world origin.
    using OnChunkLoadedFunc = std::function<void(const glm::ivec3& chunkOrigin)>;
    /// Fills a freshly-created streamed chunk with content. Arguments are the chunk and
    /// its chunk coordinate. If unset, falls back to Chunk::populateWithCubes() (legacy
    /// random fill). This is the Phase-1 generation wire.
    using GenerateChunkFunc = std::function<void(Chunk& chunk, const glm::ivec3& chunkCoord)>;
    /// Finalizes a chunk that just streamed in at runtime: registers static collision
    /// (the per-chunk counterpart to ChunkManager::buildAllChunkPhysics()) AND builds its
    /// faces with cross-chunk culling (re-culling neighbours), since the streaming load
    /// path itself only creates the Vulkan buffer. If unset, no-op. Eviction teardown is
    /// automatic: the Chunk destructor unregisters its grid and frees its buffer.
    using OnChunkStreamedInFunc = std::function<void(Chunk& chunk)>;
    /// Called for each chunk the moment it is evicted by unloadDistantChunks(), AFTER the
    /// dirty-save but BEFORE the chunk leaves the map — voxels, sub/microcubes and physics
    /// are all still intact. Main thread, bounded by the same per-pump eviction cap. This is
    /// the ONLY moment an unsaved generated chunk's content can still be observed (pristine
    /// chunks are never written to the DB), which is what the far-LOD handoff needs.
    using OnChunkEvictedFunc = std::function<void(Chunk& chunk)>;

    // Out-of-line (cpp): members include unique_ptr<WorldGenerator>, which is only
    // forward-declared here — inline ctor/dtor would instantiate its deleter on an
    // incomplete type in every including TU.
    ChunkStreamingManager();
    ~ChunkStreamingManager();

    // Callback setup
    void setCallbacks(
        ChunkCreationFunc createChunkFunc,
        ChunkMapAccessFunc getChunkMapFunc,
        ChunkVectorAccessFunc getChunksFunc,
        DeviceAccessFunc getDevicesFunc
    );
    /// Optional: called after every chunk load/generate (for height map, etc.)
    void setOnChunkLoaded(OnChunkLoadedFunc cb) { m_onChunkLoaded = std::move(cb); }
    /// Optional: how to fill a freshly-generated streamed chunk (the generation wire).
    void setGenerationCallback(GenerateChunkFunc cb) { m_generateChunk = std::move(cb); }
    /// Optional: how to finalize a chunk as it streams in (collision + faces). See above.
    void setOnChunkStreamedIn(OnChunkStreamedInFunc cb) { m_onChunkStreamedIn = std::move(cb); }
    /// Optional: observe a chunk at the moment of eviction, while it is still alive. See above.
    void setOnChunkEvicted(OnChunkEvictedFunc cb) { m_onChunkEvicted = std::move(cb); }
    /// When true, chunks are finalized (collision + faces) as they stream in at runtime.
    /// Leave OFF during the initial bulk DB load (buildAllChunkPhysics + rebuildAllChunkFaces
    /// handle that pass) so grids are not registered twice. Default off.
    void setPerChunkPhysics(bool enabled) { m_perChunkPhysics = enabled; }
    bool perChunkPhysics() const { return m_perChunkPhysics; }
    /// Cap on how many new chunks may be generated per updateStreaming() call (nearest
    /// first) so a single frame's pump cannot generate a whole sphere and hitch.
    /// 0 = unlimited (legacy behavior). Default 0.
    void setMaxChunksPerUpdate(int n) { m_maxChunksPerUpdate = n; }

    // ---- Async generation (Phase 1c) -------------------------------------------------
    /// Returns a PRIVATE WorldGenerator copy for the worker thread (the live streaming
    /// generator must never be shared across threads — sampleColumn is non-const).
    /// Called lazily on the first pump, i.e. after the game-definition loader has
    /// finished applying recipe/params. Return null to keep generation synchronous.
    using GeneratorSnapshotFunc = std::function<std::unique_ptr<WorldGenerator>()>;
    /// Main-thread finalize for a worker-generated chunk AFTER it was initialized,
    /// buffered and inserted: physics attach + prebuilt-grid registration,
    /// pristine-clean, budgeted remesh marks.
    using FinalizeGeneratedChunkFunc = std::function<void(Chunk& chunk, const glm::ivec3& chunkCoord)>;
    /// Flora decoration on the WORKER thread, using the worker's private generator.
    /// Must only read shared state (the preloaded template library) and write into the
    /// passed chunk — ObjectTemplateManager::decorateChunk satisfies this. Flora was
    /// the dominant main-thread cost after generation moved off-thread (dense-forest
    /// chunks: 450-625ms of template stamping each).
    using WorkerDecorateFunc = std::function<void(Chunk& chunk, const glm::ivec3& chunkCoord,
                                                  WorldGenerator& workerGenerator)>;
    void setWorkerFloraDecorator(WorkerDecorateFunc cb) { m_workerDecorate = std::move(cb); }

    /// Enable async generation: terrain fill + voxel maps + occupancy-grid FILL run on
    /// a dedicated worker thread (chunks arrive a few pumps later instead of stalling
    /// the frame); DB loads and everything Vulkan/physics-world stay on the main
    /// thread. The worker starts lazily on the first pump after a snapshot succeeds.
    void setAsyncGeneration(GeneratorSnapshotFunc snapshotFn, FinalizeGeneratedChunkFunc finalizeFn) {
        m_generatorSnapshot = std::move(snapshotFn);
        m_finalizeGenerated = std::move(finalizeFn);
    }
    /// Loading observability (/api/debug/load_state): chunks requested from the async
    /// generation/load worker that have not landed on the main thread yet. Main thread only
    /// (m_genPending is a main-thread set). 0 = the streaming inflow is caught up.
    size_t pendingGenerationCount() const { return m_genPending.size(); }

    /// M1e profile instrument: main-thread finalize cost (chunk->initialize + createVulkanBuffer +
    /// finalizeGenerated + onChunkLoaded) accumulated since the last take, and how many chunks
    /// landed. The perf recorder takes it once per frame. Main thread only.
    /// M1e profile instrument, worker side: microseconds spent in generateChunk + decorate on
    /// the generation workers since the last take, and how many chunks they produced (summed
    /// over all workers; per-chunk mean = ms / count). Atomic, any thread.
    std::pair<double, uint32_t> takeWorkerGenStats() const {
        const uint64_t us = m_workerGenUs.exchange(0);
        const uint32_t n = static_cast<uint32_t>(m_workerGenCount.exchange(0));
        return {static_cast<double>(us) * 0.001, n};
    }
    /// The decorate (flora) share of the above, ms since the last take.
    double takeWorkerDecorateMs() const { return static_cast<double>(m_workerDecorateUs.exchange(0)) * 0.001; }
    /// The column-sampling share (WorldGenerator::columnSampleUsThisThread deltas), ms since the last take.
    double takeWorkerColumnMs() const { return static_cast<double>(m_workerColumnUs.exchange(0)) * 0.001; }
    /// Worker CPU time (GetThreadTimes, user+kernel) spent in generate+decorate since the last take, ms.
    double takeWorkerGenCpuMs() const { return static_cast<double>(m_workerGenCpuUs.exchange(0)) * 0.001; }
    /// Fresh 32x32 column blocks the workers sampled since the last take (column-cache misses).
    uint32_t takeWorkerColumnBlocks() const { return static_cast<uint32_t>(m_workerColumnBlocks.exchange(0)); }
    std::pair<double, uint32_t> takeFinalizeStats() const {
        const std::pair<double, uint32_t> out(m_frameFinalizeMs, m_frameFinalized);
        m_frameFinalizeMs = 0.0;
        m_frameFinalized = 0;
        return out;
    }

    /// Join the worker and drop queued/finished work (world switch, shutdown).
    void stopAsyncGeneration();

    // World storage management
    bool initializeWorldStorage(const std::string& worldPath);
    void disconnectWorldStorage();

    // Streaming update (call every frame)
    void updateStreaming(const glm::vec3& playerPosition, float loadDistance, float unloadDistance);

    /// Landing-only pump: drain finished worker chunks (bounded by maxChunksPerUpdate)
    /// without refreshing the wanted set or unloading. Cheap enough to run on the frames
    /// BETWEEN full pumps — doubles landing throughput during a fast-camera refill
    /// without touching the unload path's frame-deferred-deletion cadence contract.
    void pumpLanding(const glm::vec3& position, float unloadRadius);

    /// Surface chunk-band query for a world column (floor(surfaceY/32)); wired from the
    /// streaming generator. When set, loadChunksAroundPosition also wants the chunks
    /// around the TERRAIN SURFACE of each column — not just around the camera's own
    /// band. Without it, an elevated camera (editor flight, zoom-out) hovers above the
    /// ±2-band vertical clamp and the ground under it NEVER loads (measured: 4 visible
    /// chunks, flat, for 72 s at a y=150 hover over y≈65 terrain).
    /// M1d (WorldForgeV2Plan resolution 9): the query answers for the whole CHUNK COLUMN
    /// containing (worldX, worldZ) with a {lowest, highest} surface band, so a column whose
    /// surface spans several bands (a mountain flank) streams every one of them; the single
    /// centre sample it replaced left the flank's upper/lower chunks unstreamed. x == INT_MIN
    /// means unknown.
    using SurfaceBandFunc = std::function<glm::ivec2(int worldX, int worldZ)>;
    void setSurfaceBandFn(SurfaceBandFunc fn) { m_surfaceBand = std::move(fn); }

    /// Camera view direction for load prioritization: chunks in the view cone load
    /// first, and the queued (not yet building) worker requests are RE-SORTED with the
    /// fresh direction every pump — camera movement dynamically reprioritizes work.
    void setViewDirection(const glm::vec3& dir) { m_viewDir = dir; }

    // Manual chunk operations
    void loadChunksAroundPosition(const glm::vec3& position, float radius);
    void unloadDistantChunks(const glm::vec3& position, float radius);
    /// M6-6a (pm_chain654.txt): a named HOLD on a world-space box (cubes, inclusive). A chunk whose box touches a
    /// held box is skipped by unloadDistantChunks - neither saved nor evicted - until the hold is cleared. For work
    /// that must keep its chunks until it commits (a settlement being realized). evictAllChunks ignores holds.
    void setEvictionHold(const std::string& holder, const glm::ivec3& minCube, const glm::ivec3& maxCube);
    void clearEvictionHold(const std::string& holder);
    size_t evictionHoldCount() const { return m_evictionHolds.size(); }
    /// O53 (pm_chain681.txt): does a held box touch this chunk? The save paths skip such a chunk too.
    bool isHeld(const Chunk& chunk) const;
    /// how many held chunks the LAST saveAllChunks / saveDirtyChunks left unsaved (0 = none)
    size_t lastSaveHeldSkipped() const { return m_lastSaveHeldSkipped; }
    /// M6-7a (pm_chain661.txt): DROP every chunk touching the box WITHOUT saving it (deferred free, like an
    /// eviction) - for work that was refused and must leave nothing on disk; the pump regenerates the ground.
    /// An unsaved edit inside the box is lost with it. Returns the number dropped.
    /// `onlyIf` (optional) narrows it to the chunks it accepts (the audit of M6: only what the refused work changed).
    size_t discardChunksInBox(const glm::ivec3& minCube, const glm::ivec3& maxCube,
                              const std::function<bool(const Chunk&)>& onlyIf = nullptr);
    std::vector<glm::ivec3> loadAllChunksFromDatabase();
    bool generateOrLoadChunk(const glm::ivec3& chunkCoord);
    bool loadChunk(const glm::ivec3& chunkCoord);
    /// Load a set of DB chunks with the blob DECODE on worker threads (G-181): the main thread
    /// reads every blob through the one SQLite connection, `threads` workers (0 = one per
    /// hardware thread, capped by the count) run ChunkBlobCodec::decode into chunk shells that
    /// are not yet in the world - per-chunk state only, as the async generator's workers do -
    /// and the main thread then initializes and inserts them in `coords` order, so the world
    /// ends up exactly as loadChunk() one by one would leave it. Chunks already resident are
    /// skipped; a chunk without a v2 blob falls back to loadChunk(). Returns the number loaded.
    /// Ravenmere's town: 30 chunks, 1.8 M sub/microcubes, 2.2-3.2 s of decode on one thread.
    int loadChunksParallel(const std::vector<glm::ivec3>& coords, int threads = 0);

    // ---- Stream-in boot (docs/LargeWorldScalePlan.md Phase 2) ----
    /// Boot-time replacement for loadAllChunksFromDatabase(): synchronously loads only
    /// the DB chunks within nearRadius of `anchor` (returned, for the bulk face/physics
    /// passes). The rest:
    ///  - deferRest=true (DB-only worlds): queued nearest-first and loaded in the
    ///    background via pumpDeferredDbLoads() — everything is eventually resident.
    ///  - deferRest=false (streaming worlds): not queued at all; the streaming pump
    ///    DB-loads them on approach like any other chunk.
    std::vector<glm::ivec3> loadChunksNearAndDeferRest(const glm::vec3& anchor,
                                                       float nearRadius, bool deferRest);
    /// Drain the deferred boot backlog through the async worker (pure DB loads, no
    /// generation). Call every frame; cheap no-op once the backlog and results are empty.
    void pumpDeferredDbLoads(const glm::vec3& position);
    bool hasDeferredDbLoads() const { return !m_dbBacklog.empty() || !m_bootResident.empty(); }

    // World persistence
    bool saveChunk(Chunk* chunk);
    bool saveAllChunks();
    bool saveDirtyChunks();

    /// Evict EVERY resident chunk through the same two-phase teardown as distance
    /// eviction (far-LOD handoff, chunkMap erase, DEFERRED deletion — an in-flight frame
    /// may still reference the buffers, so never free inline) — EXCEPT that dirty chunks
    /// are DISCARDED, not saved: persisting them would smuggle old-generator content back
    /// into the re-streamed world as stale saved islands. The streaming pump re-requests
    /// everything on its next pass — this is the "the generator changed, re-stream the
    /// world" primitive (WorldForge live apply). Returns the number of chunks evicted.
    size_t evictAllChunks();

    /// Drop the per-column surface-band cache. Terrain is static per world so the cache
    /// never expires on its own — but a live generator change (road grading moves
    /// surfaceY) invalidates it wholesale.
    void clearSurfaceBandCache() { m_surfaceBandCache.clear(); }

    // Accessors
    WorldStorage* getWorldStorage() const { return worldStorage; }

private:
    // Callback functions
    ChunkCreationFunc m_createChunk;
    ChunkMapAccessFunc m_getChunkMap;
    ChunkVectorAccessFunc m_getChunks;
    DeviceAccessFunc m_getDevices;
    OnChunkLoadedFunc m_onChunkLoaded;
    size_t m_lastSaveHeldSkipped = 0;
    std::vector<std::tuple<std::string, glm::ivec3, glm::ivec3>> m_evictionHolds;   ///< M6-6a: (holder, min, max)
    GenerateChunkFunc m_generateChunk;
    OnChunkStreamedInFunc m_onChunkStreamedIn;
    OnChunkEvictedFunc m_onChunkEvicted;
    bool m_perChunkPhysics = false;
    int m_maxChunksPerUpdate = 0;

    // Chunks evicted last pump, held one more pump before their Vulkan buffers are freed,
    // so no in-flight frame is still referencing them (frame-deferred deletion). See
    // unloadDistantChunks().
    std::vector<std::unique_ptr<Chunk>> m_pendingDeletion;

    // World storage. All SQLite access is serialized by m_storageMutex: the async
    // worker LOADS chunk rows off-thread (a DB chunk load is ~150-400ms in Debug —
    // it was the moving-camera stall in DB-saved regions), while the main thread
    // still saves (dirty evictions, save_world) and reads meta. SQLite is
    // serialized-mode safe, but WorldStorage keeps statement state, so we guard
    // explicitly.
    WorldStorage* worldStorage = nullptr;
    std::mutex m_storageMutex;

    // ---- Async generation worker state (Phase 1c) ----
    GeneratorSnapshotFunc m_generatorSnapshot;
    FinalizeGeneratedChunkFunc m_finalizeGenerated;
    WorkerDecorateFunc m_workerDecorate;
    // Worker POOL (large-world throughput): surface-band chunks cost the generator
    // ~100-400ms each in Debug (per-column height/climate sampling), so one worker
    // caps inflow at a few chunks/s regardless of queue depth. Each worker owns a
    // PRIVATE generator copy (snapshot hook; bake memo is copy-safe); the chunk under
    // build is private; DB access is m_storageMutex-guarded; template reads are
    // immutable after startup.
    static constexpr int kGenWorkerCount = 3;
    std::vector<std::unique_ptr<WorldGenerator>> m_workerGenerators;  // one per worker
    std::vector<std::thread> m_genWorkers;
    std::mutex m_genRequestMutex;
    std::condition_variable m_genCv;
    std::deque<glm::ivec3> m_genRequests;               // guarded by m_genRequestMutex
    SurfaceBandFunc m_surfaceBand;                      // null = camera-band-only (legacy)
    mutable double   m_frameFinalizeMs = 0.0;           // M1e instrument (takeFinalizeStats)
    mutable uint32_t m_frameFinalized = 0;
    mutable std::atomic<uint64_t> m_workerGenUs{0};     // M1e instrument (takeWorkerGenStats)
    mutable std::atomic<uint64_t> m_workerGenCount{0};
    mutable std::atomic<uint64_t> m_workerDecorateUs{0};
    mutable std::atomic<uint64_t> m_workerColumnUs{0};
    mutable std::atomic<uint64_t> m_workerGenCpuUs{0};
    mutable std::atomic<uint64_t> m_workerColumnBlocks{0};
    glm::vec3 m_viewDir{0.0f, 0.0f, -1.0f};
    // Surface band per column, cached forever (terrain is static per world): the band
    // query runs per column per pump — uncached that is thousands of generator column
    // samples per second on the main thread.
    std::unordered_map<glm::ivec2, glm::ivec2, ChunkCoordHash2D> m_surfaceBandCache;
    std::mutex m_genResultMutex;
    std::vector<std::unique_ptr<Chunk>> m_genResults;   // guarded by m_genResultMutex
    std::unordered_set<glm::ivec3, ChunkCoordHash> m_genPending;  // main thread only
    std::vector<glm::ivec3> m_genFailed;                // coords whose build threw (guarded by m_genResultMutex)
    std::atomic<bool> m_stopGen{false};

    // ---- Stream-in boot state (Phase 2; main thread only) ----
    // Distance-sorted DB coords still to load in the background after boot.
    std::deque<glm::ivec3> m_dbBacklog;
    // Backlog coords currently in flight or finished-but-undrained: their drain
    // bypasses the unload-radius drop (they must become resident regardless of
    // camera distance — DB-only worlds have no eviction).
    std::unordered_set<glm::ivec3, ChunkCoordHash> m_bootResident;
    // Lets the worker start with NO generator (pure DB loads; a miss is dropped,
    // never generated).
    bool m_dbWorkerMode = false;

    // Disposal worker: owns the off-thread destruction of evicted chunk husks. A
    // JOINABLE thread (stopped in stopAsyncGeneration/dtor), NOT detached — a detached
    // thread still freeing memory during process/CRT teardown dies silently with no
    // crash dump, which is exactly the failure mode we cannot debug.
    std::thread m_disposalThread;
    std::mutex m_disposalMutex;
    std::condition_variable m_disposalCv;
    std::vector<std::unique_ptr<Chunk>> m_disposalQueue;  // guarded by m_disposalMutex
    void disposalLoop();

    void maybeStartGenWorker();
    void genWorkerLoop(WorldGenerator* workerGen);
    /// Main thread: initialize + buffer + insert + finalize worker-built chunks
    /// (bounded per pump; drops results that were superseded or flown past).
    void drainGeneratedChunks(const glm::vec3& position, float unloadRadius);
    bool asyncGenerationActive() const { return !m_genWorkers.empty(); }

    // Helper methods
    Chunk* getChunkAtCoord(const glm::ivec3& chunkCoord);
};

} // namespace Phyxel
