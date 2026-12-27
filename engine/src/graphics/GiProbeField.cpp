#include "graphics/GiProbeField.h"

#include "vulkan/VulkanDevice.h"
#include "core/AssetManager.h"
#include "utils/FileUtils.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>
#include <vector>

namespace Phyxel {
namespace Graphics {

namespace {
// Must match the GiPush block in gi_probe.comp, field for field.
struct GiPush {
    glm::vec4  originAndSpacing;
    glm::ivec4 dims;
    glm::vec4  ambientColor;
    glm::ivec4 occBox;
    glm::vec4  sunDirection;   // xyz: bounce lighting; w: refresh phase count
    glm::vec4  sunColor;
    glm::ivec4 dispatch;       // x: invocation offset; y: logical slice size
    glm::vec4  cameraWorld;    // light SSBO positions are camera-relative
};
static_assert(sizeof(GiPush) <= 128, "GI push constants must fit the engine's portable budget");
}  // namespace

glm::vec4 GiProbeField::gridFor(const glm::vec3& viewerWorld) { return gridFor(viewerWorld, kSpacing); }
glm::vec4 GiProbeField::gridFor(const glm::vec3& viewerWorld, float spacing) {
    // Snap the grid origin to the probe lattice. Without this the field slides continuously under
    // the sampler as the camera moves and every probe's value changes every frame -- which reads as
    // a crawling shimmer over every surface, and is the classic way a probe field looks broken
    // while every individual probe is correct.
    const float s = spacing;
    const glm::vec3 half(kDimX * 0.5f * s, kDimY * 0.5f * s, kDimZ * 0.5f * s);
    glm::vec3 o = viewerWorld - half;
    o.x = std::floor(o.x / s) * s;
    o.y = std::floor(o.y / s) * s;
    o.z = std::floor(o.z / s) * s;
    return glm::vec4(o, s);
}

bool GiProbeField::initialize(Vulkan::VulkanDevice* device) {
    if (!device) return false;
    m_device = device;
    VkDevice dev = device->getDevice();

    const VkDeviceSize bytes = static_cast<VkDeviceSize>(kProbeCount) * kCascades * kLobes * sizeof(glm::vec4);
    device->createBuffer(bytes,
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_buffer, m_memory);
    if (m_buffer == VK_NULL_HANDLE) {
        LOG_ERROR("GiProbeField", "probe buffer allocation failed");
        return false;
    }

    // Pipeline layout: the SHARED set-0 layout (occupancy.glsl hardcodes bindings 11/12, and the
    // light SSBO is binding 3) plus the push block.
    VkDescriptorSetLayout setLayout = device->getDescriptorSetLayout();
    VkPushConstantRange pcRange{};
    pcRange.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT;
    pcRange.offset = 0;
    pcRange.size = sizeof(GiPush);

    VkPipelineLayoutCreateInfo lci{};
    lci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    lci.setLayoutCount = 1;
    lci.pSetLayouts = &setLayout;
    lci.pushConstantRangeCount = 1;
    lci.pPushConstantRanges = &pcRange;
    if (vkCreatePipelineLayout(dev, &lci, nullptr, &m_layout) != VK_SUCCESS) {
        LOG_ERROR("GiProbeField", "pipeline layout creation failed");
        return false;
    }

    std::vector<char> code;
    try {
        code = Utils::readFile(Core::AssetManager::instance().resolveShader("gi_probe.comp.spv"));
    } catch (const std::exception& e) {
        LOG_ERROR_FMT("GiProbeField", "gi_probe.comp.spv load failed: " << e.what());
        return false;
    }

    VkShaderModuleCreateInfo smi{};
    smi.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smi.codeSize = code.size();
    smi.pCode = reinterpret_cast<const uint32_t*>(code.data());
    VkShaderModule module = VK_NULL_HANDLE;
    if (vkCreateShaderModule(dev, &smi, nullptr, &module) != VK_SUCCESS) {
        LOG_ERROR("GiProbeField", "shader module creation failed");
        return false;
    }

    VkComputePipelineCreateInfo cpi{};
    cpi.sType = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.layout = m_layout;
    cpi.stage.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    cpi.stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
    cpi.stage.module = module;
    cpi.stage.pName = "main";
    const VkResult res = vkCreateComputePipelines(dev, VK_NULL_HANDLE, 1, &cpi, nullptr, &m_pipeline);
    vkDestroyShaderModule(dev, module, nullptr);
    if (res != VK_SUCCESS) {
        LOG_ERROR_FMT("GiProbeField", "compute pipeline creation failed: " << res);
        return false;
    }

    LOG_INFO_FMT("GiProbeField", "M5.1 probe field ready: " << kProbeCount << " probes ("
                 << (bytes / 1024) << " KB), spacing " << kSpacing);
    return true;
}

void GiProbeField::recordUpdate(VkCommandBuffer cmd, VkDescriptorSet set,
                                const glm::vec3& gridOrigin, const glm::vec3& ambientColor,
                                const glm::ivec4& occBox,
                                const glm::vec3& sunDirection, const glm::vec3& sunColor,
                                const glm::vec3& cameraWorld, int cascade, bool editBoost) {
    if (m_pipeline == VK_NULL_HANDLE || set == VK_NULL_HANDLE) return;
    const bool far = cascade != 0;

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_pipeline);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, m_layout, 0, 1, &set, 0, nullptr);

    GiPush push{};
    push.originAndSpacing = glm::vec4(gridOrigin, far ? kFarSpacing : kSpacing);
    // M5.3: w carries this frame's refresh PHASE. Each probe is updated once every `phases`
    // frames and the dispatch shrinks to match, which is what makes 18 directions affordable.
    const uint32_t rayScale = s_rays36 ? 2u : 1u;
    const uint32_t phases = far ? kFarPhases * rayScale : std::clamp(s_phases * rayScale, 1u, 64u);
    uint32_t& phaseRef = far ? m_phaseFar : m_phase;
    phaseRef %= phases;
    push.dims = glm::ivec4(kDimX, kDimY, kDimZ, static_cast<int>(phaseRef));
    // .w = refresh counter: seeds the per-probe ray-set rotation (see gi_probe.comp).
    push.ambientColor = glm::vec4(ambientColor, static_cast<float>(m_refresh % 4096u));
    if (!s_holdRayRotation) ++m_refresh;
    push.occBox = occBox;
    // .w is the live A/B's phase count; xyz remains the physical sun direction.
    push.sunDirection = glm::vec4(sunDirection, static_cast<float>(phases));
    // .w = the probe-pass option bits (optionBits(): GI-1 skip buried, GI-2 two-level trace).
    push.sunColor = glm::vec4(sunColor, static_cast<float>(optionBits()));
    push.cameraWorld = glm::vec4(cameraWorld, s_rays36 ? 1.0f : 0.0f);   // w: 36 directions this refresh
    // Only 1/phases of the grid this frame; the shader receives the same count in sunDirection.w.
    const uint32_t slice = dispatchProbeCount(phases);
    const uint32_t groups = dispatchGroupCount(phases);
    const uint32_t batchLimit = s_batchGroups == 0u ? groups : std::min(s_batchGroups, groups);
    uint32_t commands = 0;
    // P6 edit boost (near grid only): after this frame's slice, the OTHER phases run too, flagged so
    // that only probes inside the edit sphere (the screen-effects block carries it) do any work.
    // Those probes are re-traced every frame while the boost lasts instead of once per `phases`.
    const uint32_t passes = (editBoost && !far) ? phases : 1u;
    for (uint32_t pass = 0; pass < passes; ++pass) {
        push.dims.w = static_cast<int>((phaseRef + pass) % phases);
        for (uint32_t groupBase = 0; groupBase < groups; groupBase += batchLimit) {
            const uint32_t batch = std::min(batchLimit, groups - groupBase);
            push.dispatch = glm::ivec4(static_cast<int>(groupBase * 64u), static_cast<int>(slice), far ? 1 : 0, pass == 0 ? 0 : 1);
            vkCmdPushConstants(cmd, m_layout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
            vkCmdDispatch(cmd, batch, 1, 1);
            ++commands;
        }
    }
    if (!far) {
        s_lastDispatchPhases = phases;
        s_lastDispatchProbes = slice;
        s_lastDispatchGroups = groups;
        s_lastDispatchCommands = commands;
        s_lastBatchGroups = s_batchGroups;
    }
    phaseRef = (phaseRef + 1) % phases;
}

void GiProbeField::recordReadBarrier(VkCommandBuffer cmd) {
    // READ-AFTER-WRITE, and it is spelled out because this plan has already been bitten once:
    // the bloom blur ping-ponged ten passes with no dependency at all, and the result was bloom
    // that was not a deterministic function of its input (D20/U5). The fragment shaders sample
    // this buffer later in the frame, so the compute write must be made available and visible.
    VkMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    barrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    barrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
    // G-141: grass.vert samples the field per blade VERTEX, so the read side is vertex + fragment.
    vkCmdPipelineBarrier(cmd,
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                         0, 1, &barrier, 0, nullptr, 0, nullptr);
}

void GiProbeField::cleanup() {
    if (!m_device) return;
    VkDevice dev = m_device->getDevice();
    if (m_pipeline != VK_NULL_HANDLE) { vkDestroyPipeline(dev, m_pipeline, nullptr); m_pipeline = VK_NULL_HANDLE; }
    if (m_layout   != VK_NULL_HANDLE) { vkDestroyPipelineLayout(dev, m_layout, nullptr); m_layout = VK_NULL_HANDLE; }
    if (m_buffer   != VK_NULL_HANDLE) { vkDestroyBuffer(dev, m_buffer, nullptr); m_buffer = VK_NULL_HANDLE; }
    if (m_memory   != VK_NULL_HANDLE) { vkFreeMemory(dev, m_memory, nullptr); m_memory = VK_NULL_HANDLE; }
    m_device = nullptr;
}

}  // namespace Graphics
}  // namespace Phyxel
