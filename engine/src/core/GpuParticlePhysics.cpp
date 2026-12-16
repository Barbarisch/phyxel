#include "core/GpuParticlePhysics.h"
#include "core/MaterialRegistry.h"
#include "vulkan/VulkanDevice.h"
#include "core/AssetManager.h"
#include "physics/Material.h"
#include "utils/Logger.h"
#include "utils/GpuProfiler.h"
#include <chrono>
#include <unordered_map>
#include <glm/gtc/quaternion.hpp>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <functional>
#include <stdexcept>
#include <random>

namespace Phyxel {

// ============================================================
// Static data
// ============================================================

// materialNameToIndex uses MaterialRegistry — no hardcoded list needed.
uint32_t GpuParticlePhysics::materialNameToIndex(const std::string& name) {
    int id = Core::MaterialRegistry::instance().getMaterialID(name);
    return (id >= 0) ? static_cast<uint32_t>(id) : 3u; // 3 = Default fallback
}

// ============================================================
// Construction / Destruction
// ============================================================

GpuParticlePhysics::GpuParticlePhysics() {
    m_slots.resize(MAX_PARTICLES);
    m_slotSerial.assign(MAX_PARTICLES, 0u);
    m_freeSlots.reserve(MAX_PARTICLES);
    for (uint32_t i = 0; i < MAX_PARTICLES; ++i) m_freeSlots.push_back(i);
    std::make_heap(m_freeSlots.begin(), m_freeSlots.end(), std::greater<uint32_t>());
}

void GpuParticlePhysics::releaseSlot(uint32_t slot) {
    m_freeSlots.push_back(slot);
    std::push_heap(m_freeSlots.begin(), m_freeSlots.end(), std::greater<uint32_t>());
}

GpuParticlePhysics::~GpuParticlePhysics() {
    cleanup();
}

// ============================================================
// Initialize
// ============================================================

bool GpuParticlePhysics::initialize(Vulkan::VulkanDevice* vulkanDevice, const std::string& /*shaderDir*/) {
    m_device    = vulkanDevice->getDevice();
    m_physDevice = vulkanDevice->getPhysicalDevice();
    m_vkdev = vulkanDevice;

    if (!createBuffers(vulkanDevice))             return false;
    if (!createSolverBuffers(vulkanDevice))       return false;
    if (!initMatTexTable(vulkanDevice))           return false;
    if (!initMaterialPhysicsTable())              return false;
    if (!createPipelines(std::string()))          return false; // uses AssetManager internally
    if (!createSolverPipelines(std::string()))    return false;

    // Initialize VkDrawIndirectCommand: {vertexCount=6, instanceCount=0, firstVertex=0, firstInstance=0}
    //
    // vertexCount=6: each face instance draws 6 vertices (2 triangles in TRIANGLE_LIST).
    // The vertex shader remaps IDs 0-5 to 4 quad corners via cornerRemap[].
    // instanceCount is zeroed each frame (offset 4, size 4) then atomically
    // incremented by particle_expand.comp. vertexCount at offset 0 is NEVER
    // modified after this init — only instanceCount is touched per-frame.
    //
    // If you change topology or vertices-per-face, update:
    //   1. This vertexCount value
    //   2. cornerRemap[] in dynamic_voxel.vert
    //   3. The vkCmdFillBuffer call that zeros instanceCount (offset/size)
    {
        struct IndirectCmd { uint32_t v, i, fv, fi; } initCmd = {6, 0, 0, 0};
        VkBuffer       stageBuf  = VK_NULL_HANDLE;
        VkDeviceMemory stageMem  = VK_NULL_HANDLE;
        void*          stageMapped = nullptr;
        vulkanDevice->createPersistentStagingBuffer(sizeof(initCmd), stageBuf, stageMem, &stageMapped);
        memcpy(stageMapped, &initCmd, sizeof(initCmd));
        vkUnmapMemory(m_device, stageMem);

        VkCommandBuffer cmd = vulkanDevice->beginSingleTimeCommands();
        VkBufferCopy region{0, 0, sizeof(initCmd)};
        vkCmdCopyBuffer(cmd, stageBuf, m_indirectDrawBuffer, 1, &region);
        vulkanDevice->endSingleTimeCommands(cmd);

        vkDestroyBuffer(m_device, stageBuf, nullptr);
        vkFreeMemory(m_device, stageMem, nullptr);
    }

    m_initialized = true;
    LOG_INFO_FMT("GpuParticlePhysics", "Initialized: MAX_PARTICLES=" << MAX_PARTICLES
        << " particleBuffer=" << (MAX_PARTICLES * sizeof(GpuParticle) / 1024) << "KB"
        << " faceBuffer=" << (MAX_FACE_SLOTS * 64 / 1024) << "KB");
    return true;
}

// ============================================================
// Buffer creation
// ============================================================

bool GpuParticlePhysics::createBuffers(Vulkan::VulkanDevice* dev) {
    // 1. Particle SSBO (device-local)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(GpuParticle),
        m_particleBuffer, m_particleMem,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT); // position-log + settle-probe readback copies

    // 2. Face output buffer (device-local, also bound as vertex buffer)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_FACE_SLOTS) * 64, // 64 bytes per DynamicSubcubeInstanceData
        m_faceBuffer, m_faceMem,
        VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);

    // 3. Staging buffer for particle spawns (host-coherent, persistent map)
    dev->createPersistentStagingBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(GpuParticle),
        m_stagingBuffer, m_stagingMem, &m_stagingMapped);

    // 4. Indirect draw command buffer (device-local, indirect usage)
    {
        VkBufferCreateInfo bi{};
        bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size        = 16; // sizeof(VkDrawIndirectCommand)
        bi.usage       = VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT
                       | VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                       | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bi, nullptr, &m_indirectDrawBuffer) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create indirect draw buffer");
            return false;
        }
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(m_device, m_indirectDrawBuffer, &req);
        VkMemoryAllocateInfo ai{};
        ai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize  = req.size;
        // Try device-local first, fall back to host-visible if needed
        uint32_t memType = UINT32_MAX;
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
        for (uint32_t j = 0; j < props.memoryTypeCount; ++j) {
            if ((req.memoryTypeBits & (1u << j)) &&
                (props.memoryTypes[j].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                memType = j; break;
            }
        }
        if (memType == UINT32_MAX) {
            LOG_ERROR("GpuParticlePhysics", "No device-local memory for indirect buffer");
            return false;
        }
        ai.memoryTypeIndex = memType;
        if (vkAllocateMemory(m_device, &ai, nullptr, &m_indirectDrawMem) != VK_SUCCESS ||
            vkBindBufferMemory(m_device, m_indirectDrawBuffer, m_indirectDrawMem, 0) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to allocate/bind indirect draw memory");
            return false;
        }
    }

    // 6b. Kinematic (mover) boxes (host-coherent SSBO, persistent map, one per frame slot), Phase 2
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        const VkDeviceSize kinSize = static_cast<VkDeviceSize>(DebrisShared::MAX_KINEMATIC) *
                                     sizeof(DebrisShared::KinematicBoxGpu);
        VkBufferCreateInfo bi{};
        bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size        = kinSize;
        bi.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bi, nullptr, &m_kinematicBoxBuffer[slot]) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create kinematic box buffer");
            return false;
        }
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(m_device, m_kinematicBoxBuffer[slot], &req);
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
        uint32_t memType = UINT32_MAX;
        for (uint32_t j = 0; j < props.memoryTypeCount; ++j) {
            if ((req.memoryTypeBits & (1u << j)) &&
                ((props.memoryTypes[j].propertyFlags &
                  (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                  (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))) {
                memType = j; break;
            }
        }
        ai.memoryTypeIndex = memType;
        if (memType == UINT32_MAX ||
            vkAllocateMemory(m_device, &ai, nullptr, &m_kinematicBoxMem[slot]) != VK_SUCCESS ||
            vkBindBufferMemory(m_device, m_kinematicBoxBuffer[slot], m_kinematicBoxMem[slot], 0) != VK_SUCCESS ||
            vkMapMemory(m_device, m_kinematicBoxMem[slot], 0, kinSize, 0, &m_kinematicBoxMapped[slot]) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create/map kinematic box buffer");
            return false;
        }
        std::memset(m_kinematicBoxMapped[slot], 0, static_cast<size_t>(kinSize));
    }

    // 6c. Impulses (host-coherent SSBO, persistent map, one per frame slot), Phase 4
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        const VkDeviceSize impSize = static_cast<VkDeviceSize>(DebrisShared::MAX_IMPULSES) *
                                     sizeof(DebrisShared::ImpulseGpu);
        VkBufferCreateInfo bi{};
        bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size        = impSize;
        bi.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkMemoryRequirements req{};
        uint32_t memType = UINT32_MAX;
        if (vkCreateBuffer(m_device, &bi, nullptr, &m_impulseBuffer[slot]) == VK_SUCCESS) {
            vkGetBufferMemoryRequirements(m_device, m_impulseBuffer[slot], &req);
            VkPhysicalDeviceMemoryProperties props;
            vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
            const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (uint32_t j = 0; j < props.memoryTypeCount; ++j)
                if ((req.memoryTypeBits & (1u << j)) && (props.memoryTypes[j].propertyFlags & want) == want) { memType = j; break; }
        }
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize  = req.size;
        ai.memoryTypeIndex = memType;
        if (m_impulseBuffer[slot] == VK_NULL_HANDLE || memType == UINT32_MAX ||
            vkAllocateMemory(m_device, &ai, nullptr, &m_impulseMem[slot]) != VK_SUCCESS ||
            vkBindBufferMemory(m_device, m_impulseBuffer[slot], m_impulseMem[slot], 0) != VK_SUCCESS ||
            vkMapMemory(m_device, m_impulseMem[slot], 0, impSize, 0, &m_impulseMapped[slot]) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create/map impulse buffer");
            return false;
        }
        std::memset(m_impulseMapped[slot], 0, static_cast<size_t>(impSize));
    }

    // 6e. Water directory + tile pool (host-coherent SSBOs, persistent map, one per frame slot), 6c
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        const VkDeviceSize dirBytes  = static_cast<VkDeviceSize>(DebrisShared::WATER_DIR_CHUNKS) *
                                       DebrisShared::WATER_DIR_CHUNKS * sizeof(uint32_t);
        const VkDeviceSize tileBytes = static_cast<VkDeviceSize>(DebrisShared::WATER_MAX_TILES) *
                                       DebrisShared::WATER_TILE_CELLS * DebrisShared::WATER_TILE_CELLS *
                                       DebrisShared::WATER_CELL_WORDS * sizeof(uint32_t);   // 37: 6 words a cell
        if (!createHostBuffer(dirBytes, m_waterDirBuffer[slot], m_waterDirMem[slot], m_waterDirMapped[slot], "water directory") ||
            !createHostBuffer(tileBytes, m_waterTileBuffer[slot], m_waterTileMem[slot], m_waterTileMapped[slot], "water tiles"))
            return false;
        std::memset(m_waterDirMapped[slot], 0xFF, static_cast<size_t>(dirBytes));   // all WATER_TILE_NONE
    }

    // 6f. Mover push-back accumulator (host-coherent, one per frame slot), Phase 6a
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        if (!createHostBuffer(static_cast<VkDeviceSize>(DebrisShared::MAX_KINEMATIC) * 4u * sizeof(int32_t),
                              m_pushBuffer[slot], m_pushMem[slot], m_pushMapped[slot], "mover push-back"))
            return false;

    // 6d. Debris event readback (host-coherent SSBO, persistent map, one per frame slot), Phase 6
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        const VkDeviceSize evSize = static_cast<VkDeviceSize>(DebrisShared::EVENT_HEADER_UINTS) * 4u +
                                    static_cast<VkDeviceSize>(DebrisShared::MAX_DEBRIS_EVENTS) *
                                    sizeof(DebrisShared::DebrisEventGpu);
        VkBufferCreateInfo bi{};
        bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size        = evSize;
        bi.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        VkMemoryRequirements req{};
        uint32_t memType = UINT32_MAX;
        if (vkCreateBuffer(m_device, &bi, nullptr, &m_eventBuffer[slot]) == VK_SUCCESS) {
            vkGetBufferMemoryRequirements(m_device, m_eventBuffer[slot], &req);
            VkPhysicalDeviceMemoryProperties props;
            vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
            const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
            for (uint32_t j = 0; j < props.memoryTypeCount; ++j)
                if ((req.memoryTypeBits & (1u << j)) && (props.memoryTypes[j].propertyFlags & want) == want) { memType = j; break; }
        }
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize  = req.size;
        ai.memoryTypeIndex = memType;
        if (m_eventBuffer[slot] == VK_NULL_HANDLE || memType == UINT32_MAX ||
            vkAllocateMemory(m_device, &ai, nullptr, &m_eventMem[slot]) != VK_SUCCESS ||
            vkBindBufferMemory(m_device, m_eventBuffer[slot], m_eventMem[slot], 0) != VK_SUCCESS ||
            vkMapMemory(m_device, m_eventMem[slot], 0, evSize, 0, &m_eventMapped[slot]) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create/map debris event buffer");
            return false;
        }
        std::memset(m_eventMapped[slot], 0, static_cast<size_t>(evSize));
    }

    // 6e. WaterCore E2: the water-exchange readback (host-coherent, persistent map, one per frame slot)
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        const VkDeviceSize xs = static_cast<VkDeviceSize>(DebrisShared::EVENT_HEADER_UINTS) * 4u +
                                static_cast<VkDeviceSize>(DebrisShared::MAX_WATER_EXCHANGE) * sizeof(DebrisShared::WaterExchangeGpu);
        if (!createHostBuffer(xs, m_exchangeBuffer[slot], m_exchangeMem[slot], m_exchangeMapped[slot], "water exchange")) return false;
        std::memset(m_exchangeMapped[slot], 0, static_cast<size_t>(xs));
    }
    // 6f. WaterCore 20: water-volume boxes + wet-body records (host-coherent, persistent map, one per frame slot)
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        const VkDeviceSize ws = static_cast<VkDeviceSize>(DebrisShared::WET_HEADER_BYTES) +
                                static_cast<VkDeviceSize>(DebrisShared::MAX_WET_BODIES) * sizeof(DebrisShared::WetBodyGpu);
        if (!createHostBuffer(ws, m_wetBuffer[slot], m_wetMem[slot], m_wetMapped[slot], "wet bodies")) return false;
        std::memset(m_wetMapped[slot], 0, static_cast<size_t>(ws));
    }

    // 7. Material physics properties (host-coherent SSBO, 32 bytes × material count)
    {
        VkDeviceSize matPhysSize = static_cast<VkDeviceSize>(Core::MaterialRegistry::instance().getMaterialCount()) * sizeof(MaterialPhysicsGpu);
        VkBufferCreateInfo bi{};
        bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size        = matPhysSize;
        bi.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bi, nullptr, &m_materialPhysBuffer) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create material physics buffer");
            return false;
        }
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(m_device, m_materialPhysBuffer, &req);
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
        uint32_t memType = UINT32_MAX;
        for (uint32_t j = 0; j < props.memoryTypeCount; ++j) {
            if ((req.memoryTypeBits & (1u << j)) &&
                ((props.memoryTypes[j].propertyFlags &
                  (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                  (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))) {
                memType = j; break;
            }
        }
        if (memType == UINT32_MAX) {
            LOG_ERROR("GpuParticlePhysics", "No host-coherent memory for material physics buffer");
            return false;
        }
        ai.memoryTypeIndex = memType;
        if (vkAllocateMemory(m_device, &ai, nullptr, &m_materialPhysMem) != VK_SUCCESS ||
            vkBindBufferMemory(m_device, m_materialPhysBuffer, m_materialPhysMem, 0) != VK_SUCCESS ||
            vkMapMemory(m_device, m_materialPhysMem, 0, matPhysSize, 0, &m_materialPhysMapped) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create/map material physics buffer");
            return false;
        }
    }

    // 8. Sorted grid — per-cell count (device-local)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(GRID_CELLS) * sizeof(uint32_t),
        m_gridCellCountBuffer, m_gridCellCountMem);

    // 9. Sorted grid — per-cell write offset / END pointer (device-local)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(GRID_CELLS) * sizeof(uint32_t),
        m_gridCellOffsetBuffer, m_gridCellOffsetMem);

    // 9b. Parallel-scan per-block totals (device-local), SCAN_BLOCKS entries
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(SCAN_BLOCKS) * sizeof(uint32_t),
        m_scanBlockSumsBuffer, m_scanBlockSumsMem);

    // 10a. Sorted grid — particles ordered by cell (device-local)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(GpuParticle),
        m_sortedParticleBuffer, m_sortedParticleMem);

    // 10b. Sorted grid — canonical index per sorted slot (device-local)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(uint32_t),
        m_sortedIndexBuffer, m_sortedIndexMem);

    // 11. Readback buffer for position logging (host-coherent, persistent map)
    {
        VkDeviceSize rbSize = static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(GpuParticle);
        VkBufferCreateInfo bi{};
        bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size        = rbSize;
        bi.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bi, nullptr, &m_readbackBuffer) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create readback buffer");
            return false;
        }
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(m_device, m_readbackBuffer, &req);
        VkMemoryAllocateInfo ai{};
        ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize = req.size;
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
        uint32_t memType = UINT32_MAX;
        for (uint32_t j = 0; j < props.memoryTypeCount; ++j) {
            if ((req.memoryTypeBits & (1u << j)) &&
                ((props.memoryTypes[j].propertyFlags &
                  (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                  (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))) {
                memType = j; break;
            }
        }
        if (memType == UINT32_MAX) {
            LOG_ERROR("GpuParticlePhysics", "No host-coherent memory for readback buffer");
            return false;
        }
        ai.memoryTypeIndex = memType;
        if (vkAllocateMemory(m_device, &ai, nullptr, &m_readbackMem) != VK_SUCCESS ||
            vkBindBufferMemory(m_device, m_readbackBuffer, m_readbackMem, 0) != VK_SUCCESS ||
            vkMapMemory(m_device, m_readbackMem, 0, rbSize, 0, &m_readbackMapped) != VK_SUCCESS) {
            LOG_ERROR("GpuParticlePhysics", "Failed to create/map readback buffer");
            return false;
        }
    }

    return true;
}

// ============================================================
// Material texture table
// ============================================================

bool GpuParticlePhysics::initMatTexTable(Vulkan::VulkanDevice* dev) {
    auto& reg = Core::MaterialRegistry::instance();
    const int matCount = reg.getMaterialCount();
    const uint32_t tableSize = matCount * 6;
    std::vector<uint32_t> table(tableSize);

    for (int mat = 0; mat < matCount; ++mat) {
        for (int face = 0; face < 6; ++face) {
            table[mat * 6 + face] = static_cast<uint32_t>(reg.getTextureIndex(mat, face));
        }
    }

    // Create a device-local SSBO and upload via single-time command
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(tableSize) * sizeof(uint32_t),
        m_matTexBuffer, m_matTexMem);

    uploadMatTexTable(dev, table);
    return true;
}

void GpuParticlePhysics::uploadMatTexTable(Vulkan::VulkanDevice* dev, const std::vector<uint32_t>& table) {
    VkDeviceSize size = static_cast<VkDeviceSize>(table.size()) * sizeof(uint32_t);
    VkBuffer       stageBuf  = VK_NULL_HANDLE;
    VkDeviceMemory stageMem  = VK_NULL_HANDLE;
    void*          stageMapped = nullptr;
    dev->createPersistentStagingBuffer(size, stageBuf, stageMem, &stageMapped);
    memcpy(stageMapped, table.data(), static_cast<size_t>(size));
    vkUnmapMemory(m_device, stageMem);

    VkCommandBuffer cmd = dev->beginSingleTimeCommands();
    VkBufferCopy region{0, 0, size};
    vkCmdCopyBuffer(cmd, stageBuf, m_matTexBuffer, 1, &region);
    dev->endSingleTimeCommands(cmd);

    vkDestroyBuffer(m_device, stageBuf, nullptr);
    vkFreeMemory(m_device, stageMem, nullptr);
}

// ============================================================
// Material physics table (GPU SSBO from MaterialRegistry)
// ============================================================

bool GpuParticlePhysics::initMaterialPhysicsTable() {
    auto& reg = Phyxel::Core::MaterialRegistry::instance();
    auto* dst = static_cast<MaterialPhysicsGpu*>(m_materialPhysMapped);

    for (int i = 0; i < reg.getMaterialCount(); ++i) {
        const std::string& name = reg.getAllMaterials()[i].name;
        MaterialPhysicsGpu gpu{};

        if (reg.hasMaterial(name)) {
            const auto& mp = reg.getPhysics(name);
            gpu.mass            = mp.mass;
            gpu.restitution     = mp.restitution;
            // Coulomb mu for the AVBD friction cone (solver_dual/primal). The old mapping
            // (1 - f*0.36) was the dead legacy shader's velocity-RETENTION factor and inverted
            // friction under AVBD: Ice 0.96 (grippy), Stone 0.71.
            gpu.friction        = std::max(0.0f, mp.friction);
            gpu.linearDamp      = std::max(0.9f, 1.0f - mp.linearDamping * 0.05f);
            gpu.angularDamp     = std::max(0.97f, 1.0f - mp.angularDamping * 0.03f);
            gpu.breakForceScale = mp.breakForceMultiplier;
            gpu.buoyancy        = std::max(0.0f, mp.buoyancy);
        } else {
            gpu.mass            = 1.0f;
            gpu.restitution     = 0.3f;
            gpu.friction        = 0.5f;
            gpu.linearDamp      = 0.995f;
            gpu.angularDamp     = 0.97f;
            gpu.breakForceScale = 1.0f;
            gpu.buoyancy        = Core::MaterialPhysics{}.buoyancy;
        }
        gpu.pad1 = 0.0f;
        dst[i] = gpu;
        if (m_materialMassCpu.size() <= static_cast<size_t>(i)) m_materialMassCpu.resize(i + 1, 1.0f);
        m_materialMassCpu[i] = gpu.mass;

        LOG_DEBUG_FMT("GpuParticlePhysics", "Material[" << i << "] " << name
            << ": mass=" << gpu.mass << " rest=" << gpu.restitution
            << " fric=" << gpu.friction << " lDamp=" << gpu.linearDamp
            << " aDamp=" << gpu.angularDamp);
    }

    return true;
}

// ============================================================
// Pipeline creation
// ============================================================

bool GpuParticlePhysics::createPipelines(const std::string& /*shaderDir*/) {
    auto shader = [](const char* name) {
        return Core::AssetManager::instance().resolveShader(name);
    };

    // Push-constant layouts: ONE definition each, shared with the shaders (solver_shared.h).
    using namespace DebrisShared;

    // grid clear: binding 0 = gridCellCount (rw)
    if (!m_gridClearPass.create(m_device, shader("particle_grid_clear.comp.spv"),
                                 1, sizeof(GridCellsPC)))
        return false;

    // grid build: binding 0 = particles (ro), binding 1 = gridCellCount (rw)
    if (!m_gridBuildPass.create(m_device, shader("particle_grid_build.comp.spv"),
                                 2, sizeof(GridCountPC)))
        return false;

    // sort scatter: binding 0 = particles (ro), binding 1 = gridCellOffset (rw atomic),
    //               binding 2 = sortedParticles (wo), binding 3 = sortedIndices (wo)
    if (!m_sortScatterPass.create(m_device, shader("particle_sort_scatter.comp.spv"),
                                   4, sizeof(GridCountPC)))
        return false;

    // expand: binding 0 = particles (ro), binding 1 = matTexTable (ro),
    //         binding 2 = faceBuffer (wo), binding 3 = indirectCmd (rw atomic)
    if (!m_expandPass.create(m_device, shader("particle_expand.comp.spv"),
                              4, sizeof(ExpandPC)))
        return false;

    // Wire buffers to each pipeline's descriptor set
    VkDeviceSize particleSize      = static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(GpuParticle);
    VkDeviceSize faceSize          = static_cast<VkDeviceSize>(MAX_FACE_SLOTS) * 64;
    uint32_t     matCount          = static_cast<uint32_t>(Core::MaterialRegistry::instance().getMaterialCount());
    uint32_t     matTableSize      = matCount * 6 * sizeof(uint32_t);
    VkDeviceSize gridCellSize      = static_cast<VkDeviceSize>(GRID_CELLS) * sizeof(uint32_t);
    VkDeviceSize sortedParticleSize= static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(GpuParticle);
    VkDeviceSize sortedIndexSize   = static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(uint32_t);

    m_gridClearPass.bindBuffer(0, m_gridCellCountBuffer, gridCellSize);
    m_gridClearPass.updateDescriptors();

    m_gridBuildPass.bindBuffer(0, m_particleBuffer,      particleSize);
    m_gridBuildPass.bindBuffer(1, m_gridCellCountBuffer, gridCellSize);
    m_gridBuildPass.updateDescriptors();

    m_sortScatterPass.bindBuffer(0, m_particleBuffer,       particleSize);
    m_sortScatterPass.bindBuffer(1, m_gridCellOffsetBuffer, gridCellSize);
    m_sortScatterPass.bindBuffer(2, m_sortedParticleBuffer, sortedParticleSize);
    m_sortScatterPass.bindBuffer(3, m_sortedIndexBuffer,    sortedIndexSize);
    m_sortScatterPass.updateDescriptors();

    // Parallel prefix-sum passes — replace the serial sort scan in the live AVBD
    // pipeline: block scan -> block-sum scan -> add block offsets.
    VkDeviceSize scanBlockSumsSize = static_cast<VkDeviceSize>(SCAN_BLOCKS) * sizeof(uint32_t);
    if (!m_scanBlockPass.create(m_device, shader("particle_scan_block.comp.spv"), 3, sizeof(GridCellsPC)))
        return false;
    m_scanBlockPass.bindBuffer(0, m_gridCellCountBuffer,  gridCellSize);
    m_scanBlockPass.bindBuffer(1, m_gridCellOffsetBuffer, gridCellSize);
    m_scanBlockPass.bindBuffer(2, m_scanBlockSumsBuffer,  scanBlockSumsSize);
    m_scanBlockPass.updateDescriptors();

    if (!m_scanBlockSumsPass.create(m_device, shader("particle_scan_blocksums.comp.spv"), 1, sizeof(ScanBlocksPC)))
        return false;
    m_scanBlockSumsPass.bindBuffer(0, m_scanBlockSumsBuffer, scanBlockSumsSize);
    m_scanBlockSumsPass.updateDescriptors();

    if (!m_scanAddPass.create(m_device, shader("particle_scan_add.comp.spv"), 2, sizeof(GridCellsPC)))
        return false;
    m_scanAddPass.bindBuffer(0, m_gridCellOffsetBuffer, gridCellSize);
    m_scanAddPass.bindBuffer(1, m_scanBlockSumsBuffer,  scanBlockSumsSize);
    m_scanAddPass.updateDescriptors();

    m_expandPass.bindBuffer(0, m_particleBuffer,     particleSize);
    m_expandPass.bindBuffer(1, m_matTexBuffer,       matTableSize);
    m_expandPass.bindBuffer(2, m_faceBuffer,         faceSize);
    m_expandPass.bindBuffer(3, m_indirectDrawBuffer, 16);
    m_expandPass.updateDescriptors();

    return true;
}

// ============================================================
// Constraint solver buffer creation
// ============================================================

bool GpuParticlePhysics::createSolverBuffers(Vulkan::VulkanDevice* dev) {
    // SolverBody: 208 bytes per particle (AVBD primal solver fields)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES + DebrisShared::MAX_KINEMATIC) * 208,   // + mover slots (Phase 2)
        m_solverBodyBuffer, m_solverBodyMem);

    // WaterCore 31 (M4): the pressure windows (written by the water volumes' calls, read by solver_integrate)
    m_pwWinBytes  = static_cast<VkDeviceSize>(DebrisShared::MAX_PRESSURE_WINDOWS) * sizeof(DebrisShared::PressureWindowGpu);
    m_pwDataBytes = static_cast<VkDeviceSize>(DebrisShared::PRESSURE_WINDOW_FLOATS) * sizeof(float);
    m_pwOfBytes   = static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(uint32_t);
    for (uint32_t slot = 0; slot < PRESSURE_FRAME_SLOTS; ++slot) {
        dev->createGraphicsComputeStorageBuffer(m_pwWinBytes,  m_pwWinBuffer[slot],  m_pwWinMem[slot],  VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        dev->createGraphicsComputeStorageBuffer(m_pwDataBytes, m_pwDataBuffer[slot], m_pwDataMem[slot], VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
        dev->createGraphicsComputeStorageBuffer(m_pwOfBytes,   m_pwOfBuffer[slot],   m_pwOfMem[slot],   VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT);
    }

    // Constraints: 128 bytes each (AVBD + warmstart fields: featureKey, wsKey, isNew, stick, C_init_t1/2)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_CONSTRAINTS) * 128,
        m_constraintBuffer, m_constraintMem);

    // Solver state: counters (HASH_BASE uints) + open-addressed hash table (HASH_CAP uints).
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(SOLVER_STATE_UINTS) * sizeof(uint32_t),
        m_solverStateBuffer, m_solverStateMem,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT); // settle-probe header readback

    // Warmstart entries: HASH_CAP × 64 bytes. Indexed by hashInsert(wsKey).
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(HASH_CAP) * 64,
        m_warmstartBuffer, m_warmstartMem);

    // Body color buffer (one uint per body for Jones-Plassmann coloring)
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(uint32_t),
        m_bodyColorBuffer, m_bodyColorMem,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT); // settle-probe colour readback

    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(uint32_t),
        m_bodyConstraintCountBuffer, m_bodyConstraintCountMem,
        VK_BUFFER_USAGE_TRANSFER_SRC_BIT); // settle-probe readback

    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(uint32_t),
        m_bodyConstraintOffsetBuffer, m_bodyConstraintOffsetMem);

    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_PARTICLES) * sizeof(uint32_t),
        m_bodyConstraintCursorBuffer, m_bodyConstraintCursorMem);

    // Adjacency list: each constraint appears in at most 2 bodies → 2 × MAX_CONSTRAINTS entries
    dev->createStorageBuffer(
        static_cast<VkDeviceSize>(MAX_CONSTRAINTS) * 2 * sizeof(uint32_t),
        m_bodyConstraintListBuffer, m_bodyConstraintListMem);

    LOG_INFO_FMT("GpuParticlePhysics", "Solver buffers: "
        << "solverBody=" << (MAX_PARTICLES*208/1024) << "KB"
        << " constraints=" << (MAX_CONSTRAINTS*128/1024) << "KB"
        << " warmstart="   << (HASH_CAP*64/1024) << "KB"
        << " solverState=" << (SOLVER_STATE_UINTS*4/1024) << "KB"
        << " csrList=" << (MAX_CONSTRAINTS*2*4/1024) << "KB");
    return true;
}

// ============================================================
// Constraint solver pipeline creation
// ============================================================

bool GpuParticlePhysics::createSolverPipelines(const std::string& /*shaderDir*/) {
    auto shader = [](const char* name) {
        return Core::AssetManager::instance().resolveShader(name);
    };

    using namespace DebrisShared;   // push-constant layouts (solver_shared.h)

    uint32_t     matCount       = static_cast<uint32_t>(Core::MaterialRegistry::instance().getMaterialCount());
    VkDeviceSize particleSize   = static_cast<VkDeviceSize>(MAX_PARTICLES)   * sizeof(GpuParticle);
    VkDeviceSize bodySize       = static_cast<VkDeviceSize>(MAX_PARTICLES + MAX_KINEMATIC) * 208;  // + movers
    VkDeviceSize constrSize     = static_cast<VkDeviceSize>(MAX_CONSTRAINTS) * 128;
    VkDeviceSize stateSize      = static_cast<VkDeviceSize>(SOLVER_STATE_UINTS) * sizeof(uint32_t);
    VkDeviceSize warmstartSize  = static_cast<VkDeviceSize>(HASH_CAP)        * 64;
    VkDeviceSize matPhysSize    = static_cast<VkDeviceSize>(matCount)        * sizeof(MaterialPhysicsGpu);
    VkDeviceSize gridCellSize   = static_cast<VkDeviceSize>(GRID_CELLS)      * sizeof(uint32_t);
    VkDeviceSize sortedIdxSize  = static_cast<VkDeviceSize>(MAX_PARTICLES)   * sizeof(uint32_t);
    VkDeviceSize bodyUintSize   = static_cast<VkDeviceSize>(MAX_PARTICLES)   * sizeof(uint32_t);
    VkDeviceSize adjListSize    = static_cast<VkDeviceSize>(MAX_CONSTRAINTS) * 2 * sizeof(uint32_t);

    // solver_sync_in: particles(ro), bodies(rw), state(rw), materials(ro)
    // + binding 4: this frame slot's impulses (Phase 4), so one descriptor set per frame slot.
    if (!m_solverSyncInPass.create(m_device, shader("solver_sync_in.comp.spv"), 6, sizeof(SyncInPC),
                                   OCC_FRAME_SLOTS)) return false;
    m_solverSyncInPass.bindBuffer(0, m_particleBuffer,     particleSize);
    m_solverSyncInPass.bindBuffer(1, m_solverBodyBuffer,   bodySize);
    m_solverSyncInPass.bindBuffer(2, m_solverStateBuffer,  stateSize);
    m_solverSyncInPass.bindBuffer(3, m_materialPhysBuffer, matPhysSize);
    const VkDeviceSize eventBytes = static_cast<VkDeviceSize>(EVENT_HEADER_UINTS) * 4u +
                                    static_cast<VkDeviceSize>(MAX_DEBRIS_EVENTS) * sizeof(DebrisEventGpu);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        m_solverSyncInPass.bindBufferInSet(slot, 4, m_impulseBuffer[slot],
            static_cast<VkDeviceSize>(MAX_IMPULSES) * sizeof(ImpulseGpu));
        m_solverSyncInPass.bindBufferInSet(slot, 5, m_eventBuffer[slot], eventBytes);   // Phase 6 wake events
    }
    m_solverSyncInPass.updateDescriptors();

    // solver_integrate: bodies, materials, particles, character collider, state (wake bits)
    // + bindings 3/4: this frame slot's water directory + tiles (Phase 6c).
    if (!m_solverIntegratePass.create(m_device, shader("solver_integrate.comp.spv"), 10, sizeof(IntegratePC),
                                      OCC_FRAME_SLOTS * PRESSURE_FRAME_SLOTS)) return false;
    m_solverIntegratePass.bindBuffer(0, m_solverBodyBuffer,   bodySize);
    m_solverIntegratePass.bindBuffer(1, m_materialPhysBuffer, matPhysSize);
    m_solverIntegratePass.bindBuffer(2, m_particleBuffer,     particleSize);
    for (uint32_t frameSlot = 0; frameSlot < OCC_FRAME_SLOTS; ++frameSlot) {
        for (uint32_t pressureSlot = 0; pressureSlot < PRESSURE_FRAME_SLOTS; ++pressureSlot) {
            const uint32_t set = frameSlot * PRESSURE_FRAME_SLOTS + pressureSlot;
            m_solverIntegratePass.bindBufferInSet(set, 3, m_waterDirBuffer[frameSlot],
                static_cast<VkDeviceSize>(WATER_DIR_CHUNKS) * WATER_DIR_CHUNKS * sizeof(uint32_t));
            m_solverIntegratePass.bindBufferInSet(set, 4, m_waterTileBuffer[frameSlot],
                static_cast<VkDeviceSize>(WATER_MAX_TILES) * WATER_TILE_CELLS * WATER_TILE_CELLS * WATER_CELL_WORDS * sizeof(uint32_t));
            m_solverIntegratePass.bindBufferInSet(set, 5, m_exchangeBuffer[frameSlot],   // WaterCore E2
                static_cast<VkDeviceSize>(EVENT_HEADER_UINTS) * 4u + static_cast<VkDeviceSize>(MAX_WATER_EXCHANGE) * sizeof(WaterExchangeGpu));
            m_solverIntegratePass.bindBufferInSet(set, 6, m_wetBuffer[frameSlot],        // WaterCore 20
                static_cast<VkDeviceSize>(WET_HEADER_BYTES) + static_cast<VkDeviceSize>(MAX_WET_BODIES) * sizeof(WetBodyGpu));
            m_solverIntegratePass.bindBufferInSet(set, 7, m_pwWinBuffer[pressureSlot],  m_pwWinBytes);
            m_solverIntegratePass.bindBufferInSet(set, 8, m_pwDataBuffer[pressureSlot], m_pwDataBytes);
            m_solverIntegratePass.bindBufferInSet(set, 9, m_pwOfBuffer[pressureSlot],   m_pwOfBytes);
        }
    }
    m_solverIntegratePass.updateDescriptors();

    // solver_narrowphase: bodies, constraints, state, gridCount, gridOffset, sortedIndices, warmstarts
    if (!m_solverNarrowphasePass.create(m_device, shader("solver_narrowphase.comp.spv"), 7, sizeof(ContactsPC))) return false;
    m_solverNarrowphasePass.bindBuffer(0, m_solverBodyBuffer,    bodySize);
    m_solverNarrowphasePass.bindBuffer(1, m_constraintBuffer,    constrSize);
    m_solverNarrowphasePass.bindBuffer(2, m_solverStateBuffer,   stateSize);
    m_solverNarrowphasePass.bindBuffer(3, m_gridCellCountBuffer, gridCellSize);
    m_solverNarrowphasePass.bindBuffer(4, m_gridCellOffsetBuffer,gridCellSize);
    m_solverNarrowphasePass.bindBuffer(5, m_sortedIndexBuffer,   sortedIdxSize);
    m_solverNarrowphasePass.bindBuffer(6, m_warmstartBuffer,     warmstartSize);
    m_solverNarrowphasePass.updateDescriptors();

    // solver_voxel: bodies, constraints, state, occupancy DIRECTORY, warmstarts, occupancy POOL.
    // One descriptor set per frame slot: 3 and 5 are the shared micro occupancy (1c), bound per
    // slot by setStaticOccupancyBuffers. Until then they hold a placeholder the shader never
    // reads (occBox.w == 0 makes every lookup UNKNOWN before touching a buffer).
    if (!m_solverVoxelPass.create(m_device, shader("solver_voxel.comp.spv"), 6, sizeof(ContactsPC),
                                  OCC_FRAME_SLOTS)) return false;
    m_solverVoxelPass.bindBuffer(0, m_solverBodyBuffer,  bodySize);
    m_solverVoxelPass.bindBuffer(1, m_constraintBuffer,  constrSize);
    m_solverVoxelPass.bindBuffer(2, m_solverStateBuffer, stateSize);
    m_solverVoxelPass.bindBuffer(3, m_solverBodyBuffer,  bodySize);    // placeholder: occupancy dir
    m_solverVoxelPass.bindBuffer(4, m_warmstartBuffer,   warmstartSize);
    m_solverVoxelPass.bindBuffer(5, m_solverBodyBuffer,  bodySize);    // placeholder: occupancy pool
    m_solverVoxelPass.updateDescriptors();

    // solver_dual: bodies(ro), constraints(rw), state(ro)
    if (!m_solverDualPass.create(m_device, shader("solver_dual.comp.spv"), 3, sizeof(DualPC))) return false;
    m_solverDualPass.bindBuffer(0, m_solverBodyBuffer,  bodySize);
    m_solverDualPass.bindBuffer(1, m_constraintBuffer,  constrSize);
    m_solverDualPass.bindBuffer(2, m_solverStateBuffer, stateSize);
    m_solverDualPass.updateDescriptors();

    // solver_primal: bodies(rw), constraints(ro), state(ro), bodyColor(ro), count(ro), offset(ro), list(ro)
    if (!m_solverPrimalPass.create(m_device, shader("solver_primal.comp.spv"), 7, sizeof(PrimalPC))) return false;
    m_solverPrimalPass.bindBuffer(0, m_solverBodyBuffer,            bodySize);
    m_solverPrimalPass.bindBuffer(1, m_constraintBuffer,            constrSize);
    m_solverPrimalPass.bindBuffer(2, m_solverStateBuffer,           stateSize);
    m_solverPrimalPass.bindBuffer(3, m_bodyColorBuffer,             bodyUintSize);
    m_solverPrimalPass.bindBuffer(4, m_bodyConstraintCountBuffer,   bodyUintSize);
    m_solverPrimalPass.bindBuffer(5, m_bodyConstraintOffsetBuffer,  bodyUintSize);
    m_solverPrimalPass.bindBuffer(6, m_bodyConstraintListBuffer,    adjListSize);
    m_solverPrimalPass.updateDescriptors();

    // solver_sync_out: bodies, particles
    // + binding 2: this frame slot's debris events (Phase 6: sleep + impact).
    if (!m_solverSyncOutPass.create(m_device, shader("solver_sync_out.comp.spv"), 3, sizeof(SyncOutPC),
                                    OCC_FRAME_SLOTS)) return false;
    m_solverSyncOutPass.bindBuffer(0, m_solverBodyBuffer, bodySize);
    m_solverSyncOutPass.bindBuffer(1, m_particleBuffer,   particleSize);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        m_solverSyncOutPass.bindBufferInSet(slot, 2, m_eventBuffer[slot], eventBytes);
    m_solverSyncOutPass.updateDescriptors();

    // solver_kinematic_sync: kinematic boxes(ro), bodies(rw) - movers become SolverBodies (Phase 2)
    if (!m_solverKinematicSyncPass.create(m_device, shader("solver_kinematic_sync.comp.spv"), 2,
                                          sizeof(KinematicPC), OCC_FRAME_SLOTS)) return false;
    m_solverKinematicSyncPass.bindBuffer(1, m_solverBodyBuffer, bodySize);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        m_solverKinematicSyncPass.bindBufferInSet(slot, 0, m_kinematicBoxBuffer[slot],
            static_cast<VkDeviceSize>(MAX_KINEMATIC) * sizeof(KinematicBoxGpu));
    m_solverKinematicSyncPass.updateDescriptors();

    // solver_warmstart_save: constraints(ro), warmstarts(rw), state(rw)
    // + binding 3: this frame slot's mover push-back accumulator (Phase 6a).
    if (!m_solverWarmstartSavePass.create(m_device, shader("solver_warmstart_save.comp.spv"), 5, sizeof(ConstraintsPC),
                                          OCC_FRAME_SLOTS)) return false;
    m_solverWarmstartSavePass.bindBuffer(0, m_constraintBuffer,  constrSize);
    m_solverWarmstartSavePass.bindBuffer(1, m_warmstartBuffer,   warmstartSize);
    m_solverWarmstartSavePass.bindBuffer(2, m_solverStateBuffer, stateSize);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        m_solverWarmstartSavePass.bindBufferInSet(slot, 3, m_pushBuffer[slot],
            static_cast<VkDeviceSize>(MAX_KINEMATIC) * 4u * sizeof(int32_t));
    m_solverWarmstartSavePass.bindBuffer(4, m_solverBodyBuffer, bodySize);   // 6a push cap: masses, velocities
    m_solverWarmstartSavePass.updateDescriptors();

    // solver_hardcontact: bodies(rw), occupancy(ro)
    // Final positional safety pass — projects dynamic bodies out of static
    // voxel terrain in case AVBD couldn't fully resolve under heavy stacking.
    if (!m_solverHardContactPass.create(m_device, shader("solver_hardcontact.comp.spv"), 4,
                                        sizeof(HardContactPC), OCC_FRAME_SLOTS)) return false;
    m_solverHardContactPass.bindBuffer(0, m_solverBodyBuffer, bodySize);
    m_solverHardContactPass.bindBuffer(1, m_solverBodyBuffer, bodySize);   // placeholder: occupancy dir
    m_solverHardContactPass.bindBuffer(2, m_solverStateBuffer, stateSize); // settle-probe counters
    m_solverHardContactPass.bindBuffer(3, m_solverBodyBuffer, bodySize);   // placeholder: occupancy pool
    m_solverHardContactPass.updateDescriptors();

    // solver_csr_clear: bodyConstraintCount(rw), bodyColor(rw)
    if (!m_csrClearPass.create(m_device, shader("solver_csr_clear.comp.spv"), 2, sizeof(CsrClearPC))) return false;
    m_csrClearPass.bindBuffer(0, m_bodyConstraintCountBuffer, bodyUintSize);
    m_csrClearPass.bindBuffer(1, m_bodyColorBuffer,           bodyUintSize);
    m_csrClearPass.updateDescriptors();

    // solver_csr_count: constraints(ro), state(ro), bodyConstraintCount(rw)
    if (!m_csrCountPass.create(m_device, shader("solver_csr_count.comp.spv"), 3, sizeof(ConstraintsPC))) return false;
    m_csrCountPass.bindBuffer(0, m_constraintBuffer,         constrSize);
    m_csrCountPass.bindBuffer(1, m_solverStateBuffer,        stateSize);
    m_csrCountPass.bindBuffer(2, m_bodyConstraintCountBuffer,bodyUintSize);
    m_csrCountPass.updateDescriptors();

    // solver_prefix_sum: count(ro), offset(rw), cursor(rw)
    if (!m_prefixSumPass.create(m_device, shader("solver_prefix_sum.comp.spv"), 3, sizeof(BodiesPC))) return false;
    m_prefixSumPass.bindBuffer(0, m_bodyConstraintCountBuffer, bodyUintSize);
    m_prefixSumPass.bindBuffer(1, m_bodyConstraintOffsetBuffer,bodyUintSize);
    m_prefixSumPass.bindBuffer(2, m_bodyConstraintCursorBuffer,bodyUintSize);
    m_prefixSumPass.updateDescriptors();

    // solver_csr_scatter: constraints(ro), state(ro), cursor(rw), adjacencyList(rw)
    if (!m_csrScatterPass.create(m_device, shader("solver_csr_scatter.comp.spv"), 4, sizeof(ConstraintsPC))) return false;
    m_csrScatterPass.bindBuffer(0, m_constraintBuffer,          constrSize);
    m_csrScatterPass.bindBuffer(1, m_solverStateBuffer,         stateSize);
    m_csrScatterPass.bindBuffer(2, m_bodyConstraintCursorBuffer,bodyUintSize);
    m_csrScatterPass.bindBuffer(3, m_bodyConstraintListBuffer,  adjListSize);
    m_csrScatterPass.updateDescriptors();

    // solver_body_color: constraints(ro), state(ro), bodyColor(rw), count(ro), offset(ro), list(ro)
    if (!m_bodyColorPass.create(m_device, shader("solver_body_color.comp.spv"), 6, sizeof(BodiesPC))) return false;
    m_bodyColorPass.bindBuffer(0, m_constraintBuffer,          constrSize);
    m_bodyColorPass.bindBuffer(1, m_solverStateBuffer,         stateSize);
    m_bodyColorPass.bindBuffer(2, m_bodyColorBuffer,           bodyUintSize);
    m_bodyColorPass.bindBuffer(3, m_bodyConstraintCountBuffer, bodyUintSize);
    m_bodyColorPass.bindBuffer(4, m_bodyConstraintOffsetBuffer,bodyUintSize);
    m_bodyColorPass.bindBuffer(5, m_bodyConstraintListBuffer,  adjListSize);
    m_bodyColorPass.updateDescriptors();

    return true;
}

// ============================================================
// Constraint-solver compute recording (one physics tick)
// ============================================================

void GpuParticlePhysics::recordComputeCommandsNew(VkCommandBuffer cmd, uint32_t count, float lifetimeDt,
                                                  GpuProfiler* profiler, bool instrument, uint32_t tick) {
    const uint32_t groups        = (count + DebrisShared::WORKGROUP - 1u) / DebrisShared::WORKGROUP;
    const uint32_t maxConstrGrps = (MAX_CONSTRAINTS + DebrisShared::WORKGROUP - 1u) / DebrisShared::WORKGROUP;

    auto ssBarrier = [&](VkBuffer buf) {
        insertBarrier(cmd,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            buf);
    };

    // Per-pass GPU timing. Nested under the caller's "GPU Particles" scope; emitted
    // only on the first tick of the frame (instrument) to stay under the profiler's
    // per-frame query budget. begin/end are balanced no-ops when not instrumenting.
    auto beginP = [&](const char* n) { if (instrument && profiler) profiler->startScope(cmd, n); };
    auto endP   = [&]()              { if (instrument && profiler) profiler->endScope(cmd); };

    using namespace DebrisShared;   // push-constant layouts (solver_shared.h)

    // Reset solver counters (first HASH_BASE uints) to 0 every frame so constraint counts,
    // warmstart hit/miss counters, etc. start fresh.
    vkCmdFillBuffer(cmd, m_solverStateBuffer, 0,
                    static_cast<VkDeviceSize>(HASH_BASE) * sizeof(uint32_t), 0u);
    // Initialize the warmstart hash table to HASH_EMPTY (0xFFFFFFFF) ONLY ONCE. It must
    // persist across frames so AVBD multipliers/penalties carry over — Shallot semantics.
    // Clearing per-frame here was the cause of slow gravitational sinking: λ never had a
    // chance to accumulate from frame to frame, so contacts kept restarting from cold.
    if (!m_hashInitialized) {
        vkCmdFillBuffer(cmd, m_solverStateBuffer,
                        static_cast<VkDeviceSize>(HASH_BASE) * sizeof(uint32_t),
                        static_cast<VkDeviceSize>(HASH_CAP) * sizeof(uint32_t),
                        0xFFFFFFFFu);
        // Wake bits (Phase 2 sleep) start clear. Like the hash table they persist
        // across frames — set on tick N, consumed by sync_in on tick N+1.
        vkCmdFillBuffer(cmd, m_solverStateBuffer,
                        static_cast<VkDeviceSize>(HASH_BASE + HASH_CAP) * sizeof(uint32_t),
                        static_cast<VkDeviceSize>(WAKE_WORDS) * sizeof(uint32_t),
                        0u);
        m_hashInitialized = true;
    }
    insertBarrier(cmd,
        VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        m_solverStateBuffer);

    // ---- 1. Sync in: GpuParticle → SolverBody ----
    {
        beginP("Setup");
        SyncInPC pc{ count, FIXED_DT, tick == 0 ? m_impulseCountThisFrame : 0u, 0u };
        m_solverSyncInPass.bind(cmd, m_frameSlot);
        m_solverSyncInPass.pushConstants(cmd, &pc, sizeof(pc));
        m_solverSyncInPass.dispatch(cmd, groups);
    }
    ssBarrier(m_solverBodyBuffer);

    // ---- 2. Integrate: apply gravity + damping, predict position ----
    {
        IntegratePC pc{ count, FIXED_DT, GRAVITY, m_solverFlags, m_waterPC, { m_pressureTag, m_pressureOn ? 1u : 0u, 0u, 0u } };
        m_solverIntegratePass.bind(cmd, m_frameSlot * PRESSURE_FRAME_SLOTS + m_pressureSlot);
        m_solverIntegratePass.pushConstants(cmd, &pc, sizeof(pc));
        m_solverIntegratePass.dispatch(cmd, groups);
    }
    ssBarrier(m_solverBodyBuffer);
    ssBarrier(m_solverStateBuffer);   // character-shove wake bits (Phase 2 sleep)

    // ---- 2b. Movers -> SolverBody KINEMATIC_BASE + k at this sub-step's pose (Phase 2) ----
    {
        KinematicPC kp{ m_kinematicCount, tick, FIXED_DT, 0u };
        m_solverKinematicSyncPass.bind(cmd, m_frameSlot);
        m_solverKinematicSyncPass.pushConstants(cmd, &kp, sizeof(kp));
        m_solverKinematicSyncPass.dispatch(cmd, (MAX_KINEMATIC + DebrisShared::WORKGROUP - 1u) / DebrisShared::WORKGROUP);
    }
    ssBarrier(m_solverBodyBuffer);

    // ---- 3. Grid sort (reads m_particleBuffer — previous-tick positions for broadphase) ----
    {
        endP(); beginP("GridClear");
        GridCellsPC gc{ static_cast<uint32_t>(GRID_CELLS) };
        m_gridClearPass.bind(cmd);
        m_gridClearPass.pushConstants(cmd, &gc, sizeof(gc));
        m_gridClearPass.dispatch(cmd, (GRID_CELLS + DebrisShared::WORKGROUP - 1u) / DebrisShared::WORKGROUP);
    }
    ssBarrier(m_gridCellCountBuffer);

    {
        endP(); beginP("GridBuild");
        GridCountPC gb{ count };
        m_gridBuildPass.bind(cmd);
        m_gridBuildPass.pushConstants(cmd, &gb, sizeof(gb));
        m_gridBuildPass.dispatch(cmd, groups);
    }
    insertBarrier(cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
        m_gridCellCountBuffer);

    {
        endP(); beginP("SortScan");
        const uint32_t scanBlocks = static_cast<uint32_t>(SCAN_BLOCKS);
        GridCellsPC ss{ static_cast<uint32_t>(GRID_CELLS) };

        // Pass 1: per-block exclusive scan -> gridCellOffset; block totals -> blockSums
        m_scanBlockPass.bind(cmd);
        m_scanBlockPass.pushConstants(cmd, &ss, sizeof(ss));
        m_scanBlockPass.dispatch(cmd, scanBlocks);
        ssBarrier(m_gridCellOffsetBuffer);
        ssBarrier(m_scanBlockSumsBuffer);

        // Pass 2: exclusive scan of the block totals (small; ~1024 elements)
        m_scanBlockSumsPass.bind(cmd);
        ScanBlocksPC sb{ scanBlocks };
        m_scanBlockSumsPass.pushConstants(cmd, &sb, sizeof(sb));
        m_scanBlockSumsPass.dispatch(cmd, 1);
        ssBarrier(m_scanBlockSumsBuffer);

        // Pass 3: add each block's global offset -> final exclusive prefix sum
        m_scanAddPass.bind(cmd);
        m_scanAddPass.pushConstants(cmd, &ss, sizeof(ss));
        m_scanAddPass.dispatch(cmd, scanBlocks);
    }
    ssBarrier(m_gridCellOffsetBuffer);

    {
        endP(); beginP("SortScatter");
        GridCountPC sc{ count };
        m_sortScatterPass.bind(cmd);
        m_sortScatterPass.pushConstants(cmd, &sc, sizeof(sc));
        m_sortScatterPass.dispatch(cmd, groups);
    }
    insertBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, m_gridCellOffsetBuffer);
    insertBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT, m_sortedIndexBuffer);

    // ---- 4a. Narrowphase: dynamic-dynamic contacts → constraints ----
    {
        endP(); beginP("NarrowVoxel");
        ContactsPC pc{ count, MAX_CONSTRAINTS, m_solverFlags, m_coldPenaltyScale, m_occBox };
        m_solverNarrowphasePass.bind(cmd);
        m_solverNarrowphasePass.pushConstants(cmd, &pc, sizeof(pc));
        m_solverNarrowphasePass.dispatch(cmd, groups);
    }
    ssBarrier(m_constraintBuffer);
    ssBarrier(m_solverStateBuffer);

    // ---- 4b. Voxel contacts → constraints (appended) ----
    {
        ContactsPC pc{ count, MAX_CONSTRAINTS, m_solverFlags, m_coldPenaltyScale, m_occBox };
        m_solverVoxelPass.bind(cmd, m_frameSlot);
        m_solverVoxelPass.pushConstants(cmd, &pc, sizeof(pc));
        m_solverVoxelPass.dispatch(cmd, groups);
    }
    ssBarrier(m_constraintBuffer);
    ssBarrier(m_solverStateBuffer);

    // ---- 5. Build CSR adjacency structure for graph coloring ----
    // 5a. Clear bodyConstraintCount[] and constraintColor[]
    {
        endP(); beginP("ColoringCSR");
        CsrClearPC pc{ count, MAX_CONSTRAINTS };
        m_csrClearPass.bind(cmd);
        m_csrClearPass.pushConstants(cmd, &pc, sizeof(pc));
        m_csrClearPass.dispatch(cmd, maxConstrGrps); // covers both arrays (MAX_CONSTRAINTS > count)
    }
    ssBarrier(m_bodyConstraintCountBuffer);
    ssBarrier(m_bodyColorBuffer);

    // 5b. Count how many constraints each body participates in
    {
        ConstraintsPC pc{ MAX_CONSTRAINTS };
        m_csrCountPass.bind(cmd);
        m_csrCountPass.pushConstants(cmd, &pc, sizeof(pc));
        m_csrCountPass.dispatch(cmd, maxConstrGrps);
    }
    ssBarrier(m_bodyConstraintCountBuffer);

    // 5c. Exclusive prefix sum → bodyConstraintOffset[] and bodyConstraintCursor[]
    {
        BodiesPC pc{ count };
        m_prefixSumPass.bind(cmd);
        m_prefixSumPass.pushConstants(cmd, &pc, sizeof(pc));
        m_prefixSumPass.dispatch(cmd, 1);
    }
    ssBarrier(m_bodyConstraintOffsetBuffer);
    ssBarrier(m_bodyConstraintCursorBuffer);

    // 5d. Scatter constraint indices into adjacency list using atomic cursors
    {
        ConstraintsPC pc{ MAX_CONSTRAINTS };
        m_csrScatterPass.bind(cmd);
        m_csrScatterPass.pushConstants(cmd, &pc, sizeof(pc));
        m_csrScatterPass.dispatch(cmd, maxConstrGrps);
    }
    ssBarrier(m_bodyConstraintListBuffer);

    // ---- 6. Body graph coloring: Jones-Plassmann, COLOR_ROUNDS passes ----
    // Colors BODIES: two bodies are adjacent if they share a constraint.
    // Same-color bodies have no shared constraints → safe for parallel primal writes.
    {
        BodiesPC pc{ count };
        for (int gc = 0; gc < COLOR_ROUNDS; ++gc) {
            m_bodyColorPass.bind(cmd);
            m_bodyColorPass.pushConstants(cmd, &pc, sizeof(pc));
            m_bodyColorPass.dispatch(cmd, groups);
            ssBarrier(m_bodyColorBuffer);
        }
    }

    const bool  postStab   = (m_solverFlags & SOLVER_FLAG_POST_STAB) != 0;
    const float solveAlpha = postStab ? 1.0f : SOLVER_ALPHA;

    // ---- 7. AVBD dual+primal solve loop ----
    // solveDual: per-constraint, updates lambda and grows penalty (fully parallel, no body writes)
    // solvePrimal: per-body, assembles 6×6 block system and solves via LDL; one color per pass
    endP(); beginP("Solve");
    for (int iter = 0; iter < SOLVE_ITERATIONS; ++iter) {
        // Dual: update all constraint lambdas/penalties
        {
            DualPC pc{ MAX_CONSTRAINTS, FIXED_DT, 0u, solveAlpha };
            m_solverDualPass.bind(cmd);
            m_solverDualPass.pushConstants(cmd, &pc, sizeof(pc));
            m_solverDualPass.dispatch(cmd, maxConstrGrps);
        }
        ssBarrier(m_constraintBuffer);

        // Primal: solve per body, one color at a time
        // Final sweep (ci == MAX_COLORS) solves bodies Jones-Plassmann left UNCOLORED, all in
        // one Jacobi-style pass: a colouring conflict degrades to a Jacobi update instead of
        // the body being SKIPPED (audit D1; paper §4 does the same via double buffering).
        for (uint32_t ci = 0; ci <= MAX_COLORS; ++ci) {
            const uint32_t color = (ci == MAX_COLORS) ? 0xFFFFFFFFu : ci;
            PrimalPC pc{ count, FIXED_DT, color, solveAlpha };
            m_solverPrimalPass.bind(cmd);
            m_solverPrimalPass.pushConstants(cmd, &pc, sizeof(pc));
            m_solverPrimalPass.dispatch(cmd, groups);
            ssBarrier(m_solverBodyBuffer);
        }
    }

    // ---- 7a. Post-stabilisation (avbd-demo2d) ----
    // The loop above ran at alpha = 1: it never chases pre-existing overlap, so the motion it
    // produced is physical. Record that as the velocity, THEN remove the overlap with one
    // position-only primal sweep at alpha = 0. With the default alpha = 0.99 instead, only 1%
    // of an overlap is corrected per tick (stacks visibly sink, then creep) and whatever IS
    // corrected becomes velocity (the bubbling). This breaks that trade-off.
    if (postStab) {
        {
            PrimalPC pc{ count, FIXED_DT, PRIMAL_STORE_VELOCITY, 1.0f };
            m_solverPrimalPass.bind(cmd);
            m_solverPrimalPass.pushConstants(cmd, &pc, sizeof(pc));
            m_solverPrimalPass.dispatch(cmd, groups);
            ssBarrier(m_solverBodyBuffer);
        }
        for (uint32_t ci = 0; ci <= MAX_COLORS; ++ci) {
            const uint32_t color = (ci == MAX_COLORS) ? 0xFFFFFFFFu : ci;
            PrimalPC pc{ count, FIXED_DT, color, 0.0f };
            m_solverPrimalPass.bind(cmd);
            m_solverPrimalPass.pushConstants(cmd, &pc, sizeof(pc));
            m_solverPrimalPass.dispatch(cmd, groups);
            ssBarrier(m_solverBodyBuffer);
        }
    }

    // ---- 7b. Hard-contact safety pass ----
    // Positional projection of dynamic bodies out of static-voxel overlap the AVBD solve
    // left behind (> 1 cm — genuine failures only). Same contact geometry as the voxel
    // contact pass (voxel_contact.glsl), and velocity-neutral under SOLVER_FLAG_HC_NEUTRAL
    // (docs/DebrisSettlingPlan.md §R defect 5: it used to turn its push into launch velocity).
    {
        endP(); beginP("Finalize");
        HardContactPC pc{ count, m_solverFlags, 0.0f, 0.0f, m_occBox };
        m_solverHardContactPass.bind(cmd, m_frameSlot);
        m_solverHardContactPass.pushConstants(cmd, &pc, sizeof(pc));
        m_solverHardContactPass.dispatch(cmd, groups);
    }
    ssBarrier(m_solverBodyBuffer);

    // ---- 8. Sync out: SolverBody → GpuParticle ----
    {
        SyncOutPC pc{ count, FIXED_DT, lifetimeDt, m_solverFlags };
        m_solverSyncOutPass.bind(cmd, m_frameSlot);
        m_solverSyncOutPass.pushConstants(cmd, &pc, sizeof(pc));
        m_solverSyncOutPass.dispatch(cmd, groups);
    }
    ssBarrier(m_particleBuffer);

    // ---- 9. Warmstart save: scatter final lambda/penalty/stick into hash table ----
    // Must run AFTER the dual+primal converge so that the persisted values are post-solve.
    {
        ConstraintsPC pc{ MAX_CONSTRAINTS };
        m_solverWarmstartSavePass.bind(cmd, m_frameSlot);
        m_solverWarmstartSavePass.pushConstants(cmd, &pc, sizeof(pc));
        m_solverWarmstartSavePass.dispatch(cmd, maxConstrGrps);
    }
    ssBarrier(m_warmstartBuffer);
    ssBarrier(m_solverStateBuffer);
    endP();
}

// ============================================================
// Per-frame CPU interface
// ============================================================

void GpuParticlePhysics::queueSpawn(const SpawnParams& p) {
    if (m_freeSlots.empty()) {
        LOG_WARN("GpuParticlePhysics", "Particle pool full, spawn ignored");
        return;
    }

    std::pop_heap(m_freeSlots.begin(), m_freeSlots.end(), std::greater<uint32_t>());
    uint32_t slot = m_freeSlots.back();   // the lowest free slot
    m_freeSlots.pop_back();

    m_slots[slot].lifetimeRemaining = p.lifetime;
    m_slots[slot].active            = true;
    ++m_slotSerial[slot];   // Phase 6: a consumer holding (slot, serial) sees the recycle
    ++m_activeCount;
    if (slot + 1 > m_highWaterSlot) m_highWaterSlot = slot + 1;

    // Build GPU particle. prevPosition = position - velocity*dt approximation.
    // We don't have dt here, so use a small fixed step (physics will correct quickly).
    constexpr float DT_APPROX = 1.0f / 60.0f;
    GpuParticle gp{};
    gp.position     = p.position;
    gp.lifetime     = p.lifetime;
    gp.prevPosition = p.position - p.velocity * DT_APPROX;
    gp.maxLifetime  = p.lifetime;
    gp.rotation     = glm::vec4(p.rotation.x, p.rotation.y, p.rotation.z, p.rotation.w);
    gp.angularVel   = p.angularVel;
    gp.flags        = DebrisShared::PARTICLE_ACTIVE | p.typeFlags;
    gp.scale        = p.scale;
    gp.materialIndex= (materialNameToIndex(p.materialName) & DebrisShared::MATERIAL_MASK)
                    | ((p.slice & DebrisShared::SLICE_MASK) << DebrisShared::SLICE_SHIFT);
    // color is unused by debris rendering (debris is textured), so repurpose it to carry the baked
    // light sampled at the spawn position (sky, blockR, blockG, blockB, each 0..15). The expand
    // compute shader packs it into the instance's reserved2; dynamic_voxel.vert reads it. Default
    // = full sky (15,0,0,0) so debris without a sampler / outside loaded chunks looks as before.
    gp.color = m_lightSampler ? m_lightSampler(p.position) : glm::vec4(15.0f, 0.0f, 0.0f, 0.0f);

    m_pendingSpawns.push_back({ slot, gp });
}

void GpuParticlePhysics::update(float dt) {
    // ---- Position logging: read back previous frame's particle data ----
    if (m_readbackPending && m_readbackReady && m_positionLogging && m_posLogFile.is_open()) {
        m_readbackPending = false;
        m_readbackReady   = false;
        const GpuParticle* particles = static_cast<const GpuParticle*>(m_readbackMapped);

        // Frame header: F,frame,dt,ticks,alpha,activeCount,char_cx,char_cy,char_cz,char_vx,char_vy,char_vz,char_active,snap_ticks
        // dt / ticks are THIS frame's; the snapshot is an earlier frame's, and frames whose copy was skipped (one pending) are not
        // logged - summed, they undercount time (~10 g for a free fall, WaterCore 37). snap_ticks = the solver's total ticks at the
        // snapshot: the clock to use (A2j). Appended last so older readers' columns do not move.
        m_posLogFile << "F," << m_posLogFrameCounter
                     << "," << m_lastRealDt
                     << "," << m_physicsTicks
                     << "," << (m_timeAccumulator / FIXED_DT)
                     << "," << m_activeCount;
        // Character columns: the player's first body-part box and its velocity (the movers).
        if (!m_movers.empty()) {
            const glm::vec3& c = m_movers.front().center;
            const glm::vec3& v = m_movers.front().velocity;
            m_posLogFile << "," << c.x << "," << c.y << "," << c.z
                         << "," << v.x << "," << v.y << "," << v.z
                         << "," << m_movers.size();
        } else {
            m_posLogFile << ",0,0,0,0,0,0,0";
        }
        m_posLogFile << "," << m_readbackTicks << "\n";

        // Particle lines: P,frame,slot,pos_x,pos_y,pos_z,prev_x,prev_y,prev_z,flags,material
        uint32_t logged = 0;
        for (uint32_t i = 0; i < m_highWaterSlot && logged < m_posLogMax; ++i) {
            if (!(particles[i].flags & 1u)) continue; // not active
            const auto& p = particles[i];
            m_posLogFile << "P," << m_posLogFrameCounter
                         << "," << i
                         << "," << p.position.x << "," << p.position.y << "," << p.position.z
                         << "," << p.prevPosition.x << "," << p.prevPosition.y << "," << p.prevPosition.z
                         << "," << p.flags << "," << p.materialIndex << "\n";
            ++logged;
        }
        m_posLogFile.flush();
        ++m_posLogFrameCounter;
    }

    // Clamp dt to prevent spiral-of-death
    float realDt = std::min(dt, 0.25f);
    m_lastRealDt = realDt;

    // Fixed-timestep accumulator: step physics only when enough real time has passed.
    // This prevents the simulation from running too fast at high frame rates
    // (e.g., 4x speed at 240 FPS) or too slow at low frame rates.
    m_timeAccumulator += realDt;
    m_physicsTicks = 0;
    while (m_timeAccumulator >= FIXED_DT) {
        m_timeAccumulator -= FIXED_DT;
        ++m_physicsTicks;
    }
    // Cap to prevent spiral-of-death (e.g., after a long stall)
    if (m_physicsTicks > 4) {
        m_physicsTicks = 4;
        m_timeAccumulator = 0.0f;
    }
    // Debug freeze / single-step: only budgeted ticks run, and lifetimes age by exactly the
    // simulated time (so a frozen pile neither moves nor expires).
    if (m_frozen) {
        m_timeAccumulator = 0.0f;
        m_physicsTicks = std::min<uint32_t>(m_stepBudget, 4u);
        m_stepBudget  -= m_physicsTicks;
        realDt         = m_physicsTicks * FIXED_DT;
        m_lastRealDt   = realDt;
    }
    m_totalTicks += m_physicsTicks;

    // Scripted kinematic boxes (1f) move and age by SIMULATED time, so a frozen solver stepped
    // tick by tick drives them deterministically.
    // The GPU ticks of THIS frame start from the frame-start pose (solver_kinematic_sync adds
    // velocity*dt*tick), so upload first, then advance the CPU copy to the frame-end pose.
    // Frame-start snapshot of the scripted boxes (the mover feed may stage after the advance
    // below), then the unconditional upload: a box that expired last frame must also leave.
    m_kinematicBoxesFrameStart = m_kinematicBoxes;
    writeColliderBuffer();
    if (!m_kinematicBoxes.empty()) {
        const float simDt = static_cast<float>(m_physicsTicks) * FIXED_DT;
        for (auto it = m_kinematicBoxes.begin(); it != m_kinematicBoxes.end(); ) {
            it->second.center += it->second.velocity * simDt;
            it->second.ttl    -= simDt;
            it = (it->second.ttl <= 0.0f) ? m_kinematicBoxes.erase(it) : std::next(it);
        }
    }

    // Age CPU-side slots using real elapsed time (frame-rate independent).
    // The GPU integrate shader does the same via lifetimeDt push constant.
    uint32_t newHigh = 0;
    for (uint32_t i = 0; i < m_highWaterSlot; ++i) {
        if (!m_slots[i].active) continue;
        m_slots[i].lifetimeRemaining -= realDt;
        if (m_slots[i].lifetimeRemaining <= 0.0f) {
            m_slots[i].active = false;
            releaseSlot(i);
            m_pendingDeactivations.push_back(i); // clear its GPU ACTIVE flag this frame
            --m_activeCount;
        } else {
            newHigh = i + 1;
        }
    }
    m_highWaterSlot = newHigh;
    if (m_activeCount == 0 && m_pendingSpawns.empty()) m_hashInitialized = false;   // as despawnAll

    // Auto-stop logging when all particles have died
    if (m_positionLogging && m_activeCount == 0 && m_pendingSpawns.empty() && m_posLogFrameCounter > 0) {
        stopPositionLog();
    }

    // Write pending spawns into the staging buffer
    for (const auto& pc : m_pendingSpawns) {
        GpuParticle* staging = static_cast<GpuParticle*>(m_stagingMapped);
        staging[pc.slotIndex] = pc.data;
        if (pc.slotIndex + 1 > m_highWaterSlot)
            m_highWaterSlot = pc.slotIndex + 1;
    }

    // Snapshot pending list for this frame, clear for next
    m_pendingThisFrame = std::move(m_pendingSpawns);
    m_pendingSpawns.clear();

    // Record timing stats into ring buffer
    if (m_timingRing.size() < TIMING_RING_SIZE)
        m_timingRing.resize(TIMING_RING_SIZE);
    FrameTimingEntry& te = m_timingRing[m_timingRingHead % TIMING_RING_SIZE];
    te.dt           = realDt;
    te.accumulator  = m_timeAccumulator;
    te.interpAlpha  = m_timeAccumulator / FIXED_DT;
    te.physicsTicks = m_physicsTicks;
    te.activeCount  = m_activeCount;
    te.frameNumber  = m_timingFrameCounter;
    ++m_timingRingHead;
    ++m_timingFrameCounter;
}

// ============================================================
// Compute command recording
// ============================================================

void GpuParticlePhysics::setStaticOccupancyBuffers(const VkBuffer dir[OCC_FRAME_SLOTS], VkDeviceSize dirBytes,
                                                   const VkBuffer pool[OCC_FRAME_SLOTS], VkDeviceSize poolBytes) {
    if (!m_initialized) return;
    for (uint32_t s = 0; s < OCC_FRAME_SLOTS; ++s) {
        if (dir[s] == VK_NULL_HANDLE || pool[s] == VK_NULL_HANDLE) {
            LOG_ERROR("GpuParticlePhysics", "shared occupancy slot has no buffer: debris will be HELD (frozen_unknown)");
            return;
        }
        m_solverVoxelPass.bindBufferInSet(s, 3, dir[s], dirBytes);
        m_solverVoxelPass.bindBufferInSet(s, 5, pool[s], poolBytes);
        m_solverHardContactPass.bindBufferInSet(s, 1, dir[s], dirBytes);
        m_solverHardContactPass.bindBufferInSet(s, 3, pool[s], poolBytes);
    }
    m_solverVoxelPass.updateDescriptors();
    m_solverHardContactPass.updateDescriptors();
    m_staticOccWired = true;
    LOG_INFO("GpuParticlePhysics", "debris collides against the shared micro occupancy pool");
}

void GpuParticlePhysics::setStaticOccupancyBox(const glm::ivec3& boxMinChunk, bool ready,
                                               int microPerAxis) {
    const int flags = (ready && m_staticOccWired) ? (1 | ((microPerAxis & 0xF) << 8)) : 0;
    m_occBox = { boxMinChunk.x, boxMinChunk.y, boxMinChunk.z, flags };
}

void GpuParticlePhysics::recordComputeCommands(VkCommandBuffer cmd, uint32_t frameIndex, GpuProfiler* profiler) {
    // Settle probe: this frame slot's fence has retired (we are recording into its command
    // buffer), so the ticks copied into its ring slot PROBE_FRAMES frames ago are readable.
    // Consumed before any early-out so no tick is lost when the pool empties.
    if (m_initialized) {
        m_probeFrame = frameIndex % PROBE_FRAMES;
        consumeProbeSlot(m_probeFrame);
    }
    // The shared occupancy's slot for this frame (uploaded after this slot's fence, before now).
    m_frameSlot = frameIndex % OCC_FRAME_SLOTS;
    // Phase 6: events this slot's ticks wrote two frames ago are readable now (its fence retired).
    if (m_initialized) consumeEventSlot(m_frameSlot);
    if (m_initialized && m_wetMapped[m_frameSlot]) {   // WaterCore 20: this frame's water-volume boxes (the slot's fence has retired)
        auto* w = static_cast<uint32_t*>(m_wetMapped[m_frameSlot]);
        const uint32_t nb = static_cast<uint32_t>(std::min<size_t>(m_waterBoxes.size(), DebrisShared::MAX_WATER_BOXES));
        w[4] = nb;
        auto* bmin = reinterpret_cast<float*>(w + 8);
        auto* bmax = bmin + 4 * DebrisShared::MAX_WATER_BOXES;
        for (uint32_t k = 0; k < nb; ++k) {
            bmin[4 * k + 0] = m_waterBoxes[k].first.x;  bmin[4 * k + 1] = m_waterBoxes[k].first.y;  bmin[4 * k + 2] = m_waterBoxes[k].first.z;  bmin[4 * k + 3] = 0.0f;
            bmax[4 * k + 0] = m_waterBoxes[k].second.x; bmax[4 * k + 1] = m_waterBoxes[k].second.y; bmax[4 * k + 2] = m_waterBoxes[k].second.z; bmax[4 * k + 3] = 0.0f;
        }
        m_wetStats.boxes = nb;
        m_wetStats.boxesDropped = static_cast<uint32_t>(m_waterBoxes.size() - nb);
        m_wetStampSec[m_frameSlot] = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    // Position log: its single buffer was copied by THIS slot; readable now, never earlier.
    if (m_readbackPending && m_readbackSlot == m_frameSlot) m_readbackReady = true;
    // Movers for this frame's ticks into THIS slot's buffer: its fence has retired, so no
    // in-flight frame reads it (Phase 2, frames-in-flight).
    if (m_kinematicBoxMapped[m_frameSlot] && !m_kinematicStage.empty())
        std::memcpy(m_kinematicBoxMapped[m_frameSlot], m_kinematicStage.data(),
                    m_kinematicStage.size() * sizeof(DebrisShared::KinematicBoxGpu));
    // Water (6c): this frame's directory + tiles into THIS slot (its fence has retired).
    if (m_waterDirMapped[m_frameSlot]) {
        const size_t dirN = static_cast<size_t>(DebrisShared::WATER_DIR_CHUNKS) * DebrisShared::WATER_DIR_CHUNKS;
        if (m_waterDirStage.size() == dirN)
            std::memcpy(m_waterDirMapped[m_frameSlot], m_waterDirStage.data(), dirN * sizeof(uint32_t));
        else
            std::memset(m_waterDirMapped[m_frameSlot], 0xFF, dirN * sizeof(uint32_t));   // no water data
        if (!m_waterCellStage.empty() && m_waterTileMapped[m_frameSlot])
            std::memcpy(m_waterTileMapped[m_frameSlot], m_waterCellStage.data(),
                        m_waterCellStage.size() * sizeof(uint32_t));
    }

    // Enter if anything is alive, spawning, or being retired this frame. The
    // deactivation check is required: when the last particles die, activeCount
    // is 0 and there are no spawns, but we still must clear their GPU flags.
    if (!m_initialized ||
        (m_activeCount == 0 && m_pendingThisFrame.empty() && m_pendingDeactivations.empty()))
        return;

    const bool didTransfer = !m_pendingThisFrame.empty() || !m_pendingDeactivations.empty();

    // ---- 1. Upload pending spawns from staging buffer ----
    for (const auto& pc : m_pendingThisFrame) {
        VkBufferCopy region{};
        region.srcOffset = static_cast<VkDeviceSize>(pc.slotIndex) * sizeof(GpuParticle);
        region.dstOffset = region.srcOffset;
        region.size      = sizeof(GpuParticle);
        vkCmdCopyBuffer(cmd, m_stagingBuffer, m_particleBuffer, 1, &region);
    }
    m_pendingThisFrame.clear();

    // ---- 1b. Clear slots the CPU retired this frame ----
    // Zero each retired slot so its GPU ACTIVE flag is cleared. Without this a
    // retired slot keeps its flag and gets re-counted by the expand shader the
    // moment a later spawn raises the high-water mark back over it, making
    // previously-vanished debris reappear. (The GPU lifetime drain can't be
    // relied on: it only runs on physics-tick frames and only for slots below
    // the dispatch high-water mark.) Zeroing the whole slot is safe — a re-used
    // slot is fully overwritten by its spawn copy before the next dispatch.
    //
    // Slots from a single break wave are allocated contiguously (LIFO free
    // list), so coalesce contiguous runs into one fill — a mass simultaneous
    // death (one shatter, uniform lifetime) collapses to a single command.
    if (!m_pendingDeactivations.empty()) {
        std::sort(m_pendingDeactivations.begin(), m_pendingDeactivations.end());
        size_t r = 0;
        while (r < m_pendingDeactivations.size()) {
            uint32_t runStart = m_pendingDeactivations[r];
            uint32_t runEnd   = runStart; // inclusive
            while (r + 1 < m_pendingDeactivations.size() &&
                   m_pendingDeactivations[r + 1] == runEnd + 1) {
                runEnd = m_pendingDeactivations[++r];
            }
            ++r;
            vkCmdFillBuffer(cmd, m_particleBuffer,
                static_cast<VkDeviceSize>(runStart) * sizeof(GpuParticle),
                static_cast<VkDeviceSize>(runEnd - runStart + 1) * sizeof(GpuParticle),
                0u);
        }
        m_pendingDeactivations.clear();
    }

    // Barrier: TRANSFER_WRITE → COMPUTE_SHADER_READ/WRITE (particle buffer)
    if (didTransfer) {
        insertBarrier(cmd,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
            m_particleBuffer);
    }

    // Dispatch only up to the highest active slot, not the full 10K pool.
    const uint32_t count  = m_highWaterSlot;
    const uint32_t groups = (count + DebrisShared::WORKGROUP - 1u) / DebrisShared::WORKGROUP;
    if (groups == 0) { m_impulseStage.clear(); return; } // nothing to simulate (or to push)

    // Impulses (Phase 4) go to the first frame whose ticks actually RUN: a frozen or stepped
    // solver keeps them queued until its next step, so none is lost or applied twice. This
    // slot's fence has retired (see the movers above), so the copy cannot race the GPU.
    m_impulseCountThisFrame = 0;
    if (m_physicsTicks > 0 && !m_impulseStage.empty() && m_impulseMapped[m_frameSlot]) {
        m_impulseCountThisFrame = static_cast<uint32_t>(m_impulseStage.size());
        std::memcpy(m_impulseMapped[m_frameSlot], m_impulseStage.data(),
                    m_impulseStage.size() * sizeof(DebrisShared::ImpulseGpu));
        m_impulsesSubmitted += m_impulseStage.size();
        m_impulseStage.clear();
    }

    // ---- Fixed-timestep physics loop (AVBD — the only pipeline; the legacy XPBD
    //      particle_integrate/collide path was deleted 2026-10-04, DebrisInteractionPlan D4) ----
    if (m_physicsTicks > 0 && m_eventBuffer[m_frameSlot] != VK_NULL_HANDLE) {
        // Phase 6: this frame's ticks append to this slot's event buffer from count 0.
        vkCmdFillBuffer(cmd, m_eventBuffer[m_frameSlot], 0, DebrisShared::EVENT_HEADER_UINTS * 4u, 0u);
        if (m_wetBuffer[m_frameSlot] != VK_NULL_HANDLE) {   // WaterCore 20: this frame's wet bodies append from 0 (the boxes stay)
            vkCmdFillBuffer(cmd, m_wetBuffer[m_frameSlot], 0, 16u, 0u);
            insertBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                          m_wetBuffer[m_frameSlot]);
        }
        m_wetWritten[m_frameSlot] = true;
        if (m_exchangeBuffer[m_frameSlot] != VK_NULL_HANDLE) {   // WaterCore E2: this frame's exchange appends from 0
            vkCmdFillBuffer(cmd, m_exchangeBuffer[m_frameSlot], 0, DebrisShared::EVENT_HEADER_UINTS * 4u, 0u);
            insertBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                          m_exchangeBuffer[m_frameSlot]);
        }
        if (m_pushBuffer[m_frameSlot] != VK_NULL_HANDLE) {
            vkCmdFillBuffer(cmd, m_pushBuffer[m_frameSlot], 0, VK_WHOLE_SIZE, 0u);   // Phase 6a
            insertBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                          VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                          m_pushBuffer[m_frameSlot]);
            m_pushOwners[m_frameSlot] = m_kinematicOwnerStage;   // whose box is which, THIS frame
        }
        insertBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
                      m_eventBuffer[m_frameSlot]);
        m_eventsWritten[m_frameSlot] = true;
    }
    if (m_pwOfBuffer[m_pressureSlot] != VK_NULL_HANDLE && !m_pwCleared[m_pressureSlot]) {   // WaterCore 31: no body has a window until a water call writes one
        vkCmdFillBuffer(cmd, m_pwOfBuffer[m_pressureSlot], 0, VK_WHOLE_SIZE, 0u);
        insertBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                      VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT, m_pwOfBuffer[m_pressureSlot]);
        m_pwCleared[m_pressureSlot] = true;
    }
    if (m_physicsTicks > 0 && m_pressureOn) {
        // WaterCore 31: this frame's windows were written by the water volumes' calls, submitted earlier on this queue - a barrier's
        // first scope covers every command submitted before it, so the ticks read the finished windows
        VkMemoryBarrier mb{}; mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT; mb.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, 0, 1, &mb, 0, nullptr, 0, nullptr);
    }
    for (uint32_t tick = 0; tick < m_physicsTicks; ++tick) {
        const float lifetimeDtThisTick = (tick == 0) ? m_lastRealDt : 0.0f;
        // Per-pass GPU timing only on the first tick (query-budget safe).
        recordComputeCommandsNew(cmd, count, lifetimeDtThisTick, profiler, tick == 0, tick);
        if (m_probeActive) recordProbeCopy(cmd, count, tick);
    }
    if (m_physicsTicks > 0 && m_eventBuffer[m_frameSlot] != VK_NULL_HANDLE)
        insertBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                      VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, m_eventBuffer[m_frameSlot]);
    if (m_physicsTicks > 0 && m_pushBuffer[m_frameSlot] != VK_NULL_HANDLE)
        insertBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                      VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, m_pushBuffer[m_frameSlot]);
    if (m_physicsTicks > 0 && m_wetBuffer[m_frameSlot] != VK_NULL_HANDLE)   // WaterCore 20
        insertBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                      VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, m_wetBuffer[m_frameSlot]);
    if (m_physicsTicks > 0 && m_exchangeBuffer[m_frameSlot] != VK_NULL_HANDLE)   // WaterCore E2
        insertBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_HOST_BIT,
                      VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT, m_exchangeBuffer[m_frameSlot]);

    // ---- 4. Reset instanceCount in indirect draw buffer ----
    // Always expand for rendering (even if 0 physics ticks — new spawns need faces)
    vkCmdFillBuffer(cmd, m_indirectDrawBuffer, 4, 4, 0);
    insertBarrier(cmd,
        VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_ACCESS_TRANSFER_WRITE_BIT,
        VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT,
        m_indirectDrawBuffer, 16);

    // ---- 5. Expand pass ----
    // Smooth rendering between fixed-timestep physics ticks.
    // interpAlpha = fraction of FIXED_DT elapsed since the last completed tick.
    // The expand shader extrapolates: renderPos = position + velocity * alpha.
    DebrisShared::ExpandPC epc;   // layout: solver_shared.h PHX_PC_EXPAND
    epc.count        = count;
    epc.maxFaceSlots = MAX_FACE_SLOTS;
    epc.interpAlpha  = m_timeAccumulator / FIXED_DT;

    m_expandPass.bind(cmd);
    m_expandPass.pushConstants(cmd, &epc, sizeof(epc));
    m_expandPass.dispatch(cmd, groups);

    // ---- 6. Final barriers: compute → vertex input ----
    insertBarrier(cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
        VK_ACCESS_SHADER_WRITE_BIT,
        VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT,
        m_faceBuffer);

    // Indirect draw buffer: COMPUTE_WRITE → INDIRECT_COMMAND_READ
    insertBarrier(cmd,
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
        VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT,
        VK_ACCESS_SHADER_WRITE_BIT,
        VK_ACCESS_INDIRECT_COMMAND_READ_BIT,
        m_indirectDrawBuffer, 16);

    // ---- 7. Position logging readback (if active) ----
    if (m_positionLogging && m_readbackBuffer != VK_NULL_HANDLE && !m_readbackPending) {
        // One buffer, so one copy in flight: it is read in update() only after THIS slot's fence
        // (m_readbackReady, set when this slot records again). Before 2026-10-07 the next frame
        // read it while the frame that wrote it could still be in flight (2 frames in flight).
        m_readbackSlot = m_frameSlot;
        // Barrier: particle buffer COMPUTE_WRITE → TRANSFER_READ
        insertBarrier(cmd,
            VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT,
            VK_ACCESS_SHADER_WRITE_BIT,
            VK_ACCESS_TRANSFER_READ_BIT,
            m_particleBuffer);

        VkBufferCopy region{};
        region.srcOffset = 0;
        region.dstOffset = 0;
        region.size      = static_cast<VkDeviceSize>(m_highWaterSlot) * sizeof(GpuParticle);
        if (region.size > 0) {
            vkCmdCopyBuffer(cmd, m_particleBuffer, m_readbackBuffer, 1, &region);
        }
        m_readbackPending = true;
        m_readbackTicks = m_totalTicks;   // WaterCore A2j: the snapshot's own time (this frame's ticks are dispatched above)
    }
}

void GpuParticlePhysics::setWaterVolumeBoxes(const std::vector<std::pair<glm::vec3, glm::vec3>>& boxes) {
    m_waterBoxes = boxes;
    if (boxes.empty()) m_wetBodies.clear();   // no volume, no wet body (else the last list would linger)
}

void GpuParticlePhysics::consumeEventSlot(uint32_t slot) {
    if (slot >= OCC_FRAME_SLOTS || !m_eventsWritten[slot] || !m_eventMapped[slot]) return;
    m_eventsWritten[slot] = false;
    // Phase 6a: mover push-back (same slot, same fence). Force sums over the frame's ticks x the
    // tick length = the impulse the debris put on each owner's boxes.
    if (m_pushMapped[slot]) {
        const auto* fp = static_cast<const int32_t*>(m_pushMapped[slot]);
        const auto& owners = m_pushOwners[slot];
        for (size_t k = 0; k < owners.size() && k < DebrisShared::MAX_KINEMATIC; ++k) {
            if (owners[k] == 0 || fp[k * 4 + 3] == 0) continue;
            const glm::vec3 f(fp[k * 4 + 0], fp[k * 4 + 1], fp[k * 4 + 2]);
            m_moverImpulses[owners[k]] += f * (FIXED_DT / DebrisShared::MOVER_PUSH_SCALE);
        }
    }
    if (m_wetMapped[slot] && m_wetWritten[slot]) {   // WaterCore 20: same slot, same fence; a slot without ticks keeps the old list
        m_wetWritten[slot] = false;
        const auto* ww = static_cast<const uint32_t*>(m_wetMapped[slot]);
        const uint32_t wc = ww[0], wsN = std::min(wc, DebrisShared::MAX_WET_BODIES);
        m_wetStats.pressPushed = ww[1]; m_wetStats.pressFellBack = ww[2]; m_wetStats.pressNoWindow = ww[3];   // WaterCore 31
        m_wetStats.recordsTotal += wc; m_wetStats.recordsDropped += wc - wsN;
        const auto* wr = reinterpret_cast<const DebrisShared::WetBodyGpu*>(reinterpret_cast<const char*>(ww) + DebrisShared::WET_HEADER_BYTES);
        const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const float age = static_cast<float>(std::max(0.0, now - m_wetStampSec[slot]));
        std::vector<WetBody> latest;
        std::unordered_map<uint32_t, size_t> at;   // slot -> index: a body's LAST tick wins (records are in tick order)
        for (uint32_t k = 0; k < wsN; ++k) {
            uint32_t bslot; std::memcpy(&bslot, &wr[k].posSlot.w, sizeof(uint32_t));
            WetBody b;
            b.centre = glm::vec3(wr[k].posSlot.x, wr[k].posSlot.y, wr[k].posSlot.z);
            b.halfExtents = glm::vec3(wr[k].halfExt.x, wr[k].halfExt.y, wr[k].halfExt.z);
            b.velocity = glm::vec3(wr[k].vel.x, wr[k].vel.y, wr[k].vel.z);
            b.slot = bslot; b.serial = slotSerial(bslot); b.ageSeconds = age;
            b.pressAccY = wr[k].halfExt.w; b.pressCap = wr[k].vel.w;   // 31 (0 when the pressure path did not run)
            b.waterSurface = wr[k].waterDebug.x; b.submerged = wr[k].waterDebug.y;
            b.buoyAccY = wr[k].waterDebug.z; b.materialBuoyancy = wr[k].waterDebug.w;
            auto it = at.find(bslot);
            if (it == at.end()) { at.emplace(bslot, latest.size()); latest.push_back(b); } else latest[it->second] = b;
        }
        std::unordered_map<uint64_t, bool> before;
        for (const WetBody& b : m_wetBodies) before[(static_cast<uint64_t>(b.slot) << 32) | b.serial] = true;
        for (WetBody& b : latest) b.fresh = before.find((static_cast<uint64_t>(b.slot) << 32) | b.serial) == before.end();
        m_wetBodies.swap(latest);
    }
    if (m_exchangeMapped[slot]) {   // WaterCore E2: same slot, same fence
        const auto* xw = static_cast<const uint32_t*>(m_exchangeMapped[slot]);
        const uint32_t xc = xw[0], xs = std::min(xc, DebrisShared::MAX_WATER_EXCHANGE);
        m_exchangeTotal += xc; m_exchangeDropped += xc - xs;
        const auto* xr = reinterpret_cast<const DebrisShared::WaterExchangeGpu*>(xw + DebrisShared::EVENT_HEADER_UINTS);
        m_waterExchange.reserve(m_waterExchange.size() + xs);
        for (uint32_t k = 0; k < xs; ++k) {
            WaterExchange e;
            e.position = glm::vec3(xr[k].posMass.x, xr[k].posMass.y, xr[k].posMass.z); e.mass = xr[k].posMass.w;
            e.dv = glm::vec3(xr[k].dvRadius.x, xr[k].dvRadius.y, xr[k].dvRadius.z); e.radius = xr[k].dvRadius.w;
            m_waterExchange.push_back(e);
        }
        if (m_waterExchange.size() > 4 * DebrisShared::MAX_WATER_EXCHANGE) m_waterExchange.clear();   // nobody drains: bounded
    }
    const auto* words = static_cast<const uint32_t*>(m_eventMapped[slot]);
    const uint32_t count  = words[0];
    const uint32_t stored = std::min(count, DebrisShared::MAX_DEBRIS_EVENTS);
    m_eventsTotal   += count;
    m_eventsDropped += count - stored;
    const auto* ev = reinterpret_cast<const DebrisShared::DebrisEventGpu*>(words + DebrisShared::EVENT_HEADER_UINTS);
    m_events.reserve(m_events.size() + stored);
    for (uint32_t k = 0; k < stored; ++k) {
        DebrisEvent e;
        e.slot          = ev[k].info.x;
        e.type          = ev[k].info.y;
        e.materialIndex = ev[k].info.z;
        std::memcpy(&e.speed, &ev[k].info.w, sizeof(float));
        e.position      = glm::vec3(ev[k].posScale.x, ev[k].posScale.y, ev[k].posScale.z);
        e.scale         = ev[k].posScale.w;
        e.serial        = slotSerial(e.slot);
        m_events.push_back(e);
    }
    // A consumer that never drains (no DebrisRuntime) must not grow without bound.
    constexpr size_t kMaxQueued = 8u * DebrisShared::MAX_DEBRIS_EVENTS;
    if (m_events.size() > kMaxQueued) {
        m_eventsDropped += m_events.size() - kMaxQueued;
        m_events.erase(m_events.begin(), m_events.begin() + (m_events.size() - kMaxQueued));
    }
}

void GpuParticlePhysics::setWater(const glm::ivec2& dirMinChunkXZ, bool implicitSea, float seaLevel,
                                  std::vector<uint32_t> dir, std::vector<uint32_t> cells) {
    const size_t tileWords = static_cast<size_t>(DebrisShared::WATER_TILE_CELLS) * DebrisShared::WATER_TILE_CELLS * DebrisShared::WATER_CELL_WORDS;
    const size_t maxWords  = DebrisShared::WATER_MAX_TILES * tileWords;
    if (cells.size() > maxWords) cells.resize(maxWords);   // the builder caps first (and counts)
    m_waterDirStage  = std::move(dir);
    m_waterCellStage = std::move(cells);
    int seaBits = 0;
    std::memcpy(&seaBits, &seaLevel, sizeof(int));
    m_waterPC = DebrisShared::ivec4{dirMinChunkXZ.x, dirMinChunkXZ.y, implicitSea ? 1 : 0, seaBits};
}

float GpuParticlePhysics::stagedWaterSurface(int x, int z, float bodyTop, glm::vec2* flow) const {
    using namespace DebrisShared;
    if (flow) *flow = glm::vec2(0.0f);
    float seaY = 0.0f;
    std::memcpy(&seaY, &m_waterPC.w, sizeof(float));
    const float background = m_waterPC.z != 0 ? seaY : WATER_DRY;
    const int d = phxWaterDirIndex(x, z, m_waterPC.x, m_waterPC.y);
    if (d < 0 || static_cast<size_t>(d) >= m_waterDirStage.size()) return background;
    const uint32_t tile = m_waterDirStage[static_cast<size_t>(d)];
    if (tile == WATER_TILE_NONE) return background;
    const size_t c = (static_cast<size_t>(tile) * WATER_TILE_CELLS * WATER_TILE_CELLS +
                      static_cast<size_t>(phxWaterCellIndex(x, z))) * WATER_CELL_WORDS;
    if (c + WATER_CELL_WORDS > m_waterCellStage.size()) return background;
    auto get = [&](size_t at) { float v = WATER_DRY; std::memcpy(&v, &m_waterCellStage[at], sizeof(float)); return v; };
    const float top1 = get(c);
    const float surface = phxWaterRunSurface(top1, get(c + 1), get(c + 3), get(c + 4), bodyTop);
    if (flow && surface == top1 && surface > WATER_DRY) *flow = glm::unpackHalf2x16(m_waterCellStage[c + 2]);
    return surface;
}

bool GpuParticlePhysics::readPressureWindow(uint32_t slot, DebrisShared::PressureWindowGpu& hdr, std::vector<float>& data) {
    if (!m_vkdev || m_pwOfBuffer[m_pressureSlot] == VK_NULL_HANDLE || slot >= MAX_PARTICLES) return false;
    vkDeviceWaitIdle(m_device);
    const VkDeviceSize maxData = static_cast<VkDeviceSize>(DebrisShared::PRESSURE_WINDOW_MAX_DIM) * DebrisShared::PRESSURE_WINDOW_MAX_DIM * DebrisShared::PRESSURE_WINDOW_MAX_DIM * 4u;
    VkBuffer st = VK_NULL_HANDLE; VkDeviceMemory sm = VK_NULL_HANDLE; void* mp = nullptr;
    if (!createHostBuffer(64 + maxData, st, sm, mp, "pressure window readback")) return false;
    auto copy = [&](VkBuffer src, VkDeviceSize off, VkDeviceSize bytes, VkDeviceSize dst) {
        VkCommandBuffer cmd = m_vkdev->beginSingleTimeCommands();
        VkBufferCopy r{off, dst, bytes}; vkCmdCopyBuffer(cmd, src, st, 1, &r);
        m_vkdev->endSingleTimeCommands(cmd);
    };
    bool ok = false;
    copy(m_pwOfBuffer[m_pressureSlot], slot * 4u, 4, 0);
    uint32_t k = 0; std::memcpy(&k, mp, 4);
    if (k > 0 && k <= DebrisShared::MAX_PRESSURE_WINDOWS) {
        copy(m_pwWinBuffer[m_pressureSlot], (k - 1) * sizeof(DebrisShared::PressureWindowGpu), sizeof(DebrisShared::PressureWindowGpu), 0);
        std::memcpy(&hdr, mp, sizeof(hdr));
        const VkDeviceSize n = static_cast<VkDeviceSize>(hdr.dims.x) * hdr.dims.y * hdr.dims.z;
        if (n > 0 && n * 4 <= maxData) {
            copy(m_pwDataBuffer[m_pressureSlot], static_cast<VkDeviceSize>(hdr.dims.w) * 4u, n * 4, 64);
            data.resize(static_cast<size_t>(n)); std::memcpy(data.data(), static_cast<const char*>(mp) + 64, static_cast<size_t>(n * 4));
            ok = true;
        }
    }
    vkUnmapMemory(m_device, sm); vkDestroyBuffer(m_device, st, nullptr); vkFreeMemory(m_device, sm, nullptr);
    return ok;
}

bool GpuParticlePhysics::createHostBuffer(VkDeviceSize size, VkBuffer& buf, VkDeviceMemory& mem, void*& mapped,
                                          const char* what) {
    VkBufferCreateInfo bi{};
    bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bi.size        = size;
    bi.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT;   // fill-cleared (6a)
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkMemoryRequirements req{};
    uint32_t memType = UINT32_MAX;
    if (vkCreateBuffer(m_device, &bi, nullptr, &buf) == VK_SUCCESS) {
        vkGetBufferMemoryRequirements(m_device, buf, &req);
        VkPhysicalDeviceMemoryProperties props;
        vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
        const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t j = 0; j < props.memoryTypeCount; ++j)
            if ((req.memoryTypeBits & (1u << j)) && (props.memoryTypes[j].propertyFlags & want) == want) { memType = j; break; }
    }
    VkMemoryAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    ai.allocationSize  = req.size;
    ai.memoryTypeIndex = memType;
    if (buf == VK_NULL_HANDLE || memType == UINT32_MAX ||
        vkAllocateMemory(m_device, &ai, nullptr, &mem) != VK_SUCCESS ||
        vkBindBufferMemory(m_device, buf, mem, 0) != VK_SUCCESS ||
        vkMapMemory(m_device, mem, 0, size, 0, &mapped) != VK_SUCCESS) {
        LOG_ERROR("GpuParticlePhysics", std::string("Failed to create/map ") + what + " buffer");
        return false;
    }
    std::memset(mapped, 0, static_cast<size_t>(size));
    return true;
}

bool GpuParticlePhysics::despawnSlot(uint32_t slot) {
    if (slot >= m_slots.size() || !m_slots[slot].active) return false;
    m_slots[slot].lifetimeRemaining = 0.0f;   // retired by the next update(), like any expiry
    return true;
}

std::string GpuParticlePhysics::materialNameOf(uint32_t materialIndex) {
    const auto* def = Core::MaterialRegistry::instance().getMaterial(
        static_cast<int>(materialIndex & DebrisShared::MATERIAL_MASK));
    return def ? def->name : std::string("Default");
}

void GpuParticlePhysics::despawnAll() {
    for (uint32_t i = 0; i < m_highWaterSlot; ++i) {
        if (m_slots[i].active) {
            m_slots[i].active = false;
            m_slots[i].lifetimeRemaining = 0.0f;
            releaseSlot(i);
            m_pendingDeactivations.push_back(i); // clear its GPU ACTIVE flag this frame
        }
    }
    m_activeCount = 0;
    m_highWaterSlot = 0;
    m_pendingSpawns.clear();
    // An empty pool has no contacts to warm-start: re-clear the hash + wake bits on the next
    // step. They were cleared ONCE per engine, so later bodies inherited stale keys/lambdas and
    // the table filled across a session — the same scenario gave a different result on every
    // run (DebrisInteractionPlan 1c, session-state dependence).
    m_hashInitialized = false;
    if (m_positionLogging) stopPositionLog();
}

// WaterCore 58.6: a scene's loose pieces leave with it and come back with it. Read at an idle device (a scene change, a debug
// query) - never per frame.
bool GpuParticlePhysics::snapshotBodies(std::vector<Core::DebrisBodyRecord>& out) {
    out.clear();
    if (!m_initialized || !m_vkdev || m_particleBuffer == VK_NULL_HANDLE) return false;
    const uint32_t n = std::min<uint32_t>(m_highWaterSlot, static_cast<uint32_t>(m_slots.size()));
    std::vector<GpuParticle> dev(n);
    if (n > 0) {
        vkDeviceWaitIdle(m_device);
        const VkDeviceSize bytes = static_cast<VkDeviceSize>(n) * sizeof(GpuParticle);
        VkBuffer st = VK_NULL_HANDLE; VkDeviceMemory sm = VK_NULL_HANDLE; void* mp = nullptr;
        if (!createHostBuffer(bytes, st, sm, mp, "body snapshot readback")) return false;
        VkCommandBuffer cmd = m_vkdev->beginSingleTimeCommands();
        const VkBufferCopy r{0, 0, bytes};
        vkCmdCopyBuffer(cmd, m_particleBuffer, st, 1, &r);
        m_vkdev->endSingleTimeCommands(cmd);
        std::memcpy(dev.data(), mp, static_cast<size_t>(bytes));
        vkUnmapMemory(m_device, sm); vkDestroyBuffer(m_device, st, nullptr); vkFreeMemory(m_device, sm, nullptr);
    }
    // a spawn queued since the last recorded frame is not on the device yet - its queued state is the body
    for (const auto& pc : m_pendingSpawns) if (pc.slotIndex < n) dev[pc.slotIndex] = pc.data;
    for (uint32_t i = 0; i < n; ++i) {
        if (!m_slots[i].active) continue;   // the CPU list is the truth (a retired slot can keep a stale ACTIVE flag)
        const GpuParticle& g = dev[i];
        Core::DebrisBodyRecord b;
        b.position = g.position; b.prevPosition = g.prevPosition; b.rotation = g.rotation; b.angularVel = g.angularVel;
        b.scale = g.scale; b.flags = g.flags | DebrisShared::PARTICLE_ACTIVE;
        b.material = materialNameOf(g.materialIndex & DebrisShared::MATERIAL_MASK);
        b.slice = (g.materialIndex >> DebrisShared::SLICE_SHIFT) & DebrisShared::SLICE_MASK;
        b.color = g.color; b.lifetime = m_slots[i].lifetimeRemaining; b.maxLifetime = g.maxLifetime;
        out.push_back(std::move(b));
    }
    return true;
}

uint32_t GpuParticlePhysics::restoreBodies(const std::vector<Core::DebrisBodyRecord>& bodies) {
    uint32_t queued = 0;
    for (const auto& b : bodies) {
        if (m_freeSlots.empty()) {
            LOG_WARN("GpuParticlePhysics", "restoreBodies: pool full, {} of {} bodies dropped", bodies.size() - queued, bodies.size());
            break;
        }
        std::pop_heap(m_freeSlots.begin(), m_freeSlots.end(), std::greater<uint32_t>());
        const uint32_t slot = m_freeSlots.back();
        m_freeSlots.pop_back();
        m_slots[slot].lifetimeRemaining = b.lifetime;
        m_slots[slot].active = true;
        ++m_slotSerial[slot];
        ++m_activeCount;
        if (slot + 1 > m_highWaterSlot) m_highWaterSlot = slot + 1;
        GpuParticle gp{};
        gp.position = b.position; gp.prevPosition = b.prevPosition; gp.rotation = b.rotation; gp.angularVel = b.angularVel;
        gp.scale = b.scale; gp.flags = b.flags | DebrisShared::PARTICLE_ACTIVE;
        gp.materialIndex = (materialNameToIndex(b.material) & DebrisShared::MATERIAL_MASK)
                         | ((b.slice & DebrisShared::SLICE_MASK) << DebrisShared::SLICE_SHIFT);
        gp.color = b.color; gp.lifetime = b.lifetime; gp.maxLifetime = b.maxLifetime;
        m_pendingSpawns.push_back({slot, gp});
        ++queued;
    }
    return queued;
}

// ============================================================
// Character collider
// ============================================================

void GpuParticlePhysics::setCharacterColliders(
    const std::vector<std::pair<glm::vec3, glm::vec3>>& boxes, const glm::vec3& velocity) {
    std::vector<MoverBox> movers;
    movers.reserve(boxes.size());
    for (const auto& [c, h] : boxes) movers.push_back({c, h, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), velocity});
    setMoverBoxes(std::move(movers));
}

void GpuParticlePhysics::setMoverBoxes(std::vector<MoverBox> movers) {
    m_movers = std::move(movers);
    writeColliderBuffer();
}

void GpuParticlePhysics::setBodyMoverBoxes(std::vector<MoverBox> movers) {
    m_bodyMovers = std::move(movers);
    writeColliderBuffer();
}

GpuParticlePhysics::ImpulseQueued GpuParticlePhysics::queueImpulse(const glm::vec3& c, float radius,
        const glm::vec3& axis, float cosHalf, float impulse, float upBias, float halfAngleDeg, bool wakeOnly) {
    ImpulseQueued q;
    // Clamps at entry (the reasons live with the constants in solver_shared.h).
    q.radius       = std::clamp(std::isfinite(radius) ? radius : 0.0f, 0.1f, DebrisShared::IMPULSE_MAX_RADIUS);
    q.impulse      = std::max(std::isfinite(impulse) ? impulse : 0.0f, 0.0f);
    q.upBias       = std::clamp(std::isfinite(upBias) ? upBias : 0.0f, 0.0f, 1.0f);
    q.halfAngleDeg = halfAngleDeg;
    if (wakeOnly) q.impulse = 0.0f;   // strength 0 is legal only as an explicit wake (wakeSphere)
    if (!std::isfinite(c.x) || !std::isfinite(c.y) || !std::isfinite(c.z) || (q.impulse <= 0.0f && !wakeOnly)) return q;
    if (m_activeCount == 0) return q;   // no debris to push: nothing is queued (would be stale later)
    if (m_impulseStage.size() >= DebrisShared::MAX_IMPULSES) { ++m_impulseOverflow; return q; }
    DebrisShared::ImpulseGpu g{};
    g.centerRadius = { c.x, c.y, c.z, q.radius };
    g.dirCos       = { axis.x, axis.y, axis.z, cosHalf };
    g.params       = { q.impulse, q.upBias, 0.0f, 0.0f };
    m_impulseStage.push_back(g);
    q.queued = true;
    return q;
}

GpuParticlePhysics::ImpulseQueued GpuParticlePhysics::applyRadialImpulse(const glm::vec3& center, float radius,
                                                                         float impulse, float upBias) {
    return queueImpulse(center, radius, glm::vec3(0.0f), DebrisShared::IMPULSE_RADIAL, impulse, upBias, 0.0f);
}

GpuParticlePhysics::ImpulseQueued GpuParticlePhysics::wakeSphere(const glm::vec3& center, float radius) {
    return queueImpulse(center, radius / DebrisShared::IMPULSE_WAKE_SCALE, glm::vec3(0.0f), DebrisShared::IMPULSE_RADIAL, 0.0f, 0.0f, 0.0f, true);
}

GpuParticlePhysics::ImpulseQueued GpuParticlePhysics::applyConeImpulse(const glm::vec3& origin, const glm::vec3& dir,
        float halfAngleDeg, float range, float impulse, float upBias) {
    const float len = glm::length(dir);
    const glm::vec3 axis = (std::isfinite(len) && len > 1e-6f) ? dir / len : glm::vec3(0.0f, 0.0f, -1.0f);
    const float half = std::clamp(std::isfinite(halfAngleDeg) ? halfAngleDeg : 0.0f, 0.0f, 90.0f);
    return queueImpulse(origin, range, axis, std::cos(glm::radians(half)), impulse, upBias, half);
}

void GpuParticlePhysics::setObjectMoverBoxes(std::vector<MoverBox> movers) {
    m_objectMovers = std::move(movers);
    writeColliderBuffer();
}

void GpuParticlePhysics::setCharacterAABB(const glm::vec3& center, const glm::vec3& halfExtents, const glm::vec3& velocity) {
    setCharacterColliders({ { center, halfExtents } }, velocity);
}

void GpuParticlePhysics::clearCharacterAABB() {
    m_movers.clear();
    writeColliderBuffer();
}

void GpuParticlePhysics::setKinematicBox(const std::string& id, const KinematicBox& box) {
    KinematicBox b = box;
    b.half = glm::max(b.half, glm::vec3(0.01f));          // a degenerate box collides with nothing
    b.ttl  = std::clamp(b.ttl, 0.0f, 10.0f);              // a forgotten box must not live forever
    m_kinematicBoxes[id] = b;
    m_kinematicBoxesFrameStart[id] = b;   // visible from the next GPU tick on
    writeColliderBuffer();
}

bool GpuParticlePhysics::removeKinematicBox(const std::string& id) {
    const bool had = m_kinematicBoxes.erase(id) > 0;
    m_kinematicBoxesFrameStart.erase(id);
    writeColliderBuffer();
    return had;
}

void GpuParticlePhysics::writeColliderBuffer() {
    // Every mover - scripted boxes, character limbs (3a), doors/parts/held items (3b) and CPU
    // rigid-body boxes (3c), each an oriented box with its own velocity - is a kinematic AVBD body
    // (Phase 2). Staged here, in that priority order, copied into the frame slot's buffer in
    // recordComputeCommands after that slot's fence.
    m_kinematicStage.clear();
    m_kinematicOwnerStage.clear();
    m_kinematicOverflow = 0;
    auto put = [&](const glm::vec3& c, const glm::vec3& h, const glm::quat& r, const glm::vec3& v, uint32_t owner = 0u) {
        if (m_kinematicStage.size() >= DebrisShared::MAX_KINEMATIC) { ++m_kinematicOverflow; return; }
        m_kinematicOwnerStage.push_back(owner);
        DebrisShared::KinematicBoxGpu kb{};
        kb.center   = { c.x, c.y, c.z, 0.0f };
        kb.halfExt  = { h.x, h.y, h.z, 0.0f };
        kb.rotation = { r.x, r.y, r.z, r.w };   // GLSL quat convention: xyzw
        kb.velocity = { v.x, v.y, v.z, 0.0f };
        m_kinematicStage.push_back(kb);
    };
    // Scripted boxes first: they are test instruments and must never be the overflow.
    for (const auto& [id, b] : m_kinematicBoxesFrameStart)
        put(b.center, b.half, glm::quat(1.0f, 0.0f, 0.0f, 0.0f), b.velocity);
    for (const auto& m : m_movers) put(m.center, m.halfExtents, m.rotation, m.velocity, m.owner);
    for (const auto& m : m_objectMovers) put(m.center, m.halfExtents, m.rotation, m.velocity);
    for (const auto& m : m_bodyMovers) put(m.center, m.halfExtents, m.rotation, m.velocity);
    m_kinematicCount = static_cast<uint32_t>(m_kinematicStage.size());
}

// ============================================================
// Cleanup
// ============================================================

// ============================================================
// Position logging
// ============================================================

bool GpuParticlePhysics::startPositionLog(const std::string& filePath, uint32_t maxBodies) {
    if (m_positionLogging) stopPositionLog();
    m_posLogMax = maxBodies;
    m_posLogFile.open(filePath, std::ios::out | std::ios::trunc);
    if (!m_posLogFile.is_open()) {
        LOG_ERROR("GpuParticlePhysics", "Failed to open position log: {}", filePath);
        return false;
    }
    // Write CSV header comment
    m_posLogFile << "# Phyxel GPU Particle Position Log\n"
                 << "# F,frame,dt,ticks,alpha,activeCount,char_cx,char_cy,char_cz,char_vx,char_vy,char_vz,char_active,snap_ticks\n"
                 << "# P,frame,slot,pos_x,pos_y,pos_z,prev_x,prev_y,prev_z,flags,material\n";
    m_posLogFile.flush();
    m_posLogFrameCounter = 0;
    m_readbackPending = false;
    m_positionLogging = true;
    LOG_INFO("GpuParticlePhysics", "Position logging started: {}", filePath);
    return true;
}

void GpuParticlePhysics::stopPositionLog() {
    if (!m_positionLogging) return;
    m_positionLogging = false;
    m_readbackPending = false;
    if (m_posLogFile.is_open()) {
        m_posLogFile.close();
    }
    LOG_INFO("GpuParticlePhysics", "Position logging stopped ({} frames captured)", m_posLogFrameCounter);
}

// ============================================================
// Settle probe (docs/DebrisSettlingPlan.md §3)
// ============================================================

bool GpuParticlePhysics::createProbeBuffers() {
    if (m_probe[0].buffer != VK_NULL_HANDLE) return true;
    const VkDeviceSize size = PROBE_TICK_STRIDE * PROBE_MAX_TICKS;
    VkPhysicalDeviceMemoryProperties props;
    vkGetPhysicalDeviceMemoryProperties(m_physDevice, &props);
    for (ProbeSlot& s : m_probe) {
        VkBufferCreateInfo bi{};
        bi.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bi.size        = size;
        bi.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(m_device, &bi, nullptr, &s.buffer) != VK_SUCCESS) return false;
        VkMemoryRequirements req;
        vkGetBufferMemoryRequirements(m_device, s.buffer, &req);
        const VkMemoryPropertyFlags want =
            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        uint32_t memType = UINT32_MAX;
        for (uint32_t j = 0; j < props.memoryTypeCount; ++j) {
            if ((req.memoryTypeBits & (1u << j)) &&
                (props.memoryTypes[j].propertyFlags & want) == want) { memType = j; break; }
        }
        if (memType == UINT32_MAX) return false;
        VkMemoryAllocateInfo ai{};
        ai.sType           = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
        ai.allocationSize  = req.size;
        ai.memoryTypeIndex = memType;
        if (vkAllocateMemory(m_device, &ai, nullptr, &s.memory) != VK_SUCCESS ||
            vkBindBufferMemory(m_device, s.buffer, s.memory, 0) != VK_SUCCESS ||
            vkMapMemory(m_device, s.memory, 0, size, 0, &s.mapped) != VK_SUCCESS) return false;
        s.ticks = 0;
    }
    LOG_INFO_FMT("GpuParticlePhysics", "Settle probe ring: " << PROBE_FRAMES << " x "
        << (size / 1024) << " KB host-visible");
    return true;
}

void GpuParticlePhysics::startSettleProbe(const Core::DebrisSettleAnalyzer::Config& cfg) {
    if (!m_initialized || !createProbeBuffers()) {
        LOG_ERROR("GpuParticlePhysics", "Settle probe: readback ring unavailable");
        return;
    }
    Core::DebrisSettleAnalyzer::Config c = cfg;
    c.dt = FIXED_DT;
    c.gravity = -GRAVITY;
    m_settle.setConfig(c);
    m_settle.reset();
    ++m_probeGeneration;     // ticks already in flight belong to the previous run
    m_probeActive = true;
    LOG_INFO("GpuParticlePhysics", "Settle probe started");
}

void GpuParticlePhysics::stopSettleProbe() {
    if (!m_probeActive) return;
    m_probeActive = false;
    LOG_INFO("GpuParticlePhysics", "Settle probe stopped ({} ticks analysed)", m_settle.tickCount());
}

void GpuParticlePhysics::recordProbeCopy(VkCommandBuffer cmd, uint32_t count, uint32_t tick) {
    ProbeSlot& s = m_probe[m_probeFrame];
    if (!s.buffer || tick >= PROBE_MAX_TICKS || count == 0) return;
    if (s.ticks == 0) s.generation = m_probeGeneration;

    // Compute writes (sync_out / warmstart save / colouring / CSR count) → transfer reads.
    VkMemoryBarrier toTransfer{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    toTransfer.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 1, &toTransfer, 0, nullptr, 0, nullptr);

    const VkDeviceSize base = PROBE_TICK_STRIDE * tick;
    VkBufferCopy cp{};
    cp.srcOffset = 0;
    cp.dstOffset = base + PROBE_PARTICLES_OFF;
    cp.size      = static_cast<VkDeviceSize>(count) * sizeof(GpuParticle);
    vkCmdCopyBuffer(cmd, m_particleBuffer, s.buffer, 1, &cp);
    cp.dstOffset = base + PROBE_HDR_OFF;
    cp.size      = PROBE_HDR_UINTS * sizeof(uint32_t);
    vkCmdCopyBuffer(cmd, m_solverStateBuffer, s.buffer, 1, &cp);
    cp.dstOffset = base + PROBE_COLOR_OFF;
    cp.size      = static_cast<VkDeviceSize>(count) * sizeof(uint32_t);
    vkCmdCopyBuffer(cmd, m_bodyColorBuffer, s.buffer, 1, &cp);
    cp.dstOffset = base + PROBE_CCOUNT_OFF;
    vkCmdCopyBuffer(cmd, m_bodyConstraintCountBuffer, s.buffer, 1, &cp);

    // The next tick's header fill (transfer) and compute passes overwrite what we just read;
    // the host reads the slot after the frame fence.
    VkMemoryBarrier after{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    after.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    after.dstAccessMask = VK_ACCESS_HOST_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT |
                         VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
                         0, 1, &after, 0, nullptr, 0, nullptr);

    s.count[tick] = count;
    s.ticks = tick + 1;
}

void GpuParticlePhysics::consumeProbeSlot(uint32_t slot) {
    ProbeSlot& s = m_probe[slot];
    const uint32_t ticks = s.ticks;
    s.ticks = 0;
    if (!m_probeActive || !s.mapped || ticks == 0 || s.generation != m_probeGeneration) return;

    std::vector<Core::SettleBodySample> samples;
    for (uint32_t t = 0; t < ticks; ++t) {
        const auto* bytes = static_cast<const uint8_t*>(s.mapped) + PROBE_TICK_STRIDE * t;
        const auto* parts = reinterpret_cast<const GpuParticle*>(bytes + PROBE_PARTICLES_OFF);
        const auto* hdr   = reinterpret_cast<const uint32_t*>(bytes + PROBE_HDR_OFF);
        const auto* color = reinterpret_cast<const uint32_t*>(bytes + PROBE_COLOR_OFF);
        const auto* ccnt  = reinterpret_cast<const uint32_t*>(bytes + PROBE_CCOUNT_OFF);
        const uint32_t n  = s.count[t];

        samples.assign(n, Core::SettleBodySample{});
        for (uint32_t i = 0; i < n; ++i) {
            const GpuParticle& p = parts[i];
            Core::SettleBodySample& b  = samples[i];
            b.position        = p.position;
            b.prevPosition    = p.prevPosition;
            b.angularVel      = p.angularVel;
            b.rotation        = p.rotation;
            b.flags           = p.flags;
            const uint32_t mi = p.materialIndex & DebrisShared::MATERIAL_MASK;
            b.mass            = mi < m_materialMassCpu.size() ? m_materialMassCpu[mi] : 1.0f;
            b.radius          = 0.5f * std::max(p.scale.x, std::max(p.scale.y, p.scale.z));
            b.color           = color[i];
            b.constraintCount = ccnt[i];
        }
        Core::SettleSolverCounters c;
        c.constraintsEmitted  = hdr[DebrisShared::SS_CONSTRAINT_COUNT];
        c.constraintCap       = MAX_CONSTRAINTS;
        c.warmstartHits       = hdr[DebrisShared::SS_WARMSTART_HITS];
        c.hardContactFires    = hdr[DebrisShared::SS_HARDCONTACT_FIRES];
        c.hardContactMaxDepth = static_cast<float>(hdr[DebrisShared::SS_HARDCONTACT_DEPTH_UM]) * 1.0e-6f;
        c.wakeRequests        = hdr[DebrisShared::SS_WAKE_REQUESTS];
        c.frozenUnknown       = hdr[DebrisShared::SS_FROZEN_UNKNOWN];
        c.kinematicContacts   = hdr[DebrisShared::SS_KINEMATIC_CONTACTS];
        c.impulsesApplied     = hdr[DebrisShared::SS_IMPULSES_APPLIED];
        c.kinematicMaxDepth   = static_cast<float>(hdr[DebrisShared::SS_KINEMATIC_DEPTH_UM]) * 1.0e-6f;
        c.maxColors           = MAX_COLORS;
        c.uncoloredSolved     = true;   // recordComputeCommandsNew's final UNCOLORED sweep
        m_settle.addTick(samples, c);
    }
}

// ============================================================
// Cleanup
// ============================================================

void GpuParticlePhysics::cleanup() {
    stopPositionLog();
    if (m_device == VK_NULL_HANDLE) return;

    m_probeActive = false;
    for (ProbeSlot& s : m_probe) {
        if (s.mapped) { vkUnmapMemory(m_device, s.memory); s.mapped = nullptr; }
        if (s.buffer) { vkDestroyBuffer(m_device, s.buffer, nullptr); s.buffer = VK_NULL_HANDLE; }
        if (s.memory) { vkFreeMemory(m_device, s.memory, nullptr); s.memory = VK_NULL_HANDLE; }
    }

    m_gridClearPass.cleanup();
    m_gridBuildPass.cleanup();
    m_sortScatterPass.cleanup();
    m_scanBlockPass.cleanup();
    m_scanBlockSumsPass.cleanup();
    m_scanAddPass.cleanup();
    m_expandPass.cleanup();

    m_solverSyncInPass.cleanup();
    m_solverIntegratePass.cleanup();
    m_solverKinematicSyncPass.cleanup();
    m_solverNarrowphasePass.cleanup();
    m_solverVoxelPass.cleanup();
    m_solverDualPass.cleanup();
    m_solverPrimalPass.cleanup();
    m_solverSyncOutPass.cleanup();
    m_solverWarmstartSavePass.cleanup();
    m_solverHardContactPass.cleanup();
    m_csrClearPass.cleanup();
    m_csrCountPass.cleanup();
    m_prefixSumPass.cleanup();
    m_csrScatterPass.cleanup();
    m_bodyColorPass.cleanup();

    auto destroyBuf = [&](VkBuffer& buf, VkDeviceMemory& mem) {
        if (buf  != VK_NULL_HANDLE) { vkDestroyBuffer(m_device, buf, nullptr);  buf = VK_NULL_HANDLE; }
        if (mem  != VK_NULL_HANDLE) { vkFreeMemory(m_device, mem, nullptr);     mem = VK_NULL_HANDLE; }
    };

    // Unmap before freeing
    if (m_stagingMapped)       { vkUnmapMemory(m_device, m_stagingMem);       m_stagingMapped      = nullptr; }
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        if (m_kinematicBoxMapped[slot]) { vkUnmapMemory(m_device, m_kinematicBoxMem[slot]); m_kinematicBoxMapped[slot] = nullptr; }
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        if (m_impulseMapped[slot]) { vkUnmapMemory(m_device, m_impulseMem[slot]); m_impulseMapped[slot] = nullptr; }
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        if (m_eventMapped[slot]) { vkUnmapMemory(m_device, m_eventMem[slot]); m_eventMapped[slot] = nullptr; }
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot)
        if (m_pushMapped[slot]) { vkUnmapMemory(m_device, m_pushMem[slot]); m_pushMapped[slot] = nullptr; }
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        if (m_waterDirMapped[slot])  { vkUnmapMemory(m_device, m_waterDirMem[slot]);  m_waterDirMapped[slot]  = nullptr; }
        if (m_waterTileMapped[slot]) { vkUnmapMemory(m_device, m_waterTileMem[slot]); m_waterTileMapped[slot] = nullptr; }
    }
    if (m_materialPhysMapped)  { vkUnmapMemory(m_device, m_materialPhysMem);  m_materialPhysMapped = nullptr; }
    if (m_readbackMapped)      { vkUnmapMemory(m_device, m_readbackMem);      m_readbackMapped     = nullptr; }

    destroyBuf(m_particleBuffer,      m_particleMem);
    destroyBuf(m_faceBuffer,          m_faceMem);
    destroyBuf(m_stagingBuffer,       m_stagingMem);
    destroyBuf(m_indirectDrawBuffer,  m_indirectDrawMem);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) destroyBuf(m_kinematicBoxBuffer[slot], m_kinematicBoxMem[slot]);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) destroyBuf(m_impulseBuffer[slot], m_impulseMem[slot]);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) destroyBuf(m_eventBuffer[slot], m_eventMem[slot]);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {   // WaterCore 20
        if (m_wetMapped[slot]) { vkUnmapMemory(m_device, m_wetMem[slot]); m_wetMapped[slot] = nullptr; }
        destroyBuf(m_wetBuffer[slot], m_wetMem[slot]);
    }
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {   // WaterCore E2
        if (m_exchangeMapped[slot]) { vkUnmapMemory(m_device, m_exchangeMem[slot]); m_exchangeMapped[slot] = nullptr; }
        destroyBuf(m_exchangeBuffer[slot], m_exchangeMem[slot]);
    }
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) destroyBuf(m_pushBuffer[slot], m_pushMem[slot]);
    for (uint32_t slot = 0; slot < OCC_FRAME_SLOTS; ++slot) {
        destroyBuf(m_waterDirBuffer[slot],  m_waterDirMem[slot]);
        destroyBuf(m_waterTileBuffer[slot], m_waterTileMem[slot]);
    }
    destroyBuf(m_materialPhysBuffer,  m_materialPhysMem);
    destroyBuf(m_gridCellCountBuffer,  m_gridCellCountMem);
    destroyBuf(m_gridCellOffsetBuffer, m_gridCellOffsetMem);
    destroyBuf(m_scanBlockSumsBuffer,  m_scanBlockSumsMem);
    destroyBuf(m_sortedParticleBuffer, m_sortedParticleMem);
    destroyBuf(m_sortedIndexBuffer,    m_sortedIndexMem);
    destroyBuf(m_matTexBuffer,        m_matTexMem);
    destroyBuf(m_readbackBuffer,      m_readbackMem);
    destroyBuf(m_solverBodyBuffer,          m_solverBodyMem);
    for (uint32_t slot = 0; slot < PRESSURE_FRAME_SLOTS; ++slot) {
        destroyBuf(m_pwWinBuffer[slot],  m_pwWinMem[slot]);    // WaterCore 31
        destroyBuf(m_pwDataBuffer[slot], m_pwDataMem[slot]);
        destroyBuf(m_pwOfBuffer[slot],   m_pwOfMem[slot]);
    }
    destroyBuf(m_constraintBuffer,          m_constraintMem);
    destroyBuf(m_solverStateBuffer,         m_solverStateMem);
    destroyBuf(m_warmstartBuffer,           m_warmstartMem);
    destroyBuf(m_bodyColorBuffer,           m_bodyColorMem);
    destroyBuf(m_bodyConstraintCountBuffer, m_bodyConstraintCountMem);
    destroyBuf(m_bodyConstraintOffsetBuffer,m_bodyConstraintOffsetMem);
    destroyBuf(m_bodyConstraintCursorBuffer,m_bodyConstraintCursorMem);
    destroyBuf(m_bodyConstraintListBuffer,  m_bodyConstraintListMem);

    m_device     = VK_NULL_HANDLE;
    m_physDevice = VK_NULL_HANDLE;
    m_initialized = false;
}

// ============================================================
// Barrier helper
// ============================================================

void GpuParticlePhysics::insertBarrier(VkCommandBuffer cmd,
                                        VkPipelineStageFlags src, VkPipelineStageFlags dst,
                                        VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                                        VkBuffer buffer, VkDeviceSize size) {
    VkBufferMemoryBarrier b{};
    b.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
    b.srcAccessMask       = srcAccess;
    b.dstAccessMask       = dstAccess;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.buffer              = buffer;
    b.offset              = 0;
    b.size                = size;
    vkCmdPipelineBarrier(cmd, src, dst, 0, 0, nullptr, 1, &b, 0, nullptr);
}

} // namespace Phyxel
