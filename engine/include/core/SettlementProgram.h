#pragma once

// ============================================================================
// SettlementProgram — period-grounded settlement morphology presets
// (resources/settlement_program.json).
//
// The settlement-tier analog of RoomProgram: eras -> tiers (hamlet / village /
// town / city), each tier ONE data preset of the shared layout algorithm family
// (Forge rule 4: one algorithm, many presets — era/tier variation is DATA, not
// new C++). Units = cubes (1 m). Every value carries provenance in `sources`;
// the loader flags unsourced tiers. UNKNOWN era/tier resolves to nullptr — the
// caller must surface that as an error, never silently default (the era hook
// stays honest).
// ============================================================================

#include <map>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

#include "core/TownWall.h"   // TownWallSpec (tier `walls` block)

namespace Phyxel {
namespace Core {

/// Street-network preset for a tier. main_width == 0 => no formal street (cluster form).
struct StreetSpec {
    int         mainWidth = 0;   ///< main-street paved width (cubes)
    int         laneWidth = 0;   ///< secondary-lane paved width (cubes)
    std::string material = "Dirt";  ///< paving material (must exist in materials.json)
    bool        backLanes = false;  ///< burgage back lanes behind the plot rows (town+)
    /// M5f-2b (pm_chain348 PL.11): with ONE arriving road the main street runs from the entry along its own edge to
    /// the site's mid-line and then straight through the middle (`street.through_middle`). Absent / false = the rule
    /// every medieval tier uses: the cheapest path to the far edge's middle half, which can stop a quarter of the
    /// depth in - too close to the edge for a deep strip plot on that side.
    bool        throughMiddle = false;
};

/// Plot (toft) sizing. Frontage is ALWAYS derived from the assigned typology's grounded
/// width ("from_typology" — the burgage principle); only depth + spacing are tier data.
struct PlotSpec {
    int depthMin = 10;  ///< toft depth back from the street (cubes)
    int depthMax = 14;
    int sideGap = 1;    ///< gap between adjacent plots along the street (0 = contiguous burgage row)
};

/// Yard between the street edge and the building front (also the side margins inside the plot).
struct SetbackSpec {
    int min = 1;
    int max = 2;
};

/// M5a: the interest-map bells of the settlement planner (Emilien 2012 gives the FORMS - a bell per factor,
/// multiplied; the parameters are the tier's data, each with a `sources` entry: GROUNDED where the program
/// already carried the number, REASONED where not). Units: cubes. Absent block = the defaults below.
struct BellSpec {
    int   roadPreferredU = 3;    ///< the door's preferred distance to its way (the front yard: setback.max)
    int   roadSpreadU = 14;      ///< the bell's spread (a toft's depth: plot.depth_max)
    float roadFloor = 0.0f;      ///< M5b-1: the road factor never drops below this (street tiers: a lot off every
                                 ///< way stays a candidate and gets a lane - the growth's infill; 0 = the hamlet's bell)
    int   reliefHalfU = 3;       ///< the slope bell's half-width in relief cubes over the lot (half the buildable cap)
    int   waterPreferredU = 16;  ///< the water bell's centre (near, not in)
    int   waterSpreadU = 16;
    float waterFloor = 0.3f;     ///< the water factor never drops below this (a croft far from water still builds)
    int   socialGapU = 3;        ///< the preferred gap to the nearest seated lot (plot.side_gap + 2)
    int   socialSpreadU = 14;
    /// M5f-2a (pm_chain332 PL.6): how the sociability bell measures. false (the default, every medieval tier): from the
    /// candidate's CENTRE to the nearest seated lot's edge, preferred gap + half the toft's depth - right for a wide,
    /// shallow toft. true (`"measure": "edge"`): the clear distance between the two parcels, preferred gap - needed by
    /// a narrow, deep parcel (the Roman strip lot), which the centre measure spaces 7 cubes apart whatever the data says.
    bool  socialFromEdge = false;
};

/// Public/communal features a tier provides (assets land in later phases).
struct PublicSpec {
    bool well = false;
    int  marketW = 0;  ///< market square dims; 0 = no square
    int  marketD = 0;
    int  stalls = 0;   ///< market stalls dressed onto the square's corner pads (0 = none)
    bool statue = false;  ///< civic statue at the square centre (city); well moves to a pad
};

/// One settlement tier: a complete, grounded preset for the layout algorithm.
struct SettlementTierPreset {
    std::string era;         ///< owning era key (e.g. "medieval")
    std::string name;        ///< tier key (e.g. "village")
    std::string description;
    std::string morphology;  ///< "cluster" | "main_street" | "semi_organic" | "grid" (M5f-3a) - any other is refused by the planner (O41)

    int buildingsMin = 3;
    int buildingsMax = 8;
    /// Site size (cells) the building range was tuned and verified on (JSON "reference_site").
    /// 0 = none: the range is absolute. See scaleForSite().
    int referenceSiteW = 0;
    int referenceSiteD = 0;

    StreetSpec  street;
    PlotSpec    plot;
    SetbackSpec setback;
    BellSpec    bells;       ///< M5a: the planner's interest bells (absent block = defaults)

    /// typology -> weight for the deterministic per-plot draw. Keys must exist in
    /// room_program.json (referential integrity, gated by SettlementProgramTest).
    std::map<std::string, int> typologyWeights;

    /// City tier: the shop-heavy palette drawn INSIDE the core ring around the market square
    /// (trades cluster on the market place — the burgage-rent gradient). Empty = no ring split.
    std::map<std::string, int> coreTypologyWeights;

    /// Per-typology COUNT caps (CityForgePlan M4): weights set flavour, caps bind counts —
    /// a quarter supports a few of each trade, not 16 smithies (measured at density 1.5).
    /// A capped typology's draw redraws; absent from the map = uncapped. Empty = legacy.
    std::map<std::string, int> typologyCaps;
    int coreRing = 0;      ///< core-ring radius (cubes) around the square centre; 0 = unused

    /// M5c-2 (D57 PROPOSED): the typologies whose lot carries a CROFT behind it (`crofts.typologies`). Empty = the
    /// tier plans none (town, city: the burgage's garden tail is the plot itself).
    std::vector<std::string> croftTypologies;
    bool hasCroft(const std::string& typology) const {
        for (const auto& t : croftTypologies) if (t == typology) return true;
        return false;
    }
    int blocksMin = 18;    ///< secondary-street spacing range (cubes) — the jittered city blocks
    int blocksMax = 30;

    PublicSpec pub;

    /// Circuit wall (CityForgePlan M7, place_town_wall #42). Absent `walls` block =
    /// disabled = legacy behaviour (no wall planned, no world edits).
    TownWallSpec walls;

    /// Share of eligible plots that get a perimeter fence (CityForgePlan M3). Eligibility
    /// (core ring, building clearance) is decided by shouldFencePlot; absent key = 1.0 = the
    /// legacy everything-fenced behaviour.
    double fenceFraction = 1.0;
    /// M0: the fence material (fences.material; absent = "Log", the shipped picket). A
    /// literal "Log" lived in the fence unit; eras/tiers now say what their fences are.
    std::string fenceMaterial = "Log";

    std::map<std::string, std::string> sources;  ///< per-value provenance (grounding rule)

    bool hasSource(const std::string& key) const { return sources.find(key) != sources.end(); }
};

/// CityForgePlan M3b — the caller's DENSITY lever ("a very dense city"): scale a tier preset
/// toward tighter blocks, shallower plots, smaller setbacks and more buildings (density > 1)
/// or the reverse (density < 1). density is clamped to [0.5, 2.0]; density == 1.0 returns the
/// preset UNCHANGED (identity — legacy calls stay byte-compatible). Bounded so no scaled value
/// can break a layout invariant (blocks >= 8, plot depth >= 6, side gap >= 0, fraction 0..1).
SettlementTierPreset applyDensity(const SettlementTierPreset& t, double density);

/// Grow the building cap with the SITE: a tier's buildings.max is tuned on its reference site, so a
/// larger site allows proportionally more (max x site area / reference area). Scale-UP only: a site at
/// or below the reference keeps the tier exactly as tuned. Without it the cap was a fixed ceiling, so
/// a 192x192 city stopped at the same 72 buildings as a 160x160 one (PerfProgram 2026-09 section 16).
/// Bounded at 400, the same bound applyDensity uses. Identity when the tier has no reference site.
SettlementTierPreset scaleForSite(const SettlementTierPreset& t, int siteW, int siteD);

class SettlementProgramRegistry {
public:
    bool loadFromFile(const std::string& path);
    bool loadFromJson(const nlohmann::json& j);  // {"eras": {era: {"tiers": {tier: {...}}}}}

    /// Resolve (era, tier) -> preset, or nullptr if EITHER is unknown. The caller surfaces
    /// nullptr as an error listing known eras/tiers — never a silent default.
    const SettlementTierPreset* get(const std::string& era, const std::string& tier) const;

    std::vector<std::string> eras() const;
    std::vector<std::string> tiers(const std::string& era) const;
    size_t size() const { return m_tiers.size(); }
    void clear() { m_tiers.clear(); }

private:
    static SettlementTierPreset parse(const std::string& era, const std::string& tier,
                                      const nlohmann::json& rec);

    std::map<std::string, SettlementTierPreset> m_tiers;  ///< key = era + "/" + tier
};

} // namespace Core
} // namespace Phyxel
