// docs/archive/VoxFoundMerge.md step 4, miss 5: an engine blast reaches the fracture lab as E/T = energy / toughness of the hit
// material. Red on the merge rehearsal: F7.5 passed the absolute energy as E/T, so WaterCore E1's blast (energy 62 by
// Stone, toughness 110 -- main: nothing breaks, 120 grazed) cut 983 Stone voxels on the switched world.
#include <gtest/gtest.h>
#include <cmath>
#include "core/voxfound/BlastEnergy.h"

using namespace Phyxel::Core::VoxFound;

namespace {
// a Stone floor (y < 16 m) with a Dirt patch at x >= 120 m; 8 voxels per metre
std::string worldAt(const glm::ivec3& v) {
    if (v.y >= 16 * 8) return "";
    return v.x >= 120 * 8 ? "Dirt" : "Stone";
}
float tough(const std::string& m) { return m == "Stone" ? 110.0f : m == "Dirt" ? 36.0f : 60.0f; }
}  // namespace

TEST(VoxFoundBlastEnergy, BelowToughnessIsBelowOne) {   // E1: energy 62 at (106,17,13.5), 1 m above Stone
    const BlastRatio r = blastEnergyRatio({106.0f, 17.0f, 13.5f}, 4.0f, 62.0f, 8, worldAt, tough);
    EXPECT_EQ(r.material, "Stone");
    EXPECT_FLOAT_EQ(r.toughness, 110.0f);
    EXPECT_NEAR(r.eOverT, 62.0f / 110.0f, 1e-5f);
    EXPECT_LT(r.eOverT, 1.0f);   // the lab's control regime: nothing cut
}

TEST(VoxFoundBlastEnergy, TheHitMaterialSetsTheRatio) {
    const BlastRatio r = blastEnergyRatio({130.0f, 16.5f, 10.0f}, 2.0f, 400.0f, 8, worldAt, tough);
    EXPECT_EQ(r.material, "Dirt");
    EXPECT_NEAR(r.eOverT, 400.0f / 36.0f, 1e-4f);
}

TEST(VoxFoundBlastEnergy, NothingSolidInReachIsZero) {   // a blast in open air breaks nothing
    const BlastRatio r = blastEnergyRatio({50.0f, 40.0f, 50.0f}, 4.0f, 400.0f, 8, worldAt, tough);
    EXPECT_EQ(r.material, "");
    EXPECT_FLOAT_EQ(r.eOverT, 0.0f);
}

TEST(VoxFoundBlastEnergy, TheShippedExponentKeepsTheThreshold) {   // p = 2.25 (VoxFoundWorld's default)
    const BlastRatio below = blastEnergyRatio({106.0f, 17.0f, 13.5f}, 4.0f, 62.0f, 8, worldAt, tough, 2.25f);
    EXPECT_LT(below.eOverT, 1.0f);   // E1: still nothing cut
    const BlastRatio above = blastEnergyRatio({130.0f, 16.5f, 10.0f}, 2.0f, 400.0f, 8, worldAt, tough, 2.25f);
    EXPECT_NEAR(above.eOverT, std::pow(400.0f / 36.0f, 2.25f), 1e-2f);
}
