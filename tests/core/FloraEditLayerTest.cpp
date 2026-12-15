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
    // audit 3 (nit): ANY code mention of the codec (a call, a qualified call, a function pointer), in any C++ source or
    // header kind; exempt only the definitions' own lines, the declarations in StorageLab.h, and the pair's bodies
    const std::string root = repoRootE();
    ASSERT_FALSE(root.empty());
    const std::regex mention(R"(\b(encodeV3|decodeV3)\b)");
    const std::regex definition(R"(^\s*(std::vector<uint8_t>|bool)\s+BlockStore::(encodeV3|decodeV3)\s*\()");
    const std::regex declaration(R"(^\s*(std::vector<uint8_t>\s+encodeV3|static\s+bool\s+decodeV3)\s*\()");
    std::string bad;
    size_t scanned = 0;
    for (const char* dir : {"engine", "editor"})
        for (const auto& e : fs::recursive_directory_iterator(fs::path(root) / dir)) {
            if (!e.is_regular_file()) continue;
            const auto ext = e.path().extension().string();
            if (ext != ".cpp" && ext != ".h" && ext != ".hpp" && ext != ".inl" && ext != ".cc") continue;
            if (e.path().string().find("deprecated") != std::string::npos) continue;
            ++scanned;
            const std::string text = slurp(e.path());
            const bool lab = e.path().filename() == "StorageLab.cpp", hdr = e.path().filename() == "StorageLab.h";
            const auto enc = spanOf(text, "std::vector<uint8_t> encodeEditLayer(");
            const auto cmp = spanOf(text, "bool composeChunk(");
            for (auto it = std::sregex_iterator(text.begin(), text.end(), mention); it != std::sregex_iterator(); ++it) {
                const size_t at = size_t(it->position());
                const size_t lineStart = text.rfind('\n', at) + 1;
                const std::string line = text.substr(lineStart, text.find('\n', at) - lineStart);
                const size_t comment = line.find("//");
                if (comment != std::string::npos && comment < at - lineStart) continue;   // in a comment
                if (lab && std::regex_search(line, definition)) continue;
                if (hdr && std::regex_search(line, declaration)) continue;
                if (lab && ((at >= enc.first && at < enc.second) || (at >= cmp.first && at < cmp.second))) continue;
                bad += e.path().filename().string() + ": " + line + "\n";
            }
        }
    EXPECT_GT(scanned, 100u);
    EXPECT_TRUE(bad.empty()) << "codec use outside encodeEditLayer / composeChunk:\n" << bad;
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
    // §7.1 (b), audit 3 #9: the edit is ON the straddling tree (its voxels in chunk A, beside the border), and the
    // whole two-chunk region is compared -- A composed from its saved edit layer + B generated, both at the new G,
    // against the region generated WHOLE at the new G with the same edit.
    const std::string root = repoRootE();
    ASSERT_FALSE(root.empty());
    const std::string dir = root + "/resources/templates_g8/nature";
    WorldGenerator gen(WorldGenerator::GenerationType::Perlin, 7u);
    ASSERT_TRUE(gen.loadBiomes(root + "/resources/biomes.json"));
    gen.applyRecipe(WorldRecipe::fromJson(gen.makeRecipe().toJson()));
    const int border = 256 * kChunkM;   // chunks 255 | 256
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
    const int cz = tree.worldZ / kChunkM;
    const int cy = int(std::floor(gen.sampleSurface(tree.worldX, tree.worldZ).bedHeight / kChunkM));
    const glm::ivec3 A(255, cy, cz), B(256, cy, cz);
    const int N = kChunkM * kVoxelsPerM;
    const int ground = floraStemGroundVoxelY(gen, tree.worldX, tree.worldZ);
    // the edit: a box of the tree's own voxels in A, against the border, from 1 m to 3 m above its stem ground
    const glm::ivec3 eLo(border * 8 - 24, ground + 8, tree.worldZ * 8 + 4 - 12), eHi(border * 8 - 1, ground + 24, tree.worldZ * 8 + 4 + 12);
    auto edit = [&](BlockStore& s, glm::ivec3 chunk) {
        size_t n = 0;
        for (int x = eLo.x; x <= eHi.x; ++x)
            for (int y = eLo.y; y <= eHi.y; ++y)
                for (int z = eLo.z; z <= eHi.z; ++z) {
                    const glm::ivec3 l = glm::ivec3(x, y, z) - chunk * N;
                    if (!s.in(l)) continue;
                    n += s.at(l) != 0;
                    s.set(l, 0);
                }
        return n;
    };
    gen.setFloraGrowthG(0.0);
    std::vector<std::string> pal0;
    const BlockStore base0 = generateChunkBase(gen, A, &dir, pal0);
    BlockStore cur = base0;
    const size_t removed = edit(cur, A);
    const auto layer = encodeEditLayer(cur, &base0, pal0);
    const auto full = encodeEditLayer(cur, nullptr, pal0);
    const double G1 = 40.0;
    gen.setFloraGrowthG(G1);
    std::vector<std::string> palA, palB;
    const BlockStore baseA1 = generateChunkBase(gen, A, &dir, palA), genB1 = generateChunkBase(gen, B, &dir, palB);
    BlockStore composed, frozen;
    std::vector<std::string> nC, nF;
    ASSERT_TRUE(composeChunk(layer.data(), layer.size(), &baseA1, palA, composed, nC));
    ASSERT_TRUE(composeChunk(full.data(), full.size(), &baseA1, palA, frozen, nF));
    // the WHOLE region at G1, the same edit applied
    VoxelArea whole = buildTerrainArea(gen, A * kChunkM, glm::ivec3(2, 1, 1) * kChunkM);
    stampFlora(whole, gen, dir);
    for (int x = eLo.x; x <= eHi.x; ++x)
        for (int y = eLo.y; y <= eHi.y; ++y)
            for (int z = eLo.z; z <= eHi.z; ++z) {
                const glm::ivec3 l = glm::ivec3(x, y, z) - A * N;
                if (l.x >= 0 && l.y >= 0 && l.z >= 0 && l.x < whole.grid.dim.x && l.y < whole.grid.dim.y && l.z < whole.grid.dim.z)
                    whole.grid.mat[whole.grid.idx(l)] = 0;
            }
    size_t badA = 0, badB = 0, frozenBad = 0, grew = 0;
    for (int x = 0; x < N; ++x)
        for (int y = 0; y < N; ++y)
            for (int z = 0; z < N; ++z) {
                const glm::ivec3 p(x, y, z);
                const std::string wA = nm(whole.palette[whole.grid.mat[whole.grid.idx(p)]]);
                const std::string wB = nm(whole.palette[whole.grid.mat[whole.grid.idx(p + glm::ivec3(N, 0, 0))]]);
                badA += nm(nC[composed.at(p)]) != wA;
                frozenBad += nm(nF[frozen.at(p)]) != wA;
                badB += nm(palB[genB1.at(p)]) != wB;
                grew += nm(pal0[base0.at(p)]) != nm(palA[baseA1.at(p)]);
            }
    std::printf("[edit layer (b)] %s at (%d,%d) straddles 255|256; the edit removed %zu of its voxels in A; the 40-year "
                "advance changed %zu voxels in A; A (edit layer) vs whole: %zu differ; B vs whole: %zu differ; full "
                "snapshot (control): %zu differ; blobs %zu / %zu B\n",
                tree.species.c_str(), tree.worldX, tree.worldZ, removed, grew, badA, badB, frozenBad, layer.size(), full.size());
    ASSERT_GT(removed, 50u) << "the edit must take voxels OF the tree";
    ASSERT_GT(grew, 1000u) << "the advance must change the chunk";
    EXPECT_EQ(badA, 0u) << "the edited chunk, composed at G1, equals the region generated whole at G1 with the edit";
    EXPECT_EQ(badB, 0u) << "the unedited neighbour equals the whole region";
    EXPECT_GT(frozenBad, 1000u) << "CONTROL: a full snapshot freezes the plants at G0";
}
