#include <algorithm>
#include <climits>
#include "ui/MenuDefinition.h"
#include <unordered_map>
#include "ui/HudDataContext.h"
#include "ui/CharacterPreview.h"
#include "ui/UISystem.h"
#include "ui/DialogueSystem.h"
#include <map>
#include <set>
#include "core/AssetManager.h"
#include <filesystem>
#include "utils/Logger.h"
#include <stdexcept>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <vector>
#include <fstream>

namespace Phyxel {
namespace UI {
// "preview": {...} on an image: a live 3D character drawn into it (ui/CharacterPreview.h). The image binds
// "preview.<id>.texture"; the preview's id is the spec's "id", else the image's id.
static void bindPreviewImage(UIImage& w, const nlohmann::json& j) {
    if (!j.contains("preview") || !j["preview"].is_object()) return;
    const std::string id = j["preview"].value("id", w.id);
    if (id.empty()) { LOG_WARN("MenuDefinition", "an image 'preview' needs an id (the image's or the spec's)"); return; }
    std::string err;
    if (!setCharacterPreview(id, j["preview"], &err)) LOG_WARN("MenuDefinition", "image '{}': {}", w.id, err);
    w.bind = "preview." + id + ".texture";
    if (!j.contains("fit")) w.fitContain = true;
}
// "skin": "<png>" or {"normal","hover","pressed","disabled"}, "skinSlice": [l,t,r,b] px, "transparent": bool
// (feedback EndarSpire2 2026-12-30: image-skinned / nine-slice states and invisible hit targets over baked art).
static void readButtonSkin(UIButton& w, const nlohmann::json& j) {
    if (j.contains("skin")) {
        const auto& k = j["skin"];
        if (k.is_string()) w.skin[0] = k.get<std::string>();
        else if (k.is_object()) {
            const char* names[4] = {"normal", "hover", "pressed", "disabled"};
            for (int i = 0; i < 4; ++i)
                if (k.contains(names[i]) && k[names[i]].is_string()) w.skin[i] = k[names[i]].get<std::string>();
        }
    }
    if (j.contains("skinSlice") && j["skinSlice"].is_array() && j["skinSlice"].size() == 4) {
        const auto& a = j["skinSlice"];
        bool ok = true;
        for (const auto& v : a) ok = ok && v.is_number();
        if (ok) w.skinSlice = {a[0].get<float>(), a[1].get<float>(), a[2].get<float>(), a[3].get<float>()};
    }
    w.transparent = j.value("transparent", false);
    if (j.contains("textAlign") && j["textAlign"].is_string()) {
        const std::string a = j["textAlign"].get<std::string>();
        w.captionAlign = a == "left" ? 0 : a == "right" ? 2 : 1;
    }
    // Caption colours per state. Both spellings: HUD modules say "hoverTextColor", the menu-scene schema says
    // "text_color_hover" (EndarSpire2 2027-01-01: a transparent source menu highlights its caption, not a box).
    auto caption = [&j](std::initializer_list<const char*> keys, glm::vec4& out) {
        for (const char* key : keys) {
            if (!j.contains(key) || !j[key].is_array() || j[key].size() < 3) continue;
            const auto& c = j[key];
            bool ok = true;
            for (const auto& v : c) ok = ok && v.is_number();
            if (ok) out = {c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), c.size() > 3 ? c[3].get<float>() : 1.0f};
            return;
        }
    };
    caption({"hoverTextColor", "text_color_hover", "textColorHover"}, w.hoverTextColor);
    caption({"pressedTextColor", "text_color_pressed", "textColorPressed"}, w.pressedTextColor);
    caption({"disabledTextColor", "text_color_disabled", "textColorDisabled"}, w.disabledTextColor);
}


// "textOutline": {"color": [r,g,b,a], "width": px} / "textShadow": {"color": [r,g,b,a], "offset": [x,y]}
// (snake_case "text_outline" / "text_shadow" too). ui/TextEffect.h.
static void readTextEffect(UIWidget& w, const nlohmann::json& j) {
    auto vec = [](const nlohmann::json& a, size_t n, float* out) {
        if (!a.is_array() || a.size() < n) return false;
        for (size_t i = 0; i < n; ++i) { if (!a[i].is_number()) return false; out[i] = a[i].get<float>(); }
        return true;
    };
    auto colour = [&](const nlohmann::json& o, glm::vec4& c) {
        float v[4] = {0, 0, 0, 1};
        if (o.contains("color") && (vec(o["color"], 4, v) || vec(o["color"], 3, v))) c = {v[0], v[1], v[2], v[3]};
        else c = {0, 0, 0, 1};
    };
    const nlohmann::json* ol = j.contains("textOutline") ? &j["textOutline"] : j.contains("text_outline") ? &j["text_outline"] : nullptr;
    if (ol && ol->is_object()) {
        colour(*ol, w.textEffect.outlineColor);
        w.textEffect.outlineWidth = ol->contains("width") && (*ol)["width"].is_number() ? (*ol)["width"].get<float>() : 1.0f;
    }
    const nlohmann::json* sh = j.contains("textShadow") ? &j["textShadow"] : j.contains("text_shadow") ? &j["text_shadow"] : nullptr;
    if (sh && sh->is_object()) {
        colour(*sh, w.textEffect.shadowColor);
        float o[2] = {1, 1};
        if (sh->contains("offset")) vec((*sh)["offset"], 2, o);
        w.textEffect.shadowOffset = {o[0], o[1]};
    }
}

// Defined further down with the other element parsers; used by both build paths.
static glm::vec4 parseElemColor(const nlohmann::json& el, const char* key);

// Text-input look: snake_case (menu scenes) and camelCase (HUD modules) both accepted (EndarSpire2 2027-01-02).
static void readTextInputStyle(UITextInput& w, const nlohmann::json& el) {
    auto col = [&](std::initializer_list<const char*> keys, glm::vec4& out) {
        for (const char* k : keys) if (el.contains(k)) { out = parseElemColor(el, k); return; }
    };
    col({"text_color", "textColor"}, w.textColor);
    col({"focus_text_color", "focusTextColor"}, w.focusTextColor);
    col({"placeholder_color", "placeholderColor"}, w.placeholderColor);
    col({"color", "bg", "bg_color", "bgColor"}, w.bgColor);
    col({"focus_bg", "focusBg", "focus_color", "focusColor"}, w.focusBgColor);
    col({"border_color", "borderColor"}, w.borderColor);
    col({"focus_border_color", "focusBorderColor"}, w.focusBorderColor);
    w.transparent = el.value("transparent", false);
    if (el.contains("border") && el["border"].is_boolean() && !el["border"].get<bool>()) w.borderWidth = 0.0f;
    for (const char* k : {"border_width", "borderWidth"})
        if (el.contains(k) && el[k].is_number()) w.borderWidth = el[k].get<float>();
    w.borderWhenUnfocused = w.borderColor.a > 0.0f;
    const std::string al = el.value("textAlign", el.value("text_align", std::string()));
    w.textAlign = al == "center" || al == "centre" ? 1 : al == "right" ? 2 : 0;
}

Anchor MenuDefinition::parseAnchor(const std::string& str) {
    if (str == "TopLeft")      return Anchor::TopLeft;
    if (str == "TopCenter")    return Anchor::TopCenter;
    if (str == "TopRight")     return Anchor::TopRight;
    if (str == "CenterLeft")   return Anchor::CenterLeft;
    if (str == "Center")       return Anchor::Center;
    if (str == "CenterRight")  return Anchor::CenterRight;
    if (str == "BottomLeft")   return Anchor::BottomLeft;
    if (str == "BottomCenter") return Anchor::BottomCenter;
    if (str == "BottomRight")  return Anchor::BottomRight;
    return Anchor::Center;
}

// Per-type construction. MenuDefinition::buildWidget wraps this to apply the fields every
// widget shares whatever its type is (G-148: a tooltip is not a property of being a button),
// which keeps them out of all twelve branches below.
// "textAlign" (left|center|right) and "verticalAlign" (top|middle|bottom): text placed INSIDE the label's authored
// box, as a button centres its caption (feedback 2026-12-30 EndarSpire2). Needs a size; "align" is unchanged.
static void parseLabelBoxAlign(UILabel& w, const nlohmann::json& j, glm::vec2 box) {
    if (!j.contains("textAlign") && !j.contains("verticalAlign")) return;
    if (box.x <= 0.0f) return;
    w.boxAlign = true;
    w.boxSize = box;
    const std::string h = j.value("textAlign", std::string("left"));
    w.boxH = h == "center" ? UILabel::HAlign::Center : (h == "right" ? UILabel::HAlign::Right : UILabel::HAlign::Left);
    const std::string v = j.value("verticalAlign", std::string("top"));
    w.boxV = v == "middle" || v == "center" ? UILabel::VAlign::Middle
           : (v == "bottom" ? UILabel::VAlign::Bottom : UILabel::VAlign::Top);
}

// Settings-widget skins (feedback 2026-12-30 EndarSpire2): images instead of the engine's flat fills.
//   slider:   "trackSkin", "fillSkin", "thumbSkin", "thumbSize" [w,h], "skinSlice", "showValue", "transparent"
//   checkbox: "skin": {"unchecked","checked","disabled"} (or "uncheckedSkin"/"checkedSkin"/"disabledSkin"),
//             "boxSize", "transparent"; "text" is accepted for "label"
//   dropdown: "skin" (box), "listSkin" (open rows), "skinSlice"
//   all:      "textColor" / "text_color" [r,g,b,a], "scale"
static glm::vec4 parseElemColor(const nlohmann::json& el, const char* key);
static glm::vec4 readSlice(const nlohmann::json& j) {
    if (j.contains("skinSlice") && j["skinSlice"].is_array() && j["skinSlice"].size() == 4) {
        const auto& a = j["skinSlice"];
        for (const auto& v : a) if (!v.is_number()) return glm::vec4(0.0f);
        return {a[0].get<float>(), a[1].get<float>(), a[2].get<float>(), a[3].get<float>()};
    }
    return glm::vec4(0.0f);
}
static std::string strOr(const nlohmann::json& j, const char* k) {
    return j.contains(k) && j[k].is_string() ? j[k].get<std::string>() : std::string();
}
static void readSettingSkins(UIWidget* w, const nlohmann::json& j) {
    const glm::vec4 tcol = parseElemColor(j, j.contains("text_color") ? "text_color" : "textColor");
    const float sc = j.value("scale", 0.0f);
    // "enabled": false / "visible": false hold on every settings widget (EndarSpire2 2026-12-30: a menu-scene slider
    // with enabled:false stayed interactive - that build path never read the key).
    if (j.contains("enabled") && j["enabled"].is_boolean()) w->enabled = j["enabled"].get<bool>();
    if (j.contains("visible") && j["visible"].is_boolean()) w->visible = j["visible"].get<bool>();
    if (auto* s = dynamic_cast<UISlider*>(w)) {
        s->trackSkin.path = strOr(j, "trackSkin");
        s->fillSkin.path = strOr(j, "fillSkin");
        s->thumbSkin.path = strOr(j, "thumbSkin");
        if (j.contains("thumbSize") && j["thumbSize"].is_array() && j["thumbSize"].size() >= 2)
            s->thumbSize = {j["thumbSize"][0].get<float>(), j["thumbSize"][1].get<float>()};
        s->skinSlice = readSlice(j);
        s->showValue = j.value("showValue", true);
        s->transparent = j.value("transparent", false);
        s->textColor = tcol; s->textScale = sc;
    } else if (auto* c = dynamic_cast<UICheckbox*>(w)) {
        if (j.contains("skin") && j["skin"].is_object()) {
            c->uncheckedSkin.path = strOr(j["skin"], "unchecked");
            c->checkedSkin.path = strOr(j["skin"], "checked");
            c->disabledSkin.path = strOr(j["skin"], "disabled");
        }
        if (j.contains("uncheckedSkin")) c->uncheckedSkin.path = strOr(j, "uncheckedSkin");
        if (j.contains("checkedSkin")) c->checkedSkin.path = strOr(j, "checkedSkin");
        if (j.contains("disabledSkin")) c->disabledSkin.path = strOr(j, "disabledSkin");
        // The box is square: a number. [w, h] is accepted too (its first value) instead of ending startup on a json
        // type error (EndarSpire2 2026-12-31: boxSize:[32,32] exited the editor).
        if (j.contains("boxSize") && j["boxSize"].is_array() && !j["boxSize"].empty() && j["boxSize"][0].is_number()) {
            c->boxSize = j["boxSize"][0].get<float>();
            if (j["boxSize"].size() >= 2 && j["boxSize"][1].is_number() && j["boxSize"][1].get<float>() != c->boxSize)
                LOG_WARN("Menu", "checkbox '{}': boxSize is square - using {} (the first of [w, h])", c->id, c->boxSize);
        } else if (j.contains("boxSize") && j["boxSize"].is_number()) {
            c->boxSize = j["boxSize"].get<float>();
        } else if (j.contains("boxSize")) {
            LOG_WARN("Menu", "checkbox '{}': boxSize must be a number (ignored)", c->id);
        }
        c->transparent = j.value("transparent", false);
        c->textColor = tcol; c->textScale = sc;
    } else if (auto* d = dynamic_cast<UIDropdown*>(w)) {
        d->boxSkin.path = strOr(j, "skin");
        d->listSkin.path = strOr(j, "listSkin");
        d->skinSlice = readSlice(j);
        d->textColor = tcol; d->textScale = sc;
    }
}

std::unique_ptr<UIWidget> MenuDefinition::buildWidgetTyped(const nlohmann::json& j) {
    std::string type = j.value("type", "");

    if (type == "label") {
        auto w = std::make_unique<UILabel>();
        w->id = j.value("id", "");
        w->text = j.value("text", "");
        w->isTitle = j.value("isTitle", false);
        w->wrapWidth = j.value("wrapWidth", 0.0f);
        w->maxLines  = j.value("maxLines", 0);
        // "align": "center" -> text centered ON position.x; "right" -> ends at it.
        // Default left (start at position.x) preserves every existing layout.
        const std::string al = j.value("align", "left");
        if (al == "center")      w->align = UILabel::HAlign::Center;
        else if (al == "right")  w->align = UILabel::HAlign::Right;
        w->bind = j.value("bind", "");
        w->visibleWhen = j.value("visibleWhen", "");
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        // An authored width finally MEANS something: wrap to it unless the
        // author set an explicit wrapWidth. Ends the "text runs out of its
        // box" default — labels with no size stay unbounded single-line.
        if (w->wrapWidth <= 0.0f && w->size.x > 0.0f) w->wrapWidth = w->size.x;
        w->customColor = parseElemColor(j, "color");
        w->customScale = j.value("scale", 0.0f);
        parseLabelBoxAlign(*w, j, w->size);
        return w;
    }

    if (type == "button") {
        auto w = std::make_unique<UIButton>();
        w->id = j.value("id", "");
        w->text = j.value("text", "");
        w->bind = j.value("bind", "");
        w->actionBind = j.value("actionBind", "");
        w->actionPayload = j.value("payload", std::string());
        w->customScale = j.value("scale", 0.0f);   // caption scale, as a label's "scale"
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        // Colours. HUD modules said "color" = caption, "bg"/"bgHover" = fill; menu scenes say "color" = fill,
        // "color_hover", "text_color". A HUD button authored with the menu names (color/colorHover/textColor) kept
        // the theme grey (feedback EndarSpire2 2026-12-30). Both schemes are read: with a text colour key present,
        // "color" is the fill (menu meaning); without one it stays the caption (old HUD meaning).
        auto firstColor = [&](std::initializer_list<const char*> keys) {
            for (const char* k : keys) if (j.contains(k)) return parseElemColor(j, k);
            return glm::vec4(0.0f);
        };
        const bool menuNames = j.contains("textColor") || j.contains("text_color");
        w->customColor   = menuNames ? firstColor({"textColor", "text_color"}) : parseElemColor(j, "color");
        w->customBg      = menuNames ? firstColor({"bg", "color"}) : parseElemColor(j, "bg");
        w->customBgHover = firstColor({"bgHover", "colorHover", "color_hover"});
        w->customBgPressed = firstColor({"bgPressed", "colorPressed", "color_pressed"});
        w->authoredBg      = w->customBg;
        readButtonSkin(*w, j);
        static const char* kButtonKeys[] = {"type", "id", "text", "bind", "actionBind", "scale", "visible", "enabled",
            "size", "position", "color", "bg", "bgHover", "colorHover", "color_hover", "bgPressed", "colorPressed",
            "color_pressed", "textColor", "text_color", "fitText", "wrap", "icon", "iconBind", "iconPadding", "frame",
            "visibleWhen", "enabledWhen", "enabledBind", "tooltip", "tooltipBind", "anchor", "margin", "onClick", "payload",
            "action", "keyHint", "drag", "dragBind", "dropBind", "showIfToken", "font", "animation",
            "animation_delay", "animation_duration", "skin", "skinSlice", "transparent", "textAlign", "hoverTextColor", "text_color_hover", "textColorHover",
            "pressedTextColor", "text_color_pressed", "textColorPressed", "disabledTextColor", "text_color_disabled",
            "textColorDisabled"};
        static std::set<std::string> warned;   // repeater rows are rebuilt from the same JSON: say it once
        for (auto it = j.begin(); it != j.end(); ++it) {
            bool known = false;
            for (const char* k : kButtonKeys) if (it.key() == k) { known = true; break; }
            if (!known && warned.insert(w->id + "/" + it.key()).second) LOG_WARN("UI", "button '{}': unknown field '{}' ignored (colours: color/bg, colorHover/bgHover, "
                                       "colorPressed/bgPressed, textColor)", w->id, it.key());
        }
        w->fitText       = j.value("fitText", false);
        w->wrapCaption   = j.value("wrap", false);
        // G-148: an icon button. "icon" is a fixed PNG path, "iconBind" pulls one per
        // repeater row ("item.icon"). With an icon the label is not drawn.
        w->iconPath      = j.value("icon", "");
        w->iconBind      = j.value("iconBind", "");
        w->iconPadding   = j.value("iconPadding", 4.0f);
        w->drawFrame     = j.value("frame", false);
        return w;
    }

    if (type == "slider") {
        auto w = std::make_unique<UISlider>();
        w->id = j.value("id", "");
        w->label = j.value("label", "");
        w->bind = j.value("bind", "");
        w->value = j.value("value", 0.5f);
        w->minVal = j.value("min", 0.0f);
        w->maxVal = j.value("max", 1.0f);
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        readSettingSkins(w.get(), j);
        return w;
    }

    if (type == "checkbox") {
        auto w = std::make_unique<UICheckbox>();
        w->id = j.value("id", "");
        w->label = j.value("label", "");
        w->checked = j.value("checked", false);
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        if (w->label.empty()) w->label = j.value("text", std::string());
        readSettingSkins(w.get(), j);
        return w;
    }

    if (type == "dropdown") {
        auto w = std::make_unique<UIDropdown>();
        w->id = j.value("id", "");
        w->label = j.value("label", "");
        w->selectedIndex = j.value("selected", 0);
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("options") && j["options"].is_array()) {
            for (auto& opt : j["options"]) {
                w->options.push_back(opt.get<std::string>());
            }
        }
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        readSettingSkins(w.get(), j);
        return w;
    }

    if (type == "textinput") {
        auto w = std::make_unique<UITextInput>();
        w->id = j.value("id", "");
        w->placeholder = j.value("placeholder", "");
        w->maxLength = j.value("maxLength", 255);
        readTextInputStyle(*w, j);
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2)
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2)
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        return w;
    }

    if (type == "image") {
        auto w = std::make_unique<UIImage>();
        w->id = j.value("id", "");
        w->imagePath = j.value("image", j.value("imagePath", ""));
        w->bind = j.value("bind", "");
        w->fitContain = j.value("fit", std::string("stretch")) == "contain";
        bindPreviewImage(*w, j);
        w->fillParent = j.value("fillParent", false);
        if (j.contains("background") && j["background"].is_array() && j["background"].size() >= 4) {
            auto& b = j["background"];
            w->backColor = {b[0].get<float>(), b[1].get<float>(), b[2].get<float>(), b[3].get<float>()};
        }
        w->visibleWhen = j.value("visibleWhen", "");
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        if (j.contains("tint") && j["tint"].is_array() && j["tint"].size() >= 4) {
            auto& t = j["tint"];
            w->tintColor = {t[0].get<float>(), t[1].get<float>(),
                            t[2].get<float>(), t[3].get<float>()};
        }
        return w;
    }

    if (type == "progressbar" || type == "bar") {
        auto w = std::make_unique<UIProgressBar>();
        w->id = j.value("id", "");
        w->label = j.value("label", "");
        w->bind = j.value("bind", "");
        w->visibleWhen = j.value("visibleWhen", "");
        w->value = j.value("value", 1.0f);
        w->minVal = j.value("min", 0.0f);
        w->maxVal = j.value("max", 1.0f);
        w->showValueText = j.value("showValueText", true);
        {
            std::string dir = j.value("fillDirection", std::string());
            if (dir.empty() && j.value("orientation", std::string()) == "vertical") dir = "up";
            if (dir.empty()) dir = "right";
            if (dir != "right" && dir != "left" && dir != "up" && dir != "down") {
                LOG_WARN("MenuDefinition", "progressbar '{}': fillDirection '{}' is not right|left|up|down - using right",
                         w->id, dir);
                dir = "right";
            }
            w->fillDirection = dir;
        }
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        auto parseColor = [&](const char* key, glm::vec4& dst) {
            if (j.contains(key) && j[key].is_array() && j[key].size() >= 4) {
                auto& c = j[key];
                dst = {c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), c[3].get<float>()};
            }
        };
        parseColor("fillColor", w->fillColor);
        parseColor("trackColor", w->trackColor);
        parseColor("borderColor", w->borderColor);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        return w;
    }

    if (type == "compass") {
        auto w = std::make_unique<UICompass>();
        w->id = j.value("id", "");
        w->bind = j.value("bind", "compass.heading");
        w->poiBind = j.value("poiBind", "compass.poi");
        w->visibleWhen = j.value("visibleWhen", "");
        w->spanDeg = j.value("span", 180.0f);
        w->visible = j.value("visible", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2)
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2)
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        return w;
    }

    if (type == "minimap") {
        auto w = std::make_unique<UIMinimap>();
        w->id = j.value("id", "");
        w->bind = j.value("bind", "minimap.player");
        w->markersBind = j.value("markersBind", "minimap.markers");
        w->visibleWhen = j.value("visibleWhen", "");
        w->visible = j.value("visible", true);
        w->mapPath = j.value("map", "");
        w->framePath = j.value("frame", "");
        w->radius = j.value("radius", 30.0f);
        w->markerSize = j.value("markerSize", 5.0f);
        auto vec4 = [&](const nlohmann::json& a, glm::vec4& dst) {
            if (!a.is_array() || a.size() < 3) return;
            for (const auto& v : a) if (!v.is_number()) return;
            dst = {a[0].get<float>(), a[1].get<float>(), a[2].get<float>(), a.size() > 3 ? a[3].get<float>() : 1.0f};
        };
        if (j.contains("mapBounds") && j["mapBounds"].is_array() && j["mapBounds"].size() == 4) vec4(j["mapBounds"], w->mapBounds);
        if (j.contains("background")) vec4(j["background"], w->background);
        if (j.contains("playerColor")) vec4(j["playerColor"], w->playerColor);
        if (j.contains("markerColors") && j["markerColors"].is_object())
            for (auto it = j["markerColors"].begin(); it != j["markerColors"].end(); ++it) {
                glm::vec4 c(1.0f);
                vec4(it.value(), c);
                w->markerColors[it.key()] = c;
            }
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2)
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2)
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        return w;
    }

    if (type == "repeater") {
        auto w = std::make_unique<UIRepeater>();
        w->id = j.value("id", "");
        w->bind = j.value("bind", "");
        w->visibleWhen = j.value("visibleWhen", "");
        w->itemSpacing = j.value("itemSpacing", 4.0f);
        w->horizontal = j.value("horizontal", false);
        if (j.contains("item")) w->itemTemplateJson = j["item"].dump();
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        return w;
    }

    if (type == "panel") {
        auto w = std::make_unique<UIPanel>();
        w->id = j.value("id", "");
        w->title = j.value("title", "");
        w->showBackground = j.value("showBackground", true);
        w->freeLayout = j.value("freeLayout", false);
        w->clipChildren = j.value("clip", true);
        w->scrollable = j.value("scrollable", false);
        w->autoHeight = j.value("autoSize", false);
        w->autoWidth  = j.value("autoWidth", false);
        if (j.contains("maxSize") && j["maxSize"].is_array() && j["maxSize"].size() == 2)
            w->maxSize = {j["maxSize"][0].get<float>(), j["maxSize"][1].get<float>()};
        w->visibleWhen = j.value("visibleWhen", "");
        w->visible = j.value("visible", true);
        w->enabled = j.value("enabled", true);
        if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
            w->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
        }
        if (j.contains("position") && j["position"].is_array() && j["position"].size() >= 2) {
            w->position = {j["position"][0].get<float>(), j["position"][1].get<float>()};
        }
        if (j.contains("anchor")) w->anchor = MenuDefinition::parseAnchor(j["anchor"].get<std::string>());
        if (j.contains("children") && j["children"].is_array()) {
            for (auto& childJ : j["children"]) {
                auto child = MenuDefinition::buildWidget(childJ);
                if (child) w->addChild(std::move(child));
            }
        }
        return w;
    }

    return nullptr;
}

std::unique_ptr<UIPanel> MenuDefinition::buildFromJson(const std::string& jsonStr) {
    auto j = nlohmann::json::parse(jsonStr);
    return buildFromJson(j);
}

std::unique_ptr<UIPanel> MenuDefinition::buildFromJson(const nlohmann::json& j) {
    auto panel = std::make_unique<UIPanel>();
    panel->id = j.value("id", "");
    panel->title = j.value("title", "");
    panel->showBackground = j.value("showBackground", true);
    panel->freeLayout = j.value("freeLayout", false);
    panel->scrollable = j.value("scrollable", false);   // G-183: a HUD root may scroll (the journal)
    panel->autoHeight = j.value("autoSize", false);
    panel->autoWidth  = j.value("autoWidth", false);
    if (j.contains("maxSize") && j["maxSize"].is_array() && j["maxSize"].size() == 2)
        panel->maxSize = {j["maxSize"][0].get<float>(), j["maxSize"][1].get<float>()};
    panel->visibleWhen = j.value("visibleWhen", "");
    panel->modal = j.value("modal", false);
    panel->layer = j.value("layer", 0);
    panel->fillScreen = j.value("fillScreen", false);
    panel->visible = j.value("visible", true);
    panel->enabled = j.value("enabled", true);

    if (j.contains("size") && j["size"].is_array() && j["size"].size() >= 2) {
        panel->size = {j["size"][0].get<float>(), j["size"][1].get<float>()};
    }
    if (j.contains("anchor")) panel->anchor = MenuDefinition::parseAnchor(j["anchor"].get<std::string>());
    if (j.contains("offset") && j["offset"].is_array() && j["offset"].size() >= 2) {
        panel->offset = {j["offset"][0].get<float>(), j["offset"][1].get<float>()};
    }

    if (j.contains("children") && j["children"].is_array()) {
        for (auto& childJ : j["children"]) {
            auto child = MenuDefinition::buildWidget(childJ);
            if (child) panel->addChild(std::move(child));
        }
    }
    return panel;
}

std::unique_ptr<UIWidget> MenuDefinition::buildWidget(const nlohmann::json& j) {
    auto w = buildWidgetTyped(j);
    if (w) {
        w->tooltip     = j.value("tooltip", "");
        w->tooltipBind = j.value("tooltipBind", "");
        // G-150: drag/drop is shared by every widget type, like the tooltip.
        w->dragPayload = j.value("drag", "");
        w->dragBind    = j.value("dragBind", "");
        w->dropBind    = j.value("dropBind", "");
        // Every widget type honors visibleWhen (EndarSpire2 2026-12-30: a HUD button's gate was a known key but never
        // read, so a hidden button stayed clickable over the one shown in its place).
        if (w->visibleWhen.empty()) w->visibleWhen = j.value("visibleWhen", "");
        w->enabledWhen = j.value("enabledWhen", "");
        // "font": "title" is the GameMenuRenderer title style; any other name is a project font.
        if (j.contains("font") && j["font"].is_string() && j["font"].get<std::string>() != "title")
            w->fontName = j["font"].get<std::string>();
        readTextEffect(*w, j);
    }
    return w;
}

std::unique_ptr<UIPanel> MenuDefinition::buildFromJson(
    const nlohmann::json& j,
    const CallbackMap& buttonCallbacks,
    const SliderCallbackMap& sliderCallbacks,
    const CheckboxCallbackMap& checkboxCallbacks,
    const DropdownCallbackMap& dropdownCallbacks)
{
    auto panel = buildFromJson(j);
    if (!panel) return nullptr;

    // Wire callbacks by ID
    for (auto& [id, cb] : buttonCallbacks) {
        auto* w = panel->findChild(id);
        if (w && w->type() == WidgetType::Button) {
            static_cast<UIButton*>(w)->onClick = cb;
        }
    }
    for (auto& [id, cb] : sliderCallbacks) {
        auto* w = panel->findChild(id);
        if (w && w->type() == WidgetType::Slider) {
            static_cast<UISlider*>(w)->onChange = cb;
        }
    }
    for (auto& [id, cb] : checkboxCallbacks) {
        auto* w = panel->findChild(id);
        if (w && w->type() == WidgetType::Checkbox) {
            static_cast<UICheckbox*>(w)->onChange = cb;
        }
    }
    for (auto& [id, cb] : dropdownCallbacks) {
        auto* w = panel->findChild(id);
        if (w && w->type() == WidgetType::Dropdown) {
            static_cast<UIDropdown*>(w)->onChange = cb;
        }
    }
    return panel;
}

nlohmann::json MenuDefinition::toJson(const UIPanel& panel) {
    nlohmann::json j;
    j["type"] = "panel";
    j["id"] = panel.id;
    j["title"] = panel.title;
    j["showBackground"] = panel.showBackground;
    j["size"] = {panel.size.x, panel.size.y};
    j["offset"] = {panel.offset.x, panel.offset.y};

    auto anchorStr = [](Anchor a) -> std::string {
        switch (a) {
            case Anchor::TopLeft:      return "TopLeft";
            case Anchor::TopCenter:    return "TopCenter";
            case Anchor::TopRight:     return "TopRight";
            case Anchor::CenterLeft:   return "CenterLeft";
            case Anchor::Center:       return "Center";
            case Anchor::CenterRight:  return "CenterRight";
            case Anchor::BottomLeft:   return "BottomLeft";
            case Anchor::BottomCenter: return "BottomCenter";
            case Anchor::BottomRight:  return "BottomRight";
        }
        return "Center";
    };
    j["anchor"] = anchorStr(panel.anchor);

    nlohmann::json childrenArr = nlohmann::json::array();
    for (auto& child : panel.children) {
        nlohmann::json cj;
        cj["id"] = child->id;
        cj["visible"] = child->visible;
        cj["enabled"] = child->enabled;
        cj["size"] = {child->size.x, child->size.y};

        switch (child->type()) {
            case WidgetType::Label: {
                auto* w = static_cast<UILabel*>(child.get());
                cj["type"] = "label";
                cj["text"] = w->text;
                cj["isTitle"] = w->isTitle;
                break;
            }
            case WidgetType::Button: {
                auto* w = static_cast<UIButton*>(child.get());
                cj["type"] = "button";
                cj["text"] = w->text;
                break;
            }
            case WidgetType::Slider: {
                auto* w = static_cast<UISlider*>(child.get());
                cj["type"] = "slider";
                cj["label"] = w->label;
                cj["value"] = w->value;
                cj["min"] = w->minVal;
                cj["max"] = w->maxVal;
                break;
            }
            case WidgetType::Checkbox: {
                auto* w = static_cast<UICheckbox*>(child.get());
                cj["type"] = "checkbox";
                cj["label"] = w->label;
                cj["checked"] = w->checked;
                break;
            }
            case WidgetType::Dropdown: {
                auto* w = static_cast<UIDropdown*>(child.get());
                cj["type"] = "dropdown";
                cj["label"] = w->label;
                cj["options"] = w->options;
                cj["selected"] = w->selectedIndex;
                break;
            }
            case WidgetType::ProgressBar: {
                auto* w = static_cast<UIProgressBar*>(child.get());
                cj["type"] = "progressbar";
                cj["label"] = w->label;
                cj["value"] = w->value;
                cj["min"] = w->minVal;
                cj["max"] = w->maxVal;
                if (w->fillDirection != "right") cj["fillDirection"] = w->fillDirection;
                if (!w->bind.empty()) cj["bind"] = w->bind;
                break;
            }
            case WidgetType::Panel: {
                cj = toJson(*static_cast<UIPanel*>(child.get()));
                break;
            }
            default: break;
        }
        childrenArr.push_back(cj);
    }
    j["children"] = childrenArr;
    return j;
}

// ════════════════════════════════════════════════════════════════
// HUD data binding application
// ════════════════════════════════════════════════════════════════

namespace {
std::string trimTerm(const std::string& s) {
    const size_t b = s.find_first_not_of(" \t");
    const size_t e = s.find_last_not_of(" \t");
    return b == std::string::npos ? std::string() : s.substr(b, e - b + 1);
}
// "key OP rhs" (OP one of <= >= == != < >), rhs a number or another key. EndarSpire2 2027-01-01: setup menus gate
// their +/- buttons on bounds and a point budget. Returns false when the term has no operator.
bool splitComparison(const std::string& term, std::string& lhs, std::string& op, std::string& rhs) {
    static const char* ops[] = {"<=", ">=", "==", "!=", "<", ">"};
    for (const char* o : ops) {
        const size_t at = term.find(o, term[0] == '!' ? 1 : 0);
        if (at == std::string::npos || at == 0) continue;
        lhs = trimTerm(term.substr(0, at));
        op = o;
        rhs = trimTerm(term.substr(at + std::strlen(o)));
        return !lhs.empty() && !rhs.empty();
    }
    return false;
}
std::optional<float> operandValue(const std::string& s, const HudDataContext& ctx) {
    char* end = nullptr;
    const float n = std::strtof(s.c_str(), &end);
    if (end && *end == '\0' && end != s.c_str()) return n;
    return ctx.resolveFloat(s);
}
}  // namespace

// "{{save.0.selected}}" reads as "save.0.selected": menu text uses the token spelling, so authors reach for it in
// gates too, and the braced key used to resolve to nothing and hide the widget forever (EndarSpire2 2027-01-02).
static std::string stripTokenBraces(const std::string& expr) {
    if (expr.find("{{") == std::string::npos) return expr;
    std::string out;
    out.reserve(expr.size());
    for (size_t i = 0; i < expr.size(); ++i) {
        if ((expr[i] == '{' || expr[i] == '}') && i + 1 < expr.size() && expr[i + 1] == expr[i]) { ++i; continue; }
        out.push_back(expr[i]);
    }
    return out;
}

bool evalVisibleWhen(const std::string& exprIn, const HudDataContext& ctx) {
    const std::string expr = stripTokenBraces(exprIn);
    size_t pos = 0;
    while (pos <= expr.size()) {
        size_t amp = expr.find("&&", pos);
        std::string term = trimTerm(expr.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos));
        if (term.empty()) return false;   // malformed ("a &&") stays hidden, fail-closed
        std::string lhs, op, rhs;
        if (splitComparison(term, lhs, op, rhs)) {
            // A missing operand fails closed, like a missing provider.
            const auto a = operandValue(lhs, ctx), b = operandValue(rhs, ctx);
            if (!a || !b) return false;
            const bool ok = op == "<=" ? *a <= *b : op == ">=" ? *a >= *b : op == "==" ? std::fabs(*a - *b) < 1e-4f
                          : op == "!=" ? std::fabs(*a - *b) >= 1e-4f : op == "<" ? *a < *b : *a > *b;
            if (!ok) return false;
        } else {
            const bool negate = term[0] == '!';
            auto v = ctx.resolveFloat(negate ? term.substr(1) : term);
            if (!(v && ((*v > 0.5f) != negate))) return false;
        }
        if (amp == std::string::npos) break;
        pos = amp + 2;
    }
    return true;
}

std::vector<std::string> visibleWhenKeys(const std::string& exprIn) {
    const std::string expr = stripTokenBraces(exprIn);
    std::vector<std::string> keys;
    size_t pos = 0;
    while (pos <= expr.size()) {
        size_t amp = expr.find("&&", pos);
        std::string term = expr.substr(pos, amp == std::string::npos ? std::string::npos : amp - pos);
        const size_t b = term.find_first_not_of(" \t!");
        const size_t e = term.find_last_not_of(" \t");
        if (b != std::string::npos) {
            std::string key = term.substr(b, e - b + 1), lhs, op, rhs;
            if (splitComparison(key, lhs, op, rhs)) key = lhs;   // a comparison's key is its left side
            keys.push_back(key);
        }
        if (amp == std::string::npos) break;
        pos = amp + 2;
    }
    return keys;
}

// Apply a context's scalar value/visibility bindings to one widget.
static void applyScalarBind(UIWidget* w, const HudDataContext& ctx) {
    if (!w) return;
    if (!w->enabledWhen.empty()) w->enabled = evalVisibleWhen(w->enabledWhen, ctx);
    // A text input bound to a value follows it while the player is not typing in it.
    if (w->type() == WidgetType::TextInput && !w->bind.empty()) {
        auto* ti = static_cast<UITextInput*>(w);
        if (auto s = ctx.resolveText(w->bind)) {
            const bool outsideChange = ti->boundSeenValid && *s != ti->boundSeen && *s != ti->text;
            if (!ti->focused || outsideChange) ti->text = *s;
            ti->boundSeen = *s;
            ti->boundSeenValid = true;
        }
    }
    if (!w->visibleWhen.empty()) {
        // Fail-closed: a gated element with no provider registered stays hidden
        // (so e.g. combat panels don't show empty in hosts that lack combat state).
        // A leading '!' negates the key ("hide WHILE a dialogue is up") and stays
        // fail-closed too: no provider -> hidden either way.
        // G-183: several terms joined by "&&", all of which must hold - the way a panel says
        // "actionbar.visible && !spellbook.visible" so two elements that fight for the same
        // ground never show together. (A silent single-key parse of "a && b" is what hid the
        // XP bar in G-173; the expression is now real, and the layout gate reads the same terms.)
        w->visible = evalVisibleWhen(w->visibleWhen, ctx);
    }
    // A button outside any repeater with an actionBind (EndarSpire2 2026-12-30: a project journal's own Sort / Close
    // buttons did nothing - only repeater rows were wired). Its record carries the authored "payload" and its id.
    if (w->type() == WidgetType::Button && !w->actionBind.empty() && !w->staticActionWired) {
        auto* btn = static_cast<UIButton*>(w);
        if (auto h = ctx.resolveAction(w->actionBind)) {
            HudRecord rec;
            rec.texts["payload"] = w->actionPayload;
            rec.texts["action"] = w->actionPayload;
            rec.texts["id"] = w->id;
            auto handler = *h;
            btn->onClick = [handler, rec] { handler(rec); };
            w->staticActionWired = true;
        }
    }
    if (w->bind.empty()) return;
    // The bind resolves while the widget itself is known shown or not (visibleWhen above just ran).
    const bool parentShown = ctx.bindingShown();
    ctx.setBindingShown(parentShown && w->visible);
    struct RestoreShown { const HudDataContext& c; bool v; ~RestoreShown() { c.setBindingShown(v); } } restoreShown{ctx, parentShown};
    switch (w->type()) {
        case WidgetType::ProgressBar:
            if (auto v = ctx.resolveFloat(w->bind)) static_cast<UIProgressBar*>(w)->value = *v;
            break;
        case WidgetType::Compass: {
            auto* c = static_cast<UICompass*>(w);
            if (auto v = ctx.resolveFloat(w->bind)) c->heading = *v;
            if (auto l = ctx.resolveList(c->poiBind)) {
                c->pois.clear();
                for (const auto& r : *l) {
                    UICompass::Poi p;
                    if (auto it = r.texts.find("label"); it != r.texts.end()) p.label = it->second;
                    if (auto it = r.floats.find("bearing"); it != r.floats.end()) p.bearing = it->second;
                    c->pois.push_back(std::move(p));
                }
            }
            break;
        }
        case WidgetType::Minimap: {
            auto* m = static_cast<UIMinimap*>(w);
            m->havePlayer = false;
            if (auto l = ctx.resolveList(w->bind); l && !l->empty()) {
                const auto& r = l->front();
                auto f = [&](const char* k) { auto it = r.floats.find(k); return it != r.floats.end() ? it->second : 0.0f; };
                m->px = f("x"); m->pz = f("z"); m->heading = f("heading");
                m->havePlayer = true;
            }
            m->markers.clear();
            if (auto l = ctx.resolveList(m->markersBind))
                for (const auto& r : *l) {
                    UIMinimap::Marker mk;
                    if (auto it = r.floats.find("x"); it != r.floats.end()) mk.x = it->second;
                    if (auto it = r.floats.find("z"); it != r.floats.end()) mk.z = it->second;
                    if (auto it = r.texts.find("kind"); it != r.texts.end()) mk.kind = it->second;
                    m->markers.push_back(std::move(mk));
                }
            break;
        }
        case WidgetType::Label:
            if (auto s = ctx.resolveText(w->bind)) static_cast<UILabel*>(w)->text = *s;
            else if (auto v = ctx.resolveFloat(w->bind)) {
                char buf[32]; snprintf(buf, sizeof(buf), "%g", *v);
                static_cast<UILabel*>(w)->text = buf;
            }
            break;
        case WidgetType::Button:
            if (auto s = ctx.resolveText(w->bind)) static_cast<UIButton*>(w)->text = *s;
            break;
        case WidgetType::Image: {   // a texture index from a provider (video frames), or an image path (portraits)
            auto* img = static_cast<UIImage*>(w);
            if (auto v = ctx.resolveFloat(w->bind)) { img->boundTexture = static_cast<int>(*v); break; }
            img->boundTexture = -1;
            if (auto path = ctx.resolveText(w->bind)) {
                if (img->imagePath != *path) { img->imagePath = *path; img->loadedTexture = -1; }
            }
            break;
        }
        default: break;
    }
}

// Field name behind an "item.<field>" key (empty if not an item binding).
static std::string itemField(const std::string& key) {
    static const std::string prefix = "item.";
    return (key.rfind(prefix, 0) == 0) ? key.substr(prefix.size()) : std::string();
}

// Apply one list record to a generated item subtree (binds keyed "item.<field>").
static void applyRecord(UIWidget* w, const HudRecord& rec, const HudDataContext* ctx = nullptr) {
    if (!w) return;
    // TOOLTIP (G-148): shared by every widget type, so it is resolved before the
    // type-specific work below. "tooltipBind":"item.why" -> rec.texts["why"].
    if (!w->tooltipBind.empty()) {
        const std::string f = itemField(w->tooltipBind);
        auto it = rec.texts.find(f);
        // An ABSENT key means empty, not "leave what was there". Rows are reused between
        // frames, so keeping the old value shows the previous row's data.
        w->tooltip = (it != rec.texts.end()) ? it->second : std::string();
    }
    // DRAG PAYLOAD (G-150): what this row hands to the pointer when picked up.
    if (!w->dragBind.empty()) {
        const std::string f = itemField(w->dragBind);
        auto it = rec.texts.find(f);
        w->dragPayload = (it != rec.texts.end()) ? it->second : std::string();
    }
    // DROP TARGET (G-150): wired exactly as onClick is from actionBind, and for the same
    // reason - the handler must carry THIS row, so it knows which slot was dropped on.
    if (ctx && !w->dropBind.empty()) {
        if (auto h = ctx->resolveAction(w->dropBind)) {
            auto handler = *h;
            HudRecord copy = rec;
            w->onDrop = [handler, copy](const std::string& payload, bool onTarget) {
                HudRecord r = copy;
                r.texts["_drag"] = payload;                       // what was dragged
                r.texts["_drop"] = onTarget ? "target" : "none";  // where it landed
                handler(r);
            };
        }
    }
    if (w->type() == WidgetType::Button) {
        auto* btn = static_cast<UIButton*>(w);
        if (!w->bind.empty()) {
            const std::string f = itemField(w->bind);
            auto it = rec.texts.find(f);
            btn->text = (it != rec.texts.end()) ? it->second : std::string();
        }
        // ICON (G-148): the row names its own PNG. Changing the path invalidates the
        // cached texture index, exactly as UIImage does — rows are reused between frames
        // and a stale index would show the previous row's icon.
        if (!btn->iconBind.empty()) {
            const std::string f = itemField(btn->iconBind);
            auto it = rec.texts.find(f);
            const std::string want = (it != rec.texts.end()) ? it->second : std::string();
            if (btn->iconPath != want) {
                btn->iconPath = want;
                btn->loadedIcon = -1;   // path changed - reload (cached by the renderer)
            }
        }
        auto en = rec.floats.find("enabled");
        btn->enabled = (en == rec.floats.end()) || en->second > 0.5f;
        // "armed" rows glow ember (a spell waiting for its target); the theme colour otherwise
        auto armed = rec.floats.find("armed");
        // (EndarSpire2 2026-12-30: this reset every row to "unset", so authored row colours never drew)
        btn->customBg = (armed != rec.floats.end() && armed->second > 0.5f) ? glm::vec4(0.85f, 0.45f, 0.15f, 1.0f)
                                                                            : btn->authoredBg;
        if (ctx && !w->actionBind.empty()) {
            if (auto h = ctx->resolveAction(w->actionBind)) {
                auto handler = *h; HudRecord copy = rec;
                btn->onClick = [handler, copy] { handler(copy); };
            }
        }
    }
    if (!w->visibleWhen.empty()) {
        const bool negate = w->visibleWhen[0] == '!';
        std::string f = itemField(negate ? w->visibleWhen.substr(1) : w->visibleWhen);
        if (!f.empty()) {
            auto it = rec.floats.find(f);
            if (it != rec.floats.end()) w->visible = ((it->second > 0.5f) != negate);
        }
    }
    if (!w->bind.empty()) {
        std::string f = itemField(w->bind);
        if (!f.empty()) {
            switch (w->type()) {
                case WidgetType::ProgressBar: {
                    auto it = rec.floats.find(f);
                    if (it != rec.floats.end()) static_cast<UIProgressBar*>(w)->value = it->second;
                    break;
                }
                case WidgetType::Label: {
                    auto it = rec.texts.find(f);
                    if (it != rec.texts.end()) static_cast<UILabel*>(w)->text = it->second;
                    else {
                        auto fit = rec.floats.find(f);
                        if (fit != rec.floats.end()) {
                            char buf[32]; snprintf(buf, sizeof(buf), "%g", fit->second);
                            static_cast<UILabel*>(w)->text = buf;
                        }
                    }
                    break;
                }
                case WidgetType::Image: {
                    auto* img = static_cast<UIImage*>(w);
                    auto it = rec.texts.find(f);
                    const std::string want = (it != rec.texts.end()) ? it->second : std::string();
                    if (img->imagePath != want) {
                        img->imagePath = want;
                        img->loadedTexture = -1;  // path changed — reload (cached by renderer)
                    }
                    // Selection highlight: full-bright icon when selected, dimmed otherwise.
                    auto sel = rec.floats.find("selected");
                    float b = (sel != rec.floats.end() && sel->second > 0.5f) ? 1.0f : 0.5f;
                    img->tintColor = {b, b, b, 1.0f};
                    break;
                }
                default: break;
            }
        }
    }
    if (w->type() == WidgetType::Panel) {
        for (auto& c : static_cast<UIPanel*>(w)->children) applyRecord(c.get(), rec, ctx);
    }
}

bool applyModalOverlays(UISystem& ui) {
    // HUD screens are the un-namespaced ones (loadHudInto adds them by panel id: "hud_journal");
    // menu / settings / pause screens live in "<name>:*" namespaces and are not touched.
    // A modal hides the non-modal HUD screens at or BELOW its layer only: a full-screen video (layer 100) and its
    // captions (110) started from a dialogue node must draw over the modal dialogue box (layer 0), not vanish under
    // it (2026-12-19: play_video from a dialogue reported active playback but never showed).
    // Roots this function hid last frame come back first; the rules below hide them again while they still apply.
    // (Roots with a visibleWhen are recomputed by their bindings every frame and are left to them.)
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.find(':') != std::string::npos) continue;
        UIPanel* root = ui.getScreen(name);
        if (root && root->hiddenByOverlay) {
            root->hiddenByOverlay = false;
            if (root->visibleWhen.empty()) root->visible = true;
        }
    }
    auto hide = [](UIPanel* root) {
        if (root->visible) { root->visible = false; root->hiddenByOverlay = true; }
    };
    bool anyModal = false;
    int modalLayer = 0;
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.find(':') != std::string::npos) continue;
        UIPanel* root = ui.getScreen(name);
        if (root && root->modal && root->visible && vis) {
            modalLayer = anyModal ? std::max(modalLayer, root->layer) : root->layer;
            anyModal = true;
        }
    }
    // A visible full-screen modal (the movie, layer 100) covers the whole view: every HUD screen under it, modal or
    // not (the dialogue box at layer 0), is hidden too, so nothing under the movie stays visible or clickable
    // (EndarSpire2 2026-12-31: the escape movie played from a dialogue choice).
    int coverLayer = INT_MIN;
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.find(':') != std::string::npos) continue;
        UIPanel* root = ui.getScreen(name);
        if (root && root->modal && root->fillScreen && root->visible && vis) coverLayer = std::max(coverLayer, root->layer);
    }
    if (anyModal) {
        for (const auto& [name, vis] : ui.getScreenList()) {
            if (name.find(':') != std::string::npos) continue;
            UIPanel* root = ui.getScreen(name);
            if (!root) continue;
            if ((!root->modal && root->layer <= modalLayer) || root->layer < coverLayer) hide(root);
        }
    }
    if (ui.hudHidden()) {   // set_hud_visible false: a cutscene hides the gameplay HUD, modals and `keep` stay
        const auto& keep = ui.hudKeep();
        for (const auto& [name, vis] : ui.getScreenList()) {
            if (name.find(':') != std::string::npos) continue;
            if (std::find(keep.begin(), keep.end(), name) != keep.end()) continue;
            UIPanel* root = ui.getScreen(name);
            if (root && !root->modal) hide(root);
        }
        ui.setWorldLabelsSuppressed(true);
        return true;   // the caller also drops queued world labels
    }
    // A visible full-window game screen (party select, equipment, settings, narrative: an "overlayScreen") takes the
    // input: world prompts ("[E] Close Footlocker") must not draw over it (EndarSpire2 2026-12-31). Only labels are
    // dropped; the return value still means "a modal is up". A project's always-on menu panels are not overlays.
    bool anyOverlay = false;
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (!vis) continue;
        UIPanel* root = ui.getScreen(name);
        if (root && root->overlayScreen && root->visible) { anyOverlay = true; break; }
    }
    ui.setWorldLabelsSuppressed(anyModal || anyOverlay);
    return anyModal;
}

void applyHudBindings(UIWidget* root, const HudDataContext& ctx, bool shown) {
    if (!root) return;
    const bool outerShown = ctx.bindingShown();
    ctx.setBindingShown(shown);
    applyScalarBind(root, ctx);   // evaluates root->visibleWhen, then resolves its bind with shown && visible
    shown = shown && root->visible;
    ctx.setBindingShown(shown);
    struct Restore { const HudDataContext& c; bool v; ~Restore() { c.setBindingShown(v); } } restore{ctx, outerShown};

    if (root->type() == WidgetType::Repeater) {
        auto* rep = static_cast<UIRepeater*>(root);
        std::vector<HudRecord> recs;
        if (auto l = ctx.resolveList(rep->bind)) recs = std::move(*l);
        // Rebuild item widgets only when the count changes (cheap steady state).
        if (rep->generated.size() != recs.size()) {
            rep->generated.clear();
            if (!rep->itemTemplateJson.empty()) {
                try {
                    auto tj = nlohmann::json::parse(rep->itemTemplateJson);
                    for (size_t i = 0; i < recs.size(); ++i) {
                        if (auto item = MenuDefinition::buildWidget(tj)) rep->generated.push_back(std::move(item));
                    }
                } catch (const std::exception&) { /* malformed template — skip */ }
            }
        }
        for (size_t i = 0; i < rep->generated.size() && i < recs.size(); ++i) {
            applyRecord(rep->generated[i].get(), recs[i], &ctx);
        }
        return;  // repeater has no static children to recurse
    }

    if (root->type() == WidgetType::Panel) {
        for (auto& c : static_cast<UIPanel*>(root)->children) applyHudBindings(c.get(), ctx, shown);
    }
}

// ════════════════════════════════════════════════════════════════
// Menu loader (GameMenuRenderer schema -> UISystem screens, no ImGui)
// ════════════════════════════════════════════════════════════════

static glm::vec4 parseColorArr(const nlohmann::json& j, glm::vec4 def) {
    if (j.is_array() && j.size() >= 4)
        return {j[0].get<float>(), j[1].get<float>(), j[2].get<float>(), j[3].get<float>()};
    return def;
}

// G-179: which panel a namespace starts on (its layout's `start_panel`), so backOutOfSubmenu
// can return to it without re-reading the JSON. Keyed by the "<name>:" prefix.
static std::unordered_map<std::string, std::string>& namespaceStartPanels() {
    static std::unordered_map<std::string, std::string> s;
    return s;
}

// Show only one screen within a "<prefix>*" namespace (submenu navigation). Works
// for any overlay namespace ("menu:", "settings:", …) so sub-panels can navigate.
static void showOnlyInNamespace(UISystem& ui, const std::string& nsPrefix,
                                const std::string& screen) {
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.rfind(nsPrefix, 0) != 0) continue;
        if (name == screen) ui.showScreen(name); else ui.hideScreen(name);
    }
}

// The screens a menu / game screen hid when it opened, per namespace ("menu:", "loading:", ...). Unloading restores
// exactly those: restoring EVERY screen also showed screens hidden for their own reasons - closing the loading screen
// after a menu scene loaded showed all 26 of its panels at once (EndarSpire2 2027-01-02).
static std::map<std::string, std::set<std::string>>& hiddenByNamespace() {
    static std::map<std::string, std::set<std::string>> m;
    return m;
}
static void hideOthersFor(UISystem& ui, const std::string& ns) {
    auto& hidden = hiddenByNamespace()[ns];
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.rfind(ns, 0) == 0) continue;
        // Visible now, or hidden only because another open namespace hides it (the loading screen under a menu):
        // this namespace restores it too, whichever closes last.
        bool heldElsewhere = false;
        for (const auto& [other, set] : hiddenByNamespace())
            if (other != ns && set.count(name)) { heldElsewhere = true; break; }
        if (vis || heldElsewhere) hidden.insert(name);
        ui.hideScreen(name);
    }
}
static void restoreHiddenBy(UISystem& ui, const std::string& ns) {
    auto it = hiddenByNamespace().find(ns);
    if (it == hiddenByNamespace().end()) return;
    const std::set<std::string> names = std::move(it->second);
    hiddenByNamespace().erase(it);
    for (const auto& name : names) {
        if (!ui.getScreen(name)) continue;
        // A screen another open namespace still hides stays hidden until that one closes.
        bool heldElsewhere = false;
        for (const auto& [other, set] : hiddenByNamespace())
            if (set.count(name)) { heldElsewhere = true; break; }
        if (!heldElsewhere) ui.showScreen(name);
    }
}

void unloadMenuFrom(UISystem& ui) {
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.rfind("menu:", 0) == 0) ui.removeScreen(name);
    }
    // Restore the game HUD screens that were hidden while the menu was up.
    restoreHiddenBy(ui, "menu:");
}

// Replace {{token}} occurrences in text via actions.onResolveVariable (static, at
// load time). Unresolved tokens (or no resolver) are left literal.
static std::string resolveTokens(const std::string& text, const MenuActions& actions) {
    if (!actions.onResolveVariable || text.find("{{") == std::string::npos) return text;
    std::string out;
    size_t i = 0;
    while (i < text.size()) {
        size_t open = text.find("{{", i);
        if (open == std::string::npos) { out += text.substr(i); break; }
        out += text.substr(i, open - i);
        size_t close = text.find("}}", open + 2);
        if (close == std::string::npos) { out += text.substr(open); break; }
        std::string token = text.substr(open + 2, close - (open + 2));
        size_t a = token.find_first_not_of(" \t");
        size_t b = token.find_last_not_of(" \t");
        token = (a == std::string::npos) ? std::string() : token.substr(a, b - a + 1);
        auto val = actions.onResolveVariable(token);
        out += val ? *val : text.substr(open, close + 2 - open);  // leave literal if unresolved
        i = close + 2;
    }
    return out;
}

// Appear-animation fields, shared by every element type on both build paths.
// Schema matches the retired ImGui GameMenuRenderer ("animation" /
// "animation_delay" / "animation_duration") so existing authored menus keep
// working. Unknown animation names are ignored (renders settled).
// Per-element color: [r,g,b] or [r,g,b,a] floats 0-1. Returns alpha-0 (the
// "unset → use theme" sentinel) when absent or malformed.
static glm::vec4 parseElemColor(const nlohmann::json& el, const char* key) {
    if (!el.contains(key)) return {0, 0, 0, 0};
    const auto& v = el[key];
    if (!v.is_array() || v.size() < 3) return {0, 0, 0, 0};
    return {v[0].get<float>(), v[1].get<float>(), v[2].get<float>(),
            v.size() >= 4 ? v[3].get<float>() : 1.0f};
}

static void parseAppearAnim(const nlohmann::json& el, UIWidget& w) {
    const std::string anim = el.value("animation", "");
    if (anim.empty()) return;
    if      (anim == "fade_in")        w.appearAnim = UIWidget::AppearAnim::FadeIn;
    else if (anim == "slide_in_left")  w.appearAnim = UIWidget::AppearAnim::SlideInLeft;
    else if (anim == "slide_in_right") w.appearAnim = UIWidget::AppearAnim::SlideInRight;
    else if (anim == "slide_in_up")    w.appearAnim = UIWidget::AppearAnim::SlideInUp;
    else return;
    w.appearDelay    = el.value("animation_delay", 0.0f);
    w.appearDuration = el.value("animation_duration", 0.4f);
}

static std::unique_ptr<UIWidget> buildMenuElement(const nlohmann::json& el, float sx, float sy,
        const MenuActions& actions, UISystem& ui, const std::string& startPanel,
        const std::string& nsPrefix);

// The per-type builder. buildMenuElement (below) wraps it to apply the common
// appear-animation fields, so nested panel children get them too.
static std::unique_ptr<UIWidget> buildMenuElementInner(const nlohmann::json& el, float sx, float sy,
        const MenuActions& actions, UISystem& ui, const std::string& startPanel,
        const std::string& nsPrefix) {
    std::string type = el.value("type", "");
    glm::vec2 posv{0, 0}, sizev{100, 40};
    if (el.contains("position") && el["position"].is_array() && el["position"].size() >= 2)
        posv = {el["position"][0].get<float>() * sx, el["position"][1].get<float>() * sy};
    if (el.contains("size") && el["size"].is_array() && el["size"].size() >= 2)
        sizev = {el["size"][0].get<float>() * sx, el["size"][1].get<float>() * sy};

    if (type == "label") {
        auto w = std::make_unique<UILabel>();
        w->text = resolveTokens(el.value("text", ""), actions);
        w->isTitle = (el.value("font", "") == "title");
        w->position = posv; w->size = sizev;
        // Same align/wrap semantics as MenuDefinition::buildWidget — this is the
        // OTHER label path (menu scenes + intro/victory/credits/loading overlays);
        // the screenshot probe caught it missing the align parse entirely.
        const std::string al = el.value("align", "left");
        if (al == "center")      w->align = UILabel::HAlign::Center;
        else if (al == "right")  w->align = UILabel::HAlign::Right;
        w->wrapWidth = el.value("wrapWidth", 0.0f) * sx;
        if (w->wrapWidth <= 0.0f && el.contains("size") && sizev.x > 0.0f)
            w->wrapWidth = sizev.x;   // authored width bounds the text
        w->customColor = parseElemColor(el, el.contains("text_color") ? "text_color" : "color");
        w->customScale = el.value("scale", 0.0f);
        parseLabelBoxAlign(*w, el, el.contains("size") ? sizev : glm::vec2(0.0f));
        return w;
    }
    if (type == "image") {
        auto w = std::make_unique<UIImage>();
        // tokens resolve ("{{party_select.option.0.portrait}}"): a list screen's per-row picture
        w->imagePath = resolveTokens(el.value("image", el.value("imagePath", std::string())), actions);
        w->id = el.value("id", "");
        w->bind = el.value("bind", "");
        w->fitContain = el.value("fit", std::string("stretch")) == "contain";
        bindPreviewImage(*w, el);
        w->position = posv; w->size = sizev;
        return w;
    }
    if (type == "panel") {
        // Nested panel inside a menu screen — the container for scrollable
        // content (lore pages, credits rolls, long option lists). Children
        // recurse through this same builder, so anything a screen can hold,
        // a panel can hold.
        auto w = std::make_unique<UIPanel>();
        w->id = el.value("id", "");
        w->position = posv; w->size = sizev;
        w->freeLayout = true;
        w->showBackground = el.value("showBackground", true);
        w->customBg = parseElemColor(el, "color");   // menu-scene schema: "color" = the panel's fill
        w->clipChildren = el.value("clip", true);
        w->scrollable = el.value("scrollable", false);
        w->autoHeight = el.value("autoSize", false);
        w->autoWidth  = el.value("autoWidth", false);
        if (el.contains("maxSize") && el["maxSize"].is_array() && el["maxSize"].size() == 2)
            w->maxSize = {el["maxSize"][0].get<float>() * sx, el["maxSize"][1].get<float>() * sy};
        if (el.contains("children") && el["children"].is_array())
            for (const auto& c : el["children"])
                if (auto cw = buildMenuElement(c, sx, sy, actions, ui, startPanel, nsPrefix))
                    w->addChild(std::move(cw));
        return w;
    }
    if (type == "button") {
        auto w = std::make_unique<UIButton>();
        w->text = resolveTokens(el.value("text", ""), actions);
        w->position = posv; w->size = sizev;
        readButtonSkin(*w, el);
        if (el.contains("action") && el["action"].is_object()) {
            const auto& a = el["action"];
            std::string at = a.value("type", "");
            std::string target = a.value("target", "");
            UISystem* uip = &ui;
            if (at == "transition_scene") { auto cb = actions.onTransitionScene; w->onClick = [cb, target] { if (cb) cb(target); }; }
            else if (at == "quit_game")    { auto cb = actions.onQuit;     w->onClick = [cb] { if (cb) cb(); }; }
            else if (at == "load_game")    { auto cb = actions.onLoadGame; w->onClick = [cb] { if (cb) cb(); }; }
            else if (at == "resume")       { auto cb = actions.onResume;   w->onClick = [cb] { if (cb) cb(); }; }
            // A host that cannot open settings / go to a main menu leaves the action unset: the button is shown
            // disabled rather than consuming clicks that do nothing (EndarSpire2 2026-12-27).
            else if (at == "open_settings"){ auto cb = actions.onSettings; w->onClick = [cb] { if (cb) cb(); }; if (!cb) w->enabled = false; }
            else if (at == "main_menu")    { auto cb = actions.onMainMenu; w->onClick = [cb] { if (cb) cb(); }; if (!cb) w->enabled = false; }
            else if (at == "show_credits") { auto cb = actions.onShowCredits; w->onClick = [cb] { if (cb) cb(); }; }
            else if (at == "start_game")   { auto cb = actions.onStartGame;   w->onClick = [cb] { if (cb) cb(); }; }
            else if (at == "back")         { auto cb = actions.onBack;        w->onClick = [cb] { if (cb) cb(); }; }
            else if (at == "continue")     { auto cb = actions.onContinue;    w->onClick = [cb] { if (cb) cb(); }; }
            else if (at == "select_option"){ auto cb = actions.onSelectOption; int i = a.value("index", 0); w->onClick = [cb, i] { if (cb) cb(i); }; if (!cb) w->enabled = false; }
            else if (at == "open_submenu") { w->onClick = [uip, target, nsPrefix]    { showOnlyInNamespace(*uip, nsPrefix, nsPrefix + target); }; }
            else if (at == "close_submenu"){ w->onClick = [uip, startPanel, nsPrefix]{ showOnlyInNamespace(*uip, nsPrefix, nsPrefix + startPanel); }; }
            else if (at == "load_slot" || at == "delete_slot") {
                // Neither "slot" nor "index" (or "index":"selected") = the row select_slot highlighted.
                const std::string which = a.contains("slot") && a["slot"].is_string() ? a["slot"].get<std::string>()
                                        : (a.contains("index") && a["index"].is_number_integer() ? std::to_string(a["index"].get<int>())
                                                                                                : std::string("selected"));
                auto cb = at == "load_slot" ? actions.onLoadSlot : actions.onDeleteSlot;
                w->onClick = [cb, which] { if (cb) cb(which); };
                if (!cb || which.empty()) w->enabled = false;
            }
            else if (at == "select_slot") {
                auto cb = actions.onSelectSlot;
                const int i = a.value("index", 0);
                w->onClick = [cb, i] { if (cb) cb(i); };
                if (!cb) w->enabled = false;
            }
            else if (at == "run_actions" || at == "run_action" || at == "play_video") {
                nlohmann::json list = nlohmann::json::array();
                if (at == "run_actions" && a.contains("actions") && a["actions"].is_array()) list = a["actions"];
                else if (at == "run_action" && a.contains("action") && a["action"].is_object()) list.push_back(a["action"]);
                else if (at == "play_video") list.push_back(a);
                // open_submenu / close_submenu compose with host actions, in order, in this menu's namespace
                // (EndarSpire2 2026-12-31: a class-select button must set its choice AND go on to the next panel).
                auto cb = actions.onHostAction;
                w->onClick = [cb, list, uip, startPanel, nsPrefix] {
                    for (const auto& x : list) {
                        const std::string t = x.is_object() ? x.value("type", "") : std::string();
                        if (t == "open_submenu")
                            showOnlyInNamespace(*uip, nsPrefix, nsPrefix + x.value("target", ""));
                        else if (t == "close_submenu")
                            showOnlyInNamespace(*uip, nsPrefix, nsPrefix + startPanel);
                        else if (cb)
                            cb(x);
                    }
                };
                bool menuOnly = !list.empty();
                for (const auto& x : list) {
                    const std::string t = x.is_object() ? x.value("type", "") : std::string();
                    if (t != "open_submenu" && t != "close_submenu") menuOnly = false;
                }
                if ((!cb && !menuOnly) || list.empty()) w->enabled = false;
            }
            else if (at == "rebind")       { auto cb = actions.onRebindKey; std::string b = a.value("binding", ""); w->onClick = [cb, b] { if (cb) cb(b); }; if (!cb) w->enabled = false; }
            else if (!at.empty()) {
                // Any other type is a trigger action run by the host (EndarSpire2 2027-01-01: a menu button's
                // adjust_story_variable was silently ignored - only the types above were wired).
                auto cb = actions.onHostAction;
                w->onClick = [cb, a] { if (cb) cb(a); };
                if (!cb) w->enabled = false;
            }
        }
        // "hoverAction" / "hoverEndAction": any host action, a run_actions list, or open/close_submenu, run when the
        // pointer arrives on / leaves the button (set_story_variable + a label bound to story.<name> = a help panel).
        for (const char* key : {"hoverAction", "hoverEndAction"}) {
            if (!el.contains(key) || !el[key].is_object()) continue;
            const auto& h = el[key];
            const std::string ht = h.value("type", "");
            nlohmann::json list = nlohmann::json::array();
            if (ht == "run_actions" && h.contains("actions") && h["actions"].is_array()) list = h["actions"];
            else if (ht == "run_action" && h.contains("action") && h["action"].is_object()) list.push_back(h["action"]);
            else if (!ht.empty()) list.push_back(h);
            auto cb = actions.onHostAction;
            UISystem* uip = &ui;
            std::function<void()> fn = [cb, list, uip, startPanel, nsPrefix] {
                for (const auto& x : list) {
                    const std::string t = x.is_object() ? x.value("type", "") : std::string();
                    if (t == "open_submenu") showOnlyInNamespace(*uip, nsPrefix, nsPrefix + x.value("target", ""));
                    else if (t == "close_submenu") showOnlyInNamespace(*uip, nsPrefix, nsPrefix + startPanel);
                    else if (cb) cb(x);
                }
            };
            (std::string(key) == "hoverAction" ? w->onHoverEnter : w->onHoverEnd) = std::move(fn);
        }
        // Menu-scene schema (MCP add_menu_element / set_menu_element, samples/game_definitions/menu_demo.json):
        // "color" = the BUTTON'S BACKGROUND, "color_hover" = its hover background, "text_color" = the caption.
        // The UISystem port read "color" as the caption colour, so authored backgrounds rendered theme grey
        // (feedback EndarSpire2 2026-12-26). "bg" / "bgHover" stay accepted (HUD-module names).
        w->customBg      = parseElemColor(el, el.contains("color") ? "color" : "bg");
        w->customBgHover = parseElemColor(el, el.contains("color_hover") ? "color_hover" : "bgHover");
        w->customBgPressed = parseElemColor(el, el.contains("color_pressed") ? "color_pressed" : "bgPressed");
        w->customColor   = parseElemColor(el, el.contains("text_color") ? "text_color" : "textColor");
        // An authored "enabled": false holds (EndarSpire2 2027-01-01: menu-scene buttons ignored it and stayed
        // clickable). It only ever disables: a button the host could not wire stays disabled either way.
        if (el.contains("enabled") && el["enabled"].is_boolean() && !el["enabled"].get<bool>()) w->enabled = false;
        return w;
    }
    // Settings widgets — slider / checkbox / dropdown carrying a "setting" key are
    // bound bidirectionally to the host's GameSettings via onGetSetting (initial
    // value, at load) + onSetSetting (apply on change). Floats throughout (checkbox
    // 0/1, dropdown = selected index). See loadGameScreenInto / settings_screen.json.
    if (type == "slider") {
        auto w = std::make_unique<UISlider>();
        w->label = resolveTokens(el.value("label", ""), actions);
        w->position = posv; w->size = sizev;
        w->minVal = el.value("min", 0.0f);
        w->maxVal = el.value("max", 1.0f);
        const std::string key = el.value("setting", "");
        w->setting = key;
        w->value = (!key.empty() && actions.onGetSetting && (!actions.onHasSetting || actions.onHasSetting(key)))
                       ? actions.onGetSetting(key) : el.value("value", w->minVal);
        if (!key.empty()) { auto cb = actions.onSetSetting; w->onChange = [cb, key](float v) { if (cb) cb(key, v); }; }
        readSettingSkins(w.get(), el);
        return w;
    }
    if (type == "checkbox") {
        auto w = std::make_unique<UICheckbox>();
        w->label = resolveTokens(el.value("label", ""), actions);
        w->position = posv; w->size = sizev;
        const std::string key = el.value("setting", "");
        w->setting = key;
        w->checked = (!key.empty() && actions.onGetSetting && (!actions.onHasSetting || actions.onHasSetting(key)))
                         ? (actions.onGetSetting(key) > 0.5f) : el.value("checked", false);
        if (!key.empty()) { auto cb = actions.onSetSetting; w->onChange = [cb, key](bool b) { if (cb) cb(key, b ? 1.0f : 0.0f); }; }
        if (w->label.empty()) w->label = resolveTokens(el.value("text", std::string()), actions);
        readSettingSkins(w.get(), el);
        return w;
    }
    if (type == "dropdown") {
        auto w = std::make_unique<UIDropdown>();
        w->label = resolveTokens(el.value("label", ""), actions);
        w->position = posv; w->size = sizev;
        if (el.contains("options") && el["options"].is_array())
            for (const auto& o : el["options"]) w->options.push_back(o.get<std::string>());
        const std::string key = el.value("setting", "");
        w->setting = key;
        w->selectedIndex = (!key.empty() && actions.onGetSetting && (!actions.onHasSetting || actions.onHasSetting(key)))
            ? static_cast<int>(actions.onGetSetting(key) + 0.5f) : el.value("selected", 0);
        if (!key.empty()) { auto cb = actions.onSetSetting; w->onChange = [cb, key](int i) { if (cb) cb(key, static_cast<float>(i)); }; }
        readSettingSkins(w.get(), el);
        return w;
    }
    if (type == "repeater") {
        // A list bound to a HUD provider ("settings.resolutions", "save.slots", a journal...) on a menu or game screen
        // (EndarSpire2 2027-01-02: a display-options modal's resolution list drew nothing - menus never built a
        // repeater). The HUD builder makes it; item buttons run their actionBind handlers as on a HUD module.
        auto w = MenuDefinition::buildWidget(el);
        if (w) { w->position = posv; w->size = sizev; }
        return w;
    }
    if (type == "textinput") {
        auto w = std::make_unique<UITextInput>();
        w->placeholder = resolveTokens(el.value("placeholder", ""), actions);
        w->maxLength = el.value("maxLength", 255);
        w->position = posv; w->size = sizev;
        readTextInputStyle(*w, el);
        // A "setting" key binds the field to a string setting (AI model / key, etc.).
        const std::string key = el.value("setting", "");
        w->setting = key;
        if (!key.empty() && actions.onGetSettingText) w->text = actions.onGetSettingText(key);
        if (!key.empty()) {
            auto cb = actions.onSetSettingText;
            w->onChange = [cb, key](const std::string& v) { if (cb) cb(key, v); };
            w->onSubmit = [cb, key](const std::string& v) { if (cb) cb(key, v); };
        }
        // "variable": a story variable (EndarSpire2 2027-01-01: a character name field). The field shows it while
        // not being typed in, and every edit sets it, so it carries into the next scene like any story variable.
        const std::string var = el.value("variable", "");
        if (!var.empty() && key.empty()) {
            w->storyVariable = var;
            w->bind = "story." + var;
            auto host = actions.onHostAction;
            auto set = [host, var](const std::string& v) {
                if (host) host({{"type", "set_story_variable"}, {"name", var}, {"value", v}});
            };
            w->onChange = set;
            w->onSubmit = set;
        }
        return w;
    }
    return nullptr;
}

static std::unique_ptr<UIWidget> buildMenuElement(const nlohmann::json& el, float sx, float sy,
        const MenuActions& actions, UISystem& ui, const std::string& startPanel,
        const std::string& nsPrefix) {
    auto w = buildMenuElementInner(el, sx, sy, actions, ui, startPanel, nsPrefix);
    if (w) {
        parseAppearAnim(el, *w);
        // The authored id, so the layout lint and the test API name the element the JSON
        // names ("cs_hp_v"), not "(unnamed)" (G-184).
        if (w->id.empty()) w->id = el.value("id", "");
        // "font": a project font by name ("title" stays the title style).
        if (el.contains("font") && el["font"].is_string() && el["font"].get<std::string>() != "title")
            w->fontName = el["font"].get<std::string>();
        readTextEffect(*w, el);
        // Live state for data-authored setup menus (EndarSpire2 2027-01-01): "bind" shows a value each frame
        // ("story.<name>" is any story variable), "visibleWhen" / "enabledWhen" gate on expressions such as
        // "story.points_left >= 1 && story.str < 18".
        if (w->bind.empty() && el.contains("bind") && el["bind"].is_string()) w->bind = el["bind"].get<std::string>();
        if (w->visibleWhen.empty()) w->visibleWhen = el.value("visibleWhen", "");
        if (el.contains("enabledWhen") && el["enabledWhen"].is_string()) w->enabledWhen = el["enabledWhen"].get<std::string>();
    }
    return w;
}

// Theme spec: a string names a preset (resources/ui/themes/<name>.json), an
// object applies inline. Colors are [r,g,b] or [r,g,b,a] floats 0-1; dimension
// keys are numbers. Unknown keys warn (typos should not fail silently); missing
// keys keep their current value, so a theme may override just two colors.
static void applyThemeJson(UITheme& t, const nlohmann::json& j) {
    auto col = [&](const char* key, glm::vec4& out) {
        if (!j.contains(key)) return true;
        const auto& v = j[key];
        if (!v.is_array() || v.size() < 3) return false;
        out = {v[0].get<float>(), v[1].get<float>(), v[2].get<float>(),
               v.size() >= 4 ? v[3].get<float>() : 1.0f};
        return true;
    };
    auto num = [&](const char* key, float& out) {
        if (!j.contains(key)) return true;
        if (!j[key].is_number()) return false;
        out = j[key].get<float>();
        return true;
    };
    static const char* known[] = {
        "panelBg","panelBorder","textColor","titleColor","disabledColor",
        "buttonBg","buttonHover","buttonActive","buttonText",
        "sliderTrack","sliderFill","sliderKnob","checkboxBg","checkboxCheck",
        "dropdownBg","dropdownItem",
        "textScale","titleScale","padding","itemSpacing","buttonHeight",
        "sliderHeight","borderWidth","name","description"};
    for (auto it = j.begin(); it != j.end(); ++it) {
        bool ok = false;
        for (const char* k : known) if (it.key() == k) { ok = true; break; }
        if (!ok) LOG_WARN("Menu", "Theme: unknown key '{}' ignored", it.key());
    }
    bool ok = true;
    ok &= col("panelBg", t.panelBg);           ok &= col("panelBorder", t.panelBorder);
    ok &= col("textColor", t.textColor);       ok &= col("titleColor", t.titleColor);
    ok &= col("disabledColor", t.disabledColor);
    ok &= col("buttonBg", t.buttonBg);         ok &= col("buttonHover", t.buttonHover);
    ok &= col("buttonActive", t.buttonActive); ok &= col("buttonText", t.buttonText);
    ok &= col("sliderTrack", t.sliderTrack);   ok &= col("sliderFill", t.sliderFill);
    ok &= col("sliderKnob", t.sliderKnob);
    ok &= col("checkboxBg", t.checkboxBg);     ok &= col("checkboxCheck", t.checkboxCheck);
    ok &= col("dropdownBg", t.dropdownBg);     ok &= col("dropdownItem", t.dropdownItem);
    ok &= num("textScale", t.textScale);       ok &= num("titleScale", t.titleScale);
    ok &= num("padding", t.padding);           ok &= num("itemSpacing", t.itemSpacing);
    ok &= num("buttonHeight", t.buttonHeight); ok &= num("sliderHeight", t.sliderHeight);
    ok &= num("borderWidth", t.borderWidth);
    if (!ok) LOG_WARN("Menu", "Theme: one or more malformed values were skipped");
}

void applyTheme(UISystem& ui, const nlohmann::json& spec) {
    if (spec.is_string()) {
        const std::string name = spec.get<std::string>();
        const std::string path = "resources/ui/themes/" + name + ".json";
        std::ifstream f(path);
        if (!f.is_open()) {
            LOG_ERROR("Menu", "Theme preset '{}' not found at {} — keeping current theme",
                      name, path);
            return;
        }
        try {
            nlohmann::json j; f >> j;
            applyThemeJson(ui.getTheme(), j);
            LOG_INFO("Menu", "Applied theme preset '{}'", name);
        } catch (const std::exception& e) {
            LOG_ERROR("Menu", "Theme preset '{}' failed to parse: {}", name, e.what());
        }
    } else if (spec.is_object()) {
        applyThemeJson(ui.getTheme(), spec);
        LOG_INFO("Menu", "Applied inline theme");
    } else if (!spec.is_null()) {
        LOG_WARN("Menu", "\"theme\" must be a preset name or an object — ignored");
    }
}

static std::set<std::string>& hudScreenIds() {
    static std::set<std::string> s;
    return s;
}
bool isHudScreen(const std::string& name) {
    return name.rfind("hud_", 0) == 0 || hudScreenIds().count(name) > 0;
}

void loadHudInto(UISystem& ui, const nlohmann::json* gameHud) {
    nlohmann::json hudDef;
    if (gameHud && !gameHud->is_null()) {
        hudDef = *gameHud;
        LOG_INFO("HUD", "Using game-defined HUD");
    } else {
        const std::string path = "resources/ui/default_hud.json";
        std::ifstream df(path);
        if (df.is_open()) {
            try { df >> hudDef; LOG_INFO("HUD", "Loaded engine default HUD ({})", path); }
            catch (const std::exception& e) { LOG_ERROR("HUD", "Failed to parse default HUD: {}", e.what()); }
        } else {
            LOG_WARN("HUD", "Default HUD not found at {} — no HUD loaded", path);
        }
    }
    if (hudDef.is_null()) return;

    auto buildPanel = [&](const nlohmann::json& panelDef) {
        if (!panelDef.is_object()) {   // "hud": ["my_panel"] - a name, not a panel
            LOG_ERROR("HUD", "HUD panel skipped: each \"hud\" entry must be a panel object with an \"id\", got {}",
                      panelDef.dump().substr(0, 80));
            return;
        }
        try {
            auto panel = MenuDefinition::buildFromJson(panelDef);
            if (!panel) { LOG_ERROR("HUD", "Failed to build a HUD panel"); return; }
            std::string id = panelDef.value("id", "hud");
            ui.addScreen(id, std::move(panel));
            ui.showScreen(id);
            hudScreenIds().insert(id);
            LOG_INFO("HUD", "HUD panel '{}' loaded", id);
        } catch (const std::exception& e) {
            LOG_ERROR("HUD", "Error parsing HUD panel: {}", e.what());
        }
    };
    bool hasVideo = false;
    auto build = [&](const nlohmann::json& p) {
        if (p.is_object() && p.value("id", "") == "hud_video") {
            hasVideo = true;
            // A game's own movie screen is modal too unless it says otherwise: set_hud_visible false must not hide
            // the movie, and the movie covers what is under it (applyModalOverlays).
            if (!p.contains("modal")) {
                nlohmann::json q = p;
                q["modal"] = true;
                buildPanel(q);
                return;
            }
        }
        buildPanel(p);
    };
    if (hudDef.is_array()) { for (const auto& p : hudDef) build(p); }
    else if (hudDef.is_object()) { build(hudDef); }
    // The full-screen video surface comes with EVERY HUD (a game HUD replaces the default one wholesale), unless the
    // game restyles it by defining its own "hud_video" (play_video, core/VideoPlayback.h).
    if (!hasVideo) {
        std::ifstream vf("resources/ui/video_overlay.json");
        nlohmann::json video;
        if (vf.is_open()) {
            try { vf >> video; } catch (const std::exception& e) { LOG_ERROR("HUD", "video_overlay.json: {}", e.what()); }
        }
        if (video.is_array()) for (const auto& p : video) buildPanel(p);
    }
}

static MenuActions& lastMenuActions() {   // what loadMenuInto was given: addMenuElement wires new buttons with it
    static MenuActions a;
    return a;
}

void loadMenuInto(UISystem& ui, const nlohmann::json& layout, const MenuActions& actions) {
    unloadMenuFrom(ui);
    lastMenuActions() = actions;
    if (!layout.is_object() || !layout.contains("panels") || !layout["panels"].is_object()) {
        LOG_ERROR("Menu", "menu layout has no \"panels\" object: nothing to show (see samples/game_definitions/"
                  "menu_demo.json)");
        return;
    }

    if (layout.contains("theme")) applyTheme(ui, layout["theme"]);

    const float W = static_cast<float>(ui.width());
    const float H = static_cast<float>(ui.height());
    const float sx = W / 1280.0f, sy = H / 720.0f;  // virtual canvas -> window
    std::string bgType = layout.value("background_type", "solid");
    glm::vec4 bgColor = parseColorArr(layout.contains("background_color") ? layout["background_color"] : nlohmann::json(),
                                      {0.05f, 0.05f, 0.10f, 1.0f});
    std::string bgImage = layout.value("background_image", "");
    std::string startPanel = layout.value("start_panel", "main");

    const auto& panels = layout["panels"];
    std::vector<std::string> keys;
    for (auto it = panels.begin(); it != panels.end(); ++it) {
        keys.push_back(it.key());
        const auto& pdef = it.value();

        auto root = std::make_unique<UIPanel>();
        root->anchor = Anchor::TopLeft;
        root->offset = {0, 0};
        root->size = {W, H};
        root->showBackground = false;
        root->freeLayout = true;
        // A panel's "font" (or the layout's) is used by every element on it.
        if (pdef.contains("font") && pdef["font"].is_string()) root->fontName = pdef["font"].get<std::string>();
        readTextEffect(*root, pdef);

        // Fullscreen background (solid color, or image when provided).
        auto bg = std::make_unique<UIImage>();
        bg->position = {0, 0};
        bg->size = {W, H};
        if (bgType == "image" && !bgImage.empty()) { bg->imagePath = bgImage; bg->tintColor = {1, 1, 1, 1}; }
        else { bg->tintColor = bgColor; }  // no path -> drawn as a solid rect
        // A named panel's own "color" fills its canvas (over the layout background; feedback EndarSpire2 2026-12-26).
        const glm::vec4 panelFill = parseElemColor(pdef, "color");
        if (panelFill.a > 0.0f) { bg->imagePath.clear(); bg->tintColor = panelFill; }
        root->addChild(std::move(bg));

        if (pdef.contains("children") && pdef["children"].is_array()) {
            for (const auto& el : pdef["children"]) {
                if (auto w = buildMenuElement(el, sx, sy, actions, ui, startPanel, "menu:")) root->addChild(std::move(w));
            }
        }
        ui.addScreen("menu:" + it.key(), std::move(root));
    }

    // Hide the game HUD while a menu is shown; show only the start panel.
    hideOthersFor(ui, "menu:");
    for (const auto& k : keys) ui.hideScreen("menu:" + k);
    namespaceStartPanels()["menu:"] = startPanel;
    ui.showScreen("menu:" + startPanel);
}

// Remove all screens in a "<prefix>" namespace (e.g. "pause:", "victory:").
static void removeScreensWithPrefix(UISystem& ui, const std::string& prefix) {
    for (const auto& [name, vis] : ui.getScreenList())
        if (name.rfind(prefix, 0) == 0) ui.removeScreen(name);
}

// Shared builder behind the pause overlay + the Intro/Victory/Credits game
// screens (docs/HudSystem.md §11a). Loads resources/ui/<file> into UISystem
// screens named "<nsPrefix><panelKey>" and shows the start panel. `defaultBg` is
// the scrim/background used when the JSON omits "background_color" (pause wants a
// translucent scrim over the frozen world; full screens want an opaque cover).
static void loadOverlayFromFile(UISystem& ui, const std::string& nsPrefix,
                                const std::string& file, const MenuActions& actions,
                                glm::vec4 defaultBg) {
    removeScreensWithPrefix(ui, nsPrefix);  // idempotent — never stack overlays

    // The open project's resources/ui/<file> first: a game restyles any engine screen (party selection, narrative,
    // credits...) by shipping a file of the same name (feedback EndarSpire2 2026-12-30).
    std::string path = "resources/ui/" + file;
    {
        const std::string proj = Core::AssetManager::instance().projectResourcesDir();
        std::error_code ec;
        if (!proj.empty() && std::filesystem::is_regular_file(std::filesystem::path(proj) / "ui" / file, ec))
            path = (std::filesystem::path(proj) / "ui" / file).string();
    }
    std::ifstream f(path);
    if (!f.is_open()) {
        LOG_WARN("UI", "Overlay not found at {} — '{}' screen not shown", path, nsPrefix);
        return;
    }
    nlohmann::json layout;
    try { f >> layout; }
    catch (const std::exception& e) {
        LOG_ERROR("UI", "Failed to parse {}: {}", path, e.what());
        return;
    }
    if (!layout.is_object() || !layout.contains("panels") || !layout["panels"].is_object()) return;

    if (layout.contains("theme")) applyTheme(ui, layout["theme"]);

    const float W = static_cast<float>(ui.width());
    const float H = static_cast<float>(ui.height());
    const float sx = W / 1280.0f, sy = H / 720.0f;  // virtual canvas -> window
    glm::vec4 bgColor = parseColorArr(
        layout.contains("background_color") ? layout["background_color"] : nlohmann::json(),
        defaultBg);
    std::string startPanel = layout.value("start_panel", "main");

    const auto& panels = layout["panels"];
    for (auto it = panels.begin(); it != panels.end(); ++it) {
        const auto& pdef = it.value();
        auto root = std::make_unique<UIPanel>();
        root->anchor = Anchor::TopLeft;
        root->offset = {0, 0};
        root->size = {W, H};
        root->showBackground = false;
        root->freeLayout = true;
        root->overlayScreen = true;
        // A panel's "font" (or the layout's) is used by every element on it.
        if (pdef.contains("font") && pdef["font"].is_string()) root->fontName = pdef["font"].get<std::string>();
        readTextEffect(*root, pdef);

        auto bg = std::make_unique<UIImage>();
        bg->position = {0, 0};
        bg->size = {W, H};
        bg->tintColor = bgColor;  // no image path -> solid (alpha-blended) fill
        root->addChild(std::move(bg));

        if (pdef.contains("children") && pdef["children"].is_array()) {
            for (const auto& el : pdef["children"]) {
                // "showIfToken": an element built only when its token resolves non-empty (a list screen's unused rows).
                if (el.contains("showIfToken") && el["showIfToken"].is_string()
                    && resolveTokens(el["showIfToken"].get<std::string>(), actions).empty()) continue;
                if (auto w = buildMenuElement(el, sx, sy, actions, ui, startPanel, nsPrefix))
                    root->addChild(std::move(w));
            }
        }
        ui.addScreen(nsPrefix + it.key(), std::move(root));
    }

    // Show only the start panel (other panels stay hidden until navigated to).
    for (const auto& [name, vis] : ui.getScreenList())
        if (name.rfind(nsPrefix, 0) == 0) ui.hideScreen(name);
    namespaceStartPanels()[nsPrefix] = startPanel;
    ui.showScreen(nsPrefix + startPanel);
}

// The screens the pause overlay hid, restored exactly on unload. Restoring EVERY screen also showed screens that were
// hidden for their own reasons - a menu scene loaded from the pause menu ("Main Menu") came back with every submenu
// panel visible instead of its start_panel (EndarSpire2 2026-12-31).
static std::set<std::string>& pauseHiddenScreens() {
    static std::set<std::string> s;
    return s;
}

void unloadPauseMenuFrom(UISystem& ui) {
    removeScreensWithPrefix(ui, "pause:");
    // Restore the screens hidden while paused (HUD ones re-gate on their per-frame visibleWhen); anything created
    // or hidden since keeps its own state.
    // A menu scene loaded meanwhile (pause -> Main Menu) keeps the HUD hidden, as loadMenuInto left it.
    bool menuUp = false;
    for (const auto& [name, vis] : ui.getScreenList())
        if (name.rfind("menu:", 0) == 0) { menuUp = true; break; }
    for (const auto& name : pauseHiddenScreens()) {
        if (!ui.getScreen(name)) continue;
        if (menuUp && name.find(':') == std::string::npos) continue;
        ui.showScreen(name);
    }
    pauseHiddenScreens().clear();
}

void loadPauseMenuInto(UISystem& ui, const MenuActions& actions) {
    // Translucent scrim over the frozen world.
    loadOverlayFromFile(ui, "pause:", "pause_menu.json", actions, {0.03f, 0.03f, 0.06f, 0.88f});
    // Suppress the gameplay HUD while paused — the scrim is translucent, so HUD
    // panels (health/hotbar/objectives/countdown/…) would otherwise show through
    // (feedback #11). Hide everything that isn't part of the pause overlay;
    // unloadPauseMenuFrom restores them.
    for (const auto& [name, vis] : ui.getScreenList())
        if (name.rfind("pause:", 0) != 0 && vis) {
            pauseHiddenScreens().insert(name);
            ui.hideScreen(name);
        }
}

// ---- the live menu's elements (the menu element tools) ----
namespace {
struct FoundWidget {
    UIWidget* widget = nullptr;
    UIPanel* parent = nullptr;
    std::string screen;
};
bool findIn(UIPanel* panel, const std::string& id, FoundWidget& out) {
    for (auto& c : panel->children) {
        if (!c) continue;
        if (c->id == id) {
            out.widget = c.get();
            out.parent = panel;
            return true;
        }
        if (c->type() == WidgetType::Panel && findIn(static_cast<UIPanel*>(c.get()), id, out)) return true;
    }
    return false;
}
FoundWidget findMenuWidget(UISystem& ui, const std::string& id) {
    FoundWidget f;
    if (id.empty()) return f;
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.rfind("menu:", 0) != 0) continue;
        UIPanel* root = ui.getScreen(name);
        if (root && findIn(root, id, f)) {
            f.screen = name;
            return f;
        }
    }
    return f;
}
const char* widgetTypeName(WidgetType t) {
    switch (t) {
        case WidgetType::Panel: return "panel";
        case WidgetType::Label: return "label";
        case WidgetType::Button: return "button";
        case WidgetType::Image: return "image";
        default: return "other";
    }
}
}  // namespace

bool menuLoaded(UISystem& ui) {
    for (const auto& [name, vis] : ui.getScreenList())
        if (name.rfind("menu:", 0) == 0) return true;
    return false;
}

nlohmann::json menuElementInfo(UISystem& ui, const std::string& id) {
    const FoundWidget f = findMenuWidget(ui, id);
    if (!f.widget) return nullptr;
    nlohmann::json j = {{"id", id}, {"type", widgetTypeName(f.widget->type())},
                        {"panel", f.screen.substr(5)}, {"visible", f.widget->visible}};
    if (auto* l = dynamic_cast<UILabel*>(f.widget)) {
        j["text"] = l->text;
        j["color"] = {l->customColor.r, l->customColor.g, l->customColor.b, l->customColor.a};
    } else if (auto* b = dynamic_cast<UIButton*>(f.widget)) {
        j["text"] = b->text;
        j["color"] = {b->customBg.r, b->customBg.g, b->customBg.b, b->customBg.a};               // background
        j["color_hover"] = {b->customBgHover.r, b->customBgHover.g, b->customBgHover.b, b->customBgHover.a};
        j["text_color"] = {b->customColor.r, b->customColor.g, b->customColor.b, b->customColor.a};
    } else if (auto* im = dynamic_cast<UIImage*>(f.widget)) {
        j["color"] = {im->tintColor.r, im->tintColor.g, im->tintColor.b, im->tintColor.a};
    } else if (auto* pn = dynamic_cast<UIPanel*>(f.widget)) {
        j["color"] = {pn->customBg.r, pn->customBg.g, pn->customBg.b, pn->customBg.a};
    }
    return j;
}

std::string setMenuElement(UISystem& ui, const std::string& id, const nlohmann::json& params) {
    if (!menuLoaded(ui)) return "no menu is loaded";
    const FoundWidget f = findMenuWidget(ui, id);
    if (!f.widget) return "no menu element '" + id + "'";
    if (params.contains("visible")) {
        if (!params["visible"].is_boolean()) return "visible must be true or false";
        f.widget->visible = params["visible"].get<bool>();
    }
    if (params.contains("text")) {
        if (!params["text"].is_string()) return "text must be a string";
        if (auto* l = dynamic_cast<UILabel*>(f.widget)) l->text = params["text"].get<std::string>();
        else if (auto* b = dynamic_cast<UIButton*>(f.widget)) b->text = params["text"].get<std::string>();
        else return "element '" + id + "' has no text (it is a " + widgetTypeName(f.widget->type()) + ")";
    }
    // Same schema as authoring: a button's / panel's "color" is its BACKGROUND, "color_hover" a button's hover
    // background, "text_color" a button's or label's text; a label's "color" is its text, an image's its tint.
    auto readCol = [](const nlohmann::json& c, glm::vec4& out) {
        if (!c.is_array() || c.size() < 4) return false;
        for (int i = 0; i < 4; ++i) if (!c[i].is_number()) return false;
        out = glm::vec4(c[0].get<float>(), c[1].get<float>(), c[2].get<float>(), c[3].get<float>());
        return true;
    };
    const std::string kind = widgetTypeName(f.widget->type());
    for (const char* key : {"color", "color_hover", "text_color"}) {
        if (!params.contains(key)) continue;
        glm::vec4 col;
        if (!readCol(params[key], col)) return std::string(key) + " must be [r, g, b, a]";
        const std::string k = key;
        auto* l = dynamic_cast<UILabel*>(f.widget);
        auto* b = dynamic_cast<UIButton*>(f.widget);
        auto* im = dynamic_cast<UIImage*>(f.widget);
        auto* pn = dynamic_cast<UIPanel*>(f.widget);
        if (k == "color") {
            if (b) b->customBg = col; else if (pn) pn->customBg = col; else if (l) l->customColor = col;
            else if (im) im->tintColor = col;
            else return "element '" + id + "' has no colour (it is a " + kind + ")";
        } else if (k == "color_hover") {
            if (b) b->customBgHover = col; else return "color_hover applies to buttons only ('" + id + "' is a " + kind + ")";
        } else {
            if (b) b->customColor = col; else if (l) l->customColor = col;
            else return "text_color applies to buttons and labels ('" + id + "' is a " + kind + ")";
        }
    }
    return "";
}

std::string addMenuElement(UISystem& ui, const std::string& panelId, const nlohmann::json& element) {
    if (!menuLoaded(ui)) return "no menu is loaded";
    if (!element.is_object() || element.empty()) return "element definition required";
    std::string screen = panelId.empty() ? std::string() : "menu:" + panelId;
    if (screen.empty())
        for (const auto& [name, vis] : ui.getScreenList())
            if (vis && name.rfind("menu:", 0) == 0) { screen = name; break; }
    UIPanel* root = screen.empty() ? nullptr : ui.getScreen(screen);
    if (!root) return "no menu panel '" + panelId + "'";
    const std::string id = element.value("id", std::string());
    if (!id.empty() && findMenuWidget(ui, id).widget) return "a menu element '" + id + "' already exists";
    const auto it = namespaceStartPanels().find("menu:");
    const std::string start = it != namespaceStartPanels().end() ? it->second : std::string("main");
    const float sx = static_cast<float>(ui.width()) / 1280.0f, sy = static_cast<float>(ui.height()) / 720.0f;
    auto w = buildMenuElement(element, sx, sy, lastMenuActions(), ui, start, "menu:");
    if (!w) return "element type not supported: " + element.value("type", std::string("(none)"));
    root->addChild(std::move(w));
    return "";
}

std::string removeMenuElement(UISystem& ui, const std::string& id) {
    if (!menuLoaded(ui)) return "no menu is loaded";
    const FoundWidget f = findMenuWidget(ui, id);
    if (!f.widget) return "no menu element '" + id + "'";
    auto& kids = f.parent->children;
    kids.erase(std::remove_if(kids.begin(), kids.end(), [&](const std::unique_ptr<UIWidget>& c) { return c.get() == f.widget; }),
               kids.end());
    return "";
}

std::vector<std::string> shownScreensWithPrefix(UISystem& ui, const std::string& prefix) {
    std::vector<std::string> out;
    for (const auto& [name, vis] : ui.getScreenList())
        if (vis && name.rfind(prefix, 0) == 0) out.push_back(name);
    return out;
}

void restoreShownScreens(UISystem& ui, const std::string& prefix, const std::vector<std::string>& shown) {
    if (shown.empty()) return;
    bool anyExists = false;
    for (const auto& [name, vis] : ui.getScreenList())
        if (std::find(shown.begin(), shown.end(), name) != shown.end()) anyExists = true;
    if (!anyExists) return;   // the rebuilt menu has none of them: keep its start panel
    for (const auto& [name, vis] : ui.getScreenList()) {
        if (name.rfind(prefix, 0) != 0) continue;
        if (std::find(shown.begin(), shown.end(), name) != shown.end()) ui.showScreen(name); else ui.hideScreen(name);
    }
}

std::string openMenuSubmenu(UISystem& ui, const std::string& panelId) {
    if (!menuLoaded(ui)) return "no menu is loaded";
    if (!ui.getScreen("menu:" + panelId)) return "no menu panel '" + panelId + "'";
    showOnlyInNamespace(ui, "menu:", "menu:" + panelId);
    return "";
}

bool closeMenuSubmenu(UISystem& ui) { return backOutOfSubmenu(ui, "menu"); }

bool backOutOfSubmenu(UISystem& ui, const std::string& name) {
    const std::string nsPrefix = name + ":";
    const auto it = namespaceStartPanels().find(nsPrefix);
    const std::string start = nsPrefix + (it != namespaceStartPanels().end() ? it->second : std::string("main"));
    bool subVisible = false;
    for (const auto& [sn, vis] : ui.getScreenList())
        if (vis && sn.rfind(nsPrefix, 0) == 0 && sn != start) { subVisible = true; break; }
    if (!subVisible) return false;
    showOnlyInNamespace(ui, nsPrefix, start);
    return true;
}

void unloadGameScreenFrom(UISystem& ui, const std::string& name) {
    removeScreensWithPrefix(ui, name + ":");
    // Restore the screens this data screen hid (their per-frame visibleWhen re-gates HUD ones); a screen created
    // meanwhile, or hidden for its own reason (a menu's other panels), keeps its state. Mirrors unloadPauseMenuFrom.
    restoreHiddenBy(ui, name + ":");
}

void loadGameScreenInto(UISystem& ui, const std::string& name, const MenuActions& actions, const std::string& file) {
    // Full-screen cover (intro / victory / credits replace the view; the character
    // sheet is a translucent scrim over the frozen world). The file's own
    // background_color wins over this default when it sets one.
    loadOverlayFromFile(ui, name + ":", file.empty() ? name + "_screen.json" : file, actions, {0.05f, 0.05f, 0.10f, 1.0f});
    // Suppress the gameplay HUD underneath, as the pause overlay does: the character
    // sheet's title sat on the compass strip and its columns over the objectives
    // panel (probe L4 2026-09-16). unloadGameScreenFrom restores them.
    hideOthersFor(ui, name + ":");
}

void setupAIDialogue(UISystem& ui, HudDataContext& hud, DialogueSystem* dialogue) {
    if (!dialogue) return;

    // Visibility: only during an AI (free-text) conversation, not standard trees.
    hud.setFloat("dialogue.aiActive", [dialogue]() {
        return (dialogue->isActive() && dialogue->isAIConversation()) ? 1.0f : 0.0f;
    });
    hud.setText("dialogue.aiSpeaker", [dialogue]() -> std::string {
        const std::string& sp = dialogue->getCurrentSpeaker();
        return sp.empty() ? std::string("Conversation") : ("Talking to " + sp + "   [AI]");
    });
    // History scrollback: the most recent messages + the live typing / "thinking"
    // state, joined with newlines (the ai_history label word-wraps).
    hud.setText("dialogue.aiHistory", [dialogue]() -> std::string {
        std::string s;
        const auto& hist = dialogue->getConversationHistory();
        const size_t maxMsgs = 8;
        const size_t start = hist.size() > maxMsgs ? hist.size() - maxMsgs : 0;
        for (size_t i = start; i < hist.size(); ++i) {
            const auto& m = hist[i];
            s += (m.speaker == "Player" ? std::string("You") : m.speaker) + ": " + m.text + "\n";
        }
        switch (dialogue->getState()) {
            case DialogueState::Typing:
                s += dialogue->getCurrentSpeaker() + ": " + dialogue->getRevealedText();
                break;
            case DialogueState::AIWaitingForResponse:
                s += dialogue->getCurrentSpeaker() + " is thinking...";
                break;
            default: break;
        }
        return s;
    });

    // Wire the input field's submit: copy into the DialogueSystem's input buffer,
    // submit, and clear. (The buffer + submitPlayerMessage are unchanged from the
    // ImGui path; only the editing widget moved to the UISystem.)
    if (auto* panel = ui.getScreen("hud_ai_dialogue")) {
        if (auto* w = panel->findChild("ai_input")) {
            if (w->type() == WidgetType::TextInput) {
                auto* ti = static_cast<UITextInput*>(w);
                ti->onSubmit = [dialogue, ti](const std::string& txt) {
                    if (txt.empty()) return;
                    char* buf = dialogue->getInputBuffer();
                    std::strncpy(buf, txt.c_str(), DialogueSystem::INPUT_BUFFER_SIZE - 1);
                    buf[DialogueSystem::INPUT_BUFFER_SIZE - 1] = '\0';
                    dialogue->submitPlayerMessage();
                    ti->text.clear();
                };
            }
        }
    }
}

} // namespace UI
} // namespace Phyxel
