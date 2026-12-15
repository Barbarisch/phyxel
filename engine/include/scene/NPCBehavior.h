#pragma once

#include <string>
#include <functional>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {

// Forward declarations
class ChunkManager;
class RaycastVisualizer;
namespace Core { class EntityRegistry; class LocationRegistry; class NavGraph; class PathService; class CombatSystem; }
namespace Graphics { class LightManager; class DayNightCycle; }
namespace UI { class SpeechBubbleManager; }

namespace Scene {

class Entity;

/// Context passed to NPC behaviors each frame, providing access to engine systems.
struct NPCContext {
    Entity* self = nullptr;
    std::string selfId;
    Core::EntityRegistry* entityRegistry = nullptr;
    Graphics::LightManager* lightManager = nullptr;
    UI::SpeechBubbleManager* speechBubbleManager = nullptr;
    Graphics::DayNightCycle* dayNightCycle = nullptr;       ///< World time (may be null)
    Core::LocationRegistry* locationRegistry = nullptr;     ///< Named locations (may be null)
    ChunkManager* chunkManager = nullptr;                   ///< Voxel world (for LOS raycasts)
    RaycastVisualizer* raycastVisualizer = nullptr;         ///< Debug line drawing (for FOV cones)
    Core::NavGraph* navGraph = nullptr;                     ///< 3D nav graph for path-following (may be null)
    Core::PathService* pathService = nullptr;               ///< async path queries (may be null → sync fallback)
    Core::CombatSystem* combatSystem = nullptr;             ///< for real-time combat behaviors to deal damage (may be null)

    /// Lookup position of another entity by ID (may be null if registry unavailable).
    std::function<glm::vec3(const std::string&)> getEntityPosition;

    /// Follow-mode recovery hook. Invoked only after the NavGraph honestly
    /// reports no route; a host may open a nearby unlocked door separating the
    /// NPC from its target, then the behavior retries after the graph refresh.
    std::function<bool(const glm::vec3& from, const glm::vec3& to)> requestDoorTraversal;
};

/// Abstract interface for NPC behavior strategies.
/// Concrete implementations define how an NPC acts each frame.
class NPCBehavior {
public:
    virtual ~NPCBehavior() = default;

    /// Called each frame with delta time and the NPC's context.
    virtual void update(float dt, NPCContext& ctx) = 0;

    /// Called when a player or other entity interacts with this NPC.
    virtual void onInteract(Entity* interactor) = 0;

    /// Called when a game event is broadcast to this NPC.
    virtual void onEvent(const std::string& eventType, const nlohmann::json& data) = 0;

    /// Returns a human-readable name for this behavior type.
    virtual std::string getBehaviorName() const = 0;
};

} // namespace Scene
} // namespace Phyxel
