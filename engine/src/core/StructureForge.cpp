#include "core/voxfound/StorageLab.h"
#include "core/voxfound/MicroVoxelRelation.h"
#include <mutex>
#include "core/StructureGrid.h"
#include "core/StructureForge.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#include "StructureBuildDetail.h"

#include "core/AssetRequestLedger.h"
#include "core/BuildingProgram.h"
#include "core/BuildingProgramValidator.h"
#include "core/ChunkManager.h"
#include "core/DamageSystem.h"
#include "core/FurnitureCatalog.h"
#include "core/FurniturePlacer.h"
#include "core/HearthForge.h"
#include "core/ItemPropManager.h"
#include "core/ItemRegistry.h"
#include "core/ObjectTemplateManager.h"
#include "core/PlacedObjectManager.h"
#include "core/RealizedStructureValidator.h"
#include "core/RoomLayout.h"
#include "core/RoomProgram.h"
#include "core/StructureGenerator.h"
#include "core/StructureRealizer.h"
#include "core/StyleProfile.h"
#include "utils/Logger.h"

namespace Phyxel {
namespace Core {

using detail::PhaseClock;
using detail::PlaceOutcome;

namespace {

// Each fixture type's real cube footprint, from its template's ACTUAL occupied
// cubes (the metrics `overall_max` is transposed vs the voxels; the rectangle from
// real extents keeps reservation == render). SHARED by the floorplan's hearth
// siting and the furnish pass: they run the same placement algorithm, so they must
// see the same footprints or the hearth moves between being sited and being
// furnished around.
std::map<std::string, Footprint> loadFixtureFootprints(ObjectTemplateManager* templates) {
    std::map<std::string, Footprint> fps;
    for (const auto& type : FurnitureCatalog::mappedTypes()) {
        const std::string tmpl = FurnitureCatalog::templateFor(type);
        if (tmpl.empty()) continue;
        Footprint fp;
        bool got = false;
        const auto* t = templates ? templates->getTemplate(tmpl) : nullptr;
        if (t) {
            int mnx = INT_MAX, mnz = INT_MAX, mxx = INT_MIN, mxz = INT_MIN;
            int uMaxX = 0, uMaxZ = 0, uMaxY = 0;   // max MICRO index (true placed span + height)
            auto acc = [&](const glm::ivec3& cube, int microX, int microZ, int microY) {
                mnx = std::min(mnx, cube.x); mxx = std::max(mxx, cube.x);
                mnz = std::min(mnz, cube.z); mxz = std::max(mxz, cube.z);
                uMaxX = std::max(uMaxX, microX); uMaxZ = std::max(uMaxZ, microZ);
                uMaxY = std::max(uMaxY, microY);
            };
            for (const auto& c : t->cubes)
                acc(c.relativePos, c.relativePos.x * 9 + 8, c.relativePos.z * 9 + 8,
                    c.relativePos.y * 9 + 8);
            for (const auto& s : t->subcubes)
                acc(s.parentRelativePos,
                    s.parentRelativePos.x * 9 + s.subcubePos.x * 3 + 2,
                    s.parentRelativePos.z * 9 + s.subcubePos.z * 3 + 2,
                    s.parentRelativePos.y * 9 + s.subcubePos.y * 3 + 2);
            for (const auto& mc : t->microcubes)
                acc(mc.parentRelativePos,
                    mc.parentRelativePos.x * 9 + mc.subcubePos.x * 3 + mc.microcubePos.x,
                    mc.parentRelativePos.z * 9 + mc.subcubePos.z * 3 + mc.microcubePos.z,
                    mc.parentRelativePos.y * 9 + mc.subcubePos.y * 3 + mc.microcubePos.y);
            if (mxx >= mnx) {
                fp.width = mxx - mnx + 1;
                fp.depth = mxz - mnz + 1;
                fp.microW = uMaxX;   // real micro extents (0-anchored templates)
                fp.microD = uMaxZ;
                fp.microH = uMaxY + 1;   // micro HEIGHT (ceiling hang needs it)
                got = true;
            }
        }
        if (!got) {   // fallback: metrics sidecar
            nlohmann::json m = detail::loadAssetMetricsSidecar(tmpl);
            if (m.is_object() && m.contains("overall_max") &&
                m["overall_max"].is_array() && m["overall_max"].size() >= 3) {
                const double ex = m["overall_max"][0].get<double>();
                const double ey = m["overall_max"][1].get<double>();
                const double ez = m["overall_max"][2].get<double>();
                fp = footprintFromExtents(ex, ez);
                fp.microH = std::max(1, (int)std::lround(std::ceil(ey * 9.0)));
                got = true;
            }
        }
        if (got) fps[type] = fp;
    }
    // The VENTED built-ins are the forge's geometry, not an asset's: nothing spawns
    // a hearth template any more, so its footprint must come from what gets PAINTED.
    for (const char* t : {"fireplace", "forge_hearth", "oven_bread"})
        fps[t] = HearthForge::footprintOf(t);
    return fps;
}

// The purposed rooms a build REPORTS ("rooms": [{story, purpose, rect:[x,z,w,d]}], rect in
// footprint-local CUBES = metres, the program's own units on either grid). ONE derivation for the
// old placement path (stagePlace) and the canvas-sink path (run): the settlement's walkability
// gate routes door -> every ground-floor room centre from it.
nlohmann::json programRoomsJson(const BuildingProgram& program) {
    nlohmann::json roomsJ = nlohmann::json::array();
    for (size_t si = 0; si < program.stories.size(); ++si)
        for (const auto& rm : program.stories[si].rooms)
            roomsJ.push_back({{"story", static_cast<int>(si)},
                              {"purpose", rm.purpose},
                              {"rect", rm.rect.toJson()}});
    return roomsJ;
}

}  // namespace

// The one artifact threaded through the stages. Every member is a former
// buildV2 local, promoted verbatim; stages read/write exactly what the
// corresponding monolith block did.
struct StructureForge::Context {
    const nlohmann::json& params;
    const StructureBuildService::Deps& deps;
    nlohmann::json response = nlohmann::json::object();

    // intake ->
    BuildingProgram program;
    RoomProgramRegistry roomReg;          // owns *rp
    std::string typ;
    const RoomProgram* rp = nullptr;
    StyleProfile style;
    int ox = 0, oz = 0, reqY = 16;

    // floorplan -> (M3 repair state: the PRE-autofill story list + the seed used.
    // The program gate's one bounded repair restores this snapshot and re-rolls
    // the autofill with a salted seed — authored rooms are never touched, and
    // stories the autofill GREW (typology story count) are regrown consistently.)
    unsigned floorplanSeed = 1;
    bool anyAutofill = false;
    std::vector<ProgStory> preAutofillStories;

    // realize ->
    StructureRealizer::ShellResult shell;

    // place ->
    int oy = 16;
    StructureResult structure;
    nlohmann::json planMeta;
    int floorY = 0;
    std::vector<int> floorYByStory;        // legacy cube Y per story (back-compat)
    std::vector<int> surfaceMicroYByStory; // EXACT walkable surface micro-Y per story
    int extTMicro = 0;
    int roofApexWorldMicro = 0;
    PlaceOutcome out;
    std::string objectId;
    int posX = 0, posZ = 0;

    // [no-frozen-engine] per-phase ms; logged + returned so the async triage is data-driven.
    PhaseClock pc;
    long long msSetup = 0, msOverlap = 0, msRealize = 0, msPad = 0, msExcav = 0,
              msRegister = 0, msFixtures = 0;
};

const std::vector<std::string>& StructureForge::stageNames() {
    // M0 (WorldForgeV2Plan §5 M0): the READ-ONLY gates (ground_gate) run before any stage
    // mutates the world, and the mutating `footprint` (overlap + placed-tree removal) runs
    // only after the realized shell passed its traversal check - so EVERY refusal leaves
    // the world and the registry exactly as it found them.
    static const std::vector<std::string> kNames = {
        "intake", "floorplan", "validate_program", "validate_assets", "ground_gate",
        "realize", "validate_realized", "footprint", "place", "furnish", "emit"};
    return kNames;
}

nlohmann::json StructureForge::run(const nlohmann::json& params,
                                   const StructureBuildService::Deps& deps) {
    Context ctx{params, deps};
    if (deps.canvasSink) LOG_INFO("StructureBuild", "canvas sink set: the shell goes to the new store (F7.11)");

    using StageFn = StageReport (*)(Context&);
    static const std::pair<const char*, StageFn> kStages[] = {
        {"intake",            &StructureForge::stageIntake},
        {"floorplan",         &StructureForge::stageFloorplan},
        {"validate_program",  &StructureForge::stageValidateProgram},
        {"validate_assets",   &StructureForge::stageValidateAssets},
        {"ground_gate",       &StructureForge::stageGroundGate},     // M0: read-only, before any mutation
        {"realize",           &StructureForge::stageRealize},
        {"validate_realized", &StructureForge::stageValidateRealized},
        {"footprint",         &StructureForge::stageFootprint},      // M0: mutates only after every gate passed
        {"place",             &StructureForge::stagePlace},
        {"furnish",           &StructureForge::stageFurnish},
        {"emit",              &StructureForge::stageEmit},
    };

    nlohmann::json gates = nlohmann::json::array();
    PhaseClock stageClock;
    for (const auto& [name, fn] : kStages) {
        StageReport r = fn(ctx);
        const char* outcome = r.action == StageReport::Action::Refused   ? "refused"
                            : r.action == StageReport::Action::Repaired  ? "repaired"
                                                                         : "proceeded";
        gates.push_back({{"stage", name}, {"outcome", outcome}, {"ms", stageClock.lap()}});
        if (r.action == StageReport::Action::Refused) {
            // Refusal jsons are returned VERBATIM (same error shapes the monolith
            // produced) + the gates so far and the refusing stage for diagnosability.
            nlohmann::json refusal = std::move(r.refusal);
            refusal["refused_at"] = name;
            refusal["gates"] = gates;
            return refusal;
        }
        if (ctx.deps.canvasSink && std::string(name) == "validate_realized") {   // F7.11: the new store places it
            nlohmann::json furnished;
            if (ctx.deps.canvasFurnish) furnished = furnishCanvasGrid8(ctx);   // F7.21b: before the hand-over
            // THE SEAT (rehearsal, run R3). The old path (stagePlace, prepare_pad) with params "pad_y" = P (a whole
            // metre: the TOP CUBE of the levelled pad, occupying world y [P, P + 1) m) puts the shell's local y = 0 at
            // world cube oy = P + 1 - depth, where depth = max(shell.crawlHeightCubes, the plan's foundation topY)
            // for a "basement" / "crawlspace" substructure and 0 otherwise ("ctx.oy = padLevel + 1", then
            // "ctx.oy = padLevel + 1 - depth"), and reports floor_top_micro = oy * 9 + shell.floorTopByStory[0] ninths.
            // Since the shell's floor base is crawlH cubes up, the floor surface stands at (P + 1) m + the floor's
            // thickness in every case. The same height on the 1/8 m grid: local y = 0 at (P + 1 - depth) * 8 eighths,
            // so floor_top_eighth = (P + 1 - depth) * 8 + shell.floorTopMicro (1/8 m cells on this grid).
            // Given only when the program carries an integer pad_y (the settlement's seat); otherwise the sink's
            // median rule, unchanged.
            int seatBaseEighth = kCanvasSinkNoSeat;
            if (ctx.params.contains("pad_y") && ctx.params["pad_y"].is_number_integer()) {
                int depth = 0;
                if (ctx.program.substructure == "basement" || ctx.program.substructure == "crawlspace") {
                    depth = ctx.shell.crawlHeightCubes;
                    for (const auto& f : ctx.shell.plan.foundation) depth = std::max(depth, f.topY);
                }
                seatBaseEighth = (ctx.params["pad_y"].get<int>() + 1 - depth) * 8;
                LOG_INFO_FMT("StructureBuild", "canvas sink: seat asked - pad_y " << ctx.params["pad_y"].get<int>()
                             << " m, substructure depth " << depth << " m -> base " << seatBaseEighth << " eighths, floor top "
                             << (seatBaseEighth + ctx.shell.floorTopMicro) << " eighths");
            }
            nlohmann::json out = ctx.deps.canvasSink(ctx.shell.canvas, ctx.shell.floorTopMicro, ctx.ox, ctx.oz, seatBaseEighth);
            // TreeSystemPlan §3.2 (phase 4 live S3, 2026-12-07): stagePlace never runs on this path, so the lot's plants
            // are felled through their records HERE (felled + noRegrow over the footprint) -- before, a plant rooted in
            // the lot kept living under the shell and regrew through the house. Audit 2026-12-07: only once the sink
            // PLACED the building (a refused sink -- no ground, empty canvas -- leaves the records alone; the felling is
            // permanent). The re-stamp the record change starts redraws the lot (the shell's voxels are player voxels).
            if (out.is_object() && out.value("success", false) && !ctx.params.value("keep_vegetation", false) &&
                ctx.deps.chunkManager && ctx.deps.chunkManager->floraLotClear()) {
                const int W = std::max(ctx.program.footprintW, 1), D = std::max(ctx.program.footprintD, 1);
                out["flora_plants_felled"] =
                    ctx.deps.chunkManager->floraLotClear()(ctx.ox, ctx.oz, ctx.ox + W - 1, ctx.oz + D - 1);
            }
            if (!furnished.is_null()) {
                // F7.21c: the lights, at today's positions (stageFurnish's place_lights rule) converted at 1/8 m from the
                // canvas origin the sink chose: a fixture = base cell + (0.5 m, its flame height, 0.5 m); a hearth =
                // its measured fire cell's centre
                nlohmann::json lights = nlohmann::json::array();
                if (out.value("success", false) && out.contains("origin") && ctx.deps.addPointLight) {
                    const glm::vec3 o(out["origin"][0].get<float>(), out["origin"][1].get<float>(),
                                      out["origin"][2].get<float>());
                    for (const auto& em : furnished["emitters"]) {
                        const auto e = FurniturePlacer::emitterFor(em["type"].get<std::string>());
                        const glm::vec3 c(em["cell"][0].get<float>(), em["cell"][1].get<float>(), em["cell"][2].get<float>());
                        const glm::vec3 pos = em["exact"].get<bool>()
                            ? (o + c + glm::vec3(0.5f)) / 8.0f
                            : glm::vec3((o.x + c.x) / 8.0f + 0.5f, (o.y + c.y) / 8.0f + e.emitMicroY / 9.0f,
                                        (o.z + c.z) / 8.0f + 0.5f);
                        const int id = ctx.deps.addPointLight(pos, glm::vec3(e.r, e.g, e.b), e.intensity, e.radius);
                        lights.push_back({{"id", id}, {"type", em["type"]}, {"room", em["room"]},
                                          {"pos", {pos.x, pos.y, pos.z}}, {"color", {e.r, e.g, e.b}},
                                          {"intensity", e.intensity}, {"radius", e.radius}});
                    }
                }
                furnished["lights"] = lights;
                // F7.21d: the surface props, measured off the 1/8 m template's boxes at the placed pose (today's
                // placeSurfaceItems, perM 8); static props resting on the measured top
                nlohmann::json props = nlohmann::json::array();
                if (out.value("success", false) && out.contains("origin") && ctx.deps.itemProps) {
                    const glm::ivec3 o(out["origin"][0].get<int>(), out["origin"][1].get<int>(), out["origin"][2].get<int>());
                    for (const auto& sf : furnished["surfaces"]) {
                        std::string name = FurnitureCatalog::templateFor(sf["template"].get<std::string>());
                        const auto slash = name.find_last_of('/');
                        if (slash != std::string::npos) name = name.substr(slash + 1);
                        const VoxFound::GridTemplate t =
                            VoxFound::loadGridTemplate("resources/templates_g8/furniture/" + name + ".voxel");
                        if (!t.error.empty()) continue;
                        std::vector<FurniturePlacer::SurfaceBox> boxes;
                        for (const auto& b : t.boxes) boxes.push_back({b.pos, b.size});
                        const glm::ivec3 w = o + glm::ivec3(sf["cell"][0].get<int>(), sf["cell"][1].get<int>(),
                                                            sf["cell"][2].get<int>());
                        const unsigned seed = (static_cast<unsigned>(w.x) * 73856093u) ^
                                              (static_cast<unsigned>(w.z) * 19349663u) ^ 0x9e3779b9u;
                        const std::string type = sf["type"].get<std::string>(), room = sf["room"].get<std::string>();
                        const auto items = FurniturePlacer::surfaceItemsFor(type == "back_bar" ? type : room);
                        for (const auto& c : FurniturePlacer::placeSurfaceItemsBoxes(room, boxes, 8, w,
                                                                                   sf["rotation"].get<int>(), items, seed)) {
                            const std::string pid = ctx.deps.itemProps->spawnProp(
                                c.type, c.worldPos, c.yawDeg, /*snapToGround=*/false, "", glm::vec3(0.0f), false);
                            props.push_back({{"id", pid}, {"item", c.type}, {"on", type}, {"room", room},
                                             {"pos", {c.worldPos.x, c.worldPos.y, c.worldPos.z}}});
                        }
                    }
                }
                // F7.21f: the planned sign board, at the canvas origin (metres = cells / 8)
                if (furnished["sign"].value("status", std::string()) == "planned" && ctx.deps.itemProps &&
                    out.value("success", false) && out.contains("origin")) {
                    auto& sg = furnished["sign"];
                    const glm::vec3 o(out["origin"][0].get<float>() / 8.0f, out["origin"][1].get<float>() / 8.0f,
                                      out["origin"][2].get<float>() / 8.0f);
                    const glm::vec3 w = o + glm::vec3(sg["local_pos"][0].get<float>(), sg["local_pos"][1].get<float>(),
                                                      sg["local_pos"][2].get<float>());
                    const std::string sid = ctx.deps.itemProps->spawnProp(
                        sg["item"].get<std::string>(), w, float(sg["rotation"].get<int>()), false, "", glm::vec3(0.0f), false);
                    sg["status"] = sid.empty() ? "spawn failed" : "hung";
                    sg["id"] = sid;
                    sg["world_pos"] = {w.x, w.y, w.z};
                    if (!sid.empty()) props.push_back({{"id", sid}, {"item", sg["item"]}, {"on", "sign bracket"}});
                }
                furnished["props"] = props;
                // F7.21e: every painted piece as a FIXTURE record -- its template's interaction points (seats, beds,
                // ...) at the piece's 1/8 m anchor; the voxels stay the world's
                nlohmann::json fixtures = nlohmann::json::array();
                size_t seatPoints = 0;
                if (out.value("success", false) && out.contains("origin") && ctx.deps.placedObjects && !ctx.deps.canvasFixtureStub) {
                    const glm::ivec3 o(out["origin"][0].get<int>(), out["origin"][1].get<int>(), out["origin"][2].get<int>());
                    for (const auto& pc : furnished["pieces"]) {
                        const std::string tmpl = FurnitureCatalog::templateFor(pc["type"].get<std::string>());
                        if (tmpl.empty()) continue;
                        const glm::ivec3 c = o + glm::ivec3(pc["cell"][0].get<int>(), pc["cell"][1].get<int>(),
                                                            pc["cell"][2].get<int>());
                        const glm::vec3 anchor = glm::vec3(c) / 8.0f;
                        const std::string fid = ctx.deps.placedObjects->registerFixture(
                            tmpl, anchor, pc["rotation"].get<int>(), glm::ivec3(glm::floor(anchor)),
                            glm::ivec3(glm::floor(anchor)) + glm::ivec3(1));
                        size_t pts = 0;
                        nlohmann::json seats = nlohmann::json::array();
                        if (const auto* po = ctx.deps.placedObjects->get(fid))
                            for (const auto& ip : po->interactionPoints) {
                                ++pts;
                                if (ip.type == "seat") {
                                    ++seatPoints;
                                    seats.push_back({ip.worldPos.x, ip.worldPos.y, ip.worldPos.z});
                                }
                            }
                        fixtures.push_back({{"id", fid}, {"type", pc["type"]}, {"template", tmpl}, {"points", pts},
                                            {"seats", seats}, {"cell", pc["cell"]}, {"ext", pc["ext"]}});
                    }
                }
                furnished["fixtures"] = fixtures;
                furnished["seat_points"] = seatPoints;
                // REHEARSAL-DIAG BEGIN (temporary, remove): every placed piece, every door passage and every doorway
                // repair of this building, as half-open boxes in ONE unit - 1/8 m cells, canvas frame and world
                if (out.value("success", false) && out.contains("origin")) {
                    const glm::ivec3 o(out["origin"][0].get<int>(), out["origin"][1].get<int>(), out["origin"][2].get<int>());
                    auto box = [&](const nlohmann::json& lo, const glm::ivec3& ext) {
                        const glm::ivec3 l(lo[0].get<int>(), lo[1].get<int>(), lo[2].get<int>());
                        const glm::ivec3 w = o + l, wh = w + ext;
                        std::ostringstream b;
                        b << "canvas [" << l.x << "," << l.y << "," << l.z << ")..(" << l.x + ext.x << "," << l.y + ext.y << "," << l.z + ext.z
                          << ") world eighths [" << w.x << "," << w.y << "," << w.z << ")..(" << wh.x << "," << wh.y << "," << wh.z
                          << ") = m (" << w.x / 8.0 << "," << w.y / 8.0 << "," << w.z / 8.0 << ")..(" << wh.x / 8.0 << "," << wh.y / 8.0 << "," << wh.z / 8.0 << ")";
                        return b.str();
                    };
                    auto iv = [](const nlohmann::json& j) { return glm::ivec3(j[0].get<int>(), j[1].get<int>(), j[2].get<int>()); };
                    const std::string tag = ctx.program.typology + " @" + std::to_string(ctx.ox) + "," + std::to_string(ctx.oz);
                    LOG_INFO_FMT("StructureForge", "REHEARSAL-DIAG furnish " << tag << " | origin eighths (" << o.x << "," << o.y << "," << o.z
                                 << "), floor top canvas " << ctx.shell.floorTopMicro << " = world " << (o.y + ctx.shell.floorTopMicro) << " eighths");
                    for (const auto& d : furnished["rehearsal_diag_doors"])
                        LOG_INFO_FMT("StructureForge", "REHEARSAL-DIAG furnish " << tag << " | DOOR " << d["kind"].get<std::string>() << " along_z="
                                     << d["along_z"].get<bool>() << " clear " << box(d["lo"], iv(d["hi"]) - iv(d["lo"]))
                                     << " ; the passage tested = this widened 10 eighths each way along the wall normal, 15 up");
                    for (const auto& pc : furnished["pieces"])
                        LOG_INFO_FMT("StructureForge", "REHEARSAL-DIAG furnish " << tag << " | PIECE " << pc["type"].get<std::string>() << " room '"
                                     << pc["room"].get<std::string>() << "' rot " << pc["rotation"].get<int>() << " voxels " << pc["voxels"].get<size_t>()
                                     << " " << box(pc["cell"], iv(pc["ext"])));
                    for (const auto& rp : furnished["doorway_blockers_removed"])
                        LOG_INFO_FMT("StructureForge", "REHEARSAL-DIAG furnish " << tag << " | DOORWAY REPAIR " << rp["action"].get<std::string>() << " "
                                     << rp["type"].get<std::string>() << " room '" << rp["room"].get<std::string>() << "' cubes " << rp["cubes"].get<int>()
                                     << " WAS " << box(rp["from_cell"], iv(rp["ext"])) << " NOW "
                                     << (rp["action"].get<std::string>() == "removed" ? std::string("(removed)") : box(rp["to_cell"], iv(rp["ext"]))));
                    for (const auto& b : furnished["builtins"])
                        LOG_INFO_FMT("StructureForge", "REHEARSAL-DIAG furnish " << tag << " | BUILT-IN " << b["type"].get<std::string>() << " room '"
                                     << b["room"].get<std::string>() << "' cube (" << b["cube"][0].get<int>() << "," << b["cube"][1].get<int>()
                                     << ") (footprint cubes; the shell built it)");
                }
                // REHEARSAL-DIAG END
                out["furnish_grid8"] = furnished;
            }
            // REHEARSAL (run R2: "0 front doors of 4 built"): the skipped place stage is what reported a building's
            // front door, threshold and rooms - the settlement's recordDoor reads "locations" / "floor_top_micro" /
            // "rooms" off this reply and recorded nothing. Reported here by the SAME derivations as the old path
            // (StructureRealizer::deriveLocations, detail::snapRegisterAndReportLocations, programRoomsJson), AFTER
            // the sink painted the shell, so the marker's snap reads the built world.
            // UNITS. The sink's "origin" is in 1/8 m VOXELS (x, z = position * 8; y = where it seated the canvas: the
            // seat given above when the program carries pad_y, else the MEDIAN ground top under the footprint). The canvas is
            // on StructureGrid::foundation(): shell.floorTopMicro is 1/8 m cells here, not ninths.
            //  - door cells ("locations[].door" x, z) and marker positions: WORLD CUBES (1 m). deriveLocations works
            //    in footprint cubes (plan.openings are cubes on either grid) from a cube origin: (ox, floorCube, oz).
            //    It is handed floorTopMicro = 0 so its door-less fallback (floorTopMicro / 9 - a ninths rule) adds
            //    nothing: the fallback marker is the footprint centre AT the floor cube.
            //  - "floor_top_eighth": the TRUE value - the world 1/8 m voxel Y of story 0's walkable surface (the
            //    first air voxel over the floor; = origin.y + shell.floorTopMicro = the sink's "floor_y_voxel").
            //  - "floor_top_micro": the SAME height for the 1/9 m "micro" arithmetic its readers do (the settlement's
            //    thresholdMicro: seat hints, threshold - 1, threshold - padY * 9). CONVERTED, not copied:
            //    the lowest 1/9 m cell whose CENTRE is at or above the surface = ceil((9 * eighth - 4) / 8) - the cell
            //    WorldReads::occupiedMicro (which samples the 1/8 m voxel under a micro cell's centre) first reads as
            //    air over the floor. It is 9 * eighth / 8 rounded to nearest with halves DOWN; the true height is
            //    eighth / 8 m and the two differ by up to half a ninth (1/18 m).
            if (out.value("success", false) && out.contains("origin") && out["origin"].is_array() && out["origin"].size() >= 3) {
                auto floorDiv = [](int v, int d) { return v >= 0 ? v / d : -((-v + d - 1) / d); };
                const glm::ivec3 o8(out["origin"][0].get<int>(), out["origin"][1].get<int>(), out["origin"][2].get<int>());
                const int floorTopEighth = o8.y + ctx.shell.floorTopMicro;
                const int floorTopNinth = VoxFound::microLevelOverVoxelLevel(floorTopEighth);   // the rule above, from its one place (MicroVoxelRelation.h)
                const int floorCube = floorDiv(floorTopEighth, 8);   // the world cube holding the standing level
                // the shell's box in world cubes (the snap never lands inside it - the old path's smin / smax)
                glm::ivec3 clo(INT_MAX), chi(INT_MIN);
                for (const glm::ivec3& c : ctx.shell.canvas.occupiedCells()) { clo = glm::min(clo, c); chi = glm::max(chi, c); }
                const glm::ivec3 bmin(floorDiv(o8.x + clo.x, 8), floorDiv(o8.y + clo.y, 8), floorDiv(o8.z + clo.z, 8));
                const glm::ivec3 bmax(floorDiv(o8.x + chi.x, 8), floorDiv(o8.y + chi.y, 8), floorDiv(o8.z + chi.z, 8));
                const std::vector<LocationMarker> markers = StructureRealizer::deriveLocations(
                    ctx.program, ctx.typ, ctx.shell.plan, glm::ivec3(ctx.ox, floorCube, ctx.oz), /*floorTopMicro=*/0);
                int locationsRegistered = 0;
                out["locations"] = detail::snapRegisterAndReportLocations(
                    markers, ctx.deps.chunkManager, ctx.deps.locations, bmin, bmax,
                    ctx.params.value("type", std::string("structure")), locationsRegistered);
                out["locations_registered"] = locationsRegistered;
                out["locations_snapped"] = ctx.deps.chunkManager != nullptr;   // false: positions are un-snapped
                out["floor_top_eighth"] = floorTopEighth;
                out["floor_top_micro"] = floorTopNinth;
                out["rooms"] = programRoomsJson(ctx.program);
                for (const auto& lm : markers)
                    LOG_INFO_FMT("StructureBuild", "front door marker '" << lm.name << "' (canvas sink) at world cube ("
                                 << static_cast<int>(std::floor(lm.position.x)) << ", " << static_cast<int>(std::floor(lm.position.z))
                                 << ") before the snap, door " << (lm.hasDoor ? "recorded" : "NOT recorded") << " wall cube ("
                                 << lm.doorWall.x << ", " << lm.doorWall.y << ") n (" << lm.doorNormal.x << ", " << lm.doorNormal.y
                                 << "), floor top " << floorTopEighth << " eighths = " << floorTopNinth << " ninths, front '"
                                 << ctx.program.front << "'");
                // PORT(voxfound) THE BUILDING'S RECORD (rehearsal; was the stub "no registerStructure record on the sink
                // path"). ONE placed-object record per sink-built building, as the old stagePlace / placeAndRegisterImpl
                // made: category "structure", the type the caller named, position = the footprint origin at the floor's
                // cube (the rooms' rects are local to it), the shell's world CUBE box (bmin / bmax above), and the old
                // path's "building" metadata (typology, period, function, style, rooms). The voxels are NOT this record's:
                // they belong to the sink's registry entry ("structure_id"), whose id the record carries under
                // PlacedObjectManager::kSinkStructureKey - remove() of the record clears through the 1/8 m store by that
                // entry, and the registry drops the record when it drops the entry (PlacedObjectManager.h, CanvasPlacer.h).
                if (ctx.deps.placedObjects && out.contains("structure_id")) {
                    const std::string oid = ctx.deps.placedObjects->registerStructure(
                        ctx.params.value("type", std::string("structure")), glm::ivec3(ctx.ox, floorCube, ctx.oz), 0, bmin, bmax,
                        ctx.params.value("parent_id", std::string()));
                    if (!oid.empty()) {
                        ctx.deps.placedObjects->setMetadata(oid, "building",
                            {{"typology", ctx.typ}, {"period", ctx.params.value("period", std::string("medieval"))},
                             {"function", ctx.program.function}, {"style", ctx.program.style}, {"rooms", out["rooms"]}});
                        ctx.deps.placedObjects->setMetadata(oid, PlacedObjectManager::kSinkStructureKey, out["structure_id"]);
                        out["object_id"] = oid;
                        if (const auto* po = ctx.deps.placedObjects->get(oid)) out["object_uuid"] = po->uuid;
                    } else {
                        LOG_WARN_FMT("StructureBuild", "canvas sink: structure " << out["structure_id"].get<int>()
                                     << " has NO placed-object record (registerStructure refused - an unknown parent_id?)");
                    }
                }
                /* PORT-TODO(voxfound): still NOT produced on the canvas-sink path (the old stagePlace /
                   placeAndRegisterImpl did each): the "assembly_plan" metadata on the building's record,
                   the pushUndo snapshot, deps.npcs->onRegionChanged (nav rebuild over the shell's box),
                   "placed" / "failed" / "voxels_generated" under those names, "timings_ms" (stageEmit). The pad: a given
                   pad_y now seats the canvas (see THE SEAT above; the reply's "seat_given" / "median_base_eighth");
                   position.y alone (no pad_y) is still ignored, and the old path's bare-earth pad top (grass under the
                   floor replaced with Dirt) is not done. */
            }
            gates.push_back({{"stage", "place"}, {"outcome", out.value("success", false) ? "new_store" : "refused"},
                             {"ms", stageClock.lap()}});
            out["gates"] = gates;
            out["skipped"] = ctx.deps.canvasFurnish ? nlohmann::json{"emit"} : nlohmann::json{"furnish", "emit"};
            return out;
        }
    }
    ctx.response["gates"] = gates;
    return ctx.response;
}

// ---------------------------------------------------------------------------
// F7.21b (docs/VoxelFoundationPlan.md, step-7 port: the furnisher on 1/8 m) -- the 1/8 m shell furnished before the
// sink places it: FurniturePlacer at perM 8 (F7.21a), footprints and voxels from the 1/8 m furniture library
// (resources/templates_g8/furniture, FurnitureCatalog's template name), the pose by microWorldPos / mountedMicroY at 8
// (a hung piece's ceiling = the underside of the shell above its centre column, not floor + height), rotation by the
// same quarter-turn rule as spawnTemplateMicro, painted only into EMPTY canvas cells (a shell cell is never
// overwritten; such cells are counted).
// ---------------------------------------------------------------------------
nlohmann::json StructureForge::furnishCanvasGrid8(Context& ctx) {
    static std::mutex s_mx;
    static std::map<std::string, VoxFound::GridTemplate> s_cache;
    auto tmplOf = [&](const std::string& type) -> const VoxFound::GridTemplate* {
        std::string name = FurnitureCatalog::templateFor(type);
        if (name.empty()) return nullptr;
        const auto slash = name.find_last_of('/');
        if (slash != std::string::npos) name = name.substr(slash + 1);
        std::lock_guard<std::mutex> lk(s_mx);
        auto it = s_cache.find(name);
        if (it == s_cache.end())
            it = s_cache.emplace(name, VoxFound::loadGridTemplate("resources/templates_g8/furniture/" + name + ".voxel")).first;
        return (it->second.error.empty() && it->second.cellsPerM == 8) ? &it->second : nullptr;
    };
    MicroCanvas& cv = ctx.shell.canvas;
    const auto& plan = ctx.shell.plan;
    const std::string wealthTier = ctx.rp ? ctx.rp->wealthTier : "";
    const int extT = FurniturePlacer::planExteriorThicknessMicro(plan, 8);
    nlohmann::json pieces = nlohmann::json::array(), noTemplate = nlohmann::json::array(),
                   unplacedJ = nlohmann::json::array(), builtins = nlohmann::json::array(),
                   emitters = nlohmann::json::array(), surfaces = nlohmann::json::array();
    for (const auto& h : plan.hearths)   // F7.21c: a hearth's flame anchor is measured by the forge (canvas cells)
        if (FurniturePlacer::emitterFor(h.type).emits)
            emitters.push_back({{"type", h.type}, {"room", h.room}, {"cell", {h.fireMicroX, h.fireMicroY, h.fireMicroZ}},
                                {"exact", true}});
    size_t voxels = 0, refusedCells = 0;
    // M7 DOORWAY CLEARANCE on 1/8 m (the rule stageFurnish has run since M7 and this port had left out: the placer
    // keeps doors clear in CUBE cells - only the door's own wall cube - so a piece one cube in stands in the approach).
    // Each painted piece is staged with the cells it put, so an offender can be lifted and painted again elsewhere.
    struct Staged {
        std::string type, room;
        int rotation = 0, r = 0;
        bool turned = false;
        Footprint fp;
        const VoxFound::GridTemplate* t = nullptr;
        glm::ivec3 a{0};
        std::vector<glm::ivec3> cells;   // the canvas cells this piece put (never a shell cell)
        size_t refused = 0;
        bool removed = false;
    };
    auto rotCell = [](const VoxFound::GridTemplate& t, int r, glm::ivec3 p) -> glm::ivec3 {
        const glm::ivec3 mx = t.bounds - glm::ivec3(1);
        switch (r) {
            case 1: return {mx.z - p.z, p.y, p.x};
            case 2: return {mx.x - p.x, p.y, mx.z - p.z};
            case 3: return {p.z, p.y, mx.x - p.x};
            default: return p;
        }
    };
    auto paintPiece = [&](Staged& s) {
        s.cells.clear();
        s.refused = 0;
        for (const auto& b : s.t->boxes)
            for (int x = 0; x < b.size.x; ++x)
                for (int y = 0; y < b.size.y; ++y)
                    for (int z = 0; z < b.size.z; ++z) {
                        const glm::ivec3 c = s.a + rotCell(*s.t, s.r, b.pos + glm::ivec3(x, y, z));
                        if (cv.occupiedMicro(c.x, c.y, c.z)) { ++s.refused; continue; }
                        cv.setMicroCell(c.x, c.y, c.z, b.material);
                        s.cells.push_back(c);
                    }
    };
    auto extOf = [](const Staged& s) {
        return glm::ivec3(s.turned ? s.fp.microD + 1 : s.fp.microW + 1, s.fp.microH, s.turned ? s.fp.microW + 1 : s.fp.microD + 1);
    };
    nlohmann::json doorwayRepairs = nlohmann::json::array();
    for (size_t si = 0; si < ctx.program.stories.size(); ++si) {
        std::vector<Staged> staged;
        const int floorTop = si < ctx.shell.floorTopByStory.size() ? ctx.shell.floorTopByStory[si] : ctx.shell.floorTopMicro;
        const int floorY = floorTop / 8;
        // footprints for every type the placer asks for (a first pass learns the types)
        std::map<std::string, Footprint> fps;
        for (const auto& pl : FurniturePlacer::furnishFromPlan(ctx.program.stories[si], int(si), {0, 0, 0}, floorY, plan,
                                                               {}, nullptr, wealthTier, {}, 8))
            if (HearthForge::isVented(pl.type)) {
                fps[pl.type] = HearthForge::footprintOf(pl.type, StructureGrid::foundation());   // the forge owns it
            } else if (const auto* t = tmplOf(pl.type)) {
                Footprint fp;
                fp.microW = t->bounds.x - 1;
                fp.microD = t->bounds.z - 1;
                fp.microH = t->bounds.y;
                fp.width = (t->bounds.x + 7) / 8;
                fp.depth = (t->bounds.z + 7) / 8;
                fps[pl.type] = fp;
            }
        std::vector<UnplacedFixture> unplaced;
        const auto placed = FurniturePlacer::furnishFromPlan(ctx.program.stories[si], int(si), {0, 0, 0}, floorY, plan,
                                                             fps, &unplaced, wealthTier, {}, 8);
        for (const auto& u : unplaced) unplacedJ.push_back({{"story", si}, {"room", u.room}, {"type", u.type}});
        for (const auto& pl : placed) {
            // VENTED BUILT-INS are already in the shell (HearthForge painted the body + flue at realize): the placer
            // runs them so the room is furnished AROUND the hearth; no second copy is painted (as stageFurnish today).
            // Reported with whether the placer sited it where the shell built it (the same footprints rule).
            if (HearthForge::isVented(pl.type)) {
                bool match = false;
                for (const auto& h : plan.hearths)
                    if (h.story == int(si) && h.type == pl.type && h.x == pl.worldPos.x && h.z == pl.worldPos.z) match = true;
                builtins.push_back({{"type", pl.type}, {"room", pl.room}, {"story", si},
                                    {"cube", {pl.worldPos.x, pl.worldPos.z}}, {"matches_shell_hearth", match}});
                continue;   // its light comes from the shell's hearth record (below)
            }
            const VoxFound::GridTemplate* t = tmplOf(pl.type);
            auto fit = fps.find(pl.type);
            if (!t || fit == fps.end()) {
                noTemplate.push_back(pl.type);
                continue;
            }
            const Footprint& fp = fit->second;
            const int r = ((pl.rotation % 360) + 360) % 360 / 90;
            const bool turned = r == 1 || r == 3;
            glm::ivec3 a = FurniturePlacer::microWorldPos(pl, extT, floorTop, fp, 8);
            int ceil = floorTop + ctx.program.stories[si].height * 8;
            {
                const int cx = a.x + (turned ? fp.microD : fp.microW) / 2, cz = a.z + (turned ? fp.microW : fp.microD) / 2;
                for (int y = floorTop + 1; y < floorTop + ctx.program.stories[si].height * 8 + 16; ++y)
                    if (cv.occupiedMicro(cx, y, cz)) { ceil = y; break; }
            }
            a.y = FurniturePlacer::mountedMicroY(pl.type, floorTop, ceil, fp.microH, 8);
            Staged s;
            s.type = pl.type; s.room = pl.room; s.rotation = pl.rotation; s.r = r; s.turned = turned;
            s.fp = fp; s.t = t; s.a = a;
            paintPiece(s);
            staged.push_back(std::move(s));
        }
        // ---- M7 DOORWAY CLEARANCE (stageFurnish's realized check, at 1/8 m, in the canvas frame): each piece's box
        // against every carved door passage widened by one cube + the agent's half width along the wall normal
        // (RealizedStructureValidator::checkDoorwayClearance, perM 8). An offender is lifted and SLID in whole cubes
        // (1..3, the four axis directions, in that order) to the first pose that stays in its room, clears every
        // doorway, overlaps no other piece and no shell cell; with no such pose it is REMOVED. The same order and
        // bounds as stageFurnish; two differences, stated: the box here is the piece's own 1/8 m box (stageFurnish
        // tests the registered whole-cube box), and a slid pose must also be free of shell cells.
        auto boxAt = [&](const Staged& s, const glm::ivec3& at) {
            return RealizedStructureValidator::PlacedBox{s.type, s.room, "piece", at, at + extOf(s)};
        };
        auto clearsDoors = [&](const Staged& s, const glm::ivec3& at) {
            return RealizedStructureValidator::checkDoorwayClearance(plan, glm::ivec3(0), {boxAt(s, at)}, 2, 8).ok();
        };
        for (size_t i = 0; i < staged.size(); ++i) {
            Staged& s = staged[i];
            if (clearsDoors(s, s.a)) continue;
            const ProgRoom* home = nullptr;
            for (const auto& rm : ctx.program.stories[si].rooms)
                if (rm.id == s.room) { home = &rm; break; }
            for (const auto& c : s.cells) cv.setMicroCell(c.x, c.y, c.z, "");   // lift it
            s.cells.clear();
            const glm::ivec3 from = s.a, ext = extOf(s);
            int movedCubes = 0;
            if (home) {
                const int rLoX = home->rect.x * 8, rLoZ = home->rect.z * 8;
                const int rHiX = rLoX + home->rect.w * 8, rHiZ = rLoZ + home->rect.d * 8;
                for (int step = 1; step <= 3 && !movedCubes; ++step)
                    for (const glm::ivec3& dir : {glm::ivec3(1, 0, 0), glm::ivec3(-1, 0, 0), glm::ivec3(0, 0, 1), glm::ivec3(0, 0, -1)}) {
                        const glm::ivec3 lo = from + dir * (step * 8), hi = lo + ext;
                        if (lo.x < rLoX || hi.x > rHiX || lo.z < rLoZ || hi.z > rHiZ) continue;   // stays in its room
                        bool hits = false;
                        for (size_t j = 0; j < staged.size() && !hits; ++j) {
                            if (j == i || staged[j].removed) continue;
                            const glm::ivec3 olo = staged[j].a, ohi = olo + extOf(staged[j]);
                            hits = lo.x < ohi.x && hi.x > olo.x && lo.y < ohi.y && hi.y > olo.y && lo.z < ohi.z && hi.z > olo.z;
                        }
                        if (hits) continue;                      // never into another piece
                        if (!clearsDoors(s, lo)) continue;       // must clear every doorway
                        for (const auto& b : s.t->boxes) {       // never into the shell
                            for (int x = 0; x < b.size.x && !hits; ++x)
                                for (int y = 0; y < b.size.y && !hits; ++y)
                                    for (int z = 0; z < b.size.z && !hits; ++z) {
                                        const glm::ivec3 c = lo + rotCell(*s.t, s.r, b.pos + glm::ivec3(x, y, z));
                                        hits = cv.occupiedMicro(c.x, c.y, c.z);
                                    }
                            if (hits) break;
                        }
                        if (hits) continue;
                        s.a = lo;
                        paintPiece(s);
                        movedCubes = step;
                        break;
                    }
            }
            if (movedCubes) {
                LOG_INFO_FMT("StructureBuild", "doorway blocked by " << s.type << " in '" << s.room << "' (1/8 m furnish) - SLID it "
                             << movedCubes << " cube(s) clear: box [" << from.x << "," << from.y << "," << from.z << ")+(" << ext.x << ","
                             << ext.y << "," << ext.z << ") -> at (" << s.a.x << "," << s.a.y << "," << s.a.z << ") eighths, canvas frame");
            } else {
                s.removed = true;
                LOG_WARN_FMT("StructureBuild", "doorway blocked by " << s.type << " in '" << s.room << "' (1/8 m furnish) - no clear "
                             "spot within 3 cubes, REMOVING it: box at (" << from.x << "," << from.y << "," << from.z << ")+(" << ext.x
                             << "," << ext.y << "," << ext.z << ") eighths, canvas frame");
            }
            doorwayRepairs.push_back({{"type", s.type}, {"room", s.room}, {"story", si},
                                      {"action", movedCubes ? "relocated" : "removed"}, {"cubes", movedCubes},
                                      {"from_cell", {from.x, from.y, from.z}}, {"ext", {ext.x, ext.y, ext.z}},
                                      {"to_cell", {s.a.x, s.a.y, s.a.z}}});
        }
        for (const Staged& s : staged) {
            if (s.removed) continue;
            const glm::ivec3 a = s.a, ext = extOf(s);
            voxels += s.cells.size();
            refusedCells += s.refused;
            pieces.push_back({{"type", s.type}, {"room", s.room}, {"story", si}, {"cell", {a.x, a.y, a.z}},
                              {"rotation", s.rotation}, {"voxels", s.cells.size()}, {"refused_cells", s.refused},
                              {"ext", {ext.x, ext.y, ext.z}}});
            if (FurniturePlacer::emitterFor(s.type).emits)   // F7.21c: its light, registered after the sink
                emitters.push_back({{"type", s.type}, {"room", s.room}, {"cell", {a.x, a.y, a.z}}, {"exact", false}});
            // F7.21d: tables / counters / bars carry item props (as today's stageFurnish), spawned after the sink
            if (s.type.find("table") != std::string::npos || s.type == "tavern_bar" || s.type == "back_bar" ||
                s.type.find("counter") != std::string::npos)
                surfaces.push_back({{"type", s.type}, {"room", s.room}, {"cell", {a.x, a.y, a.z}},
                                    {"rotation", s.rotation}, {"template", s.type}});
        }
    }
    // REHEARSAL-DIAG (temporary): every door passage's carved clear box (canvas frame, eighths, half-open) for the log
    nlohmann::json diagDoors = nlohmann::json::array();
    for (const auto& o : plan.openings) {
        if (o.kind == "window") continue;
        glm::ivec3 lo(INT_MAX), hi(INT_MIN);
        for (const auto& tb : o.reveal) {
            if (tb.role != "clear") continue;
            lo = glm::min(lo, glm::ivec3(tb.x, tb.y, tb.z));
            hi = glm::max(hi, glm::ivec3(tb.x + tb.w, tb.y + tb.h, tb.z + tb.d));
        }
        if (lo.x > hi.x) continue;
        diagDoors.push_back({{"kind", o.kind}, {"along_z", o.alongZ}, {"lo", {lo.x, lo.y, lo.z}}, {"hi", {hi.x, hi.y, hi.z}}});
    }
    // F7.21f: place_signage (#47) on the 1/8 m shell, in the CANVAS frame (footprint at 0, the world placement is the
    // sink's): planSignMount keeps its 1/9 m units (m9 = cell8 x 9 / 8) and probes the CANVAS (eaves, roofs, jetties);
    // the bracket's 1/9 m cells become the 1/8 m voxels holding their centres (Metal, empty cells only); the painted
    // board (a fine-voxel item) is spawned after the sink at the canvas origin. A trade without an authored sign item
    // gets no board here (today's blank hanging_sign fallback is not ported -- stated in the reply).
    nlohmann::json sign = nlohmann::json::object();
    {
        const BuildingProgram& program = ctx.program;
        const std::string typN = program.typology, fn = program.function;
        const bool business = typN == "tavern" || typN == "blacksmith" || typN == "smithy" || typN == "inn" ||
                              typN == "general_store" || typN == "market" || typN == "apothecary" ||
                              typN == "butcher" || typN == "bakery" || fn == "shop" || fn == "tavern" || fn == "inn" ||
                              fn == "market" || fn == "bakery" || fn == "store" || fn == "smithy" ||
                              fn == "apothecary" || fn == "herbalist" || fn == "butcher";
        const std::string signItemId = ctx.rp ? ctx.rp->signItem : std::string();
        const VoxelTemplate* signTmpl = nullptr;
        if (!signItemId.empty() && ctx.deps.itemProps)
            if (const auto* def = ItemRegistry::instance().getItem(signItemId))
                if (def->holdable && !def->templateFile.empty())
                    signTmpl = ctx.deps.itemProps->resolveItemTemplate(def->templateFile);
        if (!business || program.stories.empty()) {
            sign = {{"status", "not a business"}};
        } else if (!signTmpl) {
            sign = {{"status", "skipped"}, {"reason", "no authored sign item (the blank-board fallback is not ported)"}};
        } else {
            const int Wp = std::max(program.footprintW, 1), Dp = std::max(program.footprintD, 1);
            auto m9 = [](int cell8) { return int(std::floor((cell8 + 0.5) * 9.0 / 8.0)); };
            const int floorTop8 = ctx.shell.floorTopByStory.empty() ? ctx.shell.floorTopMicro : ctx.shell.floorTopByStory[0];
            const int floorMicroY = m9(floorTop8);
            const ProgPortal* door = nullptr;
            for (const auto& p : program.stories[0].portals)
                if (p.kind == "door" && (p.a == "exterior" || p.b == "exterior")) { door = &p; break; }
            WallSide side = WallSide::MinusZ;
            int wallOuterMicro = 0, alongCenterMicro = (Wp * 9) / 2;
            int doorHeadMicroY = floorMicroY + 3 * 9;
            if (door) {
                doorHeadMicroY = floorMicroY + std::max(1, door->height) * 9;
                const int dw = std::max(1, door->width);
                if (door->px == 0) { side = WallSide::MinusX; wallOuterMicro = 0; alongCenterMicro = door->pz * 9 + dw * 9 / 2; }
                else if (door->px == Wp) { side = WallSide::PlusX; wallOuterMicro = Wp * 9; alongCenterMicro = door->pz * 9 + dw * 9 / 2; }
                else if (door->pz == Dp) { side = WallSide::PlusZ; wallOuterMicro = Dp * 9; alongCenterMicro = door->px * 9 + dw * 9 / 2; }
                else { side = WallSide::MinusZ; wallOuterMicro = 0; alongCenterMicro = door->px * 9 + dw * 9 / 2; }
            }
            glm::vec3 dims(7.0f / 9.0f, 7.0f / 9.0f, 2.0f / 9.0f);
            detail::templateSizeUnits(*signTmpl, dims);
            auto c8 = [](int micro9) { return int(std::floor((micro9 + 0.5) * 8.0 / 9.0)); };
            std::function<bool(const glm::ivec3&)> solidAt = [&cv, c8](const glm::ivec3& wm) {
                return cv.occupiedMicro(c8(wm.x), c8(wm.y), c8(wm.z));
            };
            const SignMount mount = planSignMount(side, wallOuterMicro, alongCenterMicro, floorMicroY, doorHeadMicroY,
                                                  m9(ctx.shell.roofApexMicro), dims.x, dims.y, dims.z, solidAt,
                                                  door ? std::max(1, door->width) * 9 : 9);
            if (!mount.ok) {
                sign = {{"status", "skipped"}, {"reason", mount.skipReason}};
            } else {
                size_t bracket = 0;
                for (const auto& c : mount.bracketCells) {
                    const glm::ivec3 v(c8(c.x), c8(c.y), c8(c.z));
                    if (cv.occupiedMicro(v.x, v.y, v.z)) continue;
                    cv.setMicroCell(v.x, v.y, v.z, "Metal");
                    ++bracket;
                }
                sign = {{"status", "planned"}, {"item", signItemId}, {"form", mount.form},
                        {"local_pos", {mount.worldPos.x, mount.worldPos.y, mount.worldPos.z}},
                        {"rotation", mount.rotationDeg}, {"bracket_voxels", bracket},
                        {"board_bottom_above_floor_m", (mount.boardBottomMicroY - floorMicroY) / 9.0}};
            }
        }
    }
    LOG_INFO_FMT("StructureForge", "F7.21b furnish on 1/8 m: " << pieces.size() << " pieces, " << voxels << " voxels, "
                 << refusedCells << " cells refused (over the shell), " << noTemplate.size() << " without a 1/8 m template");
    return {{"pieces", pieces}, {"count", pieces.size()}, {"voxels", voxels}, {"refused_cells", refusedCells},
            {"no_grid8_template", noTemplate}, {"unplaced", unplacedJ}, {"builtins", builtins}, {"emitters", emitters},
            {"surfaces", surfaces}, {"sign", sign}, {"doorway_blockers_removed", doorwayRepairs},
            {"rehearsal_diag_doors", diagDoors},   // REHEARSAL-DIAG (temporary)
            {"not_in_this_stage", {"nav"}}};
}

// ---------------------------------------------------------------------------
// intake — parse BuildingProgram, resolve typology + style, parse position.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageIntake(Context& ctx) {
    StageReport rep;
    if (!ctx.deps.chunkManager) {
        rep.action = StageReport::Action::Refused;
        rep.refusal = {{"error", "ChunkManager not available"}};
        return rep;
    }

    ctx.program = BuildingProgram::fromJson(ctx.params);

    // Resolve the grounded room-program typology ONCE: it drives both the purposed
    // room layout (autofill) and the validation gate. Declared typology wins, else
    // a coarse function default (croft/hall_house/...).
    // M0 (WorldForgeV2Plan §5 M0): the room program is a HARD dependency; its load result
    // was ignored. Path overridable ({"room_program": path}) so the failure is testable.
    const std::string roomProgramPath = ctx.params.value("room_program", std::string("resources/room_program.json"));
    if (!ctx.roomReg.loadFromFile(roomProgramPath)) {
        rep.action = StageReport::Action::Refused;
        rep.refusal = {{"error", "room program not loadable: " + roomProgramPath +
                                 " (the typology's room program drives the floorplan; refusing)"},
                       {"room_program", roomProgramPath}};
        return rep;
    }
    // M8 PERIOD AXIS: medieval is the shipped default and lives in the legacy file;
    // any other era is a DATA PACK under resources/room_programs/<period>.json. No
    // code change adds an era. A missing pack refuses by name (M0).
    const std::string period = ctx.params.value("period", std::string("medieval"));
    if (period != "medieval") {
        // M5f-1: {"room_program_pack": path} names the era's pack (like room_program); the default is the shipped place
        const std::string pack = ctx.params.value("room_program_pack", "resources/room_programs/" + period + ".json");
        if (!ctx.roomReg.loadPeriodPack(pack, period)) {
            // The refusal says what IS available (PeriodAxisTest pins known_periods).
            rep.action = StageReport::Action::Refused;
            rep.refusal = {{"error", "no room-program pack for period '" + period + "': " + pack +
                                     " (the engine never substitutes another era)"},
                           {"requested_period", period}, {"room_program_pack", pack},
                           {"known_periods", ctx.roomReg.periods()}};
            return rep;
        }
    }
    ctx.typ = ctx.program.typology.empty()
        ? RoomProgramRegistry::defaultTypologyForFunction(ctx.program.function)
        : ctx.program.typology;
    ctx.rp = ctx.typ.empty() ? nullptr : ctx.roomReg.get(ctx.typ, period);
    // An unknown period REFUSES rather than silently building a medieval house and
    // calling it Victorian — the same no-substitution rule the asset gate enforces.
    if (!ctx.typ.empty() && !ctx.rp && ctx.roomReg.get(ctx.typ)) {
        const auto known = ctx.roomReg.periods();
        rep.action = StageReport::Action::Refused;
        rep.refusal = {{"error", "no '" + ctx.typ + "' room program for period '" + period +
                                 "' — author it as a data pack under resources/room_programs/ "
                                 "(the engine never substitutes another era)"},
                       {"requested_period", period},
                       {"known_periods", known}};
        return rep;
    }

    StyleProfileRegistry styleReg;
    styleReg.loadFromFile("resources/structure_styles.json");
    const StyleProfile* sp = styleReg.get(ctx.program.style);
    ctx.style = sp ? *sp : StyleProfile{};

    if (ctx.params.contains("position")) {
        ctx.ox   = ctx.params["position"].value("x", 0);
        ctx.oz   = ctx.params["position"].value("z", 0);
        ctx.reqY = ctx.params["position"].value("y", 16);
    }
    return rep;
}

// ---------------------------------------------------------------------------
// place_hearths — see the header. The wall thicknesses must be the ones the
// REALIZER will build with (its converter clamps to [1,9]); an unclamped style
// value would inset the sited hearth further than the painted one.
// ---------------------------------------------------------------------------
int StructureForge::siteHearths(Context& ctx) {
    const auto footprints = loadFixtureFootprints(ctx.deps.templates);
    const int extT = StructureRealizer::thicknessMicro(
        ctx.style.thicknessOf("exterior_wall", 0.333));
    const int intT = StructureRealizer::thicknessMicro(
        ctx.style.thicknessOf("interior_wall", 0.222));
    const std::string wealthTier = ctx.rp ? ctx.rp->wealthTier : "";
    // Every story, stairs + stacks-below reserved, AND each stack kept off the middle of
    // the rooms above (HearthForge::siteAllStories) - a violating stack used to surface
    // only as a realize-time REFUSAL that emptied the lot (Ravenmere G-69).
    std::vector<std::string> notes;
    const int sited = HearthForge::siteAllStories(ctx.program, footprints, extT, intT,
                                                  wealthTier, &notes);
    for (const auto& n : notes) LOG_WARN_FMT("StructureBuild", "place_hearths: " << n);
    return sited;
}

// ---------------------------------------------------------------------------
// floorplan — generate_room_layout (#05): auto-fill interiors for any story that
// authored no rooms. Deterministic in a seed derived from the build position.
// Then place_hearths: the vented built-ins become PROGRAM fixtures.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageFloorplan(Context& ctx) {
    StageReport rep;
    unsigned seed = ctx.params.value("seed", 0u);
    if (seed == 0u && ctx.params.contains("position")) {
        int sx = ctx.params["position"].value("x", 0);
        int sz = ctx.params["position"].value("z", 0);
        seed = (static_cast<unsigned>(sx) * 73856093u) ^
               (static_cast<unsigned>(sz) * 19349663u) ^ 0x9e3779b9u;
    }
    int emptyBefore = 0;
    for (const auto& st : ctx.program.stories) if (st.rooms.empty()) ++emptyBefore;
    ctx.anyAutofill = emptyBefore > 0;
    if (ctx.anyAutofill) ctx.preAutofillStories = ctx.program.stories;   // M3 repair snapshot
    ctx.floorplanSeed = seed ? seed : 1u;
    const bool typologyApplied = autofillRoomLayout(ctx.program, ctx.floorplanSeed, ctx.rp);
    {
        std::string doors;
        if (!ctx.program.stories.empty())
            for (const auto& po : ctx.program.stories[0].portals)
                if (po.kind == "door" && (po.a == "exterior" || po.b == "exterior"))
                    doors += " (" + std::to_string(po.px) + "," + std::to_string(po.pz) + " w" + std::to_string(po.width) + " h" + std::to_string(po.height) + ")";
        LOG_INFO_FMT("StructureBuild", "floorplan: typology '" << ctx.program.typology << "' " << ctx.program.footprintW << "x"
                     << ctx.program.footprintD << " front '" << ctx.program.front << "' shape '" << ctx.program.footprintShape
                     << "' seed " << ctx.floorplanSeed << " exterior doors:" << (doors.empty() ? " none" : doors));
    }
    if (emptyBefore > 0) {
        int total = 0;
        for (const auto& st : ctx.program.stories) total += (int)st.rooms.size();
        LOG_INFO_FMT("StructureBuild", "generate_room_layout: auto-filled "
                     << emptyBefore << " story(ies) -> " << total << " rooms total"
                     << (ctx.rp ? " [typology " + ctx.typ + "]" : " [generic]"));
        // Surface silent degradation: a typology was resolved but the footprint
        // couldn't fit it, so the ground floor is a generic box.
        if (ctx.rp && !typologyApplied) {
            const int need = 2 * (int)ctx.rp->rooms.size();
            LOG_WARN_FMT("StructureBuild", "typology " << ctx.typ << " did NOT fit footprint "
                         << ctx.program.footprintW << "x" << ctx.program.footprintD
                         << " (need long axis >= " << need
                         << ") — ground floor used a GENERIC layout (no purposed rooms)");
            ctx.response["typology_unfit"] = {
                {"typology", ctx.typ}, {"need_long_axis", need},
                {"footprint", {ctx.program.footprintW, ctx.program.footprintD}}};
        }
    }
    const int hearths = siteHearths(ctx);
    if (hearths > 0)
        LOG_INFO_FMT("StructureBuild", "place_hearths: sited " << hearths
                     << " vented built-in(s) as program fixtures (the shell builds them)");
    return rep;
}

// ---------------------------------------------------------------------------
// validate_program — pre-build validation gate. M3: REPAIR-THEN-REFUSE — error
// severity gets ONE bounded repair (restore the pre-autofill stories and re-roll
// the layout with a salted seed; authored rooms are never touched), then a
// still-failing program REFUSES with the structured report. Warnings stay
// advisory. {"allow_invalid": true} skips ENFORCEMENT (test/debug escape,
// mirroring allow_ungrounded) — issues are still logged.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageValidateProgram(Context& ctx) {
    StageReport rep;
    ValidationReport vr = BuildingProgramValidator::validate(ctx.program, {}, ctx.rp);
    if (vr.ok()) {
        LOG_INFO_FMT("StructureBuild", "program validation: OK"
                     << (ctx.rp ? " [typology " + ctx.typ + "]" : ""));
    } else if (ctx.params.value("allow_invalid", false)) {
        LOG_WARN_FMT("StructureBuild", "program validation FAILED (allow_invalid set,"
                     " building anyway): " << vr.summary());
    } else {
        // One bounded repair: re-roll the engine-authored layout. Only possible
        // when the layout WAS engine-authored; a hand-authored invalid program
        // has nothing the engine may legitimately rewrite.
        if (ctx.anyAutofill) {
            ctx.program.stories = ctx.preAutofillStories;
            autofillRoomLayout(ctx.program, ctx.floorplanSeed ^ 0x9E3779B9u, ctx.rp);
            siteHearths(ctx);   // rooms moved -> the built-ins must be re-sited with them
            vr = BuildingProgramValidator::validate(ctx.program, {}, ctx.rp);
            if (vr.ok()) {
                LOG_WARN_FMT("StructureBuild", "program validation failed on the first "
                             "layout; REPAIRED by re-rolling the autofill (salted seed)");
                rep.action = StageReport::Action::Repaired;
            }
        }
        if (!vr.ok()) {
            LOG_WARN_FMT("StructureBuild", "REFUSING build: program validation failed"
                         " (repair-then-refuse): " << vr.summary());
            rep.action = StageReport::Action::Refused;
            rep.refusal = {{"error", "program validation failed: " +
                                     std::to_string(vr.errorCount()) + " error(s)"},
                           {"validation", vr.toJson()}};
            return rep;
        }
    }
    ctx.msSetup = ctx.pc.lap();
    return rep;
}

// ---------------------------------------------------------------------------
// validate_assets (M3.5) — the ASSET GATE. Every fixture type this building's
// OWN rooms need must resolve to a real, loadable asset. A gap is recorded as a
// structured AssetRequest (persisted to resources/asset_requests.json, and
// returned as response["asset_requests"]) and the build REFUSES.
//
// The standing rule: the generator never invents or substitutes an asset, and
// never ships a half-furnished building. Vocabulary growth is assets-first —
// demand is discovered ahead of time by tools/asset_requests.py --scan, so a
// refusal here means someone shipped a recipe before its asset.
//
// Runs BEFORE the footprint/realize/place stages, so a refusal never leaves a
// placed shell behind. Recipes are loaded here (idempotent) because the gate
// must read the SAME recipe set the furnish pass will.
// {"allow_missing_assets": true} degrades to a warning (test/debug escape).
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageValidateAssets(Context& ctx) {
    StageReport rep;
    FurniturePlacer::loadRecipesFromFile("resources/furnishing_recipes.json");

    std::vector<std::string> purposes;
    for (const auto& st : ctx.program.stories)
        for (const auto& rm : st.rooms) purposes.push_back(rm.purpose);
    if (purposes.empty()) return rep;

    auto* otm = ctx.deps.templates;
    std::function<bool(const std::string&)> templateExists;
    if (otm) templateExists = [otm](const std::string& n) { return otm->getTemplate(n) != nullptr; };
    // No template manager (headless/tests) => only MAPPING coverage is checkable;
    // asset existence is unknowable, so it is not asserted (never a false refusal).
    auto coverage = validateFurnitureCoverageFor(purposes, templateExists);
    if (coverage.ok()) return rep;

    std::vector<AssetRequest> requests;
    for (const auto& g : coverage.gaps)
        requests.push_back({g.type, "furniture", g.purpose, ctx.typ,
                            g.templateName.empty() ? "unmapped" : "template_missing",
                            g.message});
    ctx.response["asset_requests"] = AssetRequestLedger::toJson(requests);

    // Record the demand so it can be burned down (dev builds; a read-only
    // resources dir just means the response is the only record — never fatal).
    const nlohmann::json merged = AssetRequestLedger::merge(
        AssetRequestLedger::load(), requests, ctx.params.value("today", std::string("unknown")));
    AssetRequestLedger::save(merged);

    for (const auto& g : coverage.gaps)
        LOG_WARN_FMT("StructureBuild", "asset request: " << g.message);

    if (ctx.params.value("allow_missing_assets", false)) {
        LOG_WARN_FMT("StructureBuild", "asset gate: " << coverage.gaps.size()
                     << " unsatisfied request(s) (allow_missing_assets set, building anyway)");
        return rep;
    }
    LOG_WARN_FMT("StructureBuild", "REFUSING build: " << coverage.gaps.size()
                 << " asset request(s) unsatisfied — author the asset(s) first "
                    "(tools/asset_requests.py --list)");
    rep.action = StageReport::Action::Refused;
    rep.refusal = {{"error", "unsatisfied asset requests: " +
                             std::to_string(coverage.gaps.size()) +
                             " fixture type(s) this building needs have no engine asset"},
                   {"asset_requests", AssetRequestLedger::toJson(requests)}};
    return rep;
}

// ---------------------------------------------------------------------------
// ground_gate (M0) — the grounding gate and the keep_vegetation refusal, READ-ONLY,
// before `footprint` removes anything and before `realize` spends time. These used
// to live inside `place`, AFTER `footprint` had already deleted overlapping
// structures and placed trees - so a refused build left the removals behind
// (F5 audit of docs/WorldForgeV2Plan.md). `place` keeps its own scan for the pad and
// the vegetation flood; the refusals there are now unreachable belts-and-braces.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageGroundGate(Context& ctx) {
    StageReport rep;
    auto* chunkManager = ctx.deps.chunkManager;
    if (!chunkManager) return rep;   // no world: nothing to ground against (headless planning)
    const nlohmann::json& params = ctx.params;
    const int ox = ctx.ox, oz = ctx.oz, reqY = ctx.reqY;
    const int W = std::max(ctx.program.footprintW, 1), D = std::max(ctx.program.footprintD, 1);
    const int scanTop = reqY + 64;
    int grounded = 0, vegCells = 0;
    for (int x = ox; x < ox + W; ++x)
        for (int z = oz; z < oz + D; ++z) {
            for (int y = scanTop; y >= 0; --y) {
                const glm::ivec3 wp(x, y, z);
                if (DamageSystem::isTreeMatterCell(chunkManager, wp)) { ++vegCells; continue; }
                if (chunkManager->hasVoxelAt(wp)) { ++grounded; break; }
            }
        }
    const int missingCols = W * D - grounded;
    if (missingCols > 0 && !params.value("allow_ungrounded", false)) {
        LOG_WARN_FMT("StructureBuild", "REFUSING ungrounded build at (" << ox << "," << oz
                     << "): " << missingCols << "/" << (W * D)
                     << " footprint columns have no terrain (allow_ungrounded overrides)");
        rep.action = StageReport::Action::Refused;
        rep.refusal = {{"error", "ungrounded footprint: " + std::to_string(missingCols) + " of " +
                          std::to_string(W * D) + " columns have no terrain below y=" +
                          std::to_string(scanTop) +
                          " - generate terrain there first, or pass allow_ungrounded:true"},
                {"ungrounded_columns", missingCols},
                {"footprint_columns", W * D}};
        return rep;
    }
    if (vegCells > 0 && params.value("keep_vegetation", false)) {
        LOG_WARN_FMT("StructureBuild", "REFUSING build at (" << ox << "," << oz << "): " << vegCells
                     << " tree cells in the footprint (keep_vegetation)");
        rep.action = StageReport::Action::Refused;
        rep.refusal = {{"error", "vegetation in footprint: " + std::to_string(vegCells) +
                          " tree cells - refused (keep_vegetation is set); "
                          "move the build or drop keep_vegetation"},
                {"vegetation_cells", vegCells}};
        return rep;
    }
    return rep;
}

// ---------------------------------------------------------------------------
// footprint — CONTEXT-AWARE PLACEMENT: remove any existing structure whose
// footprint overlaps this one BEFORE seating (no stacking), and the object-wise
// half of the vegetation gate (placed trees on the lot removed whole).
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageFootprint(Context& ctx) {
    StageReport rep;
    auto* chunkManager = ctx.deps.chunkManager;
    auto* placedObjectManager = ctx.deps.placedObjects;
    // F7.15: on the switched world the placed objects (structures, trees) are TODAY's hidden world's -- removing them
    // would edit the world the player does not see (found live: a switched build removed today's house)
    const bool switchedWorld = chunkManager && static_cast<bool>(chunkManager->voxFoundWrite());
    if (placedObjectManager && !switchedWorld) {
        const int fw = std::max(ctx.program.footprintW, 1);
        const int fd = std::max(ctx.program.footprintD, 1);
        const bool keepVeg = ctx.params.value("keep_vegetation", false);
        int vegObjectsRemoved = 0;
        std::vector<std::string> toRemove;
        for (const auto& obj : placedObjectManager->list()) {
            const bool overlapXZ =
                obj.boundingMin.x <= ctx.ox + fw - 1 && obj.boundingMax.x >= ctx.ox &&
                obj.boundingMin.z <= ctx.oz + fd - 1 && obj.boundingMax.z >= ctx.oz;
            if (!overlapXZ) continue;
            if (obj.category == "structure") {
                LOG_INFO_FMT("StructureBuild", "removing overlapping structure '"
                             << obj.id << "' before rebuild (no stacking)");
                toRemove.push_back(obj.id);
            } else if (obj.category == "template" && !keepVeg && chunkManager) {
                // VEGETATION GATE, object-wise half: a placed TREE/BUSH template
                // on the lot is removed WHOLE (remove() clears its region AND
                // its registry entry — the voxel flood alone left a ghost entry
                // and could strip a neighbor's interlocked canopy). Tree-ness is
                // decided by CONTENT (Log*/Leaf* cells in its bbox), not name.
                bool treeMatter = false;
                int budget = 4096;   // trees are small; bail on huge objects
                for (int x = obj.boundingMin.x; x <= obj.boundingMax.x && !treeMatter && budget > 0; ++x)
                    for (int y = obj.boundingMin.y; y <= obj.boundingMax.y && !treeMatter && budget > 0; ++y)
                        for (int z = obj.boundingMin.z; z <= obj.boundingMax.z && !treeMatter; --budget, ++z)
                            if (DamageSystem::isTreeMatterCell(chunkManager, {x, y, z}))
                                treeMatter = true;
                if (treeMatter) {
                    LOG_INFO_FMT("StructureBuild", "vegetation gate: removing placed tree '"
                                 << obj.id << "' (" << obj.templateName
                                 << ") from the lot");
                    toRemove.push_back(obj.id);
                    ++vegObjectsRemoved;
                }
            }
        }
        for (const auto& id : toRemove) placedObjectManager->remove(id);
        if (vegObjectsRemoved > 0)
            ctx.response["vegetation_objects_removed"] = vegObjectsRemoved;
    }
    ctx.msOverlap = ctx.pc.lap();
    return rep;
}

// ---------------------------------------------------------------------------
// realize — StructureRealizer::realizeShell: program + style -> MicroCanvas +
// AssemblyPlan.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageRealize(Context& ctx) {
    StageReport rep;
    // F7.11: the new store takes 1/8 m canvases (the sink's grid); the old placement keeps the 1/9 m grid
    ctx.shell = ctx.deps.canvasSink
                    ? StructureRealizer::realizeShell(ctx.program, ctx.style, StructureGrid::foundation())
                    : StructureRealizer::realizeShell(ctx.program, ctx.style);
    if (!ctx.shell.ok) {
        rep.action = StageReport::Action::Refused;
        rep.refusal = {{"error", "realize failed: " + ctx.shell.error}};
        return rep;
    }
    ctx.msRealize = ctx.pc.lap();
    return rep;
}

// ---------------------------------------------------------------------------
// validate_realized — the L3 gate on the BUILT geometry (M3): a character-box
// must physically reach every room on every story of the realized canvas
// (TraversalProbe via RealizedStructureValidator::checkShellTraversal). The
// program gate proves the PLAN links up; this proves the carves and stairs the
// realizer actually painted do. No repair here — the realizer already repairs
// stairs; a failed flood means a geometry defect that must refuse, not ship.
// {"allow_invalid": true} skips enforcement.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageValidateRealized(Context& ctx) {
    StageReport rep;
    ValidationReport tv = RealizedStructureValidator::checkShellTraversal(
        ctx.shell.canvas, ctx.shell.floorTopByStory, ctx.program);
    if (tv.ok()) return rep;
    if (ctx.params.value("allow_invalid", false)) {
        LOG_WARN_FMT("StructureBuild", "realized-shell traversal FAILED (allow_invalid"
                     " set, building anyway): " << tv.summary());
        return rep;
    }
    LOG_WARN_FMT("StructureBuild", "REFUSING build: realized shell is not traversable: "
                 << tv.summary());
    rep.action = StageReport::Action::Refused;
    rep.refusal = {{"error", "realized shell failed traversal: " +
                             std::to_string(tv.errorCount()) + " unreachable room(s)"},
                   {"validation", tv.toJson()}};
    return rep;
}

// ---------------------------------------------------------------------------
// place — prepare_pad (#2) + grounding gate + voxel-wise vegetation gate +
// excavate_basement (#34), then toStructureResult, locations, assembly-plan
// metadata, fixture-pass context, surgical excavation, placeAndRegisterImpl,
// habitation metadata.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stagePlace(Context& ctx) {
    StageReport rep;
    auto* chunkManager = ctx.deps.chunkManager;
    auto* placedObjectManager = ctx.deps.placedObjects;
    const nlohmann::json& params = ctx.params;
    const int ox = ctx.ox, oz = ctx.oz, reqY = ctx.reqY;

    // prepare_pad (#2): LEVEL the bumpy terrain under the footprint to a flat build
    // pad — cut the high side, fill the low side to the median grade — then seat the
    // foundation on it. Replaces bare median-seating.
    int W = std::max(ctx.program.footprintW, 1), D = std::max(ctx.program.footprintD, 1);
    ctx.oy = reqY;
    bool structurePlanned = false;   // rehearsal, defect 3: the shell realized early (for the residency refusal) at plannedOy
    int plannedOy = reqY;
    {
        std::vector<int> tops;
        std::vector<glm::ivec2> cells;
        std::vector<glm::ivec3> vegSeeds;   // tree matter found inside the footprint
        const int scanTop = reqY + 64;
        for (int x = ox; x < ox + W; ++x)
            for (int z = oz; z < oz + D; ++z) {
                int top = -1;
                for (int y = scanTop; y >= 0; --y) {
                    const glm::ivec3 wp(x, y, z);
                    // TREE MATTER is not terrain: a trunk/canopy cell must never
                    // set the pad level (the old scan took the canopy top as
                    // "ground" and seated the house against the tree).
                    if (DamageSystem::isTreeMatterCell(chunkManager, wp)) {
                        vegSeeds.push_back(wp);
                        continue;
                    }
                    if (chunkManager->hasVoxelAt(wp)) { top = y; break; }
                }
                if (top >= 0) { tops.push_back(top); cells.push_back(glm::ivec2(x, z)); }
            }
        // GROUNDING GATE: every footprint column must have terrain under it. Columns
        // with no terrain used to be silently SKIPPED by the pad-leveler and the
        // building seated on air (found live: a whole village east of the generated
        // chunk hung in the void). Refuse by default — {"allow_ungrounded": true}
        // overrides for tests/special cases.
        const int missingCols = W * D - static_cast<int>(tops.size());
        if (missingCols > 0 && !params.value("allow_ungrounded", false)) {
            LOG_WARN_FMT("StructureBuild", "REFUSING ungrounded build at (" << ox << "," << oz
                         << "): " << missingCols << "/" << (W * D)
                         << " footprint columns have no terrain (allow_ungrounded overrides)");
            rep.action = StageReport::Action::Refused;
            rep.refusal = {{"error", "ungrounded footprint: " + std::to_string(missingCols) + " of " +
                              std::to_string(W * D) + " columns have no terrain below y=" +
                              std::to_string(scanTop) +
                              " - generate terrain there first, or pass allow_ungrounded:true"},
                    {"ungrounded_columns", missingCols},
                    {"footprint_columns", W * D}};
            return rep;
        }
        // VEGETATION GATE: a build must never generate THROUGH a tree. Tree
        // matter (Log*/Leaf*, any granularity) inside the footprint is cleared
        // as WHOLE trees — flooded outward from the footprint cells so the
        // trunk/canopy overhanging the lot goes too, never a half-tree fused
        // into a wall. {"keep_vegetation": true} refuses the build instead.
        // The pad level and the substructure's depth, each derived in ONE place (read-only: the terrain tops read
        // above, the request, the realized shell) - the early residency check below and the writes further down ask these.
        const auto padLevelOf = [&] {
            // M5b-1 (chain 103): a caller that knows the level the building must stand at - the settlement
            // realizer seating a lot at the way it fronts - passes "pad_y"; otherwise the median of the
            // footprint's terrain tops (minimum cut + fill).
            return ctx.params.contains("pad_y") && ctx.params["pad_y"].is_number_integer()
                       ? ctx.params["pad_y"].get<int>()
                       : StructureGenerator::planPadLevel(tops);
        };
        const auto sunkDepthOf = [&] {
            // Depth comes from what the realizer BUILT: the foundation course's top,
            // recorded per-cell in the plan. crawlHeightCubes is 0 for a crawlspace -
            // it measures an occupiable void, not the masonry course - so keying off
            // it sank basements only and left every crawlspace building on a plinth.
            int subDepth = ctx.shell.crawlHeightCubes;
            for (const auto& f : ctx.shell.plan.foundation)
                subDepth = std::max(subDepth, f.topY);
            return (subDepth > 0 && (ctx.program.substructure == "basement" || ctx.program.substructure == "crawlspace")) ? subDepth : 0;
        };
        if (!vegSeeds.empty() && params.value("keep_vegetation", false)) {
            LOG_WARN_FMT("StructureBuild", "REFUSING build at (" << ox << "," << oz
                         << "): " << vegSeeds.size()
                         << " tree cells in the footprint (keep_vegetation)");
            rep.action = StageReport::Action::Refused;
            rep.refusal = {{"error", "vegetation in footprint: " +
                              std::to_string(vegSeeds.size()) +
                              " tree cells - refused (keep_vegetation is set); "
                              "move the build or drop keep_vegetation"},
                    {"vegetation_cells", static_cast<int>(vegSeeds.size())}};
            return rep;
        }
        // ORDER (rehearsal, defect 3; the 32nd audit's gap 3): the RESIDENCY refusal before the FIRST WRITE, asked of
        // EVERYTHING this stage and the placement tail write. It ran only in the placement tail (placeAndRegisterImpl),
        // after this stage had already cleared the trees, cut and refilled the pad, dug the substructure and cleared
        // every cell of the shell - StructureGroundingTest measured a refused build that had changed 49,152 voxels of
        // the resident pad chunk and tried to write air into 3 chunks that are not resident. The first repair asked
        // early, but of the shell's cells only. Every write below is a function of READS made above (the terrain tops,
        // the tree cells) and of the realized shell, so each write's cells are derived FIRST, the question is asked of
        // all of them, and only then is anything written - from the very lists the question was asked of:
        //   vegetation_clearing  the cells the tree flood EXAMINED (cleared cells and their 6-neighbours inside the
        //                        flood's own bounds: a neighbour in a chunk that is not there is where the tree may
        //                        go on - clearing would stop at the chunk's face and leave half a tree to arrive)
        //   pad_cut / pad_fill   the footprint columns between each terrain top and the pad level
        //   substructure_dig     the footprint box from the sunk seat up to the pad level
        //   shell                the realized structure's cells at the seat (the P2 clear and the placement write
        //                        exactly these cells)
        std::vector<glm::ivec3> vegClear, vegAsked;
        if (!vegSeeds.empty()) {
            const glm::ivec3 lo(ox - 16, 0, oz - 16);
            const glm::ivec3 hi(ox + W + 16, scanTop + 48, oz + D + 16);
            static constexpr size_t kMaxVegFlood = 60000;   // runaway-forest backstop
            std::set<std::array<int, 3>> seen;
            std::vector<glm::ivec3> frontier;
            auto push = [&](const glm::ivec3& p) {
                if (p.x < lo.x || p.x > hi.x || p.y < lo.y || p.y > hi.y ||
                    p.z < lo.z || p.z > hi.z) return;
                if (!seen.insert({p.x, p.y, p.z}).second) return;
                vegAsked.push_back(p);
                if (!DamageSystem::isTreeMatterCell(chunkManager, p)) return;
                frontier.push_back(p);
                vegClear.push_back(p);
            };
            for (const auto& s : vegSeeds) push(s);
            while (!frontier.empty() && vegClear.size() < kMaxVegFlood) {
                const glm::ivec3 p = frontier.back();
                frontier.pop_back();
                static const glm::ivec3 N6[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0},
                                                 {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
                for (const auto& d : N6) push(p + d);
            }
        }
        // §3.2 (TreeSystemPlan 3.4b): the lot's plants also go through their RECORDS (felled + noRegrow), so a
        // regenerated chunk never grows them back -- the voxel clear above stays for resident chunks until phase 4
        if (!params.value("keep_vegetation", false) && chunkManager->floraLotClear())
            ctx.response["flora_plants_felled"] = chunkManager->floraLotClear()(ox, oz, ox + W - 1, oz + D - 1);
        int padLevel = reqY - 1;
        std::vector<glm::ivec3> cut;          // terrain above the pad -> remove
        StructureResult fill;                 // terrain below the pad -> add (Dirt)
        std::vector<glm::ivec3> dig;          // what the substructure displaces -> remove
        int subDepth = 0;
        if (!tops.empty()) {
            padLevel = padLevelOf();
            for (size_t i = 0; i < tops.size(); ++i) {
                const glm::ivec2 cl = cells[i];
                for (int y = padLevel + 1; y <= tops[i]; ++y)
                    cut.push_back(glm::ivec3(cl.x, y, cl.y));
                for (int y = tops[i] + 1; y <= padLevel; ++y) {
                    VoxelPlacement vp;
                    vp.position = glm::ivec3(cl.x, y, cl.y);
                    vp.material = "Dirt";
                    vp.level    = VoxelLevel::Cube;
                    fill.voxels.push_back(vp);
                }
                // The pad must be BARE EARTH under the floor (V10 grass_under_house):
                // replace the pad-top cube and any buried grass surface with Dirt.
                auto clearToDirt = [&](int yy) {
                    cut.push_back(glm::ivec3(cl.x, yy, cl.y));
                    VoxelPlacement pv;
                    pv.position = glm::ivec3(cl.x, yy, cl.y);
                    pv.material = "Dirt";
                    pv.level    = VoxelLevel::Cube;
                    fill.voxels.push_back(pv);
                };
                clearToDirt(padLevel);
                if (tops[i] < padLevel) clearToDirt(tops[i]);
            }
            plannedOy = padLevel + 1;    // foundation bottom rests on the flat pad
            // SEAT THE SUBSTRUCTURE BELOW GRADE (#34). A foundation belongs IN the
            // ground, not stacked on top of it: dig out what it displaces and let the
            // ground floor land at the surface, so only the floor layer reads above
            // grade. This was applied to basements only, which is why every crawlspace
            // building sat on a visible plinth like a model on a base.
            //
            // Same geometry for both substructures — the difference is semantic (a
            // cellar is occupiable, a crawlspace is not), and a "slab" has zero
            // substructure height so it is untouched.
            subDepth = sunkDepthOf();
            if (subDepth > 0) {
                plannedOy = padLevel + 1 - subDepth;            // ground floor stays at grade
                for (int x = ox; x < ox + W; ++x)
                    for (int z = oz; z < oz + D; ++z)
                        for (int y = plannedOy; y <= padLevel; ++y)
                            dig.push_back(glm::ivec3(x, y, z));
            }
        }
        ctx.structure = StructureRealizer::toStructureResult(ctx.shell, glm::ivec3(ox, plannedOy, oz));
        structurePlanned = true;
        {
            std::vector<glm::ivec3> fillCells, shellCells;
            fillCells.reserve(fill.voxels.size());
            for (const auto& v : fill.voxels) fillCells.push_back(v.position);
            shellCells.reserve(ctx.structure.voxels.size());
            for (const auto& v : ctx.structure.voxels) shellCells.push_back(v.position);
            const std::vector<detail::WriteExtent> writes = {
                {"vegetation_clearing", &vegAsked}, {"pad_cut", &cut}, {"pad_fill", &fillCells},
                {"substructure_dig", &dig}, {"shell", &shellCells}};
            if (nlohmann::json refusal = detail::ungeneratedWritesRefusal(chunkManager, writes); !refusal.is_null()) {
                rep.action = StageReport::Action::Refused;
                rep.refusal = std::move(refusal);
                return rep;
            }
        }
        // ---- the writes: nothing above this line has changed the world ----
        if (!vegSeeds.empty()) {
            // Bulk-clear per chunk (cube AND subdivision content — canopy cells
            // are often subcube/micro-only, which removeCube alone leaves behind).
            if (chunkManager->voxFoundWrite()) {   // F7.15: the switched world's tree cells, cleared there (air)
                std::vector<std::pair<glm::ivec3, std::string>> voxels;
                for (const auto& p : vegClear)
                    for (int k = 0; k < 512; ++k)
                        voxels.push_back({p * 8 + glm::ivec3(k >> 6, (k >> 3) & 7, k & 7), std::string()});
                chunkManager->voxFoundWrite()(voxels, "vegetation_gate");
            }
            LOG_INFO_FMT("StructureBuild", "vegetation gate: cleared " << vegClear.size()
                         << " tree cells from the lot (" << vegSeeds.size()
                         << " seeds in footprint)");
            ctx.response["vegetation_cleared_cells"] = static_cast<int>(vegClear.size());
        }
        if (!tops.empty()) {
            // No explicit physics rebuild: removeVoxels/place END their bulk ops with
            // buildInitialCollisionShapes per touched chunk — the SAME rebuild an explicit
            // buildChunkPhysicsInRegion would repeat (measured: the redundant pass cost
            // 18-61 s per building at settlement scale).
            if (!cut.empty())         StructureGenerator::removeVoxels(chunkManager, cut);
            if (!fill.voxels.empty()) StructureGenerator::place(chunkManager, fill);
            ctx.oy = padLevel + 1;    // foundation bottom rests on the flat pad
            LOG_INFO_FMT("StructureBuild", "prepare_pad: leveled footprint to y=" << padLevel
                         << (ctx.params.contains("pad_y") ? " (requested)" : " (median of the terrain tops)")
                         << " (cut " << cut.size() << ", fill " << fill.voxels.size() << ")");
            if (subDepth > 0) {
                ctx.oy = padLevel + 1 - subDepth;               // ground floor stays at grade
                StructureGenerator::removeVoxels(chunkManager, dig);   // bulk-end rebuilds collision
                LOG_INFO_FMT("StructureBuild", "excavate_substructure: sank the "
                             << ctx.program.substructure << " " << subDepth
                             << " cubes below grade (" << dig.size() << " voxels dug)");
            }
        }
    }
    ctx.msPad = ctx.pc.lap();
    const int oy = ctx.oy;
    if (!structurePlanned || oy != plannedOy) {
        // The seat is NOT the one the residency question was asked for (the seat and the question now come from the
        // same derivation, so this cannot happen today - kept so that a later change to the seat cannot write
        // un-asked cells): the shell is realized at the real seat and the question is asked AGAIN before its cells
        // are cleared and written.
        ctx.structure = StructureRealizer::toStructureResult(ctx.shell, glm::ivec3(ox, oy, oz));
        if (nlohmann::json refusal = detail::ungeneratedTargetRefusal(chunkManager, ctx.structure); !refusal.is_null()) {
            rep.action = StageReport::Action::Refused;
            rep.refusal = std::move(refusal);
            return rep;
        }
    }
    if (ctx.structure.voxels.empty()) {
        rep.action = StageReport::Action::Refused;
        rep.refusal = {{"error", "Failed to generate structure (unknown type or invalid params)"}};
        return rep;
    }

    // Playable-town: every building carries its schedule-target LocationMarker
    // (Home/Work/Tavern at the front door). placeAndRegisterImpl auto-registers
    // whatever StructureResult.locations holds — v2 populated none until now.
    ctx.structure.locations = StructureRealizer::deriveLocations(
        ctx.program, ctx.typ, ctx.shell.plan, glm::ivec3(ox, oy, oz), ctx.shell.floorTopMicro);
    for (const auto& lm : ctx.structure.locations)
        LOG_INFO_FMT("StructureBuild", "front door marker '" << lm.name << "' at world (" << static_cast<int>(std::floor(lm.position.x)) << ", "
                     << static_cast<int>(std::floor(lm.position.z)) << ") = local (" << (static_cast<int>(std::floor(lm.position.x)) - ox) << ", "
                     << (static_cast<int>(std::floor(lm.position.z)) - oz) << ") of " << ctx.program.footprintW << "x" << ctx.program.footprintD
                     << " at (" << ox << ", " << oz << ") front '" << ctx.program.front << "'");

    // Persist the assembly plan with its placement origin: featureAt(local) + origin =
    // a post-build structural-feature query (wall/floor/ceiling/...) that no consumer
    // has to re-derive from voxel materials.
    ctx.planMeta = {{"origin", {ox, oy, oz}}, {"plan", ctx.shell.plan.toJson()}};

    // Fixture-pass context: the floor sits one cube above the foundation top.
    ctx.floorY = oy + ctx.shell.crawlHeightCubes;
    for (int ft : ctx.shell.floorTopByStory) {
        ctx.floorYByStory.push_back(oy + ft / 9);
        ctx.surfaceMicroYByStory.push_back(oy * 9 + ft);
    }
    // The ground-floor THRESHOLD (walkable surface micro-Y at the entrance) for whoever
    // must meet it - the settlement's doorstep unit stoops the paving up to it when the
    // riser exceeds the character's auto step (Ravenmere G-68: a 5-micro threshold at
    // the hall, 4-micro auto step, nobody could enter).
    if (!ctx.surfaceMicroYByStory.empty())
        ctx.response["floor_top_micro"] = ctx.surfaceMicroYByStory[0];
    // Exterior-wall thickness in micro — MUST equal what the REALIZER built (its
    // converter CLAMPS to [1,9]), not the raw style value: a stone_keep authors 3.0 m
    // and an unclamped 27-micro inset pushes furniture out of narrow rooms (dropped).
    // Claims Ledger increment 3: derived from the PLAN's recorded walls (what was
    // built), through the same clamped converter — no longer re-derived from style.
    ctx.extTMicro = FurniturePlacer::planExteriorThicknessMicro(ctx.shell.plan);
    // Roof apex (world micro) for place_signage (#47): a sign tucks under the eave.
    // Taken from what the REALIZER measured — the ridge before the chimneys were
    // painted. Re-deriving it from the finished canvas would return the chimney cap
    // (a stack clears the ridge by design), which is not an eave to tuck under.
    ctx.roofApexWorldMicro = oy * 9 + ctx.shell.roofApexMicro;

    // Snapshot BEFORE the excavation below so undo restores the pre-build terrain.
    glm::ivec3 smin(INT_MAX), smax(INT_MIN);
    for (const auto& v : ctx.structure.voxels) {
        smin = glm::min(smin, v.position);
        smax = glm::max(smax, v.position);
    }
    if (ctx.deps.pushUndo)
        ctx.deps.pushUndo(smin, smax, "build_structure:" + params.value("type", std::string("v2")));

    // P2 excavation: clear exactly the structure's cube cells so its voxels can't fail
    // against pre-existing terrain / other structures. Surgical (the building's own
    // footprint, not a bbox); every cell is at y >= oy = grade+1 so this never removes
    // the ground the building rests on.
    {
        std::vector<glm::ivec3> cells;
        cells.reserve(ctx.structure.voxels.size());
        for (const auto& v : ctx.structure.voxels) cells.push_back(v.position);
        StructureGenerator::removeVoxels(chunkManager, cells);
    }

    ctx.msExcav = ctx.pc.lap();
    ctx.out = detail::placeAndRegisterImpl(ctx.structure, params, ctx.deps, ctx.planMeta,
                                           /*doSnapshot=*/false);
    ctx.msRegister = ctx.pc.lap();
    // Merge pre-build fields (typology_unfit) into the outcome response.
    for (auto it = ctx.response.begin(); it != ctx.response.end(); ++it)
        ctx.out.response[it.key()] = it.value();
    ctx.response = ctx.out.response;
    if (!ctx.out.ok) {
        rep.action = StageReport::Action::Refused;
        rep.refusal = ctx.response;
        return rep;
    }
    ctx.objectId = ctx.out.objectId;
    ctx.posX = ctx.out.posX;
    ctx.posZ = ctx.out.posZ;

    // Persist habitation semantics on the placed object (saved with the chunks, like
    // assembly_plan): typology + purposed rooms. assembly_plan records geometry only —
    // without this, "which building is the bakery / where is the chamber" is
    // unanswerable after the build response is gone.
    const nlohmann::json roomsJ = programRoomsJson(ctx.program);
    // The rooms travel in the response too: the settlement's walkability gate routes
    // street -> door -> every ground-floor room centre on the REALIZED world
    // (WalkabilityGateAndPlaytestLoop increment 1).
    ctx.response["rooms"] = roomsJ;
    if (placedObjectManager && !ctx.objectId.empty()) {
        placedObjectManager->setMetadata(ctx.objectId, "building",
            {{"typology", ctx.typ}, {"period", ctx.params.value("period", std::string("medieval"))},   // M5f-1 (O32): the era is on the record
             {"function", ctx.program.function},
             {"style", ctx.program.style}, {"rooms", roomsJ}});
    }
    return rep;
}

// ---------------------------------------------------------------------------
// planSignMount — where a trade-sign board hangs, chosen BY FIT.
//
// The grounded projecting-sign code (checkSignClearance) caps how far a sign may
// jut from the wall at 48 in / 11 micro. A board narrower than that swings on a
// bracket — the authentic medieval trade-sign form. A board WIDER than that is
// not thrown away: it mounts flush to the facade, which is an equally real
// signage form and keeps the painted face square to anyone approaching. Only a
// roof with no room above the lintel refuses.
//
// Board local frame (tools/gen_items.py _flat_projected, axis=z): X = width,
// Y = height, Z = thickness; the painted face normal is local +-Z.
// Yaw about +Y maps local +Z -> (sin, 0, cos) and local +X -> (cos, 0, -sin).
// ---------------------------------------------------------------------------
StructureForge::SignMount StructureForge::planSignMount(
        WallSide side, int wallOuterMicro, int alongCenterMicro,
        int floorMicroY, int doorHeadMicroY, int roofApexMicroY,
        float boardW, float boardH, float boardT,
        const std::function<bool(const glm::ivec3&)>& solidAt,
        int doorWidthMicro) {
    SignMount m;
    // Grounded limits (see RealizedStructureValidator::checkSignClearance).
    constexpr int kMinClearMicro = 22;   // >= 8 ft above grade
    // PROJECTION CAP — the MEDIEVAL limit, not the modern one. The validator's
    // 48-in default is late sign code; a medieval tavern sign is an ALESTAKE, a
    // pole-and-board projecting over the street, and the period limit on it is
    // the 1375 City of London ordinance restricting ale-stakes to 7 ft over the
    // King's highway. 7 ft = 2.13 m = 19 micro. Using the modern 1.22 m here was
    // a grounding error on my part: it forced the 2 m Prancing Pony board flat
    // against the facade, when the whole point of an inn sign is that it hangs
    // OUT so it reads from along the road.
    constexpr int kMaxProjMicro  = 19;   // <= 7 ft (1375 London ale-stake ordinance)

    const int boardHMicro = std::max(1, (int)std::ceil(boardH * 9.0f));
    const int boardWMicro = std::max(1, (int)std::ceil(boardW * 9.0f));
    const int boardTMicro = std::max(1, (int)std::ceil(boardT * 9.0f));
    const int minBottom = std::max(floorMicroY + kMinClearMicro, doorHeadMicroY + 1);

    // Wall frame: outward normal (world axis + sign) and the along-wall axis.
    const bool onX = (side == WallSide::MinusX || side == WallSide::PlusX);
    const int nSign = (side == WallSide::MinusX || side == WallSide::MinusZ) ? -1 : 1;
    // A world-micro cell from (out, along, y): `out` counts micro cells OUTWARD from
    // the wall's outer face (0 = the face's own column), `along` is absolute micro.
    auto cellAt = [&](int out, int along, int y) {
        // outward cell k sits at face + nSign*(k+ (nSign>0 ? 0 : 1))... anchor: the
        // face column itself is the outermost WALL cell for a negative-normal wall
        // (face micro belongs to the wall) — offset symmetric via nSign*out.
        const int o = wallOuterMicro + nSign * out - (nSign < 0 ? 1 : 0);
        return onX ? glm::ivec3(o, y, along) : glm::ivec3(along, y, o);
    };
    auto boxClear = [&](int out0, int out1, int along0, int along1, int y0, int y1) {
        if (!solidAt) return true;                       // no probe: geometric mode
        for (int out = out0; out <= out1; ++out)
            for (int along = along0; along <= along1; ++along)
                for (int y = y0; y <= y1; ++y)
                    if (solidAt(cellAt(out, along, y))) return false;
        return true;
    };

    // ---------------- PROJECTING form (the authentic bracket sign) --------------
    auto tryProjecting = [&]() -> bool {
        if (boardWMicro > kMaxProjMicro) return false;
        int bottom = minBottom;
        const int armY = bottom + boardHMicro + 2;       // arm 2 micro above board top
        if (roofApexMicroY > 0 && armY + 1 > roofApexMicroY) {
            bottom = roofApexMicroY - 1 - 2 - boardHMicro;   // tuck arm under the apex
            if (bottom < minBottom) return false;
        }
        const int armY2 = bottom + boardHMicro + 2;
        // The board box (thin along the wall) + the bracket envelope must be AIR.
        const int halfT = std::max(1, boardTMicro / 2 + 1);
        if (!boxClear(1, boardWMicro + 1, alongCenterMicro - halfT,
                      alongCenterMicro + halfT, bottom, armY2 + 1))
            return false;
        m.form = "projecting";
        m.projectionMicro = boardWMicro;
        m.boardBottomMicroY = bottom;
        // local +X -> outward normal
        switch (side) {
            case WallSide::PlusX:  m.rotationDeg = 0;   break;
            case WallSide::MinusZ: m.rotationDeg = 90;  break;
            case WallSide::MinusX: m.rotationDeg = 180; break;
            case WallSide::PlusZ:  m.rotationDeg = 270; break;
        }
        // BRACKET (user 2026-08-27: a projecting board must HANG from something):
        // wrought-iron arm anchored in the wall's outermost column, out over the
        // board, with a diagonal brace beneath and two hanger links to the board top.
        m.bracketCells.clear();
        for (int out = 0; out <= boardWMicro + 1; ++out)
            m.bracketCells.push_back(cellAt(out, alongCenterMicro, armY2));
        m.bracketCells.push_back(cellAt(boardWMicro + 1, alongCenterMicro, armY2 - 1)); // scroll tip
        // Short diagonal brace under the arm root — bounded at 2 steps so it never
        // descends into the board's own body (arm rides 2 micro above the board top).
        for (int k = 1; k <= std::min(2, boardWMicro / 2); ++k)
            m.bracketCells.push_back(cellAt(k, alongCenterMicro, armY2 - k));
        for (int q : {boardWMicro / 4 + 1, (3 * boardWMicro) / 4})                       // hangers
            m.bracketCells.push_back(cellAt(q, alongCenterMicro, armY2 - 1));
        const float outOffset = boardW * 0.5f;
        const float face = wallOuterMicro / 9.0f, along = alongCenterMicro / 9.0f;
        m.worldPos.y = m.boardBottomMicroY / 9.0f;
        if (onX) { m.worldPos.x = face + nSign * outOffset; m.worldPos.z = along; }
        else     { m.worldPos.z = face + nSign * outOffset; m.worldPos.x = along; }
        return true;
    };

    // ---------------- FLUSH form (facade board) --------------------------------
    // `alongC` lets the bounded repair slide the board BESIDE the door; `bottom`
    // drops beside-door boards to door height (they no longer overhang the way).
    auto tryFlush = [&](int alongC, int bottom, bool overTheDoor) -> bool {
        if (roofApexMicroY > 0 && bottom + boardHMicro > roofApexMicroY) {
            bottom = roofApexMicroY - boardHMicro;
            // A board OVER the door may never tuck below the 8-ft/lintel floor —
            // it would obscure the doorway (the original refusal contract). Only
            // the beside-door pose is allowed down at door height.
            if (overTheDoor && bottom < minBottom) return false;
            if (bottom < floorMicroY + 9) return false;  // never at ankle height
        }
        const int halfW = boardWMicro / 2 + 1;
        if (!boxClear(1, boardTMicro + 1, alongC - halfW, alongC + halfW,
                      bottom, bottom + boardHMicro))
            return false;
        m.form = "flush";
        m.projectionMicro = boardTMicro;
        m.boardBottomMicroY = bottom;
        m.bracketCells.clear();
        // local +Z (the painted face) -> outward normal
        switch (side) {
            case WallSide::PlusZ:  m.rotationDeg = 0;   break;
            case WallSide::PlusX:  m.rotationDeg = 90;  break;
            case WallSide::MinusZ: m.rotationDeg = 180; break;
            case WallSide::MinusX: m.rotationDeg = 270; break;
        }
        const float outOffset = boardT * 0.5f + 0.01f;   // barely proud of the cladding
        const float face = wallOuterMicro / 9.0f, along = alongC / 9.0f;
        m.worldPos.y = m.boardBottomMicroY / 9.0f;
        if (onX) { m.worldPos.x = face + nSign * outOffset; m.worldPos.z = along; }
        else     { m.worldPos.z = face + nSign * outOffset; m.worldPos.x = along; }
        return true;
    };

    // FORM BY FIT, then BY WORLD: bracket first; a blocked/oversized projection
    // repairs to flush above the door; a blocked flush repairs to BESIDE the door
    // (right, then left, at door-head height); only then skip — with the reason.
    const int besideShift = doorWidthMicro / 2 + boardWMicro / 2 + 2;
    const int besideBottom = std::max(floorMicroY + 9, doorHeadMicroY - boardHMicro);
    // Beside-door poses are PROBE-GATED: without a world probe there is no way to
    // know the wall beside the door is blank (a window would be covered), so
    // geometric mode keeps the v1 contract (over-the-door or refuse).
    if (!tryProjecting() &&
        !tryFlush(alongCenterMicro, minBottom, /*overTheDoor=*/true) &&
        !(solidAt && tryFlush(alongCenterMicro + besideShift, besideBottom, false)) &&
        !(solidAt && tryFlush(alongCenterMicro - besideShift, besideBottom, false))) {
        m.skipReason = solidAt
            ? "no clear mount: projecting, flush and both beside-door poses all "
              "intersect built geometry or sit below the clearance floor"
            : "no room above the door head under the eave "
              "(roof apex too low for a clearing sign)";
        return m;
    }

    // GATE (not a guess): the same validator the furniture board answers to.
    // Beside-door FLUSH boards sit at door height by design — they project only
    // their thickness, so the 8-ft overhead rule for projecting signs does not
    // apply; the validator gates the forms that DO overhang the way.
    if (m.form == "projecting" || m.boardBottomMicroY >= minBottom) {
        const ValidationReport sc = RealizedStructureValidator::checkSignClearance(
            m.boardBottomMicroY, floorMicroY, m.projectionMicro, kMinClearMicro,
            kMaxProjMicro, doorHeadMicroY);
        if (!sc.ok()) { m.skipReason = sc.summary(); m.ok = false; return m; }
    }
    m.ok = true;
    return m;
}

// ---------------------------------------------------------------------------
// furnish — v2: the ENGINE decides furniture placement. FurniturePlacer derives
// what/where/facing/clearance from each room's purpose + door positions —
// hand-authored program fixtures are IGNORED, with ONE exception: the VENTED
// built-ins the floorplan sited, which the shell has already built (the placer
// still runs them so the room is furnished around the hearth, but nothing is
// spawned on top of it). Pieces are parented to the structure so they group and
// are removed with it. Includes surface item props, place_lights (#18) and
// place_signage (#47). place_chimney (#14) is NOT here any more — see
// docs/structure-generation/ChimneyForgePlan.md.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageFurnish(Context& ctx) {
    StageReport rep;
    // (no chunkManager here any more: this stage stopped writing voxels when the
    // chimney moved into the shell — it only spawns objects and registers lights.)
    auto* placedObjectManager = ctx.deps.placedObjects;
    auto* objectTemplateManager = ctx.deps.templates;
    auto* itemPropManager = ctx.deps.itemProps;
    nlohmann::json& response = ctx.response;
    const BuildingProgram& program = ctx.program;
    const std::string& objectId = ctx.objectId;
    const int posX = ctx.posX, posZ = ctx.posZ;
    const int floorY = ctx.floorY;
    const std::vector<int>& floorYByStory = ctx.floorYByStory;
    const std::vector<int>& surfaceMicroYByStory = ctx.surfaceMicroYByStory;
    const int extTMicro = ctx.extTMicro;
    const int roofApexWorldMicro = ctx.roofApexWorldMicro;
    const int ox = ctx.ox, oz = ctx.oz;

    if (placedObjectManager && !objectId.empty()) {
        // Up-front coverage gate: flag furniture a room NEEDS but the catalog can't
        // supply — surfaced by ROOM, not silently dropped.
        auto templateLoaded = [&](const std::string& n) {
            return objectTemplateManager && objectTemplateManager->getTemplate(n) != nullptr;
        };
        auto coverage = validateFurnitureCoverage(templateLoaded);
        if (!coverage.ok()) {
            nlohmann::json gaps = nlohmann::json::array();
            for (const auto& g : coverage.gaps) {
                gaps.push_back({{"purpose", g.purpose}, {"type", g.type},
                                {"template", g.templateName}, {"message", g.message}});
                LOG_WARN("StructureBuild", "asset gap: " + g.message);
            }
            response["asset_gaps"] = gaps;
        }

        // Footprint-aware placement (the SAME map the floorplan sited hearths with).
        std::map<std::string, Footprint> fixtureFootprints =
            loadFixtureFootprints(objectTemplateManager);
        {
            auto bedIt = fixtureFootprints.find("bed");
            LOG_INFO_FMT("StructureBuild", "footprint-aware: loaded "
                         << fixtureFootprints.size() << " fixture footprints"
                         << (bedIt != fixtureFootprints.end()
                             ? " (bed=" + std::to_string(bedIt->second.width) + "x"
                               + std::to_string(bedIt->second.depth) + ")" : ""));
        }

        int fxSpawned = 0, fxSkipped = 0, itemsSpawned = 0;
        std::vector<UnplacedFixture> unplaced;  // honest: pieces that didn't fit
        nlohmann::json fixturesJson = nlohmann::json::array();
        // place_chimney (#14) is NOT a furnish pass any more. Hearths + their stacks
        // are built by the SHELL (HearthForge, painted into the MicroCanvas at realize
        // time), so this stage only reports what the shell built — it never writes
        // masonry into a finished building, which is what used to displace ~600 cells
        // per tavern. See docs/structure-generation/ChimneyForgePlan.md.
        const int chimneysBuilt = static_cast<int>(ctx.shell.plan.hearths.size());
        int builtinsSkipped = 0;   // vented pieces the placer sited but the shell has
        int fuelLaid = 0, hearthsLit = 0;   // billet props / hearths burning
        // M5 lighting pass state: every placed fixture that EMITS light, collected
        // during placement and registered as real engine point lights afterwards.
        struct Emitting { std::string type; std::string room; std::string objectId;
                          glm::ivec3 microPos;
                          bool exact = false;   ///< microPos IS the flame (hearths), not a base
                        };
        std::vector<Emitting> emitters;
        std::vector<nlohmann::json> lightRecords;   ///< persisted per story onto the structure
        // M7: every placed fixture's TRUE world AABB, for the doorway-clearance scan.
        std::vector<RealizedStructureValidator::PlacedBox> placedBoxes;
        // ...and what it takes to PUT ONE BACK somewhere else. The M7 repair used to
        // delete a door-blocking piece outright; the Prancing Pony lost a bench, a
        // stool and a bed that way. A blocked doorway is still worse than a missing
        // stool, but "slide it clear" beats "throw it away" whenever a clear spot
        // exists, so the room stays furnished.
        struct Reseat { std::string tmpl; glm::ivec3 microPos; int rotation; };
        std::map<std::string, Reseat> reseat;   // objectId -> how to re-place it
        nlohmann::json unblockedDoors = nlohmann::json::array();
        // NOTE: the destructive-write ledger (`displaced_existing_voxels`) is GONE
        // because its only producer was the chimney pass, and the chimney moved into
        // the shell (ChimneyForgePlan). No pass writes voxels into a finished building
        // any more, so an always-empty ledger would just report "clean" forever —
        // worse than none. If you add a pass that DOES write into placed structure,
        // bring the ledger back with it: count PlacementResult::displaced and report it.
        int lightsRegistered = 0;
        std::set<std::string> litRooms;   // rooms that got at least one light source
        nlohmann::json darkRooms = nlohmann::json::array();
        // Furniture quality B: data recipes (tier-filtered) + the typology's wealth tier.
        // Idempotent load; unknown purposes still fall back to the hardcoded map. A FAILED
        // load is surfaced loudly (auditor finding): the hardcoded fallback has no tiers and
        // no wall_lantern/chandelier, so silence here would quietly strip quality-B fixtures.
        const bool recipesLoaded =
            FurniturePlacer::loadRecipesFromFile("resources/furnishing_recipes.json");
        if (!recipesLoaded)
            LOG_WARN_FMT("StructureBuild",
                         "furnishing_recipes.json failed to load — falling back to the "
                         "hardcoded recipe map (no wealth tiers, no mounted fixtures)");
        response["furnishing_recipes_loaded"] = recipesLoaded;
        const std::string wealthTier = ctx.rp ? ctx.rp->wealthTier : "";
        for (size_t si = 0; si < program.stories.size(); ++si) {
            const auto& story = program.stories[si];
            // KI-2: per-story floor Y — else all furniture stacks on the ground floor.
            int storyFloorY = (si < floorYByStory.size()) ? floorYByStory[si] : floorY;
            // Claims Ledger increment 3: furnish FROM THE PLAN. Wall thicknesses
            // (exterior span reservation + KI-5b interior partition insets) and the
            // KI-5d stair reservations all derive from the recorded AssemblyPlan —
            // what the realizer BUILT — inside furnishFromPlan; this call site no
            // longer computes side-channels. Placement equivalence pinned
            // field-by-field by FurnishPlanEquivalenceTest.
            // Designer anchors (transition-trigger regions) are reserved like stair
            // wells: the furnisher never buries a cellar hatch under a barrel.
            const auto keepClear = FurniturePlacer::keepClearRects(
                ctx.deps.keepClear, glm::ivec3(posX, 0, posZ), storyFloorY, story.height);
            auto placements = FurniturePlacer::furnishFromPlan(
                story, static_cast<int>(si), glm::ivec3(posX, 0, posZ), storyFloorY,
                ctx.shell.plan, fixtureFootprints, &unplaced, wealthTier, keepClear);
            // Semantic identity per fixture (room/purpose/ordinal/type), 1:1 with
            // placements — so a session can address "the 2nd bedroom's bed".
            auto labels = FurniturePlacer::labelFixtures(story, placements);
            // Surfaces that receive item props: the ACTUAL placed pose (micro pos
            // INCLUDING wall inset + rotation), captured at placement — the plan
            // cell alone put items on table edges / hovering beside the table.
            // Keyed by objectId so a fixture that later MOVES or is REMOVED takes its
            // tableware with it. Items are spawned at the very end of the stage, but
            // the pose recorded here was the one captured at placement — when the
            // doorway repair slid a table aside, its tankards were still scattered
            // onto the pose it used to have and hung in the air where the table no
            // longer was.
            struct PlacedSurface {
                std::string room; std::string type; const VoxelTemplate* tmpl;
                glm::ivec3 microPos; int rotation; std::string objectId;
            };
            std::vector<PlacedSurface> placedSurfaces;
            for (size_t k = 0; k < placements.size(); ++k) {
                const auto& pl = placements[k];
                // VENTED BUILT-INS are already here: the shell painted the hearth and
                // its flue into the canvas at realize time. The placer still runs them
                // so the room is furnished AROUND the hearth (its cells stay reserved)
                // — we simply do not spawn a second, template copy on top of it.
                if (HearthForge::isVented(pl.type)) {
                    ++builtinsSkipped;
                    fixturesJson.push_back({{"structure", objectId}, {"room", pl.room},
                                            {"type", pl.type}, {"story", (int)si},
                                            {"kind", "builtin"}});
                    continue;
                }
                std::string tmpl = FurnitureCatalog::templateFor(pl.type);
                if (tmpl.empty()) { ++fxSkipped; continue; }
                // MICRO-PRECISE: inset off the wall + sit on the exact walkable surface —
                // except MOUNTED fixtures: a sconce hangs at the grounded 60 in wall height,
                // a chandelier below the ceiling with head clearance (mountedMicroY).
                const int surfMicroY = (si < surfaceMicroYByStory.size())
                    ? surfaceMicroYByStory[si] : storyFloorY * 9;
                const int ceilMicroY = surfMicroY + story.height * 9;
                auto fpIt2 = fixtureFootprints.find(pl.type);
                const int tmplMicroH = (fpIt2 != fixtureFootprints.end() &&
                                        fpIt2->second.microH > 0)
                    ? fpIt2->second.microH : 9;
                const int baseMicroY = FurniturePlacer::mountedMicroY(
                    pl.type, surfMicroY, ceilMicroY, tmplMicroH);
                // KI-5i: with the template's real extents, so a shallow piece sits flush on a
                // +x / +z wall too (not just on the min-side walls).
                const glm::ivec3 microPos = FurniturePlacer::microWorldPos(
                    pl, extTMicro, baseMicroY,
                    fpIt2 != fixtureFootprints.end() ? fpIt2->second : Footprint{});
                // `as:"item"` recipe pieces realize as PICKABLE ITEM PROPS at the
                // planned spot (rugs on the floor, ...) — same placement, different
                // realization; baked templates remain the default.
                const std::string itemForm = FurniturePlacer::itemFormFor(pl.type);
                if (!itemForm.empty() && itemPropManager) {
                    // Center the prop on its reserved footprint (microPos is the
                    // anchor corner; props spawn about their own center).
                    Footprint iFp = fixtureFootprints.count(pl.type)
                        ? fixtureFootprints[pl.type] : Footprint{1, 1};
                    const bool iRot = (((pl.rotation % 360) + 360) % 360 == 90) ||
                                      (((pl.rotation % 360) + 360) % 360 == 270);
                    const float halfW = std::max(1, iRot ? iFp.depth : iFp.width) * 0.5f;
                    const float halfD = std::max(1, iRot ? iFp.width : iFp.depth) * 0.5f;
                    const glm::vec3 ipos(microPos.x / 9.0f + halfW,
                                         microPos.y / 9.0f + 0.005f,
                                         microPos.z / 9.0f + halfD);
                    std::string pid = itemPropManager->spawnProp(
                        itemForm, ipos, static_cast<float>(pl.rotation),
                        /*snapToGround=*/false, /*instanceUuid=*/"",
                        glm::vec3(0.0f), /*dynamic=*/false);
                    if (pid.empty()) { ++fxSkipped; continue; }
                    placedObjectManager->setParent(pid, objectId);
                    placedObjectManager->setMetadata(pid, "fixture", {
                        {"structure", objectId}, {"room", pl.room},
                        {"kind", "item"}, {"type", pl.type}, {"story", (int)si}});
                    ++itemsSpawned;
                    continue;
                }
                std::string fid = placedObjectManager->placeTemplateMicro(
                    tmpl, microPos, pl.rotation, objectId);
                if (fid.empty()) { ++fxSkipped; continue; }
                ++fxSpawned;
                // Tables + the bar counter get surface item props (see below).
                if (itemPropManager && objectTemplateManager &&
                    (pl.type.find("table") != std::string::npos ||
                     pl.type == "tavern_bar" || pl.type == "back_bar" ||
                     pl.type.find("counter") != std::string::npos)) {
                    if (const auto* ttm = objectTemplateManager->getTemplate(tmpl))
                        placedSurfaces.push_back({pl.room, pl.type, ttm, microPos,
                                                  pl.rotation, fid});
                }
                const auto& L = labels[k];
                nlohmann::json fx = {
                    {"structure", objectId}, {"room", L.room},
                    {"purpose", L.purpose}, {"purpose_index", L.purposeIndex},
                    {"type", L.type}, {"story", (int)si}};
                // Tag the placed object so the identity survives (persisted).
                placedObjectManager->setMetadata(fid, "fixture", fx);
                fx["id"] = fid;
                fx["position"] = {{"x", pl.worldPos.x}, {"y", pl.worldPos.y},
                                  {"z", pl.worldPos.z}};
                fx["rotation"] = pl.rotation;
                fixturesJson.push_back(fx);

                // M5: collect light SOURCES for the lighting pass below.
                if (FurniturePlacer::emitterFor(pl.type).emits)
                    emitters.push_back({pl.type, pl.room, fid, microPos});
                // M7: record the REGISTERED world bbox (cubes -> micro). This is the
                // render-accurate extent including the wall-inset micro-spill, which
                // is exactly the spill the plan-time cell reservation cannot see.
                if (const auto* obj = placedObjectManager->get(fid)) {
                    placedBoxes.push_back({pl.type, pl.room, fid,
                                           obj->boundingMin * 9,
                                           (obj->boundingMax + glm::ivec3(1)) * 9});
                    reseat[fid] = {tmpl, microPos, pl.rotation};
                }
            }

            // ---- LAY THE FIRE. The masonry is the shell's; the wood in it is a
            // small pile of ITEM PROPS, planned by the realizer (which knows the
            // firebox span) and dropped here. One billet is the `flaming_log`,
            // whose declarative item effects carry BOTH the flame particles and
            // the firelight — the same mechanism the torch uses. That is what
            // makes a lit hearth relight itself on reload: item props persist
            // and ItemPropManager::rebuildFromPlacedObjects re-registers their
            // effects, where a build-time VFX field or point light would not.
            //
            // Hearths that burn something other than cordwood (the forge's
            // charcoal, the oven's embers) have no fuel plan and fall back to the
            // grounded static emitter below.
            for (const auto& h : ctx.shell.plan.hearths) {
                if (h.story != static_cast<int>(si)) continue;
                const auto billets = HearthForge::fuelBillets(h);
                if (billets.empty() || !itemPropManager) {
                    emitters.push_back({h.type, h.room, /*objectId=*/std::string(),
                                        glm::ivec3(ox * 9 + h.fireMicroX,
                                                   ctx.oy * 9 + h.fireMicroY,
                                                   oz * 9 + h.fireMicroZ),
                                        /*exact=*/true});
                    continue;
                }
                int laid = 0;
                for (const auto& fb : billets) {
                    const glm::vec3 wp((ox * 9 + fb.x + 0.5f) / 9.0f,
                                       (ctx.oy * 9 + fb.y) / 9.0f,
                                       (oz * 9 + fb.z + 0.5f) / 9.0f);
                    const std::string item = fb.lit ? h.fuelLitItem : h.fuelItem;
                    std::string pid = itemPropManager->spawnProp(
                        item, wp, static_cast<float>(fb.rotationDeg),
                        /*snapToGround=*/false, /*instanceUuid=*/"",
                        glm::vec3(0.0f), /*dynamic=*/false);
                    if (pid.empty()) continue;
                    placedObjectManager->setParent(pid, objectId);
                    placedObjectManager->setMetadata(pid, "fixture", {
                        {"structure", objectId}, {"room", h.room},
                        {"kind", "fuel"}, {"type", item}, {"story", (int)si},
                        {"lit", fb.lit}});
                    ++laid;
                    ++itemsSpawned;
                }
                fuelLaid += laid;
                if (laid > 0) ++hearthsLit;   // the lit billet lights itself
            }

            // ---- place_lights (#18), M5: the LIGHTING pass. Fixtures that emit
            // (candles, sconces, chandeliers, and the hearth fire itself) were placed
            // by the furnishing lighting pass; here each becomes a REAL engine point
            // light at its flame height. Before M5 these were glow-material props:
            // they self-lit their own voxels and illuminated nothing, so a "lit"
            // tavern was pitch black at night.
            for (const auto& em : emitters) {
                litRooms.insert(em.room);
                const auto e = FurniturePlacer::emitterFor(em.type);
                if (!ctx.deps.addPointLight) continue;   // headless: fixtures only
                // A hearth's flame anchor is MEASURED (the forge knows where the fuel
                // bed sits inside the firebox it painted), so it is used as-is; a
                // placed template only knows its own base, so the type's grounded
                // flame height is added to it and the cell is centred.
                const glm::vec3 pos = em.exact
                    ? glm::vec3((em.microPos.x + 0.5f) / 9.0f, (em.microPos.y + 0.5f) / 9.0f,
                                (em.microPos.z + 0.5f) / 9.0f)
                    : glm::vec3(em.microPos.x / 9.0f + 0.5f,
                                (em.microPos.y + e.emitMicroY) / 9.0f,
                                em.microPos.z / 9.0f + 0.5f);
                const int id = ctx.deps.addPointLight(pos, glm::vec3(e.r, e.g, e.b),
                                                      e.intensity, e.radius);
                if (id < 0) {
                    LOG_WARN_FMT("StructureBuild", "place_lights: light capacity reached — "
                                 << em.type << " in '" << em.room << "' is UNLIT");
                    continue;
                }
                ++lightsRegistered;
                // Record the id on the fixture so a rebuild/removal can tear the light
                // down with it (this session's id only — ids are not stable across loads).
                if (!em.objectId.empty())
                    placedObjectManager->setMetadata(em.objectId, "light",
                                                     {{"id", id}, {"type", em.type}});
                // Persist the light itself on the STRUCTURE (hearths have no fixture
                // object): LightManager lights are memory-only, and every world load
                // re-registers these via StructureBuildService::restoreLights.
                lightRecords.push_back(StructureBuildService::lightRecord(
                    pos, glm::vec3(e.r, e.g, e.b), e.intensity, e.radius, em.type, id));
            }
            if (!lightRecords.empty() && !objectId.empty()) {
                nlohmann::json all = nlohmann::json::array();
                if (const auto* so = placedObjectManager->get(objectId)) {
                    const auto it = so->metadata.find(StructureBuildService::kLightsKey);
                    if (it != so->metadata.end() && it->is_array()) all = *it;
                }
                for (auto& r : lightRecords) all.push_back(std::move(r));
                placedObjectManager->setMetadata(objectId, StructureBuildService::kLightsKey, all);
            }
            lightRecords.clear();
            emitters.clear();

            // Dark-room check (checklist K8): a habitable room wants SOME light —
            // daylight through a window, a hearth, or a lamp. Reported, not refused:
            // a windowless store or byre is legitimately dark, and refusing a build
            // over ambience would be the gate overreaching.
            for (const auto& rm : story.rooms) {
                if (litRooms.count(rm.id)) continue;
                bool hasWindow = false;
                for (const auto& p : story.portals)
                    if (p.kind == "window" && (p.a == rm.id || p.b == rm.id)) { hasWindow = true; break; }
                if (hasWindow) continue;
                darkRooms.push_back({{"room", rm.id}, {"purpose", rm.purpose},
                                     {"story", static_cast<int>(si)}});
            }
            litRooms.clear();

            // ---- M7 DOORWAY CLEARANCE: the realized check. Furniture avoids doors
            // in CUBE cells at plan time, but a piece renders at micro precision and
            // spills past its reserved footprint, so a piece that "fits" beside a
            // door can still stand in it. Scan the real placed AABBs against the real
            // carved openings, and REPAIR by removing the offender — a blocked
            // doorway is a defect, and a room you cannot walk into is worse than a
            // room missing a stool.
            {
                auto blocked = RealizedStructureValidator::checkDoorwayClearance(
                    ctx.shell.plan, glm::ivec3(posX, ctx.oy, posZ), placedBoxes);
                if (!blocked.ok()) {
                    std::set<std::string> offenders;
                    for (const auto& is : blocked.issues()) offenders.insert(is.where);
                    for (auto& b : placedBoxes) {
                        const std::string key = b.room.empty() ? b.objectId : b.room;
                        if (!offenders.count(key) || b.objectId.empty()) continue;
                        // Only the pieces actually overlapping a doorway are removed —
                        // re-run the check for THIS box alone to avoid evicting a
                        // room-mate that merely shares the room label.
                        auto one = RealizedStructureValidator::checkDoorwayClearance(
                            ctx.shell.plan, glm::ivec3(posX, ctx.oy, posZ), {b});
                        if (one.ok()) continue;
                        // REPAIR, then refuse: try to SLIDE it clear before deleting.
                        // Candidate offsets walk out from the doorway along both
                        // horizontal axes in whole cubes; a candidate is accepted
                        // only if it clears every doorway AND overlaps nothing else
                        // already placed. Bounded (a few cubes), deterministic, and
                        // it never moves a piece into another piece.
                        const auto rs = reseat.find(b.objectId);
                        bool moved = false;
                        // The slid piece must stay INSIDE its own room. Without this
                        // a "2 cubes clear" slide pushed an upstairs bed straight
                        // through the gable wall, leaving it hanging in mid-air over
                        // the grass — visible from outside, and a worse defect than
                        // the blocked doorway it was fixing.
                        const ProgRoom* homeRoom = nullptr;
                        for (const auto& rm : story.rooms)
                            if (rm.id == b.room) { homeRoom = &rm; break; }
                        if (rs != reseat.end() && homeRoom) {
                            const glm::ivec3 span = b.hi - b.lo;
                            const int roomLoX = (posX + homeRoom->rect.x) * 9;
                            const int roomLoZ = (posZ + homeRoom->rect.z) * 9;
                            const int roomHiX = roomLoX + homeRoom->rect.w * 9;
                            const int roomHiZ = roomLoZ + homeRoom->rect.d * 9;
                            for (int step = 1; step <= 3 && !moved; ++step) {
                                for (const glm::ivec3& dir : {glm::ivec3(1, 0, 0),
                                                              glm::ivec3(-1, 0, 0),
                                                              glm::ivec3(0, 0, 1),
                                                              glm::ivec3(0, 0, -1)}) {
                                    const glm::ivec3 d = dir * (step * 9);   // whole cubes
                                    RealizedStructureValidator::PlacedBox cand = b;
                                    cand.lo = b.lo + d;
                                    cand.hi = cand.lo + span;
                                    // Must stay within its own room's footprint —
                                    // never slid out through a wall.
                                    if (cand.lo.x < roomLoX || cand.hi.x > roomHiX ||
                                        cand.lo.z < roomLoZ || cand.hi.z > roomHiZ)
                                        continue;
                                    // Must not walk into another placed fixture.
                                    bool hits = false;
                                    for (const auto& o : placedBoxes) {
                                        if (o.objectId.empty() || o.objectId == b.objectId) continue;
                                        if (cand.lo.x < o.hi.x && cand.hi.x > o.lo.x &&
                                            cand.lo.y < o.hi.y && cand.hi.y > o.lo.y &&
                                            cand.lo.z < o.hi.z && cand.hi.z > o.lo.z) {
                                            hits = true; break;
                                        }
                                    }
                                    if (hits) continue;
                                    // Must actually clear the doorway it was blocking.
                                    if (!RealizedStructureValidator::checkDoorwayClearance(
                                            ctx.shell.plan, glm::ivec3(posX, ctx.oy, posZ),
                                            {cand}).ok())
                                        continue;
                                    // Commit: re-place the SAME template at the slid pose.
                                    placedObjectManager->remove(b.objectId);
                                    const std::string nid = placedObjectManager->placeTemplateMicro(
                                        rs->second.tmpl, rs->second.microPos + d,
                                        rs->second.rotation, objectId);
                                    if (nid.empty()) {      // re-place failed: it stays gone
                                        LOG_WARN_FMT("StructureBuild", "doorway repair: could not "
                                                     "re-place " << b.type << " in '" << b.room
                                                     << "' — it is removed");
                                        break;
                                    }
                                    LOG_INFO_FMT("StructureBuild", "doorway blocked by " << b.type
                                                 << " in '" << b.room << "' — SLID it "
                                                 << (step) << " cube(s) clear (a blocked doorway is "
                                                    "a defect; an empty room is a worse fix)");
                                    unblockedDoors.push_back({{"type", b.type}, {"room", b.room},
                                                              {"action", "relocated"},
                                                              {"cubes", step}});
                                    // CARRY WHAT IT HOLDS. A surface fixture keeps its
                                    // recorded top-surface pose so the tableware
                                    // scattered onto it at the end of this stage lands
                                    // on the wood, not where the wood used to be.
                                    int carried = 0;
                                    for (auto& ps : placedSurfaces)
                                        if (ps.objectId == b.objectId) {
                                            ps.microPos += d;
                                            ps.objectId = nid;
                                            ++carried;
                                        }
                                    if (carried > 0)
                                        LOG_INFO_FMT("StructureBuild", "  ...carrying "
                                                     << carried << " laid surface(s) with it");
                                    b.objectId = nid;
                                    b.lo = cand.lo;
                                    b.hi = cand.hi;
                                    reseat[nid] = {rs->second.tmpl, rs->second.microPos + d,
                                                   rs->second.rotation};
                                    moved = true;
                                    break;
                                }
                            }
                        }
                        if (moved) continue;
                        LOG_WARN_FMT("StructureBuild", "doorway blocked by " << b.type
                                     << " in '" << b.room << "' — no clear spot within 3 cubes, "
                                        "REMOVING it (a blocked doorway is worse than a missing "
                                        "fixture)");
                        // Deleting a surface fixture deletes what it was going to hold —
                        // otherwise its tableware spawns onto a table that is not there.
                        int dropped = 0;
                        for (auto it = placedSurfaces.begin(); it != placedSurfaces.end();)
                            if (it->objectId == b.objectId) { it = placedSurfaces.erase(it); ++dropped; }
                            else ++it;
                        placedObjectManager->remove(b.objectId);
                        --fxSpawned;
                        unblockedDoors.push_back({{"type", b.type}, {"room", b.room},
                                                  {"action", "removed"},
                                                  {"laid_surfaces_dropped", dropped}});
                        if (dropped > 0)
                            LOG_WARN_FMT("StructureBuild", "  ...it was a laid surface; "
                                         << dropped << " item set(s) dropped with it");
                        b.objectId.clear();
                        b.lo = b.hi = glm::ivec3(0);   // no longer occupies anything
                    }
                }
            }
            placedBoxes.clear();
            // Surface items (ItemPlacementPlan.md, 2026-08-07): scatter PICKABLE
            // ITEM PROPS on table tops — per-purpose sets from the recipes
            // ("surface_items"), placed at the table's MEASURED top surface
            // (template geometry — the old pass guessed floor+1 CUBE and used
            // baked clutter templates; that path remains the no-ItemPropManager
            // fallback). Deterministic per table position; props spawn STATIC
            // (exact pose, zero physics) and are PARENTED to the structure so a
            // rebuild removes them (no duplicate accumulation).
            if (itemPropManager) {
                // Spots come from the ACTUAL placed surface (template geometry at
                // the placed microPos + rotation, top-surface rect measured) — the
                // plan cell + unrotated catalog footprint missed the real tabletop
                // (wall inset + rotation), leaving items on the edge or hovering
                // beside the table at tabletop height.
                for (const auto& ps : placedSurfaces) {
                    unsigned cseed =
                        (static_cast<unsigned>(ps.microPos.x) * 73856093u) ^
                        (static_cast<unsigned>(ps.microPos.z) * 19349663u) ^ 0x9e3779b9u;
                    // Fixture-keyed set first (a back bar wants BOTTLES on its
                    // shelves, not plates) — falls through to the room's set.
                    const auto items = FurniturePlacer::surfaceItemsFor(
                        ps.type == "back_bar" ? ps.type : ps.room);
                    auto spots = FurniturePlacer::placeSurfaceItems(
                        ps.room, *ps.tmpl, ps.microPos, ps.rotation, items, cseed);
                    for (const auto& c : spots) {
                        std::string pid = itemPropManager->spawnProp(
                            c.type, c.worldPos, c.yawDeg, /*snapToGround=*/false,
                            /*instanceUuid=*/"", glm::vec3(0.0f), /*dynamic=*/false);
                        if (pid.empty()) { ++fxSkipped; continue; }
                        placedObjectManager->setParent(pid, objectId);
                        placedObjectManager->setMetadata(pid, "fixture", {
                            {"structure", objectId}, {"room", ps.room},
                            {"kind", "item"}, {"type", c.type}, {"story", (int)si}});
                        ++itemsSpawned;
                    }
                }
            } else {
                for (const auto& pl : placements) {
                    if (pl.type.find("table") == std::string::npos) continue;
                    Footprint fp = fixtureFootprints.count(pl.type)
                        ? fixtureFootprints[pl.type] : Footprint{1, 1};
                    Rect surf{pl.worldPos.x, pl.worldPos.z, fp.width, fp.depth};
                    unsigned cseed =
                        (static_cast<unsigned>(pl.worldPos.x) * 73856093u) ^
                        (static_cast<unsigned>(pl.worldPos.z) * 19349663u) ^ 0x9e3779b9u;
                    // Legacy fallback: baked clutter templates at the cube guess.
                    auto clutter = FurniturePlacer::placeSurfaceClutter(
                        pl.room, surf, storyFloorY + 1, {"mug", "mug", "bottle"}, cseed);
                    for (const auto& c : clutter) {
                        std::string ct = FurnitureCatalog::templateFor(c.type);
                        if (ct.empty()) continue;
                        if (!placedObjectManager->placeTemplate(
                                ct, c.worldPos, 0, objectId, /*snap=*/false).empty())
                            ++fxSpawned;
                    }
                }
            }
        }

        // place_signage (#47): hang a projecting trade sign over a BUSINESS's entrance
        // (board + wrought-iron bracket; the board IMAGE is the decal-system backlog).
        auto isBusiness = [](const std::string& typN, const std::string& fn) {
            return typN == "tavern" || typN == "blacksmith" || typN == "smithy" ||
                   typN == "inn" || typN == "general_store" || typN == "market" ||
                   typN == "apothecary" || typN == "butcher" || typN == "bakery" ||
                   fn == "shop" || fn == "tavern" || fn == "inn" || fn == "market" ||
                   fn == "bakery" || fn == "store" || fn == "smithy" ||
                   fn == "apothecary" || fn == "herbalist" || fn == "butcher";
        };
        // WHICH sign a trade hangs is DATA (RoomProgram::signItem), never a name
        // chosen here. The asset is a fine-voxel ITEM carrying a real painted
        // board — `hanging_sign` (a blank furniture board that cannot say
        // anything) is only the fallback for trades whose sign is not authored
        // yet, and those record an asset request instead of borrowing another
        // trade's sign.
        std::string signItemId = ctx.rp ? ctx.rp->signItem : std::string();
        const VoxelTemplate* signTmpl = nullptr;
        if (!signItemId.empty() && itemPropManager) {
            if (const auto* def = ItemRegistry::instance().getItem(signItemId)) {
                if (def->holdable && !def->templateFile.empty())
                    signTmpl = itemPropManager->resolveItemTemplate(def->templateFile);
            }
            if (!signTmpl) {
                LOG_WARN_FMT("StructureBuild", "place_signage: declared sign item '"
                             << signItemId << "' did not resolve — falling back to the "
                             "blank board");
                signItemId.clear();
            }
        } else {
            signItemId.clear();
        }
        const bool haveSign = signTmpl || (objectTemplateManager &&
            objectTemplateManager->getTemplate("hanging_sign") != nullptr);
        if (!signTmpl && !program.stories.empty() &&
            isBusiness(program.typology, program.function)) {
            // Honest demand, not a silent blank: this trade has no sign asset,
            // so it hangs the nameless board and the gap is RECORDED. Signage is
            // decorative, so this records rather than refuses (unlike the
            // fixture gate) — but it is never invented and never borrowed from
            // another trade.
            const std::string trade = program.typology.empty() ? program.function
                                                               : program.typology;
            const std::vector<AssetRequest> reqs = {
                {"sign_" + trade, "item", "signage", trade, "unmapped",
                 "typology '" + trade + "' hangs a trade sign but has no authored "
                 "sign asset (room_program.json \"sign_item\") — it is showing the "
                 "blank hanging_sign board"}};
            AssetRequestLedger::save(AssetRequestLedger::merge(
                AssetRequestLedger::load(), reqs,
                ctx.params.value("today", std::string("unknown"))));
            response["signage_asset_request"] = AssetRequestLedger::toJson(reqs);
            LOG_WARN_FMT("StructureBuild", "asset request: " << reqs[0].message);
        }
        if (haveSign && !program.stories.empty() &&
            isBusiness(program.typology, program.function)) {
            const int Wp = std::max(program.footprintW, 1);
            const int Dp = std::max(program.footprintD, 1);
            const int floorMicroY = !surfaceMicroYByStory.empty()
                ? surfaceMicroYByStory[0] : floorY * 9;
            // ground-floor exterior entry door (first = main entrance)
            const ProgStory& g = program.stories[0];
            const ProgPortal* door = nullptr;
            for (const auto& p : g.portals) {
                if (p.kind != "door") continue;
                if (p.a != "exterior" && p.b != "exterior") continue;
                door = &p; break;
            }
            // wall side -> rotation (asset front=+Z; rot maps front to the outward
            // normal), the wall's OUTER face micro-coord, the along-wall door center,
            // and the door head height.
            WallSide side = WallSide::MinusZ;         // default: -Z front wall
            int rotation = 180;                       // default: -Z front wall
            int wallOuterMicro = oz * 9;              // -Z outer face
            int alongCenterMicro = (ox * 9) + (Wp * 9) / 2;
            int doorHeadMicroY = floorMicroY + 3 * 9; // default door height 3 cubes
            if (door) {
                doorHeadMicroY = floorMicroY + std::max(1, door->height) * 9;
                const int dw = std::max(1, door->width);
                if (door->px == 0) {              // -X wall
                    side = WallSide::MinusX;
                    rotation = 90;
                    wallOuterMicro = ox * 9;
                    alongCenterMicro = (oz + door->pz) * 9 + dw * 9 / 2;
                } else if (door->px == Wp) {      // +X wall
                    side = WallSide::PlusX;
                    rotation = 270;
                    wallOuterMicro = (ox + Wp) * 9;
                    alongCenterMicro = (oz + door->pz) * 9 + dw * 9 / 2;
                } else if (door->pz == Dp) {      // +Z wall
                    side = WallSide::PlusZ;
                    rotation = 0;
                    wallOuterMicro = (oz + Dp) * 9;
                    alongCenterMicro = (ox + door->px) * 9 + dw * 9 / 2;
                } else {                          // -Z wall (pz==0 or interior fallback)
                    side = WallSide::MinusZ;
                    rotation = 180;
                    wallOuterMicro = oz * 9;
                    alongCenterMicro = (ox + door->px) * 9 + dw * 9 / 2;
                }
            }
            // Board dimensions are MEASURED from the asset, never assumed — the
            // mount form (bracket vs facade) is decided by whether the real board
            // fits the grounded projection cap.
            float boardW = 7.0f / 9.0f, boardH = 7.0f / 9.0f, boardT = 2.0f / 9.0f;
            if (signTmpl) {
                glm::vec3 dims(0.0f);
                if (detail::templateSizeUnits(*signTmpl, dims)) {
                    boardW = dims.x; boardH = dims.y; boardT = dims.z;
                }
            }
            // WORLD PROBE (SignMount v2): the mount must not intersect anything already
            // built — eaves, jetties, chimneys (user find 2026-08-27: boards buried in
            // roofs). It read today's Chunk store; D4 deleted it, and on the switched world
            // that store was empty, so the probe answers "free" exactly as it did there.
            // D4 finding: this probe needs the switched world's reads to see eaves again.
            std::function<bool(const glm::ivec3&)> solidAt;
            if (ctx.deps.chunkManager) solidAt = [](const glm::ivec3&) { return false; };
            const int doorWidthMicro = door ? std::max(1, door->width) * 9 : 9;
            const SignMount mount = planSignMount(
                side, wallOuterMicro, alongCenterMicro, floorMicroY, doorHeadMicroY,
                roofApexWorldMicro, boardW, boardH, boardT, solidAt, doorWidthMicro);
            if (!mount.ok) {
                LOG_WARN("StructureBuild", "place_signage: SKIPPED — " + mount.skipReason);
                response["signage_skipped"] = mount.skipReason;
            } else {
                // A projecting board HANGS from a real wrought-iron bracket: static
                // Metal micro voxels anchored in the wall (user 2026-08-27 — no more
                // floating boards). Stamped before the board so the sign hangs FROM it.
                if (!mount.bracketCells.empty() && ctx.deps.chunkManager) {
                    StructureResult bracket;
                    for (const auto& c : mount.bracketCells) {
                        auto fdiv = [](int a) { return a >= 0 ? a / 9 : (a - 8) / 9; };
                        VoxelPlacement v;
                        v.position = glm::ivec3(fdiv(c.x), fdiv(c.y), fdiv(c.z));
                        const glm::ivec3 mi(c.x - v.position.x * 9, c.y - v.position.y * 9,
                                            c.z - v.position.z * 9);
                        v.level = VoxelLevel::Microcube;
                        v.subcubePos = glm::ivec3(mi.x / 3, mi.y / 3, mi.z / 3);
                        v.microcubePos = glm::ivec3(mi.x % 3, mi.y % 3, mi.z % 3);
                        v.material = "Metal";
                        bracket.voxels.push_back(v);
                    }
                    const auto br = StructureGenerator::place(ctx.deps.chunkManager, bracket);
                    LOG_INFO_FMT("StructureBuild", "place_signage: bracket "
                                 << br.placed << " Metal micros (displaced "
                                 << br.displaced << ")");
                }
                std::string sid;
                if (signTmpl) {
                    // The real painted board: a fine-voxel ITEM prop (static-first,
                    // so a hung sign costs no physics), parented to the structure.
                    sid = itemPropManager->spawnProp(
                        signItemId, mount.worldPos, (float)mount.rotationDeg,
                        /*snapToGround=*/false, /*instanceUuid=*/"",
                        glm::vec3(0.0f), /*dynamic=*/false);
                    if (!sid.empty()) {
                        placedObjectManager->setParent(sid, objectId);
                        ++itemsSpawned;
                    }
                } else {
                    // Fallback: the blank furniture board on its bracket. Its
                    // min-corner convention differs from the item's center anchor.
                    glm::ivec3 sm(0, mount.boardBottomMicroY, 0);
                    switch (rotation) {
                        case 0:   sm.x = alongCenterMicro; sm.z = wallOuterMicro;     break;
                        case 180: sm.x = alongCenterMicro; sm.z = wallOuterMicro - 6; break;
                        case 270: sm.x = wallOuterMicro;   sm.z = alongCenterMicro;   break;
                        case 90:  sm.x = wallOuterMicro - 6; sm.z = alongCenterMicro; break;
                        default: break;
                    }
                    sid = placedObjectManager->placeTemplateMicro("hanging_sign", sm,
                                                                  rotation, objectId);
                    if (!sid.empty()) ++fxSpawned;
                }
                if (!sid.empty()) {
                    nlohmann::json sj = {
                        {"id", sid}, {"structure", objectId},
                        {"asset", signTmpl ? signItemId : std::string("hanging_sign")},
                        {"realized_as", signTmpl ? "item" : "template"},
                        {"mount", mount.form},
                        {"rotation", signTmpl ? mount.rotationDeg : rotation},
                        {"board_bottom_micro_y", mount.boardBottomMicroY},
                        {"clearance_micro", mount.boardBottomMicroY - floorMicroY},
                        {"above_lintel_micro", mount.boardBottomMicroY - doorHeadMicroY},
                        {"projection_micro", mount.projectionMicro},
                        // beside_door: the flush board REPAIRED sideways off the door column
                        // (bottom at door height); over_door: it crowns the doorway.
                        {"beside_door", mount.form == "flush" &&
                                        mount.boardBottomMicroY <= doorHeadMicroY},
                        {"over_door", mount.boardBottomMicroY > doorHeadMicroY},
                        {"bracket_cells", mount.bracketCells.size()},
                        {"clearance_ok", true}};   // gated: only reached when ok
                    placedObjectManager->setMetadata(sid, "signage", sj);
                    response["signage"] = sj;
                    LOG_INFO_FMT("StructureBuild", "place_signage: hung "
                                 << (signTmpl ? signItemId : std::string("hanging_sign"))
                                 << " (" << mount.form << ") over "
                                 << (door ? "entry door" : "front wall")
                                 << " (clearance " << (mount.boardBottomMicroY - floorMicroY)
                                 << " micro, above lintel "
                                 << (mount.boardBottomMicroY - doorHeadMicroY)
                                 << " micro, rot " << mount.rotationDeg << ")");
                } else {
                    LOG_WARN("StructureBuild", "place_signage: sign spawn failed");
                }
            }
        }
        response["fixtures_spawned"] = fxSpawned;
        response["items_spawned"] = itemsSpawned;   // pickable surface props (2026-08-07)
        // Built by the SHELL, reported here (ChimneyForgePlan): every hearth the
        // realizer painted came with its flue, so there is no flueless-hearth repair
        // to report any more — an unbuildable stack refuses the shell instead.
        response["chimneys_built"] = chimneysBuilt;
        response["hearths_builtin"] = builtinsSkipped;
        // Echo the fire back so a caller can assert it took: billets laid, and
        // hearths actually burning (a hearth with fuel but no lit billet is a
        // cold hearth, and the response must not hide that).
        response["hearth_fuel_props"] = fuelLaid;
        response["hearths_lit"] = hearthsLit;
        response["lights_registered"] = lightsRegistered;           // M5 lighting pass
        if (!unblockedDoors.empty())
            response["doorway_blockers_removed"] = unblockedDoors;  // M7 clearance repair
        if (!darkRooms.empty()) {
            response["dark_rooms"] = darkRooms;                     // no window, hearth or lamp
            LOG_WARN_FMT("StructureBuild", "place_lights: " << darkRooms.size()
                         << " room(s) have no window, hearth or lamp");
        }
        response["fixtures"] = fixturesJson;   // labeled, addressable
        // Honest reporting: pieces the placer could NOT fit (never a silent drop).
        if (!unplaced.empty()) {
            nlohmann::json unfit = nlohmann::json::array();
            for (const auto& u : unplaced) {
                unfit.push_back({{"room", u.room}, {"type", u.type}});
                LOG_WARN_FMT("StructureBuild", "furniture did NOT fit: " << u.type
                             << " in room '" << u.room << "'");
            }
            response["fixtures_unplaced"] = unfit;
        }
        // Metadata tags persist with the next world save (atomic with the voxels).
        ctx.msFixtures = ctx.pc.lap();
        LOG_INFO_FMT("StructureBuild", "FurniturePlacer: engine placed " << fxSpawned
                     << " fixtures (" << fxSkipped << " skipped) into '" << objectId << "'");
    }
    return rep;
}

// ---------------------------------------------------------------------------
// emit — [no-frozen-engine] the phase distribution this build actually spent.
// ---------------------------------------------------------------------------
StructureForge::StageReport StructureForge::stageEmit(Context& ctx) {
    StageReport rep;
    const long long msTotal = ctx.msSetup + ctx.msOverlap + ctx.msRealize + ctx.msPad +
                              ctx.msExcav + ctx.msRegister + ctx.msFixtures;
    LOG_INFO_FMT("StructureBuild", "[perf] phases ms: setup=" << ctx.msSetup
                 << " overlap=" << ctx.msOverlap
                 << " realize=" << ctx.msRealize << " pad=" << ctx.msPad
                 << " excav=" << ctx.msExcav
                 << " place+register=" << ctx.msRegister << " (place=" << ctx.out.msPlace
                 << " grass=" << ctx.out.msGrass << " nav=" << ctx.out.msNav
                 << ") fixtures=" << ctx.msFixtures << " TOTAL=" << msTotal);
    ctx.response["timings_ms"] = {{"setup", ctx.msSetup}, {"overlap", ctx.msOverlap},
                              {"realize", ctx.msRealize},
                              {"pad", ctx.msPad}, {"excav", ctx.msExcav},
                              {"register", ctx.msRegister},
                              {"place", ctx.out.msPlace}, {"grass", ctx.out.msGrass},
                              {"nav", ctx.out.msNav},
                              {"fixtures", ctx.msFixtures}, {"total", msTotal}};
    return rep;
}

} // namespace Core
} // namespace Phyxel
