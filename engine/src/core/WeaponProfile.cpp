#include "core/WeaponProfile.h"
#include "core/DamageTypeRegistry.h"

#include "core/ConditionSystem.h"
#include "core/DamageTypes.h"
#include "core/ItemDefinition.h"
#include "core/ItemRegistry.h"
#include "core/Inventory.h"
#include "core/RpgItem.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <regex>
#include <set>

namespace Phyxel {
namespace Core {

using json = nlohmann::json;

namespace {

// Keys this build implements; anything else is kept in `unsupported` and reported.
const std::set<std::string> kTopKeys = {
    "damage", "versatile", "critical", "attackBonus", "damageBonus", "bonuses", "properties", "requires",
    "requiresMode", "onHit", "regeneration", "sockets", "realTimeToHit"};
const std::set<std::string> kWhenKeys = {
    "targetTag", "targetFaction", "targetSpecies", "targetCondition", "wielderAlignment", "twoHanded"};
const std::set<std::string> kRequireKeys = {"feats", "species", "alignment", "abilities", "class"};

bool knownDamageType(const std::string& name, std::string& canonical) {
    try {
        canonical = damageTypeToString(damageTypeFromString(name.c_str()));
        return true;
    } catch (...) {
        return false;
    }
}

bool knownCondition(const std::string& name) {
    try { (void)conditionFromString(name.c_str()); return true; } catch (...) { return false; }
}

struct Ctx {
    WeaponProfile& p;
    void unsupported(const std::string& path, const json& value, const std::string& why) {
        p.unsupported.push_back({{"path", path}, {"value", value}, {"reason", why}});
        p.warnings.push_back("weapon." + path + ": " + why + " - kept, not applied");
    }
    void error(const std::string& path, const std::string& what) { p.errors.push_back("weapon." + path + ": " + what); }
};

// A `when` block: unknown condition keys make the owner unsupported (returns false).
bool checkWhen(Ctx& c, const std::string& path, const json& when) {
    if (when.is_null()) return true;
    if (!when.is_object()) { c.error(path, "must be an object of conditions"); return false; }
    bool ok = true;
    for (auto it = when.begin(); it != when.end(); ++it) {
        if (!kWhenKeys.count(it.key())) {
            c.unsupported(path + "." + it.key(), it.value(),
                          "unknown condition (known: targetTag, targetFaction, targetSpecies, targetCondition, "
                          "wielderAlignment, twoHanded); the whole entry is not applied");
            ok = false;
        }
    }
    return ok;
}

bool parsePart(Ctx& c, const std::string& path, const json& j, WeaponDamagePart& out) {
    if (!j.is_object()) { c.error(path, "must be an object {\"dice\":..., \"type\":...}"); return false; }
    bool ok = true;
    for (auto it = j.begin(); it != j.end(); ++it)
        if (it.key() != "dice" && it.key() != "type" && it.key() != "when")
            c.unsupported(path + "." + it.key(), it.value(), "unknown damage-part key");
    if (!j.contains("dice") || !(j["dice"].is_string() || j["dice"].is_number_integer())) {
        c.error(path + ".dice", "required: a dice string like \"2d8+1\" or an integer");
        return false;
    }
    out.dice = j["dice"].is_string() ? j["dice"].get<std::string>() : std::to_string(j["dice"].get<int>());
    if (!WeaponProfile::parseDice(out.dice, out.expr)) {
        c.error(path + ".dice", "'" + out.dice + "' is not NdX[+M] with N 1-100 and X 1-1000 (or an integer)");
        ok = false;
    }
    if (j.contains("type")) {
        if (!j["type"].is_string() || j["type"].get<std::string>().empty()) {
            c.error(path + ".type", "must be a non-empty string");
            ok = false;
        } else {
            // Built-in spelling, a project damage type (game.json "damageTypes", aliases fold onto the id), or
            // kept verbatim as unregistered (DamageTypeRegistry.h).
            std::string canonical;
            out.typeSource = DamageTypeRegistry::instance().resolve(j["type"].get<std::string>(), canonical);
            out.knownType = out.typeSource == "builtin";
            out.type = out.typeSource == "builtin" ? j["type"].get<std::string>() : canonical;
        }
    }
    if (j.contains("when")) {
        out.when = j["when"];
        if (!checkWhen(c, path + ".when", out.when)) ok = false;
    }
    return ok;
}

int intIn(Ctx& c, const json& j, const char* key, const std::string& path, int lo, int hi, int fallback) {
    if (!j.contains(key)) return fallback;
    if (!j[key].is_number_integer() || j[key].get<int>() < lo || j[key].get<int>() > hi) {
        c.error(path, "must be an integer " + std::to_string(lo) + ".." + std::to_string(hi));
        return fallback;
    }
    return j[key].get<int>();
}

} // namespace

bool WeaponProfile::parseDice(const std::string& text, DiceExpression& out) {
    static const std::regex kDice(R"(^\s*(\d*)\s*[dD]\s*(\d+)\s*(?:([+-])\s*(\d+))?\s*$)");
    static const std::regex kConst(R"(^\s*([+-]?\d+)\s*$)");
    std::smatch m;
    if (std::regex_match(text, m, kConst)) {
        out = {0, DieType::D6, std::stoi(m[1].str())};
        return true;
    }
    if (!std::regex_match(text, m, kDice)) return false;
    const int count = m[1].str().empty() ? 1 : std::stoi(m[1].str());
    const int sides = std::stoi(m[2].str());
    // Any die from d1 to d1000: games are not all D&D (EndarSpire2 2026-12-27 authored a constant "1d1"; a d3 or d7
    // is as valid as a d20). A d0 or a d5000 is still refused.
    if (count < 1 || count > 100 || sides < 1 || sides > 1000) return false;
    int mod = m[4].matched ? std::stoi(m[4].str()) : 0;
    if (m[3].matched && m[3].str() == "-") mod = -mod;
    out = {count, static_cast<DieType>(sides), mod};
    return true;
}

json WeaponDamagePart::toJson() const {
    json j = {{"dice", dice}, {"type", type}, {"knownType", knownType}, {"typeSource", typeSource}};
    if (!when.is_null() && !when.empty()) j["when"] = when;
    return j;
}

json WeaponOnHit::toJson() const {
    json j = {{"chance", chance}};
    if (!condition.empty()) { j["condition"] = condition; j["seconds"] = seconds; }
    if (!save.is_null() && !save.empty()) j["save"] = save;
    if (hasDamage) j["damage"] = damage.toJson();
    return j;
}

WeaponProfile WeaponProfile::parse(const json& block) {
    WeaponProfile p;
    p.source = "items.json";
    Ctx c{p};
    if (!block.is_object()) { c.error("", "the weapon block must be an object"); return p; }

    for (auto it = block.begin(); it != block.end(); ++it)
        if (!kTopKeys.count(it.key())) c.unsupported(it.key(), it.value(), "unknown weapon key");

    // damage: one part object or an array of parts.
    if (block.contains("damage")) {
        const json& d = block["damage"];
        const json parts = d.is_array() ? d : json::array({d});
        for (std::size_t i = 0; i < parts.size(); ++i) {
            WeaponDamagePart part;
            const std::string path = "damage[" + std::to_string(i) + "]";
            if (parsePart(c, path, parts[i], part)) p.damage.push_back(std::move(part));
        }
    } else {
        c.error("damage", "required: [{\"dice\":\"1d8\",\"type\":\"Slashing\"}, ...]");
    }

    if (block.contains("versatile")) {
        DiceExpression e;
        if (!block["versatile"].is_string() || !parseDice(block["versatile"].get<std::string>(), e))
            c.error("versatile", "must be a dice string like \"1d10\"");
        else p.versatile = block["versatile"].get<std::string>();
    }

    if (block.contains("critical")) {
        const json& cr = block["critical"];
        if (!cr.is_object()) c.error("critical", "must be {\"threat\": 19, \"multiplier\": 2}");
        else {
            for (auto it = cr.begin(); it != cr.end(); ++it)
                if (it.key() != "threat" && it.key() != "multiplier")
                    c.unsupported("critical." + it.key(), it.value(), "unknown critical key");
            p.critical.threat = intIn(c, cr, "threat", "critical.threat", 2, 20, 20);
            p.critical.multiplier = intIn(c, cr, "multiplier", "critical.multiplier", 1, 10, 2);
        }
    }
    p.attackBonus = intIn(c, block, "attackBonus", "attackBonus", -50, 50, 0);
    p.damageBonus = intIn(c, block, "damageBonus", "damageBonus", -500, 500, 0);

    if (block.contains("bonuses")) {
        if (!block["bonuses"].is_array()) c.error("bonuses", "must be an array");
        else for (std::size_t i = 0; i < block["bonuses"].size(); ++i) {
            const json& b = block["bonuses"][i];
            const std::string path = "bonuses[" + std::to_string(i) + "]";
            if (!b.is_object()) { c.error(path, "must be an object"); continue; }
            for (auto it = b.begin(); it != b.end(); ++it)
                if (it.key() != "attack" && it.key() != "damage" && it.key() != "when")
                    c.unsupported(path + "." + it.key(), it.value(), "unknown bonus key");
            WeaponBonus wb;
            wb.attack = intIn(c, b, "attack", path + ".attack", -50, 50, 0);
            wb.damage = intIn(c, b, "damage", path + ".damage", -500, 500, 0);
            if (b.contains("when")) wb.when = b["when"];
            if (checkWhen(c, path + ".when", wb.when)) p.bonuses.push_back(std::move(wb));
        }
    }

    if (block.contains("properties")) {
        if (!block["properties"].is_array()) c.error("properties", "must be an array of names");
        else for (std::size_t i = 0; i < block["properties"].size(); ++i) {
            const json& v = block["properties"][i];
            if (!v.is_string()) { c.error("properties[" + std::to_string(i) + "]", "must be a string"); continue; }
            const std::string name = v.get<std::string>();
            bool known = true;
            try { (void)weaponPropertyFromString(name.c_str()); } catch (...) { known = false; }
            if (known) p.properties.push_back(name);
            else c.unsupported("properties[" + std::to_string(i) + "]", v,
                               "not a 5e weapon property (Ammunition, Finesse, Heavy, Light, Loading, Reach, Thrown, "
                               "TwoHanded, Versatile)");
        }
    }

    if (block.contains("requires")) {
        const json& r = block["requires"];
        if (!r.is_object()) c.error("requires", "must be an object");
        else {
            for (auto it = r.begin(); it != r.end(); ++it) {
                if (kRequireKeys.count(it.key())) p.requirements[it.key()] = it.value();
                else c.unsupported("requires." + it.key(), it.value(),
                                   "unknown requirement (known: feats, species, alignment, abilities, class); "
                                   "not enforced");
            }
        }
    }
    if (block.contains("requiresMode")) {
        const json& m = block["requiresMode"];
        if (!m.is_string() || (m.get<std::string>() != "refuse" && m.get<std::string>() != "penalty"))
            c.error("requiresMode", "must be \"refuse\" or \"penalty\"");
        else p.requiresMode = m.get<std::string>();
    }

    if (block.contains("onHit")) {
        if (!block["onHit"].is_array()) c.error("onHit", "must be an array");
        else for (std::size_t i = 0; i < block["onHit"].size(); ++i) {
            const json& o = block["onHit"][i];
            const std::string path = "onHit[" + std::to_string(i) + "]";
            if (!o.is_object()) { c.error(path, "must be an object"); continue; }
            WeaponOnHit h;
            bool keep = true;
            for (auto it = o.begin(); it != o.end(); ++it) {
                const std::string& k = it.key();
                if (k == "condition") {
                    if (!it->is_string() || !knownCondition(it->get<std::string>())) {
                        c.unsupported(path + ".condition", *it, "not a known condition; this effect is not applied");
                        keep = false;
                    } else h.condition = it->get<std::string>();
                } else if (k == "seconds") {
                    if (!it->is_number()) c.error(path + ".seconds", "must be a number");
                    else h.seconds = it->get<float>();
                } else if (k == "chance") {
                    if (!it->is_number() || it->get<float>() < 0.0f || it->get<float>() > 1.0f)
                        c.error(path + ".chance", "must be a number 0..1");
                    else h.chance = it->get<float>();
                } else if (k == "save") {
                    if (!it->is_object() || !it->contains("dc")) c.error(path + ".save", "must be {\"ability\":\"CON\",\"dc\":14}");
                    else h.save = *it;
                } else if (k == "damage") {
                    if (parsePart(c, path + ".damage", *it, h.damage)) h.hasDamage = true;
                } else {
                    c.unsupported(path + "." + k, *it, "unknown on-hit key");
                }
            }
            if (keep && (h.hasDamage || !h.condition.empty())) p.onHit.push_back(std::move(h));
            else if (keep) c.error(path, "needs a condition or a damage part");
        }
    }

    if (block.contains("regeneration")) {
        const json& r = block["regeneration"];
        if (!r.is_object()) c.error("regeneration", "must be an object");
        else for (auto it = r.begin(); it != r.end(); ++it) {
            if ((it.key() == "wielderHealthPerSecond" || it.key() == "chargesPerMinute") && !it->is_number())
                c.error("regeneration." + it.key(), "must be a number");
            else if (it.key() == "wielderHealthPerSecond") p.wielderHealthPerSecond = it->get<float>();
            else if (it.key() == "chargesPerMinute") p.chargesPerMinute = it->get<float>();
            else c.unsupported("regeneration." + it.key(), it.value(), "unknown regeneration key");
        }
    }

    if (block.contains("sockets")) {
        if (!block["sockets"].is_array()) c.error("sockets", "must be an array of {\"type\": ...}");
        else for (std::size_t i = 0; i < block["sockets"].size(); ++i) {
            const json& s = block["sockets"][i];
            const std::string path = "sockets[" + std::to_string(i) + "]";
            if (s.is_string()) p.sockets.push_back(s.get<std::string>());
            else if (s.is_object() && s.contains("type") && s["type"].is_string()) {
                p.sockets.push_back(s["type"].get<std::string>());
                for (auto it = s.begin(); it != s.end(); ++it)
                    if (it.key() != "type") c.unsupported(path + "." + it.key(), it.value(), "unknown socket key");
            } else c.error(path, "must be {\"type\": \"lens\"} or a type string");
        }
    }

    if (block.contains("realTimeToHit")) {
        const json& m = block["realTimeToHit"];
        if (!m.is_string() || (m.get<std::string>() != "always" && m.get<std::string>() != "roll"))
            c.error("realTimeToHit", "must be \"always\" or \"roll\"");
        else p.realTimeToHit = m.get<std::string>();
    }
    return p;
}

WeaponProfile WeaponProfile::fromRpg(const RpgItemDefinition& rpg) {
    WeaponProfile p;
    p.source = "rpg_items";
    if (!rpg.isWeapon || !rpg.hasWeaponDamage()) return p;
    WeaponDamagePart part;
    part.expr = rpg.damageDice;
    part.dice = rpg.damageDice.toString();
    part.type = damageTypeToString(rpg.weaponDamageType);
    p.damage.push_back(part);
    if (rpg.hasVersatile() && rpg.versatileDamage.count > 0) p.versatile = rpg.versatileDamage.toString();
    p.attackBonus = rpg.attackBonus;
    p.damageBonus = rpg.damageBonus;
    for (const auto& prop : rpg.weaponProperties) p.properties.push_back(weaponPropertyName(prop));
    p.realTimeToHit = "roll";
    return p;
}

WeaponProfile WeaponProfile::fromLegacyDamage(float damage) {
    WeaponProfile p;
    p.source = "legacy damage";
    if (damage <= 0.0f) return p;
    WeaponDamagePart part;
    const int amount = static_cast<int>(std::lround(damage));
    part.expr = {0, DieType::D6, amount};
    part.dice = std::to_string(amount);
    p.damage.push_back(part);
    if (std::fabs(damage - static_cast<float>(amount)) > 1e-3f)
        p.warnings.push_back("legacy damage " + std::to_string(damage) + " rounded to " + part.dice +
                             " (dice are whole numbers)");
    return p;
}

WeaponProfile WeaponProfile::forItem(const ItemDefinition& item) {
    if (item.weapon.is_object()) return parse(item.weapon);
    if (const auto* rpg = RpgItemRegistry::instance().getItem(item.id)) {
        WeaponProfile p = fromRpg(*rpg);
        if (p.isWeapon()) return p;
    }
    return fromLegacyDamage(item.damage);
}

std::string WeaponProfile::upgradeFits(const std::string& upgradeItemId, const std::string& socketType) {
    const ItemDefinition* def = ItemRegistry::instance().getItem(upgradeItemId);
    if (!def) return "no item '" + upgradeItemId + "'";
    if (!def->upgrade.is_object()) return "item '" + upgradeItemId + "' is not an upgrade (no \"upgrade\" block)";
    const std::string want = def->upgrade.value("socket", std::string());
    if (want.empty()) return "upgrade '" + upgradeItemId + "' names no socket type";
    if (want != socketType)
        return "upgrade '" + upgradeItemId + "' fits a '" + want + "' socket, not '" + socketType + "'";
    return {};
}

WeaponProfile WeaponProfile::withUpgrades(const std::vector<std::string>& upgrades) const {
    WeaponProfile out = *this;
    out.socketed = json::array();
    for (std::size_t i = 0; i < sockets.size(); ++i) {
        const std::string id = i < upgrades.size() ? upgrades[i] : std::string();
        json e = {{"socket", i}, {"type", sockets[i]}, {"upgrade", id}, {"applied", false}};
        if (id.empty()) { out.socketed.push_back(e); continue; }
        if (std::string why = upgradeFits(id, sockets[i]); !why.empty()) {
            e["problem"] = why;
            out.warnings.push_back("socket " + std::to_string(i) + ": " + why + " - not applied");
            out.socketed.push_back(e);
            continue;
        }
        json body = ItemRegistry::instance().getItem(id)->upgrade;
        body.erase("socket");
        const bool critAuthored = body.contains("critical");
        if (!body.contains("damage")) body["damage"] = json::array({json{{"dice", "0"}}});   // an upgrade needs no dice
        WeaponProfile up = parse(body);
        if (!ItemRegistry::instance().getItem(id)->upgrade.contains("damage")) up.damage.clear();
        for (const auto& err : up.errors) out.warnings.push_back("upgrade '" + id + "': " + err + " - not applied");
        if (!up.valid()) { e["problem"] = "invalid upgrade block"; out.socketed.push_back(e); continue; }
        for (const auto& d : up.damage) out.damage.push_back(d);
        out.attackBonus += up.attackBonus;
        out.damageBonus += up.damageBonus;
        for (const auto& b : up.bonuses) out.bonuses.push_back(b);
        for (const auto& h : up.onHit) out.onHit.push_back(h);
        out.wielderHealthPerSecond += up.wielderHealthPerSecond;
        out.chargesPerMinute += up.chargesPerMinute;
        if (critAuthored) {
            out.critical.threat = std::min(out.critical.threat, up.critical.threat);
            out.critical.multiplier = std::max(out.critical.multiplier, up.critical.multiplier);
        }
        for (const auto& pr : up.properties)
            if (std::find(out.properties.begin(), out.properties.end(), pr) == out.properties.end())
                out.properties.push_back(pr);
        for (const auto& u : up.unsupported) out.warnings.push_back("upgrade '" + id + "': " + u.value("path", std::string()) +
                                                                     " is not supported in an upgrade - not applied");
        e["applied"] = true;
        out.socketed.push_back(e);
    }
    for (std::size_t i = sockets.size(); i < upgrades.size(); ++i)
        if (!upgrades[i].empty())
            out.warnings.push_back("socket " + std::to_string(i) + ": the weapon has only " +
                                   std::to_string(sockets.size()) + " socket(s); '" + upgrades[i] + "' not applied");
    return out;
}

json WeaponProfile::socketReply(Inventory& inventory, const json& params) {
    const std::string up = params.contains("upgrade") && params["upgrade"].is_string() ? params["upgrade"].get<std::string>()
                         : params.value("upgradeItem", std::string());
    json r = inventory.setSocket(params.value("slot", -1), params.value("socket", 0), up);
    if (r.value("success", false))
        if (auto st = inventory.getSlot(r.value("slot", -1)))
            if (const auto* d = ItemRegistry::instance().getItem(st->itemId); d && d->weapon.is_object())
                r["weapon"] = parse(d->weapon).withUpgrades(st->sockets).toJson();
    return r;
}

json WeaponProfile::toJson() const {
    json parts = json::array();
    for (const auto& d : damage) parts.push_back(d.toJson());
    json bonusesJ = json::array();
    for (const auto& b : bonuses) {
        json bj = {{"attack", b.attack}, {"damage", b.damage}};
        if (!b.when.is_null()) bj["when"] = b.when;
        bonusesJ.push_back(bj);
    }
    json onHitJ = json::array();
    for (const auto& h : onHit) onHitJ.push_back(h.toJson());
    json j = {
        {"source", source},
        {"valid", valid()},
        {"damage", parts},
        {"critical", {{"threat", critical.threat}, {"multiplier", critical.multiplier}}},
        {"attackBonus", attackBonus},
        {"damageBonus", damageBonus},
        {"bonuses", bonusesJ},
        {"properties", properties},
        {"requires", requirements},
        {"requiresMode", requiresMode},
        {"onHit", onHitJ},
        {"regeneration", {{"wielderHealthPerSecond", wielderHealthPerSecond}, {"chargesPerMinute", chargesPerMinute}}},
        {"sockets", sockets},
        {"socketed", socketed},
        {"realTimeToHit", realTimeToHit},
        {"unsupported", unsupported},
        {"errors", errors},
        {"warnings", warnings},
    };
    if (!versatile.empty()) j["versatile"] = versatile;
    return j;
}

} // namespace Core
} // namespace Phyxel
