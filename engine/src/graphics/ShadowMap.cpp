#include "graphics/ShadowMap.h"

#include <cstring>
#include "utils/FileUtils.h"
#include "core/AssetManager.h"
#include "core/KinematicVoxelManager.h"
#include "core/Types.h"
#include "utils/Logger.h"
#include <stdexcept>
#include <array>
#include <vector>
#include <glm/gtc/matrix_transform.hpp>

namespace Phyxel {
namespace Graphics {

// Helper to create shader module
static VkShaderModule createShaderModule(VkDevice device, const std::vector<char>& code) {
    VkShaderModuleCreateInfo createInfo{};
    createInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    createInfo.codeSize = code.size();
    createInfo.pCode = reinterpret_cast<const uint32_t*>(code.data());

    VkShaderModule shaderModule;
    if (vkCreateShaderModule(device, &createInfo, nullptr, &shaderModule) != VK_SUCCESS) {
        return VK_NULL_HANDLE;
    }
    return shaderModule;
}

ShadowMap::ShadowMap(Vulkan::VulkanDevice* device, uint32_t width, uint32_t height)
    : device(device), width(width), height(height) {
}

ShadowMap::~ShadowMap() {
    cleanup();
}

bool ShadowMap::initialize() {
    if (!createDepthResources()) return false;
    if (!createRenderPass()) return false;
    if (!createFramebuffer()) return false;
    if (!createSampler()) return false;
    if (!createChunkDataResources()) return false;   // C2.1: needed by createPipeline's layout
    if (!createPipeline()) return false;
    if (!createCharacterShadowPipeline()) return false;
    if (!createKinematicShadowPipeline()) return false;
    if (!createDynamicShadowPipeline()) return false;
    return true;
}

void ShadowMap::cleanup() {
    VkDevice vkDevice = device->getDevice();

    // C2.1 per-draw chunk data + indirect commands
    for (uint32_t f = 0; f < kFrames; ++f) {
        if (chunkDataMapped[f]) { vkUnmapMemory(vkDevice, chunkDataMemory[f]); chunkDataMapped[f] = nullptr; }
        if (chunkDataBuffer[f] != VK_NULL_HANDLE) { vkDestroyBuffer(vkDevice, chunkDataBuffer[f], nullptr); chunkDataBuffer[f] = VK_NULL_HANDLE; }
        if (chunkDataMemory[f] != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, chunkDataMemory[f], nullptr); chunkDataMemory[f] = VK_NULL_HANDLE; }
        if (indirectMapped[f]) { vkUnmapMemory(vkDevice, indirectMemory[f]); indirectMapped[f] = nullptr; }
        if (indirectBuffer[f] != VK_NULL_HANDLE) { vkDestroyBuffer(vkDevice, indirectBuffer[f], nullptr); indirectBuffer[f] = VK_NULL_HANDLE; }
        if (indirectMemory[f] != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, indirectMemory[f], nullptr); indirectMemory[f] = VK_NULL_HANDLE; }
    }
    if (chunkDataPool != VK_NULL_HANDLE) { vkDestroyDescriptorPool(vkDevice, chunkDataPool, nullptr); chunkDataPool = VK_NULL_HANDLE; for (uint32_t f = 0; f < kFrames; ++f) chunkDataSet[f] = VK_NULL_HANDLE; }
    if (voxFoundOriginPool != VK_NULL_HANDLE) { vkDestroyDescriptorPool(vkDevice, voxFoundOriginPool, nullptr); voxFoundOriginPool = VK_NULL_HANDLE; }
    if (voxFoundBodyPool != VK_NULL_HANDLE) { vkDestroyDescriptorPool(vkDevice, voxFoundBodyPool, nullptr); voxFoundBodyPool = VK_NULL_HANDLE; }
    voxFoundBodySetHandle = VK_NULL_HANDLE;
    voxFoundBodyBound = VK_NULL_HANDLE;
    voxFoundBodyGeneration = UINT64_MAX;
    voxFoundOriginSetHandle = VK_NULL_HANDLE;
    voxFoundOriginBound = VK_NULL_HANDLE;
    if (chunkDataLayout != VK_NULL_HANDLE) { vkDestroyDescriptorSetLayout(vkDevice, chunkDataLayout, nullptr); chunkDataLayout = VK_NULL_HANDLE; }

    if (pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, pipeline, nullptr);
        pipeline = VK_NULL_HANDLE;
    }
    if (voxFoundPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, voxFoundPipeline, nullptr);
        voxFoundPipeline = VK_NULL_HANDLE;
    }
    voxFoundFailed = false;
    if (voxFoundBodyPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(vkDevice, voxFoundBodyPipeline, nullptr); voxFoundBodyPipeline = VK_NULL_HANDLE; }
    voxFoundBodyFailed = false;
    if (voxFoundLodPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(vkDevice, voxFoundLodPipeline, nullptr); voxFoundLodPipeline = VK_NULL_HANDLE; }
    if (voxFoundLodLayout != VK_NULL_HANDLE) { vkDestroyPipelineLayout(vkDevice, voxFoundLodLayout, nullptr); voxFoundLodLayout = VK_NULL_HANDLE; }
    voxFoundLodFailed = false;
    if (pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, pipelineLayout, nullptr);
        pipelineLayout = VK_NULL_HANDLE;
    }
    if (characterPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, characterPipeline, nullptr);
        characterPipeline = VK_NULL_HANDLE;
    }
    if (characterPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, characterPipelineLayout, nullptr);
        characterPipelineLayout = VK_NULL_HANDLE;
    }
    if (kinematicPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, kinematicPipeline, nullptr);
        kinematicPipeline = VK_NULL_HANDLE;
    }
    if (kinematicPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, kinematicPipelineLayout, nullptr);
        kinematicPipelineLayout = VK_NULL_HANDLE;
    }
    if (dynamicPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, dynamicPipeline, nullptr);
        dynamicPipeline = VK_NULL_HANDLE;
    }
    if (dynamicPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, dynamicPipelineLayout, nullptr);
        dynamicPipelineLayout = VK_NULL_HANDLE;
    }
    if (framebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(vkDevice, framebuffer, nullptr);
        framebuffer = VK_NULL_HANDLE;
    }
    if (renderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vkDevice, renderPass, nullptr);
        renderPass = VK_NULL_HANDLE;
    }
    if (sampler != VK_NULL_HANDLE) {
        vkDestroySampler(vkDevice, sampler, nullptr);
        sampler = VK_NULL_HANDLE;
    }
    if (depthImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(vkDevice, depthImageView, nullptr);
        depthImageView = VK_NULL_HANDLE;
    }
    if (depthImage != VK_NULL_HANDLE) {
        vkDestroyImage(vkDevice, depthImage, nullptr);
        depthImage = VK_NULL_HANDLE;
    }
    if (depthImageMemory != VK_NULL_HANDLE) {
        vkFreeMemory(vkDevice, depthImageMemory, nullptr);
        depthImageMemory = VK_NULL_HANDLE;
    }
}

bool ShadowMap::createDepthResources() {
    VkFormat depthFormat = device->findDepthFormat();

    device->createImage(width, height, depthFormat, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, depthImage, depthImageMemory);

    depthImageView = device->createImageView(depthImage, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);

    return true;
}

bool ShadowMap::createRenderPass() {
    VkFormat depthFormat = device->findDepthFormat();

    VkAttachmentDescription attachmentDescription{};
    attachmentDescription.format = depthFormat;
    attachmentDescription.samples = VK_SAMPLE_COUNT_1_BIT;
    attachmentDescription.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachmentDescription.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachmentDescription.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachmentDescription.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachmentDescription.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    attachmentDescription.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference depthReference{};
    depthReference.attachment = 0;
    depthReference.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 0;
    subpass.pDepthStencilAttachment = &depthReference;

    // Dependencies
    std::array<VkSubpassDependency, 2> dependencies;

    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependencies[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &attachmentDescription;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
    renderPassInfo.pDependencies = dependencies.data();

    if (vkCreateRenderPass(device->getDevice(), &renderPassInfo, nullptr, &renderPass) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool ShadowMap::createFramebuffer() {
    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = renderPass;
    framebufferInfo.attachmentCount = 1;
    framebufferInfo.pAttachments = &depthImageView;
    framebufferInfo.width = width;
    framebufferInfo.height = height;
    framebufferInfo.layers = 1;

    if (vkCreateFramebuffer(device->getDevice(), &framebufferInfo, nullptr, &framebuffer) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool ShadowMap::createSampler() {
    VkSamplerCreateInfo samplerInfo{};
    samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
    samplerInfo.mipLodBias = 0.0f;
    samplerInfo.maxAnisotropy = 1.0f;
    samplerInfo.minLod = 0.0f;
    samplerInfo.maxLod = 1.0f;
    samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;

    if (vkCreateSampler(device->getDevice(), &samplerInfo, nullptr, &sampler) != VK_SUCCESS) {
        return false;
    }
    return true;
}

// C2.1 (docs/ContinuousLodPlan.md): the per-draw chunk-origin SSBO + the indirect command
// buffer. Both are host-visible and persistently mapped -- they are rewritten every frame from
// the CPU-side visible set, which is the "phase 1" shape; a later increment moves the culling
// itself to compute and writes these from a shader instead.
bool ShadowMap::createChunkDataResources() {
    VkDevice vkDevice = device->getDevice();

    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;
    if (vkCreateDescriptorSetLayout(vkDevice, &layoutInfo, nullptr, &chunkDataLayout) != VK_SUCCESS) {
        LOG_ERROR("ShadowMap", "C2.1: failed to create chunk-data descriptor set layout");
        return false;
    }

    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    poolSize.descriptorCount = kFrames;
    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    poolInfo.maxSets = kFrames;
    if (vkCreateDescriptorPool(vkDevice, &poolInfo, nullptr, &chunkDataPool) != VK_SUCCESS) {
        LOG_ERROR("ShadowMap", "C2.1: failed to create chunk-data descriptor pool");
        return false;
    }

    const VkDeviceSize dataBytes = sizeof(glm::vec4) * kMaxChunkDataEntries;
    const VkDeviceSize indirectBytes = sizeof(VkDrawIndexedIndirectCommand) * kMaxIndirectCommands;
    for (uint32_t f = 0; f < kFrames; ++f) {
        device->createBuffer(dataBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                             chunkDataBuffer[f], chunkDataMemory[f]);
        vkMapMemory(vkDevice, chunkDataMemory[f], 0, dataBytes, 0, &chunkDataMapped[f]);
        device->createBuffer(indirectBytes, VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                             indirectBuffer[f], indirectMemory[f]);
        vkMapMemory(vkDevice, indirectMemory[f], 0, indirectBytes, 0, &indirectMapped[f]);

        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool = chunkDataPool;
        allocInfo.descriptorSetCount = 1;
        allocInfo.pSetLayouts = &chunkDataLayout;
        if (vkAllocateDescriptorSets(vkDevice, &allocInfo, &chunkDataSet[f]) != VK_SUCCESS) {
            LOG_ERROR("ShadowMap", "C2.1: failed to allocate chunk-data descriptor set");
            return false;
        }
        VkDescriptorBufferInfo bufInfo{};
        bufInfo.buffer = chunkDataBuffer[f];
        bufInfo.offset = 0;
        bufInfo.range = dataBytes;
        VkWriteDescriptorSet write{};
        write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet = chunkDataSet[f];
        write.dstBinding = 0;
        write.descriptorCount = 1;
        write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        write.pBufferInfo = &bufInfo;
        vkUpdateDescriptorSets(vkDevice, 1, &write, 0, nullptr);
    }

    LOG_INFO("ShadowMap", "C2.1 chunk-data SSBO ready (" +
             std::to_string(kMaxChunkDataEntries) + " entries) + indirect buffer (" +
             std::to_string(kMaxIndirectCommands) + " commands)");
    return true;
}

void ShadowMap::uploadChunkOrigins(uint32_t frame, const glm::vec4* origins, uint32_t count) {
    void* dst = chunkDataMapped[frame % kFrames];
    if (!dst || count == 0) return;
    if (count > kMaxChunkDataEntries) count = kMaxChunkDataEntries;
    std::memcpy(dst, origins, sizeof(glm::vec4) * count);
}

bool ShadowMap::createPipeline() {
    // Load shaders
    auto vertShaderCode = Utils::readFile(Core::AssetManager::instance().resolveShader("shadow.vert.spv"));
    auto fragShaderCode = Utils::readFile(Core::AssetManager::instance().resolveShader("shadow.frag.spv"));

    if (vertShaderCode.empty() || fragShaderCode.empty()) {
        LOG_ERROR("ShadowMap", "Failed to load shadow shaders!");
        return false;
    }

    VkShaderModule vertShaderModule = createShaderModule(device->getDevice(), vertShaderCode);
    VkShaderModule fragShaderModule = createShaderModule(device->getDevice(), fragShaderCode);

    if (vertShaderModule == VK_NULL_HANDLE || fragShaderModule == VK_NULL_HANDLE) {
        LOG_ERROR("ShadowMap", "Failed to create shadow shader modules!");
        return false;
    }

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

    VkPipelineShaderStageCreateInfo shaderStages[] = { vertShaderStageInfo, fragShaderStageInfo };

    // Vertex Input
    auto bindingDescription = Vulkan::Vertex::getBindingDescription();
    auto attributeDescriptions = Vulkan::Vertex::getAttributeDescriptions();
    auto instanceBindingDescription = Vulkan::InstanceData::getBindingDescription();
    auto instanceAttributeDescriptions = Vulkan::InstanceData::getAttributeDescriptions();

    std::vector<VkVertexInputBindingDescription> bindings = { bindingDescription, instanceBindingDescription };
    std::vector<VkVertexInputAttributeDescription> attributes = attributeDescriptions;
    attributes.insert(attributes.end(), instanceAttributeDescriptions.begin(), instanceAttributeDescriptions.end());

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
    vertexInputInfo.pVertexBindingDescriptions = bindings.data();
    vertexInputInfo.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
    vertexInputInfo.pVertexAttributeDescriptions = attributes.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    // Viewport & Scissor
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = (float)width;
    viewport.height = (float)height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

    VkRect2D scissor{};
    scissor.offset = { 0, 0 };
    scissor.extent = { width, height };

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.pViewports = &viewport;
    viewportState.scissorCount = 1;
    viewportState.pScissors = &scissor;

    // Rasterizer
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 1.25f;
    rasterizer.depthBiasSlopeFactor = 1.75f;
    rasterizer.depthBiasClamp = 0.0f;

    // Multisampling
    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // Depth Stencil
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    // Color Blending (None for shadow map)
    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.attachmentCount = 0; // No color attachment

    // Push Constants
    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushConstantRange.offset = 0;
    // C2.1: + a uint flag selecting the origin source. 0 = push-constant origin (legacy,
    // byte-identical); 1 = read origins[gl_DrawIDARB] from the SSBO (multidraw path).
    // 84 B (light matrix, chunk offset, ssbo flag, draw base) + S5's 12 B pad + 32 B clear bits (voxfound_face_shadow.vert)
    pushConstantRange.size = 128;

    // Pipeline Layout
    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;              // C2.1 per-draw chunk data (set 0)
    pipelineLayoutInfo.pSetLayouts = &chunkDataLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

    if (vkCreatePipelineLayout(device->getDevice(), &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) {
        return false;
    }

    // Pipeline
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
    pipelineInfo.layout = pipelineLayout;
    pipelineInfo.renderPass = renderPass;
    pipelineInfo.subpass = 0;

    if (vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS) {
        return false;
    }

    vkDestroyShaderModule(device->getDevice(), vertShaderModule, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragShaderModule, nullptr);

    return true;
}

// docs/VoxelFoundationPlan.md F2.4 — the 1/8 m face preview's caster pipeline. Mirrors createPipeline() state
// exactly (BACK cull, the same depth bias, static viewport, LESS) and reuses its layout; only the vertex shader and
// the instance layout (binding 1: PackedFace, 8 B = two uints at locations 1-2) differ.
VkPipeline ShadowMap::ensureVoxFoundPipeline() {
    if (voxFoundPipeline != VK_NULL_HANDLE || voxFoundFailed) return voxFoundPipeline;
    if (pipelineLayout == VK_NULL_HANDLE || renderPass == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    voxFoundPipeline = buildVoxFoundPipeline("voxfound_face_shadow.vert.spv", "shadow.frag.spv", pipelineLayout);
    voxFoundFailed = voxFoundPipeline == VK_NULL_HANDLE;
    return voxFoundPipeline;
}

VkPipeline ShadowMap::ensureVoxFoundLodPipeline() {
    if (voxFoundLodPipeline != VK_NULL_HANDLE || voxFoundLodFailed) return voxFoundLodPipeline;
    if (chunkDataLayout == VK_NULL_HANDLE || renderPass == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    if (voxFoundLodLayout == VK_NULL_HANDLE) {
        VkPushConstantRange pc{};
        pc.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
        pc.offset = 0;
        pc.size = sizeof(VoxFoundLodShadowPC);
        VkPipelineLayoutCreateInfo li{};
        li.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
        li.setLayoutCount = 1;
        li.pSetLayouts = &chunkDataLayout;
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &pc;
        if (vkCreatePipelineLayout(device->getDevice(), &li, nullptr, &voxFoundLodLayout) != VK_SUCCESS) {
            LOG_ERROR("ShadowMap", "voxfound LOD caster pipeline: layout creation failed");
            voxFoundLodLayout = VK_NULL_HANDLE;
            voxFoundLodFailed = true;
            return VK_NULL_HANDLE;
        }
    }
    voxFoundLodPipeline = buildVoxFoundPipeline("voxfound_face_shadow_lod.vert.spv", "voxfound_face_shadow_lod.frag.spv",
                                                voxFoundLodLayout);
    voxFoundLodFailed = voxFoundLodPipeline == VK_NULL_HANDLE;
    return voxFoundLodPipeline;
}

// F5.3: loose bodies cast like the preview's faces; the instance is BodyFace (PackedFace + body index, 12 B).
VkPipeline ShadowMap::ensureVoxFoundBodyPipeline() {
    if (voxFoundBodyPipeline != VK_NULL_HANDLE || voxFoundBodyFailed) return voxFoundBodyPipeline;
    if (pipelineLayout == VK_NULL_HANDLE || renderPass == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    voxFoundBodyPipeline = buildVoxFoundPipeline("voxfound_body_shadow.vert.spv", "shadow.frag.spv", pipelineLayout, 12, 3);
    voxFoundBodyFailed = voxFoundBodyPipeline == VK_NULL_HANDLE;
    return voxFoundBodyPipeline;
}

VkDescriptorSet ShadowMap::voxFoundBodySet(VkBuffer buffer, VkDeviceSize bytes, uint64_t generation) {
    if (buffer == VK_NULL_HANDLE || chunkDataLayout == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    VkDevice vkDevice = device->getDevice();
    if (voxFoundBodyPool == VK_NULL_HANDLE) {
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
        VkDescriptorPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = 1;
        pi.poolSizeCount = 1;
        pi.pPoolSizes = &size;
        if (vkCreateDescriptorPool(vkDevice, &pi, nullptr, &voxFoundBodyPool) != VK_SUCCESS) {
            voxFoundBodyPool = VK_NULL_HANDLE;
            return VK_NULL_HANDLE;
        }
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = voxFoundBodyPool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &chunkDataLayout;
        if (vkAllocateDescriptorSets(vkDevice, &ai, &voxFoundBodySetHandle) != VK_SUCCESS) {
            voxFoundBodySetHandle = VK_NULL_HANDLE;
            return VK_NULL_HANDLE;
        }
    }
    if (voxFoundBodyBound != buffer || voxFoundBodyGeneration != generation) {
        if (voxFoundBodyBound != VK_NULL_HANDLE) vkDeviceWaitIdle(vkDevice);   // in-flight frames may use the set
        VkDescriptorBufferInfo bi{buffer, 0, bytes};
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = voxFoundBodySetHandle;
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(vkDevice, 1, &w, 0, nullptr);
        voxFoundBodyBound = buffer;
        voxFoundBodyGeneration = generation;
    }
    return voxFoundBodySetHandle;
}

VkPipeline ShadowMap::buildVoxFoundPipeline(const char* vertSpv, const char* fragSpv, VkPipelineLayout layout,
                                            uint32_t instanceStride, uint32_t instanceWords) {
    auto fail = [&](const char* why) {
        LOG_ERROR("ShadowMap", "voxfound caster pipeline ({}): {}", vertSpv, why);
        return VK_NULL_HANDLE;
    };
    auto vertCode = Utils::readFile(Core::AssetManager::instance().resolveShader(vertSpv));
    auto fragCode = Utils::readFile(Core::AssetManager::instance().resolveShader(fragSpv));
    if (vertCode.empty() || fragCode.empty()) return fail("shader files missing (run build_shaders.bat)");
    VkShaderModule vertMod = createShaderModule(device->getDevice(), vertCode);
    VkShaderModule fragMod = createShaderModule(device->getDevice(), fragCode);
    if (vertMod == VK_NULL_HANDLE || fragMod == VK_NULL_HANDLE) return fail("shader module creation failed");

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertMod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragMod;
    stages[1].pName = "main";

    // Binding 0 = the shared corner-ID vertex buffer (as the chunk pipeline); binding 1 = PackedFace (8 B).
    std::vector<VkVertexInputBindingDescription> bindings = {Vulkan::Vertex::getBindingDescription()};
    std::vector<VkVertexInputAttributeDescription> attrs = Vulkan::Vertex::getAttributeDescriptions();
    VkVertexInputBindingDescription inst{};
    inst.binding = 1;
    inst.stride = instanceStride;
    inst.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    bindings.push_back(inst);
    for (uint32_t i = 0; i < instanceWords; ++i) {
        VkVertexInputAttributeDescription a{};
        a.binding = 1;
        a.location = 1 + i;
        a.format = VK_FORMAT_R32_UINT;
        a.offset = 4 * i;
        attrs.push_back(a);
    }
    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInputInfo.vertexBindingDescriptionCount = uint32_t(bindings.size());
    vertexInputInfo.pVertexBindingDescriptions = bindings.data();
    vertexInputInfo.vertexAttributeDescriptionCount = uint32_t(attrs.size());
    vertexInputInfo.pVertexAttributeDescriptions = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkViewport viewport{0.0f, 0.0f, float(width), float(height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, {width, height}};
    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.pViewports = &viewport;
    viewportState.scissorCount = 1;
    viewportState.pScissors = &scissor;

    VkPipelineRasterizationStateCreateInfo rasterizer{};
    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;     // with the 36-index draw (M5)
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 1.25f;
    rasterizer.depthBiasSlopeFactor = 1.75f;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;

    VkGraphicsPipelineCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    info.stageCount = 2;
    info.pStages = stages;
    info.pVertexInputState = &vertexInputInfo;
    info.pInputAssemblyState = &inputAssembly;
    info.pViewportState = &viewportState;
    info.pRasterizationState = &rasterizer;
    info.pMultisampleState = &multisampling;
    info.pDepthStencilState = &depthStencil;
    info.pColorBlendState = &colorBlending;
    info.layout = layout;
    info.renderPass = renderPass;
    VkPipeline out = VK_NULL_HANDLE;
    const VkResult r = vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &info, nullptr, &out);
    vkDestroyShaderModule(device->getDevice(), vertMod, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragMod, nullptr);
    if (r != VK_SUCCESS) return fail("vkCreateGraphicsPipelines failed");
    return out;
}

VkDescriptorSet ShadowMap::voxFoundOriginSet(VkBuffer buffer, VkDeviceSize bytes, uint64_t generation) {
    if (buffer == VK_NULL_HANDLE || chunkDataLayout == VK_NULL_HANDLE) return VK_NULL_HANDLE;
    VkDevice vkDevice = device->getDevice();
    if (voxFoundOriginPool == VK_NULL_HANDLE) {
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1};
        VkDescriptorPoolCreateInfo pi{};
        pi.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        pi.maxSets = 1;
        pi.poolSizeCount = 1;
        pi.pPoolSizes = &size;
        if (vkCreateDescriptorPool(vkDevice, &pi, nullptr, &voxFoundOriginPool) != VK_SUCCESS) {
            voxFoundOriginPool = VK_NULL_HANDLE;
            return VK_NULL_HANDLE;
        }
        VkDescriptorSetAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        ai.descriptorPool = voxFoundOriginPool;
        ai.descriptorSetCount = 1;
        ai.pSetLayouts = &chunkDataLayout;
        if (vkAllocateDescriptorSets(vkDevice, &ai, &voxFoundOriginSetHandle) != VK_SUCCESS) {
            voxFoundOriginSetHandle = VK_NULL_HANDLE;
            return VK_NULL_HANDLE;
        }
    }
    if (voxFoundOriginBound != buffer || voxFoundOriginGeneration != generation) {
        if (voxFoundOriginBound != VK_NULL_HANDLE) vkDeviceWaitIdle(vkDevice);   // in-flight frames may use the set
        VkDescriptorBufferInfo bi{buffer, 0, bytes};
        VkWriteDescriptorSet w{};
        w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        w.dstSet = voxFoundOriginSetHandle;
        w.dstBinding = 0;
        w.descriptorCount = 1;
        w.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        w.pBufferInfo = &bi;
        vkUpdateDescriptorSets(vkDevice, 1, &w, 0, nullptr);
        voxFoundOriginBound = buffer;
        voxFoundOriginGeneration = generation;
    }
    return voxFoundOriginSetHandle;
}

void ShadowMap::beginRenderPass(VkCommandBuffer commandBuffer) {
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = renderPass;
    renderPassInfo.framebuffer = framebuffer;
    renderPassInfo.renderArea.offset = { 0, 0 };
    renderPassInfo.renderArea.extent = { width, height };

    VkClearValue clearValue = { 1.0f, 0 };
    renderPassInfo.clearValueCount = 1;
    renderPassInfo.pClearValues = &clearValue;

    vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
}

void ShadowMap::endRenderPass(VkCommandBuffer commandBuffer) {
    vkCmdEndRenderPass(commandBuffer);
}

// ---------------------------------------------------------------------------
// Helper: build the shared depth-only pipeline state (no vertex input yet)
// ---------------------------------------------------------------------------
static bool buildDepthOnlyPipelineState(
    uint32_t width, uint32_t height,
    VkPipelineInputAssemblyStateCreateInfo& inputAssembly,
    VkViewport& viewport,
    VkRect2D& scissor,
    VkPipelineViewportStateCreateInfo& viewportState,
    VkPipelineRasterizationStateCreateInfo& rasterizer,
    VkPipelineMultisampleStateCreateInfo& multisampling,
    VkPipelineDepthStencilStateCreateInfo& depthStencil,
    VkPipelineColorBlendStateCreateInfo& colorBlending)
{
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

    viewport = { 0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f };
    scissor  = { {0,0}, {width, height} };
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1; viewportState.pViewports = &viewport;
    viewportState.scissorCount  = 1; viewportState.pScissors  = &scissor;

    rasterizer.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rasterizer.depthClampEnable = VK_FALSE;
    rasterizer.rasterizerDiscardEnable = VK_FALSE;
    rasterizer.polygonMode = VK_POLYGON_MODE_FILL;
    rasterizer.lineWidth = 1.0f;
    // ⚠️ SCOPE: this state is used ONLY by the character/kinematic/dynamic shadow pipelines.
    // The MAIN CHUNK shadow pipeline is createPipeline() above, which BACK-culls (line ~392).
    // This block has repeatedly been mis-attributed to the chunk pass in docs — it does not
    // apply there.
    // CULL_NONE: record EVERY face of occluders into the shadow map. The previous
    // front-face culling assumed "voxel geometry is closed" — it is NOT: mesh-time
    // face culling strips all buried faces, so a solid hill has no underside. With
    // front-culling, the light-facing tops (the real occluders) were discarded and
    // only thin, light-grazing wall quads wrote depth — which rasterize sparsely in
    // light space and produced comb/striped shadows whose spacing scaled with the
    // shadow texel size (user-reported "shadow lines" on LodTest terraces; also the
    // long-standing "no crisp shadows on streaming worlds"). Acne from the now-
    // recorded front faces is handled by slope-scaled depth bias here + the
    // receiver-side kShadowBias in voxel.frag.
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_TRUE;
    rasterizer.depthBiasConstantFactor = 1.25f;
    rasterizer.depthBiasSlopeFactor = 1.75f;
    rasterizer.depthBiasClamp = 0.0f;

    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_LESS;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
    colorBlending.attachmentCount = 0; // No color attachment

    return true;
}

// ---------------------------------------------------------------------------
// Character shadow pipeline (character_shadow.vert)
// Push constant: mat4 model (64) + mat4 lightSpaceMatrix (64) = 128 bytes
// Instance data: CharacterInstanceData (offset vec3, scale vec3, color vec4)
// ---------------------------------------------------------------------------
bool ShadowMap::createCharacterShadowPipeline() {
    auto vertCode = Utils::readFile(Core::AssetManager::instance().resolveShader("character_shadow.vert.spv"));
    auto fragCode = Utils::readFile(Core::AssetManager::instance().resolveShader("shadow.frag.spv"));
    if (vertCode.empty() || fragCode.empty()) {
        LOG_ERROR("ShadowMap", "Failed to load character shadow shaders");
        return false;
    }
    VkShaderModule vertMod = createShaderModule(device->getDevice(), vertCode);
    VkShaderModule fragMod = createShaderModule(device->getDevice(), fragCode);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertMod; stages[0].pName = "main";
    stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragMod; stages[1].pName = "main";

    // Per-instance vertex input (CharacterInstanceData): offset, scale, color
    VkVertexInputBindingDescription bindingDesc{};
    bindingDesc.binding   = 0;
    bindingDesc.stride    = sizeof(CharacterInstanceData);
    bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    VkVertexInputAttributeDescription attribs[3]{};
    attribs[0] = { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(CharacterInstanceData, offset) };
    attribs[1] = { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(CharacterInstanceData, scale) };
    attribs[2] = { 2, 0, VK_FORMAT_R32G32B32A32_SFLOAT, offsetof(CharacterInstanceData, color) };

    VkPipelineVertexInputStateCreateInfo vertInput{};
    vertInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertInput.vertexBindingDescriptionCount   = 1;
    vertInput.pVertexBindingDescriptions      = &bindingDesc;
    vertInput.vertexAttributeDescriptionCount = 3;
    vertInput.pVertexAttributeDescriptions    = attribs;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    VkViewport viewport{}; VkRect2D scissor{};
    VkPipelineViewportStateCreateInfo viewportState{};
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    VkPipelineMultisampleStateCreateInfo multisampling{};
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    VkPipelineColorBlendStateCreateInfo colorBlending{};
    buildDepthOnlyPipelineState(width, height, inputAssembly, viewport, scissor, viewportState, rasterizer, multisampling, depthStencil, colorBlending);

    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pcRange.offset = 0;
    pcRange.size = sizeof(glm::mat4) * 2; // model + lightSpaceMatrix

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(device->getDevice(), &layoutInfo, nullptr, &characterPipelineLayout) != VK_SUCCESS) {
        LOG_ERROR("ShadowMap", "Failed to create character shadow pipeline layout");
        return false;
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount          = 2;
    pipelineInfo.pStages             = stages;
    pipelineInfo.pVertexInputState   = &vertInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState      = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState   = &multisampling;
    pipelineInfo.pDepthStencilState  = &depthStencil;
    pipelineInfo.pColorBlendState    = &colorBlending;
    pipelineInfo.layout              = characterPipelineLayout;
    pipelineInfo.renderPass          = renderPass;
    pipelineInfo.subpass             = 0;

    VkResult r = vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &characterPipeline);
    vkDestroyShaderModule(device->getDevice(), vertMod, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragMod, nullptr);
    if (r != VK_SUCCESS) { LOG_ERROR("ShadowMap", "Failed to create character shadow pipeline"); return false; }
    return true;
}

// ---------------------------------------------------------------------------
// Kinematic shadow pipeline (kinematic_shadow.vert)
// Push constant: mat4 modelMatrix (64) + mat4 lightSpaceMatrix (64) = 128 bytes
// Instance data: KinematicFaceData layout (localPosition, scale, uvOffset, uvScale,
// textureIndex, faceId)
// ---------------------------------------------------------------------------
bool ShadowMap::createKinematicShadowPipeline() {
    auto vertCode = Utils::readFile(Core::AssetManager::instance().resolveShader("kinematic_shadow.vert.spv"));
    auto fragCode = Utils::readFile(Core::AssetManager::instance().resolveShader("shadow.frag.spv"));
    if (vertCode.empty() || fragCode.empty()) {
        LOG_ERROR("ShadowMap", "Failed to load kinematic shadow shaders");
        return false;
    }
    VkShaderModule vertMod = createShaderModule(device->getDevice(), vertCode);
    VkShaderModule fragMod = createShaderModule(device->getDevice(), fragCode);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertMod; stages[0].pName = "main";
    stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragMod; stages[1].pName = "main";

    // KinematicFaceData layout. The shadow shader does not consume uvScale, but
    // stride and offsets must still follow the authoritative 48-byte structure.
    VkVertexInputBindingDescription bindingDesc{};
    bindingDesc.binding   = 0;
    bindingDesc.stride    = sizeof(Core::KinematicFaceData);
    bindingDesc.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    VkVertexInputAttributeDescription attribs[5]{};
    attribs[0] = { 0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Core::KinematicFaceData, localPosition) };
    attribs[1] = { 1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Core::KinematicFaceData, scale) };
    attribs[2] = { 2, 0, VK_FORMAT_R32G32_SFLOAT,    offsetof(Core::KinematicFaceData, uvOffset) };
    attribs[3] = { 3, 0, VK_FORMAT_R32_UINT,         offsetof(Core::KinematicFaceData, textureIndex) };
    attribs[4] = { 4, 0, VK_FORMAT_R32_UINT,         offsetof(Core::KinematicFaceData, faceId) };

    VkPipelineVertexInputStateCreateInfo vertInput{};
    vertInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertInput.vertexBindingDescriptionCount   = 1;
    vertInput.pVertexBindingDescriptions      = &bindingDesc;
    vertInput.vertexAttributeDescriptionCount = 5;
    vertInput.pVertexAttributeDescriptions    = attribs;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    VkViewport viewport{}; VkRect2D scissor{};
    VkPipelineViewportStateCreateInfo viewportState{};
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    VkPipelineMultisampleStateCreateInfo multisampling{};
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    VkPipelineColorBlendStateCreateInfo colorBlending{};
    buildDepthOnlyPipelineState(width, height, inputAssembly, viewport, scissor, viewportState, rasterizer, multisampling, depthStencil, colorBlending);

    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pcRange.offset = 0;
    pcRange.size = sizeof(glm::mat4) * 2; // modelMatrix + lightSpaceMatrix

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(device->getDevice(), &layoutInfo, nullptr, &kinematicPipelineLayout) != VK_SUCCESS) {
        LOG_ERROR("ShadowMap", "Failed to create kinematic shadow pipeline layout");
        return false;
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount          = 2;
    pipelineInfo.pStages             = stages;
    pipelineInfo.pVertexInputState   = &vertInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState      = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState   = &multisampling;
    pipelineInfo.pDepthStencilState  = &depthStencil;
    pipelineInfo.pColorBlendState    = &colorBlending;
    pipelineInfo.layout              = kinematicPipelineLayout;
    pipelineInfo.renderPass          = renderPass;
    pipelineInfo.subpass             = 0;

    VkResult r = vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &kinematicPipeline);
    vkDestroyShaderModule(device->getDevice(), vertMod, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragMod, nullptr);
    if (r != VK_SUCCESS) { LOG_ERROR("ShadowMap", "Failed to create kinematic shadow pipeline"); return false; }
    return true;
}

// ---------------------------------------------------------------------------
// Dynamic (GPU particle) shadow pipeline (dynamic_shadow.vert)
// Push constant: mat4 lightSpaceMatrix (64 bytes) only
// Instance data: DynamicSubcubeInstanceData layout (same as dynamic_voxel.vert)
// ---------------------------------------------------------------------------
bool ShadowMap::createDynamicShadowPipeline() {
    auto vertCode = Utils::readFile(Core::AssetManager::instance().resolveShader("dynamic_shadow.vert.spv"));
    auto fragCode = Utils::readFile(Core::AssetManager::instance().resolveShader("shadow.frag.spv"));
    if (vertCode.empty() || fragCode.empty()) {
        LOG_ERROR("ShadowMap", "Failed to load dynamic shadow shaders");
        return false;
    }
    VkShaderModule vertMod = createShaderModule(device->getDevice(), vertCode);
    VkShaderModule fragMod = createShaderModule(device->getDevice(), fragCode);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertMod; stages[0].pName = "main";
    stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragMod; stages[1].pName = "main";

    // DynamicSubcubeInstanceData layout (matches dynamic_voxel.vert locations 0-6)
    // Binding 0: vertexID (per-vertex, uint)
    // Binding 1: per-instance data
    VkVertexInputBindingDescription bindings[2]{};
    bindings[0].binding = 0; bindings[0].stride = sizeof(uint32_t); bindings[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    // stride = worldPos(12) + textureIndex(4) + faceID(4) + scale(12) + rotation(16) + localPos(12) = 60 → padded to 64
    bindings[1].binding = 1; bindings[1].stride = 64; bindings[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    VkVertexInputAttributeDescription attribs[7]{};
    attribs[0] = { 0, 0, VK_FORMAT_R32_UINT,         0  }; // vertexID
    uint32_t ioff = 0;
    attribs[1] = { 1, 1, VK_FORMAT_R32G32B32_SFLOAT, ioff }; ioff += 12; // worldPosition
    attribs[2] = { 2, 1, VK_FORMAT_R32_UINT,         ioff }; ioff += 4;  // textureIndex
    attribs[3] = { 3, 1, VK_FORMAT_R32_UINT,         ioff }; ioff += 4;  // faceID
    attribs[4] = { 4, 1, VK_FORMAT_R32G32B32_SFLOAT, ioff }; ioff += 12; // scale
    attribs[5] = { 5, 1, VK_FORMAT_R32G32B32A32_SFLOAT, ioff }; ioff += 16; // rotation
    attribs[6] = { 6, 1, VK_FORMAT_R32G32B32_SINT,   ioff };               // localPosition

    VkPipelineVertexInputStateCreateInfo vertInput{};
    vertInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertInput.vertexBindingDescriptionCount   = 2;
    vertInput.pVertexBindingDescriptions      = bindings;
    vertInput.vertexAttributeDescriptionCount = 7;
    vertInput.pVertexAttributeDescriptions    = attribs;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    VkViewport viewport{}; VkRect2D scissor{};
    VkPipelineViewportStateCreateInfo viewportState{};
    VkPipelineRasterizationStateCreateInfo rasterizer{};
    VkPipelineMultisampleStateCreateInfo multisampling{};
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    VkPipelineColorBlendStateCreateInfo colorBlending{};
    buildDepthOnlyPipelineState(width, height, inputAssembly, viewport, scissor, viewportState, rasterizer, multisampling, depthStencil, colorBlending);

    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pcRange.offset = 0;
    pcRange.size = sizeof(glm::mat4) + sizeof(glm::vec4); // lightSpaceMatrix + cameraWorld (camera-relative)

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(device->getDevice(), &layoutInfo, nullptr, &dynamicPipelineLayout) != VK_SUCCESS) {
        LOG_ERROR("ShadowMap", "Failed to create dynamic shadow pipeline layout");
        return false;
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount          = 2;
    pipelineInfo.pStages             = stages;
    pipelineInfo.pVertexInputState   = &vertInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState      = &viewportState;
    pipelineInfo.pRasterizationState = &rasterizer;
    pipelineInfo.pMultisampleState   = &multisampling;
    pipelineInfo.pDepthStencilState  = &depthStencil;
    pipelineInfo.pColorBlendState    = &colorBlending;
    pipelineInfo.layout              = dynamicPipelineLayout;
    pipelineInfo.renderPass          = renderPass;
    pipelineInfo.subpass             = 0;

    VkResult r = vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &dynamicPipeline);
    vkDestroyShaderModule(device->getDevice(), vertMod, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragMod, nullptr);
    if (r != VK_SUCCESS) { LOG_ERROR("ShadowMap", "Failed to create dynamic shadow pipeline"); return false; }
    return true;
}

} // namespace Graphics
} // namespace Phyxel
