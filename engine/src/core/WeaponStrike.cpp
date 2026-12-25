#include "core/WeaponStrike.h"
#include "core/DamageTypeRegistry.h"

#include "core/DiceSystem.h"

#include <algorithm>
#include <cctype>

namespace Phyxel {
namespace Core {

using json = nlohmann::json;

namespace {

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// A `when` value is a string or an array of strings: any one matching is enough.
bool anyMatches(const json& want, const std::vector<std::string>& have) {
    auto match = [&](const json& w) {
        if (!w.is_string()) return false;
        const std::string lw = lower(w.get<std::string>());
        for (const auto& h : have) if (lower(h) == lw) return true;
        return false;
    };
    if (want.is_array()) {
        for (const auto& w : want) if (match(w)) return true;
        return false;
    }
    return match(want);
}

std::string describe(const json& v) { return v.is_string() ? v.get<std::string>() : v.dump(); }

int rollDie(const StrikeContext& ctx, int sides) {
    if (ctx.rollDie) return ctx.rollDie(sides);
    return DiceSystem::roll(static_cast<DieType>(sides)).total;
}

float rollChance(const StrikeContext& ctx) {
    return ctx.rollChance ? ctx.rollChance() : DiceSystem::rollFloat();
}

std::string resistanceFor(const StrikeContext& ctx, const WeaponDamagePart& part) {
    if (part.knownType) {
        if (!ctx.targetResistances) return "normal";
        try {
            switch (ctx.targetResistances->getResistance(damageTypeFromString(part.type.c_str()))) {
                case DamageResistance::Resistant:  return "resistant";
                case DamageResistance::Vulnerable: return "vulnerable";
                case DamageResistance::Immune:     return "immune";
                default:                           return "normal";
            }
        } catch (...) { return "normal"; }
    }
    if (ctx.customResistances.is_object()) {
        for (auto it = ctx.customResistances.begin(); it != ctx.customResistances.end(); ++it) {
            if (lower(DamageTypeRegistry::instance().canonical(it.key())) == lower(part.type) && it->is_string()) {
                const std::string r = lower(it->get<std::string>());
                if (r == "resistant" || r == "vulnerable" || r == "immune") return r;
            }
        }
    }
    return "normal";
}

StrikePart rollPart(const StrikeContext& ctx, const WeaponDamagePart& part, const DiceExpression& expr,
                    const std::string& diceText, int multiplier, int extraFlat, const std::string& source) {
    StrikePart out;
    out.source = source;
    out.dice = diceText;
    out.type = part.type;
    out.knownType = part.knownType;
    out.typeSource = part.typeSource;
    const int dice = expr.count * multiplier;
    int sum = 0;
    for (int i = 0; i < dice; ++i) {
        const int r = rollDie(ctx, static_cast<int>(expr.die));
        out.rolls.push_back(r);
        sum += r;
    }
    out.modifier = expr.modifier + extraFlat;
    out.rolled = std::max(0, sum + out.modifier);
    out.resistance = resistanceFor(ctx, part);
    if (out.resistance == "immune") out.applied = 0;
    else if (out.resistance == "resistant") out.applied = out.rolled / 2;   // 5e: halved, rounded down
    else if (out.resistance == "vulnerable") out.applied = out.rolled * 2;
    else out.applied = out.rolled;
    return out;
}

} // namespace

bool WeaponStrike::conditionsHold(const json& when, const StrikeContext& ctx, std::string* whyNot) {
    if (!when.is_object() || when.empty()) return true;
    auto fail = [&](const std::string& why) { if (whyNot) *whyNot = why; return false; };
    for (auto it = when.begin(); it != when.end(); ++it) {
        const std::string& k = it.key();
        const json& v = it.value();
        if (k == "targetTag") {
            if (!anyMatches(v, ctx.targetTags)) return fail("target has no tag " + describe(v));
        } else if (k == "targetCondition") {
            if (!anyMatches(v, ctx.targetConditions)) return fail("target is not " + describe(v));
        } else if (k == "targetFaction") {
            if (!anyMatches(v, {ctx.targetFaction})) return fail("target faction is not " + describe(v));
        } else if (k == "targetSpecies") {
            if (!anyMatches(v, {ctx.targetSpecies})) return fail("target species is not " + describe(v));
        } else if (k == "wielderAlignment") {
            if (!anyMatches(v, {ctx.wielderAlignment})) return fail("wielder alignment is not " + describe(v));
        } else if (k == "twoHanded") {
            if (!v.is_boolean() || v.get<bool>() != ctx.twoHanded)
                return fail(std::string("needs ") + (ctx.twoHanded ? "one" : "two") + "-handed");
        } else {
            return fail("unknown condition " + k);   // parse() already refuses these; never apply one here
        }
    }
    return true;
}

StrikeResult WeaponStrike::resolve(const WeaponProfile& profile, const StrikeContext& ctx) {
    StrikeResult r;
    r.targetAC = ctx.targetAC;
    if (!profile.isWeapon()) {
        r.reasons.push_back("no damage parts: not a weapon");
        return r;
    }

    // --- to-hit -------------------------------------------------------------------------------------------------
    int bonusAttack = 0, bonusDamage = 0;
    for (const auto& b : profile.bonuses) {
        std::string why;
        if (conditionsHold(b.when, ctx, &why)) { bonusAttack += b.attack; bonusDamage += b.damage; }
        else if (b.attack || b.damage) r.reasons.push_back("bonus skipped: " + why);
    }
    int d20 = rollDie(ctx, 20);
    if (ctx.advantage != ctx.disadvantage) {     // both cancel out (5e)
        const int other = rollDie(ctx, 20);
        const int keep = ctx.advantage ? std::max(d20, other) : std::min(d20, other);
        r.d20Dropped = (keep == d20) ? other : d20;
        d20 = keep;
    }
    r.d20 = d20;
    r.attackTotal = d20 + ctx.attackerAttackBonus + profile.attackBonus + bonusAttack;
    const bool threat = d20 >= profile.critical.threat;
    const bool alwaysHits = ctx.mode == "realtime" && profile.realTimeToHit == "always";
    r.rolledToHit = !alwaysHits;
    if (alwaysHits) {
        r.hit = true;
        r.critical = threat;
    } else if (d20 == 1) {
        r.hit = false;
        r.reasons.push_back("natural 1: miss");
    } else if (threat) {
        r.hit = true;           // a d20 in the threat range always hits, and crits
        r.critical = true;
    } else {
        r.hit = r.attackTotal >= ctx.targetAC;
        if (!r.hit)
            r.reasons.push_back("miss: " + std::to_string(r.attackTotal) + " vs AC " + std::to_string(ctx.targetAC));
    }
    if (!r.hit) return r;
    r.multiplier = r.critical ? profile.critical.multiplier : 1;
    if (r.critical)
        r.reasons.push_back("critical: d20 " + std::to_string(d20) + " >= threat " +
                            std::to_string(profile.critical.threat) + ", dice x" + std::to_string(r.multiplier));

    // --- damage parts -------------------------------------------------------------------------------------------
    bool primaryDone = false;
    for (std::size_t i = 0; i < profile.damage.size(); ++i) {
        const auto& part = profile.damage[i];
        std::string why;
        if (!conditionsHold(part.when, ctx, &why)) {
            r.reasons.push_back("part " + std::to_string(i) + " (" + part.type + ") skipped: " + why);
            continue;
        }
        DiceExpression expr = part.expr;
        std::string text = part.dice;
        int flat = 0;
        if (!primaryDone) {      // the first applicable part is the weapon's own: versatile + flat bonuses
            DiceExpression v;
            if (ctx.twoHanded && !profile.versatile.empty() && WeaponProfile::parseDice(profile.versatile, v)) {
                expr.count = v.count;
                expr.die = v.die;
                text = profile.versatile;
                r.reasons.push_back("two-handed: versatile " + profile.versatile);
            }
            int ability = ctx.attackerDamageBonus;
            if (ctx.offHand && !ctx.twoWeaponFighting && ability > 0) {   // H3, docs/HandAttachments.md
                r.reasons.push_back("off hand: ability modifier +" + std::to_string(ability) +
                                    " not added (two-weapon rule)");
                ability = 0;
            }
            flat = ability + profile.damageBonus + bonusDamage;
            primaryDone = true;
        }
        r.parts.push_back(rollPart(ctx, part, expr, text, r.multiplier, flat, "weapon"));
    }

    // --- on hit -------------------------------------------------------------------------------------------------
    for (const auto& h : profile.onHit) {
        const float c = h.chance < 1.0f ? rollChance(ctx) : 0.0f;
        const bool chancePassed = h.chance >= 1.0f || c < h.chance;
        if (h.hasDamage) {
            if (chancePassed) r.parts.push_back(rollPart(ctx, h.damage, h.damage.expr, h.damage.dice, r.multiplier, 0, "onHit"));
            else r.reasons.push_back("on-hit damage did not trigger (" + std::to_string(c) + " >= " + std::to_string(h.chance) + ")");
        }
        if (h.condition.empty()) continue;
        StrikeOnHit o;
        o.condition = h.condition;
        o.seconds = h.seconds;
        o.chanceRoll = c;
        if (!chancePassed) {
            o.reason = "chance " + std::to_string(c) + " >= " + std::to_string(h.chance);
        } else if (h.save.is_object() && h.save.contains("dc") && h.save["dc"].is_number_integer()) {
            o.saveDC = h.save["dc"].get<int>();
            const std::string ability = h.save.value("ability", std::string(""));
            int bonus = 0;
            if (ctx.targetSaves.is_object() && ctx.targetSaves.contains(ability) && ctx.targetSaves[ability].is_number_integer())
                bonus = ctx.targetSaves[ability].get<int>();
            o.saveRoll = rollDie(ctx, 20) + bonus;
            o.triggered = o.saveRoll < o.saveDC;
            o.reason = (o.triggered ? "save failed: " : "saved: ") + std::to_string(o.saveRoll) + " vs DC " +
                       std::to_string(o.saveDC);
        } else {
            o.triggered = true;
        }
        r.onHit.push_back(o);
    }

    for (const auto& p : r.parts) r.total += p.applied;
    return r;
}

StrikeContext WeaponStrike::contextFromJson(const json& j, DamageResistances& resistances,
                                            std::vector<std::string>* ignored) {
    StrikeContext c;
    if (!j.is_object()) return c;
    auto strs = [](const json& v) {
        std::vector<std::string> out;
        if (v.is_string()) out.push_back(v.get<std::string>());
        else if (v.is_array()) for (const auto& e : v) if (e.is_string()) out.push_back(e.get<std::string>());
        return out;
    };
    for (auto it = j.begin(); it != j.end(); ++it) {
        const std::string& k = it.key();
        const json& v = it.value();
        if (k == "mode" && v.is_string()) c.mode = v.get<std::string>();
        else if (k == "attackBonus" && v.is_number_integer()) c.attackerAttackBonus = v.get<int>();
        else if (k == "damageBonus" && v.is_number_integer()) c.attackerDamageBonus = v.get<int>();
        else if (k == "wielderAlignment" && v.is_string()) c.wielderAlignment = v.get<std::string>();
        else if (k == "twoHanded" && v.is_boolean()) c.twoHanded = v.get<bool>();
        else if (k == "hand" && v.is_string()) c.offHand = v.get<std::string>() == "off";
        else if (k == "twoWeaponFighting" && v.is_boolean()) c.twoWeaponFighting = v.get<bool>();
        else if (k == "advantage" && v.is_boolean()) c.advantage = v.get<bool>();
        else if (k == "disadvantage" && v.is_boolean()) c.disadvantage = v.get<bool>();
        else if (k == "targetAC" && v.is_number_integer()) c.targetAC = v.get<int>();
        else if (k == "targetTags") c.targetTags = strs(v);
        else if (k == "targetConditions") c.targetConditions = strs(v);
        else if (k == "targetFaction" && v.is_string()) c.targetFaction = v.get<std::string>();
        else if (k == "targetSpecies" && v.is_string()) c.targetSpecies = v.get<std::string>();
        else if (k == "resistances" && v.is_object()) {
            json known = json::object();
            json custom = json::object();
            for (const char* mode : {"resistant", "vulnerable", "immune"}) {
                if (!v.contains(mode)) continue;
                for (const auto& name : strs(v[mode])) {
                    try { (void)damageTypeFromString(name.c_str()); known[mode].push_back(name); }
                    catch (...) { custom[name] = mode; }
                }
            }
            try { resistances.fromJson(known); } catch (...) {}
            c.targetResistances = &resistances;
            c.customResistances = custom;
        }
        else if (k == "saves" && v.is_object()) c.targetSaves = v;
        else if (ignored) ignored->push_back(k);
    }
    return c;
}

json StrikePart::toJson() const {
    return {{"source", source}, {"dice", dice}, {"type", type}, {"knownType", knownType}, {"typeSource", typeSource},
            {"rolls", rolls},
            {"modifier", modifier}, {"rolled", rolled}, {"resistance", resistance}, {"applied", applied}};
}

json StrikeOnHit::toJson() const {
    json j = {{"condition", condition}, {"seconds", seconds}, {"triggered", triggered}, {"reason", reason}};
    if (saveDC) { j["saveRoll"] = saveRoll; j["saveDC"] = saveDC; }
    return j;
}

json StrikeResult::toJson() const {
    json parts_ = json::array();
    for (const auto& p : parts) parts_.push_back(p.toJson());
    json onHit_ = json::array();
    for (const auto& o : onHit) onHit_.push_back(o.toJson());
    json j = {{"hit", hit}, {"critical", critical}, {"rolledToHit", rolledToHit}, {"d20", d20},
              {"attackTotal", attackTotal}, {"targetAC", targetAC}, {"multiplier", multiplier},
              {"parts", parts_}, {"total", total}, {"onHit", onHit_}, {"reasons", reasons}};
    if (d20Dropped) j["d20Dropped"] = d20Dropped;
    return j;
}

} // namespace Core
} // namespace Phyxel
