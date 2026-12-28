#include "core/MeleeAnimMapper.h"
#include "core/HeldHands.h"

#include "core/RpgItem.h"
#include "utils/Logger.h"

#include <algorithm>
#include <cctype>
#include <fstream>

namespace Phyxel {
namespace Core {

MeleeAnimMapper& MeleeAnimMapper::instance() {
    static MeleeAnimMapper inst;
    return inst;
}

bool MeleeAnimMapper::loadConfig(const std::string& jsonPath) {
    std::ifstream file(jsonPath);
    if (!file.is_open()) {
        LOG_WARN("MeleeAnimMapper", "Could not open config: {}", jsonPath);
        m_loaded = false;
        return false;
    }
    try {
        m_cfg = nlohmann::json::parse(file);
        if (!m_cfg.contains("families")) {
            LOG_WARN("MeleeAnimMapper", "Config missing 'families': {}", jsonPath);
            m_loaded = false;
            return false;
        }
        m_loaded = true;
        LOG_INFO("MeleeAnimMapper", "Loaded {} families from {}",
                 m_cfg["families"].size(), jsonPath);
        return true;
    } catch (const std::exception& e) {
        LOG_WARN("MeleeAnimMapper", "JSON parse error in '{}': {}", jsonPath, e.what());
        m_loaded = false;
        return false;
    }
}

std::string MeleeAnimMapper::resolveFamily(const ItemDefinition* item) const {
    const std::string unarmed = m_loaded ? m_cfg.value("unarmedFamily", "unarmed") : "unarmed";
    if (!item) return unarmed;

    // 1. Explicit per-item override.
    if (!item->weaponFamily.empty()) return item->weaponFamily;

    if (m_loaded) {
        // 2. D&D weapon entry with the same id -> config overrides + rules.
        if (m_cfg.contains("weaponOverrides")) {
            auto it = m_cfg["weaponOverrides"].find(item->id);
            if (it != m_cfg["weaponOverrides"].end()) return it->get<std::string>();
        }
        if (const auto* rpg = RpgItemRegistry::instance().getItem(item->id)) {
            if (rpg->isWeapon && m_cfg.contains("rules")) {
                auto hasProp = [&](WeaponProperty p) {
                    return rpg->weaponProperties.count(p) > 0;
                };
                for (const auto& rule : m_cfg["rules"]) {
                    const auto& cond = rule.value("if", nlohmann::json::object());
                    if (cond.contains("hasProperty")) {
                        const std::string p = cond["hasProperty"].get<std::string>();
                        bool match =
                            (p == "Ammunition" && hasProp(WeaponProperty::Ammunition)) ||
                            (p == "Reach"      && hasProp(WeaponProperty::Reach)) ||
                            (p == "TwoHanded"  && hasProp(WeaponProperty::TwoHanded)) ||
                            (p == "Heavy"      && hasProp(WeaponProperty::Heavy));
                        if (!match) continue;
                    }
                    if (cond.contains("damageType") &&
                        cond["damageType"].get<std::string>() !=
                            damageTypeToString(rpg->weaponDamageType))
                        continue;
                    return rule.value("family", "slash_1h");
                }
            }
        }
    }

    // 3. ToolType heuristic for gameplay items without D&D data.
    switch (item->toolType) {
        case ToolType::Axe:
            // An axe swings with a weighty overhead chop (tree-felling +
            // hatchet combat), not the flat 1h sword slash.
            return "chop_axe";
        case ToolType::Sword:
        case ToolType::Pickaxe:
        case ToolType::Hoe:
        case ToolType::Shovel:
            return "slash_1h";
        default:
            break;
    }
    if (item->type == ItemType::Weapon) return "slash_1h";

    return unarmed;
}

MeleeAnimMapper::GripFactors MeleeAnimMapper::resolveGripFactors(const ItemDefinition* mainHand,
                                                                 const ItemDefinition* offHand) const {
    GripFactors out = resolveGripFactorsFromData(mainHand, offHand);
    // An item authored one-handed (held.hands 1) is carried one-handed whatever its data says.
    if (mainHand && mainHand->held.hands == 1 && HeldHands::isTwoHandedGrip(out.grip)) out.grip = "1h";
    return out;
}

MeleeAnimMapper::GripFactors MeleeAnimMapper::resolveGripFactorsFromData(const ItemDefinition* mainHand,
                                                                         const ItemDefinition* offHand) const {
    GripFactors out;
    if (!mainHand) return out;                                  // empty hand, no load
    auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return (char)std::tolower(c); });
        return s;
    };
    const std::string id = lower(mainHand->id);
    const auto* rpg = RpgItemRegistry::instance().getItem(mainHand->id);

    // load band from D&D weight (the only mass the data has; gameplay items carry none)
    if (rpg) {
        const float w = rpg->weightLbs;
        out.load = (w < 2.0f) ? "none" : (w < 6.0f) ? "light" : (w < 15.0f) ? "heavy" : "bulky";
    }

    // grip class, most specific first
    // torch: a held light, or the torch item itself (its light lives under "effects", not held.light)
    if (mainHand->held.hasLight() || id.find("torch") != std::string::npos) { out.grip = "torch"; return out; }
    if (id.find("staff") != std::string::npos) { out.grip = "staff"; return out; }
    if (rpg && rpg->isWeapon) {
        const bool twoHanded = rpg->weaponProperties.count(WeaponProperty::TwoHanded) > 0;
        const bool heavy     = rpg->weaponProperties.count(WeaponProperty::Heavy) > 0;
        if (rpg->weaponProperties.count(WeaponProperty::Ammunition)) { out.grip = "bow"; return out; }
        if (twoHanded && heavy) { out.grip = "2h_heavy"; return out; }
        if (twoHanded)          { out.grip = "2h_light"; return out; }
        if (heavy)              { out.grip = "2h_heavy"; return out; }
    } else if (mainHand->weapon.is_object() && mainHand->weapon.contains("properties")) {
        // A project weapon block (docs/HandAttachments.md H1): its own properties set the grip.
        const bool twoHanded = HeldHands::weaponBlockHas(*mainHand, "TwoHanded");
        const bool heavy     = HeldHands::weaponBlockHas(*mainHand, "Heavy");
        const bool ammo      = HeldHands::weaponBlockHas(*mainHand, "Ammunition");
        if (twoHanded && heavy) { out.grip = "2h_heavy"; return out; }
        if (twoHanded)          { out.grip = "2h_light"; return out; }   // a rifle too: no rifle carry pose yet
        if (ammo)               { out.grip = "bow"; return out; }
        if (heavy)              { out.grip = "2h_heavy"; return out; }
    } else if (id.find("bow") != std::string::npos && id.find("bowl") == std::string::npos) {
        out.grip = "bow"; return out;                              // gameplay bow/crossbow without RPG data
    }
    if (mainHand->held.hands == 2) { out.grip = "2h_light"; return out; }
    out.grip = "1h";
    if (offHand) {
        if (const auto* offRpg = RpgItemRegistry::instance().getItem(offHand->id))
            if (offRpg->isArmor && offRpg->armorType == RpgArmorType::Shield) out.grip = "1h_shield";
    }
    return out;
}

std::vector<std::string> MeleeAnimMapper::familyAttacks(const std::string& family) const {
    std::vector<std::string> out;
    if (!m_loaded) return out;
    auto it = m_cfg["families"].find(family);
    if (it == m_cfg["families"].end()) return out;
    for (const auto& clip : it->value("attacks", nlohmann::json::array()))
        out.push_back(clip.get<std::string>());
    return out;
}

std::string MeleeAnimMapper::familyBlock(const std::string& family) const {
    if (!m_loaded) return "";
    auto it = m_cfg["families"].find(family);
    if (it == m_cfg["families"].end()) return "";
    return it->value("block", "");
}

MeleeMovesetDef MeleeAnimMapper::resolveMovesetDef(const ItemDefinition* item) const {
    MeleeMovesetDef def = resolveFamilyMovesetDef(item);
    // An item that names its attack clip plays it, whatever its family's chain is (EndarSpire2 2026-12-22).
    if (item && !item->attackAnimation.empty()) {
        def.lightChain = {item->attackAnimation};
        def.heavy = item->attackAnimation;
        def.itemClip = true;
    }
    return def;
}

MeleeMovesetDef MeleeAnimMapper::resolveFamilyMovesetDef(const ItemDefinition* item) const {
    MeleeMovesetDef def;
    def.family = resolveFamily(item);
    if (!m_loaded) return def;

    auto famIt = m_cfg["families"].find(def.family);
    if (famIt == m_cfg["families"].end()) return def;
    const nlohmann::json& fam = *famIt;

    for (const auto& clip : fam.value("attacks", nlohmann::json::array()))
        def.lightChain.push_back(clip.get<std::string>());
    def.heavy = fam.value("heavy", "");
    def.block = fam.value("block", "");
    def.blockHoldFrac = fam.value("blockHold", 0.5f);

    const std::string speedClass = fam.value("speedClass", "standard");
    if (m_cfg.contains("speedClasses")) {
        auto scIt = m_cfg["speedClasses"].find(speedClass);
        if (scIt != m_cfg["speedClasses"].end()) {
            def.attackRate      = scIt->value("rate", 1.0f);
            def.chainWindowFrac = scIt->value("chainWindow", 0.35f);
        }
    }
    return def;
}

} // namespace Core
} // namespace Phyxel
