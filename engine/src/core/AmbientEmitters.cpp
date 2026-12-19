#include "core/AmbientEmitters.h"

#include <algorithm>
#include <cmath>

namespace Phyxel {
namespace Core {

namespace {
using json = nlohmann::json;

uint64_t fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}
bool readVec(const json& j, glm::vec3& out) {
    if (j.is_object() && j.contains("x") && j.contains("y") && j.contains("z") && j["x"].is_number() &&
        j["y"].is_number() && j["z"].is_number()) {
        out = {j["x"].get<float>(), j["y"].get<float>(), j["z"].get<float>()};
        return true;
    }
    if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
        out = {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
        return true;
    }
    return false;
}
json vecJson(const glm::vec3& v) { return {{"x", v.x}, {"y", v.y}, {"z", v.z}}; }
// uniform in [-1, 1] from the emitter's own generator
float sym(std::mt19937_64& r) { return float(std::uniform_real_distribution<double>(-1.0, 1.0)(r)); }

// one entry -> Def, or an error (no resolution of sound names here)
std::string parse(const json& e, AmbientEmitters::Def& d) {
    if (!e.is_object()) return "must be an object";
    // Strict: an unknown key is refused (a misspelt or millisecond-style key used to default silently - feedback
    // 2026-12-18 EndarSpire2). Times are SECONDS, distances metres.
    static const char* kKeys[] = {"id", "position", "spread", "sounds", "sound", "continuous", "active", "interval",
                                  "interval_variation", "volume", "volume_variation", "pitch_variation", "min_distance",
                                  "max_distance", "channel", "seed", "positional", "random_selection", "priority"};
    for (auto it = e.begin(); it != e.end(); ++it) {
        if (std::find_if(std::begin(kKeys), std::end(kKeys), [&](const char* k) { return it.key() == k; }) !=
            std::end(kKeys))
            continue;
        std::string known;
        for (const char* k : kKeys) known += (known.empty() ? "" : ", ") + std::string(k);
        return "unknown key '" + it.key() + "' (known: " + known + "; times are seconds, distances metres)";
    }
    static const char* kNumbers[] = {"interval", "interval_variation", "volume", "volume_variation", "pitch_variation",
                                     "min_distance", "max_distance"};
    for (const char* k : kNumbers)
        if (e.contains(k) && !e[k].is_number()) return std::string(k) + " must be a number";
    static const char* kBools[] = {"continuous", "active", "positional", "random_selection"};
    for (const char* k : kBools)
        if (e.contains(k) && !e[k].is_boolean()) return std::string(k) + " must be true or false";
    if (e.contains("priority") && !e["priority"].is_number_integer()) return "priority must be an integer";
    if (e.contains("channel") && !e["channel"].is_string()) return "channel must be ambience or sfx";
    d.id = e.value("id", std::string());
    if (d.id.empty()) return "needs an id";
    if (!e.contains("position") || !readVec(e["position"], d.position)) return "needs a position {x,y,z}";
    if (e.contains("spread") && !readVec(e["spread"], d.spread)) return "spread must be {x,y,z}";
    if (d.spread.x < 0 || d.spread.y < 0 || d.spread.z < 0) return "spread must not be negative";
    const json snd = e.contains("sounds") ? e["sounds"] : (e.contains("sound") ? json::array({e["sound"]}) : json());
    if (!snd.is_array() || snd.empty()) return "needs sounds (a non-empty list of sound files)";
    for (const auto& s : snd) {
        if (!s.is_string() || s.get<std::string>().empty()) return "every sound must be a file name";
        d.sounds.push_back(s.get<std::string>());
    }
    d.continuous = e.value("continuous", false);
    d.active = e.value("active", true);
    d.interval = e.value("interval", d.continuous ? 0.0f : 10.0f);
    d.intervalVariation = e.value("interval_variation", 0.0f);
    d.volume = e.value("volume", 1.0f);
    d.volumeVariation = e.value("volume_variation", 0.0f);
    d.pitchVariation = e.value("pitch_variation", 0.0f);
    d.minDistance = e.value("min_distance", 1.0f);
    d.maxDistance = e.value("max_distance", 30.0f);
    d.channel = e.value("channel", std::string("ambience"));
    d.positional = e.value("positional", true);
    d.randomSelection = e.value("random_selection", true);
    d.priority = e.value("priority", 0);
    d.seed = e.contains("seed") && e["seed"].is_number_unsigned() ? e["seed"].get<uint64_t>()
           : e.contains("seed") && e["seed"].is_number_integer() ? uint64_t(e["seed"].get<int64_t>()) : 1ull;
    if (!d.continuous && !(d.interval > 0.0f)) return "interval must be > 0 seconds";
    if (!d.continuous && (d.intervalVariation < 0 || d.intervalVariation >= d.interval))
        return "interval_variation must be >= 0 and below interval";
    if (d.volume < 0 || d.volumeVariation < 0 || d.volumeVariation > d.volume) return "volume / volume_variation out of range";
    if (d.pitchVariation < 0 || d.pitchVariation >= 1) return "pitch_variation must be in [0, 1)";
    if (!(d.minDistance > 0) || !(d.maxDistance > d.minDistance)) return "needs 0 < min_distance < max_distance";
    if (d.channel != "ambience" && d.channel != "sfx") return "channel must be ambience or sfx";
    return {};
}
} // namespace

std::string AmbientEmitters::validate(const json& emitters) {
    if (emitters.is_null()) return {};
    if (!emitters.is_array()) return "ambient_emitters must be an array";
    std::vector<std::string> ids;
    for (size_t i = 0; i < emitters.size(); ++i) {
        Def d;
        if (std::string err = parse(emitters[i], d); !err.empty())
            return "ambient_emitters[" + std::to_string(i) + "]: " + err;
        if (std::find(ids.begin(), ids.end(), d.id) != ids.end())
            return "ambient_emitters[" + std::to_string(i) + "]: duplicate id '" + d.id + "'";
        ids.push_back(d.id);
    }
    return {};
}

std::string AmbientEmitters::load(const json& emitters) {
    if (std::string err = validate(emitters); !err.empty()) return err;
    std::vector<State> next;
    if (emitters.is_array())
        for (size_t i = 0; i < emitters.size(); ++i) {
            State s;
            parse(emitters[i], s.def);
            for (auto& snd : s.def.sounds) {
                const std::string r = resolve_ ? resolve_(snd) : snd;
                if (r.empty()) return "ambient_emitters[" + std::to_string(i) + "]: sound not found: " + snd;
                snd = r;
            }
            next.push_back(std::move(s));
        }
    stopAll();
    states_ = std::move(next);
    reset();
    return {};
}

void AmbientEmitters::schedule(State& s, bool first) {
    const float var = s.def.intervalVariation * sym(s.rng);
    // the first shot lands inside the first interval (not all at t = 0, a burst on load)
    const double wait = first ? double(s.def.interval + var) * std::uniform_real_distribution<double>(0.1, 1.0)(s.rng)
                              : double(s.def.interval + var);
    s.nextAt = (first ? time_ : s.nextAt) + std::max(0.05, wait);
}

AmbientEmitters::Shot AmbientEmitters::draw(State& s) {
    Shot sh;
    const size_t n = s.def.sounds.size();
    if (s.def.randomSelection) {
        sh.sound = s.def.sounds[n == 1 ? 0 : size_t(std::uniform_int_distribution<size_t>(0, n - 1)(s.rng))];
    } else {
        sh.sound = s.def.sounds[s.nextSound % n];
        s.nextSound = (s.nextSound + 1) % n;
    }
    sh.position = s.def.position + glm::vec3(s.def.spread.x * sym(s.rng), s.def.spread.y * sym(s.rng),
                                             s.def.spread.z * sym(s.rng));
    sh.volume = std::max(0.0f, s.def.volume + s.def.volumeVariation * sym(s.rng));
    sh.pitch = 1.0f + s.def.pitchVariation * sym(s.rng);
    return sh;
}

void AmbientEmitters::reset() {
    stopAll();
    time_ = 0.0;
    for (auto& s : states_) {
        s.rng.seed(s.def.seed ^ fnv(s.def.id));
        s.shots = s.played = s.skipped = 0;
        s.last = Shot{};
        s.recent.clear();
        s.nextSound = 0;
        s.listenerDistance = -1.0f;
        if (!s.def.continuous) schedule(s, true);
    }
}

void AmbientEmitters::stopAll() {
    for (auto& s : states_)
        if (s.loopId >= 0) {
            if (stopLoop_) stopLoop_(s.loopId);
            s.loopId = -1;
        }
}

void AmbientEmitters::update(float dt, const glm::vec3& listener) {
    time_ += std::max(0.0f, dt);
    for (auto& s : states_) {
        s.listenerDistance = glm::length(listener - s.def.position);
        if (s.def.continuous) {
            // inside max_distance: playing; leaving by 5 % stops it (no thrash at the edge)
            const bool want = s.def.active && s.listenerDistance < s.def.maxDistance;
            const bool stop = !s.def.active || s.listenerDistance > s.def.maxDistance * 1.05f;
            if (want && s.loopId < 0 && startLoop_) {
                Shot sh = draw(s);
                sh.position = s.def.position;   // a bed sits AT the emitter
                sh.time = time_;
                s.loopId = startLoop_(sh.sound, sh.position, s.def.channel, sh.volume, sh.pitch,
                                      s.def.positional ? s.def.minDistance : s.def.maxDistance * 0.999f,
                                      s.def.maxDistance);
                sh.played = s.loopId >= 0;
                ++s.shots;
                (sh.played ? s.played : s.skipped)++;
                s.last = sh;
            } else if (stop && s.loopId >= 0) {
                if (stopLoop_) stopLoop_(s.loopId);
                s.loopId = -1;
            }
            continue;
        }
        if (!s.def.active) continue;
        while (time_ >= s.nextAt) {   // a long frame plays at most what is due, in order
            Shot sh = draw(s);
            sh.time = s.nextAt;
            ++s.shots;
            const bool inRange = glm::length(listener - sh.position) < s.def.maxDistance;
            // non-positional: full volume anywhere inside max_distance (the falloff starts at its edge)
            sh.played = inRange && play_ &&
                        play_(sh.sound, sh.position, s.def.channel, sh.volume, sh.pitch,
                              s.def.positional ? s.def.minDistance : s.def.maxDistance * 0.999f, s.def.maxDistance);
            (sh.played ? s.played : s.skipped)++;
            s.last = sh;
            if (s.recent.size() < 16) s.recent.push_back(sh);
            schedule(s, false);
        }
    }
}

bool AmbientEmitters::setActive(const std::string& id, bool active) {
    for (auto& s : states_)
        if (s.def.id == id) {
            if (active && !s.def.active && !s.def.continuous) {
                s.def.active = true;
                schedule(s, true);   // resumes on a fresh interval, not with a backlog
            }
            s.def.active = active;
            if (!active && s.loopId >= 0) {
                if (stopLoop_) stopLoop_(s.loopId);
                s.loopId = -1;
            }
            return true;
        }
    return false;
}

const AmbientEmitters::State* AmbientEmitters::find(const std::string& id) const {
    for (const auto& s : states_)
        if (s.def.id == id) return &s;
    return nullptr;
}

json AmbientEmitters::list() const {
    json arr = json::array();
    for (const auto& s : states_) {
        json e = {{"id", s.def.id}, {"active", s.def.active}, {"continuous", s.def.continuous},
                  {"position", vecJson(s.def.position)}, {"spread", vecJson(s.def.spread)},
                  {"sounds", s.def.sounds}, {"interval", s.def.interval},
                  {"interval_variation", s.def.intervalVariation}, {"volume", s.def.volume},
                  {"volume_variation", s.def.volumeVariation}, {"pitch_variation", s.def.pitchVariation},
                  {"min_distance", s.def.minDistance}, {"max_distance", s.def.maxDistance},
                  {"channel", s.def.channel}, {"seed", s.def.seed}, {"positional", s.def.positional},
                  {"random_selection", s.def.randomSelection}, {"priority", s.def.priority},
                  {"shots", s.shots}, {"played", s.played}, {"skipped_out_of_range", s.skipped},
                  {"listener_distance", s.listenerDistance}};
        if (s.def.continuous) e["loop_playing"] = s.loopId >= 0;
        else e["next_in"] = s.def.active ? std::max(0.0, s.nextAt - time_) : -1.0;
        json rec = json::array();
        for (const auto& r : s.recent)
            rec.push_back({{"sound", r.sound}, {"position", vecJson(r.position)}, {"volume", r.volume},
                           {"pitch", r.pitch}, {"time", r.time}, {"played", r.played}});
        e["first_shots"] = rec;   // the first 16 since load / reset: a pure function of the definition
        if (s.shots)
            e["last"] = {{"sound", s.last.sound}, {"position", vecJson(s.last.position)}, {"volume", s.last.volume},
                         {"pitch", s.last.pitch}, {"time", s.last.time}, {"played", s.last.played}};
        arr.push_back(std::move(e));
    }
    return {{"emitters", arr}, {"count", states_.size()}, {"time", time_}};
}

json AmbientEmitters::api(const std::string& action, const json& params) {
    if (action == "ambient_emitters") return list();
    if (action == "ambient_emitters/reset") {
        reset();
        return {{"success", true}, {"count", states_.size()}};
    }
    if (action == "ambient_emitters/set_active") {
        const std::string id = params.value("id", std::string());
        if (!params.contains("active") || !params["active"].is_boolean())
            return {{"success", false}, {"error", "set_active needs a boolean 'active'"}};
        if (!setActive(id, params["active"].get<bool>()))
            return {{"success", false}, {"error", "no ambient emitter '" + id + "'"}};
        return {{"success", true}, {"id", id}, {"active", params["active"].get<bool>()}};
    }
    return {{"success", false}, {"error", "unknown ambient_emitters action: " + action}};
}

} // namespace Core
} // namespace Phyxel
