#include <gtest/gtest.h>
#include <chrono>
#include <thread>

#include <cmath>

#include "core/FlowField.h"
#include "core/HydrologyMap.h"
#include "core/MainThreadJobs.h"
#include "core/WaterBodyIndex.h"
#include "core/WorldForgeBuildService.h"
#include "core/WorldForgeLedger.h"
#include "core/WorldForgePlan.h"

using namespace Phyxel;
using Core::MainThreadJobs;
using Core::SettlementBuildService;
using Core::WorldForgeBuildService;

// ============================================================================
// WorldForge M2 — the realization orchestrator, headless (docs/WorldForge.md).
// The state machine's effects all go through Deps functions, so the whole flow
// (residency → plan → build units → ledger checkpoint) drives via
// MainThreadJobs::tick() with stubs — no world, no editor. Red-before-green:
// the flow tests ran RED against a stub start() that sealed an empty job.
// ============================================================================

namespace {

// Flat viable terrain: every cell dry and buildable; pins make siting deterministic.
float flatHeight(float, float) { return 30.0f; }

std::shared_ptr<const WorldForgePlan> makePlan(int siteCount = 3) {
    static HydrologyMap hydro(flatHeight, 0.0f, 0.0f, 48, 48, 32.0f, 16.0f);
    static FlowField flow(flatHeight, 0.0f, 0.0f, 48, 48, 32.0f, 16.0f, /*threshold=*/1 << 20);
    static WaterBodyIndex bodies(hydro, flatHeight);
    WorldForgeParams p;
    p.enabled = true;
    p.siteCount = siteCount;
    p.regionRadius = 700.0f;
    p.minSpacing = 200.0f;
    p.sitePins = {{400, 400}, {700, 700}, {400, 1000}};
    return WorldForgePlan::bake(p, 42, flatHeight, hydro, flow, bodies,
                                [](int, int) { return std::string("Grass"); },
                                [](int, int) { return 30; },
                                [](float x, float z) { return flow.channelAt(x, z); });
}

struct Harness {
    std::shared_ptr<const WorldForgePlan> plan = makePlan();
    MainThreadJobs jobs;
    WorldForgeBuildService::Deps deps;
    std::string ledgerStore;                 // the fake world_meta slot
    int checkpoints = 0;
    int focusCalls = 0, releaseCalls = 0;
    std::vector<uint32_t> plannedSites;      // seeds, in settlement-planning invocation order

    Harness() {
        deps.plan = plan;
        deps.worldSeed = 42;
        deps.loadLedger = [this] { return ledgerStore; };
        deps.saveLedger = [this](const std::string& s) { ledgerStore = s; };
        deps.checkpointWorld = [this] { ++checkpoints; };
        deps.focusResidency = [this](const glm::vec3&, float) { ++focusCalls; };
        deps.releaseFocus = [this] { ++releaseCalls; };
        deps.residencyReady = [](const WorldForgeSite&) { return true; };
        deps.planSettlement = [this](const nlohmann::json& params) {
            plannedSites.push_back(params.value("seed", 0u));   // record call order by seed
            SettlementBuildService::Plan p;
            p.settlement = {{"buildings", 4}};
            p.queuedBuilds = nlohmann::json::array({1, 2, 3, 4});
            p.jobLabel = "stub settlement";
            p.residents = std::make_shared<nlohmann::json>(nlohmann::json::array({1, 2}));
            p.lotFailures = std::make_shared<nlohmann::json>(nlohmann::json::array());
            p.paths = std::make_shared<nlohmann::json>();
            p.yardProps = std::make_shared<nlohmann::json>();
            p.units.push_back({"stub unit", [] {}});
            return p;
        };
    }

    // Drive the job to completion (bounded — a hang is a failure, not a wait).
    nlohmann::json run(MainThreadJobs::Id id, int maxTicks = 100000) {
        for (int i = 0; i < maxTicks; ++i) {
            jobs.tick(1);
            const auto st = jobs.statusJson(id);
            if (!st.is_null() && st.value("state", std::string()) == "complete") return st;
        }
        return {{"error", "job did not complete within tick budget"}};
    }
};

}  // namespace

// ── Pure derivations (pinned) ───────────────────────────────────────────────

TEST(WorldForgeBuildFlowTest, SettlementParamsDerivedFromSite) {
    auto plan = makePlan();
    ASSERT_FALSE(plan->sites().empty());
    const auto& s = plan->sites()[0];
    const auto params = WorldForgeBuildService::settlementParamsFor(*plan, s);
    EXPECT_EQ(params.value("seed", 0u), s.seed) << "the plan's derived seed must reach the build";
    EXPECT_EQ(params.value("tier", std::string()), s.tier);
    EXPECT_EQ(params.value("width", 0), s.width);
    EXPECT_EQ(params.value("depth", 0), s.depth);
    EXPECT_EQ(params["position"].value("x", 1 << 30), s.pos.x - s.width / 2);   // min corner
    EXPECT_TRUE(params.value("terrain", false));
    EXPECT_FALSE(params.value("async", true)) << "units are spliced, not nested-async";
    EXPECT_FALSE(params.value("residents", true))
        << "remote sites spawn NO residents (they fall through evicted chunks and don't "
           "persist — measured live 2026-08-16; see StructurePipelineGaps)";
    // M5a: the recipe's era and every arriving road as a site-local entry inside the rect
    EXPECT_EQ(params.value("era", std::string()), plan->params().era);
    ASSERT_TRUE(params.contains("entries") && params["entries"].is_array());
    int arriving = 0;
    for (const auto& r : plan->roads()) if (r.a == s.id || r.b == s.id) ++arriving;
    EXPECT_EQ(static_cast<int>(params["entries"].size()), arriving) << "one entry per arriving road";
    for (const auto& e : params["entries"]) {
        EXPECT_GE(e.value("x", -1), 0); EXPECT_LT(e.value("x", 1 << 30), s.width);
        EXPECT_GE(e.value("z", -1), 0); EXPECT_LT(e.value("z", 1 << 30), s.depth);
        EXPECT_GE(e.value("cls", 0), 1);
    }
}

// Road-arrival orientation: the settlement's street axis follows the FIRST road arriving
// at the site (the main street should MEET the road, not sit perpendicular to it on a
// whim). Expected axis computed from the plan's own road geometry — never hardcoded.
TEST(WorldForgeBuildFlowTest, SettlementParamsCarryArrivalAxis) {
    auto plan = makePlan();
    ASSERT_FALSE(plan->roads().empty());
    // First site that has a road touching it, in road order (the derivation's contract).
    for (const auto& s : plan->sites()) {
        const WorldForgeRoad* arriving = nullptr;
        bool atA = false;
        for (const auto& r : plan->roads())
            if (r.a == s.id || r.b == s.id) {
                arriving = &r;
                atA = (r.a == s.id);
                break;
            }
        if (!arriving || arriving->centerline.size() < 2) continue;
        // Direction of the road AT the site's end of the centerline.
        const auto& cl = arriving->centerline;
        const glm::vec2 dir = atA ? (cl[0] - cl[1]) : (cl[cl.size() - 1] - cl[cl.size() - 2]);
        const std::string expected = std::abs(dir.x) >= std::abs(dir.y) ? "x" : "z";
        const auto params = WorldForgeBuildService::settlementParamsFor(*plan, s);
        // Lateral half of the junction: the arrival CENTER in site-local cross coords, so
        // the street band can line up with the road head-on. Expected from the same road
        // end geometry the axis came from.
        const glm::vec2 end = atA ? cl.front() : cl.back();
        const int expectedOffset = expected == "x"
            ? static_cast<int>(std::lround(end.y)) - (s.pos.y - s.depth / 2)
            : static_cast<int>(std::lround(end.x)) - (s.pos.x - s.width / 2);
        EXPECT_EQ(params.value("street_offset", -9999), expectedOffset)
            << "site " << s.id << " must carry the road's arrival offset";
        EXPECT_EQ(params.value("street_axis", std::string("<absent>")), expected)
            << "site " << s.id << " must orient its street along the arriving road\n"
            << "params: " << params.dump() << "\nroads:"
            << [&] {
                   std::string out;
                   for (const auto& r : plan->roads())
                       out += " (" + std::to_string(r.a) + "-" + std::to_string(r.b) +
                              " pts " + std::to_string(r.centerline.size()) + ")";
                   return out;
               }();
        return;   // one verified site suffices
    }
    FAIL() << "no site with an arriving road found";
}

TEST(WorldForgeBuildFlowTest, RealizationOrderTownFirst) {
    auto plan = makePlan();
    const auto order = WorldForgeBuildService::realizationOrder(*plan);
    ASSERT_EQ(order.size(), plan->sites().size());
    EXPECT_EQ(plan->sites()[order[0]].tier, "town");
    int lastRank = 4;
    for (const int id : order) {
        const std::string& t = plan->sites()[id].tier;
        const int r = t == "town" ? 3 : (t == "village" ? 2 : 1);
        EXPECT_LE(r, lastRank);
        lastRank = r;
    }
}

// ── Ledger (serialization; green on first run — pure data) ──────────────────

TEST(WorldForgeLedgerTest, RoundTrip) {
    WorldForgeLedger l;
    l.planHash = 0xDEADBEEFCAFEull;
    auto& a = l.ensure(0, "town");
    a.status = "built";
    a.buildings = 7;
    a.residents = 5;
    auto& b = l.ensure(2, "hamlet");
    b.status = "refused";
    b.error = "residency_timeout";
    const WorldForgeLedger back = WorldForgeLedger::fromJson(l.toJson());
    ASSERT_EQ(back.sites.size(), 2u);
    EXPECT_EQ(back.planHash, l.planHash);
    EXPECT_EQ(back.sites[0].status, "built");
    EXPECT_EQ(back.sites[0].buildings, 7);
    EXPECT_EQ(back.sites[1].error, "residency_timeout");
}

TEST(WorldForgeLedgerTest, StaleDetection) {
    WorldForgeLedger l;
    EXPECT_FALSE(l.stale(123));   // empty ledger is never stale
    l.planHash = 111;
    EXPECT_FALSE(l.stale(111));
    EXPECT_TRUE(l.stale(222));
    EXPECT_EQ(WorldForgeLedger::fromJson("garbage").sites.size(), 0u);
}

// ── The flow itself (RED against the stub start) ────────────────────────────

// Happy path: every site flows residency → plan → units → ledger "built", in tier order,
// with a checkpoint per site and the focus released at the end.
TEST(WorldForgeBuildFlowTest, AllSitesBuildThroughTheLedger) {
    Harness h;
    nlohmann::json immediate;
    const auto id = WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate);
    EXPECT_EQ(immediate.value("sites_queued", -1), 3);
    const auto st = h.run(id);
    ASSERT_EQ(st.value("state", std::string()), "complete") << st.dump();
    const WorldForgeLedger ledger = WorldForgeLedger::fromJson(h.ledgerStore);
    ASSERT_EQ(ledger.sites.size(), 3u) << "every site must be recorded";
    for (const auto& s : ledger.sites) {
        EXPECT_EQ(s.status, "built");
        EXPECT_EQ(s.buildings, 4);
        EXPECT_EQ(s.residents, 2);
    }
    EXPECT_EQ(ledger.planHash, h.plan->planHash());
    EXPECT_EQ(h.checkpoints, 3);
    EXPECT_GE(h.focusCalls, 3);
    EXPECT_GE(h.releaseCalls, 1);
    // Tier order: the town's seed must be the FIRST settlement planned.
    const auto order = WorldForgeBuildService::realizationOrder(*h.plan);
    ASSERT_FALSE(h.plannedSites.empty());
    EXPECT_EQ(h.plannedSites[0], h.plan->sites()[order[0]].seed);
}

// A settlement refusal is RECORDED, never thrown, and the job continues to the next site.
TEST(WorldForgeBuildFlowTest, RefusalRecordedAndJobContinues) {
    Harness h;
    int calls = 0;
    h.deps.planSettlement = [&calls](const nlohmann::json&) {
        ++calls;
        SettlementBuildService::Plan p;
        p.error = {{"error", "terrain too steep - no buildable plot"}};
        return p;
    };
    nlohmann::json immediate;
    const auto id = WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate);
    const auto st = h.run(id);
    ASSERT_EQ(st.value("state", std::string()), "complete");
    EXPECT_EQ(calls, 3) << "a refusal must not stop the remaining sites";
    const WorldForgeLedger ledger = WorldForgeLedger::fromJson(h.ledgerStore);
    ASSERT_EQ(ledger.sites.size(), 3u);
    for (const auto& s : ledger.sites) {
        EXPECT_EQ(s.status, "refused");
        EXPECT_FALSE(s.error.empty());
    }
}

// Residency that never becomes ready refuses with residency_timeout after the poll budget
// — bounded waits, the job completes (the streaming-pump-death failure mode fails LOUDLY).
TEST(WorldForgeBuildFlowTest, ResidencyTimeoutRefusesSite) {
    Harness h;
    h.deps.residencyReady = [](const WorldForgeSite&) { return false; };
    h.deps.maxResidencyPolls = 5;
    int planned = 0;
    h.deps.planSettlement = [&planned](const nlohmann::json&) {
        ++planned;
        SettlementBuildService::Plan p;
        p.error = {{"error", "unreachable"}};
        return p;
    };
    nlohmann::json immediate;
    const auto id = WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate);
    const auto st = h.run(id);
    ASSERT_EQ(st.value("state", std::string()), "complete");
    EXPECT_EQ(planned, 0) << "no settlement may plan without residency";
    const WorldForgeLedger ledger = WorldForgeLedger::fromJson(h.ledgerStore);
    ASSERT_EQ(ledger.sites.size(), 3u);
    for (const auto& s : ledger.sites) EXPECT_EQ(s.error, "residency_timeout");
}

// Idempotent re-run: sites already "built" in the ledger are skipped entirely.
TEST(WorldForgeBuildFlowTest, BuiltSitesSkippedOnRerun) {
    Harness h;
    // First run builds everything.
    nlohmann::json immediate;
    h.run(WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate));
    h.plannedSites.clear();
    h.checkpoints = 0;
    // Second run: nothing to do.
    nlohmann::json immediate2;
    const auto id2 = WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate2);
    const auto st = h.run(id2);
    ASSERT_EQ(st.value("state", std::string()), "complete");
    EXPECT_EQ(immediate2.value("sites_queued", -1), 0);
    EXPECT_TRUE(h.plannedSites.empty()) << "built sites must not re-plan";
}

// Site filter restricts the run to the named ids.
TEST(WorldForgeBuildFlowTest, SiteFilterRestrictsRun) {
    Harness h;
    nlohmann::json immediate;
    const auto id = WorldForgeBuildService::start(h.jobs, h.deps, {1}, immediate);
    EXPECT_EQ(immediate.value("sites_queued", -1), 1);
    h.run(id);
    const WorldForgeLedger ledger = WorldForgeLedger::fromJson(h.ledgerStore);
    int built = 0;
    for (const auto& s : ledger.sites)
        if (s.status == "built") ++built;
    EXPECT_EQ(built, 1);
}

// ── M0 (docs/WorldForgeV2Plan.md §5 M0): a blocked walkability gate REFUSES the site ──
// F7 live baseline 2026-10-14: site 0 (town) and site 5 (village) each had one blocked
// street->door route and were recorded "built" and checkpointed. Owner ruling: mark it
// failed, keep the voxels, do NOT checkpoint, retry after the generator is fixed.
// RED: today the checkpoint unit never reads the gate result.
TEST(WorldForgeBuildFlowTest, UnwalkableSiteIsRefusedNotCheckpointed) {
    Harness h;
    int planned = 0;
    h.deps.planSettlement = [&planned](const nlohmann::json& params) {
        ++planned;
        SettlementBuildService::Plan p;
        p.settlement = {{"buildings", 4}};
        p.queuedBuilds = nlohmann::json::array({1, 2, 3, 4});
        p.jobLabel = "stub settlement";
        p.residents = std::make_shared<nlohmann::json>(nlohmann::json::array());
        p.lotFailures = std::make_shared<nlohmann::json>(nlohmann::json::array());
        p.paths = std::make_shared<nlohmann::json>();
        p.yardProps = std::make_shared<nlohmann::json>();
        // The gate "ran" (as a unit) and found a pinch on the first site only.
        const bool pinched = (planned == 1);
        p.walkability = std::make_shared<nlohmann::json>(nlohmann::json::object());
        p.allowUnwalkable = params.value("allow_unwalkable", false);
        p.units.push_back({"walkability gate", [w = p.walkability, pinched] {
            *w = {{"walkable", pinched ? 27 : 16}, {"blocked", pinched ? 1 : 0}, {"skipped", 0}};
        }});
        return p;
    };
    nlohmann::json immediate;
    const auto id = WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate);
    const auto st = h.run(id);
    ASSERT_EQ(st.value("state", std::string()), "complete");
    EXPECT_EQ(planned, 3) << "a refused site must not stop the remaining sites";
    const WorldForgeLedger ledger = WorldForgeLedger::fromJson(h.ledgerStore);
    ASSERT_EQ(ledger.sites.size(), 3u);
    int refused = 0, built = 0;
    for (const auto& s : ledger.sites) {
        if (s.status == "refused") { ++refused; EXPECT_NE(s.error.find("unwalkable"), std::string::npos) << s.error; }
        if (s.status == "built") ++built;
    }
    EXPECT_EQ(refused, 1) << "the pinched site must be recorded refused, not built";
    EXPECT_EQ(built, 2);
    EXPECT_EQ(h.checkpoints, 2) << "a refused site is NOT checkpointed (its voxels stay in memory until restream)";
    // The job result carries the gate verdict so a caller can see WHY.
    const auto& sites = st["result"]["sites"];
    bool sawGate = false;
    for (const auto& s : sites)
        if (s.value("status", "") == "refused") sawGate = s.contains("walkability");
    EXPECT_TRUE(sawGate) << "the refusal outcome must carry the walkability result";
}

// ── M0 (docs/WorldForgeV2Plan.md §5 M0): the residency focus is ALWAYS released ────────
// The editor's focus driver raises loadDistance/unloadDistance to the site radius and
// restores them in releaseFocus - which only the job's final unit called. A job cancelled
// (or dropped) mid-run leaked the raised radii and the focus hold. RED: cancel -> 0 releases.
TEST(WorldForgeBuildFlowTest, FocusIsReleasedWhenTheJobIsCancelled) {
    Harness h;
    h.deps.residencyReady = [](const WorldForgeSite&) { return false; };   // never ready: polls
    h.deps.maxResidencyPolls = 1 << 20;
    h.deps.residencyTimeoutSeconds = 3600;
    nlohmann::json immediate;
    const auto id = WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate);
    for (int i = 0; i < 20; ++i) h.jobs.tick(1);   // a few residency polls, focus acquired
    ASSERT_GE(h.focusCalls, 1) << "rig: the job must have taken the focus";
    ASSERT_EQ(h.releaseCalls, 0);
    ASSERT_TRUE(h.jobs.cancel(id));
    h.jobs.tick(1);   // the hook runs on the next MAIN-THREAD tick (cancel may come from HTTP)
    h.jobs.tick(1);   // a second tick must not release twice
    EXPECT_EQ(h.releaseCalls, 1)
        << "cancelling the job must release the residency focus (and restore the radii) exactly once";
}

// The settlement -> structure dependency mapping lives in ONE place (Deps::structureDeps).
TEST(WorldForgeBuildFlowTest, StructureDepsAreDerivedFromSettlementDepsCompletely) {
    SettlementBuildService::Deps s;
    int chunkSentinel = 0, poSentinel = 0, tmSentinel = 0, lrSentinel = 0, npcSentinel = 0, ipSentinel = 0;
    s.chunkManager  = reinterpret_cast<Phyxel::ChunkManager*>(&chunkSentinel);
    s.placedObjects = reinterpret_cast<Core::PlacedObjectManager*>(&poSentinel);
    s.templates     = reinterpret_cast<Phyxel::ObjectTemplateManager*>(&tmSentinel);
    s.locations     = reinterpret_cast<Core::LocationRegistry*>(&lrSentinel);
    s.npcs          = reinterpret_cast<Core::NPCManager*>(&npcSentinel);
    s.itemProps     = reinterpret_cast<Core::ItemPropManager*>(&ipSentinel);
    s.keepClear.push_back({});
    int undo = 0, lights = 0;
    s.pushUndo = [&](const glm::ivec3&, const glm::ivec3&, const std::string&) { ++undo; };
    s.addPointLight = [&](const glm::vec3&, const glm::vec3&, float, float) { ++lights; return 1; };
    const auto d = s.structureDeps();
    EXPECT_EQ(static_cast<void*>(d.chunkManager), static_cast<void*>(s.chunkManager));
    EXPECT_EQ(static_cast<void*>(d.placedObjects), static_cast<void*>(s.placedObjects));
    EXPECT_EQ(static_cast<void*>(d.templates), static_cast<void*>(s.templates));
    EXPECT_EQ(static_cast<void*>(d.locations), static_cast<void*>(s.locations));
    EXPECT_EQ(static_cast<void*>(d.npcs), static_cast<void*>(s.npcs));
    EXPECT_EQ(static_cast<void*>(d.itemProps), static_cast<void*>(s.itemProps));
    EXPECT_EQ(d.keepClear.size(), 1u);
    ASSERT_TRUE(static_cast<bool>(d.pushUndo));
    ASSERT_TRUE(static_cast<bool>(d.addPointLight));
    d.pushUndo({}, {}, "x"); d.addPointLight({}, {}, 1.f, 1.f);
    EXPECT_EQ(undo, 1); EXPECT_EQ(lights, 1);
}

// M6-1 (docs/evidence/worldforge_v2/m3c_chains/pm_chain634.txt): the ledger carries a row per lot and a state per stage.
TEST(WorldForgeLedgerTest, ASiteCarriesARowPerLot) {
    WorldForgeLedger l;
    l.planHash = 7;
    auto& a = l.ensure(0, "town");
    a.status = "built";
    a.lots = WorldForgeLedger::lotRows(
        nlohmann::json::array({{{"plot", 4}, {"typology", "croft"}}, {{"plot", 9}, {"typology", "tavern"}}, {{"plot", 2}, {"typology", "smithy"}}}),
        nlohmann::json::array({{{"lot", 1}, {"error", "no ground"}, {"retry_error", "still none"}}, {{"lot", 2}, {"error", "door mismatch"}, {"built", true}}}));
    a.stages = {{"ground", "done"}, {"lots", "done"}, {"closure", "done"}};
    const WorldForgeLedger back = WorldForgeLedger::fromJson(l.toJson());
    ASSERT_EQ(back.sites.size(), 1u);
    ASSERT_TRUE(back.sites[0].lots.is_array());
    ASSERT_EQ(back.sites[0].lots.size(), 3u);
    EXPECT_EQ(back.sites[0].lots[0].value("status", ""), "realized");
    EXPECT_EQ(back.sites[0].lots[0].value("plot", -1), 4);
    EXPECT_EQ(back.sites[0].lots[1].value("status", ""), "refused");
    EXPECT_EQ(back.sites[0].lots[1].value("reason", ""), "no ground; retry: still none");
    EXPECT_EQ(back.sites[0].lots[2].value("status", ""), "realized") << "a failure marked built leaves the lot realized";
    EXPECT_EQ(back.sites[0].lots[2].value("reason", ""), "door mismatch");
    EXPECT_EQ(back.sites[0].lots[2].value("typology", ""), "smithy");
    EXPECT_EQ(back.sites[0].stages.value("closure", ""), "done");
    // an entry written before M6-1 loads as before, with no rows
    const WorldForgeLedger old = WorldForgeLedger::fromJson(R"({"planHash":7,"sites":[{"id":0,"tier":"town","status":"built","error":"","buildings":3,"lotFailures":1,"residents":0}]})");
    ASSERT_EQ(old.sites.size(), 1u);
    EXPECT_TRUE(old.sites[0].lots.is_null());
    EXPECT_TRUE(old.sites[0].stages.is_null());
    EXPECT_EQ(old.sites[0].buildings, 3);
}

TEST(WorldForgeBuildFlowTest, EveryLotOfABuiltSiteHasALedgerRow) {
    for (const bool pinched : {false, true}) {
        Harness h;
        h.deps.planSettlement = [pinched](const nlohmann::json& params) {
            SettlementBuildService::Plan p;
            p.settlement = {{"buildings", 3}};
            p.queuedBuilds = nlohmann::json::array({{{"plot", 4}, {"typology", "croft"}}, {{"plot", 9}, {"typology", "tavern"}}, {{"plot", 2}, {"typology", "smithy"}}});
            p.jobLabel = "stub settlement";
            p.residents = std::make_shared<nlohmann::json>(nlohmann::json::array());
            p.lotFailures = std::make_shared<nlohmann::json>(nlohmann::json::array());
            p.paths = std::make_shared<nlohmann::json>();
            p.yardProps = std::make_shared<nlohmann::json>();
            p.walkability = std::make_shared<nlohmann::json>(nlohmann::json::object());
            p.allowUnwalkable = params.value("allow_unwalkable", false);
            // the failures appear when the lots' units RUN, as in the real build
            p.units.push_back({"stub lots", [f = p.lotFailures] {
                f->push_back({{"lot", 1}, {"typology", "tavern"}, {"error", "no ground"}});
                f->push_back({{"lot", 2}, {"typology", "smithy"}, {"error", "door mismatch"}, {"built", true}});
            }});
            p.units.push_back({"walkability gate", [w = p.walkability, pinched] {
                *w = {{"walkable", 16}, {"blocked", pinched ? 1 : 0}, {"skipped", 0}};
            }});
            return p;
        };
        nlohmann::json immediate;
        const auto id = WorldForgeBuildService::start(h.jobs, h.deps, {}, immediate);
        const auto st = h.run(id);
        ASSERT_EQ(st.value("state", std::string()), "complete");
        const WorldForgeLedger ledger = WorldForgeLedger::fromJson(h.ledgerStore);
        ASSERT_EQ(ledger.sites.size(), 3u);
        int rows = 0, refused = 0, withReason = 0, closureAsExpected = 0;
        for (const auto& s : ledger.sites) {
            EXPECT_EQ(s.status, pinched ? "refused" : "built");
            if (s.lots.is_array())
                for (const auto& r : s.lots) {
                    ++rows;
                    if (r.value("status", "") == "refused") { ++refused; EXPECT_EQ(r.value("lot", -1), 1); EXPECT_EQ(r.value("reason", ""), "no ground"); }
                    if (!r.value("reason", std::string()).empty()) ++withReason;
                }
            if (s.stages.is_object() && s.stages.value("ground", "") == "done" && s.stages.value("lots", "") == "done" &&
                s.stages.value("closure", "") == (pinched ? "blocked" : "done")) ++closureAsExpected;
        }
        std::printf("[ M6-1 ] %s sites: lot rows %d of 9, refused %d, with a reason %d, stages as expected on %d of 3 sites\n",
                    pinched ? "gate-refused" : "built", rows, refused, withReason, closureAsExpected);
        EXPECT_EQ(rows, 9) << "a row per queued building on every site";
        EXPECT_EQ(refused, 3);
        EXPECT_EQ(withReason, 6);
        EXPECT_EQ(closureAsExpected, 3);
    }
}

// M6-5 (docs/evidence/worldforge_v2/m3c_chains/pm_chain651.txt): the queue's time budget and its per-unit times.
TEST(MainThreadJobsTest, NoUnitStartsAfterTheBudgetIsSpent) {
    MainThreadJobs jobs;
    int ran = 0;
    const auto id = jobs.start("test", "ten units of 5 ms");
    for (int i = 0; i < 10; ++i) jobs.addUnit(id, "unit " + std::to_string(i), [&ran] {
        const auto t0 = std::chrono::steady_clock::now();   // a timed spin: a Windows sleep of 5 ms takes about 15
        while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < 5.0) {}
        ++ran;
    });
    jobs.seal(id);
    jobs.tickBudget(12.0);
    const int inBudget = ran;
    jobs.tickBudget(0.0);
    const int afterZero = ran - inBudget;
    int calls = 2;
    while (ran < 10 && calls < 100) { jobs.tickBudget(12.0); ++calls; }
    std::printf("[ M6-5 ] ten 5 ms units: a 12 ms budget ran %d; a 0 ms budget ran %d; all 10 done after %d calls\n", inBudget, afterZero, calls);
    EXPECT_GE(inBudget, 2) << "the budget did not let a second unit start";
    EXPECT_LE(inBudget, 4) << "units started after the budget was spent";
    EXPECT_EQ(afterZero, 1) << "a spent budget must still run exactly one unit";
    EXPECT_EQ(ran, 10);
    EXPECT_EQ(jobs.statusJson(id).value("state", std::string()), "complete");
}

TEST(MainThreadJobsTest, EveryUnitsTimeIsRecorded) {
    MainThreadJobs jobs;
    const auto id = jobs.start("test", "three units");
    const int sleeps[3] = {1, 8, 40};   // timed spins (a Windows sleep of 20 ms was measured at 30.9 - too near the 33 ms line)
    for (int i = 0; i < 3; ++i) jobs.addUnit(id, "unit " + std::to_string(i), [ms = sleeps[i]] {
        const auto t0 = std::chrono::steady_clock::now();
        while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < ms) {}
    });
    jobs.seal(id);
    for (int i = 0; i < 3; ++i) jobs.tick(1);
    const nlohmann::json st = jobs.statusJson(id);
    const nlohmann::json times = st.value("unit_times", nlohmann::json::array());
    std::printf("[ M6-5 ] three units (1, 8, 40 ms): unit_times %s; units_over_33ms %d; slowest %s\n", times.dump().c_str(), st.value("units_over_33ms", -1),
                st.value("slowest_unit", nlohmann::json()).dump().c_str());
    ASSERT_EQ(times.size(), 3u) << "unit_times absent or short";
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(times[i][0].get<std::string>(), "unit " + std::to_string(i));
        EXPECT_GE(times[i][1].get<double>(), sleeps[i] * 0.9);
    }
    EXPECT_EQ(st.value("units_over_33ms", -1), 1);
    EXPECT_EQ(st["slowest_unit"][0].get<std::string>(), "unit 2");
}
