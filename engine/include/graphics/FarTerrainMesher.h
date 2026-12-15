#pragma once

#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "graphics/FarTerrainTypes.h"
#include <memory>
#include <mutex>
#include <vector>

namespace Phyxel::Core::VoxFound { class FloraSpeciesTable; class FloraRecordIndex; }

namespace Phyxel {
namespace Graphics {

/// docs/TreeSystemPlan.md §3.6 (phase 2d): a forge-v2 placement's far instance -- its far row, its own height and crown at
/// its life state, the bare shape class once its leaves are gone. False = no far instance (not a tree / palm /
/// succulent, gone, unborn, or under kFarFloraMinHeightM).
struct FarFloraSize { int row = -1; double heightM = 0, crownM = 0; uint32_t shapeClass = 0; int bucket = 0; };
bool farFloraSize(const Core::VoxFound::FloraSpeciesTable& table, bool regrowth, const WorldGenerator::FloraPlacement& p,
                  FarFloraSize& out, double growthG = 0.0,   // growthG: the world's G (§3.4), as the stamp uses
                  const WorldGenerator* gen = nullptr);      // given: the life comes from gen->floraLifeOf (records)

/// docs/TreeSystemPlan.md phase 4: see FarTileMesh::floraPlan.
struct FarFloraPlan { std::vector<WorldGenerator::FloraPlacement> cells; };

/// Pure-CPU far-terrain tile mesher: samples WorldGenerator::sampleSurface over a
/// 64x64 column grid and emits blocky quantized columns — greedy-merged top faces,
/// exact side walls between columns of differing quantized height, and border skirts
/// that hang below tile edges (covers cross-ring quantization cracks).
///
/// No Chunk objects, no physics, no light BFS. Designed to run on the far-terrain
/// worker thread: owns a PRIVATE WorldGenerator copy (sampleColumn is non-const —
/// never share the streaming generator across threads).
class FarTerrainMesher {
public:
    static constexpr int kColumns    = 64;  ///< columns per tile side
    static constexpr int kSkirtSteps = 2;   ///< skirt depth in units of step
    /// Every tile's geometry is pushed this far BELOW its quantized surface so far
    /// terrain sits strictly under coincident real-chunk surfaces at all view angles
    /// (docs/FarRepresentationProviders.md compositing layer; the pipeline depth bias
    /// alone left flat top-down overlaps bleeding through). Coarser rings drop an extra
    /// 0.01/ring for cross-ring ordering. Kept small — invisible on ±step-quantized LOD.
    static constexpr float kBelowSurfaceBias = 0.5f;

    FarTerrainMesher(std::unique_ptr<WorldGenerator> generator, FarMaterialResolver resolver);
    ~FarTerrainMesher();

    /// Top surface plane of a column, quantized DOWN to a multiple of step. The real
    /// voxel surface plane is surfaceY + 1; quantizing down guarantees far terrain never
    /// rises above real chunk geometry, so real chunks always win the depth test in the
    /// near/far overlap band. Result is in (surfaceY + 1 - step, surfaceY + 1].
    static int quantizeTop(int surfaceY, int step);
    /// WaterCore 65.3 red control: the near rings bounded by the whole-cube surface only (the rule before 65.3)
    static inline bool s_cubeBoundForTest = false;

    /// M7-I2's control (the fifth audit, pm_chain715.txt): bridge decks on (the default) or off - a tile built with
    /// them off is the tile built with them on less its deck quads.
    void setBridgeDecksEnabled(bool on) { m_bridgeDecks = on; }
    /// O65's control (pm_chain720.txt): the tree plan thinned BEFORE the column samples (the default) or after, as
    /// it was - the two must give the same trees.
    void setFloraPreFilter(bool on) { m_floraPreFilter = on; }
    /// M7-I4 (pm_chain727.txt): the building boxes a tile draws the part of that lies inside it (thread-safe like
    /// setTreeExclusions). WHICH buildings get a box is the caller's (decisions D92 / D93) - nothing sets any yet.
    void setMassingBoxes(std::vector<FarMassBox> boxes);

    /// Build the mesh for one tile. Tile world size = kColumns * step; world origin =
    /// (key.x, key.z) * tileSize. Deterministic for a given generator config.
    FarTileMesh buildTile(const FarTileKey& key, int step);

    /// Impostor range: tree instances are planned for tiles with step <= this (rings whose
    /// bands sit inside ~2 km). Beyond that a tree is sub-pixel and the cost is pure waste.
    static constexpr int kTreeMaxStep = 8;

    /// World-XZ rects (minX, minZ, maxX, maxZ) where planTrees must not place trees —
    /// placed-structure footprints (the near field has none there either: structure builds
    /// edited those chunks). Thread-safe: called from the main thread, read on the worker.
    void setTreeExclusions(std::vector<glm::vec4> rects);

    /// docs/TreeSystemPlan.md phase 4: the world's flora state (G, the records) for the trees planned from now on.
    /// Thread-safe: called from the main thread; the worker applies it at the start of its next tile. epoch = the
    /// caller's state counter, stamped on every mesh built after it lands (FarTileMesh::floraEpoch).
    void setFloraState(double growthG, std::shared_ptr<const Core::VoxFound::FloraRecordIndex> records, uint64_t epoch,
                       std::vector<WorldRecipe::FloraStandAgeOverride> standAge = {});
    /// A resident tile's trees re-planned from its kept plan at the current flora state (no terrain, no water). plan
    /// null = the plan itself is stale (a stand-age override changed the planned ages): planned afresh (flora only).
    FarTileMesh rebuildTrees(const FarTileKey& key, int step, float yBias, std::shared_ptr<const FarFloraPlan> plan);

private:
    void syncFloraState();   // worker: apply a pending setFloraState
    void treesFromPlan(FarTileMesh& mesh, const FarFloraPlan& plan, float yBias);
    /// Fill mesh.trees from the deterministic flora plan (world-look A1 rethink): filter to
    /// tree-class templates, subsample by ring coarseness, anchor to the tile's quantized
    /// surface (never floating — the exact defect the chunk-squash representation had).
    void planTrees(FarTileMesh& mesh, float yBias);

    std::unique_ptr<WorldGenerator> m_generator;
    FarMaterialResolver m_resolveTex;
    std::vector<glm::vec4> m_treeExclusions;   // guarded by m_exclusionMutex
    std::vector<FarMassBox> m_massBoxes;       // guarded by m_exclusionMutex
    mutable std::mutex m_exclusionMutex;
    bool m_bridgeDecks = true;
    bool m_floraPreFilter = true;
    // phase 4: the pending flora state (guarded by m_exclusionMutex) and the one the worker's generator holds
    bool m_floraPending = false;
    double m_pendingG = 0;
    std::shared_ptr<const Core::VoxFound::FloraRecordIndex> m_pendingRecords;
    std::vector<WorldRecipe::FloraStandAgeOverride> m_pendingStand;
    uint64_t m_pendingEpoch = 0, m_floraEpoch = 0;
};

} // namespace Graphics
} // namespace Phyxel
