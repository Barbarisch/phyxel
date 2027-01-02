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

/// "save.<...>" HUD keys, live, so a save menu's visibleWhen can follow selection (EndarSpire2 2027-01-02: a
/// row highlight gated "save.0.selected" never drew, because save tokens were only build-time {{text}}).
/// Floats: "save.count", "save.selected", "save.<n>.exists", "save.<n>.selected" (1/0). Texts: any save token
/// (core/SaveSlots.h). The slot list is re-read at most every 0.25 s, not per widget per frame.
void registerSaveHud(HudDataContext& hud, std::function<std::string()> projectDir);

} // namespace UI
} // namespace Phyxel
