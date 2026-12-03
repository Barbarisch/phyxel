// docs/TreeSystemPlan.md §3.1 (phase 3.3): the player-edit layer (@gen) and the one composition point.
//   - the grep test: no encodeV3 / decodeV3 call outside encodeEditLayer / composeChunk (and the codec's definitions);
//   - legacy blobs unchanged: a full-snapshot blob composes to exactly its old meaning;
//   - equality (b) (§7.1): a growth advance where one chunk of a straddling tree has been edited -- the saved chunk,
//     composed at the new G, equals the region generated whole at the new G with the same edit. CONTROL: today's
//     full-snapshot save freezes the tree at the old G (it must NOT equal).

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <regex>
#include <sstream>
#include <string>

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/voxfound/FloraSpecies.h"
#include "core/voxfound/StorageLab.h"

using namespace Phyxel;
using namespace Phyxel::Core::VoxFound;
namespace fs = std::filesystem;

namespace {
std::string repoRootE() {
    for (fs::path p = fs::current_path(); !p.empty(); p = p.parent_path()) {
        if (fs::exists(p / "resources" / "tree_growth.json")) return p.string();
        if (p == p.parent_path()) break;
    }
    return {};
}
std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
/// [begin, end) of the function whose definition starts with `head` (its body ends at the first "\n}\n" after it)
/// the codec writes palette entry 0 (air) as "": compare material NAMES with air normalized
std::string nm(const std::string& n) { return n.empty() ? "air" : n; }
std::pair<size_t, size_t> spanOf(const std::string& text, const std::string& head) {
    const size_t b = text.find(head);
    if (b == std::string::npos) return {0, 0};
    const size_t e = text.find("\n}\n", b);
    return {b, e == std::string::npos ? text.size() : e};
}
}  // namespace

TEST(FloraEditLayer, NoCodecCallOutsideTheCompositionPair) {
    const std::string root = repoRootE();
    ASSERT_FALSE(root.empty());
    const std::regex call(R"((encodeV3|decodeV3)\s*\()");
    std::string bad;
    size_t scanned = 0;
    for (const char* dir : {"engine", "editor"})
        for (const auto& e : fs::recursive_directory_iterator(fs::path(root) / dir)) {
            if (!e.is_regular_file()) continue;
            const auto ext = e.path().extension().string();
            if (ext != ".cpp" && ext != ".h") continue;
            if (e.path().string().find("deprecated") != std::string::npos) continue;
            ++scanned;
            const std::string text = slurp(e.path());
            const bool lab = e.path().filename() == "StorageLab.cpp";
            const bool hdr = e.path().filename() == "StorageLab.h";
            const auto enc = spanOf(text, "std::vector<uint8_t> encodeEditLayer(");
            const auto cmp = spanOf(text, "bool composeChunk(");
            for (auto it = std::sregex_iterator(text.begin(), text.end(), call); it != std::sregex_iterator(); ++it) {
                const size_t at = size_t(it->position());
                const size_t lineStart = text.rfind('\n', at) + 1;
                const std::string line = text.substr(lineStart, text.find('\n', at) - lineStart);
                if (line.find("//") != std::string::npos && line.find("//") < at - lineStart) continue;   // a comment
                const bool definition = (lab || hdr) && (line.find("BlockStore::encodeV3(") != std::string::npos ||
                                                          line.find("BlockStore::decodeV3(") != std::string::npos ||
                                                          (hdr && (line.find("encodeV3(const") != std::string::npos ||
                                                                   line.find("decodeV3(const") != std::string::npos)));
                const bool inPair = lab && ((at >= enc.first && at < enc.second) || (at >= cmp.first && at < cmp.second));
                if (definition || inPair) continue;
                bad += e.path().filename().string() + ": " + line + "\n";
            }
        }
    EXPECT_GT(scanned, 100u);
    EXPECT_TRUE(bad.empty()) << "codec calls outside encodeEditLayer / composeChunk:\n" << bad;
}

TEST(FloraEditLayer, LegacyBlobsComposeToTheirOldMeaning) {
    BlockStore s(glm::ivec3(64));
    for (int x = 0; x < 64; ++x)
        for (int z = 0; z < 64; ++z)
            for (int y = 0; y < 20 + (x * 7 + z * 3) % 9; ++y) s.set({x, y, z}, uint8_t(1 + (x + y + z) % 3));
    s.collapse();
    const std::vector<std::string> pal{"air", "Dirt", "Stone", "Log"};
    const std::vector<uint8_t> legacy = encodeEditLayer(s, nullptr, pal);   // a full snapshot = today's blob
    BlockStore other(glm::ivec3(64));   // any base: a legacy blob ignores it
    other.set({1, 1, 1}, 2);
    const BlockStore* bases[] = {nullptr, &other};
    for (const BlockStore* base : bases) {
        BlockStore out;
        std::vector<std::string> names;
        ASSERT_TRUE(composeChunk(legacy.data(), legacy.size(), base, pal, out, names));
        ASSERT_EQ(out.dim(), s.dim());
        size_t diff = 0;
        for (int x = 0; x < 64; ++x)
            for (int y = 0; y < 64; ++y)
                for (int z = 0; z < 64; ++z) diff += nm(names[out.at({x, y, z})]) != nm(pal[s.at({x, y, z})]);
        EXPECT_EQ(diff, 0u);
    }
}

TEST(FloraEditLayer, EditLayerRoundTripsAndIsSmall) {
    BlockStore base(glm::ivec3(64));
    for (int x = 0; x < 64; ++x)
        for (int z = 0; z < 64; ++z)
            for (int y = 0; y < 30; ++y) base.set({x, y, z}, uint8_t(y < 25 ? 2 : 1));
    base.collapse();
    BlockStore cur = base;
    for (int x = 10; x < 18; ++x)
        for (int y = 22; y < 30; ++y)
            for (int z = 4; z < 9; ++z) cur.set({x, y, z}, 0);   // a dug hole
    cur.set({40, 30, 40}, 3);                                   // a placed log
    const std::vector<std::string> pal{"air", "Dirt", "Stone", "Log"};
    const auto layer = encodeEditLayer(cur, &base, pal);
    const auto full = encodeEditLayer(cur, nullptr, pal);
    ASSERT_FALSE(layer.empty());
    BlockStore out;
    std::vector<std::string> names;
    ASSERT_TRUE(composeChunk(layer.data(), layer.size(), &base, pal, out, names));
    size_t diff = 0;
    for (int x = 0; x < 64; ++x)
        for (int y = 0; y < 64; ++y)
            for (int z = 0; z < 64; ++z) diff += nm(names[out.at({x, y, z})]) != nm(pal[cur.at({x, y, z})]);
    EXPECT_EQ(diff, 0u);
    BlockStore noBase;
    std::vector<std::string> n2;
    std::string err;
    EXPECT_FALSE(composeChunk(layer.data(), layer.size(), nullptr, pal, noBase, n2, &err)) << "a layer needs its base";
    for (const auto& n : names) EXPECT_NE(n, kGenSentinel) << "the sentinel never survives into a palette";
    std::printf("[edit layer] layer %zu B, full snapshot %zu B\n", layer.size(), full.size());
}

TEST(FloraEditLayer, GrowthAdvanceOverAnEditedChunkOfAStraddlingTree) {
    const std::string root = repoRootE();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    // a live forge tree within 3 m of the chunk border x = 256 * 32 (it straddles chunks 255 | 256)
    const int border = 256 * kChunkM;
    WorldGenerator::FloraPlacement tree;
    for (const auto& p : gen.planFlora(border - 3, 0, border + 3, 40 * kChunkM, 0)) {
        const FloraSpecies* s = gen.floraSpecies()->find(p.species);
        PlantLife l;
        if (s && s->form == GrowthForm::Tree && gen.floraLifeOf(p, l) && l.state == LifeState::Alive && l.age < 0.5 * s->maxLifespanYr) {
            tree = p;
            break;
        }
    }
    ASSERT_FALSE(tree.species.empty()) << "no young-enough forge tree on the chunk border";
    const int cz = tree.worldZ >= 0 ? tree.worldZ / kChunkM : -((-tree.worldZ + kChunkM - 1) / kChunkM);
    const int cy = int(std::floor(gen.sampleSurface(tree.worldX, tree.worldZ).bedHeight / kChunkM));
    const glm::ivec3 A(255, cy, cz);   // the edited chunk (west of the border)
    auto edit = [&](BlockStore& s) {   // the player's edit: a dug 2 m pit in A's far corner, away from the tree
        for (int x = 8; x < 24; ++x)
            for (int z = (tree.worldZ - cz * kChunkM < 16 ? 200 : 8); z < (tree.worldZ - cz * kChunkM < 16 ? 216 : 24); ++z)
                for (int y = 0; y < 256; ++y) {
                    const uint8_t m = s.at({x, y, z});
                    if (m && y + 1 < 256 && !s.at({x, y + 1, z})) {   // the top 16 voxels of the column
                        for (int k = 0; k < 16 && y - k >= 0; ++k) s.set({x, y - k, z}, 0);
                        break;
                    }
                }
    };
    // at G0: generate A, the player edits it, the chunk is saved (edit layer, and today's full snapshot)
    gen.setFloraGrowthG(0.0);
    std::vector<std::string> pal0;
    BlockStore base0 = generateChunkBase(gen, A, &dir, pal0);
    BlockStore cur = base0;
    edit(cur);
    const auto layer = encodeEditLayer(cur, &base0, pal0);
    const auto full = encodeEditLayer(cur, nullptr, pal0);
    // advance G by 40 years: A comes back -- composed over its base generated NOW
    const double G1 = 40.0;
    gen.setFloraGrowthG(G1);
    std::vector<std::string> pal1;
    const BlockStore base1 = generateChunkBase(gen, A, &dir, pal1);
    BlockStore composed, frozen;
    std::vector<std::string> nComposed, nFrozen;
    ASSERT_TRUE(composeChunk(layer.data(), layer.size(), &base1, pal1, composed, nComposed));
    ASSERT_TRUE(composeChunk(full.data(), full.size(), &base1, pal1, frozen, nFrozen));
    // expected: the chunk generated at G1 with the same edit
    BlockStore want = base1;
    edit(want);
    size_t bad = 0, frozenBad = 0, grew = 0;
    for (int x = 0; x < 256; ++x)
        for (int y = 0; y < 256; ++y)
            for (int z = 0; z < 256; ++z) {
                const glm::ivec3 p(x, y, z);
                const std::string w = nm(pal1[want.at(p)]);
                bad += nm(nComposed[composed.at(p)]) != w;
                frozenBad += nm(nFrozen[frozen.at(p)]) != w;
                grew += nm(pal0[base0.at(p)]) != w;
            }
    std::printf("[edit layer (b)] %s at (%d,%d) straddles 255|256; voxels the 40-year advance changed in A: %zu; "
                "edit layer vs whole-at-G1: %zu differ; full snapshot (control): %zu differ; blobs %zu / %zu B\n",
                tree.species.c_str(), tree.worldX, tree.worldZ, grew, bad, frozenBad, layer.size(), full.size());
    ASSERT_GT(grew, 1000u) << "the advance must change the chunk (else the test says nothing)";
    EXPECT_EQ(bad, 0u) << "the saved edit layer composed at G1 must equal the chunk generated at G1 with the edit";
    EXPECT_GT(frozenBad, 1000u) << "CONTROL: a full snapshot freezes the plants at G0";
}

