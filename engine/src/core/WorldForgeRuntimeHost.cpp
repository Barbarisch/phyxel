#include "core/WorldForgeRuntimeHost.h"

#include <algorithm>
#include <map>   // REHEARSAL-DIAG (voxelSum's by_material)

#include <cstdio>

#include "core/voxfound/WorldReads.h"   // rehearsal merge: the voxel sum reads the switched world
#include "core/ChunkManager.h"
#include "core/LocationRegistry.h"
#include "core/PlacedObjectManager.h"
#include "core/WorldForgeLedger.h"
#include "core/WorldForgePlan.h"
#include "core/WorldGenerator.h"
#include "core/WorldStorage.h"
#include "utils/Logger.h"

namespace Phyxel {
namespace Core {

WorldForgeRuntimeHost::WorldForgeRuntimeHost(Parts parts) : m_parts(std::move(parts)) {}

WorldForgeRuntimeHost::~WorldForgeRuntimeHost() { m_lazy.reset(); }

WorldGenerator* WorldForgeRuntimeHost::generator() const {
    if (m_parts.generator) return m_parts.generator();
    return m_parts.chunkManager ? m_parts.chunkManager->getStreamingGenerator() : nullptr;
}

bool WorldForgeRuntimeHost::loadWorldRecords() {
    WorldStorage* ws = m_parts.chunkManager ? m_parts.chunkManager->getWorldStorage() : nullptr;
    if (!ws || !ws->getDb()) return false;
    if (m_parts.placedObjects) {
        m_parts.placedObjects->loadFromDb(ws->getDb());
        m_parts.placedObjects->recomputeAllInteractionPoints();
    }
    if (m_parts.locations && ws->hasMeta("locations")) {
        try {
            m_parts.locations->fromJson(nlohmann::json::parse(ws->getMeta("locations")));
        } catch (const std::exception& e) {
            LOG_WARN("WorldForgeHost", std::string("saved locations unreadable: ") + e.what());
        }
    }
    return true;
}

bool WorldForgeRuntimeHost::saveWorldRecords() {
    WorldStorage* ws = m_parts.chunkManager ? m_parts.chunkManager->getWorldStorage() : nullptr;
    if (!ws || !ws->getDb()) return false;
    bool ok = true;
    if (m_parts.placedObjects) ok = m_parts.placedObjects->saveToDb(ws->getDb()) && ok;
    if (m_parts.locations) ws->setMeta("locations", m_parts.locations->toJson().dump());
    return ok;
}

void WorldForgeRuntimeHost::resetLazy() { m_lazy.reset(); m_lazyGenerator = nullptr; }

nlohmann::json WorldForgeRuntimeHost::setLazy(const nlohmann::json& params) {
    nlohmann::json r = nlohmann::json::object();
    WorldGenerator* g = generator();
    if (!g) { r = {{"error", "no streaming generator - worldforge needs world.streaming"}}; return r; }
    if (params.contains("enabled") && params["enabled"].is_boolean()) {
        if (!params["enabled"].get<bool>()) {
            m_lazy.reset(); m_lazyGenerator = nullptr;
        } else if (!m_lazy) {   // enabled again = the SAME realizer (never replaced mid-job)
            WorldForgeLazyRealizer::Deps d;
            d.host.chunkManager = m_parts.chunkManager;
            d.host.generator = g;
            d.host.placedObjects = m_parts.placedObjects;
            d.host.locations = m_parts.locations;
            d.host.removePointLight = m_parts.removePointLight;   // null = the realizer's loud warning stays
            d.host.settlement = m_parts.extras;
            d.host.settlement.chunkManager = m_parts.chunkManager;
            d.host.settlement.placedObjects = m_parts.placedObjects;
            d.host.settlement.templates = m_parts.templates;
            d.host.settlement.locations = m_parts.locations;
            d.jobs = &m_jobs;
            d.marginU = std::clamp(params.value("margin_u", d.marginU), 0, 96);
            d.sampleStride = std::clamp(params.value("sample_stride", d.sampleStride), 1, 32);
            m_lazy = std::make_unique<WorldForgeLazyRealizer>(std::move(d));
            m_lazyGenerator = g;
            m_lazyParams = params;
            ++m_lazyBuilds;
        }
    }
    r = m_lazy ? m_lazy->status() : nlohmann::json::object();
    r["enabled"] = m_lazy != nullptr;
    r["success"] = true;
    return r;
}

void WorldForgeRuntimeHost::tick() {
    // pm_chain797.txt: a world swap recreates the generator - a realizer built on the old one must not run again.
    // Looked at BEFORE the queue and the realizer: dropped (its job cancelled, its hold released), and made anew on
    // the world's generator with the same settings; no generator now = lazy off.
    if (m_lazy && generator() != m_lazyGenerator) {
        const nlohmann::json again = m_lazyParams;
        LOG_INFO("WorldForgeHost", "the world's generator changed - the lazy realizer is rebuilt on it");
        m_lazy->generatorGone();   // its old generator may already be freed - the destructor must not read through it
        m_lazy.reset(); m_lazyGenerator = nullptr;
        if (generator()) setLazy(again.is_object() ? again : nlohmann::json{{"enabled", true}});
    }
    m_jobs.tick(1);
    if (m_lazy) m_lazy->update();
}

// PORTED (voxfound), rehearsal merge. The box is still given in world CUBES (1 m, inclusive); what is summed is every
// SOLID 1/8 m voxel inside it: hash(kind = 0, the voxel's world coordinates, its material NAME), added order-free.
// The name is resolved once per palette id through the chunk manager's material hook (voxFoundMaterialAt); without
// the hook every name is "" and "material_names" says false (the sum is then positions only).
// Keys: success, sum, voxels, voxel_m, material_names, chunks_present, chunks_missing, min, max.
// GONE: cubes, subcubes, microcubes (no such things in the store). A sum taken here is NOT comparable with one
// taken on the old model.
nlohmann::json WorldForgeRuntimeHost::voxelSum(ChunkManager& cm, const glm::ivec3& mn, const glm::ivec3& mx, const nlohmann::json& diag) {
    // REHEARSAL-DIAG: the optional per-material read and the cell list (see the header)
    const bool diagByMaterial = diag.is_object() && diag.value("by_material", false);
    const bool diagCells = diag.is_object() && diag.contains("cells") && diag["cells"].is_object();
    const long long diagCellLimit = diagCells ? diag["cells"].value("limit", 0LL) : 0LL;
    const std::string diagCellMaterial = diagCells ? diag["cells"].value("material", std::string()) : std::string();
    std::string diagName[256]; long long diagCount[256] = {}; uint64_t diagSum[256] = {};
    nlohmann::json diagCellList = nlohmann::json::array(); long long diagCellsMatched = 0;
    const auto mix = [](uint64_t h) { h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 27; h *= 0x94d049bb133111ebULL; h ^= h >> 31; return h; };
    const auto strH = [](const std::string& s2) { uint64_t h = 0xcbf29ce484222325ULL; for (unsigned char c : s2) { h ^= c; h *= 0x100000001b3ULL; } return h; };
    const auto fd = [](int v) { return v >= 0 ? v / 32 : -((-v + 31) / 32); };
    const VoxFound::WorldReads* reads = cm.voxFoundReads();
    const bool named = cm.hasVoxFoundMaterialAt();
    uint64_t nameHash[256]; bool nameKnown[256] = {};
    const uint64_t kind0 = mix(0x9e3779b97f4a7c15ULL);
    uint64_t sum = 0; long long voxels = 0; int present = 0, missing = 0;
    for (int cx = fd(mn.x); cx <= fd(mx.x); ++cx) for (int cy = fd(mn.y); cy <= fd(mx.y); ++cy) for (int cz = fd(mn.z); cz <= fd(mx.z); ++cz) {
        if (!reads || !reads->hasChunk(glm::ivec3(cx, cy, cz))) { ++missing; continue; }
        ++present;
        const glm::ivec3 lo = glm::max(mn, glm::ivec3(cx, cy, cz) * 32), hi = glm::min(mx, glm::ivec3(cx, cy, cz) * 32 + 31);
        for (int x = lo.x; x <= hi.x; ++x) for (int y = lo.y; y <= hi.y; ++y) for (int z = lo.z; z <= hi.z; ++z) {
            const glm::ivec3 cube(x, y, z);
            if (reads->typeAt(cube) == VoxelLocation::EMPTY) continue;
            for (int k = 0; k < 512; ++k) {
                const glm::ivec3 v = cube * 8 + glm::ivec3(k >> 6, (k >> 3) & 7, k & 7);
                const uint8_t m = reads->voxel(v);
                if (!m) continue;
                if (!nameKnown[m]) { diagName[m] = named ? cm.voxFoundMaterialAt(v) : std::string(); nameHash[m] = strH(diagName[m]); nameKnown[m] = true; }
                uint64_t h = kind0;
                for (const int c : {v.x, v.y, v.z}) h = mix(h ^ static_cast<uint64_t>(static_cast<int64_t>(c)));
                sum += mix(h ^ nameHash[m]);
                ++voxels;
                if (diagByMaterial) { ++diagCount[m]; diagSum[m] += mix(h ^ nameHash[m]); }   // REHEARSAL-DIAG
                if (diagCells && (diagCellMaterial.empty() || diagCellMaterial == diagName[m])) {   // REHEARSAL-DIAG
                    if (diagCellsMatched++ < diagCellLimit) diagCellList.push_back({v.x, v.y, v.z, diagName[m]});
                }
            }
        }
    }
    char hex[24]; std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(sum));
    nlohmann::json reply = {{"success", true}, {"sum", std::string(hex)}, {"voxels", voxels}, {"voxel_m", 0.125}, {"material_names", named},
            {"chunks_present", present}, {"chunks_missing", missing},
            {"min", {mn.x, mn.y, mn.z}}, {"max", {mx.x, mx.y, mx.z}}};
    if (diagByMaterial) {   // REHEARSAL-DIAG: two palette ids of one name are added together
        std::map<std::string, std::pair<long long, uint64_t>> byName;
        for (int m = 1; m < 256; ++m) if (diagCount[m]) { auto& e = byName[diagName[m]]; e.first += diagCount[m]; e.second += diagSum[m]; }
        nlohmann::json bm = nlohmann::json::object();
        for (const auto& kv : byName) {
            char mh[24]; std::snprintf(mh, sizeof(mh), "%016llx", static_cast<unsigned long long>(kv.second.second));
            bm[kv.first] = {{"count", kv.second.first}, {"sum", std::string(mh)}};
        }
        reply["by_material"] = bm;
    }
    if (diagCells) { reply["cells"] = diagCellList; reply["cells_matched"] = diagCellsMatched; }   // REHEARSAL-DIAG
    return reply;
}

bool WorldForgeRuntimeHost::handle(const std::string& action, const nlohmann::json& params, nlohmann::json& r) {
    if (action == "worldforge_lazy") { r = setLazy(params); return true; }
    if (action == "worldforge_voxel_sum") {
        if (!m_parts.chunkManager) { r = {{"error", "no chunk manager"}}; return true; }
        const auto v3 = [&](const char* k, glm::ivec3& out) {
            if (!params.contains(k) || !params[k].is_array() || params[k].size() != 3) return false;
            out = glm::ivec3(params[k][0].get<int>(), params[k][1].get<int>(), params[k][2].get<int>()); return true;
        };
        glm::ivec3 mn, mx;
        if (!v3("min", mn) || !v3("max", mx)) { r = {{"error", "min and max are [x, y, z]"}}; return true; }
        r = voxelSum(*m_parts.chunkManager, mn, mx, params);   // REHEARSAL-DIAG: params carries the optional diag keys
        return true;
    }
    if (action == "list_placed_objects") {
        if (!m_parts.placedObjects) { r = {{"error", "PlacedObjectManager not available"}}; return true; }
        const auto objects = m_parts.placedObjects->list();
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& obj : objects) arr.push_back(obj.toJson());
        r = {{"objects", arr}, {"count", objects.size()}};
        return true;
    }
    if (action == "worldforge_status" || action == "worldforge_focus") {
        WorldGenerator* g = generator();
        ChunkManager* cm = m_parts.chunkManager;
        if (!g || !cm) { r = {{"error", "no streaming generator - worldforge needs world.streaming"}}; return true; }
        if (action == "worldforge_status") {
            const WorldForgePlan* p = g->worldForge();
            r = {{"success", true},
                 {"enabled", g->worldForgeParams().enabled},
                 {"applied", p != nullptr},
                 {"plan_hash", p ? std::to_string(p->planHash()) : ""},
                 {"sites", p ? static_cast<int>(p->sites().size()) : 0},
                 {"roads", p ? static_cast<int>(p->roads().size()) : 0}};
            if (p) r["site_list"] = p->toJson().value("sites", nlohmann::json::array());
            if (p) r["params"] = p->params().toJson();
            if (WorldStorage* storage = cm->getWorldStorage())
                if (storage->hasMeta("worldforge_ledger"))
                    r["ledger"] = nlohmann::json::parse(WorldForgeLedger::fromJson(storage->getMeta("worldforge_ledger")).toJson());
            return true;
        }
        if (!params.contains("x") || !params.contains("z")) {
            const bool released = cm->clearStreamingFocusOverride("worldforge_focus");
            r = {{"success", true}, {"focused", false}, {"released", released}, {"holder", cm->streamingFocusHolder()}};
            return true;
        }
        const int x = params["x"].get<int>();
        const int z = params["z"].get<int>();
        const int sy = g->sampleSurface(x, z).surfaceY;
        if (!cm->setStreamingFocusOverride(glm::vec3(static_cast<float>(x), static_cast<float>(sy), static_cast<float>(z)), "worldforge_focus")) {
            r = {{"success", false}, {"focused", false}, {"error", "streaming focus is held by another user"}, {"holder", cm->streamingFocusHolder()}};
            return true;
        }
        r = {{"success", true}, {"focused", true}, {"x", x}, {"z", z}, {"surface_y", sy}, {"holder", "worldforge_focus"}};
        return true;
    }
    return false;
}

}  // namespace Core
}  // namespace Phyxel
