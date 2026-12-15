#pragma once

#include "scene/CharacterAppearance.h"

#include <nlohmann/json.hpp>
#include <string>
#include <unordered_map>
#include <vector>

namespace Phyxel::Scene {

/// Reusable, visual-only character part sets loaded from
/// resources/character_parts.json. A definition references them from
/// appearance.partRefs, optionally supplying per-instance material overrides.
/// Geometry is still emitted as ordinary bone attachment groups, so it follows
/// the existing character LOD path and never changes controller/segment collision.
class CharacterPartRegistry {
public:
    struct PartTemplate {
        std::string id;
        std::vector<AppearanceAttachment> attachments;
        bool collisionNeutral = true;
        std::string lodPolicy{"automatic"};
    };

    static CharacterPartRegistry& instance();

    int loadFromFile(const std::string& filepath);
    int loadFromJson(const nlohmann::json& document);
    void ensureLoaded();
    void clear();

    const PartTemplate* get(const std::string& id) const;
    size_t count() const { return templates_.size(); }

    /// Resolve appearance.partRefs and append bounded copies to `appearance`.
    /// Returns the number of referenced templates successfully applied.
    int applyReferences(const nlohmann::json& appearanceDefinition,
                        CharacterAppearance& appearance) const;

private:
    CharacterPartRegistry() = default;
    std::unordered_map<std::string, PartTemplate> templates_;
    bool loadAttempted_ = false;
};

} // namespace Phyxel::Scene
