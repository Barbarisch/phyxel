#pragma once

// ============================================================================
// StructureBuildService — the ONE engine entry point for building a generated
// structure into the live world (Structure Generation v2).
//
// Extracted from the editor's build_structure command handler so every caller
// (HTTP API command, GameDefinitionLoader "structures", build_settlement) runs
// the SAME pipeline:
//   BuildingProgram -> autofillRoomLayout(typology) -> validation gate ->
//   context-aware placement (overlap removal) -> prepare_pad / excavate_basement
//   -> StructureRealizer (subcube shell) -> place -> register + assembly_plan
//   metadata -> engine-decided furniture / signage (chimneys are SHELL, not furnish).
//
// The legacy v1 composite generators (house/tavern/tower, BuildingSpec) are
// REMOVED; plain house/tavern requests are aliased onto v2 typologies by the
// callers. Primitive placements (wall, staircase, furniture pieces...) reuse
// placeAndRegister so their registration/undo/navgrid behavior stays identical.
// ============================================================================

#include "core/MicroCanvas.h"
#include <climits>
#include <functional>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "core/KeepClear.h"   // KeepClearBox

namespace Phyxel {
class ChunkManager;
class ObjectTemplateManager;

namespace Core {

/// canvasSink's seat argument when the caller names no level: the sink seats the shell at the MEDIAN ground top
/// under the footprint (main's F8.3 rule).
inline constexpr int kCanvasSinkNoSeat = INT_MIN;
class PlacedObjectManager;
struct PlacedObject;
class LocationRegistry;
class NPCManager;
class ItemPropManager;
struct StructureResult;

class StructureBuildService {
public:
    struct Deps {
        ChunkManager* chunkManager = nullptr;            ///< REQUIRED
        PlacedObjectManager* placedObjects = nullptr;    ///< optional: no registration without it
        ObjectTemplateManager* templates = nullptr;      ///< optional: furniture/signage need it
        LocationRegistry* locations = nullptr;           ///< optional: location auto-registration
        NPCManager* npcs = nullptr;                      ///< optional: navgrid rebuild
        ItemPropManager* itemProps = nullptr;            ///< optional: surface items become
                                                         ///< pickable props (else clutter templates)
        /// Optional undo hook (the editor snapshots the region before destructive ops).
        std::function<void(const glm::ivec3& minCorner, const glm::ivec3& maxCorner,
                           const std::string& label)> pushUndo;
        /// M5 place_lights (#18): register a real engine point light for a lamp/hearth
        /// fixture. A CALLBACK because engine/core must not depend on graphics/ —
        /// the editor wires it to LightManager::addPointLight. Returns the light id,
        /// or -1 at capacity. Null (tests/headless) = fixtures are still placed, but
        /// nothing illuminates; the build reports lights_registered = 0 honestly.
        std::function<int(const glm::vec3& pos, const glm::vec3& color,
                          float intensity, float radius)> addPointLight;
        /// Designer anchors the furnisher must keep clear (KeepClear.h): the scene's
        /// transition-trigger regions. Regen #16 of Ravenmere parked a barrel on the
        /// cellar trapdoor cell because the generator never heard of the trigger.
        std::vector<KeepClearBox> keepClear;
        /// docs/VoxelFoundationPlan.md F7.11: when set, the shell is realized on the 1/8 m grid
        /// (StructureGrid::foundation) and, after validate_realized, handed here instead of being placed
        /// on the old grid -- place / furnish / emit do not run. Args: the canvas, story 0's walkable
        /// floor (canvas cells), the footprint origin cube x / z, and the SEAT: the world 1/8 m voxel Y the canvas's
        /// local y = 0 lands at, or kCanvasSinkNoSeat (the sink seats at the median ground top under the footprint,
        /// main's rule). The forge gives a seat only when the program carries "pad_y". Returns the build's response.
        std::function<nlohmann::json(const MicroCanvas& canvas, int floorTopCell, int originX, int originZ, int seatBaseEighth)> canvasSink;
        /// F7.21b: with canvasSink, furnish the 1/8 m shell before it is handed over -- FurniturePlacer at perM 8
        /// (F7.21a) with the 1/8 m furniture library (resources/templates_g8/furniture) painted into the canvas
        /// (never over a shell cell). Items, lights, signage and nav are not in this stage yet (stated in the reply).
        bool canvasFurnish = false;
        bool canvasFixtureStub = false;   ///< F7.21e (tests): no fixture records (the red)
    };

    /// Full v2 build from build_structure params (expects footprint/stories/...;
    /// the "schema":"v2" tag is the caller's routing concern, not validated here).
    /// Returns the API response json ({"success":true,...} or {"error":...}).
    static nlohmann::json buildV2(const nlohmann::json& params, const Deps& deps);

    /// Shared placement tail for an already-generated StructureResult (primitives:
    /// wall/staircase/furniture/...): undo snapshot, place, honest-zero check,
    /// location + placed-object registration, grass clearing, navgrid rebuild.
    /// `planMeta` (optional) is persisted as metadata "assembly_plan".
    static nlohmann::json placeAndRegister(const StructureResult& structure,
                                           const nlohmann::json& params, const Deps& deps,
                                           const nlohmann::json& planMeta = nullptr);

    /// Map a legacy v1 composite request ({"type":"house"|"tavern", width/depth/
    /// stories/...}) onto v2 build params (typology + style + footprint + stories).
    /// Returns nullptr json if the type has no v2 alias (e.g. "tower").
    static nlohmann::json aliasLegacyParams(const nlohmann::json& params);

    /// Snap a location anchor to the nearest STANDABLE cell (solid floor below,
    /// 2 cells of air) within `radius`, searching XZ rings outward and Y within
    /// +/-3 of the anchor. Derived anchors can land in dead columns (under an eave
    /// overhang, on a fence line) where pathfinding cannot resolve a goal —
    /// measured live: an unsnapped tavern anchor left 12 residents `no_route`.
    /// Returns the standing cell (feet position), or `cell` unchanged if nothing
    /// standable is found in range. Pure over `solidAt` — unit-testable.
    /// `avoid` (optional) rejects candidate cells — e.g. the structure's own XZ
    /// footprint, so an anchor never snaps INSIDE the building (interiors are
    /// standable floor, but the NavGraph cannot yet route exterior->interior, so
    /// an indoor anchor is a dead schedule target).
    /// `preferDir` (optional, M5b-1): the direction the anchor's meaning points along - a front-door
    /// marker's outward normal - so a displaced anchor stays IN FRONT of its door (further out, up or
    /// down a cube or two) before the search turns a corner.
    /// `maxUp` (pass 3, the resident on a roof): the highest level above the anchor the snap may take, in cubes.
    /// 3 = the search as it was. A FRONT-DOOR marker passes 1: the ground outside a door is at or under its floor
    /// (the doorsteps never raise it above the threshold), so a standable cell two or three cubes up in the marker's
    /// column is the top of an eave or a porch - the lab town's lot 20 seated its resident there.
    static glm::ivec3 snapToStandable(const std::function<bool(const glm::ivec3&)>& solidAt,
                                      const glm::ivec3& cell, int radius = 5,
                                      const std::function<bool(const glm::ivec3&)>& avoid = {},
                                      const glm::ivec2& preferDir = glm::ivec2(0, 0), int maxUp = 3,
                                      bool* found = nullptr);   ///< *found = false: nothing standable, `cell` returned as given

    // ---- Fixture-light persistence ---------------------------------------------------
    // LightManager lights live only in memory, so a saved settlement used to come back
    // with every lamp and hearth UNLIT (PerfProgram 2026-09 §16.1: CityBench C-25 had 67
    // fixture lights at build and 0 after a relaunch). The build therefore records each
    // light it registers on the STRUCTURE's placed object (metadata key `kLightsKey`, an
    // array of lightRecord()s; hearths have no fixture object of their own), and every
    // world load re-registers them with restoreLights(). World units, linear RGB. Each
    // record also carries "id", the LightManager id in THIS session (rewritten by
    // restoreLights), so removing the structure removes its lights.
    static constexpr const char* kLightsKey = "lights";
    static nlohmann::json lightRecord(const glm::vec3& pos, const glm::vec3& color,
                                      float intensity, float radius, const std::string& type,
                                      int lightId);
    /// The session light ids recorded on `obj` (empty for objects with no light records).
    static std::vector<int> recordedLightIds(const PlacedObject& obj);
    struct LightRestore {
        int restored = 0;    ///< re-registered
        int refused = 0;     ///< addPointLight returned -1 (capacity)
        int malformed = 0;   ///< record missing fields / non-finite values: skipped, never guessed
    };
    /// Re-register every recorded structure light through `addPointLight` (the same hook the
    /// build uses) and write each new id back into its record (-1 when refused). Call once
    /// per world load, after PlacedObjectManager::loadFromDb.
    static LightRestore restoreLights(
        PlacedObjectManager& placed,
        const std::function<int(const glm::vec3& pos, const glm::vec3& color,
                                float intensity, float radius)>& addPointLight);
};

} // namespace Core
} // namespace Phyxel
