#pragma once
// ============================================================================
// IslandCheck -- find disconnected / unsupported pieces among the cells a level's templates painted
// (feedback 2026-12-22 skytest: 123 tiled templates all needed allow_floating, and nothing warned about pieces that
// were really airborne). docs/IslandCheck.md.
//
// Input: every cell painted by each template (its owner = the template's label). The cells are split into
// 6-connected components (across templates: neighbouring tiles that touch join one component). A component is
// SUPPORTED when any of its cells has a solid world neighbour that no template painted (terrain, a heightfield, a
// fill) or sits on the editable region's floor. When nothing is supported (a world built only from templates), the
// largest component is the ground. Every other component is an ISLAND, reported with its cell count, bounds,
// materials, the templates it spans and its gap to the first solid cell below. An island whose every template set
// allow_islands is reported as allowed, never warned about.
// ============================================================================
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace Phyxel::Core::VoxFound {

/// A template's `# object:` declarations (index = the object's index in the template; [0] = none).
struct IslandObject {
    std::string name;
    std::vector<std::string> supportedBy;   ///< object names (any template): supported when one of them is
    bool allowIsland = false;               ///< an audited allowance - reported, never silent
    std::string reason;
};

struct IslandOwner {
    std::string label;
    bool allowIslands = false;
    std::vector<IslandObject> objects;
};

struct IslandCell {
    glm::ivec3 p;
    uint8_t material;
    uint32_t owner;
    uint64_t object = 0;   ///< logical object (islandObjectKey; 0 = none): a supported object supports all its pieces
};

/// One key per (placed template, `# object:` index); 0 when the cell has no object.
inline uint64_t islandObjectKey(uint32_t owner, uint16_t object) {
    return object ? ((uint64_t(owner) + 1) << 16) | object : 0;
}

struct IslandReport {
    struct Island {
        size_t cells = 0;
        glm::ivec3 lo{0}, hi{0};
        std::vector<std::pair<uint8_t, size_t>> materials;   ///< most common first
        std::vector<uint32_t> owners;                          ///< templates whose cells it holds
        int gapBelow = -1;                                     ///< voxels from its lowest cells down to solid; -1 none
        bool allowed = false;
        std::vector<std::string> objects;        ///< `# object:` names it holds
        std::vector<std::string> reasons;        ///< allow_island reasons, when allowed by marker
        std::vector<std::string> unmetSupport;   ///< supported_by names that did not hold it up
    };
    size_t totalCells = 0, components = 0, supported = 0;
    size_t supportedByObject = 0;   ///< components supported only through another piece of their logical object
    size_t supportedByNamed = 0;    ///< components supported through a `supported_by=` declaration
    size_t allowedByMarker = 0;     ///< islands allowed by an `allow_island reason=` declaration
    bool groundIsLargest = false;   ///< nothing touched outside geometry; the largest component counted as ground
    std::vector<Island> islands;    ///< largest first
};

struct IslandQuery {
    /// Is this cell solid in the world? Called only for cells no template painted, and below islands.
    std::function<bool(const glm::ivec3&)> solid;
    int floorY = INT32_MIN;   ///< a component with a cell at this y rests on the region floor
    int maxGapScan = 512;     ///< voxels scanned below an island for its gap (64 m)
};

/// Cells may repeat (overlapping templates); the last one wins the cell.
IslandReport findIslands(std::vector<IslandCell> cells, const std::vector<IslandOwner>& owners, const IslandQuery& q);

/// Readable report: metres, material names via `materialName`, labels via `owners`. `maxListed` caps the list.
nlohmann::json islandReportJson(const IslandReport& r, const std::vector<IslandOwner>& owners, int voxelsPerM,
                                const std::function<std::string(uint8_t)>& materialName, size_t minCells,
                                size_t maxListed);

} // namespace Phyxel::Core::VoxFound
