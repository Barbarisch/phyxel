#include "core/CombatSystem.h"
#include "core/DamageTypeRegistry.h"
#include <algorithm>
#include "core/EntityRegistry.h"
#include "core/SoundRegistry.h"
#include "core/HealthComponent.h"
#include "core/ItemRegistry.h"
#include "core/WeaponRequirements.h"
#include "scene/Entity.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/NPCEntity.h"
#include "utils/Logger.h"

#include <glm/gtc/constants.hpp>
#include <cctype>
#include <cmath>

namespace Phyxel {
namespace Core {

StrikeContext CombatSystem::strikeContextFor(const Scene::Entity* attacker, const Scene::Entity& target,
                                             bool twoHanded, DamageResistances& resistances) {
    StrikeContext c;
    c.mode = "realtime";
    c.twoHanded = twoHanded;
    if (attacker) c.wielderAlignment = attacker->combatTraits().alignment;
    const auto& t = target.combatTraits();
    c.targetTags = t.tags;
    c.targetSpecies = t.species;
    c.targetFaction = target.faction();
    c.targetAC = 10;
    if (t.armorClass >= 0) c.targetAC = t.armorClass;
    else if (const auto* npc = dynamic_cast<const Scene::NPCEntity*>(&target))
        if (const auto* sheet = npc->getCharacterSheet()) c.targetAC = sheet->armorClass;
    nlohmann::json custom = nlohmann::json::object();
    auto sort = [&](const std::vector<std::string>& names, void (DamageResistances::*add)(DamageType), const char* mode) {
        for (const auto& n : names) {
            try { (resistances.*add)(damageTypeFromString(n.c_str())); }
            catch (...) { custom[DamageTypeRegistry::instance().canonical(n)] = mode; }
        }
    };
    sort(t.resistant, &DamageResistances::addResistance, "resistant");
    sort(t.vulnerable, &DamageResistances::addVulnerability, "vulnerable");
    sort(t.immune, &DamageResistances::addImmunity, "immune");
    c.targetResistances = &resistances;
    c.customResistances = custom;
    nlohmann::json saves = nlohmann::json::object();
    for (const auto& [ability, bonus] : t.saves) saves[ability] = bonus;
    c.targetSaves = saves;
    return c;
}

nlohmann::json CombatSystem::conditionsJson(const std::string& entityId) const {
    nlohmann::json out = nlohmann::json::array();
    if (const auto* list = m_conditions.getInstances(entityId))
        for (const auto& ci : *list) out.push_back(ci.toJson());
    return out;
}

void CombatSystem::decorateStrikeContext(StrikeContext& ctx, const std::string& attackerId,
                                         const std::string& targetId) const {
    for (Condition c : m_conditions.getConditions(targetId)) ctx.targetConditions.push_back(conditionName(c));
    if (!attackerId.empty()) {
        if (m_conditions.attackerHasAdvantageOn(attackerId, targetId, AttackContext::Melee)) ctx.advantage = true;
        if (m_conditions.attackerHasDisadvantageOn(attackerId, targetId, AttackContext::Melee)) ctx.disadvantage = true;
    }
}

nlohmann::json CombatSystem::applyOnHit(const StrikeResult& strike, const std::string& attackerId,
                                        const std::string& targetId, const std::string& itemId) {
    nlohmann::json applied = nlohmann::json::array();
    if (!strike.hit || targetId.empty()) return applied;
    for (const auto& h : strike.onHit) {
        if (!h.triggered || h.condition.empty()) continue;
        Condition type;
        try { type = conditionFromString(h.condition.c_str()); }
        catch (...) { continue; }   // the profile parser already refused unknown conditions
        ConditionInstance inst;
        inst.type = type;
        inst.durationRemaining = h.seconds;
        inst.sourceEntityId = attackerId;
        inst.description = itemId.empty() ? std::string("on-hit") : "on-hit: " + itemId;
        m_conditions.applyCondition(targetId, inst);
        nlohmann::json e = {{"condition", conditionName(type)}, {"seconds", h.seconds}, {"targetId", targetId},
                            {"sourceId", attackerId}, {"item", itemId}};
        LOG_INFO("Combat", "'{}' is {} ({}s) from {}'s {}", targetId, conditionName(type), h.seconds,
                 attackerId, itemId.empty() ? std::string("hit") : itemId);
        if (m_onCondition) m_onCondition(e);
        applied.push_back(std::move(e));
    }
    return applied;
}

float CombatSystem::tickWielderRegeneration(Scene::Entity* wielder, const WeaponProfile& weapon, float dt) {
    if (!wielder || weapon.wielderHealthPerSecond <= 0.0f || dt <= 0.0f) return 0.0f;
    auto* hc = wielder->getHealthComponent();
    if (!hc || !hc->isAlive() || hc->getHealth() >= hc->getMaxHealth()) return 0.0f;
    return hc->heal(weapon.wielderHealthPerSecond * dt);
}

std::vector<std::string> CombatSystem::applyRequirementPenalty(StrikeContext& ctx, const WeaponProfile& weapon,
                                                             const Scene::Entity* wielder) {
    if (weapon.requiresMode != "penalty") return {};
    const auto rq = checkWeaponRequirements(weapon, wielder, characterSheetOf(wielder));
    if (rq.penalty) ctx.disadvantage = true;
    return rq.penalty ? rq.unmet : std::vector<std::string>{};
}

std::vector<std::string> CombatSystem::socketsFor(const Scene::Entity* wielder, const std::string& itemId) const {
    if (m_socketsProvider) return m_socketsProvider(wielder, itemId);
    return wielder ? wielder->combatTraits().weaponUpgrades : std::vector<std::string>{};
}

WeaponProfile CombatSystem::weaponFor(const Scene::Entity* wielder, const std::string& itemId) const {
    const ItemDefinition* def = itemId.empty() ? nullptr : ItemRegistry::instance().getItem(itemId);
    if (!def || !def->weapon.is_object()) return WeaponProfile{};
    WeaponProfile p = WeaponProfile::parse(def->weapon);
    const auto ups = socketsFor(wielder, itemId);
    return (p.sockets.empty() && ups.empty()) ? p : p.withUpgrades(ups);
}

float CombatSystem::tickItemRegeneration(Scene::Entity* wielder, const std::string& itemId, float dt) {
    if (!wielder || itemId.empty()) return 0.0f;
    std::string key = itemId;   // a socketed upgrade can add regeneration: the sockets are part of the key
    for (const auto& s : socketsFor(wielder, itemId)) key += "|" + s;
    auto it = m_regenRateByItem.find(key);
    if (it == m_regenRateByItem.end()) {
        const float rate = weaponFor(wielder, itemId).wielderHealthPerSecond;
        it = m_regenRateByItem.emplace(key, rate).first;
    }
    if (it->second <= 0.0f) return 0.0f;
    WeaponProfile p;
    p.wielderHealthPerSecond = it->second;
    return tickWielderRegeneration(wielder, p, dt);
}

nlohmann::json CombatSystem::strikeWithItem(CombatSystem* combat, const std::string& itemId,
                                            const Scene::Entity* attacker, const std::string& attackerId,
                                            Scene::Entity* target, const std::string& targetId,
                                            int attackBonus, int targetAC) {
    if (itemId.empty() || !target) return nullptr;
    const ItemDefinition* def = ItemRegistry::instance().getItem(itemId);
    if (!def || !def->weapon.is_object()) return nullptr;
    const WeaponProfile weapon = combat ? combat->weaponFor(attacker, itemId) : WeaponProfile::parse(def->weapon);
    if (!weapon.isWeapon()) return nullptr;
    DamageResistances resistances;
    StrikeContext ctx = strikeContextFor(attacker, *target, false, resistances);
    ctx.mode = "turn";
    ctx.attackerAttackBonus = attackBonus;
    if (target->combatTraits().armorClass < 0) ctx.targetAC = targetAC;
    if (combat) combat->decorateStrikeContext(ctx, attackerId, targetId);
    const auto penalty = applyRequirementPenalty(ctx, weapon, attacker);
    const StrikeResult strike = WeaponStrike::resolve(weapon, ctx);
    nlohmann::json sj = strike.toJson();
    if (!penalty.empty()) sj["requirementPenalty"] = penalty;
    sj["item"] = itemId;
    sj["targetId"] = targetId;
    if (!strike.hit) return sj;
    DamageType type = DamageType::Physical;
    for (const auto& part : strike.parts) {
        if (!part.knownType) continue;
        try { type = damageTypeFromString(part.type.c_str()); } catch (...) {}
        break;
    }
    float dealt = 0.0f;
    if (combat) dealt = combat->applyDamage(target, targetId, float(strike.total), attackerId, type).actualDamage;
    else if (auto* hc = target->getHealthComponent()) {
        const float before = hc->getHealth();
        hc->takeDamage(float(strike.total), attackerId);
        dealt = before - hc->getHealth();
    }
    sj["dealt"] = dealt;
    if (combat) sj["conditionsApplied"] = combat->applyOnHit(strike, attackerId, targetId, itemId);
    return sj;
}

std::vector<DamageEvent> CombatSystem::performAttack(
    const AttackParams& params,
    EntityRegistry& registry)
{
    std::vector<DamageEvent> events;

    // Find entities within reach of the target's BODY, not its feet. An entity's position is its feet, and a real
    // swing starts at the hand or chest about a metre up, so a feet-point query dropped a target standing one metre
    // ahead (1.41 m away from a 1 m reach) before the body test ever ran: physical player attacks played their clip
    // and dealt nothing while the feet-origin API attack hit (feedback 2026-12-21). Gather generously, then measure
    // the swing against the standing body column (animated targets: their bone boxes, below).
    auto nearby = registry.getEntitiesNear(params.attackerPos, params.reach + kBodyColumnHeight);

    float coneThreshold = std::cos(glm::radians(params.coneAngleDeg * 0.5f));

    // Allies never hit each other: two combatants sharing a named faction (not "neutral", which the player may
    // still strike) are on one side. Target choice already filtered them; the swing's cone did not, so a fighter
    // killed its own squad-mate standing beside the player (feedback 2026-12-17).
    const Scene::Entity* attacker = params.attackerEntity;
    if (!attacker && !params.attackerId.empty()) attacker = registry.getEntity(params.attackerId);
    const std::string attackerFaction = attacker ? attacker->faction() : std::string();
    const bool attackerHasSide = !attackerFaction.empty() && attackerFaction != Scene::Entity::kNeutralFaction;

    for (const auto& [entityId, entity] : nearby) {
        // Skip self — by pointer (robust) and by id label.
        if (entity == params.attackerEntity) continue;
        if (entityId == params.attackerId) continue;
        if (attackerHasSide && entity->faction() == attackerFaction) continue;   // same side
        if (attacker && attacker->sameCombatSide(*entity)) continue;   // fought on one side (EndarSpire2 2027-01-02)

        // Skip if in invulnerability frames (post-hit timer, or an external
        // predicate such as dodge i-frames).
        if (!canDamage(entity, entityId)) continue;

        // Check if target is within the attack cone
        // Reach is tested from an origin with a radius: the swinging hand (attackerPos, reach) and, when given,
        // the attacker's body with the item's authored reach (bodyOrigin, bodyReach). Either qualifies the hit. A
        // hand-only test missed a target 1.1 m ahead when the clip's hand stayed near the chest (EndarSpire2's
        // g2a1 sword swing, feedback 2026-12-24): the authored reach is how far the weapon reaches, whatever pose.
        std::string hitBoneName;
        glm::vec3 dirToTarget(0.0f, 0.0f, 1.0f);
        auto reachesFrom = [&](const glm::vec3& origin, float reach) -> bool {
            glm::vec3 toTarget = entity->getPosition() - origin;
            float dist = glm::length(toTarget);
            if (dist < 0.001f) return false; // On top of the origin
            glm::vec3 dir = toTarget / dist;
            float dot = glm::dot(
                glm::normalize(glm::vec3(params.attackerForward.x, 0.0f, params.attackerForward.z)),
                glm::normalize(glm::vec3(dir.x, 0.0f, dir.z)));
            if (dot < coneThreshold) return false; // Outside cone
            // Animated targets: the sphere must overlap a bone box. Others: a standing column from the feet up.
            if (auto* animChar = dynamic_cast<Scene::AnimatedVoxelCharacter*>(entity)) {
                for (const auto& bone : animChar->getBoneAABBs()) {
                    glm::vec3 closest = glm::clamp(origin, bone.center - bone.halfExtents, bone.center + bone.halfExtents);
                    if (glm::dot(closest - origin, closest - origin) <= reach * reach) {
                        hitBoneName = bone.boneName;
                        dirToTarget = dir;
                        return true;
                    }
                }
                return false;
            }
            const glm::vec3 feet = entity->getPosition();
            glm::vec3 closest = feet;
            closest.y = std::clamp(origin.y, feet.y, feet.y + kBodyColumnHeight);
            const glm::vec3 d = closest - origin;
            if (glm::dot(d, d) > reach * reach) return false;   // out of reach
            dirToTarget = dir;
            return true;
        };
        const bool handHit = reachesFrom(params.attackerPos, params.reach);
        const bool bodyHit = !handHit && params.bodyReach > 0.0f && reachesFrom(params.bodyOrigin, params.bodyReach);
        if (!handHit && !bodyHit) continue;

        // Skip targets with no usable health component (the cone/bone tests
        // above already qualified the hit; applyDamage re-checks defensively).
        auto* health = entity->getHealthComponent();
        if (!health || !health->isAlive()) continue;

        // Calculate knockback direction
        glm::vec3 knockback = dirToTarget * params.knockbackForce;
        knockback.y = params.knockbackForce * 0.3f; // Slight upward lift

        // Weapons CLASH when the target is mid-swing themselves — two blades
        // trading blows ring metal-on-metal instead of a body hit. (Pure
        // audio flavor: damage is unchanged; parry MECHANICS are a separate
        // feature.)
        bool clash = false;
        if (auto* animTarget = dynamic_cast<Scene::AnimatedVoxelCharacter*>(entity)) {
            clash = animTarget->getAnimationState() == Scene::AnimatedCharacterState::Attack;
        }

        // A weapon profile resolves the strike against THIS target (docs/WeaponProperties.md): a miss deals
        // nothing (and sets no i-frames); a hit applies the resolved, already-resisted total.
        float amount = params.damage;
        DamageType type = params.damageType;
        nlohmann::json strikeJson;
        StrikeResult strike;
        if (params.weapon) {
            DamageResistances resistances;
            StrikeContext ctx = strikeContextFor(attacker, *entity, params.twoHanded, resistances);
            ctx.offHand = params.hand == "off";
            ctx.twoWeaponFighting = attacker && attacker->combatTraits().twoWeaponFighting;
            decorateStrikeContext(ctx, params.attackerId, entityId);
            const auto penalty = applyRequirementPenalty(ctx, *params.weapon, attacker);
            strike = WeaponStrike::resolve(*params.weapon, ctx);
            strikeJson = strike.toJson();
            if (!penalty.empty()) strikeJson["requirementPenalty"] = penalty;
            strikeJson["targetId"] = entityId;
            strikeJson["hand"] = params.hand;
            if (!strike.hit) {
                if (params.strikeLog) params.strikeLog->push_back(strikeJson);
                continue;
            }
            amount = float(strike.total) * params.damageScale;
            for (const auto& part : strike.parts) {      // the event is keyed by the first 5e-typed part
                if (!part.knownType) continue;
                try { type = damageTypeFromString(part.type.c_str()); } catch (...) {}
                break;
            }
        }

        // Deal damage through the single damage entry point.
        DamageEvent event = applyDamage(entity, entityId, amount,
                                        params.attackerId, type,
                                        knockback, hitBoneName, clash);
        if (params.weapon) {
            strikeJson["conditionsApplied"] = applyOnHit(strike, params.attackerId, entityId, params.weaponItemId);
            if (params.strikeLog) params.strikeLog->push_back(strikeJson);
        }
        event.strike = std::move(strikeJson);
        event.hand = params.hand;
        events.push_back(event);
    }

    return events;
}

DamageEvent CombatSystem::applyDamage(
    Scene::Entity* target,
    const std::string& targetId,
    float amount,
    const std::string& sourceId,
    DamageType type,
    const glm::vec3& knockback,
    const std::string& hitBone,
    bool weaponsClash)
{
    DamageEvent event;
    event.attackerId = sourceId;
    event.targetId   = targetId;
    event.amount     = amount;
    event.type       = type;
    event.knockback  = knockback;
    event.hitBone    = hitBone;

    if (!target) return event;
    auto* health = target->getHealthComponent();
    if (!health || !health->isAlive()) return event;

    float actual = health->takeDamage(amount, sourceId);
    event.actualDamage = actual;
    event.killed       = !health->isAlive();

    // Post-hit invulnerability frames (so a single swing can't multi-hit).
    m_invulnTimers[targetId] = m_invulnDuration;

    // Apply knockback via velocity if any was requested.
    if (knockback != glm::vec3(0.0f))
        target->applyKnockback(knockback);

    // Plain {} only — this logger prints printf-style specs LITERALLY and then
    // shifts the remaining args, so "{:.1f}" produced
    // "hit X for {:.1f} damage (actual: {:.1f})4". Fourth instance of this bug.
    LOG_INFO("Combat", "{} hit {} for {} damage (actual: {}){}",
             sourceId, targetId, amount, actual,
             event.killed ? " — KILLED" : "");

    // Combat audio at the point of impact — the target's position, so a fight
    // to your left SOUNDS to your left. Emitted here (the single damage entry
    // point) so real-time NPC brawls, turn-based combat, and player swings all
    // sound identical in every host, editor or shipped game.
    if (m_soundRegistry) {
        const glm::vec3 pos = target->getPosition();
        if (actual <= 0.0f) {
            // Fully absorbed (armor/resistance): metal ring, no vocal.
            m_soundRegistry->playEvent("combat.impact.metal", pos);
        } else {
            // Impact keyed by DAMAGE TYPE so a fire bolt cracks and an ice
            // shard shatters instead of everything slapping like a fist:
            // "combat.impact.<type>" (lowercased enum name — fire/ice/
            // lightning/...) falling back to the generic flesh hit. Purely
            // data-driven: adding the event to sounds.json IS the feature.
            // Physical hits on a mid-swing target ring METAL — blades met.
            std::string typeName = damageTypeToString(type);
            for (auto& c : typeName) c = static_cast<char>(::tolower(c));
            const bool physical = (type == DamageType::Physical ||
                                   type == DamageType::Bludgeoning ||
                                   type == DamageType::Piercing ||
                                   type == DamageType::Slashing);
            if (weaponsClash && physical) {
                m_soundRegistry->playEvent("combat.impact.metal", pos);
            } else {
                m_soundRegistry->playEventOr("combat.impact." + typeName,
                                             "combat.impact.flesh", pos);
            }
            if (event.killed) {
                m_soundRegistry->playEvent("combat.death.scream", pos);
            } else {
                m_soundRegistry->playEvent("combat.grunt.pain", pos);
            }
        }
    }

    if (m_onDamage) m_onDamage(event);
    return event;
}

bool CombatSystem::isInvulnerable(const std::string& entityId) const {
    auto it = m_invulnTimers.find(entityId);
    return it != m_invulnTimers.end() && it->second > 0.0f;
}

bool CombatSystem::canDamage(const Scene::Entity* target,
                             const std::string& entityId) const {
    if (!target) return false;
    if (isInvulnerable(entityId)) return false;
    if (m_invulnQuery && m_invulnQuery(target)) return false;
    const auto* health = target->getHealthComponent();
    return health && health->isAlive();
}

void CombatSystem::update(float dt) {
    m_conditions.update(dt);
    auto it = m_invulnTimers.begin();
    while (it != m_invulnTimers.end()) {
        it->second -= dt;
        if (it->second <= 0.0f) {
            it = m_invulnTimers.erase(it);
        } else {
            ++it;
        }
    }
}

} // namespace Core
} // namespace Phyxel
