#include "ui/StoryHud.h"

#include "story/StoryTypes.h"
#include "ui/HudDataContext.h"

#include <cstdio>
#include <variant>

namespace Phyxel {
namespace UI {

void registerStoryHud(HudDataContext& hud, std::function<Story::WorldState*()> world) {
    auto floatOf = [world](const std::string& key) -> std::optional<float> {
        Story::WorldState* ws = world ? world() : nullptr;
        const auto* v = ws ? ws->getVariable(key) : nullptr;
        if (!v) return std::nullopt;
        if (auto p = std::get_if<int>(&v->value)) return static_cast<float>(*p);
        if (auto p = std::get_if<float>(&v->value)) return *p;
        if (auto p = std::get_if<bool>(&v->value)) return *p ? 1.0f : 0.0f;
        return std::nullopt;
    };
    auto textOf = [world](const std::string& key) -> std::optional<std::string> {
        Story::WorldState* ws = world ? world() : nullptr;
        const auto* v = ws ? ws->getVariable(key) : nullptr;
        if (!v) return std::nullopt;
        if (auto p = std::get_if<std::string>(&v->value)) return *p;
        if (auto p = std::get_if<int>(&v->value)) return std::to_string(*p);
        if (auto p = std::get_if<bool>(&v->value)) return std::string(*p ? "true" : "false");
        if (auto p = std::get_if<float>(&v->value)) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%g", *p);
            return std::string(buf);
        }
        return std::nullopt;
    };
    hud.setPrefix("story.", floatOf, textOf);
}

} // namespace UI
} // namespace Phyxel
