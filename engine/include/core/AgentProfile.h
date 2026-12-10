#pragma once
// ONE agent for every walkability oracle (WalkabilityGateAndPlaytestLoop increment 4).
// The settlement gate's TraversalProbe box, the runtime NavGraph's NavAgentProfile and
// the player capsule must agree, or three oracles can only disagree. Grounded in
// AnimatedVoxelCharacter: half-width m_originalHalfWidth = 0.25 m (-> 2 micro either
// side of centre), standing height = the humanoid model 1.82 m + kControllerHeadClearance
// 0.05 m = 1.87 m (-> 17 micro; the old 16 = 1.78 m let the oracles accept a door the
// controller could not enter - Ravenmere G-77), auto step-up m_maxStepHeight = 4/9 m.
namespace Phyxel {
namespace Core {

constexpr int kAgentHalfWidthMicro = 2;
constexpr int kAgentHeightMicro    = 17;
constexpr int kAgentStepUpMicro    = 4;

// THE STEP A BODY CAN CLIMB (rehearsal pass 4). The character controller steps up onto an obstacle whose top is at
// most m_maxStepHeight above its feet (AnimatedVoxelCharacter::tryStepUp: "obstTopY > y + m_maxStepHeight -> too
// tall" - no tolerance on the way UP). m_maxStepHeight = clamp(kControllerStepUpM * heightScale * legLengthScale,
// kControllerStepUpFloorM, kControllerStepUpCeilM): 0.444 m for the standard body, 0.34 m for the smallest the engine
// spawns (measured over 89 bodies of the lab town's session: 0.353 .. 0.553, 83 under 0.5 m, 16 under 0.375 m).
// The world's solids stand on the 1/8 m voxel grid, so a riser IS a whole number of voxels: a "4 micro" riser of the
// old 1/9 m plans stands as 3 OR 4 voxels - 0.375 or 0.5 m - and 0.5 m is over every limit above but the tallest.
// kWalkableRiserVoxels = the tallest riser EVERY body climbs = floor(floor limit / voxel) = 2 voxels = 0.25 m.
// Consumers: the controller (the three constants), the settlement gate's probe (AgentBox::maxStepUpVoxels), the
// generators' riser limit in micro plans (kPlanRiserMicro: the largest micro riser that never stands taller).
constexpr float kControllerStepUpM      = 4.0f / 9.0f;
constexpr float kControllerStepUpFloorM = 0.34f;
constexpr float kControllerStepUpCeilM  = 0.70f;
constexpr float kWorldVoxelM            = 0.125f;
constexpr int   kWalkableRiserVoxels    = static_cast<int>(kControllerStepUpFloorM / kWorldVoxelM);   // 2
/// A riser stated in 1/9 m micro rows spans at most ceil(m * 8 / 9) voxel rows as built: 2 micro -> 2 voxels.
constexpr int   kPlanRiserMicro         = (kWalkableRiserVoxels * 9) / 8;                             // 2
static_assert(kWalkableRiserVoxels == 2 && kPlanRiserMicro == 2, "the walker's step moved: re-derive its consumers");

}  // namespace Core
}  // namespace Phyxel
