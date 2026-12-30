#pragma once

// Static-world clearance of an authored path (feedback 2026-12-30 skytest): a moving prop / NPC / camera path whose
// body passes through placed world geometry (a vehicle through a building wall) is reported with exact time ranges
// and the objects it hits, BEFORE the path runs. The path's points are never altered.

#include "core/PathMotion.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <functional>
#include <string>

namespace Phyxel::Core {

/// The moving body, in the path target's frame (+Z = forward at heading 0, turned with the heading, as a rider's
/// offset): a vertical cylinder of `radius` from `minY` to `maxY` above the path position, centred at `offset`.
struct PathBody {
    float radius = 0.5f;
    float minY = 0.0f;
    float maxY = 2.0f;
    glm::vec3 offset{0.0f};
};

/// {"radius", "min_y", "max_y", "offset":{x,y,z}} -> body. False + *error on a bad field (radius > 0, max_y > min_y).
bool parsePathBody(const nlohmann::json& j, PathBody* out, std::string* error);

/// Samples the path at sampleHz (both ends included) and tests the body against solid world voxels (1/8 m cells):
/// the axis, and a ring of 8 points at the radius, every 0.25 m from minY to maxY.
/// solid(voxel) -> is that 1/8 m cell solid; ownerOf(voxel) -> the name of the placed object holding it ("" = none
/// known). Result: {samples, sample_hz, collision_samples, clear, ranges:[{t0,t1}], first_collision, last_collision
/// ({t, x, y, z, voxel:[i,j,k], object}), objects:[{name, samples}], body}.
nlohmann::json checkPathClearance(const PathDef& path, const PathBody& body, float sampleHz,
                                  const std::function<bool(const glm::ivec3&)>& solid,
                                  const std::function<std::string(const glm::ivec3&)>& ownerOf);

} // namespace Phyxel::Core
