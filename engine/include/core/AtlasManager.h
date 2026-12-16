#pragma once

#include <string>
#include <vector>
#include <cstdint>
#include <functional>
#include <glm/glm.hpp>

namespace Phyxel {
namespace Vulkan { class VulkanDevice; }

namespace Core {

class MaterialRegistry;

/// Manages the voxel texture set: builds from source PNGs, hot-reloads at runtime.
/// Works with MaterialRegistry for material→texture slot mapping and VulkanDevice for GPU
/// texture upload + SSBO updates.
///
/// Texture container = two sampler2DArrays (mixed-resolution split):
///   class 0 = 512px  (terrain / standard materials)
///   class 1 = 1024px (objects / building detail; materials with "resolution":1024)
/// The per-face textureIndex (u16) encodes the class in bit 15 (RES_CLASS_BIT) and the
/// within-class array layer in bits 0..14 (see MaterialRegistry). Each class is BC7-encoded
/// and cached independently. `pixels` is stored layer-major (layer = within-class index).
class AtlasManager {
public:
    static constexpr int TEXTURE_SIZE = 512;       // class 0 layer size
    static constexpr int TEXTURE_SIZE_HI = 1024;   // class 1 layer size
    static constexpr int NUM_CLASSES = 2;
    static constexpr int PADDING = 1;            // Legacy (unused by array path)
    static constexpr int CELL_SIZE = TEXTURE_SIZE + 2 * PADDING; // legacy
    static constexpr int TEXTURES_PER_ROW = 6;   // Legacy (unused by array path)
    static constexpr int MAX_ATLAS_SIZE = 2048;  // Legacy (unused by array path)

    /// One resolution class's CPU-side build (RGBA layers + BC7-compressed mip chain).
    struct AtlasInfo {
        int atlasWidth = 0;                // = baseSize (per-layer dimensions)
        int atlasHeight = 0;               // = baseSize
        int baseSize = TEXTURE_SIZE;       // layer size for this class (512 or 1024)
        int textureCount = 0;
        int layerCount = 0;                // texture array layer count for this class
        std::vector<uint8_t> pixels;       // albedo RGBA, LAYER-MAJOR (layer = within-class index)
        std::vector<glm::vec4> uvBounds;   // Per-layer full-tile bounds (0,0,1,1); SSBO metadata only
        // BC7-compressed albedo mip chain (set by encodeBC7). Layout: for each mip level (level 0
        // first), all layers contiguous, each layer = ceil(dim/4)^2 * 16 bytes.
        std::vector<uint8_t> bc7Data;
        std::vector<size_t>  bc7LevelOffsets;
        int                  bc7MipLevels = 0;

        // Normal+roughness map (RGB = tangent-space normal, A = roughness), parallel layers.
        std::vector<uint8_t> nrPixels;     // RGBA, layer-major; flat normal where no sidecar
        std::vector<uint8_t> nrBc7Data;    // BC7-UNORM compressed mip chain
        std::vector<size_t>  nrBc7LevelOffsets;
        int                  nrBc7MipLevels = 0;
        /// G-114 (2026-09-16): both maps came from the BC7 disk cache and the source PNGs
        /// were NOT decoded (`pixels`/`nrPixels` are empty until ensurePixels()).
        bool                 fromCache = false;
    };

    AtlasManager();
    ~AtlasManager();

    static AtlasManager& instance() {
        static AtlasManager s;
        return s;
    }

    /// Set the directory containing source PNGs (e.g. "resources/textures/source")
    void setSourceDirectory(const std::string& dir) { sourceDirectory_ = dir; }

    /// A game project's resources/ folder (empty = none). Its textures/source PNGs are found
    /// before the engine's (same file name = the project's wins), and its materials.json and
    /// PNGs are part of the BC7 cache key, so editing them re-encodes.
    void setProjectResourcesDir(const std::string& dir) { projectResourcesDir_ = dir; }
    const std::string& projectResourcesDir() const { return projectResourcesDir_; }

    /// Where a source PNG is read from: the project's textures/source if it has the file,
    /// else the engine's source directory.
    std::string sourcePath(const std::string& file) const;

    /// Build both resolution-class arrays from MaterialRegistry + source PNGs. With a valid
    /// BC7 cache for a class (albedo + normal/rough) the PNG decode is SKIPPED - the encoded
    /// mip chains upload directly (boot: ~30 s of decode + encode -> a file read). Pass
    /// `forceDecode` to always decode (hot reload / editing).
    bool buildAtlas(bool forceDecode = false);
    /// Decode a class's source PNGs on demand (the pixel-level editing paths need them).
    void ensurePixels(int resClass);
    /// Content-keyed hash of a class's inputs (source PNG names, sizes, head+tail bytes;
    /// materials.json content; format version; base size). Public for tests: it must NOT
    /// change when only modification times change (a build copies resources/ with fresh
    /// mtimes, which made every post-build boot re-encode 550 MB of BC7).
    uint64_t computeSourceHash(int resClass) const;

    /// Get a resolution class's build info (0 = 512, 1 = 1024). Default = class 0.
    const AtlasInfo& getAtlasInfo(int resClass = 0) const { return atlas_[resClass & 1]; }

    /// Number of texture array layers in class 0 (512).
    int getLayerCount() const { return atlas_[0].layerCount; }

    /// forceDecode=false reuses a matching BC7 cache (a project switch); true re-decodes (edits).
    bool hotReload(Vulkan::VulkanDevice* device, bool forceDecode = true);
    bool reloadMaterial(const std::string& materialName, Vulkan::VulkanDevice* device);

    /// Write a single texture slot's pixel data (encoded textureIndex → class + layer).
    /// pixels must be (class baseSize)² * 4 bytes RGBA.
    bool updateTextureSlot(int slotIndex, const uint8_t* pixels);

    /// Upload both class arrays to the Vulkan texture images (binding 1 = 512, binding 5 = 1024).
    bool uploadToGPU(Vulkan::VulkanDevice* device);

    /// Update the atlas-metadata SSBO (per-class layer counts + fallback index).
    void updateUVSSBO(Vulkan::VulkanDevice* device);

    bool saveAtlasPNG(const std::string& path) const;

    /// Get pixel data for a specific encoded texture slot. Size = (class baseSize)² * 4.
    std::vector<uint8_t> getTextureSlotPixels(int slotIndex) const;

    static void calcAtlasDimensions(int textureCount, int& outWidth, int& outHeight);

private:
    /// Load a PNG, resampling to `size` x `size` RGBA. Empty vector on failure.
    std::vector<uint8_t> loadPNG(const std::string& path, int size) const;

    /// Generate a size x size magenta/black fallback texture.
    std::vector<uint8_t> generateFallbackTexture(int size) const;

    /// Build one resolution class: cache-first (BC7 chains loaded, decode skipped) unless
    /// `forceDecode`; otherwise decode the source PNGs into the RGBA layer arrays.
    bool buildClass(int resClass, bool forceDecode);
    /// The PNG decode into `pixels` / `nrPixels` (the pre-cache buildClass body).
    void decodeClassPixels(int resClass);

    /// Blit one layer's RGBA into a class array (dst = the target layer buffer) at `layer`.
    void blitLayer(std::vector<uint8_t>& dst, int baseSize, int layer, const uint8_t* texPixels);

    /// BC7-encode a layer-major RGBA buffer into a compressed mip chain (level-major /
    /// layer-minor, multithreaded across layers). Used for both albedo and normal/roughness.
    static void bc7EncodeLayers(const std::vector<uint8_t>& src, int baseSize, int layers,
                                std::vector<uint8_t>& outData,
                                std::vector<size_t>& outOffsets, int& outMips);

    // Per-class, per-map BC7 disk cache, keyed by a hash of the source textures + materials.json
    // + format version + class base size, so a map is re-encoded only when its inputs change.
    static constexpr uint32_t BC7_CACHE_VERSION = 4;  // 4: content-keyed hash (G-114)
    bool loadBC7File(const std::string& path, uint64_t hash, int baseSize, int layerCount,
                     std::vector<uint8_t>& outData, std::vector<size_t>& outOffsets, int& outMips) const;
    void writeBC7File(const std::string& path, uint64_t hash, int baseSize, int layerCount,
                      const std::vector<uint8_t>& data, const std::vector<size_t>& offsets, int mips) const;

    std::string sourceDirectory_ = "resources/textures/source";
    std::string projectResourcesDir_;
    AtlasInfo atlas_[NUM_CLASSES];   // [0] = 512, [1] = 1024
};

} // namespace Core
} // namespace Phyxel
