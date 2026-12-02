#pragma once

// ============================================================================
// src-local internals shared between StructureBuildService.cpp (placement tail)
// and StructureForge.cpp (the staged v2 build orchestrator). NOT a public
// engine include — both consumers live in engine/src/core.
// ============================================================================

#include <chrono>
#include <climits>
#include <string>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "core/StructureBuildService.h"
#include "core/StructureGenerator.h"   // LocationMarker
#include "core/VoxelTemplate.h"

namespace Phyxel {
namespace Core {
struct StructureResult;

namespace detail {

// [no-frozen-engine] phase timing — MEASURE before optimizing: the city L4 froze the main
// loop ~25 min across 28 synchronous builds; these numbers decide what gets regionalized,
// bulk-pathed, or sliced. lap() returns ms since the last lap and restarts the clock.
struct PhaseClock {
    std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
    long long lap() {
        const auto now = std::chrono::steady_clock::now();
        const auto ms =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - t).count();
        t = now;
        return ms;
    }
};

struct PlaceOutcome {
    nlohmann::json response;
    std::string objectId;
    glm::ivec3 smin{INT_MAX, INT_MAX, INT_MAX}, smax{INT_MIN, INT_MIN, INT_MIN};
    int posX = 0, posY = 0, posZ = 0;
    bool ok = false;
    long long msPlace = 0, msGrass = 0, msNav = 0;   // phase timings (perf triage)
};

// Shared placement tail: undo snapshot (optional), place, honest-zero check,
// location + placed-object registration (+ assembly_plan metadata), grass
// clearing under the footprint, navgrid rebuild. Defined in StructureBuildService.cpp.
PlaceOutcome placeAndRegisterImpl(const StructureResult& structure, const nlohmann::json& params,
                                  const StructureBuildService::Deps& deps,
                                  const nlohmann::json& planMeta, bool doSnapshot);

// The residency refusal (M0, WorldForgeV2Plan section 5): in a STREAMING world, a structure voxel whose chunk is not
// resident, not saved, and where the generator would put terrain under the structure's columns. Returns the refusal
// ({"success": false, "error": "placement into un-generated terrain: ...", "ungenerated_chunks", "placed": 0}) or a
// null json when every target chunk is a legitimate target. READ-ONLY. Asked twice: by the place stage BEFORE its
// first write (rehearsal, defect 3 - the check used to run only here in the tail, after the pad had been cut and
// refilled and the shell's cells cleared), and by the tail itself (other callers). Defined in StructureBuildService.cpp.
nlohmann::json ungeneratedTargetRefusal(ChunkManager* chunkManager, const StructureResult& structure);

// The same question asked of SEVERAL writes at once (the 32nd audit, gap 3: the place stage asked it of the shell's
// cells only, and then cleared trees, cut and filled the pad and dug the substructure). Each write is named and given
// as the world cubes it writes or may write; each is judged over its OWN extent (the generator is asked under that
// write's columns). The refusal is ungeneratedTargetRefusal's, with "writes": the names of the writes that reach an
// un-generated chunk. READ-ONLY. Defined in StructureBuildService.cpp.
struct WriteExtent {
    const char* name = "";
    const std::vector<glm::ivec3>* cells = nullptr;
};
nlohmann::json ungeneratedWritesRefusal(ChunkManager* chunkManager, const std::vector<WriteExtent>& writes);

// A structure's location markers (its front door among them): snapped to standable ground
// (StructureBuildService::snapToStandable over chunkManager->hasVoxelAt, never into the XZ box
// [bboxMin, bboxMax] - WORLD CUBES), registered in `registry` when one is given, and reported as the
// response's "locations" array (each {id, name, position, radius, type} and, for a door marker,
// "door": {x, z, nx, nz} in WORLD CUBES). ONE derivation for the placement tail (placeAndRegisterImpl)
// and the canvas-sink path (StructureForge::run) - the settlement's walkability gate reads every
// building's front door from this list. `registered` = the count the registry took (0 without one).
// Without a chunkManager the positions are reported un-snapped. Defined in StructureBuildService.cpp.
nlohmann::json snapRegisterAndReportLocations(std::vector<LocationMarker> locations,
                                              ChunkManager* chunkManager, LocationRegistry* registry,
                                              const glm::ivec3& bboxMin, const glm::ivec3& bboxMax,
                                              const std::string& typeName, int& registered);

// Template .metrics.json sidecar (footprints, hearth heights). Parse failures are
// treated as "no sidecar" — better to allow than to wrongly block.
// Defined in StructureBuildService.cpp.
nlohmann::json loadAssetMetricsSidecar(const std::string& templateName);

// MEASURED template extent in world units, across every voxel tier (fine grid,
// microcubes, subcubes, cubes). Callers that need a real asset's size must read
// it from the asset — assuming dimensions is how a 2 m sign board ends up
// planned as a 0.78 m one. False when the template has no geometry.
// Defined in StructureBuildService.cpp.
bool templateSizeUnits(const VoxelTemplate& tmpl, glm::vec3& outDims);

} // namespace detail
} // namespace Core
} // namespace Phyxel
