#pragma once
// HeldHands - how many hands a held item uses and where the second hand goes (docs/HandAttachments.md, H1).
//
// One rule for every holder (the editor's player, NPCs, packaged games), so a two-handed item
// is carried the same way everywhere:
//   hands  = held.hands when authored (1 or 2); else 2 when the item's weapon block lists
//            "TwoHanded", or its grip class is two-handed (2h_light / 2h_heavy / staff); else 1.
//   second grip (template frame, metres - the same frame as -held.gripOffset):
//            held.secondGrip [x,y,z] when authored; else, for a two-handed item (or
//            held.secondGrip "auto"), a point on the item's long axis, held.secondGripDistance
//            (default 0.16 m, one hand width; 0.30 m for a ranged item) from the grip toward the
//            item's far end, kept 0.05 m inside the end. None when the item is too short.

#include "core/ItemDefinition.h"
#include "core/KinematicVoxelManager.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace Phyxel::Core::HeldHands {

inline bool weaponBlockHas(const ItemDefinition& def, const char* property) {
    if (!def.weapon.is_object() || !def.weapon.contains("properties") || !def.weapon["properties"].is_array())
        return false;
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    };
    const std::string want = lower(property);
    for (const auto& p : def.weapon["properties"])
        if (p.is_string() && lower(p.get<std::string>()) == want) return true;
    return false;
}

inline bool isTwoHandedGrip(const std::string& grip) {
    return grip == "2h_heavy" || grip == "2h_light" || grip == "staff";
}

/// 1 or 2. `grip` is the holder's resolved grip class ("" when unknown).
inline int handsFor(const ItemDefinition& def, const std::string& grip) {
    if (def.held.hands == 1 || def.held.hands == 2) return def.held.hands;
    if (weaponBlockHas(def, "TwoHanded")) return 2;
    return isTwoHandedGrip(grip) ? 2 : 1;
}

/// Where the second hand holds the item, in the template frame; nullopt = no second hand.
inline std::optional<glm::vec3> secondGripPoint(const ItemDefinition& def, const std::string& grip,
                                                const std::vector<KinematicVoxel>& voxels) {
    if (handsFor(def, grip) != 2) return std::nullopt;
    if (def.held.hasSecondGrip) return def.held.secondGrip;
    if (voxels.empty()) return std::nullopt;
    glm::vec3 lo(1e30f), hi(-1e30f);
    for (const auto& v : voxels) {
        lo = glm::min(lo, v.localPos - v.scale * 0.5f);
        hi = glm::max(hi, v.localPos + v.scale * 0.5f);
    }
    const glm::vec3 ext = hi - lo;
    const int axis = (ext.x >= ext.y && ext.x >= ext.z) ? 0 : (ext.y >= ext.z ? 1 : 2);
    const glm::vec3 g = -def.held.gripOffset;              // the grip point in the template frame
    const float toLo = g[axis] - lo[axis], toHi = hi[axis] - g[axis];
    const float dir = (toHi >= toLo) ? 1.0f : -1.0f;       // toward the far end
    const float room = std::max(toHi, toLo) - 0.05f;
    float want = def.held.secondGripDistance > 0.0f ? def.held.secondGripDistance
               : (def.ranged.enabled || weaponBlockHas(def, "Ammunition")) ? 0.30f : 0.16f;
    const float d = std::min(want, room);
    if (d < 0.05f) return std::nullopt;                    // too short for a second hand
    glm::vec3 p = g;
    p[axis] += dir * d;
    return p;
}

/// H2: why `off` cannot be drawn in the off hand ("" = it can). `main` is the item in the main
/// hand (null = empty), with its resolved grip class; `offGrip` is the off item's own grip class.
inline std::string offHandRefusal(const ItemDefinition* main, const std::string& mainGrip,
                                  const ItemDefinition& off, const std::string& offGrip) {
    if (!off.holdable || off.templateFile.empty())
        return "'" + off.id + "' has no held model (holdable item with a template)";
    if (handsFor(off, offGrip) == 2)
        return "'" + off.id + "' needs both hands, so it cannot be an off-hand item";
    if (main && handsFor(*main, mainGrip) == 2)
        return "the main-hand item '" + main->id + "' uses both hands";
    return {};
}

/// H3: an item in the off hand strikes when it has a weapon block or flat damage.
inline bool canStrike(const ItemDefinition& def) {
    return def.damage > 0.0f || def.weapon.is_object();
}

/// H3: which hand the next strike uses. With a drawn striking item in the off hand, strikes
/// alternate main, off, main, ...; without one every strike is the main hand and the cycle restarts.
struct StrikeAlternator {
    unsigned swings = 0;
    const char* next(bool offArmed) {
        if (!offArmed) { swings = 0; return "main"; }
        return (swings++ % 2u) ? "off" : "main";
    }
};

}  // namespace Phyxel::Core::HeldHands
