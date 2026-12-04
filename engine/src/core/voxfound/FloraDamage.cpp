// docs/TreeSystemPlan.md §3.2 (phase 3.4) -- see FloraDamage.h.
#include "core/voxfound/FloraDamage.h"

#include <algorithm>
#include <cmath>

namespace Phyxel::Core::VoxFound {

FloraRecord freshForGeneration(FloraRecord rec, int generation) {
    if (rec.generation == generation) return rec;
    rec.generation = generation;
    rec.state = "alive";
    rec.tDeath = 0;
    rec.deathCause.clear();
    rec.stuntedAge = -1;
    rec.notch = {};
    rec.felled = false;
    rec.cutHeight = 0;
    rec.severed.clear();
    rec.removedLeafClusters.clear();
    return rec;
}

FloraDamageResult applyFloraDamage(const FloraSpecies& s, FloraRecord rec, const FloraDamage& d, double T, double ageNow) {
    FloraDamageResult r;
    r.stateBefore = rec.state;
    static const char* kKinds[] = {"stunt", "kill", "notch", "sever", "fell", "leaf"};
    if (std::find(std::begin(kKinds), std::end(kKinds), d.kind) == std::end(kKinds)) {
        r.error = "unknown damage kind '" + d.kind + "' (stunt | kill | notch | sever | fell | leaf)";
        return r;
    }
    const bool skeleton = s.form == GrowthForm::Tree || s.form == GrowthForm::Shrub;
    const bool dead = rec.state == "dead";
    auto kill = [&](const std::string& cause) {
        if (rec.state == "dead") return;   // a dead plant keeps its first death
        rec.state = "dead";
        rec.tDeath = T;
        rec.deathCause = cause.empty() ? std::string("unknown") : cause;
    };
    auto stunt = [&] {
        if (rec.state != "alive") return;   // stunted stays at its first stunt age; dead stays dead
        rec.state = "stunted";
        rec.stuntedAge = std::max(ageNow, 0.0);
    };
    // §3.2: breaking any voxel of a herb, fungus or aquatic plant kills it
    if (s.form == GrowthForm::Herb || s.form == GrowthForm::Fungus || s.form == GrowthForm::Aquatic) {
        kill(d.cause);
        if (d.kind == "fell") {   // a fell also removes what is drawn (a dead herb otherwise stands wilted until it decays)
            // §7.5 stress (2026-12-04): a fell of a felled stump never RAISES the cut (that would regrow the trunk
            // between the two cuts) -- the lowest cut wins
            rec.cutHeight = rec.felled ? std::min(rec.cutHeight, std::max(d.height, 0.0)) : std::max(d.height, 0.0);
            rec.felled = true;
        }
    } else if (d.kind == "stunt") {
        if (!dead) stunt();
    } else if (d.kind == "kill") {
        kill(d.cause);
    } else if (d.kind == "notch") {
        // [0, 1]: a notch deeper than the trunk is a full ring (girdled); a negative depth is no notch
        const double f = std::clamp(std::isfinite(d.notchFraction) ? d.notchFraction : 0.0, 0.0, 1.0);
        if (f <= 0) { r.error = "notch: notch_fraction must be > 0"; return r; }
        // a deeper notch replaces the record's (its height and direction); a shallower one only stunts (the record keeps
        // the deepest notch whole -- audit 3: max fraction with the new position mixed two notches)
        if (!rec.notch.has || f >= rec.notch.fraction) rec.notch = {true, std::max(d.height, 0.0), d.dir, f};
        stunt();   // any notch stunts (a wound stops growth)
        if (rec.notch.fraction >= s.notchKillFraction || rec.notch.fraction >= 1.0)
            kill(d.cause.empty() ? "chop" : d.cause);   // the kill fraction (ART-DIRECTION) or a full ring (girdling)
    } else if (d.kind == "sever" || d.kind == "leaf") {
        if (!skeleton) { r.error = d.kind + ": only trees and shrubs have branches / leaf clusters"; return r; }
        if (d.node < 0) { r.error = d.kind + ": node must be >= 0"; return r; }
        auto& list = d.kind == "sever" ? rec.severed : rec.removedLeafClusters;
        if (std::find(list.begin(), list.end(), d.node) == list.end()) list.push_back(d.node);
        std::sort(list.begin(), list.end());   // canonical: the record (and the plant cache key) never depends on order
    } else if (d.kind == "fell") {
        // §7.5 stress (2026-12-04): a re-fell never RAISES the cut (it would regrow the trunk between the cuts)
        rec.cutHeight = rec.felled ? std::min(rec.cutHeight, std::max(d.height, 0.0)) : std::max(d.height, 0.0);
        rec.felled = true;
        kill(d.cause.empty() ? "chop" : d.cause);
    }
    r.ok = true;
    r.stateAfter = rec.state;
    r.record = std::move(rec);
    return r;
}

}  // namespace Phyxel::Core::VoxFound
