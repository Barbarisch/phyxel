#pragma once

// ============================================================================
// WorldForge v2 M5a (docs/WorldForgeV2Plan.md §M5): the HEADLESS settlement planner. Given a
// site (tier + era program, size, seed), the meso heightfield and water through injected
// samplers, and the roads arriving at the site, it bakes the SettlementMap — a pure function
// of its inputs (no chunk, no world; the realizer runs it with the generator's columns, the
// tests with synthetic fields; SettlementMapTest pins that two samplers of the same field in a
// different evaluation order give the identical map).
//
// Cluster tiers (the hamlet): INTEREST-MAP GROWTH (Emilien 2012's forms; the parameters from
// the program data where grounded, REASONED where not - each labelled at its definition in
// SettlementMapPlanner.cpp): seat the lot of highest interest, connect it by a town-local path
// (the M4 cost model: slope aversion squared, water blocked, the reuse discount on cells already
// on a way), update the maps, repeat to the tier's building count. Street tiers (village, town,
// city): the main-street scenario as built (chooseStreetAxis + planMainStreetLayout /
// planCityLayout) emitted as the map, so every tier is realized from the map (D41) while the
// growth planner proper is proven on the hamlet first; M5b-e grow the street tiers.
// ============================================================================

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/PathPlanner.h"
#include "core/SettlementLayout.h"
#include "core/SettlementMap.h"
#include "core/SettlementProgram.h"
#include "core/SettlementWalkability.h"
#include "core/TraversalProbe.h"

namespace Phyxel {
namespace Core {

class RoomProgramRegistry;

struct SettlementMapInput {
    const SettlementTierPreset* tier = nullptr;   ///< the scenario: the tier's program data (required)
    const RoomProgramRegistry* rooms = nullptr;   ///< natural footprints by typology (null = an 8 x 6 stand-in, tests only)
    std::string era = "medieval";
    unsigned seed = 1;
    int W = 0, D = 0;                             ///< the site rect (cubes); local origin (0,0)
    int originX = 0, originY = 16, originZ = 0;   ///< the world min corner (recorded, not used by the planner)
    /// LOCAL (x,z) -> the surface height (cubes): the sheet column headless, the ground scan in a loaded world.
    std::function<int(int, int)> heightAt;
    /// LOCAL (x,z) -> standing or channel water (M0: unbuildable; a path never crosses it).
    std::function<bool(int, int)> waterAt;
    struct Entry { int x = 0, z = 0; int cls = 1; };
    std::vector<Entry> entries;                   ///< where the arriving roads meet the site rect (LOCAL), by road class
    /// D69 (c1) (pm_chain394.txt): LOCAL (x,z) -> the water there is a FORDABLE creek (the world road's ford rule:
    /// a channel that is not carved and shallower than WorldForgeParams::fordMaxDepthU). A WAY may cross such cells
    /// at a step cost; a lot never stands on them. Null = no water is forded (every way keeps out of all water).
    std::function<bool(int, int)> fordAt;
    /// O70 / D98 (pm_chain809.txt): a creek or river CHANNEL's column (settlement-local) - left out of the terrace model,
    /// as the build's terrace unit leaves it. Null = no channel field (a static world).
    std::function<bool(int, int)> channelAt;
    /// pm_chain812.txt: the NATURAL ground (no creek gully carved), settlement-local - the bench plan's second source of
    /// ford cells (a cell below it near a way, joined to a fordable creek cell). Null = none.
    std::function<int(int, int)> naturalAt;
    /// O38 (h) (pm_chain587.txt): LOCAL (x,z) -> how many CELLS of ramp a ford at that cell needs each side (D73: a
    /// ford is cut to grade; the build service gives the gully's depth over the ways' grade). Null or 0 = none. The
    /// market keeps off a ramp where another place is on offer.
    std::function<int(int, int)> fordRampCellsAt;
    int maxRelief = 6;                            ///< the buildable relief cap over a lot (cubes) - analyzeSite's rule
    AgentBox agent;                               ///< the walk corridor the paths are sized for
    /// M5d-1b (chain 253: the walled city sealed its arriving road): LOCAL (x,z) -> the WORLD road's class there
    /// (WorldForgePlan::roadAt; 0 = none; null = no world road known). The wall gates every run of its ring that
    /// stands on it. Must answer outside the site rect.
    std::function<int(int, int)> roadAt;
    float reuse = 0.5f;                           ///< the M4 reuse discount on cells already on a way (routeReuseFraction)
    int lotCap = 400;                             ///< the M5 stress cap: more lots than this are refused with the reason
    /// M5b-1a (D49): the style palette and the variety seed the realizer draws a building's style from
    /// (pickBuildingVariant by lot index) - the map lot PINS the draw. Empty = the lots carry no style.
    std::vector<std::string> styles;
    unsigned varietySeed = 1;
    /// M5b-1a (increment C): the ground floor's threshold above the pad's top cube, per style (micro;
    /// StructureRealizer::thresholdAbovePadMicro). A style not listed takes 12 (a 0.333 floor on a slab).
    std::map<std::string, int> thresholdAbovePad;
    /// M5b-1a (chain 156): the realizer TERRACES every parcel to the median of its rect (a 4-cube skirt) before it
    /// paves the ways - in terrain mode with a world. True = the planner applies the same rule to its ground, parcel
    /// by parcel in lot order, and grades the ways over the terraced ground. `heightAt` must then answer OUTSIDE the
    /// site rect too (the skirt and the ways' edges reach past it).
    bool terraceLots = false;
    bool wantWayGrade = false;   ///< M6-8c (pm_chain754.txt): also plan the ways' cube bench (SettlementMap::wayGrade) - the generator's bake asks
    /// M5b-1a (chain 161): LOCAL (x,z) -> the top solid cube of the column AS EMITTED (the generator's
    /// sampleSurface().surfaceY: the M4 road earthwork and the carve included) - the ground the realizer's terrace
    /// and ways units read from the chunks. `heightAt` is the NATURAL ground (no road, no carve): the site analysis
    /// and the growth read that; the terraces and the ways' grading read THIS (null = heightAt). Must answer
    /// outside the site rect.
    std::function<int(int, int)> gradeHeightAt;
    /// Stage 1 (GenerationEmitsASitesTerraces: 21 lots' grades differed from the map's terrace_y). LOCAL (x,z) -> the
    /// top cube the parcels' TERRACES are planned on: the generator's surface cube, one under it on a creek bed / shelf
    /// - the ground generation's terrace mask (WorldGenerator bakedSite) and the realizer's terrace unit
    /// (topCubeBeforeWaysAt) plan on. gradeHeightAt on the 1/8 m world is the highest cube any voxel column of the
    /// cell reaches - one over on a slope - so a lot's terrace_y planned on it was not the pad either of them builds.
    /// null = the ways' ground (gradeHeightAt, else heightAt).
    std::function<int(int, int)> terraceHeightAt;
    /// Rehearsal merge (the first village: 9 of 11 seats "DISAGREE", the map's way level up to 9 micro off the paving
    /// stamp's, door approaches imposed at the map's level 5 and 7 micro off the way beside them). LOCAL MICRO column
    /// (mx, mz) -> the first free micro row over the ground AS EMITTED, where the world's ground does not stand on
    /// whole cubes (the 1/8 m world: part-way up its top cell). The ways' grading reads THIS for every cell no terrace
    /// of the plan has changed (a terraced cell is whole cubes: its top face); null = "(the cell's top cube + 1) x 9",
    /// as before. It must be the ground the realizer's ways unit reads from the chunks, per micro column, and must
    /// answer outside the site rect.
    std::function<int(int, int)> groundMicroAt;
    /// Rehearsal merge (the first village, lots 1, 3, 8): the world the map is realized on is the 1/8 m voxel world -
    /// every level the map states (the ways' paving, a lot's way level, the cells of a door's approach) is stated as
    /// it WILL STAND there (statePavingAsBuiltOnVoxels, VoxFound::microFeetAsBuilt). Set with groundMicroAt.
    bool levelsStandOnVoxels = false;
    /// M5b-2 (D44 a, D50-D52 PROPOSED): every lot's PARCEL is conquered inside its rect - the front block (the
    /// frontage edge through the footprint's back row, the rect's full width) unconditionally, the back yard by a
    /// Dijkstra from it with step cost 1 + parcelSlopeWeight * g^2 (g the directional gradient over a 13-cube
    /// window along the step) and a fund of the back yard's depth + 0.5, then regularized to a depth profile per
    /// column. False = no parcel is written (the lot's rect: the control).
    bool parcels = true;
    /// M5c-2 (D56-D58 PROPOSED): a CROFT is planned behind every lot whose typology the tier's program names
    /// (SettlementTierPreset::croftTypologies). False = none (the control).
    bool crofts = true;
    /// lambda_s, REASONED (the design check of 2026-11-06): a step at the TooSteep gradient (relief 6 over 13 cubes,
    /// 0.46) costs twice a flat step: 1 / 0.46^2 = 4.7. 0 = the planner control: NO SLOPE shortening (the audit's
    /// F1: not "the rect on any ground" as first written - the conquest never takes a water cell at any weight;
    /// the growth seats no rect on water, so a rect holds none and the two coincide as built).
    float parcelSlopeWeight = 4.7f;
};

/// M5b-1a (sequencing amendment 1): the front door the FORGE will cut for a lot - the wall cell (in the footprint's
/// own frame: `footprint` may be settlement-local or world, the cell comes back in the same frame) and the outward
/// normal. The forge's floorplan is deterministic in (typology, footprint size, front, the seed derived from the
/// building's WORLD min corner - StructureForge::stageFloorplan); this runs the same autofill with the same seed and
/// takes the exterior door on the front wall (any exterior door when none is there - `onFront` false).
/// `orientation` as MapLot's (0 = +Z, 1 = +X, 2 = -Z, 3 = -X). found = false: no room program for the typology,
/// or the autofill gave no exterior door. Pinned against the forge's recorded door by
/// SettlementMapLiveSiteTest.TheMapsDoorIsTheForgesDoorOnEveryPlannedLot.
struct LotDoor {
    bool found = false, onFront = false;
    glm::ivec2 wall{0, 0}, normal{0, 0};
};
LotDoor predictLotDoor(const RoomProgramRegistry* rooms, const std::string& typology, const Rect& footprint, int orientation,
                       int worldX, int worldZ, const std::string& era = "");

/// Bake the map. Never throws; a refused site carries `refusal` and whatever was planned before it.
SettlementMap planSettlementMap(const SettlementMapInput& in);

/// The tiers AS BUILT before the growth - the cluster tier before M5a (selectBuildablePlots on the flattest
/// 12 x 12 windows, the natural footprint centred, facing +Z, NO ways - the paths were an MST of the realized
/// doors, planned after the build) and, since M5b-1, the street tiers' main-street scenario (chooseStreetAxis +
/// planMainStreetLayout / planCityLayout emitted as the map): the CONTROLS SettlementMapTest measures the
/// growth planner against (EveryLotTouchesAWay, CityAxesFollowTerrain).
SettlementMap planSettlementMapAsBuilt(const SettlementMapInput& in);

/// L3 on the MAP before any voxel: the lots' footprints stand as solid blocks on flat ground
/// (`wallHeightCubes` tall), everything else is free, and the existing walkability gate
/// (checkRoutes, the TraversalProbe) walks from every lot's door-approach cell to the entry
/// node. Connectivity through the map's free space, not slopes (the terrain is flattened in
/// the stand-in; the post-voxel gate measures the realized ground).
WalkabilityReport mapWalkabilityStandIn(const SettlementMap& map, const AgentBox& box, int wallHeightCubes = 4);

/// The realizer's projection of the map onto the layout structs the build units consume:
/// lots -> plots (+ assigned plots with footprint, typology, street side, setback), axis-aligned
/// ways with a paved width -> street rects, the market area -> the square.
struct MapProjection {
    SettlementLayout layout;
    MainStreetLayout msl;
    bool mainStreet = false;   ///< true when the map carries a primary way (the street tiers)
    int primaryWay = -1;       ///< M5b-1: the primary way's id (msl.mainStreet is its bounding box)
    glm::ivec2 wellCell{0, 0}; ///< M5b-1: the village well's cell - the primary's middle node's verge (settlement-local)
    bool hasWell = false;
};
MapProjection projectMap(const SettlementMap& map);

/// The realizer's path network from the map's ways (cluster tiers): a graded terrain path per
/// consecutive node pair of every way (world cube cells in `wayCells`), plus a spur from each
/// REALIZED door anchor to the nearest way node. Replaces the door-to-door MST of the hamlet as
/// built, so what is paved is the map.
SettlementPaths pathsForMapWays(const std::vector<std::vector<glm::ivec2>>& wayCells, const std::vector<DoorAnchor>& doors,
                                const std::function<int(int, int)>& groundMicroAt, const AgentBox& box);

/// Testing hook: the town-local connection's slope aversion (the M4 cost model's 15); a negative value restores it.
/// SettlementMapTest.WaysAvoidTheSteepBand sets 0 as its control - the ways then climb the bench.
void setPathSlopeAversionForTesting(float aversion);

/// The door-approach cell of a lot (settlement-local cubes): one cube outside the footprint's
/// front wall at its centre, on the side the lot faces.
glm::ivec2 lotDoorApproach(const MapLot& lot);

}  // namespace Core
}  // namespace Phyxel
