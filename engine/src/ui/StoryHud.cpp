#include "ui/StoryHud.h"

#include "story/StoryTypes.h"
#include "ui/HudDataContext.h"

#include "core/SaveSlots.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <memory>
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

void registerSaveHud(HudDataContext& hud, std::function<std::string()> projectDir) {
    struct Cache { std::chrono::steady_clock::time_point at{}; std::string dir; int count = 0; bool valid = false; };
    auto cache = std::make_shared<Cache>();
    auto countNow = [cache, projectDir]() -> std::pair<std::string, int> {
        const std::string pd = projectDir ? projectDir() : std::string();
        const auto now = std::chrono::steady_clock::now();
        if (!cache->valid || cache->dir != pd || now - cache->at > std::chrono::milliseconds(250)) {
            cache->count = static_cast<int>(Core::SaveSlots::list(pd).size());
            cache->dir = pd; cache->at = now; cache->valid = true;
        }
        return {pd, cache->count};
    };
    auto floatOf = [countNow](const std::string& key) -> std::optional<float> {
        const auto [pd, n] = countNow();
        (void)pd;
        const int sel = n == 0 ? 0 : std::min(Core::SaveSlots::selectedRaw(), n - 1);
        if (key == "count") return static_cast<float>(n);
        if (key == "selected") return static_cast<float>(sel);
        const size_t dot = key.find('.');
        if (dot == std::string::npos || dot == 0) return std::nullopt;
        const std::string idx = key.substr(0, dot), field = key.substr(dot + 1);
        if (!std::all_of(idx.begin(), idx.end(), [](char c) { return std::isdigit(static_cast<unsigned char>(c)); }))
            return std::nullopt;
        const int i = std::stoi(idx);
        if (field == "exists") return i < n ? 1.0f : 0.0f;
        if (field == "selected") return (i < n && i == sel) ? 1.0f : 0.0f;
        return std::nullopt;
    };
    auto textOf = [projectDir](const std::string& key) -> std::optional<std::string> {
        return Core::SaveSlots::token(projectDir ? projectDir() : std::string(), "save." + key);
    };
    hud.setPrefix("save.", floatOf, textOf);
}

} // namespace UI
} // namespace Phyxel
