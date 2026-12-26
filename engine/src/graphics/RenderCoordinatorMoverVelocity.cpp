// Mover velocity pass (LookQualityPlan P2b): opaque characters drawn again, with this frame's and last
// frame's bone matrices, into the image the temporal resolve reads to follow a moving surface back to
// where it was last frame. The pass itself (target, clear, depth test) is PostProcessor's; this file
// owns the pipeline and the draws. See shaders/mover_velocity.vert.
#include "graphics/RenderCoordinator.h"
#include "graphics/PostProcessor.h"
#include "vulkan/VulkanDevice.h"
#include "vulkan/RenderPipeline.h"
#include "core/Types.h"
#include "core/AssetManager.h"
#include "utils/FileUtils.h"
#include "utils/Logger.h"
#include <array>

namespace Phyxel {
namespace Graphics {

namespace {
// Must match the push-constant block in mover_velocity.vert.
struct MoverVelocityPush { glm::mat4 viewProj; uint32_t boneBase; uint32_t prevOffset; uint32_t metaIndex; };
}

bool RenderCoordinator::createMoverVelocityPipeline() {
    m_moverVelTried = true;
    if (!postProcessor || postProcessor->getMoverVelocityRenderPass() == VK_NULL_HANDLE) return false;
    VkDevice vk = vulkanDevice->getDevice();

    auto load = [&](const char* name) -> VkShaderModule {
        auto code = Utils::readFile(Core::AssetManager::instance().resolveShader(name));
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code.size();
        ci.pCode = reinterpret_cast<const uint32_t*>(code.data());
        VkShaderModule m = VK_NULL_HANDLE;
        if (code.empty() || vkCreateShaderModule(vk, &ci, nullptr, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
        return m;
    };
    VkShaderModule vert = load("mover_velocity.vert.spv");
    VkShaderModule frag = load("mover_velocity.frag.spv");
    if (!vert || !frag) {
        // Optional: without it characters keep the mover mark and nothing else changes.
        LOG_WARN("RenderCoordinator", "mover_velocity shaders not available; characters stay on the mover mark");
        if (vert) vkDestroyShaderModule(vk, vert, nullptr);
        if (frag) vkDestroyShaderModule(vk, frag, nullptr);
        return false;
    }

    VkDescriptorSetLayout setLayout = vulkanDevice->getDescriptorSetLayout();
    VkPushConstantRange pcr{VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(MoverVelocityPush)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &setLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    bool ok = vkCreatePipelineLayout(vk, &pli, nullptr, &m_moverVelLayout) == VK_SUCCESS;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr};

    // The instance layout of the character pass; the shader reads offset, scale and bone index.
    auto binding = CharacterInstanceData::getBindingDescription();
    auto attributes = CharacterInstanceData::getAttributeDescriptions();
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
    vi.pVertexAttributeDescriptions = attributes.data();
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1;
    vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    rs.cullMode = VK_CULL_MODE_BACK_BIT;                 // as the character pass
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_FALSE;                      // the scene depth is read-only here
    ds.depthCompareOp = VK_COMPARE_OP_GREATER_OR_EQUAL;  // reverse-Z
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 1;
    cb.pAttachments = &cba;
    std::array<VkDynamicState, 2> dyn = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dynState.dynamicStateCount = static_cast<uint32_t>(dyn.size());
    dynState.pDynamicStates = dyn.data();

    VkGraphicsPipelineCreateInfo gpi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    gpi.stageCount = 2;
    gpi.pStages = stages;
    gpi.pVertexInputState = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState = &ms;
    gpi.pDepthStencilState = &ds;
    gpi.pColorBlendState = &cb;
    gpi.pDynamicState = &dynState;
    gpi.layout = m_moverVelLayout;
    gpi.renderPass = postProcessor->getMoverVelocityRenderPass();
    ok = ok && vkCreateGraphicsPipelines(vk, VK_NULL_HANDLE, 1, &gpi, nullptr, &m_moverVelPipeline) == VK_SUCCESS;
    vkDestroyShaderModule(vk, vert, nullptr);
    vkDestroyShaderModule(vk, frag, nullptr);
    if (!ok) {
        LOG_WARN("RenderCoordinator", "mover velocity pipeline failed; characters stay on the mover mark");
        destroyMoverVelocityPipeline();
    }
    return ok;
}

void RenderCoordinator::destroyMoverVelocityPipeline() {
    if (!vulkanDevice) return;
    VkDevice vk = vulkanDevice->getDevice();
    if (m_moverVelPipeline) { vkDestroyPipeline(vk, m_moverVelPipeline, nullptr); m_moverVelPipeline = VK_NULL_HANDLE; }
    if (m_moverVelLayout) { vkDestroyPipelineLayout(vk, m_moverVelLayout, nullptr); m_moverVelLayout = VK_NULL_HANDLE; }
}

// Called by PostProcessor inside the velocity pass, just before the resolve.
void RenderCoordinator::drawMoverVelocity(VkCommandBuffer commandBuffer) {
    m_moverVelDrawn = 0;
    if (!m_charVelocityReady || m_charDrawsMain.empty()) return;
    if (m_moverVelPipeline == VK_NULL_HANDLE) {
        if (m_moverVelTried || !createMoverVelocityPipeline()) return;
    }
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, m_moverVelPipeline);
    vulkanDevice->bindCharacterInstanceBuffer(commandBuffer);
    vulkanDevice->bindDescriptorSets(currentFrame, m_moverVelLayout);

    MoverVelocityPush push{};
    push.viewProj = cachedProjectionMatrix * cachedViewMatrix;   // the jittered one the scene pass used
    push.prevOffset = m_charPrevOffset;
    push.metaIndex = m_charMetaIndex;
    for (const auto& draw : m_charDrawsMain) {
        if (draw.charIndex < 0 || !m_charVisibleMain[draw.charIndex]) continue;
        if (draw.translucent) continue;   // blended: stays on the transparent layer's reactive value
        push.boneBase = draw.boneBase;
        vkCmdPushConstants(commandBuffer, m_moverVelLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(push), &push);
        vkCmdDraw(commandBuffer, 36, draw.instanceCount, 0, draw.firstInstance);
        ++m_moverVelDrawn;
    }
}

} // namespace Graphics
} // namespace Phyxel
