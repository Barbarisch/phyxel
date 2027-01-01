#include "core/RealTimePlayerCombat.h"
#include <cstdio>

#include "core/AttackResolver.h"
#include "core/CombatDirector.h"
#include "core/CombatSystem.h"
#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "core/ItemRegistry.h"
#include "core/WeaponStrike.h"
#include "scene/Entity.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace Phyxel {
namespace Core {

namespace {
float horizontalDistance(const glm::vec3& a, const glm::vec3& b) {
    const float x = a.x - b.x;
    const float z = a.z - b.z;
    return std::sqrt(x * x + z * z);
}

bool alive(Scene::Entity* value) {
    if (!value) return false;
    const auto* health = value->getHealthComponent();
    return !health || health->isAlive();
}
} // namespace

const char* RealTimePlayerCombat::stateName(State value) {
    switch (value) {
        case State::Idle:        return "idle";
        case State::Approaching: return "approaching";
        case State::Attacking:   return "attacking";
    }
    return "unknown";
}

bool RealTimePlayerCombat::active() const {
    return director_ && director_->inCombat() &&
           director_->mode() == CombatMode::RealTime;
}

Scene::Entity* RealTimePlayerCombat::entity(const std::string& id) const {
    return registry_ && !id.empty() ? registry_->getEntity(id) : nullptr;
}

bool RealTimePlayerCombat::liveEnemy(const std::string& id) const {
    Scene::Entity* value = entity(id);
    if (!active() || id.empty() || id == playerId_ || !alive(value)) return false;
    // CombatDirector records encounter allegiance in real-time mode even though
    // it has no initiative tracker. Reject allies and entities outside the
    // encounter rather than letting an action-queue click damage bystanders.
    return director_->isCombatant(playerId_) && director_->isCombatant(id) &&
           director_->isPlayerSide(playerId_) && !director_->isPlayerSide(id);
}

ITurnActorBody* RealTimePlayerCombat::body() {
    Scene::Entity* player = entity(playerId_);
    if (!player || !bodyProvider_) {
        body_ = nullptr;
        return nullptr;
    }
    body_ = bodyProvider_(player);
    return body_;
}

void RealTimePlayerCombat::setSelectedTarget(const std::string& targetId) {
    selectedTargetId_ = liveEnemy(targetId) ? targetId : std::string();
}

std::string RealTimePlayerCombat::nearestEnemy() const {
    Scene::Entity* player = entity(playerId_);
    if (!player || !active() || !registry_) return {};
    std::string best;
    float bestDistance = std::numeric_limits<float>::max();
    for (const auto& [id, value] : registry_->getEntitiesByType("npc")) {
        if (!liveEnemy(id)) continue;
        const float distance = horizontalDistance(player->getPosition(), value->getPosition());
        if (distance < bestDistance) {
            bestDistance = distance;
            best = id;
        }
    }
    return best;
}

bool RealTimePlayerCombat::queueSelectedAttack() {
    if (!liveEnemy(selectedTargetId_)) setSelectedTarget(nearestEnemy());
    return queueAttack(selectedTargetId_);
}

bool RealTimePlayerCombat::queueAttack(const std::string& targetId) {
    if (!liveEnemy(targetId) || !body()) return false;
    if (queuedCount() >= maxQueuedActions_) return false;
    selectedTargetId_ = targetId;
    QueuedAction action;
    action.sequence = nextActionSequence_++;
    action.targetId = targetId;
    queue_.push_back(action);
    emit("queued", targetId);
    return true;
}

void RealTimePlayerCombat::emit(std::string type, const std::string& targetId,
                                float damage, std::string reason) {
    events_.push_back(Event{nextEventSequence_++, std::move(type), targetId, damage,
                            std::move(reason)});
    if (events_.size() > kMaxEvents)
        events_.erase(events_.begin(), events_.begin() + (events_.size() - kMaxEvents));
}

void RealTimePlayerCombat::clearQueue(const std::string& reason) {
    if (body_) body_->stop();
    if (busy()) emit("cancelled", current_.targetId, 0.0f, reason);
    queue_.clear();
    current_ = {};
    state_ = State::Idle;
    path_.clear();
    pathIndex_ = 0;
    attackSawActive_ = false;
    attackTimer_ = 0.0f;
    haveLastBodyPos_ = false;
    LOG_DEBUG("RealTimeCombat", "Player action queue cleared ({})", reason);
}

bool RealTimePlayerCombat::setPaused(bool value) {
    if (value && !active()) return false;
    paused_ = value;
    if (paused_ && body()) body_->stop();
    emit(paused_ ? "paused" : "resumed", selectedTargetId_);
    return true;
}

bool RealTimePlayerCombat::inReach(const glm::vec3& targetPos) const {
    return body_ && horizontalDistance(body_->position(), targetPos) <=
        reachFeet_ * kUnitsPerFoot + 1e-4f;
}

bool RealTimePlayerCombat::beginApproach(Scene::Entity& target, bool recovery) {
    state_ = State::Approaching;
    path_.clear();
    pathIndex_ = 0;
    const glm::vec3 from = body_->position();
    glm::vec3 toTarget = target.getPosition() - from;
    toTarget.y = 0.0f;
    const float distance = glm::length(toTarget);
    glm::vec3 destination = target.getPosition();
    if (distance > 1e-4f)
        destination -= toTarget / distance * (reachFeet_ * kUnitsPerFoot * 0.72f);
    if (pathProvider_) {
        path_ = pathProvider_(from, destination);
        if (path_.empty()) return false;
    } else {
        path_.push_back(destination);
    }
    approachRouteLength_ = 0.0f;
    glm::vec3 previous = from;
    for (const glm::vec3& waypoint : path_) {
        approachRouteLength_ += horizontalDistance(previous, waypoint);
        previous = waypoint;
    }
    approachAttemptWalked_ = 0.0f;
    if (recovery) ++approachReplans_;
    haveLastBodyPos_ = false;
    noProgressTimer_ = 0.0f;
    // The route in the event (readback for a route that goes somewhere unexpected): from, waypoints, to.
    auto fmt = [](const glm::vec3& p) {
        char b[64];
        std::snprintf(b, sizeof b, "(%.2f,%.2f,%.2f)", p.x, p.y, p.z);
        return std::string(b);
    };
    std::string route = "from " + fmt(from) + " via";
    for (const glm::vec3& w : path_) route += " " + fmt(w);
    emit("approach", current_.targetId, 0.0f, route);
    return true;
}

void RealTimePlayerCombat::beginAttack(Scene::Entity& target) {
    body_->stop();
    body_->beginAttack(target.getPosition());
    state_ = State::Attacking;
    attackSawActive_ = false;
    attackTimer_ = 0.0f;
    emit("attack_started", current_.targetId);
}

void RealTimePlayerCombat::beginNext() {
    while (!queue_.empty()) {
        current_ = queue_.front();
        queue_.pop_front();
        Scene::Entity* target = entity(current_.targetId);
        if (!liveEnemy(current_.targetId) || !target) {
            emit("cancelled", current_.targetId);
            current_ = {};
            continue;
        }
        if (!body()) {
            emit("cancelled", current_.targetId);
            current_ = {};
            return;
        }
        approachReplans_ = 0;
        if (inReach(target->getPosition())) beginAttack(*target);
        else if (!beginApproach(*target)) {
            cancelCurrent("no approach route");
            continue;
        }
        return;
    }
    current_ = {};
    state_ = State::Idle;
}

void RealTimePlayerCombat::finishAttack(Scene::Entity* target) {
    if (!alive(target)) {
        emit("cancelled", current_.targetId);
        return;
    }
    // Real-time-with-pause uses the same attack math and damage funnel as the
    // initiative controller. The default +20 makes the authored study slice
    // deterministic; definitions can tune it down for ordinary RPG rolls.
    // The wielded item's weapon block, when it has one (docs/WeaponProperties.md).
    if (weaponItemProvider_) {
        const std::string itemId = weaponItemProvider_();
        const ItemDefinition* def = itemId.empty() ? nullptr : ItemRegistry::instance().getItem(itemId);
        if (def && def->weapon.is_object()) {
            const WeaponProfile weapon = combat_ ? combat_->weaponFor(entity(playerId_), itemId)
                                                 : WeaponProfile::parse(def->weapon);
            if (weapon.isWeapon()) {
                DamageResistances resistances;
                StrikeContext ctx = CombatSystem::strikeContextFor(entity(playerId_), *target, false, resistances);
                ctx.mode = "turn";                       // a queued attack always rolls (KOTOR)
                ctx.attackerAttackBonus = attackBonus_;
                if (combat_) combat_->decorateStrikeContext(ctx, playerId_, current_.targetId);
                const auto penalty = CombatSystem::applyRequirementPenalty(ctx, weapon, entity(playerId_));
                const StrikeResult strike = WeaponStrike::resolve(weapon, ctx);
                nlohmann::json sj = strike.toJson();
                if (!penalty.empty()) sj["requirementPenalty"] = penalty;
                sj["item"] = itemId;
                if (!strike.hit) {
                    emit("miss", current_.targetId);
                    events_.back().strike = sj;
                    return;
                }
                DamageType type = damageType_;
                for (const auto& part : strike.parts) {
                    if (!part.knownType) continue;
                    try { type = damageTypeFromString(part.type.c_str()); } catch (...) {}
                    break;
                }
                float dealt = 0.0f;
                if (combat_) {
                    auto event = combat_->applyDamage(target, current_.targetId, float(strike.total), playerId_, type);
                    dealt = event.actualDamage;
                } else if (auto* health = target->getHealthComponent()) {
                    const float before = health->getHealth();
                    health->takeDamage(float(strike.total));
                    dealt = before - health->getHealth();
                }
                if (combat_) sj["conditionsApplied"] = combat_->applyOnHit(strike, playerId_, current_.targetId, itemId);
                emit("hit", current_.targetId, dealt);
                events_.back().strike = sj;
                return;
            }
        }
    }
    const DiceExpression damage = DiceExpression::parse(damageDice_);
    const auto resolved = AttackResolver::resolveAttack(
        attackBonus_, 10, damage, damageType_, DamageResistance::Normal,
        false, false, dice_);
    if (!resolved.hit) {
        emit("miss", current_.targetId);
        return;
    }
    if (combat_) {
        const auto event = combat_->applyDamage(
            target, current_.targetId, static_cast<float>(resolved.finalDamage),
            playerId_, damageType_);
        emit("hit", current_.targetId, event.actualDamage);
    } else if (auto* health = target->getHealthComponent()) {
        const float before = health->getHealth();
        health->takeDamage(static_cast<float>(resolved.finalDamage));
        emit("hit", current_.targetId, before - health->getHealth());
    }
}

void RealTimePlayerCombat::cancelCurrent(const std::string& reason) {
    if (body_) body_->stop();
    if (busy()) emit("cancelled", current_.targetId, 0.0f, reason);
    LOG_DEBUG("RealTimeCombat", "Action {} cancelled ({})", current_.sequence, reason);
    current_ = {};
    state_ = State::Idle;
    path_.clear();
    pathIndex_ = 0;
    haveLastBodyPos_ = false;
}

void RealTimePlayerCombat::resetInactive() {
    if (busy() || !queue_.empty()) clearQueue("encounter inactive");
    paused_ = false;
    selectedTargetId_.clear();
}

void RealTimePlayerCombat::tick(float dt) {
    if (!active()) {
        resetInactive();
        return;
    }
    Scene::Entity* player = entity(playerId_);
    if (!alive(player) || !body()) {
        clearQueue("player unavailable");
        return;
    }
    if (paused_) return;
    if (state_ == State::Idle) beginNext();
    if (state_ == State::Idle) return;

    Scene::Entity* target = entity(current_.targetId);
    if (!liveEnemy(current_.targetId) || !target) {
        cancelCurrent("target unavailable");
        beginNext();
        return;
    }

    if (state_ == State::Approaching) {
        if (inReach(target->getPosition())) {
            beginAttack(*target);
            return;
        }
        if (pathIndex_ >= path_.size()) {
            if (approachReplans_ >= kMaxApproachReplans ||
                !beginApproach(*target, true)) {
                cancelCurrent("approach route exhausted");
                beginNext();
            }
            return;
        }
        const glm::vec3 position = body_->position();
        if (horizontalDistance(position, path_[pathIndex_]) <= kArrivalEpsilon) {
            ++pathIndex_;
            if (pathIndex_ >= path_.size()) {
                if (approachReplans_ >= kMaxApproachReplans ||
                    !beginApproach(*target, true)) {
                    cancelCurrent("approach route exhausted");
                    beginNext();
                }
                return;
            }
        }
        const float moved = body_->stepToward(path_[pathIndex_], dt);
        approachAttemptWalked_ += moved;
        if (moved <= 1e-4f) noProgressTimer_ += dt;
        else noProgressTimer_ = 0.0f;
        if (noProgressTimer_ >= kApproachStallTimeout) {
            body_->stop();
            if (approachReplans_ >= kMaxApproachReplans ||
                !beginApproach(*target, true)) {
                cancelCurrent("approach stalled after replans");
                beginNext();
            }
            return;
        }
        const float attemptBudget = std::max(2.0f, approachRouteLength_ * 1.5f + 1.0f);
        if (approachAttemptWalked_ > attemptBudget) {
            body_->stop();
            if (approachReplans_ >= kMaxApproachReplans ||
                !beginApproach(*target, true)) {
                cancelCurrent("approach exceeded route budget");
                beginNext();
            }
        }
        return;
    }

    if (state_ == State::Attacking) {
        attackTimer_ += dt;
        if (body_->isAttacking()) attackSawActive_ = true;
        else if (attackSawActive_ || attackTimer_ >= kAttackTimeout) {
            finishAttack(target);
            current_ = {};
            state_ = State::Idle;
            attackSawActive_ = false;
            attackTimer_ = 0.0f;
            beginNext();
        }
    }
}

nlohmann::json RealTimePlayerCombat::telemetry(uint64_t since, size_t limit) const {
    nlohmann::json out = {
        {"active", active()},
        {"paused", paused_},
        {"state", stateName(state_)},
        {"selected_target", selectedTargetId_},
        {"queued", queuedCount()},
        {"max_queued", maxQueuedActions_},
        {"current_target", current_.targetId},
        {"latest_sequence", nextEventSequence_ > 0 ? nextEventSequence_ - 1 : 0},
    };
    nlohmann::json events = nlohmann::json::array();
    for (const Event& event : events_) {
        if (event.sequence <= since) continue;
        events.push_back({
            {"sequence", event.sequence}, {"type", event.type},
            {"target_id", event.targetId}, {"damage", event.damage},
            {"reason", event.reason},
            {"strike", event.strike},
        });
        if (events.size() >= limit) break;
    }
    out["events"] = std::move(events);
    return out;
}

} // namespace Core
} // namespace Phyxel
