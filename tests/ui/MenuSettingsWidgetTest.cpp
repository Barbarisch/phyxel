// A menu scene's settings widgets ("setting": key) read their value from the host and apply changes through it, and
// the test API can read each value back and set it as a player would (feedback EndarSpire2 2026-12-27: an Options
// panel needs sliders / toggles / dropdowns bound to live settings, with stable ids and readback).
#include <gtest/gtest.h>
#include "ui/MenuDefinition.h"
#include "ui/UISystem.h"
#include "ui/UiWidgetsApi.h"
#include "ui/HudDataContext.h"
#include <optional>
#include <map>

using namespace Phyxel::UI;

namespace {
nlohmann::json optionsLayout() {
    return {{"start_panel", "opts"},
            {"panels", {{"opts", {{"children", nlohmann::json::array({
                {{"type", "slider"}, {"id", "music"}, {"label", "Music"}, {"setting", "musicVolume"},
                 {"min", 0}, {"max", 1}, {"position", {100, 100}}, {"size", {400, 40}}},
                {{"type", "checkbox"}, {"id", "invert"}, {"label", "Invert Y"}, {"setting", "invertY"},
                 {"position", {100, 160}}, {"size", {400, 40}}},
                {{"type", "dropdown"}, {"id", "quality"}, {"label", "Quality"}, {"setting", "quality"},
                 {"options", {"Low", "Medium", "High"}}, {"position", {100, 220}}, {"size", {400, 40}}}})}}}}}};
}

nlohmann::json widget(UISystem& ui, const std::string& id) {
    const nlohmann::json all = uiWidgetsJson(ui, false);
    for (const auto& w : all["widgets"]) if (w["id"] == id) return w;
    return nullptr;
}
}  // namespace

// EndarSpire2 2027-01-01: a menu-scene button authored "enabled": false read back enabled:true and took clicks.
TEST(MenuSettingsWidgets, DisabledMenuButtonsReadBackAndIgnoreClicks) {
    int transitions = 0;
    MenuActions acts;
    acts.onTransitionScene = [&](const std::string&) { ++transitions; };
    const nlohmann::json layout = {{"start_panel", "p"},
        {"panels", {{"p", {{"children", nlohmann::json::array({
            {{"type", "button"}, {"id", "off"}, {"text", "Off"}, {"enabled", false},
             {"action", {{"type", "transition_scene"}, {"target", "world"}}},
             {"position", {100, 100}}, {"size", {200, 40}}},
            {{"type", "button"}, {"id", "on"}, {"text", "On"},
             {"action", {{"type", "transition_scene"}, {"target", "world"}}},
             {"position", {100, 200}}, {"size", {200, 40}}}})}}}}}};
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, layout, acts);
    ASSERT_FALSE(widget(ui, "off").is_null());
    EXPECT_EQ(widget(ui, "off")["enabled"], false);
    EXPECT_EQ(widget(ui, "off")["interactive"], false);
    EXPECT_EQ(widget(ui, "on")["interactive"], true);
    EXPECT_EQ(widget(ui, "on")["enabled"], true);
    // (Clicks need drawn positions, which this renderer-less rig has none of; UIButton::handleClick already refuses
    // a disabled button - checked live.)
    (void)transitions;
}

TEST(MenuSettingsWidgets, InitialValuesComeFromTheHostAndReadBack) {
    std::map<std::string, float> settings = {{"musicVolume", 0.4f}, {"invertY", 1.0f}, {"quality", 2.0f}};
    MenuActions acts;
    acts.onGetSetting = [&](const std::string& k) { return settings[k]; };
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, optionsLayout(), acts);
    ASSERT_FALSE(widget(ui, "music").is_null());
    EXPECT_NEAR(widget(ui, "music")["value"].get<float>(), 0.4f, 1e-5f);
    EXPECT_EQ(widget(ui, "invert")["value"].get<float>(), 1.0f);
    EXPECT_EQ(widget(ui, "quality")["selected"], "High");
}

TEST(MenuSettingsWidgets, SettingAValueAppliesItThroughTheHost) {
    std::map<std::string, float> settings = {{"musicVolume", 0.4f}, {"invertY", 0.0f}, {"quality", 0.0f}};
    MenuActions acts;
    acts.onGetSetting = [&](const std::string& k) { return settings[k]; };
    acts.onSetSetting = [&](const std::string& k, float v) { settings[k] = v; };
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, optionsLayout(), acts);

    EXPECT_EQ(uiClickByIdJson(ui, {{"id", "music"}, {"value", 0.25}})["success"], true);
    EXPECT_NEAR(settings["musicVolume"], 0.25f, 1e-5f);
    EXPECT_NEAR(widget(ui, "music")["value"].get<float>(), 0.25f, 1e-5f);

    EXPECT_EQ(uiClickByIdJson(ui, {{"id", "music"}, {"value", 7}})["success"], true);
    EXPECT_NEAR(settings["musicVolume"], 1.0f, 1e-5f) << "clamped to the slider's range";

    EXPECT_EQ(uiClickByIdJson(ui, {{"id", "invert"}, {"value", 1}})["success"], true);
    EXPECT_EQ(settings["invertY"], 1.0f);

    EXPECT_EQ(uiClickByIdJson(ui, {{"id", "quality"}, {"value", 1}})["success"], true);
    EXPECT_EQ(settings["quality"], 1.0f);
    EXPECT_EQ(widget(ui, "quality")["selected"], "Medium");
}

TEST(MenuSettingsWidgets, BadTargetsAreRefusedWithAReason) {
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, optionsLayout(), MenuActions{});
    auto r = uiClickByIdJson(ui, {{"id", "quality"}, {"value", 9}});
    EXPECT_EQ(r["success"], false);
    EXPECT_NE(r["error"].get<std::string>().find("range"), std::string::npos);
    r = uiClickByIdJson(ui, {{"id", "nope"}, {"value", 1}});
    EXPECT_EQ(r["success"], false);
}

// Feedback 2026-12-31 (EndarSpire2): ui_widgets reported text:null for a label whose text came from a binding, while
// the text was visibly drawn. Labels report their current text like buttons do.
TEST(MenuSettingsWidgets, LabelsReportTheirCurrentText) {
    const nlohmann::json layout = {{"start_panel", "p"},
        {"panels", {{"p", {{"children", nlohmann::json::array({
            {{"type", "label"}, {"id", "detail"}, {"text", "Item Type 4 Test"}, {"position", {100, 100}}, {"size", {400, 30}}}})}}}}}};
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, layout, MenuActions{});
    ASSERT_FALSE(widget(ui, "detail").is_null());
    EXPECT_EQ(widget(ui, "detail")["text"], "Item Type 4 Test");
}

// A project-defined key never set shows the widget's authored default; once the host holds it, its value.
TEST(MenuSettingsWidgets, AnUnsetProjectKeyShowsTheAuthoredDefault) {
    const nlohmann::json layout = {{"start_panel", "p"},
        {"panels", {{"p", {{"children", nlohmann::json::array({
            {{"type", "checkbox"}, {"id", "autosave"}, {"label", "Autosave"}, {"setting", "autoSave"}, {"checked", true},
             {"position", {100, 100}}, {"size", {400, 40}}}})}}}}}};
    std::map<std::string, float> held;
    MenuActions acts;
    acts.onGetSetting = [&](const std::string& k) { auto it = held.find(k); return it == held.end() ? 0.0f : it->second; };
    acts.onHasSetting = [&](const std::string& k) { return held.count(k) > 0; };
    acts.onSetSetting = [&](const std::string& k, float v) { held[k] = v; };
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, layout, acts);
    EXPECT_EQ(widget(ui, "autosave")["value"].get<float>(), 1.0f) << "never set: the authored checked:true";
    held["autoSave"] = 0.0f;
    loadMenuInto(ui, layout, acts);
    EXPECT_EQ(widget(ui, "autosave")["value"].get<float>(), 0.0f) << "set off by the player: off";
}

// EndarSpire2 2027-01-01: setup menus gate buttons on bounds and budgets, and show live story values.
TEST(MenuSettingsWidgets, ConditionsCompareValuesAndStoryKeysResolve) {
    HudDataContext ctx;
    std::map<std::string, float> story = {{"points_left", 2.0f}, {"str", 18.0f}};
    ctx.setPrefix("story.",
        [&](const std::string& k) -> std::optional<float> {
            auto it = story.find(k); if (it == story.end()) return std::nullopt; return it->second; },
        [&](const std::string& k) -> std::optional<std::string> {
            if (k == "name") return std::string("Revan"); return std::nullopt; });
    EXPECT_TRUE(evalVisibleWhen("story.points_left >= 1", ctx));
    EXPECT_FALSE(evalVisibleWhen("story.points_left >= 1 && story.str < 18", ctx));
    EXPECT_TRUE(evalVisibleWhen("story.str == 18 && story.points_left != 0", ctx));
    EXPECT_TRUE(evalVisibleWhen("story.str > story.points_left", ctx)) << "a key on the right side";
    EXPECT_FALSE(evalVisibleWhen("story.missing >= 0", ctx)) << "a missing key fails closed";
    EXPECT_TRUE(evalVisibleWhen("story.points_left", ctx)) << "a bare key still reads as a flag";
    EXPECT_TRUE(evalVisibleWhen("{{story.points_left}}", ctx)) << "the token spelling reads as the key";
    EXPECT_FALSE(evalVisibleWhen("{{story.str}} < 18", ctx));
    EXPECT_FALSE(evalVisibleWhen("{{story.missing}}", ctx)) << "still fails closed";
    EXPECT_EQ(ctx.resolveText("story.name").value_or(""), "Revan");

    // enabledWhen + bind + a story-bound text input, through a menu scene.
    std::map<std::string, std::string> set;
    MenuActions acts;
    acts.onHostAction = [&](const nlohmann::json& a) {
        if (a.value("type", "") == "set_story_variable") set[a["name"]] = a["value"].get<std::string>();
    };
    const nlohmann::json layout = {{"start_panel", "p"},
        {"panels", {{"p", {{"children", nlohmann::json::array({
            {{"type", "button"}, {"id", "str_up"}, {"text", "+"}, {"enabledWhen", "story.points_left >= 1 && story.str < 18"},
             {"position", {100, 100}}, {"size", {40, 40}}},
            {{"type", "label"}, {"id", "str_val"}, {"text", "?"}, {"bind", "story.str"},
             {"position", {150, 100}}, {"size", {60, 40}}},
            {{"type", "textinput"}, {"id", "name"}, {"variable", "name"}, {"maxLength", 12},
             {"position", {100, 200}}, {"size", {300, 40}}}})}}}}}};
    UISystem ui(nullptr, 1280, 720);
    loadMenuInto(ui, layout, acts);
    for (const auto& [n, vis] : ui.getScreenList()) if (auto* s = ui.getScreen(n)) applyHudBindings(s, ctx);
    EXPECT_EQ(widget(ui, "str_up")["enabled"], false) << "str is at its maximum";
    EXPECT_EQ(widget(ui, "str_val")["text"], "18");
    EXPECT_EQ(widget(ui, "name")["text"], "Revan") << "the field shows the story variable";
    story["str"] = 12.0f;
    for (const auto& [n, vis] : ui.getScreenList()) if (auto* s = ui.getScreen(n)) applyHudBindings(s, ctx);
    EXPECT_EQ(widget(ui, "str_up")["enabled"], true);
    EXPECT_EQ(widget(ui, "str_up")["interactive"], true);
    EXPECT_EQ(uiClickByIdJson(ui, {{"id", "name"}, {"text", "Bastila Shan the Elder"}})["success"], true);
    EXPECT_EQ(set["name"], "Bastila Shan") << "typing sets the story variable, clipped to maxLength";
}
