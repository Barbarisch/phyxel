// VoxFoundSiteSnapshotTest -- the rehearsal's 32nd audit (docs/evidence/worldforge_v2/m5b_red_green.txt), gaps 1 and 2.
//
// VoxFoundWorld (the editor's switched world) needs the editor's Application and cannot be built in a test, so the two
// pieces of it the audit asked about were taken out into core/voxfound/SiteSnapshot.h, where the editor and these
// tests run the SAME code:
//   - the structure registry's read (RegistryReadGate + loadStructureRegistryOnce) - gap 2;
//   - the box snapshot a refused site is undone from (SiteSnapshot over a SiteSnapshotHost) - gap 1; here it runs over
//     a real RegionEdit through regionEditSnapshotHost, the host the editor uses: the write-back is
//     RegionEdit::loadChunk, the stream cache is a codec-v3 map.
// WHAT THESE TESTS DO NOT COVER: VoxFoundWorld's own wiring - which hooks call this code (the switch-on, the box-undo
// hooks, voxFoundBoot / sceneSave resetting the gate) and the occupancy / LOD / face-builder bookkeeping after a
// write-back. That is covered by an editor run only.

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include "core/voxfound/Mesher.h"
#include "core/voxfound/RegionEdit.h"
#include "core/voxfound/SiteSnapshot.h"
#include "core/voxfound/StorageLab.h"

using namespace Phyxel::Core::VoxFound;
using Phyxel::ChunkManager;

namespace {

// ---- a light store as the registry sees one: ids handed out, live lights by id ----------------------------------------
struct FakeLights {
    std::map<int, glm::vec3> live;
    int next = 1, added = 0, removed = 0;
    std::function<int(const glm::vec3&, const glm::vec3&, float, float)> add() {
        return [this](const glm::vec3& p, const glm::vec3&, float, float) {
            live[next] = p;
            ++added;
            return next++;
        };
    }
    std::function<bool(int)> remove() {
        return [this](int id) {
            const bool was = live.erase(id) > 0;
            if (was) ++removed;
            return was;
        };
    }
    using Pos = std::tuple<float, float, float>;
    std::multiset<Pos> positions() const {
        std::multiset<Pos> s;
        for (const auto& kv : live) s.insert(Pos{kv.second.x, kv.second.y, kv.second.z});
        return s;
    }
};
using Pos = FakeLights::Pos;

std::string registryMeta(const std::vector<std::pair<int, std::vector<Pos>>>& structures, int next) {
    nlohmann::json a = nlohmann::json::array();
    for (const auto& [id, lights] : structures) {
        nlohmann::json ls = nlohmann::json::array();
        for (const Pos& p : lights)
            ls.push_back({{"id", 7}, {"pos", {std::get<0>(p), std::get<1>(p), std::get<2>(p)}}, {"color", {1.0f, 0.8f, 0.6f}}, {"intensity", 2.0f}, {"radius", 6.0f}});
        a.push_back({{"id", id}, {"lo", {id * 100, 0, 0}}, {"hi", {id * 100 + 50, 40, 50}}, {"floor", 8}, {"lights", ls},
                     {"props", nlohmann::json::array({"prop_" + std::to_string(id)})}, {"fixtures", nlohmann::json::array()}});
    }
    return nlohmann::json({{"next", next}, {"structures", a}}).dump();
}

// every light id a registry entry carries is live in the store, and no live light is carried twice or by nobody
void expectRegistryOwnsExactlyTheLiveLights(const std::vector<StructureRecord>& structures, const FakeLights& lights, const char* at) {
    std::multiset<int> ids;
    for (const auto& s : structures)
        for (const auto& l : s.lights) ids.insert(l.value("id", -1));
    std::multiset<int> live;
    for (const auto& kv : lights.live) live.insert(kv.first);
    EXPECT_TRUE(ids == live) << at << ": the registry's light ids are not exactly the light store's (registry " << ids.size() << ", store " << live.size() << ")";
}

}  // namespace

// GAP 2. The audit's loss risk: the read-once mark was set BEFORE the database was looked at, so a first ask with no
// store attached meant that world's structures and lights were never read. RED on that order: step 2 reads nothing.
TEST(VoxFoundSiteSnapshotTest, TheRegistryIsReadOncePerDatabaseAndAnAskWithoutAStoreDecidesNothing) {
    RegistryReadGate gate;
    std::vector<StructureRecord> structures;
    int next = 1;
    FakeLights lights;
    const std::multiset<Pos> lightsA = {Pos{1.5f, 20.0f, 3.5f}, Pos{4.5f, 20.0f, 3.5f}, Pos{101.5f, 22.0f, 9.5f}};
    const std::string metaA = registryMeta({{1, {Pos{1.5f, 20.0f, 3.5f}, Pos{4.5f, 20.0f, 3.5f}}}, {2, {Pos{101.5f, 22.0f, 9.5f}}}}, 3);
    const std::multiset<Pos> lightsB = {Pos{-7.5f, 30.0f, -2.5f}};
    const std::string metaB = registryMeta({{5, {Pos{-7.5f, 30.0f, -2.5f}}}}, 6);
    int metaAsked = 0;
    const auto load = [&](bool store, const std::string& db, bool hasMeta, const std::string& meta) {
        return loadStructureRegistryOnce(
            gate, store, db, [&metaAsked, hasMeta] { ++metaAsked; return hasMeta; }, [meta] { return meta; }, structures, next, lights.add(), lights.remove());
    };

    // 1. the first ask comes with NO store attached
    RegistryLoadReport rep = load(false, "", true, metaA);
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::NoStore);
    EXPECT_FALSE(gate.decided()) << "an ask without a store decided something";
    EXPECT_EQ(metaAsked, 0);
    EXPECT_TRUE(structures.empty());
    EXPECT_TRUE(lights.live.empty());

    // 2. then with the store: database A holds 2 structures with 2 + 1 lights
    rep = load(true, "worlds/a.db", true, metaA);
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::Read) << "the registry was not read once a store was there (the first ask without one must not count as the read)";
    EXPECT_TRUE(rep.read) << rep.error;
    ASSERT_EQ(structures.size(), 2u) << "database A's structures are not in the registry";
    EXPECT_EQ(structures[0].id, 1);
    EXPECT_EQ(structures[1].id, 2);
    EXPECT_EQ(structures[0].lights.size(), 2u);
    EXPECT_EQ(structures[1].lights.size(), 1u);
    EXPECT_EQ(structures[0].props, nlohmann::json::array({"prop_1"}));
    EXPECT_EQ(next, 3);
    EXPECT_TRUE(lights.positions() == lightsA) << "the live lights are not database A's, each exactly once (" << lights.live.size() << " live)";
    expectRegistryOwnsExactlyTheLiveLights(structures, lights, "after the read");
    const std::map<int, glm::vec3> liveAfterRead = lights.live;

    // 3. asked again and again (every stream shift is a switch-off + switch-on): still exactly once
    for (int i = 0; i < 5; ++i) {
        rep = load(true, "worlds/a.db", true, metaA);
        EXPECT_EQ(rep.decision, RegistryReadGate::Decision::AlreadyRead);
    }
    EXPECT_EQ(structures.size(), 2u);
    EXPECT_TRUE(lights.positions() == lightsA) << "a second read added lights (" << lights.live.size() << " live, 3 saved)";
    EXPECT_TRUE(lights.live.size() == liveAfterRead.size() && std::equal(lights.live.begin(), lights.live.end(), liveAfterRead.begin(),
                                                                         [](const auto& a, const auto& b) { return a.first == b.first; }))
        << "the lights were removed and added again (their ids changed)";
    EXPECT_EQ(lights.added, 3);
    // 3b. an ask while the store is detached for a moment decides nothing and loses nothing
    rep = load(false, "", true, metaA);
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::NoStore);
    rep = load(true, "worlds/a.db", true, metaA);
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::AlreadyRead);
    EXPECT_EQ(structures.size(), 2u);
    EXPECT_EQ(lights.added, 3);

    // 4. ANOTHER database, with no reset by anyone (a world switch): its registry REPLACES the first one's
    rep = load(true, "worlds/b.db", true, metaB);
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::Read) << "another database's registry was not read";
    EXPECT_EQ(rep.replaced, 2u);
    EXPECT_EQ(rep.replacedLightsRemoved, 3u) << "database A's lights were left in the light store";
    ASSERT_EQ(structures.size(), 1u);
    EXPECT_EQ(structures[0].id, 5);
    EXPECT_EQ(next, 6);
    EXPECT_TRUE(lights.positions() == lightsB) << "the live lights are not database B's alone (" << lights.live.size() << " live)";
    expectRegistryOwnsExactlyTheLiveLights(structures, lights, "after database B");
    rep = load(true, "worlds/b.db", true, metaB);
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::AlreadyRead);
    EXPECT_TRUE(lights.positions() == lightsB);

    // 5. the reset path (a boot, a scene leaving), then the SAME file again: read again, replacing what is in memory
    gate.reset();
    EXPECT_FALSE(gate.decided());
    rep = load(true, "worlds/b.db", true, metaA);   // (the file now holds A's registry: another scene saved into it)
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::Read);
    ASSERT_EQ(structures.size(), 2u);
    EXPECT_TRUE(lights.positions() == lightsA) << lights.live.size() << " live";
    expectRegistryOwnsExactlyTheLiveLights(structures, lights, "after the reset");

    // 6. a database that holds NO registry: decided (absent), asked once, and what is in memory is left alone
    gate.reset();
    const int askedBefore = metaAsked;
    rep = load(true, "worlds/c.db", false, "");
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::Absent);
    rep = load(true, "worlds/c.db", false, "");
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::AlreadyRead);
    EXPECT_EQ(metaAsked, askedBefore + 1);
    EXPECT_EQ(structures.size(), 2u);
    EXPECT_TRUE(lights.positions() == lightsA);
    std::printf("[ audit 32 ] registry gate: %zu asks, %zu skipped, %zu without a store; lights added %d, removed %d, live %zu\n", gate.calls, gate.skipped,
                gate.noStore, lights.added, lights.removed, lights.live.size());
}

// The 33rd audit (read from the code, never tested): a BOOT reset the gate but left the registry in memory. Step 6
// above is the gate's own rule - a database with no registry is "absent" and nothing in memory is touched - so world B
// with NO saved registry, booted after world A, kept A's structures and A's lights (shown in B, saved into B).
// What a boot does to the registry is Core::VoxFound::forgetStructureRegistry (VoxFoundWorld::voxFoundBoot calls it).
// RED while it only resets the gate: A's 2 structures and 3 lights are still there after B's boot.
TEST(VoxFoundSiteSnapshotTest, ABootForgetsTheLastWorldsRegistryAndGivesItsLightsBack) {
    RegistryReadGate gate;
    std::vector<StructureRecord> structures;
    int next = 1;
    FakeLights lights;
    const std::multiset<Pos> lightsA = {Pos{1.5f, 20.0f, 3.5f}, Pos{4.5f, 20.0f, 3.5f}, Pos{101.5f, 22.0f, 9.5f}};
    const std::string metaA = registryMeta({{1, {Pos{1.5f, 20.0f, 3.5f}, Pos{4.5f, 20.0f, 3.5f}}}, {2, {Pos{101.5f, 22.0f, 9.5f}}}}, 3);
    const std::multiset<Pos> lightsB = {Pos{-7.5f, 30.0f, -2.5f}};
    const std::string metaB = registryMeta({{5, {Pos{-7.5f, 30.0f, -2.5f}}}}, 6);
    const auto load = [&](const std::string& db, bool hasMeta, const std::string& meta) {
        return loadStructureRegistryOnce(gate, true, db, [hasMeta] { return hasMeta; }, [meta] { return meta; }, structures, next, lights.add(), lights.remove());
    };
    // world A: 2 structures, 3 lights
    RegistryLoadReport rep = load("worlds/a.db", true, metaA);
    ASSERT_TRUE(rep.read) << rep.error;
    ASSERT_EQ(structures.size(), 2u);
    ASSERT_TRUE(lights.positions() == lightsA);

    // THE BOOT of world B, whose database holds NO registry
    const RegistryForgetReport forgot = forgetStructureRegistry(gate, structures, next, lights.remove());
    EXPECT_FALSE(gate.decided()) << "the boot left the gate decided";
    rep = load("worlds/b.db", false, "");
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::Absent);
    std::printf("[ audit 33 ] boot into a world with no registry: the boot forgot %zu structures and removed %zu lights; after it the registry holds %zu structures, %zu lights live, next id %d\n",
                forgot.structures, forgot.lightsRemoved, structures.size(), lights.live.size(), next);
    EXPECT_EQ(structures.size(), 0u) << "world A's structures are in world B's registry";
    EXPECT_EQ(lights.live.size(), 0u) << "world A's lights are lit in world B";
    EXPECT_EQ(next, 1) << "world B's structure ids go on from world A's";
    EXPECT_EQ(forgot.structures, 2u);
    EXPECT_EQ(forgot.lightsRemoved, 3u);

    // and a boot into a world that HAS a registry: only that world's (each light once)
    load("worlds/a.db", true, metaA);   // (world A again, in memory)
    gate.reset();
    load("worlds/a.db", true, metaA);
    ASSERT_TRUE(lights.positions() == lightsA) << "rig: world A is not in memory";
    forgetStructureRegistry(gate, structures, next, lights.remove());
    rep = load("worlds/b.db", true, metaB);
    EXPECT_EQ(rep.decision, RegistryReadGate::Decision::Read);
    ASSERT_EQ(structures.size(), 1u);
    EXPECT_EQ(structures[0].id, 5);
    EXPECT_EQ(next, 6);
    EXPECT_TRUE(lights.positions() == lightsB) << "the live lights are not world B's alone (" << lights.live.size() << " live)";
    expectRegistryOwnsExactlyTheLiveLights(structures, lights, "after the boot into world B");
}

// ---- gap 1: the snapshot over a real RegionEdit ------------------------------------------------------------------------
namespace {

constexpr uint8_t kStone = 1, kDirt = 2, kWood = 3;
const std::vector<std::string> kPalette = {"air", "Stone", "Dirt", "Wood"};

std::vector<PackedFace> packedRunsOf(const VoxelGrid& g, Edges e) {
    std::vector<PackedFace> out;
    for (const Quad& q : meshRuns(g, e, nullptr)) out.push_back(packFace(q));
    return out;
}

// A slab of ground 16 voxels (2 m) thick under three engine chunks in a row along x (chunks (0,0,0), (1,0,0), (2,0,0)).
struct Ground {
    std::vector<RegionChunk> rcs;
    std::vector<std::vector<PackedFace>> faces;
    Ground() {
        VoxelGrid area;
        area.resize({768, 16, 64});
        for (int x = 0; x < 768; ++x)
            for (int y = 0; y < 16; ++y)
                for (int z = 0; z < 64; ++z) area.set({x, y, z}, kStone);
        glm::ivec3 hi;
        rcs = areaRegionChunks(area, glm::ivec3(0), &hi);
        EXPECT_EQ(hi, glm::ivec3(2, 0, 0));
        for (const RegionChunk& rc : rcs) faces.push_back(packedRunsOf(rc.grid, Edges(rc.border)));
    }
};
Ground& ground() {
    static Ground g;   // meshed once for the file
    return g;
}

struct Sum {
    uint64_t sum = 0;
    long long voxels = 0;
    bool operator==(const Sum& o) const { return sum == o.sum && voxels == o.voxels; }
    bool operator!=(const Sum& o) const { return !(*this == o); }
};
uint64_t mix(uint64_t h) {
    h ^= h >> 30; h *= 0xbf58476d1ce4e5b9ULL; h ^= h >> 27; h *= 0x94d049bb133111ebULL; h ^= h >> 31;
    return h;
}
// position + material NAME of every solid voxel of one chunk store (order-free)
void addStore(Sum& s, const BlockStore& st, const glm::ivec3& originVoxel, const std::vector<std::string>& names) {
    std::vector<uint64_t> nameHash;
    for (const std::string& name : names) {
        uint64_t h = 0xcbf29ce484222325ULL;
        for (unsigned char c : name) { h ^= c; h *= 0x100000001b3ULL; }
        nameHash.push_back(h);
    }
    const glm::ivec3 nb = st.dim() / kBlock;
    for (int bx = 0; bx < nb.x; ++bx)
        for (int by = 0; by < nb.y; ++by)
            for (int bz = 0; bz < nb.z; ++bz) {
                const glm::ivec3 b(bx, by, bz);
                uint8_t u = 0;
                if (st.uniformBlock(b, u) && u == 0) continue;
                for (int k = 0; k < 512; ++k) {
                    const glm::ivec3 p = b * 8 + glm::ivec3(k >> 6, (k >> 3) & 7, k & 7);
                    const uint8_t m = st.at(p);
                    if (!m) continue;
                    const glm::ivec3 w = originVoxel + p;
                    uint64_t h = mix(0x9e3779b97f4a7c15ULL);
                    for (const int v : {w.x, w.y, w.z}) h = mix(h ^ static_cast<uint64_t>(static_cast<int64_t>(v)));
                    s.sum += mix(h ^ nameHash[m]);
                    ++s.voxels;
                }
            }
}
Sum sumOfChunk(const RegionEdit& edit, const glm::ivec3& chunk) {
    Sum s;
    const int i = edit.indexOf(chunk);
    if (i >= 0) addStore(s, edit.chunk(size_t(i)).store, edit.chunk(size_t(i)).originVoxel, kPalette);
    return s;
}
Sum sumOfRegion(const RegionEdit& edit) {
    Sum s;
    for (size_t i = 0; i < edit.chunkCount(); ++i) addStore(s, edit.chunk(i).store, edit.chunk(i).originVoxel, kPalette);
    return s;
}
std::vector<bool> marks(const RegionEdit& edit) {
    std::vector<bool> m;
    for (int x = 0; x < 3; ++x) {
        const int i = edit.indexOf({x, 0, 0});
        m.push_back(i >= 0 && edit.chunk(size_t(i)).edited);
    }
    return m;
}
size_t boxVoxels(const glm::ivec3& lo, const glm::ivec3& hi) { return size_t(hi.x - lo.x + 1) * size_t(hi.y - lo.y + 1) * size_t(hi.z - lo.z + 1); }

// the region over chunks [0, lastChunkX] of the ground
void buildRegion(RegionEdit& edit, int lastChunkX) {
    Ground& g = ground();
    edit.begin({0, 0, 0}, {lastChunkX, 0, 0}, 4, true, 0u);
    edit.setMaterialSets(CardSet{}, CardSet{});
    for (int x = 0; x <= lastChunkX; ++x) edit.addChunk(g.rcs[size_t(x)], g.faces[size_t(x)]);
}

// the box of the first two chunks, in 1 m cubes (inclusive), as the lazy realizer hands a hold box over
const glm::ivec3 kBoxMinCube(0, 0, 0), kBoxMaxCube(63, 31, 31);

}  // namespace

// GAP 1a. The shipped restore itself: SiteSnapshot::take / restoreVoxels / trimStructures over a RegionEdit through
// regionEditSnapshotHost - the code VoxFoundWorld::voxFoundSiteSnapshotTake / Restore run.
TEST(VoxFoundSiteSnapshotTest, TheBoxIsWrittenBackThroughLoadChunkVoxelsMarksAndCounts) {
    RegionEdit edit;
    buildRegion(edit, 2);
    ASSERT_EQ(edit.chunkCount(), 3u);
    std::map<ChunkKey, std::vector<uint8_t>> cache;
    int writeBacks = 0;
    const SiteSnapshotHost host = regionEditSnapshotHost(edit, cache, kPalette, [&](size_t, const RegionEdit::Stats&) { ++writeBacks; });

    // before any job: the player has already changed chunk 1 (a Dirt patch) - its mark is set, the others' are not
    const glm::ivec3 playerLo(300, 8, 10), playerHi(307, 15, 17);
    ASSERT_EQ(edit.applyBox(playerLo, playerHi, kDirt).voxelsChanged, boxVoxels(playerLo, playerHi));
    const std::vector<bool> marksBefore = marks(edit);
    ASSERT_EQ(marksBefore, (std::vector<bool>{false, true, false}));
    const Sum before = sumOfRegion(edit);
    const Sum before0 = sumOfChunk(edit, {0, 0, 0}), before1 = sumOfChunk(edit, {1, 0, 0}), before2 = sumOfChunk(edit, {2, 0, 0});
    ASSERT_EQ(before.voxels, 768LL * 16 * 64);

    std::vector<StructureRecord> structures;
    {
        StructureRecord own;   // a structure the player built before the job, with one light
        own.id = 1;
        own.lights = nlohmann::json::array({{{"id", 41}}});
        structures.push_back(own);
    }
    int next = 2;
    FakeLights lights;
    lights.live = {{41, glm::vec3(0.0f)}, {42, glm::vec3(1.0f)}, {43, glm::vec3(2.0f)}};
    std::set<std::string> props = {"p_keep", "p_site"}, fixtures = {"f_site_a", "f_site_b"};
    const auto removeProp = [&](const std::string& id) { return props.erase(id) > 0; };
    const auto removeFixture = [&](const std::string& id) { return fixtures.erase(id) > 0; };

    // the job's writes: PLACE (Wood on the ground of chunk 0), REMOVE (a pit in chunk 0's ground), CHANGE MATERIAL
    // (Dirt over Stone ACROSS the face between chunks 0 and 1), and over the player's own patch in chunk 1
    const glm::ivec3 placeLo(40, 16, 8), placeHi(71, 47, 39);       // 32^3 Wood in air
    const glm::ivec3 pitLo(100, 4, 20), pitHi(131, 15, 51);         // 32 x 12 x 32 of Stone removed
    const glm::ivec3 swapLo(250, 0, 40), swapHi(261, 15, 47);       // 12 x 16 x 8 Stone -> Dirt, 6 voxels each side of x = 256
    const glm::ivec3 overLo(300, 8, 10), overHi(307, 15, 17);       // the player's Dirt -> Wood
    const auto jobWrites = [&] {
        size_t n = 0;
        n += edit.applyBox(placeLo, placeHi, kWood).voxelsChanged;
        n += edit.applyBox(pitLo, pitHi, 0).voxelsChanged;
        n += edit.applyBox(swapLo, swapHi, kDirt).voxelsChanged;
        n += edit.applyBox(overLo, overHi, kWood).voxelsChanged;
        return n;
    };
    const size_t jobVoxels = boxVoxels(placeLo, placeHi) + boxVoxels(pitLo, pitHi) + boxVoxels(swapLo, swapHi) + boxVoxels(overLo, overHi);
    const auto jobRegistry = [&] {
        StructureRecord site;
        site.id = next++;
        site.lights = nlohmann::json::array({{{"id", 42}}, {{"id", 43}}});
        site.props = nlohmann::json::array({"p_site"});
        site.fixtures = nlohmann::json::array({"f_site_a", "f_site_b"});
        structures.push_back(site);
    };

    // ---- A: every job write lies inside the box ----
    SiteSnapshot snap;
    ASSERT_EQ(snap.take(host, kBoxMinCube, kBoxMaxCube, structures, next), 2) << "the box's two chunks";
    EXPECT_TRUE(snap.taken);
    ASSERT_EQ(jobWrites(), jobVoxels);
    jobRegistry();
    ASSERT_NE(sumOfRegion(edit), before) << "rig: the job's writes changed nothing";
    ASSERT_EQ(marks(edit), (std::vector<bool>{true, true, false}));
    ChunkManager::VoxFoundBoxUndoStats st = snap.restoreVoxels(host);
    snap.trimStructures(structures, next, lights.remove(), removeProp, removeFixture, st);
    snap.clear();
    EXPECT_TRUE(st.ran);
    EXPECT_EQ(st.chunksSnapshotted, 2);
    EXPECT_EQ(st.chunksRestored, 2);
    EXPECT_EQ(st.voxelsRestored, static_cast<long long>(jobVoxels)) << "every voxel the job changed, and no other, is written back";
    EXPECT_EQ(st.chunksLeftRegion, 0);
    EXPECT_EQ(st.chunksChangedOutside, 0);
    EXPECT_EQ(st.chunksAddedOnArrival, 0);
    EXPECT_EQ(writeBacks, 2);
    EXPECT_TRUE(sumOfRegion(edit) == before) << "the region after the restore is not the region before the job (position + material)";
    EXPECT_EQ(marks(edit), marksBefore) << "the 'edited' marks are not what they were (chunk 0 was the generator's, chunk 1 the player's)";
    EXPECT_EQ(st.structuresRemoved, 1);
    EXPECT_EQ(st.structureLightsRemoved, 2);
    EXPECT_EQ(st.structurePropsRemoved, 1);
    EXPECT_EQ(st.structureFixturesRemoved, 2);
    ASSERT_EQ(structures.size(), 1u);
    EXPECT_EQ(structures[0].id, 1);
    EXPECT_EQ(next, 2);
    EXPECT_EQ(lights.live.size(), 1u);
    EXPECT_EQ(lights.live.count(41), 1u) << "the light of the structure that stood before the job was removed";
    EXPECT_EQ(props, (std::set<std::string>{"p_keep"}));
    EXPECT_TRUE(fixtures.empty());
    EXPECT_FALSE(snap.taken);
    EXPECT_FALSE(snap.restoreVoxels(host).ran) << "a second restore, with no snapshot, must do nothing";

    // ---- B: one job write lands in a chunk OUTSIDE the box: reported, not undone ----
    writeBacks = 0;
    ASSERT_EQ(snap.take(host, kBoxMinCube, kBoxMaxCube, structures, next), 2);
    ASSERT_EQ(jobWrites(), jobVoxels);
    const glm::ivec3 outLo(600, 16, 8), outHi(607, 23, 15);   // in chunk (2,0,0)
    ASSERT_EQ(edit.applyBox(outLo, outHi, kWood).voxelsChanged, boxVoxels(outLo, outHi));
    st = snap.restoreVoxels(host);
    snap.clear();
    EXPECT_EQ(st.chunksRestored, 2);
    EXPECT_EQ(st.voxelsRestored, static_cast<long long>(jobVoxels));
    EXPECT_EQ(st.chunksChangedOutside, 1) << "the write outside the box was not reported";
    EXPECT_TRUE(sumOfChunk(edit, {0, 0, 0}) == before0 && sumOfChunk(edit, {1, 0, 0}) == before1) << "the box's chunks are not what they were";
    EXPECT_TRUE(sumOfChunk(edit, {2, 0, 0}) != before2) << "the write outside the box was undone by something (it is reported as NOT undone)";
    EXPECT_EQ(marks(edit), (std::vector<bool>{false, true, true}));
    ASSERT_EQ(edit.applyBox(outLo, outHi, 0).voxelsChanged, boxVoxels(outLo, outHi));   // the test puts it back itself
    ASSERT_TRUE(sumOfRegion(edit) == before);

    // ---- C: both chunks of the box LEAVE the region during the job (a stream shift): their away copies are put right ----
    // (chunk 2 is marked edited by B; here it is "edited before", so it is not a change of this job)
    ASSERT_EQ(snap.take(host, kBoxMinCube, kBoxMaxCube, structures, next), 2);
    ASSERT_EQ(jobWrites(), jobVoxels);
    for (int x = 0; x < 2; ++x) {   // what a shift does with an edited chunk that leaves: its voxels into the cache (codec v3)
        const RegionEdit::Chunk& c = edit.chunk(size_t(edit.indexOf({x, 0, 0})));
        ASSERT_TRUE(c.edited);
        cache[chunkKey(c.chunk)] = c.store.encodeV3(kPalette);
        ASSERT_FALSE(cache[chunkKey(c.chunk)].empty());
    }
    edit.rebox({2, 0, 0}, {2, 0, 0});
    ASSERT_EQ(edit.chunkCount(), 1u);
    st = snap.restoreVoxels(host);
    snap.clear();
    EXPECT_TRUE(st.ran);
    EXPECT_EQ(st.chunksLeftRegion, 2);
    EXPECT_EQ(st.chunksRestored, 0);
    EXPECT_EQ(st.chunksChangedOutside, 0) << "a kept chunk that left the region, or the chunk edited before the job, was counted as changed outside";
    EXPECT_EQ(cache.count(chunkKey({0, 0, 0})), 0u) << "chunk 0 was the generator's before the job: its away copy must go (it generates again)";
    ASSERT_EQ(cache.count(chunkKey({1, 0, 0})), 1u) << "chunk 1 was the player's before the job: its away copy must be the player's";
    {
        BlockStore decoded;
        std::vector<std::string> names;
        std::string err;
        const std::vector<uint8_t>& blob = cache[chunkKey({1, 0, 0})];
        ASSERT_TRUE(BlockStore::decodeV3(blob.data(), blob.size(), decoded, names, &err)) << err;
        Sum away;
        addStore(away, decoded, glm::ivec3(256, 0, 0), names);
        EXPECT_TRUE(away == before1) << "chunk 1's away copy is not what the player left";
    }
}

// GAP 1b. CHUNKS THAT BECOME RESIDENT DURING THE JOB. The audit: "not snapshotted (counted, not undone)". The decision:
// the snapshot is EXTENDED - a chunk of the box that enters the region mid-job is kept as it arrives, before any write
// can reach it (SiteSnapshot::extend; the editor calls it at the end of every switch-on, where a stream shift's chunks
// arrive). RED with extend doing nothing: the write into the arrived chunk survives the restore.
TEST(VoxFoundSiteSnapshotTest, AChunkThatEntersTheBoxDuringTheJobIsKeptAsItArrivesAndUndone) {
    RegionEdit edit;
    buildRegion(edit, 1);   // chunks 0 and 1 are resident; chunk 2 - inside the box below - has not arrived
    ASSERT_EQ(edit.chunkCount(), 2u);
    std::map<ChunkKey, std::vector<uint8_t>> cache;
    const SiteSnapshotHost host = regionEditSnapshotHost(edit, cache, kPalette, nullptr);
    const glm::ivec3 boxMin(0, 0, 0), boxMax(95, 31, 31);   // three chunks along x
    SiteSnapshot snap;
    ASSERT_EQ(snap.take(host, boxMin, boxMax, {}, 1), 2);
    const Sum before01 = sumOfRegion(edit);

    // a job write while chunk 2 is not there: the part in chunk 2 is dropped by the region (nothing to undo there)
    const glm::ivec3 acrossLo(500, 16, 8), acrossHi(523, 23, 15);   // x 500..511 in chunk 1, 512..523 in chunk 2
    ASSERT_EQ(edit.applyBox(acrossLo, acrossHi, kWood).voxelsChanged, size_t(12) * 8 * 8) << "rig: a write into a chunk the region lacks must be dropped";
    EXPECT_EQ(snap.extend(host), 0) << "nothing arrived, nothing to keep";

    // the stream shift: chunk 2 enters the region (RegionEdit::rebox + insertChunk, as VoxFoundWorld::voxFoundStreamSwap)
    edit.rebox({0, 0, 0}, {2, 0, 0});
    edit.insertChunk(edit.makeChunk(ground().rcs[2], ground().faces[2]));
    ASSERT_EQ(edit.chunkCount(), 3u);
    const Sum arrived2 = sumOfChunk(edit, {2, 0, 0});
    ASSERT_EQ(arrived2.voxels, 256LL * 16 * 64);
    EXPECT_EQ(snap.extend(host), 1) << "the chunk that entered the box was not kept";
    EXPECT_EQ(snap.extend(host), 0) << "kept twice";
    EXPECT_EQ(snap.arrivals, 1);

    // job writes that now REACH chunk 2
    const glm::ivec3 lateLo(520, 0, 8), lateHi(559, 23, 31);   // 40 x 24 x 24, Stone and air -> Wood, wholly in chunk 2
    ASSERT_EQ(edit.applyBox(lateLo, lateHi, kWood).voxelsChanged, boxVoxels(lateLo, lateHi));
    ASSERT_TRUE(sumOfChunk(edit, {2, 0, 0}) != arrived2);

    const ChunkManager::VoxFoundBoxUndoStats st = snap.restoreVoxels(host);
    std::printf("[ audit 32 ] arrival: snapshot chunks %d (kept on arrival %d), restored %d chunks / %lld voxels, changed outside %d, left region %d\n",
                st.chunksSnapshotted, st.chunksAddedOnArrival, st.chunksRestored, st.voxelsRestored, st.chunksChangedOutside, st.chunksLeftRegion);
    EXPECT_EQ(st.chunksSnapshotted, 3) << "restored set != box set: every chunk of the box resident at any time during the job must be in the snapshot";
    EXPECT_EQ(st.chunksAddedOnArrival, 1);
    EXPECT_EQ(st.chunksRestored, 2) << "chunk 1 (the first write) and chunk 2 (the late one)";
    EXPECT_EQ(st.voxelsRestored, static_cast<long long>(size_t(12) * 8 * 8 + boxVoxels(lateLo, lateHi)));
    EXPECT_EQ(st.chunksChangedOutside, 0) << "the arrived chunk's write was counted as outside the snapshot - that is 'counted, not undone'";
    EXPECT_TRUE(sumOfChunk(edit, {2, 0, 0}) == arrived2) << "the write into the chunk that arrived mid-job was NOT undone";
    Sum now01;
    addStore(now01, edit.chunk(size_t(edit.indexOf({0, 0, 0}))).store, glm::ivec3(0), kPalette);
    addStore(now01, edit.chunk(size_t(edit.indexOf({1, 0, 0}))).store, glm::ivec3(256, 0, 0), kPalette);
    EXPECT_TRUE(now01 == before01);
    EXPECT_EQ(marks(edit), (std::vector<bool>{false, false, false}));

    // an arrival OUTSIDE the box that comes already edited (a saved chunk loaded at switch-on) is not this job's change
    RegionEdit edit2;
    buildRegion(edit2, 1);
    std::map<ChunkKey, std::vector<uint8_t>> cache2;
    const SiteSnapshotHost host2 = regionEditSnapshotHost(edit2, cache2, kPalette, nullptr);
    SiteSnapshot snap2;
    ASSERT_EQ(snap2.take(host2, kBoxMinCube, kBoxMaxCube, {}, 1), 2);
    edit2.rebox({0, 0, 0}, {2, 0, 0});
    edit2.insertChunk(edit2.makeChunk(ground().rcs[2], ground().faces[2]));
    {
        BlockStore saved = edit2.chunk(2).store;   // "loaded from the save": one voxel differs, the chunk is marked edited
        saved.set({5, 20, 5}, kWood);
        ASSERT_EQ(edit2.loadChunk(2, saved).voxelsChanged, 1u);
        ASSERT_TRUE(edit2.chunk(2).edited);
    }
    EXPECT_EQ(snap2.extend(host2), 0) << "a chunk outside the box was kept";
    const ChunkManager::VoxFoundBoxUndoStats st2 = snap2.restoreVoxels(host2);
    EXPECT_EQ(st2.chunksChangedOutside, 0) << "a saved chunk that arrived outside the box was reported as changed by the job";
    EXPECT_EQ(st2.chunksSnapshotted, 2);
}
