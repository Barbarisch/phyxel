#include <gtest/gtest.h>

#include <cstdio>
#include <set>
#include <unordered_set>

#include "core/StructureRealizer.h"
#include "core/StyleProfile.h"
#include "core/BuildingProgram.h"
#include "core/RoomProgram.h"
#include "core/RoomLayout.h"
#include "core/TraversalProbe.h"

using namespace Phyxel::Core;

// thicknessMicro CLAMPS wall thickness to [1,9] micro (max one full cube). The furniture pass reuses
// this converter for its wall-inset, so the clamp is a contract, not an implementation detail: a
// stone_keep exterior_wall of 3.0 m must NOT yield a 27-micro inset (it would push furniture 3 cubes
// off the 1-cube wall the realizer actually built and drop it). Teeth: an un-clamped lround(3.0*9)
// would be 27, so the ==9 assertion is falsifiable.
TEST(StructureRealizerTest, ThicknessMicroClampsToOneCube) {
    EXPECT_EQ(StructureRealizer::thicknessMicro(3.0), 9)   << "keep 3.0 m must clamp to 1 cube (9), not 27";
    EXPECT_EQ(StructureRealizer::thicknessMicro(0.667), 6) << "manor 0.667 m -> 6 micro (unclamped)";
    EXPECT_EQ(StructureRealizer::thicknessMicro(0.333), 3) << "cottage 0.333 m -> 3 micro";
    EXPECT_EQ(StructureRealizer::thicknessMicro(0.222), 2) << "studwork 0.222 m -> 2 micro";
    EXPECT_EQ(StructureRealizer::thicknessMicro(0.0), 1)   << "min 1 micro (never zero)";
}

namespace {
// The first-slice cottage: hall + kitchen tile a 7x9 rectangle, crawlspace, gable,
// a front door and an interior arch.
const char* kCottage = R"({
    "name": "cottage", "style": "timber_cottage", "footprint": [7, 9],
    "substructure": "crawlspace", "roof_style": "gable",
    "stories": [{
        "height": 3,
        "rooms": [
            { "id": "hall",    "rect": [0,0,4,9], "purpose": "living" },
            { "id": "kitchen", "rect": [4,0,3,9], "purpose": "kitchen" }
        ],
        "portals": [
            { "between": ["exterior","hall"], "pos": [0,3], "width": 1, "height": 2, "kind": "door" },
            { "between": ["hall","kitchen"],  "pos": [4,2], "width": 1, "height": 2, "kind": "arch" }
        ]
    }]
})";

StyleProfile timberCottageStyle() {
    StyleProfileRegistry reg;
    reg.loadFromJson(nlohmann::json::parse(R"({
        "timber_cottage": {
            "roof_style": "gable", "foundation": "crawlspace",
            "thickness": { "exterior_wall": 0.333, "interior_wall": 0.222,
                           "foundation_wall": 0.667, "floor": 0.333, "ceiling": 0.222 },
            "materials": { "structure": "Wood", "floor": "Wood", "roof": "Wood", "foundation": "Stone" },
            "roof": { "pitch": 0.8 }
        }
    })"));
    return *reg.get("timber_cottage");
}

StructureRealizer::ShellResult build() {
    return StructureRealizer::realizeShell(BuildingProgram::fromJson(nlohmann::json::parse(kCottage)),
                                           timberCottageStyle());
}

// Emergence-clearance probe: the most open headroom above any standable foothold at `floorMicro`
// inside a stairwell well (micro x in [xLo,xHi), z in [zLo,zHi)). A character can emerge onto that
// floor only if some foothold there has >= character-height of air above it. Returns best clearance
// found (in micro). A solid-column well returns ~0; a thin-tread well with real headroom returns
// the full inter-floor gap.
int wellEmergenceClearance(const MicroCanvas& c, int xLo, int xHi, int zLo, int zHi,
                           int floorMicro, int charH) {
    int best = 0;
    for (int mx = xLo; mx < xHi; ++mx)
        for (int mz = zLo; mz < zHi; ++mz)
            for (int fy = floorMicro - 2; fy <= floorMicro; ++fy) {
                if (!c.occupiedMicro(mx, fy, mz)) continue;   // need a foothold
                int clear = 0;
                for (int k = 1; k <= charH; ++k) {
                    if (c.occupiedMicro(mx, fy + k, mz)) break;
                    ++clear;
                }
                best = std::max(best, clear);
            }
    return best;
}
} // namespace

TEST(StructureRealizerTest, RealizesAndIsNotEmpty) {
    auto r = build();
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_FALSE(r.canvas.empty());
}

// THE headline: walls are SUBCUBE-thin, never 1 m full-cube Minecraft walls. A
// perimeter cell's interior core is hollow (open room), with only a thin edge band
// of wall. Full cubes are allowed ONLY as invisible solid roof mass, and stay a
// small minority — never the walls.
TEST(StructureRealizerTest, WallsAreThinNotFullCube) {
    auto r = build();
    int wallMid = r.floorTopMicro + 9;     // ~1 cube up the wall

    // The core of a perimeter wall cell (cell (0,7), west edge) is OPEN, not solid:
    EXPECT_FALSE(r.canvas.occupiedMicro(0 * 9 + 4, wallMid, 7 * 9 + 4))
        << "perimeter cell interior is solid — that's a full-thickness (1 m) wall";
    // ...while its outer edge band IS the wall:
    EXPECT_TRUE(r.canvas.occupiedMicro(0 * 9 + 0, wallMid, 7 * 9 + 4));

    auto rep = r.canvas.report();
    EXPECT_GT(rep.subcubes, 0);
    // Whatever full cubes exist are solid roof mass only — a small minority of subcubes.
    EXPECT_LT(rep.cubes * 5, rep.subcubes) << rep.summary();
}

// The plan is the queryable ANATOMY of the building: featureAt answers "what
// structural feature is this cell" (wall/floor/ceiling/foundation/roof) so
// consumers never have to sniff voxel materials. Regression teeth: interior
// wall entries used to be degenerate {0,0,0,0}, floors were story-0 only, and
// the ceiling slab was never recorded — all three made featureAt impossible.
TEST(StructureRealizerTest, PlanFeatureClassifierMatchesAnatomy) {
    auto r = build();
    ASSERT_TRUE(r.ok) << r.error;
    const AssemblyPlan& plan = r.plan;

    EXPECT_EQ(plan.featureAt({0, 2, 4}), "wall")        << "west perimeter wall cell";
    EXPECT_EQ(plan.featureAt({4, 2, 4}), "wall")        << "hall/kitchen partition plane";
    EXPECT_EQ(plan.featureAt({2, 2, 4}), "")            << "open hall air is no feature";
    EXPECT_EQ(plan.featureAt({2, 1, 4}), "floor")       << "ground-floor slab";
    EXPECT_EQ(plan.featureAt({2, 4, 4}), "ceiling")     << "top-story ceiling slab";
    EXPECT_EQ(plan.featureAt({0, 0, 4}), "foundation")  << "crawlspace ring";

    bool realInterior = false;
    for (const auto& w : plan.walls)
        if (w.type == "interior" && (w.x0 != w.x1 || w.z0 != w.z1)) realInterior = true;
    EXPECT_TRUE(realInterior) << "interior wall entries are degenerate again";

    int floorsN = 0, ceilingsN = 0;
    for (const auto& f : plan.floors) (f.role == "ceiling" ? ceilingsN : floorsN)++;
    EXPECT_GE(floorsN, 1);
    EXPECT_EQ(ceilingsN, 1) << "the pass-4 ceiling slab must be recorded in the plan";
}

TEST(StructureRealizerTest, FloorIsContinuousOverFootprint) {
    auto r = build();
    // The walkable floor surface is just below floorTopMicro; sample the cube row's floor band.
    int floorBand = r.crawlHeightCubes * 9;     // bottom of the finish-floor slab
    auto floored = [&](int cx, int cz) {
        // some micro cell of this cell at the floor band is solid
        for (int mx = 0; mx < 9; ++mx)
            for (int mz = 0; mz < 9; ++mz)
                if (r.canvas.occupiedMicro(cx * 9 + mx, floorBand, cz * 9 + mz)) return true;
        return false;
    };
    for (int x = 0; x < 7; ++x)
        for (int z = 0; z < 9; ++z)
            EXPECT_TRUE(floored(x, z)) << "no floor under cell (" << x << "," << z << ")";
}

TEST(StructureRealizerTest, FrontDoorIsCarvedThroughTheWall) {
    auto r = build();
    // Door at pos (0,3): west wall, cell (0,3), opening from floor up. The wall band on the
    // -x edge (micro x 0..2) should be AIR across the opening height.
    // finish_forge P1: the opening now carries 1-micro jambs at its z edges, so assert the
    // CLEAR SPAN between them is air through the wall band (the original intent — a hole
    // exists through the wall). FinishForgeTest pins the frame + walk-through invariants.
    int oy = r.floorTopMicro + 4;     // mid-door height
    bool anySolid = false;
    for (int mx = 0; mx < 3; ++mx)
        for (int mz = 1; mz < 8; ++mz)                        // clear span: skip the jamb micros
            if (r.canvas.occupiedMicro(0 * 9 + mx, oy, 3 * 9 + mz)) anySolid = true;
    EXPECT_FALSE(anySolid) << "the front-door clear span was not carved through the wall";
}

TEST(StructureRealizerTest, ExteriorWallExistsWhereThereIsNoDoor) {
    auto r = build();
    // The west wall away from the door (cell (0,7)) must be solid on its -x edge.
    int oy = r.floorTopMicro + 4;
    bool solid = false;
    for (int mx = 0; mx < 3; ++mx)
        for (int mz = 0; mz < 9; ++mz)
            if (r.canvas.occupiedMicro(0 * 9 + mx, oy, 7 * 9 + mz)) solid = true;
    EXPECT_TRUE(solid) << "expected a solid west wall away from the door";
}

TEST(StructureRealizerTest, CeilingAndRoofExistAboveTheRooms) {
    auto r = build();
    glm::ivec3 lo, hi;
    ASSERT_TRUE(r.canvas.microBounds(lo, hi));
    // Roof rises above the wall tops -> the build is taller than just floor+walls.
    int wallTop = r.floorTopMicro + 3 * 9;
    EXPECT_GT(hi.y, wallTop) << "ceiling/roof should rise above the wall tops";
    // Plan captured the anatomy.
    EXPECT_FALSE(r.plan.walls.empty());
    EXPECT_FALSE(r.plan.floors.empty());
    EXPECT_FALSE(r.plan.openings.empty());
    EXPECT_FALSE(r.plan.roof.empty());
}

// stack_stories (#36): realizeShell must build EVERY story, stacked — not just
// stories[0]. A 2-story cottage has real exterior walls in the upper story's band
// (where the old single-story code had only roof), and is ~a story taller.
TEST(StructureRealizerTest, StacksMultipleStories) {
    const char* kTwoStory = R"({
        "name": "cottage2", "style": "timber_cottage", "footprint": [7, 9],
        "substructure": "crawlspace", "roof_style": "gable",
        "stories": [
            { "height": 3,
              "rooms": [ {"id":"hall","rect":[0,0,4,9],"purpose":"living"},
                         {"id":"kitchen","rect":[4,0,3,9],"purpose":"kitchen"} ],
              "portals": [ {"between":["exterior","hall"],"pos":[0,3],"width":1,"height":2,"kind":"door"} ] },
            { "height": 3,
              "rooms": [ {"id":"solar","rect":[0,0,7,9],"purpose":"solar"} ],
              "portals": [ {"between":["exterior","solar"],"pos":[0,3],"width":1,"height":1,"kind":"window"} ] }
        ]
    })";
    auto two = StructureRealizer::realizeShell(
        BuildingProgram::fromJson(nlohmann::json::parse(kTwoStory)), timberCottageStyle());
    ASSERT_TRUE(two.ok) << two.error;

    // Ground wall-top = floorTop + a 3-cube wall. The SECOND story's walls live above
    // that (floor + into its wall band); cell (0,7) is solid wall in BOTH stories (no
    // opening there). The old single-story code left nothing solid this high at the edge.
    const int groundWallTop = two.floorTopMicro + 3 * 9;
    const int upperWallMid  = groundWallTop + 3 + 13;     // 2nd-story floor + into its wall
    bool upperWall = false;
    for (int mz = 0; mz < 9; ++mz)
        if (two.canvas.occupiedMicro(0 * 9 + 0, upperWallMid, 7 * 9 + mz)) upperWall = true;
    EXPECT_TRUE(upperWall) << "second-story exterior wall was not built (multi-story loop missing)";

    // ...and the 2-story build is ~a story taller than the 1-story cottage.
    auto one = build();
    glm::ivec3 lo1, hi1, lo2, hi2;
    ASSERT_TRUE(one.canvas.microBounds(lo1, hi1));
    ASSERT_TRUE(two.canvas.microBounds(lo2, hi2));
    EXPECT_GT(hi2.y, hi1.y + 20) << "2-story build should be ~a story taller than 1-story";
}

// place_stairs (#12): a ProgStair must (1) cut a stairwell hole through the upper
// story's floor slab and (2) build a flight of steps climbing into it. Previously
// ProgStair was parsed but never realized, sealing the upper floor off.
TEST(StructureRealizerTest, StairsCutUpperFloorAndBuildFlight) {
    const char* kStairHouse = R"({
        "name": "stairhouse", "style": "timber_cottage", "footprint": [7, 9],
        "substructure": "crawlspace", "roof_style": "gable",
        "stories": [
            { "height": 3,
              "rooms": [ {"id":"hall","rect":[0,0,7,9],"purpose":"living"} ],
              "portals": [ {"between":["exterior","hall"],"pos":[0,3],"width":1,"height":2,"kind":"door"} ],
              "stairs": [ {"from_story":0, "to_story":1, "rect":[1,2,2,5], "kind":"straight"} ] },
            { "height": 3, "rooms": [ {"id":"upper","rect":[0,0,7,9],"purpose":"solar"} ], "portals": [] }
        ]
    })";
    auto r = StructureRealizer::realizeShell(
        BuildingProgram::fromJson(nlohmann::json::parse(kStairHouse)), timberCottageStyle());
    ASSERT_TRUE(r.ok) << r.error;

    // crawl 1 + floor 3 -> story-0 walkable 12, +3-cube wall -> story-1 floor slab ~[39,42).
    const int slabY = 40;
    const int bot0  = 12;   // story-0 walkable (the flight base)
    // (1) the upper floor is intact AWAY from the stairwell well -> solid.
    EXPECT_TRUE(r.canvas.occupiedMicro(5 * 9 + 4, slabY, 7 * 9 + 4))
        << "upper floor missing away from the stairwell";
    // (2) the well contains climbable tread SURFACES (a foothold with air above) between floors —
    //     i.e. a flight is actually built, not just a hole cut.
    const int floor1 = 42;
    bool stepSurface = false;
    for (int mx = 9; mx < 27 && !stepSurface; ++mx)
        for (int mz = 18; mz < 72 && !stepSurface; ++mz)
            for (int my = bot0 + 1; my < floor1; ++my)
                if (r.canvas.occupiedMicro(mx, my, mz) && !r.canvas.occupiedMicro(mx, my + 1, mz)) {
                    stepSurface = true; break;
                }
    EXPECT_TRUE(stepSurface) << "no climbable tread surface built in the stairwell";
}

// STRESS TEST: a 10-story tower with a stair on EVERY floor up to the next. The simple
// 2-story proof can't catch scale bugs (floor-index off-by-one, misaligned holes on a
// high floor, overlapping steps). Here EVERY intermediate floor must be holed and EVERY
// story must have a flight — i.e. all 10 floors are connected by stairs.
TEST(StructureRealizerTest, TenStoryTowerStairsConnectEveryFloor) {
    nlohmann::json j;
    j["name"] = "tower10";
    j["style"] = "timber_cottage";
    j["footprint"] = nlohmann::json::array({7, 9});
    j["substructure"] = "crawlspace";
    j["roof_style"] = "gable";
    j["stories"] = nlohmann::json::array();
    for (int s = 0; s < 10; ++s) {
        nlohmann::json room;
        room["id"] = "r"; room["rect"] = nlohmann::json::array({0, 0, 7, 9}); room["purpose"] = "living";
        nlohmann::json story;
        story["height"] = 3;
        story["rooms"]   = nlohmann::json::array({room});
        story["portals"] = nlohmann::json::array();
        story["stairs"]  = nlohmann::json::array();
        if (s < 9) {
            nlohmann::json stair;
            stair["from_story"] = s; stair["to_story"] = s + 1;
            stair["rect"] = nlohmann::json::array({1, 2, 2, 6}); stair["form"] = "switchback";
            story["stairs"].push_back(stair);
        }
        j["stories"].push_back(story);
    }
    auto r = StructureRealizer::realizeShell(BuildingProgram::fromJson(j), timberCottageStyle());
    ASSERT_TRUE(r.ok) << r.error;

    // story s walkable micro = 12 + 30*s. Switchback default: lane A = lower half-flight,
    // lane B = upper half-flight, joined by a mid-landing whose 180 turn keeps consecutive
    // floors from stacking into a solid headroom-less shaft (the KI-4 fix).
    for (int s = 1; s <= 9; ++s) {
        const int slabY = 11 + 30 * s;                 // inside story s's floor slab
        EXPECT_TRUE(r.canvas.occupiedMicro(5 * 9 + 4, slabY, 8 * 9 + 4))
            << "floor " << s << " missing away from the stairwell";
    }
    // EVERY intermediate floor's emergence must have character-height headroom — the real
    // "all floors reachable" invariant, and exactly what the solid-column bug violated at scale.
    // (Floors 1..8 have a flight both below and above; floor 9 is the top, floor 0 the bottom.)
    for (int s = 1; s <= 8; ++s) {
        const int floorMicro = 12 + 30 * s;
        const int clr = wellEmergenceClearance(r.canvas, 9, 27, 18, 72, floorMicro, 16);
        EXPECT_GE(clr, 16) << "floor " << s << " emergence blocked (clearance " << clr
                           << " micro) — stairwell is a solid column at scale";
    }
    glm::ivec3 lo, hi;
    ASSERT_TRUE(r.canvas.microBounds(lo, hi));
    EXPECT_GT(hi.y, 12 + 30 * 9) << "tower is not 10 stories tall";
}

// KI-4 CLEARANCE (the real walkability invariant — written RED-first; must FAIL on the current
// solid-pillar switchback). To climb past an INTERMEDIATE floor a character must be able to EMERGE
// off the lower flight onto that floor: somewhere in the stairwell there must be a standable surface
// at that floor's walkable level with >= character height of open air above it. The bug only appears
// with a flight STACKED above (3+ stories) — planStair fills every tread as a solid pillar from y=0,
// so the upper flight sits directly on the lower emergence -> zero clearance at the intermediate
// floor. (A 2-story building has no stack and is NOT a valid test of this.) Scans the WHOLE well.
TEST(StructureRealizerTest, SwitchbackEmergenceHasHeadroom) {
    nlohmann::json j;
    j["name"] = "sbtower"; j["style"] = "timber_cottage";
    j["footprint"] = nlohmann::json::array({7, 9});
    j["substructure"] = "crawlspace"; j["roof_style"] = "gable";
    j["stories"] = nlohmann::json::array();
    for (int s = 0; s < 3; ++s) {                 // 3 stories => floor 1 has a flight above AND below
        nlohmann::json room;
        room["id"] = "r"; room["rect"] = nlohmann::json::array({0,0,7,9}); room["purpose"] = "living";
        nlohmann::json story;
        story["height"] = 3; story["rooms"] = nlohmann::json::array({room});
        story["portals"] = nlohmann::json::array();
        story["stairs"] = nlohmann::json::array();
        if (s < 2) {
            nlohmann::json st;
            st["from_story"] = s; st["to_story"] = s + 1;
            st["rect"] = nlohmann::json::array({1,2,2,6}); st["form"] = "switchback";
            story["stairs"].push_back(st);
        }
        j["stories"].push_back(story);
    }
    auto r = StructureRealizer::realizeShell(BuildingProgram::fromJson(j), timberCottageStyle());
    ASSERT_TRUE(r.ok) << r.error;

    const int floor1 = 42;   // INTERMEDIATE walkable micro (12 + 30) — flight 0->1 below, 1->2 above
    const int charH  = 16;   // ~1.75 m character height in micro cells
    // well rect [1,2,2,6] -> micro x in [9,27), z in [18,72)
    const int clr = wellEmergenceClearance(r.canvas, 9, 27, 18, 72, floor1, charH);
    EXPECT_GE(clr, charH)
        << "no headroom at intermediate floor 1 — the stairwell is a solid column (KI-4); best "
           "clearance above any floor-1 foothold in the well = " << clr << " micro, need " << charH
        << ". A character cannot emerge off the lower flight.";
}

// KI-4 TRAVERSAL: the real "can a character climb it" proof — a character-sized box (TraversalProbe)
// must be able to walk from floor 0 up the switchback to the top floor, with collision + step-up +
// head-room, no hand-picked path (BFS finds the route or proves there isn't one).
TEST(StructureRealizerTest, AgentCanClimbSwitchbackToTopFloor) {
    nlohmann::json j;
    j["name"] = "climbtower"; j["style"] = "timber_cottage";
    j["footprint"] = nlohmann::json::array({7, 9});
    j["substructure"] = "crawlspace"; j["roof_style"] = "gable";
    j["stories"] = nlohmann::json::array();
    for (int s = 0; s < 3; ++s) {
        nlohmann::json room;
        room["id"] = "r"; room["rect"] = nlohmann::json::array({0,0,7,9}); room["purpose"] = "living";
        nlohmann::json story;
        story["height"] = 3; story["rooms"] = nlohmann::json::array({room});
        story["portals"] = nlohmann::json::array(); story["stairs"] = nlohmann::json::array();
        if (s < 2) {
            nlohmann::json st;
            st["from_story"] = s; st["to_story"] = s + 1;
            st["rect"] = nlohmann::json::array({1,2,2,6}); st["form"] = "switchback";
            story["stairs"].push_back(st);
        }
        j["stories"].push_back(story);
    }
    auto r = StructureRealizer::realizeShell(BuildingProgram::fromJson(j), timberCottageStyle());
    ASSERT_TRUE(r.ok) << r.error;

    TraversalProbe probe([&](int x, int y, int z) { return r.canvas.occupiedMicro(x, y, z); },
                         AgentBox{2, 16, 4});   // ~0.5 m wide, ~1.75 m tall, 0.44 m step-up
    // start: floor-0 walkable (12 micro), lane-A column, just south of the well; goal: standing at
    // the top floor (72 micro) anywhere around the well; bounds: the stairwell + a margin.
    const bool reached = probe.reachable(
        glm::ivec3(13, 12, 14), glm::ivec3(5, 71, 10), glm::ivec3(30, 74, 75),
        glm::ivec3(5, 8, 10), glm::ivec3(30, 80, 75));
    EXPECT_TRUE(reached) << "character-box could not climb the switchback to the top floor";

    // NEGATIVE CONTROL (proves the test has teeth): fill the well solid above floor 1 — the old
    // solid-column bug. The box can climb to floor 1 but has no head-room to emerge -> the SAME
    // start/goal must now be UNREACHABLE. If this were still reachable, the test above is hollow.
    TraversalProbe blocked(
        [&](int x, int y, int z) {
            if (x >= 9 && x < 27 && z >= 18 && z < 72 && y >= 44 && y < 70) return true;  // filled
            return r.canvas.occupiedMicro(x, y, z);
        },
        AgentBox{2, 16, 4});
    const bool reachedBlocked = blocked.reachable(
        glm::ivec3(13, 12, 14), glm::ivec3(5, 71, 10), glm::ivec3(30, 74, 75),
        glm::ivec3(5, 8, 10), glm::ivec3(30, 80, 75));
    EXPECT_FALSE(reachedBlocked) << "agent reached the top through a solid-filled well — test is hollow";
}

namespace {
StyleProfile cottageStyleWithPitchDeg(double deg) {
    StyleProfileRegistry reg;
    std::string js = std::string(R"json({ "timber_cottage": {
        "roof_style": "gable", "foundation": "crawlspace",
        "thickness": { "exterior_wall": 0.222, "interior_wall": 0.111,
                       "foundation_wall": 0.444, "floor": 0.333, "ceiling": 0.111 },
        "materials": { "structure": "Wood", "floor": "Wood", "roof": "Wood", "foundation": "Stone" },
        "roof": { "pitch_deg": )json") + std::to_string(deg) + R"json( } } })json";
    reg.loadFromJson(nlohmann::json::parse(js));
    return *reg.get("timber_cottage");
}
} // namespace

// The realizer must honor the GROUNDED roof pitch: a thatch-steep 55deg roof rises
// higher than a shallow 30deg roof on the same footprint.
TEST(StructureRealizerTest, HonorsRoofPitchDegree) {
    auto program = BuildingProgram::fromJson(nlohmann::json::parse(kCottage));
    auto steep = StructureRealizer::realizeShell(program, cottageStyleWithPitchDeg(55.0));
    auto shallow = StructureRealizer::realizeShell(program, cottageStyleWithPitchDeg(30.0));
    ASSERT_TRUE(steep.ok);
    ASSERT_TRUE(shallow.ok);
    glm::ivec3 lo1, hi1, lo2, hi2;
    ASSERT_TRUE(steep.canvas.microBounds(lo1, hi1));
    ASSERT_TRUE(shallow.canvas.microBounds(lo2, hi2));
    EXPECT_GT(hi1.y, hi2.y) << "steeper grounded pitch should produce a taller roof";
}

TEST(StructureRealizerTest, ToStructureResultOffsetsAndPreservesCount) {
    auto r = build();
    glm::ivec3 origin(100, 16, -50);
    auto sr = StructureRealizer::toStructureResult(r, origin);

    // One placement per exported voxel, levels mapped, positions world-offset.
    EXPECT_EQ(sr.voxels.size(), r.canvas.exportVoxels().size());
    ASSERT_FALSE(sr.voxels.empty());
    glm::ivec3 lo(INT_MAX), hi(INT_MIN);
    for (const auto& v : sr.voxels) { lo = glm::min(lo, v.position); hi = glm::max(hi, v.position); }
    EXPECT_GE(lo.x, origin.x);
    EXPECT_GE(lo.y, origin.y);     // canvas y=0 maps to origin.y (foundation bottom)
    EXPECT_GE(lo.z, origin.z);
    // levels actually used (it's a multi-resolution structure, not all cubes)
    bool sawSub = false;
    for (const auto& v : sr.voxels) if (v.level == VoxelLevel::Subcube) sawSub = true;
    EXPECT_TRUE(sawSub);
}

// Does the realizer emit any two voxels claiming the same space? Expand every
// placement to its micro cells and check for a double-claim. If this passes, any
// live placement "failures" are collisions with the PRE-EXISTING world (terrain /
// other structures), not a generator overlap bug — which is the P2 (seating) fix.
TEST(StructureRealizerTest, NoInternalVoxelOverlap) {
    auto r = build();
    auto sr = StructureRealizer::toStructureResult(r, glm::ivec3(0, 0, 0));

    std::unordered_set<long long> claimed;
    auto key = [](int x, int y, int z) {
        return (static_cast<long long>(x + (1 << 20)) ) |
               (static_cast<long long>(y + (1 << 20)) << 21) |
               (static_cast<long long>(z + (1 << 20)) << 42);
    };
    int collisions = 0;
    auto claim = [&](int mx, int my, int mz) {
        if (!claimed.insert(key(mx, my, mz)).second) ++collisions;
    };
    for (const auto& v : sr.voxels) {
        int bx = v.position.x * 9, by = v.position.y * 9, bz = v.position.z * 9;
        if (v.level == VoxelLevel::Cube) {
            for (int i = 0; i < 9; ++i) for (int j = 0; j < 9; ++j) for (int k = 0; k < 9; ++k)
                claim(bx + i, by + j, bz + k);
        } else if (v.level == VoxelLevel::Subcube) {
            int sx = v.subcubePos.x * 3, sy = v.subcubePos.y * 3, sz = v.subcubePos.z * 3;
            for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) for (int k = 0; k < 3; ++k)
                claim(bx + sx + i, by + sy + j, bz + sz + k);
        } else {
            claim(bx + v.subcubePos.x * 3 + v.microcubePos.x,
                  by + v.subcubePos.y * 3 + v.microcubePos.y,
                  bz + v.subcubePos.z * 3 + v.microcubePos.z);
        }
    }
    EXPECT_EQ(collisions, 0) << collisions << " micro cells double-claimed by the realizer";
}

TEST(StructureRealizerTest, VoxelCountIsReasonable) {
    auto r = build();
    auto rep = r.canvas.report();
    // A small cottage shell should be well under the asset/structure budget and
    // dramatically cheaper than a naive all-micro encoding.
    EXPECT_LT(rep.total(), 20000) << rep.summary();
    EXPECT_LT(rep.total(), rep.microCells() / 4);
}

// M5b-1a (2026-11-13): thresholdAbovePadMicro is the settlement seat's (and the map's) statement of where the ground
// floor will stand above the pad. It must be what realizeShell BUILDS: the shell's floorTopMicro is measured from the
// building's origin, which stands one cube (9 micro) above the pad. Every shipped style x {slab, crawlspace}; a style
// file that fails to load is a failure, not a skip. A PIN of the function against the realizer (written with the
// function - the red for the behaviour is SettlementMapLiveSiteTest.EverySeatUsesItsStylesOwnThresholdOffset).
TEST(StructureRealizerTest, ThresholdAbovePadIsWhatRealizeBuilds) {
    StyleProfileRegistry reg;
    ASSERT_TRUE(reg.loadFromFile("resources/structure_styles.json")) << "the shipped styles did not load (run from the repo root)";
    ASSERT_GE(reg.size(), 3u);
    std::set<int> seen;
    for (const auto& name : reg.styles()) {
        for (const char* sub : {"slab", "crawlspace"}) {
            auto j = nlohmann::json::parse(kCottage);
            j["style"] = name; j["substructure"] = sub;
            const auto r = StructureRealizer::realizeShell(BuildingProgram::fromJson(j), *reg.get(name));
            ASSERT_TRUE(r.ok) << name << " / " << sub << ": " << r.error;
            const int predicted = StructureRealizer::thresholdAbovePadMicro(*reg.get(name), sub);
            std::printf("[ threshold ] %s / %s: floor top %d above the origin -> %d above the pad; the function %d\n", name.c_str(), sub,
                        r.floorTopMicro, r.floorTopMicro + 9, predicted);
            EXPECT_EQ(predicted, r.floorTopMicro + 9) << name << " / " << sub;
            seen.insert(predicted);
        }
    }
    EXPECT_GE(seen.size(), 3u) << "the shipped styles and substructures gave fewer than three distinct thresholds - the pin does not vary";
}

// Rehearsal merge (the first village: lots 0, 5, 7 stood 1 ninth under the map's threshold). The seat's and the map's
// offset for a shell realized on the FOUNDATION grid (the canvas sink's 1/8 m shell) must be what THAT shell builds,
// stated as the micro level its readers find: the lowest 1/9 m cell whose centre is at or above the floor's top (the
// rule the sink reports "floor_top_micro" by; computed here by its definition, not by the function under test).
// Every shipped style x {slab, crawlspace}. RED before the grid overload existed: stone_keep's 0.5 floor is 4 eighths
// -> 13, where the legacy function says 14 (5 ninths).
TEST(StructureRealizerTest, ThresholdAbovePadOnTheFoundationGridIsWhatThatShellBuilds) {
    StyleProfileRegistry reg;
    ASSERT_TRUE(reg.loadFromFile("resources/structure_styles.json")) << "the shipped styles did not load (run from the repo root)";
    const StructureGrid g = StructureGrid::foundation();
    int differsFromLegacy = 0;
    for (const auto& name : reg.styles()) {
        for (const char* sub : {"slab", "crawlspace"}) {
            auto j = nlohmann::json::parse(kCottage);
            j["style"] = name; j["substructure"] = sub;
            const auto r = StructureRealizer::realizeShell(BuildingProgram::fromJson(j), *reg.get(name), g);
            ASSERT_TRUE(r.ok) << name << " / " << sub << ": " << r.error;
            const int cells = r.floorTopMicro + g.cubes(1);   // the shell's floor top over the pad cube's base, grid cells
            int ninth = 0;   // the lowest ninth n with (n + 1/2) / 9 >= cells / perM
            while ((2 * ninth + 1) * g.perM < 2 * StructureGrid::legacy().perM * cells) ++ninth;
            const int predicted = StructureRealizer::thresholdAbovePadMicro(*reg.get(name), sub, g);
            const int legacy = StructureRealizer::thresholdAbovePadMicro(*reg.get(name), sub);
            std::printf("[ threshold ] %s / %s on the foundation grid: floor top %d cells above the pad's base -> %d ninths; the function %d (legacy grid %d)\n",
                        name.c_str(), sub, cells, ninth, predicted, legacy);
            EXPECT_EQ(predicted, ninth) << name << " / " << sub;
            EXPECT_EQ(StructureRealizer::thresholdAbovePadMicro(*reg.get(name), sub, StructureGrid::legacy()), legacy);
            if (predicted != legacy) ++differsFromLegacy;
        }
    }
    EXPECT_GT(differsFromLegacy, 0) << "no shipped style builds another threshold on the foundation grid - the pin does not vary";
}

// M5f-3b (docs/evidence/worldforge_v2/m3c_chains/pm_chain628.txt): a typology may declare its entrance's width and its
// storeys' height. The shipped croft's program as a FIXTURE with entrance_width 3 and story_height 4, autofilled and
// realized. RED (the autofill as it stood): every exterior door is 1 wide and the storey is the caller's 3.
TEST(StructureRealizerTest, ATypologysEntranceWidthAndStoreyHeightAreBuilt) {
    RoomProgramRegistry reg;
    bool loaded = false;
    for (const char* p : {"resources/room_program.json", "../resources/room_program.json", "../../resources/room_program.json", "../../../resources/room_program.json"})
        if (reg.loadFromFile(p)) { loaded = true; break; }
    ASSERT_TRUE(loaded);
    const RoomProgram* croft = reg.get("croft");
    ASSERT_NE(croft, nullptr);
    struct Out { bool ok = false; int doorW = -1, doorAt = -1, storey = -1, airCells = 0, ceilingAt = -1; bool inRoom = false, alongX = false; };
    const auto run = [&](int entranceWidth, int storyHeight) {
        Out o;
        RoomProgram rp = *croft;
        rp.period = "fixture"; rp.entranceWidth = entranceWidth; rp.storyHeight = storyHeight;
        BuildingProgram bp;
        bp.name = "fixture"; bp.typology = "croft"; bp.style = "timber_cottage";
        bp.footprintW = 8; bp.footprintD = 6; bp.substructure = "slab"; bp.front = "z0";
        ProgStory st; st.height = 3; bp.stories.push_back(st);
        if (!autofillRoomLayout(bp, 7u, &rp) || bp.stories.empty()) return o;
        o.storey = bp.stories[0].height;
        const ProgPortal* door = nullptr;
        for (const auto& po : bp.stories[0].portals) if (po.kind == "door" && (po.a == "exterior" || po.b == "exterior")) { door = &po; break; }
        if (!door) return o;
        o.doorW = door->width;
        o.alongX = !(door->px == 0 || door->px == bp.footprintW);
        o.doorAt = o.alongX ? door->px : door->pz;
        const std::string roomId = door->a == "exterior" ? door->b : door->a;
        for (const auto& r : bp.stories[0].rooms)
            if (r.id == roomId) {
                const int lo = o.alongX ? r.rect.x : r.rect.z, hi = lo + (o.alongX ? r.rect.w : r.rect.d);
                o.inRoom = o.doorAt >= lo && o.doorAt + o.doorW <= hi;
            }
        const auto shell = StructureRealizer::realizeShell(bp, timberCottageStyle());
        if (!shell.ok) return o;
        o.ok = true;
        // the wall band at mid-door height: count the wall cells along the door's wall whose middle is air through it
        const int oy = shell.floorTopMicro + 4;
        const int len = o.alongX ? bp.footprintW : bp.footprintD;
        for (int c = 0; c < len; ++c) {
            bool solid = false;
            for (int t = 0; t < 3 && !solid; ++t) {   // the outer wall band, 3 micro deep
                const int along = c * 9 + 4;
                int mx, mz;
                if (o.alongX) { mx = along; mz = (door->pz == 0) ? t : bp.footprintD * 9 - 1 - t; }
                else          { mz = along; mx = (door->px == 0) ? t : bp.footprintW * 9 - 1 - t; }
                solid = shell.canvas.occupiedMicro(mx, oy, mz);
            }
            if (!solid) ++o.airCells;
        }
        const int floorCube = shell.floorTopMicro / 9;
        for (int y = floorCube + 1; y <= floorCube + 6; ++y) if (shell.plan.featureAt({4, y, 3}) == "ceiling") { o.ceilingAt = y - floorCube; break; }
        return o;
    };
    const Out fix = run(3, 4), ctl = run(0, 0);
    std::printf("[ M5f-3b ] fixture (entrance_width 3, story_height 4): door %d wide at %d along %s (inside its room's wall: %d), storey %d; realized: %d wall cells open at mid-door height, ceiling %d cubes above the floor\n",
                fix.doorW, fix.doorAt, fix.alongX ? "x" : "z", fix.inRoom ? 1 : 0, fix.storey, fix.airCells, fix.ceilingAt);
    std::printf("[ M5f-3b ] control (undeclared): door %d wide, storey %d; realized: %d wall cells open, ceiling %d cubes above the floor\n", ctl.doorW, ctl.storey, ctl.airCells, ctl.ceilingAt);
    ASSERT_TRUE(fix.ok); ASSERT_TRUE(ctl.ok);
    EXPECT_EQ(ctl.doorW, 1); EXPECT_EQ(ctl.storey, 3); EXPECT_EQ(ctl.airCells, 1) << "the control's one door cell, or the measure reads nothing";
    EXPECT_EQ(fix.doorW, 3);
    EXPECT_TRUE(fix.inRoom) << "the widened door leaves its room's wall";
    EXPECT_EQ(fix.storey, 4);
    EXPECT_EQ(fix.airCells, 3) << "the realized opening is not 3 cells wide";
    EXPECT_EQ(fix.ceilingAt, ctl.ceilingAt + 1) << "the ceiling is not one cube higher than the control's";
}
