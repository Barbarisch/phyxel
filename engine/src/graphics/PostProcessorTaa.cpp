// Temporal resolve (LookQualityPlan P2a): the pass, its targets and its descriptor sets.
// The shader, and what it takes from the reference engine, is shaders/taa.frag.
#include "graphics/PostProcessor.h"
#include "vulkan/VulkanDevice.h"
#include "utils/FileUtils.h"
#include "core/AssetManager.h"
#include "utils/Logger.h"
#include <array>
#include <utility>
#include <vector>

namespace Phyxel {
namespace Graphics {

namespace {
constexpr VkFormat kTaaColorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr VkFormat kTaaDepthFormat = VK_FORMAT_R32_SFLOAT;
constexpr VkFormat kTaaVelocityFormat = VK_FORMAT_R16G16B16A16_SFLOAT;   // rg motion px, b last depth, a tracked
}

void PostProcessor::setTaa(bool on, const glm::mat4& reproject, const glm::vec2& jitter,
                           const glm::vec2& prevJitter, float historyWeight) {
    m_taaEnabled = on;
    m_taaPush.reproject = reproject;
    m_taaPush.jitter = jitter;
    m_taaPush.prevJitter = prevJitter;
    m_taaPush.historyWeight = historyWeight;
}

bool PostProcessor::createTaaRenderPass() {
    std::array<VkAttachmentDescription, 2> att{};
    for (uint32_t i = 0; i < 2; ++i) {
        att[i].format = (i == 0) ? kTaaColorFormat : kTaaDepthFormat;
        att[i].samples = VK_SAMPLE_COUNT_1_BIT;
        att[i].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;   // the fullscreen triangle writes every pixel
        att[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att[i].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[i].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        // The target written this frame held the frame before last; nothing of it is kept.
        att[i].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[i].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    }
    std::array<VkAttachmentReference, 2> refs{};
    refs[0] = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    refs[1] = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 2;
    subpass.pColorAttachments = refs.data();

    std::array<VkSubpassDependency, 2> deps{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    deps[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    info.attachmentCount = 2;
    info.pAttachments = att.data();
    info.subpassCount = 1;
    info.pSubpasses = &subpass;
    info.dependencyCount = 2;
    info.pDependencies = deps.data();
    if (vkCreateRenderPass(device->getDevice(), &info, nullptr, &taaRenderPass) != VK_SUCCESS) return false;

    // Mover velocity pass: colour = the velocity image (cleared), depth = the scene depth, tested and
    // not written. The scene depth is in its read-only layout by the time the resolve runs.
    std::array<VkAttachmentDescription, 2> va{};
    va[0].format = kTaaVelocityFormat;
    va[0].samples = VK_SAMPLE_COUNT_1_BIT;
    va[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    va[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    va[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    va[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    va[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    va[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    va[1].format = device->findDepthFormat();
    va[1].samples = VK_SAMPLE_COUNT_1_BIT;
    va[1].loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    va[1].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    va[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    va[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    va[1].initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    va[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    VkAttachmentReference vColor{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference vDepth{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
    VkSubpassDescription vSub{};
    vSub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    vSub.colorAttachmentCount = 1;
    vSub.pColorAttachments = &vColor;
    vSub.pDepthStencilAttachment = &vDepth;
    std::array<VkSubpassDependency, 2> vDeps = deps;
    vDeps[0].dstStageMask |= VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    vDeps[0].dstAccessMask |= VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;
    VkRenderPassCreateInfo vInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    vInfo.attachmentCount = 2;
    vInfo.pAttachments = va.data();
    vInfo.subpassCount = 1;
    vInfo.pSubpasses = &vSub;
    vInfo.dependencyCount = 2;
    vInfo.pDependencies = vDeps.data();
    return vkCreateRenderPass(device->getDevice(), &vInfo, nullptr, &taaVelocityPass) == VK_SUCCESS;
}

bool PostProcessor::createTaaResources() {
    VkDevice vk = device->getDevice();
    for (auto& t : taaTargets) {
        device->createImage(width, height, kTaaColorFormat, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, t.color, t.colorMemory);
        t.colorView = device->createImageView(t.color, kTaaColorFormat, VK_IMAGE_ASPECT_COLOR_BIT);
        device->createImage(width, height, kTaaDepthFormat, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
            VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, t.depth, t.depthMemory);
        t.depthView = device->createImageView(t.depth, kTaaDepthFormat, VK_IMAGE_ASPECT_COLOR_BIT);

        std::array<VkImageView, 2> views = {t.colorView, t.depthView};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = taaRenderPass;
        fb.attachmentCount = 2;
        fb.pAttachments = views.data();
        fb.width = width;
        fb.height = height;
        fb.layers = 1;
        if (vkCreateFramebuffer(vk, &fb, nullptr, &t.framebuffer) != VK_SUCCESS) return false;
    }

    device->createImage(width, height, kTaaVelocityFormat, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, taaVelocityImage, taaVelocityMemory);
    taaVelocityView = device->createImageView(taaVelocityImage, kTaaVelocityFormat, VK_IMAGE_ASPECT_COLOR_BIT);
    {
        std::array<VkImageView, 2> views = {taaVelocityView, depthImageView};
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = taaVelocityPass;
        fb.attachmentCount = 2;
        fb.pAttachments = views.data();
        fb.width = width;
        fb.height = height;
        fb.layers = 1;
        if (vkCreateFramebuffer(vk, &fb, nullptr, &taaVelocityFramebuffer) != VK_SUCCESS) return false;
    }

    // Both targets are SAMPLED as history before they are first written (the shader ignores what it
    // reads while the history is invalid, but the image still has to be in the layout the descriptor
    // names). Put them there once.
    VkCommandBuffer cmd = device->beginSingleTimeCommands();
    std::array<VkImageMemoryBarrier, 4> barriers{};
    uint32_t n = 0;
    for (auto& t : taaTargets)
        for (VkImage image : {t.color, t.depth}) {
            VkImageMemoryBarrier& b = barriers[n++];
            b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            b.image = image;
            b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            b.srcAccessMask = 0;
            b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, n, barriers.data());
    device->endSingleTimeCommands(cmd);

    m_taaHistoryValid = false;   // new images hold nothing
    m_taaWrite = 0;
    m_resolvedTarget = -1;
    return true;
}

void PostProcessor::destroyTaaSizedResources() {
    VkDevice vk = device->getDevice();
    for (auto& t : taaTargets) {
        if (t.framebuffer) vkDestroyFramebuffer(vk, t.framebuffer, nullptr);
        if (t.colorView) vkDestroyImageView(vk, t.colorView, nullptr);
        if (t.color) vkDestroyImage(vk, t.color, nullptr);
        if (t.colorMemory) vkFreeMemory(vk, t.colorMemory, nullptr);
        if (t.depthView) vkDestroyImageView(vk, t.depthView, nullptr);
        if (t.depth) vkDestroyImage(vk, t.depth, nullptr);
        if (t.depthMemory) vkFreeMemory(vk, t.depthMemory, nullptr);
        t = TaaTarget{};
    }
    if (taaVelocityFramebuffer) { vkDestroyFramebuffer(vk, taaVelocityFramebuffer, nullptr); taaVelocityFramebuffer = VK_NULL_HANDLE; }
    if (taaVelocityView) { vkDestroyImageView(vk, taaVelocityView, nullptr); taaVelocityView = VK_NULL_HANDLE; }
    if (taaVelocityImage) { vkDestroyImage(vk, taaVelocityImage, nullptr); taaVelocityImage = VK_NULL_HANDLE; }
    if (taaVelocityMemory) { vkFreeMemory(vk, taaVelocityMemory, nullptr); taaVelocityMemory = VK_NULL_HANDLE; }
    m_taaHistoryValid = false;
    m_resolvedTarget = -1;
}

void PostProcessor::cleanupTaa() {
    VkDevice vk = device->getDevice();
    destroyTaaSizedResources();
    if (taaPipeline) { vkDestroyPipeline(vk, taaPipeline, nullptr); taaPipeline = VK_NULL_HANDLE; }
    if (taaPipelineLayout) { vkDestroyPipelineLayout(vk, taaPipelineLayout, nullptr); taaPipelineLayout = VK_NULL_HANDLE; }
    if (taaDescriptorSetLayout) { vkDestroyDescriptorSetLayout(vk, taaDescriptorSetLayout, nullptr); taaDescriptorSetLayout = VK_NULL_HANDLE; }
    if (taaRenderPass) { vkDestroyRenderPass(vk, taaRenderPass, nullptr); taaRenderPass = VK_NULL_HANDLE; }
    if (taaVelocityPass) { vkDestroyRenderPass(vk, taaVelocityPass, nullptr); taaVelocityPass = VK_NULL_HANDLE; }
}

bool PostProcessor::createTaaPipeline() {
    VkDevice vk = device->getDevice();

    std::array<VkDescriptorSetLayoutBinding, 7> bindings{};
    for (uint32_t i = 0; i < bindings.size(); ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = static_cast<uint32_t>(bindings.size());
    dl.pBindings = bindings.data();
    if (vkCreateDescriptorSetLayout(vk, &dl, nullptr, &taaDescriptorSetLayout) != VK_SUCCESS) return false;

    VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(TaaPush)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &taaDescriptorSetLayout;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(vk, &pli, nullptr, &taaPipelineLayout) != VK_SUCCESS) return false;

    auto load = [&](const char* name) -> VkShaderModule {
        auto code = Utils::readFile(Core::AssetManager::instance().resolveShader(name));
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code.size();
        ci.pCode = reinterpret_cast<const uint32_t*>(code.data());
        VkShaderModule m = VK_NULL_HANDLE;
        if (code.empty() || vkCreateShaderModule(vk, &ci, nullptr, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
        return m;
    };
    VkShaderModule vert = load("post_process.vert.spv");
    VkShaderModule frag = load("taa.frag.spv");
    if (!vert || !frag) {
        // The resolve is optional: without its shader the frame is exactly the frame without it.
        LOG_WARN("PostProcessor", "taa.frag.spv not available; the temporal resolve stays off");
        if (vert) vkDestroyShaderModule(vk, vert, nullptr);
        if (frag) vkDestroyShaderModule(vk, frag, nullptr);
        return true;
    }

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr};
    stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr};
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vps.viewportCount = 1;
    vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.lineWidth = 1.0f;
    rs.cullMode = VK_CULL_MODE_NONE;
    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    std::array<VkPipelineColorBlendAttachmentState, 2> cba{};
    for (auto& a : cba)
        a.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    cb.attachmentCount = 2;
    cb.pAttachments = cba.data();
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
    gpi.layout = taaPipelineLayout;
    gpi.renderPass = taaRenderPass;
    const bool ok = vkCreateGraphicsPipelines(vk, VK_NULL_HANDLE, 1, &gpi, nullptr, &taaPipeline) == VK_SUCCESS;
    vkDestroyShaderModule(vk, vert, nullptr);
    vkDestroyShaderModule(vk, frag, nullptr);
    if (!ok) { taaPipeline = VK_NULL_HANDLE; LOG_WARN("PostProcessor", "temporal resolve pipeline failed; it stays off"); }
    return true;
}

bool PostProcessor::createTaaDescriptorSets() {
    VkDevice vk = device->getDevice();
    auto alloc = [&](VkDescriptorSetLayout layout, VkDescriptorSet* out) {
        std::array<VkDescriptorSetLayout, 2> layouts = {layout, layout};
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = descriptorPool;
        ai.descriptorSetCount = 2;
        ai.pSetLayouts = layouts.data();
        return vkAllocateDescriptorSets(vk, &ai, out) == VK_SUCCESS;
    };
    return alloc(taaDescriptorSetLayout, taaSets.data()) &&
           alloc(descriptorSetLayout, compositeTaaSets.data()) &&
           alloc(blurDescriptorSetLayout, bloomTaaSets.data());
}

void PostProcessor::updateTaaDescriptorSets() {
    VkDevice vk = device->getDevice();
    auto write = [&](VkDescriptorSet set, const std::vector<std::pair<VkImageView, VkSampler>>& images) {
        std::vector<VkDescriptorImageInfo> info(images.size());
        std::vector<VkWriteDescriptorSet> w(images.size());
        for (uint32_t b = 0; b < images.size(); ++b) {
            info[b] = {images[b].second, images[b].first, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            w[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[b].dstSet = set;
            w[b].dstBinding = b;
            w[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[b].descriptorCount = 1;
            w[b].pImageInfo = &info[b];
        }
        vkUpdateDescriptorSets(vk, static_cast<uint32_t>(w.size()), w.data(), 0, nullptr);
    };
    // The same fallbacks updateDescriptorSet uses for images that may not exist.
    const VkImageView accum  = oitAccumImageView  ? oitAccumImageView  : bloomUp[0].view;
    const VkImageView reveal = oitRevealImageView ? oitRevealImageView : bloomUp[0].view;
    const VkImageView ssao   = ssaoBlurImageView  ? ssaoBlurImageView  : bloomUp[0].view;
    const VkSampler   ssaoS  = ssaoSampler ? ssaoSampler : offscreenSampler;
    const VkSampler   oitS   = oitSampler ? oitSampler : offscreenSampler;
    for (uint32_t i = 0; i < 2; ++i) {
        const TaaTarget& history = taaTargets[1 - i];
        // The scene depth is read with a depth-read-only layout in the scene; as a sampled image
        // its layout is DEPTH_STENCIL_READ_ONLY, so it gets its own write below.
        write(taaSets[i], {{offscreenImageView, offscreenSampler}, {offscreenImageView, offscreenSampler},
                           {accum, offscreenSampler}, {reveal, offscreenSampler},
                           {history.colorView, offscreenSampler}, {history.depthView, depthSampler},
                           {taaVelocityView, depthSampler}});
        VkDescriptorImageInfo depthInfo{depthSampler, depthImageView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet dw{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        dw.dstSet = taaSets[i];
        dw.dstBinding = 1;
        dw.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        dw.descriptorCount = 1;
        dw.pImageInfo = &depthInfo;
        vkUpdateDescriptorSets(vk, 1, &dw, 0, nullptr);

        const TaaTarget& resolved = taaTargets[i];
        write(compositeTaaSets[i], {{resolved.colorView, offscreenSampler}, {bloomStreak.view, offscreenSampler},
                                    {ssao, ssaoS}, {accum, oitS}, {reveal, oitS}, {offscreenImageView, offscreenSampler}});
        if (depthImageView != VK_NULL_HANDLE && depthSampler != VK_NULL_HANDLE) {   // binding 2 = scene depth (motion blur, depth of field)
            dw.dstSet = compositeTaaSets[i];
            dw.dstBinding = 2;
            vkUpdateDescriptorSets(vk, 1, &dw, 0, nullptr);
        }
        write(bloomTaaSets[i], {{resolved.colorView, offscreenSampler}, {resolved.colorView, offscreenSampler}});
    }
}

void PostProcessor::renderTaa(VkCommandBuffer commandBuffer) {
    const uint32_t target = m_taaWrite;
    // Mover velocity first: cleared every frame the resolve runs, then whatever the owner draws.
    {
        std::array<VkClearValue, 2> clears{};
        VkRenderPassBeginInfo vi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        vi.renderPass = taaVelocityPass;
        vi.framebuffer = taaVelocityFramebuffer;
        vi.renderArea.extent = {width, height};
        vi.clearValueCount = static_cast<uint32_t>(clears.size());
        vi.pClearValues = clears.data();
        vkCmdBeginRenderPass(commandBuffer, &vi, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport vp{0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f};
        vkCmdSetViewport(commandBuffer, 0, 1, &vp);
        VkRect2D sc{{0, 0}, {width, height}};
        vkCmdSetScissor(commandBuffer, 0, 1, &sc);
        if (m_moverVelocityDraw) m_moverVelocityDraw(commandBuffer);
        vkCmdEndRenderPass(commandBuffer);
    }
    VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    info.renderPass = taaRenderPass;
    info.framebuffer = taaTargets[target].framebuffer;
    info.renderArea.extent = {width, height};
    vkCmdBeginRenderPass(commandBuffer, &info, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{0.0f, 0.0f, (float)width, (float)height, 0.0f, 1.0f};
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    VkRect2D scissor{{0, 0}, {width, height}};
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, taaPipeline);
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, taaPipelineLayout, 0, 1, &taaSets[target], 0, nullptr);
    m_taaPush.extent = glm::vec2(static_cast<float>(width), static_cast<float>(height));
    m_taaPush.flags = (m_taaHistoryValid ? 1 : 0) | (m_taaPointSample ? 2 : 0) | (m_taaDebug << 2);
    vkCmdPushConstants(commandBuffer, taaPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(TaaPush), &m_taaPush);
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
    vkCmdEndRenderPass(commandBuffer);

    m_taaRan = true;
    m_taaHadHistory = m_taaHistoryValid;
    m_taaHistoryValid = true;
    m_resolvedTarget = static_cast<int>(target);
    m_taaWrite = 1 - target;
}

} // namespace Graphics
} // namespace Phyxel
