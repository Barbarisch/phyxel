#include "core/Decals.h"

#include <cstdio>

#include "core/KinematicVoxelManager.h"
#include "core/MaterialRegistry.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <glm/gtc/matrix_transform.hpp>

namespace Phyxel::Core {

namespace {
const char* kPrefix = "decal:";

bool readVec3(const nlohmann::json& j, const char* key, glm::vec3& out, std::string& error) {
    if (!j.contains(key)) return true;
    const auto& v = j[key];
    if (!v.is_object() || !v.contains("x") || !v.contains("y") || !v.contains("z") || !v["x"].is_number() ||
        !v["y"].is_number() || !v["z"].is_number()) {
        error = std::string("'") + key + "' must be {x, y, z} numbers";
        return false;
    }
    out = {v["x"].get<float>(), v["y"].get<float>(), v["z"].get<float>()};
    return true;
}

bool readPair(const nlohmann::json& j, const char* key, glm::vec2& out, std::string& error) {
    if (!j.contains(key)) return true;
    const auto& v = j[key];
    if (!v.is_array() || v.size() != 2 || !v[0].is_number() || !v[1].is_number()) {
        error = std::string("'uv.") + key + "' must be [u, v] numbers";
        return false;
    }
    out = {v[0].get<float>(), v[1].get<float>()};
    return true;
}
}  // namespace

bool parseDecal(const nlohmann::json& j, DecalDef& d, std::string& error) {
    if (!j.is_object()) return error = "a decal must be an object", false;
    d = DecalDef{};
    d.id = j.value("id", std::string());
    if (d.id.empty()) return error = "decal needs an 'id'", false;
    auto fail = [&](const std::string& why) {
        error = "decal '" + d.id + "': " + why;
        return false;
    };
    d.material = j.value("material", std::string());
    if (d.material.empty()) return fail("needs a 'material' (its +Z face texture is the image)");
    if (!j.contains("position")) return fail("needs a 'position'");
    std::string e;
    if (!readVec3(j, "position", d.position, e) || !readVec3(j, "normal", d.normal, e)) return fail(e);
    if (glm::length(d.normal) < 1e-4f) return fail("'normal' must not be zero");
    d.normal = glm::normalize(d.normal);
    if (j.contains("size")) {
        const auto& s = j["size"];
        if (!s.is_object() || !s.contains("w") || !s.contains("h") || !s["w"].is_number() || !s["h"].is_number())
            return fail("'size' must be {w, h} in metres");
        d.size = {s.value("w", 1.0f), s.value("h", 1.0f)};
    }
    if (!(d.size.x > 0.0f && d.size.y > 0.0f) || d.size.x > 256.0f || d.size.y > 256.0f)
        return fail("'size' w and h must be in (0, 256] metres");
    if (j.contains("spin")) {
        if (!j["spin"].is_number()) return fail("'spin' must be degrees");
        d.spinDegrees = j["spin"].get<float>();
    }
    if (j.contains("uv")) {
        const auto& uv = j["uv"];
        if (!uv.is_object()) return fail("'uv' must be {offset, scale}");
        if (!readPair(uv, "offset", d.uvOffset, e) || !readPair(uv, "scale", d.uvScale, e)) return fail(e);
        if (d.uvScale.x == 0.0f || d.uvScale.y == 0.0f) return fail("'uv.scale' must not be zero");
    }
    if (j.contains("tint")) {
        const std::string t = j["tint"].is_string() ? j["tint"].get<std::string>() : std::string();
        unsigned v = 0;
        if (t.size() != 7 || t[0] != '#' || std::sscanf(t.c_str() + 1, "%6x", &v) != 1)
            return fail("'tint' must be \"#rrggbb\"");
        d.tint = v;
    }
    if (j.contains("depthBias")) {
        if (!j["depthBias"].is_number()) return fail("'depthBias' must be metres");
        d.depthBias = j["depthBias"].get<float>();
        if (d.depthBias < 0.0f || d.depthBias > 0.5f) return fail("'depthBias' must be in [0, 0.5] metres");
    }
    if (j.contains("blend")) {
        const std::string b = j["blend"].is_string() ? j["blend"].get<std::string>() : std::string();
        if (b != "normal" && b != "multiply") return fail("'blend' must be \"normal\" or \"multiply\"");
        d.multiply = b == "multiply";
    }
    if (j.contains("opacity")) {
        if (!j["opacity"].is_number()) return fail("'opacity' must be a number in [0, 1]");
        d.opacity = j["opacity"].get<float>();
        if (!(d.opacity >= 0.0f && d.opacity <= 1.0f)) return fail("'opacity' must be in [0, 1]");
        if (!d.multiply) return fail("'opacity' needs \"blend\": \"multiply\" (a normal decal's strength is its "
                                     "material alpha)");
    }
    return true;
}

glm::mat4 decalTransform(const DecalDef& d) {
    const glm::vec3 z = glm::normalize(d.normal);
    // Local +Y is "up" on the image: world up projected onto the plane; for a floor / ceiling decal, world -Z (north
    // at the top of the image when seen from above).
    glm::vec3 ref = std::abs(z.y) > 0.999f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    glm::vec3 x = glm::normalize(glm::cross(ref, z));
    glm::vec3 y = glm::cross(z, x);
    const float a = glm::radians(d.spinDegrees);
    const glm::vec3 xs = std::cos(a) * x + std::sin(a) * y;
    const glm::vec3 ys = -std::sin(a) * x + std::cos(a) * y;
    glm::mat4 m(1.0f);
    m[0] = glm::vec4(xs, 0.0f);
    m[1] = glm::vec4(ys, 0.0f);
    m[2] = glm::vec4(z, 0.0f);
    m[3] = glm::vec4(d.position + z * d.depthBias, 1.0f);
    return m;
}

std::string decalObjectPrefix(const std::string& id) { return std::string(kPrefix) + id + "_"; }

namespace {
DecalSolidQuery& solidQuery() { static DecalSolidQuery q; return q; }
std::string fmtPoint(const glm::vec3& p) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "(%.4f, %.4f, %.4f)", p.x, p.y, p.z);
    return buf;
}
}  // namespace

void setDecalSolidQuery(DecalSolidQuery query) { solidQuery() = std::move(query); }

std::string decalPlacementProblem(const DecalDef& d) {
    if (const auto& solid = solidQuery()) {
        const glm::vec3 n = glm::normalize(d.normal);
        const glm::vec3 centre = d.position + n * d.depthBias;
        if (solid(centre)) {
            // Walk out along the normal (1/64 m steps, up to 1 m) to the first open point: where the surface is.
            std::string hint = "no open space within 1 m along its normal - check the normal's direction";
            for (int i = 1; i <= 64; ++i) {
                const glm::vec3 p = d.position + n * (float(i) / 64.0f);
                if (!solid(p)) {
                    // p is the first open point (1/64 m steps): on, or within 1/64 m past, the face.
                    hint = "the nearest open point along its normal is " + fmtPoint(p) +
                           " - put \"position\" on the face (a voxel's top is its min corner + 0.125)";
                    break;
                }
            }
            return "decal '" + d.id + "': its centre " + fmtPoint(centre) +
                   " is inside solid geometry, where it can never be seen; " + hint;
        }
    }
    return {};
}

bool addDecal(KinematicVoxelManager& kvm, const DecalDef& d, std::string& error) {
    auto& reg = MaterialRegistry::instance();
    if (!reg.getMaterial(d.material)) return error = "decal '" + d.id + "': unknown material " + d.material, false;
    if (std::string why = decalPlacementProblem(d); !why.empty()) return error = std::move(why), false;
    removeDecal(kvm, d.id);
    KinematicFaceData f{};
    f.localPosition = glm::vec3(0.0f);
    f.scale = glm::vec3(d.size.x, d.size.y, 0.0f);   // the +Z face of a zero-depth box: the quad, at local z = 0
    f.uvOffset = d.uvOffset;
    f.uvScale = d.uvScale;
    f.textureIndex = reg.getTextureIndex(d.material, 0);
    const MaterialDef* md = reg.getMaterial(d.material);
    // A see-through material (alpha < 1) makes a SOFT decal: the face carries the material alpha like every other
    // kinematic face, so it is drawn in the see-through pass with the texture's alpha as coverage (feedback
    // EndarSpire2 2026-12-27: decals were alpha-masked only - this bit was never set on decal faces).
    f.faceId = 0u | ((d.tint & KINEMATIC_FACE_TINT_MASK) << 3) | (md && md->emissive ? KINEMATIC_FACE_EMISSIVE_BIT : 0u)
             | (md ? (kinematicFaceAlpha4(md->alpha) << KINEMATIC_FACE_ALPHA_SHIFT) : 0u);
    // A multiply decal's coverage word is its OPACITY (0 = full): it is drawn only by the multiply step, never by the
    // opaque or see-through passes, so the material alpha does not apply (the texture alpha still masks it).
    if (d.multiply)
        f.faceId = 0u | ((d.tint & KINEMATIC_FACE_TINT_MASK) << 3)
                 | (kinematicFaceAlpha4(std::max(d.opacity, 1.0f / 32.0f)) << KINEMATIC_FACE_ALPHA_SHIFT);
    const glm::vec3 half(d.size.x * 0.5f, d.size.y * 0.5f, 0.0f);
    kvm.addFaces(std::string(kPrefix) + d.id, {f}, decalTransform(d), -half, half, d.multiply);
    return true;
}

bool removeDecal(KinematicVoxelManager& kvm, const std::string& id) {
    const std::string prefix = decalObjectPrefix(id);
    std::vector<std::string> doomed;
    for (const auto& [oid, obj] : kvm.getObjects())
        if (oid.rfind(prefix, 0) == 0) doomed.push_back(oid);
    for (const auto& oid : doomed) kvm.remove(oid);
    return !doomed.empty();
}

size_t clearDecals(KinematicVoxelManager& kvm) {
    std::vector<std::string> doomed;
    for (const auto& [oid, obj] : kvm.getObjects())
        if (oid.rfind(kPrefix, 0) == 0) doomed.push_back(oid);
    for (const auto& oid : doomed) kvm.remove(oid);
    return doomed.size();
}

nlohmann::json listDecals(const KinematicVoxelManager& kvm) {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& [oid, obj] : kvm.getObjects()) {
        if (oid.rfind(kPrefix, 0) != 0 || obj.faces.empty()) continue;
        std::string id = oid.substr(std::char_traits<char>::length(kPrefix));
        id = id.substr(0, id.rfind('_'));
        const glm::mat4& m = obj.currentTransform;
        const auto& f = obj.faces.front();
        out.push_back({{"id", id},
                       {"object", oid},
                       {"position", {{"x", m[3].x}, {"y", m[3].y}, {"z", m[3].z}}},
                       {"normal", {{"x", m[2].x}, {"y", m[2].y}, {"z", m[2].z}}},
                       {"size", {{"w", f.scale.x}, {"h", f.scale.y}}},
                       {"texture", f.textureIndex},
                       {"visible", obj.visible}});
    }
    return out;
}

nlohmann::json decalCommand(KinematicVoxelManager* kvm, const std::string& op, const nlohmann::json& params) {
    if (!kvm) return {{"success", false}, {"error", "this host has no kinematic renderer (decals unavailable)"}};
    if (op == "list") {
        auto list = listDecals(*kvm);
        return {{"success", true}, {"count", list.size()}, {"decals", std::move(list)}};
    }
    if (op == "add") {
        DecalDef d;
        std::string why;
        if (!parseDecal(params, d, why) || !addDecal(*kvm, d, why)) return {{"success", false}, {"error", why}};
        return {{"success", true}, {"id", d.id}};
    }
    if (op == "remove") {
        const std::string id = params.value("id", std::string());
        if (id.empty()) return {{"success", false}, {"error", "id required"}};
        if (!removeDecal(*kvm, id)) return {{"success", false}, {"error", "no decal '" + id + "'"}};
        return {{"success", true}, {"id", id}};
    }
    return {{"success", false}, {"error", "unknown decal op " + op}};
}

}  // namespace Phyxel::Core
