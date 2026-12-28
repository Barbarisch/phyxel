#pragma once
// ============================================================================
// AmbientVfx -- authored persistent environmental effects (game.json "ambient_vfx"). docs/AmbientVfx.md.
//
// Feedback 2026-12-22 (skytest): a level needs a campfire flame, chimney smoke, ground mist, embers, steam and
// dust that load with it, deterministically, and can be switched at runtime -- the visual sibling of
// AmbientEmitters (sound).
//
// Emission is an accumulator (rate x dt) and spawn positions come from the emitter's own generator seeded from
// (seed, id), so what is emitted is a pure function of the definition and elapsed time. The particle sink and the
// light are injected (setSink / setLights), so the class is unit-tested without a renderer; bindRenderer() wires
// a VfxSystem + LightManager. Both hosts own one through EngineRuntime and share api().
// ============================================================================
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <functional>
#include <random>
#include <string>
#include <vector>

namespace Phyxel {
class VfxSystem;
struct VfxBurstParams;
namespace Graphics { class LightManager; }
namespace Core {

class AmbientVfx {
public:
    struct LightDef {
        bool enabled = false;
        glm::vec3 color{1.0f, 0.6f, 0.25f};
        float intensity = 2.0f, radius = 6.0f, flicker = 0.0f;   ///< flicker: 0..1 intensity modulation
    };
    struct Def {
        std::string id;
        std::string preset;                 ///< flame | embers | smoke | mist | steam | dust
        glm::vec3 position{0.0f};
        glm::vec3 direction{0.0f, 1.0f, 0.0f};
        float scale = 1.0f;
        float rate = 0.0f;                  ///< particles per second
        float lifetime = 0.0f;              ///< seconds
        glm::vec3 color{1.0f};
        float intensity = 1.0f;
        glm::vec3 area{0.0f};               ///< spawn half-extent (m), before scale
        uint64_t seed = 1;
        bool active = true;
        float cullDistance = 40.0f;
        LightDef light;
    };
    struct State {
        Def def;
        std::mt19937_64 rng;
        double carry = 0.0;                 ///< fractional particles owed
        uint64_t emitted = 0, budgetSkipped = 0;
        bool inRange = false;
        int lightId = -1;
        double time = 0.0;                  ///< emitter time (drives the flicker)
    };
    /// What the sink is asked to spawn: one particle (count 1) at `pos` with the preset's params.
    using Sink = std::function<void(const glm::vec3& pos, const VfxBurstParams& params)>;
    using LightAdd = std::function<int(const glm::vec3& pos, const glm::vec3& color, float intensity, float radius)>;
    using LightSet = std::function<void(int id, const glm::vec3& pos, const glm::vec3& color, float intensity,
                                        float radius)>;
    using LightRemove = std::function<void(int id)>;

    void setSink(Sink s) { sink_ = std::move(s); }
    void setLights(LightAdd a, LightSet s, LightRemove r) { lightAdd_ = std::move(a); lightSet_ = std::move(s);
                                                             lightRemove_ = std::move(r); }
    /// Wire a renderer's particle system and light manager (either may be null).
    void bindRenderer(VfxSystem* vfx, Graphics::LightManager* lights);

    /// Presets drawn by the current particle pass (additive, emissive). The others load and report drawn:false.
    static bool presetDrawn(const std::string& preset);
    /// true for the VEIL presets (smoke, mist, steam, dust): lit + alpha-blended, not additive glow (M2).
    static bool presetVeil(const std::string& preset);
    static const std::vector<std::string>& presetNames();

    /// Replace every emitter (absent / empty = none). Returns "" or the first error ("ambient_vfx[2]: ...");
    /// on error nothing is loaded and the old emitters stay.
    std::string load(const nlohmann::json& emitters);
    static std::string validate(const nlohmann::json& emitters);

    /// Per frame: dt seconds at the camera.
    void update(float dt, const glm::vec3& camera);
    void clear();   ///< remove every emitter and its light

    bool setActive(const std::string& id, bool active);
    void reset();   ///< restart every sequence from its seed

    size_t size() const { return states_.size(); }
    const State* find(const std::string& id) const;
    size_t liveEstimate() const;   ///< particles the emitters keep alive at their rates (budget input)
    nlohmann::json list() const;
    /// "ambient_vfx" (list), "ambient_vfx/set_active" {id, active}, "ambient_vfx/reset".
    nlohmann::json api(const std::string& action, const nlohmann::json& params);

    static constexpr size_t kParticleBudget = 3000;

private:
    void dropLight(State& s);
    std::vector<State> states_;
    Sink sink_;
    LightAdd lightAdd_;
    LightSet lightSet_;
    LightRemove lightRemove_;
};

} // namespace Core
} // namespace Phyxel
