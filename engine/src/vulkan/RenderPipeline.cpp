#include "graphics/DepthConvention.h"
#include "vulkan/RenderPipeline.h"
#include "utils/FileUtils.h"
#include "utils/Logger.h"
#include <iostream>
#include <array>

namespace Phyxel {
namespace Vulkan {

RenderPipeline::RenderPipeline(const VulkanDevice& device) : vulkanDevice(device) {
    // Constructor
}

RenderPipeline::~RenderPipeline() {
    cleanup();
}

bool RenderPipeline::createGraphicsPipeline() {
    if (renderPass == VK_NULL_HANDLE) {
        if (!createRenderPass()) {
            LOG_ERROR("Rendering", "Failed to create render pass!");
            return false;
        }
    }

    // Pipeline layout with push constants support
    VkDescriptorSetLayout deviceDescriptorSetLayout = vulkanDevice.getDescriptorSetLayout();

    // Add push constant range for chunk base offset
    VkPushConstantRange pushConstantRange = VulkanDevice::getPushConstantRange();

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &deviceDescriptorSetLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

    VkResult result = vkCreatePipelineLayout(vulkanDevice.getDevice(), &pipelineLayoutInfo, nullptr, &pipelineLayout);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create pipeline layout! Error: " << result);
        return false;
    }

    // The static voxel pipeline: voxel.frag, depth write ON, scene compare, full colour writes.
    if (!buildStaticPipeline(fragShaderModule, VK_TRUE, Graphics::DepthConvention::sceneDepthCompareOp(),
                             VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
                             graphicsPipeline, "static")) {
        return false;
    }

    // P-DP variants. Best effort: if voxel_depth.frag.spv is missing the feature is simply
    // unavailable (hasDepthPrepass() == false) and the normal path is unaffected.
    createDepthPrepassPipelines();
    return true;
}

bool RenderPipeline::ensureVoxFoundPipeline(const std::string& vertSpvPath) {
    if (voxFoundPipeline != VK_NULL_HANDLE) return true;
    if (pipelineLayout == VK_NULL_HANDLE || fragShaderModule == VK_NULL_HANDLE) return false;
    VkDevice device = vulkanDevice.getDevice();
    // Set 1 = the material/face texture table (one storage buffer, vertex stage). Set 0 and the push-constant
    // range are the static pipeline's, so this layout stays compatible with it for set 0 and push constants:
    // the shared set 0 is bound once with getGraphicsLayout() and only set 1 is bound with this layout.
    if (voxFoundSetLayout == VK_NULL_HANDLE) {
        VkDescriptorSetLayoutBinding b[2]{};
        for (uint32_t i = 0; i < 2; ++i) {   // 0 = face texture table, 1 = F2.11 per-draw chunk origins
            b[i].binding = i;
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
        }
        VkDescriptorSetLayoutCreateInfo li{};
        li.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        li.bindingCount = 2;
        li.pBindings = b;
        if (vkCreateDescriptorSetLayout(device, &li, nullptr, &voxFoundSetLayout) != VK_SUCCESS) {
            LOG_ERROR("RenderPipeline", "voxfound preview: set-1 layout creation failed");
            return false;
        }
    }
    if (voxFoundLayout == VK_NULL_HANDLE) {
        const VkDescriptorSetLayout sets[2] = {vulkanDevice.getDescriptorSetLayout(), voxFoundSetLayout};
        const VkPushConstantRange pcr = VulkanDevice::getPushConstantRange();
        VkPipelineLayoutCreateInfo pli{};
        pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pli.setLayoutCount = 2;
        pli.pSetLayouts = sets;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &pcr;
        if (vkCreatePipelineLayout(device, &pli, nullptr, &voxFoundLayout) != VK_SUCCESS) {
            LOG_ERROR("RenderPipeline", "voxfound preview: pipeline layout creation failed");
            return false;
        }
    }
    if (voxFoundPool == VK_NULL_HANDLE) {
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * kVoxFoundSets};
        VkDescriptorPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = kVoxFoundSets;   // F2.15f: the set cache
        pi.poolSizeCount = 1;
        pi.pPoolSizes = &ps;
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &voxFoundSetLayout;
        bool ok = vkCreateDescriptorPool(device, &pi, nullptr, &voxFoundPool) == VK_SUCCESS;
        ai.descriptorPool = voxFoundPool;
        for (auto& e : voxFoundSets) {
            e = VoxFoundSet{};
            ok = ok && vkAllocateDescriptorSets(device, &ai, &e.set) == VK_SUCCESS;
        }
        if (!ok) {
            LOG_ERROR("RenderPipeline", "voxfound preview: descriptor set allocation failed");
            return false;
        }
    }
    if (voxFoundVertModule == VK_NULL_HANDLE) {
        auto code = Utils::readFile(vertSpvPath);
        if (code.empty()) {
            LOG_WARN("RenderPipeline", "voxfound preview: cannot read " + vertSpvPath);
            return false;
        }
        voxFoundVertModule = createShaderModule(code);
    }
    // Instance (binding 1): uint a, uint b — the 8 B PackedFace record, nothing else (F2.5).
    VkVertexInputBindingDescription bind{};
    bind.binding = 1;
    bind.stride = 8;
    bind.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::vector<VkVertexInputAttributeDescription> attrs(2);
    for (uint32_t i = 0; i < 2; ++i) {
        attrs[i].binding = 1;
        attrs[i].location = 1 + i;
        attrs[i].format = VK_FORMAT_R32_UINT;
        attrs[i].offset = 4 * i;
    }
    return buildStaticPipeline(fragShaderModule, VK_TRUE, Graphics::DepthConvention::sceneDepthCompareOp(),
                               VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                   VK_COLOR_COMPONENT_A_BIT,
                               voxFoundPipeline, "voxfound preview", voxFoundVertModule, &bind, &attrs,
                               voxFoundLayout);
}

bool RenderPipeline::ensureVoxFoundMdiPipeline(const std::string& vertSpvPath) {
    if (voxFoundMdiPipeline != VK_NULL_HANDLE) return true;
    if (!ensureVoxFoundPipeline("shaders/voxfound_face.vert.spv")) return false;   // the layout + set 1
    if (voxFoundMdiVertModule == VK_NULL_HANDLE) {
        auto code = Utils::readFile(vertSpvPath);
        if (code.empty()) {
            LOG_WARN("RenderPipeline", "voxfound preview: cannot read " + vertSpvPath);
            return false;
        }
        voxFoundMdiVertModule = createShaderModule(code);
    }
    VkVertexInputBindingDescription bind{};
    bind.binding = 1;
    bind.stride = 8;
    bind.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::vector<VkVertexInputAttributeDescription> attrs(2);
    for (uint32_t i = 0; i < 2; ++i) {
        attrs[i].binding = 1;
        attrs[i].location = 1 + i;
        attrs[i].format = VK_FORMAT_R32_UINT;
        attrs[i].offset = 4 * i;
    }
    return buildStaticPipeline(fragShaderModule, VK_TRUE, Graphics::DepthConvention::sceneDepthCompareOp(),
                               VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                   VK_COLOR_COMPONENT_A_BIT,
                               voxFoundMdiPipeline, "voxfound preview (indirect)", voxFoundMdiVertModule, &bind,
                               &attrs, voxFoundLayout);
}

// docs/VoxelFoundationPlan.md F5.3: loose bodies, one transform each (voxfound_body.vert). The preview's layout (set 1 =
// face texture table + the pose buffer at binding 1) and state; the instance is BodyFace = PackedFace + body index.
bool RenderPipeline::ensureVoxFoundBodyPipeline(const std::string& vertSpvPath) {
    if (voxFoundBodyPipeline != VK_NULL_HANDLE) return true;
    if (!ensureVoxFoundPipeline("shaders/voxfound_face.vert.spv")) return false;   // the layout + set 1
    if (voxFoundBodyVertModule == VK_NULL_HANDLE) {
        auto code = Utils::readFile(vertSpvPath);
        if (code.empty()) {
            LOG_WARN("RenderPipeline", "voxfound bodies: cannot read " + vertSpvPath);
            return false;
        }
        voxFoundBodyVertModule = createShaderModule(code);
    }
    VkVertexInputBindingDescription bind{};
    bind.binding = 1;
    bind.stride = 12;
    bind.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::vector<VkVertexInputAttributeDescription> attrs(3);
    for (uint32_t i = 0; i < 3; ++i) {
        attrs[i].binding = 1;
        attrs[i].location = 1 + i;
        attrs[i].format = VK_FORMAT_R32_UINT;
        attrs[i].offset = 4 * i;
    }
    return buildStaticPipeline(fragShaderModule, VK_TRUE, Graphics::DepthConvention::sceneDepthCompareOp(),
                               VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                   VK_COLOR_COMPONENT_A_BIT,
                               voxFoundBodyPipeline, "voxfound bodies", voxFoundBodyVertModule, &bind, &attrs,
                               voxFoundLayout);
}

bool RenderPipeline::ensureVoxFoundLeafPipelines(const std::string& fragSpvPath) {
    if (voxFoundLeafPipeline != VK_NULL_HANDLE && voxFoundLeafMdiPipeline != VK_NULL_HANDLE) return true;
    if (!ensureVoxFoundPipeline("shaders/voxfound_face.vert.spv")) return false;
    if (voxFoundLeafFragModule == VK_NULL_HANDLE) {
        auto code = Utils::readFile(fragSpvPath);
        if (code.empty()) {
            LOG_WARN("RenderPipeline", "voxfound leaf mass: cannot read " + fragSpvPath);
            return false;
        }
        voxFoundLeafFragModule = createShaderModule(code);
    }
    VkVertexInputBindingDescription bind{};
    bind.binding = 1;
    bind.stride = 8;
    bind.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::vector<VkVertexInputAttributeDescription> attrs(2);
    for (uint32_t i = 0; i < 2; ++i) {
        attrs[i].binding = 1;
        attrs[i].location = 1 + i;
        attrs[i].format = VK_FORMAT_R32_UINT;
        attrs[i].offset = 4 * i;
    }
    const VkColorComponentFlags rgba =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (voxFoundLeafPipeline == VK_NULL_HANDLE &&
        !buildStaticPipeline(voxFoundLeafFragModule, VK_TRUE, Graphics::DepthConvention::sceneDepthCompareOp(), rgba,
                             voxFoundLeafPipeline, "voxfound leaf mass", voxFoundVertModule, &bind, &attrs,
                             voxFoundLayout))
        return false;
    if (voxFoundLeafMdiPipeline == VK_NULL_HANDLE) {
        if (!ensureVoxFoundMdiPipeline("shaders/voxfound_face_mdi.vert.spv")) return false;
        if (!buildStaticPipeline(voxFoundLeafFragModule, VK_TRUE, Graphics::DepthConvention::sceneDepthCompareOp(),
                                 rgba, voxFoundLeafMdiPipeline, "voxfound leaf mass (indirect)", voxFoundMdiVertModule,
                                 &bind, &attrs, voxFoundLayout))
            return false;
    }
    return true;
}

void RenderPipeline::bindVoxFoundFaceTex(VkCommandBuffer cmd, VkBuffer table, VkBuffer drawOrigins, bool leafSet,
                                         VkDeviceSize originsOffset) {
    (void)leafSet;   // F2.15f: the cache keys on the buffers
    if (voxFoundSets[0].set == VK_NULL_HANDLE || table == VK_NULL_HANDLE) return;
    const VkBuffer origins = drawOrigins != VK_NULL_HANDLE ? drawOrigins : table;   // placeholder for direct draws
    if (drawOrigins == VK_NULL_HANDLE) originsOffset = 0;
    VoxFoundSet* hit = nullptr;
    for (auto& e : voxFoundSets)
        if (e.table == table && e.origins == origins && e.offset == originsOffset) hit = &e;
    if (!hit) {
        // a miss: an unwritten set, else the least recently used one. A frame in flight may still read a written set,
        // so wait first (only after a region rebuild or a first use)
        for (auto& e : voxFoundSets)
            if (e.table == VK_NULL_HANDLE) {
                hit = &e;
                break;
            }
        if (!hit) {
            hit = &voxFoundSets[0];
            for (auto& e : voxFoundSets)
                if (e.used < hit->used) hit = &e;
        }
        if (hit->table != VK_NULL_HANDLE) vkDeviceWaitIdle(vulkanDevice.getDevice());
        const VkDescriptorSet set = hit->set;
        VkDescriptorBufferInfo bi[2] = {{table, 0, VK_WHOLE_SIZE}, {origins, originsOffset, VK_WHOLE_SIZE}};
        VkWriteDescriptorSet w[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            w[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[i].dstSet = set;
            w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
            w[i].pBufferInfo = &bi[i];
        }
        vkUpdateDescriptorSets(vulkanDevice.getDevice(), 2, w, 0, nullptr);
        hit->table = table;
        hit->origins = origins;
        hit->offset = originsOffset;
    }
    hit->used = ++voxFoundSetTick;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, voxFoundLayout, 1, 1, &hit->set, 0, nullptr);
}

void RenderPipeline::forgetVoxFoundSets() {
    for (auto& e : voxFoundSets) {
        e.table = VK_NULL_HANDLE;
        e.origins = VK_NULL_HANDLE;
        e.offset = 0;
        e.used = 0;
    }
}

bool RenderPipeline::buildStaticPipeline(VkShaderModule fragModule, VkBool32 depthWrite,
                                         VkCompareOp depthCompare, VkColorComponentFlags colorWriteMask,
                                         VkPipeline& out, const char* what, VkShaderModule vertModule,
                                         const VkVertexInputBindingDescription* instBinding,
                                         const std::vector<VkVertexInputAttributeDescription>* instAttrs,
                                         VkPipelineLayout layout) {
    // Vertex input - use both vertex and instance data
    auto vertexBindingDescription = Vertex::getBindingDescription();
    auto vertexAttributeDescriptions = Vertex::getAttributeDescriptions();
    auto instanceBindingDescription = instBinding ? *instBinding : InstanceData::getBindingDescription();
    std::vector<VkVertexInputAttributeDescription> instanceAttributeDescriptions;
    if (instAttrs) {
        instanceAttributeDescriptions = *instAttrs;
    } else {
        const auto a = InstanceData::getAttributeDescriptions();
        instanceAttributeDescriptions.assign(a.begin(), a.end());
    }
    const VkShaderModule vert = vertModule != VK_NULL_HANDLE ? vertModule : vertShaderModule;

    std::vector<VkVertexInputBindingDescription> bindingDescriptions = {
        vertexBindingDescription,
        instanceBindingDescription
    };

    std::vector<VkVertexInputAttributeDescription> attributeDescriptions;
    attributeDescriptions.insert(attributeDescriptions.end(), vertexAttributeDescriptions.begin(), vertexAttributeDescriptions.end());
    attributeDescriptions.insert(attributeDescriptions.end(), instanceAttributeDescriptions.begin(), instanceAttributeDescriptions.end());

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescriptions.size());
    vertexInputInfo.pVertexBindingDescriptions = bindingDescriptions.data();
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    // Input assembly
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    // Viewport and scissor will be dynamic
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    // Rasterizer
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_FRONT_BIT; // Cull front faces instead of back
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE; // Fixed to match vertex generation order
    rasterizer.depthBiasEnable = VK_FALSE;

    // Multisampling
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth and stencil testing
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = depthWrite;
    depthStencil.depthCompareOp = depthCompare;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    // Color blending
    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = colorWriteMask;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    // Dynamic state
    std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };

    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    // Shader stages (assuming shaders are already loaded)
    std::vector<VkPipelineShaderStageCreateInfo> shaderStages;

    if (vert != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = vert;
        vertShaderStageInfo.pName = "main";
        shaderStages.push_back(vertShaderStageInfo);
    }

    if (fragModule != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = fragModule;
        fragShaderStageInfo.pName = "main";
        shaderStages.push_back(fragShaderStageInfo);
    }

    // Graphics pipeline
    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = static_cast<uint32_t>(shaderStages.size());
    pipelineInfo.pStages = shaderStages.data();
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = layout != VK_NULL_HANDLE ? layout : pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkResult result = vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &out);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create " << what << " graphics pipeline! Error: " << result);
        out = VK_NULL_HANDLE;
        return false;
    }

    return true;
}

void RenderPipeline::destroyDepthPrepassPipelines() {
    VkDevice device = vulkanDevice.getDevice();
    if (depthPrepassPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, depthPrepassPipeline, nullptr);
        depthPrepassPipeline = VK_NULL_HANDLE;
    }
    if (graphicsPipelineAfterPrepass != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, graphicsPipelineAfterPrepass, nullptr);
        graphicsPipelineAfterPrepass = VK_NULL_HANDLE;
    }
    if (depthFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, depthFragShaderModule, nullptr);
        depthFragShaderModule = VK_NULL_HANDLE;
    }
}

void RenderPipeline::createDepthPrepassPipelines() {
    // Rebuilt with the static pipeline (window resize recreates it), so drop any old ones first.
    destroyDepthPrepassPipelines();
    auto fragCode = Utils::readFile("shaders/voxel_depth.frag.spv");
    if (fragCode.empty()) {
        LOG_WARN("RenderPipeline", "voxel_depth.frag.spv not found: depth prepass unavailable");
        return;
    }
    depthFragShaderModule = createShaderModule(fragCode);
    // Prepass: decide which fragments exist exactly as voxel.frag does, write depth, no colour.
    const bool okPre = buildStaticPipeline(depthFragShaderModule, VK_TRUE,
                                           Graphics::DepthConvention::sceneDepthCompareOp(),
                                           0, depthPrepassPipeline, "depth prepass");
    // Shading after the prepass: the depth buffer already holds the front-most static surface, so
    // test or-equal (the OIT pass relies on the same exact-depth reproducibility) and never write.
    // With writes off the hardware can reject hidden fragments BEFORE running voxel.frag, even
    // though voxel.frag contains discard.
    const bool okShade = buildStaticPipeline(fragShaderModule, VK_FALSE,
                                             Graphics::DepthConvention::sceneDepthCompareOpEqual(),
                                             VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                             VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT,
                                             graphicsPipelineAfterPrepass, "static (after prepass)");
    if (!okPre || !okShade) {
        LOG_WARN("RenderPipeline", "depth prepass pipelines failed: feature unavailable");
        destroyDepthPrepassPipelines();
    }
}

void RenderPipeline::bindDepthPrepassPipeline(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, depthPrepassPipeline);
}

void RenderPipeline::bindGraphicsPipelineAfterPrepass(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipelineAfterPrepass);
}

bool RenderPipeline::createGraphicsPipelineForDynamicSubcubes() {
    // Creates the Vulkan graphics pipeline for dynamic voxel rendering.
    //
    // Topology: TRIANGLE_LIST (6 vertices per face = 2 triangles)
    // Culling:  CULL_FRONT + FRONT_FACE_CCW → CW-wound triangles survive
    //
    // Used by both the GPU compute path (vkCmdDrawIndirect, non-indexed)
    // and the CPU fallback path (vkCmdDrawIndexed, 6 indices per face).
    //
    // Vertex input:
    //   Binding 0 (per-vertex):   Vertex { uint32_t vertexID } — 8 vertices
    //   Binding 1 (per-instance): DynamicSubcubeInstanceData (64 bytes)
    //
    // See docs/DynamicSubcubeRenderPipeline.md for rendering architecture.
    //
    if (renderPass == VK_NULL_HANDLE) {
        if (!createRenderPass()) {
            return false;
        }
    }
    
    // Vertex input - use vertex data and dynamic subcube instance data
    auto vertexBindingDescription = Vertex::getBindingDescription();
    auto vertexAttributeDescriptions = Vertex::getAttributeDescriptions();
    auto instanceBindingDescription = DynamicSubcubeInstanceData::getBindingDescription();
    auto instanceAttributeDescriptions = DynamicSubcubeInstanceData::getAttributeDescriptions();

    std::vector<VkVertexInputBindingDescription> bindingDescriptions = {
        vertexBindingDescription,
        instanceBindingDescription
    };

    std::vector<VkVertexInputAttributeDescription> attributeDescriptions;
    attributeDescriptions.insert(attributeDescriptions.end(), vertexAttributeDescriptions.begin(), vertexAttributeDescriptions.end());
    attributeDescriptions.insert(attributeDescriptions.end(), instanceAttributeDescriptions.begin(), instanceAttributeDescriptions.end());

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescriptions.size());
    vertexInputInfo.pVertexBindingDescriptions = bindingDescriptions.data();
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    // Rest of pipeline creation (same as regular pipeline)
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(vulkanDevice.getSwapChainExtent().width);
    viewport.height = static_cast<float>(vulkanDevice.getSwapChainExtent().height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = vulkanDevice.getSwapChainExtent();

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_FRONT_BIT; // Cull front faces instead of back
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOp();
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };

    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    // Create pipeline layout using the shared device descriptor set layout so that
    // voxel.frag can access all bindings (including binding 4 = AtlasUVBuffer).
    VkDescriptorSetLayout deviceDescriptorSetLayout = vulkanDevice.getDescriptorSetLayout();
    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &deviceDescriptorSetLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 0;  // No push constants needed
    pipelineLayoutInfo.pPushConstantRanges = nullptr;

    if (vkCreatePipelineLayout(vulkanDevice.getDevice(), &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create dynamic pipeline layout!");
    }

    // Shader stages
    VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
    vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertShaderStageInfo.module = vertShaderModule;
    vertShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
    fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragShaderStageInfo.module = fragShaderModule;
    fragShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

    // Create graphics pipeline
    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;
    pipelineInfo.basePipelineHandle = VK_NULL_HANDLE;

    if (vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &graphicsPipeline) != VK_SUCCESS) {
        throw std::runtime_error("Failed to create dynamic graphics pipeline!");
    }

    return true;
}

bool RenderPipeline::createCharacterPipeline() {
    if (renderPass == VK_NULL_HANDLE) {
        if (!createRenderPass()) {
            LOG_ERROR("Rendering", "Failed to create render pass!");
            return false;
        }
    }

    // Create Character Pipeline Layout
    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushConstantRange.offset = 0;
    pushConstantRange.size = 144; // mat4 model (64) + mat4 viewProj (64) + vec4 color (16)

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    VkDescriptorSetLayout descSetLayout = vulkanDevice.getDescriptorSetLayout();
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &descSetLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

    if (vkCreatePipelineLayout(vulkanDevice.getDevice(), &pipelineLayoutInfo, nullptr, &characterPipelineLayout) != VK_SUCCESS) {
        LOG_ERROR("Rendering", "Failed to create character pipeline layout!");
        return false;
    }

    // Vertex input
    // No vertex input - vertices are generated in the shader
    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 0;
    vertexInputInfo.pVertexBindingDescriptions = nullptr;
    vertexInputInfo.vertexAttributeDescriptionCount = 0;
    vertexInputInfo.pVertexAttributeDescriptions = nullptr;

    // Input assembly
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    // Viewport and scissor
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    // Rasterizer
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    // Multisampling
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth and stencil
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOp();
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    // Color blending
    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    // Dynamic state
    std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    // Shader stages
    VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
    vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertShaderStageInfo.module = characterVertShaderModule;
    vertShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
    fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragShaderStageInfo.module = characterFragShaderModule;
    fragShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = characterPipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;
    pipelineInfo.basePipelineHandle = VK_NULL_HANDLE;

    if (vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &characterPipeline) != VK_SUCCESS) {
        LOG_ERROR("Rendering", "Failed to create character graphics pipeline!");
        return false;
    }

    return true;
}

bool RenderPipeline::createDebugGraphicsPipeline() {
    // Similar to createGraphicsPipeline but with wireframe polygon mode and debug shaders
    
    // Vertex input - use both vertex and instance data (same as regular pipeline)
    auto vertexBindingDescription = Vertex::getBindingDescription();
    auto vertexAttributeDescriptions = Vertex::getAttributeDescriptions();
    auto instanceBindingDescription = InstanceData::getBindingDescription();
    auto instanceAttributeDescriptions = InstanceData::getAttributeDescriptions();

    std::vector<VkVertexInputBindingDescription> bindingDescriptions = {
        vertexBindingDescription,
        instanceBindingDescription
    };

    std::vector<VkVertexInputAttributeDescription> attributeDescriptions;
    attributeDescriptions.insert(attributeDescriptions.end(), vertexAttributeDescriptions.begin(), vertexAttributeDescriptions.end());
    attributeDescriptions.insert(attributeDescriptions.end(), instanceAttributeDescriptions.begin(), instanceAttributeDescriptions.end());

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescriptions.size());
    vertexInputInfo.pVertexBindingDescriptions = bindingDescriptions.data();
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    // Input assembly
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    // Viewport and scissor will be dynamic
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    // Rasterizer - KEY DIFFERENCE: Use LINE mode for wireframe visualization
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_LINE;  // Wireframe mode!
    rasterizer.lineWidth = 1.5f;  // Slightly thicker lines for visibility
    rasterizer.cullMode = VK_CULL_MODE_NONE;  // Show all geometry in debug mode
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    // Multisampling
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth and stencil testing
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOp();
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    // Color blending
    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    // Dynamic state
    std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };

    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    // Debug shader stages
    std::vector<VkPipelineShaderStageCreateInfo> shaderStages;
    
    if (debugVertShaderModule != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = debugVertShaderModule;
        vertShaderStageInfo.pName = "main";
        shaderStages.push_back(vertShaderStageInfo);
    }

    if (debugFragShaderModule != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = debugFragShaderModule;
        fragShaderStageInfo.pName = "main";
        shaderStages.push_back(fragShaderStageInfo);
    }

    if (shaderStages.empty()) {
        LOG_ERROR("Rendering", "Debug shaders not loaded!");
        return false;
    }

    // Graphics pipeline
    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = static_cast<uint32_t>(shaderStages.size());
    pipelineInfo.pStages = shaderStages.data();
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout;  // Use same layout as regular pipeline
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkResult result = vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &debugGraphicsPipeline);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create debug graphics pipeline! Error: " << result);
        return false;
    }

    LOG_INFO("Rendering", "Debug graphics pipeline created successfully");
    return true;
}

bool RenderPipeline::createDebugLinePipeline() {
    // Pipeline for debug line rendering (raycast visualization, etc.)
    
    // Vertex input - only position and color (simpler than voxel rendering)
    VkVertexInputBindingDescription bindingDescription{};
    bindingDescription.binding = 0;
    bindingDescription.stride = sizeof(float) * 6;  // 3 pos + 3 color
    bindingDescription.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    std::vector<VkVertexInputAttributeDescription> attributeDescriptions(2);
    // Position
    attributeDescriptions[0].binding = 0;
    attributeDescriptions[0].location = 0;
    attributeDescriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributeDescriptions[0].offset = 0;
    // Color
    attributeDescriptions[1].binding = 0;
    attributeDescriptions[1].location = 1;
    attributeDescriptions[1].format = VK_FORMAT_R32G32B32_SFLOAT;
    attributeDescriptions[1].offset = sizeof(float) * 3;

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    // Input assembly - LINE LIST topology
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    // Viewport and scissor (dynamic)
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    // Rasterizer
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 2.0f;  // Thicker lines for visibility
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    // Multisampling
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth testing - read but don't write (render on top)
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_FALSE;  // Don't write to depth buffer
    depthStencil.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOpEqual();
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    // Color blending with alpha
    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_TRUE;
    colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    // Dynamic state
    std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };

    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    // Shader stages
    std::vector<VkPipelineShaderStageCreateInfo> shaderStages;

    if (debugLineVertShaderModule != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
        vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
        vertShaderStageInfo.module = debugLineVertShaderModule;
        vertShaderStageInfo.pName = "main";
        shaderStages.push_back(vertShaderStageInfo);
    }

    if (debugLineFragShaderModule != VK_NULL_HANDLE) {
        VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
        fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        fragShaderStageInfo.module = debugLineFragShaderModule;
        fragShaderStageInfo.pName = "main";
        shaderStages.push_back(fragShaderStageInfo);
    }

    if (shaderStages.empty()) {
        LOG_ERROR("Rendering", "Debug line shaders not loaded!");
        return false;
    }

    // Graphics pipeline
    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = static_cast<uint32_t>(shaderStages.size());
    pipelineInfo.pStages = shaderStages.data();
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = pipelineLayout;  // Use same layout as regular pipeline
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    VkResult result = vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &debugLinePipeline);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create debug line pipeline! Error: " << result);
        return false;
    }

    LOG_INFO("Rendering", "Debug line pipeline created successfully");
    return true;
}

void RenderPipeline::setRenderPass(VkRenderPass pass) {
    if (ownsRenderPass && renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vulkanDevice.getDevice(), renderPass, nullptr);
    }
    renderPass = pass;
    ownsRenderPass = false;
}

void RenderPipeline::cleanup() {
    VkDevice device = vulkanDevice.getDevice();

    if (graphicsPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, graphicsPipeline, nullptr);
        graphicsPipeline = VK_NULL_HANDLE;
    }
    destroyDepthPrepassPipelines();   // P-DP variants + voxel_depth.frag module
    if (voxFoundPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, voxFoundPipeline, nullptr);
        voxFoundPipeline = VK_NULL_HANDLE;
    }
    if (voxFoundVertModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, voxFoundVertModule, nullptr);
        voxFoundVertModule = VK_NULL_HANDLE;
    }
    if (voxFoundMdiPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, voxFoundMdiPipeline, nullptr);
        voxFoundMdiPipeline = VK_NULL_HANDLE;
    }
    for (VkPipeline* p : {&voxFoundLeafPipeline, &voxFoundLeafMdiPipeline})   // F2.14f
        if (*p != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, *p, nullptr);
            *p = VK_NULL_HANDLE;
        }
    if (voxFoundLeafFragModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, voxFoundLeafFragModule, nullptr);
        voxFoundLeafFragModule = VK_NULL_HANDLE;
    }
    if (voxFoundMdiVertModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, voxFoundMdiVertModule, nullptr);
        voxFoundMdiVertModule = VK_NULL_HANDLE;
    }
    if (voxFoundBodyPipeline != VK_NULL_HANDLE) {   // F5.3
        vkDestroyPipeline(device, voxFoundBodyPipeline, nullptr);
        voxFoundBodyPipeline = VK_NULL_HANDLE;
    }
    if (voxFoundBodyVertModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, voxFoundBodyVertModule, nullptr);
        voxFoundBodyVertModule = VK_NULL_HANDLE;
    }
    if (voxFoundLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, voxFoundLayout, nullptr);
        voxFoundLayout = VK_NULL_HANDLE;
    }
    if (voxFoundPool != VK_NULL_HANDLE) {   // frees voxFoundSet with it
        vkDestroyDescriptorPool(device, voxFoundPool, nullptr);
        voxFoundPool = VK_NULL_HANDLE;
        for (auto& e : voxFoundSets) e = VoxFoundSet{};
    }
    if (voxFoundSetLayout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, voxFoundSetLayout, nullptr);
        voxFoundSetLayout = VK_NULL_HANDLE;
    }

    if (debugGraphicsPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, debugGraphicsPipeline, nullptr);
        debugGraphicsPipeline = VK_NULL_HANDLE;
    }

    if (debugLinePipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, debugLinePipeline, nullptr);
        debugLinePipeline = VK_NULL_HANDLE;
    }

    if (oitPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, oitPipeline, nullptr);
        oitPipeline = VK_NULL_HANDLE;
    }
    if (voxFoundOitPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, voxFoundOitPipeline, nullptr);
        voxFoundOitPipeline = VK_NULL_HANDLE;
    }
    if (voxFoundBodyOitPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, voxFoundBodyOitPipeline, nullptr);
        voxFoundBodyOitPipeline = VK_NULL_HANDLE;
    }
    for (VkPipeline* pp : {&voxFoundReflectionPipeline, &voxFoundMirrorPipeline})   // S3
        if (*pp != VK_NULL_HANDLE) {
            vkDestroyPipeline(device, *pp, nullptr);
            *pp = VK_NULL_HANDLE;
        }
    if (voxFoundMirrorLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, voxFoundMirrorLayout, nullptr);
        voxFoundMirrorLayout = VK_NULL_HANDLE;
    }
    if (voxFoundMirrorFragModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, voxFoundMirrorFragModule, nullptr);
        voxFoundMirrorFragModule = VK_NULL_HANDLE;
    }

    if (oitFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, oitFragShaderModule, nullptr);
        oitFragShaderModule = VK_NULL_HANDLE;
    }

    // Mirror pipeline cleanup
    if (reflectionScenePipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, reflectionScenePipeline, nullptr);
        reflectionScenePipeline = VK_NULL_HANDLE;
    }
    if (skyPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, skyPipeline, nullptr);
        skyPipeline = VK_NULL_HANDLE;
    }
    if (skyVertShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, skyVertShaderModule, nullptr);
        skyVertShaderModule = VK_NULL_HANDLE;
    }
    if (skyFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, skyFragShaderModule, nullptr);
        skyFragShaderModule = VK_NULL_HANDLE;
    }
    if (skyPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, skyPipelineLayout, nullptr);
        skyPipelineLayout = VK_NULL_HANDLE;
    }
    if (mirrorPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, mirrorPipeline, nullptr);
        mirrorPipeline = VK_NULL_HANDLE;
    }
    if (mirrorFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, mirrorFragShaderModule, nullptr);
        mirrorFragShaderModule = VK_NULL_HANDLE;
    }
    if (mirrorPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, mirrorPipelineLayout, nullptr);
        mirrorPipelineLayout = VK_NULL_HANDLE;
    }
    if (mirrorDescriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, mirrorDescriptorPool, nullptr);
        mirrorDescriptorPool = VK_NULL_HANDLE;
        mirrorReflectionDescriptorSet = VK_NULL_HANDLE;
    }
    if (mirrorReflectionDescSetLayout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(device, mirrorReflectionDescSetLayout, nullptr);
        mirrorReflectionDescSetLayout = VK_NULL_HANDLE;
    }

    if (characterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, characterPipeline, nullptr);
        characterPipeline = VK_NULL_HANDLE;
    }

    if (instancedCharacterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, instancedCharacterPipeline, nullptr);
        instancedCharacterPipeline = VK_NULL_HANDLE;
    }

    if (reflectionInstancedCharacterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, reflectionInstancedCharacterPipeline, nullptr);
        reflectionInstancedCharacterPipeline = VK_NULL_HANDLE;
    }

    if (translucentInstancedCharacterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, translucentInstancedCharacterPipeline, nullptr);
        translucentInstancedCharacterPipeline = VK_NULL_HANDLE;
    }

    if (characterPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, characterPipelineLayout, nullptr);
        characterPipelineLayout = VK_NULL_HANDLE;
    }

    if (instancedCharacterPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, instancedCharacterPipelineLayout, nullptr);
        instancedCharacterPipelineLayout = VK_NULL_HANDLE;
    }

    if (pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, pipelineLayout, nullptr);
        pipelineLayout = VK_NULL_HANDLE;
    }

    if (ownsRenderPass && renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(device, renderPass, nullptr);
        renderPass = VK_NULL_HANDLE;
    }

    // Note: descriptorSetLayout is now managed by VulkanDevice, don't destroy it here

    if (vertShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, vertShaderModule, nullptr);
        vertShaderModule = VK_NULL_HANDLE;
    }

    if (fragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, fragShaderModule, nullptr);
        fragShaderModule = VK_NULL_HANDLE;
    }

    if (characterVertShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, characterVertShaderModule, nullptr);
        characterVertShaderModule = VK_NULL_HANDLE;
    }

    if (characterFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, characterFragShaderModule, nullptr);
        characterFragShaderModule = VK_NULL_HANDLE;
    }

    if (instancedCharacterVertShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, instancedCharacterVertShaderModule, nullptr);
        instancedCharacterVertShaderModule = VK_NULL_HANDLE;
    }

    if (instancedCharacterFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, instancedCharacterFragShaderModule, nullptr);
        instancedCharacterFragShaderModule = VK_NULL_HANDLE;
    }

    if (debugVertShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, debugVertShaderModule, nullptr);
        debugVertShaderModule = VK_NULL_HANDLE;
    }

    if (debugFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, debugFragShaderModule, nullptr);
        debugFragShaderModule = VK_NULL_HANDLE;
    }

    if (debugLineVertShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, debugLineVertShaderModule, nullptr);
        debugLineVertShaderModule = VK_NULL_HANDLE;
    }

    if (debugLineFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, debugLineFragShaderModule, nullptr);
        debugLineFragShaderModule = VK_NULL_HANDLE;
    }
}

bool RenderPipeline::loadShaders(const std::string& vertPath, const std::string& fragPath) {
    auto vertShaderCode = Utils::readFile(vertPath);
    auto fragShaderCode = Utils::readFile(fragPath);

    if (vertShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load vertex shader: " << vertPath);
        return false;
    }

    if (fragShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load fragment shader: " << fragPath);
        return false;
    }

    vertShaderModule = createShaderModule(vertShaderCode);
    fragShaderModule = createShaderModule(fragShaderCode);

    if (vertShaderModule == VK_NULL_HANDLE || fragShaderModule == VK_NULL_HANDLE) {
        LOG_ERROR("Rendering", "Failed to create shader modules!");
        return false;
    }

    return true;
}

bool RenderPipeline::loadCharacterShaders(const std::string& vertPath, const std::string& fragPath) {
    auto vertShaderCode = Utils::readFile(vertPath);
    auto fragShaderCode = Utils::readFile(fragPath);

    if (vertShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load character vertex shader: " << vertPath);
        return false;
    }

    if (fragShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load character fragment shader: " << fragPath);
        return false;
    }

    characterVertShaderModule = createShaderModule(vertShaderCode);
    characterFragShaderModule = createShaderModule(fragShaderCode);

    if (characterVertShaderModule == VK_NULL_HANDLE || characterFragShaderModule == VK_NULL_HANDLE) {
        LOG_ERROR("Rendering", "Failed to create character shader modules!");
        return false;
    }

    return true;
}

bool RenderPipeline::loadDebugShaders(const std::string& vertPath, const std::string& fragPath) {
    auto vertShaderCode = Utils::readFile(vertPath);
    auto fragShaderCode = Utils::readFile(fragPath);

    if (vertShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load debug vertex shader: " << vertPath);
        return false;
    }

    if (fragShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load debug fragment shader: " << fragPath);
        return false;
    }

    debugVertShaderModule = createShaderModule(vertShaderCode);
    debugFragShaderModule = createShaderModule(fragShaderCode);

    if (debugVertShaderModule == VK_NULL_HANDLE || debugFragShaderModule == VK_NULL_HANDLE) {
        LOG_ERROR("Rendering", "Failed to create debug shader modules!");
        return false;
    }

    return true;
}

bool RenderPipeline::loadDebugLineShaders(const std::string& vertPath, const std::string& fragPath) {
    auto vertShaderCode = Utils::readFile(vertPath);
    auto fragShaderCode = Utils::readFile(fragPath);

    if (vertShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load debug line vertex shader: " << vertPath);
        return false;
    }

    if (fragShaderCode.empty()) {
        LOG_ERROR_FMT("Rendering", "Failed to load debug line fragment shader: " << fragPath);
        return false;
    }

    debugLineVertShaderModule = createShaderModule(vertShaderCode);
    debugLineFragShaderModule = createShaderModule(fragShaderCode);

    if (debugLineVertShaderModule == VK_NULL_HANDLE || debugLineFragShaderModule == VK_NULL_HANDLE) {
        LOG_ERROR("Rendering", "Failed to create debug line shader modules!");
        return false;
    }

    return true;
}

void RenderPipeline::bindGraphicsPipeline(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, graphicsPipeline);
}

void RenderPipeline::bindCharacterPipeline(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, characterPipeline);
}

void RenderPipeline::bindDebugGraphicsPipeline(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, debugGraphicsPipeline);
}

void RenderPipeline::bindDebugLinePipeline(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, debugLinePipeline);
}

void RenderPipeline::bindOITPipeline(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, oitPipeline);
}

bool RenderPipeline::createOITPipeline(VkRenderPass oitRenderPass) {
    VkDevice device = vulkanDevice.getDevice();
    m_oitRenderPass = oitRenderPass;
    if (voxFoundOitPipeline != VK_NULL_HANDLE) {   // rebuilt against the new pass on its next use
        vkDestroyPipeline(device, voxFoundOitPipeline, nullptr);
        voxFoundOitPipeline = VK_NULL_HANDLE;
    }
    if (voxFoundBodyOitPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, voxFoundBodyOitPipeline, nullptr);
        voxFoundBodyOitPipeline = VK_NULL_HANDLE;
    }

    // Load transparent_voxel.frag shader
    auto fragCode = Utils::readFile("shaders/transparent_voxel.frag.spv");
    if (fragCode.empty()) {
        LOG_ERROR("RenderPipeline", "Failed to load transparent_voxel.frag.spv");
        return false;
    }
    if (oitFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, oitFragShaderModule, nullptr);
        oitFragShaderModule = VK_NULL_HANDLE;
    }
    oitFragShaderModule = createShaderModule(fragCode);

    // Vertex stage: same static_voxel.vert as opaque pass
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertShaderModule; // already loaded (static_voxel.vert)
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = oitFragShaderModule;
    stages[1].pName = "main";

    // Same vertex input as opaque pipeline
    auto vertexBindingDescription = Vertex::getBindingDescription();
    auto vertexAttributeDescriptions = Vertex::getAttributeDescriptions();
    auto instanceBindingDescription = InstanceData::getBindingDescription();
    auto instanceAttributeDescriptions = InstanceData::getAttributeDescriptions();

    std::vector<VkVertexInputBindingDescription> bindingDescs = { vertexBindingDescription, instanceBindingDescription };
    std::vector<VkVertexInputAttributeDescription> attrDescs;
    attrDescs.insert(attrDescs.end(), vertexAttributeDescriptions.begin(), vertexAttributeDescriptions.end());
    attrDescs.insert(attrDescs.end(), instanceAttributeDescriptions.begin(), instanceAttributeDescriptions.end());

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescs.size());
    vi.pVertexBindingDescriptions = bindingDescs.data();
    vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrDescs.size());
    vi.pVertexAttributeDescriptions = attrDescs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1; vps.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.lineWidth = 1.0f;
    rs.cullMode = VK_CULL_MODE_NONE; // No culling for transparent — show both sides
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth: test=true (occlude by opaque geometry), write=false (don't overwrite opaque depth)
    // Use LESS_OR_EQUAL (not LESS) because early-z in the opaque pass may have written depth for
    // glass fragments before voxel.frag discards them. Those fragments land at exactly the same
    // depth in the OIT pass, so LESS would fail (D < D = false). LESS_OR_EQUAL passes correctly.
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable  = VK_TRUE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp   = Graphics::DepthConvention::sceneDepthCompareOpEqual();

    // Blend attachment 0 (accum): additive blending — src=ONE, dst=ONE
    VkPipelineColorBlendAttachmentState blendAccum{};
    blendAccum.blendEnable = VK_TRUE;
    blendAccum.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAccum.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAccum.colorBlendOp        = VK_BLEND_OP_ADD;
    blendAccum.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAccum.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendAccum.alphaBlendOp        = VK_BLEND_OP_ADD;
    blendAccum.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;

    // Blend attachment 1 (reveal): multiplicative — dst = src_color * dst (1-alpha accumulates)
    VkPipelineColorBlendAttachmentState blendReveal{};
    blendReveal.blendEnable = VK_TRUE;
    blendReveal.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    blendReveal.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    blendReveal.colorBlendOp        = VK_BLEND_OP_ADD;
    blendReveal.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    blendReveal.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    blendReveal.alphaBlendOp        = VK_BLEND_OP_ADD;
    blendReveal.colorWriteMask      = VK_COLOR_COMPONENT_R_BIT;

    std::array<VkPipelineColorBlendAttachmentState, 2> blendAtts = { blendAccum, blendReveal };
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 2; cb.pAttachments = blendAtts.data();

    std::vector<VkDynamicState> dynStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = static_cast<uint32_t>(dynStates.size());
    dyn.pDynamicStates = dynStates.data();

    VkGraphicsPipelineCreateInfo gpi{};
    gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpi.stageCount = 2; gpi.pStages = stages;
    gpi.pVertexInputState   = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState      = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState   = &ms;
    gpi.pDepthStencilState  = &ds;
    gpi.pColorBlendState    = &cb;
    gpi.pDynamicState       = &dyn;
    gpi.layout      = pipelineLayout; // same layout as opaque
    gpi.renderPass  = oitRenderPass;
    gpi.subpass     = 0;

    if (oitPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, oitPipeline, nullptr);
        oitPipeline = VK_NULL_HANDLE;
    }
    VkResult res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpi, nullptr, &oitPipeline);
    if (res != VK_SUCCESS) {
        LOG_ERROR_FMT("RenderPipeline", "Failed to create OIT pipeline! VkResult=" << res);
        return false;
    }
    LOG_INFO("RenderPipeline", "OIT transparent pipeline created");
    return true;
}

bool RenderPipeline::ensureVoxFoundOitPipeline() {
    if (voxFoundOitPipeline != VK_NULL_HANDLE) return true;
    if (m_oitRenderPass == VK_NULL_HANDLE || oitFragShaderModule == VK_NULL_HANDLE) return false;
    if (!ensureVoxFoundPipeline("shaders/voxfound_face.vert.spv")) return false;   // the layout, set 1, the vert module
    VkDevice device = vulkanDevice.getDevice();
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = voxFoundVertModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = oitFragShaderModule;
    stages[1].pName = "main";
    // the voxfound input: the cube vertex buffer (binding 0) + the 8 B PackedFace (binding 1), as ensureVoxFoundPipeline
    const auto vb = Vertex::getBindingDescription();
    const auto va = Vertex::getAttributeDescriptions();
    VkVertexInputBindingDescription fb{};
    fb.binding = 1;
    fb.stride = 8;
    fb.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::vector<VkVertexInputBindingDescription> binds = {vb, fb};
    std::vector<VkVertexInputAttributeDescription> attrs(va.begin(), va.end());
    for (uint32_t i = 0; i < 2; ++i) {
        VkVertexInputAttributeDescription a{};
        a.binding = 1;
        a.location = 1 + i;
        a.format = VK_FORMAT_R32_UINT;
        a.offset = 4 * i;
        attrs.push_back(a);
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = uint32_t(binds.size());
    vi.pVertexBindingDescriptions = binds.data();
    vi.vertexAttributeDescriptionCount = uint32_t(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1;
    vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};   // the OIT pass's: no cull (both sides), as createOITPipeline
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOpEqual();
    VkPipelineColorBlendAttachmentState accum{};
    accum.blendEnable = VK_TRUE;
    accum.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.colorBlendOp = VK_BLEND_OP_ADD;
    accum.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.alphaBlendOp = VK_BLEND_OP_ADD;
    accum.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendAttachmentState reveal{};
    reveal.blendEnable = VK_TRUE;
    reveal.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    reveal.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    reveal.colorBlendOp = VK_BLEND_OP_ADD;
    reveal.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    reveal.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    reveal.alphaBlendOp = VK_BLEND_OP_ADD;
    reveal.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    std::array<VkPipelineColorBlendAttachmentState, 2> atts = {accum, reveal};
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 2;
    cb.pAttachments = atts.data();
    std::vector<VkDynamicState> dynStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = uint32_t(dynStates.size());
    dyn.pDynamicStates = dynStates.data();
    VkGraphicsPipelineCreateInfo gpi{};
    gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpi.stageCount = 2;
    gpi.pStages = stages;
    gpi.pVertexInputState = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState = &ms;
    gpi.pDepthStencilState = &ds;
    gpi.pColorBlendState = &cb;
    gpi.pDynamicState = &dyn;
    gpi.layout = voxFoundLayout;
    gpi.renderPass = m_oitRenderPass;
    gpi.subpass = 0;
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpi, nullptr, &voxFoundOitPipeline) != VK_SUCCESS) {
        voxFoundOitPipeline = VK_NULL_HANDLE;
        LOG_ERROR("RenderPipeline", "voxfound OIT pipeline creation failed");
        return false;
    }
    LOG_INFO("RenderPipeline", "voxfound OIT (glass) pipeline created");
    return true;
}

// S9b: glass shards -- loose bodies of a transparent material through the OIT pass (a clone of the face one).
bool RenderPipeline::ensureVoxFoundBodyOitPipeline() {
    if (voxFoundBodyOitPipeline != VK_NULL_HANDLE) return true;
    if (m_oitRenderPass == VK_NULL_HANDLE || oitFragShaderModule == VK_NULL_HANDLE) return false;
    if (!ensureVoxFoundBodyPipeline("shaders/voxfound_body.vert.spv")) return false;   // layout, set 1, the body vert
    VkDevice device = vulkanDevice.getDevice();
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = voxFoundBodyVertModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = oitFragShaderModule;
    stages[1].pName = "main";
    // the voxfound input: the cube vertex buffer (binding 0) + the 8 B PackedFace (binding 1), as ensureVoxFoundPipeline
    const auto vb = Vertex::getBindingDescription();
    const auto va = Vertex::getAttributeDescriptions();
    VkVertexInputBindingDescription fb{};
    fb.binding = 1;
    fb.stride = 12;   // BodyFace: PackedFace + body index
    fb.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::vector<VkVertexInputBindingDescription> binds = {vb, fb};
    std::vector<VkVertexInputAttributeDescription> attrs(va.begin(), va.end());
    for (uint32_t i = 0; i < 3; ++i) {
        VkVertexInputAttributeDescription a{};
        a.binding = 1;
        a.location = 1 + i;
        a.format = VK_FORMAT_R32_UINT;
        a.offset = 4 * i;
        attrs.push_back(a);
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = uint32_t(binds.size());
    vi.pVertexBindingDescriptions = binds.data();
    vi.vertexAttributeDescriptionCount = uint32_t(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1;
    vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};   // the OIT pass's: no cull (both sides), as createOITPipeline
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOpEqual();
    VkPipelineColorBlendAttachmentState accum{};
    accum.blendEnable = VK_TRUE;
    accum.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.colorBlendOp = VK_BLEND_OP_ADD;
    accum.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    accum.alphaBlendOp = VK_BLEND_OP_ADD;
    accum.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                           VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendAttachmentState reveal{};
    reveal.blendEnable = VK_TRUE;
    reveal.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
    reveal.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
    reveal.colorBlendOp = VK_BLEND_OP_ADD;
    reveal.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    reveal.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    reveal.alphaBlendOp = VK_BLEND_OP_ADD;
    reveal.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    std::array<VkPipelineColorBlendAttachmentState, 2> atts = {accum, reveal};
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 2;
    cb.pAttachments = atts.data();
    std::vector<VkDynamicState> dynStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = uint32_t(dynStates.size());
    dyn.pDynamicStates = dynStates.data();
    VkGraphicsPipelineCreateInfo gpi{};
    gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpi.stageCount = 2;
    gpi.pStages = stages;
    gpi.pVertexInputState = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState = &ms;
    gpi.pDepthStencilState = &ds;
    gpi.pColorBlendState = &cb;
    gpi.pDynamicState = &dyn;
    gpi.layout = voxFoundLayout;
    gpi.renderPass = m_oitRenderPass;
    gpi.subpass = 0;
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpi, nullptr, &voxFoundBodyOitPipeline) != VK_SUCCESS) {
        voxFoundBodyOitPipeline = VK_NULL_HANDLE;
        LOG_ERROR("RenderPipeline", "voxfound body OIT pipeline creation failed");
        return false;
    }
    LOG_INFO("RenderPipeline", "voxfound body OIT (glass shards) pipeline created");
    return true;
}

bool RenderPipeline::createRenderPass() {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = VK_FORMAT_B8G8R8A8_SRGB; // Should be determined by swapchain
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = findDepthFormat();
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkAttachmentReference depthAttachmentRef{};
    depthAttachmentRef.attachment = 1;
    depthAttachmentRef.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;
    subpass.pDepthStencilAttachment = &depthAttachmentRef;

    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;

    std::array<VkAttachmentDescription, 2> attachments = {colorAttachment, depthAttachment};
    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;

    VkResult result = vkCreateRenderPass(vulkanDevice.getDevice(), &renderPassInfo, nullptr, &renderPass);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create render pass! Error: " << result);
        return false;
    }

    return true;
}

VkShaderModule RenderPipeline::createShaderModule(const std::vector<char>& code) {
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size();
    createInfo.pCode = reinterpret_cast<const uint32_t*>(code.data());

    VkShaderModule shaderModule;
    VkResult result = vkCreateShaderModule(vulkanDevice.getDevice(), &createInfo, nullptr, &shaderModule);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create shader module! Error: " << result);
        return VK_NULL_HANDLE;
    }

    return shaderModule;
}

bool RenderPipeline::createDescriptorSetLayout() {
    LOG_DEBUG("Rendering", "Creating descriptor set layout with texture atlas support...");
    
    // UBO binding (binding 0)
    VkDescriptorSetLayoutBinding uboLayoutBinding{};
    uboLayoutBinding.binding = 0;
    uboLayoutBinding.descriptorCount = 1;
    uboLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboLayoutBinding.pImmutableSamplers = nullptr;
    uboLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    // Texture atlas sampler binding (binding 1)
    VkDescriptorSetLayoutBinding samplerLayoutBinding{};
    samplerLayoutBinding.binding = 1;
    samplerLayoutBinding.descriptorCount = 1;
    samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerLayoutBinding.pImmutableSamplers = nullptr;
    samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Shadow map sampler binding (binding 2)
    VkDescriptorSetLayoutBinding shadowMapLayoutBinding{};
    shadowMapLayoutBinding.binding = 2;
    shadowMapLayoutBinding.descriptorCount = 1;
    shadowMapLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    shadowMapLayoutBinding.pImmutableSamplers = nullptr;
    shadowMapLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // All bindings
    std::array<VkDescriptorSetLayoutBinding, 3> bindings = {uboLayoutBinding, samplerLayoutBinding, shadowMapLayoutBinding};
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings = bindings.data();

    VkResult result = vkCreateDescriptorSetLayout(vulkanDevice.getDevice(), &layoutInfo, nullptr, &descriptorSetLayout);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create descriptor set layout! Error: " << result);
        return false;
    }
    
    LOG_DEBUG_FMT("Rendering", "Descriptor set layout created successfully with texture atlas: " << descriptorSetLayout);

    return true;
}

bool RenderPipeline::createDynamicDescriptorSetLayout() {
    LOG_DEBUG("Rendering", "Creating dynamic descriptor set layout (same as static for texture consistency)...");
    
    // UBO binding (binding 0)
    VkDescriptorSetLayoutBinding uboLayoutBinding{};
    uboLayoutBinding.binding = 0;
    uboLayoutBinding.descriptorCount = 1;
    uboLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    uboLayoutBinding.pImmutableSamplers = nullptr;
    uboLayoutBinding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;

    // Texture sampler binding (binding 1) - same as static pipeline for compatibility
    VkDescriptorSetLayoutBinding samplerLayoutBinding{};
    samplerLayoutBinding.binding = 1;
    samplerLayoutBinding.descriptorCount = 1;
    samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerLayoutBinding.pImmutableSamplers = nullptr;
    samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    std::array<VkDescriptorSetLayoutBinding, 2> bindings = {uboLayoutBinding, samplerLayoutBinding};
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings = bindings.data();

    VkResult result = vkCreateDescriptorSetLayout(vulkanDevice.getDevice(), &layoutInfo, nullptr, &descriptorSetLayout);
    if (result != VK_SUCCESS) {
        LOG_ERROR_FMT("Rendering", "Failed to create dynamic descriptor set layout! Error: " << result);
        return false;
    }
    
    LOG_DEBUG_FMT("Rendering", "Dynamic descriptor set layout created successfully: " << descriptorSetLayout);

    return true;
}

VkFormat RenderPipeline::findSupportedFormat(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features) {
    for (VkFormat format : candidates) {
        VkFormatProperties props;
        vkGetPhysicalDeviceFormatProperties(vulkanDevice.getPhysicalDevice(), format, &props);

        if (tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features) {
            return format;
        } else if (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features) {
            return format;
        }
    }

    return VK_FORMAT_UNDEFINED;
}

VkFormat RenderPipeline::findDepthFormat() {
    return findSupportedFormat(
        {VK_FORMAT_D32_SFLOAT, VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT},
        VK_IMAGE_TILING_OPTIMAL,
        VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT
    );
}

bool RenderPipeline::loadInstancedCharacterShaders(const std::string& vertPath, const std::string& fragPath) {
    auto vertCode = Utils::readFile(vertPath);
    auto fragCode = Utils::readFile(fragPath);

    if (vertCode.empty() || fragCode.empty()) {
        LOG_ERROR("Rendering", "Failed to load instanced character shader files!");
        return false;
    }

    instancedCharacterVertShaderModule = createShaderModule(vertCode);
    instancedCharacterFragShaderModule = createShaderModule(fragCode);

    if (instancedCharacterVertShaderModule == VK_NULL_HANDLE || instancedCharacterFragShaderModule == VK_NULL_HANDLE) {
        return false;
    }

    return true;
}

bool RenderPipeline::createInstancedCharacterPipeline() {
    if (instancedCharacterVertShaderModule == VK_NULL_HANDLE || instancedCharacterFragShaderModule == VK_NULL_HANDLE) {
        LOG_ERROR("Rendering", "Instanced character shaders not loaded!");
        return false;
    }

    // Pipeline layout with push constants support
    VkDescriptorSetLayout deviceDescriptorSetLayout = vulkanDevice.getDescriptorSetLayout();
    
    // Add push constant range for model matrix
    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushConstantRange.offset = 0;
    // viewProj + bakedLight + boneBase (the per-bone-group model matrix moved to the
    // bone SSBO — see docs/CharacterPipelineScaling.md P2.2).
    pushConstantRange.size = sizeof(glm::mat4) + sizeof(glm::vec4) + sizeof(uint32_t);

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &deviceDescriptorSetLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

    if (vkCreatePipelineLayout(vulkanDevice.getDevice(), &pipelineLayoutInfo, nullptr, &instancedCharacterPipelineLayout) != VK_SUCCESS) {
        LOG_ERROR("Rendering", "Failed to create instanced character pipeline layout!");
        return false;
    }

    // Vertex input - Use CharacterInstanceData
    auto bindingDescription = CharacterInstanceData::getBindingDescription();
    auto attributeDescriptions = CharacterInstanceData::getAttributeDescriptions();

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = 1;
    vertexInputInfo.pVertexBindingDescriptions = &bindingDescription;
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributeDescriptions.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributeDescriptions.data();

    // Input assembly
    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    // Viewport and scissor
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    // Rasterizer
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    // Multisampling
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth and stencil
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOp();
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    // Color blending
    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.logicOp = VK_LOGIC_OP_COPY;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &colorBlendAttachment;

    // Dynamic state
    std::vector<VkDynamicState> dynamicStates = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR
    };
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    // Shader stages
    VkPipelineShaderStageCreateInfo vertShaderStageInfo{};
    vertShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    vertShaderStageInfo.stage = VK_SHADER_STAGE_VERTEX_BIT;
    vertShaderStageInfo.module = instancedCharacterVertShaderModule;
    vertShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo fragShaderStageInfo{};
    fragShaderStageInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    fragShaderStageInfo.stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    fragShaderStageInfo.module = instancedCharacterFragShaderModule;
    fragShaderStageInfo.pName = "main";

    VkPipelineShaderStageCreateInfo shaderStages[] = {vertShaderStageInfo, fragShaderStageInfo};

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = shaderStages;
    pipelineInfo.pVertexInputState = &vertexInputInfo;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = instancedCharacterPipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;
    pipelineInfo.basePipelineHandle = VK_NULL_HANDLE;

    if (instancedCharacterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vulkanDevice.getDevice(), instancedCharacterPipeline, nullptr);
        instancedCharacterPipeline = VK_NULL_HANDLE;
    }
    if (vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &instancedCharacterPipeline) != VK_SUCCESS) {
        LOG_ERROR("Rendering", "Failed to create instanced character graphics pipeline!");
        return false;
    }

    // Translucent variant: identical pipeline with alpha blending on and depth
    // WRITE off, for characters whose per-character alpha is < 1 (incorporeal
    // undead — see RagdollCharacter::setRenderAlpha). Depth test stays on so
    // they are still occluded by the world; not writing depth is what lets two
    // translucent bodies overlap without punching holes in each other. The
    // opaque pipeline above is untouched, and RenderCoordinator keeps these
    // characters in a separate batch list drawn after the opaque ones — so
    // nothing about ordinary character rendering changes.
    colorBlendAttachment.blendEnable = VK_TRUE;
    colorBlendAttachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
    colorBlendAttachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.colorBlendOp = VK_BLEND_OP_ADD;
    // The scene image's alpha is the temporal resolve's trust in its history (voxel.frag's last
    // line). A translucent character moves over a background whose history knows nothing of it, so
    // it lowers that trust by its own opacity: alpha = background trust * (1 - character alpha).
    // (Was: alpha = character alpha, which made a faint ghost the MOST distrusted pixel.)
    colorBlendAttachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
    colorBlendAttachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    colorBlendAttachment.alphaBlendOp = VK_BLEND_OP_ADD;
    depthStencil.depthWriteEnable = VK_FALSE;
    if (translucentInstancedCharacterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vulkanDevice.getDevice(), translucentInstancedCharacterPipeline, nullptr);
        translucentInstancedCharacterPipeline = VK_NULL_HANDLE;
    }
    if (vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo,
                                  nullptr, &translucentInstancedCharacterPipeline) != VK_SUCCESS) {
        LOG_ERROR("Rendering", "Failed to create translucent character graphics pipeline!");
        return false;
    }
    colorBlendAttachment.blendEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_TRUE;

    // Reflection variant: identical pipeline but FRONT_BIT culling. Characters drawn into the
    // mirror reflection are seen through the reflected view (mainView * reflMat), which has
    // det=-1 and flips triangle winding — so they need the opposite cull from the main pass
    // (BACK_BIT), exactly like reflectionScenePipeline vs the main voxel pipeline.
    rasterizer.cullMode = VK_CULL_MODE_FRONT_BIT;
    if (reflectionInstancedCharacterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vulkanDevice.getDevice(), reflectionInstancedCharacterPipeline, nullptr);
        reflectionInstancedCharacterPipeline = VK_NULL_HANDLE;
    }
    if (vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &reflectionInstancedCharacterPipeline) != VK_SUCCESS) {
        LOG_ERROR("Rendering", "Failed to create reflection instanced character graphics pipeline!");
        return false;
    }

    return true;
}

void RenderPipeline::bindInstancedCharacterPipeline(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, instancedCharacterPipeline);
}

void RenderPipeline::bindMirrorPipeline(VkCommandBuffer commandBuffer, uint32_t frameIndex, VkDescriptorSet mirrorReflDescSet) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, mirrorPipeline);
    // Bind reflection texture at set 1
    if (mirrorReflDescSet != VK_NULL_HANDLE) {
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
            mirrorPipelineLayout, 1, 1, &mirrorReflDescSet, 0, nullptr);
    }
}

bool RenderPipeline::createSkyPipeline(VkRenderPass sceneRenderPass) {
    VkDevice device = vulkanDevice.getDevice();

    auto vertCode = Utils::readFile("shaders/sky.vert.spv");
    auto fragCode = Utils::readFile("shaders/sky.frag.spv");
    if (vertCode.empty() || fragCode.empty()) {
        // build_shaders.bat is an EXPLICIT list of files, not a glob — a shader added to the repo but
        // not to that list produces exactly this, and the symptom (no sky) looks like a logic bug.
        LOG_ERROR("RenderPipeline", "Failed to load sky.vert.spv / sky.frag.spv (is sky.* in build_shaders.bat?)");
        return false;
    }
    if (skyVertShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, skyVertShaderModule, nullptr);
        skyVertShaderModule = VK_NULL_HANDLE;
    }
    if (skyFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, skyFragShaderModule, nullptr);
        skyFragShaderModule = VK_NULL_HANDLE;
    }
    skyVertShaderModule = createShaderModule(vertCode);
    skyFragShaderModule = createShaderModule(fragCode);

    // --- Layout: push constants only. No descriptor sets at all. ---
    if (skyPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, skyPipelineLayout, nullptr);
        skyPipelineLayout = VK_NULL_HANDLE;
    }
    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pcRange.offset = 0;
    pcRange.size = sizeof(SkyPushConstants);
    // Set 0 is bound because sky.frag reads the celestial-body arrays from the shared UBO: a push
    // block is 128 bytes and each body needs three vec4s, so an array of them cannot fit there.
    // The camera basis stays in push constants (per-draw), the bodies in the UBO (per-frame).
    VkDescriptorSetLayout skySetLayout = vulkanDevice.getDescriptorSetLayout();
    VkPipelineLayoutCreateInfo layoutCI{};
    layoutCI.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutCI.setLayoutCount = 1;
    layoutCI.pSetLayouts = &skySetLayout;
    layoutCI.pushConstantRangeCount = 1;
    layoutCI.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(device, &layoutCI, nullptr, &skyPipelineLayout) != VK_SUCCESS) {
        LOG_ERROR("RenderPipeline", "Failed to create sky pipeline layout");
        return false;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = skyVertShaderModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = skyFragShaderModule;
    stages[1].pName = "main";

    // No vertex input: the three vertices come from gl_VertexIndex.
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1; vps.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    // CULL_NONE: the oversized triangle's winding is whatever gl_VertexIndex produces, and there is
    // no reason for a fullscreen pass to care.
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth OFF, both test and write. The sky is drawn first and everything else draws over it, so
    // it needs no depth of its own — and crucially this means the pass is INDEPENDENT of the scene's
    // reverse-Z convention, which is where depth state in this engine has gone wrong before.
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable  = VK_FALSE;
    ds.depthWriteEnable = VK_FALSE;
    ds.depthCompareOp   = VK_COMPARE_OP_ALWAYS;

    VkPipelineColorBlendAttachmentState blendAtt{};
    blendAtt.blendEnable = VK_FALSE;
    blendAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1; cb.pAttachments = &blendAtt;

    std::vector<VkDynamicState> dynStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = static_cast<uint32_t>(dynStates.size());
    dyn.pDynamicStates = dynStates.data();

    VkGraphicsPipelineCreateInfo gpi{};
    gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpi.stageCount = 2; gpi.pStages = stages;
    gpi.pVertexInputState   = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState      = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState   = &ms;
    gpi.pDepthStencilState  = &ds;
    gpi.pColorBlendState    = &cb;
    gpi.pDynamicState       = &dyn;
    gpi.layout     = skyPipelineLayout;
    gpi.renderPass = sceneRenderPass;
    gpi.subpass    = 0;

    if (skyPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, skyPipeline, nullptr);
        skyPipeline = VK_NULL_HANDLE;
    }
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpi, nullptr, &skyPipeline) != VK_SUCCESS) {
        LOG_ERROR("RenderPipeline", "Failed to create sky pipeline");
        return false;
    }
    LOG_INFO("RenderPipeline", "Sky pipeline created (atmospheric sky + sun + moon)");
    return true;
}

namespace {
// S3: an opaque voxfound pass (the 8 B PackedFace instance, depth test + write, no blend) for any frag / layout / pass.
VkPipeline buildVoxFoundOpaque(VkDevice device, VkShaderModule vert, VkShaderModule frag, VkPipelineLayout layout,
                               VkRenderPass rp, VkCullModeFlags cull) {
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vert;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = frag;
    stages[1].pName = "main";
    const auto vb = Vertex::getBindingDescription();
    const auto va = Vertex::getAttributeDescriptions();
    VkVertexInputBindingDescription fb{};
    fb.binding = 1;
    fb.stride = 8;
    fb.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::vector<VkVertexInputBindingDescription> binds = {vb, fb};
    std::vector<VkVertexInputAttributeDescription> attrs(va.begin(), va.end());
    for (uint32_t i = 0; i < 2; ++i) {
        VkVertexInputAttributeDescription a{};
        a.binding = 1;
        a.location = 1 + i;
        a.format = VK_FORMAT_R32_UINT;
        a.offset = 4 * i;
        attrs.push_back(a);
    }
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = uint32_t(binds.size());
    vi.pVertexBindingDescriptions = binds.data();
    vi.vertexAttributeDescriptionCount = uint32_t(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1;
    vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    rs.cullMode = cull;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp = Graphics::DepthConvention::sceneDepthCompareOp();
    VkPipelineColorBlendAttachmentState att{};
    att.blendEnable = VK_FALSE;
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                         VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1;
    cb.pAttachments = &att;
    std::vector<VkDynamicState> dynStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = uint32_t(dynStates.size());
    dyn.pDynamicStates = dynStates.data();
    VkGraphicsPipelineCreateInfo gpi{};
    gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpi.stageCount = 2;
    gpi.pStages = stages;
    gpi.pVertexInputState = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState = &ms;
    gpi.pDepthStencilState = &ds;
    gpi.pColorBlendState = &cb;
    gpi.pDynamicState = &dyn;
    gpi.layout = layout;
    gpi.renderPass = rp;
    gpi.subpass = 0;
    VkPipeline out = VK_NULL_HANDLE;
    if (vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpi, nullptr, &out) != VK_SUCCESS) return VK_NULL_HANDLE;
    return out;
}
}  // namespace

bool RenderPipeline::ensureVoxFoundMirrorPipelines() {
    if (voxFoundReflectionPipeline != VK_NULL_HANDLE && voxFoundMirrorPipeline != VK_NULL_HANDLE) return true;
    if (m_mirrorRenderPass == VK_NULL_HANDLE || mirrorReflectionDescSetLayout == VK_NULL_HANDLE) return false;
    if (!ensureVoxFoundPipeline("shaders/voxfound_face.vert.spv")) return false;   // layout, set 1, the vert module
    VkDevice device = vulkanDevice.getDevice();
    if (voxFoundMirrorFragModule == VK_NULL_HANDLE) {
        auto code = Utils::readFile("shaders/mirror_voxel_vf.frag.spv");
        if (code.empty()) {
            LOG_WARN("RenderPipeline", "voxfound mirror: cannot read shaders/mirror_voxel_vf.frag.spv");
            return false;
        }
        voxFoundMirrorFragModule = createShaderModule(code);
    }
    if (voxFoundMirrorLayout == VK_NULL_HANDLE) {
        const VkDescriptorSetLayout sets[3] = {vulkanDevice.getDescriptorSetLayout(), voxFoundSetLayout,
                                               mirrorReflectionDescSetLayout};
        const VkPushConstantRange pcr = VulkanDevice::getPushConstantRange();
        VkPipelineLayoutCreateInfo pli{};
        pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        pli.setLayoutCount = 3;
        pli.pSetLayouts = sets;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &pcr;
        if (vkCreatePipelineLayout(device, &pli, nullptr, &voxFoundMirrorLayout) != VK_SUCCESS) {
            LOG_ERROR("RenderPipeline", "voxfound mirror: pipeline layout creation failed");
            return false;
        }
    }
    if (voxFoundReflectionPipeline == VK_NULL_HANDLE)
        voxFoundReflectionPipeline = buildVoxFoundOpaque(device, voxFoundVertModule, fragShaderModule, voxFoundLayout,
                                                         m_mirrorRenderPass, VK_CULL_MODE_NONE);   // the 6-index quad has ONE winding and the reflected view (det -1) flips it: culling either side drops faces in one quad mode (S3)
    if (voxFoundMirrorPipeline == VK_NULL_HANDLE)
        voxFoundMirrorPipeline = buildVoxFoundOpaque(device, voxFoundVertModule, voxFoundMirrorFragModule,
                                                     voxFoundMirrorLayout, m_mirrorRenderPass, VK_CULL_MODE_FRONT_BIT);
    if (voxFoundReflectionPipeline == VK_NULL_HANDLE || voxFoundMirrorPipeline == VK_NULL_HANDLE) {
        LOG_ERROR("RenderPipeline", "voxfound mirror: pipeline creation failed");
        return false;
    }
    LOG_INFO("RenderPipeline", "voxfound reflection + mirror pipelines created");
    return true;
}

bool RenderPipeline::createMirrorPipeline(VkRenderPass sceneRenderPass) {
    m_mirrorRenderPass = sceneRenderPass;   // S3: the voxfound mirror pipelines follow the pass
    for (VkPipeline* pp : {&voxFoundReflectionPipeline, &voxFoundMirrorPipeline})
        if (*pp != VK_NULL_HANDLE) {
            vkDestroyPipeline(vulkanDevice.getDevice(), *pp, nullptr);
            *pp = VK_NULL_HANDLE;
        }
    VkDevice device = vulkanDevice.getDevice();

    // Load mirror_voxel.frag
    auto fragCode = Utils::readFile("shaders/mirror_voxel.frag.spv");
    if (fragCode.empty()) {
        LOG_ERROR("RenderPipeline", "Failed to load mirror_voxel.frag.spv");
        return false;
    }
    if (mirrorFragShaderModule != VK_NULL_HANDLE) {
        vkDestroyShaderModule(device, mirrorFragShaderModule, nullptr);
        mirrorFragShaderModule = VK_NULL_HANDLE;
    }
    mirrorFragShaderModule = createShaderModule(fragCode);

    // --- Descriptor set layout for set 1: just the reflection sampler ---
    if (mirrorReflectionDescSetLayout == VK_NULL_HANDLE) {
        VkDescriptorSetLayoutBinding reflBinding{};
        reflBinding.binding = 0;
        reflBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        reflBinding.descriptorCount = 1;
        reflBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

        VkDescriptorSetLayoutCreateInfo layoutInfo{};
        layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
        layoutInfo.bindingCount = 1;
        layoutInfo.pBindings = &reflBinding;
        if (vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &mirrorReflectionDescSetLayout) != VK_SUCCESS) {
            LOG_ERROR("RenderPipeline", "Failed to create mirror reflection descriptor set layout");
            return false;
        }
    }

    // --- Descriptor pool + set for reflection texture ---
    if (mirrorDescriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(device, mirrorDescriptorPool, nullptr);
        mirrorDescriptorPool = VK_NULL_HANDLE;
        mirrorReflectionDescriptorSet = VK_NULL_HANDLE;
    }
    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 1;
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    poolInfo.maxSets = 1;
    vkCreateDescriptorPool(device, &poolInfo, nullptr, &mirrorDescriptorPool);

    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = mirrorDescriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &mirrorReflectionDescSetLayout;
    vkAllocateDescriptorSets(device, &allocInfo, &mirrorReflectionDescriptorSet);

    // --- Pipeline layout: set 0 (main) + set 1 (reflection) ---
    if (mirrorPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(device, mirrorPipelineLayout, nullptr);
        mirrorPipelineLayout = VK_NULL_HANDLE;
    }
    VkDescriptorSetLayout setLayouts[] = { vulkanDevice.getDescriptorSetLayout(), mirrorReflectionDescSetLayout };
    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pcRange.offset = 0;
    pcRange.size = 32; // same as main pipeline (vec3 rel + uint debug + vec3 abs)
    VkPipelineLayoutCreateInfo layoutCI{};
    layoutCI.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutCI.setLayoutCount = 2;
    layoutCI.pSetLayouts = setLayouts;
    layoutCI.pushConstantRangeCount = 1;
    layoutCI.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(device, &layoutCI, nullptr, &mirrorPipelineLayout) != VK_SUCCESS) {
        LOG_ERROR("RenderPipeline", "Failed to create mirror pipeline layout");
        return false;
    }

    // --- Shader stages ---
    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertShaderModule; // static_voxel.vert
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = mirrorFragShaderModule;
    stages[1].pName = "main";

    // --- Vertex input (same as opaque pipeline) ---
    auto vertexBindingDescription = Vertex::getBindingDescription();
    auto vertexAttributeDescriptions = Vertex::getAttributeDescriptions();
    auto instanceBindingDescription = InstanceData::getBindingDescription();
    auto instanceAttributeDescriptions = InstanceData::getAttributeDescriptions();
    std::vector<VkVertexInputBindingDescription> bindingDescs = { vertexBindingDescription, instanceBindingDescription };
    std::vector<VkVertexInputAttributeDescription> attrDescs;
    attrDescs.insert(attrDescs.end(), vertexAttributeDescriptions.begin(), vertexAttributeDescriptions.end());
    attrDescs.insert(attrDescs.end(), instanceAttributeDescriptions.begin(), instanceAttributeDescriptions.end());
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = static_cast<uint32_t>(bindingDescs.size());
    vi.pVertexBindingDescriptions = bindingDescs.data();
    vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrDescs.size());
    vi.pVertexAttributeDescriptions = attrDescs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1; vps.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.lineWidth = 1.0f;
    rs.cullMode = VK_CULL_MODE_FRONT_BIT; // Match main voxel pipeline (FRONT_BIT) — mirror faces
                                          // are drawn from the main camera with the same winding as
                                          // all other static voxels. BACK_BIT here showed the mirror's
                                          // back side / culled it from the viewing side.
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth: test and write (mirrors are opaque surfaces)
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable  = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp   = Graphics::DepthConvention::sceneDepthCompareOp();

    // Opaque blend: no blending, replace with mirror color
    VkPipelineColorBlendAttachmentState blendAtt{};
    blendAtt.blendEnable = VK_FALSE;
    blendAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1; cb.pAttachments = &blendAtt;

    std::vector<VkDynamicState> dynStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = static_cast<uint32_t>(dynStates.size());
    dyn.pDynamicStates = dynStates.data();

    VkGraphicsPipelineCreateInfo gpi{};
    gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpi.stageCount = 2; gpi.pStages = stages;
    gpi.pVertexInputState   = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState      = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState   = &ms;
    gpi.pDepthStencilState  = &ds;
    gpi.pColorBlendState    = &cb;
    gpi.pDynamicState       = &dyn;
    gpi.layout     = mirrorPipelineLayout;
    gpi.renderPass = sceneRenderPass;
    gpi.subpass    = 0;

    if (mirrorPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(device, mirrorPipeline, nullptr);
        mirrorPipeline = VK_NULL_HANDLE;
    }
    VkResult res = vkCreateGraphicsPipelines(device, VK_NULL_HANDLE, 1, &gpi, nullptr, &mirrorPipeline);
    if (res != VK_SUCCESS) {
        LOG_ERROR("RenderPipeline", "Failed to create mirror pipeline (VkResult={})", static_cast<int>(res));
        return false;
    }
    LOG_INFO("RenderPipeline", "Mirror pipeline created");
    return true;
}

bool RenderPipeline::createReflectionScenePipeline(VkRenderPass sceneRenderPass) {
    // Identical to the main opaque pipeline but uses BACK_BIT culling so that geometry
    // rendered from a reflected camera (which flips winding order) is visible instead of culled.
    if (pipelineLayout == VK_NULL_HANDLE || vertShaderModule == VK_NULL_HANDLE || fragShaderModule == VK_NULL_HANDLE) {
        LOG_ERROR("RenderPipeline", "createReflectionScenePipeline: must call createGraphicsPipeline first");
        return false;
    }

    auto vertexBindingDescription    = Vertex::getBindingDescription();
    auto vertexAttributeDescriptions = Vertex::getAttributeDescriptions();
    auto instanceBindingDescription  = InstanceData::getBindingDescription();
    auto instanceAttributeDescriptions = InstanceData::getAttributeDescriptions();
    std::vector<VkVertexInputBindingDescription> bindingDescs = { vertexBindingDescription, instanceBindingDescription };
    std::vector<VkVertexInputAttributeDescription> attrDescs;
    attrDescs.insert(attrDescs.end(), vertexAttributeDescriptions.begin(), vertexAttributeDescriptions.end());
    attrDescs.insert(attrDescs.end(), instanceAttributeDescriptions.begin(), instanceAttributeDescriptions.end());

    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount   = static_cast<uint32_t>(bindingDescs.size());
    vi.pVertexBindingDescriptions      = bindingDescs.data();
    vi.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrDescs.size());
    vi.pVertexAttributeDescriptions    = attrDescs.data();

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vps{};
    vps.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1; vps.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth   = 1.0f;
    rs.cullMode    = VK_CULL_MODE_BACK_BIT;              // Opposite of the main voxel pipeline's FRONT_BIT:
                                                        // the reflected view (mainView * reflMat) has det=-1 and flips
                                                        // triangle winding, so the covering sub-triangle group survives
                                                        // under BACK_BIT. (If the reflected view is ever rebuilt with
                                                        // glm::lookAt — det=+1, no flip — revert this to FRONT_BIT.)
    rs.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable  = VK_TRUE;
    ds.depthWriteEnable = VK_TRUE;
    ds.depthCompareOp   = Graphics::DepthConvention::sceneDepthCompareOp();

    VkPipelineColorBlendAttachmentState blendAtt{};
    blendAtt.blendEnable    = VK_FALSE;
    blendAtt.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                              VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = 1; cb.pAttachments = &blendAtt;

    std::vector<VkDynamicState> dynStates = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = static_cast<uint32_t>(dynStates.size());
    dyn.pDynamicStates    = dynStates.data();

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertShaderModule;
    stages[0].pName  = "main";
    stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragShaderModule;
    stages[1].pName  = "main";

    VkGraphicsPipelineCreateInfo gpi{};
    gpi.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpi.stageCount          = 2; gpi.pStages = stages;
    gpi.pVertexInputState   = &vi;
    gpi.pInputAssemblyState = &ia;
    gpi.pViewportState      = &vps;
    gpi.pRasterizationState = &rs;
    gpi.pMultisampleState   = &ms;
    gpi.pDepthStencilState  = &ds;
    gpi.pColorBlendState    = &cb;
    gpi.pDynamicState       = &dyn;
    gpi.layout              = pipelineLayout;
    gpi.renderPass          = sceneRenderPass;
    gpi.subpass             = 0;

    if (reflectionScenePipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vulkanDevice.getDevice(), reflectionScenePipeline, nullptr);
        reflectionScenePipeline = VK_NULL_HANDLE;
    }
    VkResult res = vkCreateGraphicsPipelines(vulkanDevice.getDevice(), VK_NULL_HANDLE, 1, &gpi, nullptr, &reflectionScenePipeline);
    if (res != VK_SUCCESS) {
        LOG_ERROR("RenderPipeline", "Failed to create reflection scene pipeline (VkResult={})", static_cast<int>(res));
        return false;
    }
    LOG_INFO("RenderPipeline", "Reflection scene pipeline created");
    return true;
}

void RenderPipeline::updateMirrorReflectionDescriptor(VkImageView reflectionView, VkSampler reflectionSampler) {
    if (mirrorReflectionDescriptorSet == VK_NULL_HANDLE) return;
    if (reflectionView == VK_NULL_HANDLE || reflectionSampler == VK_NULL_HANDLE) {
        LOG_WARN("RenderPipeline", "updateMirrorReflectionDescriptor called with null handles — skipping");
        return;
    }
    VkDescriptorImageInfo imgInfo{};
    imgInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imgInfo.imageView = reflectionView;
    imgInfo.sampler = reflectionSampler;
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = mirrorReflectionDescriptorSet;
    write.dstBinding = 0;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.descriptorCount = 1;
    write.pImageInfo = &imgInfo;
    vkUpdateDescriptorSets(vulkanDevice.getDevice(), 1, &write, 0, nullptr);
}

} // namespace Vulkan
} // namespace Phyxel
