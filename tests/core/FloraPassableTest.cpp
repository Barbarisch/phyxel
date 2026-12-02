// docs/TreeSystemPlan.md phase 2b (§3.10): passable plant matter -- two predicates, not one. Each "collides" consumer
// is tested on its own (physics occupancy, the colliding world reads navigation uses, navigation itself, bodies), and
// "exists" is tested unchanged. Plus the category data and the no-name-prefix grep test.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <regex>
#include <sstream>
#include <string>
#include <vector>

#include "CubeWorldReads.h"
#include "core/ChunkManager.h"
#include "core/MaterialRegistry.h"
#include "core/NavGraph.h"
#include "core/voxfound/BodySim.h"
#include "core/voxfound/Bodies.h"
#include "core/voxfound/Collides.h"
#include "core/voxfound/FractureLab.h"
#include "core/voxfound/OccupancyFromStore.h"
#include "core/voxfound/WorldReads.h"

using namespace Phyxel;
using namespace Phyxel::Core;
using namespace Phyxel::Core::VoxFound;

namespace {
std::string repoRoot() {
    namespace fs = std::filesystem;
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "materials.json") && fs::exists(p / "engine")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
bool loadRegistry() {
    const std::string root = repoRoot();
    return !root.empty() && Core::MaterialRegistry::instance().loadFromJson(root + "/resources/materials.json");
}
const std::vector<std::string> kPalette = {"air", "Stone", "Leaf", "Fern", "Log", "Cactus", "Reed", "TwigBirch",
                                           "enchanted_log"};
uint8_t idOf(const std::string& n) {
    for (size_t i = 0; i < kPalette.size(); ++i)
        if (kPalette[i] == n) return uint8_t(i);
    return 0;
}
}  // namespace

// The data: every plant material declares its category; passable = leaf, twig, herb, fungus, aquatic (§3.10).
TEST(FloraPassable, MaterialsDeclareTheirFloraCategory) {
    ASSERT_TRUE(loadRegistry());
    const std::vector<std::pair<std::string, std::string>> want = {
        {"Log", "wood"}, {"LogBirch", "wood"}, {"LogWeathered", "wood"}, {"enchanted_log", "wood"},
        {"enchanted_bark", "wood"}, {"Leaf", "leaf"}, {"LeafSpruce", "leaf"}, {"Fern", "herb"},
        {"FlowerPurple", "herb"}, {"MushroomCap", "fungus"}, {"Cactus", "succulent"}, {"CactusPad", "succulent"},
        {"Reed", "aquatic"}, {"LilyPad", "aquatic"}, {"Twig", "twig"}, {"TwigEnchanted", "twig"}, {"Stone", ""}};
    for (const auto& [n, c] : want) EXPECT_EQ(floraOf(n), c) << n;
    auto& reg = Core::MaterialRegistry::instance();
    for (const char* n : {"Leaf", "Fern", "Reed", "MushroomStem", "Twig"}) EXPECT_TRUE(reg.getMaterial(n)->passable()) << n;
    for (const char* n : {"Log", "enchanted_log", "LogWeathered", "Cactus", "CactusPad", "Stone"})
        EXPECT_FALSE(reg.getMaterial(n)->passable()) << n;
    // a twig is drawn with its bark: it reuses the log's texture layers (no layers of its own)
    const auto* twig = reg.getMaterial("TwigBirch");
    const auto* log = reg.getMaterial("LogBirch");
    ASSERT_TRUE(twig && log);
    EXPECT_EQ(twig->atlasIndices, log->atlasIndices);
    EXPECT_TRUE(isFloraWood("enchanted_log")) << "chopping an enchanted oak must yield wood (§7.3)";
    EXPECT_TRUE(isFloraWood("TwigBirch"));
    EXPECT_TRUE(isFloraLeaf("LeafAutumn"));
    EXPECT_FALSE(isFlora("glow_green")) << "glow_* are general emissive materials (structures use them)";
}

TEST(FloraPassable, CollidesTableFollowsTheCategory) {
    ASSERT_TRUE(loadRegistry());
    const std::vector<uint8_t> t = collidesTable(kPalette);
    const std::vector<uint8_t> want = {0, 1, 0, 0, 1, 1, 0, 0, 1};
    EXPECT_EQ(t, want);
}

namespace {
// one chunk's store: block (0,0,0) all Leaf, (1,0,0) all Stone, (2,0,0) half Leaf / half Stone (by y)
BlockStore leafStoneStore() {
    BlockStore s{glm::ivec3(WorldReads::kChunkVoxels)};
    s.fillBlock({0, 0, 0}, idOf("Leaf"));
    s.fillBlock({1, 0, 0}, idOf("Stone"));
    for (int x = 16; x < 24; ++x)
        for (int y = 0; y < 8; ++y)
            for (int z = 0; z < 8; ++z) s.set({x, y, z}, y < 4 ? idOf("Stone") : idOf("Leaf"));
    return s;
}
}  // namespace

// Physics occupancy (OccupancyFromStore -> the character's grounding, SpawnGate, CPU overlap tests): a uniform leaf
// block emits no box; a mixed block emits only its colliding voxels.
TEST(FloraPassable, PhysicsOccupancyEmitsNoBoxForPassableMatter) {
    ASSERT_TRUE(loadRegistry());
    const BlockStore s = leafStoneStore();
    const std::vector<uint8_t> col = collidesTable(kPalette);
    double vol = 0;
    int leafBoxes = 0;
    storeBoxes(s, glm::ivec3(0), glm::vec3(0.0f), glm::vec3(3.0f, 0.99f, 0.99f), [&](glm::vec3 lo, glm::vec3 hi) {
        vol += double(hi.x - lo.x) * (hi.y - lo.y) * (hi.z - lo.z);
        if (hi.x <= 1.0f + 1e-4f) ++leafBoxes;                 // inside the all-leaf block
        if (lo.x >= 2.0f - 1e-4f && hi.y > 0.5f + 1e-4f) ++leafBoxes;   // the leaf half of the mixed block
    }, &col);
    EXPECT_EQ(leafBoxes, 0) << "leaves emitted collision boxes";
    EXPECT_NEAR(vol, 1.0 + 0.5, 1e-6) << "the stone block + the stone half of the mixed block";
}

// The colliding world reads (what navigation reads through ChunkManager): a block full of leaves is EMPTY there and
// still EXISTS for raycasts / picking / the light occupancy.
TEST(FloraPassable, WorldReadsCollideOnlyWhereSolid) {
    ASSERT_TRUE(loadRegistry());
    BlockStore s = leafStoneStore();
    WorldReads r([&](glm::ivec3 c) { return c == glm::ivec3(0) ? &s : nullptr; }, {glm::ivec3(0)});
    r.setCollides(collidesTable(kPalette));
    EXPECT_EQ(r.typeAt({0, 0, 0}), VoxelLocation::CUBE) << "exists: unchanged";
    EXPECT_TRUE(r.hasVoxelAt({0, 0, 0})) << "exists: a raycast / pick still finds the leaves";
    EXPECT_TRUE(r.occupiedMicro({4, 4, 4})) << "exists: the light occupancy still marks leaves";
    EXPECT_EQ(r.collidesTypeAt({0, 0, 0}), VoxelLocation::EMPTY) << "a block full of leaves is Empty for navigation";
    EXPECT_EQ(r.collidesTypeAt({1, 0, 0}), VoxelLocation::CUBE);
    EXPECT_EQ(r.collidesTypeAt({2, 0, 0}), VoxelLocation::SUBDIVIDED);
    EXPECT_FALSE(r.collidesMicro({4, 4, 4}));
    EXPECT_TRUE(r.collidesMicro({13, 4, 4}));
    EXPECT_FALSE(r.collidesVoxel({4, 4, 4}));
    EXPECT_TRUE(r.collidesVoxel({10, 4, 4}));
}

namespace {
// Rig F (navigation, L2): ground of stone cubes at y = 15 over chunk (0,0,0); a hedge of LEAF cubes across x = 10
// (y 16..18, every z), with a LOG trunk column at z = 8 inside it, and a stone PILLAR wall across x = 20 except one
// gap at z = 24. Prediction: the path from x 5 to x 15 crosses the hedge (passable) but never the trunk cell; the
// path from x 15 to x 25 goes through the pillar wall's gap only.
struct HedgeWorld {
    Phyxel::Testing::CubeWorldReads terrain;
    ChunkManager cm;
    HedgeWorld() {
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z) terrain.addCube(glm::ivec3(x, 15, z), idOf("Stone"));
        for (int z = 0; z < 32; ++z)
            for (int y = 16; y <= 18; ++y) {
                terrain.addCube(glm::ivec3(10, y, z), z == 8 ? idOf("Log") : idOf("Leaf"));
                if (z != 24) terrain.addCube(glm::ivec3(20, y, z), idOf("Stone"));
            }
        terrain.setCollides(collidesTable(kPalette));
        terrain.install(cm);
    }
};
}  // namespace

TEST(FloraPassable, NavigationPathsThroughLeavesAndAroundTheTrunk) {
    ASSERT_TRUE(loadRegistry());
    for (bool withTable : {true, false}) {   // false: the control -- every non-air voxel collides (today's rule)
        HedgeWorld w;
        if (!withTable) w.terrain.setCollides({});
        NavGraph g(&w.cm);   // with the switched reads installed, buildRegion runs at 1/8 m (F7.22): the live path
        NavAgentProfile agent;
        g.buildRegion({0, 0}, {31, 31}, agent);
        const auto through = g.findPath(glm::vec3(5.5f, 16.0f, 8.5f), glm::vec3(15.5f, 16.0f, 8.5f), agent);
        if (!withTable) {
            EXPECT_FALSE(through.found) << "control: a solid hedge must block (else the rig cannot detect passability)";
            continue;
        }
        ASSERT_TRUE(through.found) << "no path through the leaf hedge";
        bool crossesHedge = false, inTrunk = false;
        for (const auto& n : through.nodes) {
            crossesHedge |= n.x == 10;
            inTrunk |= n.x == 10 && n.z == 8;
        }
        EXPECT_TRUE(crossesHedge);
        EXPECT_FALSE(inTrunk) << "the path went through the trunk";
        const auto wall = g.findPath(glm::vec3(15.5f, 16.0f, 4.5f), glm::vec3(25.5f, 16.0f, 4.5f), agent);
        ASSERT_TRUE(wall.found);
        for (const auto& n : wall.nodes) {
            if (n.x == 20) { EXPECT_EQ(n.z, 24) << "crossed the stone wall outside its gap"; }
        }
    }
}

// Bodies (§3.10): a body falls through the WORLD's leaves (a felled tree does not snag on a neighbour's crown); the
// control (the same layer made solid) holds it up.
TEST(FloraPassable, BodiesFallThroughWorldLeaves) {
    for (bool passable : {true, false}) {
        auto mats = labMaterials();
        FractureMaterial leaf;
        leaf.name = "Leaf";
        leaf.density = 300.0f;
        leaf.passable = passable;
        mats.push_back(leaf);
        const uint8_t leafId = uint8_t(mats.size() - 1);
        VoxelGrid w;
        w.resize({32, 32, 32});
        w.voxelM = 0.125f;
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z)
                for (int y = 8; y < 12; ++y) w.set({x, y, z}, leafId);   // a leaf layer 1.0 .. 1.5 m up
        BodySimRef sim(w, mats);
        ASSERT_TRUE(sim.implemented());
        // a free 4^3 stone box at y 20 (2.5 m): built as in VoxFoundBodySimTest
        VoxelGrid g;
        g.resize({32, 32, 32});
        g.voxelM = 0.125f;
        for (int x = 0; x < 4; ++x)
            for (int y = 0; y < 4; ++y)
                for (int z = 0; z < 4; ++z) g.set(glm::ivec3(14 + x, 20 + y, 14 + z), kStone);
        const Hit hit{glm::vec3(14, 20, 14) + 0.5f, {0, 0, 1}, 0.0f, 1, 0.0f};
        const FractureResult fr = fractureReference(g, hit, mats);
        const Extraction ex = extractBodies(g, fr, hit, mats);
        ASSERT_EQ(ex.bodies.size(), 1u);
        sim.add(ex.bodies[0]);
        for (int n = 0; n < 240; ++n) sim.step();
        const double y = sim.bodies()[0].pos.y;   // the centre: 0.25 m above whatever holds it
        if (passable) {
            EXPECT_LT(y, 0.5) << "the body snagged on passable leaves (y " << y << ")";
        } else {
            EXPECT_GT(y, 1.5) << "control: solid leaves must hold the body (y " << y << ")";
        }
    }
}

namespace {
// The plant-name-prefix test pattern (§3.10): prefix / substring helpers with a plant-family literal (the receiver may be
// any expression: `n`, `m.name`, `palette[m]`), compare(pos, len, "Log"), and equality with a plant-family name.
std::regex prefixGrepRegex() {
    // audit #7: also substring helpers (`has(n, "Log")`), equality with a plant-family name, and every plant family
    return std::regex(
        R"((rfind|starts_with|find|has|compare)\(\s*([\w.\[\]>()-]+\s*,\s*)?(\d+\s*,\s*\d+\s*,\s*)?"(Log|Leaf|Twig|Fern|Reed|Mushroom|Cactus)[A-Za-z]*"\s*(,\s*0u?\s*)?\))"
        R"(|[!=]=\s*"(Leaf|Twig|Log)[A-Z][A-Za-z]*")");
}
}  // namespace

// §3.10: plants are identified by their CATEGORY, never by a material-name prefix. Greps the engine and editor sources.
TEST(FloraPassable, NoMaterialNamePrefixTests) {
    namespace fs = std::filesystem;
    const std::string root = repoRoot();
    ASSERT_FALSE(root.empty());
    const std::regex bad = prefixGrepRegex();
    std::string hits;
    int files = 0;
    for (const char* dir : {"engine/src", "engine/include", "editor/src", "editor/include"}) {
        if (!fs::exists(fs::path(root) / dir)) continue;
        for (const auto& e : fs::recursive_directory_iterator(fs::path(root) / dir)) {
            const auto ext = e.path().extension().string();
            if (ext != ".cpp" && ext != ".h" && ext != ".hpp") continue;
            if (e.path().string().find("deprecated") != std::string::npos) continue;
            ++files;
            std::ifstream f(e.path());
            std::string line;
            for (int ln = 1; std::getline(f, line); ++ln)
                if (std::regex_search(line, bad))
                    hits += fs::relative(e.path(), root).string() + ":" + std::to_string(ln) + "  " + line + "\n";
        }
    }
    EXPECT_GT(files, 100);
    EXPECT_TRUE(hits.empty()) << "material-name prefix tests (use Core::VoxFound::floraOf / isFloraWood / isFlora):\n"
                              << hits;
}


// ======================================================================================= phase-2b solution-audit tests
// Audit #1: the graph NPCs WALK (NPCManager's, through the shared liveNavCellFill / liveNavMicro) paths through the leaf
// hedge and around the trunk -- the reads production uses, not a constructor nothing calls.
TEST(FloraPassable, LiveNpcNavReadsPathThroughLeaves) {
    ASSERT_TRUE(loadRegistry());
    HedgeWorld w;
    std::unique_ptr<NavGraph> g;
    g = std::make_unique<NavGraph>(liveNavCellFill(&w.cm, [](const glm::ivec3&) { return 0; }),
                                   liveNavMicro(&w.cm, [&g] { return g ? g->cellsPerM() : NavGraph::MICRO; },
                                                [](const glm::ivec3&) { return false; }));
    g->setCellsPerM(8);   // NPCManager's setting on the switched world
    NavAgentProfile agent;
    g->buildRegion({0, 0}, {31, 31}, agent);
    const auto r = g->findPath(glm::vec3(5.5f, 16.0f, 8.5f), glm::vec3(15.5f, 16.0f, 8.5f), agent);
    ASSERT_TRUE(r.found) << "the live NPC graph found no path through the leaf hedge";
    bool crosses = false, trunk = false;
    for (const auto& n : r.nodes) {
        crosses |= n.x == 10;
        trunk |= n.x == 10 && n.z == 8;
    }
    EXPECT_TRUE(crosses);
    EXPECT_FALSE(trunk);
}

// Audit #2: the walkability probes (settlement gate, doorsteps, /api/walk/probe) read what collides -- a leaf is not an
// obstacle and not ground; stone is both.
TEST(FloraPassable, WalkProbesReadWhatCollides) {
    ASSERT_TRUE(loadRegistry());
    HedgeWorld w;
    // micro (1/9 m) cells inside the hedge's leaf cube (10, 17, 3) and the stone ground cube (10, 15, 3)
    EXPECT_FALSE(w.cm.walkOccupiedMicro({10 * 9 + 4, 17 * 9 + 4, 3 * 9 + 4})) << "a leaf blocked the walk probe";
    EXPECT_TRUE(w.cm.walkOccupiedMicro({10 * 9 + 4, 15 * 9 + 4, 3 * 9 + 4}));
    EXPECT_TRUE(w.cm.occupiedMicro({10 * 9 + 4, 17 * 9 + 4, 3 * 9 + 4})) << "exists: the leaf is still there";
}

// Audit #4: tree matter is trees and shrubs (wood, twig, leaf) -- ground cover and cacti are not (structure seating
// and the vegetation flood keep the old Log* / Leaf* meaning, by category).
TEST(FloraPassable, TreeMatterIsTreesAndShrubsOnly) {
    ASSERT_TRUE(loadRegistry());
    for (const char* n : {"Log", "enchanted_log", "TwigBirch", "Leaf", "LeafAutumn", "LogWeathered"})
        EXPECT_TRUE(isTreeMatter(n)) << n;
    for (const char* n : {"Fern", "FlowerPurple", "MushroomCap", "Reed", "Cactus", "Stone", "Grass"})
        EXPECT_FALSE(isTreeMatter(n)) << n;
}

// Audit #10: a material added at RUNTIME with textureOf takes its target's layers (it used to get materialID*6 slots
// that no atlas layer backs).
TEST(FloraPassable, RuntimeAliasTakesItsTargetsLayers) {
    ASSERT_TRUE(loadRegistry());
    auto& reg = Core::MaterialRegistry::instance();
    Core::MaterialDef d;
    d.name = "TestTwigRuntimeAlias";
    d.category = "material";
    d.flora = "twig";
    d.textureOf = "LogSpruce";
    reg.removeMaterial(d.name);
    ASSERT_GE(reg.addMaterial(d), 0);
    const auto* a = reg.getMaterial(d.name);
    const auto* t = reg.getMaterial("LogSpruce");
    ASSERT_TRUE(a && t);
    EXPECT_EQ(a->atlasIndices, t->atlasIndices);
    reg.removeMaterial(d.name);
}

// Audit #9: the enchanted twig glows like the bark it is drawn with (its masked emission feeds the point lights).
TEST(FloraPassable, EnchantedTwigKeepsItsGlow) {
    ASSERT_TRUE(loadRegistry());
    auto& reg = Core::MaterialRegistry::instance();
    const auto* tw = reg.getMaterial("TwigEnchanted");
    const auto* bk = reg.getMaterial("enchanted_bark");
    ASSERT_TRUE(tw && bk);
    EXPECT_GT(bk->emissiveStrength, 0.0f);
    EXPECT_EQ(tw->emissiveStrength, bk->emissiveStrength);
    EXPECT_EQ(tw->emissiveThreshold, bk->emissiveThreshold);
}

// ======================================================================================= phase-2b second-audit tests
#include "ai/TacticalSpace.h"
#include <chrono>

// Audit-2 #2: standing / ground reads take what COLLIDES -- an NPC's tactical ground under a leaf hedge is the stone.
TEST(FloraPassable, TacticalGroundIsUnderTheLeaves) {
    ASSERT_TRUE(loadRegistry());
    HedgeWorld w;   // stone top at y 16; leaf cubes y 16..18 at x 10 (z != 8)
    EXPECT_FLOAT_EQ(Phyxel::AI::TacticalSpace::groundHeight(w.cm, 10.5f, 3.5f, 20.5f), 16.0f)
        << "the hedge's leaves were taken as ground";
    EXPECT_TRUE(Phyxel::AI::TacticalSpace::isStandable(w.cm, glm::vec3(10.5f, 16.0f, 3.5f), 1.8f))
        << "standing inside the hedge (passable leaves) was refused";
    EXPECT_FALSE(Phyxel::AI::TacticalSpace::isStandable(w.cm, glm::vec3(10.5f, 16.0f, 8.5f), 1.8f))
        << "control: inside the trunk column is not standable";
}

// Audit-2 #1: the prefix grep's own detection, shown on sample lines (red first), and its exact-name pass-through.
TEST(FloraPassable, PrefixGrepCatchesTheForms) {
    const std::regex bad = prefixGrepRegex();
    for (const char* s : {"x.rfind(\"Log\", 0) == 0", "has(n, \"Log\")", "has(m.name, \"Leaf\")",
                          "has(palette[m], \"LeafBirch\")", "s.compare(0, 3, \"Log\") == 0", "n.rfind(\"Leaf\", 0u)",
                          "name == \"LeafAutumn\"", "starts_with(\"Twig\")"})
        EXPECT_TRUE(std::regex_search(std::string(s), bad)) << "missed: " << s;
    for (const char* s : {"LOG_INFO(\"Log\", \"x\")", "\"Logger\"", "materials[\"Leaf\"]"})
        EXPECT_FALSE(std::regex_search(std::string(s), bad)) << "false positive: " << s;
}

// Audit-2 #3: the colliding reads do not make navigation builds slow: building the Rig F-like hedge world's graph with
// the collides table costs <= 2x building it with the plain "exists" reads (min of 3 each, same thread).
TEST(FloraPassable, CollidingNavBuildCostIsBounded) {
    ASSERT_TRUE(loadRegistry());
    auto timeBuild = [](bool table) {
        double best = 1e30;
        for (int r = 0; r < 3; ++r) {
            HedgeWorld w;
            if (!table) w.terrain.setCollides({});
            NavGraph g(&w.cm);
            NavAgentProfile agent;
            const auto t0 = std::chrono::steady_clock::now();
            g.buildRegion({0, 0}, {31, 31}, agent, 1);
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
        }
        return best;
    };
    const double plain = timeBuild(false), withTable = timeBuild(true);
    std::printf("[nav build] exists reads %.2f ms, colliding reads %.2f ms (%.2fx)\n", plain, withTable, withTable / plain);
    EXPECT_LE(withTable, 2.0 * plain + 1.0);
}
