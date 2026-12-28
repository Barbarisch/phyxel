#include "core/PlayerFeedback.h"

#include "core/HostActions.h"
#include "core/VfxSystem.h"

#include <algorithm>
#include <cmath>

namespace Phyxel {
namespace Core {

namespace {
bool fail(std::string* e, const std::string& why) { if (e) *e = why; return false; }
bool positiveNumber(const nlohmann::json& a, const char* k, float* out) {
    if (!a.contains(k)) return false;
    if (!a[k].is_number() || a[k].get<float>() <= 0.0f) return false;
    *out = a[k].get<float>();
    return true;
}
}  // namespace

bool PlayerFeedback::start(const nlohmann::json& a, const Resolve& resolve, Events* events, std::string* error) {
    const std::string type = a.value("type", std::string());
    if (type == "camera_shake") {
        Shake s{};
        if (!a.contains("intensity") || !a["intensity"].is_number() || a["intensity"].get<float>() <= 0.0f ||
            a["intensity"].get<float>() > 1.0f)
            return fail(error, "camera_shake: 'intensity' must be a number in (0, 1]");
        s.intensity = a["intensity"].get<float>();
        if (!positiveNumber(a, "duration", &s.duration))
            return fail(error, "camera_shake: 'duration' must be a positive number of seconds");
        s.frequency = 18.0f;
        if (a.contains("frequency") && !positiveNumber(a, "frequency", &s.frequency))
            return fail(error, "camera_shake: 'frequency' must be a positive number (Hz)");
        if (a.contains("rumble")) {
            const auto& r = a["rumble"];
            if (!r.is_object()) return fail(error, "camera_shake: 'rumble' must be {low, high} in [0, 1]");
            for (const char* k : {"low", "high"})
                if (r.contains(k) && (!r[k].is_number() || r[k].get<float>() < 0.0f || r[k].get<float>() > 1.0f))
                    return fail(error, std::string("camera_shake: rumble '") + k + "' must be in [0, 1]");
            s.rumbleLow = r.value("low", 0.0f);
            s.rumbleHigh = r.value("high", 0.0f);
        }
        s.id = m_nextId++;
        m_shakes.push_back(s);
        if (events) {
            nlohmann::json d = {{"kind", "camera_shake"}, {"id", s.id}, {"intensity", s.intensity},
                                {"duration", s.duration}, {"frequency", s.frequency}};
            if (a.contains("rumble"))
                d["rumble"] = {{"low", s.rumbleLow}, {"high", s.rumbleHigh}, {"device", false},
                               {"note", "no gamepad output in this engine; recorded only"}};
            events->push_back({"player_feedback_started", d});
        }
        return true;
    }
    if (type == "attach_effect") {
        Attached e{};
        e.effect = a.value("effect", std::string());
        if (e.effect.empty()) return fail(error, "attach_effect: missing 'effect'");
        VfxBurstParams probe;
        if (!VfxSystem::burstPreset(e.effect, &probe))
            return fail(error, "attach_effect: unknown effect '" + e.effect + "' (known: " + VfxSystem::burstPresetList() + ")");
        e.target = a.value("to", a.value("entity", a.value("npc", std::string())));
        if (e.target.empty()) return fail(error, "attach_effect: missing 'to' (\"player\", an NPC name or an entity id)");
        glm::vec3 p;
        if (!resolve || !(resolve(e.target, p) || resolve("npc_" + e.target, p)))
            return fail(error, "attach_effect: no actor '" + e.target + "' to attach to");
        if (!resolve(e.target, p)) e.target = "npc_" + e.target;
        e.offset = glm::vec3(0.0f);
        if (a.contains("offset")) {
            const auto& o = a["offset"];
            if (!o.is_object() || !o.value("x", nlohmann::json(0)).is_number() ||
                !o.value("y", nlohmann::json(0)).is_number() || !o.value("z", nlohmann::json(0)).is_number())
                return fail(error, "attach_effect: 'offset' needs numeric x, y, z");
            e.offset = {o.value("x", 0.0f), o.value("y", 0.0f), o.value("z", 0.0f)};
        }
        if (!positiveNumber(a, "duration", &e.duration))
            return fail(error, "attach_effect: 'duration' must be a positive number of seconds");
        e.scale = 1.0f;
        if (a.contains("scale") && !positiveNumber(a, "scale", &e.scale))
            return fail(error, "attach_effect: 'scale' must be a positive number");
        e.interval = 0.12f;
        if (a.contains("interval") && !positiveNumber(a, "interval", &e.interval))
            return fail(error, "attach_effect: 'interval' must be a positive number of seconds");
        e.interval = std::max(e.interval, 0.02f);
        e.id = m_nextId++;
        m_effects.push_back(e);
        if (events)
            events->push_back({"player_feedback_started",
                               {{"kind", "attach_effect"}, {"id", e.id}, {"effect", e.effect}, {"to", e.target},
                                {"duration", e.duration}}});
        return true;
    }
    return fail(error, "player feedback: unknown action '" + type + "'");
}

void PlayerFeedback::tick(float dt, const Resolve& resolve, VfxSystem* vfx, Events* events) {
    dt = std::max(dt, 0.0f);
    for (auto it = m_shakes.begin(); it != m_shakes.end();) {
        it->t += dt;
        if (it->t >= it->duration) {
            if (events) events->push_back({"player_feedback_ended", {{"kind", "camera_shake"}, {"id", it->id}, {"reason", "done"}}});
            it = m_shakes.erase(it);
        } else ++it;
    }
    for (auto it = m_effects.begin(); it != m_effects.end();) {
        glm::vec3 p;
        const bool alive = resolve && resolve(it->target, p);
        std::string reason;
        if (!alive) reason = "target gone";
        else {
            while (it->nextEmit <= it->t && it->nextEmit < it->duration) {
                std::string err;
                const glm::vec3 at = p + it->offset;
                // Each repeat carries interval/lifetime of the preset's particles, so about one burst's worth is
                // alive at any moment (a full burst per repeat piled up into an opaque cloud).
                VfxBurstParams pre;
                VfxSystem::burstPreset(it->effect, &pre);
                const float share = std::clamp(it->interval / std::max(pre.lifetime, 0.05f), 0.02f, 1.0f);
                const nlohmann::json burst = {{"effect", it->effect}, {"scale", it->scale}, {"count_scale", share},
                                              {"position", {{"x", at.x}, {"y", at.y}, {"z", at.z}}}};
                if (vfx) HostActions::spawnEffect(burst, vfx, &err);
                it->bursts++;
                it->nextEmit += it->interval;
            }
            it->t += dt;
            if (it->t >= it->duration) reason = "done";
        }
        if (!reason.empty()) {
            if (events)
                events->push_back({"player_feedback_ended", {{"kind", "attach_effect"}, {"id", it->id}, {"reason", reason},
                                                             {"bursts", it->bursts}}});
            it = m_effects.erase(it);
        } else ++it;
    }
}

void PlayerFeedback::shake(glm::vec3* pos, float* yaw, float* pitch) const {
    glm::vec3 o(0.0f);
    float y = 0.0f, pt = 0.0f, total = 0.0f;
    for (const auto& s : m_shakes) {
        const float k = 1.0f - s.t / s.duration;
        const float amp = s.intensity * k * k;   // quadratic falloff: strong onset, soft tail
        total += amp;
        const float w = 6.2831853f * s.frequency * s.t;
        // Incommensurate per-axis rates + fixed phases: deterministic, never a visible single-axis wobble.
        o += amp * glm::vec3(std::sin(w * 1.00f + 0.3f), std::sin(w * 1.31f + 1.7f), std::sin(w * 0.87f + 2.9f));
        y += amp * std::sin(w * 0.93f + 0.8f);
        pt += amp * std::sin(w * 1.17f + 2.1f);
    }
    if (total > 1.0f) { o /= total; y /= total; pt /= total; }   // overlapping shakes cap at intensity 1
    if (pos) *pos = o * kMaxShakeMetres;
    if (yaw) *yaw = y * kMaxShakeDegrees;
    if (pitch) *pitch = pt * kMaxShakeDegrees;
}

nlohmann::json PlayerFeedback::state() const {
    nlohmann::json shakes = nlohmann::json::array(), effects = nlohmann::json::array();
    for (const auto& s : m_shakes) {
        nlohmann::json j = {{"id", s.id}, {"intensity", s.intensity}, {"remaining", s.duration - s.t}};
        if (s.rumbleLow > 0.0f || s.rumbleHigh > 0.0f) j["rumble"] = {{"low", s.rumbleLow}, {"high", s.rumbleHigh}, {"device", false}};
        shakes.push_back(j);
    }
    for (const auto& e : m_effects)
        effects.push_back({{"id", e.id}, {"effect", e.effect}, {"to", e.target}, {"remaining", e.duration - e.t},
                           {"bursts", e.bursts}});
    glm::vec3 p; float y, pt;
    shake(&p, &y, &pt);
    return {{"shakes", shakes}, {"attached_effects", effects},
            {"shake_offset", {{"x", p.x}, {"y", p.y}, {"z", p.z}, {"yaw", y}, {"pitch", pt}}},
            {"rumble_device", false}};
}

}  // namespace Core
}  // namespace Phyxel
