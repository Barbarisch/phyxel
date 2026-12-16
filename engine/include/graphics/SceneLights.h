#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace Phyxel {
namespace Graphics {

class LightManager;

/// Authored scene lights: game.json top-level "lights" (feedback 2026-12-16). Each entry:
///   {"id": "bridge_lamp", "type": "point"|"spot", "position": {x,y,z} (m),
///    "color": [r,g,b] or {r,g,b} (default white), "intensity" (1), "radius" (point 10 / spot 20 m),
///    "enabled" (true),
///    spot only: "direction": {x,y,z} (default straight down), "innerConeDeg" (25), "outerConeDeg" (37) half-angles}
/// Ids are unique, stable and are the light's name in the light listing. A per-light shadow opt-out
/// ("castShadows": false) is refused: every light's occlusion follows the engine's lighting model.
namespace SceneLights {

/// Checks the "lights" array. Returns "" when valid, else the first problem ("Light at index 2 ...").
std::string validate(const nlohmann::json& lights);

/// Replaces the previously applied scene lights with `lights` (a reload never doubles them; an empty or absent
/// array clears them). Returns the number placed; *error gets a reason when the array is invalid or the light
/// manager is full (the lights before that point stay placed and are counted).
int apply(const nlohmann::json& lights, LightManager& manager, std::string* error);

/// LightManager ids of the scene lights now applied (in authored order).
const std::vector<int>& appliedIds();

}  // namespace SceneLights
}  // namespace Graphics
}  // namespace Phyxel
