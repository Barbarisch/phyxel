#pragma once
namespace Phyxel {
namespace Core { class VideoPlayback; }
namespace UI {
class HudDataContext;
class UIRenderer;
/// A playing video on the UISystem (no ImGui): providers for the "hud_video" module (resources/ui/video_overlay.json).
/// One helper for the editor and the standalone shell.
///   video.active  (float) 1 while a video plays
///   video.texture (float) the UIRenderer streaming-texture index holding the current frame (-1 none). Reading it
///                         uploads a newly decoded frame (once per decoded frame, not per HUD read).
/// The player and the renderer must outlive the context's providers.
void registerVideoHud(HudDataContext& hud, const Core::VideoPlayback* video, UIRenderer* renderer);
}  // namespace UI
}  // namespace Phyxel
