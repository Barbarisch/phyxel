#include "utils/FileUtils.h"
#include "graphics/DepthConvention.h"
#include "graphics/FarTerrainRenderPipeline.h"
#include "graphics/FarTerrainTypes.h"
#include "core/AssetManager.h"
#include "utils/Logger.h"

#include <array>
#include <fstream>
#include <stdexcept>

namespace Phyxel {
namespace Graphics {

// Push constant layout — MUST match far_terrain.vert.
struct FarTerrainPush {
    glm::vec2 tileOriginRel;  // (tile min corner - camera).xz, double-subtracted (clip space)
    glm::vec2 tileOriginAbs;  // exact world-space min corner (texture projection)
};

static std::vector<char> readShaderFile(const std::string& path) {
    std::ifstream file(Utils::resolveShaderPath(path), std::ios::ate | std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("FarTerrainRenderPipeline: cannot open shader: " + path);
    }
    size_t size = static_cast<size_t>(file.tellg());
    std::vector<char> buf(size);
    file.seekg(0);
    file.read(buf.data(), size);
    return buf;
}

FarTerrainRenderPipeline::FarTerrainRenderPipeline() {}

FarTerrainRenderPipeline::~FarTerrainRenderPipeline() { cleanup(); }

void FarTerrainRenderPipeline::cleanup() {
    if (m_device == VK_NULL_HANDLE) return;
    if (m_pipeline       != VK_NULL_HANDLE) vkDestroyPipeline(m_device, m_pipeline, nullptr);
    if (m_pipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
    if (m_shadowPipeline       != VK_NULL_HANDLE) vkDestroyPipeline(m_device, m_shadowPipeline, nullptr);
    if (m_shadowPipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(m_device, m_shadowPipelineLayout, nullptr);
    m_pipeline       = VK_NULL_HANDLE;
    m_pipelineLayout = VK_NULL_HANDLE;
    m_shadowPipeline       = VK_NULL_HANDLE;
    m_shadowPipelineLayout = VK_NULL_HANDLE;
    m_device         = VK_NULL_HANDLE;
}

bool FarTerrainRenderPipeline::initializeShadow(VkRenderPass shadowRenderPass,
                                                VkExtent2D shadowExtent,
                                                VkDescriptorSetLayout uboLayout) {
    if (m_device == VK_NULL_HANDLE) return false;
    try {
        auto vertCode = readShaderFile(
            Core::AssetManager::instance().resolveShader("far_terrain_shadow.vert.spv"));
        VkShaderModule vertModule;
        VkShaderModuleCreateInfo smInfo{};
        smInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
        smInfo.codeSize = vertCode.size();
        smInfo.pCode    = reinterpret_cast<const uint32_t*>(vertCode.data());
        vkCreateShaderModule(m_device, &smInfo, nullptr, &vertModule);

        VkPipelineShaderStageCreateInfo stage{};
        stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stage.stage  = VK_SHADER_STAGE_VERTEX_BIT;
        stage.module = vertModule;
        stage.pName  = "main";

        VkVertexInputBindingDescription binding{};
        binding.binding   = 0;
        binding.stride    = sizeof(FarVertex);
        binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
        std::array<VkVertexInputAttributeDescription, 2> attrs{};
        attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(FarVertex, pos)};
        attrs[1] = {1, 0, VK_FORMAT_R32_UINT, offsetof(FarVertex, packed)};
        VkPipelineVertexInputStateCreateInfo vertexInput{};
        vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
        vertexInput.vertexBindingDescriptionCount   = 1;
        vertexInput.pVertexBindingDescriptions      = &binding;
        vertexInput.vertexAttributeDescriptionCount = uint32_t(attrs.size());
        vertexInput.pVertexAttributeDescriptions    = attrs.data();

        VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
        inputAssembly.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
        inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

        VkViewport viewport{0.0f, 0.0f, float(shadowExtent.width), float(shadowExtent.height),
                            0.0f, 1.0f};
        VkRect2D scissor{{0, 0}, shadowExtent};
        VkPipelineViewportStateCreateInfo viewportState{};
        viewportState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
        viewportState.viewportCount = 1;
        viewportState.pViewports    = &viewport;
        viewportState.scissorCount  = 1;
        viewportState.pScissors     = &scissor;

        VkPipelineRasterizationStateCreateInfo rasterizer{};
        rasterizer.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
        rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
        rasterizer.lineWidth   = 1.0f;
        rasterizer.cullMode    = VK_CULL_MODE_NONE;
        rasterizer.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        rasterizer.depthBiasEnable = VK_TRUE;
        rasterizer.depthBiasConstantFactor = 1.25f;
        rasterizer.depthBiasSlopeFactor = 1.75f;

        VkPipelineMultisampleStateCreateInfo multisample{};
        multisample.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

        // Shadow passes are FORWARD-Z: LESS, never the scene's reverse-Z compare op.
        VkPipelineDepthStencilStateCreateInfo depthStencil{};
        depthStencil.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
        depthStencil.depthTestEnable  = VK_TRUE;
        depthStencil.depthWriteEnable = VK_TRUE;
        depthStencil.depthCompareOp   = VK_COMPARE_OP_LESS;

        VkPipelineColorBlendStateCreateInfo colorBlend{};
        colorBlend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
        colorBlend.attachmentCount = 0;   // depth-only render pass

        VkPushConstantRange pushRange{};
        pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        pushRange.offset     = 0;
        pushRange.size       = sizeof(FarTerrainPush);

        VkPipelineLayoutCreateInfo layoutInfo{};
        layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        layoutInfo.setLayoutCount         = 1;
        layoutInfo.pSetLayouts            = &uboLayout;
        layoutInfo.pushConstantRangeCount = 1;
        layoutInfo.pPushConstantRanges    = &pushRange;
        if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_shadowPipelineLayout) != VK_SUCCESS)
            throw std::runtime_error("FarTerrain shadow pipeline layout");

        VkGraphicsPipelineCreateInfo pipelineInfo{};
        pipelineInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
        pipelineInfo.stageCount          = 1;   // vertex only
        pipelineInfo.pStages             = &stage;
        pipelineInfo.pVertexInputState   = &vertexInput;
        pipelineInfo.pInputAssemblyState = &inputAssembly;
        pipelineInfo.pViewportState      = &viewportState;
        pipelineInfo.pRasterizationState = &rasterizer;
        pipelineInfo.pMultisampleState   = &multisample;
        pipelineInfo.pDepthStencilState  = &depthStencil;
        pipelineInfo.pColorBlendState    = &colorBlend;
        pipelineInfo.layout              = m_shadowPipelineLayout;
        pipelineInfo.renderPass          = shadowRenderPass;
        pipelineInfo.subpass             = 0;
        if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr,
                                      &m_shadowPipeline) != VK_SUCCESS)
            throw std::runtime_error("FarTerrain shadow pipeline");
        vkDestroyShaderModule(m_device, vertModule, nullptr);
    } catch (const std::exception& e) {
        LOG_ERROR("FarTerrainRenderPipeline", "Shadow variant init failed: {}", e.what());
        return false;
    }
    LOG_INFO("FarTerrainRenderPipeline", "Far-cascade shadow caster variant initialized");
    return true;
}

void FarTerrainRenderPipeline::renderShadow(VkCommandBuffer cmd, VkDescriptorSet uboSet,
                                            const std::vector<TileDraw>& tiles) {
    if (m_shadowPipeline == VK_NULL_HANDLE || tiles.empty()) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_shadowPipelineLayout, 0, 1,
                            &uboSet, 0, nullptr);
    for (const auto& t : tiles) {
        if (t.vertexBuffer == VK_NULL_HANDLE || t.indexCount == 0) continue;
        FarTerrainPush pc{
            glm::vec2(glm::dvec2(t.origin) - glm::dvec2(m_cameraWorld.x, m_cameraWorld.z)),
            t.origin};
        vkCmdPushConstants(cmd, m_shadowPipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0,
                           sizeof(FarTerrainPush), &pc);
        VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &t.vertexBuffer, &off);
        vkCmdBindIndexBuffer(cmd, t.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, t.indexCount, 1, 0, 0, 0);
    }
}

bool FarTerrainRenderPipeline::initialize(VkDevice device, VkPhysicalDevice physicalDevice,
                                          VkRenderPass renderPass, VkExtent2D extent,
                                          VkDescriptorSetLayout uboDescriptorSetLayout) {
    m_device         = device;
    m_physicalDevice = physicalDevice;
    try {
        createPipeline(renderPass, extent, uboDescriptorSetLayout);
    } catch (const std::exception& e) {
        LOG_ERROR("FarTerrainRenderPipeline", "Initialization failed: {}", e.what());
        return false;
    }
    LOG_INFO("FarTerrainRenderPipeline", "Initialized (far-terrain LOD tiles)");
    return true;
}

void FarTerrainRenderPipeline::createPipeline(VkRenderPass renderPass, VkExtent2D extent,
                                              VkDescriptorSetLayout uboLayout) {
    auto vertCode = readShaderFile(Core::AssetManager::instance().resolveShader("far_terrain.vert.spv"));
    auto fragCode = readShaderFile(Core::AssetManager::instance().resolveShader("far_terrain.frag.spv"));

    VkShaderModule vertModule, fragModule;
    VkShaderModuleCreateInfo smInfo{};
    smInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smInfo.codeSize = vertCode.size();
    smInfo.pCode    = reinterpret_cast<const uint32_t*>(vertCode.data());
    vkCreateShaderModule(m_device, &smInfo, nullptr, &vertModule);
    smInfo.codeSize = fragCode.size();
    smInfo.pCode    = reinterpret_cast<const uint32_t*>(fragCode.data());
    vkCreateShaderModule(m_device, &smInfo, nullptr, &fragModule);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertModule;
    stages[0].pName  = "main";
    stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragModule;
    stages[1].pName  = "main";

    // Per-vertex FarVertex: vec3 pos + uint packed.
    VkVertexInputBindingDescription binding{};
    binding.binding   = 0;
    binding.stride    = sizeof(FarVertex);
    binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    std::array<VkVertexInputAttributeDescription, 2> attrs{};
    attrs[0].binding  = 0;
    attrs[0].location = 0;
    attrs[0].format   = VK_FORMAT_R32G32B32_SFLOAT;
    attrs[0].offset   = offsetof(FarVertex, pos);
    attrs[1].binding  = 0;
    attrs[1].location = 1;
    attrs[1].format   = VK_FORMAT_R32_UINT;
    attrs[1].offset   = offsetof(FarVertex, packed);

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount   = 1;
    vertexInput.pVertexBindingDescriptions      = &binding;
    vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
    vertexInput.pVertexAttributeDescriptions    = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkViewport viewport{0.0f, 0.0f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, extent};
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.pViewports    = &viewport;
    // DYNAMIC viewport/scissor. The extent captured above is only a creation-time default: this
    // pipeline is created ONCE and never re-created, so a baked viewport goes stale the instant the
    // window resizes and this pass then rasterises at the OLD size while the main chunk pipeline
    // (which was always dynamic) uses the new one. That is what made tree foliage detach from its
    // trunks after a resize. Both are now set once per render pass -- see PostProcessor's
    // begin*RenderPass -- and every pipeline drawn in that pass inherits them.
    // Shadow pipelines deliberately keep a STATIC viewport: they render into a fixed-size shadow
    // map, so the baked extent is correct there.
    VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynState{};
    dynState.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynState.dynamicStateCount = 2;
    dynState.pDynamicStates    = dynStates;

    viewportState.scissorCount  = 1;
    viewportState.pScissors     = &scissor;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth   = 1.0f;
    // CULL_NONE for now: terrain tiles are dominated by top faces whose undersides are
    // never seen, so backface culling wins little; NONE removes winding-convention risk
    // (the engine's effective winding is inverted vs. convention — see the static
    // pipeline's FRONT_BIT). Revisit if far tiles ever show up GPU-bound.
    rasterizer.cullMode    = VK_CULL_MODE_NONE;
    rasterizer.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    // Guaranteed real-chunk depth win (docs/FarRepresentationProviders.md, compositing
    // layer). Far tiles are drawn AFTER the real chunks and INTENTIONALLY overlap them
    // from distance 0 (so a diverging free camera never opens a hole). The depth buffer
    // is the single arbiter of "what's nearest" — but only if far geometry never ties.
    // A positive depth bias pushes ALL far geometry strictly behind coincident real-chunk
    // surfaces in DEPTH space (angle-independent, unlike a world-Y offset — grazing views
    // at distance were the worst-fighting case). This makes real chunks always win the
    // overlap, so the near ring's coplanar `quantizeTop` tie can no longer flicker
    // (was the medium-distance "shadow jitter": tile [flat-lit] vs real chunk [shadowed]
    // fighting per-pixel as the camera moved). Coverage-skip is now a pure optimization.
    rasterizer.depthBiasEnable         = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 64.0f;  // push back ~64 depth-units-of-last-place
    rasterizer.depthBiasSlopeFactor    = 2.0f;   // extra push on grazing tiles (steep depth slope)
    rasterizer.depthBiasClamp          = 0.0f;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable  = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp   = Graphics::DepthConvention::sceneDepthCompareOp();

    VkPipelineColorBlendAttachmentState blendAttach{};
    blendAttach.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                 VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blendAttach.blendEnable = VK_FALSE;   // opaque

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments    = &blendAttach;

    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushRange.offset     = 0;
    pushRange.size       = sizeof(FarTerrainPush);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount         = 1;
    layoutInfo.pSetLayouts            = &uboLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges    = &pushRange;
    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS) {
        throw std::runtime_error("failed to create FarTerrainRenderPipeline layout");
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount          = 2;
    pipelineInfo.pStages             = stages;
    pipelineInfo.pVertexInputState   = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState      = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState   = &multisample;
    pipelineInfo.pDepthStencilState  = &depthStencil;
    pipelineInfo.pColorBlendState    = &colorBlend;
    pipelineInfo.layout              = m_pipelineLayout;
    pipelineInfo.renderPass          = renderPass;
    pipelineInfo.subpass             = 0;
    pipelineInfo.pDynamicState = &dynState;

    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_pipeline) != VK_SUCCESS) {
        throw std::runtime_error("failed to create FarTerrainRenderPipeline");
    }

    vkDestroyShaderModule(m_device, vertModule, nullptr);
    vkDestroyShaderModule(m_device, fragModule, nullptr);
}

void FarTerrainRenderPipeline::render(VkCommandBuffer cmd, VkDescriptorSet uboSet,
                                      const std::vector<TileDraw>& tiles) {
    if (m_pipeline == VK_NULL_HANDLE || tiles.empty()) return;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0, 1, &uboSet, 0, nullptr);

    for (const auto& t : tiles) {
        if (t.vertexBuffer == VK_NULL_HANDLE || t.indexBuffer == VK_NULL_HANDLE || t.indexCount == 0) continue;
        FarTerrainPush pc{
            glm::vec2(glm::dvec2(t.origin) - glm::dvec2(m_cameraWorld.x, m_cameraWorld.z)),
            t.origin};
        vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(FarTerrainPush), &pc);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &t.vertexBuffer, &offset);
        vkCmdBindIndexBuffer(cmd, t.indexBuffer, 0, VK_INDEX_TYPE_UINT32);
        vkCmdDrawIndexed(cmd, t.indexCount, 1, 0, 0, 0);
    }
}

} // namespace Graphics
} // namespace Phyxel
