#pragma once

#include "core/TurnActor.h"
#include "core/DiceSystem.h"
#include "core/DamageTypes.h"

#include <string>
#include <vector>
#include <functional>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {

namespace Scene { class Entity; }
namespace Graphics { class Camera; }
namespace Core { class CombatDirector; class EntityRegistry; class CombatSystem;
                 class SpellcasterComponent; struct CharacterSheet; }

namespace Core {

/// Drives the PLAYER's turn in turn-based combat. The mirror of CombatAISystem:
/// it binds a TurnActor to the player's live character + this turn's ActionBudget
/// and executes intents — but the intents come from the player (input / UI / HTTP),
/// not an AI. Move debits the movement budget; attack spends the action and
/// resolves d20-vs-AC, routing damage through the unified CombatSystem funnel.
///
/// Headless: operates on entity-ID strings + an injected body provider, so the
/// move/turn-flow logic is unit-testable. See docs/TurnBasedCombat.md S5.
class PlayerTurnController {
public:
    // -----------------------------------------------------------------------
    // Wiring
    // -----------------------------------------------------------------------
    void setCombatDirector(CombatDirector* d)        { m_director = d; }
    void setEntityRegistry(EntityRegistry* r)        { m_registry = r; }
    void setCombatSystem(CombatSystem* c)            { m_combat = c; }

    using BodyProvider = std::function<ITurnActorBody*(Scene::Entity*)>;
    void setBodyProvider(BodyProvider p)             { m_bodyProvider = std::move(p); }
    /// Route planner for moves (G-136): from the body's position to the goal, returning
    /// the waypoints to walk (the host answers with the NPCs' NavGraph route, e.g.
    /// ClickToMove::planPath). Empty result = no route (the move is refused). Unset =
    /// straight line, as before.
    using PathProvider = std::function<std::vector<glm::vec3>(const glm::vec3& from, const glm::vec3& to)>;
    void setPathProvider(PathProvider p)             { m_pathProvider = std::move(p); }
    /// Voxel solidity for the ground pick (G-136): with it, the point under the cursor is
    /// the first solid cube along the camera ray (its top face), so a click on a slope,
    /// a ledge or a stair lands where the cursor is; without it the pick falls back to the
    /// plane at the player's feet.
    using SolidProvider = std::function<bool(const glm::ivec3&)>;
    void setSolidProvider(SolidProvider p)           { m_solidProvider = std::move(p); }

    /// A host-supplied VETO on where a combat move may go. Return true if the point is an
    /// allowed destination. Consulted for the requested point AND for every waypoint of the
    /// route, because a trigger fires when the player ENTERS its region, not when the move ends.
    /// Ravenmere G-139: the host forbids the scene-exit regions while an encounter is running,
    /// so a move cannot spend the player's budget walking them out of the fight.
    using DestinationFilter = std::function<bool(const glm::vec3& point)>;
    void setDestinationFilter(DestinationFilter f)   { m_destinationFilter = std::move(f); }

    /// The controlled player's entity id (must match its id in the encounter).
    void setPlayerEntityId(const std::string& id)    { m_playerId = id; }
    const std::string& playerEntityId() const        { return m_playerId; }

    // -----------------------------------------------------------------------
    // Per-frame
    // -----------------------------------------------------------------------
    void tick(float dt);

    // -----------------------------------------------------------------------
    // Intents (from input / UI / HTTP). Return false if not allowed right now.
    // -----------------------------------------------------------------------

    /// Walk the player toward a world point, spending movement.
    bool requestMove(const glm::vec3& worldPoint);

    // ── Click-to-act (BG3 mouse combat) ─────────────────────────────────────
    // Resolve a screen click under ANY camera projection (perspective third-
    // person or the orthographic tactical overhead) into a combat intent: a
    // living enemy combatant near the cursor → Attack; otherwise the ground
    // point under the cursor → Move. Projection-agnostic (inverse view-proj).
    struct PickResult {
        enum class Kind { None, Attack, Move };
        Kind kind = Kind::None;
        std::string targetId;      // Attack
        glm::vec3 point{0.0f};     // Move destination (on y = groundY)
    };
    PickResult resolvePick(const Graphics::Camera& cam, glm::vec2 screenPx,
                           glm::vec2 viewportPx, float groundY) const;
    /// Project an entity's position (chest height) to screen pixels. Returns
    /// false if the entity is unknown or behind the camera. Shares the exact
    /// math resolvePick uses — probes verify one and trust the other.
    bool screenOf(const Graphics::Camera& cam, const std::string& entityId,
                  glm::vec2 viewportPx, glm::vec2& outPx, float yOffset = 0.9f) const;
    /// G-121: the screen-space box a character occupies (feet to head, capsule width,
    /// a few px of padding) - the hot zone for hover/click. False when the entity is
    /// unknown or behind the camera. Public and pure so the pick can be tested.
    static bool screenBoxOf(const Graphics::Camera& cam, const Scene::Entity* e,
                            glm::vec2 viewportPx, glm::vec2& outMin, glm::vec2& outMax);
    /// resolvePick + execute (Attack → select+requestAttack; Move → requestMove).
    /// Returns "attack" / "move" / "none" for callers to report.
    const char* requestPickAt(const Graphics::Camera& cam, glm::vec2 screenPx,
                              glm::vec2 viewportPx, float groundY);

    /// Attack a target entity by id (must be in reach + action available).
    bool requestAttack(const std::string& targetId);

    /// Cast a spell (by SpellRegistry id) at a target. Spends the action (or the
    /// bonus action for bonus-action spells), resolves attack-roll / saving-throw
    /// / auto-hit and applies damage or healing through the funnel, and drives
    /// the cast animation + VFX via the injected cast executor (damage lands on
    /// the animation's release frame). Returns false if it can't be cast now.
    bool castSpell(const std::string& spellId, const std::string& targetId);

    /// End the player's turn now (advances the director).
    void endTurn();

    /// Host hook that plays the cast animation + VFX and calls onRelease at the
    /// release frame (or immediately when not animated). Keeps the controller
    /// free of scene/VFX dependencies.
    using CastExecutor = std::function<void(const std::string& spellId,
                                            const std::string& targetId,
                                            const glm::vec3& targetPos,
                                            std::function<void()> onRelease)>;
    void setCastExecutor(CastExecutor e) { m_castExecutor = std::move(e); }

    // -----------------------------------------------------------------------
    // Queries (for UI / control suppression)
    // -----------------------------------------------------------------------

    /// True when it is the player's turn in active turn-based combat and we are
    /// bound — i.e. the tactical controls should be active and the real-time
    /// movement/attack input must be suppressed.
    bool isPlayerTurnActive() const { return m_bound; }

    bool isBusy() const { return m_turnActor.isBusy(); }
    const ActionBudget* budget() const;       ///< nullptr if not bound
    float movementRemainingUnits() const { return m_turnActor.movementRemainingUnits(); }
    float reachFeet() const { return m_reachFeet; }
    /// Foe the player is walking toward to attack (empty when not approaching).
    const std::string& approachTarget() const { return m_approachTargetId; }
    int   attackBonus() const { return m_attackBonus; }

    // -----------------------------------------------------------------------
    // Targeting preview (S6) — no RNG; for the UI + headless queries
    // -----------------------------------------------------------------------

    /// Probability [0,1] the player's attack hits the target (AttackResolver
    /// math, pseudo-AC). Returns 0 if the target is missing/dead.
    float hitChanceVs(const std::string& targetId) const;

    /// The target's pseudo-AC (8 + floor(HP%·6)); 0 if missing.
    int   targetAC(const std::string& targetId) const;

    /// Horizontal distance from the player to the target in world units (-1 if missing).
    float distanceTo(const std::string& targetId) const;

    /// True if the target is within melee reach right now.
    bool  inReachOf(const std::string& targetId) const;

    /// Soft target selection for the HUD hit-chance readout (set by hover/click).
    void setSelectedTarget(const std::string& id) { m_selectedTarget = id; }
    const std::string& selectedTarget() const { return m_selectedTarget; }

    /// Enemy combatants that an area spell centered on `center` would affect —
    /// for the AoE preview. Empty if the spell is unknown or not an area spell.
    std::vector<std::string> aoeTargetsAt(const std::string& spellId, const glm::vec3& center) const;

    // -----------------------------------------------------------------------
    // Tuning (player attack profile; refine from held weapon / sheet later)
    // -----------------------------------------------------------------------
    void setReachFeet(float f)         { if (f > 0.0f) m_reachFeet = f; }
    void setAttackBonus(int b)         { m_attackBonus = b; }
    void setDamageDice(const std::string& d) { m_damageDice = d; }
    /// The item the player wields: one with a "weapon" block resolves the attack through WeaponStrike
    /// (docs/WeaponProperties.md) with attackBonus as the wielder's bonus; otherwise the damage dice above.
    void setWeaponItemProvider(std::function<std::string()> p) { m_weaponItemProvider = std::move(p); }
    const nlohmann::json& lastStrike() const { return m_lastStrike; }
    void setDamageType(DamageType t)   { m_damageType = t; }
    void setSpellAttackBonus(int b)    { m_spellAttackBonus = b; }
    void setSpellSaveDC(int dc)        { m_spellSaveDC = dc; }
    void setCasterLevel(int lvl)       { if (lvl > 0) m_casterLevel = lvl; }

    /// Bind the caster's REAL spellcasting state. Once set, castSpell enforces
    /// known/prepared + slot availability and SPENDS a slot for leveled spells
    /// (cantrips stay free), and the save DC / spell attack bonus derive from
    /// the component's casting ability + the sheet's proficiency instead of the
    /// stopgap constants above. Either pointer may be null (unbound = old
    /// behavior); the caller owns both.
    void setSpellcaster(SpellcasterComponent* caster, const CharacterSheet* sheet) {
        m_caster = caster;
        m_casterSheet = sheet;
    }
    SpellcasterComponent* spellcaster() const { return m_caster; }

    /// Effective save DC / spell attack bonus (derived when a caster is bound).
    int effectiveSaveDC() const;
    int effectiveSpellAttackBonus() const;

    /// Why a spell can't be cast right now: "" when it CAN. Drives the hotbar's
    /// disabled state and the refusal log — one authority, no divergence.
    std::string castBlockedReason(const std::string& spellId) const;

private:
    void beginPlayerTurn(Scene::Entity* playerEntity);
    void unbind();
    void resolvePlayerAttack(Scene::Entity* target, const std::string& targetId);
    Scene::Entity* lookup(const std::string& id) const;
    static int pseudoAC(Scene::Entity* e);
    std::vector<std::string> gatherAreaTargets(const glm::vec3& center, float radiusFeet) const;

    CombatDirector* m_director = nullptr;
    EntityRegistry* m_registry = nullptr;
    CombatSystem*   m_combat   = nullptr;
    BodyProvider    m_bodyProvider;
    PathProvider    m_pathProvider;
    SolidProvider   m_solidProvider;
    DestinationFilter m_destinationFilter;

    std::string m_playerId;
    std::string m_selectedTarget;
    bool        m_bound = false;

    TurnActor m_turnActor;
    DiceSystem m_dice;

    // Pending-attack tracking: resolve damage once when the swing completes.
    bool        m_resolvingAttack = false;
    std::string m_attackTargetId;
    /// G-102 (BG3): an attack on a foe out of reach first WALKS into reach (movement
    /// budget permitting) and swings on arrival. Set while the approach is under way.
    std::string m_approachTargetId;

    float       m_reachFeet   = 5.0f;
    int         m_attackBonus = 5;
    std::string m_damageDice  = "1d6+3";
    std::function<std::string()> m_weaponItemProvider;
    nlohmann::json m_lastStrike;
    DamageType  m_damageType  = DamageType::Physical;

    // Spellcasting profile. FALLBACKS only — used when no SpellcasterComponent
    // is bound (setSpellcaster). With one bound, DC/attack derive from the
    // caster's ability + proficiency and slots are really spent.
    int          m_spellAttackBonus = 5;
    int          m_spellSaveDC      = 13;
    int          m_casterLevel      = 1;
    CastExecutor m_castExecutor;

    SpellcasterComponent* m_caster      = nullptr;   // not owned
    const CharacterSheet* m_casterSheet = nullptr;   // not owned
};

} // namespace Core
} // namespace Phyxel
