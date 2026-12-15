// docs/TreeSystemPlan.md §3.3 (phase 3.2) -- see FloraRecords.h.
#include "core/voxfound/FloraRecords.h"

#include <algorithm>
#include <cmath>

namespace Phyxel::Core::VoxFound {

nlohmann::json FloraRecord::toJson() const {
    nlohmann::json j = {{"key", {key.placed ? 1 : 0, key.a, key.b, key.c}}, {"x", worldX}, {"z", worldZ},
                        {"species", species}, {"seed", std::to_string(seed)}, {"generation", generation},
                        {"age0", age0}, {"g0", g0}, {"rate", rate}, {"pinned", pinned}, {"tOffset", tOffset},
                        {"state", state}, {"tDeath", tDeath}, {"deathCause", deathCause}, {"noRegrow", noRegrow},
                        {"stuntedAge", stuntedAge}, {"felled", felled}, {"cutHeight", cutHeight},
                        {"severed", severed}, {"removedLeafClusters", removedLeafClusters}, {"placed", placed},
                        {"leafMat", leafMat}, {"layer", layer}};
    if (notch.has) j["notch"] = {{"height", notch.height}, {"dir", notch.dir}, {"fraction", notch.fraction}};
    return j;
}

bool FloraRecord::fromJson(const nlohmann::json& j, FloraRecord& out, std::string* err) {
    auto fail = [&](const std::string& why) { if (err) *err = why; return false; };
    try {
        if (!j.is_object()) return fail("not an object");
        FloraRecord r;
        const auto& k = j.at("key");
        if (!k.is_array() || k.size() != 4) return fail("key must be [placed, a, b, c]");
        r.key = {k[0].get<int>() != 0, k[1].get<int>(), k[2].get<int>(), k[3].get<int>()};
        r.worldX = j.at("x").get<int>();
        r.worldZ = j.at("z").get<int>();
        r.species = j.at("species").get<std::string>();
        if (r.species.empty()) return fail("empty species");
        r.seed = std::stoull(j.at("seed").get<std::string>());
        r.generation = j.value("generation", 0);
        r.age0 = j.value("age0", 0.0);
        r.g0 = j.value("g0", 0.0);
        r.rate = j.value("rate", 1.0);
        r.pinned = j.value("pinned", false);
        r.tOffset = j.value("tOffset", 0.0);
        r.state = j.value("state", std::string("alive"));
        if (r.state != "alive" && r.state != "stunted" && r.state != "dead") return fail("unknown state " + r.state);
        r.tDeath = j.value("tDeath", 0.0);
        r.deathCause = j.value("deathCause", std::string());
        r.noRegrow = j.value("noRegrow", false);
        r.stuntedAge = j.value("stuntedAge", -1.0);
        r.felled = j.value("felled", false);
        r.cutHeight = j.value("cutHeight", 0.0);
        r.severed = j.value("severed", std::vector<int>{});
        r.removedLeafClusters = j.value("removedLeafClusters", std::vector<int>{});
        r.placed = j.value("placed", false);
        r.leafMat = j.value("leafMat", std::string());
        r.layer = j.value("layer", 0);
        if (j.contains("notch")) {
            const auto& n = j["notch"];
            r.notch.has = true;
            r.notch.height = n.at("height").get<double>();
            r.notch.dir = n.at("dir").get<double>();
            r.notch.fraction = n.at("fraction").get<double>();
        }
        for (double v : {r.age0, r.g0, r.rate, r.tOffset, r.tDeath, r.cutHeight})
            if (!std::isfinite(v)) return fail("a non-finite number");
        out = std::move(r);
        return true;
    } catch (const std::exception& e) {
        return fail(e.what());
    }
}

int64_t FloraRecordIndex::bucketOf(int x, int z) {
    auto fdiv = [](int a) { return a >= 0 ? a / kBucketM : -((-a + kBucketM - 1) / kBucketM); };
    return (int64_t(fdiv(x)) << 32) ^ int64_t(uint32_t(fdiv(z)));
}

void FloraRecordIndex::upsert(const FloraRecord& r) {
    erase(r.key);
    m_byKey[r.key] = r;
    m_buckets[bucketOf(r.worldX, r.worldZ)].push_back(r.key);
    ++m_rev;
}

bool FloraRecordIndex::erase(const FloraRecordKey& k) {
    auto it = m_byKey.find(k);
    if (it == m_byKey.end()) return false;
    auto& b = m_buckets[bucketOf(it->second.worldX, it->second.worldZ)];
    b.erase(std::remove(b.begin(), b.end(), k), b.end());
    m_byKey.erase(it);
    ++m_rev;
    return true;
}

const FloraRecord* FloraRecordIndex::find(const FloraRecordKey& k) const {
    auto it = m_byKey.find(k);
    return it == m_byKey.end() ? nullptr : &it->second;
}

std::vector<const FloraRecord*> FloraRecordIndex::query(int x0, int z0, int x1, int z1) const {
    std::vector<const FloraRecord*> out;
    if (x1 < x0 || z1 < z0) return out;
    auto fdiv = [](int a) { return a >= 0 ? a / kBucketM : -((-a + kBucketM - 1) / kBucketM); };
    for (int bz = fdiv(z0); bz <= fdiv(z1); ++bz)
        for (int bx = fdiv(x0); bx <= fdiv(x1); ++bx) {
            auto it = m_buckets.find((int64_t(bx) << 32) ^ int64_t(uint32_t(bz)));
            if (it == m_buckets.end()) continue;
            for (const auto& k : it->second) {
                const FloraRecord& r = m_byKey.at(k);
                if (r.worldX >= x0 && r.worldX <= x1 && r.worldZ >= z0 && r.worldZ <= z1) out.push_back(&r);
            }
        }
    std::sort(out.begin(), out.end(), [](const FloraRecord* a, const FloraRecord* b) { return a->key < b->key; });
    return out;
}

std::shared_ptr<FloraRecordIndex> floraHoldPlants(const FloraRecordIndex* recs, double newG,
                                                  const std::vector<FloraHoldRequest>& hold,
                                                  const FloraRecordIndex* oldRecs, double oldG,
                                                  const std::map<FloraRecordKey, FloraHeld>& heldIn,
                                                  std::map<FloraRecordKey, FloraHeld>& heldOut) {
    auto out = std::make_shared<FloraRecordIndex>(recs ? *recs : FloraRecordIndex{});
    for (const FloraHoldRequest& q : hold) {
        FloraHeld e;
        if (auto it = heldIn.find(q.key); it != heldIn.end()) {
            e = it->second;   // already held: what it SHOWS (not the newest applied state)
        } else {
            const FloraRecord* old = oldRecs ? oldRecs->find(q.key) : nullptr;
            e.worldX = q.implicit.worldX;
            e.worldZ = q.implicit.worldZ;
            if (!old && q.placed) {
                e.exists = false;   // a new placed plant: not in what is shown
            } else {
                e.record = old ? *old : q.implicit;
                e.shownT = oldG + e.record.tOffset;
            }
        }
        if (!e.exists) {
            out->erase(q.key);
        } else {
            FloraRecord r = e.record;
            r.tOffset = e.shownT - newG;   // newG + tOffset = the T it shows
            out->upsert(r);
        }
        heldOut[q.key] = e;
    }
    return out;
}

}  // namespace Phyxel::Core::VoxFound
