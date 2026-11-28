#include <gtest/gtest.h>
#include <cstdio>
#include "core/ChunkStreamingManager.h"
#include "core/ChunkManager.h"
#include "core/Chunk.h"
#include "core/WorldStorage.h"
#include "core/WorldGenerator.h"
#include <glm/glm.hpp>
#include <chrono>
#include <filesystem>
#include <memory>
#include <thread>
#include <vector>

using namespace Phyxel;

// ============================================================================
// Helper: temp database path that auto-cleans
// ============================================================================
class TempDb {
public:
    TempDb() : path(std::filesystem::temp_directory_path() / ("csm_test_" + std::to_string(counter++) + ".db")) {}
    ~TempDb() { std::error_code ec; std::filesystem::remove(path, ec); }
    std::string str() const { return path.string(); }
private:
    std::filesystem::path path;
    static int counter;
};
int TempDb::counter = 0;

// Helper to create a Chunk usable without Vulkan
static std::unique_ptr<Chunk> makeChunk(const glm::ivec3& origin) {
    auto chunk = std::make_unique<Chunk>(origin);
    chunk->initializeForLoading();
    return chunk;
}

// ============================================================================
// Basic Construction / Storage Init Tests
// ============================================================================

TEST(ChunkStreamingManagerTest, WorldStorageNullBeforeInit) {
    ChunkStreamingManager csm;
    EXPECT_EQ(csm.getWorldStorage(), nullptr);
}

TEST(ChunkStreamingManagerTest, InitializeWorldStorageSuccess) {
    TempDb db;
    ChunkStreamingManager csm;
    EXPECT_TRUE(csm.initializeWorldStorage(db.str()));
    EXPECT_NE(csm.getWorldStorage(), nullptr);
}

TEST(ChunkStreamingManagerTest, DoubleInitReplacesPreviousStorage) {
    TempDb db1;
    TempDb db2;
    ChunkStreamingManager csm;
    EXPECT_TRUE(csm.initializeWorldStorage(db1.str()));
    ASSERT_NE(csm.getWorldStorage(), nullptr);
    EXPECT_EQ(csm.getWorldStorage()->getDbPath(), db1.str());

    // Second init must REBIND the manager to the new database. Assert that by the database the
    // storage is bound to, not by object address: the first storage is destroyed on re-init, so
    // the allocator may hand the replacement the SAME address — the old `EXPECT_NE(ptr, first)`
    // compared a freed pointer and failed nondeterministically.
    EXPECT_TRUE(csm.initializeWorldStorage(db2.str()));
    ASSERT_NE(csm.getWorldStorage(), nullptr);
    EXPECT_EQ(csm.getWorldStorage()->getDbPath(), db2.str());
}

// ============================================================================
// SaveChunk Tests
// ============================================================================

TEST(ChunkStreamingManagerTest, SaveChunkNullChunkReturnsFalse) {
    TempDb db;
    ChunkStreamingManager csm;
    csm.initializeWorldStorage(db.str());
    EXPECT_FALSE(csm.saveChunk(nullptr));
}

TEST(ChunkStreamingManagerTest, SaveChunkNoStorageReturnsFalse) {
    ChunkStreamingManager csm;
    auto chunk = makeChunk({0,0,0});
    EXPECT_FALSE(csm.saveChunk(chunk.get()));
}

TEST(ChunkStreamingManagerTest, SaveChunkSingleCube) {
    TempDb db;
    ChunkStreamingManager csm;
    csm.initializeWorldStorage(db.str());

    auto chunk = makeChunk({0,0,0});
    chunk->addCube({5, 5, 5});
    EXPECT_TRUE(csm.saveChunk(chunk.get()));
}

// ============================================================================
// SaveAllChunks / SaveDirtyChunks Tests (require callbacks)
// ============================================================================

class ChunkStreamingCallbackTest : public ::testing::Test {
protected:
    void SetUp() override {
        db = std::make_unique<TempDb>();
        csm.initializeWorldStorage(db->str());

        // Set up callbacks pointing to our local data
        csm.setCallbacks(
            [this](const glm::ivec3&) { /* no-op create */ },
            [this]() -> std::unordered_map<glm::ivec3, Chunk*, ChunkCoordHash>& { return chunkMap; },
            [this]() -> std::vector<std::unique_ptr<Chunk>>& { return chunks; },
            []() { return std::make_pair(VkDevice(nullptr), VkPhysicalDevice(nullptr)); }
        );
    }

    void addChunk(const glm::ivec3& origin) {
        auto chunk = makeChunk(origin);
        chunkMap[origin / 32] = chunk.get();
        chunks.push_back(std::move(chunk));
    }

    // Order matters: csm destroyed before db (reverse declaration order)
    std::unique_ptr<TempDb> db;
    std::unordered_map<glm::ivec3, Chunk*, ChunkCoordHash> chunkMap;
    std::vector<std::unique_ptr<Chunk>> chunks;
    ChunkStreamingManager csm;
};

TEST_F(ChunkStreamingCallbackTest, SaveAllChunksEmpty) {
    EXPECT_TRUE(csm.saveAllChunks());
}

TEST_F(ChunkStreamingCallbackTest, SaveAllChunksWithData) {
    addChunk({0, 0, 0});
    chunks.back()->addCube({1, 1, 1});

    addChunk({32, 0, 0});
    chunks.back()->addCube({2, 2, 2});

    EXPECT_TRUE(csm.saveAllChunks());
}

TEST_F(ChunkStreamingCallbackTest, SaveDirtyChunksNoDirty) {
    addChunk({0, 0, 0});
    chunks.back()->markClean();
    EXPECT_TRUE(csm.saveDirtyChunks());
}

TEST_F(ChunkStreamingCallbackTest, SaveDirtyChunksWithDirty) {
    addChunk({0, 0, 0});
    chunks.back()->addCube({3, 3, 3});  // Makes it dirty
    EXPECT_TRUE(csm.saveDirtyChunks());
}

TEST_F(ChunkStreamingCallbackTest, SaveAllChunksNoStorageReturnsFalse) {
    ChunkStreamingManager noStorage;
    noStorage.setCallbacks(
        [](const glm::ivec3&) {},
        [this]() -> std::unordered_map<glm::ivec3, Chunk*, ChunkCoordHash>& { return chunkMap; },
        [this]() -> std::vector<std::unique_ptr<Chunk>>& { return chunks; },
        []() { return std::make_pair(VkDevice(nullptr), VkPhysicalDevice(nullptr)); }
    );
    EXPECT_FALSE(noStorage.saveAllChunks());
}

TEST_F(ChunkStreamingCallbackTest, SaveDirtyChunksNoStorageReturnsFalse) {
    ChunkStreamingManager noStorage;
    noStorage.setCallbacks(
        [](const glm::ivec3&) {},
        [this]() -> std::unordered_map<glm::ivec3, Chunk*, ChunkCoordHash>& { return chunkMap; },
        [this]() -> std::vector<std::unique_ptr<Chunk>>& { return chunks; },
        []() { return std::make_pair(VkDevice(nullptr), VkPhysicalDevice(nullptr)); }
    );
    EXPECT_FALSE(noStorage.saveDirtyChunks());
}

// ============================================================================
// SaveChunk Round-Trip via WorldStorage
// ============================================================================

TEST(ChunkStreamingManagerTest, SaveAndVerifyViaStorage) {
    TempDb db;
    ChunkStreamingManager csm;
    csm.initializeWorldStorage(db.str());

    auto chunk = makeChunk({0, 0, 0});
    chunk->addCube({10, 10, 10});
    chunk->addCube({5, 5, 5}, "Stone");
    EXPECT_TRUE(csm.saveChunk(chunk.get()));

    // Verify through WorldStorage directly
    auto loadChunk = makeChunk({0, 0, 0});
    glm::ivec3 chunkCoord(0, 0, 0);
    EXPECT_TRUE(csm.getWorldStorage()->loadChunk(chunkCoord, *loadChunk));
    EXPECT_NE(loadChunk->getCubeAt({10, 10, 10}), nullptr);
    EXPECT_NE(loadChunk->getCubeAt({5, 5, 5}), nullptr);
}

// ============================================================================
// UpdateStreaming edge cases (no storage)
// ============================================================================

TEST(ChunkStreamingManagerTest, UpdateStreamingNoStorageDoesNothing) {
    ChunkStreamingManager csm;
    // Should not crash even without storage or callbacks
    csm.updateStreaming(glm::vec3(0.0f), 128.0f, 256.0f);
}

// ============================================================================
// Stream-in boot (docs/LargeWorldScalePlan.md Phase 2)
// ============================================================================

TEST_F(ChunkStreamingCallbackTest, StreamInBootDefersFarChunksAndEventuallyLoadsAll) {
    // Enable the async drain path (null generator snapshot → pure DB-load mode).
    csm.setAsyncGeneration(
        []() -> std::unique_ptr<WorldGenerator> { return nullptr; },
        [](Chunk&, const glm::ivec3&) { /* headless finalize: no physics/remesh */ });

    // Seed the DB: one chunk near the anchor, four far away.
    const glm::ivec3 origins[] = {
        {0, 0, 0}, {320, 0, 0}, {-320, 0, 0}, {0, 0, 320}, {320, 0, 320}};
    for (const auto& origin : origins) {
        auto chunk = makeChunk(origin);
        chunk->addCube({1, 1, 1}, "Stone");
        ASSERT_TRUE(csm.saveChunk(chunk.get()));
    }
    ASSERT_TRUE(chunks.empty());

    // Boot: only the near chunk loads synchronously; the far four are deferred.
    auto nearLoaded = csm.loadChunksNearAndDeferRest(glm::vec3(16.0f), 64.0f, true);
    EXPECT_EQ(nearLoaded.size(), 1u);
    EXPECT_EQ(chunks.size(), 1u);
    EXPECT_TRUE(csm.hasDeferredDbLoads());

    // Pump until the background load drains (worker thread — poll with timeout).
    for (int i = 0; i < 1000 && csm.hasDeferredDbLoads(); ++i) {
        csm.pumpDeferredDbLoads(glm::vec3(16.0f));
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    EXPECT_FALSE(csm.hasDeferredDbLoads()) << "deferred boot backlog never drained";
    EXPECT_EQ(chunks.size(), 5u) << "not every DB chunk became resident";
    for (const auto& origin : origins) {
        EXPECT_TRUE(chunkMap.count(origin / 32)) << "missing chunk at origin ("
            << origin.x << "," << origin.y << "," << origin.z << ")";
    }
    csm.stopAsyncGeneration();
}

TEST_F(ChunkStreamingCallbackTest, StreamInBootStreamingWorldDropsFarInsteadOfDeferring) {
    // Streaming worlds: far chunks are NOT queued (the pump loads them on approach).
    auto far = makeChunk({320, 0, 0});
    far->addCube({1, 1, 1}, "Stone");
    ASSERT_TRUE(csm.saveChunk(far.get()));

    auto nearLoaded = csm.loadChunksNearAndDeferRest(glm::vec3(16.0f), 64.0f, false);
    EXPECT_TRUE(nearLoaded.empty());
    EXPECT_FALSE(csm.hasDeferredDbLoads());
    EXPECT_TRUE(chunks.empty());
}

// ============================================================================
// createChunk must NEVER shadow a SAVED chunk with an empty one. Every get-or-create
// caller (template spawn/erase, the definition loader, voxel placement) lands on
// createChunk when a chunk is not in memory - which on a DB-backed world usually means
// "not loaded yet". Regen #19 of Ravenmere: a transition-marker erase ran before the
// town's chunks had loaded, created an empty chunk over the tavern, and the next save
// wrote it back (1.88 MB -> 775 bytes). RED before the fix: the cube is gone.
// ============================================================================
TEST(ChunkStreamingManagerTest, CreateChunkLoadsASavedChunkInsteadOfShadowingIt) {
    TempDb db;
    const glm::ivec3 origin(-32, 0, 0);
    {
        ChunkManager cm;
        cm.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);   // headless: wires the chunk initializer
        ASSERT_TRUE(cm.initializeWorldStorage(db.str()));
        cm.createChunk(origin, false);
        cm.addCubeWithMaterial(glm::ivec3(-27, 17, 9), "Stone");
        ASSERT_TRUE(cm.saveAllChunks());
        cm.disconnectWorldStorage();
    }
    ChunkManager cm2;
    cm2.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    ASSERT_TRUE(cm2.initializeWorldStorage(db.str()));
    ASSERT_EQ(cm2.getChunkAtCoord(glm::ivec3(-1, 0, 0)), nullptr) << "nothing loaded yet";
    cm2.createChunk(origin, false);   // the get-or-create path every placer uses
    ASSERT_NE(cm2.getChunkAtCoord(glm::ivec3(-1, 0, 0)), nullptr);
    EXPECT_NE(cm2.getCubeAt(glm::ivec3(-27, 17, 9)), nullptr)
        << "the saved cube must be there: the chunk was LOADED, not created empty";
}


// ============================================================================
// G-181: a region's chunks decode on worker threads. The world must end up exactly as the
// sequential loadChunk() path leaves it: every chunk re-encodes to the same bytes, in the
// same order, with the same resident set. A mutant that decodes only on thread 0, or
// inserts in completion order, fails this.
// ============================================================================
#include "core/ChunkBlobCodec.h"
namespace {
// Twelve chunks with cubes of several materials, subcubes with tint/state, microcubes, and
// one chunk of pure air (must NOT count as loaded, as in loadChunk()).
std::vector<glm::ivec3> saveMixedRegion(ChunkStreamingManager& csm) {
    std::vector<glm::ivec3> coords;
    const char* mats[] = {"Stone", "Dirt", "Wood", "Bricks"};
    for (int i = 0; i < 12; ++i) {
        const glm::ivec3 cc(i % 4, 0, i / 4);
        coords.push_back(cc);
        auto chunk = makeChunk(cc * 32);
        if (i == 7) { EXPECT_TRUE(csm.saveChunk(chunk.get())); continue; }   // air
        for (int x = 0; x < 32; ++x)
            for (int z = 0; z < 32; ++z)
                for (int y = 0; y < 4 + (i % 3); ++y) chunk->addCube({x, y, z}, mats[(x + z + i) % 4]);
        for (int k = 0; k < 40 + i; ++k) {
            const glm::ivec3 cube((k * 7 + i) % 32, 8 + (k % 5), (k * 11) % 32);
            chunk->addSubcube(cube, glm::ivec3(k % 3, (k / 3) % 3, (k / 9) % 3), mats[k % 4],
                              0xFF000000u | static_cast<uint32_t>(k * 977), static_cast<uint8_t>(k % 4));
        }
        for (int k = 0; k < 60 + i; ++k) {
            const glm::ivec3 cube((k * 5 + i) % 32, 16 + (k % 4), (k * 13) % 32);
            chunk->addMicrocube(cube, glm::ivec3(k % 3, (k / 3) % 3, (k / 9) % 3),
                                glm::ivec3((k / 2) % 3, (k / 5) % 3, (k / 7) % 3), mats[(k + 1) % 4], 0u, 0);
        }
        if (i % 3 == 1) {   // water spans (the v2 blob's last section), (x,z)-sorted as producers contract
            std::vector<Chunk::WaterSpanLocal> spans;
            for (int x = 2; x < 30; x += 7)
                for (int z = 1; z < 31; z += 9) { Chunk::WaterSpanLocal w; w.x = uint8_t(x); w.z = uint8_t(z); w.bottom = 4.0f + i; w.top = 9.5f + i; spans.push_back(w); }
            chunk->setWaterSpans(std::move(spans));
        }
        EXPECT_TRUE(csm.saveChunk(chunk.get()));
    }
    return coords;
}
}  // namespace

TEST(ChunkStreamingManagerTest, ParallelRegionLoadIsByteIdenticalToTheSequentialLoad) {
    TempDb db;
    std::vector<glm::ivec3> coords;
    {
        ChunkStreamingManager writer;
        ASSERT_TRUE(writer.initializeWorldStorage(db.str()));
        coords = saveMixedRegion(writer);
    }
    ChunkManager seq, par;
    seq.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    par.initialize(VK_NULL_HANDLE, VK_NULL_HANDLE);
    ASSERT_TRUE(seq.initializeWorldStorage(db.str()));
    ASSERT_TRUE(par.initializeWorldStorage(db.str()));

    int seqLoaded = 0;
    for (const auto& cc : coords) seqLoaded += seq.loadChunk(cc) ? 1 : 0;
    const int parLoaded = par.loadChunksParallel(coords, 5);
    EXPECT_EQ(seqLoaded, 11) << "the air chunk does not count";
    EXPECT_EQ(parLoaded, seqLoaded);

    int compared = 0;
    for (const auto& cc : coords) {
        const Chunk* a = seq.getChunkAtCoord(cc);
        const Chunk* b = par.getChunkAtCoord(cc);
        ASSERT_EQ(a != nullptr, b != nullptr) << "residency differs at " << cc.x << "," << cc.z;
        if (!a) continue;
        ChunkBlobCodec::Counts ca, cb;
        const auto ea = ChunkBlobCodec::encode(*a, &ca), eb = ChunkBlobCodec::encode(*b, &cb);
        EXPECT_GT(ca.cubes + ca.subcubes + ca.microcubes, 0u);
        EXPECT_EQ(ca.subcubes, cb.subcubes); EXPECT_EQ(ca.microcubes, cb.microcubes);
        ASSERT_TRUE(ea == eb) << "chunk " << cc.x << "," << cc.z << " differs after a parallel load";
        ++compared;
    }
    EXPECT_EQ(compared, 11);
    // the same resident ORDER (the chunks vector), which the sequential path defines
    ASSERT_EQ(seq.chunks.size(), par.chunks.size());
    for (size_t i = 0; i < seq.chunks.size(); ++i)
        EXPECT_EQ(seq.chunks[i]->getWorldOrigin(), par.chunks[i]->getWorldOrigin()) << "order differs at " << i;
    // a second call is a no-op: everything is resident
    EXPECT_EQ(par.loadChunksParallel(coords, 5), 0);
    // the load-path finalize steps that run headless (occupancy grid rebuild + voxel maps; no
    // faces without a device) leave both sides answering the same for a dense sample of micro
    // cells (occupiedMicro reads the store and the sub/micro maps)
    int micros = 0, solid = 0;
    for (const auto& cc : coords) {
        Chunk* a = seq.getChunkAtCoord(cc);
        Chunk* b = par.getChunkAtCoord(cc);
        if (!a) continue;
        a->forcePhysicsRebuild(); a->initializeVoxelMaps();
        b->forcePhysicsRebuild(); b->initializeVoxelMaps();
        const glm::ivec3 o = cc * 32 * 9;
        for (int mx = 0; mx < 32 * 9; mx += 4)
            for (int mz = 0; mz < 32 * 9; mz += 4)
                for (int my = 0; my < 21 * 9; my += 5) {
                    const glm::ivec3 m = o + glm::ivec3(mx, my, mz);
                    const bool sa = seq.occupiedMicro(m), sb = par.occupiedMicro(m);
                    ASSERT_EQ(sa, sb) << "occupancy differs at micro " << m.x << "," << m.y << "," << m.z;
                    ++micros; solid += sa;
                }
    }
    EXPECT_GT(solid, 1000) << micros << " cells sampled";
}

// M6-6a (docs/evidence/worldforge_v2/m3c_chains/pm_chain654.txt): a held box keeps its chunks from eviction.
TEST_F(ChunkStreamingCallbackTest, AHeldBoxKeepsItsChunksFromEviction) {
    const glm::ivec3 far[3] = {{3200, 0, 0}, {3232, 0, 0}, {3264, 0, 0}};
    const auto present = [this](const glm::ivec3& o) { return chunkMap.count(o / 32) != 0; };
    // the CONTROL: no hold - all three go
    for (const auto& o : far) addChunk(o);
    csm.setMaxChunksPerUpdate(0);
    csm.unloadDistantChunks(glm::vec3(0.0f), 64.0f);
    const int controlLeft = static_cast<int>(present(far[0])) + present(far[1]) + present(far[2]);
    csm.unloadDistantChunks(glm::vec3(0.0f), 64.0f);   // frees the deferred husks
    // the held arm: the middle chunk dirty, inside a held box
    for (const auto& o : far) addChunk(o);
    chunkMap[far[1] / 32]->addCube(glm::ivec3(1, 1, 1), "Stone");
    const bool dirty = chunkMap[far[1] / 32]->getIsDirty();
    csm.setEvictionHold("test", far[1] + glm::ivec3(4, 4, 4), far[1] + glm::ivec3(8, 8, 8));
    csm.unloadDistantChunks(glm::vec3(0.0f), 64.0f);
    const bool heldStays = present(far[1]);
    const int othersLeft = static_cast<int>(present(far[0])) + present(far[2]);
    const bool savedWhileHeld = csm.getWorldStorage()->chunkExists(far[1] / 32);
    csm.clearEvictionHold("test");
    csm.unloadDistantChunks(glm::vec3(0.0f), 64.0f);
    const bool goneAfterClear = !present(far[1]);
    const bool savedAfterClear = csm.getWorldStorage()->chunkExists(far[1] / 32);
    std::printf("[ M6-6a ] control: %d of 3 left; held arm: the held chunk (dirty %d) stays %d, the other two left %d, saved while held %d; after the hold is cleared: gone %d, saved %d\n",
                controlLeft, dirty ? 1 : 0, heldStays ? 1 : 0, othersLeft, savedWhileHeld ? 1 : 0, goneAfterClear ? 1 : 0, savedAfterClear ? 1 : 0);
    EXPECT_EQ(controlLeft, 0) << "CONTROL: with no hold every distant chunk is evicted";
    EXPECT_TRUE(dirty) << "the rig's chunk is not dirty - the saved-or-not reading means nothing";
    EXPECT_TRUE(heldStays) << "held chunk evicted";
    EXPECT_EQ(othersLeft, 0);
    EXPECT_FALSE(savedWhileHeld) << "a held chunk was written to the database";
    EXPECT_TRUE(goneAfterClear);
    EXPECT_TRUE(savedAfterClear);
    csm.unloadDistantChunks(glm::vec3(0.0f), 64.0f);
}

// O53 (docs/evidence/worldforge_v2/m3c_chains/pm_chain681.txt): a held chunk is not written by the save paths.
TEST_F(ChunkStreamingCallbackTest, AHeldChunkIsNotSavedByTheSavePaths) {
    const glm::ivec3 held(3200, 0, 0), freeOne(3264, 0, 0);
    addChunk(held); addChunk(freeOne);
    chunkMap[held / 32]->addCube(glm::ivec3(1, 1, 1), "Stone");
    chunkMap[freeOne / 32]->addCube(glm::ivec3(1, 1, 1), "Stone");
    csm.setEvictionHold("test", held + glm::ivec3(4), held + glm::ivec3(8));
    csm.saveAllChunks();
    const bool heldAfterAll = csm.getWorldStorage()->chunkExists(held / 32), freeAfterAll = csm.getWorldStorage()->chunkExists(freeOne / 32);
    chunkMap[held / 32]->setDirty(true);
    csm.saveDirtyChunks();
    const bool heldAfterDirty = csm.getWorldStorage()->chunkExists(held / 32);
    csm.clearEvictionHold("test");
    csm.saveAllChunks();
    const bool heldAfterClear = csm.getWorldStorage()->chunkExists(held / 32);
    std::printf("[ O53 ] saveAllChunks with a hold: the held chunk saved %d, the free one %d; saveDirtyChunks: the held chunk saved %d; after the hold is cleared: saved %d\n",
                heldAfterAll ? 1 : 0, freeAfterAll ? 1 : 0, heldAfterDirty ? 1 : 0, heldAfterClear ? 1 : 0);
    EXPECT_FALSE(heldAfterAll) << "the held chunk was saved by saveAllChunks";
    EXPECT_TRUE(freeAfterAll) << "CONTROL: a chunk that is not held is saved";
    EXPECT_FALSE(heldAfterDirty) << "the held chunk was saved by saveDirtyChunks";
    EXPECT_TRUE(heldAfterClear);
}
