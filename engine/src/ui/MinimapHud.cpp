#include "ui/MinimapHud.h"

#include "core/HealthComponent.h"
#include "core/LocationRegistry.h"
#include "core/NPCManager.h"
#include "scene/NPCEntity.h"
#include "ui/HudDataContext.h"

#include <memory>

namespace Phyxel {
namespace UI {

void registerMinimapHud(HudDataContext& hud, MinimapSources sources) {
    auto src = std::make_shared<MinimapSources>(std::move(sources));
    hud.setList("minimap.player", [src]() {
        std::vector<HudRecord> rows;
        glm::vec3 p(0.0f);
        float heading = 0.0f;
        if (!src->player || !src->player(p, heading)) return rows;
        HudRecord r;
        r.floats["x"] = p.x;
        r.floats["z"] = p.z;
        r.floats["heading"] = heading;
        rows.push_back(std::move(r));
        return rows;
    });
    hud.setList("minimap.markers", [src]() {
        std::vector<HudRecord> rows;
        glm::vec3 me(0.0f);
        float heading = 0.0f;
        if (!src->player || !src->player(me, heading)) return rows;
        const float range2 = src->range * src->range;
        auto near = [&](const glm::vec3& p) {
            const float dx = p.x - me.x, dz = p.z - me.z;
            return dx * dx + dz * dz <= range2;
        };
        if (Core::NPCManager* npcs = src->npcs ? src->npcs() : nullptr) {
            npcs->forEachNPC([&](Scene::NPCEntity& n) {
                const auto* hc = n.getHealthComponent();
                if (hc && !hc->isAlive()) return;   // the dead leave the map
                const glm::vec3 p = n.getPosition();
                if (!near(p)) return;
                HudRecord r;
                r.floats["x"] = p.x;
                r.floats["z"] = p.z;
                r.texts["kind"] = n.isHostile() ? "hostile" : "npc";
                r.texts["label"] = n.getName();
                rows.push_back(std::move(r));
            });
        }
        if (Core::LocationRegistry* locs = src->locations ? src->locations() : nullptr) {
            for (const auto& [id, loc] : locs->getAllLocations()) {
                if (!near(loc.position)) continue;
                HudRecord r;
                r.floats["x"] = loc.position.x;
                r.floats["z"] = loc.position.z;
                r.texts["kind"] = "poi";
                r.texts["label"] = loc.name.empty() ? id : loc.name;
                rows.push_back(std::move(r));
            }
        }
        return rows;
    });
}

} // namespace UI
} // namespace Phyxel
