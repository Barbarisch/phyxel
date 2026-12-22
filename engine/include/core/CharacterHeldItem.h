#pragma once
#include <optional>

#include <functional>
#include <cstdint>
#include <string>

#include <glm/glm.hpp>

namespace Phyxel {
class VoxelTemplate;
namespace Scene { class AnimatedVoxelCharacter; }
namespace Core {

class ItemEffectSystem;
class KinematicVoxelManager;
struct ItemDefinition;

/// One visible fine-voxel item attached to an animated character's hand.
///
/// NpcHeldItems reconciles a whole NPC population. This smaller reusable
/// primitive supplies the same mesh, grip, moveset, and ItemEffectSystem
/// contract for a player or any individually owned character, so generated
/// standalone games no longer need editor-only held-item code.
class CharacterHeldItem {
public:
    using TemplateResolver = std::function<const VoxelTemplate*(const ItemDefinition&)>;

    struct PoseTelemetry {
        bool valid = false;
        std::uint64_t samples = 0;
        glm::vec3 boneGripWorld{0.0f};
        glm::vec3 itemGripWorld{0.0f};
        glm::vec3 longAxisWorld{0.0f, 1.0f, 0.0f};
        float gripError = 0.0f;
        float axisDeltaDegrees = 0.0f;
    };

    CharacterHeldItem(std::string instanceId,
                      KinematicVoxelManager* kinematic,
                      TemplateResolver resolver,
                      ItemEffectSystem* effects = nullptr);
    ~CharacterHeldItem();

    CharacterHeldItem(const CharacterHeldItem&) = delete;
    CharacterHeldItem& operator=(const CharacterHeldItem&) = delete;

    void setCharacter(Scene::AnimatedVoxelCharacter* character);
    void setItem(std::string itemId);
    void update();
    void clear();

    const std::string& desiredItem() const { return desiredItemId_; }
    const std::string& heldItem() const { return heldItemId_; }
    const std::string& meshId() const { return meshId_; }
    const std::string& effectInstanceId() const { return instanceId_; }
    const PoseTelemetry& poseTelemetry() const { return poseTelemetry_; }
    bool worldAabb(glm::vec3& outMin, glm::vec3& outMax) const;
    bool worldPoint(const glm::vec3& localPoint, glm::vec3& outWorld) const;

private:
    void rebuild();
    void applyMoveset(const ItemDefinition* definition);

    std::string instanceId_;
    KinematicVoxelManager* kinematic_ = nullptr;
    TemplateResolver resolver_;
    ItemEffectSystem* effects_ = nullptr;
    Scene::AnimatedVoxelCharacter* character_ = nullptr;
    Scene::AnimatedVoxelCharacter* attachedCharacter_ = nullptr;
    std::string desiredItemId_;
    std::string heldItemId_;
    std::string failedItemId_;
    std::string meshId_;
    int anchorId_ = -1;
    bool effectsRegistered_ = false;
    PoseTelemetry poseTelemetry_;
    glm::vec3 previousLongAxis_{0.0f, 1.0f, 0.0f};
    bool hasPreviousLongAxis_ = false;
    std::optional<glm::vec3> secondGrip_;   // H1: where the other hand holds the item; none = one hand
};

} // namespace Core
} // namespace Phyxel
