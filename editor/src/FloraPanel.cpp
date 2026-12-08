// docs/TreeSystemPlan.md phase 5 -- see FloraPanel.h.
#include "FloraPanel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include <imgui.h>

namespace Phyxel::Editor {

namespace {
const char* kModes[] = {"frozen", "clock", "scripted"};

// a short one-line summary of a response (the panel shows the API's own words)
std::string brief(const nlohmann::json& r, size_t cap = 220) {
    std::string s = r.contains("error") ? "refused: " + r.value("error", std::string()) : r.dump();
    if (s.size() > cap) s = s.substr(0, cap) + " ...";
    return s;
}
}  // namespace

nlohmann::json FloraPanel::call(const std::string& action, const nlohmann::json& params) {
    if (!m_api) return {{"error", "the flora API is not available (switched world off?)"}};
    return m_api(action, params);
}

bool FloraPanel::crosshairXZ(float& x, float& z) {
    if (!m_crosshair) return false;
    const auto p = m_crosshair();
    if (!p) return false;
    x = p->x;
    z = p->z;
    return true;
}

void FloraPanel::refreshSpecies() {
    m_species.clear();
    const nlohmann::json r = call("species", nlohmann::json::object());
    if (r.contains("error") || !r.contains("species")) {
        m_speciesError = brief(r);
        return;
    }
    m_speciesError.clear();
    for (const auto& s : r["species"])
        m_species.push_back({s.value("id", std::string()), s.value("form", std::string()), s.value("max_lifespan_yr", 100.0)});
    m_speciesIdx = std::clamp(m_speciesIdx, 0, std::max(0, int(m_species.size()) - 1));
}

void FloraPanel::render(bool* open) {
    if (!ImGui::Begin("Flora", open)) {
        ImGui::End();
        return;
    }
    if (m_species.empty() && m_speciesError.empty()) refreshSpecies();
    if (!m_speciesError.empty()) {
        ImGui::TextWrapped("%s", m_speciesError.c_str());
        if (ImGui::Button("Retry")) refreshSpecies();
        ImGui::End();
        return;
    }
    if (ImGui::CollapsingHeader("Place a plant", ImGuiTreeNodeFlags_DefaultOpen)) renderPlace();
    if (ImGui::CollapsingHeader("Stand age brush", ImGuiTreeNodeFlags_DefaultOpen)) renderStandAge();
    if (ImGui::CollapsingHeader("Growth", ImGuiTreeNodeFlags_DefaultOpen)) renderGrowth();
    if (ImGui::CollapsingHeader("Inspect / preview")) renderInspect();
    ImGui::End();
}

void FloraPanel::renderPlace() {
    if (m_species.empty()) {
        ImGui::TextUnformatted("no species");
        return;
    }
    const Species& sp = m_species[size_t(m_speciesIdx)];
    if (ImGui::BeginCombo("Species", sp.id.c_str())) {
        for (int i = 0; i < int(m_species.size()); ++i) {
            const std::string label = m_species[size_t(i)].id + "  (" + m_species[size_t(i)].form + ")";
            if (ImGui::Selectable(label.c_str(), i == m_speciesIdx)) m_speciesIdx = i;
        }
        ImGui::EndCombo();
    }
    const float maxAge = float(m_species[size_t(m_speciesIdx)].maxLifespanYr);
    m_age = std::clamp(m_age, 0.0f, maxAge);
    ImGui::SliderFloat("Age (years)", &m_age, 0.0f, maxAge, "%.1f");
    ImGui::InputInt("Seed (0 = from position)", &m_seed);
    ImGui::Checkbox("Pinned (never grows)", &m_pinned);
    ImGui::SameLine();
    ImGui::Checkbox("Force (ignore spacing)", &m_force);
    ImGui::InputFloat2("Position x, z (m)", m_placeXZ, "%.1f");
    if (ImGui::Button("From crosshair##place")) crosshairXZ(m_placeXZ[0], m_placeXZ[1]);
    auto place = [&](float x, float z) {
        nlohmann::json p = {{"species", m_species[size_t(m_speciesIdx)].id}, {"age", m_age}, {"x", x}, {"z", z},
                            {"pinned", m_pinned}, {"force", m_force}};
        if (m_seed != 0) p["seed"] = m_seed;
        m_placeResult = brief(call("place_plant", p));
    };
    ImGui::SameLine();
    if (ImGui::Button("Place")) place(m_placeXZ[0], m_placeXZ[1]);
    ImGui::SameLine();
    if (ImGui::Button("Place at crosshair")) {
        float x = 0, z = 0;
        if (crosshairXZ(x, z)) {
            m_placeXZ[0] = x;
            m_placeXZ[1] = z;
            place(x, z);
        } else {
            m_placeResult = "no voxel under the crosshair";
        }
    }
    if (!m_placeResult.empty()) ImGui::TextWrapped("%s", m_placeResult.c_str());
}

void FloraPanel::renderStandAge() {
    ImGui::DragFloatRange2("Age range (years)", &m_ageMin, &m_ageMax, 1.0f, 0.0f, 5000.0f, "%.0f");
    ImGui::Checkbox("Include recorded plants", &m_includeRecorded);
    ImGui::SliderFloat("Brush (m, square)", &m_brushM, 2.0f, 256.0f, "%.0f");
    auto paint = [&](int x0, int z0, int x1, int z1) {
        m_standResult = brief(call("stand_age", {{"x0", x0}, {"z0", z0}, {"x1", x1}, {"z1", z1}, {"age_min", m_ageMin},
                                                 {"age_max", std::max(m_ageMin, m_ageMax)},
                                                 {"include_recorded", m_includeRecorded}}));
    };
    if (ImGui::Button("Paint at crosshair")) {
        float x = 0, z = 0;
        if (crosshairXZ(x, z)) {
            const int h = int(std::floor(m_brushM * 0.5f));
            const int cx = int(std::floor(x)), cz = int(std::floor(z));
            paint(cx - h, cz - h, cx + h, cz + h);
        } else {
            m_standResult = "no voxel under the crosshair";
        }
    }
    ImGui::Separator();
    ImGui::InputInt4("Rectangle x0 z0 x1 z1 (m)", m_rect);
    float x = 0, z = 0;
    if (ImGui::Button("Corner A from crosshair") && crosshairXZ(x, z)) { m_rect[0] = int(std::floor(x)); m_rect[1] = int(std::floor(z)); }
    ImGui::SameLine();
    if (ImGui::Button("Corner B from crosshair") && crosshairXZ(x, z)) { m_rect[2] = int(std::floor(x)); m_rect[3] = int(std::floor(z)); }
    ImGui::SameLine();
    if (ImGui::Button("Paint rectangle")) paint(m_rect[0], m_rect[1], m_rect[2], m_rect[3]);
    if (!m_standResult.empty()) ImGui::TextWrapped("%s", m_standResult.c_str());
}

void FloraPanel::renderGrowth() {
    // the status line, refreshed twice a second (the growth call with no fields changes nothing)
    const double now = ImGui::GetTime();
    if (now - m_statusAt > 0.5) {
        m_growthStatus = call("growth", nlohmann::json::object());
        m_statusAt = now;
        if (!m_growthStatus.contains("error")) {
            const std::string mode = m_growthStatus.value("mode", std::string("frozen"));
            for (int i = 0; i < 3; ++i)
                if (mode == kModes[i] && !ImGui::IsItemActive()) m_modeIdx = i;
        }
    }
    if (m_growthStatus.contains("error")) {
        ImGui::TextWrapped("%s", brief(m_growthStatus).c_str());
        return;
    }
    if (ImGui::Combo("Mode", &m_modeIdx, kModes, 3)) m_growthResult = brief(call("growth", {{"mode", kModes[m_modeIdx]}}));
    if (ImGui::SliderFloat("Years per day (clock)", &m_yearsPerDay, 0.0f, 50.0f, "%.2f"))
        m_growthResult = brief(call("growth", {{"years_per_day", m_yearsPerDay}}));
    ImGui::InputFloat("Advance (years)", &m_advanceYears, 1.0f, 10.0f, "%.1f");
    ImGui::SameLine();
    if (ImGui::Button("Advance")) m_growthResult = brief(call("growth", {{"advance_years", std::max(0.0f, m_advanceYears)}}));
    ImGui::TextDisabled("Whole-forest jumps are for controlled moments (sleep, fades): a big re-stamp swaps in one frame.");
    const auto& g = m_growthStatus;
    ImGui::Text("G %.2f y   re-stamp: %s%s", g.value("G", 0.0), g.value("restamp_pending", false) ? "pending" : "idle",
                g.value("restamp_held", 0) > 0 ? "  (plants held by a character)" : "");
    if (g.contains("restamp_last") && g["restamp_last"].is_object()) {
        const auto& l = g["restamp_last"];
        ImGui::Text("last re-stamp: %d chunks, %d voxels, worker %.0f ms, main-thread max frame %.2f ms",
                    l.value("chunks", 0), l.value("voxels_changed", 0), l.value("gen_ms", 0.0), l.value("max_frame_ms", 0.0));
    }
    if (!m_growthResult.empty()) ImGui::TextWrapped("%s", m_growthResult.c_str());
}

void FloraPanel::renderInspect() {
    if (ImGui::Button("Inspect the plant at the crosshair")) {
        float x = 0, z = 0;
        m_inspectResult = crosshairXZ(x, z) ? call("state", {{"x", x}, {"z", z}}).dump(2) : "no voxel under the crosshair";
    }
    if (!m_inspectResult.empty()) ImGui::TextWrapped("%s", m_inspectResult.c_str());
    ImGui::Separator();
    if (!m_species.empty()) {
        const float maxAge = float(m_species[size_t(m_speciesIdx)].maxLifespanYr);
        m_previewAge = std::clamp(m_previewAge, 0.0f, maxAge);
        ImGui::Text("Preview: %s (the species chosen above)", m_species[size_t(m_speciesIdx)].id.c_str());
        ImGui::SliderFloat("Preview age (years)", &m_previewAge, 0.0f, maxAge, "%.1f");
        if (ImGui::Button("Preview")) {
            const nlohmann::json r = call("preview", {{"species", m_species[size_t(m_speciesIdx)].id}, {"age", m_previewAge}});
            if (r.contains("error")) {
                m_previewResult = brief(r);
            } else {
                char buf[256];
                std::snprintf(buf, sizeof buf, "height %.2f m, crown radius %.2f m, trunk %.2f m, %s, stage %d, %d nodes, %d voxels",
                              r.value("height_m", 0.0), r.value("crown_radius_m", 0.0), r.value("trunk_diameter_m", 0.0),
                              r.value("life_state", std::string()).c_str(), r.value("stage", 0), r.value("nodes", 0),
                              r.value("voxels", 0));
                m_previewResult = buf;
            }
        }
        if (!m_previewResult.empty()) ImGui::TextWrapped("%s", m_previewResult.c_str());
    }
}

}  // namespace Phyxel::Editor
