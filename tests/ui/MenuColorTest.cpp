// Menu-scene colours follow the documented schema (MCP add_menu_element / set_menu_element, menu_demo.json):
// a button's "color" is its BACKGROUND, "color_hover" its hover background, "text_color" its caption; a panel's
// "color" is its fill. The UISystem port read a button's "color" as the caption and ignored panel colours, so authored
// backgrounds rendered theme grey (feedback EndarSpire2 2026-12-26).
#include <gtest/gtest.h>
#include "ui/MenuDefinition.h"
#include "ui/UISystem.h"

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
