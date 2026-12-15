#include "core/SettlementBuildService.h"
#include "core/Uuid.h"
#include "core/SettlementMapPlanner.h"
#include "core/voxfound/Collides.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <sstream>
#include <functional>
#include "utils/CoordinateUtils.h"
#include <cmath>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/ChunkManager.h"
#include "core/DamageSystem.h"
#include "core/DimensionCanon.h"
#include "core/FenceBuilder.h"
#include "core/SettlementWalkability.h"
#include "core/TraversalProbe.h"
#include "core/NavGraph.h"   // O39: the gate also asks the graph the residents path on
#include "core/FloraSweep.h"
#include "core/TowerForge.h"
#include "core/FurnitureCatalog.h"
#include "core/LocationRegistry.h"
#include "core/NPCManager.h"
#include "core/ObjectTemplateManager.h"
#include "core/PathPlanner.h"
#include "core/PlacedObjectManager.h"
#include "core/ResidentPlanner.h"
#include "core/RoomProgram.h"
#include "core/RoomLayout.h"
#include "core/SettlementLayout.h"
#include "core/SettlementProgram.h"
#include "core/SiteAnalysis.h"
#include "core/StreetPaver.h"
#include "core/StructureBuildService.h"
#include "core/StructureGenerator.h"
#include "core/StructureRealizer.h"   // thresholdAbovePadMicro (M5b-1a)
#include "core/StyleProfile.h"
#include "scene/behaviors/ScheduledBehavior.h"
#include "utils/Logger.h"
#include "core/voxfound/WorldReads.h"   // rehearsal merge: residency (hasChunk) for the ported scans
#include "core/voxfound/StorageLab.h"   // rehearsal merge: kVoxelsPerM, the terrain function's top voxel (the map's ground)
#include "core/voxfound/MicroVoxelRelation.h"   // rehearsal merge: the ONE statement of micro cells on world voxels

namespace Phyxel {
namespace Core {

// Rehearsal merge (worldforge-v2 on main). The column's top cell, scanned DOWN from oy + 96 over at most 200 cells.
//   raw (floraBlind = false): the topmost cell holding any solid voxel.
//   floraBlind: the topmost cell holding a solid voxel that is NOT tree matter (Log* / Leaf*), read through the
//     material hook (ChunkManager::voxFoundCubeMaterial(cell, ignoreTree)). A cell that is ground with a bole standing
//     in it counts (the old Chunk store skipped it as "cubeless" - there the ground under a tree read one cube low).
//     A cell need NOT be a whole cube: on the 1/8 m world the ground stands part-way up its top cube.
//   Without the material hook floraBlind cannot tell ground from tree and keeps main's behaviour: `oy`.
int settlementTopScan(ChunkManager* cm, int oy, int wx, int wz, bool floraBlind) {
    if (!cm) return oy;
    const int top = oy + 96;
    const bool canName = cm->hasVoxFoundMaterialAt();
    for (int wy = top; wy >= 0 && wy >= top - 200; --wy) {
        const glm::ivec3 cell(wx, wy, wz);
        if (!cm->hasVoxelAt(cell)) continue;
        if (!floraBlind) return wy;
        if (!canName) continue;   // main's stub: no material read, no flora-blind ground
        if (!cm->voxFoundCubeMaterial(cell, /*ignoreTree=*/true).empty()) return wy;
    }
    return oy;
}

// Rehearsal merge (the eave defect, run r5). The SAME read, started at a stated cell instead of the sky: the column's
// top cell scanning DOWN from capCubeY (inclusive) to the floor settlementTopScan stops at. A caller that knows the
// level it is working at (a paving column: its surface + one walker height) passes that, so what stands ABOVE it - an
// eave over a door, a canopy - is never read as the ground. Nothing at or under the cap = `oy`, as above.
int settlementTopScanBelow(ChunkManager* cm, int oy, int wx, int wz, bool floraBlind, int capCubeY) {
    if (!cm) return oy;
    const int skyTop = oy + 96;
    const int top = std::min(skyTop, capCubeY);
    const bool canName = cm->hasVoxFoundMaterialAt();
    for (int wy = top; wy >= 0 && wy >= skyTop - 200; --wy) {
        const glm::ivec3 cell(wx, wy, wz);
        if (!cm->hasVoxelAt(cell)) continue;
        if (!floraBlind) return wy;
        if (!canName) continue;
        if (!cm->voxFoundCubeMaterial(cell, /*ignoreTree=*/true).empty()) return wy;
    }
    return oy;
}

// Rehearsal merge (run r6: a door spur stood ONE ROW of paving at 342 ninths over AIR, over ground whose top solid
// cell is 339 - the cube-granular read above answers "(top cell + 1) * 9", the top FACE of a cell the ground only
// part-fills). THE MICRO-COLUMN GROUND READ: for the micro column (mx, mz) - 1/9 m cells, the unit every caller here
// already works in - the micro Y of the TOP SOLID, NON-TREE cell, scanning DOWN from capMicroY (inclusive) to
// floorMicroY (inclusive); INT_MIN when there is none.
//   solid     = ChunkManager::occupiedMicro at that cell (the world is asked at a point - the read the walkability
//               gate's walker and its topBelow / seatFeet use; nothing about the world's own voxel size is assumed here).
//   non-tree  = the material of the voxel that answered is not Log* / Leaf* (the material hook). Without the hook
//               tree matter cannot be told from ground and every solid cell counts.
//   the cap   = the caller's statement of the level it works at (a paving column: its surface + one walker height),
//               so what stands above it - an eave over a door, a canopy - is never read as the ground. A result EQUAL
//               to capMicroY means the ground stands at or above the cap (the scan began inside it).
// The first free row over the ground - what the paving code calls "groundMicro" - is this + 1.
// Cost: one occupancy read per cell scanned and one material read per solid cell met. First wired for a few hundred
// columns (the door spurs, run r7). Run r8 (c): the WAYS' paving reads it too, per column of the ways - there the cap
// is the row just under the cube-granular ground's top face (the sky-side bound the cube scan already found), so a
// read scans only the part-filled top cell (at most a cell's rows where the ground is found in it); measured and logged.
// The two grids these reads cross, NAMED (rehearsal merge, the village): the settlement works in micro cells -
// kMicroPerCell to the side of a cube cell - and the world's own voxels are VoxFound::kVoxelsPerM to the same side.
constexpr int kMicroPerCell = VoxFound::kMicroPerMetre;
static_assert(VoxFound::kVoxelsPerMetre == VoxFound::kVoxelsPerM, "MicroVoxelRelation.h states the store's own grid");
// The world voxel under the CENTRE of micro cell m (WorldReads::occupiedMicro's stated sampling) and its inverse for
// a column's top: stated ONCE, in core/voxfound/MicroVoxelRelation.h (they were defined here until the village pass).
using VoxFound::voxelUnderMicroCentre;
using VoxFound::topMicroUnderVoxelTop;

static int groundTopMicroBelow(const ChunkManager* cm, int mx, int mz, int capMicroY, int floorMicroY) {
    if (!cm) return INT_MIN;
    const bool canName = cm->hasVoxFoundMaterialAt();
    // the voxel occupiedMicro samples for a micro cell (WorldReads::occupiedMicro's stated rule: the one under the
    // cell's centre) - needed only to NAME what answered; the same expression the doorsteps' clearGroundAbove uses
    const auto underCentre = [](int m) { return voxelUnderMicroCentre(m); };
    for (int my = capMicroY; my >= floorMicroY; --my) {
        if (!cm->occupiedMicro(glm::ivec3(mx, my, mz))) continue;
        if (!canName) return my;
        const std::string m = cm->voxFoundMaterialAt(glm::ivec3(underCentre(mx), underCentre(my), underCentre(mz)));
        if (Core::VoxFound::isTreeMatter(m)) continue;   // tree matter is not the ground (merge with main: §3.10, by category)
        return my;
    }
    return INT_MIN;
}

// M0 row 2b: "the agent seats at cell (cx, cz) near micro height `hint`" - the walkability
// gate's seatFeet, shared with the door-spur unit and the cluster path network so all three
// find the SAME door (SettlementBuildService::doorApproach). Lowest feet level at/above the
// column's top (scanned from hint+8 down 40 micro) where the whole box fits and is supported.
static bool settlementSeatsAt(ChunkManager* cm, const Core::AgentBox& box, int cx, int cz,
                              int hintMicroY) {
    if (!cm) return false;
    const std::function<bool(int, int, int)> occ = [cm](int x, int y, int z) {
        return cm->occupiedMicro(glm::ivec3(x, y, z));
    };
    const int mx = cx * 9 + 4, mz = cz * 9 + 4;
    int top = INT_MIN;
    for (int my = hintMicroY + 8; my > hintMicroY - 31; --my)
        if (occ(mx, my, mz)) { top = my; break; }
    if (top == INT_MIN) return false;
    Core::TraversalProbe probe(occ, box);
    for (int y = top + 1; y <= top + 10; ++y)
        if (probe.fits(mx, y, mz) && probe.supported(mx, y, mz)) return true;
    return false;
}

static SettlementBuildService::DoorApproach settlementDoorApproach(
    ChunkManager* cm, const Core::AgentBox& box, const glm::ivec3& marker, const glm::ivec4& foot,
    int thresholdMicro) {
    std::function<bool(int, int)> seats;
    if (cm && thresholdMicro >= 0)
        seats = [cm, box, thresholdMicro](int cx, int cz) {
            return settlementSeatsAt(cm, box, cx, cz, thresholdMicro);
        };
    return SettlementBuildService::doorApproach(marker, foot, seats);
}

// ── M0 (docs/WorldForgeV2Plan.md §5 M0, "site prep reordered") ──────────────────────
// The paving APPLIER, lifted verbatim out of the street unit so the door-spur unit (which
// runs AFTER the buildings, from the realized doors) stamps exactly like the streets:
// cut cubes removed, corridor band-cleared resolution-complete, [startRow..surface] micros
// placed in one bulk call, grass under paving converted to Dirt, the stamp recorded for the
// late sweep. Appends to pavedCols / roadBand / stamp.
struct PavingSide { int x, z, ground; std::string mat; };   // D73: a non-paved micro column of a cell holding a paved one
struct PavingApply {
    long placedMicros = 0, grassConverted = 0, cutCubes = 0, cutSideRestored = 0, sideOverGround = 0;
    int  bandCleared = 0;
    double stampMs = 0.0;
};
template <class GroundMicro, class GroundTop, class Fl9, class Emit>
static PavingApply applyPavingPlan(ChunkManager* chunkManager, const Core::PavingPlan& pave,
                                   const GroundMicro& groundMicro, const GroundTop& groundTopAt,
                                   const Fl9& fl9, const Emit& emitMicro,
                                   std::set<std::pair<int, int>>& pavedCols,
                                   std::vector<glm::ivec3>& roadBand, std::vector<glm::ivec4>& stamp,
                                   const std::string& paveMat, std::vector<PavingSide>* sidesOut = nullptr,
                                   bool buildingBlind = false, int cappedScanOy = 0,
                                   bool microGround = false, long* microReadsOut = nullptr) {
    const auto t0 = std::chrono::steady_clock::now();
    long microReads = 0;   // run r8 (c): micro-column ground reads made by this call (the measure)
    // BUILDING-BLIND reads (rehearsal run r5: the door-spur paving stood a curtain of ROOF material outside each croft
    // door - the sky-down ground read found the eave). With buildingBlind (the paving laid AFTER the buildings: the
    // door spurs) every ground read of this function, in a cell that holds a paved column, starts at the cell holding
    // [that cell's highest paving surface + one walker height (kAgentHeightMicro)] and scans down; the band clear and
    // the cut stop at that same cell. Without it (the ways and streets, laid before any building) nothing changes.
    // The read is still CUBE-granular: an eave whose lowest voxel lies in the cap cell itself is still read.
    const auto fl9g = [](int v) { return v >= 0 ? v / 9 : -((-v + 8) / 9); };
    std::map<std::pair<int, int>, int> capCube;   // cell (x, z) -> the cap cell (y)
    std::map<std::pair<int, int>, int> capMicro;  // cell (x, z) -> the cap in micro Y (run r7: the micro-column ground read)
    if (buildingBlind)
        for (const auto& c : pave.columns) {
            const int cap = fl9g(c.surface + kAgentHeightMicro);
            auto [it, fresh] = capCube.emplace(std::make_pair(fl9g(c.x), fl9g(c.z)), cap);
            if (!fresh) it->second = std::max(it->second, cap);
            auto [im, freshM] = capMicro.emplace(std::make_pair(fl9g(c.x), fl9g(c.z)), c.surface + kAgentHeightMicro);
            if (!freshM) im->second = std::max(im->second, c.surface + kAgentHeightMicro);
        }
    const int microScanFloor = std::max(0, cappedScanOy + 96 - 200) * 9;   // the floor settlementTopScanBelow stops at, in micro
    const auto cappedTop = [&](int cbx, int cbz, bool floraBlind, int& out) {   // false: not a capped cell
        const auto it = capCube.find({cbx, cbz});
        if (it == capCube.end()) return false;
        out = settlementTopScanBelow(chunkManager, cappedScanOy, cbx, cbz, floraBlind, it->second);
        return true;
    };
    const auto groundTopAtB = [&](int cbx, int cbz) {   // raw (what occupies the column), as groundTopAt
        int t = 0;
        return cappedTop(cbx, cbz, /*floraBlind=*/false, t) ? t : groundTopAt(cbx, cbz);
    };
    const auto groundCellB = [&](int cbx, int cbz) {    // flora-blind (the ground), the cell groundMicro reads
        int t = 0;
        return cappedTop(cbx, cbz, /*floraBlind=*/true, t) ? t : groundMicro(cbx * 9 + 4, cbz * 9 + 4) / 9 - 1;
    };
    // the CUBE-granular ground ("(top cell + 1) * 9": the top face of the highest cell holding any ground). Kept for
    // pass E alone (the grass conversion looks for a whole cube cell under the paving - a cube question).
    const auto groundMicroCubeB = [&](int mx, int mz) {
        int t = 0;
        return cappedTop(fl9g(mx), fl9g(mz), /*floraBlind=*/true, t) ? (t + 1) * 9 : groundMicro(mx, mz);
    };
    // Run r7 (the r6 defect: one row of paving at 342 over air over ground at 339; a side column "put back" to 342 in
    // front of a door whose ground stood at 339). Building-blind, a column's ground - the first free row over it - is
    // read PER MICRO COLUMN from occupancy (groundTopMicroBelow, capped at the cell's highest paving surface + one
    // walker height), not from the top face of the cell that holds it: the stamp starts at the real ground (no air
    // under a paved surface) and a side column is put back to the height it really had. Ground at or above the cap
    // reads as cap + 1. Nothing solid under the cap: the cube-granular capped read, as before. Not building-blind
    // (the ways, laid before any building): groundMicro, unless microGround.
    // Run r8 (c), microGround (the WAYS: laid BEFORE any building, so no eave to be blind to): the same micro-column
    // read, its cap the row just under the cube-granular ground's top face - the sky-side bound the cube scan has
    // already found (flora-blind), so the read only finds how far up its top cell the ground really stands. The band
    // clear, the cut and the tree clearing above are untouched (they read groundTopAt, the raw cube scan). r7's
    // slices: one Dirt row at 342 over air at 340-341 over ground at 339 under a way.
    const auto groundMicroB = [&](int mx, int mz) {
        const auto im = capMicro.find({fl9g(mx), fl9g(mz)});
        if (im == capMicro.end()) {
            const int g = groundMicroCubeB(mx, mz);
            if (!microGround) return g;
            ++microReads;
            const int t = groundTopMicroBelow(chunkManager, mx, mz, g - 1, microScanFloor);
            return t != INT_MIN ? t + 1 : g;
        }
        ++microReads;
        const int t = groundTopMicroBelow(chunkManager, mx, mz, im->second, microScanFloor);
        return t != INT_MIN ? t + 1 : groundMicroCubeB(mx, mz);
    };
    // Pass A (read): stamp-start row per column against the ORIGINAL terrain.
    std::vector<int> startRow(pave.columns.size());
    for (size_t i = 0; i < pave.columns.size(); ++i) {
        const auto& c = pave.columns[i];
        startRow[i] = c.cut ? (c.surface / 9) * 9 : groundMicroB(c.x, c.z);
    }
    // Pass B: remove the terrain cubes whose top face exceeds a cut column's surface,
    // AND clear the road corridor RESOLUTION-COMPLETE. The old fell was cube-only
    // (getCubeAt + Log*/Leaf*) but forge flora is multi-res: it left sub/micro
    // branch litter hovering over the road — collision-solid yet cube-scan
    // invisible (measured: a road pinch at x98-101 that NPCs treadmilled on
    // across three sessions). clearCellsBulk wipes every resolution in the full
    // headroom band above the road surface; only terrain + flora exist at
    // street time, so no material filter is needed.
    std::set<std::tuple<int, int, int>> cutCubes;
    std::set<std::pair<int, int>> clearedCols;
    // PORTED (voxfound), UNVERIFIED: the band's cells as world cubes (were per-Chunk local cells for
    // Chunk::clearCellsBulk); cleared below by main's whole-cube removal. HAZARD to measure: on the 1/8 m world the
    // ground can stand PART-WAY up the band's lowest cell (y0 = the cell holding the paving surface); the whole-cell
    // clear takes that ground too. This function's own later passes are what put it back - the D73 side columns
    // (read before the clear) and pass C (the stamp reaches down to the ground found after it) - in MICRO placements,
    // not in the ground's own voxels. kPavingBandClearOnTheSwitchedWorld = false gives main's behaviour (no clear).
    constexpr bool kPavingBandClearOnTheSwitchedWorld = true;
    std::vector<glm::ivec3> bandCells;
    for (const auto& c : pave.columns) {
        const int cbx = fl9(c.x), cbz = fl9(c.z);
        if (c.cut) {
            const int top = groundTopAtB(cbx, cbz);
            for (int y = c.surface / 9; y <= top; ++y) cutCubes.insert({cbx, y, cbz});
        }
        if (clearedCols.insert({cbx, cbz}).second) {
            const int y0 = c.surface / 9;
            // building-blind: the clear stops at the cap cell (paving top + walker height), never at a scanned
            // "ground" and never 7 cells up - an eave over the spur survives
            const auto capIt = capCube.find({cbx, cbz});
            const int y1 = capIt != capCube.end() ? capIt->second : std::max(groundTopAt(cbx, cbz), y0 + 7);
            for (int y = y0; y <= y1; ++y) {
                const glm::ivec3 wp(cbx, y, cbz);
                bandCells.push_back(wp);
            }
            // Walkable headroom band (3 cells over the paving) for the late
            // street sweep — NOT taller: an eave can legitimately overhang a
            // door spur at y0+3 and must survive the sweep.
            for (int y = y0; y <= y0 + 2; ++y)
                roadBand.push_back(glm::ivec3(cbx, y, cbz));
        }
    }
    // D73 (pm_chain567.txt, chains 572 / 573): the band clear and the cut below remove whole CUBES of every cell that
    // holds a paved column, and only the way's own columns are paved back - the cell's other columns stayed a cube or
    // two low, a pit beside the way's rim (18 micro beside a ford's ramp). Read HERE, before either, the ground of
    // every column of such a cell that is not a paved column, and the top cube's material; after the clear and the
    // cut those columns are put back to the ground they had.
    std::vector<PavingSide> sideCols;
    long sideOverGround = 0;   // (the audit of D73) restored higher than the cube terrain with no earlier record: something stood there
    {
        std::map<std::pair<int, int>, int> earlier;   // a height this build recorded for the column in an earlier pass
        if (sidesOut) for (const auto& e : *sidesOut) earlier.emplace(std::make_pair(e.x, e.z), e.ground);
        std::set<std::pair<int, int>> paved;
        for (const auto& c : pave.columns) paved.insert({c.x, c.z});
        // Rehearsal merge (the first village, run 4: the blacksmith's approach - two micro columns, x index 4 and 5 of
        // the cell, standing 10 or more micro over the spur's band on the row where the way's edge begins; the
        // residents' graph held no crossing out of that cell; the read-back of run 1 showed spur columns planned at
        // 886 standing at 890 in SnowGrass). Where the world's own grid is coarser than the micro columns, two of
        // them answer from ONE world voxel column (kMicroPerCell columns on VoxFound::kVoxelsPerM voxels: the cell's
        // centre column and the one after it). A side column that shares its voxel column with a column THIS plan
        // paves is not a side: putting it back to the ground it had writes the bank into the paved column's voxels.
        // It is left out - not put back, not recorded for the later passes - and the paving owns the voxel column.
        // Only on a world that IS that grid (the switched world's reads); elsewhere every micro column is its own.
        std::set<std::pair<int, int>> pavedVoxelCols;
        const bool sharedGrid = chunkManager->voxFoundReads() != nullptr;
        if (sharedGrid) for (const auto& c : pave.columns) pavedVoxelCols.insert({voxelUnderMicroCentre(c.x), voxelUnderMicroCentre(c.z)});
        long sideSharedWithPaved = 0;
        for (const auto& [cbx, cbz] : clearedCols) {
            std::string mat = "Dirt";
            // PORTED (voxfound): the top ground cell's material by the chunk manager's cube rule (topmost voxel layer's
            // majority, tree matter read as air); the cell need not be a whole cube here. "" (no hook / no ground) = Dirt.
            if (std::string top = chunkManager->voxFoundCubeMaterial(glm::ivec3(cbx, buildingBlind ? groundCellB(cbx, cbz) : groundTopAt(cbx, cbz), cbz), /*ignoreTree=*/true); !top.empty()) mat = std::move(top);
            for (int dz = 0; dz < 9; ++dz) for (int dx = 0; dx < 9; ++dx) {
                const int mx = cbx * 9 + dx, mz = cbz * 9 + dz;
                if (paved.count({mx, mz})) continue;
                if (sharedGrid && pavedVoxelCols.count({voxelUnderMicroCentre(mx), voxelUnderMicroCentre(mz)})) { ++sideSharedWithPaved; continue; }
                // per micro column: the cube terrain's top, then any micro standing on it (a side an earlier pass put back)
                // the column's ground: the cube terrain's top, or the height THIS BUILD recorded for it in an earlier pass (a
                // side it put back) - never what merely stands on it (chain 581: 13 columns of the creek city were rebuilt
                // as ground up to the top of a trunk's base or litter).
                const int cubeG = groundMicroB(mx, mz);
                const auto e = earlier.find({mx, mz});
                const int g = e != earlier.end() ? std::max(cubeG, e->second) : cubeG;
                if (g > cubeG && e == earlier.end()) ++sideOverGround;   // cannot happen now; the record says so
                sideCols.push_back({mx, mz, g, mat});
            }
        }
        if (sideSharedWithPaved > 0)
            LOG_INFO_FMT("Settlement", "paving: " << sideSharedWithPaved << " side column(s) share their world voxel column with a paved column of this plan - not put back as ground (of "
                         << sideCols.size() + static_cast<size_t>(sideSharedWithPaved) << " side columns over " << clearedCols.size() << " cells)");
    }
    int bandCleared = 0;
    if (kPavingBandClearOnTheSwitchedWorld && chunkManager->voxFoundWrite() && !bandCells.empty()) {
        // clearCellsBulk returned the cells that held something: counted here before the clear, the same meaning
        std::vector<glm::ivec3> held;
        for (const auto& wp : bandCells) if (chunkManager->hasVoxelAt(wp)) held.push_back(wp);
        bandCleared = static_cast<int>(held.size());
        if (!held.empty()) Core::StructureGenerator::removeVoxels(chunkManager, held);
    }
    if (!cutCubes.empty()) {
        std::vector<glm::ivec3> cuts;
        cuts.reserve(cutCubes.size());
        for (const auto& t : cutCubes)
            cuts.push_back({std::get<0>(t), std::get<1>(t), std::get<2>(t)});
        Core::StructureGenerator::removeVoxels(chunkManager, cuts);
    }
    long cutSideRestored = 0;
    if (!sideCols.empty()) {
        Core::StructureResult sideBatch;
        for (const auto& sc : sideCols) {
            const int now = groundMicroB(sc.x, sc.z);
            if (now >= sc.ground) continue;
            ++cutSideRestored;
            for (int my = now; my < sc.ground; ++my) emitMicro(sideBatch, sc.x, my, sc.z, sc.mat);
        }
        if (!sideBatch.voxels.empty()) Core::StructureGenerator::place(chunkManager, sideBatch);
    }
    if (sidesOut) sidesOut->insert(sidesOut->end(), sideCols.begin(), sideCols.end());   // the late sweep puts them back again
    // Pass C (read, post-removal, pre-stamp): a removed cube may sit under a NEIGHBOUR
    // column's paving (same cube column, different micro surface) — extend that column's
    // stamp down to the new ground so no paving edge floats over a void.
    for (size_t i = 0; i < pave.columns.size(); ++i)
        startRow[i] = std::min(startRow[i], groundMicroB(pave.columns[i].x, pave.columns[i].z));
    // Pass D (write): BATCH every column [startRow .. surface] and place in one bulk call.
    Core::StructureResult paveBatch;
    stamp.reserve(pave.columns.size());
    for (size_t i = 0; i < pave.columns.size(); ++i) {
        const auto& c = pave.columns[i];
        pavedCols.insert({fl9(c.x), fl9(c.z)});
        stamp.push_back(glm::ivec4(c.x, startRow[i], c.z, c.surface));
        for (int my = startRow[i]; my <= c.surface; ++my)
            emitMicro(paveBatch, c.x, my, c.z, paveMat);
    }
    const long placedMicros =
        Core::StructureGenerator::place(chunkManager, paveBatch).placed;
    // Pass E (KI-5e): a road KILLS the grass under it. Thin paving micros don't
    // suppress the ground cube's exposed-top blade layer, so grass sprouted
    // through the gravel. Convert the ground cube under every paved column to
    // Dirt — the same rule building pads already apply (V10 grass_under_house).
    long grassConverted = 0;
    {
        auto isGrassMat = [](const std::string& m) {
            return m == "Grass" || m == "GrassForest" || m == "GrassSavanna" ||
                   m == "SnowGrass";
        };
        std::vector<glm::ivec3> gcut;
        Core::StructureResult gfill;
        for (const auto& [cbx, cbz] : pavedCols) {
            const int gy = groundMicroCubeB(cbx * 9 + 4, cbz * 9 + 4) / 9 - 1;   // (unchanged: the cube-granular read)
            const glm::ivec3 gp(cbx, gy, cbz);
            // PORTED (voxfound): "a cube stands here" is a WHOLE solid cell (typeAt == CUBE), its material by the cube
            // rule. UNVERIFIED on the new world: where the ground stands part-way up its top cell the grass is in
            // that partial cell, which this (cell below the ground's micro top) does not look at - it may convert nothing.
            if (chunkManager->getVoxelTypeAt(gp) == VoxelLocation::CUBE)
                if (isGrassMat(chunkManager->voxFoundCubeMaterial(gp))) {
                    gcut.push_back(gp);
                    Core::VoxelPlacement vp;
                    vp.position = gp;
                    vp.material = "Dirt";
                    vp.level = Core::VoxelLevel::Cube;
                    gfill.voxels.push_back(vp);
                }
        }
        if (!gcut.empty()) {
            Core::StructureGenerator::removeVoxels(chunkManager, gcut);
            Core::StructureGenerator::place(chunkManager, gfill);
        }
        grassConverted = static_cast<long>(gcut.size());
    }
    const double stampMs = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - t0).count();
    PavingApply r;
    r.placedMicros = placedMicros;
    r.grassConverted = grassConverted;
    r.cutCubes = static_cast<long>(cutCubes.size());
    r.cutSideRestored = cutSideRestored;
    r.sideOverGround = sideOverGround;
    r.bandCleared = bandCleared;
    r.stampMs = stampMs;
    if (microReadsOut) *microReadsOut = microReads;
    return r;
}

SettlementBuildService::Plan SettlementBuildService::plan(const nlohmann::json& params,
                                                          const Deps& deps) {
    Plan res;
    res.paths       = std::make_shared<nlohmann::json>(nlohmann::json::object());
    res.yardProps   = std::make_shared<nlohmann::json>(nlohmann::json::object());
    res.lotFailures = std::make_shared<nlohmann::json>(nlohmann::json::array());
    res.seats       = std::make_shared<nlohmann::json>(nlohmann::json::array());
    res.builtDoors  = std::make_shared<nlohmann::json>(nlohmann::json::array());
    res.approaches  = std::make_shared<nlohmann::json>(nlohmann::json::array());
    res.terrace     = std::make_shared<nlohmann::json>(nlohmann::json::object());
    res.residents = std::make_shared<nlohmann::json>(nlohmann::json::object());
    res.walkability = std::make_shared<nlohmann::json>(nlohmann::json::object());

    // Bound ONCE and captured BY VALUE into the work units, which outlive this frame.
    // Deliberately named to match the fields they replace so the relocated body reads
    // identically to the handler it came from (the move stays reviewable as a move).
    ChunkManager* const chunkManager                 = deps.chunkManager;
    PlacedObjectManager* const placedObjectManager   = deps.placedObjects;
    ObjectTemplateManager* const objectTemplateManager = deps.templates;
    LocationRegistry* const locationRegistry         = deps.locations;
    NPCManager* const npcManager                     = deps.npcs;
    const auto pushUndo                              = deps.pushUndo;
    const auto addPointLight                         = deps.addPointLight;   // M5
    const auto keepClear                             = deps.keepClear;       // designer anchors
    ItemPropManager* const itemPropManager           = deps.itemProps;       // M3c signs/tableware
    const auto canvasSink                            = deps.canvasSink;      // F7.12: the switched world

        const auto& p = params;
        const int W = p.value("width", 52), D = p.value("depth", 36);
        const int cols = p.value("cols", 2), rows = p.value("rows", 2);
        const int streetWidth = p.value("street_width", 4);
        const int setback = p.value("setback", 2);
        const int minBuilding = p.value("min_building", 8);
        const std::string typology = p.value("typology", std::string("hall_house"));
        const std::string style = p.value("style", std::string("timber_cottage"));
        const bool seatFlat = p.value("seat_flat", false);  // debug: force base-Y seating (red baseline)
        // Optional mixed typologies: cycle a list per plot (deterministic) so a settlement is a varied
        // village, not N identical houses. Empty -> the single `typology` everywhere.
        std::vector<std::string> mix;
        if (p.contains("typologies") && p["typologies"].is_array())
            for (const auto& t : p["typologies"]) if (t.is_string()) mix.push_back(t.get<std::string>());
        // Default to a VARIED typology palette (like styles below) so a settlement varies by default;
        // a caller wanting one typology passes typologies:["croft"]. (typology param seeds it if given.)
        if (mix.empty()) mix = (typology == "hall_house") ? std::vector<std::string>{"croft", "longhouse", "hall_house"}
                                                          : std::vector<std::string>{typology};
        // Style palette for per-building variation (material + roof form). Default = the three shipped
        // styles so a village mixes timber/stone, thatch/wood/stone roofs, gable/flat.
        std::vector<std::string> styles;
        if (p.contains("styles") && p["styles"].is_array())
            for (const auto& s : p["styles"]) if (s.is_string()) styles.push_back(s.get<std::string>());
        if (styles.empty()) styles = {style, "stone_manor", "stone_keep"};
        const unsigned varietySeed = static_cast<unsigned>(p.value("variety_seed", 1));
        int ox = 0, oy = 16, oz = 0;
        if (p.contains("position")) {
            ox = p["position"].value("x", 0); oy = p["position"].value("y", 16); oz = p["position"].value("z", 0);
        }

        // GROUNDING GATE (settlement-level, fail fast): the whole site must have terrain —
        // streets/terraces/fences stamp across the full rect, so a partially generated
        // world silently produced floating gravel ribbons + buildings in the void.
        // Refuse by default; {"allow_ungrounded": true} overrides (and is forwarded to
        // the per-building builds so they don't re-refuse).
        const bool allowUngrounded = p.value("allow_ungrounded", false);
        // M0 (WorldForgeV2Plan §5 M0): a blocked walkability gate FAILS the build unless
        // {"allow_unwalkable": true}. Owner ruling 2026-10-14: mark it failed, keep the
        // voxels, retry after the generator is fixed - never patch the world.
        res.allowUnwalkable = p.value("allow_unwalkable", false);
        if (chunkManager && !allowUngrounded) {
            const int gScanTop = oy + 64;
            int missing = 0;
            glm::ivec2 firstMiss(-1);
            for (int x = ox; x < ox + W; ++x)
                for (int z = oz; z < oz + D; ++z) {
                    bool found = false;
                    for (int y = gScanTop; y >= 0; --y)
                        if (chunkManager->hasVoxelAt(glm::ivec3(x, y, z))) { found = true; break; }
                    if (!found) {
                        if (missing == 0) firstMiss = {x, z};
                        ++missing;
                    }
                }
            if (missing > 0) {
                res.error = {{"error", "ungrounded site: " + std::to_string(missing) + " of " +
                               std::to_string(W * D) + " columns in the settlement rect have no "
                               "terrain - generate/stream terrain there first, or pass "
                               "allow_ungrounded:true"},
                     {"ungrounded_columns", missing}, {"site_columns", W * D},
                     {"first_ungrounded", {{"x", firstMiss.x}, {"z", firstMiss.y}}}};
                return res;
            }
        }

        // PROGRAM MODE (era + tier — resources/settlement_program.json): morphology, typology
        // weights and plot sizing become tier DATA (the era key is the extension hook: only
        // `medieval` ships; an unknown era/tier is a SURFACED error, never a silent default).
        // Legacy calls (no era/tier param) take exactly the pre-program code paths.
        const bool programMode = p.contains("tier") || p.contains("era");
        const std::string era = p.value("era", std::string("medieval"));
        const std::string tierName = p.value("tier", std::string("village"));
        const unsigned seed = static_cast<unsigned>(p.value("seed", static_cast<int>(varietySeed)));
        Core::SettlementProgramRegistry programReg;
        const Core::SettlementTierPreset* tierP = nullptr;
        // M3b density lever ("a very dense city"): clamped [0.5, 2]; 1.0 = identity. The
        // densified copy must outlive every use of tierP in this planning pass.
        const double density = std::clamp(p.value("density", 1.0), 0.5, 2.0);
        Core::SettlementTierPreset densified;
        Core::SettlementTierPreset sited;   // site-scaled copy (scaleForSite), same lifetime rule
        if (programMode) {
            // Overridable ({"settlement_program": path}) like room_program, so a test can
            // declare an era the room programs have no pack for and drive that refusal.
            const std::string settlementProgramPath =
                p.value("settlement_program", std::string("resources/settlement_program.json"));
            if (!programReg.loadFromFile(settlementProgramPath)) {
                res.error = {{"error", "settlement program not loadable: " + settlementProgramPath},
                             {"settlement_program", settlementProgramPath}};
                return res;
            }
            tierP = programReg.get(era, tierName);
            if (!tierP) {
                res.error = {{"error", "unknown era/tier: " + era + "/" + tierName},
                     {"known_eras", programReg.eras()}, {"known_tiers", programReg.tiers(era)}};
                return res;
            }
            if (density != 1.0) {
                densified = Core::applyDensity(*tierP, density);
                tierP = &densified;
            }
            // After density: the cap grows with the site beyond the tier's reference site.
            if (tierP->referenceSiteW > 0 && tierP->referenceSiteD > 0) {
                sited = Core::scaleForSite(*tierP, W, D);
                tierP = &sited;
            }
            if (tierP->morphology == "cluster") {
                // cluster reuses the legacy scatter/grid layout; the tier contributes its weighted
                // palette (weight-EXPANDED so pickBuildingVariant's uniform cycle honors the weights).
                mix.clear();
                for (const auto& [typ, wgt] : tierP->typologyWeights)
                    for (int k = 0; k < wgt; ++k) mix.push_back(typ);
                if (mix.empty()) mix = {"croft"};
            }
        }
        // main_street AND semi_organic (the city) share the whole street-settlement pipeline —
        // the city planner returns the same MainStreetLayout shape (axes + square + assigned).
        const bool cityMode = tierP && tierP->morphology == "semi_organic";
        const bool mainStreetMode = cityMode || (tierP && (tierP->morphology == "main_street" || tierP->morphology == "grid"));   // M5f-3a: a grid is a street tier
        // Typology natural sizes: a building must be sized to its TYPOLOGY (croft small, hall a big
        // hall) — main-street mode sizes the PLOT from the typology up front (the burgage principle);
        // legacy mode centres the natural footprint in its uniform plot below.
        Core::RoomProgramRegistry roomReg;
        // M0 (WorldForgeV2Plan §5 M0): the room program is a HARD dependency - its load result
        // was ignored, so a missing file dropped every plot and reported "footprint too small".
        // The path is overridable ({"room_program": path}) so the failure is testable, and the
        // settlement's era loads its data pack (resources/room_programs/<era>.json) - an era
        // without a pack refuses here instead of building medieval houses and calling them <era>.
        const std::string roomProgramPath = p.value("room_program", std::string("resources/room_program.json"));
        if (!roomReg.loadFromFile(roomProgramPath)) {
            res.error = {{"error", "room program not loadable: " + roomProgramPath +
                                  " (every typology's size comes from it; nothing was planned)"},
                         {"room_program", roomProgramPath}};
            return res;
        }
        // M5f-1: {"room_program_pack": path} names the era's pack; "" = the shipped place. Handed on to every building.
        const std::string roomProgramPack = era == "medieval" ? std::string()
            : p.value("room_program_pack", "resources/room_programs/" + era + ".json");
        if (era != "medieval") {
            const std::string& pack = roomProgramPack;
            if (!roomReg.loadPeriodPack(pack, era)) {
                res.error = {{"error", "no room-program pack for era '" + era + "': " + pack +
                                      " (the engine never substitutes another era's buildings)"},
                             {"era", era}, {"room_program_pack", pack},
                             {"known_periods", roomReg.periods()}};
                return res;
            }
        }

        // ground top at a WORLD column = the top solid voxel (the seatStructure primitive). Shared by
        // the terrain buildability scan AND per-building seating.
        // Column scans (see settlementTopScan): raw = what occupies the column (clearing);
        // flora-blind = the GROUND elevation (grading/seating/terracing/buildability/fences —
        // L4 find 2026-07-09: canopy tops read as hills, trunks as cliffs).
        auto groundTopAt = [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, oy](int wx, int wz) -> int {
            return settlementTopScan(chunkManager, oy, wx, wz, /*floraBlind=*/false);
        };
        auto isFloraMat = [](const std::string& m) { return Core::VoxFound::isTreeMatter(m); };   // §3.10: tree matter
        auto terrainTopAt = [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, oy](int wx, int wz) -> int {
            return settlementTopScan(chunkManager, oy, wx, wz, /*floraBlind=*/true);
        };
        // M0 (WorldForgeV2Plan §5 M0): WATER is unbuildable. A column is water when the world
        // holds a water span on it (the chunk's persisted "water as world data" — loaded and
        // edited worlds, headless rigs) or when the generator says it is a river channel or an
        // open-water (lake / sea) column. Until this, analyzeSite received an EMPTY predicate
        // and a creek bed inside the site rect was "buildable".
        auto waterAt = [chunkManager, terrainTopAt](int wx, int wz) -> bool {
            if (!chunkManager) return false;
            const int top = terrainTopAt(wx, wz);
            for (int yy : {top, top + 1}) {
                const glm::ivec3 wp(wx, yy, wz);
                // PORTED (voxfound): the chunk's persisted spans are the chunk manager's span store on main (keyed by
                // chunk coordinate; nullptr when the store is off or holds no entry for the chunk).
                if (const WaterSpanList* spans = chunkManager->waterSpansAt(Utils::CoordinateUtils::worldToChunkCoord(wp))) {
                    const glm::ivec3 lp = Utils::CoordinateUtils::worldToLocalCoord(wp);
                    for (const auto& sp : *spans)
                        if (sp.x == lp.x && sp.z == lp.z && sp.top > sp.bottom) return true;
                }
            }
            if (WorldGenerator* gen = chunkManager->getStreamingGenerator()) {
                if (gen->channelHitAt(wx + 0.5f, wz + 0.5f).hit) return true;   // null-safe without a bake
                if (gen->hydrology()) {
                    WaterSpan ws;
                    if (gen->waterSpanAt(wx, wz, ws)) return true;
                }
            }
            return false;
        };

        // TERRAIN MODE: analyse the live world's buildability and place plots on the buildable cells
        // (flat valleys + hilltops), skipping cliffs/steep. Else: the flat-plane grid.
        const bool terrain = p.value("terrain", false);
        Core::SettlementLayout layout;
        Core::MainStreetLayout msl;   // program main-street plan (used when mainStreetMode)
        int droppedPlots = 0;         // main-street plots dropped on unbuildable terrain (surfaced)
        std::vector<Core::PlacedBuilding> buildings;
        // ── M5a (WorldForgeV2Plan §M5, 2026-11-05): EVERY program tier is realized from the settlement MAP
        // (D41). The headless planner bakes it from injected samplers - the generator's columns when the
        // world has one (chunk-independent: a pure function of world position), the ground scan on a loaded
        // world without a generator, a flat field headless - and the roads arriving at the site (`entries`,
        // site-local, from WorldForgeBuildService); the units consume its projection (lots -> plots and
        // assigned plots, axis-aligned ways -> street rects, the market area -> the square). The legacy
        // non-program path (no era/tier) keeps the grid below.
        Core::SettlementMap siteMap;
        std::string mapSampler = "flat";
        std::vector<std::vector<glm::ivec2>> mapWayCells;   // the ways' node cells (WORLD cubes) for the paths unit
        std::vector<Core::WayRibbon> mapRibbons;             // M5b-1: the same cells with each way's paved width, for the ribbon paver
        std::vector<glm::ivec4> mapFoot;                     // M5b-1 (chain 114): the map's lot footprints (x, z, w, d) world cubes - the ways never pave inside one
        glm::ivec2 mapWellCell(0); bool mapWell = false;      // M5b-1: the village well on the primary's verge (the projection's)
        // M5e-1: the market as a PLACE. Paved over its whole rect by the ways unit (a plaza), and walked by the gate:
        // across it along every way that crosses it (blocked = the build is refused, as any street), and - RECORDED
        // ONLY - from the main street to the front of every stall the dressing plans.
        std::vector<glm::ivec4> mapPlazas;                    // (x, z, w, d) world cubes
        struct MarketCross { glm::ivec2 a{0, 0}, b{0, 0}; std::string label; };
        struct MarketGate { bool present = false; glm::ivec4 rect{0}; glm::ivec2 start{0, 0}; bool hasStart = false; std::vector<MarketCross> crossings, stalls; int waysInSquare = 0; };
        auto sharedMarket = std::make_shared<MarketGate>();
        // O35 (c): the market gate's start, crossings and stall fronts for a given dressing. Set at plan time from the
        // dressing planned WITHOUT the ground; the dressing unit plans it again on the live paved surface and calls this.
        std::function<void(const std::vector<Core::SquareProp>&)> marketGateFor;
        // D73 (a) (pm_chain567.txt; before it O16 L4, pm_chain467.txt, a ford paved across on FILL): a ford is cut to grade
        // down to the creek's bed and up again. The WORLD cube cells where a way fords: a recorded crossing's cells and
        // the cells within half the way's width of them. The ways unit hands them to the paver.
        auto fordCells = std::make_shared<std::vector<glm::ivec2>>();
        auto gullySite = std::make_shared<glm::ivec4>(0, 0, 0, 0);                      // ox, oz, W, D of a fording build
        auto gullyNatural = std::make_shared<std::function<int(int, int)>>();           // world cell -> the natural ground's cube
        auto gullyCreek = std::make_shared<std::function<bool(int, int)>>();            // world cell -> the ford rule's fordable creek
        // O39 (pm_chain495.txt): what the gate asks the residents' own graph - each lot's door approach (the cell two out
        // from the door along its normal, world cubes, with a label) and the hub (the first primary way's middle node).
        // O39 (k): the standing level the MAP states for each cell of a lot's door approach (world cube cell -> world micro)
        auto approachLevel = std::make_shared<std::map<std::pair<int, int>, int>>();
        auto navDoors = std::make_shared<std::vector<std::pair<glm::ivec2, std::string>>>();
        glm::ivec2 navHub(0); bool navHubSet = false;
        int primaryWayId = -1;
        // {"legacy_layout": true}: the layout AS BUILT before M5a for a program tier - the CONTROL of the L4
        // A/B (the same site, seed and terrain through the grid, so a gate refusal can be attributed)
        const bool legacyLayout = p.value("legacy_layout", false);
        const bool mapLots = (tierP != nullptr) && !legacyLayout;
        if (mapLots) {
            // the standing contract (SettlementBuildServiceTest.TerrainModeWithoutAWorldIsRefused, chain 66
            // caught its loss): terrain mode without a world is refused, not planned on a flat stand-in
            // M6-8-0 (pm_chain665.txt): {"map_only": true} with Deps::mapGenerator plans the map from the generator's
            // fields alone - no chunk manager, no grounding gate, no unit
            const bool mapOnly = p.value("map_only", false) && deps.mapGenerator != nullptr;
            if (terrain && !chunkManager && !mapOnly) { res.error = {{"error", "terrain mode needs a loaded world (no ChunkManager)"}}; return res; }
            Core::SettlementMapInput mi;
            mi.tier = tierP; mi.rooms = &roomReg; mi.era = era; mi.seed = seed;
            mi.W = W; mi.D = D; mi.originX = ox; mi.originY = oy; mi.originZ = oz;
            WorldGenerator* mapGen = (chunkManager && terrain) ? chunkManager->getStreamingGenerator() : ((mapOnly && terrain) ? deps.mapGenerator : nullptr);
            if (mapGen && mapGen->hydrology()) {
                // L4 runs 1-2 (2026-11-05): sampleSurface is the FULL column (~7 ms each on Release: 9.4 s for a
                // 40 x 32 hamlet); naturalGroundAt is the natural emitted ground (phases 0-2, pinned equal to the
                // sampler's bed height off channels, coasts and roads) - the field the box plan was routed on
                mapSampler = "generator";
                mi.heightAt = [mapGen, ox, oz](int x, int z) { return static_cast<int>(std::floor(mapGen->naturalGroundAt(ox + x, oz + z))); };
                // M5b-1a (chain 161): the ground AS EMITTED for the terraces and the ways' grading - an arriving road's
                // earthwork is in the chunks and not in naturalGroundAt
                // pm_chain820 (chain 822): the top CUBE as the chunks hold it - on a creek bed / shelf column that is one
                // under the generator's surface (O51). The planner graded its ways from the surface there and the
                // realizer from the cube: every ramp out of a ford stood one cube apart.
                mi.gradeHeightAt = [mapGen, ox, oz](int x, int z) {
                    const auto col = mapGen->sampleSurface(ox + x, oz + z);
                    return col.surfaceY - ((col.creekBed || col.bedShelf) ? 1 : 0);
                };
                // Rehearsal merge (the first village, run 0: 9 of 11 seats "DISAGREE" - the map's way level 4 under to 9
                // over the paving stamp's; three door approaches imposed at the map's level stood 5 / 5 / 7 micro off
                // the way beside them - "cannot be reached"; 5 spur risers, worst 7). THE CAUSE: the planner graded its
                // ways over "(surfaceY + 1) x kMicroPerCell" - whole cubes - while the chunks of this world hold the
                // ground at kVoxelsPerM to the metre, part-way up (or one voxel layer into the cell over) the cube the
                // sample names, and the realizer's ways unit reads it per micro column (run r8 (c)). THE GROUND OF THE
                // MAP IS NOW THE TERRAIN FUNCTION'S OWN, at the world's resolution and with no chunk read (a map
                // planned from the generator alone stays the map planned with the chunks):
                //   groundMicroAt  a micro column's first free row = the micro row over the top solid voxel
                //                  (VoxFound::terrainTopVoxel - buildTerrainArea's rule) of the voxel under its centre,
                //                  the sampling groundTopMicroBelow / occupiedMicro read the chunks by;
                //   gradeHeightAt  a cell's top cube = the highest cell any of its voxel columns reaches - what the
                //                  realizer's terrace unit reads (settlementTopScan: the top cell holding any ground).
                // Only where the world IS that grid: a chunk manager with the switched world's reads, or a map-only
                // plan (the generator's bake). The generator's samples are memoized (the full column each).
                if (mapOnly || (chunkManager && chunkManager->voxFoundReads())) {
                    auto metreMemo = std::make_shared<std::unordered_map<long long, float>>();
                    const std::function<float(int, int)> groundOfMetre = [mapGen, metreMemo](int mx, int mz) -> float {
                        const long long k = (static_cast<long long>(mx) << 32) ^ static_cast<long long>(static_cast<uint32_t>(mz));
                        if (const auto it = metreMemo->find(k); it != metreMemo->end()) return it->second;
                        const float h = VoxFound::terrainGroundAtMetre(*mapGen, mx, mz);
                        metreMemo->emplace(k, h);
                        return h;
                    };
                    auto topMemo = std::make_shared<std::unordered_map<long long, int>>();
                    const std::function<int(int, int)> topVoxel = [groundOfMetre, topMemo](int vx, int vz) -> int {
                        const long long k = (static_cast<long long>(vx) << 32) ^ static_cast<long long>(static_cast<uint32_t>(vz));
                        if (const auto it = topMemo->find(k); it != topMemo->end()) return it->second;
                        const int t = VoxFound::terrainTopVoxel(groundOfMetre, vx, vz);
                        topMemo->emplace(k, t);
                        return t;
                    };
                    mi.groundMicroAt = [topVoxel, ox, oz](int mx, int mz) {
                        return topMicroUnderVoxelTop(topVoxel(voxelUnderMicroCentre(ox * kMicroPerCell + mx), voxelUnderMicroCentre(oz * kMicroPerCell + mz))) + 1;
                    };
                    mi.levelsStandOnVoxels = true;   // the map's levels are stated as they will stand on this grid
                    mi.gradeHeightAt = [topVoxel, ox, oz](int x, int z) {
                        const int vx0 = (ox + x) * VoxFound::kVoxelsPerM, vz0 = (oz + z) * VoxFound::kVoxelsPerM;
                        int top = INT_MIN;
                        for (int dz = 0; dz < VoxFound::kVoxelsPerM; ++dz)
                            for (int dx = 0; dx < VoxFound::kVoxelsPerM; ++dx) top = std::max(top, topVoxel(vx0 + dx, vz0 + dz));
                        return top >= 0 ? top / VoxFound::kVoxelsPerM : -((-top + VoxFound::kVoxelsPerM - 1) / VoxFound::kVoxelsPerM);
                    };
                }
                // M5d-1b (chain 253): the world's road, for the wall's gates - the plan's own index, not the full column
                if (const WorldForgePlan* wfp = mapGen->worldForge()) {
                    // the audit of M5d-1b: segments dropped at the raster's cap are invisible to roadAt - a road among
                    // them would get no gate, so say it
                    if (wfp->rasterTruncatedSegments() > 0)
                        LOG_WARN_FMT("Settlement", "wall gates: " << wfp->rasterTruncatedSegments() << " road segments are outside the plan's road index - a road among them gets NO gate");
                    // (chain 257: a hit's cls alone means "a segment is within the raster's reach" - 4308 cells of the town
                    // site; ON the road is dist within the class's half width)
                    mi.roadAt = [wfp, ox, oz](int x, int z) {
                        const WorldForgePlan::RoadHit h = wfp->roadAt(static_cast<float>(ox + x) + 0.5f, static_cast<float>(oz + z) + 0.5f);
                        return (h.cls > 0 && h.dist <= WorldForgePlan::roadHalfWidth(h.cls)) ? h.cls : 0;
                    };
                }
            } else if (chunkManager && terrain) {
                mapSampler = "chunks";
                mi.heightAt = [terrainTopAt, ox, oz](int x, int z) { return terrainTopAt(ox + x, oz + z); };
            } else {
                mi.heightAt = [oy](int, int) { return oy; };
            }
            if (mapGen && mapGen->hydrology()) {
                // L4 run 3: the build service's waterAt calls waterSpanAt (a bounded basin flood, ~7 ms a
                // column) - 1280 calls were the 9 s bake. The planner's water is the generator's own: a
                // carved channel under the column, or the hydrology's (rim-corrected) standing level above
                // the natural ground. The chunks' PLACED water spans (an edited world) are not consulted
                // by the planner; the realizer's units still are (waterAt below).
                // O70 / D98 (pm_chain815.txt): the channel rule - set wherever the planner has the generator, fords or no
                // fords (chain 809 set it inside the ford block: off on every world without settlement fords, while the
                // build's terrace unit skips a channel's columns on every streaming world)
                mi.channelAt = [mapGen, ox, oz](int x, int z) { return mapGen->sampleSurface(ox + x, oz + z).riverOrder > 0; };
                mi.waterAt = [mapGen, ox, oz](int x, int z) {
                    const int wx = ox + x, wz = oz + z;
                    if (mapGen->channelHitAt(static_cast<float>(wx) + 0.5f, static_cast<float>(wz) + 0.5f).hit) return true;
                    const float level = mapGen->waterLevelAt(static_cast<float>(wx), static_cast<float>(wz));
                    return level > mapGen->naturalGroundAt(wx, wz);
                };
                // O36 (a) (pm_chain431.txt; D69 (c1)): a WAY may ford a creek - the world road's own rule (WorldForgePlan
                // decideCrossings): the channel is not carved, its centre-line depth is under the plan's ford bound, and
                // the column holds no standing water. A lot never stands in it. OPT-IN ({"ford": true}; the audit of
                // O36 a): nothing yet paves or walks a ford (O36 b), so no build plans one unless asked.
                if (p.value("ford", false)) {
                    // O38 (h) (pm_chain587.txt): the cells of ramp a ford needs each side - the gully's depth (the natural
                    // ground's cube top less the live one) over the ways' grade (the walker's step-up a cell; x 9: cubes to micro)
                    // ("ford_ramp_told": false - the control of the live test: the planner is not told the ramps)
                    // (M6-8-0: with no chunks the live top is the generator's emitted surface)
                    if (p.value("ford_ramp_told", true)) mi.fordRampCellsAt = [mapGen, terrainTopAt, ox, oz, mapOnly](int x, int z) {
                        // O51 (pm_chain702.txt): where the bed is emitted as a SUBCUBE SHELF (creekBed / bedShelf) the top CUBE is one below the column sample's
                        // level (the creek city: all 976 SHELF columns, and no other column - chain 709) - read what the chunks hold
                        int top;
                        if (mapOnly) { const auto col = mapGen->sampleSurface(ox + x, oz + z); top = col.surfaceY - ((col.creekBed || col.bedShelf) ? 1 : 0); }
                        else top = terrainTopAt(ox + x, oz + z);
                        const int depth = static_cast<int>(std::floor(mapGen->naturalGroundAt(ox + x, oz + z))) - top;
                        const int step = std::max(1, Core::AgentBox{}.maxStepUpMicro);
                        return depth > 0 ? (depth * 9 + step - 1) / step : 0;
                    };
                    const float fordMax = mapGen->worldForge() ? mapGen->worldForge()->params().fordMaxDepthU : WorldForgeParams().fordMaxDepthU;
                    // pm_chain812 (set HERE, before the map is planned - chain 812 set it after and it never reached the planner)
                    mi.naturalAt = [mapGen, ox, oz](int x, int z) { return static_cast<int>(std::floor(mapGen->naturalGroundAt(ox + x, oz + z))); };
                    mi.fordAt = [mapGen, ox, oz, fordMax](int x, int z) {
                        const int wx = ox + x, wz = oz + z;
                        const FlowField::ChannelHit ch = mapGen->channelHitAt(static_cast<float>(wx) + 0.5f, static_cast<float>(wz) + 0.5f);
                        if (!ch.hit || ch.carved || ch.fullDepth >= fordMax) return false;
                        return !(mapGen->waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)) > mapGen->naturalGroundAt(wx, wz));
                    };
                }
            } else if (chunkManager && terrain) {
                mi.waterAt = [waterAt, ox, oz](int x, int z) { return waterAt(ox + x, oz + z); };
            }
            if (p.contains("entries") && p["entries"].is_array())
                for (const auto& e : p["entries"]) if (e.is_object()) mi.entries.push_back({e.value("x", 0), e.value("z", 0), e.value("cls", 1)});
            mi.maxRelief = p.value("max_relief", 6);
            mi.reuse = p.value("route_reuse", 0.5f);
            mi.styles = styles; mi.varietySeed = varietySeed;   // M5b-1a (D49): the map lot pins the style
            mi.wantWayGrade = mapOnly;   // M6-8c: only the generator's bake (a map-only plan) wants the ways' bench
            mi.terraceLots = terrain && (chunkManager != nullptr || mapOnly);   // O50 (pm_chain684.txt): a map-only plan carries the terraces too   // the "terracing parcel" units below run exactly then
            // M5b-2: lambda_s of the parcel conquest; {"parcel_slope_weight": 0} is the planner CONTROL (parcel == toft)
            mi.parcelSlopeWeight = std::clamp(p.value("parcel_slope_weight", 4.7f), 0.0f, 100.0f);
            mi.crofts = p.value("crofts", true);   // M5c-2: {"crofts": false} is the control (no croft planned)
            {   // increment C: the threshold above the pad per style, for the map's pad / threshold
                Core::StyleProfileRegistry mapStyleReg;
                mapStyleReg.loadFromFile("resources/structure_styles.json");
                for (const auto& sn : styles) {
                    const Core::StyleProfile* sp = mapStyleReg.get(sn);
                    // rehearsal merge (the first village: lots 0, 5, 7 - the forge's threshold stood 1 ninth under the
                    // map's): the offset of the grid the shell WILL be realized on - the canvas sink's 1/8 m shell where
                    // this build (or, for a map-only bake, the host that realizes it) goes through the sink
                    mi.thresholdAbovePad[sn] = Core::StructureRealizer::thresholdAbovePadMicro(
                        sp ? *sp : Core::StyleProfile{}, "slab", (canvasSink || mapOnly) ? Core::StructureGrid::foundation() : Core::StructureGrid::legacy());
                }
            }
            if (p.value("map_water_check", false) && mi.waterAt && chunkManager && terrain) {   // (also run below the legacy branch)
                // audit E8: the planner's water (channelHitAt + the hydrology level above the natural ground) against
                // the realizer's waterAt (placed spans + channel + waterSpanAt's flood) over every cell of the site
                int disagree = 0, plannerWet = 0, realizerWet = 0;
                for (int z = 0; z < D; ++z) for (int x = 0; x < W; ++x) {
                    const bool a = mi.waterAt(x, z), b = waterAt(ox + x, oz + z);
                    plannerWet += a ? 1 : 0; realizerWet += b ? 1 : 0; disagree += (a != b) ? 1 : 0;
                }
                LOG_INFO_FMT("Settlement", "[M5A-WATER-CHECK] (map branch: mi.waterAt vs the realizer's waterAt) " << W << " x " << D << ": planner wet "
                             << plannerWet << ", realizer wet " << realizerWet << ", cells that disagree " << disagree);
            }
            // M6-4a (pm_chain644.txt): a STORED map is used as it is - the site is not planned again (a resumed site's
            // planner would read ground the build has already changed). The caller answers for the map suiting the site.
            const bool storedMap = p.contains("stored_map") && p["stored_map"].is_object();
            siteMap = storedMap ? Core::SettlementMap::fromJson(p["stored_map"]) : Core::planSettlementMap(mi);
            // the audit of M6 (finding 9; pm_chain688.txt): a stored map must be THIS site's - its corner and its size
            if (storedMap && (siteMap.originX != ox || siteMap.originZ != oz || siteMap.W != W || siteMap.D != D)) {
                res.error = {{"error", "stored_map is not this site's: its origin (" + std::to_string(siteMap.originX) + "," + std::to_string(siteMap.originZ) + ") and size " +
                                           std::to_string(siteMap.W) + " x " + std::to_string(siteMap.D) + " against the site's (" + std::to_string(ox) + "," + std::to_string(oz) + ") " +
                                           std::to_string(W) + " x " + std::to_string(D)}};
                return res;
            }
            if (!siteMap.ok()) {
                res.error = {{"error", siteMap.refusal}, {"map_sampler", mapSampler}, {"dropped_lots", siteMap.droppedLots},
                             {"buildable_fraction", siteMap.buildableFraction},
                             {"seated_lots", siteMap.lots.size()}, {"target_lots", siteMap.targetLots}};
                res.map = siteMap.toJson();   // the partial map stays on record (L4 run 2: a planner refusal left none)
                return res;
            }
            for (const auto& wc : siteMap.wayGrade) res.wayGrade.push_back({ox + wc.x, wc.y, oz + wc.z});   // M6-8c
            for (const auto& c : siteMap.terraceChannelCells) res.terraceChannelCells.push_back({ox + c.first, oz + c.second});   // pm_chain824
            if (!storedMap && siteMap.terraceChannelCellsLeftOut > 0)   // pm_chain815
                LOG_INFO_FMT("Settlement", "site map: the planner left " << siteMap.terraceChannelCellsLeftOut << " channel cell(s) out of its terrace model");
            if (mapOnly) { res.map = siteMap.toJson(); return res; }   // M6-8-0: the map and nothing else
            if (mapGen && mapGen->hydrology() && mi.waterAt)
                for (const auto& cr : siteMap.crossings) {
                    float width = 1.0f;
                    for (const auto& w : siteMap.ways) if (w.id == cr.way) width = w.width;
                    const int r = std::max(1, static_cast<int>(std::lround(width)) / 2);
                    for (const auto& cell : cr.cells)
                        for (int dz = -r; dz <= r; ++dz) for (int dx = -r; dx <= r; ++dx)
                            fordCells->push_back({ox + cell.first + dx, oz + cell.second + dz});
                }
            // (chains 572 / 573) and the GULLY as emitted, wet or dry: a way's band can lie over it away from a recorded
            // crossing (the creek city: the end of a street beside another reach - filled out over the gully's flank).
            // The ways unit reads it where the live ground is: a site cell whose ground stands below the natural ground.
            if (mapGen && mapGen->hydrology() && mi.fordAt) {
                *gullySite = glm::ivec4(ox, oz, W, D);
                *gullyNatural = [mapGen](int wx, int wz) { return static_cast<int>(std::floor(mapGen->naturalGroundAt(wx, wz))); };
                *gullyCreek = [fordAt = mi.fordAt, ox, oz](int wx, int wz) { return fordAt(wx - ox, wz - oz); };
            }
            for (const auto& l : siteMap.lots)
                if (l.hasApproach) for (const auto& ac : l.approach) (*approachLevel)[{ox + ac.x, oz + ac.z}] = ac.level;
            for (const auto& l : siteMap.lots)
                if (l.hasDoor) navDoors->push_back({{ox + l.doorX + l.doorNX * 2, oz + l.doorZ + l.doorNZ * 2}, "lot " + std::to_string(l.id) + " (" + l.typology + ")"});
            // {"nav_gate_also": [[x, z], ...]} (settlement-LOCAL cubes): further cells the residents' graph must join to
            // the hub both ways, asked exactly like a lot's door approach - a place the caller needs residents to reach.
            // (O39 (l): it is also how a test makes the refusal refuse.)
            if (p.contains("nav_gate_also") && p["nav_gate_also"].is_array())
                for (const auto& c : p["nav_gate_also"])
                    if (c.is_array() && c.size() == 2 && c[0].is_number_integer() && c[1].is_number_integer())
                        navDoors->push_back({{ox + c[0].get<int>(), oz + c[1].get<int>()}, "asked cell (" + std::to_string(c[0].get<int>()) + "," + std::to_string(c[1].get<int>()) + ")"});
            for (const auto& w : siteMap.ways)
                if (w.highway == "primary" && !w.nodes.empty()) {
                    if (const Core::MapNode* n = siteMap.node(w.nodes[w.nodes.size() / 2])) { navHub = {ox + n->x, oz + n->z}; navHubSet = true; }
                    break;
                }
            // O73 (pm_chain874.txt): a site with no "primary" way (a hamlet) had NO hub, and the residents'-graph check
            // was skipped without a word. The hub is then the middle node of the first way that has nodes.
            if (!navHubSet)
                for (const auto& w : siteMap.ways)
                    if (!w.nodes.empty()) {
                        if (const Core::MapNode* n = siteMap.node(w.nodes[w.nodes.size() / 2])) { navHub = {ox + n->x, oz + n->z}; navHubSet = true; }
                        if (navHubSet) break;
                    }
            const Core::MapProjection proj = Core::projectMap(siteMap);
            layout = proj.layout;
            msl = proj.msl;
            mapWellCell = proj.wellCell; mapWell = proj.hasWell; primaryWayId = proj.primaryWay;
            if (msl.hasSquare && tierP) {
                const Core::Rect sq = msl.marketSquare;
                mapPlazas.push_back(glm::ivec4(ox + sq.x, oz + sq.z, sq.w, sq.d));
                sharedMarket->present = true; sharedMarket->rect = mapPlazas.back();
                auto mapP = std::make_shared<const Core::SettlementMap>(siteMap);
                marketGateFor = [sharedMarket, mapP, sq, ox, oz](const std::vector<Core::SquareProp>& props) {
                    MarketGate& mk = *sharedMarket;
                    const Core::SettlementMap& siteMap = *mapP;
                    mk.hasStart = false; mk.crossings.clear(); mk.stalls.clear(); mk.waysInSquare = 0;
                    std::set<std::pair<int, int>> propCells;
                    for (const auto& pr : props) for (int z = pr.cz; z < pr.cz + pr.d; ++z) for (int x = pr.cx; x < pr.cx + pr.w; ++x) propCells.insert({x, z});
                    const auto inSq = [&](const Core::MapNode* n) { return n && n->x >= sq.x && n->x < sq.x1() && n->z >= sq.z && n->z < sq.z1() && !propCells.count({n->x, n->z}); };
                    long bestD = -1;
                    for (const auto& w : siteMap.ways) {
                        const Core::MapNode* first = nullptr; const Core::MapNode* last = nullptr;
                        for (int nid : w.nodes) {
                            const Core::MapNode* n = siteMap.node(nid);
                            if (!inSq(n)) continue;
                            if (!first) first = n;
                            last = n;
                            if (w.highway == "primary") {
                                const long dx = 2L * n->x - (2L * sq.x + sq.w), dz = 2L * n->z - (2L * sq.z + sq.d), d2 = dx * dx + dz * dz;
                                if (bestD < 0 || d2 < bestD) { bestD = d2; mk.start = {ox + n->x, oz + n->z}; mk.hasStart = true; }
                            }
                        }
                        if (first) ++mk.waysInSquare;   // the audit of M5e-1 (6): a way with ONE node in the square is counted and has no crossing
                        if (first && last && first != last)
                            mk.crossings.push_back({{ox + first->x, oz + first->z}, {ox + last->x, oz + last->z},
                                                    "the market: across it along way " + std::to_string(w.id) + " (" + w.highway + ")"});
                    }
                    int si = 0;
                    for (const auto& pr : props) {
                        if (pr.type != "market_stall") continue;
                        // the cell in front of the stall (its front per rotDeg: 0 = +Z, 90 = -X, 180 = -Z, 270 = +X), at the middle of that side
                        glm::ivec2 f(pr.cx + pr.w / 2, pr.cz + pr.d / 2);
                        if (pr.rotDeg == 0) f.y = pr.cz + pr.d; else if (pr.rotDeg == 180) f.y = pr.cz - 1; else if (pr.rotDeg == 90) f.x = pr.cx - 1; else f.x = pr.cx + pr.w;
                        mk.stalls.push_back({mk.start, {ox + f.x, oz + f.y}, "the market: the main street -> the front of stall " + std::to_string(si++)});
                    }
                };
                marketGateFor(Core::planSquareDressing(msl, tierP->pub, seed).props);
            }
            droppedPlots = siteMap.droppedLots;
            for (const auto& l : siteMap.lots) {
                Core::PlacedBuilding b;
                b.plotIndex = l.id;
                b.footprint = l.footprint;
                b.typology = l.typology;
                buildings.push_back(b);
                mapFoot.push_back(glm::ivec4(ox + l.footprint.x, oz + l.footprint.z, l.footprint.w, l.footprint.d));
            }
            for (const auto& w : siteMap.ways) {
                std::vector<glm::ivec2> cells;
                for (int nid : w.nodes) if (const Core::MapNode* n = siteMap.node(nid)) cells.push_back({ox + n->x, oz + n->z});
                if (cells.size() >= 2) {
                    mapRibbons.push_back({cells, std::max(1, static_cast<int>(std::lround(w.width)))});
                    mapWayCells.push_back(std::move(cells));
                }
            }
            LOG_INFO_FMT("Settlement", "[M5A-MAP] " << era << "/" << tierName << " seed " << seed << ": " << siteMap.lots.size() << " lots, "
                         << siteMap.ways.size() << " ways, " << siteMap.nodes.size() << " nodes, entry " << siteMap.entryNode
                         << ", sampler " << mapSampler << ", " << siteMap.droppedLots << " dropped, bake " << siteMap.bakeMs << " ms");
            if (buildings.empty()) {
                res.error = {{"error", "the settlement map carries no lot"}, {"map", siteMap.toJson()}};
                return res;
            }
        } else if (terrain) {
            if (!chunkManager) { res.error = {{"error", "terrain mode needs a loaded world (no ChunkManager)"}}; return res; }
            if (p.value("map_water_check", false)) {   // audit E8, on the legacy branch too (the L4 control runs here)
                if (WorldGenerator* wg = chunkManager->getStreamingGenerator(); wg && wg->hydrology()) {
                    int disagree = 0, plannerWet = 0, realizerWet = 0;
                    for (int z = 0; z < D; ++z) for (int x = 0; x < W; ++x) {
                        const int wx = ox + x, wz = oz + z;
                        const bool a = wg->channelHitAt(static_cast<float>(wx) + 0.5f, static_cast<float>(wz) + 0.5f).hit
                                    || wg->waterLevelAt(static_cast<float>(wx), static_cast<float>(wz)) > wg->naturalGroundAt(wx, wz);
                        const bool b = waterAt(wx, wz);
                        plannerWet += a ? 1 : 0; realizerWet += b ? 1 : 0; disagree += (a != b) ? 1 : 0;
                    }
                    LOG_INFO_FMT("Settlement", "[M5A-WATER-CHECK] (legacy branch: a COPY of the planner's predicate vs the realizer's waterAt) " << W << " x " << D
                                 << ": planner wet " << plannerWet << ", realizer wet " << realizerWet << ", cells that disagree " << disagree);
                }
            }
            const int plotSize  = p.value("plot_size", 12);
            const int maxRelief = p.value("max_relief", 6);
            const int maxPlots  = p.value("max_plots", 25);
            const int window    = std::max(1, plotSize / 2);
            const Core::BuildabilityMap site =
                Core::analyzeSite(W, D, maxRelief,
                                  [&](int x, int z) { return terrainTopAt(ox + x, oz + z); },
                                  [&](int x, int z) { return waterAt(ox + x, oz + z); },   // M0: water is unbuildable
                                  1, window);
            if (mainStreetMode) {
                // The spine picks the FLATTEST straight alignment over the site, then plots whose
                // footprint touches an unbuildable cell are dropped with a surfaced count
                // (graceful degradation, TerrainAwareSettlement.md).
                // Optional road-arrival bias ({"street_axis": "x"|"z"}, WorldForge passes it):
                // prefer the spine axis the arriving road runs along; terrain still wins.
                char prefAxis = 0;
                const std::string sa = p.value("street_axis", std::string());
                if (sa == "x" || sa == "X") prefAxis = 'X';
                else if (sa == "z" || sa == "Z") prefAxis = 'Z';
                // Optional lateral arrival preference ({"street_offset": site-local cross
                // coordinate of the road's arrival CENTER}): converted to a band start so
                // street and road meet head-on where terrain allows.
                int prefOffset = -1;
                if (p.contains("street_offset") && p["street_offset"].is_number_integer())
                    prefOffset = std::max(0, p["street_offset"].get<int>() -
                                                 tierP->street.mainWidth / 2);
                const Core::StreetAxisChoice pick =
                    Core::chooseStreetAxis(site, tierP->street.mainWidth, tierP->plot.depthMin,
                                           prefAxis, prefOffset);
                msl = cityMode
                    ? Core::planCityLayout(*tierP, W, D, roomReg, seed)   // city picks its own axes
                    : Core::planMainStreetLayout(*tierP, W, D, roomReg, seed,
                                                 pick.axis, pick.crossOffset);
                std::vector<Core::AssignedPlot> keep;
                for (const auto& ap : msl.assigned) {
                    bool buildable = true;
                    const Core::Rect& pr = ap.plot.rect;
                    for (int z = pr.z; z < pr.z1() && buildable; ++z)
                        for (int x = pr.x; x < pr.x1(); ++x) {
                            if (x < 0 || z < 0 || x >= site.W || z >= site.D) { buildable = false; break; }
                            const auto cls = site.at(x, z).cls;
                            if (cls == Core::Buildability::TooSteep ||
                                cls == Core::Buildability::Water) { buildable = false; break; }
                        }
                    if (buildable) keep.push_back(ap); else ++droppedPlots;
                }
                msl.assigned = std::move(keep);
                msl.base.plots.clear();
                for (const auto& ap : msl.assigned) msl.base.plots.push_back(ap.plot);
                layout = msl.base;
                LOG_INFO_FMT("Settlement", "main_street terrain: axis " << pick.axis << " offset "
                             << pick.crossOffset << ", " << msl.assigned.size() << " plots ("
                             << droppedPlots << " dropped unbuildable)");
                if (msl.assigned.empty()) {
                    res.error = {{"error", "terrain too steep - no buildable main-street plots"},
                         {"buildable_fraction", site.buildableFraction()},
                         {"dropped_plots", droppedPlots}};
                    return res;
                }
            } else {
                layout.plots = Core::selectBuildablePlots(site, plotSize, streetWidth, maxPlots);
                LOG_INFO_FMT("Settlement", "terrain analyse " << W << "x" << D << ": buildable="
                             << site.buildableFraction() << " -> " << layout.plots.size() << " plots");
                if (layout.plots.empty()) {
                    res.error = {{"error", "terrain too steep - no buildable plots"},
                         {"buildable_fraction", site.buildableFraction()}};
                    return res;
                }
            }
        } else if (mainStreetMode) {
            msl = cityMode ? Core::planCityLayout(*tierP, W, D, roomReg, seed)
                           : Core::planMainStreetLayout(*tierP, W, D, roomReg, seed);
            if (!msl.ok) {
                res.error = {{"error", "settlement footprint too small for a main street at tier '"
                                + tierName + "'"}};
                return res;
            }
            layout = msl.base;
        } else {
            layout = Core::subdividePlots(W, D, cols, rows, streetWidth, minBuilding);
            if (layout.plots.empty()) {
                res.error = {{"error", "settlement footprint too small for the requested grid + min_building"}};
                return res;
            }
        }
        // Buildings (the legacy non-program path; a program tier's come from the map above): main-street
        // mode already assigned + sized every building from its typology (footprint = natural size, front
        // at the drawn setback); legacy mode sites one per plot and sizes it in the queue loop below.
        if (mapLots) {
            // from the map
        } else if (mainStreetMode) {
            for (size_t i = 0; i < msl.assigned.size(); ++i) {
                Core::PlacedBuilding b;
                b.plotIndex = static_cast<int>(i);
                b.footprint = msl.assigned[i].footprint;
                b.typology = msl.assigned[i].typology;
                buildings.push_back(b);
            }
        } else {
            buildings = Core::populatePlots(layout, setback, minBuilding, typology);
        }
        if (buildings.empty()) {
            res.error = {{"error", "no buildable plots (setback too large for the plots)"}};
            return res;
        }

        // [no-frozen-engine] From here the heavy phases become sliced WORK UNITS (one per frame
        // via MainThreadJobs) instead of running inline in one multi-minute frame. Shared bits
        // that cross units live behind shared_ptrs; async is the DEFAULT ({"async": false} runs
        // every unit inline for callers needing the full synchronous response).
        std::vector<WorkUnit> units;
        auto pathsJsonP = res.paths;
        auto walkJsonP  = res.walkability;
        const bool allowUnwalkable = res.allowUnwalkable;
        auto propsJsonP = res.yardProps;
        auto residentsJsonP = res.residents;
        auto sharedPaved = std::make_shared<std::set<std::pair<int, int>>>();
        // M5b-1 (chain 107): the WAYS' paved columns alone (a snapshot taken when the door spurs begin) - the doorsteps'
        // anchors; a spur's own paving is the door's approach, never the way the approach must reach
        auto sharedWayPaved = std::make_shared<std::set<std::pair<int, int>>>();
        // M5b-1a (2026-11-13, chain 147 red): threshold - pad * 9 per style from the FORGE'S OWN floor assembly
        // (StructureRealizer::thresholdAbovePadMicro: 12 or 14 on the shipped styles) - a pure function of the style.
        // Until chain 147 it was MEASURED on the buildings already built here and 12 until one was: the first building
        // of a 0.5-floor style was seated 2 micro off (order-dependent). An unknown style takes the forge's fallback
        // profile, as the forge does.
        auto sharedPadOffset = std::make_shared<std::map<std::string, int>>();
        {
            Core::StyleProfileRegistry styleReg;
            styleReg.loadFromFile("resources/structure_styles.json");
            for (const auto& sn : styles) {
                const Core::StyleProfile* sp = styleReg.get(sn);
                // rehearsal merge: on the grid the forge realizes the shell on (StructureForge::stageRealize: the
                // foundation grid exactly when the build goes through the canvas sink) - "threshold - pad * 9" was 13
                // where this said 14 for a 0.5 floor (4 eighths, not 5 ninths)
                (*sharedPadOffset)[sn] = Core::StructureRealizer::thresholdAbovePadMicro(
                    sp ? *sp : Core::StyleProfile{}, "slab", canvasSink ? Core::StructureGrid::foundation() : Core::StructureGrid::legacy());
            }
        }
        // Road-band cells (world coords, walkable headroom over the paving) recorded by
        // the street unit for the late "street sweep": construction can drop debris on a
        // finished road (a building's site prep UNDERMINES a roadside tree -> U4 topples
        // it -> the felled trunk RETIRES as static voxels across the street; measured,
        // deterministic at seed 3) — swept again after the buildings, before nav rebuild.
        auto sharedRoadBand = std::make_shared<std::vector<glm::ivec3>>();
        // O9: the cube AABB of every prop this build places BEFORE the sweep (the well, the yard props) - the sweep
        // never clears a cell inside one (planStreetSweep)
        auto sharedPropBoxes = std::make_shared<std::vector<std::pair<glm::ivec3, glm::ivec3>>>();
        // Front doors of the buildings that actually BUILT: marker cell (2 out from the
        // door, from the forge's front-door location), footprint, threshold micro.
        struct FrontDoor {
            glm::ivec3 marker; glm::ivec4 foot; int thresholdMicro;
            std::string typology;    ///< for the gate's route labels
            nlohmann::json rooms;    ///< [{story, purpose, rect:[x,z,w,d]}] building-local cubes
            // M5b-1 (chain 93): the forge's door - the wall cube it is cut through and the outward normal.
            // The marker above is SNAPPED to standable ground and can sit round the corner; the gate, the
            // spurs and the doorsteps read THIS door when it is recorded, the marker's side otherwise.
            bool hasDoor = false; glm::ivec2 door{0, 0}; glm::ivec2 normal{0, 0};
            int padY = INT_MIN;   // the pad level the forge leveled to (the requested one when the seat set it), for the record
        };
        auto sharedFrontDoors = std::make_shared<std::vector<FrontDoor>>();
        // M5a-1 (chain 74): the buildings that realized, so the gate can tell "no door recorded" from "nothing built"
        auto sharedBuilt = std::make_shared<int>(0);
        // M5d-2a (D62 PROPOSED; O28 b): a walled settlement must be LEAVABLE. Wherever the built wall's band (openings
        // included) stands on the WORLD road, the walkability gate walks one route along that road from inside the
        // wall to outside it. The wall unit finds the crossings; the gate walks them; a blocked one refuses the build.
        // chain 269 (the measure split): the road out of the settlement, 5 steps each side of the band along the road -
        // it also crosses whatever the ground does beyond the wall. The gates themselves are walked separately (below).
        struct WallCrossing { glm::ivec2 inside{0, 0}, outside{0, 0}; bool placed = false; std::string label; };   // world cube cells
        auto sharedWallCrossings = std::make_shared<std::vector<WallCrossing>>();
        // chain 271: EVERY gate of the wall, walked through its own middle - 3 cells in along the wall's normal to 3
        // cells out (the band is two cells: that is two cells clear each side). The gate's geometry, not the road's.
        struct WallGatePassage { glm::ivec2 inside{0, 0}, outside{0, 0}; std::string label; bool placed = true; };   // world cube cells; placed = false: no passage could be derived - counted skipped
        auto sharedWallGates = std::make_shared<std::vector<WallGatePassage>>();
        // M5d-3 (D66 PROPOSED): every tower built on the map's wall. The gate walks, on foot, the ground outside its door
        // -> the doorway and the doorway -> the top chamber (either blocked refuses the build), and - RECORDED ONLY -
        // the nearest way -> the ground outside its door (the plan has no lane along the wall).
        struct WallTowerRoutes { glm::ivec2 out{0, 0}; glm::ivec3 doorFeet{0}, topFeet{0}, lo{0}, hi{0}; glm::ivec2 street{0, 0}; bool hasStreet = false; std::string label; };   // world cube cells / world micro
        auto sharedWallTowers = std::make_shared<std::vector<WallTowerRoutes>>();
        std::function<int(int, int)> roadAtWorld;   // world cube cell -> the world road's class ON it (0 = none)
        if (chunkManager && terrain)
            if (WorldGenerator* roadGen = chunkManager->getStreamingGenerator())
                if (const std::shared_ptr<const WorldForgePlan> wfp = roadGen->worldForgeShared())   // shared: the unit may run after the plan is rebuilt
                    roadAtWorld = [wfp](int wx, int wz) {
                        const WorldForgePlan::RoadHit h = wfp->roadAt(static_cast<float>(wx) + 0.5f, static_cast<float>(wz) + 0.5f);
                        return (h.cls > 0 && h.dist <= WorldForgePlan::roadHalfWidth(h.cls)) ? h.cls : 0;
                    };
        // band = the wall's cells (world), `inside` = the side of the wall a cell is on. One crossing per 8-connected
        // group of band cells on the road; its two ends are the road cells reached FROM that group along the road
        // (8-connected, off the band, at most 14 steps): on each side the FIRST one 5 steps out - clear of the band and
        // its margin, and no deeper: the route claims "through the wall", not "to the heart of the town" (chain 264:
        // the farthest road cell inside sat on the road's stale tail, 15 cells in, and was cut off there by something
        // that is not the wall). A crossing with an end missing is recorded unplaced - the gate counts it skipped.
        const auto findWallCrossings = [](const std::set<std::pair<int, int>>& band, const std::function<bool(int, int)>& inside,
                                          const std::function<int(int, int)>& roadAt, std::vector<WallCrossing>& out) {
            if (!roadAt) return;
            std::set<std::pair<int, int>> seen;
            for (const auto& b : band) {
                if (seen.count(b) || roadAt(b.first, b.second) <= 0) continue;
                std::vector<std::pair<int, int>> group{b}, frontier{b};
                seen.insert(b);
                while (!frontier.empty()) {
                    const auto c = frontier.back(); frontier.pop_back();
                    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                        const std::pair<int, int> n{c.first + dx, c.second + dz};
                        if (!band.count(n) || seen.count(n) || roadAt(n.first, n.second) <= 0) continue;
                        seen.insert(n); group.push_back(n); frontier.push_back(n);
                    }
                }
                long sx = 0, sz = 0;
                for (const auto& g : group) { sx += g.first; sz += g.second; }
                WallCrossing wc;
                const int gx = static_cast<int>(sx / static_cast<long>(group.size())), gz = static_cast<int>(sz / static_cast<long>(group.size()));
                wc.label = "world road through the wall @" + std::to_string(gx) + "," + std::to_string(gz);
                std::map<std::pair<int, int>, int> depth;
                std::vector<std::pair<int, int>> ring = group;
                for (const auto& g : group) depth[g] = 0;
                bool hasIn = false, hasOut = false;
                for (int d = 1; d <= 14 && !ring.empty(); ++d) {
                    std::vector<std::pair<int, int>> next;
                    for (const auto& c : ring)
                        for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                            const std::pair<int, int> n{c.first + dx, c.second + dz};
                            if (depth.count(n) || band.count(n) || roadAt(n.first, n.second) <= 0) continue;
                            depth[n] = d; next.push_back(n);
                            if (d < 5) continue;
                            if (inside(n.first, n.second)) { if (!hasIn) { wc.inside = {n.first, n.second}; hasIn = true; } }
                            else if (!hasOut) { wc.outside = {n.first, n.second}; hasOut = true; }
                        }
                    ring.swap(next);
                }
                wc.placed = hasIn && hasOut;
                out.push_back(wc);
            }
        };
        // Per-micro-column pavement stamp ({x, startRow, z, surface}, micro coords) so the
        // sweep can re-stamp the paving it clears along with the debris.
        auto sharedStamp = std::make_shared<std::vector<glm::ivec4>>();
        auto sharedSides = std::make_shared<std::vector<PavingSide>>();   // D73: the cut sides beside every paved cell

        // PARCEL CLEARING (walkability-by-construction; USER find: trees overlapped
        // buildings): flora generates at worldgen and nothing ever cleared the plots —
        // building pads cut only their own footprint (cube-only at that), and neighbor
        // trees' canopies overhang roofs and block yard paths. Wipe every plot + a
        // canopy margin of ALL above-ground content at EVERY resolution before any
        // site prep. Only terrain + flora exist at this stage (site prep precedes all
        // buildings), so no material filter is needed; the ground surface itself stays.
        // M0 (WorldForgeV2Plan §5 M0): the canopy margins are DERIVED from the trees the site's
        // biome can grow (F4b read the library: ordinary oaks half-width 8, forge_enchanted_oak
        // 11.5, forge_jungle_l 9.5, megaflora up to 26) against literals of 4 (parcel clearing)
        // and 8 (orphan sweep) that only covered ordinary oaks. Rule: parcel margin = widest
        // crown half-width of the biome's pool + extra layers (floor 4); a procedural-mode entry
        // has no template, so the library's widest loaded crown bounds it; the orphan-canopy
        // sweep reaches 2x (a trunk inside the band leaves canopy one more radius out).
        int parcelClearMargin = 4, canopySweepMargin = 8;
        std::string canopyMarginSource = "default: no generator or template library";
        // M0: terrace materials from the SITE BIOME (a snow village is not resurfaced in temperate
        // turf), fences and cluster paths from the tier PROGRAM - no literals in the units.
        std::string terraceTop = "Grass", terraceFill = "Dirt";
        if (chunkManager) {
            if (WorldGenerator* gen = chunkManager->getStreamingGenerator()) {
                const auto& biomes = gen->getBiomes();
                const int bi = gen->sampleSurface(ox + W / 2, oz + D / 2).biomeIndex;
                if (bi >= 0 && bi < static_cast<int>(biomes.size())) {
                    terraceTop  = biomes[bi].surfaceMaterial;
                    terraceFill = biomes[bi].subsurfaceMaterial;
                }
            }
        }
        const std::string fenceMat = (programMode && tierP) ? tierP->fenceMaterial : std::string("Log");
        const std::string pathMat  = (programMode && tierP) ? tierP->street.material : std::string("Cobblestone");
        if (chunkManager && objectTemplateManager) {
            if (WorldGenerator* gen = chunkManager->getStreamingGenerator()) {
                const auto& biomes = gen->getBiomes();
                const int bi = gen->sampleSurface(ox + W / 2, oz + D / 2).biomeIndex;
                if (bi >= 0 && bi < static_cast<int>(biomes.size())) {
                    std::vector<int> halves;
                    // merge with main (TreeSystemPlan phase 6): the pool "procedural" flora mode is deleted, so an item
                    // is always a template name (its half-footprint); an unknown one adds nothing over the floor
                    auto add = [&](const std::vector<std::pair<std::string, int>>& items) {
                        for (const auto& item : items)
                            halves.push_back(std::max(0, objectTemplateManager->templateHalfFootprintColumns(item.first)));
                    };
                    add(biomes[bi].flora);
                    for (const auto& L : biomes[bi].extraFloraLayers) add(L.items);
                    parcelClearMargin = canopyMarginCubes(halves, 4);
                    canopySweepMargin = std::max(8, 2 * parcelClearMargin);
                    canopyMarginSource = "biome pool: " + biomes[bi].name;
                }
            }
        }
        // M5b-1a (L4 runs 14 / 15, measured): a tree's bole is emitted INTO the surface cell - under 11 columns of
        // village 1 the chunks' flora-blind top stood one cube below the generator's surfaceY, and a cleared tree left
        // a pit there; the way graded over the pit (892 where the map, planned on the generator's surface, states 901).
        // The ground under flora is restored to the generator's surface BEFORE the clearing (run 15: after it nothing
        // stands on the pit and it is not found) and before anything is graded. Only columns with something standing
        // directly on the ground are sampled (sampleSurface is the full column). The cells are CLEARED as cells
        // (run 15: removeCube + addCube on a bole's sub-voxel cell left the column as it was), and the result re-read.
        // O21 (a) (the audit's F1 / F4, chain 174 red): SCOPED. Only a MAP site (the map is what is planned on the
        // generator's surface; {"legacy_layout": true} is the layout as built before M5a, untouched), and only a column
        // one cube under the generator's surface whose surface cell is the terrain cube subdivided by
        // a tree (pitUnderFlora below; a micro floor, paving, a fence on ground cut under the generator's surface is not
        // a pit under a tree - such a column is counted as skipped and left as it stands). The top cell takes the generator's own surface material.
        if (mapLots && terrain && chunkManager && chunkManager->getStreamingGenerator() && chunkManager->getStreamingGenerator()->hydrology()) {
            units.push_back({"restoring ground under flora", [chunkManager, ox, oz, W, D, terrainTopAt, isFloraMat, terraceFill]() {
                WorldGenerator* gen = chunkManager->getStreamingGenerator();
                if (!gen) return;
                const auto t0 = std::chrono::steady_clock::now();
                constexpr int M = 8;   // the terraces' skirt (4) and the ways' edges reach past the site rect
                int sampled = 0, skipped = 0, skippedDeep = 0;
                std::vector<glm::ivec3> healedCols;   // (wx, generator surfaceY, wz)
                std::vector<glm::ivec3> clearCells;   // PORTED (voxfound): world cube cells (were per-Chunk local cells)
                Core::StructureResult fill;
                // chain 174 (measured, the rig with flora, the same 11 columns as L4 run 14): the cell under a tree is the
                // terrain cube SUBDIVIDED into 729 micros with 27-189 of them replaced by the tree's. A pit under flora:
                // >= 1 flora voxel in the cell, every other voxel of ONE material, the generator's surface material.
                auto pitUnderFlora = [chunkManager, isFloraMat](const glm::ivec3& wp, const std::string& surfaceMat) {
                    // PORTED (voxfound): the cell's 512 voxels (1/8 m) read by material name. "SOLID (729 micros of
                    // volume)" is "all 512 voxels solid" (typeAt == CUBE). UNVERIFIED on the new world: whether a tree
                    // there replaces voxels of the ground cube at all (the signature was measured on the old store).
                    if (!chunkManager->hasVoxFoundMaterialAt()) return false;
                    if (chunkManager->getVoxelTypeAt(wp) != VoxelLocation::CUBE) return false;
                    // chain 188 (the audit's F4, red): flora MATERIAL alone is not a tree - 81 Log micros with no
                    // terrain in the cell passed "flora > 0" and were cleared. The measured signature is the terrain
                    // cube SUBDIVIDED: the cell is SOLID (729 micros of volume), holds the surface material AND flora.
                    int flora = 0, surf = 0;
                    for (int k = 0; k < 512; ++k) {
                        const std::string m = chunkManager->voxFoundMaterialAt(wp * 8 + glm::ivec3(k >> 6, (k >> 3) & 7, k & 7));
                        if (isFloraMat(m)) ++flora;
                        else if (m == surfaceMat) ++surf;
                        else return false;
                    }
                    return flora > 0 && surf > 0;
                };
                // Rehearsal merge (the first village, lots 4 / 9: main's forge-v2 flora now stands on the site, measured
                // village_terracefix.txt): THE 1/8 m RESTORE. A plant is stamped from its STEM column's ground
                // (floraStemGroundVoxelY); on a slope its bole and root flare then REPLACE the ground voxels of the uphill
                // columns, so the flora-blind ground there reads up to a cube low - a notch the ways were graded into
                // (877 where the map, planned on the generator's ground, states 880). The cube rule below (whole cube, one
                // material) was measured on the old store and never passes here (the ground part-fills its top cell). Per
                // 1/8 m voxel column of a sampled metre column: every tree-matter voxel AT OR UNDER the generator's own top
                // ground voxel (VoxFound::terrainTopVoxel - buildTerrainArea's rule, the map's ground) and at most two
                // metres under it is put back as ground: the material of the first ground voxel under it in the same voxel
                // column, else the generator's surface material. What stands above the ground is not touched.
                std::map<std::pair<int, int>, float> metreGround;
                const std::function<float(int, int)> groundOfMetre = [&metreGround, gen](int mx, int mz) {
                    const auto k = std::make_pair(mx, mz);
                    auto it = metreGround.find(k);
                    if (it == metreGround.end()) it = metreGround.emplace(k, VoxFound::terrainGroundAtMetre(*gen, mx, mz)).first;
                    return it->second;
                };
                constexpr int kV = VoxFound::kVoxelsPerM;
                constexpr int kRestoreDepth = 2 * kV;   // two metres under the ground top (a bole's uphill side, a flare)
                std::vector<std::pair<glm::ivec3, std::string>> groundBack;
                int voxelCols = 0;
                for (int x = -M; x < W + M; ++x)
                    for (int z = -M; z < D + M; ++z) {
                        const int wx = ox + x, wz = oz + z;
                        const int top = terrainTopAt(wx, wz);
                        if (!chunkManager->hasVoxelAt(glm::ivec3(wx, top + 1, wz))) continue;   // bare ground
                        if (!chunkManager->hasVoxFoundMaterialAt() || !chunkManager->voxFoundWrite()) continue;
                        const std::string surfaceMat = gen->sampleSurface(wx, wz).surfaceMat;
                        for (int vx = wx * kV; vx < wx * kV + kV; ++vx)
                            for (int vz = wz * kV; vz < wz * kV + kV; ++vz) {
                                const int t = VoxFound::terrainTopVoxel(groundOfMetre, vx, vz);
                                bool any = false;
                                for (int vy = t; vy >= t - kRestoreDepth; --vy) {
                                    if (!Core::VoxFound::isTreeMatter(chunkManager->voxFoundMaterialAt(glm::ivec3(vx, vy, vz)))) continue;
                                    std::string mat = surfaceMat;
                                    for (int by = vy - 1; by >= t - kRestoreDepth - kV; --by) {
                                        const std::string m = chunkManager->voxFoundMaterialAt(glm::ivec3(vx, by, vz));
                                        if (!m.empty() && !Core::VoxFound::isTreeMatter(m)) { mat = m; break; }
                                    }
                                    groundBack.push_back({glm::ivec3(vx, vy, vz), mat});
                                    any = true;
                                }
                                if (any) ++voxelCols;
                            }
                    }
                const size_t groundVoxels = groundBack.empty() ? 0 : chunkManager->voxFoundWrite()(groundBack, "settlement: ground under flora");
                LOG_INFO_FMT("Settlement", "ground under flora (1/8 m): " << groundBack.size() << " tree voxels under the generator's ground put back as ground over "
                             << voxelCols << " voxel columns (" << groundVoxels << " voxels changed)");
                for (int x = -M; x < W + M; ++x)
                    for (int z = -M; z < D + M; ++z) {
                        const int wx = ox + x, wz = oz + z;
                        const int top = terrainTopAt(wx, wz);
                        if (!chunkManager->hasVoxelAt(glm::ivec3(wx, top + 1, wz))) continue;   // bare ground
                        ++sampled;
                        const auto col = gen->sampleSurface(wx, wz);
                        const int g = col.surfaceY;
                        if (g <= top) continue;
                        // one cell only (every measured pit is one cube deep); anything deeper is left and counted
                        if (g != top + 1) { ++skippedDeep; continue; }
                        if (!pitUnderFlora(glm::ivec3(wx, g, wz), col.surfaceMat)) { ++skipped; continue; }
                        healedCols.push_back(glm::ivec3(wx, g, wz));
                        for (int y = top + 1; y <= g; ++y) {
                            const glm::ivec3 wp(wx, y, wz);
                            clearCells.push_back(wp);
                            Core::VoxelPlacement vp; vp.position = wp;
                            vp.material = (y == g) ? col.surfaceMat : terraceFill; vp.level = Core::VoxelLevel::Cube;
                            fill.voxels.push_back(vp);
                        }
                    }
                // PORTED (voxfound): the whole-cell clear is main's removeVoxels (air over each cube's 8 x 8 x 8 voxels
                // through the write hook; 0 without it). Every cell here passed pitUnderFlora: a whole solid cube.
                if (!clearCells.empty()) Core::StructureGenerator::removeVoxels(chunkManager, clearCells);
                if (!fill.voxels.empty()) Core::StructureGenerator::place(chunkManager, fill);
                int stillLow = 0;
                for (const auto& c : healedCols) if (terrainTopAt(c.x, c.z) != c.y) ++stillLow;
                if (stillLow)
                    LOG_WARN_FMT("Settlement", "ground under flora: " << stillLow << " of " << healedCols.size() << " columns do NOT read the generator's surface after the restore");
                LOG_INFO_FMT("Settlement", "ground under flora: " << healedCols.size() << " columns restored to the generator's surface (" << fill.voxels.size()
                             << " cubes, " << stillLow << " not at the surface on re-read), " << skipped << " one cube under the surface left as they stand (the cell fails the pit rule), " << skippedDeep
                             << " more than one cube under it left as they stand, of "
                             << sampled << " sampled, "
                             << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count() << " ms");
            }});
        }
        if (chunkManager) {
            std::vector<Core::Rect> prects;
            prects.reserve(layout.plots.size());
            for (const auto& pl : layout.plots) prects.push_back(pl.rect);
            // M5c-2 (D58 PROPOSED): a croft is garden / crop / paddock ground - its trees are cleared with the parcels'
            if (mapLots) for (const auto& a : siteMap.areas) if (a.landuse == "croft") prects.push_back(a.rect);
            units.push_back({"clearing parcels",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, prects, ox, oz, terrainTopAt, groundTopAt,
                 parcelClearMargin, nParcelRects = layout.plots.size(), croftRec = res.terrace]() {
                if (!chunkManager) return;
                const int kMargin = parcelClearMargin;    // M0: canopy overhang reach beyond the plot line, derived
                std::set<std::pair<int, int>> seen;
                // M5c-2 (chain 220: the Debug rig carries no flora, so a test cannot count what a croft's clearing
                // removed): two passes - the parcels, then the CROFTS (prects from nParcelRects on) - so the cells the
                // crofts' pass removes are counted on their own. A croft column already cleared by a parcel's margin
                // is the parcel's.
                int cleared = 0;
                for (int pass = 0; pass < 2; ++pass) {
                const size_t columnsBefore = seen.size();
                for (size_t ri = (pass == 0 ? 0 : nParcelRects); ri < (pass == 0 ? std::min(nParcelRects, prects.size()) : prects.size()); ++ri) {
                    const auto& pr = prects[ri];
                    for (int x = ox + pr.x - kMargin; x < ox + pr.x + pr.w + kMargin; ++x)
                        for (int z = oz + pr.z - kMargin; z < oz + pr.z + pr.d + kMargin; ++z) {
                            if (!seen.insert({x, z}).second) continue;
                            (void)terrainTopAt; (void)groundTopAt;   // (the cells went to today's Chunk store)
                        }
                }
                // PORT-TODO(voxfound) [parcel clearing]: the branch gathered, per column, the cells from the flora-blind
                // ground + 1 up to max(raw top, ground + 12) out of the Chunk store and wiped them at every resolution
                // (Chunk::clearCellsBulk + markChunkDirty); for the CROFTS' pass (chain 221) it first counted the cells
                // that actually held a cube / subcube / microcube. The write has an equivalent (removeVoxels /
                // voxFoundClearBoxes); the READ does not: the column's ground must be found FLORA-BLIND, which needs a
                // material read of the switched world (settlementTopScan falls back to `oy` there - clearing from that
                // level would cut terrain). Needs: (1) a flora-blind ground read, (2) an occupied-cell count for the
                // croft record. Until then behaviour is main's (D4 finding): nothing is cleared, and the croft record
                // says so rather than reporting a clear that did not happen.
                const long occupied = 0;
                const int passCleared = 0;
                cleared += passCleared;
                if (pass == 1 && prects.size() > nParcelRects) {
                    LOG_WARN_FMT("Settlement", "croft clearing: NOT PORTED to the voxel foundation - " << occupied << " occupied cells removed (" << passCleared << " cells swept) over " << (seen.size() - columnsBefore)
                                 << " columns the parcels' margins had not taken (" << (prects.size() - nParcelRects) << " crofts)");
                    if (croftRec) { (*croftRec)["croft_cleared_cells"] = occupied; (*croftRec)["croft_swept_cells"] = passCleared; (*croftRec)["croft_cleared_columns"] = seen.size() - columnsBefore; (*croftRec)["croft_clearing_ported"] = false; }
                }
                }
                LOG_INFO_FMT("Settlement", "parcel clearing: " << cleared
                             << " cells over " << seen.size() << " columns (margin "
                             << kMargin << ")");
            }});
        }

        // TERRACE (settlement pre-pass, terrain mode): treat each parcel (structure + its yard) as
        // ONE unit and grade it into the terrain BEFORE any building seats — so the yard is flat,
        // the floor lands flush, and the fence sits on level ground. One PARCEL = one work unit.
        if (terrain && chunkManager) {
            // M5b-1a (L4 run 13): DIAGNOSTIC, off unless PHYXEL_SETTLEMENT_GROUND_CHECK is set (sampleSurface is the
            // full column, ~7 ms each on Release). The map's terraces and way levels are planned on the generator's
            // emitted surface; this counts the columns of the site (+ the skirt) where the CHUNKS, before any terrace,
            // stand elsewhere - flora-blind and raw.
            if (std::getenv("PHYXEL_SETTLEMENT_GROUND_CHECK") && chunkManager->getStreamingGenerator()) {
                units.push_back({"ground check", [chunkManager, ox, oz, W, D, terrainTopAt, groundTopAt]() {
                    WorldGenerator* gen = chunkManager->getStreamingGenerator();
                    if (!gen) return;
                    int n = 0, differ = 0, x0 = INT_MAX, x1 = INT_MIN, z0 = INT_MAX, z1 = INT_MIN, shown = 0;
                    std::map<int, int> hist;
                    for (int x = -4; x < W + 4; ++x)
                        for (int z = -4; z < D + 4; ++z) {
                            ++n;
                            const int chunkTop = terrainTopAt(ox + x, oz + z);
                            const int genTop = gen->sampleSurface(ox + x, oz + z).surfaceY;
                            if (chunkTop == genTop) continue;
                            ++differ; ++hist[chunkTop - genTop];
                            x0 = std::min(x0, x); x1 = std::max(x1, x); z0 = std::min(z0, z); z1 = std::max(z1, z);
                            if (shown < 16) {
                                ++shown;
                                LOG_WARN_FMT("Settlement", "[GROUND-CHECK] local (" << x << "," << z << "): chunks flora-blind " << chunkTop
                                             << ", raw " << groundTopAt(ox + x, oz + z) << "; generator surfaceY " << genTop
                                             << ", naturalGroundAt " << gen->naturalGroundAt(ox + x, oz + z));
                            }
                        }
                    std::string h;
                    for (const auto& [d, c] : hist) h += " " + std::to_string(d) + ":" + std::to_string(c);
                    LOG_WARN_FMT("Settlement", "[GROUND-CHECK] " << differ << " of " << n << " columns differ (chunks - generator, delta:count" << h
                                 << "), local box x " << x0 << ".." << x1 << " z " << z0 << ".." << z1);
                }});
            }
            {   // M5b-2: the record (the parcels are the projection's: one rect each, the conquered subset of the toft)
                int shorter = 0, lost = 0;
                for (const auto& ml : siteMap.lots) {
                    const int d = ml.rect.w * ml.rect.d - ml.parcelArea();
                    if (d > 0) { ++shorter; lost += d; }
                }
                *res.terrace = {{"parcels", layout.plots.size()}, {"slope_weight", std::clamp(p.value("parcel_slope_weight", 4.7f), 0.0f, 100.0f)},
                                {"parcels_shorter", shorter}, {"cells_lost", lost}, {"cut", 0}, {"fill", 0}};
                {   // pm_chain824: WHICH channel cells the planner left out of its terrace model (world cubes)
                    nlohmann::json pc = nlohmann::json::array();
                    for (const auto& c : siteMap.terraceChannelCells) pc.push_back({ox + c.first, oz + c.second});
                    // a STORED map (the generator's): its planner ran in generation's bake - the list is asked of the generator
                    if (siteMap.terraceChannelCells.empty() && p.contains("stored_map") && p["stored_map"].is_object())
                        if (WorldGenerator* bg = chunkManager ? chunkManager->getStreamingGenerator() : nullptr)
                            if (const WorldForgePlan* wfp = bg->worldForge())
                                for (const auto& st : wfp->sites())   // the site whose rect this build's is (a site's x, z is its centre)
                                    if (st.pos.x - st.width / 2 == ox && st.pos.y - st.depth / 2 == oz) {
                                        for (const auto& c : bg->siteTerraceChannelCells(st.id)) pc.push_back({c.x, c.y});
                                        break;
                                    }
                    (*res.terrace)["planner_channel_cells"] = pc;
                    (*res.terrace)["channel_cells_left_list"] = nlohmann::json::array();
                }
                if (mapLots) {   // M5c-2: the crofts as planned (their ground is NOT graded - no terrace unit reads them)
                    int nCrofts = 0, croftCells = 0;
                    for (const auto& a : siteMap.areas) if (a.landuse == "croft") { ++nCrofts; croftCells += a.rect.w * a.rect.d; }
                    (*res.terrace)["crofts"] = nCrofts; (*res.terrace)["croft_cells"] = croftCells;
                    LOG_INFO_FMT("Settlement", "crofts: " << nCrofts << " planned over " << croftCells << " cells (cleared with the parcels, not graded, fenced on three sides)");
                }
                if (mapLots)
                    LOG_INFO_FMT("Settlement", "parcels: " << shorter << " of " << siteMap.lots.size() << " shorter than their toft (" << lost
                                 << " cells left natural), lambda_s " << (*res.terrace)["slope_weight"].get<float>());
            }
            for (size_t pi = 0; pi < layout.plots.size(); ++pi) {
                const Core::Rect pr = layout.plots[pi].rect;   // by value into the unit
                const std::string ph = "terracing parcel " + std::to_string(pi + 1) + "/" +
                                       std::to_string(layout.plots.size());
                units.push_back({ph, [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, pr, ox, oz, oy, terrainTopAt, groundTopAt,
                                      terraceTop, terraceFill, terraceP = res.terrace]() {
                    if (!chunkManager) return;
                    const int SK = 4;             // skirt width blending plot grade -> natural
                    const int px0 = ox + pr.x, pz0 = oz + pr.z, pw = pr.w, pd = pr.d;
                    // M5b-2 (closes O21 d): THE terrace rule - Core::planParcelTerrace, the function the planner
                    // calls for its own ground (the median over the parcel, the skirt ramping one cube a cell)
                    // M6-8c (pm_chain739.txt, chain 748): where generation benched the ways, the terrace is planned on the
                    // ground WITHOUT that bench (the same grade as the ungated world) and leaves the ways' cells alone -
                    // else it fills a benched street back up to the terrace and the paver cuts it out again
                    WorldGenerator* wayGen = chunkManager->getStreamingGenerator();
                    if (wayGen && !wayGen->wayGateOn()) wayGen = nullptr;
                    const std::function<int(int, int)> terracePlanTop = wayGen ? std::function<int(int, int)>([wayGen](int x, int z) { return wayGen->topCubeBeforeWaysAt(x, z); })
                                                                              : std::function<int(int, int)>(terrainTopAt);
                    const Core::ParcelTerrace tplan = Core::planParcelTerrace(Core::Rect{px0, pz0, pw, pd}, SK, terracePlanTop);
                    if (!tplan.ok) return;
                    std::vector<glm::ivec3> tcut;
                    Core::StructureResult tfill;
                    WorldGenerator* channelGen = chunkManager->getStreamingGenerator();
                    long channelCellsLeft = 0;
                    auto addT = [&](int x, int y, int z, const char* mat) {
                        Core::VoxelPlacement vp; vp.position = glm::ivec3(x, y, z);
                        vp.material = mat; vp.level = Core::VoxelLevel::Cube;
                        tfill.voxels.push_back(vp);
                    };
                    for (const auto& tc : tplan.cells) {
                            const int x = tc.x, z = tc.z, target = tc.target;
                            // cur stays RAW (flora-inclusive): everything above the graded target —
                            // including a tree on the parcel — is cleared by the cut loop.
                            const int cur = groundTopAt(x, z);
                            if (target == cur) continue;
                            if (wayGen && wayGen->wayBenchAt(x, z) != INT_MIN) continue;   // the way's cell: generation's bench stands
                            // O70 / D98 (pm_chain804.txt): a creek or river CHANNEL's column is not terraced - filling it
                            // dams the creek (WorldForge shapes ground, it does not touch water)
                            if (channelGen && channelGen->sampleSurface(x, z).riverOrder > 0) {
                                ++channelCellsLeft;
                                if (terraceP && terraceP->contains("channel_cells_left_list")) (*terraceP)["channel_cells_left_list"].push_back({x, z});   // pm_chain824
                                continue;
                            }
                            for (int y = target + 1; y <= cur; ++y) tcut.push_back(glm::ivec3(x, y, z));
                            // Rehearsal merge (the first village, lots 4 / 9 / 10 - main's forge-v2 flora now stands on the
                            // site): `cur` is the RAW top, so a tree on a column whose GROUND is already the target made the
                            // column "differ" and the resurface below replaced the ground's part-filled top cell (the 1/8 m
                            // world's ground stands part-way up it) with a whole cube - the ground under every tree rose up to
                            // 8 micro and the ways paved over it stood off the map's levels. Where the flora-blind ground IS
                            // the target only the tree above it is cut (the line above), as on the same column with no tree.
                            const int ground = terrainTopAt(x, z);
                            if (ground == target) continue;
                            // and the fill starts on the GROUND, not on a tree's top (cur == ground without flora: unchanged)
                            for (int y = std::min(cur, ground) + 1; y < target; ++y) addT(x, y, z, terraceFill.c_str());   // M0: biome subsurface
                            tcut.push_back(glm::ivec3(x, target, z));   // resurface graded top
                            addT(x, target, z, terraceTop.c_str());    // M0: biome surface
                        }
                    if (!tcut.empty())         Core::StructureGenerator::removeVoxels(chunkManager, tcut);
                    if (!tfill.voxels.empty()) Core::StructureGenerator::place(chunkManager, tfill);
                    LOG_INFO_FMT("Settlement", "terrace: parcel graded (cut " << tcut.size()
                                 << ", fill " << tfill.voxels.size() << ")");
                    if (terraceP) {   // M5b-2
                        (*terraceP)["cut"] = terraceP->value("cut", 0L) + static_cast<long>(tcut.size());
                        (*terraceP)["fill"] = terraceP->value("fill", 0L) + static_cast<long>(tfill.voxels.size());
                        (*terraceP)["channel_cells_left"] = terraceP->value("channel_cells_left", 0L) + channelCellsLeft;   // O70 / D98
                    }
                }});
            }
            // (A REGIONAL chunk physics pass ran here after all parcels; today's chunk physics went with D4.)
        }

        nlohmann::json queued = nlohmann::json::array();
        // Building units are collected separately and appended AFTER the street/fence/prop units:
        // paving must run first (spur anchors sample ground — a built wall would read as terrain).
        std::vector<WorkUnit> buildingUnits;
        std::vector<glm::ivec3> doorCenters;  // per-building path anchor (footprint centre at seated ground)
        std::vector<glm::ivec4> bFoot;        // per-building footprint (x,z,w,d) — paths must not pave under it (V7)
        std::vector<int> lotToPlot;           // M0: lot index -> plot index (failed lots get no dressing)
        std::vector<WorkUnit> postBuildUnits; // M0: lot dressing (spurs/paths, fences, props) runs AFTER the lots exist
        for (size_t i = 0; i < buildings.size(); ++i) {
            const auto& b = buildings[i];
            const int plotX = ox + b.footprint.x, plotZ = oz + b.footprint.z;
            const int plotW = b.footprint.w, plotD = b.footprint.d;
            // terrain mode: seat each house on its LOCAL ground (top voxel at the footprint centre) so
            // it adapts to the hill, not the flat base Y. (Flush cut/fill is a Phase 2 follow-up.)
            // `seat_flat` (debug/test, default off): force base-Y seating even in terrain mode, so the
            // terrain-BLIND red baseline for the seating invariant is REPRODUCIBLE (verify_terrain_seating.py
            // --seat-flat). This isolates the seating variable: same buildable plots, only `by` changes.
            // Deterministic per-building variation: typology + style (material/roof) + footprint shape.
            // Main-street mode pins the ASSIGNED typology (the plot was sized from it); style/shape
            // still vary per plot.
            // M5a audit E1 (2026-11-05): a MAP lot pins its typology too - the cluster tier drew from the mix
            // cycle and built three of five croft lots as longhouses and a hall house squeezed into 6 x 8
            // (TheQueuedBuildingsAreTheMapsLots, red on chain 69)
            const auto variantMix =
                (mainStreetMode || mapLots) ? std::vector<std::string>{b.typology} : mix;
            Core::BuildingVariant var =
                Core::pickBuildingVariant(static_cast<int>(i), variantMix, styles, varietySeed);
            // M5b-1a (D49): a map lot is built in the style the MAP states (the same draw, pinned at plan time)
            const Core::MapLot* mlot = (mapLots && i < siteMap.lots.size()) ? &siteMap.lots[i] : nullptr;
            if (mlot && !mlot->style.empty()) var.style = mlot->style;
            // M3 repair-then-refuse: the plan-time FALLBACK variant for this lot — a
            // salted re-pick (different typology/style/shape where the mix allows) the
            // work unit tries once if the first variant's build REFUSES at a forge gate.
            const Core::BuildingVariant var2 = Core::pickBuildingVariant(
                static_cast<int>(i) + 7919, variantMix, styles, varietySeed);
            // Natural footprint from the typology canon: long axis = bays * bay_length, short axis =
            // width_max; oriented along the plot's longer side, clamped to the plot, then CENTRED.
            // (Main-street mode: b.footprint IS the natural, street-oriented footprint already —
            // planMainStreetLayout sized the plot from the typology, so no resize here.)
            auto naturalRect = [&](const Core::BuildingVariant& v) {
                int w = plotW, d = plotD;
                if (!mainStreetMode && !mapLots) {   // a map lot's footprint IS the typology's natural, oriented size
                    if (const Core::RoomProgram* rp = roomReg.get(v.typology, era)) {
                        const Core::NaturalFootprint nf = Core::naturalFootprintOf(*rp);   // M5b-1: one derivation
                        const int natLong = nf.longU, natShort = nf.shortU;
                        if (plotW >= plotD) { w = natLong; d = natShort; }
                        else                { w = natShort; d = natLong; }
                        w = std::min(std::max(1, w), plotW);
                        d = std::min(std::max(1, d), plotD);
                    }
                }
                // centre the building in its plot
                return std::array<int, 4>{w, d, plotX + (plotW - w) / 2, plotZ + (plotD - d) / 2};
            };
            const auto [bw, bd, bx, bz]     = naturalRect(var);
            const auto [bw2, bd2, bx2, bz2] = naturalRect(var2);
            // Terrain seating happens INSIDE the building unit (post-terrace units); this value
            // is the PLAN estimate used for path anchors + the response echo.
            const int by = (terrain && !seatFlat)
                ? terrainTopAt(bx + bw / 2, bz + bd / 2)
                : oy;
            const bool seatInUnit = terrain && !seatFlat;
            // M5b-1 (chain 101, DESIGN DECISION): a MAP lot fronting a way is built at the WAY'S level at its door - the
            // door-approach cell beyond the lot rect's front edge (the planner's lotDoorApproach), read from the ways
            // unit's paved stamp at seat time. The natural ground stays the seat where no paving lies there.
            glm::ivec2 approachCell(INT_MIN, INT_MIN);
            glm::ivec2 approachNormal(0, 0);   // the door's outward normal (chain 112: the seat walks it from the door)
            if (mapLots && i < msl.assigned.size()) {
                const auto& ap = msl.assigned[i];
                const int afx = ap.footprint.x, afz = ap.footprint.z, afw = ap.footprint.w, afd = ap.footprint.d;
                switch (ap.streetSide) {
                    case 'N': approachCell = {afx + afw / 2, ap.plot.rect.z1()}; approachNormal = {0, 1}; break;
                    case 'S': approachCell = {afx + afw / 2, ap.plot.rect.z - 1}; approachNormal = {0, -1}; break;
                    case 'E': approachCell = {ap.plot.rect.x1(), afz + afd / 2}; approachNormal = {1, 0}; break;
                    case 'W': approachCell = {ap.plot.rect.x - 1, afz + afd / 2}; approachNormal = {-1, 0}; break;
                    default: break;
                }
                if (approachCell.x != INT_MIN) approachCell += glm::ivec2(ox, oz);
            }
            // Street-facing front hint (OpeningsLayoutTest.FrontHint*): the entrance wall faces
            // the plot's street side. The building rect is axis-aligned in settlement coords, so
            // 'S' (street at -z) = its local z0 wall, etc. No street (terrain mode) = no hint.
            std::string front;
            const char fside = (mainStreetMode || (mapLots && i < msl.assigned.size()))
                ? msl.assigned[i].streetSide   // explicit: the side this plot ABUTS its way (the map, M5a) / the main street
                : ((b.plotIndex >= 0 && b.plotIndex < (int)layout.plots.size())
                       ? Core::streetSideForPlot(layout, layout.plots[b.plotIndex].rect)
                       : (char)0);
            switch (fside) {
                case 'S': front = "z0"; break;
                case 'N': front = "z1"; break;
                case 'W': front = "x0"; break;
                case 'E': front = "x1"; break;
                default: break;
            }
            // M5b-1a (increment B): the door is the MAP's - the planner predicted it with the forge's own autofill
            // (predictLotDoor); the realizer no longer predicts it. The block below stays ONLY for a map whose lot
            // carries no door (no room program at plan time).
            glm::ivec2 mapDoor(INT_MIN, INT_MIN), mapDoorN(0, 0);
            if (mlot && mlot->hasDoor) {
                mapDoor = {ox + mlot->doorX, oz + mlot->doorZ}; mapDoorN = {mlot->doorNX, mlot->doorNZ};
                approachCell = mapDoor + mapDoorN * 2;
                approachNormal = mapDoorN;
            }
            if (mapLots && approachCell.x != INT_MIN && mapDoor.x == INT_MIN) {
                // M5b-1 (chain 109, after the front hint): the DOOR is not always at the frontage's midpoint (a hall house's cross-passage door
                // sits at the hall / service boundary, four cells from it) and a way can climb 17 micro along one
                // frontage; the autofill is deterministic in (typology, footprint, front, the position seed), so the
                // door's wall cell is PREDICTED here exactly as the forge will place it, and the way is read at its
                // approach (two cells out along the normal). The midpoint stays the fallback.
                if (const Core::RoomProgram* rp = roomReg.get(var.typology, era)) {
                    Core::BuildingProgram pp;
                    pp.name = var.typology; pp.typology = var.typology; pp.footprintW = bw; pp.footprintD = bd;
                    pp.substructure = "slab"; pp.front = front;
                    Core::ProgStory st; st.height = 3; pp.stories.push_back(st);
                    const unsigned seed = (static_cast<unsigned>(bx) * 73856093u) ^ (static_cast<unsigned>(bz) * 19349663u) ^ 0x9e3779b9u;
                    if (Core::autofillRoomLayout(pp, seed ? seed : 1u, rp) && !pp.stories.empty()) {
                        const Core::ProgPortal* door = nullptr; bool onFront = false;
                        for (const auto& po : pp.stories[0].portals) {
                            if (po.kind != "door" || (po.a != "exterior" && po.b != "exterior")) continue;
                            const bool f = (front == "x0" && po.px == 0) || (front == "x1" && po.px == bw) || (front == "z0" && po.pz == 0) || (front == "z1" && po.pz == bd);
                            if (!door || (f && !onFront)) { door = &po; onFront = f; }
                        }
                        if (door) {
                            glm::ivec2 wall, nrm;
                            const int mid = (std::max(1, door->width) - 1) / 2;   // M5f-3b: the middle of a wide entrance
                            if (door->px == 0)       { wall = {bx, bz + door->pz + mid}; nrm = {-1, 0}; }
                            else if (door->px == bw) { wall = {bx + bw - 1, bz + door->pz + mid}; nrm = {1, 0}; }
                            else if (door->pz == 0)  { wall = {bx + door->px + mid, bz}; nrm = {0, -1}; }
                            else                     { wall = {bx + door->px + mid, bz + bd - 1}; nrm = {0, 1}; }
                            approachCell = wall + nrm * 2;
                            approachNormal = nrm;
                        }
                    }
                }
            }
            auto makeBp = [&](const Core::BuildingVariant& v, int w, int d, int x, int z) {
                nlohmann::json bpj = nlohmann::json{
                    {"schema", "v2"}, {"type", "house"}, {"style", v.style}, {"typology", v.typology},
                    {"period", era}, {"room_program", roomProgramPath},   // M0: the era reaches every building
                    {"footprint_shape", v.footprintShape}, {"front", front},
                    {"position", {{"x", x}, {"y", by}, {"z", z}}},
                    {"footprint", nlohmann::json::array({w, d})},
                    {"substructure", "slab"},
                    {"stories", nlohmann::json::array({nlohmann::json{{"height", 3}}})},
                    {"allow_ungrounded", allowUngrounded}   // settlement gate already ran
                };
                if (!roomProgramPack.empty()) bpj["room_program_pack"] = roomProgramPack;   // M5f-1: the era's pack reaches the forge
                return bpj;
            };
            nlohmann::json bp  = makeBp(var, bw, bd, bx, bz);
            nlohmann::json bp2 = makeBp(var2, bw2, bd2, bx2, bz2);
            // [no-frozen-engine] one building = one work unit calling the SAME v2 pipeline the
            // build_structure command uses (no queue-push: the whole queue drains in ONE frame,
            // which is exactly the freeze this replaces). Terrain seating re-samples the graded
            // ground at RUN time (terrace units precede building units).
            // M3: a REFUSED build (forge gate) re-rolls the lot ONCE with the fallback
            // variant; a second refusal leaves the lot honestly EMPTY and records it in
            // plan.lotFailures — a broken building never ships.
            const std::string ph = "building " + std::to_string(i + 1) + "/" +
                                   std::to_string(buildings.size());
            buildingUnits.push_back({ph, [chunkManager, placedObjectManager, objectTemplateManager,
                                          locationRegistry, npcManager, pushUndo, addPointLight, keepClear,
                                          itemPropManager, hostDeps = deps, bp, bp2, seatInUnit,
                                          bw, bd, bw2, bd2, oy, lotFailures = res.lotFailures,
                                          lotIndex = static_cast<int>(i), approachCell, approachNormal, sharedStamp, sharedPadOffset, seats = res.seats, builtDoors = res.builtDoors, mapDoor, mapDoorN, noReroll = (mlot != nullptr), mapPadY = (mlot && mlot->hasSeat) ? mlot->padY : INT_MIN,
                                          mapWayLevel = (mlot && mlot->hasSeat) ? mlot->wayLevel : INT_MIN,
                                          typ1 = var.typology, typ2 = var2.typology,
                                          sharedFrontDoors, sharedBuilt]() mutable {
                if (!chunkManager) return;
                auto seat = [&](nlohmann::json& p, int w, int d) {
                    if (!seatInUnit) return;
                    const int cx = p["position"].value("x", 0) + w / 2;
                    const int cz = p["position"].value("z", 0) + d / 2;
                    const int natural = settlementTopScan(chunkManager, oy, cx, cz, /*floraBlind=*/true);
                    p["position"]["y"] = natural;
                    // M5b-1 (chain 101): the way's standing level at the door approach - the highest paved surface
                    // among the stamp's columns in the approach cell (then its 8 neighbours, nearest ring first)
                    if (approachCell.x != INT_MIN && sharedStamp && !sharedStamp->empty()) {
                        int wayTop = INT_MIN; glm::ivec2 at(INT_MIN, INT_MIN);
                        // chain 112: the cell the walker steps from INTO the doorway comes first - the way's paving can
                        // step 10 micro across its own width at a junction (1368 one cell out, 1378 two cells out: three
                        // neighbours on one street seated two cells out stood 12 above the cell at their door)
                        if (approachNormal.x != 0 || approachNormal.y != 0) {
                            const glm::ivec2 wall = approachCell - approachNormal * 2;
                            for (int k = 1; k <= 3 && wayTop == INT_MIN; ++k) {
                                const glm::ivec2 c = wall + approachNormal * k;
                                // chain 114: the way can step INSIDE the cell at the door (1368 on the door's axis, 1377 at
                                // its far edge): the centre column is the walker's level (the gate's convention), the
                                // lowest stamped column when the centre is not stamped
                                int centre = INT_MIN, lowest = INT_MAX;
                                for (const auto& st : *sharedStamp) {
                                    if (st.x < c.x * 9 || st.x >= c.x * 9 + 9 || st.z < c.y * 9 || st.z >= c.y * 9 + 9) continue;
                                    if (st.x == c.x * 9 + 4 && st.z == c.y * 9 + 4) centre = st.w;
                                    lowest = std::min(lowest, st.w);
                                }
                                if (centre != INT_MIN) { wayTop = centre; at = c; }
                                else if (lowest != INT_MAX) { wayTop = lowest; at = c; }
                            }
                        }
                        for (int r = 0; r <= 1 && wayTop == INT_MIN; ++r)
                            for (int dz = -r; dz <= r; ++dz) for (int dx = -r; dx <= r; ++dx) {
                                if (std::max(std::abs(dx), std::abs(dz)) != r) continue;
                                const int ax = approachCell.x + dx, az = approachCell.y + dz;
                                for (const auto& c : *sharedStamp)
                                    if (c.x >= ax * 9 && c.x < ax * 9 + 9 && c.z >= az * 9 && c.z < az * 9 + 9 && c.w > wayTop) { wayTop = c.w; at = {ax, az}; }
                            }
                        if (wayTop != INT_MIN) {
                            // threshold = pad * 9 + offset: the style's own (computed at plan time, above); the measured
                            // value is only the CHECK in Plan::seats
                            const std::string styleName = p.value("style", std::string());
                            const int kThresholdAbovePad = sharedPadOffset->count(styleName) ? sharedPadOffset->at(styleName) : 12;
                            constexpr int kStepUp = 4;
                            const int stampPadY = Core::padCubeForStreet(wayTop + 1, kThresholdAbovePad, kStepUp);
                            // M5b-1a (increment C): the MAP states the pad (the planner ran the paver's own plan over its
                            // own ground); what the stamp reads here is the CHECK, recorded in Plan::seats
                            const int padY = (mapPadY != INT_MIN) ? mapPadY : stampPadY;
                            if (mapPadY != INT_MIN && (mapPadY != stampPadY || mapWayLevel != wayTop + 1))
                                LOG_WARN_FMT("Settlement", "seat DISAGREES: " << p.value("typology", std::string("?")) << ": the map states way level "
                                             << mapWayLevel << " -> pad y " << mapPadY << ", the paving stamp reads " << (wayTop + 1) << " -> pad y "
                                             << stampPadY << " (the pad given is the map's)");
                            p["seat_stamp_pad_y"] = stampPadY;
                            p["position"]["y"] = padY;
                            p["pad_y"] = padY;   // the forge's prepare_pad levels the footprint HERE (else the terrain median)
                            p["seat_way_level"] = wayTop + 1;               // M5b-1a: the record (Plan::seats)
                            p["seat_offset_used"] = kThresholdAbovePad;
                            LOG_INFO_FMT("Settlement", "seat: " << p.value("typology", std::string("?")) << " @" << p["position"].value("x", 0) << ","
                                         << p["position"].value("z", 0) << " at the way's level: paved surface " << wayTop << " at (" << at.x << "," << at.y
                                         << ") -> pad y " << padY << " (natural " << natural << ")");
                        }
                    }
                    // a seat the MAP states where the stamp read nothing: the map still decides
                    if (mapPadY != INT_MIN && !p.contains("pad_y")) {
                        p["position"]["y"] = mapPadY;
                        p["pad_y"] = mapPadY;
                        const std::string styleName = p.value("style", std::string());
                        p["seat_offset_used"] = sharedPadOffset->count(styleName) ? sharedPadOffset->at(styleName) : 12;
                        LOG_INFO_FMT("Settlement", "seat: " << p.value("typology", std::string("?")) << " at the MAP's pad y " << mapPadY
                                     << " (the paving stamp read nothing at its door)");
                    }
                };
                // M0: ONE mapping from the settlement's deps to a building's (Deps::structureDeps). It carries main's
                // canvasSink (F7.12: each house's shell into the switched world) - see structureDeps().
                Core::StructureBuildService::Deps deps = hostDeps.structureDeps();
                auto recordDoor = [&](const nlohmann::json& res, const nlohmann::json& prog, int w, int d) {
                    const int x = prog["position"].value("x", 0), z = prog["position"].value("z", 0);
                    if (!res.contains("locations") || !res["locations"].is_array()) return;
                    for (const auto& L : res["locations"]) {
                        const auto& P = L["position"];
                        FrontDoor fd{glm::ivec3(static_cast<int>(std::floor(P.value("x", 0.0f))),
                                                static_cast<int>(std::floor(P.value("y", 0.0f))),
                                                static_cast<int>(std::floor(P.value("z", 0.0f)))),
                                     glm::ivec4(x, z, w, d),
                                     res.value("floor_top_micro", -1),
                                     prog.value("typology", std::string("?")),
                                     res.value("rooms", nlohmann::json::array())};
                        if (L.contains("door") && L["door"].is_object()) {   // M5b-1: the forge's door
                            const auto& D = L["door"];
                            fd.hasDoor = true;
                            fd.door = {D.value("x", 0), D.value("z", 0)};
                            fd.normal = {D.value("nx", 0), D.value("nz", 0)};
                        }
                        fd.padY = prog.value("pad_y", prog["position"].value("y", INT_MIN));
                        if (builtDoors) {
                            nlohmann::json bd = {{"lot", lotIndex}, {"typology", prog.value("typology", std::string("?"))}};
                            if (fd.hasDoor) { bd["door"] = {fd.door.x, fd.door.y}; bd["normal"] = {fd.normal.x, fd.normal.y}; }
                            builtDoors->push_back(std::move(bd));
                        }
                        // D48: the forge's door is not the map's - the pad and the approach were planned for another door.
                        // The building already stands (the door is known only once it is built); the lot is RECORDED as
                        // failed, with both doors.
                        if (mapDoor.x != INT_MIN && (!fd.hasDoor || fd.door != mapDoor || fd.normal != mapDoorN)) {
                            LOG_WARN_FMT("Settlement", "lot " << lotIndex << " (" << prog.value("typology", std::string("?")) << "): DOOR MISMATCH - the map states ("
                                         << mapDoor.x << "," << mapDoor.y << ") n (" << mapDoorN.x << "," << mapDoorN.y << "), the forge cut ("
                                         << fd.door.x << "," << fd.door.y << ") n (" << fd.normal.x << "," << fd.normal.y << ")" << (fd.hasDoor ? "" : " [no door recorded]"));
                            if (lotFailures)
                                lotFailures->push_back({{"lot", lotIndex}, {"typology", prog.value("typology", std::string("?"))},
                                                        {"error", "door mismatch: the forge's door differs from the map's"}, {"built", true},
                                                        {"map_door", {mapDoor.x, mapDoor.y, mapDoorN.x, mapDoorN.y}},
                                                        {"forge_door", fd.hasDoor ? nlohmann::json::array({fd.door.x, fd.door.y, fd.normal.x, fd.normal.y}) : nlohmann::json()}});
                        }
                        if (fd.padY != INT_MIN && fd.thresholdMicro >= 0 && prog.contains("pad_y")) {
                            if (seats)
                                seats->push_back({{"lot", lotIndex}, {"typology", prog.value("typology", std::string("?"))},
                                                  {"style", prog.value("style", std::string())}, {"pad_y", fd.padY},
                                                  {"way_level", prog.value("seat_way_level", INT_MIN)},
                                                  {"offset_used", prog.value("seat_offset_used", INT_MIN)},
                                                  {"threshold", fd.thresholdMicro}, {"offset_measured", fd.thresholdMicro - fd.padY * 9},
                                                  {"stamp_pad_y", prog.value("seat_stamp_pad_y", INT_MIN)}, {"map_pad_y", mapPadY}, {"map_way_level", mapWayLevel}});
                        }
                        sharedFrontDoors->push_back(fd);
                        break;   // one front door per building
                    }
                };
                // REHEARSAL (run R9): a built building's reply goes to the host (the sink's structure registry takes its
                // lights / props / fixtures, as the editor's build_structure route does), and what the 1/8 m furnish
                // produced is logged per lot - run R8 had no furnish line because the flag was never passed down.
                auto builtReply = [&](const nlohmann::json& res, const nlohmann::json& prog) {
                    if (hostDeps.canvasBuilt) hostDeps.canvasBuilt(res);
                    if (!res.contains("furnish_grid8") || !res["furnish_grid8"].is_object()) return;
                    const auto& fg = res["furnish_grid8"];
                    auto sizeOf = [&fg](const char* k) { return fg.contains(k) && fg[k].is_array() ? fg[k].size() : size_t(0); };
                    LOG_INFO_FMT("Settlement", "lot " << lotIndex << " (" << prog.value("typology", std::string("?")) << ") furnished on 1/8 m: "
                                 << sizeOf("pieces") << " pieces (" << fg.value("voxels", size_t(0)) << " voxels, " << fg.value("refused_cells", size_t(0))
                                 << " cells refused over the shell), " << sizeOf("fixtures") << " fixture records, " << sizeOf("props") << " item props, "
                                 << sizeOf("lights") << " lights, " << sizeOf("unplaced") << " unplaced, " << sizeOf("no_grid8_template")
                                 << " without a 1/8 m template, structure_id " << res.value("structure_id", -1));
                };
                seat(bp, bw, bd);
                const auto res1 = Core::StructureBuildService::buildV2(bp, deps);
                if (!res1.contains("error")) { ++*sharedBuilt; recordDoor(res1, bp, bw, bd); builtReply(res1, bp); return; }
                if (noReroll) {
                    // D49: a map lot pins its typology AND style - there is no other variant to try
                    LOG_WARN_FMT("Settlement", "lot " << lotIndex << " (" << typ1 << ") refused: " << res1["error"].dump()
                                 << " - a map lot has no re-roll (D49); lot left EMPTY (recorded)");
                    if (lotFailures)
                        lotFailures->push_back({{"lot", lotIndex}, {"typology", typ1}, {"retry_typology", ""},
                                                {"error", res1.value("error", std::string())},
                                                {"retry_error", "no re-roll for a map lot (D49)"}});
                    return;
                }
                LOG_WARN_FMT("Settlement", "lot " << lotIndex << " (" << typ1 << ") refused: "
                             << res1["error"].dump() << " — re-rolling the variant");
                seat(bp2, bw2, bd2);
                const auto res2 = Core::StructureBuildService::buildV2(bp2, deps);
                if (!res2.contains("error")) { ++*sharedBuilt; recordDoor(res2, bp2, bw2, bd2); builtReply(res2, bp2); return; }
                LOG_WARN_FMT("Settlement", "lot " << lotIndex << " re-roll (" << typ2
                             << ") ALSO refused: " << res2["error"].dump()
                             << " — lot left EMPTY (recorded)");
                if (lotFailures)
                    lotFailures->push_back({{"lot", lotIndex}, {"typology", typ1},
                                            {"retry_typology", typ2},
                                            {"error", res1.value("error", std::string())},
                                            {"retry_error", res2.value("error", std::string())}});
            }});
            queued.push_back({{"plot", b.plotIndex}, {"period", era}, {"position", {{"x", bx}, {"y", by}, {"z", bz}}},
                              {"footprint", nlohmann::json::array({bw, bd})},
                              {"typology", var.typology}, {"style", var.style}, {"shape", var.footprintShape}});
            doorCenters.push_back(glm::ivec3(bx + bw / 2, by, bz + bd / 2));  // path anchor
            bFoot.push_back(glm::ivec4(bx, bz, bw, bd));                      // footprint for path masking (V7)
            lotToPlot.push_back(b.plotIndex);
        }
        LOG_INFO_FMT("Settlement", "build_settlement: " << layout.plots.size() << " plots, "
                     << buildings.size() << " buildings queued (" << layout.streets.size() << " streets)");

        // CIRCULATION: main-street settlements pave the STREET NETWORK as real geometry (StreetPaver
        // #39 slice 2 — full-width graded streets + a spur per front door, tier material, CUT columns
        // honored); cluster/legacy terrain settlements keep the door-to-door MST ribbon (3c).
        nlohmann::json pathsJson = nlohmann::json::object();
        const Core::AgentBox abox;  // defaults match the engine character (step-up 4 micro)
        // micro <-> cube helpers + the microcube stamper, shared by street paving, the MST ribbon,
        // and the fences. Walkable surface micro = top FACE of the highest solid cube = (cube+1)*9.
        // NOTE: all helpers below capture BY VALUE — they are copied into work units that
        // outlive this handler's stack frame.
        auto fl9 = [](int v) { return v >= 0 ? v / 9 : -((-v + 8) / 9); };
        auto rem9 = [](int v) { int r = v % 9; return r < 0 ? r + 9 : r; };
        auto surfMicro = [terrainTopAt](int wx, int wz) { return (terrainTopAt(wx, wz) + 1) * 9; };
        auto groundMicro = [surfMicro, fl9](int mx, int mz) { return surfMicro(fl9(mx), fl9(mz)); };
        // [no-frozen-engine] BULK micro emit: collect placements into a StructureResult and let
        // StructureGenerator::place() write them (direct chunk writes, bulk-deferred collision,
        // dirty-marked remesh) instead of the per-voxel addMicrocubeWithMaterial wrapper — the
        // wrapper made the city's 268k-column paving take 181 s on the main thread.
        auto emitMicro = [fl9, rem9](Core::StructureResult& out, int mx, int my, int mz,
                             const std::string& mat) {
            Core::VoxelPlacement vp;
            vp.level = Core::VoxelLevel::Microcube;
            vp.position = glm::ivec3(fl9(mx), fl9(my), fl9(mz));
            const int rx = rem9(mx), ry = rem9(my), rz = rem9(mz);
            vp.subcubePos = glm::ivec3(rx / 3, ry / 3, rz / 3);
            vp.microcubePos = glm::ivec3(rx % 3, ry % 3, rz % 3);
            vp.material = mat;
            out.voxels.push_back(vp);
        };
        std::set<std::pair<int, int>> pavedCols;   // CUBE columns actually PAVED — fences gap here (V1)

        if ((mainStreetMode || mapLots) && chunkManager) {
            if (mapLots) {
            // M5b-1 (the design check's item 3a): ONE paver for every map way at its width - the hamlet's paths and
            // the street tiers' routed primary and lanes alike (Core::planWayPaving: each leg graded along its centre
            // line, LEVEL across the width, a capsule round diagonal legs); the same applier as the legacy street
            // unit, so the door spurs, the sweep and the fences' straddle rule read the same shared columns.
            units.push_back({"grading + paving ways",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, tierStreetMat = tierP->street.material, mapRibbons, mapFoot, mapPlazas,
                 groundMicro, groundTopAt, fl9, emitMicro, abox, oy, pathsJsonP, sharedPaved, sharedRoadBand, sharedStamp, sharedSides, fordCells, gullySite, gullyNatural, gullyCreek]() {
            if (!chunkManager) return;
            const auto waysT0 = std::chrono::steady_clock::now();   // run r8 (c): the whole unit's cost, measured
            auto& pathsJson = *pathsJsonP;
            auto& pavedCols = *sharedPaved;
            if (*gullyNatural && *gullyCreek) {
                // round the WAYS themselves (each leg's box + half the width + 1): a way's end disc reaches past the site's
                // edge. (the audit of D73) A LOW cell alone is not a gully - an arriving road's cut or a terrace is low too:
                // a ford cell is a low cell CONNECTED, through low cells near the ways (8-neighbour), to a cell the ford
                // rule calls a fordable creek.
                std::set<std::pair<int, int>> low, seen, taken;
                std::vector<std::pair<int, int>> front;
                WorldGenerator* floodGen = chunkManager->getStreamingGenerator();
                if (floodGen && !floodGen->wayGateOn()) floodGen = nullptr;
                for (const auto& rb : mapRibbons)
                    for (size_t k = 0; k + 1 < rb.cells.size(); ++k) {
                        const int m = rb.widthCubes / 2 + 1;
                        const int x0 = std::min(rb.cells[k].x, rb.cells[k + 1].x) - m, x1 = std::max(rb.cells[k].x, rb.cells[k + 1].x) + m;
                        const int z0 = std::min(rb.cells[k].y, rb.cells[k + 1].y) - m, z1 = std::max(rb.cells[k].y, rb.cells[k + 1].y) + m;
                        for (int wz = z0; wz <= z1; ++wz) for (int wx = x0; wx <= x1; ++wx) {
                            if (!seen.insert({wx, wz}).second) continue;
                            // pm_chain820: on a way-gated world the live ground under a way is generation's BENCH - not a
                            // gully. Where generation benched the column, the flood reads the ground without the bench.
                            int liveTop = groundTopAt(wx, wz);
                            if (floodGen) {
                                const int before = floodGen->topCubeBeforeWaysAt(wx, wz);
                                const auto nowCol = floodGen->sampleSurface(wx, wz);
                                if (nowCol.surfaceY - ((nowCol.creekBed || nowCol.bedShelf) ? 1 : 0) != before) liveTop = before;
                            }
                            if (liveTop >= (*gullyNatural)(wx, wz)) continue;
                            low.insert({wx, wz});
                            if ((*gullyCreek)(wx, wz) && taken.insert({wx, wz}).second) front.push_back({wx, wz});
                        }
                    }
                while (!front.empty()) {
                    const auto c = front.back(); front.pop_back();
                    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                        const std::pair<int, int> n{c.first + dx, c.second + dz};
                        if (low.count(n) && taken.insert(n).second) front.push_back(n);
                    }
                }
                for (const auto& c : taken) fordCells->push_back({c.first, c.second});
                pathsJson["low_cells_near_the_ways"] = low.size();
            }
            // M6-8c (pm_chain739.txt, second attempt): in a world whose generation benched the ways, the PLAN reads the
            // ground as it would be without that bench (else it plans a different street on the benched ground)
            // Run r8 (c): the PLAN's ground is the micro-column read too (the applier's start row reads the same -
            // applyPavingPlan's microGround - so level / cut / fill is judged against the row the stamp starts on).
            // "(top cell + 1) * 9" stood up to 8 micro over the real ground on the 1/8 m world, where the ground
            // stands part-way up its top cell: a "level" column was one paving row at the cell's top face over air.
            // The cap is the row just under that top face (the cube scan's own flora-blind find). Memoized for the
            // plan alone (the planner asks a column many times; the applier re-reads the world after its cuts).
            // Where generation benched the column (below) the plan still reads the generator's cube figure.
            auto wayPlanReads = std::make_shared<long>(0);
            auto wayUnderCube = std::make_shared<std::array<long, 3>>(std::array<long, 3>{0, 0, 0});   // columns under / at the cube-granular ground, worst
            const int wayScanFloor = std::max(0, oy + 96 - 200) * 9;   // the floor the cube scan stops at, in micro
            const std::function<int(int, int)> wayGround = [chunkManager, groundMicro, wayScanFloor, wayPlanReads, wayUnderCube,
                                                           memo = std::make_shared<std::unordered_map<long long, int>>()](int mx, int mz) -> int {
                const long long key = (static_cast<long long>(mx) << 32) ^ static_cast<long long>(static_cast<uint32_t>(mz));
                if (const auto it = memo->find(key); it != memo->end()) return it->second;
                const int g = groundMicro(mx, mz);
                ++*wayPlanReads;
                const int t = groundTopMicroBelow(chunkManager, mx, mz, g - 1, wayScanFloor);
                const int r = t != INT_MIN ? t + 1 : g;
                if (r < g) { ++(*wayUnderCube)[0]; (*wayUnderCube)[2] = std::max<long>((*wayUnderCube)[2], g - r); } else ++(*wayUnderCube)[1];
                memo->emplace(key, r);
                return r;
            };
            std::function<int(int, int)> planGround = wayGround;
            if (WorldGenerator* wg = chunkManager->getStreamingGenerator(); wg && wg->wayGateOn())
                // chain 757: ONLY where generation actually benched the column (its column differs from the pre-bench
                // one). Elsewhere - a world road's columns, which generation leaves alone and the terrace unit may have
                // filled - the plan reads the LIVE ground, as it always did (124 town columns were buried otherwise)
                planGround = [wg, fl9, groundMicro = wayGround, memo = std::make_shared<std::unordered_map<long long, int>>()](int mx, int mz) {
                    const int cx = fl9(mx), cz = fl9(mz);
                    const long long k = (static_cast<long long>(cx) << 32) ^ static_cast<unsigned int>(cz);
                    auto it = memo->find(k);
                    if (it == memo->end()) {
                        const int before = wg->topCubeBeforeWaysAt(cx, cz);
                        const auto now = wg->sampleSurface(cx, cz);
                        const int nowTop = now.surfaceY - ((now.creekBed || now.bedShelf) ? 1 : 0);
                        it = memo->emplace(k, nowTop != before ? (before + 1) * 9 : INT_MIN).first;
                    }
                    return it->second != INT_MIN ? it->second : groundMicro(mx, mz);
                };
            const auto wayPlanT0 = std::chrono::steady_clock::now();
            Core::PavingPlan pave = Core::planWayPaving(mapRibbons, planGround, abox, tierStreetMat, mapPlazas, *fordCells);
            // rehearsal merge (the first village, lots 1, 3, 8): the plan AS IT WILL STAND on the voxel world - before
            // the stamp, the seats and the spurs read it (the map's planner restates its own plan the same way)
            if (chunkManager && chunkManager->voxFoundReads()) Core::statePavingAsBuiltOnVoxels(pave);
            const double wayPlanMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - wayPlanT0).count();
            // the eighth audit (C): paved columns the plan does NOT flag as cut whose LIVE ground stands above their surface
            long buriedNonCut = 0;
            // chain 759: both diagnostics skip columns inside a lot's footprint - the unit drops those before it paves
            // (below), so counting them reported cells the paver never touches (79 cells on the town)
            const auto inLotFoot = [&mapFoot, fl9](const Core::PavedColumn& c) {
                const int cbx = fl9(c.x), cbz = fl9(c.z);
                for (const auto& f : mapFoot) if (cbx >= f.x && cbx <= f.x + f.z - 1 && cbz >= f.y && cbz <= f.y + f.w - 1) return true;
                return false;
            };
            nlohmann::json buriedWhy;
            {
                WorldGenerator* bg = chunkManager->getStreamingGenerator();
                long onRoad = 0, noBench = 0, benchTooHigh = 0, liveAboveBench = 0, other = 0; int worst = 0;
                for (const auto& c : pave.columns) {
                    const int top = groundTopAt(fl9(c.x), fl9(c.z));
                    if (c.cut || (top + 1) * 9 <= c.surface || inLotFoot(c)) continue;
                    ++buriedNonCut; worst = std::max(worst, (top + 1) * 9 - c.surface);
                    if (!bg || !bg->wayGateOn()) { ++other; continue; }
                    const int b = bg->wayBenchAt(fl9(c.x), fl9(c.z));
                    if (bg->sampleSurface(fl9(c.x), fl9(c.z)).roadClass > 0) ++onRoad;
                    else if (b == INT_MIN) ++noBench;
                    else if ((b + 1) * 9 > c.surface) ++benchTooHigh;
                    else if (top > b) ++liveAboveBench;
                    else ++other;
                }
                buriedWhy = {{"on_a_world_road", onRoad}, {"no_bench", noBench}, {"bench_above_the_surface", benchTooHigh}, {"live_ground_above_the_bench", liveAboveBench}, {"other", other}, {"worst_micro_above", worst}};
            }
            nlohmann::json benchDiag;
            if (WorldGenerator* wg = chunkManager->getStreamingGenerator(); wg && wg->wayGateOn()) {
                // diagnostic (pm_chain739.txt, chain 745): of the cells the paver will still cut, why
                std::map<std::pair<int, int>, int> minS;
                for (const auto& c : pave.columns) if (c.cut && !inLotFoot(c)) { auto it = minS.find({fl9(c.x), fl9(c.z)}); if (it == minS.end()) minS.emplace(std::make_pair(fl9(c.x), fl9(c.z)), c.surface); else it->second = std::min(it->second, c.surface); }
                long tooHighOnABed = 0, tooHighInAChannel = 0, tooHighElsewhere = 0, tooHighInAFord = 0;
                std::set<std::pair<int, int>> fordSetDiag;
                for (const auto& fcell : *fordCells) fordSetDiag.insert({fcell.x, fcell.y});
                long onRoad = 0, inChannel = 0, genAtBench = 0, genAbove = 0; long cells = 0, noBench = 0, benchTooHigh = 0, benchNotApplied = 0, cubesNoBench = 0, cubesTooHigh = 0, cubesNotApplied = 0; int worstOver = 0;
                for (const auto& kv : minS) {
                    const int need = kv.second / 9 - 1, top = groundTopAt(kv.first.first, kv.first.second);
                    if (top <= need) continue;
                    ++cells;
                    const int b = wg->wayBenchAt(kv.first.first, kv.first.second);
                    if (b == INT_MIN) { ++noBench; cubesNoBench += top - need; }
                    else if (b > need) {
                        ++benchTooHigh; cubesTooHigh += top - need; worstOver = std::max(worstOver, b - need);
                        // pm_chain820: what stands at a cell whose bench is too high
                        const auto col = wg->sampleSurface(kv.first.first, kv.first.second);
                        if (col.creekBed || col.bedShelf) ++tooHighOnABed;
                        else if (col.riverOrder > 0) ++tooHighInAChannel;
                        else ++tooHighElsewhere;
                        if (fordSetDiag.count({kv.first.first, kv.first.second})) ++tooHighInAFord;
                    }
                    else {
                        ++benchNotApplied; cubesNotApplied += top - need;
                        const auto col = wg->sampleSurface(kv.first.first, kv.first.second);
                        if (col.roadClass > 0) ++onRoad; else if (col.riverOrder > 0) ++inChannel;
                        else if (col.surfaceY <= b) ++genAtBench;   // generation DID bench it; the live ground is higher than the generator's
                        else ++genAbove;                            // generation kept it (the water guard, or wet)
                    }
                }
                benchDiag = {{"cells_still_cut", cells}, {"no_bench_planned", noBench}, {"cubes_no_bench", cubesNoBench}, {"bench_above_the_need", benchTooHigh}, {"cubes_bench_above", cubesTooHigh},
                             {"worst_bench_over_need", worstOver}, {"bench_planned_but_ground_higher", benchNotApplied}, {"cubes_bench_not_applied", cubesNotApplied},
                             {"too_high_on_a_creek_bed_column", tooHighOnABed}, {"too_high_in_a_channel_not_bed", tooHighInAChannel}, {"too_high_elsewhere", tooHighElsewhere}, {"too_high_in_a_ford_cell", tooHighInAFord},
                             {"of_those_on_a_world_road", onRoad}, {"in_a_channel", inChannel}, {"generator_at_the_bench_but_live_ground_higher", genAtBench}, {"generator_kept_it_higher", genAbove}};
                LOG_INFO("Settlement", "way bench diagnostic: " + benchDiag.dump());
            }
            pathsJson["way_legs_cut_to_grade"] = pave.waysLegsCutToGrade;
            pathsJson["ways_deepest_cut_micro"] = pave.waysDeepestCutMicro;
            LOG_INFO_FMT("Settlement", "ways: graded at 4 micro a cell - " << pave.waysLegsCutToGrade << " leg(s) cut to grade at an end, " << pave.waysLegsFailed
                         << " not paved, the deepest cut below the ground on a centre line " << pave.waysDeepestCutMicro << " micro (on the leg world cells "
                         << pave.waysDeepestCutLeg.x << "," << pave.waysDeepestCutLeg.y << " -> " << pave.waysDeepestCutLeg.z << "," << pave.waysDeepestCutLeg.w << ")");
            pathsJson["way_legs_failed"] = pave.waysLegsFailed;   // O39: legs too steep for a way's grade are NOT paved - said
            if (pave.waysLegsFailed > 0) LOG_WARN_FMT("Settlement", "ways: " << pave.waysLegsFailed << " leg(s) too steep for a way's grade (4 micro a cell) are NOT paved");
            if (!fordCells->empty()) {
                std::set<std::pair<int, int>> fc;
                for (const auto& c : *fordCells) fc.insert({c.x, c.y});
                long above = 0; int deepest = 0, highestFill = 0, hfx = 0, hfz = 0;
                for (const auto& c : pave.columns) {
                    const int g = groundMicro(c.x, c.z);
                    deepest = std::max(deepest, g - c.surface);
                    if (c.surface - g > highestFill) { highestFill = c.surface - g; hfx = c.x; hfz = c.z; }
                    if (fc.count({fl9(c.x), fl9(c.z)}) && c.surface > g) ++above;
                }
                pathsJson["ford_cells"] = fc.size();
                {   // pm_chain809: WHICH cells (world cubes) - so a test can ask whether a lowered channel column is a ford's
                    nlohmann::json list = nlohmann::json::array();
                    for (const auto& c : fc) list.push_back({c.first, c.second});
                    pathsJson["ford_cell_list"] = list;
                }
                pathsJson["ford_pinned_columns"] = pave.fordPinnedCols;
                pathsJson["ford_columns_above_the_bed"] = above;
                pathsJson["ford_deepest_cut_micro"] = deepest;
                pathsJson["ways_highest_fill_micro"] = highestFill;   // over ALL way columns of a build that fords
                pathsJson["ways_highest_fill_at"] = {hfx, hfz};
                LOG_INFO_FMT("Settlement", "fords: " << fc.size() << " cells, " << pave.fordPinnedCols << " way columns laid on the bed, " << above
                             << " above it; the ways' deepest cut below the ground " << deepest << " micro");
            }
            // M5b-1 (chain 114): a way's capsule edge can poke into a setback-0 lot's footprint; the forge builds over the
            // stamped micros and those above its floor survive as a spike in the doorway (the town's tavern @13573:
            // columns at 1449 against a floor of 1443). No column inside a lot's footprint is stamped.
            {
                const size_t before = pave.columns.size();
                pave.columns.erase(std::remove_if(pave.columns.begin(), pave.columns.end(), [&](const Core::PavedColumn& c) {
                    const int cbx = fl9(c.x), cbz = fl9(c.z);
                    for (const auto& f : mapFoot)
                        if (cbx >= f.x && cbx <= f.x + f.z - 1 && cbz >= f.y && cbz <= f.y + f.w - 1) return true;
                    return false;
                }), pave.columns.end());
                if (pave.columns.size() != before)
                    LOG_INFO_FMT("Settlement", "ways: " << (before - pave.columns.size()) << " paved columns inside lot footprints dropped");
            }
            PavingApply ap;
            long wayApplyReads = 0;
            if (!pave.columns.empty())
                ap = applyPavingPlan(chunkManager, pave, groundMicro, groundTopAt, fl9, emitMicro,
                                     pavedCols, *sharedRoadBand, *sharedStamp, tierStreetMat, sharedSides.get(),
                                     /*buildingBlind=*/false, oy, /*microGround=*/true, &wayApplyReads);   // run r8 (c)
            // the ninth audit (pm_chain761.txt): AFTER paving, from the world - paved columns over which a whole cube
            // still stands at or above the paving surface (the 7-cube headroom band the paver clears)
            long cubeAbovePaving = 0;
            for (const auto& c : pave.columns) {
                const int cbx = fl9(c.x), cbz = fl9(c.z), y0 = (c.surface + 8) / 9;   // the first cube row wholly at or above the surface
                for (int y = y0; y <= y0 + 6; ++y) if (chunkManager->getVoxelTypeAt(glm::ivec3(cbx, y, cbz)) == VoxelLocation::CUBE) { ++cubeAbovePaving; break; }
            }
            long legs = 0;
            for (const auto& r : mapRibbons) legs += static_cast<long>(r.cells.size()) - 1;
            LOG_INFO_FMT("Settlement", "ways: paved " << ap.placedMicros << " micros over " << pave.columns.size()
                         << " columns (" << pave.levelCols << " level, " << pave.fillCols << " fill, " << pave.cutCols
                         << " cut honored, " << ap.cutCubes << " cubes removed, " << ap.bandCleared
                         << " corridor cells band-cleared) for " << mapRibbons.size() << " ways / " << legs << " legs, "
                         << tierStreetMat << ", " << static_cast<long>(ap.stampMs) << " ms");
            {   // run r8 (c): the cost of the micro-column ground read, and how far it stands from the cube-granular one
                const double unitMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - waysT0).count();
                LOG_INFO_FMT("Settlement", "ways: ground read per micro column - " << *wayPlanReads << " column reads by the plan (" << static_cast<long>(wayPlanMs)
                             << " ms planning), " << wayApplyReads << " by the applier (" << static_cast<long>(ap.stampMs) << " ms applying); of the plan's columns read "
                             << (*wayUnderCube)[0] << " stand under the cube-granular ground (worst " << (*wayUnderCube)[2] << " micro), " << (*wayUnderCube)[1]
                             << " at it; the whole unit " << static_cast<long>(unitMs) << " ms");
                (*pathsJsonP)["ways_ground_micro_reads_plan"] = *wayPlanReads;
                (*pathsJsonP)["ways_ground_micro_reads_apply"] = wayApplyReads;
                (*pathsJsonP)["ways_plan_ms"] = static_cast<long>(wayPlanMs);
                (*pathsJsonP)["ways_unit_ms"] = static_cast<long>(unitMs);
            }
            // (D73, chain 568: this assignment REPLACED the record - the keys written above it in this unit, the legs cut to
            // grade or not paved and the ford's, never reached the build's output. They are kept now.)
            const nlohmann::json writtenAbove = pathsJson;
            pathsJson = {{"ways", static_cast<long>(mapRibbons.size())}, {"legs", legs},
                         {"paved_columns", static_cast<long>(pave.columns.size())},
                         {"paved_microcubes", ap.placedMicros},
                         {"level_cols", pave.levelCols}, {"fill_cols", pave.fillCols},
                         {"cut_cols_honored", pave.cutCols}, {"cut_cubes_removed", ap.cutCubes}, {"way_bench", benchDiag}, {"non_cut_columns_with_ground_above_their_surface", buriedNonCut}, {"cube_above_the_paving_after", cubeAbovePaving}, {"buried_why", buriedWhy},
                         {"grass_converted", ap.grassConverted}, {"cut_side_columns_restored", ap.cutSideRestored}, {"side_columns_restored_over_the_ground", ap.sideOverGround},
                         {"material", tierStreetMat}, {"stamp_ms", static_cast<long>(ap.stampMs)}};
            if (writtenAbove.is_object())
                for (auto it = writtenAbove.begin(); it != writtenAbove.end(); ++it)
                    if (!pathsJson.contains(it.key())) pathsJson[it.key()] = it.value();
            // M5e-1: the market's record, counted from the columns that were STAMPED (after the footprint filter)
            for (const auto& pl : mapPlazas) {
                std::map<std::pair<int, int>, int> perCell;
                for (const auto& c : pave.columns) {
                    const int cx = fl9(c.x), cz = fl9(c.z);
                    if (cx >= pl.x && cx < pl.x + pl.z && cz >= pl.y && cz < pl.y + pl.w) ++perCell[{cx, cz}];
                }
                long cols = 0; int partial = 0;
                for (const auto& [cell, n] : perCell) { cols += n; if (n < 81) ++partial; }   // 81 = the 9 x 9 micro columns of a cube cell
                const int cells = pl.z * pl.w;
                pathsJson["market"] = {{"present", true}, {"rect", {pl.x, pl.y, pl.z, pl.w}}, {"cells", cells},
                                       {"paved_cells", static_cast<int>(perCell.size())}, {"unpaved_cells", cells - static_cast<int>(perCell.size())},
                                       {"partly_paved_cells", partial}, {"paved_columns", cols}, {"plaza_columns", pave.plazaCols}};
                LOG_INFO_FMT("Settlement", "ways: the market " << pl.z << " x " << pl.w << " at (" << pl.x << "," << pl.y << "): " << perCell.size() << " of " << cells
                             << " cells paved (" << partial << " partly), " << pave.plazaCols << " plaza columns");
            }
            }});
            } else {
            // STREET PAVING (Phase 2), as ONE work unit: grade + pave the full street width in the
            // tier's material, plus a spur from every building's front-wall midpoint. CUT columns
            // honored (terrain removed above the graded surface, then capped).
            units.push_back({"grading + paving streets",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, tierStreetMat = tierP->street.material, streets = layout.streets,
                 bFoot, ox, oz, groundMicro, groundTopAt, isFloraMat, fl9, emitMicro, abox,
                 pathsJsonP, sharedPaved, sharedRoadBand, sharedStamp, sharedSides]() {
            if (!chunkManager) return;
            auto& pathsJson = *pathsJsonP;
            auto& pavedCols = *sharedPaved;
            const std::string paveMat = tierStreetMat;
            // M0: NO spurs here. The spurs run in the "door spurs" unit AFTER the buildings,
            // from each REALIZED front door (a refused lot records no door -> no spur).
            const std::vector<Core::DoorAnchor> doors;
            Core::PavingPlan pave = Core::planStreetPaving(
                streets, glm::ivec2(ox, oz), doors, bFoot, groundMicro, abox, paveMat);
            if (chunkManager->voxFoundReads()) Core::statePavingAsBuiltOnVoxels(pave);   // rehearsal merge: as the ways unit
            const PavingApply ap = applyPavingPlan(chunkManager, pave, groundMicro, groundTopAt, fl9, emitMicro,
                                                   pavedCols, *sharedRoadBand, *sharedStamp, paveMat, sharedSides.get());
            const long placedMicros = ap.placedMicros;
            const long grassConverted = ap.grassConverted;
            const long stampMs = static_cast<long>(ap.stampMs);
            const int bandCleared = ap.bandCleared;
            LOG_INFO_FMT("Settlement", "streets: paved " << placedMicros << " micros over "
                         << pave.columns.size() << " columns (" << pave.levelCols << " level, "
                         << pave.fillCols << " fill, " << pave.cutCols << " cut honored, "
                         << ap.cutCubes << " cubes removed, " << bandCleared
                         << " corridor cells band-cleared), spurs " << pave.spursPlanned
                         << " ok / " << pave.spursFailed << " too steep, " << paveMat << ", "
                         << stampMs << " ms");
            pathsJson = {{"paved_columns", static_cast<long>(pave.columns.size())},
                         {"paved_microcubes", placedMicros},
                         {"level_cols", pave.levelCols}, {"fill_cols", pave.fillCols},
                         {"cut_cols_honored", pave.cutCols},
                         {"cut_cubes_removed", ap.cutCubes},
                         {"cut_cells_unpaved", 0},
                         {"grass_converted", grassConverted},
                         {"spurs", pave.spursPlanned}, {"spurs_too_steep", pave.spursFailed},
                         {"material", paveMat}, {"stamp_ms", stampMs}};
            }});
            }   // the legacy street rects (a build without a map)
            // M0: DOOR SPURS, after the buildings. Each spur runs from the REALIZED door's
            // marker (recorded by the building unit) to the nearest stamped street column,
            // meeting the street at its planned surface; a refused lot has no door -> no
            // spur to nothing. Same applier as the streets (the sweep re-stamps both).
            postBuildUnits.push_back({"door spurs",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo,
                 tierStreetMat = tierP->street.material, bFoot, groundMicro, groundTopAt, fl9, emitMicro, abox, oy,
                 pathsJsonP, sharedPaved, sharedWayPaved, sharedRoadBand, sharedStamp, sharedSides, sharedFrontDoors, approachLevel]() {
            if (!chunkManager) return;
            *sharedWayPaved = *sharedPaved;   // M5b-1 (chain 107): the ways' paving before any spur is laid
            // M0 row 2b: the spur starts one cell OUTSIDE THE DOOR (doorApproach - the gate's
            // door-finding), at the live ground there; not at the forge's marker, 2 cells out
            // and often on the street's edge, which left the straight run one cell short of
            // the pad-to-street drop (M0 L4 town: 3 of 5 spurs "too steep"; F7: 0 of 8).
            std::vector<Core::DoorAnchor> doors;
            std::vector<glm::ivec2> doorOut;   // run r8 (a): each door's outward step (outside cell - wall cell), for the half cell at the wall
            std::vector<bool> doorLevelsStated;   // the village: the map states the levels of this door's approach
            for (const auto& fd : *sharedFrontDoors) {
                const auto da = fd.hasDoor ? SettlementBuildService::doorApproachAt(fd.door, fd.normal)   // M5b-1: the forge's door
                                           : settlementDoorApproach(chunkManager, abox, fd.marker, fd.foot, fd.thresholdMicro);
                const int mx = da.outside.x * 9 + 4, mz = da.outside.y * 9 + 4;
                // M5b-1 (chain 107): the spur starts at the door's THRESHOLD (its surface = the standing level less one),
                // not at the ground the pad left behind - the pad is seated at the way, the ground outside is not
                doors.push_back({mx, mz, fd.thresholdMicro - 1});
                doorOut.push_back(da.outside - da.wall);
                // the map states this door's approach (the cell outside it is one of an approach's cells): the spur's
                // columns in those cells take the map's levels below, so the planner keeps it straight (StreetPaver.h)
                doorLevelsStated.push_back(approachLevel->count({da.outside.x, da.outside.y}) > 0);
            }
            const std::vector<glm::ivec4> streetStamp = *sharedStamp;   // copy: the applier appends
            // Run r7: the spurs' GROUND is the micro-column read (groundTopMicroBelow), not "(top cell + 1) * 9" - on the
            // 1/8 m world the ground stands part-way up its top cell and the plan judged level / cut / fill against the
            // cell's top face (r6: 3 micro over the ground). Building-blind as the applier is: a column is read down
            // from [the higher of its nearest door's threshold surface and the way surface that door's spur meets]
            // + one walker height, so an eave over the door is not the ground. Ground AT the cap (a rise standing over
            // both ends by a walker's height) and no ground under it fall back to the cube-granular read from the sky,
            // as before. Memoized: the dogleg search asks the same columns many times.
            std::vector<int> doorCap(doors.size(), INT_MIN);
            for (size_t di = 0; di < doors.size(); ++di) {
                long best = -1; int gS = doors[di].surfaceY;
                for (const auto& c : streetStamp) {
                    const long dist = std::abs(c.x - doors[di].x) + std::abs(c.z - doors[di].z);
                    if (best < 0 || dist < best) { best = dist; gS = c.w; }
                }
                doorCap[di] = std::max(doors[di].surfaceY, gS) + kAgentHeightMicro;
            }
            const int spurScanFloor = std::max(0, oy + 96 - 200) * 9;   // the floor the cube scan stops at, in micro
            auto spurGroundMemo = std::make_shared<std::unordered_map<long long, int>>();
            const std::function<int(int, int)> spurGround = [chunkManager, groundMicro, &doors, &doorCap, spurScanFloor, spurGroundMemo](int mx, int mz) -> int {
                const long long key = (static_cast<long long>(mx) << 32) ^ static_cast<long long>(static_cast<uint32_t>(mz));
                if (const auto it = spurGroundMemo->find(key); it != spurGroundMemo->end()) return it->second;
                long best = -1; int cap = INT_MIN;
                for (size_t di = 0; di < doors.size(); ++di) {
                    const long dist = std::abs(mx - doors[di].x) + std::abs(mz - doors[di].z);
                    if (best < 0 || dist < best) { best = dist; cap = doorCap[di]; }
                }
                int g = INT_MIN;
                if (cap != INT_MIN) {
                    const int t = groundTopMicroBelow(chunkManager, mx, mz, cap, spurScanFloor);
                    if (t != INT_MIN && t != cap) g = t + 1;
                }
                if (g == INT_MIN) g = groundMicro(mx, mz);
                spurGroundMemo->emplace(key, g);
                return g;
            };
            Core::PavingPlan pave = Core::planDoorSpurs(doors, bFoot, streetStamp, spurGround,
                                                        abox, tierStreetMat, doorLevelsStated);
            const bool spursOnVoxels = chunkManager && chunkManager->voxFoundReads();
            if (spursOnVoxels) Core::statePavingAsBuiltOnVoxels(pave);   // rehearsal merge: the plan as it will stand (again after the half cell below)
            (*pathsJsonP)["spurs_straight_on_a_stated_approach"] = pave.spursStraightOnAStatedApproach;
            LOG_INFO_FMT("Settlement", "door spurs: " << pave.spursStraightOnAStatedApproach << " kept straight on an approach the map states (the ways' grade did not fit them), "
                         << pave.spursByALongerRun << " by a longer run, " << pave.spursAtTheOldCap << " at the old cap");
            {   // the record: how far the micro-column ground stands from the cube-granular one under the planned columns
                int under = 0, over = 0, same = 0, worstUnder = 0;
                for (const auto& c : pave.columns) {
                    const int d = groundMicro(c.x, c.z) - spurGround(c.x, c.z);
                    if (d > 0) { ++under; worstUnder = std::max(worstUnder, d); } else if (d < 0) ++over; else ++same;
                }
                LOG_INFO_FMT("Settlement", "door spurs: ground read per micro column - of " << pave.columns.size() << " planned columns " << under
                             << " stand under the cube-granular ground (worst " << worstUnder << " micro), " << over << " over it, " << same
                             << " at it; plan fill " << pave.fillCols << " level " << pave.levelCols << " cut " << pave.cutCols);
            }
            // O39 (k) (pm_chain515.txt): ONE rule for the spur and the map's approach - a spur column inside a cell of a
            // lot's approach takes the level the MAP states for that cell (its surface = the standing level less one).
            // The spur's own grade (now the ways': 4 micro a cell) differed from it by a micro on one cell of the village.
            // The map states ONE standing level for each cell of a door's approach (planDoorstepLevels: treads from the
            // threshold to the way, the way its anchor), so every spur column in such a cell is set to it - the cell is a
            // tread. (chains 534-540 tried shifting the spur's ramp instead: it left a 6-micro riser at a way on the
            // village, and limited to one micro it left a town approach 3 micro off the map. The riser measure below reads
            // what this leaves beside each column.)
            int spurColsAtMapLevel = 0, spurWorstShift = 0;
            std::map<std::pair<int, int>, int> spurShiftDone;   // approach cell -> the largest change made in it (the riser print reads it)
            if (!approachLevel->empty())
                for (auto& c : pave.columns) {
                    const std::pair<int, int> cell{fl9(c.x), fl9(c.z)};
                    const auto it = approachLevel->find(cell);
                    if (it == approachLevel->end() || c.surface == it->second - 1) continue;
                    const int sh = (it->second - 1) - c.surface;
                    c.surface = it->second - 1;
                    c.cut = c.surface < spurGround(c.x, c.z);   // run r7: the micro-column ground, as the plan
                    ++spurColsAtMapLevel;
                    spurWorstShift = std::max(spurWorstShift, std::abs(sh));
                    if (std::abs(sh) > std::abs(spurShiftDone[cell])) spurShiftDone[cell] = sh;
                }
            (*pathsJsonP)["spur_worst_shift_to_the_maps_level_micro"] = spurWorstShift;
            (*pathsJsonP)["spur_columns_at_the_maps_level"] = spurColsAtMapLevel;
            // Run r8 (a): THE HALF CELL AT THE DOOR. The spur starts at the CENTRE column of the cell outside the door
            // (da.outside * 9 + 4) and runs away from it; the columns between that centre and the door's wall face (the
            // plane of the opening) were never paved - r7: the walker stood at 340 there under a threshold of 345, a
            // step of 5 against a step-up of 4. (The old model's "doorsteps" unit fills that cell, in main-street mode
            // only.) Here the spur's band is carried from its start column back to the wall face: the same width across
            // (the walker's half width either side), at the THRESHOLD's surface at the wall, coming to the surface the
            // spur's start column has (after the map's level above) with risers no greater than the walker's step-up
            // (abox.maxStepUpMicro, TraversalProbe.h) - level at the threshold as far out as that allows. Columns the
            // spur or the way already holds are left as they are (first writer). A door whose spur was refused gets none.
            {
                constexpr int kHalfCell = 4;   // the micro columns of a cube cell on one side of its centre column (index 4 of 0..8): 9 / 2
                const int step = std::max(1, abox.maxStepUpMicro);
                std::map<std::pair<int, int>, int> planned, wayS;   // column -> surface
                for (const auto& c : pave.columns) planned[{c.x, c.z}] = c.surface;
                for (const auto& st : streetStamp) wayS[{st.x, st.z}] = st.w;
                const auto inFoot = [&bFoot, &fl9](int mx, int mz) {
                    const int cbx = fl9(mx), cbz = fl9(mz);
                    for (const auto& f : bFoot) if (cbx >= f.x && cbx <= f.x + f.z - 1 && cbz >= f.y && cbz <= f.y + f.w - 1) return true;
                    return false;
                };
                int stubDoors = 0, stubCols = 0, stubKept = 0, stubNoSpur = 0, stubWorstRiser = 0, stubFill = 0, stubLevel = 0, stubCut = 0;
                int stubSharedWithStart = 0;   // rows left to the spur's start column (they are its own world column)
                std::string stubNotes;
                for (size_t di = 0; di < doors.size(); ++di) {
                    const glm::ivec2 n = doorOut[di];
                    if (std::abs(n.x) + std::abs(n.y) != 1) continue;
                    int s0 = INT_MIN;   // the surface at the spur's start column
                    if (const auto it = planned.find({doors[di].x, doors[di].z}); it != planned.end()) s0 = it->second;
                    else if (const auto iw = wayS.find({doors[di].x, doors[di].z}); iw != wayS.end()) s0 = iw->second;
                    if (s0 == INT_MIN) { ++stubNoSpur; continue; }
                    const int T = doors[di].surfaceY;   // the threshold's surface (standing level less one)
                    int level = T, added = 0, worst = 0, prev = T;
                    std::string levels;
                    // Rehearsal merge (the first village, lots 1 and 3: the cell outside the door stood at the
                    // THRESHOLD, 894, where the map states 890). On the voxel world the column next to the spur's start
                    // column can answer from the start column's OWN voxel column (nine micro columns on eight voxel
                    // columns: the cell's centre column and the one after it) - paving it at the tread's level raised
                    // the start column itself. The half cell's columns are the ones that are NOT the start column's
                    // world column; the risers are spread over those that remain (one fewer on that side of a cell).
                    const int startAlong = n.x != 0 ? doors[di].x : doors[di].z;
                    std::vector<int> back;   // columns back from the spur's start column toward the wall, the wall face first
                    for (int j = kHalfCell; j >= 1; --j) {
                        const int along = startAlong - (n.x != 0 ? n.x : n.y) * j;
                        if (spursOnVoxels && voxelUnderMicroCentre(along) == voxelUnderMicroCentre(startAlong)) { ++stubSharedWithStart; continue; }
                        back.push_back(j);
                    }
                    const int backN = static_cast<int>(back.size());
                    for (int i = 0; i < backN; ++i) {   // i = 0 at the wall face, backN - 1 beside the spur's start column
                        const int reach = step * (backN - i);   // what the risers still to come (the spur's start included) can take
                        level = std::clamp(level, s0 - reach, s0 + reach);
                        worst = std::max(worst, std::abs(level - prev)); prev = level;
                        levels += (i ? "," : "") + std::to_string(level);
                        const int j = back[static_cast<size_t>(i)];
                        for (int o = -abox.halfWidthMicro; o <= abox.halfWidthMicro; ++o) {
                            const int cx = doors[di].x - n.x * j + (n.y != 0 ? o : 0), cz = doors[di].z - n.y * j + (n.x != 0 ? o : 0);
                            if (planned.count({cx, cz}) || wayS.count({cx, cz})) { ++stubKept; continue; }
                            if (inFoot(cx, cz)) continue;   // never inside a footprint (the wall cube is the footprint's edge)
                            Core::PavedColumn pc;
                            pc.x = cx; pc.z = cz; pc.surface = level;
                            const int terr = spurGround(cx, cz);
                            if (level > terr) { ++pave.fillCols; ++stubFill; } else if (level == terr) { ++pave.levelCols; ++stubLevel; } else { pc.cut = true; ++pave.cutCols; ++stubCut; }
                            pave.columns.push_back(pc);
                            planned[{cx, cz}] = level;
                            ++added;
                        }
                    }
                    worst = std::max(worst, std::abs(s0 - prev));
                    stubWorstRiser = std::max(stubWorstRiser, worst);
                    if (added > 0) ++stubDoors;
                    stubCols += added;
                    stubNotes += " [door column (" + std::to_string(doors[di].x) + "," + std::to_string(doors[di].z) + ") out (" + std::to_string(n.x) + "," + std::to_string(n.y) +
                                 ") threshold surface " + std::to_string(T) + ", the spur's start " + std::to_string(s0) + ", surfaces from the wall " + levels + ", " +
                                 std::to_string(added) + " columns, worst riser " + std::to_string(worst) + "]";
                }
                std::sort(pave.columns.begin(), pave.columns.end(), [](const Core::PavedColumn& a, const Core::PavedColumn& b) {
                    if (a.z != b.z) return a.z < b.z;
                    return a.x < b.x;
                });
                if (spursOnVoxels) Core::statePavingAsBuiltOnVoxels(pave);   // the half cell's columns too: one statement per world column
                (*pathsJsonP)["spur_door_half_cell_rows_left_to_the_start_column"] = stubSharedWithStart;
                LOG_INFO_FMT("Settlement", "door spurs: the half cell at the door - " << stubSharedWithStart << " row(s) left to the spur's start column (its own world column); " << stubCols << " columns paved from the wall face for " << stubDoors << " of " << doors.size()
                             << " doors (" << stubFill << " fill, " << stubLevel << " level, " << stubCut << " cut; " << stubKept << " already the spur's or the way's, "
                             << stubNoSpur << " door(s) without a spur start), worst riser " << stubWorstRiser << " micro against a step-up of " << step << ":" << stubNotes);
                (*pathsJsonP)["spur_door_half_cell_columns"] = stubCols;
                (*pathsJsonP)["spur_door_half_cell_worst_riser_micro"] = stubWorstRiser;
            }
            {   // the audit (pm_chain515.txt): does the override - or the old cap - leave a RISER over the step-up between a
                // spur column and the column beside it (another spur column, or the way's stamped paving)? Measured.
                std::map<std::pair<int, int>, int> spurAt, wayAt;
                for (const auto& c : pave.columns) spurAt[{c.x, c.z}] = c.surface;
                for (const auto& st : streetStamp) wayAt[{st.x, st.z}] = st.w;   // (x, startRow, z, SURFACE) - chain 536: .y is the start row, not the surface
                int risers = 0, worst = 0;
                static const int kNX[4] = {1, -1, 0, 0}, kNZ[4] = {0, 0, 1, -1};
                for (const auto& [k, sf] : spurAt)
                    for (int d = 0; d < 4; ++d) {
                        const std::pair<int, int> nk{k.first + kNX[d], k.second + kNZ[d]};
                        int other = 0;
                        if (const auto it = spurAt.find(nk); it != spurAt.end()) { if (nk < k) continue; other = it->second; }
                        else if (const auto iw = wayAt.find(nk); iw != wayAt.end()) other = iw->second;
                        else continue;
                        const int dy = std::abs(other - sf);
                        if (dy > abox.maxStepUpMicro) {
                            ++risers; worst = std::max(worst, dy);
                            if (risers <= 8) {   // chain 533: which columns - an approach cell's (the map's level) or not, against a spur or the way
                                const bool mine = approachLevel->count({fl9(k.first), fl9(k.second)}) > 0, theirs = approachLevel->count({fl9(nk.first), fl9(nk.second)}) > 0;
                                LOG_WARN_FMT("Settlement", "door spur riser: column (" << k.first << "," << k.second << ") cell (" << fl9(k.first) << "," << fl9(k.second) << ") surface " << sf
                                             << (mine ? " [map approach]" : " [spur grade]") << " beside (" << nk.first << "," << nk.second << ") cell (" << fl9(nk.first) << "," << fl9(nk.second) << ") surface " << other
                                             << (spurAt.count(nk) ? (theirs ? " [spur, map approach]" : " [spur, spur grade]") : " [the way]") << ", ground there " << spurGround(k.first, k.second) << " / " << spurGround(nk.first, nk.second)
                                             << "; shift applied to this cell " << (spurShiftDone.count({fl9(k.first), fl9(k.second)}) ? spurShiftDone[{fl9(k.first), fl9(k.second)}] : 0)
                                             << ", the map's standing level here " << (mine ? approachLevel->at({fl9(k.first), fl9(k.second)}) : -1));
                            }
                        }
                    }
                (*pathsJsonP)["spur_risers_over_step"] = risers;
                (*pathsJsonP)["spur_worst_riser_micro"] = worst;
                if (risers > 0) LOG_WARN_FMT("Settlement", "door spurs: " << risers << " riser(s) over the step-up between spur columns or a spur and the way (worst " << worst << " micro)");
            }
            (*pathsJsonP)["spurs_at_the_old_cap"] = pave.spursAtTheOldCap;
            (*pathsJsonP)["spurs_by_a_longer_run"] = pave.spursByALongerRun;
            (*pathsJsonP)["spur_longest_run_columns"] = pave.spurLongestRunColumns;
            (*pathsJsonP)["spurs_at_the_old_cap_notes"] = pave.spursAtTheOldCapNotes;
            for (const auto& f : pave.spurFailures) LOG_INFO_FMT("Settlement", "door spur too steep: " << f);
            auto& pavedCols = *sharedPaved;
            PavingApply ap;
            if (!pave.columns.empty())
                ap = applyPavingPlan(chunkManager, pave, groundMicro, groundTopAt, fl9, emitMicro,
                                     pavedCols, *sharedRoadBand, *sharedStamp, tierStreetMat, sharedSides.get(),
                                     /*buildingBlind=*/true, oy);   // laid after the buildings: no eave read as ground
            {   // REHEARSAL-DIAG (the village, run 0: the longhouse's door column, planned cut to 895, read SnowGrass to 900
                // at the gate). After the apply, from the world: every planned spur column whose top solid micro row
                // (read down from its surface + one walker height) is NOT its planned surface, by what stands there.
                int notAt = 0, over = 0, underS = 0, worstOver = 0, shown = 0;
                std::string list;
                for (const auto& c : pave.columns) {
                    const int t = groundTopMicroBelow(chunkManager, c.x, c.z, c.surface + kAgentHeightMicro, spurScanFloor);
                    if (t == c.surface) continue;
                    ++notAt;
                    if (t > c.surface) { ++over; worstOver = std::max(worstOver, t - c.surface); } else ++underS;
                    if (shown < 12 && t != INT_MIN) {
                        ++shown;
                        const std::string m = chunkManager->voxFoundMaterialAt(glm::ivec3(voxelUnderMicroCentre(c.x), voxelUnderMicroCentre(t), voxelUnderMicroCentre(c.z)));
                        list += " (" + std::to_string(c.x) + "," + std::to_string(c.z) + ") planned " + std::to_string(c.surface) + (c.cut ? " cut" : "") + " stands " + std::to_string(t) + " " + m + ";";
                    }
                }
                (*pathsJsonP)["spur_columns_not_at_their_surface"] = notAt;
                LOG_INFO_FMT("Settlement", "REHEARSAL-DIAG door spurs read back: of " << pave.columns.size() << " planned columns " << notAt << " do not stand at their planned surface ("
                             << over << " over it, worst " << worstOver << " micro; " << underS << " under it or empty):" << list);
            }
            LOG_INFO_FMT("Settlement", "door spurs: " << pave.spursPlanned << " planned from "
                         << doors.size() << " realized doors, " << pave.spursFailed << " too steep, "
                         << ap.placedMicros << " micros over " << pave.columns.size() << " columns, "
                         << static_cast<long>(ap.stampMs) << " ms");
            for (const auto& f : pave.spurFailures)
                LOG_WARN_FMT("Settlement", "door spur too steep: " << f);
            (*pathsJsonP)["spurs"] = pave.spursPlanned;
            (*pathsJsonP)["spurs_too_steep"] = pave.spursFailed;
            (*pathsJsonP)["spur_failures"] = pave.spurFailures;
            (*pathsJsonP)["spur_columns"] = static_cast<long>(pave.columns.size());
            (*pathsJsonP)["spur_doors"] = static_cast<long>(doors.size());
            }});
        } else if (terrain && chunkManager && (doorCenters.size() >= 2 || !mapWayCells.empty())) {
            // MST door-to-door path network (cluster/legacy morphology), as ONE work unit.
            postBuildUnits.push_back({"grading + paving paths",
                [mapWayCells, chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, sharedFrontDoors, bFoot, ox, oy, groundMicro, surfMicro, fl9, emitMicro, abox, pathMat,
                 pathsJsonP, sharedPaved]() {
            if (!chunkManager) return;
            auto& pathsJson = *pathsJsonP;
            auto& pavedCols = *sharedPaved;
            const std::string paveMat = pathMat;   // M0: the tier's street material, not a literal
            // M0: the REALIZED doors (a refused lot records none); the network joins doors, not
            // footprint centres.
            std::vector<Core::DoorAnchor> doors;
            for (const auto& fd : *sharedFrontDoors) {   // M0 row 2b: outside the FOUND door
                const auto da = fd.hasDoor ? SettlementBuildService::doorApproachAt(fd.door, fd.normal)   // M5b-1: the forge's door
                                           : settlementDoorApproach(chunkManager, abox, fd.marker, fd.foot, fd.thresholdMicro);
                doors.push_back({da.outside.x * 9 + 4, da.outside.y * 9 + 4,
                                 (settlementTopScan(chunkManager, oy, da.outside.x, da.outside.y, true) + 1) * 9});
            }
            if (doors.size() < 2 && mapWayCells.empty()) {
                LOG_INFO_FMT("Settlement", "paths: " << doors.size() << " realized door(s) - no network to grade");
                pathsJson = {{"edges", 0}, {"connected", 0}, {"doors", static_cast<long>(doors.size())}};
                return;
            }
            // M5a: the MAP's ways are what is paved (a terrain path per node pair + a spur per realized
            // door); the door-to-door MST stays for a plan without a map (the legacy path)
            const Core::SettlementPaths net = mapWayCells.empty()
                ? Core::planSettlementPaths(doors, groundMicro, abox)
                : Core::pathsForMapWays(mapWayCells, doors, groundMicro, abox);
            LOG_INFO_FMT("Settlement", "paths: " << net.connected << "/" << net.edges
                         << " edges graded, " << net.failedEdges.size() << " too steep");

            // STAMP the graded path surfaces as voxels (sub-slice 2): a Cobblestone paving ribbon carved
            // PERPENDICULAR to travel (±halfWidth). HONEST SCOPE — this stamps ONLY the FILL portion
            // (where the graded surface S rises ABOVE the terrain); CUT cells stay unpaved on the MST
            // ribbon (main-street settlements route through StreetPaver above, which honors cuts).
            // READ PASS: collect the unique corridor cells (perpendicular carve, deduped) with their target
            // surface S and the ORIGINAL terrain — BEFORE any stamping, so the paving we add doesn't raise
            // the terrain we measure against for later cells.
            const int hw = abox.halfWidthMicro;
            std::unordered_map<long long, std::pair<int, int>> col;  // key(cx,cz) -> (S, originalTerr)
            auto colKey = [](int x, int z) { return (static_cast<long long>(x) << 32) ^ (z & 0xffffffffLL); };
            for (const auto& p : net.paths) {
                const auto& cs = p.cells;
                for (size_t i = 0; i < cs.size(); ++i) {
                    bool tX = false, tZ = false;       // travel direction (carve perpendicular to it)
                    if (i + 1 < cs.size()) { tX |= cs[i + 1].x != cs[i].x; tZ |= cs[i + 1].z != cs[i].z; }
                    if (i > 0)             { tX |= cs[i].x != cs[i - 1].x; tZ |= cs[i].z != cs[i - 1].z; }
                    if (!tX && !tZ) tX = true;
                    const int S = cs[i].surfaceY;
                    for (int o = -hw; o <= hw; ++o) {
                        const int cx = cs[i].x + (tZ ? o : 0), cz = cs[i].z + (tX ? o : 0);
                        col.emplace(colKey(cx, cz), std::make_pair(S, surfMicro(fl9(cx), fl9(cz))));
                    }
                }
            }
            // WRITE PASS: pave each cell. FILL/LEVEL (S>=terr) place a Cobblestone ribbon from the terrain
            // up to S — the top microcube sits in open air (no terrain cube to subdivide), so it is cheap.
            long placedFill = 0, levelPaved = 0, cut = 0;
            // V7: a path must route AROUND buildings — never pave the footprint INTERIOR (inset 1 from the
            // walls so a path meeting the door at the perimeter is fine, matching the V7 detector).
            auto insideFootprint = [&](int cbx, int cbz) {
                for (const auto& f : bFoot)
                    if (cbx >= f.x + 1 && cbx <= f.x + f.z - 2 && cbz >= f.y + 1 && cbz <= f.y + f.w - 2)
                        return true;
                return false;
            };
            const auto t0 = std::chrono::steady_clock::now();
            Core::StructureResult levelBatch, fillBatch;   // bulk emit (see emitMicro note)
            for (const auto& kv : col) {
                const int cx = static_cast<int>(kv.first >> 32), cz = static_cast<int>(static_cast<int32_t>(kv.first & 0xffffffffLL));
                const int ccx = fl9(cx), ccz = fl9(cz);
                if (insideFootprint(ccx, ccz)) continue;   // V7: don't pave under a building
                const int S = kv.second.first, terr = kv.second.second;
                if (S >= terr) {
                    pavedCols.insert({ccx, ccz});          // V1: only REALLY-paved columns gap the fence (not cut cells)
                    for (int my = terr; my <= S; ++my)
                        emitMicro(S == terr ? levelBatch : fillBatch, cx, my, cz, paveMat);
                } else ++cut;  // S below terrain -> owed: removeMicrocube above S (36b)
            }
            levelPaved = Core::StructureGenerator::place(chunkManager, levelBatch).placed;
            placedFill = Core::StructureGenerator::place(chunkManager, fillBatch).placed;
            const double stampMs = std::chrono::duration<double, std::milli>(
                                       std::chrono::steady_clock::now() - t0).count();
            LOG_INFO_FMT("Settlement", "paths: paved " << (placedFill + levelPaved) << " microcubes ("
                         << levelPaved << " level caps, " << placedFill << " fill), " << cut
                         << " cut cells owed; stamp " << static_cast<long>(stampMs) << " ms");
            pathsJson = {{"edges", net.edges}, {"connected", net.connected},
                         {"too_steep", static_cast<int>(net.failedEdges.size())},
                         {"paved_microcubes", placedFill + levelPaved}, {"level_caps", levelPaved},
                         {"fill_microcubes", placedFill}, {"cut_cells_unpaved", cut},
                         {"stamp_ms", static_cast<long>(stampMs)}};
            }});
        }

        // FENCES + YARDS (#39, GROUNDED), as ONE work unit: a THIN typed fence along each parcel
        // edge (canon picket dims), gate onto the parcel's street (main-street) or toward the
        // settlement centre (scatter). Runs for terrain scatter AND any main-street settlement.
        if ((terrain || mainStreetMode) && chunkManager && !layout.plots.empty()) {
            postBuildUnits.push_back({"fencing parcels",
                [mapLots, chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, layout, msl, doorCenters, ox, oz, terrainTopAt, mainStreetMode,
                 fl9, rem9, emitMicro, pathsJsonP, sharedPaved, seed, lotFailuresP = res.lotFailures, lotToPlot, fenceMat, siteMap,
                 fenceFraction = (programMode && tierP ? tierP->fenceFraction : 1.0),
                 coreRing = (programMode && tierP ? tierP->coreRing : 0)]() {
            if (!chunkManager) return;
            auto& pathsJson = *pathsJsonP;
            auto& pavedCols = *sharedPaved;
            Core::DimensionCanonRegistry fenceCanon;
            fenceCanon.loadFromFile("resources/object_dimensions.json");
            const Core::FenceType fenceType = Core::FenceType::Picket;
            const Core::ArchetypeDims* fd = fenceCanon.get(Core::fenceArchetype(fenceType));
            const int fH  = fd ? std::max(1, (int)std::lround(fd->value("height") * 9.0)) : 8;       // ~0.9 m
            const int fSp = fd ? std::max(1, (int)std::lround(fd->value("post_spacing") * 9.0)) : 16; // ~1.8 m
            const int fRails = fd ? (int)fd->value("rails") : 2;
            const int gateW = 2;  // cubes
            double scx = 0, scz = 0;
            for (const auto& d : doorCenters) { scx += d.x; scz += d.z; }
            if (!doorCenters.empty()) { scx /= doorCenters.size(); scz /= doorCenters.size(); }
            std::unordered_map<long long, int> gtMemo;   // memoise terrain top per cube column (groundTopAt is a scan)
            auto gtAt = [&](int cx, int cz) -> int {
                const long long k = (static_cast<long long>(cx) << 32) ^ (cz & 0xffffffffLL);
                auto it = gtMemo.find(k);
                if (it != gtMemo.end()) return it->second;
                const int v = terrainTopAt(cx, cz); gtMemo[k] = v; return v;
            };
            // Fence POLICY (CityForgePlan M3): core ring unfenced, flush buildings unfenced,
            // seeded fraction of the rest — shouldFencePlot owns the rules.
            Core::FencePolicy fencePol;
            fencePol.fraction = fenceFraction;
            if (mainStreetMode && msl.hasSquare && coreRing > 0) {
                fencePol.hasCore = true;
                fencePol.coreRing = coreRing;
                fencePol.coreCu = msl.marketSquare.x + msl.marketSquare.w / 2;
                fencePol.coreCv = msl.marketSquare.z + msl.marketSquare.d / 2;
            }
            Core::StructureResult fenceBatch;   // bulk emit — one place() for ALL parcels
            long fenceMicros = 0; int parcels = 0, unfenced = 0, pinchedRuns = 0, skippedFailed = 0;
            const std::set<int> failedPlotSet = SettlementBuildService::failedPlots(*lotFailuresP, lotToPlot);
            for (size_t pi = 0; pi < layout.plots.size(); ++pi) {
                const auto& pl = layout.plots[pi];
                if (failedPlotSet.count(static_cast<int>(pi))) { ++skippedFailed; continue; }   // M0: a refused lot gets no fence
                const Core::Rect& pr = pl.rect;
                if (pr.w < 2 || pr.d < 2) continue;
                // Gate side: a main-street parcel opens onto ITS street (the burgage frontage);
                // a scatter parcel faces the settlement centroid / path network.
                char gate;
                int doorRunMicroX = -1, doorRunMicroZ = -1;   // front-door midpoint (local micro)
                if ((mainStreetMode || mapLots) && pi < msl.assigned.size()) {
                    const auto& ap = msl.assigned[pi];
                    gate = ap.streetSide;   // M5a: a map lot's gate opens onto ITS way (the side the path arrives on)
                    if (!Core::shouldFencePlot(static_cast<int>(pi), seed, pr, ap.footprint,
                                               fencePol)) {
                        ++unfenced;
                        LOG_INFO_FMT("Settlement", "fences: plot " << pi << " (" << ap.typology << ") unfenced by policy");   // the audit's F6
                        continue;
                    }
                    // The gate must land on the FRONT DOOR: the paver's spur anchor is the
                    // footprint's front-wall midpoint — project it onto the gate side's run.
                    doorRunMicroX = (ap.footprint.x + ap.footprint.w / 2) * 9 + 4;
                    doorRunMicroZ = (ap.footprint.z + ap.footprint.d / 2) * 9 + 4;
                } else {
                    const double pcx = ox + pr.x + pr.w / 2.0, pcz = oz + pr.z + pr.d / 2.0;
                    gate = (std::abs(scx - pcx) > std::abs(scz - pcz)) ? (scx > pcx ? 'E' : 'W')
                                                                       : (scz > pcz ? 'N' : 'S');
                }
                ++parcels;
                // stamp one parcel edge: run along an axis at a fixed boundary cube row; leave the gate gap.
                const int NDX[4] = {1, -1, 0, 0}, NDZ[4] = {0, 0, 1, -1};
                // KI-5f: runs are MICRO-precise (FenceRun) so all four ends land exactly
                // on the corner-plane intersections — cube-granular spans made the N/E
                // planes miss the perpendicular fence by up to 8 micro (ragged corners).
                auto stampEdge = [&](const Core::FenceRun& run) {
                    const int runLenMicro = run.toMicro - run.fromMicro;
                    if (runLenMicro <= 0) return;
                    const Core::FenceProfile prof = Core::planFenceProfile(
                        runLenMicro, fH, fSp, fRails, fenceType, 1, run.cornerPosts);
                    if (!prof.ok) return;
                    int gLo = -1, gHi = -1;
                    if (run.side == gate) {
                        // Cube-aligned gate window. With a known front door (main-street
                        // plots) the gate TRACKS the door's run coordinate (M3 — user find:
                        // gates didn't match the entrance path); otherwise the legacy
                        // centred window (its centering nuance is auditor-pinned).
                        const int pref = run.alongX ? doorRunMicroX - run.fromMicro
                                                    : doorRunMicroZ - run.fromMicro;
                        if (doorRunMicroX >= 0)
                            Core::fenceGateWindowAt(runLenMicro, gateW, pref, gLo, gHi);
                        else
                            Core::fenceGateWindow(runLenMicro, gateW, gLo, gHi);
                    }
                    for (const auto& c : prof.cells) {
                        if (c.u >= gLo && c.u < gHi) continue;                 // gate opening
                        const int wx = run.alongX ? ox * 9 + run.fromMicro + c.u
                                                  : ox * 9 + run.fixedMicro + c.w;
                        const int wz = run.alongX ? oz * 9 + run.fixedMicro + c.w
                                                  : oz * 9 + run.fromMicro + c.u;
                        const int ccx = fl9(wx), ccz = fl9(wz);
                        if (pavedCols.count({ccx, ccz})) continue;            // V1: gap where a path crosses (gate straddle)
                        const int g0 = gtAt(ccx, ccz);
                        bool cliff = false;                                    // V2: don't fence along a >=2-cube terrain step
                        for (int k = 0; k < 4; ++k)
                            if (std::abs(gtAt(ccx + NDX[k], ccz + NDZ[k]) - g0) >= 2) { cliff = true; break; }
                        if (cliff) continue;
                        const int base = (g0 + 1) * 9;                         // top face of terrain
                        emitMicro(fenceBatch, wx, base + c.y, wz, fenceMat);   // M0: program material
                    }
                };
                // KI-5f: composition from planParcelFenceRuns — every run ends exactly on
                // the corner intersections; one post per corner (endPosts mechanism),
                // perpendicular rails reach it (duplicate cells at the shared corner
                // column are deduped by place()).
                // Ravenmere G-78: a plane that would leave less than the settlement's built
                // corridor minimum of clear width against a NEIGHBOUR's wall is dropped (the
                // side stays open). The minimum is SettlementWalkability's
                // kMinCorridorWidthCubes (2 cubes: the agent box needs 5 micro, boundaries are
                // planned per cube while fences/walls eat micro rows off both faces, and it is
                // the fence stamper's own gate width) - the measured 1.0 m alley with a proud
                // corner quoin (1/3 cube) left 0.11 m of slack.
                constexpr int kMinAlleyCells = Core::kMinCorridorWidthCubes;
                std::vector<Core::CubeRect> nbs;
                if (mainStreetMode)
                    for (size_t j = 0; j < msl.assigned.size(); ++j) {
                        if (j == pi) continue;
                        const auto& f = msl.assigned[j].footprint;
                        nbs.push_back({f.x, f.z, f.w, f.d});
                    }
                auto runs = Core::planParcelFenceRuns(pr.x, pr.z, pr.w, pr.d);
                bool droppedSide[4] = {false, false, false, false};   // W, E, S, N
                auto sideIdx = [](char c) { return c == 'W' ? 0 : c == 'E' ? 1 : c == 'S' ? 2 : 3; };
                for (const auto& run : runs)
                    if (Core::fenceRunPinchesNeighbour(run, pr.x, pr.z, pr.w, pr.d, nbs, kMinAlleyCells)) {
                        droppedSide[sideIdx(run.side)] = true;
                        ++pinchedRuns;
                    }
                for (auto run : runs) {
                    if (droppedSide[sideIdx(run.side)]) continue;
                    // A surviving run must not plant its corner post on the dropped plane's
                    // pinch line either: pull it back by the alley width.
                    if (!Core::trimFenceRunAtDroppedCorners(run, droppedSide[0], droppedSide[1],
                                                            droppedSide[2], droppedSide[3], kMinAlleyCells))
                        continue;
                    stampEdge(run);
                }
            }
            // M5c-2 (D58 PROPOSED): each CROFT is fenced on its three outer sides - the side it shares with its toft
            // (the lot's street side, seen from the croft) stays open; no gate; a failed lot's croft gets none. The
            // same profile, the same per-column seat on the terrain top, the same skips (a paved column, a step of
            // 2 cubes or more) as a parcel's runs. The boundary TYPE is a design stand-in (banks, ditches and hedges
            // are attested, with no sizes).
            int croftsFenced = 0; size_t croftFenceEmitted = 0;
            if (mapLots)
                for (const auto& a : siteMap.areas) {
                    if (a.landuse != "croft" || a.rect.w < 2 || a.rect.d < 2) continue;
                    const Core::MapLot* owner = nullptr; size_t ownerIdx = 0;
                    for (size_t li = 0; li < siteMap.lots.size(); ++li) if (siteMap.lots[li].id == a.lot) { owner = &siteMap.lots[li]; ownerIdx = li; }
                    if (!owner || failedPlotSet.count(static_cast<int>(ownerIdx))) continue;
                    const char open = Core::SettlementMap::sideChar(owner->orientation);
                    const size_t before = fenceBatch.voxels.size();
                    static const int CDX[4] = {1, -1, 0, 0}, CDZ[4] = {0, 0, 1, -1};
                    for (const auto& run : Core::planParcelFenceRuns(a.rect.x, a.rect.z, a.rect.w, a.rect.d)) {
                        if (run.side == open) continue;
                        const int runLenMicro = run.toMicro - run.fromMicro;
                        if (runLenMicro <= 0) continue;
                        const Core::FenceProfile prof = Core::planFenceProfile(runLenMicro, fH, fSp, fRails, fenceType, 1, run.cornerPosts);
                        if (!prof.ok) continue;
                        for (const auto& c : prof.cells) {
                            const int wx = run.alongX ? ox * 9 + run.fromMicro + c.u : ox * 9 + run.fixedMicro + c.w;
                            const int wz = run.alongX ? oz * 9 + run.fixedMicro + c.w : oz * 9 + run.fromMicro + c.u;
                            const int ccx = fl9(wx), ccz = fl9(wz);
                            if (pavedCols.count({ccx, ccz})) continue;
                            const int g0 = gtAt(ccx, ccz);
                            bool cliff = false;
                            for (int k = 0; k < 4; ++k) if (std::abs(gtAt(ccx + CDX[k], ccz + CDZ[k]) - g0) >= 2) { cliff = true; break; }
                            if (cliff) continue;
                            emitMicro(fenceBatch, wx, (g0 + 1) * 9 + c.y, wz, fenceMat);
                        }
                    }
                    if (fenceBatch.voxels.size() > before) ++croftsFenced;
                    croftFenceEmitted += fenceBatch.voxels.size() - before;
                }
            pathsJson["crofts_fenced"] = croftsFenced;
            pathsJson["croft_fence_micros_emitted"] = croftFenceEmitted;
            if (mapLots) LOG_INFO_FMT("Settlement", "fences: " << croftsFenced << " crofts fenced on three sides, " << croftFenceEmitted << " micros emitted");
            fenceMicros = Core::StructureGenerator::place(chunkManager, fenceBatch).placed;
            LOG_INFO_FMT("Settlement", "fences: " << parcels << " parcels fenced, " << unfenced
                         << " unfenced by policy, " << pinchedRuns << " runs dropped (alley < 2 cells to a neighbour wall), "
                         << fenceMicros << " micros (picket, " << fH << "-micro tall, posts @" << fSp << ")");
            pathsJson["fence_runs_dropped_for_alley"] = pinchedRuns;
            pathsJson["parcels"] = parcels;
            pathsJson["unfenced_by_policy"] = unfenced;
            pathsJson["fence_skipped_failed_lots"] = skippedFailed;
            pathsJson["fence_micros"] = fenceMicros;
            pathsJson["fence_type"] = Core::fenceTypeToString(fenceType);
            }});
        }

        // YARD PROPS + the shared WELL (#29/#25 minimum slice), as ONE work unit: a woodpile
        // behind each house + a kitchen-garden bed in the open toft (planYardProps); tier
        // `public.well` anchors the market square (town) or the street verge (village).
        // Skips are COUNTED, never silent.
        if (mainStreetMode && placedObjectManager && objectTemplateManager && chunkManager) {
            postBuildUnits.push_back({"yard props + well",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, msl, ox, oz, seed, terrainTopAt, pubSpec = tierP->pub, propsJsonP,
                 lotFailuresP = res.lotFailures, lotToPlot, mapWell, mapWellCell, sharedPropBoxes]() {
            if (!chunkManager || !placedObjectManager || !objectTemplateManager) return;
            int propsPlaced = 0, propsSkipped = 0;
            auto spawnProp = [&](const std::string& type, int cx, int cz, int rot) -> bool {
                const std::string tmpl = Core::FurnitureCatalog::templateFor(type);
                if (tmpl.empty() || !objectTemplateManager->getTemplate(tmpl)) return false;
                const int gy = terrainTopAt(cx, cz) + 1;             // stand on the ground/paving
                const std::string id = placedObjectManager->placeTemplateMicro(tmpl, glm::ivec3(cx * 9, gy * 9, cz * 9), rot, "");
                if (id.empty()) return false;
                if (const Core::PlacedObject* po = placedObjectManager->get(id))
                    sharedPropBoxes->push_back({po->boundingMin, po->boundingMax});   // O9: the sweep keeps these cells
                return true;
            };
            const std::set<int> failedPlotSet = SettlementBuildService::failedPlots(*lotFailuresP, lotToPlot);
            int propsSkippedFailedLots = 0;
            for (size_t pi = 0; pi < msl.assigned.size(); ++pi) {
                if (failedPlotSet.count(static_cast<int>(pi))) { ++propsSkippedFailedLots; continue; }   // M0
                const auto& ap = msl.assigned[pi];
                for (const auto& yp : Core::planYardProps(ap, seed))
                    (spawnProp(yp.type, ox + yp.cx, oz + yp.cz, yp.rotDeg) ? ++propsPlaced
                                                                           : ++propsSkipped);
            }
            // Square features (well/statue/stalls) are NOT placed here: the square is part of
            // the swept road band, and the late "street sweep" unit clears whole cells over it
            // — anything dressed onto the square before the sweep is silently erased (found
            // live 2026-08-26: stalls registered but voxel-gone). The dedicated "square
            // dressing" unit AFTER the sweep owns them now.
            if (!msl.hasSquare && pubSpec.well) {     // village: the main street's verge, mid-length
                const Core::Rect& ms = msl.mainStreet;
                const bool msAlongX = ms.w >= ms.d;
                // M5b-1: a map build's primary way is a polyline - the planner's projection names the verge cell
                const int wcx = mapWell ? ox + mapWellCell.x : ox + (msAlongX ? ms.x + ms.w / 2 : ms.x + 1);
                const int wcz = mapWell ? oz + mapWellCell.y : oz + (msAlongX ? ms.z + 1 : ms.z + ms.d / 2);
                (spawnProp("well", wcx, wcz, 0) ? ++propsPlaced : ++propsSkipped);
            }
            LOG_INFO_FMT("Settlement", "yard props: " << propsPlaced << " placed, "
                         << propsSkipped << " skipped");
            (*propsJsonP) = {{"placed", propsPlaced}, {"skipped", propsSkipped},
                             {"skipped_failed_lots", propsSkippedFailedLots}};
            }});
        }

        // Buildings LAST (site prep — terrace/streets/fences/props — must precede them).
        for (auto& bu : buildingUnits) units.push_back(std::move(bu));
        for (auto& pu : postBuildUnits) units.push_back(std::move(pu));   // M0: lot dressing AFTER the lots exist

        // Street sweep AFTER the buildings: construction drops debris on finished
        // roads (site prep undermines a roadside tree -> U4 fells it -> the trunk
        // retires as static voxels across the street). Re-clear the walkable band
        // recorded by the street unit so the road the nav rebuild sees is the road
        // NPCs actually get.
        units.push_back({"street sweep",
            [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, sharedRoadBand, sharedStamp, sharedSides, groundMicro, pathsJsonP, emitMicro, bFoot, sharedPropBoxes,
             sweepMat = (programMode && tierP ? tierP->street.material
                                             : std::string("Gravel"))]() {
            if (!chunkManager || sharedRoadBand->empty()) return;
            // M5b-1 (chain 103): never sweep a cube inside a BUILDING's footprint (walls included) - a setback-0 lot's
            // doorway cube abuts the way's capsule, counts as a band cube, and was hollowed to the paving's level
            // (the town's hall_house @13514 and blacksmith @13503: the doorway floor 11-12 micro under the threshold).
            // O9: nor a cube inside a prop this build placed before the sweep (the well on the way's verge, the yard
            // props). The selection is Core::planStreetSweep (SettlementBuildServiceTest.SweepNeverErasesPlacedObjectCells).
            const Core::SweepPlan sweepPlan = Core::planStreetSweep(*sharedRoadBand, bFoot, *sharedPropBoxes);
            // D73 (pm_chain567.txt, chains 575 / 578): the sweep clears whole cells beside a cut way too - the cutting's SIDE.
            // What stands there JUST BEFORE the sweep is kept: for each side column of a cell it clears (not a column
            // paved by now - the spurs' too), the solid run standing up from the bottom of the swept band, capped at the
            // ground the column had before the ways (debris lying on the ground is still swept). Put back after the re-stamp.
            struct SideKeep { int x, z, from, to; const std::string* mat; };
            std::vector<SideKeep> sideKeeps;
            if (!sharedSides->empty()) {
                const auto f9 = [](int v) { return v >= 0 ? v / 9 : -((-v + 8) / 9); };
                std::map<std::pair<int, int>, std::pair<int, int>> band;   // swept cell -> its lowest and highest swept cube
                for (const auto& wp : sweepPlan.cells) {
                    auto it = band.find({wp.x, wp.z});
                    if (it == band.end()) band[{wp.x, wp.z}] = {wp.y, wp.y};
                    else { it->second.first = std::min(it->second.first, wp.y); it->second.second = std::max(it->second.second, wp.y); }
                }
                std::set<std::pair<int, int>> pavedNow, done;
                for (const auto& st : *sharedStamp) pavedNow.insert({st.x, st.z});
                for (const auto& sc : *sharedSides) {
                    const auto it = band.find({f9(sc.x), f9(sc.z)});
                    if (it == band.end() || pavedNow.count({sc.x, sc.z}) || !done.insert({sc.x, sc.z}).second) continue;
                    const int y0 = it->second.first * 9;
                    if (!chunkManager->occupiedMicro(glm::ivec3(sc.x, y0 - 1, sc.z))) continue;   // nothing stands up from below the band
                    const int cap = std::min(sc.ground - 1, (it->second.second + 1) * 9 - 1);
                    int top = y0 - 1;
                    while (top + 1 <= cap && chunkManager->occupiedMicro(glm::ivec3(sc.x, top + 1, sc.z))) ++top;
                    if (top >= y0) sideKeeps.push_back({sc.x, sc.z, y0, top, &sc.mat});
                }
            }
            const int keptForBuildings = sweepPlan.keptForBuildings;
            // PORTED (voxfound): the branch gathered sweepPlan.cells per Chunk and wiped them at every resolution
            // (Chunk::clearCellsBulk + markChunkDirty). Main's whole-cube clear is StructureGenerator::removeVoxels (air
            // over the cube's 8 x 8 x 8 voxels through the voxFoundWrite hook; 0 without the hook). `swept` keeps
            // clearCellsBulk's meaning - the cells HANDED over (chain 221) - and the voxels that changed are logged.
            // UNVERIFIED, and it CHANGES main's behaviour (main: swept = 0, D4 finding). Hazard to measure before
            // trusting it: on the 1/8 m world the ground can stand PART-WAY up the band's lowest cube; a whole-cube
            // clear takes that ground too, and the re-stamp below only refills from each column's recorded start row.
            int swept = 0;
            long sweptVoxels = 0;
            // REHEARSAL (pm_rehearsal_merge.txt): OFF, as on main, until measured - a whole-cube clear can take ground that
            // stands part-way up the band's lowest cube on the 1/8 m world. The ported call is kept below for that measurement.
            constexpr bool kSweepOnTheSwitchedWorld = false;
            if (kSweepOnTheSwitchedWorld && chunkManager->voxFoundWrite() && !sweepPlan.cells.empty()) {
                sweptVoxels = Core::StructureGenerator::removeVoxels(chunkManager, sweepPlan.cells);
                swept = static_cast<int>(sweepPlan.cells.size());
            }
            LOG_INFO_FMT("Settlement", "street sweep: " << sweptVoxels << " voxels changed over the " << swept << " cells handed to the clear");
            // The sweep clears WHOLE cells, pavement included — re-stamp the paving
            // from the street unit's recorded per-column stamp (idempotent bulk place).
            long restamped = 0;
            if (!sharedStamp->empty()) {
                Core::StructureResult re;
                for (const auto& s : *sharedStamp)
                    for (int my = s.y; my <= s.w; ++my)
                        emitMicro(re, s.x, my, s.z, sweepMat);
                restamped = Core::StructureGenerator::place(chunkManager, re).placed;
            }
            long sidesRestored = static_cast<long>(sideKeeps.size());
            if (!sideKeeps.empty()) {
                Core::StructureResult sideBatch;
                for (const auto& k : sideKeeps)
                    for (int my = k.from; my <= k.to; ++my) emitMicro(sideBatch, k.x, my, k.z, *k.mat);
                Core::StructureGenerator::place(chunkManager, sideBatch);
            }
            (*pathsJsonP)["sweep_side_columns_restored"] = sidesRestored;
            LOG_INFO_FMT("Settlement", "street sweep: " << sidesRestored << " cut-side columns put back; " << swept << " cells cleared over "
                         << sharedRoadBand->size() << " band cells (" << keptForBuildings << " inside a building's footprint kept, "
                         << sweepPlan.keptForObjects << " inside one of " << sharedPropBoxes->size() << " placed props' boxes kept), "
                         << restamped << " paving micros re-stamped");
        }});

        // CIRCUIT WALL (place_town_wall #42, CityForgePlan M7). The band sits OUTSIDE the
        // built site, so it cannot land on a plot; every street that reaches the edge gets a
        // gate, and an ungateable street REFUSES the whole circuit rather than walling a road
        // in. Runs after the buildings so nothing later clears it, before the nav rebuild so
        // pathing sees both the wall and its gateways.
        if (chunkManager && programMode && tierP && tierP->walls.enabled) {
            units.push_back({"raising the town wall",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo,
                 spec = tierP->walls, layout, buildings, ox, oz, W, D, terrainTopAt, pathsJsonP, roadAtWorld, sharedWallCrossings, findWallCrossings, sharedWallGates, sharedWallTowers,
                 mapWall = siteMap.wall, mapBuild = mapLots,
                 mapWayLines = [&siteMap]() {   // O36 (b): each way's cell line (the straight runs between its nodes), by way id
                     std::map<int, std::vector<glm::ivec2>> m;
                     for (const auto& w : siteMap.ways) {
                         std::vector<glm::ivec2>& line = m[w.id];
                         for (int nid : w.nodes) if (const Core::MapNode* nd = siteMap.node(nid)) {
                             if (line.empty()) { line.push_back({nd->x, nd->z}); continue; }
                             glm::ivec2 at = line.back();
                             while (at.x != nd->x || at.y != nd->z) { at.x += (nd->x > at.x) - (nd->x < at.x); at.y += (nd->z > at.y) - (nd->z < at.y); line.push_back(at); }
                         }
                     }
                     return m;
                 }(),
                 mapWayNodes = [&siteMap]() { std::vector<glm::ivec2> v; for (const auto& w : siteMap.ways) for (const int id : w.nodes) if (const Core::MapNode* nd = siteMap.node(id)) v.push_back({nd->x, nd->z}); return v; }()]() {
            if (!chunkManager) return;
            std::vector<Core::Rect> footprints;
            footprints.reserve(buildings.size());
            for (const auto& b : buildings) footprints.push_back(b.footprint);
            // M5d-2b (D63 PROPOSED): a build from the MAP stamps the map's wall - its ring and the ring's outward
            // neighbours as the two-cube band, its gates as openings, nothing over a water gap. A map that asked for
            // a wall and could not plan one builds NONE and says so. Only a build without a map (the legacy layout)
            // keeps planTownWall's rectangle. NO TOWERS on the map's wall yet (D64 is not built): said in the record.
            const bool fromMap = mapBuild && mapWall.present && mapWall.ring.size() >= 8;
            if (mapBuild && !fromMap) {
                const std::string why = mapWall.refusal.empty() ? std::string("the map carries no wall") : mapWall.refusal;
                LOG_WARN_FMT("Settlement", "town wall NOT BUILT: " << why);
                (*pathsJsonP)["town_wall"] = {{"built", false}, {"refusal", why}, {"source", "map"}};
                return;
            }
            const Core::TownWallPlan wp = fromMap ? Core::TownWallPlan{} : Core::planTownWall(
                Core::Rect{0, 0, W, D}, layout.streets, footprints, spec);
            if (!fromMap && !wp.ok) {
                LOG_WARN_FMT("Settlement", "town wall REFUSED: " << wp.refusal);
                (*pathsJsonP)["town_wall"] = {{"built", false}, {"refusal", wp.refusal}, {"source", "site_rect"}};
                return;
            }
            // Gate cells (cube columns left open for the passage) — a set so the run stamp
            // can skip them without caring which gate they belong to.
            std::set<std::pair<int, int>> gateCols;
            for (const auto& g : wp.gates)
                for (int x = g.opening.x; x < g.opening.x1(); ++x)
                    for (int z = g.opening.z; z < g.opening.z1(); ++z)
                        gateCols.insert({x, z});
            // M5d-2b: the map's band. inside = what a flood from outside the ring's box cannot reach; the outer course =
            // every cell 8-adjacent to a ring cell that is neither ring nor inside. A ring cell is a GATE column within
            // half a gate's width of the gate along the ring; an outer cell is one when any ring cell it touches is. A
            // ring cell in a water gap gets no column; an outer cell gets none when every ring cell it touches is in one.
            struct MapBandCell { int x, z; bool outer; };
            std::vector<MapBandCell> mapBand;
            std::set<std::pair<int, int>> mapInside;
            int mapGapColumns = 0;
            if (fromMap) {
                const size_t n = mapWall.ring.size();
                std::map<std::pair<int, int>, size_t> ringAt;
                int bx0 = INT_MAX, bz0 = INT_MAX, bx1 = INT_MIN, bz1 = INT_MIN;
                for (size_t i = 0; i < n; ++i) {
                    ringAt[{mapWall.ring[i].x, mapWall.ring[i].z}] = i;
                    bx0 = std::min(bx0, mapWall.ring[i].x); bz0 = std::min(bz0, mapWall.ring[i].z);
                    bx1 = std::max(bx1, mapWall.ring[i].x); bz1 = std::max(bz1, mapWall.ring[i].z);
                }
                bx0 -= 2; bz0 -= 2; bx1 += 3; bz1 += 3;
                const int GW = bx1 - bx0, GD = bz1 - bz0;
                std::vector<uint8_t> outside(static_cast<size_t>(GW) * GD, 0);
                std::vector<std::pair<int, int>> stack{{bx0, bz0}};
                outside[0] = 1;
                while (!stack.empty()) {
                    const auto c = stack.back(); stack.pop_back();
                    static const int DX[4] = {1, -1, 0, 0}, DZ[4] = {0, 0, 1, -1};
                    for (int k = 0; k < 4; ++k) {
                        const int nx = c.first + DX[k], nz = c.second + DZ[k];
                        if (nx < bx0 || nz < bz0 || nx >= bx1 || nz >= bz1) continue;
                        const size_t gi = static_cast<size_t>(nz - bz0) * GW + static_cast<size_t>(nx - bx0);
                        if (outside[gi] || ringAt.count({nx, nz})) continue;
                        outside[gi] = 1; stack.push_back({nx, nz});
                    }
                }
                for (int z = bz0; z < bz1; ++z) for (int x = bx0; x < bx1; ++x)
                    if (!outside[static_cast<size_t>(z - bz0) * GW + static_cast<size_t>(x - bx0)] && !ringAt.count({x, z})) mapInside.insert({x, z});
                std::vector<uint8_t> isGate(n, 0), isGap(n, 0);
                for (const auto& g : mapWall.gates) {
                    const auto it = ringAt.find({g.x, g.z});
                    if (it == ringAt.end()) continue;
                    const size_t half = static_cast<size_t>(std::max(1, g.width / 2));
                    for (size_t d = 0; d <= half && d < n; ++d) { isGate[(it->second + d) % n] = 1; isGate[(it->second + n - d) % n] = 1; }
                }
                for (const auto& g : mapWall.waterGaps) {
                    const auto it = ringAt.find({g.x, g.z});
                    if (it == ringAt.end()) continue;
                    for (int d = 0; d < g.cells; ++d) isGap[(it->second + static_cast<size_t>(d)) % n] = 1;
                }
                std::map<std::pair<int, int>, std::pair<bool, bool>> outerCells;   // cell -> (touches a gate ring cell, touches a ring cell not in a gap)
                for (size_t i = 0; i < n; ++i) {
                    const int rx = mapWall.ring[i].x, rz = mapWall.ring[i].z;
                    if (isGap[i]) ++mapGapColumns; else mapBand.push_back({rx, rz, false});
                    if (isGate[i]) gateCols.insert({rx, rz});
                    for (int dz = -1; dz <= 1; ++dz) for (int dx = -1; dx <= 1; ++dx) {
                        const std::pair<int, int> c{rx + dx, rz + dz};
                        if (ringAt.count(c) || mapInside.count(c)) continue;
                        auto& f = outerCells[c];
                        if (isGate[i]) f.first = true;
                        if (!isGap[i]) f.second = true;
                    }
                }
                for (const auto& [c, f] : outerCells) {
                    if (!f.second) { ++mapGapColumns; continue; }
                    mapBand.push_back({c.first, c.second, true});
                    if (f.first) gateCols.insert(c);
                }
                for (const auto& g : mapWall.gates) {   // chain 271: each gate's passage, along the ring's normal at the gate cell
                    const std::string gateLabel = "through the wall's gate @" + std::to_string(ox + g.x) + "," + std::to_string(oz + g.z) + (g.way < 0 ? " (the world road)" : " (way " + std::to_string(g.way) + ")");
                    const auto it = ringAt.find({g.x, g.z});
                    // the audit of M5d-2: a gate off the ring, or on a corner where neither axis has one side in and one
                    // out, was silently dropped - it is recorded UNPLACED and the gate counts it skipped (refusing the build)
                    if (it == ringAt.end()) { sharedWallGates->push_back({{0, 0}, {0, 0}, gateLabel, false}); continue; }
                    bool resolved = false;
                    const auto& a = mapWall.ring[(it->second + n - 1) % n]; const auto& b = mapWall.ring[(it->second + 1) % n];
                    const int tx = (b.x > a.x) - (b.x < a.x), tz = (b.z > a.z) - (b.z < a.z);
                    int nx = (tz != 0 && tx == 0) ? 1 : 0, nz = (tx != 0 && tz == 0) ? 1 : 0;   // across a straight stretch
                    if (nx == 0 && nz == 0) { nx = 1; }                                        // a gate ON a corner: try x, then z below
                    for (int attempt = 0; attempt < 2; ++attempt) {
                        const bool plusIn = mapInside.count({g.x + nx, g.z + nz}) > 0, minusIn = mapInside.count({g.x - nx, g.z - nz}) > 0;
                        if (plusIn != minusIn) {
                            const int s2 = plusIn ? -1 : 1;   // outward
                            glm::ivec2 gin(g.x - s2 * nx * 3, g.z - s2 * nz * 3), gout(g.x + s2 * nx * 3, g.z + s2 * nz * 3);
                            // O36 (b) (pm_chain442.txt): at a CORNER of the ring the axis normal's end can lie on the ring's other
                            // arm - the walk was then seated on top of the wall and "blocked" (the creek city, way 2 on the
                            // diagonal through a corner). The passage is then taken ALONG THE WAY: from the way's cell nearest
                            // the gate, the first cell each way along its line that is at least 3 from the gate and off the
                            // ring - one inside the ring, one not.
                            if (g.way >= 0 && (ringAt.count({gin.x, gin.y}) || ringAt.count({gout.x, gout.y}))) {
                                const auto lit = mapWayLines.find(g.way);
                                const std::vector<glm::ivec2> line = lit != mapWayLines.end() ? lit->second : std::vector<glm::ivec2>();
                                int near = -1, best = INT_MAX;
                                for (int i = 0; i < static_cast<int>(line.size()); ++i) { const int d = std::abs(line[i].x - g.x) + std::abs(line[i].y - g.z); if (d < best) { best = d; near = i; } }
                                const auto pick = [&](int step, glm::ivec2& outCell) {
                                    for (int i = near + step; i >= 0 && i < static_cast<int>(line.size()); i += step) {
                                        const glm::ivec2 c = line[i];
                                        if (std::max(std::abs(c.x - g.x), std::abs(c.y - g.z)) < 3) continue;
                                        bool underWall = false;   // chain 447: an end on the band's outer row (the ring is its inner line) was seated on the wall too
                                        for (int dz = -2; dz <= 2 && !underWall; ++dz) for (int dx = -2; dx <= 2 && !underWall; ++dx) underWall = ringAt.count({c.x + dx, c.y + dz}) > 0;
                                        if (underWall) continue;
                                        outCell = c; return true;
                                    }
                                    return false;
                                };
                                glm::ivec2 p0, p1;
                                if (near >= 0 && pick(-1, p0) && pick(+1, p1)) {
                                    const bool in0 = mapInside.count({p0.x, p0.y}) > 0, in1 = mapInside.count({p1.x, p1.y}) > 0;
                                    if (in0 != in1) { gin = in0 ? p0 : p1; gout = in0 ? p1 : p0; }
                                }
                            }
                            sharedWallGates->push_back({{ox + gin.x, oz + gin.y}, {ox + gout.x, oz + gout.y}, gateLabel, true});
                            resolved = true;
                            break;
                        }
                        std::swap(nx, nz);
                    }
                    if (!resolved) sharedWallGates->push_back({{0, 0}, {0, 0}, gateLabel, false});
                }
            }
            for (const auto& g : wp.gates) {   // the rectangle's gates (a build without a map)
                const int cx = g.opening.x + g.opening.w / 2, cz = g.opening.z + g.opening.d / 2;
                const int nx = g.side == 'E' ? 1 : g.side == 'W' ? -1 : 0, nz = g.side == 'N' ? 1 : g.side == 'S' ? -1 : 0;
                sharedWallGates->push_back({{ox + cx - nx * 3, oz + cz - nz * 3}, {ox + cx + nx * 3, oz + cz + nz * 3},
                                            "through the wall's gate @" + std::to_string(ox + cx) + "," + std::to_string(oz + cz) + " (street width " + std::to_string(g.streetWidth) + ")", true});
            }

            // M5d-3 (D64 as refined, PROPOSED): the MAP's towers. The realizer re-plans each drum with the SAME spec the
            // planner used (muralTowerSpec) and builds it only when the doorway lands where the map says; a tower it
            // cannot build is recorded skipped and its cells stay the curtain's (no hole in the wall).
            struct MapTowerBuild { const Core::MapWall::Tower* tower; Core::TowerPlan plan; std::set<std::pair<int, int>> body; };
            std::vector<MapTowerBuild> mapTowers;
            nlohmann::json towersSkippedJ = nlohmann::json::array();
            std::set<std::pair<int, int>> mapTowerBody;
            if (fromMap)
                for (const auto& mt : mapWall.towers) {
                    if (!mt.built) { towersSkippedJ.push_back({{"x", ox + mt.cornerX}, {"z", oz + mt.cornerZ}, {"why", mt.skipped}}); continue; }
                    const Core::Rect bb = mt.bbox();
                    MapTowerBuild b{&mt, Core::planTower(bb, Core::muralTowerSpec(spec, mt.doorSide)), {}};
                    if (!b.plan.ok || bb.x + b.plan.doorCell.x != mt.doorX || bb.z + b.plan.doorCell.y != mt.doorZ) {
                        const std::string why = !b.plan.ok ? b.plan.refusal : std::string("the realizer's plan of the drum puts the doorway elsewhere than the map's record");
                        LOG_WARN_FMT("Settlement", "town wall: the tower at " << (ox + mt.x) << "," << (oz + mt.z) << " is NOT BUILT: " << why);
                        towersSkippedJ.push_back({{"x", ox + mt.cornerX}, {"z", oz + mt.cornerZ}, {"why", why}});
                        continue;
                    }
                    for (const auto& f : Core::towerFootprintCells(bb, spec.towerShape)) b.body.insert({bb.x + f.x, bb.z + f.y});
                    mapTowerBody.insert(b.body.begin(), b.body.end());
                    mapTowers.push_back(std::move(b));
                }
            int bandInTowers = 0;
            const int kGateClearCubes = spec.gateClearCubes;  // headroom under the gate lintel
            Core::StructureResult batch;
            // The wall must OWN its line. place() will not overwrite an occupied cell, so a
            // tree standing on the wall line silently punched a hole in the circuit (found by
            // an A/B of two identical cities: the plans matched cell-for-cell, the WORLD
            // differed by exactly the cells where flora stood). Every wall column is cleared
            // before it is stamped, the same way the street grader clears its corridor.
            std::vector<glm::ivec3> toClear;
            auto column = [&](int lx, int lz, int height, bool crenellate) {
                const int wx = ox + lx, wz = oz + lz;
                const int base = terrainTopAt(wx, wz) + 1;
                const bool isGate = gateCols.count({lx, lz}) > 0;
                // M5d-2b (chain 267): a GATE column is cleared from the lintel up only. What stands in the opening is
                // the road: clearing from the ground's top cube wiped the road's graded surface out of the gate and
                // left it stepped in whole cubes - the east road could be walked in and not out.
                for (int y = isGate ? base + kGateClearCubes : base; y <= base + height; ++y)
                    toClear.push_back(glm::ivec3(wx, y, wz));
                // A gate column starts ABOVE the passage: the wall bridges over the road.
                const int y0 = isGate ? base + kGateClearCubes : base;
                for (int y = y0; y < base + height; ++y) {
                    Core::VoxelPlacement v;
                    v.position = glm::ivec3(wx, y, wz);
                    v.material = spec.material;
                    batch.voxels.push_back(v);
                }
                // Merlons: every other cell of the OUTER course, one cube proud of the walk.
                if (crenellate && !isGate && ((lx + lz) % 2 == 0)) {
                    Core::VoxelPlacement m;
                    m.position = glm::ivec3(wx, base + height, wz);
                    m.material = spec.material;
                    batch.voxels.push_back(m);
                }
            };

            // The band: stamp each run, crenellating only its OUTERMOST cube course so the
            // inner course stays a clear wall-walk.
            const Core::Rect& o = wp.outerBound;
            for (const auto& r : wp.runs)
                for (int x = r.band.x; x < r.band.x1(); ++x)
                    for (int z = r.band.z; z < r.band.z1(); ++z) {
                        const bool outerCourse =
                            (r.side == 'W' && x == o.x)  || (r.side == 'E' && x == o.x1() - 1) ||
                            (r.side == 'S' && z == o.z)  || (r.side == 'N' && z == o.z1() - 1);
                        column(x, z, spec.heightCubes, spec.crenellations && outerCourse);
                    }
            for (const auto& c : mapBand) {   // M5d-2b; M5d-3: a band column inside a drum is the tower's
                if (mapTowerBody.count({c.x, c.z})) { ++bandInTowers; continue; }
                column(c.x, c.z, spec.heightCubes, spec.crenellations && c.outer);
            }
            // Corner towers: taller than the curtain, and topped the way real drums are —
            // a crenellated PARAPET (English/Welsh: Conwy, Caernarfon) or a CONICAL roof
            // (French/German: Carcassonne, the Loire). A bare cylinder is neither, which is
            // what the first pass built.
            const int towerH = spec.heightCubes + spec.towerExtraHeight;
            int towersUsable = 0;
            const bool conical = (spec.towerCap == "conical");
            for (const auto& tw : wp.towers) {
                const auto cells = Core::towerFootprintCells(tw, spec.towerShape);
                std::set<std::pair<int, int>> body;
                for (const auto& c : cells) body.insert({tw.x + c.x, tw.z + c.y});
                // A TOWER, not a drum-shaped pile: hollow shaft, a spiral stair whose treads
                // are subcube plates (3 micro — inside the agent's 4-micro step; a cube stair
                // is scenery), floors to arrive at, a doorway, and arrow loops. Planned by
                // TowerForge and proven climbable by a TraversalProbe in TowerForgeTest.
                Core::TowerSpec ts;
                ts.shape = spec.towerShape;
                ts.heightCubes = towerH;
                ts.storeyCubes = 3;
                ts.arrowLoops = true;
                ts.battlements = spec.crenellations && !conical;
                // Face the doorway INTO the town, so the stair is reached from the streets.
                ts.doorSide = (tw.z <= wp.outerBound.z + 1) ? 'N'
                            : (tw.z1() >= wp.outerBound.z1() - 1) ? 'S'
                            : (tw.x <= wp.outerBound.x + 1) ? 'E' : 'W';
                const Core::TowerPlan tp = Core::planTower(tw, ts);
                if (!tp.ok) {
                    // Honest fallback: a tower we cannot make usable is built solid and SAID
                    // so, rather than shipping a hollow shell nobody can enter.
                    LOG_WARN_FMT("Settlement", "tower at (" << tw.x << "," << tw.z
                                 << ") built solid: " << tp.refusal);
                    for (const auto& [wx, wz] : body) {
                        const bool rimCell = !body.count({wx + 1, wz}) || !body.count({wx - 1, wz}) ||
                                             !body.count({wx, wz + 1}) || !body.count({wx, wz - 1});
                        column(wx, wz, towerH, spec.crenellations && !conical && rimCell);
                    }
                } else {
                    ++towersUsable;
                    // Stamp the plan. Full 9-micro courses go in as CUBES; the 3-micro
                    // treads and floor slabs go in as SUBCUBE layers, which is what makes
                    // the stair climbable at all.
                    auto towerBaseMicro = [&](int lx, int lz) {
                        return (terrainTopAt(ox + lx, oz + lz) + 1) * 9;
                    };
                    auto emitRange = [&](int lx, int lz, int y0m, int y1m) {
                        const int wx = ox + lx, wz = oz + lz;
                        const int baseM = towerBaseMicro(lx, lz);
                        int y = y0m;
                        while (y < y1m) {
                            const int abs = baseM + y;
                            if (abs % 9 == 0 && y + 9 <= y1m) {
                                Core::VoxelPlacement v;
                                v.position = glm::ivec3(wx, abs / 9, wz);
                                v.material = spec.material;
                                batch.voxels.push_back(v);
                                toClear.push_back(v.position);
                                y += 9;
                            } else if (abs % 3 == 0 && y + 3 <= y1m) {
                                const int cubeY = abs / 9, sy = (abs % 9) / 3;
                                for (int sx = 0; sx < 3; ++sx)
                                    for (int sz = 0; sz < 3; ++sz) {
                                        Core::VoxelPlacement v;
                                        v.position = glm::ivec3(wx, cubeY, wz);
                                        v.level = Core::VoxelLevel::Subcube;
                                        v.subcubePos = glm::ivec3(sx, sy, sz);
                                        v.material = spec.material;
                                        batch.voxels.push_back(v);
                                    }
                                toClear.push_back(glm::ivec3(wx, cubeY, wz));
                                y += 3;
                            } else {
                                ++y;
                            }
                        }
                    };
                    for (const auto& w : tp.walls)
                        emitRange(tw.x + w.cx, tw.z + w.cz, w.fromMicroY, w.toMicroY);
                    for (const auto& pl : tp.plates)
                        emitRange(tw.x + pl.cx, tw.z + pl.cz, pl.yMicro,
                                  pl.yMicro + pl.thicknessMicro);
                    // Merlons on the rim top (the fighting deck), parapet form only.
                    if (spec.crenellations && !conical)
                        for (const auto& [wx, wz] : body) {
                            const bool rimCell = !body.count({wx + 1, wz}) || !body.count({wx - 1, wz}) ||
                                                 !body.count({wx, wz + 1}) || !body.count({wx, wz - 1});
                            if (!rimCell || ((wx + wz) % 2)) continue;
                            const int base = terrainTopAt(ox + wx, oz + wz) + 1;
                            Core::VoxelPlacement m;
                            m.position = glm::ivec3(ox + wx, base + towerH, oz + wz);
                            m.material = spec.material;
                            batch.voxels.push_back(m);
                            toClear.push_back(m.position);
                        }
                }
                if (!conical) continue;
                // CONICAL ("pepperpot") ROOF: rings of shrinking radius above the drum. The
                // rise is kRise courses PER inward step, so the cone stands about as tall as
                // it is wide — a one-course-per-step cone is a stubby cap, not a roof (built
                // that first and it read as a stone lid). Slate over the stone drum.
                constexpr int kRise = 2;
                const int cxA = tw.x, czA = tw.z;
                int y = 0;
                for (int lvl = 1;; ++lvl) {
                    Core::Rect shrunk{cxA + lvl, czA + lvl, tw.w - 2 * lvl, tw.d - 2 * lvl};
                    if (shrunk.w <= 0 || shrunk.d <= 0) break;
                    for (int rise = 0; rise < kRise; ++rise, ++y)
                        for (const auto& c : Core::towerFootprintCells(shrunk, spec.towerShape)) {
                            const int wx = ox + shrunk.x + c.x, wz = oz + shrunk.z + c.y;
                            const int base = terrainTopAt(wx, wz) + 1;
                            Core::VoxelPlacement v;
                            v.position = glm::ivec3(wx, base + towerH + y, wz);
                            v.material = "Slate";
                            batch.voxels.push_back(v);
                            toClear.push_back(v.position);
                        }
                }
                // Finial: one course closing the apex so the cone ends in a point, not a hole.
                {
                    const int wx = ox + cxA + tw.w / 2, wz = oz + czA + tw.d / 2;
                    Core::VoxelPlacement v;
                    v.position = glm::ivec3(wx, terrainTopAt(wx, wz) + 1 + towerH + y, wz);
                    v.material = "Slate";
                    batch.voxels.push_back(v);
                    toClear.push_back(v.position);
                }
            }

            // M5d-3: the MAP's towers. Unlike the legacy drums above (each column on its own ground top - sheared on a
            // slope), a map tower stands on ONE level: the ground top outside its doorway + 1, so the threshold meets
            // the ground it is entered from. The drum is cleared from that level up (dug where the ground is higher) and
            // founded solid from the ground up to it where the ground is lower.
            // NB the 9 micro per cube and 3 per subcube below are the present grid's, as in the legacy stamp above and
            // in TowerForge itself - to be converted with the 1/8 m voxel foundation (owner 2026-11-15), not before.
            int towerFoundationCubes = 0, towerDugColumns = 0;
            nlohmann::json towersBuiltJ = nlohmann::json::array();
            for (const auto& bt : mapTowers) {
                const Core::MapWall::Tower& mt = *bt.tower;
                const Core::Rect tw = mt.bbox();
                const int base = terrainTopAt(ox + mt.outX, oz + mt.outZ) + 1;
                const int baseM = base * 9;
                // the audit of M5d-3 (defect 2): the cell outside the door is the tower's only way in - whatever grew
                // there is cleared above the ground, to the gate's own clear height (the spec's, no new number)
                for (int y = base; y < base + spec.gateClearCubes; ++y) toClear.push_back(glm::ivec3(ox + mt.outX, y, oz + mt.outZ));
                int gLo = INT_MAX, gHi = INT_MIN;
                for (const auto& [lx, lz] : bt.body) { const int g = terrainTopAt(ox + lx, oz + lz) + 1; gLo = std::min(gLo, g); gHi = std::max(gHi, g); }
                towersBuiltJ.push_back({{"x", ox + mt.x}, {"z", oz + mt.z}, {"base", base}, {"ground_lo", gLo}, {"ground_hi", gHi}, {"door_side", std::string(1, mt.doorSide)}});
                for (const auto& [lx, lz] : bt.body) {
                    const int wx = ox + lx, wz = oz + lz;
                    const int g = terrainTopAt(wx, wz) + 1;
                    if (g > base) ++towerDugColumns;
                    for (int y = std::min(g, base); y <= base + towerH; ++y) toClear.push_back(glm::ivec3(wx, y, wz));
                    for (int y = g; y < base; ++y) {
                        Core::VoxelPlacement v;
                        v.position = glm::ivec3(wx, y, wz);
                        v.material = spec.material;
                        batch.voxels.push_back(v);
                        ++towerFoundationCubes;
                    }
                }
                auto emitFixed = [&](int lx, int lz, int y0m, int y1m) {
                    const int wx = ox + lx, wz = oz + lz;
                    int y = y0m;
                    while (y < y1m) {
                        const int abs = baseM + y;
                        if (abs % 9 == 0 && y + 9 <= y1m) {
                            Core::VoxelPlacement v;
                            v.position = glm::ivec3(wx, abs / 9, wz);
                            v.material = spec.material;
                            batch.voxels.push_back(v);
                            y += 9;
                        } else if (abs % 3 == 0 && y + 3 <= y1m) {
                            const int cubeY = abs / 9, sy = (abs % 9) / 3;
                            for (int sx = 0; sx < 3; ++sx)
                                for (int sz = 0; sz < 3; ++sz) {
                                    Core::VoxelPlacement v;
                                    v.position = glm::ivec3(wx, cubeY, wz);
                                    v.level = Core::VoxelLevel::Subcube;
                                    v.subcubePos = glm::ivec3(sx, sy, sz);
                                    v.material = spec.material;
                                    batch.voxels.push_back(v);
                                }
                            y += 3;
                        } else {
                            ++y;
                        }
                    }
                };
                for (const auto& w : bt.plan.walls) emitFixed(tw.x + w.cx, tw.z + w.cz, w.fromMicroY, w.toMicroY);
                for (const auto& pl : bt.plan.plates) emitFixed(tw.x + pl.cx, tw.z + pl.cz, pl.yMicro, pl.yMicro + pl.thicknessMicro);
                if (spec.crenellations && !conical)   // merlons on the rim top, parapet form only (a conical cap is NOT built on a map tower: recorded)
                    for (const auto& [lx, lz] : bt.body) {
                        const bool rimCell = !bt.body.count({lx + 1, lz}) || !bt.body.count({lx - 1, lz}) || !bt.body.count({lx, lz + 1}) || !bt.body.count({lx, lz - 1});
                        if (!rimCell || ((lx + lz) % 2)) continue;
                        Core::VoxelPlacement m;
                        m.position = glm::ivec3(ox + lx, base + towerH, oz + lz);
                        m.material = spec.material;
                        batch.voxels.push_back(m);
                    }
                WallTowerRoutes r;
                r.out = glm::ivec2(ox + mt.outX, oz + mt.outZ);
                const glm::ivec3 org((ox + tw.x) * 9, baseM, (oz + tw.z) * 9);
                r.doorFeet = org + bt.plan.doorFeetMicro;
                r.topFeet = org + bt.plan.topFeetMicro;
                r.lo = glm::ivec3((ox + tw.x - 3) * 9, baseM - 27, (oz + tw.z - 3) * 9);
                r.hi = glm::ivec3((ox + tw.x1() + 3) * 9, baseM + towerH * 9 + 36, (oz + tw.z1() + 3) * 9);
                r.label = "the wall's tower @" + std::to_string(ox + mt.x) + "," + std::to_string(oz + mt.z);
                int bestD = INT_MAX;
                for (const auto& nd : mapWayNodes) {
                    const int d = std::abs(nd.x - mt.outX) + std::abs(nd.y - mt.outZ);
                    if (d < bestD) { bestD = d; r.street = glm::ivec2(ox + nd.x, oz + nd.y); r.hasStreet = true; }
                }
                sharedWallTowers->push_back(r);
            }

            // Clear the wall line first (trees, undergrowth, anything standing in it), then
            // stamp — so the circuit is a pure function of the plan, not of what grew there.
            const int cleared = 0;   // D4 finding: gathered from today's Chunk store, always empty when switched
            const auto placed = Core::StructureGenerator::place(chunkManager, batch);
            LOG_INFO_FMT("Settlement", "town wall: " << placed.placed << " cubes, "
                         << wp.gates.size() << " gates, " << wp.towers.size()
                         << " towers (" << towersUsable << " walkable), line cleared "
                         << cleared << ", displaced " << placed.displaced);
            (*pathsJsonP)["town_wall"] = {{"built", true}, {"cubes", placed.placed},
                                          {"gates", wp.gates.size()},
                                          {"towers", wp.towers.size()}, {"towers_walkable", towersUsable},
                                          {"line_cleared", cleared},
                                          {"displaced", placed.displaced}};
            // M5d-1: the map now carries a wall of its own (SettlementMap::wall, a ring round the lots); THIS unit still
            // stamps the site rectangle. Said in the record so the disagreement is not silent (M5d-2 stamps the map's).
            (*pathsJsonP)["town_wall"]["source"] = fromMap ? "map" : "site_rect";
            if (fromMap) {   // M5d-2b: what was stamped, against the map (the test reads these against the map's own record)
                (*pathsJsonP)["town_wall"]["gates"] = mapWall.gates.size();
                (*pathsJsonP)["town_wall"]["ring_cells"] = mapWall.ring.size();
                (*pathsJsonP)["town_wall"]["band_columns"] = mapBand.size();
                (*pathsJsonP)["town_wall"]["gate_columns"] = gateCols.size();
                (*pathsJsonP)["town_wall"]["gap_columns"] = mapGapColumns;
                (*pathsJsonP)["town_wall"]["water_gaps"] = mapWall.waterGaps.size();
                // M5d-3: the map's towers (the legacy keys above count planTownWall's, none here)
                (*pathsJsonP)["town_wall"].erase("towers_walkable");   // the gate walks them: walkability.tower_routes / tower_blocked
                (*pathsJsonP)["town_wall"]["towers"] = mapTowers.size();
                (*pathsJsonP)["town_wall"]["tower_entries"] = mapWall.towers.size();
                (*pathsJsonP)["town_wall"]["towers_skipped"] = towersSkippedJ;
                (*pathsJsonP)["town_wall"]["band_columns_in_towers"] = bandInTowers;
                (*pathsJsonP)["town_wall"]["tower_foundation_cubes"] = towerFoundationCubes;
                (*pathsJsonP)["town_wall"]["tower_dug_columns"] = towerDugColumns;
                (*pathsJsonP)["town_wall"]["towers_built"] = towersBuiltJ;   // each: its one base level, the ground's range under its drum
                if (conical && !mapTowers.empty()) (*pathsJsonP)["town_wall"]["towers_cap_unbuilt"] = "conical";
                LOG_INFO_FMT("Settlement", "town wall: the MAP's ring - " << mapWall.ring.size() << " ring cells, " << mapBand.size() << " band columns ("
                             << bandInTowers << " inside a tower's drum, not stamped), " << gateCols.size() << " of them gate columns over " << mapWall.gates.size() << " gates, " << mapGapColumns
                             << " left open over water; towers: " << mapTowers.size() << " built of " << mapWall.towers.size() << " routed corners, " << towersSkippedJ.size()
                             << " not built" << (conical && !mapTowers.empty() ? " (the conical cap is NOT built on a map tower)" : ""));
            }
            {   // M5d-2a: where this wall's band stands on the world road (the gate walks each)
                std::set<std::pair<int, int>> band;
                for (const auto& r : wp.runs)
                    for (int x = r.band.x; x < r.band.x1(); ++x) for (int z = r.band.z; z < r.band.z1(); ++z) band.insert({ox + x, oz + z});
                for (const auto& c : mapBand) band.insert({ox + c.x, oz + c.z});
                const Core::Rect ib = wp.innerBound;
                if (fromMap)
                    findWallCrossings(band, [&mapInside, ox, oz](int wx, int wz) { return mapInside.count({wx - ox, wz - oz}) > 0; }, roadAtWorld, *sharedWallCrossings);
                else
                findWallCrossings(band, [ib, ox, oz](int wx, int wz) { return wx - ox >= ib.x && wx - ox < ib.x1() && wz - oz >= ib.z && wz - oz < ib.z1(); },
                                  roadAtWorld, *sharedWallCrossings);
                (*pathsJsonP)["town_wall"]["road_crossings"] = sharedWallCrossings->size();
                (*pathsJsonP)["town_wall"]["road_sampler"] = static_cast<bool>(roadAtWorld);
                LOG_INFO_FMT("Settlement", "town wall: " << sharedWallCrossings->size() << " crossing(s) of the world road"
                             << (roadAtWorld ? "" : " (no world road sampler: none can be found)"));
            }
            }});
        }

        // ORPHANED-CANOPY SWEEP (user find 2026-08-27: "leftover foliage and pieces of trees
        // floating in the air"). Every site-prep pass clears flora inside its OWN band —
        // plot boxes, the road corridor, building pads — so a tree whose TRUNK stood in one
        // of them keeps whatever reached outside it, hanging with nothing underneath.
        // planOrphanedFloraSweep finds tree matter that can no longer reach support THROUGH
        // tree matter and returns it for removal; components touching the scan box are left
        // alone (their support may lie outside it — a healthy neighbour's overhang).
        // Runs AFTER every clearer, including the street sweep.
        if (chunkManager) {
            units.push_back({"clearing orphaned canopy",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo,
                 ox, oz, W, D, terrainTopAt, pathsJsonP, canopySweepMargin]() {
            if (!chunkManager) return;
            // Vertical band: from just under the lowest ground in the rect to well above the
            // tallest canopy. A tree TALLER than the band touches the box top and is left
            // alone (conservative by design — see FloraSweep.h).
            int gMin = INT_MAX, gMax = INT_MIN;
            for (int x = ox; x <= ox + W; x += 4)
                for (int z = oz; z <= oz + D; z += 4) {
                    const int g = terrainTopAt(x, z);
                    gMin = std::min(gMin, g);
                    gMax = std::max(gMax, g);
                }
            if (gMin == INT_MAX) return;
            // Margin = a canopy radius beyond the settlement rect: site prep clears INSIDE
            // the rect, so an edge tree loses its trunk in-rect while its canopy hangs
            // OUTSIDE it. A 2-cube margin missed exactly that case (measured).
            const int kCanopyMargin = canopySweepMargin;   // M0: 2x the derived parcel margin, >= 8
            Core::SweepBounds bounds;
            bounds.min = glm::ivec3(ox - kCanopyMargin, gMin - 1, oz - kCanopyMargin);
            bounds.max = glm::ivec3(ox + W + kCanopyMargin, gMax + 44, oz + D + kCanopyMargin);
            auto isFlora = [chunkManager](const glm::ivec3& p) {
                return DamageSystem::isTreeMatterCell(chunkManager, p);
            };
            auto isSolid = [chunkManager](const glm::ivec3& p) {
                return chunkManager->hasVoxelAt(p);
            };
            const auto orphans = Core::planOrphanedFloraSweep(bounds, isFlora, isSolid);
            const int cleared = 0;   // D4 finding: gathered from today's Chunk store, always empty when switched
            LOG_INFO_FMT("Settlement", "orphaned canopy: " << orphans.size()
                         << " cells found, " << cleared << " cleared");
            (*pathsJsonP)["orphaned_canopy_cleared"] = cleared;
            }});
        }

        // SQUARE DRESSING after the sweep (CityForgePlan M1): statue at the market-cross spot,
        // the tier well (centre, or relocated off the statue), stalls on the corner pads. It
        // MUST run after "street sweep" — the square is inside the swept road band, so dressing
        // placed earlier gets its cells cleared (observed live 2026-08-26: 5 props registered,
        // zero voxels standing). Before "nav rebuild" so the grid sees the props.
        if (programMode && tierP && mainStreetMode && placedObjectManager && objectTemplateManager &&
            chunkManager && msl.hasSquare) {
            units.push_back({"square dressing",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, msl, ox, oz, seed, terrainTopAt, pubSpec = tierP->pub, propsJsonP, marketGateFor, mapMode = mapLots]() {
            if (!chunkManager || !placedObjectManager || !objectTemplateManager) return;
            int placed = 0, skipped = 0, unseated = 0, spanMax = 0;
            nlohmann::json seats = nlohmann::json::array();
            // O35 (c) (pm_chain404.txt): on a map the dressing is planned HERE, on the surface the props will stand on -
            // the live paved plaza, in micro, per cell its lowest and highest column (the same columns the seat below
            // reads). The plaza is the ground stepped and ramped, not a plane: the live town's well was planned across
            // one step with a second beside it. A prop takes level ground or is dropped, and that is said. The legacy
            // layouts keep the dressing planned without the ground.
            constexpr int kLevelTolMicro = 4;   // the walker's step-up (AgentBox / AnimatedVoxelCharacter 4/9 m): DESIGN use
            std::map<std::pair<int, int>, std::pair<int, int>> cellGround;
            Core::SquareGround live;
            if (mapMode) {
                live.tolerance = kLevelTolMicro;
                live.at = [&](int lx, int lz) {
                    const auto key = std::make_pair(lx, lz);
                    const auto it = cellGround.find(key);
                    if (it != cellGround.end()) return it->second;
                    const int cx = ox + lx, cz = oz + lz, hint = terrainTopAt(cx, cz);
                    int lo = INT_MAX, hi = INT_MIN;
                    for (int mz = cz * 9; mz < (cz + 1) * 9; mz += 2)
                        for (int mx = cx * 9; mx < (cx + 1) * 9; mx += 2)
                            for (int y = (hint + 6) * 9; y > (hint - 6) * 9; --y)
                                if (chunkManager->occupiedMicro(glm::ivec3(mx, y, mz))) { lo = std::min(lo, y); hi = std::max(hi, y); break; }
                    // no ground found: never level (a span no tolerance covers)
                    const std::pair<int, int> g = hi == INT_MIN ? std::make_pair(INT_MIN / 2, INT_MAX / 2) : std::make_pair(lo, hi);
                    cellGround[key] = g;
                    return g;
                };
            }
            const auto dress = Core::planSquareDressing(msl, pubSpec, seed, live);
            if (mapMode && marketGateFor) marketGateFor(dress.props);   // the gate walks to the stalls that stand
            if (!dress.dropped.empty()) {
                // (the audit of O35 c, 7: without the ground a shortfall is only pads too small - it was worded as a ground failure)
                LOG_WARN_FMT("Settlement", "square dressing: " << dress.dropped.size() << " props the tier asks for are not placed: " << (mapMode ? "no free LEVEL ground in the market (or no room)" : "no room on the square's pads (no ground is read on a legacy layout)"));
                // the surface it read, so a drop can be checked by eye: per cell lowest-highest micro above the square's lowest
                if (mapMode) {
                    const Core::Rect sq = msl.marketSquare;
                    int base = INT_MAX;
                    for (int z = sq.z; z < sq.z1(); ++z) for (int x = sq.x; x < sq.x1(); ++x) base = std::min(base, std::max(live.at(x, z).first, INT_MIN / 4));
                    for (int z = sq.z1() - 1; z >= sq.z; --z) {
                        std::string row;
                        for (int x = sq.x; x < sq.x1(); ++x) { const auto g = live.at(x, z); row += " " + std::to_string(g.first - base) + "-" + std::to_string(g.second - base); }
                        LOG_INFO_FMT("Settlement", "square ground (micro above " << base << ") z " << z << ":" << row);
                    }
                }
            }
            for (const auto& p : dress.props) {
                const std::string tmpl = Core::FurnitureCatalog::templateFor(p.type);
                bool ok = false;
                if (!tmpl.empty() && objectTemplateManager->getTemplate(tmpl)) {
                    const int cx = ox + p.cx, cz = oz + p.cz;
                    // M5e-1 (chain 309: the live town's well and both stalls stood 18 micro UNDER the paving). The
                    // paving is a micro surface - a way or the plaza lays fill over the ground - and terrainTopAt is
                    // a CUBE-top scan that does not see it. A prop stands on the LIVE micro surface under its
                    // footprint: the highest solid micro there, plus one. The span of that surface across the
                    // footprint is recorded (on a slope the low side is left open under the prop).
                    const int hint = terrainTopAt(cx, cz);
                    int lo = INT_MAX, hi = INT_MIN;
                    for (int mz = cz * 9; mz < (cz + p.d) * 9; mz += 2)        // 9 = micro per cube (the grid's tie)
                        for (int mx = cx * 9; mx < (cx + p.w) * 9; mx += 2)
                            for (int y = (hint + 6) * 9; y > (hint - 6) * 9; --y)
                                if (chunkManager->occupiedMicro(glm::ivec3(mx, y, mz))) { lo = std::min(lo, y); hi = std::max(hi, y); break; }
                    if (hi == INT_MIN) { ++unseated; }
                    else {
                        ok = !placedObjectManager->placeTemplateMicro(tmpl, glm::ivec3(cx * 9, hi + 1, cz * 9), p.rotDeg, "").empty();
                        spanMax = std::max(spanMax, hi - lo);
                        seats.push_back({{"type", p.type}, {"x", cx}, {"z", cz}, {"y_micro", hi + 1}, {"ground_span_micro", hi - lo}, {"placed", ok},
                                         {"cx", p.cx}, {"cz", p.cz}, {"w", p.w}, {"d", p.d}, {"rot", p.rotDeg}});
                    }
                }
                (ok ? ++placed : ++skipped);
            }
            LOG_INFO_FMT("Settlement", "square dressing: " << placed << " placed, "
                         << skipped << " skipped (" << unseated << " found no ground), the widest ground span under a prop " << spanMax << " micro");
            (*propsJsonP)["square_dressing"] = {{"placed", placed}, {"skipped", skipped}, {"unseated", unseated}, {"ground_span_max_micro", spanMax}, {"props", seats},
                                                {"dropped", dress.dropped}, {"on_live_ground", mapMode}};
            }});
        }

        // DOORSTEPS (Ravenmere G-68): a threshold higher than the character's auto step
        // (4 micro = 0.44 m) is a wall to NPCs and the player alike. The hall's 0.5 m stone
        // slab sat 5 micro above its paved spur. Runs AFTER the street sweep (the swept band
        // covers every paved column incl. spurs and would erase a stoop painted earlier) and
        // before the nav rebuild. Measurement-driven: reads the paving under the doorstep
        // and stoops up to the threshold in <= 4-micro risers, one cell per step outward.
        if (mainStreetMode && chunkManager) {
            // increment D: the map lots, for the record of what this unit reads against the map's approach
            auto stepLots = std::make_shared<std::vector<Core::MapLot>>(mapLots ? siteMap.lots : std::vector<Core::MapLot>());
            units.push_back({"doorsteps",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo,
                 sharedFrontDoors, sharedWayPaved, emitMicro, fl9, pathsJsonP, stepLots, ox, oz, approachesP = res.approaches,
                 stepMat = (programMode && tierP ? tierP->street.material : std::string("Cobblestone"))]() {
            if (!chunkManager) return;
            constexpr int kStepUpMicro = 4;          // AnimatedVoxelCharacter::m_maxStepHeight = 4/9 m
            constexpr int kMaxSteps = 6;             // M5b-1 chain 98: the face can lie beyond a level apron
            auto solidMicro = [chunkManager](int mx, int my, int mz) {
                return chunkManager->walkOccupiedMicro(glm::ivec3(mx, my, mz));
            };
            // Highest solid micro at a column centre below `fromMicroY` (exclusive), or INT_MIN.
            auto topBelow = [&](int cx, int cz, int fromMicroY) {
                const int mx = cx * 9 + 4, mz = cz * 9 + 4;
                for (int my = fromMicroY - 1; my > fromMicroY - 40; --my)
                    if (solidMicro(mx, my, mz)) return my;
                return INT_MIN;
            };
            // Erase every solid micro cell in a column between two micro heights (inclusive
            // bottom, exclusive top) - the fence slats/rails, a yard prop's spill - so the
            // approach band is AIR above the paving before the stoop is laid. Subcubes are
            // removed whole (nothing walkable is authored as a subcube in the band).
            int approachMicrosCleared = 0;
            auto clearAbove = [&](int cx, int cz, int fromMicro, int toMicro) {
                // Erased micro cells from today's Chunk store (none exist on the switched world; D4).
                (void)cx; (void)cz; (void)fromMicro; (void)toMicro;
            };
            // M5f-3a (pm_chain616.txt, chain 624): GROUND standing over a cut approach. Beside a cut street the paver puts
            // the cutting's side back as MICRO ground (D73); the cube cut above cannot remove it and clearAbove stops 18
            // micro up, so a door dug into a slope beside a street kept a roof of ground over its approach (two doors
            // of the live roman town). From `fromMicro` up, every micro of a TERRAIN material in the cell is removed,
            // layer by layer, until a layer holds none (an eave or a lintel over the door is not terrain and stays).
            auto clearGroundAbove = [&](int cx, int cz, int fromMicro, int limitMicro) {
                static const std::set<std::string> kGround = {"Dirt", "Grass", "GrassForest", "GrassSavanna", "SnowGrass", "Snow", "Stone", "Sand", "Gravel"};
                // PORTED (voxfound), UNVERIFIED. The walk stays in MICRO (1/9) layers; each occupied micro cell is
                // resolved to the 1/8 m voxel under its centre - WorldReads::occupiedMicro's own sampling,
                // floor((16 m + 8) / 18) - whose material is read through the material hook and, if terrain, written
                // to air in ONE write after the walk. Nine micro layers fall on eight voxel layers, so a voxel already
                // taken by this walk still counts as ground for the layer that meets it again (else the walk would
                // stop one layer early). approachMicrosCleared now counts 1/8 m VOXELS removed, not micros.
                const Core::VoxFound::WorldReads* reads = chunkManager->voxFoundReads();
                if (!reads || !chunkManager->hasVoxFoundMaterialAt() || !chunkManager->voxFoundWrite()) return;
                auto underCentre = [](int m) { return voxelUnderMicroCentre(m); };   // (MicroVoxelRelation.h)
                std::set<std::tuple<int, int, int>> taken;
                std::vector<std::pair<glm::ivec3, std::string>> air;
                for (int my = fromMicro; my < limitMicro; ++my) {
                    const int cy = fl9(my);
                    const glm::ivec3 cube(cx, cy, cz);
                    if (!reads->hasChunk(Utils::CoordinateUtils::worldToChunkCoord(cube))) break;
                    if (chunkManager->getVoxelTypeAt(cube) == VoxelLocation::CUBE) break;   // a whole cube: the cube cut's business
                    int ground = 0;
                    for (int dx = 0; dx < 9; ++dx)
                        for (int dz = 0; dz < 9; ++dz) {
                            const glm::ivec3 v(underCentre(cx * 9 + dx), underCentre(my), underCentre(cz * 9 + dz));
                            if (taken.count({v.x, v.y, v.z})) { ++ground; continue; }
                            const std::string m = chunkManager->voxFoundMaterialAt(v);
                            if (m.empty() || !kGround.count(m)) continue;
                            taken.insert({v.x, v.y, v.z});
                            air.push_back({v, std::string()});
                            ++ground;
                        }
                    if (ground == 0) break;
                }
                if (!air.empty()) approachMicrosCleared += static_cast<int>(chunkManager->voxFoundWrite()(air, "settlement_approach_ground"));
            };
            int stooped = 0, steps = 0, skipped = 0;
            int treadsLowered = 0, treadVoxelsLowered = 0;   // rehearsal: treads the walker must stand on, made whole cells
            Core::StructureResult out;
            struct Imposed { int rec, wallX, wallZ, nx, nz; };
            std::vector<Imposed> imposed;   // increment D: the doors whose approach is the map's, re-read after the stoops are placed
            for (const auto& fd : *sharedFrontDoors) {
                if (fd.thresholdMicro < 0) { ++skipped; continue; }
                const int fx = fd.foot.x, fz = fd.foot.y, fw = fd.foot.z, fdp = fd.foot.w;
                // The door's wall cube and outward normal: the forge's recorded door (M5b-1); without one,
                // inferred from where the marker sits relative to the footprint.
                int nx = 0, nz = 0, wallX = 0, wallZ = 0;
                if (fd.hasDoor) { nx = fd.normal.x; nz = fd.normal.y; wallX = fd.door.x; wallZ = fd.door.y; }
                else {
                    if (fd.marker.x < fx)            nx = -1;
                    else if (fd.marker.x >= fx + fw) nx = +1;
                    else if (fd.marker.z < fz)       nz = -1;
                    else                             nz = +1;
                    wallX = nx < 0 ? fx : nx > 0 ? fx + fw - 1 : fd.marker.x;
                    wallZ = nz < 0 ? fz : nz > 0 ? fz + fdp - 1 : fd.marker.z;
                }
                const int threshold = fd.thresholdMicro;             // feet micro inside
                // DOOR-APPROACH BAND (G-72): the two cells outside the door must be air over
                // the paving up to the character's height - the parcel fence ran across the
                // hall's doorstep (its gate sat at the front wall's midpoint, the door did not).
                // M5b-1 chain 98: each approach cell's GROUND is the lowest column top over the cell (a fence's slat or
                // post across the approach is not the ground; the centre column alone read the fence's rail as ground
                // and cleared the air above it, leaving the fence), read below the threshold plus a cube (a bump
                // outside a door stands above the threshold and is a step DOWN into the house).
                auto cellGroundTop = [&](int cx, int cz, int fromMicroY) {
                    int lowest = INT_MAX; bool anyCol = false;
                    for (int dx = 0; dx < 9; ++dx)
                        for (int dz = 0; dz < 9; ++dz) {
                            const int mx = cx * 9 + dx, mz = cz * 9 + dz;
                            for (int my = fromMicroY - 1; my > fromMicroY - 40; --my)
                                if (solidMicro(mx, my, mz)) { lowest = std::min(lowest, my); anyCol = true; break; }
                        }
                    return anyCol ? lowest : INT_MIN;
                };
                // chain 116: a PAVED cell's standing level is its paving - the centre column's top (the gate's own
                // convention), the highest column's otherwise; the band covers such a cell only partly at its edge and
                // the lowest column read the natural ground 10 micro under the way (then the approach clearing below
                // wiped the paving down to it at the town's blacksmith and apothecary)
                auto cellPavedTop = [&](int cx, int cz, int fromMicroY) {
                    const int mx = cx * 9 + 4, mz = cz * 9 + 4;
                    for (int my = fromMicroY - 1; my > fromMicroY - 40; --my)
                        if (solidMicro(mx, my, mz)) return my;
                    int highest = INT_MIN;
                    for (int dx = 0; dx < 9; ++dx)
                        for (int dz = 0; dz < 9; ++dz)
                            for (int my = fromMicroY - 1; my > fromMicroY - 40; --my)
                                if (solidMicro(cx * 9 + dx, my, cz * 9 + dz)) { highest = std::max(highest, my); break; }
                    return highest;
                };
                std::vector<int> groundFeet;   // the standing level each cell outward offers
                std::vector<bool> pavedCell;   // a paved column (the way): an anchor the stoop never touches
                for (int k = 1; k <= kMaxSteps; ++k) {
                    const int cx = wallX + nx * k, cz = wallZ + nz * k;
                    const bool paved = sharedWayPaved->count({cx, cz}) > 0;
                    const int g = paved ? cellPavedTop(cx, cz, threshold + 9) : cellGroundTop(cx, cz, threshold + 9);
                    groundFeet.push_back(g == INT_MIN ? INT_MIN : g + 1);
                    pavedCell.push_back(paved);
                }
                // M5b-1 chain 105: the LEVELS - the unpaved cells between the door and the way take the line from the
                // threshold down to the way (<= 4 a cell, never above the threshold: the lintel); a cell above its
                // level is CUT, below it FILLED; the way's cells are anchors (one sill on its edge at most)
                // rehearsal: a tread's level as it will STAND on the voxel world, restated INSIDE the plan (the map states
                // its own the same way) - restated afterwards, 189 -> 185 -> 181 stood as 189 -> 186 -> 181 (the lab town)
                const std::function<int(int)> treadAsBuilt = chunkManager->voxFoundReads() ? std::function<int(int)>([](int f) { return VoxFound::microFeetAsBuilt(f); }) : std::function<int(int)>();
                std::vector<int> fills = Core::planDoorstepLevels(threshold, groundFeet, pavedCell, kStepUpMicro, treadAsBuilt);
                const Core::MapLot* stepLot = nullptr; int stepRec = -1;
                if (fd.hasDoor && approachesP) {   // increment D: what was read here against the map's approach
                    for (size_t li = 0; li < stepLots->size(); ++li) {
                        const Core::MapLot& ml = (*stepLots)[li];
                        if (!ml.hasDoor || ox + ml.doorX != wallX || oz + ml.doorZ != wallZ) continue;
                        int kw = -1;
                        for (size_t i = 0; i < groundFeet.size(); ++i) {
                            if (groundFeet[i] == INT_MIN) break;
                            if (pavedCell[i]) { kw = static_cast<int>(i); break; }
                        }
                        nlohmann::json read = nlohmann::json::array(), stated = nlohmann::json::array();
                        for (int i = 0; i <= kw; ++i) read.push_back(fills[static_cast<size_t>(i)] != INT_MIN ? fills[static_cast<size_t>(i)] : groundFeet[static_cast<size_t>(i)]);
                        for (const auto& a : ml.approach) stated.push_back(a.level);
                        const bool agree = (read == stated) && (!ml.hasSeat || ml.threshold == threshold);
                        nlohmann::json rec = {{"lot", li}, {"typology", fd.typology}, {"threshold", threshold}, {"read", read}, {"map", stated}, {"agree", agree}};
                        if (ml.hasSeat) rec["map_threshold"] = ml.threshold;
                        // L4 run 18 (village 2: 3 of 13 lots): a lot WITHOUT a seat states nothing - the map is SILENT
                        // on its approach (its way's first paved cell is beyond the seat's reach), it does not disagree
                        rec["map_silent"] = !ml.hasSeat;
                        approachesP->push_back(rec);
                        stepLot = &ml; stepRec = static_cast<int>(approachesP->size()) - 1;
                        if (!ml.hasSeat) {
                            if (!read.empty())
                                LOG_WARN_FMT("Settlement", "approach NOT ON THE MAP: lot " << li << " " << fd.typology << " carries no seat (no paving within the seat's reach of its door); "
                                             "the doorsteps read " << read.dump() << " from threshold " << threshold << " and stand as read");
                        } else if (!agree)
                            LOG_WARN_FMT("Settlement", "approach DISAGREES: lot " << li << " " << fd.typology << ": the map states " << stated.dump() << " from threshold "
                                         << ml.threshold << ", the doorsteps read " << read.dump() << " from threshold " << threshold);
                        break;
                    }
                }
                // increment D, step 2 (chain 181: 34 of 35 doors read the map's approach; the one that does not reads a
                // dip at the centre of a cell the way paves at its edge and steps down into it and up again): a MAP lot's
                // approach is IMPOSED - each cell before the way takes the map's level (cut or filled), the way's cell is
                // only ever RAISED to the way's level (its paving is never cut). Only when the forge's threshold is the
                // map's; otherwise the reading above stands (and the record says so).
                if (stepLot && stepLot->hasApproach && stepLot->hasSeat && stepLot->threshold == threshold) {
                    const int kwm = static_cast<int>(stepLot->approach.size()) - 1;
                    for (size_t i = 0; i < fills.size(); ++i) {
                        const int g = groundFeet[i];
                        if (g == INT_MIN || static_cast<int>(i) > kwm) { fills[i] = INT_MIN; continue; }
                        const int lv = stepLot->approach[i].level;
                        fills[i] = (static_cast<int>(i) < kwm) ? (lv != g ? lv : INT_MIN) : (lv > g ? lv : INT_MIN);
                    }
                    imposed.push_back({stepRec, wallX, wallZ, nx, nz});
                    (*approachesP)[static_cast<size_t>(stepRec)]["imposed"] = true;
                }
                // DOOR-APPROACH BAND (G-72): the two cells outside the door, and every cell that takes a level, must be
                // air over the paving / the step up to the character's height - the parcel fence ran across the
                // hall's doorstep (its gate sat at the front wall's midpoint, the door did not).
                std::vector<glm::ivec3> cutCubes;
                for (int k = 1; k <= kMaxSteps; ++k) {
                    const size_t ki = static_cast<size_t>(k - 1);
                    if (groundFeet[ki] == INT_MIN) continue;
                    const int cx = wallX + nx * k, cz = wallZ + nz * k;
                    const int tgt = fills[ki];
                    if (tgt != INT_MIN && tgt < groundFeet[ki]) {
                        // a CUT: every terrain cube from the one holding the new top up to the found ground goes
                        // M5f-3a (pm_chain616.txt, chain 623): on a hillside the ground at an approach cell stands ABOVE the door's
                        // head; the scan for "the ground" starts a cube over the threshold and reads the hill's inside, so the
                        // cut stopped there and the approach was a TUNNEL 18 micro high - one micro short of the walker stepping
                        // 2 up onto the threshold (two doors of the live roman town blocked). The cut goes on UP through
                        // every terrain cube above it: an approach is an open cutting, never a tunnel.
                        int cyTop = fl9(groundFeet[ki] - 1);
                        while (chunkManager->getVoxelTypeAt(glm::ivec3(cx, cyTop + 1, cz)) == VoxelLocation::CUBE) ++cyTop;
                        for (int cy = fl9(tgt - 1); cy <= cyTop; ++cy) cutCubes.push_back(glm::ivec3(cx, cy, cz));
                    }
                    if (k > 2 && tgt == INT_MIN) continue;
                    const int base = (tgt != INT_MIN) ? tgt : groundFeet[ki];
                    clearAbove(cx, cz, std::min(base, groundFeet[ki]), base + 18);
                    clearGroundAbove(cx, cz, base + 18, base + 18 + 9 * 8);   // (chain 624) no roof of ground over an approach
                }
                if (!cutCubes.empty()) Core::StructureGenerator::removeVoxels(chunkManager, cutCubes);
                bool any = false; int cuts = 0;
                for (int k = 1; k <= kMaxSteps; ++k) {
                    const size_t ki = static_cast<size_t>(k - 1);
                    if (groundFeet[ki] == INT_MIN) break;
                    const int stepFeet = fills[ki];
                    if (stepFeet == INT_MIN) continue;
                    const int cx = wallX + nx * k, cz = wallZ + nz * k;
                    if (stepFeet < groundFeet[ki]) ++cuts;
                    // A TREAD THE WALKER MUST STAND ON IS A WHOLE CELL (rehearsal, the lab town's lot 20: threshold 189,
                    // this cell 186, the next 181). The cell outside a door also holds the door spur's start band and
                    // the half cell at the wall, laid at the THRESHOLD's level before this unit runs; the fill below
                    // only raises columns, so the tread was the 2 micro columns the band left - the walker is 5 wide -
                    // and the way up was 181 -> 189. Where the level before this cell and the level after it are more
                    // than a step apart nobody passes without standing HERE: every column of the cell standing above
                    // the tread, up to the level before it, is taken down to it. A cell whose neighbours are within a
                    // step of each other is stepped over and is left as it stands (the doors that passed before).
                    if (chunkManager->voxFoundReads() && chunkManager->voxFoundWrite() && !pavedCell[ki]) {
                        const auto levelAt = [&](size_t i) { return fills[i] != INT_MIN ? fills[i] : groundFeet[i]; };
                        const int prevLevel = (ki == 0) ? threshold : levelAt(ki - 1);
                        const int nextLevel = (ki + 1 < groundFeet.size()) ? levelAt(ki + 1) : INT_MIN;
                        if (prevLevel != INT_MIN && nextLevel != INT_MIN && prevLevel > stepFeet && prevLevel - nextLevel > kStepUpMicro) {
                            std::set<std::tuple<int, int, int>> seen;
                            std::vector<std::pair<glm::ivec3, std::string>> air;
                            for (int dx = 0; dx < 9; ++dx)
                                for (int dz = 0; dz < 9; ++dz)
                                    for (int my = stepFeet; my < prevLevel; ++my) {
                                        const int mx = cx * 9 + dx, mz = cz * 9 + dz;
                                        if (!solidMicro(mx, my, mz)) continue;
                                        const glm::ivec3 v(voxelUnderMicroCentre(mx), voxelUnderMicroCentre(my), voxelUnderMicroCentre(mz));
                                        if (seen.insert({v.x, v.y, v.z}).second) air.push_back({v, std::string()});
                                    }
                            if (!air.empty()) {
                                treadVoxelsLowered += static_cast<int>(chunkManager->voxFoundWrite()(air, "settlement_doorstep_tread"));
                                ++treadsLowered;
                            }
                        }
                    }
                    const int groundTop = std::min(groundFeet[ki], stepFeet) - 1;
                    // Fill the cell up to the level (exclusive at stepFeet) from EACH micro column's own top: a stoop
                    // laid from one height alone floats over lower columns (regen #10: a 3-micro slab at 156..158 over
                    // air at 153..155 beside the croft's door - the gate's start flood could not get under or onto it).
                    // After a cut the columns' tops are the cube below the removed ones.
                    for (int dx = 0; dx < 9; ++dx)
                        for (int dz = 0; dz < 9; ++dz) {
                            const int mx = cx * 9 + dx, mz = cz * 9 + dz;
                            int colTop = INT_MIN;
                            for (int my = stepFeet - 1; my > stepFeet - 40; --my)
                                if (solidMicro(mx, my, mz)) { colTop = my; break; }
                            if (colTop == INT_MIN) colTop = groundTop;
                            for (int my = colTop + 1; my < stepFeet; ++my)
                                emitMicro(out, mx, my, mz, stepMat);
                        }
                    ++steps; any = true;
                }
                if (any) ++stooped;
                {   // the door's approach as this unit read it (the gate measures the same cells)
                    const int doorwayTop = cellGroundTop(wallX, wallZ, threshold + 9);
                    std::string prof;
                    for (size_t ki = 0; ki < groundFeet.size(); ++ki)
                        prof += " " + (groundFeet[ki] == INT_MIN ? std::string("-") : std::to_string(groundFeet[ki])) + (pavedCell[ki] ? "p" : "")
                              + (fills[ki] != INT_MIN ? "->" + std::to_string(fills[ki]) + (fills[ki] < groundFeet[ki] ? "c" : "") : "");
                    LOG_INFO_FMT("Settlement", "doorsteps: " << fd.typology << " @" << fx << "," << fz << " door wall (" << wallX << "," << wallZ
                                 << ") normal (" << nx << "," << nz << ") threshold " << threshold << " doorway floor "
                                 << (doorwayTop == INT_MIN ? -1 : doorwayTop + 1) << " ground feet outward" << prof
                                 << " -> " << (any ? (cuts ? "stooped with cuts" : "stooped") : "no step") << (fd.hasDoor ? "" : " (marker-inferred wall)")
                                 << " [threshold - pad*9 = " << (fd.padY == INT_MIN ? -999 : threshold - fd.padY * 9) << "]");
                }
            }
            long placed = 0;
            if (!out.voxels.empty()) {
                placed = Core::StructureGenerator::place(chunkManager, out).placed;
            }
            // increment D: what STANDS in each imposed approach cell now (the centre column's top + 1, the gate's convention)
            int imposedOff = 0;
            for (const auto& im : imposed) {
                nlohmann::json& rec = (*approachesP)[static_cast<size_t>(im.rec)];
                nlohmann::json after = nlohmann::json::array();
                const nlohmann::json stated = rec.value("map", nlohmann::json::array());
                for (size_t i = 0; i < stated.size(); ++i) {
                    const int cx = im.wallX + im.nx * static_cast<int>(i + 1), cz = im.wallZ + im.nz * static_cast<int>(i + 1);
                    const int t = topBelow(cx, cz, stated[i].get<int>() + 18);
                    after.push_back(t == INT_MIN ? INT_MIN : t + 1);
                }
                rec["after"] = after;
                rec["stands"] = (after == stated);
                if (after != stated) {
                    ++imposedOff;
                    LOG_WARN_FMT("Settlement", "approach NOT AS STATED: lot " << rec.value("lot", -1) << " " << rec.value("typology", std::string("?"))
                                 << ": the map states " << stated.dump() << ", after the doorsteps the cells stand at " << after.dump());
                }
            }
            if (stepLots && !stepLots->empty())   // a map site only (L4 run 18: the legacy control printed "0 imposed")
                LOG_INFO_FMT("Settlement", "doorsteps: " << imposed.size() << " approaches imposed from the map, " << imposedOff << " not standing as stated");
            LOG_INFO_FMT("Settlement", "doorsteps: " << stooped << " of " << sharedFrontDoors->size()
                         << " front doors stooped (" << steps << " steps, " << placed
                         << " micros; " << skipped << " without a threshold); approach band cleared "
                         << approachMicrosCleared << " micros; " << treadsLowered << " tread(s) the walker must stand on taken down to their level across the cell ("
                         << treadVoxelsLowered << " voxels)");
            (*pathsJsonP)["doorsteps"] = {{"doors", sharedFrontDoors->size()}, {"stooped", stooped},
                                          {"steps", steps}, {"micros", placed},
                                          {"treads_lowered", treadsLowered}, {"tread_voxels_lowered", treadVoxelsLowered},
                                          {"approach_cleared_micros", approachMicrosCleared}};
            }});
        }

        // WALKABILITY GATE (WalkabilityGateAndPlaytestLoop increment 1, layer A). On the
        // REALIZED occupancy - buildings, fences, paving, doorsteps, static furniture, all
        // as the chunks hold them - walk the routes a resident needs: street -> the passage
        // cell inside every front door, and that passage -> every ground-floor room centre.
        // The agent is the engine character's box (TraversalProbe AgentBox). A blocked route
        // is reported LOCATED (pinch coordinates) in the log and the job result; it is a
        // generator defect record, never patched here. Item props (fine-voxel, not chunk
        // voxels) are not in this occupancy yet - see the loop doc.
        // M0: EVERY morphology is gated. The routes start at each recorded front-door
        // marker, never at a street rectangle, so cluster hamlets gate exactly like a
        // main-street town (F7 live baseline 2026-10-14: 5 of 8 sites had no gate line).
        if (chunkManager) {
            units.push_back({"walkability gate",
                [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo,
                 sharedFrontDoors, sharedBuilt, pathsJsonP, walkJsonP, sharedWallCrossings, terrainTopAt, sharedWallGates, sharedWallTowers, sharedMarket,
                 navDoors, navHub, navHubSet, navSite = glm::ivec4(ox, oz, W, D), navGateBlocks = p.value("nav_gate", true),
                 // tests (the 35th audit's A/B): {"nav_seat_from_threshold": false} seats a lot's asked cell from the top of
                 // its column again - the rule before the door's threshold was the hint (the red). Never set by a caller.
                 // REHEARSAL-DIAG (temporary): the environment PHYXEL_REHEARSAL_NAV_SEAT_FROM_TOP=1 does the same for a build
                 // that takes no parameters from a caller (the editor's lazy realizer) - the A/B in the EDITOR, where the
                 // refusal was measured; the headless rig does not show it (its column top over the tavern's roof reads the
                 // ground: with the switch off the rig's village still passes 32 / 0).
                 navSeatFromThreshold = p.value("nav_seat_from_threshold", true) && !([] { const char* e = std::getenv("PHYXEL_REHEARSAL_NAV_SEAT_FROM_TOP"); return e && std::string(e) == "1"; }())]() {
            if (!chunkManager) return;
            const std::function<bool(int, int, int)> occ = [chunkManager](int x, int y, int z) {
                return chunkManager->walkOccupiedMicro(glm::ivec3(x, y, z));
            };
            auto topBelow = [&](int cx, int cz, int fromMicroY) {
                const int mx = cx * 9 + 4, mz = cz * 9 + 4;
                for (int my = fromMicroY - 1; my > fromMicroY - 40; --my)
                    if (occ(mx, my, mz)) return my;
                return INT_MIN;
            };
            Core::AgentBox box;   // == the engine character
            Core::TraversalProbe probe(occ, box);
            // Seat a route endpoint: the lowest feet level at/above the column's top where
            // the WHOLE box fits and is supported (regen #9: a 1-micro-thick paving stamp on
            // uneven terrain and a threshold recorded as the surface micro left the start
            // box a micro inside the ground -> "reached 1/24659" / START-UNSUPPORTED, probe
            // artefacts reported as town defects). INT_MIN when nothing seats within 10 micro.
            auto seatFeet = [&](int cx, int cz, int hintMicroY) {
                const int top = topBelow(cx, cz, hintMicroY + 9);
                if (top == INT_MIN) return INT_MIN;
                const int mx = cx * 9 + 4, mz = cz * 9 + 4;
                // O16 L4 (pm_chain467.txt, chain 471): the hint is the CUBE terrain's top and a way's fill can stand well
                // above it (a ford paved across a creek's gully: 27 micro) - the seat was then sought inside the fill
                // and the route "unseated". The first standable level from the found solid UPWARD, to five cubes.
                for (int y = top + 1; y <= top + 46; ++y)
                    if (probe.fits(mx, y, mz) && probe.supported(mx, y, mz)) return y;
                return INT_MIN;
            };
            // Rehearsal merge (the town, lot 11 - a bakery whose asked cell had "no standing place"; measured: the cell
            // is a way's edge under a cut bank, the cell's top cell holds the bank's sliver 4 m over the paving, the hint
            // was that cell's top face and the seat is sought within 40 micro under it at the CENTRE column - whose own
            // top, the paving, stands 44 under). THE HINT FOR A CELL'S STANDING PLACE where no level is known: the first
            // free row over the CENTRE column's own ground (the micro-column read, tree-blind, from the cell's top cell
            // down) - the column seatFeet stands the walker on - not the top face of a cell another column fills.
            // On a world of whole cubes the two are one and the cell's top face is kept.
            auto cellSeatHint = [&](int cx, int cz) {
                const int cellTopFace = (terrainTopAt(cx, cz) + 1) * kMicroPerCell;
                if (!chunkManager->voxFoundReads()) return cellTopFace;
                const int centre = kMicroPerCell / 2;   // the cell's centre column, as topBelow / seatFeet
                const int colTop = groundTopMicroBelow(chunkManager, cx * kMicroPerCell + centre, cz * kMicroPerCell + centre, cellTopFace - 1, 0);
                return colTop != INT_MIN ? colTop + 1 : cellTopFace;
            };
            nlohmann::json routesJ = nlohmann::json::array();
            std::vector<std::string> rehearsalDiagLines; bool rehearsalDiagAnyBlocked = false;   // REHEARSAL-DIAG (temporary)
            int walkable = 0, blocked = 0, skipped = 0;
            for (const auto& fd : *sharedFrontDoors) {
                if (fd.thresholdMicro < 0) { ++skipped; continue; }
                const int fx = fd.foot.x, fz = fd.foot.y, fw = fd.foot.z, fdp = fd.foot.w;
                // The marker is not always in front of the door (regen #14: house_14's
                // location sat at the footprint's corner column, 5 cells out on the street,
                // while its door is 4 cells along the wall). M0 row 2b: ONE door-finding
                // (doorApproach), shared with the spur unit and the cluster path network.
                const auto da = fd.hasDoor ? SettlementBuildService::doorApproachAt(fd.door, fd.normal)   // M5b-1: the forge's door
                                           : SettlementBuildService::doorApproach(fd.marker, fd.foot,
                                                 [&](int cx, int cz) { return seatFeet(cx, cz, fd.thresholdMicro) != INT_MIN; });
                const int passX = da.inside.x, passZ = da.inside.y;      // one cell inside the door
                glm::ivec2 startCell(fd.marker.x, fd.marker.z);
                int streetFeet = seatFeet(startCell.x, startCell.y, fd.thresholdMicro);
                // M5b-1 (chain 103): the marker's column can seat nothing at micro level (a fence's cube read as
                // standable by the cube-granular snap); the route then starts in FRONT of the door, two to four
                // cells out along its normal - the street side the marker meant.
                if (streetFeet == INT_MIN && (da.normal.x != 0 || da.normal.y != 0))
                    for (int k = 2; k <= 4 && streetFeet == INT_MIN; ++k) {
                        const glm::ivec2 c(da.wall.x + da.normal.x * k, da.wall.y + da.normal.y * k);
                        const int f = seatFeet(c.x, c.y, fd.thresholdMicro);
                        if (f != INT_MIN) { startCell = c; streetFeet = f; }
                    }
                const int passFeet = seatFeet(passX, passZ, fd.thresholdMicro);
                const std::string tag = fd.typology + " @" + std::to_string(fx) + "," + std::to_string(fz);
                if (streetFeet == INT_MIN || passFeet == INT_MIN) {
                    LOG_WARN_FMT("Settlement", "walkability: " << tag << " endpoint does not seat (street "
                                 << streetFeet << " at marker (" << fd.marker.x << "," << fd.marker.z << "), passage "
                                 << passFeet << " at cell (" << passX << "," << passZ << "), threshold "
                                 << fd.thresholdMicro << ", foot " << fx << "," << fz << " " << fw << "x" << fdp
                                 << ") - probe input, skipped");
                    ++skipped; continue;
                }
                std::vector<Core::WalkRoute> routes;
                Core::WalkRoute in;
                in.label = tag + ": street -> door";
                in.from = glm::ivec3(startCell.x * 9 + 4, streetFeet, startCell.y * 9 + 4);
                in.to   = glm::ivec3(passX * 9 + 4, passFeet, passZ * 9 + 4);
                in.goalRadiusMicro = 4;
                routes.push_back(in);
                for (const auto& rm : fd.rooms) {
                    if (rm.value("story", 0) != 0) continue;
                    const auto& rc = rm["rect"];
                    if (!rc.is_array() || rc.size() < 4) continue;
                    const int rx = fx + rc[0].get<int>(), rz = fz + rc[1].get<int>();
                    const int rw = rc[2].get<int>(), rd = rc[3].get<int>();
                    Core::WalkRoute r;
                    r.label = tag + ": door -> " + rm.value("purpose", std::string("room"));
                    r.from = in.to;
                    const int rcx = rx + rw / 2, rcz = rz + rd / 2;
                    const int roomFeet = seatFeet(rcx, rcz, fd.thresholdMicro);
                    r.to = glm::ivec3(rcx * 9 + 4, roomFeet == INT_MIN ? fd.thresholdMicro : roomFeet, rcz * 9 + 4);
                    r.goalRadiusMicro = 4;
                    // M5a-1 (2026-11-05, chains 78-80 on the live hamlet 3 headless): the goal is the room's
                    // INNER FLOOR AREA - the rect shrunk by one cube on each side where it is wider than two
                    // (the ring against the walls is where the furniture stands), the whole rect otherwise -
                    // at the passage's feet level with a story of slack. The point goal (the centre within 4
                    // micro) refused a croft whose centre cube the furnisher covered with a table: a walker
                    // cannot be within 4 micro of a point under an 18-micro table without standing on it, and
                    // the comment that stood here ("a fixture on the centre cell is normal - the goal box is 9
                    // micro wide and a story tall") assumed a climb the 4-micro step-up does not allow. The
                    // centre stays `to` for the record and the way back; a room whose inner area is wholly
                    // furnished is still refused - the walker must reach some cell of it.
                    const auto gb = roomGoalBox(rx, rz, rw, rd, passFeet);
                    r.goalIsBox = true;
                    r.goalLo = gb.first;
                    r.goalHi = gb.second;
                    routes.push_back(r);
                }
                // The band's floor must sit BELOW every endpoint: a threshold two cubes above
                // the street put the street start under the band's floor, and the flood's
                // bounds check broke out of the step loop at h=0 - "reached 1/24659" for
                // five doors in regen #10 (the traversal_probe diagnostic floods 8641 cells
                // from the same point with a sane band).
                // ...and its walls must enclose every endpoint with a margin. The recorded
                // footprint's w/d do not always match the marker's side of the building (a
                // rotated typology), and regen #12's gate-time diagnostics showed every first
                // step fitting and supported while the flood still reached one cell: the
                // start lay OUTSIDE the x/z band, so no neighbour passed the bounds check.
                glm::ivec3 bandLo = in.from, bandHi = in.from;
                auto grow = [&](const glm::ivec3& p) { bandLo = glm::min(bandLo, p); bandHi = glm::max(bandHi, p); };
                grow(in.to);
                for (const auto& r : routes) { grow(r.from); grow(r.to); }
                grow(glm::ivec3(fx * 9, in.from.y, fz * 9));
                grow(glm::ivec3((fx + fw) * 9, in.from.y, (fz + fdp) * 9));
                const glm::ivec3 lo(bandLo.x - 6 * 9, bandLo.y - 18, bandLo.z - 6 * 9);
                const glm::ivec3 hi(bandHi.x + 6 * 9, bandHi.y + 30, bandHi.z + 6 * 9);
                const auto rep = Core::checkRoutes(occ, box, routes, lo, hi, /*diagnose=*/true);
                walkable += rep.walkable; blocked += rep.blocked;
                for (size_t ri = 0; ri < rep.routes.size(); ++ri) {   // rep.routes is one per route, in order
                    const auto& rr = rep.routes[ri];
                    const auto& rin = routes[ri];
                    // M5a-1 (chain 79): the endpoints and the goal box travel with the record, so a blocked
                    // route can be re-walked and its goal inspected outside the gate
                    nlohmann::json j = {{"label", rr.label}, {"walkable", rr.walkable},
                                        {"from", {rin.from.x, rin.from.y, rin.from.z}}, {"to", {rin.to.x, rin.to.y, rin.to.z}},
                                        {"goal_radius", rin.goalRadiusMicro}, {"goal_height", rin.goalHeightMicro}};
                    if (rin.goalIsBox) j["goal_box"] = {rin.goalLo.x, rin.goalLo.y, rin.goalLo.z, rin.goalHi.x, rin.goalHi.y, rin.goalHi.z};
                    if (!rr.walkable) {
                        // A 1-cell start set is either a sealed start or a probe artefact:
                        // record the first-step verdicts (fits/supported per direction and
                        // step height) AT GATE TIME - regen #10/#11 reported five such starts
                        // that the same flood on the saved world does not reproduce.
                        if (rr.reachedFromStart <= 1) {
                            const glm::ivec3 st = rr.pinchFrom;
                            static const int ddx[4] = {1, -1, 0, 0}, ddz[4] = {0, 0, 1, -1};
                            std::ostringstream fs;
                            fs << "start (" << st.x << "," << st.y << "," << st.z << ") fits=" << probe.fits(st.x, st.y, st.z)
                               << " sup=" << probe.supported(st.x, st.y, st.z) << " occ_below=" << occ(st.x, st.y - 1, st.z);
                            for (int d = 0; d < 4; ++d) {
                                fs << " | d(" << ddx[d] << "," << ddz[d] << ")";
                                for (int h = 0; h <= box.maxStepUpMicro; ++h)
                                    fs << " h" << h << ":" << (probe.fits(st.x + ddx[d], st.y + h, st.z + ddz[d]) ? "F" : "-")
                                       << (probe.supported(st.x + ddx[d], st.y + h, st.z + ddz[d]) ? "S" : "-");
                            }
                            LOG_WARN_FMT("Settlement", "walkability: first-step diagnostics " << rr.label << ": " << fs.str());
                            j["first_steps"] = fs.str();
                        }
                        j["pinch_from"] = {rr.pinchFrom.x, rr.pinchFrom.y, rr.pinchFrom.z};
                        j["pinch_to"] = {rr.pinchTo.x, rr.pinchTo.y, rr.pinchTo.z};
                        j["pinch_gap_micro"] = rr.pinchGapMicro;
                        j["reached_from_start"] = rr.reachedFromStart;
                        j["reached_from_goal"] = rr.reachedFromGoal;
                        j["start_unsupported"] = rr.startUnsupported;
                        j["goal_unsupported"] = rr.goalUnsupported;
                        j["one_way"] = rr.oneWay;   // M0 row 2c: in but not back (a drop)
                        LOG_WARN_FMT("Settlement", "walkability: BLOCKED " << (rr.oneWay ? "(ONE-WAY, a drop) " : "") << rr.label
                                     << " pinch (" << rr.pinchFrom.x << "," << rr.pinchFrom.y << "," << rr.pinchFrom.z
                                     << ")->(" << rr.pinchTo.x << "," << rr.pinchTo.y << "," << rr.pinchTo.z
                                     << ") gap " << rr.pinchGapMicro << " micro; reached "
                                     << rr.reachedFromStart << "/" << rr.reachedFromGoal
                                     << (rr.startUnsupported ? " START-UNSUPPORTED" : "")
                                     << (rr.goalUnsupported ? " GOAL-UNSUPPORTED" : ""));
                    }
                    routesJ.push_back(j);
                }
                // REHEARSAL-DIAG BEGIN (temporary, remove): the occupancy round this door as the probe reads it (1/9 cells)
                {
                    const bool sdBlocked = !rep.routes.empty() && !rep.routes[0].walkable;
                    if (sdBlocked) rehearsalDiagAnyBlocked = true;
                    auto& DL = rehearsalDiagLines;
                    const std::string T = std::string(sdBlocked ? "BLOCKED " : "PASS ") + tag + " | ";
                    auto vox8 = [](int m) { return voxelUnderMicroCentre(m); };   // (MicroVoxelRelation.h)
                    auto matAt = [&](int x, int y, int z) { return chunkManager->voxFoundMaterialAt(glm::ivec3(vox8(x), vox8(y), vox8(z))); };
                    const int yLo = std::min(in.from.y, in.to.y) - 6, yHi = std::max(in.from.y, in.to.y) + 22;
                    const glm::ivec2 nrm = da.normal, tan(std::abs(da.normal.y), std::abs(da.normal.x));
                    const glm::ivec2 dc(da.wall.x * 9 + 4, da.wall.y * 9 + 4);          // the door wall cube's centre column
                    const glm::ivec2 oc(da.outside.x * 9 + 4, da.outside.y * 9 + 4);    // the cell outside it
                    {
                        std::ostringstream h;
                        h << T << "door wall cube (" << da.wall.x << "," << da.wall.y << ") n(" << nrm.x << "," << nrm.y << ") threshold " << fd.thresholdMicro
                          << " start(from) (" << in.from.x << "," << in.from.y << "," << in.from.z << ") goal(to) (" << in.to.x << "," << in.to.y << "," << in.to.z
                          << ") radius " << in.goalRadiusMicro << " height " << in.goalHeightMicro << " | box hw " << box.halfWidthMicro << " h " << box.heightMicro
                          << " step " << box.maxStepUpMicro << " | goal fits=" << probe.fits(in.to.x, in.to.y, in.to.z) << " sup=" << probe.supported(in.to.x, in.to.y, in.to.z)
                          << " start fits=" << probe.fits(in.from.x, in.from.y, in.from.z) << " sup=" << probe.supported(in.from.x, in.from.y, in.from.z);
                        DL.push_back(h.str());
                    }
                    auto blockers = [&](const std::string& name, int fx0, int fy0, int fz0) {
                        std::ostringstream b; int n = 0;
                        b << T << name << " box at feet (" << fx0 << "," << fy0 << "," << fz0 << ") fits=" << probe.fits(fx0, fy0, fz0) << " sup=" << probe.supported(fx0, fy0, fz0) << " solid:";
                        const int hw = box.halfWidthMicro;
                        const int xs[5] = {fx0, fx0 - hw, fx0 + hw, fx0 - hw, fx0 + hw}, zs[5] = {fz0, fz0 - hw, fz0 - hw, fz0 + hw, fz0 + hw};
                        for (int i = 0; i < 5; ++i)
                            for (int y = fy0; y < fy0 + box.heightMicro; ++y)
                                if (occ(xs[i], y, zs[i])) { if (++n <= 9) b << " (" << xs[i] << "," << y << "," << zs[i] << ")" << matAt(xs[i], y, zs[i]); }
                        b << " [" << n << " solid of " << 5 * box.heightMicro << " sampled]";
                        DL.push_back(b.str());
                    };
                    blockers("goal", in.to.x, in.to.y, in.to.z);
                    blockers("door-cube-centre@goalY", dc.x, in.to.y, dc.y);
                    blockers("outside-cell-centre@goalY", oc.x, in.to.y, oc.y);
                    blockers("outside-cell-centre@startY", oc.x, in.from.y, oc.y);
                    {   // standing levels along the door's normal through its centre column: k micro from the wall cube's centre, + = outward
                        std::ostringstream w; w << T << "stand levels (lowest fits+supported feet, minus goal feet " << in.to.y << "; x none) k=-13..40 along n:";
                        for (int k = -13; k <= 40; ++k) {
                            const int x = dc.x + nrm.x * k, z = dc.y + nrm.y * k; int s = INT_MIN;
                            for (int y = yLo; y <= yHi; ++y) if (probe.fits(x, y, z) && probe.supported(x, y, z)) { s = y; break; }
                            if (s == INT_MIN) w << " x"; else w << " " << (s - in.to.y);
                        }
                        DL.push_back(w.str());
                    }
                    auto slice = [&](const std::string& name, glm::ivec2 a, glm::ivec2 b, int ext) {
                        const int n = std::max(std::abs(b.x - a.x), std::abs(b.y - a.y));
                        std::vector<glm::ivec2> cols;
                        for (int k = -ext; k <= n + ext; ++k) {
                            const double t = n > 0 ? double(k) / double(n) : 0.0;
                            cols.push_back(glm::ivec2(a.x + static_cast<int>(std::lround((b.x - a.x) * t)), a.y + static_cast<int>(std::lround((b.y - a.y) * t))));
                        }
                        std::map<char, std::set<std::string>> legend;
                        std::vector<std::string> rows;
                        for (int y = yHi; y >= yLo; --y) {
                            std::string r;
                            for (const auto& c : cols) {
                                if (!occ(c.x, y, c.y)) { r += '.'; continue; }
                                const std::string m = matAt(c.x, y, c.y);
                                const char ch = m.empty() ? '#' : m[0];
                                legend[ch].insert(m.empty() ? std::string("(unnamed)") : m);
                                r += ch;
                            }
                            rows.push_back(r);
                        }
                        std::ostringstream h;
                        h << T << "SLICE " << name << ": " << cols.size() << " cols (x,z) first (" << cols.front().x << "," << cols.front().y << ") a=col " << ext << " (" << a.x << "," << a.y
                          << ") b=col " << (ext + n) << " (" << b.x << "," << b.y << ") last (" << cols.back().x << "," << cols.back().y << "); legend:";
                        for (const auto& kv : legend) { h << " " << kv.first << "="; bool first = true; for (const auto& s : kv.second) { h << (first ? "" : "/") << s; first = false; } }
                        DL.push_back(h.str());
                        for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
                            const int y = yHi - i;
                            std::ostringstream r;
                            r << T << name << " y=" << y << (y == in.to.y ? " G" : "  ") << (y == in.from.y ? "S" : " ") << " |" << rows[i] << "|";
                            DL.push_back(r.str());
                        }
                    };
                    if (sdBlocked) {
                        const auto& rr0 = rep.routes[0];
                        slice("pinch", glm::ivec2(rr0.pinchFrom.x, rr0.pinchFrom.z), glm::ivec2(rr0.pinchTo.x, rr0.pinchTo.z), 9);
                    }
                    slice("normal", dc - nrm * 13, dc + nrm * 40, 0);
                    slice("across@wall", dc - tan * 13, dc + tan * 13, 0);
                    slice("across@out", oc - tan * 13, oc + tan * 13, 0);
                    slice("across@out+9", oc + nrm * 9 - tan * 13, oc + nrm * 9 + tan * 13, 0);
                    {   // tall slice along the normal (to see the roof over the door) and plan views at two heights
                        std::ostringstream h; h << T << "SLICE tall: cols k=-13..40 along n through the door centre, y " << (in.to.y + 70) << " down to " << (in.to.y + 18);
                        DL.push_back(h.str());
                        for (int y = in.to.y + 70; y >= in.to.y + 18; --y) {
                            std::string r;
                            for (int k = -13; k <= 40; ++k) {
                                const int x = dc.x + nrm.x * k, z = dc.y + nrm.y * k;
                                if (!occ(x, y, z)) { r += '.'; continue; }
                                const std::string m = matAt(x, y, z); r += m.empty() ? '#' : m[0];
                            }
                            std::ostringstream o; o << T << "tall y=" << y << " |" << r << "|"; DL.push_back(o.str());
                        }
                        for (int dy : {1, 8, 15}) {
                            std::ostringstream h2; h2 << T << "PLAN at y=" << (in.to.y + dy) << " (goal feet+" << dy << "): cols k=-13..40 along n, rows j=+22..-22 along tangent (" << tan.x << "," << tan.y << ") from door centre (" << dc.x << "," << dc.y << ")";
                            DL.push_back(h2.str());
                            for (int j = 22; j >= -22; --j) {
                                std::string r;
                                for (int k = -13; k <= 40; ++k) {
                                    const int x = dc.x + nrm.x * k + tan.x * j, z = dc.y + nrm.y * k + tan.y * j;
                                    if (!occ(x, in.to.y + dy, z)) { r += '.'; continue; }
                                    const std::string m = matAt(x, in.to.y + dy, z); r += m.empty() ? '#' : m[0];
                                }
                                std::ostringstream o; o << T << "plan+" << dy << " j=" << j << " |" << r << "|"; DL.push_back(o.str());
                            }
                        }
                    }
                }
                // REHEARSAL-DIAG END
            }
            if (rehearsalDiagAnyBlocked)   // REHEARSAL-DIAG (temporary)
                for (const auto& l : rehearsalDiagLines) LOG_WARN_FMT("Settlement", "REHEARSAL-DIAG " << l);
            // M5d-2a (D62 PROPOSED): the way OUT - one route along the world road through each place the wall stands on it
            int leaveRoutes = 0, leaveBlocked = 0, leaveUnplaced = 0, leaveHopOnly = 0, gateRoutes = 0, gateRoutesBlocked = 0;
            struct OutRoute { glm::ivec2 a, b; bool placed; std::string label; int kind; };   // kind 0 = through a gate, 1 = the road out
            std::vector<OutRoute> outRoutes;
            for (const auto& g : *sharedWallGates) outRoutes.push_back({g.inside, g.outside, g.placed, g.label, 0});
            for (const auto& wc : *sharedWallCrossings) outRoutes.push_back({wc.inside, wc.outside, wc.placed, wc.label, 1});
                for (const auto& orr : outRoutes) {
                    const int kind = orr.kind;
                    const bool placed = orr.placed;
                    const glm::ivec2 a = orr.a, b = orr.b;
                    const std::string label = orr.label;
                    const int fi = placed ? seatFeet(a.x, a.y, cellSeatHint(a.x, a.y)) : INT_MIN;
                    const int fo = placed ? seatFeet(b.x, b.y, cellSeatHint(b.x, b.y)) : INT_MIN;
                    if (fi == INT_MIN || fo == INT_MIN) {
                        LOG_WARN_FMT("Settlement", "walkability: " << label << " has no walkable end on " << (placed ? "one side (an end does not seat)" : "one side of the wall along the road")
                                     << " - NOT walked, counted skipped");
                        ++skipped; ++leaveUnplaced; continue;
                    }
                    Core::WalkRoute r;
                    r.label = label;
                    r.from = glm::ivec3(a.x * 9 + 4, fi, a.y * 9 + 4);
                    r.to = glm::ivec3(b.x * 9 + 4, fo, b.y * 9 + 4);
                    r.goalRadiusMicro = 4;
                    const glm::ivec3 lo(std::min(r.from.x, r.to.x) - 8 * 9, std::min(r.from.y, r.to.y) - 27, std::min(r.from.z, r.to.z) - 8 * 9);
                    const glm::ivec3 hi(std::max(r.from.x, r.to.x) + 8 * 9, std::max(r.from.y, r.to.y) + 36, std::max(r.from.z, r.to.z) + 8 * 9);
                    // D65 PROPOSED, as corrected by the audit of M5d-2: every route is walked ON FOOT first - the engine's own
                    // box, 4 micro, the walker residents path with. A world road is emitted in whole cubes (chain 273) and
                    // its own tests walk it with a one-cube HOP; so a road-out route that fails on foot is walked again
                    // with the hop, and one that passes ONLY so is recorded HOP-ONLY: not walkable (a resident on foot
                    // cannot leave by it), not blocked (the road meets its own contract), and it does not refuse the
                    // build. A route that fails both ways is blocked and refuses it.
                    auto rep = Core::checkRoutes(occ, box, {r}, lo, hi, /*diagnose=*/true);
                    bool hopOnly = false;
                    if (kind == 1 && rep.blocked > 0) {
                        Core::AgentBox roadBox = box; roadBox.maxStepUpMicro = 9;
                        const auto hop = Core::checkRoutes(occ, roadBox, {r}, lo, hi, /*diagnose=*/false);
                        hopOnly = hop.walkable > 0;
                    }
                    if (hopOnly) {
                        ++leaveRoutes; ++leaveHopOnly;
                        LOG_WARN_FMT("Settlement", "walkability: HOP-ONLY " << label << " - a resident on foot (4 micro) cannot leave by this road; it passes with the road's one-cube hop (the road's own risers)");
                        routesJ.push_back({{"label", label}, {"walkable", false}, {"hop_walkable", true}, {"leave", true},
                                           {"from", {r.from.x, r.from.y, r.from.z}}, {"to", {r.to.x, r.to.y, r.to.z}}});
                        continue;
                    }
                    walkable += rep.walkable; blocked += rep.blocked;
                    if (kind == 0) { ++gateRoutes; gateRoutesBlocked += rep.blocked; } else { ++leaveRoutes; leaveBlocked += rep.blocked; }
                    for (const auto& rr : rep.routes) {
                        nlohmann::json j = {{"label", rr.label}, {"walkable", rr.walkable}, {kind == 0 ? "wall_gate" : "leave", true},
                                            {"from", {r.from.x, r.from.y, r.from.z}}, {"to", {r.to.x, r.to.y, r.to.z}}};
                        if (!rr.walkable) {
                            j["pinch_from"] = {rr.pinchFrom.x, rr.pinchFrom.y, rr.pinchFrom.z};
                            j["pinch_to"] = {rr.pinchTo.x, rr.pinchTo.y, rr.pinchTo.z};
                            j["reached_from_start"] = rr.reachedFromStart; j["reached_from_goal"] = rr.reachedFromGoal;
                            j["one_way"] = rr.oneWay;
                            LOG_WARN_FMT("Settlement", "walkability: BLOCKED " << (rr.oneWay ? "(ONE-WAY, a drop) " : "") << rr.label
                                         << (kind == 0 ? " - the gate does not pass the road" : " - the settlement cannot be left by this road")
                                         << ": reached " << rr.reachedFromStart << "/" << rr.reachedFromGoal
                                         << " (two large counts mean the floods overlap: the block is a step one way, not at the pinch)"
                                         // O16 L4 run 1 (pm_chain467.txt): the live log said a gate was blocked and not where
                                         << "; walked from micro (" << r.from.x << "," << r.from.y << "," << r.from.z << ") to (" << r.to.x << "," << r.to.y << "," << r.to.z
                                         << "), pinch (" << rr.pinchFrom.x << "," << rr.pinchFrom.y << "," << rr.pinchFrom.z << ") -> (" << rr.pinchTo.x << "," << rr.pinchTo.y << "," << rr.pinchTo.z << ")");
                        }
                        routesJ.push_back(j);
                    }
                }
            // M5e-1: the market is walked. Across it along every way that crosses it - a street like any other, so a
            // blocked crossing refuses the build; and, RECORDED ONLY, from the main street to the front of each stall.
            int marketRoutes = 0, marketBlocked = 0, stallRoutes = 0, stallsReached = 0;
            if (sharedMarket->present) {
                const auto& mk = *sharedMarket;
                const auto walkOne = [&](const glm::ivec2& a, const glm::ivec2& b, const std::string& label, bool counts) {
                    const int fa = seatFeet(a.x, a.y, cellSeatHint(a.x, a.y)), fb = seatFeet(b.x, b.y, cellSeatHint(b.x, b.y));
                    nlohmann::json j = {{"label", label}, {counts ? "market" : "market_stall", true}};
                    if (!counts) j["recorded_only"] = true;
                    bool ok = false;
                    if (fa != INT_MIN && fb != INT_MIN) {
                        Core::WalkRoute r;
                        r.label = label; r.from = {a.x * 9 + 4, fa, a.y * 9 + 4}; r.to = {b.x * 9 + 4, fb, b.y * 9 + 4}; r.goalRadiusMicro = 4;
                        const glm::ivec3 lo((mk.rect.x - 4) * 9, std::min(fa, fb) - 45, (mk.rect.y - 4) * 9);
                        const glm::ivec3 hi((mk.rect.x + mk.rect.z + 4) * 9, std::max(fa, fb) + 45, (mk.rect.y + mk.rect.w + 4) * 9);
                        const auto rep = Core::checkRoutes(occ, box, {r}, lo, hi, /*diagnose=*/true);
                        ok = rep.walkable > 0;
                        j["from"] = {r.from.x, r.from.y, r.from.z}; j["to"] = {r.to.x, r.to.y, r.to.z};
                        if (!ok && !rep.routes.empty()) {
                            const auto& rr = rep.routes[0];
                            j["pinch_from"] = {rr.pinchFrom.x, rr.pinchFrom.y, rr.pinchFrom.z}; j["pinch_to"] = {rr.pinchTo.x, rr.pinchTo.y, rr.pinchTo.z};
                            j["pinch_gap_micro"] = rr.pinchGapMicro; j["reached_from_start"] = rr.reachedFromStart; j["reached_from_goal"] = rr.reachedFromGoal;
                            j["one_way"] = rr.oneWay;
                        }
                    } else { j["start_unsupported"] = fa == INT_MIN; j["goal_unsupported"] = fb == INT_MIN; }
                    j["walkable"] = ok;
                    routesJ.push_back(j);
                    return ok;
                };
                for (const auto& c : mk.crossings) {
                    ++marketRoutes;
                    if (walkOne(c.a, c.b, c.label, true)) ++walkable;
                    else { ++blocked; ++marketBlocked; LOG_WARN_FMT("Settlement", "walkability: BLOCKED " << c.label << " (" << c.a.x << "," << c.a.y << ")->(" << c.b.x << "," << c.b.y << ")"); }
                }
                if (mk.hasStart)
                    for (const auto& s : mk.stalls) {
                        ++stallRoutes;
                        if (walkOne(s.a, s.b, s.label, false)) ++stallsReached;
                        else LOG_WARN_FMT("Settlement", "walkability: " << s.label << " is NOT reached on foot (" << s.b.x << "," << s.b.y << ") - recorded, not refusing");
                    }
                LOG_INFO_FMT("Settlement", "walkability gate: the market - " << marketRoutes << " crossings walked, " << marketBlocked << " blocked; stall fronts reached "
                             << stallsReached << " of " << stallRoutes << " (recorded only)");
            }
            // M5d-3 (D66 PROPOSED): every tower built on the map's wall WORKS from the ground at its door - on foot, both ways
            int towerRoutes = 0, towerBlocked = 0, towerUnplaced = 0, towerStreetRoutes = 0, towerStreetReached = 0;
            for (const auto& tw : *sharedWallTowers) {
                const int fo = seatFeet(tw.out.x, tw.out.y, cellSeatHint(tw.out.x, tw.out.y));
                if (fo == INT_MIN) {
                    // the audit of M5d-3 (defect 1): a tower nobody can stand in front of is a tower that cannot be used -
                    // BLOCKED (it refuses the build), not skipped
                    LOG_WARN_FMT("Settlement", "walkability: BLOCKED " << tw.label << " - the cell outside its door (" << tw.out.x << "," << tw.out.y << ") seats no walker: the tower cannot be entered");
                    ++blocked; ++towerBlocked; ++towerUnplaced; towerRoutes += 1;
                    routesJ.push_back({{"label", tw.label + ": the ground outside its door -> the doorway"}, {"walkable", false}, {"tower", true}, {"start_unsupported", true}});
                    continue;
                }
                const glm::ivec3 outFeet(tw.out.x * 9 + 4, fo, tw.out.y * 9 + 4);
                Core::WalkRoute in;
                in.label = tw.label + ": the ground outside its door -> the doorway";
                in.from = outFeet; in.to = tw.doorFeet; in.goalRadiusMicro = 4;
                Core::WalkRoute up;
                up.label = tw.label + ": the doorway -> the top chamber";
                up.from = tw.doorFeet; up.to = tw.topFeet; up.goalRadiusMicro = 4;
                glm::ivec3 lo = tw.lo; lo.y = std::min(lo.y, fo - 27);
                const std::vector<Core::WalkRoute> towerRts{in, up};
                const auto rep = Core::checkRoutes(occ, box, towerRts, lo, tw.hi, /*diagnose=*/true);
                walkable += rep.walkable; blocked += rep.blocked; towerRoutes += static_cast<int>(towerRts.size()); towerBlocked += rep.blocked;
                for (size_t ri = 0; ri < rep.routes.size() && ri < towerRts.size(); ++ri) {
                    const auto& rr = rep.routes[ri];
                    nlohmann::json j = {{"label", rr.label}, {"walkable", rr.walkable}, {"tower", true},
                                        {"from", {towerRts[ri].from.x, towerRts[ri].from.y, towerRts[ri].from.z}}, {"to", {towerRts[ri].to.x, towerRts[ri].to.y, towerRts[ri].to.z}}};
                    if (!rr.walkable) {
                        j["pinch_from"] = {rr.pinchFrom.x, rr.pinchFrom.y, rr.pinchFrom.z};
                        j["pinch_to"] = {rr.pinchTo.x, rr.pinchTo.y, rr.pinchTo.z};
                        j["pinch_gap_micro"] = rr.pinchGapMicro;
                        j["reached_from_start"] = rr.reachedFromStart; j["reached_from_goal"] = rr.reachedFromGoal;
                        j["start_unsupported"] = rr.startUnsupported; j["goal_unsupported"] = rr.goalUnsupported;
                        j["one_way"] = rr.oneWay;
                        LOG_WARN_FMT("Settlement", "walkability: BLOCKED " << (rr.oneWay ? "(ONE-WAY, a drop) " : "") << rr.label << " - the tower cannot be used: pinch ("
                                     << rr.pinchFrom.x << "," << rr.pinchFrom.y << "," << rr.pinchFrom.z << ")->(" << rr.pinchTo.x << "," << rr.pinchTo.y << "," << rr.pinchTo.z
                                     << ") gap " << rr.pinchGapMicro << " micro; reached " << rr.reachedFromStart << "/" << rr.reachedFromGoal
                                     << (rr.startUnsupported ? " START-UNSUPPORTED" : "") << (rr.goalUnsupported ? " GOAL-UNSUPPORTED" : ""));
                    }
                    routesJ.push_back(j);
                }
                if (tw.hasStreet) {   // RECORDED ONLY (D66): is the tower's door reached from the nearest way? Not counted walkable or blocked.
                    ++towerStreetRoutes;
                    const int fs = seatFeet(tw.street.x, tw.street.y, cellSeatHint(tw.street.x, tw.street.y));
                    bool reached = false;
                    int sReachedStart = -1, sReachedGoal = -1;
                    glm::ivec3 sPinchFrom(0), sPinchTo(0);
                    glm::ivec3 sFrom(tw.street.x * 9 + 4, fs == INT_MIN ? 0 : fs, tw.street.y * 9 + 4);
                    if (fs != INT_MIN) {
                        Core::WalkRoute sr;
                        sr.label = tw.label + ": the nearest way -> the ground outside its door";
                        sr.from = sFrom; sr.to = outFeet; sr.goalRadiusMicro = 4;
                        const glm::ivec3 slo(std::min(sr.from.x, sr.to.x) - 8 * 9, std::min(sr.from.y, sr.to.y) - 27, std::min(sr.from.z, sr.to.z) - 8 * 9);
                        const glm::ivec3 shi(std::max(sr.from.x, sr.to.x) + 8 * 9, std::max(sr.from.y, sr.to.y) + 36, std::max(sr.from.z, sr.to.z) + 8 * 9);
                        const auto srep = Core::checkRoutes(occ, box, {sr}, slo, shi, /*diagnose=*/true);
                        reached = srep.walkable > 0;
                        if (!srep.routes.empty()) { sReachedStart = srep.routes[0].reachedFromStart; sReachedGoal = srep.routes[0].reachedFromGoal; sPinchFrom = srep.routes[0].pinchFrom; sPinchTo = srep.routes[0].pinchTo; }
                    }
                    if (reached) ++towerStreetReached;
                    routesJ.push_back({{"label", tw.label + ": the nearest way -> the ground outside its door"}, {"walkable", reached}, {"tower_street", true}, {"recorded_only", true},
                                       {"street_seated", fs != INT_MIN}, {"from", {sFrom.x, sFrom.y, sFrom.z}}, {"to", {outFeet.x, outFeet.y, outFeet.z}},
                                       {"reached_from_start", sReachedStart}, {"reached_from_goal", sReachedGoal},
                                       {"pinch_from", {sPinchFrom.x, sPinchFrom.y, sPinchFrom.z}}, {"pinch_to", {sPinchTo.x, sPinchTo.y, sPinchTo.z}}});
                    if (!reached)
                        LOG_WARN_FMT("Settlement", "walkability: " << tw.label << " is NOT reached on foot from the nearest way (" << tw.street.x << "," << tw.street.y
                                     << ") within the walked band - recorded, not refusing (the plan has no lane along the wall)");
                }
            }
            if (!sharedWallTowers->empty())
                LOG_INFO_FMT("Settlement", "walkability gate: the wall's towers - " << sharedWallTowers->size() << " built, " << towerRoutes << " routes walked (door, climb), " << towerBlocked
                             << " blocked, " << towerUnplaced << " not walked; reached from the nearest way: " << towerStreetReached << " of " << towerStreetRoutes << " (recorded only)");
            // O39 (pm_chain495.txt): the routes above are walked by the micro probe, street -> door. A resident paths on the
            // NavGraph, which steps cell to cell (4 micro up, a fall down) - and a house could be walked TO and not FROM
            // (the creek city: three houses beyond a one-cube fall in their street; their residents never left). So the
            // gate asks THAT graph too, both ways, between each lot's door approach and the hub. A lot that cannot be
            // left, or reached, is recorded and warned - and, unless {"nav_gate": false}, a BLOCKED route that refuses the
            // build. It REFUSES BY DEFAULT since pm_chain515.txt (the village's island lot was its door spur's grade, the
            // walled city's nine a crest the walker graph would not step over - both cured). Counted apart either way.
            int navAsked = 0, navTrapped = 0, navCut = 0, navNoStand = 0;
            if (!navDoors->empty() && navHubSet) {
                Core::NavGraph graph(
                    Core::CellFillFunc([chunkManager](const glm::ivec3& c) {
                        switch (chunkManager->getVoxelTypeAt(c)) {
                            case VoxelLocation::CUBE:  return Core::CellFill::Solid;
                            case VoxelLocation::EMPTY: return Core::CellFill::Empty;
                            default:                   return Core::CellFill::Partial;
                        }
                    }),
                    Core::MicroQueryFunc([chunkManager](const glm::ivec3& m) { return chunkManager->occupiedMicro(m); }));
                const Core::NavAgentProfile navAgent{};
                graph.buildRegion(glm::ivec2(navSite.x - 8, navSite.y - 8), glm::ivec2(navSite.x + navSite.z + 8, navSite.y + navSite.w + 8), navAgent);
                // Rehearsal (the lab world's village, built by the EDITOR: refused on its tavern alone - "cannot be reached
                // NOR left", feet 258 where the ground beside it stands at 213). Measured: a lot's asked cell is its door
                // + 2 cells along the normal, and the tavern's gable-end roof reaches over that cell (the graph holds TWO
                // surfaces there: feet 213 with 43 micro of headroom, and feet 258 - the roof's top, no neighbour). The
                // standing level was sought from the top of everything in the column (cellSeatHint), so the asker stood ON
                // THE ROOF. A lot's asked cell has a known level: the built door's threshold (what the street -> door
                // routes above seat with). It is the hint here; the column's top stays the hint for a cell with no door
                // (the hub, {"nav_gate_also"}) and the fallback when nothing seats under the threshold.
                const auto doorThresholdAt = [&](const glm::ivec2& c) {
                    if (!navSeatFromThreshold) return INT_MIN;
                    for (const auto& fd : *sharedFrontDoors)
                        if (fd.hasDoor && fd.thresholdMicro >= 0 && fd.door + fd.normal * 2 == c) return fd.thresholdMicro;
                    return INT_MIN;
                };
                const auto standAt = [&](const glm::ivec2& c, glm::vec3& out) {
                    const int doorHint = doorThresholdAt(c);
                    int f = doorHint != INT_MIN ? seatFeet(c.x, c.y, doorHint) : INT_MIN;
                    if (f == INT_MIN) f = seatFeet(c.x, c.y, cellSeatHint(c.x, c.y));
                    if (f == INT_MIN) return false;
                    out = glm::vec3(static_cast<float>(c.x) + 0.5f, static_cast<float>(f) / 9.0f, static_cast<float>(c.y) + 0.5f);
                    return true;
                };
                glm::vec3 hub;
                // pm_chain878.txt (the twenty-eighth audit): a hub with NO standing place skipped the loop below and the gate
                // passed with nothing asked. It is itself a blocked route when the gate refuses.
                const bool hubStands = standAt(navHub, hub);
                if (!hubStands) {
                    LOG_WARN_FMT("Settlement", "walkability: the residents' graph has NO standing place at the hub (" << navHub.x << "," << navHub.y << ") - " << navDoors->size()
                                 << " lot(s) could not be asked" << (navGateBlocks ? " (refusing)" : " (recorded only)"));
                    if (navGateBlocks) { ++blocked; routesJ.push_back({{"label", "the hub has no standing place (nav graph)"}, {"walkable", false}, {"nav_graph", true}}); }
                }
                if (hubStands)
                    for (const auto& [cell, label] : *navDoors) {
                        glm::vec3 a;
                        // (the audit) a lot with NO standing place at its asked cell is not skipped: it is asked and fails both ways
                        const bool stands = standAt(cell, a);
                        if (!stands) { a = glm::vec3(static_cast<float>(cell.x) + 0.5f, 0.0f, static_cast<float>(cell.y) + 0.5f); ++navNoStand; }
                        ++navAsked;
                        const bool in = stands && graph.findPath(hub, a, navAgent).found, out = stands && graph.findPath(a, hub, navAgent).found;
                        if (in && out) continue;
                        if (navGateBlocks) ++blocked;
                        if (!in) ++navCut;        // (the audit: an isolated lot is counted BOTH ways - it was "cannot be reached" only)
                        if (!out) ++navTrapped;
                        // what stands there: the feet at the asked cell and at its 8 neighbours, and the hub's (chain 500)
                        std::string ring;
                        for (int dz = 1; dz >= -1; --dz) for (int dx = -1; dx <= 1; ++dx) {
                            const int f = seatFeet(cell.x + dx, cell.y + dz, cellSeatHint(cell.x + dx, cell.y + dz));
                            ring += " " + (f == INT_MIN ? std::string("-") : std::to_string(f));
                        }
                        LOG_WARN_FMT("Settlement", "walkability: BLOCKED on the residents' graph - " << label << " at (" << cell.x << "," << cell.y << ") "
                                     << (in ? "can be reached from the main street and NOT left" : "cannot be reached from the main street")
                                     << (out ? "" : (in ? "" : " NOR left")) << "; feet there " << static_cast<int>(std::lround(a.y * 9.0f)) << ", the 3 x 3 round it (north row first):" << ring
                                     << "; the hub (" << navHub.x << "," << navHub.y << ") feet " << static_cast<int>(std::lround(hub.y * 9.0f)));
                        if (navTrapped + navCut <= 2) {   // (the first two lots only: the probe over a whole site takes seconds a lot)
                            // O39 (f) (pm_chain510.txt): is it the GROUND or the QUESTION? The micro probe - the walker the gate's own
                            // routes use - walks the same pair over the whole site: there and back. And does the graph hold
                            // a surface at all where the lot and the hub are asked?
                            Core::WalkRoute pr;
                            pr.label = label + " (probe)";
                            pr.from = glm::ivec3(cell.x * 9 + 4, static_cast<int>(std::lround(a.y * 9.0f)), cell.y * 9 + 4);
                            pr.to = glm::ivec3(navHub.x * 9 + 4, static_cast<int>(std::lround(hub.y * 9.0f)), navHub.y * 9 + 4);
                            pr.goalRadiusMicro = 4;
                            const int yLo = std::min(pr.from.y, pr.to.y) - 90, yHi = std::max(pr.from.y, pr.to.y) + 90;
                            const glm::ivec3 plo((navSite.x - 8) * 9, yLo, (navSite.y - 8) * 9), phi((navSite.x + navSite.z + 8) * 9, yHi, (navSite.y + navSite.w + 8) * 9);
                            const auto prep = Core::checkRoutes(occ, box, {pr}, plo, phi, /*diagnose=*/true);
                            const bool probeOk = prep.walkable > 0;
                            const bool oneWay = !prep.routes.empty() && prep.routes[0].oneWay;
                            LOG_WARN_FMT("Settlement", "walkability:   " << label << " - the micro probe from the same cell to the hub and back: " << (probeOk ? "WALKS" : (oneWay ? "one way only" : "BLOCKED"))
                                         << " (reached " << (prep.routes.empty() ? 0 : prep.routes[0].reachedFromStart) << " / " << (prep.routes.empty() ? 0 : prep.routes[0].reachedFromGoal)
                                         << "); the graph holds a surface at the lot's cell: " << (graph.surfaceAt(a).valid() ? "yes" : "NO") << ", at the hub: " << (graph.surfaceAt(hub).valid() ? "yes" : "NO"));
                            // where the graph's reach stops (chain 511): the cells on the straight line hub -> lot, each asked
                            // from the hub and toward the hub; the first cell either answer changes at, with the feet there
                            if (navTrapped + navCut <= 3) {
                                std::string trace;
                                const int steps = std::max(std::abs(cell.x - navHub.x), std::abs(cell.y - navHub.y));
                                char prevIn = '?', prevOut = '?';
                                for (int t = 0; t <= steps; ++t) {
                                    const glm::ivec2 c(navHub.x + (cell.x - navHub.x) * t / std::max(1, steps), navHub.y + (cell.y - navHub.y) * t / std::max(1, steps));
                                    glm::vec3 pt;
                                    if (!standAt(c, pt)) continue;
                                    const char ci = graph.findPath(hub, pt, navAgent).found ? 'y' : 'N', co = graph.findPath(pt, hub, navAgent).found ? 'y' : 'N';
                                    if (ci != prevIn || co != prevOut)
                                        trace += " (" + std::to_string(c.x) + "," + std::to_string(c.y) + ") feet " + std::to_string(static_cast<int>(std::lround(pt.y * 9.0f))) + " from-hub " + ci + " to-hub " + co + ";";
                                    prevIn = ci; prevOut = co;
                                }
                                LOG_WARN_FMT("Settlement", "walkability:   " << label << " - along the straight line from the hub, where the graph's answer changes:" << trace);
                            }
                            {   // REHEARSAL-DIAG (the village, run 3: the walker's probe WALKS between the asked cell and the hub
                                // and the graph does not). What the GRAPH holds: the surfaces of the asked cell and its four
                                // neighbours, each with its four crossings (the neighbour's feet it joins, - = none); and what
                                // STANDS: the standing offset of every micro column of the 3 x 3 cells against the asked feet.
                                const int feetA = static_cast<int>(std::lround(a.y * 9.0f));
                                static const int kGX[5] = {0, 1, -1, 0, 0}, kGZ[5] = {0, 0, 0, 1, -1};
                                static const int kEX[4] = {1, -1, 0, 0}, kEZ[4] = {0, 0, 1, -1};   // NavSurface::edge order: +x, -x, +z, -z
                                for (int n = 0; n < 5; ++n) {
                                    const int gx = cell.x + kGX[n], gz = cell.y + kGZ[n];
                                    std::string s;
                                    for (const auto& sf : graph.columnSurfaces(gx, gz)) {
                                        if (std::abs(sf.floorTopMicro - feetA) > 45) continue;
                                        s += " [feet " + std::to_string(sf.floorTopMicro) + " headroom " + std::to_string(sf.headroomMicro) + " ->";
                                        for (int d = 0; d < 4; ++d) {
                                            const auto& nc = graph.columnSurfaces(gx + kEX[d], gz + kEZ[d]);
                                            s += (d == 0 ? " +x " : d == 1 ? " -x " : d == 2 ? " +z " : " -z ");
                                            s += (sf.edge[d] >= 0 && sf.edge[d] < static_cast<int>(nc.size())) ? std::to_string(nc[static_cast<size_t>(sf.edge[d])].floorTopMicro) + "/slack " + std::to_string(sf.slack[d]) : std::string("-");
                                        }
                                        s += "]";
                                    }
                                    LOG_WARN_FMT("Settlement", "REHEARSAL-DIAG NAV " << label << " | graph cell (" << gx << "," << gz << ")" << (n == 0 ? " ASKED" : "") << ":" << (s.empty() ? " no surface within 45 micro of the asked feet" : s));
                                }
                                LOG_WARN_FMT("Settlement", "REHEARSAL-DIAG NAV " << label << " | standing offsets against feet " << feetA << " over the 3 x 3 cells, x " << (cell.x - 1) * kMicroPerCell << ".." << (cell.x + 2) * kMicroPerCell - 1
                                             << " left to right, z " << (cell.y + 2) * kMicroPerCell - 1 << " down to " << (cell.y - 1) * kMicroPerCell << " (. at the feet, 1-9 above, # more, a-i below, _ more, blank none within 30 under the head):");
                                for (int mz = (cell.y + 2) * kMicroPerCell - 1; mz >= (cell.y - 1) * kMicroPerCell; --mz) {
                                    std::string row;
                                    for (int mx = (cell.x - 1) * kMicroPerCell; mx < (cell.x + 2) * kMicroPerCell; ++mx) {
                                        int top = INT_MIN;
                                        for (int my = feetA + kAgentHeightMicro; my > feetA - 30; --my) if (occ(mx, my, mz)) { top = my; break; }
                                        const int dlt = top == INT_MIN ? INT_MIN : top + 1 - feetA;
                                        row += dlt == INT_MIN ? ' ' : dlt == 0 ? '.' : (dlt > 0 ? (dlt <= 9 ? static_cast<char>('0' + dlt) : '#') : (dlt >= -9 ? static_cast<char>('a' - 1 - dlt) : '_'));
                                        if ((mx + 1) % kMicroPerCell == 0) row += '|';
                                    }
                                    LOG_WARN_FMT("Settlement", "REHEARSAL-DIAG NAV " << label << " | z " << mz << " " << row << ((mz % kMicroPerCell == 0) ? "  <- cell edge" : ""));
                                }
                            }
                        }
                        if (navGateBlocks) routesJ.push_back({{"label", label + (in ? ": cannot be left (nav graph)" : ": cannot be reached (nav graph)")}, {"walkable", false}, {"nav_graph", true}});
                    }
                LOG_INFO_FMT("Settlement", "walkability gate: the residents' graph - " << navAsked << " lots asked both ways to the hub, " << navTrapped
                             << " cannot be left, " << navCut << " cannot be reached" << (navGateBlocks ? " (refusing)" : " (recorded only)"));
                (*pathsJsonP)["nav_graph"] = {{"asked", navAsked}, {"cannot_be_left", navTrapped}, {"cannot_be_reached", navCut}, {"refuses", navGateBlocks},
                                                  {"lots", static_cast<int>(navDoors->size())}, {"no_standing_place", navNoStand}, {"hub_stands", hubStands}};
            }
            else {   // O73: the check did not run - SAID, not silent
                const char* why = navDoors->empty() ? "no lot with a door on the map" : "no way with a node to take a hub from";
                LOG_WARN_FMT("Settlement", "walkability gate: the residents' graph was NOT asked - " << why);
                (*pathsJsonP)["nav_graph"] = {{"asked", 0}, {"lots", static_cast<int>(navDoors->size())}, {"no_standing_place", 0}, {"skipped", why}};
            }
            if (!sharedWallGates->empty())
                LOG_INFO_FMT("Settlement", "walkability gate: the wall's gates - " << gateRoutes << " walked through, " << gateRoutesBlocked << " blocked");
            if (!sharedWallCrossings->empty())
                LOG_INFO_FMT("Settlement", "walkability gate: the way out - " << leaveRoutes << " road route(s) through the wall walked, " << leaveBlocked << " blocked, "
                             << leaveHopOnly << " passable ONLY by a one-cube hop (not on foot), " << leaveUnplaced << " not walked");
            LOG_INFO_FMT("Settlement", "walkability gate: " << walkable << " walkable, " << blocked
                         << " blocked over " << (walkable + blocked) << " routes ("
                         << sharedFrontDoors->size() << " front doors of " << *sharedBuilt << " built, " << skipped << " skipped)");
            // The 35th audit: every route on record, one line each, so what was asked can be READ. What this gate walks:
            // Core::checkRoutes' flood of the walker's BOX over the built micro cells (not the character controller);
            // street -> door and door -> each GROUND-floor room (rooms of story != 0 are not walked here); a residents'-
            // graph entry appears only when a lot FAILS it (the asked lots are counted in the line above it).
            {
                int ri = 0;
                for (const auto& r : routesJ)
                    LOG_INFO_FMT("Settlement", "walkability route " << (++ri) << " of " << routesJ.size() << ": " << r.value("label", std::string("?")) << " - "
                                 << (r.value("recorded_only", false) ? "recorded only, " : "") << (r.value("walkable", false) ? "walkable" : "BLOCKED"));
            }
            (*pathsJsonP)["walkability"] = {{"routes", routesJ}, {"walkable", walkable},
                                            {"blocked", blocked}, {"failed", blocked}, {"skipped", skipped},
                                            {"doors", sharedFrontDoors->size()}, {"built", *sharedBuilt}};
            (*pathsJsonP)["walkability"]["leave_routes"] = leaveRoutes;
            (*pathsJsonP)["walkability"]["leave_blocked"] = leaveBlocked;
            (*pathsJsonP)["walkability"]["leave_unplaced"] = leaveUnplaced;
            (*pathsJsonP)["walkability"]["leave_hop_only"] = leaveHopOnly;
            (*pathsJsonP)["walkability"]["wall_gate_routes"] = gateRoutes;
            (*pathsJsonP)["walkability"]["wall_gate_blocked"] = gateRoutesBlocked;
            (*pathsJsonP)["walkability"]["towers"] = sharedWallTowers->size();
            (*pathsJsonP)["walkability"]["tower_routes"] = towerRoutes;
            (*pathsJsonP)["walkability"]["tower_blocked"] = towerBlocked;
            (*pathsJsonP)["walkability"]["tower_unplaced"] = towerUnplaced;
            (*pathsJsonP)["walkability"]["tower_street_routes"] = towerStreetRoutes;
            (*pathsJsonP)["walkability"]["tower_reached_from_street"] = towerStreetReached;
            (*pathsJsonP)["walkability"]["market_routes"] = marketRoutes;
            (*pathsJsonP)["walkability"]["market_blocked"] = marketBlocked;
            (*pathsJsonP)["walkability"]["market_stall_routes"] = stallRoutes;
            (*pathsJsonP)["walkability"]["market_stalls_reached"] = stallsReached;
            (*pathsJsonP)["walkability"]["market_ways_in_square"] = sharedMarket->waysInSquare;
            *walkJsonP = (*pathsJsonP)["walkability"];
            }});
        }

        // Nav rebuild after EVERYTHING: per-building builds refresh their own boxes
        // (StructureBuildService onRegionChanged), but street paving / terraces / fence
        // spurs mutate terrain outside those boxes, and on a fresh world the grid may not
        // exist at all (built pre-settlement over near-empty chunk bounds) — so region
        // refreshes hit no cells. One full rebuild re-derives bounds from the now-loaded
        // chunks; without it navgrid/path over the finished settlement returns found:false.
        // O72 (2026-11-29): that full rebuild is now a REGIONAL refresh that CREATES missing cells
        // (NPCManager::refreshNavRegion) - the same guarantee over the site's box, without rebuilding
        // the whole grid over the loaded chunks' centred bounding box.
        units.push_back({"nav rebuild", [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo,
                                          walkJsonP, allowUnwalkable, navSite = glm::ivec4(ox, oz, W, D)]() {
            if (gateOutcome(*walkJsonP, allowUnwalkable).value("fails_build", false)) {
                LOG_WARN_FMT("Settlement", "walkability gate BLOCKED the build (" << walkJsonP->value("blocked", 0)
                             << " blocked routes, " << walkJsonP->value("skipped", 0)
                             << " front door(s) unseated) - nav rebuild skipped; the settlement is a refused outcome");
                return;
            }
            // REGIONAL (O72): the site's own box + 8, the walkability gate's box - not the
            // loaded chunks' centred 512 x 512 box, which an off-centre site can fall outside.
            if (npcManager) npcManager->refreshNavRegion(glm::ivec2(navSite.x - 8, navSite.y - 8),
                                                         glm::ivec2(navSite.x + navSite.z + 8, navSite.y + navSite.w + 8));
        }});

        // Residents (playable-town increment 4): one NPC per building, planned from the
        // locations the buildings just registered — the smith works the smithy, everyone
        // sleeps at home and hits the tavern in the evening (ResidentPlanner). Runs after
        // the nav rebuild so residents can path from frame one. Program-mode default ON;
        // {"residents": false} opts out (worldforge builds do — the ResidentSpawner owns
        // their lifecycle). NPCs are DERIVED state, never persisted; the LOCATIONS persist
        // (world_meta["locations"]) and the ResidentSpawner re-derives identical residents
        // on reload/stream-in, adopting any this unit spawned by their deterministic names.
        const bool spawnResidents = programMode && p.value("residents", true);
        if (spawnResidents) {
            const int rW = W, rD = D, rOx = ox, rOz = oz;
            units.push_back({"spawn residents", [chunkManager, placedObjectManager, objectTemplateManager, locationRegistry, npcManager, pushUndo, residentsJsonP, rW, rD, rOx, rOz,
                                              walkJsonP, allowUnwalkable]() {
                if (gateOutcome(*walkJsonP, allowUnwalkable).value("fails_build", false)) return;  // M0: no residents in a refused town
                if (!npcManager || !locationRegistry) return;
                std::vector<Core::Location> locs;
                for (const auto& [id, loc] : locationRegistry->getAllLocations()) {
                    if (loc.position.x < rOx - 4 || loc.position.x > rOx + rW + 4 ||
                        loc.position.z < rOz - 4 || loc.position.z > rOz + rD + 4)
                        continue;
                    locs.push_back(loc);
                }
                auto plans = Core::ResidentPlanner::planResidents(locs);
                int spawned = 0, adopted = 0, failed = 0;
                for (const auto& pl : plans) {
                    // The live ResidentSpawner (streaming/reload path) spawns a resident as
                    // soon as its building's locations land - by the same deterministic name.
                    // ADOPT it (schedule refreshed from the final plan) instead of failing on
                    // "already exists" and reporting a bogus 0/N (Ravenmere G-70).
                    if (auto* existing = npcManager->getNPC(pl.name)) {
                        if (auto* sb = dynamic_cast<Scene::ScheduledBehavior*>(existing->getBehavior()))
                            sb->setSchedule(pl.schedule);
                        ++adopted;
                        continue;
                    }
                    auto* npc = npcManager->spawnProceduralNPC(
                        pl.name, "resources/animated_characters/humanoid.anim",
                        pl.spawnPos + glm::vec3(0.0f, 1.0f, 0.0f),
                        Core::NPCBehaviorType::Scheduled, pl.role);
                    if (!npc) {
                        LOG_WARN_FMT("Settlement", "resident spawn FAILED: " << pl.name);
                        ++failed;
                        continue;
                    }
                    if (auto* sb = dynamic_cast<Scene::ScheduledBehavior*>(npc->getBehavior()))
                        sb->setSchedule(pl.schedule);
                    ++spawned;
                }
                LOG_INFO_FMT("Settlement", "residents: " << spawned << " spawned + " << adopted
                             << " adopted of " << plans.size() << " planned (" << failed << " failed)");
                (*residentsJsonP) = {{"spawned", spawned}, {"adopted", adopted}, {"failed", failed},
                                     {"planned", plans.size()}};
            }});
        }

        nlohmann::json programJson = nlohmann::json::object();
        if (programMode && tierP) {
            // Echo {era, tier, seed, density} so a live build is exactly reproducible
            // (determinism contract; density echoes CLAMPED so the caller sees what applied).
            programJson = {{"era", era}, {"tier", tierName}, {"seed", seed},
                           {"density", density}, {"morphology", tierP->morphology},
                           // the EFFECTIVE cap after density and site scaling (echoed, so a
                           // caller can tell "the site was full" from "the cap bound")
                           {"buildings_cap", tierP->buildingsMax}};
            if (mainStreetMode) {
                programJson["main_street"] = {{"x", ox + msl.mainStreet.x}, {"z", oz + msl.mainStreet.z},
                                              {"w", msl.mainStreet.w}, {"d", msl.mainStreet.d}};   // a map build: the primary way's bounding box
                if (primaryWayId >= 0) programJson["primary_way"] = primaryWayId;
                programJson["dropped_plots"] = droppedPlots;
                if ((int)buildings.size() < tierP->buildingsMin)
                    programJson["below_tier_min"] = tierP->buildingsMin;   // surfaced, not silent
            }
        }
        const nlohmann::json settlementJson =
            {{"plots", layout.plots.size()}, {"streets", layout.streets.size()},
             {"buildings", buildings.size()}, {"origin", {{"x", ox}, {"y", oy}, {"z", oz}}}};

    // M0: the derived canopy margins are part of the plan's record (a caller/test can see them).
    programJson["parcel_clear_margin"] = parcelClearMargin;
    programJson["canopy_sweep_margin"] = canopySweepMargin;
    programJson["canopy_margin_source"] = canopyMarginSource;
    programJson["terrace_top"] = terraceTop;
    programJson["terrace_fill"] = terraceFill;
    programJson["fence_material"] = fenceMat;
    programJson["path_material"] = pathMat;
    res.settlement   = settlementJson;
    if (!chunkManager) {
        // Planning without a world is legitimate (a caller may only want the layout), but
        // EVERY site-prep unit is world-gated, so the returned plan builds BUILDINGS ONLY --
        // no parcel clearing, terracing, street paving, fences or yard props. Surface that
        // instead of handing back a quietly partial plan.
        res.settlement["site_prep_skipped"] = true;
        res.settlement["site_prep_skipped_reason"] =
            "no ChunkManager: clearing / terracing / paving / fencing / yard-prop units were "
            "not planned; this plan places buildings only";
    }
    if (mapLots) {
        programJson["map_sampler"] = mapSampler;
        programJson["target_lots"] = siteMap.targetLots;   // the growth's aim; fewer buildings than this = lots the site did not seat (surfaced)
        res.map = siteMap.toJson();
        res.settlement["map"] = {{"lots", siteMap.lots.size()}, {"ways", siteMap.ways.size()}, {"nodes", siteMap.nodes.size()}, {"entry_node", siteMap.entryNode}};
        res.settlement["map_source"] = (params.is_object() && params.contains("stored_map") && params["stored_map"].is_object()) ? "stored" : "planned";   // M6-4a
    }
    res.program      = programJson;
    res.queuedBuilds = queued;
    res.jobLabel     = programMode
                           ? ("settlement " + era + "/" + tierName + " seed " + std::to_string(seed))
                           : std::string("settlement (legacy params)");
    // M6-2 (pm_chain636.txt): every unit runs inside its own id scope, so the objects it registers get the same ids
    // whenever this settlement is built from these params. The key is the caller's `object_scope` when given (the
    // orchestrator's plan hash + site id, when M6's trigger lands), else a hash of the params.
    if (deps.placedObjects) {
        std::string siteKey = params.is_object() ? params.value("object_scope", std::string()) : std::string();
        if (siteKey.empty()) siteKey = "settlement:" + Core::Uuid::fromName(params.dump());
        PlacedObjectManager* pom = deps.placedObjects;
        for (size_t ui = 0; ui < units.size(); ++ui) {
            const std::string scope = siteKey + "/" + std::to_string(ui) + ":" + units[ui].label;
            units[ui].run = [inner = std::move(units[ui].run), pom, scope] {
                struct Scope { PlacedObjectManager* p; ~Scope() { p->setUuidScope(std::string()); } } guard{pom};
                pom->setUuidScope(scope);
                inner();
            };
        }
    }
    res.units        = std::move(units);
    return res;
}

std::pair<glm::ivec3, glm::ivec3> SettlementBuildService::roomGoalBox(int rx, int rz, int rw, int rd, int feetMicro) {
    const int ix0 = (rw > 2) ? rx + 1 : rx, ix1 = (rw > 2) ? rx + rw - 1 : rx + rw;
    const int iz0 = (rd > 2) ? rz + 1 : rz, iz1 = (rd > 2) ? rz + rd - 1 : rz + rd;
    return {glm::ivec3(ix0 * 9, feetMicro - 9, iz0 * 9), glm::ivec3(ix1 * 9 - 1, feetMicro + 9, iz1 * 9 - 1)};
}

nlohmann::json SettlementBuildService::gateOutcome(const nlohmann::json& walkability,
                                                   bool allowUnwalkable) {
    // Pure: the verdict is a function of the gate's result and the override, nothing
    // else — the editor response, the WorldForge checkpoint and the post-gate units
    // must never disagree about whether a settlement failed its gate.
    const bool ran = walkability.is_object() && walkability.contains("blocked");
    const int walkable = ran ? walkability.value("walkable", 0) : 0;
    const int blocked  = ran ? walkability.value("blocked", 0) : 0;
    // M0 row 2d (solution-auditor 2026-10-15): a SKIPPED front door - one whose street or
    // passage endpoint does not seat the agent at the threshold, or that recorded no
    // threshold - is a door nobody can use. The gate used to skip it as "probe input" and
    // pass (the town's tavern: "5 front doors, 1 skipped" shipped). It now fails the build
    // like a blocked route ("unseated"), with the same override.
    const int skipped  = ran ? walkability.value("skipped", 0) : 0;
    // M5a-1 (chain 74): a gate that measured NO door of a built building is not a pass - the
    // headless rig built 3 and 5 buildings whose doors were never recorded and "passed" on 0 routes.
    // The gate unit records how many buildings realized and how many front doors it saw; a
    // shortfall fails the build like a blocked route ("doorless"), with the same override. A
    // built count of 0 (every lot refused) is not doorless - it is "empty", below; a
    // result without the counts (an older record) keeps its old reading.
    const int doors = ran ? walkability.value("doors", -1) : -1;
    const int built = ran ? walkability.value("built", -1) : -1;
    const bool doorless = ran && built > 0 && doors >= 0 && doors < built;
    // pm_chain327 (chain 323): built == 0 used to read "passed" ("the lot failures carry that") - a fixture hamlet whose
    // six lots were all refused printed "passed, 0 doors of 0 built". A plan with no building is refused at plan time,
    // so 0 built HERE means every lot failed: nothing was measured, and a settlement of nothing is not a pass ("empty").
    const bool empty = ran && built == 0;
    std::string gate = "not_run";
    bool failsBuild = false;
    if (ran) {
        if (blocked <= 0 && skipped <= 0 && !doorless && !empty) gate = "passed";
        else if (allowUnwalkable)         gate = "overridden";
        else if (blocked > 0) { gate = "blocked";  failsBuild = true; }
        else if (skipped > 0) { gate = "unseated"; failsBuild = true; }
        else if (doorless)    { gate = "doorless"; failsBuild = true; }
        else                  { gate = "empty";    failsBuild = true; }
    }
    nlohmann::json out = {{"gate", gate}, {"walkable", walkable}, {"blocked", blocked},
                          {"skipped", skipped}, {"fails_build", failsBuild}};
    if (doors >= 0) out["doors"] = doors;
    if (built >= 0) out["built"] = built;
    if (failsBuild) {   // ONE wording for the editor response, the job result and the ledger
        out["error"] = "unwalkable: " + std::to_string(blocked) + " of " + std::to_string(blocked + walkable)
                       + " routes blocked (street->door, door->room, a wall's gates, the road out through a wall), " + std::to_string(skipped)
                       + " not walked for want of a seat (a front door, a wall gate or a road crossing) (walkability gate)";
        if (doorless)
            out["error"] = out["error"].get<std::string>() + "; doorless: " + std::to_string(built - doors) + " of "
                           + std::to_string(built) + " built building(s) recorded no front door - the gate measured nothing for them";
        if (empty)
            out["error"] = out["error"].get<std::string>() + "; nothing built: every lot was refused, so the gate measured no door";
    }
    return out;
}

StructureBuildService::Deps SettlementBuildService::Deps::structureDeps() const {
    StructureBuildService::Deps d;
    d.chunkManager  = chunkManager;
    d.placedObjects = placedObjects;
    d.templates     = templates;
    d.locations     = locations;
    d.npcs          = npcs;
    d.itemProps     = itemProps;      // M3c: sign items + tableware in settlements
    d.keepClear     = keepClear;      // designer anchors stay furniture-free
    d.pushUndo      = pushUndo;       // editor undo snapshot, forwarded
    d.addPointLight = addPointLight;  // M5: light settlement interiors too
    d.canvasSink    = canvasSink;     // F7.12 (main): each house's 1/8 m shell into the switched world
    d.canvasFurnish = canvasFurnish;  // REHEARSAL (run R9): main's 1/8 m furnish (F7.21b-f), when the host asks
    return d;
}

int SettlementBuildService::canopyMarginCubes(const std::vector<int>& crownHalfWidths, int floorCubes) {
    int m = floorCubes;
    for (int hw : crownHalfWidths) m = std::max(m, hw);
    return m;
}

std::set<int> SettlementBuildService::failedPlots(const nlohmann::json& lotFailures,
                                                  const std::vector<int>& lotToPlot) {
    std::set<int> out;
    if (!lotFailures.is_array()) return out;
    for (const auto& f : lotFailures) {
        const int lot = f.value("lot", -1);
        if (lot >= 0 && lot < static_cast<int>(lotToPlot.size()) && lotToPlot[lot] >= 0)
            out.insert(lotToPlot[lot]);
    }
    return out;
}

SettlementBuildService::DoorApproach SettlementBuildService::doorApproach(
    const glm::ivec3& marker, const glm::ivec4& foot, const std::function<bool(int, int)>& seats) {
    DoorApproach d;
    const int fx = foot.x, fz = foot.y, fw = foot.z, fdp = foot.w;
    int nx = 0, nz = 0;
    if (marker.x < fx)            nx = -1;
    else if (marker.x >= fx + fw) nx = +1;
    else if (marker.z < fz)       nz = -1;
    else                          nz = +1;
    const int wallX = nx < 0 ? fx : nx > 0 ? fx + fw - 1 : marker.x;
    const int wallZ = nz < 0 ? fz : nz > 0 ? fz + fdp - 1 : marker.z;
    d.normal = {nx, nz};
    d.wall = {wallX, wallZ};
    if (seats) {
        // The opening along the marker's wall whose wall cell AND inside cell both seat the
        // agent at the threshold (a window bay seats only the wall cell), nearest the marker.
        int best = INT_MAX;
        const int len = (nz != 0) ? fw : fdp;
        for (int k = 0; k < len; ++k) {
            const int cx = (nz != 0) ? fx + k : wallX;
            const int cz = (nz != 0) ? wallZ : fz + k;
            if (!seats(cx, cz) || !seats(cx - nx, cz - nz)) continue;
            const int dist = (nz != 0) ? std::abs(cx - marker.x) : std::abs(cz - marker.z);
            if (dist < best) { best = dist; d.wall = {cx, cz}; d.found = true; }
        }
    }
    const int wx = d.wall.x, wz = d.wall.y;
    d.outside = {wx + nx, wz + nz};
    d.inside = {wx - nx, wz - nz};
    return d;
}

SettlementBuildService::DoorApproach SettlementBuildService::doorApproachAt(const glm::ivec2& doorWall, const glm::ivec2& normal) {
    DoorApproach d;
    d.wall = doorWall; d.normal = normal; d.found = true;
    d.outside = {doorWall.x + normal.x, doorWall.y + normal.y};
    d.inside = {doorWall.x - normal.x, doorWall.y - normal.y};
    return d;
}


} // namespace Core
} // namespace Phyxel
