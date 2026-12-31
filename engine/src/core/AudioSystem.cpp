#include "core/AudioSystem.h"
#include "utils/Logger.h"

#include <unordered_map>
#include <vector>
#include <algorithm>

// Define implementation only in one cpp file
#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include <filesystem>

namespace {
// A streamed sound keeps its file open until it is destroyed -- a looping emitter for the whole session -- and on
// Windows that blocks a project build from replacing the file (WinError 5; feedback 2026-12-20, EndarSpire2). Files
// up to this size are read into memory whole (the file is closed at once); only longer beds and tracks stream.
constexpr std::uintmax_t kStreamAboveBytes = std::uintmax_t(16) << 20;
ma_uint32 streamFlagFor(const std::string& path) {
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    return (!ec && size > kStreamAboveBytes) ? MA_SOUND_FLAG_STREAM : 0;
}
}  // namespace

namespace Phyxel {
namespace Core {

namespace {
// A host-fed PCM ring buffer as a miniaudio data source (video soundtracks). Single producer (the main thread,
// pushStream) / single consumer (the audio thread): ma_pcm_rb is lock-free for exactly that.
struct StreamSource {
    ma_data_source_base base;
    ma_pcm_rb rb;
    ma_uint32 channels = 2, sampleRate = 44100;
};

ma_result streamRead(ma_data_source* ds, void* out, ma_uint64 frameCount, ma_uint64* framesRead) {
    auto* s = reinterpret_cast<StreamSource*>(ds);
    float* dst = static_cast<float*>(out);
    ma_uint64 done = 0;
    while (done < frameCount) {
        ma_uint32 n = static_cast<ma_uint32>(frameCount - done);
        void* src = nullptr;
        if (ma_pcm_rb_acquire_read(&s->rb, &n, &src) != MA_SUCCESS || n == 0) break;
        std::copy_n(static_cast<const float*>(src), n * s->channels, dst + done * s->channels);
        ma_pcm_rb_commit_read(&s->rb, n);
        done += n;
    }
    // Underrun: silence, never MA_AT_END (the sound would stop for good before the next push).
    std::fill(dst + done * s->channels, dst + frameCount * s->channels, 0.0f);
    if (framesRead) *framesRead = frameCount;
    return MA_SUCCESS;
}
ma_result streamSeek(ma_data_source*, ma_uint64) { return MA_SUCCESS; }
ma_result streamFormat(ma_data_source* ds, ma_format* fmt, ma_uint32* ch, ma_uint32* rate, ma_channel* map,
                       size_t mapCap) {
    auto* s = reinterpret_cast<StreamSource*>(ds);
    if (fmt) *fmt = ma_format_f32;
    if (ch) *ch = s->channels;
    if (rate) *rate = s->sampleRate;
    if (map) ma_channel_map_init_standard(ma_standard_channel_map_default, map, mapCap, s->channels);
    return MA_SUCCESS;
}
ma_result streamCursor(ma_data_source*, ma_uint64* cursor) {
    if (cursor) *cursor = 0;
    return MA_SUCCESS;
}
ma_result streamLength(ma_data_source*, ma_uint64* length) {
    if (length) *length = 0;   // unknown: a live stream
    return MA_NOT_IMPLEMENTED;
}
ma_data_source_vtable kStreamVtable = {streamRead, streamSeek, streamFormat, streamCursor, streamLength, nullptr, 0};
}  // namespace

struct AudioSystem::Impl {
    ma_engine engine;
    bool isInitialized = false;
    AudioSystemConfig config;

    // Bus tree: Master -> {SFX, Music, Voice} -> endpoint. Master MUST be a
    // real parent group: it used to be aliased onto groupSFX in getGroup(),
    // which made "master volume" silently duck only SFX — measured red by
    // AudioSystemTest.MasterVolumeZeroSilencesMusicChannel (Music at RMS 0.278
    // with Master=0) before this tree existed.
    ma_sound_group groupMaster;
    ma_sound_group groupSFX;
    ma_sound_group groupMusic;
    ma_sound_group groupVoice;
    ma_sound_group groupAmbience;
    ma_sound_group groupMovie;

    struct PooledSound {
        ma_sound sound; // Not a pointer, the struct itself
        std::string filePath;
        AudioChannel channel;
        uint64_t voiceId = 0;
        std::string eventId;
        std::string kind;
        bool endRecorded = false;
        bool oneShot = false;   // playLoop(loop=false): reaped from activeLoops when it ends
    };

    // Host-fed PCM streams (openStream): the source must outlive its sound, so both live here.
    struct Stream {
        StreamSource src;
        ma_sound sound;
    };
    std::unordered_map<int, std::unique_ptr<Stream>> streams;
    int nextStreamId = 1;

    // Sounds currently playing
    std::vector<std::shared_ptr<PooledSound>> activeSounds;
    
    // Sounds ready to be reused, keyed by file path
    std::unordered_map<std::string, std::vector<std::shared_ptr<PooledSound>>> availableSounds;

    // Background music (one track at a time, looping)
    std::shared_ptr<PooledSound> currentMusic;
    std::string currentMusicPath;

    // Outgoing music tracks still fading out (crossfade). Reaped in update()
    // once they stop; uninited there, never leaked.
    std::vector<std::shared_ptr<PooledSound>> fadingOutMusic;

    ma_sound_group* getGroup(AudioChannel channel) {
        switch (channel) {
            case AudioChannel::Master:   return &groupMaster;
            case AudioChannel::Music:    return &groupMusic;
            case AudioChannel::Voice:    return &groupVoice;
            case AudioChannel::Ambience: return &groupAmbience;
            case AudioChannel::Movie:    return &groupMovie;
            case AudioChannel::SFX:
            default: return &groupSFX;
        }
    }

    // Long-lived loops (ambience beds etc.), keyed by handle id.
    std::unordered_map<int, std::shared_ptr<PooledSound>> activeLoops;
    int nextLoopId = 1;

    uint64_t nextVoiceId = 1;
    uint64_t nextPlaybackSequence = 1;
    std::vector<AudioSystem::PlaybackEvent> playbackEvents;
    static constexpr size_t kMaxPlaybackEvents = 256;

    bool duckEnabled = true;
    bool duckActive = false;
    float duckMusicGain = 0.35f;
    float duckAmbienceGain = 0.60f;
    unsigned duckAttackMs = 120;
    unsigned duckReleaseMs = 450;

    void record(const char* type, const std::shared_ptr<PooledSound>& sound) {
        if (!sound) return;
        playbackEvents.push_back({nextPlaybackSequence++, sound->voiceId, type,
                                  sound->eventId, sound->filePath, sound->channel,
                                  sound->kind});
        if (playbackEvents.size() > kMaxPlaybackEvents)
            playbackEvents.erase(playbackEvents.begin(),
                                 playbackEvents.begin() +
                                     (playbackEvents.size() - kMaxPlaybackEvents));
    }

    void recordPolicy(const char* type) {
        playbackEvents.push_back({nextPlaybackSequence++, 0, type,
                                  "dialogue_ducking", "", AudioChannel::Voice,
                                  "policy"});
        if (playbackEvents.size() > kMaxPlaybackEvents) playbackEvents.erase(playbackEvents.begin());
    }

    void startMetadata(const std::shared_ptr<PooledSound>& sound,
                       const std::string& event, const char* kind) {
        sound->voiceId = nextVoiceId++;
        sound->eventId = event.empty() ? sound->filePath : event;
        sound->kind = kind;
        sound->endRecorded = false;
        record("started", sound);
    }

    void recordEnd(const std::shared_ptr<PooledSound>& sound) {
        if (sound && !sound->endRecorded) {
            record("ended", sound);
            sound->endRecorded = true;
        }
    }
};

AudioSystem::AudioSystem() : impl(std::make_unique<Impl>()) {}

AudioSystem::~AudioSystem() {
    shutdown();
}

bool AudioSystem::initialize(const AudioSystemConfig& config) {
    impl->config = config;

    // A default-constructed ma_engine_config is what ma_engine_init(NULL, ...)
    // builds internally, so the device path is unchanged by going through one.
    ma_engine_config engineConfig = ma_engine_config_init();
    if (config.deviceless) {
        engineConfig.noDevice   = MA_TRUE;
        engineConfig.channels   = config.channels;    // required without a device
        engineConfig.sampleRate = config.sampleRate;  // required without a device
    }

    ma_result result = ma_engine_init(&engineConfig, &impl->engine);
    if (result != MA_SUCCESS) {
        LOG_ERROR("Audio", "Failed to initialize audio engine.");
        return false;
    }

    // Bus tree: Master at the endpoint, category buses parented under it so
    // Master volume genuinely scales everything.
    ma_sound_group_init(&impl->engine, 0, NULL, &impl->groupMaster);
    ma_sound_group_init(&impl->engine, 0, &impl->groupMaster, &impl->groupSFX);
    ma_sound_group_init(&impl->engine, 0, &impl->groupMaster, &impl->groupMusic);
    ma_sound_group_init(&impl->engine, 0, &impl->groupMaster, &impl->groupVoice);
    ma_sound_group_init(&impl->engine, 0, &impl->groupMaster, &impl->groupAmbience);
    ma_sound_group_init(&impl->engine, 0, &impl->groupMaster, &impl->groupMovie);

    impl->isInitialized = true;
    if (s_outputMuted) {
        // --mute: the device output is silenced below every bus, so no setting or script can turn it back on.
        ma_engine_set_volume(&impl->engine, 0.0f);
        LOG_INFO("Audio", "Audio System Initialized (output muted: --mute).");
        return true;
    }
    LOG_INFO("Audio", "Audio System Initialized.");
    return true;
}

bool AudioSystem::s_outputMuted = false;
void AudioSystem::setOutputMuted(bool muted) { s_outputMuted = muted; }
bool AudioSystem::outputMuted() { return s_outputMuted; }

int AudioSystem::openStream(int sampleRate, int channels, AudioChannel channel, float volume) {
    if (!impl->isInitialized || sampleRate <= 0 || channels < 1 || channels > 8) return -1;
    auto st = std::make_unique<Impl::Stream>();
    st->src.channels = static_cast<ma_uint32>(channels);
    st->src.sampleRate = static_cast<ma_uint32>(sampleRate);
    if (ma_pcm_rb_init(ma_format_f32, st->src.channels, st->src.sampleRate, nullptr, nullptr, &st->src.rb) != MA_SUCCESS)
        return -1;
    ma_data_source_config dsc = ma_data_source_config_init();
    dsc.vtable = &kStreamVtable;
    if (ma_data_source_init(&dsc, &st->src.base) != MA_SUCCESS) {
        ma_pcm_rb_uninit(&st->src.rb);
        return -1;
    }
    if (ma_sound_init_from_data_source(&impl->engine, &st->src, MA_SOUND_FLAG_NO_SPATIALIZATION,
                                       impl->getGroup(channel), &st->sound) != MA_SUCCESS) {
        ma_data_source_uninit(&st->src.base);
        ma_pcm_rb_uninit(&st->src.rb);
        LOG_ERROR("Audio", "openStream: could not create the stream's sound");
        return -1;
    }
    ma_sound_set_volume(&st->sound, volume);
    ma_sound_start(&st->sound);
    const int id = impl->nextStreamId++;
    impl->streams.emplace(id, std::move(st));
    return id;
}

size_t AudioSystem::pushStream(int id, const float* interleaved, size_t frames) {
    auto it = impl->streams.find(id);
    if (it == impl->streams.end() || !interleaved) return 0;
    StreamSource& s = it->second->src;
    size_t done = 0;
    while (done < frames) {
        ma_uint32 n = static_cast<ma_uint32>(frames - done);
        void* dst = nullptr;
        if (ma_pcm_rb_acquire_write(&s.rb, &n, &dst) != MA_SUCCESS || n == 0) break;
        std::copy_n(interleaved + done * s.channels, n * s.channels, static_cast<float*>(dst));
        ma_pcm_rb_commit_write(&s.rb, n);
        done += n;
    }
    return done;
}

size_t AudioSystem::streamQueued(int id) const {
    auto it = impl->streams.find(id);
    return it == impl->streams.end() ? 0 : ma_pcm_rb_available_read(&it->second->src.rb);
}

void AudioSystem::closeStream(int id) {
    auto it = impl->streams.find(id);
    if (it == impl->streams.end()) return;
    ma_sound_stop(&it->second->sound);
    ma_sound_uninit(&it->second->sound);
    ma_data_source_uninit(&it->second->src.base);
    ma_pcm_rb_uninit(&it->second->src.rb);
    impl->streams.erase(it);
}

void AudioSystem::shutdown() {
    if (impl->isInitialized) {
        while (!impl->streams.empty()) closeStream(impl->streams.begin()->first);
        // Stop music first
        stopMusic();

        // Clean up ALL sounds — active ones included. Clearing activeSounds
        // without ma_sound_uninit leaked every still-playing decoder on exit.
        for (auto& sound : impl->activeSounds) {
            impl->recordEnd(sound);
            ma_sound_uninit(&sound->sound);
        }
        impl->activeSounds.clear();
        for (auto& sound : impl->fadingOutMusic) {
            impl->recordEnd(sound);
            ma_sound_uninit(&sound->sound);
        }
        impl->fadingOutMusic.clear();
        for (auto& pair : impl->activeLoops) {
            impl->recordEnd(pair.second);
            ma_sound_uninit(&pair.second->sound);
        }
        impl->activeLoops.clear();
        for (auto& pair : impl->availableSounds) {
            for (auto& sound : pair.second) {
                ma_sound_uninit(&sound->sound);
            }
        }
        impl->availableSounds.clear();

        // Children before parent, groups before engine.
        ma_sound_group_uninit(&impl->groupSFX);
        ma_sound_group_uninit(&impl->groupMusic);
        ma_sound_group_uninit(&impl->groupVoice);
        ma_sound_group_uninit(&impl->groupAmbience);
        ma_sound_group_uninit(&impl->groupMovie);
        ma_sound_group_uninit(&impl->groupMaster);

        ma_engine_uninit(&impl->engine);
        impl->isInitialized = false;
    }
}

size_t AudioSystem::renderFrames(float* out, size_t frameCount) {
    if (!impl->isInitialized || !impl->config.deviceless || !out) return 0;
    ma_uint64 framesRead = 0;
    ma_result result = ma_engine_read_pcm_frames(&impl->engine, out,
                                                 static_cast<ma_uint64>(frameCount), &framesRead);
    // MA_AT_END is still a valid partial read; anything else is a real failure.
    if (result != MA_SUCCESS && result != MA_AT_END) {
        LOG_ERROR("Audio", "renderFrames failed: " + std::string(ma_result_description(result)));
        return 0;
    }
    return static_cast<size_t>(framesRead);
}

void AudioSystem::update(const glm::vec3& listenerPos, const glm::vec3& listenerForward, const glm::vec3& listenerUp, const glm::vec3& listenerVelocity) {
    if (!impl->isInitialized) return;
    
    // Update listener 0 (default listener)
    ma_engine_listener_set_position(&impl->engine, 0, listenerPos.x, listenerPos.y, listenerPos.z);
    ma_engine_listener_set_direction(&impl->engine, 0, listenerForward.x, listenerForward.y, listenerForward.z);
    ma_engine_listener_set_world_up(&impl->engine, 0, listenerUp.x, listenerUp.y, listenerUp.z);
    ma_engine_listener_set_velocity(&impl->engine, 0, listenerVelocity.x, listenerVelocity.y, listenerVelocity.z);

    // Recycle finished sounds
    for (auto it = impl->activeSounds.begin(); it != impl->activeSounds.end(); ) {
        if (!ma_sound_is_playing(&(*it)->sound)) {
            // Sound finished, move to available
            impl->recordEnd(*it);
            impl->availableSounds[(*it)->filePath].push_back(*it);
            it = impl->activeSounds.erase(it);
        } else {
            ++it;
        }
    }

    // Reap one-shot handles (playLoop(loop=false)) that played to their end.
    for (auto it = impl->activeLoops.begin(); it != impl->activeLoops.end(); ) {
        if (it->second->oneShot && !ma_sound_is_playing(&it->second->sound)) {
            impl->recordEnd(it->second);
            ma_sound_uninit(&it->second->sound);
            it = impl->activeLoops.erase(it);
        } else {
            ++it;
        }
    }

    // Reap crossfaded-out music tracks once their fade completes.
    for (auto it = impl->fadingOutMusic.begin(); it != impl->fadingOutMusic.end(); ) {
        if (!ma_sound_is_playing(&(*it)->sound)) {
            impl->recordEnd(*it);
            ma_sound_uninit(&(*it)->sound);
            it = impl->fadingOutMusic.erase(it);
        } else {
            ++it;
        }
    }

    bool voiceActive = false;
    if (impl->duckEnabled) {
        for (const auto& sound : impl->activeSounds) {
            if (sound->channel == AudioChannel::Voice && ma_sound_is_playing(&sound->sound)) {
                voiceActive = true;
                break;
            }
        }
        if (!voiceActive) {
            for (const auto& [id, sound] : impl->activeLoops) {
                (void)id;
                if (sound->channel == AudioChannel::Voice && ma_sound_is_playing(&sound->sound)) {
                    voiceActive = true;
                    break;
                }
            }
        }
    }
    if (voiceActive != impl->duckActive) {
        impl->duckActive = voiceActive;
        const float musicTo = voiceActive ? impl->duckMusicGain : 1.0f;
        const float ambienceTo = voiceActive ? impl->duckAmbienceGain : 1.0f;
        const unsigned fadeMs = voiceActive ? impl->duckAttackMs : impl->duckReleaseMs;
        auto applyPolicyFade = [fadeMs](ma_sound_group* group, float target) {
            if (fadeMs == 0) {
                // A zero-length miniaudio fade can retain its begin value. A
                // one-frame constant fade is the explicit immediate setting.
                ma_sound_group_set_fade_in_pcm_frames(group, target, target, 1);
            } else {
                ma_sound_group_set_fade_in_milliseconds(
                    group, ma_sound_group_get_current_fade_volume(group), target, fadeMs);
            }
        };
        applyPolicyFade(&impl->groupMusic, musicTo);
        applyPolicyFade(&impl->groupAmbience, ambienceTo);
        impl->recordPolicy(voiceActive ? "duck_on" : "duck_off");
    }
}

void AudioSystem::playSound(const std::string& filePath, AudioChannel channel, float volume,
                            float pitch, const std::string& eventId) {
    if (!impl->isInitialized) return;

    std::shared_ptr<Impl::PooledSound> soundPtr;
    auto& pool = impl->availableSounds[filePath];
    
    // Find one with matching channel
    for (auto it = pool.begin(); it != pool.end(); ++it) {
        if ((*it)->channel == channel) {
            soundPtr = *it;
            pool.erase(it);
            break;
        }
    }
    
    if (soundPtr) {
        ma_sound_seek_to_pcm_frame(&soundPtr->sound, 0);
    } else {
        soundPtr = std::make_shared<Impl::PooledSound>();
        soundPtr->filePath = filePath;
        soundPtr->channel = channel;
        ma_result result = ma_sound_init_from_file(&impl->engine, filePath.c_str(), 0, impl->getGroup(channel), NULL, &soundPtr->sound);
        if (result != MA_SUCCESS) {
            LOG_ERROR("Audio", "Failed to load sound: " + filePath);
            return;
        }
    }

    ma_sound_set_spatialization_enabled(&soundPtr->sound, MA_FALSE);
    ma_sound_set_volume(&soundPtr->sound, volume);
    ma_sound_set_pitch(&soundPtr->sound, pitch);
    ma_sound_start(&soundPtr->sound);
    impl->startMetadata(soundPtr, eventId, "one_shot");
    impl->activeSounds.push_back(soundPtr);
}

void AudioSystem::playSound3D(const std::string& filePath, const glm::vec3& position,
                              AudioChannel channel, float volume,
                              const glm::vec3& velocity, float pitch, float minDistance,
                              const std::string& eventId, float maxDistance) {
    if (!impl->isInitialized) return;

    // Audibility cull. With the inverse attenuation model (gain =
    // minDistance/distance, minDistance = 1 world unit = 1 m — see
    // docs/FineVoxelItems.md: 81 fine cells x 1.23 cm ≈ 1 m per cube), a sound
    // whose effective gain lands below -60 dB is inaudible by the same
    // convention that defines reverberation time (RT60: a level 60 dB down is
    // "decayed to silence", Sabine). miniaudio's default maxDistance is
    // FLT_MAX, so without this check a sound 10 km away still claims a decoder
    // and mixes at ~-80 dB until it ends. Cull it instead of starting it:
    // effective gain = volume * (1/distance) < 10^(-60/20) = 0.001
    //   => inaudible beyond volume * 1000 m.
    {
        ma_vec3f lp = ma_engine_listener_get_position(&impl->engine, 0);
        glm::vec3 toSource = position - glm::vec3(lp.x, lp.y, lp.z);
        float dist = glm::length(toSource);
        constexpr float kInaudibleGain = 0.001f;  // -60 dB
        // Effective inverse-model gain: volume * minDistance / dist.
        if (maxDistance > minDistance && dist >= maxDistance) return;   // linear rolloff: silent there
        if (maxDistance <= minDistance && dist > minDistance && (volume * minDistance / dist) < kInaudibleGain) {
            return;  // would be inaudible — don't burn a voice on it
        }
    }

    std::shared_ptr<Impl::PooledSound> soundPtr;

    // Try to get from pool
    auto& pool = impl->availableSounds[filePath];
    
    // Find one with matching channel
    for (auto it = pool.begin(); it != pool.end(); ++it) {
        if ((*it)->channel == channel) {
            soundPtr = *it;
            pool.erase(it);
            break;
        }
    }

    if (soundPtr) {
        // Reset and configure
        ma_sound_seek_to_pcm_frame(&soundPtr->sound, 0);
    } else {
        // Create new
        soundPtr = std::make_shared<Impl::PooledSound>();
        soundPtr->filePath = filePath;
        soundPtr->channel = channel;
        
        ma_result result = ma_sound_init_from_file(&impl->engine, filePath.c_str(), 0, impl->getGroup(channel), NULL, &soundPtr->sound);
        if (result != MA_SUCCESS) {
            LOG_ERROR("Audio", "Failed to load sound: " + filePath);
            return;
        }
    }

    // Configure 3D
    ma_sound_set_position(&soundPtr->sound, position.x, position.y, position.z);
    ma_sound_set_velocity(&soundPtr->sound, velocity.x, velocity.y, velocity.z);
    ma_sound_set_volume(&soundPtr->sound, volume);
    ma_sound_set_pitch(&soundPtr->sound, pitch);
    ma_sound_set_min_distance(&soundPtr->sound, minDistance);  // set ALWAYS: pooled sounds carry the last value
    // max distance: linear rolloff from full volume at minDistance to silence at maxDistance (authored ambient
    // emitters); otherwise the inverse model with no limit (pooled sounds carry the last value: set both always)
    if (maxDistance > minDistance) {
        ma_sound_set_attenuation_model(&soundPtr->sound, ma_attenuation_model_linear);
        ma_sound_set_max_distance(&soundPtr->sound, maxDistance);
    } else {
        ma_sound_set_attenuation_model(&soundPtr->sound, ma_attenuation_model_inverse);
        ma_sound_set_max_distance(&soundPtr->sound, 3.402823466e+38f);
    }
    ma_sound_set_spatialization_enabled(&soundPtr->sound, MA_TRUE);
    
    ma_sound_start(&soundPtr->sound);
    impl->startMetadata(soundPtr, eventId, "one_shot");
    impl->activeSounds.push_back(soundPtr);
}

int AudioSystem::playLoop(const std::string& filePath, AudioChannel channel, float volume,
                          unsigned fadeInMs, const glm::vec3* position,
                          const std::string& eventId, bool loop, float minDistance, float maxDistance,
                          float pitch) {
    if (!impl->isInitialized) return -1;

    auto soundPtr = std::make_shared<Impl::PooledSound>();
    soundPtr->filePath = filePath;
    soundPtr->channel = channel;
    // Long beds stream (see streamFlagFor); short loops are held in memory so their files stay replaceable.
    ma_result result = ma_sound_init_from_file(&impl->engine, filePath.c_str(),
                                               streamFlagFor(filePath),
                                               impl->getGroup(channel), NULL, &soundPtr->sound);
    if (result != MA_SUCCESS) {
        LOG_ERROR("Audio", "Failed to load loop: " + filePath);
        return -1;
    }

    ma_sound_set_looping(&soundPtr->sound, loop ? MA_TRUE : MA_FALSE);
    soundPtr->oneShot = !loop;
    ma_sound_set_volume(&soundPtr->sound, volume);
    ma_sound_set_pitch(&soundPtr->sound, pitch);
    if (position) {
        ma_sound_set_position(&soundPtr->sound, position->x, position->y, position->z);
        ma_sound_set_spatialization_enabled(&soundPtr->sound, MA_TRUE);
        ma_sound_set_min_distance(&soundPtr->sound, minDistance);
        if (maxDistance > minDistance) {   // linear rolloff to silence at maxDistance (authored emitters)
            ma_sound_set_attenuation_model(&soundPtr->sound, ma_attenuation_model_linear);
            ma_sound_set_max_distance(&soundPtr->sound, maxDistance);
        }
    } else {
        ma_sound_set_spatialization_enabled(&soundPtr->sound, MA_FALSE);
    }
    if (fadeInMs > 0) {
        ma_sound_set_fade_in_milliseconds(&soundPtr->sound, 0.0f, 1.0f, fadeInMs);
    }
    ma_sound_start(&soundPtr->sound);
    impl->startMetadata(soundPtr, eventId, loop ? "loop" : "line");

    int id = impl->nextLoopId++;
    impl->activeLoops.emplace(id, std::move(soundPtr));
    return id;
}

void AudioSystem::stopLoop(int id, unsigned fadeOutMs) {
    if (!impl->isInitialized) return;
    auto it = impl->activeLoops.find(id);
    if (it == impl->activeLoops.end()) return;

    if (fadeOutMs > 0) {
        // Reuses the fading-music reaper in update(): the loop keeps playing
        // through its fade, then is uninited once ma reports it stopped.
        ma_sound_stop_with_fade_in_milliseconds(&it->second->sound, fadeOutMs);
        impl->record("stopping", it->second);
        impl->fadingOutMusic.push_back(it->second);
    } else {
        ma_sound_stop(&it->second->sound);
        impl->recordEnd(it->second);
        ma_sound_uninit(&it->second->sound);
    }
    impl->activeLoops.erase(it);
}

size_t AudioSystem::activeLoopCount() const {
    return impl->activeLoops.size();
}

bool AudioSystem::isLoopActive(int id) const {
    return impl->activeLoops.count(id) > 0;
}

void AudioSystem::playMusic(const std::string& filePath, float volume, unsigned fadeMs,
                            const std::string& eventId) {
    if (!impl->isInitialized) return;

    // Stop current music if playing (fades out under a crossfade)
    stopMusic(fadeMs);

    auto soundPtr = std::make_shared<Impl::PooledSound>();
    soundPtr->filePath = filePath;
    soundPtr->channel = AudioChannel::Music;
    // Long tracks page-stream from disk (see streamFlagFor); short ones are held in memory so their files stay
    // replaceable while the editor runs.
    ma_result result = ma_sound_init_from_file(&impl->engine, filePath.c_str(), streamFlagFor(filePath),
                                               impl->getGroup(AudioChannel::Music), NULL, &soundPtr->sound);
    if (result != MA_SUCCESS) {
        LOG_ERROR("Audio", "Failed to load music: " + filePath);
        return;
    }

    ma_sound_set_looping(&soundPtr->sound, MA_TRUE);
    ma_sound_set_spatialization_enabled(&soundPtr->sound, MA_FALSE);
    ma_sound_set_volume(&soundPtr->sound, volume);
    if (fadeMs > 0) {
        // Fade multiplier ramps 0 -> 1 on top of the volume set above.
        ma_sound_set_fade_in_milliseconds(&soundPtr->sound, 0.0f, 1.0f, fadeMs);
    }
    ma_sound_start(&soundPtr->sound);
    impl->startMetadata(soundPtr, eventId, "music");

    impl->currentMusic = soundPtr;
    impl->currentMusicPath = filePath;
    LOG_INFO("Audio", "Playing music: " + filePath);
}

void AudioSystem::stopMusic(unsigned fadeMs) {
    if (!impl->isInitialized) return;
    if (impl->currentMusic) {
        if (fadeMs > 0) {
            // Fade out, keep the handle alive until it actually stops —
            // update() reaps + uninits it. Hard-uniniting here is the old
            // pop-on-every-transition behavior.
            ma_sound_stop_with_fade_in_milliseconds(&impl->currentMusic->sound, fadeMs);
            impl->record("stopping", impl->currentMusic);
            impl->fadingOutMusic.push_back(impl->currentMusic);
        } else {
            ma_sound_stop(&impl->currentMusic->sound);
            impl->recordEnd(impl->currentMusic);
            ma_sound_uninit(&impl->currentMusic->sound);
        }
        impl->currentMusic.reset();
        impl->currentMusicPath.clear();
    }
}

bool AudioSystem::isMusicPlaying() const {
    if (!impl->isInitialized || !impl->currentMusic) return false;
    return ma_sound_is_playing(&impl->currentMusic->sound) == MA_TRUE;
}

std::string AudioSystem::getMusicTrack() const {
    return impl->currentMusicPath;
}

void AudioSystem::setChannelVolume(AudioChannel channel, float volume) {
    if (!impl->isInitialized) return;
    ma_sound_group_set_volume(impl->getGroup(channel), volume);
}

float AudioSystem::getChannelVolume(AudioChannel channel) const {
    if (!impl->isInitialized) return 0.0f;
    return ma_sound_group_get_volume(impl->getGroup(channel));
}

glm::vec3 AudioSystem::getListenerPosition() const {
    if (!impl->isInitialized) return glm::vec3(0.0f);
    ma_vec3f p = ma_engine_listener_get_position(&impl->engine, 0);
    return glm::vec3(p.x, p.y, p.z);
}

size_t AudioSystem::activeSoundCount() const {
    return impl->activeSounds.size();
}

size_t AudioSystem::pooledSoundCount() const {
    size_t n = 0;
    for (const auto& pair : impl->availableSounds) n += pair.second.size();
    return n;
}

const char* AudioSystem::channelName(AudioChannel channel) {
    switch (channel) {
        case AudioChannel::Master: return "master";
        case AudioChannel::SFX: return "sfx";
        case AudioChannel::Music: return "music";
        case AudioChannel::Voice: return "voice";
        case AudioChannel::Ambience: return "ambience";
        case AudioChannel::Movie: return "movie";
    }
    return "unknown";
}

std::vector<AudioSystem::PlaybackEvent> AudioSystem::playbackEvents(uint64_t since,
                                                                    size_t limit) const {
    std::vector<PlaybackEvent> out;
    if (limit == 0) return out;
    for (const auto& event : impl->playbackEvents) {
        if (event.sequence <= since) continue;
        out.push_back(event);
        if (out.size() >= limit) break;
    }
    return out;
}

std::vector<AudioSystem::ActivePlayback> AudioSystem::activePlaybacks() const {
    std::vector<ActivePlayback> out;
    auto add = [&](const std::shared_ptr<Impl::PooledSound>& sound) {
        if (!sound || !ma_sound_is_playing(&sound->sound)) return;
        out.push_back({sound->voiceId, sound->eventId, sound->filePath,
                       sound->channel, sound->kind});
    };
    for (const auto& sound : impl->activeSounds) add(sound);
    add(impl->currentMusic);
    for (const auto& sound : impl->fadingOutMusic) add(sound);
    for (const auto& [id, sound] : impl->activeLoops) { (void)id; add(sound); }
    return out;
}

uint64_t AudioSystem::latestPlaybackSequence() const {
    return impl->nextPlaybackSequence > 0 ? impl->nextPlaybackSequence - 1 : 0;
}

void AudioSystem::setDialogueDucking(bool enabled, float musicGain, float ambienceGain,
                                     unsigned attackMs, unsigned releaseMs) {
    impl->duckEnabled = enabled;
    impl->duckMusicGain = std::clamp(musicGain, 0.0f, 1.0f);
    impl->duckAmbienceGain = std::clamp(ambienceGain, 0.0f, 1.0f);
    impl->duckAttackMs = attackMs;
    impl->duckReleaseMs = releaseMs;
    if (!enabled && impl->duckActive) {
        impl->duckActive = false;
        if (releaseMs == 0) {
            ma_sound_group_set_fade_in_pcm_frames(&impl->groupMusic, 1.0f, 1.0f, 1);
            ma_sound_group_set_fade_in_pcm_frames(&impl->groupAmbience, 1.0f, 1.0f, 1);
        } else {
            ma_sound_group_set_fade_in_milliseconds(
                &impl->groupMusic, ma_sound_group_get_current_fade_volume(&impl->groupMusic),
                1.0f, releaseMs);
            ma_sound_group_set_fade_in_milliseconds(
                &impl->groupAmbience, ma_sound_group_get_current_fade_volume(&impl->groupAmbience),
                1.0f, releaseMs);
        }
        impl->recordPolicy("duck_off");
    }
}

bool AudioSystem::dialogueDuckingActive() const { return impl->duckActive; }

float AudioSystem::channelPolicyGain(AudioChannel channel) const {
    if (!impl->isInitialized) return 1.0f;
    return ma_sound_group_get_current_fade_volume(impl->getGroup(channel));
}

void AudioSystem::preloadSound(const std::string& filePath) {
    if (!impl->isInitialized) return;
    
    auto soundPtr = std::make_shared<Impl::PooledSound>();
    soundPtr->filePath = filePath;
    soundPtr->channel = AudioChannel::SFX; // Default to SFX for preload
    // Use DECODE flag to force loading into memory if we are preloading
    ma_result result = ma_sound_init_from_file(&impl->engine, filePath.c_str(), MA_SOUND_FLAG_DECODE, impl->getGroup(AudioChannel::SFX), NULL, &soundPtr->sound);
    if (result == MA_SUCCESS) {
        impl->availableSounds[filePath].push_back(soundPtr);
    }
}

} // namespace Core
} // namespace Phyxel
