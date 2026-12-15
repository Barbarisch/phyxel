#include <array>
#include <set>
#include <tuple>
#include <gtest/gtest.h>

#include "core/ChunkManager.h"
#include "CubeWorldReads.h"   // D4: rig terrain in the switched store
#include "core/StructureBuildService.h"

using namespace Phyxel;
using Core::StructureBuildService;

// ============================================================================
// VEGETATION GATE — a structure must never generate THROUGH a tree (user report
// 2026-08-07: a house built overlapping an existing tree, trunk fused into the
// wall). Default behavior clears the WHOLE tree from the lot (flood from the
// footprint); {"keep_vegetation": true} refuses the build instead.
// This suite pins the REFUSAL side headlessly (it returns before placement,
// same pattern as StructureGroundingTest); the default clearing path runs the
// full place() pipeline and is proven at L4 (build over a live tree, assert
// vegetation_cleared_cells > 0 and no Log/Leaf left in the walls).
// RED before the gate existed: this build sailed through realize/place with the
// tree still standing inside the footprint.
// ============================================================================

namespace {
nlohmann::json croftParams(int x, int z) {
    return {{"schema", "v2"}, {"type", "house"}, {"typology", "croft"},
            {"style", "timber_cottage"},
            {"position", {{"x", x}, {"y", 16}, {"z", z}}},
            {"footprint", nlohmann::json::array({8, 6})},
            {"substructure", "slab"},
            {"stories", nlohmann::json::array({nlohmann::json{{"height", 3}}})}};
}
} // namespace

TEST(VegetationGateTest, KeepVegetationRefusesBuildOverATree) {
    ChunkManager cm;   // headless (StructureGroundingTest pattern)
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    // D4: the terrain is in the switched store and the tree cells answer through the tree-cell hook (F7.14) --
    // today's Chunk (Stone / Log / Leaf cubes) went with D4.
    Phyxel::Testing::CubeWorldReads terrain;
    std::set<std::tuple<int, int, int>> tree;
    // 12x10 stone platform at y=15: world (100..111) x (200..209).
    for (int x = 100; x < 112; ++x)
        for (int z = 200; z < 210; ++z)
            terrain.addCube(glm::ivec3(x, 15, z));
    // A tree ON the platform: 4-cube Log trunk + a 3x3 Leaf canopy layer.
    for (int y = 16; y <= 19; ++y) {
        terrain.addCube(glm::ivec3(106, y, 204));
        tree.insert({106, y, 204});
    }
    int canopyCells = 0;
    for (int x = 105; x <= 107; ++x)
        for (int z = 203; z <= 205; ++z) {
            terrain.addCube(glm::ivec3(x, 20, z));
            tree.insert({x, 20, z});
            ++canopyCells;
        }
    terrain.install(cm);
    cm.setVoxFoundTreeCell([&tree](const glm::ivec3& c) { return tree.count({c.x, c.y, c.z}) > 0; });
    ASSERT_TRUE(cm.hasVoxelAt(glm::ivec3(106, 16, 204))) << "test trunk not visible";

    StructureBuildService::Deps deps;
    deps.chunkManager = &cm;

    // Footprint (104..111) x (202..207) swallows trunk + canopy -> refused, with
    // an honest tree-cell count, and the tree is left standing (nothing placed).
    auto params = croftParams(104, 202);
    params["keep_vegetation"] = true;
    auto res = StructureBuildService::buildV2(params, deps);
    EXPECT_FALSE(res.value("success", false));
    EXPECT_NE(res.value("error", std::string()).find("vegetation"), std::string::npos)
        << res.dump();
    EXPECT_EQ(res.value("vegetation_cells", 0), 4 + canopyCells) << res.dump();
    EXPECT_TRUE(cm.hasVoxelAt(glm::ivec3(106, 18, 204))) << "refused build removed the tree";
    EXPECT_TRUE(cm.hasVoxelAt(glm::ivec3(105, 20, 203))) << "refused build removed canopy";

    // Same build with the footprint clear of the tree -> the gate does not fire.
    // (Positioned fully on the platform but past the canopy: x 100..107 is out of
    // reach only if we shift z; use z 206.. beyond canopy z<=205 minus footprint
    // depth. The 8x6 croft at (104,202) was the overlap case; a build elsewhere
    // on this small platform would still need place() — so we only pin that the
    // ERROR names vegetation, not grounding, proving the gate (not the grounding
    // refusal) rejected the overlap case above.)
    EXPECT_EQ(res.value("error", std::string()).find("ungrounded"), std::string::npos)
        << "grounding, not the vegetation gate, refused the build: " << res.dump();
}

// TreeSystemPlan §3.2 / phase 4 live S3 (2026-12-07): in the SWITCHED world (canvasSink set) the build hands the shell
// over after validate_realized and never runs stagePlace -- so the lot's plants were never felled through their records
// (floraLotClear), and a hazel rooted inside the house regrew through it 100 y later. The sink path must clear the lot
// over the footprint (unless keep_vegetation), and report it.
TEST(VegetationGateTest, TheSwitchedWorldBuildFellsTheLotsPlantsThroughTheRecords) {
    ChunkManager cm;
    cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    Phyxel::Testing::CubeWorldReads terrain;
    for (int x = 100; x < 112; ++x)
        for (int z = 200; z < 210; ++z) terrain.addCube(glm::ivec3(x, 15, z));
    terrain.install(cm);
    std::vector<std::array<int, 4>> calls;
    cm.setFloraLotClear([&calls](int x0, int z0, int x1, int z1) -> int {
        calls.push_back({x0, z0, x1, z1});
        return 3;
    });
    StructureBuildService::Deps deps;
    deps.chunkManager = &cm;
    int sinkCalls = 0;
    deps.canvasSink = [&](const Core::MicroCanvas&, int, int, int, int /*seatBaseEighth (the port)*/) -> nlohmann::json {
        ++sinkCalls;
        return {{"success", true}};
    };
    auto res = StructureBuildService::buildV2(croftParams(102, 202), deps);
    ASSERT_EQ(sinkCalls, 1) << res.dump().substr(0, 400);
    ASSERT_EQ(calls.size(), 1u) << "the switched-world build never cleared the lot's plant records";
    EXPECT_EQ(calls[0], (std::array<int, 4>{102, 202, 109, 207})) << "the lot is the footprint (8 x 6)";
    EXPECT_EQ(res.value("flora_plants_felled", -1), 3) << res.dump().substr(0, 400);

    // keep_vegetation: the records are left alone
    calls.clear();
    auto keep = croftParams(102, 202);
    keep["keep_vegetation"] = true;
    StructureBuildService::buildV2(keep, deps);
    EXPECT_TRUE(calls.empty());

    // audit 2026-12-07 (important): the sink can still REFUSE (no ground under the footprint, an empty canvas, an
    // unknown material) -- a refused build must leave the lot's plant records alone (felled + noRegrow is permanent)
    calls.clear();
    deps.canvasSink = [&](const Core::MicroCanvas&, int, int, int, int /*seatBaseEighth (the port)*/) -> nlohmann::json {
        return {{"success", false}, {"error", "no ground under the footprint"}};
    };
    auto refused = StructureBuildService::buildV2(croftParams(102, 202), deps);
    EXPECT_FALSE(refused.value("success", true)) << refused.dump().substr(0, 300);
    EXPECT_TRUE(calls.empty()) << "a refused build felled the lot's plants";
    EXPECT_FALSE(refused.contains("flora_plants_felled"));
}
