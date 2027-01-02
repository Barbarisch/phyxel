#pragma once
// A live, animated 3D character shown inside a UI image (menus, character creation) - drawn off to the side of
// the world, never in it (feedback 2026-12-30 EndarSpire2: a source-faithful character-selection screen).
//
// Authoring (menu element or HUD-module image):
//   {"type": "image", "id": "pc_preview", "position": [x, y], "size": [w, h],
//    "preview": {"anim": "resources/animated_characters/hero.anim", "clip": "idle", "yaw": 0,
//                "pitch": 5, "fov": 30, "zoom": 1.0, "spin": 0, "speed": 1.0,
//                "light": [-0.4, 0.8, 0.6], "background": [0, 0, 0, 0], "resolution": [256, 384]}}
//   The image binds "preview.<id>.texture"; nothing else is needed.
// Changing it from buttons / triggers / dialogue (same vocabulary as a trigger's "then"):
//   {"type": "set_character_preview", "id": "pc_preview", "anim"?: ..., "clip"?: ..., "yaw"?: ...}
//   A choice is carried into the next scene with set_story_variable in the same run_actions list.
// Readback: characterPreviewState() (GET /api/ui/previews).
//
// The character is drawn on the CPU from its animated voxel boxes (flat-lit, z-buffered) into a streaming
// texture: no Vulkan pass, isolated from the world, about 1-3 ms for a 1,000-box rig at 256x384, at most 30
// redraws a second. Box colours come from the rig; uncoloured boxes use a neutral tone.
#include <nlohmann/json.hpp>
#include <functional>
#include <glm/glm.hpp>
#include <optional>
#include <string>
#include <vector>

namespace Phyxel {
namespace UI {
class HudDataContext;
class UIRenderer;

/// Give the previews a HUD context and a renderer (one call per host, next to registerVideoHud). Previews
/// defined before this are bound when it runs.
void registerCharacterPreviewHud(HudDataContext& hud, UIRenderer* renderer);

/// Create or update preview `id` from a spec (the "preview" object above; absent keys keep their values).
/// Returns false and sets `err` when the rig cannot be loaded or a value is malformed.
bool setCharacterPreview(const std::string& id, const nlohmann::json& spec, std::string* err = nullptr);

/// Every preview: id, anim, clip (resolved name), clips available, yaw, boxes, last draw ms, frames drawn.
nlohmann::json characterPreviewState();

/// Draw preview `id` once into `rgba` (w*h*4), advancing its clock by dt seconds. For tests and capture;
/// returns false for an unknown id.
bool renderCharacterPreview(const std::string& id, float dt, int w, int h, std::vector<unsigned char>& rgba);

/// Forget every preview (a project reload).
void clearCharacterPreviews();

/// "entity": "player" (or any entity id) in a preview spec makes it follow that live character: its current rig
/// (the appearance it spawned with) and its current clip, re-read at every redraw. The host supplies the lookup.
/// An item the actor carries (weapon, shield, worn prop): its voxels in item space and where it sits relative to
/// a bone of the actor's rig. The preview draws it on the same bone of its own pose.
struct PreviewAttachment {
    int bone = -1;                      ///< skeleton bone index (the preview loads the same rig file)
    glm::mat4 itemInBone{1.0f};         ///< item frame relative to the bone (translation + rotation frame)
    struct Box { glm::vec3 center{0.0f}, size{0.0f}; glm::vec3 color{0.8f}; };
    std::vector<Box> boxes;
};
struct PreviewSource { std::string anim; std::string clip; std::vector<PreviewAttachment> attachments; };
using PreviewSourceResolver = std::function<std::optional<PreviewSource>(const std::string& entityId)>;
void setCharacterPreviewSourceResolver(PreviewSourceResolver resolver);

}  // namespace UI
}  // namespace Phyxel
