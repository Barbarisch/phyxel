#pragma once

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include <vector>
#include <string>
#include <unordered_map>

namespace Phyxel {
    namespace Vulkan { class VulkanDevice; }
namespace UI {

/// One quad of a nine-slice image: screen rect + texture UV rect.
struct NineSliceQuad { glm::vec2 pos, size, uvMin, uvMax; };
/// Split an image of texSize px into up to 9 quads filling (pos, size): corners keep their pixel size
/// (inset = left, top, right, bottom in source px), edges stretch along one axis, the centre along both.
/// Insets that do not fit are scaled down so the corners meet. All-zero insets = one stretched quad.
std::vector<NineSliceQuad> nineSliceQuads(glm::vec2 pos, glm::vec2 size, glm::ivec2 texSize, glm::vec4 inset);

/// Per-vertex data for UI quads.
struct UIVertex {
    glm::vec2 pos;
    glm::vec2 uv;
    glm::vec4 color;
};

/// Push constants for the UI shader — maps screen coords to NDC + sampling mode.
struct UIPushConstants {
    glm::vec2 scale;     // 2.0/screenWidth, 2.0/screenHeight
    glm::vec2 translate; // -1.0, -1.0
    float     mode = 0.0f; // 0 = alpha-mask (text/rect), 1 = RGBA image tinted
};

/**
 * @brief Low-level Vulkan 2D quad renderer for custom UI.
 *
 * Batches textured/colored quads each frame and renders them
 * in a single draw call inside the post-process render pass.
 * Uses an R8 font atlas texture for text, and solid-white UV
 * region for colored rectangles.
 */
class UIRenderer {
public:
    UIRenderer(Vulkan::VulkanDevice* device, uint32_t width, uint32_t height);
    ~UIRenderer();

    /// Create Vulkan resources. Must be called after VulkanDevice is ready.
    /// renderPass should be the post-process render pass (swapchain target).
    bool initialize(VkRenderPass renderPass);

    /// Release all Vulkan resources.
    void cleanup();

    /// Recreate after swapchain resize.
    void resize(uint32_t width, uint32_t height);

    // ── Font atlas ──────────────────────────────────────────────

    /// Upload font atlas as R8 texture. Data is width*height bytes (grayscale).
    bool uploadFontAtlas(const uint8_t* pixels, uint32_t atlasWidth, uint32_t atlasHeight);

    // ── Batching API (call between beginFrame/endFrame) ─────────

    /// Start a new frame's UI batch — clears the vertex/index buffers.
    void beginFrame();

    /// Submit a colored, textured quad.
    void drawQuad(glm::vec2 pos, glm::vec2 size, glm::vec2 uvMin, glm::vec2 uvMax, glm::vec4 color);

    /// Submit a solid-color rectangle (uses a white pixel in the atlas).
    void drawRect(glm::vec2 pos, glm::vec2 size, glm::vec4 color);

    /// Submit a textured (RGBA) image quad, tinted by `tint`. textureIndex comes
    /// from loadTexture(). Falls back to a tint-colored rect if the index is invalid.
    void drawImage(glm::vec2 pos, glm::vec2 size, int textureIndex,
                   glm::vec4 tint = glm::vec4(1.0f));
    /// drawImage of a sub-rectangle (uvMin..uvMax, 0..1 from the top-left): image-atlas font glyphs.
    void drawImageUV(glm::vec2 pos, glm::vec2 size, int textureIndex, glm::vec2 uvMin, glm::vec2 uvMax,
                     glm::vec4 tint = glm::vec4(1.0f));
    /// drawImage as a nine-slice (see nineSliceQuads); inset all zero = drawImage.
    void drawImageNineSlice(glm::vec2 pos, glm::vec2 size, int textureIndex, glm::vec4 inset,
                            glm::vec4 tint = glm::vec4(1.0f));

    /// Flush the batch: upload vertices and record draw commands.
    /// Must be called inside an active render pass.
    void endFrame(VkCommandBuffer cmd);

    // ── Image textures ──────────────────────────────────────────

    /// Load a PNG into a Vulkan texture and return an index for drawImage().
    /// Cached by path (repeat calls are cheap). Returns -1 on failure.
    int loadTexture(const std::string& path);

    /// A texture the host rewrites every so often (video frames, previews): w x h RGBA8, one per owner and size. Returns an index
    /// for drawImage(), or -1.
    int createStreamTexture(int w, int h, const std::string& owner = "");   // one texture per (owner, size)
    /// Upload a new w*h*4 RGBA8 frame into a streaming texture (outside any render pass; waits for the queue).
    bool updateStreamTexture(int index, const uint8_t* rgba);
    /// Pixel size of a texture (0, 0 for an invalid index).
    glm::ivec2 textureSize(int index) const;

    /// Set the atlas UV of a solid-white texel (used by drawRect). The font owns
    /// the atlas, so it tells the renderer where its reserved white pixel is.
    void setWhitePixelUV(glm::vec2 uv) { whitePixelUV_ = uv; }

    // ── Clipping ────────────────────────────────────────────────
    // CPU clip-rect stack applied in pushQuad (every rect/image/glyph flows
    // through it). Panels push their bounds around child rendering so text
    // can never escape its box; nested panels intersect naturally.
    void pushClip(glm::vec2 pos, glm::vec2 size) {
        glm::vec4 r(pos.x, pos.y, pos.x + size.x, pos.y + size.y);
        if (!clipStack_.empty()) {                 // intersect with the parent clip
            const glm::vec4& p = clipStack_.back();
            r.x = std::max(r.x, p.x); r.y = std::max(r.y, p.y);
            r.z = std::min(r.z, p.z); r.w = std::min(r.w, p.w);
        }
        clipStack_.push_back(r);
    }
    void popClip() { if (!clipStack_.empty()) clipStack_.pop_back(); }

    // ── Appear-animation state ──────────────────────────────────
    // Same single-choke-point idea as the clip stack: a widget mid-animation
    // pushes (alpha, offset) around its own rendering and every quad it emits
    // — background, border, glyphs — fades/slides as one. Alphas multiply and
    // offsets add down the stack, so an animated child of an animated panel
    // composes. Offset applies BEFORE clipping: sliding content clips at its
    // parent panel's edge while entering, it doesn't overshoot the box.
    void pushAnim(float alpha, glm::vec2 offset) {
        float a = alpha;
        glm::vec2 o = offset;
        if (!animStack_.empty()) {
            a *= animStack_.back().first;
            o += animStack_.back().second;
        }
        animStack_.emplace_back(a, o);
    }
    void popAnim() { if (!animStack_.empty()) animStack_.pop_back(); }

    // ── Accessors ───────────────────────────────────────────────

    uint32_t getScreenWidth() const { return screenWidth_; }
    uint32_t getScreenHeight() const { return screenHeight_; }

    /// Place the HUD inside a sub-rect of the target, in target pixels.
    ///
    /// The HUD is authored in its own logical space of screenWidth_ x screenHeight_ and is mapped
    /// to NDC by the vertex push constant; the Vulkan viewport transform then lands that NDC square
    /// wherever this rect says, scaling to fit. So this is purely placement — widget layout is
    /// unaffected.
    ///
    /// Needed since the HUD moved to the post-process pass (docs/archive/UnifiedLightingPlan.md D18): the
    /// editor draws it over its DOCKED viewport image rather than the whole window. A zero/negative
    /// size means "fill the target", which is what a standalone game wants.
    void setViewportRect(float x, float y, float w, float h) {
        viewportX_ = x; viewportY_ = y; viewportW_ = w; viewportH_ = h;
    }
    /// Where the UI canvas lands in the captured frame (GET /api/screenshot is the whole window; in the editor the
    /// game view is a docked sub-rect). Logical canvas point p -> frame pixel rectOrigin + p * scale.
    bool canvasToFrame(glm::vec2 logical, glm::vec2& out) const {
        if (viewportW_ <= 0.0f || viewportH_ <= 0.0f || screenWidth_ == 0 || screenHeight_ == 0) { out = logical; return false; }
        out = {viewportX_ + logical.x * viewportW_ / static_cast<float>(screenWidth_),
               viewportY_ + logical.y * viewportH_ / static_cast<float>(screenHeight_)};
        return true;
    }

private:
    bool createPipeline(VkRenderPass renderPass);
    bool createDescriptorResources();
    bool createVertexBuffer();
    void updateDescriptorSet();

    /// Append a quad to the batch, starting a new draw run if the descriptor set
    /// or sampling mode differs from the previous quad (preserves draw order).
    void pushQuad(glm::vec2 pos, glm::vec2 size, glm::vec2 uvMin, glm::vec2 uvMax,
                  glm::vec4 color, VkDescriptorSet set, float mode);

    Vulkan::VulkanDevice* device_;
    uint32_t screenWidth_;
    uint32_t screenHeight_;

    // Sub-rect placement — see setViewportRect(). w<=0 means "fill the target".
    float viewportX_ = 0.0f, viewportY_ = 0.0f, viewportW_ = 0.0f, viewportH_ = 0.0f;

    // Vulkan resources
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout descriptorSetLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSet descriptorSet_ = VK_NULL_HANDLE;

    // Font atlas texture
    VkImage fontImage_ = VK_NULL_HANDLE;
    VkDeviceMemory fontImageMemory_ = VK_NULL_HANDLE;
    VkImageView fontImageView_ = VK_NULL_HANDLE;
    VkSampler fontSampler_ = VK_NULL_HANDLE;

    // Loaded RGBA image textures (for UIImage), each with its own descriptor set.
    struct UITexture {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkSampler sampler = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        int width = 0, height = 0;
        // Streaming textures only: a persistent mapped staging buffer.
        VkBuffer staging = VK_NULL_HANDLE;
        VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
        void* stagingMapped = nullptr;
    };
    bool makeSampled(UITexture& t, const std::string& tag);
    void uploadStaging(UITexture& t, VkImageLayout from);
    std::vector<UITexture> textures_;
    std::unordered_map<std::string, int> textureCache_;
    static constexpr uint32_t MAX_IMAGE_TEXTURES = 64;

    // Draw runs: a contiguous span of indices sharing one descriptor set + mode.
    struct DrawRun {
        VkDescriptorSet set = VK_NULL_HANDLE;
        float mode = 0.0f;
        uint32_t firstIndex = 0;
        uint32_t indexCount = 0;
    };
    std::vector<DrawRun> runs_;

    // Dynamic vertex buffer (re-uploaded each frame)
    VkBuffer vertexBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory vertexBufferMemory_ = VK_NULL_HANDLE;
    VkBuffer indexBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory indexBufferMemory_ = VK_NULL_HANDLE;
    static constexpr size_t MAX_QUADS = 8192;
    static constexpr size_t MAX_VERTICES = MAX_QUADS * 4;
    static constexpr size_t MAX_INDICES = MAX_QUADS * 6;

    // CPU-side batch
    std::vector<glm::vec4> clipStack_;   // active clip rects (x, y, xMax, yMax)
    std::vector<std::pair<float, glm::vec2>> animStack_;  // composed (alpha, offset)
    std::vector<UIVertex> vertices_;
    std::vector<uint32_t> indices_;

    glm::vec2 whitePixelUV_ = {0.0f, 0.0f};  // atlas UV of a solid-white texel (drawRect)

    bool initialized_ = false;
};

} // namespace UI
} // namespace Phyxel
