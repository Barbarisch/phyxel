#pragma once

#include "core/Types.h"
#include "vulkan/VulkanDevice.h"
#include <vulkan/vulkan.h>
#include <vector>
#include <string>

namespace Phyxel {
namespace Vulkan {

class RenderPipeline {
public:
    RenderPipeline(const VulkanDevice& device);
    ~RenderPipeline();

    // Pipeline creation
    bool createGraphicsPipeline();
    bool createGraphicsPipelineForDynamicSubcubes(); // For dynamic subcube rendering
    bool createCharacterPipeline(); // For character rendering
    bool createInstancedCharacterPipeline(); // For instanced character rendering
    bool createDebugGraphicsPipeline(); // For debug voxel visualization
    bool createDebugLinePipeline(); // For debug line/raycast visualization
    bool createOITPipeline(VkRenderPass oitRenderPass); // Weighted Blended OIT transparent pass
    VkRenderPass getOITRenderPass() const { return m_oitRenderPass; }
    bool createMirrorPipeline(VkRenderPass sceneRenderPass); // Reflective mirror surface pass
    bool createReflectionScenePipeline(VkRenderPass sceneRenderPass); // Scene rendered from reflected camera (BACK_BIT cull)
    /// Atmospheric sky + sun + moon (shaders/sky.{vert,frag}, model in shaders/atmosphere.glsl).
    /// Drawn FIRST in the scene pass with depth test and write DISABLED, so it fills the frame and
    /// geometry simply draws over it — which also retires the flat clear colour that used to stand in
    /// for a sky. Uses push constants only and binds NO descriptor sets.
    bool createSkyPipeline(VkRenderPass sceneRenderPass);
    void updateMirrorReflectionDescriptor(VkImageView reflectionView, VkSampler reflectionSampler);
    void cleanup();

    // Shader management
    bool loadShaders(const std::string& vertPath, const std::string& fragPath);
    bool loadCharacterShaders(const std::string& vertPath, const std::string& fragPath);
    bool loadInstancedCharacterShaders(const std::string& vertPath, const std::string& fragPath);
    bool loadDebugShaders(const std::string& vertPath, const std::string& fragPath);
    bool loadDebugLineShaders(const std::string& vertPath, const std::string& fragPath);

    // Pipeline state
    void bindGraphicsPipeline(VkCommandBuffer commandBuffer);
    // P-DP depth prepass (docs/PerfProgram2026-09.md). Both variants are built from the SAME state
    // as the static pipeline (buildStaticPipeline), differing only in fragment shader, depth write,
    // depth compare and colour write mask.
    //   prepass : voxel_depth.frag, depth write ON, scene compare, colour writes OFF
    //   shading : voxel.frag,       depth write OFF, or-equal compare, colour writes ON
    // docs/VoxelFoundationPlan.md F2.2 — the 1/8 m face preview: the static pipeline's state and
    // voxel.frag, with shaders/voxfound_face.vert reading the 8-byte PackedFace record
    // as the instance (F2.5) and its own layout (set 0 shared + set 1 texture table). Built on first use; false (and logged) when the .spv is missing.
    bool ensureVoxFoundPipeline(const std::string& vertSpvPath);
    VkPipeline getVoxFoundPipeline() const { return voxFoundPipeline; }
    // F2.5: the preview draws the 8 B PackedFace with no texture word; its texture comes from a material/face
    // table at set 1 (Preview.h faceTex). Bind set 0 with getGraphicsLayout() as usual (compatible), then this.
    /// F2.11: binding 1 of set 1 = the per-indirect-draw chunk origin table read by voxfound_face_mdi.vert (null = the
    /// table buffer is bound there as a placeholder; the direct-draw shader never reads it).
    /// F2.15f: the sets come from a small cache keyed by (table, origins, originsOffset), so the per-frame-slot origin
    /// tables of the compacted multidraw each keep their own set; a set is rewritten (after vkDeviceWaitIdle, as a
    /// frame in flight may still use it) only on a miss, i.e. after a region rebuild. `leafSet` is kept for callers
    /// and no longer matters (the leaf mass's origins are a different key).
    void bindVoxFoundFaceTex(VkCommandBuffer cmd, VkBuffer table, VkBuffer drawOrigins = VK_NULL_HANDLE,
                             bool leafSet = false, VkDeviceSize originsOffset = 0);
    /// F2.16: forget every cached set-1 write. The cache keys on VkBuffer HANDLES, and a buffer destroyed and made
    /// again can come back with the same handle value: a hit would then bind a set whose descriptors still hold the
    /// freed memory (a GPU read of freed memory = VK_ERROR_DEVICE_LOST, seen on preview revision changes). Call it
    /// whenever a buffer those sets point at is destroyed, with no frame in flight using them.
    void forgetVoxFoundSets();
    /// F2.11: the same pipeline state with shaders/voxfound_face_mdi.vert (chunk origin per indirect draw).
    bool ensureVoxFoundMdiPipeline(const std::string& vertSpvPath);
    VkPipeline getVoxFoundMdiPipeline() const { return voxFoundMdiPipeline; }
    /// docs/VoxelFoundationPlan.md F5.3: loose bodies (shaders/voxfound_body.vert, BodyFace instances of 12 B), the
    /// preview's layout + state; set 1 binding 1 = the body pose buffer (bindVoxFoundFaceTex with it as the origins).
    bool ensureVoxFoundBodyPipeline(const std::string& vertSpvPath);
    VkPipeline getVoxFoundBodyPipeline() const { return voxFoundBodyPipeline; }
    /// F2.14f: the coarse leaf mass, drawn with voxfound_leafmass.frag (shaded as leaf cards) through the same two
    /// vertex shaders and state. Its multidraw reads its own origin table: bindVoxFoundFaceTex(..., leafSet = true)
    /// binds a second set-1 descriptor set, so the two multidraws of one frame never rewrite a set in use.
    bool ensureVoxFoundLeafPipelines(const std::string& fragSpvPath);
    VkPipeline getVoxFoundLeafPipeline() const { return voxFoundLeafPipeline; }
    VkPipeline getVoxFoundLeafMdiPipeline() const { return voxFoundLeafMdiPipeline; }
    bool hasDepthPrepass() const { return depthPrepassPipeline != VK_NULL_HANDLE && graphicsPipelineAfterPrepass != VK_NULL_HANDLE; }
    void bindDepthPrepassPipeline(VkCommandBuffer commandBuffer);
    void bindGraphicsPipelineAfterPrepass(VkCommandBuffer commandBuffer);
    void bindCharacterPipeline(VkCommandBuffer commandBuffer);
    void bindInstancedCharacterPipeline(VkCommandBuffer commandBuffer);
    void bindDebugGraphicsPipeline(VkCommandBuffer commandBuffer);
    void bindDebugLinePipeline(VkCommandBuffer commandBuffer);
    void bindOITPipeline(VkCommandBuffer commandBuffer);
    void bindMirrorPipeline(VkCommandBuffer commandBuffer, uint32_t frameIndex, VkDescriptorSet mirrorReflDescSet);

    // Getters
    VkPipeline getGraphicsPipeline() const { return graphicsPipeline; }
    VkPipeline getCharacterPipeline() const { return characterPipeline; }
    VkPipeline getInstancedCharacterPipeline() const { return instancedCharacterPipeline; }
    VkPipeline getReflectionInstancedCharacterPipeline() const { return reflectionInstancedCharacterPipeline; }
    /// Alpha-blended, depth-write-off variant for characters with alpha < 1
    /// (RagdollCharacter::setRenderAlpha). Drawn after the opaque characters.
    VkPipeline getTranslucentInstancedCharacterPipeline() const { return translucentInstancedCharacterPipeline; }
    VkPipeline getDebugGraphicsPipeline() const { return debugGraphicsPipeline; }
    VkPipeline getDebugLinePipeline() const { return debugLinePipeline; }
    VkPipeline getOITPipeline() const { return oitPipeline; }
    /// D4 follow-up (glass on the switched world): the OIT pass over the voxfound face records -- createOITPipeline's
    /// state (blend, read-only depth, no cull) with voxfound_face.vert's instance input and layout. Rebuilt lazily after
    /// every createOITPipeline (its render pass).
    bool ensureVoxFoundOitPipeline();
    VkPipeline getVoxFoundOitPipeline() const { return voxFoundOitPipeline; }
    bool ensureVoxFoundBodyOitPipeline();   // S9b: glass shards (loose bodies) in the OIT pass
    VkPipeline getVoxFoundBodyOitPipeline() const { return voxFoundBodyOitPipeline; }
    /// D4 follow-up S3 (mirrors on the switched world): the REFLECTION pass over the voxfound faces
    /// (voxfound_face.vert + voxel.frag, back-culled: the reflected view flips winding) and the MIRROR surface pass
    /// (voxfound_face.vert + mirror_voxel_vf.frag, the reflection sampler at set 2 -- set 1 is the face table),
    /// against the scene render pass createMirrorPipeline last saw (rebuilt lazily after it).
    bool ensureVoxFoundMirrorPipelines();
    VkPipeline getVoxFoundReflectionPipeline() const { return voxFoundReflectionPipeline; }
    VkPipeline getVoxFoundMirrorPipeline() const { return voxFoundMirrorPipeline; }
    VkPipelineLayout getVoxFoundMirrorLayout() const { return voxFoundMirrorLayout; }
    VkPipeline getMirrorPipeline() const { return mirrorPipeline; }
    VkPipeline getReflectionScenePipeline() const { return reflectionScenePipeline; }
    VkPipelineLayout getMirrorPipelineLayout() const { return mirrorPipelineLayout; }
    VkPipeline       getSkyPipeline() const { return skyPipeline; }
    VkPipelineLayout getSkyPipelineLayout() const { return skyPipelineLayout; }

    /// Push-constant block for the sky pass. Mirrors the `SkyPush` block in sky.vert / sky.frag —
    /// keep the two in step. 80 bytes, well inside the 128-byte guaranteed minimum.
    /// ⚠️ toSun / toMoon point TOWARD the body. `ubo.sunDirection` is the opposite (the direction
    /// light travels); handing that over unflipped renders a permanent midnight.
    struct SkyPushConstants {
        glm::vec4 camRight;    // xyz = right * tan(fovX/2);  w = camera altitude in METRES
        glm::vec4 camUp;       // xyz = up * tan(fovY/2), signed so it carries the Vulkan Y flip
        glm::vec4 camForward;  // xyz = unit forward
        glm::vec4 toSun;
        glm::vec4 toMoon;
    };
    VkDescriptorSet getMirrorReflectionDescriptorSet() const { return mirrorReflectionDescriptorSet; }
    VkPipelineLayout getGraphicsLayout() const { return pipelineLayout; }
    VkPipelineLayout getCharacterLayout() const { return characterPipelineLayout; }
    VkPipelineLayout getInstancedCharacterLayout() const { return instancedCharacterPipelineLayout; }
    VkDescriptorSetLayout getDescriptorSetLayout() const { return descriptorSetLayout; }
    VkRenderPass getRenderPass() const { return renderPass; }

    // Render pass management
    bool createRenderPass();
    void setRenderPass(VkRenderPass pass);

private:
    const VulkanDevice& vulkanDevice;
    
    // Pipeline objects
    VkRenderPass renderPass = VK_NULL_HANDLE;
    bool ownsRenderPass = true;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipelineLayout characterPipelineLayout = VK_NULL_HANDLE;
    VkPipelineLayout instancedCharacterPipelineLayout = VK_NULL_HANDLE;
    VkPipeline graphicsPipeline = VK_NULL_HANDLE;
    VkPipeline depthPrepassPipeline = VK_NULL_HANDLE;          // P-DP: depth-only static pass
    VkPipeline graphicsPipelineAfterPrepass = VK_NULL_HANDLE;  // P-DP: static shading, no depth write
    VkShaderModule depthFragShaderModule = VK_NULL_HANDLE;     // voxel_depth.frag
    VkPipeline characterPipeline = VK_NULL_HANDLE;
    VkPipeline instancedCharacterPipeline = VK_NULL_HANDLE;
    VkPipeline reflectionInstancedCharacterPipeline = VK_NULL_HANDLE;  // FRONT_BIT variant for mirror reflection pass
    VkPipeline translucentInstancedCharacterPipeline = VK_NULL_HANDLE; // blend-enabled, depth-write-off variant
    VkPipeline debugGraphicsPipeline = VK_NULL_HANDLE;  // Debug voxel visualization pipeline
    VkPipeline debugLinePipeline = VK_NULL_HANDLE;      // Debug line/raycast visualization pipeline
    VkPipeline oitPipeline = VK_NULL_HANDLE;            // Weighted Blended OIT transparent pass
    VkShaderModule oitFragShaderModule = VK_NULL_HANDLE;
    VkPipeline voxFoundOitPipeline = VK_NULL_HANDLE;   // D4 follow-up (glass)
    VkPipeline voxFoundBodyOitPipeline = VK_NULL_HANDLE;   // S9b (glass shards)
    VkRenderPass m_oitRenderPass = VK_NULL_HANDLE;      // the pass the OIT pipelines were last built against
    VkPipeline voxFoundReflectionPipeline = VK_NULL_HANDLE;   // S3
    VkPipeline voxFoundMirrorPipeline = VK_NULL_HANDLE;       // S3
    VkPipelineLayout voxFoundMirrorLayout = VK_NULL_HANDLE;   // S3: set 0 + face table + reflection sampler
    VkShaderModule voxFoundMirrorFragModule = VK_NULL_HANDLE;
    VkRenderPass m_mirrorRenderPass = VK_NULL_HANDLE;
    VkPipeline mirrorPipeline = VK_NULL_HANDLE;          // Reflective mirror surface pass
    VkPipeline reflectionScenePipeline = VK_NULL_HANDLE; // Scene rendered from reflected camera
    VkPipelineLayout mirrorPipelineLayout = VK_NULL_HANDLE; // Layout with set 0 + set 1 (reflection)
    VkShaderModule mirrorFragShaderModule = VK_NULL_HANDLE;
    VkDescriptorSetLayout mirrorReflectionDescSetLayout = VK_NULL_HANDLE; // set 1: reflection sampler
    VkDescriptorPool mirrorDescriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet mirrorReflectionDescriptorSet = VK_NULL_HANDLE; // single, not per-frame

    // Sky / atmosphere pass. Push-constants only — no descriptor sets, no vertex or index buffer.
    VkPipeline       skyPipeline = VK_NULL_HANDLE;
    VkPipelineLayout skyPipelineLayout = VK_NULL_HANDLE;
    VkShaderModule   skyVertShaderModule = VK_NULL_HANDLE;
    VkShaderModule   skyFragShaderModule = VK_NULL_HANDLE;

    // Descriptor set layouts
    VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;

    // Shader modules
    VkShaderModule vertShaderModule = VK_NULL_HANDLE;
    VkShaderModule fragShaderModule = VK_NULL_HANDLE;
    VkShaderModule characterVertShaderModule = VK_NULL_HANDLE;
    VkShaderModule characterFragShaderModule = VK_NULL_HANDLE;
    VkShaderModule instancedCharacterVertShaderModule = VK_NULL_HANDLE;
    VkShaderModule instancedCharacterFragShaderModule = VK_NULL_HANDLE;
    VkShaderModule debugVertShaderModule = VK_NULL_HANDLE;
    VkShaderModule debugFragShaderModule = VK_NULL_HANDLE;
    VkShaderModule debugLineVertShaderModule = VK_NULL_HANDLE;
    VkShaderModule debugLineFragShaderModule = VK_NULL_HANDLE;

    // Helper functions
    VkShaderModule createShaderModule(const std::vector<char>& code);
    // One definition of the static voxel pipeline state (vertex input, cull FRONT + CCW, 1 sample,
    // dynamic viewport/scissor, pipelineLayout, renderPass) shared by the static pipeline and both
    // P-DP variants, so they cannot drift. Requires pipelineLayout and vertShaderModule to exist.
    // vertModule / instBinding / instAttrs override the static vertex shader and InstanceData layout
    // (the voxel-foundation preview pipeline); everything else stays the static pipeline's state.
    bool buildStaticPipeline(VkShaderModule fragModule, VkBool32 depthWrite, VkCompareOp depthCompare,
                             VkColorComponentFlags colorWriteMask, VkPipeline& out, const char* what,
                             VkShaderModule vertModule = VK_NULL_HANDLE,
                             const VkVertexInputBindingDescription* instBinding = nullptr,
                             const std::vector<VkVertexInputAttributeDescription>* instAttrs = nullptr,
                             VkPipelineLayout layout = VK_NULL_HANDLE);   // null = pipelineLayout
    VkShaderModule voxFoundVertModule = VK_NULL_HANDLE;
    VkPipeline voxFoundPipeline = VK_NULL_HANDLE;
    VkDescriptorSetLayout voxFoundSetLayout = VK_NULL_HANDLE;   // set 1: face texture table
    VkPipelineLayout voxFoundLayout = VK_NULL_HANDLE;           // set 0 (shared) + set 1, static push range
    VkDescriptorPool voxFoundPool = VK_NULL_HANDLE;
    struct VoxFoundSet {                                        // F2.15f: the set-1 cache (see bindVoxFoundFaceTex)
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkBuffer table = VK_NULL_HANDLE, origins = VK_NULL_HANDLE;
        VkDeviceSize offset = 0;
        uint64_t used = 0;
    };
    static constexpr uint32_t kVoxFoundSets = 16;
    VoxFoundSet voxFoundSets[kVoxFoundSets];
    uint64_t voxFoundSetTick = 0;
    VkShaderModule voxFoundMdiVertModule = VK_NULL_HANDLE;      // F2.11
    VkPipeline voxFoundMdiPipeline = VK_NULL_HANDLE;
    VkShaderModule voxFoundBodyVertModule = VK_NULL_HANDLE;     // F5.3
    VkPipeline voxFoundBodyPipeline = VK_NULL_HANDLE;
    VkShaderModule voxFoundLeafFragModule = VK_NULL_HANDLE;     // F2.14f
    VkPipeline voxFoundLeafPipeline = VK_NULL_HANDLE, voxFoundLeafMdiPipeline = VK_NULL_HANDLE;
    void createDepthPrepassPipelines();   // best effort: leaves them null (feature unavailable) on failure
    void destroyDepthPrepassPipelines();
    bool createDescriptorSetLayout();
    bool createDynamicDescriptorSetLayout();  // UBO-only layout for dynamic subcubes
    VkFormat findSupportedFormat(const std::vector<VkFormat>& candidates, VkImageTiling tiling, VkFormatFeatureFlags features);
    VkFormat findDepthFormat();
};

} // namespace Vulkan
} // namespace Phyxel
