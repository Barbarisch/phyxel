#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Phyxel {

/// WorldForge realization ledger (docs/WorldForge.md M2): WHICH planned sites have been
/// built into this world — the genuinely unrecomputable state ("store what you can't
/// recompute"), persisted at world.db world_meta["worldforge_ledger"]. The plan itself is
/// never stored (it re-bakes from the recipe); the ledger records outcomes against the
/// plan's hash so drift (params edited after sites were built) is detectable, never silent.
/// Header-only (WorldRecipe pattern).
struct WorldForgeLedger {
    struct SiteEntry {
        int id = -1;
        std::string tier;
        std::string status = "pending";   // "pending" | "built" | "refused"
        std::string error;                // refusal reason (grounding, residency_timeout, ...)
        int buildings = 0;                // queued building count from the settlement plan
        int lotFailures = 0;
        int residents = 0;
        /// M5a: the settlement map the site was realized from (SettlementMap::toJson); null until built.
        /// Bookkeeping like the rest of the entry: never part of the plan hash.
        nlohmann::json map;
        /// M6-1 (pm_chain634.txt): one row per queued building - {lot (its index in the queue), plot, typology,
        /// status "realized" | "refused", reason} - and the state of the site's three stages {ground, lots,
        /// closure}. Null on an entry written before M6-1. Bookkeeping: never part of the plan hash.
        nlohmann::json lots;
        nlohmann::json stages;
    };

    /// M6-1: the per-lot rows of a finished settlement build. A lot is "refused" when a lot-failure entry names it
    /// and is not marked built; a failure marked built (a door mismatch) leaves it "realized" and carries the reason.
    static nlohmann::json lotRows(const nlohmann::json& queuedBuilds, const nlohmann::json& lotFailures) {
        nlohmann::json rows = nlohmann::json::array();
        if (!queuedBuilds.is_array()) return rows;
        for (size_t i = 0; i < queuedBuilds.size(); ++i) {
            const nlohmann::json& q = queuedBuilds[i];
            nlohmann::json row = {{"lot", static_cast<int>(i)}, {"status", "realized"}, {"reason", ""}};
            if (q.is_object()) {
                if (q.contains("plot")) row["plot"] = q["plot"];
                if (q.contains("typology")) row["typology"] = q["typology"];
            }
            if (lotFailures.is_array())
                for (const auto& f : lotFailures) {
                    if (!f.is_object() || f.value("lot", -1) != static_cast<int>(i)) continue;
                    std::string reason = f.value("error", std::string());
                    const std::string retry = f.value("retry_error", std::string());
                    if (!retry.empty()) reason += "; retry: " + retry;
                    row["reason"] = reason;
                    if (!f.value("built", false)) row["status"] = "refused";
                }
            rows.push_back(std::move(row));
        }
        return rows;
    }

    uint64_t planHash = 0;
    std::vector<SiteEntry> sites;

    SiteEntry* find(int id) {
        for (auto& s : sites)
            if (s.id == id) return &s;
        return nullptr;
    }
    SiteEntry& ensure(int id, const std::string& tier) {
        if (SiteEntry* e = find(id)) return *e;
        SiteEntry e;
        e.id = id;
        e.tier = tier;
        sites.push_back(std::move(e));
        return sites.back();
    }
    /// True when the stored hash no longer matches the live plan — sites were built against
    /// a DIFFERENT plan (params/seed edited since). Callers surface this, never overwrite.
    bool stale(uint64_t livePlanHash) const { return planHash != 0 && planHash != livePlanHash; }

    std::string toJson() const {
        nlohmann::json root;
        root["planHash"] = planHash;
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& s : sites) {
            nlohmann::json e = {{"id", s.id}, {"tier", s.tier}, {"status", s.status},
                                {"error", s.error}, {"buildings", s.buildings},
                                {"lotFailures", s.lotFailures}, {"residents", s.residents}};
            if (!s.map.is_null()) e["map"] = s.map;
            if (s.lots.is_array()) e["lots"] = s.lots;
            if (s.stages.is_object()) e["stages"] = s.stages;
            arr.push_back(std::move(e));
        }
        root["sites"] = arr;
        return root.dump();
    }

    static WorldForgeLedger fromJson(const std::string& s) {
        WorldForgeLedger l;
        try {
            nlohmann::json root = nlohmann::json::parse(s);
            l.planHash = root.value("planHash", 0ull);
            if (root.contains("sites") && root["sites"].is_array())
                for (const auto& e : root["sites"]) {
                    SiteEntry se;
                    se.id = e.value("id", -1);
                    se.tier = e.value("tier", std::string());
                    se.status = e.value("status", std::string("pending"));
                    se.error = e.value("error", std::string());
                    se.buildings = e.value("buildings", 0);
                    se.lotFailures = e.value("lotFailures", 0);
                    se.residents = e.value("residents", 0);
                    if (e.contains("map") && e["map"].is_object()) se.map = e["map"];
                    if (e.contains("lots") && e["lots"].is_array()) se.lots = e["lots"];
                    if (e.contains("stages") && e["stages"].is_object()) se.stages = e["stages"];
                    l.sites.push_back(std::move(se));
                }
        } catch (...) {
            // Unreadable ledger -> empty (a fresh build re-records; chunks/objects are the
            // ground truth, the ledger is bookkeeping).
        }
        return l;
    }
};

}  // namespace Phyxel
