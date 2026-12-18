#pragma once

#include <nlohmann/json.hpp>

#include <algorithm>
#include <functional>
#include <string>

namespace Phyxel::Core {

/// Timed, NON-interactive caption text (feedback 2026-12-17, skytest + EndarSpire2): a cinematic line shown for a set
/// time over the game, synchronised with voiced audio, that never opens the dialogue box, never waits for input and
/// never blocks later cues. Trigger / dialogue / path-cue action:
///
///   {"type": "show_subtitle", "text": "Hold on.", "speaker": "Driver", "duration": 2.5}
///
/// `duration` (seconds) defaults from the text length (2 s + 0.06 s a character, at most 8 s). A new subtitle replaces
/// the one showing (cues time them). {"type": "clear_subtitle"} removes it. When one expires or is replaced, the host's
/// emit callback gets "subtitle_finished" {text, speaker, replaced}. Shown by the "hud_subtitle" module
/// (resources/ui/default_hud.json) through UI::registerSubtitleHud -- the same in the editor and standalone games.
class SubtitleQueue {
public:
    using Emit = std::function<void(const std::string& type, const nlohmann::json& data)>;
    void setEmit(Emit e) { emit_ = std::move(e); }

    bool show(const nlohmann::json& a, std::string* error) {
        if (!a.contains("text") || !a["text"].is_string() || a["text"].get<std::string>().empty()) {
            if (error) *error = "show_subtitle: needs non-empty \"text\"";
            return false;
        }
        if (a.contains("duration") && (!a["duration"].is_number() || a["duration"].get<float>() <= 0.0f)) {
            if (error) *error = "show_subtitle: \"duration\" must be seconds > 0";
            return false;
        }
        if (a.contains("speaker") && !a["speaker"].is_string()) {
            if (error) *error = "show_subtitle: \"speaker\" must be a string";
            return false;
        }
        finish(true);
        text_ = a["text"].get<std::string>();
        speaker_ = a.value("speaker", std::string());
        remaining_ = a.contains("duration") ? a["duration"].get<float>() : defaultDuration(text_);
        return true;
    }
    void clear() { finish(true); }
    void reset() { text_.clear(); speaker_.clear(); remaining_ = 0.0f; }   // a (re)load: no event
    void tick(float dt) {
        if (text_.empty()) return;
        remaining_ -= std::max(0.0f, dt);
        if (remaining_ <= 0.0f) finish(false);
    }

    bool active() const { return !text_.empty(); }
    const std::string& text() const { return text_; }
    const std::string& speaker() const { return speaker_; }
    float remaining() const { return remaining_; }
    nlohmann::json status() const {
        if (!active()) return {{"active", false}};
        return {{"active", true}, {"text", text_}, {"speaker", speaker_}, {"remaining", remaining_}};
    }

    static float defaultDuration(const std::string& text) {
        return std::min(8.0f, 2.0f + 0.06f * static_cast<float>(text.size()));
    }

private:
    void finish(bool replaced) {
        if (text_.empty()) return;
        const nlohmann::json data = {{"text", text_}, {"speaker", speaker_}, {"replaced", replaced}};
        reset();
        if (emit_) emit_("subtitle_finished", data);
    }
    std::string text_, speaker_;
    float remaining_ = 0.0f;
    Emit emit_;
};

}  // namespace Phyxel::Core
