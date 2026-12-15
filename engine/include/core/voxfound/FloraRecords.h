#pragma once
// docs/TreeSystemPlan.md §3.3 (phase 3.2): plant records -- a plant that differs from the plan has a record; every
// other generator plant is implicit. Keyed by (planting cell, flora layer) for generator plants, by position for placed
// ones. Persisted in world.db table `flora_plants` (WorldStorage), loaded into an in-memory spatial index queried by
// world rectangle. Pure: no engine dependencies beyond JSON.

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <unordered_map>
#include <vector>

#include <nlohmann/json.hpp>

namespace Phyxel::Core::VoxFound {

struct FloraRecordKey {
    bool placed = false;   // false: (cellX, cellZ, layer) of the plan; true: the placed plant's stem column (x, z)
    int a = 0, b = 0, c = 0;
    bool operator<(const FloraRecordKey& o) const { return std::tie(placed, a, b, c) < std::tie(o.placed, o.a, o.b, o.c); }
    bool operator==(const FloraRecordKey& o) const { return placed == o.placed && a == o.a && b == o.b && c == o.c; }
    static FloraRecordKey generator(int cellX, int cellZ, int layer) { return {false, cellX, cellZ, layer}; }
    static FloraRecordKey placedAt(int x, int z) { return {true, x, z, 0}; }
};

struct FloraRecord {
    FloraRecordKey key;
    int worldX = 0, worldZ = 0;          // the stem column (metres)
    std::string species;
    uint64_t seed = 0;                   // generator: the planting cell's cellSeed; placed: the placement's seed
    int generation = 0;
    double age0 = 0, g0 = 0, rate = 1.0;
    bool pinned = false;                 // rate 0
    double tOffset = 0;                  // §3.4 regional advance: T = G + tOffset
    std::string state = "alive";         // alive | stunted | dead
    double tDeath = 0;                   // T of an explicit death
    std::string deathCause;
    bool noRegrow = false;
    double stuntedAge = -1;              // the age growth stopped at (stunted)
    struct Notch { bool has = false; double height = 0, dir = 0, fraction = 0; } notch;
    bool felled = false;
    double cutHeight = 0;
    std::vector<int> severed;            // skeleton node ids cut through (their subtrees are gone)
    std::vector<int> removedLeafClusters;
    bool placed = false;
    std::string leafMat;                 // a look variant (placed plants)
    int layer = 0;                       // the flora layer a placed plant joins (spacing refusal)

    nlohmann::json toJson() const;
    /// False on a malformed record (a missing species / key, a non-numeric field, an unknown state).
    static bool fromJson(const nlohmann::json& j, FloraRecord& out, std::string* err = nullptr);
};

/// The in-memory index: by key, and by a 64 m bucket grid of stem columns for rectangle queries.
class FloraRecordIndex {
public:
    static constexpr int kBucketM = 64;
    void upsert(const FloraRecord& r);
    bool erase(const FloraRecordKey& k);
    const FloraRecord* find(const FloraRecordKey& k) const;
    /// Records whose stem column lies in [x0, x1] x [z0, z1] (inclusive), in key order.
    std::vector<const FloraRecord*> query(int x0, int z0, int x1, int z1) const;
    size_t size() const { return m_byKey.size(); }
    const std::map<FloraRecordKey, FloraRecord>& all() const { return m_byKey; }
    uint64_t revision() const { return m_rev; }
private:
    static int64_t bucketOf(int x, int z);
    std::map<FloraRecordKey, FloraRecord> m_byKey;
    std::unordered_map<int64_t, std::vector<FloraRecordKey>> m_buckets;
    uint64_t m_rev = 0;
};

/// docs/TreeSystemPlan.md §3.4 (4.9, audit 6 B2): a plant HELD at what it shows while a character stands in its way.
/// exists = false: it did not exist in what is shown (a new placed plant). shownT: the T it shows (G-independent).
struct FloraHeld { bool exists = true; FloraRecord record; double shownT = 0; int worldX = 0, worldZ = 0; };
/// What one re-stamp must hold: the plant's key, whether it is a placed plant, and its implicit record (an
/// unrecorded generator plant's identity).
struct FloraHoldRequest { FloraRecordKey key; bool placed = false; FloraRecord implicit; };
/// The records a re-stamp generates with: `recs` (the NEW state, newG) with every requested plant set to what it SHOWS
/// -- an entry of `heldIn` (it was held already: it keeps that, not the newest applied state) or else the applied
/// (`oldRecs`, oldG) record / its implicit record / nothing. The record's tOffset is rewritten so newG + tOffset =
/// shownT. heldOut receives each requested plant's entry. Pure.
std::shared_ptr<FloraRecordIndex> floraHoldPlants(const FloraRecordIndex* recs, double newG,
                                                  const std::vector<FloraHoldRequest>& hold,
                                                  const FloraRecordIndex* oldRecs, double oldG,
                                                  const std::map<FloraRecordKey, FloraHeld>& heldIn,
                                                  std::map<FloraRecordKey, FloraHeld>& heldOut);

}  // namespace Phyxel::Core::VoxFound
