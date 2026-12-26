#pragma once

#include "core/Types.h"
#include "core/VfxSystem.h"
#include <vulkan/vulkan.h>
#include <vector>
#include <glm/glm.hpp>

namespace Phyxel {
namespace Graphics {

class Camera;

// GPU instance layout for one VFX cube (matches vfx.vert attributes).
struct VfxInstanceData {
    glm::vec3 position;
    float padding1;
    glm::vec3 scale;
    float padding2;
    glm::vec4 color;
};

// Instanced-cube renderer for lightweight VFX particles. Uses ADDITIVE
// blending and disables depth writes so glowing particles accumulate
// without occluding each other.
// See [[project-spell-vfx]].
class VfxRenderPipeline {
public:
    VfxRenderPipeline();
    ~VfxRenderPipeline();

    void initialize(VkDevice device, VkPhysicalDevice physicalDevice, VkRenderPass renderPass, VkExtent2D swapChainExtent);
    void cleanup();

    /// Glow particles draw ADDITIVE; VEIL particles (VfxParticle::veil: smoke, mist, steam, dust) draw second,
    /// sorted far to near and alpha-blended over the scene (premultiplied), their albedo x `veilLight` -- the frame's
    /// sun + sky radiance at a particle (RenderCoordinator passes ambientColor + 0.5 sunColor).
    void render(VkCommandBuffer commandBuffer, const Camera& camera, const glm::mat4& projectionMatrix,
                const std::vector<VfxParticle>& particles, size_t activeCount,
                const glm::vec3& veilLight = glm::vec3(1.0f));
    uint32_t lastGlowCount() const { return m_lastGlow; }
    uint32_t lastVeilCount() const { return m_lastVeil; }

    void recreatePipeline(VkRenderPass renderPass, VkExtent2D swapChainExtent);

private:
    void createDescriptorSetLayout();
    void createPipeline(VkRenderPass renderPass, VkExtent2D swapChainExtent);
    void createBuffers();
    void updateInstanceBuffer(const std::vector<VfxParticle>& particles, size_t activeCount,
                              const glm::vec3& cameraPos, const glm::vec3& veilLight);

    VkDevice m_device = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;

    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkPipeline m_veilPipeline = VK_NULL_HANDLE;   // premultiplied alpha-over (ONE, ONE_MINUS_SRC_ALPHA)
    uint32_t m_lastGlow = 0, m_lastVeil = 0;
    VkDescriptorSetLayout m_descriptorSetLayout = VK_NULL_HANDLE;

    VkBuffer m_instanceBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_instanceBufferMemory = VK_NULL_HANDLE;
    size_t m_instanceBufferSize = 0;

    VkBuffer m_vertexBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_vertexBufferMemory = VK_NULL_HANDLE;

    static const size_t MAX_INSTANCES = 10000;
};

} // namespace Graphics
} // namespace Phyxel
