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

    vulkanDevice->updateScreenFx(currentFrame, fx);
    m_fxPrev.viewProj = viewProj;
    m_fxPrev.camera = camNow;
    m_fxPrev.have = true;
}

} // namespace Graphics
} // namespace Phyxel
