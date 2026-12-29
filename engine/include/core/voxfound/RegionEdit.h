#pragma once
// docs/VoxelFoundationPlan.md §4.6 item 9, F2.16 -- edits on a region preview with an INCREMENTAL rebuild.
//
// Keeps, per chunk of a region preview, what an edit needs: the 1/8 m voxels (materials only, dense: 256^3 B), the
// border planes from the neighbour chunks, the level-0 faces in cluster order with their direction groups, the leaf
// sprigs and the per-block "blocks sight" bits. apply() sets the voxels of a brush, updates the neighbours' border
// planes, and rebuilds only what can change (Mesher.h meshRunsDelta, updateSprigs, updateBlockBlocking,
// applyClusteredDelta) -- exact vs a full rebuild (VoxFoundMesher.IncrementalRebuildEqualsAFullRebuild; live:
// the voxfound_preview "verify" option rebuilds the touched chunks with FaceBuilderGpu and compares).
// assemble() writes level 0 of a Preview from the store (the drawn lists are then re-uploaded whole: item 10).

#include <functional>
#include <limits>
#include <vector>

#include <glm/glm.hpp>

#include <memory>
#include <tuple>
#include <map>
#include "core/voxfound/FaceBuilderGpu.h"
#include "core/voxfound/FacePool.h"
#include "core/voxfound/Mesher.h"
#include "core/voxfound/Preview.h"
#include "core/voxfound/StorageLab.h"

namespace Phyxel::Core::VoxFound {

class RegionEdit {
public:
    struct Chunk {
        glm::ivec3 chunk{0};         // engine chunk coordinate
        glm::ivec3 originVoxel{0};   // world 1/8 m voxel of grid voxel (0,0,0)
        BlockStore store;            // F3.2a: the voxels (materials), the F1 store instead of a dense 256^3 grid
        Neighbours border;
        std::vector<PackedFace> faces;     // level-0 solid faces, cluster order
        std::vector<FaceCluster> groups;   // their direction groups
        std::vector<PackedFace> sprigs;
        std::vector<uint8_t> blocking;
        BlockConnectivity conn;     // F3.5b: connect kept incrementally over `blocking`
        bool connStale = false;     // F3.5b: a legacy flood changed `blocking` behind `conn`
        FaceConnect connect{};
        bool edited = false;   // F3.3: an edit or a load changed its voxels (it differs from the generator: saved)
        /// docs/TreeSystemPlan.md §3.1 (phase 3.3): the GENERATED base this chunk's edits are diffed against (the
        /// edit layer) -- a copy of the store taken just before its first change (an edit, or a saved blob's load over
        /// the freshly generated chunk). Null until the chunk is first changed.
        std::shared_ptr<const BlockStore> base;
        /// audit 6 B1/S3: a value from the region-wide counter, renewed whenever its voxels OR its border planes change
        /// (an edit next door), and whenever the chunk object is (re)made (a stream shift) -- never repeats, so a
        /// re-stamp snapshot taken before any such change is detected as stale at the swap.
        uint64_t revision = 0;
    };
    struct Stats {
        size_t chunksEdited = 0, chunksRebuilt = 0, voxelsChanged = 0;
        size_t facesRemoved = 0, facesAdded = 0, rowsMeshed = 0, sprigsAdded = 0;
        double facesMs = 0, sprigMs = 0, connectMs = 0, clusterMs = 0, setMs = 0, collapseMs = 0;
        double planMs = 0, rowsWallMs = 0, rowsGpuMs = 0;
        unsigned rowsParallel = 0;   // worker threads that planned + meshed the CPU rows (0 = one by one)   // facesMs = plan + rows (device wall, or the CPU executor)
        size_t uploadBytes = 0, residentMisses = 0;
        size_t connectFloods = 0;
        size_t blocksFilled = 0;     // F3.2b: blocks written whole   // F3.1: floods run (only when a block's "blocks sight" bit changed)
        bool onDevice = false;
        std::vector<size_t> rebuilt;   // chunk indices re-planned (faces / sprigs / connectivity recomputed near the edit)
        std::vector<size_t> changed;   // F3.5a: those whose lists actually changed (the ones assemble must rewrite)
        glm::ivec3 boxLo{2147483647}, boxHi{-2147483647 - 1};   // F7.6d: the edit's box (world voxels, clipped)
    };

    void clear() {
        ++m_layoutEpoch;
        m_chunks.clear();
        m_pool.reset();
        m_in.clear();
        m_sprigSlack = 0.25;
    }
    bool empty() const { return m_chunks.empty(); }
    size_t chunkCount() const { return m_chunks.size(); }
    const Chunk& chunk(size_t i) const { return m_chunks[i]; }
    /// Marks a chunk's current store as matching durable world storage.
    void markChunkSaved(size_t i) { if (i < m_chunks.size()) m_chunks[i].edited = false; }
    /// F3.2a: chunk i's voxels as a dense grid (dim + material), for the paths that need one (verify, replace_all).
    VoxelGrid dense(size_t i) const {
        VoxelGrid g;
        m_chunks[i].store.toGrid(g);
        return g;
    }
    size_t bytes() const;

    /// Starts a store for the chunks [lo, hi]. cards = leaf materials (no faces, sprigs); seeThrough = F2.10's set.
    void begin(glm::ivec3 chunkLo, glm::ivec3 chunkHi, int clusterBlocks, bool octantOrder, uint32_t sprigThreshold24);
    void setMaterialSets(const CardSet& cards, const CardSet& seeThrough) { m_cards = cards; m_seeThrough = seeThrough; }
    const CardSet& cards() const { return m_cards; }
    const CardSet& seeThrough() const { return m_seeThrough; }
    /// Adds a chunk as the region build made it (call in the build's chunk order): its grid, border and the GPU
    /// builder's output (faces + sprigs, any order).
    void addChunk(const RegionChunk& rc, const std::vector<PackedFace>& builderOut);
    /// Adds a uniform-air chunk without allocating/scanning a 256^3 dense grid.
    /// Empty authored worlds use this before saved PXF3 chunks are overlaid.
    void addEmptyChunk(glm::ivec3 chunk);
    /// F7.9c: addChunk's chunk without adding it (prepared off the swap frame), then inserted; rebox drops the chunks
    /// outside [lo, hi] and makes that the box (the pool and the resident keys start over); sprigParamsFor = the
    /// sprig parameters of a chunk at originVoxel; indexOf = the chunk's index or -1.
    Chunk makeChunk(const RegionChunk& rc, const std::vector<PackedFace>& builderOut) const;
    void insertChunk(Chunk&& c) { c.revision = ++m_revCounter; m_chunks.push_back(std::move(c)); }
    /// audit 6 S2: bumped by every re-box / clear (the region's layout changed under a running re-stamp)
    uint64_t layoutEpoch() const { return m_layoutEpoch; }
    void rebox(glm::ivec3 chunkLo, glm::ivec3 chunkHi);
    SprigParams sprigParamsFor(glm::ivec3 originVoxel) const;
    int indexOf(glm::ivec3 chunk) const { return index(chunk); }
    glm::ivec3 chunkLo() const { return m_lo; }
    glm::ivec3 chunkHi() const { return m_hi; }
    /// Replaces chunk i's faces and sprigs by a full builder output (the A/B reference for the incremental lists).
    void replaceFaces(size_t i, const std::vector<PackedFace>& builderOut);

    /// Sets every voxel p (world 1/8 m) in [lo, hi] with inside(p) to `material` (clipped to the region) and rebuilds
    /// incrementally. `gpu` (optional): the planned rows are re-meshed on the device against resident chunk grids
    /// (FaceBuilderGpu::rowsDelta, keyed per store generation and chunk); null = the CPU executor (meshRunsPlan).
    Stats apply(glm::ivec3 lo, glm::ivec3 hi, const std::function<bool(glm::ivec3)>& inside, uint8_t material,
                FaceBuilderGpu* gpu = nullptr, std::string* err = nullptr);
    /// F3.2b: a BOX edit (every voxel in [lo, hi]); blocks it covers entirely are written whole (BlockStore::fillBlock).
    Stats applyBox(glm::ivec3 lo, glm::ivec3 hi, uint8_t material, FaceBuilderGpu* gpu = nullptr,
                   std::string* err = nullptr);
    /// F5.5c: sets each listed voxel (world 1/8 m, clipped to the region) to its own material and rebuilds
    /// incrementally over the cells' box (the bodies lab's bake: one call per baked body).
    Stats applyCells(const std::vector<std::pair<glm::ivec3, uint8_t>>& cells, FaceBuilderGpu* gpu = nullptr,
                     std::string* err = nullptr);
    /// SolidTiledTerrain T1: a FIELD edit over [lo, hi] -- blockAt says, per 8^3 block, "all one material" (written
    /// whole), "untouched" (kFieldKeep, skipped) or mixed (-1: per voxel via materialAt, kFieldKeep = leave it).
    /// One rebuild per touched chunk however many blocks. A solid heightfield writes its interior as whole blocks.
    static constexpr int kFieldKeep = 255;
    Stats applyField(glm::ivec3 lo, glm::ivec3 hi, const std::function<uint8_t(glm::ivec3)>& materialAt,
                     const std::function<int(glm::ivec3)>& blockAt, FaceBuilderGpu* gpu = nullptr,
                     std::string* err = nullptr);
    /// Deferred faces (a definition load, feedback 2026-12-26 skytest): while on, edits write voxels, border bits and
    /// blocking as always but only RECORD each chunk's changed box (by chunk coordinate, so a re-box in between is
    /// safe); their Stats list the edited chunks in `rebuilt` (occupancy stays current) and nothing in `changed`.
    /// flushDeferredFaces rebuilds each recorded chunk ONCE over the union of its boxes -- the same faces as
    /// rebuilding after every edit (the incremental rebuild is exact for a superset box) -- and turns it off.
    void setDeferFaces(bool on) { m_deferFaces = on; }
    bool deferFaces() const { return m_deferFaces; }
    size_t deferredChunks() const { return m_deferred.size(); }
    Stats flushDeferredFaces(FaceBuilderGpu* gpu = nullptr, std::string* err = nullptr);
    /// F3.2b: the brush of size s (1, 2, 4, 8 voxels) whose cell holds world voxel `at` (brushCell). A size outside
    /// {1, 2, 4, 8} is refused: false and `err`.
    bool brush(glm::ivec3 at, int size, uint8_t material, Stats& st, FaceBuilderGpu* gpu = nullptr,
               std::string* err = nullptr);
    /// F3.2b: the first solid voxel along a ray (world 1/8 m voxel units; dir need not be normalised), within
    /// maxVoxels of the origin. normal = the face the ray entered through (0 if the origin is inside the voxel);
    /// distance in voxels along the normalised dir.
    struct PickHit {
        bool hit = false;
        glm::ivec3 voxel{0}, normal{0};
        double distance = 0.0;
        uint8_t material = 0;
        size_t steps = 0;   // voxels + skipped blocks visited
    };
    PickHit pick(glm::dvec3 origin, glm::dvec3 dir, double maxVoxels) const;
    /// F3.3: writes a saved chunk (same dims, materials in the region palette) into chunk i through the exact
    /// incremental rebuild (block by block where they differ; the neighbours' border planes follow) and marks it
    /// edited.
    Stats loadChunk(size_t i, const BlockStore& saved);
    /// docs/TreeSystemPlan.md phase 4: the GENERATOR write path -- generated voxels (world 1/8 m, region palette) that
    /// changed because G / the records moved. A voxel the player changed (its chunk has a base and store != base there)
    /// is kept; every other one is written, through the same exact incremental rebuild as an edit, but it is NOT a
    /// player edit: `edited` is unchanged and an edited chunk's base takes the new generated value (so the edit layer
    /// stays exactly the player's voxels at every moment, even between two plants of one re-stamp). kept = cells skipped.
    /// A player voxel that EQUALS the new generated value dissolves (audit 4 #6): the base takes it, so it stops being an
    /// edit. written (optional): every voxel whose GENERATED value moved, as (p, old generated value, new) -- written to
    /// the store, or (a kept player voxel) only under it in the base; the undo history follows both.
    /// The writable copies of edited chunks' bases persist across calls until endGenerated() (audit 4 #7: one copy per
    /// chunk per re-stamp, not per slice).
    struct GenWrite { glm::ivec3 p; uint8_t from, to; };
    Stats applyGenerated(const std::vector<std::pair<glm::ivec3, uint8_t>>& cells, size_t* kept = nullptr,
                         FaceBuilderGpu* gpu = nullptr, std::vector<GenWrite>* written = nullptr);
    void endGenerated();

    /// docs/TreeSystemPlan.md 4.7 (CHUNK-SWAP re-stamp): a chunk rebuilt WHOLE, off the main thread. `area`: the chunk's
    /// NEW generated voxels (region material ids) with a margin of `margin` voxels on every side -- the margin already
    /// carrying the neighbours' player voxels. store / base: the chunk as resident (base null = never edited). The
    /// player's voxels (store != base) are kept; everything else follows `area`. Faces by the CPU reference mesher the
    /// GPU builder must equal exactly (meshRuns + packFace, foliageSprigs when `sprig`). Pure: thread-safe.
    /// newBase: the new generated chunk (set for an edited chunk, else null). changes: every voxel whose GENERATED
    /// value moved (store -> new, or the base under a kept player voxel), for the undo history and the deferral test.
    struct WholeChunkSettings { CardSet cards, seeThrough; int clusterBlocks = 4; bool octant = true; bool sprigs = true;
                                SprigParams sprig; };
    static Chunk rebuildChunkWhole(const VoxelGrid& area, int margin, const BlockStore& store, const BlockStore* base,
                                   glm::ivec3 chunk, glm::ivec3 originVoxel, const WholeChunkSettings& s,
                                   std::shared_ptr<const BlockStore>* newBase, std::vector<GenWrite>* changes);
    /// 4.7: the changes ALONE (no meshing): what rebuildChunkWhole would list, cheaply -- the re-stamp's first pass finds
    /// which chunks change before meshing only those (+ neighbours). keptPlayer: player voxels the generated value moved
    /// under (the generator wanted something else there).
    static void diffChunkWhole(const VoxelGrid& area, int margin, const BlockStore& store, const BlockStore* base,
                               glm::ivec3 originVoxel, std::vector<GenWrite>& changes, size_t* keptPlayer = nullptr);
    WholeChunkSettings wholeChunkSettings(glm::ivec3 originVoxel) const {
        WholeChunkSettings w;
        w.cards = m_cards; w.seeThrough = m_seeThrough; w.clusterBlocks = m_clusterBlocks; w.octant = m_octant;
        w.sprig = sprigParamsFor(originVoxel);
        return w;
    }
    /// 4.7: replaces chunk i by a whole rebuilt one (same coordinate). `edited` is kept; the base becomes newBase when
    /// the chunk is edited. ++revision. The caller refreshes (occupancy, LOD, resident builder copy, assemble).
    /// phase 4 budget: `old` (optional) receives the replaced chunk, so the caller can free it off the main thread
    bool swapChunk(size_t i, Chunk&& c, std::shared_ptr<const BlockStore> newBase, Chunk* old = nullptr);
    /// F3.2b: the material of world voxel p (air outside the region).
    uint8_t voxelAt(glm::ivec3 p) const;
    /// false when the 8^3 block at world block coordinate b (world voxel b * 8) is all air or outside the region --
    /// lets column scans (template ground snap) skip empty space a block at a time.
    bool blockMayBeSolid(glm::ivec3 b) const;
    /// TreeSystemPlan phase 4 (rig read-back): the GENERATED value under world voxel p -- the edit layer's base where the
    /// chunk has one, else the store (never edited). voxelAt(p) != baseAt(p) = a player / structure voxel.
    uint8_t baseAt(glm::ivec3 p) const;
    /// F7.6d: the chunks whose voxels lie within `margin` voxels of the box [lo, hi] (none for an empty box)
    std::vector<size_t> chunksNear(glm::ivec3 lo, glm::ivec3 hi, int margin) const;
    /// F7.6d: the region's world voxel box
    glm::ivec3 voxelLo() const;
    glm::ivec3 voxelHi() const;
    /// F7.3: the store of engine chunk c (its voxel (0,0,0) = world voxel c * 256), nullptr when the region lacks it;
    /// and the region's chunk coordinates -- what VoxFound::WorldReads reads.
    const BlockStore* chunkStore(glm::ivec3 c) const {
        const int i = index(c);
        return i < 0 ? nullptr : &m_chunks[size_t(i)].store;
    }
    std::vector<glm::ivec3> chunkCoords() const {
        std::vector<glm::ivec3> out;
        for (const Chunk& ch : m_chunks) out.push_back(ch.chunk);
        return out;
    }

    /// Level 0 of pv (faces, clusters, chunk ranges, sprigs, connectivity) from the store; selectLevel(0). leafTex =
    /// the sprig texture per palette material. F2.17: level 0 is a FACE POOL image (FacePool): with `changed` (the
    /// chunks an edit rebuilt) only their spans are rewritten and pv.poolDirty names the ranges; without it (or on
    /// the first call, or when the pool overflows) every chunk is placed again (poolDirty.full).
    void assemble(Preview& pv, const std::vector<uint16_t>& leafTex, const std::vector<size_t>* changed = nullptr);
    const FacePool* pool() const { return m_pool.get(); }

    SprigParams sprigParams(size_t i) const;

private:
    int index(glm::ivec3 chunk) const;   // -1 = not in the store
    /// inside == nullptr: a BOX edit (blocks it covers entirely are written whole)
    /// source (F3.3, loadChunk): the voxels of chunk sourceChunk come from this store instead of `material`.
    Stats applyImpl(glm::ivec3 lo, glm::ivec3 hi, const std::function<bool(glm::ivec3)>* inside, uint8_t material,
                    FaceBuilderGpu* gpu, std::string* err, const BlockStore* source = nullptr,
                    size_t sourceChunk = SIZE_MAX,
                    const std::function<uint8_t(glm::ivec3)>* materialAt = nullptr,   // F5.5c: per voxel
                    // false for the 8^3 block whose min corner is this world voxel = no voxel of it is listed (the
                    // walk skips it); null = every block is walked
                    const std::function<bool(glm::ivec3)>* blockListed = nullptr,
                    // SolidTiledTerrain T1: for the 8^3 block whose min corner is this world voxel, a material
                    // (>= 0) when the whole block takes it (written as one uniform entry), kFieldKeep when the
                    // block is untouched (skipped), -1 when mixed (walked per voxel through materialAt, where
                    // kFieldKeep = leave the voxel as it is)
                    const std::function<int(glm::ivec3)>* blockAt = nullptr);
    std::vector<Chunk> m_chunks;
    glm::ivec3 m_lo{0}, m_hi{-1};
    bool m_generatorWrite = false;   // phase 4: applyImpl writes for the generator (no base snapshot, not `edited`)
    struct DeferredBox {   // one chunk's accumulated rebuild box (chunk-local, inclusive) and voxel box
        glm::ivec3 bLo{std::numeric_limits<int>::max()}, bHi{std::numeric_limits<int>::min()};
        glm::ivec3 vLo{std::numeric_limits<int>::max()}, vHi{std::numeric_limits<int>::min()};
        bool voxelEdited = false;
    };
    bool m_deferFaces = false;
    std::map<std::tuple<int, int, int>, DeferredBox> m_deferred;
    /// applyImpl's rebuild stage: re-plan + re-mesh every chunk with a non-empty box, into `st`.
    void rebuildStage(Stats& st, const std::vector<glm::ivec3>& bLo, const std::vector<glm::ivec3>& bHi,
                      const std::vector<glm::ivec3>& vLo, const std::vector<glm::ivec3>& vHi,
                      const std::vector<char>& voxelEdited, FaceBuilderGpu* gpu, std::string* err);
    uint64_t m_revCounter = 0;       // audit 6: never reset (chunk revisions never repeat)
    uint64_t m_layoutEpoch = 0;
    std::map<std::tuple<int, int, int>, std::shared_ptr<BlockStore>> m_genBaseW;   // phase 4: writable bases (by chunk)
    int m_clusterBlocks = 4;
    bool m_octant = true;
    uint32_t m_threshold24 = 0;
    uint64_t m_generation = 0;   // resident keys: generation << 20 | chunk index
    std::unique_ptr<FacePool> m_pool;   // F2.17: level 0's spans
    /// F3.1: each chunk's pool input, kept between edits (only the rebuilt chunks' are recomputed), and the Preview
    /// revision the last assemble produced (anything else touched the drawn arrays: copy whole).
    std::vector<PoolChunk> m_in;
    uint64_t m_assembledRevision = ~0ull;
    uint32_t m_sprigLayouts = 0;   // F3.1: times every sprig span was placed (the first assemble + overflows)
    double m_sprigSlack = 0.25;    // F3.1: slack per sprig span, x1.5 after each overflow
    bool m_legacyF31 = false;
    bool m_legacyBorder = false;
    bool m_legacyConnect = false;

public:
    /// F3.1 A/B: true = F2.17's edit path (rows over the whole slice width, the flood on every edit, every chunk's pool
    /// input rebuilt and the whole level image copied into the Preview). Same results, F2.17's cost.
    void setLegacyF31(bool on) { m_legacyF31 = on; }
    bool legacyF31() const { return m_legacyF31; }
    /// F3.5a A/B: true = F3.5's path (a neighbour re-planned whenever its border plane is written, every re-planned
    /// chunk assembled, the plan scanning every face). Same results.
    void setLegacyBorder(bool on) { m_legacyBorder = on; }
    bool legacyBorder() const { return m_legacyBorder; }
    /// F3.5b A/B: true = F3.5a's connectivity (the whole flood whenever a blocking bit flips). Same results.
    void setLegacyConnect(bool on) { m_legacyConnect = on; }
    bool legacyConnect() const { return m_legacyConnect; }
    size_t connectBytes() const;   // F3.5b: every chunk's labels and union-find
    uint32_t sprigLayouts() const { return m_sprigLayouts; }

private:
    void poolInput(size_t i);

public:
    /// FaceBuilderGpu::rowsDelta's resident key for chunk i of this store (unique across region builds).
    uint64_t residentKey(size_t i) const { return (m_generation << 20) | uint64_t(i); }

private:
    CardSet m_cards, m_seeThrough;
};

/// F5.5c: an area grid (any dims, materials as they are) as region chunks of 256^3: area voxel p is region voxel
/// p + offset (offset >= 0). Chunks [0, *chunkHi]; chunk c's originVoxel = c * 256; every voxel outside the area is
/// air and so is every border plane outside the region; inner border planes come from the neighbour chunk.
std::vector<RegionChunk> areaRegionChunks(const VoxelGrid& area, glm::ivec3 offset, glm::ivec3* chunkHi);

}  // namespace Phyxel::Core::VoxFound
