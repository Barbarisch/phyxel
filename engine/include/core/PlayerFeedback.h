#pragma once

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace Phyxel {
class VfxSystem;
namespace Core {

/// Transient player feedback a story beat pairs with a world effect (feedback EndarSpire2 2026-12-27), shared by the
/// editor and the packaged shell so the two hosts never drift:
///
///   camera_shake  {intensity 0-1, duration s, frequency? Hz (default 18), rumble? {low 0-1, high 0-1}}
///       A decaying, deterministic shake of the RENDER camera (position up to 0.15 m and 1.5 deg at intensity 1;
///       picking, aiming and camera readback stay unshaken). Overlapping shakes add, capped at intensity 1.
///       "rumble" is recorded and reported in events/state; no device vibrates - the engine has no gamepad output.
///   attach_effect {effect, to: "player" | NPC name | entity id, offset? {x,y,z}, duration s, scale?, interval? s}
///       Re-emits a spawn_effect burst preset at the actor's CURRENT position every `interval` (default 0.12 s) for
///       `duration`, so it follows the actor. Ends early (reason "target gone") if the actor disappears.
///
/// Events: player_feedback_started {kind, id, ...} and player_feedback_ended {kind, id, reason}. state() is the
/// readback for tests.
class PlayerFeedback {
public:
    using Resolve = std::function<bool(const std::string& id, glm::vec3& outPos)>;
    using Events = std::vector<std::pair<std::string, nlohmann::json>>;

    static bool isFeedbackAction(const std::string& type) { return type == "camera_shake" || type == "attach_effect"; }

    /// Validates and starts one action. `resolve` checks the attach target exists now. Appends the started event.
    bool start(const nlohmann::json& action, const Resolve& resolve, Events* events, std::string* error);

    /// Advances every shake/effect by dt; emits attached bursts through `vfx` (may be null: nothing is drawn, timing
    /// still runs). Appends ended events.
    void tick(float dt, const Resolve& resolve, VfxSystem* vfx, Events* events);

    /// The summed shake this frame: position offset (m) and yaw/pitch offset (deg). Zero when nothing shakes.
    void shake(glm::vec3* posOffset, float* yawDeg, float* pitchDeg) const;

    nlohmann::json state() const;
    void clear() { m_shakes.clear(); m_effects.clear(); }

    static constexpr float kMaxShakeMetres = 0.15f;
    static constexpr float kMaxShakeDegrees = 1.5f;

private:
    struct Shake { int id; float intensity, duration, frequency, t = 0.0f; float rumbleLow = 0.0f, rumbleHigh = 0.0f; };
    struct Attached {
        int id; std::string effect, target; glm::vec3 offset; float duration, scale, interval, t = 0.0f, nextEmit = 0.0f;
        int bursts = 0;
    };
    std::vector<Shake> m_shakes;
    std::vector<Attached> m_effects;
    int m_nextId = 1;
};

}  // namespace Core
}  // namespace Phyxel
