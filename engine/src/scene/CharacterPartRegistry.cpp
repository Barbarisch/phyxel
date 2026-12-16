#include "scene/CharacterPartRegistry.h"

#include "utils/Logger.h"

#include <algorithm>
#include <fstream>

namespace Phyxel::Scene {
namespace {

constexpr size_t kMaxAppearanceAttachments = 32;
constexpr size_t kMaxPartReferences = 16;

glm::vec4 readColor(const nlohmann::json& value, const glm::vec4& fallback) {
    if (value.is_array() && value.size() >= 3) {
        return glm::vec4(value[0].get<float>(), value[1].get<float>(),
                         value[2].get<float>(), value.size() >= 4
                             ? value[3].get<float>() : fallback.a);
    }
    if (value.is_object()) {
        return glm::vec4(value.value("r", fallback.r), value.value("g", fallback.g),
                         value.value("b", fallback.b), value.value("a", fallback.a));
    }
    return fallback;
}

void applyMaterial(const nlohmann::json& material, glm::vec4& color,
                   float& roughness, float& metallic) {
    if (!material.is_object()) return;
    if (material.contains("color")) color = readColor(material["color"], color);
    if (material.contains("tint")) {
        const glm::vec4 tint = readColor(material["tint"], glm::vec4(1.0f));
        color *= tint;
    }
    roughness = glm::clamp(material.value("roughness", roughness), 0.0f, 1.0f);
    metallic = glm::clamp(material.value("metallic", metallic), 0.0f, 1.0f);
}

void applyInstanceMaterials(const nlohmann::json& reference,
                            AppearanceAttachment& attachment) {
    const auto& all = reference.contains("material")
        ? reference["material"] : nlohmann::json::object();
    applyMaterial(all, attachment.color, attachment.roughness, attachment.metallic);
    for (auto& part : attachment.parts)
        applyMaterial(all, part.color, part.roughness, part.metallic);

    if (!reference.contains("materials") || !reference["materials"].is_object()) return;
    const auto& materials = reference["materials"];
    if (materials.contains(attachment.label)) {
        applyMaterial(materials[attachment.label], attachment.color,
                      attachment.roughness, attachment.metallic);
    }
    for (auto& part : attachment.parts) {
        if (materials.contains(part.label))
            applyMaterial(materials[part.label], part.color,
                          part.roughness, part.metallic);
    }
}

} // namespace

CharacterPartRegistry& CharacterPartRegistry::instance() {
    static CharacterPartRegistry registry;
    return registry;
}

int CharacterPartRegistry::loadFromFile(const std::string& filepath) {
    std::ifstream file(filepath);
    if (!file.is_open()) {
        LOG_WARN("CharacterPartRegistry", "Could not open character part file: {}", filepath);
        return 0;
    }
    try {
        return loadFromJson(nlohmann::json::parse(file));
    } catch (const std::exception& e) {
        LOG_WARN("CharacterPartRegistry", "Failed to parse '{}': {}", filepath, e.what());
        return 0;
    }
}

int CharacterPartRegistry::loadFromJson(const nlohmann::json& document) {
    const nlohmann::json* entries = nullptr;
    if (document.is_array()) entries = &document;
    else if (document.is_object() && document.contains("templates") &&
             document["templates"].is_array()) entries = &document["templates"];
    if (!entries) {
        LOG_WARN("CharacterPartRegistry", "Character parts must be an array or {templates:[...]}");
        return 0;
    }

    int loaded = 0;
    for (const auto& entry : *entries) {
        if (!entry.is_object()) continue;
        PartTemplate part;
        part.id = entry.value("id", entry.value("partId", ""));
        const std::string collision = entry.value("collision", "visual_only");
        part.lodPolicy = entry.value("lod", "automatic");
        if (part.id.empty() || collision != "visual_only" || part.lodPolicy != "automatic") {
            LOG_WARN("CharacterPartRegistry",
                     "Rejected character part '{}': collision must be visual_only and lod automatic",
                     part.id);
            continue;
        }
        if (!entry.contains("attachments") || !entry["attachments"].is_array()) continue;
        const auto parsed = CharacterAppearance::fromJson(
            nlohmann::json{{"attachments", entry["attachments"]}});
        if (parsed.attachments.empty()) continue;
        part.attachments = parsed.attachments;
        if (!templates_.emplace(part.id, std::move(part)).second) {
            LOG_WARN("CharacterPartRegistry", "Duplicate character part '{}' ignored", part.id);
            continue;
        }
        ++loaded;
    }
    return loaded;
}

void CharacterPartRegistry::ensureLoaded() {
    if (loadAttempted_ || !templates_.empty()) return;
    loadAttempted_ = true;
    const int loaded = loadFromFile("resources/character_parts.json");
    LOG_INFO("CharacterPartRegistry", "Loaded {} reusable character part templates", loaded);
}

void CharacterPartRegistry::clear() {
    templates_.clear();
    loadAttempted_ = false;
}

const CharacterPartRegistry::PartTemplate* CharacterPartRegistry::get(
        const std::string& id) const {
    const auto it = templates_.find(id);
    return it == templates_.end() ? nullptr : &it->second;
}

int CharacterPartRegistry::applyReferences(const nlohmann::json& definition,
                                           CharacterAppearance& appearance) const {
    if (!definition.is_object() || !definition.contains("partRefs") ||
        !definition["partRefs"].is_array()) return 0;
    int applied = 0;
    size_t references = 0;
    for (const auto& ref : definition["partRefs"]) {
        if (++references > kMaxPartReferences) break;
        std::string id;
        if (ref.is_string()) id = ref.get<std::string>();
        else if (ref.is_object() && ref.value("enabled", true))
            id = ref.value("id", ref.value("template", ""));
        if (id.empty()) continue;
        const PartTemplate* part = get(id);
        if (!part) {
            LOG_WARN("CharacterPartRegistry", "Unknown character part reference '{}'", id);
            continue;
        }
        for (auto attachment : part->attachments) {
            if (appearance.attachments.size() >= kMaxAppearanceAttachments) break;
            if (ref.is_object()) applyInstanceMaterials(ref, attachment);
            appearance.attachments.push_back(std::move(attachment));
        }
        ++applied;
    }
    return applied;
}

} // namespace Phyxel::Scene
