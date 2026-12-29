#include "graphics/LightManager.h"
#include "utils/Logger.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <unordered_map>
#include <unordered_set>

namespace Phyxel {
namespace Graphics {

namespace {
// Tie-break for equal relevance at the upload cap (L1, docs/PerfProgram2026-09.md): WORLD POSITION
// first, id last. Ids are handed out in registration order, and emissive lights are (re)registered
// by walking the chunk list, so an id tie-break made WHICH light was dropped at the cap depend on
// chunk iteration order, a chunk-coupled appearance. Position is a pure function of the world, and
// just as stable frame to frame. The id only separates lights at the identical position.
bool tieLess(const glm::vec3& pa, int ida, const glm::vec3& pb, int idb) {
    if (pa.x != pb.x) return pa.x < pb.x;
    if (pa.y != pb.y) return pa.y < pb.y;
    if (pa.z != pb.z) return pa.z < pb.z;
    return ida < idb;
}
}  // namespace


// --- Point Lights ---

int LightManager::addPointLight(LightSource source, const PointLight& light) {
    // U3.1 — MAX_POINT_LIGHTS is an UPLOAD budget, not a storage limit.
    //
    // This used to refuse outright at 32 and return -1, with no distance culling, no priority and
    // no eviction: the first 32 lights ever REGISTERED won permanently, wherever they were in the
    // world. A torch in the player's hand contributed nothing if 32 lights had been created
    // anywhere first, and StructureForge logged "place_lights: light capacity reached" while whole
    // districts of a city stayed dark. Storage is now unbounded and getGPUData() selects the
    // MAX_POINT_LIGHTS most relevant lights for the viewer each frame.
    if (pointLights_.size() >= kStorageWarnThreshold && !warnedPointStorage_) {
        warnedPointStorage_ = true;
        LOG_WARN("LightManager", "{} point lights registered — this is a leak-detection warning, "
                                 "not a cap; uploads are still limited to {}",
                 pointLights_.size(), MAX_POINT_LIGHTS);
    }
    int id = nextId_++;
    pointLights_.push_back({id, light, source});
    dirty_ = true;
    LOG_DEBUG("LightManager", "Added point light id={} at ({:.1f}, {:.1f}, {:.1f})",
              id, light.position.x, light.position.y, light.position.z);
    return id;
}

int LightManager::addPointLight(LightSource source, const glm::vec3& position, const glm::vec3& color,
                                float intensity, float radius, float extent, const glm::vec3& areaHalfExtent) {
    PointLight light;
    light.position = position;
    light.color = color;
    light.intensity = intensity;
    light.radius = radius;
    light.extent = extent;
    light.areaHalfExtent = glm::max(areaHalfExtent, glm::vec3(0.0f));
    return addPointLight(source, light);
}

// --- Spot Lights ---

int LightManager::addSpotLight(LightSource source, const SpotLight& light) {
    // U3.1: same as point lights — the cap is an upload budget, not a storage limit.
    if (spotLights_.size() >= kStorageWarnThreshold && !warnedSpotStorage_) {
        warnedSpotStorage_ = true;
        LOG_WARN("LightManager", "{} spot lights registered — leak-detection warning, not a cap; "
                                 "uploads are still limited to {}",
                 spotLights_.size(), MAX_SPOT_LIGHTS);
    }
    int id = nextId_++;
    spotLights_.push_back({id, light, source});
    dirty_ = true;
    LOG_DEBUG("LightManager", "Added spot light id={} at ({:.1f}, {:.1f}, {:.1f})",
              id, light.position.x, light.position.y, light.position.z);
    return id;
}

int LightManager::addSpotLight(LightSource source, const glm::vec3& position, const glm::vec3& direction,
                               const glm::vec3& color, float intensity, float radius,
                               float innerCone, float outerCone) {
    SpotLight light;
    light.position = position;
    light.direction = glm::normalize(direction);
    light.color = color;
    light.intensity = intensity;
    light.radius = radius;
    light.innerCone = innerCone;
    light.outerCone = outerCone;
    return addSpotLight(source, light);
}

// --- Common ---

bool LightManager::removeLight(int lightId) {
    // Try point lights first
    auto pit = std::find_if(pointLights_.begin(), pointLights_.end(),
                            [lightId](const PointLightEntry& e) { return e.id == lightId; });
    if (pit != pointLights_.end()) {
        pointLights_.erase(pit);
        dirty_ = true;
        LOG_DEBUG("LightManager", "Removed point light id={}", lightId);
        return true;
    }
    // Try spot lights
    auto sit = std::find_if(spotLights_.begin(), spotLights_.end(),
                            [lightId](const SpotLightEntry& e) { return e.id == lightId; });
    if (sit != spotLights_.end()) {
        spotLights_.erase(sit);
        dirty_ = true;
        LOG_DEBUG("LightManager", "Removed spot light id={}", lightId);
        return true;
    }
    return false;
}

bool LightManager::updatePointLight(int lightId, const PointLight& light) {
    auto* entry = findPointLight(lightId);
    if (!entry) return false;
    entry->light = light;
    dirty_ = true;
    return true;
}

bool LightManager::updateSpotLight(int lightId, const SpotLight& light) {
    auto* entry = findSpotLight(lightId);
    if (!entry) return false;
    entry->light = light;
    dirty_ = true;
    return true;
}

bool LightManager::updatePointLightPosition(int lightId, const glm::vec3& position) {
    auto* entry = findPointLight(lightId);
    if (!entry) return false;
    entry->light.position = position;
    dirty_ = true;
    return true;
}

bool LightManager::setLightEnabled(int lightId, bool enabled) {
    if (auto* pl = findPointLight(lightId)) {
        pl->light.enabled = enabled;
        dirty_ = true;
        return true;
    }
    if (auto* sl = findSpotLight(lightId)) {
        sl->light.enabled = enabled;
        dirty_ = true;
        return true;
    }
    return false;
}

const PointLight* LightManager::getPointLight(int lightId) const {
    const auto* entry = findPointLight(lightId);
    return entry ? &entry->light : nullptr;
}

const SpotLight* LightManager::getSpotLight(int lightId) const {
    const auto* entry = findSpotLight(lightId);
    return entry ? &entry->light : nullptr;
}

void LightManager::clear() {
    pointLights_.clear();
    spotLights_.clear();
    pointSelectionSlots_.clear();
    uploadedPointIds_.clear();
    uploadedSpotIds_.clear();
    pointSelectionChurn_ = 0;
    dirty_ = true;
}

std::vector<int> LightManager::getPointLightIds() const {
    std::vector<int> ids;
    ids.reserve(pointLights_.size());
    for (const auto& e : pointLights_) ids.push_back(e.id);
    return ids;
}

std::vector<int> LightManager::getSpotLightIds() const {
    std::vector<int> ids;
    ids.reserve(spotLights_.size());
    for (const auto& e : spotLights_) ids.push_back(e.id);
    return ids;
}

std::vector<PointLight> LightManager::getPointLights() const {
    std::vector<PointLight> result;
    result.reserve(pointLights_.size());
    for (const auto& e : pointLights_) {
        PointLight pl = e.light;
        pl.id = e.id;
        result.push_back(pl);
    }
    return result;
}

std::vector<SpotLight> LightManager::getSpotLights() const {
    std::vector<SpotLight> result;
    result.reserve(spotLights_.size());
    for (const auto& e : spotLights_) {
        SpotLight sl = e.light;
        sl.id = e.id;
        result.push_back(sl);
    }
    return result;
}

// --- GPU Upload ---

void LightManager::setViewerWorld(const glm::vec3& viewerWorld) {
    // The packed buffer is cached on dirty_, and it is expressed relative to this origin -- so a
    // moved camera invalidates it just as surely as a moved light does. Missing this would cache
    // positions against a stale origin and the lights would lag the camera.
    if (viewerWorld != viewerWorld_) {
        viewerWorld_ = viewerWorld;
        dirty_ = true;
    }
}

// Actor lights (a held item's effects, VFX) light the few metres around a character the camera is looking at; ranked by
// "distance minus radius" alone they lost every slot to large grouped area lights the viewer stands inside (feedback
// 2026-12-29 EndarSpire2: a held energy blade's four lights enabled, 0 uploaded, 32 slots all white area lights). One
// that reaches within kActorLightReach of the viewer ranks ahead of every ordinary light.
static constexpr float kActorLightReach = 8.0f;
static constexpr float kActorLightPriority = 1.0e4f;

float LightManager::rankOf(const PointLightEntry& e) const {
    float r = relevance(e.light.position, e.light.radius);
    if ((e.source == LightSource::ItemEffect || e.source == LightSource::Vfx) && r < kActorLightReach)
        r -= kActorLightPriority;
    return r;
}

float LightManager::relevance(const glm::vec3& position, float radius) const {
    // Distance from the viewer to the light's SPHERE OF INFLUENCE, not to the light itself.
    // Subtracting the radius is what stops a small torch two metres away from losing its slot to a
    // large hearth ten metres away: what matters is whether the light can reach the viewer's
    // surroundings at all. Negative means the viewer is inside the light's radius.
    // Lower is more relevant.
    return glm::length(position - viewerWorld_) - radius;
}

const LightBufferGPU& LightManager::getGPUData() {
    if (!dirty_) return gpuBuffer_;

    const auto selectStart = std::chrono::steady_clock::now();
    gpuBuffer_ = {};
    uploadedPointIds_.clear();
    uploadedSpotIds_.clear();

    // U3.1 — SELECT the most relevant lights rather than taking the first N registered.
    //
    // Selection is by relevance to the VIEWER. That is an approximation: the correct question is
    // "does this light affect anything visible", which would need the light's sphere tested against
    // the view frustum. Viewer-relative is the standard cheap stand-in and it fixes the case that
    // actually bites — a light beside the player never being uploaded.
    //
    // partial_sort, not a full sort: only the first N matter and light counts can now be large.
    // KES-F08: bias resident slots by a world-space hysteresis margin. A
    // genuinely better newcomer still wins, but a tiny camera nudge cannot
    // make two cap-boundary fixtures chatter back and forth.
    std::unordered_set<int> retainedIds;
    for (const auto& slot : pointSelectionSlots_)
        if (!slot.outgoing) retainedIds.insert(slot.id);

    std::vector<const PointLightEntry*> rankedPoints;
    rankedPoints.reserve(pointLights_.size());
    for (const auto& e : pointLights_)
        if (e.light.enabled) rankedPoints.push_back(&e);
    const size_t budget = static_cast<size_t>(pointBudget_);
    const bool extrasOn = extraBudget_ && budget == MAX_POINT_LIGHTS;   // a lowered budget caps the extras too
    const size_t desiredCount = std::min<size_t>(rankedPoints.size(), budget);
    // P3b: with the extra budget on, rank far enough to fill it too (the first desiredCount are the same).
    const size_t rankCount = std::min<size_t>(rankedPoints.size(), budget + (extrasOn ? MAX_EXTRA_POINT_LIGHTS + MAX_POINT_LIGHTS : 0));
    std::partial_sort(
        rankedPoints.begin(), rankedPoints.begin() + rankCount, rankedPoints.end(),
        [this, &retainedIds](const PointLightEntry* a, const PointLightEntry* b) {
            const float ra = rankOf(*a) - (retainedIds.count(a->id) ? kPointSelectionHysteresis : 0.0f);
            const float rb = rankOf(*b) - (retainedIds.count(b->id) ? kPointSelectionHysteresis : 0.0f);
            return (ra != rb) ? (ra < rb)
                              : tieLess(a->light.position, a->id, b->light.position, b->id);
        });
    const std::vector<const PointLightEntry*> rankedForExtras(rankedPoints.begin(), rankedPoints.begin() + rankCount);
    rankedPoints.resize(desiredCount);
    std::unordered_set<int> desiredIds;
    for (const auto* e : rankedPoints) desiredIds.insert(e->id);

    // A removed or disabled source has nothing left to fade, so release that
    // slot immediately. Ordinary relevance changes use the envelope below.
    pointSelectionSlots_.erase(
        std::remove_if(pointSelectionSlots_.begin(), pointSelectionSlots_.end(),
            [this](const PointSelectionSlot& slot) {
                const auto* entry = findPointLight(slot.id);
                return !entry || !entry->light.enabled;
            }),
        pointSelectionSlots_.end());

    if (pointSelectionSlots_.empty()) {
        // The initial lighting solution is not a transition; boot at full
        // strength rather than fading the whole scene up from black.
        for (const auto* e : rankedPoints)
            pointSelectionSlots_.push_back({e->id, 1.0f, false});
    } else {
        for (auto& slot : pointSelectionSlots_)
            if (desiredIds.count(slot.id)) slot.outgoing = false;

        size_t outgoingCount = static_cast<size_t>(std::count_if(
            pointSelectionSlots_.begin(), pointSelectionSlots_.end(),
            [](const PointSelectionSlot& slot) { return slot.outgoing; }));
        std::vector<PointSelectionSlot*> unwanted;
        for (auto& slot : pointSelectionSlots_)
            if (!slot.outgoing && !desiredIds.count(slot.id)) unwanted.push_back(&slot);
        std::sort(unwanted.begin(), unwanted.end(), [this](const auto* a, const auto* b) {
            const auto* ea = findPointLight(a->id);
            const auto* eb = findPointLight(b->id);
            const float ra = ea ? rankOf(*ea) : 1.0e30f;
            const float rb = eb ? rankOf(*eb) : 1.0e30f;
            return (ra != rb) ? (ra > rb) : (a->id > b->id);
        });
        const size_t canStart = kMaxConcurrentPointTransitions > outgoingCount
                              ? kMaxConcurrentPointTransitions - outgoingCount : 0;
        for (size_t i = 0; i < std::min(canStart, unwanted.size()); ++i) {
            unwanted[i]->outgoing = true;
            ++pointSelectionChurn_;
        }

        const float gainStep = kSelectionStepSeconds / kPointSelectionFadeSeconds;
        for (auto& slot : pointSelectionSlots_) {
            if (slot.outgoing) slot.gain = std::max(0.0f, slot.gain - gainStep);
            else slot.gain = std::min(1.0f, slot.gain + gainStep);
        }
        pointSelectionSlots_.erase(
            std::remove_if(pointSelectionSlots_.begin(), pointSelectionSlots_.end(),
                [](const PointSelectionSlot& slot) {
                    return slot.outgoing && slot.gain <= 0.0f;
                }),
            pointSelectionSlots_.end());

        std::unordered_set<int> occupied;
        for (const auto& slot : pointSelectionSlots_) occupied.insert(slot.id);
        for (const auto* e : rankedPoints) {
            if (pointSelectionSlots_.size() >= budget) break;
            if (occupied.insert(e->id).second)
                pointSelectionSlots_.push_back({e->id, gainStep, false});
        }
    }

    uint32_t pi = 0;
    bool pointTransitionsActive = false;
    for (const auto& slot : pointSelectionSlots_) {
        const PointLightEntry* e = findPointLight(slot.id);
        if (!e || !e->light.enabled || pi >= budget) continue;
        auto& gpu = gpuBuffer_.pointLights[pi];
        gpu.positionAndRadius = glm::vec4(e->light.position - viewerWorld_, e->light.radius);
        gpu.colorAndIntensity = glm::vec4(e->light.color, e->light.intensity * slot.gain);
        gpu.extentAndPad      = glm::vec4(e->light.castsShadows ? std::max(e->light.extent, 0.0f)
                                                               : -std::max(e->light.extent, 1.0e-3f),
                                          e->light.areaHalfExtent);
        for (uint32_t li = 0; li < MAX_POINT_LIGHT_LOBES; ++li) {
            gpu.lobeCenterOffset[li] = glm::vec4(e->light.lobeCenterOffset[li], 0.0f);
            gpu.lobeHalfExtent[li] = glm::vec4(e->light.lobeHalfExtent[li],
                                                li == 0 ? float(e->light.lobeCount) : 0.0f);
        }
        uploadedPointIds_.push_back(e->id);
        pointTransitionsActive |= slot.outgoing || slot.gain < 1.0f;
        ++pi;
    }
    gpuBuffer_.numPointLights = pi;

    // P3b: the extras are the next most relevant lights that hold no slot above. No fade envelope:
    // they are the least relevant lights uploaded, and only tile-walking receivers see them.
    uint32_t xi = 0;
    if (extrasOn) {
        const std::unordered_set<int> inSlots(uploadedPointIds_.begin(), uploadedPointIds_.end());
        for (const PointLightEntry* e : rankedForExtras) {
            if (xi >= static_cast<uint32_t>(extraBudget_)) break;
            if (inSlots.count(e->id)) continue;
            auto& gpu = gpuBuffer_.extraPointLights[xi];
            gpu.positionAndRadius = glm::vec4(e->light.position - viewerWorld_, e->light.radius);
            gpu.colorAndIntensity = glm::vec4(e->light.color, e->light.intensity);
            gpu.extentAndPad      = glm::vec4(e->light.extent, e->light.areaHalfExtent);
            for (uint32_t li = 0; li < MAX_POINT_LIGHT_LOBES; ++li) {
                gpu.lobeCenterOffset[li] = glm::vec4(e->light.lobeCenterOffset[li], 0.0f);
                gpu.lobeHalfExtent[li] = glm::vec4(e->light.lobeHalfExtent[li], li == 0 ? float(e->light.lobeCount) : 0.0f);
            }
            ++xi;
        }
    }
    gpuBuffer_.numExtraPointLights = xi;

    std::vector<const SpotLightEntry*> liveSpots;
    liveSpots.reserve(spotLights_.size());
    for (const auto& e : spotLights_) if (e.light.enabled) liveSpots.push_back(&e);
    const size_t takeSpots = std::min<size_t>(liveSpots.size(), MAX_SPOT_LIGHTS);
    std::partial_sort(liveSpots.begin(), liveSpots.begin() + takeSpots, liveSpots.end(),
                      [this](const SpotLightEntry* a, const SpotLightEntry* b) {
                          const float ra = relevance(a->light.position, a->light.radius);
                          const float rb = relevance(b->light.position, b->light.radius);
                          return (ra != rb) ? (ra < rb) : tieLess(a->light.position, a->id, b->light.position, b->id);
                      });
    liveSpots.resize(takeSpots);

    uint32_t si = 0;
    for (const SpotLightEntry* e : liveSpots) {
        auto& gpu = gpuBuffer_.spotLights[si];
        gpu.positionAndRadius = glm::vec4(e->light.position - viewerWorld_, e->light.radius);
        gpu.directionAndInnerCone = glm::vec4(e->light.direction, e->light.innerCone);
        gpu.colorAndIntensity = glm::vec4(e->light.color, e->light.intensity);
        gpu.outerConeAndPadding = glm::vec4(e->light.outerCone, e->light.extent, 0.0f, 0.0f);
        uploadedSpotIds_.push_back(e->id);
        si++;
    }
    gpuBuffer_.numSpotLights = si;

    // Continue advancing envelopes on subsequent frames even if neither the
    // viewer nor a source changed. Once every slot is settled, normal caching
    // resumes.
    dirty_ = pointTransitionsActive;
    lastSelectMs_ = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - selectStart).count();
    ++selections_;
    return gpuBuffer_;
}

LightManager::Census LightManager::census() const {
    Census c;
    c.registeredPoint = pointLights_.size();
    c.registeredSpot = spotLights_.size();
    c.uploadedPoint = uploadedPointIds_.size();
    c.uploadedSpot = uploadedSpotIds_.size();
    c.lastSelectMs = lastSelectMs_;
    c.selections = selections_;
    c.pointSelectionChurn = pointSelectionChurn_;
    for (const auto& slot : pointSelectionSlots_) {
        if (slot.outgoing || slot.gain < 1.0f) ++c.pointTransitionsActive;
        c.minimumUploadedPointGain = std::min(c.minimumUploadedPointGain, slot.gain);
    }

    // Positions are keyed on a 1e-3 u lattice: emissive lights sit exactly on cell centres, so the
    // tolerance only has to absorb float noise from other sources.
    auto posKey = [](const glm::vec3& p) {
        return std::to_string(static_cast<long long>(std::llround(p.x * 1000.0))) + "," +
               std::to_string(static_cast<long long>(std::llround(p.y * 1000.0))) + "," +
               std::to_string(static_cast<long long>(std::llround(p.z * 1000.0)));
    };
    std::unordered_map<std::string, int> registeredPositions, uploadedPositions;

    for (const auto& e : pointLights_) {
        ++c.bySource[static_cast<size_t>(e.source)];
        if (glm::any(glm::greaterThan(e.light.areaHalfExtent, glm::vec3(0.0f)))) ++c.groupedAreaPoint;
        if (e.light.enabled) ++c.enabledPoint;
        if (!e.light.castsShadows) ++c.noShadowPoint;
        registeredPositions[posKey(e.light.position)]++;
        size_t bin = 0;
        while (bin < Census::kRadiusBins - 1 && e.light.radius >= kRadiusBinEdges[bin]) ++bin;
        ++c.radiusHist[bin];
    }
    for (const auto& e : spotLights_) {
        ++c.bySource[static_cast<size_t>(e.source)];
        if (e.light.enabled) ++c.enabledSpot;
        registeredPositions[posKey(e.light.position)]++;
    }
    for (int id : uploadedPointIds_) {
        if (const auto* e = findPointLight(id)) {
            ++c.bySourceUploaded[static_cast<size_t>(e->source)];
            if (glm::any(glm::greaterThan(e->light.areaHalfExtent, glm::vec3(0.0f))))
                ++c.groupedAreaPointUploaded;
            if (!e->light.castsShadows) ++c.noShadowPointUploaded;
            uploadedPositions[posKey(e->light.position)]++;
        }
    }
    for (int id : uploadedSpotIds_) {
        if (const auto* e = findSpotLight(id)) {
            ++c.bySourceUploaded[static_cast<size_t>(e->source)];
            uploadedPositions[posKey(e->light.position)]++;
        }
    }
    c.uniquePositionsRegistered = registeredPositions.size();
    c.uniquePositionsUploaded = uploadedPositions.size();
    c.droppedPoint = c.enabledPoint > c.uploadedPoint ? c.enabledPoint - c.uploadedPoint : 0;
    c.droppedSpot = c.enabledSpot > c.uploadedSpot ? c.enabledSpot - c.uploadedSpot : 0;
    return c;
}

size_t LightManager::droppedPointLights() const {
    size_t live = 0;
    for (const auto& e : pointLights_) if (e.light.enabled) ++live;
    const size_t budget = static_cast<size_t>(pointBudget_);
    return live > budget ? live - budget : 0;
}

// --- Helpers ---

LightManager::PointLightEntry* LightManager::findPointLight(int id) {
    auto it = std::find_if(pointLights_.begin(), pointLights_.end(),
                           [id](const PointLightEntry& e) { return e.id == id; });
    return it != pointLights_.end() ? &(*it) : nullptr;
}

const LightManager::PointLightEntry* LightManager::findPointLight(int id) const {
    auto it = std::find_if(pointLights_.begin(), pointLights_.end(),
                           [id](const PointLightEntry& e) { return e.id == id; });
    return it != pointLights_.end() ? &(*it) : nullptr;
}

LightManager::SpotLightEntry* LightManager::findSpotLight(int id) {
    auto it = std::find_if(spotLights_.begin(), spotLights_.end(),
                           [id](const SpotLightEntry& e) { return e.id == id; });
    return it != spotLights_.end() ? &(*it) : nullptr;
}

const LightManager::SpotLightEntry* LightManager::findSpotLight(int id) const {
    auto it = std::find_if(spotLights_.begin(), spotLights_.end(),
                           [id](const SpotLightEntry& e) { return e.id == id; });
    return it != spotLights_.end() ? &(*it) : nullptr;
}

} // namespace Graphics
} // namespace Phyxel
