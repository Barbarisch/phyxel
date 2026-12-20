#pragma once

#include "core/GameShell.h"
#include "core/EngineRuntime.h"
#include "core/Inventory.h"
#include "core/HealthComponent.h"
#include "core/GameSettings.h"
#include "ui/GameScreen.h"
#include "ui/MenuDefinition.h"
#include <string>

namespace Examples {

/**
 * @brief Minimal example game using EngineRuntime + GameCallbacks.
 *
 * Demonstrates:
 * - Flat voxel platform with pillars
 * - Main menu / pause menu / HUD / inventory / settings on the UISystem (data-driven, no ImGui)
 * - Free camera to fly around
 *
 * Usage:
 *   Phyxel::Core::EngineRuntime engine;
 *   Phyxel::Core::EngineConfig config;
 *   engine.initialize(config);
 *   Examples::MinimalGame game;
 *   engine.run(game);
 */
class MinimalGame : public Phyxel::Core::GameShell {
public:
    bool onInitialize(Phyxel::Core::EngineRuntime& engine) override;
    void onUpdate(Phyxel::Core::EngineRuntime& engine, float dt) override;
    void onRender(Phyxel::Core::EngineRuntime& engine) override;
    void onHandleInput(Phyxel::Core::EngineRuntime& engine) override;
    void onShutdown() override;

    // Scene lifecycle (for multi-scene games)
    void onSceneUnload(Phyxel::Core::EngineRuntime& engine, const std::string& sceneId) override;
    void onSceneLoad(Phyxel::Core::EngineRuntime& engine, const std::string& sceneId) override;
    void onSceneReady(Phyxel::Core::EngineRuntime& engine, const std::string& sceneId) override;
    void onMenuSceneLoaded(Phyxel::Core::EngineRuntime& engine, const std::string& sceneId) override;

private:
    void applySettings(Phyxel::Core::EngineRuntime& engine);
    Phyxel::UI::MenuActions menuActions(Phyxel::Core::EngineRuntime& engine);

    // Standalone test-API ownership. These expose the actual game subsystems,
    // allowing the production harness to observe this executable rather than
    // an editor proxy.
    Phyxel::Graphics::RenderCoordinator* apiRenderCoordinator() override;
    Phyxel::UI::GameScreen* apiScreen() override { return &screen_; }
    Phyxel::Core::Inventory* apiInventory() override { return &inventory_; }

    bool initialized_ = false;
    float elapsed_ = 0.0f;

    Phyxel::UI::GameScreen screen_;
    Phyxel::Core::Inventory inventory_;
    Phyxel::Core::HealthComponent health_{100.0f};
    Phyxel::Core::GameSettings settings_;
    std::string activeDataScreen_;   // the data-driven screen now loaded ("mainmenu", "pause", "settings")
    bool menuSceneActive_ = false;   // a sceneType:"menu" scene owns the screen
};

} // namespace Examples
