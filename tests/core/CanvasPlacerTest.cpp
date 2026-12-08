// The 33rd audit's structural gap (rehearsal, worldforge-v2 on main): ONE BUILDING PATH, run by the editor and by the
// tests. Core::VoxFound::placeCanvas (core/voxfound/CanvasPlacer.h) is the canvas SINK's logic taken out of
// VoxFoundWorld::voxFoundPlaceCanvas; here it runs over the headless test world (Testing::VoxFoundTestWorld's
// canvasHost: reads and the paint over WorldStore, the residency question of the chunk manager the world is
// installed on - the editor's question).
//   (i)   the seat: the floor stands at the median ground top / at the given seat - MEASURED in the store;
//   (ii)  the residency question on the sink path: a canvas whose shell / foundation fill / excavation box crosses a
//         chunk that is not there (and where the generator would put terrain) is refused and writes NOTHING;
//   (iii) an overhang column gets no Dirt under it.
// WHAT IS NOT RUN HERE: the editor's host (RegionEdit, undo history, mesh / occupancy / LOD bookkeeping) and the
// forge's furnish - the live-site tests build whole settlements through this sink.
// THE RIG: as StructureGroundingTest.PlacementIntoUngeneratedTerrainIsRefused's - a streaming world (Perlin, seed
// 20260816), a lot at a chunk's corner whose GENERATED surface lies inside chunk row 1 (y 36..62) in every column, and a
// hand-made flat Stone pad whose top cube is y = 28 (chunk row 0). The canvases are test shapes (a slab, four walls, an eave), not architecture.

#include <climits>
#include <cstdio>
#include <string>

#include <gtest/gtest.h>

#include "VoxFoundTestWorld.h"
#include "core/ChunkManager.h"
#include "core/MicroCanvas.h"
#include "core/StructureBuildService.h"
#include "core/voxfound/CanvasPlacer.h"
#include "core/voxfound/StorageLab.h"
#include "core/voxfound/WorldReads.h"

using namespace Phyxel;

namespace {

constexpr int kV = Core::VoxFound::kVoxelsPerM;                       // voxels per metre
constexpr int kChunkV = Core::VoxFound::WorldReads::kChunkVoxels;     // voxels along an engine chunk
constexpr int kChunkCubes = Core::VoxFound::kChunkM;                  // cubes along an engine chunk
constexpr int kPadTopCube = 28;                                       // the pad's top cube (chunk row 0)
constexpr int kGroundTop = (kPadTopCube + 1) * kV - 1;                // its top voxel
constexpr int kSlab = 2;                                              // the test hut's floor slab, voxels
constexpr int kHutW = 3 * kV, kHutD = 2 * kV, kWallH = 2 * kV;        // the test hut: 3 m x 2 m, walls 2 m
constexpr int kEave = 2;                                              // the eave's overhang, voxels
constexpr int kLotW = 16, kLotD = 12;                                 // the lot (cubes) whose generated surface is in chunk row 1

// A slab (Wood, local y 0 .. kSlab - 1) and four walls (Bricks) on it, its min corner at canvas (at, 0, at).
// floorTopCell = kSlab: the first air cell over the floor.
void addHut(Core::MicroCanvas& c, int at) {
    c.fillMicroBox(at, 0, at, kHutW, kSlab, kHutD, "Wood");
    c.fillMicroBox(at, kSlab, at, kHutW, kWallH, 1, "Bricks");
    c.fillMicroBox(at, kSlab, at + kHutD - 1, kHutW, kWallH, 1, "Bricks");
    c.fillMicroBox(at, kSlab, at, 1, kWallH, kHutD, "Bricks");
    c.fillMicroBox(at + kHutW - 1, kSlab, at, 1, kWallH, kHutD, "Bricks");
}

struct PlacerRig {
    Testing::VoxFoundTestWorld world;   // before cm: it outlives the hooks that point at it
    ChunkManager cm;
    WorldGenerator* gen = nullptr;
    glm::ivec2 hill{-1, -1};
    glm::ivec3 cc{0};
    std::string why;

    // The pad under the lot's chunk column (and the column to the west when westToo), chunk rows 0..airRowsAbove resident.
    bool setUp(int airRowsAbove, bool westToo = false) {
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        cm.configureStreamingGeneration(true, WorldGenerator::GenerationType::Perlin, 20260816);
        gen = cm.getStreamingGenerator();
        if (!gen) { why = "no streaming generator"; return false; }
        for (int x = 64; x < 4096 && hill.x < 0; x += kChunkCubes)
            for (int z = 64; z < 4096; z += kChunkCubes) {
                bool all = true;
                for (int fx = 0; fx < kLotW && all; ++fx)
                    for (int fz = 0; fz < kLotD && all; ++fz) {
                        const int sy = gen->sampleSurface(x + fx, z + fz).surfaceY;
                        all = (sy >= 36 && sy <= 62);
                    }
                if (all) { hill = {x, z}; break; }
            }
        if (hill.x < 0) { why = "no lot with a generated surface inside chunk row 1"; return false; }
        cc = Testing::VoxFoundTestWorld::fdiv(glm::ivec3(hill.x, 0, hill.y), kChunkCubes);
        world.flatPad(glm::ivec2(hill.x - (westToo ? 1 : 0), hill.y), glm::ivec2(hill.x, hill.y), kPadTopCube, airRowsAbove, "Stone");
        world.install(cm);
        return true;
    }
    nlohmann::json place(const Core::MicroCanvas& c, int ox, int oz, int seat = Core::kCanvasSinkNoSeat) {
        return world.placeCanvas(c, kSlab, ox, oz, seat);
    }
    int count(const glm::ivec3& lo, const glm::ivec3& hi, const std::string& material) const {
        int n = 0;
        for (int x = lo.x; x <= hi.x; ++x) for (int y = lo.y; y <= hi.y; ++y) for (int z = lo.z; z <= hi.z; ++z)
            if (world.materialAt(glm::ivec3(x, y, z)) == material) ++n;
        return n;
    }
    int solids(const glm::ivec3& lo, const glm::ivec3& hi) const {
        int n = 0;
        for (int x = lo.x; x <= hi.x; ++x) for (int y = lo.y; y <= hi.y; ++y) for (int z = lo.z; z <= hi.z; ++z)
            if (!world.materialAt(glm::ivec3(x, y, z)).empty()) ++n;
        return n;
    }
};

bool namesWrite(const nlohmann::json& res, const char* name) {
    if (!res.contains("writes")) return false;
    for (const auto& w : res["writes"]) if (w.is_string() && w.get<std::string>() == name) return true;
    return false;
}

// A refused canvas: the refusal's shape, and NOTHING written - no write attempted into a chunk that is not there, not
// one voxel changed in those that are, the whole store's sum unchanged, no registry entry.
void expectRefusedAndUntouched(const char* tag, PlacerRig& rig, const nlohmann::json& res, const Testing::VoxFoundTestWorld::Sum& before) {
    const auto after = rig.world.sumAll();
    std::printf("[ sink residency ] %s: %s; chunks not there written to %zu, voxels the rig refused %lld, voxels changed in resident chunks %lld, the store's sum %s (%lld -> %lld voxels), registry entries %zu\n",
                tag, res.dump().substr(0, 300).c_str(), rig.world.absentWrites.size(), rig.world.droppedOutside,
                rig.world.voxelsWritten + rig.world.voxelsCleared, after == before ? "unchanged" : "CHANGED", before.voxels, after.voxels,
                rig.world.structures.size());
    EXPECT_TRUE(res.contains("error")) << tag << ": the canvas was placed although a write of it reaches a chunk that is not there: " << res.dump().substr(0, 300);
    EXPECT_FALSE(res.value("success", true)) << tag;
    if (res.contains("error")) EXPECT_NE(res.value("error", std::string()).find("un-generated"), std::string::npos) << res.dump().substr(0, 300);
    EXPECT_EQ(rig.world.absentWrites.size(), 0u) << tag << ": a write was attempted into a chunk that is not there";
    EXPECT_EQ(rig.world.droppedOutside, 0) << tag << ": voxels written into a chunk that is not there";
    EXPECT_EQ(rig.world.voxelsWritten + rig.world.voxelsCleared, 0) << tag << ": the refused canvas changed voxels in resident chunks";
    EXPECT_TRUE(after == before) << tag << ": the world after the refused canvas is not the world before it";
    EXPECT_EQ(rig.world.structures.size(), 0u) << tag << ": the refused canvas is in the structure registry";
}

}  // namespace

// (i) NO SEAT GIVEN: the floor surface stands on the MEDIAN ground top under the footprint. A third of the footprint
// stands a metre higher (two cubes on the pad): the median is the pad, and the bump inside the canvas box is cut.
TEST(CanvasPlacerTest, ACanvasWithNoSeatStandsItsFloorOnTheMedianGroundTop) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    const int ox = rig.hill.x + 2, oz = rig.hill.y + 2;
    for (int z = oz; z < oz + kHutD / kV; ++z) rig.world.fillCube(glm::ivec3(ox, kPadTopCube + 1, z), "Stone");   // the bump: 1 m of the 3 m
    Core::MicroCanvas hut(kV);
    addHut(hut, 0);
    const nlohmann::json res = rig.place(hut, ox, oz);
    ASSERT_TRUE(res.value("success", false)) << res.dump().substr(0, 400);
    const int floorY = kGroundTop + 1;   // the first air voxel over the floor
    const int x0 = ox * kV, z0 = oz * kV, xm = x0 + kHutW / 2, zm = z0 + kHutD / 2;
    std::printf("[ sink seat ] no seat: reply floor_y_voxel %d, median ground top %d, excavated %d, foundation %d; measured at the middle column: y %d '%s', y %d '%s', y %d '%s', y %d '%s'\n",
                res.value("floor_y_voxel", INT_MIN), res.value("median_ground_top_eighth", INT_MIN), res.value("excavated", -1), res.value("foundation_voxels", -1),
                floorY - kSlab - 1, rig.world.materialAt({xm, floorY - kSlab - 1, zm}).c_str(), floorY - kSlab, rig.world.materialAt({xm, floorY - kSlab, zm}).c_str(),
                floorY - 1, rig.world.materialAt({xm, floorY - 1, zm}).c_str(), floorY, rig.world.materialAt({xm, floorY, zm}).c_str());
    // MEASURED: the slab's two layers, the pad under it, air over it
    EXPECT_EQ(rig.count({x0, floorY - kSlab, z0}, {x0 + kHutW - 1, floorY - 1, z0 + kHutD - 1}, "Wood"), kHutW * kHutD * kSlab) << "the slab is not where the median puts it";
    EXPECT_EQ(rig.world.materialAt({xm, floorY - kSlab - 1, zm}), "Stone") << "the pad under the slab";
    EXPECT_EQ(rig.world.materialAt({xm, floorY, zm}), "") << "the first voxel over the floor is not air";
    EXPECT_EQ(rig.count({x0, floorY - 1 - kSlab - kV, z0}, {x0 + kHutW - 1, floorY + kWallH + kV, z0 + kHutD - 1}, "Wood"), kHutW * kHutD * kSlab) << "floor voxels at another height";
    // the walls: from the floor surface, kWallH high
    EXPECT_EQ(rig.world.materialAt({x0, floorY, zm}), "Bricks");
    EXPECT_EQ(rig.world.materialAt({x0, floorY + kWallH - 1, zm}), "Bricks");
    EXPECT_EQ(rig.world.materialAt({x0, floorY + kWallH, zm}), "");
    // the bump inside the box is cut: nothing of it stands inside the walls
    EXPECT_EQ(rig.solids({x0 + 1, floorY, z0 + 1}, {x0 + kHutW - 2, floorY + kWallH - 1, z0 + kHutD - 2}), 0) << "ground left standing inside the walls";
    EXPECT_EQ(rig.count({x0, floorY, z0}, {x0 + kHutW - 1, floorY + kWallH - 1, z0 + kHutD - 1}, "Stone"), 0) << "the bump was not cut out of the canvas box";
    EXPECT_GT(res.value("excavated", 0), 0);
    // what the reply says is what was measured
    EXPECT_EQ(res.value("floor_y_voxel", INT_MIN), floorY);
    EXPECT_EQ(res.value("median_ground_top_eighth", INT_MIN), kGroundTop);
    EXPECT_FALSE(res.value("seat_given", true));
    EXPECT_EQ(res.value("foundation_voxels", -1), 0);
    ASSERT_EQ(rig.world.structures.size(), 1u);
    EXPECT_EQ(rig.world.structures[0].floor, floorY);
    EXPECT_EQ(rig.world.structures[0].lo, glm::ivec3(x0, floorY - kSlab, z0));
}

// (i) A SEAT GIVEN: the canvas's local y = 0 stands at that world voxel - here a metre above the ground: the slab is
// measured there, and every column (each holds the slab = the shell's base) is founded with Dirt down to the ground.
TEST(CanvasPlacerTest, ACanvasGivenASeatStandsThereOnAFoundation) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    const int ox = rig.hill.x + 2, oz = rig.hill.y + 2;
    Core::MicroCanvas hut(kV);
    addHut(hut, 0);
    const int seat = kGroundTop + 1 + kV;
    const nlohmann::json res = rig.place(hut, ox, oz, seat);
    ASSERT_TRUE(res.value("success", false)) << res.dump().substr(0, 400);
    const int x0 = ox * kV, z0 = oz * kV, floorY = seat + kSlab;
    const int wood = rig.count({x0, seat, z0}, {x0 + kHutW - 1, seat + kSlab - 1, z0 + kHutD - 1}, "Wood");
    const int woodAll = rig.count({x0, kGroundTop - kV, z0}, {x0 + kHutW - 1, floorY + kWallH + kV, z0 + kHutD - 1}, "Wood");
    const int dirt = rig.count({x0, kGroundTop + 1, z0}, {x0 + kHutW - 1, seat - 1, z0 + kHutD - 1}, "Dirt");
    const int dirtAll = rig.count({x0 - kV, kGroundTop - kV, z0 - kV}, {x0 + kHutW - 1 + kV, floorY + kWallH + kV, z0 + kHutD - 1 + kV}, "Dirt");
    std::printf("[ sink seat ] seat %d given: reply floor_y_voxel %d, seat_base %d, median base %d, foundation %d; measured: slab voxels at the seat %d (of %d anywhere), Dirt between ground and seat %d (of %d anywhere near)\n",
                seat, res.value("floor_y_voxel", INT_MIN), res.value("seat_base_eighth", INT_MIN), res.value("median_base_eighth", INT_MIN),
                res.value("foundation_voxels", -1), wood, woodAll, dirt, dirtAll);
    EXPECT_EQ(wood, kHutW * kHutD * kSlab) << "the slab is not at the given seat";
    EXPECT_EQ(woodAll, wood) << "floor voxels at another height";
    EXPECT_EQ(dirt, kHutW * kHutD * kV) << "the foundation does not fill every column from the ground to the seat";
    EXPECT_EQ(dirtAll, dirt) << "Dirt outside the footprint's columns";
    EXPECT_EQ(rig.world.materialAt({x0 + kHutW / 2, floorY, z0 + kHutD / 2}), "");
    EXPECT_EQ(rig.world.materialAt({x0 + kHutW / 2, kGroundTop, z0 + kHutD / 2}), "Stone") << "the ground under the foundation";
    EXPECT_TRUE(res.value("seat_given", false));
    EXPECT_EQ(res.value("seat_base_eighth", INT_MIN), seat);
    EXPECT_EQ(res.value("floor_y_voxel", INT_MIN), floorY);
    EXPECT_EQ(res.value("median_base_eighth", INT_MIN), kGroundTop + 1 - kSlab) << "the median is still measured and reported";
    EXPECT_EQ(res.value("foundation_voxels", -1), dirt);
}

// (iii) THE OVERHANG RULE (rehearsal run r5): a column whose lowest canvas cell is above the floor holds an overhang
// only - an eave here, kEave voxels out on every side at the walls' top - and gets no Dirt under it.
TEST(CanvasPlacerTest, AnOverhangColumnGetsNoDirtUnderIt) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    const int ox = rig.hill.x + 2, oz = rig.hill.y + 2;
    Core::MicroCanvas hut(kV);
    addHut(hut, kEave);
    hut.fillMicroBox(0, kSlab + kWallH, 0, kHutW + 2 * kEave, 1, kHutD + 2 * kEave, "Wood");   // the roof slab with its eave
    const int seat = kGroundTop + 1 + kV;   // a metre above the ground: every founded column gets kV of Dirt
    const nlohmann::json res = rig.place(hut, ox, oz, seat);
    ASSERT_TRUE(res.value("success", false)) << res.dump().substr(0, 400);
    const int x0 = ox * kV, z0 = oz * kV, roofY = seat + kSlab + kWallH;
    int overhangColumns = 0, overhangDirt = 0, overhangSolidsUnder = 0, baseColumns = 0, baseDirt = 0, roofMissing = 0;
    for (int x = 0; x < kHutW + 2 * kEave; ++x)
        for (int z = 0; z < kHutD + 2 * kEave; ++z) {
            const bool base = x >= kEave && x < kEave + kHutW && z >= kEave && z < kEave + kHutD;
            const glm::ivec3 lo(x0 + x, kGroundTop + 1, z0 + z), hi(x0 + x, roofY - 1, z0 + z);
            if (rig.world.materialAt({x0 + x, roofY, z0 + z}) != "Wood") ++roofMissing;
            if (base) { ++baseColumns; baseDirt += rig.count(lo, hi, "Dirt"); }
            else { ++overhangColumns; overhangDirt += rig.count(lo, hi, "Dirt"); overhangSolidsUnder += rig.solids(lo, hi); }
        }
    std::printf("[ sink overhang ] %d overhang columns: Dirt under them %d, solids of any kind under them %d; %d base columns: Dirt %d; roof cells missing %d; reply: foundation %d, columns skipped as overhang %d\n",
                overhangColumns, overhangDirt, overhangSolidsUnder, baseColumns, baseDirt, roofMissing, res.value("foundation_voxels", -1),
                res.value("foundation_columns_skipped_as_overhang", -1));
    EXPECT_EQ(overhangColumns, (kHutW + 2 * kEave) * (kHutD + 2 * kEave) - kHutW * kHutD);
    EXPECT_EQ(roofMissing, 0) << "rig: the eave was not painted";
    EXPECT_EQ(overhangDirt, 0) << "Dirt stands under an overhang column";
    EXPECT_EQ(overhangSolidsUnder, 0) << "something stands between the ground and the eave";
    EXPECT_EQ(baseDirt, baseColumns * kV) << "a column holding the shell's base is not founded";
    EXPECT_EQ(res.value("foundation_columns_skipped_as_overhang", -1), overhangColumns);
    EXPECT_EQ(res.value("foundation_voxels", -1), baseDirt);
}

// (ii a) THE SHELL crosses into a chunk that is not there: the hut stands a metre over the lot's west chunk face; the
// chunk to the west (row 0) has not arrived, and the generator puts terrain there. CONTROL: the chunk arrives - built.
TEST(CanvasPlacerTest, ACanvasWhoseShellCrossesAnAbsentChunkIsRefusedAndWritesNothing) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1, /*westToo=*/true)) << rig.why;
    const glm::ivec3 west(rig.cc.x - 1, 0, rig.cc.z);
    ASSERT_TRUE(rig.world.hideChunk(west)) << "rig: the chunk to the west was not there to hide";
    const int ox = rig.hill.x - 1, oz = rig.hill.y + 2;
    ASSERT_GE(rig.gen->sampleSurface(ox, oz).surfaceY, 0) << "rig: the generator must put terrain in the chunk to the west";
    Core::MicroCanvas hut(kV);
    addHut(hut, 0);
    const auto before = rig.world.sumAll();
    const nlohmann::json res = rig.place(hut, ox, oz);
    expectRefusedAndUntouched("shell", rig, res, before);
    EXPECT_TRUE(namesWrite(res, "shell")) << res.dump().substr(0, 400);
    // CONTROL
    rig.world.unhideChunk(west);
    const nlohmann::json built = rig.place(hut, ox, oz);
    EXPECT_TRUE(built.value("success", false)) << "CONTROL: with the chunk there the same canvas must be placed: " << built.dump().substr(0, 300);
    EXPECT_GT(built.value("voxels_changed", 0), 0);
    EXPECT_EQ(rig.world.structures.size(), 1u);
}

// (ii b) THE FOUNDATION FILL crosses a chunk that is not there, the shell does not: the ground is in chunk row 0, the
// seat is given at 70 m (row 2, resident, air), row 1 between them has not arrived and the generator puts terrain there
// (the lot's generated surface is at y 36..62). The fill is a column of Dirt from the ground to the seat - through row 1.
TEST(CanvasPlacerTest, ACanvasWhoseFoundationFillCrossesAnAbsentChunkIsRefusedAndWritesNothing) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(2)) << rig.why;
    const glm::ivec3 mid(rig.cc.x, 1, rig.cc.z);
    ASSERT_TRUE(rig.world.hideChunk(mid)) << "rig: chunk row 1 was not there to hide";
    const int ox = rig.hill.x + 2, oz = rig.hill.y + 2;
    Core::MicroCanvas hut(kV);
    addHut(hut, 0);
    const int seat = 70 * kV;
    ASSERT_GE(seat, 2 * kChunkV) << "rig: the seat must be in chunk row 2";
    ASSERT_LT(seat + kSlab + kWallH, 3 * kChunkV);
    const auto before = rig.world.sumAll();
    const nlohmann::json res = rig.place(hut, ox, oz, seat);
    expectRefusedAndUntouched("foundation", rig, res, before);
    EXPECT_TRUE(namesWrite(res, "foundation")) << res.dump().substr(0, 400);
    EXPECT_FALSE(namesWrite(res, "shell")) << "rig: the shell itself reaches the absent chunk - this case must be a NON-shell write: " << res.dump().substr(0, 400);
    EXPECT_FALSE(namesWrite(res, "excavation")) << res.dump().substr(0, 400);
    // CONTROL
    rig.world.unhideChunk(mid);
    const nlohmann::json built = rig.place(hut, ox, oz, seat);
    EXPECT_TRUE(built.value("success", false)) << "CONTROL: with the chunk there the same canvas must be placed: " << built.dump().substr(0, 300);
    EXPECT_EQ(built.value("foundation_voxels", -1), kHutW * kHutD * (seat - (kGroundTop + 1)));
}

// (ii c) THE EXCAVATION BOX crosses a chunk that is not there, the shell and the foundation do not: the hut stands on
// the pad (row 0) and one cell of the canvas hangs in row 2, over the slab - so the canvas BOX runs through row 1, which
// has not arrived and where the generator puts terrain. The excavation airs every region solid in the box that the
// canvas does not paint: in a chunk that is not there it reads air and cuts nothing, and the terrain arrives uncut.
TEST(CanvasPlacerTest, ACanvasWhoseExcavationBoxCrossesAnAbsentChunkIsRefusedAndWritesNothing) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(2)) << rig.why;
    const glm::ivec3 mid(rig.cc.x, 1, rig.cc.z);
    ASSERT_TRUE(rig.world.hideChunk(mid)) << "rig: chunk row 1 was not there to hide";
    const int ox = rig.hill.x + 2, oz = rig.hill.y + 2;
    Core::MicroCanvas hut(kV);
    addHut(hut, 0);
    const int originY = kGroundTop + 1 - kSlab;                 // the median rule's seat on the flat pad
    const int high = 2 * kChunkV + kV - originY;                // canvas-local: a metre into chunk row 2
    ASSERT_LT(originY + kSlab + kWallH, kChunkV) << "rig: the hut must stand wholly in chunk row 0";
    hut.setMicroCell(kHutW / 2, high, kHutD / 2, "Wood");       // over the slab: its column holds the base, no fill of its own
    const auto before = rig.world.sumAll();
    const nlohmann::json res = rig.place(hut, ox, oz);
    expectRefusedAndUntouched("excavation", rig, res, before);
    EXPECT_TRUE(namesWrite(res, "excavation")) << res.dump().substr(0, 400);
    EXPECT_FALSE(namesWrite(res, "shell")) << "rig: the shell itself reaches the absent chunk: " << res.dump().substr(0, 400);
    EXPECT_FALSE(namesWrite(res, "foundation")) << res.dump().substr(0, 400);
    // CONTROL
    rig.world.unhideChunk(mid);
    const nlohmann::json built = rig.place(hut, ox, oz);
    EXPECT_TRUE(built.value("success", false)) << "CONTROL: with the chunk there the same canvas must be placed: " << built.dump().substr(0, 300);
    EXPECT_EQ(rig.world.materialAt({ox * kV + kHutW / 2, originY + high, oz * kV + kHutD / 2}), "Wood");
}

// THE FIXTURE'S SINK THROUGH THE FORGE: a croft built by StructureBuildService::buildV2 with the test world's sink goes
// forge -> sink (this placer) -> the sink's locations, as in the editor - not the old place stage.
TEST(CanvasPlacerTest, AForgedCroftReachesTheTestWorldThroughTheSink) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    nlohmann::json params = {{"schema", "v2"}, {"type", "house"}, {"typology", "croft"}, {"style", "timber_cottage"},
                             {"position", {{"x", rig.hill.x + 4}, {"y", kPadTopCube + 1}, {"z", rig.hill.y + 4}}},
                             {"footprint", nlohmann::json::array({8, 6})}, {"substructure", "slab"},
                             {"stories", nlohmann::json::array({nlohmann::json{{"height", 3}}})}};
    Core::StructureBuildService::Deps deps;
    deps.chunkManager = &rig.cm;
    rig.world.wireSink(deps);
    const auto before = rig.world.sumAll();
    const nlohmann::json res = Core::StructureBuildService::buildV2(params, deps);
    const auto after = rig.world.sumAll();
    std::string stages;
    for (const auto& g : res.value("gates", nlohmann::json::array())) stages += " " + g.value("stage", std::string("?")) + ":" + g.value("outcome", std::string("?"));
    std::printf("[ sink forge ] croft: success %d, world '%s', structure_id %d, floor_y_voxel %d, canvas cells %d, voxels changed %d, locations %zu; store %lld -> %lld voxels; sink painted %d refused %d; gates:%s%s\n",
                res.value("success", false) ? 1 : 0, res.value("world", std::string("?")).c_str(), res.value("structure_id", -1), res.value("floor_y_voxel", INT_MIN),
                res.value("canvas_cells", -1), res.value("voxels_changed", -1), res.value("locations", nlohmann::json::array()).size(), before.voxels, after.voxels,
                rig.world.canvasPainted, rig.world.canvasRefused, stages.c_str(), res.contains("error") ? (" ERROR " + res.value("error", std::string())).c_str() : "");
    ASSERT_FALSE(res.contains("error")) << res.dump().substr(0, 400);
    EXPECT_TRUE(res.value("success", false));
    EXPECT_EQ(res.value("world", std::string()), "voxfound") << "the build did not go through the sink";
    EXPECT_EQ(rig.world.canvasPainted, 1);
    ASSERT_EQ(rig.world.structures.size(), 1u);
    EXPECT_EQ(rig.world.structures[0].floor, kGroundTop + 1) << "the croft's floor surface is not on the pad";
    EXPECT_GT(after.voxels, before.voxels);
    EXPECT_FALSE(res.value("locations", nlohmann::json::array()).empty()) << "the sink path reported no front door";
}

// PORT(voxfound) THE BUILDING RECORD ON THE SINK PATH (rehearsal). A building placed through the sink has ONE
// placed-object record (category "structure": its world cube box, its typology and rooms, the id of its entry in the
// store's structure registry) and ONE registry entry; the voxels are the entry's.
//   (a) one build -> one record, linked to the one entry, its box the entry's box in cubes, its rooms on it;
//   (b) the same croft built AGAIN on the same ground (an overlap): still one record and one entry - the old pair went
//       together, with the old building's fixture records;
//   (c) remove(record) with a chunk of the building's box not in the world is REFUSED: record, entry and voxels stay;
//   (d) remove(record) with no remover set is REFUSED;
//   (e) remove(record) clears THROUGH THE STORE: no solid voxel left in the entry's box from its floor surface up, no
//       entry, no record, no fixture record; a second remove finds nothing.
// NOT A RED-BEFORE-GREEN: none of this existed before this pass (the red is HamletThreeBuildsFromItsMap's goal boxes).
TEST(CanvasPlacerTest, ASinkBuiltBuildingHasOneRecordAndItsRemovalGoesThroughTheStore) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    Core::PlacedObjectManager placed{&rig.cm, nullptr, nullptr};
    const nlohmann::json params = {{"schema", "v2"}, {"type", "house"}, {"typology", "croft"}, {"style", "timber_cottage"},
                                   {"position", {{"x", rig.hill.x + 4}, {"y", kPadTopCube + 1}, {"z", rig.hill.y + 4}}},
                                   {"footprint", nlohmann::json::array({8, 6})}, {"substructure", "slab"},
                                   {"stories", nlohmann::json::array({nlohmann::json{{"height", 3}}})}};
    Core::StructureBuildService::Deps deps;
    deps.chunkManager = &rig.cm;
    deps.placedObjects = &placed;
    rig.world.wireSink(deps, &placed);
    const auto count = [&](const char* category) {
        int n = 0;
        for (const auto& kv : placed.getAllObjects()) if (kv.second.category == category) ++n;
        return n;
    };
    const auto theRecord = [&]() -> const Core::PlacedObject* {
        for (const auto& kv : placed.getAllObjects()) if (kv.second.category == "structure") return &kv.second;
        return nullptr;
    };
    const auto solidsFromTheFloorUp = [&](const Core::VoxFound::StructureRecord& st) {
        return rig.solids(glm::ivec3(st.lo.x, st.floor, st.lo.z), st.hi);
    };
    const auto fd8 = [](const glm::ivec3& v) { return Testing::VoxFoundTestWorld::fdiv(v, kV); };

    // (a)
    const auto bare = rig.world.sumAll();
    nlohmann::json res = Core::StructureBuildService::buildV2(params, deps);
    ASSERT_FALSE(res.contains("error")) << res.dump().substr(0, 400);
    ASSERT_TRUE(res.value("success", false));
    Core::VoxFound::attachFurnishToStructure(rig.world.structures, res);   // the hand-over a build_structure route does after buildV2
    ASSERT_EQ(rig.world.structures.size(), 1u);
    const Core::VoxFound::StructureRecord first = rig.world.structures[0];
    const int fixturesOfOne = count("fixture");
    std::printf("[ record ] (a) one build: structure records %d, fixture records %d, registry entries %zu (id %d, %zu fixtures attached); reply object_id '%s' structure_id %d\n",
                count("structure"), fixturesOfOne, rig.world.structures.size(), first.id, first.fixtures.size(),
                res.value("object_id", std::string("(none)")).c_str(), res.value("structure_id", -1));
    ASSERT_EQ(count("structure"), 1) << "a sink-built building must have exactly one placed-object record";
    const Core::PlacedObject* rec = theRecord();
    ASSERT_NE(rec, nullptr);
    EXPECT_EQ(res.value("object_id", std::string()), rec->id);
    EXPECT_EQ(res.value("object_uuid", std::string()), rec->uuid);
    EXPECT_EQ(rec->templateName, "house") << "the record's type is the type the caller named";
    ASSERT_TRUE(rec->metadata.contains(Core::PlacedObjectManager::kSinkStructureKey));
    EXPECT_EQ(rec->metadata[Core::PlacedObjectManager::kSinkStructureKey].get<int>(), first.id) << "the record does not name its registry entry";
    EXPECT_EQ(rec->boundingMin, fd8(first.lo)) << "the record's box is not the entry's box in cubes";
    EXPECT_EQ(rec->boundingMax, fd8(first.hi));
    EXPECT_EQ(rec->position.x, rig.hill.x + 4);
    EXPECT_EQ(rec->position.z, rig.hill.y + 4);
    const nlohmann::json building = rec->metadata.value("building", nlohmann::json::object());
    EXPECT_EQ(building.value("typology", std::string()), "croft");
    EXPECT_FALSE(building.value("rooms", nlohmann::json::array()).empty()) << "the record carries no rooms";
    EXPECT_EQ(building.value("rooms", nlohmann::json::array()), res.value("rooms", nlohmann::json::array())) << "the record's rooms are not the reply's";
    EXPECT_GT(fixturesOfOne, 0) << "rig: the croft was not furnished - (b) and (e) would read no fixture record";
    EXPECT_EQ(static_cast<int>(first.fixtures.size()), fixturesOfOne);

    // (b)
    const std::string firstRecordId = rec->id;
    res = Core::StructureBuildService::buildV2(params, deps);
    ASSERT_TRUE(res.value("success", false)) << res.dump().substr(0, 400);
    Core::VoxFound::attachFurnishToStructure(rig.world.structures, res);
    std::printf("[ record ] (b) built again on the same ground: structure records %d, fixture records %d, registry entries %zu; overlaps cleared %s\n",
                count("structure"), count("fixture"), rig.world.structures.size(), res.value("overlaps_cleared", nlohmann::json::array()).dump().c_str());
    ASSERT_EQ(rig.world.structures.size(), 1u);
    EXPECT_EQ(count("structure"), 1) << "the overlapped building's record did not go with its registry entry";
    EXPECT_EQ(count("fixture"), fixturesOfOne) << "the overlapped building's fixture records did not go with it";
    EXPECT_EQ(placed.get(firstRecordId), nullptr) << "the first building's record is still there";
    rec = theRecord();
    ASSERT_NE(rec, nullptr);
    const Core::VoxFound::StructureRecord second = rig.world.structures[0];
    EXPECT_EQ(rec->metadata[Core::PlacedObjectManager::kSinkStructureKey].get<int>(), second.id);
    const std::string recordId = rec->id;
    const int standing = solidsFromTheFloorUp(second);
    ASSERT_GT(standing, 0) << "rig: nothing stands in the entry's box";

    // (c) a chunk of the box is not in the world
    const glm::ivec3 topChunk = Testing::VoxFoundTestWorld::fdiv(second.hi, kChunkV);
    const auto built = rig.world.sumAll();
    ASSERT_TRUE(rig.world.hideChunk(topChunk));
    EXPECT_FALSE(placed.remove(recordId)) << "the record was removed although a chunk of its building is not in the world";
    ASSERT_TRUE(rig.world.lastStructureRemoval.is_object());
    std::printf("[ record ] (c) removal with chunk (%d,%d,%d) hidden: %s\n", topChunk.x, topChunk.y, topChunk.z, rig.world.lastStructureRemoval.dump().substr(0, 300).c_str());
    rig.world.unhideChunk(topChunk);
    EXPECT_NE(placed.get(recordId), nullptr) << "the refused removal took the record";
    EXPECT_EQ(rig.world.structures.size(), 1u) << "the refused removal took the registry entry";
    EXPECT_EQ(count("fixture"), fixturesOfOne) << "the refused removal took fixture records";
    EXPECT_TRUE(rig.world.sumAll() == built) << "the refused removal changed the world";
    EXPECT_EQ(rig.world.structureRemovalsRefused, 1);

    // (d) no remover: refused
    placed.setSinkStructureRemover(nullptr);
    EXPECT_FALSE(placed.remove(recordId)) << "the record was removed with no store to clear its voxels";
    EXPECT_NE(placed.get(recordId), nullptr);
    EXPECT_TRUE(rig.world.sumAll() == built);
    rig.world.wireSink(deps, &placed);   // the remover again

    // (e)
    EXPECT_TRUE(placed.remove(recordId));
    const int left = solidsFromTheFloorUp(second);
    const auto after = rig.world.sumAll();
    std::printf("[ record ] (e) removed: %s; solid voxels in the entry's box from its floor surface up %d -> %d; registry entries %zu; structure records %d, fixture records %d; "
                "the store %lld voxels bare, %lld built, %lld after the removal (what lies under the floor surface stays)\n",
                rig.world.lastStructureRemoval.dump().substr(0, 260).c_str(), standing, left, rig.world.structures.size(), count("structure"), count("fixture"),
                bare.voxels, built.voxels, after.voxels);
    EXPECT_EQ(left, 0) << "the removed building left voxels standing above its floor surface";
    EXPECT_EQ(rig.world.lastStructureRemoval.value("voxels", -1), standing) << "the removal did not air every standing voxel of the box";
    EXPECT_EQ(rig.world.structures.size(), 0u) << "the registry entry outlived its record";
    EXPECT_EQ(count("structure"), 0);
    EXPECT_EQ(count("fixture"), 0) << "the removed building's fixture records are still there";
    EXPECT_EQ(rig.world.structuresRemovedThroughTheStore, 1);
    EXPECT_EQ(after.voxels, built.voxels - standing) << "the removal changed voxels outside the entry's box";
    EXPECT_FALSE(placed.remove(recordId)) << "a second removal found something";
    EXPECT_EQ(rig.world.structuresRemovedThroughTheStore, 1) << "the store was asked to clear the building twice";
}

// ---- THE NO-STACKING RULE (the 34th audit, claim C: "no dedicated test") --------------------------------------------
// placeCanvas clears a registered structure the NEW shell's FOOTPRINT overlaps (the new shell's extent on its floor's
// top row against the old structure's WHOLE box). Test shapes: the hut above with a one-voxel roof slab that overhangs
// `eave` voxels on every side, its slab's min corner at canvas (at, 0, at); walls wallH high.
namespace {
void addEavedHut(Core::MicroCanvas& c, int at, int eave, int wallH) {
    c.fillMicroBox(at, 0, at, kHutW, kSlab, kHutD, "Wood");
    c.fillMicroBox(at, kSlab, at, kHutW, wallH, 1, "Bricks");
    c.fillMicroBox(at, kSlab, at + kHutD - 1, kHutW, wallH, 1, "Bricks");
    c.fillMicroBox(at, kSlab, at, 1, wallH, kHutD, "Bricks");
    c.fillMicroBox(at + kHutW - 1, kSlab, at, 1, wallH, kHutD, "Bricks");
    c.fillMicroBox(at - eave, kSlab + wallH, at - eave, kHutW + 2 * eave, 1, kHutD + 2 * eave, "Wood");
}
struct Pair { nlohmann::json a, b; int idA = -1, idB = -1; std::pair<size_t, size_t> aBefore{0, 0}, aAfter{0, 0}, bAfter{0, 0}; size_t cleared = 0; bool aRegistered = false; };
// A (at / eave / wallH as given) at the lot's corner + 2 cubes, then B `offsetCubes` east of it.
Pair placeTwo(PlacerRig& rig, int atA, int eaveA, int wallA, int atB, int eaveB, int wallB, int offsetCubes, const char* tag) {
    Pair p;
    const int ox = rig.hill.x + 2, oz = rig.hill.y + 2;
    Core::MicroCanvas a(kV), b(kV);
    addEavedHut(a, atA, eaveA, wallA);
    addEavedHut(b, atB, eaveB, wallB);
    p.a = rig.place(a, ox, oz);
    p.idA = p.a.value("structure_id", -1);
    p.aBefore = rig.world.shellStanding(p.idA);
    p.b = rig.place(b, ox + offsetCubes, oz);
    p.idB = p.b.value("structure_id", -1);
    p.aAfter = rig.world.shellStanding(p.idA);
    p.bAfter = rig.world.shellStanding(p.idB);
    p.cleared = p.b.value("overlaps_cleared", nlohmann::json::array()).size();
    for (const auto& st : rig.world.structures) if (st.id == p.idA) p.aRegistered = true;
    const int aLoX = ox * kV + atA - eaveA, aHiX = aLoX + kHutW + 2 * eaveA - 1, aFootHi = ox * kV + atA + kHutW - 1;
    const int bLoX = (ox + offsetCubes) * kV + atB - eaveB, bFootLo = (ox + offsetCubes) * kV + atB;
    std::printf("[ sink overlap ] %s: A box x %d..%d (footprint to %d), B box from x %d (footprint from %d): B's reply cleared %zu structures (%s); A in the registry %s; A's shell %zu of %zu cells solid before B, %zu after; B's shell %zu of %zu solid; registry entries %zu\n",
                tag, aLoX, aHiX, aFootHi, bLoX, bFootLo, p.cleared, p.b.value("overlaps_cleared", nlohmann::json::array()).dump().c_str(), p.aRegistered ? "yes" : "NO",
                p.aBefore.second, p.aBefore.first, p.aAfter.second, p.bAfter.second, p.bAfter.first, rig.world.structures.size());
    return p;
}
}  // namespace

// EAVE CONTACT: the two canvas boxes meet by ONE row, eave to eave (the town's general store and the croft on the next
// lot); the footprints are 4 voxels apart from each other's boxes. Neither is cleared; both stand whole.
// RED on the rule before the footprint (box against box): B's reply clears A.
TEST(CanvasPlacerTest, NeighboursMeetingEaveToEaveAreBothLeftStanding) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    // A: slab at canvas 2, eave 2 -> box x 0..27. B three cubes east (24 voxels), slab at canvas 5, eave 2 -> box from 27.
    const Pair p = placeTwo(rig, kEave, kEave, kWallH, kEave + 3, kEave, kWallH, 3, "eave contact");
    ASSERT_TRUE(p.a.value("success", false)) << p.a.dump().substr(0, 300);
    ASSERT_TRUE(p.b.value("success", false)) << p.b.dump().substr(0, 300);
    EXPECT_EQ(p.cleared, 0u) << "a neighbour whose eave only meets the new eave was cleared";
    EXPECT_TRUE(p.aRegistered) << "the neighbour left the registry";
    EXPECT_EQ(rig.world.structures.size(), 2u);
    ASSERT_GT(p.aBefore.first, 0u);
    EXPECT_EQ(p.aBefore.second, p.aBefore.first) << "rig: A did not stand whole before B";
    EXPECT_EQ(p.aAfter.second, p.aAfter.first) << "the neighbour lost cells of its shell to the new building";
    EXPECT_EQ(p.bAfter.second, p.bAfter.first) << "the new building does not stand whole";
}

// GENUINE FLOOR OVERLAP (main's rule, F8.4 - no stacking): B's footprint lies over A's. A is cleared from its floor
// surface up (its slab stays), leaves the registry, and B stands whole.
TEST(CanvasPlacerTest, ANewFootprintOverAnOldOneClearsTheOldBuilding) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    const Pair p = placeTwo(rig, kEave, kEave, kWallH, kEave, kEave, kWallH, 1, "floor overlap");
    ASSERT_TRUE(p.a.value("success", false)) << p.a.dump().substr(0, 300);
    ASSERT_TRUE(p.b.value("success", false)) << p.b.dump().substr(0, 300);
    EXPECT_EQ(p.cleared, 1u) << "the overlapped building was not cleared";
    if (p.cleared == 1) EXPECT_EQ(p.b["overlaps_cleared"][0].value("id", -1), p.idA);
    EXPECT_FALSE(p.aRegistered) << "the overlapped building is still in the registry";
    EXPECT_EQ(rig.world.structures.size(), 1u);
    EXPECT_EQ(p.bAfter.second, p.bAfter.first) << "the new building does not stand whole";
    // A's first cube of width lies west of B's box: from A's floor surface up nothing of it stands there; its slab does
    const int ox = rig.hill.x + 2, oz = rig.hill.y + 2, x0 = ox * kV, z0 = oz * kV, floorY = kGroundTop + 1;
    const glm::ivec3 lo(x0, floorY, z0), hi(x0 + kV - 1, floorY + kWallH + 1, z0 + kHutD + 2 * kEave - 1);
    EXPECT_EQ(rig.solids(lo, hi), 0) << "something of the cleared building stands above its floor surface, west of the new one";
    EXPECT_GT(rig.count({x0 + kEave, floorY - kSlab, z0 + kEave}, {x0 + kV - 1, floorY - 1, z0 + kEave + kHutD - 1}, "Wood"), 0) << "the cleared building's slab is gone (main's rule: it stays)";
}

// A DEFECT, pinned as it stands (the 34th audit: "the reverse - a new eave over an old building's walls - is
// unguarded"). B's footprint is clear of A's box, so nothing is cleared and both stay registered - but B's wide eave
// (6 voxels, 4 voxels higher than A's roof) reaches over A's east wall, and B's EXCAVATION (the canvas box from the
// floor surface up, every solid the canvas does not paint) airs the part of A inside B's box: A is cut and no reply
// says so. DISABLED_: this asserts the CURRENT behaviour - it is not a rule anyone chose. No overlap policy is designed here.
TEST(CanvasPlacerTest, DISABLED_ANewEaveOverAnOldWallCutsTheOldBuildingAndNoReplySaysSo) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    const Pair p = placeTwo(rig, kEave, kEave, kWallH, 6, 6, kWallH + 4, 3, "new eave over an old wall");
    ASSERT_TRUE(p.a.value("success", false)) << p.a.dump().substr(0, 300);
    ASSERT_TRUE(p.b.value("success", false)) << p.b.dump().substr(0, 300);
    EXPECT_EQ(p.cleared, 0u) << "today nothing is cleared (the footprint is clear of the old box)";
    EXPECT_TRUE(p.aRegistered) << "today the old building stays registered";
    EXPECT_EQ(rig.world.structures.size(), 2u);
    EXPECT_LT(p.aAfter.second, p.aBefore.second) << "today the old building loses the cells inside the new canvas box";
    EXPECT_EQ(p.bAfter.second, p.bAfter.first);
    std::printf("[ sink overlap ] new eave over an old wall: the old building lost %zu of its %zu shell cells; the new building's reply says excavated %d, overlaps_cleared %zu\n",
                p.aBefore.second - p.aAfter.second, p.aBefore.first, p.b.value("excavated", -1), p.cleared);
}

// THE OTHER HOLE the audit named - and the editor's town showed (20 buildings reported, 18 standing: a butcher and a
// croft aired by the house on the next lot): the new FLOOR ROW reaches under an old building's wide EAVE, not its
// footprint. The registry now carries each structure's footprint and the test compares footprint with footprint: the
// old building is NOT cleared and stays registered. (Its eave cells inside the new canvas box are still the new
// building's to excavate where it does not paint them - here the two roofs share a row and nothing is lost.)
// RED on the rule as it stood (new footprint against the old WHOLE box): B's reply clears A.
TEST(CanvasPlacerTest, ANewFloorRowUnderAnOldEaveLeavesTheOldBuildingStanding) {
    PlacerRig rig;
    ASSERT_TRUE(rig.setUp(1)) << rig.why;
    // A: slab at canvas 6, eave 6 -> box x 0..35, footprint 6..29. B four cubes east (32), no eave: floor row from 32.
    const Pair p = placeTwo(rig, 6, 6, kWallH, 0, 0, kWallH, 4, "new floor row under an old eave");
    ASSERT_TRUE(p.a.value("success", false)) << p.a.dump().substr(0, 300);
    ASSERT_TRUE(p.b.value("success", false)) << p.b.dump().substr(0, 300);
    EXPECT_EQ(p.cleared, 0u) << "a building was cleared because the new floor row reached under its eave";
    EXPECT_TRUE(p.aRegistered) << "the old building left the registry";
    EXPECT_EQ(rig.world.structures.size(), 2u);
    ASSERT_GT(p.aBefore.first, 0u);
    EXPECT_EQ(p.aAfter.second, p.aAfter.first) << "the old building lost cells of its shell";
    EXPECT_EQ(p.bAfter.second, p.bAfter.first) << "the new building does not stand whole";
    for (const auto& st : rig.world.structures) EXPECT_TRUE(st.hasFoot) << "a registry entry carries no footprint";
}
