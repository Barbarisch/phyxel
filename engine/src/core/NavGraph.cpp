#include "core/NavGraph.h"
#include "core/voxfound/WorldReads.h"   // F7.22
#include "core/ChunkManager.h"
#include <algorithm>
#include <cmath>
#include <climits>
#include <queue>
#include <unordered_set>
#include <mutex>
#include <thread>
#include <functional>

namespace Phyxel {
namespace Core {

namespace {
inline int divFloor(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

// Footprint sample columns: centre + 4 corners (the TraversalProbe rectangle).
inline void footprint(int fx, int fz, int hw, int xs[5], int zs[5]) {
    xs[0] = fx;      zs[0] = fz;
    xs[1] = fx - hw; zs[1] = fz - hw;
    xs[2] = fx + hw; zs[2] = fz - hw;
    xs[3] = fx - hw; zs[3] = fz + hw;
    xs[4] = fx + hw; zs[4] = fz + hw;
}

// 4-direction table shared by neighbors(), linkColumn() and the clear-walk test.
constexpr int kDX[4] = { 1, -1, 0,  0 };
constexpr int kDZ[4] = { 0,  0, 1, -1 };
inline int dirIndex(int dx, int dz) {
    for (int d = 0; d < 4; ++d) if (kDX[d] == dx && kDZ[d] == dz) return d;
    return -1;
}
} // namespace

NavGraph::NavGraph(ChunkManager* chunkManager) : m_chunkManager(chunkManager) {
    // The live world is sub-cube: classify by cube type, sample Partial cubes at 1/9 m (or 1/8 m on the switched world).
    if (m_chunkManager) {
        m_fillFunc = liveNavCellFill(m_chunkManager);
        m_microFunc = liveNavMicro(m_chunkManager, [this] { return m_perM; });
    }
}

CellFillFunc liveNavCellFill(ChunkManager* cm, std::function<int(const glm::ivec3&)> obstacleFill) {
    return [cm, obstacleFill](const glm::ivec3& cube) -> CellFill {
        const int ob = obstacleFill ? obstacleFill(cube) : 0;
        if (ob == 2) return CellFill::Solid;
        switch (cm->collidesTypeAt(cube)) {   // §3.10: a block full of leaves is Empty, a trunk Solid
            case VoxelLocation::CUBE:  return CellFill::Solid;
            case VoxelLocation::EMPTY: return ob == 1 ? CellFill::Partial : CellFill::Empty;
            default:                   return CellFill::Partial;
        }
    };
}

MicroQueryFunc liveNavMicro(ChunkManager* cm, std::function<int()> perM,
                            std::function<bool(const glm::ivec3&)> obstacleMicro) {
    return [cm, perM, obstacleMicro](const glm::ivec3& micro) -> bool {
        // F7.22: on the switched world the graph runs at 8 cells per metre and reads the 1/8 m voxels directly
        // (fetched per call: the reads are replaced at every stream shift); the non-voxel overlay stays a 1/9 m
        // raster, sampled at the 1/9 cell holding this voxel's centre (stated)
        if (perM && perM() == 8)
            if (const auto* r = cm->voxFoundReads()) {
                auto to9 = [](int v) { return static_cast<int>(std::floor((v + 0.5) * 9.0 / 8.0)); };
                return r->collidesVoxel(micro) ||   // §3.10
                       (obstacleMicro && obstacleMicro(glm::ivec3(to9(micro.x), to9(micro.y), to9(micro.z))));
            }
        return cm->collidesMicro(micro) || (obstacleMicro && obstacleMicro(micro));   // §3.10
    };
}

NavGraph::NavGraph(VoxelQueryFunc queryFunc) : m_queryFunc(std::move(queryFunc)) {}
NavGraph::NavGraph(CellFillFunc fill, MicroQueryFunc micro, MicroQueryFunc support)
    : m_fillFunc(std::move(fill)), m_microFunc(std::move(micro)),
      m_supportFunc(std::move(support)) {}

int64_t NavGraph::packKey(int x, int z) {
    return (static_cast<int64_t>(static_cast<uint32_t>(x)) << 32) |
            static_cast<int64_t>(static_cast<uint32_t>(z));
}

int64_t NavGraph::packCell(const glm::ivec3& c) {
    return (static_cast<int64_t>(static_cast<uint16_t>(c.y)) << 48) |
           (static_cast<int64_t>(static_cast<uint32_t>(c.x) & 0xFFFFFF) << 24) |
            static_cast<int64_t>(static_cast<uint32_t>(c.z) & 0xFFFFFF);
}

bool NavGraph::hasVoxel(const glm::ivec3& p) const {
    if (m_queryFunc) return m_queryFunc(p);
    if (m_chunkManager) return m_chunkManager->collidesAt(p);   // §3.10: what collides
    return false;
}

// ---------------------------------------------------------------------------
// CUBE mode: scan a column bottom-to-top, recording every solid voxel whose top has
// enough empty headroom for the agent to stand. Multi-level by construction.
// ---------------------------------------------------------------------------
std::vector<NavSurface> NavGraph::buildColumnCube(int x, int z, const NavAgentProfile& agent) const {
    std::vector<NavSurface> surfaces;
    const int need = std::max(1, agent.height);
    for (int y = MIN_SCAN_Y; y <= MAX_SCAN_Y; ++y) {
        if (!hasVoxel({x, y, z})) continue;            // need a solid voxel to stand on
        if (hasVoxel({x, y + 1, z})) continue;         // its top must be exposed
        int hr = 0;
        for (int h = 1; h <= MAX_HEADROOM && !hasVoxel({x, y + h, z}); ++h) ++hr;
        if (hr >= need) {
            NavSurface s;
            s.x = x; s.z = z; s.floorY = y;
            s.headroom = static_cast<uint16_t>(std::min(hr, MAX_HEADROOM));
            s.floorTopMicro = (y + 1) * m_perM;
            s.headroomMicro = static_cast<uint16_t>(s.headroom * m_perM);
            surfaces.push_back(s);
        }
    }
    return surfaces;
}

// ---------------------------------------------------------------------------
// m_perM mode
// ---------------------------------------------------------------------------
CellFill NavGraph::fillAt(const glm::ivec3& cube, FillCache& cache) const {
    const int64_t k = packCell(cube);
    auto it = cache.cells.find(k);
    if (it != cache.cells.end()) return it->second;
    const CellFill f = m_fillFunc ? m_fillFunc(cube) : CellFill::Empty;
    cache.cells.emplace(k, f);
    return f;
}

bool NavGraph::microSolid(const glm::ivec3& micro, FillCache& cache) const {
    const glm::ivec3 cube(divFloor(micro.x, m_perM), divFloor(micro.y, m_perM), divFloor(micro.z, m_perM));
    switch (fillAt(cube, cache)) {
        case CellFill::Empty: return false;
        case CellFill::Solid: return true;
        default:              return m_microFunc(micro);
    }
}

bool NavGraph::microSupports(const glm::ivec3& micro, FillCache& cache) const {
    return m_supportFunc ? m_supportFunc(micro) : microSolid(micro, cache);
}

bool NavGraph::boxFits(int fx, int fy, int fz, int hw, int heightMicro, FillCache& cache) const {
    int xs[5], zs[5];
    footprint(fx, fz, hw, xs, zs);
    const int yTop = fy + heightMicro;                 // exclusive
    for (int i = 0; i < 5; ++i) {
        const int cx = divFloor(xs[i], m_perM), cz = divFloor(zs[i], m_perM);
        // Walk the span cube by cube so Empty/Solid cubes cost one lookup each.
        for (int cy = divFloor(fy, m_perM); cy * m_perM < yTop; ++cy) {
            const CellFill f = fillAt({cx, cy, cz}, cache);
            if (f == CellFill::Empty) continue;
            if (f == CellFill::Solid) return false;
            const int y0 = std::max(fy, cy * m_perM), y1 = std::min(yTop, (cy + 1) * m_perM);
            for (int y = y0; y < y1; ++y)
                if (m_microFunc({xs[i], y, zs[i]})) return false;
        }
    }
    return true;
}

bool NavGraph::boxSupported(int fx, int fy, int fz, int hw, FillCache& cache) const {
    int xs[5], zs[5];
    footprint(fx, fz, hw, xs, zs);
    for (int i = 0; i < 5; ++i)
        if (microSupports({xs[i], fy - 1, zs[i]}, cache)) return true;
    return false;
}

std::vector<NavSurface> NavGraph::buildColumnMicro(int x, int z, const NavAgentProfile& agent,
                                                   FillCache& cache) const {
    std::vector<NavSurface> surfaces;
    const int hw = std::clamp(agent.halfWidthMicro, 0, (m_perM - 1) / 2);   // footprint stays inside its own cell
    const int need = std::max(1, agent.heightMicro);
    const int fx = x * m_perM + m_perM / 2, fz = z * m_perM + m_perM / 2;         // cell centre, micro
    const int maxHeadroomMicro = MAX_HEADROOM * m_perM;

    // A layer is "solid" for standing/blocking if any footprint sample is solid there.
    auto layerSolid = [&](int my) { return boxSupported(fx, my + 1, fz, hw, cache); };

    for (int cy = MIN_SCAN_Y; cy <= MAX_SCAN_Y; ++cy) {
        const CellFill f = fillAt({x, cy, z}, cache);
        if (f == CellFill::Empty) continue;                     // nothing to stand on in this cube
        const int base = cy * m_perM;
        // Candidate floor tops: a solid layer with a free layer above it.
        const int firstLayer = (f == CellFill::Solid) ? base + m_perM - 1 : base;
        for (int my = firstLayer; my < base + m_perM; ++my) {
            if (!layerSolid(my) || layerSolid(my + 1)) continue;
            const int feet = my + 1;
            // Headroom above the feet, cube-accelerated.
            int hr = 0;
            bool open = true;
            for (int hy = divFloor(feet, m_perM); open && hr < maxHeadroomMicro; ++hy) {
                const CellFill fa = fillAt({x, hy, z}, cache);
                const int y0 = std::max(feet, hy * m_perM), y1 = (hy + 1) * m_perM;
                if (fa == CellFill::Empty) { hr += y1 - y0; continue; }
                for (int y = y0; y < y1; ++y) {
                    if (layerSolid(y)) { open = false; break; }
                    ++hr;
                }
            }
            hr = std::min(hr, maxHeadroomMicro);
            if (hr < need) continue;
            NavSurface s;
            s.x = x; s.z = z;
            s.floorY = divFloor(my, m_perM);
            s.floorTopMicro = feet;
            s.headroomMicro = static_cast<uint16_t>(hr);
            s.headroom = static_cast<uint16_t>(std::min(hr / m_perM, MAX_HEADROOM));
            surfaces.push_back(s);
        }
    }
    return surfaces;
}

bool NavGraph::sweepEdge(const NavSurface& from, const NavSurface& to, const NavAgentProfile& agent,
                         FillCache& cache, int lateral) const {
    const int fa = from.floorTopMicro, fb = to.floorTopMicro;
    const int dy = fb - fa;
    if (dy > agent.stepUpMicro)   return false;       // too tall a step up
    if (-dy > (agent.maxFallY * m_perM)) return false;     // drop too far down
    const int hw = std::clamp(agent.halfWidthMicro, 0, (m_perM - 1) / 2);
    const int H  = std::max(1, agent.heightMicro);
    const int dx = to.x - from.x, dz = to.z - from.z;
    // Lateral shift is perpendicular to the travel axis.
    const int sx = from.x * m_perM + m_perM / 2 + (dx == 0 ? lateral : 0);
    const int sz = from.z * m_perM + m_perM / 2 + (dz == 0 ? lateral : 0);
    const bool isStep = std::abs(dy) <= agent.stepUpMicro;
    for (int k = 1; k <= m_perM; ++k) {
        const int px = sx + dx * k, pz = sz + dz * k;
        const bool inFrom = divFloor(px, m_perM) == from.x && divFloor(pz, m_perM) == from.z;
        bool ok;
        if (isStep) {
            // A STEP (<= the auto step-up): the controller lifts the body the moment it
            // meets the riser, so around the boundary the footprint may straddle the riser
            // at EITHER level — the box must fit at one of them (TraversalProbe's step
            // rule). Testing only the "current cell's" level rejected every generated
            // door: the interior slab is flush with the outer wall face, and the trailing
            // corners of a box at the low level clip the slab edge (Ravenmere L4).
            ok = boxFits(px, fa, pz, hw, H, cache) || boxFits(px, fb, pz, hw, H, cache);
        } else {
            // A FALL: walk at the high level until unsupported, then the body sweeps the
            // whole span down to the landing — the `to` side must be clear from `fb` up
            // to `fa + H`.
            ok = inFrom ? boxFits(px, fa, pz, hw, H, cache)
                        : boxFits(px, fb, pz, hw, H + (fa - fb), cache);
        }
        if (!ok) return false;
    }
    return true;
}

void NavGraph::linkColumn(int x, int z, const NavAgentProfile& agent, FillCache& cache) {
    auto it = m_columns.find(packKey(x, z));
    if (it == m_columns.end()) return;
    for (NavSurface& s : it->second) {
        for (int d = 0; d < 4; ++d) {
            s.edge[d] = -1;
            s.slack[d] = -1;
            const auto& col = columnSurfaces(x + kDX[d], z + kDZ[d]);
            int bestAbs = INT_MAX;
            for (int lvl = 0; lvl < static_cast<int>(col.size()) && lvl < 127; ++lvl) {
                const int dy = col[lvl].floorTopMicro - s.floorTopMicro;
                if (dy > agent.stepUpMicro || -dy > (agent.maxFallY * m_perM)) continue;
                if (std::abs(dy) >= bestAbs) continue;
                if (!sweepEdge(s, col[lvl], agent, cache)) continue;
                bestAbs = std::abs(dy);
                s.edge[d] = static_cast<int8_t>(lvl);
                // Lateral slack: widen symmetrically until a shifted sweep hits something.
                int slack = 0;
                while (slack < 4 && sweepEdge(s, col[lvl], agent, cache, slack + 1)
                                 && sweepEdge(s, col[lvl], agent, cache, -(slack + 1))) ++slack;
                s.slack[d] = static_cast<int8_t>(slack);
            }
        }
    }
}

NavAgentProfile NavGraph::scaledAgent(const NavAgentProfile& a) const {
    if (m_perM == MICRO) return a;
    NavAgentProfile s = a;
    auto up = [&](int micro) { return static_cast<int>(std::ceil(micro * m_perM / double(MICRO) - 1e-9)); };
    auto down = [&](int micro) { return static_cast<int>(std::floor(micro * m_perM / double(MICRO) + 1e-9)); };
    s.halfWidthMicro = up(a.halfWidthMicro);
    s.heightMicro = up(a.heightMicro);
    s.stepUpMicro = down(a.stepUpMicro);
    return s;
}

void NavGraph::buildRegion(const glm::ivec2& minXZ, const glm::ivec2& maxXZ, const NavAgentProfile& agentIn,
                           int threads) {
    std::unique_lock lock(m_mutex);
    if (m_chunkManager) m_perM = m_chunkManager->voxFoundReads() ? 8 : MICRO;   // F7.22
    const NavAgentProfile agent = scaledAgent(agentIn);
    m_columns.clear();
    m_minBounds = glm::min(minXZ, maxXZ);
    m_maxBounds = glm::max(minXZ, maxXZ);
    const int nx = m_maxBounds.x - m_minBounds.x + 1;
    const int nz = m_maxBounds.y - m_minBounds.y + 1;
    if (threads <= 0) {
        // Automatic: one worker per hardware thread, but a region of a few hundred columns
        // (a test rig, a single building) is not worth the thread start-up.
        const int hw = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
        threads = std::min(hw, (nx * nz) / 256 + 1);
    }
    threads = std::max(1, std::min(threads, nx));   // one x-stripe per worker at least
    m_lastBuildThreads = threads;

    // 1. Columns. Each worker takes x-stripes x = min + t, t + threads, ... into its own
    //    list with its own fill memo (the world is only read), then the lists are merged in
    //    stripe order - the map content does not depend on the thread count.
    using Built = std::vector<std::pair<int64_t, std::vector<NavSurface>>>;
    std::vector<Built> built(static_cast<size_t>(threads));
    auto buildStripes = [&](int t) {
        FillCache cache;
        Built& out = built[static_cast<size_t>(t)];
        for (int x = m_minBounds.x + t; x <= m_maxBounds.x; x += threads)
            for (int z = m_minBounds.y; z <= m_maxBounds.y; ++z) {
                auto col = microMode() ? buildColumnMicro(x, z, agent, cache) : buildColumnCube(x, z, agent);
                if (!col.empty()) out.emplace_back(packKey(x, z), std::move(col));
            }
    };
    auto runParallel = [&](const std::function<void(int)>& fn) {
        if (threads == 1) { fn(0); return; }
        std::vector<std::thread> pool;
        pool.reserve(static_cast<size_t>(threads) - 1);
        for (int t = 1; t < threads; ++t) pool.emplace_back(fn, t);
        fn(0);
        for (auto& th : pool) th.join();
    };
    runParallel(buildStripes);
    size_t total = 0;
    for (const auto& b : built) total += b.size();
    m_columns.reserve(total);
    for (auto& b : built)
        for (auto& [key, col] : b) m_columns.emplace(key, std::move(col));
    built.clear();

    // 2. Edges (micro mode). linkColumn writes only its own column's edge/slack and reads
    //    the neighbours' SURFACES (floorTopMicro), never their edges, so columns partition
    //    across workers; the map itself is not modified here.
    if (microMode()) {
        std::vector<const std::vector<NavSurface>*> cols;
        cols.reserve(m_columns.size());
        for (const auto& [key, col] : m_columns) if (!col.empty()) cols.push_back(&col);
        auto linkSlice = [&](int t) {
            FillCache cache;
            for (size_t i = static_cast<size_t>(t); i < cols.size(); i += static_cast<size_t>(threads))
                linkColumn(cols[i]->front().x, cols[i]->front().z, agent, cache);
        };
        runParallel(linkSlice);
    }
}

void NavGraph::rebuildColumn(int x, int z, const NavAgentProfile& agentIn) {
    std::unique_lock lock(m_mutex);
    const NavAgentProfile agent = scaledAgent(agentIn);   // F7.22
    FillCache cache;
    auto col = microMode() ? buildColumnMicro(x, z, agent, cache) : buildColumnCube(x, z, agent);
    int64_t key = packKey(x, z);
    if (col.empty()) m_columns.erase(key);
    else             m_columns[key] = std::move(col);
    if (microMode()) {
        // The column's own edges, and the neighbours' edges that point at it.
        linkColumn(x, z, agent, cache);
        for (int d = 0; d < 4; ++d) linkColumn(x + kDX[d], z + kDZ[d], agent, cache);
    }
}

const std::vector<NavSurface>& NavGraph::columnSurfaces(int x, int z) const {
    static const std::vector<NavSurface> kEmpty;
    auto it = m_columns.find(packKey(x, z));
    return it != m_columns.end() ? it->second : kEmpty;
}

const NavSurface* NavGraph::surface(const NavNodeId& id) const {
    if (!id.valid()) return nullptr;
    const auto& col = columnSurfaces(id.x, id.z);
    if (id.level < 0 || id.level >= static_cast<int>(col.size())) return nullptr;
    return &col[id.level];
}

std::vector<NavNodeId> NavGraph::neighbors(const NavNodeId& id, const NavAgentProfile& agent) const {
    std::vector<NavNodeId> out;
    const NavSurface* s = surface(id);
    if (!s) return out;

    if (microMode()) {
        // Edges were swept at build time against the agent's footprint (see linkColumn).
        for (int d = 0; d < 4; ++d)
            if (s->edge[d] >= 0) out.push_back(NavNodeId{s->x + kDX[d], s->z + kDZ[d], s->edge[d]});
        return out;
    }

    // CUBE mode: 4-connected (no diagonal corner-cutting). Diagonals + jump/climb/fall
    // edges are a later slice.
    for (int d = 0; d < 4; ++d) {
        const int nx = s->x + kDX[d];
        const int nz = s->z + kDZ[d];
        const auto& col = columnSurfaces(nx, nz);
        for (int lvl = 0; lvl < static_cast<int>(col.size()); ++lvl) {
            const int dyUp = col[lvl].floorY - s->floorY;   // + up, - down
            if (dyUp >  agent.stepHeight) continue;          // too tall a step up
            if (-dyUp > agent.maxFallY)   continue;          // drop too far down
            out.push_back(NavNodeId{nx, nz, lvl});
        }
    }
    return out;
}

NavNodeId NavGraph::surfaceAt(const glm::vec3& worldPos) const {
    const int x = static_cast<int>(std::floor(worldPos.x));
    const int z = static_cast<int>(std::floor(worldPos.z));
    const auto& col = columnSurfaces(x, z);
    int bestLevel = -1;
    if (microMode()) {
        // Highest feet level at or within one cube above the agent's feet.
        const int feetMicro = static_cast<int>(std::floor(worldPos.y * m_perM));
        int bestTop = INT_MIN;
        for (int lvl = 0; lvl < static_cast<int>(col.size()); ++lvl) {
            const int top = col[lvl].floorTopMicro;
            if (top <= feetMicro + m_perM && top > bestTop) { bestTop = top; bestLevel = lvl; }
        }
    } else {
        const int feetY = static_cast<int>(std::floor(worldPos.y));
        int bestFloor = INT_MIN;
        for (int lvl = 0; lvl < static_cast<int>(col.size()); ++lvl) {
            const int floorY = col[lvl].floorY;
            if (floorY <= feetY + 1 && floorY > bestFloor) {   // highest floor at/just below the feet
                bestFloor = floorY;
                bestLevel = lvl;
            }
        }
    }
    return bestLevel >= 0 ? NavNodeId{x, z, bestLevel} : NavNodeId{};
}

namespace {
// Hash for using NavNodeId as an unordered_map/set key in A*.
struct NodeHash {
    size_t operator()(const NavNodeId& n) const noexcept {
        uint64_t k = (static_cast<uint64_t>(static_cast<uint32_t>(n.x)) << 32) ^
                      static_cast<uint64_t>(static_cast<uint32_t>(n.z));
        return std::hash<uint64_t>{}(k * 1000003ull + static_cast<uint32_t>(n.level));
    }
};
} // namespace

NavGraph::PathResult NavGraph::findPathCore(const NavNodeId& start, const NavNodeId& goal,
                                            const NavAgentProfile& agent) const {
    PathResult result;
    const NavSurface* sStart = surface(start);
    const NavSurface* sGoal  = surface(goal);
    if (!sStart || !sGoal) return result;

    auto worldOf = [this](const NavSurface* s) {
        return glm::vec3(s->x + 0.5f, static_cast<float>(s->floorTopMicro) / static_cast<float>(m_perM),
                         s->z + 0.5f);
    };
    auto cubesUp = [this](const NavSurface* a, const NavSurface* b) {
        return std::abs(a->floorTopMicro - b->floorTopMicro) / static_cast<float>(m_perM);
    };
    if (start == goal) {
        result.found = true;
        result.nodes = {start};
        result.waypoints = {worldOf(sStart)};
        return result;
    }

    // Admissible heuristic: XZ Manhattan (min 1.0/step) + a small vertical term.
    auto heuristic = [&](const NavSurface* s) {
        return static_cast<float>(std::abs(s->x - sGoal->x) + std::abs(s->z - sGoal->z))
             + cubesUp(s, sGoal) * 0.4f;
    };

    struct OpenNode { float f; NavNodeId id; };
    struct Cmp { bool operator()(const OpenNode& a, const OpenNode& b) const { return a.f > b.f; } };
    std::priority_queue<OpenNode, std::vector<OpenNode>, Cmp> open;
    std::unordered_map<NavNodeId, float, NodeHash>    gScore;
    std::unordered_map<NavNodeId, NavNodeId, NodeHash> cameFrom;
    std::unordered_set<NavNodeId, NodeHash>            closed;

    gScore[start] = 0.0f;
    open.push({heuristic(sStart), start});

    while (!open.empty()) {
        OpenNode cur = open.top();
        open.pop();
        if (closed.count(cur.id)) continue;   // lazy deletion of stale entries
        closed.insert(cur.id);

        if (cur.id == goal) {
            result.found = true;
            std::vector<NavNodeId> rev;
            for (NavNodeId n = goal; !(n == start); n = cameFrom[n]) rev.push_back(n);
            rev.push_back(start);
            std::reverse(rev.begin(), rev.end());
            result.nodes = std::move(rev);
            for (const auto& id : result.nodes) result.waypoints.push_back(worldOf(surface(id)));
            return result;
        }

        ++result.nodesExpanded;
        const NavSurface* sCur = surface(cur.id);
        const float curG = gScore[cur.id];
        for (const NavNodeId& nb : neighbors(cur.id, agent)) {
            if (closed.count(nb)) continue;
            const NavSurface* sNb = surface(nb);
            const float stepCost = 1.0f + cubesUp(sNb, sCur) * 0.4f;   // climbing/falling costs extra
            const float tentative = curG + stepCost;
            auto it = gScore.find(nb);
            if (it == gScore.end() || tentative < it->second) {
                gScore[nb]   = tentative;
                cameFrom[nb] = cur.id;
                open.push({tentative + heuristic(sNb), nb});
            }
        }
    }
    return result;  // no path
}

NavGraph::PathResult NavGraph::findPath(const NavNodeId& start, const NavNodeId& goal,
                                        const NavAgentProfile& agent) const {
    std::shared_lock lock(m_mutex);
    return findPathCore(start, goal, agent);
}

NavGraph::PathResult NavGraph::findPath(const glm::vec3& from, const glm::vec3& to,
                                        const NavAgentProfile& agent) const {
    std::shared_lock lock(m_mutex);
    // surfaceAt()/findPathCore() are non-locking; safe under the shared lock held here.
    return findPathCore(surfaceAt(from), surfaceAt(to), agent);
}

NavGraph::PathResult NavGraph::findPathNear(const glm::vec3& from, const glm::vec3& to,
                                            const NavAgentProfile& agent, int radiusCells) const {
    std::shared_lock lock(m_mutex);
    const NavNodeId goal = surfaceAt(to);
    const NavNodeId start = surfaceAt(from);
    PathResult r = findPathCore(start, goal, agent);
    if (r.found || !goal.valid()) return r;
    struct Cand { float d; NavNodeId n; };
    std::vector<Cand> cands;
    const int cx = static_cast<int>(std::floor(from.x)), cz = static_cast<int>(std::floor(from.z));
    for (int dz = -radiusCells; dz <= radiusCells; ++dz)
        for (int dx = -radiusCells; dx <= radiusCells; ++dx) {
            if (dx == 0 && dz == 0) continue;
            const glm::vec3 p(cx + dx + 0.5f, from.y, cz + dz + 0.5f);
            const NavNodeId n = surfaceAt(p);
            if (!n.valid() || n == start) continue;
            // Same height band only (about a step either way): never start from a floor far above or below.
            if (const NavSurface* s = surface(n)) {
                const float standY = microMode() ? float(s->floorTopMicro) / float(m_perM) : float(s->floorY + 1);
                if (std::fabs(standY - from.y) > 1.5f) continue;
            }
            const float ex = p.x - from.x, ez = p.z - from.z;
            cands.push_back({ex * ex + ez * ez, n});
        }
    std::sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.d < b.d; });
    for (const auto& c : cands) {
        PathResult alt = findPathCore(c.n, goal, agent);
        if (alt.found) return alt;
    }
    return r;
}

bool NavGraph::hasClearWalkCore(const glm::vec3& a, const glm::vec3& b,
                                const NavAgentProfile& agent) const {
    const float dx = b.x - a.x, dz = b.z - a.z;
    const float dist = std::sqrt(dx * dx + dz * dz);
    // Sample finely enough that we can't tunnel through a 1-wide wall (<= ~0.25 cell).
    const int steps = std::max(1, static_cast<int>(std::ceil(dist / 0.25f)));

    if (microMode()) {
        // Follow the sampled line cell by cell. A straight line crosses cells OFF-CENTRE,
        // while edges were swept centre-to-centre, so a shortcut is only allowed where the
        // build recorded full lateral slack: every crossing must be a slack-4 edge and every
        // intermediate cell fully open. Tight crossings (door reveals) therefore keep their
        // cell-centre waypoints and the mover threads them exactly as the sweep proved.
        const NavNodeId start = surfaceAt(a);
        const NavNodeId end   = surfaceAt(b);
        if (!start.valid() || !end.valid()) return false;
        NavNodeId cur = start;
        int entryDir = -1;   // direction of travel when `cur` was entered (-1: the start cell)

        // The line's lateral offset (micro) from the face centre where it leaves `from`
        // in direction d. Crossings are proven by sweeps at every offset in [-slack, slack].
        auto lateralAt = [&](const NavNodeId& from, int d) -> int {
            if (kDX[d] != 0) {
                const float bx = static_cast<float>(from.x + (kDX[d] > 0 ? 1 : 0));
                const float t  = (bx - a.x) / dx;
                const float zc = a.z + dz * t;
                return static_cast<int>(std::lround((zc - (from.z + 0.5f)) * m_perM));
            }
            const float bz = static_cast<float>(from.z + (kDZ[d] > 0 ? 1 : 0));
            const float t  = (bz - a.z) / dz;
            const float xc = a.x + dx * t;
            return static_cast<int>(std::lround((xc - (from.x + 0.5f)) * m_perM));
        };
        // Cross from `from` into (nx,nz): the edge must exist and the line must pass
        // within the edge's lateral slack (`requireFull`: the whole face, for corner routes).
        auto step = [&](NavNodeId from, int nx, int nz, bool requireFull, NavNodeId& out) -> bool {
            const NavSurface* s = surface(from);
            if (!s) return false;
            const int d = dirIndex(nx - from.x, nz - from.z);
            if (d < 0 || s->edge[d] < 0) return false;
            if (requireFull ? s->slack[d] < 4 : std::abs(lateralAt(from, d)) > s->slack[d]) return false;
            out = NavNodeId{nx, nz, s->edge[d]};
            return true;
        };
        for (int i = 1; i <= steps; ++i) {
            const float t = static_cast<float>(i) / static_cast<float>(steps);
            const int cx = static_cast<int>(std::floor(a.x + dx * t));
            const int cz = static_cast<int>(std::floor(a.z + dz * t));
            if (cx == cur.x && cz == cur.z) continue;
            const int ddx = cx - cur.x, ddz = cz - cur.z;
            if (std::abs(ddx) > 1 || std::abs(ddz) > 1) return false;   // sampling skipped a cell
            NavNodeId next;
            if (ddx != 0 && ddz != 0) {
                // Corner crossing: both orthogonal routes must be fully open (no corner-cutting),
                // and the cell being left must be open unless it is the start.
                const NavSurface* sc = surface(cur);
                if (!sc || (!(cur == start) && !sc->openCell())) return false;
                NavNodeId midA, midB, viaA, viaB;
                const bool okA = step(cur, cx, cur.z, true, midA) && step(midA, cx, cz, true, viaA);
                const bool okB = step(cur, cur.x, cz, true, midB) && step(midB, cx, cz, true, viaB);
                if (!okA || !okB) return false;
                next = viaA;
                entryDir = -2;   // entered via a corner: treat as a bend
            } else {
                const int d = dirIndex(ddx, ddz);
                // Leaving an intermediate cell through a face other than the one opposite
                // its entry (the line bends inside the cell): the cell must be fully open.
                // Straight through (entryDir == d) is covered by the two crossings' sweeps.
                if (!(cur == start) && entryDir != d) {
                    const NavSurface* sc = surface(cur);
                    if (!sc || !sc->openCell()) return false;
                }
                if (!step(cur, cx, cz, false, next)) return false;
                entryDir = d;
            }
            cur = next;
        }
        return cur == end;
    }

    // CUBE mode. Both endpoints must stand on the same level for a straight shortcut.
    // floorY is one below the standing point (waypoints sit at floorY+1).
    const int floorA = static_cast<int>(std::floor(a.y)) - 1;
    const int floorB = static_cast<int>(std::floor(b.y)) - 1;
    if (std::abs(floorA - floorB) > agent.stepHeight) return false;
    const int need = std::max(1, agent.height);
    for (int i = 0; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const glm::vec3 p(a.x + dx * t, 0.0f, a.z + dz * t);
        const int cx = static_cast<int>(std::floor(p.x));
        const int cz = static_cast<int>(std::floor(p.z));
        const auto& col = columnSurfaces(cx, cz);
        const int wantFloor = static_cast<int>(std::round(floorA + (floorB - floorA) * t));
        bool ok = false;
        for (const NavSurface& s : col) {
            if (std::abs(s.floorY - wantFloor) <= agent.stepHeight && s.headroom >= need) {
                ok = true;
                break;
            }
        }
        if (!ok) return false;   // wall / gap / wrong level in the way
    }
    return true;
}

bool NavGraph::hasClearWalk(const glm::vec3& a, const glm::vec3& b,
                            const NavAgentProfile& agent) const {
    std::shared_lock lock(m_mutex);
    return hasClearWalkCore(a, b, agent);
}

int NavGraph::minimumSlackOnSegmentCore(const glm::vec3& a, const glm::vec3& b) const {
    if (!microMode()) return 4;
    const float dx = b.x - a.x, dz = b.z - a.z;
    const float dist = std::sqrt(dx * dx + dz * dz);
    if (dist < 1e-6f) return 4;
    const int steps = std::max(1, static_cast<int>(std::ceil(dist / 0.25f)));
    const NavNodeId start = surfaceAt(a);
    const NavNodeId end = surfaceAt(b);
    if (!start.valid() || !end.valid()) return -1;

    NavNodeId cur = start;
    int minimum = 4;
    auto cross = [&](NavNodeId from, int nx, int nz, NavNodeId& out) -> bool {
        const NavSurface* s = surface(from);
        if (!s) return false;
        const int d = dirIndex(nx - from.x, nz - from.z);
        if (d < 0 || s->edge[d] < 0) return false;
        minimum = std::min(minimum, static_cast<int>(s->slack[d]));
        out = NavNodeId{nx, nz, s->edge[d]};
        return true;
    };

    for (int i = 1; i <= steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const int cx = static_cast<int>(std::floor(a.x + dx * t));
        const int cz = static_cast<int>(std::floor(a.z + dz * t));
        if (cx == cur.x && cz == cur.z) continue;
        const int ddx = cx - cur.x, ddz = cz - cur.z;
        if (std::abs(ddx) > 1 || std::abs(ddz) > 1) return -1;
        NavNodeId next;
        if (ddx != 0 && ddz != 0) {
            // Match hasClearWalkCore's conservative corner rule: both
            // orthogonal routes must exist. Account for every edge because a
            // tight edge on either route constrains the physical line.
            NavNodeId midA, midB, viaA, viaB;
            if (!cross(cur, cx, cur.z, midA) || !cross(midA, cx, cz, viaA) ||
                !cross(cur, cur.x, cz, midB) || !cross(midB, cx, cz, viaB))
                return -1;
            next = viaA;
        } else {
            if (!cross(cur, cx, cz, next)) return -1;
        }
        cur = next;
    }
    return cur == end ? minimum : -1;
}

std::vector<glm::vec3> NavGraph::smoothWaypoints(const std::vector<glm::vec3>& raw,
                                                 const NavAgentProfile& agent) const {
    if (raw.size() <= 2) return raw;
    std::shared_lock lock(m_mutex);

    std::vector<glm::vec3> out;
    out.push_back(raw.front());
    size_t anchor = 0;
    // Greedily extend the segment from `anchor` as far as the line stays walkable; when it
    // would break, commit the previous point and restart the segment there.
    for (size_t i = 2; i < raw.size(); ++i) {
        if (!hasClearWalkCore(raw[anchor], raw[i], agent)) {
            out.push_back(raw[i - 1]);
            anchor = i - 1;
        }
    }
    out.push_back(raw.back());
    return out;
}

float NavGraph::arrivalRadiusAt(const glm::vec3& worldPos) const {
    std::shared_lock lock(m_mutex);
    if (!microMode()) return kArriveLoose;
    const NavSurface* s = surface(surfaceAt(worldPos));
    if (!s) return kArriveLoose;
    return s->tightCell() ? kArriveTight : kArriveLoose;
}

std::vector<float> NavGraph::arrivalRadii(const std::vector<glm::vec3>& waypoints) const {
    std::shared_lock lock(m_mutex);
    std::vector<float> out;
    out.reserve(waypoints.size());
    for (size_t i = 0; i < waypoints.size(); ++i) {
        bool tight = false;
        if (microMode()) {
            if (const NavSurface* s = surface(surfaceAt(waypoints[i])))
                tight = s->tightCell();
            // G-79 follow-up, measured on the Endar Spire transition: a
            // smoothed line can start in an open cell and encounter a zero-
            // slack corridor later. Advancing this waypoint loosely starts the
            // real body off the exact line that hasClearWalk proved, while a
            // replan succeeds only because its start-cell centre realigns it.
            if (!tight && i + 1 < waypoints.size()) {
                const int slack = minimumSlackOnSegmentCore(waypoints[i], waypoints[i + 1]);
                tight = slack >= 0 && slack < 4;
            }
        }
        out.push_back(tight ? kArriveTight : kArriveLoose);
    }
    return out;
}

size_t NavGraph::surfaceCount() const {
    std::shared_lock lock(m_mutex);
    size_t n = 0;
    for (const auto& [key, col] : m_columns) n += col.size();
    return n;
}

} // namespace Core
} // namespace Phyxel
