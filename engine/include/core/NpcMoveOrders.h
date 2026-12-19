#pragma once
// Finite NPC move orders (trigger action "walk_npc_to", feedback 2026-12-18 EndarSpire2): walk an existing NPC to a
// world point or a live entity, on the normal nav stack, then report it and run follow-up actions - a choreographed
// beat ("walk to the console, then to the door, then play an animation") written as data. Shared by the editor and
// standalone games.
//
// {"type": "walk_npc_to", "npc": "Trask",
//  "to": {"x": 12, "y": 20, "z": 8}  |  "entity": "player" / "npc_Carth" / any registered entity id,
//  "speed": "walk" | "run" | <m/s>, "radius": 0.6, "timeout": 60, "after": "hold" | "restore", "id": "trask_1",
//  "on_arrive": [actions...], "on_fail": [actions...]}
//
// - The NPC's behaviour is replaced for the walk. "after": "hold" (default) leaves it standing at the goal;
//   "restore" gives it back the behaviour it had (patrol, schedule...) on arrival, failure or stop.
// - Events: npc_move_started, npc_arrived, npc_move_failed {id, npc, reason}, npc_move_cancelled. A new order for
//   the same NPC cancels the old one.
// - Sequencing: on_arrive / on_fail run through the host's trigger-action executor, so they may hold more
//   walk_npc_to orders, play_npc_animation, start_dialogue, any action with a "delay".
// - Refused (nothing changes) on: no such NPC, no / both targets, a bad speed / radius / timeout, an unknown entity.

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Scene { class NPCBehavior; class PatrolBehavior; }
namespace Core {
class NPCManager;
class EntityRegistry;

class NpcMoveOrders {
public:
    using RunActions = std::function<void(const nlohmann::json& actions, const std::string& source)>;
    using Emit = std::function<void(const std::string& type, const nlohmann::json& data)>;

    void setRunActions(RunActions f) { runActions_ = std::move(f); }
    void setEmit(Emit f) { emit_ = std::move(f); }

    bool start(const nlohmann::json& action, NPCManager* npcs, EntityRegistry* registry, std::string* error);
    /// Stop the order with this id (or for this NPC name). Emits npc_move_cancelled.
    bool stop(const std::string& idOrNpc, NPCManager* npcs);
    void tick(float dt, NPCManager* npcs);
    nlohmann::json status(NPCManager* npcs) const;
    /// A (re)loaded game: forget every order (the NPCs it pointed at are gone or rebuilt).
    void clear() { orders_.clear(); }
    size_t size() const { return orders_.size(); }

    static constexpr float kWalkSpeed = 2.0f, kRunSpeed = 5.0f;
    /// A point order with no new closest approach for this long fails as "blocked" (longer than the walker's own
    /// 1.5 s replan + 5 s unstick recovery, so those get their chance first).
    static constexpr float kBlockedSeconds = 6.0f;

private:
    struct Order {
        std::string id, npc, entity;
        glm::vec3 point{0.0f};
        float speed = kWalkSpeed, radius = 0.6f, timeout = 60.0f, elapsed = 0.0f;
        bool restore = false;
        float best = 1e9f, sinceProgress = 0.0f;   ///< closest XZ distance so far + seconds without beating it
        nlohmann::json onArrive = nlohmann::json::array(), onFail = nlohmann::json::array();
        std::unique_ptr<Scene::NPCBehavior> previous;   ///< kept for "after": "restore"
        Scene::PatrolBehavior* walker = nullptr;          ///< owned by the NPC while the order runs
    };
    void finish(Order& o, NPCManager* npcs, const std::string& event, const nlohmann::json& extra,
                const nlohmann::json& actions);
    std::vector<std::unique_ptr<Order>> orders_;
    RunActions runActions_;
    Emit emit_;
};

}  // namespace Core
}  // namespace Phyxel
