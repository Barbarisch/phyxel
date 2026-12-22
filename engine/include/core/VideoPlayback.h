#pragma once
// Pre-rendered video sequences (feedback 2026-12-16: intro / cutscene movies with audio, skip, completion events and
// declarative transitions into gameplay). One player for the editor and the standalone shell.
//
// Format: MPEG-1 video + MP2 audio in an MPEG program stream (.mpg), decoded by the vendored pl_mpeg (MIT). Projects
// convert MP4 / WebM / MOV ... into it with the convert_video tool (ffmpeg), which writes
// <project>/resources/videos/<name>.mpg.
//
// Trigger actions:
//   play_video {file, skippable? (true), volume? (1), on_complete? [actions], id?}
//       "file": "intro.mpg" (resources/videos/, the project's first) or a project-relative / absolute path.
//       Refused (nothing starts) when the file is missing or is not an MPEG-1 program stream.
//       While it plays, the HUD shows it full screen (resources/ui/video_overlay.json) and the host routes input to
//       skip() instead of the game.
//   stop_video {}            ends it as skipped, whatever "skippable" says (a scripted cut).
// Events: video_started {id, file, duration, width, height}; video_finished {id, file, skipped, time}. on_complete
// runs after video_finished (also after a skip), so it is where the game takes over: transition_scene, release the
// camera, start dialogue ...
#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

typedef struct plm_t plm_t;

namespace Phyxel {
namespace Core {

class VideoPlayback {
public:
    using RunActions = std::function<void(const nlohmann::json& actions, const std::string& source)>;
    using Emit = std::function<void(const std::string& type, const nlohmann::json& data)>;
    /// Decoded audio: interleaved stereo float samples at `sampleRate`.
    using AudioSink = std::function<void(const float* interleaved, int frames, int sampleRate, float volume)>;
    /// Called when playback ends (finish, skip, stop): the host drops buffered audio.
    using AudioEnd = std::function<void()>;

    VideoPlayback() = default;
    ~VideoPlayback();
    VideoPlayback(const VideoPlayback&) = delete;
    VideoPlayback& operator=(const VideoPlayback&) = delete;

    void setRunActions(RunActions f) { runActions_ = std::move(f); }
    void setEmit(Emit f) { emit_ = std::move(f); }
    void setAudio(AudioSink sink, AudioEnd end) {
        audioSink_ = std::move(sink);
        audioEnd_ = std::move(end);
    }

    /// play_video. A video already playing is replaced (it finishes as skipped, its on_complete does NOT run).
    bool play(const nlohmann::json& action, std::string* error);
    /// The player asked to skip: ends the video if it is skippable. Returns whether it ended.
    bool skip();
    /// stop_video: end now as skipped (runs on_complete).
    bool stop();
    /// Drop the video without events or actions (a game (re)load).
    void reset();

    /// Auto-skip (development): every SKIPPABLE video ends as skipped on its first tick - video_started and
    /// video_finished{skipped:true} still fire and on_complete still runs, so story state matches a player who
    /// pressed skip. Off by default; the editor's --skip-videos flag turns it on for the process, and
    /// POST /api/video/autoskip {"enabled":bool} at runtime. Feedback 2026-12-21: a skip sent right after launch
    /// found no video, because the game_started movie began a few frames later.
    void setAutoSkip(bool on) { autoSkip_ = on ? 1 : 0; }
    /// The runtime switch when set, else the process default (read on use: the editor's player exists before main
    /// parses --skip-videos).
    bool autoSkip() const { return autoSkip_ < 0 ? s_autoSkipDefault : autoSkip_ != 0; }
    static void setAutoSkipDefault(bool on) { s_autoSkipDefault = on; }

    /// The API's video_control (both hosts): params.op = play | stop | skip | autoskip {enabled}.
    nlohmann::json control(const nlohmann::json& params);
    /// Advance decoding by dt seconds of wall time; ends the video when the stream is done.
    void tick(double dt);

    bool active() const { return plm_ != nullptr; }
    int width() const { return width_; }
    int height() const { return height_; }
    /// The latest decoded frame, RGBA8, width*height*4 bytes; frameSerial() changes when it does.
    const std::vector<uint8_t>& frame() const { return frame_; }
    uint64_t frameSerial() const { return frameSerial_; }
    double time() const { return time_; }
    double duration() const { return duration_; }
    nlohmann::json status() const;

    /// Path a play_video "file" names: resources/videos/<file> (project first, then engine), a project-relative path,
    /// or an absolute path; empty when none exists.
    static std::string resolveFile(const std::string& file);

private:
    void finish(bool skipped, bool runOnComplete);
    static void onVideo(plm_t*, void* frame, void* user);
    static void onAudio(plm_t*, void* samples, void* user);

    plm_t* plm_ = nullptr;
    std::string id_, file_;
    bool skippable_ = true;
    static inline bool s_autoSkipDefault = false;
    int autoSkip_ = -1;   // -1 = the process default
    float volume_ = 1.0f;
    nlohmann::json onComplete_;
    int width_ = 0, height_ = 0, sampleRate_ = 0;
    double time_ = 0.0, duration_ = 0.0;
    std::vector<uint8_t> frame_;
    uint64_t frameSerial_ = 0;
    RunActions runActions_;
    Emit emit_;
    AudioSink audioSink_;
    AudioEnd audioEnd_;
};

}  // namespace Core
}  // namespace Phyxel
