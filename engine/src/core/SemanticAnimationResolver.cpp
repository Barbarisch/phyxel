#include "core/SemanticAnimationResolver.h"

#include <algorithm>
#include <cctype>

namespace Phyxel::Core {

using Scene::AnimatedCharacterState;
using nlohmann::json;

std::string SemanticAnimationResolver::normalized(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    std::replace(value.begin(), value.end(), '-', '_');
    return value;
}

SemanticAnimationResolver::SemanticAnimationResolver() {
    Definition ready;
    ready.semantic = "weapon_ready";
    ready.state = AnimatedCharacterState::Idle;
    ready.exitState = AnimatedCharacterState::Idle;
    addDefinition(ready); // held-item grip selects carry_1h/2h/bow additive layers

    Definition relaxed = ready;
    relaxed.semantic = "relaxed";
    addDefinition(relaxed);

    Definition point;
    point.semantic = "point";
    point.preferredClips = {"point"};
    point.state = AnimatedCharacterState::Preview;
    point.exitState = AnimatedCharacterState::Idle;
    addDefinition(point);

    Definition attack;
    attack.semantic = "weapon_attack";
    attack.state = AnimatedCharacterState::Attack;
    attack.exitState = AnimatedCharacterState::Idle;
    addDefinition(attack);

    Definition rangedStance = ready;
    rangedStance.semantic = "ranged_stance";
    addDefinition(rangedStance);

    Definition rangedDraw = ready;
    rangedDraw.semantic = "ranged_draw";
    rangedDraw.preferredClips = {"weapon_draw", "draw", "ready"};
    addDefinition(rangedDraw);

    Definition rangedAim = ready;
    rangedAim.semantic = "ranged_aim";
    rangedAim.preferredClips = {"weapon_aim", "aim", "ready"};
    addDefinition(rangedAim);

    Definition rangedRelease = attack;
    rangedRelease.semantic = "ranged_release";
    rangedRelease.preferredClips = {"weapon_fire", "fire", "attack"};
    addDefinition(rangedRelease);
}

bool SemanticAnimationResolver::addDefinition(const Definition& definitionValue) {
    if (definitionValue.semantic.empty()) return false;
    Definition value = definitionValue;
    value.semantic = normalized(value.semantic);
    definitions_[value.semantic] = std::move(value);
    return true;
}

AnimatedCharacterState SemanticAnimationResolver::stateFromName(const std::string& name,
                                                                 bool* valid) {
    const std::string key = normalized(name);
    static const std::unordered_map<std::string, AnimatedCharacterState> states = {
        {"idle", AnimatedCharacterState::Idle}, {"walk", AnimatedCharacterState::Walk},
        {"run", AnimatedCharacterState::Run}, {"attack", AnimatedCharacterState::Attack},
        {"block", AnimatedCharacterState::Block}, {"cast", AnimatedCharacterState::Cast},
        {"death", AnimatedCharacterState::Death}, {"sitting_idle", AnimatedCharacterState::SittingIdle},
        {"celebrate", AnimatedCharacterState::Celebrate}, {"preview", AnimatedCharacterState::Preview},
    };
    auto it = states.find(key);
    if (valid) *valid = it != states.end();
    return it == states.end() ? AnimatedCharacterState::Preview : it->second;
}

int SemanticAnimationResolver::loadFromJson(const json& definitions,
                                            std::vector<std::string>* errors) {
    std::vector<std::pair<std::string, json>> entries;
    if (definitions.is_object()) {
        for (auto it = definitions.begin(); it != definitions.end(); ++it)
            entries.emplace_back(it.key(), it.value());
    } else if (definitions.is_array()) {
        for (const auto& value : definitions)
            entries.emplace_back(value.value("semantic", ""), value);
    } else {
        if (errors) errors->push_back("semantic animation definitions must be an object or array");
        return 0;
    }

    int loaded = 0;
    for (const auto& [name, value] : entries) {
        if (name.empty() || !value.is_object()) {
            if (errors) errors->push_back("semantic animation entry requires a name and object");
            continue;
        }
        bool stateValid = false;
        Definition definitionValue;
        definitionValue.semantic = name;
        definitionValue.state = stateFromName(value.value("state", "preview"), &stateValid);
        if (!stateValid) {
            if (errors) errors->push_back(name + ": unknown state");
            continue;
        }
        bool exitValid = false;
        definitionValue.exitState = stateFromName(value.value("exit_state", "idle"), &exitValid);
        if (!exitValid) {
            if (errors) errors->push_back(name + ": unknown exit_state");
            continue;
        }
        if (value.contains("clips") && value["clips"].is_array())
            for (const auto& clip : value["clips"])
                if (clip.is_string()) definitionValue.preferredClips.push_back(clip.get<std::string>());
        else if (value.contains("clip") && value["clip"].is_string())
            definitionValue.preferredClips.push_back(value["clip"].get<std::string>());
        definitionValue.loop = value.value("loop", false);
        const json factors = value.value("factors", json::object());
        if (factors.contains("grip")) {
            definitionValue.factors.grip = factors.value("grip", "empty");
            definitionValue.overrideGrip = true;
        }
        if (factors.contains("load")) {
            definitionValue.factors.load = factors.value("load", "none");
            definitionValue.overrideLoad = true;
        }
        if (factors.contains("condition")) {
            definitionValue.factors.condition = factors.value("condition", "fresh");
            definitionValue.overrideCondition = true;
        }
        if (factors.contains("mood")) {
            definitionValue.factors.mood = factors.value("mood", "neutral");
            definitionValue.overrideMood = true;
        }
        addDefinition(definitionValue);
        ++loaded;
    }
    return loaded;
}

const SemanticAnimationResolver::Definition* SemanticAnimationResolver::definition(
        const std::string& semantic) const {
    auto it = definitions_.find(normalized(semantic));
    return it == definitions_.end() ? nullptr : &it->second;
}

SemanticAnimationResolver::Resolution SemanticAnimationResolver::resolve(
        const std::string& semantic, const Scene::AnimatedVoxelCharacter& character) const {
    Resolution result;
    const Definition* pose = definition(semantic);
    if (!pose) return result;
    result.semantic = pose->semantic;
    result.state = pose->state;
    result.loop = pose->loop;
    for (const auto& candidate : pose->preferredClips) {
        const int index = character.findClipIndexCI(candidate);
        if (index >= 0) {
            result.clip = character.getAnimationNames()[static_cast<size_t>(index)];
            break;
        }
    }
    if (result.clip.empty() && pose->state != AnimatedCharacterState::Preview)
        result.clip = character.clipForState(pose->state, false);
    result.usesCurrentGripLayer = pose->semantic == "weapon_ready" &&
                                  !character.compositionFactors().grip.empty() &&
                                  character.compositionFactors().grip != "empty";
    result.valid = !result.clip.empty() || pose->state != AnimatedCharacterState::Preview;
    return result;
}

SemanticAnimationResolver::PoseHandle SemanticAnimationResolver::apply(
        const std::string& semantic, Scene::AnimatedVoxelCharacter& character) const {
    PoseHandle handle;
    const Definition* pose = definition(semantic);
    const Resolution resolved = resolve(semantic, character);
    if (!pose || !resolved.valid) return handle;
    handle.valid = true;
    handle.semantic = pose->semantic;
    handle.previousState = character.getAnimationState();
    handle.previousFactors = character.compositionFactors();
    handle.exitState = pose->exitState;

    auto factors = handle.previousFactors;
    if (pose->overrideGrip) factors.grip = pose->factors.grip;
    if (pose->overrideLoad) factors.load = pose->factors.load;
    if (pose->overrideCondition) factors.condition = pose->factors.condition;
    if (pose->overrideMood) factors.mood = pose->factors.mood;
    character.setCompositionFactors(factors);
    if (pose->state == AnimatedCharacterState::Preview)
        handle.valid = character.playPreviewAnimation(resolved.clip, pose->loop);
    else
        character.setAnimationState(pose->state);
    return handle;
}

void SemanticAnimationResolver::exit(const PoseHandle& handle,
                                     Scene::AnimatedVoxelCharacter& character,
                                     bool restorePrevious) const {
    if (!handle.valid) return;
    character.setCompositionFactors(handle.previousFactors);
    character.setAnimationState(restorePrevious ? handle.previousState : handle.exitState);
}

} // namespace Phyxel::Core
