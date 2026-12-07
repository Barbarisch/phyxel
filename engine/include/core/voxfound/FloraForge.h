#pragma once
// docs/TreeSystemPlan.md phase 1a: a FAITHFUL C++ port of tools/tree_forge.py (no age yet) on the 1/8 m grid.
//
// One algorithm (space colonization + Murray's-law radii + root flare + palm fronds + leaf clusters), its parameter
// presets (oak, autumn, birch, jungle, pine, spruce, fir, acacia, willow, palm, dead, bush, redwood, elder_oak,
// enchanted_oak) and tiers (forest, hero), exactly as the Python defines them. Parity is STATISTICAL, not bitwise:
// the Python draws from Mersenne Twister seeded by a string; this draws from SplitMix64 seeded by a hash of the same
// string, so a given seed gives a different (equally valid) tree. The parity test compares size, cell counts and
// proportions over several seeds per preset (tests/core/FloraForgeTest.cpp).
//
// Departures from the Python, each a decision recorded in the plan's Progress section:
//  - nearest-node queries are INCREMENTAL (each attractor keeps its nearest node and is compared only against the nodes
//    created since): exact (same tie rule: lowest index at the minimum distance) and O(attractors x new nodes) per step,
//    which replaces the planned spatial hash;
//  - after rasterization, cells not 6-connected to the stem base are removed (the plan's connectivity criterion;
//    clipping roots at y = 0 could strand a few). The count removed is reported.

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <condition_variable>
#include <list>

#include <glm/glm.hpp>

namespace Phyxel::Core::VoxFound {

/// Every parameter of tree_forge.default_params, in metres (the Python's "cube units" are metres).
struct ForgeParams {
    std::string logMat = "Log", leafMat = "Leaf";
    std::string envelope = "dome";           // dome | cone | column | sphere | umbrella | weeping
    glm::dvec3 crownCenter{0.0};
    double canopyR = 0, canopyH = 0;
    int attractors = 0;
    double influence = 0, kill = 0, step = 0;
    double upTropism = 0.25, jitter = 0.35;
    int maxIter = 220;
    double crook = 0.25;
    double trunkR = 0, rMin = 0.09, murrayN = 2.5;
    double leafR = 0, leafBelowR = 0.42, leafDensity = 0.55;
    int leafRes = 2;                          // cells (grid 8 default 2 = 1/4 m clumps)
    bool fronds = false;
    int frondsMin = 0, frondsMax = 0;
    double frondLen = 0, frondR = 0.24;
    std::string frondMat = "Leaf";
    double rootFlare = 1.6, rootFlareH = 0;
    int rootCountMin = 4, rootCountMax = 7, rootLenMin = 2, rootLenMax = 4;
    double rootSpread = 1.15;
    int grid = 8;                             // cells per metre
};

/// A library entry / CLI request (tools/forge_library.json fields). Overrides are applied last, like the Python's.
struct ForgeRequest {
    std::string preset = "oak";
    double height = 15;
    int seed = 0;
    std::string tier = "forest";
    // optional overrides (NaN / -1 / empty = not set)
    double canopyR = -1, leafDensity = -1;
    int leafRes = -1, attractors = -1;
    std::string leafMat;
};

/// Builds the parameters exactly as tree_forge.build_tree does (defaults -> preset -> tier -> grid -> overrides).
/// Returns false (+ reason) for an unknown preset or tier.
bool forgeParams(const ForgeRequest& r, ForgeParams& out, std::string* why = nullptr);
std::vector<std::string> forgePresets();

struct ForgeNode {
    glm::dvec3 pos{0.0};
    int parent = -1;
    double radius = 0;
    bool root = false, frond = false;
    std::vector<int> children;
};

/// The plant on the 1/8 m grid: a dense box of material indices into `palette` (0 = air). Cell (i, j, k) of the box
/// is world cell origin + (i, j, k); world cell (0, 0, 0) holds the stem base (the skeleton root at (0, 0, 0) m).
struct ForgedPlant {
    glm::ivec3 origin{0};                 // cell coordinates of box cell (0, 0, 0), relative to the stem base
    glm::ivec3 dim{0};
    std::vector<uint8_t> mat;             // dim.x * dim.y * dim.z, index (z + dim.z * (y + dim.y * x))
    std::vector<std::string> palette{"air"};
    size_t nodes = 0;
    size_t cells = 0, woodCells = 0, leafCells = 0;
    size_t strandedRemoved = 0;           // cells removed as not 6-connected to the stem base
    size_t idx(glm::ivec3 c) const { return size_t(c.z) + size_t(dim.z) * (size_t(c.y) + size_t(dim.y) * size_t(c.x)); }
    uint8_t at(glm::ivec3 worldCell) const {
        const glm::ivec3 c = worldCell - origin;
        if (c.x < 0 || c.y < 0 || c.z < 0 || c.x >= dim.x || c.y >= dim.y || c.z >= dim.z) return 0;
        return mat[idx(c)];
    }
    size_t memoryBytes() const { return mat.size() + palette.size() * 32 + sizeof(*this); }
};

/// The whole generator (skeleton, radii, roots, fronds, rasterization, foliage, ground clip, connectivity).
ForgedPlant forgePlant(const ForgeParams& p, const std::string& rngKey, std::vector<ForgeNode>* skeleton = nullptr);
/// Convenience: params from the request, RNG keyed like the Python ("forge:preset:height:seed:tier:attractors").
ForgedPlant forgePlant(const ForgeRequest& r, std::string* why = nullptr, std::vector<ForgeNode>* skeleton = nullptr);

/// Summary statistics shared by the parity test and the CLI's JSON (same definitions as tools/flora_g8_measure.py:
/// H = top cell to bottom cell + 1, reach = farthest cell centre from the stem centre at 1.5 m above the lowest cell).
struct ForgeStats {
    double heightM = 0, reachM = 0, leafBaseM = -1;
    size_t cells = 0, woodCells = 0, leafCells = 0, nodes = 0;
};
ForgeStats forgeStats(const ForgedPlant& p);
/// true when every non-air cell is 6-connected to a cell of the stem base (y = 0 row under the root).
bool forgeConnected(const ForgedPlant& p, size_t* unreached = nullptr);
/// The `.voxel` grid-8 template text (tools/voxgrid.emit_grid's format: `# grid: 8`, B/V lines, rebased to 0).
std::string forgeToVoxelText(const ForgedPlant& p, const std::vector<std::string>& header = {});

/// §9: a process-wide LRU of generated plants with a memory cap, SINGLE-FLIGHT: concurrent requests for the same key
/// wait for one generation instead of each generating it.
/// 4.13 (measured: a forest chunk's 127 plants as DENSE boxes need ~590 MB > the 512 MB cap, so a re-stamp of the
/// SAME state regenerated all 127): every entry keeps its plant RUN-LENGTH ENCODED (a plant box is mostly air) under
/// `capBytes`; the dense plants are a hot tier under `hotBytes` -- a hot miss decompresses (~ms), never regenerates
/// (~40 ms / plant). A plant still held by a caller is found through a weak pointer.
class FloraCache {
public:
    using Ptr = std::shared_ptr<const ForgedPlant>;
    explicit FloraCache(size_t capBytes = size_t(512) << 20, size_t hotBytes = size_t(96) << 20)
        : m_cap(capBytes), m_hotCap(hotBytes) {}
    Ptr get(const std::string& key, const std::function<ForgedPlant()>& make);
    size_t generations() const;   // generations started (under the lock)
    size_t bytes() const;         // compressed + hot dense bytes
    size_t entries() const;
    size_t decompressions() const;
    size_t compressedBytes() const;   // 4.13: the run-length tier alone (capped by capBytes)
    size_t hotBytes() const;          // the dense hot tier (capped by hotBytes, at least one entry)
    void clear();
    static FloraCache& global();
private:
    struct Slot {
        Ptr value;                            // the dense plant (hot tier) -- may be dropped
        std::weak_ptr<const ForgedPlant> weak;
        std::vector<uint32_t> rle;            // (run << 8) | material, the plant's `mat` in order
        ForgedPlant meta;                     // everything but `mat`
        bool ready = false, hot = false;
        size_t denseBytes = 0, rleBytes = 0;
        std::list<std::string>::iterator lru, hotIt;
    };
    Ptr inflateLocked(Slot& s);               // the dense plant from the slot (weak / decompress), made hot
    void trimLocked();
    mutable std::mutex m_mu;
    std::condition_variable m_cv;
    std::unordered_map<std::string, std::shared_ptr<Slot>> m_map;
    std::list<std::string> m_lru;      // every ready entry, front = most recent
    std::list<std::string> m_hot;      // entries holding their dense plant, front = most recent
    size_t m_bytes = 0, m_cap;         // compressed bytes
    size_t m_hotBytes = 0, m_hotCap;   // dense bytes held by the hot tier
    size_t m_generations = 0, m_decompressions = 0;
};

}  // namespace Phyxel::Core::VoxFound
