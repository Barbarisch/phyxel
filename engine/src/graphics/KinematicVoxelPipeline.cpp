#include "utils/FileUtils.h"
#include "graphics/DepthConvention.h"
#include "graphics/KinematicVoxelPipeline.h"
#include "core/AssetManager.h"
#include "utils/Logger.h"

#include <glm/gtc/type_ptr.hpp>
#include <fstream>
#include <stdexcept>
#include <array>

namespace Phyxel {
namespace Graphics {

// ============================================================================
// File helpers (local)
// ============================================================================

static std::vector<char> readShaderFile(const std::string& path) {
    std::ifstream file(Utils::resolveShaderPath(path), std::ios::ate | std::ios::binary);
    if (!file.is_open()) {
        throw std::runtime_error("KinematicVoxelPipeline: cannot open shader: " + path);
    }
    size_t size = static_cast<size_t>(file.tellg());
    std::vector<char> buf(size);
    file.seekg(0);
    file.read(buf.data(), size);
    return buf;
}

// ============================================================================
// Construction / destruction
// ============================================================================

KinematicVoxelPipeline::KinematicVoxelPipeline() {}

KinematicVoxelPipeline::~KinematicVoxelPipeline() {
    cleanup();
}

void KinematicVoxelPipeline::cleanup() {
    if (m_device == VK_NULL_HANDLE) return;

    if (m_pipeline       != VK_NULL_HANDLE) vkDestroyPipeline(m_device, m_pipeline, nullptr);
    if (m_reflectionPipeline != VK_NULL_HANDLE) vkDestroyPipeline(m_device, m_reflectionPipeline, nullptr);
    if (m_oitPipeline    != VK_NULL_HANDLE) vkDestroyPipeline(m_device, m_oitPipeline, nullptr);
    m_oitPipeline = VK_NULL_HANDLE;
    if (m_multiplyPipeline != VK_NULL_HANDLE) vkDestroyPipeline(m_device, m_multiplyPipeline, nullptr);
    m_multiplyPipeline = VK_NULL_HANDLE;
    m_oitPass     = VK_NULL_HANDLE;
    if (m_pipelineLayout != VK_NULL_HANDLE) vkDestroyPipelineLayout(m_device, m_pipelineLayout, nullptr);
    if (m_instanceBuffer != VK_NULL_HANDLE) vkDestroyBuffer(m_device, m_instanceBuffer, nullptr);
    if (m_instanceBufferMemory != VK_NULL_HANDLE) vkFreeMemory(m_device, m_instanceBufferMemory, nullptr);

    m_pipeline             = VK_NULL_HANDLE;
    m_reflectionPipeline   = VK_NULL_HANDLE;
    m_pipelineLayout       = VK_NULL_HANDLE;
    m_instanceBuffer       = VK_NULL_HANDLE;
    m_instanceBufferMemory = VK_NULL_HANDLE;
    m_device               = VK_NULL_HANDLE;
}

// ============================================================================
// Initialization
// ============================================================================

bool KinematicVoxelPipeline::initialize(VkDevice device, VkPhysicalDevice physicalDevice,
                                         VkRenderPass renderPass, VkExtent2D extent,
                                         VkDescriptorSetLayout uboDescriptorSetLayout,
                                         VkDescriptorSet /*uboDescriptorSet*/)
{
    m_device         = device;
    m_physicalDevice = physicalDevice;

    try {
        createInstanceBuffer();
        createPipeline(renderPass, extent, uboDescriptorSetLayout);
    } catch (const std::exception& e) {
        LOG_ERROR("KinematicVoxelPipeline", "Initialization failed: {}", e.what());
        return false;
    }

    LOG_INFO("KinematicVoxelPipeline", "Initialized (max {} face instances)", MAX_TOTAL_FACES);
    return true;
}

void KinematicVoxelPipeline::recreatePipeline(VkRenderPass renderPass, VkExtent2D extent) {
    // Can't recreate without the descriptor set layout — caller must call initialize() again
    // after a swapchain resize. This method is kept for interface symmetry with other pipelines.
    (void)renderPass;
    (void)extent;
    // No-op BY DESIGN now that the viewport is dynamic: this pipeline no longer bakes the
    // swapchain extent, so a resize needs no pipeline rebuild. Viewport/scissor are set once per
    // render pass (PostProcessor::begin*RenderPass) and inherited by everything drawn in it.
    // The advice this used to print -- "use initialize() after resize" -- was never wired up
    // anywhere, which is exactly why foliage detached from its trunks after a resize.
}

// ============================================================================
// Buffer management
// ============================================================================

void KinematicVoxelPipeline::createInstanceBuffer() {
    VkDeviceSize bufferSize = sizeof(Core::KinematicFaceData) * MAX_TOTAL_FACES;

    VkBufferCreateInfo bufferInfo{};
    bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bufferInfo.size        = bufferSize;
    bufferInfo.usage       = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

    if (vkCreateBuffer(m_device, &bufferInfo, nullptr, &m_instanceBuffer) != VK_SUCCESS) {
        throw std::runtime_error("failed to create kinematic voxel instance buffer");
    }

    VkMemoryRequirements memReq;
    vkGetBufferMemoryRequirements(m_device, m_instanceBuffer, &memReq);

    VkMemoryAllocateInfo allocInfo{};
    allocInfo.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocInfo.allocationSize  = memReq.size;
    allocInfo.memoryTypeIndex = findMemoryType(
        memReq.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);

    if (vkAllocateMemory(m_device, &allocInfo, nullptr, &m_instanceBufferMemory) != VK_SUCCESS) {
        throw std::runtime_error("failed to allocate kinematic voxel instance buffer memory");
    }

    vkBindBufferMemory(m_device, m_instanceBuffer, m_instanceBufferMemory, 0);
}

void KinematicVoxelPipeline::rebuildBuffer(
    const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects)
{
    m_objectRanges.clear();
    m_transparentObjects.clear();
    m_multiplyObjects.clear();
    m_totalFaces = 0;
    for (auto it = m_motion.begin(); it != m_motion.end();)
        it = objects.count(it->first) ? std::next(it) : m_motion.erase(it);

    // Collect all face data, recording each object's range in the buffer
    std::vector<Core::KinematicFaceData> allFaces;
    allFaces.reserve(MAX_TOTAL_FACES);

    for (const auto& [id, obj] : objects) {
        if (!obj.visible || obj.faces.empty()) continue;

        uint32_t startFace = static_cast<uint32_t>(allFaces.size());
        uint32_t faceCount = static_cast<uint32_t>(obj.faces.size());

        if (startFace + faceCount > MAX_TOTAL_FACES) {
            // Skip just this object — don't `break`, or every object iterated
            // after it silently vanishes too (a single oversized object used
            // to blank the whole kinematic layer).
            LOG_WARN_FMT("KinematicVoxelPipeline",
                "Face buffer full — object '" << id << "' skipped ("
                << startFace + faceCount << " > " << MAX_TOTAL_FACES << ")");
            continue;
        }

        allFaces.insert(allFaces.end(), obj.faces.begin(), obj.faces.end());
        m_objectRanges[id] = {startFace, faceCount};
        if (obj.multiplyBlend) { m_multiplyObjects.insert(id); continue; }   // never opaque / see-through
        for (const auto& f : obj.faces)
            if ((f.faceId >> Core::KINEMATIC_FACE_ALPHA_SHIFT) != 0u) { m_transparentObjects.insert(id); break; }
    }

    m_totalFaces = static_cast<uint32_t>(allFaces.size());
    if (m_totalFaces == 0) return;

    // Upload to GPU
    void* data;
    vkMapMemory(m_device, m_instanceBufferMemory, 0,
                m_totalFaces * sizeof(Core::KinematicFaceData), 0, &data);
    memcpy(data, allFaces.data(), m_totalFaces * sizeof(Core::KinematicFaceData));
    vkUnmapMemory(m_device, m_instanceBufferMemory);

    LOG_INFO_FMT("KinematicVoxelPipeline",
        "Buffer rebuilt: " << m_totalFaces << " faces across " << m_objectRanges.size() << " objects");
}

// ============================================================================
// Rendering
// ============================================================================

void KinematicVoxelPipeline::render(
    VkCommandBuffer cmd,
    const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects,
    VkDescriptorSet uboSet)
{
    recordDraws(cmd, objects, uboSet, m_pipeline);
}

void KinematicVoxelPipeline::renderReflection(
    VkCommandBuffer cmd,
    const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects,
    VkDescriptorSet reflectionUboSet)
{
    recordDraws(cmd, objects, reflectionUboSet, m_reflectionPipeline);
}

void KinematicVoxelPipeline::recordDraws(
    VkCommandBuffer cmd,
    const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects,
    VkDescriptorSet uboSet, VkPipeline pipeline)
{
    if (m_totalFaces == 0 || m_objectRanges.empty() || pipeline == VK_NULL_HANDLE) return;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);

    // Bind the per-frame UBO/atlas/shadow/lights descriptor set
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                            m_pipelineLayout, 0, 1, &uboSet, 0, nullptr);

    m_lastDrawn = 0;
    m_lastCulled = 0;
    for (const auto& [id, range] : m_objectRanges) {
        auto it = objects.find(id);
        if (it == objects.end() || !it->second.visible) continue;
        if (m_multiplyObjects.count(id)) continue;   // renderMultiply's
        // Per-frame frustum/distance cull set (2026-08-07): null = draw all.
        if (m_visibleSet && !m_visibleSet->count(id)) { ++m_lastCulled; continue; }
        ++m_lastDrawn;

        // Push the object's current world transform (pivot rotation baked in) plus the
        // baked light sampled at the object's position (Phase 4: furniture reacts to lighting).
        struct PushConsts { glm::mat4 model; glm::vec4 bakedLight; glm::vec4 motion; } pc;
        pc.model = it->second.currentTransform;
        // Temporal resolve: an object is a 'mover' (history not trusted on it) only while it moves.
        // At rest the camera-only reprojection is exact for it, so it is anti-aliased like the world.
        // Tracked on the main pass only (the reflection pass repeats the draw in the same frame).
        {
            MotionState& ms = m_motion[id];
            if (pipeline == m_pipeline) {
                if (!ms.seen || ms.last != it->second.currentTransform) ms.framesSinceMove = 0;
                else if (ms.framesSinceMove < 255) ++ms.framesSinceMove;
                ms.last = it->second.currentTransform;
                ms.seen = true;
            }
            pc.motion = glm::vec4(ms.framesSinceMove <= kMoverHoldFrames ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
        }
        // Camera-relative rendering (docs/CameraRelativeRendering.md): the GPU sees
        // (world - camera); baked-light sampling below stays ABSOLUTE world.
        pc.model[3] = glm::vec4(
            glm::vec3(glm::dvec3(glm::vec3(pc.model[3])) - glm::dvec3(m_cameraWorld)), 1.0f);
        pc.bakedLight = glm::vec4(1.0f);
        if (m_lightSampler) {
            // Sample ~1 cube above the object origin (interior air cell, not the floor it rests on).
            glm::vec3 wp = glm::vec3(it->second.currentTransform[3]) + glm::vec3(0.0f, 1.0f, 0.0f);
            pc.bakedLight = m_lightSampler(wp);
        }
        vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT,
                           0, sizeof(PushConsts), &pc);

        // Bind this object's slice of the shared instance buffer
        VkDeviceSize offset = range.startFace * sizeof(Core::KinematicFaceData);
        vkCmdBindVertexBuffers(cmd, 0, 1, &m_instanceBuffer, &offset);

        // 6 vertices per face instance (procedural quad), range.faceCount instances
        vkCmdDraw(cmd, 6, range.faceCount, 0, 0);
    }
}

void KinematicVoxelPipeline::renderOit(
    VkCommandBuffer cmd, VkRenderPass oitPass,
    const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects, VkDescriptorSet uboSet)
{
    m_lastOit = 0;
    if (m_totalFaces == 0 || m_transparentObjects.empty() || !ensureOitPipeline(oitPass)) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_oitPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0, 1, &uboSet, 0, nullptr);
    for (const auto& id : m_transparentObjects) {
        auto rit = m_objectRanges.find(id);
        auto it = objects.find(id);
        if (rit == m_objectRanges.end() || it == objects.end() || !it->second.visible) continue;
        if (m_visibleSet && !m_visibleSet->count(id)) continue;
        struct PushConsts { glm::mat4 model; glm::vec4 bakedLight; } pc;
        pc.model = it->second.currentTransform;
        pc.model[3] = glm::vec4(
            glm::vec3(glm::dvec3(glm::vec3(pc.model[3])) - glm::dvec3(m_cameraWorld)), 1.0f);
        pc.bakedLight = glm::vec4(1.0f);
        if (m_lightSampler)
            pc.bakedLight = m_lightSampler(glm::vec3(it->second.currentTransform[3]) + glm::vec3(0.0f, 1.0f, 0.0f));
        vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PushConsts), &pc);
        VkDeviceSize offset = rit->second.startFace * sizeof(Core::KinematicFaceData);
        vkCmdBindVertexBuffers(cmd, 0, 1, &m_instanceBuffer, &offset);
        vkCmdDraw(cmd, 6, rit->second.faceCount, 0, 0);   // opaque faces are discarded by the OIT frag (flags & 2)
        ++m_lastOit;
    }
}

void KinematicVoxelPipeline::renderMultiply(
    VkCommandBuffer cmd, const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects,
    VkDescriptorSet uboSet)
{
    m_lastMultiply = 0;
    if (m_totalFaces == 0 || m_multiplyObjects.empty() || m_multiplyPipeline == VK_NULL_HANDLE) return;
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_multiplyPipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0, 1, &uboSet, 0, nullptr);
    for (const auto& id : m_multiplyObjects) {
        auto rit = m_objectRanges.find(id);
        auto it = objects.find(id);
        if (rit == m_objectRanges.end() || it == objects.end() || !it->second.visible) continue;
        if (m_visibleSet && !m_visibleSet->count(id)) continue;
        struct PushConsts { glm::mat4 model; glm::vec4 bakedLight; glm::vec4 motion; } pc;
        pc.model = it->second.currentTransform;
        pc.model[3] = glm::vec4(
            glm::vec3(glm::dvec3(glm::vec3(pc.model[3])) - glm::dvec3(m_cameraWorld)), 1.0f);
        pc.bakedLight = glm::vec4(1.0f);
        pc.motion = glm::vec4(0.0f);
        vkCmdPushConstants(cmd, m_pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PushConsts), &pc);
        VkDeviceSize offset = rit->second.startFace * sizeof(Core::KinematicFaceData);
        vkCmdBindVertexBuffers(cmd, 0, 1, &m_instanceBuffer, &offset);
        vkCmdDraw(cmd, 6, rit->second.faceCount, 0, 0);
        ++m_lastMultiply;
    }
}

bool KinematicVoxelPipeline::ensureOitPipeline(VkRenderPass oitPass) {
    if (oitPass == VK_NULL_HANDLE || m_pipelineLayout == VK_NULL_HANDLE) return false;
    if (m_oitPipeline != VK_NULL_HANDLE && m_oitPass == oitPass) return true;
    if (m_oitPipeline != VK_NULL_HANDLE) { vkDestroyPipeline(m_device, m_oitPipeline, nullptr); m_oitPipeline = VK_NULL_HANDLE; }
    auto vertCode = readShaderFile(Core::AssetManager::instance().resolveShader("kinematic_voxel.vert.spv"));
    auto fragCode = readShaderFile(Core::AssetManager::instance().resolveShader("transparent_voxel.frag.spv"));
    if (vertCode.empty() || fragCode.empty()) return false;
    VkShaderModule vertModule = VK_NULL_HANDLE, fragModule = VK_NULL_HANDLE;
    VkShaderModuleCreateInfo smInfo{};
    smInfo.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smInfo.codeSize = vertCode.size();
    smInfo.pCode = reinterpret_cast<const uint32_t*>(vertCode.data());
    vkCreateShaderModule(m_device, &smInfo, nullptr, &vertModule);
    smInfo.codeSize = fragCode.size();
    smInfo.pCode = reinterpret_cast<const uint32_t*>(fragCode.data());
    vkCreateShaderModule(m_device, &smInfo, nullptr, &fragModule);

    VkPipelineShaderStageCreateInfo stages[2]{};
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vertModule;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = fragModule;
    stages[1].pName = "main";

    VkVertexInputBindingDescription binding{};   // as createPipeline
    binding.binding = 0;
    binding.stride = sizeof(Core::KinematicFaceData);
    binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    std::array<VkVertexInputAttributeDescription, 6> attrs{};
    attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Core::KinematicFaceData, localPosition)};
    attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT, offsetof(Core::KinematicFaceData, scale)};
    attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT,    offsetof(Core::KinematicFaceData, uvOffset)};
    attrs[3] = {5, 0, VK_FORMAT_R32G32_SFLOAT,    offsetof(Core::KinematicFaceData, uvScale)};
    attrs[4] = {3, 0, VK_FORMAT_R32_UINT,         offsetof(Core::KinematicFaceData, textureIndex)};
    attrs[5] = {4, 0, VK_FORMAT_R32_UINT,         offsetof(Core::KinematicFaceData, faceId)};
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount = 1;
    vi.pVertexBindingDescriptions = &binding;
    vi.vertexAttributeDescriptionCount = uint32_t(attrs.size());
    vi.pVertexAttributeDescriptions = attrs.data();
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vps{};
    vps.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vps.viewportCount = 1;
    vps.scissorCount = 1;
    VkPipelineRasterizationStateCreateInfo rs{};   // the OIT pass's: no cull, both sides (RenderPipeline::createOITPipeline)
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
    VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dynStates;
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
    gpi.layout = m_pipelineLayout;
    gpi.renderPass = oitPass;
    gpi.subpass = 0;
    const bool ok = vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &gpi, nullptr, &m_oitPipeline) == VK_SUCCESS;
    vkDestroyShaderModule(m_device, vertModule, nullptr);
    vkDestroyShaderModule(m_device, fragModule, nullptr);
    if (!ok) {
        m_oitPipeline = VK_NULL_HANDLE;
        LOG_ERROR("KinematicVoxelPipeline", "OIT (see-through faces) pipeline creation failed");
        return false;
    }
    m_oitPass = oitPass;
    return true;
}

// ============================================================================
// Pipeline creation
// ============================================================================

void KinematicVoxelPipeline::createPipeline(VkRenderPass renderPass, VkExtent2D extent,
                                              VkDescriptorSetLayout uboLayout)
{
    auto vertCode = readShaderFile(
        Core::AssetManager::instance().resolveShader("kinematic_voxel.vert.spv"));
    auto fragCode = readShaderFile(
        Core::AssetManager::instance().resolveShader("voxel.frag.spv"));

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

    // One instance-rate binding (no separate vertex buffer — gl_VertexIndex handles vertices)
    VkVertexInputBindingDescription binding{};
    binding.binding   = 0;
    binding.stride    = sizeof(Core::KinematicFaceData);
    binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

    // Attribute layout must match kinematic_voxel.vert locations exactly
    std::array<VkVertexInputAttributeDescription, 6> attrs{};
    // loc 0: localPosition  (vec3, 12 bytes at offset 0)
    attrs[0] = {0, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(Core::KinematicFaceData, localPosition)};
    // loc 1: scale          (vec3, 12 bytes at offset 12)
    attrs[1] = {1, 0, VK_FORMAT_R32G32B32_SFLOAT,    offsetof(Core::KinematicFaceData, scale)};
    // loc 2: uvOffset       (vec2, 8 bytes at offset 24)
    attrs[2] = {2, 0, VK_FORMAT_R32G32_SFLOAT,        offsetof(Core::KinematicFaceData, uvOffset)};
    // loc 3: uvScale        (vec2, 8 bytes at offset 32)
    attrs[3] = {5, 0, VK_FORMAT_R32G32_SFLOAT,        offsetof(Core::KinematicFaceData, uvScale)};
    // loc 4: textureIndex   (uint, 4 bytes at offset 40)
    attrs[4] = {3, 0, VK_FORMAT_R32_UINT,             offsetof(Core::KinematicFaceData, textureIndex)};
    // loc 5: faceId         (uint, 4 bytes at offset 44)
    attrs[5] = {4, 0, VK_FORMAT_R32_UINT,             offsetof(Core::KinematicFaceData, faceId)};

    VkPipelineVertexInputStateCreateInfo vertexInput{};
    vertexInput.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vertexInput.vertexBindingDescriptionCount   = 1;
    vertexInput.pVertexBindingDescriptions      = &binding;
    vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrs.size());
    vertexInput.pVertexAttributeDescriptions    = attrs.data();

    VkPipelineInputAssemblyStateCreateInfo inputAssembly{};
    inputAssembly.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    inputAssembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkViewport viewport{};
    viewport.x        = 0.0f;
    viewport.y        = 0.0f;
    viewport.width    = static_cast<float>(extent.width);
    viewport.height   = static_cast<float>(extent.height);
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;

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
    // Match dynamic_voxel convention: CW triangles survive
    rasterizer.cullMode    = VK_CULL_MODE_FRONT_BIT;
    rasterizer.frontFace   = VK_FRONT_FACE_COUNTER_CLOCKWISE;

    VkPipelineMultisampleStateCreateInfo multisample{};
    multisample.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo depthStencil{};
    depthStencil.sType            = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    depthStencil.depthTestEnable  = VK_TRUE;
    depthStencil.depthWriteEnable = VK_TRUE;
    depthStencil.depthCompareOp   = Graphics::DepthConvention::sceneDepthCompareOp();

    VkPipelineColorBlendAttachmentState blendAttach{};
    blendAttach.colorWriteMask =
        VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT |
        VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    blendAttach.blendEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo colorBlend{};
    colorBlend.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    colorBlend.attachmentCount = 1;
    colorBlend.pAttachments    = &blendAttach;

    // Push constant: mat4 model matrix + vec4 baked light + vec4 motion (96 bytes)
    VkPushConstantRange pushRange{};
    pushRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pushRange.offset     = 0;
    pushRange.size       = sizeof(glm::mat4) + 2 * sizeof(glm::vec4);

    VkPipelineLayoutCreateInfo layoutInfo{};
    layoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    layoutInfo.setLayoutCount         = 1;
    layoutInfo.pSetLayouts            = &uboLayout;
    layoutInfo.pushConstantRangeCount = 1;
    layoutInfo.pPushConstantRanges    = &pushRange;

    if (vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_pipelineLayout) != VK_SUCCESS) {
        throw std::runtime_error("failed to create KinematicVoxelPipeline layout");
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

    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_pipeline)
            != VK_SUCCESS) {
        throw std::runtime_error("failed to create KinematicVoxelPipeline");
    }

    // Reflection variant: identical pipeline but BACK_BIT culling. Kinematic objects drawn into
    // the mirror reflection are seen through the reflected view (mainView * reflMat, det=-1),
    // which flips triangle winding — so they need the opposite cull from the main pass.
    rasterizer.cullMode = VK_CULL_MODE_BACK_BIT;
    if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_reflectionPipeline)
            != VK_SUCCESS) {
        throw std::runtime_error("failed to create KinematicVoxelPipeline (reflection variant)");
    }

    // Multiply-decal variant (core/Decals.h "blend": "multiply"): same vertex stage and cull as the main pass,
    // decal_multiply.frag, no depth write, colour = dst x src (alpha kept). Drawn after all opaque geometry.
    {
        auto mulCode = readShaderFile(Core::AssetManager::instance().resolveShader("decal_multiply.frag.spv"));
        VkShaderModule mulModule = VK_NULL_HANDLE;
        if (!mulCode.empty()) {
            smInfo.codeSize = mulCode.size();
            smInfo.pCode    = reinterpret_cast<const uint32_t*>(mulCode.data());
            vkCreateShaderModule(m_device, &smInfo, nullptr, &mulModule);
        }
        if (mulModule != VK_NULL_HANDLE) {
            VkPipelineShaderStageCreateInfo mulStages[2] = {stages[0], stages[1]};
            mulStages[1].module = mulModule;
            rasterizer.cullMode = VK_CULL_MODE_FRONT_BIT;   // as the main pass: one-sided, seen from its normal
            VkPipelineDepthStencilStateCreateInfo mulDepth = depthStencil;
            mulDepth.depthWriteEnable = VK_FALSE;
            VkPipelineColorBlendAttachmentState mulBlend{};
            mulBlend.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
            mulBlend.blendEnable = VK_TRUE;
            mulBlend.srcColorBlendFactor = VK_BLEND_FACTOR_DST_COLOR;
            mulBlend.dstColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            mulBlend.colorBlendOp = VK_BLEND_OP_ADD;
            mulBlend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            mulBlend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            mulBlend.alphaBlendOp = VK_BLEND_OP_ADD;
            VkPipelineColorBlendStateCreateInfo mulCb = colorBlend;
            mulCb.pAttachments = &mulBlend;
            VkGraphicsPipelineCreateInfo mulInfo = pipelineInfo;
            mulInfo.pStages = mulStages;
            mulInfo.pDepthStencilState = &mulDepth;
            mulInfo.pColorBlendState = &mulCb;
            if (vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &mulInfo, nullptr, &m_multiplyPipeline)
                    != VK_SUCCESS)
                m_multiplyPipeline = VK_NULL_HANDLE;
            vkDestroyShaderModule(m_device, mulModule, nullptr);
        }
        if (m_multiplyPipeline == VK_NULL_HANDLE)
            LOG_WARN("KinematicVoxelPipeline", "Multiply-decal pipeline unavailable (decal_multiply.frag.spv): multiply "
                                               "decals will not draw");
    }

    vkDestroyShaderModule(m_device, vertModule, nullptr);
    vkDestroyShaderModule(m_device, fragModule, nullptr);
}

// ============================================================================
// Memory helper
// ============================================================================

uint32_t KinematicVoxelPipeline::findMemoryType(uint32_t typeBits,
                                                  VkMemoryPropertyFlags props) const
{
    VkPhysicalDeviceMemoryProperties memProps;
    vkGetPhysicalDeviceMemoryProperties(m_physicalDevice, &memProps);
    for (uint32_t i = 0; i < memProps.memoryTypeCount; i++) {
        if ((typeBits & (1u << i)) &&
            (memProps.memoryTypes[i].propertyFlags & props) == props) {
            return i;
        }
    }
    throw std::runtime_error("KinematicVoxelPipeline: no suitable memory type");
}

} // namespace Graphics
} // namespace Phyxel
