#include "ui/DisplayModesHud.h"

#include "ui/HudDataContext.h"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <memory>
#include <string>

namespace Phyxel {
namespace UI {

std::vector<std::pair<int, int>> displayModes() {
    std::vector<std::pair<int, int>> out;
    GLFWmonitor* monitor = glfwGetPrimaryMonitor();
    if (!monitor) return out;
    int count = 0;
    const GLFWvidmode* modes = glfwGetVideoModes(monitor, &count);
    for (int i = 0; modes && i < count; ++i)
        if (modes[i].width >= 800 && modes[i].height >= 600) out.emplace_back(modes[i].width, modes[i].height);
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) {
        return a.first * a.second != b.first * b.second ? a.first * a.second < b.first * b.second : a.first < b.first;
    });
    out.erase(std::unique(out.begin(), out.end()), out.end());   // one row per size (refresh rates collapse)
    return out;
}

void registerDisplayModesHud(HudDataContext& hud, DisplayModesHost host) {
    auto h = std::make_shared<DisplayModesHost>(std::move(host));
    auto label = [](int w, int hgt) { return std::to_string(w) + " x " + std::to_string(hgt); };
    // The list is read every frame by a visible repeater; the monitor's modes do not change in play.
    auto modes = std::make_shared<std::vector<std::pair<int, int>>>();
    hud.setList("settings.resolutions", [h, modes, label] {
        if (modes->empty()) *modes = displayModes();
        const auto cur = h->current ? h->current() : std::pair<int, int>{0, 0};
        std::vector<HudRecord> rows;
        for (const auto& [w, hgt] : *modes) {
            HudRecord r;
            r.texts["label"] = label(w, hgt);
            r.floats["width"] = static_cast<float>(w);
            r.floats["height"] = static_cast<float>(hgt);
            r.floats["selected"] = (w == cur.first && hgt == cur.second) ? 1.0f : 0.0f;
            rows.push_back(std::move(r));
        }
        return rows;
    });
    hud.setText("settings.resolution", [h, label] {
        const auto cur = h->current ? h->current() : std::pair<int, int>{0, 0};
        return label(cur.first, cur.second);
    });
    hud.setAction("settings.resolution.select", [h](const HudRecord& r) {
        auto w = r.floats.find("width"), hgt = r.floats.find("height");
        if (w == r.floats.end() || hgt == r.floats.end() || !h->select) return;
        h->select(static_cast<int>(w->second + 0.5f), static_cast<int>(hgt->second + 0.5f));
    });
}

}  // namespace UI
}  // namespace Phyxel
