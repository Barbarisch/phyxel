#pragma once
// Authored movable props (game.json "props"): a 1/8 m template drawn as ONE kinematic object, so a trigger can move it
// (core/PathMotion.h: a cart on a route, a lift, a drifting barge). A prop is world-placed, never baked into the static
// world; with "collide" (default true) characters are blocked by it like a door leaf. Registered as kinematic objects
// named "prop:<id>_N", the same way decals are kept (core/Decals.h), so a reload can replace exactly what it placed.
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <string>
#include <vector>

namespace Phyxel::Core {

class KinematicVoxelManager;
class DoorManager;

/// A named place on a prop where a character rides (a cart's driver bench, a wagon's rear seat, a boat's oar bench).
/// In the prop's frame: the offset from its origin at yaw 0 (+Z = forward), turned with the prop.
struct PropSeat {
    std::string id;
    glm::vec3 offset{0.0f};
    float yaw = 0.0f;       ///< the rider's facing relative to the prop's
    std::string clip;       ///< the clip a rider in this seat holds ("" = none), e.g. sitting_idle
};
struct PropDef {
    std::string id;
    std::string templateRef;   ///< a 1/8 m template (project or engine templates_g8) or a legacy template
    glm::vec3 position{0.0f};  ///< the template's min corner, metres
    float yaw = 0.0f;          ///< degrees about +Y (a character's facing convention: 0 = the template's +Z forward)
    bool collide = true;
    std::vector<PropSeat> seats;   ///< "seats": [{id, offset {x,y,z}, yaw?, clip?}]
};

/// Parse one "props" entry; false with `error` naming the field.
bool parseProp(const nlohmann::json& j, PropDef& d, std::string& error);
/// Build and register the prop (its voxels via DoorManager::leafVoxels, the door-leaf template loader). An existing
/// prop with the same id is replaced. False with a reason (unknown template, empty template, no renderer).
bool addProp(KinematicVoxelManager& kvm, const DoorManager& templates, const PropDef& d, std::string& error);
bool removeProp(KinematicVoxelManager& kvm, const std::string& id);
size_t clearProps(KinematicVoxelManager& kvm);
/// Move a placed prop: position = its min-corner origin, yaw in degrees. False when no such prop.
bool setPropPose(KinematicVoxelManager& kvm, const std::string& id, const glm::vec3& position, float yawDegrees);
/// The prop's current pose; false when no such prop.
bool getPropPose(const KinematicVoxelManager& kvm, const std::string& id, glm::vec3* position, float* yawDegrees);
nlohmann::json listProps(const KinematicVoxelManager& kvm);
/// The seats of each placed prop (addProp records them, removeProp / clearProps forget them). Process-wide.
void setPropSeats(const std::string& prop, std::vector<PropSeat> seats);
void clearPropSeats();
/// The seat; false with *known naming the prop's seats ("" when the prop has none).
bool findPropSeat(const std::string& prop, const std::string& seat, PropSeat* out, std::string* known);

}  // namespace Phyxel::Core
