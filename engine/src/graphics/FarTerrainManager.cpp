#include "graphics/FarTerrainManager.h"
#include "core/voxfound/FloraRecords.h"
#include "graphics/FarTerrainMesher.h"
#include <map>
#include <set>
#include "graphics/FarTerrainMesher.h"
#include "core/MaterialRegistry.h"
#include "core/WorldGenerator.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace Phyxel {
namespace Graphics {

namespace {
// Retired GPU buffers survive this many update() ticks before destruction, so no
// in-flight frame can still reference them (frames in flight ≤ 3; copy of the
// ChunkStreamingManager frame-deferred deletion pattern).
constexpr int kGraveyardFrames = 4;
// Recompute the wanted tile set when the camera has moved this far (world units).
constexpr float kRefreshDistance = 64.0f;
// Eviction hysteresis: tiles are kept while within this many tile-sizes beyond
// their ring's annulus, so camera jitter at a boundary doesn't thrash build/evict.
constexpr float kEvictSlack = 1.5f;
}

FarTerrainManager::FarTerrainManager(VkDevice device, VkPhysicalDevice physicalDevice)
    : m_device(device), m_physicalDevice(physicalDevice) {}

FarTerrainManager::~FarTerrainManager() {
    stopWorker();
    clearTiles();
    for (auto& [frames, tile] : m_graveyard) destroyTile(tile);
    m_graveyard.clear();
}

void FarTerrainManager::unconfigure() {
    stopWorker();
    for (auto& [key, tile] : m_tiles) retireTile(tile);
    m_tiles.clear();
    m_draws.clear();
    m_mesher.reset();
    m_hasRefreshed = false;
    // audit 5 B2: the flora state belonged to the world that is gone (the next world's host sets its own)
    m_floraStateSet = false;
    m_floraG = 0;
    m_floraRecords.reset();
    m_floraStand.clear();
    ++m_floraEpoch;
}

void FarTerrainManager::configure(const WorldGenerator& generator) {
    stopWorker();
    // 58 item 3: a reconfigure is a new world - the last one's tiles go (they drew its terrain: WaterBench_Scenes' 'dry' grass
    // plain stayed drawn inside 'pond''s pond after a scene change)
    for (auto& [key, tile] : m_tiles) retireTile(tile);
    m_tiles.clear();
    m_draws.clear();

    // Private copy: WorldGenerator::sampleColumn is non-const and runs on the worker —
    // the streaming generator must never be shared.
    auto gen = std::make_unique<WorldGenerator>(generator);
    m_configuredEpoch = generator.layer0Epoch();
    FarMaterialResolver resolver = [](const std::string& material, int faceID) -> uint16_t {
        return Core::MaterialRegistry::instance().getTextureIndex(material, faceID);
    };
    m_mesher = std::make_unique<FarTerrainMesher>(std::move(gen), std::move(resolver));

    m_mesher->setTreeExclusions(m_treeExclusions);   // zones wired before configure() apply
    m_mesher->setMassingBoxes(m_massBoxes);
    if (m_floraStateSet) m_mesher->setFloraState(m_floraG, m_floraRecords, m_floraEpoch, m_floraStand);   // phase 4

    m_hasRefreshed = false;  // force a wanted-set refresh on the next update()
    if (m_params.threaded) {
        m_stopWorker = false;
        m_worker = std::thread([this] { workerLoop(); });
    }
    LOG_INFO("FarTerrain", "Configured far-terrain mesher (threaded={})", m_params.threaded);
}

void FarTerrainManager::setMassingBoxes(std::vector<FarMassBox> boxes) {
    // M7-I6 (pm_chain771.txt). No-op when unchanged (polled).
    const auto sameBox = [](const FarMassBox& a, const FarMassBox& b) { return a.min == b.min && a.max == b.max && a.material == b.material; };
    bool same = boxes.size() == m_massBoxes.size();
    for (size_t i = 0; same && i < boxes.size(); ++i) same = sameBox(boxes[i], m_massBoxes[i]);
    if (same) return;
    // O64 (pm_chain780.txt): only the tiles a CHANGED box touches are rebuilt - the boxes in one list and not the other
    std::vector<FarMassBox> changed;
    const auto notIn = [&](const FarMassBox& b, const std::vector<FarMassBox>& list) {
        for (const auto& o : list) if (sameBox(b, o)) return false;
        return true;
    };
    for (const auto& b : m_massBoxes) if (notIn(b, boxes)) changed.push_back(b);
    for (const auto& b : boxes) if (notIn(b, m_massBoxes)) changed.push_back(b);
    m_massBoxes = std::move(boxes);
    if (m_mesher) m_mesher->setMassingBoxes(m_massBoxes);
    const auto touches = [&](const FarTileKey& key) {
        if (key.ring < 1 || key.ring > int(m_params.ringSteps.size())) return true;   // unknown ring: rebuild, to be safe
        const int ts = FarTerrainMesher::kColumns * std::max(1, m_params.ringSteps[size_t(key.ring - 1)]);
        const int x0 = key.x * ts, z0 = key.z * ts, x1 = x0 + ts, z1 = z0 + ts;
        for (const auto& b : changed)
            if (b.min.x < x1 && b.max.x + 1 > x0 && b.min.z < z1 && b.max.z + 1 > z0) return true;
        return false;
    };
    // chain 781: NOT retired - a retired tile that was only being kept (not wanted) never came back (run 35). A
    // touched tile stays resident and drawn until its rebuilt mesh lands (drainResults swaps it).
    size_t retired = 0, discarded = 0;
    for (const auto& kv : m_tiles) if (touches(kv.first)) { m_massRebuild.insert(kv.first); ++retired; }
    for (const auto& key : m_pending) if (touches(key)) { m_massDiscard.insert(key); ++discarded; }
    rebuildDrawList();
    m_hasRefreshed = false;   // the next update() asks again for the wanted tiles now missing
    LOG_INFO("FarTerrain", "Massing boxes set ({}); {} changed, {} far tile(s) to rebuild in place, {} in flight to be discarded",
             m_massBoxes.size(), changed.size(), retired, discarded);
}

void FarTerrainManager::setTreeExclusions(std::vector<glm::vec4> rects) {
    // No-op when unchanged: this is polled from the placed-object registry, and retiring
    // every resident tile on every poll would rebuild the whole far field continuously.
    if (rects == m_treeExclusions) return;
    m_treeExclusions = std::move(rects);
    if (m_mesher) m_mesher->setTreeExclusions(m_treeExclusions);

    // Retire (frame-deferred, GPU-safe) every resident tile so tree buffers rebuild
    // against the new zones. Rare: world load + structure builds.
    for (auto& [key, tile] : m_tiles) retireTile(tile);
    m_tiles.clear();
    m_pending.clear();
    {
        std::lock_guard<std::mutex> lock(m_requestMutex);
        m_requests.clear();
    }
    rebuildDrawList();
    m_hasRefreshed = false;   // force a full wanted-set refresh next update()
    LOG_INFO("FarTerrain", "Tree exclusion zones set ({} rects); far tiles queued for rebuild",
             m_treeExclusions.size());
}

void FarTerrainManager::setFloraState(double g, std::shared_ptr<const Core::VoxFound::FloraRecordIndex> records,
                                      const std::vector<WorldRecipe::FloraStandAgeOverride>& stand) {
    auto sameStand = [](const auto& a, const auto& b) {
        if (a.size() != b.size()) return false;
        for (size_t i = 0; i < a.size(); ++i)
            if (a[i].x0 != b[i].x0 || a[i].z0 != b[i].z0 || a[i].x1 != b[i].x1 || a[i].z1 != b[i].z1 ||
                a[i].minYears != b[i].minYears || a[i].maxYears != b[i].maxYears) return false;
        return true;
    };
    const bool standSame = sameStand(stand, m_floraStand);
    if (m_floraStateSet && g == m_floraG && records == m_floraRecords && standSame) return;
    // 4.10: the rectangles of overrides added / removed / changed -- their tiles' kept plans are stale (planned ages)
    std::vector<glm::ivec4> standRects;
    if (!standSame) {
        auto in = [&](const auto& o, const auto& list) {
            for (const auto& q : list)
                if (sameStand(std::vector<WorldRecipe::FloraStandAgeOverride>{o}, std::vector<WorldRecipe::FloraStandAgeOverride>{q})) return true;
            return false;
        };
        for (const auto& o : stand) if (!in(o, m_floraStand)) standRects.push_back({o.x0, o.z0, o.x1, o.z1});
        for (const auto& o : m_floraStand) if (!in(o, stand)) standRects.push_back({o.x0, o.z0, o.x1, o.z1});
    }
    m_floraStand = stand;
    // audit 5 #3: when only the RECORDS moved (a chop, a placed plant), only tiles holding a changed record re-plan --
    // the stems that differ between the two snapshots (far instances sit on their stem column)
    const bool onlyRecords = m_floraStateSet && g == m_floraG;
    std::vector<glm::ivec2> changed;
    if (onlyRecords) {
        static const std::map<Core::VoxFound::FloraRecordKey, Core::VoxFound::FloraRecord> kNone;
        const auto& a = m_floraRecords ? m_floraRecords->all() : kNone;
        const auto& b = records ? records->all() : kNone;
        auto ia = a.begin(), ib = b.begin();
        while (ia != a.end() || ib != b.end()) {
            if (ib == b.end() || (ia != a.end() && ia->first < ib->first)) { changed.push_back({ia->second.worldX, ia->second.worldZ}); ++ia; }
            else if (ia == a.end() || ib->first < ia->first) { changed.push_back({ib->second.worldX, ib->second.worldZ}); ++ib; }
            else {
                if (ia->second.toJson() != ib->second.toJson()) changed.push_back({ib->second.worldX, ib->second.worldZ});
                ++ia; ++ib;
            }
        }
    }
    m_floraStateSet = true;
    m_floraG = g;
    m_floraRecords = std::move(records);
    ++m_floraEpoch;
    if (!m_mesher) return;
    m_mesher->setFloraState(m_floraG, m_floraRecords, m_floraEpoch, m_floraStand);
    size_t n = 0, kept = 0;
    for (auto& [key, tile] : m_tiles) {
        if (!tile.floraPlan) continue;
        {   // 4.10: a tile under a changed stand-age rectangle plans its flora afresh
            const int ts = FarTerrainMesher::kColumns * std::max(1, tile.step);
            const glm::ivec2 o(int(tile.origin.x), int(tile.origin.y));
            bool stale = false;
            for (const auto& rc : standRects) stale |= rc.x <= o.x + ts - 1 && rc.z >= o.x && rc.y <= o.y + ts - 1 && rc.w >= o.y;
            if (stale) { tile.planStale = true; requestTreeReplan(key, tile, true); ++n; continue; }
        }
        bool hit = !onlyRecords;   // G moved: every tile; else only tiles holding a changed record
        if (!hit) {
            const int ts = FarTerrainMesher::kColumns * std::max(1, tile.step);
            const glm::ivec2 o(int(tile.origin.x), int(tile.origin.y));
            for (const auto& c : changed) hit |= c.x >= o.x && c.y >= o.y && c.x < o.x + ts && c.y < o.y + ts;
        }
        if (hit) { requestTreeReplan(key, tile); ++n; }
        else { tile.floraEpoch = m_floraEpoch; ++kept; }   // nothing of it changed: current at the new epoch
    }
    LOG_INFO("FarTerrain", "flora state G={:.3f} epoch {} ({}): {} resident tiles re-plan their trees, {} unaffected; "
             "kept plans {:.1f} MB", m_floraG, m_floraEpoch, onlyRecords ? "records only" : "G moved", n, kept,
             double(floraPlanBytes()) / 1048576.0);
}

size_t FarTerrainManager::floraPlanBytes() const {   // audit 5 #9: what the kept plans hold
    size_t b = 0;
    std::set<const FarFloraPlan*> seen;
    for (const auto& [key, tile] : m_tiles) {
        if (!tile.floraPlan || !seen.insert(tile.floraPlan.get()).second) continue;
        b += tile.floraPlan->cells.capacity() * sizeof(WorldGenerator::FloraPlacement);
        for (const auto& c : tile.floraPlan->cells)   // heap parts of the strings (beyond the small-string buffer)
            for (const std::string* s : {&c.templateName, &c.species, &c.leafMat})
                if (s->capacity() > 15) b += s->capacity() + 1;
    }
    return b;
}

void FarTerrainManager::requestTreeReplan(const FarTileKey& key, const GpuTile& tile, bool freshPlan) {
    freshPlan |= tile.planStale;   // audit 7 #2: a stale plan is never re-sized again, only planned afresh
    {   // audit 5 #3: one queued re-plan per tile (it plans at the newest state when it runs); a fresh request upgrades
        std::lock_guard<std::mutex> lock(m_requestMutex);
        for (auto& r : m_requests)
            if (r.treesOnly && r.key == key) {
                if (freshPlan) r.plan = nullptr;
                return;
            }
    }
    TileRequest req;
    req.key = key;
    req.step = tile.step;
    req.dist = 0.0f;
    req.treesOnly = true;
    req.yBias = tile.treeYBias;
    req.plan = freshPlan ? nullptr : tile.floraPlan;   // null: the mesher plans the tile's flora afresh
    {
        std::lock_guard<std::mutex> lock(m_requestMutex);
        m_requests.push_front(req);   // cheap (no terrain): ahead of whole-tile builds
    }
    m_requestCv.notify_one();
}

bool FarTerrainManager::swapTrees(const FarTileKey& key, const FarTileMesh& mesh) {
    auto it = m_tiles.find(key);
    if (it == m_tiles.end()) return false;   // evicted while re-planning
    GpuTile& tile = it->second;
    GpuTile old;   // the old tree buffer, retired frame-deferred (a frame in flight may still draw it)
    old.treeBuffer = tile.treeBuffer;
    old.treeMemory = tile.treeMemory;
    tile.treeBuffer = VK_NULL_HANDLE;
    tile.treeMemory = VK_NULL_HANDLE;
    tile.treeCount = 0;
    tile.treeMaxHeight = 0.0f;
    tile.treeRanges.clear();
    if (old.treeBuffer != VK_NULL_HANDLE) retireTile(old);
    if (!mesh.trees.empty() &&
        createHostBuffer(mesh.trees.size() * sizeof(FarTreeInstance), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                         mesh.trees.data(), tile.treeBuffer, tile.treeMemory)) {
        tile.treeCount = uint32_t(mesh.trees.size());
        tile.treeRanges = mesh.treeRanges;
        for (const auto& t : mesh.trees) tile.treeMaxHeight = std::max(tile.treeMaxHeight, t.height);
    }
    tile.floraEpoch = mesh.floraEpoch;
    if (mesh.floraPlan) tile.floraPlan = mesh.floraPlan;   // audit 7 #2: a FRESH plan is kept for the next re-plans
    if (mesh.planFresh) tile.planStale = false;
    ++m_floraReplans;
    return true;
}

void FarTerrainManager::stopWorker() {
    if (!m_worker.joinable()) return;
    m_stopWorker = true;
    m_requestCv.notify_all();
    m_worker.join();
    m_stopWorker = false;
}

void FarTerrainManager::workerLoop() {
    for (;;) {
        TileRequest req;
        {
            std::unique_lock<std::mutex> lock(m_requestMutex);
            m_requestCv.wait(lock, [this] { return m_stopWorker || !m_requests.empty(); });
            if (m_stopWorker) return;
            req = m_requests.front();
            m_requests.pop_front();
        }
        // An uncaught exception in a worker thread std::terminates the whole process
        // silently (no crash dump) — catch and log; the tile is simply re-requested on
        // a later refresh.
        try {
            FarTileMesh mesh = req.treesOnly ? m_mesher->rebuildTrees(req.key, req.step, req.yBias, req.plan)
                                             : m_mesher->buildTile(req.key, req.step);
            std::lock_guard<std::mutex> lock(m_resultMutex);
            m_results.push_back(std::move(mesh));
        } catch (const std::exception& e) {
            LOG_ERROR("FarTerrain", "Tile worker exception at ring={} tile=({},{}): {}",
                      req.key.ring, req.key.x, req.key.z, e.what());
        } catch (...) {
            LOG_ERROR("FarTerrain", "Tile worker: unknown exception at ring={} tile=({},{})",
                      req.key.ring, req.key.x, req.key.z);
        }
    }
}

std::vector<FarTerrainManager::RingSpec> FarTerrainManager::computeRings() const {
    return computeRingsFor(m_params);
}

std::vector<FarTerrainManager::RingSpec> FarTerrainManager::computeRingsFor(const Params& m_params) {
    std::vector<RingSpec> rings;
    // C1: scale the horizon and the band edges together, so ring proportions are preserved
    // and only the absolute distances move with resolution/FOV. 1.0 == no-op.
    const float vs = m_params.viewScale > 0.0f ? m_params.viewScale : 1.0f;
    const float maxDist = m_params.maxDistance * vs;
    float start = 0.0f;
    for (size_t i = 0; i < m_params.ringSteps.size(); ++i) {
        RingSpec r;
        r.ring     = int(i) + 1;
        r.step     = std::max(1, m_params.ringSteps[i]);
        r.tileSize = FarTerrainMesher::kColumns * r.step;
        r.startR   = start;
        // Default band edges double per ring (512, 1024, 2048, ...); the last ring
        // always extends to maxDistance so the configured horizon is honored.
        float end = 512.0f * float(1u << i) * vs;
        if (i + 1 == m_params.ringSteps.size()) end = maxDist;
        r.endR = std::min(std::max(end, start), maxDist);
        rings.push_back(r);
        start = r.endR;
        if (start >= maxDist) break;
    }
    return rings;
}

void FarTerrainManager::refreshWantedSet(const glm::vec3& cameraPos) {
    m_lastRefreshPos = glm::vec2(cameraPos.x, cameraPos.z);
    m_hasRefreshed = true;
    m_lastRefreshViewScale = m_params.viewScale > 0.0f ? m_params.viewScale : 1.0f;
    m_lastRefreshMaxDistance = m_params.maxDistance;
    m_wanted.clear();
    m_keep.clear();
    m_terrainHidden.clear();

    const glm::vec2 cam = m_lastRefreshPos;
    std::vector<TileRequest> missing;

    for (const RingSpec& ring : computeRings()) {
        const float T = float(ring.tileSize);
        const float keepStart = std::max(0.0f, ring.startR - kEvictSlack * T);
        const float keepEnd   = ring.endR + kEvictSlack * T;
        const int tx0 = int(std::floor((cam.x - keepEnd) / T));
        const int tx1 = int(std::floor((cam.x + keepEnd) / T));
        const int tz0 = int(std::floor((cam.y - keepEnd) / T));
        const int tz1 = int(std::floor((cam.y + keepEnd) / T));
        for (int tz = tz0; tz <= tz1; ++tz) {
            for (int tx = tx0; tx <= tx1; ++tx) {
                const glm::vec2 center((tx + 0.5f) * T, (tz + 0.5f) * T);
                const float d = glm::length(center - cam);
                if (d >= keepEnd || d < keepStart) continue;
                FarTileKey key{ring.ring, tx, tz};
                m_keep.insert(key);
                // CROSS-RING OVERLAP: a coarser ring reaches one tile INWARD past its
                // inner boundary. At the handoff the coarser ring quantizes lower (bigger
                // step + larger down-bias), so with edge-to-edge annuli a grazing view
                // over a finer-ring crest at the boundary saw a sky slit before the
                // coarse shell rose again (user repro: holes tracking the camera at
                // ~ring-1/2 distance). Overlapping shells fill the slit; the per-ring
                // Y-bias ordering already resolves which wins where both exist.
                const float innerR = ring.ring > 1 ? ring.startR - T : ring.startR;
                if (d < innerR || d >= ring.endR) continue;
                // Interior tiles fully covered by loaded chunk columns HIDE their terrain
                // draw — but stay RESIDENT (built, uploaded, trees intact). The terrain
                // suppression exists so a surface-only tile doesn't skin over player-dug
                // holes/caves (an INTERIOR concern; at the streaming frontier coverage
                // routinely lies visually — chunks queued/unmeshed — and dropping tiles
                // there opened SKY HOLES at the seam, so frontier tiles always draw).
                // Dropping interior tiles from the wanted set ENTIRELY was the zoom-out
                // handoff gap: real chunks unloaded on schedule while the LOD tree
                // instances for that ground didn't exist yet (worker build lag). Now the
                // tile is always resident and only its terrain submission is skipped.
                if (m_chunkCoverage) {
                    const float tileFarDist = d + T * 0.7071f;  // farthest tile corner
                    const bool wellInterior =
                        m_nearFieldRadius > 0.0f && tileFarDist < m_nearFieldRadius - 32.0f;
                    if (wellInterior) {
                        glm::ivec2 minXZ(tx * ring.tileSize, tz * ring.tileSize);
                        glm::ivec2 maxXZ(minXZ.x + ring.tileSize, minXZ.y + ring.tileSize);
                        if (m_chunkCoverage(minXZ, maxXZ)) m_terrainHidden.insert(key);
                    }
                }
                m_wanted.insert(key);
                if (!m_tiles.count(key) || m_massRebuild.count(key)) missing.push_back({key, ring.step, d});
            }
        }
    }

    // O64 (chain 781): resident tiles awaiting an in-place rebuild are asked for even when no longer wanted
    for (auto it = m_massRebuild.begin(); it != m_massRebuild.end();) {   // pm_chain783: a mark for a tile no longer resident is dropped
        if (!m_tiles.count(*it)) it = m_massRebuild.erase(it); else ++it;
    }
    for (const auto& key : m_massRebuild) {
        if (key.ring < 1 || key.ring > int(m_params.ringSteps.size())) continue;
        bool queued = false;
        for (const auto& r : missing) if (r.key == key) { queued = true; break; }
        // asked for LAST (a large distance): a kept tile's rebuild must not go ahead of tiles the view is waiting for
        if (!queued) missing.push_back({key, std::max(1, m_params.ringSteps[size_t(key.ring - 1)]), 1.0e9f});
    }
    // Rebuild the request queue nearest-first; drop superseded requests wholesale.
    std::sort(missing.begin(), missing.end(),
              [](const TileRequest& a, const TileRequest& b) { return a.dist < b.dist; });
    m_pending.clear();
    for (const auto& r : missing) m_pending.insert(r.key);
    for (auto it = m_massDiscard.begin(); it != m_massDiscard.end();) {   // pm_chain783: a mark for a key no longer being built is dropped
        if (!m_pending.count(*it)) it = m_massDiscard.erase(it); else ++it;
    }
    {
        std::lock_guard<std::mutex> lock(m_requestMutex);
        // phase 4: queued trees-only re-plans of resident tiles survive the refresh (else a tile could keep the old
        // growth stage until the next flora change)
        std::deque<TileRequest> keep;
        for (const auto& r : m_requests)
            if (r.treesOnly) keep.push_back(r);
        m_requests.assign(missing.begin(), missing.end());
        m_requests.insert(m_requests.end(), keep.begin(), keep.end());   // audit 5 #3: missing tiles (holes) first
    }
    m_requestCv.notify_all();

    // terrainHidden flags may change with NO tile churn (chunk coverage shifts as the
    // camera moves) — refresh the draw list so the flags reach the renderer.
    rebuildDrawList();
}

void FarTerrainManager::recheckTerrainHidden(const glm::vec3& cameraPos) {
    if (!m_chunkCoverage || m_nearFieldRadius <= 0.0f) return;
    const glm::vec2 cam(cameraPos.x, cameraPos.z);
    bool changed = false;
    for (const auto& [key, tile] : m_tiles) {
        if (!m_wanted.count(key)) continue;
        if (key.ring < 1 || key.ring > int(m_params.ringSteps.size())) continue;
        const int tileSize = FarTerrainMesher::kColumns *
                             std::max(1, m_params.ringSteps[size_t(key.ring - 1)]);
        const float T = float(tileSize);
        const glm::vec2 center((key.x + 0.5f) * T, (key.z + 0.5f) * T);
        const float d = glm::length(center - cam);
        const float tileFarDist = d + T * 0.7071f;
        const bool wellInterior = tileFarDist < m_nearFieldRadius - 32.0f;
        bool nowHidden = false;
        if (wellInterior) {
            const glm::ivec2 minXZ(key.x * tileSize, key.z * tileSize);
            const glm::ivec2 maxXZ(minXZ.x + tileSize, minXZ.y + tileSize);
            nowHidden = m_chunkCoverage(minXZ, maxXZ);
        }
        const bool wasHidden = m_terrainHidden.count(key) > 0;
        if (nowHidden != wasHidden) {
            if (nowHidden) m_terrainHidden.insert(key);
            else m_terrainHidden.erase(key);
            changed = true;
        }
    }
    if (changed) rebuildDrawList();
}

void FarTerrainManager::drainResults() {
    std::vector<FarTileMesh> ready;
    {
        std::lock_guard<std::mutex> lock(m_resultMutex);
        if (m_results.empty()) return;
        const size_t n = std::min(m_results.size(), size_t(std::max(1, m_params.uploadBudgetPerFrame)));
        ready.assign(std::make_move_iterator(m_results.begin()),
                     std::make_move_iterator(m_results.begin() + n));
        m_results.erase(m_results.begin(), m_results.begin() + n);
    }

    bool changed = false;
    for (FarTileMesh& mesh : ready) {
        // originXZ is exactly key * tileSize (see buildTile), so integer division
        // reconstructs the key exactly, negatives included.
        const int ts = std::max(1, mesh.tileSize);
        FarTileKey key{mesh.ring, mesh.originXZ.x / ts, mesh.originXZ.y / ts};
        if (mesh.treesOnly) {   // phase 4: a resident tile's trees at the new flora state
            if (swapTrees(key, mesh)) changed = true;
            continue;
        }
        m_pending.erase(key);
        if (m_massDiscard.erase(key)) { m_hasRefreshed = false; continue; }   // O64: meshed with the old boxes
        const bool massRebuild = m_massRebuild.erase(key) > 0;   // O64: an in-place rebuild lands
        if (!massRebuild && !m_wanted.count(key)) continue;          // superseded while meshing
        if (m_tiles.count(key)) {
            if (!massRebuild) continue;              // already resident
            if (mesh.vertices.empty()) continue;     // keep the old tile
            auto old = m_tiles.find(key);
            retireTile(old->second);
            m_tiles.erase(old);
        }
        if (mesh.vertices.empty()) continue;
        // Evaluate terrainHidden AT LANDING. Without this, a tile landing over already-
        // resident chunks entered the draw list VISIBLE until the next wanted-set refresh
        // (64 u of camera travel) or the 15-frame recheck — which is skipped on refresh
        // frames, so continuous camera movement starves it. Result: frames-long flashes
        // of coarse, offset, unlit, non-raycastable terrain wherever tiles land inside
        // residency (user-reported "false voxels that appear and disappear with camera
        // movement"; tile churn from live applies / clearTiles made it constant).
        if (m_chunkCoverage && m_nearFieldRadius > 0.0f && key.ring >= 1 &&
            key.ring <= int(m_params.ringSteps.size())) {
            const int tileSize = FarTerrainMesher::kColumns *
                                 std::max(1, m_params.ringSteps[size_t(key.ring - 1)]);
            const float T = float(tileSize);
            const glm::vec2 center((key.x + 0.5f) * T, (key.z + 0.5f) * T);
            const float d = glm::length(center - glm::vec2(m_lastRefreshPos));
            if (d + T * 0.7071f < m_nearFieldRadius - 32.0f) {
                const glm::ivec2 minXZ(key.x * tileSize, key.z * tileSize);
                const glm::ivec2 maxXZ(minXZ.x + tileSize, minXZ.y + tileSize);
                if (m_chunkCoverage(minXZ, maxXZ)) m_terrainHidden.insert(key);
            }
        }
        if (uploadTile(key, mesh)) {
            changed = true;
            // phase 4: built before the last flora change landed in the mesher -> its trees re-plan now
            const GpuTile& t = m_tiles.at(key);
            // audit 7 #2: built before a flora change landed -- its plan may predate a stand-age change: plan afresh
            if (t.floraPlan && t.floraEpoch < m_floraEpoch) requestTreeReplan(key, t, true);
        }
    }
    if (changed) rebuildDrawList();
}

void FarTerrainManager::evictTiles(const glm::vec3& cameraPos) {
    bool changed = false;
    for (auto it = m_tiles.begin(); it != m_tiles.end();) {
        if (!m_keep.count(it->first)) {
            retireTile(it->second);
            it = m_tiles.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }

    // LRU cap: evict the farthest non-wanted tiles first if we're over budget.
    if (int(m_tiles.size()) > m_params.maxResidentTiles) {
        const glm::vec2 cam(cameraPos.x, cameraPos.z);
        std::vector<std::pair<float, FarTileKey>> byDist;
        byDist.reserve(m_tiles.size());
        for (const auto& [key, tile] : m_tiles) {
            glm::vec2 center = tile.origin + glm::vec2((tile.aabbMax.x - tile.aabbMin.x) * 0.5f,
                                                       (tile.aabbMax.z - tile.aabbMin.z) * 0.5f);
            byDist.push_back({glm::length(center - cam), key});
        }
        std::sort(byDist.begin(), byDist.end(),
                  [](const auto& a, const auto& b) { return a.first > b.first; });
        for (const auto& [d, key] : byDist) {
            if (int(m_tiles.size()) <= m_params.maxResidentTiles) break;
            if (m_wanted.count(key)) continue;  // never LRU-evict a wanted tile
            auto it = m_tiles.find(key);
            if (it != m_tiles.end()) {
                retireTile(it->second);
                m_tiles.erase(it);
                changed = true;
            }
        }
        if (int(m_tiles.size()) > m_params.maxResidentTiles) {
            LOG_WARN("FarTerrain", "Wanted tile set ({}) exceeds maxResidentTiles ({})",
                     m_tiles.size(), m_params.maxResidentTiles);
        }
    }

    if (changed) rebuildDrawList();
}

void FarTerrainManager::tickGraveyard() {
    for (auto it = m_graveyard.begin(); it != m_graveyard.end();) {
        if (--it->first <= 0) {
            destroyTile(it->second);
            it = m_graveyard.erase(it);
        } else {
            ++it;
        }
    }
}

void FarTerrainManager::update(const glm::vec3& cameraPos) {
    tickGraveyard();
    if (!m_mesher) return;

    if (!m_params.enabled) {
        // Disabled: stop feeding the worker; keep resident tiles (cheap, redraw-ready).
        if (m_wasEnabled) {
            std::lock_guard<std::mutex> lock(m_requestMutex);
            m_requests.clear();
            m_pending.clear();
            m_wasEnabled = false;
        }
        return;
    }
    if (!m_wasEnabled)   // audit 5 #5: re-enabled -- re-plans dropped while disabled are queued again
        for (const auto& [key, tile] : m_tiles)
            if (tile.floraPlan && tile.floraEpoch < m_floraEpoch) requestTreeReplan(key, tile);
    m_wasEnabled = true;

    const glm::vec2 camXZ(cameraPos.x, cameraPos.z);
    const float vsNow = m_params.viewScale > 0.0f ? m_params.viewScale : 1.0f;
    const bool viewScaleChanged = std::abs(vsNow - m_lastRefreshViewScale) > 1e-4f;
    const bool maxDistanceChanged =
        std::abs(m_params.maxDistance - m_lastRefreshMaxDistance) > 1e-3f;
    if (!m_hasRefreshed || viewScaleChanged || maxDistanceChanged ||
        glm::length(camXZ - m_lastRefreshPos) > kRefreshDistance) {
        refreshWantedSet(cameraPos);
        evictTiles(cameraPos);
    } else if (--m_coverageRecheckCountdown <= 0) {
        // No full refresh this frame: keep terrainHidden honest while the camera is still —
        // chunks stream + mesh in without any camera movement (world load, teleports, mesh
        // backlog draining) and the tile must stop drawing over them promptly.
        m_coverageRecheckCountdown = 15;   // ~4 Hz at 60 FPS; predicate runs on interior tiles only
        recheckTerrainHidden(cameraPos);
    }

    if (!m_params.threaded) {
        // Fallback mode: build ONE tile per frame synchronously (bisect aid).
        TileRequest req{};
        bool has = false;
        {
            std::lock_guard<std::mutex> lock(m_requestMutex);
            if (!m_requests.empty()) { req = m_requests.front(); m_requests.pop_front(); has = true; }
        }
        if (has) {
            FarTileMesh mesh = req.treesOnly ? m_mesher->rebuildTrees(req.key, req.step, req.yBias, req.plan)   // audit 5 #4
                                             : m_mesher->buildTile(req.key, req.step);
            std::lock_guard<std::mutex> lock(m_resultMutex);
            m_results.push_back(std::move(mesh));
        }
    }

    drainResults();
}

size_t FarTerrainManager::debugBuildTile(const glm::vec3& worldPos, int step) {
    if (!m_mesher || step <= 0) return 0;
    if (m_worker.joinable()) {
        // The worker owns the mesher while running; route the debug build through it.
        const int tileSize = FarTerrainMesher::kColumns * step;
        FarTileKey key{1, int(std::floor(worldPos.x / float(tileSize))),
                       int(std::floor(worldPos.z / float(tileSize)))};
        m_wanted.insert(key);
        m_pending.insert(key);
        {
            std::lock_guard<std::mutex> lock(m_requestMutex);
            m_requests.push_front({key, step, 0.0f});
        }
        m_requestCv.notify_all();
        return FarTerrainMesher::kColumns * FarTerrainMesher::kColumns;  // built async
    }

    const int tileSize = FarTerrainMesher::kColumns * step;
    FarTileKey key{1, int(std::floor(worldPos.x / float(tileSize))),
                   int(std::floor(worldPos.z / float(tileSize)))};
    FarTileMesh mesh = m_mesher->buildTile(key, step);
    if (mesh.vertices.empty()) return 0;
    auto it = m_tiles.find(key);
    if (it != m_tiles.end()) {
        retireTile(it->second);
        m_tiles.erase(it);
    }
    m_wanted.insert(key);
    m_keep.insert(key);
    if (!uploadTile(key, mesh)) return 0;
    rebuildDrawList();
    LOG_INFO("FarTerrain", "Debug tile built: tile=({},{}) step={} verts={}",
             key.x, key.z, step, mesh.vertices.size());
    return mesh.vertices.size();
}

bool FarTerrainManager::uploadTile(const FarTileKey& key, const FarTileMesh& mesh) {
    GpuTile tile;
    tile.indexCount = uint32_t(mesh.indices.size());
    tile.origin     = glm::vec2(float(mesh.originXZ.x), float(mesh.originXZ.y));
    tile.aabbMin    = glm::vec3(float(mesh.originXZ.x), mesh.minY, float(mesh.originXZ.y));
    tile.aabbMax    = glm::vec3(float(mesh.originXZ.x + mesh.tileSize), mesh.maxY,
                                float(mesh.originXZ.y + mesh.tileSize));

    if (!createHostBuffer(mesh.vertices.size() * sizeof(FarVertex),
                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, mesh.vertices.data(),
                          tile.vertexBuffer, tile.vertexMemory) ||
        !createHostBuffer(mesh.indices.size() * sizeof(uint32_t),
                          VK_BUFFER_USAGE_INDEX_BUFFER_BIT, mesh.indices.data(),
                          tile.indexBuffer, tile.indexMemory)) {
        destroyTile(tile);
        LOG_ERROR("FarTerrain", "Failed to allocate GPU buffers for tile ({},{})", key.x, key.z);
        return false;
    }

    // M7-I6: the massing section, its own buffers. A failed upload degrades to a tile without boxes.
    if (!mesh.massIndices.empty() && !mesh.massVertices.empty()) {
        if (createHostBuffer(mesh.massVertices.size() * sizeof(FarVertex), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                             mesh.massVertices.data(), tile.massVertexBuffer, tile.massVertexMemory) &&
            createHostBuffer(mesh.massIndices.size() * sizeof(uint32_t), VK_BUFFER_USAGE_INDEX_BUFFER_BIT,
                             mesh.massIndices.data(), tile.massIndexBuffer, tile.massIndexMemory)) {
            tile.massIndexCount = uint32_t(mesh.massIndices.size());
        } else {
            LOG_WARN("FarTerrain", "Massing buffers failed for tile ({},{}) - drawn without boxes", key.x, key.z);
        }
    }

    // Far-tree impostor instances (optional — empty beyond impostor range / treeless tiles).
    // A failed tree upload degrades to a treeless tile rather than dropping the terrain.
    if (!mesh.trees.empty()) {
        if (createHostBuffer(mesh.trees.size() * sizeof(FarTreeInstance),
                             VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, mesh.trees.data(),
                             tile.treeBuffer, tile.treeMemory)) {
            tile.treeCount = uint32_t(mesh.trees.size());
            tile.treeRanges = mesh.treeRanges;
            for (const auto& t : mesh.trees)
                tile.treeMaxHeight = std::max(tile.treeMaxHeight, t.height);
        } else {
            LOG_WARN("FarTerrain", "Tree instance buffer failed for tile ({},{}) — drawn bare",
                     key.x, key.z);
        }
    }

    tile.floraPlan = mesh.floraPlan;   // phase 4
    tile.treeYBias = mesh.treeYBias;
    tile.step = mesh.step;
    tile.floraEpoch = mesh.floraEpoch;
    m_tiles.emplace(key, tile);
    return true;
}

void FarTerrainManager::retireTile(GpuTile& tile) {
    m_graveyard.push_back({kGraveyardFrames, tile});
    tile = GpuTile{};
}

void FarTerrainManager::destroyTile(GpuTile& tile) {
    if (tile.vertexBuffer != VK_NULL_HANDLE) vkDestroyBuffer(m_device, tile.vertexBuffer, nullptr);
    if (tile.vertexMemory != VK_NULL_HANDLE) vkFreeMemory(m_device, tile.vertexMemory, nullptr);
    if (tile.indexBuffer  != VK_NULL_HANDLE) vkDestroyBuffer(m_device, tile.indexBuffer, nullptr);
    if (tile.indexMemory  != VK_NULL_HANDLE) vkFreeMemory(m_device, tile.indexMemory, nullptr);
    if (tile.massVertexBuffer != VK_NULL_HANDLE) vkDestroyBuffer(m_device, tile.massVertexBuffer, nullptr);
    if (tile.massVertexMemory != VK_NULL_HANDLE) vkFreeMemory(m_device, tile.massVertexMemory, nullptr);
    if (tile.massIndexBuffer  != VK_NULL_HANDLE) vkDestroyBuffer(m_device, tile.massIndexBuffer, nullptr);
    if (tile.massIndexMemory  != VK_NULL_HANDLE) vkFreeMemory(m_device, tile.massIndexMemory, nullptr);
    if (tile.treeBuffer   != VK_NULL_HANDLE) vkDestroyBuffer(m_device, tile.treeBuffer, nullptr);
    if (tile.treeMemory   != VK_NULL_HANDLE) vkFreeMemory(m_device, tile.treeMemory, nullptr);
    tile = GpuTile{};
}

void FarTerrainManager::clearTiles() {
    for (auto& [key, tile] : m_tiles) destroyTile(tile);
    m_tiles.clear();
    m_draws.clear();
}

void FarTerrainManager::rebuildDrawList() {
    m_draws.clear();
    m_draws.reserve(m_tiles.size());
    for (const auto& [key, tile] : m_tiles) {
        TileDraw d;
        d.draw.vertexBuffer = tile.vertexBuffer;
        d.draw.indexBuffer  = tile.indexBuffer;
        d.draw.indexCount   = tile.indexCount;
        d.draw.origin       = tile.origin;
        d.aabbMin           = tile.aabbMin;
        d.aabbMax           = tile.aabbMax;
        d.treeBuffer        = tile.treeBuffer;
        d.treeCount         = tile.treeCount;
        d.treeMaxHeight     = tile.treeMaxHeight;
        d.treeRanges        = tile.treeRanges;
        d.terrainHidden     = m_terrainHidden.count(key) > 0;
        if (tile.massIndexCount > 0) {   // M7-I6
            d.massDraw = d.draw;
            d.massDraw.vertexBuffer = tile.massVertexBuffer;
            d.massDraw.indexBuffer  = tile.massIndexBuffer;
            d.massDraw.indexCount   = tile.massIndexCount;
        } else {
            d.massDraw.indexCount = 0;
        }
        m_draws.push_back(d);
    }
}

bool FarTerrainManager::createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                         const void* data, VkBuffer& buffer, VkDeviceMemory& memory) {
    if (size == 0) return false;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size        = size;
    bufferInfo.usage       = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS) return false;

    VkMemoryRequirements memReq;
    vkGetBufferMemoryRequirements(m_device, buffer, &memReq);

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize  = memReq.size;
    allocInfo.memoryTypeIndex = findMemoryType(
        memReq.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (vkAllocateMemory(m_device, &allocInfo, nullptr, &memory) != VK_SUCCESS) {
        vkDestroyBuffer(m_device, buffer, nullptr);
        buffer = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(m_device, buffer, memory, 0);

    void* mapped = nullptr;
    if (vkMapMemory(m_device, memory, 0, size, 0, &mapped) != VK_SUCCESS) {
        vkDestroyBuffer(m_device, buffer, nullptr);
        vkFreeMemory(m_device, memory, nullptr);
        buffer = VK_NULL_HANDLE;
        memory = VK_NULL_HANDLE;
        return false;
    }
    std::memcpy(mapped, data, size_t(size));
    vkUnmapMemory(m_device, memory);
    return true;
}

uint32_t FarTerrainManager::findMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties) {
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
        if ((typeFilter & (1u << i)) &&
            (memProps.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    LOG_ERROR("FarTerrain", "No suitable memory type for far-terrain buffers");
    return 0;
}

} // namespace Graphics
} // namespace Phyxel
