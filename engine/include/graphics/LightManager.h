#pragma once

#include "Light.h"
#include <vector>
#include <algorithm>
#include <string>
#include <unordered_map>
#include <cstdint>

namespace Phyxel {
namespace Graphics {

/// Manages point lights and spot lights. Provides GPU-ready packed buffer for SSBO upload.
class LightManager {
public:
    LightManager() = default;

    // --- Point Lights ---
    // `source` is REQUIRED and comes first, so every creation site must say who it is (I3).
    /// Add a point light. Returns a unique light ID.
    int addPointLight(LightSource source, const PointLight& light);
    /// Add a point light with individual parameters.
    int addPointLight(LightSource source, const glm::vec3& position, const glm::vec3& color = glm::vec3(1.0f),
                      float intensity = 1.0f, float radius = 10.0f, float extent = 0.866f,
                      const glm::vec3& areaHalfExtent = glm::vec3(0.0f));

    // --- Spot Lights ---
    /// Add a spot light. Returns a unique light ID.
    int addSpotLight(LightSource source, const SpotLight& light);
    /// Add a spot light with individual parameters.
    int addSpotLight(LightSource source, const glm::vec3& position, const glm::vec3& direction,
                     const glm::vec3& color = glm::vec3(1.0f),
                     float intensity = 1.0f, float radius = 20.0f,
                     float innerCone = 0.9f, float outerCone = 0.8f);

    // --- Common ---
    /// Remove a light (point or spot) by its ID.
    bool removeLight(int lightId);
    /// Update a point light's properties. Returns false if ID not found or not a point light.
    bool updatePointLight(int lightId, const PointLight& light);
    /// Update a spot light's properties. Returns false if ID not found or not a spot light.
    bool updateSpotLight(int lightId, const SpotLight& light);

    /// Enable or disable a light by ID.
    bool setLightEnabled(int lightId, bool enabled);

    /// Get a point light by ID (returns nullptr if not found).
    const PointLight* getPointLight(int lightId) const;
    /// Get a spot light by ID (returns nullptr if not found).
    const SpotLight* getSpotLight(int lightId) const;

    /// Remove all lights.
    void clear();

    // --- Queries ---
    uint32_t getPointLightCount() const { return static_cast<uint32_t>(pointLights_.size()); }
    uint32_t getSpotLightCount() const { return static_cast<uint32_t>(spotLights_.size()); }
    uint32_t getTotalLightCount() const { return getPointLightCount() + getSpotLightCount(); }

    /// Get all point light IDs.
    std::vector<int> getPointLightIds() const;
    /// Get all spot light IDs.
    std::vector<int> getSpotLightIds() const;

    /// Get copies of all point lights (with id fields populated).
    std::vector<PointLight> getPointLights() const;
    /// Was this light among the ones the last frame uploaded (the viewer's most relevant MAX_POINT_LIGHTS)?
    bool pointUploaded(int id) const { return std::find(uploadedPointIds_.begin(), uploadedPointIds_.end(), id) != uploadedPointIds_.end(); }
    bool spotUploaded(int id) const { return std::find(uploadedSpotIds_.begin(), uploadedSpotIds_.end(), id) != uploadedSpotIds_.end(); }
    /// Get copies of all spot lights (with id fields populated).
    std::vector<SpotLight> getSpotLights() const;

    /// Update just the position of a point light by ID.
    bool updatePointLightPosition(int lightId, const glm::vec3& position);

    /// Remove a point light by its ID.
    bool removePointLight(int lightId) { return removeLight(lightId); }
    /// Remove a spot light by its ID.
    bool removeSpotLight(int lightId) { return removeLight(lightId); }

    // --- GPU Upload ---
    /// Pack all enabled lights into the GPU buffer struct. Call once per frame before upload.
    /// Origin that uploaded light positions are expressed RELATIVE TO.
    ///
    /// ⚠️ This exists because the renderer is camera-relative (docs/CameraRelativeRendering.md):
    /// every position reaching the GPU is (world - camera), and `ubo.cameraPosition` is deliberately
    /// zero. Light positions were being uploaded in ABSOLUTE world space and then subtracted from
    /// camera-relative fragment positions, so every point and spot light was displaced by the
    /// camera's own world position -- correct only near the origin, and increasingly wrong the
    /// further a world extends. Both consumers (voxel.frag and character.frag) work in the relative
    /// space, so relativizing here fixes them together.
    ///
    /// Subtraction happens on the CPU rather than in the shader on purpose: here both operands are
    /// full-range and the result is small, whereas reconstructing an absolute fragment position on
    /// the GPU would do the arithmetic at the worst possible magnitude.
    void setViewerWorld(const glm::vec3& viewerWorld);

    const LightBufferGPU& getGPUData();

    /// Returns true if any lights have changed since the last getGPUData() call.
    bool isDirty() const { return dirty_; }
    /// P3b: also upload the next MAX_EXTRA_POINT_LIGHTS most relevant point lights (for receivers
    /// that walk a tile's light list). Off: exactly the first MAX_POINT_LIGHTS, as before.
    /// How many point lights past the 32 slots are uploaded for tile-walking receivers (0 to MAX_EXTRA_POINT_LIGHTS).
    void setExtraBudget(int count) {
        count = count < 0 ? 0 : (count > static_cast<int>(MAX_EXTRA_POINT_LIGHTS) ? static_cast<int>(MAX_EXTRA_POINT_LIGHTS) : count);
        if (count != extraBudget_) { extraBudget_ = count; dirty_ = true; }
    }

    /// game.json render.maxPointLights: upload at most this many point lights per frame (0 to MAX_POINT_LIGHTS; default
    /// MAX_POINT_LIGHTS). Every registered light stays registered and is still ranked by relevance each frame, so the
    /// budget follows the viewer room to room; it only bounds the per-fragment light loop. Below MAX_POINT_LIGHTS the
    /// tile-walking extras are off too (the budget is a cap on what is uploaded, whatever reads it).
    void setPointBudget(int count) {
        count = count < 0 ? 0 : (count > static_cast<int>(MAX_POINT_LIGHTS) ? static_cast<int>(MAX_POINT_LIGHTS) : count);
        // A new budget re-selects from scratch (no slot left above it, no fade from the old set).
        if (count != pointBudget_) { pointBudget_ = count; pointSelectionSlots_.clear(); dirty_ = true; }
    }
    int pointBudget() const { return pointBudget_; }

    /// How many ENABLED point lights exist beyond the upload budget this frame. 0 means every light
    /// in the world is being uploaded. Non-zero is not an error — it is the budget doing its job —
    /// but it is the number to watch when a scene looks under-lit.
    size_t droppedPointLights() const;
    size_t storedPointLights() const { return pointLights_.size(); }
    size_t storedSpotLights() const { return spotLights_.size(); }

    /// Light census for GET /api/debug/light_stats (docs/PerfProgram2026-09.md, I3). "Uploaded"
    /// refers to the set chosen by the most recent getGPUData().
    struct Census {
        size_t registeredPoint = 0, registeredSpot = 0;
        size_t enabledPoint = 0, enabledSpot = 0;
        size_t uploadedPoint = 0, uploadedSpot = 0;
        size_t groupedAreaPoint = 0, groupedAreaPointUploaded = 0;
        size_t noShadowPoint = 0, noShadowPointUploaded = 0;   // PointLight::castsShadows == false
        size_t droppedPoint = 0, droppedSpot = 0;          // enabled but not uploaded (over budget)
        size_t uniquePositionsUploaded = 0;                // point + spot, positions equal within 1e-3 u
        size_t uniquePositionsRegistered = 0;
        size_t pointTransitionsActive = 0;                 // fading point-light slots
        uint64_t pointSelectionChurn = 0;                  // replacements started since clear
        float minimumUploadedPointGain = 1.0f;
        size_t bySource[static_cast<size_t>(LightSource::Count)] = {};          // registered
        size_t bySourceUploaded[static_cast<size_t>(LightSource::Count)] = {};
        // Point-light radius histogram in world units: [0,2) [2,4) [4,6) [6,8) [8,10) [10,15) [15,inf)
        static constexpr size_t kRadiusBins = 7;
        size_t radiusHist[kRadiusBins] = {};
        double lastSelectMs = 0.0;       // CPU time of the last getGPUData() that re-selected
        uint64_t selections = 0;         // how many times getGPUData() re-selected (dirty frames)
    };
    Census census() const;
    static constexpr float kRadiusBinEdges[Census::kRadiusBins - 1] = {2.f, 4.f, 6.f, 8.f, 10.f, 15.f};

private:
    /// Purely a leak tripwire. Storage is unbounded by design (U3.1); this only warns once if the
    /// count reaches a level that suggests something is registering lights and never removing them.
    static constexpr size_t kStorageWarnThreshold = 4096;
    // The source lives on the ENTRY, not the light struct: updatePointLight/updateSpotLight replace
    // the whole struct, which would silently reset a field stored there.
    struct PointLightEntry {
        int id;
        PointLight light;
        LightSource source = LightSource::Api;
    };
    float rankOf(const PointLightEntry& e) const;   // relevance + actor-light priority; lower ranks first
    struct SpotLightEntry {
        int id;
        SpotLight light;
        LightSource source = LightSource::Api;
    };
    struct PointSelectionSlot {
        int id = -1;
        float gain = 1.0f;
        bool outgoing = false;
    };

    std::vector<PointLightEntry> pointLights_;
    std::vector<SpotLightEntry> spotLights_;
    int nextId_ = 1;
    glm::vec3 viewerWorld_{0.0f};   ///< see setViewerWorld
    bool dirty_ = true;
    int extraBudget_ = 0;
    int pointBudget_ = static_cast<int>(MAX_POINT_LIGHTS);
    bool warnedPointStorage_ = false;
    bool warnedSpotStorage_ = false;
    LightBufferGPU gpuBuffer_;
    std::vector<int> uploadedPointIds_;   ///< ids chosen by the last getGPUData (census)
    std::vector<int> uploadedSpotIds_;
    std::vector<PointSelectionSlot> pointSelectionSlots_;
    uint64_t pointSelectionChurn_ = 0;
    double lastSelectMs_ = 0.0;
    uint64_t selections_ = 0;

    // A current slot wins ties against a newcomer until the newcomer is at
    // least this much more relevant. Replacements fade in small batches so a
    // camera move cannot switch the whole lighting solution in one frame.
    static constexpr float kPointSelectionHysteresis = 1.0f;
    static constexpr float kPointSelectionFadeSeconds = 0.20f;
    static constexpr float kSelectionStepSeconds = 1.0f / 60.0f;
    static constexpr size_t kMaxConcurrentPointTransitions = 4;

    /// Distance from the viewer to a light's sphere of influence (negative = viewer inside it).
    /// Lower is more relevant. See getGPUData for why radius is subtracted.
    float relevance(const glm::vec3& position, float radius) const;

    // Helper to find entries by ID
    PointLightEntry* findPointLight(int id);
    const PointLightEntry* findPointLight(int id) const;
    SpotLightEntry* findSpotLight(int id);
    const SpotLightEntry* findSpotLight(int id) const;
};

} // namespace Graphics
} // namespace Phyxel
