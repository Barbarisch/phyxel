#pragma once
// docs/TreeSystemPlan.md phase 1b, §2.1-2.7: the plant model. plant = f(species, seed, age) (+ life state).
//
// Trees and shrubs: ONE skeleton per (species, seed, generator version), grown by time-stepped space colonization from
// age 0 to maxLifespan (§2.1). Each node carries a birth and a death age; the plant at age a = the nodes alive at a.
// The time steps are the growth-stage boundaries (§2.4: every 5 % of the maximum height), so a stage is exactly a step.
// Radii: pipe model over the nodes alive at the stage, mapped so the trunk reaches R(a) = s x R_grounded(a), and never
// smaller than at the previous stage (§2.2, wood never shrinks). Leaves on alive thin nodes, per-node hashed (not
// nested by age). Palms, herbs, fungi, succulents and aquatics: parametric skeletons scaled by the species' size curve.
// Decay (§2.7) is SUBTRACTIVE: each decay stage rasterizes a subset of the death-age shape (material swaps allowed).
//
// Material names introduced here (added to resources/materials.json in phase 2a): Fern, FlowerPurple, FlowerWhite,
// MushroomStem, MushroomCap, Cactus, CactusPad, Reed, CattailHead, LilyPad, Pondweed, Kelp, LogWeathered.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <glm/glm.hpp>

#include "core/voxfound/FloraForge.h"
#include "core/voxfound/FloraSpecies.h"

namespace Phyxel::Core::VoxFound {

constexpr int kFloraGeneratorVersion = 2;   // 2: twig material (phase 2b)

struct SkelNode {
    glm::dvec3 pos{0.0};          // metres, stem base at the origin
    int parent = -1;
    double birth = 0, death = 1e300;
    bool trunk = false, root = false;
    std::vector<int> children;
};

/// A tree / shrub skeleton grown to maxLifespan, with the per-stage radii.
struct PlantSkeleton {
    std::string species;
    uint64_t seed = 0;
    std::vector<SkelNode> nodes;
    std::vector<double> stageAges;               // 20 boundaries (FloraSpecies stageAges)
    std::vector<std::vector<float>> radius;      // [stage 0..19][node] metres (0 = not alive at that stage)
    std::vector<double> forgeH;                  // forge height parameter per stage
    std::vector<double> pruneY;                  // per stage: limbs attached to the axis below this height are dead
    double lifespan = 0;                         // this individual's lifespan (years)
    double snapFrac = 0.65;                      // decay stage 6: top snaps at this fraction of the height
    size_t attractors = 0;
    bool aliveAt(size_t n, double age) const { return nodes[n].birth <= age && age < nodes[n].death; }
};

/// The species' preset (forge parameters) evaluated at a true height H (metres): h = H / forgeHeightOverParam.
bool speciesForgeParams(const FloraSpecies& s, double heightM, ForgeParams& out);

/// Grows (or returns from the single-flight cache) the skeleton of a tree / shrub. Null for other forms.
std::shared_ptr<const PlantSkeleton> plantSkeleton(const FloraSpecies& s, uint64_t seed);
std::shared_ptr<const PlantSkeleton> growPlantSkeleton(const FloraSpecies& s, uint64_t seed);   // uncached

struct PlantRequest {
    const FloraSpecies* species = nullptr;
    uint64_t seed = 0;
    double age = 0;               // years (the shape age: the death age once dead)
    int decayStage = 0;           // 0 alive, 1..7 decaying, 8 gone (empty)
    double waterDepthM = 0;       // aquatic: depth of the planned water above the bed
    int leafRes = -1;             // leaf clump size in cells (-1 = the species' forge default: 2)
    double snapHeightM = -1;      // decay stage 6 top-snap height (a notch's height); -1 = the hashed default
    /// Test hook (§7.2 wood nesting at the voxel level): when >= 0, draw only the WOOD of nodes also alive at this later
    /// age (no leaves, no fruit). Those voxels must be a subset of the wood at that age.
    double onlyNodesAliveAt = -1;
    std::string leafMatOverride;  // a look variant's leaf material (e.g. glow_green), empty = the species'
    // §3.2 (phase 3.4): the plant's recorded damage
    std::vector<int> severed;            // skeleton node ids cut through: each node's subtree is gone (trees, shrubs)
    std::vector<int> removedLeafClusters;// skeleton node ids whose leaf cluster is gone (trees, shrubs)
    double cutHeightM = -1;              // felled: only the stump below this height remains (any form); -1 = standing
    struct Notch { bool has = false; double height = 0, dir = 0, fraction = 0; } notch;   // a chop notch (any form)
};

/// The voxels of the plant at the request's age and decay stage (origin = stem base / bed at cell (0, 0, 0)).
ForgedPlant floraPlant(const PlantRequest& r);

/// Quantities at an age, for the API preview (§4) and the invariant tests.
struct PlantShape {
    double heightM = 0, crownRadiusM = 0, trunkDiameterM = 0, crownBaseM = 0;
    int stage = 1;
    size_t nodesAlive = 0;
};
PlantShape plantShapeAt(const FloraSpecies& s, uint64_t seed, double age);

/// Stylization factor s (§2.2) that makes the species' trunk at its forge library size match today's forge trunk:
/// forge trunk_r(h_lib) / R_grounded(age at H_lib). Used when tree_growth.json leaves s unset (phase-1b owner stop).
double autoTrunkStylization(const FloraSpecies& s);
/// The radius (m, from the stem column's centre) within which the plant at `ageYr` can have ground-level stem wood:
/// the flared trunk, the root spurs alive at that age, shrub stems. Conservative; checked against generated plants by
/// FloraPlan.ForgeV2GroundWoodNeverOnAGatedColumn. The planner keeps that disc off river / road / water columns.
double floraGroundRadiusM(const FloraSpecies& s, double ageYr);

/// docs/TreeSystemPlan.md §3.12 (phase 2d.3): a glowing plant's lights -- registered per PLANT, never per block.
/// At most species.glow.maxLights, at the centroids of the plant's glowing cells (its glow part: wood or leaf cells of a
/// floraGlow material) clustered from seeds picked by the plant's own RNG stream; positions in metres from the
/// instance origin (the stem column's centre, on the ground). Intensity = glow.strength x growth (height over half the
/// species' final height, clamped [0.25, 1]) x decay fade (kFloraGlowDecayFade); none once that fade is 0 or the plant
/// draws no glowing cell. Sorted (y, x, z). Reads plant categories from the MaterialRegistry.
struct PlantGlowLight { glm::vec3 pos{0.0f}; glm::vec3 color{1.0f}; float intensity = 0; float radius = 0; };
constexpr double kFloraGlowDecayFade[8] = {1.0, 0.8, 0.6, 0.4, 0.2, 0.0, 0.0, 0.0};   // ART-DIRECTION, by decay stage
std::vector<PlantGlowLight> plantGlowLights(const FloraSpecies& s, const ForgedPlant& plant, uint64_t seed, double age,
                                            int decayStage);

}  // namespace Phyxel::Core::VoxFound
