#include "core/EngineRuntime.h"
#include "core/PerfCapture.h"
#include <algorithm>
#include "core/GameCallbacks.h"
#include "core/AssetManager.h"
#include "core/CrashHandler.h"
#include "core/WorldInitializer.h"
#include "core/AudioSystem.h"
#include "core/SoundRegistry.h"
#include "core/AmbienceDirector.h"
#include "core/AmbientEmitters.h"
#include <filesystem>
#include "core/WorldGenerator.h"
#include "ai/TTSService.h"
#include "core/LocationRegistry.h"
#include "core/SceneManager.h"
#include "ui/WindowManager.h"
#include "ui/ImGuiRenderer.h"
#include "ui/GameMenuRenderer.h"
#include "input/InputManager.h"
#include "vulkan/VulkanDevice.h"
#include "vulkan/RenderPipeline.h"
#include "physics/PhysicsWorld.h"
#include "graphics/Camera.h"
#include "graphics/CameraManager.h"
#include "core/ChunkManager.h"
#include "utils/Timer.h"
#include "utils/PerformanceProfiler.h"
#include "utils/PerformanceMonitor.h"
#include "utils/Logger.h"
#include <GLFW/glfw3.h>
#include <thread>
#include <chrono>

namespace Phyxel {
namespace Core {

// ============================================================================
// Construction / Destruction
// ============================================================================

EngineRuntime::EngineRuntime() = default;

EngineRuntime::~EngineRuntime() {
    shutdown();
}

// ============================================================================
// Lifecycle
// ============================================================================

bool EngineRuntime::initialize(const EngineConfig& config) {
    if (initialized_) {
        LOG_WARN("EngineRuntime", "Already initialized — ignoring duplicate call");
        return true;
    }

    config_ = config;

    // Last-chance crash reporter: crashes/crash_<stamp>.{txt,dmp} with a symbolized
    // stack (Ravenmere G-130 — a shipped game's 0xC0000005 was otherwise a blank
    // "faulting module: unknown" event-log row).
    CrashHandler::install("crashes");

    // Initialize global AssetManager from config
    AssetManager::instance().initialize(config_);

    // -- Create subsystems that need no dependencies first --
    performanceProfiler_ = std::make_unique<PerformanceProfiler>();
    perfCapture_ = std::make_unique<Core::PerfCapture>();
    perfCapture_->attachProfiler(performanceProfiler_.get());
    performanceMonitor_  = std::make_unique<Utils::PerformanceMonitor>();
    imguiRenderer_       = std::make_unique<UI::ImGuiRenderer>();
    inputManager_        = std::make_unique<Input::InputManager>();

    // -- Create core components --
    windowManager_          = std::make_unique<UI::WindowManager>();
    vulkanDevice_           = std::make_unique<Vulkan::VulkanDevice>();
    renderPipeline_         = std::make_unique<Vulkan::RenderPipeline>(*vulkanDevice_);
    dynamicRenderPipeline_  = std::make_unique<Vulkan::RenderPipeline>(*vulkanDevice_);
    physicsWorld_           = std::make_unique<Physics::PhysicsWorld>();
    timer_                  = std::make_unique<Timer>();
    chunkManager_           = std::make_unique<ChunkManager>();
    audioSystem_            = std::make_unique<AudioSystem>();

    if (!audioSystem_->initialize()) {
        LOG_ERROR("EngineRuntime", "Failed to initialize AudioSystem");
        // Non-critical — continue
    }

    // Sound event catalog (resources/sounds/sounds.json) — gameplay names
    // events, the catalog names files. Non-critical: a missing catalog logs
    // and playEvent() no-ops (call sites keep their direct-file fallback).
    soundRegistry_ = std::make_unique<SoundRegistry>();
    soundRegistry_->setAudioSystem(audioSystem_.get());
    soundRegistry_->load(AssetManager::instance().resolveSound("sounds.json"));

    // Biome soundscapes: bed + scatter per biome at the listener column.
    // Non-critical (missing config = no ambience); the biome sampler goes
    // through the streaming generator, so non-streaming worlds simply hold
    // silence (sampler returns false).
    // Authored positional emitters (game.json "ambient_emitters"): loaded by the host with the level, ticked with
    // the listener in both hosts (feedback 2026-12-18 EndarSpire2).
    ambientEmitters_ = std::make_unique<AmbientEmitters>();
    {
        auto chan = [](const std::string& c) { return c == "sfx" ? AudioChannel::SFX : AudioChannel::Ambience; };
        ambientEmitters_->setPlayer(
            [this, chan](const std::string& f, const glm::vec3& p, const std::string& c, float v, float pi, float mn,
                         float mx) {
                if (!audioSystem_) return false;
                audioSystem_->playSound3D(f, p, chan(c), v, glm::vec3(0.0f), pi, mn, "ambient_emitter", mx);
                return true;
            },
            [this, chan](const std::string& f, const glm::vec3& p, const std::string& c, float v, float pi, float mn,
                         float mx) {
                return audioSystem_ ? audioSystem_->playLoop(f, chan(c), v, 1000, &p, "ambient_emitter", true, mn, mx, pi)
                                    : -1;
            },
            [this](int id) { if (audioSystem_) audioSystem_->stopLoop(id, 1000); });
        ambientEmitters_->setResolver([](const std::string& name) -> std::string {
            const std::string r = AssetManager::instance().resolveSound(name);
            std::error_code ec;
            return std::filesystem::is_regular_file(r, ec) ? r : std::string();
        });
    }
    ambienceDirector_ = std::make_unique<AmbienceDirector>();
    ambienceDirector_->setAudioSystem(audioSystem_.get());
    ambienceDirector_->setSoundRegistry(soundRegistry_.get());
    ambienceDirector_->load(AssetManager::instance().resolveSound("ambience.json"));
    ambienceDirector_->setBiomeSampler(
        [this](float x, float z, AmbienceDirector::BiomeSample& out) -> bool {
            WorldGenerator* gen =
                chunkManager_ ? chunkManager_->getStreamingGenerator() : nullptr;
            if (!gen) return false;
            auto col = gen->sampleSurface(static_cast<int>(std::floor(x)),
                                          static_cast<int>(std::floor(z)));
            const auto& biomes = gen->getBiomes();
            if (col.biomeIndex < 0 || col.biomeIndex >= static_cast<int>(biomes.size()))
                return false;
            out.biome    = biomes[col.biomeIndex].name;
            out.surfaceY = col.surfaceY;
            return true;
        });

    // Local Piper TTS for NPC voices. Non-critical: no-ops if assets are absent.
    ttsService_ = std::make_unique<AI::TTSService>();
    ttsService_->initialize(audioSystem_.get(), AI::TTSConfig{});

    // -- WorldInitializer orchestrates the complex init sequence --
    worldInitializer_ = std::make_unique<WorldInitializer>(
        windowManager_.get(),
        inputManager_.get(),
        vulkanDevice_.get(),
        renderPipeline_.get(),
        dynamicRenderPipeline_.get(),
        physicsWorld_.get(),
        timer_.get(),
        chunkManager_.get(),
        performanceProfiler_.get(),
        performanceMonitor_.get(),
        imguiRenderer_.get(),
        &config_
    );

    if (!worldInitializer_->initialize()) {
        LOG_ERROR("EngineRuntime", "WorldInitializer failed!");
        return false;
    }

    // -- Camera (uses InputManager state set by WorldInitializer) --
    auto camPos = inputManager_->getCameraPosition();
    float yaw   = inputManager_->getYaw();
    float pitch  = inputManager_->getPitch();
    camera_ = std::make_unique<Graphics::Camera>(
        camPos, glm::vec3(0.0f, 1.0f, 0.0f), yaw, pitch);
    camera_->setMode(Graphics::CameraMode::Free);
    cameraManager_ = std::make_unique<Graphics::CameraManager>(camera_.get());

    // Location registry for named world locations
    locationRegistry_ = std::make_unique<Core::LocationRegistry>();

    // Scene manager for multi-scene games
    sceneManager_ = std::make_unique<Core::SceneManager>();
    sceneManager_->setWorldsDir(config_.worldsDir);

    // Game menu renderer — activated when a Menu-type scene is loaded
    gameMenuRenderer_ = std::make_unique<UI::GameMenuRenderer>();
    gameMenuRenderer_->onTransitionScene = [this](const std::string& sceneId) {
        if (sceneManager_) sceneManager_->transitionTo(sceneId);
    };
    gameMenuRenderer_->onQuit = [this]() { quit(); };

    // Sync InputManager with Camera state
    inputManager_->setCameraPosition(camera_->getPosition());
    inputManager_->setYawPitch(camera_->getYaw(), camera_->getPitch());

    initialized_ = true;
    lastFrameTime_ = glfwGetTime();
    LOG_INFO("EngineRuntime", "Engine runtime initialized successfully");
    return true;
}

void EngineRuntime::run(GameCallbacks& game) {
    if (!initialized_) {
        LOG_ERROR("EngineRuntime", "Cannot run — not initialized");
        return;
    }

    // Wire scene-lifecycle callbacks so GameMenuRenderer activates on menu scenes
    // and GameCallbacks gets notified of scene transitions.
    if (sceneManager_) {
        Core::SceneCallbacks cbs;
        cbs.onMenuSceneLoaded = [this, &game](const Core::SceneDefinition& sceneDef) {
            if (gameMenuRenderer_ && !sceneDef.menuLayout.is_null()) {
                gameMenuRenderer_->load(sceneDef.menuLayout, vulkanDevice_.get());
            }
            game.onMenuSceneLoaded(*this, sceneDef.id);
        };
        // Synthetic input must not survive a scene change: a held walk key injected by
        // a harness before the transition would otherwise drive the freshly spawned
        // character through the first (long) frames of the new scene (G-81).
        cbs.onTransitionBegin = [this]() {
            if (inputManager_) inputManager_->releaseAllInjected();
        };
        cbs.onSceneReady = [this, &game](const std::string& sceneId) {
            // Leaving a menu scene — unload the renderer
            const auto* active = sceneManager_->getActiveScene();
            if (!active || active->sceneType != Core::SceneType::Menu) {
                if (gameMenuRenderer_) gameMenuRenderer_->unload();
            }
            game.onSceneReady(*this, sceneId);
        };
        sceneManager_->setCallbacks(cbs);
    }

    if (!game.onInitialize(*this)) {
        LOG_ERROR("EngineRuntime", "GameCallbacks::onInitialize() failed");
        return;
    }

    quitRequested_ = false;

    while (!shouldClose()) {
        float dt = beginFrame();
        game.onHandleInput(*this);
        game.onUpdate(*this, dt);
        game.onRender(*this);
        endFrame();
    }

    game.onShutdown();
    game.onBeforeEngineShutdown();
    shutdown();
}

void EngineRuntime::shutdown() {
    if (!initialized_) return;
    initialized_ = false;

    LOG_INFO("EngineRuntime", "Shutting down core engine...");

    // ImGui must be cleaned up before Vulkan device
    if (imguiRenderer_) imguiRenderer_->cleanup();

    // Game menu renderer (may hold Vulkan textures — cleanup before device)
    if (gameMenuRenderer_) {
        gameMenuRenderer_->unload();
        gameMenuRenderer_.reset();
    }

    // Render pipelines hold Vulkan resources
    if (renderPipeline_)        renderPipeline_->cleanup();
    if (dynamicRenderPipeline_) dynamicRenderPipeline_->cleanup();

    // Save and clean up chunks before Vulkan device goes away
    if (chunkManager_) {
        // (Today's dirty chunks were saved here; the Chunk store went with D4.)

        LOG_INFO("EngineRuntime", "Cleaning up chunk resources...");
        auto cleanStart = std::chrono::steady_clock::now();
        chunkManager_->cleanup();
        auto cleanEnd = std::chrono::steady_clock::now();
        auto cleanMs = std::chrono::duration_cast<std::chrono::milliseconds>(cleanEnd - cleanStart).count();
        LOG_INFO("EngineRuntime", "Chunk cleanup complete ({} ms)", cleanMs);
    }

    // Vulkan device
    if (vulkanDevice_) vulkanDevice_->cleanup();

    // Physics
    if (physicsWorld_) physicsWorld_->cleanup();

    // TTS worker calls into AudioSystem — stop it before audio goes away.
    if (ttsService_) { ttsService_->shutdown(); ttsService_.reset(); }

    // Audio (director + registry first — they hold raw AudioSystem pointers)
    ambienceDirector_.reset();
    soundRegistry_.reset();
    audioSystem_.reset();

    // Window (GLFW)
    windowManager_.reset();

    // Release remaining subsystems
    cameraManager_.reset();
    camera_.reset();
    worldInitializer_.reset();
    renderPipeline_.reset();
    dynamicRenderPipeline_.reset();
    vulkanDevice_.reset();
    physicsWorld_.reset();
    timer_.reset();
    chunkManager_.reset();
    imguiRenderer_.reset();
    inputManager_.reset();
    performanceProfiler_.reset();
    performanceMonitor_.reset();

    LOG_INFO("EngineRuntime", "Core engine shut down");
}

void EngineRuntime::quit() {
    quitRequested_ = true;
}

// ============================================================================
// Manual frame control
// ============================================================================

// Longest simulation step one frame may take (matches the editor's MAX_DELTA).
static constexpr float kMaxFrameDelta = 0.25f;

float EngineRuntime::beginFrame() {
    performanceProfiler_->startFrame();

    // Reset mouse delta + last frame's typed chars before polling new events
    // (pollEvents re-fills typedChars via the GLFW char callback this frame).
    if (inputManager_) { inputManager_->resetMouseDelta(); inputManager_->clearTypedChars(); }

    // Poll GLFW events
    windowManager_->pollEvents();

    // Compute delta time from wall clock
    double currentTime = glfwGetTime();
    float dt = static_cast<float>(currentTime - lastFrameTime_);
    lastFrameTime_ = currentTime;
    // Clamp the step exactly as the editor loop does (Application MAX_DELTA): a stall
    // (scene load, NavGraph build behind the loading screen, a debugger break) must not
    // be replayed as seconds of simulation in one frame - the shipped Ravenmere build
    // handed a ~7 s delta to every subsystem after a scene re-entry (G-81).
    dt = std::min(dt, kMaxFrameDelta);
    lastDeltaTime_ = dt;

    timer_->update();
    // Chunk streaming pump (2026-09-23, Ravenmere G-177). Streaming was pumped ONLY by the
    // editor's Application loop, so a shipped game with a streaming world configured its
    // generator, drew far terrain from it - and never streamed a single chunk (the surround
    // L4's first "after": 40 far tiles, the same 2 resident chunks as before, the heightmap
    // starting right at the last chunk). Same defect family as the audio listener above and
    // the missing pathfinder (53a361c9). Mirrors Application.cpp ~4158-4175: anchor + view
    // cone from the camera, a full pump every 2nd frame (>= frames in flight, the
    // frame-deferred-deletion contract of unloadDistantChunks), landings drained between.
    // Runs at the START of the frame like the editor (its pump precedes render()); the first
    // cut ran it in endFrame, after the submit, and the shipped town went VK_ERROR_DEVICE_LOST
    // within a second of streamed chunks landing.
    // (Today's chunk streaming pump ran here; it went with the Chunk store in D4.)

    return dt;
}

void EngineRuntime::endFrame() {
    performanceProfiler_->endFrame();
    // Standalone games: the benchmark capture runs here (the editor calls it from its own loop).
    if (perfCapture_) perfCapture_->onFrameEnd(chunkManager_.get(), cameraManager_.get(), camera_.get());
    // Feed the frame delta into PerformanceMonitor so getCurrentFrameTiming()/fps
    // is populated for standalone games too (the editor does this in its own loop).
    // Powers an in-game FPS readout and the test API's /api/debug/engine_timing.
    if (performanceMonitor_) performanceMonitor_->updateFrameTiming(lastDeltaTime_);

    // Drive the audio listener from the engine camera + recycle finished sounds.
    // This MUST live in the engine frame loop, not the editor's: before this,
    // AudioSystem::update() was called only from the editor's Application loop,
    // so packaged games (a) never moved the listener — every 3D sound panned
    // relative to the world origin — and (b) never recycled finished sounds,
    // leaking one live decoder per playSound call, unbounded. Same defect family
    // as "shipped games had NO pathfinder at all" (53a361c9). The editor runs
    // its own loop and never calls endFrame(), so this does not double-update.
    if (audioSystem_ && camera_) {
        const glm::vec3 pos = camera_->getPosition();
        glm::vec3 velocity(0.0f);
        if (hasLastListenerPos_ && lastDeltaTime_ > 0.0f) {
            velocity = (pos - lastListenerPos_) / lastDeltaTime_;
        }
        lastListenerPos_    = pos;
        hasLastListenerPos_ = true;
        audioSystem_->update(pos, camera_->getFront(), camera_->getUp(), velocity);

        // Biome soundscape follows the same listener.
        if (ambienceDirector_) ambienceDirector_->update(lastDeltaTime_, pos);
        if (ambientEmitters_) ambientEmitters_->update(lastDeltaTime_, pos);
    }

    ++frameCount_;
}

bool EngineRuntime::shouldClose() const {
    if (quitRequested_) return true;
    if (windowManager_) return windowManager_->shouldClose();
    return true;
}

// ============================================================================
// Accessors
// ============================================================================

UI::WindowManager*          EngineRuntime::getWindowManager()          const { return windowManager_.get(); }
Vulkan::VulkanDevice*       EngineRuntime::getVulkanDevice()           const { return vulkanDevice_.get(); }
Vulkan::RenderPipeline*     EngineRuntime::getRenderPipeline()         const { return renderPipeline_.get(); }
Vulkan::RenderPipeline*     EngineRuntime::getDynamicRenderPipeline()  const { return dynamicRenderPipeline_.get(); }
Physics::PhysicsWorld*      EngineRuntime::getPhysicsWorld()           const { return physicsWorld_.get(); }
Timer*                      EngineRuntime::getTimer()                  const { return timer_.get(); }
ChunkManager*               EngineRuntime::getChunkManager()           const { return chunkManager_.get(); }
AudioSystem*                EngineRuntime::getAudioSystem()            const { return audioSystem_.get(); }
SoundRegistry*              EngineRuntime::getSoundRegistry()          const { return soundRegistry_.get(); }
AmbienceDirector*           EngineRuntime::getAmbienceDirector()       const { return ambienceDirector_.get(); }
AmbientEmitters*            EngineRuntime::getAmbientEmitters()        const { return ambientEmitters_.get(); }
AI::TTSService*             EngineRuntime::getTTSService()             const { return ttsService_.get(); }
Input::InputManager*        EngineRuntime::getInputManager()           const { return inputManager_.get(); }
UI::ImGuiRenderer*          EngineRuntime::getImGuiRenderer()          const { return imguiRenderer_.get(); }
PerformanceProfiler*        EngineRuntime::getPerformanceProfiler()    const { return performanceProfiler_.get(); }
Utils::PerformanceMonitor*  EngineRuntime::getPerformanceMonitor()     const { return performanceMonitor_.get(); }
Graphics::Camera*           EngineRuntime::getCamera()                 const { return camera_.get(); }
Graphics::CameraManager*    EngineRuntime::getCameraManager()          const { return cameraManager_.get(); }
Core::PerfCapture* EngineRuntime::getPerfCapture() const { return perfCapture_.get(); }
Core::LocationRegistry*     EngineRuntime::getLocationRegistry()       const { return locationRegistry_.get(); }
Core::SceneManager*         EngineRuntime::getSceneManager()           const { return sceneManager_.get(); }
UI::GameMenuRenderer*       EngineRuntime::getGameMenuRenderer()       const { return gameMenuRenderer_.get(); }

} // namespace Core
} // namespace Phyxel
