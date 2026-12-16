#pragma once

#include <nlohmann/json.hpp>
#include <string>

namespace Phyxel {
namespace UI { class DialogueSystem; }
namespace Core {

class NPCManager;
class DoorManager;
class AudioSystem;
class SoundRegistry;

// ============================================================================
// Shared host actions (trigger "then" / dialogue node "actions"), one implementation for the editor and the
// standalone game shell so the two never drift (feedback 2026-12-16: both actions were "Unknown trigger action type"
// in the editor). Each returns false and sets *error on failure; the host reports that (log + a
// "trigger_action_failed" event) so a failed action is observable, not a silent success.
// ============================================================================
namespace HostActions {

/// {"type":"start_dialogue","npc":"Guide"} -- start the named NPC's ALREADY-ATTACHED dialogue tree (the one its
/// definition or set_npc_dialogue gave it). "npc_" prefixes are accepted. Fails when there is no such NPC, it has no
/// tree, or a conversation is already running.
bool startNpcDialogue(const nlohmann::json& action, NPCManager* npcs, UI::DialogueSystem* dialogue,
                      std::string* error);

/// {"type":"play_sound", ...} -- either a catalog event {"event":"ui.click"} (SoundRegistry) or a file
/// {"file":"voices/line_001.wav","channel":"Voice"} (AssetManager::resolveSound: the open project's resources/sounds
/// first, then the engine's).
/// Optional "volume" (default 1) and "position" {x,y,z} (3D). Channel names: Master SFX Music Voice Ambience.
bool playSound(const nlohmann::json& action, AudioSystem* audio, SoundRegistry* registry, std::string* error);

/// {"type":"lock_door","door":"bay_door"} / {"type":"unlock_door","door":"bay_door"} -- the authored game.json door
/// id (or the runtime placed-object id). lock_door may set "key_item_id" (absent = keep the door's key). The state is
/// written to the door's record (saved with the world) and the DoorManager emits door_locked / door_unlocked. Fails
/// when there is no door manager or no such door.
bool setDoorLock(const nlohmann::json& action, DoorManager* doors, std::string* error);

/// Give the DialogueSystem its recorded-line player (DialogueNode::audio): the file resolves like play_sound, plays
/// once on the Voice channel (3D at the speaker when there is one) and is cut when the conversation moves on.
/// A null audio system leaves the dialogue with no player (lines report dialogue_audio_failed, then fall back to TTS).
void wireDialogueAudio(UI::DialogueSystem& dialogue, AudioSystem* audio);

}  // namespace HostActions
}  // namespace Core
}  // namespace Phyxel
