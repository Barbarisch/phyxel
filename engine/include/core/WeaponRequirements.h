#pragma once
/// Equip restrictions of a weapon block's `requires` (docs/WeaponProperties.md W4).
///
/// Keys: feats (all of them), species / alignment / class (any one of the listed), abilities ({"STR": 13}, every
/// minimum). Read from the wielder's character sheet when it has one (feats, classes, ability scores, race) and
/// from its `combat` block (game.json: feats, classes, abilities, species, alignment) otherwise - so a game without
/// character sheets can still author who may wield what. Matching is case-insensitive.
///
/// `requiresMode` "refuse": the equip is refused with every unmet requirement named. "penalty": the equip is
/// allowed and every strike rolls at disadvantage.

#include <string>
#include <vector>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Scene { class Entity; }
namespace Core {

struct WeaponProfile;
struct CharacterSheet;

struct WeaponRequirementCheck {
    bool met = true;                    // every requirement satisfied (true when the weapon has none)
    bool refuse = false;                // unmet and requiresMode "refuse": do not equip
    bool penalty = false;               // unmet and requiresMode "penalty": equip, strikes at disadvantage
    std::vector<std::string> unmet;     // one sentence per unmet requirement
    nlohmann::json toJson() const;
};

/// `sheet` may be null (no character sheet): the wielder's combat traits are used.
WeaponRequirementCheck checkWeaponRequirements(const WeaponProfile& weapon, const Scene::Entity* wielder,
                                               const CharacterSheet* sheet);

/// The same for an item id: an item without a weapon block (or without requirements) is always met.
WeaponRequirementCheck checkItemRequirements(const std::string& itemId, const Scene::Entity* wielder,
                                             const CharacterSheet* sheet);

/// The wielder's sheet when it is an NPC that has one (null otherwise).
const CharacterSheet* characterSheetOf(const Scene::Entity* entity);

} // namespace Core
} // namespace Phyxel
