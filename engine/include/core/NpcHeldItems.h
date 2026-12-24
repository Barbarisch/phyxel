#pragma once
#include <optional>

#include <functional>
#include <memory>
#include <string>
#include <unordered_map>

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

namespace Phyxel {

class VoxelTemplate;
namespace Scene { class NPCEntity; }

namespace Core {

class NPCManager;
class KinematicVoxelManager;
class ItemEffectSystem;
class CharacterHeldItem;
struct ItemDefinition;

// ============================================================================
// NpcHeldItems — what every NPC holds in its hand, drawn and alive.
//
// One engine class for the editor and the shipped game (both used to keep their own
// combat-weapon-only copy: Application::updateNpcHeldItems and the scaffold's
// equipNpcWeapons/updateHeldWeapons, with DIFFERENT grip-rotation math). Per frame it
// reconciles each NPC's DESIRED item (desiredItem: the melee/ranged combat weapon, else the EQUIPPED
// main-hand item (equip_item), else the item the NPC is carrying - a torch at night,
// NPCEntity::setCarriedItem) with what is drawn: builds the item's kinematic voxel mesh from
// its template, attaches it to the grip bone, follows the bone, and registers the item's
// EFFECTS with ItemEffectSystem so a torch's flame and light ride the hand (neither old copy
// registered effects - an NPC torch would have been a dark stick). The mesh pushes GPU debris
// (DebrisInteractionPlan 3b), and the item sets the character's A3 composition factors
// (grip class + load band, MeleeAnimMapper) and pins the off-hand to a two-handed item's
// second grip. Ravenmere T-73 / the torch feature, 2026-09-26; merged with upstream's
// 2026-09-29 / 10-0x editor additions on 2026-10-14.
// ============================================================================
class NpcHeldItems {
public:
    /// Resolve an item's .voxel template (the editor: ItemPropManager::resolveItemTemplate;
    /// the shell: its template manager). nullptr = not loadable, the item is not drawn.
    using TemplateResolver = std::function<const VoxelTemplate*(const ItemDefinition&)>;

    NpcHeldItems(KinematicVoxelManager* kinematic, TemplateResolver resolve,
                 ItemEffectSystem* effects = nullptr);
    ~NpcHeldItems();

    void setItemEffectSystem(ItemEffectSystem* effects) { m_effects = effects; }

    /// Per frame: rebuild changed items, follow the grip bones, drop NPCs that are gone.
    void update(NPCManager& npcs);

    /// The item an NPC should be holding: its combat weapon if it has one, else its equipped
    /// main-hand item, else its carried item. "" = empty hands. Unknown / unholdable /
    /// template-less items read "".
    static std::string desiredItem(const Scene::NPCEntity& npc);

    /// The item currently DRAWN in an NPC's hand ("" = none) - for tests and the test API.
    std::string heldItem(const std::string& npcName) const;
    /// The kinematic mesh id of that item ("" = none).
    std::string heldMeshId(const std::string& npcName) const;
    /// Current world-space bounds of the drawn item. This is useful to gameplay,
    /// diagnostics, and cinematic validation that must reason about the visible
    /// weapon rather than just the owner's logical equipment slot.
    bool heldWorldAabb(const std::string& npcName, glm::vec3& outMin,
                       glm::vec3& outMax) const;
    /// Transform a template-local point through the live held mesh. Ranged
    /// weapons use this for their authored muzzle anchor; false means the item
    /// is not currently drawn or its kinematic transform is unavailable.
    bool heldWorldPoint(const std::string& npcName, const glm::vec3& localPoint,
                        glm::vec3& outWorld) const;
    /// H2: the item drawn in an NPC's OFF hand ("" = none), the bone it is on, and why an
    /// equipped off-hand item is not drawn ("" = not refused).
    std::string heldOffItem(const std::string& npcName) const;
    std::string offHandBone(const std::string& npcName) const;
    std::string offHandRefusal(const std::string& npcName) const;
    /// The kinematic mesh id of the off-hand item ("" = none).
    std::string heldOffMeshId(const std::string& npcName) const;
    size_t count() const { return m_held.size(); }
    /// The ItemEffectSystem instance id an NPC's held item registers under.
    static std::string effectInstanceId(const std::string& npcName) { return "npcheld_" + npcName; }

    /// The world transform the grip math produces for an item held at a bone attachment
    /// (translate * rotate(attachment) * euler(x, y, z applied in that order) * scale).
    /// Public so the editor, the shell and the tests share one grip convention.
    static glm::mat4 gripTransform(const glm::vec3& pos, const glm::quat& rot,
                                   const ItemDefinition& def, bool offHand = false);

    /// Remove every drawn item and its effects (scene unload / shutdown).
    void clear();

private:
    struct Held {
        std::string itemId;
        std::string kinId;
        int anchorId = -1;
        bool effects = false;
        std::string failed;   ///< an item that could not be drawn; not retried until the want changes
        const void* body = nullptr;   ///< the character the anchor belongs to (a same-named NPC after a reload is a different body)
        std::optional<glm::vec3> secondGrip;   ///< H1: where the other hand holds the item (template frame); none = one hand
    };
    void drop(const std::string& npcName, Held& held, Scene::NPCEntity* npc);

    KinematicVoxelManager* m_kin = nullptr;
    TemplateResolver m_resolve;
    ItemEffectSystem* m_effects = nullptr;
    std::unordered_map<std::string, Held> m_held;   // npc name -> drawn item
    std::unordered_map<std::string, std::unique_ptr<CharacterHeldItem>> m_off;   // H2: npc name -> off-hand item
    std::unordered_map<std::string, std::string> m_offRefused;                    // H2: npc name -> refusal reason
};

} // namespace Core
} // namespace Phyxel
