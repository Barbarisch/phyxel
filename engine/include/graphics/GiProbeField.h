#pragma once

#include <glm/glm.hpp>
#include <vulkan/vulkan.h>
#include <cstdint>

namespace Phyxel {
namespace Vulkan { class VulkanDevice; }
namespace Graphics {

/**
 * M5.1 — the indirect-light probe field (docs/archive/UnifiedLightingPlan.md).
 *
 * A coarse grid of probes around the viewer. Each stores the irradiance arriving at its position
 * from the sky and from every registered emitter, computed by tracing the SAME sub-voxel occupancy
 * every other lighting consumer uses. Scene fragment shaders sample it trilinearly in place of a
 * flat ambient constant, so an interior is dark because geometry blocks the sky rather than because
 * a per-cell field says so.
 *
 * ⚠️ THIS IS A RENDER CACHE, NOT WORLD STATE. It is keyed on world position, rebuilt from geometry
 * every update, and never persisted or baked per chunk. Baking it per chunk would reinstate exactly
 * the per-cell light storage M0 deleted and M3-REDESIGN mistakenly brought back -- see the
 * contradiction note at the head of M3-REDESIGN in the plan.
 *
 * The pipeline binds the SHARED set-0 layout rather than a private one, because occupancy.glsl
 * hardcodes bindings 11/12 and exists precisely so the CPU mirror, the fragment shaders and this
 * compute pass cannot disagree about what is solid.
 */
class GiProbeField {
public:
    GiProbeField() = default;
    ~GiProbeField() = default;
    GiProbeField(const GiProbeField&) = delete;
    GiProbeField& operator=(const GiProbeField&) = delete;

    /// Grid extent. Deliberately modest for M5.1: this increment exists to measure whether the
    /// approach is affordable at all, and a grid too large to update would answer the wrong
    /// question. 48 x 24 x 48 at 2 u spacing covers 96 x 48 x 96 world units around the viewer.
    static constexpr int kDimX = 48;
    static constexpr int kDimY = 24;
    static constexpr int kDimZ = 48;
    static constexpr int kProbeCount = kDimX * kDimY * kDimZ;   // 55,296
    /// vec4 per probe: an AMBIENT CUBE (+X -X +Y -Y +Z -Z cosine lobes), mirrored in gi_field.glsl
    /// and gi_probe.comp (PHX_GI_LOBES). G-141, 2026-09-17.
    static constexpr int kLobes = 6;
    static constexpr float kSpacing = 2.0f;
    /// P6 far cascade: a second grid of the same dimensions in the same buffer, at twice the spacing
    /// (192 x 96 x 192 u). Twice, not the plan's four times: the occupancy it traces through is
    /// 128 x 64 x 128 u, so a wider grid would only hold open sky. Refreshed 1/32 per frame.
    static constexpr int kCascades = 2;
    static constexpr float kFarSpacing = 4.0f;
    static constexpr uint32_t kFarPhases = 32;
    /// M5.3: probes refresh in slices, one slice per frame. The phase count is pushed to gi_probe.comp.
    /// Safe because a probe stores sky access and bounce off STATIC geometry -- quantities that
    /// change only when the world or its selected local lights do. Direct light stays per fragment;
    /// the field contains traced surface bounce plus bounded diffuse local-light room fill.
    static constexpr uint32_t kPhases = 8;
    /// Measurement control: number of frame slices used by the probe refresh. Default keeps the
    /// shipped 1/8 cadence; /api/debug/gi_probe may select another cadence for an A/B.
    static inline uint32_t s_phases = kPhases;
    static constexpr uint32_t dispatchProbeCount(uint32_t phases) {
        const uint32_t clamped = phases < 1u ? 1u : (phases > 32u ? 32u : phases);
        return (static_cast<uint32_t>(kProbeCount) + clamped - 1u) / clamped;
    }
    static constexpr uint32_t dispatchGroupCount(uint32_t phases) {
        return (dispatchProbeCount(phases) + 63u) / 64u;
    }
    static constexpr uint32_t dispatchCommandCount(uint32_t phases, uint32_t batchGroups) {
        const uint32_t groups = dispatchGroupCount(phases);
        return batchGroups == 0u ? 1u : (groups + batchGroups - 1u) / batchGroups;
    }
    /// Scheduler control. Eight groups per command is the measured river default; zero remains the
    /// live single-dispatch A/B. Batching changes neither the probe set nor total work.
    static inline uint32_t s_batchGroups = 8;
    /// Live proof of the command most recently recorded, not merely the option requested through
    /// the API. These are diagnostics only and do not affect rendering.
    static inline uint32_t s_lastDispatchPhases = 0;
    static inline uint32_t s_lastDispatchProbes = 0;
    static inline uint32_t s_lastDispatchGroups = 0;
    static inline uint32_t s_lastDispatchCommands = 0;
    static inline uint32_t s_lastBatchGroups = 0;

    bool initialize(Vulkan::VulkanDevice* device);
    void cleanup();

    /// Record the probe-update dispatch. `set` must be the shared set-0 descriptor set for this
    /// frame (it carries occupancy 11/12, the light SSBO 3, and this field at 13).
    void recordUpdate(VkCommandBuffer cmd, VkDescriptorSet set,
                      const glm::vec3& gridOrigin, const glm::vec3& ambientColor,
                      const glm::ivec4& occBox,
                      const glm::vec3& sunDirection, const glm::vec3& sunColor,
                      const glm::vec3& cameraWorld, int cascade = 0, bool editBoost = false);
    /// Make the compute writes visible to this frame's vertex and fragment readers. Kept separate
    /// from recordUpdate so GPU telemetry can distinguish arithmetic from synchronization.
    void recordReadBarrier(VkCommandBuffer cmd);

    VkBuffer buffer() const { return m_buffer; }

    /// Grid origin snapped to the probe lattice, so the field does not shimmer as the viewer moves.
    /// Returned as xyz = origin, w = spacing, which is exactly what the shader push constant wants.
    static glm::vec4 gridFor(const glm::vec3& viewerWorld);
    static glm::vec4 gridFor(const glm::vec3& viewerWorld, float spacing);

    /// Probe-pass options (docs/PerfProgram2026-09.md section 15), both exact, both flipped live by
    /// POST /api/debug/gi_probe for the A/B. Passed to gi_probe.comp as bits in sunColor.w.
    /// GI-1: buried probes skip their 18 traces (every reader gates on validity before colour).
    static inline bool s_skipBuried = true;
    /// GI-2: the primary ray is the micro march for its first unit, then walks cube cells and drops
    /// to micro cells only inside mixed cubes, reporting the micro march's hit (phxDdaTraceProbe;
    /// OccupancyTraversalTest).
    static inline bool s_twoLevelTrace = true;
    /// Hold the per-probe ray-set rotation seed (the refresh counter) -- part of the debug
    /// effect-time hold (POST /api/debug/effect_time). The rotation is a TIME-LIKE input: it changes
    /// every rendered frame, paused or not, and at night (probe light dominated by lamps) its jitter
    /// was ~2-3/255 linear, x8 after exposure, so a frozen night gate could never read ~0. Held,
    /// the probes converge to one value. Default false.
    static inline bool s_holdRayRotation = false;
    /// P6 (ambient.rays_36): 36 directions per refresh at half the refresh rate - the cost of 18 at
    /// the normal rate, with twice the chance per refresh of finding a small opening.
    static inline bool s_rays36 = false;
    static int optionBits() { return (s_skipBuried ? 1 : 0) | (s_twoLevelTrace ? 2 : 0); }

private:
    Vulkan::VulkanDevice* m_device = nullptr;
    VkBuffer         m_buffer   = VK_NULL_HANDLE;
    VkDeviceMemory   m_memory   = VK_NULL_HANDLE;
    VkPipeline       m_pipeline = VK_NULL_HANDLE;
    VkPipelineLayout m_layout   = VK_NULL_HANDLE;
    uint32_t         m_phase    = 0;   // M5.3 refresh slice
    uint32_t         m_phaseFar = 0;   // P6: the far cascade's own slice counter
    uint32_t         m_refresh  = 0;   // counts recordUpdate calls; seeds the ray-set rotation
};

}  // namespace Graphics
}  // namespace Phyxel
