#include "core/VideoPlayback.h"

#include "core/AssetManager.h"

#include <filesystem>

#define PL_MPEG_IMPLEMENTATION
#include "pl_mpeg.h"

namespace Phyxel {
namespace Core {

namespace {
bool fail(std::string* error, const std::string& msg) {
    if (error) *error = msg;
    return false;
}
}  // namespace

VideoPlayback::~VideoPlayback() {
    if (plm_) plm_destroy(plm_);
}

std::string VideoPlayback::resolveFile(const std::string& file) {
    namespace fs = std::filesystem;
    if (file.empty()) return {};
    std::error_code ec;
    if (fs::path(file).is_absolute()) return fs::exists(file, ec) ? file : std::string();
    auto& am = AssetManager::instance();
    for (const std::string& rel : {std::string("resources/videos/") + file, file}) {
        const std::string p = am.resolveProjectRelative(rel);   // the project's file first
        if (fs::exists(p, ec)) return p;
    }
    return {};
}

bool VideoPlayback::play(const nlohmann::json& a, std::string* error) {
    // "file" (also accepted: "video", "path")
    const std::string file = a.value("file", a.value("video", a.value("path", std::string())));
    if (file.empty()) return fail(error, "play_video: needs 'file' (a .mpg in resources/videos/)");
    if (a.contains("skippable") && !a["skippable"].is_boolean())
        return fail(error, "play_video: 'skippable' must be true or false");
    if (a.contains("volume") && !a["volume"].is_number()) return fail(error, "play_video: 'volume' must be a number");
    if (a.contains("on_complete") && !a["on_complete"].is_array())
        return fail(error, "play_video: 'on_complete' must be an array of actions");
    const std::string path = resolveFile(file);
    if (path.empty())
        return fail(error, "play_video: no video '" + file + "' (looked in the project's and the engine's "
                           "resources/videos/, then as a path)");
    plm_t* p = plm_create_with_filename(path.c_str());
    if (!p || !plm_has_headers(p) || plm_get_num_video_streams(p) < 1) {
        if (p) plm_destroy(p);
        return fail(error, "play_video: '" + file + "' is not an MPEG-1 program stream (.mpg). Convert it with the "
                           "convert_video tool (any ffmpeg input: mp4, webm, mov ...)");
    }
    if (plm_) finish(true, false);   // replaced: ends as skipped, its on_complete does not run

    plm_ = p;
    id_ = a.value("id", file);
    file_ = file;
    skippable_ = a.value("skippable", true);
    volume_ = a.value("volume", 1.0f);
    onComplete_ = a.value("on_complete", nlohmann::json::array());
    width_ = plm_get_width(p);
    height_ = plm_get_height(p);
    duration_ = plm_get_duration(p);
    time_ = 0.0;
    frame_.assign(static_cast<size_t>(width_) * height_ * 4, 0);
    for (size_t i = 3; i < frame_.size(); i += 4) frame_[i] = 255;   // opaque black until the first frame
    ++frameSerial_;
    plm_set_loop(p, 0);
    plm_set_video_decode_callback(
        p, [](plm_t* m, plm_frame_t* f, void* u) { VideoPlayback::onVideo(m, f, u); }, this);
    const bool audio = plm_get_num_audio_streams(p) > 0 && audioSink_;
    plm_set_audio_enabled(p, audio ? 1 : 0);
    if (audio) {
        sampleRate_ = plm_get_samplerate(p);
        plm_set_audio_decode_callback(
            p, [](plm_t* m, plm_samples_t* s, void* u) { VideoPlayback::onAudio(m, s, u); }, this);
        plm_set_audio_lead_time(p, 0.1);   // samples arrive slightly ahead of the picture: the sink buffers them
    }
    if (emit_)
        emit_("video_started",
              {{"id", id_}, {"file", file_}, {"duration", duration_}, {"width", width_}, {"height", height_}});
    // The first frame now, so the screen never shows a black frame first (a zero-length plm_decode decodes nothing).
    if (plm_frame_t* first = plm_decode_video(p)) onVideo(p, first, this);
    return true;
}

void VideoPlayback::onVideo(plm_t*, void* f, void* user) {
    auto* self = static_cast<VideoPlayback*>(user);
    auto* frame = static_cast<plm_frame_t*>(f);
    if (static_cast<int>(frame->width) != self->width_ || static_cast<int>(frame->height) != self->height_) return;
    plm_frame_to_rgba(frame, self->frame_.data(), self->width_ * 4);
    ++self->frameSerial_;
}

void VideoPlayback::onAudio(plm_t*, void* s, void* user) {
    auto* self = static_cast<VideoPlayback*>(user);
    auto* samples = static_cast<plm_samples_t*>(s);
    if (self->audioSink_)
        self->audioSink_(samples->interleaved, static_cast<int>(samples->count), self->sampleRate_, self->volume_);
}

void VideoPlayback::tick(double dt) {
    if (!plm_) return;
    if (autoSkip() && skippable_) { finish(true, true); return; }   // auto-skip: on the first tick, never inside play()
    if (dt > 0.25) dt = 0.25;   // a hitch must not fast-forward the movie
    plm_decode(plm_, dt);
    time_ = plm_get_time(plm_);
    if (plm_has_ended(plm_)) finish(false, true);
}

bool VideoPlayback::skip() {
    if (!plm_ || !skippable_) return false;
    finish(true, true);
    return true;
}

bool VideoPlayback::stop() {
    if (!plm_) return false;
    finish(true, true);
    return true;
}

void VideoPlayback::reset() {
    if (!plm_) return;
    plm_destroy(plm_);
    plm_ = nullptr;
    if (audioEnd_) audioEnd_();
    onComplete_ = nlohmann::json::array();
}

void VideoPlayback::finish(bool skipped, bool runOnComplete) {
    const std::string id = id_, file = file_;
    const double at = plm_ ? plm_get_time(plm_) : time_;
    nlohmann::json then = std::move(onComplete_);
    onComplete_ = nlohmann::json::array();
    if (plm_) plm_destroy(plm_);
    plm_ = nullptr;
    if (audioEnd_) audioEnd_();
    if (emit_) emit_("video_finished", {{"id", id}, {"file", file}, {"skipped", skipped}, {"time", at}});
    // After the state is cleared: an on_complete action may start the next video.
    if (runOnComplete && runActions_ && then.is_array() && !then.empty()) runActions_(then, "video:" + id);
}

nlohmann::json VideoPlayback::status() const {
    if (!plm_) return {{"active", false}, {"auto_skip", autoSkip()}};
    return {{"active", true}, {"id", id_}, {"file", file_}, {"time", time_}, {"duration", duration_},
            {"skippable", skippable_}, {"width", width_}, {"height", height_}, {"frames", frameSerial_},
            {"auto_skip", autoSkip()}};
}

nlohmann::json VideoPlayback::control(const nlohmann::json& params) {
    const std::string op = params.value("op", std::string());
    std::string err;
    bool ok = false;
    if (op == "play") {
        ok = play(params, &err);
    } else if (op == "stop") {
        ok = stop() || (err = "no video playing", false);
    } else if (op == "skip") {
        ok = skip() || (err = active() ? "this video is not skippable"
                                       : "no video playing (a movie a trigger starts later is not skipped; use "
                                         "POST /api/video/autoskip {\"enabled\":true} or launch with --skip-videos)",
                        false);
    } else if (op == "autoskip") {
        if (!params.contains("enabled") || !params["enabled"].is_boolean()) {
            err = "autoskip needs {\"enabled\": true|false}";
        } else {
            setAutoSkip(params["enabled"].get<bool>());
            ok = true;
        }
    } else {
        err = "op must be play, stop, skip or autoskip";
    }
    nlohmann::json r = status();
    r["success"] = ok;
    if (!ok) r["error"] = err;
    return r;
}

}  // namespace Core
}  // namespace Phyxel
