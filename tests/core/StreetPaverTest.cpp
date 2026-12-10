#include <gtest/gtest.h>
#include <vector>
#include <set>

#include <algorithm>
#include <cstdio>
#include <unordered_map>

#include <glm/glm.hpp>

#include "core/StreetPaver.h"
#include "core/voxfound/MicroVoxelRelation.h"
#include "core/TraversalProbe.h"

using namespace Phyxel::Core;

// ============================================================================
// StreetPaver — streets become REAL walkable geometry (#39 slice 2, #24 cut
// closure). L2: the plan COVERS every street column (cut cells included — the
// old ribbon stamper skipped them, leaving unwalkable terrain bulges), grading
// keeps every along-network step <= the agent's step-up, building interiors are
// never paved, spurs meet the street's surface. L3: a TraversalProbe walks the
// paved main street END TO END across a ridge that blocks the unpaved terrain.
// RED baseline: the fill/level-only stub (the old stamper's behavior) fails
// coverage + the end-to-end walk at the ridge's cut columns.
// ============================================================================

namespace {
// Cube-resolution test terrain: flat plain at cube height 16 with a 2-cube ridge crossing the
// street at cube x 10..11 (running along z). Micro top FACE = (h+1)*9.
int cubeHeight(int cx) { return (cx >= 10 && cx <= 11) ? 18 : 16; }
int groundMicro(int mx, int mz) {
    (void)mz;
    const int cx = mx >= 0 ? mx / 9 : -((-mx + 8) / 9);
    return (cubeHeight(cx) + 1) * 9;
}
long long key(int x, int z) { return (static_cast<long long>(x) << 32) ^ (z & 0xffffffffLL); }

// One street: cubes x 0..19, width 5 (z 8..12), settlement origin (0,0).
std::vector<Rect> testStreet() { return {Rect{0, 8, 20, 5}}; }

PavingPlan planIt(const std::vector<DoorAnchor>& doors = {},
                  const std::vector<glm::ivec4>& footprints = {}) {
    return planStreetPaving(testStreet(), {0, 0}, doors, footprints, groundMicro, AgentBox{},
                            "Gravel");
}

std::unordered_map<long long, PavedColumn> indexPlan(const PavingPlan& p) {
    std::unordered_map<long long, PavedColumn> m;
    for (const auto& c : p.columns) m[key(c.x, c.z)] = c;
    return m;
}
}  // namespace

// THE coverage invariant (RED on the fill/level-only stub): every micro column of the street rect
// is in the plan — including the CUT columns on the ridge. A skipped column is an unwalkable
// terrain bulge in the middle of the road.
TEST(StreetPaverTest, PlanCoversEveryStreetColumnIncludingCuts) {
    const auto plan = planIt();
    ASSERT_TRUE(plan.ok);
    const auto m = indexPlan(plan);
    int missing = 0;
    for (int mx = 0; mx < 20 * 9; ++mx)
        for (int mz = 8 * 9; mz < 13 * 9; ++mz)
            if (!m.count(key(mx, mz))) ++missing;
    EXPECT_EQ(missing, 0) << missing << " street columns unpaved (cut cells skipped?)";
    EXPECT_GT(plan.cutCols, 0) << "fixture must actually exercise cut columns (ridge)";
}

// Grading: every adjacent pair of paved columns steps <= the agent step-up (the walkability
// invariant measured on the plan; the centerline is planTerrainPath-graded, the cross-section
// LEVEL, junctions first-writer — so no seam may exceed step-up).
TEST(StreetPaverTest, AdjacentPavedColumnsStayWithinStepUp) {
    const auto plan = planIt();
    ASSERT_TRUE(plan.ok);
    const auto m = indexPlan(plan);
    const AgentBox box;
    int worst = 0;
    for (const auto& c : plan.columns)
        for (const auto& d : {std::pair{1, 0}, std::pair{0, 1}}) {
            auto it = m.find(key(c.x + d.first, c.z + d.second));
            if (it == m.end()) continue;
            worst = std::max(worst, std::abs(it->second.surface - c.surface));
        }
    EXPECT_LE(worst, box.maxStepUpMicro);
}

// V7: a building footprint's INTERIOR is never paved (perimeter/door cells are allowed).
TEST(StreetPaverTest, BuildingInteriorIsNeverPaved) {
    // building at cubes (4..9, 11..16) — overlaps the street's north edge
    const std::vector<glm::ivec4> fp = {{4, 11, 6, 6}};   // (x, z, w, d)
    const auto plan = planIt({}, fp);
    ASSERT_TRUE(plan.ok);
    for (const auto& c : plan.columns) {
        const int cbx = c.x / 9, cbz = c.z / 9;
        EXPECT_FALSE(cbx >= 5 && cbx <= 8 && cbz >= 12 && cbz <= 15)
            << "paved inside a building interior at cube (" << cbx << "," << cbz << ")";
    }
}

// A door spur is planned from the door to the nearest street column and its junction carries the
// STREET's surface (first-writer wins), so spur and street meet at one level.
TEST(StreetPaverTest, DoorSpurReachesTheStreetAtItsSurface) {
    // door 3 cubes south of the street, on flat ground
    DoorAnchor door{5 * 9 + 4, 5 * 9 + 4, (16 + 1) * 9};
    const auto plan = planIt({door});
    ASSERT_TRUE(plan.ok);
    EXPECT_EQ(plan.spursPlanned, 1);
    EXPECT_EQ(plan.spursFailed, 0);
    const auto m = indexPlan(plan);
    EXPECT_TRUE(m.count(key(door.x, door.z))) << "spur must start at the door column";
    // the junction column (clamped door onto the street rect) keeps the street's graded surface
    auto it = m.find(key(door.x, 8 * 9));
    ASSERT_NE(it, m.end());
    // street here is flat plain: surface == terrain top face
    EXPECT_EQ(it->second.surface, (16 + 1) * 9);
}

// L3 (RED on the stub): a TraversalProbe walks the paved street END TO END across the ridge. On
// bare terrain the ridge is an 18-micro wall (> 4-micro step-up); with full paving the cut caps
// ramp over it at <= step-up per cell. Occupancy: paved column = solid up to `surface` (cut
// columns lose their terrain cubes >= surface/9 first); unpaved = terrain.
TEST(StreetPaverTest, ProbeWalksThePavedStreetEndToEnd) {
    const auto plan = planIt();
    ASSERT_TRUE(plan.ok);
    const auto m = indexPlan(plan);
    auto occupied = [&](int x, int y, int z) {
        auto it = m.find(key(x, z));
        if (it != m.end()) return y <= it->second.surface;   // terrain-or-base + paving cap
        return y < groundMicro(x, z);
    };
    const AgentBox box;
    TraversalProbe probe(occupied, box);
    const int zMid = 10 * 9 + 4;                             // street centerline row
    auto feetAt = [&](int mx) {
        auto it = m.find(key(mx, zMid));
        return (it != m.end() ? it->second.surface : groundMicro(mx, zMid) - 1) + 1;
    };
    const glm::ivec3 start{4, feetAt(4), zMid};
    const int gx = 20 * 9 - 5;
    const glm::ivec3 goalLo{gx - 2, feetAt(gx) - 9, zMid - 4}, goalHi{gx + 2, feetAt(gx) + 9, zMid + 4};
    const glm::ivec3 boundLo{0, 16 * 9 - 9, 8 * 9}, boundHi{20 * 9, 20 * 9 + 18, 13 * 9};
    EXPECT_TRUE(probe.reachable(start, goalLo, goalHi, boundLo, boundHi))
        << "the paved main street must be walkable end to end (cut columns owed?)";
}

// A door AT the street edge (urban setback-0 row houses open straight onto the street) is
// trivially CONNECTED — not a failed spur. RED (live find, town tier 2026-07-09: 11/21 flush
// doors reported "too steep" on flat ground — planTerrainPath rejects the zero-length run).
TEST(StreetPaverTest, DoorOnTheStreetEdgeCountsAsConnected) {
    DoorAnchor door{10 * 9 + 4, 10 * 9 + 4, (16 + 1) * 9};   // inside the street band itself
    const auto plan = planIt({door});
    ASSERT_TRUE(plan.ok);
    EXPECT_EQ(plan.spursFailed, 0) << "a flush door must not read as a failed spur";
    EXPECT_EQ(plan.spursPlanned, 1);
}

// Degenerate inputs stay honest.
TEST(StreetPaverTest, EmptyStreetsReturnNotOk) {
    const auto plan = planStreetPaving({}, {0, 0}, {}, {}, groundMicro, AgentBox{}, "Gravel");
    EXPECT_FALSE(plan.ok);
    EXPECT_TRUE(plan.columns.empty());
}

// ── M0 ("site prep reordered"): spur-only paving from a REALIZED door ───────────────
// The street is stamped first (its columns + planned surfaces are the input); a spur planned
// afterwards meets the nearest street column AT ITS SURFACE and never re-emits a street column.
// ── M0 row 2b (m0_l4_engine.txt, town: "2 planned from 5 realized doors, 3 too steep") ──
// A terraced lot: the pad sits 3 cubes (27 micro) above the street. The straight spur's
// grade tube is cap = maxStepUp / halfWidth = 2 micro per micro cell, so the run needs
// >= 14 cells. From the cell OUTSIDE the door (z cube 6 -> 14 micro off the street edge)
// it plans; from the forge's marker one cell nearer (z cube 7 -> 5 micro) it is "too
// steep" - the M0 regression. And a failed spur must say WHY, with its numbers (RED: the
// planner counts it and says nothing).
TEST(StreetPaverTest, DoorSpurFromATerracePadIsReportedWithItsNumbers) {
    auto pad = [](int mx, int mz) {   // pad (cube 19) south of the street, plain (16) elsewhere
        (void)mx;
        const int cz = mz >= 0 ? mz / 9 : -((-mz + 8) / 9);
        return cz <= 7 ? (19 + 1) * 9 : (16 + 1) * 9;
    };
    std::vector<glm::ivec4> stamped;   // the street, already paved level at 153 (z cubes 8..12)
    for (int x = 0; x < 20 * 9; ++x)
        for (int z = 8 * 9; z < 13 * 9; ++z) stamped.push_back({x, 153, z, 153});
    const DoorAnchor outsideDoor{5 * 9 + 4, 6 * 9 + 4, pad(5 * 9 + 4, 6 * 9 + 4)};
    const auto ok = planDoorSpurs({outsideDoor}, {}, stamped, pad, AgentBox{}, "Gravel");
    EXPECT_EQ(ok.spursPlanned, 1);
    EXPECT_EQ(ok.spursFailed, 0);
    EXPECT_FALSE(ok.columns.empty());
    EXPECT_TRUE(ok.spurFailures.empty());
    const DoorAnchor marker{5 * 9 + 4, 7 * 9 + 4, pad(5 * 9 + 4, 7 * 9 + 4)};
    // O39 (g2) (pm_chain557.txt, stated before the run): on the long street a column 61 away now fits the gentle grade,
    // so this arm keeps its meaning on a street STUB (x 40..58) where no column fits and the old cap does not either.
    std::vector<glm::ivec4> stub;
    for (int x = 40; x <= 58; ++x)
        for (int z = 8 * 9; z < 13 * 9; ++z) stub.push_back({x, 153, z, 153});
    const auto bad = planDoorSpurs({marker}, {}, stub, pad, AgentBox{}, "Gravel");
    EXPECT_EQ(bad.spursPlanned, 0);
    EXPECT_EQ(bad.spursFailed, 1);
    ASSERT_EQ(bad.spurFailures.size(), 1u) << "a failed spur is reported, not just counted";
    const std::string& why = bad.spurFailures[0];
    EXPECT_NE(why.find("too steep"), std::string::npos) << why;
    EXPECT_NE(why.find("drop 27"), std::string::npos) << why;   // 180 -> 153
    EXPECT_NE(why.find("6 cells"), std::string::npos) << why;   // micro z 67 -> 72
    EXPECT_NE(why.find("cap 2"), std::string::npos) << why;
}

// ── O39 (g2) (pm_chain557.txt): a spur the ways' grade does not fit at the NEAREST street column ──────────────
// The terrace rig above: the pad 27 micro over a level street, the door 14 columns off its edge. At 4 micro a cell the
// run needs 27 x 9 / 4 = 61 columns. RED (the planner as it stood): the spur is planned at the old cap (2 micro a
// column - 18 a cell, which the residents' graph does not take).
namespace {
struct SpurMeasure {
    int worstAdjacent = 0;     // between 4-adjacent spur columns
    int worstNineApart = 0;    // between spur columns 9 apart on a row or a column (cell centre to cell centre)
    int worstBesideStreet = 0; // a spur column beside a street column
    bool joined = false;       // the door's column floods over 4-adjacent spur columns to a column beside the street
    int insideFootprint = 0;
};
SpurMeasure measureSpur(const PavingPlan& p, const std::vector<glm::ivec4>& street, const DoorAnchor& door,
                        const std::vector<glm::ivec4>& footprints = {}) {
    SpurMeasure m;
    std::unordered_map<long long, int> s, st;
    for (const auto& c : p.columns) s[key(c.x, c.z)] = c.surface;
    for (const auto& c : street) st[key(c.x, c.z)] = c.w;
    const std::pair<int, int> n4[4] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (const auto& c : p.columns) {
        for (const auto& d : n4) {
            auto a = s.find(key(c.x + d.first, c.z + d.second));
            if (a != s.end()) m.worstAdjacent = std::max(m.worstAdjacent, std::abs(a->second - c.surface));
            auto b = s.find(key(c.x + 9 * d.first, c.z + 9 * d.second));
            if (b != s.end()) m.worstNineApart = std::max(m.worstNineApart, std::abs(b->second - c.surface));
            auto w = st.find(key(c.x + d.first, c.z + d.second));
            if (w != st.end()) m.worstBesideStreet = std::max(m.worstBesideStreet, std::abs(w->second - c.surface));
        }
        const int cbx = c.x / 9, cbz = c.z / 9;
        for (const auto& f : footprints)
            if (cbx >= f.x && cbx <= f.x + f.z - 1 && cbz >= f.y && cbz <= f.y + f.w - 1) ++m.insideFootprint;
    }
    std::vector<std::pair<int, int>> stack{{door.x, door.z}};
    std::unordered_map<long long, char> seen;
    seen[key(door.x, door.z)] = 1;
    while (!stack.empty() && !m.joined) {
        const auto [x, z] = stack.back();
        stack.pop_back();
        for (const auto& d : n4) {
            const long long k = key(x + d.first, z + d.second);
            if (st.count(k)) { m.joined = true; break; }
            if (s.count(k) && !seen[k]) { seen[k] = 1; stack.push_back({x + d.first, z + d.second}); }
        }
    }
    return m;
}
}  // namespace

TEST(StreetPaverTest, ADoorSpurTooSteepForTheNearestColumnJoinsAFurtherOne) {
    auto pad = [](int mx, int mz) {
        (void)mx;
        const int cz = mz >= 0 ? mz / 9 : -((-mz + 8) / 9);
        return cz <= 7 ? (19 + 1) * 9 : (16 + 1) * 9;
    };
    std::vector<glm::ivec4> street, stub;
    for (int x = 0; x < 20 * 9; ++x)
        for (int z = 8 * 9; z < 13 * 9; ++z) street.push_back({x, 153, z, 153});
    for (int x = 85; x <= 103; ++x)
        for (int z = 8 * 9; z < 13 * 9; ++z) stub.push_back({x, 153, z, 153});
    const DoorAnchor door{10 * 9 + 4, 6 * 9 + 4, pad(10 * 9 + 4, 6 * 9 + 4)};   // the street lies alongside in both directions
    const AgentBox box;

    const auto far = planDoorSpurs({door}, {}, street, pad, box, "Gravel");
    const auto mf = measureSpur(far, street, door);
    std::printf("[ O39g2 ] long street: planned %d, failed %d, at the old cap %d, by a longer run %d (longest run %d columns), %zu columns; worst step between adjacent spur columns %d, nine apart %d, beside the street %d, joined %d\n",
                far.spursPlanned, far.spursFailed, far.spursAtTheOldCap, far.spursByALongerRun, far.spurLongestRunColumns,
                far.columns.size(), mf.worstAdjacent, mf.worstNineApart, mf.worstBesideStreet, mf.joined ? 1 : 0);
    EXPECT_EQ(far.spursPlanned, 1);
    EXPECT_EQ(far.spursFailed, 0);
    EXPECT_EQ(far.spursAtTheOldCap, 0) << "a ramp of 61 columns along the frontage fits the ways' grade";
    EXPECT_EQ(far.spursByALongerRun, 1);
    EXPECT_LE(mf.worstAdjacent, 1) << "4 micro a cell is at most 1 micro between adjacent columns (the old cap gives 2)";
    EXPECT_LE(mf.worstBesideStreet, box.maxStepUpMicro) << "a spur column beside the street meets it within the step-up";
    EXPECT_TRUE(mf.joined) << "the spur is one piece from the door to the street";

    // control: no street column far enough -> the old cap, counted (the fallback is kept).
    const auto near = planDoorSpurs({door}, {}, stub, pad, box, "Gravel");
    const auto mn = measureSpur(near, stub, door);
    std::printf("[ O39g2 ] street stub: planned %d, failed %d, at the old cap %d, by a longer run %d; worst step between adjacent spur columns %d, nine apart %d, joined %d\n",
                near.spursPlanned, near.spursFailed, near.spursAtTheOldCap, near.spursByALongerRun,
                mn.worstAdjacent, mn.worstNineApart, mn.joined ? 1 : 0);
    EXPECT_EQ(near.spursPlanned, 1);
    EXPECT_EQ(near.spursAtTheOldCap, 1);
    EXPECT_EQ(near.spursByALongerRun, 0);
    EXPECT_EQ(mn.worstAdjacent, 2) << "the control must show the old cap's step, or the measure reads nothing";

    // footprint arm: a building on the run towards -x (the direction tried first) - the spur goes the other way,
    // stays one piece and has no column inside the footprint.
    const std::vector<glm::ivec4> fps = {{6, 5, 3, 3}};   // cubes x 6..8, z 5..7
    const auto round = planDoorSpurs({door}, fps, street, pad, box, "Gravel");
    const auto mr = measureSpur(round, street, door, fps);
    std::printf("[ O39g2 ] a building on the run: planned %d, at the old cap %d, by a longer run %d (longest run %d columns); worst adjacent %d, beside the street %d, joined %d, columns inside the footprint %d\n",
                round.spursPlanned, round.spursAtTheOldCap, round.spursByALongerRun, round.spurLongestRunColumns,
                mr.worstAdjacent, mr.worstBesideStreet, mr.joined ? 1 : 0, mr.insideFootprint);
    EXPECT_EQ(round.spursByALongerRun, 1);
    EXPECT_EQ(mr.insideFootprint, 0);
    int westOfTheDoor = 0, eastOfTheDoor = 0;
    for (const auto& c : round.columns) { if (c.x < door.x - 2) ++westOfTheDoor; if (c.x > door.x + 2) ++eastOfTheDoor; }
    int farWest = 0, farEast = 0;
    for (const auto& c : far.columns) { if (c.x < door.x - 2) ++farWest; if (c.x > door.x + 2) ++farEast; }
    std::printf("[ O39g2 ] spur columns west / east of the door: open %d / %d, with the building %d / %d\n", farWest, farEast, westOfTheDoor, eastOfTheDoor);
    EXPECT_GT(farWest, 0) << "the control: with no building the run goes towards -x";
    EXPECT_EQ(westOfTheDoor, 0) << "the building is on the -x run";
    EXPECT_GT(eastOfTheDoor, 0);
    EXPECT_TRUE(mr.joined) << "a spur that crossed a footprint loses its columns there";
    EXPECT_LE(mr.worstAdjacent, 1);
}

// O39 (g2), the audit's finding 6A (pm_chain557.txt): two doors on one frontage - B lies on the run A's dogleg tries
// first. RED (the planner as audited): B's door column carries A's ramp, not B's threshold.
TEST(StreetPaverTest, ADoglegNeverRunsThroughANeighboursDoor) {
    auto pad = [](int mx, int mz) {
        (void)mx;
        const int cz = mz >= 0 ? mz / 9 : -((-mz + 8) / 9);
        return cz <= 7 ? (19 + 1) * 9 : (16 + 1) * 9;
    };
    std::vector<glm::ivec4> street;
    for (int x = 0; x < 20 * 9; ++x)
        for (int z = 8 * 9; z < 13 * 9; ++z) street.push_back({x, 153, z, 153});
    const DoorAnchor a{10 * 9 + 4, 6 * 9 + 4, 180}, b{7 * 9 + 4, 6 * 9 + 4, 171};
    const AgentBox box;
    const auto plan = planDoorSpurs({a, b}, {}, street, pad, box, "Gravel");
    std::unordered_map<long long, int> s;
    for (const auto& c : plan.columns) s[key(c.x, c.z)] = c.surface;
    const int atA = s.count(key(a.x, a.z)) ? s[key(a.x, a.z)] : -1, atB = s.count(key(b.x, b.z)) ? s[key(b.x, b.z)] : -1;
    int worstAdjacent = 0, worstNearA = 0, worstNearB = 0;
    for (const auto& c : plan.columns) {
        for (const auto& d : {std::pair{1, 0}, std::pair{0, 1}}) {
            auto it = s.find(key(c.x + d.first, c.z + d.second));
            if (it != s.end()) worstAdjacent = std::max(worstAdjacent, std::abs(it->second - c.surface));
        }
        const int r = box.halfWidthMicro + 1;
        if (std::abs(c.x - a.x) <= r && std::abs(c.z - a.z) <= r) worstNearA = std::max(worstNearA, std::abs(c.surface - a.surfaceY));
        if (std::abs(c.x - b.x) <= r && std::abs(c.z - b.z) <= r) worstNearB = std::max(worstNearB, std::abs(c.surface - b.surfaceY));
    }
    std::printf("[ O39g2 ] two doors on one frontage: planned %d, failed %d, at the old cap %d, by a longer run %d; the column at door A %d (threshold %d), at door B %d (threshold %d); worst step between adjacent spur columns %d; worst difference from the threshold beside door A %d, beside door B %d\n",
                plan.spursPlanned, plan.spursFailed, plan.spursAtTheOldCap, plan.spursByALongerRun, atA, a.surfaceY, atB, b.surfaceY,
                worstAdjacent, worstNearA, worstNearB);
    EXPECT_EQ(plan.spursPlanned, 2);
    EXPECT_EQ(plan.spursAtTheOldCap, 0);
    EXPECT_EQ(plan.spursByALongerRun, 2);
    EXPECT_EQ(atA, a.surfaceY);
    EXPECT_EQ(atB, b.surfaceY) << "another door's run was written over this door's threshold";
    EXPECT_LE(worstAdjacent, 1);
    EXPECT_LE(worstNearA, box.maxStepUpMicro);
    EXPECT_LE(worstNearB, box.maxStepUpMicro);
}

TEST(StreetPaverTest, DoorSpursMeetTheStampedStreetAndNeverRepaveIt) {
    const auto street = planIt();   // the ridge street, no spurs
    ASSERT_TRUE(street.ok);
    std::vector<glm::ivec4> stamped;
    for (const auto& c : street.columns) stamped.push_back({c.x, c.surface, c.z, c.surface});
    const auto sidx = indexPlan(street);
    // A door 3 cubes north of the street's north edge (street z 8..12 -> edge micro row 116).
    const DoorAnchor door{5 * 9 + 4, 16 * 9 + 4, groundMicro(5 * 9 + 4, 16 * 9 + 4)};
    const auto spurs = planDoorSpurs({door}, {}, stamped, groundMicro, AgentBox{}, "Gravel");
    ASSERT_TRUE(spurs.ok);
    EXPECT_EQ(spurs.spursPlanned, 1);
    EXPECT_EQ(spurs.spursFailed, 0);
    ASSERT_FALSE(spurs.columns.empty()) << "a door 3 cubes off the street needs a spur";
    for (const auto& c : spurs.columns)
        EXPECT_FALSE(sidx.count(key(c.x, c.z))) << "street column re-emitted at " << c.x << "," << c.z;
    // The spur's last column before the street (z = 117, just north of row 116) meets the
    // street's planned surface at that x.
    bool met = false;
    for (const auto& c : spurs.columns)
        if (c.z == 13 * 9 && sidx.count(key(c.x, 13 * 9 - 1)))
            met = met || (c.surface == sidx.at(key(c.x, 13 * 9 - 1)).surface);
    EXPECT_TRUE(met) << "no spur column meets the street at its surface";
    // A door standing ON the street is trivially connected: no spur columns, still planned.
    const DoorAnchor onStreet{5 * 9 + 4, 10 * 9 + 4, groundMicro(5 * 9 + 4, 10 * 9 + 4)};
    const auto trivial = planDoorSpurs({onStreet}, {}, stamped, groundMicro, AgentBox{}, "Gravel");
    EXPECT_TRUE(trivial.ok);
    EXPECT_EQ(trivial.spursPlanned, 1);
    EXPECT_TRUE(trivial.columns.empty());
    // No street at all -> nothing to meet, not OK, nothing emitted.
    const auto none = planDoorSpurs({door}, {}, {}, groundMicro, AgentBox{}, "Gravel");
    EXPECT_FALSE(none.ok);
}

// ============================================================================
// M5b-1 (the M5b design check of 2026-11-06, red test (g)): the WAY-RIBBON paver - one paver for every map
// way at the tier's width. Rig: one way of width 5 over the ridge terrain above, cells (2,2) -> (12,2) ->
// (20,10): a straight leg across the 2-cube ridge (cut columns) and a DIAGONAL leg. Predictions in
// pm_chain88.txt. RED on the stub (0 columns, ok = false).
// ============================================================================
namespace {
std::vector<WayRibbon> testWay() { return {WayRibbon{{{2, 2}, {12, 2}, {20, 10}}, 5}}; }
// perpendicular distance (cubes) from a cell centre to the way's polyline
float distToWay(float cx, float cz) {
    float best = 1e9f;
    // chain 88: a reference into testWay()'s temporary dangled (0 cells due); the vector is held
    const std::vector<WayRibbon> ways = testWay();
    const auto& w = ways.front().cells;
    for (size_t k = 0; k + 1 < w.size(); ++k) {
        const glm::vec2 a(w[k].x + 0.5f, w[k].y + 0.5f), b(w[k + 1].x + 0.5f, w[k + 1].y + 0.5f), p(cx, cz), ab = b - a;
        const float t = glm::dot(ab, ab) > 0.0f ? std::clamp(glm::dot(p - a, ab) / glm::dot(ab, ab), 0.0f, 1.0f) : 0.0f;
        best = std::min(best, glm::length(p - (a + ab * t)));
    }
    return best;
}
}  // namespace

// L2: every micro column of every cell within half the width of the centre line is in the plan; no
// column lies more than half the width + 1 cube away; adjacent paved columns stay within the step-up.
TEST(StreetPaverTest, WayRibbonCoversTheCentrelineToItsWidth) {
    const PavingPlan plan = planWayPaving(testWay(), groundMicro, AgentBox{}, "Gravel");
    const auto m = indexPlan(plan);
    int cellsDue = 0, cellsMissing = 0, columnsBeyond = 0, stepBreaks = 0;
    for (int cz = 0; cz < 16; ++cz)
        for (int cx = 0; cx < 24; ++cx) {
            const float d = distToWay(cx + 0.5f, cz + 0.5f);
            // inside the ribbon: the capsule's half-width is 2.5 cubes (22.5 micro); a cell whose centre is within
            // 1.5 has every corner column within 2.21 (chain 88's 2.0 left a cell's far corners at 2.71 - outside)
            if (d > 1.5f) continue;
            ++cellsDue;
            bool whole = true;
            for (int i = 0; i < 9 && whole; ++i) for (int j = 0; j < 9; ++j) if (!m.count(key(cx * 9 + i, cz * 9 + j))) { whole = false; break; }
            if (!whole) ++cellsMissing;
        }
    for (const auto& c : plan.columns) {
        if (distToWay((c.x + 0.5f) / 9.0f, (c.z + 0.5f) / 9.0f) > 3.5f) ++columnsBeyond;
        for (const auto& d : {std::pair<int, int>{1, 0}, std::pair<int, int>{0, 1}}) {
            auto it = m.find(key(c.x + d.first, c.z + d.second));
            if (it != m.end() && std::abs(it->second.surface - c.surface) > AgentBox{}.maxStepUpMicro) {
                if (++stepBreaks <= 6) std::printf("[ M5b ]   step break at (%d,%d) %d -> (%d,%d) %d\n", c.x, c.z, c.surface, it->second.x, it->second.z, it->second.surface);
            }
        }
    }
    std::printf("[ M5b ] way ribbon: ok %d, %zu columns; %d cells due, %d not wholly paved; %d columns beyond the width; %d step breaks\n",
                plan.ok ? 1 : 0, plan.columns.size(), cellsDue, cellsMissing, columnsBeyond, stepBreaks);
    EXPECT_TRUE(plan.ok);
    EXPECT_GT(cellsDue, 40) << "the rig measures nothing";
    EXPECT_EQ(cellsMissing, 0) << "a cell inside the ribbon is not wholly paved";
    EXPECT_EQ(columnsBeyond, 0) << "a paved column lies beyond the way's width";
    EXPECT_EQ(stepBreaks, 0) << "adjacent paved columns differ by more than the step-up";
}

// L3: a TraversalProbe walks the ribbon from the first cell to the last, across the ridge's cut and
// round the diagonal leg. CONTROL: the same walk on the bare terrain is blocked by the 18-micro ridge.
TEST(StreetPaverTest, ProbeWalksTheWayRibbonAcrossADiagonal) {
    const PavingPlan plan = planWayPaving(testWay(), groundMicro, AgentBox{}, "Gravel");
    ASSERT_TRUE(plan.ok) << "no plan: the paver is not built";
    const auto m = indexPlan(plan);
    auto occupiedPaved = [&](int x, int y, int z) {
        auto it = m.find(key(x, z));
        if (it != m.end()) return y <= it->second.surface;
        return y < groundMicro(x, z);
    };
    auto occupiedBare = [&](int x, int y, int z) { return y < groundMicro(x, z); };
    const AgentBox box;
    auto feet = [&](int mx, int mz, bool paved) {
        auto it = m.find(key(mx, mz));
        return ((paved && it != m.end()) ? it->second.surface : groundMicro(mx, mz) - 1) + 1;
    };
    const int sx = 2 * 9 + 4, sz = 2 * 9 + 4, gx = 20 * 9 + 4, gz = 10 * 9 + 4;
    const glm::ivec3 boundLo{0, 16 * 9 - 9, 0}, boundHi{24 * 9, 20 * 9 + 18, 16 * 9};
    TraversalProbe paved(occupiedPaved, box);
    const bool walks = paved.reachable({sx, feet(sx, sz, true), sz}, {gx - 2, feet(gx, gz, true) - 9, gz - 2}, {gx + 2, feet(gx, gz, true) + 9, gz + 2}, boundLo, boundHi);
    TraversalProbe bare(occupiedBare, box);
    const bool bareWalks = bare.reachable({sx, feet(sx, sz, false), sz}, {gx - 2, feet(gx, gz, false) - 9, gz - 2}, {gx + 2, feet(gx, gz, false) + 9, gz + 2}, boundLo, boundHi);
    std::printf("[ M5b ] way ribbon walk: paved %s, bare terrain (the control) %s\n", walks ? "WALKABLE" : "BLOCKED", bareWalks ? "walkable" : "blocked");
    EXPECT_TRUE(walks) << "the ribbon is not walkable end to end";
    EXPECT_FALSE(bareWalks) << "the bare terrain walks too: the ridge does not discriminate";
}

// M5b-1 chain 98 (the first village's gate, read as a vertical section): the way graded a cube BELOW the toft left a
// 9-micro face between the second cell outside the door (the street, 892) and the first (the toft's apron, 901); the
// stoop looked at the first cell only - its riser to the threshold (903) was 2, "no step" - and the face stayed. The
// stoop must carry the descent all the way to the ground: every riser <= the step-up, wherever the drop lies.
TEST(StreetPaverTest, DoorstepsStoopTheWholeDescentToTheStreet) {
    const int kStep = 4;
    // the hall house of chain 98: threshold 903; cells outward: 901 (apron), 892, 892, 892, 892, 892 (the street)
    const auto apron = Phyxel::Core::planDoorstepFills(903, {901, 892, 892, 892, 892, 892}, kStep);
    ASSERT_EQ(apron.size(), 6u);
    EXPECT_EQ(apron[0], INT_MIN) << "the apron needs no fill (riser 2 to the threshold)";
    EXPECT_EQ(apron[1], 897) << "the second cell must be raised to within 4 of the apron";
    EXPECT_EQ(apron[2], 893) << "the third to within 4 of the second";
    EXPECT_EQ(apron[3], INT_MIN) << "893 -> 892 is a riser of 1: no fill";
    // the croft of chain 93 (stooped, walkable): threshold 869; cells outward 864, 869 (a bump), 864
    const auto simple = Phyxel::Core::planDoorstepFills(869, {864, 869, 864}, kStep);
    EXPECT_EQ(simple[0], 865);
    EXPECT_EQ(simple[1], INT_MIN);
    // every riser along the stooped approach <= the step-up, on both cases (the invariant, not the numbers)
    for (const auto& c : {std::pair<int, std::vector<int>>{903, {901, 892, 892, 892, 892, 892}}, {869, {864, 869, 864}}}) {
        const auto f = Phyxel::Core::planDoorstepFills(c.first, c.second, kStep);
        int prev = c.first;
        for (size_t k = 0; k < c.second.size(); ++k) {
            const int feet = f[k] != INT_MIN ? f[k] : c.second[k];
            EXPECT_LE(prev - feet, kStep) << "riser from cell " << k << " (" << feet << ") up to " << prev << " exceeds the step-up";
            prev = feet;
        }
    }
}

// M5b-1 chain 101 (DESIGN DECISION, stated in the ledger): a lot fronting a graded way is built at the way's level at
// its door. The relation: the pad cube whose threshold (pad top + 14 micro for the slab builds measured live) lands
// within one step (4 micro) of the way's standing level. Live cases: the croft whose way stood at 878 against a
// threshold of 869 (pad 95) -> pad 96, threshold 878; the hall house whose way was cut to 892 against 903 (pad 98 ->
// 896); a way at 1363 -> pad 150, threshold 1364.
// ── D73 (a) (pm_chain567.txt): a way FORDS a gully on its bed - cut to grade down and up again, no fill ─────────
// A level plain at 153, a gully 27 micro deep and 2 cells wide (cubes x 10..11) across a way of width 3. RED (the
// paver as it stood, and the control arm for ever): the leg dips a little and the gully is FILLED under it.
TEST(StreetPaverTest, AWayFordsAGullyOnItsBedWithNoFill) {
    auto gully = [](int mx, int mz) {
        (void)mz;
        const int cx = mx >= 0 ? mx / 9 : -((-mx + 8) / 9);
        return (cx == 10 || cx == 11) ? (13 + 1) * 9 : (16 + 1) * 9;
    };
    const std::vector<WayRibbon> way = {WayRibbon{{{1, 10}, {20, 10}}, 3}};
    const std::vector<glm::ivec2> ford = {{10, 9}, {10, 10}, {10, 11}, {11, 9}, {11, 10}, {11, 11}};
    const AgentBox box;
    struct M { int inGully = 0, above = 0, worstAbove = 0, worstAdjacent = 0, at60 = 0, at62 = 0; long fill = 0, pinned = 0; };
    const auto measure = [&](const PavingPlan& p) {
        M m;
        std::unordered_map<long long, int> s;
        for (const auto& c : p.columns) s[key(c.x, c.z)] = c.surface;
        for (const auto& c : p.columns) {
            const int cx = c.x / 9;
            if (cx == 10 || cx == 11) {
                ++m.inGully;
                if (c.surface > gully(c.x, c.z)) { ++m.above; m.worstAbove = std::max(m.worstAbove, c.surface - gully(c.x, c.z)); }
            }
            for (const auto& d : {std::pair{1, 0}, std::pair{0, 1}}) {
                auto it = s.find(key(c.x + d.first, c.z + d.second));
                if (it != s.end()) m.worstAdjacent = std::max(m.worstAdjacent, std::abs(it->second - c.surface));
            }
        }
        const int zc = 10 * 9 + 4;
        m.at60 = s.count(key(90 - 60, zc)) ? s[key(90 - 60, zc)] : -1;
        m.at62 = s.count(key(90 - 62, zc)) ? s[key(90 - 62, zc)] : -1;
        m.fill = p.fillCols; m.pinned = p.fordPinnedCols;
        return m;
    };
    const auto forded = planWayPaving(way, gully, box, "Gravel", {}, ford);
    const auto plain = planWayPaving(way, gully, box, "Gravel");
    const M f = measure(forded), c = measure(plain);
    std::printf("[ D73 ] ford arm: %zu columns, %d in the gully, %d of them above its ground (the greatest %d micro), %ld fill columns, %ld pinned; worst step between adjacent columns %d; the centre line 60 columns before the gully %d, 62 before %d\n",
                forded.columns.size(), f.inGully, f.above, f.worstAbove, f.fill, f.pinned, f.worstAdjacent, f.at60, f.at62);
    std::printf("[ D73 ] control (no ford cells): %zu columns, %d in the gully, %d of them above its ground (the greatest %d micro), %ld fill columns; worst step between adjacent columns %d\n",
                plain.columns.size(), c.inGully, c.above, c.worstAbove, c.fill, c.worstAdjacent);
    ASSERT_TRUE(forded.ok);
    EXPECT_GT(f.inGully, 0);
    EXPECT_EQ(f.above, 0) << "a ford is not filled: its paving lies on the bed";
    EXPECT_EQ(f.fill, 0L);
    EXPECT_GT(f.pinned, 0L);
    EXPECT_LE(f.worstAdjacent, 1) << "the approaches are cut at the ways' grade";
    EXPECT_LT(f.at60, 153) << "27 micro at 4 a cell is 61 columns of ramp";
    EXPECT_EQ(f.at62, 153);
    EXPECT_GT(c.above, 0) << "the control: without ford cells the paver fills the gully, or the measure reads nothing";
}

TEST(StreetPaverTest, PadCubeForStreetPutsTheThresholdAtOrAboveTheWay) {
    // chain 105: a way ABOVE the threshold by more than one puts the walker's head into the lintel (the carve is 18,
    // the agent 17) - the threshold stands at or above the way less one, and within a cell of stoop plus a sill (+7)
    const int kAbove = 12, kStep = 4;   // chain 107: threshold = pad * 9 + 12 on the requested-pad builds measured live
    for (int wayFeet : {878, 892, 1363, 870, 855, 1427, 882, 9, 0, -5}) {
        const int pad = Phyxel::Core::padCubeForStreet(wayFeet, kAbove, kStep);
        const int threshold = pad * 9 + kAbove;
        EXPECT_GE(threshold, wayFeet - 1) << "way " << wayFeet << ": the threshold sinks below the way (the lintel case)";
        EXPECT_LE(threshold, wayFeet + 7) << "way " << wayFeet << ": the threshold stands beyond a stoop's reach above the way";
    }
    EXPECT_EQ(Phyxel::Core::padCubeForStreet(883, kAbove, kStep), 97);    // threshold 885, the village's cutting lots
    EXPECT_EQ(Phyxel::Core::padCubeForStreet(892, kAbove, kStep), 98);    // 894, 2 above
    EXPECT_EQ(Phyxel::Core::padCubeForStreet(1363, kAbove, kStep), 150);  // 1362 = the way less one
    EXPECT_EQ(Phyxel::Core::padCubeForStreet(1396, kAbove, kStep), 154);  // 1398, the hall_house @13477
}

// M5b-1 chain 105: the pads moved down to their ways and the SETBACK cells kept their natural height - a 15-micro wall
// in front of the village hall house's door, a 4-micro bump before the butcher's that put the walker's head into the
// lintel. The stoop as levels: the unpaved cells between the door and the first paved cell (the way) take the line
// from the threshold down to the way, a cut where the ground stands above it, a fill where below, never above the
// threshold; the way is never touched except for one sill on its edge when the unpaved cells cannot reach it.
// Rehearsal (the lab town's lot 20, refused by the editor on this stoop): a threshold 11 micro over the way with four
// unpaved cells between. On the 1/8 m world a level can stand one micro higher than stated (VoxFound::microFeetAsBuilt);
// the plan made in stated levels and restated afterwards - what the doorsteps unit and the map's planner did - gives
// 189 -> 186 -> 181: a riser of 5. Restated INSIDE the plan every riser of what stands is within the step.
TEST(StreetPaverTest, DoorstepLevelsAsTheyStandKeepEveryRiserWithinAStep) {
    const int kStep = 4;
    const std::vector<int> ground = {183, 179, 179, 179, 178, 179};
    const std::vector<bool> paved = {false, false, false, false, true, true};
    const auto asBuilt = [](int f) { return Phyxel::Core::VoxFound::microFeetAsBuilt(f); };
    const auto risersOver = [&](const std::vector<int>& levels) {
        int over = 0, prev = 189;
        for (size_t i = 0; i < ground.size(); ++i) {
            const int lv = levels[i] != INT_MIN ? levels[i] : ground[i];
            if (prev - lv > kStep || lv > prev + kStep) ++over;
            prev = lv;
            if (paved[i]) break;
        }
        return over;
    };
    // THE RED, kept as a measurement of the old order: plan, then restate
    std::vector<int> after = Phyxel::Core::planDoorstepLevels(189, ground, paved, kStep);
    for (int& f : after) if (f != INT_MIN) f = asBuilt(f);
    std::printf("[ stoop ] planned then restated: %d %d %d %d (risers over the step: %d)%c", after[0], after[1], after[2], after[3], risersOver(after), 10);
    EXPECT_EQ(after[0], 186); EXPECT_EQ(after[1], 181);
    EXPECT_EQ(risersOver(after), 1) << "the old order no longer shows the 5-micro riser this test is the red of";
    // THE RULE: restated inside the plan
    const std::vector<int> inside = Phyxel::Core::planDoorstepLevels(189, ground, paved, kStep, asBuilt);
    std::printf("[ stoop ] restated inside the plan: %d %d %d %d (risers over the step: %d)%c", inside[0], inside[1], inside[2], inside[3], risersOver(inside), 10);
    EXPECT_EQ(risersOver(inside), 0) << "a riser of the stoop as it stands is over the walker's step-up";
    for (size_t i = 0; i < 4; ++i) if (inside[i] != INT_MIN) EXPECT_EQ(inside[i], asBuilt(inside[i])) << "a level is stated that will not stand";
    // every threshold 170..200 over the same ground: no riser over the step, no level above the one before it
    for (int t = 179; t <= 200; ++t) {
        const std::vector<int> lv = Phyxel::Core::planDoorstepLevels(asBuilt(t), ground, paved, kStep, asBuilt);
        int prev = asBuilt(t), over = 0, up = 0;
        for (size_t i = 0; i < 4; ++i) { const int l = lv[i] != INT_MIN ? lv[i] : ground[i]; if (prev - l > kStep) ++over; if (lv[i] != INT_MIN && l > prev) ++up; prev = l; }
        EXPECT_EQ(over, 0) << "threshold " << asBuilt(t);
        EXPECT_EQ(up, 0) << "threshold " << asBuilt(t);
    }
}

// The 36th audit: the stoop's LEVELS over many ground profiles (a property of planDoorstepLevels with the levels
// restated as they stand; 20,000 profiles drawn by a fixed LCG: threshold 150..230, up to 6 cells, each ground within
// 14 micro of the threshold, the way's first paved cell at any index or none). COUNTED and printed for every profile:
// risers over the step-up between the threshold and the first paved cell, levels above the level before them, and
// stated levels that will not stand. ASSERTED: no level above the one before it, no level that will not stand, and no
// riser over the step BETWEEN UNPAVED CELLS. The riser ONTO the way is counted apart and NOT asserted: by design a
// way more than two steps under the last unpaved level is left as found (chain 109) - the count below is how often.
// WHAT THIS DOES NOT COVER: tread DEPTH. The depth of what stands is made by the doorsteps unit on the voxels (a
// tread the walker must stand on is taken down across its cell; cells within a step of each other are left as they
// stand; the way's cell is never lowered) and has no pure function to test - it is measured only by the gate's walk.
TEST(StreetPaverTest, DoorstepLevelsOverManyGroundProfiles) {
    const int kStep = 4;
    const auto asBuilt = [](int f) { return Phyxel::Core::VoxFound::microFeetAsBuilt(f); };
    unsigned long long s = 0x9E3779B97F4A7C15ull;
    const auto next = [&s](int n) { s = s * 6364136223846793005ull + 1442695040888963407ull; return static_cast<int>((s >> 33) % static_cast<unsigned long long>(n)); };
    int profiles = 0, risersBetween = 0, risersOntoWay = 0, rises = 0, notStanding = 0, withWay = 0;
    for (int it = 0; it < 20000; ++it) {
        const int t = asBuilt(150 + next(81));
        const int n = 1 + next(6);
        const int kw = next(n + 1);   // == n: no paved cell
        std::vector<int> ground; std::vector<bool> paved;
        for (int i = 0; i < n; ++i) { ground.push_back(asBuilt(t - 14 + next(19))); paved.push_back(i >= kw); }
        const std::vector<int> lv = Phyxel::Core::planDoorstepLevels(t, ground, paved, kStep, asBuilt);
        ++profiles; if (kw < n) ++withWay;
        int prev = t;
        for (int i = 0; i < n; ++i) {
            const int l = lv[static_cast<size_t>(i)] != INT_MIN ? lv[static_cast<size_t>(i)] : ground[static_cast<size_t>(i)];
            if (lv[static_cast<size_t>(i)] != INT_MIN && l != asBuilt(l)) ++notStanding;
            if (i < kw) { if (prev - l > kStep) ++risersBetween; if (lv[static_cast<size_t>(i)] != INT_MIN && l > prev) ++rises; }
            else { if (prev - l > kStep || l - prev > kStep) ++risersOntoWay; break; }
            prev = l;
        }
    }
    std::printf("[ stoop ] %d profiles (%d with a way): risers over the step between unpaved cells %d, onto the way %d; levels above the one before %d; levels that will not stand %d%c",
                profiles, withWay, risersBetween, risersOntoWay, rises, notStanding, 10);
    EXPECT_EQ(risersBetween, 0);
    EXPECT_EQ(rises, 0);
    EXPECT_EQ(notStanding, 0);
}

TEST(StreetPaverTest, DoorstepLevelsCutAndFillTheApproachToTheWay) {
    const int kStep = 4;
    // the village hall house (threshold 887 after the pad rule; the setback cell at 900, the way at 883 from the next)
    const auto cutting = Phyxel::Core::planDoorstepLevels(887, {900, 883, 883, 883}, {false, true, true, true}, kStep);
    ASSERT_EQ(cutting.size(), 4u);
    EXPECT_EQ(cutting[0], 883) << "the setback cell must be CUT down to the way's level (riser 4 from the threshold)";
    EXPECT_EQ(cutting[1], INT_MIN) << "the way is never touched";
    // the butcher: threshold 1409, the setback cell 1413 (the lintel case), the way at 1409
    const auto bump = Phyxel::Core::planDoorstepLevels(1409, {1413, 1409, 1409}, {false, true, true}, kStep);
    EXPECT_EQ(bump[0], 1409) << "a cell above the threshold is cut flat (the lintel)";
    EXPECT_EQ(bump[1], INT_MIN);
    // the apron of chain 98 with the way from the second cell: 903 -> 899 on the apron, the way at 892 is 7 below ->
    // one sill on the way's edge (the exception)
    const auto apron = Phyxel::Core::planDoorstepLevels(903, {901, 892, 892}, {false, true, true}, kStep);
    EXPECT_EQ(apron[0], 899);
    EXPECT_EQ(apron[1], 895) << "the way's edge takes one sill when the unpaved cells cannot reach it";
    EXPECT_EQ(apron[2], INT_MIN);
    // chain 109: a way 22 below the door with no unpaved cell between takes NO sill (one step cannot bridge it)
    const auto cliff = Phyxel::Core::planDoorstepLevels(1409, {1387, 1387, 1386}, {true, true, true}, kStep);
    EXPECT_EQ(cliff[0], INT_MIN) << "an 18-micro sill is a wall on the way, not a step";
    // no paved cell in reach: the descent rule (fills as planDoorstepFills) - and a bump above the threshold is cut
    const auto open = Phyxel::Core::planDoorstepLevels(903, {901, 892, 892, 892}, {false, false, false, false}, kStep);
    EXPECT_EQ(open[0], INT_MIN); EXPECT_EQ(open[1], 897); EXPECT_EQ(open[2], 893); EXPECT_EQ(open[3], INT_MIN);
    const auto bumpOpen = Phyxel::Core::planDoorstepLevels(1398, {1404, 1404, 1395}, {false, false, false}, kStep);
    EXPECT_EQ(bumpOpen[0], 1398) << "a cell above the threshold is cut flat even without a way in reach (the lintel)";
    EXPECT_EQ(bumpOpen[1], 1398);
    EXPECT_EQ(bumpOpen[2], INT_MIN) << "1395 is within a step below 1398";
    // the invariant on every case: no target above the threshold, every riser along the resulting line <= the step
    for (const auto& c : {std::tuple<int, std::vector<int>, std::vector<bool>>{887, {900, 883, 883, 883}, {false, true, true, true}},
                          {1409, {1413, 1409, 1409}, {false, true, true}}, {903, {901, 892, 892}, {false, true, true}}}) {
        const auto t = Phyxel::Core::planDoorstepLevels(std::get<0>(c), std::get<1>(c), std::get<2>(c), kStep);
        int prev = std::get<0>(c);
        for (size_t i = 0; i < std::get<1>(c).size(); ++i) {
            const int feet = t[i] != INT_MIN ? t[i] : std::get<1>(c)[i];
            EXPECT_LE(feet, std::get<0>(c)) << "a cell stands above the threshold";
            EXPECT_LE(std::abs(prev - feet), kStep) << "riser at cell " << i << " (" << prev << " -> " << feet << ")";
            prev = feet;
        }
    }
}

// O73 (docs/evidence/worldforge_v2/m3c_chains/pm_chain871.txt): a ONE-CUBE way on a DIAGONAL, cut below the ground beside
// it, must be walkable by a walker that steps cell to cell ALONG THE AXES (the residents' graph: four directions, a cell's
// centre column, at most the step-up per step). The capsule alone paved only corners of the side cells, so the ramp's
// cells met at their corners (the lab hamlet's ford: a house cut off).
TEST(StreetPaverTest, AOneCubeDiagonalWayIsWalkableCellToCellAlongTheAxes) {
    // flat ground at 180 micro, with a pit 27 micro deep round cell (2,2)
    const auto ground = [](int mx, int mz) {
        const float dx = (mx + 0.5f) / 9.0f - 2.5f, dz = (mz + 0.5f) / 9.0f - 2.5f;
        return (dx * dx + dz * dz <= 1.5f * 1.5f) ? 153 : 180;
    };
    WayRibbon w; w.widthCubes = 1; w.cells = {glm::ivec2(2, 2), glm::ivec2(10, 10)};
    const PavingPlan plan = planWayPaving({w}, ground, AgentBox{}, "Gravel");
    ASSERT_TRUE(plan.ok) << "no plan";
    const auto m = indexPlan(plan);
    const auto centre = [&](int cx, int cz, int& level) { auto it = m.find(key(cx * 9 + 4, cz * 9 + 4)); if (it == m.end()) return false; level = it->second.surface; return true; };
    int l0 = 0, l1 = 0;
    ASSERT_TRUE(centre(2, 2, l0)); ASSERT_TRUE(centre(10, 10, l1));
    ASSERT_GE(l1 - l0, 20) << "CONTROL: the way does not climb - the rig measures nothing";
    // the cells beside the diagonal stand at the uncut ground unless the plan paves them: a flood over paved centres
    std::set<std::pair<int, int>> seen{{2, 2}}; std::vector<std::pair<int, int>> stack{{2, 2}};
    const int cap = AgentBox{}.maxStepUpMicro;
    while (!stack.empty()) {
        const auto c = stack.back(); stack.pop_back();
        int lc = 0; centre(c.first, c.second, lc);
        for (const auto& d : {std::pair<int, int>{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) {
            const std::pair<int, int> n{c.first + d.first, c.second + d.second};
            int ln = 0;
            if (!centre(n.first, n.second, ln) || std::abs(ln - lc) > cap) continue;
            if (seen.insert(n).second) stack.push_back(n);
        }
    }
    int pavedCentres = 0; for (int cz = 0; cz < 13; ++cz) for (int cx = 0; cx < 13; ++cx) { int l; if (centre(cx, cz, l)) ++pavedCentres; }
    std::printf("[ O73 ] a one-cube diagonal way out of a pit: levels %d -> %d; cells with a paved centre %d; reached cell to cell along the axes from the first: %zu; the last cell reached: %s\n",
                l0, l1, pavedCentres, seen.size(), seen.count({10, 10}) ? "yes" : "NO");
    EXPECT_TRUE(seen.count({10, 10})) << "the way's last cell cannot be reached from its first by steps along the axes";
}

