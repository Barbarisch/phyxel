#pragma once

#include "core/voxfound/EmissiveLights.h"
#include "core/voxfound/StorageLab.h"
#include <map>
#include <utility>
#include "core/Types.h"
#include "core/LodService.h"
#include "core/WorldConstants.h"
#include "utils/Frustum.h"
#include "graphics/LightManager.h"
#include "graphics/TierRanges.h"
#include "utils/CpuTimingRecorder.h"
#include "graphics/DayNightCycle.h"
#include "graphics/CelestialBody.h"
#include "graphics/WindSystem.h"
#include "core/WeatherSystem.h"
#include "utils/PerformanceMonitor.h"
#include "utils/PerformanceProfiler.h"
#include "utils/GpuProfiler.h"
#include "scene/Entity.h"
#include "ui/HudDataContext.h"
#include "graphics/GiProbeField.h"   // M5.1
#include "graphics/TreeLodMeshRegistry.h"
#include "graphics/TreeLodRenderPipeline.h"
#include "graphics/FarTerrainRenderPipeline.h"   // TileDraw (far-cascade caster cache)
#include "graphics/VoxelLightOccupancyGpu.h"     // M1b: sub-voxel occupancy on the GPU
#include "core/voxfound/Preview.h"           // F2.2 1/8 m face preview
#include "core/voxfound/PortalVisibility.h"  // authored sub-chunk room/portal culling
#include "core/voxfound/ClusterCullGpu.h"    // F2.11 GPU draw-building pass
#include "core/voxfound/BodyDraw.h"          // F5.3 loose bodies, one transform each
#include <array>
#include <functional>
#include <future>
#include <memory>
#include <chrono>
#include <climits>
#include <tuple>
#include <vector>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <glm/glm.hpp>

// Forward declarations
namespace Phyxel {
namespace Core::VoxFound { class BlockStore; }   // F7.3b
    namespace UI { 
        class WindowManager;
        class ImGuiRenderer;
        class UISystem;
    }
    namespace Input { class InputManager; }
    namespace Scene { class RagdollCharacter; }   // was reached only transitively (via the deleted DynamicObjectManager.h)
    namespace Vulkan { 
        class VulkanDevice;
        class RenderPipeline;
    }
    namespace Utils {
        class PerformanceMonitor;
    }
    class ChunkManager;
    class VoxelTemplate;
    class PerformanceProfiler;
    class RaycastVisualizer;
    class ScriptingSystem;
    class VfxSystem;
    class VfxDirector;
    namespace Graphics {
        class KinematicVoxelPipeline;
        class GrassRenderPipeline;
        class FoliageRenderPipeline;
        class FarTerrainRenderPipeline;
        class FarTreeRenderPipeline;
        class TreeLodRenderPipeline;
        class TreeLodMeshRegistry;
        class FarTerrainManager;
        class VfxRenderPipeline;
        class WaterRenderPipeline;
}}
#include "graphics/WaterSurfaceRenderPipeline.h"
namespace Phyxel { namespace Graphics {
        class FireEmitterManager;
    }
    namespace Core {
        class NPCManager;
        class KinematicVoxelManager;
        class ItemEffectSystem;
    }
    class GpuParticlePhysics;
}

namespace Phyxel {
namespace Graphics {

class ShadowMap;
class PostProcessor;
class Camera;

/**
 * @brief Manages the rendering pipeline and frame rendering
 * 
 * Coordinates all rendering operations including:
 * - Frame synchronization and swapchain management
 * - Static geometry rendering with frustum culling
 * - Dynamic subcube rendering
 * - Command buffer recording and submission
 * - Performance statistics tracking
 */
class RenderCoordinator {
public:
    /// Per-frame budget for the dirty-chunk mesh drain (ms; default 6). A host raises it
    /// while a loading screen hides the frame time (G-181) and restores it after.
    void setDirtyChunkBudgetMs(double ms) { m_dirtyChunkBudgetMs = ms; }
    /// D4 follow-up (U3.2): the switched world's emissive lights (VoxFoundWorld::voxFoundEmissiveTick); reconciled
    /// into LightManager by updateVfx on change.
    void setVoxFoundEmissiveLights(std::vector<Core::VoxFound::EmissiveLight> l) { m_voxFoundEmissive = std::move(l); }
    /// docs/TreeSystemPlan.md §3.12 (2d.3): the flora glow lights -- their OWN registration path (not the emissive set,
    /// which is removed and re-added on change). Keyed (plantId, index): a known key UPDATES its light in place
    /// (updatePointLight: the id is stable), a new key adds one (LightSource::Flora), a missing key is removed.
    void setFloraLights(std::vector<Core::VoxFound::FloraStampStats::PlantLight> lights);
    size_t floraLightCount() const { return m_floraLightIds.size(); }
    /// the (plantId, index) -> LightManager id map (stability checks, phase 4 g4)
    const std::map<std::pair<uint64_t, int>, int>& floraLightIds() const { return m_floraLightIds; }
    /// S12: a structure proxy's voxels by chunk, from wherever they live (VoxFoundWorld: resident store, the stream
    /// cache / saved switched blob, the DB's stored chunk). false = stored nowhere yet (the structure waits).
    using StructureChunkSource =
        std::function<bool(const glm::ivec3& chunk, Core::VoxFound::BlockStore& out, std::vector<std::string>& names)>;
    void setStructureChunkSource(StructureChunkSource s) { m_structChunkSource = std::move(s); }
    /// S3: the switched world's mirror plane (VoxFoundWorld's scan; has = any exposed Mirror face)
    void setVoxFoundMirror(bool has, const glm::vec3& point, const glm::vec3& normal) {
        m_vfMirror = has;
        m_vfMirrorPoint = point;
        m_vfMirrorNormal = normal;
    }
    const std::vector<Core::VoxFound::EmissiveLight>& voxFoundEmissiveLights() const { return m_voxFoundEmissive; }
    size_t flamingBurning() const { return m_flamingBurning; }   // embers the fire VFX was last synced with
    double dirtyChunkBudgetMs() const { return m_dirtyChunkBudgetMs; }

    /// Capacity of the shared character instance buffer, in PARTS (not characters) —
    /// every character in the scene batches into this one buffer. Imported creature
    /// rigs are microcube-dense (3.0-4.7k parts each), so this must stay far above
    /// (densest rig x expected simultaneous creatures). Pinned by
    /// CharacterInstanceBudgetTest against the actual shipped .anim library: at 10000
    /// this silently stopped drawing creatures past ~3 on screen.
    static constexpr uint32_t kCharacterInstanceCapacity = 262144;

    /// Minimum number of copies of the DENSEST shipped rig the budget must hold.
    static constexpr uint32_t kMinSimultaneousDenseCreatures = 20;

    /// Which pass a character batch is being drawn for (selects the visibility set).
    enum class CharacterPassVisibility { Main, Shadow, All };

    /// Per-frame character culling/batching counters (surfaced via /api/render/stats).
    struct CharacterRenderStats {
        uint32_t considered   = 0;  ///< characters known to the scene
        uint32_t drawnMain    = 0;  ///< passed the camera frustum + distance test
        uint32_t drawnShadow  = 0;  ///< passed the light frustum + distance test
        uint32_t culled       = 0;  ///< skipped entirely (neither pass wanted them)
        uint32_t dropped      = 0;  ///< wanted, but did not fit the instance budget
        uint32_t partsBatched = 0;  ///< instances actually uploaded this frame
        uint32_t drawCallsMain   = 0;  ///< one per bone group per visible character
        uint32_t drawCallsShadow = 0;
        uint32_t shadowSkipped = 0;  ///< in the light frustum but kept out of the shadow pass (distance / castShadows)
        double   buildMs = 0.0;     ///< CPU: cull + batch + upload, once per frame
    };
    const CharacterRenderStats& getCharacterRenderStats() const { return m_charStats; }

    /// Character instance budget, in parts. Defaults to kCharacterInstanceCapacity;
    /// a project may raise it for crowd-heavy scenes. Applied at buffer creation.
    void setCharacterInstanceCapacity(uint32_t parts) { m_charInstanceCapacity = parts; }
    uint32_t getCharacterInstanceCapacity() const { return m_charInstanceCapacity; }

    /// Hand-tuned character LOD distances, in WORLD UNITS. Exposed as a struct so a
    /// characterization test can pin them without constructing a RenderCoordinator
    /// (which needs a live Vulkan device). These had ZERO test coverage before
    /// 2026-07-29. They are the thresholds C1 of docs/ContinuousLodPlan.md re-homes
    /// onto Core::LodService's screen-space metric — today they are blind to FOV and
    /// resolution, so the same character at the same distance decimates identically
    /// at 480p/100° and 4K/20°.
    /// C1: vegetation fade radius, screen-space corrected. Grass/foliage are pure render
    /// fades — a blade covering the same pixels should fade at the same point regardless
    /// of resolution. Exactly the base value at the reference config (viewScale == 1).
    ///
    /// STATIC and PUBLIC on purpose: as a private member it could not be called from a
    /// test, so the test re-derived the formula instead — and mutating this function to
    /// `return baseRadius` (disabling the feature) left all 32 tests green. Same defect
    /// as the character path had. Tests now call THIS.
    static float effectiveVegetationRadius(float baseRadius, float viewScale) {
        return baseRadius * viewScale;
    }

    /// A/B toggle for the screen-space correction across ALL re-homed systems
    /// (POST /api/debug/screen_space_lod). OFF reproduces the legacy world-unit behaviour
    /// byte-for-byte, which is what the characterization tests pin.
    static bool s_screenSpaceLod;

    /// C2.1: one multidraw per arena block in the SHADOW pass instead of one draw per chunk.
    /// DEFAULT ON since the DenseForestPerf measurement (POST /api/debug/gpu_driven_shadow; see the .cpp). The shadow pass is 75% of the frame and
    /// ~131 draws (docs/archive/RenderDensityPlan.md §2d), and chunks sharing an arena buffer can be
    /// submitted together — the per-chunk origin moves to ShadowMap's SSBO indexed by gl_DrawIDARB.
    static bool s_gpuDrivenShadow;

    /// C5 (docs/ContinuousLodPlan.md): DISTANCE-DRIVEN LOD. Joins C1's screen-space metric to
    /// C4's cut — each chunk is meshed at the level where its cells stop being worth their
    /// pixels. DEFAULT OFF — its working window is only ~136-352 units (residency bounds it), and
    /// that band is exactly where grass lives. Long-range view distance comes from far terrain +
    /// the far-LOD chunk path instead. Full reasoning at the definition in RenderCoordinator.cpp.
    static bool s_distanceDrivenLod;
    /// Target on-screen size (pixels) for one LOD cell. Larger = coarsen sooner/harder.
    static float s_lodTargetPixels;
    /// Coarsest LOD level distance selection may choose. Bounded below the ladder's max because
    /// of the fattening defect — see the definition in RenderCoordinator.cpp.
    static int s_lodMaxLevel;
    /// Chunk re-meshes allowed per frame. A full re-mesh is ~40-50 ms, so an unbounded
    /// budget would turn camera motion into a stutter storm.
    static int s_lodRebuildBudgetPerFrame;

    /// Per-frame: pick each chunk's level from the metric and re-mesh a bounded number of the
    /// chunks whose level changed. Returns how many were re-meshed.
    int updateChunkLod();

    // --- C3.3: the far-chunk draw path (docs/ContinuousLodPlan.md) ------------------------
    // Geometry for chunks that are NOT resident, served from the persisted LOD pyramid. This
    // is what breaks the R^2 residency wall measured in
    // docs/evidence/lod_residency_wall_20260730.txt: a far chunk costs its coarse face buffer
    // (~18.7 KB at lod 2) instead of ~1.28 MB of resident chunk.
    //
    // Default ON. This is the only tier that carries STRUCTURES and player EDITS past the
    // residency radius — far terrain is generator-only and structurally cannot show a building.
    // Sources, tried in order per chunk: (1) the in-memory EvictedLodCache — coarse LODs built
    // at EVICTION time, which is what lets unsaved generated content (trees, structures) keep a
    // far representation (world-look A1/A2); (2) the persisted pyramid in chunk_lod_blobs
    // (saved/edited chunks, and anything from previous sessions). Plain distant terrain remains
    // far terrain's job — pure-cube chunks are cached by neither source.
    static bool s_farLodChunks;
    static int  s_farLodBudgetPerFrame;   // buffers created per frame; creation is the hitch
    /// Per-instance tree level crossfade (2026-08-05). OFF = per-tile-centre level selection
    /// (single draw per (tile, species) — the pre-crossfade behavior, with visible tile pops
    /// at ladder boundaries). A/B knob to MEASURE the straddle double-vertex cost before
    /// committing to the M6 binning build (POST /api/debug/far_terrain
    /// {"per_instance_levels": bool}).
    static bool s_treePerInstanceLevels;
    /// Structure LOD proxies (distant settlements). A/B attribution knob, measurement-only:
    /// {"structures": bool} on POST /api/debug/far_terrain. The far-trees knob turns off the
    /// whole tree-LOD pipeline, which also draws these proxies, so it cannot separate them.
    static bool s_structureLodEnabled;
    static bool s_structureLodCasters;   // S14 A/B: the proxies' far-cascade casters
    /// Skip a proxy's MAIN-VIEW draw when the shader would discard every fragment of it (its
    /// real building is resident: minFade 0; and it is inside the fade start: smoothstep 0).
    /// Pixel-identical by construction; {"structures_skip_invisible": bool} for the A/B.
    static bool s_structureLodSkipInvisible;
    /// Build structure-proxy meshes MERGED (TreeLodMeshRegistry::MeshOptions::merge, watertight). Read
    /// ONCE per build job when it is queued (the snapshot travels with the job; build threads never read
    /// it). Changing it goes through rebuildAllStructureLod(). PerfProgram 17.2 step 3; trees are NOT
    /// merged (measured 1.0-1.2x on forge_oak_m, not worth a species rebuild path).
    static bool s_proxyMeshMerge;
    /// Retire every structure proxy through the frame-deferred graveyard path and re-queue it for
    /// extraction (the proxy_mesh_merge A/B). Proxies stay invisible until rebuilt (a debug action).
    void rebuildAllStructureLod();
    // NOTE: there is deliberately no reach cap any more. The candidate set comes from
    // storage (chunks that actually HAVE pyramids), so coverage is bounded by the world's
    // real contents rather than by a constant somebody guessed.

    struct FarLodChunk {
        glm::ivec3 chunkCoord{0};
        glm::ivec3 worldOrigin{0};
        // (the ChunkRenderBuffer went with D4: no far chunk is ever built, the list stays empty)
        uint32_t instanceCount = 0;
        int level = 0;
    };

    /// Populate/evict far chunks around the camera. Returns how many were newly built.
    int updateFarLodChunks();
    /// Draw them with the same pipeline as resident LOD cells -- the InstanceData is identical,
    /// so no second pipeline and no second shader path.
    void drawFarLodChunks(uint32_t currentFrame);
    size_t farLodChunkCount() const { return m_farLod.size(); }
    size_t farLodInstanceCount() const;

    int getLodRebuiltLastFrame() const { return m_lodRebuiltLastFrame; }

    /// WRv2 M2: wire the template source for instanced far-tree LOD meshes (called by the
    /// application once its ObjectTemplateManager has loaded templates). Until wired, the
    /// mid band stays on impostor cards.
    void setTreeTemplateProvider(std::function<const VoxelTemplate*(const std::string&)> p);

    /// C2.1 guard, as a PURE function so it is testable without a Vulkan device.
    /// `vkCmdDrawIndexedIndirect`'s firstInstance addresses instances by STRIDE, so a chunk's
    /// arena span byte offset is only addressable when it is an exact multiple of the instance
    /// stride. Arena spans are kAlignment=256-aligned and the stride is 24 bytes; 256 % 24 == 16,
    /// so this is false for essentially every real span today. Extracted and made public after an
    /// audit noted the guard had ZERO regression coverage — deleting it would have left all 3110
    /// tests green while the GPU path silently rendered wrong geometry.
    static bool spanIsStrideAddressable(size_t byteOffset, size_t instanceStride) {
        return instanceStride != 0 && (byteOffset % instanceStride) == 0;
    }

    /// C1 (docs/ContinuousLodPlan.md): scales the world-unit character thresholds by how
    /// much bigger/smaller a character actually is ON SCREEN than at the config they were
    /// tuned at (1600x900, fovY 45deg). EXACTLY 1.0 at that config, so this is a no-op
    /// there and a correction everywhere else. Updated per frame from the swapchain.
    float lodViewScale() const {
        return m_lodViewScale > 0.0f ? m_lodViewScale : 1.0f;
    }

    /// Debug-only scale override. 0 = derive from the live view (normal operation).
    static float s_forcedViewScale;
    /// Shadow draw distance in world units (POST /api/debug/shadow {"distance": N}).
    /// Trades reach against texel density AND shadow-pass draw count — measure FPS.
    static float s_shadowDistance;
    /// Near shadow cascade (docs/NearShadowCascade.md): a second, tight map over the near
    /// field so sub-texel casters (grass blades: 0.080 u proxy vs the mid map's 0.1125 u
    /// texel) resolve instead of rasterizing as noise. POST /api/debug/shadow
    /// {"near_enabled": bool, "near_distance": N}.
    static bool  s_nearShadowEnabled;
    static float s_nearShadowDistance;
    /// Far shadow cascade: shadows for the LOD band (mid ends at 420 u; beyond it the far
    /// tiers rendered UNSHADOWED). 4096² fitted to ~1600 u; updated every
    /// s_farShadowCadence frames (coarse + distant = staleness invisible).
    /// POST /api/debug/shadow {"far_enabled", "far_distance", "far_cadence"}.
    static bool  s_farShadowEnabled;
    /// The player's "shadows" setting (EndarSpire2 2027-01-02): false = every cascade is cleared but no caster is
    /// drawn, so the sun lights everything and the shadow draws cost nothing. Lighting itself is unchanged.
    static bool  s_worldShadowsEnabled;
    static float s_farShadowDistance;
    static int   s_farShadowCadence;
    /// M5 (docs/ContinuousLodPlan.md §7b): draw shadow chunks with the 6-index quad instead
    /// of the 36-index cube. The recorded front-cull justification for 36 was FALSE (the
    /// chunk shadow pipeline back-culls); D1's ~1.1% pixel break had an unknown cause. This
    /// toggle re-derives it empirically. POST /api/debug/shadow {"quad": bool}.
    static bool  s_shadowQuadDraw;

    struct CharacterLodDefaults {
        float lod1Distance = 35.0f;
        float lod2Distance = 80.0f;
        float cullDistance = 400.0f;
    };

    /// Characters beyond this distance from the camera are not drawn at all. Generous
    /// by default — this is a safety net for huge worlds, not an aesthetic LOD knob.
    void  setCharacterCullDistance(float d) { m_charCullDistance = d; }
    float getCharacterCullDistance() const { return m_charCullDistance; }
    /// Characters farther than this from the camera cast no shadow (they are still drawn). 0 = no limit (default).
    void  setCharacterShadowDistance(float d) { m_charShadowDistance = d > 0.0f ? d : 0.0f; }
    float getCharacterShadowDistance() const { return m_charShadowDistance; }
    /// game.json "render" block: characterShadowDistance, characterCullDistance, characterLod1Distance,
    /// characterLod2Distance. Absent keys reset to the defaults, so a scene change replaces the previous
    /// world's values. Returns warnings for unknown or bad keys (never silently dropped). Editor + packaged games.
    std::vector<std::string> applyRenderSettings(const nlohmann::json& render);
    nlohmann::json renderSettingsJson() const;

    /// Distances at which characters drop to a decimated part set. 0 disables LOD.
    void setCharacterLodDistances(float lod1, float lod2) {
        m_charLod1Distance = lod1; m_charLod2Distance = lod2;
    }
    float getCharacterLod1Distance() const { return m_charLod1Distance; }
    float getCharacterLod2Distance() const { return m_charLod2Distance; }

    /// Draw characters into the shadow map. Off = characters cast no shadows; exists to
    /// split the character render cost between the main and shadow passes, which the
    /// turn-the-camera-away test cannot do (that changes what terrain is in frame too).
    void setShadowCharactersEnabled(bool e) { m_shadowCharactersEnabled = e; }
    bool getShadowCharactersEnabled() const { return m_shadowCharactersEnabled; }

    RenderCoordinator(
        Vulkan::VulkanDevice* vulkanDevice,
        Vulkan::RenderPipeline* renderPipeline,
        Vulkan::RenderPipeline* dynamicRenderPipeline,
        UI::ImGuiRenderer* imguiRenderer,
        UI::WindowManager* windowManager,
        Input::InputManager* inputManager,
        Camera* camera,
        ChunkManager* chunkManager,
        Utils::PerformanceMonitor* performanceMonitor,
        PerformanceProfiler* performanceProfiler,
        RaycastVisualizer* raycastVisualizer,
        ScriptingSystem* scriptingSystem
    );
    ~RenderCoordinator();

    // Main rendering interface
    void render();
    void drawFrame();
    
    // ---- M1b light-occupancy observability ----
    // The M1 gate is "the GPU's view agrees with Chunk::getOccupancyGrid(), INCLUDING partially
    // filled cells". These exist so that gate is answered with numbers rather than inferred from
    // a picture, and so an empty pool (physics grids never built) is visible instead of silently
    // reading as open sky.
    VoxelLightOccupancyGpu::Stats lightOccupancyStats() const {
        return m_lightOccupancy ? m_lightOccupancy->stats() : VoxelLightOccupancyGpu::Stats{};
    }
    bool lightOccupancyReady() const { return m_lightOccupancy && m_lightOccupancy->ready(); }
    size_t lightOccupancyLoadedChunks() const { return m_lightOccLoadedChunks; }
    /// docs/VoxelFoundationPlan.md F7.3b (section 4.4): while set, the light occupancy is fed from the new store -- the
    /// source's chunks (engine chunk coords), each chunk's BlockStore, and a per-chunk revision (bumped by every edit)
    /// -- instead of chunkMap; today's chunks drop out of the pool as unloaded chunks do. nullptr = chunkMap (default).
    /// Setting or clearing it re-offers every chunk. Not owned. `stub` (tests): set but ignored (the red).
    struct VoxFoundOccupancySource {
        std::function<std::vector<glm::ivec3>()> chunks;
        std::function<const Core::VoxFound::BlockStore*(glm::ivec3)> storeOf;
        std::function<uint32_t(glm::ivec3)> revisionOf;
        /// TreeSystemPlan phase 4 budget (optional): an occupancy computed elsewhere (the re-stamp worker) for chunk c
        /// AT revision rev -- moved into `out`, true; false = reduce the store here as before.
        std::function<bool(glm::ivec3, uint32_t, Graphics::ChunkLightOccupancy&)> takeReady;
    };
    void setVoxFoundOccupancy(const VoxFoundOccupancySource* src, bool stub = false) {
        m_voxFoundOcc = src;
        m_voxFoundOccStub = stub;
        m_lightOccRevisions.clear();
    }
    bool voxFoundOccupancyActive() const { return m_voxFoundOcc && !m_voxFoundOccStub; }
    /// The position actually used to centre the box last frame — NOT re-read from the camera here,
    /// so "the box did not follow" and "the camera did not move" stay distinguishable.
    glm::vec3 lightOccupancyCentreSource() const { return m_lightOccCentreSource; }
    /// Run the M2 visibility march against the LIVE pool, using the same code the shader mirrors.
    /// Lets a specific "is this point lit by that light" question be answered as data instead of
    /// inferred from a screenshot, where wall shadow and terrain relief are indistinguishable.
    LightVisibility lightOccupancyVisibility(const glm::vec3& surfaceWorld,
                                             const glm::vec3& geomNormal,
                                             const glm::vec3& lightWorld,
                                             float emitterExtent = 0.866f) const {
        if (!m_lightOccupancy) return {};
        return m_lightOccupancy->visibility(surfaceWorld, geomNormal, lightWorld, emitterExtent);
    }
    int lightOccupancyMicroPerAxis() const {
        return m_lightOccupancy ? m_lightOccupancy->microPerAxis()
                                : ChunkLightOccupancy::kLegacyMicroPerAxis;
    }
    /// M3 sky access at a point, from the live pool — the CPU mirror of phxSkyVisibility.
    float lightOccupancySkyVisibility(const glm::vec3& surfaceWorld,
                                      const glm::vec3& geomNormal) const {
        return m_lightOccupancy ? m_lightOccupancy->skyVisibility(surfaceWorld, geomNormal) : 1.0f;
    }
    std::vector<glm::ivec3> lightOccupancySampleMixedCubes(size_t maxN) const {
        return m_lightOccupancy ? m_lightOccupancy->sampleMixedCubes(maxN)
                                : std::vector<glm::ivec3>{};
    }
    glm::ivec3 lightOccupancyBoxMinChunk() const {
        return m_lightOccupancy ? m_lightOccupancy->boxMinChunk() : glm::ivec3(0);
    }
    size_t lightOccupancyOutOfBoxChunks() const { return m_lightOccOutOfBox; }
    /// Repack backlog after the last update (DebrisInteractionPlan 1c): edits wait only when more
    /// chunks were edited in one frame than the per-frame budget.
    size_t lightOccupancyEditBacklog() const { return m_lightOccEditBacklog; }
    size_t lightOccupancyResidencyBacklog() const { return m_lightOccResidencyBacklog; }
    uint64_t lightOccupancyJobSkips() const { return m_lightOccJobSkips; }
    /// Query the LAST FLUSHED pool with the shader's own addressing. `worldMicro` = world unit * 9.
    bool lightOccupancySolidAt(const glm::ivec3& worldMicro) const {
        return m_lightOccupancy && m_lightOccupancy->solidAtMicro(worldMicro);
    }
    /// For /api/debug/occupancy_diff: residency and cube-level state of the last flushed pool.
    bool lightOccupancyKnownAt(const glm::ivec3& worldMicro) const {
        return m_lightOccupancy && m_lightOccupancy->stateAtMicro(worldMicro) != OccupancyState::Unknown;
    }
    CubeOccupancy lightOccupancyCubeAt(const glm::ivec3& worldCube) const {
        return m_lightOccupancy ? m_lightOccupancy->cubeOccupancy(worldCube) : CubeOccupancy::Empty;
    }

    // Render distance management
    void setMaxChunkRenderDistance(float distance);
    void setChunkInclusionDistance(float distance) { chunkInclusionDistance = distance; }

    // Occlusion culling (chunk visibility graph). Default ON (Phase 3).
    void setOcclusionCullingEnabled(bool e) { m_occlusionCullingEnabled = e; }
    /// F2.8 A/B (docs/VoxelFoundationPlan.md): stop drawing today's world (chunk geometry, its grass and leaf cards,
    /// and their shadow casters) so the 1/8 m preview of the same scene is measured alone, in the same session.
    /// docs/VoxelFoundationPlan.md F7.29: the switched world's grass -- per region chunk (world origin) its grass
    /// instances (tex bits 20-22 = the 1/8 m ground's sink below the cube top), drawn by today's grass pipeline in
    /// the scene + near-shadow passes while today's world is hidden. Replacing retires the old buffer (freed after the frames in flight, TreeSystemPlan phase 4).
    void setVoxFoundGrass(const std::vector<std::pair<glm::ivec3, std::vector<GrassInstanceData>>>& chunks);
    /// TreeSystemPlan phase 4 budget: the same from per-chunk POINTERS (no copy of every chunk's blades)
    void setVoxFoundGrass(const std::vector<std::pair<glm::ivec3, const std::vector<GrassInstanceData>*>>& chunks);
    size_t voxFoundGrassInstances() const { return m_vfGrassTotal; }
    void setHideWorld(bool h) { m_hideWorld = h; }
    bool hideWorld() const { return m_hideWorld; }
    bool isOcclusionCullingEnabled() const { return m_occlusionCullingEnabled; }
    int  getLastOcclusionCulled() const { return m_lastOcclusionCulled; }
    
    // Debug visualization
    void toggleDebugMode() { debugModeEnabled = !debugModeEnabled; }
    void setDebugMode(bool enabled) { debugModeEnabled = enabled; }
    bool isDebugModeEnabled() const { return debugModeEnabled; }
    void setDebugVisualizationMode(uint32_t mode) { debugVisualizationMode = mode; }
    uint32_t getDebugVisualizationMode() const { return debugVisualizationMode; }

    struct RenderStats {
        bool   mirrorPassRan         = false;
        int    reflectionDrawCalls   = 0;
        uint32_t voxFoundOitFaces    = 0;   // D4 follow-up: switched-world faces re-drawn in the OIT (glass) pass
        uint32_t voxFoundOitBodyFaces = 0;  // S9b: loose-body faces re-drawn in the OIT pass (glass shards)
        int    mirrorGeomDrawCalls   = 0;
        int    visibleChunkCount     = 0;
        int    totalVisibleFaces     = 0;   // per-face instances across visible chunks (greedy-merged cubes count as 1)
        int    farTilesResident      = 0;   // far-terrain LOD tiles resident on GPU
        int    farTilesDrawn         = 0;   // far-terrain tiles drawn last frame (post frustum cull)
        int    farTriangles          = 0;   // triangles across drawn far tiles
        int    farTrees              = 0;   // far-tree impostor instances drawn last frame
        // WRv2 M2 acceptance metric — tree instances drawn per 50u camera-distance annulus
        // (tile-center distance × range count; 20 buckets to 1000u), split by tier. THE
        // deadzone detector: a bare ring shows as an annulus collapsing vs its neighbors,
        // as a number instead of a squint (docs/WorldRenderV2Plan.md §6).
        static constexpr int kTreeAnnuli = 40;      // 50u each → 0..2000u (full tree range)
        int    farTreeMeshAnnuli[kTreeAnnuli] = {}; // instanced-mesh tier
        int    farTreeCardAnnuli[kTreeAnnuli] = {}; // card tier
        // LOD observability (/api/debug/lod_report): which chain level the tree mesh tier
        // actually drew this frame, and how many card draws covered instead. Index = chain
        // level (0 unused today, 1..5 live). Reset with the annuli above in renderFarTerrain.
        static constexpr int kTreeChainLevels = 6;
        int    farTreeMeshDrawsByLevel[kTreeChainLevels] = {};
        int    farTreeCardDraws       = 0;
        int    farTreeMaskResidentColumns = 0;   ///< G-178: columns in the 22x22 residency mask that render
        int    structureLodSkippedInvisible = 0;   ///< proxies whose main draw was provably all-discard
        // D1 shadow-pass diagnosis (docs/archive/RenderDensityPlan.md): the shadow pass distance-culls only
        // (no frustum), so it may draw far more than visibleChunkCount. These count what it drew.
        int    shadowChunksDrawn     = 0;
        long long shadowInstancesDrawn = 0;   // face instances (each drawn with 36 indices)
        int shadowMultidrawCalls = 0;  ///< C2.1: vkCmdDrawIndexedIndirect calls (one per arena buffer)
        int shadowGrassChunks    = 0;  ///< grass chunks submitted as shadow CASTERS
        int shadowFoliageChunks  = 0;  ///< foliage chunks submitted as shadow CASTERS
        float  mirrorPlaneX = 0, mirrorPlaneY = 0, mirrorPlaneZ = 0;
        float  mirrorNormalX = 0, mirrorNormalY = 0, mirrorNormalZ = 0;
        float  reflCamX = 0, reflCamY = 0, reflCamZ = 0;
    };
    const RenderStats& getLastFrameStats() const { return lastFrameStats; }

    // D1c (docs/archive/RenderDensityPlan.md): cull the shadow pass against the LIGHT frustum (the fitted
    // ortho shadow volume in lightSpaceMatrix), not just the loose distance sphere. Correct — chunks
    // outside the shadow-map volume can't write to it. Default ON; toggle for A/B (138→fewer draws).
    static bool s_shadowFrustumCull;

    // Phase 3 face-direction bucketing (docs/LargeWorldScalePlan.md): chunk instance
    // buffers are direction-major; main + shadow passes submit only ranges the GPU
    // wouldn't cull. Default ON; POST /api/debug/face_dir_cull toggles for A/B.
    static bool s_faceDirCull;

    // I6 (docs/PerfProgram2026-09.md): per-tier draw masks, for attributing GPU cost to cubes /
    // subcubes / microcubes by subtraction. Bit t = draw tier t (0 cube, 1 subcube, 2 microcube);
    // LOD cells always draw. 0x7 (the default) takes the normal draw paths untouched. A masked tier
    // is NOT DRAWN AT ALL (its vertex work disappears too), in the main pass and in both chunk
    // shadow paths. POST /api/debug/tier_mask.
    static uint32_t s_tierMaskMain;
    static uint32_t s_tierMaskShadow;
    // P-DP depth prepass (docs/PerfProgram2026-09.md 14, 16.13). DEFAULT ON since 2026-09-27: C-100
    // city -7..-8 ms GPU at eye level, 0..+2 ms from above, 0-3 changed pixels per frame (frozen
    // gates), user-approved after a live look. When ON (and not in the debug pipeline, and only if the
    // prepass pipelines exist -- otherwise the normal path runs): static geometry is drawn depth-only
    // first, then shaded with depth writes OFF and an or-equal test, so each pixel is shaded once by its
    // front-most fragment. POST /api/debug/depth_prepass. Pinned: RenderDefaultsTest.DepthPrepassDefault.
    static bool s_depthPrepass;
    /// Effect-time hold (PerfProgram 17.2 step 2, the night pixel gate). When true the GPU time
    /// (UBO elapsedTime: wind, grass, far-tree sway, sky, emissive pulse in ~20 shaders, plus the
    /// CPU wind system and grass displacers) stays at the value it had when the hold began, and
    /// VfxSystem ticks with dt = 0 (fire/VFX light pulse). NOTHING else changes: the game, the
    /// emissive reconcile, streaming and the day/night clock keep their own clocks. Debug-only;
    /// POST /api/debug/effect_time {"frozen": bool}.
    static bool  s_effectTimeFrozen;
    static float s_effectTimeHeldAt;     ///< seconds since first frame at which time is held
    static float s_effectTimeLast;       ///< last live elapsedTime (captured when a hold starts)
    /// Whether the prepass actually ran in the last frame (false if disabled, if the debug pipeline was
    /// active, or if its pipelines are unavailable).
    bool depthPrepassRanLastFrame() const { return m_depthPrepassRan; }
    /// Per-frame instance counts by tier (I5 per-view census): what the main pass and each shadow
    /// cascade actually submitted, last complete frame.
    struct TierDrawStats {
        uint64_t mainFaces[4] = {};              // tier 0 cube, 1 sub, 2 micro, 3 LOD cell
        uint64_t shadowFaces[3][4] = {};         // cascade 0 mid, 1 near, 2 far
        uint64_t mainChunksUnattributed = 0;     // drawn whole: tier ranges were invalid (stale/LOD)
        uint64_t maskedChunksSkipped = 0;        // not drawn under a tier mask: ranges invalid
        uint64_t shadowCmdOverflow = 0;          // masked shadow runs dropped at the indirect cap
    };
    const TierDrawStats& getTierDrawStats() const { return m_tierDrawStatsLast; }

    /// I7: CPU scope timing history of drawFrame (GET /api/debug/cpu_timing).
    const CpuTimingRecorder& getCpuTiming() const { return m_cpuTiming; }

    // Raycast visualization
    void toggleRaycastVisualization() { raycastVisualizationEnabled = !raycastVisualizationEnabled; }
    void setRaycastVisualization(bool enabled) { raycastVisualizationEnabled = enabled; }
    bool isRaycastVisualizationEnabled() const { return raycastVisualizationEnabled; }
    RaycastVisualizer* getRaycastVisualizer() const { return raycastVisualizer; }
    
    // Scripting Console
    void setShowScriptingConsole(bool show) { showScriptingConsole = show; }
    bool isScriptingConsoleVisible() const { return showScriptingConsole; }

    // Ambient Light Control
    void setAmbientLightStrength(float strength) { ambientLightStrength = glm::clamp(strength, 0.0f, 2.0f); }
    float getAmbientLightStrength() const { return ambientLightStrength; }
    void adjustAmbientLightStrength(float delta) { setAmbientLightStrength(ambientLightStrength + delta); }

    // Lighting Control
    glm::vec3& getSunDirection() { return sunDirection; }
    glm::vec3& getSunColor() { return sunColor; }
    float& getAmbientLightRef() { return ambientLightStrength; }
    float& getEmissiveMultiplierRef() { return emissiveMultiplier; }
    LightManager& getLightManager() { return lightManager; }

    // Day/Night Cycle
    DayNightCycle& getDayNightCycle() { return m_dayNightCycle; }
    /// The world's weather (docs/Weather.md). Not owned by default: nothing is drawn until a world or a caller sets it.
    Core::WeatherSystem& getWeather() { return m_weather; }
    const Core::WeatherSystem& getWeather() const { return m_weather; }
    const DayNightCycle& getDayNightCycle() const { return m_dayNightCycle; }

    GpuProfiler* getGpuProfiler() { return gpuProfiler.get(); }
    Vulkan::RenderPipeline* getRenderPipeline() { return renderPipeline; }
    
    // Lighting Controls UI
    void toggleLightingControls() { showLightingControls = !showLightingControls; }
    bool isLightingControlsVisible() const { return showLightingControls; }

    // Profiler UI
    void toggleProfiler() { showProfiler = !showProfiler; }
    bool isProfilerVisible() const { return showProfiler; }

    // Entity rendering
    void setEntities(const std::vector<std::unique_ptr<Scene::Entity>>* entities) { this->entities = entities; }
    void setNPCManager(Core::NPCManager* npcManager) { m_npcManager = npcManager; }

    // GPU particle physics — must be set before the first drawFrame()
    /// Also hands the debris solver the SHARED occupancy pool's per-slot buffers (1c).
    void setGpuParticlePhysics(GpuParticlePhysics* gpp);

    // Kinematic voxel objects (doors, platforms, etc.)
    void setKinematicVoxelManager(Core::KinematicVoxelManager* mgr) { m_kinematicObjects = mgr; }

    /// Wall-clock ms the app spent in physics THIS frame — surfaced in the
    /// perf overlay / render stats (historically hardcoded to 0; 2026-08-07).
    void setPhysicsFrameMs(double ms) { m_physicsFrameMs = ms; }

    // CPU water cellular-automaton sim — its surface cells are rendered per-cell.

    // The world's sea level (game.json water.seaLevel) - read by water_ground_sync (editor worlds' open-water spans). The old
    // flat sea sheet drawn at it was deleted (WaterCore §55.2 W6.1b); nothing draws at this level by itself.
    void  setSeaLevel(float y) { m_seaLevel = y; }
    float getSeaLevel() const { return m_seaLevel; }
    // Read-only view of the underwater overlay + the sea state (wind, swell, clock - the shore band reads them).
    // Null before Vulkan init.
    const WaterRenderPipeline* waterRenderPipeline() const { return waterPipeline.get(); }
    /// The micro occupancy object (three-state query) for the WaterCore solid binding (§15.1).
    const VoxelLightOccupancyGpu* lightOccupancy() const { return m_lightOccupancy.get(); }
    /// WaterCore Phase B debug feed: extra surface cells drawn by the cell pipeline (null = none).
    /// Phase F (17): the volumes' surface fields; the mesh is rebuilt from them every frame.
    void setWaterCoreSurfaceFields(const std::vector<const Core::Water::WaterSurfaceField*>* fields) { m_waterCoreFields = fields; }
    /// 29 S1: the volumes whose surface the device made - drawn by vertex pulling (their fields carry gpuDrawn: the tiler skips them)
    void setWaterCoreGpuSurfaces(const std::vector<Core::Water::GpuSurfaceDraw>* draws) { m_waterCoreGpuSurfaces = draws; }
    void setWaterFineField(const Core::Water::WaterSurfaceField* field) { m_waterFineField = field; }   // G4: the nested fine band
    void setWaterShoreField(const Core::Water::WaterSurfaceField* field) { m_waterShoreField = field; }   // Phase G: the shore band's surface, meshed with the volumes'
    /// G3: the per-body look of a world column (the underwater overlay reads it at the eye). Unset = the derived look.
    void setWaterLookResolver(std::function<Core::Water::WaterLook(int, int, float)> r) { m_waterLookResolver = std::move(r); }   ///< (x, z, stored top or NaN)
    /// WaterCore 52 W4.1: the camera's depth under the water it is in (m, 0 = not in water), from the new water (the host's reader:
    /// the awake volumes, else the record). Set = the camera's underwater test asks it, and the underwater fog draws whenever it says
    /// submerged (a generated lake on the new water drew no fog: w4_readers_before_underwater.png). Unset = no underwater fog.
    void setWaterDepthQuery(std::function<float(const glm::vec3&)> q) { m_waterDepthQuery = std::move(q); }
    void setWaterCoreRenderMode(Core::Water::WaterCoreRenderMode m) { m_waterCoreMode = m; }
    Core::Water::WaterCoreRenderMode waterCoreRenderMode() const { return m_waterCoreMode; }
    size_t waterCoreMeshVertices() const { return m_waterCoreMesh.vertices.size(); }
    long waterCoreMeshTopQuads() const { return m_waterCoreMesh.topQuads; }
    long waterCoreMeshSideQuads() const { return m_waterCoreMesh.sideQuads; }
    double waterCoreMeshMs() const { return m_waterCoreMeshMs; }
    bool waterCoreMeshTruncated() const { return waterSurfacePipeline && waterSurfacePipeline->lastTruncated(); }
    // 26.30: the surface in kept, culled tiles (default) or the per-frame whole mesh (the A/B control)
    void setWaterCoreTiles(bool on) { m_waterTilesOn = on; if (!on) m_waterTiler.clear(); }
    bool waterCoreTiles() const { return m_waterTilesOn; }
    void setWaterCoreCull(bool on) { if (waterSurfacePipeline) waterSurfacePipeline->setCull(on); }
    bool waterCoreCull() const { return waterSurfacePipeline && waterSurfacePipeline->cull(); }
    const Core::Water::WaterSurfaceTiler& waterCoreTiler() const { return m_waterTiler; }
    Core::Water::WaterSurfaceTiler& waterCoreTilerMutable() { return m_waterTiler; }
    const WaterSurfaceRenderPipeline::TileStats* waterCoreTileStats() const { return waterSurfacePipeline ? &waterSurfacePipeline->tileStats() : nullptr; }
    void setWaterCoreDebugMode(int m) { if (waterSurfacePipeline) waterSurfacePipeline->setDebugMode(m); }
    /// 21: the droplet crown's cubes (xyz centre, w edge) drawn with the water mesh; null = none.
    void setWaterCoreDroplets(const std::vector<glm::vec4>* d) { m_waterCoreDroplets = d; }
    /// 22: the ripple layers, parallel to the surface fields (null entries = none); smooth = the bilinear A/B.
    void setWaterCoreRipples(const std::vector<const Core::Water::RippleLayer*>* r, bool smooth) { if (waterSurfacePipeline) waterSurfacePipeline->setRipples(r, smooth); }
    void setWaterCoreRippleFade(const glm::vec4& f) { if (waterSurfacePipeline) waterSurfacePipeline->setRippleFade(f); }   // L2 (43.2)
    void setWaterEdgeProfiles(std::vector<Core::Water::EdgeProfile> p, float m) { if (waterSurfacePipeline) waterSurfacePipeline->setEdgeProfiles(std::move(p), m); }   // 58.11
    void setWaterCoreScatterLegacy(bool on) { if (waterSurfacePipeline) waterSurfacePipeline->setScatterLegacy(on); }
    bool waterCoreScatterLegacy() const { return waterSurfacePipeline && waterSurfacePipeline->scatterLegacy(); }
    void setWaterCoreHorizonGuard(bool on) { if (waterSurfacePipeline) waterSurfacePipeline->setHorizonGuard(on); }
    /// 55.5 (W6.2b): the swell drawn on the record sea - the band's swell and clock, once a frame; the draw's knobs (water_sea_draw)
    void setWaterSeaSwell(const Core::Water::SeaSwellParams& p, float t) { if (waterSurfacePipeline) waterSurfacePipeline->setSeaSwell(p, t); }
    void setWaterSeaDraw(const Core::Water::SeaDrawParams& d) { if (waterSurfacePipeline) waterSurfacePipeline->setSeaDraw(d); }
    Core::Water::SeaDrawParams waterSeaDraw() const { return waterSurfacePipeline ? waterSurfacePipeline->seaDraw() : Core::Water::SeaDrawParams{}; }
    bool waterCoreHorizonGuard() const { return waterSurfacePipeline && waterSurfacePipeline->horizonGuard(); }
    void setWaterCoreDefaultClarity(float m) { if (waterSurfacePipeline) waterSurfacePipeline->setDefaultClarity(m); }
    float waterCoreDefaultClarity() const { return waterSurfacePipeline ? waterSurfacePipeline->defaultClarity() : 0.0f; }
    int  waterCoreDebugMode() const { return waterSurfacePipeline ? waterSurfacePipeline->debugMode() : 0; }
    /// MatSim P1b raw-cell view (docs/MaterialSimPlan.md): exposed cell faces, drawn by the dynamic voxel pipeline. nullptr = off.
    void setMatSimFaces(const std::vector<Phyxel::DynamicSubcubeInstanceData>* faces) { m_matSimFaces = faces; }
    /// docs/VoxelFoundationPlan.md F2.2: the 1/8 m face preview (main view, receives shadows, casts none yet). nullptr = off.
    void setVoxFoundPreview(const Core::VoxFound::Preview* p) { m_voxFoundPreview = p; }
    /// docs/VoxelFoundationPlan.md F5.3: loose bodies, drawn with one transform each (main pass after the preview, and
    /// cast into the mid + near cascades). Needs the preview's texture table (a preview must be set). nullptr = off.
    void setVoxFoundBodies(const Core::VoxFound::BodyDrawList* b) { m_voxFoundBodies = b; }
    struct VoxFoundBodyStats {
        uint32_t bodies = 0, faces = 0, drawnFaces = 0, castFaces[2] = {0, 0};
        uint32_t draws = 0, castDraws[2] = {0, 0};   // F5.5b: draws (runs of consecutive kept bodies), last frame
        uint32_t keptMain = 0, keptCast[2] = {0, 0}; // F5.5b: bodies kept by the per-body cull
        bool culled = false;          // F5.5b: the per-body cull ran this frame
        double cullMs = 0.0;          // F5.5b CPU: the per-body cull + runs, main + both cascades, last frame
        double poseMs = 0.0;          // CPU: poses made camera-relative + written, last frame
        double faceUploadMs = 0.0;    // CPU: the last face upload (once per set of bodies)
        uint64_t faceUploads = 0;
    };
    VoxFoundBodyStats voxFoundBodyStats() const { return m_voxFoundBodyStats; }
    /// GPU-side face count drawn by the preview last frame (0 = off).
    uint32_t voxFoundPreviewFacesDrawn() const { return m_voxFoundDrawn; }
    uint32_t voxFoundPreviewSprigsDrawn() const { return m_voxFoundSprigsDrawn; }
    /// Truthful preview census for the standard render/perf routes.  The legacy
    /// RenderStats chunk fields intentionally remain about the retired cube path;
    /// callers that describe the visible frame must include this switched-world path.
    bool voxFoundPreviewShown() const {
        return m_voxFoundPreview && m_voxFoundPreview->shown;
    }
    uint32_t voxFoundPreviewRangesTotal() const {
        return voxFoundPreviewShown() ? uint32_t(m_voxFoundPreview->ranges().size()) : 0u;
    }
    uint64_t voxFoundPreviewFacesResident() const {
        return voxFoundPreviewShown() ? uint64_t(m_voxFoundPreview->liveFaces()) : 0ull;
    }
    /// F2.9 (§4.6 item 3, per-chunk part): the preview's chunk ranges go through today's LEVEL 1/2 test (inclusion
    /// distance from the chunk centre, frustum vs the chunk's 32 m box) before the main-view draws. On by default;
    /// off exists to measure it.
    void setVoxFoundChunkCull(bool on) { m_voxFoundChunkCull = on; }
    bool voxFoundChunkCull() const { return m_voxFoundChunkCull; }
    /// Chunk ranges drawn / culled by the last main-view face draw.
    uint32_t voxFoundRangesDrawn() const { return m_voxFoundRangesDrawn; }
    uint32_t voxFoundRangesCulled() const { return m_voxFoundRangesCulled; }
    /// F2.10 (§4.6 item 4): today's occlusion walk over the preview's chunks (connectivity from block solidity).
    void setVoxFoundOcclusion(bool on) { m_voxFoundOcclusion = on; }
    bool voxFoundOcclusion() const { return m_voxFoundOcclusion; }
    uint32_t voxFoundRangesOccluded() const { return m_voxFoundRangesOccluded; }
    void setVoxFoundPortalVisibility(Core::VoxFound::PortalVisibility visibility) {
        m_voxFoundPortalVisibility = std::move(visibility);
        m_voxFoundCullRevision = UINT64_MAX;
    }
    uint32_t voxFoundPortalClustersCulled() const { return m_voxFoundPortalClustersCulled; }
    uint32_t voxFoundOitRangesPortalCulled() const { return m_voxFoundOitRangesPortalCulled; }
    uint32_t voxFoundOitClustersPortalCulled() const { return m_voxFoundOitClustersPortalCulled; }
    uint32_t voxFoundOitClustersDrawn() const { return m_voxFoundOitClustersDrawn; }
    uint32_t voxFoundPortalRoomsVisible() const { return m_voxFoundPortalRoomsVisible; }
    void setEmissiveCircuitStoryResolver(std::function<bool(const std::string&)> resolver) {
        m_emissiveCircuitStoryResolver = std::move(resolver);
    }
    /// F2.11: faces drawn by the GPU draw-building pass + one indirect multidraw (default on) vs per-chunk direct draws.
    void setVoxFoundMdi(bool on) { m_voxFoundMdi = on; }
    /// F2.17 (§4.6 item 10): the face pool -- the preview's faces in a DEVICE-LOCAL buffer filled by copies recorded at
    /// the start of the frame; a pooled preview's one-step revisions copy only their dirty spans (faces + the main cull
    /// table in place). false = today's host-visible buffer + whole re-uploads (the A/B).
    void setVoxFoundFacePool(bool on) { m_voxFoundFacePool = on; }
    bool voxFoundFacePool() const { return m_voxFoundFacePool; }
    /// F2.18: T-junction handling in the main-view multidraw (voxfound_face_mdi.vert): 0 = today's vertex sums,
    /// 1 = exact sums (a world point shared by two chunks is bit-identical), 2 = exact sums + every quad grown in its
    /// own plane by tjPx screen pixels (covers a neighbour's T-vertex sliver).
    void setVoxFoundTJunction(int level, float px) {
        m_voxFoundTJunction = level < 0 ? 0 : (level > 2 ? 2 : level);
        if (px > 0.0f) m_voxFoundTjPx = px;
    }
    int voxFoundTJunction() const { return m_voxFoundTJunction; }
    float voxFoundTjPx() const { return m_voxFoundTjPx; }
    /// The pushed word: 0 = today, < 0 = exact sums only, > 0 = exact sums + the margin in NDC units per y pixel.
    float voxFoundTjWord() const;
    struct VoxFoundPoolStats {
        uint64_t partial = 0, full = 0;   // uploads so far
        int lastKind = 0;                 // 0 none, 1 full, 2 partial (the last upload)
        size_t lastFaceBytes = 0, lastClusterSlots = 0;
        double lastMs = 0.0;              // CPU time recording it (staging fill + commands)
        bool deviceLocal = false;
    };
    VoxFoundPoolStats voxFoundPoolStats() const { return m_voxFoundPoolStats; }
    bool voxFoundMdi() const { return m_voxFoundMdi; }
    /// F2.11: clusters and the faces their commands drew, read back from the most recently completed frame slot.
    /// {clusters, commands that draw, faces drawn}; waits for the queue. F2.15f: compacted, the commands are the
    /// appended (merged) ones.
    std::array<uint32_t, 3> voxFoundCullStats();
    /// F2.14: main-view faces drawn per pyramid level (direct path: last frame; indirect: last voxFoundCullStats()).
    std::vector<uint32_t> voxFoundFacesByLevel() const { return m_voxFoundFacesByLevel; }
    /// F2.16: the last whole re-upload of the preview's drawn lists (ms, CPU): faces, sprigs, cluster tables
    std::array<double, 3> voxFoundUploadMs() const { return m_voxFoundUploadMs; }
    float voxFoundFocalPx() const;   // focal length in pixels of this window (0.5 * height * proj[1][1])
    int voxFoundLodCode() const;     // VoxFound::lodScaleCode(the preview's pixels per voxel, voxFoundFocalPx())
    /// F2.4 shadow casters drawn by the last shadow passes: mid faces, near faces, mid sprigs.
    std::array<uint32_t, 3> voxFoundShadowCasters() const {
        return {m_voxFoundShadowFaces[0], m_voxFoundShadowFaces[1], m_voxFoundShadowSprigs};
    }
    /// F2.14 coarse casters: faces cast per level [mid, near][level 0-3] and each cascade's texel floor (last pass).
    std::array<std::array<uint32_t, 8>, 2> voxFoundShadowFacesByLevel() const { return m_voxFoundShadowFacesByLevel; }
    std::array<float, 2> voxFoundShadowFloor() const { return {m_voxFoundShadowFloor[0], m_voxFoundShadowFloor[1]}; }
    /// F2.14c: chunks whose sprigs were skipped last frame (wholly past the sprig handoff level).
    uint32_t voxFoundSprigChunksHandedOff() const { return m_voxFoundSprigChunksHandedOff; }
    /// F2.12 (§4.6 item 6): today's per-chunk caster test (distance from the cascade's fitted centre + margin) plus the
    /// light frustum, on the preview's chunks (faces mid + near, sprigs mid). Default on.
    void setVoxFoundShadowCull(bool on) { m_voxFoundShadowCull = on; }
    bool voxFoundShadowCull() const { return m_voxFoundShadowCull; }
    /// F2.12: the faces cast through the cluster cull pass per cascade (light frustum per cluster) + one indirect
    /// multidraw per cascade. Default OFF: measured +0.09..+0.36 ms whole frame at 3 of 5 gate poses (per-command cost).
    void setVoxFoundShadowMdi(bool on) { m_voxFoundShadowMdi = on; }
    bool voxFoundShadowMdi() const { return m_voxFoundShadowMdi; }
    /// F2.12: per cascade (0 mid, 1 near): {chunk ranges kept by the caster test, clusters drawn, faces drawn} (the
    /// cluster numbers read back from the most recently completed frame; waits for the queue).
    std::array<uint32_t, 3> voxFoundShadowCullStats(int cascade);

    // Gerstner swell (WaterSystemV3 Phase 2) - the shore band's ocean ring reads it. Amplitude 0 = flat.
    void setWaves(float amplitude, float wavelength, float windDirectionRadians);
    // Current swell settings as {amplitude, wavelength, windDirection}; zeroes if no pipeline.
    glm::vec3 waveSettings() const;

    // Wind SPEED in m/s (v4 W3). Drives the per-body profile: fetch-limited wave energy (SMB/CERC)
    // and Cox-Munk ripple roughness. Default 6.7 = Beaufort 4 mid-point = today's look.
    void setWindSpeed(float metresPerSecond);
    float windSpeed() const;

    // ── Water Appearance v4, W1 (docs/archive/Water.md) ───────────────────────────────────
    // Force a turbidity/roughness profile, bypassing per-body derivation. It reached the surface only through the old sea
    // sheet's per-column texture; since the sheet's deletion (WaterCore §55.2 W6.1b) it reaches the UNDERWATER FOG only
    // (the new water's look is the per-body record - water_look {body, ...}). `active = false` restores derivation.
    void setWaterLook(bool active, float turbidity, float roughness);
    // {active ? 1 : 0, turbidity, roughness}.
    glm::vec3 waterLook() const;

    // ── Screen-space reflection on water (v4 W4) ──────────────────────────────────────────────
    // Marches the scene depth buffer the water pass already binds, falling back to the procedural
    // sky wherever the ray leaves the screen or finds nothing. OFF reproduces the pre-W4 look
    // exactly (sky reflection only), which makes it the A/B control for before/after captures and
    // the escape hatch if it misbehaves. Water can cover the whole screen, so this is the one
    // v4 item with real per-fragment cost — measure in Release.
    void setWaterSsr(bool on) { m_waterSsrEnabled = on; }

    bool waterSsr() const { return m_waterSsrEnabled; }

    // Is the camera under water, and how far? Returns 0 above the surface, 1 fully submerged, and
    // fades across a short band so breaking the surface doesn't pop. `depthBelow` receives how far
    // under the surface the eye is (world units, 0 when above). Drives the underwater fog overlay.
    // (WaterSystemV3 Phase 1 item 5.)
    float cameraSubmergence(float& depthBelow) const;

    // Lightweight VFX particle system (spell bursts, etc.).
    VfxSystem* getVfxSystem() { return vfxSystem.get(); }
    VfxDirector* getVfxDirector() { return vfxDirector.get(); }
    void updateVfx(float dt); // tick VFX director + integrate particles (call once per frame)

    // Custom UI system (non-ImGui menus)
    /// Create and initialize the UISystem. Must be called after construction.
    bool initUISystem();
    UI::UISystem* getUISystem() { return m_uiSystem.get(); }

    /// M5.1 GI probe field. Default OFF: this increment exists to be MEASURED before it ships.
    /// THE CAMERA'S OWN CHARACTER (Ravenmere G-147). While the camera sits inside this
    /// character's body capsule it fades smoothly, then is dropped from the MAIN pass at contact,
    /// so its mesh cannot fill or clip through the near plane. That happens two ways and this
    /// covers both: the MmoRig switches to an eye
    /// view when the boom zooms under 1 u, and the boom is also shortened by wall collision, which
    /// can push the camera into the torso with no zoom at all.
    /// It stays in the SHADOW pass, so the player still casts a shadow — which is what you see in
    /// every game that hides the body in first person.
    /// `radius` is the body capsule inflated a little for the near plane; `height` its full height.
    ///
    /// A PROVIDER, not a pointer: the host reassigns its player character on every scene load and
    /// nulls it on unload, so anything captured once at startup is null in a multi-scene game and
    /// stale after the first transition. Resolved once per frame.
    using CameraOwnerProvider = std::function<Scene::RagdollCharacter*()>;
    void setCameraOwnerProvider(CameraOwnerProvider p, float radius = 0.55f, float height = 1.8f) {
        m_cameraOwnerProvider = std::move(p);
        m_cameraOwnerRadius = radius;
        m_cameraOwnerHeight = height;
    }
    /// True on the last frame the owner was suppressed — so a harness can assert it, rather than
    /// a human squinting at a screenshot.
    bool cameraOwnerHidden() const { return m_cameraOwnerHidden; }
    /// Last-frame owner opacity after the geometric near-camera fade (0 hidden, 1 opaque).
    float cameraOwnerAlpha() const { return m_cameraOwnerAlpha; }

    void setGiEnabled(bool on) { m_giEnabled = on; }
    bool getGiEnabled() const { return m_giEnabled; }
    bool giAvailable() const { return m_giProbes != nullptr; }

    /// Shared HUD data-binding context. Hosts (editor Application, standalone game)
    /// register named providers here; the render loop applies them to the "hud"
    /// screen each frame before drawing (single source of truth). See docs/HudSystem.md.
    UI::HudDataContext& hudData() { return m_hudData; }
    
    // Render UI elements (must be called between ImGui::NewFrame and ImGui::Render)
    void renderUI();

    // Viewport texture for editor docking (offscreen scene image)
    VkImageView getViewportImageView() const;
    VkSampler getViewportSampler() const;

    // Frame state accessors
    void setFrameStartTime(std::chrono::high_resolution_clock::time_point time) { frameStartTime = time; }
    /// Draw the atmospheric sky + sun + moon. Called FIRST inside the scene pass, with depth test
    /// and write disabled, so it fills the frame and geometry draws over it. Sets its own viewport
    /// and scissor because it runs before the pass's main dynamic-state setup.
    void drawSky(VkCommandBuffer cmd, const glm::mat4* viewOverride = nullptr);   // S7: the reflection pass passes its view

    // ---- Exposure + tone curve (live-tunable; POST /api/debug/tonemap) --------------------------
    // The atmosphere returns physical RADIANCE, so exposure is the unit conversion that makes it
    // visible at all rather than an optional grade. Live-settable because calibrating it against a
    // rebuild cycle would be unbearable: the whole point is to measure, adjust, measure.
    /// The sky's celestial bodies. Replacing the list takes effect on the next frame -- the
    /// bodies are placed and uploaded per frame, so nothing needs a rebuild or a relight.
    /// Point an item-effect system at this renderer: its VFX system for particles and the
    /// LightManager for its lights (create / move / remove). One wiring for the editor and the
    /// shipped game - the shipped game had none, so no held flame could burn there.
    void wireItemEffects(Core::ItemEffectSystem& fx);

    void setSkyBodies(const SkyBodies& s) {
        m_skyBodies = s;
        m_dayNightCycle.setLatitudeDeg(s.latitudeDeg);
        m_dayNightCycle.setLunarCycleDays(s.lunarCycleDays);
        m_authoredExposure = s.exposure;
        m_authoredTonemapCurve = s.tonemapCurve;
        m_exposure = s.exposure;
        m_tonemapCurve = s.tonemapCurve;
        m_exposureDebugOverride = false;
    }
    const SkyBodies& getSkyBodies() const { return m_skyBodies; }
    /// Unit vector TOWARD the first reflective body (the moon), from the sky bodies - the one source
    /// for where the moon is (G-164). Falls back to the day/night cycle's moon when the sky has no
    /// reflective body.
    glm::vec3 skyMoonToward() const;
    SkyBodies& getSkyBodiesMutable() { return m_skyBodies; }

    /// Sky pass on/off. Exists so the pass can be MEASURED: it is a full-screen raymarch and
    /// the only way to know what it costs is to render the same pose without it. Default ON;
    /// with it off the scene clears to the DayNightCycle colour, as it did before the pass.
    void setSkyEnabled(bool on) { m_skyEnabled = on; }
    bool getSkyEnabled() const { return m_skyEnabled; }

    void setExposure(float e) { m_exposure = (e > 0.0f) ? e : 1.0f; m_exposureDebugOverride = true; }
    float getExposure() const { return m_exposure; }
    float getAuthoredExposure() const { return m_authoredExposure; }
    int getAuthoredTonemapCurve() const { return m_authoredTonemapCurve; }
    bool hasExposureDebugOverride() const { return m_exposureDebugOverride; }
    void setTonemapCurve(int c) { m_tonemapCurve = c; m_exposureDebugOverride = true; }
    /// Back to the authored exposure and curve; metered exposure may run again.
    void clearExposureOverride() { m_exposure = m_authoredExposure; m_tonemapCurve = m_authoredTonemapCurve;
                                   m_exposureDebugOverride = false; }
    // Bloom (shaders/bloom.frag, a downsample / upsample pyramid). Where the intensity comes from:
    //   - the quality setting (`bloom.enabled`, `bloom.intensity`), unless
    //   - POST /api/debug/tonemap set "bloom" (a debug override; "bloom": null clears it).
    // The quality-sourced value is dropped while a debug view or the linear control curve is on,
    // so measurements read the scene, not the glow (LookQualityPlan G5). A debug override is not.
    // Threshold, knee and clamp are in POST-EXPOSURE units (1.0 = clips a linear display).
    void setBloom(float intensity, float threshold, float knee) {
        if (intensity >= 0.0f) { m_bloomIntensity = intensity; m_bloomDebugOverride = true; }
        if (threshold > 0.0f) m_bloomThreshold = threshold;
        if (knee >= 0.0f) m_bloomKnee = knee;
    }
    void clearBloomOverride() { m_bloomDebugOverride = false; m_bloomIntensity = 0.0f; }
    bool hasBloomOverride() const { return m_bloomDebugOverride; }
    float getBloomIntensity() const { return m_bloomIntensity; }
    float getBloomThreshold() const { return m_bloomThreshold; }
    float getBloomKnee() const { return m_bloomKnee; }
    /// Upsample tent radius in texels of the level being upsampled. 1.0 = shipped.
    void  setBloomRadiusScale(float s);
    float getBloomRadiusScale() const { return m_bloomRadiusScale; }
    /// The most one bright-pass tap may add above the threshold. A huge value removes the bound.
    void  setBloomClampMul(float c);
    float getBloomClampMul() const { return m_bloomClampMul; }
    /// Tone-map dither override in 8-bit steps; negative = follow the quality setting.
    void  setDitherOverride(float steps) { m_ditherOverride = steps; }
    float getDitherOverride() const { return m_ditherOverride; }
    /// Metered exposure (quality `exposure.auto`). Each frame: meter the scene's centre-weighted mean
    /// luminance, take the factor `key / brightness` held between a minimum and a maximum, multiply
    /// the AUTHORED exposure by it, ease toward that. Inactive (and the exposure returned to the
    /// authored value) while the knob is off, while POST /api/debug/tonemap holds an exposure or
    /// curve, or while a debug view is on. `lo`/`hi`/`target` are exposures; `brightness` is the
    /// metered luminance in the units the key is written in.
    struct AutoExposureState { bool active = false; bool metered = false; float luminance = 0.0f;
                               float brightness = 0.0f; float factor = 1.0f;
                               float target = 0.0f; float lo = 0.0f; float hi = 0.0f; };
    const AutoExposureState& getAutoExposureState() const { return m_autoExposure; }
    /// Temporal resolve: whether it is asked for this frame, and drop its history (camera cut, scene change).
    bool isTaaOn() const { return m_taa.on; }
    glm::vec2 getTaaJitter() const { return m_taa.jitter; }
    void resetTaaHistory() { m_taa.havePrev = false; }
    /// Debug: hold the jitter on one sample of the cycle (1..count); 0 = cycle as normal. With the
    /// point-sample switch this shows one raw sub-pixel frame, so a script can average the cycle into
    /// a supersampled ground truth (tools/look_taa.py --truth).
    void setTaaPinSample(int sample) { m_taaPinSample = sample < 0 ? 0 : sample; }
    int  getTaaPinSample() const { return m_taaPinSample; }
    bool taaRanLastFrame() const;
    /// P3b: is tiled light culling on, and the last frame's mean lights per tile.
    bool lightTilesOn() const { return m_lightTilesOn; }
    float lightTilesMeanPerTile() const { return m_lightTilesMeanPerTile100 / 100.0f; }
    void setTaaPointSample(bool on);
    bool getTaaPointSample() const;
    void setTaaDebug(int bits);
    int  getTaaDebug() const;
    bool taaHistoryWasValid() const;
    void  setAutoExposureKey(float k) { if (k > 0.0f) m_autoExposureKey = k; }
    float getAutoExposureKey() const { return m_autoExposureKey; }
    /// Factor limits (times the authored exposure). Test/calibration hooks; the defaults are in the .cpp.
    void  setAutoExposureLimits(float mn, float mx) { if (mn > 0.0f) m_autoExposureMin = mn;
                                                      if (mx > 0.0f) m_autoExposureMax = mx; }
    float getAutoExposureMin() const { return m_autoExposureMin; }
    float getAutoExposureMax() const { return m_autoExposureMax; }
    /// What the last composite actually used (after the quality setting and the G5 bypass).
    float getAppliedBloom() const { return m_appliedBloom; }
    float getAppliedDither() const { return m_appliedDither; }
    int  getTonemapCurve() const { return m_tonemapCurve; }

    void setCachedViewMatrix(const glm::mat4& view) { cachedViewMatrix = view; }
    /// The RENDER view matrix: camera-RELATIVE (eye at the origin, rotation
    /// only) for float precision at continental coordinates — the GPU gets
    /// (world - cameraPos). Do NOT project absolute world positions through
    /// this; use getWorldViewMatrix() for that.
    const glm::mat4& getCachedViewMatrix() const { return cachedViewMatrix; }
    const glm::mat4& getCachedProjectionMatrix() const { return cachedProjectionMatrix; }

    /// View matrix in ABSOLUTE world space, for CPU-side world->screen
    /// projection (UI overlays: speech bubbles, interaction prompts, combat
    /// nameplates). Projecting through the camera-relative render matrix put
    /// every absolute position "behind the camera" — world overlays silently
    /// vanished (measured 3/3 rejections). Anything doing worldToScreen wants
    /// THIS one.
    glm::mat4 getWorldViewMatrix() const;
    void setProjectionMatrixNeedsUpdate(bool needsUpdate) { projectionMatrixNeedsUpdate = needsUpdate; }
    
    uint32_t getCurrentFrame() const { return currentFrame; }

    /// Get the swapchain image index that was last rendered and presented.
    uint32_t getLastImageIndex() const { return m_lastImageIndex; }

    /// Enable the automation/editor screenshot readback path. While enabled, the
    /// final swapchain image (including ImGui and game HUD) is copied into a
    /// per-frame host-visible buffer before presentation. Keeping this opt-in
    /// avoids a full-frame transfer in ordinary player launches.
    void setScreenshotCaptureEnabled(bool enabled);
    /// Why the last captureScreenshot() returned no pixels (window minimized, no frame yet, allocation failed...).
    const std::string& screenshotError() const { return m_screenshotError; }

    /// Capture the most recently completed frame as RGBA pixel data.
    /// Returns an empty vector until at least one enabled frame has completed.
    /// Must be called from the main thread.
    /// Output: width*height*4 bytes of RGBA data, top-to-bottom row order.
    std::vector<uint8_t> captureScreenshot();

    /// Swapchain dimensions for captureScreenshot consumers that don't hold a
    /// VulkanDevice (the standalone test API's screenshot endpoint).
    glm::uvec2 getSwapChainSize() const;

private:
    double m_dirtyChunkBudgetMs = 6.0;   // see setDirtyChunkBudgetMs
    std::vector<Core::VoxFound::EmissiveLight> m_voxFoundEmissive;   // D4 follow-up (U3.2)
    bool m_vfMirror = false;                                           // S3
    StructureChunkSource m_structChunkSource;                         // S12
    glm::vec3 m_vfMirrorPoint{0.0f}, m_vfMirrorNormal{0.0f, 0.0f, 1.0f};
    // D4 follow-up: the near field's DRAWN chunks are the switched world's (Preview chunks with faces) -- the far
    // terrain coverage, the far-tree residency mask and the LOD tree hand-off read them (they read today's Chunks'
    // instance counts until D4). Rebuilt when the preview's revision moves.
    uint64_t m_vfDrawnRevision = ~0ull;
    const void* m_vfDrawnPreview = nullptr;
    std::unordered_set<uint64_t> m_vfDrawnChunks, m_vfDrawnColumns;
    void refreshVoxFoundDrawn();
public:
    bool voxFoundChunkDrawn(const glm::ivec3& chunk);
    bool voxFoundColumnDrawn(int cx, int cz);
private:
    size_t m_flamingBurning = 0;
    const std::vector<std::unique_ptr<Scene::Entity>>* entities = nullptr;
    Core::NPCManager* m_npcManager = nullptr;

    // Grass interaction displacers (docs/VegetationWindPlan.md Phase 4 v1). Per-character
    // state so the push has an eased attack/release envelope — stateless on/off popped the
    // grass upright the frame a character left. Keyed by the character pointer; entries fade
    // out and self-erase once the envelope decays, so despawns can't leak.
    struct GrassDisplacerState {
        glm::vec3 pos{0.0f};
        float     envelope = 0.0f;   // 0..1 eased strength
        bool      present  = false;  // seen this frame
    };
    std::unordered_map<const void*, GrassDisplacerState> m_grassDispStates;
    float m_grassDispLastTime = -1.0f;   // elapsedTime of the previous displacer tick
    std::unique_ptr<UI::UISystem> m_uiSystem;
    UI::HudDataContext m_hudData;

    // U3.2: light IDs owned by emissive voxels, plus a hash of the emitter set so the union is
    // reconciled on CHANGE rather than rebuilt per frame (which would churn IDs and defeat U3.1's
    // stable id tie-break).
    // M5.1: indirect-light probe field. A RENDER CACHE keyed on world position -- never persisted,
    // never per chunk (see the M3-REDESIGN contradiction note in the plan).
    std::unique_ptr<GiProbeField> m_giProbes;
    CameraOwnerProvider m_cameraOwnerProvider;   // G-147: hidden while the camera is inside it
    const void* m_cameraOwnerThisFrame = nullptr;  // the owner buildCharacterFrameData judged (its held items follow)
    float m_cameraOwnerRadius = 0.55f;
    float m_cameraOwnerHeight = 1.8f;
    bool  m_cameraOwnerHidden = false;
    float m_cameraOwnerAlpha = 1.0f;
    bool m_giEnabled = true;    // THE ambient source since G-141 (2026-09-17); POST /api/debug/gi is the kill switch

    std::vector<int> m_emissiveLightIds;
    std::map<std::pair<uint64_t, int>, int> m_floraLightIds;   // §3.12 (2d.3)
    std::vector<uint64_t> m_emissiveLightIdentities;
    size_t           m_emissiveLightHash = 0;
    double           m_emissiveCircuitTime = 0.0;
    std::function<bool(const std::string&)> m_emissiveCircuitStoryResolver;
public:
    /// CPU cost of the emissive-voxel light reconcile in updateVfx (I3, light_stats cpu_ms). The
    /// hash walks every chunk's emitter list EVERY frame; the rebuild re-registers all emissive
    /// lights whenever any emitter changed.
    struct EmitterReconcileStats {
        double hashMs = 0.0;          // last frame's hash pass
        double lastRebuildMs = 0.0;   // the most recent remove-all + re-add
        uint64_t rebuilds = 0;
        size_t emitters = 0;          // emitters found by the last hash pass
    };
    const EmitterReconcileStats& getEmitterReconcileStats() const { return m_emitterStats; }
private:
    EmitterReconcileStats m_emitterStats;
    TierDrawStats m_tierDrawStats;       // accumulating this frame
    TierDrawStats m_tierDrawStatsLast;   // published at the end of drawFrame
    std::vector<TierRanges::Run> m_tierRunScratch;   // reused by masked draws (no per-chunk alloc)
    CpuTimingRecorder m_cpuTiming{240};              // I7 CPU scopes of drawFrame
    uint64_t m_cpuFrameSerial = 0;
    bool m_depthPrepassRan = false;                  // P-DP: did the prepass run last frame

    // Rendering subsystems
    // P-DP (docs/PerfProgram2026-09.md): the static pass can run as a depth prepass followed by a
    // shading pass that reuses the SAME culled chunk list. Normal = the original single pass.
    enum class StaticDrawPass { Normal, DepthPrepass, ShadeAfterPrepass };
    size_t renderStaticGeometry(StaticDrawPass pass = StaticDrawPass::Normal);
    void renderTransparentGeometryOIT(uint32_t frameIndex);
    void renderMirrorGeometry(uint32_t frameIndex);
    void renderReflectionPass(uint32_t frameIndex);
    bool scanForMirrorVoxels(); // Returns true if any mirror voxels found in visible chunks
    void renderDynamicSubcubes();
    void renderEntities(VkCommandBuffer commandBuffer);
    // Draw all instanced characters (player + animated NPCs) with the given view-projection
    // and pipeline. Used both for the main pass and the mirror reflection pass (which passes
    // the reflected view-projection + the FRONT_BIT reflection pipeline). Consumes the
    // per-frame batch list built ONCE by buildCharacterFrameData() — see that method.
    /// `translucentPass` selects which half of the batched characters to draw:
    /// false = the opaque ones (default), true = those with alpha < 1, which run
    /// through the blend-enabled pipeline afterwards.
    void renderInstancedCharacters(VkCommandBuffer commandBuffer, const glm::mat4& viewProj,
                                   VkPipeline pipeline, CharacterPassVisibility visibility,
                                   bool translucentPass = false);
    /// One cascade's caster pass. `map` = which shadow map to render into; `cascade`
    /// selects the caster policy: 0 = MID (chunks + characters + kinematic + dynamic +
    /// foliage; GPU-driven multidraw; D1 stats), 1 = NEAR (tight margin; grass casts ONLY
    /// here), 2 = FAR (chunks via multidraw + the cached far-tile and tree-mesh caster
    /// lists; recorded on a cadence — see the drawFrame call site).
    static constexpr int kCascadeMid = 0, kCascadeNear = 1, kCascadeFar = 2;
    void renderShadowPass(VkCommandBuffer commandBuffer, ShadowMap& map,
                          const glm::mat4& lightSpaceMatrix,
                          const glm::vec3& cullCenter, float cullRadius, int cascade);
    /// Last frame's assembled far-field draw lists, replayed by the far cascade's caster
    /// pass (the shadow pass records BEFORE renderFarTerrain assembles this frame's lists;
    /// one frame of staleness is invisible at 0.9 u/texel).
    std::vector<FarTerrainRenderPipeline::TileDraw> m_cachedFarTileDraws;
    uint64_t m_farTerrainGenEpoch = 0;   // 58 item 3: the streaming generation the far field was built for
    std::vector<TreeLodRenderPipeline::MeshDraw>    m_cachedTreeMeshDraws;

    // ---- Character batching (docs/CharacterPipelineScaling.md Tier 1) --------------
    // Cull, sort and batch every character ONCE per frame, before the shadow pass.
    // Previously each pass re-walked every character in the world with no visibility
    // test and re-uploaded a byte-identical instance buffer. Now: characters outside
    // both frusta (or past the distance limit) are skipped entirely, the survivors are
    // batched nearest-first so a budget overrun drops the FAR ones, and the buffer is
    // uploaded once. Each pass then draws only the subset flagged visible for it.
    void buildCharacterFrameData(const glm::mat4& cameraViewProj,
                                 const glm::mat4& lightSpaceMatrix);

    struct CharacterBatch {
        glm::mat4 model;
        uint32_t  firstInstance = 0;
        uint32_t  instanceCount = 0;
        glm::vec4 bakedLight{1.0f};
        int       charIndex = -1;   ///< index into m_charVisibleMain / m_charVisibleShadow
    };
    std::vector<CharacterBatch> m_charBatches;   ///< per BONE GROUP — shadow pass

    /// Per CHARACTER — main pass. All of a character's parts are contiguous in the
    /// instance buffer and each carries its own bone index, so the whole character is
    /// one draw. The shadow pass still needs the per-group list above: its pipeline has
    /// no descriptor sets, and giving it the shared set would bind the shadow map as a
    /// sampler while rendering into it. Collapsing the shadow pass needs its own
    /// bone-only descriptor set — a follow-up (CharacterPipelineScaling P2.2b).
    struct CharacterDraw {
        uint32_t  firstInstance = 0;
        uint32_t  instanceCount = 0;
        glm::vec4 bakedLight{1.0f};
        int       charIndex = -1;
        uint32_t  boneBase = 0;   ///< added to each instance's local bone index
        bool      translucent = false;  ///< alpha < 1: drawn after the opaque pass
    };
    std::vector<CharacterDraw> m_charDrawsMain;
    std::vector<glm::mat4>     m_charBoneTransforms;

    // Per-character instance blob cache. A part's offset/scale/color/surface never change —
    // animation only writes worldPos/worldRot — so the whole instance payload is static
    // and was being rebuilt every frame by gathering from the 112-byte-stride
    // RagdollPart array (measured 9.5 ms at 1030 characters). Cached here and memcpy'd
    // instead. boneIndex in the blob is a LOCAL group ordinal; the shader adds a
    // per-draw boneBase, which keeps the blob valid even as the frame's bone-SSBO
    // layout changes.
    struct CharacterBlob {
        uint32_t version = 0;      ///< RagdollCharacter::partsVersion() it was built from
        int      lod = -1;
        std::vector<CharacterInstanceData> instances;
        std::vector<int> groupOrder;   ///< boneGroupId per local bone index
        /// {start,count} into `instances` per local bone index. Precomputed because
        /// re-deriving it per frame means scanning every instance, which is exactly the
        /// O(parts) work the blob exists to avoid.
        std::vector<std::pair<uint32_t, uint32_t>> groupSpans;
    };
    std::unordered_map<const Scene::RagdollCharacter*, CharacterBlob> m_charBlobs;
    const CharacterBlob& getCharacterBlob(const Scene::RagdollCharacter* ch, int lod);
    std::vector<uint8_t> m_charVisibleMain;    ///< per character: in the camera frustum
    std::vector<uint8_t> m_charVisibleShadow;  ///< per character: in the light frustum
    CharacterRenderStats m_charStats;
    // Reused across frames so the per-part instance vector is not reallocated every
    // frame (100 characters = 102,400 entries = ~4 MB).
    std::vector<CharacterInstanceData> m_charInstanceScratch;
    size_t   m_charInstanceHighWater = 0;
    uint32_t m_charInstanceCapacity = kCharacterInstanceCapacity;
    float    m_charCullDistance     = CharacterLodDefaults{}.cullDistance;
    float    m_charShadowDistance   = 0.0f;   ///< 0 = no limit
    bool     m_shadowCharactersEnabled = true;
    float    m_charLod1Distance = CharacterLodDefaults{}.lod1Distance;
    float    m_charLod2Distance = CharacterLodDefaults{}.lod2Distance;
    float    m_lodViewScale = 1.0f;   ///< C1: screen-space correction, 1.0 at reference config

    /// LOD level for a squared camera distance. 0 = full part set.
    /// Screen-space aware: thresholds scale with resolution/FOV so a character that covers
    /// the same number of pixels gets the same LOD level regardless of the view. The legacy
    /// world-unit path is kept for A/B (s_screenSpaceLod=false) and is what the
    /// characterization tests pin.
    int lodForDistanceSq(float distSq) const {
        return Core::LodService::characterLodLevel(
            distSq, m_charLod1Distance, m_charLod2Distance,
            s_screenSpaceLod ? lodViewScale() : 1.0f);
    }

    /// Effective cull distance after the same screen-space correction.
    float effectiveCharacterCullDistance() const {
        return m_charCullDistance * (s_screenSpaceLod ? lodViewScale() : 1.0f);
    }

    /// Recompute the view scale. `fovYDegrees` is 45 today (Camera.h) but is a parameter so
    /// a configurable FOV changes LOD correctly for free.
    void updateLodView(float viewportHeight, float fovYDegrees) {
        // s_forcedViewScale (> 0) pins the scale for live verification: at the reference
        // config the correction is inert by construction, so a runtime capture there proves
        // nothing about the scaling path. POST /api/debug/screen_space_lod {"force_scale":2.0}.
        m_lodViewScale = s_forcedViewScale > 0.0f
            ? s_forcedViewScale
            : Core::LodService::viewScaleVsReference(viewportHeight, fovYDegrees);
    }



    /// The scale the render path should apply to any re-homed world-unit radius this frame.
    /// 1.0 when the correction is disabled or when at the reference config.
    float screenSpaceLodScale() const { return s_screenSpaceLod ? lodViewScale() : 1.0f; }
    // Conservative model-space bound used for the per-character cull sphere. Cheap and
    // O(1): a real per-frame AABB would mean walking every part, which is the work the
    // cull exists to avoid. Oversized on purpose — it can only cull too little.
    static constexpr float kCharacterCullRadius = 6.0f;

    // Dependencies (non-owning pointers)
    Vulkan::VulkanDevice* vulkanDevice;
    Vulkan::RenderPipeline* renderPipeline;
    Vulkan::RenderPipeline* dynamicRenderPipeline;
    std::unique_ptr<ShadowMap> shadowMap;
    /// Near shadow cascade map (4096² over ~40 u — 0.0195 u/texel). Same ShadowMap class,
    /// second instance; its light matrix is fitted per frame alongside the mid map's.
    std::unique_ptr<ShadowMap> shadowMapNear;
    /// One fitted shadow volume (the fit used to live inline in drawFrame; extracted so the
    /// near cascade reuses the identical math — sphere fit, caster margin, texel snap, guard).
    struct ShadowFit {
        glm::mat4 lightSpaceMatrix{1.0f};
        glm::vec3 cullCenterAbs{0.0f};   ///< absolute world (chunk culling)
        float     cullRadius = 1.0f;
        float     depthRange = 1.0f;     ///< ortho depth span (world-unit bias conversion)
        float     texelWorld = 0.0f;     ///< world size of one map texel
    };
    ShadowFit fitShadowVolume(float maxShadowDist, float mapSize, const glm::dvec3& camWorld,
                              const glm::vec3& sunDirection) const;
    glm::mat4 m_nearLightSpaceMatrix{1.0f};
    glm::vec3 m_nearShadowCullCenter{0.0f};
    float     m_nearShadowCullRadius = 1.0f;
    float     m_nearShadowTexelWorld = 0.0f;
    /// Far cascade map + per-frame state. The caster pass records only every
    /// s_farShadowCadence frames (m_farShadowFrameCounter); the map persists between.
    std::unique_ptr<ShadowMap> shadowMapFar;
    glm::mat4 m_farLightSpaceMatrix{1.0f};
    glm::vec3 m_farShadowCullCenter{0.0f};
    float     m_farShadowCullRadius = 1.0f;
    int       m_farShadowFrameCounter = 0;
    // Latched-fit state: the camera the fit matrix is relative to, and whether this frame
    // records the caster pass. Between cadence refits the scene samples the map through
    // the LATCHED matrix rebased only for camera translation — never a fresh fit, whose
    // center swings with camera rotation and shears the sample window off the stale map
    // (the far-field shadow flicker fixed 2026-08-21).
    glm::dvec3 m_farFitCamWorld{0.0};
    float      m_farFitDepthRange = 1.0f;
    float      m_farFitDist = 0.0f;
    bool       m_farFitValid = false;
    bool       m_farRenderThisFrame = false;
    std::unique_ptr<PostProcessor> postProcessor;
    std::unique_ptr<GpuProfiler> gpuProfiler;
    // D1 shadow-pass diagnosis: chunks/instances drawn by the shadow pass this frame (stashed here
    // because lastFrameStats is reset after the shadow pass runs). See docs/archive/RenderDensityPlan.md.
    int m_shadowChunksDrawn = 0;
    long long m_shadowInstancesDrawn = 0;
    int m_shadowMultidrawCalls = 0;
    // Near-cascade caster counts (docs/NearShadowCascade.md) — kept separate so the mid
    // cascade's D1 diagnostics stay comparable with their historical record.
    int m_nearShadowChunksDrawn = 0;
    long long m_nearShadowInstancesDrawn = 0;
    // Far-cascade debug counters (/api/debug/lod_report far_shadow block): -1 = the far
    // pass has never recorded. Written on recording frames only (cadence).
    int m_farShadowChunksDrawn = -1;
    int m_farShadowTileCasters = -1;
    int m_farShadowTreeCasters = -1;
    // Vegetation shadow CASTER counts. Must live here, not written straight into
    // lastFrameStats: drawFrame() clears lastFrameStats AFTER the shadow pass and
    // repopulates it from these members (see the note in renderShadowPass).
    float m_shadowTexelWorld = 0.0f;  ///< 2*fittedRadius/mapWidth — drives the grass shadow clamp
    int m_shadowGrassChunks = 0;
    int m_shadowFoliageChunks = 0;
    int m_lodRebuiltLastFrame = 0;   ///< C5: chunks re-meshed for LOD last frame   ///< C2: vkCmdDrawIndexedIndirect calls issued this frame
    glm::ivec3 m_farLodLastScanChunk{INT_MIN};   ///< C3.3: rescan only on a chunk crossing
    bool m_farLodScanIncomplete = false;          ///< budget was hit; more may remain
    uint64_t m_farLodCacheRevision = ~0ull;       ///< EvictedLodCache::revision at last scan (also rescan when it moves — a chunk can evict while the camera is stationary)
    std::vector<glm::ivec3> m_farLodCandidates;   ///< chunks with persisted pyramids OR in-memory evicted LODs
    std::vector<std::unique_ptr<FarLodChunk>> m_farLod;   ///< C3.3: non-resident chunks served from the persisted pyramid
    UI::ImGuiRenderer* imguiRenderer;
    UI::WindowManager* windowManager;
    Input::InputManager* inputManager;
    Camera* camera;
    ChunkManager* chunkManager;

    // ---- M1b: sub-voxel occupancy, mirrored to the GPU for the lighting rebuild ----
    // Source of truth stays Physics::VoxelOccupancyGrid on each Chunk; this only mirrors it.
    // A chunk is re-flattened only when its grid's revision() moves, so an edit in one chunk
    // does not re-walk every resident chunk.
    std::unique_ptr<VoxelLightOccupancyGpu> m_lightOccupancy;
    /// Keyed by chunk WORLD ORIGIN, not directory slot — the box moves with the viewer, so a slot
    /// is not a stable identity for a chunk.
    struct LightOccOriginHash {
        size_t operator()(const glm::ivec3& v) const noexcept {
            return (static_cast<size_t>(v.x) * 73856093u) ^ (static_cast<size_t>(v.y) * 19349663u)
                 ^ (static_cast<size_t>(v.z) * 83492791u);
        }
    };
    std::unordered_map<glm::ivec3, uint32_t, LightOccOriginHash> m_lightOccRevisions;
    const VoxFoundOccupancySource* m_voxFoundOcc = nullptr;   // F7.3b
    bool m_voxFoundOccStub = false;
    size_t m_lightOccLoadedChunks = 0;   ///< chunks resident in ChunkManager last scan
    size_t m_lightOccOutOfBox = 0;       ///< loaded but outside the directory box -> NOT occluding
    size_t m_lightOccEditBacklog = 0;      ///< edited resident chunks still waiting for a repack
    size_t m_lightOccResidencyBacklog = 0; ///< newly loaded chunks still waiting for first residency
    uint64_t m_lightOccJobSkips = 0;       ///< repack passes skipped while an async job held the chunk write lock
    glm::vec3 m_lightOccCentreSource{0.0f};   ///< what was fed to setViewCentre last frame
    // U1: the frame's sun and atmosphere-ambient colours, cached for CPU-side consumers that shade
    // outside a scene shader (currently the debris particle sampler). Kept here rather than
    // re-derived, so debris cannot drift from what the shaders were given.
    glm::vec3 m_lastSunColor{1.0f};
    glm::vec3 m_lastAmbientColor{0.0f};
    /// Re-flatten changed chunks (budgeted), drop departed ones, and flush once. Chunks not yet
    /// uploaded report "not solid", i.e. they degrade to NO OCCLUSION — never to wrong geometry.
    void updateLightOccupancy();

    const Core::Water::WaterSurfaceField* m_waterShoreField = nullptr;   // Phase G
    const Core::Water::WaterSurfaceField* m_waterFineField = nullptr;    // G4
    std::function<Core::Water::WaterLook(int, int, float)> m_waterLookResolver;   // G3
    std::function<float(const glm::vec3&)> m_waterDepthQuery;                     // 52 W4.1
    // v4 W1 water-look override (see setWaterLook). Neutral values = today's look exactly.
    bool  m_waterLookActive = false;
    float m_waterLookTurbidity = 0.0f;
    float m_waterLookRoughness = 1.0f;
    bool  m_waterSsrEnabled = true;   // v4 W4; POST /api/debug/water_ssr toggles it
    Utils::PerformanceMonitor* performanceMonitor;
    PerformanceProfiler* performanceProfiler;
    RaycastVisualizer* raycastVisualizer;
    ScriptingSystem* scriptingSystem;
    
    // Render state
    bool showScriptingConsole = false;
    bool showLightingControls = false;
    bool showProfiler = false;
    uint32_t currentFrame = 0;
    float maxChunkRenderDistance = 1000.0f;
    float chunkInclusionDistance = 2000.0f;
    bool debugModeEnabled = false;  // Toggle for debug visualization
    uint32_t debugVisualizationMode = 0;  // 0=wireframe, 1=normals, 2=hierarchy, 3=uv, 4=emissive
    bool raycastVisualizationEnabled = false;  // Toggle for raycast visualization
    float ambientLightStrength = 1.0f; // Default brightness multiplier
    // Exposure default: the atmosphere's noon sunlit diffuse radiance lands near 0.1, so roughly a
    // 6x scale puts a lit surface in the middle of the display range before AgX rolls the top off.
    // Calibrated by measurement (tools/lighting_stats.py), not by eye.
    // The sky's suns and moons. Defaults to one sun + one moon, so an unconfigured world is
    // unchanged; extra bodies are configuration (graphics/CelestialBody.h).
    SkyBodies m_skyBodies = SkyBodies::defaultSky();
    // Direction TOWARD the primary star. The sky pass scatters against THIS, not against
    // sunDirection -- which now tracks whichever body owns the shadow cascades and becomes
    // the moon at night. Using the latter renders a daylight sky at midnight.
    glm::vec3 m_skyStarDir{0.0f, 1.0f, 0.0f};
    bool m_skyEnabled = true;   ///< see setSkyEnabled (measurement instrument)
    float m_bloomIntensity = 0.0f;     // the DEBUG value; used only while m_bloomDebugOverride
    bool  m_bloomDebugOverride = false;
    float m_bloomThreshold = 1.0f;
    float m_bloomKnee = 0.0f;
    float m_bloomRadiusScale = 1.0f;
    float m_bloomClampMul = 0.5f;
    float m_ditherOverride = -1.0f;    // < 0 = follow the quality setting
    // Temporal resolve state (LookQualityPlan P2a): this frame's jitter and what the reprojection
    // needs of the last one.
    struct TaaState { bool on = false; bool havePrev = false; uint32_t frame = 0;
                      glm::vec2 jitter{0.0f}; glm::vec2 prevJitter{0.0f};
                      glm::dmat4 prevViewProj{1.0}; glm::dvec3 prevCamera{0.0};
                      // For the mover velocity pass, valid for this frame only: last frame's jittered
                      // viewProj, how far the camera moved since, and last frame's jitter.
                      glm::mat4 velPrevViewProj{1.0f}; glm::vec3 velCameraDelta{0.0f};
                      glm::vec2 velPrevJitter{0.0f}; bool velValid = false; };
    TaaState m_taa;
    // Screen effects (LookQualityPlan P3-P7): last frame's matrices for the readers of last frame's
    // contact / reflection images, kept every frame whether or not the temporal resolve is on.
    struct FxPrev { glm::dmat4 viewProj{1.0}; glm::dvec3 camera{0.0}; bool have = false; };
    FxPrev m_fxPrev;
    /// P3b: bin the uploaded lights into the screen tiles the receivers read (lights.tiled).
    void updateLightTiles(const glm::mat4& view, const glm::mat4& proj, const LightBufferGPU& lights);
    bool m_lightTilesOn = false;
    int m_lightTilesMeanPerTile100 = 0;   // last frame's mean lights per tile x 100 (status)
    glm::vec4 m_fxCoverPrev{0.0f};      // P7: the cover map written last frame (min x, min z, extent, 1 = written)
    double    m_fxWeatherTime = 0.0;    // seconds of rain animation; held while effect time is frozen
    // P6: the far ambient cascade and the edit boost, decided in updateScreenFx, used by the probe dispatch.
    bool      m_ambientFarOn = false;
    int       m_ambientBoostFrames = 0;
    glm::vec4 m_ambientBoostSphere{0.0f};
    uint64_t  m_ambientOccRevision = 0;
    void updateScreenFx(const glm::mat4& view, const glm::mat4& proj);   // RenderCoordinatorScreenFx.cpp
    // Mover velocity pass (LookQualityPlan P2b, RenderCoordinatorMoverVelocity.cpp). Each character's
    // bone matrices from last frame, keyed by the character and its bone group, so this frame's
    // bone buffer can carry them beside the current ones.
    using CharBoneHistory = std::unordered_map<const void*, std::vector<std::pair<int, glm::mat4>>>;
    CharBoneHistory m_charBonesLast, m_charBonesNow;
    std::vector<glm::mat4> m_charBonePrev;      // parallel to m_charBoneTransforms
    std::vector<glm::mat4> m_charBoneUpload;    // current ++ previous ++ two rows of frame data
    uint32_t m_charPrevOffset = 0, m_charMetaIndex = 0;
    bool m_charVelocityReady = false;           // this frame's bone buffer carries the previous matrices
    VkPipeline m_moverVelPipeline = VK_NULL_HANDLE;
    VkPipelineLayout m_moverVelLayout = VK_NULL_HANDLE;
    bool m_moverVelTried = false;
    uint32_t m_moverVelDrawn = 0;               // characters drawn into the velocity image last frame
    bool createMoverVelocityPipeline();
    void drawMoverVelocity(VkCommandBuffer commandBuffer);
    void destroyMoverVelocityPipeline();
public:
    uint32_t getMoverVelocityDrawn() const { return m_moverVelDrawn; }
private:
    int m_taaPinSample = 0;
    AutoExposureState m_autoExposure;
    float m_autoExposureKey = 0.0f;    // brightness the metered mean is exposed to; set in the .cpp
    float m_autoExposureMin = 0.0f;    // factor limits; 0 = take the .cpp default
    float m_autoExposureMax = 0.0f;
    void updateAutoExposure();
    float m_appliedBloom = 0.0f;
    float m_appliedDither = 0.0f;
    float m_exposure = 8.0f;   // calibrated: puts a noon lit surface near 0.16-0.19
                               // linear with 0.00% clipped (measured, exposure sweep)
    float m_authoredExposure = 8.0f;
    int m_authoredTonemapCurve = 1;
    bool m_exposureDebugOverride = false;
    int   m_tonemapCurve = 1;   // 1 = AgX, 0 = none (the pre-tonemap look, for A/B)
    glm::vec3 sunDirection = glm::normalize(glm::vec3(-0.6f, -0.7f, -0.45f)); // ~43 deg elevation — angled so structures cast clear shadows (used when day/night is off)
    glm::vec3 sunColor = glm::vec3(1.0f, 1.0f, 1.0f);
    float emissiveMultiplier = 2.0f;
    
    // Day/Night cycle
    DayNightCycle m_dayNightCycle;
    Core::WeatherSystem m_weather;
public:
    /// The weather rides the world save: world_meta["weather_state"]. Written by the host at each
    /// world save; read back here the first frame a world database is seen (a saved weather wins
    /// over the game definition's block, as a save game should).
    void saveWeatherState();
private:
    void* m_weatherDb = nullptr;            // the world database the weather was last restored from (identity only)
    uint32_t m_weatherBiomeTick = 0;
    glm::dvec3 m_cloudOffset{0.0};          // P8: how far the wind has carried the cloud noise (m)
    float m_airHazeLum = 0.0f;              // brightness of the overcast sky near the horizon: what rain haze fades terrain into
    glm::vec3 m_keyLightClear{0.0f};        // the key body's light before the weather's overcast dims it (lights the clouds)

    // Cached matrices
    glm::mat4 cachedViewMatrix;
    glm::mat4 cachedProjectionMatrix;
    bool projectionMatrixNeedsUpdate = true;
    
    // Timing
    std::chrono::high_resolution_clock::time_point frameStartTime;
    
    // GPU culling results (for future GPU frustum culling)
    uint32_t lastVisibleInstances = 0;
    uint32_t lastCulledInstances = 0;

    // Last rendered swapchain image index (diagnostics only; presented images
    // must never be reopened for screenshot transfer work).
    uint32_t m_lastImageIndex = 0;

    struct ScreenshotReadback {
        VkBuffer buffer = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
    };
    std::array<ScreenshotReadback, 2> m_screenshotReadbacks{};
    VkExtent2D m_screenshotReadbackExtent{0, 0};
    VkDeviceSize m_screenshotReadbackBytes = 0;
    uint32_t m_lastScreenshotReadbackSlot = 0;
    bool m_screenshotCaptureEnabled = false;
    bool m_hasScreenshotReadback = false;
    bool m_screenshotAllocFailed = false;
    std::string m_screenshotError;   ///< why the last captureScreenshot() returned nothing ("" = it did not fail)

    bool ensureScreenshotReadbackResources();
    void destroyScreenshotReadbackResources(bool waitForGpu);
    void recordScreenshotReadback(VkCommandBuffer commandBuffer,
                                  uint32_t frameSlot,
                                  VkImage swapchainImage);

    // Preallocated to avoid per-frame heap allocation in renderStaticGeometry()
    std::vector<size_t> visibleChunkIndices;

    // Occlusion culling (chunk visibility graph). ON by default (Phase 3,
    // docs/LargeWorldScalePlan.md): applyOcclusionCulling() filters
    // visibleChunkIndices to chunks reachable from the camera chunk through
    // air (absent coords are pass-through, bounded by the view frustum) and
    // air-connected chunks. Conservative — no false holes. PHYXEL_OCCLUSION=0
    // env var / POST /api/debug/occlusion disables for A/B.
    bool m_occlusionCullingEnabled = true;
    VkBuffer m_vfGrassBuffer = VK_NULL_HANDLE;   // F7.29
    VkDeviceMemory m_vfGrassMemory = VK_NULL_HANDLE;
    struct VfGrassChunk { glm::ivec3 origin; uint32_t first = 0, count = 0; };
    std::vector<VfGrassChunk> m_vfGrass;
    size_t m_vfGrassTotal = 0;
    bool m_hideWorld = false;   // F2.8 A/B switch, see setHideWorld
    int  m_lastOcclusionCulled = 0;   // chunks removed by occlusion last frame (debug stat)
    // (applyOcclusionCulling over today's Chunks went with D4.)
    // Scratch containers reused across applyOcclusionCulling() calls (cleared, not
    // reallocated, each frame — .clear() retains bucket/capacity). Avoids per-frame heap churn.
    std::unordered_map<int64_t, size_t> m_occCoordToIdx;
    std::unordered_set<int64_t> m_occReached;
    std::vector<size_t> m_occKept;

    // Mirror reflection state (updated per-frame when mirror voxels are visible)
    bool hasMirrorVoxels = false;
    glm::vec3 mirrorPlaneNormal{0.0f, 0.0f, 1.0f};
    glm::vec3 mirrorPlanePoint{0.0f};
    glm::mat4 cachedReflectedViewProj{1.0f};

    RenderStats lastFrameStats;

    // Light management
    LightManager lightManager;

    // Lightweight VFX particle system + its instanced-cube renderer + composition runtime.
    std::unique_ptr<VfxSystem> vfxSystem;
    std::unique_ptr<VfxDirector> vfxDirector;
    std::unique_ptr<FireEmitterManager> fireEmitters;  // continuous flame VFX from state=flaming voxels
    std::unique_ptr<VfxRenderPipeline> vfxPipeline;

    // Kinematic Voxel Rendering (doors, rotating platforms, etc.)
    std::unique_ptr<KinematicVoxelPipeline> kinematicPipeline;
    Core::KinematicVoxelManager* m_kinematicObjects = nullptr;
    double m_physicsFrameMs = 0.0;   ///< app-provided physics wall time (perf overlay)

    // Kinematic-object culling (2026-08-07): per-frame visibility sets built
    // once (like buildCharacterFrameData) and consumed by the main pass,
    // reflection pass (reuses main), and the shadow kinematic loop.
    void buildKinematicVisibility(const glm::mat4& cameraViewProj,
                                  const glm::mat4& lightSpaceMatrix);
    std::unordered_set<std::string> m_kinVisibleMain;
    std::unordered_set<std::string> m_kinVisibleShadow;
    static constexpr float kKinematicCullDistance = 128.0f;
public:
    struct KinematicCullStats { uint32_t considered = 0, mainVisible = 0,
                                shadowVisible = 0, culled = 0; };
    const KinematicCullStats& kinematicCullStats() const { return m_kinCullStats; }
private:
    KinematicCullStats m_kinCullStats;

    // Lightweight grass-blade layer on grass-topped terrain (distance-limited, cutout).
    std::unique_ptr<GrassRenderPipeline> grassPipeline;
    void renderGrass();  // draws grass for the currently-visible chunks within grass radius

    // Leaf foliage card layer (cutout leaf cards replacing solid leaf voxels).
    std::unique_ptr<FoliageRenderPipeline> foliagePipeline;
    void renderFoliage();  // draws leaf cards for the currently-visible chunks

    // Far-terrain LOD tiles (blocky heightmap columns beyond the real-chunk radius).
    std::unique_ptr<FarTerrainRenderPipeline> farTerrainPipeline;
    std::unique_ptr<FarTreeRenderPipeline> farTreePipeline;   ///< far-tree impostor cards (tail)
    std::unique_ptr<TreeLodRenderPipeline> treeLodPipeline;   ///< instanced tree LOD meshes (mid band)
    /// Per-tile smoothed residency for the LOD→real tree handoff (key: tile origin). Distance
    /// alone can't drive the fade-out — streaming is async, so the fade band's chunks may not
    /// exist yet when the camera arrives; this ramps each tile's fade only after its chunks do.
    std::unordered_map<uint64_t, float> treeHandoffReadiness;

    /// Structure LOD (WRv2 §8, rendering half): per placed structure, a shell-protected
    /// TemplateLodChain mesh set drawn through the tree pipeline when its chunks are not
    /// resident — distant settlements degrade like trees instead of vanishing.
    struct StructureLod {
        glm::ivec3 mn{0}, mx{0};                       ///< world AABB (voxel, inclusive)
        int state = 0;                                 ///< 0 await-extract, 1 building, 2 ready, 3 dead
        std::future<std::array<TreeLodMeshRegistry::CpuMesh,
                               Core::TemplateLodChain::kLevelCount>> job;
        std::array<TreeLodMeshRegistry::GpuLevel, Core::TemplateLodChain::kLevelCount> lv{};
        VkBuffer inst = VK_NULL_HANDLE;
        VkDeviceMemory instMem = VK_NULL_HANDLE;
        float readiness = 1.0f;                        ///< smoothed chunk residency under it
        // Observability (/api/debug/lod_report) — written by tickStructureLod every frame.
        float lastDist    = -1.0f;  ///< camera distance last frame (-1 = beyond bandEnd/not ticked)
        int   lastLevel   = -1;     ///< chain level drawn last frame (-1 = not drawn)
        float lastMinFade = 0.0f;   ///< residency floor pushed to the shader last frame
        uint32_t trisL0 = 0;        ///< triangles in the uploaded L0 mesh (0 until built)
        bool merged = false;        ///< built with s_proxyMeshMerge (snapshot at queue time)
    };
    std::unordered_map<std::string, StructureLod> structureLod;   // key: structure UUID
    /// Frame-deferred GPU destruction for removed/edited structure entries (a buffer may be
    /// referenced by a command buffer still in flight — same discipline as FarTerrainManager's
    /// tile graveyard).
    struct StructureLodGrave {
        int framesLeft = 4;
        std::vector<std::pair<VkBuffer, VkDeviceMemory>> bufs;
    };
    std::vector<StructureLodGrave> structureLodGraveyard;
    /// Removed/replaced entries whose async chain build may still be running: erasing them
    /// outright would destroy a std::async future mid-flight and BLOCK the main thread in its
    /// destructor. They wait here until the job lands, then their GPU buffers join the
    /// graveyard.
    std::vector<StructureLod> structureLodRetiring;
    void retireStructureLodEntry(StructureLod& e);   ///< move the entry's GPU buffers to the graveyard
    void tickStructureLodGraveyard();                ///< called once per frame from tickStructureLod
public:
    /// Wire from the Application's placed-object poll (uuid, aabbMin, aabbMax).
    void setStructureLodTargets(
        const std::vector<std::tuple<std::string, glm::ivec3, glm::ivec3>>& targets);

    // ---- LOD observability (/api/debug/lod_report + lod_probe) --------------------------
    /// Distance ladders as data, not magic numbers, so the selection code and the debug
    /// report cannot disagree — and densifying a ladder is a one-line change here.
    /// Tree mesh tier: chain level i+1 is used below kTreeMeshLevelDist[i]; L5 beyond the
    /// last entry, cards past bandEnd. Structures: chain level i (0-based — L0's ⅓-voxel
    /// cells ARE selected, right at the handoff) below s_structureLevelDist[i]; L5 beyond.
    /// Densified 2026-08-05 with the full 6-level structure chain (was 3 levels of 4).
    /// RUNTIME-TUNABLE (2026-08-06) so ladder sweeps need no rebuild — the remaining
    /// dense-world tree cost (~8 ms of vertex volume) trades against how long fine levels
    /// hold, and that is a LOOK decision to sweep live: POST /api/debug/far_terrain
    /// {"tree_ladder": [d1, d2, d3, d4]} (ascending; level i+1 below entry i, L5 beyond).
    static float s_treeMeshLevelDist[4];
    /// Structure-proxy chain ladder: level i below entry i, L5 beyond. Runtime (was constexpr) so a
    /// LOOK A/B can sweep it back-to-back (PerfProgram 17.2 step 3): POST /api/debug/far_terrain
    /// {"structure_ladder": [d0..d4]}. Default unchanged, see kStructureLevelDistDefault.
    static constexpr float kStructureLevelDistDefault[5] = {360.0f, 500.0f, 700.0f, 900.0f, 1200.0f};
    static float s_structureLevelDist[5];

    /// Pure residency-gate probe for a structure proxy — decides whether the REAL chunks own
    /// this structure's ground (ready → the proxy may dissolve) and how many probe columns
    /// were close enough to vote. Mirrors the tree tile gate's escapes (tileHandoffMinFade):
    /// out-of-band columns don't vote; zero votes ⇒ distance fade governs; each voting column
    /// probes the AABB's FULL Y-span, not a single mid plane. Static + callback-injected so
    /// tests exercise the shipped rule headlessly (LodServiceTest pattern).
    struct StructureGateResult {
        bool ready = true;   ///< every voting column has rendered geometry
        int  votes = 0;      ///< columns close enough to the camera to vote
    };
    /// True when far_tree_mesh would discard EVERY fragment of a structure proxy, so its main-view
    /// draw can be skipped with no pixel change (PerfProgram 16.12). Shader: vFade =
    /// max(smoothstep(fadeNear0, fadeNear1, |base - camera|), minFade); a fragment is discarded when
    /// vFade < its Bayer threshold (smallest 1/32). This predicate is deliberately STRICTER than that
    /// bound: minFade exactly 0 and the base at least 1 u inside fadeNear0 (the margin covers
    /// CPU-vs-GPU float differences, which no CPU test can reproduce). Pure + static so
    /// StructureLodSkipTest pins it headlessly.
    static bool structureProxyFullyDiscarded(const glm::vec3& base, const glm::vec3& cameraPos,
                                             float fadeNear0, float minFade);
    static StructureGateResult structureGateProbe(
        const glm::ivec3& mn, const glm::ivec3& mx, const glm::vec3& cameraPos,
        float fadeGateEnd,
        const std::function<bool(const glm::ivec3&)>& hasRenderedGeometryAt);

    /// Plain-struct snapshot of one structure-LOD entry (no Vulkan/future members).
    struct StructureLodInfo {
        std::string uuid;
        glm::ivec3 mn{0}, mx{0};
        int   state = 0;
        float readiness = 1.0f;
        float lastDist = -1.0f;
        int   lastLevel = -1;
        float lastMinFade = 0.0f;
        uint32_t trisL0 = 0;
        bool merged = false;
    };
    std::vector<StructureLodInfo> structureLodReport() const;

    /// Loading observability (/api/debug/load_state): far-tree species mesh builds still
    /// queued/landing, and far-terrain tiles wanted but not yet resident.
    size_t treeLodPendingBuilds() { return treeLodMeshes ? treeLodMeshes->pendingBuilds() : 0; }
    size_t farTilesPending() const;   // body in .cpp (FarTerrainManager is fwd-declared here)
    /// Far-cascade debug counters (-1 = the far pass never recorded).
    int farShadowChunksDrawn() const { return m_farShadowChunksDrawn; }
    int farShadowTileCasters() const { return m_farShadowTileCasters; }
    int farShadowTreeCasters() const { return m_farShadowTreeCasters; }

    /// Live distance thresholds of the pipeline-owned tiers (values the running frame uses —
    /// several are overwritten per frame from streaming config, so header defaults lie).
    struct LodTierThresholds {
        float treeFadeNear0 = 0, treeFadeNear1 = 0, treeBandEnd = 0;
        float cardFadeFar0 = 0, cardFadeFar1 = 0;
        float grassRadius = 0, grassFadeRange = 0;
        float foliageRadius = 0;
        float shadowDistance = 0;
    };
    LodTierThresholds lodTierThresholds() const;
private:
    void tickStructureLod(std::vector<TreeLodRenderPipeline::MeshDraw>& meshDraws,
                          const glm::vec3& cameraPos);
    std::unique_ptr<TreeLodMeshRegistry> treeLodMeshes;       ///< per-species LOD mesh sets
    std::unique_ptr<FarTerrainManager> farTerrainManager;
    void renderFarTerrain();  // draws frustum-visible far tiles (after static geometry)
public:
    /// Far-terrain manager (debug tile building, params). Null if init failed.
    FarTerrainManager* getFarTerrainManager() { return farTerrainManager.get(); }
    /// A/B attribution knob (set_far_terrain {"trees": bool}): disables BOTH far-tree tiers
    /// (instanced meshes + cards) without touching the terrain tiles, so an artifact can be
    /// pinned to trees vs tile geometry in two screenshots.
    void setFarTreesEnabled(bool on);
    bool farTreesEnabled() const;   ///< tree-LOD pipeline enabled state (echoed by set_far_terrain)

    /// World size of one shadow-map texel this frame (2*fittedRadius / mapWidth). Diagnostic:
    /// this is what the grass shadow pass clamps blade width against, so if blades stop
    /// casting at some shadow distance, check this value FIRST.
    float getShadowTexelWorld() const { return m_shadowTexelWorld; }
    // Runtime grass knobs (see /api/debug/grass). Negative/absent values leave a field unchanged.
    // bladeStyle: 1 = boxy rectangle blades (default), 0 = smooth tapered ribbon.
    void setGrassEnabled(bool on);
    /// bladeWidthScale <= 0 leaves the width unchanged (same sentinel convention as the rest).
    void setGrassParams(float radius, float bladeHeight, float windStrength, int bladesPerVoxel,
                        int bladeStyle = -1, float pushStrength = -1.0f,
                        float bladeWidthScale = -1.0f);
    /// Meadow height field (the plain-scale height modifier) + edge taper. Negative = unchanged.
    /// Scales are WORLD UNITS; meadowScale decides how large a "plain" reads as. The field is
    /// evaluated in absolute world space, so it is identical either side of any chunk boundary —
    /// appearance must never depend on which chunk a voxel sits in (docs/FeatureDesignKeys.md).
    void setGrassMeadowParams(float meadowScale, float meadowDetailScale, float meadowDetailWeight,
                              float heightMin, float heightMax, float edgeTaperFloor,
                              float edgeTaperCurve);
    /// Snapshot of the grass knobs for API read-back, so a caller can assert a setting actually
    /// took effect rather than trusting it (a knob silently doing nothing against a stale binary
    /// has cost real debugging time here).
    /// A plain struct rather than GrassRenderPipeline::Params on purpose: this header is included
    /// widely and forward-declares its pipelines, so pulling GrassRenderPipeline.h in would cost
    /// compile time across the engine.
    struct GrassParamSnapshot {
        bool     enabled            = false;
        uint32_t bladesPerVoxel     = 0;
        float    bladeHeight        = 0.0f;
        float    bladeWidthScale    = 0.0f;
        float    radius             = 0.0f;
        float    meadowScale        = 0.0f;   ///< world units — how large a "plain" reads as
        float    meadowDetailScale  = 0.0f;
        float    meadowDetailWeight = 0.0f;
        float    heightMin          = 0.0f;
        float    heightMax          = 0.0f;
        float    edgeTaperFloor     = 0.0f;
        float    edgeTaperCurve     = 0.0f;
    };
    GrassParamSnapshot grassParams() const;
    bool isGrassEnabled() const;
    // Runtime foliage knobs (see /api/debug/foliage). Negative/absent values leave a field unchanged.
    void setFoliageEnabled(bool on);
    void setFoliageParams(float cardSize, float windStrength, int cardsPerVoxel, float radius);
    FoliageRenderPipeline* getFoliagePipeline() { return foliagePipeline.get(); }   // TreeSystemPlan phase 4 (A/B knobs)
    bool isFoliageEnabled() const;
    // Shared wind knobs (see /api/debug/wind). Settings are drift targets; State is the
    // per-frame derived field the shaders consume (read-only, useful for round-trip checks).
    WindSystem::Settings&    windSettings()      { return windSystem.settings(); }
    const WindSystem::State& windState() const   { return windSystem.state(); }
    /// Mutable wind state, for the /api/debug/wind probe knobs (aniso / gustScale / gustSpeed).
    /// ⚑gustScale and gustSpeed are DERIVED from speed+gustiness on every WindSystem update, so
    /// writing them here is sticky only until the next update — they are tuning probes, not
    /// settings. `aniso` is NOT derived, so it persists.
    WindSystem::State& windState()               { return windSystem.mutableState(); }
private:
    // Global procedural wind — ticked once per drawFrame, then copied into BOTH vegetation
    // pipelines' params so grass and foliage can never see diverging wind.
    WindSystem windSystem;

    // The underwater overlay + the sea state (the old sea sheet's pipeline; the sheet deleted in WaterCore §55.2 W6.1b).
    std::unique_ptr<WaterRenderPipeline> waterPipeline;
    const std::vector<const Core::Water::WaterSurfaceField*>* m_waterCoreFields = nullptr;   // Phase F: the volumes' surface fields
    const std::vector<Core::Water::GpuSurfaceDraw>* m_waterCoreGpuSurfaces = nullptr;        // 29 S1
    const std::vector<glm::vec4>* m_waterCoreDroplets = nullptr;   // 21: droplet cubes
    Core::Water::WaterCoreRenderMode m_waterCoreMode = Core::Water::kWaterCoreRenderModeDefault;
    Core::Water::WaterSurfaceMesh m_waterCoreMesh;   // rebuilt every frame from the fields
    double m_waterCoreMeshMs = 0.0;
    Core::Water::WaterSurfaceTiler m_waterTiler;   // 26.30
    bool m_waterTilesOn = true;
    const std::vector<Phyxel::DynamicSubcubeInstanceData>* m_matSimFaces = nullptr;   // MatSim P1b raw-cell view
    VkBuffer       m_matSimBuffer = VK_NULL_HANDLE;                      // host-visible, sized for MatSimLab::kMaxFaces
    VkDeviceMemory m_matSimMemory = VK_NULL_HANDLE;
    void*          m_matSimMapped = nullptr;
    void renderMatSimDebug();
    const Core::VoxFound::Preview* m_voxFoundPreview = nullptr;   // F2.2 1/8 m face preview
    // F5.3 loose bodies: faces (host-visible, grows; rewritten after a device wait when the set of bodies changes) and
    // poses (host-visible, one slot of kBodyPoseSlot poses per frame in flight; written once per frame)
    const Core::VoxFound::BodyDrawList* m_voxFoundBodies = nullptr;
    VkBuffer       m_bodyFaceBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_bodyFaceMemory = VK_NULL_HANDLE;
    void*          m_bodyFaceMapped = nullptr;
    size_t         m_bodyFaceCapacity = 0;
    uint64_t       m_bodyFaceRevision = UINT64_MAX;
    // F5.5c: one face copy per frame in flight (as the poses), each with the revision it holds -- a bake no longer waits
    // for the device before rewriting the faces (with a bake pass nearly every frame, that wait was most of the frame)
    uint64_t       m_bodyFaceSlotRevision[8] = {UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX,
                                                UINT64_MAX, UINT64_MAX, UINT64_MAX, UINT64_MAX};
    VkBuffer       m_bodyPoseBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_bodyPoseMemory = VK_NULL_HANDLE;
    void*          m_bodyPoseMapped = nullptr;
    size_t         m_bodyPoseSlot = 0;          // poses per frame slot (a multiple of 4: 256 B aligned)
    uint64_t       m_bodyPoseGeneration = 0;    // bumps when the pose buffer is remade
    bool           m_bodyFrameReady = false;    // this frame's poses are written
    VoxFoundBodyStats m_voxFoundBodyStats;
    // F5.5b per-body cull: this frame's camera-relative poses (a CPU copy; the mapped buffer is write-combined) and the
    // runs of consecutive kept bodies' faces drawn by the main pass
    struct BodyRun { uint32_t first = 0, count = 0; };
    std::vector<Core::VoxFound::BodyPose> m_bodyRel;
    std::vector<BodyRun> m_bodyMainRuns, m_bodyCastRuns;
    bool m_bodyCullOk = false;
    uint32_t bodyRuns(const glm::vec4 planes[6], std::vector<BodyRun>& runs, uint32_t* faces) const;
    void prepareVoxFoundBodies();               // before the shadow pass
    void renderVoxFoundBodies();                // main pass, after the preview
    void castVoxFoundBodies(VkCommandBuffer cmd, ShadowMap& map, const glm::mat4& lightSpaceMatrix, int slot);
    void releaseVoxFoundBodies();
    VkBuffer       m_voxFoundBuffer = VK_NULL_HANDLE;              // host-visible, grows to fit
    VkDeviceMemory m_voxFoundMemory = VK_NULL_HANDLE;
    void*          m_voxFoundMapped = nullptr;
    size_t         m_voxFoundCapacity = 0;                         // faces
    // F2.18: T-junction handling (setVoxFoundTJunction)
    int            m_voxFoundTJunction = 2;   // default on (F2.18: 532 -> 1 crack px, whole frame neutral)
    float          m_voxFoundTjPx = 1.0f / 16.0f;
    // F2.17: the face pool (setVoxFoundFacePool)
    bool           m_voxFoundFacePool = true;
    bool           m_voxFoundFacesDevice = false;   // m_voxFoundBuffer is device-local (filled by copies)
    uint64_t       m_voxFoundPoolLayoutId = 0;
    bool           m_voxFoundOriginStale = false;   // the per-command origin table missed a partial update
    struct PoolStage {
        VkBuffer buf = VK_NULL_HANDLE;
        VkDeviceMemory mem = VK_NULL_HANDLE;
        void* mapped = nullptr;
        VkDeviceSize bytes = 0;
    };
    std::vector<PoolStage> m_voxFoundPoolStage;   // one per frame slot
    VoxFoundPoolStats m_voxFoundPoolStats;
    void recordVoxFoundPoolUpdate(VkCommandBuffer cmd);
    bool voxFoundPoolStage(size_t slot, VkDeviceSize bytes);
    void releaseVoxFoundPoolStage();
    uint64_t       m_voxFoundRevision = UINT64_MAX;
    std::array<double, 3> m_voxFoundUploadMs{0.0, 0.0, 0.0};   // F2.16
    uint32_t       m_voxFoundDrawn = 0;
    bool           m_voxFoundChunkCull = true;
    bool           m_voxFoundOcclusion = true;                       // F2.10 (§4.6 item 4), today's default is on
    // F2.11 (§4.6 item 5 + item 3 per block): GPU draw-building pass + one indirect multidraw for the faces.
    bool           m_voxFoundMdi = true;
    std::unique_ptr<Core::VoxFound::ClusterCullGpu> m_voxFoundCull;
    bool           m_voxFoundCullFailed = false;
    uint64_t       m_voxFoundCullRevision = UINT64_MAX;
    VkBuffer       m_voxFoundOriginBuffer = VK_NULL_HANDLE;          // per command: its chunk origin (ivec4 metres)
    VkDeviceMemory m_voxFoundOriginMemory = VK_NULL_HANDLE;
    // F2.14f: with the leaf-mass look on, the cull table is ordered solid clusters first, leaf mass last; the leaf
    // mass is a second multidraw (its own pipeline) reading its own origin table.
    std::vector<Core::VoxFound::PreviewCluster> m_voxFoundCullOrder;
    uint32_t       m_voxFoundMdiSolid = 0;
    VkBuffer       m_voxFoundOriginLeafBuffer = VK_NULL_HANDLE;
    VkDeviceMemory m_voxFoundOriginLeafMemory = VK_NULL_HANDLE;
    bool           m_voxFoundCompactRecorded = false;   // F2.15f: this frame's cull pass appended (compacted)
    bool           m_voxFoundCullRecorded = false;                   // this frame's cull pass was recorded
    void recordVoxFoundCull(VkCommandBuffer cmd);
    void releaseVoxFoundCull();
    uint32_t       m_voxFoundRangesDrawn = 0, m_voxFoundRangesCulled = 0;
    std::vector<uint32_t> m_voxFoundFacesByLevel;                    // F2.14
    mutable uint32_t m_voxFoundRangesOccluded = 0;
    Core::VoxFound::PortalVisibility m_voxFoundPortalVisibility;
    uint32_t m_voxFoundPortalClustersCulled = 0;
    // Interior visibility for the see-through (OIT) pass (feedback 2026-12-29 EndarSpire2): the chunks that keep at
    // least one room-visible cluster this frame. Valid only when this frame's cull computed it.
    std::unordered_set<uint64_t> m_voxFoundPortalChunks;   // packed chunk coordinates (portalChunkKey)
    static uint64_t portalChunkKey(const glm::ivec3& c) {
        return (uint64_t(uint32_t(c.x + (1 << 20)) & 0x1FFFFFu) << 42) | (uint64_t(uint32_t(c.y + (1 << 20)) & 0x1FFFFFu) << 21) |
               uint64_t(uint32_t(c.z + (1 << 20)) & 0x1FFFFFu);
    }
    bool m_voxFoundPortalChunksValid = false;
    uint32_t m_voxFoundOitRangesPortalCulled = 0;
    // Interior visibility in the see-through pass, per cluster (feedback 2026-12-29 EndarSpire2: a range is a whole
    // 32 m chunk, so indoors every glass range shared its chunk with a visible room and none was ever culled).
    // m_voxFoundPortalKeep = this frame's per-cluster keep mask (m_voxFoundCullOrder order); m_voxFoundClusterClear =
    // which clusters hold see-through faces (recomputed per preview revision; all 1 when the faces are device-only).
    std::vector<uint32_t> m_voxFoundPortalKeep;
    std::vector<uint8_t> m_voxFoundClusterClear;
    uint64_t m_voxFoundClusterClearRevision = UINT64_MAX;
    uint32_t m_voxFoundOitClustersPortalCulled = 0;
    uint32_t m_voxFoundOitClustersDrawn = 0;
    uint32_t m_voxFoundPortalRoomsVisible = 0;
    /// F2.9: the ranges that pass today's per-chunk distance + frustum test (all ranges with the cull off).
    std::vector<Core::VoxFound::PreviewChunk> voxFoundVisibleRanges() const;
    void renderVoxFoundPreview();
    void releaseVoxFoundBuffer(bool deferred = false);   // deferred: retireBuffer instead of a device wait
    /// TreeSystemPlan phase 4 budget (2026-12-08): a buffer replaced at RUNTIME (grown) is freed once every frame that
    /// may read it has finished -- MAX_FRAMES_IN_FLIGHT + 1 fence waits later -- instead of after vkDeviceWaitIdle, which
    /// stalled the CPU a whole GPU frame (~40 ms in a dense forest) on every grass / sprig / face growth. Unmaps it.
    struct RetiredBuffer { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; int fencesLeft = 0; };
    std::vector<RetiredBuffer> m_retiredBuffers;
    void retireBuffer(VkBuffer& buffer, VkDeviceMemory& memory, void** mapped = nullptr);
    void reapRetiredBuffers(bool all);   // after a fence wait (all: at teardown, after a device wait)
    VkBuffer       m_voxFoundTexBuffer = VK_NULL_HANDLE;           // F2.5 face texture table, fixed size, made once
    VkDeviceMemory m_voxFoundTexMemory = VK_NULL_HANDLE;           // (never reallocated: its descriptor is written
    void*          m_voxFoundTexMapped = nullptr;                  //  once, so a recycled handle can't alias)
    uint64_t       m_voxFoundTexRevision = UINT64_MAX;
    void releaseVoxFoundTexBuffer();
    VkBuffer       m_voxFoundSprigBuffer = VK_NULL_HANDLE;         // F2.3 leaf sprigs
    VkDeviceMemory m_voxFoundSprigMemory = VK_NULL_HANDLE;
    void*          m_voxFoundSprigMapped = nullptr;
    size_t         m_voxFoundSprigCapacity = 0;
    uint64_t       m_voxFoundSprigRevision = UINT64_MAX;
    uint32_t       m_voxFoundSprigsDrawn = 0;
    uint32_t       m_voxFoundShadowFaces[2] = {0, 0};              // F2.4 casters drawn: [mid, near]
    std::array<std::array<uint32_t, 8>, 2> m_voxFoundShadowFacesByLevel{};   // F2.14 coarse casters
    float          m_voxFoundShadowFloor[2] = {0.0f, 0.0f};        // F2.14 lodTexelFloor per cascade
    uint32_t       m_voxFoundSprigChunksHandedOff = 0;             // F2.14c
    uint32_t       m_voxFoundShadowSprigs = 0;
    // F2.12 (§4.6 item 6): shadow-caster culling
    bool           m_voxFoundShadowCull = true;
    bool           m_voxFoundShadowMdi = false;   // measured slower (F2.12): selectable, off
    glm::vec3      m_voxFoundToLight{0.0f, 1.0f, 0.0f};   // F2.15b: unit vector towards the shadow-casting light
    std::unique_ptr<Core::VoxFound::ClusterCullGpu> m_voxFoundShadowCullGpu;   // slots: frame * 2 + cascade
    bool           m_voxFoundShadowCullFailed = false;
    uint64_t       m_voxFoundShadowCullRevision = UINT64_MAX;
    VkBuffer       m_voxFoundShadowOriginBuffer = VK_NULL_HANDLE;   // per command: chunk origin - anchor (vec4 m)
    VkDeviceMemory m_voxFoundShadowOriginMemory = VK_NULL_HANDLE;
    VkDeviceSize   m_voxFoundShadowOriginBytes = 0;
    bool           m_voxFoundShadowCullRecorded[2] = {false, false};
    uint32_t       m_voxFoundShadowRanges[2] = {0, 0};
    std::vector<Core::VoxFound::PreviewChunk> voxFoundCasterRanges(const glm::mat4& lightSpaceMatrix,
                                                                    const glm::vec3& cullCenter, float reach,
                                                                    float pad) const;
    void recordVoxFoundShadowCull(VkCommandBuffer cmd, int cascade, const glm::mat4& lightSpaceMatrix,
                                  const glm::vec3& cullCenter, float reach);
    void releaseVoxFoundShadowCull();
    void renderVoxFoundSprigs();
    void releaseVoxFoundSprigBuffer(bool deferred = false);
    float m_seaLevel = Core::kSeaLevelY; // shared default (WorldConstants.h)

    // Per-cell water surface rendering (the CPU sim's actual field).
    std::unique_ptr<WaterSurfaceRenderPipeline> waterSurfacePipeline;   // WaterCore Phase F
    // True for frames where water screen-space reflection is on (decided before the scene pass).
    bool  m_waterReflectionActive = false;

    // GPU particle physics (non-owning — owned by Application)
    GpuParticlePhysics* m_gpuParticles = nullptr;
};

} // namespace Graphics
} // namespace Phyxel
