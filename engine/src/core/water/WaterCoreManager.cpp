// WaterCoreManager — docs/WaterCore.md §5, §15.1 (Phase B engine integration).
#include "core/water/WaterCoreManager.h"
#include "core/water/WaterDroplets.h"
#include "solver_shared.h"   // 31: the pressure windows' budgets
#include <nlohmann/json.hpp>   // 35: the slept boxes' save format
#include <array>
#include <algorithm>
#include <cstring>
#include <chrono>
#include <cmath>
#include <limits>
#include <set>
#include <thread>

namespace Phyxel {
namespace Core {
namespace Water {

namespace {
int floorDiv(int a, int b) { return (a >= 0) ? (a / b) : -(((-a) + b - 1) / b); }

// Debug-only counterpart of source-separated render mode 9's blue channel.  Count
// compact components of the *rendered* flow away from the disturbance centre; raw
// solver residue below the render dead band, and pressure-only flow at an unchanged recorded
// surface, are deliberately not counted.
struct DetachedFlowDiag {
    int islands = 0, tileSeam = 0, bedStep = 0;
    int noRestCells = 0, bodyCells = 0, blendCells = 0, fullDepartureCells = 0;
    float worst = 0.0f, maxDepartureMm = 0.0f, worstX = 0.0f, worstZ = 0.0f;
};
DetachedFlowDiag detachedVisibleFlow(const WaterSurfaceField& f, const std::vector<glm::vec2>& localCentres) {
    DetachedFlowDiag out;
    if (f.nx < 3 || f.nz < 3 || f.cols.size() != static_cast<size_t>(f.nx) * f.nz || localCentres.empty()) return out;
    std::vector<glm::vec2> centres;
    centres.reserve(localCentres.size());
    for (const glm::vec2& c : localCentres)
        centres.push_back(glm::vec2(f.origin.x + c.x, f.origin.z + c.y) * f.h);
    const size_t count = static_cast<size_t>(f.nx) * f.nz;
    std::vector<float> speed(count, 0.0f);
    std::vector<uint8_t> active(count, 0), seen(count, 0);
    for (int z = 1; z + 1 < f.nz; ++z) for (int x = 1; x + 1 < f.nx; ++x) {
        const SurfaceColumn& c = f.at(x, z);
        if (static_cast<int>(c.runs + 0.5f) <= 0) continue;
        const size_t i = static_cast<size_t>(x) + static_cast<size_t>(f.nx) * z;
        const int run = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns) - 1;
        speed[i] = glm::length(visibleSurfaceColumnFlow(c, run, f.insetCols));
        if (speed[i] < 0.001f) continue;
        const glm::vec2 world((f.origin.x + x + 0.5f) * f.h, (f.origin.z + z + 0.5f) * f.h);
        float d = 1e30f;
        for (const glm::vec2& centre : centres) d = std::min(d, glm::length(world - centre));
        active[i] = d >= 3.0f;
    }
    constexpr float kPi = 3.14159265358979323846f;
    for (int sz = 1; sz + 1 < f.nz; ++sz) for (int sx = 1; sx + 1 < f.nx; ++sx) {
        const size_t seed = static_cast<size_t>(sx) + static_cast<size_t>(f.nx) * sz;
        if (!active[seed] || seen[seed]) continue;
        const glm::vec2 seedWorld((f.origin.x + sx + 0.5f) * f.h, (f.origin.z + sz + 0.5f) * f.h);
        glm::vec2 centre = centres.front(); float nearest = glm::length(seedWorld - centre);
        for (const glm::vec2& c : centres) if (glm::length(seedWorld - c) < nearest) { centre = c; nearest = glm::length(seedWorld - c); }
        std::vector<glm::ivec2> stack(1, glm::ivec2(sx, sz)); seen[seed] = 1;
        std::vector<float> angles; float componentWorst = 0.0f, componentDepartureMm = 0.0f;
        float componentWorstX = 0.0f, componentWorstZ = 0.0f;
        int componentNoRest = 0, componentBody = 0, componentBlend = 0, componentFull = 0;
        bool atTileSeam = false, atBedStep = false;
        while (!stack.empty()) {
            const glm::ivec2 p = stack.back(); stack.pop_back();
            const size_t pi = static_cast<size_t>(p.x) + static_cast<size_t>(f.nx) * p.y;
            const glm::vec2 world((f.origin.x + p.x + 0.5f) * f.h, (f.origin.z + p.y + 0.5f) * f.h);
            float a = std::atan2(world.y - centre.y, world.x - centre.x); if (a < 0.0f) a += 2.0f * kPi;
            angles.push_back(a);
            if (speed[pi] > componentWorst) { componentWorst = speed[pi]; componentWorstX = world.x; componentWorstZ = world.y; }
            const SurfaceColumn& col = f.at(p.x, p.y);
            const int run = std::min(static_cast<int>(col.runs + 0.5f), kSurfaceMaxRuns) - 1;
            const bool hasRest = col.pad1 != 0.0f || std::signbit(col.pad1);
            if (!hasRest) ++componentNoRest;
            else if (col.bodyAtSurface > 0.0f) ++componentBody;
            else {
                const float departureM = run >= 0 ? std::abs(col.top[run] - col.pad1) : 0.0f;
                componentDepartureMm = std::max(componentDepartureMm, departureM * 1000.0f);
                if (departureM < kSurfaceFlowRestFullM) ++componentBlend;
                else ++componentFull;
            }
            auto seamDistance = [](float v) { const float q = v - 8.0f * std::floor(v / 8.0f); return std::min(q, 8.0f - q); };
            atTileSeam = atTileSeam || seamDistance(world.x) <= 0.25f || seamDistance(world.y) <= 0.25f;
            const float bed = f.at(p.x, p.y).solidTopY;
            if (bed > -1e29f) for (const glm::ivec2 q : {glm::ivec2(-1, 0), glm::ivec2(1, 0), glm::ivec2(0, -1), glm::ivec2(0, 1)}) {
                const float other = f.at(p.x + q.x, p.y + q.y).solidTopY;
                if (other > -1e29f && std::abs(other - bed) >= 0.125f) atBedStep = true;
            }
            for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dz == 0) continue;
                const int x = p.x + dx, z = p.y + dz;
                if (x <= 0 || z <= 0 || x + 1 >= f.nx || z + 1 >= f.nz) continue;
                const size_t ni = static_cast<size_t>(x) + static_cast<size_t>(f.nx) * z;
                if (active[ni] && !seen[ni]) { seen[ni] = 1; stack.push_back(glm::ivec2(x, z)); }
            }
        }
        std::sort(angles.begin(), angles.end());
        float maxGap = angles.front() + 2.0f * kPi - angles.back();
        for (size_t i = 1; i < angles.size(); ++i) maxGap = std::max(maxGap, angles[i] - angles[i - 1]);
        if (2.0f * kPi - maxGap >= 0.35f) continue;
        ++out.islands;
        if (componentWorst > out.worst) { out.worst = componentWorst; out.worstX = componentWorstX; out.worstZ = componentWorstZ; }
        out.maxDepartureMm = std::max(out.maxDepartureMm, componentDepartureMm);
        out.noRestCells += componentNoRest; out.bodyCells += componentBody;
        out.blendCells += componentBlend; out.fullDepartureCells += componentFull;
        if (atTileSeam) ++out.tileSeam;
        if (atBedStep) ++out.bedStep;
    }
    return out;
}
}

WaterCoreManager::WaterCoreManager(WaterVoxelStateQuery state, SolidsRevisionQuery revision)
    : m_state(std::move(state)), m_revision(std::move(revision)) {}

void WaterCoreManager::setStateQueryThreadSafe(bool on, int threads) {
    if (!on) m_occThreads = 1;
    else {
        if (threads <= 0) threads = std::clamp(static_cast<int>(std::thread::hardware_concurrency()) - 2, 1, 8);
        m_occThreads = std::clamp(threads, 1, 16);
    }
    if (m_gpu) m_gpu->setHostThreads(m_occThreads);   // 39.10: the upload's host work uses the same count
}

bool WaterCoreManager::snapCellSize(float requested, float* snapped) {
    static const float kAllowed[] = {kWaterCellSizeM, 1.0f, 1.0f / 3.0f, 1.0f / 9.0f, 1.0f / 27.0f, 1.0f / 81.0f};
    for (float a : kAllowed) {
        if (std::abs(requested - a) <= 1e-3f * a) { *snapped = a; return true; }
    }
    return false;
}

int WaterCoreManager::create(const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, float cellSize,
                             const std::string& transport, std::string* err, const std::string& backend, int gpuSweeps, int brickHeight, int groundBricks) {
    // L4 (42.4 item 8): the same three parts a paced wake runs over frames, in this order - one code path, not two
    std::unique_ptr<Av> av = buildCpu(minVoxel, maxVoxel, cellSize, transport, err, backend, gpuSweeps, brickHeight, groundBricks, true);
    if (!av || !buildGpu(*av, err)) return 0;
    return adopt(std::move(av), true);
}

std::unique_ptr<WaterCoreManager::Av> WaterCoreManager::buildCpu(const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, float cellSize,
                                                                 const std::string& transport, std::string* err, const std::string& backend, int gpuSweeps,
                                                                 int brickHeight, int groundBricks, bool eraseSlept) {
    if (transport == "flip") { if (err) *err = "transport 'flip' was removed (WaterCore.md 58.13): the particle mode was unused; use 'eulerian'"; return nullptr; }
    float h = 1.0f;
    if (!snapCellSize(cellSize, &h)) { if (err) *err = "cellSize must be the production 1/8 m pitch or a supported legacy saved-data pitch"; return nullptr; }
    const int per = static_cast<int>(std::lround(1.0f / h));
    const glm::ivec3 lo = glm::min(minVoxel, maxVoxel), hi = glm::max(minVoxel, maxVoxel);
    // 32: a new volume over a remembered (slept) box replaces it - two volumes would wake over the same record. L4: a paced wake
    // erases when it goes live (adopt's caller), not here - its box stays a slept box while it is built
    if (eraseSlept && !m_createKeepsSlept) eraseSleptOverlapping(lo, hi);   // 51 S2: a patch's parent pond stays slept
    finishRetiringOverlapping(lo, hi);   // 57.8: a wake reads the record tiles over its box (adoptRecordedTiles) - they must be live
    const glm::ivec3 dims = (hi - lo + glm::ivec3(1)) * per;
    const size_t cells = static_cast<size_t>(dims.x) * dims.y * dims.z;
    if (transport != "eulerian") { if (err) *err = "transport must be 'eulerian'"; return nullptr; }
    std::string be = backend;
    if (be.empty() || be == "auto") be = gpuReady() ? "gpu" : "cpu";   // the default: fills on the device once their parity rows passed (15.13-15.15)
    if (be != "cpu" && be != "gpu") { if (err) *err = "backend must be 'cpu', 'gpu' or 'auto'"; return nullptr; }
    // 27.23 W1d: a GPU fill volume's device memory follows its water (W1d.1) and its writes go in place (W1d.2) - its cap is the CPU
    // mirror's (~50 B a cell of the box: ~800 MB at 16 M cells, until W1d.3 removes it); the CPU reference keeps its own
    const bool gpuFill = be == "gpu";
    const size_t cap = gpuFill ? kMaxCellsPerGpuVolume : kMaxCellsPerVolume;
    if (cells > cap) { if (err) *err = "volume would be " + std::to_string(cells) + " cells; the " + std::string(gpuFill ? "GPU volume (its CPU mirror)" : "CPU reference") + " caps at " + std::to_string(cap); return nullptr; }
    if (be == "gpu" && !gpuReady()) { if (err) *err = "no GPU backend: WaterCoreGpu was not initialised (no device, or a kernel failed to load) - the CPU reference is the fallback, say so"; return nullptr; }

    using PClock = std::chrono::steady_clock;   // A2f: the parts' times (m_createSplit; a wake copies them)
    const auto pc0 = PClock::now();
    auto av = std::make_unique<Av>();
    av->id = m_nextId++;
    av->h = h; av->per = per; av->minVoxel = lo; av->maxVoxel = hi; av->transport = transport;
    GridSpec spec; spec.origin = lo * per; spec.dims = dims; spec.h = h;
    auto ca = PClock::now();   // 58: the allocation's parts
    auto caLap = [&](const char* n) { const auto t = PClock::now(); WaterHostProfile::add(n, std::chrono::duration<double, std::milli>(t - ca).count()); ca = t; };
    if (m_gridForCreate && m_gridSpare && m_gridSpare->spec().dims == spec.dims && m_gridSpare->spec().h == spec.h) {
        // 58 item 1: the last patch's grid - cleared already (paced), or the rest of it now
        while (!m_gridSpareClear) m_gridSpareClear = m_gridSpare->clearStep(m_gridSpareCursor, kGridClearPerFrame);
        av->grid = std::move(m_gridSpare); av->grid->rebase(spec.origin);
        m_gridSpareClear = false; m_gridSpareCursor = 0; ++m_keptMem.gridSpareAdopted;
    } else av->grid = std::make_unique<WaterGrid>(spec);
    caLap("create.0 grid");
    av->occCache.assign(cells, Occ::Air);
    ++av->occGen;   // 58.10
    caLap("create.1 occupancy cache");
    Av* raw = av.get();
    SolidQuery q = [raw](const glm::ivec3& cellWorld) -> Occ {
        const glm::ivec3 c = cellWorld - raw->grid->spec().origin;
        if (!raw->grid->inBounds(c.x, c.y, c.z)) return Occ::Solid;
        return raw->occCache[raw->grid->idx(c.x, c.y, c.z)];
    };
    // 39 (A2f): no first refreshSolids - refreshOccupancy below writes the grid's occupancy, and a new grid has no water or velocity
    // for the solid cells and faces to clear (WaterWakeSame pins the volume cell for cell)
    av->solver = std::make_unique<WaterSolver>(*av->grid, q, SolverParams{}, false);
    // A normal active volume is created outside the gameplay frame loop. Prepare the moving-solid work arrays here so the first
    // body/water contact does not allocate and zero three dense fields in that frame. Slept wakes and generated patches deliberately
    // skip this synchronous path: their paced builders prepare the same storage on workers before adoption.
    if (!m_createLeavesUploadToStep && !m_createKeepsSlept)
        av->solver->adoptSolidFields(WaterSolver::prepareSolidFields(cells));
    caLap("create.2 solver");
    av->solver->setPondFriction(m_pondFriction);   // 24.7: the session's setting, not just the default
    av->solver->setVolumeCorrection(m_vcTime, m_vcBand);   // 26.21: likewise
    av->occDirty = true;
    av->backend = be;
    // SOR needs O(N) sweeps for a Poisson problem N cells across: 1.5 x the longest grid dimension
    // (40 on the 1 m Basin, 117 at 1/3 m where 40 left a residual of 0.48 and 100 gave 5e-4 for
    // +0.2 ms, 2026-10-08). An explicit `sweeps` overrides; both are clamped and echoed. 26.23: the automatic count stops at 40
    // (kGpuSweepsAutoMax - past it free-surface water gains nothing and lidded water too little).
    const int longest = std::max({dims.x, dims.y, dims.z});
    const int autoSweeps = static_cast<int>(std::lround(1.5 * longest));
    av->gpuSweeps = gpuSweeps > 0 ? std::clamp(gpuSweeps, kGpuSweepsMin, kGpuSweepsMax) : std::clamp(autoSweeps, kGpuSweepsMin, kGpuSweepsAutoMax);   // 26.23
    const auto pc1 = PClock::now();
    if (!m_createSkipsOccupancy) refreshOccupancy(*av);   // 58.3: a staged patch reads it a band of rows a stage
    const auto pc2 = PClock::now();
    // 39 (A2f step 1a): the refreshSolids that stood here asked the query again for every cell (19 ms on an 8 m pit) for the
    // occupancy refreshOccupancy has just mirrored into the grid, then cleared water and velocities a new grid does not have yet -
    // nothing to do (WaterWakeSame pins the volume cell for cell)
    const auto pc3 = PClock::now();
    av->brickHeightReq = brickHeight; av->groundBricksReq = groundBricks; av->cellsReq = static_cast<long>(cells);
    m_createT[0] = pc0; m_createT[1] = pc1; m_createT[2] = pc2; m_createT[3] = pc3;
    return av;
}

bool WaterCoreManager::buildGpu(Av& avr, std::string* err) {
    using PClock = std::chrono::steady_clock;
    Av* av = &avr;
    const int brickHeight = av->brickHeightReq, groundBricks = av->groundBricksReq;
    const auto pc3 = PClock::now();
    if (av->backend == "gpu") {
        // the grid's occupancy must hold the hold boundary the GPU reads (it is the solver's query on the CPU) - 51.3d: the cache is
        // in the grid's idx() order, one copy (cell by cell it was 6 ms on a patch's 3.5 M cells)
        std::copy(av->occCache.begin(), av->occCache.end(), av->grid->occData().begin());
        // 26.12 P2b: a fill volume is SPARSE - it stores and steps only the bricks holding water and their halo (26.6), bit-identical
        // to keeping every brick (WaterBrickTest)
        const auto pg0 = PClock::now();
        BrickOptions bo{true, 0, false, brickHeight, groundBricks};   // 26.17: the brick height (refused with the reason unless 2 / 4 / 8)
        bo.adoptKept = m_adoptForCreate; bo.initialSlots = m_slotsForCreate;   // L3 (41): a wake on kept memory (0 = none)
        av->gpuVol = m_gpu->createVolume(av->grid->spec(), err, bo);
        if (!av->gpuVol && m_patchSpare) { releasePatchSpare(); m_gpu->pumpRelease(-1.0); ++m_keptMem.releasedOom;   // 58: the spare first
            av->gpuVol = m_gpu->createVolume(av->grid->spec(), err, bo); }
        if (!av->gpuVol && !m_kept.empty()) {   // 41.4 item 7: out of device memory - give every kept set back and try once more
            m_keptMem.releasedOom += static_cast<long>(m_kept.size());
            for (const KeptEntry& k : m_kept) m_gpu->releaseKept(k.handle);
            m_kept.clear();
            m_gpu->pumpRelease(-1.0);
            bo.adoptKept = 0; bo.initialSlots = 0;
            av->gpuVol = m_gpu->createVolume(av->grid->spec(), err, bo);
        }
        if (!av->gpuVol) return false;   // the refusal carries the byte count
        const auto pg1 = PClock::now();
        // 39.7 (A2f step 1e): a wake seeds the grid next and the first step uploads it whole - an upload here sent an empty grid that
        // upload replaces in full (16 ms on an 8 m pit, twice per wake). Left pending (gpuDirty) for the step, as after any seed.
        if (!m_createLeavesUploadToStep || s_wakeUploadsTwiceForTest) m_gpu->upload(*av->gpuVol, *av->grid);
        m_createGpuSplit = {std::chrono::duration<double, std::milli>(pg0 - pc3).count(), std::chrono::duration<double, std::milli>(pg1 - pg0).count(),
                            std::chrono::duration<double, std::milli>(PClock::now() - pg1).count()};   // A2f: occ copy / createVolume / upload
        av->gpuDirty = m_createLeavesUploadToStep && !s_wakeUploadsTwiceForTest;
    }
    {   auto ms = [](PClock::time_point x, PClock::time_point y) { return std::chrono::duration<double, std::milli>(y - x).count(); };
        // the GPU part is timed from its own start (a paced wake runs it in a later frame than the CPU part)
        m_createSplit = {ms(m_createT[0], m_createT[1]), ms(m_createT[1], m_createT[2]), ms(m_createT[2], m_createT[3]), ms(pc3, PClock::now()), av->cellsReq}; }
    return true;
}

void WaterCoreManager::applyNewVolumeDefaults(Av& av) {
    if (s_partialWakeDefault && av.gpuVol && m_gpu && av.gpuVol->sparse) m_gpu->setPartialWake(*av.gpuVol, true);   // 26.31
    av.tallBand = s_tallBandDefault;   // 27.22
    av.recordTiles = s_recordTilesDefault && av.gpuVol && av.gpuVol->sparse;   // §27 W1b
}

int WaterCoreManager::adopt(std::unique_ptr<Av> av, bool applyDefaults) {
    finishRetiringOverlapping(av->minVoxel, av->maxVoxel);   // 57.8: (a paced wake built in frames before a retire began over it)
    Av* raw = av.get();
    m_avs.push_back(std::move(av));
    refreshBoxes();
    if (applyDefaults) applyNewVolumeDefaults(*raw);
    return raw->id;
}

void WaterCoreManager::eraseSleptOverlapping(const glm::ivec3& lo, const glm::ivec3& hi) {
    m_slept.erase(std::remove_if(m_slept.begin(), m_slept.end(), [&](const SleptVolume& s) {
        return glm::all(glm::lessThanEqual(s.lo, hi)) && glm::all(glm::greaterThanEqual(s.hi, lo)); }), m_slept.end());
}

bool WaterCoreManager::destroy(int id) {
    auto it = std::find_if(m_avs.begin(), m_avs.end(), [id](const std::unique_ptr<Av>& a) { return a->id == id; });
    if (it == m_avs.end()) return false;
    m_pool.drop(id);   // 51.11: droplets carry no water - nothing to discard with it
    if ((*it)->gpuVol && m_gpu) m_gpu->destroyVolume((*it)->gpuVol);
    m_avs.erase(it);
    m_fields.clear(); for (const auto& a : m_avs) m_fields.push_back(&a->field);   // 26.30 step 3: no pointer to the destroyed field survives
    refreshBoxes();
    return true;
}

WaterCoreManager::RemoveResult WaterCoreManager::remove(int id, bool discard) {
    RemoveResult out;
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == id) av = a.get();
    if (!av) { out.error = "no such volume"; return out; }
    const glm::ivec3 lo = av->minVoxel, hi = av->maxVoxel;
    if (!m_spanWriter) {   // no record in this world: the volume's water has nowhere to go
        syncFromGpu(*av, false);
        out.discardedM3 = av->grid->totalMass();
        out.ok = destroy(id);
        return out;
    }
    if (!discard) {
        const double recorded = av->recordedM3;   // the tiles already in the record stay there
        const WriteBackRecord rec = sleep(id, true);
        if (!rec.ok) { out.error = "write-back failed: " + rec.error + " (volume kept)"; return out; }
        out.ok = true; out.keptM3 = rec.massStored + recorded; out.heldM3 = rec.heldMass; out.unwrittenColumns = rec.unwrittenColumns;
        return out;
    }
    // discard: the cells and every run the record holds in the box (51.11: droplets carry no water)
    syncFromGpu(*av, false);
    double cells = av->grid->totalMass();
    const double recorded = av->recordedM3;   // the books of a live volume: its cells + its recorded tiles (the spans under its
                                              // awake columns are the copy it was seeded from - cleared below, not counted twice)
    m_pool.drop(id);
    std::vector<WaterBodyTable::ColumnMass> before, written;
    double spans = 0.0;
    if (m_spanReader) {
        std::vector<ColumnRuns> prior;
        m_spanReader(lo, hi, prior);
        for (const auto& c : prior) {
            WaterBodyTable::ColumnMass m; m.x = c.x; m.z = c.z;
            for (const auto& r : c.runs) m.mass += static_cast<double>(r.topY - r.bottomY);
            spans += m.mass; before.push_back(m);
            WaterBodyTable::ColumnMass e; e.x = c.x; e.z = c.z; written.push_back(e);   // written empty: the body is debited its column
        }
    }
    std::vector<ColumnRuns> empty;
    for (int z = lo.z; z <= hi.z; ++z) for (int x = lo.x; x <= hi.x; ++x) { ColumnRuns c; c.x = x; c.z = z; empty.push_back(std::move(c)); }
    long unwritten = 0, chunks = 0;
    writeSpans(empty, static_cast<float>(lo.y), static_cast<float>(hi.y + 1), &unwritten, &chunks);
    if (unwritten > 0) { out.error = std::to_string(unwritten) + " column(s) of the record could not be cleared (non-resident chunk); volume kept"; return out; }
    m_bodies.credit(written, before, m_bakeBodyAt);
    destroy(id);
    buildRecordTilesNow(lo, hi);
    (void)spans;
    out.ok = true; out.discardedM3 = cells + recorded;
    return out;
}

void WaterCoreManager::refreshBoxes() {
    std::vector<std::pair<glm::ivec3, glm::ivec3>> old = std::move(m_boxes);
    m_boxes.clear();
    for (const auto& av : m_avs) m_boxes.emplace_back(av->minVoxel, av->maxVoxel);
    ++m_avRevision;
    // 51.3b: only the record draw tiles under a box that came or went go stale (their columns changed owner). Every tile in range
    // went stale on any volume change: a patch's wake rebuilt ~70 tiles, ~4 ms each, 17-19 ms a frame for its first ~17 frames
    // (DiagPatchLife). A patch is made with every column the record's (adoptRecordedTiles, before any draw): nothing changes owner
    if (s_drawStaleOnAnyBoxForTest) { for (auto& [key, t] : m_recordTiles) t.avRev = ~0ull; return; }   // TEST ONLY: the old rule, the control
    if (m_createKeepsSlept) return;
    auto changed = [](const std::vector<std::pair<glm::ivec3, glm::ivec3>>& a, const std::vector<std::pair<glm::ivec3, glm::ivec3>>& b, auto&& f) {
        for (const auto& x : a) if (std::find(b.begin(), b.end(), x) == b.end()) f(x);
    };
    auto stale = [&](const std::pair<glm::ivec3, glm::ivec3>& box) {
        const int T = kRecordTile;
        for (auto& [key, t] : m_recordTiles)
            if (key.first * T <= box.second.x && key.first * T + T - 1 >= box.first.x && key.second * T <= box.second.z && key.second * T + T - 1 >= box.first.z)
                t.avRev = ~0ull;
    };
    changed(old, m_boxes, stale);
    changed(m_boxes, old, stale);
}

AvRecord WaterCoreManager::record(const Av& av) const {
    AvRecord r;
    r.id = av.id; r.minVoxel = av.minVoxel; r.maxVoxel = av.maxVoxel; r.cellSize = av.h; r.transport = av.solver->transport().name();
    r.backend = av.backend; r.rbgsResidual = av.gpuLast.rbgsResidualMax; r.gpuSweeps = av.backend == "gpu" ? av.gpuSweeps : 0; r.gpuMs = av.gpuLast.gpuMs; r.gpuDeviceMs = av.gpuLast.deviceMs; r.partialWake = av.gpuVol && av.gpuVol->partialWake; r.tallBandM = av.tallBand; r.tallActive = av.gpuVol && av.gpuVol->tallActive; r.tallColumns = av.gpuVol ? av.gpuVol->tallColumns : 0; r.tallRegrids = av.gpuVol ? av.gpuVol->tallRegrids : 0; r.tallExpandHeld = av.gpuVol ? av.gpuVol->tallExpandHeld : 0; r.tallReason = av.tallReason; r.tallOffs = av.tallOffs; r.writesInPlace = av.writesInPlace; r.writesRoundTrip = av.writesRoundTrip; r.tallLastOff = av.tallLastOff; r.tallRestY = std::isnan(av.tallRestY) ? 0.0f : av.tallRestY; r.tallFloorY = (av.gpuVol && av.gpuVol->tallY >= 0) ? (static_cast<float>(av.grid->spec().origin.y + av.gpuVol->tallY) + 1.0f) * av.h : 0.0f; r.recordTiles = av.recordTiles; r.recordedM3 = av.recordedM3; r.recordedTiles = static_cast<int>(av.recordedTileList.size()); r.tilesRecorded = av.tilesRecorded; r.tilesWoken = av.tilesWoken; r.tilesWokenByWrite = av.tilesWokenByWrite; r.tilesHeldByNeighbours = av.tilesHeldByNeighbours; r.gpuWakeAll = av.gpuVol ? av.gpuVol->wakeAllCount : 0; r.recordSpreadMmMax = av.recordSpreadMmMax; r.recordJumpMmMax = av.recordJumpMmMax; r.lastRecordMs = av.lastRecordMs; r.lastWakeMs = av.lastWakeMs; r.seedUnplacedM3 = av.gpuVol ? av.gpuVol->seedUnplacedM3 : 0.0; r.awakeColumns = av.gpuLast.awakeColumns; r.frozenColumns = av.gpuLast.frozenColumns; r.movingColumns = av.gpuLast.movingColumns; r.settlingColumns = av.gpuLast.settlingColumns; r.levelExchangeFaces = av.gpuVol ? av.gpuVol->levelExchangeFaces : 0; r.levelExchangeFill = av.gpuVol ? av.gpuVol->levelExchangeFill : 0.0; r.levelExchangeMax = av.gpuVol ? av.gpuVol->levelExchangeMax : 0.0f; r.isPatch = av.isPatch; r.patchParentLo = av.patchParentLo; r.patchParentHi = av.patchParentHi; r.stepSlots = av.gpuLast.stepSlots; r.partitionMoves = av.gpuLast.partitionMoves; r.carryBodyM3 = av.carryBodyM3; r.carryRateM3 = av.carryRateM3; r.carryFlowM3 = av.carryFlowM3; r.carryParkedM3 = av.carryParkedM3; r.gpuHostMs = av.gpuLast.hostResidencyMs; r.gpuWaitMs = av.gpuLast.submitWaitMs; r.gpuTicks = av.gpuLast.ticks; r.gpuAsync = av.gpuVol && av.gpuVol->async; r.gpuBricks = av.gpuLast.bricks; r.gpuDispatches = av.gpuVol ? av.gpuVol->lastDispatches : 0; r.gpuPoolGrows = av.gpuVol ? av.gpuVol->poolGrows : 0; r.gpuReduceSlots = av.gpuLast.reduceSlots; r.gpuReduceCached = av.gpuLast.reduceCached; r.gpuBarriers = av.gpuVol ? av.gpuVol->lastBarriers : 0; r.gpuBrickCapacity = av.gpuLast.capacity; r.gpuBrickHeight = av.gpuVol ? av.gpuVol->by : 0; r.gpuGroundBricks = av.gpuLast.groundBricks; r.gpuUploadMs = av.gpuUploadMs; r.gpuUploads = av.gpuUploads; r.occRefreshMs = av.occRefreshMs;
    r.seedFloorColumns = av.gpuVol ? av.gpuVol->seedFloorColumns : 0;
    r.occFullRefreshes = av.occFullRefreshes; r.occLocalRefreshes = av.occLocalRefreshes; r.occCellsResampled = av.occCellsResampled;
    r.occCellsChanged = av.occCellsChanged; r.gpuPatchMs = av.gpuPatchMs; r.gpuPatches = av.gpuPatches;
    r.cells = av.grid->cellCount();
    r.autoSleep = av.autoSleep; r.seededMass = av.seededMass;
    r.surfaceAgeMs = av.fieldStepSec < 0.0 ? -1.0 : (std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - av.fieldStepSec) * 1000.0;
    // a GPU volume's sleep lives in WaterCoreGpu::Volume (the solver never stepped): this line used to
    // sit BEFORE the GPU override and overwrote it, so S1 on the GPU read asleep=false for ever with
    // quiet_ticks at 30 and no substeps (2026-10-08)
    r.asleep = av.backend == "gpu" ? av.gpuLast.asleep : av.solver->asleep();
    r.mass = (av.backend == "gpu" && av.gpuStale) ? av.gpuLast.totalMass : av.grid->totalMass();
    r.kineticEnergy = av.backend == "gpu" ? av.gpuLast.kineticEnergy : av.grid->kineticEnergy();
    r.maxDeltaF = av.backend == "gpu" ? av.gpuLast.maxDeltaF : static_cast<float>(av.last.maxDeltaF);
    r.lastSubsteps = av.last.substeps; r.lastPcgIterations = av.last.pcgIterations;
    r.lastPcgResidual = av.last.pcgResidual; r.quietTicks = av.last.quietTicks; r.sourceUnplaced = av.last.sourceUnplaced; r.residueDropped = av.residueDropped;
    for (const auto& src : av.solver->sources()) {
        r.sourcePlaced += src.placedTotal; ++r.sourceCount;
        if (src.outfall) { r.outfallOut -= src.placedTotal; ++r.outfalls; } else if (src.placedTotal > 0.0) r.sourceIn += src.placedTotal;
    }
    r.manningN = av.solver->params().bedManning;
    r.isReach = av.isReach;
    for (const auto& b : av.solver->boundaries()) { ++r.boundaryColumns; r.boundaryExchange += b.exchanged; if (!b.freeVelocity) ++r.boundaryInflow; }
    return r;
}

std::vector<AvRecord> WaterCoreManager::list() const {
    std::vector<AvRecord> out;
    for (const auto& av : m_avs) out.push_back(record(*av));
    return out;
}

const AvRecord* WaterCoreManager::find(int id) const {
    static AvRecord s_rec;
    for (const auto& av : m_avs) if (av->id == id) { s_rec = record(*av); return &s_rec; }
    return nullptr;
}

bool WaterCoreManager::has(int id) const {
    for (const auto& av : m_avs) if (av->id == id) return true;
    return false;
}

Occ WaterCoreManager::sampleOccupancy(const Av& av, const glm::ivec3& cellLocal) const {
    if (!m_state) return Occ::Air;
    // World extent of the cell on the canonical 1/8 m voxel lattice. A coarser water cell is
    // sampled on a 3x3x3 lattice inside it: Solid if any sample is solid (a wall a third of a
    // voxel thick must block a 1-voxel water cell), Unknown if any sample is unknown and none
    // solid, else Air. A legacy finer water cell samples the 1/8 m voxel holding its centre.
    const glm::ivec3 cellWorld = av.grid->spec().origin + cellLocal;
    const double h = av.h;
    const double x0 = cellWorld.x * h, y0 = cellWorld.y * h, z0 = cellWorld.z * h;
    bool anyUnknown = false;
    if (h <= kWaterCellSizeM + 1e-6) {
        const glm::ivec3 cell8(static_cast<int>(std::floor((x0 + 0.5 * h) * kWaterCellsPerMeter)),
                               static_cast<int>(std::floor((y0 + 0.5 * h) * kWaterCellsPerMeter)),
                               static_cast<int>(std::floor((z0 + 0.5 * h) * kWaterCellsPerMeter)));
        const int s = m_state(cell8);
        return s == 1 ? Occ::Solid : (s == 2 ? Occ::Unknown : Occ::Air);
    }
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k) {
        const double fx = (i + 0.5) / 3.0, fy = (j + 0.5) / 3.0, fz = (k + 0.5) / 3.0;
        const glm::ivec3 cell8(static_cast<int>(std::floor((x0 + fx * h) * kWaterCellsPerMeter)),
                               static_cast<int>(std::floor((y0 + fy * h) * kWaterCellsPerMeter)),
                               static_cast<int>(std::floor((z0 + fz * h) * kWaterCellsPerMeter)));
        const int s = m_state(cell8);
        if (s == 1) return Occ::Solid;
        if (s == 2) anyUnknown = true;
    }
    return anyUnknown ? Occ::Unknown : Occ::Air;
}

void WaterCoreManager::refreshOccupancy(Av& av) {
    // The per-voxel edit callback does not fire for every path that changes solids (a bulk
    // /api/world/clear dug a hole the live volume never saw: S5, 2026-10-08), so the cache is also
    // keyed to the occupancy pool's pack revision.
    if (m_revision) {
        const uint64_t rev = m_revision();
        if (rev != av.occRevision) {
            const uint64_t since = av.occRevision;
            av.occRevision = rev;
            // 26.19: the cache is current up to `since` - re-read only where the pool says solids changed after it. Anything the
            // list cannot vouch for (no list, history gone, pool full) is the whole box, as before.
            std::vector<SolidsChangeBox> boxes;
            if (!av.occDirty && since != ~0ull && m_changes && !s_forceFullRefreshForTest && m_changes(since, boxes)) {
                refreshOccupancyLocal(av, boxes);
                return;
            }
            av.occDirty = true; av.solver->wake();
        }
    }
    if (!av.occDirty) return;
    const auto tOcc = std::chrono::steady_clock::now();   // 26.18: measured - it runs on every world change
    readOccupancyRows(av, 0, occupancyRows(av));
    finishOccupancyRead(av);
    releaseChangedSeedFloors(av);
    av.occRefreshMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tOcc).count();
    ++av.occFullRefreshes; av.occCellsResampled = static_cast<long>(av.occCache.size()); av.occCellsChanged = -1;   // -1: not compared
}

bool WaterCoreManager::occupancyByCube(const Av& av) const {
    // 51.3: at 1/8 m a water cell is one foundation voxel and a 1 m block is 8 x 8 x 8 of them. With the block query, a uniform block
    // (empty, solid, or in a chunk not resident) is asked once; a mixed one is read cell by cell. Volume boxes start on metre bounds.
    return m_cubeState && !s_cubeOccupancyOffForTest && av.per == kWaterCellsPerMeter && av.h <= kWaterCellSizeM + 1e-6f;
}

int WaterCoreManager::occupancyRows(const Av& av) const {
    return occupancyByCube(av) ? (av.grid->nz() + av.per - 1) / av.per : av.grid->nz();
}

void WaterCoreManager::readOccupancyRows(Av& av, int r0, int r1) {
    ++av.occGen;   // 58.10: a prefetched tile seed read the cache before this
    const WaterGrid& g = *av.grid;
    const int per = av.per;
    const bool byCube = occupancyByCube(av);
    auto slab = [&](int z0, int z1) {
        if (byCube) {   // z0, z1 in cube rows
            const glm::ivec3 o = g.spec().origin;   // lattice cells, a multiple of per
            for (int cz = z0; cz < z1; ++cz) for (int cy = 0; cy < (g.ny() + per - 1) / per; ++cy) for (int cx = 0; cx < (g.nx() + per - 1) / per; ++cx) {
                const glm::ivec3 cube((o.x / per) + cx, (o.y / per) + cy, (o.z / per) + cz);
                const int q = m_cubeState(cube);
                const int x0 = cx * per, y0 = cy * per, zc0 = cz * per;
                const int x1 = std::min(g.nx(), x0 + per), y1 = std::min(g.ny(), y0 + per), zc1 = std::min(g.nz(), zc0 + per);
                if (q == 3) { for (int z = zc0; z < zc1; ++z) for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) av.occCache[g.idx(x, y, z)] = sampleOccupancy(av, glm::ivec3(x, y, z)); continue; }
                const Occ v = q == 1 ? Occ::Solid : (q == 2 ? Occ::Unknown : Occ::Air);
                for (int z = zc0; z < zc1; ++z) for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) av.occCache[g.idx(x, y, z)] = v;
            }
            return;
        }
        for (int z = z0; z < z1; ++z)
            for (int y = 0; y < g.ny(); ++y)
                for (int x = 0; x < g.nx(); ++x)
                    av.occCache[g.idx(x, y, z)] = sampleOccupancy(av, glm::ivec3(x, y, z));
    };
    // 39 (A2f step 1b): split by z slabs over the workers (each cell its own slot - the same result); a small box stays on this thread
    const int rows = r1 - r0;
    if (rows <= 0) return;
    const size_t cellsPerRow = g.cellCount() / static_cast<size_t>(std::max(1, occupancyRows(av)));
    const int workers = (m_occThreads > 1 && cellsPerRow * static_cast<size_t>(rows) >= 32768) ? std::min(m_occThreads, rows) : 1;
    if (workers == 1) slab(r0, r1);
    else {
        std::vector<std::thread> pool;
        for (int i = 1; i < workers; ++i) pool.emplace_back(slab, r0 + rows * i / workers, r0 + rows * (i + 1) / workers);
        slab(r0, r0 + rows / workers);
        for (auto& t : pool) t.join();
    }
}

void WaterCoreManager::finishOccupancyRead(Av& av) {
    av.occDirty = false;
    // the GPU reads occupancy from the grid, and so does the Phase F surface extraction: mirror the cache (58.3: one copy - the cache
    // is in the grid's idx() order; cell by cell it was a single-threaded walk of the box)
    std::copy(av.occCache.begin(), av.occCache.end(), av.grid->occData().begin());
    if (av.gpuVol) av.gpuDirty = true;
}

void WaterCoreManager::refreshOccupancyLocal(Av& av, const std::vector<SolidsChangeBox>& boxes) {
    const auto t0 = std::chrono::steady_clock::now();
    WaterGrid& g = *av.grid;
    const glm::ivec3 o = g.spec().origin, n(g.nx(), g.ny(), g.nz());
    const int per = av.per;   // cells per voxel per axis (cells are 1 / per of a voxel: exact integer ranges)
    std::vector<int> changed;
    long resampled = 0;
    for (const SolidsChangeBox& b : boxes) {
        // the cells that overlap world voxels [lo, hi + 1), padded one cell each side (margin, not a dependency: a cell samples
        // only the voxels it overlaps)
        glm::ivec3 lo, hi;
        for (int a = 0; a < 3; ++a) {
            lo[a] = b.lo[a] * per - o[a] - 1;
            hi[a] = (b.hi[a] + 1) * per - 1 - o[a] + 1;
            lo[a] = std::max(lo[a], 0); hi[a] = std::min(hi[a], n[a] - 1);
        }
        if (lo.x > hi.x || lo.y > hi.y || lo.z > hi.z) continue;   // not in this volume
        for (int z = lo.z; z <= hi.z; ++z) for (int y = lo.y; y <= hi.y; ++y) for (int x = lo.x; x <= hi.x; ++x) {
            const size_t i = g.idx(x, y, z);
            const Occ s = sampleOccupancy(av, glm::ivec3(x, y, z));
            ++resampled;
            if (s == av.occCache[i]) continue;
            av.occCache[i] = s; g.occ(x, y, z) = s;
            changed.push_back(static_cast<int>(i));
            ++av.occGen;   // 58.10
        }
    }
    ++av.occLocalRefreshes; av.occCellsResampled = resampled; av.occCellsChanged = static_cast<long>(changed.size());
    av.occRefreshMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    av.gpuPatchMs = 0.0;
    if (changed.empty()) return;   // a remesh, a far edit, a chunk streamed beside the box: nothing for this water
    av.solver->wake();
    // a pending full upload carries the grid anyway; otherwise patch the device in place (no read-back, no re-upload)
    if (av.gpuVol && m_gpu && !av.gpuDirty) {
        const auto tp = std::chrono::steady_clock::now();
        m_gpu->updateOccupancy(*av.gpuVol, g, changed);
        av.gpuPatchMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tp).count();
        ++av.gpuPatches;
        av.gpuLast.asleep = false;
    }
}

void WaterCoreManager::releaseChangedSeedFloors(Av& av) {
    if (!av.gpuVol || !m_gpu || av.seededRunBottoms.empty()) return;
    const GridSpec& sp = av.grid->spec();
    std::vector<int> columns;
    for (const auto& [key, bottoms] : av.seededRunBottoms) {
        const auto hit = av.seededRunBedHashes.find(key);
        if (hit == av.seededRunBedHashes.end() || hit->second.size() != bottoms.size()) continue;
        bool changed = false;
        for (size_t k = 0; k < bottoms.size(); ++k)
            if (hit->second[k] != runBedHash(av, key.first, key.second, bottoms[k])) { changed = true; break; }
        if (!changed) continue;
        const int x0 = std::max(0, key.first * av.per - sp.origin.x);
        const int x1 = std::min(av.grid->nx() - 1, (key.first + 1) * av.per - 1 - sp.origin.x);
        const int z0 = std::max(0, key.second * av.per - sp.origin.z);
        const int z1 = std::min(av.grid->nz() - 1, (key.second + 1) * av.per - 1 - sp.origin.z);
        for (int z = z0; z <= z1; ++z) for (int x = x0; x <= x1; ++x)
            columns.push_back(x + av.grid->nx() * z);
    }
    if (!columns.empty()) {
        std::sort(columns.begin(), columns.end()); columns.erase(std::unique(columns.begin(), columns.end()), columns.end());
        m_gpu->releaseSeedFloors(*av.gpuVol, columns);
    }
}

void WaterCoreManager::markSolidsDirty() {
    for (auto& av : m_avs) { av->occDirty = true; av->solver->wake(); }
}

bool WaterCoreManager::step(int id, int ticks, float dt, AvRecord* out) {
    for (auto& av : m_avs) {
        if (av->id != id) continue;
        refreshOccupancy(*av);
        if (av->backend == "gpu") { if (av->gpuVol && m_gpu) m_gpu->setDroplets(*av->gpuVol, m_dstats.on); stepGpu(*av, ticks, dt); ++av->stepCount; collectBirths(*av, dt); }
        else for (int i = 0; i < ticks; ++i) { av->last = av->solver->step(dt); av->residueDropped += av->last.residueDropped; ++av->stepCount; collectBirths(*av, dt); }
        stepDroplets(dt * static_cast<float>(ticks));
        stepRipples(dt * static_cast<float>(ticks));
        if (out) *out = record(*av);
        return true;
    }
    return false;
}

void WaterCoreManager::updateKeptMemory(double freeBudgetMs) {
    // L4 (42.4 item 7): a paced wake whose box is no longer slept (a load, a world switch, a new volume over it) is dropped here too -
    // the touch pump may not run in a frame with no water boxes
    for (size_t k = m_jobs.size(); k-- > 0;) {
        const long si = sleptIndex(m_jobs[k].lo, m_jobs[k].hi);
        if (si >= 0 && m_slept[static_cast<size_t>(si)].waking) continue;
        ++m_paced.cancelled; endWakeJob(m_jobs[k]); m_jobs.erase(m_jobs.begin() + static_cast<long>(k));
    }
    if (!m_gpu) return;
    const WaterLocality& L = s_locality;
    // A partially drawn generated lake is also only partially resident in the
    // span reader.  Sizing a spare from it under-counts the patch pool, then the
    // impact allocates and clears the missing buffers in one frame.  Pending
    // record tiles invalidate an existing speculative set for the same reason.
    const bool patchNear = s_patchSpare.on && L.memoryM > 0.0f && !L.testKeepMemoryOff &&
                           m_recordStats.pending == 0 && patchRecordNearView();
    if (m_patchSpare || m_patchPrewarm) {   // 58 item 1 / L15: a spare waits only while patchable water is near the viewer
        const bool near = patchNear;
        if (!near) { releasePatchSpare(); m_gridSpare.reset(); }
    }
    if (!m_patchSpare && !m_patchPrewarm && patchNear && m_patchJobs.empty()) {
        bool livePatch = false;
        for (const auto& av : m_avs) livePatch = livePatch || av->isPatch;
        if (!livePatch) startPatchPrewarm();
    }
    if (m_patchPrewarm) {
        std::string err;
        // Pipeline objects and the large cleared buffer set are independent of a
        // future patch's exact occupancy.  Build one bounded piece of each per idle
        // frame instead of spending the falling body's lead time on them.
        m_gpu->warmPipelineStep(&err);
        const int left = m_gpu->stepKeptAlloc(m_patchPrewarm, s_wakeBudgetMs, &err);
        if (left == 0) {
            m_patchSpare = m_patchPrewarm; m_patchPrewarm = 0;
            ++m_keptMem.patchSpareKept;
        } else if (left < 0) {
            m_patchPrewarm = 0;
        }
    }
    if (!s_patchSpare.on) m_gridSpare.reset();
    // orphans: a kept set whose box no longer sleeps (re-slept, loaded over, forgotten) - nothing will ever adopt it
    for (size_t i = m_kept.size(); i-- > 0;) {
        bool slept = false;
        for (const SleptVolume& s : m_slept) if (s.lo == m_kept[i].lo && s.hi == m_kept[i].hi) { slept = true; break; }
        if (slept && !L.testKeepMemoryOff) continue;
        m_gpu->releaseKept(m_kept[i].handle); m_kept.erase(m_kept.begin() + static_cast<long>(i)); ++m_keptMem.releasedOrphan;
    }
    if (!m_kept.empty()) {
        std::vector<WaterLocality::KeptBox> boxes;
        for (const KeptEntry& k : m_kept) boxes.push_back({k.lo, k.hi, m_gpu->keptHeldBytes(k.handle)});
        const std::vector<size_t> out = WaterLocality::keptToRelease(boxes, m_view, L.memoryM, L.memoryCapMb);
        for (size_t j = out.size(); j-- > 0;) {
            const size_t i = out[j];
            const bool far = L.memoryM <= 0.0f || WaterLocality::horizontalDistanceToBox(m_view, glm::vec2(m_kept[i].lo.x, m_kept[i].lo.z),
                                                                                         glm::vec2(m_kept[i].hi.x + 1, m_kept[i].hi.z + 1)) > L.memoryM;
            ++(far ? m_keptMem.releasedFar : m_keptMem.releasedCap);
            m_gpu->releaseKept(m_kept[i].handle); m_kept.erase(m_kept.begin() + static_cast<long>(i));
        }
    }
    if (freeBudgetMs != 0.0) { m_gpu->pumpRelease(freeBudgetMs); m_keptMem.maxPumpMs = std::max(m_keptMem.maxPumpMs, m_gpu->keptStats().lastFreeMs); }
    if (freeBudgetMs != 0.0) m_gpu->pumpKeptClear(kKeptFreeMsPerFrame);   // 58 item 1: kept host memory cleared ahead of its adoption
    if (freeBudgetMs != 0.0 && m_gridSpare && !m_gridSpareClear) m_gridSpareClear = m_gridSpare->clearStep(m_gridSpareCursor, kGridClearPerFrame);   // 58
}

bool WaterCoreManager::patchRecordNearView() const {
    const WaterLocality& L = s_locality;
    for (const SleptVolume& sv : m_slept)
        if (sv.partialWake && WaterLocality::horizontalDistanceToBox(m_view, glm::vec2(sv.lo.x, sv.lo.z),
                                                                     glm::vec2(sv.hi.x + 1, sv.hi.z + 1)) <= L.memoryM)
            return true;
    // Generated lakes live only in the record; their temporary SleptVolume is made
    // after a falling body appears.  The old locality test therefore released every
    // patch spare and could not prepare the first one.  A wet drawn record tile is the
    // corresponding proof that generated water is both resident and near the viewer.
    for (const auto& [key, tile] : m_recordTiles) {
        if (!tile.wet) continue;
        const glm::vec2 lo(static_cast<float>(key.first * kRecordTile), static_cast<float>(key.second * kRecordTile));
        const glm::vec2 hi = lo + glm::vec2(static_cast<float>(kRecordTile));
        if (WaterLocality::horizontalDistanceToBox(m_view, lo, hi) <= L.memoryM) return true;
    }
    return false;
}

void WaterCoreManager::startPatchPrewarm() {
    if (!m_gpu || !m_spanReader || m_patchSpare || m_patchPrewarm || !s_patchSpare.on) return;
    std::pair<int, int> centre{0, 0};
    float best = std::numeric_limits<float>::infinity();
    std::vector<std::pair<int, int>> candidates;
    int allTx0 = std::numeric_limits<int>::max(), allTx1 = std::numeric_limits<int>::min();
    int allTz0 = std::numeric_limits<int>::max(), allTz1 = std::numeric_limits<int>::min();
    float yLo = std::numeric_limits<float>::infinity(), yHi = -std::numeric_limits<float>::infinity();
    for (const auto& [key, tile] : m_recordTiles) {
        if (!tile.wet || !(tile.yHi > tile.yLo)) continue;
        candidates.push_back(key);
        allTx0 = std::min(allTx0, key.first); allTx1 = std::max(allTx1, key.first);
        allTz0 = std::min(allTz0, key.second); allTz1 = std::max(allTz1, key.second);
        yLo = std::min(yLo, tile.yLo); yHi = std::max(yHi, tile.yHi);
        const glm::vec2 lo(static_cast<float>(key.first * kRecordTile), static_cast<float>(key.second * kRecordTile));
        const glm::vec2 hi = lo + glm::vec2(static_cast<float>(kRecordTile));
        const float d = WaterLocality::horizontalDistanceSqToBox(m_view, lo, hi);
        if (d < best) { best = d; centre = key; }
    }
    if (candidates.empty() || !(yHi > yLo)) return;

    const float radius = std::max(WaterCoreGpu::s_disturbanceRadiusM, WaterCoreGpu::s_disturbanceBandM + 2.0f) + kPatchMarginM;
    const int k = static_cast<int>(std::ceil(radius / static_cast<float>(kRecordTile)));
    const int tx0 = centre.first - k, tx1 = centre.first + k;
    const int tz0 = centre.second - k, tz1 = centre.second + k;

    const int loY = static_cast<int>(std::floor(yLo)), hiY = static_cast<int>(std::ceil(yHi));
    const int per = kWaterCellsPerMeter;
    GridSpec spec;
    spec.origin = glm::ivec3(tx0 * kRecordTile * per, loY * per, tz0 * kRecordTile * per);
    spec.dims = glm::ivec3((tx1 - tx0 + 1) * kRecordTile * per,
                           (hiY - loY + 1) * per,
                           (tz1 - tz0 + 1) * kRecordTile * per);
    spec.h = 1.0f / static_cast<float>(per);

    // Match wakePatch's production pool estimate against the largest patch footprint
    // that can be centred on nearby drawn water.  The camera's own tile can be over a
    // shallow shelf while a block lands in a deeper tile a few metres away; sizing from
    // only the camera-centred 5x5 square was 9.4% short in RiverCarve.
    std::vector<ColumnRuns> runs;
    m_spanReader(glm::ivec3(allTx0 * kRecordTile, loY, allTz0 * kRecordTile),
                 glm::ivec3((allTx1 + 1) * kRecordTile - 1, hiY,
                            (allTz1 + 1) * kRecordTile - 1), runs);
    const int by = std::max(1, WaterCoreGpu::s_brickHeight);
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    std::map<std::pair<int, int>, double> tileBricks;
    for (const auto& column : runs) for (const auto& run : column.runs)
        tileBricks[{floorDiv(column.x, kRecordTile), floorDiv(column.z, kRecordTile)}] +=
            std::floor(run.topY * per / by) - std::floor(run.bottomY * per / by) + 3.0;
    double bricks = 0.0;
    for (const auto& c : candidates) {
        double footprint = 0.0;
        for (int tz = c.second - k; tz <= c.second + k; ++tz)
            for (int tx = c.first - k; tx <= c.first + k; ++tx) {
                const auto it = tileBricks.find({tx, tz});
                if (it != tileBricks.end()) footprint += it->second;
            }
        bricks = std::max(bricks, footprint);
    }
    const double perColumn = (static_cast<double>(per) / 8.0) * (static_cast<double>(per) / 8.0);
    const double factor = s_patchPoolFactorForTest > 0.0 ? s_patchPoolFactorForTest : kPatchPoolFactor;
    size_t slots = static_cast<size_t>(std::ceil(factor * bricks * perColumn)) + 2;
    if (slots <= WaterCoreGpu::kInitialSlots + 2) slots = 0;

    BrickOptions bo{true, 0, false, 0, -1};
    bo.initialSlots = slots;
    std::string err;
    m_patchPrewarm = m_gpu->beginKeptAlloc(spec, bo, &err);
}

void WaterCoreManager::releasePatchSpare() {
    if (!m_patchSpare && !m_patchPrewarm) return;
    if (m_gpu) {
        if (m_patchSpare) m_gpu->releaseKept(m_patchSpare);   // queued: pumpRelease frees it a few buffers a frame
        if (m_patchPrewarm) m_gpu->releaseKept(m_patchPrewarm);
    }
    m_patchSpare = 0; m_patchPrewarm = 0; ++m_keptMem.patchSpareReleased;
}

WaterCoreManager::KeptMemoryStats WaterCoreManager::keptMemoryStats() const {
    KeptMemoryStats s = m_keptMem;
    s.ponds = m_kept.size();
    s.patchSpareHeld = m_patchSpare != 0;
    s.gridSpareHeld = m_gridSpare != nullptr; s.gridSpareClear = m_gridSpareClear;
    s.patchSpareBytes = m_patchSpare && m_gpu ? m_gpu->keptHeldBytes(m_patchSpare) : 0;
    s.patchSpareSlots = m_patchSpare && m_gpu ? m_gpu->keptSlots(m_patchSpare) : 0;
    if (m_gpu) {
        const auto g = m_gpu->keptStats();
        s.heldBytes = g.heldBytes; s.releasingBytes = g.queuedBytes; s.buffersAdopted = g.buffersAdopted; s.buffersAllocated = g.buffersAllocated;
    }
    return s;
}

void WaterCoreManager::update(float dt) {
    using UClock = std::chrono::steady_clock;
    auto ums = [](UClock::time_point a) { return std::chrono::duration<double, std::milli>(UClock::now() - a).count(); };
    UpdateCpu pre;   // 58 item 1: the three calls before the realtime return, timed (a hitch's update was outside every lap)
    m_gpuFrameTiming = {};
    { const auto t = UClock::now(); checkRecordResidency(); pre.residency = ums(t); }   // 32.4: before the realtime return - a harness that steps by hand still follows residency
    { const auto t = UClock::now(); updateKeptMemory(); pre.kept = ums(t); }            // L3 (41): kept memory follows the viewer; the given-up part freed a little each frame
    { const auto t = UClock::now(); stepRetiring(); pre.retiring = ums(t); }            // 57.8: a returning patch's tiles, a few a frame (a sleep at this frame's end starts next frame)
    { const auto t = UClock::now();
      if (s_generatedWake || !m_slept.empty()) dropIdleGeneratedBoxes();   // 58 item 2: a generated box goes with its last patch (cheap: a box list)
      pre.generatedCleanup = ums(t); }
    // A generated lake is normally visible for many frames before anything hits it.
    // Pipelines are small and independent of patch dimensions, so build one per idle
    // frame instead of making the first falling body spend its finite lead time on all
    // 24 of them. Device buffers remain demand-built because they hold hundreds of MB.
    { const auto t = UClock::now();
      if (m_gpu && m_recordStats.wetTiles > 0 && m_patchJobs.empty() && !m_recordPipelinesWarm && !m_recordPipelineWarmFailed) {
          std::string warmErr;
          const int missing = m_gpu->warmPipelineStep(&warmErr);
          if (missing < 0) { m_recordPipelineWarmFailed = true; m_sleptWake.lastError = warmErr; }
          else if (missing == 0) m_recordPipelinesWarm = true;
      }
      pre.pipelineWarm = ums(t); }
    { const auto t = UClock::now();
      pumpPatchJobs(0);   // 58.3: patches building over frames, a stage or more a frame under s_wakeBudgetMs
      pre.patchPump = ums(t); }
    if (!m_realtime) return;
    m_updateCpu = pre;
    ++WaterHostProfile::frames;   // 27.28
    int ticks = 1; float tickDt = dt;   // 27.26: the fixed water tick
    const int tickCap = std::clamp(s_maxTicksPerFrame, 1, kMaxTicksPerFrame);
    if (s_fixedTickS > 0.0f) {
        m_tickAccum += dt;
        ticks = static_cast<int>(std::floor(m_tickAccum / s_fixedTickS));
        if (ticks > tickCap) { m_ticksDropped += ticks - tickCap; ticks = tickCap; m_tickAccum = 0.0; }
        else m_tickAccum -= ticks * static_cast<double>(s_fixedTickS);
        tickDt = s_fixedTickS;
    }
    long wokeBefore = 0;   // 58.10: a frame that woke no tile prefetches one tile's seed
    for (const auto& av : m_avs) wokeBefore += av->tilesWoken;
    for (auto& av : m_avs) {
        int avTicks = ticks;
        // 62.14: async meant "do not wait in this frame", but step() collected the prior call
        // with an unlimited fence wait at its top.  On the fixed-tick realtime path, retain the
        // tick per volume until that fence is already signalled.  No variable-dt call is deferred:
        // an integer backlog could not reproduce its elapsed time exactly.
        if (s_deferBusyAsync && m_realtime && s_fixedTickS > 0.0f && av->backend == "gpu" && av->gpuVol && m_gpu) {
            if (!m_gpu->readyForStep(*av->gpuVol)) {
                av->deferredTicks += ticks;
                ++m_asyncDeferral.busyFrames;
                m_asyncDeferral.deferredTicks += ticks;
                long backlog = 0;
                for (const auto& x : m_avs) backlog += x->deferredTicks;
                m_asyncDeferral.maxBacklogTicks = std::max(m_asyncDeferral.maxBacklogTicks, backlog);
                continue;
            }
            const int recovered = std::min(av->deferredTicks, std::max(0, tickCap - avTicks));
            avTicks += recovered;
            av->deferredTicks -= recovered;
            m_asyncDeferral.recoveredTicks += recovered;
        }
        // A frame with no 60 Hz water tick still has useful time for an inert patch to
        // carry one queued record-tile seed to the device. This is not a solver step:
        // WaterCoreGpu selects its surface-only path and runs a zero-length tick loop.
        // Tick-gating these calls discarded half the preparation frames around 120 fps,
        // then the falling body's contact deadline forced the remaining tiles at once.
        const bool surfaceQueued = av->gpuVol && (!av->gpuVol->surfPending.empty() || !av->gpuVol->surfRows.empty()) && !s_surfQueuedStaysAsleepForTest;
        const bool zeroTickPreparation = avTicks == 0 && av->backend == "gpu" && av->gpuVol &&
            (av->gpuVol->asleep || av->gpuVol->preparationHold) && (!av->pendingTileWakes.empty() || surfaceQueued);
        if (avTicks == 0 && !zeroTickPreparation) continue;   // droplets and ripples still run once per render frame below
        { const auto t = UClock::now(); refreshOccupancy(*av); m_updateCpu.occupancy += ums(t); }
        const auto t = UClock::now();
        if (av->backend == "gpu") {
            if (av->gpuVol && m_gpu) m_gpu->setDroplets(*av->gpuVol, m_dstats.on);
            // 58.3: a volume with tile wakes queued steps (its wakes run in stepGpu, right before the call that carries their seed) - in
            // the asleep branch a tile was woken with no call after it: drawn by nobody until something woke the volume
            // ... and a volume with host surface writes queued (a tile woken BETWEEN frames - an API write's wakeRecordedNear, a test's
            // hook): asleep it never stepped, so the surface-only call never ran and the tile stayed drawn by nobody
            // (ASleepingPatchsWokenTileIsDrawnByTheNextCall: 10 of 10 frames before this)
            if (!av->gpuLast.asleep || (av->gpuVol && !av->gpuVol->asleep) || !av->pendingTileWakes.empty() || surfaceQueued) {
                { const auto tc = UClock::now(); stepGpu(*av, avTicks, tickDt); m_updateCpu.stepCall += ums(tc); }
                ++av->stepCount;
                if (av->gpuVol && av->gpuVol->preparationHold)
                    av->fieldStep = av->stepCount;   // wakeTile already patched the inert host field; no solver surface exists to read
                { const auto tb = UClock::now(); collectBirths(*av, avTicks * tickDt); m_updateCpu.births += ums(tb); }
            } else {
                recordTilesStep(*av, dt, false);   // §27 W1b: an asleep body steps nothing, but its frozen tiles still count toward the record (58.3: its wakes wait for a step)
                if (av->tallBand > 0.0f && std::isnan(av->tallRestY)) captureTallRest(*av);   // 27.22: the rest level, read while it sleeps
            }
        }
        else if (!av->solver->asleep()) {
            for (int t = 0; t < avTicks && !av->solver->asleep(); ++t) { av->last = av->solver->step(tickDt); av->residueDropped += av->last.residueDropped; }
            ++av->stepCount; collectBirths(*av, avTicks * tickDt);
        }
        m_updateCpu.step += ums(t);
    }
    {   long wokeAfter = 0;
        for (const auto& av : m_avs) wokeAfter += av->tilesWoken;
        if (wokeAfter == wokeBefore) {
            const auto t = UClock::now();
            prefetchTileSeeds();   // 58.10: separate from the solver step; can build/queue a tile seed
            m_updateCpu.prefetch = ums(t);
        }
    }
    { const auto t = UClock::now(); stepDroplets(dt); m_updateCpu.droplets = ums(t); }   // 21: flight + landing (deposits reach a GPU volume at its next step)
    { const auto t = UClock::now(); stepRipples(dt); m_updateCpu.ripples = ums(t); }     // 22: the sub-cell wave layer
    const auto tSleep = UClock::now();
    sleepRested();
    m_updateCpu.sleep = ums(tSleep);
}

WaterCoreManager::AsyncDeferralStats WaterCoreManager::asyncDeferralStats() const {
    AsyncDeferralStats out = m_asyncDeferral;
    for (const auto& av : m_avs) out.backlogTicks += av->deferredTicks;
    return out;
}

void WaterCoreManager::sleepRested() {
    // Phase D (16.2): a volume that slept this tick writes back and frees itself (auto_sleep). Ids
    // first - sleep() destroys. A refused write-back (held or non-resident columns) leaves the
    // volume alive and is reported through the drained records, never silent.
    std::vector<int> slept;
    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    for (const auto& av : m_avs) if (av->autoSleep && isAsleep(*av) && !m_pool.anyFor(av->id) && !(av->ripple && !av->ripple->asleep()) && nowS >= av->noSleepBefore) slept.push_back(av->id);   // 32: not inside a woken volume's grace   // 21: not with droplets in flight; 22 (F5): nor with rings running
    for (int id : slept) {
        WriteBackRecord rec = sleep(id, false);
        if (!rec.ok) { for (auto& av : m_avs) if (av->id == id) av->autoSleep = false; }   // once: do not retry every tick
        m_autoSlept.push_back(std::move(rec));
    }
}

bool WaterCoreManager::unitMap(int id, std::vector<glm::vec4>& units, glm::ivec3& dims, glm::ivec3& cellOffset, float& h) const {
    for (const auto& av : m_avs) {
        if (av->id != id) continue;
        if (!av->gpuVol || !m_gpu) return false;
        h = av->h;
        return m_gpu->readUnits(*av->gpuVol, units, dims, cellOffset);
    }
    return false;
}
void WaterCoreManager::setUnitCapture(bool on) { WaterCoreGpu::s_unitCapture = on; }
void WaterCoreManager::setKernelTiming(bool on, bool reset) {
    WaterCoreGpu::s_kernelTiming = on;
    if (reset) { for (double& m : WaterCoreGpu::s_tsMs) m = 0.0; WaterCoreGpu::s_tsCalls = 0; }
}
namespace { const char* const kStageNames[] = {"start", "residency", "sources", "transport", "vel_advect", "compaction", "forces", "classify", "sweeps",
                                               "vel_update", "extrapolate", "settle", "sweep_births", "brick_record", "reduce", "surface_kernel", "surface_copy",
                                               "surface_draw_copy", "surface_mesh", "surface_host_copy", "reduce_surface"};
static_assert(sizeof(kStageNames) / sizeof(kStageNames[0]) == WaterCoreGpu::TsLabelCount, "one name per label");
static_assert(WaterCoreGpu::TsLabelCount == 21, "CallLogRow::stageMs holds one entry per label"); }
std::vector<std::pair<std::string, double>> WaterCoreManager::kernelTiming(long& calls) {
    calls = WaterCoreGpu::s_tsCalls;
    std::vector<std::pair<std::string, double>> out;
    for (int k = 1; k < WaterCoreGpu::TsLabelCount; ++k) out.push_back({kStageNames[k], WaterCoreGpu::s_tsMs[k]});
    return out;
}
void WaterCoreManager::setCallLog(bool on, bool reset) {
    WaterCoreGpu::s_callLog = on;
    if (reset) { WaterCoreGpu::s_callLogRows.clear(); WaterCoreGpu::s_callLogNextStage = 1; }
}
bool WaterCoreManager::callLogOn() { return WaterCoreGpu::s_callLog; }
const std::vector<WaterCoreGpu::CallLogRow>& WaterCoreManager::callLog() { return WaterCoreGpu::s_callLogRows; }
const char* WaterCoreManager::kernelStageName(int label) { return (label >= 0 && label < WaterCoreGpu::TsLabelCount) ? kStageNames[label] : "?"; }
bool WaterCoreManager::unitCapture() { return WaterCoreGpu::s_unitCapture; }

bool WaterCoreManager::setAutoSleep(int id, bool on) {
    for (auto& av : m_avs) if (av->id == id) { av->autoSleep = on; return true; }
    return false;
}

double WaterCoreManager::seedFromSpans(int id) {
    if (!m_spanReader) return -1.0;
    for (auto& av : m_avs) if (av->id == id) return seedAv(*av);
    return -1.0;
}

double WaterCoreManager::seedAv(Av& avr, std::vector<ColumnRuns>* seeded) {
    if (!m_spanReader) return -1.0;
    {   Av* av = &avr;   // (the body below is seedFromSpans' as it was; L4 seeds a volume that is not in m_avs yet)
        using SClock = std::chrono::steady_clock;   // A2f: the parts' times (m_seedSplit)
        auto ms = [](SClock::time_point x, SClock::time_point y) { return std::chrono::duration<double, std::milli>(y - x).count(); };
        const auto s0 = SClock::now();
        std::vector<ColumnRuns> runs;
        m_spanReader(av->minVoxel, av->maxVoxel, runs);
        const auto s1 = SClock::now();
        // §27.8: the seed fills AIR cells only - the grid's occupancy must be the world's now (the GPU path mirrors it at create,
        // a CPU volume's grid never did)
        refreshOccupancy(*av);
        for (int z = 0; z < av->grid->nz(); ++z) for (int y = 0; y < av->grid->ny(); ++y) for (int x = 0; x < av->grid->nx(); ++x)
            av->grid->occ(x, y, z) = av->occCache[av->grid->idx(x, y, z)];
        const auto s2 = SClock::now();
        const double placed = seedGridFromRuns(*av->grid, runs);
        m_seedSplit = {ms(s0, s1), ms(s1, s2), ms(s2, SClock::now())};
        av->seededMass = placed;
        av->seededRunBottoms.clear();
        av->seededRunTops.clear();
        av->seededRunBedHashes.clear();
        for (const ColumnRuns& c : runs) {
            auto& bottoms = av->seededRunBottoms[{c.x, c.z}];
            auto& tops = av->seededRunTops[{c.x, c.z}];
            auto& hashes = av->seededRunBedHashes[{c.x, c.z}];
            for (const ColumnRun& r : c.runs) { bottoms.push_back(r.bottomY); tops.push_back(r.topY); hashes.push_back(runBedHash(*av, c.x, c.z, r.bottomY)); }
        }
        av->seededColumns.clear();
        for (const auto& c : runs) { WaterBodyTable::ColumnMass m; m.x = c.x; m.z = c.z; for (const auto& r : c.runs) { m.mass += r.mass; m.top = std::max(m.top, r.topY); } av->seededColumns.push_back(m); }
        av->solver->wake();
        av->gpuDirty = true; av->gpuStale = false;
        if (av->gpuVol) av->gpuLast = GpuStepStats{};
        if (seeded) *seeded = std::move(runs);   // L4: what the seed read, for the go-live check (42.3: the record changed meanwhile?)
        return placed;
    }
}

uint64_t WaterCoreManager::runBedHash(const Av& av, int vx, int vz, float bottomY) const {
    // A record column is one world voxel wide while this solver has `per` cells across it. Hash the three solver layers straddling
    // the saved run bottom: those are exactly the bed cells that decide whether the lattice boundary may be translated back. This is
    // local (unlike occGen, which also advances for an identical conservative re-read after unrelated chunk activity) and cheap.
    const GridSpec& sp = av.grid->spec();
    const int gx0 = std::max(0, vx * av.per - sp.origin.x), gx1 = std::min(av.grid->nx() - 1, (vx + 1) * av.per - 1 - sp.origin.x);
    const int gz0 = std::max(0, vz * av.per - sp.origin.z), gz1 = std::min(av.grid->nz() - 1, (vz + 1) * av.per - 1 - sp.origin.z);
    const int wy = static_cast<int>(std::floor(bottomY / av.h + 1e-5f));
    const int gy0 = std::max(0, wy - 1 - sp.origin.y), gy1 = std::min(av.grid->ny() - 1, wy + 1 - sp.origin.y);
    if (gx1 < gx0 || gy1 < gy0 || gz1 < gz0) return 0;   // the saved column/run is outside this grid, so it cannot be anchored
    uint64_t h = 1469598103934665603ull;
    auto add = [&](uint64_t v) { h ^= v; h *= 1099511628211ull; };
    add(static_cast<uint64_t>(gx1 - gx0 + 1)); add(static_cast<uint64_t>(gy1 - gy0 + 1)); add(static_cast<uint64_t>(gz1 - gz0 + 1));
    for (int z = gz0; z <= gz1; ++z) for (int y = gy0; y <= gy1; ++y) for (int x = gx0; x <= gx1; ++x)
        add(static_cast<uint64_t>(av.occCache[av.grid->idx(x, y, z)]) + 1ull);
    return h;
}

bool WaterCoreManager::runTopForMass(const Av& av, int vx, int vz, float bottomY, double mass, float& topY) const {
    const GridSpec& sp = av.grid->spec();
    const int gx0 = std::max(0, vx * av.per - sp.origin.x), gx1 = std::min(av.grid->nx() - 1, (vx + 1) * av.per - 1 - sp.origin.x);
    const int gz0 = std::max(0, vz * av.per - sp.origin.z), gz1 = std::min(av.grid->nz() - 1, (vz + 1) * av.per - 1 - sp.origin.z);
    if (gx1 < gx0 || gz1 < gz0 || mass < 0.0) return false;
    const double cellArea = static_cast<double>(av.h) * av.h;
    double left = mass;
    int wy = static_cast<int>(std::floor(bottomY / av.h + 1e-5f));
    bool foundAir = false;
    for (;; ++wy) {
        const int gy = wy - sp.origin.y;
        const float layerLo = static_cast<float>(wy) * av.h;
        const float lo = std::max(bottomY, layerLo), hi = layerLo + av.h;
        if (hi <= lo) continue;
        int open = 0;
        if (gy >= 0 && gy < av.grid->ny()) {
            for (int z = gz0; z <= gz1; ++z) for (int x = gx0; x <= gx1; ++x)
                open += av.occCache[av.grid->idx(x, gy, z)] != Occ::Solid ? 1 : 0;
        } else if (gy >= av.grid->ny()) open = (gx1 - gx0 + 1) * (gz1 - gz0 + 1);
        else return false;
        const double area = static_cast<double>(open) * cellArea;
        if (area <= 0.0) { if (foundAir && left > 1e-9) return false; continue; }
        foundAir = true;
        const double capacity = area * static_cast<double>(hi - lo);
        if (left <= capacity + 1e-9) { topY = lo + static_cast<float>(std::max(0.0, left) / area); return true; }
        left -= capacity;
    }
}

void WaterCoreManager::anchorRunsToPrior(const Av& av, std::vector<ColumnRuns>& runs) const {
    if (av.occDirty) return;   // a notified edit not sampled yet: never validate it against stale occupancy
    // The stored bottom may be on either side of today's physical bed: old generated records can
    // begin several solver cells inside the unchanged terrain, while old cavities put the live
    // lattice below it. Shift magnitude cannot distinguish either representation mismatch from an
    // edit. The local bed hash can; it was captured at wake and changes when the terrain actually does.
    const float levelMax = av.h * 1.01f;
    for (ColumnRuns& c : runs) {
        const auto seeded = av.seededRunBottoms.find({c.x, c.z});
        const auto tops = av.seededRunTops.find({c.x, c.z});
        const auto hashes = av.seededRunBedHashes.find({c.x, c.z});
        if (c.held || seeded == av.seededRunBottoms.end() || tops == av.seededRunTops.end() || hashes == av.seededRunBedHashes.end() ||
            c.runs.size() != seeded->second.size() || c.runs.size() != tops->second.size() || c.runs.size() != hashes->second.size()) continue;
        for (size_t k = 0; k < c.runs.size(); ++k) {
            ColumnRun& now = c.runs[k];
            const float wasBottom = seeded->second[k];
            if (hashes->second[k] != runBedHash(av, c.x, c.z, wasBottom)) continue;
            // The solver top is already §58.18's level, except when an off-lattice bottom entered a lower cell and no §66 fill
            // reached it; the mass over the restored bed is then the right level. If §66 did supply that representation fill,
            // converting it again makes the opposite +55 mm step. The run's own prior level (not a universal level) selects the
            // representation that round-trips this unchanged local bed while retaining the closer physical outcome.
            float massTop = now.topY;
            if (runTopForMass(av, c.x, c.z, wasBottom, now.mass, massTop) &&
                std::abs(massTop - tops->second[k]) < std::abs(now.topY - tops->second[k])) now.topY = massTop;
            // A returning splash patch is asleep: a remaining sub-cell offset from this same column's pre-splash level is the
            // frozen/live representation seam, not a wave still in flight. Snap only that local residual. River reaches are not
            // patches, larger outcomes remain, and an edited bed never reaches this point because its hash differs.
            if (av.isPatch && std::abs(now.topY - tops->second[k]) <= levelMax) now.topY = tops->second[k];
            now.bottomY = wasBottom;
        }
    }
}

WriteBackRecord WaterCoreManager::sleep(int id, bool force) {
    WriteBackRecord rec; rec.id = id; rec.forced = force;
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == id) av = a.get();
    if (!av) { rec.error = "no such volume"; return rec; }
    if (!m_spanWriter) { rec.error = "no span writer installed (the application owns the chunks)"; return rec; }
    auto hs = WaterHostProfile::Clock::now();   // 57.7: the sleep frame, by part (a patch's return to the record read 255 ms, untimed)
    // 58.3 item 1 (H3): a GPU volume with tiles already recorded holds cells only in the others (a recorded column's bricks are
    // freed) - so only those are read back (one submission) and turned into runs. The whole-grid read was 19 ms live (39 in the 60 m
    // rig) and the runs from it 7-8 ms, for a patch with 10 of its 25 tiles still in cells; the recorded columns' runs were then all
    // dropped by the filter below. Every tile recorded: nothing read at all
    bool allRecorded = false, byTiles = false;
    std::vector<std::pair<int, int>> liveTiles;
    if (av->gpuVol && av->gpuVol->bricked && av->gpuVol->sparse && av->backend == "gpu" && !av->recordedTileList.empty() && !s_sleepReadsAllForTest) {
        auto fd = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
        int tiles = 0;
        for (int tz = fd(av->minVoxel.z, kRecordTile); tz <= fd(av->maxVoxel.z, kRecordTile); ++tz)
            for (int tx = fd(av->minVoxel.x, kRecordTile); tx <= fd(av->maxVoxel.x, kRecordTile); ++tx) {
                ++tiles;
                if (std::find(av->recordedTileList.begin(), av->recordedTileList.end(), std::make_pair(tx, tz)) == av->recordedTileList.end()) liveTiles.push_back({tx, tz});
            }
        allRecorded = liveTiles.empty();
        byTiles = !allRecorded;
        m_lastSleepTiles = tiles; m_lastSleepLiveTiles = static_cast<int>(liveTiles.size());
    }
    if (allRecorded) ++m_sleepsAllRecorded;
    if (!allRecorded) refreshOccupancy(*av);
    WaterHostProfile::lap("sleep.1 occupancy refresh", hs);
    std::vector<WaterGrid> tileGrids;
    if (byTiles) {
        std::vector<std::pair<glm::ivec2, glm::ivec2>> rects;
        for (const auto& [tx, tz] : liveTiles) { glm::ivec2 bLo, bHi; if (tileBricks(*av, tx, tz, bLo, bHi)) rects.push_back({bLo, bHi}); }
        if (rects.empty() || !m_gpu->readColumnsMulti(*av->gpuVol, rects, tileGrids)) { byTiles = false; tileGrids.clear(); }
        else ++m_sleepsByTiles;
    }
    if (!allRecorded && !byTiles) syncFromGpu(*av, false);   // forced: never the rate-limited mirror, or the record is a second old
    WaterHostProfile::lap("sleep.2 read the GPU grid", hs);
    m_pool.drop(id);   // 51.11: droplets in flight carry no water - nothing to land before the write-back
    if (!isAsleep(*av) && !force) {
        const int q = av->backend == "gpu" ? av->gpuLast.quietTicks : av->last.quietTicks;
        rec.error = "volume is awake (quiet_ticks " + std::to_string(q) + "/" + std::to_string(av->solver->params().restTicks) + "); force:true writes a snapshot";
        return rec;
    }
    // held columns: any Unknown occupancy in the column's cells (the 5.1 hold boundary)
    std::vector<uint8_t> heldCol(static_cast<size_t>((av->maxVoxel.x - av->minVoxel.x + 1) * (av->maxVoxel.z - av->minVoxel.z + 1)), 0);
    const int cw = av->maxVoxel.x - av->minVoxel.x + 1;
    if (byTiles) {   // 58.3: only the tiles read (their cells, the same occupancy cache)
        const glm::ivec3 go = av->grid->spec().origin;
        for (const WaterGrid& tg : tileGrids) {
            const glm::ivec3 o = tg.spec().origin - go;
            for (int z = 0; z < tg.nz(); ++z) for (int y = 0; y < tg.ny(); ++y) for (int x = 0; x < tg.nx(); ++x)
                if (av->occCache[av->grid->idx(x + o.x, y + o.y, z + o.z)] == Occ::Unknown) heldCol[static_cast<size_t>(((z + o.z) / av->per) * cw + ((x + o.x) / av->per))] = 1;
        }
    } else if (!allRecorded)
        for (int z = 0; z < av->grid->nz(); ++z) for (int y = 0; y < av->grid->ny(); ++y) for (int x = 0; x < av->grid->nx(); ++x)
            if (av->occCache[av->grid->idx(x, y, z)] == Occ::Unknown) heldCol[static_cast<size_t>((z / av->per) * cw + (x / av->per))] = 1;
    auto held = [&](int vx, int vz) { return heldCol[static_cast<size_t>((vz - av->minVoxel.z) * cw + (vx - av->minVoxel.x))] != 0; };
    WaterHostProfile::lap("sleep.3 held columns", hs);
    std::vector<ColumnRuns> runs;
    WriteBackStats st;
    if (byTiles) {
        std::vector<const WaterGrid*> ptrs;
        for (const WaterGrid& tg : tileGrids) ptrs.push_back(&tg);
        st = columnRunsFromGrids(ptrs, held, runs);
    } else if (!allRecorded) st = columnRunsFromGrid(*av->grid, held, runs);
    WaterHostProfile::lap("sleep.4 runs from the grid", hs);
    // §27 W1b: a recorded tile's columns are already in the record (the volume holds no cells there) - writing the grid's empty
    // columns over them would erase that water
    runs.erase(std::remove_if(runs.begin(), runs.end(), [&](const ColumnRuns& c) { return columnRecorded(*av, c.x, c.z); }), runs.end());
    rec.columns = st.columns; rec.runs = st.runs; rec.heldColumns = st.heldColumns; rec.heldMass = st.heldMass;
    rec.massWritten = st.mass; rec.thinDropped = st.thinDropped; rec.filmJoined = st.filmJoined; rec.filmColumns = st.filmColumns; rec.filmJoinMaxM = st.filmJoinMaxM; rec.surfaceVsMassMm = st.surfaceVsMassMmMax; rec.spreadMm = st.spreadMmMax; rec.massSeeded = av->seededMass;
    long unwritten = 0, chunks = 0;
    const float yLo = static_cast<float>(av->minVoxel.y), yHi = static_cast<float>(av->maxVoxel.y + 1);
    if (st.heldColumns > 0 && !force) {
        rec.unwrittenColumns = st.heldColumns;
        rec.error = std::to_string(st.heldColumns) + " column(s) hold Unknown occupancy (chunk not resident / outside the occupancy window): nothing written, volume kept; force:true writes the rest";
        return rec;
    }
    // What the written columns held before (span unit), for the body delta and for the record run's geometric anchor. The switched
    // Legacy saved records can have bottoms that were sampled on the old 1/9 m lattice. A generated bottom such as 86.500 m therefore
    // pours into a first wet cell beginning at 86.444... m. With unchanged occupancy, writing that lattice boundary as the new run
    // bottom translates the stored lake by 55.6 mm (the lake rectangle in §66). Re-anchor only an unchanged local bed whose bottom
    // has not changed since wake; the shift magnitude is only a representation difference. Its saved local level chooses between
    // the solver level and the mass-over-restored-bed level.
    // Changed occupancy skips this entirely, so digging can still lower the water.
    std::vector<WaterBodyTable::ColumnMass> before;
    std::vector<ColumnRuns> prior;
    if (m_spanReader) {
        m_spanReader(av->minVoxel, av->maxVoxel, prior);
        for (const auto& c : prior) { WaterBodyTable::ColumnMass m; m.x = c.x; m.z = c.z; for (const auto& r : c.runs) m.mass += static_cast<double>(r.topY - r.bottomY); before.push_back(m); }
    }
    anchorRunsToPrior(*av, runs);
    WaterHostProfile::lap("sleep.5 read the record before", hs);
    writeSpans(runs, yLo, yHi, &unwritten, &chunks);
    WaterHostProfile::lap("sleep.6 write the spans", hs);
    rec.unwrittenColumns = st.heldColumns + unwritten; rec.chunksTouched = chunks;
    if (unwritten > 0 && !force) {
        // the writer refuses whole columns atomically (a non-resident vertical chunk): nothing of
        // those columns was written; the rest was. Report, keep the volume so nothing is lost.
        rec.error = std::to_string(unwritten) + " column(s) could not be written (non-resident chunk); the others were; volume kept";
        return rec;
    }
    // Tier A credit, per column
    std::vector<WaterBodyTable::ColumnMass> written;
    // the record is credited in the SPANS' unit (float32 top - bottom, what the chunk stores), not the
    // cells' double mass: P3 says A.mass = sum of B over the body's columns, and the seed side (the
    // reader) is in that unit too, so a wake -> sleep round trip books exactly zero (S11's restart
    // leg read a -2.5e-6 drift from mixing the units, 2026-10-08)
    for (const auto& c : runs) { if (c.held || c.runs.empty()) continue; WaterBodyTable::ColumnMass m; m.x = c.x; m.z = c.z; for (const auto& r : c.runs) { m.mass += static_cast<double>(r.topY - r.bottomY); m.top = std::max(m.top, r.topY); } written.push_back(m); rec.massStored += m.mass; }
    rec.bodyId = m_bodies.credit(written, before, m_bakeBodyAt);
    WaterHostProfile::lap("sleep.7 credit the bodies", hs);
    rec.ok = true;
    const glm::ivec3 lo = av->minVoxel, hi = av->maxVoxel;
    // 54.2: a river REACH too - a slept box over a river is a pond to every later touch: its patches had no edges and pulled the
    // river's water into an edge-less volume (the first live W5.2 run: a wood block still afloat after the release woke one)
    if (av->isPatch || av->isReach || av->isShoreBand) {   // 55.4: a shore band too; 51 S2: a patch's water is back in the record; its pond is still the slept box - no box for the patch
        // 51.3c: destroyed FIRST - built while it lived, its woken columns were still its own (buildRecordTile skips a live volume's
        // columns): the tiles were built dry there and marked current, then the destroy staled them and they were rebuilt 4 a frame
        // (the 40 x 40 m patch showed the bed for ~4 frames, live)
        if (s_patchSleepDrawFirstForTest) { buildRecordTilesNow(lo, hi); destroy(id); return rec; }   // TEST ONLY: the red control
        // 57.8: the spread hand-over - the patch retires (out of every reader now) and keeps drawing while its tiles are built a few a
        // frame (stepRetiring); a hand-stepped harness (not realtime) and handoverTilesPerFrame 0 take the one-frame return below
        if (m_realtime && s_recordDraw.on && m_spanReader && s_recordDraw.handoverTilesPerFrame > 0) {
            beginRetire(id, lo, hi);
            WaterHostProfile::lap("sleep.8 retire (57.8)", hs);
            return rec;
        }
        destroy(id);
        WaterHostProfile::lap("sleep.8 destroy", hs);
        buildRecordTilesNow(lo, hi);
        WaterHostProfile::lap("sleep.9 build the record tiles", hs);
        return rec;
    }
    if (const AvRecord* ar = find(id)) {   // 32: remembered - a disturbance inside the box wakes it from the record
        SleptVolume sv; sv.lo = lo; sv.hi = hi; sv.cellSize = ar->cellSize; sv.transport = av->transport; sv.backend = ar->backend;
        sv.sweeps = ar->gpuSweeps; sv.partialWake = ar->partialWake; sv.recordTiles = ar->recordTiles; sv.tallBandM = ar->tallBandM;
        m_slept.erase(std::remove_if(m_slept.begin(), m_slept.end(), [&](const SleptVolume& s) { return s.lo == lo && s.hi == hi; }), m_slept.end());
        m_slept.push_back(std::move(sv));
    }
    if (av->gpuVol && m_gpu) {   // L3 (41): what sleeping gives back - the measure the kept-memory design is sized on
        const auto vb = m_gpu->volumeBytes(*av->gpuVol);
        m_sleptWake.lastSleptDeviceBytes = vb.device; m_sleptWake.lastSleptHostBytes = vb.host; m_sleptWake.lastSleptBuffers = vb.buffers;
        m_sleptWake.lastSleptSlots = av->gpuVol->capacity;
    }
    {   // L3 (41): within memoryM of the viewer the buffers wait for this box's next wake, still allocated; cost only (WaterKeptMemory)
        const WaterLocality& L = s_locality;
        const bool near = WaterLocality::horizontalDistanceToBox(m_view, glm::vec2(lo.x, lo.z), glm::vec2(hi.x + 1, hi.z + 1)) <= L.memoryM;
        const auto tf = std::chrono::steady_clock::now();
        int handle = 0;
        if (av->gpuVol && m_gpu && has(id) && !L.testKeepMemoryOff && L.memoryM > 0.0f && L.memoryCapMb > 0.0f && near) {
            handle = m_gpu->keepVolume(av->gpuVol);   // 0 = not keepable (it was destroyed as before)
            av->gpuVol = nullptr;
        }
        destroy(id);
        WaterHostProfile::lap("sleep.8 destroy", hs);
        m_keptMem.lastSleepFreeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tf).count();   // 41.3: the sleep frame's free
        if (handle) {
            for (const KeptEntry& k : m_kept) if (k.lo == lo && k.hi == hi) m_gpu->releaseKept(k.handle);   // the box's older set
            m_kept.erase(std::remove_if(m_kept.begin(), m_kept.end(), [&](const KeptEntry& k) { return k.lo == lo && k.hi == hi; }), m_kept.end());
            m_kept.push_back({lo, hi, handle});
            ++m_keptMem.kept;
            updateKeptMemory(0.0);   // the cap, now (the free itself is paced)
        }
    }
    buildRecordTilesNow(lo, hi);   // §27 W1a: the record draws these columns in the frame the volume stops drawing them
    WaterHostProfile::lap("sleep.9 build the record tiles", hs);
    return rec;
}

const WaterCoreManager::Av* WaterCoreManager::volumeAtVoxel(int x, int y, int z) const {
    for (const auto& av : m_avs)
        if (x >= av->minVoxel.x && x <= av->maxVoxel.x && y >= av->minVoxel.y && y <= av->maxVoxel.y && z >= av->minVoxel.z && z <= av->maxVoxel.z)
            return av.get();
    return nullptr;
}

long WaterCoreManager::placeBox(const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, float fill, long* outsideCells) {
    const glm::ivec3 lo = glm::min(minVoxel, maxVoxel), hi = glm::max(minVoxel, maxVoxel);
    for (auto& avp : m_avs) {   // §27 W1b: placed over the current state - a recorded tile's water comes back into cells first
        const glm::ivec3 a = glm::max(lo, avp->minVoxel), b = glm::min(hi, avp->maxVoxel);
        if (a.x > b.x || a.y > b.y || a.z > b.z) continue;
        const glm::vec3 c = (glm::vec3(a) + glm::vec3(b) + glm::vec3(1.0f)) * 0.5f;
        wakeRecordedNear(*avp, c, 0.5f * glm::length(glm::vec3(b - a + glm::ivec3(1))));
    }
    long set = 0, outside = 0;
    for (int vz = lo.z; vz <= hi.z; ++vz) for (int vy = lo.y; vy <= hi.y; ++vy) for (int vx = lo.x; vx <= hi.x; ++vx) {
        const Av* cav = volumeAtVoxel(vx, vy, vz);
        if (!cav) { ++outside; continue; }
        Av* av = const_cast<Av*>(cav);
        refreshOccupancy(*av);
        syncFromGpu(*av);   // a placement writes fills over the CURRENT state
        const glm::ivec3 base = (glm::ivec3(vx, vy, vz) * av->per) - av->grid->spec().origin;
        for (int k = 0; k < av->per; ++k) for (int j = 0; j < av->per; ++j) for (int i = 0; i < av->per; ++i) {
            const int cx = base.x + i, cy = base.y + j, cz = base.z + k;
            if (!av->grid->inBounds(cx, cy, cz)) continue;
            if (av->occCache[av->grid->idx(cx, cy, cz)] != Occ::Air) continue;   // never put water in rock
            // the voxel's water lies on its FLOOR (WaterCore.md 24.11): sub-layer j from the bottom holds fill x per - j,
            // clamped - the same total. Writing `fill` into every sub-cell stacked half-full cells (0.5 / 0.5 / 0.5 for a
            // half voxel), a void under water the solver then had to collapse; once compaction stopped acting on moving
            // water (24.6) the demo pond carried it until it settled and dropped 11 cm in one jerk (owner, 2026-10-11).
            av->grid->f(cx, cy, cz) = std::clamp(std::clamp(fill, 0.0f, 1.0f) * static_cast<float>(av->per) - static_cast<float>(j), 0.0f, 1.0f);
            ++set;
        }
        av->solver->wake();
        av->gpuDirty = true; av->gpuLast.asleep = false;
        if (av->gpuVol) { av->gpuVol->asleep = false; av->gpuVol->quietTicks = 0; av->gpuVol->quietRef = 0.0; }
    }
    if (outsideCells) *outsideCells = outside;
    return set;
}

bool WaterCoreManager::initGpu(VkDevice device, VkPhysicalDevice physical, VkQueue queue, uint32_t queueFamily, const std::string& shaderDir, std::string* err) {
    auto gpu = std::make_unique<WaterCoreGpu>();
    if (!gpu->init(device, physical, queue, queueFamily, shaderDir, err)) return false;
    gpu->setHostThreads(m_occThreads);   // 39.10 (setStateQueryThreadSafe may have run before the device)
    m_gpu = std::move(gpu);
    auto rg = std::make_unique<RippleGpu>();   // 25.34: the ripple step; without it the layers step on the CPU (said in water_ripples)
    if (rg->init(device, physical, queue, queueFamily, shaderDir, &m_rgpuErr)) m_rgpu = std::move(rg);
    return true;
}

bool WaterCoreManager::initGpuAsync(VkDevice device, VkPhysicalDevice physical,
                                    VkQueue waterQueue, uint32_t waterQueueFamily,
                                    VkQueue graphicsQueue, uint32_t graphicsQueueFamily, VkSemaphore graphicsTimeline,
                                    const std::string& shaderDir, std::string* err) {
    auto gpu = std::make_unique<WaterCoreGpu>();
    if (!gpu->initAsync(device, physical, waterQueue, waterQueueFamily, graphicsQueueFamily,
                        graphicsTimeline, shaderDir, err)) return false;
    gpu->setHostThreads(m_occThreads);
    m_gpu = std::move(gpu);
    auto rg = std::make_unique<RippleGpu>();
    // RippleGpu owns its device buffers and returns heights through its own fenced host readback; the renderer never consumes them
    // directly. Keep its separate submission off the graphics queue so the ripple pass can overlap the frame instead of preceding it.
    if (rg->init(device, physical, waterQueue, waterQueueFamily, shaderDir, &m_rgpuErr))
        m_rgpu = std::move(rg);
    return true;
}

void WaterCoreManager::refreshRippleShapeStats() {
    m_rstats.maxAbs = 0.0f; m_rstats.maxSlope = 0.0f;
    for (long& b : m_rstats.slopeHist) b = 0;
    const float d = RippleLayer::kPitch;
    for (RippleLayer* Lp : liveRippleLayers()) {
        RippleLayer& L = *Lp;
        if (L.asleep()) continue;
        m_rstats.maxAbs = std::max(m_rstats.maxAbs, L.maxAbs());
        // 22.11: the facet slopes the shader draws (central difference, clamped at the layer edge), water cells only
        const auto& mask = L.mask();
        const auto hh = [&](int x, int z) { return L.heights()[L.idx(std::clamp(x, 0, L.nx() - 1), std::clamp(z, 0, L.nz() - 1))]; };
        for (int z = 0; z < L.nz(); ++z) for (int x = 0; x < L.nx(); ++x) {
            if (!mask[L.idx(x, z)]) continue;
            const float sx = (hh(x + 1, z) - hh(x - 1, z)) * 0.5f / d, sz = (hh(x, z + 1) - hh(x, z - 1)) * 0.5f / d;
            const float sl = std::sqrt(sx * sx + sz * sz);
            m_rstats.maxSlope = std::max(m_rstats.maxSlope, sl);
            int b = 0; while (b < kSlopeBins - 1 && sl >= kSlopeEdges[b]) ++b;
            ++m_rstats.slopeHist[b];
        }
    }
}

std::vector<RippleLayer*> WaterCoreManager::liveRippleLayers() {
    std::vector<RippleLayer*> out;
    for (auto& av : m_avs) if (av->ripple) out.push_back(av->ripple.get());
    if (m_riverLayer) out.push_back(m_riverLayer.get());   // 54.4
    return out;
}

void WaterCoreManager::setRippleGpu(bool on) {
    if (on == m_rgpuOn) return;
    if (m_rgpu && m_rgpu->ready()) {
        const auto live = liveRippleLayers();
        if (!on) {   // the CPU continues where the GPU was: everything in flight in, both levels
            m_rgpu->drain(live);
            for (RippleLayer* L : live) m_rgpu->syncPrev(*L, live);
        } else {
            for (RippleLayer* L : live) m_rgpu->markDirty(*L);   // the CPU stepped meanwhile: its levels go up first
        }
    }
    m_rgpuOn = on;
}

void WaterCoreManager::stepLayer(RippleLayer& L, float dt, const std::vector<glm::vec2>* vel) {
    if (rippleGpuOn() && L.nx() * L.nz() >= kRippleGpuMinCells) {
        std::string err;
        if (m_rgpu->record(L, dt, vel, &err) || err.empty()) return;
        m_rgpuErr = err; m_rgpuOn = false;   // refused (device memory): the CPU from here on - said in water_ripples, never silent
        const auto live = liveRippleLayers();
        for (RippleLayer* l : live) m_rgpu->syncPrev(*l, live);
        return;   // this layer's frame is spent (its accumulators ran); it steps on the CPU next frame
    }
    if (vel) L.advect(*vel, dt);
    L.step(dt);
}

// Phase C slice 2: the grid is the interface. Upload when it is newer than the GPU copy, run the
// ticks on the device (fenced), download so probes, the surface feed and the ledger keep reading
// the grid exactly as they do for the CPU reference. StepReport mirrors the GPU reductions.
void WaterCoreManager::syncFromGpu(Av& av, bool rateLimited) {
    if (!av.gpuVol || !m_gpu || !av.gpuStale) return;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (rateLimited && av.gpuLastDownloadSec >= 0.0 && now - av.gpuLastDownloadSec < 1.0) return;   // §15.11: realtime readers see the grid once a second
    m_gpu->download(*av.gpuVol, *av.grid);
    if (av.gpuVol->sourceCount > 0) pullSourceTotals(av);   // 26.16: the grid is the newest call's (download settled it) - so are the totals
    if (av.gpuVol->boundaryCount > 0) pullBoundaryTotals(av);   // 54.2: so are the exchanges
    av.gpuStale = false; av.gpuLastDownloadSec = now;
}

bool WaterCoreManager::setTallBand(int id, float metres) {
    for (auto& av : m_avs) {
        if (av->id != id) continue;
        av->tallBand = std::max(0.0f, metres);
        if (av->tallBand <= 0.0f && av->gpuVol && m_gpu) { m_gpu->clearTall(*av->gpuVol); av->tallReason = "off"; }
        av->tallRestY = std::numeric_limits<float>::quiet_NaN();
        return true;
    }
    return false;
}

// 27.22 TALL CELLS - the floor (docs/WaterCore.md 27.22 items 1-2, 7-8). The floor is the water's REST level minus the band B, rounded
// down to a brick: the rest level is taken from the surface while the volume sleeps (not from the volume's lowest surface - that
// would depend on the volume's extent and on which tiles are awake). It moves only DOWN while the water moves - here, v1: a trough
// within one brick of B above it, a source below it, a moving body, an edit under it or a column that is not open from its bed
// return every tall cell to ordinary cells, and the volume stays all fine until it sleeps again (a new rest level).
// 27.22d: the water the surface field holds (m^3): every run's height over its column - the rest rule's own measure (the same field it
// reads the level from, whatever the GPU's last stats say)
static double fieldWater(const WaterSurfaceField& f) {
    double s = 0.0;
    for (const SurfaceColumn& c : f.cols) { const int runs = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns); for (int r = 0; r < runs; ++r) s += std::max(0.0f, c.top[r] - c.bottom[r]); }
    return s * static_cast<double>(f.h) * f.h;
}

bool WaterCoreManager::captureTallRest(Av& av) {
    const WaterSurfaceField& fld = av.field;
    if (fld.cols.size() != static_cast<size_t>(fld.nx) * fld.nz) return false;
    // 51.3: a PATCH is not at rest in its first seconds (its no-sleep window) - it was woken for a splash, and its seed reads flat for
    // the call or two before the splash reaches the surface the device reports: the tall cells collapsed there and the trough
    // expanded them again at once (31 ms and a pool grow to 16 k slots, every splash - DiagPatchWakeStall). Waiting for the whole
    // disturbance to expire instead held the tall cells off its whole life and it settled 2.4x later (15.8 -> 37.8 s, the S2 test).
    if (av.isPatch && std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() < av.noSleepBefore) return false;
    std::vector<float> tops;
    for (const SurfaceColumn& c : fld.cols) { const int runs = static_cast<int>(c.runs + 0.5f); if (runs >= 1) tops.push_back(c.top[std::min(runs, kSurfaceMaxRuns) - 1]); }
    if (tops.empty()) return false;
    // 27.22d: at rest = the surface FLAT (the wet tops within 5 mm) - a deep walled pond never falls asleep (27.20 #4) but is flat
    const auto mm = std::minmax_element(tops.begin(), tops.end());
    if (*mm.second - *mm.first > 0.005f) return false;
    std::nth_element(tops.begin(), tops.begin() + tops.size() / 2, tops.end());
    const float level = tops[tops.size() / 2];
    // 49 item 1: at rest = EQUILIBRIUM, not only flat - no wet column beside an open dry column whose ground lies under the level
    // (a dam break's wet tops are flat at its first call: it went tall at tick 1 and its floor's regrids lost water, 49.1). A column
    // with no solid reads its ground as the box floor; one past the field's edge is the box wall. An overhang (solid over the level,
    // open under it) reads closed here - updateTall's "a cave under the floor" refuses it.
    auto dryOpen = [&](int x, int z) {
        if (x < 0 || z < 0 || x >= fld.nx || z >= fld.nz) return false;
        const SurfaceColumn& c = fld.at(x, z);
        if (c.runs < 0.0f || c.runs >= 0.5f) return false;   // wet (runs < 0: a recorded column, 27.15)
        const float ground = c.solidTopY > -1e29f ? c.solidTopY : static_cast<float>(fld.origin.y) * fld.h;
        return ground < level - 0.5f * fld.h;
    };
    int wet = 0;
    for (int z = 0; z < fld.nz; ++z) for (int x = 0; x < fld.nx; ++x) {
        const SurfaceColumn& c = fld.at(x, z);
        if (!(c.runs < 0.0f || c.runs >= 0.5f)) continue;
        ++wet;
        if (dryOpen(x - 1, z) || dryOpen(x + 1, z) || dryOpen(x, z - 1) || dryOpen(x, z + 1)) { av.tallReason = "not at rest: water beside open ground"; return false; }
    }
    av.tallRestY = level;
    av.tallRestArea = static_cast<double>(wet) * fld.h * fld.h;
    av.tallDrop = 0.0f;
    av.tallRestMass = fieldWater(fld) + av.recordedM3;   // 27.22 TC4: the record's share too (a recorded tile leaves the field)
    av.tallReason = "rest level read";
    return true;
}

void WaterCoreManager::updateTall(Av& av) {
    WaterCoreGpu::Volume& vol = *av.gpuVol;
    auto off = [&](const std::string& why) {
        if (vol.tallActive || vol.tallPending) { m_gpu->clearTall(vol); ++av.tallOffs; av.tallLastOff = why; }
        av.tallReason = why;
    };
    if (av.tallBand <= 0.0f) { off("off"); return; }
    if (!vol.bricked || !vol.sparse) { off("not a sparse fill volume"); return; }
    if (!EulerianTransport::s_allFacesAtOnce) { off("needs the all-faces transport (26.5)"); return; }
    const WaterSurfaceField& fld = av.field;
    auto wetTops = [&](std::vector<float>& tops) {
        tops.clear();
        if (fld.cols.size() != static_cast<size_t>(fld.nx) * fld.nz) return;
        for (const SurfaceColumn& c : fld.cols) { const int runs = static_cast<int>(c.runs + 0.5f); if (runs >= 1) tops.push_back(c.top[std::min(runs, kSurfaceMaxRuns) - 1]); }
    };
    std::vector<float> tops;
    // 29 S2: the field's lowest wet top and its water from the device (no scan of the host's field); the host's field when it has none
    float devMinTop = 0.0f; double devWater = 0.0;
    const bool dev = !s_tallHostScanForTest && m_gpu && m_gpu->surfaceStats(vol, devMinTop, devWater);
    // 27.22d: water added or taken since the rest level was read (more than half a cell over the surface) - read it again (the bench
    // fills a pond in layers: the first layer is flat, and a 2 m pond got the floor of a 1 m one)
    if (!std::isnan(av.tallRestY) && fld.cols.size() == static_cast<size_t>(fld.nx) * fld.nz) {
        const double area = av.tallRestArea;   // 49 item 2: the water's own area, not the box's (a wider box re-read later)
        // 51.3: the device's water is the last COLLECTED call's, the record's share is now - until a call submitted after a tile's wake
        // (or record) is collected, the tile's water is counted in neither or both: a false "changed" (a patch's tall cells went off, then
        // the expand grew its pool to 16 k slots, the frame after every splash - DiagPatchWakeStall)
        const bool lagging = dev && m_gpu->surfaceCallId(vol) <= av.tileMassMovedCall;
        if (!lagging && std::abs((dev ? devWater : fieldWater(fld)) + av.recordedM3 - av.tallRestMass) > 0.5 * av.h * area) { off("the water changed - a new rest level"); av.tallRestY = std::numeric_limits<float>::quiet_NaN(); }
    }
    // the rest level is read while the volume SLEEPS (WaterCoreManager::update -> captureTallRest): a sleeping volume is never stepped,
    // and the call that decides it sleeps returns before the decision (26.16) - so rarely here
    if (std::isnan(av.tallRestY) && !captureTallRest(av)) { if (av.tallReason != "not at rest: water beside open ground") av.tallReason = "waiting for rest (a flat surface)"; return; }
    const glm::ivec3 n = vol.spec.dims;
    const float h = av.h;
    const int oy = av.grid->spec().origin.y;
    // the tall layer: the bottom cell of the brick whose bottom face lies at or below (rest - B) - the floor is that cell's top
    const int cyFloor = static_cast<int>(std::floor((av.tallRestY - av.tallBand - av.tallDrop) / h)) - oy;   // the cell whose BOTTOM is at or under rest - B (- the troughs' drop)
    const int T = ((cyFloor - 1 + vol.o.y) >= 0 ? (cyFloor - 1 + vol.o.y) / vol.by : -1) * vol.by - vol.o.y;   // a brick bottom at or under cyFloor - 1
    if (T < 1 || T >= n.y) { off("the band reaches the bed"); return; }
    const float floorTop = (static_cast<float>(oy + T) + 1.0f) * h;
    // the trough rule: the lowest wet surface within one brick of B above the floor - all fine until the next rest
    float minTop;
    if (dev) minTop = std::isfinite(devMinTop) ? devMinTop : av.tallRestY;   // 29 S2
    else { wetTops(tops); minTop = tops.empty() ? av.tallRestY : *std::min_element(tops.begin(), tops.end()); }
    // a TROUGH: the lowest wet surface within one brick of the floor - the band must keep the surface's motion (27.22 item 7). The first
    // build used B - one brick, which turned the tall cells off for a stone's crater 0.28 m deep in a 2 m pond (27.22d)
    if (vol.tallActive && minTop - floorTop < static_cast<float>(vol.by) * h) {
        // the floor steps DOWN two bricks (the tall cells expand this call and collapse lower at the next) - not off until rest (27.22d)
        char why[128]; std::snprintf(why, sizeof why, "trough (lowest surface %.3f m, floor %.3f m) - floor down %.2f m", minTop, floorTop, 2.0f * vol.by * h);
        off(why); av.tallDrop += 2.0f * static_cast<float>(vol.by) * h; return;
    }
    // sources under the floor
    for (int c : vol.sourceCells) if (c >= 0 && (c / n.x) % n.y <= T) { off("a source under the floor"); return; }
    // 27.22e: a moving body (debris, a stone, a float - 20's coupling needs cells round it) within a brick of the floor: the floor steps
    // down below it (a float at the surface never reaches it; the first build turned the tall cells off for any body anywhere)
    if (vol.hasSolids && vol.solidLowY < (1 << 30) && vol.solidLowY <= T + vol.by) {
        const int needCells = T + 1 + vol.by - vol.solidLowY;
        const float drop = static_cast<float>(((needCells + vol.by - 1) / vol.by) * vol.by) * h;
        char why[128]; std::snprintf(why, sizeof why, "a body at %.2f m, the floor at %.2f m - floor down %.2f m", (oy + vol.solidLowY) * h, floorTop, drop);
        off(why); av.tallDrop += drop; return;
    }
    if (vol.tallActive || vol.tallPending == 1) { av.tallReason = av.tallDrop > 0.0f ? "rest, lowered by troughs" : "rest"; return; }   // the floor stands
    if (vol.tallPending == 2) { av.tallReason = "expanding"; return; }   // 27.22d: an expand in flight - collapse after it
    // the heights: each column open (no solid) from its bed up to T; every non-solid cell under T must belong to one such run (a cave
    // under a solid would be read as ground - refused)
    std::vector<int> heights(vol.dColumns, 1);
    const WaterGrid& g = *av.grid;
    const float* seedFloors = vol.seedFloor.mapped ? static_cast<const float*>(vol.seedFloor.mapped) : nullptr;
    int tallCols = 0, storedFloorCols = 0;
    float storedFloorMin = std::numeric_limits<float>::max(), storedFloorMax = std::numeric_limits<float>::lowest();
    for (int z = 0; z < n.z; ++z) for (int x = 0; x < n.x; ++x) {
        int y = T;
        while (y >= 0 && g.occ(x, y, z) != Occ::Solid) --y;   // the open run down from T
        int Hc = T - y;                                         // cells y+1 .. T (0 when T itself is solid)
        // 66 L8: a tall cell is a representation of the water that already exists, not permission to reinterpret an older cavity
        // under a stored run as water space. Until a later terrain edit clears this fine column's seed floor, its tall cell begins
        // at the saved run's first wet solver cell. Without this clamp the first update after a harmless wake dropped RiverCarve's
        // surface into its old edited bed before any ordinary transport or floor face ran.
        const size_t ci = static_cast<size_t>(x) + static_cast<size_t>(n.x) * z;
        if (seedFloors && seedFloors[ci] != 0.0f) {
            const int firstWet = static_cast<int>(std::floor(seedFloors[ci] / h + 1e-5f)) - oy;
            Hc = std::min(Hc, std::max(1, T - firstWet + 1));
            if (Hc > 1) {
                storedFloorMin = std::min(storedFloorMin, seedFloors[ci]);
                storedFloorMax = std::max(storedFloorMax, seedFloors[ci]);
                ++storedFloorCols;
            }
        }
        for (int yy = y - 1; yy >= 0; --yy) if (g.occ(x, yy, z) != Occ::Solid) { off("a cave under the floor"); return; }
        if (Hc > 1) { heights[ci] = Hc; ++tallCols; }
    }
    if (tallCols == 0) { av.tallReason = "no column reaches under the floor"; return; }
    // 66 L9: a generated patch's stored run bottom is part of the water state, not merely terrain. One tall hydrostatic row can
    // represent a common fractional bottom exactly, but coupling columns whose stored floors differ created pressure from a
    // representation-only change: the rough-bed lake's collapse injected KE 1.43e-4 -> 36.37 and a disconnected 50.7 mm surface
    // kink. Keep those columns in the authoritative fine 1/8 m model. Uniform stored floors still take the tall fast path.
    if (storedFloorCols > 1 && storedFloorMax - storedFloorMin > 1e-5f) {
        char why[160];
        std::snprintf(why, sizeof why, "stored-run floors vary %.3f..%.3f m - keeping all-fine water", storedFloorMin, storedFloorMax);
        av.tallReason = why;
        return;
    }
    // 27.22f: worth it only when the tall layer is deep enough - its own sweeps cost ~as much as a 3-cell tall layer saves (live, a
    // 24 x 24 m pond 1 m deep: 1.66 -> 1.77 ms with tall cells); from 6 cells (0.67 m) under the floor it pays (2 m: 2.37 -> 1.97)
    {
        std::vector<int> hs; hs.reserve(static_cast<size_t>(tallCols));
        // 49 item 3: the WET columns vote (a wider box's dry land no longer moves the median)
        const bool fieldOk = fld.nx == n.x && fld.nz == n.z && fld.cols.size() == static_cast<size_t>(n.x) * n.z;
        for (int z = 0; z < n.z; ++z) for (int x = 0; x < n.x; ++x) {
            const int hgt = heights[static_cast<size_t>(x) + static_cast<size_t>(n.x) * z];
            if (hgt <= 1) continue;
            if (fieldOk) { const float r = fld.at(x, z).runs; if (!(r < 0.0f || r >= 0.5f)) continue; }
            hs.push_back(hgt);
        }
        if (hs.empty()) { av.tallReason = "no wet column reaches under the floor"; return; }
        std::nth_element(hs.begin(), hs.begin() + hs.size() / 2, hs.end());
        if (hs[hs.size() / 2] < kTallMinCells) { av.tallReason = "too shallow to pay (the tall layer under 6 cells)"; return; }
    }
    // 49 item 5: a brick column with stored bricks under the tall layer and no stored tall-layer brick has no tall cell to gather into -
    // the collapse would leave its water there and the residency make those bricks ground (20 brick columns lost 2.37 m^3, 49.1)
    if (m_gpu->tallStrandsWater(vol, T)) { av.tallReason = "water under the floor with no tall cell over it"; return; }
    std::string err;
    if (!m_gpu->setTall(vol, T, heights, &err)) { av.tallReason = err; return; }
    av.tallReason = "rest";
}

void WaterCoreManager::stepGpu(Av& av, int ticks, float dt) {
    if (!av.gpuVol || !m_gpu) return;
    auto hp = WaterHostProfile::Clock::now();   // 27.28
    if (av.gpuDirty) {
        const auto tUp = std::chrono::steady_clock::now();   // 26.18: what a world change costs the water (measured, reported)
        syncFromGpu(av); m_gpu->upload(*av.gpuVol, *av.grid);
        av.uploadedAtStep = av.stepCount;   // 39.10: the call below is the first after this upload
        av.gpuUploadMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tUp).count(); ++av.gpuUploads;
        av.gpuDirty = false;
    }
    // §27 W1c: the tile life cycle runs HERE - before the call, where the call in flight is collected anyway (the step's own first
    // act), after a pending upload (a record or wake marks the mirror stale: before the upload it would re-read over a push not yet
    // sent). Run after the call it collected the call just submitted; live, a pushed pond then never settled (KE 2-7e-2 at 24 s,
    // the pressure solve's residual climbing to 14; this order: 4e-8 J, the whole pond back in the record by 41 s - 27.13).
    WaterHostProfile::lap("mgr.1 upload (world changes)", hp);
    if (!s_recordAfterStepForTest) recordTilesStep(av, dt * static_cast<float>(ticks));   // seconds, not ticks (a realtime tick is a frame)
    WaterHostProfile::lap("mgr.2 record / wake tiles", hp);
    updateTall(av);   // 27.22: the floor and the heights for this call (after a pending upload: it resets the tall cells)
    WaterHostProfile::lap("mgr.3 tall cells", hp);
    if (m_gpu->surfaceTemplatePending(*av.gpuVol) && av.field.cols.size() == static_cast<size_t>(av.field.nx) * av.field.nz)   // 29 S1
        for (const auto& [tx, tz] : av.recordedTileList) { markRecordedColumns(av, tx, tz); queueTileSurface(av, tx, tz); }
    m_gpu->setAsync(*av.gpuVol, m_realtime);   // 26.16: realtime frames never wait on the water's call (collected next frame)
    if (av.isShoreBand && m_seaSwellTimeSet) m_gpu->setSwellTime(*av.gpuVol, m_seaSwellTime);   // 55.4 A4: the renderer's clock, this call's first tick
    const GpuStepStats st = m_gpu->step(*av.gpuVol, av.solver->params(), dt, ticks, av.gpuSweeps);
    WaterHostProfile::lap("mgr.4 the GPU step (= gpu.* + collect.*)", hp);
    av.gpuStale = true;
    av.gpuLast = st;
    if (st.callId != 0 && st.callId != av.gpuTimingCallId) {
        av.gpuTimingCallId = st.callId;
        if (m_gpuFrameTiming.calls == 0) m_gpuFrameTiming.firstCallId = st.callId;
        m_gpuFrameTiming.lastCallId = st.callId;
        ++m_gpuFrameTiming.calls;
        m_gpuFrameTiming.ticks += st.ticks;
        m_gpuFrameTiming.dispatches += st.dispatches;
        m_gpuFrameTiming.device += st.deviceMs;
        m_gpuFrameTiming.fenceWait += st.fenceWaitMs;
        m_gpuFrameTiming.hostCollect += st.hostCollectMs;
        m_gpuFrameTiming.hostRecord += st.hostRecordMs;
        m_gpuFrameTiming.submitToCollect += st.submitToCollectMs;
        m_gpuFrameTiming.inFlightBeforeWait += st.inFlightBeforeWaitMs;
        m_gpuFrameTiming.queueBeforeDevice += st.queueBeforeDeviceMs;
    }
    av.carryBodyM3 += st.carryBodyM3; av.carryRateM3 += st.carryRateM3; av.carryFlowM3 += st.carryFlowM3; av.carryParkedM3 += st.carryParkedM3;
    if (av.gpuVol->boundaryCount > 0) pullBoundaryTotals(av);   // 54.2: the exchanges, as the sources' totals
    if (av.gpuVol->sourceCount > 0) {   // the ledger: placedTotal/pending back into the solver's list
        pullSourceTotals(av);
        av.last.sourceUnplaced = 0.0; for (const auto& s : av.solver->sources()) av.last.sourceUnplaced += s.unplaced;
    }
    av.last.substeps = st.substepsLast; av.last.totalMass = st.totalMass; av.last.kineticEnergy = st.kineticEnergy;
    av.last.maxDeltaF = st.maxDeltaF; av.last.quietTicks = st.quietTicks; av.last.asleep = st.asleep;
    av.last.pcgIterations = st.sweeps; av.last.pcgResidual = st.rbgsResidualMax; av.last.residueDropped = st.residueDropped;
    av.residueDropped += st.residueDropped;
    if (s_recordAfterStepForTest) recordTilesStep(av, dt * static_cast<float>(ticks));   // the W1b order: the red control
    if (s_settleAfterStepForTest) m_gpu->settle(*av.gpuVol);   // 27.13 open item: a collect right after the submission
    WaterHostProfile::lap("mgr.5 after the step", hp);
}

bool WaterCoreManager::clearSources(int id) {
    for (auto& av : m_avs) if (av->id == id) { av->solver->clearSources(); if (av->backend == "gpu") pushSourcesToGpu(*av, nullptr); return true; }
    return false;
}

// The solver's source list is the authority (cells, rates); the GPU holds a mirror whose
// placedTotal/pending come back after every step so the ledger reads as for the CPU.
// 26.16: the sources' totals as the GPU's last collected call left them, into the solver's list (the GPU's list is the solver's
// list as last pushed: sources are only appended or cleared, so the GPU's entries are the solver's first ones).
void WaterCoreManager::pullBoundaryTotals(Av& av) {
    std::vector<GpuBoundary> gb; m_gpu->readBoundaries(*av.gpuVol, gb);
    auto& bs = av.solver->boundariesMutable();
    const double cellV = av.grid->cellVolume();
    for (size_t i = 0; i < gb.size() && i < bs.size(); ++i) bs[i].exchanged = gb[i].exchanged() * cellV;
}

// 54.2 (W5.2): the solver's boundary list is the authority (as its sources are); a GPU volume holds the mirror, its exchanges
// read back after each collected call (pullBoundaryTotals).
bool WaterCoreManager::setBoundaries(int id, const std::vector<BoundarySpec>& b, std::string* err) {
    for (auto& avp : m_avs) {
        if (avp->id != id) continue;
        Av& av = *avp;
        av.solver->boundariesMutable() = b;
        av.solver->wake();
        if (av.backend != "gpu" || !av.gpuVol || !m_gpu) return true;
        m_gpu->settle(*av.gpuVol);
        const GridSpec sp = av.grid->spec();
        const double cellV = av.grid->cellVolume();
        std::vector<GpuBoundary> gb;
        for (const BoundarySpec& s : b) {
            if (s.k > 0.0f) { if (err) *err = "the GPU boundary is uniform only (k 0)"; return false; }
            GpuBoundary g; g.col = s.column.x + sp.dims.x * s.column.y;
            g.rows = s.targetY / sp.h - static_cast<float>(sp.origin.y);
            g.ux = s.uSurface.x; g.uz = s.uSurface.y; g.wy = s.wSurface; g.freeVel = s.freeVelocity ? 1.0f : 0.0f; g.qn = std::max(0.0f, s.inflowSpeed);
            g.swellAmp = s.swellAmp; g.swellLambda = s.swellLambda; g.swellWind = s.swellWind;   // 55.4: a swell column
            g.worldX = s.worldXZ.x; g.worldZ = s.worldXZ.y; g.stillRows = g.rows; g.depth = s.stillDepth;
            g.setExchanged(s.exchanged / cellV);
            gb.push_back(g);
        }
        return m_gpu->setBoundaries(*av.gpuVol, gb, err);
    }
    if (err) *err = "no such volume";
    return false;
}

WaterCoreManager::RiverReachResult WaterCoreManager::makeRiverReach(const glm::vec2& c, float halfM, float yHint, const std::string& backend) {
    RiverReachResult r;
    const auto t0 = std::chrono::steady_clock::now();
    if (!m_spanReader) { r.error = "no span reader installed (the application owns the record)"; return r; }
    if (!m_recordCurrent) { r.error = "no record current installed (setRecordCurrent)"; return r; }
    const int T = kRecordTile;
    const int k = std::clamp(static_cast<int>(std::floor(halfM / static_cast<float>(T))), 1, 3);   // 24 / 40 / 56 m: under kPatchMaxM (64)
    const int ctx = riverFloorDiv(static_cast<int>(std::floor(c.x)), T), ctz = riverFloorDiv(static_cast<int>(std::floor(c.y)), T);
    glm::ivec3 lo((ctx - k) * T, 0, (ctz - k) * T), hi((ctx + k + 1) * T - 1, 0, (ctz + k + 1) * T - 1);
    // the record round the hint: the river's bed and surface give the box's height
    std::vector<ColumnRuns> runs;
    m_spanReader(glm::ivec3(lo.x, static_cast<int>(std::floor(yHint)) - 24, lo.z), glm::ivec3(hi.x, static_cast<int>(std::ceil(yHint)) + 8, hi.z), runs);
    float bed = std::numeric_limits<float>::max(), top = std::numeric_limits<float>::lowest();
    for (const auto& col : runs) for (const auto& run : col.runs) { bed = std::min(bed, run.bottomY); top = std::max(top, run.topY); }
    if (runs.empty() || top <= bed) { r.error = "no recorded water in the box"; return r; }
    lo.y = static_cast<int>(std::floor(bed)) - 1; hi.y = static_cast<int>(std::ceil(top)) + 2;   // + 3 m of room over the highest surface
    {   // never two volumes over the same water (51 S2 amendment B): refused, naming what is there
        auto overlaps = [&](const glm::ivec3& a0, const glm::ivec3& a1) { return a0.x <= hi.x && a1.x >= lo.x && a0.z <= hi.z && a1.z >= lo.z && a0.y <= hi.y && a1.y >= lo.y; };
        std::string who;
        for (const auto& a : m_avs) if (overlaps(a->minVoxel, a->maxVoxel)) who += " volume " + std::to_string(a->id);
        for (const auto& sv : m_slept) if (overlaps(sv.lo, sv.hi)) who += " a slept box";
        if (!who.empty()) { r.error = "the box overlaps live or slept water:" + who + " (release / wake it first)"; return r; }
    }
    std::string err;
    const int id = create(lo, hi, kWaterCellSizeM, "eulerian", &err, backend, 0);
    if (!id) { r.error = "create refused: " + err; return r; }
    setPartialWake(id, false); setTallBand(id, 0.0f); setRecordTiles(id, false); setAutoSleep(id, false);
    setBedManning(id, kRiverBedManning);   // the creek bench's n (26.13), W5.1's default; the river ripple layer forces the record with it (54.4)
    const double seeded = seedFromSpans(id);
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == id) av = a.get();
    if (!av) { r.error = "the volume vanished"; return r; }
    if (std::find(av->occCache.begin(), av->occCache.end(), Occ::Unknown) != av->occCache.end()) {   // A3: a chunk not resident
        destroy(id); r.error = "a chunk under the box is not resident (the record would read dry there): not made"; return r;
    }
    const GridSpec sp = av->grid->spec();
    std::vector<ColumnRuns> boxRuns;
    m_spanReader(lo, hi, boxRuns);
    const std::vector<RingColumn> ring = ringBoundaries(sp, boxRuns, m_recordCurrent);
    {   // 54.2: the seed carries the record's CURRENT (W5.1), not only its water - found by ASimulatedReachCarriesTheRecordsRiver's
        // first run: seeded at rest, a 2 m deep, 24 m reach was still at 0.07 m/s after 30 s (the edges must accelerate all of it
        // through a surface slope), its inlet mounded 0.64 m. Every wet cell's x and z faces start at its column's record current.
        std::map<std::pair<int, int>, glm::vec2> cur;
        for (const ColumnRuns& c : boxRuns) {
            float t = std::numeric_limits<float>::lowest(), b = std::numeric_limits<float>::max();
            for (const ColumnRun& run : c.runs) { t = std::max(t, run.topY); b = std::min(b, run.bottomY); }
            if (t > b) cur[{c.x, c.z}] = m_recordCurrent(c.x, c.z, t, b);
        }
        WaterGrid& g = *av->grid;
        const int per = std::max(1, av->per);
        auto open = [&](int x, int y, int z) { return g.inBounds(x, y, z) && g.occ(x, y, z) == Occ::Air; };
        for (int z = 0; z < g.nz(); ++z) for (int x = 0; x < g.nx(); ++x) {
            const auto it = cur.find({riverFloorDiv(sp.origin.x + x, per), riverFloorDiv(sp.origin.z + z, per)});
            if (it == cur.end() || (it->second.x == 0.0f && it->second.y == 0.0f)) continue;
            for (int y = 0; y < g.ny(); ++y) {
                if (g.f(x, y, z) <= 0.0f || !open(x, y, z)) continue;
                if (open(x - 1, y, z)) g.u(x, y, z) = it->second.x;
                if (open(x + 1, y, z)) g.u(x + 1, y, z) = it->second.x;
                if (open(x, y, z - 1)) g.w(x, y, z) = it->second.y;
                if (open(x, y, z + 1)) g.w(x, y, z + 1) = it->second.y;
            }
        }
        av->gpuDirty = true;
    }
    std::vector<BoundarySpec> bs;
    for (const RingColumn& rc : ring) {
        BoundarySpec b; b.column = rc.local; b.targetY = rc.topY;
        if (rc.inflow) { b.uSurface = rc.vel; b.inflowSpeed = glm::dot(rc.vel, rc.inward); } else b.freeVelocity = true;
        bs.push_back(b);
        ++r.columns; if (rc.inflow) ++r.inflow; else ++r.levelOnly;
    }
    if (!setBoundaries(id, bs, &err)) { destroy(id); r.error = "boundaries refused: " + err; return r; }
    ringDischarge(ring, sp.h, r.qIn, r.qOut);
    av->isReach = true;
    av->noSleepBefore = std::numeric_limits<double>::max();
    r.id = id; r.lo = lo; r.hi = hi; r.seeded = seeded;
    r.createMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

void WaterCoreManager::releaseFollowReach() {
    RiverFollowState& s = m_followState;
    if (!s.id) return;
    // the GPU call in flight settled FIRST (sleep() does it too, after this read): its water is written back, so its exchange must be
    // counted - found by AReachFollowsTheViewerAlongARiver's first run (books +0.03 m^3 over 11 swaps, +0.30 with a dam: one call's
    // edge exchange missing per swap)
    for (auto& a : m_avs) if (a->id == s.id) syncFromGpu(*a, false);
    if (const AvRecord* rec = find(s.id)) {
        s.exchangedM3 += rec->boundaryExchange; s.residueM3 += rec->residueDropped;   // copied before sleep() destroys the volume
        const WriteBackRecord wb = sleep(s.id, true);
        if (!wb.ok) s.lastError = "release: " + wb.error;
        s.thinDroppedM3 += wb.thinDropped;
        ++s.releases;
    }
    s.id = 0;
}

void WaterCoreManager::followRiver(const glm::vec3& viewer, double nowS) {
    RiverFollowState& s = m_followState;
    if (s.id && !has(s.id)) s.id = 0;   // released elsewhere (the API, a world change)
    if (!m_follow.on) { releaseFollowReach(); return; }
    if (nowS - s.lastCheckS < static_cast<double>(m_follow.checkS)) return;
    s.lastCheckS = nowS;
    const RecordColumnFn column = [this](int wx, int wz, float& top, float& bottom) {
        ColumnLevels lv;
        if (!recordColumnRuns(wx, wz, lv) || lv.n <= 0) return false;
        top = lv.top[0]; bottom = lv.bottom[0]; return true;
    };
    const glm::vec2 v(viewer.x, viewer.z);
    const RiverPoint p = nearestRiverPoint(v, m_follow.radiusM, column, m_recordCurrent);
    s.pointFound = p.found; if (p.found) s.point = {p.wx, p.wz};
    if (!p.found) {
        if (!s.id) return;
        // the horizontal distance from the viewer to the reach's box (0 inside it)
        const float dx = std::max({static_cast<float>(s.lo.x) - v.x, 0.0f, v.x - static_cast<float>(s.hi.x + 1)});
        const float dz = std::max({static_cast<float>(s.lo.z) - v.y, 0.0f, v.y - static_cast<float>(s.hi.z + 1)});
        if (std::sqrt(dx * dx + dz * dz) > m_follow.radiusM + kFollowLeaveM) releaseFollowReach();
        return;
    }
    if (s.id) {
        const float m = m_follow.marginM;
        const float px = static_cast<float>(p.wx) + 0.5f, pz = static_cast<float>(p.wz) + 0.5f;
        if (px >= static_cast<float>(s.lo.x) + m && px <= static_cast<float>(s.hi.x + 1) - m &&
            pz >= static_cast<float>(s.lo.z) + m && pz <= static_cast<float>(s.hi.z + 1) - m) return;   // still well inside: keep it
    }
    if (nowS < s.nextTryS) return;
    releaseFollowReach();   // written back first: the new reach seeds from what this one left
    const RiverReachResult r = makeRiverReach(glm::vec2(static_cast<float>(p.wx) + 0.5f, static_cast<float>(p.wz) + 0.5f), m_follow.halfM, p.top);
    if (!r.id) { ++s.refusals; s.lastError = r.error; s.nextTryS = nowS + kFollowRetryS; return; }
    s.id = r.id; s.lo = r.lo; s.hi = r.hi; ++s.makes;
    s.lastMakeMs = r.createMs; s.maxMakeMs = std::max(s.maxMakeMs, r.createMs);
}

// 55.4 (W6.2a): the record's water at (wx, wz) with surface `top` belongs to the sea - its body (the bake's index, else the av
// table's box match within 5 cm of `top`) is class "ocean"
bool WaterCoreManager::isSeaColumn(int wx, int wz, float top) const {
    if (m_seaAt) {   // at or below the sea's level (+5 cm, bodyAt's tolerance) - generation puts no water below the sea level beside
        // it (a basin spilling at or below the sea IS the ocean), so water there is the sea's (L4: columns a release had left at
        // 15.5 m were 'other' to the next band and drifted on); water standing above it is another body (a lake behind the beach)
        float level = 0.0f;
        return m_seaAt(wx, wz, level) && top <= level + 0.05f;
    }
    const int b = bodyAt(wx, wz, top);
    if (b == WaterBodyTable::kNoBody) return false;
    const WaterBodyRecord* r = m_bodies.find(b);
    return r && r->cls == "ocean";
}

SeaDepthGrid WaterCoreManager::seaDepthGridFor(const glm::ivec3& lo, const glm::ivec3& hi) const {
    SeaDepthGrid g;
    const int H = s_seaDrawNoHaloForTest ? 0 : kSeaDrawHaloVoxels;
    g.x0 = lo.x - H; g.z0 = lo.z - H; g.nx = hi.x - lo.x + 1 + 2 * H; g.nz = hi.z - lo.z + 1 + 2 * H;
    g.d.assign(static_cast<size_t>(std::max(0, g.nx)) * static_cast<size_t>(std::max(0, g.nz)), 0.0f);
    if (!m_spanReader || g.nx <= 0 || g.nz <= 0) return g;
    std::vector<ColumnRuns> runs;
    m_spanReader(glm::ivec3(g.x0, lo.y, g.z0), glm::ivec3(g.x0 + g.nx - 1, hi.y, g.z0 + g.nz - 1), runs);
    const auto col = joinColumnRuns(runs, static_cast<float>(lo.y), static_cast<float>(hi.y + 1));
    for (const auto& [k, tb] : col) {
        const int X = k.first - g.x0, Z = k.second - g.z0;
        if (X < 0 || Z < 0 || X >= g.nx || Z >= g.nz || tb.first <= tb.second) continue;
        if (isSeaColumn(k.first, k.second, tb.first)) g.d[static_cast<size_t>(X) + static_cast<size_t>(g.nx) * Z] = tb.first - tb.second;
    }
    return g;
}

WaterCoreManager::ShoreBandResult WaterCoreManager::makeShoreBand(const glm::vec2& c, const glm::vec2& landward, float yHint) {
    ShoreBandResult r;
    const auto t0 = std::chrono::steady_clock::now();
    if (!m_spanReader) { r.error = "no span reader installed (the application owns the record)"; return r; }
    if (!m_gpu) { r.error = "the shore band's swell columns are GPU only (no GPU backend)"; return r; }
    const int T = kRecordTile, k = 1;   // A2: a 24 m box - its 1 m drive strip (7,452 columns) fits kMaxBoundaries (a 40 m box's would not)
    const glm::vec2 at = c + landward * m_shoreFollow.landwardM;   // the swash runs up the beach: the box's middle tile is landward of the point
    const int ctx = riverFloorDiv(static_cast<int>(std::floor(at.x)), T), ctz = riverFloorDiv(static_cast<int>(std::floor(at.y)), T);
    glm::ivec3 lo((ctx - k) * T, 0, (ctz - k) * T), hi((ctx + k + 1) * T - 1, 0, (ctz + k + 1) * T - 1);
    std::vector<ColumnRuns> runs;
    m_spanReader(glm::ivec3(lo.x, static_cast<int>(std::floor(yHint)) - 24, lo.z), glm::ivec3(hi.x, static_cast<int>(std::ceil(yHint)) + 8, hi.z), runs);
    float bed = std::numeric_limits<float>::max(), top = std::numeric_limits<float>::lowest();
    for (const auto& col : runs) for (const auto& run : col.runs) { bed = std::min(bed, run.bottomY); top = std::max(top, run.topY); }
    if (runs.empty() || top <= bed) { r.error = "no recorded water in the box"; return r; }
    lo.y = static_cast<int>(std::floor(bed)) - 1; hi.y = static_cast<int>(std::ceil(top)) + 2;   // + 3 m over the still level: the swash and crests
    {   // never two volumes over the same water (51 S2 amendment B)
        auto overlaps = [&](const glm::ivec3& a0, const glm::ivec3& a1) { return a0.x <= hi.x && a1.x >= lo.x && a0.z <= hi.z && a1.z >= lo.z && a0.y <= hi.y && a1.y >= lo.y; };
        std::string who;
        for (const auto& a : m_avs) if (overlaps(a->minVoxel, a->maxVoxel)) who += " volume " + std::to_string(a->id);
        for (const auto& sv : m_slept) if (overlaps(sv.lo, sv.hi)) who += " a slept box";
        if (!who.empty()) { r.error = "the box overlaps live or slept water:" + who + " (release / wake it first)"; return r; }
    }
    std::string err;
    const int id = create(lo, hi, kWaterCellSizeM, "eulerian", &err, "gpu", 0);
    if (!id) { r.error = "create refused: " + err; return r; }
    setPartialWake(id, false); setTallBand(id, 0.0f); setRecordTiles(id, false); setAutoSleep(id, false);
    setBedManning(id, kShoreBedManning);
    const double seeded = seedFromSpans(id);
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == id) av = a.get();
    if (!av) { r.error = "the volume vanished"; return r; }
    if (std::find(av->occCache.begin(), av->occCache.end(), Occ::Unknown) != av->occCache.end()) {   // a chunk not resident
        destroy(id); r.error = "a chunk under the box is not resident (the record would read dry there): not made"; return r;
    }
    const GridSpec sp = av->grid->spec();
    std::vector<ColumnRuns> boxRuns;
    m_spanReader(lo, hi, boxRuns);
    const auto col = joinColumnRuns(boxRuns, static_cast<float>(lo.y), static_cast<float>(hi.y + 1));
    // what each world column held when made: the release rule's classes (A3)
    av->shoreSea.clear(); av->shoreDry.clear();
    for (int wz = lo.z; wz <= hi.z; ++wz) for (int wx = lo.x; wx <= hi.x; ++wx) {
        const auto it = col.find({wx, wz});
        if (it == col.end() || it->second.first <= it->second.second) { av->shoreDry.insert({wx, wz}); ++r.dryColumns; continue; }
        if (isSeaColumn(wx, wz, it->second.first)) { av->shoreSea[{wx, wz}] = it->second.first; ++r.seaColumns; }
    }
    // 55.5 (W6.2b): the swell columns' depth is the DRAWN sea's (seaDepthGridFor, quantised as the record's corners are), so the
    // band's edge and the record beside it evaluate one function with one input
    const SeaDepthGrid seaD = seaDepthGridFor(lo, hi);
    const int per = std::max(1, av->per), nx = sp.dims.x, nz = sp.dims.z, S = kShoreStripCells;
    std::vector<BoundarySpec> bs;
    for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) {
        const bool ring = x == 0 || z == 0 || x == nx - 1 || z == nz - 1;
        const bool strip = x < S || z < S || x >= nx - S || z >= nz - S;
        if (!strip) continue;
        const int wx = riverFloorDiv(sp.origin.x + x, per), wz = riverFloorDiv(sp.origin.z + z, per);
        const auto it = col.find({wx, wz});
        if (it == col.end() || it->second.first <= it->second.second) continue;   // dry: the box's wall
        BoundarySpec b; b.column = {x, z}; b.targetY = it->second.first;
        if (av->shoreSea.count({wx, wz})) {   // the sea: a swell column
            b.swellAmp = m_seaSwell.amplitude; b.swellLambda = m_seaSwell.wavelength; b.swellWind = m_seaSwell.windRad;
            b.worldXZ = glm::vec2((static_cast<float>(sp.origin.x + x) + 0.5f) * sp.h, (static_cast<float>(sp.origin.z + z) + 0.5f) * sp.h);
            b.stillDepth = s_seaDrawOffForTest ? it->second.first - it->second.second : seaDepthFromQ(seaDepthQ(seaDrawDepth(seaD, b.worldXZ.x, b.worldXZ.y)));   // 58.17: the ramp too
            ++r.swellColumns;
        } else if (ring) { b.freeVelocity = true; ++r.levelColumns; }   // other water at the edge (a lake): its level held, open
        else continue;
        bs.push_back(b);
    }
    if (m_seaSwellTimeSet) m_gpu->setSwellTime(*av->gpuVol, m_seaSwellTime);
    if (!setBoundaries(id, bs, &err)) { destroy(id); r.error = "boundaries refused: " + err; return r; }
    av->isShoreBand = true;
    av->noSleepBefore = std::numeric_limits<double>::max();
    r.id = id; r.lo = lo; r.hi = hi; r.seeded = seeded;
    r.createMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return r;
}

// A3 (55.4): the band goes back to the record under the SEA RULE - the sea is infinite and its level is the still level: a column
// that held sea is written back at EXACTLY it (a trough at release would otherwise leave a dent in the sea, a crest a mound); a
// column that was dry and holds water now (the swash) at exactly it too - none on sand above it, the sea's level in a hollow below
// it (the swash reached it: it is open to the sea); a dry column the swash never reached stays dry; any other column as any patch. What that adds or takes is counted (returnedM3: + taken back to the sea).
void WaterCoreManager::releaseShoreBand() {
    ShoreFollowState& s = m_shoreState;
    if (!s.id) return;
    using RClock = std::chrono::steady_clock;
    auto rms = [](RClock::time_point a) { return std::chrono::duration<double, std::milli>(RClock::now() - a).count(); };
    const auto r0 = RClock::now();
    s.releaseSyncMs = s.releaseRuleMs = s.releaseWriteMs = 0.0;
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == s.id) av = a.get();
    if (av) {
        syncFromGpu(*av, false);   // the call in flight settled first: its exchange is counted
        s.releaseSyncMs = rms(r0);
        WaterGrid& g = *av->grid;
        const GridSpec sp = g.spec();
        const int per = std::max(1, av->per);
        const double cellV = g.cellVolume();
        double taken = 0.0;
        for (int z = 0; z < g.nz(); ++z) for (int x = 0; x < g.nx(); ++x) {
            const std::pair<int, int> w{riverFloorDiv(sp.origin.x + x, per), riverFloorDiv(sp.origin.z + z, per)};
            const auto sea = av->shoreSea.find(w);
            const bool dry = av->shoreDry.count(w) != 0;
            if (sea == av->shoreSea.end() && !dry) continue;
            const float L = sea != av->shoreSea.end() ? sea->second : (av->shoreSea.empty() ? std::numeric_limits<float>::max() : av->shoreSea.begin()->second);
            const float Lrows = L / sp.h - static_cast<float>(sp.origin.y);
            if (sea == av->shoreSea.end()) {   // dry when made: still dry -> untouched; wet now -> the swash's water, connected to the sea
                bool wet = false;
                for (int y = 0; y < g.ny() && !wet; ++y) wet = g.occ(x, y, z) == Occ::Air && g.f(x, y, z) > 0.0f;
                if (!wet) continue;
            }
            // (L4, Coast: "at most L" left the swash in sand hollows below the sea level as pools at 15.5 m - a step beside the sea)
            for (int y = 0; y < g.ny(); ++y) {
                if (g.occ(x, y, z) != Occ::Air) continue;
                const float want = std::clamp(Lrows - static_cast<float>(y), 0.0f, 1.0f);
                float& f = g.f(x, y, z);
                taken += static_cast<double>(f - want) * cellV;
                f = want;
            }
        }
        s.returnedM3 += taken;
        s.releaseRuleMs = rms(r0) - s.releaseSyncMs;
    }
    if (const AvRecord* rec = find(s.id)) {
        s.exchangedM3 += rec->boundaryExchange; s.residueM3 += rec->residueDropped;
        const auto w0 = RClock::now();
        const WriteBackRecord wb = sleep(s.id, true);
        s.releaseWriteMs = rms(w0);
        if (!wb.ok) s.lastError = "release: " + wb.error;
        s.thinDroppedM3 += wb.thinDropped;
        ++s.releases;
    }
    s.maxReleaseMs = std::max(s.maxReleaseMs, rms(r0));
    s.id = 0;
}

void WaterCoreManager::followShore(const glm::vec3& viewer, double nowS) {
    ShoreFollowState& s = m_shoreState;
    if (s.id && !has(s.id)) s.id = 0;   // released elsewhere
    if (!m_shoreFollow.on) { releaseShoreBand(); return; }
    if (nowS - s.lastCheckS < static_cast<double>(m_shoreFollow.checkS)) return;
    s.lastCheckS = nowS;
    s.seaPresent = false;   // a world with no ocean body: nothing to follow (the default ON costs one scan)
    if (m_seaAnywhere) s.seaPresent = m_seaAnywhere();
    else for (const auto& b : m_bodies.records()) if (b.cls == "ocean") { s.seaPresent = true; break; }
    if (!s.seaPresent) { releaseShoreBand(); return; }
    const RecordColumnFn column = [this](int wx, int wz, float& top, float& bottom) {
        ColumnLevels lv;
        if (!recordColumnRuns(wx, wz, lv) || lv.n <= 0) return false;
        top = lv.top[0]; bottom = lv.bottom[0]; return true;
    };
    const RecordSeaFn sea = [this](int wx, int wz, float top) { return isSeaColumn(wx, wz, top); };
    const glm::vec2 v(viewer.x, viewer.z);
    const ShorePoint p = nearestShorePoint(v, m_shoreFollow.radiusM, column, sea);
    s.pointFound = p.found; if (p.found) s.point = {p.wx, p.wz};
    if (!p.found) {
        if (!s.id) return;
        const float dx = std::max({static_cast<float>(s.lo.x) - v.x, 0.0f, v.x - static_cast<float>(s.hi.x + 1)});
        const float dz = std::max({static_cast<float>(s.lo.z) - v.y, 0.0f, v.y - static_cast<float>(s.hi.z + 1)});
        if (std::sqrt(dx * dx + dz * dz) > m_shoreFollow.radiusM + kFollowLeaveM) releaseShoreBand();
        return;
    }
    if (s.id) {
        // the point the band was centred by: landwardM up the beach from the shore point (the shore point itself sits in the box's
        // seaward tile - kept by it, the band would be remade at every check)
        const float m = m_shoreFollow.marginM;
        const float px = static_cast<float>(p.wx) + 0.5f + p.landward.x * m_shoreFollow.landwardM, pz = static_cast<float>(p.wz) + 0.5f + p.landward.y * m_shoreFollow.landwardM;
        if (px >= static_cast<float>(s.lo.x) + m && px <= static_cast<float>(s.hi.x + 1) - m &&
            pz >= static_cast<float>(s.lo.z) + m && pz <= static_cast<float>(s.hi.z + 1) - m) return;   // still well inside: keep it
    }
    if (nowS < s.nextTryS) return;
    releaseShoreBand();   // written back first: the new band seeds from what this one left
    const ShoreBandResult r = makeShoreBand(glm::vec2(static_cast<float>(p.wx) + 0.5f, static_cast<float>(p.wz) + 0.5f), p.landward, p.top);
    if (!r.id) { ++s.refusals; s.lastError = r.error; s.nextTryS = nowS + kFollowRetryS; return; }
    s.id = r.id; s.lo = r.lo; s.hi = r.hi; ++s.makes; s.swellColumns = r.swellColumns;
    s.lastMakeMs = r.createMs; s.maxMakeMs = std::max(s.maxMakeMs, r.createMs);
}

void WaterCoreManager::pullSourceTotals(Av& av) {
    std::vector<GpuSource> gs; m_gpu->readSources(*av.gpuVol, gs);
    auto& srcs = av.solver->sourcesMutable();
    for (size_t i = 0; i < gs.size() && i < srcs.size(); ++i) { srcs[i].placedTotal = gs[i].total(); srcs[i].pending = gs[i].pending; srcs[i].unplaced = gs[i].unplaced; }
}

bool WaterCoreManager::pushSourcesToGpu(Av& av, std::string* err) {
    if (!av.gpuVol || !m_gpu) return false;
    // 26.16: in ASYNC mode the solver's totals are one call old - the call in flight has placed water since. Finish it and take
    // the GPU's totals first, or re-sending the list would erase what that call counted (the creek bench: 7.6e-3 m^3 lost from
    // the books over 18 springs added one by one)
    m_gpu->settle(*av.gpuVol);
    pullSourceTotals(av);
    std::vector<GpuSource> gs;
    for (const SourceSpec& s : av.solver->sources()) {
        GpuSource g; g.cell = static_cast<int32_t>(av.grid->idx(s.cell.x, s.cell.y, s.cell.z)); g.rate = s.rate;
        g.pending = static_cast<float>(s.pending); g.setTotal(s.placedTotal); g.unplaced = static_cast<float>(s.unplaced);
        g.kind = s.outfall ? 1.0f : 0.0f;
        gs.push_back(g);
    }
    return m_gpu->setSources(*av.gpuVol, gs, err);
}

bool WaterCoreManager::addSource(int id, const glm::vec3& world, float rate, std::string* err, bool outfall) {
    for (auto& av : m_avs) {
        if (av->id != id) continue;
        const glm::ivec3 c = av->grid->worldToCell(world);
        if (!av->grid->inBounds(c.x, c.y, c.z)) { if (err) *err = "source position is outside the volume"; return false; }
        if (outfall) av->solver->addOutfall(c); else av->solver->addSource(c, rate);
        if (av->backend == "gpu") return pushSourcesToGpu(*av, err);
        return true;
    }
    if (err) *err = "no such volume";
    return false;
}

bool WaterCoreManager::setBedManning(int id, float n) {
    for (auto& av : m_avs) if (av->id == id) { av->solver->setBedManning(n); av->solver->wake(); if (av->gpuVol) av->gpuVol->asleep = false; return true; }
    return false;
}

WaterCoreManager::SolidsFeed WaterCoreManager::setMovingSolids(const std::vector<MovingSolid>& bodiesIn, float frameSeconds) {
    SolidsFeed out;
    // the held poses (kSolidHoldDistance): a body is rasterized where it was until it has moved further than that
    std::vector<MovingSolid> bodies = bodiesIn;
    std::unordered_map<uint64_t, glm::vec3> hold;
    for (MovingSolid& b : bodies) {
        if (b.id == 0) continue;
        auto it = m_solidHold.find(b.id);
        if (it != m_solidHold.end() && glm::length(b.centre - it->second) <= kSolidHoldDistance) b.centre = it->second;
        hold[b.id] = b.centre;
    }
    m_solidHold.swap(hold);   // bodies that left are forgotten
    // The editor feeds solids immediately before update().  A recorded-tile seed
    // therefore has a water submission available in this same frame; recording its
    // copies into that call avoids one blocking queue submit per tile.  This is the
    // same ordering used by recordTilesStep's margin wakes: the seed commands precede
    // both the solid-field upload and the solver dispatch in the following call.
    const bool seedDeferBefore = m_seedDefer;
    m_seedDefer = true;
    struct RestoreSeedDefer {
        bool& flag; bool before;
        ~RestoreSeedDefer() { flag = before; }
    } restoreSeedDefer{m_seedDefer, seedDeferBefore};
    for (auto& avp : m_avs) {
        Av& av = *avp;
        const glm::vec3 lo(av.minVoxel), hi = glm::vec3(av.maxVoxel) + glm::vec3(1.0f);
        std::vector<MovingSolid> mine;
        for (const MovingSolid& b : bodies)
            if (glm::all(glm::greaterThanEqual(b.centre + b.halfExtents, lo)) && glm::all(glm::lessThanEqual(b.centre - b.halfExtents, hi))) mine.push_back(b);
        if (mine.empty() && !av.hadSolids) continue;
        auto hs = WaterHostProfile::Clock::now();   // 44.1: displacement's CPU by part
        // A staged patch owns its record-to-live wake list until preparationHold is
        // released. Bypassing that list here synchronously opened the body's nearby
        // tiles, then stage 6 opened the rest over following frames. The prepared list
        // already includes the centre and the complete bounded disturbance area.
        if (!(av.gpuVol && av.gpuVol->preparationHold))
            for (const MovingSolid& b : mine) wakeRecordedNear(av, b.centre, glm::length(b.halfExtents));   // §27 W1b: it displaces cells, not the record
        WaterHostProfile::lap("solids.1 wake the record near", hs);
        refreshOccupancy(av);
        WaterHostProfile::lap("solids.2 occupancy refresh", hs);
        ++out.volumes;
        WaterSolver::SolidsReport rep;
        if (av.backend == "gpu" && av.gpuVol && m_gpu) {
            rep = av.solver->updateSolidFields(mine, frameSeconds);
            WaterHostProfile::lap("solids.3 solid fields (raster, wake)", hs);
            static const std::vector<float> kNoWake;
            const WaterSolver::CellBox& box = av.solver->solidActiveBox();   // 26.12: only where a body is, was, or left its wake
            const WaterSolver::CellBox& ch = av.solver->solidChangedBox();   // 44.5: only these cells are copied
            m_gpu->setSolidsBox(*av.gpuVol, av.grid->sData(), m_solidWakeRule ? av.solver->solidWake() : kNoWake, av.solver->solidFresh(), frameSeconds,
                                ch.lo, ch.hi, box.lo, box.hi);
            WaterHostProfile::lap("solids.4 upload the box", hs);
            if (rep.raster.cells > 0 || rep.wakeCells > 0 || rep.sChange > 0.0) av.gpuLast.asleep = false;   // setSolids woke the device volume
        } else {
            rep = av.solver->setMovingSolids(mine, frameSeconds);
        }
        out.bodies += rep.raster.bodies; out.rasterCells += rep.raster.cells; out.bodyVolume += rep.raster.volumeInside;
        out.freshCells += rep.freshCells; out.rateCells += rep.rateCells; out.clamped += rep.clamped; out.wakeCells += rep.wakeCells; out.rate += rep.rate;
        av.hadSolids = !mine.empty() || rep.wakeCells > 0;
    }
    return out;
}

WaterCoreManager::PressureWindowStats WaterCoreManager::setPressureWindows(const std::vector<PressureAsk>& asks, uint32_t tag, std::vector<uint32_t>* granted) {
    PressureWindowStats st; st.tag = tag; st.asked = static_cast<uint32_t>(asks.size());
    if (granted) granted->clear();
    if (!m_gpu) { m_pwStats = st; return st; }
    std::unordered_map<Av*, std::vector<PressureWindowReq>> per;
    for (auto& avp : m_avs) if (avp->gpuVol && avp->backend == "gpu" && avp->gpuVol->bricked) per[avp.get()];   // every GPU volume: cleared if none
    uint32_t offset = 0;
    const bool targets = m_gpu->pressureWindowTargetsSet();
    for (const PressureAsk& a : asks) {
        if (!targets) break;
        Av* home = nullptr;
        for (auto& [av, list] : per) {
            const glm::vec3 lo(av->minVoxel), hi = glm::vec3(av->maxVoxel) + glm::vec3(1.0f);
            if (glm::all(glm::greaterThanEqual(a.centre, lo)) && glm::all(glm::lessThan(a.centre, hi))) { home = av; break; }
        }
        if (!home) { ++st.outside; continue; }
        const float h = home->h;
        const float r = glm::length(a.halfExtents) + std::max(3.0f * h, a.speed * 0.1f);
        const glm::ivec3 o(glm::floor((a.centre - glm::vec3(r)) / h)), m(glm::floor((a.centre + glm::vec3(r)) / h));
        glm::ivec3 dims = m - o + glm::ivec3(1);
        dims.y = 1;   // 31.7: a 2-D map of the water's level over the columns round the body (wc_body_pressure.comp)
        // the clamps (solver_shared.h): a window wider than the cap, or past either budget, would overrun the fixed buffers. A refused
        // body is not rasterized (33, A2g: the editor filters by `granted`) - it keeps the table law and makes no splash
        if (glm::any(glm::greaterThan(dims, glm::ivec3(static_cast<int>(DebrisShared::PRESSURE_WINDOW_MAX_DIM))))) { ++st.tooBig; continue; }
        const uint32_t cells = static_cast<uint32_t>(dims.x * dims.y * dims.z);
        if (s_refuseWindowsForTest || st.windows >= DebrisShared::MAX_PRESSURE_WINDOWS || offset + cells > DebrisShared::PRESSURE_WINDOW_FLOATS) { ++st.overBudget; continue; }
        PressureWindowReq q;
        q.originWorld = o; q.originVol = o - home->grid->spec().origin; q.dims = dims;
        if (WaterCoreGpu::s_pwShiftForTest) q.originVol.x += 1;   // TEST: the red control
        q.dataOffset = static_cast<int32_t>(offset); q.index = static_cast<int32_t>(st.windows); q.slot = a.slot; q.h = h; std::memcpy(&q.tag, &tag, 4);
        q.pad0 = glm::length(a.halfExtents);   // 31.7: the footprint's radius at any orientation - the ring lies outside it
        q.pad1 = a.centre.y + glm::length(a.halfExtents);   // its top: a column's water is the run starting below it
        per[home].push_back(q);
        if (granted) granted->push_back(a.slot);
        offset += cells; ++st.windows; st.cells += cells;
    }
    for (auto& [av, list] : per) m_gpu->setPressureWindows(*av->gpuVol, std::move(list));
    m_pwStats = st;
    return st;
}

// 58 item 2: generated record water has no box, so the debris integrator reported no body there (it reports the bodies inside the
// water boxes) and nothing could make its generated box. One box: the wet record tiles near the viewer (their x/z, the lowest bed to
// the highest surface + 2 m).  The extra metre is preparation lead, not simulated water:
// RiverCarve's sign-off blocks begin 1.5 m above the surface and a +1 m box did not
// report them until only ~0.30 s remained before impact.  A generated patch needs six
// staged setup frames plus its bounded tile seeds, so that late report collapsed work
// back onto the impact frame. Bodies inside the reach over dry ground are still read
// (capped a call) and refused
// (generatedBoxFor). Beyond the record tiles' reach no body is reported: a splash there makes no patch (the skin draws that water,
// unsimulated - §27's "simulate where it counts"; the reach is locality's drawM).
// 58.11: each live volume bordering the record (a patch, a reach, a shore band) - its box as a 1 m grid, each cell the mean drawn top
// of the sub-columns the volume draws in that metre (kEdgeDry where it draws none: dry, or a recorded tile the record draws). The
// second cut: the box's four sides missed a patch's INNER boundary (its awake water against its own recorded tiles).
std::vector<EdgeProfile> WaterCoreManager::edgeProfiles() const {
    std::vector<EdgeProfile> out;
    if (!s_edgeBlendOn) return out;
    for (const auto& av : m_avs) {
        if (!(av->isPatch || av->isReach || av->isShoreBand) || out.size() >= static_cast<size_t>(kEdgeBoxes)) continue;
        const WaterSurfaceField& f = av->field;
        if (f.nx <= 0 || f.nz <= 0 || f.cols.size() != static_cast<size_t>(f.nx) * f.nz) continue;
        EdgeProfile p = edgeProfileFromField(f, av->minVoxel, av->maxVoxel, !s_edgeMeanAtBorderForTest);
        out.push_back(std::move(p));
    }
    return out;
}

std::vector<std::pair<glm::vec3, glm::vec3>> WaterCoreManager::recordReachBoxesWorld() const {
    std::vector<std::pair<glm::vec3, glm::vec3>> out;
    if (!s_generatedWake || !s_patchWake || !s_wakeOnTouch) return out;
    glm::vec3 lo(1e30f), hi(-1e30f);
    const float T = static_cast<float>(kRecordTile);
    for (const auto& [key, t] : m_recordTiles) {
        if (!t.wet || t.yHi < t.yLo) continue;
        lo = glm::min(lo, glm::vec3(key.first * T, t.yLo, key.second * T));
        hi = glm::max(hi, glm::vec3(key.first * T + T, t.yHi + kGeneratedWakeLeadM, key.second * T + T));
    }
    if (hi.x > lo.x) out.push_back({lo, hi});
    return out;
}

std::vector<std::pair<glm::vec3, glm::vec3>> WaterCoreManager::sleptBoxesWorld() const {
    std::vector<std::pair<glm::vec3, glm::vec3>> out;
    for (const SleptVolume& s : m_slept) out.push_back({glm::vec3(s.lo), glm::vec3(s.hi) + glm::vec3(1.0f)});
    return out;
}

int WaterCoreManager::wakeSlept(size_t i) {
    const auto t0 = std::chrono::steady_clock::now();
    const SleptVolume sv = m_slept[i];
    m_slept.erase(m_slept.begin() + static_cast<long>(i));   // woken (or found empty): forgotten either way
    std::string err;
    m_createLeavesUploadToStep = true;   // 39.7: the seed below replaces the grid - one upload, at the first step
    {   // L3 (41): this box's kept buffers, if it kept them - the volume is made at the slots it slept with and takes them
        auto k = std::find_if(m_kept.begin(), m_kept.end(), [&](const KeptEntry& e) { return e.lo == sv.lo && e.hi == sv.hi; });
        m_keptMem.lastWakeHit = k != m_kept.end() && m_gpu;
        if (m_keptMem.lastWakeHit) { m_adoptForCreate = k->handle; m_slotsForCreate = m_gpu->keptSlots(k->handle); m_kept.erase(k); ++m_keptMem.hits; }
        else ++m_keptMem.misses;
    }
    const int id = create(sv.lo, sv.hi, sv.cellSize, sv.transport.empty() ? "eulerian" : sv.transport, &err, sv.backend.empty() ? "auto" : sv.backend, sv.sweeps);
    if (m_adoptForCreate && m_gpu) m_gpu->releaseKept(m_adoptForCreate);   // not taken (a CPU backend, a refusal): given up (no-op if taken)
    m_adoptForCreate = 0; m_slotsForCreate = 0;
    m_createLeavesUploadToStep = false;
    if (!id) { ++m_sleptWake.refused; m_sleptWake.lastError = err; return 0; }
    setPartialWake(id, sv.partialWake);
    setTallBand(id, sv.tallBandM);
    if (sv.recordTiles) setRecordTiles(id, true);
    const double seeded = seedFromSpans(id);
    if (seeded <= 0.0) {
        // 35 (A2c): an empty seed is the record gone (drained, dug away) ONLY if every cell was readable. A chunk that is not resident
        // reads no runs (the span reader has no residency check), so a box at the edge of streaming - likeliest just after a reload -
        // seeded 0 and was forgotten for good: whether a pond wakes would depend on when its chunks loaded. Unknown occupancy in the
        // made volume (the 5.1 hold boundary sleep() uses) = not resident: keep the box, retry after kSleptRetryS (a wake is a ~35 ms
        // create - retrying every frame would stall every frame)
        bool unknown = false;
        for (const auto& av : m_avs)
            if (av->id == id) { unknown = std::find(av->occCache.begin(), av->occCache.end(), Occ::Unknown) != av->occCache.end(); break; }
        destroy(id);
        if (unknown) {
            SleptVolume kept = sv;
            kept.retryAfter = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() + kSleptRetryS;
            m_slept.push_back(std::move(kept));
            ++m_sleptWake.deferredNotResident;
            return 0;
        }
        ++m_sleptWake.wokenEmpty;
        return 0;
    }
    for (auto& av : m_avs) if (av->id == id)
        av->noSleepBefore = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() +
                            (s_wokenNoSleepSForTest >= 0.0 ? s_wokenNoSleepSForTest : kWokenNoSleepS);
    ++m_sleptWake.woken;
    m_sleptWake.allocMs = m_createSplit.allocMs; m_sleptWake.occMs = m_createSplit.occMs; m_sleptWake.solidsMs = m_createSplit.solidsMs;
    m_sleptWake.gpuMs = m_createSplit.gpuMs; m_sleptWake.cells = m_createSplit.cells;
    m_sleptWake.gpuOccCopyMs = m_createGpuSplit.occCopyMs; m_sleptWake.gpuCreateVolumeMs = m_createGpuSplit.createVolumeMs; m_sleptWake.gpuUploadMs = m_createGpuSplit.uploadMs; if (m_gpu) { const auto& cs = m_gpu->lastCreateSplit(); m_sleptWake.gpuBuffersMs = cs.buffersMs; m_sleptWake.gpuPipelinesMs = cs.pipelinesMs; m_sleptWake.gpuFillMs = cs.fillMs; m_sleptWake.gpuPipelines = cs.pipelines; m_sleptWake.gpuPipelinesReused = cs.pipelinesReused; }
    m_sleptWake.spanReadMs = m_seedSplit.spanReadMs; m_sleptWake.seedOccMs = m_seedSplit.occMs; m_sleptWake.seedMs = m_seedSplit.seedMs;
    m_sleptWake.lastMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_sleptWake.maxMs = std::max(m_sleptWake.maxMs, m_sleptWake.lastMs);
    return id;
}

// 51 S2: the patch box round world `c` in pond `sv` - half-width the disturbance radius + kPatchMarginM, snapped OUTWARD to the 8 m
// record tiles (world-aligned: design-check amendment A), clipped to the pond, the pond's y range. False when the patch would hold
// the whole pond (no bigger than a patch: the whole-pond wake, as before) or the radius is off.
bool WaterCoreManager::patchBoxFor(const SleptVolume& sv, const glm::vec3& c, glm::ivec3& lo, glm::ivec3& hi) const {
    if (!s_patchWake || WaterCoreGpu::s_disturbanceRadiusM <= 0.0f) return false;
    const float R = std::max(WaterCoreGpu::s_disturbanceRadiusM, WaterCoreGpu::s_disturbanceBandM + 2.0f) + kPatchMarginM;
    const int T = kRecordTile;
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    // the disturbance's own tile and k tiles each side, k = ceil(R / T): the same size wherever in its tile the disturbance falls
    // (snapping c +- R outward gave 4 or 5 tiles by where c sat - 1,024 vs 1,600 m2, measured; the size must not depend on that)
    const int k = static_cast<int>(std::ceil(R / static_cast<float>(T)));
    const int ctx = floorDiv(static_cast<int>(std::floor(c.x)), T), ctz = floorDiv(static_cast<int>(std::floor(c.z)), T);
    lo.x = (ctx - k) * T; hi.x = (ctx + k + 1) * T - 1;
    lo.z = (ctz - k) * T; hi.z = (ctz + k + 1) * T - 1;
    lo.x = std::max(lo.x, sv.lo.x); lo.z = std::max(lo.z, sv.lo.z); hi.x = std::min(hi.x, sv.hi.x); hi.z = std::min(hi.z, sv.hi.z);
    lo.y = sv.lo.y; hi.y = sv.hi.y;
    if (hi.x < lo.x || hi.z < lo.z) return false;
    return !(lo.x == sv.lo.x && lo.z == sv.lo.z && hi.x == sv.hi.x && hi.z == sv.hi.z);   // the whole pond: wake it whole
}

void WaterCoreManager::startPatchTrace() {
    m_patchTraceEvents.clear();
    m_patchTraceT0 = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    m_patchTraceOn = true;
}

void WaterCoreManager::patchTrace(const char* event, const PatchJob* job, double stageMs,
                                  const MovingSolid* body, float eta) {
    if (!m_patchTraceOn || m_patchTraceEvents.size() >= 4096) return;
    PatchTraceEvent e;
    e.t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() - m_patchTraceT0;
    e.tick = m_physTicks;
    e.event = event;
    e.stageMs = stageMs;
    e.eta = eta;
    if (job) {
        e.id = job->id; e.stage = job->stage; e.frames = job->frames;
        e.tilesTotal = static_cast<int>(job->toWake.size()); e.held = static_cast<int>(job->held.size());
        e.surface = job->top;
        const Av* av = job->av.get();
        if (!av && job->id) for (const auto& a : m_avs) if (a->id == job->id) { av = a.get(); break; }
        if (av) {
            e.tilesPending = static_cast<int>(av->pendingTileWakes.size());
            for (const auto& tile : job->toWake)
                if (std::find(av->recordedTileList.begin(), av->recordedTileList.end(), tile) != av->recordedTileList.end())
                    ++e.tilesRecorded;
        }
    }
    if (body) {
        e.bodyCentre = body->centre;
        e.bodyBottom = body->centre.y - glm::length(body->halfExtents);
        e.bodyAabbBottom = body->centre.y - body->halfExtents.y;
    }
    m_patchTraceEvents.push_back(std::move(e));
}

int WaterCoreManager::wakePatch(size_t i, const glm::vec3& c) {
    const SleptVolume sv = m_slept[i];
    glm::ivec3 lo, hi;
    if (!patchBoxFor(sv, c, lo, hi)) return -1;
    auto overlaps = [](const glm::ivec3& a0, const glm::ivec3& a1, const glm::ivec3& b0, const glm::ivec3& b1) {
        return a0.x <= b1.x && a1.x >= b0.x && a0.z <= b1.z && a1.z >= b0.z; };
    // a live patch of this pond holding c: the disturbance is a centre on it (S1), nothing new
    for (const auto& av : m_avs) {
        if (!av->isPatch || av->patchParentLo != sv.lo || av->patchParentHi != sv.hi) continue;
        if (c.x >= av->minVoxel.x && c.x < av->maxVoxel.x + 1 && c.z >= av->minVoxel.z && c.z < av->maxVoxel.z + 1) {
            if (av->gpuVol && m_gpu) m_gpu->noteDisturbance(*av->gpuVol, c);
            return av->id;
        }
    }
    // 58.3: a patch of this pond still building - a disturbance inside it is its own (a push is held by addImpulse, a body brings its
    // deadline forward in wakeSleptTouching); one elsewhere in the pond finishes it first (never two patches of one pond in flight)
    for (const PatchJob& pj : m_patchJobs) {
        if (pj.parentLo != sv.lo || pj.parentHi != sv.hi) continue;
        if (c.x >= pj.lo.x && c.x < pj.hi.x + 1 && c.z >= pj.lo.z && c.z < pj.hi.z + 1) return 0;
        pumpPatchJobs(1);
        return wakePatch(i, c);   // the pond's patch is live now: the rules below place this one beside (or merge with) it
    }
    // amendment B: never two live patches over the same water - an overlapping one merges (written back, the union woken), or past
    // kPatchMaxM the new box is clipped off it
    for (bool again = true; again;) {
        again = false;
        for (const auto& av : m_avs) {
            if (!av->isPatch || av->patchParentLo != sv.lo || av->patchParentHi != sv.hi || !overlaps(lo, hi, av->minVoxel, av->maxVoxel)) continue;
            const glm::ivec3 ulo = glm::min(lo, av->minVoxel), uhi = glm::max(hi, av->maxVoxel);
            if (uhi.x - ulo.x + 1 <= kPatchMaxM && uhi.z - ulo.z + 1 <= kPatchMaxM) {
                const int other = av->id;
                const WriteBackRecord wb = sleep(other, true);   // its water back to the record (force: it is awake), the volume gone
                if (!wb.ok && find(other)) return 0;             // could not write it back: keep it, make nothing (never double the water)
                lo = ulo; hi = uhi; again = true;
            } else {   // clip the new box to the side of the live one c is on (along the axis it overlaps less)
                const int ox = std::min(hi.x, av->maxVoxel.x) - std::max(lo.x, av->minVoxel.x) + 1, oz = std::min(hi.z, av->maxVoxel.z) - std::max(lo.z, av->minVoxel.z) + 1;
                if (ox <= oz) { if (c.x < av->minVoxel.x) hi.x = av->minVoxel.x - 1; else lo.x = av->maxVoxel.x + 1; }
                else          { if (c.z < av->minVoxel.z) hi.z = av->minVoxel.z - 1; else lo.z = av->maxVoxel.z + 1; }
                if (hi.x < lo.x || hi.z < lo.z) return 0;
                again = true;
            }
            break;   // the volume list changed (or the box did): look again
        }
    }
    std::string err;
    // 51.3: made EMPTY - its tiles taken as recorded (the record keeps the water, counted once) and only the disturbance's own tile
    // woken (one tile's seed and upload); the waves' margin wakes the next tiles as they spread (s_tileWakesPerCall a call). The whole
    // box seeded and uploaded at once cost 110-120 ms + 260-280 ms the next frame (DiagPatchWakeStall); recording is ON in a patch
    // (its tiles record back as they freeze - the patch's own way back to the record)
    // 51.3b: the pool sized once, for the bricks the S1 disc can wake - its tiles (they wake whole) within the disturbance radius and
    // the partial wake's margin, every recorded run's bricks and a halo brick each side, x 0.75. Started at 510 slots it doubled five
    // times in a patch's first second (510 -> 16,383), each grow ~40 ms of host work (alloc 20, free 15, copy 6 - DiagPatchLife); sized,
    // it started at 15,311 and never grew. A bound on cost only: past it the pool still grows; never the whole box (28,352 slots, 665 MB)
    auto tp = std::chrono::steady_clock::now();   // 51.3d: the wake's parts
    auto lapMs = [&tp]() { const auto n = std::chrono::steady_clock::now(); const double ms = std::chrono::duration<double, std::milli>(n - tp).count(); tp = n; return ms; };
    size_t slots = 0;
    float recordTop = static_cast<float>(hi.y + 1);   // 58.3: the highest recorded water near c (a body's deadline is to it)
    bool topSeen = false;
    if (m_spanReader && sv.cellSize > 0.0f && !s_patchPoolUnsizedForTest) {
        const int T = kRecordTile, per = std::max(1, static_cast<int>(std::lround(1.0f / sv.cellSize))), by = std::max(1, WaterCoreGpu::s_brickHeight);
        const float reach = WaterCoreGpu::s_disturbanceRadiusM + 2.0f;
        double bricks = 0.0;
        auto fd = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
        for (int tz = fd(lo.z, T); tz <= fd(hi.z, T); ++tz) for (int tx = fd(lo.x, T); tx <= fd(hi.x, T); ++tx) {
            if (WaterLocality::horizontalDistanceSqToBox(c, glm::vec2(static_cast<float>(tx * T), static_cast<float>(tz * T)),
                                                         glm::vec2(static_cast<float>(tx * T + T), static_cast<float>(tz * T + T))) > reach * reach) continue;
            const glm::ivec3 tLo(std::max(lo.x, tx * T), lo.y, std::max(lo.z, tz * T)), tHi(std::min(hi.x, tx * T + T - 1), hi.y, std::min(hi.z, tz * T + T - 1));
            std::vector<ColumnRuns> runs;
            m_spanReader(tLo, tHi, runs);
            for (const auto& col : runs) for (const auto& r : col.runs) {
                recordTop = topSeen ? std::max(recordTop, r.topY) : r.topY; topSeen = true;
                const double run = std::floor(r.topY * per / by) - std::floor(r.bottomY * per / by) + 1.0;
                bricks += run + 2.0;   // the run's bricks + a halo brick each side (tall cells come on 2 s in: the whole depth is stored first)
            }
        }
        const double perColumn = (static_cast<double>(per) / 8.0) * (per / 8.0);   // world columns -> 8-cell brick columns
        // x kPatchPoolFactor (51.9b; was 0.75 - 13 of 21 tiles woke without droplets, the peak 14,742 bricks against 20,400 counted;
        // with droplets and live the peak is 0.86-0.99 of the count, and the 0.75 pool grew every splash)
        slots = static_cast<size_t>(std::ceil((s_patchPoolFactorForTest > 0.0 ? s_patchPoolFactorForTest : kPatchPoolFactor) * bricks * perColumn)) + 2;
        if (slots <= WaterCoreGpu::kInitialSlots + 2) slots = 0;   // the default start covers it
    }
    m_lastPatchSlots = slots;
    m_sleptWake.patchSizeMs = lapMs();
    {   // 58.3: built over frames - only a GPU fill patch (what `auto` makes when the device is up)
        const bool gpuFill = (sv.backend.empty() || sv.backend == "auto" || sv.backend == "gpu") && (sv.transport.empty() || sv.transport == "eulerian") && gpuReady();
        if (s_patchPace && gpuFill) {
            PatchJob pj; pj.parentLo = sv.lo; pj.parentHi = sv.hi; pj.lo = lo; pj.hi = hi; pj.sv = sv; pj.centre = c; pj.slots = slots; pj.top = recordTop;
            m_patchJobs.push_back(std::move(pj));
            ++m_patchPaced.started;
            patchTrace("patch_started", &m_patchJobs.back());
            return 0;   // no id this call: the patch goes live in a later frame (water_av_list shows it then)
        }
    }
    m_createKeepsSlept = true; m_slotsForCreate = slots;
    // 58 item 1 (D9's cut): the last patch's buffers, kept at its return, taken here (each buffer that fits; the rest allocated)
    m_keptMem.lastPatchAdopted = false;
    if (m_patchSpare && s_patchSpare.on && m_gpu) {
        m_adoptForCreate = m_patchSpare; m_patchSpare = 0;
        m_keptMem.lastPatchAdopted = true; ++m_keptMem.patchSpareAdopted;
        if (m_slotsForCreate) m_slotsForCreate = std::max(m_slotsForCreate, m_gpu->keptSlots(m_adoptForCreate));   // the kept pool fits whole
    }
    m_gridForCreate = s_patchSpare.on;   // 58 item 1: the last patch's host grid, if its dims fit
    const int id = create(lo, hi, sv.cellSize, sv.transport.empty() ? "eulerian" : sv.transport, &err, sv.backend.empty() ? "auto" : sv.backend, sv.sweeps);
    m_gridForCreate = false;
    if (m_adoptForCreate && m_gpu) m_gpu->releaseKept(m_adoptForCreate);   // not taken (a refusal): given up (no-op if taken)
    m_adoptForCreate = 0;
    m_createKeepsSlept = false; m_slotsForCreate = 0;
    m_sleptWake.patchCreateMs = lapMs();
    if (!id) { ++m_sleptWake.refused; m_sleptWake.lastError = err; return 0; }
    bool woke = false;
    for (auto& av : m_avs) if (av->id == id) {
        lapMs();
        patchSettle(*av, sv, c);
        m_sleptWake.patchAdoptMs = lapMs();
        auto fd = [](int v, int b) { return v >= 0 ? v / b : -((-v + b - 1) / b); };
        // A record tile is a wall until its still-water seed is installed.  Opening more
        // tiles after the impact has started changes the boundary under a travelling wave
        // and launches square secondary disturbances.  Seed the whole bounded disturbance
        // area while it is still at rest, including the same 2 m wake-ahead allowance used
        // to size the patch pool.  This is activation only: every seed has zero velocity and
        // its exact stored surface/floor, so it cannot be a physical source.
        const float reach = std::max(WaterCoreGpu::s_disturbanceRadiusM,
                                     WaterCoreGpu::s_disturbanceBandM + 2.0f) + 2.0f;
        const auto recorded = av->recordedTileList;   // wakeTile removes from the live list
        for (const auto& t : recorded) {
            const glm::vec2 tLo(static_cast<float>(t.first * kRecordTile), static_cast<float>(t.second * kRecordTile));
            const glm::vec2 tHi = tLo + glm::vec2(static_cast<float>(kRecordTile));
            if (WaterLocality::horizontalDistanceSqToBox(c, tLo, tHi) <= reach * reach)
                woke = wakeTile(*av, t.first, t.second, 'M') || woke;
        }
        // A centre on a dry edge can intersect wet tiles without owning one.  Preserve the
        // old refusal rule: the actual impact tile itself must contain recorded water.
        const std::pair<int, int> own{fd(static_cast<int>(std::floor(c.x)), kRecordTile),
                                      fd(static_cast<int>(std::floor(c.z)), kRecordTile)};
        woke = std::find(recorded.begin(), recorded.end(), own) != recorded.end() && woke;
    }
    m_sleptWake.patchWakeTileMs = lapMs();
    if (!woke) { destroy(id); ++m_sleptWake.wokenEmpty; return 0; }   // nothing recorded at the disturbance (dry ground at the pond's edge)
    ++m_sleptWake.woken; ++m_patchesWoken;
    // the wake's parts, as wakeSlept records them (A2f) - the patch's stall measured by the same split
    m_sleptWake.allocMs = m_createSplit.allocMs; m_sleptWake.occMs = m_createSplit.occMs; m_sleptWake.solidsMs = m_createSplit.solidsMs;
    m_sleptWake.gpuMs = m_createSplit.gpuMs; m_sleptWake.cells = m_createSplit.cells;
    m_sleptWake.gpuOccCopyMs = m_createGpuSplit.occCopyMs; m_sleptWake.gpuCreateVolumeMs = m_createGpuSplit.createVolumeMs; m_sleptWake.gpuUploadMs = m_createGpuSplit.uploadMs;
    if (m_gpu) { const auto& cs = m_gpu->lastCreateSplit(); m_sleptWake.gpuBuffersMs = cs.buffersMs; m_sleptWake.gpuPipelinesMs = cs.pipelinesMs; m_sleptWake.gpuFillMs = cs.fillMs; m_sleptWake.gpuPipelines = cs.pipelines; m_sleptWake.gpuPipelinesReused = cs.pipelinesReused; }
    m_sleptWake.spanReadMs = m_seedSplit.spanReadMs; m_sleptWake.seedOccMs = m_seedSplit.occMs; m_sleptWake.seedMs = m_seedSplit.seedMs;
    return id;
}

double WaterCoreManager::secondsToWater(const MovingSolid& b, float top) {
    constexpr double g = 9.81;
    const double bottom = static_cast<double>(b.centre.y) - static_cast<double>(glm::length(b.halfExtents));   // any orientation
    const double drop = bottom - static_cast<double>(top);
    if (drop <= 0.0) return 0.0;
    const double v = b.velocity.y;   // up is positive
    return (v + std::sqrt(v * v + 2.0 * g * drop)) / g;
}

long WaterCoreManager::sleptIndex(const glm::ivec3& lo, const glm::ivec3& hi) const {
    for (size_t i = 0; i < m_slept.size(); ++i) if (m_slept[i].lo == lo && m_slept[i].hi == hi) return static_cast<long>(i);
    return -1;
}

void WaterCoreManager::applySleptSettings(Av& av, const SleptVolume& sv) {
    // exactly what wakeSlept sets by id after its create: setPartialWake, setTallBand, setRecordTiles (if asked)
    if (av.gpuVol && m_gpu && av.gpuVol->sparse) { m_gpu->setPartialWake(*av.gpuVol, sv.partialWake); av.gpuLast.asleep = false; }
    av.tallBand = std::max(0.0f, sv.tallBandM);
    if (av.tallBand <= 0.0f && av.gpuVol && m_gpu) { m_gpu->clearTall(*av.gpuVol); av.tallReason = "off"; }
    av.tallRestY = std::numeric_limits<float>::quiet_NaN();
    if (sv.recordTiles && av.gpuVol && m_gpu && av.gpuVol->sparse) av.recordTiles = true;
}

void WaterCoreManager::dueFromBodies(WakeJob& j, const std::vector<MovingSolid>& bodies) {
    const glm::vec3 lo(j.lo), hi = glm::vec3(j.hi) + glm::vec3(1.0f);
    for (const MovingSolid& b : bodies) {
        if (!(glm::all(glm::greaterThanEqual(b.centre + b.halfExtents, lo)) && glm::all(glm::lessThanEqual(b.centre - b.halfExtents, hi)))) continue;
        const double t = secondsToWater(b, j.top);
        // The job is pumped from the first reported frame; its deadline is contact, not
        // half the fall.  The old half-time deadline forced all unfinished stages into
        // one frame while useful preparation time remained (RiverCarve: 60 ms forced
        // patch pump inside a 170 ms impact frame).
        const uint64_t due = m_physTicks + static_cast<uint64_t>(std::floor(t / m_physTickS));
        const uint64_t contact = m_physTicks + static_cast<uint64_t>(std::ceil(t / m_physTickS));
        j.dueTick = std::min(j.dueTick, due);
        j.contactTick = std::min(j.contactTick, contact);
    }
}

bool WaterCoreManager::startWakeJob(size_t i, const std::vector<MovingSolid>& bodies, const std::vector<MovingSolid>* inBoxes) {
    const SleptVolume& sv = m_slept[i];
    const std::string be = sv.backend.empty() || sv.backend == "auto" ? ((gpuReady() && (sv.transport.empty() || sv.transport == "eulerian")) ? "gpu" : "cpu") : sv.backend;
    if (m_physTickS <= 0.0 || be != "gpu" || !m_spanReader) return false;   // not paceable: today's path
    WakeJob j; j.lo = sv.lo; j.hi = sv.hi; j.sv = sv; j.startTick = m_physTicks; j.dueTick = ~0ull; j.contactTick = ~0ull;
    {   // the highest recorded water in the box: a body that can reach it can reach the water (conservative)
        std::vector<ColumnRuns> runs;
        m_spanReader(sv.lo, sv.hi, runs);
        j.top = -1e30f;
        for (const auto& c : runs) for (const auto& r : c.runs) j.top = std::max(j.top, r.topY);
        if (runs.empty()) return false;   // nothing recorded: the immediate wake finds it empty, as today
    }
    dueFromBodies(j, bodies);
    if (inBoxes) dueFromBodies(j, *inBoxes);
    if (j.dueTick <= m_physTicks) return false;   // a body is (nearly) at the water already: today's immediate wake
    auto k = std::find_if(m_kept.begin(), m_kept.end(), [&](const KeptEntry& e) { return e.lo == sv.lo && e.hi == sv.hi; });   // L3
    m_keptMem.lastWakeHit = k != m_kept.end() && m_gpu;
    if (m_keptMem.lastWakeHit) { j.keptHandle = k->handle; j.keptSlots = m_gpu->keptSlots(k->handle); m_kept.erase(k); ++m_keptMem.hits; }
    else ++m_keptMem.misses;
    m_slept[i].waking = true;
    m_paced.lastDueS = static_cast<double>(j.dueTick - m_physTicks) * m_physTickS;
    ++m_paced.started;
    m_jobs.push_back(std::move(j));
    return true;
}

void WaterCoreManager::endWakeJob(WakeJob& j) {
    if (j.av && j.av->gpuVol && m_gpu) { m_gpu->destroyVolume(j.av->gpuVol); j.av->gpuVol = nullptr; }
    j.av.reset();
    if (j.keptHandle && m_gpu) { m_gpu->releaseKept(j.keptHandle); j.keptHandle = 0; }
}

bool WaterCoreManager::runWakeStage(WakeJob& j) {
    const long si = sleptIndex(j.lo, j.hi);
    if (si < 0 || !m_slept[static_cast<size_t>(si)].waking) { ++m_paced.cancelled; endWakeJob(j); return false; }   // 42.4 item 7: loaded over, replaced
    std::string err;
    auto forget = [&](bool refused) {   // as wakeSlept: a refused or empty wake forgets the box
        if (refused) { ++m_sleptWake.refused; m_sleptWake.lastError = err; }
        m_slept.erase(m_slept.begin() + si); endWakeJob(j);
    };
    switch (j.stage) {
    case 0:   // the CPU side: grid, solver, the occupancy read
        j.av = buildCpu(j.sv.lo, j.sv.hi, j.sv.cellSize, j.sv.transport.empty() ? "eulerian" : j.sv.transport, &err,
                        j.sv.backend.empty() ? "auto" : j.sv.backend, j.sv.sweeps, 0, -1, false);
        if (!j.av) { forget(true); return false; }
        j.occRev = j.av->occRevision;
        break;
    case 1: {   // the GPU volume (on kept memory where L3 kept it)
        m_adoptForCreate = j.keptHandle; m_slotsForCreate = j.keptSlots; m_createLeavesUploadToStep = true;
        const bool ok = buildGpu(*j.av, &err);
        m_createLeavesUploadToStep = false; m_adoptForCreate = 0; m_slotsForCreate = 0;
        if (j.keptHandle && m_gpu) m_gpu->releaseKept(j.keptHandle);   // not taken: given up (no-op if taken)
        j.keptHandle = 0;
        if (!ok) { forget(true); return false; }
        break;
    }
    case 2: {   // the settings, then the seed
        applyNewVolumeDefaults(*j.av);
        applySleptSettings(*j.av, j.sv);
        const double seeded = seedAv(*j.av, &j.seeded);
        if (seeded <= 0.0) {   // 35 (A2c), as wakeSlept: not resident -> keep the box, retry; else the record is gone
            const bool unknown = std::find(j.av->occCache.begin(), j.av->occCache.end(), Occ::Unknown) != j.av->occCache.end();
            if (unknown) {
                SleptVolume& s = m_slept[static_cast<size_t>(si)];
                s.waking = false;
                s.retryAfter = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() + kSleptRetryS;
                ++m_sleptWake.deferredNotResident; endWakeJob(j); return false;
            }
            ++m_sleptWake.wokenEmpty; forget(false); return false;
        }
        break;
    }
    case 3:   // the upload's host work, then its non-blocking queue submission
        m_gpu->uploadPrepare(*j.av->gpuVol, *j.av->grid);
        m_gpu->uploadSubmit(*j.av->gpuVol, true);
        break;
    case 4:   // the first later frame that observes the upload complete
        if (!m_gpu->uploadSubmitReady(*j.av->gpuVol)) return true;
        j.av->uploadedAtStep = j.av->stepCount; ++j.av->gpuUploads; j.av->gpuDirty = false;
        break;
    default: {   // live
        if (s_paceLateForTest && m_physTicks < j.contactTick + static_cast<uint64_t>(std::ceil(0.3 / m_physTickS))) return true;   // the red: late
        // 42.3: did the world or the record change in the box since the build read them? Then the build is stale: rebuild now, at once
        bool changed = false;
        if (m_revision && m_revision() != j.occRev) {
            std::vector<SolidsChangeBox> boxes;
            if (!m_changes || j.occRev == ~0ull || !m_changes(j.occRev, boxes)) changed = true;
            else for (const SolidsChangeBox& b : boxes)
                if (glm::all(glm::lessThanEqual(b.lo, j.hi + glm::ivec3(1))) && glm::all(glm::greaterThanEqual(b.hi, j.lo - glm::ivec3(1)))) { changed = true; break; }
        }
        if (!changed) {
            std::vector<ColumnRuns> now;
            m_spanReader(j.lo, j.hi, now);
            changed = now.size() != j.seeded.size();
            for (size_t c = 0; !changed && c < now.size(); ++c) {
                const ColumnRuns &a = now[c], &b = j.seeded[c];
                changed = a.x != b.x || a.z != b.z || a.runs.size() != b.runs.size();
                for (size_t r = 0; !changed && r < a.runs.size(); ++r) changed = a.runs[r].bottomY != b.runs[r].bottomY || a.runs[r].topY != b.runs[r].topY;
            }
        }
        if (changed) {   // keep the memory (L3) and wake as today
            ++m_paced.rebuilt;
            const int h = j.av && j.av->gpuVol && m_gpu ? m_gpu->keepVolume(j.av->gpuVol) : 0;
            if (j.av) j.av->gpuVol = nullptr;
            endWakeJob(j);
            if (h) m_kept.push_back({j.lo, j.hi, h});
            m_slept[static_cast<size_t>(si)].waking = false;
            const int id = wakeSlept(static_cast<size_t>(si));
            (void)id;
            return false;
        }
        eraseSleptOverlapping(j.lo, j.hi);   // as create() did at the start of an immediate wake
        Av* raw = j.av.get();
        adopt(std::move(j.av), false);   // the defaults were applied before the seed (stage 2), as the immediate wake applies them
        raw->noSleepBefore = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() +
                             (s_wokenNoSleepSForTest >= 0.0 ? s_wokenNoSleepSForTest : kWokenNoSleepS);
        ++m_sleptWake.woken; ++m_paced.live;
        if (j.forced) ++m_paced.forcedByDeadline;
        return false;
    }
    }
    ++j.stage;
    return true;
}

void WaterCoreManager::pumpWakeJobs() {
    if (m_jobs.empty()) return;
    using JClock = std::chrono::steady_clock;
    const auto t0 = JClock::now();
    std::sort(m_jobs.begin(), m_jobs.end(), [](const WakeJob& a, const WakeJob& b) { return a.dueTick != b.dueTick ? a.dueTick < b.dueTick : a.startTick < b.startTick; });
    bool ranOne = false;
    for (size_t k = 0; k < m_jobs.size();) {
        WakeJob& j = m_jobs[k];
        const bool due = m_physTicks >= j.dueTick;
        if (due && j.stage < 5) j.forced = true;
        bool alive = true;
        // a due job runs every remaining stage now; otherwise stages run while the frame's budget lasts (at least one a frame)
        while (alive && (due || !ranOne || std::chrono::duration<double, std::milli>(JClock::now() - t0).count() < s_wakeBudgetMs)) {
            const auto ts = JClock::now();
            const int stage = j.stage;
            alive = runWakeStage(j);
            const double ms = std::chrono::duration<double, std::milli>(JClock::now() - ts).count();
            j.ms += ms; ++m_paced.stages; ranOne = true;
            m_paced.maxStageMs = std::max(m_paced.maxStageMs, ms);
            if (alive && j.stage == stage) break;   // waiting (the red's hold): no progress this frame
        }
        if (!alive) { m_paced.lastJobMs = j.ms; m_jobs.erase(m_jobs.begin() + static_cast<long>(k)); continue; }
        ++k;
    }
}

void WaterCoreManager::patchSettle(Av& av, const SleptVolume& sv, const glm::vec3& c) {
    // Every record tile in the disturbance area is seeded before held input is released, so the
    // partial wake can keep the solve local without opening a tile wall under a travelling wave.
    // Generated patches retain all live tiles until the whole patch sleeps (L11); freezing quiet
    // brick columns therefore changes solver cost, not record ownership or the drawn surface.
    setPartialWake(av.id, true);
    setTallBand(av.id, sv.tallBandM);
    setRecordTiles(av.id, true);
    av.isPatch = true; av.patchParentLo = sv.lo; av.patchParentHi = sv.hi;
    av.noSleepBefore = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count() +
                       (s_wokenNoSleepSForTest >= 0.0 ? s_wokenNoSleepSForTest : kWokenNoSleepS);
    if (av.gpuVol && m_gpu) {
        m_gpu->noteDisturbance(*av.gpuVol, c);
        // L12: tile seeding prepares the impact; it is not itself a physical disturbance. Keep
        // the patch asleep so each seed rides the cheap surface-only path instead of starting a
        // full solve whose fence the following frame must wait for.
        av.gpuVol->preparationHold = true;
        av.gpuVol->asleep = true;
        av.gpuVol->wakeAllPending = false;
        std::fill(av.gpuVol->colWake.begin(), av.gpuVol->colWake.end(), 0);
        av.gpuLast.asleep = true;
    }
    {   // 51.3: the patch's field sized now - every column is a recorded tile's (adopt marks it the record's) or a woken tile's
        // (wakeTile writes its seed), so the field is whole before the first read and the CPU fallback is skipped (surfaceFields)
        WaterSurfaceField& f = av.field;
        f.origin = av.grid->spec().origin; f.nx = av.grid->nx(); f.nz = av.grid->nz(); f.h = av.h; f.source = av.id;
        f.cols.assign(static_cast<size_t>(f.nx) * f.nz, SurfaceColumn{});
        // L11: retain the exact pre-simulation level of each record column separately. The
        // solver's first rough-bed surface already contains millimetre-scale reconstruction
        // scatter, so it cannot serve as its own quiet rendering reference.
        if (av.gpuVol && m_gpu) {
            std::vector<float> restTop(static_cast<size_t>(f.nx) * f.nz, 0.0f);
            const glm::ivec3 so = av.grid->spec().origin;
            for (const auto& [key, tops] : av.seededRunTops) {
                if (tops.empty()) continue;
                float top = tops.back();
                if (top == 0.0f) top = -0.0f;   // negative zero is the valid-at-zero sentinel
                const int x0 = std::max(0, key.first * av.per - so.x);
                const int x1 = std::min(f.nx - 1, (key.first + 1) * av.per - 1 - so.x);
                const int z0 = std::max(0, key.second * av.per - so.z);
                const int z1 = std::min(f.nz - 1, (key.second + 1) * av.per - 1 - so.z);
                for (int z = z0; z <= z1; ++z) for (int x = x0; x <= x1; ++x)
                    restTop[static_cast<size_t>(x) + static_cast<size_t>(f.nx) * z] = top;
            }
            m_gpu->setSurfaceRestTops(*av.gpuVol, restTop);
        }
    }
    const size_t q0 = av.gpuVol ? av.gpuVol->surfPending.size() : 0;
    adoptRecordedTiles(av);
    m_sleptWake.adoptQueuedColumns = av.gpuVol ? static_cast<long>(av.gpuVol->surfPending.size() - q0) : 0;   // 58.2
}

void WaterCoreManager::endPatchJob(PatchJob& j) {
    if (j.coldKept && m_gpu) { m_gpu->releaseKept(j.coldKept); j.coldKept = 0; }   // 58.3: a set built (or building) ahead, given back
    if (j.av && j.av->gpuVol && m_gpu) { m_gpu->destroyVolume(j.av->gpuVol); j.av->gpuVol = nullptr; }
    j.av.reset();
}

bool WaterCoreManager::holdForPatchJobs(const PatchHeld& h) {
    bool any = false;
    for (PatchJob& j : m_patchJobs) {
        if (j.stage > 5) continue;   // adopted (stage 6): the live volume takes it
        const glm::vec3 q = glm::clamp(h.at, glm::vec3(j.lo), glm::vec3(j.hi) + glm::vec3(1.0f));   // the sphere touches the box
        if (glm::dot(q - h.at, q - h.at) > h.radius * h.radius) continue;
        j.held.push_back(h); ++m_patchPaced.held; any = true;
        patchTrace("input_held", &j);
    }
    return any;
}

bool WaterCoreManager::runPatchStage(PatchJob& j) {
    if (sleptIndex(j.parentLo, j.parentHi) < 0) { ++m_patchPaced.cancelled; endPatchJob(j); return false; }   // the pond was replaced or loaded over
    std::string err;
    const std::string transport = j.sv.transport.empty() ? "eulerian" : j.sv.transport, backend = j.sv.backend.empty() ? "auto" : j.sv.backend;
    auto refuse = [&]() { ++m_patchPaced.refused; ++m_sleptWake.refused; m_sleptWake.lastError = err; endPatchJob(j); return false; };
    // A cold patch's pipelines and device buffers do not depend on its occupancy
    // result. Build them alongside the worker grid / staged occupancy read instead
    // of waiting until both host stages have consumed the falling body's lead time.
    auto advanceColdGpu = [&]() {
        if ((m_patchSpare && s_patchSpare.on) || !m_gpu || s_patchColdAtOnceForTest) return true;
        // The viewer can release a body before the idle prewarm has reached its
        // ready state.  Continue that same allocation as this job's cold set;
        // starting another one here duplicates roughly 1.2 GB of work and puts
        // the original contact delay straight back into the first splash.
        if (!j.coldKept && m_patchPrewarm) {
            j.coldKept = m_patchPrewarm;
            m_patchPrewarm = 0;
        }
        if (!j.pipesWarm) {
            const auto coldT = std::chrono::steady_clock::now();
            const int missing = m_gpu->warmPipelineStep(&err);
            m_patchPaced.coldMaxMs[0] = std::max(m_patchPaced.coldMaxMs[0],
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - coldT).count());
            if (missing < 0) return false;
            ++m_patchPaced.coldSteps;
            if (missing == 0) j.pipesWarm = true;
        }
        if (!j.coldKept) {
            const auto coldT = std::chrono::steady_clock::now();
            float h = 1.0f;
            if (!snapCellSize(j.sv.cellSize, &h)) { err = "invalid cell size while preparing a cold patch"; return false; }
            const int per = static_cast<int>(std::lround(1.0f / h));
            const GridSpec spec{j.lo * per, (j.hi - j.lo + glm::ivec3(1)) * per, h};
            BrickOptions bo{true, 0, false, 0, -1};
            bo.initialSlots = j.slots;
            j.coldKept = m_gpu->beginKeptAlloc(spec, bo, &err);
            m_patchPaced.coldMaxMs[1] = std::max(m_patchPaced.coldMaxMs[1],
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - coldT).count());
            if (!j.coldKept) return false;
        }
        if (!j.coldKeptReady) {
            // This allocation is already governed by the patch pump's per-frame budget.
            // Giving it only half of that budget added two otherwise empty scheduling
            // frames to RiverCarve's 30-frame fall and pushed activation past contact.
            const auto coldT = std::chrono::steady_clock::now();
            const int left = m_gpu->stepKeptAlloc(j.coldKept, s_wakeBudgetMs, &err);
            m_patchPaced.coldMaxMs[2] = std::max(m_patchPaced.coldMaxMs[2],
                std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - coldT).count());
            ++m_patchPaced.coldSteps;
            if (left < 0) { j.coldKept = 0; return false; }
            j.coldKeptReady = left == 0;
        }
        return true;
    };
    auto listPatchTiles = [&](Av& av) -> bool {
        if (j.listed) return true;
        j.listed = true;
        auto fd = [](int v, int b) { return v >= 0 ? v / b : -((-v + b - 1) / b); };
        auto recorded = [&](const std::pair<int, int>& t) { return std::find(av.recordedTileList.begin(), av.recordedTileList.end(), t) != av.recordedTileList.end(); };
        j.toWake.push_back({fd(static_cast<int>(std::floor(j.centre.x)), kRecordTile), fd(static_cast<int>(std::floor(j.centre.z)), kRecordTile)});
        auto heldStoredWater = [&](const std::pair<int, int>& tile) {
            const int x0 = tile.first * kRecordTile, x1 = x0 + kRecordTile - 1;
            const int z0 = tile.second * kRecordTile, z1 = z0 + kRecordTile - 1;
            for (const auto& [column, run] : av.recordedSurfaceRuns)
                if (column.first >= x0 && column.first <= x1 && column.second >= z0 && column.second <= z1 &&
                    run.second > run.first + 1e-4f) return true;
            return false;
        };
        // Debris can W-wake the centre between adoption and this bookkeeping.  A valid
        // already-live seed is still water; only a genuinely dry centre refuses the patch.
        if (!recorded(j.toWake.front()) && !heldStoredWater(j.toWake.front())) return false;
        const float reach = std::max(WaterCoreGpu::s_disturbanceRadiusM,
                                     WaterCoreGpu::s_disturbanceBandM + 2.0f) + 2.0f;
        for (const auto& t : av.recordedTileList) {
            const glm::vec2 tLo(static_cast<float>(t.first * kRecordTile), static_cast<float>(t.second * kRecordTile));
            const glm::vec2 tHi = tLo + glm::vec2(static_cast<float>(kRecordTile));
            if (WaterLocality::horizontalDistanceSqToBox(j.centre, tLo, tHi) <= reach * reach &&
                std::find(j.toWake.begin(), j.toWake.end(), t) == j.toWake.end()) j.toWake.push_back(t);
        }
        for (const PatchHeld& h : j.held) {
            const float r = h.radius + s_writeWakeReachM;
            for (int tz = fd(static_cast<int>(std::floor(h.at.z - r)), kRecordTile); tz <= fd(static_cast<int>(std::floor(h.at.z + r)), kRecordTile); ++tz)
                for (int tx = fd(static_cast<int>(std::floor(h.at.x - r)), kRecordTile); tx <= fd(static_cast<int>(std::floor(h.at.x + r)), kRecordTile); ++tx)
                    if (std::find(j.toWake.begin(), j.toWake.end(), std::make_pair(tx, tz)) == j.toWake.end()) j.toWake.push_back({tx, tz});
        }
        for (const auto& t : j.toWake)
            if (recorded(t) && std::find(av.pendingTileWakes.begin(), av.pendingTileWakes.end(), t) == av.pendingTileWakes.end()) av.pendingTileWakes.push_back(t);
        av.tileWakeCap = s_patchTileWakeCapForTest > 0 ? std::clamp(s_patchTileWakeCapForTest, 1, 8) : 2;
        if (av.gpuVol && m_gpu) m_gpu->noteDisturbance(*av.gpuVol, j.centre);
        patchTrace("tiles_listed", &j);
        return true;
    };
    auto beginPatchSeedWorkers = [&](Av& av) {
        auto fd = [](int v, int b) { return v >= 0 ? v / b : -((-v + b - 1) / b); };
        const float reach = std::max(WaterCoreGpu::s_disturbanceRadiusM,
                                     WaterCoreGpu::s_disturbanceBandM + 2.0f) + 2.0f;
        std::vector<std::pair<float, std::pair<int, int>>> order;
        for (int tz = fd(j.lo.z, kRecordTile); tz <= fd(j.hi.z, kRecordTile); ++tz)
            for (int tx = fd(j.lo.x, kRecordTile); tx <= fd(j.hi.x, kRecordTile); ++tx) {
                const glm::vec2 tLo(static_cast<float>(tx * kRecordTile), static_cast<float>(tz * kRecordTile));
                const glm::vec2 tHi = tLo + glm::vec2(static_cast<float>(kRecordTile));
                const float boxD2 = WaterLocality::horizontalDistanceSqToBox(j.centre, tLo, tHi);
                const glm::vec2 q = (tLo + tHi) * 0.5f - glm::vec2(j.centre.x, j.centre.z);
                if (boxD2 <= reach * reach) order.push_back({glm::dot(q, q), {tx, tz}});
            }
        std::sort(order.begin(), order.end());
        const int cap = s_patchTileWakeCapForTest > 0 ? std::clamp(s_patchTileWakeCapForTest, 1, 8) : 2;
        const int limit = static_cast<int>(order.size()) > cap && order.size() % static_cast<size_t>(cap) == 1 ? std::max(1, cap - 1) : cap;
        std::vector<std::pair<int, int>> first;
        for (int i = 0; i < limit && i < static_cast<int>(order.size()); ++i) first.push_back(order[static_cast<size_t>(i)].second);
        beginSeedPrebuilds(av, first);
        // Only the first handoff needs to be ready when stage 6 begins.  Every
        // subsequent batch is launched one batch ahead by recordTilesStep().
        // Starting two batches here created six worker threads and performed six
        // synchronous record reads in the upload frame; RiverCarve measured that
        // launch at roughly 29 ms on top of the 8 ms upload preparation.
    };
    switch (j.stage) {
    case 0: {  // create's CPU part: the grid (the last patch's, when its dims fit), the solver - the occupancy read is the next stage's
        // 58.3 item 1, the cold path: no spare grid of these dims - one allocated on a worker (12 ms on the session's first patch, live)
        // and taken as the spare once ready; this stage waits for it
        if (!advanceColdGpu()) return refuse();
        float h = 1.0f;
        if (snapCellSize(j.sv.cellSize, &h)) {
            const int per = static_cast<int>(std::lround(1.0f / h));
            const GridSpec gs{j.lo * per, (j.hi - j.lo + glm::ivec3(1)) * per, h};
            if (!j.solidAhead.valid()) {
                const size_t cells = static_cast<size_t>(gs.dims.x) * gs.dims.y * gs.dims.z;
                j.solidAhead = std::async(std::launch::async, [cells]() {
                    PatchSolidStorage p;
                    p.solver = WaterSolver::prepareSolidFields(cells);
                    p.gpu.assign(cells * 4, 0.0f);
                    return p;
                });
            }
            const bool fits = m_gridSpare && m_gridSpare->spec().dims == gs.dims && m_gridSpare->spec().h == gs.h;
            if (!s_patchColdAtOnceForTest && !fits) {
                if (!j.gridAhead.valid()) { j.gridAhead = std::async(std::launch::async, [gs]() { return std::make_unique<WaterGrid>(gs); }); ++m_patchPaced.coldGrids; }
                if (j.gridAhead.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { j.waiting = true; return true; }
                m_gridSpare = j.gridAhead.get(); m_gridSpareClear = true; m_gridSpareCursor = 0;   // new: all zero
            }
        }
        m_createKeepsSlept = true; m_gridForCreate = s_patchSpare.on || !s_patchColdAtOnceForTest; m_createSkipsOccupancy = true;
        const auto coldT = std::chrono::steady_clock::now();
        j.av = buildCpu(j.lo, j.hi, j.sv.cellSize, transport, &err, backend, j.sv.sweeps, 0, -1, true);
        m_patchPaced.coldMaxMs[3] = std::max(m_patchPaced.coldMaxMs[3],
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - coldT).count());
        m_gridForCreate = false; m_createKeepsSlept = false; m_createSkipsOccupancy = false;
        if (!j.av) return refuse();
        if (m_revision) j.av->occRevision = m_revision();   // read from here: a change during the read is re-read after adopt (refreshOccupancy)
        break;
    }
    case 1: {   // the occupancy read, kPatchOccRowsPerStage cube rows a stage (the whole 60 m box was 7-13 ms in one)
        if (!advanceColdGpu()) return refuse();
        const int rows = occupancyRows(*j.av), r1 = std::min(rows, j.occRow + kPatchOccRowsPerStage);
        readOccupancyRows(*j.av, j.occRow, r1);
        j.occRow = r1;
        if (r1 < rows) return true;   // the same stage: the next band next (this frame while the budget lasts)
        finishOccupancyRead(*j.av);
        break;
    }
    case 2: {   // the GPU volume, on the last patch's buffers where they are kept (D9's spare); its upload left to the next stages
        // 58.3 item 1, the cold path: no spare - the pipelines built one a step and the buffers a few a step into a kept set first
        // (the session's first patch built them all here in one frame: 30 ms, live), then adopted below like a spare
        if (!advanceColdGpu()) return refuse();
        if (!(m_patchSpare && s_patchSpare.on) && m_gpu && !s_patchColdAtOnceForTest && (!j.pipesWarm || !j.coldKeptReady)) {
            j.waiting = true;   // an asynchronous device-clear fence is polled once next frame, not spun on for the whole CPU budget
            return true;
        }
        m_keptMem.lastPatchAdopted = false;
        size_t slots = j.slots;
        if (j.coldKept && m_gpu) {   // 58.3: the set built ahead - every buffer of this create
            m_adoptForCreate = j.coldKept; j.coldKept = 0;
            ++m_patchPaced.coldAdopted;
            if (slots) slots = std::max(slots, m_gpu->keptSlots(m_adoptForCreate));
        } else if (m_patchSpare && s_patchSpare.on && m_gpu) {
            m_adoptForCreate = m_patchSpare; m_patchSpare = 0;
            m_keptMem.lastPatchAdopted = true; ++m_keptMem.patchSpareAdopted;
            if (slots) slots = std::max(slots, m_gpu->keptSlots(m_adoptForCreate));
        }
        m_slotsForCreate = slots; m_createLeavesUploadToStep = true; m_createKeepsSlept = true;
        const bool ok = buildGpu(*j.av, &err);
        m_createLeavesUploadToStep = false; m_createKeepsSlept = false; m_slotsForCreate = 0;
        if (m_adoptForCreate && m_gpu) m_gpu->releaseKept(m_adoptForCreate);   // not taken: given up (no-op if taken)
        m_adoptForCreate = 0;
        if (!ok) return refuse();
        // the wake's split (A2f) as the one-frame wake fills it - m_createSplit is written by buildGpu (stage 0's CPU part timed from
        // its own clock marks), so it is read here, not after stage 0
        m_sleptWake.allocMs = m_createSplit.allocMs; m_sleptWake.cells = m_createSplit.cells;
        if (m_gpu) { const auto& cs = m_gpu->lastCreateSplit(); m_sleptWake.gpuBuffersMs = cs.buffersMs; m_sleptWake.gpuPipelinesMs = cs.pipelinesMs;
                     m_sleptWake.gpuFillMs = cs.fillMs; m_sleptWake.gpuPipelines = cs.pipelines; m_sleptWake.gpuPipelinesReused = cs.pipelinesReused; }
        break;
    }
    case 3: { // the upload's host work into staging, then its non-blocking queue submission
        auto sub = std::chrono::steady_clock::now();
        m_gpu->uploadPrepare(*j.av->gpuVol, *j.av->grid, true);
        patchTrace("upload_prepared", &j, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sub).count());
        sub = std::chrono::steady_clock::now();
        m_gpu->uploadSubmit(*j.av->gpuVol, true);
        patchTrace("upload_submitted", &j, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sub).count());
        // The first exact seed batch builds while the upload fence is in flight. Later
        // batches are launched by the preceding tile handoff and receive the same lead.
        sub = std::chrono::steady_clock::now();
        beginPatchSeedWorkers(*j.av);
        patchTrace("seed_workers_started", &j, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - sub).count());
        break;
    }
    case 4:   // poll its copies and fills without waiting on the render queue
        ++m_patchPaced.uploadPolls;
        if (!m_gpu->uploadSubmitReady(*j.av->gpuVol)) {
            j.waiting = true;
            return true;
        }
        j.av->uploadedAtStep = j.av->stepCount; ++j.av->gpuUploads; j.av->gpuDirty = false;
        break;
    case 5: {   // adopted: every tile the record's (the record keeps drawing them), the settings - the volume is live but holds no water
        if (j.solidAhead.valid()) {
            if (j.solidAhead.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { j.waiting = true; return true; }
            PatchSolidStorage p = j.solidAhead.get();
            j.av->solver->adoptSolidFields(std::move(p.solver));
            if (j.av->gpuVol && p.gpu.size() == j.av->gpuVol->dCells * 4) {
                j.av->gpuVol->hostSolid = std::move(p.gpu);
                // Keep the worker-reserved capacity for the first real body, but do not
                // describe its all-zero preparation storage as a populated solid box.
                // Sparse seed residency can then zero new slots in one range instead of
                // looking up and copying four known-zero floats for every cell.
                j.av->gpuVol->hostSolid.clear();
                j.av->gpuVol->hostSolidLo = glm::ivec3(0);
                j.av->gpuVol->hostSolidHi = glm::ivec3(-1);
            }
        }
        m_createKeepsSlept = true;   // the parent pond stays slept; no draw tile goes stale (refreshBoxes)
        j.id = adopt(std::move(j.av), true);
        m_createKeepsSlept = false;
        Av* av = nullptr;
        for (auto& a : m_avs) if (a->id == j.id) av = a.get();
        if (!av) { ++m_patchPaced.cancelled; return false; }
        patchSettle(*av, j.sv, j.centre);
        break;
    }
    default: {   // live: the disturbance's own tile, then every tile the held pushes reach (wakeRecordedNear's rule), then the pushes
        // into cells. The tiles are woken by the patch's own pace (pendingTileWakes, ONE A CALL - a tile is ~5-7 ms), in stepGpu right
        // before the GPU call that carries their seed: woken here, in a frame with no water tick (live ~130 fps: every other frame) or
        // while the patch was asleep, a tile was drawn by NOBODY until the next call - the record had let it go and the patch's GPU mesh
        // did not have it yet (the owner, 2026-11-21: "squares of non rendered water")
        Av* av = nullptr;
        for (auto& a : m_avs) if (a->id == j.id) av = a.get();
        if (!av) { ++m_patchPaced.cancelled; return false; }
        auto recorded = [&](const std::pair<int, int>& t) { return std::find(av->recordedTileList.begin(), av->recordedTileList.end(), t) != av->recordedTileList.end(); };
        if (!listPatchTiles(*av)) { destroy(j.id); ++m_sleptWake.wokenEmpty; ++m_patchPaced.empty; return false; }
        j.waiting = false;
        for (const auto& t : j.toWake) if (recorded(t)) { j.waiting = true; break; }
        if (j.waiting) return true;   // pendingTileWakes itself selects the surface-only preparation call
        av->tileWakeCap = 0;
        if (av->gpuVol) { av->gpuVol->preparationHold = false; av->gpuVol->asleep = true; }
        av->gpuLast.asleep = true;
        m_patchPaced.tilesWoken += static_cast<long>(j.toWake.size());
        ++m_sleptWake.woken; ++m_patchesWoken; ++m_patchPaced.live;
        if (j.forced) ++m_patchPaced.forced;
        patchTrace("preparation_released", &j);
        for (const PatchHeld& h : j.held) {
            if (h.kind == 0) addImpulse(h.at, h.radius, h.speed, h.dir); else addRadialImpulse(h.at, h.radius, h.speed, h.upBias);
            ++m_patchPaced.applied;
        }
        m_patchPaced.lastFrames = j.frames;
        patchTrace("patch_live", &j);
        return false;
    }
    }
    ++j.stage;
    return true;
}

void WaterCoreManager::pumpPatchJobs(int mode) {
    // mode 0: a frame's pump (at least one stage a job, more while s_wakeBudgetMs lasts); 1: every job to live
    // now (a second disturbance elsewhere in its pond); 2: due jobs only (a body nearly at the water - the touch pump).
    // A due falling body holds its input, but must not disable the budget: with rendering competing for the GPU,
    // RiverCarve reached contact with several prepared-buffer clears left and force-drained 35 ms of them here.
    if (m_patchJobs.empty()) return;
    using JClock = std::chrono::steady_clock;
    const auto t0 = JClock::now();
    bool ranOne = false;
    for (size_t k = 0; k < m_patchJobs.size();) {
        PatchJob& j = m_patchJobs[k];
        const bool due = mode == 1 || m_physTicks >= j.dueTick;
        if (mode == 2 && !due) { ++k; continue; }
        if (due) j.forced = true;
        if (mode == 0) { ++j.frames; ++m_patchPaced.stageFrames[std::min(j.stage, 6)]; }
        bool alive = true;
        while (alive && (!ranOne || std::chrono::duration<double, std::milli>(JClock::now() - t0).count() < s_wakeBudgetMs)) {
            const auto ts = JClock::now();
            const int stage = j.stage;
            j.waiting = false;
            alive = runPatchStage(j);
            const double ms = std::chrono::duration<double, std::milli>(JClock::now() - ts).count();
            j.ms += ms; ++m_patchPaced.stages; ranOne = true;
            patchTrace(j.waiting ? "stage_wait" : "stage_run", &j, ms);
            if (alive && j.waiting) break;   // waiting on the patch's own calls (its tile wakes): no more this frame
            if (ms > m_patchPaced.maxStageMs) { m_patchPaced.maxStageMs = ms; m_patchPaced.maxStage = stage; }
            m_patchPaced.stageMaxMs[std::min(stage, 6)] = std::max(m_patchPaced.stageMaxMs[std::min(stage, 6)], ms);
        }
        if (!alive) { m_patchPaced.lastJobMs = j.ms; m_patchJobs.erase(m_patchJobs.begin() + static_cast<long>(k)); continue; }
        ++k;
    }
    if (ranOne) m_patchPaced.maxFrameMs = std::max(m_patchPaced.maxFrameMs, std::chrono::duration<double, std::milli>(JClock::now() - t0).count());
}

// 58 item 2 (W4's "no splash"): generated record water (the bake's spans) has no slept box, so a touch woke nothing there (54.2 step
// 0). The box a touch makes: its 8 m record tile and kGeneratedBoxTiles each side (world-aligned - no chunk enters it), clipped off any
// slept box or live volume over the same water (two parents' patches must never hold the same water: amendment B merges only one
// parent's), its y from the lowest bed to the highest surface the record holds in it (recordLake's rule)
bool WaterCoreManager::generatedBoxFor(const glm::vec3& c, float bottomY, float topY, glm::ivec3& lo, glm::ivec3& hi, bool count) {
    if (!s_generatedWake || !s_patchWake || !m_spanReader) return false;
    const int cx = static_cast<int>(std::floor(c.x)), cz = static_cast<int>(std::floor(c.z));
    auto holds = [&](const glm::ivec3& a0, const glm::ivec3& a1) {   // the touch's column, within the box's y range +1 (a slept box's touch rule)
        return cx >= a0.x && cx <= a1.x && cz >= a0.z && cz <= a1.z && bottomY <= static_cast<float>(a1.y + 2) && topY >= static_cast<float>(a0.y); };
    for (const SleptVolume& sv : m_slept) if (holds(sv.lo, sv.hi)) return false;   // a slept box's own path
    for (const auto& av : m_avs) if (holds(av->minVoxel, av->maxVoxel)) return false;   // live water: the volume takes the touch
    for (const PatchJob& j : m_patchJobs) if (holds(j.lo, j.hi)) return false;   // a patch building there
    // the touch's own column: record water the body reaches (its bottom at most 1 m over the surface - a slept box's reach)
    const int yLo = static_cast<int>(std::floor(bottomY)) - 24, yHi = static_cast<int>(std::ceil(topY)) + 8;
    if (count) ++m_genWake.checks;
    std::vector<ColumnRuns> col;
    m_spanReader(glm::ivec3(cx, yLo, cz), glm::ivec3(cx, yHi, cz), col);
    float surf = std::numeric_limits<float>::lowest();
    // Match recordReachBoxesWorld's lead exactly. Reporting a released body in the
    // reach but rejecting its generated box at the old +1 m threshold delayed
    // RiverCarve's cold patch, leaving its remaining work to contact.
    for (const auto& cr : col) for (const auto& r : cr.runs)
        if (r.bottomY <= topY && r.topY + kGeneratedWakeLeadM >= bottomY) surf = std::max(surf, r.topY);
    if (surf == std::numeric_limits<float>::lowest()) return false;   // dry here (the common case: a body over land)
    if (m_recordCurrent) {
        const glm::vec2 u = m_recordCurrent(cx, cz, surf, surf - 1.0f);
        if (glm::length(u) > kGeneratedMaxCurrent) { if (count) ++m_genWake.refusedCurrent; return false; }   // a river: its reach owns it
    }
    const int T = kRecordTile, K = kGeneratedBoxTiles;
    auto fd = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const int tx = fd(cx, T), tz = fd(cz, T);
    lo = glm::ivec3((tx - K) * T, 0, (tz - K) * T); hi = glm::ivec3((tx + K + 1) * T - 1, 0, (tz + K + 1) * T - 1);
    std::vector<ColumnRuns> runs;
    m_spanReader(glm::ivec3(lo.x, yLo, lo.z), glm::ivec3(hi.x, yHi, hi.z), runs);
    float bed = std::numeric_limits<float>::max(), top = std::numeric_limits<float>::lowest();
    for (const auto& cr : runs) for (const auto& r : cr.runs) { bed = std::min(bed, r.bottomY); top = std::max(top, r.topY); }
    if (top <= bed) return false;
    lo.y = static_cast<int>(std::floor(bed)); hi.y = static_cast<int>(std::ceil(top));
    // clipped off every box over the same water, on the touch's side, along the axis it overlaps less (amendment B's clip)
    auto clip = [&](const glm::ivec3& o0, const glm::ivec3& o1) {
        if (!(o0.x <= hi.x && o1.x >= lo.x && o0.z <= hi.z && o1.z >= lo.z && o0.y <= hi.y && o1.y >= lo.y)) return true;
        const int ox = std::min(hi.x, o1.x) - std::max(lo.x, o0.x) + 1, oz = std::min(hi.z, o1.z) - std::max(lo.z, o0.z) + 1;
        if (ox <= oz) { if (cx < o0.x) hi.x = o0.x - 1; else lo.x = o1.x + 1; }
        else          { if (cz < o0.z) hi.z = o0.z - 1; else lo.z = o1.z + 1; }
        return hi.x >= lo.x && hi.z >= lo.z;
    };
    bool room = true;
    for (int pass = 0; pass < 4 && room; ++pass) {   // a clip only shrinks the box - a few passes settle it
        for (const SleptVolume& sv : m_slept) if (room) room = clip(sv.lo, sv.hi);
        for (const auto& av : m_avs) if (room) room = clip(av->minVoxel, av->maxVoxel);
        for (const PatchJob& j : m_patchJobs) if (room) room = clip(j.lo, j.hi);
    }
    if (!room || cx < lo.x || cx > hi.x || cz < lo.z || cz > hi.z) { if (count) ++m_genWake.refusedOverlap; return false; }
    return true;
}

int WaterCoreManager::makeGeneratedBox(const glm::vec3& c, float bottomY, float topY) {
    glm::ivec3 lo, hi;
    if (!generatedBoxFor(c, bottomY, topY, lo, hi)) return -1;
    SleptVolume sv;
    sv.lo = lo; sv.hi = hi; sv.cellSize = kWaterCellSizeM; sv.transport = "eulerian"; sv.backend = "gpu"; sv.sweeps = 0;
    sv.partialWake = true; sv.recordTiles = true; sv.tallBandM = s_tallBandDefault; sv.generated = true;
    m_slept.push_back(sv);
    ++m_genWake.made;
    return static_cast<int>(m_slept.size()) - 1;
}

void WaterCoreManager::dropIdleGeneratedBoxes() {
    for (size_t i = m_slept.size(); i-- > 0;) {
        const SleptVolume& sv = m_slept[i];
        if (!sv.generated || sv.waking) continue;
        bool used = false;
        for (const auto& av : m_avs) if (av->isPatch && av->patchParentLo == sv.lo && av->patchParentHi == sv.hi) { used = true; break; }
        for (const PatchJob& j : m_patchJobs) if (!used && j.parentLo == sv.lo && j.parentHi == sv.hi) used = true;
        if (used) continue;
        m_slept.erase(m_slept.begin() + static_cast<long>(i));   // its water is the record's (a patch wrote it back): nothing to keep
        ++m_genWake.dropped;
    }
}

std::vector<int> WaterCoreManager::wakeSleptTouching(const std::vector<MovingSolid>& bodies, const std::vector<MovingSolid>* inBoxes) {
    std::vector<int> ids;
    for (WakeJob& j : m_jobs) { dueFromBodies(j, bodies); if (inBoxes) dueFromBodies(j, *inBoxes); }   // 42.3: the deadline only comes forward
    if (s_generatedWake && s_wakeOnTouch) {   // 58 item 2: a body on generated record water - a box over it, woken below as any slept box
        int checks = 0;
        for (const MovingSolid& b : bodies) {
            if (checks >= kGeneratedChecksPerCall) break;
            const glm::vec3 c = b.centre;
            bool covered = false;   // a box (made this call or before) already holds its column: no second read
            for (const SleptVolume& sv : m_slept)
                if (c.x >= sv.lo.x && c.x < sv.hi.x + 1 && c.z >= sv.lo.z && c.z < sv.hi.z + 1) { covered = true; break; }
            if (covered) continue;
            ++checks;
            makeGeneratedBox(c, c.y - b.halfExtents.y, c.y + b.halfExtents.y);
        }
    }
    // 39.4: with a test delay a touched pond keeps waking after its body has gone (step 2 would finish a wake it started), so an
    // empty body list still runs the loop
    if (!s_wakeOnTouch || m_slept.empty() || (bodies.empty() && s_wakeDelaySForTest <= 0.0)) { pumpWakeJobs(); dropIdleGeneratedBoxes(); return ids; }
    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    for (size_t i = m_slept.size(); i-- > 0;) {
        if (m_slept[i].waking) continue;   // L4: a paced wake is building it (its deadline was taken above)
        if (m_slept[i].retryAfter > nowS) continue;   // 35: deferred (its chunks were not resident) - not yet
        const glm::vec3 lo(m_slept[i].lo);
        glm::vec3 hi = glm::vec3(m_slept[i].hi) + glm::vec3(1.0f);
        // A generated box is created from the expanded record reach specifically so its
        // cold patch can start while debris is still falling. Keep that lead in this
        // second overlap test; using the ordinary slept-box +1 m bound here silently
        // threw away the first ~0.2 s after RiverCarve's sign-off release.
        if (m_slept[i].generated) hi.y += kGeneratedWakeLeadM - 1.0f;
        if (farRecordDryForTest(glm::vec2(lo.x, lo.z), glm::vec2(hi.x, hi.z))) continue;   // 40.1 item 7 TEST: L5's red
        bool touched = false;
        glm::vec3 touchAt(0.0f);
        for (const MovingSolid& b : bodies)
            if (glm::all(glm::greaterThanEqual(b.centre + b.halfExtents, lo)) && glm::all(glm::lessThanEqual(b.centre - b.halfExtents, hi))) { touched = true; touchAt = b.centre; break; }
        if (touched && s_wakeDelaySForTest <= 0.0) {   // 51 S2: a patch round every body touching a pond bigger than a patch (not paced: at once)
            bool patched = false;
            for (const MovingSolid& b : bodies) {
                if (!(glm::all(glm::greaterThanEqual(b.centre + b.halfExtents, lo)) && glm::all(glm::lessThanEqual(b.centre - b.halfExtents, hi)))) continue;
                const int pid = wakePatch(i, b.centre);
                if (pid < 0) break;
                patched = true;
                if (pid > 0 && std::find(ids.begin(), ids.end(), pid) == ids.end()) ids.push_back(pid);
            }
            if (patched) continue;
        }
        if (m_slept[i].generated) continue;   // 58 item 2: a generated box only wakes patches (woken whole it would leave a box for good)
        (void)touchAt;
        if (s_wakeDelaySForTest > 0.0) {
            if (touched && m_slept[i].touchedAt < 0.0) m_slept[i].touchedAt = nowS;
            touched = m_slept[i].touchedAt >= 0.0 && nowS - m_slept[i].touchedAt >= s_wakeDelaySForTest;
        }
        if (!touched) continue;
        if (s_wakePace && s_wakeDelaySForTest <= 0.0) {   // L4 (42): paced - built over frames, live before the bodies reach the water
            if (startWakeJob(i, bodies, inBoxes)) continue;
            ++m_paced.immediate;   // no time to pace (a body at the water) or not paceable: today's wake
        }
        const int id = wakeSlept(i); if (id) ids.push_back(id);
    }
    // 58.3: a patch building where a body is falling (made this call or before) is due
    // when the body reaches the water (with no physics clock, now). Ordinary frame pumps
    // use the full fall to prepare it; only contact forces unfinished work.
    if (!m_patchJobs.empty()) {
        auto dueFrom = [&](const std::vector<MovingSolid>& bs) {
            for (PatchJob& j : m_patchJobs) {
                const glm::vec3 lo(j.lo), hi = glm::vec3(j.hi) + glm::vec3(1.0f);
                for (const MovingSolid& b : bs) {
                    if (!(glm::all(glm::greaterThanEqual(b.centre + b.halfExtents, lo)) && glm::all(glm::lessThanEqual(b.centre - b.halfExtents, hi)))) continue;
                    const float eta = static_cast<float>(secondsToWater(b, j.top));
                    j.dueTick = std::min(j.dueTick, m_physTickS > 0.0 ? m_physTicks + static_cast<uint64_t>(std::floor(eta / m_physTickS)) : 0ull);
                    if (j.lastProbeTick != m_physTicks) {
                        j.lastProbeTick = m_physTicks;
                        patchTrace("body_probe", &j, 0.0, &b, eta);
                        if (!j.contactSeen && b.centre.y - b.halfExtents.y <= j.top) {
                            j.contactSeen = true;
                            patchTrace("body_contact", &j, 0.0, &b, eta);
                        }
                    }
                    break;
                }
            }
        };
        dueFrom(bodies); if (inBoxes) dueFrom(*inBoxes);
        pumpPatchJobs(2);
    }
    pumpWakeJobs();   // a job that goes live returns no id here (it is not this frame's touch); water_av_list shows it
    dropIdleGeneratedBoxes();   // 58 item 2
    return ids;
}

std::vector<int> WaterCoreManager::wakeSleptNear(const glm::vec3& c, float radius) {
    std::vector<int> ids;
    if (s_generatedWake && s_wakeOnTouch) makeGeneratedBox(c, c.y - radius, c.y + radius);   // 58 item 2: a push on generated record water
    if (!s_wakeOnTouch || m_slept.empty()) return ids;
    const double nowS = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    for (size_t i = m_slept.size(); i-- > 0;) {
        if (m_slept[i].retryAfter > nowS) continue;   // 35: deferred (its chunks were not resident) - not yet
        const glm::vec3 lo(m_slept[i].lo), hi = glm::vec3(m_slept[i].hi) + glm::vec3(1.0f);
        if (farRecordDryForTest(glm::vec2(lo.x, lo.z), glm::vec2(hi.x, hi.z))) continue;   // 40.1 item 7 TEST: L5's red
        const glm::vec3 q = glm::clamp(c, lo, hi);
        if (glm::length(q - c) > radius) continue;
        if (m_slept[i].waking) {   // L4: a blast never waits - the paced wake is due now
            for (WakeJob& j : m_jobs) if (j.lo == m_slept[i].lo && j.hi == m_slept[i].hi) j.dueTick = 0;
            continue;
        }
        {   const int pid = wakePatch(i, c); if (pid >= 0) { if (pid) ids.push_back(pid); continue; } }   // 51 S2: a patch round the blast
        if (m_slept[i].generated) continue;   // 58 item 2: patches only
        const int id = wakeSlept(i); if (id) ids.push_back(id);
    }
    pumpWakeJobs();
    dropIdleGeneratedBoxes();   // 58 item 2 (a refused or held wake leaves no box)
    return ids;
}

double WaterCoreManager::recordLake(const glm::ivec3& lo, const glm::ivec3& hi, float bottomY, float topY, const SleptVolume& settings, long* unwritten) {
    if (!m_spanWriter || topY <= bottomY) return -1.0;
    std::vector<ColumnRuns> runs;
    for (int z = lo.z; z <= hi.z; ++z) for (int x = lo.x; x <= hi.x; ++x) {
        ColumnRuns c; c.x = x; c.z = z;
        ColumnRun r; r.bottomY = bottomY; r.topY = topY; r.mass = static_cast<double>(topY - bottomY);
        c.runs.push_back(r);
        runs.push_back(std::move(c));
    }
    long un = 0, chunks = 0;
    writeSpans(runs, bottomY, topY, &un, &chunks);
    if (unwritten) *unwritten = un;
    SleptVolume sv = settings;
    sv.cellSize = kWaterCellSizeM;   // one simulated-water model; caller settings cannot reintroduce a legacy lattice
    sv.lo = glm::ivec3(lo.x, static_cast<int>(std::floor(bottomY)), lo.z); sv.hi = glm::ivec3(hi.x, static_cast<int>(std::ceil(topY)), hi.z);
    eraseSleptOverlapping(sv.lo, sv.hi);
    m_slept.push_back(sv);
    buildRecordTilesNow(sv.lo, sv.hi);
    const double cols = static_cast<double>(hi.x - lo.x + 1) * static_cast<double>(hi.z - lo.z + 1);
    return cols * static_cast<double>(topY - bottomY) - static_cast<double>(un) * static_cast<double>(topY - bottomY);
}

std::string WaterCoreManager::serializeSlept() const {
    nlohmann::json boxes = nlohmann::json::array();
    for (const SleptVolume& s : m_slept)
        if (!s.generated) boxes.push_back({{"lo", {s.lo.x, s.lo.y, s.lo.z}}, {"hi", {s.hi.x, s.hi.y, s.hi.z}}, {"cellSize", s.cellSize}, {"transport", s.transport},
                         {"backend", s.backend}, {"sweeps", s.sweeps}, {"partialWake", s.partialWake}, {"recordTiles", s.recordTiles},
                         {"tallBandM", s.tallBandM}});
    return nlohmann::json{{"v", 1}, {"boxes", boxes}}.dump();
}

bool WaterCoreManager::loadSlept(const std::string& text) {
    m_slept.clear();   // a load is the world's state: whatever the last world remembered is not this world's (35, the world switch)
    m_sleptLoad = SleptLoadStats{};
    if (text.empty()) return true;   // a world saved before 35, or with no slept pond
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) { m_sleptLoad.error = "water_slept is not JSON"; return false; }
    const auto* boxes = j.contains("boxes") && j["boxes"].is_array() ? &j["boxes"] : nullptr;
    if (j.value("v", 0) != 1) {   // a format this build does not know: take nothing rather than guess at its fields
        m_sleptLoad.skipped = boxes ? static_cast<long>(boxes->size()) : 0;
        m_sleptLoad.error = "water_slept version " + std::to_string(j.value("v", 0)) + " unknown (this build reads 1)";
        return false;
    }
    if (!boxes) return true;
    for (const auto& b : *boxes) {
        auto ivec = [&](const char* k, glm::ivec3& out) {
            if (!b.contains(k) || !b[k].is_array() || b[k].size() != 3) return false;
            for (int i = 0; i < 3; ++i) { if (!b[k][i].is_number_integer()) return false; out[i] = b[k][i].get<int>(); }
            return true;
        };
        SleptVolume s;
        float snapped = 0.0f;
        if (!b.is_object() || !ivec("lo", s.lo) || !ivec("hi", s.hi)) { ++m_sleptLoad.skipped; continue; }
        // an inverted box would wake into create()'s min/max of its corners - a different box than the one that slept
        if (glm::any(glm::greaterThan(s.lo, s.hi))) { ++m_sleptLoad.skipped; continue; }
        // Accept known legacy pitches so old saves load, then migrate every restored box to the canonical 1/8 m model.
        if (!snapCellSize(b.value("cellSize", 0.0f), &snapped)) { ++m_sleptLoad.skipped; continue; }
        (void)snapped;
        s.cellSize = kWaterCellSizeM;
        s.transport = b.value("transport", std::string("eulerian"));
        s.backend = b.value("backend", std::string("auto"));
        s.sweeps = b.value("sweeps", 0);
        s.partialWake = b.value("partialWake", true);
        s.recordTiles = b.value("recordTiles", false);
        s.tallBandM = b.value("tallBandM", 0.0f);
        m_slept.push_back(std::move(s));
        ++m_sleptLoad.restored;
    }
    return true;
}

WaterCoreManager::WorldWriteBack WaterCoreManager::writeBackAll() {
    WorldWriteBack out;
    std::vector<int> ids;
    for (const auto& a : m_avs) ids.push_back(a->id);
    for (int id : ids) {
        const Av* av = volumeById(id);
        if (!av) continue;
        const double recorded = av->recordedM3;   // its recorded tiles are in the record already
        const WriteBackRecord rec = sleep(id, true);
        if (!rec.ok) { ++out.failed; out.error = rec.error; continue; }
        ++out.volumes;
        out.storedM3 += rec.massStored + recorded;
        out.heldLostM3 += rec.heldMass;   // forced: held columns are not written and the volume goes - that water is gone
        out.unwrittenColumns += rec.unwrittenColumns;
    }
    return out;   // the caller logs a loss (heldLostM3, unwrittenColumns) - this file does not log
}

WaterCoreManager::WorldReset WaterCoreManager::resetWorld() {
    const auto t0 = std::chrono::steady_clock::now();
    WorldReset out;
    if (s_resetWorldOffForTest) return out;
    for (WakeJob& j : m_jobs) { endWakeJob(j); ++out.jobs; }   // half-built volumes and the kept sets they took
    m_jobs.clear();
    for (PatchJob& j : m_patchJobs) { endPatchJob(j); ++out.jobs; }   // 58.3: patches half built (an adopted one goes with the volumes below)
    m_patchJobs.clear();
    // 58 (found reading 57.8's code): a patch handing back to the record belongs to the world being left - its held tiles are
    // dropped (never switched into the next world's record) and its volume freed, paced
    for (Retiring& r : m_retiring) { if (r.av && r.av->gpuVol && m_gpu) m_gpu->destroyVolume(r.av->gpuVol, true); if (r.av) r.av->gpuVol = nullptr; ++out.volumes; }
    m_retiring.clear(); m_recordStats.retiring = 0;
    std::vector<int> ids;
    for (const auto& a : m_avs) ids.push_back(a->id);
    for (int id : ids) {
        if (destroy(id)) ++out.volumes;
    }
    m_pool.clear();
    m_dropletDraw.clear();
    if (m_gpu) for (const KeptEntry& k : m_kept) m_gpu->releaseKept(k.handle);
    releasePatchSpare(); m_gridSpare.reset(); m_gridSpareClear = false;   // 58 item 1
    out.kept = static_cast<int>(m_kept.size());
    m_kept.clear();
    out.slept = static_cast<int>(m_slept.size());
    m_slept.clear(); m_sleptLoad = SleptLoadStats{}; m_autoSlept.clear();
    out.bodies = static_cast<int>(m_bodies.size());
    m_bodies.clear();
    m_rippleBodies.clear();
    m_riverLayer.reset(); m_riverSlot = -1; m_riverRecRev = ~0ull; m_riverRec = RiverRippleRecord{};   // 54.4: another world's river
    m_solidHold.clear();
    // the record's caches: another world's columns must never answer for this one (the residency hash is not trusted with a full swap)
    m_recordCols.clear(); ++m_recordGen;
    m_recordChanged.clear(); m_resGlobalSeen = 0;
    out.recordTiles = static_cast<int>(m_recordTiles.size());
    m_recordTiles.clear(); m_recordBoxes.clear(); ++m_recordRevision; m_recordOccSeen = ~0ull;
    m_skin.clear();   // 51.4: no summary of another world answers here (the editor replaces the generator source)
    m_fields.clear();   // no pointer into a destroyed volume or tile survives
    m_motionSeen.clear(); m_motionPrevTops.clear(); ++m_fieldBumps;
    m_tickAccum = 0.0;
    ++m_worldResets;
    out.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return out;
}

void WaterCoreManager::markWritten(Av& av, const glm::vec3* wakeCentre, float wakeRadius) {
    av.solver->wake();
    av.gpuDirty = true; av.gpuLast.asleep = false;
    if (av.gpuVol && m_gpu) {
        if (wakeCentre) {   // 26.31: the columns the write touched (grid cells), the margin grows round them
            const glm::vec3 c = *wakeCentre / av.h - glm::vec3(av.grid->spec().origin);
            const float r = wakeRadius / av.h + 1.0f;
            m_gpu->wakeBox(*av.gpuVol, glm::ivec3(glm::floor(c - glm::vec3(r))), glm::ivec3(glm::floor(c + glm::vec3(r))));
        } else m_gpu->wakeAll(*av.gpuVol);
    }
}

bool WaterCoreManager::setRecordTiles(int id, bool on) {
    for (auto& av : m_avs) {
        if (av->id != id) continue;
        if (!av->gpuVol || !m_gpu || !av->gpuVol->sparse) return false;
        av->recordTiles = on;   // off: nothing new records; tiles in the record wake as the water reaches them, as before
        return true;
    }
    return false;
}

// §27 W1b - THE TILE LIFE CYCLE (docs/WaterCore.md 27.10). A tile is 8 x 8 m and world-aligned. A GPU brick is 8 cells wide,
// so an 8 m tile spans exactly `per` brick columns: 8 in the production 1/8 m lattice, 9 when reading a legacy 1/9 m volume.
// It therefore records and wakes whole bricks and whole world columns. Brick-box column bx is world brick bx + (origin - o) / 8.
namespace {
int floorDivI(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }
constexpr int kTileVoxels = 8;
}

bool WaterCoreManager::tileBricks(const Av& av, int tx, int tz, glm::ivec2& bLo, glm::ivec2& bHi) const {
    const auto& vol = *av.gpuVol;
    const glm::ivec3 so = av.grid->spec().origin;
    const int offX = (so.x - vol.o.x) / 8, offZ = (so.z - vol.o.z) / 8;   // the world brick of brick-box column 0
    const int tileBrickColumns = av.per;
    bLo = glm::ivec2(std::max(0, tx * tileBrickColumns - offX), std::max(0, tz * tileBrickColumns - offZ));
    bHi = glm::ivec2(std::min(vol.bn.x - 1, tx * tileBrickColumns + tileBrickColumns - 1 - offX),
                     std::min(vol.bn.z - 1, tz * tileBrickColumns + tileBrickColumns - 1 - offZ));
    return bHi.x >= bLo.x && bHi.y >= bLo.y;
}

bool WaterCoreManager::wakeTileAtForTest(int id, float x, float z) {
    for (auto& a : m_avs) if (a->id == id && a->gpuVol && m_gpu) {
        const std::pair<int, int> t(floorDivI(static_cast<int>(std::floor(x)), kTileVoxels), floorDivI(static_cast<int>(std::floor(z)), kTileVoxels));
        if (std::find(a->recordedTileList.begin(), a->recordedTileList.end(), t) == a->recordedTileList.end()) return false;
        return wakeTile(*a, t.first, t.second, 'T');
    }
    return false;
}

bool WaterCoreManager::columnRecorded(const Av& av, int wx, int wz) const {
    if (!av.gpuVol || av.recordedTileList.empty()) return false;
    const std::pair<int, int> t(floorDivI(wx, kTileVoxels), floorDivI(wz, kTileVoxels));
    return std::find(av.recordedTileList.begin(), av.recordedTileList.end(), t) != av.recordedTileList.end();
}

void WaterCoreManager::recordTilesStep(Av& av, float seconds, bool stepFollows) {
    if (!av.gpuVol || !m_gpu || !av.gpuVol->bricked || !av.gpuVol->sparse) return;
    auto& vol = *av.gpuVol;
    const glm::ivec3 so = av.grid->spec().origin;
    const int offX = (so.x - vol.o.x) / 8, offZ = (so.z - vol.o.z) / 8;
    const int tileBrickColumns = av.per;
    // 1. wakes first (a recorded tile the awake margin or a wake box reached) - even with recording off, nothing stays stranded
    const std::vector<int> wakes = m_gpu->takeRecordedWakes(vol);
    if (!stepFollows && !s_tileWakeWithoutCallForTest) {   // 58.3: no call after this one - a tile woken here is drawn by nobody until one runs; queued, the volume steps next tick
        for (int c : wakes) {
            const std::pair<int, int> t{floorDivI(c % vol.bn.x + offX, tileBrickColumns), floorDivI(c / vol.bn.x + offZ, tileBrickColumns)};
            if (std::find(av.pendingTileWakes.begin(), av.pendingTileWakes.end(), t) == av.pendingTileWakes.end()) av.pendingTileWakes.push_back(t);
            av.tileAskedAt.emplace(t, m_gpu->callsSubmitted(vol));   // 58.3 measurement
        }
    } else if (!wakes.empty() || !av.pendingTileWakes.empty()) {
        std::set<std::pair<int, int>> tiles(av.pendingTileWakes.begin(), av.pendingTileWakes.end());   // + the wakes 51.3's pace held back
        const std::set<std::pair<int, int>> deferredTiles = tiles;   // §50 W1g measurement: the cause ('L' deferred, 'M' the margin)
        for (int c : wakes) tiles.insert({floorDivI(c % vol.bn.x + offX, tileBrickColumns), floorDivI(c / vol.bn.x + offZ, tileBrickColumns)});
        // 51.3: nearest a live disturbance first. Ordinary moving water uses
        // s_tileWakesPerCall; a preparation job supplies its own bounded cap.
        std::vector<std::pair<float, std::pair<int, int>>> order;
        for (const auto& t : tiles) {
            if (std::find(av.recordedTileList.begin(), av.recordedTileList.end(), t) == av.recordedTileList.end()) continue;
            if (s_noMarginWakeForTest && !deferredTiles.count(t)) continue;
            float d2 = 0.0f;
            if (!vol.discCentres.empty()) {
                d2 = 1e30f;
                const glm::vec2 mid((t.first + 0.5f) * kTileVoxels * av.per - so.x, (t.second + 0.5f) * kTileVoxels * av.per - so.z);   // volume-local cells
                for (const glm::vec2& c : vol.discCentres) { const glm::vec2 q = mid - c; d2 = std::min(d2, glm::dot(q, q)); }
            }
            order.push_back({d2, t});
        }
        std::sort(order.begin(), order.end());
        av.pendingTileWakes.clear();
        int woke = 0;
        const int wakeCap = std::max(1, av.tileWakeCap > 0 ? av.tileWakeCap : s_tileWakesPerCall);
        const uint64_t callNow = m_gpu->callsSubmitted(vol);
        // 58.3: these wakes run right before this volume's call (stepGpu) - their seeds ride it (no blocking submission each)
        struct DeferScope { bool& f; DeferScope(bool& x, bool on) : f(x) { f = on; } ~DeferScope() { f = false; } } deferScope(m_seedDefer, !s_recordAfterStepForTest);
        // L13: the exact batch clears each selected tile rectangle separately, so nearest-first
        // tiles no longer need to form one bounding rectangle or an adjacent pair.
        std::vector<std::pair<int, int>> next;
        // Do not strand one expensive unpaired seed at the end (21 at cap four becomes
        // 3 + 4 + 4 + 4 + 4 + 2, rather than five batches of four plus one).
        const int selectionLimit = static_cast<int>(order.size()) > wakeCap && order.size() % static_cast<size_t>(wakeCap) == 1
            ? std::max(1, wakeCap - 1) : wakeCap;
        for (int i = 0; i < selectionLimit && i < static_cast<int>(order.size()); ++i) next.push_back(order[static_cast<size_t>(i)].second);
        // Launch N+1 before joining/seeding N. Its CPU seed construction then overlaps
        // the current device handoff instead of becoming a join in the next frame.
        const int remain = static_cast<int>(order.size()) - static_cast<int>(next.size());
        const int aheadLimit = remain > wakeCap && static_cast<size_t>(remain) % static_cast<size_t>(wakeCap) == 1 ? std::max(1, wakeCap - 1) : wakeCap;
        std::vector<std::pair<int, int>> ahead;
        for (int i = 0; i < aheadLimit && i < remain; ++i) ahead.push_back(order[next.size() + static_cast<size_t>(i)].second);
        beginSeedPrebuilds(av, ahead);
        auto prepT = std::chrono::steady_clock::now();
        auto prepLap = [&](int k) { const auto n = std::chrono::steady_clock::now(); s_tilePhases.prep[k] = std::chrono::duration<double, std::milli>(n - prepT).count(); s_tilePhases.prepMax[k] = std::max(s_tilePhases.prepMax[k], s_tilePhases.prep[k]); prepT = n; };
        prebuildSeeds(av, next);   // the pure CPU seeds build side by side
        prepLap(0);
        seedCachedTileBatch(av, next);
        prepLap(1);
        for (const auto& t : next) {
            av.tileAskedAt.emplace(t, callNow);   // 58.3 measurement: the first ask (kept while it waits)
            if (wakeTile(av, t.first, t.second, deferredTiles.count(t) ? 'L' : 'M')) {
                ++woke;
                const long waited = static_cast<long>(callNow - av.tileAskedAt[t]);
                s_tilePhases.askWaitMaxCalls = std::max(s_tilePhases.askWaitMaxCalls, waited);
                if (waited > 0) ++s_tilePhases.askWaitedWakes;
            }
            av.tileAskedAt.erase(t);
        }
        prepLap(2);
        for (const auto& [d2, t] : order) {
            if (std::find(next.begin(), next.end(), t) == next.end()) av.pendingTileWakes.push_back(t);
        }
        prepLap(3);
    }
    if (!av.recordTiles || !vol.partialWake || !m_spanWriter || !m_spanReader) return;
    // 2. tiles frozen long enough record - never with droplets in flight for this volume (they land into cells)
    if (m_pool.anyFor(av.id)) return;
    const size_t nc = static_cast<size_t>(vol.bn.x) * vol.bn.z;
    // a body asleep as a WHOLE (its own sleep test - a still pond placed flat sleeps in ~0.5 s, before the per-column freeze has
    // run) is frozen everywhere; otherwise the per-column freeze says which columns are
    const bool wholeAsleep = vol.asleep;
    if (!wholeAsleep && vol.colFrozen.size() != nc) return;
    // 66 L11: a generated patch is one bounded disturbance, not a collection of
    // independently disposable squares. Returning even a quiet outer tile turns its
    // columns into record walls. The exact RiverCarve trace did that eleven times from
    // 9.42 s onward while 154 columns were still awake, matching the detached marks in
    // the rejected clip. Keep every live tile until the patch's physical solve is quiet;
    // the normal whole-patch handoff can then retire it without changing a boundary
    // underneath moving water. Ordinary persistent ponds and reaches keep their existing
    // incremental tile lifecycle.
    if (av.isPatch) return;
    // frozen this long, in SECONDS of the water's time (the freeze test already held restTicks); counted in ticks it ran at the
    // frame rate live - a 2 s wait recorded tiles after 0.3-0.8 s at 400 fps
    const float needSeconds = s_recordAfterS;
    const int tx0 = floorDivI(offX, tileBrickColumns), tx1 = floorDivI(offX + vol.bn.x - 1, tileBrickColumns);
    const int tz0 = floorDivI(offZ, tileBrickColumns), tz1 = floorDivI(offZ + vol.bn.z - 1, tileBrickColumns);
    int done = 0;
    // §50 W1g.1: a tile records only when none of its 8 neighbours holds an awake (stored, not frozen) column. Recorded beside awake
    // water, the water's margin woke it again 0-4 s later - a host seed and a record each time (13-27 ms), one tile 6 records and 7
    // wakes in 60 s, a lake that never settled (50.6). Held, it stays frozen bricks: the margin's wake is then the GPU's own, no host
    // work. Cost only: frozen and recorded columns are both walls to the awake water (27.13). A body asleep as a whole is quiet
    // everywhere (its per-column flags may be stale): no neighbour test.
    std::map<std::pair<int, int>, bool> awakeTile;
    auto tileAwake = [&](int tx, int tz) {
        const auto it = awakeTile.find({tx, tz});
        if (it != awakeTile.end()) return it->second;
        bool awake = false;
        glm::ivec2 bLo, bHi;
        if (tileBricks(av, tx, tz, bLo, bHi))
            for (int bz = bLo.y; bz <= bHi.y && !awake; ++bz) for (int bx = bLo.x; bx <= bHi.x && !awake; ++bx) {
                const size_t c = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
                if (vol.colFrozen[c] || (!vol.colRecorded.empty() && vol.colRecorded[c])) continue;
                for (int by = 0; by < vol.bn.y && !awake; ++by) awake = vol.map[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)] >= 2;
            }
        awakeTile[{tx, tz}] = awake;
        return awake;
    };
    int held = 0;
    for (int tz = tz0; tz <= tz1 && done < kRecordTilesPerStep; ++tz) for (int tx = tx0; tx <= tx1 && done < kRecordTilesPerStep; ++tx) {
        if (std::find(av.recordedTileList.begin(), av.recordedTileList.end(), std::make_pair(tx, tz)) != av.recordedTileList.end()) continue;
        glm::ivec2 bLo, bHi;
        if (!tileBricks(av, tx, tz, bLo, bHi)) continue;
        bool any = false, ok = true;
        for (int bz = bLo.y; bz <= bHi.y && ok; ++bz) for (int bx = bLo.x; bx <= bHi.x && ok; ++bx) {
            const size_t c = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            if (!vol.colRecorded.empty() && vol.colRecorded[c]) { ok = false; break; }
            bool stored = false;
            for (int by = 0; by < vol.bn.y && !stored; ++by) stored = vol.map[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)] >= 2;
            if (!stored) continue;
            any = true;
            if (!wholeAsleep && !vol.colFrozen[c]) ok = false;
        }
        float& frozenFor = av.tileFrozenSeconds[{tx, tz}];
        if (!ok || !any) { frozenFor = 0.0f; continue; }
        frozenFor += std::max(seconds, 0.0f);
        if (frozenFor < needSeconds) continue;
        // a pump in the tile keeps it awake (its water is placed into cells); a body near it too (it displaces cells)
        const glm::ivec3 wLo(tx * kTileVoxels * av.per, 0, tz * kTileVoxels * av.per), wHi = wLo + glm::ivec3(kTileVoxels * av.per - 1, 0, kTileVoxels * av.per - 1);
        bool blocked = false;
        for (const SourceSpec& s : av.solver->sources()) {
            const glm::ivec3 w = so + s.cell;
            if (w.x >= wLo.x && w.x <= wHi.x && w.z >= wLo.z && w.z <= wHi.z) { blocked = true; break; }
        }
        for (const auto& [bid, centre] : m_solidHold) {
            if (centre.x >= tx * kTileVoxels - 2.0f && centre.x <= tx * kTileVoxels + kTileVoxels + 2.0f &&
                centre.z >= tz * kTileVoxels - 2.0f && centre.z <= tz * kTileVoxels + kTileVoxels + 2.0f) { blocked = true; break; }
        }
        if (blocked) continue;
        if (!wholeAsleep && !s_recordIgnoresNeighboursForTest) {
            bool nbrAwake = false;
            for (int dz = -1; dz <= 1 && !nbrAwake; ++dz) for (int dx = -1; dx <= 1 && !nbrAwake; ++dx)
                if ((dx != 0 || dz != 0) && tileAwake(tx + dx, tz + dz)) nbrAwake = true;
            if (nbrAwake) { ++held; continue; }   // waits, frozen; its frozen time keeps counting
        }
        if (recordTile(av, tx, tz)) { ++done; frozenFor = 0.0f; }
    }
    av.tilesHeldByNeighbours = held;
}

void WaterCoreManager::adoptRecordedTiles(Av& av) {
    if (!av.gpuVol || !m_gpu || !m_spanReader) return;
    auto& vol = *av.gpuVol;
    const int tx0 = floorDivI(av.minVoxel.x, kTileVoxels), tx1 = floorDivI(av.maxVoxel.x, kTileVoxels);
    const int tz0 = floorDivI(av.minVoxel.z, kTileVoxels), tz1 = floorDivI(av.maxVoxel.z, kTileVoxels);
    const bool fieldOk = av.field.cols.size() == static_cast<size_t>(av.field.nx) * av.field.nz;
    std::vector<std::pair<glm::ivec2, glm::ivec2>> rects;   // 51.3d: every tile's columns in one residency pass + one submission
    auto ta = std::chrono::steady_clock::now();   // 58: adopt's parts
    auto taLap = [&](const char* n) { const auto t = std::chrono::steady_clock::now(); WaterHostProfile::add(n, std::chrono::duration<double, std::milli>(t - ta).count()); ta = t; };
    for (int tz = tz0; tz <= tz1; ++tz) for (int tx = tx0; tx <= tx1; ++tx) {
        glm::ivec2 bLo, bHi;
        if (!tileBricks(av, tx, tz, bLo, bHi)) continue;
        if (std::find(av.recordedTileList.begin(), av.recordedTileList.end(), std::make_pair(tx, tz)) != av.recordedTileList.end()) continue;
        const glm::ivec3 vLo(std::max(av.minVoxel.x, tx * kTileVoxels), av.minVoxel.y, std::max(av.minVoxel.z, tz * kTileVoxels));
        const glm::ivec3 vHi(std::min(av.maxVoxel.x, tx * kTileVoxels + kTileVoxels - 1), av.maxVoxel.y, std::min(av.maxVoxel.z, tz * kTileVoxels + kTileVoxels - 1));
        std::vector<ColumnRuns> runs;
        m_spanReader(vLo, vHi, runs);
        rememberRecordedSurface(av, vLo, vHi, runs);
        double m = 0.0;
        for (const auto& c : runs) for (const auto& r : c.runs) m += static_cast<double>(r.topY - r.bottomY);
        rects.push_back({bLo, bHi});
        av.recordedTileList.push_back({tx, tz});
        av.recordedM3 += m;
    }
    taLap("adopt.1 span reads");
    m_gpu->setColumnsRecorded(vol, rects, vol.preparationHold);
    taLap("adopt.2 GPU columns recorded");
    if (fieldOk) for (size_t i = av.recordedTileList.size() - rects.size(); i < av.recordedTileList.size(); ++i)
        markRecordedColumns(av, av.recordedTileList[i].first, av.recordedTileList[i].second);
    taLap("adopt.3a mark");
    // 58.2: the marked tiles' rows copied as runs (queueTileSurface one column at a time was 130k entries for a patch, sorted again
    // in its first step)
    if (fieldOk && av.gpuVol && m_gpu && WaterCoreGpu::s_gpuSurface) {
        const WaterSurfaceField& f = av.field;
        const glm::ivec3 so = av.grid->spec().origin;
        for (size_t i = av.recordedTileList.size() - rects.size(); i < av.recordedTileList.size(); ++i) {
            const int tx = av.recordedTileList[i].first, tz = av.recordedTileList[i].second;
            const int x0 = std::max(0, tx * kTileVoxels * av.per - so.x), x1 = std::min(f.nx - 1, (tx + 1) * kTileVoxels * av.per - 1 - so.x);
            const int z0 = std::max(0, tz * kTileVoxels * av.per - so.z), z1 = std::min(f.nz - 1, (tz + 1) * kTileVoxels * av.per - 1 - so.z);
            if (x1 >= x0 && z1 >= z0) m_gpu->queueSurfaceRows(*av.gpuVol, f, x0, z0, x1 + 1, z1 + 1);
        }
    }
    taLap("adopt.3b queue surface rows");
    av.field.version = (1ull << 62) + (++m_fieldBumps);
}

bool WaterCoreManager::recordTile(Av& av, int tx, int tz) {
    auto& vol = *av.gpuVol;
    const auto t0 = std::chrono::steady_clock::now();
    glm::ivec2 bLo, bHi;
    if (!tileBricks(av, tx, tz, bLo, bHi)) return false;
    auto tl = t0;
    auto lap = [&](double* last, double* mx, int k) { const auto n = std::chrono::steady_clock::now(); last[k] = std::chrono::duration<double, std::milli>(n - tl).count(); mx[k] = std::max(mx[k], last[k]); tl = n; };   // 27.19 measurement
    auto& P = s_tilePhases;
    WaterGrid g(GridSpec{glm::ivec3(0), glm::ivec3(1), av.h});
    if (!m_gpu->readColumns(vol, bLo, bHi, g)) return false;
    lap(P.rec, P.recMax, 0);
    for (int z = 0; z < g.nz(); ++z) for (int y = 0; y < g.ny(); ++y) for (int x = 0; x < g.nx(); ++x)
        if (g.occ(x, y, z) == Occ::Unknown && g.f(x, y, z) > 0.0f) return false;   // the 5.1 hold rule: not over unknown ground
    std::vector<ColumnRuns> runs;
    const WriteBackStats st = columnRunsFromGrid(g, nullptr, runs);
    if (st.thinDropped + st.filmJoined > 1e-6) return false;   // a film too thin to be a run: not at rest (A11 keeps it now, but a tile still waits for it to drain)
    av.lastRecordSpreadMm = st.spreadMmMax;   // §27 W1b measurement: how far from flat the tile was inside a 1 m column when it recorded
    av.recordSpreadMmMax = std::max(av.recordSpreadMmMax, st.spreadMmMax);
    if (s_measureRecordJump) {   // the jump a wake will make: the record woken as a wake would, against the surface the tile had
        WaterGrid sg(g.spec());
        for (int z = 0; z < g.nz(); ++z) for (int y = 0; y < g.ny(); ++y) for (int x = 0; x < g.nx(); ++x) sg.occ(x, y, z) = g.occ(x, y, z);
        seedGridFromRuns(sg, runs);
        WaterSurfaceField had, back; extractSurfaceField(g, had); extractSurfaceField(sg, back);
        float jump = 0.0f;
        for (size_t c = 0; c < had.cols.size() && c < back.cols.size(); ++c) {
            const int ra = static_cast<int>(had.cols[c].runs + 0.5f), rb = static_cast<int>(back.cols[c].runs + 0.5f);
            if (ra > 0 && rb > 0) jump = std::max(jump, std::abs(had.cols[c].top[std::min(ra, kSurfaceMaxRuns) - 1] - back.cols[c].top[std::min(rb, kSurfaceMaxRuns) - 1]));
        }
        av.recordJumpMmMax = std::max(av.recordJumpMmMax, 1000.0f * jump);
    }
    lap(P.rec, P.recMax, 1);
    const float yLo = static_cast<float>(av.minVoxel.y), yHi = static_cast<float>(av.maxVoxel.y + 1);
    const glm::ivec3 vLo(std::max(av.minVoxel.x, tx * kTileVoxels), av.minVoxel.y, std::max(av.minVoxel.z, tz * kTileVoxels));
    const glm::ivec3 vHi(std::min(av.maxVoxel.x, tx * kTileVoxels + kTileVoxels - 1), av.maxVoxel.y, std::min(av.maxVoxel.z, tz * kTileVoxels + kTileVoxels - 1));
    std::vector<ColumnRuns> prior;
    auto hpMs = [](std::chrono::steady_clock::time_point a) { return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - a).count(); };   // 58
    auto tp = std::chrono::steady_clock::now();
    m_spanReader(vLo, vHi, prior);
    anchorRunsToPrior(av, runs);
    WaterHostProfile::add("record.2a prior spans read", hpMs(tp)); tp = std::chrono::steady_clock::now();
    long unwritten = 0, chunks = 0;
    writeSpans(runs, yLo, yHi, &unwritten, &chunks);
    WaterHostProfile::add("record.2b spans written", hpMs(tp)); tp = std::chrono::steady_clock::now();
    if (unwritten > 0) {   // a non-resident chunk: put back what was there, keep the tile in cells
        long u2 = 0, c2 = 0; writeSpans(prior, yLo, yHi, &u2, &c2);
        return false;
    }
    rememberRecordedSurface(av, vLo, vHi, runs);
    std::vector<WaterBodyTable::ColumnMass> before, written;
    for (const auto& c : prior) { WaterBodyTable::ColumnMass m; m.x = c.x; m.z = c.z; for (const auto& r : c.runs) m.mass += static_cast<double>(r.topY - r.bottomY); before.push_back(m); }
    double stored = 0.0;
    for (const auto& c : runs) { if (c.runs.empty()) continue; WaterBodyTable::ColumnMass m; m.x = c.x; m.z = c.z; for (const auto& r : c.runs) { m.mass += static_cast<double>(r.topY - r.bottomY); m.top = std::max(m.top, r.topY); } written.push_back(m); stored += m.mass; }
    m_bodies.credit(written, before, m_bakeBodyAt);
    WaterHostProfile::add("record.2c bodies credited", hpMs(tp));
    lap(P.rec, P.recMax, 2);
    m_gpu->setColumnsRecorded(vol, bLo, bHi);
    lap(P.rec, P.recMax, 3);
    av.recordedTileList.push_back({tx, tz});
    av.recordedM3 += stored;
    av.tileMassMovedCall = m_gpu->callsSubmitted(vol);   // 51.3
    ++av.tilesRecorded;
    av.gpuStale = true;   // the grid mirror re-reads: the tile's cells are gone from the volume
    // the volume stops drawing the tile's columns: the record draws them (built here, this frame) - 27.16: marked the record's
    // (runs -1), never cleared to dry - dry, the live water beside the tile walled them off until the volume's next step (a dark
    // line swept across the pond as its tiles recorded; a pond asleep as a whole never steps again)
    { const auto td = std::chrono::steady_clock::now(); buildRecordTilesNow(vLo, vHi); WaterHostProfile::add("record.4a tiles built", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - td).count()); }   // 58
    const auto tMark = std::chrono::steady_clock::now();
    if (s_handoverRevertForTest & 1) {   // TEST ONLY: the 27.16 red control - cleared to dry
        const glm::ivec3 o = g.spec().origin - av.grid->spec().origin;
        for (int z = 0; z < g.nz(); ++z) for (int x = 0; x < g.nx(); ++x) {
            const int fx = o.x + x, fz = o.z + z;
            if (fx >= 0 && fz >= 0 && fx < av.field.nx && fz < av.field.nz && av.field.cols.size() == static_cast<size_t>(av.field.nx) * av.field.nz)
                av.field.cols[static_cast<size_t>(fx) + static_cast<size_t>(av.field.nx) * fz] = SurfaceColumn{};
        }
    } else if (av.field.cols.size() == static_cast<size_t>(av.field.nx) * av.field.nz) {   // 29 S1
        markRecordedColumns(av, tx, tz);
        const auto tq = std::chrono::steady_clock::now();
        WaterHostProfile::add("record.4b mark columns", std::chrono::duration<double, std::milli>(tq - tMark).count());   // 58
        queueTileSurface(av, tx, tz);
        WaterHostProfile::add("record.4c queue surface", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tq).count());
    }
    av.field.version = (1ull << 62) + (++m_fieldBumps);
    lap(P.rec, P.recMax, 4); ++P.recN;
    av.lastRecordMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    logTileEvent(av, tx, tz, 'R', av.lastRecordMs);
    return true;
}

void WaterCoreManager::logTileEvent(Av& av, int tx, int tz, char cause, double ms) {
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    double& at = av.tileChangedAt[{tx, tz}];
    if (s_tileEventLog && av.gpuVol) {
        const auto& vol = *av.gpuVol;
        int nbrs = 0;   // neighbouring tiles holding a stored column that is not frozen
        for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dz == 0) continue;
            glm::ivec2 bLo, bHi;
            if (!tileBricks(av, tx + dx, tz + dz, bLo, bHi)) continue;
            bool awake = false;
            for (int bz = bLo.y; bz <= bHi.y && !awake; ++bz) for (int bx = bLo.x; bx <= bHi.x && !awake; ++bx) {
                const size_t c = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
                if (vol.colFrozen.size() <= c || vol.colFrozen[c] || (!vol.colRecorded.empty() && vol.colRecorded[c])) continue;
                for (int by = 0; by < vol.bn.y && !awake; ++by) awake = vol.map[static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * (by + static_cast<size_t>(vol.bn.y) * bz)] >= 2;
            }
            nbrs += awake ? 1 : 0;
        }
        TileEvent e; e.t = now; e.vol = av.id; e.tx = tx; e.tz = tz; e.cause = cause; e.sinceS = at > 0.0 ? static_cast<float>(now - at) : -1.0f; e.awakeNbrs = nbrs; e.ms = ms;
        if (s_tileEvents.size() < 20000) s_tileEvents.push_back(e);
    }
    at = now;
}

namespace {
// 58.10: equal in everything seedGridFromRuns reads (the column, held, each run's bottom and top)
bool sameSeedRuns(const std::vector<ColumnRuns>& a, const std::vector<ColumnRuns>& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        const ColumnRuns& p = a[i];
        const ColumnRuns& q = b[i];
        if (p.x != q.x || p.z != q.z || p.held != q.held || p.runs.size() != q.runs.size()) return false;
        for (size_t k = 0; k < p.runs.size(); ++k)
            if (p.runs[k].bottomY != q.runs[k].bottomY || p.runs[k].topY != q.runs[k].topY) return false;
    }
    return true;
}
}

bool WaterCoreManager::tileSeedBox(const Av& av, int tx, int tz, glm::ivec3& vLo, glm::ivec3& vHi, int& x0, int& x1, int& z0, int& z1) const {
    const glm::ivec3 so = av.grid->spec().origin, n(av.grid->nx(), av.grid->ny(), av.grid->nz());
    vLo = glm::ivec3(std::max(av.minVoxel.x, tx * kTileVoxels), av.minVoxel.y, std::max(av.minVoxel.z, tz * kTileVoxels));
    vHi = glm::ivec3(std::min(av.maxVoxel.x, tx * kTileVoxels + kTileVoxels - 1), av.maxVoxel.y, std::min(av.maxVoxel.z, tz * kTileVoxels + kTileVoxels - 1));
    // the tile's cells in the volume (world-aligned tile, clipped to the box)
    x0 = std::max(0, tx * kTileVoxels * av.per - so.x); x1 = std::min(n.x - 1, (tx + 1) * kTileVoxels * av.per - 1 - so.x);
    z0 = std::max(0, tz * kTileVoxels * av.per - so.z); z1 = std::min(n.z - 1, (tz + 1) * kTileVoxels * av.per - 1 - so.z);
    return x1 >= x0 && z1 >= z0;
}

void WaterCoreManager::buildTileSeed(Av& av, const std::vector<ColumnRuns>& runs, int x0, int x1, int z0, int z1, std::unique_ptr<WaterGrid>& g, WaterSurfaceField& sf,
                                     WaterCoreGpu::SeedNeed* need) {
    const glm::ivec3 so = av.grid->spec().origin;
    const int ny = av.grid->ny();
    g = std::make_unique<WaterGrid>(GridSpec{so + glm::ivec3(x0, 0, z0), glm::ivec3(x1 - x0 + 1, ny, z1 - z0 + 1), av.h});
    // 58.3: a row at a time (both grids are x-fastest: idx(x0..x1, y, z) is one run) - a per-cell idx() was ~0.9 ms of a tile wake
    for (int z = z0; z <= z1; ++z) for (int y = 0; y < ny; ++y) {
        const size_t src = av.grid->idx(x0, y, z);
        std::copy(av.occCache.begin() + static_cast<long>(src), av.occCache.begin() + static_cast<long>(src) + (x1 - x0 + 1), g->occData().begin() + static_cast<long>(g->idx(0, y, z - z0)));
    }
    seedGridFromRuns(*g, runs);   // 27.9: level-filled into the air cells
    extractSurfaceField(*g, sf);
    // L11: the quiet rendering reference is the record's stored level, not the surface reconstructed
    // from the rough-bed seed.  The latter already contains the millimetre-scale scatter this reference
    // is meant to distinguish from a real impact.  A record column owns `per x per` solver columns.
    const int per = std::max(1, static_cast<int>(std::lround(1.0f / av.h)));
    for (const ColumnRuns& col : runs) {
        if (col.held || col.runs.empty()) continue;
        // A tile may have crossed the live/record representation before it wakes again.  The
        // volume's seed anchor is the level originally read from the record; prefer it over a
        // later reconstructed record run when it is available.
        const auto anchored = av.seededRunTops.find({col.x, col.z});
        float storedTop = anchored != av.seededRunTops.end() && !anchored->second.empty()
            ? anchored->second.back() : col.runs.back().topY;
        if (storedTop == 0.0f) storedTop = -0.0f;
        const int sx0 = std::max(0, col.x * per - g->spec().origin.x);
        const int sx1 = std::min(sf.nx - 1, (col.x + 1) * per - 1 - g->spec().origin.x);
        const int sz0 = std::max(0, col.z * per - g->spec().origin.z);
        const int sz1 = std::min(sf.nz - 1, (col.z + 1) * per - 1 - g->spec().origin.z);
        for (int z = sz0; z <= sz1; ++z) for (int x = sx0; x <= sx1; ++x) {
            SurfaceColumn& c = sf.cols[static_cast<size_t>(x) + static_cast<size_t>(sf.nx) * z];
            const int n = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
            if (n > 0) c.pad1 = storedTop;
        }
    }
    if (std::getenv("WATER_LAKE_FAST")) {
        float padLo = std::numeric_limits<float>::infinity(), padHi = -std::numeric_limits<float>::infinity();
        for (const SurfaceColumn& c : sf.cols) if (c.pad1 != 0.0f) {
            padLo = std::min(padLo, c.pad1); padHi = std::max(padHi, c.pad1);
        }
        std::printf("    seed surface %d,%d %dx%d stored top %.6f..%.6f\n",
                    g->spec().origin.x, g->spec().origin.z, sf.nx, sf.nz, padLo, padHi);
    }
    if (need && av.gpuVol && av.gpuVol->bricked) {
        WaterCoreGpu::seedNeedWalk(*av.gpuVol, *g, *need);   // reads the volume's geometry only
    }
}

void WaterCoreManager::beginSeedPrebuilds(Av& av, const std::vector<std::pair<int, int>>& tiles) {
    if (!s_seedPrefetch || !m_spanReader || !av.grid || tiles.empty()) return;
    // This is speculative work.  Refreshing the whole patch here duplicated the
    // staged occupancy read and cost 28 ms in RiverCarve while chunks were still
    // changing.  The consuming wake refreshes occupancy and compares occGen; any
    // prebuild made stale by an intervening edit is rejected and rebuilt there.
    const glm::ivec3 so = av.grid->spec().origin, dims(av.grid->nx(), av.grid->ny(), av.grid->nz());
    struct Work { Av::SeedCache c; int x0 = 0, x1 = -1, z0 = 0, z1 = -1; };
    std::vector<Work> work;
    for (const auto& t : tiles) {
        bool have = false;
        for (const auto& c : av.seedCache)
            have = have || (c.tx == t.first && c.tz == t.second && c.occGen == av.occGen && c.origin == so && c.dims == dims);
        for (const auto& a : av.seedAhead) have = have || std::find(a.tiles.begin(), a.tiles.end(), t) != a.tiles.end();
        if (have) continue;
        glm::ivec3 vLo(0), vHi(0); int x0 = 0, x1 = -1, z0 = 0, z1 = -1;
        if (!tileSeedBox(av, t.first, t.second, vLo, vHi, x0, x1, z0, z1)) continue;
        Work w; w.c.tx = t.first; w.c.tz = t.second; w.c.origin = so; w.c.dims = dims; w.c.occGen = av.occGen;
        m_spanReader(vLo, vHi, w.c.runs);   // record access stays on the manager thread
        w.x0 = x0; w.x1 = x1; w.z0 = z0; w.z1 = z1; work.push_back(std::move(w));
    }
    // Four bounded workers, rather than one thread per tile. Twenty-one simultaneous
    // builders starved uploadPrepare and turned its 8 ms frame into 27 ms.
    const size_t workers = std::min<size_t>(4, work.size());
    for (size_t lane = 0; lane < workers; ++lane) {
        std::vector<Work> laneWork;
        for (size_t i = lane; i < work.size(); i += workers) laneWork.push_back(std::move(work[i]));
        Av::SeedAhead ahead;
        for (const Work& w : laneWork) ahead.tiles.push_back({w.c.tx, w.c.tz});
        ahead.job = std::async(std::launch::async, [this, &av, laneWork = std::move(laneWork)]() mutable {
            std::vector<Av::SeedCache> out; out.reserve(laneWork.size());
            for (Work& w : laneWork) {
                buildTileSeed(av, w.c.runs, w.x0, w.x1, w.z0, w.z1, w.c.g, w.c.sf, &w.c.need);
                out.push_back(std::move(w.c));
            }
            return out;
        });
        av.seedAhead.push_back(std::move(ahead));
    }
}

void WaterCoreManager::collectSeedPrebuilds(Av& av, bool waitAll, const std::vector<std::pair<int, int>>* required) {
    for (size_t i = 0; i < av.seedAhead.size();) {
        auto& a = av.seedAhead[i];
        bool needed = waitAll;
        if (!needed && required) for (const auto& t : a.tiles)
            if (std::find(required->begin(), required->end(), t) != required->end()) { needed = true; break; }
        if (!needed && a.job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) { ++i; continue; }
        std::vector<Av::SeedCache> done = a.job.get();
        for (auto& c : done) {
            av.seedCache.erase(std::remove_if(av.seedCache.begin(), av.seedCache.end(), [&](const Av::SeedCache& e) {
                return e.tx == c.tx && e.tz == c.tz;
            }), av.seedCache.end());
            av.seedCache.push_back(std::move(c));
            ++s_seedPrefetchStats.parallelBuilt;
        }
        av.seedAhead.erase(av.seedAhead.begin() + static_cast<long>(i));
    }
}

void WaterCoreManager::prebuildSeeds(Av& av, const std::vector<std::pair<int, int>>& tiles) {
    if (!s_seedPrefetch || !m_spanReader || !av.grid || tiles.size() < 2) return;
    collectSeedPrebuilds(av, false, &tiles);
    const auto t0 = std::chrono::steady_clock::now();
    refreshOccupancy(av);   // the wakes refresh too: unchanged, occGen holds and they use these
    const glm::ivec3 so = av.grid->spec().origin, dims(av.grid->nx(), av.grid->ny(), av.grid->nz());
    std::vector<Av::SeedCache> built;
    struct Box { int x0 = 0, x1 = -1, z0 = 0, z1 = -1; };
    std::vector<Box> boxes;
    for (const auto& t : tiles) {
        bool have = false;
        for (const auto& c : av.seedCache) have = have || (c.tx == t.first && c.tz == t.second && c.occGen == av.occGen && c.origin == so && c.dims == dims);
        if (have) continue;
        glm::ivec3 vLo(0), vHi(0);
        Box b;
        if (!tileSeedBox(av, t.first, t.second, vLo, vHi, b.x0, b.x1, b.z0, b.z1)) continue;
        Av::SeedCache c;
        c.tx = t.first; c.tz = t.second; c.origin = so; c.dims = dims; c.occGen = av.occGen;
        m_spanReader(vLo, vHi, c.runs);   // the record read on this thread
        built.push_back(std::move(c)); boxes.push_back(b);
    }
    if (built.size() < 2) return;   // one seed: nothing to run side by side (its wake builds it)
    std::vector<std::future<void>> jobs;
    for (size_t i = 1; i < built.size(); ++i)
        jobs.push_back(std::async(std::launch::async, [this, &av, &built, &boxes, i]() { buildTileSeed(av, built[i].runs, boxes[i].x0, boxes[i].x1, boxes[i].z0, boxes[i].z1, built[i].g, built[i].sf, &built[i].need); }));
    buildTileSeed(av, built[0].runs, boxes[0].x0, boxes[0].x1, boxes[0].z0, boxes[0].z1, built[0].g, built[0].sf, &built[0].need);
    for (auto& j : jobs) j.get();
    // a stale entry for one of these tiles would be found first by the wake: dropped
    for (const auto& c : built)
        av.seedCache.erase(std::remove_if(av.seedCache.begin(), av.seedCache.end(), [&](const Av::SeedCache& e) { return e.tx == c.tx && e.tz == c.tz; }), av.seedCache.end());
    for (auto& c : built) av.seedCache.push_back(std::move(c));
    s_seedPrefetchStats.parallelBuilt += static_cast<long>(boxes.size());
    s_seedPrefetchStats.parallelMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

bool WaterCoreManager::seedCachedTileBatch(Av& av, const std::vector<std::pair<int, int>>& tiles) {
    if (!m_gpu || !av.gpuVol || tiles.size() < 2) return false;
    const glm::ivec3 volumeOrigin = av.grid->spec().origin;
    const glm::ivec3 volumeDims(av.grid->nx(), av.grid->ny(), av.grid->nz());
    std::vector<Av::SeedCache*> cache(tiles.size(), nullptr);
    std::vector<std::pair<glm::ivec2, glm::ivec2>> rects(tiles.size());
    for (size_t k = 0; k < tiles.size(); ++k) {
        for (auto& c : av.seedCache) if (c.tx == tiles[k].first && c.tz == tiles[k].second) { cache[k] = &c; break; }
        if (!cache[k] || !cache[k]->g || cache[k]->deviceSeeded || cache[k]->origin != volumeOrigin || cache[k]->dims != volumeDims ||
            cache[k]->occGen != av.occGen || !tileBricks(av, tiles[k].first, tiles[k].second, rects[k].first, rects[k].second)) return false;
    }
    // The record can be edited between a speculative prefetch and its wake.  This pair was
    // built in this call, but retain the exactness rule here so the batching helper is safe
    // for any future caller too.
    for (size_t k = 0; k < tiles.size(); ++k) {
        glm::ivec3 vLo(0), vHi(0); int x0 = 0, x1 = -1, z0 = 0, z1 = -1;
        if (!tileSeedBox(av, tiles[k].first, tiles[k].second, vLo, vHi, x0, x1, z0, z1)) return false;
        std::vector<ColumnRuns> now;
        if (m_spanReader) m_spanReader(vLo, vHi, now);
        if (!sameSeedRuns(cache[k]->runs, now)) return false;
    }
    std::vector<WaterGrid> grids;
    std::vector<const WaterCoreGpu::SeedNeed*> needs;
    grids.reserve(cache.size()); needs.reserve(cache.size());
    for (Av::SeedCache* c : cache) {
        if (s_seedPrefetchCorruptForTest && c->g)
            for (float& f : c->g->fData()) if (f > 0.0f) f = 0.0f;   // TEST ONLY: corrupt at the actual batched-consumption point
        grids.push_back(std::move(*c->g));
        needs.push_back(&c->need);
    }
    m_gpu->seedColumnBatch(*av.gpuVol, std::move(grids), rects,
                           m_seedDefer && !s_seedDeferOffForTest, needs);
    for (Av::SeedCache* c : cache) { c->g.reset(); c->deviceSeeded = true; }
    return true;
}

bool WaterCoreManager::prefetchTileSeeds() {
    if (!s_seedPrefetch || !m_spanReader) return false;
    const auto t0 = std::chrono::steady_clock::now();
    for (auto& avp : m_avs) {
        Av& av = *avp;
        if (av.backend != "gpu" || !av.gpuVol || !av.grid || !av.recordTiles || av.recordedTileList.empty()) continue;
        if (av.gpuVol->asleep && av.pendingTileWakes.empty()) continue;   // nothing moving: no wake is coming
        const glm::ivec3 so = av.grid->spec().origin, dims(av.grid->nx(), av.grid->ny(), av.grid->nz());
        auto recorded = [&](const std::pair<int, int>& t) { return std::find(av.recordedTileList.begin(), av.recordedTileList.end(), t) != av.recordedTileList.end(); };
        // stale seeds first (the occupancy or the box changed, the tile no longer recorded): never used, so dropped
        av.seedCache.erase(std::remove_if(av.seedCache.begin(), av.seedCache.end(), [&](const Av::SeedCache& c) {
            const bool stale = c.occGen != av.occGen || c.origin != so || c.dims != dims || !recorded({c.tx, c.tz});
            if (stale) ++s_seedPrefetchStats.dropped;
            return stale;
        }), av.seedCache.end());
        auto cached = [&](const std::pair<int, int>& t) {
            for (const auto& c : av.seedCache) if (c.tx == t.first && c.tz == t.second) return true;
            return false;
        };
        // the wake's own order (51.3): nearest a live disturbance first - the tiles the waves reach next
        const auto& discs = av.gpuVol->discCentres;
        auto dist2 = [&](const std::pair<int, int>& t) {
            if (discs.empty()) return 0.0f;
            const glm::vec2 mid((t.first + 0.5f) * kTileVoxels * av.per - so.x, (t.second + 0.5f) * kTileVoxels * av.per - so.z);   // volume-local cells
            float d2 = 1e30f;
            for (const glm::vec2& c : discs) { const glm::vec2 q = mid - c; d2 = std::min(d2, glm::dot(q, q)); }
            return d2;
        };
        // the tile: a queued wake first, else the nearest recorded tile with a tile beside it that is not recorded (awake water)
        std::pair<int, int> pick{0, 0};
        bool have = false;
        float pickD2 = 0.0f;
        for (const auto& t : av.pendingTileWakes) if (recorded(t) && !cached(t)) { pick = t; have = true; break; }
        if (!have) {
            const int tx0 = floorDivI(av.minVoxel.x, kTileVoxels), tx1 = floorDivI(av.maxVoxel.x, kTileVoxels);
            const int tz0 = floorDivI(av.minVoxel.z, kTileVoxels), tz1 = floorDivI(av.maxVoxel.z, kTileVoxels);
            const std::set<std::pair<int, int>> rec(av.recordedTileList.begin(), av.recordedTileList.end());
            for (const auto& t : av.recordedTileList) {
                if (cached(t)) continue;
                bool awakeBeside = false;
                for (int dz = -1; dz <= 1 && !awakeBeside; ++dz) for (int dx = -1; dx <= 1 && !awakeBeside; ++dx) {
                    if (dx == 0 && dz == 0) continue;
                    const int nx = t.first + dx, nz = t.second + dz;
                    if (nx < tx0 || nx > tx1 || nz < tz0 || nz > tz1) continue;
                    awakeBeside = !rec.count({nx, nz});
                }
                if (!awakeBeside) continue;
                const float d2 = dist2(t);
                if (!have || d2 < pickD2) { pick = t; pickD2 = d2; have = true; }
            }
        }
        if (!have) continue;
        if (static_cast<int>(av.seedCache.size()) >= kSeedCacheMax) {   // full: the farthest seed gives way to a nearer tile
            size_t far = 0;
            for (size_t i = 1; i < av.seedCache.size(); ++i) if (dist2({av.seedCache[i].tx, av.seedCache[i].tz}) > dist2({av.seedCache[far].tx, av.seedCache[far].tz})) far = i;
            if (dist2({av.seedCache[far].tx, av.seedCache[far].tz}) <= dist2(pick)) continue;
            av.seedCache.erase(av.seedCache.begin() + static_cast<long>(far));
            ++s_seedPrefetchStats.dropped;
        }
        glm::ivec3 vLo(0), vHi(0);
        int x0 = 0, x1 = -1, z0 = 0, z1 = -1;
        if (!tileSeedBox(av, pick.first, pick.second, vLo, vHi, x0, x1, z0, z1)) continue;
        // the cache is read as it stands (no refresh here: a refresh that changes it bumps occGen, and the wake then builds its own)
        Av::SeedCache c;
        c.tx = pick.first; c.tz = pick.second; c.origin = so; c.dims = dims; c.occGen = av.occGen;
        m_spanReader(vLo, vHi, c.runs);
        buildTileSeed(av, c.runs, x0, x1, z0, z1, c.g, c.sf, &c.need);
        av.seedCache.push_back(std::move(c));
        ++s_seedPrefetchStats.built;
        s_seedPrefetchStats.lastMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        s_seedPrefetchStats.maxMs = std::max(s_seedPrefetchStats.maxMs, s_seedPrefetchStats.lastMs);
        return true;   // one a frame
    }
    return false;
}

bool WaterCoreManager::wakeTile(Av& av, int tx, int tz, char cause) {
    auto& vol = *av.gpuVol;
    const auto t0 = std::chrono::steady_clock::now();
    glm::ivec2 bLo, bHi;
    if (!tileBricks(av, tx, tz, bLo, bHi)) return false;
    glm::ivec3 vLo(0), vHi(0);
    int x0 = 0, x1 = -1, z0 = 0, z1 = -1;
    if (!tileSeedBox(av, tx, tz, vLo, vHi, x0, x1, z0, z1)) return false;
    auto tl = t0;
    auto lap = [&](double* last, double* mx, int k) { const auto n = std::chrono::steady_clock::now(); last[k] = std::chrono::duration<double, std::milli>(n - tl).count(); mx[k] = std::max(mx[k], last[k]); tl = n; };   // 27.19 measurement
    auto& P = s_tilePhases;
    std::vector<ColumnRuns> runs;
    if (m_spanReader) m_spanReader(vLo, vHi, runs);
    if (std::getenv("WATER_LAKE_FAST")) {
        size_t intervals = 0;
        for (const ColumnRuns& c : runs) intervals += c.runs.size();
        std::printf("    wake av %d parent %d,%d..%d,%d tile %d,%d cause %c: %zu wet columns, %zu intervals, %zu recorded tiles, %zu pending\n",
                    av.id, av.patchParentLo.x, av.patchParentLo.z, av.patchParentHi.x, av.patchParentHi.z,
                    tx, tz, cause, runs.size(), intervals, av.recordedTileList.size(), av.pendingTileWakes.size());
    }
    lap(P.wake, P.wakeMax, 0);
    refreshOccupancy(av);
    for (const ColumnRuns& c : runs) {
        const auto key = std::make_pair(c.x, c.z);
        const auto oldBottoms = av.seededRunBottoms.find(key);
        const auto oldTops = av.seededRunTops.find(key);
        const auto oldHashes = av.seededRunBedHashes.find(key);
        if (oldBottoms != av.seededRunBottoms.end() && oldTops != av.seededRunTops.end() && oldHashes != av.seededRunBedHashes.end())
            continue;   // a tile may record and wake repeatedly; only its first record geometry is the patch's anchor
        auto& bottoms = av.seededRunBottoms[key]; bottoms.clear();
        auto& tops = av.seededRunTops[key]; tops.clear();
        auto& hashes = av.seededRunBedHashes[key]; hashes.clear();
        for (const ColumnRun& r : c.runs) { bottoms.push_back(r.bottomY); tops.push_back(r.topY); hashes.push_back(runBedHash(av, c.x, c.z, r.bottomY)); }
    }
    // 58.10: a seed built ahead (prefetchTileSeeds) is used only when the grid's spec, its occupancy and the runs are the ones it was
    // built from - the seed is a pure function of those three, so it is the grid this wake would build (bit for bit)
    std::unique_ptr<WaterGrid> g;
    WaterSurfaceField sf;
    WaterCoreGpu::SeedNeed need;   // 58.10: the cached seed's need walk (seedColumns checks its geometry)
    bool deviceSeeded = false;
    {
        const glm::ivec3 so = av.grid->spec().origin, dims(av.grid->nx(), av.grid->ny(), av.grid->nz());
        for (auto it = av.seedCache.begin(); it != av.seedCache.end(); ++it) {
            if (it->tx != tx || it->tz != tz) continue;
            if (!s_seedPrefetchIgnoreForTest && (it->g || it->deviceSeeded) && it->origin == so && it->dims == dims && it->occGen == av.occGen && sameSeedRuns(it->runs, runs)) {
                deviceSeeded = it->deviceSeeded; g = std::move(it->g); sf = std::move(it->sf); need = std::move(it->need); ++s_seedPrefetchStats.hits;
                if (s_seedPrefetchCorruptForTest && g)
                    for (float& f : g->fData()) if (f > 0.0f) f = 0.0f;   // TEST ONLY: the red (a used seed loses all wet cells)
            } else ++s_seedPrefetchStats.misses;
            av.seedCache.erase(it);
            break;
        }
    }
    lap(P.wake, P.wakeMax, 1);
    if (!g && !deviceSeeded) buildTileSeed(av, runs, x0, x1, z0, z1, g, sf);   // the tile's cells, its occupancy the volume's own; 27.9: level-filled
    // Measure the physical surface introduced by a record->cell handoff against the
    // stored rest top that the renderer uses to hide sub-centimetre reconstruction
    // scatter. A non-zero value here is real solver state: once the call runs it can
    // radiate away from this tile even though no body touched it.
    double seedSqMm = 0.0, seedMaxMm = 0.0;
    long seedSamples = 0;
    for (const SurfaceColumn& c : sf.cols) {
        const int n = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
        const bool hasRest = c.pad1 != 0.0f || std::signbit(c.pad1);
        if (n <= 0 || !hasRest) continue;
        const double mm = 1000.0 * std::abs(static_cast<double>(c.top[n - 1]) - c.pad1);
        seedMaxMm = std::max(seedMaxMm, mm); seedSqMm += mm * mm; ++seedSamples;
    }
    const double rmsMm = seedSamples > 0 ? std::sqrt(seedSqMm / static_cast<double>(seedSamples)) : 0.0;
    P.wake[6] = seedMaxMm;
    P.wake[7] = rmsMm;
    P.wakeMax[6] = std::max(P.wakeMax[6], seedMaxMm);
    P.wakeMax[7] = std::max(P.wakeMax[7], rmsMm);
    if (s_tileEventLog) {
        std::printf("WATER_TILE_SEED vol=%d tile=%d,%d cause=%c samples=%ld physical_rest_max_mm=%.6f rms_mm=%.6f\n",
                    av.id, tx, tz, cause, seedSamples, seedMaxMm, rmsMm);
    }
    {   // the volume draws the woken tile at once from the seed (the GPU's surface replaces it at the next collected call)
        for (int z = 0; z < sf.nz; ++z) for (int x = 0; x < sf.nx; ++x) {
            const int fx = x0 + x, fz = z0 + z;
            if (fx < av.field.nx && fz < av.field.nz && av.field.cols.size() == static_cast<size_t>(av.field.nx) * av.field.nz)
                av.field.cols[static_cast<size_t>(fx) + static_cast<size_t>(av.field.nx) * fz] = sf.at(x, z);
        }
        av.field.version = (1ull << 62) + (++m_fieldBumps);
        if (av.field.cols.size() == static_cast<size_t>(av.field.nx) * av.field.nz) {   // 29 S1: the seed's surface to the device (its next call)
            m_gpu->setSurfaceRestTopRect(vol, av.field, x0, z0, std::min(x0 + sf.nx, av.field.nx), std::min(z0 + sf.nz, av.field.nz));
            m_gpu->queueSurfaceColumns(vol, av.field, x0, z0, std::min(x0 + sf.nx, av.field.nx), std::min(z0 + sf.nz, av.field.nz));
        }
        // 27.15: ... and keeps drawing it until a surface computed after the seed is read (surfaceFields re-applies it)
        Av::SeedPatch sp; sp.x0 = x0; sp.z0 = z0; sp.nx = sf.nx; sp.nz = sf.nz; sp.cols = sf.cols; sp.afterCall = m_gpu->callsSubmitted(vol);
        if (!(s_handoverRevertForTest & 4)) av.seedPatches.push_back(std::move(sp));   // TEST ONLY bit 4: the B red control
    }
    lap(P.wake, P.wakeMax, 2);
    if (!deviceSeeded)
        m_gpu->seedColumns(vol, std::move(*g), bLo, bHi, m_seedDefer && !s_seedDeferOffForTest, need.valid ? &need : nullptr);   // 58.3: deferred into the call right after
    lap(P.wake, P.wakeMax, 3);
    if (s_handoverRevertForTest & 2) vol.surfaceFullNext = false;   // TEST ONLY: the A red control
    // the record gives the water back: its columns cleared, the body debited
    std::vector<ColumnRuns> clear;
    std::vector<WaterBodyTable::ColumnMass> before, written;
    double back = 0.0;
    for (const auto& c : runs) { WaterBodyTable::ColumnMass m; m.x = c.x; m.z = c.z; for (const auto& r : c.runs) m.mass += static_cast<double>(r.topY - r.bottomY); before.push_back(m); back += m.mass; }
    for (int vz = vLo.z; vz <= vHi.z; ++vz) for (int vx = vLo.x; vx <= vHi.x; ++vx) { ColumnRuns c; c.x = vx; c.z = vz; clear.push_back(c); }
    if (m_spanWriter) { long u = 0, ch = 0; writeSpans(clear, static_cast<float>(av.minVoxel.y), static_cast<float>(av.maxVoxel.y + 1), &u, &ch); }
    m_bodies.credit(written, before, m_bakeBodyAt);
    av.recordedTileList.erase(std::remove(av.recordedTileList.begin(), av.recordedTileList.end(), std::make_pair(tx, tz)), av.recordedTileList.end());
    av.recordedM3 -= back;
    av.tileMassMovedCall = m_gpu->callsSubmitted(vol);   // 51.3
    ++av.tilesWoken;
    av.gpuStale = true;
    lap(P.wake, P.wakeMax, 4);
    buildRecordTilesNow(vLo, vHi);
    lap(P.wake, P.wakeMax, 5); ++P.wakeN;
    av.lastWakeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    logTileEvent(av, tx, tz, cause, av.lastWakeMs);
    return true;
}

// §27 W1b: before anything writes into a volume's water (a push, placed water, debris momentum, a moving body), the recorded tiles
// it touches - and a 2 m margin, so its first waves meet cells - are woken from the record, synchronously: a write into a recorded
// tile's empty cells is lost (a push did nothing; a stone would fall through a recorded lake without a splash).
void WaterCoreManager::wakeRecordedNear(Av& av, const glm::vec3& world, float radius) {
    if (!av.gpuVol || av.recordedTileList.empty()) return;
    const float r = radius + s_writeWakeReachM;
    const int tx0 = floorDivI(static_cast<int>(std::floor(world.x - r)), kTileVoxels), tx1 = floorDivI(static_cast<int>(std::floor(world.x + r)), kTileVoxels);
    const int tz0 = floorDivI(static_cast<int>(std::floor(world.z - r)), kTileVoxels), tz1 = floorDivI(static_cast<int>(std::floor(world.z + r)), kTileVoxels);
    for (int tz = tz0; tz <= tz1; ++tz) for (int tx = tx0; tx <= tx1; ++tx) {
        if (std::find(av.recordedTileList.begin(), av.recordedTileList.end(), std::make_pair(tx, tz)) == av.recordedTileList.end()) continue;
        if (wakeTile(av, tx, tz, 'W')) ++av.tilesWokenByWrite;
    }
}

bool WaterCoreManager::setPartialWake(int id, bool on) {
    for (auto& av : m_avs) {
        if (av->id != id) continue;
        if (!av->gpuVol || !m_gpu || !av->gpuVol->sparse) return false;
        m_gpu->setPartialWake(*av->gpuVol, on);
        av->gpuLast.asleep = false;
        return true;
    }
    return false;
}

namespace {
bool sphereTouchesBox(const glm::vec3& c, float r, const glm::ivec3& lo, const glm::ivec3& hi) {
    const glm::vec3 q = glm::clamp(c, glm::vec3(lo), glm::vec3(hi) + glm::vec3(1.0f));
    return glm::dot(q - c, q - c) <= r * r;
}
}

bool WaterCoreManager::addImpulse(const glm::vec3& world, float radius, float deltaSpeed, const glm::vec3& dir) {
    // Phase E1 fix: the impulse was written to the CPU grid only - a GPU volume never saw it (no
    // upload, the next download overwrote it, a sleeping volume was skipped). Now: the current state
    // first, the write, then upload + wake - the placeBox discipline.
    bool any = false;
    {   PatchHeld h; h.kind = 0; h.at = world; h.radius = radius; h.speed = deltaSpeed; h.dir = dir;   // 58.3: a patch still building keeps it
        any = holdForPatchJobs(h); }
    for (auto& av : m_avs) {
        if (!sphereTouchesBox(world, radius, av->minVoxel, av->maxVoxel)) continue;
        wakeRecordedNear(*av, world, radius);   // §27 W1b: into cells, not into the record's empty ones
        if (av->gpuVol && m_gpu && !s_writesRoundTripForTest && !av->gpuDirty) {   // 27.23 W1d.2: on the device, no round trip
            const glm::vec3 d = glm::length(dir) > 0.0f ? glm::normalize(dir) : glm::vec3(0.0f);
            m_gpu->queueImpulse(*av->gpuVol, world, radius, deltaSpeed * d);
            av->gpuLast.asleep = false; av->solver->wake(); ++av->writesInPlace;
            any = true;
            continue;
        }
        if (av->gpuVol && m_gpu) m_gpu->noteDisturbance(*av->gpuVol, world);   // 51 S1
        syncFromGpu(*av);
        av->solver->addImpulse(world, radius, deltaSpeed, dir);
        markWritten(*av, &world, radius);   // 26.31: an impulse wakes its own columns
        ++av->writesRoundTrip;
        any = true;
    }
    return any;
}

WaterCoreManager::MomentumReport WaterCoreManager::applyMomentum(const std::vector<MomentumRecord>& records) {
    MomentumReport rep;
    rep.records = static_cast<long>(records.size());
    std::vector<char> synced(m_avs.size(), 0), touched(m_avs.size(), 0);
    for (const auto& rec : records) {
        const glm::ivec3 v(static_cast<int>(std::floor(rec.pos.x)), static_cast<int>(std::floor(rec.pos.y)), static_cast<int>(std::floor(rec.pos.z)));
        int which = -1;
        for (size_t i = 0; i < m_avs.size(); ++i) {
            const Av& av = *m_avs[i];
            if (v.x >= av.minVoxel.x && v.x <= av.maxVoxel.x && v.y >= av.minVoxel.y && v.y <= av.maxVoxel.y && v.z >= av.minVoxel.z && v.z <= av.maxVoxel.z) { which = static_cast<int>(i); break; }
        }
        if (which < 0) { ++rep.outside; continue; }
        Av& av = *m_avs[which];
        if (av.gpuVol && m_gpu) {
            // 26.26: on the device, applied at the start of the volume's next call - the CPU path below read the whole volume back
            // and re-uploaded it for every frame with a record (4 floats in the creek: 124 -> 7 FPS). Whether the sphere found water
            // is the device's to know: counted as applied (the CPU's `dry` is not known here).
            wakeRecordedNear(av, rec.pos, rec.radius);   // §27 W1b: a floater on a recorded tile wakes it (its push would find no water)
            m_gpu->queueMomentum(*av.gpuVol, rec.pos, rec.radius, rec.momentum);
            ++rep.applied; rep.total += rec.momentum;
            continue;
        }
        if (!synced[which]) { syncFromGpu(av); synced[which] = 1; }
        const WaterSolver::RadialKick k = av.solver->addMomentum(rec.pos, rec.radius, rec.momentum);
        if (k.faces == 0) { ++rep.dry; continue; }
        ++rep.applied; rep.clamped += k.clamped; rep.total += rec.momentum;
        touched[which] = 1;
    }
    for (size_t i = 0; i < m_avs.size(); ++i) if (touched[i]) { markWritten(*m_avs[i]); ++rep.volumes; }
    return rep;
}

WaterCoreManager::KickReport WaterCoreManager::addRadialImpulse(const glm::vec3& centre, float reach, float speedAtCentre, float upBias) {
    KickReport rep;
    {   PatchHeld h; h.kind = 1; h.at = centre; h.radius = reach; h.speed = speedAtCentre; h.upBias = upBias;   // 58.3: held for its live frame
        holdForPatchJobs(h); }
    for (auto& av : m_avs) {
        if (!sphereTouchesBox(centre, reach, av->minVoxel, av->maxVoxel)) continue;
        if (av->gpuVol && m_gpu && !s_writesRoundTripForTest && !av->gpuDirty) {   // 27.23 W1d.2: on the device (its face count is the device's)
            wakeRecordedNear(*av, centre, reach);
            m_gpu->queueRadialImpulse(*av->gpuVol, centre, reach, speedAtCentre, upBias, 20.0f /* addRadialImpulse default */);
            av->gpuLast.asleep = false; av->solver->wake(); ++av->writesInPlace;
            ++rep.volumes; rep.faces = -1;
            continue;
        }
        syncFromGpu(*av);
        const WaterSolver::RadialKick k = av->solver->addRadialImpulse(centre, reach, speedAtCentre, upBias);
        if (k.faces == 0) continue;
        markWritten(*av);
        ++av->writesRoundTrip;
        ++rep.volumes; rep.faces += k.faces; rep.clamped += k.clamped;
    }
    return rep;
}

ProbeResult WaterCoreManager::probe(const glm::vec3& world) {
    for (auto& av : m_avs) refreshOccupancy(*av);   // a probe right after a dig must see the dig (S5)
    for (auto& av : m_avs) syncFromGpu(*av);
    ProbeResult r;
    r.surfaceY = std::numeric_limits<float>::quiet_NaN();
    const glm::ivec3 v(static_cast<int>(std::floor(world.x)), static_cast<int>(std::floor(world.y)), static_cast<int>(std::floor(world.z)));
    const Av* av = volumeAtVoxel(v.x, v.y, v.z);
    if (!av) return r;
    const glm::ivec3 c = av->grid->worldToCell(world);
    if (!av->grid->inBounds(c.x, c.y, c.z)) return r;
    r.inVolume = true; r.avId = av->id;
    r.fill = av->grid->f(c.x, c.y, c.z);
    r.velocity = glm::vec3(0.5f * (av->grid->u(c.x, c.y, c.z) + av->grid->u(c.x + 1, c.y, c.z)),
                           0.5f * (av->grid->v(c.x, c.y, c.z) + av->grid->v(c.x, c.y + 1, c.z)),
                           0.5f * (av->grid->w(c.x, c.y, c.z) + av->grid->w(c.x, c.y, c.z + 1)));
    r.surfaceY = av->grid->surfaceWorldY(c.x, c.z);
    r.pressure = av->solver->pressure(c.x, c.y, c.z);
    r.occupancy = static_cast<int>(av->grid->occ(c.x, c.y, c.z));
    r.solidFraction = av->grid->s(c.x, c.y, c.z);
    return r;
}

std::vector<ColumnSample> WaterCoreManager::probeColumns(int x1, int z1, int x2, int z2, int yMin, int yMax) const {
    std::vector<ColumnSample> out;
    for (const auto& av : m_avs) const_cast<WaterCoreManager*>(this)->syncFromGpu(*av);   // the probe is the reader the design names
    const int lx = std::min(x1, x2), hx = std::max(x1, x2), lz = std::min(z1, z2), hz = std::max(z1, z2);
    for (int z = lz; z <= hz; ++z) for (int x = lx; x <= hx; ++x) {
        ColumnSample c; c.x = x; c.z = z; c.surfaceY = std::numeric_limits<float>::quiet_NaN();
        for (const auto& av : m_avs) {
            if (x < av->minVoxel.x || x > av->maxVoxel.x || z < av->minVoxel.z || z > av->maxVoxel.z) continue;
            c.inVolume = true;
            const int bx = x * av->per - av->grid->spec().origin.x, bz = z * av->per - av->grid->spec().origin.z;
            for (int k = 0; k < av->per; ++k) for (int i = 0; i < av->per; ++i) {
                const int gx = bx + i, gz = bz + k;
                if (gx < 0 || gz < 0 || gx >= av->grid->nx() || gz >= av->grid->nz()) continue;
                // cell rows whose world y (voxel units) lies in [yMin, yMax]
                const int gy0 = std::max(0, yMin == INT_MIN ? 0 : yMin * av->per - av->grid->spec().origin.y);
                const int gy1 = std::min(av->grid->ny() - 1, yMax == INT_MAX ? av->grid->ny() - 1 : (yMax + 1) * av->per - 1 - av->grid->spec().origin.y);
                for (int gy = gy0; gy <= gy1; ++gy) {
                    const float fv = av->grid->f(gx, gy, gz);
                    if (fv <= 0.0f) continue;
                    c.mass += static_cast<double>(fv) * av->grid->h() * av->grid->h() * av->grid->h();
                    if (fv > WaterGrid::kSurfaceMinDepth / av->grid->h()) {
                        const float s = (static_cast<float>(av->grid->spec().origin.y + gy) + std::min(fv, 1.0f)) * av->grid->h();
                        if (std::isnan(c.surfaceY) || s > c.surfaceY) c.surfaceY = s;
                    }
                }
            }
        }
        out.push_back(c);
    }
    return out;
}

double WaterCoreManager::totalMass() const {
    for (const auto& av : m_avs) const_cast<WaterCoreManager*>(this)->syncFromGpu(*av, m_realtime);
    double m = 0.0;
    for (const auto& av : m_avs) m += av->grid->totalMass();
    return m;
}

size_t WaterCoreManager::totalCells() const {
    size_t n = 0;
    for (const auto& av : m_avs) n += av->grid->cellCount();
    return n;
}

void WaterCoreManager::queueTileSurface(Av& av, int tx, int tz) {
    if (!av.gpuVol || !m_gpu || !WaterCoreGpu::s_gpuSurface) return;
    const WaterSurfaceField& f = av.field;
    if (f.cols.size() != static_cast<size_t>(f.nx) * f.nz) return;
    const glm::ivec3 so = av.grid->spec().origin;
    const int x0 = std::max(0, tx * kTileVoxels * av.per - so.x), x1 = std::min(f.nx - 1, (tx + 1) * kTileVoxels * av.per - 1 - so.x);
    const int z0 = std::max(0, tz * kTileVoxels * av.per - so.z), z1 = std::min(f.nz - 1, (tz + 1) * kTileVoxels * av.per - 1 - so.z);
    if (x1 >= x0 && z1 >= z0) m_gpu->queueSurfaceColumns(*av.gpuVol, f, x0, z0, x1 + 1, z1 + 1);
}

void WaterCoreManager::rememberRecordedSurface(Av& av, const glm::ivec3& lo, const glm::ivec3& hi,
                                                const std::vector<ColumnRuns>& runs) {
    // Clear the whole authoritative rectangle first: dry columns are deliberately absent from the
    // map. This also replaces an older marker when a live tile records after its water changed.
    for (int z = lo.z; z <= hi.z; ++z) for (int x = lo.x; x <= hi.x; ++x)
        av.recordedSurfaceRuns.erase({x, z});
    for (const ColumnRuns& column : runs) {
        if (column.x < lo.x || column.x > hi.x || column.z < lo.z || column.z > hi.z) continue;
        const ColumnRun* highest = nullptr;
        for (const ColumnRun& run : column.runs)
            if (run.topY > run.bottomY + 1e-4f && (!highest || run.topY > highest->topY)) highest = &run;
        if (highest) av.recordedSurfaceRuns[{column.x, column.z}] = {highest->bottomY, highest->topY};
    }
}

void WaterCoreManager::markRecordedColumns(Av& av, int tx, int tz) {
    // 27.15: a recorded tile's columns are the record's to draw - marked "not this field's" (runs -1), so the volume's mesh ends
    // there like at its box edge instead of walling them off as dry (a wall from the surface to the bed showed - yellow bed through
    // it, a dark crease along its top - wherever live water lay beside a recorded tile)
    WaterSurfaceField& f = av.field;
    const glm::ivec3 so = av.grid->spec().origin;
    const int x0 = std::max(0, tx * kTileVoxels * av.per - so.x), x1 = std::min(f.nx - 1, (tx + 1) * kTileVoxels * av.per - 1 - so.x);
    const int z0 = std::max(0, tz * kTileVoxels * av.per - so.z), z1 = std::min(f.nz - 1, (tz + 1) * kTileVoxels * av.per - 1 - so.z);
    // ... carrying the record's drawn level (its tile's field, the last built - absent out of the draw range), so the volume's
    // surface meets it at the seam (WaterSurfaceMesh cornerY)
    const auto rt = m_recordTiles.find({tx, tz});
    const WaterSurfaceField* rf = (rt != m_recordTiles.end() && rt->second.wet && rt->second.field.h == f.h) ? &rt->second.field : nullptr;
    for (int z = z0; z <= z1; ++z) for (int x = x0; x <= x1; ++x) {
        SurfaceColumn& c = f.cols[static_cast<size_t>(x) + static_cast<size_t>(f.nx) * z];
        const float st = c.solidTopY; c = SurfaceColumn{}; c.solidTopY = st; c.runs = -1.0f;
        if (rf) {
            const int rx = x + so.x - rf->origin.x, rz = z + so.z - rf->origin.z;
            if (rx >= 0 && rz >= 0 && rx < rf->nx && rz < rf->nz) {
                const SurfaceColumn& r = rf->at(rx, rz);
                const int n = std::min(static_cast<int>(r.runs + 0.5f), kSurfaceMaxRuns);
                if (n > 0) { c.top[0] = r.top[n - 1]; c.bottom[0] = r.bottom[n - 1]; c.pad1 = c.top[0]; }
            }
        } else {
            const int wx = floorDivI(x + so.x, av.per), wz = floorDivI(z + so.z, av.per);
            const auto stored = av.recordedSurfaceRuns.find({wx, wz});
            if (stored != av.recordedSurfaceRuns.end()) {
                c.bottom[0] = stored->second.first; c.top[0] = stored->second.second; c.pad1 = c.top[0];
            }
        }
    }
}

const std::vector<const WaterSurfaceField*>& WaterCoreManager::surfaceFields() {
    // 26.30 step 3: the volumes' own fields - no copy (it was cleared and every field copied each call, up to three calls a frame:
    // 0.42 ms a frame on a sleeping 20 x 20 m pond, ~1 ms on an awake 32 x 28 m one)
    m_fields.resize(m_avs.size());
    auto hp = WaterHostProfile::Clock::now();   // 27.28
    for (size_t i = 0; i < m_avs.size(); ++i) {
        auto& av = m_avs[i];
        if (av->fieldStep != av->stepCount) {
            WaterHostProfile::lap("surf.0 (before)", hp);
            bool got = false;
            if (av->gpuVol && m_gpu && m_gpu->surfaceReady(*av->gpuVol)) {
                WaterSurfaceField& f = av->field;
                // 26.33: the field already holds this volume's whole surface (its last read) - a partial-wake call may update only its awake columns
                const bool keep = f.source == av->id && f.origin == av->grid->spec().origin && f.nx == av->grid->nx() && f.nz == av->grid->nz()
                                  && f.cols.size() == static_cast<size_t>(f.nx) * f.nz;
                f.origin = av->grid->spec().origin; f.nx = av->grid->nx(); f.nz = av->grid->nz(); f.h = av->h;
                f.cols.resize(static_cast<size_t>(f.nx) * f.nz);
                got = m_gpu->readSurface(*av->gpuVol, reinterpret_cast<float*>(f.cols.data()), keep);
                WaterHostProfile::lap("surf.1 read the GPU surface", hp);
                // 27.15: a woken tile's seed stays drawn until the surface read is of a call submitted after the seed
                const uint64_t sc = m_gpu->surfaceCallId(*av->gpuVol);
                for (auto it = av->seedPatches.begin(); it != av->seedPatches.end();) {
                    if (got && sc > it->afterCall) { it = av->seedPatches.erase(it); continue; }
                    for (int z = 0; z < it->nz; ++z) for (int x = 0; x < it->nx; ++x) {
                        const int fx = it->x0 + x, fz = it->z0 + z;
                        if (fx < f.nx && fz < f.nz) f.cols[static_cast<size_t>(fx) + static_cast<size_t>(f.nx) * fz] = it->cols[static_cast<size_t>(x) + static_cast<size_t>(it->nx) * z];
                    }
                    ++it;
                }
            }
            WaterHostProfile::lap("surf.2 seed patches", hp);
            // 39.10: the first frame after an upload (a wake) reads no device surface - 12 ms on an 8 m pit on one thread; the
            // extraction only reads the grid, so it takes the occupancy read's worker count (the same field, pinned)
            // 51.3: a PATCH's field is already whole before its first surface read - the record tiles' surfaces (adoptRecordedTiles) and
            // each woken tile's seed (wakeTile) - so the fallback (a whole-grid read back + extract: 41 ms on a 40 m patch) is skipped
            const bool patchFieldWhole = av->isPatch && av->field.nx == av->grid->nx() && av->field.nz == av->grid->nz()
                                         && av->field.cols.size() == static_cast<size_t>(av->field.nx) * av->field.nz;
            if (!got && !patchFieldWhole) {
                // 39.10: in the frame after an upload (a wake, an edit) the device has no surface yet - the one call since the upload
                // is still in flight. Every other frame draws the last COLLECTED call, one call behind; the CPU grid is the uploaded
                // state, which is exactly one call behind here too. The download waited for the call in flight and read the whole
                // grid back (9.7 ms on an 8 m pit) to draw a state one call NEWER than any other frame does.
                const bool gridIsTheUpload = av->gpuVol && av->uploadedAtStep != ~0ull && av->stepCount == av->uploadedAtStep + 1
                                             && !s_uploadFallbackSyncsForTest;
                if (!gridIsTheUpload) syncFromGpu(*av, false);
                WaterHostProfile::lap("surf.3a CPU fallback: sync", hp);   // 39.10: the two parts, timed apart
                extractSurfaceField(*av->grid, av->field, m_occThreads);
            }
            WaterHostProfile::lap("surf.3 CPU fallback (extract)", hp);
            // 27.15: the recorded tiles' columns are the record's to draw - marked "not this field's" (runs -1), so the volume's mesh
            // ends there like at its box edge instead of walling them off as dry (a wall from the surface to the bed showed - yellow
            // bed through it, a dark crease along its top - wherever the woken water moved beside a recorded tile, live)
            const bool fullRead = !got || !av->gpuVol || !m_gpu || !m_gpu->surfacePartial(*av->gpuVol);   // 29 S4 / 66: only an in-place partial read kept the marks; a dense copy replaced them
            if (!(s_handoverRevertForTest & 8) && (fullRead || s_markEveryRefreshForTest))
                for (const auto& [tx, tz] : av->recordedTileList) markRecordedColumns(*av, tx, tz);   // bit 8: the C red control
            WaterHostProfile::lap("surf.4 mark recorded columns", hp);
            av->fieldStep = av->stepCount;
            av->field.source = av->id; av->field.version = av->fieldStep + 1;   // 26.30: the tiler skips a field whose version stands (an asleep volume)
            av->field.look = packLook(lookAt((av->minVoxel.x + av->maxVoxel.x) / 2, (av->minVoxel.z + av->maxVoxel.z) / 2));   // G3
            av->fieldStepSec = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
            if (s_tileEventLog && av->gpuVol) {
                const DetachedFlowDiag d = detachedVisibleFlow(av->field, av->gpuVol->discCentres);
                s_tilePhases.wake[8] = static_cast<double>(d.islands); s_tilePhases.wake[9] = d.worst;
                s_tilePhases.wake[10] = static_cast<double>(d.tileSeam); s_tilePhases.wake[11] = static_cast<double>(d.bedStep);
                s_tilePhases.wake[12] = d.maxDepartureMm;
                s_tilePhases.wake[13] = static_cast<double>(d.noRestCells); s_tilePhases.wake[14] = static_cast<double>(d.bodyCells);
                s_tilePhases.wake[15] = static_cast<double>(d.blendCells); s_tilePhases.wake[16] = static_cast<double>(d.fullDepartureCells);
                s_tilePhases.wake[17] = d.worstX; s_tilePhases.wake[18] = d.worstZ;
                s_tilePhases.wakeMax[8] = std::max(s_tilePhases.wakeMax[8], static_cast<double>(d.islands));
                s_tilePhases.wakeMax[9] = std::max(s_tilePhases.wakeMax[9], static_cast<double>(d.worst));
                s_tilePhases.wakeMax[10] = std::max(s_tilePhases.wakeMax[10], static_cast<double>(d.tileSeam));
                s_tilePhases.wakeMax[11] = std::max(s_tilePhases.wakeMax[11], static_cast<double>(d.bedStep));
                s_tilePhases.wakeMax[12] = std::max(s_tilePhases.wakeMax[12], static_cast<double>(d.maxDepartureMm));
                s_tilePhases.wakeMax[13] = std::max(s_tilePhases.wakeMax[13], static_cast<double>(d.noRestCells));
                s_tilePhases.wakeMax[14] = std::max(s_tilePhases.wakeMax[14], static_cast<double>(d.bodyCells));
                s_tilePhases.wakeMax[15] = std::max(s_tilePhases.wakeMax[15], static_cast<double>(d.blendCells));
                s_tilePhases.wakeMax[16] = std::max(s_tilePhases.wakeMax[16], static_cast<double>(d.fullDepartureCells));
            }
        }
        av->field.rippleLayer = (av->ripple && m_rstats.on && av->rippleSlot >= 0) ? av->rippleSlot : -1;   // 22; L2: the slot (rippleLayers())
        if (av->isReach && riverCoversReaches() && m_riverLayer && m_riverSlot >= 0) av->field.rippleLayer = m_riverSlot;   // 54.4: the river layer
        // A generated patch changes ownership a record tile at a time while its device
        // surface is being prepared. Keep drawing the host seed marks until preparation
        // has released, every queued tile is awake, and a completed device surface has
        // carried every seed patch. From that measured handoff onward the patch can use
        // the pull mesh like persistent ponds and reaches instead of rebuilding its whole
        // host mesh every frame.
        const bool patchDeviceReady = !av->isPatch ||
            (av->gpuVol && !av->gpuVol->preparationHold && av->pendingTileWakes.empty() && av->seedPatches.empty());
        av->field.gpuDrawn = patchDeviceReady && av->gpuVol && m_gpu && m_gpu->surfaceView(*av->gpuVol).ok;   // 29 S1
        m_fields[i] = &av->field;
    }
    for (const auto& r : m_retiring) if (r.av) m_fields.push_back(&r.av->field);   // 57.8: drawn until the switch (frozen: no read)
    WaterHostProfile::lap("surf.5 rest", hp);
    refreshRecordTiles();   // §27 W1a: the recorded water near the camera, after the volumes (a volume owns its columns first)
    WaterHostProfile::lap("surf.6 record tiles' surfaces", hp);
    {   // 54.4: the record's tiles draw the river ripple layer (the shader reads 0 outside its window); a change of slot re-meshes them
        const int river = (m_riverLayer && m_riverSlot >= 0 && m_rstats.on) ? m_riverSlot : -1;
        const int T = kRecordTile;
        for (auto& [key, t] : m_recordTiles) {
            int want = river;
            // 58.8: with the far ripple on, a lake's record tile carries the ripple slot of a live patch of its pond (the patch's parent
            // box holds it) - past the patch's window the shader draws the far ripple there (outside the window the simulated read is 0)
            if (want < 0 && s_farRippleTiles && m_rstats.on)
                for (const auto& av : m_avs)
                    if (av->isPatch && av->rippleSlot >= 0 && key.first * T >= av->patchParentLo.x && key.first * T + T - 1 <= av->patchParentHi.x &&
                        key.second * T >= av->patchParentLo.z && key.second * T + T - 1 <= av->patchParentHi.z) { want = av->rippleSlot; break; }
            if (t.wet && t.field.rippleLayer != want) {   // 58.3: a drawing change only - the columns (colsVersion) stand
                if (t.field.colsVersion == 0) t.field.colsVersion = t.field.version;
                t.field.rippleLayer = want; t.field.version = ++m_recordBuilds; ++m_recordStats.rippleBumps;
            }
        }
    }
    for (auto& [key, t] : m_recordTiles) if (t.wet) m_fields.push_back(&t.field);
    return m_fields;
}

void WaterCoreManager::refreshRecordTiles() {
    m_recordStats.builtLastCall = 0; m_recordStats.buildMsLastCall = 0.0; m_recordStats.pending = 0;
    if (!s_recordDraw.on || !m_spanReader || (m_recordAvailable && !m_recordAvailable())) {
        if (!m_recordTiles.empty()) { m_recordTiles.clear(); m_recordBoxes.clear(); ++m_recordRevision; }
        m_recordStats.tiles = m_recordStats.wetTiles = 0;
        return;
    }
    const uint64_t sr = m_spanRevision ? m_spanRevision() : 0, orv = m_revision ? m_revision() : 0;
    const float r = std::max(0.0f, s_locality.drawM);   // 40 (L1)
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const int T = kRecordTile;
    const int tx0 = floorDiv(static_cast<int>(std::floor(m_view.x - r)), T), tx1 = floorDiv(static_cast<int>(std::floor(m_view.x + r)), T);
    const int tz0 = floorDiv(static_cast<int>(std::floor(m_view.z - r)), T), tz1 = floorDiv(static_cast<int>(std::floor(m_view.z + r)), T);
    // a tile is in range when its nearest point is within the radius (the bound is conservative: cost, never a cut-off mid-tile).
    // 40.1 item 2: a whole tile switches at the radius - an edge L1 inherits; W2's far drawing (or a fade) removes it
    auto inRange = [&](int tx, int tz) {
        return WaterLocality::horizontalDistanceSqToBox(m_view, glm::vec2(static_cast<float>(tx * T), static_cast<float>(tz * T)),
                                                        glm::vec2(static_cast<float>(tx * T + T), static_cast<float>(tz * T + T))) <= r * r;
    };
    bool changed = false;
    for (auto it = m_recordTiles.begin(); it != m_recordTiles.end();) {
        if (!inRange(it->first.first, it->first.second)) { changed |= it->second.wet; it = m_recordTiles.erase(it); } else ++it;
    }
    // 58.3 item 1 (52.5's periodic freeze): the occupancy revision is the WORLD's - any chunk streamed, remeshed or edited anywhere
    // moved it, and every tile in range went stale at once (RiverCarve live: pending 127 of 135, 5 s of 50-60 ms water frames, again
    // every ~20-40 s with the camera still). The pool says where solids changed since a revision (m_changes, the volumes' 26.19
    // local refresh): a tile current at the last revision seen and outside every changed box is current at this one. No list (none
    // installed, history gone): every tile stale, as before
    if (orv != m_recordOccSeen) {
        std::vector<SolidsChangeBox> boxes;
        if (m_recordOccSeen != ~0ull && m_changes && !s_recordOccAllStaleForTest && m_changes(m_recordOccSeen, boxes)) {
            for (auto& [key, t] : m_recordTiles) {
                if (t.occRev != m_recordOccSeen) continue;   // stale already, or built at another revision: its own test below
                bool hit = false;
                for (const SolidsChangeBox& b : boxes)
                    if (b.lo.x <= key.first * T + T - 1 && b.hi.x >= key.first * T && b.lo.z <= key.second * T + T - 1 && b.hi.z >= key.second * T) { hit = true; break; }
                if (!hit) t.occRev = orv; else ++m_recordStats.occStaledByPlace;
            }
        } else ++m_recordStats.occAllStale;
        m_recordOccSeen = orv;
    }
    const auto t0 = std::chrono::steady_clock::now();
    // stale tiles, nearest first (a stale tile keeps drawing its last field until it is rebuilt - late, never blank)
    std::vector<std::pair<float, std::pair<int, int>>> stale;
    for (int tz = tz0; tz <= tz1; ++tz) for (int tx = tx0; tx <= tx1; ++tx) {
        if (!inRange(tx, tz)) continue;
        if (retiringHolds({tx, tz})) continue;   // 57.8: built by the hand-over, held, switched at once with the patch's release
        RecordTile& t = m_recordTiles[{tx, tz}];
        if (t.spanRev == sr && t.occRev == orv && t.avRev != ~0ull) continue;   // 51.3b: avRev ~0 = a box over it came or went (refreshBoxes)
        const float dx = (tx + 0.5f) * T - m_view.x, dz = (tz + 0.5f) * T - m_view.z;
        stale.push_back({dx * dx + dz * dz, {tx, tz}});
    }
    std::sort(stale.begin(), stale.end());
    for (const auto& [d2, key] : stale) {
        if (m_recordStats.builtLastCall >= kRecordBuildsPerCall) { ++m_recordStats.pending; continue; }
        RecordTile& t = m_recordTiles[key];
        const bool wasWet = t.wet;
        buildRecordTile(key.first, key.second, t);
        remarkRecordedTile(key.first, key.second);   // 29 S1
        t.spanRev = sr; t.occRev = orv; t.avRev = 0;
        ++m_recordStats.builtLastCall;
        changed |= wasWet || t.wet;
    }
    m_recordStats.buildMsLastCall = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_recordStats.buildMsMax = std::max(m_recordStats.buildMsMax, m_recordStats.buildMsLastCall);
    m_recordStats.tiles = static_cast<int>(m_recordTiles.size());
    m_recordStats.wetTiles = 0;
    if (changed) {
        m_recordBoxes.clear(); ++m_recordRevision;
        for (const auto& [key, t] : m_recordTiles)
            if (t.wet) m_recordBoxes.push_back({glm::ivec3(key.first * T, -1000000, key.second * T), glm::ivec3(key.first * T + T - 1, 1000000, key.second * T + T - 1)});
    }
    for (const auto& [key, t] : m_recordTiles) if (t.wet) ++m_recordStats.wetTiles;
}

void WaterCoreManager::buildRecordTilesNow(const glm::ivec3& lo, const glm::ivec3& hi) {
    // a volume just slept over [lo, hi]: its record tiles are built at once, not budgeted - built later, the pond would be blank
    // between the volume's last frame and the tiles' turn (every tile in range goes stale on the span revision bump)
    if (!s_recordDraw.on || !m_spanReader) return;
    const uint64_t sr = m_spanRevision ? m_spanRevision() : 0, orv = m_revision ? m_revision() : 0;
    const int T = kRecordTile;
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const float r = std::max(0.0f, s_locality.drawM);   // 40 (L1)
    const auto t0 = std::chrono::steady_clock::now();
    bool changed = false;
    double part[5] = {0, 0, 0, 0, 0};   // 57.7: the tiles' parts, summed (the sleep frame's buildRecordTilesNow, by part)
    for (int tz = floorDiv(lo.z, T); tz <= floorDiv(hi.z, T); ++tz) for (int tx = floorDiv(lo.x, T); tx <= floorDiv(hi.x, T); ++tx) {
        if (WaterLocality::horizontalDistanceSqToBox(m_view, glm::vec2(static_cast<float>(tx * T), static_cast<float>(tz * T)),
                                                     glm::vec2(static_cast<float>(tx * T + T), static_cast<float>(tz * T + T))) > r * r)
            continue;   // out of range: W2's (the sheet / far tiles)
        RecordTile& t = m_recordTiles[{tx, tz}];
        const bool wasWet = t.wet;
        ++m_recordStats.sleepTilesBuilt;   // 57.8 (T2)
        s_tilePhases.build[0] = s_tilePhases.build[1] = s_tilePhases.build[2] = s_tilePhases.build[3] = 0.0;
        buildRecordTile(tx, tz, t);
        for (int k = 0; k < 4; ++k) part[k] += s_tilePhases.build[k];
        const auto tr = std::chrono::steady_clock::now();
        remarkRecordedTile(tx, tz);   // 29 S1
        part[4] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr).count();
        t.spanRev = sr; t.occRev = orv; t.avRev = 0;
        changed |= wasWet || t.wet;
    }
    WaterHostProfile::add("tilesNow.0 span read + owned", part[0]); WaterHostProfile::add("tilesNow.1 occupancy", part[1]);
    WaterHostProfile::add("tilesNow.2 surface", part[2]); WaterHostProfile::add("tilesNow.3 sea marks + owned", part[3]);
    WaterHostProfile::add("tilesNow.4 remark", part[4]);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_recordStats.buildMsMax = std::max(m_recordStats.buildMsMax, ms);
    m_recordStats.buildMsOnSleepLast = ms;
    if (changed) {
        m_recordBoxes.clear(); ++m_recordRevision;
        for (const auto& [key, t] : m_recordTiles)
            if (t.wet) m_recordBoxes.push_back({glm::ivec3(key.first * T, -1000000, key.second * T), glm::ivec3(key.first * T + T - 1, 1000000, key.second * T + T - 1)});
    }
}

void WaterCoreManager::writeSpans(const std::vector<ColumnRuns>& runs, float yLo, float yHi, long* unwritten, long* chunks) {
    const uint64_t before = m_spanRevision ? m_spanRevision() : 0;
    const auto tw = std::chrono::steady_clock::now();
    m_spanWriter(runs, yLo, yHi, unwritten, chunks);
    WaterHostProfile::add("spans.1 the chunk writer", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tw).count());   // 58
    ++m_riverSpanWrites;   // 54.4: the river layer's record part reads again
    const uint64_t after = m_spanRevision ? m_spanRevision() : 0;
    if (!m_spanRevision || after == before || s_recordTilesAllStaleForTest) return;
    std::set<std::pair<int, int>> touched;
    const int T = kRecordTile;
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    for (const ColumnRuns& c : runs) touched.insert({floorDiv(c.x, T), floorDiv(c.z, T)});
    for (auto& [key, t] : m_recordTiles)   // up to date before this write and not touched by it: still up to date
        if (t.spanRev == before && !touched.count(key)) t.spanRev = after;
    for (auto& r : m_retiring) for (auto& [key, t] : r.held)   // 57.8: the held tiles by the same rule
        if (t.spanRev == before && !touched.count(key)) t.spanRev = after;
    // §56 (the sweep): the far skin's summaries by the same rule, per chunk column. Without it ONE write (a pond slept, a volume
    // removed) re-read every summary in reach - on a world with no streaming generator every column within far_m is resident:
    // ~58,000 at 4 km, 32 a frame, 16-19 ms of main-thread CPU a frame for ~30 s after each write (measured on WaterBench_Small)
    if (s_skinAllStaleForTest) return;
    std::unordered_set<uint64_t> cols;
    for (const ColumnRuns& c : runs)
        cols.insert((static_cast<uint64_t>(static_cast<uint32_t>(floorDiv(c.x, 32))) << 32) | static_cast<uint32_t>(floorDiv(c.z, 32)));
    const auto tk = std::chrono::steady_clock::now();
    m_skin.spansWritten(before, after, cols);
    WaterHostProfile::add("spans.2 the skin told", std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tk).count());   // 58
}

void WaterCoreManager::remarkRecordedTile(int tx, int tz) {
    // 29 S1: a record tile's drawn level changed - the volumes holding it mark its columns with the new level, on the device too
    if (!WaterCoreGpu::s_gpuSurface) return;
    for (auto& up : m_avs) {
        Av& av = *up;
        if (!av.gpuVol || av.field.cols.size() != static_cast<size_t>(av.field.nx) * av.field.nz) continue;
        if (std::find(av.recordedTileList.begin(), av.recordedTileList.end(), std::make_pair(tx, tz)) == av.recordedTileList.end()) continue;
        markRecordedColumns(av, tx, tz); queueTileSurface(av, tx, tz);
    }
}

void WaterCoreManager::buildRecordTile(int tx, int tz, RecordTile& t) {
    const int T = kRecordTile, per = kWaterCellsPerMeter;   // record and simulated water share the 1/8 m terrain lattice
    const int vy = static_cast<int>(std::floor(m_view.y));
    const glm::ivec3 lo(tx * T, vy - kRecordBandVoxels, tz * T), hi(tx * T + T - 1, vy + kRecordBandVoxels, tz * T + T - 1);
    // 58.3: the tops before this build (takeMotion's reference for a record tile - its rise is found here, see the end)
    std::vector<float> oldTops; glm::ivec3 oldOrigin(0); int oldNx = 0, oldNz = 0;
    if (t.wet && t.field.cols.size() == static_cast<size_t>(t.field.nx) * t.field.nz && !s_recordMotionScanForTest) {
        oldOrigin = t.field.origin; oldNx = t.field.nx; oldNz = t.field.nz;
        oldTops.assign(t.field.cols.size(), std::numeric_limits<float>::quiet_NaN());
        for (size_t i = 0; i < t.field.cols.size(); ++i) { const int r = static_cast<int>(t.field.cols[i].runs + 0.5f); if (r > 0) oldTops[i] = t.field.cols[i].top[std::min(r, kSurfaceMaxRuns) - 1]; }
    }
    auto tb = std::chrono::steady_clock::now();   // 27.19 measurement
    auto bpart = [&](int k) { const auto n = std::chrono::steady_clock::now(); s_tilePhases.build[k] = std::chrono::duration<double, std::milli>(n - tb).count(); tb = n; };
    std::vector<ColumnRuns> runs;
    m_spanReader(lo, hi, runs);
    // columns a live volume owns are its own to draw (the volume's field comes first in surfaceFields, this keeps them apart) -
    // except its RECORDED tiles (§27 W1b): the record holds and draws those
    auto owned = [&](int x, int z) {
        for (const auto& av : m_avs)
            if (x >= av->minVoxel.x && x <= av->maxVoxel.x && z >= av->minVoxel.z && z <= av->maxVoxel.z && !columnRecorded(*av, x, z)) return true;
        if (s_handoverGhostOwnsForTest)   // TEST ONLY (57.8 T4's red): a retiring patch counted as an owner - built dry under it
            for (const auto& r : m_retiring)
                if (r.av && x >= r.lo.x && x <= r.hi.x && z >= r.lo.z && z <= r.hi.z && !columnRecorded(*r.av, x, z)) return true;
        return false;
    };
    float yMin = 1e30f, yMax = -1e30f;
    std::vector<ColumnRuns> kept;
    for (auto& c : runs) {
        if (c.held || c.runs.empty() || owned(c.x, c.z)) continue;
        for (const auto& r : c.runs) { yMin = std::min(yMin, r.bottomY); yMax = std::max(yMax, r.topY); }
        kept.push_back(std::move(c));
    }
    t.wet = !kept.empty();
    t.yLo = yMin; t.yHi = yMax;   // 58 item 2: the tile's water range (the bodies' reach box)
    if (!t.wet) { t.field = WaterSurfaceField{}; return; }
    // 51.4d: only the top of the water is drawn, so only the top is woken - from kRecordTileDepthWindowM under the LOWEST run top in
    // the tile (every run keeps its own surface), the runs' true bottoms restored after the extraction (the shader's depth, a lateral
    // face's foot). The whole height was woken: ~60 m of generated lake made a 72 x 558 x 72-cell scratch, 309-513 ms a call (live)
    float topMin = 1e30f;
    for (const auto& c : kept) for (const auto& r : c.runs) topMin = std::min(topMin, r.topY);
    const float clipY = std::floor(topMin - kRecordTileDepthWindowM);
    std::vector<ColumnRuns> whole;   // the runs as recorded (their bottoms), when clipped
    if (!s_recordTileWholeDepthForTest && yMin < clipY) {
        whole = kept;
        for (auto& c : kept) {
            for (auto& r : c.runs) { if (r.bottomY < clipY) { r.mass *= static_cast<double>((r.topY - clipY) / std::max(1e-6f, r.topY - r.bottomY)); r.bottomY = clipY; } }
            c.runs.erase(std::remove_if(c.runs.begin(), c.runs.end(), [](const ColumnRun& r) { return r.topY <= r.bottomY; }), c.runs.end());
        }
        yMin = clipY;
    }
    const int y0 = static_cast<int>(std::floor(yMin)) - 1, y1 = static_cast<int>(std::ceil(yMax)) + 1;   // voxels: a cell of ground below, air above
    WaterGrid scratch(GridSpec{glm::ivec3(lo.x * per, y0 * per, lo.z * per), glm::ivec3(T * per, (y1 - y0) * per, T * per), 1.0f / static_cast<float>(per)});
    bpart(0);
    const glm::ivec3 o = scratch.spec().origin;
    // 27.19: inside a production volume's box its occupancy cache IS this lookup (one m_state call per 1/8 m voxel), cached -
    // read from it while it is current (5-7 ms of a tile's record call was 140 k m_state calls); elsewhere, or stale, the world
    const uint64_t rev = m_revision ? m_revision() : 0;
    std::vector<const Av*> caches;
    for (const auto& av : m_avs)
        if (av->per == per && !av->occDirty && av->occRevision == rev && av->occCache.size() == av->grid->cellCount()) caches.push_back(av.get());
    // 57.7: the world is asked a 1 m cube at a time (refreshOccupancy's 51.3 path), cell by cell only through a mixed cube. Asked per
    // fine cell, a tile was ~187,000 calls on the legacy 1/9 path: the ~36 tiles built at once over a slept 40 x 40 m patch were 180 ms of ONE frame (live,
    // WaterBench_Creek, sleep.9 of the sleep.* laps) - the 250 ms frame 57.6 found each time a lake's patch goes back to the record
    const bool byCube = m_cubeState && !s_cubeOccupancyOffForTest;
    if (byCube) {
        const int cnx = scratch.nx() / per, cny = scratch.ny() / per, cnz = scratch.nz() / per;   // the scratch starts and ends on cubes
        for (int cz = 0; cz < cnz; ++cz) for (int cy = 0; cy < cny; ++cy) for (int cx = 0; cx < cnx; ++cx) {
            const int q = m_cubeState(glm::ivec3(o.x / per + cx, o.y / per + cy, o.z / per + cz));
            const Occ v = q == 1 ? Occ::Solid : (q == 2 ? Occ::Unknown : Occ::Air);
            for (int z = cz * per; z < cz * per + per; ++z) for (int y = cy * per; y < cy * per + per; ++y) for (int x = cx * per; x < cx * per + per; ++x) {
                if (q != 3) { scratch.occ(x, y, z) = v; continue; }
                const int s = m_state ? m_state(o + glm::ivec3(x, y, z)) : 0;
                scratch.occ(x, y, z) = s == 1 ? Occ::Solid : (s == 2 ? Occ::Unknown : Occ::Air);
            }
        }
    }
    for (int z = 0; z < scratch.nz(); ++z) for (int x = 0; x < scratch.nx(); ++x) {
        const Av* src = nullptr;
        glm::ivec3 l(0);
        for (const Av* av : caches) {
            l = o + glm::ivec3(x, 0, z) - av->grid->spec().origin;
            if (l.x >= 0 && l.z >= 0 && l.x < av->grid->nx() && l.z < av->grid->nz()) { src = av; break; }
        }
        for (int y = 0; y < scratch.ny(); ++y) {
            const int ly = o.y + y - (src ? src->grid->spec().origin.y : 0);
            if (src && ly >= 0 && ly < src->grid->ny()) { scratch.occ(x, y, z) = src->occCache[src->grid->idx(l.x, ly, l.z)]; continue; }
            if (byCube) continue;   // read above
            const int s = m_state ? m_state(o + glm::ivec3(x, y, z)) : 0;   // one canonical 1/8 m voxel
            scratch.occ(x, y, z) = s == 1 ? Occ::Solid : (s == 2 ? Occ::Unknown : Occ::Air);
        }
    }
    bpart(1);
    recordSurfaceField(scratch, kept, t.field);
    bpart(2);
    if (!whole.empty()) {
        // 51.4d: a run extracted from the window's floor is a clipped one - its bottom is the recorded run's (the one holding its top)
        std::unordered_map<uint64_t, const ColumnRuns*> byCol;
        for (const auto& c : whole) byCol[(static_cast<uint64_t>(static_cast<uint32_t>(c.x)) << 32) | static_cast<uint32_t>(c.z)] = &c;
        const float hf = t.field.h, floorY = clipY;
        auto floorDivI = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
        for (int fz = 0; fz < t.field.nz; ++fz) for (int fx = 0; fx < t.field.nx; ++fx) {
            SurfaceColumn& sc = t.field.cols[static_cast<size_t>(fx) + static_cast<size_t>(t.field.nx) * fz];
            const int n = std::min(static_cast<int>(sc.runs + 0.5f), kSurfaceMaxRuns);
            if (n <= 0) continue;
            const int wx = floorDivI(t.field.origin.x + fx, per), wz = floorDivI(t.field.origin.z + fz, per);
            const auto it = byCol.find((static_cast<uint64_t>(static_cast<uint32_t>(wx)) << 32) | static_cast<uint32_t>(wz));
            if (it == byCol.end()) continue;
            for (int r = 0; r < n; ++r) {
                if (std::abs(sc.bottom[r] - floorY) > 0.5f * hf) continue;   // not cut by the window
                for (const ColumnRun& w : it->second->runs)
                    if (w.bottomY < floorY && w.topY >= sc.top[r] - hf) { sc.bottom[r] = w.bottomY; break; }
            }
        }
    }
    if (!s_seaDrawOffForTest) {
        // 55.5 (W6.2b) B1: a column a live volume draws is ANOTHER drawer's (27.15: runs < 0, its top = bottom: no level to meet) -
        // dropped, it read as an empty neighbour and the mesher walled the volume's box from the record's top down to the bed (the
        // owner's "gaps" on w62_clip: a water wall where the band was lower, a see-through sliver over the bed where it was higher)
        for (int fz = 0; fz < t.field.nz; ++fz) for (int fx = 0; fx < t.field.nx; ++fx) {
            const int wx = seaFloorDiv(t.field.origin.x + fx, per), wz = seaFloorDiv(t.field.origin.z + fz, per);
            if (!owned(wx, wz)) continue;
            SurfaceColumn& sc = t.field.cols[static_cast<size_t>(fx) + static_cast<size_t>(t.field.nx) * fz];
            sc = SurfaceColumn{}; sc.top[0] = sc.bottom[0] = 0.0f; sc.runs = -1.0f;
        }
        // B2: the sea's depth at every corner (the drawn swell's limit; 0 off the sea and on a waterline)
        const SeaDepthGrid g = seaDepthGridFor(lo, hi);
        const int cnx = t.field.nx + 1, cnz = t.field.nz + 1;
        t.field.seaQ.assign(static_cast<size_t>(cnx) * static_cast<size_t>(cnz), 0);
        bool any = false;
        for (int cz = 0; cz < cnz; ++cz) for (int cx = 0; cx < cnx; ++cx) {
            const uint32_t q = seaCornerQ(g, t.field.origin.x + cx, t.field.origin.z + cz, per);
            t.field.seaQ[static_cast<size_t>(cx) + static_cast<size_t>(cnx) * cz] = static_cast<uint8_t>(q);
            any = any || q != 0u;
        }
        if (!any) t.field.seaQ.clear();
    } else t.field.seaQ.clear();
    // 58.5: the record's current drawn - a recorded river's tile carried no flow (u = w = 0) while a simulated reach over the same
    // river carries its own: the shader draws moving water choppier (roughness + 0.45 x flow, streaks), so one river looked calm where
    // recorded and rough where simulated, with the reach's box edge between (the flow debug view: green reach, black record). The
    // current a column of the record holds is m_recordCurrent's (W5.1's recordCurrentAt) - read once a 1 m column, on its top run
    if (m_recordCurrent && !s_recordFlowOffForTest) {
        for (int bz = 0; bz < t.field.nz; bz += per) for (int bx = 0; bx < t.field.nx; bx += per) {
            float top = -1e30f, bottom = 0.0f;
            for (int k = 0; k < per && bz + k < t.field.nz; ++k) for (int i = 0; i < per && bx + i < t.field.nx; ++i) {
                const SurfaceColumn& c = t.field.at(bx + i, bz + k); const int n = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
                if (n > 0 && c.top[n - 1] > top) { top = c.top[n - 1]; bottom = c.bottom[n - 1]; }
            }
            if (top < -1e29f) continue;
            const int wx = seaFloorDiv(t.field.origin.x + bx, per), wz = seaFloorDiv(t.field.origin.z + bz, per);
            const glm::vec2 u = m_recordCurrent(wx, wz, top, bottom);
            if (u.x == 0.0f && u.y == 0.0f) continue;
            for (int k = 0; k < per && bz + k < t.field.nz; ++k) for (int i = 0; i < per && bx + i < t.field.nx; ++i) {
                SurfaceColumn& c = t.field.cols[static_cast<size_t>(bx + i) + static_cast<size_t>(t.field.nx) * (bz + k)];
                if (c.runs >= 0.5f) { c.u = u.x; c.w = u.y; }
            }
        }
    }
    bpart(3);
    t.field.source = kRecordDrawSourceBit | ((tx & 0x7FFF) << 15) | (tz & 0x7FFF);   // never a volume id (those count up from 1)
    t.field.version = ++m_recordBuilds;
    t.field.colsVersion = t.field.version;   // 58.3: built - the columns are new
    ++m_recordStats.tileBuilds;
    // 58.3: takeMotion's rule, here: a column whose top moved by more than kRecordMotionMoveM since the last build rose (a column dry
    // before or now has no reference - as the scan); the box waits for takeMotion (pending, unioned with one not yet emitted)
    if (!oldTops.empty() && oldOrigin == t.field.origin && oldNx == t.field.nx && oldNz == t.field.nz) {
        for (int z = 0; z < t.field.nz; ++z) for (int x = 0; x < t.field.nx; ++x) {
            const size_t i = static_cast<size_t>(x) + static_cast<size_t>(t.field.nx) * z;
            const SurfaceColumn& c = t.field.cols[i];
            const int runs = static_cast<int>(c.runs + 0.5f);
            if (runs <= 0 || std::isnan(oldTops[i])) continue;
            const float top = c.top[std::min(runs, kSurfaceMaxRuns) - 1];
            if (std::abs(top - oldTops[i]) <= kRecordMotionMoveM) continue;
            const glm::vec2 wc((t.field.origin.x + x + 0.5f) * t.field.h, (t.field.origin.z + z + 0.5f) * t.field.h);
            if (!t.risePending) { t.risePending = true; t.riseCols = 0; t.riseLo = t.riseHi = wc; t.riseYLo = t.riseYHi = top; }
            t.riseLo = glm::min(t.riseLo, wc); t.riseHi = glm::max(t.riseHi, wc); t.riseYLo = std::min(t.riseYLo, top); t.riseYHi = std::max(t.riseYHi, top);
            ++t.riseCols;
        }
    }
    t.field.rippleLayer = (m_riverLayer && m_riverSlot >= 0 && m_rstats.on) ? m_riverSlot : -1;   // 54.4: the river ripple layer
    t.field.look = packLook(lookAt(tx * T + T / 2, tz * T + T / 2));
}

namespace {
// A live field uses runs >= 1 for simulated water. A recorded tile inside that same field uses
// runs == -1 and carries the record's wet interval in top[0]/bottom[0] so another drawer owns the
// surface. It is still the same body of water: treating it as dry turns every retained 8 m record
// tile into an invisible wall that reflects the fine splash wave.
bool rippleColumnWet(const SurfaceColumn& c) {
    return c.runs >= 0.5f || (c.runs < 0.0f && c.top[0] > c.bottom[0]);
}
}  // namespace

// 58.3 item 1: a ripple layer's mask from its field's wet columns. The lattice pitch divides the field's cell (per = h / pitch, 1 at
// 1/8 m): lattice cell x lies in field column floorDiv(origin + x, per) - the float lookup per cell (two divides and floors, the
// +0.5 never crossing a column edge) gave the same and was 3.6-8 ms a call in a patch's first live frames (a new field each step, its
// wet columns changing as the tiles seeded). The float walk is kept as the reference (s_rippleMaskByFloatForTest)
void WaterCoreManager::buildRippleMask(const RippleLayer& L, const WaterSurfaceField& f, const std::vector<uint8_t>& wet, std::vector<uint8_t>& mask) const {
    const float d = RippleLayer::kPitch;
    const int per = static_cast<int>(std::lround(f.h / d));
    if (s_rippleMaskByFloatForTest || per < 1 || std::abs(per * d - f.h) > 1e-6f || wet.size() != f.cols.size()) {
        for (int z = 0; z < L.nz(); ++z) for (int x = 0; x < L.nx(); ++x) {
            const float wx = (L.origin().x + x + 0.5f) * d, wz = (L.origin().y + z + 0.5f) * d;
            const int cx = static_cast<int>(std::floor(wx / f.h)) - f.origin.x, cz = static_cast<int>(std::floor(wz / f.h)) - f.origin.z;
            const bool in = !(cx < 0 || cz < 0 || cx >= f.nx || cz >= f.nz);
            mask[L.idx(x, z)] = (in && rippleColumnWet(f.cols[static_cast<size_t>(cx) + static_cast<size_t>(f.nx) * cz])) ? 1 : 0;
        }
        return;
    }
    auto fd = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    // 58.10: the field column of each layer x once a call (it does not depend on z) - two divides a cell were ~1 ms of a wake frame
    std::vector<int> colOf(static_cast<size_t>(L.nx()));
    for (int x = 0; x < L.nx(); ++x) { const int cx = fd(L.origin().x + x, per) - f.origin.x; colOf[static_cast<size_t>(x)] = (cx >= 0 && cx < f.nx) ? cx : -1; }
    for (int z = 0; z < L.nz(); ++z) {
        const int cz = fd(L.origin().y + z, per) - f.origin.z;
        uint8_t* out = &mask[L.idx(0, z)];
        if (cz < 0 || cz >= f.nz) { std::fill(out, out + L.nx(), uint8_t(0)); continue; }
        const uint8_t* row = &wet[static_cast<size_t>(f.nx) * cz];
        for (int x = 0; x < L.nx(); ++x) { const int cx = colOf[static_cast<size_t>(x)]; out[x] = (cx >= 0 && row[cx]) ? 1 : 0; }
    }
}

long WaterCoreManager::rippleMaskDiffersForTest(int id, long* dryCells) {
    for (auto& a : m_avs) {
        if (a->id != id || !a->ripple) continue;
        const RippleLayer& L = *a->ripple;
        std::vector<uint8_t> wet(a->field.cols.size()), m1(static_cast<size_t>(L.nx()) * L.nz()), m2(m1.size());
        for (size_t i = 0; i < wet.size(); ++i) wet[i] = rippleColumnWet(a->field.cols[i]) ? 1 : 0;
        buildRippleMask(L, a->field, wet, m1);
        s_rippleMaskByFloatForTest = true; buildRippleMask(L, a->field, wet, m2); s_rippleMaskByFloatForTest = false;
        long n = 0, dry = 0; for (size_t i = 0; i < m1.size(); ++i) { n += m1[i] != m2[i]; dry += m2[i] == 0; }
        if (dryCells) *dryCells = dry;
        return n;
    }
    return -1;
}

std::vector<std::pair<glm::vec3, float>> WaterCoreManager::takeMotion(float moveM) {
    auto hp = WaterHostProfile::Clock::now();   // 27.28
    struct Lap { WaterHostProfile::Clock::time_point& t; ~Lap() { WaterHostProfile::lap("motion.1 takeMotion scan", t); } } lapAtExit{hp};
    std::vector<std::pair<glm::vec3, float>> out;
    m_motionStats = MotionStats{};
    if (m_motionPrevTops.size() != m_fields.size()) { m_motionPrevTops.assign(m_fields.size(), {}); m_motionSeen.assign(m_fields.size(), {}); }
    // 58.3: a record tile's rise was found when it was built (buildRecordTile) - emitted here, never scanned
    if (!s_recordMotionScanForTest)
        for (auto& [key, t] : m_recordTiles) {
            if (!t.risePending) continue;
            const glm::vec3 c(0.5f * (t.riseLo.x + t.riseHi.x), 0.5f * (t.riseYLo + t.riseYHi), 0.5f * (t.riseLo.y + t.riseHi.y));
            const float r = 0.5f * glm::length(glm::vec3(t.riseHi.x - t.riseLo.x, t.riseYHi - t.riseYLo, t.riseHi.y - t.riseLo.y)) + t.field.h;
            out.push_back({c, r}); ++m_motionStats.spheres; m_motionStats.lastRadius = r; m_motionStats.riseCols += t.riseCols;
            t.risePending = false; t.riseCols = 0;
        }
    for (size_t fi = 0; fi < m_fields.size(); ++fi) {
        const WaterSurfaceField& f = *m_fields[fi];
        if ((f.source & kRecordDrawSourceBit) && !s_recordMotionScanForTest) continue;   // 58.3: above
        if (f.gpuDrawn && m_gpu) {   // 29 S2: the device scanned it in the water's call (the covered columns; a frozen column cannot move)
            Av* av = nullptr;
            for (auto& a : m_avs) if (a->id == f.source) av = a.get();
            WaterCoreGpu::Volume::Motion mo;
            if (av && av->gpuVol && m_gpu->motionResult(*av->gpuVol, mo, true)) {
                MotionSeen& seen = m_motionSeen[fi];
                if (!mo.fresh) { m_motionStats.maxFlow = std::max(m_motionStats.maxFlow, seen.maxFlow); m_motionStats.flowCols += seen.flowCols; continue; }
                seen = MotionSeen{f.source, f.version, mo.maxFlow, mo.flowCols};
                m_motionStats.maxRise = std::max(m_motionStats.maxRise, mo.maxRise); m_motionStats.maxFlow = std::max(m_motionStats.maxFlow, mo.maxFlow);
                m_motionStats.riseCols += mo.riseCols; m_motionStats.flowCols += mo.flowCols;
                if (mo.riseCols <= 0) continue;
                const glm::vec2 lo((f.origin.x + mo.x0 + 0.5f) * f.h, (f.origin.z + mo.z0 + 0.5f) * f.h), hi((f.origin.x + mo.x1 + 0.5f) * f.h, (f.origin.z + mo.z1 + 0.5f) * f.h);
                const glm::vec3 c(0.5f * (lo.x + hi.x), 0.5f * (mo.y0 + mo.y1), 0.5f * (lo.y + hi.y));
                const float r = 0.5f * glm::length(glm::vec3(hi.x - lo.x, mo.y1 - mo.y0, hi.y - lo.y)) + f.h;
                out.push_back({c, r}); ++m_motionStats.spheres; m_motionStats.lastRadius = r;
                continue;
            }
        }
        // 26.30 step 3: the same field as the last scan (source + version): no column moved since, so nothing rose; its flow
        // figures stand (the scan cost 0.24 ms a frame on a sleeping 20 x 20 m pond)
        MotionSeen& seen = m_motionSeen[fi];
        const uint64_t colsKey = f.colsVersion != 0 ? f.colsVersion : f.version;   // 58.3: the columns' own version (a ripple slot bump is not motion)
        if (colsKey != 0 && seen.source == f.source && seen.version == colsKey) {
            m_motionStats.maxFlow = std::max(m_motionStats.maxFlow, seen.maxFlow); m_motionStats.flowCols += seen.flowCols;
            continue;
        }
        ++m_motionStats.hostFields; m_motionStats.hostCols += static_cast<long>(f.cols.size());   // 58.3 measurement
        if ((f.source & kRecordDrawSourceBit) == 0) ++m_motionStats.hostVolumeFields;
        const float maxFlowBefore = m_motionStats.maxFlow; const int flowColsBefore = m_motionStats.flowCols;
        m_motionStats.maxFlow = 0.0f;
        std::vector<float>& prev = m_motionPrevTops[fi];
        const bool havePrev = prev.size() == f.cols.size();
        std::vector<float> cur(f.cols.size(), std::numeric_limits<float>::quiet_NaN());
        glm::vec2 lo(1e30f), hi(-1e30f); float yLo = 1e30f, yHi = -1e30f; bool any = false;
        for (int z = 0; z < f.nz; ++z) for (int x = 0; x < f.nx; ++x) {
            const size_t i = static_cast<size_t>(x) + static_cast<size_t>(f.nx) * z;
            const SurfaceColumn& c = f.cols[i];
            const int runs = static_cast<int>(c.runs + 0.5f);
            if (runs <= 0) continue;
            // 20 (M2): a body at the top of the column - its drawn level is the body's (it flips ~25 cm as a floater
            // shifts across the cell), not water motion; counted, it woke every floater every frame (10 floaters
            // never settled). No reference is kept, so the column leaving the body does not read as motion either.
            if (c.bodyAtSurface > 0.0f) continue;
            const float top = c.top[std::min(runs, kSurfaceMaxRuns) - 1];
            const bool haveRef = havePrev && !std::isnan(prev[i]);
            const float dTop = haveRef ? std::abs(top - prev[i]) : 0.0f;
            cur[i] = (haveRef && dTop <= moveM) ? prev[i] : top;   // the reference moves only when the surface did
            const float flow = std::sqrt(c.u * c.u + c.w * c.w);
            m_motionStats.maxRise = std::max(m_motionStats.maxRise, dTop); m_motionStats.maxFlow = std::max(m_motionStats.maxFlow, flow);
            const bool rose = dTop > moveM;
            m_motionStats.riseCols += rose; m_motionStats.flowCols += flow > 0.08f;
            if (!rose) continue;
            const glm::vec2 wc((f.origin.x + x + 0.5f) * f.h, (f.origin.z + z + 0.5f) * f.h);
            lo = glm::min(lo, wc); hi = glm::max(hi, wc); yLo = std::min(yLo, top); yHi = std::max(yHi, top); any = true;
        }
        prev.swap(cur);
        seen = MotionSeen{f.source, colsKey, m_motionStats.maxFlow, m_motionStats.flowCols - flowColsBefore};
        m_motionStats.maxFlow = std::max(m_motionStats.maxFlow, maxFlowBefore);
        if (!any) continue;
        const glm::vec3 c(0.5f * (lo.x + hi.x), 0.5f * (yLo + yHi), 0.5f * (lo.y + hi.y));
        const float r = 0.5f * glm::length(glm::vec3(hi.x - lo.x, yHi - yLo, hi.y - lo.y)) + f.h;
        out.push_back({c, r}); ++m_motionStats.spheres; m_motionStats.lastRadius = r;
    }
    if (m_motionStats.hostCols > s_motionScanMax.cols) s_motionScanMax = {m_motionStats.hostFields, m_motionStats.hostVolumeFields, m_motionStats.hostCols};
    return out;
}

void WaterCoreManager::collectBirths(Av& av, float dt) {
    if (!m_dstats.on || av.transport != "eulerian") return;
    std::vector<DropletBirth> births;
    if (av.backend == "gpu") {
        std::vector<float> rec;
        // 26.30 step 3: the packed list - only the columns with births (it spread them over every column and scanned them all)
        if (!av.gpuVol || !m_gpu || !m_gpu->readBirthRecords(*av.gpuVol, rec)) return;
        const GridSpec& sp = av.grid->spec();
        const double V = static_cast<double>(av.h) * av.h * av.h;
        std::vector<std::pair<uint32_t, size_t>> order;   // column order, as the dense scan visited them (the pool's spawn order)
        for (size_t k = 0; k + 7 < rec.size(); k += 8) { uint32_t c; std::memcpy(&c, &rec[k + 7], 4); if (c < static_cast<uint32_t>(sp.dims.x * sp.dims.z)) order.push_back({c, k}); }
        std::sort(order.begin(), order.end());
        for (size_t oi = 0; oi < order.size(); ++oi) {
            if (oi + 1 < order.size() && order[oi + 1].first == order[oi].first) continue;   // a column listed twice: the later record (as readBirths)
            const uint32_t c = order[oi].first; const size_t k = order[oi].second;
            const float vol = rec[k];
            if (vol <= 0.0f) continue;
            const int x = static_cast<int>(c % static_cast<uint32_t>(sp.dims.x)), z = static_cast<int>(c / static_cast<uint32_t>(sp.dims.x));
            DropletBirth b;
            b.volume = static_cast<float>(vol * V);
            b.pos = glm::vec3((sp.origin.x + x + 0.5f) * av.h, (sp.origin.y + rec[k + 1] / vol) * av.h, (sp.origin.z + z + 0.5f) * av.h);
            b.vel = glm::vec3(rec[k + 2], rec[k + 3], rec[k + 4]) / vol;
            b.column = static_cast<int>(c);
            births.push_back(b);
        }
    } else {
        const BirthReport r = birthDroplets(*av.grid, dt, av.solver->params().gravity, births);
        m_dstats.scraps += r.scraps; m_dstats.sprays += r.sprays;
    }
    ++m_dropletTick;
    for (const DropletBirth& b : births) {
        m_dstats.bornM3 += b.volume; ++m_dstats.births;
        const double refused = m_pool.spawn(b, av.id, av.h, m_dstats.size, m_dropletTick);
        m_dstats.refusedM3 += refused;   // pool full: shown by none (51.11: the water never left the grid)
    }
}

void WaterCoreManager::stepDroplets(float dt) {
    m_dropletDraw.clear();
    if (m_pool.droplets().empty()) { m_dstats.alive = 0; return; }
    surfaceFields();   // each volume's field from its last step (cached per step)
    const float g = m_avs.empty() ? 9.81f : m_avs.front()->solver->params().gravity;
    std::vector<Droplet> landed;
    std::vector<glm::vec3> landAt;
    auto land = [&](Droplet& d, const glm::vec3& prev) -> bool {
        (void)prev;
        Av* av = volumeById(d.volumeId);
        if (!av) { landAt.push_back(d.pos); return true; }   // its volume is gone (destroy already discarded it; defensive)
        const WaterSurfaceField& f = av->field;
        if (f.nx <= 0 || f.cols.empty()) return false;
        int cx = static_cast<int>(std::floor(d.pos.x / f.h)) - f.origin.x, cz = static_cast<int>(std::floor(d.pos.z / f.h)) - f.origin.z;
        const bool outside = cx < 0 || cz < 0 || cx >= f.nx || cz >= f.nz;
        cx = std::clamp(cx, 0, f.nx - 1); cz = std::clamp(cz, 0, f.nz - 1);
        const SurfaceColumn& c = f.at(cx, cz);
        const glm::vec3 colXZ((f.origin.x + cx + 0.5f) * f.h, 0.0f, (f.origin.z + cz + 0.5f) * f.h);
        const int runs = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
        float top = -1e30f;
        for (int r = 0; r < runs; ++r) if (d.pos.y >= c.bottom[r] - 0.5f * f.h && d.pos.y <= c.top[r]) top = std::max(top, c.top[r]);
        // the ground: the highest solid cell in the column, or the box's floor - the solver treats everything outside the
        // grid as solid, so a box whose bottom IS the floor has no solid cell inside it (D-T1: its droplets fell forever)
        const float ground = std::max(c.solidTopY, static_cast<float>(f.origin.y) * f.h);
        if (outside) {   // left its volume's box: lands at the nearest column's surface (21.9 F1 - no wall in mid-air), counted
            const float y = runs > 0 ? c.top[runs - 1] : ground;
            if (d.pos.y > y) return false;   // still above the water there: let it fly
            landAt.push_back(glm::vec3(colXZ.x, y - 0.01f, colXZ.z));
            return true;
        }
        if (d.vel.y <= 0.0f && top > -1e29f) { landAt.push_back(glm::vec3(d.pos.x, std::min(d.pos.y, top - 0.01f), d.pos.z)); return true; }   // into the water
        if (d.pos.y <= ground) { landAt.push_back(glm::vec3(d.pos.x, ground + 0.01f, d.pos.z)); return true; }                                 // onto the ground
        if (d.age > 10.0f) { landAt.push_back(glm::vec3(d.pos.x, runs > 0 ? c.top[runs - 1] - 0.01f : ground + 0.01f, d.pos.z)); return true; }   // defensive: never fly forever
        return false;
    };
    m_pool.step(dt, g, land, landed);
    for (size_t i = 0; i < landed.size(); ++i) {
        Av* av = volumeById(landed[i].volumeId);
        if (!av) continue;
        m_dstats.landedM3 += landed[i].volume; ++m_dstats.landings;
        RippleLayer* landL = av->ripple ? av->ripple.get() : (av->isReach && m_riverLayer ? m_riverLayer.get() : nullptr);   // 54.4: a reach's rings are the river layer's
        if (landL && m_rstats.on && landed[i].vel.y < 0.0f) {   // 22.3.1: the drop's downward momentum, per unit area of its lattice cell
            const float d = RippleLayer::kPitch;
            landL->addImpulse(landAt[i].x, landAt[i].z, 1000.0f * landed[i].volume * -landed[i].vel.y / (d * d));
            ++m_rstats.impulses;
        }
        // 51.11: no deposit - the droplet carried no water (the owner's decision, 2026-10-11)
    }
    Phyxel::Core::Water::dropletDrawList(m_pool, m_dropletDraw);
    m_dstats.alive = static_cast<int>(m_pool.droplets().size());
}

std::vector<const RippleLayer*> WaterCoreManager::rippleLayers() const {
    std::vector<const RippleLayer*> out(kRippleMaxLayers, nullptr);
    if (!m_rstats.on) return out;
    for (const auto& av : m_avs)
        if (av->ripple && av->rippleSlot >= 0 && av->rippleSlot < kRippleMaxLayers) out[av->rippleSlot] = av->ripple.get();
    if (m_riverLayer && m_riverSlot >= 0 && m_riverSlot < kRippleMaxLayers) out[m_riverSlot] = m_riverLayer.get();   // 54.4
    return out;
}

WaterCoreManager::DisturbanceSnapshot WaterCoreManager::measureDrawnDisturbances(
    const glm::vec2& centre, float radiusM, float physicalSlopeThreshold,
    float rippleSlopeThreshold, float flowMpsThreshold) const {
    DisturbanceSnapshot out;
    const float q = RippleLayer::kPitch;
    radiusM = std::clamp(radiusM, q, 64.0f);
    const glm::vec2 lo = centre - glm::vec2(radiusM);
    const glm::vec2 hi = centre + glm::vec2(radiusM);
    out.nx = out.nz = std::max(1, static_cast<int>(std::ceil(2.0f * radiusM / q)));

    struct Sample {
        float y = -std::numeric_limits<float>::infinity();
        float physical = 0.0f, ripple = 0.0f, flow = 0.0f;
    };
    std::vector<Sample> samples(static_cast<size_t>(out.nx) * out.nz);
    const auto layers = rippleLayers();
    const glm::vec4 fade = rippleFade();
    auto rippleWeight = [&](const glm::vec2& xz) {
        if (fade.w < 0.0f) return 1.0f;
        const float d = glm::length(xz - glm::vec2(fade.x, fade.y));
        if (d <= fade.z) return 1.0f;
        if (d >= fade.w) return 0.0f;
        const float x = (d - fade.z) / std::max(fade.w - fade.z, 1.0e-6f);
        return 1.0f - x * x * (3.0f - 2.0f * x);
    };
    auto rippleSlopeAt = [&](int slot, const glm::vec2& xz) {
        if (slot < 0 || slot >= static_cast<int>(layers.size()) || !layers[static_cast<size_t>(slot)]) return 0.0f;
        const RippleLayer& l = *layers[static_cast<size_t>(slot)];
        const glm::vec2 cell = xz / q - glm::vec2(l.origin());
        const int x = static_cast<int>(std::floor(cell.x)), z = static_cast<int>(std::floor(cell.y));
        if (x <= 0 || z <= 0 || x + 1 >= l.nx() || z + 1 >= l.nz()) return 0.0f;
        const float dx = (l.height(x + 1, z) - l.height(x - 1, z)) * (0.5f / q);
        const float dz = (l.height(x, z + 1) - l.height(x, z - 1)) * (0.5f / q);
        return std::hypot(dx, dz) * rippleWeight(xz);
    };

    // Sample top quads directly instead of constructing a second render mesh. The first version
    // called buildWaterSurfaceMeshRect here; on RiverCarve that duplicated the renderer's mesh
    // work and reduced a diagnostic take to 7 fps, stretching a 1 s fall to more than 3 s. This is
    // the top-quad half of that mesher's corner rule, including the same quiet 4x4 filter.
    for (const WaterSurfaceField* f : m_fields) {
        if (!f || f->nx <= 0 || f->nz <= 0 || f->cols.empty()) continue;
        // Include record draw fields.  They cannot acquire solver motion, but the renderer changes
        // ownership from those fields to a live patch during activation.  Omitting them made this
        // measurement blind to the exact wake-square transition visible in diagnostic 9.
        if (f->insetCols) continue;
        const float fx0 = f->origin.x * f->h, fz0 = f->origin.z * f->h;
        const int x0 = std::clamp(static_cast<int>(std::floor((lo.x - fx0) / f->h)) - 2, 0, f->nx);
        const int z0 = std::clamp(static_cast<int>(std::floor((lo.y - fz0) / f->h)) - 2, 0, f->nz);
        const int x1 = std::clamp(static_cast<int>(std::ceil((hi.x - fx0) / f->h)) + 2, 0, f->nx);
        const int z1 = std::clamp(static_cast<int>(std::ceil((hi.y - fz0) / f->h)) + 2, 0, f->nz);
        if (x0 >= x1 || z0 >= z1) continue;
        auto col = [&](int x, int z) -> const SurfaceColumn* {
            if (x < 0 || z < 0 || x >= f->nx || z >= f->nz) return nullptr;
            const SurfaceColumn& c = f->at(x, z);
            return c.runs < 0.0f ? nullptr : &c;
        };
        auto overlap = [](const SurfaceColumn& c, float y0, float y1) {
            const int n = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
            for (int r = 0; r < n; ++r) if (c.top[r] > y0 && c.bottom[r] < y1) return r;
            return -1;
        };
        auto cornerY = [&](int x, int z, int cx, int cz, float runLo, float runHi, float ownTop) {
            float values[4] = {}; float sum = 0.0f; int n = 0; bool quiet = true;
            float recordSum = 0.0f; int recordN = 0;
            if (!s_meshOwnTopAtRecord)
                for (int dz = -1; dz <= 0; ++dz) for (int dx = -1; dx <= 0; ++dx) {
                    const int gx = x + cx + dx, gz = z + cz + dz;
                    if (gx < 0 || gz < 0 || gx >= f->nx || gz >= f->nz) continue;
                    const SurfaceColumn& g = f->at(gx, gz);
                    if (g.runs < 0.0f && g.top[0] > g.bottom[0] && g.bottom[0] < runHi && g.top[0] + f->h > runLo) {
                        recordSum += g.top[0]; ++recordN;
                    }
                }
            if (recordN) return recordSum / static_cast<float>(recordN);
            for (int dz = -1; dz <= 0; ++dz) for (int dx = -1; dx <= 0; ++dx) {
                const int nx = x + cx + dx, nz = z + cz + dz;
                const SurfaceColumn* c = col(nx, nz);
                if (!c) continue;
                quiet = quiet && c->u * c->u + c->w * c->w <= 0.0004f;
                if (nx == x && nz == z) { values[n++] = ownTop; sum += ownTop; continue; }
                const int r = overlap(*c, runLo, runHi);
                if (r >= 0) { const float v = visibleSurfaceTop(*c, r, f->insetCols); values[n++] = v; sum += v; }
            }
            if (n == 4) {
                std::sort(values, values + 4);
                const float immediate = 0.5f * (values[1] + values[2]);
                if (quiet && values[3] - values[0] < 0.01f) {
                    // The untouched lake is bit-flat. Its clamped 4x4 mean is exactly this same
                    // value, so avoid sixteen neighbour reads for virtually every baseline cell.
                    if (values[3] == values[0]) return immediate;
                    float broad[16] = {}; int broadN = 0;
                    for (int dz = -2; dz <= 1; ++dz) for (int dx = -2; dx <= 1; ++dx) {
                        const int nx = x + cx + dx, nz = z + cz + dz;
                        const SurfaceColumn* c = col(nx, nz);
                        if (!c) continue;
                        float v = ownTop;
                        if (nx != x || nz != z) {
                            const int r = overlap(*c, runLo, runHi);
                            if (r < 0) continue;
                            v = visibleSurfaceTop(*c, r, f->insetCols);
                        }
                        broad[broadN++] = std::clamp(v, values[0], values[3]);
                    }
                    if (broadN == 16) {
                        float total = 0.0f; for (float v : broad) total += v;
                        return total * (1.0f / 16.0f);
                    }
                    return immediate;
                }
            }
            return n ? sum / static_cast<float>(n) : ownTop;
        };
        const float fox = f->origin.x * f->h, foz = f->origin.z * f->h;
        for (int z = z0; z < z1; ++z) for (int x = x0; x < x1; ++x) {
            const SurfaceColumn& c = f->at(x, z);
            const int runs = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
            if (runs <= 0) continue;
            const int run = runs - 1;
            const float ownTop = visibleSurfaceTop(c, run, f->insetCols);
            const float runLo = c.bottom[run], runHi = c.top[run] + f->h;
            const float y00 = cornerY(x, z, 0, 0, runLo, runHi, ownTop);
            const float y10 = cornerY(x, z, 1, 0, runLo, runHi, ownTop);
            const float y11 = cornerY(x, z, 1, 1, runLo, runHi, ownTop);
            const float y01 = cornerY(x, z, 0, 1, runLo, runHi, ownTop);
            const float wx0 = fox + x * f->h, wz0 = foz + z * f->h;
            const glm::vec2 qlo(wx0, wz0), qhi(wx0 + f->h, wz0 + f->h);
            if (qhi.x < lo.x || qhi.y < lo.y || qlo.x >= hi.x || qlo.y >= hi.y) continue;
            glm::vec3 normal = glm::cross(glm::vec3(f->h, y11 - y00, f->h),
                                          glm::vec3(f->h, y10 - y01, -f->h));
            if (normal.y < 0.0f) normal = -normal;
            const float normalLength = glm::length(normal);
            normal = normalLength > 1.0e-12f ? normal / normalLength : glm::vec3(0.0f, 1.0f, 0.0f);
            const glm::vec2 visibleFlow = visibleSurfaceColumnFlow(c, run, f->insetCols);
            normal = visibleSurfaceNormal(normal, 0.0f, visibleFlow);
            const float physical = glm::length(glm::vec2(normal.x, normal.z)) / std::max(std::abs(normal.y), 1.0e-6f);
            const float flow = glm::length(visibleFlow);
            const int slot = f->rippleLayer;
            const float y = 0.25f * (y00 + y10 + y11 + y01);
            const int ix0 = std::clamp(static_cast<int>(std::floor((qlo.x - lo.x) / q)), 0, out.nx - 1);
            const int iz0 = std::clamp(static_cast<int>(std::floor((qlo.y - lo.y) / q)), 0, out.nz - 1);
            const int ix1 = std::clamp(static_cast<int>(std::ceil((qhi.x - lo.x) / q)), ix0 + 1, out.nx);
            const int iz1 = std::clamp(static_cast<int>(std::ceil((qhi.y - lo.y) / q)), iz0 + 1, out.nz);
            for (int iz = iz0; iz < iz1; ++iz) for (int ix = ix0; ix < ix1; ++ix) {
                const glm::vec2 world = lo + glm::vec2((ix + 0.5f) * q, (iz + 0.5f) * q);
                Sample& s = samples[static_cast<size_t>(ix) + static_cast<size_t>(out.nx) * iz];
                if (y + 1.0e-5f < s.y) continue; // only the uppermost drawn water at this x/z is visible
                const float ripple = rippleSlopeAt(slot, world);
                if (y > s.y + 1.0e-5f) s = Sample{};
                s.y = std::max(s.y, y);
                s.physical = std::max(s.physical, physical);
                s.ripple = std::max(s.ripple, ripple);
                s.flow = std::max(s.flow, flow);
            }
        }
    }

    const float thresholds[3] = {std::max(0.0f, physicalSlopeThreshold),
                                 std::max(0.0f, rippleSlopeThreshold),
                                 std::max(0.0f, flowMpsThreshold)};
    for (int channel = 0; channel < 3; ++channel) {
        std::vector<uint8_t> seen(samples.size(), 0);
        auto strength = [&](const Sample& s) { return channel == 0 ? s.physical : channel == 1 ? s.ripple : s.flow; };
        for (int sz = 0; sz < out.nz; ++sz) for (int sx = 0; sx < out.nx; ++sx) {
            const size_t seed = static_cast<size_t>(sx) + static_cast<size_t>(out.nx) * sz;
            if (seen[seed] || !std::isfinite(samples[seed].y) || strength(samples[seed]) < thresholds[channel]) continue;
            DisturbanceComponent c;
            c.channel = static_cast<DisturbanceComponent::Channel>(channel);
            c.boundsMin = glm::vec2(std::numeric_limits<float>::infinity());
            c.boundsMax = glm::vec2(-std::numeric_limits<float>::infinity());
            glm::vec3 sum(0.0f);
            std::vector<glm::ivec2> stack{glm::ivec2(sx, sz)}; seen[seed] = 1;
            while (!stack.empty()) {
                const glm::ivec2 p = stack.back(); stack.pop_back();
                const size_t i = static_cast<size_t>(p.x) + static_cast<size_t>(out.nx) * p.y;
                const glm::vec2 xz = lo + glm::vec2((p.x + 0.5f) * q, (p.y + 0.5f) * q);
                const glm::vec3 world(xz.x, samples[i].y, xz.y);
                const float raw = strength(samples[i]);
                sum += world; ++c.cells;
                c.boundsMin = glm::min(c.boundsMin, xz - glm::vec2(0.5f * q));
                c.boundsMax = glm::max(c.boundsMax, xz + glm::vec2(0.5f * q));
                if (raw > c.peakRaw) { c.peakRaw = raw; c.peakWorld = world; }
                for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dz == 0) continue;
                    const int x = p.x + dx, z = p.y + dz;
                    if (x < 0 || z < 0 || x >= out.nx || z >= out.nz) continue;
                    const size_t ni = static_cast<size_t>(x) + static_cast<size_t>(out.nx) * z;
                    if (!seen[ni] && std::isfinite(samples[ni].y) && strength(samples[ni]) >= thresholds[channel]) {
                        seen[ni] = 1; stack.push_back(glm::ivec2(x, z));
                    }
                }
            }
            c.centroid = sum / static_cast<float>(c.cells);
            c.areaM2 = c.cells * q * q;
            c.peakDisplay = 1.0f - std::exp(-c.peakRaw * (channel == 2 ? 40.0f : 80.0f));
            out.components.push_back(c);
        }
    }
    return out;
}

bool WaterCoreManager::readSolidsForTest(int id, std::vector<float>& device, std::vector<float>& cpuWake) {
    for (auto& av : m_avs) {
        if (av->id != id || !av->gpuVol || !m_gpu) continue;
        cpuWake = av->solver->solidWake();
        return m_gpu->readSolidForTest(*av->gpuVol, device);
    }
    return false;
}

std::vector<WaterCoreManager::RippleSlotInfo> WaterCoreManager::rippleSlots() const {
    std::vector<RippleSlotInfo> out;
    for (const auto& av : m_avs) {
        if (av->rippleSlot < 0) continue;
        RippleSlotInfo i; i.slot = av->rippleSlot; i.volumeId = av->id;
        if (av->ripple) { i.origin = av->ripple->origin(); i.nx = av->ripple->nx(); i.nz = av->ripple->nz(); }
        out.push_back(i);
    }
    if (m_riverSlot >= 0) {   // 54.4: the river layer (volume id -1)
        RippleSlotInfo i; i.slot = m_riverSlot; i.volumeId = -1;
        if (m_riverLayer) { i.origin = m_riverLayer->origin(); i.nx = m_riverLayer->nx(); i.nz = m_riverLayer->nz(); }
        out.push_back(i);
    }
    std::sort(out.begin(), out.end(), [](const RippleSlotInfo& a, const RippleSlotInfo& b) { return a.slot < b.slot; });
    return out;
}

glm::vec4 WaterCoreManager::rippleFade() const {
    if (!m_rstats.on || !s_locality.rippleReach) return glm::vec4(0.0f, 0.0f, 0.0f, -1.0f);   // far < 0: weight 1 everywhere
    const float far = std::clamp(s_locality.rippleM, 0.0f, WaterLocality::kRippleMMax);
    return glm::vec4(m_view.x, m_view.z, std::max(0.0f, far - std::clamp(s_locality.rippleFadeM, 0.0f, far)), far);
}

void WaterCoreManager::assignRippleSlots() {
    const WaterLocality& loc = s_locality;
    const bool reach = loc.rippleReach;
    const float r = std::clamp(loc.rippleM, 0.0f, WaterLocality::kRippleMMax);
    const int side = WaterLocality::rippleWindowSide(r);
    if (reach != m_rippleReachLast) {   // a switch of rule: refusals start again (off: first come again, from the ponds now live)
        for (auto& av : m_avs) av->rippleRefused = false;
        m_rippleReachLast = reach;
    }
    auto boxD = [&](const Av& av) {
        return WaterLocality::horizontalDistanceToBox(m_view, glm::vec2(av.minVoxel.x, av.minVoxel.z), glm::vec2(av.maxVoxel.x + 1, av.maxVoxel.z + 1));
    };
    // 54.4: a reach takes no layer of its own while the river layer covers it
    auto eligible = [this](const Av& av) { return av.transport == "eulerian" && !(av.isReach && riverCoversReaches()); };
    // drop: a layer made under the other rule; with the reach on, a pond beyond r + kRippleDropM, or a window whose side r changed
    for (auto& up : m_avs) {
        Av& av = *up;
        if (!av.ripple && av.rippleSlot < 0) continue;
        bool drop = av.rippleReachMade != reach || (av.isReach && riverCoversReaches());   // 54.4
        if (!drop && reach) {
            const int boxX = (av.maxVoxel.x - av.minVoxel.x + 1) * kWaterCellsPerMeter;
            const int boxZ = (av.maxVoxel.z - av.minVoxel.z + 1) * kWaterCellsPerMeter;
            drop = r <= 0.0f || boxD(av) > r + WaterLocality::kRippleDropM ||
                   (av.ripple && (av.ripple->nx() != std::min(side, boxX) || av.ripple->nz() != std::min(side, boxZ)));
        }
        if (!drop) continue;
        av.ripple.reset(); av.rippleSlot = -1; av.rippleMaskVersion = 0; av.rippleMaskKey = glm::ivec4(0);
        ++m_rstats.dropped;
    }
    bool used[kRippleMaxLayers] = {};
    for (const auto& av : m_avs) if (av->rippleSlot >= 0 && av->rippleSlot < kRippleMaxLayers) used[av->rippleSlot] = true;
    {   // 54.4 (W5.3): the river layer - wanted while river water (a non-zero record current, or a reach) lies in its window; its slot
        // is taken before any waiting pond's (it holds the river's ripples across every reach swap); a held slot is never taken away
        const int rside = WaterLocality::rippleWindowSide(r);
        bool wanted = false;
        m_riverStats.waiting = 0;
        if (riverCoversReaches() && r > 0.0f) {
            if (m_riverLayer && (m_riverLayer->nx() != rside || m_riverLayer->nz() != rside)) { m_riverLayer.reset(); ++m_riverStats.dropped; }   // ripple_m changed
            const glm::ivec2 o = riverWindowOrigin(m_riverLayer != nullptr, m_riverLayer ? m_riverLayer->origin() : glm::ivec2(0), rside);
            refreshRiverRecord(o, rside);
            bool reachIn = false;
            for (const auto& av : m_avs)
                if (av->isReach && av->minVoxel.x * kWaterCellsPerMeter < o.x + rside &&
                    (av->maxVoxel.x + 1) * kWaterCellsPerMeter > o.x &&
                    av->minVoxel.z * kWaterCellsPerMeter < o.y + rside &&
                    (av->maxVoxel.z + 1) * kWaterCellsPerMeter > o.y) reachIn = true;
            wanted = m_riverRec.riverCells > 0 || reachIn;
        }
        if (!wanted) {
            if (m_riverLayer) ++m_riverStats.dropped;
            m_riverLayer.reset(); m_riverSlot = -1;
        } else if (m_riverSlot < 0) {
            for (int s = 0; s < kRippleMaxLayers && m_riverSlot < 0; ++s) if (!used[s]) m_riverSlot = s;
            if (m_riverSlot < 0) m_riverStats.waiting = 1;
        }
        if (m_riverSlot >= 0) used[m_riverSlot] = true;
        m_riverStats.active = wanted && m_riverSlot >= 0;
    }
    auto take = [&](Av& av) {
        for (int s = 0; s < kRippleMaxLayers; ++s)
            if (!used[s]) { used[s] = true; av.rippleSlot = s; av.rippleReachMade = reach; ++m_rstats.made; return true; }
        return false;
    };
    m_rstats.waiting = 0;
    if (!reach) {   // exactly as before L2: first come (the volumes' order), a refusal sticky (22.5)
        for (auto& up : m_avs) {
            Av& av = *up;
            if (!eligible(av) || av.rippleSlot >= 0 || av.rippleRefused) continue;
            if (!take(av)) { av.rippleRefused = true; ++m_rstats.refused; }
        }
    } else if (r > 0.0f) {   // the nearest waiting pond within r first, ties by position; a held slot is never taken away
        std::vector<Av*> want;
        std::vector<std::pair<glm::ivec3, glm::ivec3>> boxes;
        for (auto& up : m_avs)
            if (eligible(*up) && up->rippleSlot < 0 && boxD(*up) <= r) { want.push_back(up.get()); boxes.emplace_back(up->minVoxel, up->maxVoxel); }
        for (size_t i : WaterLocality::nearestFirst(boxes, m_view))
            if (!take(*want[i])) ++m_rstats.waiting;
    }
    m_rstats.slotsHeld = 0;
    for (bool u : used) m_rstats.slotsHeld += u ? 1 : 0;
    m_rstats.windowSide = reach ? side : loc.rippleWindowCells;
}

RippleLayer& WaterCoreManager::rippleWindow(std::unique_ptr<RippleLayer>& layer, const glm::ivec3& minVoxel, const glm::ivec3& maxVoxel, bool gpu, bool reach) {
    const int boxX = (maxVoxel.x - minVoxel.x + 1) * kWaterCellsPerMeter;
    const int boxZ = (maxVoxel.z - minVoxel.z + 1) * kWaterCellsPerMeter;
    // 40 (L1): the window's side (default kColumnRippleWindow); L2 (43.2): with the reach on, derived from ripple_m
    const int win = reach ? WaterLocality::rippleWindowSide(s_locality.rippleM) : s_locality.rippleWindowCells;
    const int lnx = std::min(win, boxX), lnz = std::min(win, boxZ);
    // the window moves in 4 m steps (36 cells) - not every frame; the field keeps its world position across a move
    const glm::ivec2 want = WaterLocality::rippleWindowOrigin(layer != nullptr, layer ? layer->origin() : glm::ivec2(0), m_view, minVoxel, maxVoxel, lnx, lnz, reach);
    if (!layer) layer = std::make_unique<RippleLayer>(want, lnx, lnz, 9.81f);   // the border absorbs (RippleLayer's default - the pond's layer always had it)
    RippleLayer& L = *layer;
    if (want != L.origin()) {
        if (gpu) m_rgpu->syncPrev(L, liveRippleLayers());   // 25.34: the shift moves BOTH levels - the ring drained, the previous one back
        L.shiftOrigin(want);
        if (gpu) m_rgpu->markDirty(L);
    }
    return L;
}

glm::ivec2 WaterCoreManager::riverWindowOrigin(bool has, const glm::ivec2& cur, int side) const {
    // the reach rule's placement (L2) over an unbounded box: centred on the viewer, moved in kRippleMoveCells (4 m) steps
    const glm::ivec3 lo(-1000000, 0, -1000000), hi(1000000, 0, 1000000);
    return WaterLocality::rippleWindowOrigin(has, cur, m_view, lo, hi, side, side, true);
}

void WaterCoreManager::refreshRiverRecord(const glm::ivec2& origin, int side) {
    const glm::ivec4 key(origin.x, origin.y, side, 0);
    const uint64_t rev = (m_spanRevision ? m_spanRevision() : 0) * 1000003ull + m_riverSpanWrites * 7919ull + static_cast<uint64_t>(m_recordGen);
    if (key == m_riverRecKey && rev == m_riverRecRev && m_riverRec.nx == side) return;
    const auto t0 = std::chrono::steady_clock::now();
    const RecordColumnFn column = [this](int wx, int wz, float& top, float& bottom) {   // the cached record (followRiver's read)
        ColumnLevels lv;
        if (!recordColumnRuns(wx, wz, lv) || lv.n <= 0) return false;
        top = lv.top[0]; bottom = lv.bottom[0]; return true;
    };
    riverRippleFromRecord(origin, side, side, m_spanReader ? column : RecordColumnFn(), m_recordCurrent, m_riverRec, kWaterCellsPerMeter);
    m_riverRecKey = key; m_riverRecRev = rev;
    ++m_riverStats.rebuilds;
    m_riverStats.rebuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_riverStats.rebuildMsMax = std::max(m_riverStats.rebuildMsMax, m_riverStats.rebuildMs);
}

void WaterCoreManager::stepRiverRipple(float dt, bool gpu) {
    const auto t0 = std::chrono::steady_clock::now();
    RiverRippleStats& st = m_riverStats;
    st.wetCells = st.riverCells = st.reachCells = st.forcedCells = st.kinematicCells = 0;
    st.overlayVisitedCells = 0;
    st.copyMs = st.reachMs = st.forceMs = st.forceBuildMs = st.forceApplyMs = st.bodiesMs = st.countMs = 0.0;
    st.slot = m_riverSlot; st.side = 0;
    if (!m_riverStats.active || m_riverSlot < 0) { st.ms = 0.0; return; }
    const float r = std::clamp(s_locality.rippleM, 0.0f, WaterLocality::kRippleMMax);
    const int side = WaterLocality::rippleWindowSide(r);
    const glm::ivec2 want = riverWindowOrigin(m_riverLayer != nullptr, m_riverLayer ? m_riverLayer->origin() : glm::ivec2(0), side);
    if (!m_riverLayer) { m_riverLayer = std::make_unique<RippleLayer>(want, side, side, 9.81f); ++st.made; }   // the border absorbs
    RippleLayer& L = *m_riverLayer;
    using SC = std::chrono::steady_clock;
    auto msSince = [](SC::time_point a) { return std::chrono::duration<double, std::milli>(SC::now() - a).count(); };
    st.shiftMs = 0.0;
    if (want != L.origin()) {   // the window moved (4 m steps): the field keeps its world position (as every window)
        const auto ts = SC::now();
        // on the device, recorded after what is in flight - no wait (syncPrev's drain + fence waited behind the water's GPU work:
        // 103 ms worst a move, the first integration run); without a device state the CPU's copy is the newest: shifted here
        if (!(gpu && m_rgpu->shift(L, want))) { L.shiftOrigin(want); if (gpu) m_rgpu->markDirty(L); }
        st.shiftMs = msSince(ts); st.shiftMsMax = std::max(st.shiftMsMax, st.shiftMs);
    }
    refreshRiverRecord(L.origin(), side);   // a no-op unless the window moved or the record changed
    const auto tOverlay = SC::now();
    const auto tCopy = SC::now();
    const int nx = L.nx(), nz = L.nz();
    const size_t N = static_cast<size_t>(nx) * nz;
    const float d = RippleLayer::kPitch;
    // the cells: the record's, then every reach's surface over them (the awake volume wins its columns - readerColumn's rule)
    auto& mask = L.mask();
    mask = m_riverRec.wet;
    m_riverVel = m_riverRec.vel; m_riverDepth = m_riverRec.depth; m_riverTop = m_riverRec.top;
    m_riverIsReach.assign(N, 0);
    std::vector<float> nBedOf;   // per cell only where a reach holds it (its own n); else kRiverBedManning
    st.copyMs = msSince(tCopy);
    const auto tReach = SC::now();
    for (const auto& up : m_avs) {
        const Av& av = *up;
        if (!av.isReach) continue;
        const WaterSurfaceField& f = av.field;
        if (f.nx <= 0 || f.cols.empty()) continue;
        // the volume's box in lattice cells, clipped to the window
        const int bx0 = std::max(av.minVoxel.x * kWaterCellsPerMeter - L.origin().x, 0);
        const int bx1 = std::min((av.maxVoxel.x + 1) * kWaterCellsPerMeter - L.origin().x, nx);
        const int bz0 = std::max(av.minVoxel.z * kWaterCellsPerMeter - L.origin().y, 0);
        const int bz1 = std::min((av.maxVoxel.z + 1) * kWaterCellsPerMeter - L.origin().y, nz);
        if (bx0 >= bx1 || bz0 >= bz1) continue;
        const float nBed = av.solver->params().bedManning > 0.0f ? av.solver->params().bedManning : kRiverBedManning;
        if (nBedOf.empty()) nBedOf.assign(N, kRiverBedManning);
        std::vector<int> colOf(static_cast<size_t>(bx1 - bx0));
        for (int x = bx0; x < bx1; ++x)
            colOf[static_cast<size_t>(x - bx0)] = riverRippleFieldColumn(L.origin().x + x, d, f.h, f.origin.x);
        for (int z = bz0; z < bz1; ++z) {
            const int cz = riverRippleFieldColumn(L.origin().y + z, d, f.h, f.origin.z);
            for (int x = bx0; x < bx1; ++x) {
            const size_t i = L.idx(x, z);
            const int cx = colOf[static_cast<size_t>(x - bx0)];
            m_riverIsReach[i] = 1; nBedOf[i] = nBed;
            if (cx < 0 || cz < 0 || cx >= f.nx || cz >= f.nz) { mask[i] = 0; m_riverVel[i] = glm::vec2(0.0f); continue; }
            const SurfaceColumn& c = f.at(cx, cz);
            const int runs = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
            if (runs <= 0) { mask[i] = 0; m_riverVel[i] = glm::vec2(0.0f); continue; }
            mask[i] = 1; m_riverVel[i] = glm::vec2(c.u, c.w);
            m_riverTop[i] = c.top[runs - 1]; m_riverDepth[i] = std::max(c.top[runs - 1] - c.bottom[runs - 1], 1e-3f);
            ++st.reachCells;
            }
        }
    }
    st.reachMs = msSince(tReach);
    const auto tCount = SC::now();
    const RiverRippleActiveStats activeStats = riverRippleActiveCells(mask, m_riverVel, m_riverActive);
    st.wetCells = activeStats.wetCells; st.riverCells = activeStats.riverCells;
    st.countMs = msSince(tCount);
    // the forcing: the bed shear of the water's current within rippleM of the viewer (where the draw's fade shows it - amendment 1:
    // full to the reach, zero past it; the window's margin lies past it on every side after any move, so the absorbing rim is quiet)
    const uint32_t frame = ++m_riverFrame;
    std::vector<std::pair<uint32_t, float>> raw;
    const auto tForce = SC::now();
    if (m_flowForcing > 0.0f && m_rpattern.slope < 0.0f)
        st.forcedCells = riverRippleForceActiveSparse(m_riverActive, L.origin(), nx, nz, d,
            glm::vec2(m_view.x, m_view.z), r, m_riverVel, m_riverDepth, nBedOf,
            kRiverBedManning, m_flowForcing, dt, frame, raw);
    st.forceBuildMs = msSince(tForce);
    if (m_measureRiverForce) {
        struct ForceCandidate { uint32_t i; float speedSquared; float roughness; };
        std::vector<ForceCandidate> candidates;
        candidates.reserve(m_riverActive.size());
        const auto tMeasure = SC::now();
        const float r2 = r * r;
        for (const uint32_t ui : m_riverActive) {
            const size_t i = static_cast<size_t>(ui);
            if (i >= N || i >= m_riverVel.size() || i >= m_riverDepth.size()) continue;
            const int z = static_cast<int>(i / static_cast<size_t>(nx));
            const int x = static_cast<int>(i - static_cast<size_t>(z) * nx);
            const float wx = (L.origin().x + x + 0.5f) * d;
            const float wz = (L.origin().y + z + 0.5f) * d;
            const float dx = wx - m_view.x, dz = wz - m_view.z;
            if (dx * dx + dz * dz > r2) continue;
            const float speedSquared = m_riverVel[i].x * m_riverVel[i].x + m_riverVel[i].y * m_riverVel[i].y;
            if (speedSquared < 1e-6f) continue;
            const float roughness = nBedOf.empty() || i >= nBedOf.size() ? kRiverBedManning : nBedOf[i];
            candidates.push_back({ui, speedSquared, roughness});
        }
        const auto tShear = SC::now();
        std::vector<float> amplitudes;
        amplitudes.reserve(candidates.size());
        if (m_riverMeasureDepthBits.size() != N || m_riverMeasureOrigin != L.origin()) {
            m_riverMeasureDepthBits.assign(N, 0u);
            m_riverMeasureDepthSeen.assign(N, 0u);
            m_riverMeasureOrigin = L.origin();
        }
        int reachCandidates = 0, recordCandidates = 0;
        int depthFirst = 0, depthUnchanged = 0, depthChanged = 0;
        for (const ForceCandidate& c : candidates) {
            if (c.i < m_riverIsReach.size() && m_riverIsReach[c.i]) ++reachCandidates;
            else ++recordCandidates;
            uint32_t depthBits = 0;
            std::memcpy(&depthBits, &m_riverDepth[c.i], sizeof(depthBits));
            if (!m_riverMeasureDepthSeen[c.i]) ++depthFirst;
            else if (m_riverMeasureDepthBits[c.i] == depthBits) ++depthUnchanged;
            else ++depthChanged;
            m_riverMeasureDepthSeen[c.i] = 1;
            m_riverMeasureDepthBits[c.i] = depthBits;
            amplitudes.push_back(bedShearRippleImpulseSquared(c.speedSquared, m_riverDepth[c.i],
                c.roughness, m_flowForcing, dt));
        }
        const auto tHash = SC::now();
        std::vector<std::pair<uint32_t, float>> measuredRaw;
        measuredRaw.reserve(candidates.size());
        for (size_t k = 0; k < candidates.size(); ++k) {
            const size_t i = static_cast<size_t>(candidates[k].i);
            const int z = static_cast<int>(i / static_cast<size_t>(nx));
            const int x = static_cast<int>(i - static_cast<size_t>(z) * nx);
            uint32_t h = static_cast<uint32_t>(L.origin().x + x) * 73856093u ^
                         static_cast<uint32_t>(L.origin().y + z) * 19349663u ^ frame * 83492791u;
            h ^= h >> 13; h *= 0x5bd1e995u; h ^= h >> 15;
            const float xi = (h & 0xFFFFu) / 32767.5f - 1.0f;
            measuredRaw.emplace_back(candidates[k].i, amplitudes[k] * xi);
        }
        const auto tDone = SC::now();
        st.forceMeasureEnabled = true;
        st.forceMeasureFrame = frame;
        st.forceMeasureActive = static_cast<int>(m_riverActive.size());
        st.forceMeasureCandidates = static_cast<int>(candidates.size());
        st.forceMeasureProduced = static_cast<int>(measuredRaw.size());
        st.forceMeasureReachCandidates = reachCandidates;
        st.forceMeasureRecordCandidates = recordCandidates;
        st.forceMeasureDepthFirst = depthFirst;
        st.forceMeasureDepthUnchanged = depthUnchanged;
        st.forceMeasureDepthChanged = depthChanged;
        st.forceMeasureFilterMs = std::chrono::duration<double, std::milli>(tShear - tMeasure).count();
        st.forceMeasureShearMs = std::chrono::duration<double, std::milli>(tHash - tShear).count();
        st.forceMeasureHashMs = std::chrono::duration<double, std::milli>(tDone - tHash).count();
        st.forceMeasureTotalMs = std::chrono::duration<double, std::milli>(tDone - tMeasure).count();
    } else {
        st.forceMeasureEnabled = false;
    }
    st.overlayVisitedCells += static_cast<long>(N + m_riverActive.size());
    const auto tForceApply = SC::now();
    if (!raw.empty()) L.addImpulseCells(raw);
    st.forceApplyMs = msSince(tForceApply);
    st.forceMs = msSince(tForce);
    // bodies crossing the RECORD's surface: their whole vertical motion (no grid holds it); in a reach the 1/8 m grid holds the body
    // itself (the kinematic remainder is 0 there, as on the reach's own layer before)
    const auto tBodies = SC::now();
    for (const MovingSolid& b : m_rippleBodies) {
        if (std::abs(b.velocity.y) < 0.01f) continue;
        const glm::ivec2 c0 = L.cellAt(b.centre.x, b.centre.z);
        if (!L.inBounds(c0.x, c0.y)) continue;
        const size_t ic = L.idx(c0.x, c0.y);
        if (!mask[ic] || m_riverIsReach[ic]) continue;
        const float top = m_riverTop[ic];
        if (!(b.centre.y - b.halfExtents.y < top && b.centre.y + b.halfExtents.y > top)) continue;   // not at the waterline
        const glm::vec2 lo(b.centre.x - b.halfExtents.x, b.centre.z - b.halfExtents.z), hi(b.centre.x + b.halfExtents.x, b.centre.z + b.halfExtents.z);
        const glm::ivec2 a0 = L.cellAt(lo.x, lo.y), a1 = L.cellAt(hi.x, hi.y);
        for (int z = std::max(a0.y, 0); z <= std::min(a1.y, nz - 1); ++z) for (int x = std::max(a0.x, 0); x <= std::min(a1.x, nx - 1); ++x) {
            const size_t i = L.idx(x, z);
            if (!mask[i] || m_riverIsReach[i]) continue;
            const float x0 = (L.origin().x + x) * d, z0 = (L.origin().y + z) * d;
            const float ox = std::max(0.0f, std::min(x0 + d, hi.x) - std::max(x0, lo.x)), oz = std::max(0.0f, std::min(z0 + d, hi.y) - std::max(z0, lo.y));
            const float vhp = b.velocity.y * ox * oz / (d * d);
            if (std::abs(vhp) < 1e-5f) continue;
            L.setKinematic(x, z, vhp);
            ++st.kinematicCells; ++m_rstats.kinematicCellsTotal;
        }
    }
    st.bodiesMs = msSince(tBodies);
    m_updateCpu.rRiverCopy += st.copyMs; m_updateCpu.rRiverReach += st.reachMs; m_updateCpu.rRiverForce += st.forceMs;
    m_updateCpu.rRiverBodies += st.bodiesMs; m_updateCpu.rRiverCount += st.countMs;
    L.setBreakSlope(m_rstats.breakSlope);
    st.overlayMs = msSince(tOverlay); st.overlayMsMax = std::max(st.overlayMsMax, st.overlayMs);
    { const auto tl = SC::now(); stepLayer(L, dt, &m_riverVel); st.stepMs = msSince(tl); st.stepMsMax = std::max(st.stepMsMax, st.stepMs); m_updateCpu.rLayer += st.stepMs; }
    m_rstats.brokenM3 += L.takeBroken();
    ++m_rstats.layers; m_rstats.cells += static_cast<long>(N);
    if (!L.asleep()) ++m_rstats.awake;
    st.origin = L.origin(); st.side = side;
    st.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    st.msMax = std::max(st.msMax, st.ms);
}

void WaterCoreManager::stepRipples(float dt) {
    const auto t0 = std::chrono::steady_clock::now();
    m_rstats.layers = 0; m_rstats.awake = 0; m_rstats.cells = 0; m_rstats.kinematicCells = 0; m_rstats.handingOver = 0;
    if (!m_rstats.on) { m_rstats.ms = 0.0; return; }
    auto hpr = WaterHostProfile::Clock::now();   // 27.28
    surfaceFields();   // masks and body waterlines read each volume's field (cached per step)
    WaterHostProfile::lap("ripples.1 surfaceFields (= surf.*)", hpr);
    const bool gpu = rippleGpuOn();
    using RClock = std::chrono::steady_clock;
    auto rms = [](RClock::time_point a) { return std::chrono::duration<double, std::milli>(RClock::now() - a).count(); };
    { const auto tc = RClock::now(); if (gpu) m_rgpu->collect(liveRippleLayers()); m_updateCpu.rCollect = rms(tc); WaterHostProfile::add("ripples.2d GPU collect", rms(tc)); }   // 25.34: last frame's GPU step into the layers (heights, sleep)
    m_rstats.gpuStates = m_rgpu ? m_rgpu->statesHeld() : 0;
    assignRippleSlots();   // L2 (43.2): the renderer's atlas holds kRippleMaxLayers - off: first come, refused (22.5); on: by the reach
    m_rwindT += std::max(dt, 0.0f);   // A12 v2 (45.3) prototype: the gusts' clock
    const float d = RippleLayer::kPitch;
    for (auto& up : m_avs) {
        Av& av = *up;
        if (av.transport != "eulerian") continue;
        if (av.rippleSlot < 0) continue;
        // 26.13: a WINDOW over the volume (the regions' rule - one code path); a pond that fits is the whole box,
        // exactly the layer it had (the 512-cell refusal is gone: a 100 m creek volume gets a window instead of nothing)
        const auto tWin = RClock::now();
        RippleLayer& L = rippleWindow(av.ripple, av.minVoxel, av.maxVoxel, gpu, av.rippleReachMade);
        WaterHostProfile::add("ripples.2e window", rms(tWin));   // 58.3
        const WaterSurfaceField& f = av.field;
        if (f.nx <= 0 || f.cols.empty()) continue;
        auto column = [&](float wx, float wz) -> const SurfaceColumn* {
            const int cx = static_cast<int>(std::floor(wx / f.h)) - f.origin.x, cz = static_cast<int>(std::floor(wz / f.h)) - f.origin.z;
            return (cx < 0 || cz < 0 || cx >= f.nx || cz >= f.nz) ? nullptr : &f.at(cx, cz);
        };
        // the mask: water where the field's sub-column holds a run (solid and dry are masked: rings reflect)
        auto& mask = L.mask();
        const auto tMask = RClock::now();
        // 26.30 step 3: only when the window moved or a column gained or lost its water - 0.70 ms a frame on a sleeping 20 x 20 m
        // pond, ~1.5 ms on an awake 32 x 28 m one (a new field every step, the same water columns)
        const glm::ivec4 maskKey(L.origin().x, L.origin().y, L.nx(), L.nz());
        bool wetChanged = f.version == 0 || av.rippleMaskVersion != f.version;
        if (wetChanged && av.rippleMaskVersion != 0 && av.rippleWet.size() == f.cols.size()) {
            wetChanged = false;
            for (size_t i = 0; i < f.cols.size(); ++i) {
                const uint8_t wet = rippleColumnWet(f.cols[i]) ? 1 : 0;
                if (wet != av.rippleWet[i]) { wetChanged = true; break; }
            }
            av.rippleMaskVersion = f.version;
        }
        if (wetChanged || av.rippleMaskKey != maskKey || mask.size() != static_cast<size_t>(L.nx()) * L.nz()) {
            av.rippleWet.resize(f.cols.size());
            for (size_t i = 0; i < f.cols.size(); ++i) av.rippleWet[i] = rippleColumnWet(f.cols[i]) ? 1 : 0;
            buildRippleMask(L, f, av.rippleWet, mask);
            av.rippleMaskVersion = f.version; av.rippleMaskKey = maskKey;
        }
        m_updateCpu.rMask += rms(tMask);
        WaterHostProfile::add("ripples.2a mask", rms(tMask));   // 58.3: ripples.2 split (7-10 ms in a patch's first live frames)
        const auto tImp = RClock::now();
        if (m_rpattern.slope >= 0.0f) {   // 22.11 measurement: a uniform tilt, held (no bodies, no step)
            const float a = glm::radians(m_rpattern.azimuthDeg), gx = m_rpattern.slope * std::cos(a) * d, gz = m_rpattern.slope * std::sin(a) * d;
            std::vector<float> hp(static_cast<size_t>(L.nx()) * L.nz());
            for (int z = 0; z < L.nz(); ++z) for (int x = 0; x < L.nx(); ++x) hp[L.idx(x, z)] = gx * (x - 0.5f * L.nx()) + gz * (z - 0.5f * L.nz());
            L.pin(hp);
            if (gpu) m_rgpu->markDirty(L);   // 25.34: the pinned levels go up before any GPU step
        }
        // 22.3.2: bodies crossing the surface - the remainder of the kinematic condition the grid cannot hold
        const int per = std::max(1, static_cast<int>(std::lround(f.h / d)));   // lattice cells per grid column (3 at 1/3 m)
        for (const MovingSolid& b : m_rippleBodies) {
            if (std::abs(b.velocity.y) < 0.01f) continue;
            const SurfaceColumn* cc = column(b.centre.x, b.centre.z);
            if (!cc || cc->runs < 0.5f) continue;
            const float top = cc->top[std::min(static_cast<int>(cc->runs + 0.5f), kSurfaceMaxRuns) - 1];
            if (!(b.centre.y - b.halfExtents.y < top && b.centre.y + b.halfExtents.y > top)) continue;   // not at the waterline
            const glm::vec2 lo(b.centre.x - b.halfExtents.x, b.centre.z - b.halfExtents.z), hi(b.centre.x + b.halfExtents.x, b.centre.z + b.halfExtents.z);
            // grid columns the footprint touches, in lattice coordinates (world-aligned: column c spans lattice [c per, c per + per))
            const int gx0 = static_cast<int>(std::floor(lo.x / f.h)), gx1 = static_cast<int>(std::floor(hi.x / f.h));
            const int gz0 = static_cast<int>(std::floor(lo.y / f.h)), gz1 = static_cast<int>(std::floor(hi.y / f.h));
            for (int gz = gz0; gz <= gz1; ++gz) for (int gx = gx0; gx <= gx1; ++gx) {
                float fine[kWaterCellsPerMeter * kWaterCellsPerMeter]; float sum = 0.0f;
                const int n = std::min(per, kWaterCellsPerMeter);
                for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i) {
                    const float x0 = (gx * per + i) * d, z0 = (gz * per + j) * d;
                    const float ox = std::max(0.0f, std::min(x0 + d, hi.x) - std::max(x0, lo.x)), oz = std::max(0.0f, std::min(z0 + d, hi.y) - std::max(z0, lo.y));
                    fine[j * n + i] = ox * oz / (d * d); sum += fine[j * n + i];
                }
                const float coarse = sum / static_cast<float>(n * n);
                for (int j = 0; j < n; ++j) for (int i = 0; i < n; ++i) {
                    const float vhp = b.velocity.y * (fine[j * n + i] - coarse);
                    if (std::abs(vhp) < 1e-5f) continue;
                    L.setKinematic(gx * per + i - L.origin().x, gz * per + j - L.origin().y, vhp);
                    ++m_rstats.kinematicCells; ++m_rstats.kinematicCellsTotal;
                }
            }
        }
        // 26.13: a volume with a bed roughness (a creek) is CARRIED by its surface velocity and FORCED by the flow's bed shear -
        // the regions' rule (25.26 RC) read from the volume's surface field; a pond (n = 0) steps exactly as before
        const float nBed = av.solver->params().bedManning;
        std::vector<glm::vec2> vel;
        if (nBed > 0.0f && m_rpattern.slope < 0.0f) {
            const int nx = L.nx(), nz = L.nz();
            vel.assign(static_cast<size_t>(nx) * nz, glm::vec2(0.0f));
            const uint32_t frame = ++av.rippleFrame;
            std::vector<float> raw;
            for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) {
                const size_t i = L.idx(x, z);
                if (!mask[i]) continue;
                const SurfaceColumn* c = column((L.origin().x + x + 0.5f) * d, (L.origin().y + z + 0.5f) * d);
                if (!c) continue;
                vel[i] = glm::vec2(c->u, c->w);
                if (m_flowForcing <= 0.0f) continue;
                const float speed = std::sqrt(c->u * c->u + c->w * c->w);
                if (speed < 1e-3f) continue;
                const int top = std::min(static_cast<int>(c->runs + 0.5f), kSurfaceMaxRuns) - 1;
                const float depth = std::max(c->top[top] - c->bottom[top], 1e-3f);
                const float a = bedShearRippleImpulse(speed, depth, nBed, m_flowForcing, dt);   // 54.4: one formula with the river layer's
                // fade over the window's outer 8 m where its border is open (the ripples die away before the absorbing rim)
                const float edge = static_cast<float>(std::min(std::min(x, z), std::min(nx - 1 - x, nz - 1 - z)));
                const float fade = std::clamp(edge / 72.0f, 0.0f, 1.0f);
                if (fade <= 0.0f) continue;
                uint32_t hh = static_cast<uint32_t>(L.origin().x + x) * 73856093u ^ static_cast<uint32_t>(L.origin().y + z) * 19349663u ^ frame * 83492791u;
                hh ^= hh >> 13; hh *= 0x5bd1e995u; hh ^= hh >> 15;
                const float xi = (hh & 0xFFFFu) / 32767.5f - 1.0f;
                if (raw.empty()) raw.assign(static_cast<size_t>(nx) * nz, 0.0f);
                raw[i] = a * xi * fade;
            }
            if (!raw.empty()) L.addImpulseField(raw);
        }
        // A12 v2 (45.3) PROTOTYPE: the wind's gusts on a pond - a pressure pattern carried downwind; the rings make the waves
        if (m_rwind.pa > 0.0f && nBed <= 0.0f && m_rpattern.slope < 0.0f) {
            const int nx = L.nx(), nz = L.nz();
            const float a = glm::radians(m_rwind.deg), ca = std::cos(a), sa = std::sin(a);
            const float t = static_cast<float>(m_rwindT), tw = t / std::max(m_rwind.evolveS, 0.05f);
            auto hash = [](int x, int y, int z) {
                uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ static_cast<uint32_t>(z) * 83492791u;
                h ^= h >> 16; h *= 0x7feb352du; h ^= h >> 15; h *= 0x846ca68bu; h ^= h >> 16;
                return static_cast<float>(h & 0xFFFFFFu) / 16777216.0f;
            };
            auto noise3 = [&](float x, float y, float z) {   // value noise, 0..1
                const float fx = std::floor(x), fy = std::floor(y), fz = std::floor(z);
                const int ix = static_cast<int>(fx), iy = static_cast<int>(fy), iz = static_cast<int>(fz);
                auto s = [](float v) { return v * v * (3.0f - 2.0f * v); };
                const float tx = s(x - fx), ty = s(y - fy), tz = s(z - fz);
                auto lerp = [](float p, float q, float w) { return p + (q - p) * w; };
                const float c00 = lerp(hash(ix, iy, iz), hash(ix + 1, iy, iz), tx), c10 = lerp(hash(ix, iy + 1, iz), hash(ix + 1, iy + 1, iz), tx);
                const float c01 = lerp(hash(ix, iy, iz + 1), hash(ix + 1, iy, iz + 1), tx), c11 = lerp(hash(ix, iy + 1, iz + 1), hash(ix + 1, iy + 1, iz + 1), tx);
                return lerp(lerp(c00, c10, ty), lerp(c01, c11, ty), tz);
            };
            std::vector<float> raw(static_cast<size_t>(nx) * nz, 0.0f);
            for (int z = 0; z < nz; ++z) for (int x = 0; x < nx; ++x) {
                const size_t i = L.idx(x, z);
                if (!mask[i]) continue;
                const float wx = (L.origin().x + x + 0.5f) * d, wz = (L.origin().y + z + 0.5f) * d;
                const float along = (wx * ca + wz * sa - m_rwind.mps * t) / m_rwind.lengthM;   // carried downwind
                const float across = (-wx * sa + wz * ca) / (2.0f * m_rwind.lengthM);          // gust fronts longer across the wind
                raw[i] = m_rwind.pa * dt * (2.0f * noise3(along, across, tw) - 1.0f);
            }
            L.addImpulseField(raw);
        }
        L.setBreakSlope(m_rstats.breakSlope);
        {   // A12 (45.1): the hand-over - the water itself at rest (its own test, no droplets in flight) and only faint rings left: fade
            // them to sleep in m_handover.seconds instead of waiting for the film damping (59-76 s near, 44.7). A new source ends it
            // (lastMax is "unknown" after one until the next step).
            // once begun it holds while no new source arrives (lastMax "unknown") - a ring swinging back over the height must not
            // stop and restart the fade (the first live run began 5 hand-overs in one drop, 45.2)
            const bool faint = av.rippleHandingOver ? L.lastMax() < 1e29f : L.lastMax() < m_handover.heightM;
            const bool ho = m_handover.rate() > 0.0f && m_rpattern.slope < 0.0f && !L.asleep() && isAsleep(av) && !m_pool.anyFor(av.id) && faint;
            L.setExtraDamping(ho ? m_handover.rate() : 0.0f);
            const double now = std::chrono::duration<double>(RClock::now().time_since_epoch()).count();
            if (ho && !av.rippleHandingOver) { av.rippleHandingOver = true; av.rippleHandoverStart = now; ++m_rstats.handovers; }
            else if (!ho && av.rippleHandingOver) {
                av.rippleHandingOver = false;
                if (L.asleep()) m_rstats.lastHandoverS = static_cast<float>(now - av.rippleHandoverStart);
            }
            if (ho) ++m_rstats.handingOver;
        }
        WaterHostProfile::add("ripples.2b bodies + forcing + hand-over", rms(tImp));
        { const auto tl = RClock::now(); if (m_rpattern.slope < 0.0f) stepLayer(L, dt, vel.empty() ? nullptr : &vel); m_updateCpu.rLayer += rms(tl); WaterHostProfile::add("ripples.2c the layer step", rms(tl)); }
        if (av.rippleHandingOver && L.asleep()) {   // A12: a CPU step sleeps the rings inside it - the pond may record before the next frame looks
            av.rippleHandingOver = false;
            m_rstats.lastHandoverS = static_cast<float>(std::chrono::duration<double>(RClock::now().time_since_epoch()).count() - av.rippleHandoverStart);
        }
        m_rstats.brokenM3 += L.takeBroken();
        ++m_rstats.layers; m_rstats.cells += static_cast<long>(L.nx()) * L.nz();
        if (!L.asleep()) ++m_rstats.awake;   // the shape stats: refreshRippleShapeStats (on demand)
    }
    WaterHostProfile::lap("ripples.2 masks + layers", hpr);
    stepRiverRipple(dt, gpu);   // 54.4 (W5.3)
    WaterHostProfile::lap("ripples.3 the river layer", hpr);
    m_rstats.gpu = gpu;
    if (gpu) {
        { const auto ts = RClock::now(); m_rgpu->submit(); m_updateCpu.rSubmit = rms(ts); }   // 25.34: no wait - the next frame collects it
        const auto& g = m_rgpu->stats();
        m_rstats.gpuMs = g.gpuMs; m_rstats.gpuWaitMs = g.waitMs; m_rstats.gpuRecordMs = g.recordMs; m_rstats.gpuCollectMs = g.collectMs; m_rstats.gpuDispatches = g.dispatches; m_rstats.gpuLayers = g.layers;
        m_rstats.gpuStageSampleId = g.stageSampleId;
        m_rstats.gpuStageWholeMs = g.stageWholeMs;
        m_rstats.gpuStageSetupMs = g.stageSetupMs; m_rstats.gpuStageAdvectMs = g.stageAdvectMs;
        m_rstats.gpuStagePropagationMs = g.stagePropagationMs; m_rstats.gpuStageComponentsMs = g.stageComponentsMs;
        m_rstats.gpuStageSlopeLimitMs = g.stageSlopeLimitMs; m_rstats.gpuStageReadbackMs = g.stageReadbackMs;
    }
    m_rstats.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

std::vector<WaterCoreManager::JetRun> WaterCoreManager::scanDetachedRuns() {
    std::vector<JetRun> out;
    std::vector<float> f, s;
    for (auto& up : m_avs) {
        Av& av = *up;
        if (av.transport != "eulerian" || !av.grid) continue;
        const glm::ivec3 dims = av.grid->spec().dims;
        if (av.backend == "gpu" && av.gpuVol && m_gpu) { m_gpu->readCells(*av.gpuVol, "f", f); m_gpu->readCells(*av.gpuVol, "solid_s", s); }
        else { f = av.grid->fData(); s = av.grid->sData(); }
        if (f.size() != av.grid->cellCount()) continue;
        const bool haveS = s.size() == f.size();
        for (const DetachedRun& r : findDetachedRuns(dims, f.data(), haveS ? s.data() : nullptr, 0.001f / av.h)) {
            JetRun j; j.bottom = av.grid->cellCenterWorld(r.bottom.x, r.bottom.y, r.bottom.z);
            j.sumF = r.sumF; j.volume = r.sumF * av.h * av.h * av.h; j.cells = r.cells; j.isolated = r.isolated;
            out.push_back(j);
        }
    }
    return out;
}

std::vector<WaterCoreManager::WakeColumnState> WaterCoreManager::wakeColumnStates(
    const std::vector<glm::vec2>& points) const {
    std::vector<WakeColumnState> out(points.size());
    for (size_t pi = 0; pi < points.size(); ++pi) {
        const glm::vec2 p = points[pi];
        auto sample = [&](const Av& av, bool retiring) {
            if (!av.gpuVol) return false;
            const WaterCoreGpu::Volume& vol = *av.gpuVol;
            const float h = vol.spec.h;
            const int x = static_cast<int>(std::floor(p.x / h)) - vol.spec.origin.x;
            const int z = static_cast<int>(std::floor(p.y / h)) - vol.spec.origin.z;
            if (x < 0 || z < 0 || x >= vol.spec.dims.x || z >= vol.spec.dims.z) return false;
            const int bx = (x + vol.o.x) >> 3, bz = (z + vol.o.z) >> 3;
            if (bx < 0 || bz < 0 || bx >= vol.bn.x || bz >= vol.bn.z) return false;
            const size_t ci = static_cast<size_t>(bx) + static_cast<size_t>(vol.bn.x) * bz;
            auto bit = [ci](const std::vector<char>& v) { return ci < v.size() && v[ci] != 0; };
            WakeColumnState s;
            s.inVolume = true; s.volumeId = av.id; s.bx = bx; s.bz = bz;
            s.boundsMin = glm::vec2(vol.spec.origin.x + bx * 8 - vol.o.x,
                                    vol.spec.origin.z + bz * 8 - vol.o.z) * h;
            s.boundsMax = s.boundsMin + glm::vec2(8.0f * h);
            s.serial = vol.partialWakeSerial;
            s.quiet = ci < vol.colQuiet.size() ? vol.colQuiet[ci] : 0;
            s.transition = ci < vol.colTransitionLast.size()
                ? static_cast<int>(static_cast<signed char>(vol.colTransitionLast[ci])) : 0;
            s.frozen = bit(vol.colFrozen); s.explicitWake = bit(vol.colWokeLast);
            s.moving = bit(vol.colMovingLast); s.awake = bit(vol.colAwakeLast);
            s.recorded = bit(vol.colRecorded); s.energyQuiet = bit(vol.colEnergyQuiet);
            s.wakeAll = vol.wakeAllLast; s.partialWake = vol.partialWake; s.retiring = retiring;
            out[pi] = s;
            return true;
        };
        bool found = false;
        for (const auto& up : m_avs) if (sample(*up, false)) { found = true; break; }
        if (!found) for (const auto& r : m_retiring) if (r.av && sample(*r.av, true)) break;
    }
    return out;
}

bool WaterCoreManager::surfaceAtWorld(float x, float z, float& level, float& top) const {
    for (const WaterSurfaceField* fp : m_fields) {
        const WaterSurfaceField& f = *fp;
        const int cx = static_cast<int>(std::floor(x / f.h)) - f.origin.x, cz = static_cast<int>(std::floor(z / f.h)) - f.origin.z;
        if (cx < 0 || cz < 0 || cx >= f.nx || cz >= f.nz) continue;
        const SurfaceColumn& c = f.at(cx, cz);
        const int runs = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
        if (runs <= 0) return false;
        level = c.top[0]; top = c.top[runs - 1];
        return true;
    }
    return false;
}

const std::vector<const WaterSurfaceField*>& WaterCoreManager::skinFields() {
    // A switched authored world can have a span reader installed even though its
    // authoritative span store is completely dry.  Record tiles already honor
    // m_recordAvailable; the far skin must do the same or it walks the full
    // clipmap (and aggregates tens of thousands of dry cells) every frame.  A
    // generated world is different: its worker can supply water outside the
    // resident span store, so keep the skin alive whenever that source exists.
    if (m_recordAvailable && !m_recordAvailable() && !m_skin.hasGeneratorSource()) {
        WaterSkin::Settings off = s_skin;
        off.on = false;
        m_skin.update(off, {});
        return m_skin.fields();
    }
    // 51.4 S3: the record tiles' own mask (the same radius, tile and on-switch), the live volumes' boxes, the record's revisions
    WaterSkin::Inputs in;
    in.view = m_view; in.drawM = s_locality.drawM; in.recordTilesOn = s_recordDraw.on && static_cast<bool>(m_spanReader);
    in.recordTileM = kRecordTile;
    // 51.5 (S4 step 1): the tiles that draw - built at least once (a stale tile keeps its last field); a pending one stays the skin's
    m_skinRecordDrawn.clear();
    for (const auto& [key, t] : m_recordTiles) if (t.spanRev != ~0ull) m_skinRecordDrawn.push_back(key);
    in.recordDrawn = &m_skinRecordDrawn;
    in.reader = &m_spanReader;
    in.spanRevision = m_spanRevision ? m_spanRevision() : 0;
    in.residentGlobal = m_resGlobal ? m_resGlobal() : 0; in.residentColumn = &m_resColumn;
    // 57.8: a RETIRING patch still draws its box until the switch - the skin leaves it to it, as to a live volume (the readers'
    // m_boxes do not hold it: bodies read the record). Without it the skin drew the box beside the ghost for the hand-over's frames
    // (TheFlyInToASplash...: one frame, 176 points drawn twice, the camera 600 m off - no tiles in range, the switch the next frame)
    m_skinBoxes = m_boxes;
    for (const auto& r : m_retiring) if (r.av) m_skinBoxes.emplace_back(r.lo, r.hi);
    in.volumeBoxes = &m_skinBoxes;
    // 51.7: a volume draws its box minus its RECORDED tiles (the record's); the revision follows the recorded tiles too
    uint64_t rv = m_avRevision * 1099511628211ull;
    for (const auto& r : m_retiring) if (r.av) { rv ^= static_cast<uint64_t>(r.av->id) << 29; rv *= 1099511628211ull; }   // 57.8
    for (const auto& av : m_avs) for (const auto& [tx, tz] : av->recordedTileList) { rv ^= (static_cast<uint64_t>(static_cast<uint32_t>(tx)) << 32) ^ static_cast<uint32_t>(tz) ^ (static_cast<uint64_t>(av->id) << 17); rv *= 1099511628211ull; }
    in.volumeBoxesRevision = rv;
    in.volumeDraws = [this](int x, int z) {
        for (const auto& av : m_avs)
            if (x >= av->minVoxel.x && x <= av->maxVoxel.x && z >= av->minVoxel.z && z <= av->maxVoxel.z && !columnRecorded(*av, x, z)) return true;
        for (const auto& r : m_retiring)   // 57.8: the ghost, until the switch
            if (r.av && x >= r.lo.x && x <= r.hi.x && z >= r.lo.z && z <= r.hi.z && !columnRecorded(*r.av, x, z)) return true;
        return false;
    };
    in.look = [this](int x, int z, float top) { return packLook(lookAt(x, z, top)); };
    in.storedChunks = &m_skinStoredList; in.storedRuns = &m_skinStoredRuns;   // 51.4f
    m_skin.update(s_skin, in);
    return m_skin.fields();
}

bool WaterCoreManager::drawnAtWorld(float x, float z, float& top, bool& recorded) const {
    bool any = false; top = -1e30f; recorded = false;
    for (const WaterSurfaceField* fp : m_fields) {
        const WaterSurfaceField& f = *fp;
        const int cx = static_cast<int>(std::floor(x / f.h)) - f.origin.x, cz = static_cast<int>(std::floor(z / f.h)) - f.origin.z;
        if (cx < 0 || cz < 0 || cx >= f.nx || cz >= f.nz) continue;
        const SurfaceColumn& c = f.at(cx, cz);
        const int runs = std::min(static_cast<int>(c.runs + 0.5f), kSurfaceMaxRuns);
        if (runs <= 0) continue;
        any = true; top = std::max(top, c.top[runs - 1]);
    }
    const int wx = static_cast<int>(std::floor(x)), wz = static_cast<int>(std::floor(z));
    for (const auto& av : m_avs) if (columnRecorded(*av, wx, wz)) recorded = true;
    return any;
}

int WaterCoreManager::seedsUndrawn() const {
    int n = 0;
    for (const auto& av : m_avs) {
        if (!av->gpuVol || !m_gpu || !av->field.gpuDrawn) continue;
        const uint64_t sent = m_gpu->callsSubmitted(*av->gpuVol);
        for (const auto& sp : av->seedPatches) if (sent <= sp.afterCall) ++n;
    }
    return n;
}

uint64_t WaterCoreManager::callsSubmittedForTest(int id) const {
    for (const auto& av : m_avs)
        if (av->id == id && av->gpuVol && m_gpu) return m_gpu->callsSubmitted(*av->gpuVol);
    return 0;
}

int WaterCoreManager::drawnClaimsAtWorld(float x, float z) const {
    int n = 0;
    for (const WaterSurfaceField* fp : m_fields) {
        const WaterSurfaceField& f = *fp;
        const int cx = static_cast<int>(std::floor(x / f.h)) - f.origin.x, cz = static_cast<int>(std::floor(z / f.h)) - f.origin.z;
        if (cx < 0 || cz < 0 || cx >= f.nx || cz >= f.nz) continue;
        if (std::min(static_cast<int>(f.at(cx, cz).runs + 0.5f), kSurfaceMaxRuns) > 0) ++n;
    }
    return n;
}

// ---- 57.8: the spread hand-over ----
// 57.7 measured a patch's return to the record at 116-124 ms in ONE frame, ~50 of it the ~36 record tiles over its box built at once.
// Now the patch RETIRES at its write-back: it leaves m_avs (so no step, no reader, no books, no owner - the record holds its water
// from this frame, as after the one-frame return) but keeps drawing its last surface; its box's tiles are built a few a frame into a
// HELD set while the tiles' old versions (the box's columns another drawer's) keep drawing; when the last is built, every held tile
// goes live and the patch is freed in one frame. Every point of the box has exactly one drawer every frame (51.3c's rule).
bool WaterCoreManager::retiringHolds(const std::pair<int, int>& key) const {
    for (const auto& r : m_retiring) if (std::find(r.todo.begin(), r.todo.end(), key) != r.todo.end() || r.held.count(key)) return true;
    return false;
}

void WaterCoreManager::beginRetire(int id, const glm::ivec3& lo, const glm::ivec3& hi) {
    auto it = std::find_if(m_avs.begin(), m_avs.end(), [id](const std::unique_ptr<Av>& a) { return a->id == id; });
    if (it == m_avs.end()) return;
    m_pool.drop(id);
    Retiring r; r.av = std::move(*it); r.lo = lo; r.hi = hi;
    m_avs.erase(it);
    r.av->field.rippleLayer = -1; ++r.av->field.version;   // asleep: its ripples were flat (sleepRested); its slot may be reused
    if (s_handoverGhostOffForTest) {   // TEST ONLY: the patch stops drawing now - the hole the ghost exists to cover
        if (r.av->gpuVol && m_gpu) m_gpu->destroyVolume(r.av->gpuVol);
        r.av.reset();
    }
    const int T = kRecordTile;
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const float rr = std::max(0.0f, s_locality.drawM);
    std::vector<std::pair<float, std::pair<int, int>>> keys;
    for (int tz = floorDiv(lo.z, T); tz <= floorDiv(hi.z, T); ++tz) for (int tx = floorDiv(lo.x, T); tx <= floorDiv(hi.x, T); ++tx) {
        if (WaterLocality::horizontalDistanceSqToBox(m_view, glm::vec2(static_cast<float>(tx * T), static_cast<float>(tz * T)),
                                                     glm::vec2(static_cast<float>(tx * T + T), static_cast<float>(tz * T + T))) > rr * rr)
            continue;   // out of range: W2's (as buildRecordTilesNow)
        const float dx = (tx + 0.5f) * T - m_view.x, dz = (tz + 0.5f) * T - m_view.z;
        keys.push_back({dx * dx + dz * dz, {tx, tz}});
    }
    std::sort(keys.begin(), keys.end());
    for (const auto& k : keys) r.todo.push_back(k.second);
    m_retiring.push_back(std::move(r));
    m_fields.clear(); for (const auto& a : m_avs) m_fields.push_back(&a->field);   // as destroy(): no stale pointer (the retiring one is re-added by surfaceFields)
    for (const auto& q : m_retiring) if (q.av) m_fields.push_back(&q.av->field);
    refreshBoxes();
    m_recordStats.retiring = static_cast<int>(m_retiring.size());
}

void WaterCoreManager::buildRetiringTile(Retiring& r, const std::pair<int, int>& key) {
    const uint64_t sr = m_spanRevision ? m_spanRevision() : 0, orv = m_revision ? m_revision() : 0;
    ++m_recordStats.sleepTilesBuilt;
    if (s_handoverHeldOffForTest) {   // TEST ONLY: live as built - beside the still-drawn patch
        RecordTile& t = m_recordTiles[key];
        buildRecordTile(key.first, key.second, t);
        remarkRecordedTile(key.first, key.second);
        t.spanRev = sr; t.occRev = orv; t.avRev = 0;
        return;
    }
    RecordTile& t = r.held[key];
    buildRecordTile(key.first, key.second, t);
    t.spanRev = sr; t.occRev = orv; t.avRev = 0;
}

void WaterCoreManager::switchRetiring(Retiring& r) {
    for (auto& [key, t] : r.held) {
        m_recordTiles[key] = std::move(t);
        remarkRecordedTile(key.first, key.second);   // 29 S1
    }
    r.held.clear();
    const int T = kRecordTile;
    m_recordBoxes.clear(); ++m_recordRevision;
    for (const auto& [key, t] : m_recordTiles)
        if (t.wet) m_recordBoxes.push_back({glm::ivec3(key.first * T, -1000000, key.second * T), glm::ivec3(key.first * T + T - 1, 1000000, key.second * T + T - 1)});
    // H2: its buffers freed a few a frame (pumpRelease, updateKeptMemory's budget) - freed at once they were 19.5 ms of this frame
    if (r.av && r.av->gpuVol && m_gpu) {
        // 58 item 1 (D9's cut): a patch's buffers kept for the next patch (the older spare given back, paced)
        int h = 0;
        if (r.av->isPatch && s_patchSpare.on && !s_handoverFreesAtOnceForTest && !s_locality.testKeepMemoryOff && s_locality.memoryM > 0.0f) {
            h = m_gpu->keepVolume(r.av->gpuVol);   // 0 = not keepable: destroyed as by destroyVolume
            if (h) {
                releasePatchSpare(); m_patchSpare = h; ++m_keptMem.patchSpareKept;
                if (r.av->grid) { m_gridSpare = std::move(r.av->grid); m_gridSpareCursor = 0; m_gridSpareClear = false; ++m_keptMem.gridSpareKept; }   // 58: its host grid too
            }
        } else m_gpu->destroyVolume(r.av->gpuVol, !s_handoverFreesAtOnceForTest);
        r.av->gpuVol = nullptr;
    }
    r.av.reset();
    m_recordStats.handoverFramesLast = r.frames;
    ++m_recordStats.handovers;
}

void WaterCoreManager::stepRetiring() {
    if (m_retiring.empty()) return;
    const int perFrame = s_recordDraw.handoverTilesPerFrame;
    int built = 0; bool switched = false;
    for (auto& r : m_retiring) {
        ++r.frames;
        // knob 0 or the record draw off meanwhile: the rest at once (the one-frame return)
        const bool all = perFrame <= 0 || !s_recordDraw.on || !m_spanReader;
        while (!r.todo.empty() && (all || built < perFrame)) {
            const auto key = r.todo.front(); r.todo.erase(r.todo.begin());
            if (s_recordDraw.on && m_spanReader) buildRetiringTile(r, key);
            ++built;
        }
        if (r.todo.empty()) { switchRetiring(r); switched = true; }
    }
    m_retiring.erase(std::remove_if(m_retiring.begin(), m_retiring.end(), [](const Retiring& r) { return r.todo.empty(); }), m_retiring.end());
    m_recordStats.handoverTilesMaxPerFrame = std::max(m_recordStats.handoverTilesMaxPerFrame, built);
    m_recordStats.retiring = static_cast<int>(m_retiring.size());
    if (switched) { m_fields.clear(); for (const auto& a : m_avs) m_fields.push_back(&a->field); for (const auto& q : m_retiring) if (q.av) m_fields.push_back(&q.av->field); }
}

void WaterCoreManager::finishRetiringOverlapping(const glm::ivec3& lo, const glm::ivec3& hi) {
    bool any = false;
    for (auto& r : m_retiring) {
        if (r.lo.x > hi.x || r.hi.x < lo.x || r.lo.z > hi.z || r.hi.z < lo.z) continue;
        while (!r.todo.empty()) { const auto key = r.todo.front(); r.todo.erase(r.todo.begin()); if (s_recordDraw.on && m_spanReader) buildRetiringTile(r, key); }
        switchRetiring(r);
        any = true;
    }
    if (!any) return;
    m_retiring.erase(std::remove_if(m_retiring.begin(), m_retiring.end(), [](const Retiring& r) { return r.todo.empty(); }), m_retiring.end());
    m_recordStats.retiring = static_cast<int>(m_retiring.size());
    m_fields.clear(); for (const auto& a : m_avs) m_fields.push_back(&a->field); for (const auto& q : m_retiring) if (q.av) m_fields.push_back(&q.av->field);
}

long WaterCoreManager::recordTilesDifferFromFreshForTest(const glm::ivec3& lo, const glm::ivec3& hi) {
    const int T = kRecordTile;
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    long differ = 0;
    for (int tz = floorDiv(lo.z, T); tz <= floorDiv(hi.z, T); ++tz) for (int tx = floorDiv(lo.x, T); tx <= floorDiv(hi.x, T); ++tx) {
        auto it = m_recordTiles.find({tx, tz});
        if (it == m_recordTiles.end()) continue;
        RecordTile fresh;
        buildRecordTile(tx, tz, fresh);
        const WaterSurfaceField& a = it->second.field; const WaterSurfaceField& b = fresh.field;
        if (it->second.wet != fresh.wet || a.nx != b.nx || a.nz != b.nz || a.origin != b.origin || a.cols.size() != b.cols.size()) {
            differ += std::max<long>(1, static_cast<long>(std::max(a.cols.size(), b.cols.size()))); continue; }
        for (size_t i = 0; i < a.cols.size(); ++i) if (std::memcmp(&a.cols[i], &b.cols[i], sizeof(SurfaceColumn)) != 0) ++differ;
    }
    return differ;
}

double WaterCoreManager::recordedWaterIn(const glm::ivec3& lo, const glm::ivec3& hi) const {
    if (!m_spanReader) return -1.0;
    std::vector<ColumnRuns> runs;
    m_spanReader(lo, hi, runs);
    double m = 0.0;
    for (const auto& c : runs) for (const auto& r : c.runs) m += static_cast<double>(r.topY - r.bottomY);
    return m;
}

int WaterCoreManager::dryRecordedColumns() const {
    // 27.16 measurement: columns a volume's field marks DRY (runs 0) inside its recorded tiles - the record draws them, the
    // volume's mesh walls them off as dry ground (a wall from its surface to the bed); a correct hand-over marks them -1
    int n = 0;
    for (const auto& av : m_avs) {
        const WaterSurfaceField& f = av->field;
        if (av->recordedTileList.empty() || f.cols.size() != static_cast<size_t>(f.nx) * f.nz) continue;
        const glm::ivec3 so = f.origin;
        for (const auto& [tx, tz] : av->recordedTileList) {
            const int x0 = std::max(0, tx * kTileVoxels * av->per - so.x), x1 = std::min(f.nx - 1, (tx + 1) * kTileVoxels * av->per - 1 - so.x);
            const int z0 = std::max(0, tz * kTileVoxels * av->per - so.z), z1 = std::min(f.nz - 1, (tz + 1) * kTileVoxels * av->per - 1 - so.z);
            for (int z = z0; z <= z1; ++z) for (int x = x0; x <= x1; ++x) if (f.at(x, z).runs > -0.5f) ++n;
        }
    }
    return n;
}

uint64_t WaterCoreManager::fieldsSignature(int x0, int z0, int x1, int z1) const {
    uint64_t sig = 1469598103934665603ull;
    int owners = 0;
    auto mix = [&sig](uint64_t v) { sig = (sig ^ v) * 1099511628211ull; sig ^= sig >> 29; };
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    for (const WaterSurfaceField* fp : m_fields) {
        const WaterSurfaceField& f = *fp;
        if (isRecordDrawField(f)) continue;   // L6: columnWater never reads a draw tile (the record's e.gen below keys those columns)
        const int per = std::max(1, static_cast<int>(std::lround(1.0f / f.h)));
        // the world columns columnWater answers from this field: wx * per - origin.x in [0, nx - per]
        const int fx0 = -floorDiv(-f.origin.x, per), fz0 = -floorDiv(-f.origin.z, per);
        const int fx1 = floorDiv(f.origin.x + f.nx - per, per), fz1 = floorDiv(f.origin.z + f.nz - per, per);
        if (fx1 < x0 || fx0 > x1 || fz1 < z0 || fz0 > z1) continue;
        if (f.version == 0) return 0;
        ++owners;
        mix(static_cast<uint64_t>(f.source)); if (!s_signatureIgnoresVersionForTest) mix(f.version);
    }
    {   // 32: where no field owns a column, columnWater reads the record - the tile's key carries what the record holds there
        bool recorded = false;
        for (int cz = floorDiv(z0, 32); cz <= floorDiv(z1, 32); ++cz)
            for (int cx = floorDiv(x0, 32); cx <= floorDiv(x1, 32); ++cx) {
                const RecordCol& e = recordCol(cx, cz);
                if (e.any) { recorded = true; mix(e.gen); mix((static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cz)); }
            }
        if (owners == 0 && !recorded) return kNoFieldsSignature;
    }
    return sig <= kNoFieldsSignature ? sig + 2 : sig;   // never 0 (unknown) or 1 (no fields)
}

bool WaterCoreManager::columnWater(int wx, int wz, float& surfaceY, glm::vec2& flow) const {
    for (const WaterSurfaceField* fp : m_fields) {
        const WaterSurfaceField& f = *fp;
        if (isRecordDrawField(f)) continue;   // L6 (§40.4): a body reads the record itself, never the viewer's draw tile
        const int per = std::max(1, static_cast<int>(std::lround(1.0f / f.h)));
        const int bx = wx * per - f.origin.x, bz = wz * per - f.origin.z;
        if (bx < 0 || bz < 0 || bx + per > f.nx || bz + per > f.nz) continue;
        // 20 (M2): skip sub-columns whose top holds a moving solid - the level there is the body's own, and a
        // floater reading it is a feedback loop (its displacement moved the surface it reads two frames later:
        // one wood piece bobbed forever, 16.33 <-> 16.58 m at its own column). Buoyancy refers to the water
        // AROUND it; only when every sub-column holds a body are they used.
        bool anyClear = false;
        for (int k = 0; k < per && !anyClear; ++k) for (int i = 0; i < per; ++i) { const SurfaceColumn& c = f.at(bx + i, bz + k); if (c.runs >= 0.5f && c.bodyAtSurface <= 0.0f) { anyClear = true; break; } }
        float top = -1e30f; glm::vec2 sum(0.0f); int wet = 0;
        for (int k = 0; k < per; ++k) for (int i = 0; i < per; ++i) {
            const SurfaceColumn& c = f.at(bx + i, bz + k);
            const int runs = static_cast<int>(c.runs + 0.5f);
            if (runs <= 0) {
                // 32: a recorded tile's column inside a live volume (runs -1, the record's level in top[0] over bottom[0], 27.15) is
                // water - read as dry, a floater over a recorded tile sank whatever the camera did
                if (c.runs < 0.0f && c.top[0] > c.bottom[0]) { top = std::max(top, c.top[0]); ++wet; }
                continue;
            }
            if (anyClear && c.bodyAtSurface > 0.0f) continue;
            top = std::max(top, c.top[std::min(runs, kSurfaceMaxRuns) - 1]);
            sum += glm::vec2(c.u, c.w); ++wet;
        }
        if (wet == 0) return false;   // the volume owns this column and it is dry
        surfaceY = top; flow = sum / static_cast<float>(wet);
        return true;
    }
    // 32: no field owns the column - the record itself (the chunk spans), wherever the camera is
    if (recordColumnWater(wx, wz, surfaceY)) { flow = glm::vec2(0.0f); return true; }
    return false;
}

namespace {
// 37: water intervals [bottom, top] of one world column (sub-column runs, span runs) merged where they overlap or touch, the two
// highest kept top-down, the rest counted. Few merged runs in practice (one, for a plain pond), so merging into a short list costs
// O(intervals) - no sort of the up to 81 x 4 sub-column runs.
struct RunMerge {
    static constexpr int kCap = 8;
    float b[kCap], t[kCap]; int n = 0, dropped = 0;
    void add(float bottom, float top) {
        if (!(top > bottom + 1e-4f)) return;
        for (int i = 0; i < n;) {
            if (top >= b[i] - 1e-4f && bottom <= t[i] + 1e-4f) {   // overlaps or touches: absorb it, re-scan (the union may reach others)
                bottom = std::min(bottom, b[i]); top = std::max(top, t[i]);
                b[i] = b[n - 1]; t[i] = t[n - 1]; --n; i = 0; continue;
            }
            ++i;
        }
        if (n < kCap) { b[n] = bottom; t[n] = top; ++n; } else ++dropped;   // past 8 separate runs in one column: counted, read dry
    }
    void out(WaterCoreManager::ColumnLevels& o) const {
        int idx[kCap]; for (int i = 0; i < n; ++i) idx[i] = i;
        std::sort(idx, idx + n, [this](int a, int c) { return t[a] > t[c]; });
        o.n = std::min(n, 2); o.more = std::max(0, n - 2) + dropped;
        for (int k = 0; k < 2; ++k) { o.top[k] = k < n ? t[idx[k]] : -1e30f; o.bottom[k] = k < n ? b[idx[k]] : -1e30f; }
    }
};
}  // namespace

bool WaterCoreManager::columnRuns(int wx, int wz, ColumnLevels& out, bool* fromRecord) const {
    out = ColumnLevels{};
    if (fromRecord) *fromRecord = false;
    for (const WaterSurfaceField* fp : m_fields) {
        const WaterSurfaceField& f = *fp;
        // L6 (§40.4): a draw tile exists only within drawM of the viewer and holds only +-kRecordBandVoxels round its height - read
        // through it, a pool deep under a pond went missing and a lone deep pool in its tile read DRY near the viewer, wet far
        if (isRecordDrawField(f)) continue;
        const int per = std::max(1, static_cast<int>(std::lround(1.0f / f.h)));
        const int bx = wx * per - f.origin.x, bz = wz * per - f.origin.z;
        if (bx < 0 || bz < 0 || bx + per > f.nx || bz + per > f.nz) continue;
        // the same sub-columns columnWater reads (a body's own level at the top skipped unless every one holds a body)
        bool anyClear = false;
        for (int k = 0; k < per && !anyClear; ++k) for (int i = 0; i < per; ++i) { const SurfaceColumn& c = f.at(bx + i, bz + k); if (c.runs >= 0.5f && c.bodyAtSurface <= 0.0f) { anyClear = true; break; } }
        RunMerge m; glm::vec2 sum(0.0f); int wet = 0;
        for (int k = 0; k < per; ++k) for (int i = 0; i < per; ++i) {
            const SurfaceColumn& c = f.at(bx + i, bz + k);
            const int runs = static_cast<int>(c.runs + 0.5f);
            if (runs <= 0) {
                if (c.runs < 0.0f && c.top[0] > c.bottom[0]) { m.add(c.bottom[0], c.top[0]); ++wet; }   // a recorded tile's column (27.15)
                continue;
            }
            if (anyClear && c.bodyAtSurface > 0.0f) continue;
            for (int r = 0; r < std::min(runs, kSurfaceMaxRuns); ++r) m.add(c.bottom[r], c.top[r]);
            sum += glm::vec2(c.u, c.w); ++wet;
        }
        if (wet == 0) return false;   // the volume owns this column and it is dry
        m.out(out);
        if (out.n == 0) return false;
        out.flow = sum / static_cast<float>(wet);
        return true;
    }
    if (fromRecord) *fromRecord = true;
    return recordColumnRuns(wx, wz, out);
}

const WaterCoreManager::RecordCol& WaterCoreManager::recordCol(int cx, int cz) const {
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(cx)) << 32) | static_cast<uint32_t>(cz);
    RecordCol& e = m_recordCols[key];
    const uint64_t rev = m_spanRevision ? m_spanRevision() : 0;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    // kRecordColumnTtlS: the age limit - streaming does not bump the revision; residency changes re-read at once (32.4)
    if (e.rev == rev && e.t >= 0.0 && now - e.t < kRecordColumnTtlS) return e;
    std::vector<float> lv(static_cast<size_t>(1024) * kRecordLevels, -1e30f);
    for (size_t i = 0; i < 1024; ++i) lv[i * kRecordLevels + 4] = 0.0f;   // more = 0
    bool any = false;
    if (m_spanReader) {
        // every height in [kRecordMinY, kRecordMaxY]: one reader call per 32 x 32 chunk column (it assembles the column's chunks once)
        std::vector<ColumnRuns> runs;
        const int x0 = cx * 32, z0 = cz * 32;
        m_spanReader(glm::ivec3(x0, kRecordMinY, z0), glm::ivec3(x0 + 31, kRecordMaxY, z0 + 31), runs);
        for (const ColumnRuns& c : runs) {
            const int lx = c.x - x0, lz = c.z - z0;
            if (lx < 0 || lz < 0 || lx > 31 || lz > 31) continue;
            RunMerge m;
            for (const ColumnRun& r : c.runs) m.add(r.bottomY, r.topY);
            if (m.n == 0) continue;
            ColumnLevels o; m.out(o);
            float* p = &lv[static_cast<size_t>(lx + 32 * lz) * kRecordLevels];
            p[0] = o.top[0]; p[1] = o.bottom[0]; p[2] = o.top[1]; p[3] = o.bottom[1]; p[4] = static_cast<float>(o.more);
            any = true;
        }
    }
    if (lv != e.lv) { e.gen = ++m_recordGen; e.lv.swap(lv); }
    e.any = any; e.rev = rev; e.t = now;
    e.res = m_resColumn ? m_resColumn(cx, cz) : 0;
    return e;
}

void WaterCoreManager::checkRecordResidency() {
    // 32.4 (A2b): streaming loads and unloads chunks without bumping the span revision - a pond whose chunk just loaded read dry
    // (and one whose chunk left read wet) until the 2 s age ran out, and a STATIC debris tile was never asked again at all
    if (!m_resGlobal || !m_resColumn) return;
    const uint64_t g = m_resGlobal();
    if (g == m_resGlobalSeen) return;
    m_resGlobalSeen = g;
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    for (auto it = m_recordCols.begin(); it != m_recordCols.end();) {
        const int cx = static_cast<int>(static_cast<int32_t>(it->first >> 32)), cz = static_cast<int>(static_cast<int32_t>(it->first & 0xffffffffull));
        const uint64_t s = m_resColumn(cx, cz);
        ++m_recordCacheStats.checks;
        if (s == it->second.res) {
            // read while nothing was resident: KEPT and watched (its load is what this check exists to see), but dropped once nothing
            // has asked for kRecordIdleEvictS - the debris tiles' rotation re-asks every column it holds within ~4 s
            if (s == 0 && it->second.t >= 0.0 && now - it->second.t > kRecordIdleEvictS) { ++m_recordCacheStats.evicted; it = m_recordCols.erase(it); continue; }
            ++it; continue;
        }
        m_recordChanged.push_back({cx, cz});
        if (s == 0) { ++m_recordCacheStats.evicted; it = m_recordCols.erase(it); continue; }   // nothing resident: forget it (bounded cache)
        ++m_recordCacheStats.markedStale; it->second.t = -1.0; ++it;                             // re-read on the next ask
    }
}

bool WaterCoreManager::recordColumnWater(int wx, int wz, float& surfaceY) const {
    // floor division: a truncating index puts x = -1..-31 in chunk column 0 and reads another chunk's water there
    // (WaterRecordSeam.ThePerChunkReadEqualsEachColumnsOwnSpansAcrossSeams - red with truncation, 2026-10-25)
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };
    const int cx = floorDiv(wx, 32), cz = floorDiv(wz, 32);
    const RecordCol& e = recordCol(cx, cz);
    if (!e.any) return false;
    const float t = e.lv[static_cast<size_t>((wx - cx * 32) + 32 * (wz - cz * 32)) * kRecordLevels];
    if (t < -1e29f) return false;
    surfaceY = t;
    return true;
}

bool WaterCoreManager::recordColumnRuns(int wx, int wz, ColumnLevels& out) const {
    out = ColumnLevels{};
    auto floorDiv = [](int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); };   // as recordColumnWater (A2a)
    const int cx = floorDiv(wx, 32), cz = floorDiv(wz, 32);
    const RecordCol& e = recordCol(cx, cz);
    if (!e.any) return false;
    const float* p = &e.lv[static_cast<size_t>((wx - cx * 32) + 32 * (wz - cz * 32)) * kRecordLevels];
    if (p[0] < -1e29f) return false;
    if (farRecordDryForTest(glm::vec2(wx, wz), glm::vec2(wx + 1, wz + 1))) return false;   // 40.1 item 7 TEST: L5's red
    out.top[0] = p[0]; out.bottom[0] = p[1]; out.top[1] = p[2]; out.bottom[1] = p[3];
    out.n = p[2] > -1e29f ? 2 : 1; out.more = static_cast<int>(p[4]);
    return true;
}

bool WaterCoreManager::columnSurfaceStats(int wx, int wz, ColumnSurfaceStats& out) const {
    for (const WaterSurfaceField* fp : m_fields) {
        const WaterSurfaceField& f = *fp;
        if (isRecordDrawField(f)) continue;   // L6: as columnWater (the gauge beside it in water_av_column)
        const int per = std::max(1, static_cast<int>(std::lround(1.0f / f.h)));
        const int bx = wx * per - f.origin.x, bz = wz * per - f.origin.z;
        if (bx < 0 || bz < 0 || bx + per > f.nx || bz + per > f.nz) continue;
        double sum = 0.0; out = ColumnSurfaceStats{}; out.lowest = 1e30f; out.highest = -1e30f; out.sub = per * per;
        for (int k = 0; k < per; ++k) for (int i = 0; i < per; ++i) {
            const SurfaceColumn& c = f.at(bx + i, bz + k);
            const int runs = static_cast<int>(c.runs + 0.5f);
            if (runs <= 0) continue;
            const float t = c.top[std::min(runs, kSurfaceMaxRuns) - 1];
            sum += t; ++out.wet; out.lowest = std::min(out.lowest, t); out.highest = std::max(out.highest, t);
        }
        if (out.wet == 0) return false;
        out.mean = static_cast<float>(sum / out.wet);
        return true;
    }
    return false;
}

bool WaterCoreManager::columnMassDepth(int wx, int wz, double& depthM) {
    for (auto& av : m_avs) {
        if (wx < av->minVoxel.x || wx > av->maxVoxel.x || wz < av->minVoxel.z || wz > av->maxVoxel.z) continue;
        syncFromGpu(*av, m_realtime);
        const int bx = wx * av->per - av->grid->spec().origin.x, bz = wz * av->per - av->grid->spec().origin.z;
        double mass = 0.0;
        for (int k = 0; k < av->per; ++k) for (int i = 0; i < av->per; ++i) mass += av->grid->columnMass(bx + i, bz + k);
        depthM = mass;   // m^3 over the voxel column's 1 m^2
        return true;
    }
    return false;
}

bool WaterCoreManager::columnCells(float wx, float wz, std::vector<glm::vec2>& fs, float& y0, float& h) {
    for (auto& av : m_avs) {
        const glm::ivec3 c = av->grid->worldToCell(glm::vec3(wx, static_cast<float>(av->grid->spec().origin.y) * av->h, wz));
        if (!av->grid->inBounds(c.x, 0, c.z)) continue;
        syncFromGpu(*av);
        fs.clear();
        for (int y = 0; y < av->grid->ny(); ++y) fs.push_back({av->grid->f(c.x, y, c.z), av->grid->s(c.x, y, c.z)});
        y0 = static_cast<float>(av->grid->spec().origin.y) * av->h; h = av->h;
        return true;
    }
    return false;
}

bool WaterCoreManager::census(int id, Census& out) {
    for (auto& av : m_avs) {
        if (av->id != id) continue;
        refreshOccupancy(*av);
        syncFromGpu(*av, false);   // the device's state, not the rate-limited mirror
        out = Census{};
        const double h3 = static_cast<double>(av->h) * av->h * av->h;
        for (int z = 0; z < av->grid->nz(); ++z) for (int y = 0; y < av->grid->ny(); ++y) for (int x = 0; x < av->grid->nx(); ++x) {
            const float f = av->grid->f(x, y, z);
            if (f == 0.0f) continue;
            const Occ o = av->occCache[av->grid->idx(x, y, z)];
            const double m = static_cast<double>(f) * h3;
            out.massM3 += m;
            if (o == Occ::Solid) { out.inSolidM3 += m; ++out.inSolidCells; }
            else if (o == Occ::Unknown) { out.inUnknownM3 += m; ++out.inUnknownCells; }
            else { out.inAirM3 += m; ++out.wetCells; }
            if (f > 1.0f) { out.overFullM3 += (static_cast<double>(f) - 1.0) * h3; ++out.overFullCells; }
        }
        if (av->gpuVol && m_gpu) out.sentinel = m_gpu->sentinelMaxAbs(*av->gpuVol);   // §27 W1b: must stay 0
        if (m_spanReader) {   // §27 W1b: the record over the box in the SAME call - read apart, a tile recording between the reads skews the books
            std::vector<ColumnRuns> runs; m_spanReader(av->minVoxel, av->maxVoxel, runs);
            out.recordM3 = 0.0;
            for (const auto& c : runs) for (const auto& r : c.runs) out.recordM3 += static_cast<double>(r.topY - r.bottomY);
        }
        return true;
    }
    return false;
}

} // namespace Water
} // namespace Core
} // namespace Phyxel

namespace Phyxel::Core::Water {

std::vector<GpuSurfaceDraw> WaterCoreManager::gpuSurfaceDraws() {
    std::vector<GpuSurfaceDraw> out;
    if (!m_gpu || !WaterCoreGpu::s_gpuSurface) return out;
    std::vector<Av*> drawn;
    for (auto& up : m_avs) drawn.push_back(up.get());
    for (auto& r : m_retiring) if (r.av) drawn.push_back(r.av.get());   // 57.8: a retiring patch draws its last surface until the switch
    for (Av* ap : drawn) {
        Av& av = *ap;
        if (!av.gpuVol || av.isPatch) continue;   // staged generated patches use the host tile surface; see surfaceFields()
        const WaterCoreGpu::SurfaceView v = m_gpu->surfaceView(*av.gpuVol);
        if (!v.ok) continue;
        GpuSurfaceDraw d;
        d.surf = v.surf; d.corners = v.corners; d.meta = v.meta; d.list = v.list; d.args = v.args;
        d.surfBytes = v.surfBytes; d.cornersBytes = v.cornersBytes; d.metaBytes = v.metaBytes; d.listBytes = v.listBytes;
        d.originX = v.origin.x; d.originZ = v.origin.z; d.nx = v.nx; d.nz = v.nz; d.h = v.h; d.serial = v.serial;
        d.rippleLayer = av.field.rippleLayer; d.look = av.field.look;
        out.push_back(d);
    }
    return out;
}

WaterCoreManager::MeshParity WaterCoreManager::surfaceMeshParityForTest(int id) {
    MeshParity r;
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == id) av = a.get();
    if (!av || !av->gpuVol || !m_gpu) return r;
    std::vector<float> dv;
    if (!m_gpu->expandSurfaceForTest(*av->gpuVol, dv)) return r;
    surfaceFields();
    WaterSurfaceField f = av->field; f.rippleLayer = -1; f.gpuDrawn = false;
    WaterSurfaceMesh hm; buildWaterSurfaceMesh(f, hm);
    using Q = std::array<float, 48>;
    std::vector<Q> hq, dq;
    for (size_t q = 0; q + 3 < hm.vertices.size(); q += 4) {
        Q a{};
        for (int k = 0; k < 4; ++k) {
            const WaterSurfaceVertex& v = hm.vertices[q + k];
            const float row[12] = {v.pos.x, v.pos.y, v.pos.z, v.depth, v.normal.x, v.normal.y, v.normal.z, v.side, v.foam, v.flow.x, v.flow.y, v.pad};
            for (int j = 0; j < 12; ++j) a[k * 12 + j] = row[j];
        }
        hq.push_back(a);
        r.sideQuads += a[7] > 0.5f ? 1 : 0;
    }
    for (size_t q = 0; q + 47 < dv.size(); q += 48) { Q a{}; for (int j = 0; j < 48; ++j) a[j] = dv[q + j]; dq.push_back(a); }
    r.hostQuads = static_cast<long>(hq.size()); r.deviceQuads = static_cast<long>(dq.size());
    // Match by the quad's horizontal footprint, not its Y. Y is precisely the signal this
    // parity instrument exists to measure; putting it in the key turned every height defect
    // into an anonymous "unmatched" count with no coordinate or magnitude. Multiple vertical
    // runs can share a footprint, so choose the unused candidate with the nearest positions.
    auto key = [](const Q& a) {
        std::array<long long, 5> k{}; k[0] = std::llround(a[7]);
        k[1] = std::llround(a[0] * 1e4); k[2] = std::llround(a[2] * 1e4);
        k[3] = std::llround(a[12] * 1e4); k[4] = std::llround(a[14] * 1e4);
        return k;
    };
    std::multimap<std::array<long long, 5>, size_t> dk;
    for (size_t i = 0; i < dq.size(); ++i) dk.insert({key(dq[i]), i});
    std::vector<char> used(dq.size(), 0);
    for (const Q& a : hq) {
        auto range = dk.equal_range(key(a));
        bool found = false; size_t best = 0; float bestPos = std::numeric_limits<float>::infinity();
        for (auto it = range.first; it != range.second; ++it) {
            if (used[it->second]) continue;
            const Q& b = dq[it->second];
            float wp = 0.0f;
            for (int k = 0; k < 4; ++k) for (int j = 0; j < 12; ++j) {
                const float d = std::abs(a[k * 12 + j] - b[k * 12 + j]);
                if (j < 3) wp = std::max(wp, d);
            }
            if (wp < bestPos) { bestPos = wp; best = it->second; found = true; }
        }
        if (found) {
            const Q& b = dq[best]; float wp = 0.0f, wo = 0.0f;
            for (int k = 0; k < 4; ++k) for (int j = 0; j < 12; ++j) {
                const float d = std::abs(a[k * 12 + j] - b[k * 12 + j]);
                if (j < 3) wp = std::max(wp, d); else if (j != 11) wo = std::max(wo, d);
            }
            used[best] = 1;
            if (wp > r.worstPos) {
                r.worstPos = wp;
                r.worstHostWorld = glm::vec3(a[0], a[1], a[2]);
                r.worstDeviceWorld = glm::vec3(b[0], b[1], b[2]);
            }
            if (a[7] < 0.5f && wp > r.worstTopPos) {
                r.worstTopPos = wp;
                r.worstTopHostWorld = glm::vec3(a[0], a[1], a[2]);
                r.worstTopDeviceWorld = glm::vec3(b[0], b[1], b[2]);
            }
            if (a[7] >= 0.5f) r.worstSidePos = std::max(r.worstSidePos, wp);
            r.worstOther = std::max(r.worstOther, wo);
        }
        if (!found) ++r.unmatched;
    }
    for (char u : used) if (!u) ++r.unmatched;
    r.ok = true;
    return r;
}

}  // namespace Phyxel::Core::Water

namespace Phyxel::Core::Water {

bool WaterCoreManager::tallStatsParityForTest(int id, float& devMin, float& hostMin, double& devWater, double& hostWater) {
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == id) av = a.get();
    if (!av || !av->gpuVol || !m_gpu) return false;
    m_gpu->settle(*av->gpuVol);
    surfaceFields();
    if (!m_gpu->surfaceStats(*av->gpuVol, devMin, devWater)) return false;
    const WaterSurfaceField& f = av->field;
    hostMin = std::numeric_limits<float>::infinity();
    for (const SurfaceColumn& c : f.cols) { const int runs = static_cast<int>(c.runs + 0.5f); if (runs >= 1) hostMin = std::min(hostMin, c.top[std::min(runs, kSurfaceMaxRuns) - 1]); }
    hostWater = fieldWater(f);
    return true;
}

}  // namespace Phyxel::Core::Water

namespace Phyxel::Core::Water {

WaterCoreManager::MotionParity WaterCoreManager::motionParityForTest(int id) {
    MotionParity r;
    Av* av = nullptr;
    for (auto& a : m_avs) if (a->id == id) av = a.get();
    if (!av || !av->gpuVol || !m_gpu) return r;
    m_gpu->settle(*av->gpuVol);
    surfaceFields();
    WaterCoreGpu::Volume::Motion mo;
    if (!m_gpu->motionResult(*av->gpuVol, mo, false)) return r;
    const WaterSurfaceField& f = av->field;
    const float moveM = WaterCoreGpu::s_motionMoveM;
    if (m_motionTestRef.size() != f.cols.size()) m_motionTestRef.assign(f.cols.size(), std::numeric_limits<float>::quiet_NaN());
    int x0 = INT32_MAX, x1 = INT32_MIN, z0 = INT32_MAX, z1 = INT32_MIN; float maxRise = 0.0f;
    for (int z = 0; z < f.nz; ++z) for (int x = 0; x < f.nx; ++x) {   // takeMotion's rule exactly
        const size_t i = static_cast<size_t>(x) + static_cast<size_t>(f.nx) * z;
        const SurfaceColumn& c = f.cols[i];
        const int runs = static_cast<int>(c.runs + 0.5f);
        if (runs <= 0 || c.bodyAtSurface > 0.0f) { m_motionTestRef[i] = std::numeric_limits<float>::quiet_NaN(); continue; }
        const float top = c.top[std::min(runs, kSurfaceMaxRuns) - 1];
        const bool haveRef = !std::isnan(m_motionTestRef[i]);
        const float dTop = haveRef ? std::abs(top - m_motionTestRef[i]) : 0.0f;
        const bool rose = dTop > moveM;
        m_motionTestRef[i] = (haveRef && !rose) ? m_motionTestRef[i] : top;
        maxRise = std::max(maxRise, dTop);
        if (!rose) continue;
        ++r.hostRise; x0 = std::min(x0, x); x1 = std::max(x1, x); z0 = std::min(z0, z); z1 = std::max(z1, z);
    }
    r.devRise = mo.fresh ? mo.riseCols : 0;
    r.boxSame = r.hostRise == 0 ? r.devRise == 0 : (mo.x0 == x0 && mo.x1 == x1 && mo.z0 == z0 && mo.z1 == z1);
    r.riseDiff = std::abs((mo.fresh ? mo.maxRise : 0.0f) - maxRise);
    r.ok = true;
    return r;
}

}  // namespace Phyxel::Core::Water
