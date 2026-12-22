#include "core/NpcMoveOrders.h"

#include "core/EntityRegistry.h"
#include "core/NPCManager.h"
#include "scene/NPCEntity.h"
#include "scene/behaviors/PatrolBehavior.h"

#include <algorithm>

namespace Phyxel {
namespace Core {
using nlohmann::json;

namespace {
std::string stripNpcPrefix(std::string n) {
    if (n.rfind("npc_", 0) == 0) n = n.substr(4);
    return n;
}
bool fail(std::string* error, const std::string& msg) {
    if (error) *error = "walk_npc_to: " + msg;
    return false;
}
}  // namespace

bool NpcMoveOrders::start(const json& a, NPCManager* npcs, EntityRegistry* registry, std::string* error) {
    if (!npcs) return fail(error, "no NPC manager");
    const std::string name = stripNpcPrefix(a.value("npc", a.value("name", std::string())));
    if (name.empty()) return fail(error, "needs \"npc\"");
    Scene::NPCEntity* npc = npcs->getNPC(name);
    if (!npc) return fail(error, "no NPC '" + name + "'");

    auto o = std::make_unique<Order>();
    o->npc = name;
    o->id = a.value("id", name);
    const bool hasPoint = a.contains("to"), hasEntity = a.contains("entity");
    if (hasPoint == hasEntity) return fail(error, "give exactly one of \"to\" {x,y,z} or \"entity\"");
    if (hasPoint && a["to"].is_string()) {
        // "start": where the NPC was spawned (its authored game.json position) - return-to-mark choreography.
        if (a["to"].get<std::string>() != "start") return fail(error, "\"to\" must be {x, y, z} or \"start\"");
        o->point = npc->getSpawnPosition();
    } else if (hasPoint) {
        const json& t = a["to"];
        if (!t.is_object() || !t.contains("x") || !t.contains("y") || !t.contains("z") || !t["x"].is_number() ||
            !t["y"].is_number() || !t["z"].is_number())
            return fail(error, "\"to\" must be {x, y, z} in metres, or \"start\"");
        o->point = {t["x"].get<float>(), t["y"].get<float>(), t["z"].get<float>()};
    } else {
        if (!a["entity"].is_string() || a["entity"].get<std::string>().empty())
            return fail(error, "\"entity\" must be an entity id (\"player\", \"npc_<name>\", ...)");
        o->entity = a["entity"].get<std::string>();
        Scene::Entity* target = registry ? registry->getEntity(o->entity) : nullptr;
        if (!target && o->entity.rfind("npc_", 0) != 0 && npcs->getNPC(o->entity)) {
            o->entity = "npc_" + o->entity;   // a bare NPC name
            target = registry ? registry->getEntity(o->entity) : nullptr;
        }
        if (!target) return fail(error, "no entity '" + a["entity"].get<std::string>() + "'");
        if (target == npc) return fail(error, "an NPC cannot walk to itself");
        o->point = target->getPosition();
    }
    if (a.contains("speed")) {
        const json& s = a["speed"];
        if (s.is_string() && s.get<std::string>() == "walk") o->speed = kWalkSpeed;
        else if (s.is_string() && s.get<std::string>() == "run") o->speed = kRunSpeed;
        else if (s.is_number() && s.get<float>() > 0.0f && s.get<float>() <= 12.0f) o->speed = s.get<float>();
        else return fail(error, "\"speed\" must be \"walk\", \"run\" or metres per second in (0, 12]");
    }
    if (a.contains("radius")) {
        if (!a["radius"].is_number() || a["radius"].get<float>() <= 0.0f || a["radius"].get<float>() > 20.0f)
            return fail(error, "\"radius\" must be metres in (0, 20]");
        o->radius = a["radius"].get<float>();
    }
    if (a.contains("timeout")) {
        if (!a["timeout"].is_number() || a["timeout"].get<float>() <= 0.0f || a["timeout"].get<float>() > 600.0f)
            return fail(error, "\"timeout\" must be seconds in (0, 600]");
        o->timeout = a["timeout"].get<float>();
    }
    const std::string after = a.value("after", std::string("hold"));
    if (after != "hold" && after != "restore") return fail(error, "\"after\" must be \"hold\" or \"restore\"");
    o->restore = after == "restore";
    for (const char* k : {"on_arrive", "on_fail"})
        if (a.contains(k) && !a[k].is_array()) return fail(error, std::string("\"") + k + "\" must be a list of actions");
    o->onArrive = a.value("on_arrive", json::array());
    o->onFail = a.value("on_fail", json::array());

    // A new order for this NPC (or with this id) replaces the old one.
    for (auto it = orders_.begin(); it != orders_.end();)
        if ((*it)->npc == name || (*it)->id == o->id) {
            Order& old = **it;
            const bool own = npc->getBehavior() == static_cast<Scene::NPCBehavior*>(old.walker);
            if (own && old.previous) o->previous = std::move(old.previous);   // keep the ORIGINAL behaviour
            if (emit_) emit_("npc_move_cancelled", {{"id", old.id}, {"npc", old.npc}, {"reason", "replaced by " + o->id}});
            it = orders_.erase(it);
        } else {
            ++it;
        }

    auto walker = std::make_unique<Scene::PatrolBehavior>(std::vector<glm::vec3>{o->point}, o->speed, 0.0f);
    walker->setGoToMode(o->point, o->entity, o->radius);
    if (npcs->getPathfinder()) walker->setPathfinder(npcs->getPathfinder());
    o->walker = walker.get();
    if (!o->previous) o->previous = npc->takeBehavior();
    npc->setBehaviorSuspended(false);
    npc->setBehavior(std::move(walker));
    const glm::vec3 from = npc->getPosition();
    if (emit_)
        emit_("npc_move_started", {{"id", o->id}, {"npc", name}, {"entity", o->entity},
                                   {"goal", {{"x", o->point.x}, {"y", o->point.y}, {"z", o->point.z}}},
                                   {"from", {{"x", from.x}, {"y", from.y}, {"z", from.z}}}, {"speed", o->speed}});
    orders_.push_back(std::move(o));
    return true;
}

void NpcMoveOrders::finish(Order& o, NPCManager* npcs, const std::string& event, const json& extra,
                           const json& actions) {
    if (Scene::NPCEntity* npc = npcs ? npcs->getNPC(o.npc) : nullptr) {
        const bool own = npc->getBehavior() == static_cast<Scene::NPCBehavior*>(o.walker);
        if (own && o.restore && o.previous) npc->setBehavior(std::move(o.previous));
    }
    json data = {{"id", o.id}, {"npc", o.npc}, {"elapsed", o.elapsed}};
    for (auto it = extra.begin(); it != extra.end(); ++it) data[it.key()] = it.value();
    if (emit_) emit_(event, data);
    if (runActions_ && actions.is_array() && !actions.empty()) runActions_(actions, "walk_npc_to:" + o.id);
}

bool NpcMoveOrders::stop(const std::string& idOrNpc, NPCManager* npcs) {
    const std::string key = stripNpcPrefix(idOrNpc);
    for (auto it = orders_.begin(); it != orders_.end(); ++it)
        if ((*it)->id == idOrNpc || (*it)->npc == key) {
            std::unique_ptr<Order> o = std::move(*it);
            orders_.erase(it);
            if (Scene::NPCEntity* npc = npcs ? npcs->getNPC(o->npc) : nullptr) {
                const bool own = npc->getBehavior() == static_cast<Scene::NPCBehavior*>(o->walker);
                if (own) {
                    if (o->restore && o->previous) npc->setBehavior(std::move(o->previous));
                    else o->walker->setGoToMode(npc->getPosition(), std::string(), 0.5f);   // stand here
                }
            }
            if (emit_) emit_("npc_move_cancelled", {{"id", o->id}, {"npc", o->npc}, {"reason", "stopped"}});
            return true;
        }
    return false;
}

void NpcMoveOrders::tick(float dt, NPCManager* npcs) {
    // Finishing runs actions that may start new orders: collect first, act after.
    std::vector<std::unique_ptr<Order>> done;
    std::vector<std::pair<std::string, json>> how;   // event, extra
    for (auto it = orders_.begin(); it != orders_.end();) {
        Order& o = **it;
        o.elapsed += std::max(0.0f, dt);
        Scene::NPCEntity* npc = npcs ? npcs->getNPC(o.npc) : nullptr;
        std::string event;
        json extra = json::object();
        if (!npc) {
            event = "npc_move_failed";
            extra = {{"reason", "the NPC is gone"}};
        } else if (npc->getBehavior() != static_cast<Scene::NPCBehavior*>(o.walker)) {
            event = "npc_move_cancelled";
            extra = {{"reason", "its behaviour was replaced"}};
            o.previous.reset();   // the new behaviour wins; nothing to restore
            o.onFail = json::array();
        } else if (o.walker->goToState() == Scene::PatrolBehavior::GoToState::Arrived) {
            const glm::vec3 p = npc->getPosition();
            event = "npc_arrived";
            extra = {{"position", {{"x", p.x}, {"y", p.y}, {"z", p.z}}}};
        } else if (o.walker->goToState() == Scene::PatrolBehavior::GoToState::Failed) {
            event = "npc_move_failed";
            extra = {{"reason", o.walker->goToFailure()}};
        } else if (npc && o.entity.empty() && [&] {
                       // Blocked: no new closest approach for kBlockedSeconds. Fails at once with where it stopped
                       // instead of walking into the obstruction until the timeout (2026-12-19 EndarSpire2: a
                       // return to the authored start "timed out after 20 s, 1.67 m short").
                       const glm::vec3 p = npc->getPosition(), g = o.walker->goToGoal();
                       const float d = glm::length(glm::vec2(g.x - p.x, g.z - p.z));
                       if (d < o.best - 0.05f) { o.best = d; o.sinceProgress = 0.0f; }
                       else o.sinceProgress += std::max(0.0f, dt);
                       return o.sinceProgress > kBlockedSeconds;
                   }()) {
            const glm::vec3 p = npc->getPosition(), g = o.walker->goToGoal();
            event = "npc_move_failed";
            extra = {{"reason", "blocked: no progress for " + std::to_string(int(kBlockedSeconds)) + " s, " +
                                    std::to_string(glm::length(glm::vec2(g.x - p.x, g.z - p.z))) + " m short"},
                     {"blocked", true},
                     {"position", {{"x", p.x}, {"y", p.y}, {"z", p.z}}},
                     {"goal", {{"x", g.x}, {"y", g.y}, {"z", g.z}}}};
            o.walker->setGoToMode(p, std::string(), 0.5f);   // stop walking
        } else if (o.elapsed > o.timeout) {
            const glm::vec3 p = npc->getPosition(), g = o.walker->goToGoal();
            event = "npc_move_failed";
            extra = {{"reason", "timed out after " + std::to_string(int(o.timeout)) + " s, " +
                                    std::to_string(glm::length(glm::vec2(g.x - p.x, g.z - p.z))) + " m short"}};
            o.walker->setGoToMode(p, std::string(), 0.5f);   // stop walking
        }
        if (event.empty()) { ++it; continue; }
        how.push_back({event, extra});
        done.push_back(std::move(*it));
        it = orders_.erase(it);
    }
    for (size_t i = 0; i < done.size(); ++i) {
        Order& o = *done[i];
        const std::string& event = how[i].first;
        finish(o, npcs, event, how[i].second,
               event == "npc_arrived" ? o.onArrive : (event == "npc_move_failed" ? o.onFail : json::array()));
    }
}

json NpcMoveOrders::status(NPCManager* npcs) const {
    json arr = json::array();
    for (const auto& o : orders_) {
        json e = {{"id", o->id}, {"npc", o->npc}, {"entity", o->entity}, {"speed", o->speed}, {"radius", o->radius},
                  {"timeout", o->timeout}, {"elapsed", o->elapsed}, {"after", o->restore ? "restore" : "hold"}};
        Scene::NPCEntity* npc = npcs ? npcs->getNPC(o->npc) : nullptr;
        if (npc && npc->getBehavior() == static_cast<Scene::NPCBehavior*>(o->walker)) {
            const glm::vec3 p = npc->getPosition(), g = o->walker->goToGoal();
            e["goal"] = {{"x", g.x}, {"y", g.y}, {"z", g.z}};
            e["distance"] = glm::length(glm::vec2(g.x - p.x, g.z - p.z));
        }
        arr.push_back(e);
    }
    return {{"orders", arr}, {"count", arr.size()}};
}

}  // namespace Core
}  // namespace Phyxel
