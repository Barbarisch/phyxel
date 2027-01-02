#pragma once
// GET /api/ui/widgets and POST /api/ui/click {"id"} for both hosts (editor game view and the packaged game's --test
// API), so a harness drives pause overlays, loot windows and custom UISystem screens by widget id instead of
// guessing pixels (EndarSpire2 2026-12-26).
#include <nlohmann/json.hpp>

#include "ui/UISystem.h"

#include <cstdio>

namespace Phyxel::UI {

/// Codepoints some drawn text used that the baked font lacks (drawn as '?'): "U+XXXX" strings.
inline nlohmann::json missingGlyphsJson(const UISystem& ui) {
    nlohmann::json out = nlohmann::json::array();
    for (uint32_t cp : ui.getFont()->missingCodepoints()) {
        char buf[16];
        std::snprintf(buf, sizeof(buf), "U+%04X", static_cast<unsigned>(cp));
        out.push_back(buf);
    }
    return out;
}

inline nlohmann::json uiWidgetsJson(UISystem& ui, bool interactiveOnly) {
    nlohmann::json list = nlohmann::json::array();
    for (const auto& w : ui.drawnWidgets()) {
        if (interactiveOnly && !w.interactive) continue;
        nlohmann::json e = {{"screen", w.screen}, {"id", w.id}, {"index", w.index}, {"type", w.type}, {"interactive", w.interactive},
                            {"enabled", w.enabled}, {"hovered", w.hovered}, {"x", w.x}, {"y", w.y}, {"w", w.w}, {"h", w.h},
                            {"center", {{"x", w.x + w.w * 0.5f}, {"y", w.y + w.h * 0.5f}}}};
        if (!w.text.empty()) e["text"] = w.text;
        if (w.hasValue) e["value"] = w.value;
        if (!w.selected.empty()) e["selected"] = w.selected;
        if (!w.setting.empty()) e["setting"] = w.setting;
        if (!w.fillDirection.empty()) e["fill_direction"] = w.fillDirection;
        // The same rect in GET /api/screenshot pixels (EndarSpire2 2027-01-01 measured a hover in the editor at the
        // canvas rect and found "Movies" there: the editor's game view is a docked sub-rect of the captured window).
        glm::vec2 a, b;
        ui.getRenderer()->canvasToFrame({w.x, w.y}, a);
        ui.getRenderer()->canvasToFrame({w.x + w.w, w.y + w.h}, b);
        e["screenshot_rect"] = {{"x", a.x}, {"y", a.y}, {"w", b.x - a.x}, {"h", b.y - a.y}};
        list.push_back(std::move(e));
    }
    return {{"success", true}, {"widgets", list}, {"count", list.size()}, {"screens", ui.visibleScreenNames()},
            {"note", "widgets drawn in the last UI frame on visible screens; screenshot_rect is each one in GET /api/screenshot "
                     "pixels; x/y/w/h are the pixels POST /api/ui/click "
                     "{x, y} takes. Click by id with POST /api/ui/click {\"id\": ...}."}};
}

/// {"id", "screen"?} clicks that widget's centre; else {"x", "y"} as before. Returns null json when neither was given.
inline nlohmann::json uiClickByIdJson(UISystem& ui, const nlohmann::json& params) {
    if (!params.contains("id")) return nullptr;
    if (params.contains("text") && params["text"].is_string()) {   // type into a text input
        std::string why;
        const bool ok = ui.setWidgetText(params.value("id", std::string()), params["text"].get<std::string>(), why,
                                         params.value("screen", std::string()));
        nlohmann::json out = {{"success", ok}, {"id", params.value("id", std::string())}, {"text", params["text"]}};
        if (!ok) out["error"] = why;
        return out;
    }
    if (params.contains("value") && params["value"].is_number()) {   // set a slider / checkbox / dropdown
        std::string why;
        const bool ok = ui.setWidgetValue(params.value("id", std::string()), params["value"].get<float>(), why,
                                          params.value("screen", std::string()));
        nlohmann::json out = {{"success", ok}, {"id", params.value("id", std::string())}, {"value", params["value"]}};
        if (!ok) out["error"] = why;
        return out;
    }
    const std::string id = params.value("id", std::string());
    const int index = params.value("index", 0);
    const auto r = ui.clickWidget(id, params.value("screen", std::string()), index);
    if (!r.found) {
        nlohmann::json ids = nlohmann::json::array();
        for (const auto& w : ui.drawnWidgets())
            if (w.interactive && !w.id.empty()) ids.push_back(w.id);
        return {{"success", false}, {"error", "no drawn widget with id '" + id + "'" +
                                              (index ? " at index " + std::to_string(index) : std::string()) +
                                              " on a visible screen"},
                {"visible_interactive_ids", ids}, {"screens", ui.visibleScreenNames()}};
    }
    nlohmann::json out = {{"success", r.consumed}, {"consumed", r.consumed}, {"id", id}, {"index", index}, {"screen", r.screen},
                          {"x", r.x}, {"y", r.y}, {"enabled", r.enabled}};
    if (!r.consumed) out["error"] = r.enabled ? "the click reached no handler" : "the widget is disabled";
    return out;
}

/// {"id", "screen"?, "index"?} hovers that drawn widget's centre (as clicking by id does; EndarSpire2 2027-01-01:
/// a body without x/y used to read the live hover instead, so a documented hover-by-id silently did nothing).
/// Returns null json when no id was given.
inline nlohmann::json uiHoverByIdJson(UISystem& ui, const nlohmann::json& params) {
    if (!params.contains("id") || params.contains("x")) return nullptr;
    const std::string id = params.value("id", std::string());
    const std::string screen = params.value("screen", std::string());
    const int index = params.value("index", 0);
    const auto drawn = ui.drawnWidgets();
    for (const auto& w : drawn) {
        if (w.id != id || w.index != index) continue;
        if (!screen.empty() && w.screen != screen) continue;
        const float x = w.x + w.w * 0.5f, y = w.y + w.h * 0.5f;
        const std::string tip = ui.injectHover(glm::vec2(x, y));
        return {{"success", true}, {"id", id}, {"index", index}, {"screen", w.screen}, {"x", x}, {"y", y},
                {"source", "injected"}, {"tooltip", tip}, {"has_tooltip", !tip.empty()}};
    }
    nlohmann::json ids = nlohmann::json::array();
    for (const auto& w : drawn)
        if (w.interactive && !w.id.empty()) ids.push_back(w.id);
    return {{"success", false},
            {"error", "no drawn widget with id '" + id + "'" + (index ? " at index " + std::to_string(index) : std::string()) +
                          (screen.empty() ? std::string() : " on screen '" + screen + "'")},
            {"visible_interactive_ids", ids}, {"screens", ui.visibleScreenNames()}};
}

}  // namespace Phyxel::UI
