// VideoPlayback (play_video, feedback 2026-12-16): a pre-rendered MPEG-1 movie plays with its audio, can be skipped,
// reports its start / end and runs on_complete. Headless: tests/data/video/tiny.mpg is 2 s, 96 x 64 at 24 fps
// (ffmpeg testsrc2) with a 440 Hz stereo tone at 44.1 kHz (mp2).
#include <gtest/gtest.h>

#include "core/VideoPlayback.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace Phyxel::Core;
using nlohmann::json;

namespace {
const char* kClip = "tests/data/video/tiny.mpg";

struct Rig {
    VideoPlayback v;
    std::vector<std::pair<std::string, json>> events;
    std::vector<std::pair<json, std::string>> ran;
    long audioFrames = 0;
    int audioRate = 0;
    int audioEnds = 0;
    Rig() {
        v.setEmit([this](const std::string& t, const json& d) { events.push_back({t, d}); });
        v.setRunActions([this](const json& a, const std::string& s) { ran.push_back({a, s}); });
        v.setAudio(
            [this](const float*, int frames, int rate, float) {
                audioFrames += frames;
                audioRate = rate;
            },
            [this] { ++audioEnds; });
    }
    void run(double seconds) {
        for (double t = 0; t < seconds; t += 1.0 / 60.0) v.tick(1.0 / 60.0);
    }
    int count(const std::string& type) const {
        int n = 0;
        for (const auto& e : events) n += e.first == type;
        return n;
    }
};
}  // namespace

TEST(VideoPlayback, PlaysToTheEndWithItsPictureAndSoundThenRunsOnComplete) {
    ASSERT_TRUE(std::filesystem::exists(kClip)) << "run from the repo root";
    Rig r;
    std::string err;
    ASSERT_TRUE(r.v.play({{"file", kClip}, {"on_complete", json::array({{{"type", "set_story_variable"}}})}}, &err))
        << err;
    ASSERT_TRUE(r.v.active());
    EXPECT_EQ(r.v.width(), 96);
    EXPECT_EQ(r.v.height(), 64);
    EXPECT_NEAR(r.v.duration(), 2.0, 0.1);
    ASSERT_EQ(r.count("video_started"), 1);
    EXPECT_EQ(r.events[0].second["width"], 96);
    // the first frame is decoded at once (no black first frame) and is a picture, not black
    const auto& f = r.v.frame();
    ASSERT_EQ(f.size(), 96u * 64u * 4u);
    long lit = 0;
    for (size_t i = 0; i < f.size(); i += 4) lit += (f[i] + f[i + 1] + f[i + 2]) > 60;
    EXPECT_GT(lit, 96 * 64 / 2) << "testsrc2 is colourful";

    const uint64_t s0 = r.v.frameSerial();
    r.run(1.0);
    EXPECT_TRUE(r.v.active()) << "still playing at 1 s";
    EXPECT_NEAR(r.v.time(), 1.0, 0.1);
    r.run(1.5);
    EXPECT_FALSE(r.v.active());
    // 24 fps x 2 s = 48 frames (the first was decoded at play)
    EXPECT_NEAR(static_cast<double>(r.v.frameSerial() - s0), 47.0, 3.0);
    // all of the 2 s tone reached the sink, at its own rate
    EXPECT_EQ(r.audioRate, 44100);
    EXPECT_NEAR(static_cast<double>(r.audioFrames), 2.0 * 44100, 44100 * 0.08);
    ASSERT_EQ(r.count("video_finished"), 1);
    EXPECT_EQ(r.events.back().second["skipped"], false);
    ASSERT_EQ(r.ran.size(), 1u);
    EXPECT_EQ(r.ran[0].first[0]["type"], "set_story_variable");
    EXPECT_GE(r.audioEnds, 1) << "buffered audio is dropped at the end";
}

TEST(VideoPlayback, SkipRespectsSkippableAndStopAlwaysEnds) {
    Rig r;
    std::string err;
    ASSERT_TRUE(r.v.play({{"file", kClip}, {"skippable", false}, {"on_complete", json::array({{{"type", "x"}}})}}, &err));
    r.run(0.3);
    EXPECT_FALSE(r.v.skip()) << "not skippable";
    EXPECT_TRUE(r.v.active());
    EXPECT_TRUE(r.v.stop());
    EXPECT_FALSE(r.v.active());
    EXPECT_EQ(r.events.back().second["skipped"], true);
    EXPECT_EQ(r.ran.size(), 1u) << "a scripted stop still hands over to the game";

    ASSERT_TRUE(r.v.play({{"file", kClip}}, &err));
    r.run(0.2);
    EXPECT_TRUE(r.v.skip());
    EXPECT_FALSE(r.v.active());
    EXPECT_FALSE(r.v.skip()) << "nothing playing";
    EXPECT_FALSE(r.v.stop());
}

TEST(VideoPlayback, RefusesWhatItCannotPlayAndStartsNothing) {
    Rig r;
    std::string err;
    EXPECT_FALSE(r.v.play({{"type", "play_video"}}, &err));
    EXPECT_NE(err.find("needs 'file'"), std::string::npos) << err;
    EXPECT_FALSE(r.v.play({{"file", "no_such_movie.mpg"}}, &err));
    EXPECT_NE(err.find("no video 'no_such_movie.mpg'"), std::string::npos) << err;
    const auto txt = std::filesystem::temp_directory_path() / "phyxel_not_a_video.mpg";
    std::ofstream(txt) << "this is not an mpeg stream";
    EXPECT_FALSE(r.v.play({{"file", txt.string()}}, &err));
    EXPECT_NE(err.find("not an MPEG-1 program stream"), std::string::npos) << err;
    EXPECT_NE(err.find("convert_video"), std::string::npos) << err;
    std::filesystem::remove(txt);
    EXPECT_FALSE(r.v.play({{"file", kClip}, {"skippable", "yes"}}, &err));
    EXPECT_FALSE(r.v.play({{"file", kClip}, {"on_complete", "go"}}, &err));
    EXPECT_FALSE(r.v.active());
    EXPECT_EQ(r.count("video_started"), 0);
}

TEST(VideoPlayback, OnCompleteMayStartTheNextVideoAndAReplacementDoesNotRunTheOldHandover) {
    Rig r;
    std::string err;
    int chained = 0;
    r.v.setRunActions([&](const json& a, const std::string&) {
        if (a[0].value("type", "") == "play_video") {
            std::string e;
            EXPECT_TRUE(r.v.play(a[0], &e)) << e;
            ++chained;
        }
    });
    ASSERT_TRUE(r.v.play({{"file", kClip}, {"id", "first"},
                          {"on_complete", json::array({{{"type", "play_video"}, {"file", kClip}, {"id", "second"}}})}},
                         &err));
    EXPECT_TRUE(r.v.skip());
    EXPECT_EQ(chained, 1);
    EXPECT_TRUE(r.v.active()) << "the second video plays";
    EXPECT_EQ(r.v.status()["id"], "second");

    // a play over a running video replaces it: that one ends as skipped without its on_complete
    ASSERT_TRUE(r.v.play({{"file", kClip}, {"id", "third"}}, &err));
    EXPECT_EQ(chained, 1);
    EXPECT_EQ(r.v.status()["id"], "third");
    r.v.reset();
    EXPECT_FALSE(r.v.active());
}

// Auto-skip (feedback 2026-12-21): a skip sent before the game_started movie began found nothing to skip and the
// whole intro played. With auto-skip on, a skippable video that starts LATER ends on its first tick as skipped and
// still hands over (on_complete runs); an unskippable one plays on.
TEST(VideoPlayback, AutoSkipEndsLaterSkippableVideosAndStillHandsOver) {
    Rig r;
    json res = r.v.control({{"op", "skip"}});
    EXPECT_FALSE(res["success"].get<bool>()) << "nothing playing yet";
    EXPECT_NE(res["error"].get<std::string>().find("autoskip"), std::string::npos) << res.dump();
    EXPECT_FALSE(r.v.control({{"op", "autoskip"}})["success"].get<bool>()) << "needs enabled";
    res = r.v.control({{"op", "autoskip"}, {"enabled", true}});
    ASSERT_TRUE(res["success"].get<bool>()) << res.dump();
    EXPECT_EQ(res["auto_skip"], true);

    ASSERT_TRUE(r.v.control({{"op", "play"}, {"file", kClip}, {"on_complete", json::array({{{"type", "x"}}})}})["success"]
                    .get<bool>());
    EXPECT_TRUE(r.v.active()) << "play itself starts the video (video_started fires)";
    r.v.tick(1.0 / 60.0);
    EXPECT_FALSE(r.v.active());
    EXPECT_EQ(r.count("video_started"), 1);
    EXPECT_EQ(r.events.back().first, "video_finished");
    EXPECT_EQ(r.events.back().second["skipped"], true);
    EXPECT_EQ(r.ran.size(), 1u) << "on_complete still runs";

    std::string err;
    ASSERT_TRUE(r.v.play({{"file", kClip}, {"skippable", false}}, &err));
    r.run(0.2);
    EXPECT_TRUE(r.v.active()) << "an unskippable video is never auto-skipped";
    r.v.control({{"op", "autoskip"}, {"enabled", false}});
    EXPECT_FALSE(r.v.autoSkip());
}

// --skip-videos sets the process default AFTER the editor's player was constructed (it is an Application member):
// the default must apply to a player that already exists, and the runtime switch must still override it.
TEST(VideoPlayback, AutoSkipDefaultReachesAnExistingPlayer) {
    Rig r;   // constructed first, as the editor's m_video is
    VideoPlayback::setAutoSkipDefault(true);
    std::string err;
    const bool played = r.v.play({{"file", kClip}}, &err);
    r.v.tick(1.0 / 60.0);
    const bool endedByDefault = !r.v.active();
    r.v.setAutoSkip(false);
    const bool played2 = r.v.play({{"file", kClip}}, &err);
    r.v.tick(1.0 / 60.0);
    const bool stillPlaying = r.v.active();
    VideoPlayback::setAutoSkipDefault(false);
    ASSERT_TRUE(played && played2) << err;
    EXPECT_TRUE(endedByDefault) << "the process default must reach a player built before it was set";
    EXPECT_TRUE(stillPlaying) << "the runtime switch overrides the default";
}
