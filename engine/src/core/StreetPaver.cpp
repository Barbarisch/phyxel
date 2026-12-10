#include "core/StreetPaver.h"
#include "core/voxfound/MicroVoxelRelation.h"

#include <climits>
#include <algorithm>
#include <queue>
#include <cmath>
#include <unordered_map>

namespace Phyxel {
namespace Core {

namespace {
// floor-division micro -> cube (negative-safe, matches the build_settlement stamper)
inline int fl9(int v) { return v >= 0 ? v / 9 : -((-v + 8) / 9); }
inline long long colKey(int x, int z) {
    return (static_cast<long long>(x) << 32) ^ (z & 0xffffffffLL);
}
}  // namespace

// M0 row 2b: a failed spur says WHY, with its numbers (door, street junction, run length,
// drop, grade cap) - never a bare "too steep" count.
static std::string spurFailureLine(const glm::ivec3& door, const glm::ivec3& street, long manhattan,
                                   const AgentBox& box, const std::string& reason) {
    const int cap = std::max(1, box.maxStepUpMicro / std::max(1, box.halfWidthMicro));
    return "door (" + std::to_string(door.x) + "," + std::to_string(door.z) + " y" +
           std::to_string(door.y) + ") -> street (" + std::to_string(street.x) + "," +
           std::to_string(street.z) + " y" + std::to_string(street.y) + "): " +
           std::to_string(manhattan + 1) + " cells, drop " +
           std::to_string(std::abs(door.y - street.y)) + " micro, cap " + std::to_string(cap) +
           " micro/cell: " + reason;
}

PavingPlan planStreetPaving(const std::vector<Rect>& streets, glm::ivec2 originCubes,
                            const std::vector<DoorAnchor>& doors,
                            const std::vector<glm::ivec4>& buildingFootprints,
                            const std::function<int(int, int)>& groundMicroAt,
                            const AgentBox& box, const std::string& material) {
    PavingPlan plan;
    plan.material = material;
    if (streets.empty()) return plan;

    // V7: never pave a building footprint INTERIOR (inset 1 cube — a spur meeting the door at the
    // perimeter is fine). Footprint packing matches build_settlement: (x=bx, y=bz, z=bw, w=bd).
    auto insideFootprintInterior = [&](int mx, int mz) {
        const int cbx = fl9(mx), cbz = fl9(mz);
        for (const auto& f : buildingFootprints)
            if (cbx >= f.x + 1 && cbx <= f.x + f.z - 2 && cbz >= f.y + 1 && cbz <= f.y + f.w - 2)
                return true;
        return false;
    };

    // Column map: FIRST writer wins (streets are inserted before spurs, so at a junction the
    // street's graded surface dominates and the spur MEETS it).
    std::unordered_map<long long, int> cols;

    // --- Streets: grade the centerline along the long axis, broadcast LEVEL across the width ---
    for (const auto& s : streets) {
        const int wx0 = (originCubes.x + s.x) * 9, wz0 = (originCubes.y + s.z) * 9;
        const int wx1 = wx0 + s.w * 9, wz1 = wz0 + s.d * 9;  // exclusive
        if (s.w <= 0 || s.d <= 0) continue;
        const bool alongX = s.w >= s.d;
        const int cv = alongX ? (wz0 + wz1) / 2 : (wx0 + wx1) / 2;  // centerline micro row
        glm::ivec3 a, b;
        if (alongX) {
            a = {wx0, groundMicroAt(wx0, cv), cv};
            b = {wx1 - 1, groundMicroAt(wx1 - 1, cv), cv};
        } else {
            a = {cv, groundMicroAt(cv, wz0), wz0};
            b = {cv, groundMicroAt(cv, wz1 - 1), wz1 - 1};
        }
        const PathPlan center = planTerrainPath(groundMicroAt, a, b, box);
        if (!center.ok) continue;  // street too steep end-to-end (surfaced via missing coverage)
        for (const auto& c : center.cells) {
            if (alongX)
                for (int z = wz0; z < wz1; ++z) cols.emplace(colKey(c.x, z), c.surfaceY);
            else
                for (int x = wx0; x < wx1; ++x) cols.emplace(colKey(x, c.z), c.surfaceY);
        }
    }

    // --- Door spurs: door -> nearest street column, meeting the STREET's planned surface ---
    for (const auto& d : doors) {
        // nearest point on any street rect (world micro), Manhattan
        long bestDist = -1;
        int gx = 0, gz = 0;
        for (const auto& s : streets) {
            const int wx0 = (originCubes.x + s.x) * 9, wz0 = (originCubes.y + s.z) * 9;
            const int wx1 = wx0 + s.w * 9 - 1, wz1 = wz0 + s.d * 9 - 1;  // inclusive
            const int px = std::clamp(d.x, wx0, wx1), pz = std::clamp(d.z, wz0, wz1);
            const long dist = std::abs(px - d.x) + std::abs(pz - d.z);
            if (bestDist < 0 || dist < bestDist) { bestDist = dist; gx = px; gz = pz; }
        }
        if (bestDist < 0) continue;
        // A door AT (or hard against) the street is trivially connected — an urban setback-0 row
        // house opens straight onto the paving; a zero-length "spur" is not a failure (live find:
        // 11/21 flush town doors read as "too steep" on flat ground).
        if (bestDist <= box.halfWidthMicro + 1 || cols.count(colKey(d.x, d.z))) {
            cols.emplace(colKey(d.x, d.z), groundMicroAt(d.x, d.z));   // pave the threshold cell
            ++plan.spursPlanned;
            continue;
        }
        auto it = cols.find(colKey(gx, gz));
        const int gS = (it != cols.end()) ? it->second : groundMicroAt(gx, gz);
        const PathPlan spur =
            planTerrainPath(groundMicroAt, {d.x, d.surfaceY, d.z}, {gx, gS, gz}, box);
        if (!spur.ok) {
            ++plan.spursFailed;
            plan.spurFailures.push_back(spurFailureLine({d.x, d.surfaceY, d.z}, {gx, gS, gz},
                                                        bestDist, box, spur.reason));
            continue;
        }
        ++plan.spursPlanned;
        // carve the spur box.halfWidthMicro wide, perpendicular to travel (the proven ribbon shape)
        const auto& cs = spur.cells;
        for (size_t i = 0; i < cs.size(); ++i) {
            bool tX = false, tZ = false;
            if (i + 1 < cs.size()) { tX |= cs[i + 1].x != cs[i].x; tZ |= cs[i + 1].z != cs[i].z; }
            if (i > 0)             { tX |= cs[i].x != cs[i - 1].x; tZ |= cs[i].z != cs[i - 1].z; }
            if (!tX && !tZ) tX = true;
            for (int o = -box.halfWidthMicro; o <= box.halfWidthMicro; ++o) {
                const int cx = cs[i].x + (tZ ? o : 0), cz = cs[i].z + (tX ? o : 0);
                cols.emplace(colKey(cx, cz), cs[i].surfaceY);
            }
        }
    }

    // --- Classify + order (deterministic: sorted by z, then x) ---
    // CUT columns are INCLUDED (pc.cut=true): the applier removes the terrain cubes whose top face
    // exceeds `surface` (cubes >= surface/9), then paves [base .. surface] — closing the old
    // stamper's cut_cells_unpaved gap (unwalkable terrain bulges at hill transitions).
    std::vector<PavedColumn> out;
    out.reserve(cols.size());
    for (const auto& [k, S] : cols) {
        const int x = static_cast<int>(k >> 32);
        const int z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
        if (insideFootprintInterior(x, z)) continue;
        const int terr = groundMicroAt(x, z);
        PavedColumn pc;
        pc.x = x; pc.z = z; pc.surface = S;
        if (S > terr) { ++plan.fillCols; }
        else if (S == terr) { ++plan.levelCols; }
        else { pc.cut = true; ++plan.cutCols; }
        out.push_back(pc);
    }
    std::sort(out.begin(), out.end(), [](const PavedColumn& a, const PavedColumn& b) {
        if (a.z != b.z) return a.z < b.z;
        return a.x < b.x;
    });
    plan.columns = std::move(out);
    plan.ok = !plan.columns.empty();
    return plan;
}

PavingPlan planWayPaving(const std::vector<WayRibbon>& ways,
                         const std::function<int(int, int)>& groundMicroAt,
                         const AgentBox& box, const std::string& material,
                         const std::vector<glm::ivec4>& plazas,
                         const std::vector<glm::ivec2>& fordCells) {
    PavingPlan plan;
    plan.material = material;
    if (!groundMicroAt) return plan;
    std::unordered_map<long long, int> cols;   // first writer wins (a junction keeps the first way's surface)
    std::unordered_map<long long, int> colWidth;   // O37 (a): the paved width of the way that wrote the column
    for (const auto& w : ways) {
        if (w.cells.size() < 2 || w.widthCubes <= 0) continue;
        const float r = 0.5f * static_cast<float>(w.widthCubes) * 9.0f;   // the ribbon's half-width (micro)
        for (size_t k = 0; k + 1 < w.cells.size(); ++k) {
            // the centre line of this leg, graded over the terrain between the node centres (both nodes
            // pinned at their own ground, so consecutive legs of one way meet at the shared node's grade)
            const glm::ivec2 ca = w.cells[k], cb = w.cells[k + 1];
            const glm::ivec3 a{ca.x * 9 + 4, groundMicroAt(ca.x * 9 + 4, ca.y * 9 + 4), ca.y * 9 + 4};
            const glm::ivec3 b{cb.x * 9 + 4, groundMicroAt(cb.x * 9 + 4, cb.y * 9 + 4), cb.y * 9 + 4};
            if (a.x == b.x && a.z == b.z) continue;
            // O39 (pm_chain495.txt): a WAY rises at most the walker graph's riser (box.maxStepUpMicro) per cell
            const PathPlan centre = planTerrainPath(groundMicroAt, a, b, box, box.maxStepUpMicro);
            if (!centre.ok || centre.cells.empty()) { ++plan.waysLegsFailed; continue; }   // too steep end to end: surfaced as missing coverage, and COUNTED
            if (!centre.reason.empty()) ++plan.waysLegsCutToGrade;   // O39: an end was cut down to the way's grade
            if (centre.maxCutMicro > plan.waysDeepestCutMicro) { plan.waysDeepestCutMicro = centre.maxCutMicro; plan.waysDeepestCutLeg = glm::ivec4(ca.x, ca.y, cb.x, cb.y); }
            // every micro column within r of the leg (a capsule: the segment plus a disc at each node) takes the
            // surface of the centre-line cell it projects onto - LEVEL across the width, graded along it
            const glm::vec2 pa(static_cast<float>(a.x), static_cast<float>(a.z)), pb(static_cast<float>(b.x), static_cast<float>(b.z));
            const glm::vec2 ab = pb - pa;
            const float ab2 = glm::dot(ab, ab);
            const int x0 = static_cast<int>(std::floor(std::min(pa.x, pb.x) - r)), x1 = static_cast<int>(std::ceil(std::max(pa.x, pb.x) + r));
            const int z0 = static_cast<int>(std::floor(std::min(pa.y, pb.y) - r)), z1 = static_cast<int>(std::ceil(std::max(pa.y, pb.y) + r));
            const int last = static_cast<int>(centre.cells.size()) - 1;
            for (int z = z0; z <= z1; ++z)
                for (int x = x0; x <= x1; ++x) {
                    const glm::vec2 pt(static_cast<float>(x), static_cast<float>(z));
                    const float t = ab2 > 0.0f ? std::clamp(glm::dot(pt - pa, ab) / ab2, 0.0f, 1.0f) : 0.0f;
                    const glm::vec2 q = pa + ab * t;
                    if (glm::length(pt - q) > r) continue;
                    const int i = std::clamp(static_cast<int>(std::lround(t * static_cast<float>(last))), 0, last);
                    if (cols.emplace(colKey(x, z), centre.cells[static_cast<size_t>(i)].surfaceY).second) colWidth[colKey(x, z)] = w.widthCubes;
                }
            // O73 (pm_chain869.txt): a leg is ALSO paved over every cube cell of a 4-connected line between its node cells
            // (one axis per step), in full, each column at the level of the centre-line point it projects onto. Along an
            // axis these are the capsule's own columns. On a DIAGONAL a one-cube way's capsule covers only the corners of
            // the cells beside the line, so the cells of a graded ramp met at their corners and the residents' graph -
            // which steps cell to cell along the axes - could not follow the way where it was cut below the ground
            // (the lab hamlet's ford: a house cut off).
            {
                int cx = ca.x, cz = ca.y;
                const int ex = cb.x, ez = cb.y, dxc = std::abs(ex - cx), dzc = std::abs(ez - cz);
                const int sxc = ex > cx ? 1 : -1, szc = ez > cz ? 1 : -1;
                int err = dxc - dzc;
                for (;;) {
                    for (int z = cz * 9; z < cz * 9 + 9; ++z)
                        for (int x = cx * 9; x < cx * 9 + 9; ++x) {
                            const glm::vec2 pt(static_cast<float>(x), static_cast<float>(z));
                            const float t = ab2 > 0.0f ? std::clamp(glm::dot(pt - pa, ab) / ab2, 0.0f, 1.0f) : 0.0f;
                            const int i = std::clamp(static_cast<int>(std::lround(t * static_cast<float>(last))), 0, last);
                            if (cols.emplace(colKey(x, z), centre.cells[static_cast<size_t>(i)].surfaceY).second) colWidth[colKey(x, z)] = w.widthCubes;
                        }
                    if (cx == ex && cz == ez) break;
                    if (2 * err > -dzc) { err -= dzc; cx += sxc; } else { err += dxc; cz += szc; }
                }
            }
        }
    }
    // D73 (a) (pm_chain567.txt): a TRUE FORD. Every way column inside a ford cell takes the ground at that column - the
    // creek's bed - and the lower envelope below then cuts the approaches down to it at the ways' grade. Nothing is
    // raised, so nothing is filled at a ford and the bed is not dammed. (x 9 / floor: a ford cell is a cube cell.)
    if (!fordCells.empty()) {
        std::unordered_map<long long, char> fc;
        for (const auto& c : fordCells) fc[colKey(c.x, c.y)] = 1;
        for (auto& [k, S] : cols) {
            const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
            if (!fc.count(colKey(fl9(x), fl9(z)))) continue;
            S = groundMicroAt(x, z);
            ++plan.fordPinnedCols;
        }
    }
    // chain 89 (M5b-1): at a BEND two legs' capsules overlap and the first writer's surface meets the other leg's
    // at a seam - 6 adjacent columns differed by more than the step-up where leg 1 was still descending the
    // ridge's cut and leg 2 started at the node's grade. The surface is therefore relaxed into the 2-D
    // slope-limited LOWER envelope over the column set (S'(c) = min over c' of S(c') + cap x dist4(c, c'), the
    // 1-D rule of planTerrainPath in two dimensions; a Dijkstra with the cap per micro step): every 4-neighbour
    // step is at most the cap (<= the step-up), nothing rises, a seam becomes a shallow cut.
    // O39: in NINTHS of a micro, the cap = box.maxStepUpMicro ninths a column - 9 columns (a cell) rise at most the
    // walker graph's riser. The surfaces are floored back to micro after the relaxation.
    {
        const int cap = std::max(1, box.maxStepUpMicro);
        for (auto& [k, S] : cols) S *= 9;
        using QE = std::pair<int, long long>;
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> open;
        for (const auto& [k, S] : cols) open.push({S, k});
        static const int NB[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        while (!open.empty()) {
            const auto [S, k] = open.top(); open.pop();
            auto it = cols.find(k);
            if (it == cols.end() || S > it->second) continue;
            const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
            for (const auto& nb : NB) {
                auto jt = cols.find(colKey(x + nb[0], z + nb[1]));
                if (jt == cols.end()) continue;
                if (S + cap < jt->second) { jt->second = S + cap; open.push({jt->second, jt->first}); }
            }
        }
        for (auto& [k, S] : cols) S = S >= 0 ? S / 9 : -((-S + 8) / 9);
    }
    // M5e-1: the plazas. A plaza column no way wrote starts at its own ground; it is then held inside the band the
    // ways' columns allow (within `cap` per micro of every way column, measured through the plaza - so the walker
    // steps on and off the way anywhere along it), and relaxed into the slope-limited lower envelope across the
    // plaza. The ways' columns are sources only: none of them moves. (x 9: a plaza is given in cubes; the paver
    // works in micro columns - the grid's own tie, as everywhere in this file.)
    if (!plazas.empty()) {
        // O39 (pm_chain495.txt, chain 500): the plaza at the WAYS' grade too - every value below is in NINTHS of a micro and
        // the cap is box.maxStepUpMicro ninths a column (4 micro a cell); floored back to micro at the end. At 2 micro a
        // column the square's ramps were one-way to the walker graph (the walled city: 9 houses not reachable from its hub).
        const int cap = std::max(1, box.maxStepUpMicro);
        static const int NB[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
        std::unordered_map<long long, int> pz;
        for (const auto& r : plazas)
            for (int z = r.y * 9; z < (r.y + r.w) * 9; ++z)
                for (int x = r.x * 9; x < (r.x + r.z) * 9; ++x)
                    if (!cols.count(colKey(x, z))) pz.emplace(colKey(x, z), groundMicroAt(x, z) * 9);
        // O37 (a) (pm_chain421.txt): the plaza is the WIDENED STREET - a column takes the surface of the nearest column
        // of the WIDEST way beside the plaza (the street the market widens; chain 422: with every way a source a
        // steep cross lane put its own slope on the square) - distance through the plaza, 4-neighbour, a breadth-first
        // front in a fixed order - not its own ground. The narrower ways cross at their own grade. At its own ground a plaza beside a street graded level across
        // a slope climbed 1 : 1 either side of it and no well or stall could stand (the live town, chain 410). The
        // ground under it is cut or filled like a way's. A plaza no way touches keeps its own ground. The clamps and
        // the relaxation below still hold every column within the walker's step of the ways and of its neighbours.
        {
            std::vector<long long> order;
            order.reserve(pz.size());
            for (const auto& r : plazas)
                for (int z = r.y * 9; z < (r.y + r.w) * 9; ++z)
                    for (int x = r.x * 9; x < (r.x + r.z) * 9; ++x)
                        if (pz.count(colKey(x, z))) order.push_back(colKey(x, z));
            std::unordered_map<long long, int> level;   // plaza column -> the way surface it carries
            std::vector<long long> front;
            int widest = 0;
            for (const long long k : order) {
                const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
                for (const auto& nb : NB) { const auto w = colWidth.find(colKey(x + nb[0], z + nb[1])); if (w != colWidth.end()) widest = std::max(widest, w->second); }
            }
            for (const long long k : order) {
                const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
                int best = INT_MAX;   // beside several such columns: the lowest (deterministic)
                for (const auto& nb : NB) {
                    const auto w = cols.find(colKey(x + nb[0], z + nb[1]));
                    if (w == cols.end()) continue;
                    const auto ww = colWidth.find(w->first);
                    if (ww != colWidth.end() && ww->second == widest) best = std::min(best, w->second);
                }
                if (best != INT_MAX && level.emplace(k, best * 9).second) front.push_back(k);
            }
            while (!front.empty()) {
                std::vector<long long> next;
                for (const long long k : front) {
                    const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
                    for (const auto& nb : NB) {
                        const long long nk = colKey(x + nb[0], z + nb[1]);
                        if (pz.count(nk) && level.emplace(nk, level[k]).second) next.push_back(nk);
                    }
                }
                front.swap(next);
            }
            for (const auto& [k, S] : level) pz[k] = S;
        }
        using QE = std::pair<int, long long>;
        // min over the way columns of (sign * S + cap * distance through the plaza)
        const auto spread = [&](int sign) {
            std::unordered_map<long long, int> best;
            std::priority_queue<QE, std::vector<QE>, std::greater<QE>> open;
            for (const auto& [k, S0] : pz) {
                (void)S0;
                const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
                for (const auto& nb : NB) {
                    const auto w = cols.find(colKey(x + nb[0], z + nb[1]));
                    if (w == cols.end()) continue;
                    const int v = sign * w->second * 9 + cap;
                    auto b = best.find(k);
                    if (b == best.end() || v < b->second) { best[k] = v; open.push({v, k}); }
                }
            }
            while (!open.empty()) {
                const auto [v, k] = open.top(); open.pop();
                if (v > best[k]) continue;
                const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
                for (const auto& nb : NB) {
                    const long long nk = colKey(x + nb[0], z + nb[1]);
                    if (!pz.count(nk)) continue;
                    auto b = best.find(nk);
                    if (b == best.end() || v + cap < b->second) { best[nk] = v + cap; open.push({v + cap, nk}); }
                }
            }
            return best;
        };
        const auto upper = spread(+1), lowerNeg = spread(-1);
        for (auto& [k, S] : pz) {
            const auto l = lowerNeg.find(k); if (l != lowerNeg.end()) S = std::max(S, -l->second);
            const auto u = upper.find(k);    if (u != upper.end()) S = std::min(S, u->second);   // the upper bound wins: nothing rises past a step
        }
        std::priority_queue<QE, std::vector<QE>, std::greater<QE>> open;
        for (const auto& [k, S] : pz) open.push({S, k});
        while (!open.empty()) {
            const auto [S, k] = open.top(); open.pop();
            if (S > pz[k]) continue;
            const int x = static_cast<int>(k >> 32), z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
            for (const auto& nb : NB) {
                auto jt = pz.find(colKey(x + nb[0], z + nb[1]));
                if (jt == pz.end()) continue;
                if (S + cap < jt->second) { jt->second = S + cap; open.push({jt->second, jt->first}); }
            }
        }
        for (const auto& [k, S] : pz) cols.emplace(k, S >= 0 ? S / 9 : -((-S + 8) / 9));
        plan.plazaCols = static_cast<long>(pz.size());
    }
    std::vector<PavedColumn> out;
    out.reserve(cols.size());
    for (const auto& [k, S] : cols) {
        const int x = static_cast<int>(k >> 32);
        const int z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
        const int terr = groundMicroAt(x, z);
        PavedColumn pc;
        pc.x = x; pc.z = z; pc.surface = S;
        if (S > terr) { ++plan.fillCols; }
        else if (S == terr) { ++plan.levelCols; }
        else { pc.cut = true; ++plan.cutCols; }
        out.push_back(pc);
    }
    std::sort(out.begin(), out.end(), [](const PavedColumn& a, const PavedColumn& b) {
        if (a.z != b.z) return a.z < b.z;
        return a.x < b.x;
    });
    plan.columns = std::move(out);
    plan.ok = !plan.columns.empty();
    return plan;
}

PavingPlan planDoorSpurs(const std::vector<DoorAnchor>& doors,
                         const std::vector<glm::ivec4>& buildingFootprints,
                         const std::vector<glm::ivec4>& streetColumns,
                         const std::function<int(int, int)>& groundMicroAt,
                         const AgentBox& box, const std::string& material,
                         const std::vector<bool>& levelsStated) {
    PavingPlan plan;
    plan.material = material;
    if (doors.empty() || streetColumns.empty()) return plan;

    // M5b-1 (chain 103): a spur never paves a cube INSIDE a building's footprint, walls included - the applier clears
    // the whole cube column of every paved micro column, and the spur starts at the cell OUTSIDE the door anyway.
    auto insideFootprintInterior = [&](int mx, int mz) {
        const int cbx = fl9(mx), cbz = fl9(mz);
        for (const auto& f : buildingFootprints)
            if (cbx >= f.x && cbx <= f.x + f.z - 1 && cbz >= f.y && cbz <= f.y + f.w - 1)
                return true;
        return false;
    };

    // The street's planned surfaces (already stamped): the spur MEETS these, never re-emits them.
    std::unordered_map<long long, int> street;
    street.reserve(streetColumns.size());
    for (const auto& c : streetColumns) street.emplace(colKey(c.x, c.z), c.w);   // (x, startRow, z, surface)

    std::unordered_map<long long, int> cols;   // spur columns only
    const auto stampSpur = [&](const PathPlan& sp) {
        const auto& cs = sp.cells;
        for (size_t i = 0; i < cs.size(); ++i) {
            bool tX = false, tZ = false;
            if (i + 1 < cs.size()) { tX |= cs[i + 1].x != cs[i].x; tZ |= cs[i + 1].z != cs[i].z; }
            if (i > 0)             { tX |= cs[i].x != cs[i - 1].x; tZ |= cs[i].z != cs[i - 1].z; }
            if (!tX && !tZ) tX = true;
            for (int o = -box.halfWidthMicro; o <= box.halfWidthMicro; ++o) {
                const int cx = cs[i].x + (tZ ? o : 0), cz = cs[i].z + (tX ? o : 0);
                if (street.count(colKey(cx, cz))) continue;   // first writer wins: the street
                cols.emplace(colKey(cx, cz), cs[i].surfaceY);
            }
        }
    };
    // O39 (g2), the audit's 6A: the spurs the ways' grade fits are planned FIRST; the ones it does not fit come after
    // them (pass 2), so a dogleg sees every ordinary spur.
    struct Deferred { size_t door; long bestDist; int gx, gz, gS; };
    std::vector<Deferred> deferred;
    for (size_t di = 0; di < doors.size(); ++di) {
        const DoorAnchor& d = doors[di];
        // nearest street column, Manhattan (the street is a dense set of columns, so the nearest
        // column IS the nearest point of the paving)
        long bestDist = -1;
        int gx = 0, gz = 0, gS = 0;
        for (const auto& c : streetColumns) {
            const long dist = std::abs(c.x - d.x) + std::abs(c.z - d.z);
            if (bestDist < 0 || dist < bestDist) { bestDist = dist; gx = c.x; gz = c.z; gS = c.w; }
        }
        if (bestDist < 0) continue;
        if (bestDist <= box.halfWidthMicro + 1 || street.count(colKey(d.x, d.z))) {
            // REHEARSAL, OPEN (measured on the first village, run 0, not fixed): this "spur" is ONE micro column. The
            // walker is 2 * halfWidthMicro + 1 wide; where the way beside the door is a cutting the columns round it
            // keep the bank (the longhouse of run 0: door column 1 off the way's edge, SnowGrass to 900 at
            // (-71231..-71229, -89451..-89446) over a way at 896). A walker's square was tried and taken out again:
            // after the map's ground was corrected no door of the village comes this way, so nothing showed it working.
            if (!street.count(colKey(d.x, d.z)))
                cols.emplace(colKey(d.x, d.z), groundMicroAt(d.x, d.z));   // pave the threshold cell
            ++plan.spursPlanned;
            continue;
        }
        // O39 (k) (pm_chain515.txt): a door spur at the ways' grade (4 micro a cell). At 2 micro a column a spur was walked
        // by the gate's probe and not by the residents' graph (the village's island lot). On a MAP lot the cells of the
        // door's approach then take the level the MAP states for them (the realizer overrides those columns after this
        // plan - SettlementBuildService, the door spurs unit): one rule for the spur and the approach.
        PathPlan spur =
            planTerrainPath(groundMicroAt, {d.x, d.surfaceY, d.z}, {gx, gS, gz}, box, box.maxStepUpMicro);
        // (chain 522) a spur is never CUT to grade: its start is the door's threshold and its end the street's surface,
        // and lowering either leaves a riser there. Where the gentle grade does not fit, the spur is planned at the old
        // cap as before (walked by the gate's probe; steeper than the residents' graph takes) or refused with its numbers.
        // Rehearsal merge (the first village, runs 1 and 2: the blacksmith @-7882,-9930 - threshold 894, the way 887 at
        // its second cell out; the map states the approach [890, 887] STRAIGHT out of the door, the spur could not drop
        // 7 micro at the ways' grade in that run and went round by a dogleg 16 columns along the frontage; the cell
        // the map calls the way's stood a bank at 900 and neither gate could reach it). Where the caller states the
        // approach's levels the spur's own grade decides nothing - its columns there take the stated levels - so
        // the spur stays the straight band, cut to grade; the riser audit reads what that leaves.
        if (spur.ok && spur.reason.rfind("cut to grade", 0) == 0 && di < levelsStated.size() && levelsStated[di]) {
            ++plan.spursPlanned; ++plan.spursStraightOnAStatedApproach;
            stampSpur(spur);
            continue;
        }
        if (spur.ok && spur.reason.rfind("cut to grade", 0) == 0) { deferred.push_back({di, bestDist, gx, gz, gS}); continue; }
        if (!spur.ok) {
            ++plan.spursFailed;
            plan.spurFailures.push_back(spurFailureLine({d.x, d.surfaceY, d.z}, {gx, gS, gz},
                                                        bestDist, box, spur.reason));
            continue;
        }
        ++plan.spursPlanned;
        stampSpur(spur);
    }
    for (const auto& df : deferred) {
        const DoorAnchor& d = doors[df.door];
        const long bestDist = df.bestDist;
        const int gx = df.gx, gz = df.gz, gS = df.gS;
        PathPlan spur;
        {
            // O39 (g2) (pm_chain557.txt): before the old cap, a DOGLEG - a ramp ALONG the frontage at the ways' grade
            // (leg 1, parallel to the street), then a LEVEL piece across to the street at its surface (leg 2). A straight
            // run to a further street column was tried first (chain 558) and lay along the street above it.
            bool further = false;
            int rjOff = 0, rjGrade = 0, rjLine = 0, rjFoot = 0, rjDoor = 0, rjSpur = 0, rjStreet = 0;   // why a dogleg was refused
            {
                const long rise = box.maxStepUpMicro;
                const bool acrossIsZ = std::abs(gz - d.z) >= std::abs(gx - d.x);   // the door -> street direction
                const long need = (static_cast<long>(std::abs(gS - d.surfaceY)) * 9 + rise - 1) / rise;
                const long tMax = 2 * need + 2 * bestDist;   // REASONED: a bound on the search, not a size
                const long reach = bestDist + box.halfWidthMicro + 1;   // the corner is no further off the street than the door
                for (long t = 1; t <= tMax && !further; ++t) {
                    for (int sgn = -1; sgn <= 1 && !further; sgn += 2) {
                        const int cx = d.x + (acrossIsZ ? sgn * static_cast<int>(t) : 0);
                        const int cz = d.z + (acrossIsZ ? 0 : sgn * static_cast<int>(t));
                        long cd = -1; int sx = 0, sz = 0, sS = 0;
                        for (const auto& c : streetColumns) {
                            const long dist = std::abs(c.x - cx) + std::abs(c.z - cz);
                            if (cd < 0 || dist < cd) { cd = dist; sx = c.x; sz = c.z; sS = c.w; }
                        }
                        if (cd < 1 || cd > reach) { ++rjOff; continue; }
                        if (static_cast<long>(std::abs(sS - d.surfaceY)) * 9 > t * rise) { ++rjGrade; continue; }
                        PathPlan l1 = planTerrainPath(groundMicroAt, {d.x, d.surfaceY, d.z}, {cx, sS, cz}, box, box.maxStepUpMicro);
                        if (!l1.ok || l1.reason.rfind("cut to grade", 0) == 0) continue;
                        PathPlan l2 = planTerrainPath(groundMicroAt, {cx, sS, cz}, {sx, sS, sz}, box, box.maxStepUpMicro);
                        if (!l2.ok || l2.reason.rfind("cut to grade", 0) == 0) continue;
                        bool bad = false;
                        for (const auto& pc : l1.cells)
                            if (insideFootprintInterior(pc.x, pc.z) || street.count(colKey(pc.x, pc.z))) { bad = true; break; }
                        for (const auto& pc : l2.cells)
                            if (!bad && insideFootprintInterior(pc.x, pc.z)) { bad = true; break; }
                        if (bad) { ++rjLine; continue; }
                        // the columns this dogleg would pave (the band across each leg, a full square at the corner)
                        std::unordered_map<long long, int> mine;
                        const auto band = [&](const std::vector<PathCell>& cells) {
                            for (size_t i = 0; i < cells.size(); ++i) {
                                bool tX = false, tZ = false;
                                if (i + 1 < cells.size()) { tX |= cells[i + 1].x != cells[i].x; tZ |= cells[i + 1].z != cells[i].z; }
                                if (i > 0)                { tX |= cells[i].x != cells[i - 1].x; tZ |= cells[i].z != cells[i - 1].z; }
                                if (!tX && !tZ) tX = true;
                                for (int o = -box.halfWidthMicro; o <= box.halfWidthMicro; ++o) {
                                    const int bx = cells[i].x + (tZ ? o : 0), bz = cells[i].z + (tX ? o : 0);
                                    if (street.count(colKey(bx, bz))) continue;
                                    mine.emplace(colKey(bx, bz), cells[i].surfaceY);
                                }
                            }
                        };
                        band(l1.cells);
                        for (int ox = -box.halfWidthMicro; ox <= box.halfWidthMicro; ++ox)
                            for (int oz = -box.halfWidthMicro; oz <= box.halfWidthMicro; ++oz)
                                if (!street.count(colKey(cx + ox, cz + oz))) mine.emplace(colKey(cx + ox, cz + oz), static_cast<int>(sS));
                        band(l2.cells);
                        for (const auto& [k, S] : mine) {
                            const int x = static_cast<int>(k >> 32);
                            const int z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
                            // refused: a column of it (the band and the corner square count) inside a footprint; within
                            // the half width + 1 of ANOTHER door; on an existing spur column at another surface; beside
                            // a street or spur column more than the step-up away.
                            if (insideFootprintInterior(x, z)) { bad = true; ++rjFoot; break; }
                            const int r = box.halfWidthMicro + 1;
                            for (size_t oi = 0; oi < doors.size() && !bad; ++oi) {
                                if (oi == df.door || (doors[oi].x == d.x && doors[oi].z == d.z)) continue;
                                if (std::abs(x - doors[oi].x) <= r && std::abs(z - doors[oi].z) <= r) bad = true;
                            }
                            if (bad) { ++rjDoor; break; }
                            const auto own = cols.find(k);
                            if (own != cols.end() && own->second != S) { bad = true; ++rjSpur; break; }
                            const int n4[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
                            for (const auto& n : n4) {
                                const auto it = street.find(colKey(x + n[0], z + n[1]));
                                if (it != street.end() && std::abs(it->second - S) > box.maxStepUpMicro) { bad = true; ++rjStreet; break; }
                                const auto ic = cols.find(colKey(x + n[0], z + n[1]));
                                if (ic != cols.end() && std::abs(ic->second - S) > box.maxStepUpMicro) { bad = true; ++rjSpur; break; }
                            }
                            if (bad) break;
                        }
                        if (bad) continue;
                        for (const auto& [k, S] : mine) cols.emplace(k, S);
                        further = true;
                        ++plan.spursByALongerRun;
                        ++plan.spursPlanned;
                        plan.spurLongestRunColumns = std::max(plan.spurLongestRunColumns, static_cast<int>(t + cd));
                    }
                }
            }
            if (further) continue;
            spur = planTerrainPath(groundMicroAt, {d.x, d.surfaceY, d.z}, {gx, gS, gz}, box);
            if (spur.ok) {
                ++plan.spursAtTheOldCap;
                plan.spursAtTheOldCapNotes.push_back(
                    "door (" + std::to_string(d.x) + "," + std::to_string(d.z) + ") threshold " + std::to_string(d.surfaceY) +
                    ", the street " + std::to_string(gS) + " at " + std::to_string(bestDist) + " columns; doglegs refused: " +
                    std::to_string(rjOff) + " corner off the street, " + std::to_string(rjGrade) + " too short for the grade, " +
                    std::to_string(rjLine) + " line through a footprint or along the street, " + std::to_string(rjFoot) +
                    " a column in a footprint, " + std::to_string(rjDoor) + " near another door, " + std::to_string(rjSpur) +
                    " on or beside another spur, " + std::to_string(rjStreet) + " beside the street above the step");
            }
        }
        if (!spur.ok) {
            ++plan.spursFailed;
            plan.spurFailures.push_back(spurFailureLine({d.x, d.surfaceY, d.z}, {gx, gS, gz},
                                                        bestDist, box, spur.reason));
            continue;
        }
        ++plan.spursPlanned;
        stampSpur(spur);
    }

    std::vector<PavedColumn> out;
    out.reserve(cols.size());
    for (const auto& [k, S] : cols) {
        const int x = static_cast<int>(k >> 32);
        const int z = static_cast<int>(static_cast<int32_t>(k & 0xffffffffLL));
        if (insideFootprintInterior(x, z)) continue;
        const int terr = groundMicroAt(x, z);
        PavedColumn pc;
        pc.x = x; pc.z = z; pc.surface = S;
        if (S > terr) { ++plan.fillCols; }
        else if (S == terr) { ++plan.levelCols; }
        else { pc.cut = true; ++plan.cutCols; }
        out.push_back(pc);
    }
    std::sort(out.begin(), out.end(), [](const PavedColumn& a, const PavedColumn& b) {
        if (a.z != b.z) return a.z < b.z;
        return a.x < b.x;
    });
    plan.columns = std::move(out);
    plan.ok = plan.spursPlanned > 0;   // a plan with only trivially-connected doors is still OK
    return plan;
}

std::vector<int> planDoorstepFills(int thresholdFeet, const std::vector<int>& groundFeet, int stepUpMicro) {
    // M5b-1 chain 98: the standing level descends at most `stepUp` per cell FROM THE PREVIOUS CELL'S LEVEL, the
    // threshold first. A cell whose ground offers that level (or more) takes its ground as the level - no fill - and the
    // walk goes on outward: the face can lie beyond a level apron (the hall house of chain 98: apron 901 one cell out,
    // the street at 892 behind it; the rule as it stood ended at the apron and left a 9-micro riser). A cell whose
    // ground is lower is raised to (previous level - stepUp).
    std::vector<int> fills(groundFeet.size(), INT_MIN);
    int level = thresholdFeet;
    for (size_t k = 0; k < groundFeet.size(); ++k) {
        const int feetOutside = groundFeet[k];
        if (feetOutside == INT_MIN) break;
        if (feetOutside >= level - stepUpMicro) { level = feetOutside; continue; }
        fills[k] = level - stepUpMicro;
        level = fills[k];
    }
    return fills;
}

int padCubeForStreet(int wayFeetMicro, int thresholdAbovePadMicro, int stepUpMicro) {
    // threshold = padCube * 9 + thresholdAbovePad >= wayFeet - 1: the smallest such pad (ceil division, negative-safe).
    // stepUp is the doorsteps' business from here (T - W in [-1, 7] <= one cell of stoop plus a sill).
    (void)stepUpMicro;
    const int num = wayFeetMicro - 1 - thresholdAbovePadMicro;
    return (num >= 0) ? (num + 8) / 9 : -((-num) / 9);
}

std::vector<int> planDoorstepLevels(int thresholdFeet, const std::vector<int>& groundFeet, const std::vector<bool>& paved,
                                    int stepUpMicro, const std::function<int(int)>& asBuilt) {
    std::vector<int> target(groundFeet.size(), INT_MIN);
    int kw = -1;
    for (size_t i = 0; i < groundFeet.size(); ++i) {
        if (groundFeet[i] == INT_MIN) break;
        if (i < paved.size() && paved[i]) { kw = static_cast<int>(i); break; }
    }
    // chain 107: anchor or none, every unpaved cell takes clamp(aim, level - step, level) - never above the previous
    // level (the lintel: a cell above the threshold is CUT), never more than a step below it (FILLED); the aim is
    // the way's level when a way is in reach, the cell's own ground otherwise (the descent rule, cuts included)
    const int last = (kw >= 0) ? kw : static_cast<int>(groundFeet.size());
    int level = thresholdFeet;
    for (int i = 0; i < last; ++i) {
        const int g = groundFeet[static_cast<size_t>(i)];
        if (g == INT_MIN) break;
        const int aim = (kw >= 0) ? groundFeet[static_cast<size_t>(kw)] : g;
        int desired = std::clamp(aim, level - stepUpMicro, level);
        // as it will stand: never above the previous level (asBuilt is monotone and the previous level stands as
        // stated), and a level that stands higher than stated only shortens this riser - the next one starts from it
        if (asBuilt) desired = std::min(level, asBuilt(desired));
        if (g != desired) target[static_cast<size_t>(i)] = desired;
        level = desired;
    }
    // the riser onto the way itself: within a step, or ONE sill on the way's edge cell when that brings the way within a
    // step (chain 109: an 18-micro "sill" rose on a way edge 22 below the door - a wall, not a step; left as found and
    // reported instead)
    // Pass 4 (the riser every body climbs is 2 micro, and a pad is seated on whole cubes: a threshold stands 5-6 micro
    // over the paving it opens onto at 6 doors of the lab village and town - one sill no longer reaches): up to
    // kMaxSills sills, one on each of the way's cells outward from its edge, each a step under the one before, until
    // the way is within a step. If they do not bring it within a step, NONE is laid (chain 109's wall stays unbuilt).
    if (kw >= 0) {
        constexpr int kMaxSills = 3;
        const int way = groundFeet[static_cast<size_t>(kw)];
        int cur = level;
        std::vector<std::pair<size_t, int>> sills;
        for (size_t c = static_cast<size_t>(kw); cur - way > stepUpMicro && static_cast<int>(sills.size()) < kMaxSills && c < groundFeet.size(); ++c) {
            if (groundFeet[c] == INT_MIN) break;
            int t = cur - stepUpMicro;
            if (asBuilt) t = std::min(cur, asBuilt(t));
            if (t <= groundFeet[c] || t >= cur) break;
            sills.push_back({c, t});
            cur = t;
        }
        if (!sills.empty() && cur - way <= stepUpMicro)
            for (const auto& s : sills) target[s.first] = s.second;
    }
    return target;
}

void statePavingAsBuiltOnVoxels(PavingPlan& plan) {
    for (auto& c : plan.columns) c.surface = VoxFound::microTopAsBuilt(c.surface);
    // one statement per voxel column: the first column of each in (z, x) order
    std::unordered_map<long long, size_t> first;
    first.reserve(plan.columns.size());
    for (size_t i = 0; i < plan.columns.size(); ++i) {
        const PavedColumn& c = plan.columns[i];
        const long long k = colKey(VoxFound::voxelUnderMicroCentre(c.x), VoxFound::voxelUnderMicroCentre(c.z));
        const auto it = first.find(k);
        if (it == first.end()) { first.emplace(k, i); continue; }
        const PavedColumn& f = plan.columns[it->second];
        if (c.z < f.z || (c.z == f.z && c.x < f.x)) it->second = i;
    }
    for (auto& c : plan.columns) {
        const PavedColumn& f = plan.columns[first.at(colKey(VoxFound::voxelUnderMicroCentre(c.x), VoxFound::voxelUnderMicroCentre(c.z)))];
        c.surface = f.surface;
        c.cut = f.cut;
    }
}

SweepPlan planStreetSweep(const std::vector<glm::ivec3>& band, const std::vector<glm::ivec4>& footprints,
                          const std::vector<std::pair<glm::ivec3, glm::ivec3>>& objectBoxes) {
    SweepPlan plan;
    plan.cells.reserve(band.size());
    for (const auto& c : band) {
        bool inFoot = false;
        for (const auto& f : footprints)
            if (c.x >= f.x && c.x <= f.x + f.z - 1 && c.z >= f.y && c.z <= f.y + f.w - 1) { inFoot = true; break; }
        if (inFoot) { ++plan.keptForBuildings; continue; }
        bool inObject = false;
        for (const auto& b : objectBoxes)
            if (c.x >= b.first.x && c.x <= b.second.x && c.y >= b.first.y && c.y <= b.second.y &&
                c.z >= b.first.z && c.z <= b.second.z) { inObject = true; break; }
        if (inObject) { ++plan.keptForObjects; continue; }
        plan.cells.push_back(c);
    }
    return plan;
}

}  // namespace Core
}  // namespace Phyxel
