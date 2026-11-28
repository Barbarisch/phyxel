#include "core/DebrisSceneRecord.h"

#include <nlohmann/json.hpp>

namespace Phyxel::Core {

namespace {
nlohmann::json v3(const glm::vec3& v) { return nlohmann::json::array({v.x, v.y, v.z}); }
nlohmann::json v4(const glm::vec4& v) { return nlohmann::json::array({v.x, v.y, v.z, v.w}); }
bool r3(const nlohmann::json& j, const char* k, glm::vec3& v) {
    if (!j.contains(k) || !j[k].is_array() || j[k].size() != 3) return false;
    for (int i = 0; i < 3; ++i) { if (!j[k][i].is_number()) return false; v[i] = j[k][i].get<float>(); }
    return true;
}
bool r4(const nlohmann::json& j, const char* k, glm::vec4& v) {
    if (!j.contains(k) || !j[k].is_array() || j[k].size() != 4) return false;
    for (int i = 0; i < 4; ++i) { if (!j[k][i].is_number()) return false; v[i] = j[k][i].get<float>(); }
    return true;
}
}  // namespace

std::string serializeDebrisBodies(const std::vector<DebrisBodyRecord>& bodies) {
    nlohmann::json a = nlohmann::json::array();
    for (const auto& b : bodies)
        a.push_back({{"p", v3(b.position)}, {"pp", v3(b.prevPosition)}, {"q", v4(b.rotation)}, {"w", v3(b.angularVel)},
                     {"s", v3(b.scale)}, {"f", b.flags}, {"m", b.material}, {"sl", b.slice}, {"c", v4(b.color)},
                     {"life", b.lifetime}, {"max", b.maxLifetime}});
    return nlohmann::json({{"v", 1}, {"bodies", a}}).dump();
}

bool parseDebrisBodies(const std::string& text, std::vector<DebrisBodyRecord>& out, std::string* error) {
    out.clear();
    if (text.empty()) return true;
    auto fail = [&](const std::string& e) { out.clear(); if (error) *error = e; return false; };
    const nlohmann::json j = nlohmann::json::parse(text, nullptr, false);
    if (j.is_discarded() || !j.is_object()) return fail("not JSON");
    if (j.value("v", 0) != 1) return fail("unknown version");
    if (!j.contains("bodies") || !j["bodies"].is_array()) return fail("no bodies array");
    for (const auto& e : j["bodies"]) {
        DebrisBodyRecord b;
        if (!e.is_object() || !r3(e, "p", b.position) || !r3(e, "pp", b.prevPosition) || !r4(e, "q", b.rotation) ||
            !r3(e, "w", b.angularVel) || !r3(e, "s", b.scale) || !r4(e, "c", b.color) ||
            !e.contains("f") || !e["f"].is_number_unsigned() || !e.contains("m") || !e["m"].is_string() ||
            !e.contains("sl") || !e["sl"].is_number_unsigned() || !e.contains("life") || !e["life"].is_number() ||
            !e.contains("max") || !e["max"].is_number())
            return fail("malformed body " + std::to_string(out.size()));
        b.flags = e["f"].get<uint32_t>(); b.material = e["m"].get<std::string>(); b.slice = e["sl"].get<uint32_t>();
        b.lifetime = e["life"].get<float>(); b.maxLifetime = e["max"].get<float>();
        out.push_back(std::move(b));
    }
    return true;
}

}  // namespace Phyxel::Core
