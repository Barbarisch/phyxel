#include "MinimalGame.h"
#include "core/ChunkManager.h"
#include "core/voxfound/VoxFoundWorld.h"
#include "core/GameSettings.h"
#include "graphics/Camera.h"
#include "graphics/CameraManager.h"
#include "graphics/RenderCoordinator.h"
#include "input/InputManager.h"
#include "vulkan/VulkanDevice.h"
#include "vulkan/RenderPipeline.h"
#include "ui/WindowManager.h"
#include "ui/ImGuiRenderer.h"
#include "ui/GameScreen.h"
#include "ui/GameMenus.h"
#include "ui/GameMenuRenderer.h"
#include "utils/PerformanceProfiler.h"
#include "utils/PerformanceMonitor.h"
#include "utils/Logger.h"
#include <GLFW/glfw3.h>
#include <glm/glm.hpp>

namespace Examples {

// ============================================================================
// Game-owned subsystems
// ============================================================================

// The game owns a RenderCoordinator (it has game-specific wiring)
static std::unique_ptr<Phyxel::Graphics::RenderCoordinator> renderCoordinator;

// ============================================================================
// GameCallbacks implementation
// ============================================================================

bool MinimalGame::onInitialize(Phyxel::Core::EngineRuntime& engine) {
    LOG_INFO("MinimalGame", "Initializing minimal example game...");

    // Position camera above the platform looking down
    auto* cam = engine.getCamera();
    cam->setPosition(glm::vec3(16.0f, 30.0f, 16.0f));
    cam->setYaw(-90.0f);
    cam->setPitch(-35.0f);

    // Sync InputManager so camera movement works
    auto* input = engine.getInputManager();
    input->setCameraPosition(cam->getPosition());
    input->setYawPitch(cam->getYaw(), cam->getPitch());

    // Create a RenderCoordinator for frame rendering
    renderCoordinator = std::make_unique<Phyxel::Graphics::RenderCoordinator>(
        engine.getVulkanDevice(),
        engine.getRenderPipeline(),
        engine.getDynamicRenderPipeline(),
        engine.getImGuiRenderer(),
        engine.getWindowManager(),
        engine.getInputManager(),
        engine.getCamera(),
        engine.getChunkManager(),
        engine.getPerformanceMonitor(),
        engine.getPerformanceProfiler(),
        nullptr,  // No raycast visualizer
        nullptr   // No scripting system
    );
    // GPU debris (DebrisInteractionPlan Phase 5): the engine's shared DebrisRuntime - breaks and
    // blasts (debris().applyDamage) make physical debris. Off: Config{false} / --disable-gpu-debris.
    initDebris(engine, renderCoordinator.get());

    // The world (docs/VoxelFoundationPlan.md step 7: the switched 1/8 m world is the only world; the Chunk store and
    // ChunkManager::addCube went with D4). main() created it with voxFoundPreInit; voxFoundTick binds it. A 32 x 32 m
    // platform whose top is at 16 m (the old Y=15 cube row's top) -- the same stage the asset editor stands on -- and
    // four 6 m pillars at its corners, placed through the switched world's edit API.
    voxFoundTick(engine, renderCoordinator.get(), 0.0f);
    if (auto* vfw = voxFoundWorld()) {
        const nlohmann::json stage = vfw->buildEditorStage();
        int pillars = 0;
        for (const glm::ivec2 c : {glm::ivec2(0, 0), glm::ivec2(31, 0), glm::ivec2(0, 31), glm::ivec2(31, 31)}) {
            nlohmann::json r;
            vfw->voxFoundApiEdit("fill_region", {{"x1", c.x}, {"y1", 16}, {"z1", c.y}, {"x2", c.x}, {"y2", 21}, {"z2", c.y},
                                                 {"material", "Stone"}}, r);
            pillars += r.value("success", false) ? 1 : 0;
        }
        LOG_INFO("MinimalGame", "Built 32x32 platform (" + std::string(stage.value("success", false) ? "ok" : "FAILED") +
                                    ") with " + std::to_string(pillars) + "/4 pillars");
    } else {
        LOG_ERROR("MinimalGame", "no switched world (main() must call GameShell::voxFoundPreInit before initialize)");
    }

    // Populate inventory with some starter items
    inventory_.addItem("Stone", 32);
    inventory_.addItem("Wood", 16);
    inventory_.addItem("Metal", 8);
    inventory_.addItem("Glass", 4);

    // Start on main menu
    screen_.setState(Phyxel::UI::ScreenState::MainMenu);

    // Load user settings (or keep defaults if file doesn't exist)
    Phyxel::Core::GameSettings::loadFromFile("settings.json", settings_);
    if (settings_.keybindings.empty()) {
        settings_.keybindings = Phyxel::Core::GameSettings::defaultKeybindings();
    }
    applySettings(engine);

    // Opt-in only: main.cpp enables this for `--test` / `--api`. Normal player
    // launches do not bind an HTTP port.
    if (engine.getConfig().testApiEnabled) {
        startTestApi(engine, engine.getConfig().apiPort, "Phyxel Minimal Game");
    }

    initialized_ = true;
    LOG_INFO("MinimalGame", "Minimal game initialized");
    return true;
}

void MinimalGame::onHandleInput(Phyxel::Core::EngineRuntime& engine) {
    auto* input = engine.getInputManager();
    if (!input) return;

    auto state = screen_.getState();

    // ESC: pause toggle (in gameplay) or resume (in pause) or go back (in settings)
    if (input->isKeyPressed(GLFW_KEY_ESCAPE)) {
        if (state == Phyxel::UI::ScreenState::Playing) {
            screen_.togglePause();
        } else if (state == Phyxel::UI::ScreenState::Paused) {
            screen_.resume();
        } else if (state == Phyxel::UI::ScreenState::Inventory) {
            screen_.resume();
        } else if (state == Phyxel::UI::ScreenState::Settings ||
                   state == Phyxel::UI::ScreenState::KeybindingRebind) {
            screen_.goBack();
        }
    }

    // Tab: toggle inventory (in gameplay or inventory screen)
    if (input->isKeyPressed(GLFW_KEY_TAB)) {
        if (state == Phyxel::UI::ScreenState::Playing ||
            state == Phyxel::UI::ScreenState::Inventory) {
            screen_.toggleInventory();
        }
    }

    // Only process camera/movement input when actually playing
    if (Phyxel::UI::isGameRunning(screen_.getState())) {
        input->processInput(0.016f);
        // InputManager owns free-camera integration; publish its result to the
        // renderer-facing Camera just like the editor host does. Without this,
        // keyboard input was accepted but a standalone camera never moved.
        if (auto* cam = engine.getCamera()) {
            cam->setPosition(input->getCameraPosition());
            cam->setYaw(input->getYaw());
            cam->setPitch(input->getPitch());
        }
    }
}

void MinimalGame::onUpdate(Phyxel::Core::EngineRuntime& engine, float dt) {
    // API mutations are queued onto the game thread; drain them even while a
    // menu is open so an automated run can press Start.
    if (testApiRunning()) pumpTestApi();

    voxFoundTick(engine, renderCoordinator.get(), dt);   // the switched world's per-frame work (streaming, LOD, bodies)

    if (!Phyxel::UI::isGameRunning(screen_.getState())) return;

    elapsed_ += dt;

    debris().beginFrame(dt);   // GPU debris CPU-side work

    // Update physics at fixed step
    auto* physics = engine.getPhysicsWorld();
    if (physics) {
        physics->stepSimulation(dt);
    }
    // CPU bodies push debris (this game has no characters or kinematic objects to feed).
    debris().feedRigidBodies(engine.getCamera() ? engine.getCamera()->getPosition() : glm::vec3(0.0f));
}

void MinimalGame::onRender(Phyxel::Core::EngineRuntime& engine) {
    auto* window = engine.getWindowManager();
    if (window && window->isMinimized()) return;

    // If a JSON-driven menu scene is active, delegate entirely to GameMenuRenderer
    auto* gmr = engine.getGameMenuRenderer();
    if (gmr && gmr->hasLayout()) {
        auto* imgui = engine.getImGuiRenderer();
        if (imgui) {
            imgui->newFrame();
            gmr->render(elapsed_);
            imgui->endFrame();
        }
        if (renderCoordinator) renderCoordinator->render();
        return;
    }

    auto* imgui = engine.getImGuiRenderer();
    if (imgui) {
        imgui->newFrame();

        auto state = screen_.getState();

        switch (state) {
        case Phyxel::UI::ScreenState::MainMenu:
            Phyxel::UI::renderMainMenu("Phyxel", {
                [this]() { screen_.startGame(); },
                [this]() { screen_.toggleSettings(); },
                [&engine]() {
                    auto* w = engine.getWindowManager();
                    if (w) glfwSetWindowShouldClose(w->getHandle(), GLFW_TRUE);
                }
            });
            break;

        case Phyxel::UI::ScreenState::Playing:
            Phyxel::UI::renderGameHUD(&health_, &inventory_);
            break;

        case Phyxel::UI::ScreenState::Paused:
            Phyxel::UI::renderGameHUD(&health_, &inventory_);
            Phyxel::UI::renderPauseMenu({
                [this]() { screen_.resume(); },
                [this]() { screen_.toggleSettings(); },
                [this]() { screen_.returnToMainMenu(); },
                [&engine]() {
                    auto* w = engine.getWindowManager();
                    if (w) glfwSetWindowShouldClose(w->getHandle(), GLFW_TRUE);
                }
            });
            break;

        case Phyxel::UI::ScreenState::Inventory:
            Phyxel::UI::renderGameHUD(&health_, &inventory_);
            Phyxel::UI::renderInventoryScreen(&inventory_,
                [this]() { screen_.resume(); });
            break;

        case Phyxel::UI::ScreenState::Settings:
            Phyxel::UI::renderSettingsScreen(settings_, {
                [this, &engine](int w, int h) {
                    settings_.resolutionWidth = w;
                    settings_.resolutionHeight = h;
                    auto* win = engine.getWindowManager();
                    if (win) win->setSize(w, h);
                },
                [this, &engine](bool fs) {
                    settings_.fullscreen = fs;
                    auto* win = engine.getWindowManager();
                    if (win) win->setFullscreen(fs);
                },
                [this, &engine](int mode) {
                    settings_.vsync = static_cast<Phyxel::Core::VSyncMode>(mode);
                    auto* dev = engine.getVulkanDevice();
                    if (dev) {
                        VkPresentModeKHR pm = VK_PRESENT_MODE_IMMEDIATE_KHR;
                        if (mode == 1) pm = VK_PRESENT_MODE_FIFO_KHR;
                        else if (mode == 2) pm = VK_PRESENT_MODE_MAILBOX_KHR;
                        dev->setPreferredPresentMode(pm);
                        // Takes effect on next swapchain recreation (e.g. window resize)
                    }
                },
                [this, &engine](float fov) {
                    settings_.fov = fov;
                    auto* cam = engine.getCamera();
                    if (cam) cam->setZoom(fov);
                },
                [this, &engine](float sens) {
                    settings_.mouseSensitivity = sens;
                    auto* cam = engine.getCamera();
                    if (cam) cam->setMouseSensitivity(sens);
                },
                [this](float v) { settings_.masterVolume = v; },
                [this](float v) { settings_.musicVolume = v; },
                [this](float v) { settings_.sfxVolume = v; },
                [this]() { screen_.enterKeybindingRebind(); },
                [this]() { screen_.goBack(); },
                [this]() { settings_.saveToFile("settings.json"); },
                [this](const std::string& provider, const std::string& model, const std::string& apiKey) {
                    // AI settings changed â€” update LLM config if service exists
                    (void)provider; (void)model; (void)apiKey;
                }
            });
            break;

        case Phyxel::UI::ScreenState::KeybindingRebind:
            Phyxel::UI::renderKeybindingScreen(
                settings_.keybindings, rebindState_,
                [this]() { screen_.goBack(); });
            break;
        }

        imgui->endFrame();
    }

    // Render the world
    if (renderCoordinator) {
        renderCoordinator->render();
    }
}

void MinimalGame::onShutdown() {
    LOG_INFO("MinimalGame", "Shutting down minimal game...");
    debris().shutdown();   // while the Vulkan device is alive
    stopTestApi();
    settings_.saveToFile("settings.json");
    renderCoordinator.reset();
    initialized_ = false;
}

Phyxel::Graphics::RenderCoordinator* MinimalGame::apiRenderCoordinator() {
    return renderCoordinator.get();
}

// ============================================================================
// Scene lifecycle (multi-scene games)
// ============================================================================

void MinimalGame::onSceneUnload(Phyxel::Core::EngineRuntime& /*engine*/, const std::string& sceneId) {
    LOG_INFO("MinimalGame", "Scene '{}' unloading â€” save any game-specific per-scene state here", sceneId);
}

void MinimalGame::onSceneLoad(Phyxel::Core::EngineRuntime& /*engine*/, const std::string& sceneId) {
    LOG_INFO("MinimalGame", "Scene '{}' loading â€” set up scene-specific game logic here", sceneId);
}

void MinimalGame::onSceneReady(Phyxel::Core::EngineRuntime& /*engine*/, const std::string& sceneId) {
    LOG_INFO("MinimalGame", "Scene '{}' ready â€” start gameplay timers, ambient effects, etc.", sceneId);
}

void MinimalGame::onMenuSceneLoaded(Phyxel::Core::EngineRuntime& /*engine*/, const std::string& sceneId) {
    LOG_INFO("MinimalGame", "Menu scene '{}' loaded â€” GameMenuRenderer is now active", sceneId);
}

void MinimalGame::applySettings(Phyxel::Core::EngineRuntime& engine) {
    auto* win = engine.getWindowManager();
    if (win) {
        win->setSize(settings_.resolutionWidth, settings_.resolutionHeight);
        win->setFullscreen(settings_.fullscreen);
    }

    auto* cam = engine.getCamera();
    if (cam) {
        cam->setZoom(settings_.fov);
        cam->setMouseSensitivity(settings_.mouseSensitivity);
    }

    auto* dev = engine.getVulkanDevice();
    if (dev) {
        VkPresentModeKHR pm = VK_PRESENT_MODE_IMMEDIATE_KHR;
        if (settings_.vsync == Phyxel::Core::VSyncMode::On)
            pm = VK_PRESENT_MODE_FIFO_KHR;
        else if (settings_.vsync == Phyxel::Core::VSyncMode::Adaptive)
            pm = VK_PRESENT_MODE_MAILBOX_KHR;
        dev->setPreferredPresentMode(pm);
    }
}

} // namespace Examples
