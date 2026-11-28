#pragma once

// ============================================================================
// RoomProgram — period-grounded room/building sizing (resources/room_program.json).
//
// Structure Generation v2, the building-tier ruler for ROOMS (the analog of
// DimensionCanon for objects). MEDIEVAL frame: sizes derive from the BAY (the
// structural module) + house typology (croft / longhouse / hall_house /
// manor_hall), NOT from modern residential area tables. Units = cubes (1 m).
// Every value carries per-value provenance in `sources` (the grounding rule);
// the loader flags any program lacking citations.
// ============================================================================

#include <map>
#include <set>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

// ---- M6 CIRCULATION GRAMMAR ------------------------------------------------
// How a room may be ENTERED, which is what makes a floor plan usable rather than
// merely connected. The rule a real building obeys: you reach a PRIVATE room from
// circulation or a public room — never by walking through someone else's bedroom.
//
// Per-PURPOSE engine data (the passRank/mountFor pattern); room_program.json may
// override per room with "access".
enum class AccessClass {
    Public,       ///< the shared rooms of the house: hall, taproom, salesroom, living
    Circulation,  ///< exists to be walked through: passage, landing, gallery, screens
    Private,      ///< a person's own room: bedchamber, solar, chamber
    Service,      ///< working/storage space: kitchen, byre, store, buttery, pantry
};

/// Access class for a free-text room purpose (substring-matched like the
/// furnishing recipes' canonicalPurpose). Unknown purposes read as Public — the
/// permissive default, so an unclassified room never fabricates a violation.
AccessClass accessClassFor(const std::string& purpose);
const char* accessClassName(AccessClass a);

/// One room in a typology, sized by the structural bays it occupies.
struct RoomSpec {
    std::string id;
    std::string purpose;
    double      bays = 1.0;
    /// M8: is this room part of what makes the typology WORK? A tavern without a
    /// taproom is not a tavern. Required rooms are enforced by the program gate;
    /// optional ones may be dropped when the footprint cannot carry them.
    /// Defaults TRUE — every room a typology declares today is there on purpose,
    /// so silence must not quietly demote existing content.
    bool        required = true;
};

/// Window-opening generation rule for a typology (JSON key "windows"). ABSENT or
/// invalid => the typology generates NO windows: sizes/densities are grounded facts
/// that must be declared (with sources) in room_program.json — the engine invents
/// no defaults.
struct WindowSpec {
    int    width = 0;            ///< opening width in cubes
    int    height = 0;           ///< opening height in cubes
    double perBay = 0.0;         ///< windows per structural bay on each qualifying wall
    std::string walls = "long";  ///< "long" (walls parallel to the long axis) | "all"
    std::string infill = "shuttered";  ///< "shuttered" | "glass" — the GROUNDED default is
                                 ///< shuttered: "openings are SHUTTERED AIR, never Glass —
                                 ///< glazing unaffordable for ordinary households before
                                 ///< Elizabeth I (1558+)" (croft windows.size source). A
                                 ///< typology declares "glass" only with its own citation.
    bool valid() const { return width > 0 && height > 0 && perBay > 0.0; }
};

/// A period house typology and how it is sized.
struct RoomProgram {
    std::string name;
    std::string description;
    std::string source;                      ///< primary citation; "" = flagged UNSOURCED
    /// M8 PERIOD AXIS. The era whose vernacular this program describes. Medieval
    /// ships first and is the default, so every existing program keeps its meaning;
    /// later eras arrive as DATA PACKS (resources/room_programs/<period>.json) with
    /// their own grounded rooms — a Georgian plan has a corridor and a Victorian one
    /// a scullery, and neither belongs in a medieval croft. No code change to add one.
    std::string period = "medieval";

    double widthMin = 0.0, widthMax = 0.0;   ///< building width range in cubes (frame/cruck span)
    double bayLength = 0.0;                  ///< structural bay length in cubes
    int    bays = 0;                         ///< total bay count
    double proportionMin = 0.0, proportionMax = 0.0;  ///< length:width sanity bounds (0 = unset)

    int    stories = 1;                      ///< number of stories the typology generates (>=1)
    /// M5f-3b (pm_chain628.txt): the EXTERIOR entrance's width (json `entrance_width`, whole cubes; 0 = not declared:
    /// the autofill's 1) and every storey's height (json `story_height`, whole cubes; 0 = not declared: the caller's).
    int    entranceWidth = 0;
    int    storyHeight = 0;
    std::string upperPurpose;                ///< room purpose for AUTO-generated upper floors
    /// How an auto-generated upper floor is laid out. "chambers" (default) = the inn plan:
    /// a gallery serving several chambers. "single" = ONE room filling the floor — the TOWER
    /// plan, where stacked single rooms over a store is the defining form, not a shortcut.
    /// A tower forced through the chambers plan gets a gallery it has no length for and the
    /// upper floor comes out unreachable (measured on tower_house before this existed).
    std::string upperPlan;                   ///< "" / "chambers" (default) | "single"
    /// PER-STORY purposes for auto-generated upper floors (json `upper_purposes`, an array),
    /// index 0 = the first floor above ground. A tower is store -> HALL -> chamber: the floors
    /// differ, and a single `upper_purpose` cannot say so. With every floor private, the
    /// circulation gate correctly refuses chamber-through-chamber; with a hall between them
    /// the route is public and the plan is the real one. Falls back to upperPurpose.
    std::vector<std::string> upperPurposeByStory;
                                             ///< (e.g. "bedchamber" = inn guest chambers); ""=generic
    std::string wealthTier = "humble";       ///< "humble" | "middling" | "high" — drives the
                                             ///< tier-filtered furnishing recipes (status, the
                                             ///< real medieval driver of household goods)

    std::string entrance;                    ///< exterior-door wall rule: "long_wall" (cross-passage
                                             ///< dwellings) | "gable" (street-frontage shops) |
                                             ///< "" = legacy perimeter-first placement
    std::vector<std::string> entranceBetween; ///< the two room ids the cross-passage sits between
                                             ///< (e.g. longhouse ["hall","byre"]); empty = room 0
    bool entranceOpposed = false;            ///< cross-passage opposed door pair (front + back walls)
    WindowSpec windows;                      ///< window rule; invalid (default) = no windows

    std::vector<RoomSpec> rooms;             ///< GROUND-floor rooms + their bay allocation

    /// Trade-sign asset this typology hangs over its entrance — an ItemRegistry
    /// id (e.g. "prop_sign_prancing_pony"), NOT a furniture template. Empty =
    /// no sign asset has been authored for this trade yet; the forge then falls
    /// back to the blank `hanging_sign` board and records an asset request. The
    /// forge must never pick a sign by name: which sign a trade hangs is data.
    std::string signItem;

    std::map<std::string, std::string> sources;  ///< per-value provenance

    bool hasSource(const std::string& key) const { return sources.find(key) != sources.end(); }
};

/// M5b-1 (docs/WorldForgeV2Plan.md, the M5b design check of 2026-11-06): the typology's NATURAL
/// footprint - the long side = bays x bay_length, the short side from the width range - in ONE
/// place. Four copies lived in the planner, the legacy realizer and the two street layouts, each
/// taking width_max for the short side, which the forge's own proportion check refuses for the
/// manor_hall (20 x 17 at 1.18 below its min 1.50 - chain 86). RoomProgramTest pins every
/// shipped typology's natural footprint against the forge's proportion bounds.
struct NaturalFootprint {
    int longU = 0;    ///< along the frame (cubes)
    int shortU = 0;   ///< across it (cubes)
};
NaturalFootprint naturalFootprintOf(const RoomProgram& rp);

class RoomProgramRegistry {
public:
    bool loadFromFile(const std::string& path);
    bool loadFromJson(const nlohmann::json& j);   // {"programs": {...}} or a flat map

    /// Load an era DATA PACK (resources/room_programs/<period>.json). Programs are
    /// stamped with `period` and MERGED, so several eras coexist in one registry and
    /// a build asks for the one it wants. Adding an era is a data change only.
    bool loadPeriodPack(const std::string& path, const std::string& period);

    const RoomProgram* get(const std::string& name) const {
        auto it = m_programs.find(name);
        return it == m_programs.end() ? nullptr : &it->second;
    }

    /// M8 period-aware lookup. Returns the program only if it belongs to `period`
    /// ("" = any). NEVER falls back to another era: silently handing a caller a
    /// medieval croft when it asked for a Victorian one would be exactly the kind
    /// of quiet substitution this pipeline refuses to make.
    const RoomProgram* get(const std::string& name, const std::string& period) const {
        // M5f-1: a non-medieval era's programs are stored under "<period>:<name>" (loadPeriodPack), so two eras may
        // share a name; the plain key is the medieval one. "" and "medieval" keep the plain lookup.
        if (!period.empty() && period != "medieval") {
            const auto it = m_programs.find(period + ":" + name);
            if (it != m_programs.end()) return &it->second;
        }
        const RoomProgram* p = get(name);
        if (!p) return nullptr;
        if (!period.empty() && p->period != period) return nullptr;
        return p;
    }

    /// Every period present in the registry (sorted) — so an unknown-period refusal
    /// can tell the caller what IS available instead of just failing.
    std::vector<std::string> periods() const {
        std::set<std::string> s;
        for (const auto& [_, p] : m_programs) s.insert(p.period);
        return {s.begin(), s.end()};
    }
    bool contains(const std::string& name) const { return m_programs.count(name) > 0; }
    std::vector<std::string> programs() const {
        std::vector<std::string> names;
        for (const auto& [k, _] : m_programs) names.push_back(k);
        return names;
    }
    size_t size() const { return m_programs.size(); }
    void clear() { m_programs.clear(); }

    /// Coarse DEFAULT typology for a building function — a fallback heuristic used only when a
    /// BuildingProgram does NOT declare its own `typology`. It is NOT a sourced fact (status, not
    /// function, truly drives medieval typology); the brief-driven path (period+function+status)
    /// supersedes it. Returns "" for non-dwelling functions (skip the room gate).
    static std::string defaultTypologyForFunction(const std::string& function);

private:
    static RoomProgram parse(const std::string& name, const nlohmann::json& rec);

    std::map<std::string, RoomProgram> m_programs;
};

} // namespace Core
} // namespace Phyxel
