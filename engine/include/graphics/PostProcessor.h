#pragma once

#include <future>
#include <memory>
#include <functional>
#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include <vector>
#include <memory>
#include <array>

namespace Phyxel {
    namespace Vulkan { class VulkanDevice; }
}

namespace Phyxel {
namespace Graphics {

class PostProcessor {
public:
    PostProcessor(Vulkan::VulkanDevice* device, uint32_t width, uint32_t height);
    ~PostProcessor();

    bool initialize();
    void cleanup();
    void resize(uint32_t width, uint32_t height);

    // Background sky colour the scene pass clears to (driven by DayNightCycle). Default day blue.
    void setSkyColor(const glm::vec3& c) { m_skyColor = c; }

    // Render Pass Management
    void beginSceneRenderPass(VkCommandBuffer commandBuffer);
    void endSceneRenderPass(VkCommandBuffer commandBuffer);
    
    void beginPostProcessRenderPass(VkCommandBuffer commandBuffer, VkFramebuffer swapchainFramebuffer);
    void drawQuad(VkCommandBuffer commandBuffer);
    void endPostProcessRenderPass(VkCommandBuffer commandBuffer);
    
    void draw(VkCommandBuffer commandBuffer, VkFramebuffer swapchainFramebuffer);

    // The editor does NOT call draw() -- RenderCoordinator inlines the sequence so it can slot
    // ImGui into the swapchain pass. These two ARE that sequence, split:
    //   compositeToGrade(cmd);                     // post_process.frag -> gradeImage
    //   beginPostProcessRenderPass(cmd, swapFb);
    //   drawBlit(cmd);                             // gradeImage -> swapchain
    //   <ImGui>
    //   endPostProcessRenderPass(cmd);
    // Calling drawQuad() inside the swapchain pass is now a render-pass incompatibility -- the
    // composite pipeline is built against gradeRenderPass. Symptom if you get this wrong: a blank
    // editor viewport, because nothing ever writes gradeImage.
    // Exposure + tone curve for THE frame's single tone map, which lives in post_process.frag.
    // Pushed as push constants at composite time; RenderCoordinator sets these each frame from the
    // same values it uploads to the scene UBO, so the two can never drift apart.
    void setTonemap(float exposure, int curve) { m_gradeExposure = exposure; m_gradeCurve = curve; }
    /// Motion blur and depth of field, applied in the tone-map pass (post_process.frag), after the
    /// reference engine's motion_blur / dof shaders. shutter 0 and dofOn false cost no taps.
    /// Sharpening applied to the temporally resolved image in the tone-map pass; no effect when the resolve is off.
    void setResolveSharpen(float amount, float moving) { m_resolveSharpen = amount > 0.0f ? amount : 0.0f; m_resolveSharpenMoving = moving > 0.0f ? moving : 0.0f; }
    void setLens(const glm::mat4& reproj, float shutter, bool dofOn, float focusDistance, float aperture, float p32, float p22) {
        m_lensReproj = reproj; m_lensShutter = shutter; m_lensDofOn = dofOn; m_lensFocus = focusDistance;
        m_lensAperture = aperture; m_lensP32 = p32; m_lensP22 = p22;
    }

    // Bloom knobs, live-tunable via POST /api/debug/tonemap. intensity 0 = off.
    void setBloom(float intensity, float threshold, float knee) {
        m_bloomIntensity = (intensity > 0.0f) ? intensity : 0.0f;
        if (threshold > 0.0f) m_bloomThreshold = threshold;
        if (knee >= 0.0f) m_bloomKnee = knee;
    }
    float getBloomIntensity() const { return m_bloomIntensity; }
    float getBloomThreshold() const { return m_bloomThreshold; }
    float getBloomKnee() const { return m_bloomKnee; }
    /// Upsample tent radius in texels. 1.0 = shipped.
    void  setBloomRadiusScale(float s) { m_bloomRadiusScale = (s > 0.0f) ? s : 1.0f; }
    float getBloomRadiusScale() const { return m_bloomRadiusScale; }
    /// The most one bright-pass tap may contribute above the threshold, in post-exposure units.
    /// A huge value disables the bound (the control for the firefly measurement).
    void  setBloomClampMul(float c) { m_bloomClampMul = (c > 0.0f) ? c : 0.5f; }
    void  setDitherPhase(int p) { m_ditherPhase = p & 7; }
    float getBloomClampMul() const { return m_bloomClampMul; }

    /// Tone-map dither amplitude in 8-bit output steps (1.0 = one step, triangular). 0 = off.
    void  setDither(float steps) { m_ditherAmount = (steps > 0.0f) ? steps : 0.0f; }
    float getDither() const { return m_ditherAmount; }

    /// Exposure metering. While on, the bloom downsample chain runs every frame (its alpha carries
    /// the scene's mean luminance) and its smallest level is copied to a CPU-readable buffer.
    void setMetering(bool on) { m_meterLuminance = on; }
    bool getMetering() const { return m_meterLuminance; }
    /// Centre-weighted mean scene luminance (pre-exposure radiance) from the last copy the GPU
    /// finished: five patches, the centre one weighted 4, the four quadrants 1 each. Returns false
    /// until a copy exists. A frame or two late by construction.
    bool readMeteredLuminance(float& out) const;

    void compositeToGrade(VkCommandBuffer commandBuffer);

    /// Temporal resolve (LookQualityPlan P2a, shaders/taa.frag). While on, compositeToGrade first
    /// resolves scene + transparency against the history, and bloom and the composite read that
    /// instead of the raw scene image. `reproject` maps this frame's jittered clip space to last
    /// frame's; the jitters are in clip units. Off costs nothing: the pass is not drawn and the
    /// composite reads the scene image as before.
    void setTaa(bool on, const glm::mat4& reproject, const glm::vec2& jitter, const glm::vec2& prevJitter,
                float historyWeight);
    /// Drop the history (camera cut, scene change). The next resolved frame is the current colour.
    void resetTaaHistory() { m_taaHistoryValid = false; }
    void setTaaPointSample(bool on) { m_taaPointSample = on; }
    bool getTaaPointSample() const { return m_taaPointSample; }
    void setTaaDebug(int bits) { m_taaDebug = bits & 15; }
    /// Mover velocity pass (LookQualityPlan P2b). Runs just before the resolve, only while it is on:
    /// the image is cleared, then `draw` records the tracked movers into it (mover_velocity.vert).
    /// The render pass has the velocity image as colour and the scene depth as a read-only depth test.
    VkRenderPass getMoverVelocityRenderPass() const { return taaVelocityPass; }

    /// Screen effect passes (LookQualityPlan P3-P7, PostProcessorScreenFx.cpp). Each is a fullscreen
    /// fragment pass whose set 0 is the SCENE's shared set (frame UBO, shadow maps, occupancy, probes,
    /// lights, the ScreenFx block) and whose set 1 holds four samplers: scene depth, the pass's own
    /// history (or the image it composites), scene colour, and this frame's contact image.
    /// Contact / Reflection / Shafts write a half-resolution ping-pong pair (frame f writes index f and
    /// reads 1-f); Fog blends into the scene colour. A pass that is off is not drawn and costs nothing.
    enum class FxId { Contact = 0, Reflection = 1, Shafts = 2, Fog = 3, Cover = 4, Rain = 5, Clouds = 6, CloudComposite = 7, Count = 8 };
    /// P8 cloud noise (PostProcessorClouds.cpp): generated on worker threads the first time it is asked
    /// for; false until it has been uploaded. Call once per frame while clouds are wanted.
    bool ensureCloudNoise();
    struct CloudNoiseData { std::vector<uint8_t> shape, detail, weather; };
    static constexpr uint32_t kFxCoverTexels = 256;   // P7: the weather cover map is this many texels square, in the corner of a half-resolution target
    void setFxEnabled(FxId id, bool on) { m_fx[static_cast<size_t>(id)].enabled = on; }
    void setFxPush(FxId id, const glm::vec4& a, const glm::vec4& b) { auto& f = m_fx[static_cast<size_t>(id)]; f.push[0] = a; f.push[1] = b; }
    /// True when the pass drew on the previous frame with index `1 - frameIndex`, i.e. the image the
    /// scene of frame `frameIndex` samples holds real data.
    bool fxImageReady(FxId id, uint32_t frameIndex) const { return m_fx[static_cast<size_t>(id)].written[1 - (frameIndex & 1)]; }
    bool fxAvailable(FxId id) const { return m_fx[static_cast<size_t>(id)].pipeline != VK_NULL_HANDLE; }
    void resetFxHistory() { for (auto& f : m_fx) { f.written[0] = f.written[1] = false; } }
    /// early = right after the scene pass (Contact, Reflection, Shafts); late = just before the
    /// composite (Fog).
    void renderScreenFx(VkCommandBuffer commandBuffer, uint32_t frameIndex, bool late);
    void setMoverVelocityDraw(std::function<void(VkCommandBuffer)> draw) { m_moverVelocityDraw = std::move(draw); }
    int  getTaaDebug() const { return m_taaDebug; }
    bool taaRanLastFrame() const { return m_taaRan; }
    bool taaHistoryWasValid() const { return m_taaHadHistory; }
    void drawBlit(VkCommandBuffer commandBuffer);

    /// Run the SSAO + blur passes. Call after the scene pass, before post-process.
    void renderSSAO(VkCommandBuffer commandBuffer, const glm::mat4& proj);

    /// OIT pass management — begin/end the transparent render pass.
    void beginOITRenderPass(VkCommandBuffer commandBuffer);
    void endOITRenderPass(VkCommandBuffer commandBuffer);
    VkRenderPass getOITRenderPass() const { return oitRenderPass; }

    /// WATER pass (WaterSystemV3 Phase 1) — water draws AFTER the scene pass so it can sample the
    /// scene it is blending over. The pass LOADs the scene color (blending straight into it, same
    /// visual result as drawing inside the scene pass) and binds the scene depth READ-ONLY, which
    /// is legal because both water pipelines run depthWriteEnable=FALSE. A read-only depth
    /// attachment can be depth-tested AND sampled in the fragment shader at the same time, so the
    /// shader gets scene depth (→ water thickness, soft shorelines) with no copy.
    ///
    /// Order: endSceneRenderPass → captureRefraction → begin/endWaterRenderPass → OIT → post.
    void beginWaterRenderPass(VkCommandBuffer commandBuffer);
    void endWaterRenderPass(VkCommandBuffer commandBuffer);
    VkRenderPass getWaterRenderPass() const { return waterRenderPass; }

    /// Snapshot the scene color into the half-res refraction image. Call OUTSIDE any render pass,
    /// between endSceneRenderPass and beginWaterRenderPass. The color attachment cannot be sampled
    /// while it is being written, so refraction reads this copy instead. HALF RES is deliberate:
    /// refraction is a blurred, normal-perturbed lookup, so the detail is not missed, and it cuts
    /// the per-frame copy 4x (~16.6 MB → ~4.2 MB at 1080p).
    void captureRefraction(VkCommandBuffer commandBuffer);
    VkImageView getRefractionImageView() const { return refractionImageView; }
    VkSampler   getRefractionSampler()   const { return offscreenSampler; }   // linear, clamp
    VkImageView getSceneDepthImageView() const { return depthImageView; }
    VkSampler   getSceneDepthSampler()   const { return depthSampler; }

    /// Reflection image — rendered into during the reflection pass, sampled by mirror surfaces.
    void beginReflectionRenderPass(VkCommandBuffer commandBuffer);
    void endReflectionRenderPass(VkCommandBuffer commandBuffer);
    VkImageView getReflectionImageView() const { return reflectionImageView; }
    VkSampler   getReflectionSampler()   const { return reflectionSampler; }

    // Getters
    VkRenderPass getSceneRenderPass() const { return sceneRenderPass; }
    VkRenderPass getPostProcessRenderPass() const { return postProcessRenderPass; }
    VkImageView getOffscreenImageView() const { return offscreenImageView; }

    // THE image the editor viewport should sample. getOffscreenImageView() is the RAW scene
    // image -- linear, un-composited, no bloom/SSAO/OIT. Sampling that is why post-process
    // defects shipped unseen for years. Point viewports here instead.
    VkImageView getGradeImageView() const { return gradeImageView; }
    VkSampler getOffscreenSampler() const { return offscreenSampler; }

    // SSAO is OFF by default because its output is currently UNUSED: post_process.frag
    // binds ssaoTex but the SSAO multiply is disabled (see the shader's header comment),
    // and the scene shader never samples it. Running the pass was ~3 ms of GPU for a
    // result nothing reads. Re-enable this (set true) at the same time the post-process
    // SSAO multiply is fixed and re-enabled, so the cost buys a visible result.
    bool ssaoEnabled = false;

private:
    Vulkan::VulkanDevice* device;
    uint32_t width;
    uint32_t height;
    glm::vec3 m_skyColor{0.45f, 0.65f, 0.95f};  // scene-pass clear colour (day blue default)

    // Offscreen Resources
    VkImage offscreenImage = VK_NULL_HANDLE;
    VkDeviceMemory offscreenImageMemory = VK_NULL_HANDLE;
    VkImageView offscreenImageView = VK_NULL_HANDLE;
    VkSampler offscreenSampler = VK_NULL_HANDLE;
    
    VkImage depthImage = VK_NULL_HANDLE;
    VkDeviceMemory depthImageMemory = VK_NULL_HANDLE;
    VkImageView depthImageView = VK_NULL_HANDLE;
    VkSampler depthSampler = VK_NULL_HANDLE;

    VkFramebuffer sceneFramebuffer = VK_NULL_HANDLE;
    VkRenderPass sceneRenderPass = VK_NULL_HANDLE;

    // Bloom pyramid (shaders/bloom.frag). Level i is the frame halved i+1 times. `bloomDown` is the
    // downsample chain, `bloomUp` the upsample chain (one level shorter: the smallest level is only
    // ever a source). post_process.frag samples bloomUp[0].
    static constexpr uint32_t kBloomLevels = 5;      // the reference engine's count
    struct BloomLevel {
        VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE; VkFramebuffer framebuffer = VK_NULL_HANDLE;
        uint32_t w = 1, h = 1;
    };
    std::array<BloomLevel, kBloomLevels> bloomDown;
    std::array<BloomLevel, kBloomLevels - 1> bloomUp;
    std::array<VkDescriptorSet, kBloomLevels> bloomDownSets{};      // [i]: source of downsample i
    std::array<VkDescriptorSet, kBloomLevels - 1> bloomUpSets{};    // [i]: sources of upsample i
    BloomLevel bloomStreak;                    // level-0 size: bloomUp[0] with its sideways streak; what the composite adds
    VkDescriptorSet bloomStreakSet = VK_NULL_HANDLE;
    void destroyBloomLevels();
    // Metering readback: the smallest downsample level, copied each metered frame.
    static constexpr VkDeviceSize kMeterBufferBytes = 256 * 1024;
    VkBuffer meterBuffer = VK_NULL_HANDLE;
    VkDeviceMemory meterMemory = VK_NULL_HANDLE;
    void* meterMapped = nullptr;
    uint32_t m_meterW = 0, m_meterH = 0;     // size of the level last recorded for copy
    uint32_t m_meterFramesRecorded = 0;
    VkRenderPass blurRenderPass = VK_NULL_HANDLE;
    VkPipeline blurPipeline = VK_NULL_HANDLE;
    VkPipelineLayout blurPipelineLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout blurDescriptorSetLayout = VK_NULL_HANDLE;

    // Grade Resources -- the composited, tone-mapped image.
    // post_process.frag renders HERE, not to the swapchain; the swapchain pass is then a plain
    // blit of this image. Both the editor viewport and a packaged game therefore show the same
    // composited pixels. Same format as the scene image (R16G16B16A16_SFLOAT) so pointing the
    // editor at it is a drop-in swap for offscreenImageView.
    VkImage gradeImage = VK_NULL_HANDLE;
    VkDeviceMemory gradeImageMemory = VK_NULL_HANDLE;
    VkImageView gradeImageView = VK_NULL_HANDLE;
    VkFramebuffer gradeFramebuffer = VK_NULL_HANDLE;
    VkRenderPass gradeRenderPass = VK_NULL_HANDLE;

    // Blit (grade image -> swapchain)
    VkDescriptorSetLayout blitDescriptorSetLayout = VK_NULL_HANDLE;
    VkDescriptorSet blitDescriptorSet = VK_NULL_HANDLE;
    VkPipelineLayout blitPipelineLayout = VK_NULL_HANDLE;
    VkPipeline blitPipeline = VK_NULL_HANDLE;

    // Must match the GradePush block in post_process.frag.
    struct GradePush { float exposure; int curve; float bloom; float dither; int phase; int oitDone;
                       float shutter; float maxMotion;      // motion blur: share of the frame the shutter is open, cap in pixels
                       glm::mat4 reproj;                    // this frame's (ndc, depth) -> last frame's clip (camera motion only)
                       glm::vec4 dof;                       // 1 / focus distance (<= 0: auto), blur pixels per unit of 1/distance, max radius px, on
                       glm::vec4 lens;                      // P[3][2], P[2][2] (distance from depth), texel width, texel height
                       glm::vec4 extra; };                  // x sharpening after the temporal resolve (0 = off), y added per unit of reactive share

    // Temporal resolve. Two colour + depth targets, written alternately: this frame writes one and
    // reads the other as history. The composite and the first bloom downsample each have one extra
    // descriptor set per target, because which target holds the resolved frame alternates.
    struct TaaTarget {
        VkImage color = VK_NULL_HANDLE; VkDeviceMemory colorMemory = VK_NULL_HANDLE; VkImageView colorView = VK_NULL_HANDLE;
        VkImage depth = VK_NULL_HANDLE; VkDeviceMemory depthMemory = VK_NULL_HANDLE; VkImageView depthView = VK_NULL_HANDLE;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
    };
    std::array<TaaTarget, 2> taaTargets;
    VkRenderPass taaRenderPass = VK_NULL_HANDLE;
    VkPipeline taaPipeline = VK_NULL_HANDLE;
    VkPipelineLayout taaPipelineLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout taaDescriptorSetLayout = VK_NULL_HANDLE;
    std::array<VkDescriptorSet, 2> taaSets{};            // [i]: inputs when WRITING target i
    std::array<VkDescriptorSet, 2> compositeTaaSets{};   // [i]: the composite reading target i
    std::array<VkDescriptorSet, 2> bloomTaaSets{};       // [i]: bloom's first downsample reading target i
    // Must match the TaaPush block in taa.frag.
    struct TaaPush { glm::mat4 reproject; glm::vec2 jitter; glm::vec2 prevJitter; glm::vec2 extent;
                     float historyWeight; int flags; };
    TaaPush m_taaPush{};
    bool m_taaEnabled = false;
    bool m_taaPointSample = false;   // debug: current colour without the unjitter resample
    int  m_taaDebug = 0;             // debug bits, shifted into TaaPush.flags: 1 show the mover mask, 2 bilinear current (the reference), 4 ignore the mask, 8 ignore the mover velocity image
    VkRenderPass taaVelocityPass = VK_NULL_HANDLE;
    VkImage taaVelocityImage = VK_NULL_HANDLE;
    VkDeviceMemory taaVelocityMemory = VK_NULL_HANDLE;
    VkImageView taaVelocityView = VK_NULL_HANDLE;
    VkFramebuffer taaVelocityFramebuffer = VK_NULL_HANDLE;
    std::function<void(VkCommandBuffer)> m_moverVelocityDraw;
    bool m_taaHistoryValid = false;
    bool m_taaRan = false, m_taaHadHistory = false;
    uint32_t m_taaWrite = 0;      // target this frame's resolve writes
    int  m_resolvedTarget = -1;   // target holding this frame's resolved colour, or -1 = the scene image
    struct FxPass {
        const char* frag = nullptr; bool blendsIntoScene = false; uint32_t fixedSize = 0;   // fixedSize: draw only this square (0 = the whole target)
        bool enabled = false; bool written[2] = {false, false};
        VkImage image[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE}; VkDeviceMemory memory[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkImageView view[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE}; VkFramebuffer framebuffer[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        VkPipeline pipeline = VK_NULL_HANDLE; VkDescriptorSet sets[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
        glm::vec4 push[2] = {glm::vec4(0.0f), glm::vec4(0.0f)};
    };
    std::array<FxPass, 8> m_fx;
    VkImage cloudNoiseImage[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE}; VkDeviceMemory cloudNoiseMemory[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkImageView cloudNoiseView[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE}; VkSampler cloudNoiseSampler = VK_NULL_HANDLE;
    std::future<std::shared_ptr<CloudNoiseData>> m_cloudNoiseJob; bool m_cloudNoiseReady = false;
    bool createCloudNoiseImages(); void destroyCloudNoise();
    uint32_t fxWidth = 0, fxHeight = 0;   // half resolution, rounded up
    uint32_t m_fxFrameCounter = 0;
    VkRenderPass fxTargetPass = VK_NULL_HANDLE, fxBlendPass = VK_NULL_HANDLE;
    VkFramebuffer fxBlendFramebuffer = VK_NULL_HANDLE;
    VkPipelineLayout fxPipelineLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout fxSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool fxPool = VK_NULL_HANDLE;
    VkSampler fxLinearSampler = VK_NULL_HANDLE, fxNearestSampler = VK_NULL_HANDLE;
    // Weather cover map (P7): the highest solid height per column around the viewer.
    VkImage fxCoverImage = VK_NULL_HANDLE; VkDeviceMemory fxCoverMemory = VK_NULL_HANDLE; VkImageView fxCoverView = VK_NULL_HANDLE;
    struct FxPush { glm::vec4 a; glm::vec4 b; glm::ivec4 c; };   // c: x history valid, y frame index, z frame counter, w spare
    bool createFxStatic();            // render passes, layouts, pipelines, samplers, pool, sets
    bool createFxSized();             // images, views, framebuffers
    void destroyFxSized();
    void updateFxDescriptorSets();    // MUST run after every resize; also re-points the scene's bindings 15-17
    void cleanupFx();

    bool createTaaRenderPass();
    bool createTaaPipeline();
    bool createTaaDescriptorSets();
    bool createTaaResources();        // size-dependent: images, views, framebuffers
    void destroyTaaSizedResources();
    void updateTaaDescriptorSets();   // MUST run after every resize
    void cleanupTaa();
    void renderTaa(VkCommandBuffer commandBuffer);
    float m_resolveSharpen = 0.0f, m_resolveSharpenMoving = 0.0f;
    glm::mat4 m_lensReproj{1.0f};
    float m_lensShutter = 0.0f, m_lensFocus = 0.0f, m_lensAperture = 0.02f, m_lensP32 = 0.0f, m_lensP22 = 0.0f;
    bool  m_lensDofOn = false;
    float m_gradeExposure = 8.0f;   // mirrors RenderCoordinator's calibrated default
    int   m_gradeCurve = 1;         // 1 = AgX

    // Must match the BloomPush block in bloom.frag.
    struct BloomPush { int mode; float threshold; float knee; float ceiling; float meterCap; float radius; };
    // Bloom. Threshold, knee and the per-tap bound are authored in POST-EXPOSURE units (1.0 = "this
    // would clip a linear display") and divided by exposure before they reach the shader, because the
    // scene target holds physical radiance. Intensity 0 skips the whole pyramid.
    float m_bloomThreshold = 1.0f;
    float m_bloomKnee = 0.0f;         // 0 = hard threshold, as the reference
    float m_bloomIntensity = 0.0f;
    float m_bloomRadiusScale = 1.0f;  // upsample tent radius, in texels of the level being upsampled
    float m_bloomClampMul = 0.5f;     // the ceiling: the most of a pixel's excess over the threshold that blooms
    int   m_ditherPhase = 0;          // 0..7
    float m_ditherAmount = 0.0f;      // tone-map dither, in 8-bit output steps; 0 = off
    bool  m_meterLuminance = false;   // run the downsample chain for metering even with bloom off

    // Post Process Resources
    VkRenderPass postProcessRenderPass = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorSetLayout = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout = VK_NULL_HANDLE;
    VkPipeline pipeline = VK_NULL_HANDLE;

    // SSAO Resources
    VkImage ssaoImage = VK_NULL_HANDLE;
    VkDeviceMemory ssaoImageMemory = VK_NULL_HANDLE;
    VkImageView ssaoImageView = VK_NULL_HANDLE;
    VkFramebuffer ssaoFramebuffer = VK_NULL_HANDLE;
    VkRenderPass ssaoRenderPass = VK_NULL_HANDLE;
    VkPipeline ssaoPipeline = VK_NULL_HANDLE;
    VkPipelineLayout ssaoPipelineLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout ssaoDescriptorSetLayout = VK_NULL_HANDLE;
    VkDescriptorSet ssaoDescriptorSet = VK_NULL_HANDLE;

    // SSAO Blur Resources
    VkImage ssaoBlurImage = VK_NULL_HANDLE;
    VkDeviceMemory ssaoBlurImageMemory = VK_NULL_HANDLE;
    VkImageView ssaoBlurImageView = VK_NULL_HANDLE;
    VkFramebuffer ssaoBlurFramebuffer = VK_NULL_HANDLE;
    VkPipeline ssaoBlurPipeline = VK_NULL_HANDLE;
    VkPipelineLayout ssaoBlurPipelineLayout = VK_NULL_HANDLE;
    VkDescriptorSetLayout ssaoBlurDescriptorSetLayout = VK_NULL_HANDLE;
    VkDescriptorSet ssaoBlurDescriptorSet = VK_NULL_HANDLE;
    VkSampler ssaoSampler = VK_NULL_HANDLE;

    // OIT (Weighted Blended Order-Independent Transparency)
    VkImage oitAccumImage = VK_NULL_HANDLE;
    VkDeviceMemory oitAccumImageMemory = VK_NULL_HANDLE;
    VkImageView oitAccumImageView = VK_NULL_HANDLE;
    VkImage oitRevealImage = VK_NULL_HANDLE;
    VkDeviceMemory oitRevealImageMemory = VK_NULL_HANDLE;
    VkImageView oitRevealImageView = VK_NULL_HANDLE;
    VkSampler oitSampler = VK_NULL_HANDLE;
    VkRenderPass oitRenderPass = VK_NULL_HANDLE;
    VkFramebuffer oitFramebuffer = VK_NULL_HANDLE;

    bool createOITResources();
    bool createOITRenderPass();
    void cleanupOITResources();

    // Water pass (WaterSystemV3 Phase 1). The pass draws into the EXISTING offscreen color +
    // depth images (no images of its own); only the refraction snapshot is new storage.
    VkRenderPass   waterRenderPass   = VK_NULL_HANDLE;
    VkFramebuffer  waterFramebuffer  = VK_NULL_HANDLE;
    VkImage        refractionImage       = VK_NULL_HANDLE;
    VkDeviceMemory refractionImageMemory = VK_NULL_HANDLE;
    VkImageView    refractionImageView   = VK_NULL_HANDLE;
    uint32_t       refractionWidth = 0, refractionHeight = 0;

    bool createWaterRenderPass();
    bool createWaterResources();       // refraction image + water framebuffer (size-dependent)
    void cleanupWaterSizedResources(); // resize path: images/views/framebuffer only

    // Reflection image (rendered from reflected camera, sampled by mirror surfaces)
    VkImage reflectionImage = VK_NULL_HANDLE;
    VkDeviceMemory reflectionImageMemory = VK_NULL_HANDLE;
    VkImageView reflectionImageView = VK_NULL_HANDLE;
    VkImage reflectionDepthImage = VK_NULL_HANDLE;
    VkDeviceMemory reflectionDepthMemory = VK_NULL_HANDLE;
    VkImageView reflectionDepthView = VK_NULL_HANDLE;
    VkSampler reflectionSampler = VK_NULL_HANDLE;
    VkFramebuffer reflectionFramebuffer = VK_NULL_HANDLE;

    bool createReflectionResources();
    void cleanupReflectionResources();

    // Helpers
    bool createOffscreenResources();
    bool createBloomResources(uint32_t width, uint32_t height);
    bool createSceneRenderPass();
    bool createBlurRenderPass();
    bool createSceneFramebuffer();
    bool createBlurFramebuffers(uint32_t width, uint32_t height);
    bool createPostProcessRenderPass();
    bool createGradeRenderPass();
    bool createGradeResources();       // size-dependent: image + view + framebuffer
    bool createBlitDescriptorSetLayout();
    bool createBlitPipeline();
    bool createBlitDescriptorSet();
    void updateBlitDescriptor();       // re-point at gradeImageView (MUST run after every resize)
    void beginGradeRenderPass(VkCommandBuffer commandBuffer);
    bool createDescriptorSetLayout();
    bool createBlurDescriptorSetLayout();
    bool createPipeline();
    bool createBlurPipeline();
    bool createDescriptorPool();
    bool createDescriptorSet();
    bool createBlurDescriptorSets();
    void updateDescriptorSet();
    void updateBlurDescriptorSets();
    
    void renderBloom(VkCommandBuffer commandBuffer);

    bool createSSAOResources();
    bool createSSAORenderPass();
    bool createSSAOPipeline();
    bool createSSAODescriptors();
    bool createSSAOBlurPipeline();
    bool createSSAOBlurDescriptors();
    void updateSSAODescriptors();
    void cleanupSSAOResources();      // full teardown (shutdown): size-independent + sized
    void cleanupSSAOSizedResources(); // resize: only size-dependent images/views/framebuffers/samplers
};

} // namespace Graphics
} // namespace Phyxel
