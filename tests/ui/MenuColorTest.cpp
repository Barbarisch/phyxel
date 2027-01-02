// Menu-scene colours follow the documented schema (MCP add_menu_element / set_menu_element, menu_demo.json):
// a button's "color" is its BACKGROUND, "color_hover" its hover background, "text_color" its caption; a panel's
// "color" is its fill. The UISystem port read a button's "color" as the caption and ignored panel colours, so authored
// backgrounds rendered theme grey (feedback EndarSpire2 2026-12-26).
#include <gtest/gtest.h>
#include "ui/MenuDefinition.h"
#include "ui/UISystem.h"
#include "ui/UIWidget.h"

using namespace Phyxel::UI;

namespace {
nlohmann::json layout() {
    return {{"start_panel", "main"},
            {"panels", {{"main", {
                {"color", {0.015, 0.025, 0.045, 0.98}},
                {"children", nlohmann::json::array({
                    {{"type", "button"}, {"id", "new_game"}, {"text", "NEW GAME"}, {"position", {100, 100}},
                     {"size", {200, 40}}, {"color", {0.055, 0.12, 0.15, 0.98}}, {"color_hover", {0.1, 0.28, 0.32, 1}},
                     {"text_color", {0.9, 0.95, 1.0, 1}}},
                    {{"type", "panel"}, {"id", "frame"}, {"position", {50, 50}}, {"size", {400, 300}},
                     {"color", {0.2, 0.1, 0.05, 0.9}}}})}}}}}};
}
}  // namespace

TEST(MenuColors, AButtonsColorIsItsBackgroundAndTextColorItsCaption) {
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, layout(), MenuActions{});
    const auto j = menuElementInfo(ui, "new_game");
    ASSERT_FALSE(j.is_null());
    EXPECT_NEAR(j["color"][1].get<float>(), 0.12f, 1e-5f) << "background";
    EXPECT_NEAR(j["color_hover"][2].get<float>(), 0.32f, 1e-5f);
    EXPECT_NEAR(j["text_color"][0].get<float>(), 0.9f, 1e-5f);
}

TEST(MenuColors, APanelsColorIsItsFill) {
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, layout(), MenuActions{});
    const auto j = menuElementInfo(ui, "frame");
    ASSERT_FALSE(j.is_null());
    EXPECT_NEAR(j["color"][0].get<float>(), 0.2f, 1e-5f);
}

TEST(MenuColors, SetMenuElementColorChangesTheBackgroundNotTheCaption) {
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, layout(), MenuActions{});
    EXPECT_EQ(setMenuElement(ui, "new_game", {{"color", {0.8, 0.05, 0.05, 1}}}), "");
    const auto j = menuElementInfo(ui, "new_game");
    EXPECT_NEAR(j["color"][0].get<float>(), 0.8f, 1e-5f);
    EXPECT_NEAR(j["text_color"][0].get<float>(), 0.9f, 1e-5f) << "caption unchanged";
    EXPECT_EQ(setMenuElement(ui, "new_game", {{"text_color", {1, 0, 0, 1}}}), "");
    EXPECT_NE(setMenuElement(ui, "frame", {{"color_hover", {1, 0, 0, 1}}}), "") << "panels have no hover colour";
    EXPECT_NE(setMenuElement(ui, "new_game", {{"color", {1, 0}}}), "") << "malformed colour refused";
}

// EndarSpire2 2027-01-01: a transparent source menu highlights its caption, not a box. The menu schema spells the
// caption states text_color_hover / _pressed / _disabled (HUD modules: hoverTextColor...).
TEST(MenuColors, CaptionColoursPerStateTakeTheMenuSchemaNames) {
    nlohmann::json l = layout();
    auto& b = l["panels"]["main"]["children"][0];
    b["transparent"] = true;
    b["text_color_hover"] = {1.0, 0.85, 0.4, 1.0};
    b["text_color_pressed"] = {0.5, 0.5, 0.5};
    b["text_color_disabled"] = {0.2, 0.2, 0.2, 0.6};
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, l, MenuActions{});
    UIButton* btn = nullptr;
    for (const auto& [name, vis] : ui.getScreenList())
        if (auto* s = ui.getScreen(name))
            if (auto* w = s->findChild("new_game")) btn = static_cast<UIButton*>(w);
    ASSERT_NE(btn, nullptr);
    EXPECT_NEAR(btn->hoverTextColor.g, 0.85f, 1e-5f);
    EXPECT_NEAR(btn->pressedTextColor.r, 0.5f, 1e-5f);
    EXPECT_NEAR(btn->pressedTextColor.a, 1.0f, 1e-5f) << "alpha defaults to 1";
    EXPECT_NEAR(btn->disabledTextColor.a, 0.6f, 1e-5f);
}

// EndarSpire2 2027-01-02: closing the loading screen after a menu scene loaded showed every menu panel (and every
// hidden HUD screen), because unloading a data screen re-showed ALL screens. Each namespace now restores exactly the
// screens it hid.
TEST(MenuScreens, ClosingTheLoadingScreenKeepsAMenusOtherPanelsHidden) {
    UISystem ui(nullptr, 1280, 720);
    ui.addScreen("hud_health", std::make_unique<UIPanel>());
    ui.addScreen("hud_off", std::make_unique<UIPanel>());
    ui.showScreen("hud_health");   // screens start hidden
    ui.hideScreen("hud_off");      // hidden for its own reason
    loadGameScreenInto(ui, "loading", MenuActions{});
    EXPECT_FALSE(ui.isScreenVisible("hud_health"));

    nlohmann::json menu = {{"start_panel", "main"},
                           {"panels", {{"main", {{"children", nlohmann::json::array()}}},
                                       {"options", {{"children", nlohmann::json::array()}}},
                                       {"keys", {{"children", nlohmann::json::array()}}}}}};
    loadMenuInto(ui, menu, MenuActions{});   // the menu scene finished loading under the loading screen
    unloadGameScreenFrom(ui, "loading");

    EXPECT_TRUE(ui.isScreenVisible("menu:main"));
    EXPECT_FALSE(ui.isScreenVisible("menu:options"));
    EXPECT_FALSE(ui.isScreenVisible("menu:keys"));
    EXPECT_FALSE(ui.isScreenVisible("hud_health")) << "the menu still hides the HUD";
    EXPECT_FALSE(ui.isScreenVisible("hud_off"));

    unloadMenuFrom(ui);   // into a world scene
    EXPECT_TRUE(ui.isScreenVisible("hud_health"));
    EXPECT_FALSE(ui.isScreenVisible("hud_off")) << "a screen hidden for its own reason stays hidden";
}
