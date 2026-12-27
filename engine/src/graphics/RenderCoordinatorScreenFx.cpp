// Screen effects, the per-frame side (LookQualityPlan P3-P7): fills the ScreenFx block (set 0 binding
// 14) from the quality knobs and last frame's matrices, and tells the PostProcessor which passes run.
// Everything here is off at the default tier, and a measuring view (tone-map curve 0, a shadow debug
// mode) turns every effect off for that frame (guardrail G5).
#include <glm/gtc/matrix_transform.hpp>
#include "graphics/RenderCoordinator.h"
#include "graphics/PostProcessor.h"
#include "graphics/Camera.h"
#include "vulkan/VulkanDevice.h"
#include "core/QualitySettings.h"
#include "ui/WindowManager.h"
#include "core/ChunkManager.h"
#include "core/WorldStorage.h"
#include "core/WorldGenerator.h"
#include "utils/Logger.h"
#include <chrono>
#include <cmath>

namespace Phyxel {
namespace Graphics {

void RenderCoordinator::saveWeatherState() {
    auto* ws = chunkManager ? chunkManager->getWorldStorage() : nullptr;
    if (!ws || !ws->getDb()) return;
    // A world nobody ever gave weather stores nothing (and an old row is cleared when weather is reset).
    if (!m_weather.frame().owned && ws->getMeta("weather_state").empty()) return;
    ws->setMeta("weather_state", m_weather.frame().owned ? m_weather.saveState().dump() : std::string());
}

void RenderCoordinator::updateScreenFx(const glm::mat4& view, const glm::mat4& proj) {
    if (!postProcessor || !vulkanDevice) return;
    // Weather housekeeping that needs the world: restore a saved weather when a world database
    // appears, and tell the weather which biome the viewer stands in (for automatic weather).
    if (chunkManager) {
        auto* ws = chunkManager->getWorldStorage();
        void* db = ws ? static_cast<void*>(ws->getDb()) : nullptr;
        if (db != m_weatherDb) {
            m_weatherDb = db;
            if (db) {
                const std::string saved = ws->getMeta("weather_state");
                if (!saved.empty()) {
                    const auto j = nlohmann::json::parse(saved, nullptr, false);
                    if (!j.is_discarded() && m_weather.restoreState(j))
                        LOG_INFO("Weather", "restored the saved weather: " + m_weather.presetName());
                }
            }
        }
        if (m_weather.automatic() && (m_weatherBiomeTick++ % 120u) == 0u && camera) {
            std::string biome;
            if (WorldGenerator* gen = chunkManager->getStreamingGenerator()) {
                const glm::vec3 p = camera->getPosition();
                const auto col = gen->sampleSurface(static_cast<int>(std::floor(p.x)), static_cast<int>(std::floor(p.z)));
                const auto& biomes = gen->getBiomes();
                if (col.biomeIndex >= 0 && col.biomeIndex < static_cast<int>(biomes.size())) biome = biomes[col.biomeIndex].name;
            }
            m_weather.setBiome(biome);
        }
    }
    using Fx = PostProcessor::FxId;
    const auto& q = Core::QualitySettings::instance().knobs();
    const bool measuring = (m_tonemapCurve == 0) || (vulkanDevice->getDebugShadowMode() != 0);

    Vulkan::VulkanDevice::ScreenFxUBO fx{};
    const glm::dmat4 viewProj = glm::dmat4(proj) * glm::dmat4(view);
    const glm::dvec3 camNow = camera ? glm::dvec3(camera->getPosition()) : glm::dvec3(0.0);
    // A jump of more than 16 u in one frame is a cut: last frame's images describe another place.
    const bool usable = m_fxPrev.have && glm::length(camNow - m_fxPrev.camera) < 16.0;
    if (!usable) postProcessor->resetFxHistory();
    fx.invViewProj = glm::mat4(glm::inverse(viewProj));
    fx.prevViewProj = glm::mat4(usable ? m_fxPrev.viewProj : viewProj);
    fx.prevCameraDelta = glm::vec4(usable ? glm::vec3(camNow - m_fxPrev.camera) : glm::vec3(0.0f), usable ? 1.0f : 0.0f);
    const float w = static_cast<float>(windowManager->getWidth()), h = static_cast<float>(windowManager->getHeight());
    fx.screen = glm::vec4(w, h, 1.0f / std::max(w, 1.0f), 1.0f / std::max(h, 1.0f));
    fx.cameraWorld = glm::vec4(glm::vec3(camNow), 0.0f);

    // P3a contact occlusion.
    const bool contactOn = q.aoEnabled && !measuring && postProcessor->fxAvailable(Fx::Contact);
    postProcessor->setFxEnabled(Fx::Contact, contactOn);
    fx.contact = glm::vec4((contactOn && usable && postProcessor->fxImageReady(Fx::Contact, currentFrame)) ? 1.0f : 0.0f,
                           q.aoReach, 1.0f, static_cast<float>(q.aoRays));

    // P4 fog: the composite blends into the scene; the shaft pass feeds it. The reference's fog albedo.
    // WHAT the fog is comes from the world's weather once anything has set it (docs/Weather.md);
    // the fog.* knobs are then only a lab stand-in for a world with no weather. The tier decides
    // cost (shafts), never whether the world's fog exists.
    const Core::WeatherFrame& wx = m_weather.frame();
    const float fogDensity = wx.owned ? wx.fog : q.fogDensity;
    const bool fogOn = (wx.owned || q.fogEnabled) && fogDensity > 0.0f && !measuring && postProcessor->fxAvailable(Fx::Fog);
    const bool shaftsOn = fogOn && q.shaftsEnabled && postProcessor->fxAvailable(Fx::Shafts);
    postProcessor->setFxEnabled(Fx::Fog, fogOn);
    postProcessor->setFxEnabled(Fx::Shafts, shaftsOn);
    fx.fogA = glm::vec4(fogDensity, q.fogHeight, q.fogFalloff, q.fogAnisotropy);
    fx.fogB = glm::vec4(0.82f, 0.86f, 0.92f, q.fogDistance);
    fx.fogC = glm::vec4(q.fogAmbient, fogOn ? 1.0f : 0.0f, shaftsOn ? 1.0f : 0.0f, (shaftsOn && q.localGlow) ? 1.0f : 0.0f);

    // P5 reflections. reflect.environment is the master switch (glossy surfaces reflect the sky);
    // reflect.screen adds the traced image; reflect.fallback shades hits that are not on screen.
    const bool reflectOn = q.reflectEnvironment && !measuring;
    const bool traceOn = reflectOn && q.reflectScreen && postProcessor->fxAvailable(Fx::Reflection);
    postProcessor->setFxEnabled(Fx::Reflection, traceOn);
    postProcessor->setFxPush(Fx::Reflection, glm::vec4(q.reflectFallback ? 1.0f : 0.0f, 1.5f / std::max(m_exposure, 0.01f), 0.0f, 0.0f), glm::vec4(0.0f));
    fx.reflection = glm::vec4(reflectOn ? 1.0f : 0.0f,
                              (traceOn && usable && postProcessor->fxImageReady(Fx::Reflection, currentFrame)) ? 1.0f : 0.0f,
                              0.0f, q.reflectRoughnessMax);

    // P6 ambient. The far cascade: a second probe grid at twice the spacing; its origin rides in
    // spare[0]. The edit boost: when the occupancy reports a LOCAL change (boxes that together span
    // no more than 48 u - an edit, not a chunk streaming in), the probes within reach of it are
    // re-traced every frame for 16 frames at a 0.3 blend (0.05 otherwise).
    m_ambientFarOn = q.ambientFarCascade && m_giProbes && m_giEnabled;
    GiProbeField::s_rays36 = q.ambientRays36;
    // P3b dim-light sampling: a light whose unshadowed share at a fragment is under 4 display steps
    // is traced only some frames (chance = share / threshold, weighted back up), so many dim lights
    // cost few marches. It is noise the temporal resolve averages; off in a measuring view.
    fx.ambient = glm::vec4(m_ambientFarOn ? 1.0f : 0.0f, (q.lightsDimSampling && !measuring) ? 4.0f / 255.0f : 0.0f, 0.0f, 0.0f);
    fx.spare[0] = GiProbeField::gridFor(glm::vec3(camNow), GiProbeField::kFarSpacing);
    if (m_lightOccupancy) {
        const uint64_t rev = m_lightOccupancy->packRevision();
        if (rev != m_ambientOccRevision) {
            std::vector<VoxelLightOccupancyGpu::CubeBox> boxes;
            if (q.ambientEditRefresh && m_ambientOccRevision != 0 &&
                m_lightOccupancy->changesSince(m_ambientOccRevision, boxes) && !boxes.empty()) {
                glm::ivec3 lo = boxes[0].lo, hi = boxes[0].hi;
                for (const auto& b : boxes) { lo = glm::min(lo, b.lo); hi = glm::max(hi, b.hi); }
                const glm::vec3 size = glm::vec3(hi - lo) + 1.0f;
                if (std::max(size.x, std::max(size.y, size.z)) <= 48.0f) {
                    m_ambientBoostSphere = glm::vec4(glm::vec3(lo) + size * 0.5f, glm::length(size) * 0.5f + 16.0f);
                    m_ambientBoostFrames = 16;
                }
            }
            m_ambientOccRevision = rev;
        }
    }
    if (m_ambientBoostFrames > 0) {
        --m_ambientBoostFrames;
        fx.spare[1] = m_ambientBoostSphere;
        fx.spare[2] = glm::vec4(0.3f, 0.0f, 0.0f, 0.0f);
    }

    // P7 weather. The state is the weather.* knobs (the engine does not decide the weather). The cover
    // map is written every frame the weather is on; the scene reads LAST frame's, so the block carries
    // last frame's origin. Its extent is the reference's 96 m; the origin is snapped to a texel.
    {
        // The world's weather when set; else the weather.* lab knobs.
        const float wWet = wx.owned ? wx.wetness : q.weatherWetness, wPud = wx.owned ? wx.puddles : q.weatherPuddles;
        const float wSnow = wx.owned ? wx.snowCover : q.weatherSnow, wRain = wx.owned ? wx.rain : q.weatherRain;
        const float wFall = wx.owned ? wx.snowfall : 0.0f;
        const bool weatherOn = (wx.owned || q.weatherEnabled) && !measuring &&
                               (wWet > 0.0f || wPud > 0.0f || wSnow > 0.0f || wRain > 0.0f || wFall > 0.0f);
        const bool coverOn = weatherOn && postProcessor->fxAvailable(Fx::Cover);
        const bool rainOn = weatherOn && (wRain > 0.0f || wFall > 0.0f) && postProcessor->fxAvailable(Fx::Rain);
        postProcessor->setFxEnabled(Fx::Cover, coverOn);
        postProcessor->setFxEnabled(Fx::Rain, rainOn);
        const float extent = 96.0f, texel = extent / static_cast<float>(PostProcessor::kFxCoverTexels);
        const glm::vec2 minCorner(std::floor((static_cast<float>(camNow.x) - extent * 0.5f) / texel) * texel,
                                  std::floor((static_cast<float>(camNow.z) - extent * 0.5f) / texel) * texel);
        const float camY = static_cast<float>(camNow.y);
        postProcessor->setFxPush(Fx::Cover, glm::vec4(minCorner, extent, camY + 40.0f), glm::vec4(camY - 40.0f, 0.0f, 0.0f, 0.0f));
        static auto s_last = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        const double wdt = std::chrono::duration<double>(now - s_last).count();
        if (!s_effectTimeFrozen) {
            m_fxWeatherTime += std::min(wdt, 0.1);
            m_weather.advance(static_cast<float>(wdt));   // transitions and the ground state (for next frame)
        }
        s_last = now;
        const auto& wind = windSystem.state();
        postProcessor->setFxPush(Fx::Rain, glm::vec4(static_cast<float>(std::fmod(m_fxWeatherTime, 600.0)), wRain, wFall, wx.owned ? wx.wind : 0.0f),
                                 glm::vec4(wind.dir.x, wind.dir.y, 0.0f, 0.0f));
        if (weatherOn) {
            fx.weatherA = glm::vec4(wWet, wPud, wSnow, 0.15f);                  // covered_wetness
            fx.weatherB = glm::vec4(0.92f, 0.94f, 0.98f, wRain);                // snow_color
            const bool coverReady = coverOn && usable && m_fxCoverPrev.w > 0.5f && postProcessor->fxImageReady(Fx::Cover, currentFrame);
            fx.cover = glm::vec4(m_fxCoverPrev.x, m_fxCoverPrev.y, m_fxCoverPrev.z, coverReady ? 1.0f : 0.0f);
        }
        m_fxCoverPrev = coverOn ? glm::vec4(minCorner, extent, 1.0f) : glm::vec4(0.0f);
    }

    // P8 volumetric clouds. WHAT the sky holds is the world's weather (cover follows its overcast
    // value; with no weather set, the clouds.coverage lab knob); the tier decides only whether the
    // volume is marched (clouds.enabled) and how finely. With the march off an overcast sky is a flat
    // grey (sky.frag). The noise offset is the reference's wind (36, 1.5, 12 m/s) turned to the wind
    // direction and scaled by the weather's wind.
    {
        const bool cloudsWanted = q.cloudsEnabled && !measuring && postProcessor->fxAvailable(Fx::Clouds) &&
                                  postProcessor->fxAvailable(Fx::CloudComposite) && !m_skyBodies.fullSphereSpace;
        // Full cover from overcast 0.8 up: at 0.85 (storm) a linear map left blue gaps in a storm sky.
        const float coverage = wx.owned ? glm::mix(0.2f, 1.0f, std::min(wx.overcast / 0.8f, 1.0f)) : q.cloudsCoverage;
        const bool cloudsOn = cloudsWanted && coverage > 0.0f && postProcessor->ensureCloudNoise();
        postProcessor->setFxEnabled(Fx::Clouds, cloudsOn);
        postProcessor->setFxEnabled(Fx::CloudComposite, cloudsOn);
        if (!s_effectTimeFrozen) {
            const auto& wind = windSystem.state();
            const float speed = 38.0f * (wx.owned ? glm::clamp(0.4f + wx.wind / 10.0f, 0.4f, 2.5f) : 1.0f);
            static auto s_cloudLast = std::chrono::steady_clock::now();
            const auto cnow = std::chrono::steady_clock::now();
            const float cdt = std::min(std::chrono::duration<float>(cnow - s_cloudLast).count(), 0.1f);
            s_cloudLast = cnow;
            m_cloudOffset += glm::dvec3(wind.dir.x * speed, 1.5, wind.dir.y * speed) * static_cast<double>(cdt);
            m_cloudOffset = glm::mod(m_cloudOffset, glm::dvec3(240000.0));   // a common multiple of the noise periods
        }
        fx.cloudA = glm::vec4(coverage, 1.0f, 0.75f, 1.0f);              // coverage, density, type, erosion
        fx.cloudB = glm::vec4(1500.0f, 2500.0f, cloudsOn ? 1.0f : 0.0f, 0.0f);   // bottom, thickness
        fx.cloudC = glm::vec4(glm::vec3(m_cloudOffset), 0.0f);
        const float maxSteps = static_cast<float>(q.cloudsSteps);
        // Night: this engine's moonlight and night fill are raised for play, and the night sky is
        // near black, so cloud lit at full strength glows. A quarter keeps them readable as cloud.
        const float cloudNight = glm::mix(0.25f, 1.0f, glm::smoothstep(-0.12f, 0.05f, m_skyStarDir.y));
        postProcessor->setFxPush(Fx::Clouds, glm::vec4(maxSteps, std::max(maxSteps * 0.5f, 4.0f), static_cast<float>(q.cloudsLightSteps), 0.1f),
                                 glm::vec4(m_keyLightClear * (q.cloudsSunScale * cloudNight), q.cloudsAmbientScale * cloudNight));
        // Weather in the air: precipitation cuts visibility at every height (the height fog thins
        // above its datum, so without this a storm's hills stay crisp). Ours, not the reference's:
        // extinction 0.004 /m at full rain or snow, counted over at most 400 m.
        fx.air = glm::vec4(wx.owned ? 0.004f * std::max(wx.rain, wx.snowfall) : 0.0f, 400.0f, wx.owned ? wx.overcast : 0.0f, m_airHazeLum);
    }

    // P3c soft local-light shadows: read by voxel.frag's light loops. The frame counter moves the
    // jitter; it is held while effect time is frozen so two captures of one pose match (G5).
    static uint32_t s_fxFrame = 0;
    if (!s_effectTimeFrozen) ++s_fxFrame;
    m_lightTilesOn = q.lightsTiled;   // not gated on a measuring view: it changes cost, never a pixel
    lightManager.setExtraBudget(m_lightTilesOn ? q.lightsExtraMax : 0);   // the cap past 32 point lights lifts only for tile-walking receivers
    fx.lights = glm::vec4((q.lightsSoftShadows && !measuring) ? 1.0f : 0.0f, 1.0f /* the reference's shadow_softness */,
                          static_cast<float>(s_fxFrame & 4095u), m_lightTilesOn ? 1.0f : 0.0f);

    vulkanDevice->updateScreenFx(currentFrame, fx);
    // Motion blur and depth of field (tone-map pass). Camera motion only: last frame's clip position
    // of this frame's pixel = prevViewProj x translate(camera delta) x invViewProj. Off in a measuring
    // view and on the frame after a cut.
    {
        const glm::dmat4 reproj = usable ? m_fxPrev.viewProj * glm::translate(glm::dmat4(1.0), camNow - m_fxPrev.camera) * glm::inverse(viewProj)
                                         : glm::dmat4(1.0);
        const bool lensOk = !measuring && usable;
        postProcessor->setResolveSharpen(measuring ? 0.0f : q.taaSharpen, measuring ? 0.0f : q.taaSharpenMoving);
        postProcessor->setLens(glm::mat4(reproj), (lensOk && q.motionBlurEnabled) ? q.motionBlurShutter : 0.0f,
                               !measuring && q.dofEnabled, q.dofFocusDistance, q.dofAperture, proj[3][2], proj[2][2]);
    }
    m_fxPrev.viewProj = viewProj;
    m_fxPrev.camera = camNow;
    m_fxPrev.have = true;
}


// P3b tiled light lists. Each uploaded light's bounding sphere (its radius plus its emitter's extent,
// the same reach the receivers test per fragment) is projected through the main camera to a screen
// rectangle, padded by one tile, and its bit is set in every tile of a fixed 64 x 36 grid the rectangle
// touches. A light the camera is inside, or whose sphere crosses the eye plane, reaches every tile.
// The receivers' own distance test still runs, so a tile bit is only ever a reason to SKIP a light:
// the image cannot change, only the cost. Deviations from the plan, stated: the tiles are built on the
// CPU from the sphere alone (no depth range, no compute pass), the grid is 64 x 36 and not 8 x 8
// pixels, and the 32 + 16 upload cap stays.
void RenderCoordinator::updateLightTiles(const glm::mat4& view, const glm::mat4& proj, const LightBufferGPU& lights) {
    using Dev = Vulkan::VulkanDevice;
    static std::vector<glm::uvec4> tiles(Dev::kLightTilesX * Dev::kLightTilesY);
    if (!m_lightTilesOn) return;
    const int TX = Dev::kLightTilesX, TY = Dev::kLightTilesY;
    std::fill(tiles.begin(), tiles.end(), glm::uvec4(0u));
    const glm::mat4 viewProj = proj * view;
    uint64_t bitsSet = 0;
    auto bin = [&](glm::vec3 c, float r, int word, uint32_t bit) {
        int x0 = 0, x1 = TX - 1, y0 = 0, y1 = TY - 1;
        bool all = glm::length(c) <= r * 1.05f + 0.5f;
        if (!all) {
            glm::vec2 lo(1e9f), hi(-1e9f);
            for (int k = 0; k < 8 && !all; ++k) {
                const glm::vec3 p = c + glm::vec3((k & 1) ? r : -r, (k & 2) ? r : -r, (k & 4) ? r : -r);
                const glm::vec4 h = viewProj * glm::vec4(p, 1.0f);
                if (h.w <= 1.0e-3f) { all = true; break; }
                const glm::vec2 uv = glm::vec2(h.x, h.y) / h.w * 0.5f + 0.5f;
                lo = glm::min(lo, uv); hi = glm::max(hi, uv);
            }
            if (!all) {
                if (hi.x < 0.0f || hi.y < 0.0f || lo.x >= 1.0f || lo.y >= 1.0f) return;   // wholly off screen
                x0 = std::clamp(static_cast<int>(std::floor(lo.x * TX)) - 1, 0, TX - 1);
                x1 = std::clamp(static_cast<int>(std::floor(hi.x * TX)) + 1, 0, TX - 1);
                y0 = std::clamp(static_cast<int>(std::floor(lo.y * TY)) - 1, 0, TY - 1);
                y1 = std::clamp(static_cast<int>(std::floor(hi.y * TY)) + 1, 0, TY - 1);
            }
        }
        for (int y = y0; y <= y1; ++y)
            for (int x = x0; x <= x1; ++x) {
                tiles[y * TX + x][word] |= bit;
            }
        bitsSet += static_cast<uint64_t>(x1 - x0 + 1) * static_cast<uint64_t>(y1 - y0 + 1);
    };
    for (uint32_t i = 0; i < lights.numPointLights && i < MAX_POINT_LIGHTS; ++i) {
        const PointLightGPU& L = lights.pointLights[i];
        float reach = glm::length(glm::vec3(L.extentAndPad.y, L.extentAndPad.z, L.extentAndPad.w));
        const int lobes = std::min(static_cast<int>(L.lobeHalfExtent[0].w + 0.5f), static_cast<int>(MAX_POINT_LIGHT_LOBES));
        for (int k = 0; k < lobes; ++k)
            reach = std::max(reach, glm::length(glm::vec3(L.lobeCenterOffset[k])) + glm::length(glm::vec3(L.lobeHalfExtent[k])));
        bin(glm::vec3(L.positionAndRadius), L.positionAndRadius.w + reach, 0, 1u << i);
    }
    for (uint32_t i = 0; i < lights.numSpotLights && i < MAX_SPOT_LIGHTS; ++i) {
        const SpotLightGPU& L = lights.spotLights[i];
        bin(glm::vec3(L.positionAndRadius), L.positionAndRadius.w, 1, 1u << i);
    }
    for (uint32_t i = 0; i < lights.numExtraPointLights && i < MAX_EXTRA_POINT_LIGHTS; ++i) {
        const PointLightGPU& L = lights.extraPointLights[i];
        float reach = glm::length(glm::vec3(L.extentAndPad.y, L.extentAndPad.z, L.extentAndPad.w));
        const int lobes = std::min(static_cast<int>(L.lobeHalfExtent[0].w + 0.5f), static_cast<int>(MAX_POINT_LIGHT_LOBES));
        for (int k = 0; k < lobes; ++k)
            reach = std::max(reach, glm::length(glm::vec3(L.lobeCenterOffset[k])) + glm::length(glm::vec3(L.lobeHalfExtent[k])));
        bin(glm::vec3(L.positionAndRadius), L.positionAndRadius.w + reach, 2 + static_cast<int>(i / 32u), 1u << (i % 32u));
    }
    m_lightTilesMeanPerTile100 = static_cast<int>(bitsSet * 100 / static_cast<uint64_t>(TX * TY));
    vulkanDevice->updateScreenFxLightTiles(currentFrame, viewProj, tiles.data());
}
} // namespace Graphics
} // namespace Phyxel
