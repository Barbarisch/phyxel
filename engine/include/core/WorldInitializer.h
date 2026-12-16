#pragma once

#include <memory>
#include <string>
#include <glm/glm.hpp>

// Forward declarations
namespace Phyxel {
    namespace UI { 
        class WindowManager;
        class ImGuiRenderer;
    }
    namespace Input { class InputManager; }
    namespace Vulkan {
        class VulkanDevice;
        class RenderPipeline;
    }
    namespace Physics { class PhysicsWorld; }
    namespace Graphics { class RenderCoordinator; }
    namespace Utils { 
        class PerformanceMonitor;
    }
    class Timer;
    class ChunkManager;
    class PerformanceProfiler;
    namespace Core { struct EngineConfig; }
}

namespace Phyxel {
namespace Core {

/**
 * @brief Handles all application initialization and world setup
 * 
 * Coordinates the initialization of:
 * - Window and rendering systems
 * - Vulkan graphics pipeline
 * - Physics simulation
 * - Chunk world generation
 * - Input systems
 * - Asset loading
 */
class WorldInitializer {
public:
    WorldInitializer(
        UI::WindowManager* windowManager,
        Input::InputManager* inputManager,
        Vulkan::VulkanDevice* vulkanDevice,
        Vulkan::RenderPipeline* renderPipeline,
        Vulkan::RenderPipeline* dynamicRenderPipeline,
        Physics::PhysicsWorld* physicsWorld,
        Timer* timer,
        ChunkManager* chunkManager,
        PerformanceProfiler* performanceProfiler,
        Utils::PerformanceMonitor* performanceMonitor,
        UI::ImGuiRenderer* imguiRenderer,
        const EngineConfig* config = nullptr
    );
    ~WorldInitializer() = default;

    // Main initialization
    bool initialize();
    
    // Subsystem initialization
    bool initializeWindow();
    bool initializeVulkan();
    bool initializeTextureAtlas();

    /// The material set for a project: the engine's resources/materials.json, then the
    /// project's resources/materials.json merged over it (when projectResourcesDir has one),
    /// and the atlas pointed at the project's textures/source. Returns a JSON-able summary
    /// line for logs. Used at boot and when a project is opened at runtime.
    static std::string loadProjectMaterials(const std::string& projectResourcesDir);
    bool initializeScene();
    bool initializePhysics();
    bool loadAssets();
    
    // Configuration setters
    void setMaxChunkRenderDistance(float distance) { maxChunkRenderDistance = distance; }
    void setChunkInclusionDistance(float distance) { chunkInclusionDistance = distance; }

private:
    // Dependencies (non-owning pointers)
    UI::WindowManager* windowManager;
    Input::InputManager* inputManager;
    Vulkan::VulkanDevice* vulkanDevice;
    Vulkan::RenderPipeline* renderPipeline;
    Vulkan::RenderPipeline* dynamicRenderPipeline;
    Physics::PhysicsWorld* physicsWorld;
    Timer* timer;
    ChunkManager* chunkManager;
    PerformanceProfiler* performanceProfiler;
    Utils::PerformanceMonitor* performanceMonitor;
    UI::ImGuiRenderer* imguiRenderer;
    
    // Configuration
    const EngineConfig* engineConfig = nullptr;
    // Must reach past the far tiers — this value becomes the projection far plane. See the note
    // on EngineConfig::maxChunkRenderDistance.
    float maxChunkRenderDistance = 4096.0f;
    float chunkInclusionDistance = 128.0f;
};

} // namespace Core
} // namespace Phyxel
