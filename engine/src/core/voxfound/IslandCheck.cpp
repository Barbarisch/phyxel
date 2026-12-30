#include "core/voxfound/IslandCheck.h"

#include <algorithm>
#include <map>
#ifdef _MSC_VER
#include <intrin.h>
#else
#define __popcnt64 __builtin_popcountll
#endif

namespace Phyxel::Core::VoxFound {

namespace {
// Cells sort by (8^3 brick, cell within the brick); a brick table (open addressing) holds each brick's occupancy bits
// and the index of its first cell, so a lookup is one hash probe, one bit test and a popcount (6 M cells, 26
// neighbours each: the binary-search version took 20 s on a 167-template level).
constexpr int64_t kBias = int64_t(1) << 20;
uint64_t brickKey(const glm::ivec3& p) {
    return (uint64_t((int64_t(p.x) + kBias) >> 3) << 36) | (uint64_t((int64_t(p.y) + kBias) >> 3) << 18) |
           uint64_t((int64_t(p.z) + kBias) >> 3);
}
uint32_t local(const glm::ivec3& p) {
    return uint32_t(((int64_t(p.x) + kBias) & 7) << 6 | ((int64_t(p.y) + kBias) & 7) << 3 | ((int64_t(p.z) + kBias) & 7));
}
struct Brick { uint64_t key = ~0ull; uint64_t bits[8] = {}; uint32_t base = 0; };
struct BrickTable {
    std::vector<Brick> slots;
    uint64_t mask = 0;
    static uint64_t h(uint64_t k) { k ^= k >> 33; k *= 0xff51afd7ed558ccdull; k ^= k >> 33; return k; }
    void init(size_t n) { size_t c = 16; while (c < n * 2) c <<= 1; slots.assign(c, Brick{}); mask = c - 1; }
    Brick& insert(uint64_t k) {
        for (uint64_t i = h(k) & mask;; i = (i + 1) & mask)
            if (slots[i].key == k || slots[i].key == ~0ull) { slots[i].key = k; return slots[i]; }
    }
    const Brick* find(uint64_t k) const {
        for (uint64_t i = h(k) & mask;; i = (i + 1) & mask) {
            if (slots[i].key == k) return &slots[i];
            if (slots[i].key == ~0ull) return nullptr;
        }
    }
};
int popBefore(const Brick& b, uint32_t l) {
    int n = 0;
    for (uint32_t w = 0; w < (l >> 6); ++w) n += int(__popcnt64(b.bits[w]));
    const uint64_t m = (l & 63) ? (b.bits[l >> 6] & ((1ull << (l & 63)) - 1)) : 0;
    return n + int(__popcnt64(m));
}
} // namespace

IslandReport findIslands(std::vector<IslandCell> cells, const std::vector<IslandOwner>& owners, const IslandQuery& q) {
    IslandReport rep;
    // Sort by (brick, local), keep the LAST writer of each cell (stable sort keeps input order among equals).
    std::vector<std::pair<uint64_t, uint32_t>> order(cells.size());
    for (uint32_t i = 0; i < cells.size(); ++i) order[i] = {(brickKey(cells[i].p) << 9) | local(cells[i].p), i};
    std::stable_sort(order.begin(), order.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<uint32_t> idx;   // sorted cell -> index into cells
    idx.reserve(order.size());
    size_t bricks = 0;
    for (size_t i = 0; i < order.size(); ++i) {
        if (i && order[i - 1].first == order[i].first) { idx.back() = order[i].second; continue; }
        if (!i || (order[i - 1].first >> 9) != (order[i].first >> 9)) ++bricks;
        idx.push_back(order[i].second);
    }
    BrickTable table;
    table.init(bricks);
    {
        uint32_t n = 0;
        uint64_t prev = ~0ull;
        for (size_t i = 0; i < order.size(); ++i) {
            if (i && order[i - 1].first == order[i].first) continue;
            const uint64_t bk = order[i].first >> 9;
            Brick& b = table.insert(bk);
            if (bk != prev) { b.base = n; prev = bk; }
            const uint32_t l = uint32_t(order[i].first & 511);
            b.bits[l >> 6] |= 1ull << (l & 63);
            ++n;
        }
    }
    order.clear();
    order.shrink_to_fit();
    rep.totalCells = idx.size();
    auto find = [&](const glm::ivec3& p) -> int64_t {
        const Brick* b = table.find(brickKey(p));
        if (!b) return -1;
        const uint32_t l = local(p);
        if (!(b->bits[l >> 6] >> (l & 63) & 1)) return -1;
        return int64_t(b->base) + popBefore(*b, l);
    };
    // 26-connected: imported surface shells meet at edges and corners; that reads as attached, so it is attached.
    static const std::vector<glm::ivec3> kN = [] {
        std::vector<glm::ivec3> v;
        for (int x = -1; x <= 1; ++x)
            for (int y = -1; y <= 1; ++y)
                for (int z = -1; z <= 1; ++z)
                    if (x || y || z) v.push_back({x, y, z});
        return v;
    }();
    static const glm::ivec3 kFace[6] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
    const size_t keysSize = idx.size();

    std::vector<int32_t> comp(keysSize, -1);
    struct Comp { size_t cells = 0; bool supported = false; std::vector<uint32_t> members; };
    std::vector<Comp> comps;
    std::vector<uint32_t> stack;
    for (size_t s = 0; s < keysSize; ++s) {
        if (comp[s] >= 0) continue;
        const int32_t c = int32_t(comps.size());
        comps.push_back({});
        Comp& cc = comps.back();
        comp[s] = c;
        stack.assign(1, uint32_t(s));
        while (!stack.empty()) {
            const uint32_t i = stack.back();
            stack.pop_back();
            cc.members.push_back(i);
            const glm::ivec3 p = cells[idx[i]].p;
            if (p.y <= q.floorY) cc.supported = true;
            for (const auto& d : kN) {
                const int64_t j = find(p + d);
                if (j >= 0 && comp[j] < 0) { comp[j] = c; stack.push_back(uint32_t(j)); }
            }
            // support: a FACE neighbour that is solid world geometry no template painted
            if (!cc.supported && q.solid)
                for (const auto& d : kFace)
                    if (find(p + d) < 0 && q.solid(p + d)) { cc.supported = true; break; }
        }
        cc.cells = cc.members.size();
    }
    rep.components = comps.size();
    size_t largest = 0;
    bool any = false;
    for (size_t c = 0; c < comps.size(); ++c) {
        if (comps[c].supported) { any = true; ++rep.supported; }
        if (comps[c].cells > comps[largest].cells) largest = c;
    }
    if (!any && !comps.empty()) { comps[largest].supported = true; rep.groundIsLargest = true; ++rep.supported; }

    // Logical objects (`# object:` in a template, feedback 2026-12-29 skytest): a grounded object's separate pieces --
    // a canopy that does not touch its trunk, the rocks of a pile, a banner's cloth panels -- are supported through
    // it. A component is supported when any object it holds has a supported piece; repeat until nothing changes. An
    // object none of whose pieces is supported stays an island.
    {
        std::map<uint64_t, std::vector<uint32_t>> objComps;
        for (size_t c = 0; c < comps.size(); ++c) {
            uint64_t last = 0;
            for (uint32_t i : comps[c].members) {
                const uint64_t o = cells[idx[i]].object;
                if (!o || o == last) continue;
                last = o;
                auto& v = objComps[o];
                if (v.empty() || v.back() != uint32_t(c)) v.push_back(uint32_t(c));
            }
        }
        // Declarations (feedback 2026-12-30 skytest): `supported_by=` names objects in ANY template (a banner on a
        // wall tile); every object with that name counts.
        auto objectOf = [&](uint64_t key) -> const IslandObject* {
            if (!key) return nullptr;
            const uint64_t owner = (key >> 16) - 1;
            const uint16_t index = uint16_t(key & 0xFFFF);
            if (owner >= owners.size() || index >= owners[owner].objects.size()) return nullptr;
            return &owners[owner].objects[index];
        };
        std::map<std::string, std::vector<uint64_t>> byName;
        for (const auto& [o, cs] : objComps)
            if (const auto* ob = objectOf(o); ob && !ob->name.empty()) byName[ob->name].push_back(o);
        auto objectSupported = [&](uint64_t o) {
            for (uint32_t c : objComps[o]) if (comps[c].supported) return true;
            return false;
        };
        for (bool changed = true; changed;) {
            changed = false;
            for (const auto& [o, cs] : objComps) {
                bool sup = false, viaName = false;
                for (uint32_t c : cs) sup = sup || comps[c].supported;
                if (!sup)
                    if (const auto* ob = objectOf(o))
                        for (const auto& n : ob->supportedBy) {
                            auto it = byName.find(n);
                            if (it == byName.end()) continue;
                            for (uint64_t other : it->second)
                                if (other != o && objectSupported(other)) { sup = viaName = true; break; }
                            if (sup) break;
                        }
                if (!sup) continue;
                for (uint32_t c : cs)
                    if (!comps[c].supported) {
                        comps[c].supported = true;
                        ++rep.supported;
                        ++(viaName ? rep.supportedByNamed : rep.supportedByObject);
                        changed = true;
                    }
            }
        }
    }

    for (size_t c = 0; c < comps.size(); ++c) {
        const Comp& cc = comps[c];
        if (cc.supported) continue;
        IslandReport::Island isl;
        isl.cells = cc.cells;
        isl.lo = isl.hi = cells[idx[cc.members[0]]].p;
        std::map<uint8_t, size_t> mats;
        std::vector<uint32_t> own;
        for (uint32_t i : cc.members) {
            const IslandCell& ce = cells[idx[i]];
            isl.lo = glm::min(isl.lo, ce.p);
            isl.hi = glm::max(isl.hi, ce.p);
            ++mats[ce.material];
            own.push_back(ce.owner);
        }
        std::sort(own.begin(), own.end());
        own.erase(std::unique(own.begin(), own.end()), own.end());
        isl.owners = own;
        isl.materials.assign(mats.begin(), mats.end());
        std::sort(isl.materials.begin(), isl.materials.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
        // gap: from every cell whose cell below is not in the island, scan down to the first solid cell
        int best = -1;
        for (uint32_t i : cc.members) {
            const glm::ivec3 p = cells[idx[i]].p;
            const int64_t below = find(p - glm::ivec3(0, 1, 0));
            if (below >= 0 && comp[below] == int32_t(c)) continue;
            for (int g = 0; g < q.maxGapScan && (best < 0 || g < best); ++g) {
                const glm::ivec3 b = p - glm::ivec3(0, 1 + g, 0);
                const int64_t j = find(b);
                if ((j >= 0 && comp[j] != int32_t(c)) || (j < 0 && q.solid && q.solid(b)) || b.y < q.floorY) {
                    best = g;
                    break;
                }
            }
            if (best == 0) break;
        }
        isl.gapBelow = best;
        isl.allowed = !own.empty();
        for (uint32_t o : own) if (o >= owners.size() || !owners[o].allowIslands) isl.allowed = false;
        // The objects it holds. Allowed by marker only when EVERY cell belongs to an object declared allow_island.
        {
            std::map<uint64_t, bool> held;
            bool allMarked = true;
            for (uint32_t i : cc.members) {
                const uint64_t key = cells[idx[i]].object;
                if (!key) { allMarked = false; continue; }
                held.emplace(key, true);
            }
            for (const auto& kv : held) {
                const uint64_t key = kv.first;
                const uint64_t owner = (key >> 16) - 1;
                const uint16_t index = uint16_t(key & 0xFFFF);
                const IslandObject* ob = owner < owners.size() && index < owners[owner].objects.size()
                                             ? &owners[owner].objects[index] : nullptr;
                if (!ob) { allMarked = false; continue; }
                if (std::find(isl.objects.begin(), isl.objects.end(), ob->name) == isl.objects.end())
                    isl.objects.push_back(ob->name);
                for (const auto& n : ob->supportedBy) isl.unmetSupport.push_back(n);
                if (ob->allowIsland) isl.reasons.push_back(ob->name + ": " + ob->reason);
                else allMarked = false;
            }
            if (!isl.allowed && allMarked && !held.empty()) {
                isl.allowed = true;
                ++rep.allowedByMarker;
            }
        }
        rep.islands.push_back(std::move(isl));
    }
    std::sort(rep.islands.begin(), rep.islands.end(), [](const auto& a, const auto& b) { return a.cells > b.cells; });
    return rep;
}

nlohmann::json islandReportJson(const IslandReport& r, const std::vector<IslandOwner>& owners, int vpm,
                                const std::function<std::string(uint8_t)>& materialName, size_t minCells,
                                size_t maxListed) {
    const float m = 1.0f / float(vpm);
    nlohmann::json list = nlohmann::json::array();
    size_t warned = 0, allowed = 0, small = 0;
    for (const auto& i : r.islands) {
        if (i.cells < minCells) { ++small; continue; }
        if (i.allowed) ++allowed; else ++warned;
        if (list.size() >= maxListed) continue;
        nlohmann::json mats = nlohmann::json::array();
        for (size_t k = 0; k < i.materials.size() && k < 3; ++k)
            mats.push_back({{"material", materialName ? materialName(i.materials[k].first)
                                                      : std::to_string(i.materials[k].first)},
                            {"cells", i.materials[k].second}});
        nlohmann::json own = nlohmann::json::array();
        for (uint32_t o : i.owners) own.push_back(o < owners.size() ? owners[o].label : std::to_string(o));
        list.push_back({{"cells", i.cells},
                        {"bounds_m", {{"min", {i.lo.x * m, i.lo.y * m, i.lo.z * m}},
                                      {"max", {(i.hi.x + 1) * m, (i.hi.y + 1) * m, (i.hi.z + 1) * m}}}},
                        {"materials", mats},
                        {"templates", own},
                        {"spans_templates", i.owners.size() > 1},
                        {"gap_below_m", i.gapBelow < 0 ? nlohmann::json(nullptr) : nlohmann::json(i.gapBelow * m)},
                        {"allowed", i.allowed}});
        if (!i.objects.empty()) list.back()["objects"] = i.objects;
        if (!i.reasons.empty()) list.back()["allowed_by_marker"] = i.reasons;
        if (!i.unmetSupport.empty()) list.back()["supported_by_unmet"] = i.unmetSupport;
    }
    return {{"cells_checked", r.totalCells}, {"components", r.components}, {"supported_components", r.supported},
            {"supported_by_object", r.supportedByObject}, {"supported_by_named", r.supportedByNamed},
            {"allowed_by_marker", r.allowedByMarker},
            {"ground_is_largest_component", r.groundIsLargest}, {"islands", warned}, {"allowed_islands", allowed},
            {"below_min_cells", small}, {"min_cells", minCells}, {"listed", list}};
}

} // namespace Phyxel::Core::VoxFound
