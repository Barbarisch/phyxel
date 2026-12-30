#include "core/PathMotion.h"

#include "core/Props.h"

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

bool cameraTrackToPath(const nlohmann::json& track, nlohmann::json* path, std::string* error) {
    const std::string id = track.value("id", std::string("camera_track"));
    const std::string where = "play_camera_track '" + id + "': ";
    if (!track.contains("keyframes") || !track["keyframes"].is_array() || track["keyframes"].size() < 2)
        return fail(error, where + "needs 'keyframes' with at least 2 entries");
    const std::string interp = track.value("interpolation", std::string("cubic"));
    if (interp != "cubic" && interp != "linear")
        return fail(error, where + "'interpolation' must be \"cubic\" or \"linear\"");
    nlohmann::json pts = nlohmann::json::array();
    for (size_t i = 0; i < track["keyframes"].size(); ++i) {
        const auto& k = track["keyframes"][i];
        if (!k.is_object() || !k.contains("time") || !k["time"].is_number())
            return fail(error, where + "keyframe " + std::to_string(i) + " needs 'time' (seconds)");
        nlohmann::json q = {{"t", k["time"]}};
        for (const char* f : {"position", "yaw", "pitch", "fov"})
            if (k.contains(f)) q[f] = k[f];
        pts.push_back(std::move(q));
    }
    *path = {{"type", "move_along_path"}, {"id", id}, {"target", "camera"}, {"points", pts},
             {"smooth", interp == "cubic"}};
    for (const char* f : {"on_complete", "cues"})
        if (track.contains(f)) (*path)[f] = track[f];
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
        if (q.contains("fov")) {
            if (!q["fov"].is_number() || q["fov"].get<float>() <= 0.0f || q["fov"].get<float>() >= 180.0f)
                return fail(error, where + "point " + std::to_string(i) + ": 'fov' must be degrees in (0, 180)");
            pose.fov = q["fov"].get<float>();
        } else if (i > 0) {
            pose.fov = p.points.back().fov;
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
            const std::string at = where + "rider " + std::to_string(i) + ": ";
            for (const char* key : {"seat", "clip", "end_clip"})
                if (r.contains(key) && !r[key].is_string()) return fail(error, at + "'" + key + "' must be a name");
            rider.seat = r.value("seat", std::string());
            rider.clip = r.value("clip", std::string());
            rider.endClip = r.value("end_clip", std::string());
            if (r.contains("lead")) {
                if (!r["lead"].is_number()) return fail(error, at + "'lead' must be metres along the path");
                rider.lead = true;
                rider.leadDistance = r["lead"].get<float>();
            }
            if (rider.lead && !rider.seat.empty())
                return fail(error, at + "give either a 'seat' or a 'lead', not both");
            if (!rider.seat.empty() && p.target.kind != "prop")
                return fail(error, at + "a 'seat' needs a path that moves a prop (target prop:<id>)");
            if ((!rider.clip.empty() || !rider.endClip.empty()) && rider.target.kind != "npc")
                return fail(error, at + "'clip' / 'end_clip': only an npc rider plays clips");
            if (rider.lead && rider.endClip.empty() && rider.target.kind == "npc") rider.endClip = "idle";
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
    {   // field of view: eased like the rest when smooth, linear otherwise; unset (<= 0) at either end = keep
        const float f0 = p.points[i].fov, f1 = p.points[i + 1].fov;
        if (f0 > 0.0f && f1 > 0.0f) {
            const float e = p.smooth ? u * u * (3.0f - 2.0f * u) : u;
            out.fov = f0 + (f1 - f0) * e;
        } else {
            out.fov = f0;
        }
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

PathPose PathMotion::leadPose(const Active& a, float time, const PathPose& base, float heading,
                              const PathRider& r) const {
    const auto& T = a.arcT;
    const auto& D = a.arcD;
    const auto& P = a.arcP;
    if (T.size() < 2) return riderPose(base, heading, r);
    // distance travelled at `time`, then the point leadDistance further along the road
    size_t k = size_t(std::upper_bound(T.begin(), T.end(), time) - T.begin());
    k = std::clamp<size_t>(k, 1, T.size() - 1);
    const float ft = T[k] > T[k - 1] ? std::clamp((time - T[k - 1]) / (T[k] - T[k - 1]), 0.0f, 1.0f) : 1.0f;
    const float d = D[k - 1] + (D[k] - D[k - 1]) * ft + r.leadDistance;
    auto flatDir = [&](size_t i, size_t j) {
        glm::vec3 v = P[j] - P[i];
        v.y = 0.0f;
        return v;
    };
    auto endDir = [&](bool atStart) {   // the first / last non-zero horizontal step
        if (atStart) {
            for (size_t i = 1; i < P.size(); ++i)
                if (glm::length(flatDir(0, i)) > 1e-4f) return glm::normalize(flatDir(0, i));
        } else {
            for (size_t i = P.size() - 1; i-- > 0;)
                if (glm::length(flatDir(i, P.size() - 1)) > 1e-4f) return glm::normalize(flatDir(i, P.size() - 1));
        }
        const float h = glm::radians(heading);
        return glm::vec3(std::sin(h), 0.0f, std::cos(h));
    };
    glm::vec3 pos, dir;
    if (d <= 0.0f) {
        dir = endDir(true);
        pos = P.front() + dir * d;
    } else if (d >= D.back()) {
        dir = endDir(false);
        pos = P.back() + dir * (d - D.back());
    } else {
        size_t j = size_t(std::upper_bound(D.begin(), D.end(), d) - D.begin());
        j = std::clamp<size_t>(j, 1, D.size() - 1);
        const float fd = D[j] > D[j - 1] ? (d - D[j - 1]) / (D[j] - D[j - 1]) : 0.0f;
        pos = glm::mix(P[j - 1], P[j], fd);
        dir = flatDir(j - 1, j);
        dir = glm::length(dir) > 1e-6f ? glm::normalize(dir) : endDir(false);
    }
    PathPose at;
    at.position = pos;
    return riderPose(at, glm::degrees(std::atan2(dir.x, dir.z)), r);
}

bool PathMotion::applyAll(const Active& a, float time, std::string* error) {
    if (!apply_) return fail(error, "this host cannot move path targets");
    const PathPose pose = samplePath(a.def, time);
    std::string e;
    if (!apply_(a.def.target, pose, &e))
        return fail(error, "move_along_path '" + a.def.id + "': target " + targetName(a.def.target) + ": " + e);
    const float heading = pathHeading(a.def, pose);
    for (const auto& r : a.def.riders) {
        const PathPose rp = r.lead ? leadPose(a, time, pose, heading, r) : riderPose(pose, heading, r);
        if (!apply_(r.target, rp, &e))
            return fail(error, "move_along_path '" + a.def.id + "': rider " + targetName(r.target) + ": " + e);
    }
    return true;
}

void PathMotion::runRiderClips(const Active& a, bool atEnd) {
    if (!runActions_) return;
    nlohmann::json actions = nlohmann::json::array();
    for (const auto& r : a.def.riders) {
        const std::string& clip = atEnd ? r.endClip : r.clip;
        if (r.target.kind == "npc" && !clip.empty())
            actions.push_back({{"type", "play_npc_animation"}, {"name", r.target.name}, {"clip", clip}});
    }
    if (!actions.empty()) runActions_(actions, "path:" + a.def.id);
}

bool PathMotion::start(const nlohmann::json& action, std::string* error) {
    Active a;
    if (!parsePath(action, &a.def, error)) return false;
    for (auto& r : a.def.riders) {   // seats are the prop's, known only now
        if (r.seat.empty()) continue;
        PropSeat seat;
        std::string known;
        if (!findPropSeat(a.def.target.name, r.seat, &seat, &known))
            return fail(error, "move_along_path '" + a.def.id + "': prop '" + a.def.target.name + "' has no seat '" +
                                   r.seat + "' (" + (known.empty() ? "it declares no seats" : "seats: " + known) + ")");
        r.offset += seat.offset;
        r.yaw += seat.yaw;
        if (r.clip.empty()) r.clip = seat.clip;
    }
    if (std::any_of(a.def.riders.begin(), a.def.riders.end(), [](const PathRider& r) { return r.lead; })) {
        const int n = std::clamp(int(a.def.duration() * 60.0f), 64, 4000);
        for (int i = 0; i <= n; ++i) {
            const float t = a.def.duration() * float(i) / float(n);
            const glm::vec3 p = samplePath(a.def, t).position;
            a.arcD.push_back(a.arcP.empty() ? 0.0f : a.arcD.back() + glm::length(p - a.arcP.back()));
            a.arcT.push_back(t);
            a.arcP.push_back(p);
        }
    }
    for (const auto& r : a.def.riders)
        if (!r.seat.empty())
            if (const Seated* h = seatHolder(a.def.target.name, r.seat); h && h->npc != r.target.name)
                return fail(error, "move_along_path '" + a.def.id + "': seat '" + r.seat + "' of '" + a.def.target.name +
                                       "' is taken by '" + h->npc + "'");
    stop(a.def.id);
    if (!applyAll(a, 0.0f, error)) return false;
    for (const auto& r : a.def.riders) {   // seated riders stay seated after the path (held every tick)
        if (r.seat.empty()) continue;
        seated_.erase(std::remove_if(seated_.begin(), seated_.end(), [&](const Seated& s) { return s.npc == r.target.name; }),
                      seated_.end());
        seated_.push_back({r.target.name, a.def.target.name, r.seat, r});
    }
    runRiderClips(a, false);
    if (emit_) emit_("path_started", {{"id", a.def.id}, {"target", targetName(a.def.target)}, {"duration", a.def.duration()}});
    active_.push_back(std::move(a));
    return true;
}

bool PathMotion::stop(const std::string& id) {
    const auto it = std::find_if(active_.begin(), active_.end(), [&](const Active& a) { return a.def.id == id; });
    if (it == active_.end()) return false;
    const Active a = *it;
    active_.erase(it);
    runRiderClips(a, true);
    return true;
}

std::vector<std::string> PathMotion::setPaused(const std::string& id, bool paused) {
    std::vector<std::string> changed;
    for (auto& a : active_)
        if ((id == "*" || a.def.id == id) && a.paused != paused) {
            a.paused = paused;
            changed.push_back(a.def.id);
        }
    return changed;
}

bool PathMotion::drivesCamera(const std::vector<std::string>& ids) const {
    for (const auto& a : active_) {
        if (std::find(ids.begin(), ids.end(), a.def.id) == ids.end()) continue;
        if (a.def.target.kind == "camera") return true;
        for (const auto& r : a.def.riders)
            if (r.target.kind == "camera") return true;
    }
    return false;
}

const PathMotion::Seated* PathMotion::seatHolder(const std::string& prop, const std::string& seat) const {
    for (const auto& s : seated_)
        if (s.prop == prop && s.seat == seat) return &s;
    return nullptr;
}

bool PathMotion::takeSeat(const nlohmann::json& a, std::string* error) {
    const std::string name = a.value("name", a.value("npc", std::string()));
    const std::string prop = a.value("prop", std::string()), seatId = a.value("seat", std::string());
    if (name.empty() || prop.empty() || seatId.empty()) return fail(error, "take_seat: needs 'name', 'prop' and 'seat'");
    PropSeat seat;
    std::string known;
    if (!findPropSeat(prop, seatId, &seat, &known))
        return fail(error, "take_seat: prop '" + prop + "' has no seat '" + seatId + "' (" +
                               (known.empty() ? "it declares no seats" : "seats: " + known) + ")");
    if (const Seated* h = seatHolder(prop, seatId); h && h->npc != name)
        return fail(error, "take_seat: seat '" + seatId + "' of '" + prop + "' is taken by '" + h->npc + "'");
    if (!propPose_ || !apply_) return fail(error, "take_seat: this host cannot seat characters");
    glm::vec3 pos;
    float yaw = 0.0f;
    if (!propPose_(prop, &pos, &yaw)) return fail(error, "take_seat: no prop '" + prop + "'");
    PathRider r;
    r.target = {"npc", name};
    r.offset = seat.offset;
    r.yaw = seat.yaw;
    PathPose base;
    base.position = pos;
    std::string e;
    if (!apply_(r.target, riderPose(base, yaw, r), &e)) return fail(error, "take_seat: " + e);
    seated_.erase(std::remove_if(seated_.begin(), seated_.end(), [&](const Seated& s) { return s.npc == name; }),
                  seated_.end());
    seated_.push_back({name, prop, seatId, r});
    const std::string clip = a.value("clip", seat.clip);
    if (!clip.empty() && runActions_)
        runActions_(nlohmann::json::array({{{"type", "play_npc_animation"}, {"name", name}, {"clip", clip}}}),
                    "take_seat");
    return true;
}

bool PathMotion::leaveSeat(const nlohmann::json& a, std::string* error) {
    const std::string name = a.value("name", a.value("npc", std::string()));
    const auto it = std::find_if(seated_.begin(), seated_.end(), [&](const Seated& s) { return s.npc == name; });
    if (it == seated_.end()) return fail(error, "leave_seat: '" + name + "' is not seated");
    float yaw = it->rider.yaw;
    glm::vec3 pp;
    float py = 0.0f;
    if (propPose_ && propPose_(it->prop, &pp, &py)) yaw += py;
    const PathTarget target = it->rider.target;
    seated_.erase(it);
    if (a.contains("position")) {
        PathPose pose;
        if (!readVec3(a["position"], &pose.position)) return fail(error, "leave_seat: 'position' must be {x, y, z}");
        pose.yaw = a.contains("yaw") && a["yaw"].is_number() ? a["yaw"].get<float>() : yaw;
        std::string e;
        if (apply_ && !apply_(target, pose, &e)) return fail(error, "leave_seat: " + e);
    }
    const std::string clip = a.value("clip", std::string("idle"));
    if (!clip.empty() && runActions_)
        runActions_(nlohmann::json::array({{{"type", "play_npc_animation"}, {"name", name}, {"clip", clip}}}),
                    "leave_seat");
    return true;
}

void PathMotion::holdSeated(std::vector<std::pair<std::string, nlohmann::json>>* events) {
    if (!propPose_ || !apply_) return;
    std::vector<std::string> lost;
    for (const auto& s : seated_) {
        glm::vec3 pos;
        float yaw = 0.0f;
        std::string e;
        PathPose base;
        if (propPose_(s.prop, &pos, &yaw)) {
            base.position = pos;
            if (apply_(s.rider.target, riderPose(base, yaw, s.rider), &e)) continue;
        } else {
            e = "no prop '" + s.prop + "'";
        }
        events->push_back({"seat_lost", {{"npc", s.npc}, {"prop", s.prop}, {"seat", s.seat}, {"error", e}}});
        lost.push_back(s.npc);
    }
    for (const auto& n : lost)
        seated_.erase(std::remove_if(seated_.begin(), seated_.end(), [&](const Seated& s) { return s.npc == n; }),
                      seated_.end());
}

nlohmann::json PathMotion::seatedStatus() const {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& s : seated_) out.push_back({{"npc", s.npc}, {"prop", s.prop}, {"seat", s.seat}});
    return out;
}

void PathMotion::erase(const std::string& id) {
    const auto it = std::find_if(active_.begin(), active_.end(), [&](const Active& a) { return a.def.id == id; });
    if (it != active_.end()) active_.erase(it);
}

bool PathMotion::running(const std::string& id) const {
    return std::any_of(active_.begin(), active_.end(), [&](const Active& a) { return a.def.id == id; });
}

void PathMotion::tick(float dt) {
    // Actions and events run AFTER the sweep: an action may start or stop paths.
    std::vector<std::pair<nlohmann::json, std::string>> runs;
    std::vector<std::pair<std::string, nlohmann::json>> events;
    std::vector<std::string> done, failed;
    for (auto& a : active_) {
        if (a.paused) continue;   // neither advances nor applies: its target and riders are free until resume
        a.elapsed += std::max(0.0f, dt);
        const float t = std::min(a.elapsed, a.def.duration());
        std::string e;
        if (!applyAll(a, t, &e)) {
            events.push_back({"path_failed", {{"id", a.def.id}, {"error", e}}});
            failed.push_back(a.def.id);
            continue;
        }
        while (a.nextCue < a.def.cues.size() && a.def.cues[a.nextCue].time <= a.elapsed + 1e-6f) {
            runs.push_back({a.def.cues[a.nextCue].actions, "path:" + a.def.id});
            events.push_back({"path_cue", {{"id", a.def.id}, {"index", a.nextCue}, {"t", a.def.cues[a.nextCue].time}}});
            ++a.nextCue;
        }
        if (a.elapsed >= a.def.duration()) {
            nlohmann::json ends = nlohmann::json::array();
            for (const auto& r : a.def.riders)
                if (r.target.kind == "npc" && !r.endClip.empty())
                    ends.push_back({{"type", "play_npc_animation"}, {"name", r.target.name}, {"clip", r.endClip}});
            if (!ends.empty()) runs.push_back({ends, "path:" + a.def.id});
            if (!a.def.onComplete.empty()) runs.push_back({a.def.onComplete, "path:" + a.def.id});
            events.push_back({"path_complete", {{"id", a.def.id}, {"target", targetName(a.def.target)}}});
            done.push_back(a.def.id);
        }
    }
    for (const auto& id : done) erase(id);
    for (const auto& id : failed) erase(id);
    holdSeated(&events);   // seated NPCs follow their prop (moved above or standing still)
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
                       {"cues", a.def.cues.size()},
                       {"paused", a.paused}});
    }
    return out;
}

}  // namespace Phyxel::Core
