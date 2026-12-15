#pragma once

#include "graphics/ClipMetaSchema.h"
#include "scene/AnimatedVoxelCharacter.h"

#include <nlohmann/json.hpp>

#include <string>
#include <unordered_map>
#include <vector>

namespace Phyxel::Core {

/// Resolves author-facing pose names to character FSM states, clip fallbacks,
/// and composition-factor overrides. This keeps story data independent of a
/// particular rig's literal clip vocabulary while retaining exact fallbacks.
class SemanticAnimationResolver {
public:
    struct Definition {
        std::string semantic;
        Scene::AnimatedCharacterState state = Scene::AnimatedCharacterState::Preview;
        std::vector<std::string> preferredClips;
        ClipMeta::Factors factors;
        bool overrideGrip = false;
        bool overrideLoad = false;
        bool overrideCondition = false;
        bool overrideMood = false;
        bool loop = false;
        Scene::AnimatedCharacterState exitState = Scene::AnimatedCharacterState::Idle;
    };
    struct Resolution {
        bool valid = false;
        std::string semantic;
        std::string clip;
        Scene::AnimatedCharacterState state = Scene::AnimatedCharacterState::Idle;
        bool loop = false;
        bool usesCurrentGripLayer = false;
    };
    struct PoseHandle {
        bool valid = false;
        std::string semantic;
        Scene::AnimatedCharacterState previousState = Scene::AnimatedCharacterState::Idle;
        ClipMeta::Factors previousFactors;
        Scene::AnimatedCharacterState exitState = Scene::AnimatedCharacterState::Idle;
    };

    SemanticAnimationResolver();
    bool addDefinition(const Definition& definition);
    int loadFromJson(const nlohmann::json& definitions, std::vector<std::string>* errors = nullptr);
    const Definition* definition(const std::string& semantic) const;
    Resolution resolve(const std::string& semantic,
                       const Scene::AnimatedVoxelCharacter& character) const;
    PoseHandle apply(const std::string& semantic, Scene::AnimatedVoxelCharacter& character) const;
    void exit(const PoseHandle& handle, Scene::AnimatedVoxelCharacter& character,
              bool restorePrevious = true) const;

    static Scene::AnimatedCharacterState stateFromName(const std::string& name,
                                                        bool* valid = nullptr);

private:
    std::unordered_map<std::string, Definition> definitions_;
    static std::string normalized(std::string value);
};

} // namespace Phyxel::Core
