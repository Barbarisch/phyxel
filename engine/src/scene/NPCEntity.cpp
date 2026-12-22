#include "scene/NPCEntity.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/RagdollCharacter.h"
#include "scene/CharacterAppearance.h"
#include "graphics/LightManager.h"
#include "core/EntityRegistry.h"
#include "core/CharacterVisualResolver.h"
#include "utils/Logger.h"

namespace Phyxel {
namespace Scene {

NPCEntity::NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
                     const std::string& name, const std::string& animFile,
                     const CharacterAppearance& appearance)
    : m_name(name)
{
    m_spawnPosition = position;
    m_character = std::make_unique<AnimatedVoxelCharacter>(physicsWorld, position);
    m_character->setAppearance(appearance);
    if (!m_character->loadModel(animFile)) {
        LOG_WARN("NPCEntity", "Failed to load anim file '{}' for NPC '{}'", animFile, name);
    } else {
        m_character->playAnimation("idle");
    }
    this->position = position;
    m_needs.initDefaults();
}

NPCEntity::NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
                     const std::string& name, const CharacterAppearance& appearance,
                     const Phyxel::Skeleton& skeleton, const Phyxel::VoxelModel& model,
                     const std::vector<Phyxel::AnimationClip>& clips)
    : m_name(name)
{
    m_spawnPosition = position;
    m_character = std::make_unique<AnimatedVoxelCharacter>(physicsWorld, position);
    m_character->setAppearance(appearance);
    if (!m_character->loadFromSkeleton(skeleton, model, clips)) {
        LOG_WARN("NPCEntity", "Failed to load skeleton template for NPC '{}'", name);
    } else {
        m_character->playAnimation("idle");
    }
    this->position = position;
    m_needs.initDefaults();
}

NPCEntity::NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
                     const std::string& name, const std::string& animFile,
                     const CharacterAppearance& appearance, bool /*physicsDriven*/)
    : m_name(name)
{
    m_spawnPosition = position;
    m_character = std::make_unique<AnimatedVoxelCharacter>(physicsWorld, position);
    m_character->setAppearance(appearance);
    if (!m_character->loadModel(animFile)) {
        LOG_WARN("NPCEntity", "Failed to load anim file '{}' for NPC '{}'", animFile, name);
    } else {
        m_character->playAnimation("idle");
    }
    this->position = position;
    m_needs.initDefaults();
}

NPCEntity::NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
                     const std::string& name, const CharacterAppearance& appearance,
                     const Phyxel::Skeleton& skeleton, const Phyxel::VoxelModel& model,
                     const std::vector<Phyxel::AnimationClip>& clips, bool /*physicsDriven*/)
    : m_name(name)
{
    m_spawnPosition = position;
    m_character = std::make_unique<AnimatedVoxelCharacter>(physicsWorld, position);
    m_character->setAppearance(appearance);
    if (!m_character->loadFromSkeleton(skeleton, model, clips)) {
        LOG_WARN("NPCEntity", "Failed to load skeleton template for NPC '{}'", name);
    } else {
        m_character->playAnimation("idle");
    }
    this->position = position;
    m_needs.initDefaults();
}

NPCEntity::~NPCEntity() = default;

void NPCEntity::update(float deltaTime) {
    // Suspended = a turn-based encounter owns this body (CharacterTurnBody
    // drives it through the same setMoveVelocity/setControlInput the behavior
    // would write). Running the behavior anyway stalls the encounter — a
    // Follow companion holding its deadzone zeroes velocity every frame and
    // its turn never completes. The host toggles this on the combat edges.
    if (m_behavior && !m_behaviorSuspended) {
        m_context.self = this;
        m_behavior->update(deltaTime, m_context);
    }

    if (m_character) {
        m_character->update(deltaTime);
        this->position = m_character->getPosition();
    }

    if (m_attachedLightId >= 0 && m_context.lightManager) {
        m_context.lightManager->updatePointLightPosition(m_attachedLightId, getPosition() + glm::vec3(0, 2, 0));
    }
}

void NPCEntity::render(Graphics::RenderCoordinator* renderer) {
    if (m_character) m_character->render(renderer);
}

void NPCEntity::setPosition(const glm::vec3& pos) {
    Entity::setPosition(pos);
    if (m_character) m_character->setPosition(pos);
}

glm::vec3 NPCEntity::getFacing() const {
    return m_character ? m_character->getFacing() : Entity::getFacing();
}

glm::vec3 NPCEntity::getPosition() const {
    if (m_character) return m_character->getPosition();
    return position;
}

void NPCEntity::setMoveVelocity(const glm::vec3& velocity) {
    if (m_character) m_character->setMoveVelocity(velocity);
}

void NPCEntity::applyKnockback(const glm::vec3& velocity) {
    if (m_character) m_character->applyKnockback(velocity);
}

RagdollCharacter* NPCEntity::getRenderableCharacter() const {
    return m_character.get();
}

void NPCEntity::setBehavior(std::unique_ptr<NPCBehavior> behavior) {
    m_behavior = std::move(behavior);
}

void NPCEntity::setContext(Core::EntityRegistry* registry, Graphics::LightManager* lightManager,
                           UI::SpeechBubbleManager* speechBubbleManager, const std::string& entityId,
                           Graphics::DayNightCycle* dayNightCycle,
                           Core::LocationRegistry* locationRegistry,
                           ChunkManager* chunkManager,
                           RaycastVisualizer* raycastVisualizer) {
    m_context.entityRegistry = registry;
    m_context.lightManager = lightManager;
    m_context.speechBubbleManager = speechBubbleManager;
    m_context.selfId = entityId;
    m_context.self = this;
    m_context.dayNightCycle = dayNightCycle;
    m_context.locationRegistry = locationRegistry;
    m_context.chunkManager = chunkManager;
    m_context.raycastVisualizer = raycastVisualizer;

    // Wire voxel collision queries to the animated character
    if (m_character && chunkManager) {
        m_character->setChunkManager(chunkManager);
    }

    if (registry) {
        m_context.getEntityPosition = [registry](const std::string& id) -> glm::vec3 {
            auto* entity = registry->getEntity(id);
            return entity ? entity->getPosition() : glm::vec3(0.0f);
        };
    }
}

// ---------------------------------------------------------------------------
// CharacterSheet integration
// ---------------------------------------------------------------------------

void NPCEntity::setCharacterSheet(const Core::CharacterSheet& sheet) {
    m_sheet = sheet;
    // Sync HealthComponent max HP from the sheet so the two stay in agreement.
    if (m_health) {
        m_health->setMaxHealth(static_cast<float>(sheet.maxHP));
        m_health->setHealth(static_cast<float>(sheet.currentHP > 0 ? sheet.currentHP : sheet.maxHP));
    }

    // Apply the sheet race's visual (preset proportions + palette) — but only
    // if this NPC wasn't already given a race/preset appearance at spawn
    // (presetId set means someone chose a silhouette; don't clobber it).
    if (!sheet.raceId.empty() && m_character &&
        m_character->getAppearance().presetId.empty()) {
        nlohmann::json def = {{"race", sheet.raceId}};
        auto visual = Core::CharacterVisualResolver::resolve(def, m_name);
        if (visual.raceFound) {
            m_character->rebuildWithAppearance(visual.appearance);
        }
    }
}

Core::AttackRollResult NPCEntity::receiveAttack(
    int attackBonus,
    const Core::DiceExpression& damageDice,
    Core::DamageType damageType,
    bool hasAdvantage,
    bool hasDisadvantage)
{
    // Determine the target AC: prefer the sheet's value if present.
    int targetAC = m_sheet ? m_sheet->armorClass : 10;

    // Resolve via D&D rules (advantage/disadvantage cancel if both set).
    Core::DiceSystem dice;
    auto result = Core::AttackResolver::resolveAttack(
        attackBonus,
        targetAC,
        damageDice,
        damageType,
        Core::DamageResistance::Normal,  // TODO: derive from sheet resistances
        hasAdvantage,
        hasDisadvantage,
        dice);

    // Apply damage to HealthComponent and sync back to the sheet if present.
    if (result.hit && m_health) {
        m_health->takeDamage(static_cast<float>(result.finalDamage));
        if (m_sheet) {
            m_sheet->currentHP = static_cast<int>(m_health->getHealth());
        }
    }

    return result;
}

} // namespace Scene
} // namespace Phyxel
