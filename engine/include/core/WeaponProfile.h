#pragma once

// WeaponProfile -- one data-authored weapon definition (docs/WeaponProperties.md, W1).
//
// A project item's "weapon" block (items.json) parsed and validated into a single profile that every combat path
// resolves hits from. Keys the engine does not implement are KEPT (`unsupported`) and reported, never silently
// dropped; an implemented key with a bad value is an error. Items without a block get a profile bridged from their
// RpgItemDefinition (same id) or from the legacy flat `damage`.

#include "core/DiceSystem.h"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace Phyxel {
namespace Core {

struct ItemDefinition;
struct RpgItemDefinition;

struct WeaponDamagePart {
    std::string dice;              // as authored ("2d8+1"); a constant ("3") is allowed
    DiceExpression expr;
    std::string type = "Physical"; // EXACT authored name; see knownType
    bool knownType = true;         // true = a DamageType name (resistances apply); false = a custom type
    nlohmann::json when;           // conditions (empty object = always)
    nlohmann::json toJson() const;
};

struct WeaponCritical {
    int threat = 20;               // crits on a d20 of threat..20
    int multiplier = 2;            // dice are rolled this many times; flat bonuses are not multiplied
};

struct WeaponBonus {
    int attack = 0;
    int damage = 0;
    nlohmann::json when;
};

struct WeaponOnHit {
    std::string condition;         // ConditionSystem name ("" = none)
    float seconds = -1.0f;         // condition duration; -1 = until removed
    float chance = 1.0f;           // 0..1
    nlohmann::json save;           // {"ability":"CON","dc":14} or empty
    bool hasDamage = false;
    WeaponDamagePart damage;       // extra damage on hit
    nlohmann::json toJson() const;
};

struct WeaponProfile {
    std::vector<WeaponDamagePart> damage;
    std::string versatile;         // two-handed dice ("" = none)
    WeaponCritical critical;
    int attackBonus = 0;
    int damageBonus = 0;
    std::vector<WeaponBonus> bonuses;
    std::vector<std::string> properties;
    nlohmann::json requirements = nlohmann::json::object();   // authored "requires"
    std::string requiresMode = "refuse";   // "refuse" the equip, or "penalty" (allowed, at disadvantage)
    std::vector<WeaponOnHit> onHit;
    float wielderHealthPerSecond = 0.0f;
    float chargesPerMinute = 0.0f;
    std::vector<std::string> sockets;      // socket types, in order
    std::string realTimeToHit = "always";  // "always" (contact = hit) or "roll" (d20 vs AC)

    std::string source = "none";           // "items.json" | "rpg_items" | "legacy damage" | "none"
    nlohmann::json unsupported = nlohmann::json::array();   // [{"path":..., "value":...}] kept verbatim
    std::vector<std::string> errors;       // bad values of implemented keys
    std::vector<std::string> warnings;     // one per unsupported key, naming it

    bool valid() const { return errors.empty(); }
    bool isWeapon() const { return !damage.empty(); }

    /// Parse an items.json "weapon" block. Never throws; problems land in errors / unsupported + warnings.
    static WeaponProfile parse(const nlohmann::json& block);
    /// Bridge from the 5e item data (dice, type, properties, flat magic bonuses; nat-20 x2 crits).
    static WeaponProfile fromRpg(const RpgItemDefinition& rpg);
    /// Bridge from the legacy flat ItemDefinition::damage: one constant part, always lands in real time.
    static WeaponProfile fromLegacyDamage(float damage);
    /// The effective profile of an item: its "weapon" block, else its rpg_items entry, else its flat damage.
    static WeaponProfile forItem(const ItemDefinition& item);

    nlohmann::json toJson() const;

    /// Strict dice check: "NdX", "NdX+M", "dX-M" (X in 4,6,8,10,12,20,100) or a plain integer.
    static bool parseDice(const std::string& text, DiceExpression& out);
};

} // namespace Core
} // namespace Phyxel
