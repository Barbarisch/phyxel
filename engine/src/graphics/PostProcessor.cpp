#include <cmath>
#include "graphics/DepthConvention.h"
#include "graphics/PostProcessor.h"
#include "vulkan/VulkanDevice.h"
#include "utils/FileUtils.h"
#include "core/AssetManager.h"
#include "utils/Logger.h"
#include <algorithm>
#include <array>
#include <stdexcept>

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

PostProcessor::PostProcessor(Vulkan::VulkanDevice* device, uint32_t width, uint32_t height)
    : device(device), width(width), height(height) {
}

PostProcessor::~PostProcessor() {
    cleanup();
}

bool PostProcessor::initialize() {
    if (!createOffscreenResources()) return false;
    if (!createBloomResources(width, height)) return false;
    if (!createSceneRenderPass()) return false;
    if (!createBlurRenderPass()) return false;
    if (!createSSAORenderPass()) return false;
    if (!createOITRenderPass()) return false;  // OIT render pass created before framebuffers
    if (!createWaterRenderPass()) return false; // water pass (WaterSystemV3 P1), before its framebuffer
    if (!createSceneFramebuffer()) return false;
    if (!createOITResources()) return false;  // OIT framebuffer (uses oitRenderPass + depthImageView from scene)
    if (!createWaterResources()) return false; // refraction image + framebuffer over scene color/depth
    if (!createBlurFramebuffers(width, height)) return false;
    if (!createPostProcessRenderPass()) return false;
    // Grade pass: post_process.frag renders into gradeImage, then the swapchain pass blits it.
    // createGradeRenderPass MUST precede createPipeline() -- the composite pipeline is now created
    // against the grade pass, not the swapchain pass.
    if (!createGradeRenderPass()) return false;
    if (!createGradeResources()) return false;
    
    if (!createDescriptorSetLayout()) return false;
    if (!createBlurDescriptorSetLayout()) return false;
    if (!createBlitDescriptorSetLayout()) return false;
    
    if (!createPipeline()) return false;
    if (!createBlurPipeline()) return false;
    if (!createBlitPipeline()) return false;
    
    if (!createDescriptorPool()) return false;
    if (!createDescriptorSet()) return false;
    if (!createBlurDescriptorSets()) return false;
    if (!createBlitDescriptorSet()) return false;
    updateBlitDescriptor();

    // SSAO — after descriptor pool is created
    if (!createSSAODescriptors()) return false;
    if (!createSSAOPipeline()) return false;
    if (!createSSAOBlurDescriptors()) return false;
    if (!createSSAOBlurPipeline()) return false;
    if (!createSSAOResources()) return false;
    if (!createReflectionResources()) return false;
    
    if (!createTaaRenderPass()) return false;
    if (!createTaaResources()) return false;
    if (!createTaaPipeline()) return false;
    if (!createTaaDescriptorSets()) return false;
    if (!createFxStatic()) return false;
    if (!createFxSized()) return false;

    updateDescriptorSet();
    updateBlurDescriptorSets();
    updateTaaDescriptorSets();
    updateFxDescriptorSets();
    
    return true;
}

void PostProcessor::cleanup() {
    VkDevice vkDevice = device->getDevice();
    cleanupFx();
    cleanupTaa();

    if (descriptorPool != VK_NULL_HANDLE) {
        vkDestroyDescriptorPool(vkDevice, descriptorPool, nullptr);
        descriptorPool = VK_NULL_HANDLE;
    }
    if (descriptorSetLayout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, descriptorSetLayout, nullptr);
        descriptorSetLayout = VK_NULL_HANDLE;
    }
    if (blurDescriptorSetLayout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, blurDescriptorSetLayout, nullptr);
        blurDescriptorSetLayout = VK_NULL_HANDLE;
    }
    if (pipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, pipeline, nullptr);
        pipeline = VK_NULL_HANDLE;
    }
    if (pipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, pipelineLayout, nullptr);
        pipelineLayout = VK_NULL_HANDLE;
    }
    if (blurPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, blurPipeline, nullptr);
        blurPipeline = VK_NULL_HANDLE;
    }
    if (blurPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, blurPipelineLayout, nullptr);
        blurPipelineLayout = VK_NULL_HANDLE;
    }
    if (postProcessRenderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vkDevice, postProcessRenderPass, nullptr);
        postProcessRenderPass = VK_NULL_HANDLE;
    }
    if (blitPipeline != VK_NULL_HANDLE) {
        vkDestroyPipeline(vkDevice, blitPipeline, nullptr);
        blitPipeline = VK_NULL_HANDLE;
    }
    if (blitPipelineLayout != VK_NULL_HANDLE) {
        vkDestroyPipelineLayout(vkDevice, blitPipelineLayout, nullptr);
        blitPipelineLayout = VK_NULL_HANDLE;
    }
    if (blitDescriptorSetLayout != VK_NULL_HANDLE) {
        vkDestroyDescriptorSetLayout(vkDevice, blitDescriptorSetLayout, nullptr);
        blitDescriptorSetLayout = VK_NULL_HANDLE;
    }
    if (gradeFramebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(vkDevice, gradeFramebuffer, nullptr);
        gradeFramebuffer = VK_NULL_HANDLE;
    }
    if (gradeImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(vkDevice, gradeImageView, nullptr);
        gradeImageView = VK_NULL_HANDLE;
    }
    if (gradeImage != VK_NULL_HANDLE) {
        vkDestroyImage(vkDevice, gradeImage, nullptr);
        gradeImage = VK_NULL_HANDLE;
    }
    if (gradeImageMemory != VK_NULL_HANDLE) {
        vkFreeMemory(vkDevice, gradeImageMemory, nullptr);
        gradeImageMemory = VK_NULL_HANDLE;
    }
    if (gradeRenderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vkDevice, gradeRenderPass, nullptr);
        gradeRenderPass = VK_NULL_HANDLE;
    }
    if (sceneFramebuffer != VK_NULL_HANDLE) {
        vkDestroyFramebuffer(vkDevice, sceneFramebuffer, nullptr);
        sceneFramebuffer = VK_NULL_HANDLE;
    }
    if (sceneRenderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vkDevice, sceneRenderPass, nullptr);
        sceneRenderPass = VK_NULL_HANDLE;
    }
    if (blurRenderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vkDevice, blurRenderPass, nullptr);
        blurRenderPass = VK_NULL_HANDLE;
    }
    
    destroyBloomLevels();
    if (meterBuffer != VK_NULL_HANDLE) {
        vkUnmapMemory(vkDevice, meterMemory);
        vkDestroyBuffer(vkDevice, meterBuffer, nullptr);
        vkFreeMemory(vkDevice, meterMemory, nullptr);
        meterBuffer = VK_NULL_HANDLE; meterMemory = VK_NULL_HANDLE; meterMapped = nullptr;
    }

    if (offscreenSampler != VK_NULL_HANDLE) {
        vkDestroySampler(vkDevice, offscreenSampler, nullptr);
        offscreenSampler = VK_NULL_HANDLE;
    }
    if (offscreenImageView != VK_NULL_HANDLE) {
        vkDestroyImageView(vkDevice, offscreenImageView, nullptr);
        offscreenImageView = VK_NULL_HANDLE;
    }
    if (offscreenImage != VK_NULL_HANDLE) {
        vkDestroyImage(vkDevice, offscreenImage, nullptr);
        offscreenImage = VK_NULL_HANDLE;
    }
    if (offscreenImageMemory != VK_NULL_HANDLE) {
        vkFreeMemory(vkDevice, offscreenImageMemory, nullptr);
        offscreenImageMemory = VK_NULL_HANDLE;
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
    if (depthSampler != VK_NULL_HANDLE) {   // owned here, not by the SSAO path (water needs it)
        vkDestroySampler(vkDevice, depthSampler, nullptr);
        depthSampler = VK_NULL_HANDLE;
    }

    cleanupWaterSizedResources();
    if (waterRenderPass != VK_NULL_HANDLE) {
        vkDestroyRenderPass(vkDevice, waterRenderPass, nullptr);
        waterRenderPass = VK_NULL_HANDLE;
    }

    cleanupSSAOResources();
    cleanupOITResources();
    cleanupReflectionResources();
}

void PostProcessor::resize(uint32_t newWidth, uint32_t newHeight) {
    // Skip resize with zero dimensions (window minimized)
    if (newWidth == 0 || newHeight == 0) {
        return;
    }

    width = newWidth;
    height = newHeight;
    
    // Cleanup size-dependent resources
    VkDevice vkDevice = device->getDevice();
    
    // Grade image is size-dependent; its render pass, pipeline and descriptor set are not.
    vkDestroyFramebuffer(vkDevice, gradeFramebuffer, nullptr);
    vkDestroyImageView(vkDevice, gradeImageView, nullptr);
    vkDestroyImage(vkDevice, gradeImage, nullptr);
    vkFreeMemory(vkDevice, gradeImageMemory, nullptr);
    gradeFramebuffer = VK_NULL_HANDLE; gradeImageView = VK_NULL_HANDLE;
    gradeImage = VK_NULL_HANDLE; gradeImageMemory = VK_NULL_HANDLE;

    vkDestroyFramebuffer(vkDevice, sceneFramebuffer, nullptr);
    vkDestroyImageView(vkDevice, offscreenImageView, nullptr);
    vkDestroyImage(vkDevice, offscreenImage, nullptr);
    vkFreeMemory(vkDevice, offscreenImageMemory, nullptr);
    vkDestroyImageView(vkDevice, depthImageView, nullptr);
    vkDestroyImage(vkDevice, depthImage, nullptr);
    vkFreeMemory(vkDevice, depthImageMemory, nullptr);
    
    destroyBloomLevels();
    
    // Recreate
    createOffscreenResources();
    createGradeResources();
    createBloomResources(width, height);
    createSceneFramebuffer();
    createBlurFramebuffers(width, height);
    // Recreate ONLY the size-dependent SSAO resources. The render pass, descriptor set
    // layouts, descriptor sets and pipelines are size-independent and survive the resize;
    // createSSAOResources() re-points the surviving descriptor sets at the new image views
    // via updateSSAODescriptors(). (Tearing the whole SSAO subsystem down on resize crashed
    // the driver — null-render-pass framebuffer on the 1st resize, write-to-freed-layout on
    // the 2nd.) Unlike SSAO, OIT keeps its render pass in PostProcessor, so it is recreated
    // explicitly below.
    cleanupSSAOSizedResources();
    createSSAOResources();
    cleanupOITResources();
    createOITRenderPass();   // cleanupOITResources destroys oitRenderPass; must recreate before createOITResources
    createOITResources();
    // Water: the render pass is size-independent and survives; only the refraction image and the
    // framebuffer (which points at the just-recreated scene color/depth views) are rebuilt.
    cleanupWaterSizedResources();
    createWaterResources();
    cleanupReflectionResources();
    createReflectionResources();
    destroyTaaSizedResources();
    createTaaResources();
    destroyFxSized();
    createFxSized();
    updateDescriptorSet();
    updateBlurDescriptorSets();
    updateTaaDescriptorSets();
    updateFxDescriptorSets();
    // Forgetting this shows up as a viewport frozen at the OLD size after a window drag.
    updateBlitDescriptor();
}

bool PostProcessor::createOffscreenResources() {
    // Color Attachment (HDR)
    VkFormat colorFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
    device->createImage(width, height, colorFormat, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, offscreenImage, offscreenImageMemory);
        
    offscreenImageView = device->createImageView(offscreenImage, colorFormat, VK_IMAGE_ASPECT_COLOR_BIT);

    // Depth Attachment (SAMPLED_BIT so SSAO pass can read it)
    VkFormat depthFormat = device->findDepthFormat();
    device->createImage(width, height, depthFormat, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, depthImage, depthImageMemory);
        
    depthImageView = device->createImageView(depthImage, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);

    // Sampler
    if (offscreenSampler == VK_NULL_HANDLE) {
        VkSamplerCreateInfo samplerInfo{};
        samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        samplerInfo.magFilter = VK_FILTER_LINEAR;
        samplerInfo.minFilter = VK_FILTER_LINEAR;
        samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        samplerInfo.maxAnisotropy = 1.0f;
        samplerInfo.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;

        if (vkCreateSampler(device->getDevice(), &samplerInfo, nullptr, &offscreenSampler) != VK_SUCCESS) {
            return false;
        }
    }

    // Depth sampler — NEAREST (a filtered depth value is meaningless: it interpolates across
    // silhouettes). Owned here rather than by the SSAO path because the water pass samples scene
    // depth every frame and SSAO is off by default.
    if (depthSampler == VK_NULL_HANDLE) {
        VkSamplerCreateInfo si{};
        si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        si.magFilter = VK_FILTER_NEAREST; si.minFilter = VK_FILTER_NEAREST;
        si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxAnisotropy = 1.0f; si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
        si.maxLod = 1.0f;
        if (vkCreateSampler(device->getDevice(), &si, nullptr, &depthSampler) != VK_SUCCESS) {
            return false;
        }
    }

    return true;
}

bool PostProcessor::createSceneRenderPass() {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = device->findDepthFormat();
    depthAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE; // Stored for SSAO pass
    depthAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    depthAttachment.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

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

    std::array<VkAttachmentDescription, 2> attachments = {colorAttachment, depthAttachment};
    
    // Dependencies
    //
    // D20a (docs/archive/UnifiedLightingPlan.md) — DEPTH MUST APPEAR HERE TOO. This pass has two
    // attachments: colour (0) and DEPTH (1). Both dependencies used to name only
    // COLOR_ATTACHMENT_OUTPUT / COLOR_ATTACHMENT_WRITE, so the depth attachment's LOAD_OP_CLEAR --
    // which writes at EARLY_FRAGMENT_TESTS with DEPTH_STENCIL_ATTACHMENT_WRITE -- was not
    // synchronised against the layout transition. Synchronization validation reported it 10x per
    // run as SYNC-HAZARD-WRITE-AFTER-WRITE ("clears the depth aspect of attachment 1 ... must allow
    // VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT at EARLY_FRAGMENT_TESTS").
    //
    // LATE_FRAGMENT_TESTS is included on the src side because that is where the PREVIOUS frame's
    // depth writes retire.
    std::array<VkSubpassDependency, 2> dependencies;

    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                   VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                    VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependencies[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
    renderPassInfo.pDependencies = dependencies.data();

    if (vkCreateRenderPass(device->getDevice(), &renderPassInfo, nullptr, &sceneRenderPass) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool PostProcessor::createSceneFramebuffer() {
    std::array<VkImageView, 2> attachments = {
        offscreenImageView,
        depthImageView
    };

    VkFramebufferCreateInfo framebufferInfo{};
    framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    framebufferInfo.renderPass = sceneRenderPass;
    framebufferInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    framebufferInfo.pAttachments = attachments.data();
    framebufferInfo.width = width;
    framebufferInfo.height = height;
    framebufferInfo.layers = 1;

    if (vkCreateFramebuffer(device->getDevice(), &framebufferInfo, nullptr, &sceneFramebuffer) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool PostProcessor::createPostProcessRenderPass() {
    // This render pass targets the swapchain
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = device->getSwapChainImageFormat();
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

    // We still need a depth attachment because VulkanDevice::createFramebuffers attaches one
    // But we won't use it for depth testing in the post-process quad
    VkAttachmentDescription depthAttachment{};
    depthAttachment.format = device->findDepthFormat();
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
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.srcAccessMask = 0;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

    std::array<VkAttachmentDescription, 2> attachments = {colorAttachment, depthAttachment};

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = static_cast<uint32_t>(attachments.size());
    renderPassInfo.pAttachments = attachments.data();
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = 1;
    renderPassInfo.pDependencies = &dependency;

    if (vkCreateRenderPass(device->getDevice(), &renderPassInfo, nullptr, &postProcessRenderPass) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool PostProcessor::createDescriptorSetLayout() {
    VkDescriptorSetLayoutBinding samplerLayoutBinding{};
    samplerLayoutBinding.binding = 0;
    samplerLayoutBinding.descriptorCount = 1;
    samplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    samplerLayoutBinding.pImmutableSamplers = nullptr;
    samplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding bloomSamplerLayoutBinding{};
    bloomSamplerLayoutBinding.binding = 1;
    bloomSamplerLayoutBinding.descriptorCount = 1;
    bloomSamplerLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    bloomSamplerLayoutBinding.pImmutableSamplers = nullptr;
    bloomSamplerLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding ssaoLayoutBinding{};
    ssaoLayoutBinding.binding = 2;
    ssaoLayoutBinding.descriptorCount = 1;
    ssaoLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    ssaoLayoutBinding.pImmutableSamplers = nullptr;
    ssaoLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding oitAccumLayoutBinding{};
    oitAccumLayoutBinding.binding = 3;
    oitAccumLayoutBinding.descriptorCount = 1;
    oitAccumLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    oitAccumLayoutBinding.pImmutableSamplers = nullptr;
    oitAccumLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutBinding oitRevealLayoutBinding{};
    oitRevealLayoutBinding.binding = 4;
    oitRevealLayoutBinding.descriptorCount = 1;
    oitRevealLayoutBinding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    oitRevealLayoutBinding.pImmutableSamplers = nullptr;
    oitRevealLayoutBinding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    // Binding 5: the scene target as drawn, whose alpha is the temporal resolve's "still" share; the
    // sharpening step reads it to sharpen wind-moved pixels harder (post_process.frag).
    VkDescriptorSetLayoutBinding sceneRawLayoutBinding = oitRevealLayoutBinding;
    sceneRawLayoutBinding.binding = 5;

    std::array<VkDescriptorSetLayoutBinding, 6> bindings = {
        samplerLayoutBinding, bloomSamplerLayoutBinding, ssaoLayoutBinding,
        oitAccumLayoutBinding, oitRevealLayoutBinding, sceneRawLayoutBinding};

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings = bindings.data();

    if (vkCreateDescriptorSetLayout(device->getDevice(), &layoutInfo, nullptr, &descriptorSetLayout) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool PostProcessor::createPipeline() {
    auto vertShaderCode = Utils::readFile(Core::AssetManager::instance().resolveShader("post_process.vert.spv"));
    auto fragShaderCode = Utils::readFile(Core::AssetManager::instance().resolveShader("post_process.frag.spv"));

    VkShaderModule vertShaderModule = createShaderModule(device->getDevice(), vertShaderCode);
    VkShaderModule fragShaderModule = createShaderModule(device->getDevice(), fragShaderCode);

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

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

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
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;
    depthStencil.depthBoundsTestEnable = VK_FALSE;
    depthStencil.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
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

    // Exposure + tone curve for the frame's single tone map (post_process.frag GradePush).
    VkPushConstantRange gradeRange{};
    gradeRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    gradeRange.offset = 0;
    gradeRange.size = sizeof(GradePush);

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &descriptorSetLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &gradeRange;

    if (vkCreatePipelineLayout(device->getDevice(), &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) {
        return false;
    }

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
    // The composite renders into the grade image now, NOT the swapchain.
    pipelineInfo.renderPass = gradeRenderPass;
    pipelineInfo.subpass = 0;

    if (vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &pipeline) != VK_SUCCESS) {
        return false;
    }

    vkDestroyShaderModule(device->getDevice(), vertShaderModule, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragShaderModule, nullptr);

    return true;
}

bool PostProcessor::createDescriptorPool() {
    VkDescriptorPoolSize poolSize{};
    poolSize.type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    poolSize.descriptorCount = 128;  // composite 5 + blit 1 + SSAO 3 + bloom pyramid 22 + temporal resolve 26, with room

    VkDescriptorPoolCreateInfo poolInfo{};
    poolInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    poolInfo.poolSizeCount = 1;
    poolInfo.pPoolSizes = &poolSize;
    poolInfo.maxSets = 64;

    if (vkCreateDescriptorPool(device->getDevice(), &poolInfo, nullptr, &descriptorPool) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool PostProcessor::createDescriptorSet() {
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &descriptorSetLayout;

    if (vkAllocateDescriptorSets(device->getDevice(), &allocInfo, &descriptorSet) != VK_SUCCESS) {
        return false;
    }
    return true;
}

void PostProcessor::updateDescriptorSet() {
    VkDescriptorImageInfo imageInfo{};
    imageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    imageInfo.imageView = offscreenImageView;
    imageInfo.sampler = offscreenSampler;

    VkDescriptorImageInfo bloomImageInfo{};
    bloomImageInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // The top of the upsample chain is the bloom image.
    bloomImageInfo.imageView = bloomStreak.view;
    bloomImageInfo.sampler = offscreenSampler;

    // SSAO blurred result (binding 2) — use a white 1x1 fallback if not yet created
    VkDescriptorImageInfo ssaoImageInfo{};
    // Binding 2 held the disabled SSAO image; it now carries the SCENE DEPTH, which motion blur and
    // depth of field read (post_process.frag). Same fallback when the depth view does not exist yet.
    const bool haveDepth = depthImageView != VK_NULL_HANDLE && depthSampler != VK_NULL_HANDLE;
    ssaoImageInfo.imageLayout = haveDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ssaoImageInfo.imageView = haveDepth ? depthImageView : bloomUp[0].view;
    ssaoImageInfo.sampler = haveDepth ? depthSampler : offscreenSampler;

    // OIT accum (binding 3) and reveal (binding 4)
    VkDescriptorImageInfo oitAccumInfo{};
    oitAccumInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    oitAccumInfo.imageView = (oitAccumImageView != VK_NULL_HANDLE) ? oitAccumImageView : bloomUp[0].view;
    oitAccumInfo.sampler   = (oitSampler != VK_NULL_HANDLE) ? oitSampler : offscreenSampler;

    VkDescriptorImageInfo oitRevealInfo{};
    oitRevealInfo.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    oitRevealInfo.imageView = (oitRevealImageView != VK_NULL_HANDLE) ? oitRevealImageView : bloomUp[0].view;
    oitRevealInfo.sampler   = (oitSampler != VK_NULL_HANDLE) ? oitSampler : offscreenSampler;

    std::array<VkWriteDescriptorSet, 5> descriptorWrites{};

    descriptorWrites[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrites[0].dstSet = descriptorSet;
    descriptorWrites[0].dstBinding = 0;
    descriptorWrites[0].dstArrayElement = 0;
    descriptorWrites[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrites[0].descriptorCount = 1;
    descriptorWrites[0].pImageInfo = &imageInfo;

    descriptorWrites[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrites[1].dstSet = descriptorSet;
    descriptorWrites[1].dstBinding = 1;
    descriptorWrites[1].dstArrayElement = 0;
    descriptorWrites[1].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrites[1].descriptorCount = 1;
    descriptorWrites[1].pImageInfo = &bloomImageInfo;

    descriptorWrites[2].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrites[2].dstSet = descriptorSet;
    descriptorWrites[2].dstBinding = 2;
    descriptorWrites[2].dstArrayElement = 0;
    descriptorWrites[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrites[2].descriptorCount = 1;
    descriptorWrites[2].pImageInfo = &ssaoImageInfo;

    descriptorWrites[3].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrites[3].dstSet = descriptorSet;
    descriptorWrites[3].dstBinding = 3;
    descriptorWrites[3].dstArrayElement = 0;
    descriptorWrites[3].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrites[3].descriptorCount = 1;
    descriptorWrites[3].pImageInfo = &oitAccumInfo;

    descriptorWrites[4].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    descriptorWrites[4].dstSet = descriptorSet;
    descriptorWrites[4].dstBinding = 4;
    descriptorWrites[4].dstArrayElement = 0;
    descriptorWrites[4].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    descriptorWrites[4].descriptorCount = 1;
    descriptorWrites[4].pImageInfo = &oitRevealInfo;

    vkUpdateDescriptorSets(device->getDevice(), static_cast<uint32_t>(descriptorWrites.size()), descriptorWrites.data(), 0, nullptr);

    VkDescriptorImageInfo sceneRawInfo{offscreenSampler, offscreenImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet rawWrite{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
    rawWrite.dstSet = descriptorSet;
    rawWrite.dstBinding = 5;
    rawWrite.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    rawWrite.descriptorCount = 1;
    rawWrite.pImageInfo = &sceneRawInfo;
    vkUpdateDescriptorSets(device->getDevice(), 1, &rawWrite, 0, nullptr);
}

// Set the viewport + scissor for a whole render pass. Dynamic viewport state is command-buffer
// state, not pipeline state, so setting it once right after vkCmdBeginRenderPass covers EVERY
// pipeline subsequently bound inside that pass. That is why the ten scene pipelines could be
// switched to dynamic viewport without touching a single draw site.
//
// Why this exists at all: those pipelines baked the swapchain extent at creation and were never
// re-created, so after a window resize they rasterised at the OLD size while the main chunk
// pipeline used the new one -- tree foliage visibly detached from its trunks. Anything added to a
// pass from now on inherits the correct viewport for free.
static void setPassViewport(VkCommandBuffer cmd, uint32_t w, uint32_t h) {
    VkViewport vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    vkCmdSetViewport(cmd, 0, 1, &vp);
    VkRect2D sc{{0, 0}, {w, h}};
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

void PostProcessor::beginSceneRenderPass(VkCommandBuffer commandBuffer) {
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = sceneRenderPass;
    renderPassInfo.framebuffer = sceneFramebuffer;
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = {width, height};

    std::array<VkClearValue, 2> clearValues{};
    clearValues[0].color = {{m_skyColor.r, m_skyColor.g, m_skyColor.b, 1.0f}};  // sky background
    clearValues[1].depthStencil = {Graphics::DepthConvention::kSceneDepthClear, 0};

    renderPassInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
    renderPassInfo.pClearValues = clearValues.data();

    vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
    setPassViewport(commandBuffer, width, height);
}

void PostProcessor::endSceneRenderPass(VkCommandBuffer commandBuffer) {
    vkCmdEndRenderPass(commandBuffer);
}

void PostProcessor::beginPostProcessRenderPass(VkCommandBuffer commandBuffer, VkFramebuffer swapchainFramebuffer) {
    VkRenderPassBeginInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    renderPassInfo.renderPass = postProcessRenderPass;
    renderPassInfo.framebuffer = swapchainFramebuffer;
    renderPassInfo.renderArea.offset = {0, 0};
    renderPassInfo.renderArea.extent = {width, height};

    std::array<VkClearValue, 2> clearValues{};
    clearValues[0].color = {{0.0f, 0.0f, 0.0f, 1.0f}};
    clearValues[1].depthStencil = {Graphics::DepthConvention::kSceneDepthClear, 0};

    renderPassInfo.clearValueCount = static_cast<uint32_t>(clearValues.size());
    renderPassInfo.pClearValues = clearValues.data();

    vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);
}

void PostProcessor::drawQuad(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = (float)width;
    viewport.height = (float)height;
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);

    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {width, height};
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    // With the temporal resolve on, the composite reads the resolved image, which already holds the
    // transparent layer.
    const VkDescriptorSet set = (m_resolvedTarget >= 0) ? compositeTaaSets[m_resolvedTarget] : descriptorSet;
    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 1, &set, 0, nullptr);

    GradePush push{m_gradeExposure, m_gradeCurve, m_bloomIntensity, m_ditherAmount, m_ditherPhase,
                   (m_resolvedTarget >= 0) ? 1 : 0};
    // The reference's limits: motion capped at 4% of the image height, blur radius at 12 pixels,
    // blur pixels = aperture x image height per unit of inverse distance.
    push.shutter = m_lensShutter;
    push.maxMotion = 0.04f * static_cast<float>(height);
    push.reproj = m_lensReproj;
    push.dof = glm::vec4(m_lensFocus > 0.0f ? 1.0f / m_lensFocus : 0.0f, m_lensAperture * static_cast<float>(height), 12.0f, m_lensDofOn ? 1.0f : 0.0f);
    push.lens = glm::vec4(m_lensP32, m_lensP22, 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height));
    const bool sharpenOn = m_resolvedTarget >= 0 && m_gradeCurve != 0;
    push.extra = glm::vec4(sharpenOn ? m_resolveSharpen : 0.0f, sharpenOn ? m_resolveSharpenMoving : 0.0f, 0.0f, 0.0f);
    vkCmdPushConstants(commandBuffer, pipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push), &push);

    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
}

// ---------------------------------------------------------------------------------------------
// Grade pass + blit
//
// Why this exists: post_process.frag used to render straight to the swapchain, which the editor
// never sampled -- the editor viewport read the raw scene image. So bloom, SSAO and the tonemap
// were invisible in the editor and were disabled rather than debugged. Now the composite lands in
// gradeImage, the swapchain pass blits it, and the editor samples the same image.
// ---------------------------------------------------------------------------------------------

bool PostProcessor::createGradeRenderPass() {
    // Single colour attachment, ending SHADER_READ_ONLY so both the blit and the editor's ImGui
    // texture can sample it. R16G16B16A16_SFLOAT matches the scene image, which keeps the editor
    // swap a drop-in and leaves headroom for grading that overshoots 1.0 before the final blit.
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;  // fullscreen triangle covers every pixel
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;

    // Two dependencies: wait for the scene/bloom writes we sample, and make our own write visible
    // to the blit (and to ImGui) that samples it.
    std::array<VkSubpassDependency, 2> deps{};
    deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    deps[0].dstSubpass = 0;
    deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[0].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[0].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    deps[1].srcSubpass = 0;
    deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &colorAttachment;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = static_cast<uint32_t>(deps.size());
    renderPassInfo.pDependencies = deps.data();

    return vkCreateRenderPass(device->getDevice(), &renderPassInfo, nullptr, &gradeRenderPass) == VK_SUCCESS;
}

bool PostProcessor::createGradeResources() {
    const VkFormat fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
    device->createImage(width, height, fmt, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, gradeImage, gradeImageMemory);
    gradeImageView = device->createImageView(gradeImage, fmt, VK_IMAGE_ASPECT_COLOR_BIT);
    if (gradeImageView == VK_NULL_HANDLE) return false;

    VkFramebufferCreateInfo fbInfo{};
    fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbInfo.renderPass = gradeRenderPass;
    fbInfo.attachmentCount = 1;
    fbInfo.pAttachments = &gradeImageView;
    fbInfo.width = width;
    fbInfo.height = height;
    fbInfo.layers = 1;
    return vkCreateFramebuffer(device->getDevice(), &fbInfo, nullptr, &gradeFramebuffer) == VK_SUCCESS;
}

bool PostProcessor::createBlitDescriptorSetLayout() {
    VkDescriptorSetLayoutBinding binding{};
    binding.binding = 0;
    binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    binding.descriptorCount = 1;
    binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = 1;
    layoutInfo.pBindings = &binding;

    return vkCreateDescriptorSetLayout(device->getDevice(), &layoutInfo, nullptr,
                                       &blitDescriptorSetLayout) == VK_SUCCESS;
}

bool PostProcessor::createBlitPipeline() {
    // build_shaders.bat is an EXPLICIT file list -- a shader missing from it surfaces here as an
    // empty read, not as a build error.
    auto vertCode = Utils::readFile(Core::AssetManager::instance().resolveShader("post_process.vert.spv"));
    auto fragCode = Utils::readFile(Core::AssetManager::instance().resolveShader("blit.frag.spv"));
    if (vertCode.empty() || fragCode.empty()) {
        return false;
    }
    VkShaderModule vertModule = createShaderModule(device->getDevice(), vertCode);
    VkShaderModule fragModule = createShaderModule(device->getDevice(), fragCode);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragModule;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo viewportState{};
    viewportState.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    viewportState.viewportCount = 1;
    viewportState.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo raster{};
    raster.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    raster.polygonMode = VK_POLYGON_MODE_FILL;
    raster.lineWidth = 1.0f;
    raster.cullMode = VK_CULL_MODE_NONE;
    raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    // The swapchain pass carries a depth attachment (VulkanDevice::createFramebuffers always
    // attaches one); a fullscreen blit must not test or write it.
    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_FALSE;
    depthStencil.depthCompareOp = VK_COMPARE_OP_ALWAYS;

    VkPipelineColorBlendAttachmentState blendAttachment{};
    blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
                                     VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.attachmentCount = 1;
    colorBlending.pAttachments = &blendAttachment;

    std::array<VkDynamicState, 2> dynamicStates = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dynamicState{};
    dynamicState.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dynamicState.dynamicStateCount = static_cast<uint32_t>(dynamicStates.size());
    dynamicState.pDynamicStates = dynamicStates.data();

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount = 1;
    layoutInfo.pSetLayouts = &blitDescriptorSetLayout;
    if (vkCreatePipelineLayout(device->getDevice(), &layoutInfo, nullptr, &blitPipelineLayout) != VK_SUCCESS) {
        vkDestroyShaderModule(device->getDevice(), vertModule, nullptr);
        vkDestroyShaderModule(device->getDevice(), fragModule, nullptr);
        return false;
    }

    VkGraphicsPipelineCreateInfo pipelineInfo{};
    pipelineInfo.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pipelineInfo.stageCount = 2;
    pipelineInfo.pStages = stages;
    pipelineInfo.pVertexInputState = &vertexInput;
    pipelineInfo.pInputAssemblyState = &inputAssembly;
    pipelineInfo.pViewportState = &viewportState;
    pipelineInfo.pRasterizationState = &raster;
    pipelineInfo.pMultisampleState = &multisampling;
    pipelineInfo.pDepthStencilState = &depthStencil;
    pipelineInfo.pColorBlendState = &colorBlending;
    pipelineInfo.pDynamicState = &dynamicState;
    pipelineInfo.layout = blitPipelineLayout;
    pipelineInfo.renderPass = postProcessRenderPass;  // this one DOES target the swapchain
    pipelineInfo.subpass = 0;

    VkResult r = vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo,
                                           nullptr, &blitPipeline);
    vkDestroyShaderModule(device->getDevice(), vertModule, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragModule, nullptr);
    return r == VK_SUCCESS;
}

bool PostProcessor::createBlitDescriptorSet() {
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool;
    allocInfo.descriptorSetCount = 1;
    allocInfo.pSetLayouts = &blitDescriptorSetLayout;
    return vkAllocateDescriptorSets(device->getDevice(), &allocInfo, &blitDescriptorSet) == VK_SUCCESS;
}

void PostProcessor::updateBlitDescriptor() {
    if (blitDescriptorSet == VK_NULL_HANDLE || gradeImageView == VK_NULL_HANDLE) return;

    VkDescriptorImageInfo info{};
    info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    info.imageView = gradeImageView;
    info.sampler = offscreenSampler;

    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.dstSet = blitDescriptorSet;
    write.dstBinding = 0;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.descriptorCount = 1;
    write.pImageInfo = &info;
    vkUpdateDescriptorSets(device->getDevice(), 1, &write, 0, nullptr);
}

void PostProcessor::beginGradeRenderPass(VkCommandBuffer commandBuffer) {
    VkRenderPassBeginInfo info{};
    info.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    info.renderPass = gradeRenderPass;
    info.framebuffer = gradeFramebuffer;
    info.renderArea.offset = {0, 0};
    info.renderArea.extent = {width, height};
    info.clearValueCount = 0;   // loadOp is DONT_CARE; the fullscreen triangle writes every pixel
    info.pClearValues = nullptr;
    vkCmdBeginRenderPass(commandBuffer, &info, VK_SUBPASS_CONTENTS_INLINE);
}

void PostProcessor::compositeToGrade(VkCommandBuffer commandBuffer) {
    // The composite OWNS its inputs. renderBloom used to be called only from draw(), which the
    // editor never calls -- so bloom silently composited stale blur targets and looked like a no-op
    // at ANY intensity. Exactly the trap that left the editor viewport blank earlier. Owning it here
    // means both call sites are correct by construction.
    // The temporal resolve comes first: bloom and the composite then read its output.
    m_resolvedTarget = -1;
    m_taaRan = false;
    if (m_taaEnabled && taaPipeline != VK_NULL_HANDLE) {
        renderTaa(commandBuffer);
    } else {
        m_taaHistoryValid = false;   // a history that skipped frames is not a history
        m_taaHadHistory = false;
    }
    // Skipped entirely when bloom and metering are off, so the pyramid costs nothing at the default.
    if (m_bloomIntensity > 0.0f || m_meterLuminance) {
        renderBloom(commandBuffer);
    }

    beginGradeRenderPass(commandBuffer);
    drawQuad(commandBuffer);
    vkCmdEndRenderPass(commandBuffer);
}

void PostProcessor::drawBlit(VkCommandBuffer commandBuffer) {
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, blitPipeline);

    VkViewport viewport{};
    viewport.x = 0.0f; viewport.y = 0.0f;
    viewport.width = (float)width; viewport.height = (float)height;
    viewport.minDepth = 0.0f; viewport.maxDepth = 1.0f;
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);

    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {width, height};
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, blitPipelineLayout,
                            0, 1, &blitDescriptorSet, 0, nullptr);
    vkCmdDraw(commandBuffer, 3, 1, 0, 0);
}

void PostProcessor::endPostProcessRenderPass(VkCommandBuffer commandBuffer) {
    vkCmdEndRenderPass(commandBuffer);
}

void PostProcessor::draw(VkCommandBuffer commandBuffer, VkFramebuffer swapchainFramebuffer) {
    // 1. Composite (bloom + SSAO + OIT + tonemap) into the grade image. ONE composited image,
    //    which the editor viewport samples too -- see getGradeImageView().
    compositeToGrade(commandBuffer);

    // 2. Blit it to the swapchain. ImGui draws over this afterwards.
    beginPostProcessRenderPass(commandBuffer, swapchainFramebuffer);
    drawBlit(commandBuffer);
    endPostProcessRenderPass(commandBuffer);
}

} // namespace Graphics
} // namespace Phyxel

// =============================================================================
// SSAO Implementation (continues after main Phyxel namespace)
// =============================================================================

namespace Phyxel {
namespace Graphics {

static void insertImageMemoryBarrier(
    VkCommandBuffer cmdbuffer,
    VkImage image,
    VkAccessFlags srcAccessMask,
    VkAccessFlags dstAccessMask,
    VkImageLayout oldImageLayout,
    VkImageLayout newImageLayout,
    VkPipelineStageFlags srcStageMask,
    VkPipelineStageFlags dstStageMask,
    VkImageSubresourceRange subresourceRange)
{
    VkImageMemoryBarrier imageMemoryBarrier{};
    imageMemoryBarrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    imageMemoryBarrier.srcAccessMask = srcAccessMask;
    imageMemoryBarrier.dstAccessMask = dstAccessMask;
    imageMemoryBarrier.oldLayout = oldImageLayout;
    imageMemoryBarrier.newLayout = newImageLayout;
    imageMemoryBarrier.image = image;
    imageMemoryBarrier.subresourceRange = subresourceRange;

    vkCmdPipelineBarrier(
        cmdbuffer,
        srcStageMask,
        dstStageMask,
        0,
        0, nullptr,
        0, nullptr,
        1, &imageMemoryBarrier);
}

bool PostProcessor::createBloomResources(uint32_t width, uint32_t height) {
    // Level i is the frame halved i+1 times. Images only; framebuffers need the render pass.
    const VkFormat fmt = VK_FORMAT_R16G16B16A16_SFLOAT;
    const VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
                                    VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    for (uint32_t i = 0; i < kBloomLevels; ++i) {
        const uint32_t w = std::max(1u, width >> (i + 1)), h = std::max(1u, height >> (i + 1));
        for (BloomLevel* lv : {&bloomDown[i], (i + 1 < kBloomLevels) ? &bloomUp[i] : nullptr}) {
            if (!lv) continue;
            lv->w = w; lv->h = h;
            device->createImage(w, h, fmt, VK_IMAGE_TILING_OPTIMAL, usage,
                                VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, lv->image, lv->memory);
            lv->view = device->createImageView(lv->image, fmt, VK_IMAGE_ASPECT_COLOR_BIT);
        }
    }
    bloomStreak.w = bloomDown[0].w; bloomStreak.h = bloomDown[0].h;
    device->createImage(bloomStreak.w, bloomStreak.h, fmt, VK_IMAGE_TILING_OPTIMAL, usage,
                        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, bloomStreak.image, bloomStreak.memory);
    bloomStreak.view = device->createImageView(bloomStreak.image, fmt, VK_IMAGE_ASPECT_COLOR_BIT);
    return true;
}

namespace {
// IEEE half -> float. The pyramid is RGBA16F; only finite non-negative values are expected.
float phxHalfToFloat(uint16_t h) {
    const uint32_t e = (h >> 10) & 0x1F, m = h & 0x3FF;
    float v;
    if (e == 0)       v = std::ldexp(static_cast<float>(m), -24);
    else if (e == 31) v = 0.0f;                                   // inf / nan: ignore the texel
    else              v = std::ldexp(static_cast<float>(m | 0x400), static_cast<int>(e) - 25);
    return (h & 0x8000) ? -v : v;
}
}  // namespace

bool PostProcessor::readMeteredLuminance(float& out) const {
    // Wait a few recorded frames so the copy being read has certainly been executed. Reading while
    // a later copy is in flight can mix two frames' texels; both are valid luminance, and the
    // result is eased by the caller, so that is harmless.
    if (!meterMapped || m_meterW == 0 || m_meterH == 0 || m_meterFramesRecorded < 4) return false;
    const uint16_t* px = static_cast<const uint16_t*>(meterMapped);
    const uint32_t w = m_meterW, h = m_meterH;
    auto patch = [&](float x0, float y0, float x1, float y1) {
        const uint32_t ax = static_cast<uint32_t>(x0 * w), bx = std::max(ax + 1, static_cast<uint32_t>(x1 * w));
        const uint32_t ay = static_cast<uint32_t>(y0 * h), by = std::max(ay + 1, static_cast<uint32_t>(y1 * h));
        double sum = 0.0; uint32_t n = 0;
        for (uint32_t y = ay; y < std::min(by, h); ++y)
            for (uint32_t x = ax; x < std::min(bx, w); ++x) { sum += std::max(0.0f, phxHalfToFloat(px[(y * w + x) * 4 + 3])); ++n; }
        return n ? sum / n : 0.0;
    };
    // The reference meter (exposure.wgsl): five patches a quarter of the image on a side, the one in
    // the middle counting for 0.4 and those in the middles of the four quarters for 0.15 each.
    auto at = [&](float cx, float cy) { return patch(cx - 0.125f, cy - 0.125f, cx + 0.125f, cy + 0.125f); };
    out = static_cast<float>(at(0.5f, 0.5f) * 0.4 +
                             (at(0.25f, 0.25f) + at(0.75f, 0.25f) + at(0.25f, 0.75f) + at(0.75f, 0.75f)) * 0.15);
    return true;
}

void PostProcessor::destroyBloomLevels() {
    VkDevice vkDevice = device->getDevice();
    auto destroy = [&](BloomLevel& lv) {
        if (lv.framebuffer != VK_NULL_HANDLE) vkDestroyFramebuffer(vkDevice, lv.framebuffer, nullptr);
        if (lv.view != VK_NULL_HANDLE) vkDestroyImageView(vkDevice, lv.view, nullptr);
        if (lv.image != VK_NULL_HANDLE) vkDestroyImage(vkDevice, lv.image, nullptr);
        if (lv.memory != VK_NULL_HANDLE) vkFreeMemory(vkDevice, lv.memory, nullptr);
        lv = BloomLevel{};
    };
    for (auto& lv : bloomDown) destroy(lv);
    for (auto& lv : bloomUp) destroy(lv);
    destroy(bloomStreak);
}

bool PostProcessor::createBlurRenderPass() {
    VkAttachmentDescription colorAttachment{};
    colorAttachment.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    colorAttachment.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colorAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAttachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAttachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    colorAttachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    colorAttachment.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference colorAttachmentRef{};
    colorAttachmentRef.attachment = 0;
    colorAttachmentRef.layout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;

    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorAttachmentRef;

    // U5 / docs/archive/UnifiedLightingPlan.md — READ-AFTER-WRITE ACROSS THE PING-PONG.
    //
    // renderBloom() runs a chain of passes in which pass i WRITES one pyramid level as a colour
    // attachment and pass i+1 SAMPLES that same image (it was a two-image ping-pong when this was
    // found; the hazard is the same for the pyramid). There is no
    // barrier inside that loop, so this render pass's dependencies are the only synchronisation
    // there is.
    //
    // This used to declare a single dependency with srcAccessMask = 0 and both stage masks set to
    // COLOR_ATTACHMENT_OUTPUT — write-vs-write only. The fragment-shader READ never appeared in any
    // dependency, so the sampled data was neither made available nor visible: a textbook RAW hazard,
    // repeated ten times per frame.
    //
    // MEASURED CONSEQUENCE (before this fix): on a completely static scene, bloom-ON frame mean
    // oscillated over a 3.983 range while bloom-OFF held to 0.085 — 47x — i.e. bloom was not a
    // deterministic function of its input. That non-determinism is the leading explanation for the
    // "spots/blotches, not a smooth glow" defect, and for why the firefly clamp changed nothing.
    //
    // Standard Vulkan validation does NOT check synchronisation, which is why this survived a clean
    // validation run. The pair below mirrors createSceneRenderPass()'s dependencies.
    std::array<VkSubpassDependency, 2> dependencies{};

    // WAR: do not start writing the attachment until prior sampling of it has finished.
    dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[0].dstSubpass = 0;
    dependencies[0].srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[0].srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[0].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    // RAW: make this pass's writes available and visible to the NEXT pass's sampler. This is the
    // one that was missing.
    dependencies[1].srcSubpass = 0;
    dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
    dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    dependencies[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
    dependencies[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    dependencies[1].dependencyFlags = VK_DEPENDENCY_BY_REGION_BIT;

    VkRenderPassCreateInfo renderPassInfo{};
    renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    renderPassInfo.attachmentCount = 1;
    renderPassInfo.pAttachments = &colorAttachment;
    renderPassInfo.subpassCount = 1;
    renderPassInfo.pSubpasses = &subpass;
    renderPassInfo.dependencyCount = static_cast<uint32_t>(dependencies.size());
    renderPassInfo.pDependencies = dependencies.data();

    if (vkCreateRenderPass(device->getDevice(), &renderPassInfo, nullptr, &blurRenderPass) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool PostProcessor::createBlurFramebuffers(uint32_t width, uint32_t height) {
    (void)width; (void)height;   // each level carries its own size
    auto make = [&](BloomLevel& lv) {
        VkFramebufferCreateInfo framebufferInfo{};
        framebufferInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        framebufferInfo.renderPass = blurRenderPass;
        framebufferInfo.attachmentCount = 1;
        framebufferInfo.pAttachments = &lv.view;
        framebufferInfo.width = lv.w;
        framebufferInfo.height = lv.h;
        framebufferInfo.layers = 1;
        return vkCreateFramebuffer(device->getDevice(), &framebufferInfo, nullptr, &lv.framebuffer) == VK_SUCCESS;
    };
    for (auto& lv : bloomDown) if (!make(lv)) return false;
    for (auto& lv : bloomUp) if (!make(lv)) return false;
    return make(bloomStreak);
}

bool PostProcessor::createBlurDescriptorSetLayout() {
    // binding 0: the source (or, when upsampling, the level below). binding 1: this level's
    // downsample, read only by the upsample; the downsample sets bind their source there again.
    std::array<VkDescriptorSetLayoutBinding, 2> bindings{};
    for (uint32_t b = 0; b < 2; ++b) {
        bindings[b].binding = b;
        bindings[b].descriptorCount = 1;
        bindings[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        bindings[b].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }

    VkDescriptorSetLayoutCreateInfo layoutInfo{};
    layoutInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    layoutInfo.bindingCount = static_cast<uint32_t>(bindings.size());
    layoutInfo.pBindings = bindings.data();

    if (vkCreateDescriptorSetLayout(device->getDevice(), &layoutInfo, nullptr, &blurDescriptorSetLayout) != VK_SUCCESS) {
        return false;
    }
    return true;
}

bool PostProcessor::createBlurPipeline() {
    auto vertShaderCode = Utils::readFile(Core::AssetManager::instance().resolveShader("post_process.vert.spv"));
    auto fragShaderCode = Utils::readFile(Core::AssetManager::instance().resolveShader("bloom.frag.spv"));

    VkShaderModule vertShaderModule = createShaderModule(device->getDevice(), vertShaderCode);
    VkShaderModule fragShaderModule = createShaderModule(device->getDevice(), fragShaderCode);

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

    VkPipelineVertexInputStateCreateInfo vertexInputInfo{};
    vertexInputInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    inputAssembly.primitiveRestartEnable = VK_FALSE;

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
    rasterizer.cullMode = VK_CULL_MODE_NONE;
    rasterizer.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rasterizer.depthBiasEnable = VK_FALSE;

    VkPipelineMultisampleStateCreateInfo multisampling{};
    multisampling.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisampling.sampleShadingEnable = VK_FALSE;
    multisampling.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable = VK_FALSE;
    depthStencil.depthWriteEnable = VK_FALSE;

    VkPipelineColorBlendAttachmentState colorBlendAttachment{};
    colorBlendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    colorBlendAttachment.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlending{};
    colorBlending.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlending.logicOpEnable = VK_FALSE;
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

    // Must match the BloomPush block in bloom.frag.
    VkPushConstantRange pushConstantRange{};
    pushConstantRange.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    pushConstantRange.offset = 0;
    pushConstantRange.size = sizeof(BloomPush);

    VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
    pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pipelineLayoutInfo.setLayoutCount = 1;
    pipelineLayoutInfo.pSetLayouts = &blurDescriptorSetLayout;
    pipelineLayoutInfo.pushConstantRangeCount = 1;
    pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

    if (vkCreatePipelineLayout(device->getDevice(), &pipelineLayoutInfo, nullptr, &blurPipelineLayout) != VK_SUCCESS) {
        return false;
    }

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
    pipelineInfo.layout = blurPipelineLayout;
    pipelineInfo.renderPass = blurRenderPass;
    pipelineInfo.subpass = 0;

    if (vkCreateGraphicsPipelines(device->getDevice(), VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &blurPipeline) != VK_SUCCESS) {
        return false;
    }

    vkDestroyShaderModule(device->getDevice(), vertShaderModule, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragShaderModule, nullptr);

    return true;
}

bool PostProcessor::createBlurDescriptorSets() {
    std::vector<VkDescriptorSetLayout> layouts(kBloomLevels, blurDescriptorSetLayout);
    VkDescriptorSetAllocateInfo allocInfo{};
    allocInfo.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    allocInfo.descriptorPool = descriptorPool;
    allocInfo.pSetLayouts = layouts.data();
    allocInfo.descriptorSetCount = kBloomLevels;
    if (vkAllocateDescriptorSets(device->getDevice(), &allocInfo, bloomDownSets.data()) != VK_SUCCESS) return false;
    allocInfo.descriptorSetCount = kBloomLevels - 1;
    if (vkAllocateDescriptorSets(device->getDevice(), &allocInfo, bloomUpSets.data()) != VK_SUCCESS) return false;
    allocInfo.descriptorSetCount = 1;
    return vkAllocateDescriptorSets(device->getDevice(), &allocInfo, &bloomStreakSet) == VK_SUCCESS;
}

void PostProcessor::updateBlurDescriptorSets() {
    auto write = [&](VkDescriptorSet set, VkImageView v0, VkImageView v1) {
        std::array<VkDescriptorImageInfo, 2> info{};
        info[0] = {offscreenSampler, v0, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        info[1] = {offscreenSampler, v1, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        std::array<VkWriteDescriptorSet, 2> w{};
        for (uint32_t b = 0; b < 2; ++b) {
            w[b].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            w[b].dstSet = set;
            w[b].dstBinding = b;
            w[b].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            w[b].descriptorCount = 1;
            w[b].pImageInfo = &info[b];
        }
        vkUpdateDescriptorSets(device->getDevice(), 2, w.data(), 0, nullptr);
    };
    // Downsample i reads the scene (i == 0) or level i-1.
    for (uint32_t i = 0; i < kBloomLevels; ++i) {
        VkImageView src = (i == 0) ? offscreenImageView : bloomDown[i - 1].view;
        write(bloomDownSets[i], src, src);
    }
    // Upsample i reads the level below (the smallest downsample, or the upsample under it) and
    // this level's downsample.
    for (uint32_t i = 0; i + 1 < kBloomLevels; ++i) {
        VkImageView below = (i + 2 == kBloomLevels) ? bloomDown[i + 1].view : bloomUp[i + 1].view;
        write(bloomUpSets[i], below, bloomDown[i].view);
    }
    write(bloomStreakSet, bloomUp[0].view, bloomUp[0].view);
}

void PostProcessor::renderBloom(VkCommandBuffer commandBuffer) {
    // The scene image is SHADER_READ_ONLY here and the prefilter samples it directly. Every level
    // is written once and then only read, and blurRenderPass's dependencies order each write
    // before the read that follows it.
    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, blurPipeline);

    const float exposureRel = (m_gradeExposure > 0.0f) ? m_gradeExposure : 1.0f;
    auto pass = [&](BloomLevel& dst, VkDescriptorSet set, const BloomPush& bp) {
        VkRenderPassBeginInfo renderPassInfo{};
        renderPassInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        renderPassInfo.renderPass = blurRenderPass;
        renderPassInfo.framebuffer = dst.framebuffer;
        renderPassInfo.renderArea.offset = {0, 0};
        renderPassInfo.renderArea.extent = {dst.w, dst.h};
        VkClearValue clearValue = {{{0.0f, 0.0f, 0.0f, 0.0f}}};
        renderPassInfo.clearValueCount = 1;
        renderPassInfo.pClearValues = &clearValue;
        vkCmdBeginRenderPass(commandBuffer, &renderPassInfo, VK_SUBPASS_CONTENTS_INLINE);

        VkViewport viewport{0.0f, 0.0f, (float)dst.w, (float)dst.h, 0.0f, 1.0f};
        vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
        VkRect2D scissor{{0, 0}, {dst.w, dst.h}};
        vkCmdSetScissor(commandBuffer, 0, 1, &scissor);

        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, blurPipelineLayout, 0, 1, &set, 0, nullptr);
        vkCmdPushConstants(commandBuffer, blurPipelineLayout, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(bp), &bp);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        vkCmdEndRenderPass(commandBuffer);
    };

    // The knobs are authored in post-exposure units; the scene image is physical radiance.
    BloomPush bp{};
    bp.threshold = m_bloomThreshold / exposureRel;
    bp.knee      = m_bloomKnee / exposureRel;
    bp.ceiling   = m_bloomClampMul / exposureRel;
    bp.meterCap  = 64.0f / exposureRel;      // the reference's cap, in its exposure-1 units
    bp.radius    = m_bloomRadiusScale;

    for (uint32_t i = 0; i < kBloomLevels; ++i) {
        bp.mode = (i == 0) ? 0 : 1;
        pass(bloomDown[i], (i == 0 && m_resolvedTarget >= 0) ? bloomTaaSets[m_resolvedTarget] : bloomDownSets[i], bp);
    }
    if (m_meterLuminance) {
        BloomLevel& last = bloomDown[kBloomLevels - 1];
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(last.w) * last.h * 8;   // RGBA16F
        if (meterBuffer == VK_NULL_HANDLE) {
            device->createBuffer(kMeterBufferBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                 meterBuffer, meterMemory);
            vkMapMemory(device->getDevice(), meterMemory, 0, kMeterBufferBytes, 0, &meterMapped);
        }
        if (meterMapped && bytes <= kMeterBufferBytes) {
            const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            insertImageMemoryBarrier(commandBuffer, last.image,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, range);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {last.w, last.h, 1};
            vkCmdCopyImageToBuffer(commandBuffer, last.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                   meterBuffer, 1, &region);
            insertImageMemoryBarrier(commandBuffer, last.image,
                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_SHADER_READ_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, range);
            m_meterW = last.w; m_meterH = last.h;
            ++m_meterFramesRecorded;
        }
    }

    // Metering needs only the downsample chain.
    if (m_bloomIntensity <= 0.0f) return;
    bp.mode = 2;
    for (int i = static_cast<int>(kBloomLevels) - 2; i >= 0; --i)
        pass(bloomUp[i], bloomUpSets[i], bp);
    bp.mode = 3;
    pass(bloomStreak, bloomStreakSet, bp);
}

// =============================================================================
// SSAO Resources / Pipeline / Render
// =============================================================================

bool PostProcessor::createSSAOResources() {
    VkDevice vkDevice = device->getDevice();

    // R8_UNORM occlusion image (SSAO output)
    device->createImage(width, height, VK_FORMAT_R8_UNORM, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, ssaoImage, ssaoImageMemory);
    ssaoImageView = device->createImageView(ssaoImage, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);

    // R8_UNORM blur output image
    device->createImage(width, height, VK_FORMAT_R8_UNORM, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, ssaoBlurImage, ssaoBlurImageMemory);
    ssaoBlurImageView = device->createImageView(ssaoBlurImage, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);

    // Nearest sampler for SSAO and depth
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_NEAREST; si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxAnisotropy = 1.0f; si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    si.maxLod = 1.0f;
    if (vkCreateSampler(vkDevice, &si, nullptr, &ssaoSampler) != VK_SUCCESS) return false;
    // depthSampler is owned by createOffscreenResources() (the water pass needs it whether or not
    // SSAO runs, and SSAO is off by default). Only create it here if that somehow hasn't run.
    if (depthSampler == VK_NULL_HANDLE &&
        vkCreateSampler(vkDevice, &si, nullptr, &depthSampler) != VK_SUCCESS) return false;

    // Framebuffers
    auto makeFB = [&](VkImageView view, VkFramebuffer& fb) -> bool {
        VkFramebufferCreateInfo fbi{};
        fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fbi.renderPass = ssaoRenderPass;
        fbi.attachmentCount = 1; fbi.pAttachments = &view;
        fbi.width = width; fbi.height = height; fbi.layers = 1;
        return vkCreateFramebuffer(vkDevice, &fbi, nullptr, &fb) == VK_SUCCESS;
    };
    if (!makeFB(ssaoImageView, ssaoFramebuffer)) return false;
    if (!makeFB(ssaoBlurImageView, ssaoBlurFramebuffer)) return false;

    // Now that samplers exist, write the deferred SSAO descriptors
    updateSSAODescriptors();
    return true;
}

bool PostProcessor::createSSAORenderPass() {
    VkAttachmentDescription att{};
    att.format = VK_FORMAT_R8_UNORM;
    att.samples = VK_SAMPLE_COUNT_1_BIT;
    att.loadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
    att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    att.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att.finalLayout   = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentReference ref{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1; sp.pColorAttachments = &ref;

    std::array<VkSubpassDependency, 2> deps{};
    deps[0] = { VK_SUBPASS_EXTERNAL, 0,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_ACCESS_SHADER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_DEPENDENCY_BY_REGION_BIT };
    deps[1] = { 0, VK_SUBPASS_EXTERNAL,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT };

    VkRenderPassCreateInfo rpi{};
    rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpi.attachmentCount = 1; rpi.pAttachments = &att;
    rpi.subpassCount = 1;   rpi.pSubpasses = &sp;
    rpi.dependencyCount = 2; rpi.pDependencies = deps.data();
    return vkCreateRenderPass(device->getDevice(), &rpi, nullptr, &ssaoRenderPass) == VK_SUCCESS;
}

static bool makeFullscreenPipeline(VkDevice vkDevice,
    VkRenderPass renderPass, VkDescriptorSetLayout descLayout,
    VkShaderModule vertMod, VkShaderModule fragMod,
    uint32_t pushConstantSize,
    VkPipelineLayout& outLayout, VkPipeline& outPipeline)
{
    VkPushConstantRange pcr{};
    pcr.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    pcr.size = pushConstantSize;

    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1; pli.pSetLayouts = &descLayout;
    if (pushConstantSize > 0) { pli.pushConstantRangeCount = 1; pli.pPushConstantRanges = &pcr; }
    if (vkCreatePipelineLayout(vkDevice, &pli, nullptr, &outLayout) != VK_SUCCESS) return false;

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vertMod, "main", nullptr };
    stages[1] = { VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, fragMod, "main", nullptr };

    VkPipelineVertexInputStateCreateInfo vi{ VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO };
    VkPipelineInputAssemblyStateCreateInfo ia{ VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO };
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{ VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO };
    vps.viewportCount = 1; vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{ VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO };
    rs.polygonMode = VK_POLYGON_MODE_FILL; rs.lineWidth = 1.0f; rs.cullMode = VK_CULL_MODE_NONE;
    VkPipelineMultisampleStateCreateInfo ms{ VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO };
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds{ VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO };
    ds.depthTestEnable = VK_FALSE; ds.depthWriteEnable = VK_FALSE;
    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT;
    VkPipelineColorBlendStateCreateInfo cb{ VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO };
    cb.attachmentCount = 1; cb.pAttachments = &cba;
    std::vector<VkDynamicState> dyn = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dynState{ VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO };
    dynState.dynamicStateCount = static_cast<uint32_t>(dyn.size()); dynState.pDynamicStates = dyn.data();

    VkGraphicsPipelineCreateInfo gpi{ VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO };
    gpi.stageCount = 2; gpi.pStages = stages;
    gpi.pVertexInputState = &vi; gpi.pInputAssemblyState = &ia;
    gpi.pViewportState = &vps; gpi.pRasterizationState = &rs;
    gpi.pMultisampleState = &ms; gpi.pDepthStencilState = &ds;
    gpi.pColorBlendState = &cb; gpi.pDynamicState = &dynState;
    gpi.layout = outLayout; gpi.renderPass = renderPass;
    return vkCreateGraphicsPipelines(vkDevice, VK_NULL_HANDLE, 1, &gpi, nullptr, &outPipeline) == VK_SUCCESS;
}

bool PostProcessor::createSSAOPipeline() {
    auto vertCode = Utils::readFile(Core::AssetManager::instance().resolveShader("post_process.vert.spv"));
    auto fragCode = Utils::readFile(Core::AssetManager::instance().resolveShader("ssao.frag.spv"));
    if (vertCode.empty() || fragCode.empty()) { LOG_ERROR("PostProcessor", "Failed to load SSAO shaders"); return false; }
    VkShaderModule vertMod = createShaderModule(device->getDevice(), vertCode);
    VkShaderModule fragMod = createShaderModule(device->getDevice(), fragCode);
    // proj(64) + invProj(64) + noiseScale(8) + radius(4) + bias(4) = 144 bytes
    bool ok = makeFullscreenPipeline(device->getDevice(), ssaoRenderPass, ssaoDescriptorSetLayout,
        vertMod, fragMod, 144, ssaoPipelineLayout, ssaoPipeline);
    vkDestroyShaderModule(device->getDevice(), vertMod, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragMod, nullptr);
    return ok;
}

bool PostProcessor::createSSAOBlurPipeline() {
    auto vertCode = Utils::readFile(Core::AssetManager::instance().resolveShader("post_process.vert.spv"));
    auto fragCode = Utils::readFile(Core::AssetManager::instance().resolveShader("ssao_blur.frag.spv"));
    if (vertCode.empty() || fragCode.empty()) { LOG_ERROR("PostProcessor", "Failed to load SSAO blur shaders"); return false; }
    VkShaderModule vertMod = createShaderModule(device->getDevice(), vertCode);
    VkShaderModule fragMod = createShaderModule(device->getDevice(), fragCode);
    bool ok = makeFullscreenPipeline(device->getDevice(), ssaoRenderPass, ssaoBlurDescriptorSetLayout,
        vertMod, fragMod, 0, ssaoBlurPipelineLayout, ssaoBlurPipeline);
    vkDestroyShaderModule(device->getDevice(), vertMod, nullptr);
    vkDestroyShaderModule(device->getDevice(), fragMod, nullptr);
    return ok;
}

bool PostProcessor::createSSAODescriptors() {
    VkDevice vkDevice = device->getDevice();
    VkDescriptorSetLayoutBinding b{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
    VkDescriptorSetLayoutCreateInfo dli{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &b };
    if (vkCreateDescriptorSetLayout(vkDevice, &dli, nullptr, &ssaoDescriptorSetLayout) != VK_SUCCESS) return false;

    VkDescriptorSetAllocateInfo alloc{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descriptorPool, 1, &ssaoDescriptorSetLayout };
    if (vkAllocateDescriptorSets(vkDevice, &alloc, &ssaoDescriptorSet) != VK_SUCCESS) return false;
    // Descriptor write deferred to updateSSAODescriptors() after samplers are created
    return true;
}

bool PostProcessor::createSSAOBlurDescriptors() {
    VkDevice vkDevice = device->getDevice();
    VkDescriptorSetLayoutBinding b{ 0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr };
    VkDescriptorSetLayoutCreateInfo dli{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO, nullptr, 0, 1, &b };
    if (vkCreateDescriptorSetLayout(vkDevice, &dli, nullptr, &ssaoBlurDescriptorSetLayout) != VK_SUCCESS) return false;

    VkDescriptorSetAllocateInfo alloc{ VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, descriptorPool, 1, &ssaoBlurDescriptorSetLayout };
    if (vkAllocateDescriptorSets(vkDevice, &alloc, &ssaoBlurDescriptorSet) != VK_SUCCESS) return false;
    // Descriptor write deferred to updateSSAODescriptors() after samplers are created
    return true;
}

void PostProcessor::updateSSAODescriptors() {
    VkDevice vkDevice = device->getDevice();
    if (ssaoDescriptorSet != VK_NULL_HANDLE && depthSampler != VK_NULL_HANDLE && depthImageView != VK_NULL_HANDLE) {
        VkDescriptorImageInfo di{ depthSampler, depthImageView, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ssaoDescriptorSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di, nullptr, nullptr };
        vkUpdateDescriptorSets(vkDevice, 1, &w, 0, nullptr);
    }
    if (ssaoBlurDescriptorSet != VK_NULL_HANDLE && ssaoSampler != VK_NULL_HANDLE && ssaoImageView != VK_NULL_HANDLE) {
        VkDescriptorImageInfo di{ ssaoSampler, ssaoImageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
        VkWriteDescriptorSet w{ VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, ssaoBlurDescriptorSet, 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &di, nullptr, nullptr };
        vkUpdateDescriptorSets(vkDevice, 1, &w, 0, nullptr);
    }
}

// Size-DEPENDENT SSAO resources only (images, views, framebuffers, samplers). These are
// the only things that must be recreated on a window resize. The SSAO render pass,
// descriptor set layouts, descriptor sets and pipelines are size-INDEPENDENT and are
// deliberately NOT touched here — destroying them on resize (then never recreating them)
// is what crashed the engine on the second resize (updateSSAODescriptors() then wrote to
// descriptor sets whose layout had been freed). They live until shutdown.
void PostProcessor::cleanupSSAOSizedResources() {
    VkDevice vkDevice = device->getDevice();
    auto destroy = [&](auto& h, auto fn) { if (h != VK_NULL_HANDLE) { fn(vkDevice, h, nullptr); h = VK_NULL_HANDLE; } };
    destroy(ssaoBlurFramebuffer,       vkDestroyFramebuffer);
    destroy(ssaoFramebuffer,           vkDestroyFramebuffer);
    destroy(ssaoBlurImageView,         vkDestroyImageView);
    if (ssaoBlurImage != VK_NULL_HANDLE) { vkDestroyImage(vkDevice, ssaoBlurImage, nullptr); ssaoBlurImage = VK_NULL_HANDLE; }
    if (ssaoBlurImageMemory != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, ssaoBlurImageMemory, nullptr); ssaoBlurImageMemory = VK_NULL_HANDLE; }
    destroy(ssaoImageView,             vkDestroyImageView);
    if (ssaoImage != VK_NULL_HANDLE) { vkDestroyImage(vkDevice, ssaoImage, nullptr); ssaoImage = VK_NULL_HANDLE; }
    if (ssaoImageMemory != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, ssaoImageMemory, nullptr); ssaoImageMemory = VK_NULL_HANDLE; }
    destroy(ssaoSampler,               vkDestroySampler);
    // depthSampler is NOT destroyed here — it is owned by the offscreen resources (the water pass
    // samples scene depth every frame, independent of SSAO, which is off by default). Destroying
    // it on an SSAO resize would leave the water pass sampling a dead handle.
}

// Full SSAO teardown — shutdown path only. Releases the size-independent objects (render
// pass, descriptor set layouts, pipelines) and then the size-dependent ones. Never call
// this on resize; use cleanupSSAOSizedResources() there.
void PostProcessor::cleanupSSAOResources() {
    VkDevice vkDevice = device->getDevice();
    auto destroy = [&](auto& h, auto fn) { if (h != VK_NULL_HANDLE) { fn(vkDevice, h, nullptr); h = VK_NULL_HANDLE; } };
    destroy(ssaoBlurPipeline,          vkDestroyPipeline);
    destroy(ssaoBlurPipelineLayout,    vkDestroyPipelineLayout);
    destroy(ssaoBlurDescriptorSetLayout, vkDestroyDescriptorSetLayout);
    destroy(ssaoPipeline,              vkDestroyPipeline);
    destroy(ssaoPipelineLayout,        vkDestroyPipelineLayout);
    destroy(ssaoDescriptorSetLayout,   vkDestroyDescriptorSetLayout);
    destroy(ssaoRenderPass,            vkDestroyRenderPass);
    cleanupSSAOSizedResources();
}

void PostProcessor::renderSSAO(VkCommandBuffer commandBuffer, const glm::mat4& proj) {
    if (!ssaoEnabled || ssaoPipeline == VK_NULL_HANDLE) return;

    struct SSAOPushConst {
        glm::mat4 proj;
        glm::mat4 invProj;
        glm::vec2 noiseScale;
        float radius;
        float bias;
    } pc;
    pc.proj = proj;
    pc.invProj = glm::inverse(proj);
    pc.noiseScale = glm::vec2(float(width) / 4.0f, float(height) / 4.0f);
    pc.radius = 1.5f;
    pc.bias   = 0.025f;

    VkClearValue clearVal; clearVal.color = {{1.0f, 0.0f, 0.0f, 0.0f}};
    VkViewport vp{0, 0, (float)width, (float)height, 0.0f, 1.0f};
    VkRect2D sc{{0,0},{width,height}};

    auto runPass = [&](VkFramebuffer fb, VkPipeline pip, VkPipelineLayout layout,
                        VkDescriptorSet ds, bool pushPC) {
        VkRenderPassBeginInfo rpi{};
        rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpi.renderPass = ssaoRenderPass;
        rpi.framebuffer = fb;
        rpi.renderArea.extent = {width, height};
        rpi.clearValueCount = 1; rpi.pClearValues = &clearVal;
        vkCmdBeginRenderPass(commandBuffer, &rpi, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pip);
        vkCmdSetViewport(commandBuffer, 0, 1, &vp);
        vkCmdSetScissor(commandBuffer, 0, 1, &sc);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 1, &ds, 0, nullptr);
        if (pushPC) vkCmdPushConstants(commandBuffer, layout,
            VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(pc), &pc);
        vkCmdDraw(commandBuffer, 3, 1, 0, 0);
        vkCmdEndRenderPass(commandBuffer);
    };

    // Pass 1: SSAO → ssaoImage
    runPass(ssaoFramebuffer, ssaoPipeline, ssaoPipelineLayout, ssaoDescriptorSet, true);
    // Pass 2: blur → ssaoBlurImage (which post_process.frag samples)
    runPass(ssaoBlurFramebuffer, ssaoBlurPipeline, ssaoBlurPipelineLayout, ssaoBlurDescriptorSet, false);
}

// =============================================================================
// OIT (Weighted Blended Order-Independent Transparency) Resources
// =============================================================================

bool PostProcessor::createOITRenderPass() {
    // Attachment 0: accum (RGBA16F), cleared to (0,0,0,0), additive blend
    VkAttachmentDescription accumAtt{};
    accumAtt.format = VK_FORMAT_R16G16B16A16_SFLOAT;
    accumAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    accumAtt.loadOp  = VK_ATTACHMENT_LOAD_OP_CLEAR;
    accumAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    accumAtt.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    accumAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    // initialLayout=UNDEFINED: we always CLEAR these attachments at render pass start
    // (loadOp=CLEAR), so prior content is irrelevant. Using UNDEFINED avoids any
    // layout-mismatch validation error and lets the driver do the transition correctly
    // from whatever state the image is in (UNDEFINED on frame 0, SHADER_READ_ONLY on N+1).
    // finalLayout=SHADER_READ_ONLY_OPTIMAL so post_process.frag can sample them directly.
    accumAtt.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    accumAtt.finalLayout   = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    // Attachment 1: reveal (R8_UNORM), cleared to 1.0, multiplicative blend
    VkAttachmentDescription revealAtt = accumAtt;
    revealAtt.format = VK_FORMAT_R8_UNORM;

    // Attachment 2: depth (read-only from scene pass)
    VkAttachmentDescription depthAtt{};
    depthAtt.format = device->findDepthFormat();  // must match createOffscreenResources depth image format
    depthAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAtt.loadOp  = VK_ATTACHMENT_LOAD_OP_LOAD;   // keep scene depth
    depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAtt.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAtt.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    depthAtt.finalLayout   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

    VkAttachmentReference accumRef{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference revealRef{ 1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference depthRef{ 2, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };

    std::array<VkAttachmentReference, 2> colorRefs = { accumRef, revealRef };

    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 2; sp.pColorAttachments = colorRefs.data();
    sp.pDepthStencilAttachment = &depthRef;

    std::array<VkSubpassDependency, 2> deps{};
    deps[0] = { VK_SUBPASS_EXTERNAL, 0,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
        VK_DEPENDENCY_BY_REGION_BIT };
    deps[1] = { 0, VK_SUBPASS_EXTERNAL,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT };

    std::array<VkAttachmentDescription, 3> atts = { accumAtt, revealAtt, depthAtt };
    VkRenderPassCreateInfo rpi{};
    rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpi.attachmentCount = 3; rpi.pAttachments = atts.data();
    rpi.subpassCount = 1;    rpi.pSubpasses = &sp;
    rpi.dependencyCount = 2; rpi.pDependencies = deps.data();
    return vkCreateRenderPass(device->getDevice(), &rpi, nullptr, &oitRenderPass) == VK_SUCCESS;
}

// ---------------------------------------------------------------------------------------------
// WATER PASS (WaterSystemV3 Phase 1)
//
// Water used to draw inside the scene pass, which meant it could never sample the scene it was
// blending over — no refraction, no depth-based absorption, no soft shoreline. This pass runs
// after the scene pass instead:
//   * color   = the SAME offscreen image, loadOp=LOAD → blending into the finished scene, so the
//               result is identical to before except for what the shader now does;
//   * depth   = the SAME depth image, loadOp=LOAD, bound READ-ONLY. Legal because both water
//               pipelines already run depthWriteEnable=FALSE, and a read-only depth attachment may
//               be depth-tested and sampled by the fragment shader simultaneously. That is the
//               whole trick: scene depth arrives free, with no copy.
// The color attachment still can't be sampled while written, so refraction reads a half-res copy
// taken by captureRefraction() before the pass begins.
// ---------------------------------------------------------------------------------------------
bool PostProcessor::createWaterRenderPass() {
    VkAttachmentDescription colorAtt{};
    colorAtt.format = VK_FORMAT_R16G16B16A16_SFLOAT;   // matches createOffscreenResources
    colorAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    colorAtt.loadOp  = VK_ATTACHMENT_LOAD_OP_LOAD;     // keep the rendered scene; water blends over
    colorAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colorAtt.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colorAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    // The scene pass leaves the color in SHADER_READ_ONLY_OPTIMAL, and captureRefraction() puts it
    // back there after its blit — so that is this pass's initial layout. It must END there too:
    // post_process.frag samples it.
    colorAtt.initialLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    colorAtt.finalLayout   = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;

    VkAttachmentDescription depthAtt{};
    depthAtt.format = device->findDepthFormat();
    depthAtt.samples = VK_SAMPLE_COUNT_1_BIT;
    depthAtt.loadOp  = VK_ATTACHMENT_LOAD_OP_LOAD;     // keep scene depth (tested, never written)
    depthAtt.storeOp = VK_ATTACHMENT_STORE_OP_STORE;   // the OIT pass LOADs it after us
    depthAtt.stencilLoadOp  = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    depthAtt.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depthAtt.initialLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
    depthAtt.finalLayout   = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

    VkAttachmentReference colorRef{ 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
    VkAttachmentReference depthRef{ 1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL };

    VkSubpassDescription sp{};
    sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sp.colorAttachmentCount = 1; sp.pColorAttachments = &colorRef;
    sp.pDepthStencilAttachment = &depthRef;

    std::array<VkSubpassDependency, 2> deps{};
    // Wait for the scene pass's color writes AND captureRefraction()'s transfer read before we
    // start writing color; wait for depth writes before we start testing depth.
    deps[0] = { VK_SUBPASS_EXTERNAL, 0,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
            VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
            VK_ACCESS_TRANSFER_READ_BIT,
        // D20b (docs/archive/UnifiedLightingPlan.md): colorAtt.loadOp is LOAD_OP_LOAD, and a loadOp of LOAD
        // is a READ of the attachment -- so COLOR_ATTACHMENT_READ has to be permitted here, not just
        // WRITE. Without it, synchronization validation reported SYNC-HAZARD-READ-AFTER-WRITE 10x
        // per run ("must allow VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT at COLOR_ATTACHMENT_OUTPUT").
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
            VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT,
        VK_DEPENDENCY_BY_REGION_BIT };
    // Our color writes must be visible to the later samplers (post-process / OIT resolve).
    deps[1] = { 0, VK_SUBPASS_EXTERNAL,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
        VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT, VK_DEPENDENCY_BY_REGION_BIT };

    std::array<VkAttachmentDescription, 2> atts = { colorAtt, depthAtt };
    VkRenderPassCreateInfo rpi{};
    rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    rpi.attachmentCount = 2; rpi.pAttachments = atts.data();
    rpi.subpassCount = 1;    rpi.pSubpasses = &sp;
    rpi.dependencyCount = 2; rpi.pDependencies = deps.data();
    return vkCreateRenderPass(device->getDevice(), &rpi, nullptr, &waterRenderPass) == VK_SUCCESS;
}

bool PostProcessor::createWaterResources() {
    VkDevice vkDevice = device->getDevice();

    // Half-res refraction snapshot. ⚑GROUND: refraction is a normal-perturbed, inherently blurry
    // lookup, so half-res detail is not perceptible, and it quarters the per-frame blit
    // (1920x1080 RGBA16F = 16.6 MB → 4.2 MB). Full-res is the fallback if shoreline artifacts show.
    refractionWidth  = std::max(1u, width  / 2);
    refractionHeight = std::max(1u, height / 2);
    device->createImage(refractionWidth, refractionHeight, VK_FORMAT_R16G16B16A16_SFLOAT,
        VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, refractionImage, refractionImageMemory);
    refractionImageView = device->createImageView(refractionImage, VK_FORMAT_R16G16B16A16_SFLOAT,
                                                  VK_IMAGE_ASPECT_COLOR_BIT);

    // Framebuffer over the EXISTING scene color + depth views (no images of its own).
    std::array<VkImageView, 2> views = { offscreenImageView, depthImageView };
    VkFramebufferCreateInfo fbi{};
    fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbi.renderPass = waterRenderPass;
    fbi.attachmentCount = 2; fbi.pAttachments = views.data();
    fbi.width = width; fbi.height = height; fbi.layers = 1;
    if (vkCreateFramebuffer(vkDevice, &fbi, nullptr, &waterFramebuffer) != VK_SUCCESS) {
        LOG_ERROR("PostProcessor", "createWaterResources: vkCreateFramebuffer FAILED");
        return false;
    }
    return true;
}

void PostProcessor::cleanupWaterSizedResources() {
    VkDevice vkDevice = device->getDevice();
    auto destroy = [&](auto& h, auto fn) { if (h != VK_NULL_HANDLE) { fn(vkDevice, h, nullptr); h = VK_NULL_HANDLE; } };
    destroy(waterFramebuffer,   vkDestroyFramebuffer);
    destroy(refractionImageView, vkDestroyImageView);
    if (refractionImage != VK_NULL_HANDLE) { vkDestroyImage(vkDevice, refractionImage, nullptr); refractionImage = VK_NULL_HANDLE; }
    if (refractionImageMemory != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, refractionImageMemory, nullptr); refractionImageMemory = VK_NULL_HANDLE; }
}

void PostProcessor::captureRefraction(VkCommandBuffer commandBuffer) {
    if (refractionImage == VK_NULL_HANDLE) return;

    auto barrier = [&](VkImage image, VkImageLayout oldL, VkImageLayout newL,
                       VkAccessFlags srcA, VkAccessFlags dstA,
                       VkPipelineStageFlags srcS, VkPipelineStageFlags dstS) {
        VkImageMemoryBarrier b{};
        b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        b.oldLayout = oldL; b.newLayout = newL;
        b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        b.srcAccessMask = srcA; b.dstAccessMask = dstA;
        vkCmdPipelineBarrier(commandBuffer, srcS, dstS, 0, 0, nullptr, 0, nullptr, 1, &b);
    };

    // Scene color: SHADER_READ_ONLY (scene pass finalLayout) → TRANSFER_SRC.
    barrier(offscreenImage, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
            VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
    // Refraction target: whatever it held is discarded (UNDEFINED) — we overwrite every texel.
    barrier(refractionImage, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            0, VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);

    VkImageBlit blit{};
    blit.srcSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    blit.srcOffsets[0] = { 0, 0, 0 };
    blit.srcOffsets[1] = { static_cast<int32_t>(width), static_cast<int32_t>(height), 1 };
    blit.dstSubresource = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1 };
    blit.dstOffsets[0] = { 0, 0, 0 };
    blit.dstOffsets[1] = { static_cast<int32_t>(refractionWidth), static_cast<int32_t>(refractionHeight), 1 };
    vkCmdBlitImage(commandBuffer,
                   offscreenImage,  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                   refractionImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   1, &blit, VK_FILTER_LINEAR);

    // Refraction → sampled by the water shaders.
    barrier(refractionImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
    // Scene color back to the layout the water render pass declares as its initialLayout.
    barrier(offscreenImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
            VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
}

void PostProcessor::beginWaterRenderPass(VkCommandBuffer commandBuffer) {
    if (waterRenderPass == VK_NULL_HANDLE || waterFramebuffer == VK_NULL_HANDLE) return;
    VkRenderPassBeginInfo rp{};
    rp.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rp.renderPass = waterRenderPass;
    rp.framebuffer = waterFramebuffer;
    rp.renderArea.offset = {0, 0};
    rp.renderArea.extent = {width, height};
    rp.clearValueCount = 0;   // both attachments LOAD — nothing is cleared
    rp.pClearValues = nullptr;
    vkCmdBeginRenderPass(commandBuffer, &rp, VK_SUBPASS_CONTENTS_INLINE);
    setPassViewport(commandBuffer, width, height);
}

void PostProcessor::endWaterRenderPass(VkCommandBuffer commandBuffer) {
    if (waterRenderPass == VK_NULL_HANDLE || waterFramebuffer == VK_NULL_HANDLE) return;
    vkCmdEndRenderPass(commandBuffer);
}

bool PostProcessor::createOITResources() {
    VkDevice vkDevice = device->getDevice();

    // Accum image: RGBA16F
    device->createImage(width, height, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, oitAccumImage, oitAccumImageMemory);
    oitAccumImageView = device->createImageView(oitAccumImage, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT);

    // Reveal image: R8_UNORM
    device->createImage(width, height, VK_FORMAT_R8_UNORM, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, oitRevealImage, oitRevealImageMemory);
    oitRevealImageView = device->createImageView(oitRevealImage, VK_FORMAT_R8_UNORM, VK_IMAGE_ASPECT_COLOR_BIT);

    // Nearest sampler
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_NEAREST; si.minFilter = VK_FILTER_NEAREST;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxAnisotropy = 1.0f; si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE;
    si.maxLod = 1.0f;
    if (vkCreateSampler(vkDevice, &si, nullptr, &oitSampler) != VK_SUCCESS) return false;

    // Framebuffer: [oitAccumView, oitRevealView, depthImageView]
    std::array<VkImageView, 3> views = { oitAccumImageView, oitRevealImageView, depthImageView };
    VkFramebufferCreateInfo fbi{};
    fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbi.renderPass = oitRenderPass;
    fbi.attachmentCount = 3; fbi.pAttachments = views.data();
    fbi.width = width; fbi.height = height; fbi.layers = 1;
    if (vkCreateFramebuffer(vkDevice, &fbi, nullptr, &oitFramebuffer) != VK_SUCCESS) {
        LOG_ERROR("PostProcessor", "createOITResources: vkCreateFramebuffer FAILED");
        return false;
    }
    // No seed barrier needed: initialLayout=UNDEFINED in createOITRenderPass() means
    // the driver discards prior content and clears (loadOp=CLEAR) on every frame.
    return true;
}

void PostProcessor::cleanupOITResources() {
    VkDevice vkDevice = device->getDevice();
    auto destroyFn = [&](auto& h, auto fn) { if (h != VK_NULL_HANDLE) { fn(vkDevice, h, nullptr); h = VK_NULL_HANDLE; } };
    destroyFn(oitFramebuffer,    vkDestroyFramebuffer);
    destroyFn(oitRenderPass,     vkDestroyRenderPass);
    destroyFn(oitRevealImageView, vkDestroyImageView);
    if (oitRevealImage != VK_NULL_HANDLE) { vkDestroyImage(vkDevice, oitRevealImage, nullptr); oitRevealImage = VK_NULL_HANDLE; }
    if (oitRevealImageMemory != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, oitRevealImageMemory, nullptr); oitRevealImageMemory = VK_NULL_HANDLE; }
    destroyFn(oitAccumImageView,  vkDestroyImageView);
    if (oitAccumImage != VK_NULL_HANDLE) { vkDestroyImage(vkDevice, oitAccumImage, nullptr); oitAccumImage = VK_NULL_HANDLE; }
    if (oitAccumImageMemory != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, oitAccumImageMemory, nullptr); oitAccumImageMemory = VK_NULL_HANDLE; }
    destroyFn(oitSampler,        vkDestroySampler);
}

void PostProcessor::beginOITRenderPass(VkCommandBuffer commandBuffer) {
    std::array<VkClearValue, 3> clearValues{};
    clearValues[0].color = {{ 0.0f, 0.0f, 0.0f, 0.0f }};  // accum: zero
    clearValues[1].color = {{ 1.0f, 0.0f, 0.0f, 0.0f }};  // reveal: 1.0 (nothing transparent yet)
    clearValues[2].depthStencil = {Graphics::DepthConvention::kSceneDepthClear, 0};              // depth (not cleared, but value required)

    VkRenderPassBeginInfo rpi{};
    rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpi.renderPass  = oitRenderPass;
    rpi.framebuffer = oitFramebuffer;
    rpi.renderArea.extent = { width, height };
    rpi.clearValueCount = 3;
    rpi.pClearValues    = clearValues.data();
    vkCmdBeginRenderPass(commandBuffer, &rpi, VK_SUBPASS_CONTENTS_INLINE);
    setPassViewport(commandBuffer, width, height);

    VkViewport viewport{ 0, 0, (float)width, (float)height, 0.0f, 1.0f };
    VkRect2D scissor{ {0, 0}, {width, height} };
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
}

void PostProcessor::endOITRenderPass(VkCommandBuffer commandBuffer) {
    vkCmdEndRenderPass(commandBuffer);
}

bool PostProcessor::createReflectionResources() {
    VkDevice vkDevice = device->getDevice();
    VkFormat depthFormat = device->findDepthFormat();

    // RGBA16F color image for reflected scene
    device->createImage(width, height, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, reflectionImage, reflectionImageMemory);
    reflectionImageView = device->createImageView(reflectionImage, VK_FORMAT_R16G16B16A16_SFLOAT, VK_IMAGE_ASPECT_COLOR_BIT);

    // Depth image for reflection pass (needs SAMPLED_BIT so sceneRenderPass's READ_ONLY_OPTIMAL final layout is valid)
    device->createImage(width, height, depthFormat, VK_IMAGE_TILING_OPTIMAL,
        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, reflectionDepthImage, reflectionDepthMemory);
    reflectionDepthView = device->createImageView(reflectionDepthImage, depthFormat, VK_IMAGE_ASPECT_DEPTH_BIT);

    // Sampler for the reflection image (linear filter for smooth sampling)
    VkSamplerCreateInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    si.magFilter = VK_FILTER_LINEAR;
    si.minFilter = VK_FILTER_LINEAR;
    si.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    si.maxAnisotropy = 1.0f;
    si.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    si.maxLod = 1.0f;
    if (vkCreateSampler(vkDevice, &si, nullptr, &reflectionSampler) != VK_SUCCESS) return false;

    // Framebuffer using the existing sceneRenderPass (same format as scene pass)
    std::array<VkImageView, 2> views = { reflectionImageView, reflectionDepthView };
    VkFramebufferCreateInfo fbi{};
    fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    fbi.renderPass = sceneRenderPass;
    fbi.attachmentCount = static_cast<uint32_t>(views.size());
    fbi.pAttachments = views.data();
    fbi.width = width;
    fbi.height = height;
    fbi.layers = 1;
    if (vkCreateFramebuffer(vkDevice, &fbi, nullptr, &reflectionFramebuffer) != VK_SUCCESS) return false;

    // Transition reflection color image to SHADER_READ_ONLY_OPTIMAL so it can be sampled
    // safely even before the first reflection render pass runs
    {
        VkCommandBuffer cmd = device->beginSingleTimeCommands();
        VkImageMemoryBarrier barrier{};
        barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = reflectionImage;
        barrier.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        barrier.srcAccessMask = 0;
        barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd,
            VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
            0, 0, nullptr, 0, nullptr, 1, &barrier);
        device->endSingleTimeCommands(cmd);
    }
    return true;
}

void PostProcessor::cleanupReflectionResources() {
    VkDevice vkDevice = device->getDevice();
    auto d = [&](auto& h, auto fn) { if (h != VK_NULL_HANDLE) { fn(vkDevice, h, nullptr); h = VK_NULL_HANDLE; } };
    d(reflectionFramebuffer, vkDestroyFramebuffer);
    d(reflectionSampler,     vkDestroySampler);
    d(reflectionDepthView,   vkDestroyImageView);
    if (reflectionDepthImage  != VK_NULL_HANDLE) { vkDestroyImage(vkDevice, reflectionDepthImage, nullptr);  reflectionDepthImage  = VK_NULL_HANDLE; }
    if (reflectionDepthMemory != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, reflectionDepthMemory, nullptr);   reflectionDepthMemory = VK_NULL_HANDLE; }
    d(reflectionImageView,   vkDestroyImageView);
    if (reflectionImage       != VK_NULL_HANDLE) { vkDestroyImage(vkDevice, reflectionImage, nullptr);       reflectionImage       = VK_NULL_HANDLE; }
    if (reflectionImageMemory != VK_NULL_HANDLE) { vkFreeMemory(vkDevice, reflectionImageMemory, nullptr);   reflectionImageMemory = VK_NULL_HANDLE; }
}

void PostProcessor::beginReflectionRenderPass(VkCommandBuffer commandBuffer) {
    std::array<VkClearValue, 2> clearValues{};
    clearValues[0].color = {{ 0.0f, 0.0f, 0.0f, 1.0f }};
    clearValues[1].depthStencil = {Graphics::DepthConvention::kSceneDepthClear, 0};

    VkRenderPassBeginInfo rpi{};
    rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    rpi.renderPass  = sceneRenderPass;
    rpi.framebuffer = reflectionFramebuffer;
    rpi.renderArea.extent = { width, height };
    rpi.clearValueCount = 2;
    rpi.pClearValues    = clearValues.data();
    vkCmdBeginRenderPass(commandBuffer, &rpi, VK_SUBPASS_CONTENTS_INLINE);
    setPassViewport(commandBuffer, width, height);

    VkViewport viewport{ 0, 0, (float)width, (float)height, 0.0f, 1.0f };
    VkRect2D scissor{ {0, 0}, {width, height} };
    vkCmdSetViewport(commandBuffer, 0, 1, &viewport);
    vkCmdSetScissor(commandBuffer, 0, 1, &scissor);
}

void PostProcessor::endReflectionRenderPass(VkCommandBuffer commandBuffer) {
    vkCmdEndRenderPass(commandBuffer);
}

} // namespace Graphics
} // namespace Phyxel
