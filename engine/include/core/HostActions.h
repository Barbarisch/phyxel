#pragma once
#include <optional>
#include <functional>

#include "core/CinematicCameraSolver.h"
#include "core/CombatDirector.h"

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace Phyxel {
namespace UI { class DialogueSystem; class UISystem; }
namespace Scene { class AnimatedVoxelCharacter; }
namespace Story { struct WorldState; }
class VfxSystem;   // Phyxel::VfxSystem (not Core)
class VoxFoundWorld;
namespace Core {

class NPCManager;
class DoorManager;
class ItemPropManager;
class PlacedObjectManager;
class AudioSystem;
class SoundRegistry;
class EntityRegistry;
class ObjectiveTracker;
class Party;

// ============================================================================
// Shared host actions (trigger "then" / dialogue node "actions"), one implementation for the editor and the
// standalone game shell so the two never drift (feedback 2026-12-16: both actions were "Unknown trigger action type"
// in the editor). Each returns false and sets *error on failure; the host reports that (log + a
// "trigger_action_failed" event) so a failed action is observable, not a silent success.
// ============================================================================
namespace HostActions {

/// {"type":"adjust_story_variable","name":"str","delta":1,"min":8,"max":18,"pool":"points_left","poolMin":0,
///  "start":10} -- add `delta` to a numeric story variable (missing: `start`, default 0). Refused, changing nothing, when
/// the result would leave [min, max] or, with `pool`, when the pool variable would drop below `poolMin` (default 0);
/// the pool moves by -delta (spending points raises the stat). Integers stay integers. (EndarSpire2 2027-01-01:
/// character-creation +/- buttons with a point budget.)
bool adjustStoryVariable(const nlohmann::json& action, Story::WorldState* world, std::string* error);
/// set_story_variable_random_choice {name, choices: [strings], seed_variable?}: stores one of `choices` in the story
/// string variable `name` (EndarSpire2 2027-01-01, a Random Name button). With `seed_variable` the pick is
/// deterministic: that integer story variable seeds it and is advanced by one, so each click gives the next pick of a
/// repeatable sequence (tests set it). Without it the pick is random. `avoid_repeat` (default true) never picks the
/// value already stored when there is another choice.
bool randomChoiceStoryVariable(const nlohmann::json& action, Story::WorldState* world, std::string* error,
                               std::string* chosen = nullptr);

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

/// {"type":"spawn_effect","effect":"explosion","position":{x,y,z}} -- a one-shot voxel particle burst at a world
/// position (VfxSystem::burstPreset: explosion smoke flash spark(s) fireball magic_missile eldritch_blast shield heal).
/// Optional "scale" (default 1: speed, size, light radius, count by scale^2, capped) and "duration" (seconds: the
/// particles' lifetime; default = the preset's). Fails -- spawning nothing -- on an unknown effect, a bad position,
/// a non-positive scale/duration, or no VFX system.
bool spawnEffect(const nlohmann::json& action, Phyxel::VfxSystem* vfx, std::string* error);

/// {"type":"lock_door","door":"bay_door"} / {"type":"unlock_door","door":"bay_door"} -- the authored game.json door
/// id (or the runtime placed-object id). lock_door may set "key_item_id" (absent = keep the door's key). The state is
/// written to the door's record (saved with the world) and the DoorManager emits door_locked / door_unlocked. Fails
/// when there is no door manager or no such door.
bool setDoorLock(const nlohmann::json& action, DoorManager* doors, std::string* error);

/// {"type":"open_door"|"close_door"|"toggle_door","door":"bay_door"} -- the authored game.json door id (or
/// "id"/"door_id", or the runtime placed-object id). Fails when there is no door manager, no such door, or (open, or
/// a toggle that would open) the door is locked -- a locked door never "opens" silently. Delays are the TriggerSystem's.
bool moveDoor(const nlohmann::json& action, DoorManager* doors, std::string* error);

/// Give the DialogueSystem its recorded-line player (DialogueNode::audio): the file resolves like play_sound, plays
/// once on the Voice channel (3D at the speaker when there is one) and is cut when the conversation moves on.
/// A null audio system leaves the dialogue with no player (lines report dialogue_audio_failed, then fall back to TTS).
void wireDialogueAudio(UI::DialogueSystem& dialogue, AudioSystem* audio);

// ---- Actor staging (feedback 2026-12-16: these were standalone-only, so the editor could not playtest a scripted
// encounter). NPCs are named by "name" or "id"; an "npc_" prefix is accepted. The host clears its own click-to-move
// before the player actions run; everything else lives here. -------------------------------------------------------

/// {"type":"set_npc_position","name":"Guide","position":{x,y,z},"yaw":90,"suspend_behavior":true}
bool setNpcPosition(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// {"type":"equip_npc_item","name":"Guard","item":"sword"} -- a holdable main-hand registry item with a template.
bool equipNpcItem(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// {"type":"unequip_npc_item","name":"Guard"}
bool unequipNpcItem(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// {"type":"play_npc_animation","name":"Trask","clip":"point","suspend_behavior":true} -- clip names match without
/// case; the clip plays in Preview so locomotion does not replace it next frame.
bool playNpcAnimation(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// {"type":"look_npc","name":"Runner","direction":"left"|"right"|"up"|"down"|"forward"} or {"yaw":-50,"pitch":10}
/// (degrees, + = right / up) or {"target":{x,y,z}} or {"entity":"<other npc>"}; "duration" seconds (default: until
/// another look_npc or "direction":"forward"), "turn" = seconds per 90 degrees (default 0.35). Turns the HEAD and
/// neck only; the body keeps playing its clip. Aliases: look_npc_at, turn_npc_head.
bool lookNpc(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// {"type":"set_npc_dead","name":"Guard","backward":true} -- suspends the NPC and holds the final death pose.
bool setNpcDead(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// Physics ragdolls (feedback 2026-12-28), for an NPC ({"npc"|"name": ...}) or the player ({"npc":"player"}):
///   {"type":"ragdoll","npc":"Guard","impulse":{x,y,z},"point":{x,y,z}}   knock down now (impulse in N*s at point,
///                                                                         default the body's centre); a living NPC's
///                                                                         behaviour is suspended until recovered
///   {"type":"ragdoll_recover","npc":"Guard"}   stand a knocked-down living character back up where its body lies
///   {"type":"set_ragdoll","npc":"Guard","enabled":true, "jointLimitScale"?, "density"?, "linearDamping"?,
///    "angularDamping"?}   enabled = death goes to physics instead of the death clip
/// `eventData` receives {entity, ...} for the ragdolled / ragdoll_recovered events.
bool ragdollAction(const nlohmann::json& action, NPCManager* npcs, Scene::AnimatedVoxelCharacter* player,
                   nlohmann::json* eventData, std::string* error);
/// The ragdoll config fields of `j` ({"enabled", "density", "jointLimitScale", "linearDamping", "angularDamping"}),
/// or a bare boolean, applied over `ch`'s config; false + error on a wrong type. Used by game.json NPC / player
/// "ragdoll" and set_ragdoll.
bool applyRagdollConfig(const nlohmann::json& j, Scene::AnimatedVoxelCharacter& ch, std::string* error);
/// Party membership (EndarSpire2 2026-12-27), shared by triggers and dialogue actions in the editor and packaged games:
///   {"type":"add_party_member","entity_id":"npc_Trask","name":"Trask","level":1,"leader":false}   (alias join_party)
///   {"type":"remove_party_member","entity_id":"npc_Trask"}                                        (alias leave_party)
///   {"type":"set_party_leader","entity_id":"npc_Trask"}
/// entity_id may be a bare NPC name ("Trask Ulgo" -> "npc_Trask Ulgo") or "player". On success *event / *eventData name
/// the event to emit (party_joined / party_left / party_leader_changed). A remove of a non-member, a leader that is not a
/// member, or a missing id fails with the reason and changes nothing.
bool partyAction(const nlohmann::json& action, Party* party, int defaultLevel, std::string* event,
                 nlohmann::json* eventData, std::string* error);
bool isPartyAction(const std::string& type);
/// Project menus from a trigger / dialogue action (EndarSpire2 2026-12-27):
///   {"type":"show_menu","name":"tutorial_jump"}  /  {"type":"hide_menu","name":"tutorial_jump"}
/// The menu must already be registered on the UISystem (project menus, create_menu). On success *event / *eventData
/// name menu_shown / menu_hidden {name}. An unknown name fails with the reason and the registered names.
bool menuAction(const nlohmann::json& action, UI::UISystem* ui, std::string* event, nlohmann::json* eventData,
                std::string* error);
/// A blocking story / tutorial card, shared by both hosts:
///   {"type":"show_narrative","title":"...","text":["..."],"button":"Continue","after":"resume"}
///   {"type":"show_tutorial","id":"jump","title":"Jumping","text":"Press Space to jump.","button":"Got it"}
/// (show_tutorial = show_narrative with after "resume" and an id). Validates and fills *card with the normalized card
/// (text always an array of strings, button defaulted, "kind" narrative|tutorial, "id"). When the card is acknowledged
/// the host emits narrative_closed {id, title, kind}, plus tutorial_closed {id, title} for a tutorial.
bool narrativeCard(const nlohmann::json& action, nlohmann::json* card, std::string* error);
/// A blocking party-selection screen, shared by both hosts (EndarSpire2 2026-12-27):
///   {"type":"show_party_selection","id":"pick_scout","title":"Who scouts ahead?",
///    "members":["npc_Trask","npc_Ilsa"],"allowCancel":true,"cancel":"Not now","setLeader":false}
/// `id` is required (it is reported in the result events). `members` defaults to the whole party; every listed id must
/// be a member. At most kPartySelectionMax options. Fills *card with {kind:"party_selection", id, title, options:[{id,
/// name}], allowCancel, cancel, setLeader}. The host draws resources/ui/party_select_screen.json and emits
/// party_selection_shown {id, options}, then party_selection_confirmed {id, member, name, index} or
/// party_selection_cancelled {id}.
constexpr int kPartySelectionMax = 8;
bool partySelectionCard(const nlohmann::json& action, const Party* party, nlohmann::json* card, std::string* error);
/// The screen's {{party_select.*}} tokens for a card: title, option.<0..7> (a name, or "" for an unused slot - the
/// slot's button is then not built), cancel ("" when the card cannot be cancelled), count.
std::optional<std::string> partySelectionToken(const nlohmann::json& card, const std::string& token);
/// The confirmed choice's event data ({id, member, name, index}); index outside the options = false.
bool partySelectionResult(const nlohmann::json& card, int index, nlohmann::json* eventData);
/// {"type":"spawn_npc","name":"Guard","position":{x,y,z},"anim_file":"humanoid.anim","appearance":{...},"yaw":90}
bool spawnNpc(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// {"type":"remove_npc","name":"Guard"}
bool removeNpc(const nlohmann::json& action, NPCManager* npcs, std::string* error);
/// {"type":"set_npc_active","npc":"Guard","active":false} takes the NPC out of the world (body, collision, AI, prompt,
/// targeting) and keeps its authored definition + live state (health, position, facing); "active":true brings the
/// SAME identity back, at "position"/"yaw" when given, else where it left. `spawn` loads one game.json NPC definition
/// (the host's GameDefinitionLoader path). Idempotent; an unknown NPC fails. `event` = npc_activated /
/// npc_deactivated, `eventData` = {npc, active, position}.
/// {"type":"set_npc_pinned","npc":"<name>","pinned":true} holds an NPC at its current pose: no gravity, no ground snap
/// (a cinematic stunt actor whose clip animates child bones over empty space - EndarSpire2 2026-12-27). Its clip still
/// plays; set_npc_pinned false (or move it) gives gravity back. An NPC can also be authored with "pinned": true.
bool setNpcPinned(const nlohmann::json& action, NPCManager* npcs, nlohmann::json* eventData, std::string* error);
/// set_player_pinned {pinned, position?}: freeze the player where it stands (no gravity), optionally moving it first.
bool setPlayerPinned(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, nlohmann::json* eventData,
                     std::string* error);
bool setNpcActive(const nlohmann::json& action, NPCManager* npcs,
                  const std::function<bool(const nlohmann::json& npcDef, std::string* error)>& spawn,
                  std::string* event, nlohmann::json* eventData, std::string* error);
/// {"type":"clear_region" | "fill_region", "from":{x,y,z}, "to":{x,y,z}, "material"? (fill), "replace"? (fill: also
/// overwrite solid voxels), "units"? "cube" (1 m, default) | "voxel" (1/8 m)} - authored destruction / repair on the
/// world (the same world-core edit as the API's fill_region / clear_region: collision and NPC navigation follow; the
/// change is a world edit, kept by save_world like any other). `changed` = voxels changed.
bool regionEdit(const nlohmann::json& action, Phyxel::VoxFoundWorld* world, size_t* changed, std::string* error);
/// {"type":"spawn_item","item":"deed","position":{x,y,z} | [x,y,z] (or x, y, z), "yaw"?:0, "snap"?:true, "id"?:"deed_1"}
/// places a pickup item prop (feedback 2026-12-29 LOTR_FOFTR). "id" tags it (placed-object metadata pickup_id).
/// Event item_spawned {item, prop_id, id}. The prop is kept by save_world like any placed object.
bool spawnItem(const nlohmann::json& action, ItemPropManager* props, PlacedObjectManager* placed,
               std::string* propId, std::string* error);
/// {"type":"set_hud_visible","visible":false,"keep"?:["hud_subtitle"]} hides the whole gameplay HUD (every non-modal
/// HUD screen + world labels) until {"visible":true}; `keep` lists screens that stay (default: captions). Modal
/// windows still show. Restoring is exact (each panel's visibleWhen decides again). Event hud_visibility {visible}.
bool setHudVisible(const nlohmann::json& action, UI::UISystem* ui, std::string* error);
/// Every action type the hosts run (both hosts; host-only extras are listed by each host). Used to refuse an unknown
/// type at validation time instead of at the moment the trigger fires.
const std::vector<std::string>& knownActionTypes();
/// {"type":"set_player_position","position":{x,y,z},"yaw":90}
bool setPlayerPosition(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, std::string* error);
/// set_spawn_point / respawn_player: a position as {x,y,z} at the top level or under "position". False + error
/// when absent or not numbers (feedback 2026-12-18).
bool parseSpawnPoint(const nlohmann::json& action, glm::vec3& out, std::string* error);
/// Bring a dead (or living) player back: full health, out of the Death state, at `at`.
bool revivePlayerAt(Scene::AnimatedVoxelCharacter* player, const glm::vec3& at, std::string* error);
/// {"type":"seat_player","position":{x,y,z},"floor_y":1.25,"yaw":90} -- through the character's seat solver.
bool seatPlayer(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, std::string* error);
/// {"type":"play_player_animation","clip":"sitting_idle"}
bool playPlayerAnimation(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, std::string* error);

// ---- Authored camera ------------------------------------------------------------------------------------------------

/// The pose a set_camera_pose action resolves to. The host parks its camera there until release_camera.
struct CameraPose {
    glm::vec3 position{0.0f};
    float yaw = 0.0f;
    float pitch = 0.0f;
    bool perspective = true;
    float fov = -1.0f;              ///< <= 0: keep the camera's
    float orthoHalfHeight = -1.0f;  ///< <= 0: keep the camera's
};

/// What the camera solver needs from the host (all optional).
struct CameraContext {
    NPCManager* npcs = nullptr;
    Scene::AnimatedVoxelCharacter* player = nullptr;
    CinematicCameraSolver::OccupancyQuery occupied;  ///< world point -> solid
    float aspect = 16.0f / 9.0f;
};

/// A speaker frame (set_camera_pose "frame_actor"): the camera point distance in front of eye along fwd and side along
/// right; if that is blocked, the view is turned off the facing line (up to 60 degrees either way) and pulled in (down
/// to 0.6 m), keeping the longest view whose line from the eye and 0.15 m margin are clear. clear = false: nothing
/// clear within reach (the requested point is kept).
struct FrameSearch { glm::vec3 position; float distance; float side; bool clear; };
FrameSearch findClearFrame(const glm::vec3& eye, const glm::vec3& fwd, const glm::vec3& right, float distance,
                           float side, const CinematicCameraSolver::OccupancyQuery& occupied);

/// {"type":"set_camera_pose","position":{x,y,z},"yaw":-90,"pitch":-10,"projection":"perspective","fov":50,
///  "ortho_scale":10, "validation":{...}, "target":{x,y,z}, "actors":["player","Guard"]}
/// With a non-empty "validation" the pose goes through CinematicCameraSolver (solve by default); a rejected pose
/// fails unless validation.required is false. *report (optional) receives the solver's verdict.
bool resolveCameraPose(const nlohmann::json& action, const CameraContext& ctx, CameraPose* out,
                       nlohmann::json* report, std::string* error);

// ---- Combat -------------------------------------------------------------------------------------------------------

/// {"type":"start_combat","participants":[{"entity_id":"player","player_side":true},{"entity_id":"npc_Rat"}]}
/// Builds the encounter: listed participants plus `allies` (party members, player side) not already listed, minus the
/// dead and the missing. Fails when no living enemy remains. Starting it (and refusing while a fight runs) is the
/// host's, since each host records its encounter differently.
bool buildEncounter(const nlohmann::json& action, EntityRegistry* entities, const std::vector<std::string>& allies,
                    std::vector<CombatDirector::Combatant>* out, std::string* error);

/// Records each combatant's side on its entity ("player" / "enemy", Entity::setCombatSide) so same-side combatants
/// never target or hit one another, during the encounter and after it. When any combatant is player side, the
/// "player" entity joins that side even if unlisted. Every host calls it right after CombatDirector::beginEncounter.
/// Party members (and the player) are on the player's side whenever no encounter has said otherwise: a companion
/// with no faction is otherwise "hostile to everyone" and hunts the player after a fight (EndarSpire2 2027-01-02).
/// Cheap; hosts call it every frame.
void syncPartySides(const Party& party, EntityRegistry* entities, const std::string& playerId);
void assignCombatSides(const std::vector<CombatDirector::Combatant>& combatants, EntityRegistry* entities);

/// The objective actions, one implementation for both hosts (feedback 2026-12-19: add_objective was an unknown action in
/// the editor; the standalone only logged a failed one):
///   add_objective {id, title, description?, category? ("main"), priority? (0), hidden? (false)} - refused when the id
///     exists or is empty; complete_objective / fail_objective / remove_objective / reveal_objective / hide_objective {id}
///     - refused for an unknown id. True when `type` is one of these (handled), with *ok/*error set; false otherwise.
bool isObjectiveAction(const std::string& type);
bool objectiveAction(const nlohmann::json& action, ObjectiveTracker* objectives, std::string* error);

/// The error for an action type a host does not know: "unknown action type 'x'", plus "- did you mean 'y'?" naming the
/// closest of `known` when one is close (a shared prefix of a whole word, or a small edit distance). Feedback
/// 2026-12-19: "set_ambient_emitter_active" failed as just "unknown action type" while "set_ambient_emitter" existed.
std::string unknownActionError(const std::string& type, const std::vector<std::string>& known);

}  // namespace HostActions
}  // namespace Core
}  // namespace Phyxel
