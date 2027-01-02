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
    if (commands.size() >= maxQueuedActions_) {
        if (!roundOptions_.replaceNewestWhenFull || commands.empty() || commands.back().started) return false;
        Command replaced = commands.back();
        commands.pop_back();
        emit("replaced", replaced, "Replaced by a new command (queue full)");
    }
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

bool PartyCommandController::cancelNewest(const std::string& entityId, const std::string& reason) {
    auto it = queues_.find(entityId);
    if (it == queues_.end() || it->second.empty() || it->second.back().started) return false;
    emit("cancelled", it->second.back(), reason);
    it->second.pop_back();
    return true;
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

namespace {
// Levenshtein distance, for "did you mean" on auto_pause rule names.
int editDistance(const std::string& a, const std::string& b) {
    std::vector<int> prev(b.size() + 1), cur(b.size() + 1);
    for (size_t j = 0; j <= b.size(); ++j) prev[j] = static_cast<int>(j);
    for (size_t i = 1; i <= a.size(); ++i) {
        cur[0] = static_cast<int>(i);
        for (size_t j = 1; j <= b.size(); ++j)
            cur[j] = std::min({prev[j] + 1, cur[j - 1] + 1, prev[j - 1] + (a[i - 1] == b[j - 1] ? 0 : 1)});
        std::swap(prev, cur);
    }
    return prev[b.size()];
}
} // namespace

PartyCommandController::RoundOptions PartyCommandController::roundOptionsFromJson(
        const nlohmann::json& combat, std::string* error) {
    RoundOptions options;
    if (!combat.is_object()) return options;
    auto fail = [&](const std::string& message) { if (error && error->empty()) *error = message; };
    if (combat.contains("round_seconds")) {
        if (!combat["round_seconds"].is_number()) fail("combat.round_seconds must be a number of seconds");
        else if (combat["round_seconds"].get<float>() < 0.0f) fail("combat.round_seconds must not be negative");
        else options.roundSeconds = combat["round_seconds"].get<float>();
    }
    options.defaultAttack = combat.value("default_attack", false);
    if (combat.contains("queue_full")) {
        const std::string policy = combat["queue_full"].is_string() ? combat["queue_full"].get<std::string>() : "";
        if (policy == "replace_newest") options.replaceNewestWhenFull = true;
        else if (policy != "refuse") fail("combat.queue_full must be \"refuse\" or \"replace_newest\"");
    }
    if (combat.contains("queue_icons")) {
        const auto& icons = combat["queue_icons"];
        if (!icons.is_object()) {
            fail("combat.queue_icons must be an object such as {\"attack\": \"ui/icons/attack.png\"}");
        } else {
            for (const auto& [key, value] : icons.items()) {
                const std::string type = key.substr(0, key.find(':'));
                if (type != "attack" && type != "ability" && type != "item")
                    fail("combat.queue_icons key '" + key + "' must start with attack, ability or item");
                else if (!value.is_string())
                    fail("combat.queue_icons['" + key + "'] must be an image path");
                else options.queueIcons[key] = value.get<std::string>();
            }
        }
    }
    if (combat.contains("auto_pause")) {
        const auto& pause = combat["auto_pause"];
        if (!pause.is_object()) {
            fail("combat.auto_pause must be an object such as {\"round_start\": true}");
        } else {
            for (const auto& [key, value] : pause.items()) {
                const bool on = value.is_boolean() && value.get<bool>();
                if (key == "combat_start") options.pauseOnCombatStart = on;
                else if (key == "round_start") options.pauseOnRoundStart = on;
                else if (key == "queue_empty") options.pauseOnQueueEmpty = on;
                else if (key == "member_down") options.pauseOnMemberDown = on;
                else if (key == "target_killed") options.pauseOnTargetKilled = on;
                else {
                    // Any other name is an event rule (enemy_sighted, action_menu, target_selected, or the
                    // project's own, fired by auto_pause_event) - but a near miss of a built-in is a typo.
                    std::string near;
                    for (const auto& b : builtInAutoPauseRules())
                        if (b != key && editDistance(b, key) <= 2) near = b;
                    if (!near.empty()) fail("combat.auto_pause has no rule '" + key + "' - did you mean '" + near + "'?");
                    else options.pauseOnEvent[key] = on;
                }
            }
        }
    }
    return options;
}

bool PartyCommandController::mayStart(const std::string& entityId) const {
    if (!roundsEnabled() || !combatActive_) return true;
    const auto it = startedRound_.find(entityId);
    return it == startedRound_.end() || it->second < round_;
}

void PartyCommandController::requestPause(const std::string& reason) {
    Command none;
    emit("auto_pause", none, "Auto-pause: " + reason);
    pauseRequestedThisTick_ = true;
    if (pauseRequester_) pauseRequester_(reason);
}

void PartyCommandController::updateRounds(float dt) {
    if (!roundsEnabled()) {
        round_ = 0;
        roundTime_ = 0.0f;
        wasCombatActive_ = combatActive_;
        return;
    }
    Command none;
    if (combatActive_ && !wasCombatActive_) {
        round_ = 1;
        roundTime_ = 0.0f;
        startedRound_.clear();
        emit("round_started", none, "Round 1");
        if (roundOptions_.pauseOnCombatStart) requestPause("combat_start");
        else if (roundOptions_.pauseOnRoundStart) requestPause("round_start");
    } else if (combatActive_) {
        roundTime_ += std::max(0.0f, dt);
        // One boundary per tick at most: a long frame must not skip a round (and so an action) silently.
        if (roundTime_ >= roundOptions_.roundSeconds) {
            roundTime_ = std::min(roundTime_ - roundOptions_.roundSeconds, roundOptions_.roundSeconds);
            ++round_;
            emit("round_started", none, "Round " + std::to_string(round_));
            if (roundOptions_.pauseOnRoundStart) requestPause("round_start");
        }
    } else if (wasCombatActive_) {
        emit("rounds_ended", none, "Combat over after round " + std::to_string(round_));
        round_ = 0;
        roundTime_ = 0.0f;
        startedRound_.clear();
        lastTarget_.clear();
    }
    wasCombatActive_ = combatActive_;
}

std::optional<PartyCommandController::Command> PartyCommandController::defaultAttackFor(
        const std::string& entityId) {
    Command command;
    command.actorId = entityId;
    command.type = ActionType::Attack;
    const auto last = lastTarget_.find(entityId);
    const std::string selected = selectedTarget_ ? selectedTarget_(entityId) : std::string();
    if (!selected.empty() && (!targetAlive_ || targetAlive_(selected))) {
        command.targetId = selected;
    } else if (last != lastTarget_.end() && !last->second.empty() &&
        (!targetAlive_ || targetAlive_(last->second))) {
        command.targetId = last->second;
    } else if (aiProvider_) {
        auto proposed = aiProvider_(entityId, AiPolicy::Assist);
        if (!proposed || proposed->type != ActionType::Attack || proposed->targetId.empty()) return std::nullopt;
        command.targetId = proposed->targetId;
    } else {
        return std::nullopt;
    }
    command.isDefault = true;
    return command;
}

const std::vector<std::string>& PartyCommandController::builtInAutoPauseRules() {
    static const std::vector<std::string> k = {"combat_start", "round_start", "queue_empty", "member_down",
                                               "target_killed", "enemy_sighted", "action_menu", "target_selected"};
    return k;
}

bool PartyCommandController::autoPauseRule(const std::string& rule) const {
    const auto& o = roundOptions_;
    if (rule == "combat_start") return o.pauseOnCombatStart;
    if (rule == "round_start") return o.pauseOnRoundStart;
    if (rule == "queue_empty") return o.pauseOnQueueEmpty;
    if (rule == "member_down") return o.pauseOnMemberDown;
    if (rule == "target_killed") return o.pauseOnTargetKilled;
    const auto it = o.pauseOnEvent.find(rule);
    return it != o.pauseOnEvent.end() && it->second;
}

void PartyCommandController::setAutoPauseRule(const std::string& rule, bool on) {
    auto& o = roundOptions_;
    if (rule == "combat_start") o.pauseOnCombatStart = on;
    else if (rule == "round_start") o.pauseOnRoundStart = on;
    else if (rule == "queue_empty") o.pauseOnQueueEmpty = on;
    else if (rule == "member_down") o.pauseOnMemberDown = on;
    else if (rule == "target_killed") o.pauseOnTargetKilled = on;
    else if (!rule.empty()) o.pauseOnEvent[rule] = on;
}

bool PartyCommandController::notifyAutoPauseEvent(const std::string& rule, const std::string& detail) {
    if (!combatActive_ || !autoPauseRule(rule)) return false;
    requestPause(detail.empty() ? rule : rule + ":" + detail);
    return true;
}

void PartyCommandController::notifyEnemies(const std::vector<std::string>& enemyIds) {
    if (!combatActive_) { knownEnemies_.clear(); return; }
    std::string fresh;
    for (const auto& id : enemyIds) if (knownEnemies_.insert(id).second && fresh.empty()) fresh = id;
    if (!fresh.empty()) notifyAutoPauseEvent("enemy_sighted", fresh);
}

void PartyCommandController::notifyTargetKilled(const std::string& targetId) {
    for (auto it = lastTarget_.begin(); it != lastTarget_.end();)
        it = it->second == targetId ? lastTarget_.erase(it) : std::next(it);
    if (roundOptions_.pauseOnTargetKilled && combatActive_) requestPause("target_killed:" + targetId);
}

void PartyCommandController::tick(float dt) {
    if (!party_) return;
    pauseRequestedThisTick_ = false;
    updateRounds(dt);
    // A pause asked for at the round boundary (combat_start / round_start) holds every start: the player plans
    // the round before anything, a default attack included, begins (EndarSpire2 2026-12-31 live check).
    if (pauseRequestedThisTick_) return;
    for (const auto& member : party_->getMembers()) {
        const auto alive = wasAlive_.find(member.entityId);
        if (alive != wasAlive_.end() && alive->second && !member.isAlive &&
            roundOptions_.pauseOnMemberDown && combatActive_)
            requestPause("member_down:" + member.entityId);
        wasAlive_[member.entityId] = member.isAlive;
        if (!member.isAlive || !member.controllable) {
            cancelMember(member.entityId, "Character unavailable");
            continue;
        }
        auto& commands = queues_[member.entityId];
        const AiPolicy policy = aiPolicy(member.entityId);
        const bool canStart = mayStart(member.entityId);
        if (commands.empty() && canStart && aiProvider_ &&
            policy != AiPolicy::Manual && policy != AiPolicy::Hold) {
            auto proposed = aiProvider_(member.entityId, policy);
            if (proposed) {
                proposed->actorId = member.entityId;
                queueAction(std::move(*proposed));
            }
        }
        if (commands.empty() && canStart && policy == AiPolicy::Manual &&
            roundOptions_.defaultAttack && combatActive_) {
            if (auto fallback = defaultAttackFor(member.entityId)) {
                fallback->sequence = nextCommandSequence_++;
                commands.push_back(*fallback);
                emit("queued", *fallback, "Default attack");
            }
        }
        if (commands.empty() || !executor_) continue;
        Command& command = commands.front();
        if (!command.started) {
            if (!canStart || pauseRequestedThisTick_) continue;   // waits for the next round / the resume
            command.started = true;
            startedRound_[member.entityId] = round_;
            std::string message = std::string("Started ") + actionTypeName(command.type);
            if (roundsEnabled() && combatActive_) message += " in round " + std::to_string(round_);
            emit("started", command, std::move(message));
        }
        const ExecutionStatus status = executor_(command, dt);
        if (status == ExecutionStatus::Running) continue;
        const Command completed = command;
        commands.pop_front();
        const bool success = status == ExecutionStatus::Succeeded;
        if (completed.type == ActionType::Attack && !completed.targetId.empty())
            lastTarget_[member.entityId] = completed.targetId;
        emit(success ? "completed" : "failed", completed,
             completionMessage(completed, success));
        if (commands.empty() && !completed.isDefault && policy == AiPolicy::Manual &&
            roundOptions_.pauseOnQueueEmpty && combatActive_)
            requestPause("queue_empty:" + member.entityId);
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
    round_ = 0;
    roundTime_ = 0.0f;
    wasCombatActive_ = false;
    startedRound_.clear();
    lastTarget_.clear();
    wasAlive_.clear();
}

nlohmann::json PartyCommandController::telemetry(uint64_t since, size_t limit) const {
    nlohmann::json out = {
        {"selected_member", selectedMemberId_},
        {"total_queued", totalQueuedCount()},
        {"max_queued_per_member", maxQueuedActions_},
        {"latest_sequence", nextEventSequence_ - 1},
        {"rounds", {
            {"enabled", roundsEnabled()}, {"round_seconds", roundOptions_.roundSeconds},
            {"in_combat", combatActive_}, {"round", round_}, {"time_in_round", roundTime_},
            {"default_attack", roundOptions_.defaultAttack},
            {"queue_full", roundOptions_.replaceNewestWhenFull ? "replace_newest" : "refuse"},
            {"auto_pause", [this] {
                nlohmann::json a = nlohmann::json::object();
                for (const auto& r : builtInAutoPauseRules()) a[r] = autoPauseRule(r);
                for (const auto& [r, on] : roundOptions_.pauseOnEvent) a[r] = on;
                return a;
            }()},
        }},
    };
    nlohmann::json members = nlohmann::json::array();
    if (party_) for (const auto& member : party_->getMembers()) {
        nlohmann::json commands = nlohmann::json::array();
        for (const auto& command : queue(member.entityId)) commands.push_back({
            {"sequence", command.sequence}, {"type", actionTypeName(command.type)},
            {"action_id", command.actionId}, {"target_id", command.targetId},
            {"quantity", command.quantity}, {"started", command.started},
            {"default", command.isDefault},
        });
        const auto started = startedRound_.find(member.entityId);
        const auto last = lastTarget_.find(member.entityId);
        members.push_back({
            {"entity_id", member.entityId}, {"name", member.name},
            {"alive", member.isAlive}, {"controllable", member.controllable},
            {"selected", member.entityId == selectedMemberId_},
            {"ai_policy", aiPolicyName(aiPolicy(member.entityId))},
            {"started_round", started == startedRound_.end() ? 0 : started->second},
            {"may_start", mayStart(member.entityId)},
            {"last_target", last == lastTarget_.end() ? std::string() : last->second},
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
