#include "core/WorldForgeBuildService.h"

#include "utils/Logger.h"
#include "core/ChunkManager.h"
#include "core/WorldGenerator.h"
#include "core/PlacedObjectManager.h"
#include "core/LocationRegistry.h"
#include "core/StreamingFocus.h"
#include "core/WorldStorage.h"
#include <optional>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace Phyxel {
namespace Core {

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
            persistLedger(*s);
            if (s->deps.checkpointWorld) s->deps.checkpointWorld();
            s->outcomes.push_back({{"id", st.id}, {"tier", st.tier}, {"status", "built"},
                                   {"buildings", e.buildings},
                                   {"lot_failures", e.lotFailures},
                                   {"residents", e.residents}});
            LOG_INFO_FMT("WorldForge", "[WORLDFORGE] site " << st.id << " (" << st.tier
                         << ") BUILT: " << e.buildings << " buildings, " << e.residents
                         << " residents, " << e.lotFailures << " lot failures");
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
            return cm->getChunkAtFast(glm::ivec3(wx, sy, wz)) != nullptr;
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
        d.checkpointWorld = [cm, pom, loc] {
            cm->saveAllChunks();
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

}  // namespace Core
}  // namespace Phyxel
