#include "ui/SubtitleHud.h"

#include "core/Subtitles.h"
#include "ui/HudDataContext.h"

#include <string>

namespace Phyxel {
namespace UI {

namespace { bool g_subtitlesShown = true; }

void setSubtitlesShown(bool shown) { g_subtitlesShown = shown; }
bool subtitlesShown() { return g_subtitlesShown; }

void registerSubtitleHud(HudDataContext& hud, const Core::SubtitleQueue* subtitles) {
    hud.setFloat("subtitle.active", [subtitles] {
        return (g_subtitlesShown && subtitles && subtitles->active()) ? 1.0f : 0.0f;
    });
    hud.setText("subtitle.line", [subtitles] {
        if (!g_subtitlesShown || !subtitles || !subtitles->active()) return std::string();
        return subtitles->speaker().empty() ? subtitles->text() : subtitles->speaker() + ": " + subtitles->text();
    });
}

}  // namespace UI
}  // namespace Phyxel
