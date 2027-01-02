#pragma once

#include <functional>
#include <utility>
#include <vector>

namespace Phyxel {
namespace UI {

class HudDataContext;

/// The monitor's window sizes as HUD data, for a project's own Screen Resolution list (EndarSpire2 2027-01-02),
/// shared by the editor and packaged games.
struct DisplayModesHost {
    std::function<std::pair<int, int>()> current;         ///< the saved width/height
    std::function<void(int, int)> select;                 ///< save (and, in a packaged game, apply) a size
};

/// The primary monitor's distinct video-mode sizes, smallest first, at least 800x600. Empty without GLFW/a monitor.
std::vector<std::pair<int, int>> displayModes();

/// Publishes
///   list  settings.resolutions  {label "1920 x 1080"; width, height, selected}
///   texts settings.resolution (the current "W x H")
///   action (actionBind) settings.resolution.select - the clicked row's width/height.
void registerDisplayModesHud(HudDataContext& hud, DisplayModesHost host);

}  // namespace UI
}  // namespace Phyxel
