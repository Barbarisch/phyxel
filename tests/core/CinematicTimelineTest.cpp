#include <gtest/gtest.h>

#include "core/CinematicTimeline.h"

using Phyxel::Core::CinematicTimeline;
using nlohmann::json;

TEST(CinematicTimelineTest, AdvancesThroughTimeAnimationAndExplicitExitActions) {
    CinematicTimeline timeline;
    std::vector<std::string> actions;
    bool animationComplete = false;
    timeline.setActionExecutor([&](const json& action, const std::string&) {
        actions.push_back(action.value("type", ""));
    });
    timeline.setAnimationCompleteProvider([&](const std::string& actor) {
        return actor == "guide" && animationComplete;
    });
    ASSERT_TRUE(timeline.start({
        {"id", "intro"}, {"owner", "story_camera"},
        {"steps", json::array({
            {{"id", "pose"}, {"action", {{"type", "pose"}}},
             {"wait", {{"type", "animation_complete"}, {"actor", "guide"}}}},
            {{"id", "hold"}, {"action", {{"type", "camera"}}},
             {"wait", {{"type", "seconds"}, {"seconds", 0.5f}}}},
        })},
        {"on_complete", json::array({{{"type", "release"}}})},
    }));
    timeline.tick(0.1f);
    EXPECT_EQ(actions, (std::vector<std::string>{"pose"}));
    animationComplete = true;
    timeline.tick(0.1f);
    timeline.tick(0.1f); // enter the next step
    EXPECT_EQ(actions, (std::vector<std::string>{"pose", "camera"}));
    timeline.tick(0.5f);
    EXPECT_FALSE(timeline.active("intro"));
    EXPECT_EQ(actions.back(), "release");
}

TEST(CinematicTimelineTest, EventWaitMatchesPayload) {
    CinematicTimeline timeline;
    ASSERT_TRUE(timeline.start({
        {"id", "eventful"},
        {"steps", json::array({{{"wait", {{"type", "event"}, {"event", "dialogue"},
                                           {"match", {{"node", "ready"}}}}}}})},
    }));
    timeline.tick(0.0f);
    timeline.onEvent("dialogue", {{"node", "wrong"}});
    timeline.tick(0.0f);
    EXPECT_TRUE(timeline.active("eventful"));
    timeline.onEvent("dialogue", {{"node", "ready"}});
    timeline.tick(0.0f);
    EXPECT_FALSE(timeline.active("eventful"));
}

TEST(CinematicTimelineTest, OwnerReplacementCancelsPreviousAndRunsCancelActions) {
    CinematicTimeline timeline;
    std::vector<std::string> actions;
    timeline.setActionExecutor([&](const json& action, const std::string&) {
        actions.push_back(action.value("type", ""));
    });
    const json waiting = json::array({{{"wait", {{"type", "seconds"}, {"seconds", 10.0f}}}}});
    ASSERT_TRUE(timeline.start({{"id", "first"}, {"owner", "camera"}, {"steps", waiting},
                                {"on_cancel", {{{"type", "restore_first"}}}}}));
    ASSERT_TRUE(timeline.start({{"id", "second"}, {"owner", "camera"}, {"steps", waiting}}));
    EXPECT_FALSE(timeline.active("first"));
    EXPECT_TRUE(timeline.active("second"));
    ASSERT_FALSE(actions.empty());
    EXPECT_EQ(actions.back(), "restore_first");
}

TEST(CinematicTimelineTest, TimeoutCanCancelAndPublishReason) {
    CinematicTimeline timeline;
    ASSERT_TRUE(timeline.start({
        {"id", "blocked"},
        {"steps", json::array({{{"wait", {{"type", "condition"}, {"name", "never"}}},
                                {"timeout", 0.25f}, {"on_timeout", "cancel"}}})},
    }));
    timeline.tick(0.3f);
    EXPECT_FALSE(timeline.active("blocked"));
    const auto state = timeline.telemetry();
    EXPECT_EQ(state["events"].back()["type"], "cancelled");
    EXPECT_EQ(state["events"].back()["detail"], "step_timeout");
}

TEST(CinematicTimelineTest, RejectsMalformedDefinitions) {
    CinematicTimeline timeline;
    std::string error;
    EXPECT_FALSE(timeline.start(json::object(), &error));
    EXPECT_FALSE(error.empty());
}
