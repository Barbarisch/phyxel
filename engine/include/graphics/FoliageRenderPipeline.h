#pragma once

#include "graphics/WindSystem.h"
#include "core/KinematicVoxelManager.h"   // KinematicVoxelObject (kinematic foliage, F3)

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include <vector>
#include <string>
#include <unordered_map>

namespace Phyxel {
namespace Graphics {

/// Renders tree/bush leaves as lightweight cutout billboard cards, replacing solid leaf voxels.
///
/// Strategy (sibling of GrassRenderPipeline; see the foliage plan):
///   - The chunk mesher skips solid faces for "billboarded" leaf subcubes and emits one
///     FoliageInstanceData (8B) per EXPOSED leaf subcube into each chunk's foliageBuffer.
///   - foliage.vert fans each instance into `cardsPerVoxel` leaf cards (6 verts/card via
///     gl_VertexIndex, no vertex buffer), each a quad in a HASHED 3D orientation (crossed cards
///     filling the subcube volume → volumetric foliage from every angle).
///   - foliage.frag carves a ROUNDED leaf silhouette via discard (cutout → opaque pass, no OIT),
///     colour sampled from the voxel's leaf texture × baked light.
///   - Because cards fill the same subcubes the canopy already occupied, the tree's silhouette
///     envelope is preserved — the appearance changes from solid blob to leafy, not the shape.
///   - Unlike grass, NO aggressive distance fade: trees keep their leaves far away. Frustum
///     culling still applies; a generous radius knob exists only as a safety cap.
class FoliageRenderPipeline {
public:
    FoliageRenderPipeline();
    ~FoliageRenderPipeline();

    bool initialize(VkDevice device, VkPhysicalDevice physicalDevice,
                    VkRenderPass renderPass, VkExtent2D extent,
                    VkDescriptorSetLayout uboDescriptorSetLayout);

    /// Create the shadow-caster variant (depth-only, same alpha cutout) against the shadow map's
    /// render pass. Call AFTER initialize(); safe to skip — foliage then simply casts no shadows.
    bool initializeShadow(VkRenderPass shadowRenderPass, VkExtent2D shadowExtent);

    void cleanup();

    /// Runtime-tunable knobs (Phase 4).
    struct Params {
        bool     enabled       = true;
        float    radius        = 512.0f; ///< safety cap (world units); large by default = "no fade"
        float    cardSize      = 0.42f;  ///< leaf card half-extent (world units; subcube ≈ 0.33)
        float    windStrength  = 0.05f;  ///< master wind amplitude (world units of sprig sway)
        uint32_t cardsPerVoxel = 5;      ///< leaf cards fanned per leaf subcube
        /// TreeSystemPlan phase 4 (dense-forest sprig cost): switched-world sprigs draw a depth-only pre-pass first and
        /// then light only the front card per pixel (depth >=, no write) -- same image, one lighting run per pixel
        bool     voxFoundPrepass = true;   // default ON (2026-12-07: 191 -> 28 ms sprig pass, image at the noise floor)
        /// Shared wind-field state — overwritten every frame by RenderCoordinator from the
        /// single WindSystem (grass and foliage always see identical wind). Not user-tunable
        /// here; tune via /api/debug/wind.
        WindSystem::State wind;
    };

    /// One draw record per visible foliage chunk.
    struct ChunkDraw {
        VkBuffer  buffer;   ///< arena mode: the region block's VkBuffer
        uint32_t  count;
        glm::vec3 origin;
        VkDeviceSize bindOffset = 0;  ///< 4.3 A2: arena span byte offset (0 legacy)
    };

    /// Record foliage draws. Call inside the scene render pass, after grass.
    void render(VkCommandBuffer cmd, VkDescriptorSet uboSet, const std::vector<ChunkDraw>& chunks);

    /// Record foliage SHADOW draws (dappled canopy shadows). Call inside the shadow render pass.
    /// The main per-frame descriptor set is reused; the shadow shaders statically use only the
    /// UBO + albedo array bindings, so the shadow-map sampler entry in that set is never touched.
    void renderShadow(VkCommandBuffer cmd, VkDescriptorSet uboSet, const std::vector<ChunkDraw>& chunks);

    void recreatePipeline(VkRenderPass renderPass, VkExtent2D extent);

    /// docs/VoxelFoundationPlan.md F2.3 — draw `count` leaf sprigs of the 1/8 m store (8 B instances:
    /// cell x|y<<8|z<<16|sky<<24, tex word as FoliageInstanceData) whose cell (0,0,0) min corner is at
    /// originAbs (world metres). Today's cards, params, wind and foliage.frag; voxfound_foliage.vert decodes
    /// the position. Call in the scene pass. Main view only (no shadow casting yet).
    /// F2.14c: lodHandoff > 0 = sprigs hand off to coarse leaf mass at that pyramid level by size on screen (scale
    /// lodC = VoxFound::lodScaleFromCode), dithered through foliage.frag's vFade (VoxFound::lodSprigFade).
    void renderVoxFound(VkCommandBuffer cmd, VkDescriptorSet uboSet, VkBuffer buffer, uint32_t count,
                        const glm::dvec3& originAbs, VkDeviceSize bufferOffset = 0, float lodC = 0.0f,
                        int lodHandoff = 0, int pass = 0);   // pass: 0 one lit pass, 1 depth pre-pass, 2 lit after it
    /// phase 4: the pre-pass is on AND both of its pipelines exist (else the caller draws the one lit pass)
    bool voxFoundPrepassReady();
    /// The near shadow map (docs/NearShadowCascade.md), for the leaf-cell caster's near pipeline. Caster pipelines bake
    /// a static viewport (LightingPipeline.md rule R5), so each cascade's caster is built against its own map.
    /// Call after initializeShadow. Without it the leaf cells cast into the mid map only.
    void initializeShadowNear(VkRenderPass nearShadowRenderPass, VkExtent2D nearShadowExtent);
    /// The 1/8 m sprigs' canopy shadow: each sprig's leaf CELL as one solid light-facing disc, radius cardSize, pushed
    /// cardSize away from the light (voxfound_leafcell_shadow.vert, no fragment stage). nearCascade selects the map
    /// and matrix (a specialization constant; one pipeline per cascade). The leaf CARDS never cast (since 2026-12-02:
    /// sub-texel slivers in the mid map, and in the near map 1.27 ms for card-on-card flips in the canopy).
    /// F2.8: `bufferOffset` (bytes) selects one chunk's slice of a shared buffer.
    void renderShadowVoxFoundLeafCells(VkCommandBuffer cmd, VkDescriptorSet uboSet, VkBuffer buffer, uint32_t count,
                                       const glm::dvec3& originAbs, bool nearCascade, VkDeviceSize bufferOffset = 0);

    // ---- KINEMATIC foliage (F3): leaf cards riding moving coherent fragments ----
    // A felled tree's canopy stays card-rendered while it falls: instances live in a
    // shared buffer with per-object ranges (mirrors KinematicVoxelPipeline); each draw
    // pushes model = currentTransform * translate(foliageOrigin). No wind, no shadow
    // casting (v1, disclosed). Call initializeKinematic AFTER initialize().
    bool initializeKinematic(VkRenderPass renderPass, VkExtent2D extent,
                             VkDescriptorSetLayout uboDescriptorSetLayout);
    /// Rebuild the shared kinematic-foliage instance buffer (call on manager dirty).
    void rebuildKinematicBuffer(
        const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects);
    /// Draw kinematic foliage. Call in the scene pass after the chunk foliage.
    void renderKinematic(
        VkCommandBuffer cmd, VkDescriptorSet uboSet,
        const std::unordered_map<std::string, Core::KinematicVoxelObject>& objects);

    static constexpr size_t MAX_KINEMATIC_FOLIAGE = 16384;  ///< shared instance cap

    Params&       params()       { return m_params; }
    const Params& params() const { return m_params; }

    /// Camera-relative rendering: true camera world position, set per frame before draws.
    void setCameraWorld(const glm::vec3& camPos) { m_cameraWorld = camPos; }

private:
    /// Creates the layout on first call; the pipeline goes to *outPipeline (default m_pipeline).
    void createPipeline(VkRenderPass renderPass, VkExtent2D extent, VkDescriptorSetLayout uboLayout,
                        const char* vertSpv = "foliage.vert.spv", VkPipeline* outPipeline = nullptr,
                        int variant = 0);   // 0 lit, 1 depth pre-pass, 2 lit over the pre-pass (>=, no depth write)
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const;

    VkDevice         m_device         = VK_NULL_HANDLE;
    VkPhysicalDevice m_physicalDevice = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkPipeline       m_pipeline       = VK_NULL_HANDLE;
    VkPipeline       m_shadowPipeline = VK_NULL_HANDLE;  // depth-only cutout caster (may be null)
    VkPipeline       m_voxFoundPipeline = VK_NULL_HANDLE; // F2.3 1/8 m sprigs (lazy)
    VkPipeline       m_voxFoundPrepassPipeline = VK_NULL_HANDLE;   // phase 4: depth pre-pass (lazy)
    VkPipeline       m_voxFoundOverPipeline    = VK_NULL_HANDLE;   // phase 4: lit over the pre-pass (lazy)
    bool             m_voxFoundFailedSlot[3] = {false, false, false};   // audit 2026-12-07: per pipeline
    bool voxFoundSlot(int pass);   // creates the pass's pipeline on first use; false = unavailable
    bool             m_voxFoundFailed   = false;
    VkRenderPass     m_renderPass = VK_NULL_HANDLE;       // kept for the lazy pipeline
    VkDescriptorSetLayout m_uboLayout = VK_NULL_HANDLE;
    VkExtent2D       m_extent{0, 0};
    VkPipeline       m_voxFoundLeafCellShadowPipeline[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};  // [mid, near] (lazy)
    bool             m_voxFoundLeafCellShadowFailed[2]   = {false, false};
    VkRenderPass     m_shadowRenderPass = VK_NULL_HANDLE;        // kept for lazy shadow pipelines
    VkExtent2D       m_shadowExtent{0, 0};
    VkRenderPass     m_nearShadowRenderPass = VK_NULL_HANDLE;    // the near map (initializeShadowNear)
    VkExtent2D       m_nearShadowExtent{0, 0};
    /// fragSpv == nullptr: depth-only with no fragment stage. renderPass/extent: the map the pipeline renders into.
    /// cascadeSpec >= 0: the vertex stage's specialization constant 0 (0 = mid matrix, 1 = near matrix).
    bool createShadowPipeline(const char* vertSpv, VkPipeline* outPipeline, VkRenderPass renderPass, VkExtent2D extent,
                              const char* fragSpv = "foliage_shadow.frag.spv", int cascadeSpec = -1);
    void pushVoxFoundShadow(VkCommandBuffer cmd, const glm::dvec3& originAbs);
    Params           m_params;
    glm::vec3        m_cameraWorld{0.0f};   // per-frame camera position (camera-relative rendering)

    // Kinematic foliage state (F3)
    struct KinRange { uint32_t first = 0, count = 0; };
    VkPipelineLayout m_kinPipelineLayout = VK_NULL_HANDLE;
    VkPipeline       m_kinPipeline       = VK_NULL_HANDLE;
    VkBuffer         m_kinBuffer         = VK_NULL_HANDLE;
    VkDeviceMemory   m_kinBufferMemory   = VK_NULL_HANDLE;
    std::unordered_map<std::string, KinRange> m_kinRanges;
};

} // namespace Graphics
} // namespace Phyxel
