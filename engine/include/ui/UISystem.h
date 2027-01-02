#pragma once

#include "ui/UIRenderer.h"
#include "ui/BitmapFont.h"
#include "ui/UIWidget.h"

#include <string>
#include <unordered_map>
#include <memory>
#include <functional>
#include <vector>
#include <algorithm>
#include <utility>
#include <chrono>

#include <nlohmann/json.hpp>

namespace Phyxel {
    namespace Vulkan { class VulkanDevice; }
    namespace Input { class InputManager; }
namespace UI {

/**
 * @brief High-level UI system that owns the renderer, font, and screen stack.
 *
 * Orchestrates rendering and input for custom (non-ImGui) game menus.
 * Typical usage:
 *   1. Create UISystem with VulkanDevice + screen dimensions
 *   2. initialize() with the post-process render pass
 *   3. addScreen() to register menu panels
 *   4. showScreen() / hideScreen() to control visibility
 *   5. Each frame: handleInput() then render(cmd)
 */
class UISystem {
public:
    UISystem(Vulkan::VulkanDevice* device, uint32_t width, uint32_t height);
    ~UISystem();

    /// Create Vulkan resources and font atlas. Call after VulkanDevice is ready.
    bool initialize(VkRenderPass renderPass);

    /// Release all Vulkan resources.
    void cleanup();

    /// Recreate after swapchain resize (changes the LOGICAL canvas - the HUD is re-laid out).
    void resize(uint32_t width, uint32_t height);

    /// G-132 (window resize left the UI where it was): the HUD keeps its authored logical
    /// canvas (the size it was created with) and is PLACED into the window - scaled to fit,
    /// centred, letterboxed. Widgets, panels and the data-driven screens keep their layout;
    /// only the placement changes. Call whenever the window size changes.
    void setWindowSize(uint32_t winW, uint32_t winH);
    struct Placement { float x = 0.0f, y = 0.0f, scale = 1.0f; };
    static Placement placementFor(uint32_t winW, uint32_t winH, uint32_t logicalW, uint32_t logicalH) {
        Placement p;
        if (winW == 0 || winH == 0 || logicalW == 0 || logicalH == 0) return p;
        const float sx = static_cast<float>(winW) / static_cast<float>(logicalW);
        const float sy = static_cast<float>(winH) / static_cast<float>(logicalH);
        p.scale = std::min(sx, sy);
        p.x = (static_cast<float>(winW) - logicalW * p.scale) * 0.5f;
        p.y = (static_cast<float>(winH) - logicalH * p.scale) * 0.5f;
        return p;
    }
    const Placement& placement() const { return placement_; }
    /// Where the rendered surface is SHOWN, when that is not the whole window: the editor draws the game view into
    /// its Viewport panel (x, y, w, h in window px) while the UI is laid out for the full `surfaceW` x `surfaceH`
    /// image. The real mouse is then remapped panel -> surface before hit testing (feedback 2026-12-16: container
    /// buttons never received a real click in the editor; API-injected clicks, already in surface px, worked).
    /// w or h <= 0 turns the remap off (the standalone: the surface IS the window).
    void setInputViewport(float x, float y, float w, float h, float surfaceW, float surfaceH) {
        inputViewport_ = {x, y, w, h};
        inputSurface_ = {surfaceW, surfaceH};
    }
    /// The real mouse position (window px) -> surface px, through the input viewport when one is set.
    glm::vec2 mouseToSurface(glm::vec2 windowPx) const {
        if (inputViewport_.z <= 0.0f || inputViewport_.w <= 0.0f) return windowPx;
        return {(windowPx.x - inputViewport_.x) / inputViewport_.z * inputSurface_.x,
                (windowPx.y - inputViewport_.y) / inputViewport_.w * inputSurface_.y};
    }

    /// Window pixels -> logical canvas pixels (input and world-anchored labels arrive in window px).
    glm::vec2 toLogical(glm::vec2 windowPx) const {
        return (windowPx - glm::vec2(placement_.x, placement_.y)) / std::max(1e-6f, placement_.scale);
    }
    glm::vec2 toWindow(glm::vec2 logical) const {
        return logical * placement_.scale + glm::vec2(placement_.x, placement_.y);
    }

    /// Every widget drawn in the most recent UI frame on a visible screen (GET /api/ui/widgets). Rect in the same
    /// pixel space POST /api/ui/click {x, y} takes.
    struct DrawnWidget {
        std::string screen, id, type, text;
        int index = 0;   ///< nth drawn widget with this id on this screen (repeater rows share one id)
        bool interactive = false, enabled = true, hovered = false;
        float x = 0, y = 0, w = 0, h = 0;
        bool hasValue = false;   ///< slider value / checkbox 0|1 / dropdown index (settings readback)
        float value = 0.0f;
        std::string selected;    ///< dropdown: the selected option's text
        std::string setting;     ///< the "setting" key a settings widget is bound to
        std::string fillDirection;   ///< progress bar: right|left|up|down
    };
    std::vector<DrawnWidget> drawnWidgets();
    /// Click the centre of the drawn widget with this id: the `index`-th drawn one (repeater rows share an id;
    /// `screen` narrows it).
    struct WidgetClick {
        bool found = false, enabled = true, consumed = false;
        std::string screen;
        float x = 0, y = 0;
    };
    WidgetClick clickWidget(const std::string& id, const std::string& screen = "", int index = 0);
    /// Set a drawn slider / checkbox / dropdown's value as a player would (its onChange runs). False + why if the
    /// widget is missing, disabled or not a value widget. (Deterministic settings tests, feedback 2026-12-27.)
    bool setWidgetValue(const std::string& id, float value, std::string& why, const std::string& screen = "");
    /// Type into a text input as a player would: replaces its text (clipped to maxLength) and fires onChange.
    bool setWidgetText(const std::string& id, const std::string& text, std::string& why, const std::string& screen = "");
    void forEachDrawnWidget(const std::function<void(const std::string&, UIWidget&)>& fn);

    // ── Screen management ───────────────────────────────────────

    /// Register a screen panel by name. The UISystem takes ownership.
    void addScreen(const std::string& name, std::unique_ptr<UIPanel> panel);

    /// Remove a screen by name.
    void removeScreen(const std::string& name);

    /// Show/hide a screen. Only visible screens are rendered and receive input.
    void showScreen(const std::string& name);
    void hideScreen(const std::string& name);
    void toggleScreen(const std::string& name);
    bool isScreenVisible(const std::string& name) const;

    /// Hide all screens.
    void hideAllScreens();

    /// Get a screen panel by name (for dynamic modification).
    UIPanel* getScreen(const std::string& name);

    /// Returns true if any screen is currently visible.
    bool hasVisibleScreens() const;
    /// Layout LINT over the screens visible right now (ui/UILayoutLint.h): every child a
    /// panel would cut off and every pair of visible panels that overlap. JSON array of
    /// {kind, panel, other, amount, message}; empty = clean. The shipped shell writes
    /// these to the playtest defects file whenever the visible set changes.
    nlohmann::json lintLayout();
    /// Names of the screens visible right now (sorted) - a cheap signature of the HUD state.
    std::vector<std::string> visibleScreenNames() const;

    /// Get all screen names and their visibility (for API/debug listing).
    std::vector<std::pair<std::string, bool>> getScreenList() const;

    // ── Input routing ───────────────────────────────────────────

    /// Process mouse/keyboard input. Call once per frame before render.
    /// Returns true if UI consumed the input (game should ignore it).
    bool handleInput(Input::InputManager* input);

    /// Inject a synthetic left-click at a screen position (UI space = the offscreen
    /// resolution, i.e. window size). Routes through the same per-screen hit-testing
    /// as handleInput and fires the hit widget's handlers. Returns true if a widget
    /// consumed it. For agent/test-driven UI interaction without a real mouse.
    bool injectClick(glm::vec2 pos);

    /// Route mouse-wheel input to the scrollable panel under `pos` (topmost
    /// visible screen wins; nested scrollables win over parents). Returns
    /// true when consumed. delta > 0 = wheel up.
    bool handleScroll(glm::vec2 pos, float delta);

    /// Move the pointer to a screen position WITHOUT clicking, and return the tooltip
    /// that is showing there ("" = none). This is the hover path a harness has, since an
    /// automated run has no physical mouse (Ravenmere G-148/G-149).
    std::string injectHover(glm::vec2 pos);
    /// Per-frame hover from the REAL cursor (window px), for hosts that do not run handleInput while playing.
    /// Same rule as handleInput: an injected pointer (injectHover / test API ui_hover) holds until the real mouse
    /// moves. Calling injectHover with the real cursor every frame overwrote a test hover on the next frame, so a
    /// packaged game's `ui_hover {id}` landed on the widget but its `hovered` readback stayed false (2027-01-01).
    std::string hoverRealPointer(glm::vec2 windowPos);

    /// The tooltip under the pointer as of the last input pass ("" = none). Set by
    /// handleInput/injectHover, drawn by render().
    const std::string& hoverTooltip() const { return hoverTooltip_; }

    // ── DRAG AND DROP (Ravenmere G-150) ─────────────────────────
    /// True while a drag is in flight (a press on a draggable widget that has moved past
    /// the threshold). The pointer draws a ghost of what it is carrying.
    bool dragActive() const { return dragActive_; }
    /// What the pointer is carrying ("" when not dragging).
    const std::string& dragPayload() const { return dragPayload_; }

    /// Drive a whole press-move-release drag from a harness, which has no physical mouse.
    /// Both points are window px, as injectClick takes. Returns what actually happened so
    /// a caller can ASSERT it rather than read a screenshot.
    struct DragResult {
        bool        picked  = false;   ///< something draggable was under `from`
        bool        dropped = false;   ///< a drop target was under `to`
        std::string payload;           ///< what was carried
    };
    DragResult injectDrag(glm::vec2 from, glm::vec2 to);

    // ── Key capture (keybinding rebind) ──────────────────────────
    // One-shot "press a key" capture for the settings rebind buttons. After
    // beginKeyCapture, handleInput consumes ALL input until the user presses a
    // key: that key (and held modifiers) is delivered to `onCaptured` and capture
    // ends. ESCAPE cancels (onCaptured not called; onCancelled is, if set). The
    // capture arms only once all keys are released, so the click/Enter that
    // started it isn't mistaken for the new binding.

    /// Begin one-shot key capture. `onCaptured(glfwKey, mods)` fires on the next
    /// key press; ESC cancels and fires `onCancelled` (if provided).
    void beginKeyCapture(std::function<void(int key, int mods)> onCaptured,
                         std::function<void()> onCancelled = {});

    /// True while waiting for a key (the rebind UI shows "Press a key…").
    bool isCapturingKey() const { return keyCaptureActive_; }

    /// Abort capture without binding (does not fire either callback).
    void cancelKeyCapture();

    /// G-179: how many captures have ENDED (bound or cancelled) so far. A host that also
    /// reads ESC as "back" compares this frame to frame: if it moved, the ESC that just
    /// arrived belonged to the capture (it cancelled a rebind) and must not also leave the
    /// settings screen.
    uint32_t keyCaptureEndCount() const { return keyCaptureEndCount_; }

    // ── Rendering ───────────────────────────────────────────────

    /// Render all visible screens. Call inside the post-process render pass
    /// (after drawQuad, before endPostProcessRenderPass).
    void render(VkCommandBuffer cmd);

    // ── Accessors ───────────────────────────────────────────────

    UIRenderer* getRenderer() { return &renderer_; }
    const BitmapFont* getFont() const { return &font_; }
    uint32_t width() const { return screenWidth_; }
    uint32_t height() const { return screenHeight_; }
    UITheme& getTheme() { return theme_; }
    const UITheme& getTheme() const { return theme_; }

    // ── World-anchored overlay (speech bubbles, interaction prompts) ──
    // These replace the ImGui renderSpeechBubbles/renderInteractionPrompt
    // (docs/HudSystem.md §11a). The host projects a world position to screen
    // pixels (worldToScreen) and queues a label each frame (addWorldLabel); the
    // labels draw in render() AFTER the retained screens — centered horizontally
    // and sitting ABOVE the point — then clear. No input (purely decorative).

    /// Project a world position to screen pixels. Returns false if behind the
    /// camera. Matches the engine's Vulkan projection (Y already flipped).
    static bool worldToScreen(const glm::vec3& worldPos, const glm::mat4& view,
                              const glm::mat4& proj, float screenW, float screenH,
                              glm::vec2& outScreen);

    /// G-182: while a modal overlay is up, world-anchored labels and nameplates are dropped
    /// (they would draw on top of the overlay). Set per frame by applyModalOverlays().
    void setWorldLabelsSuppressed(bool on) { worldLabelsSuppressed_ = on; }
    /// set_hud_visible (EndarSpire2 2026-12-27): while hidden, every NON-modal HUD screen (the un-namespaced ones:
    /// health, compass, objectives, hotbar...) and world labels are hidden each frame, except the screens in `keep`
    /// (default: captions). Modal windows (dialogue, tutorial / narrative cards, death) still show. Showing it again
    /// is exact: each screen's own visibleWhen decides again on the next frame - nothing is saved or restored.
    void setHudHidden(bool hidden, std::vector<std::string> keep) { hudHidden_ = hidden; hudKeep_ = std::move(keep); }
    bool hudHidden() const { return hudHidden_; }
    const std::vector<std::string>& hudKeep() const { return hudKeep_; }
    bool worldLabelsSuppressed() const { return worldLabelsSuppressed_; }
    /// Drop the labels/nameplates already queued this frame (a modal came up after they were queued).
    void dropQueuedWorldLabels() { worldLabels_.clear(); nameplates_.clear(); worldMarkers_.clear(); }

    /// Queue a world-anchored text label for THIS frame (cleared after render()).
    /// `bgAlpha` <= 0 draws text only (no backing box).
    void addWorldLabel(glm::vec2 screenPos, const std::string& text,
                       glm::vec4 textColor, float bgAlpha);

    /// Queue a combat NAMEPLATE above a character for THIS frame: name, a
    /// health bar, an optional subtitle (targeting readout), and a selection
    /// bracket. Without these you cannot tell who is who, who is hurt, or who
    /// you are about to hit — the tactical view shows figures, not identities.
    ///   hpFrac   0..1; the bar turns amber then red as it falls
    ///   selected draws the bracket + a brighter plate (the current target)
    ///   hostile  tints the name (enemy red / ally green)
    struct Nameplate {
        glm::vec2   screenPos;      ///< anchor: the character's head, in pixels
        std::string name;
        std::string subtitle;       ///< e.g. "AC 13 · 65% to hit" (may be empty)
        float       hpFrac  = 1.0f;
        bool        selected = false;
        bool        hostile  = true;
        float       scale    = 1.0f; ///< shrink distant plates
    };
    void addNameplate(const Nameplate& plate);
    /// A small filled square at a WINDOW-pixel position (a dot of the target ring, G-105).
    void addWorldMarker(glm::vec2 windowPx, float sizePx, glm::vec4 color);
    struct WorldMarker { glm::vec2 pos; float size; glm::vec4 color; };

private:
    UIRenderer renderer_;
    BitmapFont font_;
    UITheme theme_;

    struct ScreenEntry {
        std::unique_ptr<UIPanel> panel;
        bool visible = false;
        // Stamped on the hidden→visible transition; drives appear animations
        // (UITheme::screenElapsed). Re-showing an already-visible screen does
        // NOT restart its animations.
        std::chrono::steady_clock::time_point shownAt{};
    };
    std::unordered_map<std::string, ScreenEntry> screens_;

    // A widget callback may close, replace or remove the very screen it belongs to (EndarSpire2 2027-01-02: an
    // equip click's item_equipped trigger opened Party Selection, which unloaded the equipment screen inside its
    // own button's onClick, and the editor exited). While input is being dispatched, removal hides the screen and
    // a replaced panel is kept alive here; both are finished when the outermost dispatch returns.
    int dispatchDepth_ = 0;
    std::vector<std::unique_ptr<UIPanel>> graveyard_;
    std::vector<std::string> pendingErase_;
    struct DispatchGuard {
        UISystem& ui;
        explicit DispatchGuard(UISystem& u) : ui(u) { ++ui.dispatchDepth_; }
        ~DispatchGuard() { if (--ui.dispatchDepth_ == 0) ui.finishDeferredRemovals(); }
    };
    void finishDeferredRemovals();

    // Snapshot of the currently-visible screens, taken before click dispatch so a
    // screen revealed by an onClick handler can't receive that same click (menu
    // Back soft-lock — see handleInput / injectClick).
    std::vector<ScreenEntry*> visibleScreenSnapshot();

    uint32_t screenWidth_;
    uint32_t screenHeight_;
    Placement placement_;   // logical canvas -> window (setWindowSize)
    glm::vec4 inputViewport_{0.0f};   // setInputViewport: x, y, w, h (window px); w/h <= 0 = off
    glm::vec2 inputSurface_{0.0f};
    bool initialized_ = false;

    // Input state
    glm::vec2 lastMousePos_{0.0f, 0.0f};   // logical canvas px, where the tooltip anchors
    // POST /api/ui/hover holds its pointer until the REAL mouse moves (EndarSpire2 2026-12-31: the next frame put
    // the live pointer back, so a separately queued screenshot never showed the hover state).
    bool injectedPointerActive_ = false;
    glm::vec2 injectedPointer_{0.0f, 0.0f};
    glm::vec2 realPointerAtInject_{0.0f, 0.0f};
    glm::vec2 lastRealPointer_{0.0f, 0.0f};
    std::string hoverTooltip_;             // G-148: text under the pointer this frame
    // G-150 drag state. The source's drop handler is held BY VALUE, not as a widget
    // pointer: a repeater rebuilds its rows whenever the row count changes, so a pointer
    // captured at press time can dangle before release.
    bool        dragPending_ = false;      // pressed on something draggable, not yet moved
    bool        dragActive_  = false;      // moved past the threshold: really dragging
    glm::vec2   dragPressPos_{0.0f, 0.0f}; // where the press landed (the withheld click)
    std::string dragPayload_;
    std::string dragIconPath_;
    int         dragIconTex_ = -1;
    std::function<void(const std::string&, bool)> dragSourceDrop_;
    void resetDrag();
    bool wasMousePressed_ = false;
    bool prevBackspace_ = false;  // edge-tracking for the focused text field
    bool prevEnter_ = false;

    // One-shot key capture (rebind). keyCaptureArmed_ gates capture until all keys
    // are released once, so the key that confirmed the rebind button isn't grabbed.
    bool keyCaptureActive_ = false;
    bool keyCaptureArmed_ = false;
    uint32_t keyCaptureEndCount_ = 0;
    std::function<void(int, int)> keyCaptureCb_;
    std::function<void()> keyCaptureCancelCb_;

    // Per-frame world-anchored overlay labels (addWorldLabel), drawn + cleared in render().
    std::vector<WorldMarker> worldMarkers_;
    struct WorldLabel {
        glm::vec2 screenPos;
        std::string text;
        glm::vec4 textColor;
        float bgAlpha;
    };
    std::vector<WorldLabel> worldLabels_;
    bool worldLabelsSuppressed_ = false;   // G-182
    bool hudHidden_ = false;               // set_hud_visible false
    std::vector<std::string> hudKeep_;
    std::vector<Nameplate>  nameplates_;   // per-frame, drawn + cleared in render()
};

} // namespace UI
} // namespace Phyxel
