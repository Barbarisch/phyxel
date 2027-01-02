#pragma once

#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Phyxel {
namespace Core {

// ============================================================================
// TriggerSystem — declarative when/then gameplay triggers.
//
// Lets a game definition (game.json) or an agent (MCP) express win conditions
// and game-flow rules as data instead of hand-written C++:
//
//   { "id": "win",
//     "when": { "event": "player_jumped" },
//     "then": [ { "type": "transition_scene", "target": "credits" } ],
//     "once": true }
//
// Conditions ("when"):
//   - "event": any gameplay event name fed through onEvent() — e.g.
//     player_jumped, player_landed, objective_complete, dialogue_node_reached.
//     Any OTHER key in "when" (besides the reserved seconds/entity/region) must
//     equal the event payload's value — e.g. objective_complete {"id":"win"} or
//     dialogue_node_reached {"tree":"greta","node":"give_secret"}.
//   - "event": "timer" — fires once "seconds" have elapsed since the trigger
//     was added.
//   - "event": "entity_reached_region" — fires when "entity" ("player" or an
//     entity id) ENTERS the AABB "region" {from{x,y,z}, to{x,y,z}}.
//
// Actions ("then": array): executed through the host-provided ActionExecutor,
// keeping this system decoupled from the engine front-end. Hosts implement at
// least: complete_objective {id}, fail_objective {id},
// transition_scene {target}, quit_game, set_story_variable {name, value}.
// Dialogue node "actions" share this vocabulary via executeHostAction().
//
// Fired actions are QUEUED and drained inside update(), so they always execute
// at the host's safe point in the frame, never mid-event-dispatch. Any action
// may add `"delay": seconds`; the trigger system owns that timing and removes
// the metadata before handing the action to the host.
// ============================================================================

class TriggerSystem {
public:
    /// Executes one action ("then" entry). triggerId identifies the source trigger.
    using ActionExecutor = std::function<void(const nlohmann::json& action,
                                              const std::string& triggerId)>;
    /// Resolve an entity id ("player" included) to a world position.
    /// Returns false if the entity is unknown.
    using PositionResolver = std::function<bool(const std::string& entityId, glm::vec3& outPos)>;
    /// Optional sink for the system's own notifications (e.g. "trigger_fired").
    using EventSink = std::function<void(const std::string& type, const nlohmann::json& data)>;
    using EventObserver = std::function<void(const std::string& type, const nlohmann::json& data)>;

    void setActionExecutor(ActionExecutor fn) { m_execute = std::move(fn); }
    void setEventSink(EventSink fn) { m_eventSink = std::move(fn); }
    /// Observe authoritative input events before trigger matching.
    void setEventObserver(EventObserver fn) { m_eventObserver = std::move(fn); }

    /// Run one action through the host-provided executor. Lets other systems
    /// (e.g. dialogue node actions) share the trigger "then" action vocabulary
    /// without duplicating the host's executor wiring.
    void executeHostAction(const nlohmann::json& action, const std::string& sourceId);

    /// Feedback 2026-12-17: hosts report a failed action here (never only a log line). It is recorded and emitted
    /// through the event sink as "trigger_action_failed" {type, trigger, error}; fire_trigger reads the record so it
    /// lists the action under "failed", not "executed".
    void reportActionFailure(const std::string& type, const std::string& triggerId, const std::string& error) {
        nlohmann::json f = {{"type", type}, {"trigger", triggerId}, {"error", error}};
        m_failures.push_back(f);
        if (m_failures.size() > 64) m_failures.erase(m_failures.begin());
        ++m_failureCount;
        if (m_eventSink) m_eventSink("trigger_action_failed", f);
    }
    /// The recorded failures whose source id starts with `prefix` (e.g. "path:" = timed-path cue actions; skytest
    /// 2026-12-27: a cue's failed play_sound only bumped cues_fired). Newest last, at most the last 64 of all sources.
    nlohmann::json actionFailuresFrom(const std::string& prefix) const {
        nlohmann::json out = nlohmann::json::array();
        for (const auto& f : m_failures)
            if (f.value("trigger", std::string()).rfind(prefix, 0) == 0) out.push_back(f);
        return out;
    }
    /// Monotonic count of reported failures (take it before running actions, then read actionFailuresSince).
    size_t actionFailureCount() const { return m_failureCount; }
    /// The failures reported after the count was `count` (at most the last 64).
    std::vector<nlohmann::json> actionFailuresSince(size_t count) const {
        const size_t n = std::min(m_failureCount - std::min(count, m_failureCount), m_failures.size());
        return std::vector<nlohmann::json>(m_failures.end() - std::ptrdiff_t(n), m_failures.end());
    }

    /// Feed a gameplay event. Matching triggers are marked fired and their
    /// actions queued (executed on the next update()).
    void onEvent(const std::string& type, const nlohmann::json& data = nlohmann::json::object());

    /// Per-frame: advance timers, evaluate region conditions, then drain the
    /// queued actions through the ActionExecutor.
    void update(float dt, const PositionResolver& resolvePos = {});

    /// Add a trigger from its JSON definition. Returns the trigger id ("" on
    /// error, with *error describing why). Auto-assigns an id when absent.
    std::string addTrigger(const nlohmann::json& def, std::string* error = nullptr);

    bool removeTrigger(const std::string& id);
    void clear();

    /// Save slots (EndarSpire2 2027-01-02): the ids of the once:true triggers that have fired, so a checkpoint can
    /// keep them consumed. A loaded slot hands them back through presetFired() BEFORE its scene's triggers are
    /// (re)registered: addTrigger() then marks a listed once-trigger fired at once, so a game_started opening does
    /// not replay on a mid-scene load. Ids already registered are marked now. clearPresetFired() ends it (the
    /// host calls it once the slot has loaded).
    std::vector<std::string> firedOnceIds() const;
    void presetFired(const std::vector<std::string>& ids);
    void clearPresetFired() { m_presetFired.clear(); }
    nlohmann::json listTriggers() const;
    size_t count() const { return m_triggers.size(); }

    /// Scene EXITS: region triggers whose actions transition to another scene, as
    /// (trigger id, region json {from,to}, target scene id). Wayfinding (the compass)
    /// shows these as points of interest named after the target scene.
    struct ExitRegion { std::string id; nlohmann::json region; std::string targetScene; };
    std::vector<ExitRegion> exitRegions() const {
        std::vector<ExitRegion> out;
        for (const auto& t : m_triggers) {
            if (t.event != "entity_reached_region" || !t.when.contains("region")) continue;
            if (!t.actions.is_array()) continue;
            for (const auto& a : t.actions)
                if (a.is_object() && a.value("type", "") == "transition_scene") {
                    out.push_back({t.id, t.when["region"], a.value("scene", "")});
                    break;
                }
        }
        return out;
    }
    /// Region triggers as (id, region json {from,to}) - the anchors a load-time
    /// self-check paths to (WorldHealth). Fired ones included; the caller decides.
    std::vector<std::pair<std::string, nlohmann::json>> regionTriggers() const {
        std::vector<std::pair<std::string, nlohmann::json>> out;
        for (const auto& t : m_triggers)
            if (t.event == "entity_reached_region" && t.when.contains("region"))
                out.emplace_back(t.id, t.when["region"]);
        return out;
    }

    /// Load a game definition's "triggers" array. Returns how many were added.
    int loadFromJson(const nlohmann::json& triggersArray);

    /// An active timer trigger that asked for an on-screen countdown.
    /// Authored as: { "when": {"event":"timer","seconds":60}, "hud": true,
    ///                "hudLabel": "Escape!" , ... }
    struct CountdownInfo {
        std::string id;
        std::string label;       // optional "hudLabel" text shown before the time
        float remaining = 0.0f;  // seconds left (clamped >= 0)
        float total     = 0.0f;  // authored when.seconds
    };

    /// Countdowns to display this frame (timer triggers with "hud": true that
    /// haven't fired yet). Hosts bind them to the hud_countdown UISystem panel (countdown.active / countdown.text).
    std::vector<CountdownInfo> getActiveCountdowns() const;

private:
    struct Trigger {
        std::string id;
        std::string event;       // when.event
        nlohmann::json when;     // full "when" block (id / seconds / entity / region)
        nlohmann::json actions;  // "then" array
        bool  once = true;
        bool  fired = false;     // suppresses re-fire when once
        float timerElapsed = 0.0f;
        bool  wasInside = false; // entity_reached_region enter-edge detection
        // G-170: the first evaluation only ARMS a region trigger. An entity that is already
        // inside the region when the scene loads has not "reached" it - it was put there,
        // typically by re-entering a scene at the exit it left through. Firing on that first
        // sight sent the player straight back (the doorway ping-pong).
        bool  armed = false;
        bool  hud = false;       // show an on-screen countdown (timer triggers)
        std::string hudLabel;    // optional label next to the countdown
    };

    struct DelayedAction {
        nlohmann::json action;
        std::string sourceId;
        float remaining = 0.0f;
    };

    std::set<std::string> m_presetFired;

    void fire(Trigger& t);
    void queueAction(const nlohmann::json& action, const std::string& sourceId);
    /// `bodyRadius` widens the region on x/z by the agent's half-width: a body standing
    /// on the edge is inside. 0 = the exact box.
public:
    static bool regionContains(const nlohmann::json& region, const glm::vec3& p, float bodyRadius = 0.0f);
    /// A trigger region as {"from":{x,y,z},"to":{x,y,z}}: also accepts {"min","max"} (the usual box names) and [x,y,z]
    /// corners. False (with *why) when a corner is missing or not three numbers - the region is then unusable. Every
    /// reader of a trigger region goes through this (triggers, transition markers, validate_game_definition); a
    /// {min,max} region crashed the whole load in the marker planner (skytest 2026-12-28).
    static bool normalizeRegion(const nlohmann::json& region, nlohmann::json* out, std::string* why = nullptr);
private:

    std::vector<Trigger> m_triggers;
    std::vector<std::pair<nlohmann::json, std::string>> m_pendingActions; // (action, triggerId)
    std::vector<DelayedAction> m_delayedActions;
    ActionExecutor m_execute;
    EventSink      m_eventSink;
    std::vector<nlohmann::json> m_failures;
    size_t m_failureCount = 0;
    EventObserver  m_eventObserver;
    int m_autoId = 0;
};

} // namespace Core
} // namespace Phyxel
