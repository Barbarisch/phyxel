#pragma once

#include <functional>

namespace Phyxel {
namespace Story { struct WorldState; }
namespace UI {

class HudDataContext;

/// "story.<name>" HUD keys: any story variable, live. Floats: numbers, and bools as 1/0 (so visibleWhen /
/// enabledWhen can gate on them: "story.points_left >= 1"). Texts: strings, and numbers formatted ("12", "0.5").
/// Shared by the editor and packaged games (EndarSpire2 2027-01-01: data-authored character-creation menus).
void registerStoryHud(HudDataContext& hud, std::function<Story::WorldState*()> world);

} // namespace UI
} // namespace Phyxel
