#pragma once
// WaterCore 58.6 (the owner, 2026-11-28: "obviusly loose pieces are part of a specific scene ... they should stay part of their
// scene"): a scene's loose GPU debris, saved with its world when the scene is left and put back when it is entered again.
// The record is the body's whole state (pose, motion, spin, size, material by NAME - an index is only stable within one session -,
// texture slice, baked light, lifetime), so a body comes back exactly as it was, still moving if it was moving.
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace Phyxel::Core {

struct DebrisBodyRecord {
    glm::vec3   position{0.0f};
    glm::vec3   prevPosition{0.0f};   // position - prevPosition = the last step's motion (the solver's velocity)
    glm::vec4   rotation{0.0f, 0.0f, 0.0f, 1.0f};   // quaternion x, y, z, w
    glm::vec3   angularVel{0.0f};
    glm::vec3   scale{1.0f};
    uint32_t    flags = 0;            // PARTICLE_* bits as the body had them
    std::string material = "Default";
    uint32_t    slice = 0;
    glm::vec4   color{15.0f, 0.0f, 0.0f, 0.0f};    // the baked light carried in the colour field
    float       lifetime = 0.0f;      // seconds remaining (the CPU's count - the truth)
    float       maxLifetime = 0.0f;
};

/// The world_meta key the records live under (one per scene world; emptied once restored, so they come back once).
inline constexpr const char* kDebrisMetaKey = "debris_bodies";

/// JSON text, every float exact (a float written as a double and read back is the same float).
std::string serializeDebrisBodies(const std::vector<DebrisBodyRecord>& bodies);
/// "" = no bodies. False (and `out` empty) on malformed text - a bad record never spawns half a list.
bool parseDebrisBodies(const std::string& text, std::vector<DebrisBodyRecord>& out, std::string* error = nullptr);

}  // namespace Phyxel::Core
