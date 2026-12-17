#include "core/MaterialVariant.h"
#include "core/voxfound/Collides.h"

#include <algorithm>
#include <cstdlib>

#include "core/MaterialRegistry.h"

namespace Phyxel::Core::VoxFound {

std::vector<uint8_t> collidesTable(const std::vector<std::string>& palette) {
    std::vector<uint8_t> t(std::max<size_t>(palette.size(), 1), 0);
    // Negative control (the MATSIM_GPU_STUB pattern): PHYXEL_FLORA_PASSABLE_STUB=1 makes every non-air id collide --
    // today's rule -- so Rig F's passable lanes must FAIL under it (proof the rig can see a broken predicate).
    static const bool kStub = std::getenv("PHYXEL_FLORA_PASSABLE_STUB") != nullptr;
    if (kStub) {
        for (size_t i = 1; i < palette.size(); ++i) t[i] = 1;
        return t;
    }
    auto& reg = MaterialRegistry::instance();
    for (size_t i = 1; i < palette.size(); ++i) {
        const MaterialDef* md = palette[i].empty() ? nullptr : reg.getMaterial(palette[i]);
        const bool renderOnly = md && parseMaterialVariant(palette[i]).noCollide;   // core/MaterialVariant.h
        t[i] = (md && (md->passable() || renderOnly)) ? 0 : 1;   // unknown names collide (the safe answer)
    }
    return t;
}

std::string floraOf(const std::string& name) {
    const MaterialDef* md = name.empty() ? nullptr : MaterialRegistry::instance().getMaterial(name);
    return md ? md->flora : std::string();
}

bool isFlora(const std::string& name) { return !floraOf(name).empty(); }

bool isFloraWood(const std::string& name) {
    const std::string f = floraOf(name);
    return f == "wood" || f == "twig";
}

bool isFloraLeaf(const std::string& name) { return floraOf(name) == "leaf"; }

bool isTreeMatter(const std::string& name) {
    const std::string f = floraOf(name);
    return f == "wood" || f == "twig" || f == "leaf";
}

bool isPassable(const std::string& name) {
    const MaterialDef* md = name.empty() ? nullptr : MaterialRegistry::instance().getMaterial(name);
    return md && md->passable();
}

std::vector<uint8_t> floraTable(const std::vector<std::string>& palette, bool (*pred)(const std::string&)) {
    std::vector<uint8_t> t(std::max<size_t>(palette.size(), 1), 0);
    for (size_t i = 1; i < palette.size(); ++i) t[i] = pred(palette[i]) ? 1 : 0;
    return t;
}

}  // namespace Phyxel::Core::VoxFound
