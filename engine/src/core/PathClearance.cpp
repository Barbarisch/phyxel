#include "core/PathClearance.h"

#include <algorithm>
#include <cmath>
#include <map>

namespace Phyxel::Core {

namespace {
bool readVec(const nlohmann::json& j, glm::vec3* out) {
    if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
        *out = {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
        return true;
    }
    if (j.is_object() && j.contains("x") && j.contains("y") && j.contains("z") && j["x"].is_number() &&
        j["y"].is_number() && j["z"].is_number()) {
        *out = {j["x"].get<float>(), j["y"].get<float>(), j["z"].get<float>()};
        return true;
    }
    return false;
}
}   // namespace

bool parsePathBody(const nlohmann::json& j, PathBody* out, std::string* error) {
    auto fail = [&](const std::string& m) { if (error) *error = "path body: " + m; return false; };
    if (!j.is_object()) return fail("must be an object {radius, min_y, max_y, offset?}");
    PathBody b;
    for (auto it = j.begin(); it != j.end(); ++it) {
        const std::string& k = it.key();
        if (k == "radius" || k == "min_y" || k == "max_y") {
            if (!it->is_number()) return fail("'" + k + "' must be a number");
        } else if (k == "offset") {
            if (!readVec(*it, &b.offset)) return fail("'offset' must be {x,y,z} or [x,y,z]");
        } else {
            return fail("unknown field '" + k + "' (radius, min_y, max_y, offset)");
        }
    }
    b.radius = j.value("radius", b.radius);
    b.minY = j.value("min_y", b.minY);
    b.maxY = j.value("max_y", b.maxY);
    if (!(b.radius > 0.0f)) return fail("'radius' must be > 0");
    if (!(b.maxY > b.minY)) return fail("'max_y' must be above 'min_y'");
    *out = b;
    return true;
}

nlohmann::json checkPathClearance(const PathDef& path, const PathBody& body, float sampleHz,
                                  const std::function<bool(const glm::ivec3&)>& solid,
                                  const std::function<std::string(const glm::ivec3&)>& ownerOf) {
    sampleHz = std::clamp(sampleHz, 0.1f, 120.0f);
    const float duration = path.duration();
    const int count = std::max(2, int(std::floor(duration * sampleHz + 1e-4f)) + 1);
    const float step = count > 1 ? duration / float(count - 1) : 0.0f;

    // Body sample points in the body frame (+Z forward): axis + 8 around, every 0.25 m of height.
    std::vector<glm::vec3> local;
    const int layers = std::max(1, int(std::ceil((body.maxY - body.minY) / 0.25f)));
    for (int l = 0; l <= layers; ++l) {
        const float y = body.minY + (body.maxY - body.minY) * float(l) / float(layers);
        local.push_back(body.offset + glm::vec3(0.0f, y, 0.0f));
        for (int a = 0; a < 8; ++a) {
            const float ang = float(a) * 0.785398163f;
            local.push_back(body.offset + glm::vec3(std::sin(ang) * body.radius, y, std::cos(ang) * body.radius));
        }
    }

    nlohmann::json ranges = nlohmann::json::array();
    std::map<std::string, int> objects;
    nlohmann::json first, last;
    int hits = 0;
    float runStart = -1.0f, prevT = 0.0f;
    for (int i = 0; i < count; ++i) {
        const float t = std::min(duration, step * float(i));
        const PathPose pose = samplePath(path, t);
        const float heading = glm::radians(pathHeading(path, pose));
        const float c = std::cos(heading), s = std::sin(heading);
        bool hit = false;
        glm::ivec3 cell(0);
        glm::vec3 where(0.0f);
        for (const glm::vec3& p : local) {
            // turn about +Y by the heading (+Z forward at 0, as PathMotion's riderPose)
            const glm::vec3 w = pose.position + glm::vec3(p.x * c + p.z * s, p.y, -p.x * s + p.z * c);
            const glm::ivec3 v(glm::floor(w * 8.0f));
            if (solid(v)) { hit = true; cell = v; where = w; break; }
        }
        if (hit) {
            ++hits;
            const std::string owner = ownerOf ? ownerOf(cell) : std::string();
            if (!owner.empty()) ++objects[owner];
            nlohmann::json rec = {{"t", t}, {"x", where.x}, {"y", where.y}, {"z", where.z},
                                  {"voxel", {cell.x, cell.y, cell.z}}, {"object", owner}};
            if (first.is_null()) first = rec;
            last = rec;
            if (runStart < 0.0f) runStart = t;
        } else if (runStart >= 0.0f) {
            ranges.push_back({{"t0", runStart}, {"t1", prevT}});
            runStart = -1.0f;
        }
        prevT = t;
    }
    if (runStart >= 0.0f) ranges.push_back({{"t0", runStart}, {"t1", prevT}});

    nlohmann::json objs = nlohmann::json::array();
    for (const auto& [name, n] : objects) objs.push_back({{"name", name}, {"samples", n}});
    return {{"samples", count}, {"sample_hz", sampleHz}, {"duration", duration}, {"collision_samples", hits},
            {"clear", hits == 0}, {"ranges", ranges}, {"first_collision", first}, {"last_collision", last},
            {"objects", objs},
            {"body", {{"radius", body.radius}, {"min_y", body.minY}, {"max_y", body.maxY},
                      {"offset", {body.offset.x, body.offset.y, body.offset.z}}}}};
}

} // namespace Phyxel::Core
