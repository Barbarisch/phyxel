#include "core/PlayerProgression.h"

#include "core/CharacterProgression.h"
#include "core/ClassDefinition.h"
#include "core/DiceSystem.h"
#include "core/ProgressionHud.h"
#include "ui/HudDataContext.h"
#include "utils/Logger.h"

#include <algorithm>
#include <filesystem>
#include <memory>

namespace Phyxel {
namespace Core {
namespace PlayerProgression {

namespace {
void push(Events* ev, const char* name, nlohmann::json data) {
    if (ev) ev->emplace_back(name, std::move(data));
}
void fail(std::string* error, const std::string& why) {
    if (error) *error = why;
}
/// After XP changed: take every earned level (auto) or report how many are waiting.
void settle(CharacterSheet& sheet, bool autoLevel, int levelBefore, Events* ev) {
    if (autoLevel) {
        std::string ignored;
        while (pendingLevels(sheet) > 0)
            if (!levelUp(sheet, std::string(), ev, &ignored)) break;
    } else if (const int pending = pendingLevels(sheet); pending > 0) {
        push(ev, "player_level_pending", {{"level", sheet.totalLevel()}, {"pending", pending}});
    }
    (void)levelBefore;
}
}  // namespace

bool configure(CharacterSheet& sheet, const nlohmann::json& prog) {
    // The project's XP table, or the PHB table when it authors none (a load always resets it).
    CharacterProgression::setXpThresholds({});
    if (prog.is_object() && prog.contains("xp_thresholds")) {
        const std::string why = CharacterProgression::thresholdsError(prog["xp_thresholds"]);
        if (why.empty()) CharacterProgression::setXpThresholds(prog["xp_thresholds"].get<std::vector<int>>());
        else LOG_ERROR("PlayerProgression", "progression.xp_thresholds {} - using the built-in table", why);
    }
    if (!prog.is_object()) return false;
    if (ClassRegistry::instance().count() == 0 && std::filesystem::exists("resources/classes"))
        ClassRegistry::instance().loadFromDirectory("resources/classes");
    sheet.name = "player";
    sheet.raceId = prog.value("race", std::string("human"));
    ClassLevel cl;
    cl.classId = prog.value("class", std::string("fighter"));
    cl.level = 1;
    sheet.classes.clear();
    sheet.classes.push_back(cl);
    sheet.experiencePoints = 0;
    if (prog.contains("abilities") && prog["abilities"].is_object()) {
        const auto& ab = prog["abilities"];
        sheet.attributes.setAll(ab.value("str", 10), ab.value("dex", 10), ab.value("con", 10),
                                ab.value("int", 10), ab.value("wis", 10), ab.value("cha", 10));
    }
    sheet.recalculate();
    if (prog.contains("armor_class") && prog["armor_class"].is_number_integer())
        sheet.armorClass = prog["armor_class"].get<int>();
    return true;
}

int pendingLevels(const CharacterSheet& sheet) {
    if (sheet.classes.empty()) return 0;
    const int earned = CharacterProgression::levelForXP(sheet.experiencePoints);
    return std::max(0, earned - sheet.totalLevel());
}

bool awardXp(CharacterSheet& sheet, int amount, bool autoLevel, Events* ev, std::string* error) {
    if (sheet.classes.empty()) { fail(error, "award_xp: this game authors no progression"); return false; }
    if (amount <= 0) { fail(error, "award_xp: amount must be a positive whole number"); return false; }
    const int before = sheet.totalLevel();
    sheet.experiencePoints += amount;
    push(ev, "player_xp_gained", {{"amount", amount}, {"xp", sheet.experiencePoints}});
    settle(sheet, autoLevel, before, ev);
    return true;
}

bool setXp(CharacterSheet& sheet, int total, bool autoLevel, Events* ev, std::string* error) {
    if (sheet.classes.empty()) { fail(error, "set_xp: this game authors no progression"); return false; }
    if (total < 0) { fail(error, "set_xp: amount must be zero or more"); return false; }
    const int before = sheet.totalLevel();
    const int delta = total - sheet.experiencePoints;
    sheet.experiencePoints = total;
    push(ev, "player_xp_gained", {{"amount", delta}, {"xp", sheet.experiencePoints}});
    settle(sheet, autoLevel, before, ev);
    return true;
}

bool levelUp(CharacterSheet& sheet, const std::string& classIdIn, Events* ev, std::string* error) {
    if (sheet.classes.empty()) { fail(error, "level_up_player: this game authors no progression"); return false; }
    if (pendingLevels(sheet) <= 0) {
        fail(error, "level_up_player: no level is pending (" + std::to_string(sheet.experiencePoints) + " XP, level " +
                        std::to_string(sheet.totalLevel()) + ")");
        return false;
    }
    const std::string classId = classIdIn.empty() ? sheet.classes.front().classId : classIdIn;
    const int before = sheet.totalLevel();
    DiceSystem dice;
    const auto r = CharacterProgression::levelUp(sheet, classId, dice, /*useAverageHP=*/true);
    if (!r.success) {
        fail(error, "level_up_player: class '" + classId + "' could not level (is it in resources/classes?)");
        return false;
    }
    push(ev, "player_level_up", {{"level", sheet.totalLevel()}, {"from", before}, {"class", classId},
                                 {"hp_gained", r.hpGained}, {"pending", pendingLevels(sheet)}});
    return true;
}

std::string actionShapeError(const nlohmann::json& a) {
    if (!a.is_object()) return {};
    const std::string type = a.value("type", std::string());
    if (type != "award_xp" && type != "set_xp") return {};
    if (a.contains("amount") && a["amount"].is_number_integer()) return {};
    std::string why = type + ": amount must be a whole number";
    if (a.contains("value") || a.contains("xp")) why += " (the field is \"amount\", e.g. {\"type\":\"" + type + "\",\"amount\":1000})";
    return why;
}

bool runAction(const nlohmann::json& a, CharacterSheet* sheet, bool autoLevel, Events* ev, std::string* error,
               bool* handled) {
    const std::string type = a.value("type", std::string());
    const bool mine = type == "award_xp" || type == "set_xp" || type == "level_up_player";
    if (handled) *handled = mine;
    if (!mine) return false;
    if (!sheet) { fail(error, type + ": no player sheet in this host"); return false; }
    if (type == "level_up_player") return levelUp(*sheet, a.value("class", std::string()), ev, error);
    if (std::string why = actionShapeError(a); !why.empty()) {
        fail(error, why);
        return false;
    }
    const int amount = a["amount"].get<int>();
    return type == "award_xp" ? awardXp(*sheet, amount, autoLevel, ev, error)
                              : setXp(*sheet, amount, autoLevel, ev, error);
}

void publishHud(UI::HudDataContext& hud, std::function<CharacterSheet*()> sheetFn,
                std::function<void(const Events&)> onEvents) {
    auto sheet = std::make_shared<std::function<CharacterSheet*()>>(std::move(sheetFn));
    hud.setFloat("player.xpPercent", [sheet]() -> float {
        auto* s = (*sheet)();
        return s ? progressionHud(*s).percent : 0.0f;
    });
    hud.setFloat("player.level", [sheet]() -> float {
        auto* s = (*sheet)();
        return s ? static_cast<float>(progressionHud(*s).level) : 1.0f;
    });
    hud.setFloat("player.xp", [sheet]() -> float {
        auto* s = (*sheet)();
        return s ? static_cast<float>(progressionHud(*s).xpTotal) : 0.0f;
    });
    hud.setText("player.xpText", [sheet]() -> std::string {
        auto* s = (*sheet)();
        return s ? progressionHud(*s).text : std::string("Lv 1  -  0 XP");
    });
    // "sheet.<key>": the player's character sheet for record / status screens (EndarSpire2 2027-01-02).
    //   numbers: ac (alias defense), level, xp, proficiency, initiative, speed, hp, maxhp, temphp,
    //            str dex con int wis cha (scores), <ability>_mod, save_<ability> (saving-throw bonus)
    //   text:    name, race, class ("soldier 3 / scout 1"), <ability>_mod_text and save_<ability>_text ("+2")
    static const std::pair<const char*, AbilityType> kAb[] = {
        {"str", AbilityType::Strength}, {"dex", AbilityType::Dexterity}, {"con", AbilityType::Constitution},
        {"int", AbilityType::Intelligence}, {"wis", AbilityType::Wisdom}, {"cha", AbilityType::Charisma}};
    auto sheetNumber = [](const CharacterSheet& s, const std::string& k) -> std::optional<float> {
        if (k == "ac" || k == "defense") return float(s.armorClass);
        if (k == "level") return float(s.totalLevel());
        if (k == "xp") return float(s.experiencePoints);
        if (k == "proficiency") return float(s.proficiencyBonus());
        if (k == "initiative") return float(s.initiative);
        if (k == "speed") return float(s.speed);
        if (k == "hp") return float(s.currentHP);
        if (k == "maxhp") return float(s.maxHP);
        if (k == "temphp") return float(s.temporaryHP);
        for (const auto& [n, a] : kAb) {
            if (k == n) return float(s.attributes.score(a));
            if (k == std::string(n) + "_mod") return float(s.attributes.modifier(a));
            if (k == std::string("save_") + n) return float(s.savingThrowBonus(a));
        }
        return std::nullopt;
    };
    hud.setPrefix("sheet.",
        [sheet, sheetNumber](const std::string& k) -> std::optional<float> {
            auto* s = (*sheet)();
            return s ? sheetNumber(*s, k) : std::nullopt;
        },
        [sheet, sheetNumber](const std::string& k) -> std::optional<std::string> {
            auto* s = (*sheet)();
            if (!s) return std::nullopt;
            if (k == "name") return s->name;
            if (k == "race") return s->raceId;
            if (k == "class") {
                std::string out;
                for (const auto& c : s->classes)
                    out += (out.empty() ? "" : " / ") + c.classId + " " + std::to_string(c.level);
                return out;
            }
            auto signedText = [](float v) { const int i = int(v); return (i >= 0 ? "+" : "") + std::to_string(i); };
            const std::string suffix = "_text";
            if (k.size() > suffix.size() && k.compare(k.size() - suffix.size(), suffix.size(), suffix) == 0)
                if (auto v = sheetNumber(*s, k.substr(0, k.size() - suffix.size()))) return signedText(*v);
            if (auto v = sheetNumber(*s, k)) return std::to_string(int(*v));
            return std::nullopt;
        });
    // Lets a HUD hide the bar for a game with no progression authored.
    hud.setFloat("player.hasProgression", [sheet]() -> float {
        auto* s = (*sheet)();
        return (s && !s->classes.empty()) ? 1.0f : 0.0f;
    });
    // Levels earned but not taken (auto_level false): a "Level up" button gates on it.
    hud.setFloat("player.levelPending", [sheet]() -> float {
        auto* s = (*sheet)();
        return s ? static_cast<float>(pendingLevels(*s)) : 0.0f;
    });
    hud.setAction("progression.level_up", [sheet, onEvents](const UI::HudRecord& r) {
        auto* s = (*sheet)();
        if (!s) return;
        Events ev;
        std::string err;
        auto it = r.texts.find("class");
        if (levelUp(*s, it == r.texts.end() ? std::string() : it->second, &ev, &err)) {
            if (onEvents) onEvents(ev);
        }
    });
}

}  // namespace PlayerProgression
}  // namespace Core
}  // namespace Phyxel
