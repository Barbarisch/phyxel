#pragma once

#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "core/SettlementMap.h"
#include "core/WorldForgeLedger.h"

namespace Phyxel {
namespace Core {

// M7-I4b (docs/evidence/worldforge_v2/m3c_chains/pm_chain729.txt): WHICH buildings get a far massing box - the lots
// the ledger marks realized (decision D92 b, PROPOSED), sized from the site's stored map. Header-only, no chunk, no
// graphics type: a host turns these into the far mesher's boxes.
namespace WorldForgeMassing {

/// The height the settlement build gives every storey (SettlementBuildService passes {"height": 3} for each lot's
/// program). The build's own number - NOT GROUNDED. A typology that declares a storey height (room_program.json
/// `story_height`, M5f-3b) is built at that instead; none shipped does.
constexpr int kBuiltStoreyCubes = 3;

struct Box {
    glm::ivec3 min{0}, max{0};   ///< world cubes, inclusive
    std::string material;
    int site = -1, lot = -1;
};

struct Result {
    std::vector<Box> boxes;
    int lotsWithoutAFloor = 0;   ///< realized lots whose map row has neither a seat nor a terrace level: no box
};

/// `storeyCubesOf(typology)` returns a typology's declared storey height, or 0 for "not declared" (then the build's).
template <typename StoreyFn>
inline Result boxesFor(const WorldForgeLedger& ledger, StoreyFn storeyCubesOf) {
    Result out;
    for (const auto& e : ledger.sites) {
        if (e.status != "built" || !e.map.is_object() || !e.lots.is_array()) continue;   // a refused or unbuilt site: no box
        const SettlementMap map = SettlementMap::fromJson(e.map);
        // the ledger's rows are in the build queue's order; a row names its PLOT - the map's lot id
        for (const auto& row : e.lots) {
            if (!row.is_object() || row.value("status", std::string()) != "realized") continue;
            const int plot = row.value("plot", row.value("lot", -1));
            for (const auto& l : map.lots) {
                if (l.id != plot) continue;
                int top = 0;
                if (l.hasSeat) top = l.padY; else if (l.hasTerrace) top = l.terraceY; else { ++out.lotsWithoutAFloor; break; }
                const int declared = storeyCubesOf(l.typology);
                const int storey = declared > 0 ? declared : kBuiltStoreyCubes;
                Box b;
                b.site = e.id; b.lot = row.value("lot", -1);
                b.min = {map.originX + l.footprint.x, top + 1, map.originZ + l.footprint.z};
                b.max = {map.originX + l.footprint.x + l.footprint.w - 1, top + std::max(1, l.stories) * storey, map.originZ + l.footprint.z + l.footprint.d - 1};
                // O67 (pm_chain736.txt): the row's BUILT extent, where the ledger carries it - the box is as tall as
                // what was built (roof and all); the footprint stays the map's (the registered rect holds eaves and steps)
                if (row.contains("bounds") && row["bounds"].is_array() && row["bounds"].size() == 6 && row["bounds"][4].is_number_integer())
                    b.max.y = std::max(b.min.y, row["bounds"][4].get<int>());
                b.material = (l.style.find("stone") != std::string::npos) ? "StoneBricks" : "WoodPlanks";   // DESIGN: two materials by style name
                out.boxes.push_back(std::move(b));
                break;
            }
        }
    }
    return out;
}

inline Result boxesFor(const WorldForgeLedger& ledger) {
    return boxesFor(ledger, [](const std::string&) { return 0; });
}

}  // namespace WorldForgeMassing
}  // namespace Core
}  // namespace Phyxel
