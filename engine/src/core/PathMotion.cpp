#include "core/PathMotion.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace Phyxel::Core {

namespace {

bool fail(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}

bool readVec3(const nlohmann::json& p, glm::vec3* out) {
    if (!p.is_object() || !p.contains("x") || !p.contains("y") || !p.contains("z") || !p["x"].is_number() ||
        !p["y"].is_number() || !p["z"].is_number())
        return false;
    *out = {p["x"].get<float>(), p["y"].get<float>(), p["z"].get<float>()};
    return true;
}

nlohmann::json actionList(const nlohmann::json& j) {
    if (j.is_array()) return j;
    if (j.is_object()) return nlohmann::json::array({j});
    return nlohmann::json::array();
}

std::string targetName(const PathTarget& t) { return t.name.empty() ? t.kind : t.kind + ":" + t.name; }

// Uniform Catmull-Rom through p1..p2 with neighbours p0, p3.
template <typename T>
T catmull(const T& p0, const T& p1, const T& p2, const T& p3, float u) {
    const float u2 = u * u, u3 = u2 * u;
    return 0.5f * ((2.0f * p1) + (-p0 + p2) * u + (2.0f * p0 - 5.0f * p1 + 4.0f * p2 - p3) * u2 +
                   (-p0 + 3.0f * p1 - 3.0f * p2 + p3) * u3);
}

// Per-point yaw / pitch with unauthored yaws held from the last authored one (leading ones from the first), unwrapped
// so consecutive values differ by at most 180 degrees (a turn takes the short way).
std::vector<float> filledYaws(const PathDef& p) {
    std::vector<float> y(p.points.size(), 0.0f);
    int first = -1;
    for (size_t i = 0; i < p.points.size(); ++i)
        if (p.hasYaw[i]) {
            first = int(i);
            break;
        }
    float held = first >= 0 ? p.points[size_t(first)].yaw : 0.0f;
    for (size_t i = 0; i < p.points.size(); ++i) {
        if (p.hasYaw[i]) held = p.points[i].yaw;
        y[i] = held;
    }
    for (size_t i = 1; i < y.size(); ++i) {
        float d = std::fmod(y[i] - y[i - 1], 360.0f);
        if (d > 180.0f) d -= 360.0f;
        if (d < -180.0f) d += 360.0f;
        y[i] = y[i - 1] + d;
    }
    return y;
}

}  // namespace

bool parsePathTarget(const nlohmann::json& j, PathTarget* out, std::string* error) {
    PathTarget t;
    if (j.is_string()) {
        const std::string s = j.get<std::string>();
        const size_t colon = s.find(':');
        t.kind = s.substr(0, colon);
        if (colon != std::string::npos) t.name = s.substr(colon + 1);
    } else if (j.is_object()) {
        if (j.value("camera", false)) t.kind = "camera";
        else if (j.value("player", false)) t.kind = "player";
        else if (j.contains("prop") && j["prop"].is_string()) t = {"prop", j["prop"].get<std::string>()};
        else if (j.contains("npc") && j["npc"].is_string()) t = {"npc", j["npc"].get<std::string>()};
    }
    if (t.kind == "camera" || t.kind == "player") {
        if (!t.name.empty()) return fail(error, "target '" + t.kind + "' takes no name");
    } else if (t.kind == "prop" || t.kind == "npc") {
        if (t.name.empty()) return fail(error, "target '" + t.kind + "' needs a name (\"" + t.kind + ":<name>\")");
    } else {
        return fail(error, "target must be \"camera\", \"player\", \"prop:<id>\" or \"npc:<name>\"");
    }
    *out = t;
    return true;
}

bool parsePath(const nlohmann::json& a, PathDef* out, std::string* error) {
    PathDef p;
    p.id = a.value("id", a.value("path", std::string("path")));
    const std::string where = "move_along_path '" + p.id + "': ";
    std::string e;
    if (!a.contains("target")) return fail(error, where + "needs a 'target'");
    if (!parsePathTarget(a["target"], &p.target, &e)) return fail(error, where + e);
    if (!a.contains("points") || !a["points"].is_array() || a["points"].size() < 2)
        return fail(error, where + "needs 'points' with at least 2 entries");
    const auto& pts = a["points"];
    size_t withT = 0;
    for (size_t i = 0; i < pts.size(); ++i) {
        const auto& q = pts[i];
        PathPose pose;
        if (!q.is_object() || !q.contains("position") || !readVec3(q["position"], &pose.position))
            return fail(error, where + "point " + std::to_string(i) + " needs 'position' {x, y, z}");
        const bool hy = q.contains("yaw");
        if (hy && !q["yaw"].is_number()) return fail(error, where + "point " + std::to_string(i) + ": 'yaw' must be a number");
        if (hy) pose.yaw = q["yaw"].get<float>();
        if (q.contains("pitch")) {
            if (!q["pitch"].is_number()) return fail(error, where + "point " + std::to_string(i) + ": 'pitch' must be a number");
            pose.pitch = q["pitch"].get<float>();
        } else if (i > 0) {
            pose.pitch = p.points.back().pitch;
        }
        if (q.contains("t")) {
            if (!q["t"].is_number()) return fail(error, where + "point " + std::to_string(i) + ": 't' must be seconds");
            p.times.push_back(q["t"].get<float>());
            ++withT;
        }
        p.points.push_back(pose);
        p.hasYaw.push_back(hy);
    }
    if (withT == pts.size()) {
        if (std::fabs(p.times[0]) > 1e-6f) return fail(error, where + "the first point's 't' must be 0");
        for (size_t i = 1; i < p.times.size(); ++i)
            if (!(p.times[i] > p.times[i - 1]))
                return fail(error, where + "point times must increase (point " + std::to_string(i) + ")");
    } else if (withT == 0) {
        const float duration = a.value("duration", 0.0f);
        if (!(duration > 0.0f))
            return fail(error, where + "give every point a 't', or none and a 'duration' > 0 (spread by distance)");
        std::vector<float> cum{0.0f};
        for (size_t i = 1; i < p.points.size(); ++i)
            cum.push_back(cum.back() + glm::length(p.points[i].position - p.points[i - 1].position));
        const float total = cum.back();
        p.times.clear();
        for (size_t i = 0; i < cum.size(); ++i)
            p.times.push_back(total > 1e-6f ? duration * cum[i] / total : duration * float(i) / float(cum.size() - 1));
        for (size_t i = 1; i < p.times.size(); ++i)
            if (!(p.times[i] > p.times[i - 1]))
                return fail(error, where + "points " + std::to_string(i - 1) + " and " + std::to_string(i) +
                                       " are at the same place; give them a 't'");
    } else {
        return fail(error, where + "either every point has a 't' or none does");
    }
    p.smooth = a.value("smooth", true);
    p.faceMotion = a.value("face_motion", false);
    if (a.contains("riders")) {
        if (!a["riders"].is_array()) return fail(error, where + "'riders' must be an array");
        for (size_t i = 0; i < a["riders"].size(); ++i) {
            const auto& r = a["riders"][i];
            PathRider rider;
            if (!r.is_object() || !r.contains("target") || !parsePathTarget(r["target"], &rider.target, &e))
                return fail(error, where + "rider " + std::to_string(i) + ": " + (e.empty() ? "needs a 'target'" : e));
            if (rider.target.kind == p.target.kind && rider.target.name == p.target.name)
                return fail(error, where + "rider " + std::to_string(i) + " is the path's own target");
            if (r.contains("offset") && !readVec3(r["offset"], &rider.offset))
                return fail(error, where + "rider " + std::to_string(i) + ": 'offset' must be {x, y, z}");
            rider.yaw = r.value("yaw", 0.0f);
            rider.pitch = r.value("pitch", 0.0f);
            p.riders.push_back(rider);
        }
    }
    if (a.contains("cues")) {
        if (!a["cues"].is_array()) return fail(error, where + "'cues' must be an array");
        for (size_t i = 0; i < a["cues"].size(); ++i) {
            const auto& c = a["cues"][i];
            if (!c.is_object() || !c.contains("t") || !c["t"].is_number())
                return fail(error, where + "cue " + std::to_string(i) + " needs 't' (seconds)");
            PathCue cue{c["t"].get<float>(), actionList(c.value("actions", c.value("action", nlohmann::json())))};
            if (cue.time < 0.0f || cue.time > p.duration() + 1e-4f)
                return fail(error, where + "cue " + std::to_string(i) + " at " + std::to_string(cue.time) +
                                       " s is outside the path (0.." + std::to_string(p.duration()) + " s)");
            if (cue.actions.empty()) return fail(error, where + "cue " + std::to_string(i) + " has no 'actions'");
            p.cues.push_back(std::move(cue));
        }
        std::stable_sort(p.cues.begin(), p.cues.end(), [](const PathCue& x, const PathCue& y) { return x.time < y.time; });
    }
    p.onComplete = actionList(a.value("on_complete", nlohmann::json()));
    *out = std::move(p);
    return true;
}

PathPose samplePath(const PathDef& p, float time) {
    const size_t n = p.points.size();
    PathPose out;
    if (n == 0) return out;
    const float t = std::clamp(time, 0.0f, p.duration());
    size_t i = 0;
    while (i + 2 < n && t > p.times[i + 1]) ++i;
    const float span = p.times[i + 1] - p.times[i];
    const float u = span > 0.0f ? std::clamp((t - p.times[i]) / span, 0.0f, 1.0f) : 1.0f;
    const auto at = [&](long k) { return size_t(std::clamp<long>(k, 0, long(n) - 1)); };
    const std::vector<float> yaws = filledYaws(p);
    auto pos = [&](long k) {   // ends extrapolated so the curve does not bend back at the first / last point
        if (k < 0) return 2.0f * p.points[0].position - p.points[std::min<size_t>(1, n - 1)].position;
        if (k >= long(n)) return 2.0f * p.points[n - 1].position - p.points[n - 2].position;
        return p.points[size_t(k)].position;
    };
    if (p.smooth) {
        out.position = catmull(pos(long(i) - 1), pos(long(i)), pos(long(i) + 1), pos(long(i) + 2), u);
        out.yaw = catmull(yaws[at(long(i) - 1)], yaws[i], yaws[i + 1], yaws[at(long(i) + 2)], u);
        out.pitch = catmull(p.points[at(long(i) - 1)].pitch, p.points[i].pitch, p.points[i + 1].pitch,
                            p.points[at(long(i) + 2)].pitch, u);
    } else {
        out.position = glm::mix(p.points[i].position, p.points[i + 1].position, u);
        out.yaw = yaws[i] + (yaws[i + 1] - yaws[i]) * u;
        out.pitch = p.points[i].pitch + (p.points[i + 1].pitch - p.points[i].pitch) * u;
    }
    if (p.faceMotion) {   // unauthored yaw: the direction of travel (held when standing still)
        const float eps = std::max(1e-3f, p.duration() * 1e-3f);
        const float t0 = std::max(0.0f, t - eps), t1 = std::min(p.duration(), t + eps);
        PathDef flat = p;
        flat.faceMotion = false;
        const glm::vec3 d = samplePath(flat, t1).position - samplePath(flat, t0).position;
        if (d.x * d.x + d.z * d.z > 1e-10f) {
            const float facing = glm::degrees(std::atan2(d.x, d.z));
            out.yaw = p.target.kind == "camera" ? 90.0f - facing : facing;
        }
    }
    return out;
}

float pathHeading(const PathDef& p, const PathPose& pose) {
    return p.target.kind == "camera" ? 90.0f - pose.yaw : pose.yaw;
}

PathPose riderPose(const PathPose& base, float headingDeg, const PathRider& r) {
    PathPose out;
    const glm::quat rot = glm::angleAxis(glm::radians(headingDeg), glm::vec3(0.0f, 1.0f, 0.0f));
    out.position = base.position + rot * r.offset;
    const float facing = headingDeg + r.yaw;
    out.yaw = r.target.kind == "camera" ? 90.0f - facing : facing;
    out.pitch = r.pitch;
    return out;
}

bool PathMotion::applyAll(const Active& a, float time, std::string* error) {
    if (!apply_) return fail(error, "this host cannot move path targets");
    const PathPose pose = samplePath(a.def, time);
    std::string e;
    if (!apply_(a.def.target, pose, &e))
        return fail(error, "move_along_path '" + a.def.id + "': target " + targetName(a.def.target) + ": " + e);
    const float heading = pathHeading(a.def, pose);
    for (const auto& r : a.def.riders)
        if (!apply_(r.target, riderPose(pose, heading, r), &e))
            return fail(error, "move_along_path '" + a.def.id + "': rider " + targetName(r.target) + ": " + e);
    return true;
}

bool PathMotion::start(const nlohmann::json& action, std::string* error) {
    Active a;
    if (!parsePath(action, &a.def, error)) return false;
    stop(a.def.id);
    if (!applyAll(a, 0.0f, error)) return false;
    if (emit_) emit_("path_started", {{"id", a.def.id}, {"target", targetName(a.def.target)}, {"duration", a.def.duration()}});
    active_.push_back(std::move(a));
    return true;
}

bool PathMotion::stop(const std::string& id) {
    const auto it = std::find_if(active_.begin(), active_.end(), [&](const Active& a) { return a.def.id == id; });
    if (it == active_.end()) return false;
    active_.erase(it);
    return true;
}

bool PathMotion::running(const std::string& id) const {
    return std::any_of(active_.begin(), active_.end(), [&](const Active& a) { return a.def.id == id; });
}

void PathMotion::tick(float dt) {
    // Actions and events run AFTER the sweep: an action may start or stop paths.
    std::vector<std::pair<nlohmann::json, std::string>> runs;
    std::vector<std::pair<std::string, nlohmann::json>> events;
    std::vector<std::string> done;
    for (auto& a : active_) {
        a.elapsed += std::max(0.0f, dt);
        const float t = std::min(a.elapsed, a.def.duration());
        std::string e;
        if (!applyAll(a, t, &e)) {
            events.push_back({"path_failed", {{"id", a.def.id}, {"error", e}}});
            done.push_back(a.def.id);
            continue;
        }
        while (a.nextCue < a.def.cues.size() && a.def.cues[a.nextCue].time <= a.elapsed + 1e-6f) {
            runs.push_back({a.def.cues[a.nextCue].actions, "path:" + a.def.id});
            events.push_back({"path_cue", {{"id", a.def.id}, {"index", a.nextCue}, {"t", a.def.cues[a.nextCue].time}}});
            ++a.nextCue;
        }
        if (a.elapsed >= a.def.duration()) {
            if (!a.def.onComplete.empty()) runs.push_back({a.def.onComplete, "path:" + a.def.id});
            events.push_back({"path_complete", {{"id", a.def.id}, {"target", targetName(a.def.target)}}});
            done.push_back(a.def.id);
        }
    }
    for (const auto& id : done) stop(id);
    for (const auto& [type, data] : events)
        if (emit_) emit_(type, data);
    for (const auto& [actions, source] : runs)
        if (runActions_) runActions_(actions, source);
}

nlohmann::json PathMotion::status() const {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& a : active_) {
        nlohmann::json riders = nlohmann::json::array();
        for (const auto& r : a.def.riders) riders.push_back(targetName(r.target));
        const PathPose pose = samplePath(a.def, a.elapsed);
        out.push_back({{"id", a.def.id},
                       {"target", targetName(a.def.target)},
                       {"elapsed", a.elapsed},
                       {"duration", a.def.duration()},
                       {"position", {{"x", pose.position.x}, {"y", pose.position.y}, {"z", pose.position.z}}},
                       {"riders", riders},
                       {"cues_fired", a.nextCue},
                       {"cues", a.def.cues.size()}});
    }
    return out;
}

}  // namespace Phyxel::Core
