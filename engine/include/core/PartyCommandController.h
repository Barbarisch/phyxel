#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <set>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace Phyxel::Core {

class Party;

/// Player-facing party command queues for real-time-with-pause games.
///
/// This class deliberately does not know how an attack, ability, or item is
/// animated. A host supplies one executor and receives the same typed command
/// for every controllable character. That keeps selection/queue/UI semantics
/// reusable across games while combat, spell, and inventory systems remain the
/// authoritative action implementations.
class PartyCommandController {
public:
    enum class ActionType { Attack, Ability, Item };
    enum class AiPolicy { Manual, Assist, Defensive, Hold };
    enum class ExecutionStatus { Running, Succeeded, Failed };

    struct Command {
        uint64_t sequence = 0;
        std::string actorId;
        ActionType type = ActionType::Attack;
        std::string actionId;  ///< ability/item id; empty for a basic attack
        std::string targetId;
        int quantity = 1;
        bool started = false;
        bool isDefault = false;  ///< queued by the round scheduler's default attack, not by the player
    };

    struct Event {
        uint64_t sequence = 0;
        std::string type;      ///< selected, queued, started, hit, miss/status, cancelled, reordered
        Command command;
        std::string message;   ///< short player-readable feedback
    };

    using Executor = std::function<ExecutionStatus(const Command&, float)>;
    using AiProvider = std::function<std::optional<Command>(const std::string&, AiPolicy)>;
    using PauseRequester = std::function<void(const std::string& reason)>;
    using TargetAlive = std::function<bool(const std::string& entityId)>;

    /// Fixed combat rounds for real-time-with-pause games (game.json `combat.round_seconds`; docs/GameCreationGuide.md
    /// "Combat rounds"). With rounds on, during combat each controllable member STARTS at most one action per round,
    /// at the round boundary, in queue order; an action that is still running when the next round begins finishes
    /// first. Off (roundSeconds 0), a member starts its next action as soon as the last one ends.
    struct RoundOptions {
        float roundSeconds = 0.0f;
        bool defaultAttack = false;       ///< a Manual member with nothing queued attacks its last target (else the AI pick)
        bool pauseOnCombatStart = false;  ///< auto_pause.combat_start
        bool pauseOnRoundStart = false;   ///< auto_pause.round_start
        bool pauseOnQueueEmpty = false;   ///< auto_pause.queue_empty: a Manual member's player-queued actions ran out
        bool pauseOnMemberDown = false;   ///< auto_pause.member_down
        bool pauseOnTargetKilled = false; ///< auto_pause.target_killed (the host calls notifyTargetKilled)
        /// Event rules: "enemy_sighted" (a new enemy joins the fight, notifyEnemies), "action_menu" (the abilities
        /// panel opens in combat), "target_selected" (the player picks a target in combat), and any project rule
        /// ("hazard_sighted") that a trigger fires with {"type":"auto_pause_event","rule":...}. (EndarSpire2 2027-01-02)
        std::map<std::string, bool> pauseOnEvent;
        /// combat.queue_full: "refuse" (default) or "replace_newest" -- a new command on a full queue takes the
        /// place of the newest waiting one (the running action is never replaced).
        bool replaceNewestWhenFull = false;
        /// combat.queue_icons: icon image per queued action, keyed "<type>:<action>" (e.g. "ability:power_attack",
        /// "item:medpac") or "<type>" ("attack", "ability", "item") as the fallback. (EndarSpire2 2027-01-02)
        std::map<std::string, std::string> queueIcons;
        /// The icon for a command of this type/action: "<type>:<action>", then "<type>", else "".
        std::string iconFor(const std::string& type, const std::string& action) const {
            if (!action.empty()) { auto it = queueIcons.find(type + ":" + action); if (it != queueIcons.end()) return it->second; }
            auto it = queueIcons.find(type);
            return it != queueIcons.end() ? it->second : std::string();
        }
    };
    /// Read `round_seconds`, `default_attack` and `auto_pause` from a game.json `combat` block. An unknown
    /// auto_pause key or a negative round length is reported in `error` (and ignored).
    static RoundOptions roundOptionsFromJson(const nlohmann::json& combat, std::string* error = nullptr);
    void setRoundOptions(const RoundOptions& options) { roundOptions_ = options; }
    const RoundOptions& roundOptions() const { return roundOptions_; }
    bool roundsEnabled() const { return roundOptions_.roundSeconds > 0.0f; }
    /// The host feeds the encounter state every frame (CombatDirector::inCombat). Rounds run only in combat.
    void setCombatActive(bool active) { combatActive_ = active; }
    int round() const { return round_; }
    float timeInRound() const { return roundTime_; }
    /// Called when a rule asks for a tactical pause (reason: combat_start, round_start, queue_empty:<id>,
    /// member_down:<id>, target_killed:<id>). The host pauses; tick() is not called while paused.
    void setPauseRequester(PauseRequester requester) { pauseRequester_ = std::move(requester); }
    void setTargetAliveProvider(TargetAlive provider) { targetAlive_ = std::move(provider); }
    /// The member's selected target (the player's cursor/selection). A default attack goes to it first, then to
    /// the member's last target, then to the AI's pick.
    using SelectedTarget = std::function<std::string(const std::string& entityId)>;
    void setSelectedTargetProvider(SelectedTarget provider) { selectedTarget_ = std::move(provider); }
    /// Remove the member's newest WAITING action (never the running one). False when nothing is waiting.
    bool cancelNewest(const std::string& entityId, const std::string& reason = "Cleared newest action");
    void notifyTargetKilled(const std::string& targetId);

    /// Auto-pause rules by name, for option screens: the five round/queue rules plus the event rules. An unknown
    /// name is a project rule (off until set).
    static const std::vector<std::string>& builtInAutoPauseRules();
    bool autoPauseRule(const std::string& rule) const;
    void setAutoPauseRule(const std::string& rule, bool on);
    /// An event for a rule: pauses when the rule is on and a fight is running. True when it asked for a pause.
    bool notifyAutoPauseEvent(const std::string& rule, const std::string& detail = "");
    /// The host's current enemy list each frame; an id not seen before in this fight is "enemy_sighted".
    void notifyEnemies(const std::vector<std::string>& enemyIds);

    void setParty(Party* party);
    Party* party() const { return party_; }

    bool selectMember(const std::string& entityId);
    bool selectNext(int direction = 1);
    const std::string& selectedMember() const { return selectedMemberId_; }

    void setAiPolicy(const std::string& entityId, AiPolicy policy);
    AiPolicy aiPolicy(const std::string& entityId) const;

    bool queueAction(Command command);
    bool queueSelected(ActionType type, std::string actionId,
                       std::string targetId, int quantity = 1);
    bool cancelAction(uint64_t sequence, const std::string& reason = "Cancelled");
    size_t cancelMember(const std::string& entityId,
                        const std::string& reason = "Queue cleared");
    bool reorderAction(uint64_t sequence, size_t newIndex);

    const std::deque<Command>& queue(const std::string& entityId) const;
    size_t queuedCount(const std::string& entityId) const;
    size_t totalQueuedCount() const;

    void setMaxQueuedActions(size_t value) { if (value > 0) maxQueuedActions_ = value; }
    size_t maxQueuedActions() const { return maxQueuedActions_; }
    void setExecutor(Executor executor) { executor_ = std::move(executor); }
    void setAiProvider(AiProvider provider) { aiProvider_ = std::move(provider); }

    /// Executes at most one command per member. Running commands remain at the
    /// head; completed commands are popped and produce readable feedback.
    void tick(float dt);
    void clear();

    const std::vector<Event>& events() const { return events_; }
    /// Let an authoritative host executor attach outcome detail (hit, miss,
    /// healed, status applied) to the queue's readable event stream.
    void reportFeedback(std::string type, const Command& command, std::string message);
    nlohmann::json telemetry(uint64_t since = 0, size_t limit = 64) const;
    nlohmann::json toJson() const;
    void fromJson(const nlohmann::json& json);

    static const char* actionTypeName(ActionType value);
    static ActionType actionTypeFromName(const std::string& value);
    static const char* aiPolicyName(AiPolicy value);
    static AiPolicy aiPolicyFromName(const std::string& value);

private:
    bool isControllable(const std::string& entityId) const;
    bool mayStart(const std::string& entityId) const;
    void updateRounds(float dt);
    void requestPause(const std::string& reason);
    std::optional<Command> defaultAttackFor(const std::string& entityId);
    void emit(std::string type, const Command& command, std::string message);
    std::string completionMessage(const Command& command, bool success) const;

    Party* party_ = nullptr;
    std::string selectedMemberId_;
    std::unordered_map<std::string, std::deque<Command>> queues_;
    std::unordered_map<std::string, AiPolicy> policies_;
    Executor executor_;
    AiProvider aiProvider_;
    size_t maxQueuedActions_ = 4;
    uint64_t nextCommandSequence_ = 1;
    uint64_t nextEventSequence_ = 1;
    std::vector<Event> events_;

    RoundOptions roundOptions_;
    PauseRequester pauseRequester_;
    TargetAlive targetAlive_;
    SelectedTarget selectedTarget_;
    bool combatActive_ = false;
    bool wasCombatActive_ = false;
    bool pauseRequestedThisTick_ = false;
    std::set<std::string> knownEnemies_;   ///< enemies already seen in this fight (enemy_sighted)  ///< nothing starts on the frame a pause is asked for
    int round_ = 0;
    float roundTime_ = 0.0f;
    std::unordered_map<std::string, int> startedRound_;      ///< the round each member last started an action in
    std::unordered_map<std::string, std::string> lastTarget_; ///< each member's last attack target (default attack)
    std::unordered_map<std::string, bool> wasAlive_;

    static const std::deque<Command> emptyQueue_;
    static constexpr size_t kMaxEvents = 256;
};

} // namespace Phyxel::Core
