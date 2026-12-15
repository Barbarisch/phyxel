#include "core/CinematicTimeline.h"

#include <algorithm>

namespace Phyxel::Core {

using nlohmann::json;

namespace {
json actionsArray(const json& value) {
    if (value.is_array()) return value;
    if (value.is_object()) return json::array({value});
    return json::array();
}
}

bool CinematicTimeline::start(const json& definition, std::string* error) {
    if (!definition.is_object()) {
        if (error) *error = "timeline must be an object";
        return false;
    }
    const std::string id = definition.value("id", "");
    const json steps = definition.value("steps", json::array());
    if (id.empty() || !steps.is_array() || steps.empty()) {
        if (error) *error = "timeline requires a non-empty id and steps array";
        return false;
    }
    if (active(id)) cancel(id, "restarted");
    const std::string owner = definition.value("owner", id);
    cancelOwner(owner, "ownership_replaced");

    ActiveTimeline timeline;
    timeline.id = id;
    timeline.owner = owner;
    timeline.steps = steps;
    timeline.onComplete = actionsArray(definition.value("on_complete", json::array()));
    timeline.onCancel = actionsArray(definition.value("on_cancel", json::array()));
    active_.push_back(std::move(timeline));
    ownerToId_[owner] = id;
    emit(id, "started", owner);
    return true;
}

bool CinematicTimeline::active(const std::string& id) const {
    return std::any_of(active_.begin(), active_.end(),
        [&](const ActiveTimeline& value) { return value.id == id; });
}

bool CinematicTimeline::cancel(const std::string& id, const std::string& reason) {
    for (size_t i = 0; i < active_.size(); ++i) {
        if (active_[i].id == id) {
            finish(i, true, reason);
            return true;
        }
    }
    return false;
}

bool CinematicTimeline::cancelOwner(const std::string& owner, const std::string& reason) {
    auto it = ownerToId_.find(owner);
    return it != ownerToId_.end() && cancel(it->second, reason);
}

void CinematicTimeline::clear() {
    while (!active_.empty()) finish(active_.size() - 1, true, "cleared");
    ownerToId_.clear();
}

void CinematicTimeline::executeActions(const json& actions, const std::string& source) {
    if (!actionExecutor_) return;
    for (const auto& action : actionsArray(actions))
        if (action.is_object()) actionExecutor_(action, source);
}

void CinematicTimeline::enterStep(ActiveTimeline& timeline) {
    if (timeline.step >= timeline.steps.size()) return;
    const json& step = timeline.steps[timeline.step];
    timeline.entered = true;
    timeline.elapsed = 0.0f;
    timeline.eventSatisfied = false;
    executeActions(step.value("actions", step.value("action", json())),
                   "cinematic:" + timeline.id);
    emit(timeline.id, "step_started", step.value("id", std::to_string(timeline.step)));
}

bool CinematicTimeline::waitSatisfied(const ActiveTimeline& timeline) const {
    if (timeline.step >= timeline.steps.size()) return true;
    const json& step = timeline.steps[timeline.step];
    const json wait = step.value("wait", json::object());
    const std::string type = wait.value("type", wait.empty() ? "none" : "seconds");
    if (type == "none") return true;
    if (type == "seconds")
        return timeline.elapsed >= std::max(0.0f, wait.value("seconds", 0.0f));
    if (type == "event") return timeline.eventSatisfied;
    if (type == "condition")
        return conditionProvider_ && conditionProvider_(wait.value("name", ""));
    if (type == "animation_complete")
        return animationCompleteProvider_ &&
               animationCompleteProvider_(wait.value("actor", ""));
    return false;
}

void CinematicTimeline::tick(float dt) {
    for (size_t i = 0; i < active_.size();) {
        auto& timeline = active_[i];
        if (!timeline.entered) enterStep(timeline);
        timeline.elapsed += std::max(0.0f, dt);
        const json& step = timeline.steps[timeline.step];
        const float timeout = step.value("timeout", 0.0f);
        const bool timedOut = timeout > 0.0f && timeline.elapsed >= timeout;
        if (!waitSatisfied(timeline) && !timedOut) { ++i; continue; }
        if (timedOut && !waitSatisfied(timeline) &&
            step.value("on_timeout", std::string("continue")) == "cancel") {
            finish(i, true, "step_timeout");
            continue;
        }
        emit(timeline.id, timedOut ? "step_timed_out" : "step_completed",
             step.value("id", std::to_string(timeline.step)));
        ++timeline.step;
        timeline.entered = false;
        if (timeline.step >= timeline.steps.size()) {
            finish(i, false, "completed");
            continue;
        }
        ++i;
    }
}

bool CinematicTimeline::eventMatches(const json& wait, const std::string& type,
                                     const json& data) {
    if (wait.value("event", "") != type) return false;
    const json match = wait.value("match", json::object());
    if (!match.is_object()) return true;
    for (auto it = match.begin(); it != match.end(); ++it)
        if (!data.contains(it.key()) || data[it.key()] != it.value()) return false;
    return true;
}

void CinematicTimeline::onEvent(const std::string& type, const json& data) {
    for (auto& timeline : active_) {
        if (!timeline.entered || timeline.step >= timeline.steps.size()) continue;
        const json wait = timeline.steps[timeline.step].value("wait", json::object());
        if (wait.value("type", "") == "event" && eventMatches(wait, type, data))
            timeline.eventSatisfied = true;
    }
}

void CinematicTimeline::finish(size_t index, bool cancelled, const std::string& detail) {
    if (index >= active_.size()) return;
    ActiveTimeline timeline = std::move(active_[index]);
    active_.erase(active_.begin() + static_cast<std::ptrdiff_t>(index));
    auto owner = ownerToId_.find(timeline.owner);
    if (owner != ownerToId_.end() && owner->second == timeline.id)
        ownerToId_.erase(owner);
    executeActions(cancelled ? timeline.onCancel : timeline.onComplete,
                   "cinematic:" + timeline.id);
    emit(timeline.id, cancelled ? "cancelled" : "completed", detail);
}

void CinematicTimeline::emit(const std::string& id, const std::string& type,
                             const std::string& detail) {
    events_.push_back({nextSequence_++, id, type, detail});
    if (events_.size() > 256) events_.erase(events_.begin());
}

json CinematicTimeline::telemetry(uint64_t since, size_t limit) const {
    json out = {{"active", json::array()}, {"events", json::array()},
                {"latest_sequence", nextSequence_ - 1}};
    for (const auto& timeline : active_) out["active"].push_back({
        {"id", timeline.id}, {"owner", timeline.owner}, {"step", timeline.step},
        {"elapsed", timeline.elapsed}, {"entered", timeline.entered},
    });
    for (const auto& event : events_) {
        if (event.sequence <= since) continue;
        out["events"].push_back({{"sequence", event.sequence}, {"timeline", event.timeline},
                                  {"type", event.type}, {"detail", event.detail}});
        if (out["events"].size() >= limit) break;
    }
    return out;
}

} // namespace Phyxel::Core
