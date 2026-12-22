#include "graphics/SceneLights.h"

#include "graphics/LightManager.h"
#include "core/GameDefinitionLoader.h"
#include "utils/Logger.h"

#include <glm/glm.hpp>
#include <cmath>

namespace Phyxel {
namespace Graphics {
namespace SceneLights {

namespace {

std::vector<int> s_applied;

glm::vec3 vec3(const nlohmann::json& v) { return {v["x"].get<float>(), v["y"].get<float>(), v["z"].get<float>()}; }

bool readColor(const nlohmann::json& c, glm::vec3& out) {
    if (c.is_array() && c.size() == 3 && c[0].is_number() && c[1].is_number() && c[2].is_number()) {
        out = {c[0].get<float>(), c[1].get<float>(), c[2].get<float>()};
        return true;
    }
    if (c.is_object() && c.contains("r") && c.contains("g") && c.contains("b")) {
        out = {c.value("r", 1.0f), c.value("g", 1.0f), c.value("b", 1.0f)};
        return true;
    }
    return false;
}

constexpr float kPi = 3.14159265358979f;

}  // namespace

std::string validate(const nlohmann::json& lights) { return Core::GameDefinitionLoader::validateLights(lights); }

int apply(const nlohmann::json& lights, LightManager& manager, std::string* error) {
    for (int id : s_applied) manager.removeLight(id);
    s_applied.clear();
    if (lights.is_null() || (lights.is_array() && lights.empty())) return 0;
    if (std::string bad = validate(lights); !bad.empty()) {
        if (error) *error = bad;
        LOG_WARN("SceneLights", "Scene lights not applied: {}", bad);
        return 0;
    }
    for (const auto& l : lights) {
        const std::string name = l["id"];
        glm::vec3 color(1.0f);
        if (l.contains("color")) readColor(l["color"], color);
        int lightId = -1;
        if (l.value("type", std::string("point")) == "spot") {
            SpotLight s;
            s.name = name;
            s.position = vec3(l["position"]);
            s.direction = l.contains("direction") ? glm::normalize(vec3(l["direction"])) : glm::vec3(0, -1, 0);
            s.color = color;
            s.intensity = l.value("intensity", 1.0f);
            s.radius = l.value("radius", 20.0f);
            s.innerCone = std::cos(l.value("innerConeDeg", 25.0f) * kPi / 180.0f);
            s.outerCone = std::cos(l.value("outerConeDeg", 37.0f) * kPi / 180.0f);
            s.enabled = l.value("enabled", true);
            lightId = manager.addSpotLight(LightSource::Scene, s);
        } else {
            PointLight p;
            p.name = name;
            p.position = vec3(l["position"]);
            p.color = color;
            p.intensity = l.value("intensity", 1.0f);
            p.radius = l.value("radius", 10.0f);
            p.enabled = l.value("enabled", true);
            lightId = manager.addPointLight(LightSource::Scene, p);
        }
        if (lightId < 0) {
            if (error) *error = "the light manager is full at '" + name + "'";
            LOG_WARN("SceneLights", "Placed {} of {} scene lights: the light manager is full at '{}'",
                     s_applied.size(), lights.size(), name);
            return static_cast<int>(s_applied.size());
        }
        s_applied.push_back(lightId);
    }
    LOG_INFO("SceneLights", "Placed {} scene light(s)", s_applied.size());
    return static_cast<int>(s_applied.size());
}

const std::vector<int>& appliedIds() { return s_applied; }

}  // namespace SceneLights
}  // namespace Graphics
}  // namespace Phyxel
