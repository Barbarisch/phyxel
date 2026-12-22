#include "core/CombatSystem.h"
#include "scene/behaviors/RangedWeaponBehavior.h"

#include "ai/TacticalSpace.h"
#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/NPCEntity.h"
#include "utils/Logger.h"

#include <cmath>

namespace Phyxel {
namespace Scene {

const char* RangedWeaponBehavior::stateName() const {
    switch (m_state) {
        case State::Seek: return "Seek";
        case State::Close: return "Close";
        case State::Hold: return "Hold";
        case State::Retreat: return "Retreat";
        case State::Draw: return "Draw";
        case State::Aim: return "Aim";
        case State::Release: return "Release";
    }
    return "?";
}

std::string RangedWeaponBehavior::acquireTarget(NPCContext& ctx,
                                                 const glm::vec3& selfPos) const {
    if (!ctx.entityRegistry || !ctx.self) return {};
    std::string best;
    float bestD2 = m_aggroRange * m_aggroRange;
    auto consider = [&](const char* type) {
        for (const auto& [id, entity] : ctx.entityRegistry->getEntitiesByType(type)) {
            if (!entity || entity == ctx.self || !ctx.self->hostileTo(*entity)) continue;
            const auto* hp = entity->getHealthComponent();
            if (!hp || !hp->isAlive()) continue;
            const glm::vec3 d = entity->getPosition() - selfPos;
            const float d2 = d.x * d.x + d.z * d.z;
            if (d2 < bestD2) { bestD2 = d2; best = id; }
        }
    };
    consider("animated");
    consider("npc");
    return best;
}

void RangedWeaponBehavior::update(float dt, NPCContext& ctx) {
    if (!ctx.self) return;
    auto* npc = dynamic_cast<NPCEntity*>(ctx.self);
    auto* character = npc ? npc->getAnimatedCharacter() : nullptr;
    if (character && character->isIncapacitated()) return;
    if (ctx.combatSystem && ctx.combatSystem->isActionBlocked(ctx.selfId)) {   // a condition (W4)
        ctx.self->setMoveVelocity(glm::vec3(0.0f));
        return;
    }

    if (!m_publishedFaction) {
        m_publishedFaction = true;
        if (!m_faction.empty()) ctx.self->setFaction(m_faction);
    }
    m_cooldownTimer = std::max(0.0f, m_cooldownTimer - dt);
    const glm::vec3 selfPos = ctx.self->getPosition();

    auto* target = ctx.entityRegistry && !m_targetId.empty()
        ? ctx.entityRegistry->getEntity(m_targetId) : nullptr;
    if (!target || !target->getHealthComponent() ||
        !target->getHealthComponent()->isAlive()) {
        m_targetId = acquireTarget(ctx, selfPos);
        target = ctx.entityRegistry && !m_targetId.empty()
            ? ctx.entityRegistry->getEntity(m_targetId) : nullptr;
    }

    auto drive = [&](float forward) {
        if (character) character->setControlInput(forward, 0.0f, 0.0f);
        else ctx.self->setMoveVelocity(glm::vec3(0.0f));
    };
    if (!target) {
        m_state = State::Seek;
        drive(0.0f);
        return;
    }

    glm::vec3 toTarget = target->getPosition() - selfPos;
    toTarget.y = 0.0f;
    const float distance = glm::length(toTarget);
    if (distance > m_aggroRange * 1.3f) {
        m_targetId.clear();
        m_state = State::Seek;
        drive(0.0f);
        return;
    }
    const glm::vec3 direction = distance > 1e-4f
        ? toTarget / distance : glm::vec3(0.0f, 0.0f, 1.0f);
    if (character && distance > 1e-4f)
        character->setFacingYaw(std::atan2(direction.x, direction.z));

    const bool visible = !m_chunks ||
        AI::TacticalSpace::canSee(*m_chunks, selfPos + glm::vec3(0.0f, 1.0f, 0.0f),
                                  target->getPosition() + glm::vec3(0.0f, 0.9f, 0.0f));
    auto publishPose = [&](const char* semantic) {
        if (m_poseHook) m_poseHook(ctx.selfId, m_weaponId, m_targetId, semantic);
    };
    if (m_state == State::Draw || m_state == State::Aim || m_state == State::Release) {
        drive(0.0f);
        if (!visible || distance > m_aggroRange) {
            m_state = State::Close;
            m_actionTimer = 0.0f;
            publishPose("ranged_stance");
            return;
        }
        m_actionTimer = std::max(0.0f, m_actionTimer - dt);
        if (m_actionTimer > 0.0f) return;
        if (m_state == State::Draw) {
            m_state = State::Aim;
            m_actionTimer = 0.14f;
            publishPose("ranged_aim");
            return;
        }
        if (m_state == State::Aim) {
            m_state = State::Release;
            m_actionTimer = 0.08f;
            publishPose("ranged_release");
            if (m_fireHook && m_fireHook(ctx.selfId, m_weaponId, m_targetId)) {
                m_cooldownTimer = std::max(0.05f, m_fireCooldown);
                LOG_INFO("RangedWeaponAI", "{} releases {} at {}", ctx.selfId,
                         m_weaponId, m_targetId);
            }
            return;
        }
        m_state = State::Hold;
        publishPose("ranged_stance");
        return;
    }
    if (!visible || distance > m_preferredRange * 1.2f) {
        m_state = State::Close;
        drive(-m_moveSpeed);
        return;
    }
    if (distance < m_preferredRange * 0.55f) {
        m_state = State::Retreat;
        drive(m_moveSpeed);
    } else {
        m_state = State::Hold;
        drive(0.0f);
    }

    if (m_cooldownTimer <= 0.0f && !m_weaponId.empty() && distance <= m_aggroRange) {
        if (!m_fireHook) {
            if (!m_warnedMissingHook) {
                m_warnedMissingHook = true;
                LOG_WARN("RangedWeaponAI", "{} has ranged weapon '{}' but no fire hook",
                         ctx.selfId, m_weaponId);
            }
            return;
        }
        m_state = State::Draw;
        m_actionTimer = 0.10f;
        publishPose("ranged_draw");
    }
}

} // namespace Scene
} // namespace Phyxel
