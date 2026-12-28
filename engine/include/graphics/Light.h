#pragma once

#include <glm/glm.hpp>
#include <cstdint>
#include <string>

namespace Phyxel {
namespace Graphics {

/// Maximum number of point lights supported simultaneously
static constexpr uint32_t MAX_POINT_LIGHTS = 32;
/// Maximum number of spot lights supported simultaneously
static constexpr uint32_t MAX_SPOT_LIGHTS = 16;
static constexpr uint32_t MAX_POINT_LIGHT_LOBES = 4;
/// Point lights uploaded BEYOND the first MAX_POINT_LIGHTS when the tiled light lists are on
/// (LookQualityPlan P3b): only voxel.frag reads them, and only through its tile's bits, so the cost
/// of a light is paid where it reaches. Every other receiver keeps the first MAX_POINT_LIGHTS.
static constexpr uint32_t MAX_EXTRA_POINT_LIGHTS = 64;

/// Who registered a light. Required when a light is added (LightManager::addPointLight /
/// addSpotLight take it as their FIRST parameter, with no default), so an untagged creation site
/// does not compile. CPU-only: it is never uploaded, and PointLightGPU/SpotLightGPU are unchanged.
/// Feeds GET /api/debug/light_stats by_source (docs/PerfProgram2026-09.md, I3).
enum class LightSource : uint8_t {
    EmissiveVoxel = 0,  ///< emissive/burning voxels, registered by the chunk emitter reconcile
    Fixture,            ///< structure-generation fixtures (StructureForge place_lights)
    ItemEffect,         ///< declarative item effects (torch flame, hearth fire, auras)
    Vfx,                ///< transient VFX lights (projectiles, beams, fields, bursts)
    Api,                ///< HTTP/MCP add_point_light / add_spot_light, and tests
    Editor,             ///< the editor's lighting panel
    Flora,              ///< glowing plants: <= glow.maxLights per PLANT, stable ids (docs/TreeSystemPlan.md §3.12)
    Scene,              ///< authored game.json "lights" (Graphics::SceneLights), replaced on reload
    Count
};

inline const char* lightSourceName(LightSource s) {
    switch (s) {
        case LightSource::EmissiveVoxel: return "emissive_voxel";
        case LightSource::Fixture: return "fixture";
        case LightSource::ItemEffect: return "item_effect";
        case LightSource::Vfx: return "vfx";
        case LightSource::Api: return "api";
        case LightSource::Editor: return "editor";
        case LightSource::Flora: return "flora";
        case LightSource::Scene: return "scene";
        default: return "invalid";
    }
}

struct PointLight {
    int id = -1;  // Assigned by LightManager
    glm::vec3 position = glm::vec3(0.0f);
    glm::vec3 color = glm::vec3(1.0f);
    float intensity = 1.0f;
    float radius = 10.0f;
    /// G-157: the half-extent of the EMITTER'S OWN BODY, in world units -- the bounding-sphere
    /// radius of the emissive voxels this light was merged from. The shadow march excludes at
    /// most this much solid around the light so an emissive voxel does not shadow itself, and
    /// NO MORE, so a sconce mounted flush on a wall can no longer exclude the wall as well.
    /// The default is half a cube's diagonal: the largest single emissive voxel there is.
    float extent = 0.866f;
    /// Optional axis-aligned emitting surface around position. A zero vector is
    /// the historical point light. Grouped voxel strips use the closest point on
    /// this box, preserving continuous illumination with one selected light and
    /// one visibility trace instead of one light per parent cube.
    glm::vec3 areaHalfExtent = glm::vec3(0.0f);
    uint32_t lobeCount = 0;
    glm::vec3 lobeCenterOffset[MAX_POINT_LIGHT_LOBES]{};
    glm::vec3 lobeHalfExtent[MAX_POINT_LIGHT_LOBES]{};
    bool enabled = true;
    /// false = no per-fragment visibility trace for this light (it reaches through walls, costs no march).
    /// Uploaded as a NEGATIVE extentAndPad.x; phxLightVisibility returns 1 for a negative extent.
    bool castsShadows = true;
    std::string name;   ///< CPU-only: an authored scene light's stable id (empty for engine-made lights)
};

struct SpotLight {
    int id = -1;  // Assigned by LightManager
    /// See PointLight::extent. Spot lights carry it in outerConeAndPadding.y, which was padding.
    float extent = 0.866f;
    glm::vec3 position = glm::vec3(0.0f);
    glm::vec3 direction = glm::vec3(0.0f, -1.0f, 0.0f);
    glm::vec3 color = glm::vec3(1.0f);
    float intensity = 1.0f;
    float radius = 20.0f;
    float innerCone = 0.9f;   // cos(~25 degrees)
    float outerCone = 0.8f;   // cos(~37 degrees)
    bool enabled = true;
    std::string name;   ///< CPU-only: an authored scene light's stable id (empty for engine-made lights)
};

/// GPU-packed point light for SSBO upload (std430 layout compatible)
/// 48 bytes. MUST match the PointLightGPU declared in every shader that reads the light buffer:
/// voxel.frag, character.frag, foliage.frag, grass.frag, mirror_voxel.frag,
/// transparent_voxel.frag and gi_probe.comp. A mismatch reads garbage, it does not fail to link.
struct alignas(16) PointLightGPU {
    glm::vec4 positionAndRadius;     // xyz = position, w = radius
    glm::vec4 colorAndIntensity;     // xyz = color, w = intensity
    glm::vec4 extentAndPad;          // x = local emitter extent; yzw = grouped area half-extent
    glm::vec4 lobeCenterOffset[MAX_POINT_LIGHT_LOBES];
    glm::vec4 lobeHalfExtent[MAX_POINT_LIGHT_LOBES]; // [0].w = active lobe count
};

/// GPU-packed spot light for SSBO upload (std430 layout compatible)
struct alignas(16) SpotLightGPU {
    glm::vec4 positionAndRadius;     // xyz = position, w = radius
    glm::vec4 directionAndInnerCone; // xyz = direction, w = innerCone
    glm::vec4 colorAndIntensity;     // xyz = color, w = intensity
    glm::vec4 outerConeAndPadding;   // x = outerCone, y = emitter half-extent (G-157), zw = pad
};

/// GPU light buffer layout matching the SSBO in shaders (std430)
struct LightBufferGPU {
    uint32_t numPointLights = 0;
    uint32_t numSpotLights = 0;
    uint32_t numExtraPointLights = 0;   // was padding: the receivers that do not read the extras ignore it
    uint32_t _pad1 = 0;
    PointLightGPU pointLights[MAX_POINT_LIGHTS];
    SpotLightGPU spotLights[MAX_SPOT_LIGHTS];
    PointLightGPU extraPointLights[MAX_EXTRA_POINT_LIGHTS];   // appended: the layout before it is unchanged
};

} // namespace Graphics
} // namespace Phyxel
