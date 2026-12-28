#pragma once

#include "core/DamageTypes.h"
#include "core/DiceSystem.h"
#include "core/TurnActor.h"

#include <deque>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Scene { class Entity; }
namespace Core {

class CombatDirector;
class CombatSystem;
class EntityRegistry;

/// Player-side real-time-with-pause combat orchestration.
///
/// Free-action character controls can play a swing, and PlayerTurnController
/// can resolve an initiative turn, but neither contract represents KOTOR-style
/// play: select a foe, queue actions while time is stopped, automatically close
/// to weapon range, and resolve the queued attack through CombatSystem. This
/// headless controller owns that missing layer. Rendering/input remain host
/// concerns; the controller drives an ITurnActorBody so standalone games and
/// tests use the same state machine.
class RealTimePlayerCombat {
public:
    enum class State { Idle, Approaching, Attacking };

    struct QueuedAction {
        uint64_t sequence = 0;
        std::string targetId;
    };

    struct Event {
        uint64_t sequence = 0;
        std::string type;       ///< queued, approach, attack_started, hit, miss, cancelled
        std::string targetId;
        float damage = 0.0f;
        std::string reason;     ///< terminal/readable cause for cancelled events
        nlohmann::json strike;  ///< the StrikeResult when the wielded item has a weapon block
    };

    using BodyProvider = std::function<ITurnActorBody*(Scene::Entity*)>;
    using PathProvider = std::function<std::vector<glm::vec3>(
        const glm::vec3& from, const glm::vec3& to)>;

    void setCombatDirector(CombatDirector* value) { director_ = value; }
    void setEntityRegistry(EntityRegistry* value) { registry_ = value; }
    void setCombatSystem(CombatSystem* value) { combat_ = value; }
    void setBodyProvider(BodyProvider value) { bodyProvider_ = std::move(value); }
    void setPathProvider(PathProvider value) { pathProvider_ = std::move(value); }
    void setPlayerEntityId(std::string value) { playerId_ = std::move(value); }
    const std::string& playerEntityId() const { return playerId_; }

    /// Queue one weapon attack. Valid while running or tactically paused.
    /// The target must be a live enemy in the active real-time encounter.
    bool queueAttack(const std::string& targetId);
    bool queueSelectedAttack();
    void clearQueue(const std::string& reason = "cleared");

    void setSelectedTarget(const std::string& targetId);
    const std::string& selectedTarget() const { return selectedTargetId_; }
    /// Nearest live enemy participant, or empty when none is valid.
    std::string nearestEnemy() const;

    /// Tactical pause freezes this controller. The host uses the same flag to
    /// freeze NPCs, projectiles, triggers, VFX, and character animation while
    /// keeping the attached gameplay camera and HUD alive.
    bool setPaused(bool paused);
    bool togglePaused() { return setPaused(!paused_); }
    bool paused() const { return paused_; }

    void tick(float dt);

    bool active() const;
    bool busy() const { return state_ != State::Idle; }
    State state() const { return state_; }
    static const char* stateName(State value);
    size_t queuedCount() const { return queue_.size() + (busy() ? 1u : 0u); }
    const std::deque<QueuedAction>& pendingActions() const { return queue_; }

    void setReachFeet(float value) { if (value > 0.0f) reachFeet_ = value; }
    void setAttackBonus(int value) { attackBonus_ = value; }
    void setDamageDice(std::string value) { damageDice_ = std::move(value); }
    void setDamageType(DamageType value) { damageType_ = value; }
    /// The item the player wields. When it has a "weapon" block, a queued attack resolves through WeaponStrike
    /// (its dice, crits, typed/conditional parts, rolled against the target's combat traits; docs/WeaponProperties.md)
    /// with attackBonus as the wielder's bonus. Unset, or an item without a block: the damage dice above.
    void setWeaponItemProvider(std::function<std::string()> provider) { weaponItemProvider_ = std::move(provider); }
    void setMaxQueuedActions(size_t value) { if (value > 0) maxQueuedActions_ = value; }

    const std::vector<Event>& events() const { return events_; }
    nlohmann::json telemetry(uint64_t since = 0, size_t limit = 64) const;

private:
    Scene::Entity* entity(const std::string& id) const;
    bool liveEnemy(const std::string& id) const;
    ITurnActorBody* body();
    bool inReach(const glm::vec3& targetPos) const;
    void beginNext();
    bool beginApproach(Scene::Entity& target, bool recovery = false);
    void beginAttack(Scene::Entity& target);
    void finishAttack(Scene::Entity* target);
    void cancelCurrent(const std::string& reason);
    void emit(std::string type, const std::string& targetId, float damage = 0.0f,
              std::string reason = {});
    void resetInactive();

    CombatDirector* director_ = nullptr;
    EntityRegistry* registry_ = nullptr;
    CombatSystem* combat_ = nullptr;
    BodyProvider bodyProvider_;
    PathProvider pathProvider_;
    std::string playerId_;
    std::string selectedTargetId_;
    ITurnActorBody* body_ = nullptr;

    std::deque<QueuedAction> queue_;
    QueuedAction current_;
    State state_ = State::Idle;
    bool paused_ = false;
    bool attackSawActive_ = false;
    float attackTimer_ = 0.0f;
    float noProgressTimer_ = 0.0f;
    float approachAttemptWalked_ = 0.0f;
    float approachRouteLength_ = 0.0f;
    int approachReplans_ = 0;
    glm::vec3 lastBodyPos_{0.0f};
    bool haveLastBodyPos_ = false;
    std::vector<glm::vec3> path_;
    size_t pathIndex_ = 0;

    float reachFeet_ = 5.0f;
    int attackBonus_ = 20;
    std::string damageDice_ = "1d6+2";
    std::function<std::string()> weaponItemProvider_;
    DamageType damageType_ = DamageType::Physical;
    size_t maxQueuedActions_ = 4;
    uint64_t nextActionSequence_ = 1;
    uint64_t nextEventSequence_ = 1;
    DiceSystem dice_;
    std::vector<Event> events_;

    static constexpr float kUnitsPerFoot = kDefaultWorldUnitsPerFoot;
    static constexpr float kArrivalEpsilon = 0.30f;
    static constexpr float kAttackTimeout = 3.0f;
    static constexpr float kApproachStallTimeout = 1.5f;
    static constexpr int kMaxApproachReplans = 2;
    static constexpr size_t kMaxEvents = 256;
};

} // namespace Core
} // namespace Phyxel
