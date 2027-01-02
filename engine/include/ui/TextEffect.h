#pragma once
// Text outline / drop shadow for UI text (EndarSpire2 2027-01-02: white bitmap dialogue over a bright wall).
// A widget's style applies to its own text and, for a panel, to every element under it (like "font").
// JSON on any label / button / panel / HUD module:
//   "textOutline": {"color": [0, 0, 0, 1], "width": 1}      (px at the UI's layout scale)
//   "textShadow":  {"color": [0, 0, 0, 0.8], "offset": [1, 1]}
// Drawn by BitmapFont::drawText itself, so bound, wrapped and typewriter text get it too; the effect's alpha
// is multiplied by the text's own alpha (a fading line fades its outline with it).
#include <glm/glm.hpp>

namespace Phyxel {
namespace UI {

struct TextEffect {
    glm::vec4 outlineColor{0.0f};
    float outlineWidth = 0.0f;
    glm::vec4 shadowColor{0.0f};
    glm::vec2 shadowOffset{0.0f};
    bool hasOutline() const { return outlineWidth > 0.0f && outlineColor.a > 0.0f; }
    bool hasShadow() const { return shadowColor.a > 0.0f && (shadowOffset.x != 0.0f || shadowOffset.y != 0.0f); }
    bool active() const { return hasOutline() || hasShadow(); }
};

/// The effect text is drawn with right now (the innermost widget that set one).
const TextEffect& currentTextEffect();

/// Sets `effect` for the current scope when it is active; otherwise the inherited effect stays.
class ScopedTextEffect {
public:
    explicit ScopedTextEffect(const TextEffect& effect);
    ~ScopedTextEffect();
    ScopedTextEffect(const ScopedTextEffect&) = delete;
    ScopedTextEffect& operator=(const ScopedTextEffect&) = delete;
private:
    TextEffect previous_;
    bool set_ = false;
};

}  // namespace UI
}  // namespace Phyxel
