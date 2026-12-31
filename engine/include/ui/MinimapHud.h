#pragma once

#include <functional>
#include <glm/glm.hpp>

namespace Phyxel {
namespace Core { class NPCManager; class LocationRegistry; }
namespace UI {

class HudDataContext;

/// What the minimap reads each frame. The editor and packaged games each fill this from their own objects
/// (feedback EndarSpire2 2026-12-31: a project-authored local minimap).
struct MinimapSources {
    /// The player's world position and facing bearing (degrees, 0 = north = +z, 90 = east = +x). False = no player.
    std::function<bool(glm::vec3& position, float& headingDeg)> player;
    std::function<Core::NPCManager*()> npcs;
    std::function<Core::LocationRegistry*()> locations;
    float range = 250.0f;   ///< markers further than this from the player are not published
};

/// Publishes "minimap.player" (one record {x, z, heading}) and "minimap.markers" (records {x, z, kind, label};
/// kind = hostile | npc | poi) for the HUD `minimap` widget.
void registerMinimapHud(HudDataContext& hud, MinimapSources sources);

} // namespace UI
} // namespace Phyxel
