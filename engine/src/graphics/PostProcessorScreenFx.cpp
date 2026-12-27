// Screen effect passes (LookQualityPlan P3-P7): contact occlusion, traced reflections, fog light
// shafts and the fog composite. One host for all four, because they share everything but the shader:
// a fullscreen triangle whose set 0 is the scene's shared set and whose set 1 is four samplers.
// The shaders are shaders/contact_ao.frag, reflection_trace.frag, fog_shafts.frag, fog_composite.frag.
#include "graphics/PostProcessor.h"
#include "vulkan/VulkanDevice.h"
#include "utils/FileUtils.h"
#include "core/AssetManager.h"
#include "utils/Logger.h"
#include <array>
#include <vector>

namespace Phyxel {
namespace Graphics {

namespace {
constexpr VkFormat kFxFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
constexpr const char* kFxShaders[8] = {"contact_ao.frag.spv", "reflection_trace.frag.spv",
                                       "fog_shafts.frag.spv", "fog_composite.frag.spv",
                                       "weather_cover.frag.spv", "weather_rain.frag.spv",
                                       "cloud_march.frag.spv", "cloud_composite.frag.spv"};
// The order the passes are drawn in: the clouds go over the sky BEFORE the fog and the rain, so both
// lie over the clouds as over everything else.
constexpr size_t kFxOrder[8] = {0, 1, 2, 6, 7, 3, 4, 5};
}

bool PostProcessor::createFxStatic() {
    VkDevice vk = device->getDevice();
    for (size_t i = 0; i < m_fx.size(); ++i) { m_fx[i].frag = kFxShaders[i]; m_fx[i].blendsIntoScene = (i == 3 || i == 5 || i == 7); }
    m_fx[static_cast<size_t>(FxId::Cover)].fixedSize = kFxCoverTexels;

    auto makePass = [&](bool blend, VkRenderPass& out) {
        VkAttachmentDescription att{};
        att.format = kFxFormat;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = blend ? VK_ATTACHMENT_LOAD_OP_LOAD : VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = blend ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED;
        att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        std::array<VkSubpassDependency, 2> deps{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL; deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT;
        deps[1].srcSubpass = 0; deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rp.attachmentCount = 1; rp.pAttachments = &att;
        rp.subpassCount = 1; rp.pSubpasses = &sub;
        rp.dependencyCount = 2; rp.pDependencies = deps.data();
        return vkCreateRenderPass(vk, &rp, nullptr, &out) == VK_SUCCESS;
    };
    if (!makePass(false, fxTargetPass) || !makePass(true, fxBlendPass)) return false;

    std::array<VkDescriptorSetLayoutBinding, 7> bindings{};   // 4-6: the cloud noise
    for (uint32_t i = 0; i < bindings.size(); ++i) {
        bindings[i].binding = i;
        bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[i].descriptorCount = 1;
        bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    dl.bindingCount = static_cast<uint32_t>(bindings.size());
    dl.pBindings = bindings.data();
    if (vkCreateDescriptorSetLayout(vk, &dl, nullptr, &fxSetLayout) != VK_SUCCESS) return false;

    const VkDescriptorSetLayout setLayouts[2] = {device->getDescriptorSetLayout(), fxSetLayout};
    VkPushConstantRange pcr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FxPush)};
    VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pli.setLayoutCount = 2;
    pli.pSetLayouts = setLayouts;
    pli.pushConstantRangeCount = 1;
    pli.pPushConstantRanges = &pcr;
    if (vkCreatePipelineLayout(vk, &pli, nullptr, &fxPipelineLayout) != VK_SUCCESS) return false;

    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    if (vkCreateSampler(vk, &si, nullptr, &fxLinearSampler) != VK_SUCCESS) return false;
    si.magFilter = si.minFilter = VK_FILTER_NEAREST;
    if (vkCreateSampler(vk, &si, nullptr, &fxNearestSampler) != VK_SUCCESS) return false;

    VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, static_cast<uint32_t>(m_fx.size()) * 2 * 7};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.maxSets = static_cast<uint32_t>(m_fx.size()) * 2; pi.poolSizeCount = 1; pi.pPoolSizes = &ps;
    if (vkCreateDescriptorPool(vk, &pi, nullptr, &fxPool) != VK_SUCCESS) return false;
    for (auto& f : m_fx) {
        const VkDescriptorSetLayout l[2] = {fxSetLayout, fxSetLayout};
        VkDescriptorSetAllocateInfo ai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        ai.descriptorPool = fxPool; ai.descriptorSetCount = 2; ai.pSetLayouts = l;
        if (vkAllocateDescriptorSets(vk, &ai, f.sets) != VK_SUCCESS) return false;
    }

    auto load = [&](const char* name) -> VkShaderModule {
        std::vector<char> code;
        try { code = Utils::readFile(Core::AssetManager::instance().resolveShader(name)); } catch (...) { code.clear(); }
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code.size();
        ci.pCode = reinterpret_cast<const uint32_t*>(code.data());
        VkShaderModule m = VK_NULL_HANDLE;
        if (code.empty() || vkCreateShaderModule(vk, &ci, nullptr, &m) != VK_SUCCESS) return VK_NULL_HANDLE;
        return m;
    };
    if (!createCloudNoiseImages()) LOG_WARN("PostProcessor", "cloud noise images failed; clouds stay off");
    VkShaderModule vert = load("post_process.vert.spv");
    for (auto& f : m_fx) {
        VkShaderModule frag = vert ? load(f.frag) : VK_NULL_HANDLE;
        if (!frag) {   // an effect without its shader is simply unavailable; the frame is the frame without it
            LOG_WARN("PostProcessor", std::string(f.frag) + " not available; that screen effect stays off");
            continue;
        }
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vert, "main", nullptr};
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, frag, "main", nullptr};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vps{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vps.viewportCount = 1; vps.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.polygonMode = VK_POLYGON_MODE_FILL; rs.lineWidth = 1.0f; rs.cullMode = VK_CULL_MODE_NONE;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        VkPipelineColorBlendAttachmentState cba{};
        // The scene's alpha is the temporal resolve's mover mask: the fog composite must not touch it.
        cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                             (f.blendsIntoScene ? 0 : VK_COLOR_COMPONENT_A_BIT);
        if (f.blendsIntoScene) {   // out = inscatter + scene * transmittance (the shader's alpha)
            cba.blendEnable = VK_TRUE;
            cba.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            cba.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            cba.colorBlendOp = VK_BLEND_OP_ADD;
            cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            cba.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            cba.alphaBlendOp = VK_BLEND_OP_ADD;
        }
        VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        cb.attachmentCount = 1; cb.pAttachments = &cba;
        std::array<VkDynamicState, 2> dyn = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynState{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynState.dynamicStateCount = static_cast<uint32_t>(dyn.size());
        dynState.pDynamicStates = dyn.data();
        VkGraphicsPipelineCreateInfo gpi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        gpi.stageCount = 2; gpi.pStages = stages;
        gpi.pVertexInputState = &vi; gpi.pInputAssemblyState = &ia; gpi.pViewportState = &vps;
        gpi.pRasterizationState = &rs; gpi.pMultisampleState = &ms; gpi.pDepthStencilState = &ds;
        gpi.pColorBlendState = &cb; gpi.pDynamicState = &dynState;
        gpi.layout = fxPipelineLayout;
        gpi.renderPass = f.blendsIntoScene ? fxBlendPass : fxTargetPass;
        if (vkCreateGraphicsPipelines(vk, VK_NULL_HANDLE, 1, &gpi, nullptr, &f.pipeline) != VK_SUCCESS) {
            f.pipeline = VK_NULL_HANDLE;
            LOG_WARN("PostProcessor", std::string(f.frag) + ": pipeline failed; that screen effect stays off");
        }
        vkDestroyShaderModule(vk, frag, nullptr);
    }
    if (vert) vkDestroyShaderModule(vk, vert, nullptr);
    return true;
}

bool PostProcessor::createFxSized() {
    VkDevice vk = device->getDevice();
    fxWidth = (width + 1) / 2;
    fxHeight = (height + 1) / 2;
    std::vector<VkImage> fresh;
    for (auto& f : m_fx) {
        f.written[0] = f.written[1] = false;
        if (f.blendsIntoScene) continue;
        for (int i = 0; i < 2; ++i) {
            device->createImage(fxWidth, fxHeight, kFxFormat, VK_IMAGE_TILING_OPTIMAL,
                VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, f.image[i], f.memory[i]);
            f.view[i] = device->createImageView(f.image[i], kFxFormat, VK_IMAGE_ASPECT_COLOR_BIT);
            VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fb.renderPass = fxTargetPass; fb.attachmentCount = 1; fb.pAttachments = &f.view[i];
            fb.width = fxWidth; fb.height = fxHeight; fb.layers = 1;
            if (vkCreateFramebuffer(vk, &fb, nullptr, &f.framebuffer[i]) != VK_SUCCESS) return false;
            fresh.push_back(f.image[i]);
        }
    }
    {
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = fxBlendPass; fb.attachmentCount = 1; fb.pAttachments = &offscreenImageView;
        fb.width = width; fb.height = height; fb.layers = 1;
        if (vkCreateFramebuffer(vk, &fb, nullptr, &fxBlendFramebuffer) != VK_SUCCESS) return false;
    }
    // Every image is sampled (by the scene, or as history) before it is first written; the readers
    // are gated on `written`, but the layout must still be the one the descriptors name.
    VkCommandBuffer cmd = device->beginSingleTimeCommands();
    std::vector<VkImageMemoryBarrier> barriers(fresh.size());
    for (size_t i = 0; i < fresh.size(); ++i) {
        VkImageMemoryBarrier& b = barriers[i];
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = fresh[i];
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    }
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT,
                         0, 0, nullptr, 0, nullptr, static_cast<uint32_t>(barriers.size()), barriers.data());
    device->endSingleTimeCommands(cmd);
    return true;
}

void PostProcessor::destroyFxSized() {
    VkDevice vk = device->getDevice();
    for (auto& f : m_fx)
        for (int i = 0; i < 2; ++i) {
            if (f.framebuffer[i]) vkDestroyFramebuffer(vk, f.framebuffer[i], nullptr);
            if (f.view[i]) vkDestroyImageView(vk, f.view[i], nullptr);
            if (f.image[i]) vkDestroyImage(vk, f.image[i], nullptr);
            if (f.memory[i]) vkFreeMemory(vk, f.memory[i], nullptr);
            f.framebuffer[i] = VK_NULL_HANDLE; f.view[i] = VK_NULL_HANDLE; f.image[i] = VK_NULL_HANDLE; f.memory[i] = VK_NULL_HANDLE;
        }
    if (fxBlendFramebuffer) { vkDestroyFramebuffer(vk, fxBlendFramebuffer, nullptr); fxBlendFramebuffer = VK_NULL_HANDLE; }
}

void PostProcessor::updateFxDescriptorSets() {
    VkDevice vk = device->getDevice();
    const FxPass& contact = m_fx[static_cast<size_t>(FxId::Contact)];
    const FxPass& shafts = m_fx[static_cast<size_t>(FxId::Shafts)];
    const FxPass& cover = m_fx[static_cast<size_t>(FxId::Cover)];
    const FxPass& clouds = m_fx[static_cast<size_t>(FxId::Clouds)];
    for (auto& f : m_fx)
        for (uint32_t i = 0; i < 2; ++i) {
            // A pass that blends into the scene cannot sample the scene colour; it gets, at 1 and 2,
            // this frame's and last frame's image of the pass that feeds it (fog: shafts; rain: cover).
            const FxPass& feed = (&f == &m_fx[static_cast<size_t>(FxId::Rain)]) ? cover
                               : (&f == &m_fx[static_cast<size_t>(FxId::CloudComposite)]) ? clouds : shafts;
            // 0 scene depth; 1 own history (the fog composite: this frame's shafts); 2 scene colour (the
            // fog composite writes it, so it gets the shafts' history there); 3 this frame's contact image
            // (the contact pass itself: its history again).
            VkDescriptorImageInfo info[4] = {
                {depthSampler, depthImageView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL},
                {fxLinearSampler, f.blendsIntoScene ? feed.view[i] : f.view[1 - i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {offscreenSampler, f.blendsIntoScene ? feed.view[1 - i] : offscreenImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
                {fxLinearSampler, (&f == &contact) ? contact.view[1 - i] : contact.view[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
            VkDescriptorImageInfo noise[3];
            for (int n = 0; n < 3; ++n) noise[n] = {cloudNoiseSampler, cloudNoiseView[n], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            VkWriteDescriptorSet w[7]{};
            for (uint32_t b = 0; b < 7; ++b) {
                w[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                w[b].dstSet = f.sets[i];
                w[b].dstBinding = b;
                w[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w[b].descriptorCount = 1;
                w[b].pImageInfo = b < 4 ? &info[b] : &noise[b - 4];
            }
            vkUpdateDescriptorSets(vk, cloudNoiseView[0] ? 7 : 4, w, 0, nullptr);
        }
    // The scene's own bindings 15-17 sample what these passes wrote last frame.
    const FxPass& refl = m_fx[static_cast<size_t>(FxId::Reflection)];
    device->setScreenFxTextures(contact.view, refl.view, cover.view, fxLinearSampler, fxNearestSampler);
}

void PostProcessor::cleanupFx() {
    VkDevice vk = device->getDevice();
    destroyFxSized();
    destroyCloudNoise();
    for (auto& f : m_fx) { if (f.pipeline) vkDestroyPipeline(vk, f.pipeline, nullptr); f.pipeline = VK_NULL_HANDLE; }
    if (fxCoverView) vkDestroyImageView(vk, fxCoverView, nullptr);
    if (fxCoverImage) vkDestroyImage(vk, fxCoverImage, nullptr);
    if (fxCoverMemory) vkFreeMemory(vk, fxCoverMemory, nullptr);
    fxCoverView = VK_NULL_HANDLE; fxCoverImage = VK_NULL_HANDLE; fxCoverMemory = VK_NULL_HANDLE;
    if (fxPool) vkDestroyDescriptorPool(vk, fxPool, nullptr);
    if (fxPipelineLayout) vkDestroyPipelineLayout(vk, fxPipelineLayout, nullptr);
    if (fxSetLayout) vkDestroyDescriptorSetLayout(vk, fxSetLayout, nullptr);
    if (fxTargetPass) vkDestroyRenderPass(vk, fxTargetPass, nullptr);
    if (fxBlendPass) vkDestroyRenderPass(vk, fxBlendPass, nullptr);
    if (fxLinearSampler) vkDestroySampler(vk, fxLinearSampler, nullptr);
    if (fxNearestSampler) vkDestroySampler(vk, fxNearestSampler, nullptr);
    fxPool = VK_NULL_HANDLE; fxPipelineLayout = VK_NULL_HANDLE; fxSetLayout = VK_NULL_HANDLE;
    fxTargetPass = VK_NULL_HANDLE; fxBlendPass = VK_NULL_HANDLE; fxLinearSampler = VK_NULL_HANDLE; fxNearestSampler = VK_NULL_HANDLE;
}

void PostProcessor::renderScreenFx(VkCommandBuffer commandBuffer, uint32_t frameIndex, bool late) {
    const uint32_t fi = frameIndex & 1;
    // Every pass runs in the EARLY stage, straight after the scene pass, while the scene depth is
    // still in the read-only layout that pass leaves it in. The water and transparency passes that
    // follow attach the depth again; sampling it after them (the fog composite used to run "late")
    // read garbage on an 8-pixel lattice whenever another pass had sampled it earlier in the frame.
    // So the fog composite fogs the opaque scene; water and glass are drawn over it unfogged (owed).
    if (late) return;
    ++m_fxFrameCounter;
    for (size_t order : kFxOrder) {
        auto& f = m_fx[order];
        if (!f.enabled || f.pipeline == VK_NULL_HANDLE) { if (!f.blendsIntoScene) f.written[fi] = false; continue; }
        uint32_t w = f.blendsIntoScene ? width : fxWidth, h = f.blendsIntoScene ? height : fxHeight;
        if (f.fixedSize) {   // the cover map: a square in the corner; too small a window leaves it unwritten
            if (fxWidth < f.fixedSize || fxHeight < f.fixedSize) { f.written[fi] = false; continue; }
            w = h = f.fixedSize;
        }
        VkRenderPassBeginInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        info.renderPass = f.blendsIntoScene ? fxBlendPass : fxTargetPass;
        info.framebuffer = f.blendsIntoScene ? fxBlendFramebuffer : f.framebuffer[fi];
        info.renderArea.extent = {w, h};
        vkCmdBeginRenderPass(commandBuffer, &info, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport viewport{0.0f, 0.0f, (float)w, (float)h, 0.0f, 1.0f};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        VkRect2D scissor{{0, 0}, {w, h}};
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, f.pipeline);
        const VkDescriptorSet sets[2] = {device->getDescriptorSet(frameIndex), f.sets[fi]};
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, fxPipelineLayout, 0, 2, sets, 0, nullptr);
        FxPush push{f.push[0], f.push[1],
                    glm::ivec4(f.written[1 - fi] ? 1 : 0, static_cast<int>(fi), static_cast<int>(m_fxFrameCounter & 4095u), 0)};
        vkCmdPushConstants(commandBuffer, fxPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(FxPush), &push);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        vkCmdEndRenderPass(commandBuffer);
        if (!f.blendsIntoScene) f.written[fi] = true;
    }
}

} // namespace Graphics
} // namespace Phyxel
