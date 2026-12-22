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
#include "ui/UISystem.h"
#include "ui/MenuDefinition.h"
#include "ui/HudDataContext.h"
#include "ui/InventoryHud.h"
#include "core/SceneManager.h"
#include <algorithm>
#include <cctype>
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

    // In-game UI is the custom-Vulkan UISystem (no ImGui -- ImGui is for editor/debug panels only):
    // the data-driven HUD (resources/ui/default_hud.json) plus the shared inventory screen.
    if (auto* ui = renderCoordinator->getUISystem()) {
        Phyxel::UI::loadHudInto(*ui, nullptr);
        auto& hud = renderCoordinator->hudData();
        hud.setFloat("player.health", [this] { return health_.getHealth(); });
        hud.setFloat("player.maxHealth", [this] { return health_.getMaxHealth(); });
        hud.setFloat("hotbar.any", [this] { return inventory_.size() > 0 ? 1.0f : 0.0f; });
        hud.setFloat("hotbar.creative", [] { return 1.0f; });   // this example is a material hotbar
        hud.setList("hotbar", [this] {
            std::vector<Phyxel::UI::HudRecord> rows;
            const int sel = inventory_.getSelectedSlot();
            for (int i = 0; i < std::min(inventory_.size(), 9); ++i) {
                Phyxel::UI::HudRecord r;
                const auto slot = inventory_.getSlot(i);
                std::string lower;
                if (slot) for (char c : slot->itemId) lower += static_cast<char>(std::tolower((unsigned char)c));
                r.texts["icon"] = lower.empty() ? std::string() : "resources/textures/source/" + lower + "_top.png";
                r.texts["count"] = (slot && slot->count > 1) ? std::to_string(slot->count) : std::string();
                r.floats["selected"] = (i == sel) ? 1.0f : 0.0f;
                rows.push_back(std::move(r));
            }
            return rows;
        });
        Phyxel::UI::registerInventoryHud(hud, &inventory_,
            [this] { return screen_.getState() == Phyxel::UI::ScreenState::Inventory; },
            [this] { screen_.resume(); });
    }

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
        } else if (state == Phyxel::UI::ScreenState::Settings) {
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

    // ImGui stays in the frame for strippable debug overlays only; no in-game screen draws with it.
    if (auto* imgui = engine.getImGuiRenderer()) { imgui->newFrame(); imgui->endFrame(); }

    if (auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr) {
        // A sceneType:"menu" scene owns the screen (loaded by onMenuSceneLoaded); otherwise the
        // data-driven screen for the current state: main menu, pause overlay or settings.
        std::string want;
        if (!menuSceneActive_) {
            switch (screen_.getState()) {
                case Phyxel::UI::ScreenState::MainMenu: want = "mainmenu"; break;
                case Phyxel::UI::ScreenState::Paused:   want = "pause";    break;
                case Phyxel::UI::ScreenState::Settings: want = "settings"; break;
                default: break;
            }
        }
        if (want != activeDataScreen_) {
            if (activeDataScreen_ == "pause") Phyxel::UI::unloadPauseMenuFrom(*ui);
            else if (!activeDataScreen_.empty()) Phyxel::UI::unloadGameScreenFrom(*ui, activeDataScreen_);
            if (!want.empty()) {
                const Phyxel::UI::MenuActions a = menuActions(engine);
                if (want == "pause") Phyxel::UI::loadPauseMenuInto(*ui, a);
                else                 Phyxel::UI::loadGameScreenInto(*ui, want, a);
            }
            activeDataScreen_ = want;
        }
        // Menus, settings and the inventory take the mouse; gameplay does not.
        if (menuSceneActive_ || !want.empty() || screen_.getState() == Phyxel::UI::ScreenState::Inventory)
            ui->handleInput(engine.getInputManager());
    }

    if (renderCoordinator) renderCoordinator->render();
}

Phyxel::UI::MenuActions MinimalGame::menuActions(Phyxel::Core::EngineRuntime& engine) {
    Phyxel::UI::MenuActions a;
    a.onStartGame = [this]() { screen_.startGame(); };
    a.onResume    = [this]() { screen_.resume(); };
    a.onSettings  = [this]() { screen_.toggleSettings(); };
    a.onMainMenu  = [this]() { screen_.returnToMainMenu(); };
    a.onBack      = [this]() { settings_.saveToFile("settings.json"); screen_.goBack(); };
    a.onQuit      = [&engine]() {
        if (auto* w = engine.getWindowManager()) glfwSetWindowShouldClose(w->getHandle(), GLFW_TRUE);
    };
    a.onResolveVariable = [](const std::string& tok) -> std::optional<std::string> {
        if (tok == "title") return std::string("Phyxel");
        return std::nullopt;
    };
    a.onGetSetting = [this](const std::string& k) -> float {
        if (k == "fov") return settings_.fov;
        if (k == "mouseSensitivity") return settings_.mouseSensitivity;
        if (k == "masterVolume") return settings_.masterVolume;
        if (k == "musicVolume") return settings_.musicVolume;
        if (k == "sfxVolume") return settings_.sfxVolume;
        if (k == "fullscreen") return settings_.fullscreen ? 1.0f : 0.0f;
        if (k == "vsync") return static_cast<float>(static_cast<int>(settings_.vsync));
        return 0.0f;
    };
    a.onSetSetting = [this, &engine](const std::string& k, float v) {
        if (k == "fov") { settings_.fov = v; if (auto* c = engine.getCamera()) c->setZoom(v); }
        else if (k == "mouseSensitivity") { settings_.mouseSensitivity = v; if (auto* c = engine.getCamera()) c->setMouseSensitivity(v); }
        else if (k == "masterVolume") settings_.masterVolume = v;
        else if (k == "musicVolume") settings_.musicVolume = v;
        else if (k == "sfxVolume") settings_.sfxVolume = v;
        else if (k == "fullscreen") { settings_.fullscreen = v > 0.5f; if (auto* w = engine.getWindowManager()) w->setFullscreen(settings_.fullscreen); }
        else if (k == "vsync") { settings_.vsync = static_cast<Phyxel::Core::VSyncMode>(static_cast<int>(v + 0.5f)); applySettings(engine); }
    };
    return a;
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
    if (menuSceneActive_) {   // leaving a menu scene for a world scene
        if (auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr) Phyxel::UI::unloadMenuFrom(*ui);
        menuSceneActive_ = false;
    }
    LOG_INFO("MinimalGame", "Scene '{}' loading â€” set up scene-specific game logic here", sceneId);
}

void MinimalGame::onSceneReady(Phyxel::Core::EngineRuntime& /*engine*/, const std::string& sceneId) {
    LOG_INFO("MinimalGame", "Scene '{}' ready â€” start gameplay timers, ambient effects, etc.", sceneId);
}

void MinimalGame::onMenuSceneLoaded(Phyxel::Core::EngineRuntime& engine, const std::string& sceneId) {
    // The menu scene's layout goes on the UISystem (no ImGui GameMenuRenderer).
    auto* sm = engine.getSceneManager();
    const auto* scene = sm ? sm->findScene(sceneId) : nullptr;
    auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr;
    if (scene && ui) {
        Phyxel::UI::MenuActions acts = menuActions(engine);
        acts.onTransitionScene = [sm](const std::string& id) { if (sm) sm->transitionTo(id); };
        Phyxel::UI::loadMenuInto(*ui, scene->menuLayout, acts);
        menuSceneActive_ = true;
    }
    LOG_INFO("MinimalGame", "Menu scene '{}' loaded â€” on the UISystem", sceneId);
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
