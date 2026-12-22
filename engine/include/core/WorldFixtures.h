#pragma once

#include "core/VariableCondition.h"

#include <functional>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel::Core {

class PlacedObjectManager;

/// A persistent interactable world fixture (game.json "fixtures"): a terminal, lever, sign, shrine...
/// It is an interaction point at a position - the world geometry it belongs to is ordinary voxels /
/// a placed template - whose use runs authored trigger actions (the shared host vocabulary:
/// start_dialogue, set_story_variable, open_door, play_sound...). No NPC, visible or hidden.
///
///   { "id": "bridge_terminal", "name": "Terminal", "position": {"x","y","z"},
///     "prompt": "Use terminal", "radius": 1.8, "view_angle_half": 90,
///     "enabled": true, "once": false, "enabled_if": {"variable": "power_on", "equals": true},
///     "dialogue": "terminal.json" | {inline tree}, "speaker": "Terminal",
///     "actions": [ {"type": "set_story_variable", ...} ] }
///
/// "dialogue" is shorthand for a leading start_dialogue {file|tree, speaker}. A fixture is usable when
/// enabled, its enabled_if holds and (if once) it has not been used; an unusable fixture shows no
/// prompt and cannot be used. Using one emits "fixture_used" {fixture, uses} to triggers.
/// Hosts: editor and standalone share this class; state (enabled, uses) persists with the profile.
struct FixtureDef {
    std::string id;
    std::string name;
    std::string prompt;
    glm::vec3 position{0.0f};
    float radius = 1.8f;
    float viewAngleHalf = 90.0f;
    bool enabled = true;
    bool once = false;
    nlohmann::json enabledIf;   // VariableCondition; null = always
    nlohmann::json actions = nlohmann::json::array();  // run in order on use
};

class WorldFixtures {
public:
    using ActionRunner = std::function<void(const nlohmann::json& action, const std::string& sourceId)>;
    using EventSink = std::function<void(const std::string& type, const nlohmann::json& data)>;

    void setActionRunner(ActionRunner fn) { m_run = std::move(fn); }
    void setEventSink(EventSink fn) { m_emit = std::move(fn); }
    void setVariableResolver(VariableResolver fn) { m_resolve = std::move(fn); }

    /// Parse one definition. False + why on a malformed entry.
    static bool parse(const nlohmann::json& j, FixtureDef& out, std::string& why);

    /// Replace every fixture with `defs` (game.json "fixtures"), registering an interaction point per
    /// fixture in `placed`. Returns the number loaded; each refused entry adds a reason to warnings.
    int load(const nlohmann::json& defs, PlacedObjectManager& placed, std::vector<std::string>* warnings = nullptr);
    /// Remove every fixture (and its interaction point).
    void clear(PlacedObjectManager* placed);

    /// Usable now? False + why (disabled / condition / used / unknown).
    bool available(const std::string& id, std::string* why = nullptr) const;
    /// Use it: runs its actions through the ActionRunner and emits fixture_used. False + why if unusable.
    bool use(const std::string& id, std::string* why = nullptr);
    bool setEnabled(const std::string& id, bool enabled);

    /// The fixture an interaction object belongs to ("" if none).
    std::string idForObject(const std::string& objectId) const;
    std::string promptFor(const std::string& id) const;

    /// Persisted state: [{id, enabled, uses}] (definitions come from game.json).
    nlohmann::json stateJson() const;
    void applyState(const nlohmann::json& state);

    /// Readback for the API: every fixture with its definition and live state.
    nlohmann::json list() const;
    /// The shared API: "fixtures" (list), "fixtures/use" {id}, "fixtures/set_enabled" {id, enabled}.
    nlohmann::json api(const std::string& action, const nlohmann::json& params);

    size_t size() const { return m_fixtures.size(); }

private:
    struct Entry { FixtureDef def; std::string objectId; bool enabled = true; int uses = 0; };
    const Entry* find(const std::string& id) const;
    Entry* find(const std::string& id);

    std::vector<Entry> m_fixtures;
    ActionRunner m_run;
    EventSink m_emit;
    VariableResolver m_resolve;
};

} // namespace Phyxel::Core
