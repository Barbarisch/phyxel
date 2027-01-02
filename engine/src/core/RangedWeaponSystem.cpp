#include "core/RangedWeaponSystem.h"

#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "scene/Entity.h"
#include "utils/Logger.h"

#include <algorithm>

namespace Phyxel {
namespace Core {

glm::vec3 RangedWeaponSystem::targetPoint(const RangedShot& shot) const {
    if (shot.trackTarget && m_registry) {
        if (const auto* target = m_registry->getEntity(shot.targetId))
            return target->getPosition() + shot.targetOffset;
    }
    return shot.initialTarget;
}

void RangedWeaponSystem::emit(RangedShotEvent event) {
    event.sequence = ++m_nextEventSequence;
    switch (event.type) {
        case RangedShotEvent::Type::Cue: ++m_cues; break;
        case RangedShotEvent::Type::Launched: ++m_launched; break;
        case RangedShotEvent::Type::Impact:
            ++m_impacts;
            m_damageDealt += event.damage.actualDamage;
            break;
        case RangedShotEvent::Type::Blocked: ++m_blocked; break;
        case RangedShotEvent::Type::Missed: ++m_missed; break;
    }
    if (m_events.size() >= 256) m_events.erase(m_events.begin(), m_events.begin() + 128);
    if (m_onEvent) m_onEvent(event);
    m_events.push_back(std::move(event));
}

void RangedWeaponSystem::recordCue(const std::string& sourceId,
                                   const std::string& targetId,
                                   const std::string& weaponId,
                                   const std::string& cue,
                                   const glm::vec3& position) {
    if (cue.empty()) return;
    RangedShotEvent event;
    event.type = RangedShotEvent::Type::Cue;
    event.sourceId = sourceId;
    event.targetId = targetId;
    event.weaponId = weaponId;
    event.position = position;
    event.cue = cue;
    emit(std::move(event));
}

std::string RangedWeaponSystem::fire(RangedShot shot) {
    if (!m_registry || !m_combat || shot.targetId.empty() || shot.speed <= 0.0f ||
        shot.maxDistance <= 0.0f || shot.damage < 0.0f) return {};
    auto* target = m_registry->getEntity(shot.targetId);
    if (!m_combat->canDamage(target, shot.targetId)) return {};
    // Never at our own side: a ranged NPC that locked onto the player before an encounter gave out sides kept
    // firing at it through the whole fight (EndarSpire2 2027-01-02).
    if (auto* src = m_registry->getEntity(shot.sourceId); src && src->sameCombatSide(*target)) {
        LOG_DEBUG("RangedWeapon", "{} holds fire: {} is on its side", shot.sourceId, shot.targetId);
        return {};
    }

    if (shot.initialTarget == glm::vec3(0.0f))
        shot.initialTarget = target->getPosition() + shot.targetOffset;
    const float distance = glm::length(shot.initialTarget - shot.position);
    if (distance > shot.maxDistance) return {};
    if (m_segmentClear && !m_segmentClear(shot.position, shot.initialTarget)) return {};

    shot.id = "shot_" + std::to_string(++m_nextId);
    shot.speed = std::max(0.1f, shot.speed);
    shot.impactRadius = std::max(0.01f, shot.impactRadius);
    shot.maxDistance = std::max(distance, shot.maxDistance);
    const std::string id = shot.id;
    m_shots.push_back(std::move(shot));
    const RangedShot& live = m_shots.back();
    const std::string visualId = m_onLaunch ? m_onLaunch(live) : std::string{};
    emit({RangedShotEvent::Type::Launched, 0, live.id, live.sourceId,
          live.targetId, live.weaponId, live.position, live.light,
          live.lightRadius, live.lightIntensity, {}, visualId, "", live.trackTarget});
    LOG_INFO("RangedWeapon", "{} fired {} at {}", live.sourceId,
             live.weaponId.empty() ? std::string("ranged weapon") : live.weaponId,
             live.targetId);
    return id;
}

void RangedWeaponSystem::update(float dt) {
    if (dt <= 0.0f || m_shots.empty()) return;
    for (size_t i = 0; i < m_shots.size();) {
        RangedShot& shot = m_shots[i];
        auto* target = m_registry ? m_registry->getEntity(shot.targetId) : nullptr;
        if (!target || !target->getHealthComponent() ||
            !target->getHealthComponent()->isAlive()) {
            emit({RangedShotEvent::Type::Missed, 0, shot.id, shot.sourceId,
                  shot.targetId, shot.weaponId, shot.position, shot.light,
                  shot.lightRadius, shot.lightIntensity, {}});
            m_shots.erase(m_shots.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }

        const glm::vec3 aim = targetPoint(shot);
        glm::vec3 delta = aim - shot.position;
        const float distance = glm::length(delta);
        const float stepLength = shot.speed * dt;
        const glm::vec3 next = distance <= stepLength || distance <= shot.impactRadius
            ? aim : shot.position + delta / std::max(distance, 1e-5f) * stepLength;

        if (m_segmentClear && !m_segmentClear(shot.position, next)) {
            emit({RangedShotEvent::Type::Blocked, 0, shot.id, shot.sourceId,
                  shot.targetId, shot.weaponId, shot.position, shot.light,
                  shot.lightRadius, shot.lightIntensity, {}});
            m_shots.erase(m_shots.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }

        shot.traveled += glm::length(next - shot.position);
        shot.position = next;
        if (distance <= stepLength || distance <= shot.impactRadius) {
            DamageEvent damage;
            auto* src = m_registry ? m_registry->getEntity(shot.sourceId) : nullptr;
            const bool ally = src && target && src->sameCombatSide(*target);   // sides set while in flight
            if (m_combat && !ally && m_combat->canDamage(target, shot.targetId)) {
                glm::vec3 knockback(0.0f);
                if (shot.knockbackForce > 0.0f) {
                    glm::vec3 direction = target->getPosition() - shot.position;
                    direction.y = 0.0f;
                    if (glm::length(direction) > 1e-4f)
                        knockback = glm::normalize(direction) * shot.knockbackForce;
                }
                damage = m_combat->applyDamage(target, shot.targetId, shot.damage,
                                               shot.sourceId, shot.damageType,
                                               knockback);
            }
            emit({RangedShotEvent::Type::Impact, 0, shot.id, shot.sourceId,
                  shot.targetId, shot.weaponId, shot.position, shot.light,
                  shot.lightRadius, shot.lightIntensity, damage});
            m_shots.erase(m_shots.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        if (shot.traveled >= shot.maxDistance) {
            emit({RangedShotEvent::Type::Missed, 0, shot.id, shot.sourceId,
                  shot.targetId, shot.weaponId, shot.position, shot.light,
                  shot.lightRadius, shot.lightIntensity, {}});
            m_shots.erase(m_shots.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++i;
    }
}

void RangedWeaponSystem::clear() {
    m_shots.clear();
    m_events.clear();
    m_nextId = 0;
    m_nextEventSequence = 0;
    m_launched = m_impacts = m_blocked = m_missed = m_cues = 0;
    m_damageDealt = 0.0f;
}

std::vector<RangedShotEvent> RangedWeaponSystem::drainEvents() {
    std::vector<RangedShotEvent> out;
    out.swap(m_events);
    return out;
}

nlohmann::json RangedWeaponSystem::telemetry(uint64_t since, size_t limit) const {
    using json = nlohmann::json;
    const auto typeName = [](RangedShotEvent::Type type) {
        switch (type) {
            case RangedShotEvent::Type::Cue: return "cue";
            case RangedShotEvent::Type::Launched: return "launched";
            case RangedShotEvent::Type::Impact: return "impact";
            case RangedShotEvent::Type::Blocked: return "blocked";
            case RangedShotEvent::Type::Missed: return "missed";
        }
        return "unknown";
    };

    json active = json::array();
    for (const auto& shot : m_shots) {
        active.push_back({
            {"id", shot.id}, {"source_id", shot.sourceId},
            {"target_id", shot.targetId}, {"weapon_id", shot.weaponId},
            {"position", {shot.position.x, shot.position.y, shot.position.z}},
            {"initial_target", {shot.initialTarget.x, shot.initialTarget.y,
                                shot.initialTarget.z}},
            {"traveled", shot.traveled}, {"speed", shot.speed},
            {"light", shot.light}, {"light_radius", shot.lightRadius},
            {"light_intensity", shot.lightIntensity},
            {"color", {shot.color.r, shot.color.g, shot.color.b}},
            {"track_target", shot.trackTarget},
        });
    }

    json events = json::array();
    const size_t boundedLimit = std::min<size_t>(std::max<size_t>(limit, 1), 256);
    for (const auto& event : m_events) {
        if (event.sequence <= since) continue;
        if (events.size() >= boundedLimit) events.erase(events.begin());
        json item = {
            {"sequence", event.sequence}, {"type", typeName(event.type)},
            {"shot_id", event.shotId}, {"source_id", event.sourceId},
            {"target_id", event.targetId}, {"weapon_id", event.weaponId},
            {"position", {event.position.x, event.position.y, event.position.z}},
            {"light", event.light}, {"light_radius", event.lightRadius},
            {"light_intensity", event.lightIntensity},
            {"visual_id", event.visualId},
            {"cue", event.cue},
            {"visual_tracks_target", event.visualTracksTarget},
        };
        if (event.type == RangedShotEvent::Type::Impact)
            item["damage"] = event.damage.toJson();
        events.push_back(std::move(item));
    }

    return {
        {"active_count", m_shots.size()}, {"active", std::move(active)},
        {"last_sequence", m_nextEventSequence},
        {"totals", {{"cues", m_cues}, {"launched", m_launched}, {"impacts", m_impacts},
                    {"blocked", m_blocked}, {"missed", m_missed},
                    {"damage", m_damageDealt}}},
        {"events", std::move(events)},
    };
}

} // namespace Core
} // namespace Phyxel
