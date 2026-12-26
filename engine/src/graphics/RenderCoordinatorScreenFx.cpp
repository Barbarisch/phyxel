// Screen effects, the per-frame side (LookQualityPlan P3-P7): fills the ScreenFx block (set 0 binding
// 14) from the quality knobs and last frame's matrices, and tells the PostProcessor which passes run.
// Everything here is off at the default tier, and a measuring view (tone-map curve 0, a shadow debug
// mode) turns every effect off for that frame (guardrail G5).
#include "graphics/RenderCoordinator.h"
#include "graphics/PostProcessor.h"
#include "graphics/Camera.h"
#include "vulkan/VulkanDevice.h"
#include "core/QualitySettings.h"
#include "ui/WindowManager.h"
#include <chrono>
#include <cmath>

namespace Phyxel {
namespace Graphics {

void RenderCoordinator::updateScreenFx(const glm::mat4& view, const glm::mat4& proj) {
    if (!postProcessor || !vulkanDevice) return;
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
    fx.ambient = glm::vec4(m_ambientFarOn ? 1.0f : 0.0f, 0.0f, 0.0f, 0.0f);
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

    // P3c soft local-light shadows: read by voxel.frag's light loops. The frame counter moves the
    // jitter; it is held while effect time is frozen so two captures of one pose match (G5).
    static uint32_t s_fxFrame = 0;
    if (!s_effectTimeFrozen) ++s_fxFrame;
    m_lightTilesOn = q.lightsTiled;   // not gated on a measuring view: it changes cost, never a pixel
    fx.lights = glm::vec4((q.lightsSoftShadows && !measuring) ? 1.0f : 0.0f, 1.0f /* the reference's shadow_softness */,
                          static_cast<float>(s_fxFrame & 4095u), m_lightTilesOn ? 1.0f : 0.0f);

    vulkanDevice->updateScreenFx(currentFrame, fx);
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
    static std::vector<glm::uvec4> tiles(Dev::kLightTilesX * Dev::kLightTilesY / 2);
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
                const int idx = y * TX + x;
                tiles[idx >> 1][((idx & 1) << 1) + word] |= bit;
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
    m_lightTilesMeanPerTile100 = static_cast<int>(bitsSet * 100 / static_cast<uint64_t>(TX * TY));
    vulkanDevice->updateScreenFxLightTiles(currentFrame, viewProj, tiles.data());
}
} // namespace Graphics
} // namespace Phyxel
