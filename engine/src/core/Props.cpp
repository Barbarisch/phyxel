#include "core/Props.h"

#include "core/DoorManager.h"
#include "core/KinematicVoxelManager.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <vector>

namespace Phyxel::Core {

namespace {
const char* kPrefix = "prop:";

std::string objectIdOf(const KinematicVoxelManager& kvm, const std::string& id) {
    const std::string want = std::string(kPrefix) + id + "_";
    for (const auto& [oid, obj] : kvm.getObjects())
        if (oid.rfind(want, 0) == 0 && oid.find('_', want.size()) == std::string::npos) return oid;
    return {};
}

glm::mat4 poseMatrix(const glm::vec3& p, float yawDeg) {
    return glm::rotate(glm::translate(glm::mat4(1.0f), p), glm::radians(yawDeg), glm::vec3(0.0f, 1.0f, 0.0f));
}
}  // namespace

bool parseProp(const nlohmann::json& j, PropDef& d, std::string& error) {
    if (!j.is_object()) return error = "a prop must be an object", false;
    d = PropDef{};
    d.id = j.value("id", std::string());
    if (d.id.empty()) return error = "prop needs an 'id'", false;
    auto fail = [&](const std::string& why) {
        error = "prop '" + d.id + "': " + why;
        return false;
    };
    d.templateRef = j.value("template", std::string());
    if (d.templateRef.empty()) return fail("needs a 'template' (a 1/8 m template)");
    if (!j.contains("position")) return fail("needs a 'position'");
    const auto& p = j["position"];
    if (!p.is_object() || !p.contains("x") || !p.contains("y") || !p.contains("z") || !p["x"].is_number() ||
        !p["y"].is_number() || !p["z"].is_number())
        return fail("'position' must be {x, y, z} numbers");
    d.position = {p["x"].get<float>(), p["y"].get<float>(), p["z"].get<float>()};
    if (j.contains("yaw")) {
        if (!j["yaw"].is_number()) return fail("'yaw' must be a number (degrees)");
        d.yaw = j["yaw"].get<float>();
    }
    if (j.contains("collide")) {
        if (!j["collide"].is_boolean()) return fail("'collide' must be true or false");
        d.collide = j["collide"].get<bool>();
    }
    return true;
}

bool addProp(KinematicVoxelManager& kvm, const DoorManager& templates, const PropDef& d, std::string& error) {
    std::string err;
    std::vector<KinematicVoxel> voxels = templates.leafVoxels(d.templateRef, &err);
    if (voxels.empty()) return error = "prop '" + d.id + "': " + (err.empty() ? "template has no voxels" : err), false;
    removeProp(kvm, d.id);
    const std::string oid = kvm.add(std::string(kPrefix) + d.id, std::move(voxels), poseMatrix(d.position, d.yaw));
    if (oid.empty()) return error = "prop '" + d.id + "': the kinematic renderer refused it", false;
    kvm.setBlocksCharacters(oid, d.collide);
    kvm.setPushesDebris(oid, d.collide);
    return true;
}

bool removeProp(KinematicVoxelManager& kvm, const std::string& id) {
    const std::string oid = objectIdOf(kvm, id);
    if (oid.empty()) return false;
    kvm.remove(oid);
    return true;
}

size_t clearProps(KinematicVoxelManager& kvm) {
    std::vector<std::string> doomed;
    for (const auto& [oid, obj] : kvm.getObjects())
        if (oid.rfind(kPrefix, 0) == 0) doomed.push_back(oid);
    for (const auto& oid : doomed) kvm.remove(oid);
    return doomed.size();
}

bool setPropPose(KinematicVoxelManager& kvm, const std::string& id, const glm::vec3& position, float yawDegrees) {
    const std::string oid = objectIdOf(kvm, id);
    if (oid.empty()) return false;
    kvm.setTransform(oid, poseMatrix(position, yawDegrees));
    return true;
}

bool getPropPose(const KinematicVoxelManager& kvm, const std::string& id, glm::vec3* position, float* yawDegrees) {
    const std::string oid = objectIdOf(kvm, id);
    if (oid.empty()) return false;
    const glm::mat4& m = kvm.getObjects().at(oid).currentTransform;
    if (position) *position = glm::vec3(m[3]);
    if (yawDegrees) *yawDegrees = glm::degrees(std::atan2(m[2].x, m[2].z));   // the +Z axis's heading
    return true;
}

nlohmann::json listProps(const KinematicVoxelManager& kvm) {
    nlohmann::json out = nlohmann::json::array();
    for (const auto& [oid, obj] : kvm.getObjects()) {
        if (oid.rfind(kPrefix, 0) != 0) continue;
        std::string id = oid.substr(std::char_traits<char>::length(kPrefix));
        id = id.substr(0, id.rfind('_'));
        const glm::mat4& m = obj.currentTransform;
        out.push_back({{"id", id},
                       {"object", oid},
                       {"position", {{"x", m[3].x}, {"y", m[3].y}, {"z", m[3].z}}},
                       {"yaw", glm::degrees(std::atan2(m[2].x, m[2].z))},
                       {"collide", obj.blocksCharacters},
                       {"pieces", obj.voxels.size()}});
    }
    return out;
}

}  // namespace Phyxel::Core
