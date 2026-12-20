#pragma once

#include <string>
#include <functional>
#include <unordered_map>
#include <utility>
#include <vector>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {

class ObjectTemplateManager;

namespace Core {

class KinematicVoxelManager;
struct KinematicVoxel;
class PlacedObjectManager;
class NavGrid;

/// How a door's leaves move between closed and open.
enum class DoorMotion {
    Swing,   ///< one leaf rotates about the hinge (Y axis) by openAngle
    Slide,   ///< every leaf translates from its offset by its own openTranslation (linear / multi-leaf)
};

/// One leaf of a sliding door, as authored (game.json "leaves", register_door "leaves").
/// All vectors are metres in the DOOR's local frame (before baseRotation), relative to the door origin.
struct DoorLeafSpec {
    std::string templateRef;             ///< 1/8 m template name or path (project templates_g8, then the engine's),
                                         ///< or a legacy template name known to ObjectTemplateManager
    glm::vec3   offset{0.0f};            ///< the leaf's template origin when CLOSED
    glm::vec3   openTranslation{0.0f};   ///< travel from closed to fully open (a double door: opposite signs)
};

/// Runtime state of one leaf.
struct DoorLeaf {
    std::string kineticObjId;
    std::string templateRef;
    glm::vec3   offset{0.0f};
    glm::vec3   openTranslation{0.0f};
};

/// Runtime state for one registered door.
struct DoorState {
    std::string placedObjectId;          ///< Linked PlacedObject in PlacedObjectManager
    std::string kineticObjId;            ///< Linked KinematicVoxelObject (Swing; for Slide = the first leaf's)
    DoorMotion  motion = DoorMotion::Swing;
    std::vector<DoorLeaf> leaves;        ///< Slide: every leaf (Swing: empty, the leaf is kineticObjId)
    float       progress       = 0.0f;   ///< Slide: 0 = closed, 1 = fully open
    float       targetProgress = 0.0f;   ///< Slide: animation target, 0 or 1
    float       slideSpeed     = 1.0f;   ///< Slide: metres per second along the longest leaf travel
    glm::vec3   worldHingePos{0.0f};    ///< World position of the hinge edge (template origin)
    int         baseRotation = 0;        ///< Placement rotation 0/90/180/270 degrees
    float       openAngle    = 90.0f;    ///< Y-axis rotation (degrees) of the fully-open position
    float       closedAngle  = 0.0f;    ///< Y-axis rotation (degrees) of the fully-closed position
    float       currentAngle = 0.0f;    ///< Animated current angle (degrees)
    float       targetAngle  = 0.0f;    ///< Animation target: openAngle or closedAngle
    float       swingSpeed   = 120.0f;  ///< Degrees per second
    bool        isOpen       = false;
    bool        locked       = false;
    bool        npcAutoOpen  = false;     ///< Followers may request this door; opt-in per fixture
    std::string keyItemId;               ///< Required item ID to unlock, empty = no lock
    bool        settled      = true;     ///< True when currentAngle == targetAngle
};

enum class DoorInteractionResult {
    NotFound,
    Opening,
    Closing,
    Locked,
    UnlockedAndOpening,
};

/// Drives door animations and manages the door lifecycle.
///
/// Each door is backed by a KinematicVoxelObject (rendering + collision) linked to a
/// PlacedObject (world position + metadata persistence). The static chunk voxels are
/// removed when the door is registered — the kinematic object renders in their place.
///
/// Usage:
///   1. Place a door template via PlacedObjectManager::placeTemplate()
///   2. Call DoorManager::registerDoor() with the placed object ID
///   3. Call DoorManager::update(dt) each frame (before physics step)
///   4. Call open/close/toggle in response to player interaction (set via DoorCallback)
class DoorManager {
public:
    /// Called when a door finishes swinging open or closed.
    using SettleCallback = std::function<void(const std::string& placedObjectId, bool isOpen)>;

    DoorManager() = default;

    void setKinematicVoxelManager(KinematicVoxelManager* m)  { m_kinematic       = m; }
    void setPlacedObjectManager(PlacedObjectManager* m)       { m_placedObjects   = m; }
    void setObjectTemplateManager(ObjectTemplateManager* m)   { m_templateManager = m; }
    void setNavGrid(NavGrid* m)                               { m_navGrid         = m; }

    /// Fired when a door finishes opening or closing. Typically used to trigger NavGrid rebuild.
    void setSettleCallback(SettleCallback cb) { m_settleCallback = std::move(cb); }

    /// Register a placed object as a door.
    ///
    /// Loads full-cube voxels from the named template, creates a KinematicVoxelObject,
    /// removes the static chunk voxels from the placed object's bounding region, and
    /// writes initial door metadata to PlacedObject::metadata.
    ///
    /// Convention: the template must be authored with its hinge edge at the local origin.
    ///
    /// @param placedObjectId  ID returned by PlacedObjectManager::placeTemplate()
    /// @param templateName    Template name used for voxel data
    /// @param worldHingePos   World position of the hinge edge
    /// @param baseRotation    Placement rotation in degrees (0/90/180/270)
    /// @param openAngle       Y-axis rotation degrees of the fully-open position (default 90)
    /// @param swingSpeed      Degrees per second (default 120)
    /// @param thickness       Z-axis thickness in microcubes (1-16, default 16 = full cube)
    bool registerDoor(const std::string& placedObjectId,
                      const std::string& templateName,
                      const glm::vec3&   worldHingePos,
                      int                baseRotation = 0,
                      float              openAngle    = 90.0f,
                      float              swingSpeed   = 120.0f,
                      int                thickness    = 16);

    /// Register a SLIDING door: one or more leaves, each translating in the door's local frame (a paired door is
    /// two leaves with opposite openTranslation). The placed object is the door's addressable record; its leaves
    /// are kinematic objects owned by it. Refused (false, *err set) when there is no leaf, a leaf template does
    /// not resolve or has no voxels, no leaf moves, or slideSpeed is not positive.
    /// @param origin        world position (metres) of the door's local origin
    /// @param baseRotation  placement rotation in degrees (0/90/180/270) about +Y
    /// @param slideSpeed    metres per second along the longest leaf travel (the leaves arrive together)
    bool registerSlidingDoor(const std::string& placedObjectId,
                             const glm::vec3& origin,
                             int baseRotation,
                             const std::vector<DoorLeafSpec>& leaves,
                             float slideSpeed = 1.0f,
                             std::string* err = nullptr);

    /// Leaf voxels for a template reference: a 1/8 m template (project resources/templates_g8, then the engine's,
    /// by stem or path) split at 1 m so each piece textures like the world; else a legacy template through
    /// ObjectTemplateManager. Empty (and *err set) when it resolves to nothing.
    std::vector<KinematicVoxel> leafVoxels(const std::string& templateRef, std::string* err = nullptr) const;

    /// A leaf's current world transform (Slide), or the door's (Swing, leafIndex 0).
    glm::mat4 leafTransform(const DoorState& door, size_t leafIndex) const;

    /// Remove a door, destroy its KinematicVoxelObject, and re-bake voxels into the chunk.
    void unregisterDoor(const std::string& placedObjectId);

    /// Step all door animations. Call once per frame before the physics step.
    void update(float dt);

    /// Open / close / toggle by the runtime placed-object id OR the authored game.json door id.
    void open(const std::string& doorId);
    void close(const std::string& doorId);
    void toggle(const std::string& doorId);

    /// Player-facing door use. A locked door opens only when its required key
    /// is present according to `hasKey`; successful key use permanently
    /// unlocks the door before opening it. Script/API open() remains a direct
    /// control operation and still refuses locked doors.
    using KeyCheck = std::function<bool(const std::string& itemId)>;
    DoorInteractionResult interact(const std::string& placedObjectId,
                                   const KeyCheck& hasKey = {});

    /// Ask a nearby unlocked door to clear a route whose endpoints lie on
    /// opposite sides of its closed leaf. Used by followers after an honest
    /// NavGraph no-path result. Returns true only when an opening was started.
    bool requestTraversal(const glm::vec3& from, const glm::vec3& to,
                          float maxDistance = 4.0f);

    /// Followers must not silently operate ordinary player-facing doors. Games
    /// can opt specific fixtures (for example, automatic bulkheads) into NPC
    /// traversal requests.
    void setNpcAutoOpen(const std::string& placedObjectId, bool enabled);

    bool isOpen(const std::string& placedObjectId) const;
    bool isLocked(const std::string& placedObjectId) const;
    /// True when the door is heading for (or at) its open pose.
    static bool targetIsOpen(const DoorState& door);
    /// Resolve either the runtime placed-object id or the authored game.json
    /// door id stored as PlacedObject metadata. Returns empty when absent.
    std::string resolveDoorId(const std::string& runtimeOrSourceId) const;
    /// Lock or unlock a door by its runtime placed-object id OR its authored game.json door id. A null keyItemId keeps
    /// the door's current key; "" clears it. Returns false (nothing changed) when there is no such door. Emits
    /// "door_locked" / "door_unlocked" {door, placed_object_id, key_item_id} through the event sink on a change of
    /// state, so triggers can chain on it (feedback 2026-12-16).
    /// `emitEvent` false = a silent set (the definition loader's initial state is not a gameplay event).
    bool setLocked(const std::string& doorId, bool locked, const std::string* keyItemId = nullptr,
                   bool emitEvent = true);
    /// Legacy form: always sets the key (an empty key = none).
    bool setLocked(const std::string& doorId, bool locked, const std::string& keyItemId) {
        return setLocked(doorId, locked, &keyItemId);
    }

    using EventSink = std::function<void(const std::string& event, const nlohmann::json& data)>;
    void setEventSink(EventSink sink) { m_eventSink = std::move(sink); }

    const std::unordered_map<std::string, DoorState>& getDoors() const { return m_doors; }

    /// Current world-space navigation blockers. A door remains blocked while it
    /// opens and is removed only after reaching the fully-open pose; conversely,
    /// it becomes blocked only after a close has settled. This prevents planners
    /// from routing an actor through a moving leaf.
    std::vector<std::pair<glm::vec3, glm::vec3>> navObstacleBoxes() const;

    /// World AABB of every door leaf in its CURRENT pose, open or closed (a leaf is a solid object in any pose).
    /// The third-person camera collides with them (feedback 2026-12-20: a closed door is a kinematic object, not
    /// world voxels, so the boom passed through it and the door filled the view).
    std::vector<std::pair<glm::vec3, glm::vec3>> leafBoxes() const;

    /// Write open/closed/locked/angle to each door's PlacedObject::metadata.
    void persistStates();

    /// Restore door states from PlacedObject::metadata.
    /// Call after world load for any placed objects whose metadata contains door data.
    void restoreStates();

    void clear() { m_doors.clear(); }

private:
    /// Compute the world transform for a door at its current angle.
    glm::mat4 computeTransform(const DoorState& door) const;

    /// Called when currentAngle reaches targetAngle. Refreshes NavGrid and persists state.
    void onSettle(DoorState& door);
    void emitDoorEvent(const DoorState& door, const char* event);

    /// Every kinematic object the door moves (Swing: one; Slide: one per leaf).
    std::vector<std::string> kineticIds(const DoorState& door) const;
    /// Union of the door's leaves' current world AABBs; false when none is known.
    bool doorAabb(const DoorState& door, glm::vec3& lo, glm::vec3& hi) const;
    void setBlocks(const DoorState& door, bool blocks);
    void writeSlideMetadata(const DoorState& door);

    KinematicVoxelManager* m_kinematic       = nullptr;
    PlacedObjectManager*   m_placedObjects   = nullptr;
    ObjectTemplateManager* m_templateManager = nullptr;
    NavGrid*               m_navGrid         = nullptr;
    SettleCallback         m_settleCallback;
    EventSink              m_eventSink;

    std::unordered_map<std::string, DoorState> m_doors;
};

} // namespace Core
} // namespace Phyxel
