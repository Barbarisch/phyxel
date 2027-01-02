#pragma once
// The live-actor source for "entity" character previews (ui/CharacterPreview.h), shared by the editor and packaged
// games: the actor's loaded rig, its current clip, and every kinematic item carried by it (KinematicVoxelObject
// attachedTo == the actor: held weapons, off-hand items), each placed relative to its nearest bone.
#include "ui/CharacterPreview.h"

namespace Phyxel {
namespace Scene { class AnimatedVoxelCharacter; }
namespace Core { class KinematicVoxelManager; }
namespace UI {
PreviewSource previewSourceFor(const Scene::AnimatedVoxelCharacter& actor, const Core::KinematicVoxelManager* kinematic);
/// Flat colour of a material for previews: the average of its first face texture (cached).
glm::vec3 previewMaterialColor(const std::string& materialName);
}  // namespace UI
}  // namespace Phyxel
