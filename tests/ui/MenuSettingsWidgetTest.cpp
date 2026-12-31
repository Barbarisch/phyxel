// A menu scene's settings widgets ("setting": key) read their value from the host and apply changes through it, and
// the test API can read each value back and set it as a player would (feedback EndarSpire2 2026-12-27: an Options
// panel needs sliders / toggles / dropdowns bound to live settings, with stable ids and readback).
#include <gtest/gtest.h>
#include "ui/MenuDefinition.h"
#include "ui/UISystem.h"
#include "ui/UiWidgetsApi.h"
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
