#include "core/AmbientVfx.h"
#include "core/VfxSystem.h"
#include "graphics/LightManager.h"
#include "graphics/Light.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>
#include <set>

namespace Phyxel {
namespace Core {

using json = nlohmann::json;

namespace {

uint64_t fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) { h ^= c; h *= 1099511628211ull; }
    return h;
}

/// A preset: the defaults a definition starts from, and the particle shape it emits.
struct Preset {
    float rate, lifetime, size, speed, coneDeg, gravity, drag, intensity;
    glm::vec3 color, area;
    bool light;
    AmbientVfx::LightDef lightDef;
    // VEIL presets (M2): the colour is an albedo, lit by sun + sky and alpha-blended (they darken what is behind them);
    // the others glow (additive, emissive). peakAlpha = mid-life opacity, growth = end size / birth size.
    bool veil;
    float peakAlpha, growth;
};

const Preset* preset(const std::string& name) {
    static const std::vector<std::pair<std::string, Preset>> table = {
        // Intensities are low on purpose: the particle colour is emissive and goes through exposure x8 + AgX,
        // which turns a warm colour above ~0.4 into cream-white (measured in VfxLab 2026-12-22). Look not signed off.
        // rate  life  size   speed cone  grav  drag  inten  color                 area                 light
        {"flame",  {60.f, 0.45f, 0.06f, 0.9f, 18.f, 2.5f, 1.5f, 0.25f, {1.0f, 0.32f, 0.05f}, {0.12f, 0.02f, 0.12f},
                    true, {true, {1.0f, 0.55f, 0.2f}, 2.2f, 6.0f, 0.3f}, false, 0.f, 1.f}},
        {"embers", {8.f, 2.6f, 0.025f, 0.7f, 35.f, 0.6f, 0.5f, 0.6f, {1.0f, 0.30f, 0.05f}, {0.25f, 0.05f, 0.25f},
                    false, {}, false, 0.f, 1.f}},
        // veils: color = albedo; `intensity` is unused (they are lit, not emissive)
        {"smoke",  {14.f, 4.0f, 0.18f, 0.6f, 12.f, 0.25f, 0.3f, 1.0f, {0.35f, 0.34f, 0.33f}, {0.15f, 0.05f, 0.15f},
                    false, {}, true, 0.55f, 3.0f}},
        {"mist",   {10.f, 6.0f, 0.35f, 0.05f, 80.f, 0.0f, 0.8f, 1.0f, {0.85f, 0.88f, 0.92f}, {3.0f, 0.15f, 3.0f},
                    false, {}, true, 0.18f, 1.8f}},
        {"steam",  {24.f, 1.6f, 0.12f, 1.4f, 10.f, 0.6f, 0.6f, 1.0f, {0.95f, 0.95f, 0.97f}, {0.05f, 0.02f, 0.05f},
                    false, {}, true, 0.40f, 3.5f}},
        {"dust",   {6.f, 5.0f, 0.02f, 0.08f, 90.f, -0.02f, 0.2f, 1.0f, {0.75f, 0.68f, 0.55f}, {2.0f, 1.0f, 2.0f},
                    false, {}, true, 0.85f, 1.0f}},
    };
    for (const auto& [n, p] : table) if (n == name) return &p;
    return nullptr;
}

const std::set<std::string> kKeys = {"id", "preset", "position", "direction", "scale", "rate", "lifetime", "color",
                                     "intensity", "area", "seed", "active", "cull_distance", "light"};
const std::set<std::string> kLightKeys = {"color", "intensity", "radius", "flicker"};

std::string vec3(const json& j, const char* key, glm::vec3& out) {
    if (!j.contains(key)) return {};
    const json& v = j[key];
    if (v.is_array() && v.size() == 3 && v[0].is_number() && v[1].is_number() && v[2].is_number()) {
        out = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>()};
        return {};
    }
    if (v.is_object() && v.contains("x") && v.contains("y") && v.contains("z") && v["x"].is_number() &&
        v["y"].is_number() && v["z"].is_number()) {
        out = {v["x"].get<float>(), v["y"].get<float>(), v["z"].get<float>()};
        return {};
    }
    return std::string(key) + " must be [x, y, z] (or {x, y, z})";
}

std::string number(const json& j, const char* key, float& out, float min, bool exclusiveMin) {
    if (!j.contains(key)) return {};
    if (!j[key].is_number()) return std::string(key) + " must be a number";
    const float v = j[key].get<float>();
    if (exclusiveMin ? !(v > min) : !(v >= min))
        return std::string(key) + " must be " + (exclusiveMin ? "> " : ">= ") + std::to_string(min);
    out = v;
    return {};
}

std::string parse(const json& e, AmbientVfx::Def& d) {
    if (!e.is_object()) return "must be an object";
    for (auto it = e.begin(); it != e.end(); ++it)
        if (!kKeys.count(it.key())) {
            std::string known;
            for (const auto& k : kKeys) known += (known.empty() ? "" : ", ") + k;
            return "unknown key '" + it.key() + "' (known: " + known + ")";
        }
    if (!e.contains("id") || !e["id"].is_string() || e["id"].get<std::string>().empty()) return "needs a string id";
    d.id = e["id"].get<std::string>();
    if (!e.contains("preset") || !e["preset"].is_string()) return "needs a preset (flame, embers, smoke, mist, steam, dust)";
    d.preset = e["preset"].get<std::string>();
    const Preset* p = preset(d.preset);
    if (!p) return "unknown preset '" + d.preset + "' (flame, embers, smoke, mist, steam, dust)";
    d.rate = p->rate; d.lifetime = p->lifetime; d.color = p->color; d.intensity = p->intensity; d.area = p->area;
    d.light = p->lightDef;
    d.light.enabled = p->light;
    if (!e.contains("position")) return "needs a position [x, y, z]";
    for (auto err : {vec3(e, "position", d.position), vec3(e, "direction", d.direction), vec3(e, "color", d.color),
                     vec3(e, "area", d.area),
                     number(e, "scale", d.scale, 0.0f, true), number(e, "rate", d.rate, 0.0f, false),
                     number(e, "lifetime", d.lifetime, 0.0f, true), number(e, "intensity", d.intensity, 0.0f, false),
                     number(e, "cull_distance", d.cullDistance, 0.0f, true)})
        if (!err.empty()) return err;
    if (glm::length(d.direction) < 1e-4f) return "direction must not be zero";
    d.direction = glm::normalize(d.direction);
    if (d.area.x < 0 || d.area.y < 0 || d.area.z < 0) return "area must not be negative";
    if (e.contains("seed")) {
        if (e["seed"].is_number_unsigned()) d.seed = e["seed"].get<uint64_t>();
        else if (e["seed"].is_number_integer()) d.seed = uint64_t(e["seed"].get<int64_t>());
        else return "seed must be an integer";
    }
    if (e.contains("active")) {
        if (!e["active"].is_boolean()) return "active must be true or false";
        d.active = e["active"].get<bool>();
    }
    if (e.contains("light")) {
        const json& l = e["light"];
        if (l.is_boolean()) {
            d.light.enabled = l.get<bool>();
        } else if (l.is_object()) {
            for (auto it = l.begin(); it != l.end(); ++it)
                if (!kLightKeys.count(it.key()))
                    return "light: unknown key '" + it.key() + "' (known: color, intensity, radius, flicker)";
            d.light.enabled = true;
            for (auto err : {vec3(l, "color", d.light.color), number(l, "intensity", d.light.intensity, 0.0f, false),
                             number(l, "radius", d.light.radius, 0.0f, true),
                             number(l, "flicker", d.light.flicker, 0.0f, false)})
                if (!err.empty()) return "light: " + err;
            if (d.light.flicker > 1.0f) return "light: flicker must be 0..1";
        } else {
            return "light must be true, false or {color, intensity, radius, flicker}";
        }
    }
    return {};
}

float uniform01(std::mt19937_64& r) { return std::uniform_real_distribution<float>(0.0f, 1.0f)(r); }
float sym(std::mt19937_64& r) { return std::uniform_real_distribution<float>(-1.0f, 1.0f)(r); }

} // namespace

bool AmbientVfx::presetVeil(const std::string& name) {
    const Preset* p = preset(name);
    return p && p->veil;
}

bool AmbientVfx::presetDrawn(const std::string& name) {
    const Preset* p = preset(name);
    return p != nullptr;   // M2: every preset is drawn (glows additively, veils lit + alpha-blended)
}

const std::vector<std::string>& AmbientVfx::presetNames() {
    static const std::vector<std::string> n = {"flame", "embers", "smoke", "mist", "steam", "dust"};
    return n;
}

void AmbientVfx::bindRenderer(VfxSystem* vfx, Graphics::LightManager* lights) {
    if (vfx) setSink([vfx](const glm::vec3& pos, const VfxBurstParams& p) { vfx->spawnBurst(pos, p); });
    else setSink(nullptr);
    if (lights) {
        setLights(
            [lights](const glm::vec3& pos, const glm::vec3& c, float i, float r) {
                return lights->addPointLight(Graphics::LightSource::Scene, pos, c, i, r);
            },
            [lights](int id, const glm::vec3& pos, const glm::vec3& c, float i, float r) {
                if (const auto* cur = lights->getPointLight(id)) {
                    Graphics::PointLight l = *cur;
                    l.position = pos; l.color = c; l.intensity = i; l.radius = r;
                    lights->updatePointLight(id, l);
                }
            },
            [lights](int id) { lights->removeLight(id); });
    } else {
        setLights(nullptr, nullptr, nullptr);
    }
}

std::string AmbientVfx::validate(const json& emitters) {
    if (emitters.is_null()) return {};
    if (!emitters.is_array()) return "ambient_vfx must be an array";
    std::vector<std::string> ids;
    for (size_t i = 0; i < emitters.size(); ++i) {
        Def d;
        if (std::string err = parse(emitters[i], d); !err.empty())
            return "ambient_vfx[" + std::to_string(i) + "]: " + err;
        if (std::find(ids.begin(), ids.end(), d.id) != ids.end())
            return "ambient_vfx[" + std::to_string(i) + "]: duplicate id '" + d.id + "'";
        ids.push_back(d.id);
    }
    return {};
}

std::string AmbientVfx::load(const json& emitters) {
    if (std::string err = validate(emitters); !err.empty()) return err;
    std::vector<State> next;
    if (emitters.is_array())
        for (const auto& e : emitters) {
            State s;
            parse(e, s.def);
            next.push_back(std::move(s));
        }
    clear();
    states_ = std::move(next);
    reset();
    return {};
}

void AmbientVfx::dropLight(State& s) {
    if (s.lightId >= 0 && lightRemove_) lightRemove_(s.lightId);
    s.lightId = -1;
}

void AmbientVfx::clear() {
    for (auto& s : states_) dropLight(s);
    states_.clear();
}

void AmbientVfx::reset() {
    for (auto& s : states_) {
        s.rng.seed(s.def.seed ^ fnv(s.def.id));
        s.carry = 0.0;
        s.emitted = s.budgetSkipped = 0;
        s.time = 0.0;
    }
}

size_t AmbientVfx::liveEstimate() const {
    double n = 0.0;
    for (const auto& s : states_)
        if (s.def.active && s.inRange && presetDrawn(s.def.preset)) n += double(s.def.rate) * s.def.lifetime;
    return size_t(n);
}

void AmbientVfx::update(float dt, const glm::vec3& camera) {
    if (dt <= 0.0f) return;
    dt = std::min(dt, 0.25f);   // a stall is not a burst: never emit more than a quarter second at once
    for (auto& s : states_) {
        const Def& d = s.def;
        s.time += dt;
        s.inRange = d.active && glm::length(camera - d.position) <= d.cullDistance;
        // --- light ---
        if (s.inRange && d.light.enabled) {
            float k = 1.0f;
            if (d.light.flicker > 0.0f) {
                // seeded, smooth-ish: two incommensurate sines with emitter-specific phases
                const double ph = double(fnv(d.id) % 1000) * 0.01;
                const float n = 0.5f * float(std::sin(s.time * 11.0 + ph) + std::sin(s.time * 17.3 + ph * 1.7));
                k = 1.0f - d.light.flicker * 0.5f * (1.0f + n) * 0.5f;
            }
            const float radius = d.light.radius * d.scale;
            if (s.lightId < 0 && lightAdd_) s.lightId = lightAdd_(d.position, d.light.color, d.light.intensity * k, radius);
            else if (s.lightId >= 0 && lightSet_) lightSet_(s.lightId, d.position, d.light.color, d.light.intensity * k, radius);
        } else {
            dropLight(s);
        }
        // --- particles ---
        if (!s.inRange || !presetDrawn(d.preset)) { s.carry = 0.0; continue; }
        s.carry += double(d.rate) * dt;
        int n = int(s.carry);
        s.carry -= n;
        if (n <= 0) continue;
        if (liveEstimate() > kParticleBudget) { s.budgetSkipped += uint64_t(n); continue; }
        const Preset* p = preset(d.preset);
        VfxBurstParams b;
        b.count = 1;
        b.speed = p->speed * d.scale;
        b.speedVar = p->speed * d.scale * 0.35f;
        b.gravity = p->gravity * d.scale;
        b.drag = p->drag;
        b.lifetime = d.lifetime;
        b.lifetimeVar = d.lifetime * 0.25f;
        b.size = p->size * d.scale;
        b.sizeVar = p->size * d.scale * 0.35f;
        b.intensity = d.intensity;
        b.color = d.color;
        b.shape = VfxShape::Cone;
        b.direction = d.direction;
        b.coneAngleDeg = p->coneDeg;
        b.posJitter = glm::vec3(0.0f);
        b.veil = p->veil;
        b.peakAlpha = p->peakAlpha;
        b.growth = p->growth;
        const glm::vec3 a = d.area * d.scale;
        for (int i = 0; i < n; ++i) {
            const glm::vec3 pos = d.position + glm::vec3(sym(s.rng) * a.x, sym(s.rng) * a.y, sym(s.rng) * a.z);
            if (sink_) sink_(pos, b);
            ++s.emitted;
        }
        (void)uniform01;
    }
}

bool AmbientVfx::setActive(const std::string& id, bool active) {
    for (auto& s : states_)
        if (s.def.id == id) {
            s.def.active = active;
            if (!active) { dropLight(s); s.inRange = false; s.carry = 0.0; }
            return true;
        }
    return false;
}

const AmbientVfx::State* AmbientVfx::find(const std::string& id) const {
    for (const auto& s : states_) if (s.def.id == id) return &s;
    return nullptr;
}

json AmbientVfx::list() const {
    json out = json::array();
    for (const auto& s : states_) {
        const Def& d = s.def;
        json e = {{"id", d.id}, {"preset", d.preset}, {"position", {d.position.x, d.position.y, d.position.z}},
                  {"direction", {d.direction.x, d.direction.y, d.direction.z}}, {"scale", d.scale},
                  {"rate", d.rate}, {"lifetime", d.lifetime}, {"color", {d.color.r, d.color.g, d.color.b}},
                  {"intensity", d.intensity}, {"area", {d.area.x, d.area.y, d.area.z}}, {"seed", d.seed},
                  {"active", d.active}, {"cull_distance", d.cullDistance},
                  {"in_range", s.inRange}, {"emitted", s.emitted}, {"budget_skipped", s.budgetSkipped},
                  {"light_id", s.lightId}, {"drawn", presetDrawn(d.preset)}};
        if (d.light.enabled)
            e["light"] = {{"color", {d.light.color.r, d.light.color.g, d.light.color.b}},
                          {"intensity", d.light.intensity}, {"radius", d.light.radius}, {"flicker", d.light.flicker}};
        else
            e["light"] = false;
        e["blend"] = presetVeil(d.preset) ? "veil" : "glow";   // veil = lit + alpha-blended; glow = additive emissive
        out.push_back(std::move(e));
    }
    return out;
}

json AmbientVfx::api(const std::string& action, const json& params) {
    if (action == "ambient_vfx")
        return {{"emitters", list()}, {"count", states_.size()}, {"live_estimate", liveEstimate()},
                {"budget", kParticleBudget}, {"presets", presetNames()}};
    if (action == "ambient_vfx/set_active") {
        if (!params.contains("id") || !params["id"].is_string()) return {{"error", "needs a string 'id'"}};
        if (!params.contains("active") || !params["active"].is_boolean()) return {{"error", "needs a boolean 'active'"}};
        const std::string id = params["id"].get<std::string>();
        if (!setActive(id, params["active"].get<bool>())) return {{"error", "no ambient vfx '" + id + "'"}};
        return {{"success", true}, {"id", id}, {"active", params["active"]}};
    }
    if (action == "ambient_vfx/reset") {
        reset();
        return {{"success", true}, {"count", states_.size()}};
    }
    return {{"error", "unknown action '" + action + "'"}};
}

} // namespace Core
} // namespace Phyxel
