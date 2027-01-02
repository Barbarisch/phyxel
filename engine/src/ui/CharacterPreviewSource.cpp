#include "ui/CharacterPreviewSource.h"

#include "core/AssetManager.h"
#include "core/KinematicVoxelManager.h"
#include "core/MaterialRegistry.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/CharacterRigPath.h"
#include "stb_image.h"   // implementation lives in VulkanDevice.cpp

#include <glm/gtc/matrix_transform.hpp>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>

namespace Phyxel {
namespace UI {

glm::vec3 previewMaterialColor(const std::string& materialName) {
    static std::mutex m;
    static std::map<std::string, glm::vec3> cache;
    std::lock_guard<std::mutex> lk(m);
    auto it = cache.find(materialName);
    if (it != cache.end()) return it->second;
    glm::vec3 colour(0.75f);
    const auto& reg = Core::MaterialRegistry::instance();
    const Core::MaterialDef* def = reg.getMaterial(materialName);
    if (def) {
        const Core::MaterialDef* texDef = def;
        if (!def->textureOf.empty()) if (const auto* t = reg.getMaterial(def->textureOf)) texDef = t;
        std::string file;
        for (const auto& f : texDef->textures.faceFiles) if (!f.empty()) { file = f; break; }
        if (!file.empty()) {
            namespace fs = std::filesystem;
            std::vector<std::string> tries;
            const std::string proj = Core::AssetManager::instance().projectResourcesDir();
            if (!proj.empty()) tries.push_back((fs::path(proj) / "textures" / "source" / file).string());
            tries.push_back("resources/textures/source/" + file);
            for (const auto& path : tries) {
                int w = 0, h = 0, n = 0;
                unsigned char* px = stbi_load(path.c_str(), &w, &h, &n, 4);
                if (!px) continue;
                double r = 0, g = 0, b = 0, cnt = 0;
                const int step = std::max(1, (w * h) / 4096);
                for (int i = 0; i < w * h; i += step) {
                    if (px[i * 4 + 3] < 16) continue;
                    r += px[i * 4]; g += px[i * 4 + 1]; b += px[i * 4 + 2]; cnt += 1;
                }
                stbi_image_free(px);
                if (cnt > 0) colour = glm::vec3(float(r / cnt), float(g / cnt), float(b / cnt)) / 255.0f;
                break;
            }
        }
    }
    cache[materialName] = colour;
    return colour;
}

PreviewSource previewSourceFor(const Scene::AnimatedVoxelCharacter& actor, const Core::KinematicVoxelManager* kinematic) {
    PreviewSource src;
    src.anim = Scene::loadedRigPath(&actor);
    src.clip = actor.getCurrentClipName();
    if (!kinematic) return src;
    const void* holder = static_cast<const void*>(static_cast<const Scene::RagdollCharacter*>(&actor));
    const auto& bones = actor.getSkeleton().bones;
    for (const auto& [id, obj] : kinematic->getObjects()) {
        if (obj.attachedTo != holder || obj.voxels.empty()) continue;
        const glm::mat4& item = obj.currentTransform;
        const glm::vec3 origin(item[3]);
        int best = -1;
        float bestD = std::numeric_limits<float>::max();
        glm::vec3 bestPos(0.0f);
        glm::quat bestRot(1.0f, 0.0f, 0.0f, 0.0f);
        for (size_t b = 0; b < bones.size(); ++b) {
            glm::vec3 pos; glm::quat rot;
            if (!actor.getBoneWorldTransform(bones[b].name, pos, rot)) continue;
            const float d = glm::length(pos - origin);
            if (d < bestD) { bestD = d; best = (int)b; bestPos = pos; bestRot = rot; }
        }
        if (best < 0) continue;
        PreviewAttachment att;
        att.bone = best;
        const glm::mat4 boneWorld = glm::translate(glm::mat4(1.0f), bestPos) * glm::mat4_cast(bestRot);
        att.itemInBone = glm::inverse(boneWorld) * item;
        att.boxes.reserve(obj.voxels.size());
        for (const auto& v : obj.voxels) {
            glm::vec3 c = previewMaterialColor(v.materialName);
            if (v.tint != 0xFFFFFFu)
                c *= glm::vec3(((v.tint >> 16) & 0xFF) / 255.0f, ((v.tint >> 8) & 0xFF) / 255.0f, (v.tint & 0xFF) / 255.0f);
            att.boxes.push_back({v.localPos, v.scale, c});
        }
        src.attachments.push_back(std::move(att));
    }
    return src;
}

}  // namespace UI
}  // namespace Phyxel
