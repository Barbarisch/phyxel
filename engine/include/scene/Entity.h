#pragma once

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <string>
#include <utility>
#include <vector>

namespace Phyxel {

namespace Core { class HealthComponent; }

namespace Graphics {
    class RenderCoordinator;
}

namespace Scene {

class Entity {
public:
    virtual ~Entity() = default;

    virtual void update(float deltaTime) = 0;
    virtual void render(Graphics::RenderCoordinator* renderer) = 0;

    virtual void setPosition(const glm::vec3& pos) { position = pos; }
    virtual glm::vec3 getPosition() const { return position; }

    virtual void setRotation(const glm::quat& rot) { rotation = rot; }
    virtual glm::quat getRotation() const { return rotation; }

    /// The horizontal direction the entity faces -- the way its swings, casts and "in front" go. Characters override
    /// this with their real body yaw (model face = +Z at yaw 0); the default turns +Z by the entity's rotation.
    virtual glm::vec3 getFacing() const {
        glm::vec3 f = rotation * glm::vec3(0.0f, 0.0f, 1.0f);
        f.y = 0.0f;
        const float len = glm::length(f);
        return len > 1e-5f ? f / len : glm::vec3(0.0f, 0.0f, 1.0f);
    }

    virtual void setScale(const glm::vec3& s) { scale = s; }
    virtual glm::vec3 getScale() const { return scale; }

    /// Set horizontal move velocity (XZ), preserving vertical velocity (gravity).
    /// Default is a no-op; physics-backed entities override this.
    virtual void setMoveVelocity(const glm::vec3& /*velocity*/) {}

    /// A one-off shove (combat knockback): a velocity added on top of whatever the entity is doing, which then
    /// decays. Never the entity's own movement: an idle NPC knocked through setMoveVelocity kept walking away
    /// forever (feedback 2026-12-21). Default forwards to setMoveVelocity for simple entities.
    virtual void applyKnockback(const glm::vec3& velocity) { setMoveVelocity(velocity); }

    /// Trigger a jump impulse. Default is a no-op; physics-backed entities override this.
    virtual void jump() {}

    glm::mat4 getModelMatrix() const {
        glm::mat4 model = glm::mat4(1.0f);
        model = glm::translate(model, position);
        model = model * glm::mat4_cast(rotation);
        model = glm::scale(model, scale);
        return model;
    }

    /// Debug visualization color (subclasses set this for renderer identification)
    glm::vec4 debugColor = glm::vec4(1.0f); // default white

    /// Health component access (nullptr if entity has no health)
    virtual Core::HealthComponent* getHealthComponent() { return nullptr; }
    virtual const Core::HealthComponent* getHealthComponent() const { return nullptr; }

    // ── Faction / team ───────────────────────────────────────────
    // Which side this entity fights for. Lives on the ENTITY (not on a
    // behavior) precisely so one combatant can read ANOTHER's allegiance
    // during target selection — that is the whole point of teams. Empty =
    // unaligned, hostile to everyone (the historical free-for-all default).
    void setFaction(const std::string& f) { faction_ = f; }
    const std::string& faction() const { return faction_; }
    /// The reserved tag for NON-COMBATANTS: nobody attacks a "neutral", and a
    /// neutral attacks nobody. Spectators, shopkeepers and quest-givers need
    /// this — without it an observer standing near a battle is just a target,
    /// because "unaligned" (empty) means hostile to EVERYONE, which is the
    /// opposite of harmless. (Measured: both armies broke off to kill the
    /// camera operator.)
    static constexpr const char* kNeutralFaction = "neutral";

    /// True when these two should fight: different NAMED factions are hostile;
    /// an unaligned side (empty tag) is hostile to all, including its own kind;
    /// "neutral" is hostile to nobody and attacked by nobody.
    /// The side a combat encounter put this entity on ("player" / "enemy"; empty = never in one). It outlives the
    /// encounter, so allies who fought beside the player do not turn on them at victory (EndarSpire2 2027-01-02:
    /// player_side "republic" allies hunted and killed the faction-less player after combat_victory). The next
    /// encounter that lists the entity reassigns it.
    void setCombatSide(const std::string& s) { combatSide_ = s; }
    const std::string& combatSide() const { return combatSide_; }
    bool sameCombatSide(const Entity& other) const { return !combatSide_.empty() && combatSide_ == other.combatSide_; }

    bool hostileTo(const Entity& other) const {
        if (sameCombatSide(other)) return false;   // fought on one side: allies, whatever their factions say
        if (faction_ == kNeutralFaction || other.faction_ == kNeutralFaction) return false;
        return faction_.empty() || other.faction_.empty() || faction_ != other.faction_;
    }

    // -- Combat traits --------------------------------------------
    // What a weapon strike reads about its TARGET (docs/WeaponProperties.md): tags/species for conditional damage,
    // armour class for rolled to-hit, resistances by exact damage-type name (5e or custom), save bonuses. Authored as
    // game.json "combat" on an NPC or the player. armorClass < 0 = not set (the character sheet AC, else 10).
    struct CombatTraits {
        std::vector<std::string> tags;
        std::string species;
        std::string alignment;
        int armorClass = -1;
        std::vector<std::string> resistant, vulnerable, immune;
        std::vector<std::pair<std::string, int>> saves;   // {"CON", 2}
        // What a weapon's `requires` reads when the wielder has no character sheet (WeaponRequirements.h).
        std::vector<std::string> feats, classes;
        std::vector<std::pair<std::string, int>> abilities;   // {"STR", 14}
        // Upgrade items socketed into this character's weapon, in socket order (W5; "" = empty socket).
        std::vector<std::string> weaponUpgrades;
        // H3: off-hand strikes keep the ability modifier (the 5e two-weapon fighting style).
        bool twoWeaponFighting = false;
    };
    CombatTraits& combatTraits() { return combatTraits_; }
    const CombatTraits& combatTraits() const { return combatTraits_; }

protected:
    CombatTraits combatTraits_;
    glm::vec3 position = glm::vec3(0.0f);
    glm::quat rotation = glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
    glm::vec3 scale = glm::vec3(1.0f);
    std::string faction_;   ///< team tag; empty = unaligned (hostile to all)
    std::string combatSide_;   ///< set by a combat encounter; same side = never hostile
};

} // namespace Scene
} // namespace Phyxel
