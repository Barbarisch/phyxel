#include <chrono>
#include "graphics/DepthConvention.h"
#include "graphics/RenderCoordinator.h"
#include "core/QualitySettings.h"
#include "core/voxfound/LightOccupancyFromStore.h"
#include "core/ItemEffectSystem.h"

#include "utils/CapsuleOcclusion.h"   // G-147: camera-inside-own-body test

#include "core/WorldConstants.h"   // kSeaLevelY — the shared sea-level datum for sky altitude
#include "graphics/Atmosphere.h"   // THE scattering model: sun colour, sky fill, haze, moonlight
#include "graphics/CelestialBody.h" // the sky's suns and moons, as data
#include "core/WorldStorage.h"
#include "core/GpuParticlePhysics.h"
#include "graphics/LightManager.h"
#include "graphics/RaycastVisualizer.h"
#include "graphics/ShadowMap.h"
#include "graphics/PostProcessor.h"
#include "graphics/Camera.h"
#include "graphics/VfxRenderPipeline.h"
#include "graphics/WaterRenderPipeline.h"
#include "graphics/WaterSurfaceRenderPipeline.h"
#include "core/VfxSystem.h"
#include "core/VfxDirector.h"
#include "graphics/KinematicVoxelPipeline.h"
#include "graphics/GrassRenderPipeline.h"
#include "graphics/FarTerrainRenderPipeline.h"
#include "graphics/FarTerrainManager.h"
#include "graphics/FarTreeRenderPipeline.h"
#include "graphics/FarTreeResidencyMask.h"
#include "graphics/TreeLodMeshRegistry.h"
#include "graphics/TreeLodRenderPipeline.h"
#include "graphics/TreeSpeciesTable.h"
#include "core/MaterialRegistry.h"
#include "graphics/FoliageRenderPipeline.h"
#include "core/KinematicVoxelManager.h"
#include "vulkan/RenderPipeline.h"
#include "ui/ImGuiRenderer.h"
#include "ui/UISystem.h"
#include "ui/MenuDefinition.h"
#include "vulkan/VulkanDevice.h"
#include "ui/WindowManager.h"
#include "input/InputManager.h"
#include "core/ChunkManager.h"
#include "core/WorldGenerator.h"
#include "core/HydrologyMap.h"
#include "core/WaterProfile.h"   // v4 W1: per-body appearance profile + hydrology texture packing
#include "core/TemplateLodChain.h"
#include "core/voxfound/WorldReads.h"
#include "graphics/FireEmitterManager.h"
#include "core/MaterialRegistry.h"
#include "core/Cube.h"
#include "utils/CoordinateUtils.h"
#include "utils/Frustum.h"
#include "graphics/VoxFoundGrassCull.h"
#include "graphics/KinematicCulling.h"
#include "utils/Logger.h"
#include "utils/GpuProfiler.h"
#include "scene/Entity.h"
#include <algorithm>
#include <cstring>
#include <cmath>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <cstdint>
#include <cstdlib>
#include "scene/RagdollCharacter.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/NPCEntity.h"
#include "core/NPCManager.h"
#include <glm/gtc/matrix_transform.hpp>
#include <map>

namespace Phyxel {
namespace Graphics {

RenderCoordinator::RenderCoordinator(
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
)
    : vulkanDevice(vulkanDevice)
    , renderPipeline(renderPipeline)
    , dynamicRenderPipeline(dynamicRenderPipeline)
    , imguiRenderer(imguiRenderer)
    , windowManager(windowManager)
    , inputManager(inputManager)
    , camera(camera)
    , chunkManager(chunkManager)
    , performanceMonitor(performanceMonitor)
    , performanceProfiler(performanceProfiler)
    , raycastVisualizer(raycastVisualizer)
    , scriptingSystem(scriptingSystem)
{
    // Debug knob: occlusion culling is ON by default (Phase 3);
    // PHYXEL_OCCLUSION=0 disables it at startup for A/B comparison.
    if (const char* e = std::getenv("PHYXEL_OCCLUSION"))
        m_occlusionCullingEnabled = (e[0] == '1');

    // 4096² shadow map: with the view-frustum-fit covering a large shadow distance (see drawFrame),
    // the higher resolution keeps shadows crisp over that bigger area.
    // D1b MEASURED (docs/evidence/renderdensity_baseline.txt): 2048² only cut the shadow pass ~30%
    // (28→20 ms), NOT ~4× — so it is only partially fill-bound. The ~20 ms floor is not primitives
    // (D1 quad: no effect) nor mostly texels → suspected draw-call/per-chunk-bind bound (138 draws vs
    // 20 visible). The real lever is culling (D1c), not lower resolution (which also costs quality).
    // Kept at 4096² (2048² reverted — modest gain, quality loss, wrong lever).
    // 8192² (was 4096²): the shadow DISTANCE went 160 -> 420 u, which stretches the same
    // map over ~2.6x the extent. Doubling the linear resolution keeps texel density at
    // ~0.125 u/texel (vs 0.100 before) — a 25% coarsening for 2.6x the reach, which PCSS's
    // variable penumbra absorbs. Costs 256 MB of D32 and 4x the depth-raster fill; the
    // shadow pass's dominant cost is per-DRAW submission, not fill (RenderDensityPlan §2d).
    shadowMap = std::make_unique<ShadowMap>(vulkanDevice, 8192, 8192);
    shadowMap->initialize();

    // Pass shadow map resources to VulkanDevice for descriptor updates
    vulkanDevice->setShadowMapResources(shadowMap->getDepthImageView(), shadowMap->getSampler());

    // Near shadow cascade (docs/NearShadowCascade.md): 4096² fitted to ~40 u = 0.0195 u/texel,
    // where a grass blade's 0.080 u shadow proxy spans 4 texels and resolves as a blade —
    // against the mid map's 0.1125 u texel it is 0.71 texel and rasterizes as random noise
    // (measured: toggling grass castShadows changed 40.1% of the view as unstructured blobs).
    shadowMapNear = std::make_unique<ShadowMap>(vulkanDevice, 4096, 4096);
    if (shadowMapNear->initialize()) {
        vulkanDevice->setShadowMapNearResources(shadowMapNear->getDepthImageView(),
                                                shadowMapNear->getSampler());
    } else {
        LOG_ERROR("RenderCoordinator", "Near shadow cascade init failed — running mid-map only");
        shadowMapNear.reset();
    }

    // Far shadow cascade: 4096² over ~1600 u so the LOD band (far tiles + tree meshes +
    // structure proxies) stops rendering unshadowed past the mid map's 420 u.
    shadowMapFar = std::make_unique<ShadowMap>(vulkanDevice, 4096, 4096);
    if (shadowMapFar->initialize()) {
        vulkanDevice->setShadowMapFarResources(shadowMapFar->getDepthImageView(),
                                               shadowMapFar->getSampler());
    } else {
        LOG_ERROR("RenderCoordinator", "Far shadow cascade init failed — LOD band unshadowed");
        shadowMapFar.reset();
    }

    // Sub-voxel light occupancy (bindings 11/12). Created HERE, before the descriptor write below,
    // rather than lazily on first frame — a later creation would mean rewriting descriptor sets
    // that in-flight frames may be using.
    m_lightOccupancy = std::make_unique<VoxelLightOccupancyGpu>();
    if (m_lightOccupancy->initialize(vulkanDevice->getDevice(), vulkanDevice->getPhysicalDevice())) {
        for (uint32_t slot = 0; slot < VoxelLightOccupancyGpu::kSlots; ++slot)
            vulkanDevice->setLightOccupancyResources(slot, m_lightOccupancy->directoryBuffer(slot),
                                                     m_lightOccupancy->poolBuffer(slot));
    } else {
        LOG_ERROR("RenderCoordinator", "light occupancy init failed — lighting will see no "
                                       "occluders (bindings fall back to an inert buffer)");
        m_lightOccupancy.reset();
    }

    // M3-REDESIGN: give the mesher a sky-visibility query backed by the occupancy pool, so the
    // bake can see geometry in NEIGHBOURING chunks (a wall next door must occlude). The pool is
    // the only structure that spans chunks, which is why this is injected rather than derived
    // inside ChunkRenderManager.
    // Cost/quality point chosen by MEASUREMENT, not taste. At the full per-probe quality
    // (9 rays, 24 u) the bake cost 39.89 ms for 1024 cells on one chunk — versus a 6 ms budget for
    // ALL dirty-chunk work in a frame, so a single chunk would hitch streaming. 5 rays keeps the
    // vertical and the four 30-degree directions (the ones that decide whether a room is sealed)
    // and drops the four 60-degree diagonals, which mostly duplicate them; 16 u still exceeds any
    // interior in the structure library.
    // ⚠️ Reach is what decides the largest room that reads as SEALED (D8). Lowering it below the
    // biggest generated interior would make large halls read as lit.
    // (ChunkRenderManager::setSkyVisibilityFn -- the Chunk mesher's sky bake -- went with D4.)


    // M5.1 -- indirect-light probe field. Created BEFORE the descriptor update below so binding 13
    // is written with the real buffer rather than the inert fallback.
    m_giProbes = std::make_unique<GiProbeField>();
    if (m_giProbes->initialize(vulkanDevice)) {
        vulkanDevice->setGiProbeBuffer(m_giProbes->buffer());
    } else {
        LOG_WARN("RenderCoordinator", "M5.1 probe field unavailable; GI stays off");
        m_giProbes.reset();
    }

    // Trigger descriptor set update to bind the shadow map(s) and the occupancy buffers
    vulkanDevice->updateDescriptorSetsWithTexture();

    // Initialize PostProcessor
    postProcessor = std::make_unique<PostProcessor>(vulkanDevice, windowManager->getWidth(), windowManager->getHeight());
    if (!postProcessor->initialize()) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize PostProcessor!");
    }
    postProcessor->setMoverVelocityDraw([this](VkCommandBuffer cmd) { drawMoverVelocity(cmd); });

    // Update Render Pipelines to use Offscreen Render Pass
    // This switches rendering from directly to swapchain to the offscreen buffer
    renderPipeline->setRenderPass(postProcessor->getSceneRenderPass());
    // We need to recreate the pipelines because they bake in the render pass
    renderPipeline->createGraphicsPipeline(); 
    renderPipeline->createDebugGraphicsPipeline();
    // Also recreate debug line pipeline if it exists/is used
    renderPipeline->createDebugLinePipeline();
    renderPipeline->createCharacterPipeline();
    renderPipeline->createInstancedCharacterPipeline();
    // OIT transparent pass pipeline
    renderPipeline->createOITPipeline(postProcessor->getOITRenderPass());

    // Mirror reflective surface pipeline (uses scene render pass, separate descriptor for reflection texture)
    renderPipeline->createSkyPipeline(postProcessor->getSceneRenderPass());
        renderPipeline->createMirrorPipeline(postProcessor->getSceneRenderPass());
    renderPipeline->createReflectionScenePipeline(postProcessor->getSceneRenderPass());
    renderPipeline->updateMirrorReflectionDescriptor(
        postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());

    // Reflection UBO buffers (must be created after texture atlas + shadow map are bound to main descriptor sets)
    vulkanDevice->createReflectionBuffers();

    dynamicRenderPipeline->setRenderPass(postProcessor->getSceneRenderPass());
    dynamicRenderPipeline->createGraphicsPipelineForDynamicSubcubes();

    // Character instance buffer, shared by every character in the scene (main pass +
    // shadow pass). Sized in PARTS, not characters: the hand-authored humanoid rigs are
    // a few hundred parts, but imported creature rigs are microcube-dense — 3.0-4.7k
    // parts each — so the old 10k cap fit barely three monsters and silently dropped
    // the rest (a 27-creature scene rendered ~2). 262144 x 40 B = 10.5 MB, which holds
    // ~70 dense creatures or several hundred humanoids.
    vulkanDevice->createCharacterInstanceBuffer(kCharacterInstanceCapacity);

    // Recreate Swapchain Framebuffers using PostProcess Render Pass
    // The swapchain framebuffers now need to be compatible with the post-process render pass
    // which outputs to the swapchain surface
    vulkanDevice->createFramebuffers(postProcessor->getPostProcessRenderPass());

    // Re-initialize ImGuiRenderer with the correct render pass (Swapchain Pass)
    // It was initialized with the old render pass in WorldInitializer
    imguiRenderer->cleanup();
    imguiRenderer->initialize(windowManager->getHandle(), vulkanDevice, postProcessor->getPostProcessRenderPass());

    // Initialize GPU Profiler
    gpuProfiler = std::make_unique<GpuProfiler>();
    gpuProfiler->init(vulkanDevice);

    // Initialize VFX particle system + its additive instanced-cube renderer.
    vfxSystem = std::make_unique<VfxSystem>();
    // Let projectiles carry transient point lights via the LightManager.
    vfxSystem->setLightCallbacks(
        [this](const glm::vec3& pos, const glm::vec3& color, float intensity, float radius) {
            return lightManager.addPointLight(LightSource::Vfx, pos, color, intensity, radius);
        },
        [this](int id, const glm::vec3& pos) { lightManager.updatePointLightPosition(id, pos); },
        [this](int id) { lightManager.removeLight(id); },
        // Intensity fade for transient explosion flashes (burst lights).
        [this](int id, float intensity) {
            if (const auto* pl = lightManager.getPointLight(id)) {
                auto upd = *pl;
                upd.intensity = intensity;
                lightManager.updatePointLight(id, upd);
            }
        });
    vfxDirector = std::make_unique<VfxDirector>(vfxSystem.get());
    // Continuous flame VFX manager: spawns a flame tongue per flaming ember voxel.
    fireEmitters = std::make_unique<FireEmitterManager>();
    fireEmitters->setVfx(vfxSystem.get());
    vfxPipeline = std::make_unique<VfxRenderPipeline>();
    vfxPipeline->initialize(
        vulkanDevice->getDevice(),
        vulkanDevice->getPhysicalDevice(),
        postProcessor->getSceneRenderPass(),
        vulkanDevice->getSwapChainExtent()
    );

    // Initialize Water surface pipeline (see docs/archive/Water.md, docs/archive/Water.md).
    // Built against the WATER render pass — water draws after the scene pass so it can sample
    // scene colour + depth (Phase 1).
    waterPipeline = std::make_unique<WaterRenderPipeline>();
    waterPipeline->initialize(
        vulkanDevice->getDevice(),
        vulkanDevice->getPhysicalDevice(),
        postProcessor->getWaterRenderPass(),
        vulkanDevice->getSwapChainExtent(),
        vulkanDevice->getDescriptorSetLayout()
    );
    // Phase 1: water samples the shared planar-reflection texture.
    waterPipeline->setReflectionTexture(
        postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());

    // WaterSystemV3 Phase 1: point both water pipelines at the post-scene taps (half-res scene
    // colour copy for refraction, scene depth for thickness/absorption/soft shorelines). Must be
    // repeated after every swapchain resize — both images are recreated there.
    waterPipeline->setSceneTextures(
        postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(),
        postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());
    // WaterCore Phase F: the simulated water's own surface mesh.
    waterSurfacePipeline = std::make_unique<WaterSurfaceRenderPipeline>();
    waterSurfacePipeline->initialize(vulkanDevice->getDevice(), vulkanDevice->getPhysicalDevice(), postProcessor->getWaterRenderPass(), vulkanDevice->getSwapChainExtent(), vulkanDevice->getDescriptorSetLayout());
    waterSurfacePipeline->setSceneTextures(postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(), postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());

    // Initialize Kinematic Voxel Pipeline (doors, rotating platforms, etc.)
    kinematicPipeline = std::make_unique<KinematicVoxelPipeline>();
    if (!kinematicPipeline->initialize(
            vulkanDevice->getDevice(),
            vulkanDevice->getPhysicalDevice(),
            postProcessor->getSceneRenderPass(),
            vulkanDevice->getSwapChainExtent(),
            vulkanDevice->getDescriptorSetLayout(),
            vulkanDevice->getDescriptorSet(0))) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize KinematicVoxelPipeline");
        kinematicPipeline.reset();
    }
    // Phase 4: let furniture/doors sample the baked light field so they darken indoors
    // and pick up glow/spell light (matches the static world + characters).
    if (kinematicPipeline) {
        // It sampled today's Chunk baked light; D4 deleted the Chunk store. With no Chunk resident the sample was
        // full sky and no block light, which is the constant kept here (D4 finding: no 1/8 m light feed yet).
        kinematicPipeline->setLightSampler([](const glm::vec3&) -> glm::vec4 {
            return glm::vec4(15.0f, 0.0f, 0.0f, 0.0f) / 15.0f;
        });
    }

    // Lightweight grass-blade layer (distance-limited cutout; renders in the opaque scene pass).
    grassPipeline = std::make_unique<GrassRenderPipeline>();
    if (!grassPipeline->initialize(
            vulkanDevice->getDevice(),
            vulkanDevice->getPhysicalDevice(),
            postProcessor->getSceneRenderPass(),
            vulkanDevice->getSwapChainExtent(),
            vulkanDevice->getDescriptorSetLayout())) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize GrassRenderPipeline");
        grassPipeline.reset();
    } else if (shadowMap) {
        // Shadow-caster variant: grass darkens the ground it stands on. Same procedural
        // blade cutout as the visible pass, so a depth-only pass can't stamp solid
        // rectangles into the map.
        // Built against the NEAR cascade map (docs/NearShadowCascade.md): grass casts ONLY
        // there, and this pipeline bakes a STATIC viewport — built against the 8192 mid map
        // but drawn into the 4096 near framebuffer, blade depth landed at 2x the intended
        // UVs (the first post-cascade sweep measured NO SHADOW at every width because of it).
        ShadowMap* grassCasterMap = shadowMapNear ? shadowMapNear.get() : shadowMap.get();
        grassPipeline->initializeShadow(
            grassCasterMap->getRenderPass(),
            VkExtent2D{grassCasterMap->getWidth(), grassCasterMap->getHeight()});
    }

    // Leaf foliage card layer (cutout leaf cards replacing solid leaf voxels; opaque scene pass).
    foliagePipeline = std::make_unique<FoliageRenderPipeline>();
    if (!foliagePipeline->initialize(
            vulkanDevice->getDevice(),
            vulkanDevice->getPhysicalDevice(),
            postProcessor->getSceneRenderPass(),
            vulkanDevice->getSwapChainExtent(),
            vulkanDevice->getDescriptorSetLayout())) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize FoliageRenderPipeline");
        foliagePipeline.reset();
    } else if (shadowMap) {
        // Shadow-caster variant: canopies cast dappled cutout shadows (previously leaf voxels
        // cast NONE — the mesher skips their solid faces, so only trunks shadowed the ground).
        foliagePipeline->initializeShadow(
            shadowMap->getRenderPass(),
            VkExtent2D{shadowMap->getWidth(), shadowMap->getHeight()});
    }
    if (foliagePipeline) {
        // Kinematic foliage (F3): felled trees keep their card canopy while falling.
        foliagePipeline->initializeKinematic(
            postProcessor->getSceneRenderPass(),
            vulkanDevice->getSwapChainExtent(),
            vulkanDevice->getDescriptorSetLayout());
    }

    // Far-terrain LOD tiles (blocky heightmap columns beyond the real-chunk radius).
    farTerrainPipeline = std::make_unique<FarTerrainRenderPipeline>();
    if (!farTerrainPipeline->initialize(
            vulkanDevice->getDevice(),
            vulkanDevice->getPhysicalDevice(),
            postProcessor->getSceneRenderPass(),
            vulkanDevice->getSwapChainExtent(),
            vulkanDevice->getDescriptorSetLayout())) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize FarTerrainRenderPipeline");
        farTerrainPipeline.reset();
    }
    // Far-cascade caster variant — against the FAR map's render pass/extent (static-viewport rule).
    if (farTerrainPipeline && shadowMapFar) {
        farTerrainPipeline->initializeShadow(
            shadowMapFar->getRenderPass(),
            VkExtent2D{shadowMapFar->getWidth(), shadowMapFar->getHeight()},
            vulkanDevice->getDescriptorSetLayout());
    }
    farTerrainManager = std::make_unique<FarTerrainManager>(
        vulkanDevice->getDevice(), vulkanDevice->getPhysicalDevice());

    // Far-tree impostors ride the same tiles (world-look A1 rethink — trees to ~2 km).
    farTreePipeline = std::make_unique<FarTreeRenderPipeline>();
    if (!farTreePipeline->initialize(
            vulkanDevice->getDevice(),
            vulkanDevice->getPhysicalDevice(),
            postProcessor->getSceneRenderPass(),
            vulkanDevice->getSwapChainExtent(),
            vulkanDevice->getDescriptorSetLayout())) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize FarTreeRenderPipeline");
        farTreePipeline.reset();
    }

    // WRv2 M2: instanced tree LOD meshes for the mid band (real voxel geometry, same atlas
    // and lighting as far terrain). The registry activates once the application wires a
    // template provider; until then the whole band stays on cards.
    treeLodPipeline = std::make_unique<TreeLodRenderPipeline>();
    if (!treeLodPipeline->initialize(
            vulkanDevice->getDevice(),
            vulkanDevice->getPhysicalDevice(),
            postProcessor->getSceneRenderPass(),
            vulkanDevice->getSwapChainExtent(),
            vulkanDevice->getDescriptorSetLayout())) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize TreeLodRenderPipeline");
        treeLodPipeline.reset();
    }
    if (treeLodPipeline && shadowMapFar) {
        treeLodPipeline->initializeShadow(
            shadowMapFar->getRenderPass(),
            VkExtent2D{shadowMapFar->getWidth(), shadowMapFar->getHeight()},
            vulkanDevice->getDescriptorSetLayout());
    }
    treeLodMeshes = std::make_unique<TreeLodMeshRegistry>(
        vulkanDevice->getDevice(), vulkanDevice->getPhysicalDevice());
    treeLodMeshes->setMaterialResolver([](const std::string& material, int faceID) -> uint16_t {
        return Core::MaterialRegistry::instance().getTextureIndex(material, faceID);
    });
}

void RenderCoordinator::setTreeTemplateProvider(
    std::function<const VoxelTemplate*(const std::string&)> p) {
    if (treeLodMeshes) treeLodMeshes->setTemplateProvider(std::move(p));
}

void RenderCoordinator::setFarTreesEnabled(bool on) {
    if (treeLodPipeline) treeLodPipeline->params().enabled = on;
    if (farTreePipeline) farTreePipeline->params().enabled = on;
}

bool RenderCoordinator::farTreesEnabled() const {
    return treeLodPipeline ? treeLodPipeline->params().enabled : false;
}

bool RenderCoordinator::structureProxyFullyDiscarded(const glm::vec3& base,
                                                     const glm::vec3& cameraPos,
                                                     float fadeNear0, float minFade) {
    if (minFade != 0.0f || fadeNear0 <= 0.0f) return false;
    return glm::length(base - cameraPos) < fadeNear0 - 1.0f;
}

void RenderCoordinator::rebuildAllStructureLod() {
    // Same path a moved structure takes in setStructureLodTargets: the old entry goes to the retiring
    // list (running build jobs are waited out there, then its buffers enter the frame-deferred
    // graveyard), and a fresh entry with the same AABB re-extracts and rebuilds.
    for (auto& [uuid, e] : structureLod) {
        StructureLod fresh;
        fresh.mn = e.mn;
        fresh.mx = e.mx;
        structureLodRetiring.push_back(std::move(e));
        e = std::move(fresh);
    }
}

void RenderCoordinator::setStructureLodTargets(
    const std::vector<std::tuple<std::string, glm::ivec3, glm::ivec3>>& targets) {
    // RECONCILING, not insert-only (the original insert-only version kept a demolished or
    // moved structure's proxy rendering forever — half of the 2026-08-05 stale-proxy bug).
    std::unordered_set<std::string> incoming;
    incoming.reserve(targets.size());
    for (const auto& [uuid, mn, mx] : targets) {
        incoming.insert(uuid);
        auto it = structureLod.find(uuid);
        if (it != structureLod.end()) {
            if (it->second.mn == mn && it->second.mx == mx) continue;
            // Moved/rotated (AABB changed): the snapshot is stale — rebuild from scratch.
            structureLodRetiring.push_back(std::move(it->second));
            structureLod.erase(it);
        }
        StructureLod e;
        e.mn = mn;
        e.mx = mx;
        structureLod.emplace(uuid, std::move(e));
    }
    for (auto it = structureLod.begin(); it != structureLod.end();) {
        if (!incoming.count(it->first)) {
            structureLodRetiring.push_back(std::move(it->second));
            it = structureLod.erase(it);
        } else {
            ++it;
        }
    }
}

void RenderCoordinator::retireStructureLodEntry(StructureLod& e) {
    StructureLodGrave g;
    for (auto& gl : e.lv) {
        if (gl.vertexBuffer != VK_NULL_HANDLE) g.bufs.push_back({gl.vertexBuffer, gl.vertexMemory});
        if (gl.indexBuffer != VK_NULL_HANDLE) g.bufs.push_back({gl.indexBuffer, gl.indexMemory});
        gl = {};
    }
    if (e.inst != VK_NULL_HANDLE) {
        g.bufs.push_back({e.inst, e.instMem});
        e.inst = VK_NULL_HANDLE;
        e.instMem = VK_NULL_HANDLE;
    }
    if (!g.bufs.empty()) structureLodGraveyard.push_back(std::move(g));
}

void RenderCoordinator::tickStructureLodGraveyard() {
    // Land retiring entries whose async build finished (a running future must not be
    // destroyed — its dtor blocks), then age out the buffer graveyard.
    for (auto it = structureLodRetiring.begin(); it != structureLodRetiring.end();) {
        if (it->job.valid() &&
            it->job.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            ++it;
            continue;
        }
        if (it->job.valid()) it->job.get();   // discard the CPU meshes
        retireStructureLodEntry(*it);
        it = structureLodRetiring.erase(it);
    }
    for (auto it = structureLodGraveyard.begin(); it != structureLodGraveyard.end();) {
        if (--it->framesLeft <= 0) {
            if (treeLodMeshes)
                for (auto& [b, m] : it->bufs) treeLodMeshes->destroyBuffer(b, m);
            it = structureLodGraveyard.erase(it);
        } else {
            ++it;
        }
    }
}

RenderCoordinator::StructureGateResult RenderCoordinator::structureGateProbe(
    const glm::ivec3& mn, const glm::ivec3& mx, const glm::vec3& cameraPos,
    float fadeGateEnd,
    const std::function<bool(const glm::ivec3&)>& hasRenderedGeometryAt) {
    // The tree tile gate's escapes, ported (tileHandoffMinFade in renderFarTerrain — the
    // gate that earned them twice). The original structure gate had NONE of them: a single
    // mid-Y plane where every column voted. Consequences, each red-proven in
    // StructureLodGateTest before this implementation:
    //   - a settlement wider than the residency radius had permanent out-of-range columns
    //     → readiness pinned 0 → minFade 1 → the low-poly proxy rendered SOLID on top of
    //     the real buildings at point-blank range, forever (the 2026-08-05 user bug);
    //   - a tall tower's mid-Y chunk is often pure air (renders no instances) → same veto;
    //   - a structure entirely beyond the band still "voted", overriding the distance fade.
    StructureGateResult res;
    const float midY = (float(mn.y) + float(mx.y)) * 0.5f;
    for (int x = mn.x; x <= mx.x && res.ready; x += 31) {
        for (int z = mn.z; z <= mx.z && res.ready; z += 31) {
            // Columns beyond the fade band don't vote: the per-vertex distance fade already
            // keeps far portions solid, and out-of-residency columns must not veto the part
            // the player is standing in.
            if (glm::length(glm::vec3(float(x), midY, float(z)) - cameraPos) > fadeGateEnd)
                continue;
            ++res.votes;
            // Full Y-span probe (32u chunk stride, one band of slack each way — tree-gate
            // parity): "rendered" means ANY chunk in the column's span has geometry; a
            // mid-plane-only probe reads air chunks on tall structures.
            bool any = false;
            for (int y = mn.y - 32; y <= mx.y + 31 && !any; y += 32)
                any = hasRenderedGeometryAt(glm::ivec3(x, y, z));
            res.ready = any;
        }
    }
    return res;
}

void RenderCoordinator::tickStructureLod(std::vector<TreeLodRenderPipeline::MeshDraw>& meshDraws,
                                         const glm::vec3& cameraPos) {
    if (!chunkManager || !treeLodMeshes) return;
    tickStructureLodGraveyard();

    bool extractedThisFrame = false;   // extraction is main-thread: at most one per frame
    for (auto& [uuid, e] : structureLod) {
        // ---- 1. Extract the structure's voxels once its chunks are resident. -----------
        // D4 follow-up S6: from the SWITCHED world (today's Chunk cubes went with D4; until S6 every structure stayed
        // in state 0 and a settlement beyond the region vanished). Each cube's 1/9 m micro cells (the chain's raster)
        // take the 1/8 m voxel under their centre (the micro_cells rule, Application); materials are palette indices
        // named "#<index>", resolved to textures through the preview's face table when the meshes are built.
        const auto* reads = chunkManager->voxFoundReads();
        if (e.state == 0 && !extractedThisFrame && m_structChunkSource) {
            // S12: every chunk of the box from the source (resident, saved, or stored) -- no visit needed
            struct Src { Core::VoxFound::BlockStore store; std::vector<std::string> names; };
            std::map<std::tuple<int, int, int>, Src> srcs;
            bool allKnown = true;
            const glm::ivec3 c0 = glm::ivec3(glm::floor(glm::vec3(e.mn) / 32.0f)),
                             c1 = glm::ivec3(glm::floor(glm::vec3(e.mx) / 32.0f));
            for (int cx = c0.x; cx <= c1.x && allKnown; ++cx)
                for (int cy = c0.y; cy <= c1.y && allKnown; ++cy)
                    for (int cz = c0.z; cz <= c1.z && allKnown; ++cz) {
                        Src s;
                        allKnown = m_structChunkSource({cx, cy, cz}, s.store, s.names);
                        if (allKnown) srcs.emplace(std::make_tuple(cx, cy, cz), std::move(s));
                    }
            if (allKnown) {
                Core::TemplateLodChain::MicroSoup soup;
                std::unordered_map<std::string, uint16_t> ids;
                for (int x = e.mn.x; x <= e.mx.x; ++x)
                    for (int y = e.mn.y; y <= e.mx.y; ++y)
                        for (int z = e.mn.z; z <= e.mx.z; ++z) {
                            const glm::ivec3 cube(x, y, z);
                            const glm::ivec3 cc = glm::ivec3(glm::floor(glm::vec3(cube) / 32.0f));
                            const Src& s = srcs.at(std::make_tuple(cc.x, cc.y, cc.z));
                            const glm::ivec3 rel = cube - e.mn;
                            const glm::ivec3 base = (cube - cc * 32) * 8;   // the cube's first voxel in its chunk store
                            for (int mx2 = 0; mx2 < 9; ++mx2)
                                for (int my = 0; my < 9; ++my)
                                    for (int mz = 0; mz < 9; ++mz) {
                                        const glm::ivec3 v = base + glm::ivec3((mx2 * 8 + 4) / 9, (my * 8 + 4) / 9,
                                                                               (mz * 8 + 4) / 9);
                                        const uint8_t m = s.store.in(v) ? s.store.at(v) : 0;
                                        if (!m || m >= s.names.size()) continue;
                                        auto it = ids.find(s.names[m]);
                                        if (it == ids.end()) {
                                            it = ids.emplace(s.names[m], uint16_t(soup.materials.size())).first;
                                            soup.materials.push_back(s.names[m]);
                                        }
                                        soup.micros.push_back({rel * 9 + glm::ivec3(mx2, my, mz), it->second});
                                    }
                        }
                if (!soup.micros.empty()) {
                    extractedThisFrame = true;
                    e.state = 1;
                    e.merged = s_proxyMeshMerge;
                    TreeLodMeshRegistry::MeshOptions meshOpt;
                    meshOpt.merge = e.merged;
                    e.job = std::async(std::launch::async, [soup = std::move(soup), meshOpt]() {
                        const auto levels = Core::TemplateLodChain::buildFromSoup(
                            soup, Core::TemplateLodChain::structureConfig());
                        std::array<TreeLodMeshRegistry::CpuMesh, Core::TemplateLodChain::kLevelCount> out;
                        const auto resolve = [](const std::string& mat, int face) -> uint16_t {
                            return Core::MaterialRegistry::instance().getTextureIndex(mat, face);
                        };
                        for (size_t i = 0; i < out.size() && i < levels.size(); ++i)
                            out[i] = TreeLodMeshRegistry::buildLevelMesh(levels[i], resolve,
                                                                         glm::vec3(-0.5f, 0.0f, -0.5f), meshOpt);
                        return out;
                    });
                } else {
                    e.state = 3;   // resident and empty: nothing to draw (state 3 = no proxy)
                }
            }
        }
        // ---- 2. Land finished builds (GPU upload, main thread). ------------------------
        if (e.state == 1 && e.job.valid() &&
            e.job.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            auto cpu = e.job.get();
            bool any = false;
            for (size_t i = 0; i < cpu.size(); ++i)
                any |= treeLodMeshes->uploadLevel(cpu[i], e.lv[i]);
            e.trisL0 = cpu.empty() ? 0u : uint32_t(cpu[0].indices.size() / 3);
            FarTreeInstance inst{};
            inst.localX = 0.5f;
            inst.localZ = 0.5f;
            inst.worldY = float(e.mn.y);
            inst.height = 1.0f;
            inst.canopyR = 1.0f;
            inst.packed = 0;
            e.state = (any && treeLodMeshes->createInstanceBuffer(inst, e.inst, e.instMem))
                          ? 2 : 3;
        }
        // ---- 3. Draw: same fades + residency gate as trees. ----------------------------
        e.lastDist = -1.0f;
        e.lastLevel = -1;
        e.lastMinFade = 0.0f;
        if (e.state != 2) continue;
        const glm::vec3 center = (glm::vec3(e.mn) + glm::vec3(e.mx)) * 0.5f;
        const float dist = glm::length(center - cameraPos);
        e.lastDist = dist;
        if (dist > (treeLodPipeline ? treeLodPipeline->params().bandEnd : 1600.0f)) continue;
        // Residency gate (inverse handoff): while the structure's real chunks are resident
        // the distance fade dissolves the LOD; when they evict, readiness drops and
        // minFade holds it solid — the settlement never just vanishes. The probe itself is
        // the pure structureGateProbe (test-pinned): out-of-band columns must not vote and
        // zero votes must release the proxy, or a structure wider than the load radius pins
        // minFade at 1.0 and renders SOLID on top of the real building forever (the
        // 2026-08-05 stale-proxy bug — same defect class the tree gate fixed twice).
        const float fadeGateEnd =
            treeLodPipeline ? treeLodPipeline->params().fadeNear1 : 260.0f;
        // The shader's smoothstep edge0 (pc.fadeIn.x); 0 = no pipeline = never skip.
        const float fadeGateEnd0 = treeLodPipeline ? treeLodPipeline->params().fadeNear0 : 0.0f;
        const auto gate = structureGateProbe(
            e.mn, e.mx, cameraPos, fadeGateEnd, [this, reads](const glm::ivec3& p) {
                // S6: the switched world draws a chunk while it is in the region (preview shown)
                return reads && m_voxFoundPreview && m_voxFoundPreview->shown &&
                       reads->hasChunk(glm::ivec3(glm::floor(glm::vec3(p) / 32.0f)));
            });
        const float target = (gate.votes == 0 || gate.ready) ? 1.0f : 0.0f;
        e.readiness += (target - e.readiness) * 0.06f;
        // Full 6-level chain, 0-based: L0 (⅓-voxel cells) owns the band right past the
        // handoff, L5 (3-voxel) the tail. Fall back to the nearest coarser built level,
        // then the nearest finer, if the requested one is empty (tiny structures can
        // produce empty coarse levels).
        constexpr int kStructLevels = int(Core::TemplateLodChain::kLevelCount);
        int li = int(std::size(s_structureLevelDist));
        for (int i = 0; i < int(std::size(s_structureLevelDist)); ++i)
            if (dist < s_structureLevelDist[i]) { li = i; break; }
        int chosen = -1;
        for (int c = li; c < kStructLevels && chosen < 0; ++c)
            if (e.lv[size_t(c)].indexCount) chosen = c;
        for (int c = li - 1; c >= 0 && chosen < 0; --c)
            if (e.lv[size_t(c)].indexCount) chosen = c;
        if (chosen < 0) continue;
        const auto& gl = e.lv[size_t(chosen)];
        if (gl.vertexBuffer == VK_NULL_HANDLE) continue;
        e.lastLevel = chosen;
        e.lastMinFade = 1.0f - e.readiness;
        // far_tree_mesh.vert: vFade = max(smoothstep(fadeNear0, fadeNear1, dist), minFade), with
        // dist measured from the instance base = (mn.x + 0.5, mn.y, mn.z + 0.5); the fragment
        // discards when vFade < its Bayer threshold (>= 1/32). With minFade 0 and dist at or
        // inside fadeNear0 every fragment is discarded, so the draw is pure wasted vertex and
        // raster work: a city at street level drew ALL its proxies this way at the finest level
        // (C-100: 104 proxies at L0). 1 u of margin covers CPU-vs-GPU float differences.
        const bool mainDrawInvisible =
            s_structureLodSkipInvisible &&
            structureProxyFullyDiscarded(
                glm::vec3(float(e.mn.x) + 0.5f, float(e.mn.y), float(e.mn.z) + 0.5f), cameraPos,
                fadeGateEnd0, e.lastMinFade);
        if (s_structureLodEnabled && !mainDrawInvisible)
            meshDraws.push_back({gl.vertexBuffer, gl.indexBuffer, gl.indexCount, e.inst, 0, 1,
                                 glm::vec2(float(e.mn.x), float(e.mn.z)), 8.0f,
                                 e.lastMinFade});
        else if (mainDrawInvisible)
            ++lastFrameStats.structureLodSkippedInvisible;
        if (!s_structureLodEnabled) continue;   // attribution: no casters either
        if (!s_structureLodCasters) continue;   // S14 A/B: the far-cascade casters alone
        // Far-cascade caster: this structure at its coarsest BUILT level (single instance,
        // cheap) so distant settlements shade the terrain around them.
        for (int c = kStructLevels - 1; c >= 0; --c) {
            if (e.lv[size_t(c)].indexCount &&
                e.lv[size_t(c)].vertexBuffer != VK_NULL_HANDLE) {
                m_cachedTreeMeshDraws.push_back(
                    {e.lv[size_t(c)].vertexBuffer, e.lv[size_t(c)].indexBuffer,
                     e.lv[size_t(c)].indexCount, e.inst, 0, 1,
                     glm::vec2(float(e.mn.x), float(e.mn.z)), 8.0f, 0.0f});
                break;
            }
        }
    }
}

void RenderCoordinator::setFloraLights(std::vector<Core::VoxFound::FloraStampStats::PlantLight> lights) {
    std::map<std::pair<uint64_t, int>, int> next;
    for (const auto& l : lights) {
        const std::pair<uint64_t, int> k{l.plantId, l.index};
        if (next.count(k)) continue;   // one owner per plant: a duplicate key would be a registration bug -- keep one
        PointLight pl;
        pl.position = l.worldPos;
        pl.color = l.color;
        pl.intensity = l.intensity;
        pl.radius = l.radius;
        auto it = m_floraLightIds.find(k);
        if (it != m_floraLightIds.end() && !lightManager.getPointLight(it->second)) {   // removed from outside (API /
            m_floraLightIds.erase(it);                                                  // editor): add it again
            it = m_floraLightIds.end();
        }
        if (it != m_floraLightIds.end()) {
            pl.id = it->second;
            const PointLight* cur = lightManager.getPointLight(it->second);
            if (!cur || cur->position != pl.position || cur->color != pl.color || cur->intensity != pl.intensity ||
                cur->radius != pl.radius)
                lightManager.updatePointLight(it->second, pl);   // same id: a stage change moves / dims, never re-adds
            next[k] = it->second;
            m_floraLightIds.erase(it);
        } else {
            const int id = lightManager.addPointLight(LightSource::Flora, pl);
            if (id >= 0) next[k] = id;
        }
    }
    for (const auto& [k, id] : m_floraLightIds) lightManager.removeLight(id);
    m_floraLightIds = std::move(next);
}

std::vector<RenderCoordinator::StructureLodInfo> RenderCoordinator::structureLodReport() const {
    std::vector<StructureLodInfo> out;
    out.reserve(structureLod.size());
    for (const auto& [uuid, e] : structureLod) {
        StructureLodInfo info;
        info.uuid = uuid;
        info.mn = e.mn;
        info.mx = e.mx;
        info.state = e.state;
        info.readiness = e.readiness;
        info.lastDist = e.lastDist;
        info.lastLevel = e.lastLevel;
        info.lastMinFade = e.lastMinFade;
        info.trisL0 = e.trisL0;
        info.merged = e.merged;
        out.push_back(std::move(info));
    }
    return out;
}

size_t RenderCoordinator::farTilesPending() const {
    return farTerrainManager ? farTerrainManager->pendingTiles() : 0;
}

RenderCoordinator::LodTierThresholds RenderCoordinator::lodTierThresholds() const {
    LodTierThresholds t;
    if (treeLodPipeline) {
        t.treeFadeNear0 = treeLodPipeline->params().fadeNear0;
        t.treeFadeNear1 = treeLodPipeline->params().fadeNear1;
        t.treeBandEnd   = treeLodPipeline->params().bandEnd;
    }
    if (farTreePipeline) {
        t.cardFadeFar0 = farTreePipeline->params().fadeFar0;
        t.cardFadeFar1 = farTreePipeline->params().fadeFar1;
    }
    if (grassPipeline) {
        t.grassRadius    = grassPipeline->params().radius;
        t.grassFadeRange = grassPipeline->params().fadeRange;
    }
    if (foliagePipeline) t.foliageRadius = foliagePipeline->params().radius;
    t.shadowDistance = s_shadowDistance;
    return t;
}

void RenderCoordinator::setBloomRadiusScale(float s) {
    m_bloomRadiusScale = (s > 0.0f) ? s : 1.0f;
}

void RenderCoordinator::setBloomClampMul(float c) {
    m_bloomClampMul = (c > 0.0f) ? c : 0.5f;
}

RenderCoordinator::~RenderCoordinator() {
    // Explicit, not `= default`: the light-occupancy buffers must be released while the Vulkan
    // device is still alive.
    destroyScreenshotReadbackResources(true);
    destroyMoverVelocityPipeline();
    if (m_lightOccupancy) m_lightOccupancy->cleanup();
    if (vulkanDevice && !m_retiredBuffers.empty()) {   // phase 4 budget: the retired buffers too
        vkDeviceWaitIdle(vulkanDevice->getDevice());
        reapRetiredBuffers(true);
    }
    releaseVoxFoundBuffer();
    releaseVoxFoundPoolStage();   // F2.17
    releaseVoxFoundTexBuffer();
    releaseVoxFoundCull();
    releaseVoxFoundShadowCull();
    releaseVoxFoundBodies();   // F5.3
    if (m_matSimBuffer != VK_NULL_HANDLE && vulkanDevice) {   // MatSim P1b raw-cell view buffer
        vkUnmapMemory(vulkanDevice->getDevice(), m_matSimMemory);
        vkDestroyBuffer(vulkanDevice->getDevice(), m_matSimBuffer, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), m_matSimMemory, nullptr);
        m_matSimBuffer = VK_NULL_HANDLE; m_matSimMemory = VK_NULL_HANDLE; m_matSimMapped = nullptr;
    }
}

// ---------------------------------------------------------------------------------------------
// M1b — mirror Physics::VoxelOccupancyGrid onto the GPU.
//
// This does NOT derive occupancy. It flattens what the physics grid already says, so the CPU's
// idea of solidity and the GPU's cannot drift. See VoxelLightOccupancy.h for why the physics
// grid is the source rather than the mesher (the mesher builds sub-voxel occupancy AFTER it bakes
// faces — defect D5 — so anything sourced from it sees stale sub-voxel geometry).
// ---------------------------------------------------------------------------------------------
void RenderCoordinator::setGpuParticlePhysics(GpuParticlePhysics* gpp) {
    m_gpuParticles = gpp;
    // DebrisInteractionPlan 1c: debris collides against THIS occupancy (the one CPU physics and
    // lighting already share), not a private bitfield. Wired once; the box goes every frame.
    if (!m_gpuParticles || !m_gpuParticles->isInitialized()) return;
    if (!m_lightOccupancy || !m_lightOccupancy->ready()) {
        LOG_ERROR("RenderCoordinator", "shared occupancy pool unavailable: GPU debris will be HELD "
                                       "everywhere (frozen_unknown) instead of colliding");
        return;
    }
    VkBuffer dir[GpuParticlePhysics::OCC_FRAME_SLOTS];
    VkBuffer pool[GpuParticlePhysics::OCC_FRAME_SLOTS];
    for (uint32_t s = 0; s < GpuParticlePhysics::OCC_FRAME_SLOTS; ++s) {
        dir[s]  = m_lightOccupancy->directoryBuffer(s);
        pool[s] = m_lightOccupancy->poolBuffer(s);
    }
    m_gpuParticles->setStaticOccupancyBuffers(dir, m_lightOccupancy->directoryBytes(),
                                              pool, m_lightOccupancy->poolBytes());
}

void RenderCoordinator::updateLightOccupancy() {
    if (!chunkManager || !vulkanDevice || !m_lightOccupancy) return;

    // Async fill/clear/generate jobs write chunk grids off the main thread under the chunk WRITE
    // lock; this pass read them with no lock and could pack a grid mid-write (1c step 5, GAP 6).
    // Skip the whole pass while a job holds it: nothing is lost, because every grid the job
    // touched carries a new revision and is repacked on the first frame after the job finishes.
    std::shared_lock<std::shared_mutex> jobGuard(chunkManager->chunkAccessMutex(), std::try_to_lock);
    if (!jobGuard.owns_lock()) { ++m_lightOccJobSkips; return; }

    // The covered box follows the viewer. Chunk-quantised, so this is a no-op until the camera
    // crosses a chunk boundary. Done BEFORE the residency scan so this frame's scan is measured
    // against the box the flush will actually pack with.
    const glm::ivec3 boxBefore = m_lightOccupancy->boxMinChunk();
    if (camera) {
        m_lightOccCentreSource = camera->getPosition();
        m_lightOccupancy->setViewCentre(m_lightOccCentreSource);
    }
    if (m_lightOccupancy->boxMinChunk() != boxBefore) {
        // The box moved: chunks it dropped must be re-offered, so their cached revisions are stale.
        m_lightOccRevisions.clear();
    }

    // Budgeted so first-frame residency (hundreds of chunks) spreads over frames instead of
    // stalling. A chunk that has not been flattened yet is simply absent from the pool, which
    // reads as "no occlusion" — wrong-but-bright for a frame or two, never wrong-and-solid.
    constexpr int kChunksPerFrame = 24;
    int budget = kChunksPerFrame;

    std::unordered_set<glm::ivec3, LightOccOriginHash> seen;
    m_lightOccLoadedChunks = 0;
    m_lightOccOutOfBox = 0;

    // Collect every changed chunk first, then let chooseRepackOrder spend the budget: EDITS to
    // resident chunks before first-time residency (DebrisInteractionPlan 1c). Walking the map and
    // packing as we went served chunks in hash order, so a just-blasted chunk could wait frames
    // behind newly streamed ones while GPU debris collided with its stale, still-solid cells.
    std::vector<RepackCandidate> changed;
    if (voxFoundOccupancyActive()) {   // F7.3b: the new store's chunks instead of chunkMap
        const std::vector<glm::ivec3> cs = m_voxFoundOcc->chunks();
        m_lightOccLoadedChunks = cs.size();
        std::vector<std::pair<glm::ivec3, uint32_t>> vfChanged;   // parallel to `changed`: chunk coord, revision
        for (const glm::ivec3& c : cs) {
            const glm::ivec3 origin = c * 32;
            if (PackedOccupancyPool::directoryIndex(origin, m_lightOccupancy->boxMinChunk()) < 0) {
                ++m_lightOccOutOfBox;
                continue;
            }
            seen.insert(origin);
            const uint32_t rev = m_voxFoundOcc->revisionOf(c);
            const auto it = m_lightOccRevisions.find(origin);
            if (it != m_lightOccRevisions.end() && it->second == rev) continue;
            changed.push_back({origin, it != m_lightOccRevisions.end()});
            vfChanged.push_back({c, rev});
        }
        const RepackPlan plan = chooseRepackOrder(changed, budget);
        for (const size_t i : plan.order) {
            Graphics::ChunkLightOccupancy ready;   // phase 4 budget: a re-stamp worker's, when it has one
            if (m_voxFoundOcc->takeReady && m_voxFoundOcc->takeReady(vfChanged[i].first, vfChanged[i].second, ready))
                m_lightOccupancy->setChunk(changed[i].origin, std::move(ready));
            else if (const Core::VoxFound::BlockStore* st = m_voxFoundOcc->storeOf(vfChanged[i].first))
                m_lightOccupancy->setChunk(changed[i].origin, Core::VoxFound::lightOccupancyOf(*st));
            m_lightOccRevisions[changed[i].origin] = vfChanged[i].second;
        }
        m_lightOccEditBacklog = plan.editBacklog;
        m_lightOccResidencyBacklog = plan.residencyBacklog;
    }
    // (The feed from today's Chunk occupancy grids went with D4: the switched world's store is the only feed.)

    // Drop chunks that have unloaded. Without this their geometry would keep occluding light in
    // air the player can now walk through.
    for (auto it = m_lightOccRevisions.begin(); it != m_lightOccRevisions.end(); ) {
        if (seen.count(it->first)) { ++it; continue; }
        m_lightOccupancy->removeChunk(it->first);
        it = m_lightOccRevisions.erase(it);
    }

    // Repack on the CPU only. The copy into GPU-visible memory happens after this frame slot's
    // fence (uploadToSlot, below the Fence Wait in drawFrame): this point runs BEFORE that wait,
    // while the other in-flight frame may still be reading, and rewriting here tore its reads.
    m_lightOccupancy->flushIfDirty();

    // Tell the shaders where the box sits and that the buffers are real. The box is the one the
    // LATEST pack was built with, and this frame's slot receives exactly that pack before its
    // command buffer is recorded -- a frame where the two disagreed would read every chunk at the
    // wrong offset.
    vulkanDevice->setLightOccupancyBox(m_lightOccupancy->stats().boxMinChunk,
                                       m_lightOccupancy->ready(),
                                       m_lightOccupancy->microPerAxis());
}

void RenderCoordinator::drawSky(VkCommandBuffer cmd, const glm::mat4* viewOverride) {
    if (!m_skyEnabled) return;
    if (!renderPipeline || renderPipeline->getSkyPipeline() == VK_NULL_HANDLE) return;
    if (!windowManager) return;

    // Camera basis in WORLD space, straight out of the view matrix. glm::lookAt stores the basis in
    // the ROWS of the rotation part, so right/up/-forward are read across the columns:
    //   view[0] = (right.x, up.x, -fwd.x, 0), view[1] = (right.y, ...), view[2] = (right.z, ...)
    const glm::mat4& v = viewOverride ? *viewOverride : cachedViewMatrix;   // S7: the reflected view in mirrors
    const glm::vec3 right   = glm::vec3(v[0][0], v[1][0], v[2][0]);
    const glm::vec3 up      = glm::vec3(v[0][1], v[1][1], v[2][1]);
    const glm::vec3 forward = -glm::vec3(v[0][2], v[1][2], v[2][2]);

    // Focal terms from the projection. proj[0][0] = 1/(aspect*tan(fovX/2)) and
    // proj[1][1] = 1/tan(fovY/2) NEGATED by the engine's Vulkan Y flip. Taking the reciprocals
    // SIGNED means the flip rides along inside camUp and the shader never has to know about it.
    // Deliberately not inverse(viewProj): this engine uses reverse-Z with an infinite far plane, and
    // un-projecting a clip point would be three separate chances to get a convention wrong.
    const float a00 = cachedProjectionMatrix[0][0];
    const float a11 = cachedProjectionMatrix[1][1];
    const float scaleX = (std::abs(a00) > 1e-6f) ? (1.0f / a00) : 1.0f;
    const float scaleY = (std::abs(a11) > 1e-6f) ? (1.0f / a11) : 1.0f;

    // Altitude for the scattering march. One cube voxel is ~1 m (81 fine cells at ~1.23 cm), and
    // kSeaLevelY is the shared sea-level datum, so world Y maps to metres almost directly. Clamped
    // to >= 1 because a viewer at exactly the planet's surface makes the horizon march degenerate.
    // kSeaLevelY (WorldConstants.h) is the shared sea-level datum — consumed, never re-declared.
    const float altitudeM = std::max(1.0f, (camera ? camera->getPosition().y : 0.0f) - Phyxel::Core::kSeaLevelY);

    // ⚠️ THE SIGN. sunDirection / moonDirection are the direction the light TRAVELS (downward at
    // noon); the atmosphere model wants a vector pointing AT the body. Handing these over unflipped
    // renders a permanent midnight — pinned by AtmosphereTest.DirectionConventionIsTowardTheBody.
    Vulkan::RenderPipeline::SkyPushConstants push{};
    push.camRight   = glm::vec4(right * scaleX, altitudeM);
    // w: how overcast the sky is when the cloud volume is NOT drawn (the flat grey stand-in).
    const bool cloudVolume = postProcessor && Core::QualitySettings::instance().knobs().cloudsEnabled &&
                             postProcessor->fxAvailable(PostProcessor::FxId::Clouds);
    push.camUp      = glm::vec4(up * scaleY, (m_weather.frame().owned && !cloudVolume) ? m_weather.frame().overcast : 0.0f);
    // The sky goes through the SAME exposure and curve as the world; a sky with its own would drift
    // from the ground it meets, and that seam is the most visible artifact available.
    push.camForward = glm::vec4(forward, m_exposure);
    // The primary STAR, not the dominant light: the atmosphere is lit by the sun even when
    // the moon is what is lighting the ground.
    push.toSun      = glm::vec4(m_skyStarDir, static_cast<float>(m_tonemapCurve));
    push.toMoon     = glm::vec4(skyMoonToward(), m_skyBodies.fullSphereSpace ? 1.0f : 0.0f);

    // This pass runs before the scene pass sets its own dynamic state, so it sets its own.
    VkViewport viewport{};
    viewport.x = 0.0f; viewport.y = 0.0f;
    viewport.width  = static_cast<float>(windowManager->getWidth());
    viewport.height = static_cast<float>(windowManager->getHeight());
    viewport.minDepth = 0.0f; viewport.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {static_cast<uint32_t>(windowManager->getWidth()),
                      static_cast<uint32_t>(windowManager->getHeight())};
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getSkyPipeline());
    // sky.frag reads the celestial-body arrays out of the shared UBO, so set 0 must be bound.
    vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getSkyPipelineLayout());
    vkCmdPushConstants(cmd, renderPipeline->getSkyPipelineLayout(),
                       VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(push), &push);
    // Three vertices, no buffers, no descriptor sets.
    vkCmdDraw(cmd, 3, 1, 0, 0);
}

bool RenderCoordinator::initUISystem() {
    if (!postProcessor || !vulkanDevice || !windowManager) return false;

    m_uiSystem = std::make_unique<UI::UISystem>(
        vulkanDevice, windowManager->getWidth(), windowManager->getHeight());

    // Init against the POST-PROCESS (swapchain) render pass — NOT the scene pass.
    //
    // The HUD used to init against the scene pass so it landed in the offscreen HDR image and was
    // therefore visible in the editor's docked viewport. That also put it INSIDE the grade:
    // `compositeToGrade` ran bloom and AgX over it as if it were world geometry. Because
    // `ui.frag` writes authored display-referred colours (0..1) into a buffer holding physical
    // radiance — where a lit noon surface is only ~0.02-0.2 — every HUD pixel sat 4-8x above the
    // bright-pass threshold (1.0/exposure = 0.125) and bloomed harder than the sunlit world, and
    // an authored 0.5 tonemapped as AgX(4.0), i.e. near-white.
    //
    // UI belongs in display space, after the grade. See docs/archive/UnifiedLightingPlan.md D18 for the
    // measurements, and note this RESTORES the original contract still documented on
    // UISystem::render ("call inside the post-process render pass").
    //
    // The editor viewport case is handled by placement instead: the HUD draws after ImGui and is
    // rectangled into the docked viewport via UIRenderer::setViewportRect().
    if (!m_uiSystem->initialize(postProcessor->getPostProcessRenderPass())) {
        LOG_ERROR("RenderCoordinator", "Failed to initialize UISystem");
        m_uiSystem.reset();
        return false;
    }
    LOG_INFO("RenderCoordinator", "UISystem initialized successfully");
    return true;
}

void RenderCoordinator::setMaxChunkRenderDistance(float distance) {
    maxChunkRenderDistance = distance;
}

void RenderCoordinator::setWaves(float amplitude, float wavelength, float windDirectionRadians) {
    if (!waterPipeline) return;
    waterPipeline->setWaves(amplitude, wavelength, windDirectionRadians);
}

void RenderCoordinator::setWindSpeed(float metresPerSecond) {
    if (!waterPipeline) return;
    waterPipeline->setWindSpeed(metresPerSecond);
}

float RenderCoordinator::windSpeed() const {
    return waterPipeline ? waterPipeline->windSpeed() : 0.0f;
}

glm::vec3 RenderCoordinator::waveSettings() const {
    if (!waterPipeline) return glm::vec3(0.0f);
    return glm::vec3(waterPipeline->waveAmplitude(), waterPipeline->waveLength(),
                     waterPipeline->windDirection());
}

void RenderCoordinator::setWaterLook(bool active, float turbidity, float roughness) {
    m_waterLookActive = active;
    m_waterLookTurbidity = turbidity;
    m_waterLookRoughness = roughness;   // the underwater overlay's turbidity reads the override
}

glm::vec3 RenderCoordinator::waterLook() const {
    return glm::vec3(m_waterLookActive ? 1.0f : 0.0f, m_waterLookTurbidity, m_waterLookRoughness);
}

// Is the eye under water, and how deep? (WaterSystemV3 Phase 1 item 5.)
//
// Two sources, in priority order:
//   1. The SIM, whenever the camera is inside its region. It is the only thing that knows about
//      lakes at any altitude AND is connectivity-gated — a sealed dry cavity below sea level reads
//      DRY here, where a bare "camera.y < seaLevel" test would wrongly fog it.
//   (2. Sea level, the old flat sheet's fallback - deleted with the sheet, WaterCore §55.2 W6.1b: a level with no water
//    under it is the universal water level the owner's rule forbids.)
//
// Both fade over a short band at the surface so breaking through doesn't pop.
float RenderCoordinator::cameraSubmergence(float& depthBelow) const {
    depthBelow = 0.0f;
    if (!camera) return 0.0f;
    const glm::vec3 eye = camera->getPosition();

    // ⚑GROUND: 0.35 voxel ≈ the slice a swimmer's eye passes through as it breaks the surface —
    // long enough to read as a fade, short enough to feel immediate.
    const float BAND = 0.35f;

    if (m_waterDepthQuery) {   // 52 W4.1: the new water (the host's readers: the volumes, else the record)
        depthBelow = std::max(0.0f, m_waterDepthQuery(eye));
        return glm::clamp(depthBelow / BAND, 0.0f, 1.0f);
    }
    return 0.0f;
}

// Metered exposure, in the reference engine's form (JC Voxel AutoExposure + adapt_exposure):
//   factor   = clamp(key / brightness, minimum, maximum)
//   exposure = authored exposure * factor          (the authored value compensates on top)
// eased by a share 1 - exp(-speed * dt) per frame, the first reading snapping to its target.
//
// CALIBRATION. The reference's defaults (key 0.5, 1..5) are written for ITS scene brightness; ours
// is different, so `brightness` here is the metered luminance times kExposureUnit (the engine's
// calibrated default exposure), and the key and maximum are fitted to our worlds. The fit, measured
// values and the rule behind it are in docs/LightingPipeline.md section 6 ("Metered exposure").
// The rule: open daylight keeps the authored exposure (factor 1), nothing is ever darkened
// (minimum 1, as in the reference), and the maximum is low enough that night still reads as night.
static constexpr float kExposureUnit = 8.0f;             // == the default m_authoredExposure
static constexpr float kAutoExposureKeyDefault = 0.12f;  // reference 0.5; fitted 2026-12-22, see the doc
static constexpr float kAutoExposureMinDefault = 1.0f;
static constexpr float kAutoExposureMaxDefault = 1.5f;   // reference 5.0; fitted 2026-12-22, see the doc
static constexpr float kAutoExposureSpeed = 3.0f;

void RenderCoordinator::updateAutoExposure() {
    if (!postProcessor) return;
    if (m_autoExposureKey <= 0.0f) m_autoExposureKey = kAutoExposureKeyDefault;
    if (m_autoExposureMin <= 0.0f) m_autoExposureMin = kAutoExposureMinDefault;
    if (m_autoExposureMax <= 0.0f) m_autoExposureMax = kAutoExposureMaxDefault;
    static auto last = std::chrono::steady_clock::now();
    const auto now = std::chrono::steady_clock::now();
    const float dt = std::min(0.25f, std::chrono::duration<float>(now - last).count());
    last = now;

    const bool want = Core::QualitySettings::instance().knobs().exposureAuto && !m_exposureDebugOverride &&
                      vulkanDevice->getDebugShadowMode() == 0;
    postProcessor->setMetering(want);
    if (!want) {
        if (m_autoExposure.active && !m_exposureDebugOverride) m_exposure = m_authoredExposure;
        m_autoExposure = AutoExposureState{};
        return;
    }
    const bool wasMetered = m_autoExposure.metered;
    m_autoExposure.active = true;
    const float hiFactor = std::max(m_autoExposureMax, m_autoExposureMin);
    m_autoExposure.lo = m_authoredExposure * m_autoExposureMin;
    m_autoExposure.hi = m_authoredExposure * hiFactor;
    float lum = 0.0f;
    m_autoExposure.metered = postProcessor->readMeteredLuminance(lum);
    if (!m_autoExposure.metered) return;                 // hold the current exposure until a reading exists
    m_autoExposure.luminance = lum;
    m_autoExposure.brightness = lum * kExposureUnit;
    m_autoExposure.factor = std::clamp(m_autoExposureKey / std::max(m_autoExposure.brightness, 1e-6f),
                                       m_autoExposureMin, hiFactor);
    m_autoExposure.target = m_authoredExposure * m_autoExposure.factor;
    if (!wasMetered) m_exposure = m_autoExposure.target;  // the first reading snaps, as in the reference
    else m_exposure += (m_autoExposure.target - m_exposure) * (1.0f - std::exp(-kAutoExposureSpeed * dt));
}

void RenderCoordinator::setTaaPointSample(bool on) { if (postProcessor) postProcessor->setTaaPointSample(on); }
bool RenderCoordinator::getTaaPointSample() const { return postProcessor && postProcessor->getTaaPointSample(); }
void RenderCoordinator::setTaaDebug(int bits) { if (postProcessor) postProcessor->setTaaDebug(bits); }
int  RenderCoordinator::getTaaDebug() const { return postProcessor ? postProcessor->getTaaDebug() : 0; }
bool RenderCoordinator::taaRanLastFrame() const { return postProcessor && postProcessor->taaRanLastFrame(); }
bool RenderCoordinator::taaHistoryWasValid() const { return postProcessor && postProcessor->taaHistoryWasValid(); }

void RenderCoordinator::render() {
    updateAutoExposure();
    drawFrame();
}

void RenderCoordinator::refreshVoxFoundDrawn() {
    const auto* pv = m_voxFoundPreview;
    const uint64_t rev = pv ? pv->revision : ~0ull;
    if (pv == m_vfDrawnPreview && rev == m_vfDrawnRevision) return;
    m_vfDrawnPreview = pv;
    m_vfDrawnRevision = rev;
    m_vfDrawnChunks.clear();
    m_vfDrawnColumns.clear();
    if (!pv || !pv->shown) return;
    constexpr int64_t kOff = 1ll << 20;
    for (const auto& c : pv->chunks) {
        if (c.faceCount == 0 && c.sprigCount == 0) continue;
        m_vfDrawnChunks.insert((uint64_t(c.chunk.x + kOff) << 42) | (uint64_t(c.chunk.y + kOff) << 21) |
                               uint64_t(c.chunk.z + kOff));
        m_vfDrawnColumns.insert((uint64_t(int64_t(c.chunk.x) + (1ll << 30)) << 32) |
                                uint64_t(int64_t(c.chunk.z) + (1ll << 30)));
    }
}

bool RenderCoordinator::voxFoundChunkDrawn(const glm::ivec3& chunk) {
    refreshVoxFoundDrawn();
    constexpr int64_t kOff = 1ll << 20;
    return m_vfDrawnChunks.count((uint64_t(chunk.x + kOff) << 42) | (uint64_t(chunk.y + kOff) << 21) |
                                 uint64_t(chunk.z + kOff)) > 0;
}

bool RenderCoordinator::voxFoundColumnDrawn(int cx, int cz) {
    refreshVoxFoundDrawn();
    return m_vfDrawnColumns.count((uint64_t(int64_t(cx) + (1ll << 30)) << 32) | uint64_t(int64_t(cz) + (1ll << 30))) > 0;
}

void RenderCoordinator::updateVfx(float dt) {
    // Director first: it drains last frame's events and fires new emissions
    // (spawning into vfxSystem), which the integrate pass below then ticks.
    if (vfxDirector) vfxDirector->update(dt);

    // Drive continuous flame VFX from the world's state=flaming voxels: gather
    // every flaming ember position from the loaded chunks (each chunk caches its
    // own list at bake time) and let the fire manager reconcile flame tongues.
    // sync() only spawns/dismisses on change, so a steady fire costs ~nothing.
    if (fireEmitters && chunkManager) {
        // Since D4 the embers are the switched world's: state=flaming voxels register at spawn
        // (ChunkManager::addFlamingPoints); one burns while its 1 m cube still holds matter there (a lone micro
        // can convert to no 1/8 m voxel under its own centre, so the cube is the test).
        std::vector<glm::vec3> flaming;
        for (const auto& p : chunkManager->flamingPoints()) {
            const glm::ivec3 c(static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.y)), static_cast<int>(std::floor(p.z)));
            if (chunkManager->hasVoxelAt(c)) flaming.push_back(p);
        }
        m_flamingBurning = flaming.size();
        fireEmitters->sync(flaming);
    }

    // M5.1 -- refresh the probe grid origin each frame. Snapped to the probe lattice inside
    // gridFor(), because an unsnapped grid slides under the sampler and every probe changes every
    // frame, which reads as a crawl over every surface.
    if (m_giProbes && camera) {
        const glm::vec4 grid = GiProbeField::gridFor(camera->getPosition());
        vulkanDevice->setGiProbeGrid(grid);
        vulkanDevice->setGiEnabled(m_giEnabled);
    }

    // U3.2 — EMISSIVE VOXELS ARE REAL LIGHTS.
    //
    // Same shape as the flame sync above: each chunk caches its own emissive list at bake time,
    // and this reconciles the union into LightManager. A glow block therefore lights its room
    // through the SAME path as a torch or a spell -- inverse-square, normal-dependent, and occluded
    // by M2's traced visibility term -- instead of seeding a per-cell flood that could do none of
    // those things.
    //
    // Reconciled on CHANGE, not per frame: re-registering every frame would churn light IDs and
    // defeat the id tie-break that keeps U3.1's selection stable frame to frame. The hash is over
    // position/colour/radius, so a chunk remesh that does not move an emitter costs nothing.
    if (chunkManager) {
        const auto reconcileStart = std::chrono::steady_clock::now();   // I3: census cpu_ms
        size_t h = 1469598103934665603ull;
        auto mix = [&h](float f) {
            uint32_t b; std::memcpy(&b, &f, 4);
            h = (h ^ b) * 1099511628211ull;
        };
        size_t count = 0;
        for (const auto& e : m_voxFoundEmissive) {   // the switched world's (D4 follow-up; was today's Chunks')
            mix(e.worldPos.x); mix(e.worldPos.y); mix(e.worldPos.z);
            mix(e.color.r); mix(e.color.g); mix(e.color.b);
            mix(e.baseIntensity > 0.0f ? e.baseIntensity : e.intensity); mix(e.radius); mix(e.extent);
            mix(e.areaHalfExtent.x); mix(e.areaHalfExtent.y); mix(e.areaHalfExtent.z);
            mix(float(e.lobeCount)); mix(e.castShadows ? 1.0f : 0.0f);
            for (uint32_t li = 0; li < e.lobeCount && li < 4; ++li) {
                mix(e.lobeCenterOffset[li].x); mix(e.lobeCenterOffset[li].y); mix(e.lobeCenterOffset[li].z);
                mix(e.lobeHalfExtent[li].x); mix(e.lobeHalfExtent[li].y); mix(e.lobeHalfExtent[li].z);
            }
            ++count;
        }
        const auto hashEnd = std::chrono::steady_clock::now();
        m_emitterStats.hashMs = std::chrono::duration<double, std::milli>(hashEnd - reconcileStart).count();
        m_emitterStats.emitters = count;
        if (h != m_emissiveLightHash || count != m_emissiveLightIds.size()) {
            // Circuit sources carry an authored stable identity. Reuse their
            // LightManager entry across lobe/intensity edits so selection and
            // GPU ordering do not churn when a room is iterated or reloaded.
            std::unordered_map<uint64_t, int> reusable;
            for (size_t i = 0; i < m_emissiveLightIds.size() && i < m_emissiveLightIdentities.size(); ++i)
                if (m_emissiveLightIdentities[i]) reusable.emplace(m_emissiveLightIdentities[i], m_emissiveLightIds[i]);
            std::vector<int> nextIds;
            std::vector<uint64_t> nextIdentities;
            nextIds.reserve(count);
            nextIdentities.reserve(count);
            for (const auto& e : m_voxFoundEmissive) {
                PointLight light;
                light.position = e.worldPos;
                light.color = e.color;
                light.intensity = e.intensity;
                light.radius = e.radius;
                light.extent = e.extent;
                light.areaHalfExtent = e.areaHalfExtent;
                light.castsShadows = e.castShadows;
                light.lobeCount = std::min<uint32_t>(e.lobeCount, MAX_POINT_LIGHT_LOBES);
                for (uint32_t li = 0; li < light.lobeCount; ++li) {
                    light.lobeCenterOffset[li] = e.lobeCenterOffset[li];
                    light.lobeHalfExtent[li] = e.lobeHalfExtent[li];
                }
                int id = -1;
                const auto old = e.stableIdentity ? reusable.find(e.stableIdentity) : reusable.end();
                if (old != reusable.end()) {
                    id = old->second;
                    lightManager.updatePointLight(id, light);
                    reusable.erase(old);
                } else {
                    id = lightManager.addPointLight(LightSource::EmissiveVoxel, light);
                }
                if (id >= 0) {
                    nextIds.push_back(id);
                    nextIdentities.push_back(e.stableIdentity);
                }
            }
            for (const auto& [identity, id] : reusable) lightManager.removeLight(id);
            // Non-circuit emitters have no reusable identity and are replaced.
            for (size_t i = 0; i < m_emissiveLightIds.size(); ++i) {
                const uint64_t identity = i < m_emissiveLightIdentities.size() ? m_emissiveLightIdentities[i] : 0;
                if (!identity) lightManager.removeLight(m_emissiveLightIds[i]);
            }
            m_emissiveLightIds = std::move(nextIds);
            m_emissiveLightIdentities = std::move(nextIdentities);
            m_emissiveLightHash = h;
            m_emitterStats.lastRebuildMs = std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - hashEnd).count();
            ++m_emitterStats.rebuilds;
            LOG_INFO_FMT("Lighting", "U3.2: " << m_emissiveLightIds.size()
                         << " emissive voxel lights registered (" << count << " emitters found)");
        }
        m_emissiveCircuitTime += std::max(0.0f, dt);
        for (size_t i = 0; i < m_voxFoundEmissive.size() && i < m_emissiveLightIds.size(); ++i) {
            auto& e = m_voxFoundEmissive[i];
            if (e.circuitId.empty() || e.baseIntensity <= 0.0f) continue;
            const bool storyEnabled = e.flicker.storyEnable.empty() ||
                                      (m_emissiveCircuitStoryResolver &&
                                       m_emissiveCircuitStoryResolver(e.flicker.storyEnable));
            const float factor = Core::VoxFound::circuitFlickerFactor(
                e.flicker, m_emissiveCircuitTime, storyEnabled);
            const float current = e.baseIntensity * factor;
            if (std::abs(current - e.intensity) <= 1.0e-5f) continue;
            e.intensity = current;
            if (const PointLight* existing = lightManager.getPointLight(m_emissiveLightIds[i])) {
                PointLight updated = *existing;
                updated.intensity = current;
                lightManager.updatePointLight(m_emissiveLightIds[i], updated);
            }
        }
    }

    // Effect-time hold: VFX (fire/field light pulse) ticks with dt 0; the emissive reconcile
    // above still ran with the real frame.
    if (vfxSystem) vfxSystem->update(s_effectTimeFrozen ? 0.0f : dt);
}

size_t RenderCoordinator::renderStaticGeometry(StaticDrawPass pass) {
    // Render static cubes and static subcubes using the standard pipeline
    // Note: Pipeline is already bound in drawFrame() - don't rebind here
    // as it would overwrite the debug pipeline if debug mode is enabled
    //
    // P-DP (docs/PerfProgram2026-09.md): with the depth prepass ON this runs TWICE per frame -
    // DepthPrepass (culls + draws depth-only) then ShadeAfterPrepass (reuses the SAME culled list,
    // so the two passes draw identical instance ranges and write/test identical depth). Only the
    // shading pass counts toward the per-view tier census.
    const TierDrawStats tierStatsBefore = m_tierDrawStats;
    struct TierStatsRestore {
        RenderCoordinator* rc; const TierDrawStats* snap; bool active;
        ~TierStatsRestore() { if (active) rc->m_tierDrawStats = *snap; }
    } tierRestore{this, &tierStatsBefore, pass == StaticDrawPass::DepthPrepass};

    size_t renderedChunks = 0;
    // F2.8 A/B (docs/VoxelFoundationPlan.md): today's world hidden. An empty visible list also hides the grass
    // and leaf cards, which ride on it.
    if (m_hideWorld) {
        visibleChunkIndices.clear();
        return 0;
    }

    // Draw indexed cubes using chunk manager with proper culling
    // (Today's Chunk draw -- distance / frustum / occlusion cull, per-chunk instance buffers -- went with D4.
    // visibleChunkIndices stays empty; the switched world draws in renderVoxFoundPreview.)
    (void)pass;

    return renderedChunks;
}

void RenderCoordinator::setVoxFoundGrass(const std::vector<std::pair<glm::ivec3, std::vector<GrassInstanceData>>>& chunks) {
    std::vector<std::pair<glm::ivec3, const std::vector<GrassInstanceData>*>> refs;
    refs.reserve(chunks.size());
    for (const auto& [o, v] : chunks) refs.emplace_back(o, &v);
    setVoxFoundGrass(refs);
}

void RenderCoordinator::setVoxFoundGrass(const std::vector<std::pair<glm::ivec3, const std::vector<GrassInstanceData>*>>& chunks) {
    if (!vulkanDevice) return;
    // phase 4 budget: the old buffer is retired (freed after the frames in flight), not freed after a device wait
    if (m_vfGrassBuffer != VK_NULL_HANDLE) retireBuffer(m_vfGrassBuffer, m_vfGrassMemory);
    m_vfGrass.clear();
    m_vfGrassTotal = 0;
    for (const auto& [o, v] : chunks) m_vfGrassTotal += v->size();
    if (m_vfGrassTotal == 0) return;
    const VkDeviceSize bytes = VkDeviceSize(m_vfGrassTotal) * sizeof(GrassInstanceData);
    vulkanDevice->createBuffer(bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                               m_vfGrassBuffer, m_vfGrassMemory);
    if (m_vfGrassBuffer == VK_NULL_HANDLE) return;
    void* mapped = nullptr;
    vkMapMemory(vulkanDevice->getDevice(), m_vfGrassMemory, 0, bytes, 0, &mapped);
    auto* dst = static_cast<GrassInstanceData*>(mapped);
    uint32_t at = 0;
    for (const auto& [o, vp] : chunks) {
        const auto& v = *vp;
        if (v.empty()) continue;
        std::memcpy(dst + at, v.data(), v.size() * sizeof(GrassInstanceData));
        m_vfGrass.push_back({o, at, uint32_t(v.size())});
        at += uint32_t(v.size());
    }
    vkUnmapMemory(vulkanDevice->getDevice(), m_vfGrassMemory);
}

void RenderCoordinator::renderGrass() {
    // Grass rides on the chunks that just survived static-geometry culling (visibleChunkIndices is
    // populated by renderStaticGeometry, which runs immediately before this). We additionally clip
    // to the grass radius so far terrain stays bare — the hard cost bound. No per-frame CPU beyond
    // assembling the small draw list; blades are GPU-expanded.
    if (!grassPipeline || !grassPipeline->params().enabled || !chunkManager) return;
    if (visibleChunkIndices.empty() && !(m_hideWorld && !m_vfGrass.empty())) return;   // F7.29

    const glm::vec3 cameraPos = camera->getPosition();
    // Cull whole chunks by center distance, padded by a chunk half-diagonal (~sqrt(3)*16) so a
    // chunk with grass near its edge inside the radius isn't dropped; the per-blade height fade in
    // the shader does the smooth cutoff at the true radius.
    // C1: screen-space corrected (no-op at the reference config). updateLodView() ran at
    // the top of drawFrame(), so the scale is fresh. The +27.8 chunk half-diagonal pad is a
    // GEOMETRIC safety margin for center-distance culling and must NOT scale — shrinking it
    // below the true half-diagonal would reintroduce edge-of-chunk grass popping.
    const float radius = effectiveVegetationRadius(grassPipeline->params().radius,
                                                   screenSpaceLodScale()) + 27.8f;
    const float radiusSq = radius * radius;

    (void)radiusSq;
    std::vector<GrassRenderPipeline::ChunkDraw> draws;
    draws.reserve(visibleChunkIndices.size());
    if (m_hideWorld) {   // F7.29: the switched world's grass (its own buffer, per-chunk offsets)
        // Merge miss 6a: distance AND the camera frustum, as main's chunk grass (which rode on the frustum-culled
        // static-geometry list) -- distance alone drew every grass chunk behind the camera.
        Utils::Frustum frustum;
        const glm::mat4 view = glm::lookAt(cameraPos, cameraPos + camera->getFront(), camera->getUp());
        frustum.extractFromMatrix(cachedProjectionMatrix * view, Utils::Frustum::ClipConvention::ReverseZeroToOne);
        for (const auto& g : m_vfGrass) {
            float centerDist = 0.0f;
            if (!voxFoundGrassChunkInView(glm::vec3(g.origin), cameraPos, radius, &frustum, &centerDist)) continue;
            constexpr float kChunkHalfDiagonal = 27.71f;
            draws.push_back({m_vfGrassBuffer, g.count, glm::vec3(g.origin),
                             VkDeviceSize(g.first) * sizeof(GrassInstanceData),
                             std::max(0.0f, centerDist - kChunkHalfDiagonal)});
        }
    }
    if (draws.empty()) return;

    grassPipeline->render(vulkanDevice->getCommandBuffer(currentFrame),
                          vulkanDevice->getDescriptorSet(currentFrame), draws);
}

void RenderCoordinator::renderFarTerrain() {
    // C1: keep the far-terrain horizon on the shared screen-space metric (no-op at the
    // reference config). Must be set before update()/computeRings() runs this frame.
    if (farTerrainManager) farTerrainManager->params().viewScale = screenSpaceLodScale();

    // The FAR shadow cascade replays these caches next frame. Empty them BEFORE any early
    // return: they hold raw tile/tree buffer handles, and a stale cache outlives the
    // 4-frame graveyard that frees those buffers. setTreeExclusions() retires every tile
    // at once (settlement worlds, at load), tileDraws() goes empty, the `tiles.empty()`
    // return below used to skip the refresh, and the shadow pass drew freed buffers ->
    // VK_ERROR_DEVICE_LOST ~seconds after launch in CityBench (2026-09-26).
    m_cachedFarTileDraws.clear();
    m_cachedTreeMeshDraws.clear();

    // Far-terrain LOD tiles. Drawn AFTER static geometry so near chunks fill depth
    // first and far-tile pixels behind them are z-rejected. Excluded from the shadow
    // pass by construction. Tiles are frustum-culled by their AABB here.
    lastFrameStats.farTilesDrawn    = 0;
    lastFrameStats.farTriangles     = 0;
    if (!farTerrainPipeline || !farTerrainManager) {
        lastFrameStats.farTilesResident = 0;
        return;
    }

    // 58 item 3: the streaming generation changed (a scene change: off, or another world's) - the far field built from the old
    // snapshot is unconfigured (its tiles retired) and, if a generator is on now, configured again below
    if (chunkManager && chunkManager->streamingGenerationEpoch() != m_farTerrainGenEpoch) {
        m_farTerrainGenEpoch = chunkManager->streamingGenerationEpoch();
        if (farTerrainManager->isConfigured()) farTerrainManager->unconfigure();
    }
    // Auto-configure from the world's streaming generator the first time far terrain
    // is enabled on a procedural world (game.json wiring lands with the config phase).
    if (farTerrainManager->params().enabled && !farTerrainManager->isConfigured() &&
        chunkManager && chunkManager->isStreamingGenerationEnabled() && chunkManager->getStreamingGenerator()) {
        farTerrainManager->setChunkCoverageFn(
            [this](const glm::ivec2& minXZ, const glm::ivec2& maxXZ) {
                // True iff EVERY 32x32 column in the rect actually RENDERS near-field
                // geometry: some chunk there has uploaded faces (numInstances > 0). The
                // contract must be "suppress only what the near field visibly draws" —
                // earlier tests keyed on DATA presence ("any chunk at any Y", then "any
                // non-uniform chunk") and both lied whenever meshing lagged streaming
                // (chunks resident but never meshed render NOTHING), which dropped far
                // tiles over invisible terrain and opened sky holes at the seam (user
                // repro 2026-07-18: 3,650 resident / 1,932 meshed at the pose). A column
                // with real surface always ends up with instances once meshed; until
                // then its far tile keeps covering, and z-buffering handles the overlap.
                const int cx0 = int(std::floor(minXZ.x / 32.0f));
                const int cx1 = int(std::floor((maxXZ.x - 1) / 32.0f));
                const int cz0 = int(std::floor(minXZ.y / 32.0f));
                const int cz1 = int(std::floor((maxXZ.y - 1) / 32.0f));
                // Since D4 the near field is the switched world's: a column renders when one of its region
                // chunks has drawn faces (voxFoundColumnDrawn).
                for (int cz = cz0; cz <= cz1; ++cz)
                    for (int cx = cx0; cx <= cx1; ++cx)
                        if (!voxFoundColumnDrawn(cx, cz)) return false;
                return true;
            });
        farTerrainManager->configure(*chunkManager->getStreamingGenerator());
    }

    // Covered-tile suppression is gated to the guaranteed-complete interior of the
    // near field (see FarTerrainManager::setNearFieldRadius). Cheap; set per frame so
    // a runtime loadRadius change tracks.
    if (chunkManager) farTerrainManager->setNearFieldRadius(chunkManager->loadDistance);

    // Tree fade-in bands track the ACTUAL streaming load radius (same 3D metric): trees
    // appear exactly where fresh chunk loading stops, whatever the world's loadRadius is.
    // A fixed band left a bare ring between the residency sphere and the trees (the
    // user-reported deadzone). Slight overlap is deliberate: an instanced tree coinciding
    // with its still-resident real counterpart is the SAME template at the same spot, so
    // the double is masked; a gap is what must never exist.
    if (chunkManager) {
        // Band starts AT the load edge and stretches ~90u past it (just inside the unload
        // radius): real trees visually own everything they exist for, and the LOD dithers
        // in across the load→unload hysteresis ring where real trees are still resident on
        // zoom-out (user: "the distance that lower detail things kick in should be farther
        // out"). Safe in BOTH directions only because of the residency gate — approaching,
        // chunks past the load edge don't exist yet and minFade holds the LOD solid.
        const float load = chunkManager->loadDistance;
        const float fadeEnd = std::min(load + 90.0f, chunkManager->unloadDistance - 6.0f);
        if (treeLodPipeline) {
            treeLodPipeline->params().fadeNear0 = load;
            treeLodPipeline->params().fadeNear1 = fadeEnd;
        }
        if (farTreePipeline) {
            farTreePipeline->params().fadeNear0 = load;
            farTreePipeline->params().fadeNear1 = fadeEnd;
        }
    }

    // Per-frame lifecycle: refresh wanted set on camera movement, drain worker
    // results (budgeted uploads), evict + frame-deferred-delete out-of-range tiles.
    farTerrainManager->update(camera->getPosition());
    if (treeLodMeshes) treeLodMeshes->tick();   // finalize off-thread species builds (bounded)

    lastFrameStats.farTilesResident = int(farTerrainManager->residentTiles());
    if (!farTerrainManager->params().enabled) return;
    const auto& tiles = farTerrainManager->tileDraws();
    if (tiles.empty()) return;

    const glm::vec3 cameraPos = camera->getPosition();
    glm::mat4 view = glm::lookAt(cameraPos, cameraPos + camera->getFront(), camera->getUp());
    Utils::Frustum frustum;
    frustum.extractFromMatrix(cachedProjectionMatrix * view, Utils::Frustum::ClipConvention::ReverseZeroToOne);

    std::vector<FarTerrainRenderPipeline::TileDraw> draws;
    std::vector<FarTreeRenderPipeline::TreeDraw> treeDraws;
    std::vector<TreeLodRenderPipeline::MeshDraw> meshDraws;
    draws.reserve(tiles.size());
    // Far-cascade caster list rebuilt per frame — at COARSEST chain level only. A shadow
    // caster at 0.9 u/texel needs blob-shape depth, not L1 detail; replaying the visible
    // draws as casters made every cadence frame's shadow pass spike ~+10 ms (measured).
    // (Both caches were emptied at the top of this function.)
    lastFrameStats.farTrees = 0;
    std::fill(std::begin(lastFrameStats.farTreeMeshAnnuli),
              std::end(lastFrameStats.farTreeMeshAnnuli), 0);
    std::fill(std::begin(lastFrameStats.farTreeCardAnnuli),
              std::end(lastFrameStats.farTreeCardAnnuli), 0);
    std::fill(std::begin(lastFrameStats.farTreeMeshDrawsByLevel),
              std::end(lastFrameStats.farTreeMeshDrawsByLevel), 0);
    lastFrameStats.farTreeCardDraws = 0;
    lastFrameStats.structureLodSkippedInvisible = 0;
    // Residency-gated handoff (user: "lower detail trees fade out before the detailed trees
    // render... for a bit of time there is nothing there"). The distance fade assumes chunks
    // at fade range are loaded, but streaming is ASYNC — flying in, the LOD tree dissolved on
    // schedule while its real chunk was still generating. So: a tile's trees may only fade
    // out once the chunks under it actually EXIST, ramped over ~0.3s to avoid a pop when
    // they land. minFade = 1 - readiness floors the shader's dither factor.
    const float fadeGateEnd = (treeLodPipeline ? treeLodPipeline->params().fadeNear1 : 260.0f);

    // G-178: the per-CARD residency mask (see FarTreeResidencyMask.h). Columns with a chunk
    // that has uploaded faces - the same test the far-tile coverage function uses - within
    // +-11 chunks of the camera. One pass over chunkMap per frame; the per-tile quadrant
    // readiness below stays as the fallback for cards outside the grid.
    {
        const glm::ivec2 camChunk(int(std::floor(cameraPos.x / 32.0f)), int(std::floor(cameraPos.z / 32.0f)));
        FarTreeResidencyMask mask;
        mask.originChunk = FarTreeResidencyMask::originFor(camChunk);
        mask.enabled = true;
        refreshVoxFoundDrawn();   // the switched world's drawn columns (today's Chunks' until D4)
        for (const uint64_t k : m_vfDrawnColumns) {
            const int cx = int(int64_t(k >> 32) - (1ll << 30)), cz = int(int64_t(k & 0xFFFFFFFFull) - (1ll << 30));
            mask.set(cx, cz);
        }
        lastFrameStats.farTreeMaskResidentColumns = mask.residentCount();
        if (farTreePipeline) farTreePipeline->setResidencyMask(mask);
        if (treeLodPipeline) treeLodPipeline->setResidencyMask(mask);
    }
    auto tileHandoffMinFade = [&](const FarTerrainManager::TileDraw& t, float dMin) -> float {
        if (dMin > fadeGateEnd) return 0.0f;   // outside the fade band: distance keeps it solid
        // TERRAIN-HIDDEN tiles are the deep interior: FarTerrainManager sets that flag only
        // after its chunk-coverage test proved EVERY 32x32 column under the tile has a chunk
        // with rendered geometry. That is strictly stronger evidence than the 4-quadrant
        // probe below, so the real world demonstrably owns this ground and the LOD copy MUST
        // be free to dissolve. Without this, one failed quadrant probe pinned minFade to 1.0
        // and held LOD trees fully SOLID on top of the real ones at point-blank range —
        // user repro at (0,43,-89): doubled canopies ~30 u from the camera, 36 vs 43 FPS.
        if (t.terrainHidden) return 0.0f;
        // Ready = every IN-BAND quadrant column of the tile has a resident chunk WITH
        // RENDERED GEOMETRY in the tile's vertical span. Bare existence is not enough (an
        // unmeshed chunk renders nothing). Quadrants BEYOND the fade band don't vote:
        // coarse rings overlap one tile inward, so a 256u ring-2 tile can cover the camera
        // while its far corners legitimately sit outside residency — letting those corners
        // veto readiness froze the whole tile's trees SOLID on top of fully-resident
        // forest (user repro: pale ghost trees over the jungle, 2026-08-02). The per-
        // vertex distance fade already keeps the tile's far portions solid.
        bool ready = true;
        int votes = 0;
        const float qx[2] = {t.aabbMin.x + 16.0f, t.aabbMax.x - 16.0f};
        const float qz[2] = {t.aabbMin.z + 16.0f, t.aabbMax.z - 16.0f};
        const float midY = (t.aabbMin.y + t.aabbMax.y) * 0.5f;
        for (int ix = 0; ix < 2 && ready; ++ix) {
            for (int iz = 0; iz < 2 && ready; ++iz) {
                if (glm::length(glm::vec3(qx[ix], midY, qz[iz]) - cameraPos) > fadeGateEnd)
                    continue;   // outside the band: distance fade owns it, no vote
                ++votes;
                bool any = false;
                for (float y = t.aabbMin.y - 32.0f; y <= t.aabbMax.y + 31.0f && !any; y += 32.0f) {
                    any = voxFoundChunkDrawn(glm::ivec3(int(std::floor(qx[ix] / 32.0f)), int(std::floor(y / 32.0f)),
                                                        int(std::floor(qz[iz] / 32.0f))));
                }
                ready = any;
            }
        }
        if (votes == 0) return 0.0f;   // nothing in-band: distance fade governs entirely
        const uint64_t key = (uint64_t(uint32_t(int(t.aabbMin.x))) << 32) |
                              uint64_t(uint32_t(int(t.aabbMin.z)));
        float& h = treeHandoffReadiness[key];
        h += ((ready ? 1.0f : 0.0f) - h) * 0.06f;   // ~0.3s ramp at 60 FPS
        h = std::clamp(h, 0.0f, 1.0f);
        return 1.0f - h;
    };

    // Spread a tile's instance count across every 50u annulus its XZ extent overlaps,
    // proportionally. Bucketing at the tile CENTER aliased against the 64u tile grid — whole
    // annuli read 0 with trees plainly on screen, which is indistinguishable from a real
    // deadzone (the exact false-negative this metric exists to rule out).
    auto spreadAnnuli = [](int* arr, uint32_t count, float dmin, float dmax) {
        dmax = std::max(dmax, dmin + 1.0f);
        const int lo = std::clamp(int(dmin / 50.0f), 0, RenderStats::kTreeAnnuli - 1);
        const int hi = std::clamp(int(dmax / 50.0f), 0, RenderStats::kTreeAnnuli - 1);
        const float span = dmax - dmin;
        for (int i = lo; i <= hi; ++i) {
            const float overlap = std::min(dmax, (i + 1) * 50.0f) - std::max(dmin, i * 50.0f);
            arr[i] += int(std::lround(count * std::max(0.0f, overlap) / span));
        }
    };

    // WRv2 M2: tiles inside the mesh band draw REAL instanced voxel trees per species run;
    // tiles beyond it (and species whose mesh set isn't available) stay on cards.
    const bool meshTier = treeLodPipeline && treeLodPipeline->params().enabled &&
                          treeLodMeshes && treeLodMeshes->ready();
    const float meshBandEnd = treeLodPipeline ? treeLodPipeline->params().bandEnd : 0.0f;
    size_t speciesN = 0;
    const TreeSpecies* speciesRows = treeSpeciesTable(speciesN);

    for (const auto& t : tiles) {
        // Trees rise above the terrain AABB — cull with the extended box so a forest whose
        // ground is just below the frustum edge doesn't pop its canopies off.
        Utils::AABB aabb(t.aabbMin, t.aabbMax + glm::vec3(0.0f, t.treeMaxHeight, 0.0f));
        if (!frustum.intersects(aabb)) continue;
        // terrainHidden: interior tile fully covered by real chunks — its terrain must not
        // draw (dug-hole protection) but its TREES stay available for the zoom-out handoff.
        if (!t.terrainHidden) {
            draws.push_back(t.draw);
            lastFrameStats.farTriangles += int(t.draw.indexCount / 3);
        }
        if (t.treeCount == 0 || t.treeBuffer == VK_NULL_HANDLE) continue;
        lastFrameStats.farTrees += int(t.treeCount);

        const glm::vec3 tileCenter = (t.aabbMin + t.aabbMax) * 0.5f;
        const float tileDist =
            glm::length(glm::vec2(tileCenter.x, tileCenter.z) -
                        glm::vec2(cameraPos.x, cameraPos.z));
        // Closest/farthest XZ distance of the tile footprint — the annulus span its trees occupy.
        const glm::vec2 camXZ(cameraPos.x, cameraPos.z);
        const glm::vec2 nearPt = glm::clamp(camXZ, glm::vec2(t.aabbMin.x, t.aabbMin.z),
                                                    glm::vec2(t.aabbMax.x, t.aabbMax.z));
        const float tileDMin = glm::length(nearPt - camXZ);
        const glm::vec2 farPt(  // farthest tile corner, per axis
            (std::abs(camXZ.x - t.aabbMin.x) > std::abs(camXZ.x - t.aabbMax.x)) ? t.aabbMin.x
                                                                                : t.aabbMax.x,
            (std::abs(camXZ.y - t.aabbMin.z) > std::abs(camXZ.y - t.aabbMax.z)) ? t.aabbMin.z
                                                                                : t.aabbMax.z);
        const float tileDMax = glm::length(farPt - camXZ);
        const float minFade = tileHandoffMinFade(t, tileDMin);
        if (meshTier && tileDist < meshBandEnd && !t.treeRanges.empty()) {
            // Chain level by PER-INSTANCE distance (2026-08-05, was tile-centre): the tile's
            // distance span [tileDMin, tileDMax] picks the bracketing chain levels, one draw
            // per level in range, and the shader partitions instances between adjacent-level
            // draws with complementary dithers (levelBand). A ladder boundary is now crossed
            // one TREE at a time (crossfade), never one 128-512u TILE at a time (pop).
            // The FULL ladder, stretched long and stepped gently (user: "the drop off...
            // would continue out for a lot longer and be more gradual").
            auto levelForDist = [](float d) {
                for (int i = 0; i < 4; ++i)
                    if (d < s_treeMeshLevelDist[i]) return i + 1;
                return 5;
            };
            // A/B: with per-instance levels OFF, both brackets collapse to the tile-centre
            // level — one draw per (tile, species), tile-pop boundaries, no straddle cost.
            // DISTANCE-GATED (2026-08-06): the split pays ~2 ms of double vertex work at
            // dense poses (measured, straddle A/B), and past ~700 u a tree subtends so few
            // pixels that a level pop is invisible under haze — so the crossfade runs only
            // where it can be seen. Look-safe: the near boundaries (360/560) keep
            // per-instance dissolves; 820/1150 revert to per-tile.
            const float kSplitGateDist = 700.0f;
            const bool split = s_treePerInstanceLevels && tileDist < kSplitGateDist;
            const int liNear = split ? levelForDist(tileDMin) : levelForDist(tileDist);
            const int liFar  = split ? levelForDist(tileDMax) : liNear;
            for (int li = liNear; li <= liFar; ++li) {
                const glm::vec2 band(li <= 1 ? 0.0f : s_treeMeshLevelDist[li - 2],
                                     li >= 5 ? 3.0e8f : s_treeMeshLevelDist[li - 1]);
                for (const auto& range : t.treeRanges) {
                    const auto* gl = treeLodMeshes->level(int(range.speciesId), int(range.bucket), li);
                    // 2d.2: a forge-v2 bucket mesh is normalized -- baseHeight -1 tells the shaders to scale it by each
                    // instance's own height / canopyR; template meshes keep the card height (unused, drawn unscaled)
                    const float meshBase = range.bucket ? -1.0f : speciesRows[range.speciesId % speciesN].height;
                    if (gl) {
                        meshDraws.push_back({gl->vertexBuffer, gl->indexBuffer, gl->indexCount,
                                             t.treeBuffer, range.first, range.count,
                                             t.draw.origin, meshBase,
                                             minFade, band});
                        ++lastFrameStats.farTreeMeshDrawsByLevel[li];
                        // Far-cascade caster: same instances at the COARSEST level, once per
                        // range (guarded so split tiles don't duplicate their casters).
                        if (li == liNear) {
                            if (const auto* gl5 =
                                    treeLodMeshes->level(int(range.speciesId), int(range.bucket), 5)) {
                                m_cachedTreeMeshDraws.push_back(
                                    {gl5->vertexBuffer, gl5->indexBuffer, gl5->indexCount,
                                     t.treeBuffer, range.first, range.count, t.draw.origin,
                                     meshBase, 0.0f});
                            }
                        }
                    } else if (li == liNear) {
                        // No mesh set for this species (missing template) — cards cover.
                        // Once per tile (cards have no level partition).
                        treeDraws.push_back({t.treeBuffer, range.count, t.draw.origin,
                                             range.first, minFade});
                        spreadAnnuli(lastFrameStats.farTreeCardAnnuli, range.count,
                                     tileDMin, tileDMax);
                        ++lastFrameStats.farTreeCardDraws;
                    }
                }
            }
            // Annuli count instances once per tile (draw splitting must not double-count
            // the deadzone metric).
            for (const auto& range : t.treeRanges)
                if (treeLodMeshes->level(int(range.speciesId), int(range.bucket), liNear))
                    spreadAnnuli(lastFrameStats.farTreeMeshAnnuli, range.count,
                                 tileDMin, tileDMax);
        } else {
            treeDraws.push_back({t.treeBuffer, t.treeCount, t.draw.origin, 0, minFade});
            spreadAnnuli(lastFrameStats.farTreeCardAnnuli, t.treeCount, tileDMin, tileDMax);
            ++lastFrameStats.farTreeCardDraws;
        }
    }
    // NO early-out on empty terrain draws: hidden interior tiles may still have tree draws
    // (returning here silently dropped every LOD tree whenever only hidden tiles were in
    // frame — precisely the handoff moment).
    lastFrameStats.farTilesDrawn = int(draws.size());

    if (!draws.empty()) {
        farTerrainPipeline->setCameraWorld(glm::dvec3(cameraPos));  // camera-relative rendering
        farTerrainPipeline->render(vulkanDevice->getCommandBuffer(currentFrame),
                                   vulkanDevice->getDescriptorSet(currentFrame), draws);
    }

    // Structure LOD (WRv2 §8): distant settlements join the same instanced-mesh draw list.
    tickStructureLod(meshDraws, cameraPos);

    // Cache this frame's far-tile draws for the FAR shadow cascade's caster pass (which
    // records BEFORE this function runs — one frame of staleness is sub-texel out there).
    // Tree casters were collected during the tile loop above at the coarsest chain level;
    // structure proxies appended their own coarse casters in tickStructureLod.
    m_cachedFarTileDraws = draws;

    // Instanced tree LOD meshes first (mid band), then the card tail — both depth-write, so
    // the z-buffer composites them against terrain and each other.
    if (treeLodPipeline && !meshDraws.empty()) {
        treeLodPipeline->setCameraWorld(glm::dvec3(cameraPos));
        treeLodPipeline->render(vulkanDevice->getCommandBuffer(currentFrame),
                                vulkanDevice->getDescriptorSet(currentFrame), meshDraws);
    }
    if (farTreePipeline && !treeDraws.empty()) {
        farTreePipeline->setCameraWorld(glm::dvec3(cameraPos));
        farTreePipeline->render(vulkanDevice->getCommandBuffer(currentFrame),
                                vulkanDevice->getDescriptorSet(currentFrame), treeDraws);
    }
}

void RenderCoordinator::renderFoliage() {
    // Leaf cards ride on the chunks that survived static-geometry culling (visibleChunkIndices).
    // The params().radius bound (default 512u — generous, past today's inclusion distance) is now
    // ENFORCED (Phase 3): it was declared but never applied, which would make leaf-card cost scale
    // with render distance. Within the radius trees keep their leaves; beyond it the mid/far-field
    // LOD representation owns trees (Phase 5).
    if (!foliagePipeline || !foliagePipeline->params().enabled || !chunkManager) return;
    if (visibleChunkIndices.empty()) return;

    const glm::vec3 cameraPos = camera->getPosition();
    // C1: screen-space corrected (no-op at the reference config); pad is geometric, unscaled.
    const float radius = effectiveVegetationRadius(foliagePipeline->params().radius,
                                                   screenSpaceLodScale()) + 27.8f;
    const float radiusSq = radius * radius;

    std::vector<FoliageRenderPipeline::ChunkDraw> draws;
    draws.reserve(visibleChunkIndices.size());
    if (draws.empty()) return;

    foliagePipeline->render(vulkanDevice->getCommandBuffer(currentFrame),
                            vulkanDevice->getDescriptorSet(currentFrame), draws);
}

void RenderCoordinator::setFoliageEnabled(bool on) {
    if (foliagePipeline) foliagePipeline->params().enabled = on;
}

void RenderCoordinator::setFoliageParams(float cardSize, float windStrength, int cardsPerVoxel, float radius) {
    if (!foliagePipeline) return;
    auto& p = foliagePipeline->params();
    if (cardSize     >= 0.0f) p.cardSize      = cardSize;
    if (windStrength >= 0.0f) p.windStrength  = windStrength;
    if (cardsPerVoxel > 0)    p.cardsPerVoxel = static_cast<uint32_t>(cardsPerVoxel);
    if (radius       >= 0.0f) p.radius        = radius;
}

bool RenderCoordinator::isFoliageEnabled() const {
    return foliagePipeline && foliagePipeline->params().enabled;
}

void RenderCoordinator::setGrassEnabled(bool on) {
    if (grassPipeline) grassPipeline->params().enabled = on;
}

void RenderCoordinator::setGrassParams(float radius, float bladeHeight, float windStrength, int bladesPerVoxel,
                                       int bladeStyle, float pushStrength, float bladeWidthScale) {
    if (!grassPipeline) return;
    auto& p = grassPipeline->params();
    if (radius       >= 0.0f) p.radius        = radius;
    if (bladeHeight  >= 0.0f) p.bladeHeight   = bladeHeight;
    if (bladeWidthScale > 0.0f) p.bladeWidthScale = bladeWidthScale;
    if (windStrength >= 0.0f) p.windStrength  = windStrength;
    // ⚑CLAMPED TO THE LATTICE. Blades occupy one cell each of a 16x16 grid (grass_sites.glsl);
    // grass.vert indexes it with `blade & 255`, so a 257th blade would WRAP and land exactly on
    // top of blade 0 — silent, exact overlap, and the non-overlap guarantee gone with no error
    // anywhere. Clamp rather than reject: this is a debug knob, and a silently-capped 256 is far
    // easier to notice in a screenshot than a rejected request buried in a log.
    if (bladesPerVoxel > 0) {
        p.bladesPerVoxel = std::min(static_cast<uint32_t>(bladesPerVoxel),
                                    Graphics::kGrassSiteCount);
    }
    if (bladeStyle == 0 || bladeStyle == 1) p.bladeStyle = static_cast<uint32_t>(bladeStyle);
    if (pushStrength >= 0.0f) p.pushStrength  = pushStrength;
}

void RenderCoordinator::setGrassMeadowParams(float meadowScale, float meadowDetailScale,
                                             float meadowDetailWeight, float heightMin,
                                             float heightMax, float edgeTaperFloor,
                                             float edgeTaperCurve) {
    if (!grassPipeline) return;
    auto& p = grassPipeline->params();
    // Negative = leave unchanged (same convention as setGrassParams). Periods are WORLD UNITS and
    // must stay above 1 or the noise degenerates to a constant; the shader guards this too, but
    // clamping here means the value read back over the API is the value actually in use.
    if (meadowScale       > 0.0f) p.meadowScale        = std::max(meadowScale, 1.0f);
    if (meadowDetailScale > 0.0f) p.meadowDetailScale  = std::max(meadowDetailScale, 1.0f);
    if (meadowDetailWeight >= 0.0f) p.meadowDetailWeight = std::min(meadowDetailWeight, 1.0f);
    if (heightMin >= 0.0f) p.heightMin = heightMin;
    if (heightMax >= 0.0f) p.heightMax = heightMax;
    // A caller that inverts the range would otherwise get lush zones SHORTER than cropped ones,
    // which reads as a bug rather than as a setting. Order them instead of rejecting.
    if (p.heightMax < p.heightMin) std::swap(p.heightMin, p.heightMax);
    if (edgeTaperFloor >= 0.0f) p.edgeTaperFloor = std::min(edgeTaperFloor, 1.0f);
    if (edgeTaperCurve  > 0.0f) p.edgeTaperCurve = edgeTaperCurve;
}

RenderCoordinator::GrassParamSnapshot RenderCoordinator::grassParams() const {
    GrassParamSnapshot s{};
    if (!grassPipeline) return s;   // all-zero: "no grass pipeline", distinguishable from real values
    const auto& p = grassPipeline->params();
    s.enabled            = p.enabled;
    s.bladesPerVoxel     = p.bladesPerVoxel;
    s.bladeHeight        = p.bladeHeight;
    s.bladeWidthScale    = p.bladeWidthScale;
    s.radius             = p.radius;
    s.meadowScale        = p.meadowScale;
    s.meadowDetailScale  = p.meadowDetailScale;
    s.meadowDetailWeight = p.meadowDetailWeight;
    s.heightMin          = p.heightMin;
    s.heightMax          = p.heightMax;
    s.edgeTaperFloor     = p.edgeTaperFloor;
    s.edgeTaperCurve     = p.edgeTaperCurve;
    return s;
}

bool RenderCoordinator::isGrassEnabled() const {
    return grassPipeline && grassPipeline->params().enabled;
}

void RenderCoordinator::renderTransparentGeometryOIT(uint32_t frameIndex) {
    // D4 follow-up: the switched world's glass. Its face words carry the transparent bit (VoxFoundWorld
    // voxFoundTransparentBit), so voxel.frag discarded those fragments in the opaque passes; here the visible ranges
    // are drawn again through transparent_voxel.frag, which keeps exactly those (flags & 2). Level 0 only (the OIT
    // shader has no LOD discard). Skipped when no material in the table is transparent (the common case) -- the
    // pass's targets are still cleared and composited by drawFrame.
    lastFrameStats.voxFoundOitFaces = 0;
    lastFrameStats.voxFoundOitBodyFaces = 0;
    // See-through faces of kinematic objects (held items, doors, props: an energy blade's shell, a glass pane in a
    // door). The opaque kinematic pass discarded them (voxel.frag, flags & 2); same frustum set as that pass.
    if (kinematicPipeline && m_kinematicObjects && kinematicPipeline->transparentObjectCount() > 0) {
        kinematicPipeline->setVisibleSet(&m_kinVisibleMain);
        kinematicPipeline->renderOit(vulkanDevice->getCommandBuffer(frameIndex), renderPipeline->getOITRenderPass(),
                                     m_kinematicObjects->getObjects(), vulkanDevice->getDescriptorSet(frameIndex));
    }
    // S9b: glass SHARDS (loose bodies) -- voxfound_body.vert keeps the transparent bit, so the opaque body pass
    // discarded their glass fragments; here the bodies draw again through the OIT frag, which keeps exactly those
    if (m_bodyFrameReady && m_voxFoundBodies && !m_voxFoundBodies->faces.empty() && m_voxFoundPreview &&
        m_voxFoundTexBuffer != VK_NULL_HANDLE && camera) {
        bool anyClear = false;
        for (const uint32_t w : m_voxFoundPreview->faceTex)
            if (w & (2u << 16)) { anyClear = true; break; }
        if (anyClear && renderPipeline->ensureVoxFoundBodyOitPipeline()) {
            VkCommandBuffer bc = vulkanDevice->getCommandBuffer(frameIndex);
            vkCmdBindPipeline(bc, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundBodyOitPipeline());
            vulkanDevice->bindVertexBuffers(frameIndex);
            vulkanDevice->bindIndexBuffer(frameIndex);
            vulkanDevice->bindDescriptorSets(frameIndex, renderPipeline->getGraphicsLayout());
            renderPipeline->bindVoxFoundFaceTex(bc, m_voxFoundTexBuffer, m_bodyPoseBuffer, false,
                                                VkDeviceSize(frameIndex) * m_bodyPoseSlot * sizeof(Core::VoxFound::BodyPose));
            const VkDeviceSize boff = VkDeviceSize(frameIndex) * m_bodyFaceCapacity * sizeof(Core::VoxFound::BodyFace);
            vkCmdBindVertexBuffers(bc, 1, 1, &m_bodyFaceBuffer, &boff);
            vulkanDevice->pushConstants(frameIndex, renderPipeline->getGraphicsLayout(), glm::vec3(0.0f),
                                        m_voxFoundBodies->mutate ? 1u : 0u, glm::vec3(0.0f), 0.0f);
            const uint32_t nb = uint32_t(m_voxFoundBodies->faces.size());
            vkCmdDrawIndexed(bc, 36u, nb, 0, 0, 0);
            lastFrameStats.voxFoundOitBodyFaces = nb;
        }
    }
    if (!m_voxFoundPreview || !m_voxFoundPreview->shown || !camera || m_voxFoundTexBuffer == VK_NULL_HANDLE) return;
    if (!m_voxFoundMapped && !m_voxFoundFacesDevice) return;
    bool anyTransparent = false;
    for (const uint32_t w : m_voxFoundPreview->faceTex)
        if (w & (2u << 16)) { anyTransparent = true; break; }
    if (!anyTransparent || !renderPipeline->ensureVoxFoundOitPipeline()) return;
    VkCommandBuffer cmd = vulkanDevice->getCommandBuffer(frameIndex);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundOitPipeline());
    vulkanDevice->bindVertexBuffers(frameIndex);
    vulkanDevice->bindIndexBuffer(frameIndex);
    vulkanDevice->bindDescriptorSets(frameIndex, renderPipeline->getGraphicsLayout());
    renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer);
    m_voxFoundOitRangesPortalCulled = 0;
    m_voxFoundOitClustersPortalCulled = 0;
    m_voxFoundOitClustersDrawn = 0;
    const auto& pvo = *m_voxFoundPreview;
    // Interior visibility, per cluster: the keep mask already folds in the chunk frustum/occlusion test and the
    // rooms; draw only kept level-0 clusters that hold see-through faces.
    if (m_voxFoundPortalChunksValid && m_voxFoundPortalKeep.size() == m_voxFoundCullOrder.size() &&
        !m_voxFoundCullOrder.empty()) {
        if (m_voxFoundClusterClearRevision != pvo.revision || m_voxFoundClusterClear.size() != m_voxFoundCullOrder.size()) {
            m_voxFoundClusterClear.assign(m_voxFoundCullOrder.size(), 1u);
            if (!pvo.faces.empty()) {
                for (size_t i = 0; i < m_voxFoundCullOrder.size(); ++i) {
                    const auto& c = m_voxFoundCullOrder[i];
                    bool clear = false;
                    for (uint32_t f = c.firstFace; f < c.firstFace + c.count && f < pvo.faces.size() && !clear; ++f) {
                        const auto q = Core::VoxFound::unpackFace(pvo.faces[f]);
                        const uint32_t base = uint32_t(q.material) * 6u;
                        for (uint32_t k = 0; k < 6u && !clear; ++k)
                            if (base + k < pvo.faceTex.size() && (pvo.faceTex[base + k] & (2u << 16))) clear = true;
                    }
                    m_voxFoundClusterClear[i] = clear ? 1u : 0u;
                }
            }
            m_voxFoundClusterClearRevision = pvo.revision;
        }
        for (size_t i = 0; i < m_voxFoundCullOrder.size(); ++i) {
            const auto& c = m_voxFoundCullOrder[i];
            if (c.level != 0 || c.count == 0 || !m_voxFoundClusterClear[i] || c.chunk >= pvo.chunks.size()) continue;
            if (!m_voxFoundPortalKeep[i]) { ++m_voxFoundOitClustersPortalCulled; continue; }
            const glm::dvec3 origin = pvo.chunks[c.chunk].originMetres;
            vulkanDevice->pushConstants(frameIndex, renderPipeline->getGraphicsLayout(), camera->relativeTo(origin), 0u,
                                        glm::vec3(origin));
            const VkDeviceSize off = VkDeviceSize(c.firstFace) * sizeof(Core::VoxFound::PackedFace);
            vkCmdBindVertexBuffers(cmd, 1, 1, &m_voxFoundBuffer, &off);
            vulkanDevice->drawIndexed(frameIndex, vulkanDevice->chunkIndexCount(), c.count, 0);
            lastFrameStats.voxFoundOitFaces += c.count;
            ++m_voxFoundOitClustersDrawn;
        }
        return;
    }
    for (const auto& r : voxFoundVisibleRanges()) {
        if (r.faceCount == 0) continue;
        // interior visibility: a chunk none of whose clusters a visible room keeps draws no glass either
        if (m_voxFoundPortalChunksValid && !m_voxFoundPortalChunks.count(portalChunkKey(r.chunk))) {
            ++m_voxFoundOitRangesPortalCulled;
            continue;
        }
        vulkanDevice->pushConstants(frameIndex, renderPipeline->getGraphicsLayout(), camera->relativeTo(r.originMetres), 0u,
                                    glm::vec3(r.originMetres));
        const VkDeviceSize off = VkDeviceSize(r.firstFace) * sizeof(Core::VoxFound::PackedFace);
        vkCmdBindVertexBuffers(cmd, 1, 1, &m_voxFoundBuffer, &off);
        vulkanDevice->drawIndexed(frameIndex, vulkanDevice->chunkIndexCount(), r.faceCount, 0);
        lastFrameStats.voxFoundOitFaces += r.faceCount;
    }
}

bool RenderCoordinator::scanForMirrorVoxels() {
    // Today's Chunks flagged their first mirror voxel (normal fixed at +Z) until D4. Since S3 the plane is the
    // switched world's (VoxFoundWorld: exposed Mirror faces, the dominant direction, their mean centre).
    if (!m_vfMirror || !m_voxFoundPreview || !m_voxFoundPreview->shown || m_voxFoundTexBuffer == VK_NULL_HANDLE)
        return false;
    if (!renderPipeline->ensureVoxFoundMirrorPipelines()) return false;
    mirrorPlanePoint = m_vfMirrorPoint;
    mirrorPlaneNormal = m_vfMirrorNormal;
    return true;
}

void RenderCoordinator::renderReflectionPass(uint32_t frameIndex) {
    lastFrameStats.mirrorPassRan       = true;
    lastFrameStats.reflectionDrawCalls = 0;
    lastFrameStats.mirrorPlaneX = mirrorPlanePoint.x;
    lastFrameStats.mirrorPlaneY = mirrorPlanePoint.y;
    lastFrameStats.mirrorPlaneZ = mirrorPlanePoint.z;
    lastFrameStats.mirrorNormalX = mirrorPlaneNormal.x;
    lastFrameStats.mirrorNormalY = mirrorPlaneNormal.y;
    lastFrameStats.mirrorNormalZ = mirrorPlaneNormal.z;

    glm::vec3 N = glm::normalize(mirrorPlaneNormal);
    float d = -glm::dot(N, mirrorPlanePoint);

    // Reflection matrix (mirrors any point about plane N*p + d = 0)
    glm::mat4 reflMat(1.0f);
    reflMat[0][0] = 1.0f - 2.0f*N.x*N.x;  reflMat[1][0] = -2.0f*N.x*N.y;        reflMat[2][0] = -2.0f*N.x*N.z;        reflMat[3][0] = 2.0f*N.x*(-d);
    reflMat[0][1] = -2.0f*N.x*N.y;         reflMat[1][1] = 1.0f - 2.0f*N.y*N.y;  reflMat[2][1] = -2.0f*N.y*N.z;        reflMat[3][1] = 2.0f*N.y*(-d);
    reflMat[0][2] = -2.0f*N.x*N.z;         reflMat[1][2] = -2.0f*N.y*N.z;        reflMat[2][2] = 1.0f - 2.0f*N.z*N.z;  reflMat[3][2] = 2.0f*N.z*(-d);

    glm::vec3 camPos   = camera->getPosition();
    glm::vec3 camFront = camera->getFront();
    glm::vec3 camUp    = camera->getUp();

    glm::vec3 reflCamPos   = glm::vec3(reflMat * glm::vec4(camPos, 1.0f));
    glm::vec3 reflCamFront = glm::vec3(reflMat * glm::vec4(camFront, 0.0f));
    glm::vec3 reflCamUp    = glm::vec3(reflMat * glm::vec4(camUp, 0.0f));

    lastFrameStats.reflCamX = reflCamPos.x;
    lastFrameStats.reflCamY = reflCamPos.y;
    lastFrameStats.reflCamZ = reflCamPos.z;
    LOG_DEBUG("RenderCoordinator", "Reflection pass: camPos=({},{},{}) reflCamPos=({},{},{}) reflFront=({},{},{}) visibleChunks={}",
        camPos.x, camPos.y, camPos.z,
        reflCamPos.x, reflCamPos.y, reflCamPos.z,
        reflCamFront.x, reflCamFront.y, reflCamFront.z,
        visibleChunkIndices.size());

    // Build the reflected view by composing the reflection into the main view matrix.
    // NOT glm::lookAt(reflected eye/front/up): lookAt re-derives the right axis via
    // cross(front,up), which picks up the reflection's det=-1 sign and (a) horizontally
    // mirrors the image and (b) yields a det=+1 view that does NOT flip triangle winding.
    // mainView * reflMat is the exact reflected view: correct handedness, det=-1 so winding
    // flips as the reflectionScenePipeline's BACK_BIT culling expects.
    // CAMERA-RELATIVE (docs/CameraRelativeRendering.md; S3 found this): every GPU position is (world - camera) and the
    // main view is rotation-only (cachedViewMatrix), so the reflection is taken about the plane in THAT space --
    // N.(p_rel) + d_rel = 0 with d_rel = -N.(P0 - C). The old getViewMatrix() * reflMat mixed the absolute view with
    // relative positions: the reflection target saw nothing and every mirror sampled black.
    const float dRel = -glm::dot(N, mirrorPlanePoint - camPos);
    glm::mat4 reflMatRel(1.0f);
    reflMatRel[0][0] = 1.0f - 2.0f*N.x*N.x;  reflMatRel[1][0] = -2.0f*N.x*N.y;        reflMatRel[2][0] = -2.0f*N.x*N.z;        reflMatRel[3][0] = 2.0f*N.x*(-dRel);
    reflMatRel[0][1] = -2.0f*N.x*N.y;         reflMatRel[1][1] = 1.0f - 2.0f*N.y*N.y;  reflMatRel[2][1] = -2.0f*N.y*N.z;        reflMatRel[3][1] = 2.0f*N.y*(-dRel);
    reflMatRel[0][2] = -2.0f*N.x*N.z;         reflMatRel[1][2] = -2.0f*N.y*N.z;        reflMatRel[2][2] = 1.0f - 2.0f*N.z*N.z;  reflMatRel[3][2] = 2.0f*N.z*(-dRel);
    glm::mat4 reflectedView = cachedViewMatrix * reflMatRel;
    {   // S3: clip at the mirror -- keep only the viewer's side (the wall a mirror hangs on lies behind it, between
        // the reflected eye and the scene; the old pass drew it and every wall mirror showed the wall's back)
        glm::vec3 Nc = N;
        if (glm::dot(Nc, camPos - mirrorPlanePoint) < 0.0f) Nc = -Nc;
        vulkanDevice->setReflectionClipPlane(glm::vec4(Nc, -glm::dot(Nc, mirrorPlanePoint - camPos)));
    }
    cachedReflectedViewProj = cachedProjectionMatrix * reflectedView;

    // Store reflected VP in the main UBO so mirror_voxel.frag can use it for projective texturing
    vulkanDevice->setReflectedViewProj(frameIndex, cachedReflectedViewProj);

    // Build the projection for the reflection render pass.
    //
    // We do NOT set the near plane at the mirror surface. A perspective near plane is
    // perpendicular to the view direction, so when the camera looks at the mirror at an
    // angle it tilts relative to the mirror plane and clips a wedge of the floor nearest
    // the mirror base — that produced the dark band along the bottom edge of the mirror.
    //
    // Instead use a small near plane close to the reflected camera. This never clips valid
    // reflected geometry. The cost is that geometry directly BEHIND the mirror is also
    // rendered into the reflection; for a mirror mounted on a solid wall there is nothing
    // meaningful back there, and a continuous floor simply fills the bottom edge correctly.
    // (For a mirror with a real room behind it, the exact fix is oblique near-plane clipping
    // or a gl_ClipDistance world-plane clip at the mirror — a future enhancement.)
    const float reflNear = 0.3f;
    float reflAspect = (float)windowManager->getWidth() / (float)windowManager->getHeight();
    // REVERSE-Z: build the reflection projection with the SAME convention as the main scene, or
    // the mirror pass writes depth the scene's GREATER test rejects wholesale.
    // The old code recovered a far plane from cachedProjectionMatrix via far = B/(A+1). That is
    // undefined here by construction: the infinite matrix has A = m[2][2] = 0 and B = m[3][2] =
    // near, so it would return `near` as the far plane and collapse the reflection frustum to
    // nothing. There is no far plane to preserve any more — that is the point.
    glm::mat4 clippedProj =
        DepthConvention::infiniteReverseZPerspective(glm::radians(45.0f), reflAspect, reflNear);
    // (S3) NO extra Y-flip: infiniteReverseZPerspective already applies Vulkan's (DepthConvention.h). The old
    // "clippedProj[1][1] *= -1" flipped it back -- the reflection rendered upside down against the mirror's lookup.

    // Update the reflection-specific UBO with the reflected view matrix
    auto sunDir   = glm::vec3(0.0f, -1.0f, 0.0f); // Will be overridden by actual sun direction from last frame
    // Reuse current frame's UBO values (they're already set by the main updateUniformBuffer call above)
    // For simplicity: just use the same sun/ambient values. A full impl would capture these from the lighting pass.
    vulkanDevice->updateReflectionUniformBuffer(frameIndex, reflectedView, clippedProj,
        glm::mat4(1.0f), // lightSpaceMatrix (shadows in reflection not critical)
        glm::vec3(0.0f, -1.0f, 0.5f), glm::vec3(1.0f, 0.95f, 0.8f),
        0, 1.0f, 2.0f, reflCamPos - camPos);   // the reflected eye in camera-relative space

    // Render the scene from the reflected camera into the reflection framebuffer
    postProcessor->beginReflectionRenderPass(vulkanDevice->getCommandBuffer(frameIndex));
    // S7: the sky first, seen along the REFLECTED view (the reflection used to clear to black where no geometry was)
    drawSky(vulkanDevice->getCommandBuffer(frameIndex), &reflectedView);

    // Bind reflection scene pipeline (BACK_BIT culling — winding is flipped by camera reflection)
    vkCmdBindPipeline(vulkanDevice->getCommandBuffer(frameIndex),
        VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getReflectionScenePipeline());

    // Bind index buffer and reflection descriptor sets (reflected view matrix)
    vulkanDevice->bindIndexBuffer(frameIndex);
    vulkanDevice->bindReflectionDescriptorSets(frameIndex, renderPipeline->getGraphicsLayout());

    // Bind the shared cube geometry to vertex binding 0. The reflection pass runs at the
    // START of the frame, so binding 0 still holds whatever buffer the PREVIOUS frame left
    // there (mirror/entity/kinematic geometry). Without this rebind the reflected chunks pull
    // cube vertices from the wrong buffer → torn/garbage geometry in the reflection texture.
    // The per-chunk loop below rebinds binding 1 to each chunk's instance buffer.
    vulkanDevice->bindVertexBuffers(frameIndex);

    // Draw the switched world from the reflected camera (S3; mirror faces discarded by voxel.frag): EVERY preview
    // range -- the main view's frustum would drop what lies behind the camera, which is what a mirror shows.
    if (m_voxFoundPreview && m_voxFoundPreview->shown && renderPipeline->getVoxFoundReflectionPipeline() != VK_NULL_HANDLE &&
        m_voxFoundTexBuffer != VK_NULL_HANDLE && (m_voxFoundMapped || m_voxFoundFacesDevice)) {
        VkCommandBuffer rcmd = vulkanDevice->getCommandBuffer(frameIndex);
        vkCmdBindPipeline(rcmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundReflectionPipeline());
        renderPipeline->bindVoxFoundFaceTex(rcmd, m_voxFoundTexBuffer);
        for (const auto& r : m_voxFoundPreview->ranges()) {
            if (r.faceCount == 0) continue;
            vulkanDevice->pushConstants(frameIndex, renderPipeline->getGraphicsLayout(), camera->relativeTo(r.originMetres),
                                        0u, glm::vec3(r.originMetres));
            const VkDeviceSize off = VkDeviceSize(r.firstFace) * sizeof(Core::VoxFound::PackedFace);
            vkCmdBindVertexBuffers(rcmd, 1, 1, &m_voxFoundBuffer, &off);
            vulkanDevice->drawIndexed(frameIndex, vulkanDevice->chunkIndexCount(), r.faceCount, 0);
            lastFrameStats.reflectionDrawCalls++;
        }
    }

    // S11: the switched world's leaf cards (sprigs) and grass blades from the reflected camera -- their pipelines read
    // the camera from set 0, so the reflection descriptor set is all they need (both draw double-sided)
    if (m_voxFoundPreview && m_voxFoundPreview->shown && foliagePipeline && m_voxFoundSprigBuffer != VK_NULL_HANDLE) {
        for (const auto& r : m_voxFoundPreview->ranges()) {
            if (r.sprigCount == 0) continue;
            foliagePipeline->renderVoxFound(vulkanDevice->getCommandBuffer(frameIndex),
                                            vulkanDevice->getReflectionDescriptorSet(frameIndex), m_voxFoundSprigBuffer,
                                            r.sprigCount, r.originMetres,
                                            VkDeviceSize(r.firstSprig) * sizeof(Core::VoxFound::PreviewSprig), 0.0f, 0);
            lastFrameStats.reflectionDrawCalls++;
        }
    }
    if (grassPipeline && m_hideWorld && m_vfGrassBuffer != VK_NULL_HANDLE && !m_vfGrass.empty()) {
        std::vector<GrassRenderPipeline::ChunkDraw> gdraws;
        const glm::vec3 cp = camera->getPosition();
        const float radius = effectiveVegetationRadius(grassPipeline->params().radius, screenSpaceLodScale()) + 27.8f;
        for (const auto& g : m_vfGrass) {
            const glm::vec3 center = glm::vec3(g.origin) + glm::vec3(16.0f);
            const float dist = glm::length(center - cp);
            if (dist > radius) continue;
            gdraws.push_back({m_vfGrassBuffer, g.count, glm::vec3(g.origin), VkDeviceSize(g.first) * sizeof(GrassInstanceData),
                              std::max(0.0f, dist - 27.71f)});
        }
        if (!gdraws.empty()) {
            grassPipeline->render(vulkanDevice->getCommandBuffer(frameIndex),
                                  vulkanDevice->getReflectionDescriptorSet(frameIndex), gdraws);
            lastFrameStats.reflectionDrawCalls++;
        }
    }

    // Draw instanced characters (player + animated NPCs) into the reflection target so they
    // appear in mirrors. Uses the reflected view-projection (clippedProj * reflectedView) and
    // the FRONT_BIT reflection pipeline (the reflected view's det=-1 flips winding). The
    // shared character buffer is uploaded once per frame by buildCharacterFrameData().
    glm::mat4 reflViewProj = clippedProj * reflectedView;
    renderInstancedCharacters(vulkanDevice->getCommandBuffer(frameIndex), reflViewProj,
                              renderPipeline->getReflectionInstancedCharacterPipeline(),
                              CharacterPassVisibility::All);

    // Draw kinematic objects (doors, furniture, fragments) into the reflection. They read
    // view/proj from the descriptor set, so we pass the reflected-camera descriptor set; the
    // renderReflection() variant uses the BACK_BIT pipeline for the flipped reflected winding.
    // (Object add/remove rebuilds the shared buffer in the main pass — moving objects, the
    // common case, need no rebuild, so they reflect correctly; add/remove may lag one frame.)
    if (kinematicPipeline && m_kinematicObjects && !m_kinematicObjects->getObjects().empty()) {
        kinematicPipeline->renderReflection(
            vulkanDevice->getCommandBuffer(frameIndex),
            m_kinematicObjects->getObjects(),
            vulkanDevice->getReflectionDescriptorSet(frameIndex));
    }

    LOG_DEBUG("RenderCoordinator", "Reflection pass complete: {} chunks drawn", lastFrameStats.reflectionDrawCalls);
    postProcessor->endReflectionRenderPass(vulkanDevice->getCommandBuffer(frameIndex));
}

void RenderCoordinator::renderMirrorGeometry(uint32_t frameIndex) {
    // S3: the switched world's mirror faces (mirror_voxel_vf.frag keeps flags bit 10), sampling the reflection.
    lastFrameStats.mirrorGeomDrawCalls = 0;
    if (!m_vfMirror || !m_voxFoundPreview || !m_voxFoundPreview->shown || !camera ||
        renderPipeline->getVoxFoundMirrorPipeline() == VK_NULL_HANDLE || m_voxFoundTexBuffer == VK_NULL_HANDLE ||
        (!m_voxFoundMapped && !m_voxFoundFacesDevice))
        return;
    VkCommandBuffer cmd = vulkanDevice->getCommandBuffer(frameIndex);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundMirrorPipeline());
    vulkanDevice->bindVertexBuffers(frameIndex);
    vulkanDevice->bindIndexBuffer(frameIndex);
    vulkanDevice->bindDescriptorSets(frameIndex, renderPipeline->getGraphicsLayout());
    renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer);
    const VkDescriptorSet refl = renderPipeline->getMirrorReflectionDescriptorSet();
    if (refl == VK_NULL_HANDLE) return;
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundMirrorLayout(), 2, 1, &refl,
                            0, nullptr);
    for (const auto& r : voxFoundVisibleRanges()) {
        if (r.faceCount == 0) continue;
        vulkanDevice->pushConstants(frameIndex, renderPipeline->getGraphicsLayout(), camera->relativeTo(r.originMetres), 0u,
                                    glm::vec3(r.originMetres));
        const VkDeviceSize off = VkDeviceSize(r.firstFace) * sizeof(Core::VoxFound::PackedFace);
        vkCmdBindVertexBuffers(cmd, 1, 1, &m_voxFoundBuffer, &off);
        vulkanDevice->drawIndexed(frameIndex, vulkanDevice->chunkIndexCount(), r.faceCount, 0);
        lastFrameStats.mirrorGeomDrawCalls++;
    }
}

void RenderCoordinator::renderDynamicSubcubes() {
    //
    // Rendering method:  vkCmdDrawIndirect (NON-INDEXED)
    //   vertexCount  = 6     (set once at init, never changes)
    //   instanceCount = N    (written by expand shader each frame via atomicAdd)
    //
    // The vertex shader (dynamic_voxel.vert) generates two triangles per face
    // from vertexID 0-5 using a corner remap table. CW winding for front-face
    // culling compatibility (cullMode=CULL_FRONT, frontFace=CCW).
    //
    // Binding 0: shared 8-vertex cube buffer (bound for pipeline compatibility,
    //            but the shader uses vertexID from the indirect draw count)
    // Binding 1: GPU face buffer (DynamicSubcubeInstanceData, 64 bytes/face)
    //
    // The index buffer IS bound but IGNORED by vkCmdDrawIndirect.
    // See docs/DynamicSubcubeRenderPipeline.md for full details.
    // ---------------------------------------------------------------------------
    if (m_gpuParticles && m_gpuParticles->isInitialized() && m_gpuParticles->getActiveParticleCount() > 0) {
        VkCommandBuffer cmd = vulkanDevice->getCommandBuffer(currentFrame);

        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          dynamicRenderPipeline->getGraphicsPipeline());

        vulkanDevice->bindVertexBuffers(currentFrame);       // binding 0: vertex IDs
        VkBuffer faceBuffer    = m_gpuParticles->getFaceBuffer();
        VkDeviceSize faceOffset = 0;
        vkCmdBindVertexBuffers(cmd, 1, 1, &faceBuffer, &faceOffset);  // binding 1: face instances
        vulkanDevice->bindIndexBuffer(currentFrame);         // bound but unused by indirect draw

        vulkanDevice->bindDescriptorSets(currentFrame, dynamicRenderPipeline->getGraphicsLayout());

        vkCmdDrawIndirect(cmd, m_gpuParticles->getIndirectDrawBuffer(), 0, 1, 16);
    }
    renderMatSimDebug();
}

// MatSim P1b raw-cell view (docs/MaterialSimPlan.md 6a): the lab's exposed-face list, copied into
// one host-visible buffer in the DynamicSubcubeInstanceData stride and drawn by the dynamic voxel
// pipeline, as the old FLIP debug draw did (deleted, WaterCore.md 58.14). Debug only (P2's "blob" baseline); the lab
// caps the list at kMatSimMaxFaces and reports the cut. One buffer, like the FLIP view, so a frame
// still in flight can see the next frame's list (debug-view tearing, never a wrong sim state).
void RenderCoordinator::renderMatSimDebug() {
    if (!m_matSimFaces || m_matSimFaces->empty() || !dynamicRenderPipeline || !vulkanDevice) return;
    constexpr size_t kMatSimMaxFaces = 393216;   // = MatSimLab::kMaxFaces
    const uint32_t n = static_cast<uint32_t>(std::min(m_matSimFaces->size(), kMatSimMaxFaces));
    const VkDeviceSize capacityBytes = static_cast<VkDeviceSize>(kMatSimMaxFaces) * sizeof(Phyxel::DynamicSubcubeInstanceData);
    if (m_matSimBuffer == VK_NULL_HANDLE) {
        vulkanDevice->createBuffer(capacityBytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   m_matSimBuffer, m_matSimMemory);
        if (m_matSimBuffer == VK_NULL_HANDLE || m_matSimMemory == VK_NULL_HANDLE ||
            vkMapMemory(vulkanDevice->getDevice(), m_matSimMemory, 0, capacityBytes, 0, &m_matSimMapped) != VK_SUCCESS) {
            m_matSimMapped = nullptr;
            return;   // no raw view (the lab keeps simulating); never maps or draws a null buffer
        }
    }
    if (!m_matSimMapped) return;
    std::memcpy(m_matSimMapped, m_matSimFaces->data(), size_t(n) * sizeof(Phyxel::DynamicSubcubeInstanceData));
    VkCommandBuffer cmd = vulkanDevice->getCommandBuffer(currentFrame);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, dynamicRenderPipeline->getGraphicsPipeline());
    vulkanDevice->bindVertexBuffers(currentFrame);
    VkDeviceSize off = 0;
    vkCmdBindVertexBuffers(cmd, 1, 1, &m_matSimBuffer, &off);
    vulkanDevice->bindIndexBuffer(currentFrame);
    vulkanDevice->bindDescriptorSets(currentFrame, dynamicRenderPipeline->getGraphicsLayout());
    vkCmdDraw(cmd, 6, n, 0, 0);
}

void RenderCoordinator::retireBuffer(VkBuffer& buffer, VkDeviceMemory& memory, void** mapped) {
    if (!vulkanDevice || (buffer == VK_NULL_HANDLE && memory == VK_NULL_HANDLE)) return;
    if (mapped && *mapped) {
        vkUnmapMemory(vulkanDevice->getDevice(), memory);
        *mapped = nullptr;
    }
    m_retiredBuffers.push_back({buffer, memory, Vulkan::VulkanDevice::maxFramesInFlight() + 1});
    buffer = VK_NULL_HANDLE;
    memory = VK_NULL_HANDLE;
}

void RenderCoordinator::reapRetiredBuffers(bool all) {
    if (!vulkanDevice) return;
    for (auto it = m_retiredBuffers.begin(); it != m_retiredBuffers.end();) {
        if (!all && --it->fencesLeft > 0) { ++it; continue; }
        if (it->buffer != VK_NULL_HANDLE) vkDestroyBuffer(vulkanDevice->getDevice(), it->buffer, nullptr);
        if (it->memory != VK_NULL_HANDLE) vkFreeMemory(vulkanDevice->getDevice(), it->memory, nullptr);
        it = m_retiredBuffers.erase(it);
    }
}

void RenderCoordinator::releaseVoxFoundBuffer(bool deferred) {
    if (m_voxFoundBuffer == VK_NULL_HANDLE || !vulkanDevice) return;
    if (deferred) {
        void* mp = m_voxFoundMapped;
        retireBuffer(m_voxFoundBuffer, m_voxFoundMemory, &mp);
    } else {
        vkDeviceWaitIdle(vulkanDevice->getDevice());
        if (m_voxFoundMapped) vkUnmapMemory(vulkanDevice->getDevice(), m_voxFoundMemory);
        vkDestroyBuffer(vulkanDevice->getDevice(), m_voxFoundBuffer, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), m_voxFoundMemory, nullptr);
    }
    m_voxFoundBuffer = VK_NULL_HANDLE;
    m_voxFoundMemory = VK_NULL_HANDLE;
    m_voxFoundMapped = nullptr;
    m_voxFoundCapacity = 0;
    m_voxFoundRevision = UINT64_MAX;
    m_voxFoundFacesDevice = false;   // F2.17
    m_voxFoundPoolStats.deviceLocal = false;
    releaseVoxFoundSprigBuffer(deferred);
}

// ---- F2.17 (§4.6 item 10): the face pool ----------------------------------------------------------------------------
bool RenderCoordinator::voxFoundPoolStage(size_t slot, VkDeviceSize bytes) {
    if (m_voxFoundPoolStage.size() <= slot) m_voxFoundPoolStage.resize(slot + 1);
    PoolStage& st = m_voxFoundPoolStage[slot];
    if (st.bytes >= bytes && st.mapped) return true;
    // this slot's previous frame has completed (its fence was waited before recording): safe to replace
    if (st.buf != VK_NULL_HANDLE) {
        if (st.mapped) vkUnmapMemory(vulkanDevice->getDevice(), st.mem);
        vkDestroyBuffer(vulkanDevice->getDevice(), st.buf, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), st.mem, nullptr);
    }
    st = PoolStage{};
    VkDeviceSize cap = 1u << 20;
    while (cap < bytes) cap *= 2;
    vulkanDevice->createBuffer(cap, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, st.buf, st.mem);
    if (st.buf == VK_NULL_HANDLE || vkMapMemory(vulkanDevice->getDevice(), st.mem, 0, cap, 0, &st.mapped) != VK_SUCCESS) {
        st = PoolStage{};
        return false;
    }
    st.bytes = cap;
    return true;
}

void RenderCoordinator::releaseVoxFoundPoolStage() {
    if (!vulkanDevice) return;
    for (PoolStage& st : m_voxFoundPoolStage) {
        if (st.buf == VK_NULL_HANDLE) continue;
        if (st.mapped) vkUnmapMemory(vulkanDevice->getDevice(), st.mem);
        vkDestroyBuffer(vulkanDevice->getDevice(), st.buf, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), st.mem, nullptr);
    }
    m_voxFoundPoolStage.clear();
}

// Called at the start of the frame's command buffer, before the shadow pass (the first reader of the faces). Copies are
// ordered after every earlier frame's reads by a barrier; queue order does the rest (no device wait). A pooled preview
// one revision step ahead of what the device holds, in the same layout: only its dirty spans (faces, and the main cull
// table in place when the compacted multidraw draws it); else the whole face list.
void RenderCoordinator::recordVoxFoundPoolUpdate(VkCommandBuffer cmd) {
    if (!m_voxFoundFacePool || !m_voxFoundPreview || !vulkanDevice || !renderPipeline) return;
    const Core::VoxFound::Preview& pv = *m_voxFoundPreview;
    if (pv.faces.empty()) return;
    if (m_voxFoundFacesDevice && m_voxFoundRevision == pv.revision) return;
    const auto t0 = std::chrono::steady_clock::now();
    const size_t slot = size_t(currentFrame);
    const VkDevice dev = vulkanDevice->getDevice();
    using Core::VoxFound::PackedFace;
    const bool partial = pv.pooled && !pv.poolDirty.full && m_voxFoundFacesDevice &&
                         m_voxFoundRevision == pv.poolBaseRevision && m_voxFoundPoolLayoutId == pv.poolLayoutId &&
                         pv.faces.size() <= m_voxFoundCapacity;
    std::vector<VkBufferCopy> copies;
    VkDeviceSize bytes = 0;
    if (partial) {
        for (const auto& r : pv.poolDirty.faces) bytes += VkDeviceSize(r.count) * sizeof(PackedFace);
        if (bytes && !voxFoundPoolStage(slot, bytes)) return;
        VkDeviceSize at = 0;
        for (const auto& r : pv.poolDirty.faces) {
            if (r.count == 0 || size_t(r.first) + r.count > pv.faces.size()) continue;
            const VkDeviceSize n = VkDeviceSize(r.count) * sizeof(PackedFace);
            std::memcpy(static_cast<uint8_t*>(m_voxFoundPoolStage[slot].mapped) + at, pv.faces.data() + r.first,
                        size_t(n));
            copies.push_back({at, VkDeviceSize(r.first) * sizeof(PackedFace), n});
            at += n;
        }
    } else {
        // the whole list into a device-local buffer (made again, after a device wait, only when it grows)
        if (!m_voxFoundFacesDevice || pv.faces.size() > m_voxFoundCapacity) {
            releaseVoxFoundBuffer(/*deferred*/ true);   // phase 4 budget: no device wait on a runtime growth
            size_t cap = 1u << 16;
            while (cap < pv.faces.size()) cap *= 2;
            vulkanDevice->createBuffer(VkDeviceSize(cap) * sizeof(PackedFace),
                                       VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                       VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, m_voxFoundBuffer, m_voxFoundMemory);
            if (m_voxFoundBuffer == VK_NULL_HANDLE) return;
            m_voxFoundCapacity = cap;
            m_voxFoundFacesDevice = true;
            m_voxFoundPoolStats.deviceLocal = true;
        }
        bytes = VkDeviceSize(pv.faces.size()) * sizeof(PackedFace);
        if (!voxFoundPoolStage(slot, bytes)) return;
        std::memcpy(m_voxFoundPoolStage[slot].mapped, pv.faces.data(), size_t(bytes));
        copies.push_back({0, 0, bytes});
    }
    // earlier frames' vertex reads of these faces finish first; this frame's passes read after the copies
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 0, nullptr);
    if (!copies.empty())
        vkCmdCopyBuffer(cmd, m_voxFoundPoolStage[slot].buf, m_voxFoundBuffer, uint32_t(copies.size()), copies.data());
    VkMemoryBarrier mb{};
    mb.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
    mb.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    mb.dstAccessMask = VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_SHADER_READ_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | VK_PIPELINE_STAGE_VERTEX_SHADER_BIT, 0, 1, &mb, 0, nullptr,
                         0, nullptr);
    // the main cull table, in place (its own full upload runs otherwise: the revision check in recordVoxFoundCull)
    size_t slots = 0;
    double clusterMs = 0.0;
    if (partial && m_voxFoundCull && m_voxFoundCullRevision == pv.poolBaseRevision && m_voxFoundCull->canCompact() &&
        pv.lodClusters.empty() && size_t(m_voxFoundMdiSolid) == m_voxFoundCullOrder.size()) {
        const auto tc = std::chrono::steady_clock::now();
        const auto& all = pv.dirClusters ? pv.clustersDir : pv.clusters;
        const auto& ranges = pv.dirClusters ? pv.poolDirty.clustersDir : pv.poolDirty.clusters;
        bool ok = all.size() == m_voxFoundCull->clusterCount() && m_voxFoundCullOrder.size() == all.size();
        if (ok) m_voxFoundCull->beginUpdates(uint32_t(slot));   // this slot's previous frame has completed
        for (size_t k = 0; ok && k < ranges.size(); ++k) {
            const auto& r = ranges[k];
            if (r.count == 0) continue;
            if (size_t(r.first) + r.count > all.size()) { ok = false; break; }
            std::vector<Core::VoxFound::ClusterCullGpu::Cluster> cl(r.count);
            std::vector<glm::ivec4> origins(r.count);
            for (uint32_t i = 0; i < r.count; ++i) {
                const auto& c = all[r.first + i];
                const uint32_t visibilityKey = m_voxFoundPortalVisibility.empty() ? c.chunk : r.first + i;
                cl[i] = {c.lo, c.hi, c.firstFace, c.count, visibilityKey, c.level, c.dir};
                const glm::dvec3 o = c.chunk < pv.chunks.size() ? pv.chunks[c.chunk].originMetres : glm::dvec3(0.0);
                origins[i] = glm::ivec4(glm::ivec3(glm::round(o)),
                                        int(Core::VoxFound::lodFlagBits(int(c.level), pv.lodMaxLevel, 0) & ~(1u << 23)));
                m_voxFoundCullOrder[r.first + i] = c;
            }
            std::string err;
            ok = m_voxFoundCull->recordUpdate(cmd, uint32_t(slot), r.first, cl, &origins, &err);
            if (!ok) LOG_ERROR("RenderCoordinator", "voxfound pool cull update: " + err);
            slots += r.count;
        }
        if (ok) {
            m_voxFoundCullRevision = pv.revision;
            m_voxFoundOriginStale = true;   // the per-command origin table (uncompacted path) was not rewritten
        }
        clusterMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tc).count();
    }
    m_voxFoundRevision = pv.revision;
    m_voxFoundPoolLayoutId = pv.poolLayoutId;
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_voxFoundUploadMs[0] = ms - clusterMs;
    if (partial) m_voxFoundUploadMs[2] = clusterMs;
    m_voxFoundPoolStats.lastKind = partial ? 2 : 1;
    (partial ? m_voxFoundPoolStats.partial : m_voxFoundPoolStats.full) += 1;
    m_voxFoundPoolStats.lastFaceBytes = size_t(bytes);
    m_voxFoundPoolStats.lastClusterSlots = slots;
    m_voxFoundPoolStats.lastMs = ms;
}

void RenderCoordinator::releaseVoxFoundTexBuffer() {
    if (m_voxFoundTexBuffer == VK_NULL_HANDLE || !vulkanDevice) return;
    vkDeviceWaitIdle(vulkanDevice->getDevice());
    if (m_voxFoundTexMapped) vkUnmapMemory(vulkanDevice->getDevice(), m_voxFoundTexMemory);
    vkDestroyBuffer(vulkanDevice->getDevice(), m_voxFoundTexBuffer, nullptr);
    vkFreeMemory(vulkanDevice->getDevice(), m_voxFoundTexMemory, nullptr);
    m_voxFoundTexBuffer = VK_NULL_HANDLE;
    m_voxFoundTexMemory = VK_NULL_HANDLE;
    m_voxFoundTexMapped = nullptr;
    m_voxFoundTexRevision = UINT64_MAX;
    if (renderPipeline) renderPipeline->forgetVoxFoundSets();   // F2.16
}

void RenderCoordinator::releaseVoxFoundSprigBuffer(bool deferred) {
    if (m_voxFoundSprigBuffer == VK_NULL_HANDLE || !vulkanDevice) return;
    if (deferred) {
        retireBuffer(m_voxFoundSprigBuffer, m_voxFoundSprigMemory, &m_voxFoundSprigMapped);
    } else {
        vkDeviceWaitIdle(vulkanDevice->getDevice());
        if (m_voxFoundSprigMapped) vkUnmapMemory(vulkanDevice->getDevice(), m_voxFoundSprigMemory);
        vkDestroyBuffer(vulkanDevice->getDevice(), m_voxFoundSprigBuffer, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), m_voxFoundSprigMemory, nullptr);
    }
    m_voxFoundSprigBuffer = VK_NULL_HANDLE;
    m_voxFoundSprigMemory = VK_NULL_HANDLE;
    m_voxFoundSprigMapped = nullptr;
    m_voxFoundSprigCapacity = 0;
    m_voxFoundSprigRevision = UINT64_MAX;
}

// docs/VoxelFoundationPlan.md F2.9 (§4.6 item 3, per-chunk part): today's LEVEL 1 + 2 chunk test
// (renderStaticGeometry) applied to the preview's chunk ranges -- inclusion distance from the chunk centre, then the
// camera frustum against the chunk's 32 m box (records are chunk-relative 8-bit, so a range never leaves it).
std::vector<Core::VoxFound::PreviewChunk> RenderCoordinator::voxFoundVisibleRanges() const {
    std::vector<Core::VoxFound::PreviewChunk> all = m_voxFoundPreview->ranges();
    if (!m_voxFoundChunkCull || !camera) return all;
    const glm::vec3 cameraPos = camera->getPosition();
    const glm::mat4 view = glm::lookAt(cameraPos, cameraPos + camera->getFront(), camera->getUp());
    Utils::Frustum frustum;
    frustum.extractFromMatrix(cachedProjectionMatrix * view, Utils::Frustum::ClipConvention::ReverseZeroToOne);
    std::vector<Core::VoxFound::PreviewChunk> out;
    out.reserve(all.size());
    for (const auto& r : all) {
        const glm::vec3 lo(r.originMetres), hi = lo + glm::vec3(32.0f);
        if (glm::length((lo + hi) * 0.5f - cameraPos) > chunkInclusionDistance) continue;
        if (!frustum.intersects(Utils::AABB(lo, hi))) continue;
        out.push_back(r);
    }
    m_voxFoundRangesOccluded = 0;
    // F2.10 (§4.6 item 4): today's occlusion walk (applyOcclusionCulling: same 512 m bound, same 20,000-node budget,
    // absent / air chunks pass sight) over the preview's chunks, with connectivity from block solidity. Only for a
    // region preview (its chunks have coordinates). Chunks beyond the bound are always kept.
    if (m_voxFoundOcclusion && !m_voxFoundPreview->chunks.empty() && out.size() >= 2) {
        constexpr float kOcclusionMaxDist = 512.0f;
        const float bound = std::min(chunkInclusionDistance, kOcclusionMaxDist);
        std::vector<Core::VoxFound::OccChunk> known;
        known.reserve(all.size());
        for (const auto& r : all) known.push_back({r.chunk, r.connect});
        std::vector<glm::ivec3> cand;
        std::vector<size_t> candIdx;
        for (size_t i = 0; i < out.size(); ++i) {
            const glm::vec3 ctr = glm::vec3(out[i].originMetres) + glm::vec3(16.0f);
            if (glm::length(ctr - cameraPos) > bound) continue;   // beyond the walk: kept
            cand.push_back(out[i].chunk);
            candIdx.push_back(i);
        }
        auto openSpace = [&](glm::ivec3 c) {
            const glm::vec3 lo = glm::vec3(c * 32);
            if (glm::length(lo + glm::vec3(16.0f) - cameraPos) > bound) return false;
            return frustum.intersects(Utils::AABB(lo, lo + glm::vec3(32.0f)));
        };
        const glm::ivec3 camChunk(glm::floor(cameraPos / 32.0f));
        bool over = false;
        const std::vector<char> reached =
            Core::VoxFound::occlusionReach(known, cand, camChunk, openSpace, 20000, &over);
        if (!over) {
            std::vector<char> drop(out.size(), 0);
            for (size_t k = 0; k < cand.size(); ++k)
                if (!reached[k]) drop[candIdx[k]] = 1;
            std::vector<Core::VoxFound::PreviewChunk> kept;
            kept.reserve(out.size());
            for (size_t i = 0; i < out.size(); ++i)
                if (!drop[i]) kept.push_back(out[i]);
            m_voxFoundRangesOccluded = uint32_t(out.size() - kept.size());
            out.swap(kept);
        }
    }
    return out;
}

// docs/VoxelFoundationPlan.md F2.11 (§4.6 item 5 + item 3's per-block part): the GPU draw-building pass. Uploads the
// preview's clusters when it changes (plus the per-command chunk-origin table voxfound_face_mdi.vert reads), sets this
// frame slot's per-chunk mask from the CPU chunk decision (F2.9 distance + frustum, F2.10 occlusion), and records the
// per-cluster frustum cull. Called before the scene render pass; renderVoxFoundPreview then draws ONE multidraw.
void RenderCoordinator::releaseVoxFoundCull() {
    if (vulkanDevice && m_voxFoundOriginBuffer != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(vulkanDevice->getDevice());
        vkDestroyBuffer(vulkanDevice->getDevice(), m_voxFoundOriginBuffer, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), m_voxFoundOriginMemory, nullptr);
    }
    m_voxFoundOriginBuffer = VK_NULL_HANDLE;
    m_voxFoundOriginMemory = VK_NULL_HANDLE;
    if (vulkanDevice && m_voxFoundOriginLeafBuffer != VK_NULL_HANDLE) {
        vkDestroyBuffer(vulkanDevice->getDevice(), m_voxFoundOriginLeafBuffer, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), m_voxFoundOriginLeafMemory, nullptr);
    }
    m_voxFoundOriginLeafBuffer = VK_NULL_HANDLE;
    m_voxFoundOriginLeafMemory = VK_NULL_HANDLE;
    if (renderPipeline) renderPipeline->forgetVoxFoundSets();   // F2.16: sets keyed on the freed handles
    m_voxFoundCullOrder.clear();
    m_voxFoundMdiSolid = 0;
    m_voxFoundCull.reset();
    m_voxFoundCullRevision = UINT64_MAX;
}

void RenderCoordinator::recordVoxFoundCull(VkCommandBuffer cmd) {
    m_voxFoundPortalChunksValid = false;
    m_voxFoundCullRecorded = false;
    m_voxFoundCompactRecorded = false;
    if (!m_voxFoundMdi || m_voxFoundCullFailed || !m_voxFoundPreview || !m_voxFoundPreview->shown ||
        m_voxFoundPreview->clusters.empty() || !vulkanDevice || !camera || !renderPipeline)
        return;
    if (!vulkanDevice->supportsGpuDrivenSubmission() || !vulkanDevice->supportsShaderDrawParameters()) {
        m_voxFoundCullFailed = true;
        LOG_WARN("RenderCoordinator", "voxfound MDI: device lacks multidraw / gl_DrawID; per-chunk draws stay");
        return;
    }
    const auto& pv = *m_voxFoundPreview;
    if (!m_voxFoundCull) {
        m_voxFoundCull = std::make_unique<Core::VoxFound::ClusterCullGpu>();
        std::string err;
        if (!m_voxFoundCull->init(vulkanDevice->getDevice(), vulkanDevice->getPhysicalDevice(), "shaders",
                                  Vulkan::VulkanDevice::maxFramesInFlight(), &err)) {
            LOG_ERROR("RenderCoordinator", "voxfound MDI: " + err);
            m_voxFoundCull.reset();
            m_voxFoundCullFailed = true;
            return;
        }
    }
    // F2.14: with the pyramid on the device, every level's clusters (the cull pass keeps level 0 only unless the
    // level test is on); else level 0's
    if (m_voxFoundCullRevision != pv.revision) {
        // F2.14f: the leaf mass last (its own multidraw + pipeline) when its look is on
        // F2.15: the per-direction clusters when asked for
        const auto& all = pv.lodClusters.empty() ? (pv.dirClusters ? pv.clustersDir : pv.clusters)
                                                 : (pv.dirClusters ? pv.lodClustersDir : pv.lodClusters);
        m_voxFoundCullOrder.clear();
        for (int pass = 0; pass < 2; ++pass)
            for (const auto& c : all)
                if ((pv.lodLeafLook && c.leafMass) == (pass == 1)) m_voxFoundCullOrder.push_back(c);
        m_voxFoundMdiSolid = 0;
        for (const auto& c : m_voxFoundCullOrder) m_voxFoundMdiSolid += (pv.lodLeafLook && c.leafMass) ? 0u : 1u;
    }
    // F2.17: a partial pool update rewrote the cull table but not the per-command origin table the uncompacted
    // multidraw reads: that path takes a whole upload first
    if (m_voxFoundOriginStale && !(pv.mdiCompact && m_voxFoundCull->canCompact() && vulkanDevice->supportsDrawIndirectCount()))
        m_voxFoundCullRevision = UINT64_MAX;
    const auto& srcClusters = m_voxFoundCullOrder;
    const auto tCullUpload = std::chrono::steady_clock::now();   // F2.16
    if (m_voxFoundCullRevision != pv.revision) {
        std::vector<Core::VoxFound::ClusterCullGpu::Cluster> cl(srcClusters.size());
        // F2.15f: the compaction table -- each cluster's origin word (the same as the per-command tables below)
        Core::VoxFound::ClusterCullGpu::Compact compact;
        compact.origins.resize(cl.size());
        compact.solid = m_voxFoundMdiSolid;
        for (size_t i = 0; i < cl.size(); ++i) {
            const auto& c = srcClusters[i];
            const uint32_t visibilityKey = m_voxFoundPortalVisibility.empty() ? c.chunk : uint32_t(i);
            cl[i] = {c.lo, c.hi, c.firstFace, c.count, visibilityKey, c.level, c.dir};
            compact.origins[i] = glm::ivec4(glm::ivec3(glm::round(pv.chunks[c.chunk].originMetres)),
                                            int(Core::VoxFound::lodFlagBits(int(c.level), pv.lodMaxLevel, 0) &
                                                ~(1u << 23)));
        }
        std::string err;
        const uint32_t visibilityKeys = m_voxFoundPortalVisibility.empty()
                                                ? uint32_t(pv.chunks.size())
                                                : uint32_t(cl.size());
        if (!m_voxFoundCull->upload(cl, vulkanDevice->chunkIndexCount(), visibilityKeys,
                                    vulkanDevice->getGraphicsQueue(), vulkanDevice->getGraphicsQueueFamily(), &err,
                                    &compact)) {
            LOG_ERROR("RenderCoordinator", "voxfound MDI upload: " + err);
            m_voxFoundCullFailed = true;
            return;
        }
        // per command: its chunk's origin in whole metres (exact), read through gl_DrawIDARB. Two tables: the solid
        // multidraw's [0, solid) and the leaf-mass multidraw's [solid, n) (F2.14f; gl_DrawIDARB restarts at 0)
        const uint32_t nSolid = m_voxFoundMdiSolid, nAll = uint32_t(cl.size());
        // F2.16: the tables below are destroyed and made again, possibly with the same handle values: drop every
        // set-1 write first (the device is idle here -- ClusterCullGpu::upload waited -- and this frame's main pass
        // has not bound one yet)
        if (renderPipeline) renderPipeline->forgetVoxFoundSets();
        for (int t = 0; t < 2; ++t) {
            VkBuffer& buf = t ? m_voxFoundOriginLeafBuffer : m_voxFoundOriginBuffer;
            VkDeviceMemory& mem = t ? m_voxFoundOriginLeafMemory : m_voxFoundOriginMemory;
            if (buf != VK_NULL_HANDLE) {
                vkDestroyBuffer(vulkanDevice->getDevice(), buf, nullptr);
                vkFreeMemory(vulkanDevice->getDevice(), mem, nullptr);
                buf = VK_NULL_HANDLE;
            }
            const uint32_t from = t ? nSolid : 0u, to = t ? nAll : nSolid;
            const VkDeviceSize bytes = std::max<VkDeviceSize>(16, VkDeviceSize(to - from) * sizeof(glm::ivec4));
            vulkanDevice->createBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                       VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, buf,
                                       mem);
            void* mapped = nullptr;
            if (buf == VK_NULL_HANDLE || vkMapMemory(vulkanDevice->getDevice(), mem, 0, bytes, 0, &mapped) != VK_SUCCESS) {
                m_voxFoundCullFailed = true;
                return;
            }
            auto* o = static_cast<glm::ivec4*>(mapped);
            // w = the command's level bits for voxel.frag (Mesher.h lodFlagBits without the on bit and the scale code,
            // which the push constants add per frame)
            for (uint32_t i = from; i < to; ++i)
                o[i - from] = glm::ivec4(glm::ivec3(glm::round(pv.chunks[srcClusters[i].chunk].originMetres)),
                                         int(Core::VoxFound::lodFlagBits(int(srcClusters[i].level), pv.lodMaxLevel, 0) &
                                             ~(1u << 23)));
            vkUnmapMemory(vulkanDevice->getDevice(), mem);
        }
        m_voxFoundCullRevision = pv.revision;
        m_voxFoundOriginStale = false;   // F2.17
        m_voxFoundUploadMs[2] =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tCullUpload).count();
    }
    // this frame's per-chunk decision (F2.9 + F2.10), by index into pv.chunks
    std::vector<uint32_t> chunkMask(pv.chunks.size(), 0u);
    const auto visibleRanges = voxFoundVisibleRanges();
    m_voxFoundRangesDrawn = uint32_t(visibleRanges.size());
    m_voxFoundRangesCulled = uint32_t(pv.ranges().size() - visibleRanges.size());
    for (const auto& r : visibleRanges)
        for (size_t i = 0; i < pv.chunks.size(); ++i)
            if (pv.chunks[i].chunk == r.chunk) {
                chunkMask[i] = 1u;
                break;
            }
    std::vector<uint32_t> mask;
    m_voxFoundPortalClustersCulled = 0;
    m_voxFoundPortalRoomsVisible = 0;
    if (m_voxFoundPortalVisibility.empty()) {
        mask = std::move(chunkMask);
    } else {
        const glm::vec3 cameraWorld = camera->getPosition();
        const glm::mat4 worldView = glm::lookAt(cameraWorld, cameraWorld + camera->getFront(), camera->getUp());
        const auto visibleRooms = m_voxFoundPortalVisibility.visibleRooms(
            cameraWorld, cachedProjectionMatrix * worldView);
        m_voxFoundPortalRoomsVisible = uint32_t(std::count(visibleRooms.begin(), visibleRooms.end(), char(1)));
        m_voxFoundPortalChunks.clear();
        mask.resize(srcClusters.size(), 0u);
        for (size_t i = 0; i < srcClusters.size(); ++i) {
            const auto& c = srcClusters[i];
            if (c.chunk >= chunkMask.size() || !chunkMask[c.chunk]) continue;
            const glm::vec3 lo = glm::vec3(pv.anchorMetres) + c.lo;
            const glm::vec3 hi = glm::vec3(pv.anchorMetres) + c.hi;
            if (m_voxFoundPortalVisibility.clusterVisible(lo, hi, visibleRooms)) {
                mask[i] = 1u;
                m_voxFoundPortalChunks.insert(portalChunkKey(pv.chunks[c.chunk].chunk));
            } else ++m_voxFoundPortalClustersCulled;
        }
        m_voxFoundPortalKeep = mask;
        m_voxFoundPortalChunksValid = true;
    }
    m_voxFoundCull->setChunkVisible(uint32_t(currentFrame), mask);
    // the camera frustum in anchor space (the boxes are relative to pv.anchorMetres)
    const glm::vec3 camRel = glm::vec3(glm::dvec3(camera->getPosition()) - pv.anchorMetres);
    const glm::mat4 view = glm::lookAt(camRel, camRel + camera->getFront(), camera->getUp());
    Utils::Frustum fr;
    fr.extractFromMatrix(cachedProjectionMatrix * view, Utils::Frustum::ClipConvention::ReverseZeroToOne);
    glm::vec4 planes[6];
    for (int k = 0; k < 6; ++k) planes[k] = glm::vec4(fr.planes[size_t(k)].normal, fr.planes[size_t(k)].distance);
    // F2.14: the level test, with the same quantized scale voxel.frag decodes
    Core::VoxFound::ClusterCullGpu::LodCull lod;
    const bool lodOn = pv.lodOn && !pv.lodClusters.empty();
    if (lodOn) {
        lod.cam = camRel;
        lod.c = Core::VoxFound::lodScaleFromCode(voxFoundLodCode());
        lod.maxLevel = pv.lodMaxLevel;
    }
    const bool dirCull = pv.dirClusters && pv.dirCull;   // F2.15
    // F2.15f: append + merge the visible clusters, drawn with an indirect count
    m_voxFoundCompactRecorded = pv.mdiCompact && m_voxFoundCull->canCompact() && vulkanDevice->supportsDrawIndirectCount();
    m_voxFoundCull->record(cmd, uint32_t(currentFrame), planes, lodOn ? &lod : nullptr, dirCull ? &camRel : nullptr,
                           false, m_voxFoundCompactRecorded);
    m_voxFoundCullRecorded = true;
}

std::array<uint32_t, 3> RenderCoordinator::voxFoundCullStats() {
    std::array<uint32_t, 3> s{0, 0, 0};
    if (!m_voxFoundCull || m_voxFoundCull->clusterCount() == 0 || !vulkanDevice) return s;
    // the commands are device-local: copy the last-submitted frame's slot back (debug route, waits for the queue)
    const uint32_t slot = uint32_t((currentFrame + 1) % Vulkan::VulkanDevice::maxFramesInFlight());
    std::vector<uint32_t> cmdv;
    if (m_voxFoundCompactRecorded) {   // F2.15f: the appended commands [0, n0) and [solid, solid + n1)
        std::vector<glm::ivec4> orig;
        uint32_t n[2] = {0, 0};
        if (!m_voxFoundCull->readCompact(vulkanDevice->getGraphicsQueue(), vulkanDevice->getGraphicsQueueFamily(), slot,
                                         cmdv, orig, n, nullptr))
            return s;
        s[0] = m_voxFoundCull->clusterCount();
        // per level: a command's level is its head cluster's (runs never cross a level)
        std::unordered_map<uint32_t, uint32_t> levelOfFirst;
        const bool lodTable = m_voxFoundPreview && !m_voxFoundPreview->lodClusters.empty();
        if (lodTable)
            for (const auto& c : m_voxFoundCullOrder) levelOfFirst[c.firstFace] = c.level;
        m_voxFoundFacesByLevel.assign(size_t(lodTable ? m_voxFoundPreview->lodMaxLevel + 1 : 1), 0u);
        const uint32_t solid = m_voxFoundCull->solidCount();
        for (int pass = 0; pass < 2; ++pass)
            for (uint32_t k = 0; k < n[pass]; ++k) {
                const uint32_t* c = cmdv.data() + size_t(pass ? solid + k : k) * 5;
                ++s[1];
                s[2] += c[1];
                const auto it = levelOfFirst.find(c[4]);
                const size_t lv = it == levelOfFirst.end() ? 0 : std::min<size_t>(it->second, m_voxFoundFacesByLevel.size() - 1);
                m_voxFoundFacesByLevel[lv] += c[1];
            }
        return s;
    }
    if (!m_voxFoundCull->readCommands(vulkanDevice->getGraphicsQueue(), vulkanDevice->getGraphicsQueueFamily(), slot,
                                      cmdv, nullptr) || cmdv.empty())
        return s;
    const uint32_t* cmd = cmdv.data();
    s[0] = m_voxFoundCull->clusterCount();
    // F2.14: per level, from the cluster table the commands were built from (same order)
    const auto* lodCl = m_voxFoundPreview && !m_voxFoundPreview->lodClusters.empty() &&
                                m_voxFoundCullOrder.size() == s[0]
                            ? &m_voxFoundCullOrder   // the order the commands were built in (F2.14f: leaf mass last)
                            : nullptr;
    m_voxFoundFacesByLevel.assign(size_t(lodCl ? m_voxFoundPreview->lodMaxLevel + 1 : 1), 0u);
    for (uint32_t i = 0; i < s[0]; ++i)
        if (cmd[i * 5 + 1]) {
            ++s[1];
            s[2] += cmd[i * 5 + 1];
            const size_t k = lodCl ? std::min<size_t>((*lodCl)[i].level, m_voxFoundFacesByLevel.size() - 1) : 0;
            m_voxFoundFacesByLevel[k] += cmd[i * 5 + 1];
        }
    return s;
}

// docs/VoxelFoundationPlan.md F2.12 (§4.6 item 6): shadow-caster culling of the preview. The per-chunk part is
// today's caster test (renderShadowPass: chunk centre within the cascade's fitted radius + caster margin) plus the
// light frustum, both done in the region's anchor frame (small floats; the light matrix maps CAMERA-RELATIVE world,
// so its planes are moved to the anchor with VoxFound::clipPlanesZeroToOne). `pad` grows the 32 m box (sprig cards
// overhang their chunk). Today's own light-frustum chunk test (s_shadowFrustumCull) is off by default and compares
// ABSOLUTE chunk boxes with that camera-relative matrix -- not reused here.
std::vector<Core::VoxFound::PreviewChunk> RenderCoordinator::voxFoundCasterRanges(const glm::mat4& lightSpaceMatrix,
                                                                                   const glm::vec3& cullCenter,
                                                                                   float reach, float pad) const {
    std::vector<Core::VoxFound::PreviewChunk> all = m_voxFoundPreview->ranges();
    if (!m_voxFoundShadowCull || !camera) return all;
    const glm::dvec3 anchor = m_voxFoundPreview->anchorMetres;
    glm::vec4 planes[6];
    Core::VoxFound::clipPlanesZeroToOne(lightSpaceMatrix, glm::vec3(anchor - glm::dvec3(camera->getPosition())),
                                        planes);
    const glm::vec3 centre(glm::dvec3(cullCenter) - anchor);
    std::vector<Core::VoxFound::PreviewChunk> out;
    out.reserve(all.size());
    for (const auto& r : all) {
        const glm::vec3 lo(r.originMetres - anchor);
        if (Core::VoxFound::casterBoxKept(lo - glm::vec3(pad), lo + glm::vec3(32.0f + pad), centre, reach + pad,
                                          planes))
            out.push_back(r);
    }
    return out;
}

void RenderCoordinator::releaseVoxFoundShadowCull() {
    if (vulkanDevice && m_voxFoundShadowOriginBuffer != VK_NULL_HANDLE) {
        vkDeviceWaitIdle(vulkanDevice->getDevice());
        vkDestroyBuffer(vulkanDevice->getDevice(), m_voxFoundShadowOriginBuffer, nullptr);
        vkFreeMemory(vulkanDevice->getDevice(), m_voxFoundShadowOriginMemory, nullptr);
    }
    m_voxFoundShadowOriginBuffer = VK_NULL_HANDLE;
    m_voxFoundShadowOriginMemory = VK_NULL_HANDLE;
    m_voxFoundShadowOriginBytes = 0;
    m_voxFoundShadowCullGpu.reset();
    m_voxFoundShadowCullRevision = UINT64_MAX;
}

// The per-cluster part: the cluster cull pass (F2.11) run once per cascade with the light frustum's planes, the
// per-chunk decision above as its chunk mask, 36-index commands (M5). Recorded before the shadow render passes.
void RenderCoordinator::recordVoxFoundShadowCull(VkCommandBuffer cmd, int cascade, const glm::mat4& lightSpaceMatrix,
                                                 const glm::vec3& cullCenter, float reach) {
    m_voxFoundShadowCullRecorded[cascade] = false;
    if (!m_voxFoundShadowMdi || m_voxFoundShadowCullFailed || !m_voxFoundPreview || !m_voxFoundPreview->shown ||
        !m_voxFoundPreview->castFaces || m_voxFoundPreview->clusters.empty() || !vulkanDevice || !camera)
        return;
    if (!vulkanDevice->supportsGpuDrivenSubmission() || !vulkanDevice->supportsShaderDrawParameters()) {
        m_voxFoundShadowCullFailed = true;
        return;
    }
    const auto& pv = *m_voxFoundPreview;
    const uint32_t frames = uint32_t(Vulkan::VulkanDevice::maxFramesInFlight());
    if (!m_voxFoundShadowCullGpu) {
        m_voxFoundShadowCullGpu = std::make_unique<Core::VoxFound::ClusterCullGpu>();
        std::string err;
        if (!m_voxFoundShadowCullGpu->init(vulkanDevice->getDevice(), vulkanDevice->getPhysicalDevice(), "shaders",
                                           frames * 2u, &err)) {
            LOG_ERROR("RenderCoordinator", "voxfound shadow MDI: " + err);
            m_voxFoundShadowCullGpu.reset();
            m_voxFoundShadowCullFailed = true;
            return;
        }
    }
    // F2.15b: the per-direction clusters when the light test is on -- of the CLOSED casters (appended to the face
    // buffer at casterBase) when built and asked for
    // F2.15d: or the main faces' direction clusters PLUS the seam (the leaf-hidden faces near the canopy surface, at
    // seamBase) -- the cheaper closure
    const bool closed = pv.shadowDirCull && pv.shadowClosed && !pv.casterClustersDir.empty();
    const bool seam = pv.shadowDirCull && !closed && pv.shadowSeam && !pv.seamClustersDir.empty();
    const auto& baseClusters = closed ? pv.casterClustersDir : pv.shadowDirCull ? pv.clustersDir : pv.clusters;
    const uint32_t firstOffset = closed ? pv.casterBase : 0u;
    if (m_voxFoundShadowCullRevision != pv.revision) {
        std::vector<Core::VoxFound::PreviewCluster> shadowClusters(baseClusters);
        for (auto& c : shadowClusters) c.firstFace += firstOffset;
        if (seam)
            for (Core::VoxFound::PreviewCluster c : pv.seamClustersDir) {
                c.firstFace += pv.seamBase;
                shadowClusters.push_back(c);
            }
        std::vector<Core::VoxFound::ClusterCullGpu::Cluster> cl(shadowClusters.size());
        for (size_t i = 0; i < cl.size(); ++i) {
            const auto& c = shadowClusters[i];
            cl[i] = {c.lo, c.hi, c.firstFace, c.count, c.chunk, 0u, c.dir};
        }
        std::string err;
        if (!m_voxFoundShadowCullGpu->upload(cl, 36u, uint32_t(pv.chunks.size()), vulkanDevice->getGraphicsQueue(),
                                             vulkanDevice->getGraphicsQueueFamily(), &err)) {
            LOG_ERROR("RenderCoordinator", "voxfound shadow MDI upload: " + err);
            m_voxFoundShadowCullFailed = true;
            return;
        }
        // per command: its chunk's origin minus the anchor, whole metres (exact floats), read via gl_DrawIDARB
        if (m_voxFoundShadowOriginBuffer != VK_NULL_HANDLE) {
            vkDestroyBuffer(vulkanDevice->getDevice(), m_voxFoundShadowOriginBuffer, nullptr);
            vkFreeMemory(vulkanDevice->getDevice(), m_voxFoundShadowOriginMemory, nullptr);
            m_voxFoundShadowOriginBuffer = VK_NULL_HANDLE;
        }
        const VkDeviceSize bytes = std::max<VkDeviceSize>(16, VkDeviceSize(cl.size()) * sizeof(glm::vec4));
        vulkanDevice->createBuffer(bytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   m_voxFoundShadowOriginBuffer, m_voxFoundShadowOriginMemory);
        void* mapped = nullptr;
        if (m_voxFoundShadowOriginBuffer == VK_NULL_HANDLE ||
            vkMapMemory(vulkanDevice->getDevice(), m_voxFoundShadowOriginMemory, 0, bytes, 0, &mapped) != VK_SUCCESS) {
            m_voxFoundShadowCullFailed = true;
            return;
        }
        auto* o = static_cast<glm::vec4*>(mapped);
        for (size_t i = 0; i < cl.size(); ++i)
            o[i] = glm::vec4(glm::vec3(glm::round(pv.chunks[shadowClusters[i].chunk].originMetres - pv.anchorMetres)), 0.0f);
        vkUnmapMemory(vulkanDevice->getDevice(), m_voxFoundShadowOriginMemory);
        m_voxFoundShadowOriginBytes = bytes;
        m_voxFoundShadowCullRevision = pv.revision;
    }
    const auto kept = voxFoundCasterRanges(lightSpaceMatrix, cullCenter, reach, 0.0f);
    std::vector<uint32_t> mask(pv.chunks.size(), 0u);
    for (const auto& r : kept)
        for (size_t i = 0; i < pv.chunks.size(); ++i)
            if (pv.chunks[i].chunk == r.chunk) {
                mask[i] = 1u;
                break;
            }
    const uint32_t slot = uint32_t(currentFrame) * 2u + uint32_t(cascade);
    m_voxFoundShadowCullGpu->setChunkVisible(slot, mask);
    glm::vec4 planes[6];
    Core::VoxFound::clipPlanesZeroToOne(lightSpaceMatrix,
                                        glm::vec3(pv.anchorMetres - glm::dvec3(camera->getPosition())), planes);
    m_voxFoundShadowCullGpu->record(cmd, slot, planes, nullptr, pv.shadowDirCull ? &m_voxFoundToLight : nullptr, true);
    m_voxFoundShadowCullRecorded[cascade] = true;
}

std::array<uint32_t, 3> RenderCoordinator::voxFoundShadowCullStats(int cascade) {
    std::array<uint32_t, 3> s{m_voxFoundShadowRanges[cascade & 1], 0, 0};
    if (!m_voxFoundShadowCullGpu || m_voxFoundShadowCullGpu->clusterCount() == 0 || !vulkanDevice) return s;
    const uint32_t frame = uint32_t((currentFrame + 1) % Vulkan::VulkanDevice::maxFramesInFlight());
    std::vector<uint32_t> cmdv;
    if (!m_voxFoundShadowCullGpu->readCommands(vulkanDevice->getGraphicsQueue(), vulkanDevice->getGraphicsQueueFamily(),
                                               frame * 2u + uint32_t(cascade & 1), cmdv, nullptr) ||
        cmdv.empty())
        return s;
    for (uint32_t i = 0; i < m_voxFoundShadowCullGpu->clusterCount(); ++i)
        if (cmdv[i * 5 + 1]) {
            ++s[1];
            s[2] += cmdv[i * 5 + 1];
        }
    return s;
}

// docs/VoxelFoundationPlan.md F2.3: the preview's leaf sprigs, drawn as today's cutout leaf cards
// (FoliageRenderPipeline::renderVoxFound). Same buffer policy as the faces.
void RenderCoordinator::renderVoxFoundSprigs() {
    m_voxFoundSprigsDrawn = 0;
    if (!m_voxFoundPreview || !m_voxFoundPreview->shown || m_voxFoundPreview->sprigs.empty() || !foliagePipeline || !vulkanDevice) return;
    const auto& sprigs = m_voxFoundPreview->sprigs;
    if (sprigs.size() > m_voxFoundSprigCapacity) {
        releaseVoxFoundSprigBuffer(/*deferred*/ true);   // phase 4 budget: no device wait on a runtime growth
        size_t cap = 1u << 14;
        while (cap < sprigs.size()) cap *= 2;
        const VkDeviceSize bytes = VkDeviceSize(cap) * sizeof(Core::VoxFound::PreviewSprig);
        vulkanDevice->createBuffer(bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   m_voxFoundSprigBuffer, m_voxFoundSprigMemory);
        if (m_voxFoundSprigBuffer == VK_NULL_HANDLE || m_voxFoundSprigMemory == VK_NULL_HANDLE ||
            vkMapMemory(vulkanDevice->getDevice(), m_voxFoundSprigMemory, 0, bytes, 0, &m_voxFoundSprigMapped) !=
                VK_SUCCESS) {
            m_voxFoundSprigMapped = nullptr;
            return;
        }
        m_voxFoundSprigCapacity = cap;
    }
    if (!m_voxFoundSprigMapped) return;
    if (m_voxFoundSprigRevision != m_voxFoundPreview->revision) {
        const auto t0 = std::chrono::steady_clock::now();   // F2.16
        std::memcpy(m_voxFoundSprigMapped, sprigs.data(), sprigs.size() * sizeof(Core::VoxFound::PreviewSprig));
        m_voxFoundSprigRevision = m_voxFoundPreview->revision;
        m_voxFoundUploadMs[1] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    // F2.8: one draw per chunk range, each at its own origin (records are chunk-relative)
    // F2.14c: with lod_auto and a build's leaf mass (lod_sprig_level h), sprigs belong to the levels below h. A chunk
    // whose lowest possible level (box + 2 m card overhang) is >= h keeps no sprig and is skipped; the rest dither per
    // sprig in voxfound_foliage.vert (VoxFound::lodSprigFade).
    const auto& pv = *m_voxFoundPreview;
    const int handoff = (pv.lodOn && pv.lodSprigOn && pv.lodSprigLevel > 0 && pv.lodSprigLevel <= pv.lodMaxLevel)
                            ? pv.lodSprigLevel : 0;
    const float lodC = handoff ? Core::VoxFound::lodScaleFromCode(voxFoundLodCode()) : 0.0f;
    const glm::dvec3 cam(camera->getPosition());
    m_voxFoundSprigChunksHandedOff = 0;
    // TreeSystemPlan phase 4 (dense-forest sprig cost): with the pre-pass on, every range is drawn depth-only first,
    // then lit over it -- the lighting runs for the front card of each pixel only
    const std::vector<Core::VoxFound::PreviewChunk> visible = voxFoundVisibleRanges();   // F2.9: distance + frustum
    std::vector<const Core::VoxFound::PreviewChunk*> draw;
    for (const auto& r : visible) {
        if (r.sprigCount == 0) continue;
        if (handoff) {
            const glm::vec3 lo(r.originMetres - cam);
            if (Core::VoxFound::lodLevelsForBox(lo - glm::vec3(2.0f), lo + glm::vec3(34.0f), glm::vec3(0.0f), lodC,
                                                pv.lodMaxLevel).x >= handoff) {
                ++m_voxFoundSprigChunksHandedOff;
                continue;
            }
        }
        draw.push_back(&r);
        m_voxFoundSprigsDrawn += r.sprigCount;
    }
    const bool prepass = foliagePipeline->voxFoundPrepassReady();   // audit: falls back to one lit pass
    for (int pass : prepass ? std::vector<int>{1, 2} : std::vector<int>{0})
        for (const auto* r : draw)
            foliagePipeline->renderVoxFound(vulkanDevice->getCommandBuffer(currentFrame),
                                            vulkanDevice->getDescriptorSet(currentFrame), m_voxFoundSprigBuffer,
                                            r->sprigCount, r->originMetres,
                                            VkDeviceSize(r->firstSprig) * sizeof(Core::VoxFound::PreviewSprig), lodC,
                                            handoff, pass);
}

// docs/VoxelFoundationPlan.md F2.2: the 1/8 m face preview — faces built by the GPU face builder, drawn by
// voxfound_face.vert + voxel.frag (the static pipeline's state) in the main scene pass. One host-visible
// buffer, re-filled only when the preview's revision moves (a debug view: a frame in flight may see the
// next list for one frame; a regrow waits for the device first).
// ---- docs/VoxelFoundationPlan.md F5.3: loose bodies, one transform each ----------------------------------------------
void RenderCoordinator::releaseVoxFoundBodies() {
    if (!vulkanDevice) return;
    VkDevice dev = vulkanDevice->getDevice();
    if (m_bodyFaceBuffer == VK_NULL_HANDLE && m_bodyPoseBuffer == VK_NULL_HANDLE) return;
    vkDeviceWaitIdle(dev);
    if (renderPipeline) renderPipeline->forgetVoxFoundSets();   // sets keyed on the freed handles (F2.16)
    VkBuffer* bufs[2] = {&m_bodyFaceBuffer, &m_bodyPoseBuffer};
    VkDeviceMemory* mems[2] = {&m_bodyFaceMemory, &m_bodyPoseMemory};
    void** maps[2] = {&m_bodyFaceMapped, &m_bodyPoseMapped};
    for (int i = 0; i < 2; ++i) {
        if (*maps[i]) vkUnmapMemory(dev, *mems[i]);
        if (*bufs[i] != VK_NULL_HANDLE) vkDestroyBuffer(dev, *bufs[i], nullptr);
        if (*mems[i] != VK_NULL_HANDLE) vkFreeMemory(dev, *mems[i], nullptr);
        *bufs[i] = VK_NULL_HANDLE;
        *mems[i] = VK_NULL_HANDLE;
        *maps[i] = nullptr;
    }
    m_bodyFaceCapacity = 0;
    m_bodyFaceRevision = UINT64_MAX;
    for (uint64_t& r : m_bodyFaceSlotRevision) r = UINT64_MAX;
    m_bodyPoseSlot = 0;
    ++m_bodyPoseGeneration;
}

// Once per frame, before the shadow pass: faces (only when the set of bodies changed) and this frame's poses, made
// camera-relative here in double (BodyDraw.h relativePose), so the main pass and the casters read the same numbers.
void RenderCoordinator::prepareVoxFoundBodies() {
    m_bodyFrameReady = false;
    m_voxFoundBodyStats.bodies = m_voxFoundBodyStats.faces = m_voxFoundBodyStats.drawnFaces = 0;
    m_voxFoundBodyStats.castFaces[0] = m_voxFoundBodyStats.castFaces[1] = 0;
    m_voxFoundBodyStats.draws = m_voxFoundBodyStats.castDraws[0] = m_voxFoundBodyStats.castDraws[1] = 0;
    m_voxFoundBodyStats.keptCast[0] = m_voxFoundBodyStats.keptCast[1] = 0;
    const auto* bl = m_voxFoundBodies;
    if (!bl || !bl->shown || bl->faces.empty() || bl->poses.empty() || !vulkanDevice || !camera) return;
    using Core::VoxFound::BodyFace;
    using Core::VoxFound::BodyPose;
    VkDevice dev = vulkanDevice->getDevice();
    const VkMemoryPropertyFlags hv = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    if (bl->faces.size() > m_bodyFaceCapacity || bl->poses.size() > m_bodyPoseSlot) {
        size_t fc = std::max<size_t>(m_bodyFaceCapacity, size_t(1) << 12), pc = std::max<size_t>(m_bodyPoseSlot, 256);
        while (fc < bl->faces.size()) fc *= 2;
        while (pc < bl->poses.size()) pc *= 2;
        releaseVoxFoundBodies();
        vulkanDevice->createBuffer(VkDeviceSize(fc) * sizeof(BodyFace) * MAX_FRAMES_IN_FLIGHT,
                                   VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, hv, m_bodyFaceBuffer, m_bodyFaceMemory);
        vulkanDevice->createBuffer(VkDeviceSize(pc) * sizeof(BodyPose) * MAX_FRAMES_IN_FLIGHT,
                                   VK_BUFFER_USAGE_STORAGE_BUFFER_BIT, hv, m_bodyPoseBuffer, m_bodyPoseMemory);
        if (m_bodyFaceBuffer == VK_NULL_HANDLE || m_bodyPoseBuffer == VK_NULL_HANDLE ||
            vkMapMemory(dev, m_bodyFaceMemory, 0, VK_WHOLE_SIZE, 0, &m_bodyFaceMapped) != VK_SUCCESS ||
            vkMapMemory(dev, m_bodyPoseMemory, 0, VK_WHOLE_SIZE, 0, &m_bodyPoseMapped) != VK_SUCCESS) {
            releaseVoxFoundBodies();
            return;
        }
        m_bodyFaceCapacity = fc;
        m_bodyPoseSlot = pc;
    }
    static_assert(MAX_FRAMES_IN_FLIGHT <= 8, "m_bodyFaceSlotRevision holds 8 slots");
    if (m_bodyFaceSlotRevision[currentFrame] != bl->facesRevision) {
        // F5.5c: this frame's own copy (its last reader, the frame MAX_FRAMES_IN_FLIGHT ago, has finished: the same
        // guarantee the pose slot relies on) -- no device wait
        const auto t0 = std::chrono::steady_clock::now();
        std::memcpy(static_cast<BodyFace*>(m_bodyFaceMapped) + size_t(currentFrame) * m_bodyFaceCapacity,
                    bl->faces.data(), bl->faces.size() * sizeof(BodyFace));
        m_bodyFaceSlotRevision[currentFrame] = bl->facesRevision;
        m_bodyFaceRevision = bl->facesRevision;
        m_voxFoundBodyStats.faceUploadMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        ++m_voxFoundBodyStats.faceUploads;
    }
    const auto t0 = std::chrono::steady_clock::now();
    const glm::dvec3 cam(camera->getPosition());
    BodyPose* dst = static_cast<BodyPose*>(m_bodyPoseMapped) + size_t(currentFrame) * m_bodyPoseSlot;
    m_bodyRel.resize(bl->poses.size());
    for (size_t i = 0; i < bl->poses.size(); ++i) m_bodyRel[i] = Core::VoxFound::relativePose(bl->poses[i], cam);
    std::memcpy(dst, m_bodyRel.data(), m_bodyRel.size() * sizeof(BodyPose));
    m_voxFoundBodyStats.poseMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    m_voxFoundBodyStats.bodies = uint32_t(bl->poses.size());
    m_voxFoundBodyStats.faces = uint32_t(bl->faces.size());
    // F5.5b per-body cull (a cost knob): the main view's runs here; the casters' per cascade in castVoxFoundBodies.
    // Without per-body ranges and sizes matching the poses, nothing is culled (one draw of every face, as F5.3).
    const size_t n = bl->poses.size();
    m_bodyCullOk = bl->cull && bl->first.size() == n && bl->count.size() == n && bl->halfM.size() == n;
    m_voxFoundBodyStats.culled = m_bodyCullOk;
    m_voxFoundBodyStats.cullMs = 0.0;
    m_voxFoundBodyStats.keptMain = 0;
    if (m_bodyCullOk) {
        const auto c0 = std::chrono::steady_clock::now();
        glm::vec4 planes[6];
        const glm::mat4 view = glm::lookAt(glm::vec3(0.0f), camera->getFront(), camera->getUp());   // as the UBO
        Core::VoxFound::clipPlanesZeroToOne(cachedProjectionMatrix * view, glm::vec3(0.0f), planes);
        uint32_t faces = 0;
        m_voxFoundBodyStats.keptMain = bodyRuns(planes, m_bodyMainRuns, &faces);
        m_voxFoundBodyStats.cullMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
    }
    m_bodyFrameReady = true;
}

// F5.5b: the bodies whose grid box at this frame's pose is inside `planes` (camera-relative), as runs of consecutive
// face ranges (bodies' faces are stored body after body). Returns the bodies kept; *faces = the faces in the runs.
uint32_t RenderCoordinator::bodyRuns(const glm::vec4 planes[6], std::vector<BodyRun>& runs, uint32_t* faces) const {
    const auto* bl = m_voxFoundBodies;
    runs.clear();
    uint32_t kept = 0, nf = 0;
    for (size_t i = 0; i < m_bodyRel.size(); ++i) {
        if (bl->count[i] == 0 || !Core::VoxFound::bodyKept(m_bodyRel[i], bl->halfM[i], planes)) continue;
        ++kept;
        nf += bl->count[i];
        if (!runs.empty() && runs.back().first + runs.back().count == bl->first[i]) runs.back().count += bl->count[i];
        else runs.push_back({bl->first[i], bl->count[i]});
    }
    *faces = nf;
    return kept;
}

void RenderCoordinator::renderVoxFoundBodies() {
    if (!m_bodyFrameReady || !renderPipeline || m_voxFoundTexBuffer == VK_NULL_HANDLE) return;
    if (!renderPipeline->ensureVoxFoundBodyPipeline("shaders/voxfound_body.vert.spv")) return;
    VkCommandBuffer cmd = vulkanDevice->getCommandBuffer(currentFrame);
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundBodyPipeline());
    vulkanDevice->bindVertexBuffers(currentFrame);
    vulkanDevice->bindIndexBuffer(currentFrame);
    vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getGraphicsLayout());
    // set 1: the preview's texture table + this frame's pose slot
    renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer, m_bodyPoseBuffer, false,
                                        VkDeviceSize(currentFrame) * m_bodyPoseSlot * sizeof(Core::VoxFound::BodyPose));
    const VkDeviceSize off = VkDeviceSize(currentFrame) * m_bodyFaceCapacity * sizeof(Core::VoxFound::BodyFace);
    vkCmdBindVertexBuffers(cmd, 1, 1, &m_bodyFaceBuffer, &off);   // F5.5c: this frame's face copy
    vulkanDevice->pushConstants(currentFrame, renderPipeline->getGraphicsLayout(), glm::vec3(0.0f),
                                m_voxFoundBodies->mutate ? 1u : 0u, glm::vec3(0.0f), 0.0f);
    if (m_bodyCullOk) {   // F5.5b: one draw per run of kept bodies (firstInstance = the run's first face)
        uint32_t n = 0;
        for (const BodyRun& r : m_bodyMainRuns) {
            vkCmdDrawIndexed(cmd, 36u, r.count, 0, 0, r.first);
            n += r.count;
        }
        m_voxFoundBodyStats.drawnFaces = n;
        m_voxFoundBodyStats.draws = uint32_t(m_bodyMainRuns.size());
        return;
    }
    const uint32_t n = uint32_t(m_voxFoundBodies->faces.size());
    vkCmdDrawIndexed(cmd, 36u, n, 0, 0, 0);
    m_voxFoundBodyStats.drawnFaces = n;
    m_voxFoundBodyStats.draws = 1;
}

void RenderCoordinator::castVoxFoundBodies(VkCommandBuffer cmd, ShadowMap& map, const glm::mat4& lightSpaceMatrix,
                                           int slot) {
    if (!m_bodyFrameReady || !m_voxFoundBodies->castShadows) return;
    VkPipeline p = map.ensureVoxFoundBodyPipeline();
    if (p == VK_NULL_HANDLE) return;
    const VkDescriptorSet set = map.voxFoundBodySet(
        m_bodyPoseBuffer, VkDeviceSize(m_bodyPoseSlot) * sizeof(Core::VoxFound::BodyPose) * MAX_FRAMES_IN_FLIGHT,
        m_bodyPoseGeneration);
    if (set == VK_NULL_HANDLE) return;
    GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "VoxFound Bodies Shadow");
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, p);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, map.getPipelineLayout(), 0, 1, &set, 0, nullptr);
    vulkanDevice->bindVertexBuffers(currentFrame);
    vulkanDevice->bindIndexBuffer(currentFrame);
    const VkDeviceSize off = VkDeviceSize(currentFrame) * m_bodyFaceCapacity * sizeof(Core::VoxFound::BodyFace);
    vkCmdBindVertexBuffers(cmd, 1, 1, &m_bodyFaceBuffer, &off);   // F5.5c: this frame's face copy
    struct {
        glm::mat4 lightSpaceMatrix;
        glm::vec3 chunkBaseOffset;
        uint32_t useChunkDataSsbo;
        uint32_t drawIndexBase;
        uint32_t pad[3];
        uint32_t clear[8];   // S9b: glass shards cast no shadow (voxfound_body_shadow.vert)
    } pc{};
    if (m_voxFoundPreview)
        for (size_t m = 0; m < 256 && m * 6 < m_voxFoundPreview->faceTex.size(); ++m)
            if (m_voxFoundPreview->faceTex[m * 6] & (2u << 16)) pc.clear[m >> 5] |= 1u << (m & 31);
    pc.lightSpaceMatrix = lightSpaceMatrix;
    pc.chunkBaseOffset = glm::vec3(0.0f);
    pc.useChunkDataSsbo = 0u;
    pc.drawIndexBase = uint32_t(size_t(currentFrame) * m_bodyPoseSlot);
    vkCmdPushConstants(cmd, map.getPipelineLayout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);
    if (m_bodyCullOk) {   // F5.5b: the cascade's light frustum (6 planes, camera-relative like the matrix), no distance term
        const auto c0 = std::chrono::steady_clock::now();
        glm::vec4 planes[6];
        Core::VoxFound::clipPlanesZeroToOne(lightSpaceMatrix, glm::vec3(0.0f), planes);
        uint32_t faces = 0;
        m_voxFoundBodyStats.keptCast[slot] = bodyRuns(planes, m_bodyCastRuns, &faces);
        m_voxFoundBodyStats.cullMs += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - c0).count();
        for (const BodyRun& r : m_bodyCastRuns) vkCmdDrawIndexed(cmd, 36u, r.count, 0, 0, r.first);
        m_voxFoundBodyStats.castFaces[slot] = faces;
        m_voxFoundBodyStats.castDraws[slot] = uint32_t(m_bodyCastRuns.size());
        return;
    }
    const uint32_t n = uint32_t(m_voxFoundBodies->faces.size());
    vkCmdDrawIndexed(cmd, 36u, n, 0, 0, 0);
    m_voxFoundBodyStats.castFaces[slot] = n;
    m_voxFoundBodyStats.castDraws[slot] = 1;
}

void RenderCoordinator::renderVoxFoundPreview() {
    m_voxFoundDrawn = 0;
    if (!m_voxFoundPreview || !m_voxFoundPreview->shown || m_voxFoundPreview->faces.empty() || !renderPipeline || !vulkanDevice || !camera) return;
    if (!renderPipeline->ensureVoxFoundPipeline("shaders/voxfound_face.vert.spv")) return;
    const auto& faces = m_voxFoundPreview->faces;
    if (m_voxFoundFacePool) {   // F2.17: recordVoxFoundPoolUpdate filled the device-local buffer this frame
        if (!m_voxFoundFacesDevice || m_voxFoundRevision != m_voxFoundPreview->revision) return;
    } else if (m_voxFoundFacesDevice) {
        releaseVoxFoundBuffer();   // back to today's host-visible buffer (the A/B's off side)
    }
    if (!m_voxFoundFacePool && faces.size() > m_voxFoundCapacity) {
        releaseVoxFoundBuffer();
        size_t cap = 1u << 16;
        while (cap < faces.size()) cap *= 2;
        const VkDeviceSize bytes = VkDeviceSize(cap) * sizeof(Core::VoxFound::PackedFace);
        vulkanDevice->createBuffer(bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   m_voxFoundBuffer, m_voxFoundMemory);
        if (m_voxFoundBuffer == VK_NULL_HANDLE || m_voxFoundMemory == VK_NULL_HANDLE ||
            vkMapMemory(vulkanDevice->getDevice(), m_voxFoundMemory, 0, bytes, 0, &m_voxFoundMapped) != VK_SUCCESS) {
            m_voxFoundMapped = nullptr;
            return;
        }
        m_voxFoundCapacity = cap;
    }
    if (!m_voxFoundMapped && !m_voxFoundFacesDevice) return;
    if (!m_voxFoundFacesDevice && m_voxFoundRevision != m_voxFoundPreview->revision) {
        const auto t0 = std::chrono::steady_clock::now();   // F2.16
        std::memcpy(m_voxFoundMapped, faces.data(), faces.size() * sizeof(Core::VoxFound::PackedFace));
        m_voxFoundRevision = m_voxFoundPreview->revision;
        m_voxFoundUploadMs[0] = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    }
    // F2.5 texture table (Preview.h faceTex): fixed size, made once, re-filled with the faces.
    constexpr VkDeviceSize kTexBytes = Core::VoxFound::kFaceTexWords * sizeof(uint32_t);
    if (m_voxFoundTexBuffer == VK_NULL_HANDLE) {
        vulkanDevice->createBuffer(kTexBytes, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                   VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                                   m_voxFoundTexBuffer, m_voxFoundTexMemory);
        if (m_voxFoundTexBuffer == VK_NULL_HANDLE || m_voxFoundTexMemory == VK_NULL_HANDLE ||
            vkMapMemory(vulkanDevice->getDevice(), m_voxFoundTexMemory, 0, kTexBytes, 0, &m_voxFoundTexMapped) !=
                VK_SUCCESS) {
            m_voxFoundTexMapped = nullptr;
            return;
        }
    }
    if (!m_voxFoundTexMapped) return;
    if (m_voxFoundTexRevision != m_voxFoundPreview->revision) {
        const auto& t = m_voxFoundPreview->faceTex;
        std::memset(m_voxFoundTexMapped, 0, size_t(kTexBytes));
        std::memcpy(m_voxFoundTexMapped, t.data(),
                    std::min(t.size(), Core::VoxFound::kFaceTexWords) * sizeof(uint32_t));
        m_voxFoundTexRevision = m_voxFoundPreview->revision;
    }
    VkCommandBuffer cmd = vulkanDevice->getCommandBuffer(currentFrame);
    // F2.11: the GPU draw-building pass ran this frame -> ONE indirect multidraw over every cluster
    if (m_voxFoundCullRecorded && m_voxFoundCull && m_voxFoundOriginBuffer != VK_NULL_HANDLE &&
        renderPipeline->ensureVoxFoundMdiPipeline("shaders/voxfound_face_mdi.vert.spv")) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundMdiPipeline());
        vulkanDevice->bindVertexBuffers(currentFrame);
        vulkanDevice->bindIndexBuffer(currentFrame);
        vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getGraphicsLayout());
        renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer, m_voxFoundOriginBuffer);
        const VkDeviceSize off = 0;
        vkCmdBindVertexBuffers(cmd, 1, 1, &m_voxFoundBuffer, &off);
        // the camera split into whole metres + the rest (voxfound_face_mdi.vert): camFrac, camInt
        const glm::dvec3 cam(camera->getPosition());
        const glm::dvec3 camInt = glm::floor(cam);
        // F2.14: debugMode carries the LOD on bit + this window's scale code; the level bits come per command
        const uint32_t lodBits = m_voxFoundPreview->lodOn && !m_voxFoundPreview->lodClusters.empty()
                                     ? (1u << 23) | (uint32_t(voxFoundLodCode()) << 24)
                                     : 0u;
        const float tj = voxFoundTjWord();   // F2.18
        vulkanDevice->pushConstants(currentFrame, renderPipeline->getGraphicsLayout(), glm::vec3(camInt - cam), lodBits,
                                    glm::vec3(camInt), tj);
        const uint32_t nAll = m_voxFoundCull->clusterCount(), nSolid = std::min(m_voxFoundMdiSolid, nAll);
        const uint32_t slot = uint32_t(currentFrame);
        if (m_voxFoundCompactRecorded) {   // F2.15f: the appended commands, their origins from the cull pass
            renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer, m_voxFoundCull->drawOrigins(slot));
            if (nSolid)
                vulkanDevice->cmdDrawIndexedIndirectCount(cmd, m_voxFoundCull->compactCommands(slot), 0,
                                                          m_voxFoundCull->counts(slot), 0, nSolid, 20);
            if (nAll > nSolid && renderPipeline->ensureVoxFoundLeafPipelines("shaders/voxfound_leafmass.frag.spv")) {
                vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundLeafMdiPipeline());
                renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer, m_voxFoundCull->drawOrigins(slot), true,
                                                    VkDeviceSize(m_voxFoundCull->leafOriginBase()) * 16);
                vulkanDevice->pushConstants(currentFrame, renderPipeline->getGraphicsLayout(), glm::vec3(camInt - cam),
                                            lodBits, glm::vec3(camInt), tj);
                vulkanDevice->cmdDrawIndexedIndirectCount(cmd, m_voxFoundCull->compactCommands(slot),
                                                          VkDeviceSize(nSolid) * 20,
                                                          m_voxFoundCull->counts(slot), 4, nAll - nSolid, 20);
            }
            m_voxFoundDrawn = 0;
            return;
        }
        if (nSolid) vkCmdDrawIndexedIndirect(cmd, m_voxFoundCull->commands(uint32_t(currentFrame)), 0, nSolid, 20);
        // F2.14f: the leaf mass, its own pipeline (voxfound_leafmass.frag) and origin table
        if (nAll > nSolid && m_voxFoundOriginLeafBuffer != VK_NULL_HANDLE &&
            renderPipeline->ensureVoxFoundLeafPipelines("shaders/voxfound_leafmass.frag.spv")) {
            vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundLeafMdiPipeline());
            renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer, m_voxFoundOriginLeafBuffer, true);
            vulkanDevice->pushConstants(currentFrame, renderPipeline->getGraphicsLayout(), glm::vec3(camInt - cam),
                                        lodBits, glm::vec3(camInt), tj);
            vkCmdDrawIndexedIndirect(cmd, m_voxFoundCull->commands(uint32_t(currentFrame)), VkDeviceSize(nSolid) * 20,
                                     nAll - nSolid, 20);
        }
        m_voxFoundDrawn = 0;   // decided on the device; read back by voxFoundCullStats() (the stats route)
        return;
    }
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundPipeline());
    vulkanDevice->bindVertexBuffers(currentFrame);
    vulkanDevice->bindIndexBuffer(currentFrame);
    vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getGraphicsLayout());
    renderPipeline->bindVoxFoundFaceTex(cmd, m_voxFoundTexBuffer);
    // F2.8: one draw per chunk range, each at its own origin (records are chunk-relative)
    const auto visible = voxFoundVisibleRanges();   // F2.9: per-chunk distance + frustum
    m_voxFoundRangesDrawn = uint32_t(visible.size());
    m_voxFoundRangesCulled = uint32_t(m_voxFoundPreview->ranges().size() - visible.size());
    const auto& pv = *m_voxFoundPreview;
    const bool lodOn = pv.lodOn && !pv.lodFirst.empty() && pv.lodFirst[0].size() == pv.chunks.size();
    m_voxFoundFacesByLevel.assign(size_t(std::max(1, lodOn ? pv.lodMaxLevel + 1 : 1)), 0u);
    const int code = lodOn ? voxFoundLodCode() : 0;
    const float c = Core::VoxFound::lodScaleFromCode(code);
    const glm::dvec3 cam(camera->getPosition());
    struct LeafDraw {   // F2.14f: drawn after every solid range
        glm::dvec3 origin;
        uint32_t first, count, bits;
    };
    std::vector<LeafDraw> leafDraws;
    for (const auto& r : visible) {
        // F2.14: the levels a fragment in this chunk's box may keep (cost bound only; voxel.frag decides per pixel)
        size_t ci = pv.chunks.size();
        if (lodOn)
            for (size_t i = 0; i < pv.chunks.size(); ++i)
                if (pv.chunks[i].chunk == r.chunk) { ci = i; break; }
        glm::ivec2 levels(0, 0);
        if (lodOn && ci < pv.chunks.size()) {
            const glm::vec3 lo(r.originMetres - cam);
            levels = Core::VoxFound::lodLevelsForBox(lo, lo + glm::vec3(32.0f), glm::vec3(0.0f), c, pv.lodMaxLevel);
        }
        for (int k = levels.x; k <= levels.y; ++k) {
            const bool lodRange = lodOn && ci < pv.chunks.size();
            const uint32_t first = lodRange ? pv.lodFirst[size_t(k)][ci] : r.firstFace;
            const uint32_t count = lodRange ? pv.lodCount[size_t(k)][ci] : r.faceCount;
            if (count == 0) continue;
            // F2.14f: the range's leaf mass (its last faces) goes through its own pipeline when the look is on
            uint32_t leaf = 0;
            if (lodRange && pv.lodLeafLook && pv.lodSprigOn && size_t(k) < pv.levels.size() &&
                ci < pv.lodLevelFor(size_t(k)).leafCount.size())
                leaf = std::min(count, pv.lodLevelFor(size_t(k)).leafCount[ci]);
            const uint32_t bits = lodRange ? Core::VoxFound::lodFlagBits(k, pv.lodMaxLevel, code) : 0u;
            if (count > leaf) {
                vulkanDevice->pushConstants(currentFrame, renderPipeline->getGraphicsLayout(),
                                            camera->relativeTo(r.originMetres), bits, glm::vec3(r.originMetres));
                const VkDeviceSize off = VkDeviceSize(first) * sizeof(Core::VoxFound::PackedFace);
                vkCmdBindVertexBuffers(cmd, 1, 1, &m_voxFoundBuffer, &off);
                vulkanDevice->drawIndexed(currentFrame, vulkanDevice->chunkIndexCount(), count - leaf, 0);
            }
            if (leaf) leafDraws.push_back({r.originMetres, first + count - leaf, leaf, bits});
            m_voxFoundDrawn += count;
            m_voxFoundFacesByLevel[size_t(k)] += count;
        }
    }
    // F2.14f: every leaf-mass range AFTER every solid range, as the multidraw orders them (leaf clusters last): where
    // two kept levels' coplanar faces tie in depth the first drawn wins, so the order must not depend on chunk order
    if (!leafDraws.empty() && renderPipeline->ensureVoxFoundLeafPipelines("shaders/voxfound_leafmass.frag.spv")) {
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, renderPipeline->getVoxFoundLeafPipeline());
        for (const LeafDraw& d : leafDraws) {
            vulkanDevice->pushConstants(currentFrame, renderPipeline->getGraphicsLayout(), camera->relativeTo(d.origin),
                                        d.bits, glm::vec3(d.origin));
            const VkDeviceSize off = VkDeviceSize(d.first) * sizeof(Core::VoxFound::PackedFace);
            vkCmdBindVertexBuffers(cmd, 1, 1, &m_voxFoundBuffer, &off);
            vulkanDevice->drawIndexed(currentFrame, vulkanDevice->chunkIndexCount(), d.count, 0);
        }
    }
}

float RenderCoordinator::voxFoundTjWord() const {   // F2.18
    if (m_voxFoundTJunction == 0) return 0.0f;
    if (m_voxFoundTJunction == 1) return -1.0f;
    const float h = vulkanDevice ? float(vulkanDevice->getSwapChainExtent().height) : 900.0f;
    return m_voxFoundTjPx * 2.0f / std::max(h, 1.0f);   // NDC units per y pixel x the margin in pixels
}

float RenderCoordinator::voxFoundFocalPx() const {
    if (!windowManager) return 0.0f;
    return 0.5f * float(windowManager->getHeight()) * std::abs(cachedProjectionMatrix[1][1]);
}

int RenderCoordinator::voxFoundLodCode() const {
    return Core::VoxFound::lodScaleCode(m_voxFoundPreview ? m_voxFoundPreview->lodPxPerVoxel : 1.0f, voxFoundFocalPx());
}

// D1c: light-frustum cull the shadow pass. Default OFF — measured to give NO perf win (the fitted
// shadow volume legitimately contains ~all chunks); kept as an opt-in for future cascade work.
bool RenderCoordinator::s_shadowFrustumCull = false;

// Phase 3 face-direction bucketing: ON by default; /api/debug/face_dir_cull for A/B.
bool RenderCoordinator::s_faceDirCull = true;
bool RenderCoordinator::s_depthPrepass = true;    // P-DP: ON since 2026-09-27 (PerfProgram 16.13)
bool  RenderCoordinator::s_effectTimeFrozen = false;
float RenderCoordinator::s_effectTimeHeldAt = 0.0f;
float RenderCoordinator::s_effectTimeLast = 0.0f;         // P-DP: OFF until its A/B + pixel gates pass
uint32_t RenderCoordinator::s_tierMaskMain = 0x7u;     // I6: all tiers drawn (the normal paths)
uint32_t RenderCoordinator::s_tierMaskShadow = 0x7u;
// C1 (docs/ContinuousLodPlan.md): screen-space correction for the character LOD/cull
// thresholds. ON by default -- it is EXACTLY a no-op at the reference config (1600x900,
// fovY 45) that the 35/80/400 numbers were tuned at, and a correction elsewhere.
bool RenderCoordinator::s_screenSpaceLod = true;
// C2.1 (docs/ContinuousLodPlan.md): one multidraw per arena block for the SHADOW pass, replacing
// one draw per chunk. DEFAULT ON since 2026-08-06: with the 768-byte arena alignment the guard
// stopped firing and the path finally ran with REAL data — measured at the DenseForestPerf
// ground pose (727 resident chunks): shadow pass 11.1 -> 5.1 ms (8 interleaved pairs, every ON
// below every OFF), and pixel-verified below the scene's own noise floor (105 px vs the 120 px
// off-vs-off control, vegetation-off method). The historical "no effect" null was taken at a
// 3.4 ms operating point with nothing to recover. The stride guard (spanIsStrideAddressable)
// still protects the path; live A/B: POST /api/debug/gpu_driven_shadow.
// Evidence: docs/evidence/dense_forest_perf_20260806.txt.
bool RenderCoordinator::s_gpuDrivenShadow = true;
// C5 distance-driven LOD. DEFAULT OFF -- and the reason is arithmetic worth writing down, because
// "turn on LOD to get render distance" is the obvious wrong move here.
//
// This coarsens RESIDENT chunks only, and residency is ChunkManager::loadDistance 256 /
// unloadDistance 352. At the reference config (900 px, fovY 45) a 1-cube cell projects
// 8 px (s_lodTargetPixels) at ~136 units. So its entire working window is ~136-352 units -- a thin
// band, beyond which there are no resident chunks to coarsen. Render distance past 352 is served by
// far terrain and the far-LOD chunk path, NOT by this.
//
// Against that small win sit two real costs: the measured unbounded-fattening defect (see
// s_lodMaxLevel), and a direct conflict with grass -- that 136-352 band is exactly where the
// 320-unit grass radius lives, and renderGrass has to skip coarsened chunks (the coarse surface
// sits above the fine one and buries the blades). Enabling this by default would trade visible
// grass for a face reduction that C5's own A/B could not measure as a speedup.
//
// Keep it as the live A/B toggle it was built as: POST /api/debug/distance_lod.
bool  RenderCoordinator::s_distanceDrivenLod = false;
// C3.3: default ON. This is the tier that carries STRUCTURES and player EDITS past the residency
// radius -- far terrain is generator-only and structurally cannot show a building. Coverage is now
// driven by WorldStorage::getChunksWithLodBlobs() (a handful of rows), not a speculative volume
// scan, so there is no reach cap and the cost is proportional to what actually exists.
bool  RenderCoordinator::s_farLodChunks = true;
int   RenderCoordinator::s_farLodBudgetPerFrame = 4;
bool  RenderCoordinator::s_treePerInstanceLevels = true;
bool  RenderCoordinator::s_structureLodEnabled = true;
bool  RenderCoordinator::s_structureLodCasters = true;
float RenderCoordinator::s_structureLevelDist[5] = {360.0f, 500.0f, 700.0f, 900.0f, 1200.0f};
bool  RenderCoordinator::s_structureLodSkipInvisible = true;
bool  RenderCoordinator::s_proxyMeshMerge = false;   // A/B until gated (PerfProgram 17.2 step 3)
// Tree mesh ladder (level i+1 below entry i; L5 beyond) — runtime-tunable, see the header.
float RenderCoordinator::s_treeMeshLevelDist[4] = {360.0f, 560.0f, 820.0f, 1150.0f};
float RenderCoordinator::s_lodTargetPixels = 8.0f;
// Coarsest level distance LOD may select. Held at 3 (8-cube cells) rather than the ladder's 5,
// because of the MEASURED unbounded-fattening defect (ContinuousLodPlan C5): LodCell::solid() is
// `coverage > 0` and nothing dilutes it up the pyramid, so an ISOLATED thin detail -- a fence rail,
// a lone microcube -- keeps emitting a full cell quad however coarse the cell gets. Level 5 turns
// one microcube into a whole-chunk slab (288x). Level 3 bounds that to 72x on isolated detail while
// still collapsing bulk terrain, which is where the face savings actually are. Raise this only
// after the appearance tier (M2) makes quad size follow fractional coverage.
int   RenderCoordinator::s_lodMaxLevel = 3;
int   RenderCoordinator::s_lodRebuildBudgetPerFrame = 2;
float RenderCoordinator::s_forcedViewScale = 0.0f;  // 0 = derive from the live view
// Shadow draw distance (world units), runtime-tunable via POST /api/debug/shadow.
// 420 (was a hard 160): 160 was chosen for texel density against a 4096² map; the map is
// now 8192², so the reach can grow ~2.6x at ~0.125 u/texel. This is the SINGLE knob that
// trades shadow reach against both texel density AND shadow-pass draw count (the cull
// sphere grows with it), so tune it with FPS in view, not by feel.
float RenderCoordinator::s_shadowDistance = 420.0f;
// Near shadow cascade (docs/NearShadowCascade.md): 40 u at 4096² = 0.0195 u/texel — the
// density where a grass blade's shadow resolves as a blade instead of scatter noise.
bool  RenderCoordinator::s_nearShadowEnabled  = true;
float RenderCoordinator::s_nearShadowDistance = 40.0f;
// Far shadow cascade: the LOD band's shadows (docs/NearShadowCascade.md status block).
// 1600 u = the tree-mesh band end; cadence 4 = the caster pass records every 4th frame
// (a 0.9 u texel a kilometre out cannot show quarter-second staleness).
bool  RenderCoordinator::s_farShadowEnabled  = true;
bool  RenderCoordinator::s_worldShadowsEnabled = true;
float RenderCoordinator::s_farShadowDistance = 1600.0f;
int   RenderCoordinator::s_farShadowCadence  = 4;
bool  RenderCoordinator::s_shadowQuadDraw    = false;   // M5 A/B — OFF until pixel-derived

// Fit one shadow volume to the camera's view frustum, capped at maxShadowDist. Bounding-SPHERE
// fit (rotation-invariant → no shadow-edge shimmer as the camera turns), caster margin +
// caster-back pull so off-screen casters still write depth, world-anchored texel snapping
// (anti-crawl), and the non-finite guard. Extracted verbatim from drawFrame 2026-08-05 so the
// near cascade reuses the identical math — the corner build stays ANALYTICAL (camera basis +
// FOV): unprojecting through inverse(proj*view) went NaN under reverse-Z + infinite far plane
// (the 2026-08-02 no-shadows regression) and must not return.
RenderCoordinator::ShadowFit RenderCoordinator::fitShadowVolume(
    float maxShadowDist, float mapSize, const glm::dvec3& camWorld,
    const glm::vec3& sunDirection) const {
    ShadowFit fit;
    const float kNear = 0.5f;
    float a00 = cachedProjectionMatrix[0][0];
    float a11 = cachedProjectionMatrix[1][1];
    float aspect = (std::abs(a00) > 1e-6f) ? std::abs(a11 / a00) : (16.0f / 9.0f);

    const float fovY = glm::radians(camera->getFovYDegrees());
    const glm::vec3 fwd = camera->getFront();
    const glm::vec3 rgt = camera->getRight();
    const glm::vec3 upv = camera->getUp();
    glm::vec3 corners[8];
    int ci = 0;
    for (int zi = 0; zi < 2; ++zi) {
        const float d = zi ? maxShadowDist : kNear;
        const float halfH = std::tan(fovY * 0.5f) * d;
        const float halfW = halfH * aspect;
        const glm::vec3 c = fwd * d;                 // camera sits at the origin here
        for (int x = 0; x < 2; ++x)
            for (int y = 0; y < 2; ++y)
                corners[ci++] = c + rgt * (x ? halfW : -halfW) + upv * (y ? halfH : -halfH);
    }

    // With the relative view, corners (and center) come out CAMERA-RELATIVE.
    glm::vec3 center(0.0f);
    for (auto& c : corners) center += c;
    center /= 8.0f;
    float radius = 0.0f;
    for (auto& c : corners) radius = std::max(radius, glm::length(c - center));
    // Casters JUST outside the view must still be recorded (edge casters sliced in/out of
    // shadow as the camera moved without this margin).
    const float kCasterMargin = 48.0f;
    radius = std::ceil(radius) + kCasterMargin;

    fit.cullCenterAbs = glm::vec3(glm::dvec3(center) + camWorld);
    fit.cullRadius = radius;

    glm::vec3 lightDir = glm::normalize(sunDirection);
    glm::vec3 up = (std::abs(lightDir.y) > 0.99f) ? glm::vec3(0, 0, 1) : glm::vec3(0, 1, 0);
    // Pull the light back past the sphere so casters between the sun and the frustum still
    // register in the depth map.
    const float kCasterBack = 120.0f;

    // World-anchored texel snapping (anti shadow-crawl): quantize the center's light-space XY
    // to whole map texels in the ABSOLUTE world frame, through doubles so floor() is exact.
    const float texelSize = (2.0f * radius) / std::max(mapSize, 1.0f);
    glm::mat4 lightRot = glm::lookAt(glm::vec3(0.0f), lightDir, up);
    {
        const glm::dmat4 lightRotD(lightRot);
        glm::dvec3 centerAbs = glm::dvec3(center) + camWorld;
        glm::dvec3 centerLS = glm::dvec3(lightRotD * glm::dvec4(centerAbs, 1.0));
        centerLS.x = std::floor(centerLS.x / double(texelSize)) * double(texelSize);
        centerLS.y = std::floor(centerLS.y / double(texelSize)) * double(texelSize);
        centerAbs = glm::dvec3(glm::inverse(lightRotD) * glm::dvec4(centerLS, 1.0));
        center = glm::vec3(centerAbs - camWorld);          // back to camera-relative
        fit.cullCenterAbs = glm::vec3(centerAbs);          // cull stays absolute
    }

    fit.texelWorld = (2.0f * radius) / std::max(mapSize, 1.0f);
    fit.depthRange = 2.0f * radius + 2.0f * kCasterBack;

    glm::vec3 lightPos = center - lightDir * (radius + kCasterBack);
    glm::mat4 lightView = glm::lookAt(lightPos, center, up);
    // orthoRH_ZO → Vulkan [0,1] clip depth, matching the D32 shadow buffer and the [0,1]
    // shadowCoord.z compare. Plain glm::ortho gives OpenGL [-1,1], which half-clips the scene.
    glm::mat4 lightProj = glm::orthoRH_ZO(-radius, radius, -radius, radius,
                                          0.0f, fit.depthRange);
    lightProj[1][1] *= -1;  // Vulkan Y flip
    fit.lightSpaceMatrix = lightProj * lightView;

    // Guard: a non-finite center means the corner math degenerated. NaN propagates into every
    // shadowCoord and NaN compares FALSE, silently skipping shadows — fail loudly instead.
    if (!std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
        !std::isfinite(radius) || radius <= 0.0f) {
        static bool s_warned = false;
        if (!s_warned) {
            s_warned = true;
            LOG_ERROR("Shadow", "Shadow volume fit produced a non-finite center/radius — "
                      "shadows disabled this frame. Check the frustum-corner math against "
                      "the current depth convention (docs: reverse-Z).");
        }
        fit.lightSpaceMatrix = glm::mat4(1.0f);
    }
    return fit;
}

void RenderCoordinator::renderShadowPass(VkCommandBuffer commandBuffer, ShadowMap& map,
                                         const glm::mat4& lightSpaceMatrix,
                                         const glm::vec3& cullCenter, float cullRadius,
                                         int cascade) {

    // NOTE (Phase 3): face-direction bucketing is NOT applicable to the shadow pass.
    // The 36-index draw makes every instance rasterize BOTH windings on its plane, so
    // even toward-light faces write shadow depth — and terrain TOP faces are the
    // primary occluders at high sun. A direction split here measurably shifted
    // shadows (clean A/B pixel diff 0.33% >8/255); the main pass is where the
    // bucketing win lives (single-winding 6-index quads → the skip is exact).

    map.beginRenderPass(commandBuffer);
    if (!s_worldShadowsEnabled) {   // the "shadows" setting off: an empty (fully lit) map, no casters
        map.endRenderPass(commandBuffer);
        return;
    }

    // Cull chunks to the fitted shadow volume (the view-frustum bounding sphere computed in
    // drawFrame). Pad by a chunk radius + caster margin so tall/edge casters aren't dropped.

    // Bind global vertex buffer (binding 0) and index buffer
    // We use bindVertexBuffers to bind the shared vertex buffer to binding 0
    // It also binds the global instance buffer to binding 1, but we'll override that per-chunk
    vulkanDevice->bindVertexBuffers(currentFrame);
    vulkanDevice->bindIndexBuffer(currentFrame);

    // Iterate chunks and draw
    // D1 diagnosis: count chunks/instances actually drawn (vs the frustum-culled main pass's
    // visibleChunkCount) + pipeline stats for the shadow chunk draws. See docs/archive/RenderDensityPlan.md.
    int shadowChunks = 0;
    long long shadowInstances = 0;
    // D1c: light-frustum cull. lightSpaceMatrix is the fitted ortho shadow volume; a chunk whose AABB
    // doesn't intersect it cannot write to the shadow map, so this is a correct (loss-free) tightening
    // of the loose distance sphere. Cuts the 138-chunk draw count → the suspected draw-call floor.
    Utils::Frustum lightFrustum;
    if (s_shadowFrustumCull) lightFrustum.extractFromMatrix(lightSpaceMatrix, Utils::Frustum::ClipConvention::ForwardZeroToOne);
    // C2.1: the shadow pipeline layout now declares set 0 (per-draw chunk origins). Bind it
    // unconditionally -- the legacy path ignores its contents (push-constant flag 0), but a
    // declared set must still be bound.
    if (map.getChunkDataSet(currentFrame) != VK_NULL_HANDLE) {
        VkDescriptorSet set = map.getChunkDataSet(currentFrame);
        vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                                map.getPipelineLayout(), 0, 1, &set, 0, nullptr);
    }

    if (cascade == kCascadeMid)
        gpuProfiler->beginPipelineStats(commandBuffer, GpuProfiler::STATS_SLOT_SHADOW);
    bool chunksDrawnViaMultidraw = false;

    // ---- C2.1 GPU-DRIVEN PATH: one multidraw per arena buffer ----------------------------
    // Chunks sharing an arena VkBuffer are in the same allocator block, so they can be
    // submitted together: bind that buffer once, then issue ONE vkCmdDrawIndexedIndirect whose
    // commands select each chunk's slice via firstInstance. The per-chunk origin comes from the
    // SSBO indexed by gl_DrawIDARB, which is why this needs shaderDrawParameters (C2.0b) and
    // drawIndirectFirstInstance (C2.0). MID cascade only (the near pass's caster set is tiny).
    // (C2.1 GPU-driven multidraw of today's Chunk arena buffers went with D4.)

    // Caster margin beyond the fitted sphere: the MID pass needs generous reach (tall
    // casters far outside the view can still shadow into it); the NEAR pass covers ~40 u
    // and tree-height casters are its tallest concern — a 160 u margin there admitted
    // essentially every resident chunk into a map that clips them all (measured: the
    // dense-meadow near pass cost +5.5 ms, most of it clipped vertex work).
    const float kCasterMargin = (cascade == kCascadeNear) ? 48.0f : 160.0f;
    // FAR cascade: NO chunk casters (2026-08-06). Far-terrain tiles UNDERLAP the resident
    // chunks (their quantized surface sits just below the real one), so tile depth already
    // approximates the terrain that chunks would write — while drawing ~900 chunks made
    // every 4th (cadence) frame's shadow pass spike to ~20 ms (measured: visible judder).
    // The far map's casters are the far field itself: tiles + tree/structure meshes below.
    // (Today's Chunk shadow casters went with D4.)
    (void)chunksDrawnViaMultidraw; (void)kCasterMargin;
    if (cascade == kCascadeMid && !chunksDrawnViaMultidraw) {
        gpuProfiler->endPipelineStats(commandBuffer, GpuProfiler::STATS_SLOT_SHADOW);
        // Stash in members — lastFrameStats is reset AFTER the shadow pass in drawFrame, so
        // copy these into lastFrameStats there (see the visibleChunkCount block).
        m_shadowChunksDrawn = shadowChunks;
        m_shadowMultidrawCalls = 0;   // legacy path issues no indirect calls
        m_shadowInstancesDrawn = shadowInstances;
    } else if (cascade == kCascadeNear) {
        m_nearShadowChunksDrawn = shadowChunks;
        m_nearShadowInstancesDrawn = shadowInstances;
    }

    // F2.4 (docs/VoxelFoundationPlan.md §4.6 item 6): the 1/8 m face preview casts into the mid and near
    // cascades like chunks do (not far: chunks don't either). Same pipeline layout + state as the chunk casters,
    // 36-index both-windings draw (M5). Uses the buffer the main pass uploaded (a debug view: the very first frame
    // after a change casts the previous list).
    // F5.3: loose bodies cast into the mid and near cascades like the preview's faces (no per-body light cull yet)
    if (cascade != kCascadeFar) castVoxFoundBodies(commandBuffer, map, lightSpaceMatrix, cascade == kCascadeNear ? 1 : 0);
    if (cascade != kCascadeFar) m_voxFoundShadowFaces[cascade == kCascadeNear ? 1 : 0] = 0;
    if (cascade == kCascadeMid) m_voxFoundShadowSprigs = 0;
    if (cascade != kCascadeFar && m_voxFoundPreview && m_voxFoundPreview->shown && m_voxFoundPreview->castFaces &&
        m_voxFoundBuffer != VK_NULL_HANDLE && (m_voxFoundMapped || m_voxFoundFacesDevice) &&
        m_voxFoundRevision == m_voxFoundPreview->revision && !m_voxFoundPreview->faces.empty() && camera) {
        VkPipeline vp = map.ensureVoxFoundPipeline();
        if (vp != VK_NULL_HANDLE) {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), commandBuffer, "VoxFound Shadow");
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, vp);
            if (map.getChunkDataSet(currentFrame) != VK_NULL_HANDLE) {
                VkDescriptorSet set = map.getChunkDataSet(currentFrame);
                vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, map.getPipelineLayout(), 0, 1,
                                        &set, 0, nullptr);
            }
            vulkanDevice->bindVertexBuffers(currentFrame);
            vulkanDevice->bindIndexBuffer(currentFrame);
            struct {
                glm::mat4 lightSpaceMatrix;
                glm::vec3 chunkBaseOffset;
                uint32_t useChunkDataSsbo;
                uint32_t drawIndexBase;
                uint32_t pad[3];
                uint32_t clear[8];   // S5: the palette's transparent materials (the face table's flag), cast no shadow
            } pc{};
            static_assert(sizeof(pc) == 128, "voxfound_face_shadow.vert push constants");
            pc.lightSpaceMatrix = lightSpaceMatrix;
            pc.useChunkDataSsbo = 0u;
            pc.drawIndexBase = 0u;
            for (size_t m = 0; m < 256 && m * 6 < m_voxFoundPreview->faceTex.size(); ++m)
                if (m_voxFoundPreview->faceTex[m * 6] & (2u << 16)) pc.clear[m >> 5] |= 1u << (m & 31);
            uint32_t cast = 0;
            const int ci = cascade == kCascadeNear ? 1 : 0;
            // F2.12 (§4.6 item 6): today's per-chunk caster test + the light frustum (reach = fitted radius + the
            // cascade's caster margin, as the chunk loop above)
            const float reach = cullRadius + ((cascade == kCascadeNear) ? 48.0f : 160.0f);
            const auto casters = voxFoundCasterRanges(lightSpaceMatrix, cullCenter, reach, 0.0f);
            m_voxFoundShadowRanges[ci] = uint32_t(casters.size());
            VkDescriptorSet originSet = VK_NULL_HANDLE;
            if (m_voxFoundShadowCullRecorded[ci] && m_voxFoundShadowCullGpu && m_voxFoundShadowOriginBuffer != VK_NULL_HANDLE)
                originSet = map.voxFoundOriginSet(m_voxFoundShadowOriginBuffer, m_voxFoundShadowOriginBytes,
                                                m_voxFoundShadowCullRevision);
            // F2.14 (§4.6 item 7): coarse casters. Each caster fragment keeps the level the CAMERA sees it at (the
            // main view's test at the caster's own position), floored by the light's view: a level the shadow map
            // cannot tell from 1/8 m (lodTexelFloor of this cascade's texel). Per-chunk draws, one level per draw;
            // the per-cluster shadow multidraw is not LOD'd (it falls back to this path while lodCasters is on).
            const auto& pv = *m_voxFoundPreview;
            const bool lodCast = pv.lodOn && pv.lodCasters && !pv.lodFirst.empty() &&
                                 pv.lodFirst[0].size() == pv.chunks.size();
            VkPipeline lp = lodCast ? map.ensureVoxFoundLodPipeline() : VK_NULL_HANDLE;
            for (auto& n : m_voxFoundShadowFacesByLevel[ci]) n = 0;
            if (lp != VK_NULL_HANDLE) {
                const int code = voxFoundLodCode();
                const float c = Core::VoxFound::lodScaleFromCode(code);
                ShadowMap::VoxFoundLodShadowPC lpc{};
                lpc.lightSpaceMatrix = lightSpaceMatrix;
                lpc.lodBits = Core::VoxFound::lodFlagBits(0, pv.lodMaxLevel, code);
                std::memcpy(lpc.clear, pc.clear, sizeof(lpc.clear));   // S9: the same clear set as the plain casters
                lpc.lodFloor = Core::VoxFound::lodTexelFloor(2.0f * cullRadius / float(std::max(1u, map.getWidth())));
                m_voxFoundShadowFloor[ci] = lpc.lodFloor;
                const glm::dvec3 cam(camera->getPosition());
                // A chunk whose box allows ONE level keeps it at every fragment (every fragment keeps some level --
                // LodCasterIsNeverCoarserThanTheSurfaceItShadows), so it needs no per-fragment test: it is drawn first
                // with the plain caster pipeline (no discard, early depth on). Only band chunks pay for the test.
                struct Item { const Core::VoxFound::PreviewChunk* r; size_t chi; glm::ivec2 levels; };
                std::vector<Item> items;
                items.reserve(casters.size());
                for (const auto& r : casters) {
                    size_t chi = pv.chunks.size();
                    for (size_t i = 0; i < pv.chunks.size(); ++i)
                        if (pv.chunks[i].chunk == r.chunk) { chi = i; break; }
                    if (chi == pv.chunks.size()) continue;
                    const glm::vec3 lo(r.originMetres - cam);
                    items.push_back({&r, chi, Core::VoxFound::lodLevelsForBox(lo, lo + glm::vec3(32.0f), glm::vec3(0.0f),
                                                                              c - Core::VoxFound::kLodCasterLag,
                                                                              pv.lodMaxLevel, lpc.lodFloor)});
                }
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, vp);
                if (map.getChunkDataSet(currentFrame) != VK_NULL_HANDLE) {
                    VkDescriptorSet set = map.getChunkDataSet(currentFrame);
                    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, map.getPipelineLayout(), 0, 1,
                                            &set, 0, nullptr);
                }
                for (const auto& it : items) {
                    if (it.levels.x != it.levels.y) continue;
                    const int k = it.levels.x;
                    const uint32_t count = pv.lodCount[size_t(k)][it.chi];
                    if (count == 0) continue;
                    const VkDeviceSize off = VkDeviceSize(pv.lodFirst[size_t(k)][it.chi]) * sizeof(Core::VoxFound::PackedFace);
                    vkCmdBindVertexBuffers(commandBuffer, 1, 1, &m_voxFoundBuffer, &off);
                    pc.chunkBaseOffset = camera->relativeTo(it.r->originMetres);
                    vkCmdPushConstants(commandBuffer, map.getPipelineLayout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);
                    vkCmdDrawIndexed(commandBuffer, 36u, count, 0, 0, 0);
                    cast += count;
                    if (k < 8) m_voxFoundShadowFacesByLevel[ci][size_t(k)] += count;
                }
                vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, lp);
                if (map.getChunkDataSet(currentFrame) != VK_NULL_HANDLE) {
                    VkDescriptorSet set = map.getChunkDataSet(currentFrame);
                    vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, map.getVoxFoundLodLayout(),
                                            0, 1, &set, 0, nullptr);
                }
                for (const auto& it : items) {
                    if (it.levels.x == it.levels.y) continue;
                    const auto& r = *it.r;
                    const size_t chi = it.chi;
                    const glm::ivec2 levels = it.levels;
                    for (int k = levels.x; k <= levels.y; ++k) {
                        const uint32_t count = pv.lodCount[size_t(k)][chi];
                        if (count == 0) continue;
                        const VkDeviceSize off = VkDeviceSize(pv.lodFirst[size_t(k)][chi]) * sizeof(Core::VoxFound::PackedFace);
                        vkCmdBindVertexBuffers(commandBuffer, 1, 1, &m_voxFoundBuffer, &off);
                        lpc.chunkBaseOffset = camera->relativeTo(r.originMetres);
                        lpc.level = uint32_t(k);
                        vkCmdPushConstants(commandBuffer, map.getVoxFoundLodLayout(),
                                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(lpc), &lpc);
                        vkCmdDrawIndexed(commandBuffer, 36u, count, 0, 0, 0);
                        cast += count;
                        if (k < 8) m_voxFoundShadowFacesByLevel[ci][size_t(k)] += count;
                    }
                }
            } else if (originSet != VK_NULL_HANDLE) {
                // F2.12: per-cluster light-frustum cull (recorded before the pass) + ONE indirect multidraw
                vkCmdBindDescriptorSets(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, map.getPipelineLayout(), 0, 1,
                                        &originSet, 0, nullptr);
                const VkDeviceSize off = 0;
                vkCmdBindVertexBuffers(commandBuffer, 1, 1, &m_voxFoundBuffer, &off);
                pc.chunkBaseOffset = glm::vec3(m_voxFoundPreview->anchorMetres - glm::dvec3(camera->getPosition()));
                pc.useChunkDataSsbo = 1u;
                vkCmdPushConstants(commandBuffer, map.getPipelineLayout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);
                vkCmdDrawIndexedIndirect(commandBuffer,
                                         m_voxFoundShadowCullGpu->commands(uint32_t(currentFrame) * 2u + uint32_t(ci)),
                                         0, m_voxFoundShadowCullGpu->clusterCount(), 20);
                cast = 0;   // decided on the device; read back by voxFoundShadowCullStats()
            } else {
                for (const auto& r : casters) {   // F2.8: per chunk range
                    if (r.faceCount == 0) continue;
                    const VkDeviceSize off = VkDeviceSize(r.firstFace) * sizeof(Core::VoxFound::PackedFace);
                    vkCmdBindVertexBuffers(commandBuffer, 1, 1, &m_voxFoundBuffer, &off);
                    pc.chunkBaseOffset = camera->relativeTo(r.originMetres);
                    vkCmdPushConstants(commandBuffer, map.getPipelineLayout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(pc), &pc);
                    vkCmdDrawIndexed(commandBuffer, 36u, r.faceCount, 0, 0, 0);
                    cast += r.faceCount;
                }
            }
            m_voxFoundShadowFaces[ci] = cast;
        }
    }

    // -------------------------------------------------------------------------
    // Character shadow pass (AnimatedVoxelCharacter / NPC ragdolls)
    // -------------------------------------------------------------------------
    if (cascade != kCascadeFar &&
        map.getCharacterShadowPipeline() != VK_NULL_HANDLE && !m_charBatches.empty()
        && m_shadowCharactersEnabled) {
        // Batches + the instance upload come from buildCharacterFrameData(), which ran
        // once before this pass. This used to re-walk every character in the world and
        // re-upload a byte-identical buffer. Draw only the light-frustum subset — note
        // that is NOT the camera subset: an off-screen character can cast into view.
        GPU_PROFILE_SCOPE(gpuProfiler.get(), commandBuffer, "Character Shadows");
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS,
                          map.getCharacterShadowPipeline());
        vulkanDevice->bindCharacterInstanceBuffer(commandBuffer);

        struct CharShadowPC { glm::mat4 model; glm::mat4 lightSpaceMatrix; } charPC;
        charPC.lightSpaceMatrix = lightSpaceMatrix;
        for (const auto& batch : m_charBatches) {
            if (batch.charIndex < 0 || !m_charVisibleShadow[batch.charIndex]) continue;
            charPC.model = batch.model;
            vkCmdPushConstants(commandBuffer, map.getCharacterShadowLayout(),
                               VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(charPC), &charPC);
            vkCmdDraw(commandBuffer, 36, batch.instanceCount, 0, batch.firstInstance);
        }
    }

    // -------------------------------------------------------------------------
    // Kinematic voxel shadow pass (doors, rotating platforms, etc.)
    // -------------------------------------------------------------------------
    if (cascade != kCascadeFar &&
        map.getKinematicShadowPipeline() != VK_NULL_HANDLE &&
        kinematicPipeline && m_kinematicObjects &&
        !m_kinematicObjects->getObjects().empty())
    {
        VkBuffer kinBuf = kinematicPipeline->getInstanceBuffer();
        if (kinBuf != VK_NULL_HANDLE) {
            vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, map.getKinematicShadowPipeline());

            struct KinShadowPC { glm::mat4 modelMatrix; glm::mat4 lightSpaceMatrix; } kinPC;
            kinPC.lightSpaceMatrix = lightSpaceMatrix;
            for (const auto& [id, range] : kinematicPipeline->getObjectRanges()) {
                auto it = m_kinematicObjects->getObjects().find(id);
                if (it == m_kinematicObjects->getObjects().end() || !it->second.visible) continue;
                if (it->second.multiplyBlend) continue;   // multiply decals darken a surface; they cast nothing
                // Light-frustum cull (2026-08-07): built once per frame in
                // buildKinematicVisibility.
                if (!m_kinVisibleShadow.count(id)) continue;
                kinPC.modelMatrix = it->second.currentTransform;
                // camera-relative: translation column -> (world - camera), double subtract
                kinPC.modelMatrix[3] = glm::vec4(
                    glm::vec3(glm::dvec3(glm::vec3(kinPC.modelMatrix[3])) - glm::dvec3(camera->getPosition())), 1.0f);
                vkCmdPushConstants(commandBuffer, map.getKinematicShadowLayout(),
                                   VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(kinPC), &kinPC);
                VkDeviceSize offset = range.startFace * sizeof(Core::KinematicFaceData);
                vkCmdBindVertexBuffers(commandBuffer, 0, 1, &kinBuf, &offset);
                vkCmdDraw(commandBuffer, 6, range.faceCount, 0, 0);
            }
        }
    }

    // -------------------------------------------------------------------------
    // Dynamic GPU particle shadow pass
    // -------------------------------------------------------------------------
    if (cascade != kCascadeFar &&
        map.getDynamicShadowPipeline() != VK_NULL_HANDLE &&
        m_gpuParticles && m_gpuParticles->isInitialized() && m_gpuParticles->getActiveParticleCount() > 0)
    {
        vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, map.getDynamicShadowPipeline());
        // camera-relative: shader subtracts cameraWorld from the absolute GPU-buffer positions
        struct DynShadowPC { glm::mat4 lightSpaceMatrix; glm::vec4 cameraWorld; } dynPC;
        dynPC.lightSpaceMatrix = lightSpaceMatrix;
        dynPC.cameraWorld = glm::vec4(camera->getPosition(), 0.0f);
        vkCmdPushConstants(commandBuffer, map.getDynamicShadowLayout(),
                           VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(dynPC), &dynPC);
        // Binding 0: vertex ID buffer (shared), binding 1: GPU face buffer
        vulkanDevice->bindVertexBuffers(currentFrame);
        VkBuffer faceBuffer = m_gpuParticles->getFaceBuffer();
        VkDeviceSize faceOffset = 0;
        vkCmdBindVertexBuffers(commandBuffer, 1, 1, &faceBuffer, &faceOffset);
        vkCmdDrawIndirect(commandBuffer, m_gpuParticles->getIndirectDrawBuffer(), 0, 1, 16);
    }

    // -------------------------------------------------------------------------
    // Foliage leaf-card shadow pass — dappled canopy shadows (same cutout masks as the visible
    // cards; the vert projects with ubo.lightSpaceMatrix, which drawFrame updates every frame).
    // Same shadow-sphere culling as the static chunks above.
    // -------------------------------------------------------------------------
    if (cascade == kCascadeMid && foliagePipeline && foliagePipeline->params().enabled && chunkManager) {
      if (!m_hideWorld) {   // F2.8 A/B: today's world hidden (the preview's sprigs below still cast)
        // MID cascade only: foliage_shadow.vert projects with ubo.lightSpaceMatrix (the mid
        // matrix). Near receivers still get canopy shadows because they take
        // min(nearFactor, midFactor) — a mid-only caster can never vanish up close.
        // Shadow casters clip to the SAME foliage radius as the visible pass (a card
        // that is distance-culled from view shouldn't cast either), on top of the
        // shadow-sphere cull.
        const glm::vec3 camPos = camera ? camera->getPosition() : cullCenter;
        const float folRadius = foliagePipeline->params().radius + 27.8f;
        const float folRadiusSq = folRadius * folRadius;
        std::vector<FoliageRenderPipeline::ChunkDraw> foliageDraws;
        (void)camPos; (void)folRadiusSq;   // today's Chunk leaf cards (none since D4)
        m_shadowFoliageChunks = int(foliageDraws.size());
        foliagePipeline->renderShadow(commandBuffer,
                                      vulkanDevice->getDescriptorSet(currentFrame), foliageDraws);
      }
        // F2.4: the 1/8 m preview's sprigs cast canopy shadows exactly like today's cards (same cascade).
        if (m_voxFoundPreview && m_voxFoundPreview->shown && m_voxFoundPreview->castSprigs && m_voxFoundSprigBuffer != VK_NULL_HANDLE &&
            m_voxFoundSprigRevision == m_voxFoundPreview->revision && !m_voxFoundPreview->sprigs.empty()) {
            // F2.12: today's card caster rule (fitted radius + 160, and the foliage radius from the camera, as the
            // card loop above) + the light frustum; the box grows 2 m because cards overhang their chunk.
            std::vector<Core::VoxFound::PreviewChunk> sprigCasters;
            if (m_voxFoundShadowCull && camera) {
                const float folRadius = foliagePipeline->params().radius + 27.8f;
                const glm::vec3 camPos = camera->getPosition();
                for (const auto& r : voxFoundCasterRanges(lightSpaceMatrix, cullCenter, cullRadius + 160.0f, 2.0f)) {
                    const glm::vec3 ctr = glm::vec3(r.originMetres) + glm::vec3(16.0f);
                    if (glm::dot(ctr - camPos, ctr - camPos) > folRadius * folRadius) continue;
                    sprigCasters.push_back(r);
                }
            } else {
                sprigCasters = m_voxFoundPreview->ranges();
            }
            for (const auto& r : sprigCasters) {   // F2.8: per chunk range
                if (r.sprigCount == 0) continue;
                foliagePipeline->renderShadowVoxFound(commandBuffer, vulkanDevice->getDescriptorSet(currentFrame),
                                                      m_voxFoundSprigBuffer, r.sprigCount, r.originMetres,
                                                      VkDeviceSize(r.firstSprig) *
                                                          sizeof(Core::VoxFound::PreviewSprig));
                m_voxFoundShadowSprigs += r.sprigCount;
            }
        }
    }

    // -------------------------------------------------------------------------
    // Grass blade shadow pass — grass darkens the ground it stands on. Clipped to the SAME
    // grass radius as the visible pass (a blade culled from view must not cast either) and
    // driven by the SAME per-chunk density LOD, so shadows track the blades exactly.
    // -------------------------------------------------------------------------
    // Merge miss 6b: no `!m_hideWorld` here. F2.8 added it to keep a hidden today's world from casting; F7.29 then put
    // the switched world's casters inside this block under `if (m_hideWorld)`, so they never ran (no grass shadow).
    if (cascade == kCascadeNear && grassPipeline && grassPipeline->params().enabled && chunkManager) {
        // NEAR cascade ONLY (docs/NearShadowCascade.md): a blade's 0.080 u shadow proxy is
        // 0.71 of a mid-map texel — sub-texel casters rasterize sporadically and the result
        // was a random scatter of blobs changing 40.1% of the view (strictly worse than
        // casting nothing). In the near map the same proxy spans 4.1 texels and resolves.
        // grass_shadow.vert projects with ubo.lightSpaceMatrixNear to match.
        const glm::vec3 camPos = camera ? camera->getPosition() : cullCenter;
        // Blades are ~1 u tall: a chunk outside the near volume by more than a few units
        // cannot write a single blade texel — drawing it is pure clipped vertex work. In a
        // 0.95-density meadow the old full-grass-radius cull cost ~5 ms of the near pass.
        const float grassRadius =
            std::min(grassPipeline->params().radius, cullRadius + 8.0f);
        const float grassRadiusSq = grassRadius * grassRadius;
        std::vector<GrassRenderPipeline::ChunkDraw> grassDraws;
        if (m_hideWorld)   // F7.29: the switched world's grass casts too
            for (const auto& g : m_vfGrass) {
                const glm::vec3 c = glm::vec3(g.origin) + glm::vec3(16.0f);
                if (glm::length(c - cullCenter) > cullRadius + 8.0f) continue;
                const float dSq = glm::dot(c - camPos, c - camPos);
                if (dSq > grassRadiusSq) continue;
                grassDraws.push_back({m_vfGrassBuffer, g.count, glm::vec3(g.origin),
                                      VkDeviceSize(g.first) * sizeof(GrassInstanceData), std::sqrt(dSq)});
            }
        m_shadowGrassChunks = int(grassDraws.size());
        grassPipeline->renderShadow(commandBuffer,
                                    vulkanDevice->getDescriptorSet(currentFrame), grassDraws);
    }

    // -------------------------------------------------------------------------
    // FAR cascade: the LOD band's own content casts — far terrain tiles + far-tree/structure
    // LOD meshes (last frame's assembled lists; 1 frame of staleness is sub-texel out there).
    // Their shadow verts project with ubo.lightSpaceMatrixFar.
    // -------------------------------------------------------------------------
    if (cascade == kCascadeFar) {
        m_farShadowChunksDrawn = shadowChunks;
        m_farShadowTileCasters = int(m_cachedFarTileDraws.size());
        m_farShadowTreeCasters = int(m_cachedTreeMeshDraws.size());
        if (farTerrainPipeline)
            farTerrainPipeline->renderShadow(commandBuffer,
                                             vulkanDevice->getDescriptorSet(currentFrame),
                                             m_cachedFarTileDraws);
        if (treeLodPipeline)
            treeLodPipeline->renderShadow(commandBuffer,
                                          vulkanDevice->getDescriptorSet(currentFrame),
                                          m_cachedTreeMeshDraws);
    }

    map.endRenderPass(commandBuffer);
}


// C5 (docs/ContinuousLodPlan.md) — DISTANCE-DRIVEN LOD: the join between C1's metric and C4's cut.
//
// For each chunk, ask LodService what cell size still earns its pixels at that chunk's distance,
// then re-mesh chunks whose level changed -- at most s_lodRebuildBudgetPerFrame per frame,
// because a full re-mesh is ~40-50 ms (RenderOptimization.md) and doing them unbounded would turn
// camera motion into a stutter storm.
//
// Hysteresis: a chunk only changes level when the metric disagrees by a FULL level. Without it a
// chunk hovering on a boundary re-meshes every frame, which costs far more than the LOD saves.
int RenderCoordinator::updateChunkLod() {
    // Distance-driven LOD of today's Chunk meshes went with D4.
    m_lodRebuiltLastFrame = 0;
    return 0;
}


// --- C3.3: the far-chunk draw path --------------------------------------------------------
// A chunk beyond the residency radius is served from its persisted pyramid instead of being
// loaded. It costs its coarse face buffer (~18.7 KB at lod 2, measured) rather than the
// ~1.28 MB a resident chunk costs, which is what breaks the R^2 wall.

size_t RenderCoordinator::farLodInstanceCount() const {
    return 0;   // the C3.3 far-chunk pyramid draw went with D4
}

int RenderCoordinator::updateFarLodChunks() {
    return 0;   // C3.3 (today's persisted pyramid / evicted-LOD cache over Chunks) went with D4
}

void RenderCoordinator::drawFarLodChunks(uint32_t currentFrame) {
    (void)currentFrame;   // C3.3 went with D4
}

void RenderCoordinator::drawFrame() {
    // I7 (docs/PerfProgram2026-09.md): CPU scopes for this frame. The guard closes every open
    // scope and commits the frame on EVERY exit path (minimised window, failed acquire/submit).
    m_cpuTiming.beginFrame();
    m_cpuTiming.push("drawFrame");
    struct CpuFrameGuard {
        RenderCoordinator* rc;
        ~CpuFrameGuard() { rc->m_cpuTiming.endFrame(++rc->m_cpuFrameSerial); }
    } cpuFrameGuard{this};

    // C1 (docs/ContinuousLodPlan.md): refresh the shared screen-space LOD scale ONCE, before
    // any consumer runs. It previously lived in buildCharacterFrameData, which runs after
    // renderGrass/renderFoliage in the scene pass — those would have read a one-frame-stale
    // scale (and the default 1.0 on frame 0). Exactly 1.0 at the reference config either way.
    m_cpuTiming.push("LOD Update");
    if (vulkanDevice) {
        // Pass the camera's REAL vertical FOV rather than letting it default to the reference
        // constant — otherwise the correction is resolution-only and silently stops tracking
        // FOV the moment it becomes configurable.
        updateLodView(static_cast<float>(vulkanDevice->getSwapChainExtent().height),
                      camera ? camera->getFovYDegrees() : Camera::kFovYDegrees);
    }

    // C5: pick each chunk's LOD level from the shared metric before culling/drawing.
    updateChunkLod();
    updateFarLodChunks();   // C3.3: serve non-resident chunks from the persisted pyramid
    m_cpuTiming.pop();   // LOD Update

    // Skip rendering when window is minimized (0x0 extent is invalid in Vulkan)
    if (windowManager->getWidth() == 0 || windowManager->getHeight() == 0) {
        // audit 2026-12-08: no fence wait runs while minimized, so buffers retired by update ticks would pile up --
        // free them here (a device wait costs nothing visible while the window is minimized)
        if (!m_retiredBuffers.empty() && vulkanDevice) {
            vkDeviceWaitIdle(vulkanDevice->getDevice());
            reapRetiredBuffers(true);
        }
        return;
    }

    // Flush dirty chunk meshes BEFORE drawing. Voxels placed after world-gen
    // (structures, scene loads, edits) only mark chunks dirty — without this
    // rebuild they never become faces. The editor also calls updateDirtyChunks
    // in its update loop (harmless O(0) duplicate); standalone games rely on
    // THIS call — MazeRunner's walls were invisible because nothing flushed
    // the dirty list outside the editor.
    if (chunkManager) {
        // Budgeted so a large dirty backlog (async world-gen/fill finalize) spreads
        // over frames instead of stalling for seconds — standalones flush here.
        // Default 6 ms; a host raises it while a loading screen hides the frame time (G-181:
        // the settle hold meshed one chunk per ~70 ms frame, 30 scene chunks = 2-2.6 s).
        const double kDirtyChunkBudgetMs = m_dirtyChunkBudgetMs;
        // M3-REDESIGN ORDERING: the occupancy must be current BEFORE meshing, because the sky
        // bake traces against it — a chunk meshed before its own geometry reached the pool would
        // bake as if the world were empty and read fully sky-lit indoors. Occupancy comes from the
        // physics grid, which is populated at chunk LOAD and does not depend on meshing, so this
        // ordering is safe in the other direction.
        {
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Light Occupancy");
            updateLightOccupancy();
        }
        (void)kDirtyChunkBudgetMs;   // the dirty-Chunk re-mesh flush went with D4
    }

    // Check if we need to recreate swapchain due to window resize
    if (vulkanDevice->getFramebufferResized() || windowManager->wasResized()) {
        LOG_INFO("RenderCoordinator", "Resize detected! VulkanFlag: {}, WindowFlag: {}", 
            vulkanDevice->getFramebufferResized(), windowManager->wasResized());
            
        // IMPORTANT: recreate swapchain FIRST — it calls vkDeviceWaitIdle internally,
        // ensuring all in-flight command buffers finish before we destroy any resources.
        if (!vulkanDevice->recreateSwapChain(windowManager->getWidth(), windowManager->getHeight(), postProcessor->getPostProcessRenderPass())) {
            LOG_INFO("RenderCoordinator", "recreateSwapChain returned false (minimized?)");
            return; // Try again next frame
        }

        // Now safe to resize PostProcessor and recreate pipelines (GPU is idle)
        postProcessor->resize(windowManager->getWidth(), windowManager->getHeight());
        renderPipeline->createGraphicsPipeline();
        renderPipeline->createDebugGraphicsPipeline();
        renderPipeline->createDebugLinePipeline();
        renderPipeline->createCharacterPipeline();
        renderPipeline->createOITPipeline(postProcessor->getOITRenderPass());
        renderPipeline->createSkyPipeline(postProcessor->getSceneRenderPass());
        renderPipeline->createMirrorPipeline(postProcessor->getSceneRenderPass());
        renderPipeline->createReflectionScenePipeline(postProcessor->getSceneRenderPass());
        renderPipeline->updateMirrorReflectionDescriptor(
            postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());
        if (waterPipeline) waterPipeline->setReflectionTexture(
            postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());
        // WaterSystemV3 Phase 1: the refraction image and the scene depth image are both recreated
        // by postProcessor->resize(), so water's set-1 descriptors must be re-pointed or it samples
        // freed views. Also rebuild the water pipelines: their viewport/scissor are static state
        // baked from the old extent (the water render pass itself is size-independent and survives).
        if (waterPipeline) {
            waterPipeline->recreatePipeline(postProcessor->getWaterRenderPass(),
                                            vulkanDevice->getSwapChainExtent());
            waterPipeline->setSceneTextures(
                postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(),
                postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());
        }
        if (waterSurfacePipeline) {
            waterSurfacePipeline->recreatePipeline(postProcessor->getWaterRenderPass(), vulkanDevice->getSwapChainExtent());
            waterSurfacePipeline->setSceneTextures(postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(), postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());
        }
        dynamicRenderPipeline->createGraphicsPipelineForDynamicSubcubes();

        windowManager->acknowledgeResize();
        projectionMatrixNeedsUpdate = true;
        return; // Skip this frame — render cleanly on the next one
    }

    // Wait for previous frame
    {
        CPU_PROFILE_SCOPE(&m_cpuTiming, "Fence Wait");   // time the CPU spends waiting on the GPU
        vulkanDevice->waitForFence(currentFrame);
    }
    // The GPU is now done with this slot's occupancy copy (its last reader was the frame that
    // signalled this fence), so it is safe to rewrite it with the latest pack. The OTHER slot may
    // still be in flight and is left alone until its own fence.
    if (m_lightOccupancy) m_lightOccupancy->uploadToSlot(static_cast<uint32_t>(currentFrame));
    reapRetiredBuffers(false);   // phase 4 budget: buffers replaced at runtime, once no frame in flight reads them

    // Acquire next image (don't reset fence yet — if acquire fails, the still-signaled
    // fence lets the next frame's waitForFence pass instead of deadlocking)
    uint32_t imageIndex;
    m_cpuTiming.push("Acquire");
    VkResult result = vulkanDevice->acquireNextImage(currentFrame, &imageIndex);
    m_cpuTiming.pop();
    m_cpuTiming.push("Frame Setup");   // everything between acquire and command recording
    
    if (result == VK_ERROR_OUT_OF_DATE_KHR) {
        // Swapchain is out of date — recreate FIRST (calls vkDeviceWaitIdle)
        if (!vulkanDevice->recreateSwapChain(windowManager->getWidth(), windowManager->getHeight(), postProcessor->getPostProcessRenderPass())) {
            return; // Try again next frame
        }

        // Then resize PostProcessor and recreate pipelines (GPU is idle)
        postProcessor->resize(windowManager->getWidth(), windowManager->getHeight());
        renderPipeline->createGraphicsPipeline();
        renderPipeline->createDebugGraphicsPipeline();
        renderPipeline->createDebugLinePipeline();
        renderPipeline->createCharacterPipeline();
        renderPipeline->createOITPipeline(postProcessor->getOITRenderPass());
        renderPipeline->createSkyPipeline(postProcessor->getSceneRenderPass());
        renderPipeline->createMirrorPipeline(postProcessor->getSceneRenderPass());
        renderPipeline->createReflectionScenePipeline(postProcessor->getSceneRenderPass());
        renderPipeline->updateMirrorReflectionDescriptor(
            postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());
        if (waterPipeline) waterPipeline->setReflectionTexture(
            postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());
        // WaterSystemV3 Phase 1: the refraction image and the scene depth image are both recreated
        // by postProcessor->resize(), so water's set-1 descriptors must be re-pointed or it samples
        // freed views. Also rebuild the water pipelines: their viewport/scissor are static state
        // baked from the old extent (the water render pass itself is size-independent and survives).
        if (waterPipeline) {
            waterPipeline->recreatePipeline(postProcessor->getWaterRenderPass(),
                                            vulkanDevice->getSwapChainExtent());
            waterPipeline->setSceneTextures(
                postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(),
                postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());
        }
        if (waterSurfacePipeline) {
            waterSurfacePipeline->recreatePipeline(postProcessor->getWaterRenderPass(), vulkanDevice->getSwapChainExtent());
            waterSurfacePipeline->setSceneTextures(postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(), postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());
        }
        dynamicRenderPipeline->createGraphicsPipelineForDynamicSubcubes();

        return; // Skip this frame and try again
    } else if (result != VK_SUCCESS && result != VK_SUBOPTIMAL_KHR) {
        LOG_WARN("RenderCoordinator", "Failed to acquire swapchain image (VkResult={}), recreating swapchain", static_cast<int>(result));
        
        // Attempt recovery — recreate swapchain first (calls vkDeviceWaitIdle)
        vulkanDevice->recreateSwapChain(windowManager->getWidth(), windowManager->getHeight(), postProcessor->getPostProcessRenderPass());
        postProcessor->resize(windowManager->getWidth(), windowManager->getHeight());
        renderPipeline->createGraphicsPipeline();
        renderPipeline->createDebugGraphicsPipeline();
        renderPipeline->createDebugLinePipeline();
        renderPipeline->createCharacterPipeline();
        renderPipeline->createOITPipeline(postProcessor->getOITRenderPass());
        renderPipeline->createSkyPipeline(postProcessor->getSceneRenderPass());
        renderPipeline->createMirrorPipeline(postProcessor->getSceneRenderPass());
        renderPipeline->createReflectionScenePipeline(postProcessor->getSceneRenderPass());
        renderPipeline->updateMirrorReflectionDescriptor(
            postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());
        if (waterPipeline) waterPipeline->setReflectionTexture(
            postProcessor->getReflectionImageView(), postProcessor->getReflectionSampler());
        // WaterSystemV3 Phase 1: the refraction image and the scene depth image are both recreated
        // by postProcessor->resize(), so water's set-1 descriptors must be re-pointed or it samples
        // freed views. Also rebuild the water pipelines: their viewport/scissor are static state
        // baked from the old extent (the water render pass itself is size-independent and survives).
        if (waterPipeline) {
            waterPipeline->recreatePipeline(postProcessor->getWaterRenderPass(),
                                            vulkanDevice->getSwapChainExtent());
            waterPipeline->setSceneTextures(
                postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(),
                postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());
        }
        if (waterSurfacePipeline) {
            waterSurfacePipeline->recreatePipeline(postProcessor->getWaterRenderPass(), vulkanDevice->getSwapChainExtent());
            waterSurfacePipeline->setSceneTextures(postProcessor->getRefractionImageView(), postProcessor->getRefractionSampler(), postProcessor->getSceneDepthImageView(), postProcessor->getSceneDepthSampler());
        }
        dynamicRenderPipeline->createGraphicsPipelineForDynamicSubcubes();
        return; // Skip this frame, try again next frame
    }

    // Acquire succeeded — now reset fence before submitting work.
    // Screenshot buffers are sized to the live swapchain. Do this after a
    // successful acquire but before resetting the frame fence: a failed
    // allocation can disable capture without stranding an unsignalled fence.
    if (m_screenshotCaptureEnabled) ensureScreenshotReadbackResources();

    // The queue submit at the end of this frame will re-signal it.
    vulkanDevice->resetFence(currentFrame);

    // ChunkManager handles its own data management - no instance buffer needed
    // Static chunk geometry is pre-built and doesn't change unless modified
    
    // Get chunk statistics for rendering
    // Today's Chunk statistics went with D4: every count is 0.
    struct { size_t totalCubes = 0, totalVertices = 0, totalVisibleFaces = 0, fullyOccludedCubes = 0,
                    partiallyOccludedCubes = 0, totalHiddenFaces = 0; } chunkStats;
    
    // Prepare uniform buffer data (optimized)
    auto uboStart = std::chrono::high_resolution_clock::now();
    
    // Projection matrix. Recomputed each frame from the camera so a rig switching
    // between perspective and orthographic (overhead/isometric) takes effect
    // immediately. Camera::getProjectionMatrix() applies the Vulkan Y-flip and
    // uses the live vertical FOV supplied by the active rig/settings.
    {
        const float aspect = (float)windowManager->getWidth() / (float)windowManager->getHeight();
        if (camera) {
            cachedProjectionMatrix = camera->getProjectionMatrix(aspect, 0.1f, maxChunkRenderDistance);
        } else {
            // No camera: still must produce the REVERSE-Z convention the pipelines test against
            // (graphics/DepthConvention.h). A forward-Z fallback here would make the no-camera
            // path fail the GREATER depth test and render nothing — a bug that would only appear
            // in whatever edge case leaves `camera` null.
            cachedProjectionMatrix = DepthConvention::infiniteReverseZPerspective(
                glm::radians(Camera::kFovYDegrees), aspect, 0.1f);
        }
        projectionMatrixNeedsUpdate = false;
    }

    // Temporal resolve (LookQualityPlan P2a): offset the projection by a sub-pixel amount that cycles
    // through a Halton sequence, as the reference engine does (uniforms.rs frame_jitter). Every pass
    // of the frame reads cachedProjectionMatrix, so they all shift together; CPU culling shifts by
    // the same fraction of a pixel, which changes nothing. Off (the default), or while a measuring
    // view is up (G5), the projection is untouched and the pass is not drawn.
    {
        const auto& q = Core::QualitySettings::instance().knobs();
        const bool measuring = (m_tonemapCurve == 0) || (vulkanDevice->getDebugShadowMode() != 0);
        m_taa.on = q.taaEnabled && !measuring && camera != nullptr;
        m_taa.jitter = glm::vec2(0.0f);
        if (m_taa.on) {
            auto halton = [](uint32_t index, uint32_t base) {
                float result = 0.0f, scale = 1.0f;
                while (index > 0) { scale /= static_cast<float>(base); result += scale * static_cast<float>(index % base); index /= base; }
                return result;
            };
            const uint32_t count = static_cast<uint32_t>(std::max(1, q.taaJitterCount));
            const uint32_t cycled = (m_taa.frame++ % count) + 1;
            const uint32_t sample = m_taaPinSample > 0 ? (static_cast<uint32_t>(m_taaPinSample - 1) % count) + 1 : cycled;
            m_taa.jitter = glm::vec2((halton(sample, 2) - 0.5f) * 2.0f / static_cast<float>(windowManager->getWidth()),
                                     (halton(sample, 3) - 0.5f) * 2.0f / static_cast<float>(windowManager->getHeight()));
            for (int c = 0; c < 4; ++c) {
                cachedProjectionMatrix[c][0] += m_taa.jitter.x * cachedProjectionMatrix[c][3];
                cachedProjectionMatrix[c][1] += m_taa.jitter.y * cachedProjectionMatrix[c][3];
            }
        }
    }

    // Use cached matrices from update()
    // CAMERA-RELATIVE RENDERING (docs/CameraRelativeRendering.md): the view matrix is
    // rotation-only with the eye at the ORIGIN, and every world position handed to the GPU
    // below is (world - cameraPos), subtracted in doubles. At continental coordinates
    // (~60k units) the old eye-at-world lookAt cancelled catastrophically in world->clip,
    // re-rolling contested edge pixels per frame (character speckle, merge-seam dashes).
    if (camera) {
        cachedViewMatrix = camera->getRelativeViewMatrix();
    }
    glm::mat4 view = cachedViewMatrix;
    glm::mat4 proj = cachedProjectionMatrix;

    // The matrix the resolve reprojects with: this frame's jittered clip space -> last frame's.
    // Positions are camera-relative, so the camera's own movement goes in as a translation, taken in
    // doubles. A jump of more than kTaaCutDistance in one frame is a cut: the history is dropped.
    if (m_taa.on && camera && postProcessor) {
        const glm::dmat4 viewProj = glm::dmat4(proj) * glm::dmat4(view);
        const glm::dvec3 camNow(camera->getPosition());
        static constexpr double kTaaCutDistance = 16.0;
        const bool cut = !m_taa.havePrev || glm::length(camNow - m_taa.prevCamera) > kTaaCutDistance;
        if (cut) postProcessor->resetTaaHistory();
        const glm::dmat4 prevViewProj = m_taa.havePrev ? m_taa.prevViewProj : viewProj;
        const glm::dvec3 delta = m_taa.havePrev ? (camNow - m_taa.prevCamera) : glm::dvec3(0.0);
        const glm::dmat4 reproject = prevViewProj * glm::translate(glm::dmat4(1.0), delta) * glm::inverse(viewProj);
        m_taa.velValid = m_taa.havePrev && !cut;
        m_taa.velPrevViewProj = glm::mat4(prevViewProj);
        m_taa.velCameraDelta = glm::vec3(delta);
        m_taa.velPrevJitter = m_taa.havePrev ? m_taa.prevJitter : m_taa.jitter;
        postProcessor->setTaa(true, glm::mat4(reproject), m_taa.jitter, m_taa.havePrev ? m_taa.prevJitter : m_taa.jitter,
                              Core::QualitySettings::instance().knobs().taaHistoryWeight);
        m_taa.prevViewProj = viewProj;
        m_taa.prevCamera = camNow;
        m_taa.prevJitter = m_taa.jitter;
        m_taa.havePrev = true;
    } else if (postProcessor) {
        postProcessor->setTaa(false, glm::mat4(1.0f), glm::vec2(0.0f), glm::vec2(0.0f), 0.0f);
        m_taa.velValid = false;
        m_taa.havePrev = false;
    }

    // True world-space camera position (doubles for all CPU-side subtraction).
    glm::vec3 cameraPos = camera->getPosition();
    const glm::dvec3 camWorld(cameraPos);
    // (world - camera) helper: double subtract, truncate last.
    auto rel = [&camWorld](const glm::dvec3& worldP) { return glm::vec3(worldP - camWorld); };

    // Update day/night cycle and apply to lighting.
    //
    // The cycle measures its OWN interval (DayNightCycle::tick). It used to be fed
    // `now - frameStartTime`, and only the editor ever set frameStartTime: a shipped game left
    // it at the epoch, the 0.1 s clamp fired every frame, and the world clock ran at
    // 0.1 s x FPS (2.89x real time at 28 FPS, measured on Ravenmere - G-165).
    {
        m_dayNightCycle.tick(DayNightCycle::Clock::now());
        if (m_dayNightCycle.isEnabled()) {
            sunDirection = m_dayNightCycle.getSunDirection();
            sunColor = m_dayNightCycle.getSunColor();
            ambientLightStrength = m_dayNightCycle.getAmbientStrength();
        }
        // Drive the background sky colour: from the cycle when enabled, else a default day blue
        // (so the scene never clears to black). Shows behind the world in editor + standalone.
        // NOTE: since the sky pass draws first and covers the whole frame, this clear colour is now
        // only what shows if the sky pipeline failed to build — a fallback, not the sky.
        if (postProcessor) {
            postProcessor->setSkyColor(m_dayNightCycle.isEnabled()
                ? m_dayNightCycle.getSkyColor() : glm::vec3(0.45f, 0.65f, 0.95f));
        }

        // ---- Derive the LIGHT from the atmosphere ------------------------------------------------
        // One scattering model now answers all four questions that used to be four separate tuned
        // ramps: what colour is the sun, what colour is the sky fill, what colour is the distance
        // haze, and what colour is the moonlight. Because they share a transmittance, a warm sun
        // always comes with a warm horizon and cool shadows — that relationship is no longer
        // something to keep in sync by hand.
        {
            const float altitudeM = std::max(1.0f, (camera ? camera->getPosition().y : 0.0f)
                                                   - Phyxel::Core::kSeaLevelY);
            // ⚠️ FLIP. sunDirection/moonDirection are the direction light TRAVELS; the model wants a
            // vector pointing AT the body. Unflipped gives a permanent midnight.
            // Place every celestial body for this instant. SkyBodies::defaultSky() is one sun and
            // one moon, so an unconfigured world is unchanged; extra bodies are pure configuration.
            m_skyBodies.update(m_dayNightCycle.getTimeOfDay(), m_dayNightCycle.getDayNumber(),
                               altitudeM);
            const glm::vec3 toMoon = skyMoonToward();   // the sky bodies' moon (G-164)
            (void)toMoon;
            const bool skyLightsWorld = !m_skyBodies.fullSphereSpace || m_skyBodies.lightsWorld;
            const int dominant = skyLightsWorld ? m_skyBodies.dominantLightIndex() : -1;

            // The sky's SCATTERING follows the primary STAR, never the dominant light. These
            // are different questions: "what lights the ground right now" becomes the moon at
            // night, but "what is illuminating the atmosphere" is always the sun. Conflating
            // them renders a full DAYLIGHT sky at midnight -- measured, when the 22:00 frame
            // came out as bright as noon (viewport mean 0.172 against an expected 0.004).
            int star = 0;
            for (size_t i = 0; i < m_skyBodies.bodies.size(); ++i) {
                if (m_skyBodies.bodies[i].emissive) { star = static_cast<int>(i); break; }
            }
            const glm::vec3 toSun = m_skyBodies.directions.empty()
                                  ? glm::normalize(-sunDirection)
                                  : m_skyBodies.directions[star];
            m_skyStarDir = toSun;

            Vulkan::VulkanDevice::AtmosphereUniforms a{};
            // Sum the light from every body that is NOT the shadow caster. Only one body can own the
            // cascades (they are fitted to a single direction), so the rest contribute unshadowed
            // light -- the same rule that already governed sun-versus-moon, generalised.
            // TWO different sums, and the distinction matters.
            //  * secondary: the bodies that are NOT the shadow caster. They add unshadowed
            //    directional light, because only one body can own the cascades.
            //  * allBodyLight: EVERY light-contributing body, including the dominant one. This
            //    feeds the ambient fill, because a body lights the sky whether or not it also
            //    happens to be casting the shadows. Summing only the non-dominant ones here
            //    silently dropped the moon's share of night ambient the moment the moon became
            //    dominant -- measured as a moonlit ground frame going from 48% to 65% crushed.
            glm::vec3 moonlight(0.0f);
            glm::vec3 allBodyLight(0.0f);
            if (skyLightsWorld)
                for (size_t i = 0; i < m_skyBodies.lightColors.size(); ++i) {
                    allBodyLight += m_skyBodies.lightColors[i];
                    if (static_cast<int>(i) != dominant) moonlight += m_skyBodies.lightColors[i];
                }
            // The star's own contribution already reaches ambient through skyIrradiance below,
            // so only the NON-star bodies are added on top; otherwise daylight double-counts.
            glm::vec3 reflectedAmbient = allBodyLight;
            if (star >= 0 && star < static_cast<int>(m_skyBodies.lightColors.size())) {
                reflectedAmbient -= m_skyBodies.lightColors[star];
            }

            // Ambient fill = the sky's own irradiance, PLUS the moon's share of it. The moon lights
            // the night sky as well as the ground, and without its contribution the sun's irradiance
            // alone leaves a moonlit night indistinguishable from a moonless one (measured: 98% of
            // the frame crushed to black either way). kMoonSkyShare is a look constant — the true
            // ratio is unmeasurable at this scale and the honest label keeps it from drifting toward
            // false physics.
            // + the moonless-night fill (starlight/airglow, cheated to be playable - G-164
            // follow-up): a new-moon night measured black (world luma 2.6 of 255). It lights the
            // WORLD only; the sky dome keeps its own airglow, which twilight bounds from above.
            a.ambientColor     = skyLightsWorld
                               ? Atmosphere::skyIrradiance(toSun, altitudeM)
                                   + reflectedAmbient * kMoonSkyShare
                                   + m_skyBodies.nightFillAmbient(toSun)
                               : glm::vec3(0.0f);   // visual-only space backdrop
            a.hazeHorizonColor = m_skyBodies.fullSphereSpace
                               ? glm::vec3(0.0f) : Atmosphere::hazeHorizon(toSun, altitudeM);
            a.hazeZenithColor  = m_skyBodies.fullSphereSpace
                               ? glm::vec3(0.0f) : Atmosphere::hazeZenith(toSun, altitudeM);
            // Weather: under cloud the sky's fill and the distance haze lose their blue and the haze
            // darkens (grey air, not a blue horizon). The fill keeps its strength. (docs/Weather.md)
            if (m_weather.frame().owned && m_weather.frame().overcast > 0.0f) {
                const float o = m_weather.frame().overcast;
                const glm::vec3 lum(0.2126f, 0.7152f, 0.0722f);
                auto grey = [&](const glm::vec3& c, float keep) { return glm::mix(c, glm::vec3(glm::dot(c, lum)) * keep, o); };
                a.ambientColor = grey(a.ambientColor, 1.0f);
                // the grey deck's brightness low in the sky (sky.frag's deck: luminance x mix(0.9, 0.45, o) x 0.8)
                m_airHazeLum = glm::dot(a.hazeHorizonColor, lum) * glm::mix(0.9f, 0.45f, o) * 0.8f;
                a.hazeHorizonColor = grey(a.hazeHorizonColor, 0.55f);
                a.hazeZenithColor = grey(a.hazeZenithColor, 0.55f);
            }
            a.moonDirection    = -skyMoonToward();   // light-travel convention, like the cycle's
            a.moonColor        = moonlight;
            a.exposure         = m_exposure;
            a.tonemapCurve     = m_tonemapCurve;

            // Pack the bodies for the shaders. Directions are TOWARD the body (the model's
            // convention); the disc's w carries "is reflective", the litDir's w "owns the cascades".
            const int nb = std::min<int>(static_cast<int>(m_skyBodies.bodies.size()),
                                         Vulkan::VulkanDevice::AtmosphereUniforms::kMaxSkyBodies);
            a.bodyCount = nb;
            for (int i = 0; i < nb; ++i) {
                const auto& b = m_skyBodies.bodies[i];
                const glm::vec3 d = m_skyBodies.directions[i];
                int src = b.litBy;
                if (src < 0 || src >= nb) src = 0;
                a.bodyDirRadius[i] = glm::vec4(d, b.angularRadius);
                a.bodyDisc[i]      = glm::vec4(b.tint * b.discBrightness, b.emissive ? 0.0f : 1.0f);
                a.bodyLitDir[i]    = glm::vec4(m_skyBodies.directions[src],
                                               (i == dominant) ? 1.0f : 0.0f);
                a.bodyLight[i]     = glm::vec4(skyLightsWorld ? m_skyBodies.lightColors[i]
                                                              : glm::vec3(0.0f), 0.0f);
            }
            if (vulkanDevice) vulkanDevice->setAtmosphereUniforms(a);
            // U1: cache what the shaders were just given, so CPU-side consumers use the SAME
            // values rather than deriving their own.
            m_lastAmbientColor = a.ambientColor;

            // The sun's own colour comes from the same transmittance as its rendered disc, so the
            // two can never disagree. Only when the cycle is driving time — with it off, the fixed
            // debug sun direction and white colour stay as they were.
            if (!skyLightsWorld) {
                sunColor = glm::vec3(0.0f);
            } else if (m_dayNightCycle.isEnabled()) {
                if (dominant >= 0) {
                    // The brightest body currently ABOVE the horizon owns the shadowed key light and
                    // therefore the cascades. On a moonless night dominant is -1 and we leave the
                    // sun direction alone rather than fit the cascades to a light underground --
                    // fitting to nothing is how this engine previously produced a NaN light matrix
                    // that silently disabled every shadow.
                    sunDirection = -m_skyBodies.directions[dominant];
                    sunColor     = m_skyBodies.lightColors[dominant];
                } else {
                    sunColor = glm::vec3(0.0f);
                }
            }
        }
        // Weather: cloud takes direct light from the key body (sun or moon). The sky fill is left
        // alone, so an overcast day is flat and shadowless, not dark. (docs/Weather.md)
        m_keyLightClear = sunColor;
        if (m_weather.frame().owned) sunColor *= 1.0f - 0.85f * m_weather.frame().overcast;
    }

    // Fit the shadow frustum to the camera's VIEW FRUSTUM (bounding-sphere fit), capped at a max
    // shadow distance. The shadow box is sized/positioned to cover exactly what the camera can
    // see, so any on-screen caster is — by construction — always inside the shadow map (panning
    // can't cut off a visible shadow). Using the frustum's bounding SPHERE makes the box size
    // rotation-invariant, which avoids shadow-edge shimmer as the camera turns. Replaces the old
    // fixed-range sphere centred on/ahead of the camera, which dropped shadows near its edge.
    // NOTE (camera-relative): lightSpaceMatrix maps CAMERA-RELATIVE world -> light clip
    // (shadow-pass inputs are relative offsets too). shadowCullCenter stays ABSOLUTE
    // world — renderShadowPass culls against absolute chunk origins.
    glm::mat4 lightSpaceMatrix = glm::mat4(1.0f);
    glm::vec3 shadowCullCenter = cameraPos;
    float shadowCullRadius = 1.0f;
    if (shadowMap) {
        // Shadow draw distance — how far the MID cascade renders (must be <= view distance).
        // Capped INDEPENDENTLY of the render distance: raising the view distance must not
        // stretch one map over a huge volume. The fit itself lives in fitShadowVolume()
        // (extracted 2026-08-05 so the near cascade reuses the identical math).
        const float kMaxShadowDist = std::min(maxChunkRenderDistance, s_shadowDistance);
        const ShadowFit fit = fitShadowVolume(
            kMaxShadowDist, float(shadowMap->getWidth() > 0 ? shadowMap->getWidth() : 8192),
            camWorld, sunDirection);
        m_voxFoundToLight = -glm::normalize(sunDirection);   // F2.15b: sunDirection is the way the light TRAVELS
        lightSpaceMatrix = fit.lightSpaceMatrix;
        shadowCullCenter = fit.cullCenterAbs;
        shadowCullRadius = fit.cullRadius;
        m_shadowTexelWorld = fit.texelWorld;
        vulkanDevice->setShadowDepthRange(fit.depthRange);

        // Near cascade: same fit, tight distance, its own map (docs/NearShadowCascade.md).
        if (shadowMapNear && s_nearShadowEnabled) {
            const float nearDist = std::min(s_nearShadowDistance, kMaxShadowDist);
            const ShadowFit fitN = fitShadowVolume(
                nearDist,
                float(shadowMapNear->getWidth() > 0 ? shadowMapNear->getWidth() : 4096),
                camWorld, sunDirection);
            m_nearLightSpaceMatrix = fitN.lightSpaceMatrix;
            m_nearShadowCullCenter = fitN.cullCenterAbs;
            m_nearShadowCullRadius = fitN.cullRadius;
            m_nearShadowTexelWorld = fitN.texelWorld;
            vulkanDevice->setNearShadowCascade(m_nearLightSpaceMatrix, nearDist,
                                               fitN.depthRange);
        } else {
            vulkanDevice->setNearShadowCascade(glm::mat4(1.0f), 0.0f, 1.0f);
        }

        // Far cascade fit — LATCHED to the caster-pass cadence. The map re-renders only
        // every s_farShadowCadence frames, so the SAMPLING matrix must stay the one the
        // map was rendered with: re-fitting per frame swings the fit center with camera
        // ROTATION (the frustum bounding-sphere center sits ~radius out along fwd — a few
        // degrees/frame moves it tens of world units), and sampling the persistent map
        // through the fresh matrix slid the window dozens of texels off the recorded
        // depth. That was the far-field shadow flicker during orbit (2026-08-21). The
        // texel snap only ever protected against camera TRANSLATION, which we handle
        // exactly instead: the matrix maps camera-relative world, so between refits we
        // rebase it — M' = M_fit * translate(camNow - camFit) — keeping every absolute
        // world point on the exact texel it was rendered to.
        if (shadowMapFar && s_farShadowEnabled) {
            m_farRenderThisFrame = (--m_farShadowFrameCounter <= 0) || !m_farFitValid;
            if (m_farRenderThisFrame) {
                m_farShadowFrameCounter = std::max(1, s_farShadowCadence);
                const float farDist = std::min(s_farShadowDistance, maxChunkRenderDistance);
                const ShadowFit fitF = fitShadowVolume(
                    farDist,
                    float(shadowMapFar->getWidth() > 0 ? shadowMapFar->getWidth() : 4096),
                    camWorld, sunDirection);
                m_farLightSpaceMatrix = fitF.lightSpaceMatrix;
                m_farShadowCullCenter = fitF.cullCenterAbs;
                m_farShadowCullRadius = fitF.cullRadius;
                m_farFitCamWorld      = camWorld;
                m_farFitDepthRange    = fitF.depthRange;
                m_farFitDist          = farDist;
                m_farFitValid         = true;
            }
            glm::mat4 sampleMatrix = m_farLightSpaceMatrix;
            const glm::dvec3 delta = camWorld - m_farFitCamWorld;
            if (delta != glm::dvec3(0.0))
                sampleMatrix = m_farLightSpaceMatrix *
                               glm::translate(glm::mat4(1.0f), glm::vec3(delta));
            vulkanDevice->setFarShadowCascade(sampleMatrix, m_farFitDist, m_farFitDepthRange);
        } else {
            m_farRenderThisFrame = false;
            m_farFitValid = false;
            vulkanDevice->setFarShadowCascade(glm::mat4(1.0f), 0.0f, 1.0f);
        }
    }
    
    auto uboEnd = std::chrono::high_resolution_clock::now();
    
    // Update uniform buffer with camera matrices
    auto uniformUploadStart = std::chrono::high_resolution_clock::now();
    
    // Track memory bandwidth for uniform buffer update
    size_t uniformBufferSize = sizeof(glm::mat4) * 3 + sizeof(glm::vec3) * 2 + sizeof(uint32_t) + sizeof(float) * 2; // view + proj + lightSpace + sunDir + sunColor + cubeCount + ambient + emissive
    performanceProfiler->recordMemoryTransfer(uniformBufferSize);
    
    // Seconds since first frame — drives grass wind + growth in the shaders (UBO.elapsedTime).
    static const auto renderStartTime = std::chrono::high_resolution_clock::now();
    float elapsedTime = std::chrono::duration<float>(std::chrono::high_resolution_clock::now() - renderStartTime).count();
    // Effect-time hold (debug): every time-driven visual below reads this one value.
    if (s_effectTimeFrozen) elapsedTime = s_effectTimeHeldAt;
    else s_effectTimeLast = elapsedTime;
    m_lastSunColor = sunColor;   // U1: same value the shaders get, for CPU-side consumers
    vulkanDevice->updateUniformBuffer(currentFrame, view, proj, lightSpaceMatrix, sunDirection, sunColor, static_cast<uint32_t>(chunkStats.totalCubes), ambientLightStrength, emissiveMultiplier, cameraPos, elapsedTime);
    updateScreenFx(view, proj);

    // Camera-relative rendering: hand the true camera position to pipelines that push their
    // own world transforms, BEFORE any pass records draws this frame.
    if (kinematicPipeline) kinematicPipeline->setCameraWorld(cameraPos);
    // Grass casts into the NEAR cascade now, so its blade-width shadow clamp must use the
    // NEAR map's texel (0.0195 u) — clamping against the mid texel (0.1125 u) is what forced
    // the fat mushy blade smudge.
    if (grassPipeline)
        grassPipeline->setShadowTexelWorld(
            (shadowMapNear && s_nearShadowEnabled) ? m_nearShadowTexelWorld
                                                   : m_shadowTexelWorld);
    if (grassPipeline)     grassPipeline->setCameraWorld(cameraPos);
    if (foliagePipeline)   foliagePipeline->setCameraWorld(cameraPos);

    // Advance the shared wind field on the same clock the shaders scroll it with, and write
    // its state into BOTH vegetation pipelines before any pass records push constants (the
    // shadow pass below reads foliage params too) — single source of truth, no divergence.
    if (m_weather.frame().owned) {   // the world's weather drives the vegetation and water wind
        const float ms = m_weather.frame().wind;
        windSystem.settings().speed = glm::clamp(ms / 7.0f, 0.0f, 2.0f);
        windSystem.settings().gustiness = glm::clamp(0.3f + ms / 25.0f, 0.0f, 1.0f);
        setWindSpeed(ms);
    }
    windSystem.tick(elapsedTime);
    if (grassPipeline)   grassPipeline->params().wind   = windSystem.state();
    if (foliagePipeline) foliagePipeline->params().wind = windSystem.state();
    // Wind debug view (debugShadowMode 3): hand the field scalars to the shared UBO so TERRAIN
    // fragments can paint the gust field as a per-pixel map (voxel.frag). base/gustAmp carry the
    // grass master strength so the map's intensity ramp matches what blades actually do.
    if (vulkanDevice) {
        const auto& ws = windSystem.state();
        const float k = grassPipeline ? grassPipeline->params().windStrength : 1.0f;
        vulkanDevice->setWindDebugUniforms(
            glm::vec4(ws.dir.x, ws.dir.y, ws.scroll.x, ws.scroll.y),
            glm::vec4(ws.gustScale, ws.aniso, ws.base * k, ws.gustAmp * k));
    }

    // Grass interaction displacers (docs/VegetationWindPlan.md Phase 4 v1): characters within
    // the grass radius bend blades aside. Collected from the same sources the character passes
    // draw (player/animated entities + NPC characters), uploaded CAMERA-RELATIVE after
    // updateUniformBuffer (which zero-fills the arrays — nobody nearby means the shader path
    // stays entirely inert). Engine-side, so editor and standalone games share the behavior.
    // STATEFUL: each displacer carries a strength envelope (fast attack, slow eased release)
    // so grass rises back gently behind a character instead of popping upright.
    if (grassPipeline && grassPipeline->params().enabled &&
        grassPipeline->params().pushStrength > 0.0f) {
        const float dt = (m_grassDispLastTime >= 0.0f)
                             ? glm::clamp(elapsedTime - m_grassDispLastTime, 0.0f, 0.1f)
                             : 0.0f;
        m_grassDispLastTime = elapsedTime;
        const float grassRadius = grassPipeline->params().radius + 2.0f;
        const float radiusSq    = grassRadius * grassRadius;
        constexpr float kCharPushRadius = 1.1f;   // reach around a character's feet, world units
        constexpr float kAttackTau  = 0.07f;      // seconds to engage
        constexpr float kReleaseTau = 0.28f;      // seconds to ease back out

        for (auto& [key, st] : m_grassDispStates) st.present = false;
        auto consider = [&](const void* key, const glm::vec3& p) {
            if (glm::dot(p - cameraPos, p - cameraPos) > radiusSq) return;
            auto& st   = m_grassDispStates[key];
            st.pos     = p;                       // position tracks directly (motion is smooth)
            st.present = true;
        };
        if (entities) {
            for (const auto& entity : *entities)
                if (auto* ac = dynamic_cast<Scene::AnimatedVoxelCharacter*>(entity.get()))
                    consider(ac, ac->getPosition());
        }
        if (m_npcManager) {
            for (const auto& name : m_npcManager->getAllNPCNames())
                if (auto* npc = m_npcManager->getNPC(name)) consider(npc, npc->getPosition());
        }
        // Advance envelopes; departed displacers fade out in place, then drop.
        std::vector<std::pair<float, const GrassDisplacerState*>> active;
        for (auto it = m_grassDispStates.begin(); it != m_grassDispStates.end();) {
            auto& st = it->second;
            if (st.present) {
                st.envelope += (1.0f - st.envelope) * glm::min(1.0f, dt / kAttackTau);
            } else {
                st.envelope *= std::exp(-dt / kReleaseTau);
                if (st.envelope < 0.02f) { it = m_grassDispStates.erase(it); continue; }
            }
            active.emplace_back(glm::dot(st.pos - cameraPos, st.pos - cameraPos), &st);
            ++it;
        }
        if (!active.empty()) {
            if (active.size() > 16) {   // keep the 16 nearest to the camera
                std::partial_sort(active.begin(), active.begin() + 16, active.end(),
                                  [](const auto& a, const auto& b) { return a.first < b.first; });
                active.resize(16);
            }
            glm::vec4 displacers[16];
            glm::vec4 aux[16];
            const int n = static_cast<int>(active.size());
            for (int i = 0; i < n; ++i) {
                displacers[i] = glm::vec4(
                    glm::vec3(glm::dvec3(active[i].second->pos) - glm::dvec3(cameraPos)),
                    kCharPushRadius);
                aux[i] = glm::vec4(active[i].second->envelope, 0.0f, 0.0f, 0.0f);
            }
            vulkanDevice->setGrassDisplacers(currentFrame, displacers, aux, n);
        }
    }
    
    // Upload light data to GPU SSBO
    // Light positions must be expressed in the same camera-relative space as the fragment
    // positions they are subtracted from. See LightManager::setViewerWorld.
    m_cpuTiming.push("Light Select+Upload");
    lightManager.setViewerWorld(camera ? camera->getPosition() : glm::vec3(0.0f));
    auto gpuLightData = lightManager.getGPUData();
    vulkanDevice->updateLightBuffer(currentFrame, gpuLightData);
    updateLightTiles(view, proj, gpuLightData);   // P3b (lights.tiled); nothing when off
    m_cpuTiming.pop();

    auto uniformUploadEnd = std::chrono::high_resolution_clock::now();
    m_cpuTiming.pop();   // Frame Setup

    // Record command buffer
    m_cpuTiming.push("Record");
    auto recordStart = std::chrono::high_resolution_clock::now();
    m_cpuTiming.push("Record Setup");
    vulkanDevice->resetCommandBuffer(currentFrame);
    vulkanDevice->beginCommandBuffer(currentFrame);
    
    VkCommandBuffer cmd = vulkanDevice->getCommandBuffer(currentFrame);
    gpuProfiler->startFrame(currentFrame, cmd);
    m_tierDrawStats = {};   // I5 per-view tier census, accumulated by this frame's passes
    
    // Cull, sort and batch every character ONCE for the whole frame — the shadow pass,
    // the main pass and the mirror pass all consume this (docs/CharacterPipelineScaling.md).
    // Must run before the shadow pass, which is the first consumer.
    buildCharacterFrameData(cachedProjectionMatrix * cachedViewMatrix, lightSpaceMatrix);

    // Same for kinematic objects (items/furniture/doors): per-frame frustum +
    // distance visibility, consumed by the shadow loop, main pass and mirror
    // pass — previously the ONLY geometry class drawn with zero culling.
    buildKinematicVisibility(cachedProjectionMatrix * cachedViewMatrix, lightSpaceMatrix);

    // F2.17 (§4.6 item 10): the preview's face pool -- copies before the first pass that reads the faces
    recordVoxFoundPoolUpdate(cmd);

    prepareVoxFoundBodies();   // F5.3: this frame's body poses, before the first pass that reads them
    m_cpuTiming.pop();   // Record Setup
    {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Shadow Pass");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "Shadow Pass");
        // Mid cascade (the original single map), then the near cascade (tight map whose
        // texels resolve blade-scale casters — docs/NearShadowCascade.md).
        // One scope per cascade so each one's cost is attributable (I1).
        // F2.12 (§4.6 item 6): the preview's per-cascade cluster cull (compute, so before the shadow render passes).
        m_voxFoundShadowCullRecorded[0] = m_voxFoundShadowCullRecorded[1] = false;
        if (m_voxFoundPreview && m_voxFoundPreview->shown && m_voxFoundShadowMdi) {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "VoxFound Shadow Cull");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "VoxFound Shadow Cull");
            recordVoxFoundShadowCull(cmd, 0, lightSpaceMatrix, shadowCullCenter, shadowCullRadius + 160.0f);
            if (shadowMapNear && s_nearShadowEnabled)
                recordVoxFoundShadowCull(cmd, 1, m_nearLightSpaceMatrix, m_nearShadowCullCenter,
                                         m_nearShadowCullRadius + 48.0f);
        }
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Shadow Mid");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Shadow Mid");
            renderShadowPass(cmd, *shadowMap, lightSpaceMatrix, shadowCullCenter,
                             shadowCullRadius, kCascadeMid);
        }
        if (shadowMapNear && s_nearShadowEnabled) {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Shadow Near");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Shadow Near");
            renderShadowPass(cmd, *shadowMapNear, m_nearLightSpaceMatrix,
                             m_nearShadowCullCenter, m_nearShadowCullRadius, kCascadeNear);
        }
        // FAR cascade on a cadence: skipping a frame skips the CLEAR too, so the map
        // simply persists. The counter + fit are latched together in the fit block above;
        // recording ONLY on latch frames keeps the map and its sampling matrix in
        // lockstep (the flicker fix depends on this pairing).
        if (shadowMapFar && s_farShadowEnabled && m_farRenderThisFrame) {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Shadow Far");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Shadow Far");
            renderShadowPass(cmd, *shadowMapFar, m_farLightSpaceMatrix,
                             m_farShadowCullCenter, m_farShadowCullRadius, kCascadeFar);
        }
    }

    // GPU particle physics compute (integrate → collide → expand)
    // Must run before the render pass because it writes the face vertex buffer
    if (m_gpuParticles && m_gpuParticles->isInitialized()) {
        CPU_PROFILE_SCOPE(&m_cpuTiming, "GPU Particles");
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "GPU Particles");
        // The box this frame slot's occupancy pack was built with (uploaded after the fence,
        // above) -- the debris contact passes read that slot (DebrisInteractionPlan 1c).
        if (m_lightOccupancy)
            m_gpuParticles->setStaticOccupancyBox(m_lightOccupancy->stats().boxMinChunk,
                                                  m_lightOccupancy->ready(),
                                                  m_lightOccupancy->microPerAxis());
        m_gpuParticles->recordComputeCommands(cmd, currentFrame, gpuProfiler.get());
    }

    // Record occlusion culling statistics from chunk manager
    if (false) {   // (today's Chunk stats, none since D4)
        performanceMonitor->getCurrentFrameTiming().fullyOccludedCubes = static_cast<int>(chunkStats.fullyOccludedCubes);
        performanceMonitor->getCurrentFrameTiming().partiallyOccludedCubes = static_cast<int>(chunkStats.partiallyOccludedCubes);
        performanceMonitor->getCurrentFrameTiming().totalHiddenFaces = static_cast<int>(chunkStats.totalHiddenFaces);
        performanceMonitor->getCurrentFrameTiming().occlusionCulledInstances = static_cast<int>(chunkStats.fullyOccludedCubes);
        performanceMonitor->getCurrentFrameTiming().faceCulledFaces = static_cast<int>(chunkStats.totalHiddenFaces);
    } else {
        // No chunks available
        performanceMonitor->getCurrentFrameTiming().fullyOccludedCubes = 0;
        performanceMonitor->getCurrentFrameTiming().partiallyOccludedCubes = 0;
        performanceMonitor->getCurrentFrameTiming().totalHiddenFaces = 0;
        performanceMonitor->getCurrentFrameTiming().occlusionCulledInstances = 0;
        performanceMonitor->getCurrentFrameTiming().faceCulledFaces = 0;
    }
    
    // Reset per-frame stats
    lastFrameStats = {};
    lastFrameStats.visibleChunkCount = static_cast<int>(visibleChunkIndices.size());
    if (chunkManager)
        lastFrameStats.totalVisibleFaces = static_cast<int>(chunkStats.totalVisibleFaces);
    // D1 shadow-pass diagnosis (computed in renderShadowPass above, before this reset).
    lastFrameStats.shadowChunksDrawn = m_shadowChunksDrawn;
    lastFrameStats.shadowInstancesDrawn = m_shadowInstancesDrawn;
    lastFrameStats.shadowMultidrawCalls = m_shadowMultidrawCalls;
    lastFrameStats.shadowGrassChunks = m_shadowGrassChunks;
    lastFrameStats.shadowFoliageChunks = m_shadowFoliageChunks;

    hasMirrorVoxels = scanForMirrorVoxels();
    LOG_DEBUG("RenderCoordinator", "Frame: visibleChunks={} hasMirrorVoxels={}", visibleChunkIndices.size(), hasMirrorVoxels);

    // Mirror reflection pass: render scene from reflected camera before the main scene pass.
    if (hasMirrorVoxels && renderPipeline->getMirrorPipeline() != VK_NULL_HANDLE) {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Reflection Pass");  // D0: was untimed
        CPU_PROFILE_SCOPE(&m_cpuTiming, "Reflection Pass");
        renderReflectionPass(currentFrame);
    }

    // Water reflection (Water Appearance v4 W4): this flag no longer means "planar reflection is
    // available" — that branch is gone. It now enables SCREEN-SPACE reflection in the water shader,
    // which marches the depth buffer the water pass already binds and falls back to the procedural
    // sky on a miss. Planar was rejected on two counts: it assumes a flat mirror plane (this sea is
    // Gerstner-displaced) and the shared mirror pass is broken (wrong winding/projection).
    // Runtime-toggleable via POST /api/debug/water_ssr — that toggle is the A/B control for every
    // before/after capture and the escape hatch if SSR misbehaves.
    m_waterReflectionActive = m_waterSsrEnabled;

    // M5.1 — update the indirect-light probe field. OUTSIDE and BEFORE the scene render pass: a
    // compute dispatch cannot be recorded inside a render pass, and the fragment shaders that
    // sample the field run inside it. recordUpdate() issues the COMPUTE_WRITE -> FRAGMENT_READ
    // barrier itself; see the note there about why that is spelled out rather than assumed.
    if (m_giProbes && m_giEnabled && camera) {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), vulkanDevice->getCommandBuffer(currentFrame), "GI Probes");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "GI Probes");
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Dispatch");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Dispatch");
            m_giProbes->recordUpdate(cmd,
                                     vulkanDevice->getDescriptorSet(currentFrame),
                                     glm::vec3(GiProbeField::gridFor(camera->getPosition())),
                                     m_lastAmbientColor,
                                     vulkanDevice->getOccupancyBox(),
                                     sunDirection, m_lastSunColor,
                                     camera->getPosition(), 0, m_ambientBoostFrames > 0);
            // P6: the far cascade, its own grid in the same buffer, 1/32 of it per frame.
            if (m_ambientFarOn)
                m_giProbes->recordUpdate(cmd,
                                         vulkanDevice->getDescriptorSet(currentFrame),
                                         glm::vec3(GiProbeField::gridFor(camera->getPosition(), GiProbeField::kFarSpacing)),
                                         m_lastAmbientColor,
                                         vulkanDevice->getOccupancyBox(),
                                         sunDirection, m_lastSunColor,
                                         camera->getPosition(), 1, false);
        }
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Visibility Barrier");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Visibility Barrier");
            m_giProbes->recordReadBarrier(cmd);
        }
    }

    // F2.11: the 1/8 m preview's GPU draw-building pass (compute, so outside the render pass)
    {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), vulkanDevice->getCommandBuffer(currentFrame), "VoxFound Cull");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "VoxFound Cull");
        recordVoxFoundCull(vulkanDevice->getCommandBuffer(currentFrame));
    }

    // Begin Scene Render Pass (Offscreen)
    postProcessor->beginSceneRenderPass(vulkanDevice->getCommandBuffer(currentFrame));
    
    {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Scene Pass");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "Scene Pass");

        // ---- Atmospheric sky + sun + moon, FIRST in the pass ------------------------------------
        // Depth test and write are off, so this simply fills the frame and every later draw covers
        // it. That ordering is what lets the pass replace the flat clear colour outright, and it
        // keeps the sky independent of the scene's reverse-Z depth convention.
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Sky");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Sky");
            drawSky(cmd);
        }

        // Bind graphics pipeline (debug or normal based on debug mode)
    // P-DP: with the depth prepass on, the depth-only pipeline goes first; the shading pipeline
    // (depth writes OFF, or-equal test) is bound just before the shading draw below.
    const bool useDepthPrepass = s_depthPrepass && !debugModeEnabled && renderPipeline->hasDepthPrepass();
    m_depthPrepassRan = useDepthPrepass;
    if (debugModeEnabled) {
        renderPipeline->bindDebugGraphicsPipeline(vulkanDevice->getCommandBuffer(currentFrame));
    } else if (useDepthPrepass) {
        renderPipeline->bindDepthPrepassPipeline(vulkanDevice->getCommandBuffer(currentFrame));
    } else {
        renderPipeline->bindGraphicsPipeline(vulkanDevice->getCommandBuffer(currentFrame));
    }
    
    // Set viewport (required for dynamic viewport)
    VkViewport viewport{};
    viewport.x = 0.0f;
    viewport.y = 0.0f;
    viewport.width = static_cast<float>(windowManager->getWidth());
    viewport.height = static_cast<float>(windowManager->getHeight());
    viewport.minDepth = 0.0f;
    viewport.maxDepth = 1.0f;
    vkCmdSetViewport(vulkanDevice->getCommandBuffer(currentFrame), 0, 1, &viewport);
    
    // Set scissor (required for dynamic scissor)
    VkRect2D scissor{};
    scissor.offset = {0, 0};
    scissor.extent = {static_cast<uint32_t>(windowManager->getWidth()), static_cast<uint32_t>(windowManager->getHeight())};
    vkCmdSetScissor(vulkanDevice->getCommandBuffer(currentFrame), 0, 1, &scissor);
    
    // Bind vertex and instance buffers
    vulkanDevice->bindVertexBuffers(currentFrame);
    vulkanDevice->bindIndexBuffer(currentFrame);
    
    // Bind descriptor sets (uniform buffers)
    vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getGraphicsLayout());
    
    // Draw using dual rendering system. docs/VoxelFoundationPlan.md step 7: NOT gated on today's chunks -- a switched
    // world (D2) has none, and this block also draws the 1/8 m world, characters, debris, grass and far terrain
    // (renderStaticGeometry handles an empty chunk set itself). Gating it here drew a black world from D2 to D3-core.
    if (chunkManager) {
        // Render static geometry first and capture how many chunks were actually rendered
        size_t actuallyRenderedChunks = 0;
        if (useDepthPrepass) {
            // P-DP: depth-only pass over the culled chunks, then shade the SAME list with depth
            // writes off and an or-equal test. Descriptor sets, vertex/index buffers and the dynamic
            // viewport/scissor stay bound across the pipeline switch (same layout, same dynamic state).
            {
                GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Depth Prepass");
                CPU_PROFILE_SCOPE(&m_cpuTiming, "Depth Prepass");
                renderStaticGeometry(StaticDrawPass::DepthPrepass);
            }
            renderPipeline->bindGraphicsPipelineAfterPrepass(cmd);
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Static Geometry");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Static Geometry");
            // D0: fragment invocations of the SHADING pass (the overdraw counter P-DP targets).
            gpuProfiler->beginPipelineStats(cmd, GpuProfiler::STATS_SLOT_STATIC);
            actuallyRenderedChunks = renderStaticGeometry(StaticDrawPass::ShadeAfterPrepass);
            gpuProfiler->endPipelineStats(cmd, GpuProfiler::STATS_SLOT_STATIC);
        } else {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Static Geometry");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Static Geometry");
            // D0: count fragment invocations + primitives for the chunk pass (overdraw counter).
            gpuProfiler->beginPipelineStats(cmd, GpuProfiler::STATS_SLOT_STATIC);
            actuallyRenderedChunks = renderStaticGeometry();
            gpuProfiler->endPipelineStats(cmd, GpuProfiler::STATS_SLOT_STATIC);
        }

        // F2.2 1/8 m face preview (debug; off unless the editor set one)
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "VoxFound Preview");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "VoxFound Preview");
            renderVoxFoundPreview();
        }
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "VoxFound Bodies");   // F5.3
            CPU_PROFILE_SCOPE(&m_cpuTiming, "VoxFound Bodies");
            renderVoxFoundBodies();
        }
        // F2.3 its leaf sprigs as today's leaf cards (separate scope: card cost is measured on its own)
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "VoxFound Sprigs");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "VoxFound Sprigs");
            renderVoxFoundSprigs();
        }

        // Grass blades on grass-topped terrain (opaque cutout; reuses the just-computed visible set)
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Grass");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Grass");
            renderGrass();
        }

        // Leaf foliage cards on trees/bushes (opaque cutout; reuses the same visible set)
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Foliage");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Foliage");
            renderFoliage();
        }

        // Far-terrain LOD tiles (after static geometry: near chunks fill depth first)
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Far Terrain");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Far Terrain");
            renderFarTerrain();
        }

        // Render dynamic subcubes with separate pipeline
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Dynamic Subcubes");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Dynamic Subcubes");
            renderDynamicSubcubes();
        }

        // Transient debug lines are cleared AFTER they are drawn (below), not here: lines
        // queued during the game update (target rings, CombatUiBg3 increment 3) used to be
        // wiped before upload, so the shipped game never showed them.

        // Render entities (Characters)
        {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Entities");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "Entities");
            renderEntities(vulkanDevice->getCommandBuffer(currentFrame));
        }
        
        // Reuse chunkStats cached at top of drawFrame()
        // Update frame timing with chunk-based statistics using ACTUAL rendered chunks
        performanceMonitor->getCurrentFrameTiming().drawCalls = static_cast<int>(actuallyRenderedChunks);  // Only chunks that passed culling
        performanceMonitor->getCurrentFrameTiming().vertexCount = static_cast<int>(chunkStats.totalVertices);
        performanceMonitor->getCurrentFrameTiming().visibleInstances = static_cast<int>(chunkStats.totalCubes);
        performanceMonitor->getCurrentFrameTiming().fullyOccludedCubes = static_cast<int>(chunkStats.fullyOccludedCubes);
        performanceMonitor->getCurrentFrameTiming().partiallyOccludedCubes = static_cast<int>(chunkStats.partiallyOccludedCubes);
        performanceMonitor->getCurrentFrameTiming().totalHiddenFaces = static_cast<int>(chunkStats.totalHiddenFaces);
        performanceMonitor->getCurrentFrameTiming().faceCulledFaces = static_cast<int>(chunkStats.totalHiddenFaces);
        performanceMonitor->getCurrentFrameTiming().occlusionCulledInstances = static_cast<int>(chunkStats.fullyOccludedCubes);
        
        // Optional: Add culling statistics debug output
        static size_t lastRenderedChunks = 0;
        if (actuallyRenderedChunks != lastRenderedChunks) {
            LOG_DEBUG_FMT("RenderCoordinator", "[CULLING] Rendered chunks: " << actuallyRenderedChunks);
            lastRenderedChunks = actuallyRenderedChunks;
        }
    } else {
        // No chunks available - render nothing
        performanceMonitor->getCurrentFrameTiming().drawCalls = 0;
        performanceMonitor->getCurrentFrameTiming().vertexCount = 0;
    }
    
    // Render raycast visualization if enabled
    if (raycastVisualizer && (raycastVisualizationEnabled || raycastVisualizer->hasLines())) {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Debug Lines");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "Debug Lines");
        // Bind debug line pipeline
        renderPipeline->bindDebugLinePipeline(vulkanDevice->getCommandBuffer(currentFrame));
        
        // Bind descriptor sets for view/projection matrices
        vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getGraphicsLayout());
        
        // Upload this frame's lines (no-op when nothing changed) and draw them.
        raycastVisualizer->updateBuffers(currentFrame);
        raycastVisualizer->render(vulkanDevice->getCommandBuffer(currentFrame), currentFrame);
    }
    // Clear transient lines once they are on screen; the next frame queues its own.
    if (raycastVisualizer) raycastVisualizer->beginFrame();

    // Render VFX particles (additive glow — after opaque geometry)
    if (vfxPipeline && vfxSystem && vfxSystem->getActiveCount() > 0) {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "VFX");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "VFX");
        vfxPipeline->render(
            vulkanDevice->getCommandBuffer(currentFrame),
            *camera,
            cachedProjectionMatrix,
            vfxSystem->getParticles(),
            vfxSystem->getActiveCount(),
            // veils (smoke/mist/steam/dust) are lit like a voxel: sky ambient x albedo + sun x albedo/pi x n.l
            // (voxel.frag's Lambert, 1/pi restored 2026-08-10), with n.l = 0.5 -- a cube seen from anywhere is half
            // sun-facing. Same ambientColor / sunColor the voxel shaders got this frame. No shadowing of veils.
            m_lastAmbientColor + (0.5f / 3.14159265f) * m_lastSunColor
        );
    }
    
    // Render Kinematic Voxels (doors, rotating platforms, etc.)
    if (kinematicPipeline && m_kinematicObjects) {
        if (m_kinematicObjects->consumeBufferDirty()) {
            kinematicPipeline->rebuildBuffer(m_kinematicObjects->getObjects());
            // Kinematic foliage rides the same object set — rebuild its instances too.
            if (foliagePipeline) foliagePipeline->rebuildKinematicBuffer(m_kinematicObjects->getObjects());
        }
        if (!m_kinematicObjects->getObjects().empty()) {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "KinematicVoxels");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "KinematicVoxels");
            kinematicPipeline->setVisibleSet(&m_kinVisibleMain);  // built pre-shadow
            kinematicPipeline->render(
                vulkanDevice->getCommandBuffer(currentFrame),
                m_kinematicObjects->getObjects(),
                vulkanDevice->getDescriptorSet(currentFrame)
            );
            // Falling canopies: card-rendered leaves on moving fragments (F3).
            if (foliagePipeline) {
                foliagePipeline->renderKinematic(
                    vulkanDevice->getCommandBuffer(currentFrame),
                    vulkanDevice->getDescriptorSet(currentFrame),
                    m_kinematicObjects->getObjects());
            }
        }
    }

    // Water is NO LONGER drawn here — it moved to its own pass after the scene pass
    // (renderWaterPass(), called from drawFrame) so it can sample the scene color + depth it is
    // blending over: refraction, depth-based absorption, soft shorelines. See
    // docs/archive/Water.md Phase 1.

    // Multiply decals (core/Decals.h "blend": "multiply"): they multiply the LIT colour already drawn under them, so
    // they go after every opaque / entity draw of the scene pass and before see-through surfaces (the OIT pass).
    if (kinematicPipeline && m_kinematicObjects && kinematicPipeline->multiplyObjectCount() > 0) {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "MultiplyDecals");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "MultiplyDecals");
        kinematicPipeline->setVisibleSet(&m_kinVisibleMain);
        kinematicPipeline->renderMultiply(vulkanDevice->getCommandBuffer(currentFrame),
                                          m_kinematicObjects->getObjects(),
                                          vulkanDevice->getDescriptorSet(currentFrame));
    }

    // Mirror surface pass (inside scene render pass, after all opaque/entity geometry)
    if (hasMirrorVoxels && renderPipeline->getMirrorPipeline() != VK_NULL_HANDLE) {
        renderMirrorGeometry(currentFrame);
    }

    // Game HUD / custom UI moved to the post-scene OVERLAY pass below, so water (which now
    // also draws after the scene pass) cannot paint over it. See docs/archive/Water.md Phase 1.

    // End Scene Render Pass
    } // End Scene Pass Scope
    postProcessor->endSceneRenderPass(vulkanDevice->getCommandBuffer(currentFrame));
    // Screen effects that only need the opaque scene: contact occlusion, reflections, fog shafts.
    postProcessor->renderScreenFx(vulkanDevice->getCommandBuffer(currentFrame), currentFrame, false);

    // SSAO pass (samples the depth buffer written by scene pass)
    {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "SSAO");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "SSAO");
        postProcessor->renderSSAO(vulkanDevice->getCommandBuffer(currentFrame), cachedProjectionMatrix);
    }

    // ---------------------------------------------------------------------------------------
    // WATER + OVERLAY pass (WaterSystemV3 Phase 1). Runs AFTER the scene pass so water can
    // sample the scene it blends over (refraction / depth absorption / soft shorelines) — a
    // render pass cannot sample the attachment it writes, which is why this is a separate pass.
    // Color LOADs the finished scene; depth is bound READ-ONLY (both water pipelines already
    // run depthWriteEnable=FALSE), so terrain still occludes water exactly as before.
    //
    // The HUD rides along at the END of this pass — it used to be last in the scene pass, and
    // water drawing afterwards would have covered it. Pipelines built against the scene pass are
    // render-pass-COMPATIBLE with this one (identical attachment formats/counts), so nothing is
    // rebuilt.
    // ---------------------------------------------------------------------------------------
    using Core::Water::WaterCoreRenderMode;
    // Phase F: the mesh, rebuilt from the volumes' surface fields every frame (a pure function of them)
    m_cpuTiming.push("Water Mesh");
    bool drawCoreMesh = false;
    m_waterCoreMesh.clear(); m_waterCoreMeshMs = 0.0;
    const bool anyField = (m_waterCoreDroplets && !m_waterCoreDroplets->empty()) || (m_waterCoreFields && !m_waterCoreFields->empty()) || (m_waterShoreField && m_waterShoreField->nx > 0) || (m_waterFineField && m_waterFineField->nx > 0);
    bool drawCoreTiles = false;
    if (waterSurfacePipeline && m_waterCoreMode == WaterCoreRenderMode::Mesh && anyField) {
        const auto tm0 = std::chrono::steady_clock::now();
        if (m_waterTilesOn) {   // 26.30: tiles rebuilt only where the field changed, kept on the device; the droplets per frame
            std::vector<const Core::Water::WaterSurfaceField*> fs;
            if (m_waterCoreFields) for (const auto* f : *m_waterCoreFields) fs.push_back(f);
            if (m_waterFineField && m_waterFineField->nx > 0) fs.push_back(m_waterFineField);
            if (m_waterShoreField && m_waterShoreField->nx > 0) fs.push_back(m_waterShoreField);
            {
                CPU_PROFILE_SCOPE(&m_cpuTiming, "Tiler");
                m_waterTiler.update(fs);
            }
            const auto& tilerStats = m_waterTiler.stats();
            m_cpuTiming.addSample("Water Tiler Scan", std::max(0.0, tilerStats.ms - tilerStats.buildMs));
            m_cpuTiming.addSample("Water Tiler Build", tilerStats.buildMs);
            if (m_waterCoreDroplets) {
                CPU_PROFILE_SCOPE(&m_cpuTiming, "Droplets");
                Core::Water::appendDropletsToMesh(*m_waterCoreDroplets, m_waterCoreMesh);   // 21: the droplet crown
            }
            drawCoreTiles = true;
        } else {
            if (m_waterCoreFields) for (const auto* f : *m_waterCoreFields) Core::Water::appendFieldToMesh(*f, m_waterCoreMesh);   // G3: one draw range (look) per field
            if (m_waterFineField && m_waterFineField->nx > 0) Core::Water::appendFieldToMesh(*m_waterFineField, m_waterCoreMesh);   // G4: the fine band (the 1 m band hides these columns)
            if (m_waterShoreField && m_waterShoreField->nx > 0) Core::Water::appendFieldToMesh(*m_waterShoreField, m_waterCoreMesh);   // Phase G: the shore band
            if (m_waterCoreDroplets) Core::Water::appendDropletsToMesh(*m_waterCoreDroplets, m_waterCoreMesh);   // 21: the droplet crown
        }
        m_waterCoreMeshMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tm0).count();
        drawCoreMesh = drawCoreTiles || !m_waterCoreMesh.indices.empty();
    } else if (m_waterTilesOn) {
        m_waterTiler.clear();
    }
    // 29 S1: the surfaces the device made (the water's call wrote them, submitted before this frame on the same queue)
    const bool drawGpuSurfaces = waterSurfacePipeline && waterSurfacePipeline->gpuSurfaceReady() && m_waterCoreMode == WaterCoreRenderMode::Mesh
                                 && m_waterCoreGpuSurfaces && !m_waterCoreGpuSurfaces->empty();
    drawCoreMesh = drawCoreMesh || drawGpuSurfaces;
    m_cpuTiming.pop();   // Water Mesh
    m_cpuTiming.push("Water Pass");
    if (drawCoreMesh || m_uiSystem || (waterPipeline && m_waterDepthQuery)) {   // the underwater fog needs the pass even with no surface in view
        if (drawCoreTiles) waterSurfacePipeline->uploadTiles(vulkanDevice->getCommandBuffer(currentFrame), m_waterTiler, static_cast<uint32_t>(currentFrame));   // 26.30: outside any pass
        if (drawGpuSurfaces) Graphics::WaterSurfaceRenderPipeline::gpuSurfaceBarrier(vulkanDevice->getCommandBuffer(currentFrame));   // 29 S1: outside any pass
        // Snapshot the scene colour for refraction BEFORE the pass begins (outside any pass).
        if (drawCoreMesh) {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "WaterRefractCapture");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "WaterRefractCapture");
            postProcessor->captureRefraction(vulkanDevice->getCommandBuffer(currentFrame));
        }
        postProcessor->beginWaterRenderPass(vulkanDevice->getCommandBuffer(currentFrame));

        if (drawCoreMesh) {
            GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "WaterSurface");
            CPU_PROFILE_SCOPE(&m_cpuTiming, "WaterSurface");
            if (drawCoreTiles) {
                GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Water Tiles");
                CPU_PROFILE_SCOPE(&m_cpuTiming, "Water Tiles");
                waterSurfacePipeline->renderTiles(vulkanDevice->getCommandBuffer(currentFrame), vulkanDevice->getDescriptorSet(currentFrame), *camera, cachedProjectionMatrix, m_waterTiler, m_waterCoreMesh, vulkanDevice->getSwapChainExtent(), static_cast<uint32_t>(currentFrame));
            } else {
                GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Water Mesh");
                CPU_PROFILE_SCOPE(&m_cpuTiming, "Water Mesh");
                waterSurfacePipeline->render(vulkanDevice->getCommandBuffer(currentFrame), vulkanDevice->getDescriptorSet(currentFrame), *camera, cachedProjectionMatrix, m_waterCoreMesh, vulkanDevice->getSwapChainExtent(), static_cast<uint32_t>(currentFrame));
            }
            if (drawGpuSurfaces) {   // 29 S1
                GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Water GPU Surfaces");
                CPU_PROFILE_SCOPE(&m_cpuTiming, "Water GPU Surfaces");
                waterSurfacePipeline->renderGpuSurfaces(vulkanDevice->getCommandBuffer(currentFrame), vulkanDevice->getDescriptorSet(currentFrame), *camera, cachedProjectionMatrix, *m_waterCoreGpuSurfaces, vulkanDevice->getSwapChainExtent(), static_cast<uint32_t>(currentFrame));
            }
        }

        // Underwater fog (WaterSystemV3 Phase 1 item 5) — AFTER the surfaces so it also fogs the
        // underside of the water above the camera, but BEFORE the HUD so the HUD stays readable.
        if (waterPipeline && m_waterDepthQuery) {   // 52 W4.1: any water the camera is in
            float depthBelow = 0.0f;
            const float submergence = cameraSubmergence(depthBelow);
            if (submergence > 0.0f) {
                GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "WaterUnderwater");
                CPU_PROFILE_SCOPE(&m_cpuTiming, "WaterUnderwater");
                // v4 W2: which water are we IN? Same query the surface shading's texture was
                // packed from (Phyxel::waterProfileAt), so the two cannot disagree — and the
                // water_look override applies here too, or the positive control would show a
                // murky surface over a clear underwater view.
                float uwTurbidity = 0.0f;
                if (m_waterLookActive) {
                    uwTurbidity = m_waterLookTurbidity;
                } else if (chunkManager) {
                    const auto* gen = chunkManager->getStreamingGenerator();
                    const auto* hyd = gen ? gen->hydrology() : nullptr;
                    const glm::vec3 eye = camera->getPosition();
                    if (hyd) {
                        Phyxel::WaterWind w;
                        w.speedMs    = waterPipeline->windSpeed();
                        w.dirRadians = waterPipeline->windDirection();
                        uwTurbidity = Phyxel::waterProfileAt(gen->waterBodies(), eye.x, eye.z,
                                                             hyd->cellSize(), w).turbidity;
                    }
                }
                float uwClarity = 0.0f;   // G3: the eye's body sets the fog distance and murkiness
                if (m_waterLookResolver) {
                    const glm::vec3 eye = camera->getPosition();
                    const Core::Water::WaterLook lk = m_waterLookResolver(static_cast<int>(std::floor(eye.x)), static_cast<int>(std::floor(eye.z)), std::numeric_limits<float>::quiet_NaN());
                    if (lk.hasClarity()) uwClarity = lk.clarity;
                    if (lk.hasTurbidity() && !m_waterLookActive) uwTurbidity = lk.turbidity;
                }
                waterPipeline->renderUnderwater(
                    vulkanDevice->getCommandBuffer(currentFrame),
                    vulkanDevice->getDescriptorSet(currentFrame),
                    *camera, cachedProjectionMatrix,
                    submergence, depthBelow,
                    vulkanDevice->getSwapChainExtent(), uwTurbidity, uwClarity);
            }
        }

        // (Game HUD / custom UI MOVED OUT of the scene pass 2026-08-30 — it is drawn in the
        //  post-process pass, after the grade, so it is neither bloomed nor tonemapped.
        //  See docs/archive/UnifiedLightingPlan.md D18 and the draw site after ImGui below.)

        postProcessor->endWaterRenderPass(vulkanDevice->getCommandBuffer(currentFrame));
    }
    m_cpuTiming.pop();   // Water Pass

    // OIT transparent pass (reads depth in read-only mode, writes accum + reveal)
    if (renderPipeline->getOITPipeline() != VK_NULL_HANDLE) {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "OIT");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "OIT");
        postProcessor->beginOITRenderPass(vulkanDevice->getCommandBuffer(currentFrame));
        renderTransparentGeometryOIT(currentFrame);
        postProcessor->endOITRenderPass(vulkanDevice->getCommandBuffer(currentFrame));
    }

    {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Post Process");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "Post Process");
        // Composite (bloom + SSAO + OIT + tonemap) into the GRADE image rather than straight to
        // the swapchain. The editor viewport samples that same image (getGradeImageView), so the
        // editor and a packaged game now show identical composited pixels -- which is the whole
        // point: post-process defects used to be invisible here and were disabled rather than
        // fixed. drawQuad() must NOT be called inside the swapchain pass any more; the composite
        // pipeline is built against gradeRenderPass.
        // Same exposure/curve the scene UBO got this frame -- one source, so the composite's tone
        // map can never drift from what the rest of the frame was lit for.
        postProcessor->setTonemap(m_exposure, m_tonemapCurve);
        {
            // One place decides what the composite gets, for the editor and for a packaged game.
            const auto& q = Core::QualitySettings::instance().knobs();
            const bool measuring = (m_tonemapCurve == 0) || (vulkanDevice->getDebugShadowMode() != 0);
            float bloom  = (q.bloomEnabled && !measuring) ? q.bloomIntensity : 0.0f;
            float dither = (q.tonemapDither && !measuring) ? 1.0f : 0.0f;
            if (m_bloomDebugOverride) bloom = m_bloomIntensity;
            if (m_ditherOverride >= 0.0f) dither = m_ditherOverride;
            m_appliedBloom = bloom;
            m_appliedDither = dither;
            postProcessor->setBloom(bloom, m_bloomThreshold, m_bloomKnee);
            postProcessor->setDither(dither);
            static uint32_t s_ditherFrame = 0;
            if (!s_effectTimeFrozen) ++s_ditherFrame;
            postProcessor->setDitherPhase(s_effectTimeFrozen ? 0 : static_cast<int>(s_ditherFrame & 7u));
        }
        postProcessor->setBloomRadiusScale(m_bloomRadiusScale);
        postProcessor->setBloomClampMul(m_bloomClampMul);
        postProcessor->renderScreenFx(vulkanDevice->getCommandBuffer(currentFrame), currentFrame, true);   // fog composite
        postProcessor->compositeToGrade(vulkanDevice->getCommandBuffer(currentFrame));
    }

    // Swapchain pass: now just a blit of the graded image, with ImGui drawn on top.
    postProcessor->beginPostProcessRenderPass(vulkanDevice->getCommandBuffer(currentFrame), vulkanDevice->getSwapChainFramebuffer(imageIndex));
    postProcessor->drawBlit(vulkanDevice->getCommandBuffer(currentFrame));

    // Render ImGui on top
    // Scripting console rendering is handled in Application::run() before endFrame()
    // Lighting controls rendering is handled in Application::run() before endFrame()
    {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "ImGui");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "ImGui");
        imguiRenderer->render(currentFrame, imageIndex);
    }

    // Game HUD / custom UI (non-ImGui) — AFTER the grade, so it is neither bloomed nor
    // tonemapped, and AFTER ImGui, which is not optional: in the editor the viewport is an
    // ImGui *image* of the offscreen texture, so a HUD drawn before ImGui would be painted
    // over by that image and disappear. See docs/archive/UnifiedLightingPlan.md D18.
    //
    // Placement: the host sets a viewport rect (editor -> its docked viewport rect; standalone
    // -> leaves it unset, meaning fill the window).
    if (m_uiSystem) {
        // Pull live game state into the HUD widgets before drawing (single source of
        // truth — hosts register providers on hudData(); widgets just mirror values).
        // Applied to every screen so independently-anchored HUD panels (health,
        // combat round/turn/action, …) all bind; menu screens have no binds (no-op).
        m_cpuTiming.push("HUD Bindings");
        m_hudData.beginProfileFrame();
        for (const auto& [name, vis] : m_uiSystem->getScreenList()) {
            if (auto* s = m_uiSystem->getScreen(name)) UI::applyHudBindings(s, m_hudData, vis);
        }
        m_cpuTiming.pop();   // HUD Bindings
        m_cpuTiming.push("Modal Overlays");
        // G-182: a modal overlay (the journal) owns the screen - the other HUD panels and the
        // world-space name labels hide while it is up. Labels are queued by the host BEFORE
        // this point in the frame, so the suppression set here takes effect from the next
        // queue; the render below still drops what is already queued.
        // A full-window game screen suppresses labels without being a modal, so drop on the flag, not the return.
        UI::applyModalOverlays(*m_uiSystem);
        if (m_uiSystem->worldLabelsSuppressed()) m_uiSystem->dropQueuedWorldLabels();
        m_cpuTiming.pop();   // Modal Overlays
        GPU_PROFILE_SCOPE(gpuProfiler.get(), cmd, "Custom UI");
        CPU_PROFILE_SCOPE(&m_cpuTiming, "Custom UI");
        m_uiSystem->render(vulkanDevice->getCommandBuffer(currentFrame));
    }

    // End Post Process Render Pass
    postProcessor->endPostProcessRenderPass(vulkanDevice->getCommandBuffer(currentFrame));
    // The render pass has transitioned this acquired image to PRESENT_SRC, but
    // it has not been presented yet. Read it back here, while the application
    // still owns it, then restore PRESENT_SRC before queue submission.
    if (m_screenshotCaptureEnabled) {
        recordScreenshotReadback(vulkanDevice->getCommandBuffer(currentFrame),
                                 currentFrame,
                                 vulkanDevice->getSwapChainImage(imageIndex));
    }
    // Last command in the buffer: closes the whole-frame GPU timestamp bracket (I1).
    gpuProfiler->finishFrame(vulkanDevice->getCommandBuffer(currentFrame));
    m_tierDrawStatsLast = m_tierDrawStats;   // publish the complete frame's tier census
    vulkanDevice->endCommandBuffer(currentFrame);
    auto recordEnd = std::chrono::high_resolution_clock::now();
    m_cpuTiming.pop();   // Record

    // Submit command buffer
    auto submitStart = std::chrono::high_resolution_clock::now();
    m_cpuTiming.push("Submit");
    const bool submitted = vulkanDevice->submitCommandBuffer(currentFrame);
    m_cpuTiming.pop();
    if (!submitted) {
        LOG_ERROR("RenderCoordinator", "Failed to submit command buffer!");
        // Recovery: fence was reset but submit didn't signal it.
        // Wait for device idle, recreate sync objects (fences start signaled),
        // and trigger full swapchain recreation on next frame.
        vulkanDevice->deviceWaitIdle();
        vulkanDevice->recreateSyncObjects();
        vulkanDevice->setFramebufferResized(true);
        return;
    }
    auto submitEnd = std::chrono::high_resolution_clock::now();

    // Present frame
    auto presentStart = std::chrono::high_resolution_clock::now();
    m_cpuTiming.push("Present");
    VkResult presentResult = vulkanDevice->presentFrame(imageIndex, currentFrame);
    m_cpuTiming.pop();
    m_lastImageIndex = imageIndex;  // Track for screenshot capture

    // Multi-viewport: update and render secondary platform windows (after main present)
    imguiRenderer->updatePlatformWindows();
    
    if (presentResult == VK_ERROR_OUT_OF_DATE_KHR || presentResult == VK_SUBOPTIMAL_KHR || vulkanDevice->getFramebufferResized()) {
        // Recreate swapchain on next frame
        vulkanDevice->setFramebufferResized(true);
    } else if (presentResult != VK_SUCCESS) {
        LOG_ERROR("RenderCoordinator", "Failed to present frame!");
        return;
    }
    auto presentEnd = std::chrono::high_resolution_clock::now();

    currentFrame = (currentFrame + 1) % 2; // MAX_FRAMES_IN_FLIGHT = 2
    
    // Note: frameTiming statistics are now set in the chunk rendering section above
    // This includes: drawCalls, vertexCount, visibleInstances, culledInstances, etc.
    
    // Use GPU culling results if available for frustum culling statistics
    if (lastVisibleInstances + lastCulledInstances > 0) {
        performanceMonitor->getCurrentFrameTiming().frustumCulledInstances = static_cast<int>(lastCulledInstances);
    } else {
        performanceMonitor->getCurrentFrameTiming().frustumCulledInstances = 0;
    }
    
    // Record detailed timing
    auto frameEnd = std::chrono::high_resolution_clock::now();
    DetailedFrameTiming detailedTiming;
    detailedTiming.totalFrameTime = std::chrono::duration<double, std::milli>(frameEnd - frameStartTime).count();
    detailedTiming.physicsTime = m_physicsFrameMs; // set per frame by the app's step loop
    detailedTiming.mousePickTime = 0.0; // Not implemented yet
    detailedTiming.uboFillTime = std::chrono::duration<double, std::milli>(uboEnd - uboStart).count();
    detailedTiming.instanceUpdateTime = 0.0; // ChunkManager handles its own data
    detailedTiming.drawCmdUpdateTime = 0.0; // Not separate in our implementation
    detailedTiming.uniformUploadTime = std::chrono::duration<double, std::milli>(uniformUploadEnd - uniformUploadStart).count();
    detailedTiming.occlusionCullingTime = 0.0; // Occlusion culling is done once at scene creation, not per-frame
    detailedTiming.commandRecordTime = std::chrono::duration<double, std::milli>(recordEnd - recordStart).count();
    detailedTiming.gpuSubmitTime = std::chrono::duration<double, std::milli>(submitEnd - submitStart).count();
    detailedTiming.presentTime = std::chrono::duration<double, std::milli>(presentEnd - presentStart).count();
    
    performanceMonitor->addDetailedTiming(detailedTiming);
}

void RenderCoordinator::renderUI() {
    if (imguiRenderer) {
        if (showLightingControls) {
            LOG_DEBUG("RenderCoordinator", "Rendering Lighting Controls UI");
        }
        imguiRenderer->renderLightingControls(
            showLightingControls,
            sunDirection,
            sunColor,
            ambientLightStrength,
            emissiveMultiplier,
            &lightManager,
            shadowMap.get()
        );

        imguiRenderer->renderProfilerWindow(
            showProfiler,
            performanceProfiler,
            gpuProfiler.get()
        );
    }
}

VkImageView RenderCoordinator::getViewportImageView() const {
    // The GRADED image, not the raw scene image. The editor viewport used to sample the raw
    // offscreen colour, so bloom, SSAO, OIT and the tonemap were invisible in the editor -- which
    // is why they were disabled rather than debugged. Editor and packaged game now show the same
    // composited pixels.
    return postProcessor ? postProcessor->getGradeImageView() : VK_NULL_HANDLE;
}

VkSampler RenderCoordinator::getViewportSampler() const {
    return postProcessor ? postProcessor->getOffscreenSampler() : VK_NULL_HANDLE;
}

const RenderCoordinator::CharacterBlob&
RenderCoordinator::getCharacterBlob(const Scene::RagdollCharacter* ch, int lod) {
    CharacterBlob& blob = m_charBlobs[ch];
    if (blob.version == ch->partsVersion() && blob.lod == lod) return blob;

    blob.version = ch->partsVersion();
    blob.lod     = lod;
    blob.instances.clear();
    blob.groupOrder.clear();
    blob.groupSpans.clear();

    const auto& charParts = ch->getParts();
    // Whole-character tint/opacity are baked HERE rather than applied per frame: the
    // blob is a static payload that gets bulk-copied into the instance buffer, and
    // setRenderTint/setRenderAlpha bump partsVersion, so a change rebuilds the blob
    // exactly once instead of costing a multiply on every part every frame.
    const glm::vec3 tint  = ch->getRenderTint();
    const float     alpha = ch->getRenderAlpha();
    const auto tinted = [&](const glm::vec4& c) {
        return glm::vec4(glm::vec3(c) * tint, c.a * alpha);
    };
    if (lod > 0) {
        const auto& level = ch->getLodLevel(lod);
        for (const auto& range : level.groups) {
            const uint32_t local = static_cast<uint32_t>(blob.groupOrder.size());
            const uint32_t start = static_cast<uint32_t>(blob.instances.size());
            for (uint32_t k = 0; k < range.count; ++k) {
                const auto& lp = level.parts[range.start + k];
                CharacterInstanceData d;
                d.offset = lp.offset; d.scale = lp.scale; d.color = tinted(lp.color);
                d.surface = lp.surface;
                d.boneIndex = local;
                blob.instances.push_back(d);
            }
            blob.groupOrder.push_back(range.boneGroupId);
            blob.groupSpans.push_back({start, range.count});
        }
    } else {
        for (const auto& grp : ch->getPartGroups()) {
            if (grp.partIndices.empty()) continue;
            const uint32_t local = static_cast<uint32_t>(blob.groupOrder.size());
            const uint32_t start = static_cast<uint32_t>(blob.instances.size());
            for (int pi : grp.partIndices) {
                const auto& p = charParts[pi];
                if (!p.active) continue;
                CharacterInstanceData d;
                d.offset = p.offset; d.scale = p.scale; d.color = tinted(p.color);
                d.surface = glm::vec2(p.roughness, p.metallic);
                d.boneIndex = local;
                blob.instances.push_back(d);
            }
            const uint32_t count = static_cast<uint32_t>(blob.instances.size()) - start;
            if (count > 0) {
                blob.groupOrder.push_back(grp.boneGroupId);
                blob.groupSpans.push_back({start, count});
            }
        }
    }
    return blob;
}

void RenderCoordinator::buildKinematicVisibility(const glm::mat4& cameraViewProj,
                                                 const glm::mat4& lightSpaceMatrix) {
    m_kinVisibleMain.clear();
    m_kinVisibleShadow.clear();
    m_kinCullStats = {};
    if (!m_kinematicObjects || m_kinematicObjects->getObjects().empty()) return;

    // Camera-relative throughout, mirroring the character cull: frusta come
    // from camera-relative matrices; light frustum has NO distance cap — an
    // object behind the camera can still cast a shadow into view.
    Utils::Frustum cameraFrustum, lightFrustum;
    cameraFrustum.extractFromMatrix(cameraViewProj, Utils::Frustum::ClipConvention::ReverseZeroToOne);
    lightFrustum.extractFromMatrix(lightSpaceMatrix, Utils::Frustum::ClipConvention::ForwardZeroToOne);
    constexpr float kMaxDistSq = kKinematicCullDistance * kKinematicCullDistance;

    for (const auto& [id, obj] : m_kinematicObjects->getObjects()) {
        ++m_kinCullStats.considered;
        const glm::vec3 worldCenter =
            glm::vec3(obj.currentTransform * glm::vec4(obj.localCenter, 1.0f));
        const glm::vec3 rel = camera->relativeTo(glm::dvec3(worldCenter));
        const float distSq = glm::dot(rel, rel);

        const bool inMain = Graphics::kinematicObjectVisible(
            cameraFrustum, rel, obj.boundingRadius, distSq, kMaxDistSq);
        const bool inShadow = Graphics::kinematicObjectVisible(
            lightFrustum, rel, obj.boundingRadius, distSq, /*maxDistSq=*/0.0f);

        // A held item leaves the main pass with its holder (it keeps its shadow, as the body does).
        const bool heldByHiddenOwner =
            m_cameraOwnerHidden && obj.attachedTo && obj.attachedTo == m_cameraOwnerThisFrame;
        if (inMain && !heldByHiddenOwner) { m_kinVisibleMain.insert(id);   ++m_kinCullStats.mainVisible; }
        if (inShadow) { m_kinVisibleShadow.insert(id); ++m_kinCullStats.shadowVisible; }
        if (!inMain && !inShadow) ++m_kinCullStats.culled;
    }
}

void RenderCoordinator::buildCharacterFrameData(const glm::mat4& cameraViewProj,
                                                const glm::mat4& lightSpaceMatrix) {
    const auto buildStart = std::chrono::high_resolution_clock::now();
    struct BuildTimer {
        std::chrono::high_resolution_clock::time_point t0;
        double& out;
        ~BuildTimer() {
            out = std::chrono::duration<double, std::milli>(
                      std::chrono::high_resolution_clock::now() - t0).count();
        }
    } buildTimer{buildStart, m_charStats.buildMs};

    m_charBatches.clear();
    m_charDrawsMain.clear();
    m_charBoneTransforms.clear();
    m_charBonePrev.clear();
    m_charBonesNow.clear();
    m_charVelocityReady = false;
    const bool trackBones = m_taa.on;   // off costs nothing (G1)
    m_charVisibleMain.clear();
    m_charVisibleShadow.clear();
    m_charStats = CharacterRenderStats{};

    const bool hasEntities = entities && !entities->empty();
    const bool hasNPCs = m_npcManager && m_npcManager->getNPCCount() > 0;
    if (!hasEntities && !hasNPCs) return;

    // Collect instanced characters: the animated player + animated/physics NPCs.
    m_cameraOwnerHidden = false;   // G-147: recomputed per frame from the camera's position
    m_cameraOwnerAlpha = 1.0f;
    Scene::RagdollCharacter* cameraOwner =
        m_cameraOwnerProvider ? m_cameraOwnerProvider() : nullptr;
    m_cameraOwnerThisFrame = cameraOwner;
    std::vector<Scene::RagdollCharacter*> instancedCharacters;
    if (hasEntities) {
        for (const auto& entity : *entities) {
            auto animatedChar = dynamic_cast<Scene::AnimatedVoxelCharacter*>(entity.get());
            // Hide player when F5 debug overlay is active so segment boxes are visible.
            if (animatedChar && !raycastVisualizationEnabled) {
                instancedCharacters.push_back(animatedChar);
            }
        }
    }
    if (hasNPCs) {
        for (const auto& name : m_npcManager->getAllNPCNames()) {
            auto* npc = m_npcManager->getNPC(name);
            if (npc) {
                if (auto* renderable = npc->getRenderableCharacter())
                    instancedCharacters.push_back(renderable);
            }
        }
    }
    if (instancedCharacters.empty()) return;

    m_charStats.considered = static_cast<uint32_t>(instancedCharacters.size());

    // --- Visibility ------------------------------------------------------------
    // Cull against BOTH frusta separately: a character behind the camera can still
    // cast a shadow into view, so the shadow set is not a subset of the main set.
    Utils::Frustum cameraFrustum, lightFrustum;
    cameraFrustum.extractFromMatrix(cameraViewProj, Utils::Frustum::ClipConvention::ReverseZeroToOne);
    lightFrustum.extractFromMatrix(lightSpaceMatrix, Utils::Frustum::ClipConvention::ForwardZeroToOne);

    // C1: refresh the screen-space correction from the live swapchain, then use the
    // corrected cull distance. At 1600x900 this is identical to the legacy value.
    const float effCull = effectiveCharacterCullDistance();
    const float cullDistSq = effCull * effCull;

    struct Candidate {
        Scene::RagdollCharacter* ch;
        float distSq;
        bool  mainVisible;
        bool  shadowVisible;
        float ownerAlpha;
    };
    std::vector<Candidate> candidates;
    candidates.reserve(instancedCharacters.size());

    for (auto* ch : instancedCharacters) {
        // Camera-relative throughout: the frusta come from camera-relative matrices, and
        // relativeTo() does the subtraction in doubles so this stays exact at continental
        // coordinates (docs/CameraRelativeRendering.md).
        const glm::vec3 rel = camera->relativeTo(glm::dvec3(ch->getPosition()));
        const float distSq = glm::dot(rel, rel);
        if (distSq > cullDistSq) { ++m_charStats.culled; continue; }

        bool       inMain   = cameraFrustum.intersects(rel, kCharacterCullRadius);
        bool       inShadow = lightFrustum.intersects(rel, kCharacterCullRadius);
        // Bounded shadow work (feedback EndarSpire2 2026-12-27: 35 rigs = 1337 shadow draws): a character past the
        // shadow distance, or authored castShadows:false, is still drawn but casts nothing.
        if (inShadow && (!ch->castsShadow() ||
                         (m_charShadowDistance > 0.0f && distSq > m_charShadowDistance * m_charShadowDistance))) {
            inShadow = false;
            ++m_charStats.shadowSkipped;
        }

        // G-147 + Endar Spire: fade the camera's OWN character as a wall-compressed boom
        // approaches it, then drop it from the MAIN pass at the body. It keeps casting a shadow.
        // `rel` is already camera-relative, so the camera is the origin and `rel` is the feet.
        float ownerAlpha = 1.0f;
        // A FREE camera is not the owner's boom: its fade/hide distances (camera.ownerFadeDistance /
        // ownerHideDistance, tuned for a wall-compressed boom) do not apply, so a close review shows the player
        // (EndarSpire2 2026-12-30: hide 2.5 m dropped the body at 2.8 m and left the held blade).
        if (ch == cameraOwner && cameraOwner && inMain && camera->getMode() != CameraMode::Free) {
            const Utils::BodyCapsule own{rel, m_cameraOwnerHeight, m_cameraOwnerRadius};
            const float fadeAt = std::max(0.1f, camera->ownerFadeDistance());
            const float hideAt = std::clamp(camera->ownerHideDistance(), 0.0f, fadeAt);   // hidden at or below
            ownerAlpha = Utils::cameraOwnerOpacity(glm::vec3(0.0f), own, hideAt, fadeAt);
            // First person sees through the owner's eyes: the body never draws in the main pass, wherever the lens
            // sits. A first-person camera carried on a path next to its rider sat 0.6 m from the torso and drew it
            // (skytest 2026-12-27); the distance fade is for third-person booms.
            if (camera->getMode() == CameraMode::FirstPerson) ownerAlpha = 0.0f;
            m_cameraOwnerAlpha = ownerAlpha;
            if (ownerAlpha <= 0.0f) {
                inMain = false;
                m_cameraOwnerHidden = true;
            }
        }
        if (!inMain && !inShadow) { ++m_charStats.culled; continue; }

        candidates.push_back({ch, distSq, inMain, inShadow, ownerAlpha});
    }
    if (candidates.empty()) return;

    // Nearest-first, so if the budget IS exhausted the characters that disappear are
    // the far ones. Before this, drop order was NPC-map iteration order — the creature
    // in front of you could vanish while one behind you rendered.
    std::sort(candidates.begin(), candidates.end(),
              [](const Candidate& a, const Candidate& b) { return a.distSq < b.distSq; });

    m_charVisibleMain.assign(candidates.size(), 0);
    m_charVisibleShadow.assign(candidates.size(), 0);

    // Reused across frames and reserved to the running high-water mark. This vector holds
    // one entry PER PART (100 characters = 102,400), so the old reserve(4096) meant ~5
    // reallocations and multi-MB copies every single frame.
    std::vector<CharacterInstanceData>& instanceData = m_charInstanceScratch;
    instanceData.clear();
    if (instanceData.capacity() < m_charInstanceHighWater)
        instanceData.reserve(m_charInstanceHighWater);

    // A batch whose firstInstance lands past the buffer draws from stale memory, so the
    // whole character vanishes with no error anywhere. Reserve each character's slice
    // all-or-nothing: splitting one across the cap renders half a creature, which reads
    // as a worse bug than a missing one.
    // The effective budget is a SOFT cap that can never exceed the physical buffer, so a
    // project (or a repro) can lower it at runtime without reallocating GPU memory.
    const uint32_t instanceCapacity =
        std::min(m_charInstanceCapacity, vulkanDevice->getMaxCharacterInstances());

    // Candidates are sorted nearest-first, so once the budget is exhausted the remaining
    // (farther) characters will almost all fail too. Optimistic batching means every
    // failure does a full batch-then-rollback, so blindly continuing is expensive:
    // measured at 1024 characters with a 256-character budget, the 768 doomed characters
    // tripled build_ms. Allow a few retries — a single oversized creature must not
    // starve smaller ones behind it — then stop.
    constexpr uint32_t kMaxConsecutiveDrops = 4;
    uint32_t consecutiveDrops = 0;

    for (size_t ci = 0; ci < candidates.size(); ++ci) {
        if (consecutiveDrops >= kMaxConsecutiveDrops) {
            m_charStats.dropped += static_cast<uint32_t>(candidates.size() - ci);
            break;
        }
        Scene::RagdollCharacter* ch = candidates[ci].ch;
        const auto& charParts = ch->getParts();

        // Batch optimistically, then roll back if this character overran the budget.
        // The obvious alternative — pre-counting active parts — costs a second full
        // sweep of the parts array, and RagdollPart is fat (~120 B, it carries a
        // std::string), so that sweep alone touched ~11 MB per frame at 100 characters.
        // Overruns are rare, so paying for one wasted character beats paying for a
        // second pass over every character every frame.
        const size_t instanceMark = instanceData.size();
        const size_t batchMark    = m_charBatches.size();

        // Sample the baked light field ONCE per character (uniform across limbs — avoids
        // per-bone popping and sampling floor solids). Use a torso-height point ~1 cube
        // above the first active part. Phase 4: dynamic objects react to baked lighting.
        glm::vec4 charLight(1.0f); // default full-bright (no chunk manager / outside world)
        // It sampled today's Chunk baked light (ChunkManager::sampleBakedLight). D4 deleted the Chunk store; with
        // no Chunk resident that sample was open sky (15) and no block light -- kept as the constant.
        if (chunkManager)
            for (const auto& p : charParts)
                if (p.active) { charLight = glm::vec4(15.0f, 0.0f, 0.0f, 0.0f) / 15.0f; break; }

        const size_t boneMark = m_charBoneTransforms.size();

        // Part-count LOD by distance. Bone transforms always come from the
        // full-resolution groups (the animation path only updates those); the LOD level
        // supplies decimated offset/scale/color/surface for the same bone groups.
        const int lod = lodForDistanceSq(candidates[ci].distSq);
        const CharacterBlob& blob = getCharacterBlob(ch, lod);

        // Per-frame work is now only the bone matrices — one per group, ~20 per
        // character — appended in the blob's group order so a local index + boneBase
        // resolves correctly.
        const uint32_t boneBase = static_cast<uint32_t>(m_charBoneTransforms.size());

        // blob.groupOrder is always a SUBSEQUENCE of getPartGroups() order (both LOD and
        // full-res blobs are built by walking that list), so the two can be matched in
        // lockstep. An id->group map here cost 1024 unordered_map allocations per frame.
        bool boneOk = true;
        {
            const auto& groups = ch->getPartGroups();
            size_t gi = 0;
            for (int gid : blob.groupOrder) {
                while (gi < groups.size() && groups[gi].boneGroupId != gid) ++gi;
                if (gi >= groups.size() || groups[gi].partIndices.empty()) { boneOk = false; break; }
                const auto& first = charParts[groups[gi].partIndices[0]];
                // Camera-relative rendering (docs/CameraRelativeRendering.md): the GPU sees
                // (world - camera) so bone transforms stay float-exact at continental
                // coordinates — this is THE fix for the per-voxel character speckle.
                m_charBoneTransforms.push_back(
                    glm::translate(glm::mat4(1.0f), camera->relativeTo(glm::dvec3(first.worldPos)))
                    * glm::mat4_cast(first.worldRot));
                if (trackBones) {
                    // Last frame's matrix for this bone (relative to last frame's camera). A bone
                    // with no record (new character, new LOD group) counts as still in the world.
                    const glm::mat4& now = m_charBoneTransforms.back();
                    glm::mat4 before = now;
                    before[3] += glm::vec4(m_taa.velCameraDelta, 0.0f);
                    auto last = m_charBonesLast.find(ch);
                    if (last != m_charBonesLast.end())
                        for (const auto& rec : last->second)
                            if (rec.first == gid) { before = rec.second; break; }
                    m_charBonePrev.push_back(before);
                    m_charBonesNow[ch].emplace_back(gid, now);
                }
                ++gi;
            }
        }

        if (boneOk && !blob.instances.empty()) {
            // The instance payload is static, so this is a bulk copy rather than a
            // per-part gather out of the fat RagdollPart array. insert() copies into
            // uninitialized storage; resize()+memcpy would value-initialize all 186k
            // elements first and then immediately overwrite them.
            const size_t base = instanceData.size();
            instanceData.insert(instanceData.end(),
                                blob.instances.begin(), blob.instances.end());
            // Keep the cached blob immutable: only this frame's copied owner slice receives the
            // proximity fade, avoiding a partsVersion bump and blob rebuild as wall collision
            // changes the boom from frame to frame.
            if (candidates[ci].ownerAlpha < 1.0f) {
                for (size_t i = base; i < instanceData.size(); ++i)
                    instanceData[i].color.a *= candidates[ci].ownerAlpha;
            }

            // Per-group spans for the shadow pass (which still draws per bone group).
            // Precomputed in the blob — deriving them here would rescan every instance.
            //
            // Translucent characters are skipped here: the shadow pass has no
            // blending, so a ghost at alpha 0.4 would throw the same solid
            // shadow as a living body. That measured true the first time this
            // shipped (drawn_shadow counted ghost, specter AND orc), so the
            // exclusion belongs in this list, not in the main draw split.
            const bool castsShadow = !ch->isTranslucent() && candidates[ci].shadowVisible;
            for (size_t g = 0; castsShadow && g < blob.groupSpans.size(); ++g) {
                const auto& span = blob.groupSpans[g];
                CharacterBatch b;
                b.model         = m_charBoneTransforms[boneBase + g];
                b.bakedLight    = charLight;
                b.firstInstance = static_cast<uint32_t>(base + span.first);
                b.instanceCount = span.second;
                b.charIndex     = static_cast<int>(ci);
                m_charBatches.push_back(b);
            }
        }

        if (!boneOk) {
            instanceData.resize(instanceMark);
            m_charBatches.resize(batchMark);
            m_charBoneTransforms.resize(boneMark);
            if (trackBones) { m_charBonePrev.resize(boneMark); m_charBonesNow.erase(ch); }
            continue;
        }

        if (instanceData.size() > instanceCapacity ||
            m_charBoneTransforms.size() > vulkanDevice->getMaxCharacterBones()) {
            instanceData.resize(instanceMark);      // capacity retained, no realloc
            m_charBatches.resize(batchMark);
            m_charBoneTransforms.resize(boneMark);
            if (trackBones) { m_charBonePrev.resize(boneMark); m_charBonesNow.erase(ch); }
            ++m_charStats.dropped;
            ++consecutiveDrops;
            continue;
        }
        consecutiveDrops = 0;

        // All of this character's parts are contiguous, and each carries its own bone
        // index — so the main pass draws the whole character in one call.
        const uint32_t charInstances =
            static_cast<uint32_t>(instanceData.size() - instanceMark);
        if (charInstances > 0) {
            CharacterDraw draw;
            draw.firstInstance = static_cast<uint32_t>(instanceMark);
            draw.instanceCount = charInstances;
            draw.bakedLight    = charLight;
            draw.charIndex     = static_cast<int>(ci);
            draw.boneBase      = boneBase;
            draw.translucent   = ch->isTranslucent() || candidates[ci].ownerAlpha < 1.0f;
            m_charDrawsMain.push_back(draw);
        }

        const uint32_t groupsAdded = static_cast<uint32_t>(m_charBatches.size() - batchMark);
        m_charVisibleMain[ci]   = candidates[ci].mainVisible   ? 1 : 0;
        m_charVisibleShadow[ci] = candidates[ci].shadowVisible ? 1 : 0;
        // Main pass = 1 draw per character; shadow pass is still 1 per bone group.
        if (candidates[ci].mainVisible)   { ++m_charStats.drawnMain;   m_charStats.drawCallsMain   += 1; }
        if (candidates[ci].shadowVisible) { ++m_charStats.drawnShadow; m_charStats.drawCallsShadow += groupsAdded; }
    }

    if (m_charStats.dropped > 0) {
        static uint32_t s_lastDropped = 0;
        if (m_charStats.dropped != s_lastDropped) {
            s_lastDropped = m_charStats.dropped;
            LOG_WARN_FMT("RenderCoordinator",
                "Character instance buffer full — " << m_charStats.dropped << " of "
                << candidates.size() << " visible characters not rendered (capacity "
                << instanceCapacity << " parts). Raise the character instance budget.");
        }
    }
    if (instanceData.empty()) { m_charBonesLast.clear(); return; }

    m_charStats.partsBatched = static_cast<uint32_t>(instanceData.size());
    m_charInstanceHighWater  = std::max(m_charInstanceHighWater, instanceData.size());

    // ONE upload per frame, shared by the shadow pass, the main pass and the mirror
    // pass. Each pass previously rebuilt and re-uploaded byte-identical data.
    vulkanDevice->updateCharacterInstanceBuffer(instanceData);
    // Mover velocity pass: the same buffer also carries last frame's matrices and two rows of frame
    // data, when the resolve is on, last frame is usable and it all fits.
    const size_t boneCount = m_charBoneTransforms.size();
    if (trackBones && m_taa.velValid && m_charBonePrev.size() == boneCount &&
        boneCount * 2 + 2 <= vulkanDevice->getMaxCharacterBones()) {
        m_charBoneUpload.clear();
        m_charBoneUpload.reserve(boneCount * 2 + 2);
        m_charBoneUpload.insert(m_charBoneUpload.end(), m_charBoneTransforms.begin(), m_charBoneTransforms.end());
        m_charBoneUpload.insert(m_charBoneUpload.end(), m_charBonePrev.begin(), m_charBonePrev.end());
        m_charBoneUpload.push_back(m_taa.velPrevViewProj);
        glm::mat4 meta(0.0f);
        meta[0] = glm::vec4(m_taa.jitter, m_taa.velPrevJitter);
        meta[1] = glm::vec4(static_cast<float>(windowManager->getWidth()), static_cast<float>(windowManager->getHeight()), 0.0f, 0.0f);
        m_charBoneUpload.push_back(meta);
        m_charPrevOffset = static_cast<uint32_t>(boneCount);
        m_charMetaIndex = static_cast<uint32_t>(boneCount * 2);
        m_charVelocityReady = true;
        vulkanDevice->updateCharacterBoneBuffer(currentFrame, m_charBoneUpload);
    } else {
        vulkanDevice->updateCharacterBoneBuffer(currentFrame, m_charBoneTransforms);
    }
    if (trackBones) std::swap(m_charBonesLast, m_charBonesNow);
    else m_charBonesLast.clear();
}

void RenderCoordinator::renderInstancedCharacters(VkCommandBuffer commandBuffer,
        const glm::mat4& viewProj, VkPipeline pipeline, CharacterPassVisibility visibility,
        bool translucentPass) {
    if (m_charDrawsMain.empty()) return;

    vkCmdBindPipeline(commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
    vulkanDevice->bindCharacterInstanceBuffer(commandBuffer);
    vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getInstancedCharacterLayout());

    // One draw per CHARACTER — each instance looks its own bone matrix up in the SSBO,
    // so the ~20 per-bone-group draws this used to emit collapse into one. The instance
    // carries a LOCAL bone index and the draw supplies boneBase, which is what lets the
    // per-character instance blob be cached across frames even though the frame's bone
    // layout changes.
    struct PushConsts { glm::mat4 viewProj; glm::vec4 bakedLight; uint32_t boneBase; } pushConsts;
    pushConsts.viewProj = viewProj;

    for (const auto& draw : m_charDrawsMain) {
        // The mirror pass reflects an arbitrary view, so it takes everything batched
        // (All) rather than re-culling against a third frustum.
        if (visibility == CharacterPassVisibility::Main &&
            (draw.charIndex < 0 || !m_charVisibleMain[draw.charIndex])) continue;
        // Opaque and translucent characters share one instance buffer but need
        // different pipelines, so each pass skips the other's characters.
        if (draw.translucent != translucentPass) continue;

        pushConsts.bakedLight = draw.bakedLight;
        pushConsts.boneBase   = draw.boneBase;
        vkCmdPushConstants(commandBuffer, renderPipeline->getInstancedCharacterLayout(),
                           VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PushConsts), &pushConsts);
        vkCmdDraw(commandBuffer, 36, draw.instanceCount, 0, draw.firstInstance);
    }
}

void RenderCoordinator::renderEntities(VkCommandBuffer commandBuffer) {
    bool hasEntities = entities && !entities->empty();
    bool hasNPCs = m_npcManager && m_npcManager->getNPCCount() > 0;
    if (!hasEntities && !hasNPCs) return;

    // Collect non-instanced (standard) entities. Instanced characters (player + animated
    // NPCs) are drawn by renderInstancedCharacters(), which is shared with the mirror
    // reflection pass so characters appear in mirrors too.
    std::vector<Scene::Entity*> standardEntities;
    if (hasEntities) {
        for (const auto& entity : *entities) {
            if (!dynamic_cast<Scene::AnimatedVoxelCharacter*>(entity.get()))
                standardEntities.push_back(entity.get());
        }
    }

    // Instanced characters in the main pass (main camera view-projection).
    const glm::mat4 mainViewProj = cachedProjectionMatrix * cachedViewMatrix;
    {
        GPU_PROFILE_SCOPE(gpuProfiler.get(), commandBuffer, "Characters");
        gpuProfiler->beginPipelineStats(commandBuffer, GpuProfiler::STATS_SLOT_CHARACTER);
        renderInstancedCharacters(commandBuffer, mainViewProj,
                                  renderPipeline->getInstancedCharacterPipeline(),
                                  CharacterPassVisibility::Main);
        // Translucent characters (incorporeal undead) after the opaque ones, so
        // they blend against a finished scene. Their pipeline leaves depth
        // WRITE off, and they are kept out of the shadow batch list, so they
        // cast no shadow.
        if (renderPipeline->getTranslucentInstancedCharacterPipeline() != VK_NULL_HANDLE)
            renderInstancedCharacters(commandBuffer, mainViewProj,
                                      renderPipeline->getTranslucentInstancedCharacterPipeline(),
                                      CharacterPassVisibility::Main, true);
        gpuProfiler->endPipelineStats(commandBuffer, GpuProfiler::STATS_SLOT_CHARACTER);
    }

    renderPipeline->bindCharacterPipeline(commandBuffer);
    vulkanDevice->bindDescriptorSets(currentFrame, renderPipeline->getCharacterLayout());

    for (const auto& entity : standardEntities) {
        auto ragdollChar = dynamic_cast<Scene::RagdollCharacter*>(entity);
        if (ragdollChar) {
            ragdollChar->render(this);
            continue;
        }

        // Fallback generic entity rendering
        {
            glm::mat4 model = glm::mat4(1.0f);
            const glm::mat4& viewProj = mainViewProj;
            glm::vec4 color = glm::vec4(1.0f);

            struct PushConsts {
                glm::mat4 model;
                glm::mat4 viewProj;
                glm::vec4 color;
            } pushConsts;
            
            pushConsts.model = model;
            pushConsts.viewProj = viewProj;
            pushConsts.color = color;
            
            vkCmdPushConstants(commandBuffer, renderPipeline->getCharacterLayout(), VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(PushConsts), &pushConsts);
            
            // Draw cube (36 vertices generated in shader)
            vkCmdDraw(commandBuffer, 36, 1, 0, 0);
        }
    }
}

// ============================================================================
// Screenshot Capture
// ============================================================================

void RenderCoordinator::setScreenshotCaptureEnabled(bool enabled) {
    if (m_screenshotCaptureEnabled == enabled) return;
    m_screenshotCaptureEnabled = enabled;
    if (!enabled) destroyScreenshotReadbackResources(true);
}

void RenderCoordinator::destroyScreenshotReadbackResources(bool waitForGpu) {
    if (!vulkanDevice) return;
    VkDevice device = vulkanDevice->getDevice();
    if (device == VK_NULL_HANDLE) return;

    const bool hasResources = std::any_of(
        m_screenshotReadbacks.begin(), m_screenshotReadbacks.end(),
        [](const ScreenshotReadback& rb) {
            return rb.buffer != VK_NULL_HANDLE || rb.memory != VK_NULL_HANDLE;
        });
    if (waitForGpu && hasResources) vkDeviceWaitIdle(device);

    for (auto& rb : m_screenshotReadbacks) {
        if (rb.buffer != VK_NULL_HANDLE) vkDestroyBuffer(device, rb.buffer, nullptr);
        if (rb.memory != VK_NULL_HANDLE) vkFreeMemory(device, rb.memory, nullptr);
        rb = {};
    }
    m_screenshotReadbackExtent = {0, 0};
    m_screenshotReadbackBytes = 0;
    m_hasScreenshotReadback = false;
}

bool RenderCoordinator::ensureScreenshotReadbackResources() {
    if (!m_screenshotCaptureEnabled || !vulkanDevice) return false;
    const VkExtent2D extent = vulkanDevice->getSwapChainExtent();
    if (extent.width == 0 || extent.height == 0) return false;
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(extent.width) * extent.height * 4;
    if (m_screenshotReadbacks[0].buffer != VK_NULL_HANDLE &&
        m_screenshotReadbacks[1].buffer != VK_NULL_HANDLE &&
        m_screenshotReadbackExtent.width == extent.width &&
        m_screenshotReadbackExtent.height == extent.height &&
        m_screenshotReadbackBytes == bytes) {
        return true;
    }

    destroyScreenshotReadbackResources(true);
    try {
        for (auto& rb : m_screenshotReadbacks) {
            vulkanDevice->createBuffer(
                bytes,
                VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                rb.buffer,
                rb.memory);
        }
    } catch (const std::exception& e) {
        LOG_ERROR("RenderCoordinator", "Could not allocate screenshot readback buffers: {}", e.what());
        destroyScreenshotReadbackResources(false);
        m_screenshotCaptureEnabled = false;   // a capture request re-enables it (retry), see captureScreenshot
        m_screenshotAllocFailed = true;
        return false;
    }

    m_screenshotReadbackExtent = extent;
    m_screenshotReadbackBytes = bytes;
    LOG_INFO("RenderCoordinator", "Screenshot readback enabled: {}x{} (two frame slots)",
             extent.width, extent.height);
    return true;
}

void RenderCoordinator::recordScreenshotReadback(VkCommandBuffer commandBuffer,
                                                 uint32_t frameSlot,
                                                 VkImage swapchainImage) {
    if (commandBuffer == VK_NULL_HANDLE || swapchainImage == VK_NULL_HANDLE ||
        frameSlot >= m_screenshotReadbacks.size() ||
        !ensureScreenshotReadbackResources()) {
        return;
    }

    VkImageMemoryBarrier toTransfer{};
    toTransfer.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    toTransfer.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    toTransfer.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toTransfer.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    toTransfer.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toTransfer.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    toTransfer.image = swapchainImage;
    toTransfer.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    toTransfer.subresourceRange.levelCount = 1;
    toTransfer.subresourceRange.layerCount = 1;
    vkCmdPipelineBarrier(commandBuffer,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &toTransfer);

    VkBufferImageCopy region{};
    region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    region.imageSubresource.layerCount = 1;
    region.imageExtent = {m_screenshotReadbackExtent.width,
                          m_screenshotReadbackExtent.height, 1};
    vkCmdCopyImageToBuffer(commandBuffer,
                           swapchainImage,
                           VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                           m_screenshotReadbacks[frameSlot].buffer,
                           1, &region);

    VkImageMemoryBarrier toPresent = toTransfer;
    toPresent.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    toPresent.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
    toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    vkCmdPipelineBarrier(commandBuffer,
                         VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
                         0, 0, nullptr, 0, nullptr, 1, &toPresent);

    m_lastScreenshotReadbackSlot = frameSlot;
    m_hasScreenshotReadback = true;
}

glm::mat4 RenderCoordinator::getWorldViewMatrix() const {
    // Absolute (eye-at-camera) view for CPU-side world->screen projection.
    // The cached render matrix is camera-RELATIVE, so it must never be used
    // for this — see getCachedViewMatrix's note.
    return camera ? camera->getViewMatrix() : glm::mat4(1.0f);
}

glm::uvec2 RenderCoordinator::getSwapChainSize() const {
    if (!vulkanDevice) return {0, 0};
    const VkExtent2D e = vulkanDevice->getSwapChainExtent();
    return {e.width, e.height};
}

std::vector<uint8_t> RenderCoordinator::captureScreenshot() {
    // Say WHY there is no picture (feedback 2026-12-17: a bare "Screenshot capture failed" 500 after a cold restart).
    if (!vulkanDevice) {
        m_screenshotError = "no Vulkan device";
        return {};
    }
    const VkExtent2D swapExtent = vulkanDevice->getSwapChainExtent();
    if (swapExtent.width == 0 || swapExtent.height == 0) {
        m_screenshotError = "the window is minimized (zero-size swapchain): restore it and retry";
        return {};
    }
    if (!m_screenshotCaptureEnabled) {
        // A failed readback allocation turned capture off; turn it back on so the next frame retries.
        m_screenshotCaptureEnabled = true;
        m_screenshotError = m_screenshotAllocFailed
                                ? "the screenshot readback buffers could not be allocated (GPU memory); retrying on the next frame"
                                : "screenshot capture was off; enabled now - retry after the next frame";
        return {};
    }
    if (!m_hasScreenshotReadback || m_lastScreenshotReadbackSlot >= m_screenshotReadbacks.size()) {
        m_screenshotError = "no frame has been drawn with capture enabled yet (engine still booting?) - retry shortly";
        LOG_WARN("RenderCoordinator", "Screenshot requested before an enabled frame was available");
        return {};
    }
    m_screenshotError.clear();

    VkDevice device = vulkanDevice->getDevice();
    const uint32_t width = m_screenshotReadbackExtent.width;
    const uint32_t height = m_screenshotReadbackExtent.height;
    VkFormat format = vulkanDevice->getSwapChainImageFormat();

    // The transfer was recorded before presentation in the owning frame. Wait for that ordinary
    // frame submission, then read its host-coherent slot; never issue work against an image already
    // owned by the presentation engine. Waiting the entire device would also drain the dedicated
    // asynchronous water queue, which is unrelated to this image, so drain only the queues that
    // rendered/presented the swapchain.
    vkQueueWaitIdle(vulkanDevice->getGraphicsQueue());
    if (vulkanDevice->getPresentQueue() != vulkanDevice->getGraphicsQueue())
        vkQueueWaitIdle(vulkanDevice->getPresentQueue());
    const auto& readback = m_screenshotReadbacks[m_lastScreenshotReadbackSlot];

    // Map the completed frame's readback buffer.
    void* data = nullptr;
    if (vkMapMemory(device, readback.memory, 0, m_screenshotReadbackBytes, 0, &data) != VK_SUCCESS || !data) {
        LOG_ERROR("RenderCoordinator", "Could not map screenshot readback buffer");
        m_screenshotError = "could not map the screenshot readback buffer";
        return {};
    }

    // Convert BGRA → RGBA (swapchain uses VK_FORMAT_B8G8R8A8_SRGB)
    std::vector<uint8_t> pixels(width * height * 4);
    const uint8_t* src = static_cast<const uint8_t*>(data);

    bool isBGRA = (format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_B8G8R8A8_UNORM);
    if (isBGRA) {
        for (uint32_t i = 0; i < width * height; ++i) {
            pixels[i * 4 + 0] = src[i * 4 + 2]; // R ← B
            pixels[i * 4 + 1] = src[i * 4 + 1]; // G ← G
            pixels[i * 4 + 2] = src[i * 4 + 0]; // B ← R
            pixels[i * 4 + 3] = src[i * 4 + 3]; // A ← A
        }
    } else {
        std::memcpy(pixels.data(), src, pixels.size());
    }

    vkUnmapMemory(device, readback.memory);

    LOG_INFO("RenderCoordinator", "Screenshot captured: {}x{} pixels", width, height);
    return pixels;
}

void RenderCoordinator::wireItemEffects(Core::ItemEffectSystem& fx) {
    fx.setVfxSystem(getVfxSystem());
    fx.setLightCallbacks(
        [this](const glm::vec3& pos, const glm::vec3& color, float intensity, float radius) -> int {
            PointLight pl;
            pl.position = pos;
            pl.color = color;
            pl.intensity = intensity;
            pl.radius = radius;
            return lightManager.addPointLight(LightSource::ItemEffect, pl);
        },
        [this](int lightId, const glm::vec3& pos) { lightManager.updatePointLightPosition(lightId, pos); },
        [this](int lightId) { lightManager.removeLight(lightId); });
}

glm::vec3 RenderCoordinator::skyMoonToward() const {
    for (size_t i = 0; i < m_skyBodies.bodies.size() && i < m_skyBodies.directions.size(); ++i)
        if (!m_skyBodies.bodies[i].emissive) return glm::normalize(m_skyBodies.directions[i]);
    return glm::normalize(-m_dayNightCycle.getMoonDirection());
}

std::vector<std::string> RenderCoordinator::applyRenderSettings(const nlohmann::json& render) {
    std::vector<std::string> warnings;
    const CharacterLodDefaults def;
    float shadow = 0.0f, cull = def.cullDistance, lod1 = def.lod1Distance, lod2 = def.lod2Distance;
    if (!render.is_null() && !render.is_object()) warnings.push_back("render must be an object");
    int maxPointLights = static_cast<int>(MAX_POINT_LIGHTS);
    if (render.is_object()) {
        for (auto it = render.begin(); it != render.end(); ++it) {
            if (it.key() == "maxPointLights") {   // the per-frame point-light upload budget (LightManager::setPointBudget)
                if (!it->is_number_integer() || it->get<int>() < 0 || it->get<int>() > static_cast<int>(MAX_POINT_LIGHTS))
                    warnings.push_back("render.maxPointLights must be an integer 0-" + std::to_string(MAX_POINT_LIGHTS));
                else
                    maxPointLights = it->get<int>();
                continue;
            }
            float* into = it.key() == "characterShadowDistance" ? &shadow
                        : it.key() == "characterCullDistance"   ? &cull
                        : it.key() == "characterLod1Distance"   ? &lod1
                        : it.key() == "characterLod2Distance"   ? &lod2 : nullptr;
            if (!into) {
                warnings.push_back("render." + it.key() + " is not a supported key (characterShadowDistance, "
                                   "characterCullDistance, characterLod1Distance, characterLod2Distance, "
                                   "maxPointLights)");
                continue;
            }
            if (!it->is_number() || it->get<float>() < 0.0f) {
                warnings.push_back("render." + it.key() + " must be a number >= 0 metres");
                continue;
            }
            *into = it->get<float>();
        }
    }
    setCharacterShadowDistance(shadow);
    setCharacterCullDistance(cull);
    setCharacterLodDistances(lod1, lod2);
    lightManager.setPointBudget(maxPointLights);
    return warnings;
}

nlohmann::json RenderCoordinator::renderSettingsJson() const {
    return {{"characterShadowDistance", m_charShadowDistance}, {"characterCullDistance", m_charCullDistance},
            {"characterLod1Distance", m_charLod1Distance}, {"characterLod2Distance", m_charLod2Distance},
            {"maxPointLights", lightManager.pointBudget()}};
}

} // namespace Graphics
} // namespace Phyxel
