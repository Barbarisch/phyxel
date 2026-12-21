#pragma once

// ============================================================================
// SettlementBuildService — the ONE engine entry point for composing a whole
// settlement into the live world. The settlement-scale sibling of
// StructureBuildService (which owns the single-building pipeline).
//
// WHY THIS EXISTS: this logic used to live inside the editor's build_settlement
// command handler (~980 lines in editor/src/Application.cpp). Every dependency it
// needs was ALREADY engine-side, so it was located in the editor rather than
// coupled to it — and that location cost real capability:
//   * no headless test surface for the COMPOSITION itself (settlement tests could
//     only exercise the pure planners it calls, never the handler's own
//     assembly), so fixes landed as untestable edits inside lambdas;
//   * a shipped game could not generate a settlement at all — phyxel_core had no
//     settlement entry point, so GameApiService could never reach one;
//   * terrain-mode walkability could not be validated headlessly, because the
//     terrain sampling lived in the handler.
//
// The pipeline, unchanged:
//   grounding gate -> program (era/tier) resolution -> layout (main-street /
//   city / terrain-scatter / legacy grid) -> per-plot building assignment ->
//   WORK UNITS: clear parcels -> terrace -> pave streets/paths -> fence ->
//   yard props + well -> one v2 build per building -> street sweep -> nav
//   rebuild -> spawn residents.
//
// SLICING CONTRACT: plan() does the fail-fast planning inline and returns the
// heavy phases as ordered WORK UNITS instead of running them. The CALLER decides
// how to drive them — the editor queues them on MainThreadJobs (one per frame,
// [no-frozen-engine]); a test or a headless host can just run them in order.
// This is the seam that keeps the job system out of the engine service.
// ============================================================================

#include "core/MicroCanvas.h"
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <functional>

#include <glm/glm.hpp>

#include "core/KeepClear.h"   // KeepClearBox
#include "core/StructureBuildService.h"   // M0: Deps::structureDeps()

namespace Phyxel {
class WorldGenerator;
class ChunkManager;
class ObjectTemplateManager;

namespace Core {
class PlacedObjectManager;
class LocationRegistry;
class NPCManager;
class ItemPropManager;

/// Top solid voxel of a WORLD column — the elevation primitive the whole settlement
/// pipeline seats against. `floraBlind` skips flora so ELEVATION decisions (grading,
/// seating, terracing, buildability, fences) never read a canopy as ground; the raw
/// scan answers "what physically occupies this column" (clearing).
///
/// floraBlind requires a real CUBE: terrain is always full cubes, so a present-but-
/// cubeless cell is sub/micro content (tree branches, fences, paving) and is never
/// ground. An earlier version filtered only flora CUBES, and a spruce's micro
/// mid-section read as a hill — the street grader paved a bump OVER the tree and the
/// road stayed nav-blocked underneath.
int settlementTopScan(ChunkManager* cm, int oy, int wx, int wz, bool floraBlind);
/// The same read started at cell capCubeY (inclusive) instead of the sky: what stands above the cap (an eave over a
/// door spur) is never the ground. Used by the paving laid after the buildings.
int settlementTopScanBelow(ChunkManager* cm, int oy, int wx, int wz, bool floraBlind, int capCubeY);

class SettlementBuildService {
public:
    struct Deps {
        ChunkManager* chunkManager = nullptr;            ///< REQUIRED for anything world-touching
        PlacedObjectManager* placedObjects = nullptr;    ///< optional: no props/registration without it
        /// M6-8-0 (pm_chain665.txt): the generator a {"map_only": true} plan reads when there is NO chunk manager -
        /// the site's map from the generator's fields alone (what generation itself can ask for).
        WorldGenerator* mapGenerator = nullptr;
        ObjectTemplateManager* templates = nullptr;      ///< optional: props/furniture need it
        LocationRegistry* locations = nullptr;           ///< optional: location auto-registration
        NPCManager* npcs = nullptr;                      ///< optional: nav rebuild + residents
        /// Optional: forwarded to each building's StructureBuildService::Deps. Without it
        /// settlement interiors get NO item props at all — tableware on tables AND the
        /// painted trade-sign items silently downgrade (every sign fell back to the blank
        /// hanging_sign board; found from the user's city review 2026-08-27).
        ItemPropManager* itemProps = nullptr;
        /// Optional undo hook (the editor snapshots each region before destructive ops).
        std::function<void(const glm::ivec3& minCorner, const glm::ivec3& maxCorner,
                           const std::string& label)> pushUndo;
        /// M5: forwarded to each building's StructureBuildService::Deps so settlement
        /// interiors get real point lights too (engine/core must not link graphics/).
        std::function<int(const glm::vec3& pos, const glm::vec3& color,
                          float intensity, float radius)> addPointLight;
        /// Forwarded to every building: designer anchors (transition-trigger regions)
        /// the furnisher must keep clear - see StructureBuildService::Deps::keepClear.
        std::vector<KeepClearBox> keepClear;
        /// docs/VoxelFoundationPlan.md F7.12: forwarded to every building (StructureBuildService::Deps::canvasSink):
        /// the switched world takes each house's 1/8 m shell. The settlement's own writers (streets, paving,
        /// fences, the pad) do not use it yet.
        std::function<nlohmann::json(const MicroCanvas& canvas, int floorTopCell, int originX, int originZ, int seatBaseEighth)> canvasSink;
        /// WorldForge v2 port (run R9): forwarded to every building (StructureBuildService::Deps::canvasFurnish, main's F7.21b-f):
        /// with canvasSink, each house's 1/8 m shell is furnished before the sink takes it (furniture voxels in the
        /// canvas, then lights, item props, the sign board and fixture records). Off by default, as on main.
        bool canvasFurnish = false;
        /// WorldForge v2 port (run R9): called with each BUILT building's reply (the sink's, with "structure_id" and, when
        /// furnished, "furnish_grid8") so the host can hand the lights / props / fixtures to the sink's own structure
        /// registry - what the editor's build_structure route does inline after buildV2 (F7.21c-e).
        std::function<void(const nlohmann::json& reply)> canvasBuilt;

        /// M0 (WorldForgeV2Plan §5 M0, "one Deps factory"): the per-building dependencies,
        /// derived from these - the ONLY place the settlement -> structure mapping lives
        /// (it was copied by hand inside the building unit and in three editor sites).
        StructureBuildService::Deps structureDeps() const;
    };

    /// One deferred phase of the build. `label` is the progress name shown to the user.
    struct WorkUnit {
        std::string label;
        std::function<void()> run;
    };

    /// The planned settlement: a fail-fast result plus the deferred heavy phases.
    struct Plan {
        nlohmann::json error;          ///< non-null => planning FAILED; units is empty
        nlohmann::json settlement;     ///< {plots, streets, buildings, origin}
        nlohmann::json program;        ///< {era, tier, seed, morphology, ...} when program mode
        /// M5a (WorldForgeV2Plan §M5): the settlement MAP the plan was realized from (SettlementMap::toJson -
        /// nodes, ways, lots, areas, settlement-local cubes + origin), for every program tier (D41); null on
        /// the legacy non-program path. The ledger stores it per site, out of the plan hash.
        nlohmann::json map;
        /// M6-8c: the ways' cube-level bench of a PLANNED map (world x, the cube's y, world z) - empty for a stored map
        std::vector<glm::ivec3> wayGrade;
        /// pm_chain824: the channel cells a PLANNED map left out of its terrace model (world x, z); read by generation's
        /// bake (WorldGenerator's site mask), which answers them per site - NOT dead (the eighteenth audit misread it)
        std::vector<glm::ivec2> terraceChannelCells;
        nlohmann::json queuedBuilds;   ///< array: one entry per building to be built
        std::string jobLabel;          ///< human label for the caller's job/progress system
        std::vector<WorkUnit> units;   ///< run IN ORDER (site prep precedes buildings)

        /// Per-phase results the units fill in as they run. Shared so the caller can
        /// fold them into a response AFTER the units have executed (they are empty at
        /// plan() time — reading them before running the units yields nothing).
        std::shared_ptr<nlohmann::json> paths;
        std::shared_ptr<nlohmann::json> yardProps;
        std::shared_ptr<nlohmann::json> residents;
        /// M3 repair-then-refuse: lots whose build REFUSED and whose one re-rolled
        /// variant ALSO refused (array of {lot, typology, retry_typology, error,
        /// retry_error}). Empty = every lot built (possibly on its re-roll). Filled
        /// by the building units as they run.
        std::shared_ptr<nlohmann::json> lotFailures;
        /// M5b-1a (2026-11-13): one record per building SEATED AT A WAY - {lot, typology, style, pad_y (world cube),
        /// way_level (world micro, the standing level read at the door approach), offset_used (the threshold above
        /// the pad top the seat assumed, micro), threshold (the forge's floor top, world micro), offset_measured
        /// (threshold - pad_y * 9)}. Filled by the building units as they run. Diagnostic; never hashed.
        std::shared_ptr<nlohmann::json> seats;
        /// M5b-1a: one record per BUILT building - {lot, typology, door: [x, z] (world cubes, the wall cell the
        /// forge cut the door through), normal: [nx, nz]} ("door" absent when the forge recorded none).
        std::shared_ptr<nlohmann::json> builtDoors;
        /// M5b-1a increment D: one record per front door the doorsteps unit handled on a MAP lot - {lot, typology,
        /// threshold (the forge's, world micro), map_threshold, read: [levels] (the standing level per approach cell
        /// up to the first paved one, as the unit read / planned them from the chunks), map: [levels] (the map
        /// lot's approach), agree}. Diagnostic; never hashed.
        std::shared_ptr<nlohmann::json> approaches;
        /// M5b-2: the terrace units' record - {parcels, slope_weight (the planner's lambda_s; 0 = the control),
        /// parcels_shorter (map lots whose parcel is smaller than the nominal toft), cells_lost, cut (voxels the
        /// terrace units removed, the resurfaced top cube of each changed column included), fill (voxels placed)}.
        /// Diagnostic; never hashed.
        std::shared_ptr<nlohmann::json> terrace;
        /// M0 (WorldForgeV2Plan §5 M0): the walkability gate's result, filled by the gate
        /// unit after every building, stoop, fence and sweep has landed:
        /// {routes[], walkable, blocked, skipped}. Empty object until the gate ran.
        std::shared_ptr<nlohmann::json> walkability;
        /// {"allow_unwalkable": true} in the params: a blocked gate is REPORTED but does
        /// not fail the build (default false: a blocked gate fails it — "walkability by
        /// construction"; the pinched town is a generator defect, never shipped).
        bool allowUnwalkable = false;

        bool ok() const { return error.is_null(); }
    };

    /// The gate's verdict as a pure function of its result (shared by the editor's
    /// build_settlement response, the WorldForge checkpoint and the post-gate units):
    ///   {"gate": "not_run" | "passed" | "blocked" | "unseated" | "doorless" | "empty" | "overridden",
    ///    "walkable": N, "blocked": N, "skipped": N, "doors": N, "built": N, "fails_build": bool}
    /// not_run  = the gate never produced a result (no world)
    /// passed   = 0 blocked routes, 0 unseated doors, at least one building built and a door recorded
    ///            for every built building
    /// blocked  = >0 blocked and allow_unwalkable is false  -> fails_build = true
    /// unseated = a front door whose endpoint does not seat (M0 row 2d)   -> fails_build = true
    /// doorless = fewer doors recorded than buildings built (M5a-1: the gate measured nothing for
    ///            them) -> fails_build
    /// empty    = 0 buildings built (every lot refused: a plan with no building is refused at plan
    ///            time) - the gate measured nothing at all (pm_chain327) -> fails_build
    /// overridden = any of the four and allow_unwalkable is true -> fails_build = false
    /// The verdict's NAME when several hold: blocked, then unseated, then doorless, then empty.
    static nlohmann::json gateOutcome(const nlohmann::json& walkability, bool allowUnwalkable);

    /// M5a-1: the goal box of a "door -> room" route - the room's INNER FLOOR AREA in world micro
    /// (inclusive): the room rect (world cubes) shrunk by one cube on each side where it is wider
    /// than two cubes, the whole rect otherwise, at `feetMicro` +/- 9. Pure; unit-pinned
    /// (SettlementBuildServiceTest.RoomGoalBoxIsTheInnerFloorArea) and checked against every route
    /// the gate records on the live-site rig.
    static std::pair<glm::ivec3, glm::ivec3> roomGoalBox(int rx, int rz, int rw, int rd, int feetMicro);

    /// M0 ("site prep reordered"): the plots whose building REFUSED (both the lot and its
    /// re-roll), as plot indices. `lotFailures` is Plan::lotFailures' array ({lot, ...});
    /// `lotToPlot[lot]` = the plot index that lot was assigned. Fences, yard props and door
    /// spurs skip these plots: a refused lot keeps only its cleared terrace. Pure.
    static std::set<int> failedPlots(const nlohmann::json& lotFailures,
                                     const std::vector<int>& lotToPlot);

    /// M0 row 2b ("site prep reordered" follow-up): where a building's DOOR actually is,
    /// from the forge's front-door marker. The marker sits 2 cells out from the door and is
    /// not always in front of it (regen #14: house_14's marker sat at the footprint's corner
    /// column while its door was 4 cells along the wall). `foot` = {x, z, w, d} world cubes;
    /// `seats(cx, cz)` = the agent seats at that cell at the door's threshold (null = unknown).
    /// Finds the opening along the marker's wall whose wall cell AND inside cell both seat,
    /// nearest the marker; falls back to the marker's column (`found` = false). `outside` is
    /// the first cell outside the door: where a spur starts and a stoop lands. Pure; the spur
    /// unit, the cluster path network and the walkability gate all use it, so they agree on
    /// the same door (the spur unit used the marker itself: M0 L4 town spurs 3 of 5 "too steep").
    struct DoorApproach {
        glm::ivec2 wall{0, 0};      ///< the wall cube the door is cut through (x, z)
        glm::ivec2 outside{0, 0};   ///< first cell outside it
        glm::ivec2 inside{0, 0};    ///< first cell inside it
        glm::ivec2 normal{0, 0};    ///< outward normal
        bool found = false;         ///< a seated opening was found (false = marker fallback)
    };
    static DoorApproach doorApproach(const glm::ivec3& marker, const glm::ivec4& foot,
                                     const std::function<bool(int, int)>& seats);
    /// M5b-1: the approach of a RECORDED door (the forge's LocationMarker::doorWall / doorNormal) - no
    /// inference from the marker's side, no seat scan; `found` is true.
    static DoorApproach doorApproachAt(const glm::ivec2& doorWall, const glm::ivec2& normal);

    /// M0 ("canopy margin"): the parcel-clearing margin in cubes = the widest crown half-width
    /// among the trees the site's biome can grow (template half-footprints), never below
    /// `floorCubes` (the shipped 4). The orphan-canopy sweep uses 2x this (a tree whose trunk
    /// falls inside the band leaves canopy up to one more crown radius beyond it). Pure.
    static int canopyMarginCubes(const std::vector<int>& crownHalfWidths, int floorCubes);

    /// Plan a settlement from build_settlement params. Planning (grounding gate, program
    /// resolution, layout, building assignment) runs INLINE and can fail fast; the heavy
    /// phases come back as `units` for the caller to drive. Deterministic in the params'
    /// seed. Does not touch the world until a unit is run.
    static Plan plan(const nlohmann::json& params, const Deps& deps);
};

} // namespace Core
} // namespace Phyxel
