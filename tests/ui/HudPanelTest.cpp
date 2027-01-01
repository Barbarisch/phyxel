// Authored HUD panels (EndarSpire2 2027-01-01): a project's full-screen map had no open/close route a player
// could use. "panel.open|close|toggle:<name>" actions, a "panel.<name>" provider and game.json "hudKeys".
#include <gtest/gtest.h>

#include "ui/HudDataContext.h"

using Phyxel::UI::HudDataContext;
using Phyxel::UI::HudRecord;

namespace {
void run(HudDataContext& hd, const std::string& key) {
    auto h = hd.resolveAction(key);
    ASSERT_TRUE(h.has_value()) << key;
    (*h)(HudRecord{});
}
}  // namespace

TEST(HudPanelTest, ButtonActionsOpenCloseAndToggleThePanelProvider) {
    HudDataContext hd;
    std::vector<std::pair<std::string, bool>> changes;
    hd.onPanelChanged = [&](const std::string& n, bool open) { changes.emplace_back(n, open); };

    EXPECT_EQ(hd.resolveFloat("panel.map").value_or(-1.0f), 0.0f);   // closed before anything opens it
    run(hd, "panel.open:map");
    EXPECT_EQ(hd.resolveFloat("panel.map").value_or(-1.0f), 1.0f);
    EXPECT_TRUE(hd.anyPanelOpen());
    run(hd, "panel.open:map");                                         // already open: no second change
    run(hd, "panel.toggle:map");
    EXPECT_EQ(hd.resolveFloat("panel.map").value_or(-1.0f), 0.0f);
    run(hd, "panel.toggle:map");
    run(hd, "panel.close:map");
    EXPECT_FALSE(hd.anyPanelOpen());
    const std::vector<std::pair<std::string, bool>> want = {{"map", true}, {"map", false}, {"map", true}, {"map", false}};
    EXPECT_EQ(changes, want);
    EXPECT_FALSE(hd.resolveAction("panel.open:").has_value());        // no name
    EXPECT_FALSE(hd.resolveAction("panel.explode:map").has_value());  // unknown op
}

TEST(HudPanelTest, HudKeysFireOnThePressEdgeAndNotWhileBlocked) {
    HudDataContext hd;
    hd.setHudKeys({{77, "panel.toggle:map"}});   // 77 = 'M'
    bool down = false;
    auto held = [&](int k) { return k == 77 && down; };

    down = true;
    EXPECT_EQ(hd.pollHudKeys(held), 1);
    EXPECT_TRUE(hd.panelOpen("map"));
    EXPECT_EQ(hd.pollHudKeys(held), 0);          // still held: no repeat
    down = false;
    hd.pollHudKeys(held);
    down = true;
    EXPECT_EQ(hd.pollHudKeys(held, /*blocked*/ true), 0);   // a conversation owns the keyboard
    EXPECT_TRUE(hd.panelOpen("map"));
    down = false;
    hd.pollHudKeys(held);
    down = true;
    EXPECT_EQ(hd.pollHudKeys(held), 1);
    EXPECT_FALSE(hd.panelOpen("map"));
}

TEST(HudPanelTest, CloseAllPanelsAndClearResetThem) {
    HudDataContext hd;
    hd.setPanelOpen("map", true);
    hd.setPanelOpen("codex", true);
    int closed = 0;
    hd.onPanelChanged = [&](const std::string&, bool open) { if (!open) ++closed; };
    hd.closeAllPanels();
    EXPECT_EQ(closed, 2);
    EXPECT_FALSE(hd.anyPanelOpen());
    hd.setPanelOpen("map", true);
    hd.clear();
    EXPECT_FALSE(hd.panelOpen("map"));
}
