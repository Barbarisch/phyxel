#pragma once

#include "scene/NPCBehavior.h"

#include <functional>
#include <string>

namespace Phyxel {
class ChunkManager;

namespace Scene {

/// Real-time ranged-weapon AI. It owns target selection and range keeping;
/// the host hook owns the actual item/muzzle lookup and launches through
/// Core::RangedWeaponSystem.
class RangedWeaponBehavior : public NPCBehavior {
public:
    using FireHook = std::function<bool(const std::string& sourceId,
                                        const std::string& weaponId,
                                        const std::string& targetId)>;
    using PoseHook = std::function<void(const std::string& sourceId,
                                        const std::string& weaponId,
                                        const std::string& targetId,
                                        const std::string& semantic)>;

    void update(float dt, NPCContext& ctx) override;
    void onInteract(Entity*) override {}
    void onEvent(const std::string&, const nlohmann::json&) override {}
    std::string getBehaviorName() const override { return "RangedWeapon"; }

    void setWeapon(std::string id) { m_weaponId = std::move(id); }
    const std::string& weaponId() const { return m_weaponId; }
    void setFaction(std::string faction) { m_faction = std::move(faction); }
    void setAggroRange(float value) { m_aggroRange = value; }
    void setPreferredRange(float value) { m_preferredRange = value; }
    void setFireCooldown(float value) { m_fireCooldown = value; }
    void setMoveSpeed(float value) { m_moveSpeed = value; }
    void setChunkManager(ChunkManager* chunks) { m_chunks = chunks; }
    void setFireHook(FireHook hook) { m_fireHook = std::move(hook); }
    void setPoseHook(PoseHook hook) { m_poseHook = std::move(hook); }

    const std::string& targetId() const { return m_targetId; }
    /// Forget the current target so the next update picks again (an encounter changed who is on which side).
    void clearTarget() { m_targetId.clear(); }
    const char* stateName() const;

private:
    enum class State { Seek, Close, Hold, Retreat, Draw, Aim, Release };
    std::string acquireTarget(NPCContext& ctx, const glm::vec3& selfPos) const;

    std::string m_weaponId;
    std::string m_faction;
    std::string m_targetId;
    FireHook m_fireHook;
    PoseHook m_poseHook;
    State m_state = State::Seek;
    float m_aggroRange = 30.0f;
    float m_preferredRange = 12.0f;
    float m_fireCooldown = 0.8f;
    float m_moveSpeed = 0.8f;
    float m_cooldownTimer = 0.0f;
    float m_actionTimer = 0.0f;
    ChunkManager* m_chunks = nullptr;
    bool m_publishedFaction = false;
    bool m_warnedMissingHook = false;
};

} // namespace Scene
} // namespace Phyxel
