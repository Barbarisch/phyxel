#pragma once

// docs/TreeSystemPlan.md §3.6 (phase 2d.2): the far mesh library is one mesh per (species, bucket). Buckets: 1 young,
// 2 mid, 3 mature, 4 old, 5 dead-bare (0 = a pool-v1 / template mesh, drawn unscaled as before). Each bucket mesh is
// the plant model's representative individual at the bucket's representative age, NORMALIZED to unit height and unit
// crown radius by the species envelope at that age; an instance scales it by ITS envelope (FarTreeInstance height /
// canopyR), so the ratio comes from the same functions on both sides.

#include <cstdint>
#include <string>

#include "core/voxfound/FloraSpecies.h"

namespace Phyxel::Graphics {

constexpr int kFloraFarBuckets = 6;   // 6: dead-snapped (decay >= 6), audit 2d #3

/// The far height of a plant at (age, decay): the species envelope, decay 6 snapping the top at the model's default
/// snapFrac (0.65), decay 7 a <= 1 m stump. ONE function for the instance's height (farFloraSize) and the bucket mesh's
/// normalization, so their ratio is exact for every bucket (the individual's own snap fraction varies around 0.65).
inline double floraFarHeight(const Core::VoxFound::FloraSpecies& s, double age, int decayStage) {
    double h = Core::VoxFound::heightAt(s, age);
    if (decayStage >= 6) h *= 0.65;
    if (decayStage >= 7) h = h < 1.0 ? h : 1.0;
    return h;
}

/// ART-DIRECTION boundaries, as fractions of the species' maximum lifespan: young < 0.15, mid < 0.375, mature < 0.7,
/// old after; dead-bare once the leaves are gone (decay stage >= 2).
inline int floraFarBucketOf(const Core::VoxFound::FloraSpecies& s, double age, int decayStage) {
    if (decayStage >= 6) return 6;   // snapped: its own mesh (a full bare crown squashed to 65 % was wrong)
    if (decayStage >= 2) return 5;
    const double f = s.maxLifespanYr > 0 ? age / s.maxLifespanYr : 1.0;
    if (f < 0.15) return 1;
    if (f < 0.375) return 2;
    if (f < 0.7) return 3;
    return 4;
}

/// The bucket's representative individual: the bucket's middle age, decay 3 (bare, still standing) for dead-bare.
struct FloraFarBucketRef { double age = 0; int decayStage = 0; };
inline FloraFarBucketRef floraFarBucketRef(const Core::VoxFound::FloraSpecies& s, int bucket) {
    static const double kMid[] = {0.0, 0.075, 0.26, 0.54, 0.85, 0.54, 0.54};
    FloraFarBucketRef r;
    r.age = kMid[bucket < 0 || bucket > 6 ? 3 : bucket] * s.maxLifespanYr;
    r.decayStage = bucket == 5 ? 3 : bucket == 6 ? 6 : 0;
    return r;
}

/// A fixed per-species seed for the representative individual (FNV-1a of the species id: stable across runs/builds).
inline uint64_t floraFarBucketSeed(const std::string& species) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : species) { h ^= c; h *= 1099511628211ull; }
    return h ^ 0xFA7B0C4Eull;
}

}  // namespace Phyxel::Graphics
