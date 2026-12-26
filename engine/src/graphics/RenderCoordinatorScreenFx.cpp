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
    const bool fogOn = q.fogEnabled && q.fogDensity > 0.0f && !measuring && postProcessor->fxAvailable(Fx::Fog);
    const bool shaftsOn = fogOn && q.shaftsEnabled && postProcessor->fxAvailable(Fx::Shafts);
    postProcessor->setFxEnabled(Fx::Fog, fogOn);
    postProcessor->setFxEnabled(Fx::Shafts, shaftsOn);
    fx.fogA = glm::vec4(q.fogDensity, q.fogHeight, q.fogFalloff, q.fogAnisotropy);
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

    // P3c soft local-light shadows: read by voxel.frag's light loops. The frame counter moves the
    // jitter; it is held while effect time is frozen so two captures of one pose match (G5).
    static uint32_t s_fxFrame = 0;
    if (!s_effectTimeFrozen) ++s_fxFrame;
    fx.lights = glm::vec4((q.lightsSoftShadows && !measuring) ? 1.0f : 0.0f, 1.0f /* the reference's shadow_softness */,
                          static_cast<float>(s_fxFrame & 4095u), 0.0f);

    vulkanDevice->updateScreenFx(currentFrame, fx);
    m_fxPrev.viewProj = viewProj;
    m_fxPrev.camera = camNow;
    m_fxPrev.have = true;
}

} // namespace Graphics
} // namespace Phyxel
