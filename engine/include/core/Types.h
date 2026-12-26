#pragma once

#include <vulkan/vulkan.h>
#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <vector>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <chrono>
#include "core/Cube.h"

namespace Phyxel {

// Hash function for glm::ivec3 to use in unordered_map
struct IVec3Hash {
    std::size_t operator()(const glm::ivec3& v) const {
        return std::hash<int>()(v.x) ^ (std::hash<int>()(v.y) << 1) ^ (std::hash<int>()(v.z) << 2);
    }
};

// Unified voxel location system for O(1) hover detection
struct VoxelLocation {
    enum Type { EMPTY, CUBE, SUBDIVIDED };
    
    Type type = EMPTY;
    glm::ivec3 localPos{-1};        // Local position within chunk
    glm::ivec3 worldPos{-1};        // World position for convenience
    glm::ivec3 subcubePos{-1};      // Only valid if type == SUBDIVIDED
    glm::ivec3 microcubePos{-1};    // Only valid if hovering over a microcube
    
    // Face information for cube placement (carried over from raycast)
    int hitFace = -1;               // Which face was hit: 0=+X, 1=-X, 2=+Y, 3=-Y, 4=+Z, 5=-Z
    glm::vec3 hitNormal{0};         // Surface normal of hit face
    glm::vec3 hitPoint{0};          // Exact point where ray hit the voxel (for subcube/microcube placement)
    
    VoxelLocation() = default;
    
    bool isValid() const { return type != EMPTY; }   // (the owning-Chunk pointer went with D4)
    bool isSubcube() const { return type == SUBDIVIDED && subcubePos != glm::ivec3(-1) && microcubePos == glm::ivec3(-1); }
    bool isMicrocube() const { return type == SUBDIVIDED && microcubePos != glm::ivec3(-1); }
    bool isCube() const { return type == CUBE; }
    
    // Equality comparison for hover change detection
    bool operator==(const VoxelLocation& other) const {
        return localPos == other.localPos &&  
               worldPos == other.worldPos &&
               subcubePos == other.subcubePos &&
               microcubePos == other.microcubePos &&
               type == other.type;
    }
    
    bool operator!=(const VoxelLocation& other) const {
        return !(*this == other);
    }
    
    // Get the world position where a new cube should be placed adjacent to this face
    glm::ivec3 getAdjacentPlacementPosition() const;
};

// Core vertex structure
struct Vertex {
    uint32_t vertexID;  // Simple vertex ID (0-7)

    static VkVertexInputBindingDescription getBindingDescription();
    static std::array<VkVertexInputAttributeDescription, 1> getAttributeDescriptions();
};

// Instance data for rendering - compressed format with texture support
struct InstanceData {
    uint32_t packedData;      // 15 bits position (5+5+5), 6 bits face mask, 11 bits available for future features
    uint16_t textureIndex;    // Texture atlas index (0-65535)
    uint16_t reserved;        // Flags: bit0 emissive, bit1 transparent, bits2-9 alpha, bit10 mirror, bits11-14 damage
    // U7: bits0-15 USED TO carry 4 per-corner skylight nibbles. Sky is traced per fragment now
    // (M3/M4), so those bits are free. Bits 16-31 are the fine-face-merge extents and are LIVE --
    // shadow.vert reads this attribute for them, which is why the field cannot be removed.
    uint32_t light = 0;
    uint32_t tint = 0xFFFFFFu; // Per-voxel 0xRRGGBB tint multiplier (0xFFFFFF = none). Decouples color
                               // from material (docs/VoxelAppearanceModel.md). MUST also be mirrored in
                               // Phyxel::Vulkan::InstanceData (vulkan/VulkanDevice.h) — see [[dual struct]].
    // Total: 16 bytes (was 24; U7 removed the two dead block-light words)

    static VkVertexInputBindingDescription getBindingDescription();
    static std::array<VkVertexInputAttributeDescription, 5> getAttributeDescriptions();  // + tint
};

// Grass blade instance — ONE per exposed grass-topped voxel (material Grass/GrassForest/
// GrassSavanna with an exposed +Y face). The vertex shader (grass.vert) procedurally fans each
// instance into a small clump of blades via gl_VertexIndex, so the per-chunk buffer stays tiny
// (8 bytes/voxel). Colour is derived from the voxel's grass-top texture; wind + sprout-in growth
// come from UBO.elapsedTime. Lightweight, cutout (alpha-tested), no physics. See the grass plan.
struct GrassInstanceData {
    // packed: bits 0-4 x | 5-9 y | 10-14 z (local 0-31)  |  15-18 skylight(0-15)
    //         | 19-22 blockR | 23-26 blockG | 27-30 blockB (each 0-15)
    uint32_t packed = 0;
    // low 16 bits: grass top-face texture-array index (colour source, class bit 15 + layer).
    // bits 16-19: edge-ness — count (0-8) of horizontal neighbour columns that are also
    //             grass-topped within a ±1 step, baked at mesh time (world-look C4). grass.vert
    //             tapers blade height toward 0 neighbours so lawns end in a fringe, not a cliff.
    // bits 20-22: SINK -- how many 1/8 m voxels the ground top lies below the cube top (VoxelFoundationPlan F7.29, the
    //             switched world's 1/8 m ground; 0 = today's whole-cube top). bits 23-31: reserved.
    uint32_t tex = 0;
    // Total: 8 bytes

    static VkVertexInputBindingDescription getBindingDescription() {
        VkVertexInputBindingDescription b{};
        b.binding   = 0;   // grass uses no vertex buffer; instance data is binding 0
        b.stride    = sizeof(GrassInstanceData);
        b.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
        return b;
    }
    static std::array<VkVertexInputAttributeDescription, 2> getAttributeDescriptions() {
        std::array<VkVertexInputAttributeDescription, 2> a{};
        a[0].binding = 0; a[0].location = 0; a[0].format = VK_FORMAT_R32_UINT; a[0].offset = offsetof(GrassInstanceData, packed);
        a[1].binding = 0; a[1].location = 1; a[1].format = VK_FORMAT_R32_UINT; a[1].offset = offsetof(GrassInstanceData, tex);
        return a;
    }
};

// Foliage card instance — ONE per exposed billboarded-leaf SUBCUBE (materials flagged
// "billboarded": Leaf/LeafBirch/…). The vertex shader (foliage.vert) fans each instance into a
// small clustered sprig of rounded cutout leaf cards in hashed 3D orientations, filling the
// subcube's volume so the tree's silhouette envelope is preserved. Colour from the leaf texture;
// wind from UBO.elapsedTime. Cutout (opaque pass, no OIT). Sibling of GrassInstanceData. 8 bytes.
struct FoliageInstanceData {
    // packed: bits 0-4 x |5-9 y |10-14 z (parent cube local 0-31)  |15-16 sx |17-18 sy |19-20 sz
    //         (subcube local 0-2)  |21-24 skylight (0-15)
    uint32_t packed = 0;
    // tex: low 16 = leaf texture-array index (colour source)  |16-19 blockR |20-23 blockG |24-27 blockB
    uint32_t tex = 0;
    // Total: 8 bytes

    static VkVertexInputBindingDescription getBindingDescription() {
        VkVertexInputBindingDescription b{};
        b.binding   = 0;
        b.stride    = sizeof(FoliageInstanceData);
        b.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
        return b;
    }
    static std::array<VkVertexInputAttributeDescription, 2> getAttributeDescriptions() {
        std::array<VkVertexInputAttributeDescription, 2> a{};
        a[0].binding = 0; a[0].location = 0; a[0].format = VK_FORMAT_R32_UINT; a[0].offset = offsetof(FoliageInstanceData, packed);
        a[1].binding = 0; a[1].location = 1; a[1].format = VK_FORMAT_R32_UINT; a[1].offset = offsetof(FoliageInstanceData, tex);
        return a;
    }
};

struct CharacterInstanceData {
    glm::vec3 offset;
    glm::vec3 scale;
    glm::vec4 color;
    /// Index into the character bone SSBO (descriptor set 0, binding 8) for this part's
    /// model matrix. Carrying it per instance is what lets one draw cover a whole
    /// character instead of one draw per bone group (CharacterPipelineScaling P2.2).
    uint32_t  boneIndex = 0;
    /// x = perceptual roughness, y = metallic response. Normalized appearance
    /// data; character rendering intentionally does not depend on world materials.
    glm::vec2 surface{0.5f, 0.0f};

    static VkVertexInputBindingDescription getBindingDescription() {
        VkVertexInputBindingDescription bindingDescription{};
        bindingDescription.binding = 0; // Binding 0 (we don't use vertex buffer for characters)
        bindingDescription.stride = sizeof(CharacterInstanceData);
        bindingDescription.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
        return bindingDescription;
    }

    static std::vector<VkVertexInputAttributeDescription> getAttributeDescriptions() {
        std::vector<VkVertexInputAttributeDescription> attributeDescriptions(5);

        // Offset
        attributeDescriptions[0].binding = 0;
        attributeDescriptions[0].location = 0;
        attributeDescriptions[0].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributeDescriptions[0].offset = offsetof(CharacterInstanceData, offset);

        // Scale
        attributeDescriptions[1].binding = 0;
        attributeDescriptions[1].location = 1;
        attributeDescriptions[1].format = VK_FORMAT_R32G32B32_SFLOAT;
        attributeDescriptions[1].offset = offsetof(CharacterInstanceData, scale);

        // Color
        attributeDescriptions[2].binding = 0;
        attributeDescriptions[2].location = 2;
        attributeDescriptions[2].format = VK_FORMAT_R32G32B32A32_SFLOAT;
        attributeDescriptions[2].offset = offsetof(CharacterInstanceData, color);

        // Bone index (into the bone-transform SSBO)
        attributeDescriptions[3].binding = 0;
        attributeDescriptions[3].location = 3;
        attributeDescriptions[3].format = VK_FORMAT_R32_UINT;
        attributeDescriptions[3].offset = offsetof(CharacterInstanceData, boneIndex);

        // Surface response
        attributeDescriptions[4].binding = 0;
        attributeDescriptions[4].location = 4;
        attributeDescriptions[4].format = VK_FORMAT_R32G32_SFLOAT;
        attributeDescriptions[4].offset = offsetof(CharacterInstanceData, surface);

        return attributeDescriptions;
    }
};

// Instance data for dynamic subcubes with physics
struct DynamicSubcubeInstanceData {
    glm::vec3 worldPosition;  // Full precision world position for physics objects
    uint16_t textureIndex;    // Texture atlas index (0-65535)
    uint16_t reserved1;       // 1 = at rest (written by particle_expand.comp; temporal resolve mover mark)
    uint32_t faceID;          // Face ID (0-5)
    glm::vec3 scale;          // Scale factor (vec3 for non-uniform scaling)
    glm::vec4 rotation;       // Quaternion rotation (x, y, z, w) for tumbling effect
    glm::ivec3 localPosition; // Original local position in 3x3x3 grid (0-2 for each axis)
    uint32_t reserved2;       // Baked light (Phase 4c): sky(0-3)|blockR(4-7)|blockG(8-11)|blockB(12-15)
    // Total: 64 bytes (matches particle_expand.comp stride)

    // Vulkan vertex input description for dynamic subcubes
    static VkVertexInputBindingDescription getBindingDescription();
    static std::array<VkVertexInputAttributeDescription, 8> getAttributeDescriptions();  // + reserved2/light, reserved1/at rest
};

// Face visibility structure
struct CubeFaces {
    bool front = true;
    bool back = true;
    bool left = true;
    bool right = true;
    bool top = true;
    bool bottom = true;
    
    // Occlusion culling helper
    bool isFullyOccluded() const {
        return !front && !back && !left && !right && !top && !bottom;
    }
    
    // Count visible faces
    int getVisibleFaceCount() const {
        return (front ? 1 : 0) + (back ? 1 : 0) + (left ? 1 : 0) + 
               (right ? 1 : 0) + (top ? 1 : 0) + (bottom ? 1 : 0);
    }
};

// Utility functions for packing/unpacking instance data
namespace InstanceDataUtils {
    // Bit layout in packedData (NEW MICROCUBE SUPPORT):
    // Bits 0-4:   X position (5 bits) - cube position in chunk
    // Bits 5-9:   Y position (5 bits) - cube position in chunk
    // Bits 10-14: Z position (5 bits) - cube position in chunk
    // Bits 15-17: Face ID (3 bits) - which face 0-5
    // Bits 18-19: Scale level (2 bits) - 0=cube, 1=subcube, 2=microcube, 3=LOD CELL (C4)
    // Bits 20-25: Parent subcube encoded position (6 bits) - x+y*3+z*9 for 3x3x3 grid
    // Bits 26-31: Microcube encoded position (6 bits) - x+y*3+z*9 for 3x3x3 grid within subcube
    
    /// C4 (docs/ContinuousLodPlan.md): a COARSE LOD CELL face. scaleLevel 3 was the reserved
    /// code; it now means "this quad covers 2^lodLevel cubes on a side".
    ///   bits 0-14  cell origin in CUBE coords (the cell's min corner, 0-31)
    ///   bits 15-17 faceID
    ///   bits 18-19 = 3  (LOD cell)
    ///   bits 20-22 lodLevel 0-7  -> edge length in cubes = 1 << lodLevel
    /// Level 0 is deliberately legal and identical in coverage to a plain cube face, so the
    /// coarse path can be exercised at 1:1 against the fine path.
    inline uint32_t packLodCellData(uint32_t x, uint32_t y, uint32_t z,
                                    uint32_t faceID, uint32_t lodLevel) {
        return (x & 0x1F) |
               ((y & 0x1F) << 5) |
               ((z & 0x1F) << 10) |
               ((faceID & 0x7) << 15) |
               (3u << 18) |
               ((lodLevel & 0x7) << 20);
    }
    inline uint32_t lodCellLevel(uint32_t packed) { return (packed >> 20) & 0x7u; }
    inline bool isLodCell(uint32_t packed) { return ((packed >> 18) & 0x3u) == 3u; }

    // Encode 3D position in 3x3x3 grid to 6 bits (0-26 range)
    inline uint32_t encodeGrid3x3x3(uint32_t x, uint32_t y, uint32_t z) {
        return (x & 0x3) + ((y & 0x3) * 3) + ((z & 0x3) * 9);
    }
    
    // Decode 6-bit value back to 3D position in 3x3x3 grid
    inline void decodeGrid3x3x3(uint32_t encoded, uint32_t& x, uint32_t& y, uint32_t& z) {
        x = encoded % 3;
        y = (encoded / 3) % 3;
        z = encoded / 9;
    }
    
    // Pack all data into uint32_t (OLD - for backward compatibility)
    inline uint32_t packInstanceData(uint32_t x, uint32_t y, uint32_t z, uint32_t faceMask, uint32_t futureData = 0) {
        return (x & 0x1F) |
               ((y & 0x1F) << 5) |
               ((z & 0x1F) << 10) |
               ((faceMask & 0x3F) << 15) |
               ((futureData & 0x7FF) << 21);
    }
    
    // Pack cube face data with new microcube-aware layout
    inline uint32_t packCubeFaceData(uint32_t x, uint32_t y, uint32_t z, uint32_t faceID) {
        // Scale level 0 (cube), parent subcube 0, microcube 0
        return (x & 0x1F) |
               ((y & 0x1F) << 5) |
               ((z & 0x1F) << 10) |
               ((faceID & 0x7) << 15) |
               (0 << 18);  // scale level = 0
    }
    
    // Pack a greedy-merged cube face spanning sizeU x sizeV voxels (scaleLevel 0).
    // For a cube face the subcube/microcube grid bits (20-31) are otherwise unused, so
    // they carry the rectangle extents: (sizeU-1) in bits 20-25, (sizeV-1) in 26-31.
    // sizeU is the extent along the axis driven by vertexID bit0, sizeV by bit1 (see
    // static_voxel.vert). sizeU=sizeV=1 reproduces packCubeFaceData (a unit face).
    inline uint32_t packCubeFaceDataSized(uint32_t x, uint32_t y, uint32_t z, uint32_t faceID,
                                          uint32_t sizeU, uint32_t sizeV) {
        uint32_t u = (sizeU - 1u) & 0x3F;
        uint32_t v = (sizeV - 1u) & 0x3F;
        return (x & 0x1F) |
               ((y & 0x1F) << 5) |
               ((z & 0x1F) << 10) |
               ((faceID & 0x7) << 15) |
               (0u << 18) |        // scale level = 0 (cube)
               (u << 20) |
               (v << 26);
    }

    // Pack subcube face data with new layout
    inline uint32_t packSubcubeFaceData(uint32_t parentX, uint32_t parentY, uint32_t parentZ,
                                        uint32_t faceID, uint32_t localX, uint32_t localY, uint32_t localZ) {
        uint32_t subcubeEncoded = encodeGrid3x3x3(localX, localY, localZ);
        return (parentX & 0x1F) |
               ((parentY & 0x1F) << 5) |
               ((parentZ & 0x1F) << 10) |
               ((faceID & 0x7) << 15) |
               (1 << 18) |  // scale level = 1
               ((subcubeEncoded & 0x3F) << 20);
    }
    
    // Pack microcube face data with new layout
    inline uint32_t packMicrocubeFaceData(uint32_t parentX, uint32_t parentY, uint32_t parentZ,
                                          uint32_t faceID, 
                                          uint32_t subcubeX, uint32_t subcubeY, uint32_t subcubeZ,
                                          uint32_t microX, uint32_t microY, uint32_t microZ) {
        uint32_t subcubeEncoded = encodeGrid3x3x3(subcubeX, subcubeY, subcubeZ);
        uint32_t microcubeEncoded = encodeGrid3x3x3(microX, microY, microZ);
        return (parentX & 0x1F) |
               ((parentY & 0x1F) << 5) |
               ((parentZ & 0x1F) << 10) |
               ((faceID & 0x7) << 15) |
               (2 << 18) |  // scale level = 2
               ((subcubeEncoded & 0x3F) << 20) |
               ((microcubeEncoded & 0x3F) << 26);
    }
    
    // Store a merged fine (subcube/microcube) face's rectangle extents in the LIGHT word.
    // For sub/micro faces, packedData's bits 20-31 are fully booked by the two 3x3x3 grid codes
    // (the quad ORIGIN at fine resolution), leaving no room for extents there. But every current
    // producer writes the light word's bits 16-31 as zero and every consumer masks them off
    // (static_voxel.vert reads only bits 0-15 for the 4 per-corner sky nibbles) — see
    // docs/archive/BinaryGreedyMeshingPlan.md §4.1. So the merged rectangle extents live here:
    //   bits 0-15  : per-corner sky nibbles (unchanged — passed in as skyLightWord)
    //   bits 16-23 : sizeU-1  (extent along the face's bit0 axis, 1..256 cells)
    //   bits 24-31 : sizeV-1  (extent along the face's bit1 axis, 1..256 cells)
    // sizeU=sizeV=1 leaves bits 16-31 zero => byte-identical to an unmerged face.
    inline uint32_t packFineExtentsIntoLight(uint32_t skyLightWord, uint32_t sizeU, uint32_t sizeV) {
        uint32_t u = (sizeU - 1u) & 0xFFu;
        uint32_t v = (sizeV - 1u) & 0xFFu;
        return (skyLightWord & 0x0000FFFFu) | (u << 16) | (v << 24);
    }

    // Pack face mask into 6-bit value
    inline uint32_t packFaceMask(const CubeFaces& faces) {
        uint32_t faceMask = 0;
        if (faces.front)  faceMask |= (1 << 0);
        if (faces.back)   faceMask |= (1 << 1);
        if (faces.right)  faceMask |= (1 << 2);
        if (faces.left)   faceMask |= (1 << 3);
        if (faces.top)    faceMask |= (1 << 4);
        if (faces.bottom) faceMask |= (1 << 5);
        return faceMask;
    }
    
    // Create instance data from relative position and faces with texture
    inline InstanceData createInstanceData(const glm::ivec3& relativePos, const CubeFaces& faces, 
                                         uint16_t textureIndex, uint32_t futureData = 0) {
        InstanceData instance;
        uint32_t faceMask = packFaceMask(faces);
        instance.packedData = packInstanceData(relativePos.x, relativePos.y, relativePos.z, faceMask, futureData);
        instance.textureIndex = textureIndex;
        instance.reserved = 0;
        return instance;
    }
    
    // Legacy function for backward compatibility during transition
    inline InstanceData createInstanceDataLegacy(const glm::ivec3& relativePos, const CubeFaces& faces, 
                                                const glm::vec3& color, uint32_t futureData = 0) {
        // For now, use placeholder texture index 0 when color is provided
        return createInstanceData(relativePos, faces, 0, futureData);
    }
    
    // Unpack relative position
    inline void unpackRelativePos(uint32_t packed, uint32_t& x, uint32_t& y, uint32_t& z) {
        x = packed & 0x1F;
        y = (packed >> 5) & 0x1F;
        z = (packed >> 10) & 0x1F;
    }
    
    // Unpack face mask
    inline uint32_t getFaceMask(uint32_t packed) {
        return (packed >> 15) & 0x3F;
    }
    
    // Get future data bits (for subcube scaling, etc.)
    inline uint32_t getFutureData(uint32_t packed) {
        return (packed >> 21) & 0x7FF;
    }
    
    // Legacy functions for backward compatibility
    inline uint16_t packRelativePos(uint32_t x, uint32_t y, uint32_t z) {
        return (x & 0x1F) | 
               ((y & 0x1F) << 5) | 
               ((z & 0x1F) << 10);
    }
    
    inline uint32_t packRelativePosAndFaces(uint32_t x, uint32_t y, uint32_t z, uint32_t faceMask) {
        return packInstanceData(x, y, z, faceMask, 0);
    }
    
    inline uint32_t packRelativePosAndFaces(const glm::ivec3& relativePos, const CubeFaces& faces) {
        uint32_t faceMask = packFaceMask(faces);
        return packInstanceData(relativePos.x, relativePos.y, relativePos.z, faceMask, 0);
    }
}

// Uniform buffer object
struct UniformBufferObject {
    glm::mat4 view;
    glm::mat4 proj;
    alignas(4) uint32_t numInstances;
};

// AABB for frustum culling
struct AABB {
    glm::vec3 min;
    glm::vec3 max;
};

// Performance timing structures
struct FrameTiming {
    double cpuFrameTime = 0.0;
    double gpuFrameTime = 0.0;
    int vertexCount = 0;
    int drawCalls = 0;
    int culledInstances = 0;
    int visibleInstances = 0;
    
    // Enhanced culling metrics
    int frustumCulledInstances = 0;
    int occlusionCulledInstances = 0;
    int faceCulledFaces = 0;
    
    // Occlusion culling details
    int fullyOccludedCubes = 0;          // Cubes with all faces hidden
    int partiallyOccludedCubes = 0;      // Cubes with some faces hidden
    int totalHiddenFaces = 0;            // Total number of hidden faces
    
    // Memory bandwidth metrics
    double memoryBandwidthMBps = 0.0;
    size_t vertexBufferBytes = 0;
    size_t indexBufferBytes = 0;
    size_t instanceBufferBytes = 0;
    size_t uniformBufferBytes = 0;
};

struct DetailedFrameTiming {
    double totalFrameTime = 0.0;
    double physicsTime = 0.0;
    double mousePickTime = 0.0;
    double uboFillTime = 0.0;
    double instanceUpdateTime = 0.0;
    double drawCmdUpdateTime = 0.0;
    double uniformUploadTime = 0.0;
    double commandRecordTime = 0.0;
    double gpuSubmitTime = 0.0;
    double presentTime = 0.0;
    
    // Enhanced timing metrics
    double frustumCullingTime = 0.0;
    double occlusionCullingTime = 0.0;
    double faceCullingTime = 0.0;
    double memoryTransferTime = 0.0;
    double bufferUpdateTime = 0.0;
};

// Memory bandwidth tracker
struct MemoryBandwidthTracker {
    std::chrono::high_resolution_clock::time_point frameStartTime;
    size_t totalBytesTransferred = 0;
    double averageBandwidthMBps = 0.0;
    std::vector<double> recentBandwidthSamples;
    static constexpr size_t MAX_SAMPLES = 60; // 1 second at 60fps
    
    void startFrame() {
        frameStartTime = std::chrono::high_resolution_clock::now();
        totalBytesTransferred = 0;
    }
    
    void recordTransfer(size_t bytes) {
        totalBytesTransferred += bytes;
    }
    
    void endFrame() {
        auto frameEndTime = std::chrono::high_resolution_clock::now();
        auto frameTime = std::chrono::duration<double>(frameEndTime - frameStartTime).count();
        
        if (frameTime > 0.0) {
            double bandwidthMBps = (totalBytesTransferred / (1024.0 * 1024.0)) / frameTime;
            recentBandwidthSamples.push_back(bandwidthMBps);
            
            if (recentBandwidthSamples.size() > MAX_SAMPLES) {
                recentBandwidthSamples.erase(recentBandwidthSamples.begin());
            }
            
            // Calculate rolling average
            double sum = 0.0;
            for (double sample : recentBandwidthSamples) {
                sum += sample;
            }
            averageBandwidthMBps = sum / recentBandwidthSamples.size();
        }
    }
};

// Queue family indices
struct QueueFamilyIndices {
    std::optional<uint32_t> graphicsFamily;
    std::optional<uint32_t> presentFamily;
    std::optional<uint32_t> computeFamily;  // Usually == graphicsFamily on desktop GPUs

    bool isComplete() const {
        return graphicsFamily.has_value() && presentFamily.has_value();
    }

    bool hasCompute() const {
        return computeFamily.has_value();
    }
};

// Swap chain support details
struct SwapChainSupportDetails {
    VkSurfaceCapabilitiesKHR capabilities;
    std::vector<VkSurfaceFormatKHR> formats;
    std::vector<VkPresentModeKHR> presentModes;
};

// Hash function for glm::ivec3 (used in unordered_map)
struct ivec3_hash {
    std::size_t operator()(const glm::ivec3& v) const {
        return std::hash<int>()(v.x) ^ (std::hash<int>()(v.y) << 1) ^ (std::hash<int>()(v.z) << 2);
    }
};

// Constants
constexpr uint32_t WIDTH = 1200;
constexpr uint32_t HEIGHT = 720;
constexpr int MAX_FRAMES_IN_FLIGHT = 2;

// Validation layers
const std::vector<const char*> validationLayers = {
    "VK_LAYER_KHRONOS_validation"
};

#ifdef NDEBUG
constexpr bool enableValidationLayers = false;
#else
// Debug: opt-in via PHYXEL_VALIDATION env var (see VulkanDevice.h for rationale).
inline const bool enableValidationLayers = (std::getenv("PHYXEL_VALIDATION") != nullptr);
#endif

} // namespace Phyxel

// Hash function for glm::ivec3 to use in unordered_map
namespace std {
    template<>
    struct hash<glm::vec<3, int, glm::packed_highp>> {
        std::size_t operator()(const glm::vec<3, int, glm::packed_highp>& v) const {
            std::size_t h1 = std::hash<int>{}(v.x);
            std::size_t h2 = std::hash<int>{}(v.y);
            std::size_t h3 = std::hash<int>{}(v.z);
            return h1 ^ (h2 << 1) ^ (h3 << 2);
        }
    };
}

namespace Phyxel {

} // namespace Phyxel
