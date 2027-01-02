#pragma once

#include "core/CharacterSheet.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace Phyxel {
namespace UI { class HudDataContext; }
namespace Core {

/// The player's progression, shared by the editor and packaged games (EndarSpire2 2027-01-01: an authored story
/// gate needs an exact XP grant with auto-level off, a "level-up pending" readback and a player-facing level-up).
///
/// game.json "progression": {"class", "race", "abilities", "armor_class", "kill_xp", "objective_xp",
/// "auto_level" (default true)}. Trigger/dialogue actions: award_xp {amount}, set_xp {amount},
/// level_up_player {class?}. HUD: player.level / xp / xpPercent / xpText / hasProgression / levelPending and the
/// button action "progression.level_up".
namespace PlayerProgression {

/// Set the sheet up from a "progression" block (class at level 1, race, abilities, armor class). Returns false and
/// leaves the sheet untouched when the block is missing or not an object.
bool configure(CharacterSheet& sheet, const nlohmann::json& progression);

/// Levels the sheet's XP has earned but the sheet has not taken (auto-level off). 0 when nothing is authored.
int pendingLevels(const CharacterSheet& sheet);

/// What an action did, for the host's events: {name, data} pairs in order (player_xp_gained, player_level_up,
/// player_level_pending).
using Events = std::vector<std::pair<std::string, nlohmann::json>>;

/// award_xp {amount > 0} / set_xp {amount >= 0}: with autoLevel every earned level is taken at once.
bool awardXp(CharacterSheet& sheet, int amount, bool autoLevel, Events* events, std::string* error);
bool setXp(CharacterSheet& sheet, int total, bool autoLevel, Events* events, std::string* error);
/// Take ONE pending level (in `classId`, default the sheet's first class). Fails when none is pending.
bool levelUp(CharacterSheet& sheet, const std::string& classId, Events* events, std::string* error);

/// Dispatch a trigger action of type award_xp / set_xp / level_up_player. Returns false with `error` set on a bad
/// action or when no progression is authored. `handled` is false for any other action type.
/// The shape error of an XP action (award_xp / set_xp need a whole-number "amount"), empty when it is fine or
/// not an XP action. Shared by the live hosts and validate_game_definition, so the validator refuses what the
/// host would refuse (feedback 2027-01-01: `set_xp {"value":1000}` validated, then failed live).
std::string actionShapeError(const nlohmann::json& action);

bool runAction(const nlohmann::json& action, CharacterSheet* sheet, bool autoLevel, Events* events,
               std::string* error, bool* handled);

/// Publish the progression providers and the "progression.level_up" button action. `sheet` is called each read
/// (a host may swap sheets); `onEvents` receives what the button did.
void publishHud(UI::HudDataContext& hud, std::function<CharacterSheet*()> sheet,
                std::function<void(const Events&)> onEvents);

}  // namespace PlayerProgression
}  // namespace Core
}  // namespace Phyxel
