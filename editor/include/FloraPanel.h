#pragma once
// docs/TreeSystemPlan.md phase 5 -- the editor's flora panel: age-slider placement, the stand-age brush, growth
// controls and a preview / inspect panel. Every action goes through the flora API (§4: the same handler the HTTP
// routes, MCP tools and Python call), so the panel adds no flora logic of its own.

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel::Editor {

class FloraPanel {
public:
    /// The flora API (VoxFoundWorld::handleFloraApi): action + params -> the response json ({"error"} on refusal).
    using ApiFn = std::function<nlohmann::json(const std::string& action, const nlohmann::json& params)>;
    /// The world point under the crosshair (metres, the hovered voxel's top face), if any.
    using CrosshairFn = std::function<std::optional<glm::vec3>()>;

    void setApi(ApiFn fn) { m_api = std::move(fn); }
    void setCrosshair(CrosshairFn fn) { m_crosshair = std::move(fn); }

    /// Render the panel. @param open visibility bool (nullptr = always visible)
    void render(bool* open = nullptr);

private:
    struct Species {
        std::string id, form;
        double maxLifespanYr = 100;
    };
    void refreshSpecies();
    void renderPlace();
    void renderStandAge();
    void renderGrowth();
    void renderInspect();
    nlohmann::json call(const std::string& action, const nlohmann::json& params);
    bool crosshairXZ(float& x, float& z);

    ApiFn m_api;
    CrosshairFn m_crosshair;

    std::vector<Species> m_species;
    std::string m_speciesError;
    int m_speciesIdx = 0;

    // place
    float m_age = 30.0f;
    int m_seed = 0;   // 0 = hashed from the position
    bool m_pinned = false, m_force = false;
    float m_placeXZ[2] = {0.0f, 0.0f};
    std::string m_placeResult;

    // stand age
    float m_brushM = 16.0f;
    float m_ageMin = 80.0f, m_ageMax = 200.0f;
    bool m_includeRecorded = false;
    int m_rect[4] = {0, 0, 31, 31};
    std::string m_standResult;

    // growth
    int m_modeIdx = 0;   // frozen / clock / scripted
    float m_yearsPerDay = 1.0f;
    float m_advanceYears = 10.0f;
    std::string m_growthResult;
    nlohmann::json m_growthStatus;
    double m_statusAt = -1.0;

    // inspect / preview
    std::string m_inspectResult;
    float m_previewAge = 50.0f;
    std::string m_previewResult;
};

}  // namespace Phyxel::Editor
