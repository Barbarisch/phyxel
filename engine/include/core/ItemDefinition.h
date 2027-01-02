#pragma once

#include <algorithm>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

namespace Phyxel {
namespace Core {

// ============================================================================
// Item type categories
// ============================================================================
enum class ItemType {
    Material,       // Raw material (Stone, Wood, Metal, etc.)
    Tool,           // Tool for interacting with the world
    Weapon,         // Weapon for combat
    Consumable,     // Consumed on use (food, potions)
    Quest,          // Quest item (non-stackable, non-removable)
    Equippable      // Wearable equipment (armor, accessories)
};

// ============================================================================
// Tool sub-types (for Tool and Weapon items)
// ============================================================================
enum class ToolType {
    None,
    Pickaxe,
    Axe,
    Sword,
    Hoe,
    Shovel
};

// ============================================================================
// Equipment slots
// ============================================================================
enum class EquipSlot {
    None,
    MainHand,
    OffHand,
    Head,
    Chest,
    Legs,
    Feet
};

// ============================================================================
// ItemEffectDef — a declarative effect on an item (particles and/or light),
// active in BOTH item states (world prop and held-in-hand) unless filtered.
// ============================================================================
// Authored per-item in items.json under "effects": [...]. Examples:
//   torch flame:      vfx + light, no condition (always on)
//   enchanted blade:  blue aura vfx + light, when {"nearby": {"radius": 8}}
// anchor is template-local (the held/prop transform already carries scale).
struct ItemEffectDef {
    std::string id;                     // unique within the item
    glm::vec3 anchor{0.5f, 0.5f, 0.5f}; // template-local emit point

    // -- particle bursts (VfxSystem::spawnBurst on a rate timer) --
    bool  hasVfx = false;
    glm::vec3 vfxColor{1.0f, 0.55f, 0.15f};
    float vfxRate      = 8.0f;   // bursts per second
    int   vfxCount     = 3;      // particles per burst
    float vfxSize      = 0.05f;
    float vfxSpeed     = 0.5f;
    float vfxUpBias    = 1.0f;   // 1 = straight up (flame), 0 = sphere
    float vfxGravity   = 0.5f;   // positive = buoyant rise (flame); negative = fall
    float vfxLifetime  = 0.5f;
    float vfxIntensity = 2.5f;   // emissive boost
    glm::vec3 vfxJitter{0.05f, 0.02f, 0.05f};

    // -- point light --
    bool  hasLight = false;
    glm::vec3 lightColor{1.0f, 0.8f, 0.5f};
    float lightIntensity = 2.0f;
    float lightRadius    = 8.0f;

    // -- condition ("when"); all absent = always active --
    // state: 0 = any, 1 = held only, 2 = prop only
    int   whenState = 0;
    bool  hasNearby = false;     // active only when a matching entity is near
    std::string nearbyName;      // substring match on entity id/name ("" = any)
    std::string nearbyType = "npc"; // entity type tag for the registry query
    float nearbyRadius = 8.0f;

    nlohmann::json toJson() const {
        nlohmann::json j;
        j["id"] = id;
        j["anchor"] = {anchor.x, anchor.y, anchor.z};
        if (hasVfx) {
            j["vfx"] = {
                {"color", {vfxColor.r, vfxColor.g, vfxColor.b}},
                {"rate", vfxRate}, {"count", vfxCount}, {"size", vfxSize},
                {"speed", vfxSpeed}, {"upBias", vfxUpBias}, {"gravity", vfxGravity},
                {"lifetime", vfxLifetime}, {"intensity", vfxIntensity},
                {"posJitter", {vfxJitter.x, vfxJitter.y, vfxJitter.z}},
            };
        }
        if (hasLight) {
            j["light"] = {
                {"color", {lightColor.r, lightColor.g, lightColor.b}},
                {"intensity", lightIntensity}, {"radius", lightRadius},
            };
        }
        nlohmann::json when = nlohmann::json::object();
        if (whenState == 1) when["state"] = "held";
        if (whenState == 2) when["state"] = "prop";
        if (hasNearby) {
            when["nearby"] = {{"radius", nearbyRadius}, {"type", nearbyType}};
            if (!nearbyName.empty()) when["nearby"]["name"] = nearbyName;
        }
        if (!when.empty()) j["when"] = when;
        return j;
    }

    static ItemEffectDef fromJson(const nlohmann::json& j) {
        ItemEffectDef e;
        e.id = j.value("id", "effect");
        auto vec3 = [](const nlohmann::json& src, const char* key, glm::vec3 def) {
            if (src.contains(key) && src[key].is_array() && src[key].size() == 3)
                return glm::vec3(src[key][0].get<float>(), src[key][1].get<float>(), src[key][2].get<float>());
            return def;
        };
        e.anchor = vec3(j, "anchor", e.anchor);
        if (j.contains("vfx")) {
            const auto& v = j["vfx"];
            e.hasVfx = true;
            e.vfxColor     = vec3(v, "color", e.vfxColor);
            e.vfxRate      = v.value("rate", e.vfxRate);
            e.vfxCount     = v.value("count", e.vfxCount);
            e.vfxSize      = v.value("size", e.vfxSize);
            e.vfxSpeed     = v.value("speed", e.vfxSpeed);
            e.vfxUpBias    = v.value("upBias", e.vfxUpBias);
            e.vfxGravity   = v.value("gravity", e.vfxGravity);
            e.vfxLifetime  = v.value("lifetime", e.vfxLifetime);
            e.vfxIntensity = v.value("intensity", e.vfxIntensity);
            e.vfxJitter    = vec3(v, "posJitter", e.vfxJitter);
        }
        if (j.contains("light")) {
            const auto& l = j["light"];
            e.hasLight = true;
            e.lightColor     = vec3(l, "color", e.lightColor);
            e.lightIntensity = l.value("intensity", e.lightIntensity);
            e.lightRadius    = l.value("radius", e.lightRadius);
        }
        if (j.contains("when")) {
            const auto& w = j["when"];
            std::string state = w.value("state", "any");
            e.whenState = (state == "held") ? 1 : (state == "prop") ? 2 : 0;
            if (w.contains("nearby")) {
                const auto& n = w["nearby"];
                e.hasNearby = true;
                e.nearbyRadius = n.value("radius", e.nearbyRadius);
                e.nearbyType = n.value("type", e.nearbyType);
                e.nearbyName = n.value("name", e.nearbyName);
            }
        }
        return e;
    }
};

// ============================================================================
// HeldItemInfo — how an item sits in a character's hand
// ============================================================================
// Authored per-item in items.json under "held". gripOffset/gripEulerDeg place
// the item's template origin relative to the grip bone (hand-tuned; world
// units / degrees, intrinsic XYZ). light turns the held item into a light
// source (torch): radius <= 0 means no light.
struct HeldItemInfo {
    std::string gripBone = "RightHand";  // short bone name; resolved with mixamorig: aliasing
    glm::vec3 gripOffset{0.0f};
    glm::vec3 gripEulerDeg{0.0f};
    float scale = 1.0f;                  // uniform scale applied to the held template

    // A3: optional SECOND grip point for two-handed carries, in the item's TEMPLATE frame
    // (units, same frame as the manifest's grip_point_units). Derived by
    // tools/items_second_grip.py from the grip point + shaft; never hand-typed. The runtime
    // IK-pins the off-hand to `itemTransform * secondGrip` when the grip class is two-handed.
    bool hasSecondGrip = false;
    glm::vec3 secondGrip{0.0f};
    // H1 (docs/HandAttachments.md): 0 = decide from the item's data, 1 or 2 = authored.
    // "secondGrip": "auto" asks for the derived point; secondGripDistance (m) tunes it.
    int hands = 0;
    bool secondGripAuto = false;
    float secondGripDistance = 0.0f;
    // How far (m) the other hand may miss the second grip and still count as holding it; 0 = 0.05 m.
    float secondGripTolerance = 0.0f;
    float contactTolerance() const { return secondGripTolerance > 0.0f ? secondGripTolerance : 0.05f; }
    // H2: how the item sits in the OFF hand. offGripBone "" = the rig's off hand (the other arm of
    // the grip bone); offGripOffset / offGripEulerDeg default to gripOffset / gripEulerDeg.
    std::string offGripBone;
    bool hasOffGripOffset = false;
    glm::vec3 offGripOffset{0.0f};
    bool hasOffGripEuler = false;
    glm::vec3 offGripEulerDeg{0.0f};
    glm::vec3 offOffset() const { return hasOffGripOffset ? offGripOffset : gripOffset; }
    glm::vec3 offEulerDeg() const { return hasOffGripEuler ? offGripEulerDeg : gripEulerDeg; }

    // Optional held light (torch, lantern)
    glm::vec3 lightColor{1.0f, 0.8f, 0.5f};
    float lightIntensity = 0.0f;         // 0 = no light
    float lightRadius = 0.0f;

    bool hasLight() const { return lightIntensity > 0.0f && lightRadius > 0.0f; }

    nlohmann::json toJson() const {
        nlohmann::json j;
        j["gripBone"] = gripBone;
        j["gripOffset"] = {gripOffset.x, gripOffset.y, gripOffset.z};
        j["gripEulerDeg"] = {gripEulerDeg.x, gripEulerDeg.y, gripEulerDeg.z};
        j["scale"] = scale;
        if (hasSecondGrip) j["secondGrip"] = {secondGrip.x, secondGrip.y, secondGrip.z};
        else if (secondGripAuto) j["secondGrip"] = "auto";
        if (hands == 1 || hands == 2) j["hands"] = hands;
        if (secondGripDistance > 0.0f) j["secondGripDistance"] = secondGripDistance;
        if (secondGripTolerance > 0.0f) j["secondGripTolerance"] = secondGripTolerance;
        if (!offGripBone.empty()) j["offGripBone"] = offGripBone;
        if (hasOffGripOffset) j["offGripOffset"] = {offGripOffset.x, offGripOffset.y, offGripOffset.z};
        if (hasOffGripEuler) j["offGripEulerDeg"] = {offGripEulerDeg.x, offGripEulerDeg.y, offGripEulerDeg.z};
        if (hasLight()) {
            j["light"] = {
                {"color", {lightColor.r, lightColor.g, lightColor.b}},
                {"intensity", lightIntensity},
                {"radius", lightRadius},
            };
        }
        return j;
    }

    static HeldItemInfo fromJson(const nlohmann::json& j) {
        HeldItemInfo h;
        h.gripBone = j.value("gripBone", std::string("RightHand"));
        auto vec3 = [&](const char* key, glm::vec3 def) {
            if (j.contains(key) && j[key].is_array() && j[key].size() == 3)
                return glm::vec3(j[key][0].get<float>(), j[key][1].get<float>(), j[key][2].get<float>());
            return def;
        };
        h.gripOffset = vec3("gripOffset", h.gripOffset);
        h.gripEulerDeg = vec3("gripEulerDeg", h.gripEulerDeg);
        h.scale = j.value("scale", 1.0f);
        if (j.contains("secondGrip") && j["secondGrip"].is_array() && j["secondGrip"].size() == 3) {
            h.hasSecondGrip = true;
            h.secondGrip = vec3("secondGrip", glm::vec3(0.0f));
        } else if (j.contains("secondGrip") && j["secondGrip"].is_string() &&
                   j["secondGrip"].get<std::string>() == "auto") {
            h.secondGripAuto = true;
        }
        if (j.contains("hands") && j["hands"].is_number_integer()) h.hands = j["hands"].get<int>();
        if (j.contains("secondGripDistance") && j["secondGripDistance"].is_number())
            h.secondGripDistance = j["secondGripDistance"].get<float>();
        if (j.contains("secondGripTolerance") && j["secondGripTolerance"].is_number())
            h.secondGripTolerance = j["secondGripTolerance"].get<float>();
        if (j.contains("offGripBone") && j["offGripBone"].is_string())
            h.offGripBone = j["offGripBone"].get<std::string>();
        if (j.contains("offGripOffset") && j["offGripOffset"].is_array() && j["offGripOffset"].size() == 3) {
            h.hasOffGripOffset = true;
            h.offGripOffset = vec3("offGripOffset", glm::vec3(0.0f));
        }
        if (j.contains("offGripEulerDeg") && j["offGripEulerDeg"].is_array() && j["offGripEulerDeg"].size() == 3) {
            h.hasOffGripEuler = true;
            h.offGripEulerDeg = vec3("offGripEulerDeg", glm::vec3(0.0f));
        }
        if (j.contains("light")) {
            const auto& l = j["light"];
            if (l.contains("color") && l["color"].is_array() && l["color"].size() == 3)
                h.lightColor = glm::vec3(l["color"][0].get<float>(), l["color"][1].get<float>(), l["color"][2].get<float>());
            h.lightIntensity = l.value("intensity", 1.0f);
            h.lightRadius = l.value("radius", 8.0f);
        }
        return h;
    }
};

// ============================================================================
// RangedWeaponInfo — projectile and muzzle data for a held ranged weapon
// ============================================================================
// The weapon model remains an ordinary fine-grid held item. This block only
// describes how gameplay leaves that model: `muzzleAnchor` is template-local
// and is transformed by NpcHeldItems' live grip transform, so a bolt starts at
// the barrel instead of the owner's chest. Damage stays on ItemDefinition.
struct RangedWeaponInfo {
    bool enabled = false;
    glm::vec3 muzzleAnchor{0.0f};
    float range = 30.0f;
    float projectileSpeed = 28.0f;
    float cooldown = 0.65f;
    float impactRadius = 0.65f;

    // Visual projectile. These values map directly to VfxProjectileParams;
    // gameplay travel and damage are owned by RangedWeaponSystem.
    glm::vec3 color{1.0f, 0.18f, 0.08f};
    float coreSize = 0.10f;
    float trailRate = 85.0f;
    float trailLifetime = 0.12f;
    float trailSize = 0.055f;
    float intensity = 2.4f;
    bool light = true;
    float lightRadius = 3.5f;
    float lightIntensity = 2.0f;
    std::string arrivalEffect = "spark";
    std::string damageType = "Physical";

    // Presentation controls (feedback 2026-12-21). Every field is optional; an unset one keeps today's look.
    // `projectileVisible: false` hides the bolt and its trail (gameplay travel and damage are unchanged).
    bool projectileVisible = true;
    // Burst overrides: a value < 0 (or hasColor false) means "the preset's / the derived default".
    struct BurstOverride {
        bool enabled = true;
        std::string effect;          // impact only: a VfxSystem preset name; empty = arrivalEffect
        int   count = -1;
        float size = -1.0f;
        float lifetime = -1.0f;
        float speed = -1.0f;
        float intensity = -1.0f;
        float gravity = 0.0f; bool hasGravity = false;
        glm::vec3 color{1.0f}; bool hasColor = false;
        bool set = false;            // the block was authored
    };
    BurstOverride impact;            // the burst where the shot lands
    BurstOverride muzzleFlash;       // the burst at the muzzle when it fires
    std::vector<std::string> warnings;   // parse problems (unknown keys, wrong types); not serialized

    static nlohmann::json burstJson(const BurstOverride& b, bool withEffect) {
        nlohmann::json o = {{"enabled", b.enabled}};
        if (withEffect && !b.effect.empty()) o["effect"] = b.effect;
        if (b.count >= 0) o["count"] = b.count;
        if (b.size >= 0.0f) o["size"] = b.size;
        if (b.lifetime >= 0.0f) o["lifetime"] = b.lifetime;
        if (b.speed >= 0.0f) o["speed"] = b.speed;
        if (b.intensity >= 0.0f) o["intensity"] = b.intensity;
        if (b.hasGravity) o["gravity"] = b.gravity;
        if (b.hasColor) o["color"] = {b.color.r, b.color.g, b.color.b};
        return o;
    }
    static BurstOverride parseBurst(const nlohmann::json& j, const char* block, bool withEffect,
                                    std::vector<std::string>& warnings) {
        BurstOverride b;
        const std::string pre = std::string("ranged.") + block;
        if (j.is_boolean()) { b.enabled = j.get<bool>(); b.set = true; return b; }
        if (!j.is_object()) { warnings.push_back(pre + " must be an object or a boolean"); return b; }
        b.set = true;
        static const char* kKeys[] = {"enabled", "effect", "count", "size", "lifetime", "speed", "intensity",
                                      "gravity", "color"};
        for (auto it = j.begin(); it != j.end(); ++it) {
            bool known = false;
            for (const char* k : kKeys) known = known || it.key() == k;
            if (!withEffect && it.key() == "effect") known = false;
            if (known) continue;
            std::string list;
            for (const char* k : kKeys) {
                if (!withEffect && std::string(k) == "effect") continue;
                list += (list.empty() ? "" : ", ") + std::string(k);
            }
            warnings.push_back(pre + ": unknown key '" + it.key() + "' (valid: " + list +
                               "; size in metres, lifetime in seconds, speed in m/s)");
        }
        auto num = [&](const char* key, float& out, float lo) {
            if (!j.contains(key)) return false;
            if (!j[key].is_number()) { warnings.push_back(pre + "." + key + " must be a number"); return false; }
            out = std::max(lo, j[key].get<float>());
            return true;
        };
        if (j.contains("enabled")) {
            if (j["enabled"].is_boolean()) b.enabled = j["enabled"].get<bool>();
            else warnings.push_back(pre + ".enabled must be a boolean");
        }
        if (withEffect && j.contains("effect")) {
            if (j["effect"].is_string()) b.effect = j["effect"].get<std::string>();
            else warnings.push_back(pre + ".effect must be a preset name string");
        }
        float c = 0.0f;
        if (num("count", c, 0.0f)) b.count = static_cast<int>(std::min(c, 400.0f));
        num("size", b.size, 0.005f);
        num("lifetime", b.lifetime, 0.01f);
        num("speed", b.speed, 0.0f);
        num("intensity", b.intensity, 0.0f);
        if (j.contains("gravity")) {
            if (j["gravity"].is_number()) { b.gravity = j["gravity"].get<float>(); b.hasGravity = true; }
            else warnings.push_back(pre + ".gravity must be a number");
        }
        if (j.contains("color")) {
            const auto& cj = j["color"];
            if (cj.is_array() && cj.size() == 3 && cj[0].is_number() && cj[1].is_number() && cj[2].is_number()) {
                b.color = glm::vec3(cj[0].get<float>(), cj[1].get<float>(), cj[2].get<float>());
                b.hasColor = true;
            } else {
                warnings.push_back(pre + ".color must be [r, g, b]");
            }
        }
        return b;
    }

    nlohmann::json toJson() const {
        if (!enabled) return nlohmann::json::object();
        return {
            {"muzzleAnchor", {muzzleAnchor.x, muzzleAnchor.y, muzzleAnchor.z}},
            {"range", range},
            {"projectileSpeed", projectileSpeed},
            {"cooldown", cooldown},
            {"impactRadius", impactRadius},
            {"color", {color.r, color.g, color.b}},
            {"coreSize", coreSize},
            {"trailRate", trailRate},
            {"trailLifetime", trailLifetime},
            {"trailSize", trailSize},
            {"intensity", intensity},
            {"light", light},
            {"lightRadius", lightRadius},
            {"lightIntensity", lightIntensity},
            {"arrivalEffect", arrivalEffect},
            {"damageType", damageType},
            {"projectileVisible", projectileVisible},
            {"impact", burstJson(impact, true)},
            {"muzzleFlash", burstJson(muzzleFlash, false)},
        };
    }

    static RangedWeaponInfo fromJson(const nlohmann::json& j) {
        RangedWeaponInfo r;
        if (!j.is_object()) return r;
        r.enabled = true;
        auto vec3 = [&](const char* key, glm::vec3 fallback) {
            if (j.contains(key) && j[key].is_array() && j[key].size() == 3)
                return glm::vec3(j[key][0].get<float>(), j[key][1].get<float>(),
                                 j[key][2].get<float>());
            return fallback;
        };
        r.muzzleAnchor = vec3("muzzleAnchor", r.muzzleAnchor);
        r.range = std::max(0.1f, j.value("range", r.range));
        r.projectileSpeed = std::max(0.1f, j.value("projectileSpeed", r.projectileSpeed));
        r.cooldown = std::max(0.01f, j.value("cooldown", r.cooldown));
        r.impactRadius = std::max(0.01f, j.value("impactRadius", r.impactRadius));
        r.color = vec3("color", r.color);
        r.coreSize = std::max(0.01f, j.value("coreSize", r.coreSize));
        r.trailRate = std::max(0.0f, j.value("trailRate", r.trailRate));
        r.trailLifetime = std::max(0.01f, j.value("trailLifetime", r.trailLifetime));
        r.trailSize = std::max(0.01f, j.value("trailSize", r.trailSize));
        r.intensity = std::max(0.0f, j.value("intensity", r.intensity));
        r.light = j.value("light", r.light);
        r.lightRadius = std::max(0.0f, j.value("lightRadius", r.lightRadius));
        r.lightIntensity = std::max(0.0f, j.value("lightIntensity", r.lightIntensity));
        r.arrivalEffect = j.value("arrivalEffect", r.arrivalEffect);
        r.damageType = j.value("damageType", r.damageType);
        if (j.contains("projectileVisible")) {
            if (j["projectileVisible"].is_boolean()) r.projectileVisible = j["projectileVisible"].get<bool>();
            else r.warnings.push_back("ranged.projectileVisible must be a boolean");
        }
        if (j.contains("impact")) r.impact = parseBurst(j["impact"], "impact", true, r.warnings);
        if (j.contains("muzzleFlash")) r.muzzleFlash = parseBurst(j["muzzleFlash"], "muzzleFlash", false, r.warnings);
        return r;
    }
};

// ============================================================================
// ItemDefinition — static data describing an item type
// ============================================================================
struct ItemDefinition {
    std::string id;                     // Unique identifier (e.g. "iron_sword")
    std::string name;                   // Display name (e.g. "Iron Sword")
    ItemType type = ItemType::Material;
    ToolType toolType = ToolType::None;
    EquipSlot equipSlot = EquipSlot::None;

    std::string description;            // Flavor text
    /// HUD expression that says whether the current character can use the item ("story.player_class_soldier ||
    /// story.feat_heavy_weapons"). Empty = always usable. The equipment list marks candidates `usable` with it, and
    /// the "hideUnusableEquipment" setting leaves the others out. (EndarSpire2 2027-01-02)
    std::string usableWhen;
    // Stacking is a per-item DATA decision, not a Minecraft default (user, 2026-09-11:
    // "this is not minecraft, I don't want 64-sized stacks of material"). Unauthored
    // items are one per slot; consumables default to a quiver's worth (SRD: a quiver
    // holds 20 arrows) unless the item says otherwise. Coins are never items - they
    // go to CurrencySystem.
    bool stackable = false;             // Whether items can stack
    int maxStack = 1;                   // Maximum stack size (1 for non-stackable)
    static constexpr int kDefaultConsumableStack = 20;

    // Combat / tool stats
    float damage = 0.0f;               // Base damage
    float speed = 1.0f;                // Attack/use speed multiplier
    int maxDurability = 0;             // 0 = indestructible
    float reach = 1.5f;               // Interaction reach distance

    // Visual
    std::string templateFile;          // Voxel model template (e.g. "weapons/sword.voxel")
    std::string attackAnimation;       // Animation clip to use (e.g. "melee_attack_horizontal")
    std::string weaponFamily;          // Explicit melee animation family ("slash_1h", ...).
                                       // Empty = resolve via rpg item rules / toolType heuristic.

    // Holdable: the item can exist as a world prop and be held in a hand.
    // Defaults true when a templateFile is present (see fromJson).
    bool holdable = false;
    HeldItemInfo held;
    RangedWeaponInfo ranged;

    // FIXED: this item is SCENERY when it exists as a world prop — it gets no
    // pickup point, so no "[E] Take" and no walking off with it. Set it on
    // dressing a builder placed deliberately: hearth fuel, a nailed-up trade
    // sign, a rug. Without it every prop is takeable, because
    // PlacedObjectManager::registerItemProp adds the pickup point to all of
    // them (which is why an inn sign could be pocketed off its bracket).
    // Affects the PROP state only — a fixed item still behaves normally if a
    // script puts one in an inventory.
    bool fixed = false;

    // Declarative effects (particles/lights), active in both item states.
    std::vector<ItemEffectDef> effects;

    // The data-authored weapon mechanics ("weapon" block, docs/WeaponProperties.md), kept as authored and
    // interpreted by WeaponProfile::forItem -- unknown keys survive the round trip.
    nlohmann::json weapon;
    // An upgrade for a weapon socket ("upgrade": {"socket": "lens", ...weapon vocabulary}), W5.
    nlohmann::json upgrade;
    // What using the item does ("use": {"heal": 20, "consume": 1, "cooldown": 1.0}), core/ItemUse.h.
    nlohmann::json use;

    // Serialization
    nlohmann::json toJson() const {
        nlohmann::json j;
        j["id"] = id;
        j["name"] = name;
        j["type"] = static_cast<int>(type);
        j["toolType"] = static_cast<int>(toolType);
        j["equipSlot"] = static_cast<int>(equipSlot);
        j["description"] = description;
        j["stackable"] = stackable;
        j["maxStack"] = maxStack;
        j["damage"] = damage;
        j["speed"] = speed;
        j["maxDurability"] = maxDurability;
        j["reach"] = reach;
        if (!templateFile.empty()) j["templateFile"] = templateFile;
        if (!attackAnimation.empty()) j["attackAnimation"] = attackAnimation;
        if (!weaponFamily.empty()) j["weaponFamily"] = weaponFamily;
        j["holdable"] = holdable;
        if (fixed) j["fixed"] = fixed;
        if (holdable) j["held"] = held.toJson();
        if (ranged.enabled) j["ranged"] = ranged.toJson();
        if (weapon.is_object()) j["weapon"] = weapon;
        if (upgrade.is_object()) j["upgrade"] = upgrade;
        if (use.is_object()) j["use"] = use;
        if (!effects.empty()) {
            j["effects"] = nlohmann::json::array();
            for (const auto& e : effects) j["effects"].push_back(e.toJson());
        }
        return j;
    }

    static ItemDefinition fromJson(const nlohmann::json& j) {
        ItemDefinition def;
        def.id = j.value("id", "");
        def.name = j.value("name", def.id);
        def.type = static_cast<ItemType>(j.value("type", 0));
        def.toolType = static_cast<ToolType>(j.value("toolType", 0));
        def.equipSlot = static_cast<EquipSlot>(j.value("equipSlot", 0));
        def.description = j.value("description", "");
        def.usableWhen = j.value("usableWhen", std::string());
        const bool consumable = def.type == ItemType::Consumable;
        def.stackable = j.value("stackable", consumable);
        def.maxStack = j.value("maxStack", def.stackable ? (consumable ? kDefaultConsumableStack : 1) : 1);
        if (def.stackable && def.maxStack < 1) def.maxStack = 1;
        def.damage = j.value("damage", 0.0f);
        def.speed = j.value("speed", 1.0f);
        def.maxDurability = j.value("maxDurability", 0);
        def.reach = j.value("reach", 1.5f);
        def.templateFile = j.value("templateFile", "");
        def.attackAnimation = j.value("attackAnimation", "");
        def.weaponFamily = j.value("weaponFamily", "");

        // Holdable defaults to "has a voxel model"; authors can override.
        def.holdable = j.value("holdable", !def.templateFile.empty());
        def.fixed = j.value("fixed", false);   // scenery props: no pickup point
        if (j.contains("held")) def.held = HeldItemInfo::fromJson(j["held"]);
        if (j.contains("ranged")) def.ranged = RangedWeaponInfo::fromJson(j["ranged"]);
        if (j.contains("weapon")) def.weapon = j["weapon"];
        if (j.contains("upgrade")) def.upgrade = j["upgrade"];
        if (j.contains("use")) def.use = j["use"];

        if (j.contains("effects") && j["effects"].is_array()) {
            for (const auto& ej : j["effects"])
                def.effects.push_back(ItemEffectDef::fromJson(ej));
        }
        // Legacy migration: held.light (pre-effects) becomes an always-on
        // light effect so there is a single runtime path for item lights.
        if (def.effects.empty() && def.held.hasLight()) {
            ItemEffectDef e;
            e.id = "held_light_legacy";
            e.hasLight = true;
            e.lightColor = def.held.lightColor;
            e.lightIntensity = def.held.lightIntensity;
            e.lightRadius = def.held.lightRadius;
            def.effects.push_back(e);
        }

        // Non-stackable items have maxStack=1
        if (!def.stackable) def.maxStack = 1;

        return def;
    }
};

// String conversions for enums
inline const char* itemTypeToString(ItemType type) {
    switch (type) {
        case ItemType::Material:    return "Material";
        case ItemType::Tool:        return "Tool";
        case ItemType::Weapon:      return "Weapon";
        case ItemType::Consumable:  return "Consumable";
        case ItemType::Quest:       return "Quest";
        case ItemType::Equippable:  return "Equippable";
        default:                    return "Unknown";
    }
}

inline const char* toolTypeToString(ToolType type) {
    switch (type) {
        case ToolType::None:    return "None";
        case ToolType::Pickaxe: return "Pickaxe";
        case ToolType::Axe:     return "Axe";
        case ToolType::Sword:   return "Sword";
        case ToolType::Hoe:     return "Hoe";
        case ToolType::Shovel:  return "Shovel";
        default:                return "Unknown";
    }
}

inline const char* equipSlotToString(EquipSlot slot) {
    switch (slot) {
        case EquipSlot::None:      return "None";
        case EquipSlot::MainHand:  return "MainHand";
        case EquipSlot::OffHand:   return "OffHand";
        case EquipSlot::Head:      return "Head";
        case EquipSlot::Chest:     return "Chest";
        case EquipSlot::Legs:      return "Legs";
        case EquipSlot::Feet:      return "Feet";
        default:                   return "Unknown";
    }
}

inline EquipSlot equipSlotFromString(const std::string& s) {
    if (s == "MainHand") return EquipSlot::MainHand;
    if (s == "OffHand")  return EquipSlot::OffHand;
    if (s == "Head")     return EquipSlot::Head;
    if (s == "Chest")    return EquipSlot::Chest;
    if (s == "Legs")     return EquipSlot::Legs;
    if (s == "Feet")     return EquipSlot::Feet;
    return EquipSlot::None;
}

} // namespace Core
} // namespace Phyxel
