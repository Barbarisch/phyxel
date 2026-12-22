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
    shot.damageType = damageTypeFromString(item->ranged.damageType.c_str());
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
        flash.count = 10;
        flash.speed = 2.2f;
        flash.speedVar = 0.8f;
        flash.lifetime = 0.09f;
        flash.lifetimeVar = 0.03f;
        flash.size = std::max(0.035f, item->ranged.coreSize * 0.65f);
        flash.sizeVar = flash.size * 0.35f;
        flash.color = item->ranged.color;
        flash.intensity = item->ranged.intensity * 1.35f;
        flash.light = item->ranged.light;
        flash.lightRadius = std::max(1.0f, item->ranged.lightRadius * 0.65f);
        flash.lightIntensity = item->ranged.lightIntensity * 1.25f;
        flash.lightDuration = 0.10f;
        vfx->spawnBurst(origin, flash);
    }
    system.recordCue(sourceId, targetId, weaponId, "muzzle_flash", origin);
    if (sound) {
        sound->playEventOr("combat.fire." + weaponId, "combat.fire", origin);
        system.recordCue(sourceId, targetId, weaponId, "firearm_audio", origin);
    }
    return true;
}

}  // namespace Phyxel::Core::RangedWeaponHost
