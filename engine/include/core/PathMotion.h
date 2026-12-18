#pragma once
// Timed paths (trigger action "move_along_path"): a camera, a prop (core/Props.h), an NPC or the player follows authored
// points over time; riders (other targets) follow it at an offset; cue actions fire at set times; on_complete actions and
// a "path_complete" event mark the end. Host-neutral: the host applies a pose to a target through one callback, runs
// actions through its trigger executor and receives events, so the editor and packaged games share every rule here.
//
// Yaw conventions (each target's own, as its other actions use them):
//   camera  -- the camera's yaw: 0 looks +X, 90 looks +Z (set_camera_pose);
//   others  -- facing degrees about +Y: 0 faces +Z, 90 faces +X (set_npc_position, props).
// The path's HEADING is a facing yaw; a camera rider's yaw is converted (camera = 90 - facing).
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <vector>

namespace Phyxel::Core {

struct PathTarget {
    std::string kind;   ///< "camera" | "prop" | "npc" | "player"
    std::string name;   ///< the prop id / npc name ("" for camera and player)
};

struct PathPose {
    glm::vec3 position{0.0f};
    float yaw = 0.0f;     ///< in the TARGET's convention (see above)
    float pitch = 0.0f;   ///< cameras only
};

struct PathRider {
    PathTarget target;
    glm::vec3 offset{0.0f};   ///< in the path target's frame: the offset at heading 0 (+Z = forward), turned with the heading
    float yaw = 0.0f;         ///< facing degrees relative to the path's heading
    float pitch = 0.0f;       ///< camera riders
};

struct PathCue {
    float time = 0.0f;
    nlohmann::json actions = nlohmann::json::array();
};

struct PathDef {
    std::string id;
    PathTarget target;
    std::vector<float> times;           ///< seconds from the start, strictly increasing, times[0] == 0
    std::vector<PathPose> points;       ///< same count as times (>= 2)
    std::vector<bool> hasYaw;           ///< authored yaw per point (else held from the previous, or the heading)
    bool smooth = true;                 ///< Catmull-Rom through the points; false = straight segments
    bool faceMotion = false;            ///< yaw follows the direction of travel (unauthored yaws)
    std::vector<PathRider> riders;
    std::vector<PathCue> cues;
    nlohmann::json onComplete = nlohmann::json::array();
    float duration() const { return times.empty() ? 0.0f : times.back(); }
};

/// "camera" | "player" | "prop:<id>" | "npc:<name>", or {"camera":true} / {"player":true} / {"prop":id} / {"npc":name}.
bool parsePathTarget(const nlohmann::json& j, PathTarget* out, std::string* error);
/// The move_along_path action: {id?, target, points:[{t?, position, yaw?, pitch?}], duration?, smooth?, face_motion?,
/// riders?:[{target, offset?, yaw?, pitch?}], cues?:[{t, actions}], on_complete?}. Points without "t" are spread over
/// "duration" by distance. False with the reason; nothing is half-parsed into *out.
bool parsePath(const nlohmann::json& action, PathDef* out, std::string* error);
/// The pose at `time` seconds (clamped to the path).
PathPose samplePath(const PathDef& path, float time);
/// The facing heading (degrees) of the path target at `time`: its yaw for a non-camera target, converted for a camera.
float pathHeading(const PathDef& path, const PathPose& pose);
/// A rider's pose: the offset rotated by the heading, the rider's yaw in ITS convention.
PathPose riderPose(const PathPose& base, float headingDeg, const PathRider& rider);

class PathMotion {
public:
    using Apply = std::function<bool(const PathTarget&, const PathPose&, std::string* error)>;
    using RunActions = std::function<void(const nlohmann::json& actions, const std::string& source)>;
    using Emit = std::function<void(const std::string& type, const nlohmann::json& data)>;

    void setApply(Apply f) { apply_ = std::move(f); }
    void setRunActions(RunActions f) { runActions_ = std::move(f); }
    void setEmit(Emit f) { emit_ = std::move(f); }

    /// Start a path (a running path with the same id is replaced). The first pose is applied NOW to the target and
    /// every rider; if any is missing the path does not start and *error names it.
    bool start(const nlohmann::json& action, std::string* error);
    /// Stop a path where it is (no on_complete). False when it is not running.
    bool stop(const std::string& id);
    void clear() { active_.clear(); }
    /// Advance every path; cues whose time is reached fire in order; a finished path applies its last pose, runs
    /// on_complete and emits path_complete {id}. A target that disappears mid-path stops it with path_failed {id, error}.
    void tick(float dt);
    bool running(const std::string& id) const;
    size_t activeCount() const { return active_.size(); }
    nlohmann::json status() const;

private:
    struct Active {
        PathDef def;
        float elapsed = 0.0f;
        size_t nextCue = 0;
    };
    std::vector<Active> active_;
    Apply apply_;
    RunActions runActions_;
    Emit emit_;
    bool applyAll(const Active& a, float time, std::string* error);
};

}  // namespace Phyxel::Core
