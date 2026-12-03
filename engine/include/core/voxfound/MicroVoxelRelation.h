#pragma once
// Rehearsal merge (the first village, the three map-agreement assertions): THE ONE PLACE that states how the
// settlement's 1/9 m "micro" cells stand on the world's 1/8 m voxels. Nine micro cells lie on eight voxels along every
// axis of a cube, so the relation is not one-to-one: exactly one PAIR of adjacent micro indices in each cube answers
// from one voxel. Every reader, writer and planner that crosses the two grids takes the relation from here:
//   - WorldReads::occupiedMicro samples voxelUnderMicroCentre (the read);
//   - PlacementToVoxels' "covered empty axis" writes voxelUnderMicroCentre for the micro cell that holds no voxel
//     centre (the write of the lone cell);
//   - a planner that states a level or a column in micro cells states the one that WILL STAND
//     (microTopAsBuilt / microFeetAsBuilt on Y; microSharesVoxelWithLower / microColumnOwner on X and Z).
// The round trip (place one micro cell alone, read every micro cell back) is pinned by
// VoxFoundPlacementToVoxels.EveryMicroIndexAloneRoundTripsAsTheSharedRelationStates.
// Header-only; exact integer arithmetic.

namespace Phyxel::Core::VoxFound {

/// The two grids. kVoxelsPerMetre is StorageLab.h's kVoxelsPerM (static_assert there-side users include both).
constexpr int kMicroPerMetre = 9;
constexpr int kVoxelsPerMetre = 8;

constexpr int mvFloorDiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/// THE READ (and the lone cell's write): the voxel under the CENTRE of micro cell m =
/// floor((m + 1/2) * kVoxelsPerMetre / kMicroPerMetre). The centre of the cube's middle micro cell lies exactly on a
/// voxel boundary; this rule gives it the voxel above (the one the next micro cell also answers from).
constexpr int voxelUnderMicroCentre(int m) {
    return mvFloorDiv(2 * kVoxelsPerMetre * m + kVoxelsPerMetre, 2 * kMicroPerMetre);
}

/// Its inverse for a column's top: the HIGHEST micro cell that answers from voxel v or from one under it - the top
/// micro row occupiedMicro reads "solid" when v is the column's top solid voxel.
constexpr int topMicroUnderVoxelTop(int v) {
    return mvFloorDiv(2 * kMicroPerMetre * (v + 1) - kVoxelsPerMetre - 1, 2 * kVoxelsPerMetre);
}

/// A LEVEL given in voxels (the first free voxel over a surface: a floor top, a standing level) as the micro level
/// its readers will find: the lowest micro cell that reads air over it (= the documented "floor_top_micro" rule,
/// ceil((kMicroPerMetre * e - kVoxelsPerMetre / 2) / kVoxelsPerMetre)).
constexpr int microLevelOverVoxelLevel(int voxelLevel) { return topMicroUnderVoxelTop(voxelLevel - 1) + 1; }

/// Y: a column filled up to micro row `top` (inclusive) - the top micro row that reads solid afterwards. Equal to
/// `top` except where `top` and the row above it answer from one voxel (then the row above reads solid too).
constexpr int microTopAsBuilt(int top) { return topMicroUnderVoxelTop(voxelUnderMicroCentre(top)); }
/// The same for a STANDING level (the first free row = top + 1).
constexpr int microFeetAsBuilt(int feet) { return microTopAsBuilt(feet - 1) + 1; }

/// X / Z: does micro column m answer from the same voxel column as m - 1?
constexpr bool microSharesVoxelWithLower(int m) { return voxelUnderMicroCentre(m) == voxelUnderMicroCentre(m - 1); }
/// The OWNER of a micro column's voxel column: the lowest micro column that answers from it. Of the one sharing pair
/// in a cube this is the cube's CENTRE column - the column every reader of "the cell's standing level" samples (the
/// walkability gate, the doorsteps, the settlement map). A plan that gives the two columns of a pair different
/// surfaces states one world column twice; the owner's statement is the one that stands.
constexpr int microColumnOwner(int m) { return microSharesVoxelWithLower(m) ? m - 1 : m; }

}  // namespace Phyxel::Core::VoxFound
