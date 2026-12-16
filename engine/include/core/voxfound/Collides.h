#pragma once
// docs/TreeSystemPlan.md §3.10 (phase 2b): passable plant matter. ONE table, read by every "does it collide"
// consumer (physics occupancy, bodies, navigation), so they cannot disagree; "exists" (any non-air: raycasts, picking,
// rendering, the light occupancy) is untouched. And the plant category helpers every "is this a plant / trunk / leaf"
// test uses instead of material-name prefixes (FloraPassable.NoMaterialNamePrefixTests greps for them).
#include <cstdint>
#include <string>
#include <vector>

namespace Phyxel::Core::VoxFound {

/// [i] = 1 when palette id i collides: non-air and not a passable plant material (MaterialDef::passable).
std::vector<uint8_t> collidesTable(const std::vector<std::string>& palette);

/// The plant category of material `name` (MaterialDef::flora; "" = not a plant material or unknown).
std::string floraOf(const std::string& name);
/// A plant material of any category.
bool isFlora(const std::string& name);
/// Trunk / limb wood: "wood" or "twig" (what chopping yields as logs, what structures treat as a trunk).
bool isFloraWood(const std::string& name);
/// Foliage: "leaf" (what chopping yields as leaves).
bool isFloraLeaf(const std::string& name);
/// Tree matter (trees and shrubs: wood, twig, leaf) -- what structure seating, the tree-cell test and settlement
/// clearing treat as vegetation (the old Log* / Leaf* set, by category; ground cover -- herbs, fungi, aquatics -- and
/// succulents are not tree matter).
bool isTreeMatter(const std::string& name);
/// Passable plant matter (MaterialDef::passable): leaves, twigs, herbs, fungi, aquatic plants.
bool isPassable(const std::string& name);
/// Per-palette-id tables of the predicates above, for per-voxel loops ([0] = air = 0).
std::vector<uint8_t> floraTable(const std::vector<std::string>& palette, bool (*pred)(const std::string&));

}  // namespace Phyxel::Core::VoxFound
