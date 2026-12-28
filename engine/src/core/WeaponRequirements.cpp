#include "core/WeaponRequirements.h"
#include "core/WeaponProfile.h"
#include "core/CharacterSheet.h"
#include "core/ItemRegistry.h"
#include "scene/Entity.h"
#include "scene/NPCEntity.h"

#include <algorithm>
#include <cctype>

namespace Phyxel {
namespace Core {

namespace {

std::string lower(std::string s) {
    for (auto& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool has(const std::vector<std::string>& list, const std::string& v) {
    const std::string lv = lower(v);
    return std::any_of(list.begin(), list.end(), [&](const std::string& e) { return lower(e) == lv; });
}

std::vector<std::string> strings(const nlohmann::json& v) {
    std::vector<std::string> out;
    if (v.is_string()) out.push_back(v.get<std::string>());
    else if (v.is_array())
        for (const auto& e : v) if (e.is_string()) out.push_back(e.get<std::string>());
    return out;
}

std::string joined(const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) s += (i ? ", " : "") + v[i];
    return s;
}

} // namespace

nlohmann::json WeaponRequirementCheck::toJson() const {
    return {{"met", met}, {"refuse", refuse}, {"penalty", penalty}, {"unmet", unmet}};
}

const CharacterSheet* characterSheetOf(const Scene::Entity* entity) {
    if (const auto* npc = dynamic_cast<const Scene::NPCEntity*>(entity)) return npc->getCharacterSheet();
    return nullptr;
}

WeaponRequirementCheck checkWeaponRequirements(const WeaponProfile& weapon, const Scene::Entity* wielder,
                                               const CharacterSheet* sheet) {
    WeaponRequirementCheck r;
    const nlohmann::json& req = weapon.requirements;
    if (!req.is_object() || req.empty()) return r;
    static const Scene::Entity::CombatTraits kNone{};
    const auto& t = wielder ? wielder->combatTraits() : kNone;

    // What the wielder has: the sheet's facts, plus whatever its combat block authors.
    std::vector<std::string> feats = t.feats, classes = t.classes;
    std::string species = t.species;
    if (sheet) {
        feats.insert(feats.end(), sheet->featIds.begin(), sheet->featIds.end());
        for (const auto& cl : sheet->classes) classes.push_back(cl.classId);
        if (species.empty()) species = sheet->raceId;
    }

    if (req.contains("feats"))
        for (const auto& f : strings(req["feats"]))
            if (!has(feats, f)) r.unmet.push_back("needs the feat '" + f + "'");
    if (req.contains("species")) {
        const auto allowed = strings(req["species"]);
        if (!allowed.empty() && !has(allowed, species))
            r.unmet.push_back("species must be one of [" + joined(allowed) + "] (wielder: " +
                              (species.empty() ? std::string("none") : species) + ")");
    }
    if (req.contains("alignment")) {
        const auto allowed = strings(req["alignment"]);
        if (!allowed.empty() && !has(allowed, t.alignment))
            r.unmet.push_back("alignment must be one of [" + joined(allowed) + "] (wielder: " +
                              (t.alignment.empty() ? std::string("none") : t.alignment) + ")");
    }
    if (req.contains("class")) {
        const auto allowed = strings(req["class"]);
        bool ok = allowed.empty();
        for (const auto& c : allowed) ok = ok || has(classes, c);
        if (!ok) r.unmet.push_back("class must be one of [" + joined(allowed) + "] (wielder: " +
                                   (classes.empty() ? std::string("none") : joined(classes)) + ")");
    }
    if (req.contains("abilities") && req["abilities"].is_object()) {
        for (auto it = req["abilities"].begin(); it != req["abilities"].end(); ++it) {
            if (!it->is_number()) continue;
            const int need = it->get<int>();
            int score = -1;
            try {
                const AbilityType a = abilityFromString(it.key().c_str());
                if (sheet) score = sheet->attributes.score(a);
                for (const auto& [name, v] : t.abilities) {
                    try { if (abilityFromString(name.c_str()) == a) score = std::max(score, v); } catch (...) {}
                }
            } catch (...) {
                r.unmet.push_back("unknown ability '" + it.key() + "' (STR, DEX, CON, INT, WIS, CHA)");
                continue;
            }
            if (score < need)
                r.unmet.push_back(it.key() + " " + std::to_string(need) + "+ (wielder: " +
                                  (score < 0 ? std::string("no score") : std::to_string(score)) + ")");
        }
    }

    r.met = r.unmet.empty();
    if (!r.met) {
        if (weapon.requiresMode == "penalty") r.penalty = true;
        else r.refuse = true;
    }
    return r;
}

WeaponRequirementCheck checkItemRequirements(const std::string& itemId, const Scene::Entity* wielder,
                                             const CharacterSheet* sheet) {
    if (itemId.empty()) return {};
    const ItemDefinition* def = ItemRegistry::instance().getItem(itemId);
    if (!def || !def->weapon.is_object()) return {};
    return checkWeaponRequirements(WeaponProfile::parse(def->weapon), wielder, sheet);
}

} // namespace Core
} // namespace Phyxel
