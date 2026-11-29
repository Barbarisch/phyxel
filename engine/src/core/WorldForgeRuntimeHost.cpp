#include "core/WorldForgeRuntimeHost.h"

#include <algorithm>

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

void WorldForgeRuntimeHost::resetLazy() { m_lazy.reset(); }

nlohmann::json WorldForgeRuntimeHost::setLazy(const nlohmann::json& params) {
    nlohmann::json r = nlohmann::json::object();
    WorldGenerator* g = generator();
    if (!g) { r = {{"error", "no streaming generator - worldforge needs world.streaming"}}; return r; }
    if (params.contains("enabled") && params["enabled"].is_boolean()) {
        if (!params["enabled"].get<bool>()) {
            m_lazy.reset();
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
        }
    }
    r = m_lazy ? m_lazy->status() : nlohmann::json::object();
    r["enabled"] = m_lazy != nullptr;
    r["success"] = true;
    return r;
}

void WorldForgeRuntimeHost::tick() {
    m_jobs.tick(1);
    if (m_lazy) m_lazy->update();
}

bool WorldForgeRuntimeHost::handle(const std::string& action, const nlohmann::json& params, nlohmann::json& r) {
    if (action == "worldforge_lazy") { r = setLazy(params); return true; }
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
