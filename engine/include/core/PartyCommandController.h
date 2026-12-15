#pragma once

#include <cstdint>
#include <deque>
#include <functional>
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
    };

    struct Event {
        uint64_t sequence = 0;
        std::string type;      ///< selected, queued, started, hit, miss/status, cancelled, reordered
        Command command;
        std::string message;   ///< short player-readable feedback
    };

    using Executor = std::function<ExecutionStatus(const Command&, float)>;
    using AiProvider = std::function<std::optional<Command>(const std::string&, AiPolicy)>;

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

    static const std::deque<Command> emptyQueue_;
    static constexpr size_t kMaxEvents = 256;
};

} // namespace Phyxel::Core
