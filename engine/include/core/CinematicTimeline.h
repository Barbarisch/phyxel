#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <unordered_map>
#include <vector>

namespace Phyxel::Core {

/// Data-driven, host-neutral sequencing for short cinematics. Timelines own a
/// named channel, execute ordinary host actions, and advance on time, events,
/// conditions, or an actor animation completion callback.
class CinematicTimeline {
public:
    using ActionExecutor = std::function<void(const nlohmann::json&, const std::string&)>;
    using ConditionProvider = std::function<bool(const std::string&)>;
    using AnimationCompleteProvider = std::function<bool(const std::string&)>;

    void setActionExecutor(ActionExecutor value) { actionExecutor_ = std::move(value); }
    void setConditionProvider(ConditionProvider value) { conditionProvider_ = std::move(value); }
    void setAnimationCompleteProvider(AnimationCompleteProvider value) {
        animationCompleteProvider_ = std::move(value);
    }

    /// Start a timeline definition. Starting another definition on the same
    /// owner channel cancels the previous one and runs its on_cancel actions.
    bool start(const nlohmann::json& definition, std::string* error = nullptr);
    bool cancel(const std::string& id, const std::string& reason = "cancelled");
    bool cancelOwner(const std::string& owner, const std::string& reason = "replaced");
    void clear();
    void tick(float dt);
    void onEvent(const std::string& type,
                 const nlohmann::json& data = nlohmann::json::object());

    bool active(const std::string& id) const;
    size_t activeCount() const { return active_.size(); }
    nlohmann::json telemetry(uint64_t since = 0, size_t limit = 64) const;

private:
    struct ActiveTimeline {
        std::string id;
        std::string owner;
        nlohmann::json steps = nlohmann::json::array();
        nlohmann::json onComplete = nlohmann::json::array();
        nlohmann::json onCancel = nlohmann::json::array();
        size_t step = 0;
        float elapsed = 0.0f;
        bool entered = false;
        bool eventSatisfied = false;
    };
    struct Event {
        uint64_t sequence = 0;
        std::string timeline;
        std::string type;
        std::string detail;
    };

    std::vector<ActiveTimeline> active_;
    std::unordered_map<std::string, std::string> ownerToId_;
    std::vector<Event> events_;
    uint64_t nextSequence_ = 1;
    ActionExecutor actionExecutor_;
    ConditionProvider conditionProvider_;
    AnimationCompleteProvider animationCompleteProvider_;

    void enterStep(ActiveTimeline& timeline);
    bool waitSatisfied(const ActiveTimeline& timeline) const;
    void executeActions(const nlohmann::json& actions, const std::string& source);
    void finish(size_t index, bool cancelled, const std::string& detail);
    void emit(const std::string& id, const std::string& type, const std::string& detail = {});
    static bool eventMatches(const nlohmann::json& wait, const std::string& type,
                             const nlohmann::json& data);
};

} // namespace Phyxel::Core
