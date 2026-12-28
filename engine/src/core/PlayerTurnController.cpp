#include "core/PlayerTurnController.h"
#include "core/ClickToMove.h"
#include "core/CombatDirector.h"
#include "core/CombatSystem.h"
#include "core/EntityRegistry.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "core/HealthComponent.h"
#include "core/AttackResolver.h"
#include "core/SpellDefinition.h"
#include "core/SpellcasterComponent.h"
#include "core/CharacterSheet.h"
#include "core/MonsterDefinition.h"
#include "scene/Entity.h"
#include "scene/NPCEntity.h"
#include "graphics/Camera.h"
#include "utils/Logger.h"

#include <cmath>

namespace Phyxel {
namespace Core {

static bool ptcAlive(Scene::Entity* e) {
    if (!e) return false;
    auto* hc = e->getHealthComponent();
    return !hc || hc->isAlive();
}

const ActionBudget* PlayerTurnController::budget() const {
    if (!m_bound || !m_director) return nullptr;
    if (auto* p = m_director->initiative().find(m_playerId)) return &p->budget;
    return nullptr;
}

Scene::Entity* PlayerTurnController::lookup(const std::string& id) const {
    return (m_registry && !id.empty()) ? m_registry->getEntity(id) : nullptr;
}

int PlayerTurnController::pseudoAC(Scene::Entity* e) {
    // A stat-block NPC (monsterId, from game.json or spawn_npc/spawn_encounter) has a REAL
    // armor class — use it (G-05). Otherwise fall back to the HP% yardstick below.
    if (auto* npc = dynamic_cast<Scene::NPCEntity*>(e)) {
        if (!npc->getMonsterId().empty())
            if (const MonsterDefinition* def = MonsterRegistry::instance().getMonster(npc->getMonsterId()))
                return def->armorClass;
    }
    // Generic entities have no CharacterSheet — derive AC from HP% (mirrors the
    // enemy AI so both sides use the same yardstick until real sheets are wired).
    auto* hc = e ? e->getHealthComponent() : nullptr;
    if (!hc || hc->getMaxHealth() <= 0.0f) return 10;
    float frac = hc->getHealth() / hc->getMaxHealth();
    return 8 + static_cast<int>(frac * 6.0f);
}

int PlayerTurnController::targetAC(const std::string& targetId) const {
    Scene::Entity* t = lookup(targetId);
    return t ? pseudoAC(t) : 0;
}

float PlayerTurnController::hitChanceVs(const std::string& targetId) const {
    Scene::Entity* t = lookup(targetId);
    if (!ptcAlive(t)) return 0.0f;
    return AttackResolver::hitChance(m_attackBonus, pseudoAC(t));
}

float PlayerTurnController::distanceTo(const std::string& targetId) const {
    Scene::Entity* t = lookup(targetId);
    if (!t) return -1.0f;
    Scene::Entity* p = lookup(m_playerId);
    if (!p) return -1.0f;
    glm::vec3 a = p->getPosition(), b = t->getPosition();
    float dx = a.x - b.x, dz = a.z - b.z;
    return std::sqrt(dx * dx + dz * dz);
}

bool PlayerTurnController::inReachOf(const std::string& targetId) const {
    Scene::Entity* t = lookup(targetId);
    if (!t) return false;
    return m_turnActor.inReach(t->getPosition(), m_reachFeet);
}

void PlayerTurnController::tick(float dt) {
    // Active only in turn-based combat.
    if (!m_director || !m_director->inCombat() || !m_director->isTurnBased()) {
        if (m_bound) unbind();
        return;
    }

    const std::string cur = m_director->currentEntityId();

    // Bind on the player's turn; unbind when it is someone else's turn.
    if (cur == m_playerId && !cur.empty()) {
        Scene::Entity* e = m_registry ? m_registry->getEntity(m_playerId) : nullptr;
        // A DEAD player takes no turns: skip straight past (the host decides whether
        // that is game over or the companions fight on). Before this, a corpse kept
        // attacking and ending turns in Ravenmere run 5 (gap G-38).
        if (e) {
            if (const auto* hc = e->getHealthComponent(); hc && !hc->isAlive()) {
                if (m_bound) unbind();
                m_director->advanceTurn();
                return;
            }
        }
        if (!m_bound) {
            beginPlayerTurn(e);
        }
    } else {
        if (m_bound) unbind();
        return;
    }

    if (!m_bound) return;

    m_turnActor.tick(dt);
    // G-102: arrived from an approach -> swing (or give up if the foe moved away).
    if (!m_approachTargetId.empty() && !m_turnActor.isBusy()) {
        const std::string id = m_approachTargetId;
        m_approachTargetId.clear();
        if (inReachOf(id)) requestAttack(id);
    }

    // Resolve a queued attack once the swing animation completes.
    if (m_resolvingAttack && !m_turnActor.isBusy()) {
        Scene::Entity* t = m_registry ? m_registry->getEntity(m_attackTargetId) : nullptr;
        resolvePlayerAttack(t, m_attackTargetId);
        m_resolvingAttack = false;
        m_attackTargetId.clear();
    }
}

void PlayerTurnController::beginPlayerTurn(Scene::Entity* playerEntity) {
    ITurnActorBody* body = (m_bodyProvider && playerEntity) ? m_bodyProvider(playerEntity) : nullptr;
    ActionBudget* bud = nullptr;
    if (auto* p = m_director->initiative().find(m_playerId)) bud = &p->budget;

    if (body && bud) {
        m_turnActor.begin(body, bud);
        m_bound = true;
        m_resolvingAttack = false;
        m_attackTargetId.clear();
        LOG_DEBUG("PlayerTurn", "Player '{}' turn begun.", m_playerId);
    } else {
        m_bound = false;  // can't drive without a live body + budget
    }
}

void PlayerTurnController::unbind() {
    m_turnActor.end();
    m_bound = false;
    m_resolvingAttack = false;
    m_attackTargetId.clear();
}

bool PlayerTurnController::requestMove(const glm::vec3& worldPoint) {
    if (!m_bound) return false;
    // HOST VETO on where a move may go (Ravenmere G-139). The host forbids the scene-exit
    // regions while an encounter runs, so the player cannot spend their turn walking out of the
    // fight. SceneManager's guard is what actually prevents the transition; this only stops the
    // budget being wasted getting there.
    if (m_destinationFilter && !m_destinationFilter(worldPoint)) {
        LOG_INFO("PlayerTurn", "Move to ({}, {}, {}) refused: destination is out of bounds for this turn",
                 worldPoint.x, worldPoint.y, worldPoint.z);
        return false;
    }
    if (m_pathProvider) {
        std::vector<glm::vec3> route = m_pathProvider(m_turnActor.bodyPosition(), worldPoint);
        if (route.empty()) {
            LOG_INFO("PlayerTurn", "Move to ({:.1f}, {:.1f}, {:.1f}) refused: no route",
                     worldPoint.x, worldPoint.y, worldPoint.z);
            return false;
        }
        // EVERY waypoint, not just the end: a region trigger fires when the player ENTERS it, so
        // a route that merely rounds a corner through one is just as bad as ending inside it.
        if (m_destinationFilter) {
            for (const glm::vec3& wp : route) {
                if (!m_destinationFilter(wp)) {
                    LOG_INFO("PlayerTurn", "Move to ({}, {}, {}) refused: the route passes through "
                             "a region that is out of bounds for this turn",
                             worldPoint.x, worldPoint.y, worldPoint.z);
                    return false;
                }
            }
        }
        return m_turnActor.requestMovePath(std::move(route));
    }
    return m_turnActor.requestMove(worldPoint);
}

bool PlayerTurnController::requestAttack(const std::string& targetId) {
    if (!m_bound || targetId.empty()) return false;
    Scene::Entity* t = m_registry ? m_registry->getEntity(targetId) : nullptr;
    if (!ptcAlive(t)) return false;

    // G-102: out of reach -> close the distance first, swing on arrival (BG3). The
    // manual test of 2026-09-11 pressed Attack on a foe 12 u away and nothing happened.
    // Only when the movement budget covers the walk; otherwise refuse as before.
    Scene::Entity* self = m_registry ? m_registry->getEntity(m_playerId) : nullptr;
    if (!m_turnActor.inReach(t->getPosition(), m_reachFeet) && !m_turnActor.isBusy() &&
        budget() && budget()->action && self) {
        const glm::vec3 me = self->getPosition();
        glm::vec3 to = t->getPosition() - me; to.y = 0.0f;
        const float dist = std::sqrt(to.x * to.x + to.z * to.z);
        const float reachU = m_turnActor.feetToUnits(m_reachFeet);
        if (dist > 1e-4f) {
            const glm::vec3 point = t->getPosition() - (to / dist) * (reachU * 0.75f);
            const float walk = dist - reachU * 0.75f;
            if (walk > 0.0f && walk <= m_turnActor.movementRemainingUnits() + 1e-3f &&
                m_turnActor.requestMove(point)) {
                m_approachTargetId = targetId;
                return true;
            }
        }
        return false;
    }
    if (!m_turnActor.requestAttack(t->getPosition(), m_reachFeet)) return false;

    // Damage resolves when the swing completes (see tick()).
    m_resolvingAttack = true;
    m_attackTargetId  = targetId;
    return true;
}

std::vector<std::string> PlayerTurnController::gatherAreaTargets(const glm::vec3& center,
                                                                float radiusFeet) const {
    std::vector<std::string> out;
    if (!m_director || !m_registry) return out;
    float r = m_turnActor.feetToUnits(radiusFeet);
    for (const auto& p : m_director->initiative().turnOrder()) {
        if (m_director->isPlayerSide(p.entityId)) continue;     // enemies only
        Scene::Entity* e = m_registry->getEntity(p.entityId);
        if (!ptcAlive(e)) continue;
        glm::vec3 d = e->getPosition() - center; d.y = 0.0f;
        if (std::sqrt(d.x * d.x + d.z * d.z) <= r) out.push_back(p.entityId);
    }
    return out;
}

std::vector<std::string> PlayerTurnController::aoeTargetsAt(const std::string& spellId,
                                                           const glm::vec3& center) const {
    const SpellDefinition* def = SpellRegistry::instance().getSpell(spellId);
    if (!def || !def->isAreaSpell()) return {};
    return gatherAreaTargets(center, def->areaSizeFeet);
}

int PlayerTurnController::effectiveSaveDC() const {
    if (m_caster && m_casterSheet)
        return m_caster->spellSaveDC(m_casterSheet->proficiencyBonus(), m_casterSheet->attributes);
    return m_spellSaveDC;
}

int PlayerTurnController::effectiveSpellAttackBonus() const {
    if (m_caster && m_casterSheet)
        return m_caster->spellAttackBonus(m_casterSheet->proficiencyBonus(), m_casterSheet->attributes);
    return m_spellAttackBonus;
}

std::string PlayerTurnController::castBlockedReason(const std::string& spellId) const {
    const SpellDefinition* def = SpellRegistry::instance().getSpell(spellId);
    if (!def) return "unknown spell";
    if (m_caster) {
        // Cantrips are always available; leveled spells need to be prepared AND
        // have a slot. canCast folds both, so split the message here.
        if (!def->isCantrip()) {
            if (!m_caster->hasPrepared(spellId)) return "not prepared";
            if (!m_caster->slots().canSpend(def->level)) return "no slots";
        } else if (!m_caster->knowsCantrip(spellId)) {
            return "not known";
        }
    }
    if (!m_bound) return "not your turn";
    const auto* p = m_director ? m_director->initiative().find(m_playerId) : nullptr;
    if (!p) return "not in combat";
    const bool useBonus = (def->castingTime == CastingTime::BonusAction);
    if (useBonus ? !p->budget.canBonusAct() : !p->budget.canAct())
        return useBonus ? "bonus action spent" : "action spent";
    return "";
}

bool PlayerTurnController::castSpell(const std::string& spellId, const std::string& targetId) {
    if (!m_bound || spellId.empty()) return false;

    const SpellDefinition* def = SpellRegistry::instance().getSpell(spellId);
    if (!def) { LOG_WARN("PlayerTurn", "Unknown spell '{}'", spellId); return false; }

    ActionBudget* b = nullptr;
    if (auto* p = m_director->initiative().find(m_playerId)) b = &p->budget;
    if (!b) return false;

    // Cost: bonus-action spells take the bonus action, everything else the action.
    bool useBonus = (def->castingTime == CastingTime::BonusAction);
    if (useBonus ? !b->canBonusAct() : !b->canAct()) return false;

    // Slot enforcement (only when a real caster is bound — legacy hosts that
    // never call setSpellcaster keep the old unlimited-cast behavior).
    const int slotLevel = def->isCantrip() ? 0 : def->level;
    if (m_caster && !m_caster->canCast(spellId, slotLevel)) {
        LOG_INFO("PlayerTurn", "Cannot cast '{}': {}", spellId, castBlockedReason(spellId));
        return false;
    }

    Scene::Entity* target = lookup(targetId);
    glm::vec3 targetPos = target ? target->getPosition() : glm::vec3(0.0f);
    m_selectedTarget = targetId;
    const DamageType dtype = def->damageType;

    // Cantrip dice scale with the caster's REAL level when a sheet is bound.
    const int casterLvl = m_casterSheet && m_casterSheet->totalLevel() > 0
                              ? m_casterSheet->totalLevel() : m_casterLevel;
    DiceExpression dmgExpr = def->isCantrip() ? def->cantripDiceAt(casterLvl)
                                              : def->damageAt(def->level);

    // Outcome lists applied at the release frame: damage hits + a single heal.
    std::vector<std::pair<std::string, int>> dmgHits;
    int applyHeal = 0;

    const int saveDC     = effectiveSaveDC();
    const int spellAtkBn = effectiveSpellAttackBonus();

    auto resolveDamageVs = [&](Scene::Entity* t, int full) -> int {
        switch (def->resolutionType) {
            case SpellResolutionType::SavingThrow: {
                int save = m_dice.roll(DieType::D20, 0).total;   // no target sheet -> flat d20
                bool saved = save >= saveDC;
                return !saved ? full : (def->halfDamageOnSave ? full / 2 : 0);
            }
            case SpellResolutionType::AttackRoll: {
                auto r = AttackResolver::resolveAttack(spellAtkBn, pseudoAC(t), dmgExpr,
                                                       dtype, DamageResistance::Normal, false, false, m_dice);
                return r.hit ? r.finalDamage : 0;
            }
            default: return full;   // AutoHit and anything else
        }
    };

    if (def->hasHeal() && target) {
        DiceExpression healExpr = def->healDiceAt(def->level);
        applyHeal = def->healBase + (healExpr.count > 0 ? m_dice.rollExpression(healExpr).total : 0);
        LOG_INFO("PlayerTurn", "Player casts '{}' on '{}' (heal {}).", spellId, targetId, applyHeal);
    } else if (def->isAreaSpell() && def->hasDamage()) {
        // Area spell: roll the base damage once, apply (full/half/0) per target
        // in the radius around the cast centre.
        int full = std::max(0, m_dice.rollExpression(dmgExpr).total);
        auto ids = gatherAreaTargets(targetPos, def->areaSizeFeet);
        for (const auto& id : ids) {
            Scene::Entity* t = lookup(id);
            int dmg = resolveDamageVs(t, full);
            if (dmg > 0) dmgHits.emplace_back(id, dmg);
        }
        LOG_INFO("PlayerTurn", "Player casts AoE '{}' ({}ft) at '{}': {} of {} in area hit (base {}).",
                 spellId, def->areaSizeFeet, targetId, dmgHits.size(), ids.size(), full);
    } else if (def->hasDamage() && target) {
        int full = std::max(0, m_dice.rollExpression(dmgExpr).total);
        int dmg = resolveDamageVs(target, full);
        if (dmg > 0) dmgHits.emplace_back(targetId, dmg);
        LOG_INFO("PlayerTurn", "Player casts '{}' at '{}' -> {} dmg.", spellId, targetId, dmg);
    } else {
        LOG_INFO("PlayerTurn", "Player casts '{}' (utility).", spellId);
    }

    // Spend the budget AND the slot now (the cast is committed). Cantrips cost
    // no slot; a leveled spell burns one of its level.
    if (useBonus) b->spendBonusAction(); else b->spendAction();
    if (m_caster && slotLevel > 0) {
        m_caster->spendSlot(slotLevel);
        const auto& s = m_caster->slots();
        LOG_INFO("PlayerTurn", "Slot spent: level {} ({} of {} left)",
                 slotLevel, s.remaining[slotLevel - 1], s.maximum[slotLevel - 1]);
    }

    // Apply the pre-rolled outcome at the release frame.
    auto onRelease = [this, dtype, dmgHits, applyHeal, healTarget = targetId]() {
        for (const auto& [id, dmg] : dmgHits) {
            Scene::Entity* t = lookup(id);
            if (!t) continue;
            if (m_combat) m_combat->applyDamage(t, id, static_cast<float>(dmg), m_playerId, dtype);
            else if (auto* hc = t->getHealthComponent()) hc->takeDamage(static_cast<float>(dmg));
        }
        if (applyHeal > 0) {
            if (Scene::Entity* t = lookup(healTarget))
                if (auto* hc = t->getHealthComponent()) hc->heal(static_cast<float>(applyHeal));
        }
    };

    if (m_castExecutor) m_castExecutor(spellId, targetId, targetPos, onRelease);
    else                onRelease();
    return true;
}

void PlayerTurnController::endTurn() {
    if (!m_bound) return;
    // Resolve a still-pending attack before yielding the turn.
    if (m_resolvingAttack) {
        Scene::Entity* t = m_registry ? m_registry->getEntity(m_attackTargetId) : nullptr;
        resolvePlayerAttack(t, m_attackTargetId);
        m_resolvingAttack = false;
        m_attackTargetId.clear();
    }
    unbind();
    if (m_director) m_director->advanceTurn();
}

void PlayerTurnController::resolvePlayerAttack(Scene::Entity* target, const std::string& targetId) {
    if (!ptcAlive(target)) return;

    int ac = pseudoAC(target);

    if (m_weaponItemProvider) {   // the wielded item's weapon block (docs/WeaponProperties.md)
        const std::string itemId = m_weaponItemProvider();
        Scene::Entity* self = m_registry ? m_registry->getEntity(m_playerId) : nullptr;
        nlohmann::json strike = CombatSystem::strikeWithItem(m_combat, itemId, self, m_playerId, target, targetId,
                                                             m_attackBonus, ac);
        if (!strike.is_null()) {
            LOG_INFO("PlayerTurn", "Player {} '{}' with {} ({} damage, d20 {} vs AC {}).",
                     strike.value("hit", false) ? "hits" : "misses", targetId, itemId, strike.value("total", 0),
                     strike.value("d20", 0), strike.value("targetAC", 0));
            m_lastStrike = std::move(strike);
            return;
        }
    }

    auto dice   = DiceExpression::parse(m_damageDice);
    auto result = AttackResolver::resolveAttack(
        m_attackBonus, ac, dice, m_damageType,
        DamageResistance::Normal, false, false, m_dice);

    if (!result.hit) {
        LOG_INFO("PlayerTurn", "Player misses '{}' (roll {} vs AC {}).",
                 targetId, result.attackTotal, ac);
        return;
    }

    if (m_combat) {
        m_combat->applyDamage(target, targetId, static_cast<float>(result.finalDamage),
                              m_playerId, m_damageType);
    } else if (auto* hc = target->getHealthComponent()) {
        hc->takeDamage(static_cast<float>(result.finalDamage));
    }
    LOG_INFO("PlayerTurn", "Player hits '{}' for {} ({}) damage (roll {} vs AC {}).",
             targetId, result.finalDamage, m_damageDice, result.attackTotal, ac);
}

// ════════════════════════════════════════════════════════════════════════════
// Click-to-act (BG3 mouse combat) — see the header. All math goes through the
// inverse view-projection so it is identical under the perspective third-person
// rig and the orthographic tactical overhead.
// ════════════════════════════════════════════════════════════════════════════

// Shared: world → screen pixels. Returns false when behind the camera /
// degenerate. NDC y is flipped to screen-down (Vulkan-style viewport).
static bool worldToScreen(const glm::mat4& viewProj, const glm::vec3& world,
                          glm::vec2 viewportPx, glm::vec2& outPx) {
    const glm::vec4 clip = viewProj * glm::vec4(world, 1.0f);
    if (clip.w < 1e-4f) return false;          // behind camera (ortho w == 1)
    const glm::vec3 ndc = glm::vec3(clip) / clip.w;
    outPx = {( ndc.x * 0.5f + 0.5f) * viewportPx.x,
             (-ndc.y * 0.5f + 0.5f) * viewportPx.y};
    return true;
}

bool PlayerTurnController::screenOf(const Graphics::Camera& cam, const std::string& entityId,
                                    glm::vec2 viewportPx, glm::vec2& outPx, float yOffset) const {
    if (!m_registry || viewportPx.x <= 0.0f || viewportPx.y <= 0.0f) return false;
    Scene::Entity* e = m_registry->getEntity(entityId);
    if (!e) return false;
    const glm::mat4 vp = cam.getProjectionMatrix(viewportPx.x / viewportPx.y, 0.1f, 1000.0f)
                       * cam.getViewMatrix();
    return worldToScreen(vp, e->getPosition() + glm::vec3(0.0f, yOffset, 0.0f), viewportPx, outPx);
}

bool PlayerTurnController::screenBoxOf(const Graphics::Camera& cam, const Scene::Entity* e,
                                       glm::vec2 viewportPx, glm::vec2& outMin, glm::vec2& outMax) {
    if (!e || viewportPx.x <= 0.0f || viewportPx.y <= 0.0f) return false;
    // Height from the character's controller when it has one; a humanoid otherwise.
    const Scene::AnimatedVoxelCharacter* ch = dynamic_cast<const Scene::AnimatedVoxelCharacter*>(e);
    if (!ch) if (auto* npc = dynamic_cast<const Scene::NPCEntity*>(e)) ch = npc->getAnimatedCharacter();
    const float height = ch ? std::max(0.5f, ch->getControllerHalfHeight() * 2.0f) : 1.9f;
    const float halfW  = 0.45f;   // capsule half-width incl. arms
    const glm::mat4 vp = cam.getProjectionMatrix(viewportPx.x / viewportPx.y, 0.1f, 1000.0f)
                       * cam.getViewMatrix();
    const glm::vec3 feet = e->getPosition();
    const glm::vec3 up(0.0f, 1.0f, 0.0f);
    glm::vec3 right = glm::cross(cam.getFront(), up);
    if (glm::length(right) < 1e-4f) right = glm::vec3(1.0f, 0.0f, 0.0f);
    right = glm::normalize(right);
    const glm::vec3 pts[6] = { feet, feet + up * height,
                               feet + up * (height * 0.5f) + right * halfW, feet + up * (height * 0.5f) - right * halfW,
                               feet + right * halfW, feet + up * height - right * halfW };
    outMin = glm::vec2( 1e9f); outMax = glm::vec2(-1e9f);
    int seen = 0;
    for (const auto& p : pts) {
        glm::vec2 s;
        if (!worldToScreen(vp, p, viewportPx, s)) continue;
        outMin = glm::min(outMin, s); outMax = glm::max(outMax, s); ++seen;
    }
    if (seen < 2) return false;
    const float pad = 6.0f;
    outMin -= glm::vec2(pad); outMax += glm::vec2(pad);
    // The NAMEPLATE column above the head (bar on the head anchor, name + readout stacked
    // above it, ~64 px, ~120 px wide) is part of the character to a player's eye: hovering
    // the plate must select it (manual review 2026-09-16, "sometimes it seems right").
    glm::vec2 headPx;
    if (worldToScreen(vp, feet + up * 2.15f, viewportPx, headPx)) {
        outMin.x = std::min(outMin.x, headPx.x - 62.0f);
        outMax.x = std::max(outMax.x, headPx.x + 62.0f);
        outMin.y = std::min(outMin.y, headPx.y - 66.0f);
        outMax.y = std::max(outMax.y, headPx.y + 6.0f);
    }
    return true;
}

PlayerTurnController::PickResult PlayerTurnController::resolvePick(
        const Graphics::Camera& cam, glm::vec2 screenPx,
        glm::vec2 viewportPx, float groundY) const {
    PickResult r;
    if (!m_director || !m_registry || viewportPx.x <= 0.0f || viewportPx.y <= 0.0f) return r;
    const glm::mat4 vp = cam.getProjectionMatrix(viewportPx.x / viewportPx.y, 0.1f, 1000.0f)
                       * cam.getViewMatrix();

    // 1) A living ENEMY combatant under the cursor wins. G-121: the hot zone is the
    //    character's whole screen box (feet to head, capsule width), not a 32 px circle
    //    around the chest; overlapping boxes resolve to the one whose centre is nearest.
    float best = 1e9f;
    std::vector<std::string> enemyIds;
    if (m_director->isTurnBased()) {
        for (const auto& participant : m_director->initiative().turnOrder())
            if (!participant.isPlayer) enemyIds.push_back(participant.entityId);
    } else if (m_director->inCombat()) {
        // Real-time encounters intentionally have no initiative order. The
        // projection/picking math is still useful to a real-time action queue,
        // so derive candidates from the encounter's side map via the registry.
        for (const auto& [id, entity] : m_registry->getEntitiesByType("npc"))
            if (entity && m_director->isCombatant(id) &&
                !m_director->isPlayerSide(id)) enemyIds.push_back(id);
    }
    for (const std::string& enemyId : enemyIds) {
        Scene::Entity* e = m_registry->getEntity(enemyId);
        if (!e) continue;
        if (auto* hc = e->getHealthComponent(); hc && !hc->isAlive()) continue;
        glm::vec2 mn, mx;
        if (screenBoxOf(cam, e, viewportPx, mn, mx)) {
            if (screenPx.x < mn.x || screenPx.x > mx.x || screenPx.y < mn.y || screenPx.y > mx.y) continue;
            const float d = glm::length((mn + mx) * 0.5f - screenPx);
            if (d < best) { best = d; r.kind = PickResult::Kind::Attack; r.targetId = enemyId; }
        } else {
            glm::vec2 scr;   // fallback: the old chest circle
            if (!worldToScreen(vp, e->getPosition() + glm::vec3(0.0f, 0.9f, 0.0f), viewportPx, scr)) continue;
            const float d = glm::length(scr - screenPx);
            if (d < 32.0f && d < best) { best = d; r.kind = PickResult::Kind::Attack; r.targetId = enemyId; }
        }
    }
    if (r.kind == PickResult::Kind::Attack) return r;

    // 2) Otherwise: the ground point under the cursor. With a solidity provider it is
    //    the first solid cube along the camera ray (standing on its top) — a slope, a
    //    ledge or a stair under the cursor lands where the cursor is (G-136). Without
    //    one: the plane y = groundY (the player's feet), as before.
    if (m_solidProvider) {
        glm::vec3 hit;
        if (ClickToMove::pickGround(cam, screenPx, viewportPx, m_solidProvider, 200.0f, hit)) {
            r.kind  = PickResult::Kind::Move;
            r.point = hit;
        }
        return r;
    }
    const glm::mat4 inv = glm::inverse(vp);
    const glm::vec2 ndcXY(screenPx.x / viewportPx.x * 2.0f - 1.0f,
                          -(screenPx.y / viewportPx.y * 2.0f - 1.0f));
    // Infinite reverse-Z projection (Camera.h): NDC z=1 is the near plane, z=0 is
    // infinity (w=0) - unproject two FINITE depths and intersect the ray, not a
    // segment, with the ground plane (2026-09-15, found by ClickToMove's pick test).
    const glm::vec4 a = inv * glm::vec4(ndcXY, 1.0f, 1.0f);
    const glm::vec4 b = inv * glm::vec4(ndcXY, 0.5f, 1.0f);
    if (std::abs(a.w) < 1e-9f || std::abs(b.w) < 1e-9f) return r;
    const glm::vec3 p0 = glm::vec3(a) / a.w;
    const glm::vec3 p1 = glm::vec3(b) / b.w;
    const float dy = p1.y - p0.y;
    if (std::abs(dy) < 1e-6f) return r;                    // ray parallel to ground
    const float t = (groundY - p0.y) / dy;
    if (t < 0.0f) return r;                                // ground plane behind the camera
    r.kind  = PickResult::Kind::Move;
    r.point = p0 + (p1 - p0) * t;
    return r;
}

const char* PlayerTurnController::requestPickAt(const Graphics::Camera& cam, glm::vec2 screenPx,
                                                glm::vec2 viewportPx, float groundY) {
    const PickResult r = resolvePick(cam, screenPx, viewportPx, groundY);
    switch (r.kind) {
        case PickResult::Kind::Attack:
            setSelectedTarget(r.targetId);
            requestAttack(r.targetId);
            return "attack";
        case PickResult::Kind::Move:
            requestMove(r.point);
            return "move";
        default:
            return "none";
    }
}

} // namespace Core
} // namespace Phyxel
