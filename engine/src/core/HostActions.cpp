#include "core/DoorManager.h"
#include "core/HostActions.h"

#include "core/AssetManager.h"
#include "core/AudioSystem.h"
#include "core/NPCManager.h"
#include "core/SoundRegistry.h"
#include "scene/NPCEntity.h"
#include "ui/DialogueSystem.h"

#include <filesystem>
#include <optional>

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
        const std::string ch = action.value("channel", std::string("SFX"));
        AudioChannel channel = AudioChannel::SFX;
        if (ch == "Master") channel = AudioChannel::Master;
        else if (ch == "Music") channel = AudioChannel::Music;
        else if (ch == "Voice") channel = AudioChannel::Voice;
        else if (ch == "Ambience") channel = AudioChannel::Ambience;
        else if (ch != "SFX") return fail(error, "play_sound: unknown channel '" + ch + "'");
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
        [audio](int handle) { audio->stopLoop(handle, 80); });
}

}  // namespace HostActions
}  // namespace Core
}  // namespace Phyxel
