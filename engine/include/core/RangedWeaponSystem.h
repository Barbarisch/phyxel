#pragma once

#include "core/CombatSystem.h"

#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

class EntityRegistry;

/// One authoritative travelling weapon shot. VFX may mirror it, but this
/// system alone decides whether and when damage arrives.
struct RangedShot {
    std::string id;
    std::string sourceId;
    std::string targetId;
    std::string weaponId;
    glm::vec3 position{0.0f};
    glm::vec3 targetOffset{0.0f, 0.9f, 0.0f};
    glm::vec3 initialTarget{0.0f};
    float speed = 28.0f;
    float maxDistance = 30.0f;
    float traveled = 0.0f;
    float impactRadius = 0.65f;
    float damage = 1.0f;
    DamageType damageType = DamageType::Physical;
    float knockbackForce = 0.0f;
    bool trackTarget = true;

    // Rendering payload copied from ItemDefinition::ranged.
    glm::vec3 color{1.0f, 0.18f, 0.08f};
    float coreSize = 0.10f;
    float trailRate = 85.0f;
    float trailLifetime = 0.12f;
    float trailSize = 0.055f;
    float intensity = 2.4f;
    bool light = true;
    float lightRadius = 3.5f;
    float lightIntensity = 2.0f;
    std::string arrivalEffect = "spark";
};

struct RangedShotEvent {
    enum class Type { Cue, Launched, Impact, Blocked, Missed };
    Type type = Type::Launched;
    uint64_t sequence = 0;
    std::string shotId;
    std::string sourceId;
    std::string targetId;
    std::string weaponId;
    glm::vec3 position{0.0f};
    bool light = false;
    float lightRadius = 0.0f;
    float lightIntensity = 0.0f;
    DamageEvent damage;
    std::string visualId; ///< Renderer mirror created for this launch, if any.
    std::string cue;      ///< semantic pose / muzzle flash / firearm audio cue
    bool visualTracksTarget = false;
};

/// Reusable gameplay projectile service for bows, thrown weapons, firearms,
/// and energy weapons. It is deliberately renderer-free and headless-testable.
class RangedWeaponSystem {
public:
    using SegmentClearQuery = std::function<bool(const glm::vec3&, const glm::vec3&)>;
    using ShotCallback = std::function<std::string(const RangedShot&)>;
    using EventCallback = std::function<void(const RangedShotEvent&)>;

    RangedWeaponSystem(EntityRegistry* registry = nullptr,
                       CombatSystem* combat = nullptr)
        : m_registry(registry), m_combat(combat) {}

    void setEntityRegistry(EntityRegistry* registry) { m_registry = registry; }
    void setCombatSystem(CombatSystem* combat) { m_combat = combat; }
    void setSegmentClearQuery(SegmentClearQuery query) { m_segmentClear = std::move(query); }
    void setLaunchCallback(ShotCallback callback) { m_onLaunch = std::move(callback); }
    void setEventCallback(EventCallback callback) { m_onEvent = std::move(callback); }

    /// Launch a shot. Returns its stable id, or empty when target/range/LOS is
    /// invalid. The caller supplies the live muzzle origin.
    std::string fire(RangedShot shot);
    void recordCue(const std::string& sourceId, const std::string& targetId,
                   const std::string& weaponId, const std::string& cue,
                   const glm::vec3& position = glm::vec3(0.0f));
    void update(float dt);
    void clear();

    size_t activeCount() const { return m_shots.size(); }
    const std::vector<RangedShot>& activeShots() const { return m_shots; }
    std::vector<RangedShotEvent> drainEvents();

    /// Non-destructive automation telemetry. `since` is an event sequence from
    /// a previous response; totals remain lifetime counters until clear().
    nlohmann::json telemetry(uint64_t since = 0, size_t limit = 64) const;

private:
    glm::vec3 targetPoint(const RangedShot& shot) const;
    void emit(RangedShotEvent event);

    EntityRegistry* m_registry = nullptr;
    CombatSystem* m_combat = nullptr;
    SegmentClearQuery m_segmentClear;
    ShotCallback m_onLaunch;
    EventCallback m_onEvent;
    std::vector<RangedShot> m_shots;
    std::vector<RangedShotEvent> m_events;
    uint64_t m_nextId = 0;
    uint64_t m_nextEventSequence = 0;
    uint64_t m_launched = 0;
    uint64_t m_impacts = 0;
    uint64_t m_blocked = 0;
    uint64_t m_missed = 0;
    uint64_t m_cues = 0;
    float m_damageDealt = 0.0f;
};

} // namespace Core
} // namespace Phyxel
