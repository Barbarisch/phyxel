// game.json "heightfield" structures: authored 1/8 m terrain + graded roads (core/voxfound/Heightfield.h).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <tuple>

#include "core/GameDefinitionLoader.h"
#include "core/voxfound/Heightfield.h"

using namespace Phyxel::Core::VoxFound;
using nlohmann::json;
namespace fs = std::filesystem;

namespace {

const std::map<std::string, int> kMats = {{"Grass", 1}, {"Dirt", 2}, {"Stone", 3}, {"Cobblestone", 4}, {"Gravel", 5}};

int mat(const std::string& n, std::string* err) {
    auto it = kMats.find(n);
    if (it == kMats.end()) { if (err) *err = "unknown material"; return -1; }
    return it->second;
}

using Cells = std::map<std::tuple<int, int, int>, int>;

Cells run(const json& j, const std::vector<fs::path>& dirs = {}, std::string* errOut = nullptr) {
    HeightfieldSpec s;
    std::string e = parseHeightfield(j, dirs, s);
    Cells c;
    if (e.empty())
        e = heightfieldCells(s, mat, [&](glm::ivec3 p, uint8_t m) { c[{p.x, p.y, p.z}] = m; });
    if (errOut) *errOut = e;
    else EXPECT_EQ(e, "");
    return c;
}

json base() {
    return {{"type", "heightfield"}, {"units", "voxel"}, {"origin", {{"x", 10}, {"z", -4}}}, {"size", {2, 1}},
            {"base_y", 0}, {"heights", {4, 2}},
            {"layers", {{{"material", "Grass"}, {"depth", 1}}, {{"material", "Dirt"}, {"depth", 2}}}}, {"fill", "Stone"}};
}

}  // namespace

TEST(Heightfield, LayersRunFromTheSurfaceDownThenTheFill) {
    const Cells c = run(base());
    ASSERT_EQ(c.size(), 6u);   // 4 + 2 voxels
    EXPECT_EQ(c.at({10, 3, -4}), 1);   // surface: Grass
    EXPECT_EQ(c.at({10, 2, -4}), 2);
    EXPECT_EQ(c.at({10, 1, -4}), 2);
    EXPECT_EQ(c.at({10, 0, -4}), 3);   // below the layers: the fill
    EXPECT_EQ(c.at({11, 1, -4}), 1);   // origin x + 1 = the second sample
    EXPECT_EQ(c.at({11, 0, -4}), 2);
    EXPECT_EQ(c.count({10, 4, -4}), 0u);   // nothing above the top
}

TEST(Heightfield, MaterialMapRepavesTheTopLayerAndClearAboveCutsAGrade) {
    json j = base();
    j["material_palette"] = {"Cobblestone"};
    j["material_map"] = {0, 1};
    j["clear_above"] = 3;
    const Cells c = run(j);
    EXPECT_EQ(c.at({10, 3, -4}), 1);   // map 0: the layers
    EXPECT_EQ(c.at({11, 1, -4}), 4);   // map 1: the road replaces the top layer (depth 1)...
    EXPECT_EQ(c.at({11, 0, -4}), 2);   // ...and only the top layer
    for (int y = 2; y < 5; ++y) EXPECT_EQ(c.at({11, y, -4}), 0) << y;   // air above the road
    for (int y = 4; y < 7; ++y) EXPECT_EQ(c.at({10, y, -4}), 0) << y;
    EXPECT_EQ(c.count({11, 5, -4}), 0u);
}

TEST(Heightfield, CellSizeCoversColumnsAndNullIsNoColumn) {
    json j = base();
    j["cell"] = 2;
    j["heights"] = {3, nullptr};
    HeightfieldSpec s;
    ASSERT_EQ(parseHeightfield(j, {}, s), "");
    EXPECT_EQ(heightfieldCellCount(s), 3u * 4u);
    const Cells c = run(j);
    EXPECT_EQ(c.size(), 12u);
    for (int x = 10; x < 12; ++x)
        for (int z = -4; z < -2; ++z) EXPECT_EQ(c.at({x, 2, z}), 1);
    EXPECT_EQ(c.count({12, 0, -4}), 0u);   // the null sample's columns are untouched
}

TEST(Heightfield, BinaryFilesWithScaleOffsetAndNoData) {
    const fs::path dir = fs::temp_directory_path() / "phyxel_heightfield_test";
    fs::create_directories(dir / "terrain");
    {
        std::ofstream h(dir / "terrain" / "h.r16", std::ios::binary);
        const uint16_t v[3] = {2, 65535, 1};
        h.write(reinterpret_cast<const char*>(v), sizeof(v));
        std::ofstream m(dir / "terrain" / "m.r8", std::ios::binary);
        const uint8_t mm[3] = {2, 0, 0};
        m.write(reinterpret_cast<const char*>(mm), sizeof(mm));
    }
    json j = base();
    j.erase("heights");
    j["size"] = {3, 1};
    j["heights_file"] = "terrain/h.r16";
    j["height_scale"] = 2;
    j["height_offset"] = 1;
    j["material_palette"] = {"Cobblestone", "Gravel"};
    j["material_map_file"] = "terrain/m.r8";
    HeightfieldSpec s;
    ASSERT_EQ(parseHeightfield(j, {dir / "missing", dir}, s), "");   // the first base dir that has the file
    ASSERT_EQ(s.sources.size(), 2u);
    EXPECT_EQ(s.tops[0], 5);   // 1 + 2*2
    EXPECT_EQ(s.tops[1], HeightfieldSpec::kNoColumn);
    EXPECT_EQ(s.tops[2], 3);
    const Cells c = run(j, {dir});
    EXPECT_EQ(c.size(), 8u);
    EXPECT_EQ(c.at({10, 4, -4}), 5);   // map 2 = Gravel on the surface
    EXPECT_EQ(c.at({12, 2, -4}), 1);
    fs::remove_all(dir);
}

TEST(Heightfield, RefusesWithTheReason) {
    std::string e;
    auto refuse = [&](json j, const std::string& want) {
        run(j, {}, &e);
        EXPECT_NE(e.find(want), std::string::npos) << "got: " << e;
    };
    json j = base();
    j.erase("units");
    refuse(j, "\"units\": \"voxel\" is required");
    j = base(); j["units"] = "cube";
    refuse(j, "\"units\": \"voxel\" is required");
    j = base(); j["heights"] = {1, 2, 3};
    refuse(j, "w*d = 2 values (has 3)");
    j = base(); j["material_palette"] = {"Cobblestone"}; j["material_map"] = {0, 2};
    refuse(j, "outside 0..1");
    j = base(); j["material_map"] = {0, 1};
    refuse(j, "needs material_palette");
    j = base(); j["layers"][0]["material"] = "grass";
    refuse(j, "material 'grass'");
    j = base(); j["heights_file"] = "nope.r16";
    refuse(j, "exactly one of heights / heights_file");
    j = base(); j.erase("heights"); j["heights_file"] = "nope.r16";
    refuse(j, "file not found: nope.r16");
    j = base(); j.erase("base_y");
    refuse(j, "missing base_y");
    // SolidTiledTerrain T1: placement is a field (whole blocks), so the cap is on volume (8 G cells), not 32 M.
    j = base(); j["size"] = {1024, 1024}; j["heights"] = json(std::vector<int>(1024 * 1024, 9000));
    refuse(j, "over the 8,589,934,592 limit");
}

TEST(Heightfield, TheSameEntryGivesTheSameCells) {
    json j = base();
    j["size"] = {16, 9};
    std::vector<int> h(16 * 9);
    for (size_t i = 0; i < h.size(); ++i) h[i] = int((i * 7919) % 23);
    j["heights"] = h;
    j["cell"] = 3;
    j["clear_above"] = 2;
    EXPECT_EQ(run(j), run(j));
}

// Feedback 2026-12-20 (skytest): a field outside world.from/to passed validation, then was refused whole at load and
// the player fell through the missing ground. Validation now names the field's span and the region.
TEST(Heightfield, ValidationRefusesAFieldOutsideTheDeclaredRegion) {
    json hf = base();
    hf["origin"] = {{"x", 1020}, {"z", 1509}};
    hf["size"] = {2, 1};
    hf["base_y"] = 410;
    json def = {{"name", "t"}, {"world", {{"type", "Flat"}, {"from", {4, 1, 5}}, {"to", {4, 1, 5}}}},
                {"structures", json::array({hf})}};
    auto [ok, err] = Phyxel::Core::GameDefinitionLoader::validate(def);
    EXPECT_FALSE(ok);
    EXPECT_NE(err.find("outside the editable region world.from/to declares"), std::string::npos) << err;
    EXPECT_NE(err.find("z [1509, 1509]"), std::string::npos) << err;
    def["world"]["to"] = {4, 1, 6};   // chunk z 6 = voxels 1536..1791 covers it
    def["world"]["from"] = {3, 1, 5};
    auto [ok2, err2] = Phyxel::Core::GameDefinitionLoader::validate(def);
    EXPECT_TRUE(ok2) << err2;
}

TEST(Heightfield, VoxelBoxCoversTheTallestColumn) {
    HeightfieldSpec s;
    ASSERT_EQ(parseHeightfield(base(), {}, s), "");
    glm::ivec3 lo, hi;
    ASSERT_TRUE(heightfieldVoxelBox(s, lo, hi));
    EXPECT_EQ(lo, glm::ivec3(10, 0, -4));
    EXPECT_EQ(hi, glm::ivec3(11, 3, -4));   // tops 4 and 2 are exclusive
}
