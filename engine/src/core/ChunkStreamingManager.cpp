#include "core/ChunkStreamingManager.h"
#include "core/WorldStorage.h"
#include "core/voxfound/StorageLab.h"   // merge: convertPxb2 reads a stored chunk's water spans
#include "utils/Logger.h"

namespace Phyxel {

ChunkStreamingManager::ChunkStreamingManager() = default;

ChunkStreamingManager::~ChunkStreamingManager() {
    if (worldStorage) {
        worldStorage->close();
        delete worldStorage;
        worldStorage = nullptr;
    }
}

bool ChunkStreamingManager::initializeWorldStorage(const std::string& worldPath) {
    // Close any existing storage before opening a new one
    if (worldStorage) {
        worldStorage->close();
        delete worldStorage;
        worldStorage = nullptr;
    }
    worldStorage = new WorldStorage(worldPath);
    if (!worldStorage->initialize()) {
        LOG_ERROR_FMT("ChunkStreaming", "Failed to initialize world storage at: " << worldPath);
        delete worldStorage;
        worldStorage = nullptr;
        return false;
    }
    LOG_INFO_FMT("ChunkStreaming", "World storage initialized: " << worldPath);
    return true;
}

void ChunkStreamingManager::disconnectWorldStorage() {
    if (worldStorage) {
        worldStorage->close();
        delete worldStorage;
        worldStorage = nullptr;
        LOG_INFO("ChunkStreaming", "World storage disconnected");
    }
}

// WaterCore 51.4f (main): the far skin's reads of the stored (edited) chunks - serialized with the streaming loads and saves.
// Ported onto the switched world in the merge (docs/archive/VoxFoundMerge.md): main decoded the blob into a temporary Chunk, which D4
// deleted; the spans are read straight from the stored PXB2 blob (convertPxb2's water section).
std::vector<glm::ivec3> ChunkStreamingManager::storedChunksInRegion(const glm::ivec3& minChunk, const glm::ivec3& maxChunk) {
    if (!worldStorage) return {};
    std::lock_guard<std::mutex> lock(m_storageMutex);
    return worldStorage->getChunksInRegion(minChunk, maxChunk);
}

bool ChunkStreamingManager::storedChunkWaterSpans(const glm::ivec3& chunkCoord, std::vector<glm::vec4>& out) {
    out.clear();
    if (!worldStorage) return false;
    std::vector<uint8_t> blob;
    {
        std::lock_guard<std::mutex> lock(m_storageMutex);
        if (!worldStorage->readChunkBlob(chunkCoord, blob) || blob.empty()) return false;
    }
    ::Phyxel::Core::VoxFound::BlockStore store;
    std::vector<std::string> names;
    std::vector<glm::vec4> local;   // (localX, localZ, bottom, top)
    if (!::Phyxel::Core::VoxFound::convertPxb2(blob.data(), blob.size(), store, names, nullptr, nullptr, &local)) return false;
    const float base = static_cast<float>(chunkCoord.y * 32);
    for (const glm::vec4& w : local)
        out.push_back(glm::vec4(static_cast<float>(chunkCoord.x * 32) + w.x, static_cast<float>(chunkCoord.z * 32) + w.y,
                                base + w.z, base + w.w));
    return true;
}

} // namespace Phyxel
