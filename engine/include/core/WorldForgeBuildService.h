#pragma once

#include <functional>
#include <unordered_map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/MainThreadJobs.h"
#include <memory>
#include "core/SettlementBuildService.h"
#include "core/WorldForgeLedger.h"
#include "core/WorldForgePlan.h"

namespace Phyxel {
class WorldGenerator;
namespace Core {

// ── WorldForge realization orchestrator (docs/WorldForge.md M2) ───────────────────────────────
//
// Walks the baked WorldForgePlan's sites in tier order (town → villages → hamlets) and
// realizes each one via SettlementBuildService, as a SELF-CHAINING MainThreadJobs job: every
// unit performs one step and appends its successor, so rendering/input/API stay alive
// throughout ([no-frozen-engine]) and /api/jobs shows honest progress. Per site:
//
//   residency (focus the streaming pump on the site, poll with a hard deadline)
//     → plan (SettlementBuildService::plan with the site's DERIVED seed; a refusal is
//        RECORDED, never retried into a broken build)
//     → build (the settlement plan's own work units, spliced one-per-frame)
//     → checkpoint (save dirty chunks + persist the ledger — crash-safe progress)
//
// Engine-side (not editor glue) so the state machine is headless-testable: all effects go
// through Deps functions; tests drive MainThreadJobs::tick() with stubs
// (WorldForgeBuildFlowTest). Bounded waits everywhere — a dead streaming pump surfaces as
// `refused: residency_timeout`, never a hang (the ~2 h pump-death open bug fails loudly).
class WorldForgeBuildService {
public:
    struct Deps {
        // Settlement realization dependencies (same struct build_settlement fills).
        SettlementBuildService::Deps settlement;
        // The applied plan (required) + the seed echo for the result payload.
        // M0: SHARED ownership - the job outlives any single frame and must never dangle
        // (the editor held a raw pointer into the generator for the job's lifetime).
        std::shared_ptr<const WorldForgePlan> plan;
        uint32_t worldSeed = 0;

        // Residency driver. focusResidency(pos, radius): anchor streaming on the site
        // (editor: ChunkManager::setStreamingFocusOverride + a loadDistance floor).
        // residencyReady(site): are the site's surface chunks resident? releaseFocus():
        // hand residency back to the player. Null fns = always-ready (headless tests).
        std::function<void(const glm::vec3& pos, float radius)> focusResidency;
        std::function<bool(const WorldForgeSite& site)> residencyReady;
        std::function<void()> releaseFocus;

        // Ledger persistence (world.db world_meta["worldforge_ledger"]). Null = in-memory only.
        std::function<std::string()> loadLedger;
        std::function<void(const std::string&)> saveLedger;
        // Checkpoint: save dirty chunks so a crash mid-run loses at most one site.
        std::function<void()> checkpointWorld;

        // M6-8b-0 (pm_chain688.txt): the site's map AS GENERATION USES IT (WorldGenerator::siteMapJson). Set by
        // hostDeps when the plan's recipe has a site gate on; the planning unit then passes it to the settlement
        // as stored_map, so the town that is built is the one generation shaped the world around. Null = plan anew.
        std::function<nlohmann::json(int siteId)> siteMap;

        // Settlement planning seam. Defaults to SettlementBuildService::plan(params,
        // settlement); tests inject a stub so the flow runs headless without a world.
        std::function<SettlementBuildService::Plan(const nlohmann::json& params)> planSettlement;

        // Residency bounds — BOTH enforced, whichever fires first refuses the site with
        // "residency_timeout" and moves on (bounded waits — never hang the job):
        // wall-clock seconds (the real bound — poll counts scale with frame rate, and a
        // Debug build at 4 fps would stretch a frame-count budget 15x), plus a poll-count
        // cap (deterministic bound for headless tests, which tick faster than wall time).
        int residencyTimeoutSeconds = 120;
        int maxResidencyPolls = 1 << 30;
    };

    /// The exact settlement-build params a plan site realizes with — THE canonical
    /// derivation (seed from the plan, tier/footprint from the site, terrain mode on,
    /// street axis biased toward the first arriving road so the main street MEETS it).
    /// Pure; unit-pinned so a live build is reproducible from the plan alone.
    /// M6-3 (pm_chain640.txt): what a HOST - the editor, a packaged game, a headless test - hands over so the
    /// orchestrator can act on its world. hostDeps() builds the residency focus, the residency test, the ledger's
    /// load / save in world_meta and the checkpoint (chunks + object records + locations) from it; these were
    /// lambdas inside the editor's command handler. `settlement` is the caller's (an editor adds undo; a game
    /// does not). No storage on the chunk manager = the ledger stays in memory and nothing is checkpointed.
    struct Host {
        ChunkManager* chunkManager = nullptr;
        WorldGenerator* generator = nullptr;        ///< the generator carrying the applied worldforge plan
        PlacedObjectManager* placedObjects = nullptr;
        LocationRegistry* locations = nullptr;
        SettlementBuildService::Deps settlement;
        int residencyTimeoutSeconds = 120;
        /// Rehearsal merge (worldforge-v2 on main): the checkpoint's VOXEL save. The chunk manager no longer stores
        /// or saves chunks (saveAllChunks is gone); the switched world's save belongs to whoever owns it (the editor:
        /// VoxFoundWorld::handleVoxFoundSave + its water records). Null = the checkpoint saves object records and
        /// locations WITHOUT voxels, and says so in the log.
        std::function<void()> saveVoxels;
        /// Rehearsal (a refused site's undo): removes one point light by the id the settlement's addPointLight hook
        /// returned (the editor: LightManager::removeLight). The lazy realizer collects every id its site's build
        /// was given and hands them back here on a refusal. Null = a refused site's lights stay (the outcome says so).
        std::function<bool(int lightId)> removePointLight;
    };
    static Deps hostDeps(const Host& host);

    static nlohmann::json settlementParamsFor(const WorldForgePlan& plan,
                                              const WorldForgeSite& site);

    /// Sites in realization order: tier rank descending (town first), id ascending within
    /// a rank. Pure; unit-pinned.
    static std::vector<int> realizationOrder(const WorldForgePlan& plan);

    /// Start the self-chaining job. `siteFilter` empty = all plan sites; ledger-"built"
    /// sites are skipped (idempotent re-runs). Returns the job id; `immediateResult`
    /// carries the queued-site echo for the command response.
    static MainThreadJobs::Id start(MainThreadJobs& jobs, const Deps& deps,
                                    const std::vector<int>& siteFilter,
                                    nlohmann::json& immediateResult);
};

// ── M6-6b (pm_chain656.txt): LAZY realization - a site is built because its ground is there ──────────────────────────
// update() once per frame on the main thread. One site at a time: when a site that is not built has its ground
// resident, an eviction hold is put on its box and the orchestrator's job is started for that one site (no residency
// walk - nothing moves the streaming anchor). The hold is released when the job ends.
class WorldForgeLazyRealizer {
public:
    struct Deps {
        WorldForgeBuildService::Host host;
        MainThreadJobs* jobs = nullptr;
        int marginU = 24;        ///< the live rig's margin around a site's rect (DESIGN)
        int belowU = 24;         ///< the hold's box: this far below the lowest sampled surface (the live rig's)
        int aboveU = 64;         ///< ... and this far above the highest (the live rig's; chain 114's chimney)
        int sampleStride = 4;    ///< residency is asked at a column every this many cubes, and the far edges (DESIGN)
        /// the orchestrator's settlement-planning seam, passed through (null = SettlementBuildService::plan); a test
        /// wraps the real plan with it
        std::function<SettlementBuildService::Plan(const nlohmann::json& params)> planSettlement;
        /// The same seam, handed the settlement deps the realizer built for THIS job (the 32nd audit). A wrapper that
        /// plans with them keeps everything the realizer hooked in - the point lights it notes so a refused site's
        /// undo can hand them back; a wrapper on planSettlement that plans with its own copy of the host's deps does
        /// not (its lights are made but never removed). Preferred over planSettlement when both are set.
        std::function<SettlementBuildService::Plan(const nlohmann::json& params, const SettlementBuildService::Deps& settle)> planSettlementWith;
        /// the ledger's store when the world has none of its own, given by the host (null = the realizer's own
        /// in-memory one); a host with a commanded build of its own hands BOTH the same store
        std::function<std::string()> loadLedger;
        std::function<void(const std::string&)> saveLedger;
        /// REHEARSAL-DIAG: asked once when a site is about to start; true = that site's build runs WHOLE and one route
        /// is then marked blocked, so the gate refuses it (the test's own device, for a live refusal). Null = never.
        std::function<bool()> debugRefuseNext;
    };
    explicit WorldForgeLazyRealizer(Deps deps) : m_deps(std::move(deps)) {}
    /// the audit of M6 (pm_chain675.txt): a realizer destroyed while its job runs cancels the job, undoes the site as
    /// a refusal does and releases its hold - the hold never outlives it
    ~WorldForgeLazyRealizer();
    /// pm_chain801 (the fourteenth audit): the world's generator has been replaced - forget the pointer BEFORE this
    /// realizer is destroyed, so its destructor does not read the ledger through a generator that may be freed (a site
    /// mid-build is then undone as not built).
    void generatorGone() { m_deps.host.generator = nullptr; }
    WorldForgeLazyRealizer(const WorldForgeLazyRealizer&) = delete;
    WorldForgeLazyRealizer& operator=(const WorldForgeLazyRealizer&) = delete;
    void update();
    /// {active_site, started:[ids], outcomes:[{id,status,error}], holds, margin_u, below_u, above_u, sample_stride}
    nlohmann::json status() const;
    /// Is the site's ground resident? Fills the hold box (cubes, inclusive) when it is.
    static bool siteResident(ChunkManager& cm, WorldGenerator& gen, const WorldForgeSite& site, const Deps& d,
                             glm::ivec3* boxMin, glm::ivec3* boxMax);
private:
    Deps m_deps;
    int m_activeSite = -1;
    MainThreadJobs::Id m_activeJob = 0;
    std::vector<int> m_started;
    nlohmann::json m_outcomes = nlohmann::json::array();
    /// the ledger when neither the world nor the host has a store - SHARED with the job's lambdas, never `this`
    std::shared_ptr<std::string> m_ledgerMem = std::make_shared<std::string>();
    glm::ivec3 m_holdMin{0}, m_holdMax{0};   ///< the active site's held box
    /// what existed when the active job began: an undo removes only what did not (the audit of M6-7a)
    std::vector<std::string> m_preObjects, m_preLocations;
    std::vector<glm::ivec3> m_preDirtyChunks;   ///< chunk origins of the box already changed before the job
    /// rehearsal (the undo on the switched world): the point-light ids the active site's build was given (SHARED with
    /// the job's addPointLight wrapper, never `this`), and how many chunks the box snapshot took (-1 = no snapshot)
    std::shared_ptr<std::vector<int>> m_siteLights = std::make_shared<std::vector<int>>();
    int m_snapshotChunks = -1;
    void dropSnapshot();
    std::vector<int> m_knownBuilt;              ///< sites seen "built" in the ledger (a built site stays built)
    std::unordered_map<int, int> m_centreY;     ///< each site's centre surface height, asked once
    unsigned m_calls = 0;
    static constexpr unsigned kLookEvery = 30;  ///< a site to start is looked for every this many updates (DESIGN: half a second at 60 fps)
    WorldForgeBuildService::Deps buildDeps() const;
    void undoSite(nlohmann::json& outcome);
};

}  // namespace Core
}  // namespace Phyxel
