#include <gtest/gtest.h>
#include <set>
#include <map>
#include <fstream>
#include <iostream>
#include "ui/UIWidget.h"
#include "ui/UIRenderer.h"
#include "ui/MenuDefinition.h"
#include "ui/UISystem.h"
#include "core/HostActions.h"
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

using namespace Phyxel::UI;

// ════════════════════════════════════════════════════════════════
// Anchor resolution tests
// ════════════════════════════════════════════════════════════════

TEST(UIAnchorTest, TopLeft) {
    glm::vec2 pos = resolveAnchor(Anchor::TopLeft, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 0.0f);
    EXPECT_FLOAT_EQ(pos.y, 0.0f);
}

TEST(UIAnchorTest, Center) {
    glm::vec2 pos = resolveAnchor(Anchor::Center, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 300.0f);
    EXPECT_FLOAT_EQ(pos.y, 250.0f);
}

TEST(UIAnchorTest, BottomRight) {
    glm::vec2 pos = resolveAnchor(Anchor::BottomRight, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 600.0f);
    EXPECT_FLOAT_EQ(pos.y, 500.0f);
}

TEST(UIAnchorTest, CenterWithOffset) {
    glm::vec2 pos = resolveAnchor(Anchor::Center, {0, 0}, {800, 600}, {200, 100}, {10, -20});
    EXPECT_FLOAT_EQ(pos.x, 310.0f);
    EXPECT_FLOAT_EQ(pos.y, 230.0f);
}

TEST(UIAnchorTest, TopCenter) {
    glm::vec2 pos = resolveAnchor(Anchor::TopCenter, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 300.0f);
    EXPECT_FLOAT_EQ(pos.y, 0.0f);
}

TEST(UIAnchorTest, BottomCenter) {
    glm::vec2 pos = resolveAnchor(Anchor::BottomCenter, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 300.0f);
    EXPECT_FLOAT_EQ(pos.y, 500.0f);
}

TEST(UIAnchorTest, CenterLeft) {
    glm::vec2 pos = resolveAnchor(Anchor::CenterLeft, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 0.0f);
    EXPECT_FLOAT_EQ(pos.y, 250.0f);
}

TEST(UIAnchorTest, CenterRight) {
    glm::vec2 pos = resolveAnchor(Anchor::CenterRight, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 600.0f);
    EXPECT_FLOAT_EQ(pos.y, 250.0f);
}

TEST(UIAnchorTest, BottomLeft) {
    glm::vec2 pos = resolveAnchor(Anchor::BottomLeft, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 0.0f);
    EXPECT_FLOAT_EQ(pos.y, 500.0f);
}

TEST(UIAnchorTest, TopRight) {
    glm::vec2 pos = resolveAnchor(Anchor::TopRight, {0, 0}, {800, 600}, {200, 100});
    EXPECT_FLOAT_EQ(pos.x, 600.0f);
    EXPECT_FLOAT_EQ(pos.y, 0.0f);
}

TEST(UIAnchorTest, NonZeroParentPos) {
    glm::vec2 pos = resolveAnchor(Anchor::Center, {100, 50}, {400, 300}, {100, 100});
    EXPECT_FLOAT_EQ(pos.x, 250.0f);
    EXPECT_FLOAT_EQ(pos.y, 150.0f);
}

// ════════════════════════════════════════════════════════════════
// Widget type tests
// ════════════════════════════════════════════════════════════════

TEST(UIWidgetTest, LabelType) {
    UILabel label;
    label.text = "Hello";
    EXPECT_EQ(label.type(), WidgetType::Label);
    EXPECT_EQ(label.text, "Hello");
    EXPECT_FALSE(label.isTitle);
}

TEST(UIWidgetTest, ButtonType) {
    UIButton btn;
    btn.text = "Click Me";
    EXPECT_EQ(btn.type(), WidgetType::Button);
    EXPECT_EQ(btn.text, "Click Me");
}

TEST(UIWidgetTest, ButtonClickCallback) {
    UIButton btn;
    btn.size = {200, 40};
    bool clicked = false;
    btn.onClick = [&]() { clicked = true; };

    UITheme theme;
    // Click inside button bounds
    EXPECT_TRUE(btn.handleClick({100, 20}, {0, 0}, theme));
    EXPECT_TRUE(clicked);
}

TEST(UIWidgetTest, ButtonClickMiss) {
    UIButton btn;
    btn.size = {200, 40};
    bool clicked = false;
    btn.onClick = [&]() { clicked = true; };

    UITheme theme;
    // Click outside
    EXPECT_FALSE(btn.handleClick({300, 20}, {0, 0}, theme));
    EXPECT_FALSE(clicked);
}

TEST(UIWidgetTest, CheckboxToggle) {
    UICheckbox cb;
    cb.size = {200, 32};
    cb.checked = false;

    UITheme theme;
    EXPECT_TRUE(cb.handleClick({10, 16}, {0, 0}, theme));
    EXPECT_TRUE(cb.checked);
    EXPECT_TRUE(cb.handleClick({10, 16}, {0, 0}, theme));
    EXPECT_FALSE(cb.checked);
}

TEST(UIWidgetTest, CheckboxCallback) {
    UICheckbox cb;
    cb.size = {200, 32};
    cb.checked = false;
    bool lastValue = false;
    cb.onChange = [&](bool v) { lastValue = v; };

    UITheme theme;
    cb.handleClick({10, 16}, {0, 0}, theme);
    EXPECT_TRUE(lastValue);
    cb.handleClick({10, 16}, {0, 0}, theme);
    EXPECT_FALSE(lastValue);
}

TEST(UIWidgetTest, SliderType) {
    UISlider slider;
    slider.label = "Vol";
    slider.value = 0.5f;
    slider.minVal = 0.0f;
    slider.maxVal = 1.0f;
    EXPECT_EQ(slider.type(), WidgetType::Slider);
}

TEST(UIWidgetTest, DropdownType) {
    UIDropdown dd;
    dd.options = {"Low", "Medium", "High"};
    dd.selectedIndex = 1;
    EXPECT_EQ(dd.type(), WidgetType::Dropdown);
    EXPECT_EQ(dd.options.size(), 3u);
}

TEST(UIWidgetTest, DropdownToggleOpen) {
    UIDropdown dd;
    dd.size = {200, 40};
    dd.options = {"A", "B", "C"};
    dd.selectedIndex = 0;
    dd.open = false;

    UITheme theme;
    // Click on dropdown box area (no label, so box starts at 0)
    EXPECT_TRUE(dd.handleClick({100, 20}, {0, 0}, theme));
    EXPECT_TRUE(dd.open);
    // Click outside items area -> close
    EXPECT_TRUE(dd.handleClick({300, 300}, {0, 0}, theme));
    EXPECT_FALSE(dd.open);
}

// ════════════════════════════════════════════════════════════════
// Panel tests
// ════════════════════════════════════════════════════════════════

TEST(UIPanelTest, AddAndFindChild) {
    UIPanel panel;
    auto btn = std::make_unique<UIButton>();
    btn->id = "my_btn";
    btn->text = "test";
    panel.addChild(std::move(btn));

    EXPECT_EQ(panel.children.size(), 1u);
    auto* found = panel.findChild("my_btn");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->type(), WidgetType::Button);
}

TEST(UIPanelTest, FindChildRecursive) {
    UIPanel panel;
    auto sub = std::make_unique<UIPanel>();
    sub->id = "sub_panel";
    auto lbl = std::make_unique<UILabel>();
    lbl->id = "nested_label";
    lbl->text = "deep";
    sub->addChild(std::move(lbl));
    panel.addChild(std::move(sub));

    auto* found = panel.findChild("nested_label");
    ASSERT_NE(found, nullptr);
    EXPECT_EQ(found->type(), WidgetType::Label);
}

TEST(UIPanelTest, FindChildNotFound) {
    UIPanel panel;
    EXPECT_EQ(panel.findChild("nonexistent"), nullptr);
}

TEST(UIPanelTest, DefaultProperties) {
    UIPanel panel;
    EXPECT_EQ(panel.type(), WidgetType::Panel);
    EXPECT_TRUE(panel.showBackground);
    EXPECT_EQ(panel.anchor, Anchor::Center);
    EXPECT_TRUE(panel.visible);
    EXPECT_TRUE(panel.enabled);
}

// ════════════════════════════════════════════════════════════════
// Theme tests
// ════════════════════════════════════════════════════════════════

TEST(UIThemeTest, Defaults) {
    UITheme theme;
    EXPECT_FLOAT_EQ(theme.textScale, 2.0f);
    EXPECT_FLOAT_EQ(theme.titleScale, 3.0f);
    EXPECT_FLOAT_EQ(theme.padding, 8.0f);
    EXPECT_FLOAT_EQ(theme.itemSpacing, 6.0f);
    EXPECT_FLOAT_EQ(theme.buttonHeight, 40.0f);
    EXPECT_FLOAT_EQ(theme.sliderHeight, 24.0f);
    EXPECT_FLOAT_EQ(theme.borderWidth, 2.0f);
}

// ════════════════════════════════════════════════════════════════
// MenuDefinition JSON tests
// ════════════════════════════════════════════════════════════════

TEST(MenuDefinitionTest, BuildSimplePanel) {
    nlohmann::json j = {
        {"id", "test_panel"},
        {"title", "Test"},
        {"size", {400, 300}},
        {"anchor", "Center"},
        {"children", nlohmann::json::array({
            {{"type", "label"}, {"id", "lbl"}, {"text", "Hello"}, {"isTitle", true}},
            {{"type", "button"}, {"id", "btn"}, {"text", "OK"}, {"size", {380, 40}}}
        })}
    };

    auto panel = MenuDefinition::buildFromJson(j);
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(panel->id, "test_panel");
    EXPECT_EQ(panel->title, "Test");
    EXPECT_FLOAT_EQ(panel->size.x, 400.0f);
    EXPECT_FLOAT_EQ(panel->size.y, 300.0f);
    EXPECT_EQ(panel->anchor, Anchor::Center);
    EXPECT_EQ(panel->children.size(), 2u);

    auto* lbl = panel->findChild("lbl");
    ASSERT_NE(lbl, nullptr);
    EXPECT_EQ(static_cast<UILabel*>(lbl)->text, "Hello");
    EXPECT_TRUE(static_cast<UILabel*>(lbl)->isTitle);

    auto* btn = panel->findChild("btn");
    ASSERT_NE(btn, nullptr);
    EXPECT_EQ(static_cast<UIButton*>(btn)->text, "OK");
}

TEST(MenuDefinitionTest, BuildAllWidgetTypes) {
    nlohmann::json j = {
        {"id", "all_types"},
        {"title", "All Types"},
        {"size", {400, 500}},
        {"children", nlohmann::json::array({
            {{"type", "label"}, {"id", "l1"}, {"text", "Label"}},
            {{"type", "button"}, {"id", "b1"}, {"text", "Button"}, {"size", {380, 40}}},
            {{"type", "slider"}, {"id", "s1"}, {"label", "Vol"}, {"value", 0.7}, {"min", 0.0}, {"max", 1.0}, {"size", {380, 32}}},
            {{"type", "checkbox"}, {"id", "c1"}, {"label", "Full"}, {"checked", true}, {"size", {380, 32}}},
            {{"type", "dropdown"}, {"id", "d1"}, {"label", "Q"}, {"options", {"Low", "Med", "High"}}, {"selected", 2}, {"size", {380, 40}}}
        })}
    };

    auto panel = MenuDefinition::buildFromJson(j);
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(panel->children.size(), 5u);

    auto* slider = panel->findChild("s1");
    ASSERT_NE(slider, nullptr);
    EXPECT_EQ(slider->type(), WidgetType::Slider);
    EXPECT_FLOAT_EQ(static_cast<UISlider*>(slider)->value, 0.7f);

    auto* checkbox = panel->findChild("c1");
    ASSERT_NE(checkbox, nullptr);
    EXPECT_TRUE(static_cast<UICheckbox*>(checkbox)->checked);

    auto* dropdown = panel->findChild("d1");
    ASSERT_NE(dropdown, nullptr);
    EXPECT_EQ(static_cast<UIDropdown*>(dropdown)->selectedIndex, 2);
    EXPECT_EQ(static_cast<UIDropdown*>(dropdown)->options.size(), 3u);
}

TEST(MenuDefinitionTest, BuildWithCallbacks) {
    nlohmann::json j = {
        {"id", "cb_test"},
        {"size", {400, 300}},
        {"children", nlohmann::json::array({
            {{"type", "button"}, {"id", "ok_btn"}, {"text", "OK"}, {"size", {380, 40}}},
            {{"type", "slider"}, {"id", "vol"}, {"value", 0.5}, {"min", 0}, {"max", 1}, {"size", {380, 32}}},
            {{"type", "checkbox"}, {"id", "fs"}, {"checked", false}, {"size", {380, 32}}}
        })}
    };

    bool okClicked = false;
    float lastSliderVal = -1;
    bool lastCheckVal = false;

    auto panel = MenuDefinition::buildFromJson(j,
        {{"ok_btn", [&]() { okClicked = true; }}},
        {{"vol", [&](float v) { lastSliderVal = v; }}},
        {{"fs", [&](bool v) { lastCheckVal = v; }}}
    );

    ASSERT_NE(panel, nullptr);
    auto* btn = panel->findChild("ok_btn");
    ASSERT_NE(btn, nullptr);
    static_cast<UIButton*>(btn)->onClick();
    EXPECT_TRUE(okClicked);

    auto* slider = panel->findChild("vol");
    ASSERT_NE(slider, nullptr);
    static_cast<UISlider*>(slider)->onChange(0.75f);
    EXPECT_FLOAT_EQ(lastSliderVal, 0.75f);

    auto* cb = panel->findChild("fs");
    ASSERT_NE(cb, nullptr);
    static_cast<UICheckbox*>(cb)->onChange(true);
    EXPECT_TRUE(lastCheckVal);
}

TEST(MenuDefinitionTest, BuildFromString) {
    std::string json = R"({
        "id": "str_test",
        "title": "From String",
        "size": [300, 200],
        "children": [
            {"type": "label", "id": "l", "text": "hi"}
        ]
    })";

    auto panel = MenuDefinition::buildFromJson(json);
    ASSERT_NE(panel, nullptr);
    EXPECT_EQ(panel->id, "str_test");
    EXPECT_EQ(panel->children.size(), 1u);
}

TEST(MenuDefinitionTest, RoundTripSerialization) {
    nlohmann::json j = {
        {"id", "roundtrip"},
        {"title", "RT Test"},
        {"size", {400, 300}},
        {"anchor", "TopLeft"},
        {"offset", {10, 20}},
        {"showBackground", true},
        {"children", nlohmann::json::array({
            {{"type", "label"}, {"id", "l"}, {"text", "Label"}, {"isTitle", false}},
            {{"type", "button"}, {"id", "b"}, {"text", "Btn"}, {"size", {380, 40}}},
            {{"type", "slider"}, {"id", "s"}, {"label", "S"}, {"value", 0.3}, {"min", 0}, {"max", 1}, {"size", {380, 32}}},
            {{"type", "checkbox"}, {"id", "c"}, {"label", "C"}, {"checked", true}, {"size", {380, 32}}},
            {{"type", "dropdown"}, {"id", "d"}, {"label", "D"}, {"options", {"A", "B"}}, {"selected", 1}, {"size", {380, 40}}}
        })}
    };

    auto panel = MenuDefinition::buildFromJson(j);
    ASSERT_NE(panel, nullptr);

    auto serialized = MenuDefinition::toJson(*panel);
    EXPECT_EQ(serialized["id"], "roundtrip");
    EXPECT_EQ(serialized["title"], "RT Test");
    EXPECT_EQ(serialized["anchor"], "TopLeft");
    EXPECT_EQ(serialized["children"].size(), 5u);

    // Verify each child survived
    auto& children = serialized["children"];
    EXPECT_EQ(children[0]["type"], "label");
    EXPECT_EQ(children[0]["text"], "Label");
    EXPECT_EQ(children[1]["type"], "button");
    EXPECT_EQ(children[1]["text"], "Btn");
    EXPECT_EQ(children[2]["type"], "slider");
    EXPECT_FLOAT_EQ(children[2]["value"].get<float>(), 0.3f);
    EXPECT_EQ(children[3]["type"], "checkbox");
    EXPECT_TRUE(children[3]["checked"].get<bool>());
    EXPECT_EQ(children[4]["type"], "dropdown");
    EXPECT_EQ(children[4]["selected"], 1);
}

TEST(MenuDefinitionTest, AnchorParsing) {
    std::vector<std::pair<std::string, Anchor>> cases = {
        {"TopLeft", Anchor::TopLeft}, {"TopCenter", Anchor::TopCenter},
        {"TopRight", Anchor::TopRight}, {"CenterLeft", Anchor::CenterLeft},
        {"Center", Anchor::Center}, {"CenterRight", Anchor::CenterRight},
        {"BottomLeft", Anchor::BottomLeft}, {"BottomCenter", Anchor::BottomCenter},
        {"BottomRight", Anchor::BottomRight}
    };

    for (auto& [name, expected] : cases) {
        nlohmann::json j = {{"id", "a"}, {"size", {100, 100}}, {"anchor", name}};
        auto panel = MenuDefinition::buildFromJson(j);
        ASSERT_NE(panel, nullptr) << "Failed for anchor: " << name;
        EXPECT_EQ(panel->anchor, expected) << "Mismatch for anchor: " << name;
    }
}

TEST(MenuDefinitionTest, NestedPanels) {
    nlohmann::json j = {
        {"id", "outer"},
        {"size", {400, 400}},
        {"children", nlohmann::json::array({
            {{"type", "panel"}, {"id", "inner"}, {"title", "Sub"}, {"size", {380, 200}},
             {"children", nlohmann::json::array({
                 {{"type", "label"}, {"id", "deep_lbl"}, {"text", "Deep"}}
             })}}
        })}
    };

    auto panel = MenuDefinition::buildFromJson(j);
    ASSERT_NE(panel, nullptr);
    auto* inner = panel->findChild("inner");
    ASSERT_NE(inner, nullptr);
    EXPECT_EQ(inner->type(), WidgetType::Panel);

    auto* deep = panel->findChild("deep_lbl");
    ASSERT_NE(deep, nullptr);
    EXPECT_EQ(static_cast<UILabel*>(deep)->text, "Deep");
}

TEST(MenuDefinitionTest, WidgetVisibilityAndEnabled) {
    nlohmann::json j = {
        {"id", "vis_test"},
        {"size", {400, 300}},
        {"children", nlohmann::json::array({
            {{"type", "button"}, {"id", "hidden_btn"}, {"text", "Hidden"}, {"visible", false}, {"size", {380, 40}}},
            {{"type", "button"}, {"id", "disabled_btn"}, {"text", "Disabled"}, {"enabled", false}, {"size", {380, 40}}}
        })}
    };

    auto panel = MenuDefinition::buildFromJson(j);
    auto* hidden = panel->findChild("hidden_btn");
    ASSERT_NE(hidden, nullptr);
    EXPECT_FALSE(hidden->visible);

    auto* disabled = panel->findChild("disabled_btn");
    ASSERT_NE(disabled, nullptr);
    EXPECT_FALSE(disabled->enabled);
}

TEST(MenuDefinitionTest, DisabledButtonIgnoresClick) {
    UIButton btn;
    btn.size = {200, 40};
    btn.enabled = false;
    bool clicked = false;
    btn.onClick = [&]() { clicked = true; };

    UITheme theme;
    EXPECT_FALSE(btn.handleClick({100, 20}, {0, 0}, theme));
    EXPECT_FALSE(clicked);
}

TEST(MenuDefinitionTest, InvisibleButtonIgnoresClick) {
    UIButton btn;
    btn.size = {200, 40};
    btn.visible = false;
    bool clicked = false;
    btn.onClick = [&]() { clicked = true; };

    UITheme theme;
    EXPECT_FALSE(btn.handleClick({100, 20}, {0, 0}, theme));
    EXPECT_FALSE(clicked);
}


// ============================================================================
// LAYOUT PASS + LINT (docs/game-production/CombatUiBg3.md increment 2). Ravenmere
// manual test 2026-09-11: the Objectives text ran past its 220 px panel and was
// clipped, the Initiative list lost its last rows, the spell bar overlapped the
// Initiative panel. Contract: a label's measured height is its wrapped line count; an
// auto-sized panel grows to its content and caps into a scrollable box; the lint
// reports what a fixed panel would cut off and which visible panels overlap.
// Headless: the default BitmapFont measures 8 px glyphs / 16 px lines.
// ============================================================================
#include "ui/UILayoutLint.h"
#include "ui/BitmapFont.h"

namespace {
Phyxel::UI::UITheme testTheme() { Phyxel::UI::UITheme th; th.padding = 8.0f; th.itemSpacing = 4.0f; th.textScale = 2.0f; th.titleScale = 3.0f; return th; }
}

TEST(UILayoutTest, LabelHeightIsItsWrappedLineCount) {
    Phyxel::UI::BitmapFont font;   // headless: 8x16 glyphs
    const auto th = testTheme();
    Phyxel::UI::UILabel l;
    l.text = "Speak with Reeve Aldric about the missing children";   // 50 chars
    // at scale 2: 16 px per glyph -> 800 px on one line; 320 px wide -> 20 chars per line -> 3 lines
    EXPECT_FLOAT_EQ(l.measureHeight(&font, th, 320.0f), 3.0f * font.lineHeight(2.0f));
    EXPECT_FLOAT_EQ(l.measureHeight(&font, th, 10000.0f), font.lineHeight(2.0f));
}

TEST(UILayoutTest, AutoSizedPanelGrowsToItsContentAndCapsIntoAScrollBox) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    auto panel = std::make_unique<Phyxel::UI::UIPanel>();
    panel->id = "hud_objectives"; panel->size = {340.0f, 220.0f}; panel->autoHeight = true;
    for (int i = 0; i < 4; ++i) {
        auto l = std::make_unique<Phyxel::UI::UILabel>();
        l->id = "obj_" + std::to_string(i);
        l->text = "[ ] Speak with Reeve Aldric about the missing children";   // wraps to 3 lines at 324 px inner width
        l->size = {320.0f, 28.0f};
        panel->addChild(std::move(l));
    }
    panel->applyAutoSize(&font, th);
    const float line = font.lineHeight(2.0f);
    // 4 labels x 3 lines + spacing + padding: the panel is as tall as its text, not 220
    const float expected = th.padding * 2.0f + 4.0f * 3.0f * line + 3.0f * th.itemSpacing;
    EXPECT_NEAR(panel->size.y, expected, 0.5f);
    EXPECT_FALSE(panel->scrollable);
    // with a cap the panel stops there and turns scrollable instead of clipping
    panel->maxSize = {340.0f, 200.0f};
    panel->applyAutoSize(&font, th);
    EXPECT_FLOAT_EQ(panel->size.y, 200.0f);
    EXPECT_TRUE(panel->scrollable);
}

TEST(UILayoutTest, LintReportsCutOffChildrenAndOverlappingPanels) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    // the shipped Objectives panel as it was: fixed 340x220 with more text than fits
    auto objectives = std::make_unique<Phyxel::UI::UIPanel>();
    objectives->id = "hud_objectives"; objectives->size = {340.0f, 220.0f};
    objectives->anchor = Phyxel::UI::Anchor::TopLeft; objectives->offset = {16.0f, 16.0f};
    for (int i = 0; i < 4; ++i) {
        auto l = std::make_unique<Phyxel::UI::UILabel>();
        l->id = "obj_" + std::to_string(i); l->text = "[ ] Speak with Reeve Aldric about the missing children"; l->size = {320.0f, 28.0f};
        objectives->addChild(std::move(l));
    }
    // a second panel placed right on top of it
    auto banner = std::make_unique<Phyxel::UI::UIPanel>();
    banner->id = "hud_combat_banner"; banner->size = {380.0f, 48.0f};
    banner->anchor = Phyxel::UI::Anchor::TopLeft; banner->offset = {200.0f, 30.0f};
    const auto defects = Phyxel::UI::lintLayout({objectives.get(), banner.get()}, {1280.0f, 720.0f}, &font, th);
    int overflow = 0, overlap = 0;
    for (const auto& d : defects) { if (d.kind == "child_overflow") ++overflow; if (d.kind == "panel_overlap") ++overlap; }
    EXPECT_GE(overflow, 1) << "the 4th objective is cut off by the 220 px panel";
    EXPECT_EQ(overlap, 1) << "the banner sits on the objectives panel";
    // auto-sizing the objectives panel removes the cut-off (and the lint knows it)
    objectives->autoHeight = true;
    const auto after = Phyxel::UI::lintLayout({objectives.get()}, {1280.0f, 720.0f}, &font, th);
    for (const auto& d : after) EXPECT_NE(d.kind, "child_overflow") << d.message;
}


TEST(UILayoutTest, AFullscreenOverlayIsNotAnOverlapPartner) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    auto overlay = std::make_unique<Phyxel::UI::UIPanel>();
    overlay->id = "screen:fade"; overlay->size = {1280.0f, 720.0f}; overlay->anchor = Phyxel::UI::Anchor::TopLeft;
    auto health = std::make_unique<Phyxel::UI::UIPanel>();
    health->id = "hud_health"; health->size = {340.0f, 60.0f}; health->anchor = Phyxel::UI::Anchor::BottomLeft; health->offset = {24.0f, -24.0f};
    const auto defects = Phyxel::UI::lintLayout({overlay.get(), health.get()}, {1280.0f, 720.0f}, &font, th);
    for (const auto& d : defects) EXPECT_NE(d.kind, "panel_overlap") << d.message;
    // ...but two ordinary panels still are
    auto bar = std::make_unique<Phyxel::UI::UIPanel>();
    bar->id = "hud_hotbar"; bar->size = {624.0f, 88.0f}; bar->anchor = Phyxel::UI::Anchor::BottomCenter; bar->offset = {0.0f, -12.0f};
    const auto d2 = Phyxel::UI::lintLayout({health.get(), bar.get()}, {1280.0f, 720.0f}, &font, th);
    int overlap = 0;
    for (const auto& d : d2) if (d.kind == "panel_overlap") ++overlap;
    EXPECT_EQ(overlap, 1);
}


// ============================================================================
// ACTION BAR (CombatUiBg3 increment 4): a repeater of buttons built from JSON takes its
// labels, enabled/armed state and its CLICK from the bound records - the shell never
// touches widgets, it publishes rows and one action handler.
// ============================================================================
#include "ui/HudDataContext.h"
TEST(UIActionBarTest, RepeaterButtonsCarryTheirRowsActions) {
    const auto rep = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"repeater","id":"action_list","bind":"actionbar","horizontal":true,"size":[900,44],
        "item":{"type":"button","id":"slot","bind":"item.label","actionBind":"actionbar.use","size":[150,44]}})"));
    ASSERT_NE(rep, nullptr);
    Phyxel::UI::HudDataContext ctx;
    ctx.setList("actionbar", [] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord a; a.texts["label"] = "Attack"; a.texts["action"] = "attack"; a.floats["enabled"] = 1.0f; rows.push_back(a);
        Phyxel::UI::HudRecord b; b.texts["label"] = "Fire Bolt"; b.texts["action"] = "spell:fire_bolt"; b.floats["enabled"] = 0.0f; b.floats["armed"] = 1.0f; rows.push_back(b);
        return rows;
    });
    std::vector<std::string> fired;
    ctx.setAction("actionbar.use", [&](const Phyxel::UI::HudRecord& r) {
        fired.push_back(r.texts.count("action") ? r.texts.at("action") : std::string("<no action key>"));
    });
    Phyxel::UI::applyHudBindings(rep.get(), ctx);
    auto* r = static_cast<Phyxel::UI::UIRepeater*>(rep.get());
    ASSERT_EQ(r->generated.size(), 2u);
    auto* b0 = dynamic_cast<Phyxel::UI::UIButton*>(r->generated[0].get());
    auto* b1 = dynamic_cast<Phyxel::UI::UIButton*>(r->generated[1].get());
    ASSERT_NE(b0, nullptr); ASSERT_NE(b1, nullptr);
    EXPECT_EQ(b0->text, "Attack");  EXPECT_TRUE(b0->enabled);  EXPECT_FLOAT_EQ(b0->customBg.a, 0.0f);
    EXPECT_EQ(b1->text, "Fire Bolt"); EXPECT_FALSE(b1->enabled); EXPECT_GT(b1->customBg.a, 0.5f) << "armed rows glow";
    ASSERT_TRUE(b0->onClick); b0->onClick();
    ASSERT_TRUE(b1->onClick); b1->onClick();
    ASSERT_EQ(fired.size(), 2u);
    EXPECT_EQ(fired[0], "attack");
    EXPECT_EQ(fired[1], "spell:fire_bolt");
}

// G-106: a click on a repeater's generated button must reach that button (BG3 action
// bar). RED before: UIRepeater had no handleClick override, so UIPanel::handleClick
// stopped at the repeater and the shipped bar swallowed every click (probe L4 2026-09-15:
// consumed=true, no "Action bar" log line).
TEST(UIActionBarTest, ClicksReachTheRepeatersGeneratedButtons) {
    const auto rep = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"repeater","id":"action_list","bind":"actionbar","horizontal":true,"itemSpacing":6,"size":[900,44],
        "item":{"type":"button","id":"slot","bind":"item.label","actionBind":"actionbar.use","size":[150,44]}})"));
    ASSERT_NE(rep, nullptr);
    Phyxel::UI::HudDataContext ctx;
    ctx.setList("actionbar", [] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord a; a.texts["label"] = "Attack"; a.texts["action"] = "attack"; a.floats["enabled"] = 1.0f; rows.push_back(a);
        Phyxel::UI::HudRecord b; b.texts["label"] = "End Turn"; b.texts["action"] = "end_turn"; b.floats["enabled"] = 1.0f; rows.push_back(b);
        return rows;
    });
    std::vector<std::string> fired;
    ctx.setAction("actionbar.use", [&](const Phyxel::UI::HudRecord& r) { fired.push_back(r.texts.at("action")); });
    Phyxel::UI::applyHudBindings(rep.get(), ctx);
    Phyxel::UI::UITheme theme;
    // repeater drawn at (100, 600): button 0 spans x 100..250, button 1 spans 256..406
    EXPECT_TRUE(rep->handleClick({120.0f, 620.0f}, {100.0f, 600.0f}, theme));
    EXPECT_TRUE(rep->handleClick({300.0f, 620.0f}, {100.0f, 600.0f}, theme));
    EXPECT_FALSE(rep->handleClick({253.0f, 620.0f}, {100.0f, 600.0f}, theme)) << "the gap between buttons is not a button";
    EXPECT_FALSE(rep->handleClick({120.0f, 700.0f}, {100.0f, 600.0f}, theme)) << "below the bar";
    ASSERT_EQ(fired.size(), 2u);
    EXPECT_EQ(fired[0], "attack");
    EXPECT_EQ(fired[1], "end_turn");
    // hover mirrors the same layout
    rep->handleHover({300.0f, 620.0f}, {100.0f, 600.0f}, theme);
    auto* r = static_cast<Phyxel::UI::UIRepeater*>(rep.get());
    EXPECT_FALSE(static_cast<Phyxel::UI::UIButton*>(r->generated[0].get())->hovered);
    EXPECT_TRUE(static_cast<Phyxel::UI::UIButton*>(r->generated[1].get())->hovered);
}

// G-108: the health panel sat behind the dialogue panel (probe L4 2026-09-15: lint
// "'hud_health' overlaps 'hud_dialogue' by 274x90 px"). Authoring needs "hide WHILE a
// dialogue is up": visibleWhen accepts a leading '!' (fail-closed like the plain form -
// a negated key with no provider still hides). RED before: "!dialogue.active" resolved
// to no provider -> hidden always.
TEST(UILayoutTest, VisibleWhenAcceptsANegatedKey) {
    auto panel = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"panel","id":"hp","size":[100,40],"visibleWhen":"!dialogue.active","children":[]})"));
    ASSERT_NE(panel, nullptr);
    Phyxel::UI::HudDataContext ctx;
    float active = 0.0f;
    ctx.setFloat("dialogue.active", [&] { return active; });
    Phyxel::UI::applyHudBindings(panel.get(), ctx);
    EXPECT_TRUE(panel->visible) << "no dialogue -> shown";
    active = 1.0f;
    Phyxel::UI::applyHudBindings(panel.get(), ctx);
    EXPECT_FALSE(panel->visible) << "dialogue up -> hidden";
    // The evaluator stays fail-closed on a key nobody provides, negated or not. (dialogue.active itself is now one
    // of HudDataContext::windowStateKeys(), which every context starts with as "off" - checked below.)
    auto combatGated = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"panel","id":"cmp","size":[100,40],"visibleWhen":"!combat.inCombat","children":[]})"));
    Phyxel::UI::HudDataContext none;
    Phyxel::UI::applyHudBindings(combatGated.get(), none);
    EXPECT_FALSE(combatGated->visible) << "no provider stays fail-closed even when negated";
}

// 2026-12-26: the shipped HUD's window-priority gates name windows a host may not have ("inventory.open &&
// !journal.visible" in a game with no journal). Those window/overlay keys start "off" in every context, so a
// missing window reads "not open"; a host's provider replaces the default; a positive gate on one stays hidden.
TEST(UILayoutTest, WindowStateKeysDefaultToOffAndAHostProviderWins) {
    Phyxel::UI::HudDataContext ctx;
    for (const auto& k : Phyxel::UI::HudDataContext::windowStateKeys()) {
        ASSERT_TRUE(ctx.resolveFloat(k).has_value()) << k;
        EXPECT_EQ(*ctx.resolveFloat(k), 0.0f) << k;
    }
    auto inv = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"panel","id":"inv","size":[100,40],
        "visibleWhen":"inventory.open && !journal.visible && !player.dead","children":[]})"));
    Phyxel::UI::applyHudBindings(inv.get(), ctx);
    EXPECT_FALSE(inv->visible) << "inventory.open defaults off: hidden, as with no provider";
    ctx.setFloat("inventory.open", [] { return 1.0f; });   // a host with an inventory but no journal/death screen
    Phyxel::UI::applyHudBindings(inv.get(), ctx);
    EXPECT_TRUE(inv->visible) << "no journal and no death screen in this game: the inventory still opens";
    ctx.setFloat("journal.visible", [] { return 1.0f; });
    Phyxel::UI::applyHudBindings(inv.get(), ctx);
    EXPECT_FALSE(inv->visible) << "a real journal provider wins over the default";
    ctx.clear();
    EXPECT_TRUE(ctx.resolveFloat("journal.visible").has_value()) << "clear() keeps the defaults";
}

// G-117 (manual review 2026-09-16: "compass or mini map - directions to go east mean
// nothing"). The compass strip maps bearings around the camera heading onto the strip:
// straight ahead sits at the centre, +-span/2 at the edges, anything behind is hidden;
// wrap-around is handled (heading 350, bearing 10 -> +20 deg, not -340). A JSON
// "compass" widget binds its heading float and its POI list.
TEST(UICompassTest, BearingsMapOntoTheStripAroundTheHeading) {
    using C = Phyxel::UI::UICompass;
    EXPECT_FLOAT_EQ(C::wrapDeg(190.0f), -170.0f);
    EXPECT_FLOAT_EQ(C::wrapDeg(-190.0f), 170.0f);
    ASSERT_TRUE(C::offsetFor(0.0f, 0.0f, 180.0f, 400.0f).has_value());
    EXPECT_FLOAT_EQ(*C::offsetFor(0.0f, 0.0f, 180.0f, 400.0f), 0.0f) << "dead ahead = centre";
    EXPECT_FLOAT_EQ(*C::offsetFor(90.0f, 0.0f, 180.0f, 400.0f), 200.0f) << "east on a north heading = right edge";
    EXPECT_FLOAT_EQ(*C::offsetFor(45.0f, 0.0f, 180.0f, 400.0f), 100.0f);
    EXPECT_FLOAT_EQ(*C::offsetFor(10.0f, 350.0f, 180.0f, 400.0f), 200.0f / 90.0f * 20.0f) << "wraps across north";
    EXPECT_FALSE(C::offsetFor(180.0f, 0.0f, 180.0f, 400.0f).has_value()) << "behind: hidden";
    EXPECT_FALSE(C::offsetFor(120.0f, 0.0f, 180.0f, 400.0f).has_value());

    auto w = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"compass","id":"c","bind":"compass.heading","poiBind":"compass.poi","span":180,"size":[460,30]})"));
    ASSERT_NE(w, nullptr);
    auto* c = dynamic_cast<C*>(w.get());
    ASSERT_NE(c, nullptr);
    Phyxel::UI::HudDataContext ctx;
    ctx.setFloat("compass.heading", [] { return 90.0f; });
    ctx.setList("compass.poi", [] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord r; r.texts["label"] = "Hollin Farm"; r.floats["bearing"] = 100.0f; rows.push_back(r);
        return rows;
    });
    Phyxel::UI::applyHudBindings(w.get(), ctx);
    EXPECT_FLOAT_EQ(c->heading, 90.0f);
    ASSERT_EQ(c->pois.size(), 1u);
    EXPECT_EQ(c->pois[0].label, "Hollin Farm");
    EXPECT_FLOAT_EQ(c->pois[0].bearing, 100.0f);
}

// G-132 (manual review 2026-09-16: "window resize doesn't reposition UI", "loading screen
// not resized"): the HUD keeps its logical canvas and is placed into the window scaled to
// fit and centred; input arrives in window pixels and maps back onto the canvas.
TEST(UIPlacementTest, TheLogicalCanvasIsLetterboxedIntoTheWindow) {
    using U = Phyxel::UI::UISystem;
    auto p = U::placementFor(1280, 720, 1280, 720);
    EXPECT_FLOAT_EQ(p.scale, 1.0f); EXPECT_FLOAT_EQ(p.x, 0.0f); EXPECT_FLOAT_EQ(p.y, 0.0f);
    p = U::placementFor(1920, 1080, 1280, 720);
    EXPECT_FLOAT_EQ(p.scale, 1.5f) << "same aspect: scales up, no bars";
    EXPECT_FLOAT_EQ(p.x, 0.0f); EXPECT_FLOAT_EQ(p.y, 0.0f);
    p = U::placementFor(2560, 1080, 1280, 720);
    EXPECT_FLOAT_EQ(p.scale, 1.5f) << "ultrawide: height-limited";
    EXPECT_FLOAT_EQ(p.x, (2560.0f - 1280.0f * 1.5f) * 0.5f) << "centred with side bars";
    EXPECT_FLOAT_EQ(p.y, 0.0f);
    p = U::placementFor(1280, 1024, 1280, 720);
    EXPECT_FLOAT_EQ(p.scale, 1.0f) << "taller window: width-limited";
    EXPECT_FLOAT_EQ(p.y, (1024.0f - 720.0f) * 0.5f) << "letterbox bars top and bottom";
    p = U::placementFor(0, 0, 1280, 720);
    EXPECT_FLOAT_EQ(p.scale, 1.0f) << "a minimised window does not divide by zero";
}

// ============================================================================
// ACTION BAR ICONS + TOOLTIPS (Ravenmere G-148). User feedback 2026-09-21:
// "player action bar should show icons not long strings. each spell needs an icon...
// mouse over of a spell or action should then result in text information".
// The two halves are one feature: an icon-only bar you cannot hover is LESS readable
// than the sentences it replaced, so both are tested together here.
// ============================================================================

TEST(UIActionBarTest, RowsCarryTheirOwnIconAndTooltip) {
    const auto rep = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"repeater","id":"action_list","bind":"actionbar","horizontal":true,"size":[900,52],
        "item":{"type":"button","id":"slot","bind":"item.label","iconBind":"item.icon",
                "tooltipBind":"item.tooltip","actionBind":"actionbar.use","size":[52,52]}})"));
    ASSERT_NE(rep, nullptr);
    Phyxel::UI::HudDataContext ctx;
    ctx.setList("actionbar", [] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord a;
        a.texts["label"] = "Attack";
        a.texts["icon"] = "resources/ui/icons/spells/attack.png";
        a.texts["tooltip"] = "Attack\nWeapon attack against the selected target.";
        a.floats["enabled"] = 1.0f;
        rows.push_back(a);
        Phyxel::UI::HudRecord b;
        b.texts["label"] = "Fire Bolt";
        b.texts["icon"] = "resources/ui/icons/spells/fire_bolt.png";
        b.texts["tooltip"] = "Fire Bolt\nCantrip - Evocation\n1d10 Fire";
        b.floats["enabled"] = 0.0f;
        rows.push_back(b);
        return rows;
    });
    Phyxel::UI::applyHudBindings(rep.get(), ctx);
    auto* r = static_cast<Phyxel::UI::UIRepeater*>(rep.get());
    ASSERT_EQ(r->generated.size(), 2u);
    auto* b0 = dynamic_cast<Phyxel::UI::UIButton*>(r->generated[0].get());
    auto* b1 = dynamic_cast<Phyxel::UI::UIButton*>(r->generated[1].get());
    ASSERT_NE(b0, nullptr);
    ASSERT_NE(b1, nullptr);
    EXPECT_EQ(b0->iconPath, "resources/ui/icons/spells/attack.png");
    EXPECT_EQ(b1->iconPath, "resources/ui/icons/spells/fire_bolt.png");
    EXPECT_EQ(b0->tooltip, "Attack\nWeapon attack against the selected target.");
    EXPECT_EQ(b1->tooltip, "Fire Bolt\nCantrip - Evocation\n1d10 Fire");
    // The label is still bound - it is what a missing PNG falls back to.
    EXPECT_EQ(b1->text, "Fire Bolt");
}

TEST(UIActionBarTest, HoverNamesTheRowUnderThePointerIncludingDisabledOnes) {
    const auto rep = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"repeater","id":"action_list","bind":"actionbar","horizontal":true,"itemSpacing":6,
        "size":[900,52],
        "item":{"type":"button","id":"slot","bind":"item.label","iconBind":"item.icon",
                "tooltipBind":"item.tooltip","actionBind":"actionbar.use","size":[52,52]}})"));
    ASSERT_NE(rep, nullptr);
    Phyxel::UI::HudDataContext ctx;
    ctx.setList("actionbar", [] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord a;
        a.texts["label"] = "Attack"; a.texts["tooltip"] = "Attack"; a.floats["enabled"] = 1.0f;
        rows.push_back(a);
        Phyxel::UI::HudRecord b;   // depleted: greyed out, and the ONLY way to learn why
        b.texts["label"] = "Fireball"; b.texts["tooltip"] = "Fireball\nNo spell slots left";
        b.floats["enabled"] = 0.0f;
        rows.push_back(b);
        return rows;
    });
    Phyxel::UI::applyHudBindings(rep.get(), ctx);
    Phyxel::UI::UITheme theme;
    // drawn at (100, 600): row 0 spans x 100..152, row 1 spans 158..210
    rep->handleHover({120.0f, 620.0f}, {100.0f, 600.0f}, theme);
    EXPECT_EQ(Phyxel::UI::hoveredTooltip(rep.get()), "Attack");
    rep->handleHover({180.0f, 620.0f}, {100.0f, 600.0f}, theme);
    EXPECT_EQ(Phyxel::UI::hoveredTooltip(rep.get()), "Fireball\nNo spell slots left")
        << "a greyed row is exactly the one you hover to find out why it is greyed";
    rep->handleHover({155.0f, 620.0f}, {100.0f, 600.0f}, theme);
    EXPECT_EQ(Phyxel::UI::hoveredTooltip(rep.get()), "") << "the gap between rows is not a row";
    rep->handleHover({120.0f, 700.0f}, {100.0f, 600.0f}, theme);
    EXPECT_EQ(Phyxel::UI::hoveredTooltip(rep.get()), "") << "below the bar";
}

TEST(UIActionBarTest, AnIconRowStillFiresItsAction) {
    const auto rep = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"repeater","id":"action_list","bind":"actionbar","horizontal":true,"itemSpacing":6,
        "size":[900,52],
        "item":{"type":"button","id":"slot","bind":"item.label","iconBind":"item.icon",
                "tooltipBind":"item.tooltip","actionBind":"actionbar.use","size":[52,52]}})"));
    Phyxel::UI::HudDataContext ctx;
    ctx.setList("actionbar", [] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord a;
        a.texts["label"] = "Attack"; a.texts["action"] = "attack";
        a.texts["icon"] = "resources/ui/icons/spells/attack.png";
        a.texts["tooltip"] = "Attack"; a.floats["enabled"] = 1.0f;
        rows.push_back(a);
        return rows;
    });
    std::vector<std::string> fired;
    ctx.setAction("actionbar.use", [&](const Phyxel::UI::HudRecord& r) { fired.push_back(r.texts.at("action")); });
    Phyxel::UI::applyHudBindings(rep.get(), ctx);
    Phyxel::UI::UITheme theme;
    EXPECT_TRUE(rep->handleClick({120.0f, 620.0f}, {100.0f, 600.0f}, theme));
    ASSERT_EQ(fired.size(), 1u);
    EXPECT_EQ(fired[0], "attack");
}

TEST(UIActionBarTest, ADeeperTooltipWinsOverTheOneBehindIt) {
    auto panel = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"panel","id":"bar","size":[200,60],"freeLayout":true,"tooltip":"the action bar",
        "children":[{"type":"button","id":"slot","size":[52,52],"position":[10,4],
                     "tooltip":"Fire Bolt"}]})"));
    ASSERT_NE(panel, nullptr);
    Phyxel::UI::UITheme theme;
    panel->handleHover({130.0f, 610.0f}, {100.0f, 600.0f}, theme);   // over the row
    EXPECT_EQ(Phyxel::UI::hoveredTooltip(panel.get()), "Fire Bolt");
    panel->handleHover({190.0f, 650.0f}, {100.0f, 600.0f}, theme);   // bar, but no row
    EXPECT_EQ(Phyxel::UI::hoveredTooltip(panel.get()), "the action bar");
}

// The icon set is GENERATED from resources/spells/*.json (tools/gen_spell_icons.py).
// Adding a spell without re-running it would ship a slot with no picture, which no test
// of the widget layer can catch - this is the guard that the art tracks the data.
#include "core/SpellDefinition.h"
#include <filesystem>
TEST(UIActionBarTest, EverySpellTheEngineLoadsHasAnIcon) {
    auto& reg = Phyxel::Core::SpellRegistry::instance();
    reg.loadFromDirectory("resources/spells");
    ASSERT_GT(reg.count(), 0u) << "run from the repo root; resources/spells must be readable";
    std::vector<std::string> missing;
    for (const auto* sp : reg.getAllSpells()) {
        if (!std::filesystem::exists("resources/ui/icons/spells/" + sp->id + ".png"))
            missing.push_back(sp->id);
    }
    for (const char* extra : {"attack", "end_turn"}) {
        if (!std::filesystem::exists(std::string("resources/ui/icons/spells/") + extra + ".png"))
            missing.push_back(extra);
    }
    EXPECT_TRUE(missing.empty())
        << missing.size() << " action-bar rows have no icon (first: " << missing.front()
        << ") - run: python tools/gen_spell_icons.py";
}

// ============================================================================
// DRAG AND DROP (Ravenmere G-150). The retained UI had no drag payload, no drop
// target and no release event - sliders were the only thing `handleDrag` served.
// A unified action bar is built entirely on this, so it is tested on its own first.
//
// THE CONTROL, in every case below: assert the slots the drag did NOT touch. "slot 5
// now holds fire_bolt" passes for code that writes fire_bolt into all twelve.
// ============================================================================

namespace {

// A 4-slot bar of draggable, droppable icon buttons + a 2-entry "spellbook", wired the
// way the real HUD wires them. Returns the panel; `bar` is the live slot contents.
struct DragRig {
    std::unique_ptr<Phyxel::UI::UIWidget> panel;
    std::vector<std::string> bar{4, ""};
    std::vector<std::string> book{"spell:fire_bolt", "spell:cure_wounds"};
    Phyxel::UI::HudDataContext ctx;
    Phyxel::UI::UITheme theme;

    // Slots laid out at y 600, 52 px wide, 6 px apart, starting x 100:
    //   slot 0: 100..152   slot 1: 158..210   slot 2: 216..268   slot 3: 274..326
    // Book entries at y 400, same pitch from x 100.
    glm::vec2 slotAt(int i) const { return {100.0f + i * 58.0f + 10.0f, 610.0f}; }
    glm::vec2 bookAt(int i) const { return {100.0f + i * 58.0f + 10.0f, 410.0f}; }
};

std::unique_ptr<DragRig> makeDragRig() {
    auto r = std::make_unique<DragRig>();
    r->ctx.setList("bar", [p = r.get()] {
        std::vector<Phyxel::UI::HudRecord> rows;
        for (size_t i = 0; i < p->bar.size(); ++i) {
            Phyxel::UI::HudRecord rec;
            rec.floats["slot"] = static_cast<float>(i);
            rec.texts["payload"] = p->bar[i].empty() ? std::string()
                                                     : ("slot:" + std::to_string(i));
            rows.push_back(rec);
        }
        return rows;
    });
    r->ctx.setList("book", [p = r.get()] {
        std::vector<Phyxel::UI::HudRecord> rows;
        for (const auto& id : p->book) {
            Phyxel::UI::HudRecord rec;
            rec.texts["payload"] = id;
            rows.push_back(rec);
        }
        return rows;
    });
    // The one handler both the bar and the book drop into - the shape the shell uses.
    r->ctx.setAction("bar.drop", [p = r.get()](const Phyxel::UI::HudRecord& rec) {
        const std::string drag = rec.texts.count("_drag") ? rec.texts.at("_drag") : "";
        const bool onTarget = rec.texts.count("_drop") && rec.texts.at("_drop") == "target";
        if (drag.rfind("slot:", 0) == 0) {
            const int from = std::stoi(drag.substr(5));
            if (!onTarget) { p->bar[from].clear(); return; }          // dragged off the bar
            const int to = static_cast<int>(rec.floats.at("slot"));
            std::swap(p->bar[from], p->bar[to]);                      // swap, never overwrite
        } else if (onTarget && drag.rfind("spell:", 0) == 0) {
            p->bar[static_cast<int>(rec.floats.at("slot"))] = drag.substr(6);
        }
    });
    r->panel = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"panel","id":"rig","size":[900,700],"freeLayout":true,"children":[
          {"type":"repeater","id":"bar","bind":"bar","horizontal":true,"itemSpacing":6,
           "position":[100,600],"size":[400,52],
           "item":{"type":"button","id":"slot","size":[52,52],
                   "dragBind":"item.payload","dropBind":"bar.drop","actionBind":"bar.use"}},
          {"type":"repeater","id":"book","bind":"book","horizontal":true,"itemSpacing":6,
           "position":[100,400],"size":[400,52],
           "item":{"type":"button","id":"entry","size":[52,52],
                   "dragBind":"item.payload"}}]})"));
    Phyxel::UI::applyHudBindings(r->panel.get(), r->ctx);
    return r;
}

// Press at `from`, move to `to`, release - the sequence UISystem runs, exercised on the
// widget tree directly so the test needs no Vulkan device.
void doDrag(DragRig& r, glm::vec2 from, glm::vec2 to) {
    r.panel->handleHover(from, {0, 0}, r.theme);
    Phyxel::UI::UIWidget* src = Phyxel::UI::hoveredDragSource(r.panel.get());
    if (!src) return;
    const std::string payload = src->dragPayload;
    auto sourceDrop = src->onDrop;
    r.panel->handleHover(to, {0, 0}, r.theme);
    Phyxel::UI::UIWidget* tgt = Phyxel::UI::hoveredDropTarget(r.panel.get());
    if (tgt && tgt->onDrop) tgt->onDrop(payload, true);
    else if (sourceDrop)    sourceDrop(payload, false);
    Phyxel::UI::applyHudBindings(r.panel.get(), r.ctx);   // rows refresh, as they do per frame
}

}  // namespace

TEST(UIDragTest, DraggingFromTheSpellbookCopiesRatherThanMoves) {
    auto r = makeDragRig();
    doDrag(*r, r->bookAt(0), r->slotAt(2));
    EXPECT_EQ(r->bar[2], "fire_bolt");
    EXPECT_EQ(r->book.size(), 2u) << "the spellbook is a catalogue - dragging from it copies";
    EXPECT_EQ(r->book[0], "spell:fire_bolt");
    // CONTROL: nothing else moved.
    EXPECT_EQ(r->bar[0], "");
    EXPECT_EQ(r->bar[1], "");
    EXPECT_EQ(r->bar[3], "");
}

TEST(UIDragTest, DroppingOnAnOccupiedSlotSwapsInsteadOfOverwriting) {
    auto r = makeDragRig();
    r->bar = {"fire_bolt", "", "cure_wounds", ""};
    Phyxel::UI::applyHudBindings(r->panel.get(), r->ctx);
    doDrag(*r, r->slotAt(0), r->slotAt(2));
    EXPECT_EQ(r->bar[0], "cure_wounds");
    EXPECT_EQ(r->bar[2], "fire_bolt");
    // CONTROL: the count of assignments is conserved - nothing was silently dropped.
    int filled = 0;
    for (const auto& a : r->bar) if (!a.empty()) ++filled;
    EXPECT_EQ(filled, 2);
    EXPECT_EQ(r->bar[1], "");
    EXPECT_EQ(r->bar[3], "");
}

TEST(UIDragTest, DraggingASlotOffTheBarClearsIt) {
    auto r = makeDragRig();
    r->bar = {"fire_bolt", "cure_wounds", "", ""};
    Phyxel::UI::applyHudBindings(r->panel.get(), r->ctx);
    doDrag(*r, r->slotAt(0), {700.0f, 100.0f});   // empty screen
    EXPECT_EQ(r->bar[0], "") << "released on nothing must still reach the SOURCE";
    EXPECT_EQ(r->bar[1], "cure_wounds");
    EXPECT_EQ(r->bar[2], "");
    EXPECT_EQ(r->bar[3], "");
}

TEST(UIDragTest, ADragThatPicksUpNothingChangesNothing) {
    auto r = makeDragRig();
    r->bar = {"fire_bolt", "cure_wounds", "", ""};
    Phyxel::UI::applyHudBindings(r->panel.get(), r->ctx);
    const auto before = r->bar;
    doDrag(*r, {700.0f, 100.0f}, r->slotAt(3));   // started over empty screen
    EXPECT_EQ(r->bar, before) << "a drag from nowhere must not assign anything";
    // And an EMPTY slot carries no payload, so it cannot be picked up either.
    doDrag(*r, r->slotAt(2), r->slotAt(3));
    EXPECT_EQ(r->bar, before);
}

TEST(UIDragTest, TheDeepestHoveredRowWinsNotThePanelBehindIt) {
    auto r = makeDragRig();
    r->bar = {"fire_bolt", "", "", ""};
    Phyxel::UI::applyHudBindings(r->panel.get(), r->ctx);
    r->panel->handleHover(r->slotAt(0), {0, 0}, r->theme);
    auto* src = Phyxel::UI::hoveredDragSource(r->panel.get());
    ASSERT_NE(src, nullptr);
    EXPECT_EQ(src->dragPayload, "slot:0");
    EXPECT_EQ(src->id, "slot") << "the row, not the repeater or the panel";
}

// STRESS (the scaling axis is drag count x occupancy): the multiset of assignments must
// be conserved at EVERY step of a long shuffle, not merely at the end - an aggregate
// check passes even if two steps lose and gain the same entry.
// Found by LOOKING at the L4 capture, not by any assertion in it: a cleared slot kept
// drawing the icon it used to hold, because applyRecord only wrote a bound field when the
// record carried the key - and repeater rows are reused between frames. An absent key
// means EMPTY. (The tooltip was right, which is exactly why the text assertions missed it.)
TEST(UIActionBarTest, AClearedRowStopsDrawingWhatItUsedToHold) {
    const auto rep = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"repeater","id":"bar","bind":"bar","horizontal":true,"size":[400,52],
        "item":{"type":"button","id":"slot","bind":"item.label","iconBind":"item.icon",
                "tooltipBind":"item.tooltip","size":[52,52]}})"));
    ASSERT_NE(rep, nullptr);
    bool filled = true;
    Phyxel::UI::HudDataContext ctx;
    ctx.setList("bar", [&filled] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord r;
        if (filled) {                       // a filled slot names its picture and its name
            r.texts["label"] = "Fire Bolt";
            r.texts["icon"] = "resources/ui/icons/spells/fire_bolt.png";
            r.texts["tooltip"] = "Fire Bolt\nCantrip";
        } else {                            // an emptied slot carries NO icon key at all
            r.texts["tooltip"] = "[1] Empty slot";
        }
        rows.push_back(r);
        return rows;
    });

    Phyxel::UI::applyHudBindings(rep.get(), ctx);
    auto* b = dynamic_cast<Phyxel::UI::UIButton*>(
        static_cast<Phyxel::UI::UIRepeater*>(rep.get())->generated[0].get());
    ASSERT_NE(b, nullptr);
    ASSERT_EQ(b->iconPath, "resources/ui/icons/spells/fire_bolt.png");

    filled = false;
    Phyxel::UI::applyHudBindings(rep.get(), ctx);
    EXPECT_EQ(b->iconPath, "") << "a cleared slot must stop drawing its old icon";
    EXPECT_EQ(b->text, "")    << "and stop showing its old label";
    EXPECT_EQ(b->tooltip, "[1] Empty slot");
    EXPECT_EQ(b->loadedIcon, -1) << "the cached texture must be invalidated with the path";
}

TEST(UIDragTest, TwoHundredShufflesConserveEveryAssignment) {
    auto r = makeDragRig();
    r->bar = {"fire_bolt", "cure_wounds", "guiding_bolt", "sacred_flame"};
    Phyxel::UI::applyHudBindings(r->panel.get(), r->ctx);
    std::multiset<std::string> expected(r->bar.begin(), r->bar.end());
    unsigned seed = 12345;
    for (int step = 0; step < 200; ++step) {
        seed = seed * 1103515245u + 12345u;
        const int a = static_cast<int>((seed >> 16) % 4);
        seed = seed * 1103515245u + 12345u;
        const int b = static_cast<int>((seed >> 16) % 4);
        doDrag(*r, r->slotAt(a), r->slotAt(b));
        std::multiset<std::string> now(r->bar.begin(), r->bar.end());
        ASSERT_EQ(now, expected) << "assignments changed at shuffle step " << step
                                 << " (" << a << " -> " << b << ")";
        ASSERT_EQ(r->bar.size(), 4u) << "slot count changed at step " << step;
    }
}

// G-150: an EMPTY action-bar slot renders the disabled background, which is near-identical
// to the bar's own plate - so without a frame the grid is invisible and there is nothing to
// aim a drag at. User feedback: "seeing the outline of 'spaces' in the action bar grid
// would make it easier to visualize".
TEST(UIActionBarTest, SlotsCanDrawAFrameSoTheGridIsVisible) {
    const auto framed = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(
        R"({"type":"button","id":"slot","size":[52,52],"frame":true})"));
    const auto plain = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(
        R"({"type":"button","id":"slot","size":[52,52]})"));
    ASSERT_NE(framed, nullptr);
    ASSERT_NE(plain, nullptr);
    EXPECT_TRUE(dynamic_cast<Phyxel::UI::UIButton*>(framed.get())->drawFrame);
    EXPECT_FALSE(dynamic_cast<Phyxel::UI::UIButton*>(plain.get())->drawFrame)
        << "unframed is the default - every other button in every menu must be unchanged";
}

// The shipped HUD must actually ask for it, or the engine capability changes nothing.
TEST(UIActionBarTest, TheShippedActionBarAsksForFramedSlots) {
    std::ifstream f("resources/ui/default_hud.json");
    ASSERT_TRUE(f.good()) << "run from the repo root";
    nlohmann::json hud;
    f >> hud;
    const nlohmann::json* bar = nullptr;
    for (const auto& p : hud)
        if (p.value("id", std::string()) == "hud_action_bar") bar = &p;
    ASSERT_NE(bar, nullptr) << "hud_action_bar missing from the shipped HUD";
    const auto& item = (*bar)["children"][0]["item"];
    EXPECT_TRUE(item.value("frame", false)) << "slots must draw their outline";
    EXPECT_EQ(item.value("dragBind", std::string()), "item.payload");
    EXPECT_EQ(item.value("dropBind", std::string()), "actionbar.drop");
}

// ---------------------------------------------------------------------------
// G-179 (2026-09-24): ESC is "back one level" inside a data-driven screen namespace.
// The keybindings sub-panel of Settings had no Back button and the shell's ESC handler did
// not know the Settings state, so a player who opened it was stuck. backOutOfSubmenu() is
// the engine half: with a sub-panel up it returns to the namespace's start panel and says
// so; with the start panel up it says "nothing to back out of", so the host leaves Settings.
#include "ui/MenuDefinition.h"

TEST(MenuNamespaceBackOut, ASubPanelReturnsToTheStartPanelAndTheStartPanelReportsNothingToDo) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);   // headless: screens are plain panels, no device needed
    ui.addScreen("settings:main", std::make_unique<Phyxel::UI::UIPanel>());
    ui.addScreen("settings:keybindings", std::make_unique<Phyxel::UI::UIPanel>());
    ui.addScreen("hud_health", std::make_unique<Phyxel::UI::UIPanel>());   // another namespace: untouched
    ui.hideScreen("settings:main");
    ui.showScreen("settings:keybindings");
    ui.showScreen("hud_health");

    EXPECT_TRUE(Phyxel::UI::backOutOfSubmenu(ui, "settings")) << "a sub-panel was up: handled";
    EXPECT_TRUE(ui.isScreenVisible("settings:main"));
    EXPECT_FALSE(ui.isScreenVisible("settings:keybindings"));
    EXPECT_TRUE(ui.isScreenVisible("hud_health")) << "other namespaces are not touched";

    EXPECT_FALSE(Phyxel::UI::backOutOfSubmenu(ui, "settings")) << "the start panel is up: the host must leave Settings";
    EXPECT_TRUE(ui.isScreenVisible("settings:main")) << "...and it is left as it was";

    ui.hideScreen("settings:main");
    EXPECT_FALSE(Phyxel::UI::backOutOfSubmenu(ui, "settings")) << "nothing visible: nothing to do";
}

TEST(MenuNamespaceBackOut, AnUnknownNamespaceIsHarmless) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    EXPECT_FALSE(Phyxel::UI::backOutOfSubmenu(ui, "nothing_loaded"));
}

// The other engine half: the host tells a rebind-cancelling ESC from a menu ESC by watching
// the capture-end counter, which moves once per capture whether it bound a key or cancelled.
TEST(UISystemKeyCapture, TheEndCounterMovesOncePerCaptureBoundOrCancelled) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    EXPECT_EQ(ui.keyCaptureEndCount(), 0u);
    ui.beginKeyCapture([](int, int) {});
    EXPECT_TRUE(ui.isCapturingKey());
    ui.cancelKeyCapture();
    EXPECT_FALSE(ui.isCapturingKey());
    EXPECT_EQ(ui.keyCaptureEndCount(), 1u);
    ui.cancelKeyCapture();
    EXPECT_EQ(ui.keyCaptureEndCount(), 1u) << "cancelling when nothing is captured is not an end";
    ui.beginKeyCapture([](int, int) {});
    ui.cancelKeyCapture();
    EXPECT_EQ(ui.keyCaptureEndCount(), 2u);
}

// ---------------------------------------------------------------------------
// G-182 (2026-09-24): a MODAL HUD panel owns the screen. Ravenmere: with the journal open, four
// to six HUD panels and the player's world-space name label drew straight through it (ui_lint:
// objectives 96x112 px, combat hint 244x156, ...). applyModalOverlays() runs after the per-
// frame binds: a visible modal HUD root hides every other non-modal HUD root and suppresses
// the world labels; namespaced screens (menu:, settings:) are never touched.
TEST(HudModalOverlay, AVisibleModalHidesTheOtherHudPanelsAndTheWorldLabelsButNotMenus) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    auto journal = std::make_unique<Phyxel::UI::UIPanel>(); journal->modal = true;
    ui.addScreen("hud_journal", std::move(journal));
    ui.addScreen("hud_health", std::make_unique<Phyxel::UI::UIPanel>());
    ui.addScreen("hud_objectives", std::make_unique<Phyxel::UI::UIPanel>());
    ui.addScreen("settings:main", std::make_unique<Phyxel::UI::UIPanel>());   // namespaced: untouched
    for (const char* n : {"hud_journal", "hud_health", "hud_objectives", "settings:main"}) ui.showScreen(n);

    EXPECT_TRUE(Phyxel::UI::applyModalOverlays(ui));
    EXPECT_TRUE(ui.getScreen("hud_journal")->visible);
    EXPECT_FALSE(ui.getScreen("hud_health")->visible) << "a non-modal HUD root hides under the modal";
    EXPECT_FALSE(ui.getScreen("hud_objectives")->visible);
    EXPECT_TRUE(ui.getScreen("settings:main")->visible) << "namespaced screens are not HUD";
    EXPECT_TRUE(ui.worldLabelsSuppressed());
    ui.addNameplate({});   // empty name: ignored anyway
    Phyxel::UI::UISystem::Nameplate np; np.name = "player";
    ui.addNameplate(np);
    ui.addWorldLabel({10.0f, 10.0f}, "Wynn", glm::vec4(1.0f), 0.5f);
    // (queued labels are dropped while suppressed - render() would draw nothing; the count is
    // internal, so the observable here is the flag plus the no-throw path)
}

// 2027-01-02: a project HUD panel with no visibleWhen (an always-on button bar) vanished for good once the inventory
// (a modal) had opened and closed - the modal cleared its visible flag and nothing set it back.
TEST(HudModalOverlay, APanelWithoutAGateComesBackWhenTheModalCloses) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    auto inv = std::make_unique<Phyxel::UI::UIPanel>(); inv->modal = true;
    ui.addScreen("hud_inventory", std::move(inv));
    ui.addScreen("lab_bar", std::make_unique<Phyxel::UI::UIPanel>());           // no visibleWhen
    auto gated = std::make_unique<Phyxel::UI::UIPanel>(); gated->visibleWhen = "player.dead";
    ui.addScreen("hud_death", std::move(gated));
    for (const char* n : {"hud_inventory", "lab_bar", "hud_death"}) ui.showScreen(n);
    ui.getScreen("hud_death")->visible = false;   // its binding says hidden

    EXPECT_TRUE(Phyxel::UI::applyModalOverlays(ui));
    EXPECT_FALSE(ui.getScreen("lab_bar")->visible) << "hidden while the modal is up";

    ui.getScreen("hud_inventory")->visible = false;   // the inventory closes
    EXPECT_FALSE(Phyxel::UI::applyModalOverlays(ui));
    EXPECT_TRUE(ui.getScreen("lab_bar")->visible) << "an ungated panel comes back with the modal gone";
    EXPECT_FALSE(ui.getScreen("hud_death")->visible) << "a gated panel stays what its binding says";

    ui.setHudHidden(true, {});                       // set_hud_visible false, then true
    Phyxel::UI::applyModalOverlays(ui);
    EXPECT_FALSE(ui.getScreen("lab_bar")->visible);
    ui.setHudHidden(false, {});
    Phyxel::UI::applyModalOverlays(ui);
    EXPECT_TRUE(ui.getScreen("lab_bar")->visible) << "and after a hidden HUD is shown again";
}

// Feedback 2026-12-19 (EndarSpire2): play_video from a dialogue node never showed - the modal dialogue box hid
// every other HUD root, the full-screen video (layer 100) and its captions (110) included. A modal hides only the
// non-modal roots at or below its own layer.
TEST(HudModalOverlay, ScreensLayeredAboveTheModalStayVisible) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    auto dialogue = std::make_unique<Phyxel::UI::UIPanel>(); dialogue->modal = true;
    ui.addScreen("hud_dialogue", std::move(dialogue));
    ui.addScreen("hud_health", std::make_unique<Phyxel::UI::UIPanel>());
    auto video = std::make_unique<Phyxel::UI::UIPanel>(); video->layer = 100;
    ui.addScreen("hud_video", std::move(video));
    auto caption = std::make_unique<Phyxel::UI::UIPanel>(); caption->layer = 110;
    ui.addScreen("hud_subtitle", std::move(caption));
    for (const char* n : {"hud_dialogue", "hud_health", "hud_video", "hud_subtitle"}) ui.showScreen(n);

    EXPECT_TRUE(Phyxel::UI::applyModalOverlays(ui));
    EXPECT_FALSE(ui.getScreen("hud_health")->visible) << "a same-layer HUD root still hides under the modal";
    EXPECT_TRUE(ui.getScreen("hud_video")->visible) << "the video draws over the dialogue";
    EXPECT_TRUE(ui.getScreen("hud_subtitle")->visible) << "captions draw over the video";
}

// Feedback 2026-12-31 (EndarSpire2): the escape movie played from a dialogue choice never showed - a skipped opening
// movie's on_complete had hidden the gameplay HUD (set_hud_visible false), and the non-modal movie screen went with
// it, leaving the dialogue line on the world. The movie is a full-screen modal: hiding the HUD leaves it, and every
// HUD screen under it (the modal dialogue box included) hides; captions above it stay.
TEST(HudModalOverlay, AFullScreenModalMovieSurvivesAHiddenHudAndCoversTheDialogue) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    auto dialogue = std::make_unique<Phyxel::UI::UIPanel>(); dialogue->modal = true;
    ui.addScreen("hud_dialogue", std::move(dialogue));
    ui.addScreen("hud_health", std::make_unique<Phyxel::UI::UIPanel>());
    auto video = std::make_unique<Phyxel::UI::UIPanel>(); video->layer = 100; video->modal = true; video->fillScreen = true;
    ui.addScreen("hud_video", std::move(video));
    auto caption = std::make_unique<Phyxel::UI::UIPanel>(); caption->layer = 110;
    ui.addScreen("hud_subtitle", std::move(caption));
    for (const char* n : {"hud_dialogue", "hud_health", "hud_video", "hud_subtitle"}) ui.showScreen(n);
    ui.setHudHidden(true, {"hud_subtitle"});

    EXPECT_TRUE(Phyxel::UI::applyModalOverlays(ui));
    EXPECT_TRUE(ui.getScreen("hud_video")->visible) << "a hidden HUD never hides the movie";
    EXPECT_FALSE(ui.getScreen("hud_dialogue")->visible) << "the movie covers the dialogue box under it";
    EXPECT_FALSE(ui.getScreen("hud_health")->visible);
    EXPECT_TRUE(ui.getScreen("hud_subtitle")->visible) << "captions draw over the movie";
}

TEST(HudModalOverlay, TheShippedMovieScreenIsAFullScreenModal) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    Phyxel::UI::loadHudInto(ui, nullptr);
    auto* v = ui.getScreen("hud_video");
    ASSERT_NE(v, nullptr);
    EXPECT_TRUE(v->modal);
    EXPECT_TRUE(v->fillScreen);
}

// EndarSpire2 2026-12-31: "[E] Close Footlocker" drew over the party-select screen. A full-window game screen hides
// world labels (it is not a modal: the HUD under it is the screen's own business); an always-on menu panel does not.
TEST(HudModalOverlay, AFullWindowGameScreenHidesWorldLabelsButAPlainMenuPanelDoesNot) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    auto overlay = std::make_unique<Phyxel::UI::UIPanel>(); overlay->overlayScreen = true;
    ui.addScreen("party_select:main", std::move(overlay));
    ui.addScreen("questlog:main", std::make_unique<Phyxel::UI::UIPanel>());   // a project's always-on menu panel
    ui.showScreen("questlog:main");
    EXPECT_FALSE(Phyxel::UI::applyModalOverlays(ui));
    EXPECT_FALSE(ui.worldLabelsSuppressed()) << "an always-on project menu panel keeps world prompts";

    ui.showScreen("party_select:main");
    EXPECT_FALSE(Phyxel::UI::applyModalOverlays(ui)) << "an overlay is not a modal";
    EXPECT_TRUE(ui.worldLabelsSuppressed()) << "no world prompt draws over party selection";

    ui.hideScreen("party_select:main");
    Phyxel::UI::applyModalOverlays(ui);
    EXPECT_FALSE(ui.worldLabelsSuppressed()) << "released once the screen closes";
}

TEST(HudModalOverlay, WithNoModalVisibleNothingChangesAndLabelsAreAllowed) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    auto journal = std::make_unique<Phyxel::UI::UIPanel>(); journal->modal = true; journal->visible = false;
    ui.addScreen("hud_journal", std::move(journal));
    ui.addScreen("hud_health", std::make_unique<Phyxel::UI::UIPanel>());
    ui.showScreen("hud_health");
    ui.setWorldLabelsSuppressed(true);   // left over from a frame with the modal up
    EXPECT_FALSE(Phyxel::UI::applyModalOverlays(ui));
    EXPECT_TRUE(ui.getScreen("hud_health")->visible) << "no modal: the HUD is left as its own gates set it";
    EXPECT_FALSE(ui.worldLabelsSuppressed()) << "the suppression is per frame, released when no modal is up";
}

TEST(HudModalOverlay, TheModalFlagComesFromTheHudJson) {
    const auto j = nlohmann::json::parse(R"({"id":"hud_journal","modal":true,"size":[760,480]})");
    auto p = Phyxel::UI::MenuDefinition::buildFromJson(j);
    ASSERT_NE(p, nullptr);
    EXPECT_TRUE(p->modal);
    const auto k = nlohmann::json::parse(R"({"id":"hud_health","size":[340,60]})");
    EXPECT_FALSE(Phyxel::UI::MenuDefinition::buildFromJson(k)->modal) << "default off";
}


// G-183: a label with maxLines shows the LAST lines (a transcript wants its tail) and measures
// that many - the AI conversation history used to grow without bound and push the input field
// out of its fixed-size panel.
TEST(UILabelMaxLines, TailLinesKeepsTheLastNLinesAndZeroMeansAll) {
    using L = Phyxel::UI::UILabel;
    const std::string five = "a\nb\nc\nd\ne";
    EXPECT_EQ(L::tailLines(five, 0), five);
    EXPECT_EQ(L::tailLines(five, 9), five) << "fewer lines than the cap: unchanged";
    EXPECT_EQ(L::tailLines(five, 2), "d\ne");
    EXPECT_EQ(L::tailLines(five, 1), "e");
    EXPECT_EQ(L::tailLines("single", 1), "single");
}


// G-183: visibleWhen expressions. Fail-closed on a missing provider or a malformed expression.
TEST(HudVisibleWhen, AndTermsAllMustHoldAndEachMayBeNegated) {
    Phyxel::UI::HudDataContext ctx;
    ctx.setFloat("a", [] { return 1.0f; });
    ctx.setFloat("b", [] { return 0.0f; });
    using Phyxel::UI::evalVisibleWhen;
    EXPECT_TRUE (evalVisibleWhen("a", ctx));
    EXPECT_FALSE(evalVisibleWhen("!a", ctx));
    EXPECT_TRUE (evalVisibleWhen("a && !b", ctx));
    EXPECT_FALSE(evalVisibleWhen("a && b", ctx));
    EXPECT_TRUE (evalVisibleWhen("  a   &&   !b  ", ctx)) << "whitespace is fine";
    EXPECT_FALSE(evalVisibleWhen("a && missing", ctx)) << "no provider: hidden";
    EXPECT_FALSE(evalVisibleWhen("a && !missing", ctx)) << "no provider, negated: still hidden";
    EXPECT_FALSE(evalVisibleWhen("a &&", ctx)) << "malformed: hidden";
    const auto keys = Phyxel::UI::visibleWhenKeys("journal.visible && !dialogue.active && !dialogue.aiActive");
    ASSERT_EQ(keys.size(), 3u);
    EXPECT_EQ(keys[0], "journal.visible"); EXPECT_EQ(keys[1], "dialogue.active"); EXPECT_EQ(keys[2], "dialogue.aiActive");
}


// ---- G-184: text fit. The lint judges strings with the renderer's own metrics. ------------
// Headless BitmapFont: 8 px glyphs, so 16 px per character at scale 2.
TEST(UILayoutTest, TextWiderThanItsBoxIsReportedOnlyWhenTheRendererWouldNotWrapIt) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    auto root = std::make_unique<Phyxel::UI::UIPanel>();
    root->id = "screen"; root->size = {1280.0f, 720.0f}; root->freeLayout = true;
    auto l = std::make_unique<Phyxel::UI::UILabel>();
    l->id = "cs_hp_v"; l->text = "Hit Points 340 out of 340";   // 25 chars = 400 px, no word over 96 px
    l->position = {440.0f, 196.0f}; l->size = {150.0f, 26.0f};    // no wrapWidth: ONE line
    Phyxel::UI::UILabel* lp = l.get();
    root->addChild(std::move(l));
    EXPECT_FLOAT_EQ(lp->measureTextWidth(&font, th), 400.0f) << "unwrapped: the whole line";
    auto defects = Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th);
    ASSERT_EQ(defects.size(), 1u) << (defects.empty() ? "" : defects[0].message);
    EXPECT_EQ(defects[0].kind, "text_overflow");
    EXPECT_EQ(defects[0].panel, "cs_hp_v");
    EXPECT_NEAR(defects[0].amount, 400.0f - 150.0f, 0.5f);
    // the same label wrapped to its box: every drawn line fits, nothing to report
    lp->wrapWidth = 150.0f;
    EXPECT_LE(lp->measureTextWidth(&font, th), 150.0f);
    EXPECT_TRUE(Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th).empty());
}

TEST(UILayoutTest, TwoStringsOnTheSameGroundAreReportedWithTheirNames) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    auto root = std::make_unique<Phyxel::UI::UIPanel>();
    root->id = "screen"; root->size = {1280.0f, 720.0f}; root->freeLayout = true;
    auto a = std::make_unique<Phyxel::UI::UILabel>();
    a->id = "cs_sv_con"; a->text = "Constitution"; a->position = {90.0f, 480.0f}; a->size = {190.0f, 26.0f};   // 192 px: 90..282
    auto b = std::make_unique<Phyxel::UI::UILabel>();
    b->text = "+11 *"; b->align = Phyxel::UI::UILabel::HAlign::Right;                                      // 80 px, ends at 300: 220..300
    b->position = {300.0f, 480.0f}; b->size = {150.0f, 26.0f};
    root->addChild(std::move(a)); root->addChild(std::move(b));
    const auto defects = Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th);
    bool overlap = false, overflow = false;
    for (const auto& d : defects) {
        if (d.kind == "text_overlap") {
            overlap = true;
            EXPECT_EQ(d.panel, "cs_sv_con");
            EXPECT_EQ(d.other, "\"+11 *\"") << "an unnamed widget is named by its text";
            EXPECT_NEAR(d.amount, std::min(62.0f, font.lineHeight(2.0f)), 0.5f);   // 282-220 = 62 px across, a full line down
        }
        if (d.kind == "text_overflow") overflow = true;   // "Constitution" is 2 px wider than 190
    }
    EXPECT_TRUE(overlap) << defects.size() << " defects, no text_overlap";
    EXPECT_TRUE(overflow);
    // a string running into a neighbouring button's frame is the same defect
    auto root2 = std::make_unique<Phyxel::UI::UIPanel>();
    root2->id = "screen"; root2->size = {1280.0f, 720.0f}; root2->freeLayout = true;
    auto l = std::make_unique<Phyxel::UI::UILabel>();
    l->id = "lbl_ToggleCharacter"; l->text = "Character Sheet Toggle"; l->position = {160.0f, 150.0f}; l->size = {240.0f, 30.0f};  // 352 px: 160..512
    auto btn = std::make_unique<Phyxel::UI::UIButton>();
    btn->id = "kb_ToggleCharacter"; btn->text = "C"; btn->position = {410.0f, 146.0f}; btn->size = {210.0f, 34.0f};
    root2->addChild(std::move(l)); root2->addChild(std::move(btn));
    bool runsInto = false;
    for (const auto& d : Phyxel::UI::lintLayout({root2.get()}, {1280.0f, 720.0f}, &font, th))
        if (d.kind == "text_overlap" && d.panel == "lbl_ToggleCharacter" && d.other == "kb_ToggleCharacter") runsInto = true;
    EXPECT_TRUE(runsInto);
}

TEST(UILayoutTest, AnIconButtonIsJudgedByItsIconNotItsLabel) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    auto root = std::make_unique<Phyxel::UI::UIPanel>();
    root->id = "hud_action_bar"; root->size = {760.0f, 76.0f};
    auto slot = std::make_unique<Phyxel::UI::UIButton>();
    slot->id = "slot"; slot->text = "Mass Healing Word (3)"; slot->size = {52.0f, 52.0f};
    slot->iconPath = "resources/ui/icons/spells/mass_healing_word.png";   // exists (run from the repo root)
    Phyxel::UI::UIButton* sp = slot.get();
    root->addChild(std::move(slot));
    ASSERT_TRUE(std::filesystem::exists(sp->iconPath)) << "run from the repo root";
    EXPECT_TRUE(Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th).empty())
        << "the icon draws; the label is the tooltip's business";
    // a missing PNG falls back to the label (UIButton::render), which then has to fit - it does not
    sp->iconPath = "resources/ui/icons/spells/no_such_spell.png";
    const auto defects = Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th);
    ASSERT_EQ(defects.size(), 1u);
    EXPECT_EQ(defects[0].kind, "text_overflow");
    EXPECT_EQ(defects[0].panel, "slot");
}

TEST(UILayoutTest, AFixedRowThatCannotHoldItsWrappedTextIsReported) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    // the shipped party row as it was: a 40 px row panel holding a 230 px label whose text is 320 px
    auto root = std::make_unique<Phyxel::UI::UIPanel>();
    root->id = "hud_party"; root->size = {260.0f, 140.0f};
    auto row = std::make_unique<Phyxel::UI::UIPanel>();
    row->id = "member"; row->size = {236.0f, 40.0f}; row->showBackground = false;
    auto l = std::make_unique<Phyxel::UI::UILabel>();
    l->id = "member_row"; l->text = "Old Moll   340 / 340"; l->size = {230.0f, 20.0f}; l->wrapWidth = 230.0f;   // 2 lines
    row->addChild(std::move(l));
    Phyxel::UI::UIPanel* rp = row.get();
    root->addChild(std::move(row));
    auto defects = Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th);
    bool found = false;
    for (const auto& d : defects) if (d.kind == "content_overflow" && d.panel == "member") { found = true; EXPECT_GT(d.amount, 20.0f); }
    EXPECT_TRUE(found) << defects.size() << " defects, no content_overflow";
    // wide enough for one line: nothing to report
    rp->size.x = 336.0f;
    for (auto& c : rp->children) { c->size.x = 330.0f; static_cast<Phyxel::UI::UILabel*>(c.get())->wrapWidth = 330.0f; }
    for (const auto& d : Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th))
        EXPECT_NE(d.kind, "content_overflow") << d.message;
}

// The journal's quest rows: a repeater whose row template says "autoSize": true. That flag was
// inert (nothing resized repeater rows), so the auditor's row still drew 134 px into 108 px and
// the lint had exempted autoSize rows from the content rule - an escape hatch. Now the auto-size
// pass sizes repeater rows (as the renderer's per-frame pass does) and the rule applies to them.
TEST(UILayoutTest, AutoSizeRepeaterRowsAreReallyResizedToTheirWrappedText) {
    Phyxel::UI::BitmapFont font;
    const auto th = testTheme();
    auto root = std::make_unique<Phyxel::UI::UIPanel>();
    root->id = "hud_journal"; root->size = {760.0f, 480.0f}; root->scrollable = true;
    auto rep = std::make_unique<Phyxel::UI::UIRepeater>();
    rep->id = "journal_main"; rep->size = {720.0f, 108.0f}; rep->itemSpacing = 2.0f;
    for (int i = 0; i < 2; ++i) {
        auto row = std::make_unique<Phyxel::UI::UIPanel>();
        row->id = "quest_" + std::to_string(i); row->size = {716.0f, 108.0f}; row->showBackground = false; row->autoHeight = true;
        auto t = std::make_unique<Phyxel::UI::UILabel>();
        t->id = "title"; t->text = "Speak with Reeve Aldric about the missing children and the barrow beneath the hill";  // 82 chars: 2 lines at 700
        t->size = {700.0f, 64.0f}; t->wrapWidth = 700.0f;
        auto d = std::make_unique<Phyxel::UI::UILabel>();
        d->id = "detail"; d->text = "The Reeve holds court at the town hall; the tracks lead north past Hollin Farm and on";  // 2 lines at 700
        d->size = {700.0f, 28.0f}; d->wrapWidth = 700.0f;
        row->addChild(std::move(t)); row->addChild(std::move(d));
        rep->generated.push_back(std::move(row));
    }
    Phyxel::UI::UIRepeater* rpt = rep.get();
    root->addChild(std::move(rep));
    const float line = font.lineHeight(2.0f);
    const float content = th.padding * 2.0f + 2.0f * line + th.itemSpacing + 2.0f * line;   // both labels wrap to 2 lines
    auto defects = Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th);
    for (const auto& d : defects) EXPECT_NE(d.kind, "content_overflow") << d.message;
    for (const auto& row : rpt->generated)
        EXPECT_NEAR(row->size.y, content, 0.5f) << "the auto-size pass resized the row to its content";
    // the same rows with the flag off, at their authored 108 px: the rule reports them
    for (auto& row : rpt->generated) { static_cast<Phyxel::UI::UIPanel*>(row.get())->autoHeight = false; row->size.y = 108.0f; }
    int flagged = 0;
    for (const auto& d : Phyxel::UI::lintLayout({root.get()}, {1280.0f, 720.0f}, &font, th))
        if (d.kind == "content_overflow") { ++flagged; EXPECT_NEAR(d.amount, content - th.padding - 108.0f, 0.5f); }
    EXPECT_EQ(flagged, 2);
}


// G-184: the metrics-only TTF load must measure with the TTF's advances, not the 8 px bitmap
// grid. Until this test the headless gate read 16 px/char where the shipped font draws 14.6 -
// the gate was 10% pessimistic about every width and its "real font" claim (G-183) was wrong.
TEST(UILayoutTest, AMetricsOnlyTtfLoadMeasuresWithTheRealAdvances) {
    Phyxel::UI::BitmapFont bitmap;   // never initialised: the 8x16 fallback
    Phyxel::UI::BitmapFont ttf;
    ASSERT_TRUE(ttf.initializeTTF(nullptr, "resources/fonts/JetBrainsMonoNerdFontMono-Regular.ttf", 48.0f)) << "run from the repo root";
    const float grid = bitmap.measureText("NumpadDivide", 2.0f);   // 12 * 16 = 192
    const float real = ttf.measureText("NumpadDivide", 2.0f);
    EXPECT_FLOAT_EQ(grid, 192.0f);
    EXPECT_NEAR(real, 175.0f, 2.0f) << "JetBrains Mono: 0.6 em advance on a 32 px line at scale 2 (the shipped exe measured 175)";
    EXPECT_FLOAT_EQ(ttf.lineHeight(2.0f), bitmap.lineHeight(2.0f)) << "the line is normalised to GLYPH_H either way";
}


// ---- G-116: the narrative card. ------------------------------------------------------------
#include "ui/GameScreen.h"
TEST(NarrativeCard, TheStateIsPausedAndMouseFree) {
    EXPECT_FALSE(Phyxel::UI::isGameRunning(Phyxel::UI::ScreenState::Narrative));
    EXPECT_TRUE(Phyxel::UI::isMouseFree(Phyxel::UI::ScreenState::Narrative));
}

// The shipped narrative screen: its tokens resolve, and its button's "continue" action fires
// MenuActions::onContinue (red before the action type existed: onClick stayed empty).
TEST(NarrativeCard, TheContinueButtonFiresOnContinueAndTheTokensResolve) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    int fired = 0;
    Phyxel::UI::MenuActions actions;
    actions.onContinue = [&] { ++fired; };
    actions.onResolveVariable = [](const std::string& t) -> std::optional<std::string> {
        if (t == "narrative.title")  return std::string("Ravenmere");
        if (t == "narrative.text")   return std::string("Three children have vanished.\n\nYou are a cleric.");
        if (t == "narrative.button") return std::string("Begin");
        return std::nullopt;
    };
    Phyxel::UI::loadGameScreenInto(ui, "narrative", actions);   // resources/ui/narrative_screen.json (repo root)
    Phyxel::UI::UIPanel* main = ui.getScreen("narrative:main");
    ASSERT_NE(main, nullptr) << "run from the repo root";
    Phyxel::UI::UIButton* btn = nullptr;
    Phyxel::UI::UILabel* title = nullptr;
    Phyxel::UI::UILabel* body = nullptr;
    for (auto& c : main->children) {
        if (c->id == "narrative_continue") btn = dynamic_cast<Phyxel::UI::UIButton*>(c.get());
        if (c->id == "narrative_title")    title = dynamic_cast<Phyxel::UI::UILabel*>(c.get());
        if (c->id == "narrative_body")     // the text lives in the scrollable box
            if (auto* box = dynamic_cast<Phyxel::UI::UIPanel*>(c.get()))
                for (auto& t : box->children)
                    if (t->id == "narrative_text") body = dynamic_cast<Phyxel::UI::UILabel*>(t.get());
    }
    ASSERT_NE(btn, nullptr); ASSERT_NE(title, nullptr); ASSERT_NE(body, nullptr);
    EXPECT_EQ(title->text, "Ravenmere");
    EXPECT_EQ(btn->text, "Begin");
    EXPECT_NE(body->text.find("You are a cleric."), std::string::npos);
    ASSERT_TRUE(static_cast<bool>(btn->onClick)) << "the 'continue' action wired nothing";
    btn->onClick();
    EXPECT_EQ(fired, 1);
}

// G-116 follow-up (user: "if a dev wants to add more text then the default should be a text window
// that can scroll"): the card's text lives in a scrollable box. Long text overflows the box (so the
// wheel and the keys have something to scroll) instead of running off the screen; short text fits.
TEST(NarrativeCard, TheTextSitsInAScrollableBoxThatHoldsAnyLength) {
    Phyxel::UI::BitmapFont font;   // headless 8x16 glyphs
    Phyxel::UI::UITheme th;
    auto load = [&](const std::string& body) {
        auto ui = std::make_unique<Phyxel::UI::UISystem>(nullptr, 1280, 720);
        Phyxel::UI::MenuActions a;
        a.onResolveVariable = [body](const std::string& t) -> std::optional<std::string> {
            if (t == "narrative.text") return body;
            if (t == "narrative.title" || t == "narrative.button") return std::string("x");
            return std::nullopt;
        };
        Phyxel::UI::loadGameScreenInto(*ui, "narrative", a);
        return ui;
    };
    auto findBody = [](Phyxel::UI::UISystem& ui) -> Phyxel::UI::UIPanel* {
        Phyxel::UI::UIPanel* main = ui.getScreen("narrative:main");
        if (!main) return nullptr;
        for (auto& c : main->children) if (c->id == "narrative_body") return dynamic_cast<Phyxel::UI::UIPanel*>(c.get());
        return nullptr;
    };
    std::string longText;
    while (longText.size() < 3000) longText += "The seal on the Hollow Barrow broke the night the first child went missing. ";
    auto ui = load(longText);
    auto* body = findBody(*ui);
    ASSERT_NE(body, nullptr) << "the text is not inside the scrollable 'narrative_body' panel (run from the repo root)";
    EXPECT_TRUE(body->scrollable);
    EXPECT_TRUE(body->clipChildren);
    const float h = body->measureContentHeight(&font, th);
    EXPECT_GT(h, body->size.y * 2.0f) << "3,000 chars must be taller than the box - that is what scrolls";
    auto ui2 = load("Three children have vanished.");
    auto* body2 = findBody(*ui2);
    ASSERT_NE(body2, nullptr);
    EXPECT_LT(body2->measureContentHeight(&font, th), body2->size.y) << "short text fits: nothing to scroll";
}

// The menu element tools (get/set/add/remove_menu_element, open/close_menu_submenu) act on the live
// menu on the UISystem. They used to act on the retired ImGui GameMenuRenderer, which never held a
// layout, so every call failed with "no menu" while a menu was on screen.
TEST(MenuElementTools, ActOnTheMenuLoadedIntoTheUISystem) {
    namespace UI = Phyxel::UI;
    UI::UISystem ui(nullptr, 1280, 720);
    EXPECT_FALSE(UI::menuLoaded(ui));
    EXPECT_EQ(UI::setMenuElement(ui, "title", {{"text", "x"}}), "no menu is loaded");

    const nlohmann::json layout = {
        {"start_panel", "main"},
        {"panels", {
            {"main", {{"children", nlohmann::json::array({
                {{"type", "label"}, {"id", "title"}, {"text", "Hello"}, {"position", {10, 10}}},
                {{"type", "button"}, {"id", "play"}, {"text", "Play"}, {"position", {10, 60}}}})}}},
            {"options", {{"children", nlohmann::json::array({
                {{"type", "label"}, {"id", "opt_title"}, {"text", "Options"}}})}}}}}};
    UI::loadMenuInto(ui, layout, UI::MenuActions{});
    ASSERT_TRUE(UI::menuLoaded(ui));

    const auto info = UI::menuElementInfo(ui, "title");
    ASSERT_FALSE(info.is_null());
    EXPECT_EQ(info["type"], "label");
    EXPECT_EQ(info["panel"], "main");
    EXPECT_EQ(info["text"], "Hello");
    EXPECT_TRUE(UI::menuElementInfo(ui, "nope").is_null());

    EXPECT_EQ(UI::setMenuElement(ui, "title", {{"text", "Changed"}, {"visible", false}, {"color", {1, 0, 0, 1}}}), "");
    const auto after = UI::menuElementInfo(ui, "title");
    EXPECT_EQ(after["text"], "Changed");
    EXPECT_EQ(after["visible"], false);
    EXPECT_FLOAT_EQ(after["color"][0].get<float>(), 1.0f);
    EXPECT_NE(UI::setMenuElement(ui, "nope", {{"text", "x"}}), "") << "an unknown element is refused";
    EXPECT_NE(UI::setMenuElement(ui, "title", {{"color", {1, 0}}}), "") << "a short colour is refused";

    EXPECT_EQ(UI::addMenuElement(ui, "main", {{"type", "label"}, {"id", "added"}, {"text", "New"}}), "");
    EXPECT_EQ(UI::menuElementInfo(ui, "added")["text"], "New");
    EXPECT_NE(UI::addMenuElement(ui, "main", {{"type", "label"}, {"id", "added"}}), "") << "duplicate id refused";
    EXPECT_NE(UI::addMenuElement(ui, "missing_panel", {{"type", "label"}, {"id", "x"}}), "");
    EXPECT_EQ(UI::removeMenuElement(ui, "added"), "");
    EXPECT_TRUE(UI::menuElementInfo(ui, "added").is_null());
    EXPECT_NE(UI::removeMenuElement(ui, "added"), "") << "removing twice is refused";

    EXPECT_EQ(UI::openMenuSubmenu(ui, "options"), "");
    EXPECT_TRUE(ui.isScreenVisible("menu:options"));
    EXPECT_FALSE(ui.isScreenVisible("menu:main"));
    EXPECT_NE(UI::openMenuSubmenu(ui, "missing_panel"), "");
    EXPECT_TRUE(UI::closeMenuSubmenu(ui));
    EXPECT_TRUE(ui.isScreenVisible("menu:main"));
    EXPECT_FALSE(UI::closeMenuSubmenu(ui)) << "already at the start panel";

    UI::unloadMenuFrom(ui);
    EXPECT_FALSE(UI::menuLoaded(ui));
}

// set_hud_visible (EndarSpire2 2026-12-27): a cutscene hides the whole gameplay HUD and the world labels; captions
// (the default keep) and modal windows stay; showing it again is exact because nothing is saved - each panel's own
// visibility decides again.
TEST(HudModalOverlay, HiddenHudHidesEveryNonModalHudPanelButKeepsCaptionsModalsAndMenus) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    auto card = std::make_unique<Phyxel::UI::UIPanel>(); card->modal = true; card->layer = 50;
    ui.addScreen("hud_tutorial", std::move(card));
    for (const char* n : {"hud_health", "hud_compass", "hud_objectives", "hud_subtitle"})
        ui.addScreen(n, std::make_unique<Phyxel::UI::UIPanel>());
    ui.addScreen("settings:main", std::make_unique<Phyxel::UI::UIPanel>());
    auto showAll = [&] {
        for (const char* n : {"hud_health", "hud_compass", "hud_objectives", "hud_subtitle", "settings:main"}) {
            ui.showScreen(n);
            ui.getScreen(n)->visible = true;   // what each panel's visibleWhen would say this frame
        }
    };
    std::string err;
    ASSERT_TRUE(Phyxel::Core::HostActions::setHudVisible({{"visible", false}}, &ui, &err)) << err;
    showAll();
    EXPECT_TRUE(Phyxel::UI::applyModalOverlays(ui));
    for (const char* n : {"hud_health", "hud_compass", "hud_objectives"}) EXPECT_FALSE(ui.getScreen(n)->visible) << n;
    EXPECT_TRUE(ui.getScreen("hud_subtitle")->visible) << "captions stay by default";
    EXPECT_TRUE(ui.getScreen("settings:main")->visible);
    EXPECT_TRUE(ui.worldLabelsSuppressed());

    ASSERT_TRUE(Phyxel::Core::HostActions::setHudVisible({{"visible", true}}, &ui, &err)) << err;
    showAll();
    EXPECT_FALSE(Phyxel::UI::applyModalOverlays(ui));
    for (const char* n : {"hud_health", "hud_compass", "hud_objectives", "hud_subtitle"}) EXPECT_TRUE(ui.getScreen(n)->visible) << n;
    EXPECT_FALSE(ui.worldLabelsSuppressed());

    EXPECT_FALSE(Phyxel::Core::HostActions::setHudVisible({{"visible", false}, {"keep", {"hud_nope"}}}, &ui, &err));
    EXPECT_NE(err.find("hud_nope"), std::string::npos) << err;
    EXPECT_FALSE(Phyxel::Core::HostActions::setHudVisible({{"visible", "no"}}, &ui, &err));
}

// Feedback 2026-12-30 (EndarSpire2): a HUD button authored with the menu-scene colour names (color = fill,
// colorHover, textColor) kept the theme grey. Both schemes are now read; the old HUD meaning (color = caption, bg /
// bgHover = fill) stays for buttons without a text colour key. colorPressed is the click fill.
TEST(UIWidgetTest, HudButtonsReadEitherColourScheme) {
    const auto menuNames = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"button","id":"loot_row","text":"Take","size":[534,54],
        "color":[0.015,0.035,0.055,0.92],"colorHover":[0.04,0.22,0.3,1.0],"colorPressed":[0.5,0.1,0.1,1.0],
        "textColor":[0.95,1.0,0.95,1.0]})"));
    ASSERT_NE(menuNames, nullptr);
    const auto* a = static_cast<const Phyxel::UI::UIButton*>(menuNames.get());
    EXPECT_FLOAT_EQ(a->customBg.r, 0.015f);   EXPECT_FLOAT_EQ(a->customBg.a, 0.92f);
    EXPECT_FLOAT_EQ(a->customBgHover.g, 0.22f);
    EXPECT_FLOAT_EQ(a->customBgPressed.r, 0.5f);
    EXPECT_FLOAT_EQ(a->customColor.r, 0.95f);

    const auto hudNames = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"button","id":"old","text":"Old","color":[1,0,0,1],"bg":[0,0,1,1],"bgHover":[0,1,0,1]})"));
    const auto* b = static_cast<const Phyxel::UI::UIButton*>(hudNames.get());
    EXPECT_FLOAT_EQ(b->customColor.r, 1.0f) << "without a text colour key, color stays the caption";
    EXPECT_FLOAT_EQ(b->customBg.b, 1.0f);
    EXPECT_FLOAT_EQ(b->customBgHover.g, 1.0f);
}

TEST(UIWidgetTest, AClickShowsThePressedFillBriefly) {
    Phyxel::UI::UIButton btn;
    btn.size = {100, 30};
    btn.onClick = [] {};
    EXPECT_EQ(btn.pressedFrames, 0);
    Phyxel::UI::UITheme theme;
    EXPECT_TRUE(btn.handleClick({10, 10}, {0, 0}, theme));
    EXPECT_GT(btn.pressedFrames, 0);
}

// Feedback EndarSpire2 2026-12-30 (retest): authored colours on a REPEATER's row buttons (hud_loot_container) still
// drew theme grey: the row binding reset every row's fill to "unset" each frame unless the row was armed.
TEST(UIActionBarTest, RepeaterRowsKeepTheirAuthoredColours) {
    const auto rep = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"repeater","id":"loot_items","bind":"loot.rows","size":[534,200],
        "item":{"type":"button","id":"loot_row","bind":"item.label","actionBind":"loot.take","size":[534,54],
                "color":[0.015,0.035,0.055,0.92],"colorHover":[0.04,0.22,0.3,1.0],"textColor":[0.95,1.0,0.95,1.0]}})"));
    ASSERT_NE(rep, nullptr);
    Phyxel::UI::HudDataContext ctx;
    ctx.setList("loot.rows", [] {
        std::vector<Phyxel::UI::HudRecord> rows;
        Phyxel::UI::HudRecord a; a.texts["label"] = "Spike"; rows.push_back(a);
        Phyxel::UI::HudRecord b; b.texts["label"] = "Armed"; b.floats["armed"] = 1.0f; rows.push_back(b);
        return rows;
    });
    for (int frame = 0; frame < 3; ++frame) Phyxel::UI::applyHudBindings(rep.get(), ctx);   // every frame rebinds
    auto* r = static_cast<Phyxel::UI::UIRepeater*>(rep.get());
    ASSERT_EQ(r->generated.size(), 2u);
    auto* b0 = dynamic_cast<Phyxel::UI::UIButton*>(r->generated[0].get());
    auto* b1 = dynamic_cast<Phyxel::UI::UIButton*>(r->generated[1].get());
    ASSERT_NE(b0, nullptr); ASSERT_NE(b1, nullptr);
    EXPECT_FLOAT_EQ(b0->customBg.r, 0.015f) << "the authored fill survives the row binding";
    EXPECT_FLOAT_EQ(b0->customBg.a, 0.92f);
    EXPECT_FLOAT_EQ(b0->customBgHover.g, 0.22f);
    EXPECT_FLOAT_EQ(b0->customColor.r, 0.95f);
    EXPECT_FLOAT_EQ(b1->customBg.r, 0.85f) << "an armed row still glows";
}

// Image-skinned / nine-slice / transparent buttons (feedback EndarSpire2 2026-12-30).
TEST(UIButtonSkinTest, ButtonsReadSkinsSliceAndTransparency) {
    auto w = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"button","id":"slot","size":[64,64],
        "skin":{"normal":"ui/slot.png","hover":"ui/slot_hot.png","disabled":"ui/slot_off.png"},
        "skinSlice":[6,6,6,6]})"));
    auto* b = dynamic_cast<Phyxel::UI::UIButton*>(w.get());
    ASSERT_NE(b, nullptr);
    EXPECT_EQ(b->skin[0], "ui/slot.png");
    EXPECT_EQ(b->skin[1], "ui/slot_hot.png");
    EXPECT_EQ(b->skin[2], "") << "no pressed image: the normal one is drawn darker";
    EXPECT_EQ(b->skin[3], "ui/slot_off.png");
    EXPECT_FLOAT_EQ(b->skinSlice.x, 6.0f);
    EXPECT_FALSE(b->transparent);
    EXPECT_EQ(b->backgroundState(), 0);
    b->hovered = true;   EXPECT_EQ(b->backgroundState(), 1);
    b->pressedFrames = 3; EXPECT_EQ(b->backgroundState(), 2);
    b->enabled = false;  EXPECT_EQ(b->backgroundState(), 3);

    auto t = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(
        R"({"type":"button","id":"hit","text":"","size":[80,40],"transparent":true,"skin":"ui/x.png"})"));
    auto* tb = dynamic_cast<Phyxel::UI::UIButton*>(t.get());
    ASSERT_NE(tb, nullptr);
    EXPECT_TRUE(tb->transparent);
    EXPECT_EQ(tb->skin[0], "ui/x.png") << "the string form sets the normal state";
}

TEST(UIButtonSkinTest, NineSliceKeepsCornersAndStretchesTheMiddle) {
    using Phyxel::UI::nineSliceQuads;
    // 32x32 source, 8 px borders, drawn into a 200x100 box at (10,20).
    auto q = nineSliceQuads({10, 20}, {200, 100}, {32, 32}, {8, 8, 8, 8});
    ASSERT_EQ(q.size(), 9u);
    EXPECT_FLOAT_EQ(q[0].size.x, 8.0f);  EXPECT_FLOAT_EQ(q[0].size.y, 8.0f);   // top-left corner keeps its px
    EXPECT_FLOAT_EQ(q[0].uvMax.x, 0.25f);
    EXPECT_FLOAT_EQ(q[4].pos.x, 18.0f);  EXPECT_FLOAT_EQ(q[4].size.x, 184.0f); // centre stretches
    EXPECT_FLOAT_EQ(q[4].uvMin.x, 0.25f); EXPECT_FLOAT_EQ(q[4].uvMax.x, 0.75f);
    EXPECT_FLOAT_EQ(q[8].pos.x + q[8].size.x, 210.0f);                       // bottom-right meets the box edge
    EXPECT_FLOAT_EQ(q[8].pos.y + q[8].size.y, 120.0f);
    // Box smaller than the two corners: corners scale down to meet, no negative middle.
    auto s = nineSliceQuads({0, 0}, {10, 10}, {32, 32}, {8, 8, 8, 8});
    float area = 0; for (auto& x : s) { EXPECT_GT(x.size.x, 0.0f); EXPECT_GT(x.size.y, 0.0f); area += x.size.x * x.size.y; }
    EXPECT_FLOAT_EQ(area, 100.0f);
    // No insets: one stretched quad.
    auto one = nineSliceQuads({0, 0}, {50, 20}, {32, 32}, {0, 0, 0, 0});
    ASSERT_EQ(one.size(), 1u);
    EXPECT_FLOAT_EQ(one[0].uvMax.x, 1.0f);
}

// Feedback 2026-12-31 (EndarSpire2): pause -> Main Menu loaded the menu scene while the pause overlay was up; closing
// the overlay re-showed EVERY screen, so every submenu panel came back visible over the start_panel. The overlay now
// restores only what it hid, and leaves the HUD hidden under a menu scene.
TEST(PauseOverlay, ClosingItAfterAMenuSceneLoadedLeavesOnlyTheStartPanel) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    ui.addScreen("hud_health", std::make_unique<Phyxel::UI::UIPanel>());
    ui.showScreen("hud_health");
    Phyxel::UI::MenuActions acts;
    Phyxel::UI::loadPauseMenuInto(ui, acts);
    EXPECT_FALSE(ui.isScreenVisible("hud_health")) << "paused: the HUD hides";

    const nlohmann::json layout = {{"start_panel", "main"},
        {"panels", {{"main", {{"children", nlohmann::json::array()}}}, {"movies", {{"children", nlohmann::json::array()}}},
                    {"options", {{"children", nlohmann::json::array()}}}}}};
    Phyxel::UI::loadMenuInto(ui, layout, acts);   // "Main Menu" from the pause menu
    Phyxel::UI::unloadPauseMenuFrom(ui);          // the pending resume, a frame later

    EXPECT_TRUE(ui.isScreenVisible("menu:main"));
    EXPECT_FALSE(ui.isScreenVisible("menu:movies")) << "a submenu stays hidden";
    EXPECT_FALSE(ui.isScreenVisible("menu:options"));
    EXPECT_FALSE(ui.isScreenVisible("hud_health")) << "the HUD stays hidden under the menu scene";
}

TEST(PauseOverlay, ClosingItInTheWorldBringsTheHudBack) {
    Phyxel::UI::UISystem ui(nullptr, 1280, 720);
    ui.addScreen("hud_health", std::make_unique<Phyxel::UI::UIPanel>());
    ui.showScreen("hud_health");
    ui.addScreen("hud_hidden_before", std::make_unique<Phyxel::UI::UIPanel>());
    ui.hideScreen("hud_hidden_before");
    Phyxel::UI::MenuActions acts;
    Phyxel::UI::loadPauseMenuInto(ui, acts);
    Phyxel::UI::unloadPauseMenuFrom(ui);
    EXPECT_TRUE(ui.isScreenVisible("hud_health"));
    EXPECT_FALSE(ui.isScreenVisible("hud_hidden_before")) << "only what the overlay hid comes back";
}

// Feedback EndarSpire2 2026-12-31: a local minimap. North-up, centred on the player, `radius` metres to the edge.
TEST(UIMinimapTest, PlacesWorldPointsNorthUpAroundThePlayer) {
    Phyxel::UI::UIMinimap m;
    m.size = {100.0f, 100.0f};
    m.radius = 10.0f;
    EXPECT_FALSE(m.toWidget(0.0f, 0.0f).has_value());   // no player yet
    m.havePlayer = true;
    m.px = 50.0f; m.pz = 20.0f;
    auto c = m.toWidget(50.0f, 20.0f);
    ASSERT_TRUE(c.has_value());
    EXPECT_FLOAT_EQ(c->x, 50.0f); EXPECT_FLOAT_EQ(c->y, 50.0f);   // the player is the centre
    auto north = m.toWidget(50.0f, 25.0f);                          // +z = up on screen
    ASSERT_TRUE(north.has_value());
    EXPECT_FLOAT_EQ(north->y, 25.0f);
    auto east = m.toWidget(55.0f, 20.0f);                           // +x = right
    ASSERT_TRUE(east.has_value());
    EXPECT_FLOAT_EQ(east->x, 75.0f);
    EXPECT_FALSE(m.toWidget(61.0f, 20.0f).has_value());             // outside the radius
}

// EndarSpire2 2027-01-02: 19 character previews on HIDDEN menu screens re-rasterised every frame (~117 ms of a 167 ms
// frame in the quarters). A bind now resolves knowing whether its widget is drawn, so costly providers can skip work.
TEST(UILayoutTest, ABindKnowsWhetherItsWidgetIsShown) {
    auto panel = Phyxel::UI::MenuDefinition::buildWidget(nlohmann::json::parse(R"({
        "type":"panel","id":"root","size":[200,200],"children":[
          {"type":"image","id":"open","size":[10,10],"bind":"img.open"},
          {"type":"panel","id":"gated","size":[50,50],"visibleWhen":"gate.on","children":[
            {"type":"image","id":"inner","size":[10,10],"bind":"img.inner"}]},
          {"type":"image","id":"self","size":[10,10],"visibleWhen":"gate.on","bind":"img.self"}]})"));
    ASSERT_NE(panel, nullptr);
    Phyxel::UI::HudDataContext ctx;
    float gate = 0.0f;
    std::map<std::string, bool> seen;
    ctx.setFloat("gate.on", [&] { return gate; });
    for (const char* k : {"img.open", "img.inner", "img.self"})
        ctx.setFloat(k, [&, k] { seen[k] = ctx.bindingShown(); return 1.0f; });

    Phyxel::UI::applyHudBindings(panel.get(), ctx, true);
    EXPECT_TRUE(seen["img.open"]) << "a visible image on a shown screen is drawn";
    EXPECT_FALSE(seen["img.inner"]) << "under a hidden panel it is not";
    EXPECT_FALSE(seen["img.self"]) << "its own visibleWhen off: not drawn";
    EXPECT_TRUE(ctx.bindingShown()) << "the flag is restored after the walk";

    gate = 1.0f;
    Phyxel::UI::applyHudBindings(panel.get(), ctx, true);
    EXPECT_TRUE(seen["img.inner"]);
    EXPECT_TRUE(seen["img.self"]);

    Phyxel::UI::applyHudBindings(panel.get(), ctx, false);
    EXPECT_FALSE(seen["img.open"]) << "a hidden screen draws none of its widgets";
    EXPECT_FALSE(seen["img.inner"]);
    EXPECT_TRUE(ctx.bindingShown());
}
