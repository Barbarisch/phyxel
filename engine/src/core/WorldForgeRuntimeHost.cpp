#include "core/WorldForgeRuntimeHost.h"

#include <algorithm>

#include <cstdio>

#include "core/Chunk.h"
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

nlohmann::json WorldForgeRuntimeHost::voxelSum(ChunkManager& cm, const glm::ivec3& mn, const glm::ivec3& mx) {
    const auto mix = [](uint64_t h) { h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 27; h *= 0x94d049bb133111ebULL; h ^= h >> 31; return h; };
    const auto strH = [](const std::string& s2) { uint64_t h = 0xcbf29ce484222325ULL; for (unsigned char c : s2) { h ^= c; h *= 0x100000001b3ULL; } return h; };
    const auto vox = [&](int kind, const glm::ivec3& cube, const glm::ivec3& sub, const glm::ivec3& mic, const std::string& mat) {
        uint64_t h = mix(static_cast<uint64_t>(kind) + 0x9e3779b97f4a7c15ULL);
        for (const int v : {cube.x, cube.y, cube.z, sub.x, sub.y, sub.z, mic.x, mic.y, mic.z}) h = mix(h ^ static_cast<uint64_t>(static_cast<int64_t>(v)));
        return mix(h ^ strH(mat));
    };
    const auto inBox = [&](const glm::ivec3& p) { return p.x >= mn.x && p.x <= mx.x && p.y >= mn.y && p.y <= mx.y && p.z >= mn.z && p.z <= mx.z; };
    const auto fd = [](int v) { return v >= 0 ? v / 32 : -((-v + 31) / 32); };
    uint64_t sum = 0; long long cubes = 0, subs = 0, micros = 0; int present = 0, missing = 0;
    for (int cx = fd(mn.x); cx <= fd(mx.x); ++cx) for (int cy = fd(mn.y); cy <= fd(mx.y); ++cy) for (int cz = fd(mn.z); cz <= fd(mx.z); ++cz) {
        Chunk* ch = cm.getChunkAtCoord(glm::ivec3(cx, cy, cz));
        if (!ch) { ++missing; continue; }
        ++present;
        const glm::ivec3 o = ch->getWorldOrigin();
        for (int x = 0; x < 32; ++x) for (int y = 0; y < 32; ++y) for (int z = 0; z < 32; ++z) {
            const glm::ivec3 wp = o + glm::ivec3(x, y, z);
            if (!inBox(wp)) continue;
            if (const Cube* cb = ch->getCubeAt(glm::ivec3(x, y, z))) { sum += vox(0, wp, {0, 0, 0}, {0, 0, 0}, cb->getMaterialName()); ++cubes; }
        }
        for (const auto& sp : ch->getStaticSubcubes())
            if (sp && inBox(sp->getPosition())) { sum += vox(1, sp->getPosition(), sp->getLocalPosition(), {0, 0, 0}, sp->getMaterialName()); ++subs; }
        for (const auto& mp : ch->getStaticMicrocubes())
            if (mp && inBox(mp->getParentCubePosition())) { sum += vox(2, mp->getParentCubePosition(), mp->getSubcubeLocalPosition(), mp->getMicrocubeLocalPosition(), mp->getMaterialName()); ++micros; }
    }
    char hex[24]; std::snprintf(hex, sizeof(hex), "%016llx", static_cast<unsigned long long>(sum));
    return {{"success", true}, {"sum", std::string(hex)}, {"cubes", cubes}, {"subcubes", subs}, {"microcubes", micros},
            {"chunks_present", present}, {"chunks_missing", missing},
            {"min", {mn.x, mn.y, mn.z}}, {"max", {mx.x, mx.y, mx.z}}};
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
        r = voxelSum(*m_parts.chunkManager, mn, mx);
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
