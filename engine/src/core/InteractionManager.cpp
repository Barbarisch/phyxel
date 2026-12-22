#include "core/InteractionManager.h"
#include "core/HealthComponent.h"
#include "core/EntityRegistry.h"
#include "core/PlacedObjectManager.h"
#include "core/InteractionProfileManager.h"
#include "core/interactions/SeatInteractionHandler.h"
#include "core/interactions/DoorInteractionHandler.h"
#include "core/interactions/NPCInteractionHandler.h"
#include "scene/NPCEntity.h"
#include "utils/Logger.h"
#include <algorithm>
#include <cmath>

namespace Phyxel {
namespace Core {

// --- Legacy callback setters: delegate to the appropriate handler in the registry ---

void InteractionManager::setInteractCallback(InteractCallback callback) {
    if (m_handlerRegistry) {
        if (auto* h = dynamic_cast<NPCInteractionHandler*>(m_handlerRegistry->getHandler("npc"))) {
            h->setInteractCallback(std::move(callback));
            return;
        }
    }
    // Fallback: store locally if no registry yet (will be wired later)
    m_fallbackNPCCallback = std::move(callback);
}

bool InteractionManager::interactWith(Scene::NPCEntity* npc) {
    if (!npc) return false;

    // setInteractCallback() forwards to the registered NPC handler once the
    // registry exists.  The test API calls this method directly, so looking
    // only at the legacy fallback callback made named-NPC interaction silently
    // fail in every modern generated game.
    if (m_handlerRegistry) {
        if (auto* h = dynamic_cast<NPCInteractionHandler*>(m_handlerRegistry->getHandler("npc"))) {
            InteractionContext ctx;
            ctx.npc = npc;
            h->execute(ctx);
            return true;
        }
    }

    if (!m_fallbackNPCCallback) return false;
    m_fallbackNPCCallback(npc);
    return true;
}

void InteractionManager::setSeatCallback(SeatCallback callback) {
    if (m_handlerRegistry) {
        if (auto* h = dynamic_cast<SeatInteractionHandler*>(m_handlerRegistry->getHandler("seat"))) {
            h->setSeatCallback(std::move(callback));
            return;
        }
    }
    m_fallbackSeatCallback = std::move(callback);
}

void InteractionManager::setDoorCallback(DoorCallback callback) {
    if (m_handlerRegistry) {
        if (auto* h = dynamic_cast<DoorInteractionHandler*>(m_handlerRegistry->getHandler("door_handle"))) {
            h->setDoorCallback(std::move(callback));
            return;
        }
    }
    m_fallbackDoorCallback = std::move(callback);
}

bool InteractionManager::hasDoorCallback() const {
    if (m_handlerRegistry) {
        if (auto* h = dynamic_cast<DoorInteractionHandler*>(m_handlerRegistry->getHandler("door_handle"))) {
            return true;  // Handler exists
        }
    }
    return false;
}

// --- Build typeData JSON from seat-specific fields on InteractionPoint ---

nlohmann::json InteractionManager::buildSeatTypeData(const InteractionPoint& pt) {
    return {
        {"sitDownOffset",      {pt.worldSitDownOffset.x,     pt.worldSitDownOffset.y,     pt.worldSitDownOffset.z}},
        {"sittingIdleOffset",  {pt.worldSittingIdleOffset.x, pt.worldSittingIdleOffset.y, pt.worldSittingIdleOffset.z}},
        {"sitStandUpOffset",   {pt.worldSitStandUpOffset.x,  pt.worldSitStandUpOffset.y,  pt.worldSitStandUpOffset.z}},
        {"sitBlendDuration",   pt.sitBlendDuration},
        {"seatHeightOffset",   pt.seatHeightOffset}
    };
}

void InteractionManager::update(float dt, const glm::vec3& playerPos,
                                const glm::vec3& playerFront) {
    m_candidates.clear();
    if (m_cooldownTimer > 0.0f) m_cooldownTimer -= dt;

    const glm::vec3 flatFront(playerFront.x, 0.0f, playerFront.z);
    const bool hasFront = glm::dot(flatFront, flatFront) > 0.001f;
    const glm::vec3 front = hasFront ? glm::normalize(flatFront) : glm::vec3(0.0f);
    auto score = [&](const glm::vec3& target, float radius, int priority,
                     float& distance, float& alignment) {
        const glm::vec3 delta = target - playerPos;
        distance = glm::length(delta);
        const glm::vec3 flatDelta(delta.x, 0.0f, delta.z);
        alignment = hasFront && glm::dot(flatDelta, flatDelta) > 0.001f
            ? glm::dot(front, glm::normalize(flatDelta)) : 0.0f;
        const float view = hasFront
            ? glm::clamp((alignment + 1.0f) * 0.5f, 0.0f, 1.0f) : 0.5f;
        const float proximity = 1.0f - glm::clamp(
            distance / std::max(radius, 0.01f), 0.0f, 1.0f);
        // Priority is a tie-breaker, never an override for what the player faces.
        return view * 4.0f + proximity * 3.0f + priority * 0.005f;
    };
    auto isOccluded = [&](const glm::vec3& target) {
        return m_occlusionTest && m_occlusionTest(
            playerPos + glm::vec3(0.0f, 1.4f, 0.0f),
            target + glm::vec3(0.0f, 0.2f, 0.0f));
    };

    if (m_registry) {
        int priority = 50;
        float defaultRadius = 3.0f;
        if (m_handlerRegistry) {
            if (auto* handler = m_handlerRegistry->getHandler("npc")) {
                priority = handler->getPriority();
                defaultRadius = handler->getDefaultRadius();
            }
        }
        for (const auto& [id, entity] : m_registry->getEntitiesByType("npc")) {
            auto* npc = dynamic_cast<Scene::NPCEntity*>(entity);
            if (!npc || !npc->isInteractable()) continue;
            if (auto* health = npc->getHealthComponent(); health && !health->isAlive()) continue;
            const float radius = npc->getInteractionRadius() > 0.0f
                ? npc->getInteractionRadius() : defaultRadius;
            const glm::vec3 target = npc->getPosition();
            if (glm::distance(target, playerPos) >= radius || isOccluded(target)) continue;

            TargetCandidate candidate;
            candidate.key = "npc\x1f" + id;
            candidate.type = "npc";
            candidate.id = id;
            candidate.name = npc->getName();
            candidate.promptText = "Talk to " + npc->getName();
            candidate.worldPos = target;
            candidate.npc = npc;
            candidate.score = score(target, radius, priority,
                                    candidate.distance, candidate.viewAlignment);
            m_candidates.push_back(std::move(candidate));
        }
    }

    if (m_placedObjects && m_handlerRegistry) {
        for (const auto& [type, handler] : m_handlerRegistry->getHandlers()) {
            if (type == "npc") continue;
            const float defaultRadius = handler->getDefaultRadius();
            const int priority = handler->getPriority();
            for (const auto& result : m_placedObjects->findFreePointsEx(
                     playerPos, playerFront, defaultRadius, type)) {
                const PlacedObject* object = m_placedObjects->get(result.objectId);
                if (!object) continue;
                const InteractionPoint* point = nullptr;
                for (const auto& candidatePoint : object->interactionPoints) {
                    if (candidatePoint.pointId != result.pointId) continue;
                    if (candidatePoint.supportsArchetype(m_playerArchetype))
                        point = &candidatePoint;
                    break;
                }
                if (!point || isOccluded(point->worldPos)) continue;

                TargetCandidate candidate;
                candidate.key = type + "\x1f" + result.objectId + "\x1f" + result.pointId;
                candidate.type = type;
                candidate.id = result.objectId;
                candidate.pointId = result.pointId;
                InteractionContext promptContext;
                promptContext.objectId = result.objectId;
                promptContext.pointId = result.pointId;
                promptContext.templateName = object->templateName;
                promptContext.worldPos = point->worldPos;
                promptContext.facingYaw = point->facingYaw;
                promptContext.objectRotation = point->objectRotation;
                promptContext.playerArchetype = m_playerArchetype;
                if (!handler->isAvailable(promptContext)) continue;
                candidate.name = point->promptText.empty()
                    ? handler->getPrompt(promptContext) : point->promptText;
                candidate.promptText = candidate.name;
                candidate.worldPos = point->worldPos;
                candidate.placed.found = true;
                candidate.placed.type = type;
                candidate.placed.objectId = result.objectId;
                candidate.placed.pointId = result.pointId;
                candidate.placed.templateName = object->templateName;
                candidate.placed.worldPos = point->worldPos;
                candidate.placed.facingYaw = point->facingYaw;
                candidate.placed.objectRotation = point->objectRotation;
                candidate.placed.promptText = point->promptText;
                candidate.placed.priority = priority;
                candidate.placed.typeData = type == "seat"
                    ? buildSeatTypeData(*point) : nlohmann::json::object();
                const float radius = point->interactionRadius > 0.0f
                    ? point->interactionRadius : defaultRadius;
                candidate.score = score(candidate.worldPos, radius, priority,
                                        candidate.distance, candidate.viewAlignment);
                m_candidates.push_back(std::move(candidate));
            }
        }
    }

    std::sort(m_candidates.begin(), m_candidates.end(), [](const auto& a, const auto& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.key < b.key;
    });

    const TargetCandidate* selected = nullptr;
    if (m_targetLocked) {
        auto locked = std::find_if(m_candidates.begin(), m_candidates.end(),
            [&](const auto& candidate) { return candidate.key == m_lockedTargetKey; });
        if (locked != m_candidates.end()) selected = &*locked;
        else clearTargetLock();
    }
    if (!selected && !m_candidates.empty()) {
        selected = &m_candidates.front();
        auto previous = std::find_if(m_candidates.begin(), m_candidates.end(),
            [&](const auto& candidate) { return candidate.key == m_selectedKey; });
        constexpr float kSelectionHysteresis = 0.6f;
        if (previous != m_candidates.end() && previous->key != selected->key &&
            selected->score < previous->score + kSelectionHysteresis)
            selected = &*previous;
    }
    applyCandidate(selected);
}

void InteractionManager::applyCandidate(const TargetCandidate* candidate) {
    m_nearestNPC = nullptr;
    m_nearest.clear();
    m_activePromptText.clear();
    m_activePromptWorldPos = glm::vec3(0.0f);
    m_selectedTargetId.clear();
    m_selectedTargetPointId.clear();
    m_selectedTargetType.clear();
    m_selectedTargetName.clear();
    m_selectedTargetScore = 0.0f;
    if (!candidate) {
        m_selectedKey.clear();
        return;
    }
    m_selectedKey = candidate->key;
    m_selectedTargetId = candidate->id;
    m_selectedTargetPointId = candidate->pointId;
    m_selectedTargetType = candidate->type;
    m_selectedTargetName = candidate->name;
    m_selectedTargetScore = candidate->score;
    m_activePromptText = candidate->promptText;
    m_activePromptWorldPos = candidate->worldPos;
    if (candidate->npc) m_nearestNPC = candidate->npc;
    else m_nearest = candidate->placed;
}

bool InteractionManager::cycleTarget(int direction) {
    if (m_candidates.size() < 2) return false;
    auto current = std::find_if(m_candidates.begin(), m_candidates.end(),
        [&](const auto& candidate) { return candidate.key == m_selectedKey; });
    std::ptrdiff_t index = current == m_candidates.end()
        ? 0 : std::distance(m_candidates.begin(), current);
    const std::ptrdiff_t count = static_cast<std::ptrdiff_t>(m_candidates.size());
    index = (index + (direction < 0 ? -1 : 1) + count) % count;
    m_targetLocked = true;
    m_lockedTargetKey = m_candidates[static_cast<size_t>(index)].key;
    applyCandidate(&m_candidates[static_cast<size_t>(index)]);
    return true;
}

bool InteractionManager::lockSelectedTarget() {
    if (m_selectedKey.empty()) return false;
    m_targetLocked = true;
    m_lockedTargetKey = m_selectedKey;
    return true;
}

void InteractionManager::clearTargetLock() {
    m_targetLocked = false;
    m_lockedTargetKey.clear();
    m_selectedKey.clear();
}

void InteractionManager::clearCache() {
    clearTargetLock();
    m_candidates.clear();
    applyCandidate(nullptr);
}

void InteractionManager::forgetNPC(const Scene::NPCEntity* npc) {
    if (!npc) return;
    bool held = m_nearestNPC == npc;
    for (const auto& c : m_candidates) held = held || c.npc == npc;
    if (held) clearCache();   // the next update re-selects from the live NPCs
}

void InteractionManager::tryInteract(Scene::Entity* playerEntity) {
    // NOTE: plain {} only — this logger prints "{:.3f}"-style specs literally
    // and then MISALIGNS the remaining args (burned us twice).
    LOG_WARN("InteractionManager", "tryInteract: cooldown={} nearNPC={} nearType='{}' nearObj='{}'",
             m_cooldownTimer, (m_nearestNPC != nullptr),
             m_nearest.found ? m_nearest.type : "",
             m_nearest.found ? m_nearest.objectId : "");
    // Diagnostic sweep when nothing was in range: dump every "npc"-typed
    // entity with distance/cast/radius so a dead interact is explainable
    // from the log alone (the Hearthvale Bram case).
    if (!m_nearestNPC && m_registry && playerEntity) {
        for (const auto& [id, entity] : m_registry->getEntitiesByType("npc")) {
            auto* npc = dynamic_cast<Scene::NPCEntity*>(entity);
            const glm::vec3 d = entity->getPosition() - playerEntity->getPosition();
            LOG_WARN("InteractionManager", "  npc '{}': dist={} castOK={} radius={}",
                     id, glm::length(d), (npc != nullptr),
                     npc ? npc->getInteractionRadius() : -1.0f);
        }
    }
    if (m_cooldownTimer > 0.0f) { LOG_WARN("InteractionManager", "  -> blocked by cooldown"); return; }

    // Determine if NPC wins priority
    int npcPriority = 50;
    if (m_handlerRegistry) {
        if (auto* h = m_handlerRegistry->getHandler("npc"))
            npcPriority = h->getPriority();
    }

    bool npcWins = m_nearestNPC && (!m_nearest.found || npcPriority >= m_nearest.priority);

    if (npcWins) {
        m_cooldownTimer = INTERACT_COOLDOWN;
        // Dispatch through NPC handler if registered, else use fallback
        if (m_handlerRegistry) {
            if (auto* h = m_handlerRegistry->getHandler("npc")) {
                InteractionContext ctx;
                ctx.npc = m_nearestNPC;
                ctx.playerEntity = playerEntity;
                ctx.playerArchetype = m_playerArchetype;
                ctx.worldPos = m_nearestNPC->getPosition();
                h->execute(ctx);
                return;
            }
        }
        // Fallback (no registry or no NPC handler)
        LOG_INFO("InteractionManager", "Player interacting with NPC '{}'", m_nearestNPC->getName());
        if (auto* behavior = m_nearestNPC->getBehavior()) {
            behavior->onInteract(playerEntity);
        }
        if (m_fallbackNPCCallback) {
            m_fallbackNPCCallback(m_nearestNPC);
        }
        return;
    }

    if (m_nearest.found && m_handlerRegistry) {
        if (auto* handler = m_handlerRegistry->getHandler(m_nearest.type)) {
            m_cooldownTimer = INTERACT_COOLDOWN;

            InteractionContext ctx;
            ctx.objectId = m_nearest.objectId;
            ctx.pointId = m_nearest.pointId;
            ctx.templateName = m_nearest.templateName;
            ctx.playerEntity = playerEntity;
            ctx.worldPos = m_nearest.worldPos;
            ctx.facingYaw = m_nearest.facingYaw;
            ctx.objectRotation = m_nearest.objectRotation;
            ctx.playerArchetype = m_playerArchetype;
            ctx.typeData = m_nearest.typeData;

            handler->execute(ctx);

            m_nearest.clear();
            return;
        }
    }
}

void InteractionManager::triggerInteraction(Scene::NPCEntity* npc) {
    if (!npc) return;
    LOG_INFO("InteractionManager", "API-triggered interaction with NPC '{}'", npc->getName());
    interactWith(npc);
}

void InteractionManager::releaseSeat(const std::string& occupantId) {
    if (m_placedObjects) {
        m_placedObjects->releaseAllByOccupant(occupantId);
    }
}

} // namespace Core
} // namespace Phyxel
