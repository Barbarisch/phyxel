#include "core/DoorManager.h"
#include "core/KinematicVoxelManager.h"
#include "core/PlacedObjectManager.h"
#include "core/ObjectTemplateManager.h"
#include "core/ItemPropManager.h"
#include "core/NavGrid.h"
#include "core/VoxelTemplate.h"
#include "core/AssetManager.h"
#include "core/voxfound/StorageLab.h"
#include "utils/Logger.h"

#include <glm/gtc/matrix_transform.hpp>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace Phyxel {
namespace Core {

// ============================================================================
// Leaves (sliding / multi-leaf doors, feedback 2026-12-16)
// ============================================================================

namespace {

// A file reference: an explicit path (has a separator or ends in .voxel), resolved against the open project then
// as given; else a template STEM searched in the project's resources/templates_g8, then the engine's.
std::string resolveGridTemplateFile(const std::string& ref) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const bool looksLikePath = ref.find('/') != std::string::npos || ref.find('\\') != std::string::npos ||
                               (ref.size() > 6 && ref.compare(ref.size() - 6, 6, ".voxel") == 0);
    if (looksLikePath) {
        const std::string p = AssetManager::instance().resolveProjectRelative(ref);
        if (fs::is_regular_file(p, ec)) return p;
        if (fs::is_regular_file(ref, ec)) return ref;
        // "test/cart": a folder inside templates_g8, as game.json structures name them -- searched below.
    }
    std::vector<fs::path> roots;
    const std::string proj = AssetManager::instance().projectResourcesDir();
    if (!proj.empty()) roots.push_back(fs::path(proj) / "templates_g8");
    roots.push_back(fs::path("resources") / "templates_g8");
    for (const auto& root : roots) {
        if (fs::is_regular_file(root / (ref + ".voxel"), ec)) return (root / (ref + ".voxel")).string();
        if (fs::is_regular_file(root / ref, ec)) return (root / ref).string();
        if (!fs::is_directory(root, ec)) continue;
        for (const auto& e : fs::recursive_directory_iterator(root, ec))
            if (e.is_regular_file() && e.path().extension() == ".voxel" && e.path().stem().string() == ref)
                return e.path().string();
    }
    return {};
}

bool isGridTemplateFile(const std::string& path) {
    // "# grid:" must precede all geometry, so read the whole comment header -- not a fixed line count: the
    // metadata block tools/meshy_import.py writes puts it on line 14 (LOTR_FOFTR's grid-32 props, 2026-12-30).
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("# grid:", 0) == 0) return true;
        if (!line.empty() && line[0] != '#') return false;   // first geometry line: no grid declared
    }
    return false;
}

// Largest travel of any leaf: the door's progress rate is slideSpeed / this, so every leaf arrives together.
float maxLeafTravel(const DoorState& door) {
    float t = 0.0f;
    for (const auto& l : door.leaves) t = std::max(t, glm::length(l.openTranslation));
    return t;
}

}  // namespace

std::vector<KinematicVoxel> DoorManager::leafVoxels(const std::string& templateRef, std::string* err) const {
    std::vector<KinematicVoxel> out;
    const std::string file = resolveGridTemplateFile(templateRef);
    if (!file.empty() && isGridTemplateFile(file)) {
        const VoxFound::GridTemplate t = VoxFound::loadKinematicGridTemplate(file);   // a prop may be finer than 1/8 m
        if (!t.error.empty() || t.cellsPerM <= 0) {
            if (err) *err = "leaf template '" + templateRef + "': " + (t.error.empty() ? "no grid" : t.error);
            return out;
        }
        // Split every box at whole metres: kinematic faces map one material tile per metre through parentFrac,
        // exactly as the static world does, so a leaf textures like the wall it slides out of.
        const int N = t.cellsPerM;
        auto cuts = [N](int a, int b) {
            std::vector<int> c{a};
            for (int k = (a / N + 1) * N; k < b; k += N) c.push_back(k);
            c.push_back(b);
            return c;
        };
        for (const auto& b : t.boxes) {
            const auto xs = cuts(b.pos.x, b.pos.x + b.size.x);
            const auto ys = cuts(b.pos.y, b.pos.y + b.size.y);
            const auto zs = cuts(b.pos.z, b.pos.z + b.size.z);
            for (size_t i = 0; i + 1 < xs.size(); ++i)
                for (size_t j = 0; j + 1 < ys.size(); ++j)
                    for (size_t k = 0; k + 1 < zs.size(); ++k) {
                        const glm::ivec3 lo(xs[i], ys[j], zs[k]), hi(xs[i + 1], ys[j + 1], zs[k + 1]);
                        KinematicVoxel v;
                        v.localPos = glm::vec3(lo + hi) * 0.5f / float(N);
                        v.scale = glm::vec3(hi - lo) / float(N);
                        v.parentFrac = glm::vec3(((lo.x % N) + N) % N, ((lo.y % N) + N) % N, ((lo.z % N) + N) % N) /
                                       float(N);
                        v.materialName = b.material;
                        out.push_back(std::move(v));
                    }
        }
        if (out.empty() && err) *err = "leaf template '" + templateRef + "' has no voxels";
        return out;
    }
    if (m_templateManager) {
        if (const VoxelTemplate* tmpl = m_templateManager->getTemplate(templateRef)) {
            out = ItemPropManager::voxelsFromTemplate(*tmpl);
            if (out.empty() && err) *err = "leaf template '" + templateRef + "' has no voxels";
            return out;
        }
    }
    if (err) *err = "leaf template '" + templateRef + "' not found (project or engine templates_g8, or a legacy template)";
    return out;
}

glm::mat4 DoorManager::leafTransform(const DoorState& door, size_t leafIndex) const {
    if (door.motion != DoorMotion::Slide) return computeTransform(door);
    const DoorLeaf& l = door.leaves.at(leafIndex);
    glm::mat4 t = glm::translate(glm::mat4(1.0f), door.worldHingePos);
    t = t * glm::rotate(glm::mat4(1.0f), glm::radians(float(door.baseRotation)), glm::vec3(0.0f, 1.0f, 0.0f));
    return t * glm::translate(glm::mat4(1.0f), l.offset + door.progress * l.openTranslation);
}

std::vector<std::string> DoorManager::kineticIds(const DoorState& door) const {
    if (door.motion != DoorMotion::Slide) return {door.kineticObjId};
    std::vector<std::string> ids;
    for (const auto& l : door.leaves) ids.push_back(l.kineticObjId);
    return ids;
}

bool DoorManager::targetIsOpen(const DoorState& door) {
    return door.motion == DoorMotion::Slide ? door.targetProgress >= 1.0f : door.targetAngle == door.openAngle;
}

bool DoorManager::doorAabb(const DoorState& door, glm::vec3& lo, glm::vec3& hi) const {
    if (!m_kinematic) return false;
    bool any = false;
    for (const auto& id : kineticIds(door)) {
        glm::vec3 a, b;
        if (!m_kinematic->worldAabb(id, a, b)) continue;
        lo = any ? glm::min(lo, a) : a;
        hi = any ? glm::max(hi, b) : b;
        any = true;
    }
    return any;
}

void DoorManager::setBlocks(const DoorState& door, bool blocks) {
    if (!m_kinematic) return;
    for (const auto& id : kineticIds(door)) m_kinematic->setBlocksCharacters(id, blocks);
}

void DoorManager::writeSlideMetadata(const DoorState& door) {
    if (!m_placedObjects) return;
    auto* obj = const_cast<PlacedObject*>(m_placedObjects->get(door.placedObjectId));
    if (!obj) return;
    nlohmann::json leaves = nlohmann::json::array();
    for (const auto& l : door.leaves)
        leaves.push_back({{"template", l.templateRef},
                          {"offset", {l.offset.x, l.offset.y, l.offset.z}},
                          {"open", {l.openTranslation.x, l.openTranslation.y, l.openTranslation.z}}});
    obj->metadata["door_state"]    = door.isOpen ? "open" : "closed";
    obj->metadata["door_motion"]   = "slide";
    obj->metadata["leaves"]        = leaves;
    obj->metadata["slide_speed"]   = door.slideSpeed;
    obj->metadata["progress"]      = door.progress;
    obj->metadata["base_rotation"] = door.baseRotation;
    obj->metadata["hinge_x"]       = door.worldHingePos.x;
    obj->metadata["hinge_y"]       = door.worldHingePos.y;
    obj->metadata["hinge_z"]       = door.worldHingePos.z;
    obj->metadata["locked"]        = door.locked;
    obj->metadata["key_item_id"]   = door.keyItemId;
    obj->metadata["npc_auto_open"] = door.npcAutoOpen;
}

bool DoorManager::registerSlidingDoor(const std::string& placedObjectId, const glm::vec3& origin, int baseRotation,
                                      const std::vector<DoorLeafSpec>& specs, float slideSpeed, std::string* err) {
    auto fail = [&](const std::string& why) {
        if (err) *err = why;
        LOG_WARN("DoorManager", "Sliding door '{}' refused: {}", placedObjectId, why);
        return false;
    };
    if (!m_kinematic || !m_placedObjects) return fail("missing KinematicVoxelManager / PlacedObjectManager");
    if (m_doors.count(placedObjectId)) return fail("already registered");
    if (!m_placedObjects->get(placedObjectId)) return fail("no placed object '" + placedObjectId + "'");
    if (specs.empty()) return fail("a sliding door needs at least one leaf");
    if (!(slideSpeed > 0.0f) || !std::isfinite(slideSpeed)) return fail("speed must be a positive number (m/s)");

    // Every leaf resolves before anything is created: all or nothing.
    std::vector<std::vector<KinematicVoxel>> voxels;
    float travel = 0.0f;
    for (const auto& s : specs) {
        std::string why;
        auto v = leafVoxels(s.templateRef, &why);
        if (v.empty()) return fail(why);
        voxels.push_back(std::move(v));
        travel = std::max(travel, glm::length(s.openTranslation));
    }
    if (travel < 1e-4f) return fail("no leaf moves (every openTranslation is zero)");

    DoorState door;
    door.placedObjectId = placedObjectId;
    door.motion         = DoorMotion::Slide;
    door.worldHingePos  = origin;
    door.baseRotation   = baseRotation;
    door.slideSpeed     = slideSpeed;
    for (const auto& s : specs) door.leaves.push_back({std::string(), s.templateRef, s.offset, s.openTranslation});
    for (size_t i = 0; i < door.leaves.size(); ++i) {
        door.leaves[i].kineticObjId = m_kinematic->add("door_leaf", std::move(voxels[i]), leafTransform(door, i),
                                                       placedObjectId);
        m_kinematic->setPushesDebris(door.leaves[i].kineticObjId, true);
        m_kinematic->setBlocksCharacters(door.leaves[i].kineticObjId, true);
    }
    door.kineticObjId = door.leaves.front().kineticObjId;

    // The player uses it like a hinged door: a door_handle point at the closed leaves' centre (unless the
    // fixture's template already authored one).
    if (auto* obj = const_cast<PlacedObject*>(m_placedObjects->get(placedObjectId))) {
        const bool hasHandle = std::any_of(obj->interactionPoints.begin(), obj->interactionPoints.end(),
                                           [](const InteractionPoint& p) { return p.type == "door_handle"; });
        glm::vec3 lo, hi;
        if (!hasHandle && doorAabb(door, lo, hi)) {
            InteractionPoint p;
            p.pointId = "door_handle";
            p.type = "door_handle";
            p.worldPos = glm::vec3((lo.x + hi.x) * 0.5f, lo.y + std::min(1.0f, (hi.y - lo.y) * 0.5f),
                                   (lo.z + hi.z) * 0.5f);
            p.objectRotation = baseRotation;
            // Reach covers the whole closed doorway, not just its centre: the hinged-door 2 m from the centre of a
            // wide double door left a player standing squarely in front of one leaf out of range (EndarSpire2
            // 2026-12-30: 1.9 m in front of a 4 m door, E did nothing).
            p.interactionRadius = 2.0f + 0.5f * std::max(hi.x - lo.x, hi.z - lo.z);
            obj->interactionPoints.push_back(std::move(p));
        }
    }
    m_doors[placedObjectId] = std::move(door);
    writeSlideMetadata(m_doors[placedObjectId]);
    LOG_INFO("DoorManager", "Registered sliding door '{}' ({} leaves, {} m travel at {} m/s)", placedObjectId,
             specs.size(), travel, slideSpeed);
    return true;
}

// ============================================================================
// Registration / unregistration
// ============================================================================

bool DoorManager::registerDoor(const std::string& placedObjectId,
                                const std::string& templateName,
                                const glm::vec3&   worldHingePos,
                                int                baseRotation,
                                float              openAngle,
                                float              swingSpeed,
                                int                thickness)
{
    if (!m_kinematic || !m_templateManager || !m_placedObjects) {
        LOG_ERROR("DoorManager", "registerDoor called with missing dependencies");
        return false;
    }

    if (m_doors.count(placedObjectId)) {
        LOG_WARN_FMT("DoorManager", "Door '" << placedObjectId << "' already registered");
        return false;
    }

    // Load voxels from the template (full cubes only for the first pass)
    const VoxelTemplate* tmpl = m_templateManager->getTemplate(templateName);
    if (!tmpl) {
        LOG_ERROR_FMT("DoorManager", "Template '" << templateName << "' not found");
        return false;
    }

    // Build the door leaf from ALL template detail (cubes + subcubes + microcubes) via the
    // shared converter, so paneled / handled sub-voxel doors render. Then compress the whole
    // leaf along Z by thickness/16 so it reads as a thin slab whose back face sits at Z=0
    // (flush with the hinge pivot). Scaling around Z=0 keeps an authored 1-layer leaf flush.
    std::vector<KinematicVoxel> voxels = ItemPropManager::voxelsFromTemplate(*tmpl);
    const float zScale = glm::clamp(thickness, 1, 16) / 16.0f;
    for (auto& v : voxels) {
        v.localPos.z *= zScale;
        v.scale.z    *= zScale;
    }

    if (voxels.empty()) {
        LOG_WARN_FMT("DoorManager", "Template '" << templateName << "' has no voxels — door not registered");
        return false;
    }

    // Build initial closed transform
    DoorState door;
    door.placedObjectId = placedObjectId;
    door.worldHingePos  = worldHingePos;
    door.baseRotation   = baseRotation;
    door.openAngle      = openAngle;
    door.closedAngle    = 0.0f;
    door.currentAngle   = 0.0f;
    door.targetAngle    = 0.0f;
    door.swingSpeed     = swingSpeed;
    door.isOpen         = false;
    door.settled        = true;

    glm::mat4 initialTransform = computeTransform(door);

    // Create kinematic voxel object
    door.kineticObjId = m_kinematic->add(
        "door",
        std::move(voxels),
        initialTransform,
        placedObjectId
    );
    m_kinematic->setPushesDebris(door.kineticObjId, true);   // a swinging door shoves debris (3b)
    m_kinematic->setBlocksCharacters(door.kineticObjId, true);

    // Remove static chunk voxels (kinematic object renders in their place)
    m_placedObjects->clearVoxelsOnly(placedObjectId);

    // Write initial metadata to the placed object
    auto* obj = const_cast<PlacedObject*>(m_placedObjects->get(placedObjectId));
    if (obj) {
        obj->metadata["door_state"]     = door.isOpen ? "open" : "closed";
        obj->metadata["current_angle"]  = door.currentAngle;
        obj->metadata["open_angle"]     = door.openAngle;
        obj->metadata["base_rotation"]  = door.baseRotation;
        obj->metadata["swing_speed"]    = door.swingSpeed;
        obj->metadata["locked"]         = door.locked;
        obj->metadata["key_item_id"]    = door.keyItemId;
        obj->metadata["hinge_x"]        = door.worldHingePos.x;
        obj->metadata["hinge_y"]        = door.worldHingePos.y;
        obj->metadata["hinge_z"]        = door.worldHingePos.z;
        obj->metadata["thickness"]      = thickness;
    }

    m_doors[placedObjectId] = std::move(door);
    LOG_INFO_FMT("DoorManager", "Registered door '" << placedObjectId << "' (template='"
                 << templateName << "', hinge=(" << worldHingePos.x << ","
                 << worldHingePos.y << "," << worldHingePos.z << "), openAngle=" << openAngle << ")");
    return true;
}

void DoorManager::unregisterDoor(const std::string& placedObjectId) {
    auto it = m_doors.find(placedObjectId);
    if (it == m_doors.end()) return;

    if (m_kinematic) {
        for (const auto& id : kineticIds(it->second)) m_kinematic->remove(id);
    }

    m_doors.erase(it);
    LOG_INFO_FMT("DoorManager", "Unregistered door '" << placedObjectId << "'");
}

// ============================================================================
// Per-frame update
// ============================================================================

void DoorManager::update(float dt) {
    for (auto& [id, door] : m_doors) {
        if (door.settled) continue;

        if (door.motion == DoorMotion::Slide) {
            // progress per second = speed / the longest leaf travel: every leaf arrives together
            const float rate = door.slideSpeed / std::max(maxLeafTravel(door), 1e-4f);
            const float pdiff = door.targetProgress - door.progress;
            const float pstep = rate * dt;
            if (std::abs(pdiff) <= pstep) {
                door.progress = door.targetProgress;
                door.settled  = true;
            } else {
                door.progress += (pdiff > 0.0f ? 1.0f : -1.0f) * pstep;
            }
            if (m_kinematic)
                for (size_t i = 0; i < door.leaves.size(); ++i)
                    m_kinematic->setTransform(door.leaves[i].kineticObjId, leafTransform(door, i));
            if (door.settled) onSettle(door);
            continue;
        }

        float diff = door.targetAngle - door.currentAngle;
        float step = door.swingSpeed * dt;

        if (std::abs(diff) <= step) {
            door.currentAngle = door.targetAngle;
            door.settled      = true;
        } else {
            door.currentAngle += (diff > 0.0f ? 1.0f : -1.0f) * step;
        }

        if (m_kinematic) {
            m_kinematic->setTransform(door.kineticObjId, computeTransform(door));
        }

        if (door.settled) {
            onSettle(door);
        }
    }
}

// ============================================================================
// Control
// ============================================================================

void DoorManager::open(const std::string& doorId) {
    // The authored game.json door id works as well as the runtime record id (it used to be a silent no-op).
    const std::string placedObjectId = resolveDoorId(doorId);
    auto it = m_doors.find(placedObjectId);
    if (it == m_doors.end()) return;
    DoorState& door = it->second;
    if (door.locked) {
        LOG_INFO_FMT("DoorManager", "Door '" << placedObjectId << "' is locked");
        return;
    }
    if (targetIsOpen(door) && !door.settled) return; // Already opening
    if (door.motion == DoorMotion::Slide) door.targetProgress = 1.0f;
    else door.targetAngle = door.openAngle;
    if (door.isOpen && door.settled) return;          // already open: nothing moves, nothing to report
    door.settled     = false;
    emitDoorEvent(door, "door_opening");
    // A moving solid leaf can sweep a character into a wall and pin them.
    // Keep the closed pose authoritative for collision, but make the animated
    // transition non-blocking. Navigation remains blocked until onSettle().
    setBlocks(door, false);
}

void DoorManager::close(const std::string& doorId) {
    // The authored game.json door id works as well as the runtime record id (it used to be a silent no-op).
    const std::string placedObjectId = resolveDoorId(doorId);
    auto it = m_doors.find(placedObjectId);
    if (it == m_doors.end()) return;
    DoorState& door = it->second;
    if (!targetIsOpen(door) && !door.settled) return; // Already closing
    if (door.motion == DoorMotion::Slide) door.targetProgress = 0.0f;
    else door.targetAngle = door.closedAngle;
    if (!door.isOpen && door.settled) return;         // already closed: nothing moves, nothing to report
    door.settled     = false;
    emitDoorEvent(door, "door_closing");
    setBlocks(door, false);
}

void DoorManager::toggle(const std::string& doorId) {
    // The authored game.json door id works as well as the runtime record id (it used to be a silent no-op).
    const std::string placedObjectId = resolveDoorId(doorId);
    auto it = m_doors.find(placedObjectId);
    if (it == m_doors.end()) return;
    DoorState& door = it->second;
    // Toggle direction: if currently open or opening, close; otherwise open
    bool goingOpen = targetIsOpen(door);
    if (goingOpen) {
        close(placedObjectId);
    } else {
        open(placedObjectId);
    }
}

DoorInteractionResult DoorManager::interact(const std::string& placedObjectId,
                                             const KeyCheck& hasKey) {
    auto it = m_doors.find(placedObjectId);
    if (it == m_doors.end()) return DoorInteractionResult::NotFound;
    DoorState& door = it->second;

    // Interacting with an open/opening leaf always closes it. Lock state only
    // gates the transition from closed toward open.
    if (targetIsOpen(door)) {
        close(placedObjectId);
        return DoorInteractionResult::Closing;
    }

    if (door.locked) {
        if (door.keyItemId.empty() || !hasKey || !hasKey(door.keyItemId)) {
            LOG_INFO("DoorManager", "Door '{}' remains locked (requires '{}')",
                     placedObjectId, door.keyItemId);
            return DoorInteractionResult::Locked;
        }
        const std::string key = door.keyItemId;
        setLocked(placedObjectId, false, key);
        open(placedObjectId);
        LOG_INFO("DoorManager", "Door '{}' unlocked with item '{}'", placedObjectId, key);
        return DoorInteractionResult::UnlockedAndOpening;
    }

    open(placedObjectId);
    return DoorInteractionResult::Opening;
}

bool DoorManager::requestTraversal(const glm::vec3& from, const glm::vec3& to,
                                   float maxDistance) {
    if (!m_kinematic || maxDistance < 0.0f) return false;
    DoorState* best = nullptr;
    float bestDistance2 = maxDistance * maxDistance;
    for (auto& [id, door] : m_doors) {
        if (!door.npcAutoOpen || door.isOpen || !door.settled || door.locked) continue;
        glm::vec3 lo, hi;
        if (!doorAabb(door, lo, hi)) continue;

        // A closed door is a thin slab. Its thinnest horizontal axis is the
        // separating plane; endpoints must be meaningfully on opposite sides.
        const bool planeX = (hi.x - lo.x) < (hi.z - lo.z);
        const float plane = planeX ? (lo.x + hi.x) * 0.5f : (lo.z + hi.z) * 0.5f;
        const float a = (planeX ? from.x : from.z) - plane;
        const float b = (planeX ? to.x : to.z) - plane;
        if (a * b >= -0.01f) continue;

        // The follower must actually be at this doorway. This prevents a no-path
        // result from remotely opening an unrelated door elsewhere in the level.
        const float qx = glm::clamp(from.x, lo.x, hi.x);
        const float qz = glm::clamp(from.z, lo.z, hi.z);
        const float dx = from.x - qx, dz = from.z - qz;
        const float distance2 = dx * dx + dz * dz;
        if (distance2 > bestDistance2) continue;
        bestDistance2 = distance2;
        best = &door;
    }
    if (!best) return false;
    LOG_INFO("DoorManager", "Door '{}' opening for NPC traversal", best->placedObjectId);
    open(best->placedObjectId);
    return true;
}

void DoorManager::setNpcAutoOpen(const std::string& placedObjectId, bool enabled) {
    auto it = m_doors.find(placedObjectId);
    if (it == m_doors.end()) return;
    it->second.npcAutoOpen = enabled;
    if (m_placedObjects) {
        auto* obj = const_cast<PlacedObject*>(m_placedObjects->get(placedObjectId));
        if (obj) obj->metadata["npc_auto_open"] = enabled;
    }
}

bool DoorManager::isOpen(const std::string& placedObjectId) const {
    auto it = m_doors.find(placedObjectId);
    return (it != m_doors.end()) && it->second.isOpen;
}

bool DoorManager::isLocked(const std::string& placedObjectId) const {
    auto it = m_doors.find(placedObjectId);
    return (it != m_doors.end()) && it->second.locked;
}

std::string DoorManager::resolveDoorId(const std::string& runtimeOrSourceId) const {
    if (m_doors.count(runtimeOrSourceId)) return runtimeOrSourceId;
    if (!m_placedObjects) return {};
    for (const auto& [id, door] : m_doors) {
        (void)door;
        const auto* object = m_placedObjects->get(id);
        if (!object) continue;
        if (object->metadata.value("source_id", std::string()) == runtimeOrSourceId)
            return id;
    }
    return {};
}

std::vector<std::pair<glm::vec3, glm::vec3>> DoorManager::navObstacleBoxes() const {
    std::vector<std::pair<glm::vec3, glm::vec3>> boxes;
    if (!m_kinematic) return boxes;
    boxes.reserve(m_doors.size());
    for (const auto& [id, door] : m_doors) {
        // Keep the prior settled navigation state throughout a swing. Planning
        // opens only when the leaf is fully out of the doorway, and closes only
        // when the physical obstruction has reached its closed pose.
        if (door.isOpen) continue;
        for (const auto& kid : kineticIds(door)) {   // one box per leaf: a paired door is two slabs
            glm::vec3 lo, hi;
            if (m_kinematic->worldAabb(kid, lo, hi))
                boxes.emplace_back(lo, hi);
        }
    }
    return boxes;
}

std::vector<std::pair<glm::vec3, glm::vec3>> DoorManager::leafBoxes() const {
    std::vector<std::pair<glm::vec3, glm::vec3>> boxes;
    if (!m_kinematic) return boxes;
    for (const auto& [id, door] : m_doors)
        for (const auto& kid : kineticIds(door)) {
            glm::vec3 lo, hi;
            if (m_kinematic->worldAabb(kid, lo, hi)) boxes.emplace_back(lo, hi);
        }
    return boxes;
}

bool DoorManager::setLocked(const std::string& doorId, bool locked, const std::string* keyItemId, bool emitEvent)
{
    const std::string placedObjectId = resolveDoorId(doorId);
    auto it = m_doors.find(placedObjectId);
    if (it == m_doors.end()) return false;
    const bool changed = it->second.locked != locked;
    it->second.locked = locked;
    if (keyItemId) it->second.keyItemId = *keyItemId;

    auto* obj = m_placedObjects ? const_cast<PlacedObject*>(m_placedObjects->get(placedObjectId)) : nullptr;
    std::string sourceId = placedObjectId;
    if (obj) {
        obj->metadata["locked"]      = locked;
        obj->metadata["key_item_id"] = it->second.keyItemId;
        sourceId = obj->metadata.value("source_id", placedObjectId);
    }
    if (changed && emitEvent && m_eventSink)
        m_eventSink(locked ? "door_locked" : "door_unlocked",
                    {{"door", sourceId}, {"placed_object_id", placedObjectId}, {"key_item_id", it->second.keyItemId}});
    return true;
}

// ============================================================================
// Persistence
// ============================================================================

void DoorManager::persistStates() {
    if (!m_placedObjects) return;
    for (const auto& [id, door] : m_doors) {
        if (door.motion == DoorMotion::Slide) {
            writeSlideMetadata(door);
            continue;
        }
        auto* obj = const_cast<PlacedObject*>(m_placedObjects->get(id));
        if (!obj) continue;
        obj->metadata["door_state"]    = door.isOpen ? "open" : "closed";
        obj->metadata["current_angle"] = door.currentAngle;
        obj->metadata["locked"]        = door.locked;
        obj->metadata["key_item_id"]   = door.keyItemId;
        obj->metadata["npc_auto_open"] = door.npcAutoOpen;
    }
}

void DoorManager::restoreStates() {
    if (!m_placedObjects || !m_kinematic || !m_templateManager) return;

    auto allObjs = m_placedObjects->list();
    for (const auto& obj : allObjs) {
        if (!obj.metadata.contains("door_state")) continue;
        if (m_doors.count(obj.id)) continue; // Already registered

        if (obj.metadata.value("door_motion", std::string()) == "slide") {
            std::vector<DoorLeafSpec> specs;
            for (const auto& l : obj.metadata.value("leaves", nlohmann::json::array())) {
                auto v3 = [&](const char* k) {
                    const auto a = l.value(k, nlohmann::json::array());
                    return a.size() == 3 ? glm::vec3(a[0].get<float>(), a[1].get<float>(), a[2].get<float>())
                                         : glm::vec3(0.0f);
                };
                specs.push_back({l.value("template", std::string()), v3("offset"), v3("open")});
            }
            const glm::vec3 origin(obj.metadata.value("hinge_x", float(obj.position.x)),
                                   obj.metadata.value("hinge_y", float(obj.position.y)),
                                   obj.metadata.value("hinge_z", float(obj.position.z)));
            const float progress = std::clamp(obj.metadata.value("progress", 0.0f), 0.0f, 1.0f);
            const bool wasOpen = obj.metadata.value("door_state", "closed") == "open";
            const bool locked = obj.metadata.value("locked", false);
            const std::string key = obj.metadata.value("key_item_id", "");
            const bool npcAuto = obj.metadata.value("npc_auto_open", false);
            std::string why;
            if (!registerSlidingDoor(obj.id, origin, obj.metadata.value("base_rotation", 0), specs,
                                     obj.metadata.value("slide_speed", 1.0f), &why)) {
                LOG_WARN("DoorManager", "Sliding door '{}' not restored: {}", obj.id, why);
                continue;
            }
            DoorState& d = m_doors[obj.id];
            d.progress = d.targetProgress = progress;   // a half-open door stays where it was saved
            d.isOpen = wasOpen;
            d.locked = locked;
            d.keyItemId = key;
            d.npcAutoOpen = npcAuto;
            for (size_t i = 0; i < d.leaves.size(); ++i)
                m_kinematic->setTransform(d.leaves[i].kineticObjId, leafTransform(d, i));
            setBlocks(d, !wasOpen);   // settled: solid unless fully open (the swing doors' rule)
            writeSlideMetadata(d);
            continue;
        }

        // Read door metadata written by a previous registerDoor call
        float openAngle   = obj.metadata.value("open_angle",    90.0f);
        int   baseRot     = obj.metadata.value("base_rotation",     0);
        float swingSpeed  = obj.metadata.value("swing_speed",  120.0f);
        float currentAngle = obj.metadata.value("current_angle", 0.0f);
        bool  wasOpen     = (obj.metadata.value("door_state", "closed") == "open");
        int   thickness   = obj.metadata.value("thickness",         2);
        float hx          = obj.metadata.value("hinge_x", (float)obj.position.x);
        float hy          = obj.metadata.value("hinge_y", (float)obj.position.y);
        float hz          = obj.metadata.value("hinge_z", (float)obj.position.z);
        glm::vec3 hingePos(hx, hy, hz);

        // Re-register the door at its saved state
        if (registerDoor(obj.id, obj.templateName, hingePos, baseRot, openAngle, swingSpeed, thickness)) {
            auto it = m_doors.find(obj.id);
            if (it != m_doors.end()) {
                it->second.currentAngle = currentAngle;
                it->second.targetAngle  = currentAngle;
                it->second.isOpen       = wasOpen;
                it->second.locked       = obj.metadata.value("locked", false);
                it->second.keyItemId    = obj.metadata.value("key_item_id", "");
                it->second.npcAutoOpen  = obj.metadata.value("npc_auto_open", false);
                // Apply restored transform
                if (m_kinematic) {
                    m_kinematic->setTransform(it->second.kineticObjId, computeTransform(it->second));
                    m_kinematic->setBlocksCharacters(it->second.kineticObjId, !wasOpen);
                }
            }
        }
    }
}

// ============================================================================
// Private helpers
// ============================================================================

glm::mat4 DoorManager::computeTransform(const DoorState& door) const {
    // Build the pivot transform:
    //   1. Translate to the world hinge position
    //   2. Apply placement base rotation
    //   3. Apply animated open/close rotation (around Y axis)
    glm::mat4 t = glm::translate(glm::mat4(1.0f), door.worldHingePos);
    t = t * glm::rotate(glm::mat4(1.0f),
                         glm::radians((float)door.baseRotation),
                         glm::vec3(0.0f, 1.0f, 0.0f));
    t = t * glm::rotate(glm::mat4(1.0f),
                         glm::radians(door.currentAngle),
                         glm::vec3(0.0f, 1.0f, 0.0f));
    return t;
}

// Feedback 2026-12-18: a player-opened door emitted nothing, so OnOpen triggers never ran. Every open/close (player
// interact, API, trigger action) reports door_opening/door_closing when it starts and door_opened/door_closed when
// it arrives, with the authored id ("door") and the runtime record id.
void DoorManager::emitDoorEvent(const DoorState& door, const char* event) {
    if (!m_eventSink) return;
    std::string sourceId = door.placedObjectId;
    if (m_placedObjects)
        if (const PlacedObject* obj = m_placedObjects->get(door.placedObjectId))
            sourceId = obj->metadata.value("source_id", door.placedObjectId);
    m_eventSink(event, {{"door", sourceId}, {"placed_object_id", door.placedObjectId}});
}

void DoorManager::onSettle(DoorState& door) {
    if (door.motion == DoorMotion::Slide) {
        door.isOpen = door.progress >= 1.0f;
        setBlocks(door, door.progress <= 0.0f);
        LOG_INFO("DoorManager", "Sliding door '{}' settled {}", door.placedObjectId, door.isOpen ? "OPEN" : "CLOSED");
        // NavGrid over everything the leaves sweep: their current boxes plus the same boxes slid back closed
        glm::vec3 lo, hi;
        if (m_navGrid && doorAabb(door, lo, hi)) {
            const glm::mat3 rot(glm::rotate(glm::mat4(1.0f), glm::radians(float(door.baseRotation)),
                                            glm::vec3(0.0f, 1.0f, 0.0f)));
            glm::vec3 a = lo, b = hi;
            for (const auto& l : door.leaves) {
                const glm::vec3 back = -door.progress * (rot * l.openTranslation);
                a = glm::min(a, lo + back);
                b = glm::max(b, hi + back);
            }
            m_navGrid->rebuildRegion(int(std::floor(a.x)), int(std::floor(a.z)), int(std::ceil(b.x)),
                                     int(std::ceil(b.z)));
        }
        writeSlideMetadata(door);
        emitDoorEvent(door, door.isOpen ? "door_opened" : "door_closed");
        if (m_settleCallback) m_settleCallback(door.placedObjectId, door.isOpen);
        return;
    }
    door.isOpen = (door.currentAngle == door.openAngle);
    if (m_kinematic)
        m_kinematic->setBlocksCharacters(door.kineticObjId, !door.isOpen);

    LOG_INFO_FMT("DoorManager", "Door '" << door.placedObjectId << "' settled "
                 << (door.isOpen ? "OPEN" : "CLOSED"));

    // Granular NavGrid rebuild over the door's world footprint
    if (m_navGrid && m_placedObjects) {
        const auto* obj = m_placedObjects->get(door.placedObjectId);
        if (obj) {
            m_navGrid->rebuildRegion(
                obj->boundingMin.x, obj->boundingMin.z,
                obj->boundingMax.x, obj->boundingMax.z);
        }
    }

    // Persist state
    if (m_placedObjects) {
        auto* obj = const_cast<PlacedObject*>(m_placedObjects->get(door.placedObjectId));
        if (obj) {
            obj->metadata["door_state"]    = door.isOpen ? "open" : "closed";
            obj->metadata["current_angle"] = door.currentAngle;
        }
    }

    emitDoorEvent(door, door.isOpen ? "door_opened" : "door_closed");
    if (m_settleCallback) {
        m_settleCallback(door.placedObjectId, door.isOpen);
    }
}

} // namespace Core
} // namespace Phyxel
