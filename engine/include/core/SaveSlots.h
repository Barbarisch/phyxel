#pragma once

#include <optional>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

/// Named save slots (feedback 2026-12-30 EndarSpire2: a Load / Save screen needs a list of saves with name, scene,
/// playtime and time, and load / delete actions). One file per slot, <project>/saves/<slot>.json:
///   {"meta": {"slot", "name", "scene", "scene_name", "playtime_s", "saved_at", "screenshot"?},
///    "profile": <PlayerProfile::toJson()>}
/// A slot holds the player checkpoint (transform, camera, health, inventory, containers, fixtures, story,
/// objectives, scene) - the same data save_player writes. World voxel edits live in the scene databases and are
/// shared by all slots.
namespace SaveSlots {

/// 1-64 characters of [A-Za-z0-9_-] (the name is a file name).
bool validName(const std::string& slot);

std::string directory(const std::string& projectDir);

bool write(const std::string& projectDir, const std::string& slot, const nlohmann::json& meta,
           const nlohmann::json& profile, std::string* error = nullptr);

/// The whole file, or nullopt when the slot does not exist or does not parse.
std::optional<nlohmann::json> read(const std::string& projectDir, const std::string& slot);

/// Every slot's meta, newest first (by saved_at, then slot name).
std::vector<nlohmann::json> list(const std::string& projectDir);

bool remove(const std::string& projectDir, const std::string& slot);

/// Menu text tokens: "save.count", "save.<i>.<field>" (slot, name, scene, scene_name, playtime (m:ss),
/// playtime_s, saved_at, screenshot, exists, selected ("1"/"0")). An index past the end reads "" (exists "0").
/// "save.selected" is the selected row's index and "save.selected.<field>" reads that row (see select()).
std::optional<std::string> token(const std::string& projectDir, const std::string& token);

/// "<index>" -> that slot's name in list() order; "selected" -> the selected row's slot; any other string is
/// returned as is.
std::string resolve(const std::string& projectDir, const std::string& slotOrIndex);

/// The slot a save writes to: "new" -> the first unused "save_<n>"; "selected" -> the selected row's slot (a new one
/// when there are no saves yet); an index -> that row's slot; any other string as is. (EndarSpire2 2027-01-02: an
/// in-game Save button that overwrites the highlighted save or makes a new one.)
std::string resolveForWrite(const std::string& projectDir, const std::string& slot);
/// Highlight `slot`'s row (after a save, so the list shows what was just written).
void selectSlot(const std::string& projectDir, const std::string& slot);

/// The highlighted row of a save/load screen (EndarSpire2 2026-12-30: one list, one shared Load / Delete / preview).
/// Process-wide, list() order; clamped to the list when read. Starts at row 0.
void select(int index);
int selected(const std::string& projectDir);
/// The selected index as set by select(), not clamped to the slot count (the HUD clamps with a cached count).
int selectedRaw();

/// "m:ss" (or "h:mm:ss" from one hour).
std::string formatPlaytime(double seconds);

}  // namespace SaveSlots
}  // namespace Core
}  // namespace Phyxel
