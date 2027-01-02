#include "core/TriggerSystem.h"
#include "utils/Logger.h"

#include <algorithm>

namespace Phyxel {
namespace Core {

// Half-width of the agent body regions test against (core/AgentProfile.h: 2 microcubes).
static constexpr float kBodyRadius = 2.0f / 9.0f;

using nlohmann::json;

namespace {
float delaySeconds(const json& action) {
    if (!action.is_object() || !action.contains("delay") || !action["delay"].is_number())
        return 0.0f;
    return std::max(0.0f, action["delay"].get<float>());
}
}

void TriggerSystem::executeHostAction(const json& action, const std::string& sourceId) {
    if (delaySeconds(action) > 0.0f) {
        queueAction(action, sourceId);
        return;
    }
    json executable = action;
    if (executable.is_object()) executable.erase("delay");
    if (m_execute) m_execute(executable, sourceId);
}

void TriggerSystem::onEvent(const std::string& type, const json& data) {
    if (m_eventObserver) m_eventObserver(type, data);
    // "interact" at a position: fires the INTERACT-GATED region triggers whose region
    // contains that position (WalkabilityGateAndPlaytestLoop increment 7, Ravenmere
    // G-80: a scene transition must be a deliberate act at a visible site, not a floor
    // plate that anyone milling about steps on).
    if (type == "interact") {
        const glm::vec3 pos(data.value("x", 0.0f), data.value("y", 0.0f), data.value("z", 0.0f));
        for (Trigger& t : m_triggers) {
            if (t.fired && t.once) continue;
            if (t.event != "entity_reached_region" || !t.when.value("interact", false)) continue;
            if (!t.when.contains("region") || !regionContains(t.when["region"], pos, kBodyRadius)) continue;
            LOG_INFO("TriggerSystem", "Trigger '{}' region interacted with at ({}, {}, {})", t.id, pos.x, pos.y, pos.z);
            fire(t);
        }
        return;
    }
    for (Trigger& t : m_triggers) {
        if (t.fired && t.once) continue;
        if (t.event != type) continue;
        // Payload matching: every non-reserved key in "when" must equal the
        // event payload's value — e.g. objective_complete {id:"win"} or
        // dialogue_node_reached {tree:"greta", node:"give_secret"}. Reserved
        // keys configure the condition itself, not the payload.
        bool payloadMatch = true;
        for (auto it = t.when.begin(); it != t.when.end(); ++it) {
            const std::string& key = it.key();
            if (key == "event" || key == "seconds" || key == "entity" || key == "region" ||
                key == "interact" || key == "marker" || key == "marker_offset")
                continue;
            if (!data.contains(key) || data[key] != it.value()) { payloadMatch = false; break; }
        }
        if (!payloadMatch) continue;
        fire(t);
    }
}

void TriggerSystem::update(float dt, const PositionResolver& resolvePos) {
    // Advance actions that were already scheduled before this update. Actions
    // fired by a condition below start their full authored delay on the next
    // update; event actions queued between frames naturally consume this dt.
    if (!m_delayedActions.empty()) {
        const float step = std::max(0.0f, dt);
        std::vector<DelayedAction> waiting;
        waiting.reserve(m_delayedActions.size());
        for (auto& delayed : m_delayedActions) {
            delayed.remaining -= step;
            if (delayed.remaining <= 0.0f)
                m_pendingActions.emplace_back(std::move(delayed.action), std::move(delayed.sourceId));
            else
                waiting.push_back(std::move(delayed));
        }
        m_delayedActions = std::move(waiting);
    }

    for (Trigger& t : m_triggers) {
        if (t.fired && t.once) continue;

        if (t.event == "timer") {
            t.timerElapsed += dt;
            const float seconds = t.when.value("seconds", 0.0f);
            if (seconds > 0.0f && t.timerElapsed >= seconds) {
                fire(t);
                t.timerElapsed = 0.0f; // repeating timers (once=false) restart
            }
        } else if (t.event == "entity_reached_region") {
            if (!resolvePos) continue;
            const std::string entity = t.when.value("entity", "player");
            glm::vec3 pos;
            if (!resolvePos(entity, pos)) { t.wasInside = false; continue; }
            const bool inside = t.when.contains("region") && regionContains(t.when["region"], pos, kBodyRadius);
            // First sight ARMS only (G-170): whatever the entity's containment is right now is
            // the baseline, and a fire needs a real outside->inside transition after this.
            if (!t.armed) { t.armed = true; t.wasInside = inside; continue; }
            // An interact-gated region never fires on entry; onEvent("interact") does.
            if (inside && !t.wasInside && !t.when.value("interact", false)) {
                // The position that satisfied the region is the evidence a playtest needs
                // (Ravenmere run 37: the harness read the player 1.3 m outside the hatch
                // region when 'to_cellar' fired - which entity/position the trigger saw
                // could not be told from the log).
                LOG_INFO("TriggerSystem", "Trigger '{}' region entered by '{}' at ({}, {}, {})",
                         t.id, entity, pos.x, pos.y, pos.z);
                fire(t);
            }
            t.wasInside = inside;
        }
    }

    // Drain queued actions at this (host-chosen) safe point.
    if (!m_pendingActions.empty()) {
        auto pending = std::move(m_pendingActions);
        m_pendingActions.clear();
        for (const auto& [action, triggerId] : pending) {
            if (m_execute) {
                m_execute(action, triggerId);
            } else {
                LOG_WARN("TriggerSystem", "Trigger '{}' fired but no ActionExecutor is set", triggerId);
            }
        }
    }
}

void TriggerSystem::fire(Trigger& t) {
    t.fired = true;
    if (t.actions.is_array()) {
        for (const auto& action : t.actions) {
            queueAction(action, t.id);
        }
    }
    if (m_eventSink) {
        m_eventSink("trigger_fired", {{"id", t.id}, {"event", t.event}});
    }
    LOG_INFO("TriggerSystem", "Trigger '{}' fired (when: {})", t.id, t.event);
}

void TriggerSystem::queueAction(const json& action, const std::string& sourceId) {
    json executable = action;
    const float delay = delaySeconds(action);
    if (executable.is_object()) executable.erase("delay");
    if (delay > 0.0f)
        m_delayedActions.push_back({std::move(executable), sourceId, delay});
    else
        m_pendingActions.emplace_back(std::move(executable), sourceId);
}

bool TriggerSystem::normalizeRegion(const json& region, json* out, std::string* why) {
    auto bad = [why](const std::string& m) { if (why) *why = m; return false; };
    if (!region.is_object()) return bad("'region' must be an object {from:{x,y,z}, to:{x,y,z}}");
    const char* lo = region.contains("from") ? "from" : region.contains("min") ? "min" : nullptr;
    const char* hi = region.contains("to") ? "to" : region.contains("max") ? "max" : nullptr;
    if (!lo || !hi) return bad("'region' needs {from:{x,y,z}, to:{x,y,z}} (or min/max); it has " + region.dump());
    auto corner = [](const json& c, json* o) {
        if (c.is_object() && c.contains("x") && c.contains("y") && c.contains("z") && c["x"].is_number() &&
            c["y"].is_number() && c["z"].is_number()) {
            *o = {{"x", c["x"]}, {"y", c["y"]}, {"z", c["z"]}};
            return true;
        }
        if (c.is_array() && c.size() == 3 && c[0].is_number() && c[1].is_number() && c[2].is_number()) {
            *o = {{"x", c[0]}, {"y", c[1]}, {"z", c[2]}};
            return true;
        }
        return false;
    };
    json a, b;
    if (!corner(region[lo], &a)) return bad(std::string("region '") + lo + "' must be {x,y,z} numbers; it is " + region[lo].dump());
    if (!corner(region[hi], &b)) return bad(std::string("region '") + hi + "' must be {x,y,z} numbers; it is " + region[hi].dump());
    if (out) *out = {{"from", a}, {"to", b}};
    return true;
}

bool TriggerSystem::regionContains(const json& raw, const glm::vec3& p, float bodyRadius) {
    json region;
    if (!normalizeRegion(raw, &region)) return false;
    // The player is a BODY, not a point: a character whose 0.22 m half-width overlaps
    // the region is in it. Run 52 stopped 8 cm short of a one-cube-deep exit region and
    // the transition never fired (the waystone stood right there).
    const float r = std::max(0.0f, bodyRadius);
    const json& a = region["from"];
    const json& b = region["to"];
    const float x0 = std::min(a.value("x", 0.0f), b.value("x", 0.0f));
    const float x1 = std::max(a.value("x", 0.0f), b.value("x", 0.0f));
    const float y0 = std::min(a.value("y", 0.0f), b.value("y", 0.0f));
    const float y1 = std::max(a.value("y", 0.0f), b.value("y", 0.0f));
    const float z0 = std::min(a.value("z", 0.0f), b.value("z", 0.0f));
    const float z1 = std::max(a.value("z", 0.0f), b.value("z", 0.0f));
    return p.x >= x0 - r && p.x <= x1 + r && p.y >= y0 && p.y <= y1 && p.z >= z0 - r && p.z <= z1 + r;
}

std::string TriggerSystem::addTrigger(const json& def, std::string* error) {
    auto failWith = [&](const std::string& msg) -> std::string {
        if (error) *error = msg;
        return "";
    };
    if (!def.is_object())            return failWith("trigger must be an object");
    if (!def.contains("when") || !def["when"].is_object())
        return failWith("trigger needs a 'when' object");
    const json& when = def["when"];
    const std::string event = when.value("event", "");
    if (event.empty())               return failWith("'when.event' is required");
    if (!def.contains("then") || !def["then"].is_array() || def["then"].empty())
        return failWith("trigger needs a non-empty 'then' array");
    if (event == "timer" && when.value("seconds", 0.0f) <= 0.0f)
        return failWith("timer trigger needs 'when.seconds' > 0");
    std::string regionWhy;
    if (event == "entity_reached_region" &&
        (!when.contains("region") || !normalizeRegion(when["region"], nullptr, &regionWhy)))
        return failWith("entity_reached_region trigger '" + def.value("id", std::string()) + "': " +
                        (regionWhy.empty() ? std::string("needs 'when.region' {from,to}") : regionWhy));

    Trigger t;
    t.id = def.value("id", "");
    if (t.id.empty()) t.id = "trigger_" + std::to_string(++m_autoId);
    // Replace an existing trigger with the same id (idempotent authoring).
    removeTrigger(t.id);
    t.event    = event;
    t.when     = when;
    t.actions  = def["then"];
    t.once     = def.value("once", true);
    t.hud      = def.value("hud", false);
    t.hudLabel = def.value("hudLabel", "");
    if (t.once && m_presetFired.count(t.id)) t.fired = true;   // consumed in the loaded save slot
    m_triggers.push_back(std::move(t));
    return m_triggers.back().id;
}

std::vector<TriggerSystem::CountdownInfo> TriggerSystem::getActiveCountdowns() const {
    std::vector<CountdownInfo> out;
    for (const Trigger& t : m_triggers) {
        if (!t.hud || t.event != "timer") continue;
        if (t.fired && t.once) continue;
        const float total = t.when.value("seconds", 0.0f);
        if (total <= 0.0f) continue;
        out.push_back({t.id, t.hudLabel, std::max(0.0f, total - t.timerElapsed), total});
    }
    return out;
}

bool TriggerSystem::removeTrigger(const std::string& id) {
    auto it = std::remove_if(m_triggers.begin(), m_triggers.end(),
                             [&](const Trigger& t) { return t.id == id; });
    if (it == m_triggers.end()) return false;
    m_triggers.erase(it, m_triggers.end());
    return true;
}

std::vector<std::string> TriggerSystem::firedOnceIds() const {
    std::vector<std::string> out;
    for (const Trigger& t : m_triggers)
        if (t.once && t.fired) out.push_back(t.id);
    return out;
}

void TriggerSystem::presetFired(const std::vector<std::string>& ids) {
    m_presetFired = std::set<std::string>(ids.begin(), ids.end());
    for (Trigger& t : m_triggers)
        if (t.once && m_presetFired.count(t.id)) t.fired = true;
}

void TriggerSystem::clear() {
    m_triggers.clear();
    m_pendingActions.clear();
    m_delayedActions.clear();
}

json TriggerSystem::listTriggers() const {
    json arr = json::array();
    for (const Trigger& t : m_triggers) {
        json entry = {
            {"id", t.id},
            {"when", t.when},
            {"then", t.actions},
            {"once", t.once},
            {"fired", t.fired}
        };
        if (t.hud) {
            entry["hud"] = true;
            if (!t.hudLabel.empty()) entry["hudLabel"] = t.hudLabel;
            if (t.event == "timer")
                entry["remaining"] = std::max(0.0f, t.when.value("seconds", 0.0f) - t.timerElapsed);
        }
        arr.push_back(entry);
    }
    return arr;
}

int TriggerSystem::loadFromJson(const json& triggersArray) {
    if (!triggersArray.is_array()) return 0;
    int added = 0;
    for (const auto& def : triggersArray) {
        std::string err;
        if (!addTrigger(def, &err).empty()) {
            ++added;
        } else {
            LOG_WARN("TriggerSystem", "Skipping invalid trigger: {}", err);
        }
    }
    return added;
}

} // namespace Core
} // namespace Phyxel
