#include "core/ChunkManager.h"
#include "core/voxfound/WorldReads.h"
#include "core/voxfound/Collides.h"
#include "core/WorldGenerator.h"
#include "core/WorldStorage.h"
#include "core/GpuParticlePhysics.h"
#include "physics/PhysicsWorld.h"
#include "utils/Logger.h"
#include "utils/CoordinateUtils.h"
#include <climits>

namespace Phyxel {

ChunkManager::~ChunkManager() {
    cleanup();
}

void ChunkManager::initialize(VkDevice dev, VkPhysicalDevice physDev) {
    device = dev;
    physicalDevice = physDev;
}

void ChunkManager::setPhysicsWorld(Physics::PhysicsWorld* physics) {
    physicsWorld = physics;
}

bool ChunkManager::initializeWorldStorage(const std::string& worldPath) {
    return m_streamingManager.initializeWorldStorage(worldPath);
}

void ChunkManager::disconnectWorldStorage() {
    m_streamingManager.disconnectWorldStorage();
}

// O38 (g) (docs/evidence/worldforge_v2/m3c_chains/pm_chain480.txt): a WORLDFORGE world is free-roam. Its settlements
// stand anywhere in the plan's box and their residents live "wherever their settlement's chunks exist"
// (ResidentSpawner); with the boot region as the wall, the live creek city's 20 residents were each pulled to the
// region's corner 1100 u from home. On a streaming world whose recipe has worldforge enabled the REGION is not a
// wall; an authored playBounds still is. Every other world is as before.
static bool worldForgeFreeRoam(bool streaming, const WorldGenerator* gen) {
    return streaming && gen && gen->worldForgeParams().enabled;
}

Core::PlayBounds ChunkManager::effectivePlayBounds() const {
    if (m_authoredPlayBounds.valid) return m_authoredPlayBounds;
    if (m_voxFoundBoundsSet) return m_voxFoundPlayBounds;   // F8.3b: the switched world's (invalid = unbounded)
    // merge (O38 g): the free-roam rule applies to the world.from/to REGION only; the switched world's own box, above,
    // is where ground exists and stays a wall.
    if (m_regionPlayBounds.valid && !worldForgeFreeRoam(m_streamingGenerationEnabled, m_worldGenerator.get())) return m_regionPlayBounds;
    return Core::PlayBounds{};   // (the derived chunk extent went with today's chunks, D4)
}

const char* ChunkManager::playBoundsSource() const {
    if (m_authoredPlayBounds.valid) return "authored";
    if (m_voxFoundBoundsSet) return m_voxFoundPlayBounds.valid ? "switched world (region box)" : "switched world (streaming)";
    if (m_regionPlayBounds.valid && worldForgeFreeRoam(m_streamingGenerationEnabled, m_worldGenerator.get())) return "none (a worldforge world: its region is not a wall)";
    if (m_regionPlayBounds.valid) return "region (world.from/to)";
    if (m_streamingGenerationEnabled) return "none (streaming world)";
    return "none (no chunks)";
}

void ChunkManager::configureStreamingGeneration(bool enabled, WorldGenerator::GenerationType type, uint32_t seed) {
    m_streamingGenerationEnabled = enabled;
    ++m_streamingGenEpoch;   // 58 item 3: far terrain re-checks its snapshot
    if (enabled) {
        m_worldGenerator = std::make_unique<WorldGenerator>(type, seed);
    }
    LOG_INFO_FMT("Chunk", "Streaming generation " << (enabled ? "ENABLED" : "disabled")
                 << " (type=" << static_cast<int>(type) << ", seed=" << seed << ")");
}

void ChunkManager::setGpuParticlePhysics(GpuParticlePhysics* gpp) {
    // GPU debris is lit per particle at spawn through this sampler (sky / block RGB, each 0..15). It used to read
    // today's chunks' baked light and answered OPEN SKY (15, 0, 0, 0) wherever no chunk was loaded -- which, on the
    // switched world (no chunks), was every sample. D4 keeps that exact answer without the chunk read.
    if (gpp) {
        gpp->setLightSampler([](const glm::vec3&) -> glm::vec4 { return glm::vec4(15.0f, 0.0f, 0.0f, 0.0f); });
    }
}

bool ChunkManager::hasVoxelAt(const glm::ivec3& worldPos) const {
    if (m_voxFoundReads) return m_voxFoundReads->hasVoxelAt(worldPos);   // F7.1
    return false;
}

float ChunkManager::subVoxelFloor(const glm::ivec3& worldPos) const {
    if (m_voxFoundReads) return m_voxFoundReads->subVoxelFloor(worldPos);   // F7.1
    return 0.0f;
}

VoxelLocation::Type ChunkManager::getVoxelTypeAt(const glm::ivec3& worldPos) const {
    if (m_voxFoundReads) return m_voxFoundReads->typeAt(worldPos);   // F7.1
    return VoxelLocation::EMPTY;
}

VoxelLocation::Type ChunkManager::collidesTypeAt(const glm::ivec3& worldPos) const {
    if (m_voxFoundReads) return m_voxFoundReads->collidesTypeAt(worldPos);   // docs/TreeSystemPlan.md §3.10
    return VoxelLocation::EMPTY;
}

bool ChunkManager::collidesMicro(const glm::ivec3& micro) const {
    if (m_voxFoundReads) return m_voxFoundReads->collidesMicro(micro);   // docs/TreeSystemPlan.md §3.10
    return false;
}

bool ChunkManager::occupiedMicro(const glm::ivec3& micro) const {
    if (m_voxFoundReads) return m_voxFoundReads->occupiedMicro(micro);   // F7.1
    return false;
}

std::string ChunkManager::voxFoundCubeMaterial(const glm::ivec3& cube, bool ignoreTree) const {
    if (!m_voxFoundMaterialAt) return std::string();
    if (m_voxFoundReads && !m_voxFoundReads->hasVoxelAt(cube)) return std::string();   // O(1): an empty block
    const glm::ivec3 base = cube * 8;
    for (int ly = 7; ly >= 0; --ly) {
        std::map<std::string, int> count;   // ordered: a tie goes to the name that sorts first
        for (int lx = 0; lx < 8; ++lx)
            for (int lz = 0; lz < 8; ++lz) {
                std::string m = m_voxFoundMaterialAt(base + glm::ivec3(lx, ly, lz));
                if (m.empty()) continue;
                if (ignoreTree && Core::VoxFound::isTreeMatter(m)) continue;   // merge with main: §3.10, by category
                ++count[std::move(m)];
            }
        if (count.empty()) continue;
        const std::string* best = nullptr;
        int bestN = 0;
        for (const auto& [name, n] : count)
            if (n > bestN) { bestN = n; best = &name; }
        return *best;
    }
    return std::string();
}

void ChunkManager::updateOccupancyVoxel(int worldX, int worldY, int worldZ, bool solid) {
    if (m_voxelOccupancyCallback) m_voxelOccupancyCallback(worldX, worldY, worldZ, solid);
    if (m_voxelEditCallback) m_voxelEditCallback(worldX, worldY, worldZ, solid);   // damage/blast breaks are edits
}

void ChunkManager::cleanup() {
    // The chunk store went with D4; the world's per-world registries go with it (a scene switch calls this).
    m_flamingPoints.clear();
}

} // namespace Phyxel
