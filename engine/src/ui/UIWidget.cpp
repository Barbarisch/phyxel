#include "ui/UIWidget.h"
#include "ui/UIRenderer.h"
#include "ui/BitmapFont.h"
#include "core/Localization.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <cmath>

namespace Phyxel {
namespace UI {

// ════════════════════════════════════════════════════════════════
// Anchor resolution
// ════════════════════════════════════════════════════════════════

glm::vec2 resolveAnchor(Anchor anchor, glm::vec2 parentPos, glm::vec2 parentSize,
                         glm::vec2 size, glm::vec2 offset) {
    glm::vec2 pos;
    switch (anchor) {
        case Anchor::TopLeft:      pos = parentPos; break;
        case Anchor::TopCenter:    pos = {parentPos.x + (parentSize.x - size.x) * 0.5f, parentPos.y}; break;
        case Anchor::TopRight:     pos = {parentPos.x + parentSize.x - size.x, parentPos.y}; break;
        case Anchor::CenterLeft:   pos = {parentPos.x, parentPos.y + (parentSize.y - size.y) * 0.5f}; break;
        case Anchor::Center:       pos = parentPos + (parentSize - size) * 0.5f; break;
        case Anchor::CenterRight:  pos = {parentPos.x + parentSize.x - size.x, parentPos.y + (parentSize.y - size.y) * 0.5f}; break;
        case Anchor::BottomLeft:   pos = {parentPos.x, parentPos.y + parentSize.y - size.y}; break;
        case Anchor::BottomCenter: pos = {parentPos.x + (parentSize.x - size.x) * 0.5f, parentPos.y + parentSize.y - size.y}; break;
        case Anchor::BottomRight:  pos = parentPos + parentSize - size; break;
    }
    return pos + offset;
}

static bool hitTest(glm::vec2 mouse, glm::vec2 pos, glm::vec2 sz) {
    return mouse.x >= pos.x && mouse.x < pos.x + sz.x &&
           mouse.y >= pos.y && mouse.y < pos.y + sz.y;
}

// Default hover: a plain box test, so any widget can be a tooltip target (G-148). The
// types that want more (buttons lighten, sliders track a drag) override this.
void UIWidget::handleHover(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& /*theme*/) {
    hovered = visible && hitTest(mousePos, widgetPos, size);
}

// Compute Y offset where children start inside a panel (matches render layout)
static float panelContentStartY(const std::string& title, const BitmapFont* font, const UITheme& theme) {
    float y = theme.padding;
    if (!title.empty() && font) {
        y += font->lineHeight(theme.titleScale) + theme.itemSpacing * 2;
    }
    return y;
}

// ════════════════════════════════════════════════════════════════
// UIWidget — appear animation
// ════════════════════════════════════════════════════════════════

bool UIWidget::computeAppear(float elapsed, float& alphaOut, glm::vec2& offsetOut) const {
    if (appearAnim == AppearAnim::None) return false;
    const float dur = appearDuration > 0.0f ? appearDuration : 0.0001f;
    float t = (elapsed - appearDelay) / dur;
    if (t >= 1.0f) return false;                                  // settled — no push needed
    t = std::max(0.0f, t);
    const float e = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);  // ease-out cubic (GameMenuRenderer)
    alphaOut = e;
    const float rem = (1.0f - e) * 80.0f;                         // slide distance, matches old renderer
    switch (appearAnim) {
        case AppearAnim::SlideInLeft:  offsetOut = {-rem, 0.0f}; break;
        case AppearAnim::SlideInRight: offsetOut = { rem, 0.0f}; break;
        case AppearAnim::SlideInUp:    offsetOut = {0.0f, -rem}; break;  // enters from above
        default:                       offsetOut = {0.0f, 0.0f}; break;  // fade_in
    }
    return true;
}

// ════════════════════════════════════════════════════════════════
// UIPanel
// ════════════════════════════════════════════════════════════════

void UIPanel::addChild(std::unique_ptr<UIWidget> widget) {
    children.push_back(std::move(widget));
}

UIWidget* UIPanel::findChild(const std::string& childId) {
    for (auto& child : children) {
        if (child->id == childId) return child.get();
        if (child->type() == WidgetType::Panel) {
            auto* found = static_cast<UIPanel*>(child.get())->findChild(childId);
            if (found) return found;
        }
    }
    return nullptr;
}

// A child with its own "font" draws with it (and passes it down); otherwise the inherited one.
static const BitmapFont* fontFor(const UIWidget* w, UIRenderer* renderer, const BitmapFont* inherited) {
    if (w && !w->fontName.empty())
        if (const BitmapFont* f = BitmapFont::named(w->fontName, renderer)) return f;
    return inherited;
}

void UIPanel::render(UIRenderer* renderer, const BitmapFont* font,
                     const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;
    ScopedTextEffect panelFx(textEffect);   // a top-level module's own style (children set theirs at the call sites)
    if (!fontName.empty())
        if (const BitmapFont* f = BitmapFont::named(fontName, renderer)) font = f;

    if (showBackground) {
        renderer->drawRect(pos, size, theme.panelBorder);
        float bw = theme.borderWidth;
        renderer->drawRect(pos + glm::vec2(bw), size - glm::vec2(bw * 2), customBg.a > 0.0f ? customBg : theme.panelBg);
    }

    // Contain the children: content can never draw outside the panel's box
    // (long labels, overflowing rows). Nested panels intersect their clips.
    // Panels sized 0 (auto/fullscreen overlays) don't clip; "clip": false in
    // JSON opts a panel out for intentional overhang.
    const bool doClip = clipChildren && size.x > 0.0f && size.y > 0.0f;
    if (doClip) renderer->pushClip(pos, size);

    // Scrolling: clamp against last frame's measured content, shift children.
    if (scrollable) {
        const float maxScroll = std::max(0.0f, contentHeight - size.y);
        scrollOffset = std::clamp(scrollOffset, 0.0f, maxScroll);
    }
    const glm::vec2 scrollVec = scrollable ? glm::vec2(0.0f, scrollOffset) : glm::vec2(0.0f);

    if (freeLayout) {
        float maxExtent = 0.0f;
        for (auto& child : children) {
            if (!child->visible) continue;
            float animAlpha; glm::vec2 animOff;
            const bool animating = child->computeAppear(theme.screenElapsed, animAlpha, animOff);
            if (animating) renderer->pushAnim(animAlpha, animOff);
            child->noteDrawn(pos + child->position - scrollVec);
            ScopedTextEffect fx(child->textEffect);
            child->render(renderer, fontFor(child.get(), renderer, font), theme, pos + child->position - scrollVec);
            if (animating) renderer->popAnim();
            maxExtent = std::max(maxExtent, child->position.y + child->size.y);
        }
        contentHeight = maxExtent;
        cachedFont_ = font;
        drawScrollbar(renderer, theme, pos);
        if (doClip) renderer->popClip();
        return;
    }

    float yOffset = theme.padding;

    if (!title.empty()) {
        float tw = font->measureText(title, theme.titleScale);
        float tx = pos.x + (size.x - tw) * 0.5f;
        font->drawText(renderer, title, {tx, pos.y + yOffset}, theme.titleColor, theme.titleScale);
        yOffset += font->lineHeight(theme.titleScale) + theme.itemSpacing * 2;
    }

    for (auto& child : children) {
        if (!child->visible) continue;
        float cx = pos.x + theme.padding;
        float cy = pos.y + yOffset - scrollVec.y;
        float animAlpha; glm::vec2 animOff;
        const bool animating = child->computeAppear(theme.screenElapsed, animAlpha, animOff);
        if (animating) renderer->pushAnim(animAlpha, animOff);
        child->noteDrawn({cx, cy});
        ScopedTextEffect fx(child->textEffect);
        child->render(renderer, fontFor(child.get(), renderer, font), theme, {cx, cy});
        if (animating) renderer->popAnim();
        yOffset += child->size.y + theme.itemSpacing;
    }
    contentHeight = yOffset;

    cachedFont_ = font;
    drawScrollbar(renderer, theme, pos);
    if (doClip) renderer->popClip();
}

// Slim right-edge scrollbar, drawn only when scrollable content overflows.
void UIPanel::drawScrollbar(UIRenderer* renderer, const UITheme& theme, glm::vec2 pos) {
    if (!scrollable || contentHeight <= size.y || size.y <= 8.0f) return;
    const float trackX = pos.x + size.x - 6.0f;
    const float trackY = pos.y + 2.0f;
    const float trackH = size.y - 4.0f;
    // Fixed translucent colors, not theme greys — the bar must read against the
    // panel it sits on regardless of the theme's panel color.
    renderer->drawRect({trackX, trackY}, {4.0f, trackH}, {0.0f, 0.0f, 0.0f, 0.35f});
    const float frac   = size.y / contentHeight;
    const float thumbH = std::max(12.0f, trackH * frac);
    const float maxScroll = contentHeight - size.y;
    const float t = maxScroll > 0.0f ? scrollOffset / maxScroll : 0.0f;
    renderer->drawRect({trackX, trackY + (trackH - thumbH) * t}, {4.0f, thumbH},
                       {1.0f, 1.0f, 1.0f, 0.55f});
}

bool UIPanel::handleScroll(glm::vec2 mousePos, glm::vec2 widgetPos, float delta, const UITheme& theme) {
    if (!visible || !enabled) return false;
    if (!hitTest(mousePos, widgetPos, size)) return false;

    const glm::vec2 scrollVec = scrollable ? glm::vec2(0.0f, scrollOffset) : glm::vec2(0.0f);

    // Nested scrollables win over their parents.
    if (freeLayout) {
        for (auto& child : children) {
            if (!child->visible) continue;
            if (auto* p = dynamic_cast<UIPanel*>(child.get()))
                if (p->handleScroll(mousePos, widgetPos + child->position - scrollVec, delta, theme))
                    return true;
        }
    } else {
        float yOffset = panelContentStartY(title, cachedFont_, theme);
        for (auto& child : children) {
            if (!child->visible) continue;
            if (auto* p = dynamic_cast<UIPanel*>(child.get()))
                if (p->handleScroll(mousePos, {widgetPos.x + theme.padding,
                                               widgetPos.y + yOffset - scrollVec.y}, delta, theme))
                    return true;
            yOffset += child->size.y + theme.itemSpacing;
        }
    }

    if (!scrollable || contentHeight <= size.y) return false;
    const float step = 48.0f;                 // px per wheel notch
    scrollOffset = std::clamp(scrollOffset - delta * step,
                              0.0f, contentHeight - size.y);
    return true;
}

bool UIPanel::handleClick(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    if (!visible || !enabled) return false;
    if (!hitTest(mousePos, widgetPos, size)) return false;

    // Hit-testing mirrors the render offset for scrollable panels — a button
    // scrolled 100px up must be clicked where it DRAWS, not where it started.
    const glm::vec2 scrollVec = scrollable ? glm::vec2(0.0f, scrollOffset) : glm::vec2(0.0f);

    if (freeLayout) {
        for (auto& child : children) {
            if (!child->visible) continue;
            if (child->handleClick(mousePos, widgetPos + child->position - scrollVec, theme)) return true;
        }
        return true;
    }

    float yOffset = panelContentStartY(title, cachedFont_, theme);

    for (auto& child : children) {
        if (!child->visible) continue;
        float cx = widgetPos.x + theme.padding;
        float cy = widgetPos.y + yOffset - scrollVec.y;
        if (child->handleClick(mousePos, {cx, cy}, theme)) return true;
        yOffset += child->size.y + theme.itemSpacing;
    }
    return true;
}

bool UIPanel::handleDrag(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    if (!visible || !enabled) return false;

    const glm::vec2 scrollVec = scrollable ? glm::vec2(0.0f, scrollOffset) : glm::vec2(0.0f);

    if (freeLayout) {
        for (auto& child : children) {
            if (!child->visible) continue;
            if (child->handleDrag(mousePos, widgetPos + child->position - scrollVec, theme)) return true;
        }
        return false;
    }

    float yOffset = panelContentStartY(title, cachedFont_, theme);

    for (auto& child : children) {
        if (!child->visible) continue;
        float cx = widgetPos.x + theme.padding;
        float cy = widgetPos.y + yOffset - scrollVec.y;
        if (child->handleDrag(mousePos, {cx, cy}, theme)) return true;
        yOffset += child->size.y + theme.itemSpacing;
    }
    return false;
}

void UIPanel::handleHover(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    if (!visible) return;
    // The panel itself is a hover target too (G-148), so a tooltip may sit on a container
    // and act as the fallback when the pointer is over the box but not over a child.
    hovered = hitTest(mousePos, widgetPos, size);

    const glm::vec2 scrollVec = scrollable ? glm::vec2(0.0f, scrollOffset) : glm::vec2(0.0f);

    if (freeLayout) {
        for (auto& child : children) {
            if (!child->visible) continue;
            child->handleHover(mousePos, widgetPos + child->position - scrollVec, theme);
        }
        return;
    }

    float yOffset = panelContentStartY(title, cachedFont_, theme);

    for (auto& child : children) {
        if (!child->visible) continue;
        float cx = widgetPos.x + theme.padding;
        float cy = widgetPos.y + yOffset - scrollVec.y;
        child->handleHover(mousePos, {cx, cy}, theme);
        yOffset += child->size.y + theme.itemSpacing;
    }
}

// ════════════════════════════════════════════════════════════════
// UILabel
// ════════════════════════════════════════════════════════════════

// Greedy word-wrap to a max pixel width (honors existing '\n'). Long words that
// exceed the width are left on their own line (overflow) rather than split.
static std::string wrapText(const BitmapFont* font, const std::string& raw,
                            float scale, float maxWidth) {
    // Resolve "@key" catalog strings BEFORE wrapping: the wrapper must break the translated words.
    const std::string text = Core::loc(raw);
    std::string out, line, word;
    auto flushWord = [&]() {
        if (word.empty()) return;
        std::string trial = line.empty() ? word : line + " " + word;
        if (!line.empty() && font->measureText(trial, scale) > maxWidth) {
            out += line; out += '\n'; line = word;
        } else {
            line = trial;
        }
        word.clear();
    };
    for (char c : text) {
        if (c == '\n') { flushWord(); out += line; out += '\n'; line.clear(); }
        else if (c == ' ') { flushWord(); }
        else word += c;
    }
    flushWord();
    out += line;
    return out;
}

std::string UILabel::wrapLines(const BitmapFont* font, const std::string& text, float scale, float maxWidth) {
    return wrapText(font, text, scale, maxWidth);
}

float UILabel::measureTextWidth(const BitmapFont* font, const UITheme& theme) const {
    if (!font) return size.x;
    if (text.empty()) return 0.0f;
    const float scale = drawScale(theme);
    // Exactly what render() does: the text wraps only when wrapWidth > 0 (an authored size
    // becomes the wrapWidth at load); otherwise it is ONE line, however long. Measuring a
    // wrap that the renderer never performs hid every overflowing single-line label.
    const std::string wrapped = wrapWidth > 0.0f ? tailLines(wrapText(font, text, scale, wrapWidth), maxLines) : text;
    float widest = 0.0f;
    size_t pos = 0;
    while (pos <= wrapped.size()) {
        const size_t nl = wrapped.find('\n', pos);
        const std::string line = wrapped.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        widest = std::max(widest, font->measureText(line, scale));
        if (nl == std::string::npos) break;
        pos = nl + 1;
    }
    return widest;
}

// Keep the last `maxLines` lines of a wrapped text (a transcript shows its tail); 0 = all.
std::string UILabel::tailLines(const std::string& wrapped, int maxLines) {
    if (maxLines <= 0) return wrapped;
    int lines = 1;
    for (char c : wrapped) if (c == '\n') ++lines;
    if (lines <= maxLines) return wrapped;
    // Walk back over maxLines newlines from the end; the tail starts after the last one found
    // (keeping N lines means skipping the N-th newline from the end - an off-by-one here kept
    // N+lines-2N lines and let the AI transcript measure 1184 px against a 6-line cap).
    size_t pos = wrapped.size();
    for (int i = 0; i < maxLines; ++i) pos = wrapped.rfind('\n', pos - 1);
    return wrapped.substr(pos + 1);
}

// ---- Layout pass: measure before render (auto-sized panels) ------------------------------
float UILabel::measureHeight(const BitmapFont* font, const UITheme& theme, float availWidth) const {
    const float scale = customScale > 0.0f ? customScale : (isTitle ? theme.titleScale : theme.textScale);
    const float width = wrapWidth > 0.0f ? wrapWidth : availWidth;
    if (!font) return size.y;
    if (width <= 0.0f || text.empty()) return font->lineHeight(scale);
    const std::string wrapped = tailLines(wrapText(font, text, scale, width), maxLines);
    int lines = 1;
    for (char c : wrapped) if (c == '\n') ++lines;
    return font->lineHeight(scale) * static_cast<float>(lines);
}

float UIRepeater::measureHeight(const BitmapFont* font, const UITheme& theme, float availWidth) const {
    if (generated.empty() || horizontal) return size.y;
    float h = 0.0f;
    int n = 0;
    for (const auto& child : generated) {
        if (!child->visible) continue;
        h += child->measureHeight(font, theme, availWidth) + itemSpacing;
        ++n;
    }
    return n > 0 ? h - itemSpacing : 0.0f;
}

float UIPanel::measureContentHeight(const BitmapFont* font, const UITheme& theme) const {
    const float inner = size.x - theme.padding * 2.0f;
    if (freeLayout) {
        float maxExtent = 0.0f;
        for (const auto& child : children) {
            if (!child->visible) continue;
            maxExtent = std::max(maxExtent, child->position.y + child->measureHeight(font, theme, inner));
        }
        return maxExtent + theme.padding;
    }
    float h = theme.padding;
    if (!title.empty() && font) h += font->lineHeight(theme.titleScale) + theme.itemSpacing * 2.0f;
    int n = 0;
    for (const auto& child : children) {
        if (!child->visible) continue;
        h += child->measureHeight(font, theme, inner) + theme.itemSpacing;
        ++n;
    }
    if (n > 0) h -= theme.itemSpacing;
    return h + theme.padding;
}

float UIPanel::measureHeight(const BitmapFont* font, const UITheme& theme, float availWidth) const {
    (void)availWidth;
    if (!autoHeight) return size.y;
    const float h = measureContentHeight(font, theme);
    return (maxSize.y > 0.0f) ? std::min(h, maxSize.y) : h;
}

float UIPanel::measureContentWidth(const BitmapFont* font, const UITheme& theme) const {
    float w = 0.0f;
    for (const auto& child : children) {
        if (!child->visible) continue;
        const float cw = child->measureWidth(font, theme)
                       + (freeLayout ? child->position.x : 0.0f);
        w = std::max(w, cw);
    }
    return w + theme.padding * 2.0f;
}

void UIPanel::applyAutoSize(const BitmapFont* font, const UITheme& theme) {
    // Nested auto panels first (their heights feed this panel's content height) - INCLUDING a
    // repeater's generated rows: a row template with "autoSize": true was an inert flag until
    // G-184 (nothing ever resized the rows, so the journal's quest rows stayed 108 px under
    // 134 px of wrapped text). UIRepeater stacks rows by size.y, which this sets.
    for (auto& child : children) {
        if (auto* p = dynamic_cast<UIPanel*>(child.get())) p->applyAutoSize(font, theme);
        else if (auto* r = dynamic_cast<UIRepeater*>(child.get()))
            for (auto& row : r->generated)
                if (auto* rp = dynamic_cast<UIPanel*>(row.get())) rp->applyAutoSize(font, theme);
    }
    // Width BEFORE height: the inner width is what the height measurement wraps against.
    if (autoWidth) {
        const float w = measureContentWidth(font, theme);
        size.x = (maxSize.x > 0.0f) ? std::min(w, maxSize.x) : w;
    }
    if (!autoHeight) return;
    const float h = measureContentHeight(font, theme);
    if (maxSize.y > 0.0f && h > maxSize.y) { size.y = maxSize.y; scrollable = true; }
    else size.y = h;
    if (maxSize.x > 0.0f && size.x > maxSize.x) size.x = maxSize.x;
}

void UILabel::render(UIRenderer* renderer, const BitmapFont* font,
                     const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;
    float scale = customScale > 0.0f ? customScale
                                     : (isTitle ? theme.titleScale : theme.textScale);
    glm::vec4 color = enabled ? (isTitle ? theme.titleColor : theme.textColor) : theme.disabledColor;
    if (enabled && customColor.a > 0.0f) color = customColor;

    if (boxAlign && boxSize.x > 0.0f) {
        // Every line inside the authored box: horizontal per line, the block vertically.
        std::string body = wrapWidth > 0.0f ? tailLines(wrapText(font, text, scale, wrapWidth), maxLines) : text;
        std::vector<std::string> lines;
        size_t start = 0;
        for (size_t i = 0; i <= body.size(); ++i)
            if (i == body.size() || body[i] == '\n') { lines.push_back(body.substr(start, i - start)); start = i + 1; }
        const float lh = font->lineHeight(scale);
        const float blockH = lh * static_cast<float>(lines.size());
        float y = pos.y;
        if (boxV == VAlign::Middle)      y = pos.y + (boxSize.y - blockH) * 0.5f;
        else if (boxV == VAlign::Bottom) y = pos.y + (boxSize.y - blockH);
        for (const auto& ln : lines) {
            const float w = font->measureText(ln, scale);
            float x = pos.x;
            if (boxH == HAlign::Center)     x = pos.x + (boxSize.x - w) * 0.5f;
            else if (boxH == HAlign::Right) x = pos.x + (boxSize.x - w);
            font->drawText(renderer, ln, {x, y}, color, scale);
            y += lh;
        }
        size = boxSize;
        return;
    }

    std::string wrapped;
    bool multiline = false;
    if (wrapWidth > 0.0f) {
        wrapped = tailLines(wrapText(font, text, scale, wrapWidth), maxLines);
        multiline = wrapped.find('\n') != std::string::npos;
    }
    if (multiline) {
        // Multi-line: align the wrap BOX relative to position.x.
        glm::vec2 drawPos = pos;
        if (align == HAlign::Center)      drawPos.x = pos.x - wrapWidth * 0.5f;
        else if (align == HAlign::Right)  drawPos.x = pos.x - wrapWidth;
        font->drawText(renderer, wrapped, drawPos, color, scale);
        int lines = 1;
        for (char c : wrapped) if (c == '\n') ++lines;
        size.x = wrapWidth;
        size.y = font->lineHeight(scale) * static_cast<float>(lines);
    } else {
        const float textW = font->measureText(text, scale);
        glm::vec2 drawPos = pos;
        if (align == HAlign::Center)      drawPos.x = pos.x - textW * 0.5f;
        else if (align == HAlign::Right)  drawPos.x = pos.x - textW;
        font->drawText(renderer, text, drawPos, color, scale);
        size.x = textW;
        size.y = font->lineHeight(scale);
    }
}

// ════════════════════════════════════════════════════════════════
// UIButton
// ════════════════════════════════════════════════════════════════

void UIButton::render(UIRenderer* renderer, const BitmapFont* font,
                      const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;

    glm::vec4 bg = hovered ? theme.buttonHover : theme.buttonBg;
    if (customBg.a > 0.0f) {
        // Per-element background override; hover state lightens it 25% unless an
        // explicit hover color was authored.
        bg = hovered ? (customBgHover.a > 0.0f
                            ? customBgHover
                            : glm::vec4(glm::min(glm::vec3(customBg) * 1.25f, glm::vec3(1.0f)),
                                        customBg.a))
                     : customBg;
    }
    if (pressedFrames > 0) {
        --pressedFrames;
        bg = customBgPressed.a > 0.0f ? customBgPressed : glm::vec4(glm::vec3(bg) * 0.8f, bg.a);
    }
    if (!enabled) bg = theme.panelBg;

    const std::string caption = drawnCaption(font, theme);
    const bool multiline = caption.find('\n') != std::string::npos;
    float textW = multiline ? size.x - 2.0f * theme.padding : font->measureText(text, textScaleFor(theme));
    if (fitText) size.x = std::max(size.x, textW + 2.0f * theme.padding);
    if (wrapCaption) {
        if (authoredHeight <= 0.0f) authoredHeight = size.y;
        int lines = 1;
        for (char c : caption) if (c == '\n') ++lines;
        size.y = std::max(authoredHeight, font->lineHeight(textScaleFor(theme)) * static_cast<float>(lines) + 4.0f);
    }
    // Skin: the state's image (or the normal one) replaces the fill; a failed load falls back to the fill.
    int skinIdx = -2;
    {
        const int st = backgroundState();
        const int use = !skin[st].empty() ? st : (!skin[0].empty() ? 0 : -1);
        if (use >= 0) {
            if (loadedSkin[use] == -1) {
                const int idx = renderer->loadTexture(skin[use]);
                loadedSkin[use] = idx >= 0 ? idx : -2;
            }
            skinIdx = loadedSkin[use];
            if (skinIdx >= 0) {
                // A state without its own image still reads: hover lightens, pressed darkens, disabled dims.
                const float k = use == st ? 1.0f : st == 1 ? 1.2f : st == 2 ? 0.8f : st == 3 ? 0.5f : 1.0f;
                renderer->drawImageNineSlice(pos, size, skinIdx, skinSlice, {k, k, k, 1.0f});
            }
        }
    }
    if (skinIdx >= 0 || transparent) {
        // no flat fill
    } else if (drawFrame) {
        // Border then inset fill, matching UIPanel's showBackground so a framed button
        // reads as the same kind of surface (G-150).
        const float bw = std::max(1.0f, theme.borderWidth * 0.5f);
        renderer->drawRect(pos, size, theme.panelBorder);
        renderer->drawRect(pos + glm::vec2(bw), size - glm::vec2(bw * 2.0f), bg);
    } else {
        renderer->drawRect(pos, size, bg);
    }

    // ICON (G-148): a button showing a PNG draws the image instead of its label — the
    // label survives as tooltip text. Square, centred, and letterboxed into the box so a
    // non-square slot never stretches the art.
    if (!iconPath.empty()) {
        if (loadedIcon == -1) {
            const int idx = renderer->loadTexture(iconPath);
            loadedIcon = (idx >= 0) ? idx : -2;
        }
        if (loadedIcon >= 0) {
            const float side = std::max(1.0f, std::min(size.x, size.y) - 2.0f * iconPadding);
            const glm::vec2 ip{pos.x + (size.x - side) * 0.5f, pos.y + (size.y - side) * 0.5f};
            // Greyed rows dim rather than vanish, so you can still see WHAT is unavailable.
            const float b = enabled ? 1.0f : 0.45f;
            renderer->drawImage(ip, {side, side}, loadedIcon, {b, b, b, 1.0f});
            return;
        }
        // Load failed: fall through and draw the label, so a missing PNG is a visible
        // word rather than an empty square you cannot identify.
    }

    int captionLines = 1;
    for (char c : caption) if (c == '\n') ++captionLines;
    float textH = font->lineHeight(textScaleFor(theme)) * static_cast<float>(captionLines);
    const float textX = captionAlign == 0 ? pos.x + theme.padding
                      : captionAlign == 2 ? pos.x + size.x - textW - theme.padding
                                          : pos.x + (size.x - textW) * 0.5f;
    glm::vec2 textPos = {textX, pos.y + (size.y - textH) * 0.5f};
    glm::vec4 textColor = enabled ? theme.buttonText : theme.disabledColor;
    if (enabled && customColor.a > 0.0f) textColor = customColor;
    if (enabled && hovered && hoverTextColor.a > 0.0f) textColor = hoverTextColor;
    if (enabled && pressedFrames > 0 && pressedTextColor.a > 0.0f) textColor = pressedTextColor;
    if (!enabled && disabledTextColor.a > 0.0f) textColor = disabledTextColor;
    font->drawText(renderer, caption, textPos, textColor, textScaleFor(theme));
}

std::string UIButton::drawnCaption(const BitmapFont* font, const UITheme& theme) const {
    if (!wrapCaption || !font) return text;
    const float inner = size.x - 2.0f * theme.padding;
    if (inner <= 0.0f || font->measureText(text, textScaleFor(theme)) <= inner) return text;
    return UILabel::wrapLines(font, text, textScaleFor(theme), inner);
}

bool UIButton::handleClick(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& /*theme*/) {
    if (!visible || !enabled) return false;
    if (hitTest(mousePos, widgetPos, size)) {
        pressedFrames = 8;   // the pressed fill for a few frames: the click reads
        if (onClick) onClick();
        return true;
    }
    return false;
}

void UIButton::handleHover(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& /*theme*/) {
    // NOT gated on `enabled` (G-148): a greyed-out row is exactly the one you point at to
    // find out WHY it is greyed, and the tooltip reads this flag. The disabled look is
    // unaffected — render() forces the disabled background after the hover colour.
    hovered = visible && hitTest(mousePos, widgetPos, size);
    if (hovered != hoverLatched) {
        hoverLatched = hovered;
        if (hovered && onHoverEnter) onHoverEnter();
        else if (!hovered && onHoverEnd) onHoverEnd();
    }
}

// ════════════════════════════════════════════════════════════════
// UISlider
// ════════════════════════════════════════════════════════════════

int UISkinImage::get(UIRenderer* r) {
    if (path.empty() || !r) return -2;
    if (texture == -1) {
        const int idx = r->loadTexture(path);
        texture = idx >= 0 ? idx : -2;
    }
    return texture;
}

void UISlider::render(UIRenderer* renderer, const BitmapFont* font,
                      const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;
    const float ts = textScale > 0.0f ? textScale : theme.textScale;
    const glm::vec4 tc = !enabled ? theme.disabledColor : (textColor.a > 0.0f ? textColor : theme.textColor);

    float labelW = 0;
    if (!label.empty()) {
        font->drawText(renderer, label, {pos.x, pos.y + (size.y - font->lineHeight(ts)) * 0.5f}, tc, ts);
        labelW = font->measureText(label, ts) + theme.padding;
    }

    char valBuf[32];
    snprintf(valBuf, sizeof(valBuf), "%.2f", value);
    const float valW = showValue ? font->measureText(valBuf, ts) + theme.padding : 0.0f;

    const float trackX = pos.x + labelW;
    const float trackW = std::max(1.0f, size.x - labelW - valW);
    drawnTrackOffset = labelW;
    drawnTrackWidth = trackW;
    const float t = (maxVal > minVal) ? std::clamp((value - minVal) / (maxVal - minVal), 0.0f, 1.0f) : 0.0f;
    const float fillW = trackW * t;
    const float dim = enabled ? 1.0f : 0.5f;
    const float barY = pos.y + (size.y - theme.sliderHeight) * 0.5f;

    // A skinned track spans the widget's full height; the flat one keeps the theme's thin bar.
    const int trackTex = trackSkin.get(renderer);
    if (trackTex >= 0)
        renderer->drawImageNineSlice({trackX, pos.y}, {trackW, size.y}, trackTex, skinSlice, {dim, dim, dim, 1.0f});
    else if (!transparent)
        renderer->drawRect({trackX, barY}, {trackW, theme.sliderHeight}, theme.sliderTrack);
    const int fillTex = fillSkin.get(renderer);
    if (fillTex >= 0) {
        if (fillW > 0.5f)
            renderer->drawImageNineSlice({trackX, pos.y}, {fillW, size.y}, fillTex, skinSlice, {dim, dim, dim, 1.0f});
    } else if (trackTex < 0 && !transparent) {
        renderer->drawRect({trackX, barY}, {fillW, theme.sliderHeight}, theme.sliderFill);
    }
    const int thumbTex = thumbSkin.get(renderer);
    if (thumbTex >= 0) {
        const glm::vec2 th = thumbSize.x > 0.0f ? thumbSize : glm::vec2(size.y, size.y);
        renderer->drawImage({trackX + fillW - th.x * 0.5f, pos.y + (size.y - th.y) * 0.5f}, th, thumbTex,
                            {dim, dim, dim, 1.0f});
    } else if (!transparent) {
        const float knobW = thumbSize.x > 0.0f ? thumbSize.x : 8.0f;
        const float knobH = thumbSize.y > 0.0f ? thumbSize.y : theme.sliderHeight + 4;
        renderer->drawRect({trackX + fillW - knobW * 0.5f, pos.y + (size.y - knobH) * 0.5f}, {knobW, knobH},
                           theme.sliderKnob);
    }

    if (showValue)
        font->drawText(renderer, valBuf, {trackX + trackW + theme.padding, pos.y + (size.y - font->lineHeight(ts)) * 0.5f},
                       tc, ts);
}

bool UISlider::handleClick(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    if (!visible || !enabled) return false;
    if (!hitTest(mousePos, widgetPos, size)) return false;

    float labelW = label.empty() ? 0.0f : (static_cast<float>(label.size()) * BitmapFont::GLYPH_W * theme.textScale + theme.padding);
    char valBuf[32];
    snprintf(valBuf, sizeof(valBuf), "%.2f", value);
    float valW = showValue ? static_cast<float>(strlen(valBuf)) * BitmapFont::GLYPH_W * theme.textScale + theme.padding : 0.0f;

    float trackX = widgetPos.x + labelW;
    float trackW = size.x - labelW - valW;
    if (drawnTrackOffset >= 0.0f) {   // the track as drawn (custom text scale, measured font)
        trackX = widgetPos.x + drawnTrackOffset;
        trackW = drawnTrackWidth;
    }
    if (trackW > 0) {
        float newT = std::clamp((mousePos.x - trackX) / trackW, 0.0f, 1.0f);
        value = minVal + newT * (maxVal - minVal);
        if (onChange) onChange(value);
    }
    return true;
}

bool UISlider::handleDrag(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    return handleClick(mousePos, widgetPos, theme);
}

// ════════════════════════════════════════════════════════════════
// UICheckbox
// ════════════════════════════════════════════════════════════════

void UICheckbox::render(UIRenderer* renderer, const BitmapFont* font,
                        const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;
    const float ts = textScale > 0.0f ? textScale : theme.textScale;
    const glm::vec4 tc = !enabled ? theme.disabledColor : (textColor.a > 0.0f ? textColor : theme.textColor);

    const float bs = boxSize > 0.0f ? boxSize : size.y - 4;
    const float boxY = pos.y + (size.y - bs) * 0.5f;

    // Skins: disabled -> its image; checked -> checked image; else unchecked. A checked box with no checked
    // image draws the unchecked image (or the flat box) plus the engine check mark.
    UISkinImage* img = nullptr;
    bool drawMark = checked;
    if (!enabled && disabledSkin.get(renderer) >= 0) img = &disabledSkin;
    if (!img && checked && checkedSkin.get(renderer) >= 0) { img = &checkedSkin; drawMark = false; }
    if (!img && uncheckedSkin.get(renderer) >= 0) img = &uncheckedSkin;
    const float dim = (enabled || img == &disabledSkin) ? 1.0f : 0.5f;
    if (img) renderer->drawImage({pos.x, boxY}, {bs, bs}, img->texture, {dim, dim, dim, 1.0f});
    else if (!transparent) renderer->drawRect({pos.x, boxY}, {bs, bs}, theme.checkboxBg);
    if (drawMark) {
        const float inset = std::max(2.0f, bs * 0.2f);
        renderer->drawRect({pos.x + inset, boxY + inset}, {bs - inset * 2, bs - inset * 2}, theme.checkboxCheck);
    }

    if (!label.empty()) {
        float textY = pos.y + (size.y - font->lineHeight(ts)) * 0.5f;
        font->drawText(renderer, label, {pos.x + bs + theme.padding, textY}, tc, ts);
    }
}

bool UICheckbox::handleClick(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& /*theme*/) {
    if (!visible || !enabled) return false;
    if (hitTest(mousePos, widgetPos, size)) {
        checked = !checked;
        if (onChange) onChange(checked);
        return true;
    }
    return false;
}

// ════════════════════════════════════════════════════════════════
// UIDropdown
// ════════════════════════════════════════════════════════════════

void UIDropdown::render(UIRenderer* renderer, const BitmapFont* font,
                        const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;
    const float ts = textScale > 0.0f ? textScale : theme.textScale;
    const glm::vec4 tc = !enabled ? theme.disabledColor : (textColor.a > 0.0f ? textColor : theme.textColor);

    float labelW = 0;
    if (!label.empty()) {
        font->drawText(renderer, label, pos, tc, ts);
        labelW = font->measureText(label, ts) + theme.padding;
    }

    float boxX = pos.x + labelW;
    float boxW = size.x - labelW;
    if (boxSkin.get(renderer) >= 0)
        renderer->drawImageNineSlice({boxX, pos.y}, {boxW, size.y}, boxSkin.texture, skinSlice, {1, 1, 1, 1});
    else
        renderer->drawRect({boxX, pos.y}, {boxW, size.y}, theme.dropdownBg);

    if (selectedIndex >= 0 && selectedIndex < (int)options.size()) {
        float textY = pos.y + (size.y - font->lineHeight(ts)) * 0.5f;
        font->drawText(renderer, options[selectedIndex],
                       {boxX + theme.padding, textY}, tc, ts);
    }

    const char* arrow = open ? "^" : "v";
    float arrowW = font->measureText(arrow, ts);
    font->drawText(renderer, arrow,
                   {boxX + boxW - arrowW - theme.padding,
                    pos.y + (size.y - font->lineHeight(ts)) * 0.5f},
                   tc, ts);

    if (open) {
        float itemH = size.y;
        for (int i = 0; i < (int)options.size(); ++i) {
            float iy = pos.y + size.y + i * itemH;
            glm::vec4 bg = (i == selectedIndex) ? theme.sliderFill : theme.dropdownItem;
            if (listSkin.get(renderer) >= 0) {
                const float k = i == selectedIndex ? 1.25f : 1.0f;
                renderer->drawImageNineSlice({boxX, iy}, {boxW, itemH}, listSkin.texture, skinSlice, {k, k, k, 1.0f});
            } else {
                renderer->drawRect({boxX, iy}, {boxW, itemH}, bg);
            }
            float textY = iy + (itemH - font->lineHeight(ts)) * 0.5f;
            font->drawText(renderer, options[i], {boxX + theme.padding, textY},
                           tc, ts);
        }
    }
}

bool UIDropdown::handleClick(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    if (!visible || !enabled) return false;

    float labelW = label.empty() ? 0.0f : (static_cast<float>(label.size()) * BitmapFont::GLYPH_W * theme.textScale + theme.padding);
    float boxX = widgetPos.x + labelW;
    float boxW = size.x - labelW;

    if (open) {
        float itemH = size.y;
        for (int i = 0; i < (int)options.size(); ++i) {
            float iy = widgetPos.y + size.y + i * itemH;
            if (hitTest(mousePos, {boxX, iy}, {boxW, itemH})) {
                selectedIndex = i;
                open = false;
                if (onChange) onChange(selectedIndex);
                return true;
            }
        }
        open = false;
        return true;
    }

    if (hitTest(mousePos, {boxX, widgetPos.y}, {boxW, size.y})) {
        open = !open;
        return true;
    }
    return false;
}

// ════════════════════════════════════════════════════════════════
// UITextInput
// ════════════════════════════════════════════════════════════════

void UITextInput::render(UIRenderer* renderer, const BitmapFont* font,
                         const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;

    font = fontFor(this, renderer, font);
    auto pick = [](const glm::vec4& a, const glm::vec4& b) { return a.a > 0.0f ? a : b; };

    // Field background (authored / transparent / theme) + border (focus, or always when authored so).
    glm::vec4 bg = transparent ? glm::vec4(0.0f) : pick(bgColor, theme.checkboxBg);
    if (focused && focusBgColor.a > 0.0f) bg = focusBgColor;
    if (bg.a > 0.0f) renderer->drawRect(pos, size, bg);
    const float bw = borderWidth >= 0.0f ? borderWidth : theme.borderWidth;
    const bool drawBorder = bw > 0.0f && (focused || (borderWhenUnfocused && borderColor.a > 0.0f));
    if (drawBorder) {
        glm::vec4 b = focused ? pick(focusBorderColor, pick(borderColor, theme.titleColor)) : borderColor;
        renderer->drawRect(pos, {size.x, bw}, b);
        renderer->drawRect({pos.x, pos.y + size.y - bw}, {size.x, bw}, b);
        renderer->drawRect(pos, {bw, size.y}, b);
        renderer->drawRect({pos.x + size.x - bw, pos.y}, {bw, size.y}, b);
    }

    const float pad = theme.padding;
    const bool showPlaceholder = text.empty() && !focused;
    const std::string shown = showPlaceholder ? placeholder : text;
    const glm::vec4 normalText = pick(textColor, theme.textColor);
    const glm::vec4 liveText = focused ? pick(focusTextColor, normalText) : normalText;
    const glm::vec4 col = showPlaceholder ? pick(placeholderColor, theme.disabledColor) : liveText;
    const float lineH = font->lineHeight(theme.textScale);
    const float textY = pos.y + (size.y - lineH) * 0.5f;
    const float shownW = shown.empty() ? 0.0f : font->measureText(shown, theme.textScale);
    const float textX = textAlign == 1 ? pos.x + (size.x - shownW) * 0.5f
                      : textAlign == 2 ? pos.x + size.x - pad - shownW : pos.x + pad;
    if (!shown.empty())
        font->drawText(renderer, shown, {textX, textY}, col, theme.textScale);

    // Blinking caret at the end of the text while focused.
    if (focused) {
        caretTimer += 0.016f;
        if (std::fmod(caretTimer, 1.0f) < 0.5f) {
            float tw = font->measureText(text, theme.textScale);
            renderer->drawRect({textX + tw + 1.0f, textY}, {2.0f, lineH}, liveText);
        }
    }
}

bool UITextInput::handleClick(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& /*theme*/) {
    if (!visible || !enabled) return false;
    // Focus when clicked; the UISystem clears focus on other inputs. (Editing —
    // typed chars / backspace / Enter — is driven by UISystem::handleInput.)
    if (hitTest(mousePos, widgetPos, size)) {
        focused = true;
        return true;
    }
    return false;
}

// ════════════════════════════════════════════════════════════════
// UIImage
// ════════════════════════════════════════════════════════════════

void UIImage::render(UIRenderer* renderer, const BitmapFont* /*font*/,
                     const UITheme& /*theme*/, glm::vec2 pos) {
    if (!visible) return;
    if (backColor.a > 0.0f) renderer->drawRect(pos, size, backColor);
    // A provider-fed texture (video frames), or a provider-fed image PATH (portraits, set by the HUD binding);
    // bound to nothing -> background only.
    if (!bind.empty() && boundTexture < 0 && imagePath.empty()) return;
    if (!bind.empty() && boundTexture < 0) {
        if (loadedTexture == -1) {
            const int idx = renderer->loadTexture(imagePath);
            loadedTexture = idx >= 0 ? idx : -2;
        }
        if (loadedTexture < 0) return;
        glm::vec2 at = pos, sz = size;
        const glm::ivec2 px = renderer->textureSize(loadedTexture);
        if (fitContain && px.x > 0 && px.y > 0 && size.x > 0 && size.y > 0) {
            const float s = std::min(size.x / px.x, size.y / px.y);
            sz = {px.x * s, px.y * s};
            at = pos + (size - sz) * 0.5f;
        }
        renderer->drawImage(at, sz, loadedTexture, tintColor);
        return;
    }
    if (!bind.empty()) {
        glm::vec2 at = pos, sz = size;
        const glm::ivec2 px = renderer->textureSize(boundTexture);
        if (fitContain && px.x > 0 && px.y > 0 && size.x > 0 && size.y > 0) {
            const float s = std::min(size.x / px.x, size.y / px.y);
            sz = {px.x * s, px.y * s};
            at = pos + (size - sz) * 0.5f;
        }
        renderer->drawImage(at, sz, boundTexture, tintColor);
        return;
    }
    // Lazy-load the PNG into a Vulkan texture on first render (cached by the renderer).
    if (loadedTexture == -1 && !imagePath.empty()) {
        int idx = renderer->loadTexture(imagePath);
        loadedTexture = (idx >= 0) ? idx : -2;  // -2 = tried & failed, don't retry
    }
    if (loadedTexture >= 0) {
        renderer->drawImage(pos, size, loadedTexture, tintColor);
    } else {
        // No image (or load failed): tinted placeholder rect so layout stays visible.
        renderer->drawRect(pos, size, tintColor);
    }
}

// ════════════════════════════════════════════════════════════════
// UIProgressBar
// ════════════════════════════════════════════════════════════════

void UIProgressBar::render(UIRenderer* renderer, const BitmapFont* font,
                           const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;

    // Border, then inset track.
    renderer->drawRect(pos, size, borderColor);
    float bw = theme.borderWidth;
    glm::vec2 inPos  = pos + glm::vec2(bw);
    glm::vec2 inSize = size - glm::vec2(bw * 2.0f);
    renderer->drawRect(inPos, inSize, trackColor);

    // Fill proportional to value.
    float t = (maxVal > minVal) ? (value - minVal) / (maxVal - minVal) : 0.0f;
    t = std::clamp(t, 0.0f, 1.0f);
    if (t > 0.0f) {
        if (fillDirection == "up")
            renderer->drawRect({inPos.x, inPos.y + inSize.y * (1.0f - t)}, {inSize.x, inSize.y * t}, fillColor);
        else if (fillDirection == "down")
            renderer->drawRect(inPos, {inSize.x, inSize.y * t}, fillColor);
        else if (fillDirection == "left")
            renderer->drawRect({inPos.x + inSize.x * (1.0f - t), inPos.y}, {inSize.x * t, inSize.y}, fillColor);
        else
            renderer->drawRect(inPos, {inSize.x * t, inSize.y}, fillColor);
    }

    // Centered value text.
    if (showValueText && font) {
        char buf[48];
        if (!label.empty())
            snprintf(buf, sizeof(buf), "%s %d/%d", label.c_str(),
                     (int)(value + 0.5f), (int)(maxVal + 0.5f));
        else
            snprintf(buf, sizeof(buf), "%d/%d", (int)(value + 0.5f), (int)(maxVal + 0.5f));
        float tw = font->measureText(buf, theme.textScale);
        float th = font->lineHeight(theme.textScale);
        glm::vec2 tp = {pos.x + (size.x - tw) * 0.5f, pos.y + (size.y - th) * 0.5f};
        font->drawText(renderer, buf, tp, theme.textColor, theme.textScale);
    }
}

// ════════════════════════════════════════════════════════════════
// UIMinimap
// ════════════════════════════════════════════════════════════════

std::optional<glm::vec2> UIMinimap::toWidget(float x, float z) const {
    if (radius <= 0.0f || !havePlayer) return std::nullopt;
    const float u = (x - (px - radius)) / (2.0f * radius);
    const float v = ((pz + radius) - z) / (2.0f * radius);   // north (+z) up
    if (u < 0.0f || u > 1.0f || v < 0.0f || v > 1.0f) return std::nullopt;
    return glm::vec2(u * size.x, v * size.y);
}

void UIMinimap::render(UIRenderer* renderer, const BitmapFont* /*font*/, const UITheme& /*theme*/, glm::vec2 pos) {
    if (!visible || !renderer) return;
    auto load = [renderer](const std::string& path, int& tex) {
        if (path.empty()) return;
        if (tex == -1) { const int t = renderer->loadTexture(path); tex = t >= 0 ? t : -2; }
    };
    if (background.a > 0.0f) renderer->drawRect(pos, size, background);
    if (havePlayer && radius > 0.0f) {
        // The area map, cropped to the view window and clamped to the image (outside it the background shows).
        const float W = mapBounds.z - mapBounds.x, H = mapBounds.w - mapBounds.y;
        load(mapPath, mapTex);
        if (mapTex >= 0 && W > 0.0f && H > 0.0f) {
            const float x0 = px - radius, x1 = px + radius, z0 = pz - radius, z1 = pz + radius;
            const float cx0 = std::max(x0, mapBounds.x), cx1 = std::min(x1, mapBounds.z);
            const float cz0 = std::max(z0, mapBounds.y), cz1 = std::min(z1, mapBounds.w);
            if (cx1 > cx0 && cz1 > cz0) {
                const float k = 1.0f / (2.0f * radius);
                const glm::vec2 a(pos.x + (cx0 - x0) * k * size.x, pos.y + (z1 - cz1) * k * size.y);
                const glm::vec2 b(pos.x + (cx1 - x0) * k * size.x, pos.y + (z1 - cz0) * k * size.y);
                const glm::vec2 uv0((cx0 - mapBounds.x) / W, (mapBounds.w - cz1) / H);
                const glm::vec2 uv1((cx1 - mapBounds.x) / W, (mapBounds.w - cz0) / H);
                renderer->drawImageUV(a, b - a, mapTex, uv0, uv1);
            }
        }
        auto colorFor = [&](const std::string& kind) {
            if (auto it = markerColors.find(kind); it != markerColors.end()) return it->second;
            if (kind == "hostile") return glm::vec4(0.95f, 0.25f, 0.2f, 1.0f);
            if (kind == "party")   return glm::vec4(0.3f, 0.6f, 1.0f, 1.0f);
            if (kind == "exit")    return glm::vec4(0.4f, 0.85f, 1.0f, 1.0f);
            if (kind == "poi")     return glm::vec4(1.0f, 0.85f, 0.3f, 1.0f);
            return glm::vec4(0.35f, 0.9f, 0.4f, 1.0f);   // npc / friendly
        };
        const float ms = markerSize;
        for (const auto& m : markers)
            if (auto o = toWidget(m.x, m.z))
                renderer->drawRect(pos + *o - glm::vec2(ms * 0.5f), glm::vec2(ms), colorFor(m.kind));
        // The player: a square at the centre plus a heading tick (bearing 0 = north = up, 90 = east = right).
        const glm::vec2 c = pos + size * 0.5f;
        const float ps = ms + 2.0f;
        renderer->drawRect(c - glm::vec2(ps * 0.5f), glm::vec2(ps), playerColor);
        const float r = glm::radians(heading);
        const glm::vec2 dir(std::sin(r), -std::cos(r));
        for (int i = 1; i <= 3; ++i) {
            const float d = ps * 0.5f + 2.5f * i, t = std::max(1.5f, 3.5f - 0.7f * i);
            renderer->drawRect(c + dir * d - glm::vec2(t * 0.5f), glm::vec2(t), playerColor);
        }
    }
    load(framePath, frameTex);
    if (frameTex >= 0) renderer->drawImage(pos, size, frameTex);
}

// ════════════════════════════════════════════════════════════════
// UICompass
// ════════════════════════════════════════════════════════════════

float UICompass::wrapDeg(float a) {
    a = std::fmod(a + 180.0f, 360.0f);
    if (a < 0.0f) a += 360.0f;
    return a - 180.0f;
}

std::optional<float> UICompass::offsetFor(float bearing, float heading, float spanDeg, float width) {
    const float d = wrapDeg(bearing - heading);
    const float half = spanDeg * 0.5f;
    if (half <= 0.0f || std::abs(d) > half) return std::nullopt;
    return d / half * (width * 0.5f);
}

void UICompass::render(UIRenderer* renderer, const BitmapFont* font,
                       const UITheme& theme, glm::vec2 pos) {
    if (!visible || !renderer) return;
    const float cx = pos.x + size.x * 0.5f;
    renderer->drawRect(pos, size, {0.04f, 0.04f, 0.06f, 0.55f});
    // Centre needle
    renderer->drawRect({cx - 1.0f, pos.y}, {2.0f, size.y}, {1.0f, 0.85f, 0.45f, 0.95f});
    if (!font) return;
    const float cardSc = theme.textScale * 0.9f;
    const float tickSc = theme.textScale * 0.65f;
    const float textH  = font->lineHeight(cardSc);
    // Cardinal letters + 45-degree ticks
    static const char* kCard[8] = {"N", "NE", "E", "SE", "S", "SW", "W", "NW"};
    for (int i = 0; i < 8; ++i) {
        const auto off = offsetFor(static_cast<float>(i) * 45.0f, heading, spanDeg, size.x);
        if (!off) continue;
        const bool major = (i % 2 == 0);
        const float sc = major ? cardSc : tickSc;
        const float tw = font->measureText(kCard[i], sc);
        const float x = cx + *off;
        // Two rows INSIDE the strip (anything drawn outside the panel rect is clipped):
        // points of interest on the top row, the cardinal letters on the bottom row.
        renderer->drawRect({x - 0.5f, pos.y + size.y - 6.0f}, {1.0f, 6.0f}, {0.85f, 0.85f, 0.85f, 0.7f});
        font->drawText(renderer, kCard[i], {x - tw * 0.5f, pos.y + size.y - textH - 6.0f},
                       major ? glm::vec4(1.0f, 1.0f, 1.0f, 1.0f) : glm::vec4(0.8f, 0.8f, 0.8f, 0.9f), sc);
    }
    // Points of interest: a tick from the top edge with the label beside it on the top row
    const float poiSc = theme.textScale * 0.62f;
    for (const auto& p : pois) {
        const auto off = offsetFor(p.bearing, heading, spanDeg, size.x);
        if (!off) continue;
        const float x = cx + *off;
        renderer->drawRect({x - 1.5f, pos.y + 1.0f}, {3.0f, 9.0f}, {0.98f, 0.90f, 0.62f, 1.0f});
        const float tw = font->measureText(p.label, poiSc);
        const float lh = font->lineHeight(poiSc);
        float lx = x + 5.0f;                                   // label to the right of the tick...
        if (lx + tw > pos.x + size.x - 2.0f) lx = x - 5.0f - tw; // ...or to the left near the edge
        renderer->drawRect({lx - 2.0f, pos.y + 1.0f}, {tw + 4.0f, lh}, {0.04f, 0.04f, 0.06f, 0.75f});
        font->drawText(renderer, p.label, {lx, pos.y + 1.0f}, {0.98f, 0.90f, 0.62f, 1.0f}, poiSc);
    }
}

// ════════════════════════════════════════════════════════════════
// UIRepeater
// ════════════════════════════════════════════════════════════════

void UIRepeater::render(UIRenderer* renderer, const BitmapFont* font,
                        const UITheme& theme, glm::vec2 pos) {
    if (!visible) return;
    font = fontFor(this, renderer, font);
    float adv = 0.0f;
    for (auto& child : generated) {
        if (!child || !child->visible) continue;
        glm::vec2 cp = horizontal ? glm::vec2{pos.x + adv, pos.y}
                                  : glm::vec2{pos.x, pos.y + adv};
        child->noteDrawn(cp);
        ScopedTextEffect fx(child->textEffect);
        child->render(renderer, fontFor(child.get(), renderer, font), theme, cp);
        adv += (horizontal ? child->size.x : child->size.y) + itemSpacing;
    }
    if (horizontal) size.x = adv; else size.y = adv;  // report extent for parent layout
}

float UIRepeater::measureWidth(const BitmapFont* font, const UITheme& theme) const {
    if (!horizontal) return size.x;
    // Same walk render() does, so the box a parent sizes to is the box the rows occupy.
    float adv = 0.0f;
    for (const auto& child : generated) {
        if (!child || !child->visible) continue;
        adv += child->measureWidth(font, theme) + itemSpacing;
    }
    return adv > 0.0f ? adv : size.x;
}

bool UIRepeater::handleClick(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    if (!visible || !enabled) return false;
    float adv = 0.0f;
    for (auto& child : generated) {
        if (!child || !child->visible) continue;
        glm::vec2 cp = horizontal ? glm::vec2{widgetPos.x + adv, widgetPos.y}
                                  : glm::vec2{widgetPos.x, widgetPos.y + adv};
        if (child->handleClick(mousePos, cp, theme)) return true;
        adv += (horizontal ? child->size.x : child->size.y) + itemSpacing;
    }
    return false;
}

void UIRepeater::handleHover(glm::vec2 mousePos, glm::vec2 widgetPos, const UITheme& theme) {
    if (!visible) return;
    hovered = hitTest(mousePos, widgetPos, size);   // G-148: see UIPanel::handleHover
    float adv = 0.0f;
    for (auto& child : generated) {
        if (!child || !child->visible) continue;
        glm::vec2 cp = horizontal ? glm::vec2{widgetPos.x + adv, widgetPos.y}
                                  : glm::vec2{widgetPos.x, widgetPos.y + adv};
        child->handleHover(mousePos, cp, theme);
        adv += (horizontal ? child->size.x : child->size.y) + itemSpacing;
    }
}

// ════════════════════════════════════════════════════════════════
// Tooltip lookup (G-148)
// ════════════════════════════════════════════════════════════════

// Deepest-hovered-first walk, shared by the tooltip / drag / drop lookups: a hit on an
// action-bar row must beat one on the bar behind it.
// W is UIWidget or const UIWidget. unique_ptr<UIWidget>::get() is const-qualified but
// yields a NON-const pointer, so the const instantiation needs no cast of its own.
template <typename W, typename Pred>
static W* hoveredMatching(W* root, Pred pred) {
    if (!root || !root->visible) return nullptr;
    if (root->type() == WidgetType::Panel) {
        for (const auto& c : static_cast<const UIPanel*>(root)->children)
            if (W* hit = hoveredMatching<W>(c.get(), pred)) return hit;
    } else if (root->type() == WidgetType::Repeater) {
        for (const auto& c : static_cast<const UIRepeater*>(root)->generated)
            if (W* hit = hoveredMatching<W>(c.get(), pred)) return hit;
    }
    return (root->hovered && pred(root)) ? root : nullptr;
}

const UIWidget* hoveredTooltipWidget(const UIWidget* root) {
    return hoveredMatching<const UIWidget>(
        root, [](const UIWidget* w) { return !w->tooltip.empty(); });
}

UIWidget* hoveredDragSource(UIWidget* root) {
    // `enabled` is NOT required: a spell with no slots left is greyed out, and you must
    // still be able to move it to a different slot.
    return hoveredMatching<UIWidget>(
        root, [](const UIWidget* w) { return !w->dragPayload.empty(); });
}

UIWidget* hoveredDropTarget(UIWidget* root) {
    return hoveredMatching<UIWidget>(
        root, [](const UIWidget* w) { return static_cast<bool>(w->onDrop); });
}

std::string hoveredTooltip(const UIWidget* root) {
    const UIWidget* w = hoveredTooltipWidget(root);
    return w ? w->tooltip : std::string();
}

} // namespace UI
} // namespace Phyxel
