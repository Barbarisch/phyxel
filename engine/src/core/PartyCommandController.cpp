#include "core/PartyCommandController.h"

#include "core/Party.h"

#include <algorithm>

namespace Phyxel::Core {

const std::deque<PartyCommandController::Command> PartyCommandController::emptyQueue_{};

const char* PartyCommandController::actionTypeName(ActionType value) {
    switch (value) {
        case ActionType::Attack: return "attack";
        case ActionType::Ability: return "ability";
        case ActionType::Item: return "item";
    }
    return "attack";
}

PartyCommandController::ActionType PartyCommandController::actionTypeFromName(
        const std::string& value) {
    if (value == "ability") return ActionType::Ability;
    if (value == "item") return ActionType::Item;
    return ActionType::Attack;
}

const char* PartyCommandController::aiPolicyName(AiPolicy value) {
    switch (value) {
        case AiPolicy::Manual: return "manual";
        case AiPolicy::Assist: return "assist";
        case AiPolicy::Defensive: return "defensive";
        case AiPolicy::Hold: return "hold";
    }
    return "manual";
}

PartyCommandController::AiPolicy PartyCommandController::aiPolicyFromName(
        const std::string& value) {
    if (value == "assist") return AiPolicy::Assist;
    if (value == "defensive") return AiPolicy::Defensive;
    if (value == "hold") return AiPolicy::Hold;
    return AiPolicy::Manual;
}

void PartyCommandController::setParty(Party* value) {
    party_ = value;
    if (!isControllable(selectedMemberId_)) {
        selectedMemberId_.clear();
        if (party_) {
            const auto* leader = party_->getMember(party_->getLeaderId());
            if (leader && leader->isAlive && leader->controllable)
                selectedMemberId_ = leader->entityId;
            else
                selectNext();
        }
    }
}

bool PartyCommandController::isControllable(const std::string& entityId) const {
    const auto* member = party_ ? party_->getMember(entityId) : nullptr;
    return member && member->isAlive && member->controllable;
}

bool PartyCommandController::selectMember(const std::string& entityId) {
    if (!isControllable(entityId)) return false;
    selectedMemberId_ = entityId;
    Command selected;
    selected.actorId = entityId;
    emit("selected", selected, "Controlling " + party_->getMember(entityId)->name);
    return true;
}

bool PartyCommandController::selectNext(int direction) {
    if (!party_ || party_->getMembers().empty()) return false;
    const auto& members = party_->getMembers();
    auto current = std::find_if(members.begin(), members.end(), [&](const auto& member) {
        return member.entityId == selectedMemberId_;
    });
    const int step = direction < 0 ? -1 : 1;
    size_t index = current == members.end()
        ? (step > 0 ? members.size() - 1 : 0u)
        : static_cast<size_t>(std::distance(members.begin(), current));
    for (size_t visited = 0; visited < members.size(); ++visited) {
        index = static_cast<size_t>((static_cast<int>(index) + step +
            static_cast<int>(members.size())) % static_cast<int>(members.size()));
        if (selectMember(members[index].entityId)) return true;
    }
    return false;
}

void PartyCommandController::setAiPolicy(const std::string& entityId, AiPolicy policy) {
    if (party_ && party_->hasMember(entityId)) {
        policies_[entityId] = policy;
        Command command;
        command.actorId = entityId;
        emit("policy", command, std::string("AI policy: ") + aiPolicyName(policy));
    }
}

PartyCommandController::AiPolicy PartyCommandController::aiPolicy(
        const std::string& entityId) const {
    const auto it = policies_.find(entityId);
    return it == policies_.end() ? AiPolicy::Manual : it->second;
}

bool PartyCommandController::queueAction(Command command) {
    if (!isControllable(command.actorId) || command.quantity <= 0) return false;
    auto& commands = queues_[command.actorId];
    if (commands.size() >= maxQueuedActions_) return false;
    command.sequence = nextCommandSequence_++;
    command.started = false;
    commands.push_back(command);
    emit("queued", command, std::string("Queued ") + actionTypeName(command.type));
    return true;
}

bool PartyCommandController::queueSelected(ActionType type, std::string actionId,
        std::string targetId, int quantity) {
    Command command;
    command.actorId = selectedMemberId_;
    command.type = type;
    command.actionId = std::move(actionId);
    command.targetId = std::move(targetId);
    command.quantity = quantity;
    return queueAction(std::move(command));
}

bool PartyCommandController::cancelAction(uint64_t sequence, const std::string& reason) {
    for (auto& [actorId, commands] : queues_) {
        (void)actorId;
        const auto it = std::find_if(commands.begin(), commands.end(),
            [&](const Command& command) { return command.sequence == sequence; });
        if (it == commands.end()) continue;
        emit("cancelled", *it, reason);
        commands.erase(it);
        return true;
    }
    return false;
}

size_t PartyCommandController::cancelMember(const std::string& entityId,
        const std::string& reason) {
    auto it = queues_.find(entityId);
    if (it == queues_.end()) return 0;
    const size_t count = it->second.size();
    for (const Command& command : it->second) emit("cancelled", command, reason);
    it->second.clear();
    return count;
}

bool PartyCommandController::reorderAction(uint64_t sequence, size_t newIndex) {
    for (auto& [actorId, commands] : queues_) {
        (void)actorId;
        const auto it = std::find_if(commands.begin(), commands.end(),
            [&](const Command& command) { return command.sequence == sequence; });
        if (it == commands.end() || it->started || commands.empty()) continue;
        const size_t oldIndex = static_cast<size_t>(std::distance(commands.begin(), it));
        newIndex = std::min(newIndex, commands.size() - 1);
        if (!commands.empty() && commands.front().started && newIndex == 0) newIndex = 1;
        if (newIndex == oldIndex) return true;
        Command command = *it;
        commands.erase(it);
        commands.insert(commands.begin() + static_cast<std::ptrdiff_t>(newIndex), command);
        emit("reordered", command, "Action moved to queue position " +
             std::to_string(newIndex + 1));
        return true;
    }
    return false;
}

const std::deque<PartyCommandController::Command>& PartyCommandController::queue(
        const std::string& entityId) const {
    const auto it = queues_.find(entityId);
    return it == queues_.end() ? emptyQueue_ : it->second;
}

size_t PartyCommandController::queuedCount(const std::string& entityId) const {
    return queue(entityId).size();
}

size_t PartyCommandController::totalQueuedCount() const {
    size_t count = 0;
    for (const auto& [actorId, commands] : queues_) {
        (void)actorId;
        count += commands.size();
    }
    return count;
}

std::string PartyCommandController::completionMessage(const Command& command,
        bool success) const {
    const std::string verb = command.type == ActionType::Attack ? "Attack" :
        command.type == ActionType::Ability ? "Ability " + command.actionId :
        "Item " + command.actionId;
    return verb + (success ? " succeeded" : " failed");
}

void PartyCommandController::tick(float dt) {
    if (!party_) return;
    for (const auto& member : party_->getMembers()) {
        if (!member.isAlive || !member.controllable) {
            cancelMember(member.entityId, "Character unavailable");
            continue;
        }
        auto& commands = queues_[member.entityId];
        const AiPolicy policy = aiPolicy(member.entityId);
        if (commands.empty() && aiProvider_ &&
            policy != AiPolicy::Manual && policy != AiPolicy::Hold) {
            auto proposed = aiProvider_(member.entityId, policy);
            if (proposed) {
                proposed->actorId = member.entityId;
                queueAction(std::move(*proposed));
            }
        }
        if (commands.empty() || !executor_) continue;
        Command& command = commands.front();
        if (!command.started) {
            command.started = true;
            emit("started", command, std::string("Started ") + actionTypeName(command.type));
        }
        const ExecutionStatus status = executor_(command, dt);
        if (status == ExecutionStatus::Running) continue;
        const Command completed = command;
        commands.pop_front();
        const bool success = status == ExecutionStatus::Succeeded;
        emit(success ? "completed" : "failed", completed,
             completionMessage(completed, success));
    }
}

void PartyCommandController::emit(std::string type, const Command& command,
        std::string message) {
    events_.push_back(Event{nextEventSequence_++, std::move(type), command,
                            std::move(message)});
    if (events_.size() > kMaxEvents)
        events_.erase(events_.begin(), events_.begin() +
                      static_cast<std::ptrdiff_t>(events_.size() - kMaxEvents));
}

void PartyCommandController::reportFeedback(std::string type,
        const Command& command, std::string message) {
    emit(std::move(type), command, std::move(message));
}

void PartyCommandController::clear() {
    queues_.clear();
    policies_.clear();
    selectedMemberId_.clear();
    events_.clear();
    nextCommandSequence_ = 1;
    nextEventSequence_ = 1;
}

nlohmann::json PartyCommandController::telemetry(uint64_t since, size_t limit) const {
    nlohmann::json out = {
        {"selected_member", selectedMemberId_},
        {"total_queued", totalQueuedCount()},
        {"max_queued_per_member", maxQueuedActions_},
        {"latest_sequence", nextEventSequence_ - 1},
    };
    nlohmann::json members = nlohmann::json::array();
    if (party_) for (const auto& member : party_->getMembers()) {
        nlohmann::json commands = nlohmann::json::array();
        for (const auto& command : queue(member.entityId)) commands.push_back({
            {"sequence", command.sequence}, {"type", actionTypeName(command.type)},
            {"action_id", command.actionId}, {"target_id", command.targetId},
            {"quantity", command.quantity}, {"started", command.started},
        });
        members.push_back({
            {"entity_id", member.entityId}, {"name", member.name},
            {"alive", member.isAlive}, {"controllable", member.controllable},
            {"selected", member.entityId == selectedMemberId_},
            {"ai_policy", aiPolicyName(aiPolicy(member.entityId))},
            {"queue", std::move(commands)},
        });
    }
    out["members"] = std::move(members);
    nlohmann::json eventJson = nlohmann::json::array();
    auto first = std::find_if(events_.begin(), events_.end(),
        [since](const Event& event) { return event.sequence > since; });
    // State snapshots without a cursor should expose the newest readable
    // history. Cursor-based consumers retain forward pagination so no event is
    // skipped when more than `limit` entries arrived between polls.
    if (since == 0 && limit > 0) {
        const auto available = static_cast<size_t>(std::distance(first, events_.end()));
        if (available > limit)
            first = events_.end() - static_cast<std::ptrdiff_t>(limit);
    }
    for (auto it = first; it != events_.end(); ++it) {
        const Event& event = *it;
        if (event.sequence <= since) continue;
        eventJson.push_back({
            {"sequence", event.sequence}, {"type", event.type},
            {"actor_id", event.command.actorId},
            {"action_type", actionTypeName(event.command.type)},
            {"action_id", event.command.actionId},
            {"target_id", event.command.targetId}, {"message", event.message},
        });
        if (eventJson.size() >= limit) break;
    }
    out["events"] = std::move(eventJson);
    return out;
}

nlohmann::json PartyCommandController::toJson() const {
    nlohmann::json json = telemetry();
    json.erase("events");
    json.erase("latest_sequence");
    return json;
}

void PartyCommandController::fromJson(const nlohmann::json& json) {
    queues_.clear();
    policies_.clear();
    selectedMemberId_ = json.value("selected_member", "");
    nextCommandSequence_ = 1;
    if (json.contains("members") && json["members"].is_array()) {
        for (const auto& member : json["members"]) {
            const std::string actorId = member.value("entity_id", "");
            if (actorId.empty() || !party_ || !party_->hasMember(actorId)) continue;
            policies_[actorId] = aiPolicyFromName(member.value("ai_policy", "manual"));
            if (!member.contains("queue") || !member["queue"].is_array()) continue;
            for (const auto& value : member["queue"]) {
                Command command;
                command.sequence = value.contains("sequence")
                    ? value["sequence"].get<uint64_t>() : nextCommandSequence_++;
                command.actorId = actorId;
                command.type = actionTypeFromName(value.value("type", "attack"));
                command.actionId = value.value("action_id", "");
                command.targetId = value.value("target_id", "");
                command.quantity = std::max(1, value.value("quantity", 1));
                command.started = false; // persisted work always restarts safely
                queues_[actorId].push_back(command);
                nextCommandSequence_ = std::max(nextCommandSequence_, command.sequence + 1);
            }
        }
    }
    if (!isControllable(selectedMemberId_)) setParty(party_);
}

} // namespace Phyxel::Core
