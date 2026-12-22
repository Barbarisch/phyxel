#pragma once

namespace Phyxel {
namespace Core { class SubtitleQueue; }
namespace UI {
class HudDataContext;

/// Timed captions on the UISystem (no ImGui): providers for the "hud_subtitle" module in resources/ui/default_hud.json.
/// One helper for the editor and the standalone shell.
///   subtitle.active (float)  1 while a subtitle shows
///   subtitle.line   (text)   "Speaker: text", or the text alone
/// The queue must outlive the context's providers.
void registerSubtitleHud(HudDataContext& hud, const Core::SubtitleQueue* subtitles);

}  // namespace UI
}  // namespace Phyxel
