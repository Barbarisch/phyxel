#include "graphics/TreeLodMeshRegistry.h"

#include "graphics/TreeSpeciesTable.h"
#include "graphics/FarFloraBuckets.h"
#include "core/voxfound/FloraForge.h"
#include "core/voxfound/FloraModel.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/PlacedObjectManager.h"   // full InteractionPointDef for VoxelTemplate's vector
#include "core/VoxelTemplate.h"
#include "utils/Logger.h"

#include <algorithm>
#include <chrono>
#include <map>
#include <set>
#include <unordered_map>
#include <unordered_set>

namespace Phyxel {
namespace Graphics {

namespace {
inline uint64_t key3(const glm::ivec3& p) {
    constexpr int kOff = 1 << 20;
    return (uint64_t(uint32_t(p.x + kOff)) << 42) |
           (uint64_t(uint32_t(p.y + kOff)) << 21) |
            uint64_t(uint32_t(p.z + kOff));
}
// ---- Merged meshing (PerfProgram 17.2 step 3) ---------------------------------------------------
// Faces: 0=+Z 1=-Z 2=+X 3=-X 4=+Y 5=-Y (FarVertex faceID). Per face: the normal axis and the two
// in-plane axes, in the order the rectangle is scanned (u fast, v slow).
constexpr int kNormalAxis[6] = {2, 2, 0, 0, 1, 1};
constexpr int kUAxis[6]      = {0, 0, 2, 2, 0, 0};
constexpr int kVAxis[6]      = {1, 1, 1, 1, 2, 2};

// The unmerged builder's corner order per face, on an integer lattice box (lo, hi). Reusing it keeps
// every merged face's winding identical to the per-cell quads it replaces.
void faceCorners(int f, const glm::ivec3& lo, const glm::ivec3& hi, glm::ivec3 out[4]) {
    switch (f) {
        case 0: out[0] = {hi.x, lo.y, hi.z}; out[1] = {hi.x, hi.y, hi.z}; out[2] = {lo.x, hi.y, hi.z}; out[3] = {lo.x, lo.y, hi.z}; break;
        case 1: out[0] = {lo.x, lo.y, lo.z}; out[1] = {lo.x, hi.y, lo.z}; out[2] = {hi.x, hi.y, lo.z}; out[3] = {hi.x, lo.y, lo.z}; break;
        case 2: out[0] = {hi.x, lo.y, lo.z}; out[1] = {hi.x, hi.y, lo.z}; out[2] = {hi.x, hi.y, hi.z}; out[3] = {hi.x, lo.y, hi.z}; break;
        case 3: out[0] = {lo.x, lo.y, hi.z}; out[1] = {lo.x, hi.y, hi.z}; out[2] = {lo.x, hi.y, lo.z}; out[3] = {lo.x, lo.y, lo.z}; break;
        case 4: out[0] = {lo.x, hi.y, lo.z}; out[1] = {lo.x, hi.y, hi.z}; out[2] = {hi.x, hi.y, hi.z}; out[3] = {hi.x, hi.y, lo.z}; break;
        default: out[0] = {lo.x, lo.y, lo.z}; out[1] = {hi.x, lo.y, lo.z}; out[2] = {hi.x, lo.y, hi.z}; out[3] = {lo.x, lo.y, hi.z}; break;
    }
}

// Key of the axis-aligned lattice LINE through p along `axis` (the two other coordinates + axis).
inline uint64_t lineKey(int axis, const glm::ivec3& p) {
    constexpr int kOff = 1 << 20;
    const int a = (axis == 0) ? p.y : p.x;
    const int b = (axis == 2) ? p.y : p.z;
    return (uint64_t(axis) << 62) | (uint64_t(uint32_t(a + kOff)) << 21) | uint64_t(uint32_t(b + kOff));
}

struct MergeRect {
    int face;
    glm::ivec3 lo, hi;   // lattice box whose `face` side is the rectangle
    uint16_t tex;
};
} // namespace

// Greedy merge per (face, plane) in a fixed scan order (v slow, u fast), then -- when asked -- split
// every rectangle edge at each other rectangle's corner lying strictly inside it and fan the
// rectangle from its centre. Pure function of the cell set: identical for any caller / thread.
static TreeLodMeshRegistry::CpuMesh buildMergedLevelMesh(
    const Core::TemplateLodChain::Level& level, const FarMaterialResolver& resolveTex,
    const glm::vec3& anchor, bool splitTJunctions) {
    TreeLodMeshRegistry::CpuMesh mesh;
    std::unordered_set<uint64_t> occ;
    occ.reserve(level.cells.size() * 2);
    for (const auto& c : level.cells) occ.insert(key3(c.pos));
    static const glm::ivec3 kDir[6] = {{0,0,1},{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}};

    // 1. Exposed faces, grouped by (face, plane); ordered containers keep the scan deterministic.
    std::map<std::pair<int, int>, std::map<std::pair<int, int>, uint16_t>> groups;
    for (const auto& c : level.cells) {
        const uint16_t tex = resolveTex(c.material, 0);
        for (int f = 0; f < 6; ++f) {
            if (occ.count(key3(c.pos + kDir[f]))) continue;
            const int n = kNormalAxis[f];
            const int plane = c.pos[n] + ((f % 2 == 0) ? 1 : 0);
            groups[{f, plane}][{c.pos[kVAxis[f]], c.pos[kUAxis[f]]}] = tex;
        }
    }

    // 2. Greedy rectangles of equal texture.
    std::vector<MergeRect> rects;
    for (auto& [fk, cellsInPlane] : groups) {
        const int f = fk.first, plane = fk.second;
        const int n = kNormalAxis[f], ua = kUAxis[f], va = kVAxis[f];
        std::set<std::pair<int, int>> used;
        for (const auto& [vu, tex] : cellsInPlane) {
            if (used.count(vu)) continue;
            const int v0 = vu.first, u0 = vu.second;
            auto same = [&](int v, int u) {
                auto it = cellsInPlane.find({v, u});
                return it != cellsInPlane.end() && it->second == tex && !used.count({v, u});
            };
            int u1 = u0 + 1;
            while (same(v0, u1)) ++u1;
            int v1 = v0 + 1;
            for (;;) {
                bool rowOk = true;
                for (int u = u0; u < u1 && rowOk; ++u) rowOk = same(v1, u);
                if (!rowOk) break;
                ++v1;
            }
            for (int v = v0; v < v1; ++v)
                for (int u = u0; u < u1; ++u) used.insert({v, u});
            MergeRect r;
            r.face = f;
            r.tex = tex;
            r.lo[ua] = u0; r.hi[ua] = u1;
            r.lo[va] = v0; r.hi[va] = v1;
            if (f % 2 == 0) { r.hi[n] = plane; r.lo[n] = plane - 1; }
            else            { r.lo[n] = plane; r.hi[n] = plane + 1; }
            rects.push_back(r);
        }
    }

    // 3. Line index of every rectangle corner (each lattice point lies on 3 axis lines).
    std::unordered_map<uint64_t, std::vector<int>> lines;
    if (splitTJunctions) {
        for (const auto& r : rects) {
            glm::ivec3 cs[4];
            faceCorners(r.face, r.lo, r.hi, cs);
            for (const auto& p : cs)
                for (int axis = 0; axis < 3; ++axis) lines[lineKey(axis, p)].push_back(p[axis]);
        }
        for (auto& [k, v] : lines) {
            std::sort(v.begin(), v.end());
            v.erase(std::unique(v.begin(), v.end()), v.end());
        }
    }

    // 4. Emit.
    const float s = float(level.cellSizeMicros) / 9.0f;
    auto toWorld = [&](const glm::vec3& p) { return p * s + anchor; };
    std::vector<glm::ivec3> loop;
    for (const auto& r : rects) {
        glm::ivec3 cs[4];
        faceCorners(r.face, r.lo, r.hi, cs);
        loop.clear();
        for (int i = 0; i < 4; ++i) {
            const glm::ivec3 a = cs[i], b = cs[(i + 1) % 4];
            loop.push_back(a);
            if (!splitTJunctions) continue;
            int axis = 0;
            while (axis < 3 && a[axis] == b[axis]) ++axis;
            const auto it = lines.find(lineKey(axis, a));
            if (it == lines.end()) continue;
            const int lo = std::min(a[axis], b[axis]), hi = std::max(a[axis], b[axis]);
            const auto& vals = it->second;
            auto first = std::upper_bound(vals.begin(), vals.end(), lo);
            auto last  = std::lower_bound(vals.begin(), vals.end(), hi);
            std::vector<int> between(first, last);
            if (a[axis] > b[axis]) std::reverse(between.begin(), between.end());
            for (int t : between) {
                glm::ivec3 q = a;
                q[axis] = t;
                loop.push_back(q);
            }
        }
        const uint32_t packed = packFarVertex(r.tex, uint32_t(r.face));
        const uint32_t base = uint32_t(mesh.vertices.size());
        if (loop.size() == 4) {   // nothing to split: the same two triangles as a cell quad
            for (const auto& p : loop) mesh.vertices.push_back({toWorld(glm::vec3(p)), packed});
            mesh.indices.insert(mesh.indices.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
            continue;
        }
        // Centre fan: the boundary keeps every split vertex, so neighbours share exact edges.
        const glm::vec3 centre = (glm::vec3(cs[0]) + glm::vec3(cs[2])) * 0.5f;
        mesh.vertices.push_back({toWorld(centre), packed});
        for (const auto& p : loop) mesh.vertices.push_back({toWorld(glm::vec3(p)), packed});
        const uint32_t nLoop = uint32_t(loop.size());
        for (uint32_t i = 0; i < nLoop; ++i)
            mesh.indices.insert(mesh.indices.end(), {base, base + 1 + i, base + 1 + (i + 1) % nLoop});
    }
    return mesh;
}

glm::vec3 TreeLodMeshRegistry::stampAnchorFor(const VoxelTemplate& t) {
    // Mirror of decorateChunk's centering (base = worldPos - maxExtent/2, integer halves —
    // same rule as ObjectTemplateManager::templateFootprintRadius) shifted by the instance's
    // column-center placement (+0.5). Using anything else — e.g. centering each level's own
    // cell bbox — puts the LOD mesh half a footprint off the stamped tree.
    glm::ivec3 mx(0);
    for (const auto& c : t.cubes)      mx = glm::max(mx, c.relativePos);
    for (const auto& s : t.subcubes)   mx = glm::max(mx, s.parentRelativePos);
    for (const auto& m : t.microcubes) mx = glm::max(mx, m.parentRelativePos);
    return glm::vec3(-float(mx.x / 2) - 0.5f, 0.0f, -float(mx.z / 2) - 0.5f);
}

TreeLodMeshRegistry::CpuMesh TreeLodMeshRegistry::buildLevelMesh(
    const Core::TemplateLodChain::Level& level, const FarMaterialResolver& resolveTex,
    const glm::vec3& anchor, const MeshOptions& options) {
    CpuMesh mesh;
    if (level.cells.empty() || level.cellSizeMicros <= 0) return mesh;
    if (options.merge) return buildMergedLevelMesh(level, resolveTex, anchor, options.splitTJunctions);

    std::unordered_set<uint64_t> occ;
    occ.reserve(level.cells.size() * 2);
    for (const auto& c : level.cells) occ.insert(key3(c.pos));

    const float s = float(level.cellSizeMicros) / 9.0f;   // cell edge, world units

    // Face tables matching FarVertex faceID: 0=+Z 1=-Z 2=+X 3=-X 4=+Y 5=-Y.
    static const glm::ivec3 kDir[6] = {{0,0,1},{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}};

    auto emitQuad = [&](const glm::vec3& v0, const glm::vec3& v1, const glm::vec3& v2,
                        const glm::vec3& v3, uint32_t faceID, uint16_t tex) {
        const uint32_t base = uint32_t(mesh.vertices.size());
        const uint32_t packed = packFarVertex(tex, faceID);
        mesh.vertices.push_back({v0, packed});
        mesh.vertices.push_back({v1, packed});
        mesh.vertices.push_back({v2, packed});
        mesh.vertices.push_back({v3, packed});
        mesh.indices.insert(mesh.indices.end(),
                            {base, base + 1, base + 2, base, base + 2, base + 3});
    };

    for (const auto& c : level.cells) {
        const uint16_t tex = resolveTex(c.material, 0);
        const glm::vec3 lo = glm::vec3(c.pos) * s + anchor;
        const glm::vec3 hi = lo + glm::vec3(s);
        for (int f = 0; f < 6; ++f) {
            if (occ.count(key3(c.pos + kDir[f]))) continue;   // interior face — culled
            switch (f) {
                case 0: emitQuad({hi.x, lo.y, hi.z}, {hi.x, hi.y, hi.z}, {lo.x, hi.y, hi.z}, {lo.x, lo.y, hi.z}, 0, tex); break;
                case 1: emitQuad({lo.x, lo.y, lo.z}, {lo.x, hi.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, lo.y, lo.z}, 1, tex); break;
                case 2: emitQuad({hi.x, lo.y, lo.z}, {hi.x, hi.y, lo.z}, {hi.x, hi.y, hi.z}, {hi.x, lo.y, hi.z}, 2, tex); break;
                case 3: emitQuad({lo.x, lo.y, hi.z}, {lo.x, hi.y, hi.z}, {lo.x, hi.y, lo.z}, {lo.x, lo.y, lo.z}, 3, tex); break;
                case 4: emitQuad({lo.x, hi.y, lo.z}, {lo.x, hi.y, hi.z}, {hi.x, hi.y, hi.z}, {hi.x, hi.y, lo.z}, 4, tex); break;
                case 5: emitQuad({lo.x, lo.y, lo.z}, {hi.x, lo.y, lo.z}, {hi.x, lo.y, hi.z}, {lo.x, lo.y, hi.z}, 5, tex); break;
            }
        }
    }
    return mesh;
}

TreeLodMeshRegistry::TreeLodMeshRegistry(VkDevice device, VkPhysicalDevice physicalDevice)
    : m_device(device), m_physicalDevice(physicalDevice) {}

TreeLodMeshRegistry::~TreeLodMeshRegistry() { cleanup(); }

void TreeLodMeshRegistry::stopBuilder() {
    if (!m_builder.joinable()) return;
    m_stop = true;
    m_queueCv.notify_all();
    m_builder.join();
}

void TreeLodMeshRegistry::cleanup() {
    stopBuilder();
    if (m_device == VK_NULL_HANDLE) return;
    for (auto& [id, sm] : m_species) {
        for (auto& l : sm.levels) {
            if (l.vertexBuffer != VK_NULL_HANDLE) vkDestroyBuffer(m_device, l.vertexBuffer, nullptr);
            if (l.vertexMemory != VK_NULL_HANDLE) vkFreeMemory(m_device, l.vertexMemory, nullptr);
            if (l.indexBuffer  != VK_NULL_HANDLE) vkDestroyBuffer(m_device, l.indexBuffer, nullptr);
            if (l.indexMemory  != VK_NULL_HANDLE) vkFreeMemory(m_device, l.indexMemory, nullptr);
            l = GpuLevel{};
        }
    }
    m_species.clear();
}

const TreeLodMeshRegistry::GpuLevel* TreeLodMeshRegistry::level(int speciesId, int bucket, int levelIdx) {
    if (levelIdx < 0 || levelIdx >= Core::TemplateLodChain::kLevelCount) return nullptr;
    if (bucket < 0 || bucket > kFloraFarBuckets || speciesId < 0 || speciesId > 0xFF) return nullptr;
    speciesId |= bucket << 8;   // 2d.2: the mesh key is (species, bucket); the builder decodes it
    auto it = m_species.find(speciesId);
    if (it == m_species.end()) {
        // Not built: queue for the background builder (once) and let cards cover meanwhile.
        if (ready() && !m_queued.count(speciesId)) {
            m_queued.insert(speciesId);
            if (!m_builder.joinable()) {
                m_stop = false;
                m_builder = std::thread([this] { builderLoop(); });
            }
            {
                std::lock_guard<std::mutex> lock(m_queueMutex);
                m_buildQueue.push_back(speciesId);
            }
            m_queueCv.notify_one();
        }
        return nullptr;
    }
    const GpuLevel& l = it->second.levels[size_t(levelIdx)];
    return (l.vertexBuffer != VK_NULL_HANDLE && l.indexCount > 0) ? &l : nullptr;
}

std::array<TreeLodMeshRegistry::CpuMesh, Core::TemplateLodChain::kLevelCount> TreeLodMeshRegistry::buildFloraBucketMeshes(
    const Core::VoxFound::FloraSpecies& s, int bucket, const FarMaterialResolver& resolveTex) {
    using namespace Core::VoxFound;
    std::array<CpuMesh, Core::TemplateLodChain::kLevelCount> out;
    const FloraFarBucketRef ref = floraFarBucketRef(s, bucket);
    const double H = floraFarHeight(s, ref.age, ref.decayStage), R = crownRadiusAt(s, ref.age);   // as the instance
    if (H <= 0 || R <= 0) return out;
    PlantRequest req;
    req.species = &s;
    req.seed = floraFarBucketSeed(s.id);
    req.age = ref.age;
    req.decayStage = ref.decayStage;
    const ForgedPlant p = floraPlant(req);
    if (!p.cells) return out;
    // resample the 1/8 m cells onto the chain's micro grid (9 per metre): micro m takes the cell holding its centre.
    // Cell c spans [c/8, (c+1)/8) m from the instance origin (the stem voxel column starts at the column centre).
    Core::TemplateLodChain::MicroSoup soup;
    std::unordered_map<std::string, uint16_t> matIds;
    auto matId = [&](const std::string& m) {
        auto it = matIds.find(m);
        if (it != matIds.end()) return it->second;
        const uint16_t id = uint16_t(soup.materials.size());
        soup.materials.push_back(m);
        matIds.emplace(m, id);
        return id;
    };
    const glm::ivec3 mLo = glm::ivec3(glm::floor(glm::vec3(p.origin) * (9.0f / 8.0f))) - 1;
    const glm::ivec3 mHi = glm::ivec3(glm::ceil(glm::vec3(p.origin + p.dim) * (9.0f / 8.0f))) + 1;
    for (int mx = mLo.x; mx < mHi.x; ++mx)
        for (int my = mLo.y; my < mHi.y; ++my)
            for (int mz = mLo.z; mz < mHi.z; ++mz) {
                const glm::ivec3 c(int(std::floor((mx + 0.5) * 8.0 / 9.0)), int(std::floor((my + 0.5) * 8.0 / 9.0)),
                                   int(std::floor((mz + 0.5) * 8.0 / 9.0)));
                const uint8_t m = p.at(c);
                if (!m) continue;
                soup.micros.push_back({glm::ivec3(mx, my, mz) - mLo, matId(p.palette[m])});   // shifted non-negative
            }
    const auto chain = Core::TemplateLodChain::buildFromSoup(soup, Core::TemplateLodChain::treeConfig());
    const glm::vec3 anchor = glm::vec3(mLo) / 9.0f;   // shift back: metres from the instance origin
    const glm::vec3 norm(1.0f / float(R), 1.0f / float(H), 1.0f / float(R));
    for (int li = 0; li < Core::TemplateLodChain::kLevelCount && li < int(chain.size()); ++li) {
        out[size_t(li)] = buildLevelMesh(chain[size_t(li)], resolveTex, anchor);
        for (auto& v : out[size_t(li)].vertices) v.pos *= norm;
    }
    return out;
}

void TreeLodMeshRegistry::builderLoop() {
    for (;;) {
        int speciesId = -1;
        {
            std::unique_lock<std::mutex> lock(m_queueMutex);
            m_queueCv.wait(lock, [this] { return m_stop || !m_buildQueue.empty(); });
            if (m_stop) return;
            speciesId = m_buildQueue.front();
            m_buildQueue.pop_front();
        }

        BuiltSpecies out;
        out.speciesId = speciesId;

        size_t n = 0;
        const TreeSpecies* rows = treeSpeciesTable(n);
        const int bucket = speciesId >> 8;
        const int row = speciesId & 0xFF;
        if (bucket > 0) {
            // 2d.2: a forge-v2 bucket mesh from the plant model. The species table is the process-wide one (the world
            // recipe's snapshot can differ only when tree_growth.json changed after the world was made; the instance's
            // own envelope still sizes every tree -- recorded in docs/TreeSystemPlan.md 2d.2).
            const std::string name = floraSpeciesForFarRow(row);
            const Core::VoxFound::FloraSpecies* sp = Core::VoxFound::FloraSpeciesTable::global().find(name);
            if (sp) {
                const auto t0 = std::chrono::steady_clock::now();
                out.levels = buildFloraBucketMeshes(*sp, bucket, m_resolveTex);
                size_t tris = 0;
                for (const auto& l : out.levels) tris += l.indices.size() / 3;
                LOG_INFO("TreeLodMesh", "Flora '{}' bucket {} far meshes built off-thread: {} tris ({}ms)", name, bucket,
                         tris, int(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count()));
            } else {
                LOG_WARN("TreeLodMesh", "No flora species for far row {} -- its bucket {} trees stay cards", row, bucket);
            }
        } else if (speciesId >= 0 && size_t(speciesId) < n) {
            const VoxelTemplate* tpl = m_provider(rows[speciesId].meshTemplate);
            if (tpl) {
                const auto t0 = std::chrono::steady_clock::now();
                const auto chain = Core::TemplateLodChain::build(*tpl);
                const glm::vec3 anchor = stampAnchorFor(*tpl);
                size_t totalCells = 0, totalTris = 0;
                for (int li = 0; li < Core::TemplateLodChain::kLevelCount &&
                                 li < int(chain.size()); ++li) {
                    out.levels[size_t(li)] =
                        buildLevelMesh(chain[size_t(li)], m_resolveTex, anchor);
                    totalCells += chain[size_t(li)].cells.size();
                    totalTris += out.levels[size_t(li)].indices.size() / 3;
                }
                const double ms = std::chrono::duration<double, std::milli>(
                                      std::chrono::steady_clock::now() - t0).count();
                LOG_INFO("TreeLodMesh", "Species {} ('{}') LOD set built off-thread: {} cells / {} tris ({}ms)",
                         speciesId, rows[speciesId].meshTemplate, totalCells, totalTris, int(ms));
            } else {
                LOG_WARN("TreeLodMesh", "No template '{}' for species {} — its far trees stay cards",
                         rows[speciesId].meshTemplate, speciesId);
            }
        }

        std::lock_guard<std::mutex> lock(m_doneMutex);
        m_done.push_back(std::move(out));
    }
}

bool TreeLodMeshRegistry::uploadLevel(const CpuMesh& cpu, GpuLevel& out) {
    if (cpu.indices.empty()) return false;
    if (!createHostBuffer(cpu.vertices.size() * sizeof(FarVertex),
                          VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, cpu.vertices.data(),
                          out.vertexBuffer, out.vertexMemory) ||
        !createHostBuffer(cpu.indices.size() * sizeof(uint32_t),
                          VK_BUFFER_USAGE_INDEX_BUFFER_BIT, cpu.indices.data(),
                          out.indexBuffer, out.indexMemory)) {
        out = GpuLevel{};
        return false;
    }
    out.indexCount = uint32_t(cpu.indices.size());
    return true;
}

bool TreeLodMeshRegistry::createInstanceBuffer(const FarTreeInstance& inst, VkBuffer& buf,
                                               VkDeviceMemory& mem) {
    return createHostBuffer(sizeof(FarTreeInstance), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                            &inst, buf, mem);
}

void TreeLodMeshRegistry::destroyBuffer(VkBuffer buf, VkDeviceMemory mem) {
    if (m_device == VK_NULL_HANDLE) return;
    if (buf != VK_NULL_HANDLE) vkDestroyBuffer(m_device, buf, nullptr);
    if (mem != VK_NULL_HANDLE) vkFreeMemory(m_device, mem, nullptr);
}

void TreeLodMeshRegistry::tick() {
    // Main thread: finalize at most ONE finished species per frame — uploads are host-visible
    // memcpys of a few hundred KB, but bounding them keeps worst-case frames flat.
    BuiltSpecies built;
    {
        std::lock_guard<std::mutex> lock(m_doneMutex);
        if (m_done.empty()) return;
        built = std::move(m_done.back());
        m_done.pop_back();
    }

    SpeciesMeshes sm;
    sm.built = true;
    for (int li = 0; li < Core::TemplateLodChain::kLevelCount; ++li) {
        const CpuMesh& cpu = built.levels[size_t(li)];
        if (cpu.indices.empty()) continue;
        GpuLevel& gl = sm.levels[size_t(li)];
        if (!createHostBuffer(cpu.vertices.size() * sizeof(FarVertex),
                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, cpu.vertices.data(),
                              gl.vertexBuffer, gl.vertexMemory) ||
            !createHostBuffer(cpu.indices.size() * sizeof(uint32_t),
                              VK_BUFFER_USAGE_INDEX_BUFFER_BIT, cpu.indices.data(),
                              gl.indexBuffer, gl.indexMemory)) {
            LOG_WARN("TreeLodMesh", "GPU alloc failed for species {} level {}",
                     built.speciesId, li);
            gl = GpuLevel{};
            continue;
        }
        gl.indexCount = uint32_t(cpu.indices.size());
    }
    m_species.emplace(built.speciesId, std::move(sm));
}

bool TreeLodMeshRegistry::createHostBuffer(VkDeviceSize size, VkBufferUsageFlags usage,
                                           const void* data, VkBuffer& buffer,
                                           VkDeviceMemory& memory) {
    if (size == 0 || m_device == VK_NULL_HANDLE) return false;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size        = size;
    bufferInfo.usage       = usage;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &buffer) != VK_SUCCESS) return false;

    VkMemoryRequirements memReq;
    vkGetBufferMemoryRequirements(m_device, buffer, &memReq);

    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProps);
    uint32_t typeIndex = UINT32_MAX;
    const VkMemoryPropertyFlags want =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < memProps.memoryTypeCount; ++i) {
        if ((memReq.memoryTypeBits & (1u << i)) &&
            (memProps.memoryTypes[i].propertyFlags & want) == want) {
            typeIndex = i;
            break;
        }
    }
    if (typeIndex == UINT32_MAX) { vkDestroyBuffer(m_device, buffer, nullptr); buffer = VK_NULL_HANDLE; return false; }

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize  = memReq.size;
    allocInfo.memoryTypeIndex = typeIndex;
    if (vkAllocateMemory(m_device, &allocInfo, nullptr, &memory) != VK_SUCCESS) {
        vkDestroyBuffer(m_device, buffer, nullptr);
        buffer = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(m_device, buffer, memory, 0);

    void* mapped = nullptr;
    vkMapMemory(m_device, memory, 0, size, 0, &mapped);
    memcpy(mapped, data, size_t(size));
    vkUnmapMemory(m_device, memory);
    return true;
}

} // namespace Graphics
} // namespace Phyxel
