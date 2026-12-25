#pragma once

// WeaponStrike -- the one strike resolver every combat path uses (docs/WeaponProperties.md, W2).
//
// Pure: given a WeaponProfile, who is swinging at what, and a die roller, it decides hit / critical and rolls every
// damage part (typed, conditional, resisted). It touches no engine state; the caller applies the result (damage per
// part, on-hit conditions). Deterministic for a given roller, so it is unit-tested with scripted dice.

#include "core/DamageTypes.h"
#include "core/WeaponProfile.h"

#include <functional>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace Phyxel {
namespace Core {

struct StrikeContext {
    /// "realtime": the weapon's realTimeToHit decides (contact = hit, or roll); "turn": always roll vs AC.
    std::string mode = "realtime";
    int attackerAttackBonus = 0;      // proficiency + ability, from the wielder's sheet (0 = none)
    int attackerDamageBonus = 0;      // ability modifier added to the primary part
    std::string wielderAlignment;
    bool twoHanded = false;           // wielded in two hands: versatile dice replace the primary part's
    bool offHand = false;             // H3: an off-hand strike adds no positive ability modifier to damage...
    bool twoWeaponFighting = false;   // ...unless the wielder has two-weapon fighting (5e)
    bool advantage = false;
    bool disadvantage = false;
    int targetAC = 10;
    std::vector<std::string> targetTags;
    std::vector<std::string> targetConditions;
    std::string targetFaction;
    std::string targetSpecies;
    const DamageResistances* targetResistances = nullptr;  // 5e types
    nlohmann::json customResistances;   // custom types by exact name: {"Ion": "vulnerable", "Energy": "resistant"}
    nlohmann::json targetSaves;         // save bonuses by ability: {"CON": 2}
    std::function<int(int sides)> rollDie;   // default: DiceSystem
    std::function<float()> rollChance;       // [0,1); default: DiceSystem::rollFloat
};

struct StrikePart {
    std::string source = "weapon";    // "weapon" | "onHit"
    std::string dice;                 // as rolled (versatile / crit shown in `rolls`)
    std::string type;
    bool knownType = true;
    std::string typeSource = "builtin";   // builtin | project | unregistered (DamageTypeRegistry)
    std::vector<int> rolls;           // every die rolled (crit: multiplier x count)
    int modifier = 0;                 // flat: dice modifier + bonuses (never multiplied)
    int rolled = 0;                   // sum(rolls) + modifier, floored at 0
    std::string resistance = "normal";  // normal | resistant | vulnerable | immune
    int applied = 0;                  // after resistance
    nlohmann::json toJson() const;
};

struct StrikeOnHit {
    std::string condition;
    float seconds = -1.0f;
    bool triggered = false;           // chance passed and the save (if any) failed
    float chanceRoll = 0.0f;
    int saveRoll = 0;                 // d20 + bonus (0 = no save)
    int saveDC = 0;
    std::string reason;
    nlohmann::json toJson() const;
};

struct StrikeResult {
    bool hit = false;
    bool critical = false;
    bool rolledToHit = false;
    int d20 = 0;                      // the d20 used (0 = no roll)
    int d20Dropped = 0;               // advantage / disadvantage: the other d20
    int attackTotal = 0;
    int targetAC = 0;
    int multiplier = 1;
    std::vector<StrikePart> parts;
    int total = 0;                    // sum of applied
    std::vector<StrikeOnHit> onHit;   // conditions decided here, applied by the caller
    std::vector<std::string> reasons; // why: crits, skipped parts, misses
    nlohmann::json toJson() const;
};

class WeaponStrike {
public:
    static StrikeResult resolve(const WeaponProfile& profile, const StrikeContext& ctx);
    /// Does a `when` block hold for this context? Empty / null = always.
    static bool conditionsHold(const nlohmann::json& when, const StrikeContext& ctx, std::string* whyNot = nullptr);
    /// A context from JSON (the simulate route, harnesses). `resistances` receives the 5e set and must outlive the
    /// context. Unknown keys are listed in `ignored` (never silently dropped).
    static StrikeContext contextFromJson(const nlohmann::json& j, DamageResistances& resistances,
                                         std::vector<std::string>* ignored = nullptr);
};

} // namespace Core
} // namespace Phyxel
