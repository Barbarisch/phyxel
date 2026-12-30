#include "core/Props.h"

#include "core/DoorManager.h"
#include "core/KinematicVoxelManager.h"

#include <glm/gtc/matrix_transform.hpp>

#include <cmath>
#include <map>
#include <vector>

namespace Phyxel::Core {

namespace {
const char* kPrefix = "prop:";
std::map<std::string, std::vector<PropSeat>>& seatTable() {
    static std::map<std::string, std::vector<PropSeat>> t;
    return t;
}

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
    if (d.templateRef.empty()) return fail("needs a 'template' (a grid template: 1/8 m or finer)");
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
    if (j.contains("seats")) {
        if (!j["seats"].is_array()) return fail("'seats' must be an array of {id, offset, yaw?, clip?}");
        for (size_t i = 0; i < j["seats"].size(); ++i) {
            const auto& s = j["seats"][i];
            const std::string at = "seat " + std::to_string(i) + ": ";
            PropSeat seat;
            if (!s.is_object() || !s.contains("id") || !s["id"].is_string() || s["id"].get<std::string>().empty())
                return fail(at + "needs an 'id'");
            seat.id = s["id"].get<std::string>();
            for (const auto& other : d.seats)
                if (other.id == seat.id) return fail(at + "id '" + seat.id + "' is used twice");
            if (!s.contains("offset")) return fail(at + "needs an 'offset' {x, y, z} (metres in the prop's frame)");
            const auto& o = s["offset"];
            if (!o.is_object() || !o.contains("x") || !o.contains("y") || !o.contains("z") || !o["x"].is_number() ||
                !o["y"].is_number() || !o["z"].is_number())
                return fail(at + "'offset' must be {x, y, z} numbers");
            seat.offset = {o["x"].get<float>(), o["y"].get<float>(), o["z"].get<float>()};
            if (s.contains("yaw")) {
                if (!s["yaw"].is_number()) return fail(at + "'yaw' must be a number (degrees)");
                seat.yaw = s["yaw"].get<float>();
            }
            if (s.contains("clip")) {
                if (!s["clip"].is_string()) return fail(at + "'clip' must be a clip name");
                seat.clip = s["clip"].get<std::string>();
            }
            d.seats.push_back(std::move(seat));
        }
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
    setPropSeats(d.id, d.seats);
    return true;
}

bool removeProp(KinematicVoxelManager& kvm, const std::string& id) {
    seatTable().erase(id);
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
    clearPropSeats();
    return doomed.size();
}

void setPropSeats(const std::string& prop, std::vector<PropSeat> seats) {
    if (seats.empty()) seatTable().erase(prop);
    else seatTable()[prop] = std::move(seats);
}

void clearPropSeats() { seatTable().clear(); }

bool findPropSeat(const std::string& prop, const std::string& seat, PropSeat* out, std::string* known) {
    if (known) known->clear();
    const auto it = seatTable().find(prop);
    if (it == seatTable().end()) return false;
    for (const auto& s : it->second) {
        if (s.id == seat) {
            if (out) *out = s;
            return true;
        }
        if (known) *known += (known->empty() ? "" : ", ") + s.id;
    }
    return false;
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
        const auto st = seatTable().find(id);
        if (st != seatTable().end()) {
            nlohmann::json seats = nlohmann::json::array();
            for (const auto& s : st->second)
                seats.push_back({{"id", s.id},
                                 {"offset", {{"x", s.offset.x}, {"y", s.offset.y}, {"z", s.offset.z}}},
                                 {"yaw", s.yaw},
                                 {"clip", s.clip}});
            out.back()["seats"] = seats;
        }
    }
    return out;
}

}  // namespace Phyxel::Core
