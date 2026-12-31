#pragma once

#include "core/InitiativeTracker.h"
#include "core/DiceSystem.h"

#include <algorithm>
#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

/// Which combat ruleset the game runs. Locked per-game (read once from
/// game.json `combat.mode`); the engine does not switch mid-session.
///   - RealTime : the souls-style FSM combat (CombatBehavior / CombatSystem).
///   - TurnBased: D&D-style initiative + action economy (InitiativeTracker).
enum class CombatMode { RealTime, TurnBased };

CombatMode  combatModeFromString(const std::string& s);  ///< "turn_based" → TurnBased, else RealTime
const char* combatModeToString(CombatMode m);

/// CombatDirector — the single source of truth for "are we in combat, whose
/// turn is it, and what mode are we playing." Every other system (UI, AI,
/// input) queries the director rather than holding its own combat flags.
///
/// It owns the InitiativeTracker and the participant→side mapping, and runs the
/// encounter lifecycle. In TurnBased mode it drives initiative + rounds; in
/// RealTime mode it only tracks the in-combat flag and combatant sides (turn
/// queries are inert). It stays headless — it operates on entity-ID strings and
/// has no scene/render dependency, so it remains unit-testable like the systems
/// it wraps. The host decides who lives/dies and feeds that back via
/// removeCombatant(); the director reacts (auto-ending when a side is wiped).
class CombatDirector {
public:
    /// One creature entering an encounter.
    struct Combatant {
        std::string entityId;
        bool isPlayerSide   = false;  ///< player + allies vs. enemies
        int  initiativeBonus = 0;     ///< DEX mod etc., used when auto-rolling initiative
        int  speed          = 30;     ///< movement in feet (per turn)
    };

    // -----------------------------------------------------------------------
    // Mode (set once from game.json; default RealTime so existing games are inert)
    // -----------------------------------------------------------------------
    void       setMode(CombatMode m) { m_mode = m; }
    CombatMode mode() const          { return m_mode; }
    bool       isTurnBased() const   { return m_mode == CombatMode::TurnBased; }

    // -----------------------------------------------------------------------
    // Encounter lifecycle
    // -----------------------------------------------------------------------

    /// Begin an encounter. In TurnBased mode this rolls initiative (1d20 +
    /// each combatant's bonus) and sorts the turn order; in RealTime mode it
    /// just marks combat active and records sides. No-op if already in combat.
    void beginEncounter(const std::vector<Combatant>& combatants, DiceSystem& dice);

    /// Convenience overload using an internal DiceSystem.
    void beginEncounter(const std::vector<Combatant>& combatants);

    /// End the encounter and clear all combat state.
    void endEncounter();

    /// What removeFallen did: the combatants it took out, and whether that ended the encounter in a win
    /// (the enemy side emptied while the player side stands) or a loss (the player side emptied).
    struct SweepResult {
        std::vector<std::string> removed;
        bool victory = false;
        bool defeat  = false;
    };
    /// Remove every combatant that `isAlive` says is gone -- killed by any path (combat damage, the health API,
    /// kill_entity, a script) or no longer registered. Ends the encounter when a side empties (feedback
    /// 2026-12-17: a real-time encounter whose enemies died through the health API never ended). Call each frame.
    SweepResult removeFallen(const std::function<bool(const std::string& entityId)>& isAlive);

    bool inCombat() const { return m_inCombat; }

    /// The turn-based combat HUD (round banner, initiative list, turn label) has something to show: a turn-based
    /// encounter with at least one combatant in its order. False in RealTime mode even while in combat (feedback
    /// 2026-12-20: "COMBAT - Round 0" and an empty Initiative panel covered a real-time game).
    bool turnOrderActive() const {
        return m_inCombat && isTurnBased() && m_tracker.isCombatActive() && !m_tracker.turnOrder().empty();
    }

    // -----------------------------------------------------------------------
    // Turn flow (TurnBased only — inert in RealTime)
    // -----------------------------------------------------------------------

    /// Advance to the next participant's turn. Returns the new current entity
    /// id (empty in RealTime or when not in combat).
    const std::string& advanceTurn();

    const std::string& currentEntityId() const;
    int                currentRound() const;
    bool               isEntityTurn(const std::string& entityId) const;

    /// True when it is currently a player-side combatant's turn.
    bool isPlayerTurn() const;

    // -----------------------------------------------------------------------
    // Sides & survival
    // -----------------------------------------------------------------------

    bool isPlayerSide(const std::string& entityId) const;
    bool isCombatant(const std::string& entityId) const { return m_side.count(entityId) != 0; }
    /// Every combatant id in the encounter (both sides), sorted. Real-time mode never fills the initiative
    /// tracker, so this is the list a real-time cursor pick or default-attack target search walks.
    std::vector<std::string> combatantIds() const {
        std::vector<std::string> ids;
        ids.reserve(m_side.size());
        for (const auto& [id, side] : m_side) { (void)side; ids.push_back(id); }
        std::sort(ids.begin(), ids.end());
        return ids;
    }

    /// Remove a combatant (death / fled). Auto-ends the encounter if this
    /// leaves one side with no combatants.
    void removeCombatant(const std::string& entityId);

    bool playerSideWiped() const;  ///< true once every player-side combatant is gone
    bool enemySideWiped() const;   ///< true once every enemy-side combatant is gone

    int playerSideCount() const;
    int enemySideCount() const;

    // -----------------------------------------------------------------------
    // Direct access for systems that still consume the tracker
    // (CombatAISystem, renderCombatHUD). Prefer the director's own queries.
    // -----------------------------------------------------------------------
    InitiativeTracker&       initiative()       { return m_tracker; }
    const InitiativeTracker& initiative() const { return m_tracker; }

    // -----------------------------------------------------------------------
    // Serialization
    // -----------------------------------------------------------------------
    nlohmann::json toJson() const;
    void fromJson(const nlohmann::json& j);

private:
    CombatMode        m_mode     = CombatMode::RealTime;
    InitiativeTracker m_tracker;
    bool              m_inCombat = false;

    // entityId → isPlayerSide. Kept independent of the tracker so RealTime
    // mode (which never populates the tracker) still answers side queries.
    std::unordered_map<std::string, bool> m_side;

    static const std::string s_empty;
};

} // namespace Core
} // namespace Phyxel
