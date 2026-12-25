#pragma once

#include "core/DamageTypes.h"
#include "core/WeaponStrike.h"
#include "core/ConditionSystem.h"

#include <string>
#include <unordered_map>
#include <vector>
#include <functional>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {

namespace Scene { class Entity; }
namespace Core { class EntityRegistry; }
namespace Core { class SoundRegistry; }

namespace Core {

// ============================================================================
// DamageEvent — dispatched when damage is dealt
// ============================================================================
struct DamageEvent {
    std::string attackerId;
    std::string targetId;
    float amount = 0.0f;
    float actualDamage = 0.0f; // After armor/resistance
    DamageType type = DamageType::Physical;
    glm::vec3 knockback{0.0f};
    bool killed = false;
    std::string hitBone;  // Name of the bone AABB that was hit (empty if not bone-tested)
    nlohmann::json strike;  // the StrikeResult when a weapon profile resolved the hit (docs/WeaponProperties.md)
    std::string hand;       // H3: "main" | "off" for a swing from performAttack ("" = not a hand strike)

    nlohmann::json toJson() const {
        nlohmann::json j = {
            {"attackerId", attackerId},
            {"targetId", targetId},
            {"amount", amount},
            {"actualDamage", actualDamage},
            {"type", damageTypeToString(type)},
            {"killed", killed}
        };
        if (!hitBone.empty()) j["hitBone"] = hitBone;
        if (!strike.is_null()) j["strike"] = strike;
        if (!hand.empty()) j["hand"] = hand;
        return j;
    }
};

// ============================================================================
// CombatSystem — handles attack resolution and damage delivery
// ============================================================================
class CombatSystem {
public:
    /// Height of the standing body a swing is measured against, from the target's feet (its position).
    static constexpr float kBodyColumnHeight = 1.8f;

    /// Attack parameters for a single strike.
    struct AttackParams {
        std::string attackerId;
        glm::vec3 attackerPos{0.0f};
        glm::vec3 attackerForward{0.0f, 0.0f, 1.0f};
        float damage = 1.0f;
        float reach = 1.5f;
        // Optional second reach test from the attacker's body with the item's authored reach (0 = hand only).
        glm::vec3 bodyOrigin{0.0f};
        float bodyReach = 0.0f;
        float coneAngleDeg = 90.0f;    // How wide the attack cone is
        DamageType damageType = DamageType::Physical;
        float knockbackForce = 2.0f;
        // The attacker entity, excluded from its own hit by pointer. Robust
        // when attackerId is a display label (e.g. "player") that differs from
        // the attacker's registered id — id-only self-exclusion would miss it
        // and the attacker would strike (and knock back) itself.
        const Scene::Entity* attackerEntity = nullptr;
        // A weapon profile resolves each target in the cone through WeaponStrike (dice, crits, typed and conditional
        // parts, resistances, to-hit), read against the target's combat traits; `damage` is then ignored. Null =
        // the flat `damage` (unchanged behaviour). Owned by the caller for the call.
        const WeaponProfile* weapon = nullptr;
        std::string weaponItemId;          // which item the profile came from (event / condition source)
        bool twoHanded = false;
        std::string hand = "main";         // H3: which hand swings ("main" | "off"), reported on every event
        float damageScale = 1.0f;          // e.g. a heavy swing; applied to the resolved total
        // Every resolved strike, hits AND misses, in cone order: {"targetId", ...StrikeResult}. Optional.
        std::vector<nlohmann::json>* strikeLog = nullptr;
    };

    /// The strike context for `attacker` swinging at `target`: target tags/species/AC/resistances/saves from its
    /// combat traits (AC falls back to an NPC character sheet, else 10), the wielder's alignment, two-handedness.
    /// `resistances` receives the target's 5e set and must outlive the context.
    static StrikeContext strikeContextFor(const Scene::Entity* attacker, const Scene::Entity& target,
                                          bool twoHanded, DamageResistances& resistances);

    /// A turn-based / queued weapon attack with `itemId`'s "weapon" block: rolls to hit (mode "turn") with
    /// `attackBonus` against `targetAC` (the caller's AC rule; the target's authored combat.armorClass wins), applies
    /// the resolved total through applyDamage (or the target's health when `combat` is null). Returns the
    /// StrikeResult JSON, or null when the item has no usable weapon block (the caller keeps its own dice).
    static nlohmann::json strikeWithItem(CombatSystem* combat, const std::string& itemId,
                                         const Scene::Entity* attacker, const std::string& attackerId,
                                         Scene::Entity* target, const std::string& targetId,
                                         int attackBonus, int targetAC);

    /// Perform an attack: find targets in range/cone, deal damage.
    /// Returns list of DamageEvents for all entities hit.
    std::vector<DamageEvent> performAttack(
        const AttackParams& params,
        EntityRegistry& registry);

    /// Single entry point for dealing damage to one entity. Mutates the
    /// target's HealthComponent, sets its i-frame timer, applies knockback,
    /// builds the DamageEvent, and dispatches the onDamage callback. Both the
    /// real-time melee path (performAttack) and turn-based / scripted callers
    /// route through here, so death, hit reactions, and events stay consistent
    /// (single source of truth — see docs/TurnBasedCombat.md S2).
    ///
    /// Returns the resulting event. If the target is null, has no health, or is
    /// already dead, returns an event with actualDamage 0 and does NOT dispatch.
    DamageEvent applyDamage(
        Scene::Entity* target,
        const std::string& targetId,
        float amount,
        const std::string& sourceId,
        DamageType type = DamageType::Physical,
        const glm::vec3& knockback = glm::vec3(0.0f),
        const std::string& hitBone = "",
        bool weaponsClash = false);   ///< target was MID-SWING too → metal clang, not flesh

    /// Get/set invulnerability duration (seconds after taking damage).
    float getInvulnerabilityDuration() const { return m_invulnDuration; }
    void setInvulnerabilityDuration(float seconds) { m_invulnDuration = seconds; }

    /// Check if an entity is still in invulnerability frames.
    bool isInvulnerable(const std::string& entityId) const;

    /// Shared eligibility check for non-melee delivery systems. Projectile
    /// weapons need the same post-hit and dodge i-frames as performAttack().
    bool canDamage(const Scene::Entity* target, const std::string& entityId) const;

    /// Update invulnerability timers and condition durations. Call each frame.
    void update(float dt);

    // --- Conditions (docs/WeaponProperties.md W4) -------------------------------------------------------
    /// The live conditions every combat path reads and writes (on-hit Stunned, ...). Timed ones expire in update().
    ConditionSystem&       conditions()       { return m_conditions; }
    const ConditionSystem& conditions() const { return m_conditions; }
    /// True while a condition strips the entity's actions (Stunned, Paralyzed, Unconscious, Petrified,
    /// Incapacitated): its attacks and moves are skipped by the combat behaviors and the player's attack input.
    bool isActionBlocked(const std::string& entityId) const { return m_conditions.isIncapacitated(entityId); }
    /// An entity's live conditions: [{type, durationRemaining, sourceEntityId, description}] ([] = none).
    nlohmann::json conditionsJson(const std::string& entityId) const;
    /// The condition-driven part of a strike: the target's conditions (for `when` gates) and melee
    /// advantage/disadvantage from both sides' conditions.
    void decorateStrikeContext(StrikeContext& ctx, const std::string& attackerId,
                               const std::string& targetId) const;
    /// Apply a delivered hit's triggered on-hit conditions to the target. Returns the applied list
    /// [{condition, seconds, targetId, sourceId, item}] (also sent to the condition callback).
    nlohmann::json applyOnHit(const StrikeResult& strike, const std::string& attackerId,
                              const std::string& targetId, const std::string& itemId);
    using OnConditionCallback = std::function<void(const nlohmann::json&)>;
    void setOnCondition(OnConditionCallback cb) { m_onCondition = std::move(cb); }
    /// While equipped: heal the wielder at the weapon's regeneration.wielderHealthPerSecond (alive, below max).
    /// Returns the health restored this tick.
    static float tickWielderRegeneration(Scene::Entity* wielder, const WeaponProfile& weapon, float dt);
    /// `requiresMode: "penalty"` weapon in an unqualified hand: the strike rolls at disadvantage. Returns the unmet
    /// requirements (empty = none / not a penalty weapon); the callers put them on the strike as requirementPenalty.
    static std::vector<std::string> applyRequirementPenalty(StrikeContext& ctx, const WeaponProfile& weapon,
                                                            const Scene::Entity* wielder);
    /// The same for an item id (the held / equipped weapon): its profile's rate is read once per item and cached.
    float tickItemRegeneration(Scene::Entity* wielder, const std::string& itemId, float dt);

    // ---- W5: weapon upgrade sockets (docs/WeaponProperties.md) ----
    /// Which upgrades sit in `wielder`'s copy of `itemId` (socket order, "" = empty). The host sets it so the player's
    /// inventory stack is read; unset, or for anyone else, the wielder's combat.weaponUpgrades.
    using SocketsProvider = std::function<std::vector<std::string>(const Scene::Entity* wielder, const std::string& itemId)>;
    void setSocketsProvider(SocketsProvider p) { m_socketsProvider = std::move(p); m_regenRateByItem.clear(); }
    std::vector<std::string> socketsFor(const Scene::Entity* wielder, const std::string& itemId) const;
    /// The item's "weapon" block with the wielder's upgrades folded in (an empty profile without a block).
    WeaponProfile weaponFor(const Scene::Entity* wielder, const std::string& itemId) const;

    /// Callback for damage events (for game events, sound, VFX, etc.)
    using OnDamageCallback = std::function<void(const DamageEvent&)>;
    void setOnDamage(OnDamageCallback cb) { m_onDamage = std::move(cb); }

    /// Combat audio (impact thud/clang, pain grunt, death scream) emitted at
    /// the target's position from inside applyDamage — the single damage entry
    /// point — so EVERY host (editor and standalone/packaged games) gets
    /// combat sound without per-host wiring. Optional: null = silent combat
    /// (the pre-catalog behavior).
    void setSoundRegistry(SoundRegistry* registry) { m_soundRegistry = registry; }
    /// For combat behaviors (swing whoosh, battle cries) — they already carry
    /// a CombatSystem* in NPCContext, so this needs no extra plumbing.
    SoundRegistry* getSoundRegistry() const { return m_soundRegistry; }

    /// Optional external invulnerability predicate. When set and it returns true
    /// for a candidate target, the hit is skipped (in addition to the post-hit
    /// i-frame timers). Used for dodge i-frames: the host checks the target's
    /// AnimatedVoxelCharacter::isDodgeInvulnerable(). Decoupled so CombatSystem
    /// has no scene dependency and the same hook covers player AND NPC dodges.
    using InvulnerabilityQuery = std::function<bool(const Scene::Entity*)>;
    void setInvulnerabilityQuery(InvulnerabilityQuery q) { m_invulnQuery = std::move(q); }

private:
    float m_invulnDuration = 0.5f;
    std::unordered_map<std::string, float> m_invulnTimers; // entityId → remaining time
    OnDamageCallback m_onDamage;
    InvulnerabilityQuery m_invulnQuery;
    SoundRegistry* m_soundRegistry = nullptr;
    ConditionSystem m_conditions;
    SocketsProvider m_socketsProvider;
    std::unordered_map<std::string, float> m_regenRateByItem;   // itemId -> wielderHealthPerSecond (0 = none)
    OnConditionCallback m_onCondition;
};

} // namespace Core
} // namespace Phyxel
