#include "core/StructureBuildService.h"
#include "core/voxfound/WorldReads.h"   // rehearsal merge: residency on the switched world

#include <unordered_set>

#include <algorithm>
#include <array>
#include <chrono>
#include <climits>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <set>
#include <vector>

#include "StructureBuildDetail.h"

#include "core/BuildingProgram.h"
#include "core/BuildingProgramValidator.h"
#include "core/ChunkManager.h"
#include "core/WorldStorage.h"
#include "core/DamageSystem.h"
#include "core/FurnitureCatalog.h"
#include "core/FurniturePlacer.h"
#include "core/LocationRegistry.h"
#include "core/NPCManager.h"
#include "core/ObjectTemplateManager.h"
#include "core/ItemPropManager.h"
#include "core/PlacedObjectManager.h"
#include "core/RealizedStructureValidator.h"
#include "core/RoomLayout.h"
#include "core/RoomProgram.h"
#include "core/StructureForge.h"
#include "core/StructureGenerator.h"
#include "core/StructureRealizer.h"
#include "core/StyleProfile.h"
#include "utils/Logger.h"

namespace fs = std::filesystem;

namespace Phyxel {
namespace Core {
namespace detail {

// Template .metrics.json sidecar (footprints, hearth heights). Parse failures are
// treated as "no sidecar" — better to allow than to wrongly block.
nlohmann::json loadAssetMetricsSidecar(const std::string& templateName) {
    fs::path candidates[] = {
        fs::path("resources/templates") / (templateName + ".metrics.json"),
        fs::current_path() / "resources" / "templates" / (templateName + ".metrics.json"),
    };
    for (const auto& p : candidates) {
        if (!fs::exists(p)) continue;
        try {
            std::ifstream in(p);
            return nlohmann::json::parse(in);
        } catch (...) {
            return nullptr;
        }
    }
    return nullptr;
}

// MEASURED template extent in world units. One cube = 1 u; a subcube is 1/3, a
// microcube 1/9, a fine cell 1/fineGridResolution. Mixing tiers in one template
// is rejected at parse, but this walks them all so it works for any asset.
bool templateSizeUnits(const VoxelTemplate& tmpl, glm::vec3& outDims) {
    glm::vec3 lo(std::numeric_limits<float>::max());
    glm::vec3 hi(std::numeric_limits<float>::lowest());
    bool any = false;
    auto add = [&](const glm::vec3& origin, float cell) {
        lo = glm::min(lo, origin);
        hi = glm::max(hi, origin + glm::vec3(cell));
        any = true;
    };
    if (tmpl.isFineGrid()) {
        const float cell = 1.0f / (float)tmpl.fineGridResolution;
        for (const auto& v : tmpl.fineVoxels) add(glm::vec3(v.pos) * cell, cell);
    }
    for (const auto& c : tmpl.cubes) add(glm::vec3(c.relativePos), 1.0f);
    for (const auto& s : tmpl.subcubes)
        add(glm::vec3(s.parentRelativePos) + glm::vec3(s.subcubePos) / 3.0f, 1.0f / 3.0f);
    for (const auto& m : tmpl.microcubes)
        add(glm::vec3(m.parentRelativePos) + glm::vec3(m.subcubePos) / 3.0f +
                glm::vec3(m.microcubePos) / 9.0f, 1.0f / 9.0f);
    if (!any) return false;
    outDims = hi - lo;
    return true;
}

nlohmann::json snapRegisterAndReportLocations(std::vector<LocationMarker> locations,
                                              ChunkManager* chunkManager, LocationRegistry* locationRegistry,
                                              const glm::ivec3& bboxMin, const glm::ivec3& bboxMax,
                                              const std::string& typeName, int& locationsRegistered) {
    nlohmann::json locationsJson = nlohmann::json::array();
    locationsRegistered = 0;
    int locationsUnsnapped = 0;
    // Snap each anchor to a standable cell BEFORE registering: derived anchors
    // can land in dead columns (eave overhang, fence line) where the NavGraph
    // cannot resolve a goal node and every scheduled NPC gets no_route.
    if (chunkManager) {
        auto solidAt = [&](const glm::ivec3& p) {
            return chunkManager->hasVoxelAt(p);
        };
        // Never snap INTO the structure's own XZ footprint: interior floor is
        // standable but the NavGraph can't route exterior->interior yet, so an
        // indoor anchor is a dead schedule target (measured: 12x no_route).
        auto insideBuilding = [&](const glm::ivec3& p) {
            return p.x >= bboxMin.x && p.x <= bboxMax.x &&
                   p.z >= bboxMin.z && p.z <= bboxMax.z;
        };
        for (auto& loc : locations) {
            bool snapFound = true;
            const glm::ivec3 cell(static_cast<int>(std::floor(loc.position.x)),
                                  static_cast<int>(std::floor(loc.position.y)),
                                  static_cast<int>(std::floor(loc.position.z)));
            const glm::ivec3 snapped = StructureBuildService::snapToStandable(
                solidAt, cell, 5, insideBuilding, loc.hasDoor ? loc.doorNormal : glm::ivec2(0, 0),
                /*maxUp=*/loc.hasDoor ? 1 : 3,   // a door's marker never climbs onto the eave over it (snapToStandable's note)
                &snapFound);
            if (!snapFound) {   // (the 37th audit) the fall-through is said, and counted by the caller
                ++locationsUnsnapped;
                LOG_WARN_FMT("StructureBuild", "location '" << loc.name << "' at cube (" << cell.x << "," << cell.y << "," << cell.z
                             << ") found NO standable cell within reach - registered where the forge put it, un-snapped");
            }
            loc.position = glm::vec3(snapped.x + 0.5f, static_cast<float>(snapped.y),
                                     snapped.z + 0.5f);
        }
    }
    for (auto& loc : locations) {
        if (loc.id.empty()) {
            loc.id = typeName + "_" + std::to_string(static_cast<int>(loc.position.x)) +
                     "_" + std::to_string(static_cast<int>(loc.position.z));
        }
        if (locationRegistry) {
            Location regLoc;
            regLoc.id = loc.id;
            regLoc.name = loc.name;
            regLoc.position = loc.position;
            regLoc.radius = loc.radius;
            regLoc.type = loc.type;
            locationRegistry->addLocation(regLoc);
            ++locationsRegistered;
        }
        nlohmann::json lj = {
            {"id", loc.id}, {"name", loc.name},
            {"position", {{"x", loc.position.x}, {"y", loc.position.y}, {"z", loc.position.z}}},
            {"radius", loc.radius}, {"type", Location::typeToString(loc.type)}
        };
        // M5b-1: the door the marker was anchored at (the marker above is SNAPPED and may have moved)
        if (loc.hasDoor)
            lj["door"] = {{"x", loc.doorWall.x}, {"z", loc.doorWall.y}, {"nx", loc.doorNormal.x}, {"nz", loc.doorNormal.y}};
        locationsJson.push_back(lj);
    }
    if (locationsUnsnapped > 0)
        LOG_WARN_FMT("StructureBuild", locationsUnsnapped << " of " << locations.size() << " location(s) of '" << typeName << "' registered UN-SNAPPED (no standable cell)");
    return locationsJson;
}

// Shared placement tail: undo snapshot (optional), place, honest-zero check,
// location + placed-object registration (+ assembly_plan metadata), grass
// clearing under the footprint, navgrid rebuild. (PhaseClock/PlaceOutcome live
// in StructureBuildDetail.h, shared with StructureForge.cpp.)
nlohmann::json ungeneratedWritesRefusal(ChunkManager* chunkManager, const std::vector<WriteExtent>& writes) {
    if (!chunkManager || !chunkManager->isStreamingGenerationEnabled()) return nullptr;
    WorldGenerator* gen = chunkManager->getStreamingGenerator();
    WorldStorage* ws = chunkManager->getWorldStorage();
    std::unordered_set<glm::ivec3, ChunkCoordHash> refused;
    nlohmann::json ungenerated = nlohmann::json::array(), names = nlohmann::json::array();
    for (const WriteExtent& w : writes) {
        if (!w.cells || w.cells->empty()) continue;
        glm::ivec3 smin(INT_MAX), smax(INT_MIN);
        std::unordered_set<glm::ivec3, ChunkCoordHash> targets;
        for (const glm::ivec3& p : *w.cells) {
            smin = glm::min(smin, p);
            smax = glm::max(smax, p);
            targets.insert(Utils::CoordinateUtils::worldToChunkCoord(p));
        }
        bool reaches = false;
        for (const auto& cc : targets) {
            // PORTED (voxfound): resident = the switched world's store has the chunk (WorldReads::hasChunk)
            if (const VoxFound::WorldReads* reads = chunkManager->voxFoundReads(); reads && reads->hasChunk(cc)) continue;
            if (ws && ws->chunkExists(cc)) continue;               // saved: ensureChunkAt LOADS it
            bool terrain = (gen == nullptr);                       // no generator: cannot prove air
            if (gen) {
                const glm::ivec3 o = cc * 32;
                for (int x = std::max(o.x, smin.x); x <= std::min(o.x + 31, smax.x) && !terrain; ++x)
                    for (int z = std::max(o.z, smin.z); z <= std::min(o.z + 31, smax.z) && !terrain; ++z)
                        if (gen->sampleSurface(x, z).surfaceY >= o.y) terrain = true;
            }
            if (!terrain) continue;
            reaches = true;
            if (refused.insert(cc).second) ungenerated.push_back({{"cx", cc.x}, {"cy", cc.y}, {"cz", cc.z}});
        }
        if (reaches) names.push_back(w.name);
    }
    if (ungenerated.empty()) return nullptr;
    LOG_WARN_FMT("StructureBuild", "REFUSING placement: " << ungenerated.size()
                 << " target chunk(s) are un-generated terrain (would materialize empty); writes reaching them: " << names.dump());
    return {{"success", false},
            {"error", "placement into un-generated terrain: " +
                      std::to_string(ungenerated.size()) +
                      " target chunk(s) are not resident, not saved, and the generator "
                      "would put terrain there - stream the site in first"},
            {"ungenerated_chunks", ungenerated}, {"writes", names}, {"placed", 0}};
}

nlohmann::json ungeneratedTargetRefusal(ChunkManager* chunkManager, const StructureResult& structure) {
    std::vector<glm::ivec3> cells;
    cells.reserve(structure.voxels.size());
    for (const auto& v : structure.voxels) cells.push_back(v.position);
    return ungeneratedWritesRefusal(chunkManager, {{"shell", &cells}});
}

PlaceOutcome placeAndRegisterImpl(const StructureResult& structure, const nlohmann::json& params,
                                  const StructureBuildService::Deps& deps,
                                  const nlohmann::json& planMeta, bool doSnapshot) {
    PlaceOutcome out;
    auto* chunkManager = deps.chunkManager;
    auto* placedObjectManager = deps.placedObjects;
    auto* locationRegistry = deps.locations;

    for (const auto& v : structure.voxels) {
        out.smin = glm::min(out.smin, v.position);
        out.smax = glm::max(out.smax, v.position);
    }
    if (doSnapshot && deps.pushUndo)
        deps.pushUndo(out.smin, out.smax,
                      "build_structure:" + params.value("type", std::string("unknown")));

    // M0 (WorldForgeV2Plan §5 M0): never materialize an EMPTY chunk over UN-GENERATED
    // terrain. place() calls ensureChunkAt, which creates an empty chunk for a target that
    // is neither resident nor saved; in a STREAMING world the streamer then treats that
    // chunk as existing and never generates its terrain - a hill with a building in a void
    // (the "structures on thin air" family). The grounding gate covers the footprint's own
    // chunk; this covers every chunk a wall or roof reaches. A chunk the generator would
    // leave as pure air under the structure's columns is a legitimate target.
    if (nlohmann::json refusal = ungeneratedTargetRefusal(chunkManager, structure); !refusal.is_null()) {
        out.response = std::move(refusal);
        return out;
    }

    PhaseClock pc;
    auto placement = StructureGenerator::place(chunkManager, structure);
    out.msPlace = pc.lap();

    // M0: a PARTIAL placement is a failure too (failed > 0 = a target chunk could not be
    // materialized); before this only 0 placed refused and a half-building shipped as success.
    if (placement.placed == 0 || placement.failed > 0) {
        // Honest failure: nothing landed. Do NOT register a wall-less "ghost"
        // (bbox + furniture with no voxels) or report success.
        out.response = {{"success", false},
                        {"error", "structure placement failed - " + std::to_string(placement.placed) +
                                  " of " + std::to_string(structure.voxels.size()) + " voxels placed, " +
                                  std::to_string(placement.failed) + " failed (target chunk not materialized)"},
                        {"placed", placement.placed}, {"failed", placement.failed},
                        {"voxels_generated", structure.voxels.size()}};
        LOG_WARN_FMT("StructureBuild", "placement failed (" << placement.placed << "/" << structure.voxels.size()
                     << " placed, " << placement.failed << " failed) - not registering");
        return out;
    }

    // The structure's locations (its front door among them), snapped and REPORTED whether or not a
    // LocationRegistry is wired - the settlement's walkability gate reads every building's front door
    // from this list (M5a-1, chain 74: a headless build without a registry recorded no door, and the
    // gate passed on 0 routes over 0 doors). Registration in the registry stays optional.
    // (the derivation is detail::snapRegisterAndReportLocations, shared with the canvas-sink path)
    int locationsRegistered = 0;   // the ones a registry took (0 without one) - "locations_registered"
    const nlohmann::json locationsJson = snapRegisterAndReportLocations(
        placement.locations, chunkManager, locationRegistry, out.smin, out.smax,
        params.value("type", std::string("structure")), locationsRegistered);

    out.response = {{"success", true}, {"placed", placement.placed},
                    {"failed", placement.failed}, {"voxels_generated", structure.voxels.size()},
                    {"locations", locationsJson}, {"locations_registered", locationsRegistered}};

    // Register with PlacedObjectManager for tracking
    if (placedObjectManager) {
        out.posX = params.contains("position") ? params["position"].value("x", out.smin.x) : out.smin.x;
        out.posY = params.contains("position") ? params["position"].value("y", out.smin.y) : out.smin.y;
        out.posZ = params.contains("position") ? params["position"].value("z", out.smin.z) : out.smin.z;
        std::string parentId = params.value("parent_id", std::string());
        out.objectId = placedObjectManager->registerStructure(
            params.value("type", std::string("structure")),
            glm::ivec3(out.posX, out.posY, out.posZ), 0, out.smin, out.smax, parentId);
        out.response["object_id"] = out.objectId;
        if (const auto* structObj = placedObjectManager->get(out.objectId))
            out.response["object_uuid"] = structObj->uuid;  // stable id for later query/move/remove
        if (!out.objectId.empty() && !planMeta.is_null())
            placedObjectManager->setMetadata(out.objectId, "assembly_plan", planMeta);
        // NOT persisted here: records save WITH the chunks (save_world / scene save),
        // never eagerly — an eagerly-saved record whose voxels were never saved is a
        // GHOST on the next load (bbox + metadata pointing at empty terrain).

        // Clear grass under the whole footprint (V10 grass_under_house). prepare_pad
        // works on the program footprint and can miss perimeter/wall columns; sweep
        // the structure's ACTUAL bbox for terrain grass just below the floor and turn
        // it to Dirt so no grass blades emit under the building.
        if (!out.objectId.empty() && chunkManager) {
            pc.lap();
            // D4 finding: the grass test read today's Chunk Cubes (none exist on the switched world), so this sweep
            // never converted anything there; it went with the Chunk store.
            out.msGrass = pc.lap();
        }
    }

    // NOTE: yard grading (V3 yard_not_flat) is intentionally NOT done here — correct
    // yard grading is SETTLEMENT-level terracing (see build_settlement), a per-building
    // flatten creates a cliff at the ring boundary (regressed fence_along_cliff 0->17).

    // Rebuild NavGrid for the affected region
    pc.lap();
    if (deps.npcs) deps.npcs->onRegionChanged(out.smin, out.smax);
    out.msNav = pc.lap();

    out.ok = true;
    return out;
}

} // namespace detail

using detail::PhaseClock;
using detail::PlaceOutcome;
using detail::placeAndRegisterImpl;
using detail::loadAssetMetricsSidecar;

nlohmann::json StructureBuildService::placeAndRegister(const StructureResult& structure,
                                                       const nlohmann::json& params,
                                                       const Deps& deps,
                                                       const nlohmann::json& planMeta) {
    if (!deps.chunkManager) return {{"error", "ChunkManager not available"}};
    if (structure.voxels.empty())
        return {{"error", "Failed to generate structure (unknown type or invalid params)"}};
    return placeAndRegisterImpl(structure, params, deps, planMeta, /*doSnapshot=*/true).response;
}

glm::ivec3 StructureBuildService::snapToStandable(
    const std::function<bool(const glm::ivec3&)>& solidAt,
    const glm::ivec3& cell, int radius,
    const std::function<bool(const glm::ivec3&)>& avoid, const glm::ivec2& preferDir, int maxUp, bool* found) {
    if (found) *found = true;
    // Standable = solid floor underfoot + 2 cells of clear air (feet + head).
    auto standable = [&](const glm::ivec3& p) {
        return solidAt(glm::ivec3(p.x, p.y - 1, p.z)) &&
               !solidAt(p) && !solidAt(glm::ivec3(p.x, p.y + 1, p.z));
    };
    // The anchor itself, then its OWN column one cube up or down (M5b-1, chain 93: a way graded a
    // cube above the pad raised the ground in front of the door by one cube; the same-level-first
    // search below walked five cubes sideways round the corner of the house, and every consumer
    // that inferred the door's wall from the marker's side read a windowless wall). The ground a
    // cube up or down in the same column IS the open ground in front of the door.
    for (int dy : {0, 1, -1})
        if (dy <= maxUp && !(avoid && avoid(glm::ivec3(cell.x, cell.y + dy, cell.z))) && standable(glm::ivec3(cell.x, cell.y + dy, cell.z)))
            return glm::ivec3(cell.x, cell.y + dy, cell.z);
    // M5b-1 chain 98: an anchor whose meaning points along a direction (a front-door marker: the door's outward
    // normal) stays ON THAT LINE - its own column two cubes up or down (a way filled two cubes above the pad), then
    // the next cells outward, each at the nearest level first - before the search turns a corner (the marker of a
    // village croft went five cubes round the house into the fenced side gap).
    if (preferDir.x != 0 || preferDir.y != 0) {
        static constexpr int kDyDir[] = {0, 1, -1, 2, -2, 3, -3};
        for (int k = 0; k <= 4; ++k)
            for (int dy : kDyDir) {
                if (k == 0 && std::abs(dy) < 2) continue;   // the own column at |dy| <= 1 was tried above
                if (dy > maxUp) continue;                   // never onto what caps the column (an eave, a porch)
                const glm::ivec3 p(cell.x + preferDir.x * k, cell.y + dy, cell.z + preferDir.y * k);
                if (avoid && avoid(p)) continue;
                if (standable(p)) return p;
            }
    }
    // Then same-level across the whole radius, then |dy| outward: a lateral step to
    // open ground must beat climbing onto whatever capped the column (an eave/roof at
    // dy=+3 is "standable" but unreachable — the exact dead-anchor case).
    static constexpr int kDy[] = {0, 1, -1, 2, -2, 3, -3};
    for (int dy : kDy) {
        if (dy > maxUp) continue;
        for (int r = 0; r <= radius; ++r) {
            for (int dx = -r; dx <= r; ++dx) {
                for (int dz = -r; dz <= r; ++dz) {
                    if (std::max(std::abs(dx), std::abs(dz)) != r) continue;   // ring shell only
                    const glm::ivec3 p(cell.x + dx, cell.y + dy, cell.z + dz);
                    if (avoid && avoid(p)) continue;
                    if (standable(p)) return p;
                }
            }
        }
    }
    if (found) *found = false;
    return cell;   // nothing standable in range — leave unchanged (honest no-op)
}

nlohmann::json StructureBuildService::aliasLegacyParams(const nlohmann::json& params) {
    const std::string type = params.value("type", std::string());
    if (type != "house" && type != "tavern") return nullptr;

    nlohmann::json v2 = nlohmann::json::object();
    v2["schema"] = "v2";
    v2["type"] = type;
    if (params.contains("position")) v2["position"] = params["position"];
    if (params.contains("parent_id")) v2["parent_id"] = params["parent_id"];
    if (params.contains("seed")) v2["seed"] = params["seed"];

    const int w = std::max(4, params.value("width",  type == "tavern" ? 8 : 7));
    const int d = std::max(4, params.value("depth",  type == "tavern" ? 7 : 6));
    v2["footprint"] = nlohmann::json::array({w, d});
    v2["function"] = (type == "tavern") ? "tavern" : "house";
    // Typology: taverns have a grounded room program; houses pick by scale (a small
    // request is a croft, a large one a hall house). Caller may override.
    v2["typology"] = params.value("typology",
        type == "tavern" ? std::string("tavern")
                         : (std::max(w, d) >= 9 ? std::string("hall_house") : std::string("croft")));
    v2["style"] = params.value("style", std::string("timber_cottage"));
    v2["substructure"] = params.value("substructure", std::string("crawlspace"));

    // v1 "stories" was an int; v2 wants an array of story objects.
    nlohmann::json stories = nlohmann::json::array();
    const int nStories = std::max(1, params.contains("stories") && params["stories"].is_number_integer()
                                         ? params["stories"].get<int>() : 1);
    for (int i = 0; i < nStories; ++i) stories.push_back({{"height", 3}});
    v2["stories"] = stories;
    return v2;
}

nlohmann::json StructureBuildService::buildV2(const nlohmann::json& params, const Deps& deps) {
    // M1 restage: the full staged pipeline lives in StructureForge (same wire
    // format, same Deps; response additionally carries "gates").
    return StructureForge::run(params, deps);
}

nlohmann::json StructureBuildService::lightRecord(const glm::vec3& pos, const glm::vec3& color,
                                                 float intensity, float radius,
                                                 const std::string& type, int lightId) {
    return {{"type", type},
            {"id", lightId},
            {"p", nlohmann::json::array({pos.x, pos.y, pos.z})},
            {"c", nlohmann::json::array({color.r, color.g, color.b})},
            {"i", intensity},
            {"r", radius}};
}

std::vector<int> StructureBuildService::recordedLightIds(const PlacedObject& obj) {
    std::vector<int> ids;
    const auto it = obj.metadata.find(kLightsKey);
    if (it == obj.metadata.end() || !it->is_array()) return ids;
    for (const auto& rec : *it)
        if (rec.is_object() && rec.contains("id") && rec["id"].is_number_integer() &&
            rec["id"].get<int>() >= 0)
            ids.push_back(rec["id"].get<int>());
    return ids;
}

StructureBuildService::LightRestore StructureBuildService::restoreLights(
    PlacedObjectManager& placed,
    const std::function<int(const glm::vec3&, const glm::vec3&, float, float)>& addPointLight) {
    LightRestore out;
    if (!addPointLight) return out;
    const auto vec3At = [](const nlohmann::json& rec, const char* key, glm::vec3& v) {
        if (!rec.contains(key) || !rec[key].is_array() || rec[key].size() != 3) return false;
        for (int k = 0; k < 3; ++k) {
            if (!rec[key][k].is_number()) return false;
            v[k] = rec[key][k].get<float>();
            if (!std::isfinite(v[k])) return false;
        }
        return true;
    };
    // Collected first, written after: setMetadata takes the registry lock and must not run
    // while iterating getAllObjects().
    std::vector<std::pair<std::string, nlohmann::json>> rewritten;
    for (const auto& [id, obj] : placed.getAllObjects()) {
        const auto it = obj.metadata.find(kLightsKey);
        if (it == obj.metadata.end() || !it->is_array()) continue;
        nlohmann::json recs = *it;
        for (auto& rec : recs) {
            glm::vec3 p(0.0f), c(0.0f);
            if (rec.is_object()) rec["id"] = -1;   // stale ids from the saving session never survive
            if (!rec.is_object() || !vec3At(rec, "p", p) || !vec3At(rec, "c", c) ||
                !rec.contains("i") || !rec["i"].is_number() ||
                !rec.contains("r") || !rec["r"].is_number()) {
                ++out.malformed;
                continue;
            }
            const float intensity = rec["i"].get<float>();
            const float radius = rec["r"].get<float>();
            if (!std::isfinite(intensity) || !std::isfinite(radius) || radius <= 0.0f) {
                ++out.malformed;
                continue;
            }
            const int lightId = addPointLight(p, c, intensity, radius);
            rec["id"] = lightId;
            if (lightId < 0) ++out.refused;
            else ++out.restored;
        }
        rewritten.emplace_back(id, std::move(recs));
    }
    for (auto& [id, recs] : rewritten) placed.setMetadata(id, kLightsKey, recs);
    return out;
}

} // namespace Core
} // namespace Phyxel
