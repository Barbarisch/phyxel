#pragma once
// docs/TreeSystemPlan.md §3.2 (phase 3.4): damage and removal go through the plant's RECORD. A pure rule from (species,
// the plant's record -- the implicit one when it has none --, its life now, the damage) to the record after. The
// engine entry point (killPlant / damagePlant, API + Python) calls this, persists the record and re-stamps.

#include <string>

#include "core/voxfound/FloraRecords.h"
#include "core/voxfound/FloraSpecies.h"

namespace Phyxel::Core::VoxFound {

struct FloraDamage {
    std::string kind;            // stunt | kill | notch | sever | fell | leaf
    std::string cause;           // e.g. "chop", "spell", "script"; recorded as the death cause
    double notchFraction = 0;    // notch: depth as a fraction of the trunk cross-section, [0, 1]; 1 = a full ring
    double height = 0;           // notch / fell: metres above the stem base
    double dir = 0;              // notch: radians (0 = +x, pi/2 = +z)
    int node = -1;               // sever: the skeleton node cut through; leaf: the node whose leaf cluster is removed
};

struct FloraDamageResult {
    bool ok = false;
    std::string error;           // why it was refused (unknown kind, node out of range, ...)
    std::string stateBefore, stateAfter;
    FloraRecord record;          // the record after (to persist)
};

/// `rec`: the plant's record (an implicit plant passes the record it WOULD have: key, species, seed, age0 from the plan).
/// `T`: the plant's effective time now; `ageNow`: its age now (from floraLifeOf). Rules (§3.2):
///   herb / fungus / aquatic: any damage kills;  stunt: alive -> stunted at ageNow;  kill: dead at T;
///   notch: stored; any notch stunts; fraction >= species notchKillFraction or >= 1 (girdled) -> dead, cause "chop";
///   sever / leaf: the node is recorded (trees, shrubs); fell: felled, cut height kept, dead at T.
/// A dead plant stays dead (damage after death only adds a fell / sever / notch to its record).
FloraDamageResult applyFloraDamage(const FloraSpecies& s, FloraRecord rec, const FloraDamage& d, double T, double ageNow);

/// audit 3 #2: a record's damage belongs to the GENERATION it was recorded on. Before new damage, a record from an
/// earlier generation is reset (state, death, stunt, notch, fell, severed, leaf clusters) and takes `generation`.
FloraRecord freshForGeneration(FloraRecord rec, int generation);

}  // namespace Phyxel::Core::VoxFound
