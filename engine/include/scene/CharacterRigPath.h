#pragma once
// The .anim file an animated character last loaded (resolved path), so UI previews can follow a live actor's
// current appearance (EndarSpire2 2027-01-02: a character-record screen). Recorded by
// AnimatedVoxelCharacter::loadModel; "" for a character that never loaded a rig.
#include <string>

namespace Phyxel {
namespace Scene {
class AnimatedVoxelCharacter;
std::string loadedRigPath(const AnimatedVoxelCharacter* character);
void recordLoadedRigPath(const AnimatedVoxelCharacter* character, const std::string& path);
}  // namespace Scene
}  // namespace Phyxel
