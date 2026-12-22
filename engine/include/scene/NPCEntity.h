#pragma once

#include "scene/Entity.h"
#include "scene/NPCBehavior.h"
#include "scene/CharacterAppearance.h"
#include "graphics/Animation.h"
#include "core/HealthComponent.h"
#include "core/EquipmentSystem.h"
#include "core/CharacterSheet.h"
#include "core/AttackResolver.h"
#include "core/DamageTypes.h"
#include "ai/NeedsSystem.h"
#include "ai/WorldView.h"
#include "core/NpcTorchPolicy.h"
#include "ui/DialogueData.h"
#include <string>
#include <memory>
#include <optional>
#include <glm/glm.hpp>

namespace Phyxel {

namespace Physics { class PhysicsWorld; }
namespace Graphics { class RenderCoordinator; class LightManager; class DayNightCycle; }
namespace Core { class EntityRegistry; class LocationRegistry; }
class ChunkManager;
class RaycastVisualizer;

namespace Scene {

class AnimatedVoxelCharacter;
class RagdollCharacter;

/// An NPC entity that wraps an AnimatedVoxelCharacter and delegates
/// behavior to a pluggable NPCBehavior strategy.
class NPCEntity : public Entity {
public:
    NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
              const std::string& name, const std::string& animFile,
              const CharacterAppearance& appearance = CharacterAppearance{});

    /// Construct from in-memory skeleton data (procedural/template-based, no file re-read).
    NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
              const std::string& name, const CharacterAppearance& appearance,
              const Phyxel::Skeleton& skeleton, const Phyxel::VoxelModel& model,
              const std::vector<Phyxel::AnimationClip>& clips);

    /// Construct with physicsDriven flag (falls back to AnimatedVoxelCharacter).
    NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
              const std::string& name, const std::string& animFile,
              const CharacterAppearance& appearance, bool physicsDriven);

    /// Construct from cached template data with physicsDriven flag.
    NPCEntity(Physics::PhysicsWorld* physicsWorld, const glm::vec3& position,
              const std::string& name, const CharacterAppearance& appearance,
              const Phyxel::Skeleton& skeleton, const Phyxel::VoxelModel& model,
              const std::vector<Phyxel::AnimationClip>& clips, bool physicsDriven);

    ~NPCEntity() override;

    // Entity interface
    void update(float deltaTime) override;
    void render(Graphics::RenderCoordinator* renderer) override;

    // Position delegates to inner character
    void setPosition(const glm::vec3& pos) override;
    glm::vec3 getPosition() const override;
    /// The NPC faces the way its character does (the default rotation is never turned for an animated NPC).
    glm::vec3 getFacing() const override;
    void setMoveVelocity(const glm::vec3& velocity) override;
    void applyKnockback(const glm::vec3& velocity) override;

    // NPC identity
    const std::string& getName() const { return m_name; }

    // Behavior management
    void setBehavior(std::unique_ptr<NPCBehavior> behavior);
    NPCBehavior* getBehavior() const { return m_behavior.get(); }
    /// Hand the behaviour back (leaving none) - a finite move order keeps it to restore later.
    std::unique_ptr<NPCBehavior> takeBehavior() { return std::move(m_behavior); }

    /// Suspend the behavior while a turn-based encounter owns this body — the
    /// CharacterTurnBody drives it through the same velocity/control inputs the
    /// behavior writes, so a live behavior (Follow's deadzone hold, patrol
    /// steering) stalls the encounter. Hosts toggle this on the combat edges;
    /// the behavior object keeps its state and resumes untouched.
    void setBehaviorSuspended(bool suspended) { m_behaviorSuspended = suspended; }
    /// The game.json npc entry this NPC was spawned from (serialised JSON; empty for API/procedural spawns).
    /// set_npc_behavior reuses its loadout (faction, weapon, ranges) when it switches the behavior later.
    void setAuthoredDefinition(std::string json) { m_authoredDefinition = std::move(json); }
    const std::string& authoredDefinition() const { return m_authoredDefinition; }
    /// Where this NPC was spawned (its authored game.json position when it came from one): the target of
    /// walk_npc_to "to": "start".
    const glm::vec3& getSpawnPosition() const { return m_spawnPosition; }
    void setSpawnPosition(const glm::vec3& p) { m_spawnPosition = p; }
    bool isBehaviorSuspended() const { return m_behaviorSuspended; }

    // Interaction
    float getInteractionRadius() const { return m_interactionRadius; }
    void setInteractionRadius(float radius) { m_interactionRadius = radius; }
    /// game.json "interactable": false -- hostile encounter actors and cinematic extras: never an interaction target
    /// (no "[E] Talk to" prompt, E does nothing for it). Default true.
    void setInteractable(bool interactable) { m_interactable = interactable; }
    bool isInteractable() const { return m_interactable; }

    // Context wiring (set by NPCManager after construction)
    void setContext(Core::EntityRegistry* registry, Graphics::LightManager* lightManager,
                    UI::SpeechBubbleManager* speechBubbleManager, const std::string& entityId,
                    Graphics::DayNightCycle* dayNightCycle = nullptr,
                    Core::LocationRegistry* locationRegistry = nullptr,
                    ChunkManager* chunkManager = nullptr,
                    RaycastVisualizer* raycastVisualizer = nullptr);

    /// Set the 3D nav graph used by path-following behaviors (StoryDrivenBehavior).
    void setNavGraph(Core::NavGraph* navGraph) { m_context.navGraph = navGraph; }

    /// Set the async path service; when present, path-following behaviors query it
    /// off-thread instead of calling NavGraph::findPath synchronously.
    void setPathService(Core::PathService* pathService) { m_context.pathService = pathService; }

    void setDoorTraversalRequest(
        std::function<bool(const glm::vec3&, const glm::vec3&)> request) {
        m_context.requestDoorTraversal = std::move(request);
    }

    /// Set the combat system used by real-time combat behaviors to resolve NPC attacks.
    void setCombatSystem(Core::CombatSystem* combatSystem) { m_context.combatSystem = combatSystem; }

    /// An item the NPC carries in its hand when it has no combat weapon to show - a torch at
    /// night (the torch policy sets it). "" = empty hands. Drawn by Core::NpcHeldItems.
    void setCarriedItem(const std::string& itemId) { m_carriedItem = itemId; }
    const std::string& getCarriedItem() const { return m_carriedItem; }

    /// Torch policy + indoor latch (Core::NpcTorchPolicy; game.json npc "torch"). NPCManager
    /// lights / puts out the torch from it every frame.
    Core::NpcTorchState& torchState() { return m_torch; }
    const Core::NpcTorchState& torchState() const { return m_torch; }

    // Attached light (e.g. NPC carrying a lantern)
    void setAttachedLightId(int lightId) { m_attachedLightId = lightId; }
    int getAttachedLightId() const { return m_attachedLightId; }

    // Access inner animated character for animation control
    AnimatedVoxelCharacter* getAnimatedCharacter() const { return m_character.get(); }

    bool isPhysicsDriven() const { return false; }

    /// Get the underlying RagdollCharacter for rendering.
    RagdollCharacter* getRenderableCharacter() const;

    // Health
    Core::HealthComponent* getHealthComponent() override { return m_health.get(); }
    const Core::HealthComponent* getHealthComponent() const override { return m_health.get(); }

    // Equipment
    Core::EquipmentSlots& getEquipment() { return m_equipment; }
    const Core::EquipmentSlots& getEquipment() const { return m_equipment; }

    // Dialogue
    void setDialogueProvider(std::unique_ptr<UI::DialogueProvider> provider) { m_dialogueProvider = std::move(provider); }
    UI::DialogueProvider* getDialogueProvider() const { return m_dialogueProvider.get(); }

    // Social simulation subsystems (owned per-NPC)
    AI::NeedsSystem& getNeeds() { return m_needs; }
    const AI::NeedsSystem& getNeeds() const { return m_needs; }
    AI::WorldView& getWorldView() { return m_worldView; }
    const AI::WorldView& getWorldView() const { return m_worldView; }

    // -----------------------------------------------------------------------
    // D&D Character Sheet (optional — absent for non-RPG NPCs)
    // -----------------------------------------------------------------------

    void setCharacterSheet(const Core::CharacterSheet& sheet);

    Core::CharacterSheet*       getCharacterSheet()       { return m_sheet ? &*m_sheet : nullptr; }
    const Core::CharacterSheet* getCharacterSheet() const { return m_sheet ? &*m_sheet : nullptr; }
    bool hasCharacterSheet() const { return m_sheet.has_value(); }

    Core::AttackRollResult receiveAttack(
        int attackBonus,
        const Core::DiceExpression& damageDice,
        Core::DamageType damageType,
        bool hasAdvantage    = false,
        bool hasDisadvantage = false);

    /// resources/monsters stat-block id this NPC embodies ("" = none).
    /// Turn-based CombatAISystem prefers this over the entity-id guess when
    /// resolving the monster's AC/attacks from MonsterRegistry.
    void setMonsterId(const std::string& id) { m_monsterId = id; }
    const std::string& getMonsterId() const { return m_monsterId; }

    /// HOSTILE: this NPC fights the player on sight / when engaged (Core::EncounterInitiator,
    /// Ravenmere G-137). Set by the loader from an NPC's "hostile": true, and by hosts for
    /// every NPC that carries a combat-AI profile. Factions decide who fights WHOM inside a
    /// battle; this decides whether a fight starts at all.
    void setHostile(bool h) { m_hostile = h; }
    bool isHostile() const { return m_hostile; }

private:
    std::string m_authoredDefinition;
    glm::vec3 m_spawnPosition{0.0f};
    std::string m_monsterId;
    bool        m_hostile = false;
    bool        m_interactable = true;
    std::string m_name;
    std::unique_ptr<AnimatedVoxelCharacter> m_character;
    std::unique_ptr<NPCBehavior> m_behavior;
    bool m_behaviorSuspended = false;   ///< turn-based combat owns the body (see setBehaviorSuspended)
    std::unique_ptr<UI::DialogueProvider> m_dialogueProvider;
    NPCContext m_context;
    float m_interactionRadius = 3.0f;
    int m_attachedLightId = -1;
    std::string m_carriedItem;   ///< see setCarriedItem
    Core::NpcTorchState m_torch;   ///< see torchState
    std::unique_ptr<Core::HealthComponent> m_health = std::make_unique<Core::HealthComponent>(100.0f);
    Core::EquipmentSlots m_equipment;
    AI::NeedsSystem m_needs;
    AI::WorldView m_worldView;
    std::optional<Core::CharacterSheet> m_sheet;
};

} // namespace Scene
} // namespace Phyxel
