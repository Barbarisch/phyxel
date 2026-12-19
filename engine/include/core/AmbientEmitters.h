#pragma once
// ============================================================================
// AmbientEmitters -- authored positional sound sources (game.json "ambient_emitters").
//
// Feedback 2026-12-18 (EndarSpire2): a scene needs persistent ambient emitters (a humming
// console, dripping pipes, a distant alarm) with a sound list, random choice and position,
// interval + variation, pitch/volume variation and min/max distance, readable back with a
// deterministic seed so a cold load can be verified. AmbienceDirector is the biome soundscape
// around the LISTENER; this is the authored one, fixed in the WORLD.
//
// Two kinds:
//   continuous: one looping sound at the emitter while the listener is inside max_distance
//               (started on entry, faded out on exit).
//   interval:   a one-shot every interval +/- interval_variation seconds, a sound picked from
//               the list, placed at position + a random offset inside spread, with volume and
//               pitch jitter. Shots due while the listener is beyond max_distance are counted
//               (skipped) but not played -- the schedule keeps running, so it does not depend
//               on where the listener was.
// Every random draw comes from the emitter's own generator, seeded from (seed, id): the
// sequence of choices is a pure function of the definition and the shot index.
//
// The player is injected (play3D / startLoop / stopLoop), so the class has no AudioSystem
// dependency and is unit-tested without a sound device. Both hosts (editor, standalone) own
// one through EngineRuntime and share api().
// ============================================================================
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace Phyxel {
namespace Core {

class AmbientEmitters {
public:
    struct Shot {   ///< one one-shot as played (or skipped): what the readback reports
        std::string sound;
        glm::vec3 position{0.0f};
        float volume = 1.0f, pitch = 1.0f;
        double time = 0.0;
        bool played = false;
    };
    struct Def {
        std::string id;
        std::vector<std::string> sounds;   ///< resolved file paths
        glm::vec3 position{0.0f};
        glm::vec3 spread{0.0f};            ///< random offset half-extent per axis (m)
        bool continuous = false;
        bool active = true;
        float interval = 10.0f, intervalVariation = 0.0f;
        float volume = 1.0f, volumeVariation = 0.0f, pitchVariation = 0.0f;
        float minDistance = 1.0f, maxDistance = 30.0f;
        std::string channel = "ambience";  ///< ambience | sfx
        uint64_t seed = 1;
        bool positional = true;            ///< false: no distance falloff inside max_distance (an area sound)
        bool randomSelection = true;       ///< false: the sounds play in list order
        int priority = 0;                  ///< reserved: accepted and listed, no effect yet
    };
    struct State {
        Def def;
        std::mt19937_64 rng;
        double nextAt = 0.0;     ///< seconds of emitter time when the next shot is due
        uint64_t shots = 0, played = 0, skipped = 0;
        Shot last;
        std::vector<Shot> recent;   ///< the first 16 shots since load / reset (cold-load verification)
        int loopId = -1;         ///< continuous: the playing loop, -1 = none
        size_t nextSound = 0;    ///< random_selection false: the next sound in list order
        float listenerDistance = -1.0f;
    };

    using Play3D = std::function<bool(const std::string& file, const glm::vec3& pos, const std::string& channel,
                                      float volume, float pitch, float minDistance, float maxDistance)>;
    using StartLoop = std::function<int(const std::string& file, const glm::vec3& pos, const std::string& channel,
                                        float volume, float pitch, float minDistance, float maxDistance)>;
    using StopLoop = std::function<void(int loopId)>;
    using ResolveSound = std::function<std::string(const std::string& name)>;   ///< "" = not found

    void setPlayer(Play3D p, StartLoop s, StopLoop x) { play_ = std::move(p); startLoop_ = std::move(s); stopLoop_ = std::move(x); }
    void setResolver(ResolveSound r) { resolve_ = std::move(r); }

    /// Replace every emitter with the definition's (absent / empty = none). Returns "" or the first
    /// error ("ambient_emitters[2]: ..."); on error nothing is loaded.
    std::string load(const nlohmann::json& emitters);
    static std::string validate(const nlohmann::json& emitters);

    /// Per frame: dt seconds of emitter time at the listener.
    void update(float dt, const glm::vec3& listener);
    void stopAll();

    bool setActive(const std::string& id, bool active);
    /// Restart every emitter's schedule and random sequence from its seed (cold-load verification).
    void reset();

    size_t size() const { return states_.size(); }
    const State* find(const std::string& id) const;
    nlohmann::json list() const;
    /// "ambient_emitters" (list), "ambient_emitters/set_active" {id, active}, "ambient_emitters/reset".
    nlohmann::json api(const std::string& action, const nlohmann::json& params);

private:
    void schedule(State& s, bool first);
    Shot draw(State& s);
    std::vector<State> states_;
    double time_ = 0.0;
    Play3D play_;
    StartLoop startLoop_;
    StopLoop stopLoop_;
    ResolveSound resolve_;
};

} // namespace Core
} // namespace Phyxel
