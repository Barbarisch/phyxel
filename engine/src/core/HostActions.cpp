#include "core/DoorManager.h"
#include "core/HostActions.h"
#include "story/StoryTypes.h"
#include "core/ItemPropManager.h"
#include "core/PlacedObjectManager.h"
#include "core/Party.h"
#include "core/VfxSystem.h"
#include "core/voxfound/VoxFoundWorld.h"
#include "core/MaterialRegistry.h"

#include "core/AssetManager.h"
#include "core/AudioSystem.h"
#include "core/NPCManager.h"
#include "core/ObjectiveTracker.h"
#include "core/EntityRegistry.h"
#include "core/HealthComponent.h"
#include "core/ItemRegistry.h"
#include "core/SoundRegistry.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/CharacterAppearance.h"
#include "scene/NPCEntity.h"
#include "scene/behaviors/RangedWeaponBehavior.h"
#include "ui/DialogueSystem.h"
#include "ui/UISystem.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <glm/gtc/quaternion.hpp>
#include <optional>
#include <variant>
#include <random>

namespace Phyxel {
namespace Core {
namespace HostActions {

namespace {
bool fail(std::string* error, const std::string& why) {
    if (error) *error = why;
    return false;
}
}  // namespace

bool startNpcDialogue(const nlohmann::json& action, NPCManager* npcs, UI::DialogueSystem* dialogue,
                      std::string* error) {
    // A tree without a world NPC (feedback 2026-12-17: communicator / radio / narrator / off-screen): an inline
    // "tree" or a project resources/dialogues "file", shown under "speaker". Same nodes, audio, choices, events.
    if (action.contains("tree") || action.contains("file")) {
        if (!dialogue) return fail(error, "start_dialogue: no dialogue system");
        if (dialogue->isActive()) return fail(error, "start_dialogue: a conversation is already running");
        std::optional<UI::DialogueTree> tree;
        std::string what;
        if (action.contains("tree")) {
            if (!action["tree"].is_object()) return fail(error, "start_dialogue: 'tree' must be a dialogue tree object");
            tree = UI::DialogueTree::fromJson(action["tree"]);
            what = "the inline tree";
        } else {
            const std::string file = action.value("file", std::string());
            if (file.empty()) return fail(error, "start_dialogue: 'file' must name a resources/dialogues file");
            const std::string path = AssetManager::instance().resolveDialogue(file);
            std::error_code ec;
            if (path.empty() || !std::filesystem::is_regular_file(path, ec))
                return fail(error, "start_dialogue: no dialogue file '" + file + "'");
            tree = UI::loadDialogueFile(path);
            if (!tree) return fail(error, "start_dialogue: '" + file + "' is not a valid dialogue tree");
            what = "'" + file + "'";
        }
        if (tree->nodes.empty() || !tree->getNode(tree->startNodeId))
            return fail(error, "start_dialogue: " + what + " has no start node '" + tree->startNodeId + "'");
        std::string speaker = action.value("speaker", action.value("npc", std::string()));
        if (speaker.rfind("npc_", 0) == 0) speaker.erase(0, 4);
        if (!dialogue->startConversation(speaker, std::move(*tree)))
            return fail(error, "start_dialogue: the dialogue system refused to start " + what);
        return true;
    }
    std::string name = action.value("npc", action.value("name", action.value("id", std::string())));
    if (name.rfind("npc_", 0) == 0) name.erase(0, 4);
    if (name.empty()) return fail(error, "start_dialogue: missing 'npc'");
    if (!npcs || !dialogue) return fail(error, "start_dialogue: no NPC manager / dialogue system");
    Scene::NPCEntity* npc = npcs->getNPC(name);
    if (!npc) return fail(error, "start_dialogue: no NPC named '" + name + "'");
    const UI::DialogueProvider* provider = npc->getDialogueProvider();
    const UI::DialogueTree* tree = provider ? provider->getDialogueTree() : nullptr;
    if (!tree) return fail(error, "start_dialogue: NPC '" + name + "' has no dialogue attached");
    if (dialogue->isActive()) return fail(error, "start_dialogue: a conversation is already running");
    if (!dialogue->startConversation(npc, tree))
        return fail(error, "start_dialogue: the dialogue system refused to start '" + name + "'");
    return true;
}

bool playSound(const nlohmann::json& action, AudioSystem* audio, SoundRegistry* registry, std::string* error) {
    const float volume = action.value("volume", 1.0f);
    std::optional<glm::vec3> position;
    if (action.contains("position") && action["position"].is_object()) {
        const auto& p = action["position"];
        if (!p.contains("x") || !p.contains("y") || !p.contains("z"))
            return fail(error, "play_sound: 'position' needs x, y and z");
        position = glm::vec3(p["x"].get<float>(), p["y"].get<float>(), p["z"].get<float>());
    }

    const std::string file = action.value("file", std::string());
    if (!file.empty()) {
        if (!audio) return fail(error, "play_sound: no audio system");
        const std::string path = AssetManager::instance().resolveSound(file);
        std::error_code ec;
        if (path.empty() || !std::filesystem::is_regular_file(path, ec))
            return fail(error, "play_sound: sound file '" + file + "' not found");
        // Channel names are case-insensitive (skytest 2026-12-27: "voice" was refused); a bad one names the valid set.
        std::string ch = action.value("channel", std::string("sfx"));
        for (auto& c : ch) c = char(std::tolower(static_cast<unsigned char>(c)));
        AudioChannel channel = AudioChannel::SFX;
        if (ch == "master") channel = AudioChannel::Master;
        else if (ch == "music") channel = AudioChannel::Music;
        else if (ch == "voice") channel = AudioChannel::Voice;
        else if (ch == "ambience" || ch == "ambient") channel = AudioChannel::Ambience;
        else if (ch == "movie") channel = AudioChannel::Movie;
        else if (ch != "sfx")
            return fail(error, "play_sound: unknown channel '" + action.value("channel", std::string()) +
                               "' (valid: sfx, voice, music, ambience, movie, master)");
        if (position) audio->playSound3D(path, *position, channel, volume);
        else audio->playSound(path, channel, volume);
        return true;
    }

    const std::string event = action.value("event", action.value("id", std::string()));
    if (event.empty()) return fail(error, "play_sound: give 'file' or 'event'");
    if (!registry) return fail(error, "play_sound: no sound catalog");
    if (!registry->hasEvent(event)) return fail(error, "play_sound: unknown sound event '" + event + "'");
    registry->playEvent(event, position, volume);
    return true;
}

bool setDoorLock(const nlohmann::json& action, DoorManager* doors, std::string* error) {
    auto fail = [error](std::string m) { if (error) *error = std::move(m); return false; };
    const std::string type = action.value("type", std::string());
    const std::string door = action.value("door", action.value("id", action.value("placed_object_id", std::string())));
    if (door.empty()) return fail(type + ": needs \"door\" (the game.json door id)");
    if (!doors) return fail(type + " '" + door + "': this game has no doors");
    const bool lock = type != "unlock_door";
    bool ok = false;
    if (lock && action.contains("key_item_id") && action["key_item_id"].is_string()) {
        const std::string key = action["key_item_id"].get<std::string>();
        ok = doors->setLocked(door, true, &key);
    } else {
        ok = doors->setLocked(door, lock, nullptr);
    }
    if (!ok) return fail(type + ": no door '" + door + "'");
    return true;
}

bool moveDoor(const nlohmann::json& action, DoorManager* doors, std::string* error) {
    auto fail = [error](std::string m) { if (error) *error = std::move(m); return false; };
    const std::string type = action.value("type", std::string());
    const std::string door = action.value("door", action.value("id", action.value("door_id",
                                         action.value("placed_object_id", std::string()))));
    if (door.empty()) return fail(type + ": needs \"door\" (the game.json door id)");
    if (!doors) return fail(type + " '" + door + "': this game has no doors");
    const std::string id = doors->resolveDoorId(door);
    if (id.empty() || !doors->getDoors().count(id)) return fail(type + ": no door '" + door + "'");
    const bool opening = type == "open_door" || (type == "toggle_door" && !DoorManager::targetIsOpen(doors->getDoors().at(id)));
    if (opening && doors->isLocked(id))
        return fail(type + " '" + door + "': the door is locked (unlock_door first)");
    if (type == "open_door") doors->open(id);
    else if (type == "close_door") doors->close(id);
    else if (type == "toggle_door") doors->toggle(id);
    else return fail("moveDoor: unknown action '" + type + "'");
    return true;
}

void wireDialogueAudio(UI::DialogueSystem& dialogue, AudioSystem* audio) {
    if (!audio) return;
    dialogue.setLinePlayer(
        [audio](const std::string& file, const glm::vec3* position, std::string* error) -> int {
            const std::string path = AssetManager::instance().resolveSound(file);
            std::error_code ec;
            if (path.empty() || !std::filesystem::is_regular_file(path, ec)) {
                if (error) *error = "no sound file '" + file + "'";
                return -1;
            }
            const int handle = audio->playLoop(path, AudioChannel::Voice, 1.0f, 0, position, "dialogue_line",
                                               /*loop=*/false);
            if (handle < 0 && error) *error = "the audio system could not open '" + path + "'";
            return handle;
        },
        [audio](int handle) { audio->stopLoop(handle, 80); },
        [audio](int handle) { return audio->isLoopActive(handle); });
}

// ============================================================================
// Actor staging, authored camera, combat (moved from the standalone template so the editor runs the same actions).
// ============================================================================
namespace {

std::string npcNameOf(const nlohmann::json& action) {
    // "name" (game.json npc name), or "npc" / "id" / "entity_id" ("npc_<name>" works too) -- feedback 2026-12-17:
    // authors tried all of these; only "name" and "id" were read.
    std::string name = action.value("name", action.value("npc", action.value("id", action.value("entity_id", std::string()))));
    if (name.rfind("npc_", 0) == 0) name.erase(0, 4);
    return name;
}

bool readPosition(const nlohmann::json& action, const char* key, glm::vec3* out) {
    if (!action.contains(key) || !action[key].is_object()) return false;
    const auto& p = action[key];
    if (!p.contains("x") || !p.contains("y") || !p.contains("z") || !p["x"].is_number() || !p["y"].is_number() ||
        !p["z"].is_number())
        return false;
    *out = glm::vec3(p["x"].get<float>(), p["y"].get<float>(), p["z"].get<float>());
    return true;
}

// The clip as the character names it (case-insensitive match), or "" when it has no such clip.
std::string findClip(const Scene::AnimatedVoxelCharacter& ch, const std::string& clip) {
    const auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    const std::string want = lower(clip);
    for (const auto& name : ch.getAnimationNames())
        if (lower(name) == want) return name;
    // Feedback 2026-12-20: a state name ("attack", "Death") resolves through the actor's animationMapping, the
    // table the animation state machine uses, so a rig whose attack is "g1a1" answers a request for "attack".
    for (const auto& [state, mapped] : ch.getAnimationMappings()) {
        if (lower(state) != want) continue;
        const std::string target = lower(mapped);
        for (const auto& name : ch.getAnimationNames())
            if (lower(name) == target) return name;
    }
    return {};
}

// The clip an actor's animationMapping names for a state (case-insensitive key), or "" when it has none.
std::string mappedClipName(const Scene::AnimatedVoxelCharacter& ch, const std::string& state) {
    const auto lower = [](std::string s) {
        std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    };
    for (const auto& [key, mapped] : ch.getAnimationMappings())
        if (lower(key) == lower(state)) return mapped;
    return {};
}

void stopMoving(Scene::AnimatedVoxelCharacter& ch) {
    // A suspended behavior stops future writes, but the character can still hold last frame's velocity and control
    // input; clear both or the first update escapes back to Walk/Run.
    ch.setMoveVelocity(glm::vec3(0.0f));
    ch.setControlInput(0.0f, 0.0f, 0.0f);
}

struct NpcBody {
    Scene::NPCEntity* npc = nullptr;
    Scene::AnimatedVoxelCharacter* ch = nullptr;
};

bool findNpc(const char* verb, const nlohmann::json& action, NPCManager* npcs, NpcBody* out, std::string* error) {
    const std::string name = npcNameOf(action);
    if (name.empty()) return fail(error, std::string(verb) + ": missing 'name'");
    if (!npcs) return fail(error, std::string(verb) + ": no NPC manager");
    out->npc = npcs->getNPC(name);
    if (!out->npc) return fail(error, std::string(verb) + ": no NPC named '" + name + "'");
    out->ch = out->npc->getAnimatedCharacter();
    if (!out->ch) return fail(error, std::string(verb) + ": NPC '" + name + "' has no animated body");
    return true;
}

}  // namespace

bool setNpcPosition(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    glm::vec3 pos;
    // {"position":{x,y,z}} or top-level x, y, z.
    if (!readPosition(action, "position", &pos)) {
        if (action.contains("x") && action.contains("y") && action.contains("z") && action["x"].is_number() &&
            action["y"].is_number() && action["z"].is_number())
            pos = glm::vec3(action["x"].get<float>(), action["y"].get<float>(), action["z"].get<float>());
        else
            return fail(error, "set_npc_position: needs \"position\" with numeric x, y, z (or top-level x, y, z)");
    }
    NpcBody b;
    if (!findNpc("set_npc_position", action, npcs, &b, error)) return false;
    // A path / seat hold (path_hold) lets go of a body physics owns: a rider killed into a ragdoll used to be pinned
    // into its cart seat every tick, interpenetrating it (skytest 2026-12-30). The hold then reports seat_lost.
    if (action.value("path_hold", false) && b.ch->isRagdollActive())
        return fail(error, "'" + b.npc->getName() + "' is a ragdoll (physics owns its body)");
    if (action.contains("suspend_behavior")) b.npc->setBehaviorSuspended(action.value("suspend_behavior", false));
    stopMoving(*b.ch);
    b.npc->setPosition(pos);
    if (action.contains("yaw") && action["yaw"].is_number()) {
        const float yaw = glm::radians(action["yaw"].get<float>());
        b.npc->setRotation(glm::angleAxis(yaw, glm::vec3(0.0f, 1.0f, 0.0f)));
        b.ch->setFacingYaw(yaw);   // the body: NPCEntity::rotation alone never reached it (feedback 2026-12-17)
    }
    return true;
}

bool equipNpcItem(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    NpcBody b;
    if (!findNpc("equip_npc_item", action, npcs, &b, error)) return false;
    const std::string itemId = action.value("item", action.value("item_id", std::string()));
    if (itemId.empty()) return fail(error, "equip_npc_item: missing 'item'");
    const ItemDefinition* def = ItemRegistry::instance().getItem(itemId);
    if (!def) return fail(error, "equip_npc_item: no item '" + itemId + "' in the item registry");
    if (def->equipSlot != EquipSlot::MainHand || !def->holdable || def->templateFile.empty())
        return fail(error, "equip_npc_item: '" + itemId + "' is not a holdable main-hand item with a template");
    if (!b.npc->getEquipment().equip(*def, action.value("instance_uuid", std::string())))
        return fail(error, "equip_npc_item: NPC '" + b.npc->getName() + "' rejected '" + itemId + "'");
    return true;
}

bool unequipNpcItem(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    NpcBody b;
    if (!findNpc("unequip_npc_item", action, npcs, &b, error)) return false;
    if (!b.npc->getEquipment().unequip(EquipSlot::MainHand))
        return fail(error, "unequip_npc_item: NPC '" + b.npc->getName() + "' holds nothing in its main hand");
    return true;
}

bool playNpcAnimation(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    const std::string clip = action.value("clip", action.value("animation", std::string()));
    if (clip.empty()) return fail(error, "play_npc_animation: missing 'clip'");
    NpcBody b;
    if (!findNpc("play_npc_animation", action, npcs, &b, error)) return false;
    const std::string resolved = findClip(*b.ch, clip);
    if (resolved.empty()) {
        const std::string mapped = mappedClipName(*b.ch, clip);
        return fail(error, "play_npc_animation: NPC '" + b.npc->getName() + "' has no clip '" + clip + "'" +
                           (mapped.empty() ? std::string() : " (its animationMapping names '" + mapped + "', which the rig lacks)"));
    }
    if (action.contains("suspend_behavior")) b.npc->setBehaviorSuspended(action.value("suspend_behavior", false));
    stopMoving(*b.ch);
    b.ch->setAnimationState(Scene::AnimatedCharacterState::Preview);
    b.ch->playAnimation(resolved);
    return true;
}

bool lookNpc(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    const char* verb = "look_npc";
    NpcBody b;
    if (!findNpc(verb, action, npcs, &b, error)) return false;
    if (b.ch->headBoneId() < 0)
        return fail(error, std::string(verb) + ": NPC '" + b.npc->getName() + "' has no head bone in its rig");
    float hold = -1.0f, turn = 0.35f;
    if (action.contains("duration")) {
        if (!action["duration"].is_number() || action["duration"].get<float>() <= 0.0f)
            return fail(error, std::string(verb) + ": 'duration' must be a positive number of seconds");
        hold = action["duration"].get<float>();
    }
    if (action.contains("turn")) {
        if (!action["turn"].is_number() || action["turn"].get<float>() <= 0.0f)
            return fail(error, std::string(verb) + ": 'turn' must be a positive number of seconds");
        turn = action["turn"].get<float>();
    }
    glm::vec3 point;
    if (readPosition(action, "target", &point)) {
        b.ch->setHeadLookAt(point, hold, turn);
        return true;
    }
    if (action.contains("entity")) {
        std::string other = action.value("entity", std::string());
        if (other.rfind("npc_", 0) == 0) other.erase(0, 4);
        Scene::NPCEntity* o = npcs->getNPC(other);
        if (!o) return fail(error, std::string(verb) + ": no NPC named '" + other + "' to look at");
        if (o == b.npc) return fail(error, std::string(verb) + ": an NPC cannot look at itself");
        // a head's height above the other NPC's feet
        b.ch->setHeadLookAt(o->getPosition() + glm::vec3(0.0f, 1.5f, 0.0f), hold, turn);
        return true;
    }
    if (action.contains("direction")) {
        const std::string d = action.value("direction", std::string());
        float yaw = 0.0f, pitch = 0.0f;
        if (d == "left") yaw = -60.0f;
        else if (d == "right") yaw = 60.0f;
        else if (d == "up") pitch = 25.0f;
        else if (d == "down") pitch = -25.0f;
        else if (d == "forward") { b.ch->clearHeadLook(turn); return true; }
        else return fail(error, std::string(verb) + ": unknown direction '" + d +
                                    "' (left, right, up, down, forward)");
        b.ch->setHeadLook(yaw, pitch, hold, turn);
        return true;
    }
    if (action.contains("yaw") || action.contains("pitch")) {
        const nlohmann::json y = action.value("yaw", nlohmann::json(0.0)), p = action.value("pitch", nlohmann::json(0.0));
        if (!y.is_number() || !p.is_number())
            return fail(error, std::string(verb) + ": 'yaw' and 'pitch' must be numbers of degrees");
        b.ch->setHeadLook(y.get<float>(), p.get<float>(), hold, turn);
        return true;
    }
    return fail(error, std::string(verb) + ": needs one of 'direction', 'yaw'/'pitch', 'target' {x,y,z} or 'entity'");
}

bool spawnEffect(const nlohmann::json& action, VfxSystem* vfx, std::string* error) {
    const std::string effect = action.value("effect", std::string());
    if (effect.empty()) return fail(error, "spawn_effect: missing 'effect'");
    VfxBurstParams p;
    if (!VfxSystem::burstPreset(effect, &p))
        return fail(error, "spawn_effect: unknown effect '" + effect + "' (known: " + VfxSystem::burstPresetList() + ")");
    glm::vec3 pos;
    if (!readPosition(action, "position", &pos)) return fail(error, "spawn_effect: 'position' needs numeric x, y, z");
    const nlohmann::json sj = action.value("scale", nlohmann::json(1.0));
    const nlohmann::json dj = action.value("duration", nlohmann::json());
    if (!sj.is_number() || sj.get<float>() <= 0.0f) return fail(error, "spawn_effect: 'scale' must be a positive number");
    if (!dj.is_null() && (!dj.is_number() || dj.get<float>() <= 0.0f))
        return fail(error, "spawn_effect: 'duration' must be a positive number of seconds");
    if (!vfx) return fail(error, "spawn_effect: no VFX system");
    const float s = sj.get<float>();
    p.speed *= s; p.speedVar *= s; p.size *= s; p.sizeVar *= s; p.lightRadius *= s;
    p.count = std::clamp(int(float(p.count) * s * s), 1, 2000);
    // count_scale (0, 1]: attach_effect re-emits a preset many times a second, so each repeat carries only its share
    // of the preset's particles (core/PlayerFeedback.cpp) - a full burst every 0.12 s buried the actor in a cloud.
    if (action.contains("count_scale") && action["count_scale"].is_number())
        p.count = std::max(1, int(std::lround(float(p.count) * std::clamp(action["count_scale"].get<float>(), 0.0f, 1.0f))));
    if (!dj.is_null()) {
        const float k = dj.get<float>() / std::max(p.lifetime, 1e-3f);
        p.lifetime *= k; p.lifetimeVar *= k;
    }
    vfx->spawnBurst(pos, p);
    return true;
}

bool isPartyAction(const std::string& t) {
    return t == "add_party_member" || t == "join_party" || t == "remove_party_member" || t == "leave_party" ||
           t == "set_party_leader";
}

bool partyAction(const nlohmann::json& action, Party* party, int defaultLevel, std::string* event,
                 nlohmann::json* eventData, std::string* error) {
    const std::string type = action.value("type", std::string());
    if (!party) return fail(error, type + ": this host has no party");
    std::string id = action.value("entity_id", action.value("id", action.value("npc", std::string())));
    if (id.empty()) return fail(error, type + ": needs 'entity_id'");
    if (id != "player" && id.rfind("npc_", 0) != 0 && !party->hasMember(id)) id = "npc_" + id;
    if (type == "add_party_member" || type == "join_party") {
        if (action.contains("level") && !action["level"].is_number_integer())
            return fail(error, type + ": 'level' must be an integer");
        const int level = action.value("level", defaultLevel > 0 ? defaultLevel : 1);
        if (level < 1) return fail(error, type + ": 'level' must be >= 1");
        std::string name = action.value("name", std::string());
        if (name.empty()) name = id.rfind("npc_", 0) == 0 ? id.substr(4) : id;
        const bool already = party->hasMember(id);
        if (!already) party->addMember(id, name, level);
        if (action.value("leader", false) || party->getLeaderId().empty()) party->setLeader(id);
        *event = "party_joined";
        *eventData = {{"id", id}, {"name", name}, {"already_member", already}, {"leader", party->getLeaderId()}};
        return true;
    }
    if (!party->hasMember(id)) return fail(error, type + ": '" + id + "' is not in the party");
    if (type == "set_party_leader") {
        party->setLeader(id);
        *event = "party_leader_changed";
        *eventData = {{"id", id}};
        return true;
    }
    party->removeMember(id);   // a removed leader hands over to the first remaining member
    *event = "party_left";
    *eventData = {{"id", id}, {"leader", party->getLeaderId()}};
    return true;
}

bool applyRagdollConfig(const nlohmann::json& j, Scene::AnimatedVoxelCharacter& ch, std::string* error) {
    auto cfg = ch.ragdollConfig();
    if (j.is_boolean()) {
        cfg.enabled = j.get<bool>();
        ch.setRagdollConfig(cfg);
        return true;
    }
    if (!j.is_object()) return fail(error, "ragdoll: expected true/false or an object");
    if (j.contains("enabled")) {
        if (!j["enabled"].is_boolean()) return fail(error, "ragdoll: 'enabled' must be true or false");
        cfg.enabled = j["enabled"].get<bool>();
    }
    struct F { const char* key; float* dst; float lo, hi; };
    for (const F& f : {F{"density", &cfg.bodyDensity, 1.0f, 20000.0f}, F{"jointLimitScale", &cfg.jointLimitScale, 0.0f, 4.0f},
                       F{"linearDamping", &cfg.linearDamping, 0.0f, 10.0f}, F{"angularDamping", &cfg.angularDamping, 0.0f, 10.0f}}) {
        if (!j.contains(f.key)) continue;
        if (!j[f.key].is_number()) return fail(error, std::string("ragdoll: '") + f.key + "' must be a number");
        const float v = j[f.key].get<float>();
        if (v < f.lo || v > f.hi)
            return fail(error, std::string("ragdoll: '") + f.key + "' must be within " + std::to_string(f.lo) + ".." +
                               std::to_string(f.hi));
        *f.dst = v;
    }
    ch.setRagdollConfig(cfg);
    return true;
}

bool ragdollAction(const nlohmann::json& action, NPCManager* npcs, Scene::AnimatedVoxelCharacter* player,
                   nlohmann::json* eventData, std::string* error) {
    const std::string type = action.value("type", std::string());
    const std::string who = npcNameOf(action);
    Scene::NPCEntity* npc = nullptr;
    Scene::AnimatedVoxelCharacter* ch = nullptr;
    if (who == "player") {
        ch = player;
        if (!ch) return fail(error, type + ": no player character");
    } else {
        NpcBody b;
        if (!findNpc(type.c_str(), action, npcs, &b, error)) return false;
        npc = b.npc;
        ch = b.ch;
    }
    const std::string entity = npc ? npc->getName() : std::string("player");
    if (eventData) *eventData = {{"entity", entity}};

    if (type == "set_ragdoll") {
        nlohmann::json cfg = action;
        cfg.erase("type");
        return applyRagdollConfig(cfg, *ch, error);
    }
    if (type == "ragdoll_recover") {
        if (!ch->isRagdollActive()) return fail(error, "ragdoll_recover: '" + entity + "' is not ragdolled");
        if (ch->isDead()) return fail(error, "ragdoll_recover: '" + entity + "' is dead");
        if (!ch->recoverFromRagdoll()) return fail(error, "ragdoll_recover: '" + entity + "' could not stand up");
        if (npc) npc->setBehaviorSuspended(false);
        return true;
    }
    // "ragdoll": knock down now.
    glm::vec3 impulse(0.0f), point = ch->getPosition();
    if (action.contains("impulse") && !readPosition(action, "impulse", &impulse))
        return fail(error, "ragdoll: 'impulse' needs numeric x, y, z");
    if (action.contains("point") && !readPosition(action, "point", &point))
        return fail(error, "ragdoll: 'point' needs numeric x, y, z");
    if (npc) npc->setBehaviorSuspended(true);
    stopMoving(*ch);
    if (!ch->activateRagdoll(impulse, point)) {
        if (npc && !ch->isDead()) npc->setBehaviorSuspended(false);
        return fail(error, "ragdoll: could not build a ragdoll for '" + entity + "' (no physics world or no body parts)");
    }
    if (eventData) (*eventData)["impulse"] = {{"x", impulse.x}, {"y", impulse.y}, {"z", impulse.z}};
    return true;
}

bool adjustStoryVariable(const nlohmann::json& action, Story::WorldState* world, std::string* error) {
    const char* verb = "adjust_story_variable";
    if (!world) return fail(error, std::string(verb) + ": no story engine");
    const std::string name = action.value("name", std::string());
    if (name.empty()) return fail(error, std::string(verb) + ": missing 'name'");
    if (!action.contains("delta") || !action["delta"].is_number())
        return fail(error, std::string(verb) + ": 'delta' must be a number");
    // A numeric variable's value (missing -> fallback); nullopt when it holds a string.
    auto numberOf = [world](const std::string& key, double fallback, bool& isInt) -> std::optional<double> {
        const auto* v = world->getVariable(key);
        if (!v) return fallback;
        if (auto p = std::get_if<int>(&v->value)) { isInt = true; return *p; }
        if (auto p = std::get_if<float>(&v->value)) { isInt = false; return *p; }
        if (auto p = std::get_if<bool>(&v->value)) { isInt = true; return *p ? 1.0 : 0.0; }
        return std::nullopt;
    };
    const bool deltaInt = action["delta"].is_number_integer();
    const double delta = action["delta"].get<double>();
    bool valueInt = deltaInt && (!action.contains("start") || action["start"].is_number_integer());
    const auto cur = numberOf(name, action.value("start", 0.0), valueInt);
    if (!cur) return fail(error, std::string(verb) + ": '" + name + "' is not a number");
    const double next = *cur + delta;
    if (action.contains("min") && action["min"].is_number() && next < action["min"].get<double>() - 1e-9)
        return fail(error, std::string(verb) + ": '" + name + "' is at its minimum");
    if (action.contains("max") && action["max"].is_number() && next > action["max"].get<double>() + 1e-9)
        return fail(error, std::string(verb) + ": '" + name + "' is at its maximum");
    const std::string pool = action.value("pool", std::string());
    double poolNext = 0.0;
    bool poolInt = deltaInt;
    if (!pool.empty()) {
        const auto p = numberOf(pool, 0.0, poolInt);
        if (!p) return fail(error, std::string(verb) + ": pool '" + pool + "' is not a number");
        poolNext = *p - delta;
        if (poolNext < action.value("poolMin", 0.0) - 1e-9)
            return fail(error, std::string(verb) + ": not enough '" + pool + "'");
    }
    auto store = [world](const std::string& key, double v, bool asInt) {
        if (asInt) world->setVariable(key, static_cast<int>(std::lround(v)));
        else world->setVariable(key, static_cast<float>(v));
    };
    store(name, next, valueInt && deltaInt);
    if (!pool.empty()) store(pool, poolNext, poolInt && deltaInt);
    return true;
}

bool randomChoiceStoryVariable(const nlohmann::json& action, Story::WorldState* world, std::string* error,
                               std::string* chosen) {
    const char* verb = "set_story_variable_random_choice";
    if (!world) return fail(error, std::string(verb) + ": no story engine");
    const std::string name = action.value("name", std::string());
    if (name.empty()) return fail(error, std::string(verb) + ": missing 'name'");
    if (!action.contains("choices") || !action["choices"].is_array() || action["choices"].empty())
        return fail(error, std::string(verb) + ": 'choices' must be a non-empty list of strings");
    std::vector<std::string> choices;
    for (const auto& c : action["choices"]) {
        if (!c.is_string()) return fail(error, std::string(verb) + ": every choice must be a string");
        choices.push_back(c.get<std::string>());
    }
    std::string current;
    if (const auto* v = world->getVariable(name))
        if (auto p = std::get_if<std::string>(&v->value)) current = *p;
    std::vector<std::string> pool;
    if (action.value("avoid_repeat", true) && choices.size() > 1)
        for (const auto& c : choices) { if (c != current) pool.push_back(c); }
    if (pool.empty()) pool = choices;
    uint64_t seed;
    const std::string seedVar = action.value("seed_variable", std::string());
    if (!seedVar.empty()) {
        int s = 0;
        if (const auto* v = world->getVariable(seedVar)) {
            if (auto p = std::get_if<int>(&v->value)) s = *p;
            else if (auto f = std::get_if<float>(&v->value)) s = static_cast<int>(*f);
            else return fail(error, std::string(verb) + ": seed_variable '" + seedVar + "' is not a number");
        }
        seed = static_cast<uint64_t>(static_cast<uint32_t>(s)) * 0x9E3779B97F4A7C15ull + 0x632BE59BD9B4E019ull;
        world->setVariable(seedVar, s + 1);
    } else {
        seed = std::random_device{}();
        seed = (seed << 32) ^ std::random_device{}();
    }
    seed ^= seed >> 31; seed *= 0xBF58476D1CE4E5B9ull; seed ^= seed >> 27;   // splitmix-style finish
    const std::string pick = pool[static_cast<size_t>(seed % pool.size())];
    world->setVariable(name, pick);
    if (chosen) *chosen = pick;
    return true;
}

bool setNpcDead(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    NpcBody b;
    if (!findNpc("set_npc_dead", action, npcs, &b, error)) return false;
    // Feedback EndarSpire2 2026-12-31: an animationMapping "Death" entry decides the clip (clipForState layer 1), so a
    // mapped rig ignored `backward` and a cinematic could not choose its death clip. "clip" names the clip for this
    // death; `backward` uses the mapping's "DeathBack" entry when it has one. Both become the NPC's Death mapping.
    if (action.contains("clip")) {
        if (!action["clip"].is_string() || action["clip"].get<std::string>().empty())
            return fail(error, "set_npc_dead: 'clip' must be a clip name");
        const std::string wanted = action["clip"].get<std::string>();
        const std::string resolved = findClip(*b.ch, wanted);
        if (resolved.empty()) {
            std::string have;
            for (const auto& n : b.ch->getAnimationNames()) have += (have.empty() ? "" : ", ") + n;
            return fail(error, "set_npc_dead: NPC '" + b.npc->getName() + "' has no clip '" + wanted +
                               "' (its clips: " + (have.empty() ? std::string("none") : have) + ")");
        }
        b.ch->setAnimationMapping("Death", resolved);
    } else if (action.value("backward", false)) {
        const std::string back = mappedClipName(*b.ch, "DeathBack");
        const std::string resolved = back.empty() ? std::string() : findClip(*b.ch, back);
        if (!resolved.empty()) b.ch->setAnimationMapping("Death", resolved);
    }
    if (b.ch->ragdollConfig().enabled) {   // death goes to physics: no death clip needed
        b.npc->setBehaviorSuspended(true);
        stopMoving(*b.ch);
        b.ch->die(action.value("backward", false));
        if (auto* hc = b.npc->getHealthComponent(); hc && hc->isAlive()) hc->kill();
        return true;
    }
    // Feedback 2026-12-17: die() with no death clip enters Death but holds the idle pose, so a scripted casualty
    // reported success and stayed standing. Refuse first, change nothing, and name the clips the rig does have.
    // An animationMapping "Death" entry is what the state machine plays (clipForState layer 1), so it decides.
    const std::string mappedDeath = mappedClipName(*b.ch, "Death");
    if (!mappedDeath.empty()) {
        if (findClip(*b.ch, mappedDeath).empty()) {
            std::string have;
            for (const auto& n : b.ch->getAnimationNames()) have += (have.empty() ? "" : ", ") + n;
            return fail(error, "set_npc_dead: NPC '" + b.npc->getName() + "' maps Death to '" + mappedDeath +
                               "', which the rig lacks (its clips: " + (have.empty() ? std::string("none") : have) + ")");
        }
    } else if (findClip(*b.ch, "death_front").empty() && findClip(*b.ch, "death_back").empty() &&
        findClip(*b.ch, "death").empty()) {
        std::string have;
        for (const auto& n : b.ch->getAnimationNames()) have += (have.empty() ? "" : ", ") + n;
        return fail(error, "set_npc_dead: NPC '" + b.npc->getName() + "' has no death_front / death_back / death clip"
                           " (its clips: " + (have.empty() ? std::string("none") : have) + ")");
    }
    b.npc->setBehaviorSuspended(true);
    stopMoving(*b.ch);
    b.ch->die(action.value("backward", false));
    // Feedback 2026-12-27 (EndarSpire2): the casualty must be dead LOGICALLY too -- health 0, alive false, the death
    // callback fired once -- so combat, targeting, saves and triggers agree with the clip.
    if (auto* hc = b.npc->getHealthComponent(); hc && hc->isAlive()) hc->kill();
    return true;
}

bool spawnNpc(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    const std::string name = action.value("name", action.value("id", std::string()));
    if (name.empty()) return fail(error, "spawn_npc: missing 'name'");
    glm::vec3 pos;
    if (!readPosition(action, "position", &pos)) return fail(error, "spawn_npc: 'position' needs numeric x, y, z");
    if (!npcs) return fail(error, "spawn_npc: no NPC manager");
    if (npcs->getNPC(name)) return fail(error, "spawn_npc: NPC '" + name + "' already exists");
    // The game.json NPC fields a scripted actor needs (feedback 2026-12-17: maxHealth / interactable were ignored
    // while the action reported success). Types are checked BEFORE anything is created.
    for (const char* k : {"maxHealth", "health", "yaw"})
        if (action.contains(k) && !action[k].is_number()) return fail(error, std::string("spawn_npc: '") + k + "' must be a number");
    for (const char* k : {"interactable", "invulnerable"})
        if (action.contains(k) && !action[k].is_boolean()) return fail(error, std::string("spawn_npc: '") + k + "' must be true or false");
    if (action.contains("faction") && !action["faction"].is_string()) return fail(error, "spawn_npc: 'faction' must be a string");
    if (action.contains("maxHealth") && action["maxHealth"].get<float>() <= 0.0f) return fail(error, "spawn_npc: 'maxHealth' must be > 0");
    const auto appearance = Scene::CharacterAppearance::fromJson(action.value("appearance", nlohmann::json::object()));
    Scene::NPCEntity* npc = npcs->spawnNPC(name, action.value("anim_file", std::string("humanoid.anim")), pos,
                                           NPCBehaviorType::Idle, {}, 2.0f, 2.0f, appearance);
    if (!npc) return fail(error, "spawn_npc: could not create '" + name + "'");
    npc->setRotation(glm::angleAxis(glm::radians(action.value("yaw", 0.0f)), glm::vec3(0.0f, 1.0f, 0.0f)));
    if (action.contains("interactable")) npc->setInteractable(action["interactable"].get<bool>());
    if (action.contains("faction")) npc->setFaction(action["faction"].get<std::string>());
    if (auto* health = npc->getHealthComponent()) {
        if (action.contains("maxHealth")) {
            health->setMaxHealth(action["maxHealth"].get<float>());
            health->setHealth(action["maxHealth"].get<float>());
        }
        if (action.contains("health")) health->setHealth(action["health"].get<float>());
        if (action.contains("invulnerable")) health->setInvulnerable(action["invulnerable"].get<bool>());
    }
    return true;
}

bool removeNpc(const nlohmann::json& action, NPCManager* npcs, std::string* error) {
    const std::string name = npcNameOf(action);
    if (name.empty()) return fail(error, "remove_npc: missing 'name'");
    if (!npcs) return fail(error, "remove_npc: no NPC manager");
    if (!npcs->removeNPC(name)) return fail(error, "remove_npc: no NPC named '" + name + "'");
    return true;
}

bool setNpcActive(const nlohmann::json& action, NPCManager* npcs,
                  const std::function<bool(const nlohmann::json& npcDef, std::string* error)>& spawn,
                  std::string* event, nlohmann::json* eventData, std::string* error) {
    const std::string name = npcNameOf(action);
    if (name.empty()) return fail(error, "set_npc_active: missing 'npc'");
    if (!action.contains("active") || !action["active"].is_boolean())
        return fail(error, "set_npc_active: 'active' must be true or false");
    if (!npcs) return fail(error, "set_npc_active: no NPC manager");
    const bool active = action["active"].get<bool>();
    glm::vec3 pos(0.0f);
    const bool hasPos = action.contains("position");
    if (hasPos && !readPosition(action, "position", &pos))
        return fail(error, "set_npc_active: 'position' needs numeric x, y, z");
    if (action.contains("yaw") && !action["yaw"].is_number()) return fail(error, "set_npc_active: 'yaw' must be a number");
    auto report = [&](const glm::vec3& at) {
        if (event) *event = active ? "npc_activated" : "npc_deactivated";
        if (eventData) *eventData = {{"npc", name}, {"active", active}, {"position", {{"x", at.x}, {"y", at.y}, {"z", at.z}}}};
    };

    Scene::NPCEntity* npc = npcs->getNPC(name);
    if (!active) {
        if (!npc) {
            if (npcs->isInactive(name)) { report(glm::vec3(0.0f)); return true; }   // already out
            return fail(error, "set_npc_active: no NPC named '" + name + "'");
        }
        nlohmann::json def = nlohmann::json::object();
        if (!npc->authoredDefinition().empty()) {
            try { def = nlohmann::json::parse(npc->authoredDefinition()); } catch (...) { def = nlohmann::json::object(); }
        }
        def["name"] = name;
        const glm::vec3 at = npc->getPosition();
        const glm::quat q = npc->getRotation();   // setRotation's yaw (getFacing is the motion heading)
        nlohmann::json state = {{"def", def},
                                {"position", {{"x", at.x}, {"y", at.y}, {"z", at.z}}},
                                {"yaw", glm::degrees(2.0f * std::atan2(q.y, q.w))}};
        if (auto* hc = npc->getHealthComponent()) state["health"] = hc->getHealth();
        npcs->stashInactive(name, state);
        npcs->removeNPC(name);
        report(at);
        return true;
    }

    // Activate.
    if (npc) {   // already in the world: optionally move it
        if (hasPos) npc->setPosition(pos);
        if (action.contains("yaw"))
            npc->setRotation(glm::angleAxis(glm::radians(action["yaw"].get<float>()), glm::vec3(0.0f, 1.0f, 0.0f)));
        report(npc->getPosition());
        return true;
    }
    const nlohmann::json* st = npcs->inactiveState(name);
    if (!st) return fail(error, "set_npc_active: no NPC named '" + name + "' (active or deactivated)");
    if (!spawn) return fail(error, "set_npc_active: this host cannot spawn NPCs");
    nlohmann::json def = st->value("def", nlohmann::json::object());
    def["name"] = name;
    def.erase("active");
    if (hasPos) def["position"] = {{"x", pos.x}, {"y", pos.y}, {"z", pos.z}};
    else if (st->contains("position")) def["position"] = (*st)["position"];
    if (action.contains("yaw")) def["yaw"] = action["yaw"];
    else if (st->contains("yaw")) def["yaw"] = (*st)["yaw"];
    const nlohmann::json health = st->value("health", nlohmann::json());
    std::string why;
    if (!spawn(def, &why) || !npcs->getNPC(name))
        return fail(error, "set_npc_active: could not bring '" + name + "' back" + (why.empty() ? "" : ": " + why));
    npcs->dropInactive(name);
    Scene::NPCEntity* back = npcs->getNPC(name);
    if (health.is_number())
        if (auto* hc = back->getHealthComponent()) hc->setHealth(health.get<float>());
    report(back->getPosition());
    return true;
}

bool spawnItem(const nlohmann::json& a, ItemPropManager* props, PlacedObjectManager* placed, std::string* propId,
               std::string* error) {
    auto fail = [&](const std::string& m) { if (error) *error = m; return false; };
    const std::string item = a.value("item", std::string());
    if (item.empty()) return fail("spawn_item needs \"item\" (an item id)");
    auto num3 = [](const nlohmann::json& j, glm::vec3& out) {
        if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
            out = {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
            return true;
        }
        if (j.is_object() && j.value("x", nlohmann::json()).is_number() && j.value("y", nlohmann::json()).is_number() &&
            j.value("z", nlohmann::json()).is_number()) {
            out = {j["x"].get<float>(), j["y"].get<float>(), j["z"].get<float>()};
            return true;
        }
        return false;
    };
    glm::vec3 p(0.0f);
    if (!num3(a.value("position", nlohmann::json()), p) && !num3(a, p))
        return fail("spawn_item needs \"position\" {x,y,z} / [x,y,z] (or x, y, z)");
    if (!props) return fail("this host has no item props");
    const std::string id = props->spawnProp(item, p, a.value("yaw", 0.0f), a.value("snap", true));
    if (id.empty()) return fail("spawn_item: unknown or not holdable item '" + item + "', or its template is missing");
    const std::string tag = a.value("id", std::string());
    if (!tag.empty() && placed) placed->setMetadata(id, "pickup_id", tag);
    if (propId) *propId = id;
    return true;
}

bool regionEdit(const nlohmann::json& action, VoxFoundWorld* world, size_t* changed, std::string* error) {
    const std::string type = action.value("type", std::string());
    glm::vec3 a(0.0f), b(0.0f);
    if (!readPosition(action, "from", &a) || !readPosition(action, "to", &b))
        return fail(error, type + ": needs 'from' and 'to' {x, y, z}");
    const std::string units = action.value("units", std::string("cube"));
    if (units != "cube" && units != "voxel") return fail(error, type + ": 'units' must be \"cube\" or \"voxel\"");
    const glm::ivec3 lo = glm::ivec3(glm::floor(glm::min(a, b))), hi = glm::ivec3(glm::floor(glm::max(a, b)));
    const glm::ivec3 ext = hi - lo + 1;
    const double cells = double(ext.x) * ext.y * ext.z * (units == "cube" ? 512.0 : 1.0);
    if (cells > 64.0 * 1024 * 1024)
        return fail(error, type + ": region is " + std::to_string(int64_t(cells)) + " voxels; the limit is 67,108,864");
    if (type == "fill_region") {
        const std::string m = action.value("material", std::string());
        if (m.empty()) return fail(error, "fill_region: missing 'material'");
        if (!MaterialRegistry::instance().hasMaterial(m) && !MaterialRegistry::instance().getMaterial(m))
            return fail(error, "fill_region: unknown material '" + m + "'");
    }
    if (!world) return fail(error, type + ": no voxel world is loaded");
    nlohmann::json p = {{"x1", lo.x}, {"y1", lo.y}, {"z1", lo.z}, {"x2", hi.x}, {"y2", hi.y}, {"z2", hi.z}, {"units", units}};
    if (type == "fill_region") {
        p["material"] = action["material"];
        p["replace"] = action.value("replace", false);
    }
    nlohmann::json r;
    if (!world->voxFoundApiEdit(type, p, r)) return fail(error, type + ": the voxel world is not up");
    if (!r.value("success", false)) return fail(error, type + ": " + r.value("error", std::string("failed")));
    if (changed) *changed = r.value("voxels_changed", size_t(0));
    return true;
}

bool setHudVisible(const nlohmann::json& action, UI::UISystem* ui, std::string* error) {
    if (!action.contains("visible") || !action["visible"].is_boolean())
        return fail(error, "set_hud_visible: 'visible' must be true or false");
    std::vector<std::string> keep = {"hud_subtitle"};
    if (action.contains("keep")) {
        if (!action["keep"].is_array()) return fail(error, "set_hud_visible: 'keep' must be a list of HUD screen ids");
        keep.clear();
        for (const auto& k : action["keep"]) {
            if (!k.is_string()) return fail(error, "set_hud_visible: 'keep' must be a list of HUD screen ids");
            keep.push_back(k.get<std::string>());
        }
    }
    if (!ui) return fail(error, "set_hud_visible: this host has no UI");
    for (const auto& k : keep)
        if (!ui->getScreen(k) && k != "hud_subtitle")
            return fail(error, "set_hud_visible: no HUD screen '" + k + "' to keep");
    ui->setHudHidden(!action["visible"].get<bool>(), keep);
    return true;
}

// The player's counterpart of set_npc_pinned (feedback 2026-12-29 EndarSpire2): a cutscene that hands the scene to a
// stunt double had no way to park the player, so it moved them under the floor and they fell 400 m until restaged.
// Pinned = frozen where it stands, no gravity; with "position" it is moved there first.
bool setPlayerPinned(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, nlohmann::json* eventData,
                     std::string* error) {
    if (!action.contains("pinned") || !action["pinned"].is_boolean())
        return fail(error, "set_player_pinned: 'pinned' must be true or false");
    if (!player) return fail(error, "set_player_pinned: the game has no player");
    const bool pinned = action["pinned"].get<bool>();
    if (action.contains("position")) {
        glm::vec3 at;
        if (!parseSpawnPoint(action, at, error)) return fail(error, "set_player_pinned: " + (error ? *error : std::string()));
        player->setPinned(false);
        player->setPosition(at);
    }
    player->setPinned(pinned);
    if (eventData) {
        const auto p = player->getPosition();
        *eventData = {{"pinned", pinned}, {"position", {{"x", p.x}, {"y", p.y}, {"z", p.z}}}};
    }
    return true;
}

bool setNpcPinned(const nlohmann::json& action, NPCManager* npcs, nlohmann::json* eventData, std::string* error) {
    const std::string name = action.value("npc", std::string());
    if (name.empty()) return fail(error, "set_npc_pinned: 'npc' (the NPC's name) is required");
    if (!action.contains("pinned") || !action["pinned"].is_boolean())
        return fail(error, "set_npc_pinned: 'pinned' must be true or false");
    if (!npcs) return fail(error, "set_npc_pinned: no NPC manager");
    auto* npc = npcs->getNPC(name);
    if (!npc) return fail(error, "set_npc_pinned: no NPC '" + name + "'");
    auto* body = npc->getAnimatedCharacter();
    if (!body) return fail(error, "set_npc_pinned: NPC '" + name + "' has no animated body");
    const bool pinned = action["pinned"].get<bool>();
    body->setPinned(pinned);
    if (eventData) {
        const auto p = npc->getPosition();
        *eventData = {{"npc", name}, {"pinned", pinned}, {"position", {{"x", p.x}, {"y", p.y}, {"z", p.z}}}};
    }
    return true;
}

const std::vector<std::string>& knownActionTypes() {
    static const std::vector<std::string> k = {
        "add_objective", "add_party_member", "adjust_story_variable", "set_story_variable_random_choice", "hud_panel", "award_xp", "set_xp", "level_up_player", "attach_effect", "camera_shake", "clear_region", "clear_subtitle", "close_door",
        "fill_region", "complete_objective", "equip_npc_item",
        "fail_objective", "hide_menu", "hide_objective", "join_party", "leave_party", "leave_seat", "lock_door",
        "look_npc", "look_npc_at", "move_along_path", "move_npc", "open_door", "pause_path", "play_camera_track",
        "play_npc_animation", "play_player_animation", "play_sound", "play_video", "quit_game", "release_camera",
        "remove_npc", "remove_objective", "remove_party_member", "respawn_player", "reveal_objective", "seat_player",
        "set_ambient_emitter", "set_ambient_emitter_active", "set_ambient_vfx", "set_camera_pose", "set_character_preview",
        "set_fixture_enabled", "set_hud_visible", "set_npc_pinned", "set_locale", "set_nameplates_visible", "set_npc_active", "set_npc_behavior",
        "ragdoll", "ragdoll_recover", "set_ragdoll", "set_npc_dead", "set_npc_position", "set_party_leader", "set_player_pinned", "set_player_position", "set_spawn_point",
        "set_story_variable", "set_world_overlays_visible", "show_credits", "show_game_over", "show_menu",
        "show_equipment", "show_narrative", "show_party_selection", "show_subtitle", "show_tutorial", "show_victory", "spawn_effect", "spawn_item", "spawn_npc",
        "start_combat", "start_dialogue", "stop_npc_walk", "stop_path", "stop_video", "take_seat", "toggle_door",
        "resume_path", "save_game", "load_slot", "rebind", "auto_pause_event", "transition_scene", "turn_npc_head", "unequip_npc_item", "unlock_door", "walk_npc_to",
        // packaged-game extras (the editor reports these as unsupported at run time, not unknown)
        "cancel_cinematic", "cinematic_event", "equip_item", "exit_semantic_pose", "give_item", "long_rest",
        "play_semantic_pose", "remove_item", "start_cinematic"};
    return k;
}

bool parseSpawnPoint(const nlohmann::json& a, glm::vec3& out, std::string* error) {
    const nlohmann::json& p = a.contains("position") ? a["position"] : a;
    if (!p.is_object() || !p.contains("x") || !p.contains("y") || !p.contains("z") || !p["x"].is_number() ||
        !p["y"].is_number() || !p["z"].is_number()) {
        if (error) *error = "needs a position: {x, y, z} or \"position\": {x, y, z} in metres";
        return false;
    }
    out = glm::vec3(p["x"].get<float>(), p["y"].get<float>(), p["z"].get<float>());
    return true;
}

bool revivePlayerAt(Scene::AnimatedVoxelCharacter* player, const glm::vec3& at, std::string* error) {
    if (!player) {
        if (error) *error = "respawn_player: the game has no player";
        return false;
    }
    if (auto* hc = player->getHealthComponent()) hc->revive(1.0f);
    player->reviveToIdle();
    player->setPosition(at);
    return true;
}

bool setPlayerPosition(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, std::string* error) {
    glm::vec3 pos;
    if (!readPosition(action, "position", &pos)) return fail(error, "set_player_position: 'position' needs numeric x, y, z");
    if (!player) return fail(error, "set_player_position: no player character");
    // Feedback 2026-12-17 (EndarSpire2): a destination 1 cm inside an interior floor started the capsule IN the solid
    // and it fell through the world. A collision floor within 0.5 m of the destination is where the feet go
    // ("snap_to_floor": false keeps the exact point, e.g. a deliberate jump-off).
    if (action.value("snap_to_floor", true)) {
        float top = 0.0f;
        if (player->floorTopNear(pos, 0.5f, 0.5f, &top)) pos.y = top;
    }
    stopMoving(*player);
    player->setPosition(pos);
    if (action.contains("yaw") && action["yaw"].is_number()) player->setFacingYaw(glm::radians(action["yaw"].get<float>()));
    return true;
}

bool seatPlayer(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, std::string* error) {
    glm::vec3 seat;
    if (!readPosition(action, "position", &seat)) return fail(error, "seat_player: 'position' needs numeric x, y, z");
    if (!player) return fail(error, "seat_player: no player character");
    const float floorY = action.value("floor_y", seat.y);
    stopMoving(*player);
    player->setPosition(glm::vec3(seat.x, floorY, seat.z));
    player->sitAt(seat, glm::radians(action.value("yaw", 0.0f)));
    player->setAnimationState(Scene::AnimatedCharacterState::SittingIdle);
    return true;
}

bool playPlayerAnimation(const nlohmann::json& action, Scene::AnimatedVoxelCharacter* player, std::string* error) {
    const std::string clip = action.value("clip", action.value("animation", std::string()));
    if (clip.empty()) return fail(error, "play_player_animation: missing 'clip'");
    if (!player) return fail(error, "play_player_animation: no player character");
    const std::string resolved = findClip(*player, clip);
    if (resolved.empty()) return fail(error, "play_player_animation: the player has no clip '" + clip + "'");
    stopMoving(*player);
    player->setAnimationState(Scene::AnimatedCharacterState::Preview);
    player->playAnimation(resolved);
    return true;
}

FrameSearch findClearFrame(const glm::vec3& eye, const glm::vec3& fwd, const glm::vec3& right, float distance,
                           float side, const CinematicCameraSolver::OccupancyQuery& occupied) {
    auto clearTo = [&](const glm::vec3& to) {
        const glm::vec3 seg = to - eye;
        const float len = glm::length(seg);
        const int steps = std::max(1, int(std::ceil(len / 0.0625f)));
        for (int i = 1; i <= steps; ++i)
            if (occupied(eye + seg * (float(i) / float(steps)))) return false;
        static const glm::vec3 kAround[6] = {{0.15f, 0, 0}, {-0.15f, 0, 0}, {0, 0.15f, 0},
                                              {0, -0.15f, 0}, {0, 0, 0.15f}, {0, 0, -0.15f}};
        for (const auto& o : kAround)
            if (occupied(to + o)) return false;
        return true;
    };
    FrameSearch r{eye + fwd * distance + right * side, distance, side, false};
    if (!occupied || clearTo(r.position)) { r.clear = static_cast<bool>(occupied); return r; }
    // Turn the view off the speaker's facing line (toward a room corner: 15..60 degrees either way, requested side
    // first) and pull in; keep the longest clear view (a closer camera looks down on the head in a small room).
    const glm::vec3 want = fwd * distance + right * side;
    const float wantLen = glm::length(want);
    const glm::vec3 wantDir = want / wantLen;
    const float turnSign = side >= 0.0f ? 1.0f : -1.0f;
    const float angles[9] = {0.0f, 15.0f, -15.0f, 30.0f, -30.0f, 45.0f, -45.0f, 60.0f, -60.0f};
    bool found = false;
    for (const float a0 : angles) {
        const float ang = glm::radians(a0 * turnSign);
        // rotate wantDir about +Y
        const glm::vec3 dir(wantDir.x * std::cos(ang) + wantDir.z * std::sin(ang), 0.0f,
                            -wantDir.x * std::sin(ang) + wantDir.z * std::cos(ang));
        for (float len = wantLen; len >= 0.6f - 1e-4f; len -= 0.1f) {
            if (found && len <= glm::length(r.position - eye) + 1e-4f) break;   // cannot beat the best so far
            const glm::vec3 c = eye + dir * len;
            if (clearTo(c)) {
                r = {c, glm::dot(c - eye, fwd), glm::dot(c - eye, right), true};
                found = true;
                break;
            }
        }
        if (found && glm::length(r.position - eye) >= wantLen - 1e-4f) break;   // the full distance: done
    }
    if (found) return r;
    r = {eye + fwd * distance + right * side, distance, side, false};
    return r;   // nothing clear within reach: the requested frame, reported as not clear
}

bool resolveCameraPose(const nlohmann::json& action, const CameraContext& ctx, CameraPose* out,
                       nlohmann::json* report, std::string* error) {
    glm::vec3 pos;
    // "frame_actor": a cinematic over-the-shoulder pose in front of an NPC (or "player"), aimed at its eyes -
    // what a cinematic dialogue tree uses to frame each speaker (DialogueCinematic::frameSpeaker).
    nlohmann::json framed;
    if (!action.contains("position") && action.contains("frame_actor")) {
        auto locate = [&](std::string id, glm::vec3* feet, glm::vec3* fwd) {
            if (id == "player" && ctx.player) {
                *feet = ctx.player->getPosition(); *fwd = ctx.player->getForwardDirection(); return true;
            }
            if (id.rfind("npc_", 0) == 0) id.erase(0, 4);
            if (!ctx.npcs) return false;
            auto* npc = ctx.npcs->getNPC(id);
            if (!npc) return false;
            *feet = npc->getPosition();
            // The entity's rotation is how the NPC is drawn (an idle NPC turns toward the player through it while
            // its character's own yaw stays put); model-space face = +Z.
            *fwd = npc->getRotation() * glm::vec3(0.0f, 0.0f, 1.0f);
            return true;
        };
        glm::vec3 feet, fwd;
        std::string who = action.value("frame_actor", std::string());
        if (!locate(who, &feet, &fwd)) {
            const std::string fb = action.value("frame_fallback", std::string());
            if (fb.empty() || !locate(fb, &feet, &fwd))
                return fail(error, "set_camera_pose: no NPC '" + who + "' to frame");
            who = fb;
        }
        fwd.y = 0.0f;
        if (glm::length(fwd) < 1e-3f) fwd = glm::vec3(0.0f, 0.0f, 1.0f);
        fwd = glm::normalize(fwd);
        const glm::vec3 right = glm::normalize(glm::cross(fwd, glm::vec3(0.0f, 1.0f, 0.0f)));
        const float height = action.value("frame_height", 1.55f);
        const glm::vec3 eye = feet + glm::vec3(0.0f, height, 0.0f);
        const float wantDist = action.value("frame_distance", 2.2f);
        const float wantSide = action.value("frame_side", 0.6f);
        pos = eye + fwd * wantDist + right * wantSide;
        // Feedback 2026-12-30 (LOTR_FOFTR): in a small room the fixed frame point lay beyond the wall and the camera
        // filmed the speaker from outside. Keep a clear line from the speaker's eyes to the camera (and a little
        // room around the camera): try the requested side, then the other side, then straight on, pulling in
        // until clear. The solver below still refines the result.
        nlohmann::json frameReport = {{"requested_distance", wantDist}, {"requested_side", wantSide}};
        if (ctx.occupied) {
            const FrameSearch f = findClearFrame(eye, fwd, right, wantDist, wantSide, ctx.occupied);
            pos = f.position;
            frameReport["clear_line"] = f.clear;
            frameReport["distance"] = f.distance;
            frameReport["side"] = f.side;
            frameReport["eye_distance"] = glm::length(f.position - eye);
        }
        const glm::vec3 d = glm::normalize(eye - pos);
        framed = action;
        framed["frame"] = frameReport;
        framed["position"] = {{"x", pos.x}, {"y", pos.y}, {"z", pos.z}};
        framed["yaw"] = glm::degrees(std::atan2(d.z, d.x));
        framed["pitch"] = glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)));
        if (!framed.contains("fov")) framed["fov"] = 40.0f;
        if (!framed.contains("validation"))   // keep the frame out of walls, the speaker in view
            framed["validation"] = {{"required", false}};
        framed["actors"] = nlohmann::json::array({who});
        // A conversation shot frames head and shoulders, not the whole body: the full 1.9 m box forced the solver
        // high and steep in a small room (feedback 2026-12-30 LOTR_FOFTR).
        if (!framed.contains("actor_min_y")) framed["actor_min_y"] = action.value("frame_body_from", 1.2f);
        if (!framed.contains("actor_half_width")) framed["actor_half_width"] = 0.2f;
        framed["target"] = {{"x", eye.x}, {"y", eye.y}, {"z", eye.z}};
        return resolveCameraPose(framed, ctx, out, report, error);
    }
    if (!readPosition(action, "position", &pos)) return fail(error, "set_camera_pose: 'position' needs numeric x, y, z");
    std::string projection = action.value("projection", std::string("perspective"));
    std::transform(projection.begin(), projection.end(), projection.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (projection != "perspective" && projection != "orthographic")
        return fail(error, "set_camera_pose: projection must be 'perspective' or 'orthographic'");
    CameraPose pose;
    pose.position = pos;
    pose.yaw = action.value("yaw", 0.0f);
    pose.pitch = action.value("pitch", 0.0f);
    pose.perspective = projection == "perspective";
    pose.fov = action.value("fov", -1.0f);
    pose.orthoHalfHeight = action.value("ortho_scale", -1.0f);

    const auto validation = action.value("validation", nlohmann::json::object());
    if (validation.is_object() && !validation.empty()) {
        CinematicCameraSolver::Request req;
        req.position = pose.position;
        req.yaw = pose.yaw;
        req.pitch = pose.pitch;
        req.projection = pose.perspective ? CinematicCameraSolver::Projection::Perspective
                                          : CinematicCameraSolver::Projection::Orthographic;
        req.fovY = pose.fov > 0.0f ? pose.fov : 45.0f;
        req.orthoHalfHeight = action.value("ortho_scale", 10.0f);
        req.aspect = ctx.aspect;
        req.framingPadding = validation.value("framing_padding", 0.08f);
        req.collisionRadius = validation.value("collision_radius", 0.15f);
        req.maxAdjustment = validation.value("max_adjustment", 2.0f);
        req.adjustmentStep = validation.value("adjustment_step", 0.25f);
        req.allowFovWiden = validation.value("allow_fov_widen", true);
        req.maxFovY = validation.value("max_fov", 70.0f);
        glm::vec3 target;
        if (readPosition(action, "target", &target)) {
            req.aimAtTarget = true;
            req.target = target;
        }
        if (action.contains("actors") && action["actors"].is_array()) {
            for (const auto& v : action["actors"]) {
                if (!v.is_string()) continue;
                std::string id = v.get<std::string>();
                glm::vec3 feet(0.0f);
                bool found = false;
                if (id == "player" && ctx.player) {
                    feet = ctx.player->getPosition();
                    found = true;
                } else if (ctx.npcs) {
                    std::string name = id;
                    if (name.rfind("npc_", 0) == 0) name.erase(0, 4);
                    if (auto* npc = ctx.npcs->getNPC(name)) {
                        feet = npc->getPosition();
                        found = true;
                        id = "npc_" + name;
                    }
                }
                const float minY = std::clamp(action.value("actor_min_y", 0.0f), 0.0f, 1.8f);
                const float hw = std::clamp(action.value("actor_half_width", 0.35f), 0.05f, 2.0f);
                if (found)
                    req.actors.push_back({id, feet + glm::vec3(-hw, minY, -hw), feet + glm::vec3(hw, 1.9f, hw)});
            }
        }
        const auto r = validation.value("solve", true) ? CinematicCameraSolver::solve(req, ctx.occupied)
                                                       : CinematicCameraSolver::validate(req, ctx.occupied);
        if (report)
            *report = {{"valid", r.valid}, {"solved", r.solved}, {"projection_valid", r.projectionValid},
                       {"camera_clear", r.cameraClear}, {"target_visible", r.targetVisible},
                       {"actors_framed", r.actorsFramed}, {"adjustment", r.adjustment},
                       {"position", {{"x", r.position.x}, {"y", r.position.y}, {"z", r.position.z}}},
                       {"yaw", r.yaw}, {"pitch", r.pitch}, {"fov", r.fovY},
                       {"actor_count", req.actors.size()}, {"errors", r.errors}};
        if (report && action.contains("frame")) (*report)["frame"] = action["frame"];
        if (r.valid) {
            pose.position = r.position;
            pose.yaw = r.yaw;
            pose.pitch = r.pitch;
            pose.fov = r.fovY;
        } else if (validation.value("required", true)) {
            return fail(error, "set_camera_pose: the camera solver rejected the pose: " + nlohmann::json(r.errors).dump());
        }
    }
    if (out) *out = pose;
    return true;
}

bool buildEncounter(const nlohmann::json& action, EntityRegistry* entities, const std::vector<std::string>& allies,
                    std::vector<CombatDirector::Combatant>* out, std::string* error) {
    if (!entities) return fail(error, "start_combat: no entity registry");
    std::vector<CombatDirector::Combatant> list;
    if (action.contains("participants") && action["participants"].is_array()) {
        for (const auto& p : action["participants"]) {
            const std::string eid = p.value("entity_id", std::string());
            if (eid.empty()) continue;
            CombatDirector::Combatant c;
            c.entityId = eid;
            c.isPlayerSide = p.value("player_side", false);
            c.initiativeBonus = p.value("initiative_bonus", 0);
            c.speed = p.value("speed", 30);
            list.push_back(c);
        }
    }
    for (const auto& id : allies) {
        const bool listed = std::any_of(list.begin(), list.end(), [&](const auto& c) { return c.entityId == id; });
        if (listed) continue;
        CombatDirector::Combatant c;
        c.entityId = id;
        c.isPlayerSide = true;
        c.initiativeBonus = 1;
        list.push_back(c);
    }
    // A region that re-fires over a battlefield lists corpses: drop the dead and the missing.
    int enemiesAlive = 0;
    std::vector<std::string> missing;
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const CombatDirector::Combatant& c) {
                                  auto* e = entities->getEntity(c.entityId);
                                  if (!e) missing.push_back(c.entityId);
                                  const auto* hc = e ? e->getHealthComponent() : nullptr;
                                  const bool alive = e && (!hc || hc->isAlive());
                                  if (alive && !c.isPlayerSide) ++enemiesAlive;
                                  return !alive;
                              }),
               list.end());
    if (enemiesAlive == 0) {
        std::string why = "start_combat: no living enemy participant";
        if (!missing.empty()) why += " (no entity '" + missing.front() + "'" + (missing.size() > 1 ? ", ..." : "") + ")";
        return fail(error, why);
    }
    if (out) *out = std::move(list);
    return true;
}

void assignCombatSides(const std::vector<CombatDirector::Combatant>& combatants, EntityRegistry* entities) {
    if (!entities) return;
    bool anyPlayerSide = false;
    for (const auto& c : combatants) {
        anyPlayerSide = anyPlayerSide || c.isPlayerSide;
        auto* e = entities->getEntity(c.entityId);
        if (!e) continue;
        e->setCombatSide(c.isPlayerSide ? "player" : "enemy");
        // A ranged NPC keeps its target until it dies; one picked before sides existed (the player, when "no
        // faction" meant hostile to all) must be picked again (EndarSpire2 2027-01-02).
        if (auto* npc = dynamic_cast<Scene::NPCEntity*>(e))
            if (auto* ranged = dynamic_cast<Scene::RangedWeaponBehavior*>(npc->getBehavior())) ranged->clearTarget();
    }
    if (anyPlayerSide)
        if (auto* p = entities->getEntity("player")) p->setCombatSide("player");
}

void syncPartySides(const Party& party, EntityRegistry* entities, const std::string& playerId) {
    if (!entities) return;
    auto join = [&](const std::string& id) {
        if (auto* e = entities->getEntity(id)) if (e->combatSide().empty()) e->setCombatSide("player");
    };
    if (!playerId.empty()) join(playerId);
    join("player");
    for (const auto& m : party.getMembers()) join(m.entityId);
}

bool isObjectiveAction(const std::string& type) {
    return type == "add_objective" || type == "complete_objective" || type == "fail_objective" ||
           type == "remove_objective" || type == "reveal_objective" || type == "hide_objective";
}

bool objectiveAction(const nlohmann::json& action, ObjectiveTracker* objectives, std::string* error) {
    const std::string type = action.value("type", std::string());
    auto fail = [&](const std::string& why) { if (error) *error = type + ": " + why; return false; };
    if (!objectives) return fail("this host has no objective tracker");
    const std::string id = action.value("id", std::string());
    if (id.empty()) return fail("needs an 'id'");
    if (type == "add_objective") {
        if (!action.contains("title") || !action["title"].is_string()) return fail("needs a 'title' string");
        if (objectives->getObjective(id)) return fail("objective '" + id + "' already exists");
        const int priority = action.contains("priority") && action["priority"].is_number() ? action["priority"].get<int>() : 0;
        objectives->addObjective(id, action["title"].get<std::string>(), action.value("description", std::string()),
                                 action.value("category", std::string("main")), priority, action.value("hidden", false));
        return true;
    }
    bool ok = false;
    if      (type == "complete_objective") ok = objectives->completeObjective(id);
    else if (type == "fail_objective")     ok = objectives->failObjective(id);
    // Removing an absent objective is a no-op, as the remove_objective tool already treats it: a scene's start
    // trigger resets its objectives the same way on first entry and on replay (EndarSpire2 2026-12-30).
    else if (type == "remove_objective")   { objectives->removeObjective(id); ok = true; }
    else if (type == "reveal_objective")   ok = objectives->setHidden(id, false);
    else if (type == "hide_objective")     ok = objectives->setHidden(id, true);
    else return fail("not an objective action");
    return ok ? true : fail("no objective '" + id + "'");
}

std::string unknownActionError(const std::string& type, const std::vector<std::string>& known) {
    std::string msg = "unknown action type '" + type + "'";
    // Levenshtein distance, plus a strong preference for a known name that is a whole-word prefix of the given one
    // (or the reverse): "set_ambient_emitter_active" -> "set_ambient_emitter".
    auto distance = [](const std::string& a, const std::string& b) {
        std::vector<size_t> row(b.size() + 1);
        for (size_t j = 0; j <= b.size(); ++j) row[j] = j;
        for (size_t i = 1; i <= a.size(); ++i) {
            size_t diag = row[0];
            row[0] = i;
            for (size_t j = 1; j <= b.size(); ++j) {
                const size_t up = row[j];
                row[j] = std::min({row[j] + 1, row[j - 1] + 1, diag + (a[i - 1] == b[j - 1] ? 0u : 1u)});
                diag = up;
            }
        }
        return row[b.size()];
    };
    // Every '_' word of `few` appears, in order, among the words of `many` ("set_variable" in "set_story_variable",
    // "set_ambient_emitter" in "set_ambient_emitter_active").
    auto words = [](const std::string& s) {
        std::vector<std::string> w;
        size_t i = 0;
        while (i <= s.size()) {
            const size_t j = std::min(s.find('_', i), s.size());
            if (j > i) w.push_back(s.substr(i, j - i));
            i = j + 1;
        }
        return w;
    };
    auto wordsWithin = [&](const std::string& few, const std::string& many) {
        const auto f = words(few), m = words(many);
        if (f.size() < 2 || f.size() >= m.size()) return false;
        size_t k = 0;
        for (const auto& w : m) if (k < f.size() && w == f[k]) ++k;
        return k == f.size();
    };
    std::string best;
    size_t bestScore = SIZE_MAX;
    for (const auto& k : known) {
        if (k == type) continue;
        size_t score = distance(type, k);
        if (wordsWithin(type, k) || wordsWithin(k, type)) score = 1;   // as good as one typo
        if (score < bestScore) { bestScore = score; best = k; }
    }
    if (!best.empty() && bestScore <= std::max<size_t>(2, type.size() / 4)) msg += " - did you mean '" + best + "'?";
    return msg;
}

bool menuAction(const nlohmann::json& a, UI::UISystem* ui, std::string* event, nlohmann::json* data,
                std::string* error) {
    const std::string type = a.value("type", std::string());
    const std::string name = a.value("name", a.value("menu", std::string()));
    if (type != "show_menu" && type != "hide_menu") return fail(error, type + ": not a menu action");
    if (name.empty()) return fail(error, type + ": needs \"name\" (the menu to " + (type == "show_menu" ? "show" : "hide") + ")");
    if (!ui) return fail(error, type + ": this host has no UISystem");
    if (!ui->getScreen(name)) return fail(error, type + ": no menu '" + name + "' is registered (create it with create_menu or a project menu file)");
    if (type == "show_menu") ui->showScreen(name); else ui->hideScreen(name);
    if (event) *event = type == "show_menu" ? "menu_shown" : "menu_hidden";
    if (data) *data = {{"name", name}};
    return true;
}

bool partySelectionCard(const nlohmann::json& a, const Party* party, nlohmann::json* card, std::string* error) {
    const std::string id = a.value("id", std::string());
    if (id.empty()) return fail(error, "show_party_selection: needs an \"id\" (reported in party_selection_confirmed)");
    if (!party) return fail(error, "show_party_selection: this host has no party");
    nlohmann::json options = nlohmann::json::array();
    auto add = [&](const PartyMember& m) {
        options.push_back({{"id", m.entityId}, {"name", m.name.empty() ? m.entityId : m.name}});
    };
    if (a.contains("members")) {
        if (!a["members"].is_array()) return fail(error, "show_party_selection: \"members\" must be an array of entity ids");
        for (const auto& v : a["members"]) {
            if (!v.is_string()) return fail(error, "show_party_selection: \"members\" must be an array of entity ids");
            const auto* m = party->getMember(v.get<std::string>());
            if (!m) return fail(error, "show_party_selection: '" + v.get<std::string>() + "' is not in the party");
            add(*m);
        }
    } else {
        for (const auto& m : party->getMembers()) add(m);
    }
    if (options.empty()) return fail(error, "show_party_selection: the party has no members to choose from");
    if (static_cast<int>(options.size()) > kPartySelectionMax)
        return fail(error, "show_party_selection: " + std::to_string(options.size()) + " options; the screen holds at most "
                           + std::to_string(kPartySelectionMax) + " (pass \"members\")");
    if (a.contains("allowCancel") && !a["allowCancel"].is_boolean())
        return fail(error, "show_party_selection: \"allowCancel\" must be true or false");
    if (a.contains("setLeader") && !a["setLeader"].is_boolean())
        return fail(error, "show_party_selection: \"setLeader\" must be true or false");
    // "screen": a layout file (resources/ui, project first) drawn instead of party_select_screen.json, same tokens
    // and actions; "portraits": {member id: image path} -> {{party_select.option.N.portrait}} (EndarSpire2 2026-12-30).
    std::string screen;
    if (a.contains("screen")) {
        if (!a["screen"].is_string()) return fail(error, "show_party_selection: \"screen\" must be a file name");
        screen = a["screen"].get<std::string>();
        if (screen.empty() || screen.find("..") != std::string::npos || screen.find('/') != std::string::npos ||
            screen.find('\\') != std::string::npos || screen.size() < 6 || screen.substr(screen.size() - 5) != ".json")
            return fail(error, "show_party_selection: \"screen\" must be a .json file name in resources/ui (no folders)");
    }
    if (a.contains("portraits")) {
        if (!a["portraits"].is_object()) return fail(error, "show_party_selection: \"portraits\" must be {member id: image}");
        for (auto it = a["portraits"].begin(); it != a["portraits"].end(); ++it) {
            if (!it->is_string()) return fail(error, "show_party_selection: portrait of '" + it.key() + "' must be a path");
            bool found = false;
            for (auto& o : options)
                if (o.value("id", std::string()) == it.key()) { o["portrait"] = it->get<std::string>(); found = true; }
            if (!found && !party->getMember(it.key()))
                return fail(error, "show_party_selection: portrait for '" + it.key() + "', who is not in the party");
        }
    }
    if (card) *card = {{"kind", "party_selection"}, {"id", id},
                       {"title", a.value("title", std::string("Choose a party member"))},
                       {"options", options}, {"allowCancel", a.value("allowCancel", true)},
                       {"cancel", a.value("cancel", std::string("Cancel"))}, {"setLeader", a.value("setLeader", false)},
                       {"screen", screen}};
    return true;
}

std::optional<std::string> partySelectionToken(const nlohmann::json& card, const std::string& token) {
    if (token.rfind("party_select.", 0) != 0) return std::nullopt;
    const std::string k = token.substr(13);
    const auto opts = card.value("options", nlohmann::json::array());
    if (k == "title") return card.value("title", std::string());
    if (k == "count") return std::to_string(opts.size());
    if (k == "cancel") return card.value("allowCancel", true) ? card.value("cancel", std::string("Cancel")) : std::string();
    if (k.rfind("option.", 0) == 0) {
        int i = -1;
        try { i = std::stoi(k.substr(7)); } catch (...) { return std::string(); }
        if (i < 0 || i >= static_cast<int>(opts.size())) return std::string();
        const auto dot = k.find('.', 7);   // option.N.name / option.N.portrait / option.N.id
        if (dot != std::string::npos) {
            const std::string f = k.substr(dot + 1);
            if (f == "name") return opts[i].value("name", std::string());
            if (f == "portrait") return opts[i].value("portrait", std::string());
            if (f == "id") return opts[i].value("id", std::string());
            return std::string();
        }
        return std::to_string(i + 1) + ".  " + opts[i].value("name", std::string());
    }
    return std::nullopt;
}

bool partySelectionResult(const nlohmann::json& card, int index, nlohmann::json* eventData) {
    const auto opts = card.value("options", nlohmann::json::array());
    if (index < 0 || index >= static_cast<int>(opts.size())) return false;
    if (eventData) *eventData = {{"id", card.value("id", std::string())}, {"member", opts[index].value("id", std::string())},
                                 {"name", opts[index].value("name", std::string())}, {"index", index}};
    return true;
}

bool narrativeCard(const nlohmann::json& a, nlohmann::json* card, std::string* error) {
    const std::string type = a.value("type", std::string());
    const bool tutorial = type == "show_tutorial";
    if (!tutorial && type != "show_narrative") return fail(error, type + ": not a card action");
    nlohmann::json text = nlohmann::json::array();
    if (a.contains("text")) {
        const auto& t = a["text"];
        if (t.is_string()) text.push_back(t);
        else if (t.is_array()) {
            for (const auto& p : t) {
                if (!p.is_string()) return fail(error, type + ": \"text\" must be a string or an array of strings");
                text.push_back(p);
            }
        } else return fail(error, type + ": \"text\" must be a string or an array of strings");
    }
    if (text.empty() && a.value("title", std::string()).empty())
        return fail(error, type + ": needs \"title\" or \"text\"");
    const std::string after = tutorial ? std::string("resume") : a.value("after", std::string("resume"));
    if (after != "resume" && after != "victory" && after != "credits" && after != "main_menu")
        return fail(error, type + ": \"after\" must be resume, victory, credits or main_menu (got '" + after + "')");
    std::string id;
    if (a.contains("id")) id = a["id"].is_string() ? a["id"].get<std::string>() : a["id"].dump();
    if (tutorial && id.empty()) return fail(error, "show_tutorial: needs an \"id\" (reported in tutorial_closed)");
    if (card) {
        *card = a;
        (*card)["text"] = text;
        (*card)["after"] = after;
        (*card)["button"] = a.value("button", std::string(tutorial ? "Got it" : "Continue"));
        (*card)["kind"] = tutorial ? "tutorial" : "narrative";
        (*card)["id"] = id;
    }
    return true;
}

}  // namespace HostActions
}  // namespace Core
}  // namespace Phyxel
