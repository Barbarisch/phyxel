#include "core/WorldForgeBuildService.h"

#include "utils/Logger.h"
#include "core/ChunkManager.h"
#include "core/WorldGenerator.h"
#include "core/PlacedObjectManager.h"
#include "core/ItemPropManager.h"       // rehearsal: a refused site's item props go through the prop manager's removal
#include "core/LocationRegistry.h"
#include "core/StreamingFocus.h"
#include "core/SettlementMap.h"
#include "core/WorldStorage.h"
#include "core/voxfound/WorldReads.h"   // rehearsal merge: residency on the switched world
#include "utils/CoordinateUtils.h"
#include <optional>
#include <unordered_set>

#include <algorithm>
#include <climits>
#include <chrono>
#include <cmath>

namespace Phyxel {
namespace Core {

// ── Rehearsal merge (worldforge-v2 on main): what the chunk manager no longer answers ───────────────────────────────
// PORTED: "the chunk holding this world cube is resident" is the switched world's residency (WorldReads::hasChunk:
// the store has the chunk, air included). No reads (no switched world) = nothing is resident.
static bool chunkResident(const ChunkManager& cm, const glm::ivec3& worldCube) {
    const VoxFound::WorldReads* reads = cm.voxFoundReads();
    return reads && reads->hasChunk(Utils::CoordinateUtils::worldToChunkCoord(worldCube));
}
/* PORT-TODO(voxfound): the lazy realizer's chunk HOLDS. The branch put an eviction hold on the site's box
   (ChunkStreamingManager::setEvictionHold / clearEvictionHold / evictionHoldCount) so streaming could not evict or
   save a half-built site's chunks while its job ran. Main's streaming manager holds no chunks: the switched world
   streams by region and has no hold. Needs: a "do not shift / drop this box" request the region streamer honours.
   Until then these are NO-OPS: a site being realized is NOT protected from the region shifting away under it, and
   status()'s "holds" reads 0. */
static void lazyHoldSet(ChunkManager&, const char*, const glm::ivec3&, const glm::ivec3&) {}
static void lazyHoldClear(ChunkManager&, const char*) {}
static int lazyHoldCount(const ChunkManager&) { return 0; }

nlohmann::json WorldForgeBuildService::settlementParamsFor(const WorldForgePlan& plan,
                                                           const WorldForgeSite& site) {
    // Position is the site CENTRE in the plan but SettlementBuildService takes the MIN
    // corner; convert. Y is a nominal base — terrain mode re-grounds per column.
    nlohmann::json params{
        {"era", plan.params().era},   // M5a: the recipe's era (D9 hook; "medieval" shipped)
        {"tier", site.tier},
        {"seed", site.seed},
        {"position", {{"x", site.pos.x - site.width / 2},
                      {"y", static_cast<int>(site.surfaceY)},
                      {"z", site.pos.y - site.depth / 2}}},
        {"width", site.width},
        {"depth", site.depth},
        {"terrain", true},
        {"async", false},   // units are spliced into the worldforge job (one per frame)
        // The BUILD spawns no residents; the ResidentSpawner owns them. It re-derives every
        // site's townsfolk from the persisted Location records the buildings register:
        // spawned when the site's ground is resident, despawned before eviction can drop
        // them (the free-falling-resident hazard measured at y=-233k on the first live
        // run), respawned identically on return or reload.
        {"residents", false},
    };
    // O36 (i) (pm_chain463.txt): the world's recipe asks for settlement fords - the site's build is told. Absent
    // otherwise: the build's own default (no ford) stands.
    if (plan.params().settlementFords) params["ford"] = true;
    // M5a: EVERY road arriving at this site, as the planner's entries - the road's end clamped into the
    // site rect, site-local cubes, with its class (the box plan trims the line at the rect edge).
    nlohmann::json entries = nlohmann::json::array();
    for (const auto& r : plan.roads()) {
        if (r.a != site.id && r.b != site.id) continue;
        const auto& cl = r.centerline;
        if (cl.empty()) continue;
        const glm::vec2 end = (r.a == site.id) ? cl.front() : cl.back();
        const int lx = std::clamp(static_cast<int>(std::lround(end.x)) - (site.pos.x - site.width / 2), 0, site.width - 1);
        const int lz = std::clamp(static_cast<int>(std::lround(end.y)) - (site.pos.y - site.depth / 2), 0, site.depth - 1);
        entries.push_back({{"x", lx}, {"z", lz}, {"cls", r.cls}});
    }
    params["entries"] = entries;
    params["route_reuse"] = plan.params().routeReuseFraction;
    // Street axis follows the FIRST road arriving at this site (road order — deterministic):
    // the main street should MEET the through-road, per the row-village morphology. Terrain
    // can still override inside chooseStreetAxis (the bias is bounded).
    for (const auto& r : plan.roads()) {
        if (r.a != site.id && r.b != site.id) continue;
        const auto& cl = r.centerline;
        if (cl.size() < 2) continue;
        const bool atA = (r.a == site.id);
        const glm::vec2 dir = atA ? (cl[0] - cl[1]) : (cl[cl.size() - 1] - cl[cl.size() - 2]);
        const glm::vec2 end = atA ? cl.front() : cl.back();
        const bool axisX = std::abs(dir.x) >= std::abs(dir.y);
        params["street_axis"] = axisX ? "x" : "z";
        // The arrival CENTER in site-local cross coordinates: lets the band land where the
        // road actually meets the footprint (the lateral half of the junction).
        params["street_offset"] = axisX
            ? static_cast<int>(std::lround(end.y)) - (site.pos.y - site.depth / 2)
            : static_cast<int>(std::lround(end.x)) - (site.pos.x - site.width / 2);
        break;
    }
    return params;
}

std::vector<int> WorldForgeBuildService::realizationOrder(const WorldForgePlan& plan) {
    auto rank = [](const std::string& tier) {
        if (tier == "town") return 3;
        if (tier == "village") return 2;
        return 1;
    };
    std::vector<int> order;
    for (const auto& s : plan.sites()) order.push_back(s.id);
    std::stable_sort(order.begin(), order.end(), [&](int a, int b) {
        const int ra = rank(plan.sites()[a].tier), rb = rank(plan.sites()[b].tier);
        if (ra != rb) return ra > rb;
        return a < b;
    });
    return order;
}

// ── The self-chaining state machine ───────────────────────────────────────────────────────────
// Every unit performs ONE step and appends its successor(s), so the frame loop stays alive
// and MainThreadJobs::total grows honestly. All mutual recursion below appends units — it
// never runs work inline — so stack depth is constant regardless of site count.
namespace {

struct BuildState {
    WorldForgeBuildService::Deps deps;
    MainThreadJobs* jobs = nullptr;
    MainThreadJobs::Id jobId = 0;
    std::vector<int> queue;   // site ids in realization order
    size_t idx = 0;
    int polls = 0;
    std::chrono::steady_clock::time_point pollDeadline{};
    WorldForgeLedger ledger;
    nlohmann::json outcomes = nlohmann::json::array();
    bool focusReleased = false;
    /// M0: the residency focus (and the editor's raised load radii behind it) is released
    /// EXACTLY once - by the final unit on completion, by the cancel hook on cancel.
    void releaseFocusOnce() {
        if (!focusReleased && deps.releaseFocus) deps.releaseFocus();
        focusReleased = true;
    }
};

void persistLedger(BuildState& s) {
    if (s.deps.saveLedger) s.deps.saveLedger(s.ledger.toJson());
}

void queueNextSite(const std::shared_ptr<BuildState>& s);

void queueFinal(const std::shared_ptr<BuildState>& s) {
    s->jobs->addUnit(s->jobId, "worldforge: finalizing", [s] {
        s->releaseFocusOnce();
        persistLedger(*s);
        s->jobs->mergeResult(s->jobId, {{"success", true},
                                        {"sites", s->outcomes},
                                        {"plan_hash", std::to_string(s->ledger.planHash)}});
        s->jobs->seal(s->jobId);
    });
}

void refuseSite(const std::shared_ptr<BuildState>& s, const WorldForgeSite& site,
                const std::string& error) {
    auto& e = s->ledger.ensure(site.id, site.tier);
    e.status = "refused";
    e.error = error;
    persistLedger(*s);
    s->outcomes.push_back({{"id", site.id}, {"tier", site.tier},
                           {"status", "refused"}, {"error", error}});
    LOG_WARN_FMT("WorldForge", "[WORLDFORGE] site " << site.id << " (" << site.tier
                 << ") REFUSED: " << error);
    ++s->idx;
    queueNextSite(s);
}

void queuePlanAndBuild(const std::shared_ptr<BuildState>& s) {
    const int siteId = s->queue[s->idx];
    s->jobs->addUnit(s->jobId, "site " + std::to_string(siteId) + ": planning", [s, siteId] {
        const WorldForgeSite& site = s->deps.plan->sites()[siteId];
        // M6-3 / M6-2: the settlement's object ids are keyed on the PLAN and the SITE, not on the params a caller sent
        nlohmann::json siteParams = WorldForgeBuildService::settlementParamsFor(*s->deps.plan, site);
        siteParams["object_scope"] = "wf:" + std::to_string(s->deps.plan->planHash()) + ":" + std::to_string(site.id);
        if (s->deps.siteMap) {   // M6-8b-0: one map per site - the generator's
            nlohmann::json m = s->deps.siteMap(site.id);
            if (m.is_object()) siteParams["stored_map"] = std::move(m);
            else LOG_WARN_FMT("WorldForge", "[WORLDFORGE] site " << site.id << ": the generator has no map for it - planned anew (its clearing, if any, is not this plan's)");
        }
        auto plan = std::make_shared<SettlementBuildService::Plan>(s->deps.planSettlement(siteParams));
        if (!plan->ok()) {
            // A refusal is an OUTCOME, recorded and surfaced — never retried into a
            // broken build (the grounding gate refused for a reason).
            const std::string err = plan->error.is_object()
                ? plan->error.value("error", plan->error.dump())
                : plan->error.dump();
            s->ledger.ensure(site.id, site.tier).map = plan->map;   // M5a: a planner refusal keeps its partial map on record (L4 run 3)
            refuseSite(s, site, err);
            return;
        }
        // Splice the settlement's own work units (one per frame), then the outcome unit.
        const std::string prefix = "site " + std::to_string(siteId) + ": ";
        for (auto& u : plan->units)
            s->jobs->addUnit(s->jobId, prefix + u.label, std::move(u.run));
        s->jobs->addUnit(s->jobId, prefix + "checkpoint", [s, siteId, plan] {
            const WorldForgeSite& st = s->deps.plan->sites()[siteId];
            // Robust to the phase-result shapes the settlement units actually emit
            // (array of entries, {"count": N}, or a bare number — the first live run
            // showed 15 spawned residents reported as 0 because only arrays counted).
            auto countOf = [](const std::shared_ptr<nlohmann::json>& j) -> int {
                if (!j) return 0;
                if (j->is_array()) return static_cast<int>(j->size());
                if (j->is_number_integer()) return j->get<int>();
                if (j->is_object()) {
                    if (j->contains("count") && (*j)["count"].is_number_integer())
                        return (*j)["count"].get<int>();
                    if (j->contains("spawned") && (*j)["spawned"].is_array())
                        return static_cast<int>((*j)["spawned"].size());
                }
                return 0;
            };
            // M0 (WorldForgeV2Plan §5 M0): a blocked walkability gate REFUSES the site.
            // Owner ruling 2026-10-14: recorded refused, NOT checkpointed (the voxels stay
            // in memory until restream), retried after the generator is fixed.
            const nlohmann::json walk = plan->walkability ? *plan->walkability
                                                           : nlohmann::json::object();
            const nlohmann::json gate = SettlementBuildService::gateOutcome(walk, plan->allowUnwalkable);
            if (gate.value("fails_build", false)) {
                const std::string err = gate.value("error", std::string("unwalkable (walkability gate)"));
                auto& re = s->ledger.ensure(st.id, st.tier);
                re.status = "refused";
                re.error = err;
                re.map = plan->map;   // M5a: the map the refused site was planned from stays on record (L4 run 1 lost it)
                // M6-1: the lots' rows are written for a refused site too - its buildings stand; only the closure failed
                re.lots = WorldForgeLedger::lotRows(plan->queuedBuilds, plan->lotFailures ? *plan->lotFailures : nlohmann::json::array());
                re.stages = {{"ground", "done"}, {"lots", "done"}, {"closure", "blocked"}};
                persistLedger(*s);
                s->outcomes.push_back({{"id", st.id}, {"tier", st.tier}, {"status", "refused"},
                                       {"error", err}, {"walkability", walk}, {"gate", gate}});
                LOG_WARN_FMT("WorldForge", "[WORLDFORGE] site " << st.id << " (" << st.tier
                             << ") REFUSED: " << err << " - not checkpointed");
                ++s->idx;
                queueNextSite(s);
                return;
            }
            auto& e = s->ledger.ensure(st.id, st.tier);
            e.status = "built";
            e.buildings = plan->queuedBuilds.is_array()
                ? static_cast<int>(plan->queuedBuilds.size()) : 0;
            e.lotFailures = countOf(plan->lotFailures);
            e.residents = countOf(plan->residents);
            e.map = plan->map;   // M5a: the settlement map the site was realized from (out of the plan hash)
            e.lots = WorldForgeLedger::lotRows(plan->queuedBuilds, plan->lotFailures ? *plan->lotFailures : nlohmann::json::array());   // M6-1
            e.stages = {{"ground", "done"}, {"lots", "done"}, {"closure", "done"}};
            // O67 (pm_chain736.txt): each realized lot's BUILT extent - the structure the build registered on the lot's
            // footprint (its own bounding box; nothing is measured from voxels) - so a far massing box can be as tall
            // as the building. A lot with no registered structure gets no "bounds".
            /* PORT-TODO(voxfound): on the canvas-sink path no building registers a category "structure" record
               (StructureForge.cpp, the PORT-TODO after the sink's locations), so the loop below finds none and no lot row
               gets "bounds" (M7's far massing then has no height for the lot). What it needs: either a
               PlacedObjectManager::registerStructure record per sink-built building (world CUBE box of the shell, the
               typology as its type, "assembly_plan" / "building" metadata, and a remove() that clears through the
               1/8 m store instead of the old chunk path), or this loop reading the sink's own registry
               (VoxFoundWorld::voxFoundStructures: lo / hi in 1/8 m voxels, floor, id) through a host callback. */
            if (s->deps.settlement.placedObjects && plan->map.is_object() && e.lots.is_array()) {
                const SettlementMap smap = SettlementMap::fromJson(plan->map);
                const auto objects = s->deps.settlement.placedObjects->list();
                for (auto& row : e.lots) {
                    if (!row.is_object() || row.value("status", std::string()) != "realized") continue;
                    const int plot = row.value("plot", row.value("lot", -1));
                    for (const auto& l : smap.lots) {
                        if (l.id != plot) continue;
                        const int fx0 = smap.originX + l.footprint.x, fx1 = fx0 + l.footprint.w - 1, fz0 = smap.originZ + l.footprint.z, fz1 = fz0 + l.footprint.d - 1;
                        const PlacedObject* at = nullptr; int best = 0;
                        for (const auto& o : objects) {
                            if (o.category != "structure") continue;
                            const int ox = std::min(fx1, o.boundingMax.x) - std::max(fx0, o.boundingMin.x) + 1, oz = std::min(fz1, o.boundingMax.z) - std::max(fz0, o.boundingMin.z) + 1;
                            if (ox > 0 && oz > 0 && ox * oz > best) { best = ox * oz; at = &o; }
                        }
                        if (at) row["bounds"] = nlohmann::json::array({at->boundingMin.x, at->boundingMin.y, at->boundingMin.z, at->boundingMax.x, at->boundingMax.y, at->boundingMax.z});
                        break;
                    }
                }
            }
            persistLedger(*s);
            if (s->deps.checkpointWorld) s->deps.checkpointWorld();
            s->outcomes.push_back({{"id", st.id}, {"tier", st.tier}, {"status", "built"},
                                   {"buildings", e.buildings},
                                   {"lot_failures", e.lotFailures},
                                   {"residents", e.residents}});
            LOG_INFO_FMT("WorldForge", "[WORLDFORGE] site " << st.id << " (" << st.tier
                         << ") BUILT: " << e.buildings << " buildings, " << e.residents
                         << " residents spawned by the build (it asks for none - the ResidentSpawner spawns them from the buildings' locations), "
                         << e.lotFailures << " lot failures");
            ++s->idx;
            queueNextSite(s);
        });
    });
}

float siteFocusRadius(const WorldForgeSite& site) {
    return 0.5f * std::sqrt(static_cast<float>(site.width * site.width +
                                               site.depth * site.depth)) + 64.0f;
}

void queueResidencyPoll(const std::shared_ptr<BuildState>& s) {
    const int siteId = s->queue[s->idx];
    s->jobs->addUnit(s->jobId, "site " + std::to_string(siteId) + ": residency", [s, siteId] {
        const WorldForgeSite& site = s->deps.plan->sites()[siteId];
        // Re-issue the focus EVERY poll: the editor's driver WALKS the streaming anchor
        // toward the site in steps (an instant far teleport of the anchor is the recorded
        // "spawn-swap never finished booting" streaming fragility — the anchor must move
        // like a fast player, which is the exercised path).
        if (s->deps.focusResidency)
            s->deps.focusResidency(glm::vec3(static_cast<float>(site.pos.x), site.surfaceY,
                                             static_cast<float>(site.pos.y)),
                                   siteFocusRadius(site));
        const bool ready = !s->deps.residencyReady || s->deps.residencyReady(site);
        if (ready) {
            queuePlanAndBuild(s);
            return;
        }
        if (++s->polls >= s->deps.maxResidencyPolls ||
            std::chrono::steady_clock::now() >= s->pollDeadline) {
            // Bounded wait: a dead/stalled streaming pump surfaces as a refusal, not a hang.
            refuseSite(s, site, "residency_timeout");
            return;
        }
        queueResidencyPoll(s);   // re-poll next frame
    });
}

void queueNextSite(const std::shared_ptr<BuildState>& s) {
    if (s->idx >= s->queue.size()) {
        queueFinal(s);
        return;
    }
    s->polls = 0;
    s->pollDeadline = std::chrono::steady_clock::now() +
                      std::chrono::seconds(std::max(1, s->deps.residencyTimeoutSeconds));
    queueResidencyPoll(s);
}

}  // namespace

WorldForgeBuildService::Deps WorldForgeBuildService::hostDeps(const Host& host) {
    // M6-3: the editor's worldforge_build lambdas, moved here unchanged in what they do (pm_chain640.txt).
    Deps d;
    d.settlement = host.settlement;
    if (!host.chunkManager || !host.generator) return d;   // no world: start() answers "no applied worldforge plan"
    ChunkManager* cm = host.chunkManager;
    WorldGenerator* gen = host.generator;
    d.plan = gen->worldForgeShared();
    d.worldSeed = gen->getSeed();
    if (d.plan && (d.plan->params().siteFloraGate || d.plan->params().siteGroundGate || d.plan->params().siteWayGate))   // M6-8b-0 / -2: a world generated around its sites builds them from the generator's maps
        d.siteMap = [gen](int siteId) { return gen->siteMapJson(siteId); };
    // Residency driver: WALK the streaming anchor toward the site (at most StreamingFocus::kMaxStepPerFrame per
    // poll) instead of teleporting it - an instant far anchor jump is the recorded streaming fragility. The load
    // radii are raised to the site's and restored when the job releases the focus.
    auto savedDist = std::make_shared<std::optional<std::pair<float, float>>>();
    d.focusResidency = [cm, savedDist](const glm::vec3& target, float radius) {
        if (!*savedDist) *savedDist = std::make_pair(cm->loadDistance, cm->unloadDistance);
        cm->loadDistance = std::max(cm->loadDistance, radius);
        cm->unloadDistance = std::max(cm->unloadDistance, radius + 96.0f);
        cm->setStreamingFocusOverride(Core::StreamingFocus::stepToward(cm->streamingAnchor(), target), "worldforge_build");
    };
    d.releaseFocus = [cm, savedDist] {
        cm->clearStreamingFocusOverride("worldforge_build");
        if (*savedDist) {
            cm->loadDistance = (*savedDist)->first;
            cm->unloadDistance = (*savedDist)->second;
            savedDist->reset();
        }
    };
    // Ready when the footprint's centre + corners all have their surface chunk resident (the settlement's
    // grounding gate then re-verifies every column for real).
    d.residencyReady = [cm, gen](const WorldForgeSite& site) {
        auto resident = [&](int wx, int wz) {
            const int sy = gen->sampleSurface(wx, wz).surfaceY;
            return chunkResident(*cm, glm::ivec3(wx, sy, wz));
        };
        const int hw = site.width / 2, hd = site.depth / 2;
        return resident(site.pos.x, site.pos.y) && resident(site.pos.x - hw, site.pos.y - hd) && resident(site.pos.x + hw, site.pos.y - hd) &&
               resident(site.pos.x - hw, site.pos.y + hd) && resident(site.pos.x + hw, site.pos.y + hd);
    };
    if (WorldStorage* storage = cm->getWorldStorage()) {
        d.loadLedger = [storage] { return storage->hasMeta("worldforge_ledger") ? storage->getMeta("worldforge_ledger") : std::string(); };
        d.saveLedger = [storage](const std::string& s) { storage->setMeta("worldforge_ledger", s); };
        // Checkpoint = chunks AND placed-object records AND locations together (records save only where chunks
        // save; chunks alone would leave voxels without their records on reload; locations are what make the
        // site's residents respawnable).
        PlacedObjectManager* pom = host.placedObjects;
        LocationRegistry* loc = host.locations;
        d.checkpointWorld = [cm, pom, loc, saveVoxels = host.saveVoxels] {
            // PORTED (voxfound): ChunkManager::saveAllChunks is gone - the voxels are saved by the host's seam.
            if (saveVoxels) saveVoxels();
            else LOG_WARN("WorldForge", "[WORLDFORGE] checkpoint: the host gave no voxel save (Host::saveVoxels) - object records and locations are saved WITHOUT the site's voxels");
            if (WorldStorage* ws = cm->getWorldStorage()) {
                if (pom) pom->saveToDb(ws->getDb());
                if (loc) ws->setMeta("locations", loc->toJson().dump());
            }
        };
    }
    d.residencyTimeoutSeconds = std::max(5, host.residencyTimeoutSeconds);
    return d;
}

MainThreadJobs::Id WorldForgeBuildService::start(MainThreadJobs& jobs, const Deps& deps,
                                                 const std::vector<int>& siteFilter,
                                                 nlohmann::json& immediateResult) {
    if (!deps.plan) {
        const auto id = jobs.start("worldforge_build", "worldforge: no plan");
        jobs.mergeResult(id, {{"error", "no applied worldforge plan"}});
        jobs.seal(id);
        immediateResult = {{"error", "no applied worldforge plan"}, {"job_id", id}};
        return id;
    }
    // never twice, both ways (the re-audit of M6, pm_chain686.txt): one worldforge build per queue at a time - a
    // commanded build while another (a lazy site's, or an earlier command's) is running is refused, not interleaved
    for (const auto& j : jobs.listJson())
        if (j.value("type", std::string()) == "worldforge_build" && j.value("state", std::string()) == "running") {
            const std::string err = "another worldforge build is running (job " + std::to_string(j.value("id", 0ull)) + ") - wait for it or cancel it";
            const auto id = jobs.start("worldforge_refused", "worldforge: busy");
            jobs.mergeResult(id, {{"error", err}});
            jobs.seal(id);
            immediateResult = {{"error", err}, {"job_id", id}};
            return id;
        }
    auto s = std::make_shared<BuildState>();
    s->deps = deps;
    s->jobs = &jobs;
    if (!s->deps.planSettlement)
        s->deps.planSettlement = [d = s->deps.settlement](const nlohmann::json& params) {
            return SettlementBuildService::plan(params, d);
        };
    if (deps.loadLedger) s->ledger = WorldForgeLedger::fromJson(deps.loadLedger());
    const uint64_t liveHash = deps.plan->planHash();
    if (s->ledger.stale(liveHash)) {
        // Sites were built against a DIFFERENT plan (params/seed edited since). Surface it —
        // building this plan's sites into that world would interleave two plans' output.
        const std::string err = "worldforge ledger is stale (built against plan " +
                                std::to_string(s->ledger.planHash) + ", live plan " +
                                std::to_string(liveHash) +
                                ") — regenerate the world or clear world_meta[worldforge_ledger]";
        const auto id = jobs.start("worldforge_build", "worldforge: stale ledger");
        jobs.mergeResult(id, {{"error", err}});
        jobs.seal(id);
        immediateResult = {{"error", err}, {"job_id", id}};
        return id;
    }
    s->ledger.planHash = liveHash;
    for (const int id : realizationOrder(*deps.plan)) {
        if (!siteFilter.empty() &&
            std::find(siteFilter.begin(), siteFilter.end(), id) == siteFilter.end())
            continue;
        if (const auto* e = s->ledger.find(id); e && e->status == "built") continue;
        s->queue.push_back(id);
    }
    s->jobId = jobs.start("worldforge_build",
                          "worldforge: " + std::to_string(s->queue.size()) + " sites");
    // M0: a cancelled job releases the focus on the next main-thread tick (never leaks the
    // raised load radii; WorldForgeBuildFlowTest.FocusIsReleasedWhenTheJobIsCancelled).
    jobs.setCancelHook(s->jobId, [s] { s->releaseFocusOnce(); });
    immediateResult = {{"success", true},
                       {"job_id", s->jobId},
                       {"sites_queued", static_cast<int>(s->queue.size())},
                       {"plan_hash", std::to_string(liveHash)}};
    queueNextSite(s);
    return s->jobId;
}

bool WorldForgeLazyRealizer::siteResident(ChunkManager& cm, WorldGenerator& gen, const WorldForgeSite& site, const Deps& d,
                                          glm::ivec3* boxMin, glm::ivec3* boxMax) {
    const int x0 = site.pos.x - site.width / 2 - d.marginU, x1 = site.pos.x + site.width / 2 + d.marginU;
    const int z0 = site.pos.y - site.depth / 2 - d.marginU, z1 = site.pos.y + site.depth / 2 + d.marginU;
    const int step = std::max(1, d.sampleStride);
    // the cheap refusal first: the centre's surface chunk (most sites are nowhere near the player)
    if (!chunkResident(cm, glm::ivec3(site.pos.x, gen.sampleSurface(site.pos.x, site.pos.y).surfaceY, site.pos.y))) return false;
    int lo = INT_MAX, hi = INT_MIN;
    for (int x = x0;; x += step) {
        if (x > x1) x = x1;
        for (int z = z0;; z += step) {
            if (z > z1) z = z1;
            const int sy = gen.sampleSurface(x, z).surfaceY;
            if (!chunkResident(cm, glm::ivec3(x, sy, z))) return false;
            lo = std::min(lo, sy); hi = std::max(hi, sy);
            if (z == z1) break;
        }
        if (x == x1) break;
    }
    if (boxMin) *boxMin = glm::ivec3(x0, lo - d.belowU, z0);
    if (boxMax) *boxMax = glm::ivec3(x1, hi + d.aboveU, z1);
    return true;
}

static const char* kLazyHolder = "worldforge_lazy";

WorldForgeBuildService::Deps WorldForgeLazyRealizer::buildDeps() const {
    WorldForgeBuildService::Deps deps = WorldForgeBuildService::hostDeps(m_deps.host);
    if (!deps.loadLedger && m_deps.loadLedger) { deps.loadLedger = m_deps.loadLedger; deps.saveLedger = m_deps.saveLedger; }
    if (!deps.loadLedger) {   // neither the world nor the host has a store: the realizer's own, shared with the job
        deps.loadLedger = [mem = m_ledgerMem] { return *mem; };
        deps.saveLedger = [mem = m_ledgerMem](const std::string& s) { *mem = s; };
    }
    return deps;
}

// The audit of M6-7a (pm_chain675.txt): only what the JOB made goes - records and locations that did not exist when
// it began, and the box's chunks that are changed now and were not changed then. A chunk the player had already
// changed is kept, build marks and all (kept_dirty_chunks) - the lesser harm.
void WorldForgeLazyRealizer::undoSite(nlohmann::json& outcome) {
    ChunkManager* cm = m_deps.host.chunkManager;
    if (!cm) return;
    int kept = 0;
    // THE SITE'S POINT LIGHTS: every id the build's addPointLight hook returned (collected at creation), handed back
    // to the host's light store.
    {
        const std::vector<int> made = m_siteLights ? *m_siteLights : std::vector<int>();
        int removed = 0;
        if (m_deps.host.removePointLight)
            for (const int id : made) removed += m_deps.host.removePointLight(id) ? 1 : 0;
        outcome["lights_made"] = made.size();
        outcome["removed_lights"] = removed;
        if (!made.empty() && !m_deps.host.removePointLight) {
            outcome["lights_not_removed"] = true;
            LOG_WARN_FMT("WorldForge", "[WORLDFORGE] lazy: site " << m_activeSite << " undone WITHOUT its " << made.size() << " point lights (the host gave no Host::removePointLight)");
        }
        if (m_siteLights) m_siteLights->clear();
    }
    // THE SITE'S ITEM PROPS: each has a category "item" record the job made; the prop manager's own removal takes the
    // prop, its kinematic object and the record together. Before the records are forgotten below.
    {
        int props = 0, propsLeft = 0, fixtures = 0;
        if (PlacedObjectManager* pom = m_deps.host.placedObjects) {
            const std::unordered_set<std::string> pre(m_preObjects.begin(), m_preObjects.end());
            std::vector<std::string> items, fixtureIds;
            for (const auto& o : pom->list()) {
                if (pre.count(o.id)) continue;
                if (o.category == "item") items.push_back(o.id);
                else if (o.category == "fixture") fixtureIds.push_back(o.id);
            }
            ItemPropManager* ipm = m_deps.host.settlement.itemProps;
            for (const auto& id : items) {
                if (ipm && ipm->removeProp(id)) ++props;
                else ++propsLeft;   // no prop manager, or it does not know the record: the record alone is forgotten below
            }
            // a FIXTURE record owns no voxels (PlacedObjectManager::remove clears none for it), so its own removal is
            // safe here and runs the manager's pre-remove hook (whatever a subsystem derived from the record goes too)
            for (const auto& id : fixtureIds) fixtures += pom->remove(id) ? 1 : 0;
        }
        outcome["removed_item_props"] = props;
        outcome["removed_fixtures"] = fixtures;
        if (propsLeft) outcome["item_records_without_a_prop"] = propsLeft;
    }
    // THE SITE'S VOXELS (rehearsal; was the PORT-TODO stub that left them). The branch dropped every chunk of the held
    // box the job had changed (ChunkStreamingManager::discardChunksInBox) so the ground regenerated. The switched world
    // cannot regenerate a box on demand, so the box was SNAPSHOT before the job (ChunkManager::VoxFoundBoxUndo::take,
    // in update()) and is written back here - cuts, clears, terraces, buildings and furniture alike, and the chunks the
    // player had already changed come back as the player left them (so none is "kept dirty"). The store's own
    // structure registry goes back with it. No snapshot (a host whose store offers none) = the voxels STAY and the
    // outcome says so.
    outcome["discarded_chunks"] = 0;
    const ChunkManager::VoxFoundBoxUndo& boxUndo = cm->voxFoundBoxUndo();
    if (m_snapshotChunks >= 0 && boxUndo.restore) {
        const ChunkManager::VoxFoundBoxUndoStats st = boxUndo.restore();
        outcome["voxels_not_undone"] = !st.ran;
        outcome["snapshot_chunks"] = st.chunksSnapshotted;
        outcome["snapshot_bytes"] = st.snapshotBytes;
        outcome["restored_chunks"] = st.chunksRestored;
        outcome["restored_voxels"] = st.voxelsRestored;
        outcome["chunks_left_region"] = st.chunksLeftRegion;
        outcome["chunks_changed_outside_snapshot"] = st.chunksChangedOutside;
        outcome["snapshot_chunks_added_on_arrival"] = st.chunksAddedOnArrival;   // the 32nd audit: kept as they entered the box mid-job
        outcome["removed_structures"] = st.structuresRemoved;
        outcome["structure_leftovers_removed"] = {{"lights", st.structureLightsRemoved}, {"props", st.structurePropsRemoved}, {"fixtures", st.structureFixturesRemoved}};
        if (!st.ran) LOG_WARN_FMT("WorldForge", "[WORLDFORGE] lazy: site " << m_activeSite << " undone WITHOUT its voxels (the box snapshot was gone when the restore was asked)");
        else LOG_INFO_FMT("WorldForge", "[WORLDFORGE] lazy: site " << m_activeSite << " undone: " << st.voxelsRestored << " voxels written back in " << st.chunksRestored << " of "
                          << st.chunksSnapshotted << " snapshot chunks (" << st.chunksLeftRegion << " had left the region, " << st.chunksChangedOutside
                          << " chunks changed OUTSIDE the snapshot and were not undone), " << st.structuresRemoved << " structure-registry entries removed");
    } else {
        outcome["voxels_not_undone"] = true;
        LOG_WARN_FMT("WorldForge", "[WORLDFORGE] lazy: site " << m_activeSite << " undone WITHOUT its voxels (the world offers no box snapshot: ChunkManager::voxFoundBoxUndo is unset) - lights, props, records and locations only");
    }
    m_snapshotChunks = -1;
    outcome["kept_dirty_chunks"] = kept;
    outcome["forgotten_objects"] = m_deps.host.placedObjects ? m_deps.host.placedObjects->forgetRecordsNotIn(m_preObjects) : size_t(0);
    int removedLocations = 0;
    if (LocationRegistry* loc = m_deps.host.locations) {
        std::vector<std::string> ids;
        for (const auto& kv : loc->getAllLocations())
            if (std::find(m_preLocations.begin(), m_preLocations.end(), kv.first) == m_preLocations.end()) ids.push_back(kv.first);
        for (const auto& id : ids) removedLocations += loc->removeLocation(id) ? 1 : 0;
    }
    outcome["removed_locations"] = removedLocations;
}

void WorldForgeLazyRealizer::dropSnapshot() {
    if (m_snapshotChunks < 0) return;
    m_snapshotChunks = -1;
    ChunkManager* cm = m_deps.host.chunkManager;
    if (cm && cm->voxFoundBoxUndo().drop) cm->voxFoundBoxUndo().drop();
}

WorldForgeLazyRealizer::~WorldForgeLazyRealizer() {
    if (m_activeSite < 0) return;
    ChunkManager* cm = m_deps.host.chunkManager;
    if (m_deps.jobs) {
        const nlohmann::json st = m_deps.jobs->statusJson(m_activeJob);
        const std::string state = st.is_null() ? std::string("gone") : st.value("state", std::string());
        // the re-audit (pm_chain686.txt): a site the LEDGER calls built is not undone (the job is still "running"
        // between its checkpoint and its last unit); a job something else cancelled mid-way is undone too
        bool built = false;
        {
            const WorldForgeBuildService::Deps deps = buildDeps();
            if (deps.loadLedger)   // none when the generator is gone (generatorGone): the site counts as not built
                for (const auto& e : WorldForgeLedger::fromJson(deps.loadLedger()).sites) if (e.id == m_activeSite && e.status == "built") built = true;
        }
        if (!built && (state == "running" || state == "cancelled")) {   // an unfinished site leaves nothing behind (D88 a)
            if (state == "running") m_deps.jobs->cancel(m_activeJob);
            nlohmann::json outcome = nlohmann::json::object();
            undoSite(outcome);
            LOG_WARN_FMT("WorldForge", "[WORLDFORGE] lazy: destroyed while site " << m_activeSite << " was being realized - job cancelled, site undone: " << outcome.dump());
        }
    }
    dropSnapshot();   // a built site's (or one never undone): the box snapshot does not outlive the realizer
    if (cm) lazyHoldClear(*cm, kLazyHolder);
}

void WorldForgeLazyRealizer::update() {
    ChunkManager* cm = m_deps.host.chunkManager;
    WorldGenerator* gen = m_deps.host.generator;
    if (!cm || !gen || !m_deps.jobs) return;
    if (m_activeSite >= 0) {
        const nlohmann::json st = m_deps.jobs->statusJson(m_activeJob);
        const std::string state = st.is_null() ? std::string("gone") : st.value("state", std::string());
        if (state == "running") return;
        const WorldForgeBuildService::Deps deps = buildDeps();
        nlohmann::json outcome = {{"id", m_activeSite}, {"status", state == "complete" ? "unknown" : state}, {"error", ""}};
        bool attempted = (state == "cancelled");   // cancelled mid-way: units may have run
        const WorldForgeLedger ledger = WorldForgeLedger::fromJson(deps.loadLedger());
        for (const auto& e : ledger.sites)
            if (e.id == m_activeSite) {
                if (state == "complete") { outcome["status"] = e.status; outcome["error"] = e.error; outcome["buildings"] = e.buildings; }
                if (e.stages.is_object()) attempted = true;   // the build ran to its gate (M6-1 writes stages only then)
                if (e.status == "built") m_knownBuilt.push_back(e.id);
            }
        // M6-7a (the owner's ruling of 2026-10-14: a refused site is NOT checkpointed) + its audit: a site that was
        // ATTEMPTED and did not end "built" is undone; a residency or plan-time refusal wrote nothing and drops nothing.
        if (outcome.value("status", std::string()) != "built" && attempted) undoSite(outcome);
        dropSnapshot();   // built, or refused before anything was written: the snapshot is not needed
        if (m_siteLights) m_siteLights->clear();
        lazyHoldClear(*cm, kLazyHolder);
        LOG_INFO_FMT("WorldForge", "[WORLDFORGE] lazy: site " << m_activeSite << " " << outcome.value("status", std::string("?"))
                     << (outcome.value("error", std::string()).empty() ? "" : ": ") << outcome.value("error", std::string()));
        m_outcomes.push_back(std::move(outcome));
        m_activeSite = -1; m_activeJob = 0;
        return;   // the next site is looked for on a later update
    }
    if ((m_calls++ % kLookEvery) != 0) return;
    const std::shared_ptr<const WorldForgePlan> plan = gen->worldForgeShared();
    if (!plan) return;
    // never twice (the audit): nothing starts while ANY worldforge build is in the queue - this realizer's or a commanded one
    for (const auto& j : m_deps.jobs->listJson())
        if ((j.value("type", std::string()) == "worldforge_build" || j.value("type", std::string()) == "build_settlement") &&
            j.value("state", std::string()) == "running") return;
    for (const auto& site : plan->sites()) {
        if (std::find(m_started.begin(), m_started.end(), site.id) != m_started.end()) continue;   // one try per session
        if (std::find(m_knownBuilt.begin(), m_knownBuilt.end(), site.id) != m_knownBuilt.end()) continue;
        auto cy = m_centreY.find(site.id);
        if (cy == m_centreY.end()) cy = m_centreY.emplace(site.id, gen->sampleSurface(site.pos.x, site.pos.y).surfaceY).first;
        if (!chunkResident(*cm, glm::ivec3(site.pos.x, cy->second, site.pos.y))) continue;   // the cheap refusal: most sites are far away
        glm::ivec3 mn, mx;
        if (!siteResident(*cm, *gen, site, m_deps, &mn, &mx)) continue;
        // the ledger is read NOW, every time a site is about to start (another job may have built it since)
        WorldForgeBuildService::Deps deps = buildDeps();
        WorldForgeLedger ledger = WorldForgeLedger::fromJson(deps.loadLedger());
        if (ledger.stale(plan->planHash())) return;   // built against another plan: never interleave two plans' towns
        if (const auto* e = ledger.find(site.id); e && e->status == "built") { m_knownBuilt.push_back(site.id); continue; }
        // what exists before the job, so an undo removes only what the job made
        m_preObjects.clear(); m_preLocations.clear(); m_preDirtyChunks.clear();
        if (m_deps.host.placedObjects) for (const auto& o : m_deps.host.placedObjects->list()) m_preObjects.push_back(o.id);
        if (m_deps.host.locations) for (const auto& kv : m_deps.host.locations->getAllLocations()) m_preLocations.push_back(kv.first);
        // m_preDirtyChunks stays empty on the switched world: the undo no longer discards chunks, it writes back the
        // box snapshot taken below - which holds the chunks the player had already changed as the player left them.
        lazyHoldSet(*cm, kLazyHolder, mn, mx);
        m_holdMin = mn; m_holdMax = mx;
        // rehearsal (the undo on the switched world): every point light the site's build makes is noted as it is made
        // (the wrapper shares the list, never `this`), and the box is snapshot before the first unit runs
        m_siteLights = std::make_shared<std::vector<int>>();
        if (auto inner = deps.settlement.addPointLight)
            deps.settlement.addPointLight = [inner, ids = m_siteLights](const glm::vec3& p, const glm::vec3& c, float intensity, float radius) {
                const int id = inner(p, c, intensity, radius);
                if (id >= 0) ids->push_back(id);
                return id;
            };
        m_snapshotChunks = cm->voxFoundBoxUndo().take ? cm->voxFoundBoxUndo().take(mn, mx) : -1;
        // (the 32nd audit: planSettlementWith is handed THIS job's settlement deps - the light-noting wrapper above
        // included; a plan made through the older seam with the host's own copy makes lights the undo never hears of)
        if (m_deps.planSettlementWith) deps.planSettlement = [with = m_deps.planSettlementWith, settle = deps.settlement](const nlohmann::json& params) { return with(params, settle); };
        else if (m_deps.planSettlement) deps.planSettlement = m_deps.planSettlement;
        else if (m_deps.debugRefuseNext && m_deps.debugRefuseNext()) {   // REHEARSAL-DIAG: the whole build, then one route marked blocked
            LOG_WARN_FMT("WorldForge", "[WORLDFORGE] lazy: REHEARSAL-DIAG debug_refuse_next - site " << site.id << " will be built whole and then refused");
            deps.planSettlement = [settle = deps.settlement](const nlohmann::json& params) {
                SettlementBuildService::Plan p = SettlementBuildService::plan(params, settle);
                if (p.ok() && p.walkability)
                    p.units.push_back({"REHEARSAL-DIAG: one route marked blocked", [w = p.walkability] { if (w->is_object()) (*w)["blocked"] = w->value("blocked", 0) + 1; }});
                return p;
            };
        }
        // O53 (pm_chain681.txt): the save paths skip held chunks, and the orchestrator checkpoints a BUILT site from
        // inside its job - so the hold is released at that moment (the site is built; the hold's work is over)
        if (deps.checkpointWorld)
            deps.checkpointWorld = [inner = deps.checkpointWorld, cm] { lazyHoldClear(*cm, kLazyHolder); inner(); };
        // the ground is already there: no residency walk, nothing moves the streaming anchor
        deps.focusResidency = nullptr; deps.residencyReady = nullptr; deps.releaseFocus = nullptr;
        nlohmann::json immediate;
        m_activeJob = WorldForgeBuildService::start(*m_deps.jobs, deps, {site.id}, immediate);
        m_activeSite = site.id;
        m_started.push_back(site.id);
        LOG_INFO_FMT("WorldForge", "[WORLDFORGE] lazy: site " << site.id << " (" << site.tier << ") - its ground is resident; realizing (hold "
                     << mn.x << "," << mn.y << "," << mn.z << " .. " << mx.x << "," << mx.y << "," << mx.z << ")");
        return;
    }
}

nlohmann::json WorldForgeLazyRealizer::status() const {
    return {{"active_site", m_activeSite}, {"started", m_started}, {"outcomes", m_outcomes},
            {"holds", m_deps.host.chunkManager ? lazyHoldCount(*m_deps.host.chunkManager) : 0},
            {"margin_u", m_deps.marginU}, {"below_u", m_deps.belowU}, {"above_u", m_deps.aboveU}, {"sample_stride", m_deps.sampleStride},
            {"look_every_updates", kLookEvery}};
}

}  // namespace Core
}  // namespace Phyxel
