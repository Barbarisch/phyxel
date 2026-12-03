#pragma once

// ============================================================================
// StructureRealizer — the in-engine, ground-up shell builder for Structure
// Generation v2 (docs/structure-generation/StructureGenerationV2.md). P1: single-story shell on FLAT
// ground (passes 0-5: substructure -> floor -> walls -> ceiling -> roof, plus
// carved openings). Terrain adaptation (stepped footings, excavation) is P2.
//
// It paints into a MicroCanvas so walls/floors/roof are SUBCUBE-thick (the v2
// anti-Minecraft rule): NO full-cube 1 m walls. Thicknesses + materials come
// from the StyleProfile; geometry from the BuildingProgram. The result also
// carries an AssemblyPlan (the derived anatomy) for the geometry gates.
//
// Output is in a LOCAL frame: y=0 at the bottom of the foundation; world
// placement/offset happens at spawn time (P1b).
// ============================================================================

#include <string>
#include <vector>

#include "core/BuildingProgram.h"
#include "core/StyleProfile.h"
#include "core/AssemblyPlan.h"
#include "core/MicroCanvas.h"
#include "core/StructureGrid.h"
#include "core/StructureGenerator.h"   // StructureResult / VoxelPlacement (engine placement path)

namespace Phyxel {
namespace Core {

class StructureRealizer {
public:
    struct ShellResult {
        MicroCanvas  canvas;            ///< the painted shell (local coords)
        AssemblyPlan plan;             ///< derived anatomy (for gates/inspection)
        int  floorTopMicro = 0;        ///< micro Y of the walkable finish-floor surface (story 0)
        std::vector<int> floorTopByStory;  ///< micro Y of EACH story's walkable surface (per-story)
        int  crawlHeightCubes = 0;     ///< foundation/crawlspace height below the floor
        int  roofApexMicro = 0;        ///< the RIDGE (local micro), measured before the chimneys
                                       ///< were painted — a stack clears the ridge, so reading the
                                       ///< apex back off the finished canvas would measure the cap
        bool ok = false;
        std::string error;
    };

    /// Realize the shell from `program` using `style`. P1: flat ground. `grid` = the canvas's cells per
    /// metre: legacy 1/9 m (default; byte-identical to before the grid existed) or the 1/8 m foundation
    /// grid (docs/VoxelFoundationPlan.md §7a.3). Every micro value in the result is in that grid's cells.
    static ShellResult realizeShell(const BuildingProgram& program, const StyleProfile& style,
                                    const StructureGrid& grid = StructureGrid::legacy());

    /// Convert a realized shell's MicroCanvas into engine VoxelPlacements offset to
    /// `worldOrigin` (the canvas's local y=0 maps to worldOrigin.y), for placement via
    /// StructureGenerator::place / VoxelModificationSystem.
    static StructureResult toStructureResult(const ShellResult& shell, const glm::ivec3& worldOrigin);

    /// Derive the building's schedule-target location marker (playable-town): one
    /// LocationMarker per building, typed from `typology` (tavern->Tavern, shop/smith->
    /// Work, dwelling->Home, else Custom), anchored just OUTSIDE the ground-story
    /// exterior door — an outdoor cell the 2.5D NavGrid can reach (interior columns
    /// read as roof there). Falls back to the footprint centre at floor level when the
    /// plan has no perimeter door. Pure (no engine deps) — unit-testable.
    static std::vector<LocationMarker> deriveLocations(const BuildingProgram& program,
                                                       const std::string& typology,
                                                       const AssemblyPlan& plan,
                                                       const glm::ivec3& worldOrigin,
                                                       int floorTopMicro);

    /// Micro thickness (cells) for a thickness given in cubes, CLAMPED to [1,9] (min 1 cell, max one
    /// full cube). The furniture pass uses this same converter for its wall-inset so the inset matches
    /// the realized wall band exactly (a raw >9-micro value would over-inset furniture off a clamped
    /// 1-cube wall).
    static int thicknessMicro(double cubes);

    /// M5b-1a (2026-11-13): the ground story's THRESHOLD above the pad's top cube, in micro - what realize() builds:
    /// the building's origin stands one cube above the pad (9), plus the crawlspace (9 a cube; "basement" 3 cubes),
    /// plus the style's floor thickness (thicknessMicro: 3 for 0.333, 5 for 0.5). A pure function of the style and
    /// the substructure, so a caller that must MEET the threshold (the settlement seat, the map's pad level) never
    /// measures it from a building already built. Pinned against realize() by StructureRealizerTest.
    static int thresholdAbovePadMicro(const StyleProfile& style, const std::string& substructure);

    /// Rehearsal merge (the first village: three thresholds stood 1 ninth under the map's): the same statement for
    /// the grid the shell will be REALIZED on. `grid` = legacy: the function above. `grid` = foundation (the canvas
    /// sink's 1/8 m shell): the shell's own floor top on that grid - one cube over the pad, the crawlspace, and
    /// floorThicknessCells (a 0.5 floor is 4 eighths, not 5 ninths) - stated as the micro level its readers find
    /// (VoxFound::microLevelOverVoxelLevel, the rule the sink's "floor_top_micro" is reported by). Still micro
    /// (1/9 m) above the pad cube's base; pinned against realizeShell on both grids by StructureRealizerTest.
    static int thresholdAbovePadMicro(const StyleProfile& style, const std::string& substructure, const StructureGrid& grid);

    /// The ground floor's thickness in `grid`'s cells, as realizeShell builds it (nearest cell count to the style's
    /// "floor" thickness, clamped to [1, one metre]). The ONE derivation: realizeShell and thresholdAbovePadMicro.
    static int floorThicknessCells(const StyleProfile& style, const StructureGrid& grid);
};

} // namespace Core
} // namespace Phyxel
