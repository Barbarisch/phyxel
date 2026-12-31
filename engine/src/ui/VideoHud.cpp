#include "ui/VideoHud.h"

#include "core/VideoPlayback.h"
#include "ui/HudDataContext.h"
#include "ui/UIRenderer.h"

#include <cstdint>
#include <memory>

namespace Phyxel {
namespace UI {

void registerVideoHud(HudDataContext& hud, const Core::VideoPlayback* video, UIRenderer* renderer) {
    hud.setFloat("video.active", [video] { return (video && video->active()) ? 1.0f : 0.0f; });
    struct Upload {
        int texture = -1, w = 0, h = 0;
        uint64_t serial = ~0ull;
    };
    auto st = std::make_shared<Upload>();
    hud.setFloat("video.texture", [video, renderer, st]() -> float {
        if (!video || !renderer || !video->active() || video->width() <= 0) return -1.0f;
        if (st->texture < 0 || st->w != video->width() || st->h != video->height()) {
            st->texture = renderer->createStreamTexture(video->width(), video->height(), "video");
            st->w = video->width();
            st->h = video->height();
            st->serial = ~0ull;
        }
        if (st->texture >= 0 && st->serial != video->frameSerial()) {
            renderer->updateStreamTexture(st->texture, video->frame().data());
            st->serial = video->frameSerial();
        }
        return static_cast<float>(st->texture);
    });
}

}  // namespace UI
}  // namespace Phyxel
