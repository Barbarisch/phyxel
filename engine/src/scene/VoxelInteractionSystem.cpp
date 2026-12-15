#include "scene/VoxelInteractionSystem.h"
#include "core/voxfound/WorldReads.h"   // rehearsal merge: residency on the switched world
#include "core/ChunkManager.h"
#include "core/AssetManager.h"
#include "core/PlacedObjectManager.h"
#include "core/DynamicFurnitureManager.h"
#include "physics/PhysicsWorld.h"
#include "ui/WindowManager.h"
#include "utils/CoordinateUtils.h"
#include "physics/Material.h"
#include "utils/Logger.h"
#include <glm/gtc/matrix_transform.hpp>
#include <chrono>
#include <iomanip>
#include <limits>

namespace Phyxel {

VoxelInteractionSystem::VoxelInteractionSystem(ChunkManager* chunkManager,
                                             Physics::PhysicsWorld* physicsWorld,
                                             UI::WindowManager* windowManager,
                                             Core::AudioSystem* audioSystem)
    : m_chunkManager(chunkManager)
    , m_physicsWorld(physicsWorld)
    , m_windowManager(windowManager)
    , m_audioSystem(audioSystem)
    , m_hasHoveredCube(false)
    , m_lastHoveredCube(-1)
    , m_hoverDetectionTimeMs(0.0)
    , m_avgHoverDetectionTimeMs(0.0)
    , m_hoverDetectionSamples(0)
{
    // Configure VoxelManipulationSystem callbacks
    m_manipulator.setCallbacks(
        [this]() -> ChunkManager* { return m_chunkManager; },
        [this]() -> Physics::PhysicsWorld* { return m_physicsWorld; }
    );
    
    LOG_INFO("VoxelInteractionSystem", "VoxelInteractionSystem initialized");
}

// Main hover detection function
void VoxelInteractionSystem::updateMouseHover(const glm::vec3& cameraPos, const glm::vec3& cameraFront,
                                             const glm::vec3& cameraUp, double mouseX, double mouseY,
                                             bool isMouseCaptured) {
    // Skip hover detection if right mouse button is pressed (camera mode)
    if (isMouseCaptured) {
        if (m_worldEditor) {
            m_editHover = WorldEditHit{};
            m_raycaster.clearDebugTarget();
            m_currentHoveredLocation = CubeLocation{};
            m_hasHoveredCube = false;
            m_lastHoveredCube = -1;
        }
        return;
    }
    
    // Cache camera state for interaction tools
    m_lastCameraPos = cameraPos;
    m_lastCameraFront = cameraFront;
    m_lastCameraUp = cameraUp;
    
    // Performance timing
    auto startTime = std::chrono::high_resolution_clock::now();
    
    // Create ray from mouse position (delegated to VoxelRaycaster)
    glm::vec3 rayDirection = m_raycaster.screenToWorldRay(
        mouseX, mouseY, cameraPos, cameraFront, cameraUp,
        [this]() -> UI::WindowManager* { return m_windowManager; }
    );
    m_lastMouseRay = rayDirection;   // click actions ray-test with THIS, not cameraFront
    if (m_worldEditor) {   // F7.4: the new store's pick (the camera's forward ray without a window)
        updateHoverFromRay(cameraPos, glm::length(rayDirection) > 0.0f ? rayDirection : cameraFront);
        return;
    }
    
    // Without the world editor there is nothing to hover: today's chunk pick went with the Chunk store (D4).
    m_raycaster.clearDebugTarget();
    clearHoveredCubeInChunksOptimized();
    m_lastHoveredCube = -1;
    m_hoverDetectionTimeMs = std::chrono::duration<double, std::milli>(
        std::chrono::high_resolution_clock::now() - startTime).count();
}

InteractionContext VoxelInteractionSystem::createContext() const {
    InteractionContext context;
    context.hoveredLocation = m_currentHoveredLocation;
    context.hasHovered = m_hasHoveredCube;
    context.cameraPosition = m_lastCameraPos;
    context.cameraFront = m_lastCameraFront;
    context.cameraUp = m_lastCameraUp;
    
    LOG_INFO_FMT("VoxelInteraction", "[CREATE CONTEXT] m_currentHoveredLocation: worldPos=(" << m_currentHoveredLocation.worldPos.x << "," << m_currentHoveredLocation.worldPos.y << "," << m_currentHoveredLocation.worldPos.z << ") hitFace=" << m_currentHoveredLocation.hitFace << " hitPoint=(" << m_currentHoveredLocation.hitPoint.x << "," << m_currentHoveredLocation.hitPoint.y << "," << m_currentHoveredLocation.hitPoint.z << ")");
    
    return context;
}

void VoxelInteractionSystem::updateHoverFromRay(const glm::vec3& origin, const glm::vec3& dir) {
    if (!m_worldEditor) return;
    // The deleted 1 m picker reached 400 m. F7.4 accidentally shortened the replacement to
    // 64 m, so an editor camera pulled back over a town simply stopped hovering anything.
    constexpr float kEditorHoverReachMetres = 400.0f;
    m_editHover = m_worldEditor->pick(origin, dir, kEditorHoverReachMetres);
    m_hasHoveredCube = m_editHover.hit;
    m_currentHoveredLocation = CubeLocation{};
    m_lastHoveredCube = -1;
    if (!m_editHover.hit) {
        m_raycaster.clearDebugTarget();
        return;
    }

    // Keep the compatibility location coherent for the Properties panel, status bar and older
    // editor tools. worldPos remains a metre-cube coordinate; localPos is the 0..7 voxel within it.
    auto fd = [](int a) { return a >= 0 ? a / 8 : -((-a + 7) / 8); };
    const glm::ivec3 cube(fd(m_editHover.voxel.x), fd(m_editHover.voxel.y), fd(m_editHover.voxel.z));
    m_currentHoveredLocation = CubeLocation(m_editHover.voxel - cube * 8, cube);
    m_currentHoveredLocation.hitNormal = glm::vec3(m_editHover.normal);
    m_currentHoveredLocation.hitPoint = m_editHover.hitPoint;
    if (m_editHover.normal.x < 0) m_currentHoveredLocation.hitFace = 0;
    else if (m_editHover.normal.x > 0) m_currentHoveredLocation.hitFace = 1;
    else if (m_editHover.normal.y < 0) m_currentHoveredLocation.hitFace = 2;
    else if (m_editHover.normal.y > 0) m_currentHoveredLocation.hitFace = 3;
    else if (m_editHover.normal.z < 0) m_currentHoveredLocation.hitFace = 4;
    else if (m_editHover.normal.z > 0) m_currentHoveredLocation.hitFace = 5;

    if (cube.y <= m_minBreakableY) {
        m_editHover = WorldEditHit{};
        m_currentHoveredLocation = CubeLocation{};
        m_hasHoveredCube = false;
        m_raycaster.clearDebugTarget();
        return;
    }

    glm::vec3 boxMin, boxMax;
    if (getHoveredVoxelBounds(boxMin, boxMax))
        m_raycaster.setDebugTarget((boxMin + boxMax) * 0.5f);
}

bool VoxelInteractionSystem::getHoveredVoxelBounds(glm::vec3& worldMin, glm::vec3& worldMax) const {
    if (!m_editHover.hit) return false;
    constexpr float kMetresPerVoxel = 1.0f / 8.0f;
    worldMin = glm::vec3(m_editHover.voxel) * kMetresPerVoxel;
    worldMax = glm::vec3(m_editHover.voxel + glm::ivec3(1)) * kMetresPerVoxel;
    return true;
}

bool VoxelInteractionSystem::editorAction(bool place) {
    if (!m_worldEditor) return false;
    m_lastEditVoxels = 0;
    if (!m_editHover.hit) return true;
    const glm::ivec3 v = place ? m_editHover.voxel + m_editHover.normal : m_editHover.voxel;
    m_lastEditVoxels = m_worldEditor->brush(v, 1, place ? m_manipulator.currentMaterial() : std::string());
    if (m_lastEditVoxels) {
        auto fd = [](int a) { return a >= 0 ? a / 8 : -((-a + 7) / 8); };
        if (m_onVoxelChanged) m_onVoxelChanged(glm::ivec3(fd(v.x), fd(v.y), fd(v.z)));   // the edit's cube
        if (place) playPlaceSound(true, glm::ivec3(fd(v.x), fd(v.y), fd(v.z)));
    }
    m_editHover = WorldEditHit{};   // the world changed under the hover: re-picked next update
    m_hasHoveredCube = false;
    return true;
}

void VoxelInteractionSystem::breakHoveredVoxel() {
    editorAction(false);
}

void VoxelInteractionSystem::playPlaceSound(bool hadHover, const glm::ivec3& placedPos) {
    // Catalog path: a 3D "voxel.place" at the placed voxel's center — placing a
    // block to your left now sounds like it. Legacy path (registry unset): the
    // old 2D direct-file play, so missed wiring degrades instead of silencing.
    if (m_soundRegistry && hadHover) {
        m_soundRegistry->playEvent("voxel.place", glm::vec3(placedPos) + glm::vec3(0.5f));
    } else if (m_audioSystem) {
        m_audioSystem->playSound(Core::AssetManager::instance().resolveSound("place.wav"));
    }
}

void VoxelInteractionSystem::placeVoxelAtHover() {
    editorAction(true);
}

void VoxelInteractionSystem::clearHoveredCubeInChunksOptimized() {
    if (m_hasHoveredCube && m_currentHoveredLocation.isValid()) {
        LOG_TRACE_FMT("HoverDetection", "Clearing hover - was: isMicrocube=" << m_currentHoveredLocation.isMicrocube 
                  << " isSubcube=" << m_currentHoveredLocation.isSubcube);
        
        m_hasHoveredCube = false;
        m_currentHoveredLocation = CubeLocation(); // Reset to invalid state
    }
}

bool VoxelInteractionSystem::hasHoveredCube() const {
    if (!m_hasHoveredCube) return false;
    // PORTED (voxfound): the location no longer caches a Chunk* (the dangling pointer the header note is about
    // is gone with the Chunk type). What is kept: a hover is live only while its chunk is still resident in the
    // switched world (a far teleport drops it before the next hover update). No reads = main's answer (the flag).
    if (!m_chunkManager) return true;
    const Core::VoxFound::WorldReads* reads = m_chunkManager->voxFoundReads();
    if (!reads) return true;
    return reads->hasChunk(Utils::CoordinateUtils::worldToChunkCoord(m_currentHoveredLocation.worldPos));
}

bool VoxelInteractionSystem::rayAABBIntersect(const glm::vec3& rayOrigin, const glm::vec3& rayDir,
                                             const glm::vec3& aabbMin, const glm::vec3& aabbMax, 
                                             float& distance) const {
    // Delegate to VoxelRaycaster
    return m_raycaster.rayAABBIntersect(rayOrigin, rayDir, aabbMin, aabbMax, distance);
}

glm::vec3 VoxelInteractionSystem::screenToWorldRay(double mouseX, double mouseY, const glm::vec3& cameraPos,
                                                   const glm::vec3& cameraFront, const glm::vec3& cameraUp) const {
    // Delegate to VoxelRaycaster
    return m_raycaster.screenToWorldRay(
        mouseX, mouseY, cameraPos, cameraFront, cameraUp,
        [this]() -> UI::WindowManager* { return m_windowManager; }
    );
}

glm::ivec3 CubeLocation::getAdjacentPlacementPosition() const {
    if (hitFace < 0) return worldPos; // No face data available
    
    // Calculate offset based on which face was hit
    // Face numbering matches raycaster: 0=left(-X), 1=right(+X), 2=bottom(-Y), 3=top(+Y), 4=back(-Z), 5=front(+Z)
    glm::ivec3 offset(0);
    switch (hitFace) {
        case 0: offset = glm::ivec3(-1, 0, 0); break;  // left (-X face)
        case 1: offset = glm::ivec3(1, 0, 0); break;   // right (+X face)
        case 2: offset = glm::ivec3(0, -1, 0); break;  // bottom (-Y face)
        case 3: offset = glm::ivec3(0, 1, 0); break;   // top (+Y face)
        case 4: offset = glm::ivec3(0, 0, -1); break;  // back (-Z face)
        case 5: offset = glm::ivec3(0, 0, 1); break;   // front (+Z face)
    }
    
    glm::ivec3 placementPos = worldPos + offset;
    LOG_DEBUG_FMT("VoxelInteraction", "[FACE DEBUG] Hit face " << hitFace << " on cube at (" 
              << worldPos.x << "," << worldPos.y << "," << worldPos.z 
              << "), placing at (" << placementPos.x << "," << placementPos.y << "," << placementPos.z << ")");
    
    return placementPos;
}

bool VoxelInteractionSystem::tryActivateFurnitureAtHover(const glm::vec3& cameraPos,
                                                          const glm::vec3& cameraFront) {
    if (!m_placedObjects || !m_dynamicFurniture) return false;
    if (!m_hasHoveredCube || !m_currentHoveredLocation.isValid()) return false;

    // Check if the hovered voxel belongs to a placed object
    glm::ivec3 worldPos = m_currentHoveredLocation.worldPos;
    auto objectIds = m_placedObjects->getAt(worldPos);
    if (objectIds.empty()) return false;

    // Pick the first placed object found at this position
    const std::string& objId = objectIds[0];

    // If already active, just consume the click (no impulse)
    if (m_dynamicFurniture->isActive(objId)) {
        return true;  // Consumed the click — don't break voxels
    }

    // Skip objects that aren't template-based (structures are not activatable)
    const auto* placed = m_placedObjects->get(objId);
    if (!placed || placed->category != "template") return false;

    // Activate with zero impulse — just convert static to dynamic
    bool activated = m_dynamicFurniture->activate(objId);
    if (activated) {
        LOG_INFO_FMT("VoxelInteraction", "Activated furniture '" << objId << "'");
        // 3D thunk at the furniture itself via the event catalog; legacy 2D
        // direct-file fallback when no registry is wired. (This call site was
        // the hit.wav dead reference — silent for months because nothing
        // validated that the file existed. CatalogValidation now does.)
        if (m_soundRegistry) {
            m_soundRegistry->playEvent("furniture.activate", glm::vec3(worldPos) + glm::vec3(0.5f));
        } else if (m_audioSystem) {
            m_audioSystem->playSound(Core::AssetManager::instance().resolveSound("hit.wav"));
        }
    }
    return activated;
}

std::string VoxelInteractionSystem::getActiveFurnitureAtHover() const {
    if (!m_placedObjects || !m_dynamicFurniture) return "";
    if (!m_hasHoveredCube || !m_currentHoveredLocation.isValid()) return "";

    glm::ivec3 worldPos = m_currentHoveredLocation.worldPos;
    auto objectIds = m_placedObjects->getAt(worldPos);

    for (const auto& objId : objectIds) {
        if (m_dynamicFurniture->isActive(objId)) {
            return objId;
        }
    }
    return "";
}

} // namespace Phyxel
