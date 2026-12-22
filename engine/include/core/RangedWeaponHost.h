#pragma once
// Host wiring for RangedWeaponSystem shared by the editor (feedback 2026-12-17: a ranged NPC in the editor logged
// "has ranged weapon ... but no fire hook" and never fired) and the standalone shell's equivalent code: one authored
// weapon shot (muzzle, travelling projectile, muzzle flash, fire sound) and the projectile's visual + line of sight.
#include <functional>
#include <string>
#include <glm/glm.hpp>

namespace Phyxel {
class ChunkManager;
class VfxSystem;
struct VfxBurstParams;
namespace Core {
struct RangedWeaponInfo;
class RangedWeaponSystem;
class EntityRegistry;
class SoundRegistry;

namespace RangedWeaponHost {

/// Shots stop at solid 1/8 m geometry (an exact muzzle-to-aim segment, 1/8 m steps). `chunks` may return null.
void wireLineOfSight(RangedWeaponSystem& system, std::function<ChunkManager*()> chunks);

/// Each launched shot is drawn as a VFX projectile, homing on a tracked target. `vfx` may return null (headless).
void wireLaunchVisual(RangedWeaponSystem& system, std::function<VfxSystem*()> vfx, EntityRegistry* registry);

/// Fire weaponId (an item with a "ranged" block) from sourceId at targetId: the shot starts at the source's chest,
/// or where `muzzle` puts it (the held model's muzzle anchor, given the template-local anchor). Damage and travel
/// are the RangedWeaponSystem's. A muzzle flash and the "combat.fire.<weapon>" / "combat.fire" sound follow.
/// False when the weapon has no ranged block, either entity is missing, or the system refused the shot.
bool fire(RangedWeaponSystem& system, EntityRegistry& registry, VfxSystem* vfx, SoundRegistry* sound,
          const std::string& sourceId, const std::string& weaponId, const std::string& targetId,
          const std::function<bool(const glm::vec3& anchor, glm::vec3& origin)>& muzzle = {});

/// The burst a weapon's shot spawns where it lands: the `impact` preset (or `arrivalEffect`) with the authored
/// overrides applied. False when the impact is disabled. Shared by the editor and the standalone.
bool impactBurst(const RangedWeaponInfo& ranged, VfxBurstParams* out);

/// The muzzle-flash burst (derived from the projectile's color/size/light unless overridden). False when disabled.
bool muzzleFlashBurst(const RangedWeaponInfo& ranged, VfxBurstParams* out);

}  // namespace RangedWeaponHost
}  // namespace Core
}  // namespace Phyxel
