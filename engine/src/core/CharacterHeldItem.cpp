#include "core/CharacterHeldItem.h"

#include "core/HeldHands.h"
#include "core/ItemDefinition.h"
#include "core/ItemEffectSystem.h"
#include "core/ItemPropManager.h"
#include "core/ItemRegistry.h"
#include "core/KinematicVoxelManager.h"
#include "core/MeleeAnimMapper.h"
#include "core/NpcHeldItems.h"
#include "core/RpgItem.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cmath>

namespace Phyxel {
namespace Core {

CharacterHeldItem::CharacterHeldItem(std::string instanceId,
                                     KinematicVoxelManager* kinematic,
                                     TemplateResolver resolver,
                                     ItemEffectSystem* effects)
    : instanceId_(std::move(instanceId)), kinematic_(kinematic),
      resolver_(std::move(resolver)), effects_(effects) {}

CharacterHeldItem::~CharacterHeldItem() { clear(); }

void CharacterHeldItem::setCharacter(Scene::AnimatedVoxelCharacter* character) {
    if (character_ == character) return;
    clear();
    character_ = character;
    failedItemId_.clear();
}

void CharacterHeldItem::abandon() {
    attachedCharacter_ = nullptr;
    Scene::AnimatedVoxelCharacter* keep = character_;
    character_ = nullptr;          // applyMoveset(nullptr) in clear() must not touch it either
    clear();
    (void)keep;
    failedItemId_.clear();
}

void CharacterHeldItem::setItem(std::string itemId) {
    if (desiredItemId_ == itemId) return;
    desiredItemId_ = std::move(itemId);
    failedItemId_.clear();
}

void CharacterHeldItem::setOffHand(bool offHand) {
    if (offHand_ == offHand) return;
    clear();
    offHand_ = offHand;
    failedItemId_.clear();
}

void CharacterHeldItem::applyMoveset(const ItemDefinition* definition) {
    if (!character_ || offHand_) return;   // the main hand owns the moveset and grip factors
    auto& mapper = MeleeAnimMapper::instance();
    if (!mapper.isLoaded())
        mapper.loadConfig("resources/rpg_items/anim/melee_anim_families.json");
    auto& rpg = RpgItemRegistry::instance();
    if (rpg.count() == 0) rpg.loadFromDirectory("resources/rpg_items");
    const MeleeMovesetDef source = mapper.resolveMovesetDef(definition);
    Scene::AnimatedVoxelCharacter::MeleeMoveset moveset;
    moveset.lightChain = source.lightChain;
    moveset.heavy = source.heavy;
    moveset.block = source.block;
    moveset.attackRate = source.attackRate;
    moveset.chainWindowFrac = source.chainWindowFrac;
    moveset.blockHoldFrac = source.blockHoldFrac;
    moveset.itemClip = source.itemClip;
    character_->setMoveset(std::move(moveset));
    const auto grip = mapper.resolveGripFactors(definition, nullptr);
    auto factors = character_->compositionFactors();
    factors.grip = grip.grip;
    factors.load = grip.load;
    character_->setCompositionFactors(factors);
}

void CharacterHeldItem::clear() {
    if (effectsRegistered_ && effects_)
        effects_->unregisterInstance(instanceId_);
    effectsRegistered_ = false;
    if (kinematic_ && !meshId_.empty()) kinematic_->remove(meshId_);
    meshId_.clear();
    if (attachedCharacter_ && anchorId_ >= 0)
        attachedCharacter_->detachFromBone(anchorId_);
    if (attachedCharacter_ && !offHand_) attachedCharacter_->clearOffHandTarget();
    anchorId_ = -1;
    bone_.clear();
    secondGrip_.reset();
    heldItemId_.clear();
    attachedCharacter_ = nullptr;
    poseTelemetry_ = {};
    hasPreviousLongAxis_ = false;
    applyMoveset(nullptr);
}

void CharacterHeldItem::rebuild() {
    clear();
    if (!character_ || desiredItemId_.empty() || desiredItemId_ == failedItemId_ ||
        !kinematic_) return;
    const ItemDefinition* definition = ItemRegistry::instance().getItem(desiredItemId_);
    if (!definition || !definition->holdable || definition->templateFile.empty()) {
        failedItemId_ = desiredItemId_;
        return;
    }
    const VoxelTemplate* voxelTemplate = resolver_ ? resolver_(*definition) : nullptr;
    std::vector<KinematicVoxel> voxels;
    if (voxelTemplate) voxels = ItemPropManager::voxelsFromTemplate(*voxelTemplate);
    {
        auto& melee = MeleeAnimMapper::instance();
        if (!melee.isLoaded()) melee.loadConfig("resources/rpg_items/anim/melee_anim_families.json");
        if (!offHand_)
            secondGrip_ = HeldHands::secondGripPoint(*definition, melee.resolveGripFactors(definition, nullptr).grip, voxels);
    }
    if (voxels.empty()) {
        failedItemId_ = desiredItemId_;
        LOG_WARN("CharacterHeldItem", "'{}' cannot load item template for '{}'",
                 instanceId_, desiredItemId_);
        return;
    }
    meshId_ = kinematic_->add(instanceId_ + "_mesh", std::move(voxels));
    kinematic_->setPushesDebris(meshId_, true);
    // Same address the renderer's camera-owner provider returns (a RagdollCharacter*), so the item hides with it.
    kinematic_->setAttachedTo(meshId_, static_cast<const void*>(static_cast<Scene::RagdollCharacter*>(character_)));
    std::string bone = definition->held.gripBone;
    glm::vec3 offset = definition->held.gripOffset;
    if (offHand_) {
        bone = !definition->held.offGripBone.empty() ? definition->held.offGripBone
             : !character_->offHandBoneName().empty() ? character_->offHandBoneName()
             : std::string("LeftHand");
        offset = definition->held.offOffset();
    }
    anchorId_ = character_->attachToBone(bone, glm::vec3(0.02f), offset,
                                         glm::vec4(0.0f), instanceId_ + "_anchor");
    if (anchorId_ < 0) {
        kinematic_->remove(meshId_);
        meshId_.clear();
        failedItemId_ = desiredItemId_;
        return;
    }
    attachedCharacter_ = character_;
    heldItemId_ = desiredItemId_;
    bone_ = bone;
    applyMoveset(definition);
    if (effects_ && !definition->effects.empty()) {
        KinematicVoxelManager* kinematic = kinematic_;
        const std::string mesh = meshId_;
        effects_->registerInstance(instanceId_, definition, true,
            [kinematic, mesh] { return kinematic->getTransform(mesh); });
        effectsRegistered_ = true;
    }
    LOG_INFO("CharacterHeldItem", "'{}' now holds '{}' on '{}'{}", instanceId_, heldItemId_, bone_,
             offHand_ ? " (off hand)" : "");
}

void CharacterHeldItem::update() {
    if (attachedCharacter_ != character_ || heldItemId_ != desiredItemId_)
        rebuild();
    if (!character_ || meshId_.empty() || anchorId_ < 0) return;
    const ItemDefinition* definition = ItemRegistry::instance().getItem(heldItemId_);
    glm::vec3 position;
    glm::quat rotation;
    if (!definition || !character_->getAttachmentTransform(anchorId_, position, rotation)) {
        clear();
        failedItemId_ = desiredItemId_;
        return;
    }
    const glm::mat4 transform = NpcHeldItems::gripTransform(position, rotation, *definition, offHand_);
    kinematic_->setTransform(meshId_, transform);

    // Compare the actual item-frame origin with the authoritative rendered bone
    // plus its authored bone-local grip offset. This catches ordering or
    // transform-frame regressions in a packaged game without assuming that every
    // imported mesh uses the same local grip-point convention.
    glm::vec3 boneGripWorld(0.0f);
    glm::quat boneRotation(1.0f, 0.0f, 0.0f, 0.0f);
    if (character_->getBoneWorldTransform(bone_, boneGripWorld, boneRotation)) {
        boneGripWorld += boneRotation * (offHand_ ? definition->held.offOffset() : definition->held.gripOffset);
        const glm::vec3 itemGripWorld(transform[3]);
        glm::vec3 longAxisWorld = glm::vec3(transform * glm::vec4(0, 1, 0, 0));
        const float axisLength = glm::length(longAxisWorld);
        if (axisLength > 1.0e-6f) longAxisWorld /= axisLength;

        float axisDeltaDegrees = 0.0f;
        if (hasPreviousLongAxis_) {
            const float cosine = std::clamp(glm::dot(previousLongAxis_, longAxisWorld), -1.0f, 1.0f);
            axisDeltaDegrees = glm::degrees(std::acos(cosine));
        }
        previousLongAxis_ = longAxisWorld;
        hasPreviousLongAxis_ = true;
        poseTelemetry_.valid = true;
        ++poseTelemetry_.samples;
        poseTelemetry_.boneGripWorld = boneGripWorld;
        poseTelemetry_.itemGripWorld = itemGripWorld;
        poseTelemetry_.longAxisWorld = longAxisWorld;
        poseTelemetry_.gripError = glm::length(itemGripWorld - boneGripWorld);
        poseTelemetry_.axisDeltaDegrees = axisDeltaDegrees;
    } else {
        poseTelemetry_.valid = false;
    }
    if (offHand_) return;   // the off-hand item never drives the off-hand pin
    if (secondGrip_)
        character_->setOffHandTarget(glm::vec3(transform * glm::vec4(*secondGrip_, 1.0f)),
                                     definition->held.contactTolerance());
    else
        character_->clearOffHandTarget();
}

bool CharacterHeldItem::worldAabb(glm::vec3& outMin, glm::vec3& outMax) const {
    return kinematic_ && !meshId_.empty() && kinematic_->worldAabb(meshId_, outMin, outMax);
}

bool CharacterHeldItem::worldPoint(const glm::vec3& localPoint, glm::vec3& outWorld) const {
    if (!kinematic_ || meshId_.empty()) return false;
    outWorld = glm::vec3(kinematic_->getTransform(meshId_) * glm::vec4(localPoint, 1.0f));
    return true;
}

} // namespace Core
} // namespace Phyxel
