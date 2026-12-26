#include "core/MaterialVariant.h"
#include "core/MaterialRegistry.h"
#include "utils/Logger.h"
#include <nlohmann/json.hpp>
#include <fstream>
#include <algorithm>
#include <cassert>

namespace Phyxel {
namespace Core {

using json = nlohmann::json;

MaterialRegistry& MaterialRegistry::instance() {
    static MaterialRegistry inst;
    return inst;
}

// ---- JSON Loading ----

static MaterialPhysics parsePhysics(const json& j) {
    MaterialPhysics p;
    if (j.contains("mass"))                 p.mass = j["mass"].get<float>();
    if (j.contains("friction"))             p.friction = j["friction"].get<float>();
    if (j.contains("restitution"))          p.restitution = j["restitution"].get<float>();
    if (j.contains("linearDamping"))        p.linearDamping = j["linearDamping"].get<float>();
    if (j.contains("angularDamping"))       p.angularDamping = j["angularDamping"].get<float>();
    if (j.contains("breakForceMultiplier")) p.breakForceMultiplier = j["breakForceMultiplier"].get<float>();
    if (j.contains("bondStrength"))         p.bondStrength = j["bondStrength"].get<float>();
    if (j.contains("angularVelocityScale")) p.angularVelocityScale = j["angularVelocityScale"].get<float>();
    if (j.contains("buoyancy"))             p.buoyancy = j["buoyancy"].get<float>();
    if (j.contains("metallic"))             p.metallic = j["metallic"].get<float>();
    if (j.contains("roughness"))            p.roughness = j["roughness"].get<float>();
    if (j.contains("colorTint")) {
        auto& ct = j["colorTint"];
        p.colorTint = glm::vec3(ct[0].get<float>(), ct[1].get<float>(), ct[2].get<float>());
    }
    return p;
}

static json serializePhysics(const MaterialPhysics& p) {
    return json{
        {"mass", p.mass},
        {"friction", p.friction},
        {"restitution", p.restitution},
        {"linearDamping", p.linearDamping},
        {"angularDamping", p.angularDamping},
        {"breakForceMultiplier", p.breakForceMultiplier},
        {"bondStrength", p.bondStrength},
        {"angularVelocityScale", p.angularVelocityScale},
        {"buoyancy", p.buoyancy},
        {"colorTint", {p.colorTint.x, p.colorTint.y, p.colorTint.z}},
        {"metallic", p.metallic},
        {"roughness", p.roughness}
    };
}

// Destruction "break" block (docs/DestructionSystemV2.md §5.A). Optional per material;
// its presence sets hasProfile so DamageSystem::responseFor uses these values instead of
// its bondStrength-derived fallback.
static MaterialBreak parseBreak(const json& j) {
    MaterialBreak b;
    b.hasProfile = true;
    if (j.contains("toughness"))  b.toughness  = j["toughness"].get<float>();
    if (j.contains("brittleS1"))  b.brittleS1  = j["brittleS1"].get<float>();
    if (j.contains("brittleS2"))  b.brittleS2  = j["brittleS2"].get<float>();
    if (j.contains("absorption")) b.absorption = j["absorption"].get<float>();
    return b;
}

static json serializeBreak(const MaterialBreak& b) {
    return json{
        {"toughness", b.toughness},
        {"brittleS1", b.brittleS1},
        {"brittleS2", b.brittleS2},
        {"absorption", b.absorption}
    };
}

static MaterialTextures parseTextures(const json& j) {
    MaterialTextures t;
    t.faceFiles[0] = j.value("side_n", "");
    t.faceFiles[1] = j.value("side_s", "");
    t.faceFiles[2] = j.value("side_e", "");
    t.faceFiles[3] = j.value("side_w", "");
    t.faceFiles[4] = j.value("top", "");
    t.faceFiles[5] = j.value("bottom", "");
    return t;
}

static json serializeTextures(const MaterialTextures& t) {
    return json{
        {"side_n", t.faceFiles[0]},
        {"side_s", t.faceFiles[1]},
        {"side_e", t.faceFiles[2]},
        {"side_w", t.faceFiles[3]},
        {"top", t.faceFiles[4]},
        {"bottom", t.faceFiles[5]}
    };
}

static bool parseMaterialDef(const json& matJson, MaterialDef& def);   // one entry; false = skip it

bool MaterialRegistry::loadFromJson(const std::string& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        LOG_ERROR_FMT("MaterialRegistry", "Failed to open materials file: " << path);
        return false;
    }

    json root;
    try {
        file >> root;
    } catch (const json::parse_error& e) {
        LOG_ERROR_FMT("MaterialRegistry", "JSON parse error in " << path << ": " << e.what());
        return false;
    }

    materials_.clear();
    nameToID_.clear();

    if (!root.contains("materials") || !root["materials"].is_array()) {
        LOG_ERROR("MaterialRegistry", "materials.json missing 'materials' array");
        return false;
    }

    for (const auto& matJson : root["materials"]) {
        MaterialDef def;
        if (!parseMaterialDef(matJson, def)) continue;
        materials_.push_back(std::move(def));
    }

    // Assign IDs and build lookup structures
    assignAtlasIndices();
    rebuildLookupCache();

    LOG_INFO_FMT("MaterialRegistry", "Loaded " << materials_.size()
                 << " materials (" << getTextureCount() << " texture slots) from " << path);

    notifyChanged();
    return true;
}

static bool parseMaterialDef(const json& matJson, MaterialDef& def) {
    {
        def.name = matJson.value("name", "");
        def.description = matJson.value("description", "");
        def.category = matJson.value("category", "material");
        def.emissive  = matJson.value("emissive", false);
        def.varied    = matJson.value("varied", false);
        def.alpha     = matJson.value("alpha", 1.0f);
        {
            const std::string src = matJson.value("alphaSource", std::string("texture"));
            if (src != "texture" && src != "material")
                LOG_WARN("MaterialRegistry", "Material '{}': alphaSource '{}' is not \"texture\" or \"material\"; using \"texture\"",
                         def.name, src);
            def.alphaFromMaterial = src == "material";
        }
        def.isMirror  = matJson.value("isMirror", false);
        def.billboarded = matJson.value("billboarded", false);
        def.resolution = matJson.value("resolution", 512);
        def.emissiveStrength = matJson.value("emissiveStrength", 0.0f);
        if (matJson.contains("emissiveBrightness")) {
            const auto& eb = matJson["emissiveBrightness"];
            if (!eb.is_number()) {
                LOG_WARN("MaterialRegistry", "Material '{}': emissiveBrightness must be a number; using 1", def.name);
            } else {
                const float v = eb.get<float>();
                def.emissiveBrightness = v < 0.01f ? 0.01f : (v > 64.0f ? 64.0f : v);
                if (v != def.emissiveBrightness)
                    LOG_WARN("MaterialRegistry", "Material '{}': emissiveBrightness {} clamped to {}", def.name, v,
                             def.emissiveBrightness);
                if (!def.emissive)
                    LOG_WARN("MaterialRegistry", "Material '{}': emissiveBrightness has no effect without \"emissive\": true",
                             def.name);
            }
        }
        def.emissiveThreshold = matJson.value("emissiveThreshold", 0.55f);
        if (matJson.contains("emissiveLight")) {
            const auto& el = matJson["emissiveLight"];
            if (!el.is_object()) {
                LOG_WARN("MaterialRegistry", "Material '{}': emissiveLight must be an object; ignored", def.name);
            } else {
                for (auto it = el.begin(); it != el.end(); ++it)
                    if (it.key() != "enabled" && it.key() != "radiusScale" && it.key() != "maxRadius" &&
                        it.key() != "castShadows")
                        LOG_WARN("MaterialRegistry", "Material '{}': emissiveLight key '{}' is not supported "
                                 "(enabled, radiusScale, maxRadius, castShadows); ignored", def.name, it.key());
                auto num = [&](const char* k, float dflt, float lo) {
                    if (!el.contains(k)) return dflt;
                    if (!el[k].is_number() || el[k].get<float>() < lo) {
                        LOG_WARN("MaterialRegistry", "Material '{}': emissiveLight.{} must be a number >= {}; using {}",
                                 def.name, k, lo, dflt);
                        return dflt;
                    }
                    return el[k].get<float>();
                };
                auto flag = [&](const char* k, bool dflt) {
                    if (!el.contains(k)) return dflt;
                    if (!el[k].is_boolean()) {
                        LOG_WARN("MaterialRegistry", "Material '{}': emissiveLight.{} must be true/false; using {}",
                                 def.name, k, dflt);
                        return dflt;
                    }
                    return el[k].get<bool>();
                };
                def.emitsLight = flag("enabled", true);
                def.lightRadiusScale = num("radiusScale", 1.0f, 0.0f);
                def.lightMaxRadius = num("maxRadius", 0.0f, 0.0f);
                def.lightCastsShadows = flag("castShadows", true);
            }
        }
        def.flora = matJson.value("flora", std::string());
        def.textureOf = matJson.value("textureOf", std::string());
        def.floraGlow = matJson.value("floraGlow", false);

        if (def.name.empty()) {
            LOG_WARN("MaterialRegistry", "Skipping material with empty name");
            return false;
        }

        if (matJson.contains("physics")) {
            def.physics = parsePhysics(matJson["physics"]);
        }

        if (matJson.contains("break")) {
            def.breakProfile = parseBreak(matJson["break"]);
        }

        if (matJson.contains("textures")) {
            def.textures = parseTextures(matJson["textures"]);
        }
    }
    return true;
}

int MaterialRegistry::mergeFromJson(const std::string& path) {
    std::ifstream file(path);
    if (!file.is_open()) {
        LOG_ERROR_FMT("MaterialRegistry", "Failed to open materials file: " << path);
        return -1;
    }
    json root;
    try {
        file >> root;
    } catch (const json::parse_error& e) {
        LOG_ERROR_FMT("MaterialRegistry", "JSON parse error in " << path << ": " << e.what());
        return -1;
    }
    if (!root.contains("materials") || !root["materials"].is_array()) {
        LOG_ERROR_FMT("MaterialRegistry", path << " missing 'materials' array");
        return -1;
    }
    int added = 0, replaced = 0, refused = 0;
    for (const auto& matJson : root["materials"]) {
        MaterialDef def;
        if (!parseMaterialDef(matJson, def)) continue;
        auto it = nameToID_.find(def.name);
        if (it != nameToID_.end()) {   // same name: the project's definition wins, at the same ID
            materials_[it->second] = std::move(def);
            ++replaced;
        } else if (static_cast<int>(materials_.size()) < MAX_MATERIALS) {
            nameToID_[def.name] = static_cast<int>(materials_.size());
            materials_.push_back(std::move(def));
            ++added;
        } else {
            ++refused;
        }
    }
    if (refused > 0)
        LOG_ERROR_FMT("MaterialRegistry", "Merge " << path << ": " << refused
                      << " materials refused (registry full at " << MAX_MATERIALS << ")");
    assignAtlasIndices();
    rebuildLookupCache();
    LOG_INFO_FMT("MaterialRegistry", "Merged " << path << ": " << added << " added, " << replaced
                 << " replaced (" << materials_.size() << " materials total)");
    notifyChanged();
    return added + replaced;
}

bool MaterialRegistry::saveToJson(const std::string& path) const {
    json root;
    root["version"] = 1;
    root["atlas"] = json{
        {"textureSize", 18},
        {"padding", 1},
        {"texturesPerRow", 6}
    };

    json materialsArray = json::array();
    for (const auto& mat : materials_) {
        json matJson;
        matJson["name"] = mat.name;
        matJson["description"] = mat.description;
        matJson["category"] = mat.category;
        if (mat.emissive) matJson["emissive"] = true;
        if (mat.varied) matJson["varied"] = true;
        if (mat.billboarded) matJson["billboarded"] = true;
        if (mat.alpha < 1.0f) matJson["alpha"] = mat.alpha;   // was never written: a save turned glass opaque
        if (mat.alphaFromMaterial) matJson["alphaSource"] = "material";
        if (mat.emissiveBrightness != 1.0f) matJson["emissiveBrightness"] = mat.emissiveBrightness;
        if (mat.isMirror) matJson["isMirror"] = true;
        if (mat.emissiveStrength > 0.0f) {
            matJson["emissiveStrength"] = mat.emissiveStrength;
            matJson["emissiveThreshold"] = mat.emissiveThreshold;
        }
        if (!mat.emitsLight || mat.lightRadiusScale != 1.0f || mat.lightMaxRadius > 0.0f || !mat.lightCastsShadows) {
            nlohmann::json el = nlohmann::json::object();
            if (!mat.emitsLight) el["enabled"] = false;
            if (mat.lightRadiusScale != 1.0f) el["radiusScale"] = mat.lightRadiusScale;
            if (mat.lightMaxRadius > 0.0f) el["maxRadius"] = mat.lightMaxRadius;
            if (!mat.lightCastsShadows) el["castShadows"] = false;
            matJson["emissiveLight"] = el;
        }
        if (mat.resolution != 512) matJson["resolution"] = mat.resolution;
        if (!mat.flora.empty()) matJson["flora"] = mat.flora;
        if (!mat.textureOf.empty()) matJson["textureOf"] = mat.textureOf;
        if (mat.floraGlow) matJson["floraGlow"] = true;
        // Always serialize physics: LOAD reads a "physics" block for ANY material (loadFromJson only
        // checks matJson.contains("physics"), not the category), so SAVE must be symmetric — the old
        // `if (hasPhysics())` [category=="material"] gate silently dropped the physics of non-"material"
        // materials (e.g. the vox_palette entries have mass 1.5), breaking the save/reload roundtrip.
        // hasPhysics() is left untouched (the editor uses it as a category predicate, not a save flag).
        matJson["physics"] = serializePhysics(mat.physics);
        // Symmetric with LOAD: only materials that HAD a "break" block get one back
        // (absence = DamageSystem fallback), so a save/reload round-trips without
        // sprinkling a break profile onto all 101 materials.
        if (mat.breakProfile.hasProfile) {
            matJson["break"] = serializeBreak(mat.breakProfile);
        }
        matJson["textures"] = serializeTextures(mat.textures);
        materialsArray.push_back(std::move(matJson));
    }
    root["materials"] = materialsArray;

    std::ofstream file(path);
    if (!file.is_open()) {
        LOG_ERROR_FMT("MaterialRegistry", "Failed to write materials file: " << path);
        return false;
    }
    file << root.dump(2);
    return true;
}

// ---- Atlas Index Assignment ----

void MaterialRegistry::assignAtlasIndices() {
    // Mixed-resolution split: each material's 6 faces get consecutive LAYER indices within
    // its resolution class's array. The class is encoded in bit 15 of the texture index
    // (RES_CLASS_BIT); bits 0..14 are the within-class layer. Materials keep JSON order
    // within each class, so the per-class array layout is stable.
    uint16_t next[2] = {0, 0};  // [0] = next 512 layer, [1] = next 1024 layer
    for (int i = 0; i < static_cast<int>(materials_.size()); i++) {
        materials_[i].materialID = i;
        if (!materials_[i].textureOf.empty()) continue;   // an alias: takes its target's layers below
        const int cls = materials_[i].resClass();
        const uint16_t classBit = (cls == 1) ? RES_CLASS_BIT : 0;
        const uint16_t base = next[cls];
        for (int face = 0; face < 6; face++) {
            materials_[i].atlasIndices[face] = static_cast<uint16_t>(classBit | (base + face));
        }
        next[cls] = static_cast<uint16_t>(next[cls] + 6);
    }
    textureCount512_  = next[0];
    textureCount1024_ = next[1];
    // docs/TreeSystemPlan.md 2b: `textureOf` aliases reuse the target's layers (a twig is drawn with its bark)
    for (auto& m : materials_) {
        if (m.textureOf.empty()) continue;
        const MaterialDef* target = nullptr;
        for (const auto& c : materials_)
            if (c.name == m.textureOf && c.textureOf.empty()) target = &c;
        if (!target) {
            LOG_ERROR("MaterialRegistry", "material '" + m.name + "': textureOf '" + m.textureOf +
                                          "' is not a material with its own textures");
            for (int face = 0; face < 6; face++) m.atlasIndices[face] = INVALID_TEXTURE_INDEX;
            continue;
        }
        m.atlasIndices = target->atlasIndices;
        m.resolution = target->resolution;
    }
}

void MaterialRegistry::rebuildLookupCache() {
    nameToID_.clear();
    memset(faceIndexCache_, 0xFF, sizeof(faceIndexCache_)); // Fill with INVALID_TEXTURE_INDEX (0xFFFF)

    defaultMaterialID_ = -1;
    hoverMaterialID_ = -1;
    grassdirtMaterialID_ = -1;
    placeholderIndex_ = 0; // Will be overwritten if placeholder exists

    for (const auto& mat : materials_) {
        nameToID_[mat.name] = mat.materialID;

        for (int face = 0; face < 6; face++) {
            faceIndexCache_[mat.materialID][face] = mat.atlasIndices[face];
        }

        if (mat.name == "Default")     defaultMaterialID_ = mat.materialID;
        if (mat.name == "hover")       hoverMaterialID_ = mat.materialID;
        if (mat.name == "grassdirt" || mat.name == "Grass") grassdirtMaterialID_ = mat.materialID;
        if (mat.name == "placeholder") placeholderIndex_ = mat.atlasIndices[5]; // bottom face
    }
}

// ---- Lookups ----

int MaterialRegistry::getMaterialID(const std::string& name) const {
    auto it = nameToID_.find(name);
    if (it != nameToID_.end()) return it->second;
    if (const MaterialDef* base = variantBase(name)) return base->materialID;   // core/MaterialVariant.h
    return defaultMaterialID_; // Fallback to Default, matching old behavior
}

uint16_t MaterialRegistry::getTextureIndex(const std::string& materialName, int faceID) const {
    if (faceID < 0 || faceID >= 6) return placeholderIndex_;
    int matID = getMaterialID(materialName);
    if (matID < 0) return placeholderIndex_;
    return faceIndexCache_[matID][faceID];
}

uint16_t MaterialRegistry::getTextureIndex(int materialID, int faceID) const {
    if (materialID < 0 || materialID >= static_cast<int>(materials_.size())) return placeholderIndex_;
    if (faceID < 0 || faceID >= 6) return placeholderIndex_;
    return faceIndexCache_[materialID][faceID];
}

const MaterialDef* MaterialRegistry::getMaterial(const std::string& name) const {
    auto it = nameToID_.find(name);
    if (it == nameToID_.end()) return variantBase(name);
    return &materials_[it->second];
}

// core/MaterialVariant.h: "<base>#<modifiers>" is its base material. Pure lookup (no registration), so it is safe on
// the streaming workers that resolve saved palettes. A malformed variant is unknown (nullptr).
const MaterialDef* MaterialRegistry::variantBase(const std::string& name) const {
    if (name.find('#') == std::string::npos) return nullptr;
    const MaterialVariant v = parseMaterialVariant(name);
    if (!v.error.empty()) return nullptr;
    auto it = nameToID_.find(v.base);
    return it == nameToID_.end() ? nullptr : &materials_[it->second];
}

const MaterialDef* MaterialRegistry::getMaterial(int materialID) const {
    if (materialID < 0 || materialID >= static_cast<int>(materials_.size())) return nullptr;
    return &materials_[materialID];
}

std::vector<std::string> MaterialRegistry::getAllMaterialNames() const {
    std::vector<std::string> names;
    names.reserve(materials_.size());
    for (const auto& mat : materials_) {
        names.push_back(mat.name);
    }
    return names;
}

bool MaterialRegistry::hasMaterial(const std::string& name) const {
    return nameToID_.find(name) != nameToID_.end() || variantBase(name) != nullptr;
}

// ---- Runtime Mutation ----

int MaterialRegistry::addMaterial(const MaterialDef& def) {
    if (def.name.empty() || hasMaterial(def.name) || def.name.find('#') != std::string::npos) {
        LOG_WARN_FMT("MaterialRegistry", "Cannot add material: empty name or already exists: " << def.name);
        return -1;
    }
    if (static_cast<int>(materials_.size()) >= MAX_MATERIALS) {
        LOG_ERROR("MaterialRegistry", "Maximum material count reached");
        return -1;
    }

    MaterialDef newDef = def;
    newDef.materialID = static_cast<int>(materials_.size());
    if (newDef.textureOf.empty()) {   // its own six layers, next in its class (counted: getTextureCount stays exact)
        const int cls = newDef.resClass();
        int& next = cls == 1 ? textureCount1024_ : textureCount512_;
        for (int face = 0; face < 6; face++)
            newDef.atlasIndices[face] = static_cast<uint16_t>((cls == 1 ? RES_CLASS_BIT : 0) | (next + face));
        next += 6;
    }
    if (!newDef.textureOf.empty()) {   // docs/TreeSystemPlan.md 2b: an alias draws its target's layers
        const MaterialDef* target = nullptr;
        for (const auto& c : materials_)
            if (c.name == newDef.textureOf && c.textureOf.empty()) target = &c;
        if (target) {
            newDef.atlasIndices = target->atlasIndices;
            newDef.resolution = target->resolution;
        } else {
            LOG_ERROR("MaterialRegistry", "material '" + newDef.name + "': textureOf '" + newDef.textureOf +
                                          "' is not a material with its own textures");
            for (int face = 0; face < 6; face++) newDef.atlasIndices[face] = INVALID_TEXTURE_INDEX;
        }
    }

    materials_.push_back(std::move(newDef));
    rebuildLookupCache();
    notifyChanged();

    LOG_INFO_FMT("MaterialRegistry", "Added material '" << def.name << "' (ID " << materials_.back().materialID << ")");
    return materials_.back().materialID;
}

bool MaterialRegistry::removeMaterial(const std::string& name) {
    auto it = nameToID_.find(name);
    if (it == nameToID_.end()) return false;

    // Don't allow removing system materials
    if (materials_[it->second].category == "system") {
        LOG_WARN_FMT("MaterialRegistry", "Cannot remove system material: " << name);
        return false;
    }

    int removedID = it->second;
    materials_.erase(materials_.begin() + removedID);

    // Reassign IDs and rebuild
    assignAtlasIndices();
    rebuildLookupCache();
    notifyChanged();

    LOG_INFO_FMT("MaterialRegistry", "Removed material '" << name << "'");
    return true;
}

// ---- Convenience Accessors ----

uint16_t MaterialRegistry::getHoverTextureIndex(int faceID) const {
    if (hoverMaterialID_ < 0 || faceID < 0 || faceID >= 6) return placeholderIndex_;
    return faceIndexCache_[hoverMaterialID_][faceID];
}

uint16_t MaterialRegistry::getGrassdirtTextureIndex(int faceID) const {
    if (grassdirtMaterialID_ < 0 || faceID < 0 || faceID >= 6) return placeholderIndex_;
    return faceIndexCache_[grassdirtMaterialID_][faceID];
}

const MaterialPhysics& MaterialRegistry::getPhysics(const std::string& name) const {
    static const MaterialPhysics defaultPhysics;
    auto it = nameToID_.find(name);
    if (it == nameToID_.end()) return defaultPhysics;
    return materials_[it->second].physics;
}

void MaterialRegistry::notifyChanged() {
    for (auto& cb : changeCallbacks_) {
        if (cb) cb();
    }
}

} // namespace Core
} // namespace Phyxel
