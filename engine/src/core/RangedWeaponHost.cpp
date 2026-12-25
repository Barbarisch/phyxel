#include "core/RangedWeaponHost.h"

#include "ai/TacticalSpace.h"
#include "core/ChunkManager.h"
#include "core/EntityRegistry.h"
#include "core/ItemRegistry.h"
#include "core/RangedWeaponSystem.h"
#include "core/SoundRegistry.h"
#include "core/VfxSystem.h"
#include "scene/Entity.h"

#include <algorithm>

namespace Phyxel::Core::RangedWeaponHost {

namespace {
void applyOverride(const RangedWeaponInfo::BurstOverride& o, VfxBurstParams& p) {
    if (o.count >= 0) p.count = o.count;
    if (o.size >= 0.0f) { p.sizeVar = p.size > 0.0f ? p.sizeVar * (o.size / p.size) : 0.0f; p.size = o.size; }
    if (o.lifetime >= 0.0f) { p.lifetimeVar = p.lifetime > 0.0f ? p.lifetimeVar * (o.lifetime / p.lifetime) : 0.0f; p.lifetime = o.lifetime; }
    if (o.speed >= 0.0f) { p.speedVar = p.speed > 0.0f ? p.speedVar * (o.speed / p.speed) : 0.0f; p.speed = o.speed; }
    if (o.intensity >= 0.0f) p.intensity = o.intensity;
    if (o.hasGravity) p.gravity = o.gravity;
    if (o.hasColor) p.color = o.color;
}
}  // namespace

bool impactBurst(const RangedWeaponInfo& ranged, VfxBurstParams* out) {
    if (!ranged.impact.enabled) return false;
    const std::string& effect = !ranged.impact.effect.empty() ? ranged.impact.effect : ranged.arrivalEffect;
    if (effect.empty() && !ranged.impact.set) return false;   // legacy: arrivalEffect "" = no impact
    VfxBurstParams p;
    if (!VfxSystem::burstPreset(effect.empty() ? std::string("spark") : effect, &p)) VfxSystem::burstPreset("spark", &p);
    applyOverride(ranged.impact, p);
    if (out) *out = p;
    return p.count > 0;
}

bool muzzleFlashBurst(const RangedWeaponInfo& ranged, VfxBurstParams* out) {
    if (!ranged.muzzleFlash.enabled) return false;
    VfxBurstParams flash;
    flash.count = 10;
    flash.speed = 2.2f;
    flash.speedVar = 0.8f;
    flash.lifetime = 0.09f;
    flash.lifetimeVar = 0.03f;
    flash.size = std::max(0.035f, ranged.coreSize * 0.65f);
    flash.sizeVar = flash.size * 0.35f;
    flash.color = ranged.color;
    flash.intensity = ranged.intensity * 1.35f;
    flash.light = ranged.light;
    flash.lightRadius = std::max(1.0f, ranged.lightRadius * 0.65f);
    flash.lightIntensity = ranged.lightIntensity * 1.25f;
    flash.lightDuration = 0.10f;
    applyOverride(ranged.muzzleFlash, flash);
    if (out) *out = flash;
    return flash.count > 0;
}

void wireLineOfSight(RangedWeaponSystem& system, std::function<ChunkManager*()> chunks) {
    system.setSegmentClearQuery([chunks = std::move(chunks)](const glm::vec3& from, const glm::vec3& to) {
        ChunkManager* cm = chunks ? chunks() : nullptr;
        // RangedWeaponSystem supplies an exact muzzle-to-aim segment; canSee() would add eye height and lift bolts
        // into low ceilings.
        return !cm || AI::TacticalSpace::hasLineOfSight(*cm, from, to, 0.125f);
    });
}

void wireLaunchVisual(RangedWeaponSystem& system, std::function<VfxSystem*()> vfx, EntityRegistry* registry) {
    system.setLaunchCallback([vfx = std::move(vfx), registry](const RangedShot& shot) -> std::string {
        VfxSystem* v = vfx ? vfx() : nullptr;
        if (!v) return {};
        VfxProjectileParams p;
        p.target = shot.initialTarget;
        p.useTarget = true;
        p.homing = shot.trackTarget;
        p.homingStrength = 20.0f;
        if (shot.trackTarget && registry) {
            const std::string targetId = shot.targetId;
            const glm::vec3 offset = shot.targetOffset;
            p.anchorTarget = [registry, targetId, offset](glm::vec3& out) {
                auto* target = registry->getEntity(targetId);
                if (!target) return false;
                out = target->getPosition() + offset;
                return true;
            };
        }
        p.speed = shot.speed;
        p.maxDistance = shot.maxDistance;
        p.coreSize = shot.coreSize;
        p.trailRate = shot.trailRate;
        p.trailLifetime = shot.trailLifetime;
        p.trailSize = shot.trailSize;
        p.intensity = shot.intensity;
        p.color = shot.color;
        p.light = shot.light;
        p.lightRadius = shot.lightRadius;
        p.lightIntensity = shot.lightIntensity;
        p.arrivalEffect = shot.arrivalEffect;
        // The weapon's presentation block: hide the bolt, and the authored impact burst instead of the preset.
        if (const auto* item = ItemRegistry::instance().getItem(shot.weaponId); item && item->ranged.enabled) {
            p.visible = item->ranged.projectileVisible;
            if (item->ranged.impact.set) {
                p.arrivalEffect.clear();
                p.hasArrivalBurst = impactBurst(item->ranged, &p.arrivalBurst);
            }
        }
        return v->spawnProjectile(shot.position, p);
    });
}

bool fire(RangedWeaponSystem& system, EntityRegistry& registry, VfxSystem* vfx, SoundRegistry* sound,
          const std::string& sourceId, const std::string& weaponId, const std::string& targetId,
          const std::function<bool(const glm::vec3&, glm::vec3&)>& muzzle) {
    const auto* item = ItemRegistry::instance().getItem(weaponId);
    auto* target = registry.getEntity(targetId);
    auto* source = registry.getEntity(sourceId);
    if (!item || !item->ranged.enabled || !target || !source) return false;

    glm::vec3 origin = source->getPosition() + glm::vec3(0.0f, 1.15f, 0.0f);
    if (muzzle) muzzle(item->ranged.muzzleAnchor, origin);

    RangedShot shot;
    shot.sourceId = sourceId;
    shot.targetId = targetId;
    shot.weaponId = weaponId;
    shot.position = origin;
    shot.targetOffset = glm::vec3(0.0f, 0.9f, 0.0f);
    shot.initialTarget = target->getPosition() + shot.targetOffset;
    shot.speed = item->ranged.projectileSpeed;
    shot.maxDistance = item->ranged.range;
    shot.impactRadius = item->ranged.impactRadius;
    shot.damage = item->damage;
    // A project/custom type name (DamageTypeRegistry) has no enum value; a weapon block resolves it exactly.
    try { shot.damageType = damageTypeFromString(item->ranged.damageType.c_str()); }
    catch (...) { shot.damageType = DamageType::Physical; }
    shot.color = item->ranged.color;
    shot.coreSize = item->ranged.coreSize;
    shot.trailRate = item->ranged.trailRate;
    shot.trailLifetime = item->ranged.trailLifetime;
    shot.trailSize = item->ranged.trailSize;
    shot.intensity = item->ranged.intensity;
    shot.light = item->ranged.light;
    shot.lightRadius = item->ranged.lightRadius;
    shot.lightIntensity = item->ranged.lightIntensity;
    shot.arrivalEffect = item->ranged.arrivalEffect;

    if (system.fire(std::move(shot)).empty()) return false;
    if (vfx) {
        VfxBurstParams flash;
        if (muzzleFlashBurst(item->ranged, &flash)) vfx->spawnBurst(origin, flash);
    }
    system.recordCue(sourceId, targetId, weaponId, "muzzle_flash", origin);
    if (sound) {
        sound->playEventOr("combat.fire." + weaponId, "combat.fire", origin);
        system.recordCue(sourceId, targetId, weaponId, "firearm_audio", origin);
    }
    return true;
}

}  // namespace Phyxel::Core::RangedWeaponHost
