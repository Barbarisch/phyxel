// show_subtitle (core/Subtitles.h): feedback 2026-12-17 (skytest + EndarSpire2) - start_dialogue on path cues left the
// first line waiting for input; they needed timed captions that expire on their own and block nothing.
#include "core/Subtitles.h"

#include <gtest/gtest.h>

#include <vector>

using namespace Phyxel::Core;

TEST(Subtitles, AShownLineExpiresAfterItsDurationAndSaysSo) {
    SubtitleQueue q;
    std::vector<nlohmann::json> finished;
    q.setEmit([&](const std::string& type, const nlohmann::json& d) {
        if (type == "subtitle_finished") finished.push_back(d);
    });
    std::string err;
    ASSERT_TRUE(q.show({{"text", "Hold on."}, {"speaker", "Driver"}, {"duration", 1.0}}, &err)) << err;
    EXPECT_TRUE(q.active());
    EXPECT_EQ(q.speaker(), "Driver");
    q.tick(0.6f);
    EXPECT_TRUE(q.active());
    q.tick(0.6f);
    EXPECT_FALSE(q.active());
    ASSERT_EQ(finished.size(), 1u);
    EXPECT_EQ(finished[0]["text"], "Hold on.");
    EXPECT_FALSE(finished[0]["replaced"].get<bool>());
}

TEST(Subtitles, ANewLineReplacesTheOneShowingAndTheDefaultDurationFollowsLength) {
    SubtitleQueue q;
    int finished = 0;
    q.setEmit([&](const std::string&, const nlohmann::json& d) {
        ++finished;
        EXPECT_TRUE(d["replaced"].get<bool>());
    });
    std::string err;
    ASSERT_TRUE(q.show({{"text", "first"}}, &err));
    ASSERT_TRUE(q.show({{"text", "second"}}, &err));
    EXPECT_EQ(q.text(), "second");
    EXPECT_EQ(finished, 1);
    EXPECT_FLOAT_EQ(q.remaining(), SubtitleQueue::defaultDuration("second"));
    EXPECT_FLOAT_EQ(SubtitleQueue::defaultDuration(std::string(500, 'x')), 8.0f);
    q.reset();   // a reload: gone, no event
    EXPECT_FALSE(q.active());
    EXPECT_EQ(finished, 1);
}

TEST(Subtitles, BadActionsAreRefusedWithAReason) {
    SubtitleQueue q;
    std::string err;
    EXPECT_FALSE(q.show({{"speaker", "x"}}, &err));
    EXPECT_NE(err.find("\"text\""), std::string::npos) << err;
    EXPECT_FALSE(q.show({{"text", "x"}, {"duration", 0}}, &err));
    EXPECT_NE(err.find("duration"), std::string::npos) << err;
    EXPECT_FALSE(q.show({{"text", "x"}, {"speaker", 3}}, &err));
    EXPECT_FALSE(q.active());
}
