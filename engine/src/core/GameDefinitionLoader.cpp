#include "core/HostActions.h"
#include <algorithm>
#include <functional>
#include <glm/gtc/quaternion.hpp>
#include "core/ItemUse.h"
#include "core/WeaponRequirements.h"
#include "core/WeaponProfile.h"
#include <unordered_map>
#include "core/Decals.h"
#include "core/Props.h"
#include "core/ItemPropManager.h"
#include "core/PlacedObjectManager.h"
#include "core/GameDefinitionLoader.h"
#include "core/PlayerProgression.h"
#include "core/LoadProgress.h"
#include <exception>
#include "core/DamageTypeRegistry.h"
#include "core/voxfound/Heightfield.h"
#include <cctype>
#include <set>
#include <chrono>
#include "core/PlayBounds.h"
#include "core/AmbientVfx.h"
#include "core/TransitionMarkers.h"
#include <climits>
#include "core/ChunkManager.h"
#include "core/WorldGenerator.h"
#include "core/WorldRecipe.h"
#include "core/MapCoarseSource.h"
#include "core/WorldStorage.h"
#include "core/StructureGenerator.h"
#include "core/StructureBuildService.h"
#include "core/NPCManager.h"
#include "core/CharacterVisualResolver.h"
#include "core/EntityRegistry.h"
#include "core/ObjectTemplateManager.h"
#include "core/VoxelTemplate.h"
#include "core/GameEventLog.h"
#include "core/TriggerSystem.h"
#include "core/HealthComponent.h"
#include "core/MonsterDefinition.h"
#include "core/LocationRegistry.h"
#include "core/MaterialRegistry.h"
#include "core/Inventory.h"
#include "core/ItemRegistry.h"
#include "core/Localization.h"
#include "core/AssetManager.h"
#include "core/PlacedObjectManager.h"
#include "core/DoorManager.h"
#include "scene/NPCEntity.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/behaviors/PatrolBehavior.h"
#include "scene/behaviors/ScheduledBehavior.h"
#include "scene/behaviors/BehaviorTreeBehavior.h"
#include "scene/behaviors/StoryDrivenBehavior.h"
#include "scene/behaviors/CombatBehavior.h"
#include "scene/behaviors/RangedCasterBehavior.h"
#include "scene/behaviors/RangedWeaponBehavior.h"
#include "ai/CommandStructure.h"
#include "ai/Schedule.h"
#include "ai/BTLoader.h"
#include "graphics/Camera.h"
#include "ui/DialogueSystem.h"
#include "ui/DialogueData.h"
#include "story/StoryEngine.h"
#include <variant>
#include "story/StoryWorldLoader.h"
#include "story/StoryDirectorTypes.h"
#include "story/CharacterProfile.h"
#include "utils/Logger.h"
#include "core/CharacterProgression.h"

#include <unordered_set>
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>

namespace Phyxel {
namespace Core {

// ============================================================================
// GameDefinitionResult
// ============================================================================

json GameDefinitionResult::toJson() const {
    json j;
    j["success"] = success;
    if (!error.empty()) j["error"] = error;
    j["partial"] = !skippedSections.empty();
    if (!warnings.empty()) j["warnings"] = warnings;
    if (!skippedSections.empty()) j["skipped_sections"] = skippedSections;
    j["chunks_generated"] = chunksGenerated;
    j["structures_placed"] = structuresPlaced;
    j["structures_failed"] = structuresFailed;
    j["structures_already_present"] = structuresAlreadyPresent;
    j["structures_removed"] = structuresRemoved;
    j["doors_placed"] = doorsPlaced;
    j["pickups_placed"] = pickupsPlaced;
    j["pickups_kept"] = pickupsKept;
    j["pickups_removed"] = pickupsRemoved;
    j["decals_placed"] = decalsPlaced;
    j["props_placed"] = propsPlaced;
    j["npcs_spawned"] = npcsSpawned;
    j["npcs_skipped_slain"] = npcsSkippedSlain;
    j["locations_registered"] = locationsRegistered;
    j["player_spawned"] = playerSpawned;
    if (playerSpawnPointSet)
        j["spawn_point"] = {{"x", playerSpawnPoint.x}, {"y", playerSpawnPoint.y}, {"z", playerSpawnPoint.z},
                            {"authored", playerSpawnPointAuthored}};
    j["camera_set"] = cameraSet;
    j["story_loaded"] = storyLoaded;
    j["day_night_loaded"] = dayNightLoaded;
    if (dayNightLoaded) j["day_night"] = dayNight.toJson();
    j["weather_loaded"] = weatherLoaded;
    if (weatherLoaded) j["weather"] = weather.toJson();
    j["play_bounds_authored"] = playBoundsAuthored;
    j["streaming"] = streaming;
    if (!islandCheck.is_null()) j["island_check"] = islandCheck;
    return j;
}

namespace {
struct Deferred {
    bool has = false;
    json structures;
    json islandCheck;   // game.json "island_check"
    json doors;
    json pickups;   // game.json "pickups": placed once the structures they rest on are in
    json triggers;
    // Decals are placed at load (they need no world), but their "inside solid geometry" check cannot see structures
    // that are not placed yet: re-checked once they are (feedback 2026-12-19, EndarSpire2: a project-file decal
    // inside a floor loaded as visible while the live add refused the same placement).
    json decals;
    // Characters authored while the switched world is not up yet fall through the floors the deferred structures
    // are about to place (feedback 2026-12-16: an NPC landed 1.35 m low, a player fell for minutes). Each is put
    // back at its authored position once the world content is in (restage).
    struct Restage { bool player = false; std::string id; glm::vec3 pos{0.0f}; };
    std::vector<Restage> restage;
    GameSubsystems sub;
};
Deferred s_deferred;
bool s_switchedReady = false;

void appendUnique(std::vector<std::string>& values, const std::string& value) {
    if (std::find(values.begin(), values.end(), value) == values.end())
        values.push_back(value);
}

std::string resolveGrid8TemplatePath(const json& structure, const GameSubsystems& sub) {
    namespace fs = std::filesystem;
    const std::string name = structure.value("template", std::string());
    const fs::path definitionRoot = sub.definitionDirectory.empty()
        ? fs::current_path() : fs::path(sub.definitionDirectory);
    const fs::path libraryRoot = sub.grid8TemplateRoot;

    auto existingFile = [](const fs::path& path) -> std::string {
        std::error_code ec;
        if (!path.empty() && fs::is_regular_file(path, ec))
            return fs::absolute(path, ec).lexically_normal().string();
        return {};
    };

    if (structure.contains("path") && structure["path"].is_string()) {
        const fs::path authored = structure["path"].get<std::string>();
        if (authored.is_absolute()) {
            if (auto found = existingFile(authored); !found.empty()) return found;
            return authored.lexically_normal().string();
        }

        if (auto found = existingFile(definitionRoot / authored); !found.empty()) return found;
        if (!libraryRoot.empty()) {
            if (auto found = existingFile(libraryRoot / authored); !found.empty()) return found;
            fs::path relative = authored;
            auto first = relative.begin();
            if (first != relative.end() && *first == "resources") ++first;
            if (first != relative.end() && *first == "templates_g8") ++first;
            fs::path belowLibrary;
            for (; first != relative.end(); ++first) belowLibrary /= *first;
            if (auto found = existingFile(libraryRoot / belowLibrary); !found.empty()) return found;
        }

        // Keep the authored location authoritative. The switched-world loader
        // will return a concrete file error instead of silently selecting an
        // unrelated engine template with the same stem.
        return fs::absolute(definitionRoot / authored).lexically_normal().string();
    }

    if (libraryRoot.empty() || name.empty()) return {};
    fs::path named(name);
    if (named.extension().empty()) named += ".voxel";
    if (auto found = existingFile(libraryRoot / named); !found.empty()) return found;

    std::vector<fs::path> matches;
    std::error_code ec;
    if (fs::is_directory(libraryRoot, ec)) {
        fs::recursive_directory_iterator it(libraryRoot, fs::directory_options::skip_permission_denied, ec);
        const fs::recursive_directory_iterator end;
        for (; it != end; it.increment(ec)) {
            if (ec) { ec.clear(); continue; }
            if (it->is_regular_file(ec) && it->path().extension() == ".voxel" &&
                it->path().stem() == fs::path(name).stem())
                matches.push_back(it->path());
        }
    }
    std::sort(matches.begin(), matches.end());
    return matches.empty() ? std::string() : existingFile(matches.front());
}

NavSurfacePolicy navPolicy(const json& value) {
    const std::string name = value.is_string() ? value.get<std::string>()
        : value.is_object() ? value.value("surface", std::string("inherit"))
                            : std::string("inherit");
    if (name == "include") return NavSurfacePolicy::Include;
    if (name == "exclude") return NavSurfacePolicy::Exclude;
    return NavSurfacePolicy::Inherit;
}

// A position as {x, y, z} (a missing component keeps its default) or [x, y, z]. Anything else keeps the defaults
// and warns: positions were read with json::value(), which THROWS on an array, so one "position": [x, y, z] aborted
// the whole game definition (feedback 2026-12-21, found while testing). `what` names the field in the warning.
void readXyz(const json& j, float& x, float& y, float& z, const char* what) {
    if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
        x = j[0].get<float>(); y = j[1].get<float>(); z = j[2].get<float>();
        return;
    }
    if (j.is_object()) {
        auto num = [&](const char* k, float& out) {
            if (!j.contains(k)) return;
            if (j[k].is_number()) out = j[k].get<float>();
            else LOG_WARN("GameDefinitionLoader", "{}.{} must be a number - default kept", what, k);
        };
        num("x", x); num("y", y); num("z", z);
        return;
    }
    LOG_WARN("GameDefinitionLoader", "{} must be {{x, y, z}} or [x, y, z] - default kept", what);
}

glm::vec3 xyzOr(const json& j, glm::vec3 v, const char* what) {
    readXyz(j, v.x, v.y, v.z, what);
    return v;
}

// An integer point as {x, y, z} or [x, y, z]. "world" from/to have always been written as arrays in the docs and the
// fill loader only read objects: an array fill placed nothing and never said so (2026-12-19).
bool intXyz(const json& j, int& x, int& y, int& z) {
    if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
        x = j[0].get<int>(); y = j[1].get<int>(); z = j[2].get<int>();
        return true;
    }
    if (j.is_object() && j.value("x", json()).is_number() && j.value("y", json()).is_number() &&
        j.value("z", json()).is_number()) {
        x = j["x"].get<int>(); y = j["y"].get<int>(); z = j["z"].get<int>();
        return true;
    }
    return false;
}

// A point as {x, y, z} or [x, y, z], every component a number; false otherwise (nothing defaulted).
bool readVec3(const json& j, glm::vec3& out) {
    if (j.is_array() && j.size() == 3 && j[0].is_number() && j[1].is_number() && j[2].is_number()) {
        out = {j[0].get<float>(), j[1].get<float>(), j[2].get<float>()};
        return true;
    }
    if (j.is_object() && j.value("x", json()).is_number() && j.value("y", json()).is_number() &&
        j.value("z", json()).is_number()) {
        out = {j["x"].get<float>(), j["y"].get<float>(), j["z"].get<float>()};
        return true;
    }
    return false;
}

bool navPoint(const json& j, glm::vec3& out) {
    if (!j.is_object()) return false;
    out = {j.value("x", 0.0f), j.value("y", 0.0f), j.value("z", 0.0f)};
    return true;
}

bool explicitNavBounds(const json& structure, glm::vec3& lo, glm::vec3& hi) {
    if (!structure.contains("navigation") || !structure["navigation"].is_object()) return false;
    const json& nav = structure["navigation"];
    if (!nav.contains("bounds") || !nav["bounds"].is_object()) return false;
    const json& bounds = nav["bounds"];
    if (bounds.contains("min") && bounds.contains("max"))
        return navPoint(bounds["min"], lo) && navPoint(bounds["max"], hi);
    if (bounds.contains("from") && bounds.contains("to")) {
        glm::vec3 a, b;
        if (!navPoint(bounds["from"], a) || !navPoint(bounds["to"], b)) return false;
        lo = glm::min(a, b);
        hi = glm::max(a, b) + glm::vec3(1.0f); // cube coordinates are inclusive
        return true;
    }
    return false;
}

void registerStructureNavigation(const json& structure, GameSubsystems& sub,
                                 const glm::ivec3* inferredLo = nullptr,
                                 const glm::ivec3* inferredHiInclusive = nullptr) {
    if (!sub.npcManager || !structure.contains("navigation")) return;
    const NavSurfacePolicy policy = navPolicy(structure["navigation"]);
    if (policy == NavSurfacePolicy::Inherit) return;
    glm::vec3 lo, hi;
    if (!explicitNavBounds(structure, lo, hi)) {
        if (!inferredLo || !inferredHiInclusive) {
            LOG_WARN("GameDefinitionLoader", "Navigation metadata has no inferable/explicit bounds; ignored");
            return;
        }
        lo = glm::vec3(*inferredLo);
        hi = glm::vec3(*inferredHiInclusive + glm::ivec3(1));
    }
    sub.npcManager->navigationMetadata().addVolume({lo, hi, policy});
}
}  // namespace

// game.json world types are case-insensitive ("flat" == "Flat"), matching the switched-world boot
// (VoxFoundWorld::defaultBootConfig). "Empty" is an authored-interior world: no terrain is generated.
std::string GameDefinitionLoader::normalizeWorldType(std::string t) {
    for (size_t k = 0; k < t.size(); ++k)
        t[k] = char(k == 0 ? std::toupper(uint8_t(t[k])) : std::tolower(uint8_t(t[k])));
    return t;
}

bool GameDefinitionLoader::parseDayNight(const json& definition, DayNightSettings& out) {
    if (!definition.is_object() || !definition.contains("dayNight")) return false;
    const json& block = definition["dayNight"];
    if (!block.is_object()) return false;
    out = DayNightSettings::fromJson(block);
    return true;
}

bool GameDefinitionLoader::parseWeather(const json& definition, WeatherSettings& out) {
    if (!definition.is_object() || !definition.contains("weather")) return false;
    const json& block = definition["weather"];
    if (!block.is_object()) return false;
    if (!WeatherSettings::validate(block).first) return false;
    out = WeatherSettings::fromJson(block);
    return true;
}

// ============================================================================
// Validation
// ============================================================================

namespace {
bool lightVec3(const json& v) {
    return v.is_object() && v.contains("x") && v.contains("y") && v.contains("z") && v["x"].is_number() &&
           v["y"].is_number() && v["z"].is_number();
}
bool lightColor(const json& c) {
    return (c.is_array() && c.size() == 3 && c[0].is_number() && c[1].is_number() && c[2].is_number()) ||
           (c.is_object() && c.contains("r") && c.contains("g") && c.contains("b"));
}
}  // namespace

std::string GameDefinitionLoader::validateLights(const json& lights) {
    if (!lights.is_array()) return "'lights' must be an array";
    std::set<std::string> ids;
    for (size_t i = 0; i < lights.size(); ++i) {
        const auto& l = lights[i];
        const std::string at = "Light at index " + std::to_string(i);
        if (!l.is_object()) return at + " must be an object";
        if (!l.contains("id") || !l["id"].is_string() || l["id"].get<std::string>().empty())
            return at + " needs a non-empty string 'id'";
        const std::string id = l["id"];
        if (!ids.insert(id).second) return at + " has a duplicate id '" + id + "'";
        const std::string type = l.value("type", std::string("point"));
        if (type != "point" && type != "spot") return at + " ('" + id + "') type must be 'point' or 'spot'";
        if (!l.contains("position") || !lightVec3(l["position"]))
            return at + " ('" + id + "') needs a 'position' {x,y,z}";
        if (l.contains("color") && !lightColor(l["color"]))
            return at + " ('" + id + "') 'color' must be [r,g,b] or {r,g,b}";
        for (const char* k : {"intensity", "radius"})
            if (l.contains(k) && (!l[k].is_number() || l[k].get<float>() < 0.0f))
                return at + " ('" + id + "') '" + k + "' must be a number >= 0";
        if (l.contains("castShadows") && !l.value("castShadows", true))
            return at + " ('" + id + "') castShadows:false is not supported (no per-light shadow opt-out yet)";
        if (type == "spot") {
            if (l.contains("direction")) {
                if (!lightVec3(l["direction"]) || glm::length(glm::vec3(l["direction"]["x"].get<float>(), l["direction"]["y"].get<float>(), l["direction"]["z"].get<float>())) < 1e-6f)
                    return at + " ('" + id + "') 'direction' must be a non-zero {x,y,z}";
            }
            const float inner = l.value("innerConeDeg", 25.0f), outer = l.value("outerConeDeg", 37.0f);
            if (!(inner > 0.0f && inner <= outer && outer < 90.0f))
                return at + " ('" + id + "') needs 0 < innerConeDeg <= outerConeDeg < 90";
        }
    }
    return "";
}

std::vector<std::string> GameDefinitionLoader::weaponWarnings(const json& definition) {
    std::vector<std::string> out;
    // skytest 2026-12-26: a world.from/to bigger than the boot limit loaded as an empty void.
    if (definition.is_object() && definition.contains("world") && definition["world"].is_object()) {
        const auto& w = definition["world"];
        auto c3 = [](const json& a, int out3[3]) {
            if (!a.is_array() || a.size() != 3) return false;
            for (int i = 0; i < 3; ++i) { if (!a[i].is_number()) return false; out3[i] = a[i].get<int>(); }
            return true;
        };
        int f[3], t[3];
        if (!w.value("streaming", false) && w.contains("from") && w.contains("to") && c3(w["from"], f) &&
            c3(w["to"], t)) {
            long long n = 1;
            for (int i = 0; i < 3; ++i) n *= std::llabs(static_cast<long long>(t[i]) - f[i]) + 1;
            const std::string type = normalizeWorldType(w.value("type", std::string("Perlin")));
            const long long limit = type == "Empty" ? 4096 : 256;
            if (n > limit)
                out.push_back("world: from/to spans " + std::to_string(n) + " chunks; a generated '" + type +
                              "' world boots at most " + std::to_string(limit) +
                              " chunks (Empty worlds and worlds loaded from a saved world.db: 4096). Beyond that the "
                              "world does not load (project_info world_booted:false). Shrink the region or use "
                              "world.streaming.");
        }
    }
    const DamageTypeRegistry::Scope damageTypes(definition);   // the candidate's own damageTypes
    for (const auto& e : damageTypes.errors) out.push_back("damageTypes: " + e);
    if (!definition.is_object() || !definition.contains("items") || !definition["items"].is_array()) return out;
    const bool declared = !DamageTypeRegistry::instance().empty();
    for (const auto& item : definition["items"]) {
        if (!item.is_object() || !item.contains("weapon")) continue;
        const WeaponProfile wp = WeaponProfile::parse(item["weapon"]);
        for (const auto& w : wp.warnings)
            out.push_back("item '" + item.value("id", std::string("?")) + "': " + w);
        if (declared)   // a project that declares its types: a name outside them is probably a typo
            for (const auto& part : wp.damage)
                if (part.typeSource == "unregistered")
                    out.push_back("item '" + item.value("id", std::string("?")) + "': damage type '" + part.type +
                                  "' is neither built-in nor declared in damageTypes (kept verbatim)");
    }
    for (const auto& item : definition["items"]) {   // H1: a second grip on a one-handed item is never used
        if (!item.is_object() || !item.contains("held") || !item["held"].is_object()) continue;
        const auto& h = item["held"];
        if (h.value("hands", 0) == 1 && h.contains("secondGrip"))
            out.push_back("item '" + item.value("id", std::string("?")) +
                          "': held.secondGrip is ignored because held.hands is 1");
    }
    return out;
}

std::pair<bool, std::string> GameDefinitionLoader::validate(const json& definition) {
    if (!definition.is_object()) {
        return {false, "Game definition must be a JSON object"};
    }
    if (definition.contains("damageTypes") && !definition["damageTypes"].is_array())
        return {false, "damageTypes must be an array of names or {\"id\", \"label\", \"aliases\"} objects"};
    const DamageTypeRegistry::Scope damageTypes(definition);   // weapon blocks below parse against these

    // "render" (RenderCoordinator::applyRenderSettings): a distance that is not a number >= 0 is refused; unknown
    // keys are load-time warnings.
    if (definition.contains("render")) {
        if (!definition["render"].is_object()) return {false, "render must be an object"};
        for (const char* k : {"characterShadowDistance", "characterCullDistance", "characterLod1Distance",
                              "characterLod2Distance"}) {
            const auto& r = definition["render"];
            if (r.contains(k) && !(r[k].is_number() && r[k].get<float>() >= 0.0f))
                return {false, std::string("render.") + k + " must be a number >= 0 metres (got " + r[k].dump() + ")"};
        }
        const auto& r = definition["render"];
        if (r.contains("maxPointLights") && !(r["maxPointLights"].is_number_integer() &&
                                              r["maxPointLights"].get<int>() >= 0 && r["maxPointLights"].get<int>() <= 32))
            return {false, "render.maxPointLights must be an integer 0-32 (got " + r["maxPointLights"].dump() + ")"};
    }

    // Ecology switches (feedback 2026-12-28 LOTR_FOFTR): world.ecology / world.fauna are booleans inside "world";
    // world.flora is a boolean or a tuning object. Anywhere else they were silently ignored.
    for (const char* k : {"ecology", "flora", "fauna"})
        if (definition.contains(k))
            return {false, std::string("'") + k + "' belongs inside \"world\" (world." + k +
                               ": false); at the top level it is not read"};
    if (definition.contains("world") && definition["world"].is_object()) {
        const auto& w = definition["world"];
        for (const char* k : {"ecology", "fauna"})
            if (w.contains(k) && !w[k].is_boolean())
                return {false, std::string("world.") + k + " must be true or false (got " + w[k].dump() + ")"};
        if (w.contains("flora") && !w["flora"].is_boolean() && !w["flora"].is_object())
            return {false, "world.flora must be true, false or a tuning object (got " + w["flora"].dump() + ")"};
    }

    // Item weapon blocks: a bad value of an implemented key is an error (unknown keys are warnings, see
    // weaponWarnings). docs/WeaponProperties.md.
    if (definition.contains("items") && definition["items"].is_array()) {
        const auto& items = definition["items"];
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!items[i].is_object() || !items[i].contains("weapon")) continue;
            const WeaponProfile wp = WeaponProfile::parse(items[i]["weapon"]);
            if (!wp.errors.empty())
                return {false, "items[" + std::to_string(i) + "] ('" + items[i].value("id", std::string("?")) +
                               "'): " + wp.errors.front()};
        }
        // "use" blocks (core/ItemUse.h): a malformed value is refused with the reason.
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!items[i].is_object() || !items[i].contains("use")) continue;
            std::vector<std::string> problems;
            ItemUseDef::fromJson(items[i]["use"], &problems);
            if (!items[i]["use"].is_object()) problems.push_back("use must be an object like {\"heal\": 20}");
            if (!problems.empty())
                return {false, "items[" + std::to_string(i) + "] ('" + items[i].value("id", std::string("?")) +
                               "'): " + problems.front()};
        }
        // H1 hands keys (docs/HandAttachments.md): a malformed value is refused with the reason.
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!items[i].is_object() || !items[i].contains("held") || !items[i]["held"].is_object()) continue;
            const auto& h = items[i]["held"];
            const std::string at = "items[" + std::to_string(i) + "] ('" + items[i].value("id", std::string("?")) + "'): ";
            if (h.contains("hands") && !(h["hands"].is_number_integer() &&
                                         (h["hands"].get<int>() == 1 || h["hands"].get<int>() == 2)))
                return {false, at + "held.hands must be 1 or 2 (got " + h["hands"].dump() + ")"};
            if (h.contains("secondGrip")) {
                const auto& g = h["secondGrip"];
                const bool ok = (g.is_string() && g.get<std::string>() == "auto") ||
                                (g.is_array() && g.size() == 3 && g[0].is_number() && g[1].is_number() && g[2].is_number());
                if (!ok) return {false, at + "held.secondGrip must be [x, y, z] (metres, template frame) or \"auto\" (got " +
                                        g.dump() + ")"};
            }
            if (h.contains("secondGripDistance") &&
                !(h["secondGripDistance"].is_number() && h["secondGripDistance"].get<double>() > 0.0))
                return {false, at + "held.secondGripDistance must be a positive number of metres (got " +
                                h["secondGripDistance"].dump() + ")"};
            if (h.contains("secondGripTolerance") &&
                !(h["secondGripTolerance"].is_number() && h["secondGripTolerance"].get<double>() > 0.0))
                return {false, at + "held.secondGripTolerance must be a positive number of metres (got " +
                                h["secondGripTolerance"].dump() + ")"};
            // H2 off-hand grip keys.
            if (h.contains("offGripBone") && !(h["offGripBone"].is_string() && !h["offGripBone"].get<std::string>().empty()))
                return {false, at + "held.offGripBone must be a bone name (got " + h["offGripBone"].dump() + ")"};
            for (const char* key : {"offGripOffset", "offGripEulerDeg"}) {
                if (!h.contains(key)) continue;
                const auto& v = h[key];
                if (!(v.is_array() && v.size() == 3 && v[0].is_number() && v[1].is_number() && v[2].is_number()))
                    return {false, at + "held." + key + " must be [x, y, z] (got " + v.dump() + ")"};
            }
        }
    }

    // Validate world section
    if (definition.contains("world")) {
        const auto& world = definition["world"];
        if (!world.is_object()) return {false, "'world' must be an object"};
        if (world.contains("type")) {
            if (!world["type"].is_string()) return {false, "'world.type' must be a string"};
            const std::string raw = world["type"].get<std::string>();
            const std::string type = normalizeWorldType(raw);
            if (type != "Random" && type != "Perlin" && type != "Flat" && type != "Mountains" &&
                type != "Caves" && type != "City" && type != "Empty") {
                return {false, "Invalid world type: " + raw +
                               " (expected Perlin, Mountains, Flat, Caves, City, Random or Empty)"};
            }
        }
    }

    // Validate NPCs
    if (definition.contains("npcs")) {
        if (!definition["npcs"].is_array()) return {false, "'npcs' must be an array"};
        for (size_t i = 0; i < definition["npcs"].size(); i++) {
            const auto& npc = definition["npcs"][i];
            if (!npc.contains("name") || !npc["name"].is_string()) {
                return {false, "NPC at index " + std::to_string(i) + " missing 'name'"};
            }
            if (npc.contains("offHand") && !(npc["offHand"].is_string() && !npc["offHand"].get<std::string>().empty()))
                return {false, "NPC at index " + std::to_string(i) + " offHand must be an item id (got " +
                               npc["offHand"].dump() + ")"};
            if (npc.contains("follow")) {
                const std::string prefix = "NPC at index " + std::to_string(i) + " follow";
                if (npc.value("behavior", std::string("idle")) != "follow")
                    return {false, prefix + " requires behavior 'follow'"};
                if (!npc["follow"].is_object())
                    return {false, prefix + " must be an object"};
                const auto& follow = npc["follow"];
                if (follow.contains("target") && !follow["target"].is_string())
                    return {false, prefix + ".target must be a string"};
                for (const char* key : {"distance", "repathDistance", "teleportDistance",
                                        "lateralOffset", "trailingOffset"}) {
                    if (follow.contains(key) && !follow[key].is_number())
                        return {false, prefix + "." + key + " must be numeric"};
                }
                const float distance = follow.value("distance", 3.0f);
                const float repath = follow.value("repathDistance", 1.0f);
                const float teleport = follow.value("teleportDistance", 40.0f);
                const float lateral = follow.value("lateralOffset", 0.0f);
                const float trailing = follow.value("trailingOffset", 0.0f);
                if (distance < 0.25f || distance > 10.0f)
                    return {false, prefix + ".distance must be in [0.25, 10]"};
                if (repath < 0.25f || repath > 10.0f)
                    return {false, prefix + ".repathDistance must be in [0.25, 10]"};
                if (teleport < 5.0f || teleport > 200.0f)
                    return {false, prefix + ".teleportDistance must be in [5, 200]"};
                if (lateral < -10.0f || lateral > 10.0f)
                    return {false, prefix + ".lateralOffset must be in [-10, 10]"};
                if (trailing < 0.0f || trailing > 15.0f)
                    return {false, prefix + ".trailingOffset must be in [0, 15]"};
            }
        }
    }

    // Validate the world-level day/night block (G-165). Refused, not clamped: a zero-second day
    // or a 25 o'clock start is an authoring mistake, and clamping would hide it as a strobing or
    // mis-set sky.
    if (definition.contains("dayNight")) {
        auto [ok, err] = DayNightSettings::validate(definition["dayNight"]);
        if (!ok) return {false, err};
    }
    if (definition.contains("weather")) {   // refused, not clamped (docs/Weather.md)
        auto [ok, err] = WeatherSettings::validate(definition["weather"]);
        if (!ok) return {false, err};
    }

    // Validate the play bounds (G-169). Refused, not clamped: an inverted or zero-area stage
    // would pin the player to one spot and look like a movement bug.
    if (definition.contains("playBounds")) {
        auto [ok, err] = PlayBounds::validate(definition["playBounds"]);
        if (!ok) return {false, err};
    }
    if (definition.contains("island_check"))
        if (std::string err = validateIslandCheck(definition["island_check"]); !err.empty()) return {false, err};
    // Authored ambient VFX (docs/AmbientVfx.md): the same rules the load applies.
    if (definition.contains("ambient_vfx"))
        if (std::string err = AmbientVfx::validate(definition["ambient_vfx"]); !err.empty()) return {false, err};

    // Validate player
    if (definition.contains("player")) {
        if (!definition["player"].is_object()) return {false, "'player' must be an object"};
        for (const char* k : {"spawnPoint", "spawn_point"})
            if (definition["player"].contains(k)) {
                const auto& sp = definition["player"][k];
                if (!sp.is_object() || !sp.contains("x") || !sp.contains("y") || !sp.contains("z") ||
                    !sp["x"].is_number() || !sp["y"].is_number() || !sp["z"].is_number())
                    return {false, std::string("'player.") + k + "' must be {x, y, z} in metres"};
            }
        const auto& pl = definition["player"];
        if (pl.contains("deathPolicy")) {
            const auto& dp = pl["deathPolicy"];
            if (!dp.is_string() || (dp != "respawn" && dp != "game_over" && dp != "script"))
                return {false, "'player.deathPolicy' must be \"respawn\", \"game_over\" or \"script\""};
        }
        if (pl.contains("respawnDelay") && (!pl["respawnDelay"].is_number() || pl["respawnDelay"].get<double>() < 0.0))
            return {false, "'player.respawnDelay' must be a number of seconds >= 0"};
    }
    if (definition.contains("progression") && definition["progression"].is_object() &&
        definition["progression"].contains("xp_thresholds")) {
        const std::string why = CharacterProgression::thresholdsError(definition["progression"]["xp_thresholds"]);
        if (!why.empty()) return {false, "'progression.xp_thresholds' " + why};
    }

    if (definition.contains("camera")) {
        if (!definition["camera"].is_object()) return {false, "'camera' must be an object"};
        const auto& camera = definition["camera"];
        if (camera.contains("compositionVolumes")) {
            if (!camera["compositionVolumes"].is_array())
                return {false, "'camera.compositionVolumes' must be an array"};
            for (size_t i = 0; i < camera["compositionVolumes"].size(); ++i) {
                const auto& volume = camera["compositionVolumes"][i];
                const std::string prefix = "Camera composition volume at index " + std::to_string(i);
                if (!volume.is_object() || !volume.contains("id") || !volume["id"].is_string() ||
                    !volume.contains("min") || !volume["min"].is_object() ||
                    !volume.contains("max") || !volume["max"].is_object())
                    return {false, prefix + " requires string id and object min/max"};
                for (const char* bound : {"min", "max"})
                    for (const char* axis : {"x", "y", "z"})
                        if (!volume[bound].contains(axis) || !volume[bound][axis].is_number())
                            return {false, prefix + "." + bound + " requires numeric x/y/z"};
                for (const char* axis : {"x", "y", "z"})
                    if (volume["max"][axis].get<float>() <= volume["min"][axis].get<float>())
                        return {false, prefix + " max must exceed min on every axis"};
                for (const char* key : {"distance", "pitch", "safeHeading", "headingInfluence",
                                        "blendDistance", "priority"})
                    if (volume.contains(key) && !volume[key].is_number())
                        return {false, prefix + "." + key + " must be numeric"};
                const float influence = volume.value("headingInfluence", 0.0f);
                if (influence < 0.0f || influence > 1.0f)
                    return {false, prefix + ".headingInfluence must be in [0, 1]"};
            }
        }
    }

    // Validate triggers (per-entry validation happens in TriggerSystem::addTrigger)
    if (definition.contains("triggers")) {
        if (!definition["triggers"].is_array()) return {false, "'triggers' must be an array"};
    }

    // Validate structures
    if (definition.contains("structures")) {
        if (!definition["structures"].is_array()) return {false, "'structures' must be an array"};
        for (size_t i = 0; i < definition["structures"].size(); i++) {
            const auto& s = definition["structures"][i];
            if (!s.contains("type") || !s["type"].is_string()) {
                return {false, "Structure at index " + std::to_string(i) + " missing 'type'"};
            }
            std::string stype = s["type"].get<std::string>();
            // Allow fill, template, place_voxel, and procedural structure types
            static const std::unordered_set<std::string> validTypes = {
                "fill", "template", "place_voxel", "heightfield",
                "house", "tavern", "tower", "wall", "room", "box",
                "staircase", "table", "chair", "counter", "bed"
            };
            if (validTypes.find(stype) == validTypes.end()) {
                return {false, "Invalid structure type '" + stype + "' at index " + std::to_string(i)};
            }
            if (stype == "heightfield") {   // the shape, without reading files (they resolve against the project at load)
                json probe = s;
                const bool hasFiles = probe.contains("heights_file") || probe.contains("material_map_file");
                if (hasFiles) {
                    probe.erase("heights_file");
                    probe.erase("material_map_file");
                    if (!probe.contains("heights") && probe.contains("size") && probe["size"].is_array() &&
                        probe["size"].size() == 2 && probe["size"][0].is_number_integer() &&
                        probe["size"][1].is_number_integer())
                        probe["heights"] = json::array();   // replaced below by a placeholder of the right length
                }
                if (hasFiles && probe["heights"].is_array() && probe["heights"].empty()) {
                    const size_t n = size_t(std::max(0, probe["size"][0].get<int>())) *
                                     size_t(std::max(0, probe["size"][1].get<int>()));
                    if (n <= VoxFound::kHeightfieldMaxSamples) probe["heights"] = json(std::vector<json>(n, nullptr));
                    if (probe.contains("material_palette") && !probe.contains("material_map")) probe.erase("material_palette");
                }
                VoxFound::HeightfieldSpec spec;
                const std::string e = VoxFound::parseHeightfield(probe, {}, spec);
                if (!e.empty()) return {false, e + " (structure at index " + std::to_string(i) + ")"};
                // its footprint must lie in the editable region world.from/to declares (inclusive chunks of 256
                // voxels): outside it the whole field is refused at load and the player falls (feedback 2026-12-20)
                int fx, fy, fz, tx, ty, tz;
                if (definition.contains("world") && definition["world"].is_object() &&
                    definition["world"].contains("from") && definition["world"].contains("to") &&
                    intXyz(definition["world"]["from"], fx, fy, fz) && intXyz(definition["world"]["to"], tx, ty, tz)) {
                    const int rx0 = std::min(fx, tx) * 256, rx1 = (std::max(fx, tx) + 1) * 256 - 1;
                    const int ry0 = std::min(fy, ty) * 256, ry1 = (std::max(fy, ty) + 1) * 256 - 1;
                    const int rz0 = std::min(fz, tz) * 256, rz1 = (std::max(fz, tz) + 1) * 256 - 1;
                    const int hx0 = spec.origin.x, hx1 = spec.origin.x + spec.w * spec.cell - 1;
                    const int hz0 = spec.origin.y, hz1 = spec.origin.y + spec.d * spec.cell - 1;
                    if (hx0 < rx0 || hx1 > rx1 || hz0 < rz0 || hz1 > rz1 || spec.baseY < ry0 || spec.baseY > ry1)
                        return {false, "heightfield at index " + std::to_string(i) + " spans voxels x [" +
                                std::to_string(hx0) + ", " + std::to_string(hx1) + "] z [" + std::to_string(hz0) +
                                ", " + std::to_string(hz1) + "] from base_y " + std::to_string(spec.baseY) +
                                ", outside the editable region world.from/to declares: voxels x [" +
                                std::to_string(rx0) + ", " + std::to_string(rx1) + "] y [" + std::to_string(ry0) +
                                ", " + std::to_string(ry1) + "] z [" + std::to_string(rz0) + ", " +
                                std::to_string(rz1) + "] (one chunk = 256 voxels = 32 m) - widen world.from/to"};
                }
            }
            // Unknown material names render as a magenta missing-texture
            // checkerboard at runtime — catch them here instead. Skipped when
            // the registry isn't populated (e.g. bare unit tests).
            if (s.contains("material") && s["material"].is_string()) {
                const auto& reg = MaterialRegistry::instance();
                const std::string mat = s["material"].get<std::string>();
                if (reg.getMaterialCount() > 0 && !mat.empty() && !reg.hasMaterial(mat)) {
                    return {false, "Unknown material '" + mat + "' in structure at index " +
                            std::to_string(i) + " (names are case-sensitive; see list_materials)"};
                }
            }
            if (s.contains("path") && !s["path"].is_string())
                return {false, "Structure path at index " + std::to_string(i) + " must be a string"};
            if (s.contains("navigation")) {
                const auto policy = navPolicy(s["navigation"]);
                const bool shaped = s["navigation"].is_string() || s["navigation"].is_object();
                if (!shaped || policy == NavSurfacePolicy::Inherit) {
                    return {false, "Structure navigation at index " + std::to_string(i) +
                                   " must specify surface 'include' or 'exclude'"};
                }
                glm::vec3 navLo, navHi;
                const bool inferable = stype == "fill" || stype == "place_voxel" ||
                    stype == "wall" || stype == "room" || stype == "box" ||
                    stype == "staircase" || stype == "table" || stype == "chair" ||
                    stype == "counter" || stype == "bed";
                if (!inferable && !explicitNavBounds(s, navLo, navHi))
                    return {false, "Structure navigation at index " + std::to_string(i) +
                                   " requires navigation.bounds because its extent cannot be inferred"};
            }
        }
    }

    if (definition.contains("navigation")) {
        const auto& nav = definition["navigation"];
        if (!nav.is_object()) return {false, "'navigation' must be an object"};
        if (nav.contains("materials")) {
            if (!nav["materials"].is_object())
                return {false, "'navigation.materials' must be an object"};
            for (const auto& [material, policyValue] : nav["materials"].items()) {
                if (navPolicy(policyValue) == NavSurfacePolicy::Inherit)
                    return {false, "Navigation material '" + material +
                                   "' must be 'include' or 'exclude'"};
            }
        }
    }


    if (definition.contains("lights")) {
        // Authored scene lights - applied by the host (Graphics::SceneLights; core does not depend on graphics).
        if (std::string bad = validateLights(definition["lights"]); !bad.empty())
            return {false, bad};
    }

    if (definition.contains("decals")) {
        if (!definition["decals"].is_array()) return {false, "'decals' must be an array"};
        std::set<std::string> ids;
        for (size_t i = 0; i < definition["decals"].size(); ++i) {
            DecalDef d;
            std::string why;
            if (!parseDecal(definition["decals"][i], d, why))
                return {false, "Decal at index " + std::to_string(i) + ": " + why};
            if (!ids.insert(d.id).second)
                return {false, "Decal at index " + std::to_string(i) + ": duplicate id '" + d.id + "'"};
        }
    }

    if (definition.contains("pickups")) {
        if (!definition["pickups"].is_array()) return {false, "'pickups' must be an array"};
        std::set<std::string> ids;
        for (size_t i = 0; i < definition["pickups"].size(); ++i) {
            std::string id;
            const std::string why = pickupProblem(definition["pickups"][i], &id);
            if (!why.empty()) return {false, "Pickup at index " + std::to_string(i) + ": " + why};
            if (!ids.insert(id).second)
                return {false, "Pickup at index " + std::to_string(i) + ": duplicate id '" + id + "'"};
        }
    }

    if (definition.contains("props")) {
        if (!definition["props"].is_array()) return {false, "'props' must be an array"};
        std::set<std::string> ids;
        for (size_t i = 0; i < definition["props"].size(); ++i) {
            PropDef d;
            std::string why;
            if (!parseProp(definition["props"][i], d, why))
                return {false, "Prop at index " + std::to_string(i) + ": " + why};
            if (!ids.insert(d.id).second)
                return {false, "Prop at index " + std::to_string(i) + ": duplicate id '" + d.id + "'"};
        }
    }

    if (definition.contains("doors")) {
        if (!definition["doors"].is_array()) return {false, "'doors' must be an array"};
        for (size_t i = 0; i < definition["doors"].size(); ++i) {
            const auto& door = definition["doors"][i];
            if (!door.is_object())
                return {false, "Door at index " + std::to_string(i) + " must be an object"};
            const std::string at = "Door at index " + std::to_string(i);
            // "position" and "origin" are the same field (the live register_door API calls it origin -
            // feedback 2026-12-16). Both given and different is an authoring mistake, refused.
            const bool hasPos = door.contains("position") && door["position"].is_object();
            const bool hasOrigin = door.contains("origin") && door["origin"].is_object();
            if (!hasPos && !hasOrigin)
                return {false, at + " missing 'position' (or 'origin') {x,y,z}"};
            if (hasPos && hasOrigin && door["position"] != door["origin"])
                return {false, at + " has both 'position' and 'origin' and they differ"};
            const std::string motion = door.value("motion", std::string("swing"));
            if (motion == "slide") {
                // Sliding / multi-leaf: "leaves": [{"template", "offset":{x,y,z}, "open":{x,y,z}}, ...] (metres, door frame)
                if (!door.contains("leaves") || !door["leaves"].is_array() || door["leaves"].empty())
                    return {false, at + ": a sliding door needs a non-empty 'leaves' array"};
                for (size_t k = 0; k < door["leaves"].size(); ++k) {
                    const auto& l = door["leaves"][k];
                    const std::string lat = at + " leaf " + std::to_string(k);
                    if (!l.is_object() || !l.contains("template") || !l["template"].is_string())
                        return {false, lat + " missing 'template'"};
                    if (!l.contains("open") || !l["open"].is_object())
                        return {false, lat + " missing 'open' (its travel {x,y,z} in metres)"};
                }
                if (door.contains("speed") && (!door["speed"].is_number() || door["speed"].get<double>() <= 0.0))
                    return {false, at + ": 'speed' must be a positive number (m/s)"};
            } else if (motion == "swing") {
                if (!door.contains("template") || !door["template"].is_string())
                    return {false, at + " missing 'template'"};
            } else {
                return {false, at + ": 'motion' must be \"swing\" or \"slide\""};
            }
        }
    }

    // "containers": world containers (LootContainerManager; editor + standalone). Each needs a stable id and a
    // position; ids are unique (they key the saved contents).
    if (definition.contains("containers")) {
        if (!definition["containers"].is_array()) return {false, "'containers' must be an array"};
        std::set<std::string> ids;
        for (size_t i = 0; i < definition["containers"].size(); ++i) {
            const auto& c = definition["containers"][i];
            const std::string at = "Container at index " + std::to_string(i);
            if (!c.is_object()) return {false, at + " must be an object"};
            if (!c.contains("id") || !c["id"].is_string() || c["id"].get<std::string>().empty())
                return {false, at + " missing 'id' (a stable id: it keys the saved contents)"};
            if (!ids.insert(c["id"].get<std::string>()).second)
                return {false, at + ": duplicate id '" + c["id"].get<std::string>() + "'"};
            if (!c.contains("position") || !c["position"].is_object())
                return {false, at + " missing 'position'"};
            if (c.contains("contents") && !c["contents"].is_array())
                return {false, at + ": 'contents' must be an array of {item, count}"};
            // Common misspellings were silently ignored, so the container loaded empty or with one of each item
            // (feedback 2026-12-28 skytest: "items" -> empty chest, "quantity" -> count 1).
            for (const char* wrong : {"items", "inventory", "loot", "content"})
                if (c.contains(wrong))
                    return {false, at + ": '" + std::string(wrong) + "' is not a container field - put the items in "
                                   "'contents': [{\"item\": id, \"count\": n}] (or name a loot table with 'loot_table')"};
            if (c.contains("contents"))
                for (size_t k = 0; k < c["contents"].size(); ++k) {
                    const auto& e = c["contents"][k];
                    const std::string ate = at + " contents[" + std::to_string(k) + "]";
                    if (!e.is_object()) return {false, ate + " must be an object {item, count}"};
                    if (e.value("item", e.value("id", std::string())).empty())
                        return {false, ate + " missing 'item' (the item id)"};
                    for (const char* wrong : {"quantity", "qty", "amount", "stack", "number"})
                        if (e.contains(wrong))
                            return {false, ate + ": '" + std::string(wrong) + "' is not read - the stack size is 'count'"};
                    if (e.contains("count") && (!e["count"].is_number_integer() || e["count"].get<int>() <= 0))
                        return {false, ate + ": 'count' must be a whole number above 0"};
                }
        }
    }

    return {true, ""};
}

// ============================================================================
// Main Load Entry Point
// ============================================================================

// Every scene transition's VISIBLE site (TransitionMarkers.h), placed once per load (factored out of load(): a switched
// boot that is not up yet runs it later, from applyDeferred -- docs/VoxelFoundationPlan.md D3c-1).
void GameDefinitionLoader::placeTransitionMarkers(const json& triggers, GameSubsystems& subsystems) {
    json definition = json::object();
    definition["triggers"] = triggers;
    // Every scene transition gets a VISIBLE site (TransitionMarkers.h): the prop is
    // placed here, once per load, at the region the trigger watches.
    if (subsystems.placedObjectManager) {
        int placed = 0, failed = 0, kept = 0;
        // What already stands in the world, so a reload never places a marker twice
        // (regen #16: two trapdoors on one cell, a waystone stacked on a waystone) and
        // furniture standing on a hatch is REPORTED rather than silently buried.
        std::vector<MarkerSiteBox> boxes;
        for (const auto& [oid, po] : subsystems.placedObjectManager->getAllObjects()) {
            // A structure's box is its whole building - a hatch INSIDE the tavern is
            // not "covered" by the tavern. Only props (furniture, markers) count.
            if (po.category == "structure") continue;
            boxes.push_back({oid, po.templateName, po.boundingMin, po.boundingMax});
        }
        for (const auto& m : planTransitionMarkers(definition["triggers"])) {
            if (const MarkerSiteBox* have = markerAlreadyPlaced(boxes, m)) {
                // A record whose voxels are gone (the site was rebuilt over it) is
                // stale: drop it and place afresh; otherwise keep the one we have.
                bool present = !subsystems.chunkManager;
                const auto& all = subsystems.placedObjectManager->getAllObjects();
                const auto recIt = all.find(have->id);
                if (subsystems.chunkManager && recIt != all.end() && recIt->second.placedAtMicro &&
                    subsystems.templateManager) {
                    // Its OWN cells, at its recorded pose: a floor slab built under a stale
                    // record must not count as the hatch (regen #17 false "present").
                    int total = 0;
                    const int n = subsystems.templateManager->countTemplateMicroPresent(
                        recIt->second.templateName, recIt->second.microAnchor, recIt->second.rotation, &total);
                    present = (n >= 0 && total > 0 && n * 2 >= total);
                    LOG_INFO("GameDefinitionLoader", "Transition marker '" + have->id + "' intact check: " +
                             std::to_string(n) + "/" + std::to_string(total) + " exposed own cells at micro (" +
                             std::to_string(recIt->second.microAnchor.x) + "," + std::to_string(recIt->second.microAnchor.y) +
                             "," + std::to_string(recIt->second.microAnchor.z) + ")");
                } else if (subsystems.chunkManager) {
                    const int mx = have->min.x * 9 + 4, mz = have->min.z * 9 + 4;
                    for (int my = have->min.y * 9; my < (have->max.y + 1) * 9 && !present; ++my)
                        present = subsystems.chunkManager->occupiedMicro(glm::ivec3(mx, my, mz));
                }
                if (present) {
                    ++kept;
                    for (const auto& ob : markerObstructions(boxes, m))
                        LOG_WARN("GameDefinitionLoader", "Transition marker '" + have->id +
                                 "' for trigger '" + m.triggerId + "' is covered by '" + ob + "'");
                    continue;
                }
                LOG_WARN("GameDefinitionLoader", "Transition marker '" + have->id + "' for trigger '" +
                         m.triggerId + "' has no exposed voxels left (built over or buried) - replacing it");
                subsystems.placedObjectManager->remove(have->id);
            }
            for (const auto& ob : markerObstructions(boxes, m))
                LOG_WARN("GameDefinitionLoader", "Transition marker for trigger '" + m.triggerId +
                         "' at (" + std::to_string(m.position.x) + "," + std::to_string(m.position.z) +
                         ") is covered by '" + ob + "' - the site is obstructed");
            // Seat the prop on the REAL surface at its column, micro-precisely: a
            // storeroom floor is a sub-cube slab (feet 17.56), so a cube-aligned
            // trapdoor would float 0.44 m or sink under the slab. Scan the micro
            // column down from two cubes above the region floor; fall back to the
            // cube position when nothing is under it (world not loaded yet).
            std::string id;
            int topMicro = INT_MIN;
            if (subsystems.chunkManager) {
                const int mx = m.position.x * 9 + 4, mz = m.position.z * 9 + 4;
                for (int my = (m.position.y + 2) * 9; my >= (m.position.y - 2) * 9; --my)
                    if (subsystems.chunkManager->collidesMicro(glm::ivec3(mx, my, mz))) { topMicro = my; break; }   // §3.10
            }
            if (topMicro != INT_MIN)
                id = subsystems.placedObjectManager->placeTemplateMicro(
                    m.templateName, glm::ivec3(m.position.x * 9, topMicro + 1, m.position.z * 9), 0, "");
            else
                id = subsystems.placedObjectManager->placeTemplate(m.templateName, m.position, 0, "");
            if (id.empty()) {
                ++failed;
                LOG_WARN("GameDefinitionLoader", "Transition marker '" + m.templateName + "' for trigger '" +
                         m.triggerId + "' could not be placed at (" + std::to_string(m.position.x) + "," +
                         std::to_string(m.position.y) + "," + std::to_string(m.position.z) + ")");
            } else {
                ++placed;
                LOG_INFO("GameDefinitionLoader", "Transition marker '" + m.templateName + "' placed for trigger '" +
                         m.triggerId + "' at (" + std::to_string(m.position.x) + "," + std::to_string(m.position.y) +
                         "," + std::to_string(m.position.z) + ")" + (m.interact ? " [interact]" : ""));
            }
        }
        if (placed || failed || kept)
            LOG_INFO("GameDefinitionLoader", "Transition markers: " + std::to_string(placed) + " placed, " +
                     std::to_string(kept) + " already present, " + std::to_string(failed) + " failed");
    }
}

// A 1/8 m world template structure as a listable FIXTURE record (list_placed_objects / the outliner; feedback
// 2026-12-28: they listed 0). The world owns the voxels -- a fixture's remove() never clears the world. Skipped when a
// record for the same template already covers the spot (records persist with the world, so a reload must not double it).
static void registerSwitchedTemplateRecord(PlacedObjectManager* placed, const std::string& templateName, const json& r,
                                    int degrees) {
    if (!placed || !r.contains("bounds") || !r["bounds"].is_object()) return;
    const auto& b = r["bounds"];
    if (!b.contains("min") || !b.contains("max") || !b["min"].is_array() || !b["max"].is_array() ||
        b["min"].size() != 3 || b["max"].size() != 3)
        return;
    const glm::vec3 lo(b["min"][0].get<float>(), b["min"][1].get<float>(), b["min"][2].get<float>());
    const glm::vec3 hi(b["max"][0].get<float>(), b["max"][1].get<float>(), b["max"][2].get<float>());
    const glm::ivec3 cell(glm::floor(lo));
    for (const auto& id : placed->getAt(cell))
        if (const auto* o = placed->get(id); o && o->templateName == templateName) return;
    placed->registerFixture(templateName, lo, (((degrees % 360) + 360) % 360), cell, glm::ivec3(glm::ceil(hi)));
}

// D3c-1: the switched world's edit path (bound by VoxFoundWorld), its readiness, and the content deferred until it is up
namespace {
std::function<bool(const std::string&, const json&, json&)> s_switchedEditFn;
std::string templateNameOf(const json& s) {
    std::string name = s.value("template", "");
    if (name.empty() && s.contains("name") && s["name"].is_string()) {
        name = s["name"].get<std::string>();
        if (name.size() > 6 && name.compare(name.size() - 6, 6, ".voxel") == 0) name.resize(name.size() - 6);
    }
    if (name.empty() && s.contains("path") && s["path"].is_string())
        name = std::filesystem::path(s["path"].get<std::string>()).stem().string();
    return name;
}
}
/// A structure's name in island-check reports: its id, else template@position.
static std::string islandLabel(const json& s, const std::string& name, float x, float y, float z) {
    if (s.contains("id") && s["id"].is_string()) return s["id"].get<std::string>();
    char b[64];
    std::snprintf(b, sizeof(b), "@(%g, %g, %g)", x, y, z);
    return name + b;
}
void GameDefinitionLoader::setSwitchedEdit(std::function<bool(const std::string&, const json&, json&)> fn) {
    s_switchedEditFn = std::move(fn);
}
void GameDefinitionLoader::setSwitchedReady(bool ready) { s_switchedReady = ready; }
std::vector<std::string> GameDefinitionLoader::applyLocalization(const json& definition) {
    // A multi-scene game's root game.json never reaches load() (its scenes do, without the block), so the hosts call
    // this at the session start: a menu scene's "@key" text resolved nowhere (EndarSpire2 2026-12-27).
    auto& L = Localization::instance();
    const std::string projRes = AssetManager::instance().projectResourcesDir();
    if (definition.contains("localization") || !L.configured() || L.projectResourcesDir() != projRes)
        return L.configure(definition.value("localization", json::object()), "resources", projRes);
    return {};
}
bool GameDefinitionLoader::hasDeferred() { return s_deferred.has; }

bool GameDefinitionLoader::restageWaitsForFloor(const json& deferredStructures) {
    return (deferredStructures.is_array() || deferredStructures.is_object()) && !deferredStructures.empty();
}

json GameDefinitionLoader::applyDeferred() {
    if (!s_deferred.has) return {{"deferred", false}};
    Deferred d = std::move(s_deferred);
    s_deferred = Deferred{};
    struct ProgressEnd { ~ProgressEnd() { LoadProgress::instance().end(); } } progressEnd;   // load() left it open
    GameDefinitionResult r;
    if (d.structures.is_array() || d.structures.is_object()) loadStructures(d.structures, d.sub, r, d.islandCheck);
    if (d.doors.is_array()) loadDoors(d.doors, d.sub, r);
    if (d.pickups.is_array()) loadPickups(d.pickups, d.sub, r);
    if (!d.triggers.is_null()) placeTransitionMarkers(d.triggers, d.sub);
    int decalsRemoved = 0;
    if (d.decals.is_array() && d.sub.kinematicVoxelManager) {
        for (const auto& dj : d.decals) {
            DecalDef dd;
            std::string why;
            if (!parseDecal(dj, dd, why)) continue;   // already reported by load()
            why = decalPlacementProblem(dd);
            if (why.empty() || !removeDecal(*d.sub.kinematicVoxelManager, dd.id)) continue;
            ++decalsRemoved;
            r.warnings.push_back("Decal not placed: " + why);
            appendUnique(r.skippedSections, "decals");
            LOG_WARN("GameDefinitionLoader", "Decal not placed: {}", why);
        }
    }
    int restaged = 0;
    const bool waitForFloor = restageWaitsForFloor(d.structures);
    for (const auto& rs : d.restage) {
        Scene::Entity* e = nullptr;
        if (rs.player) e = d.sub.entityRegistry ? d.sub.entityRegistry->getEntity(rs.id) : nullptr;
        else if (d.sub.npcManager) e = d.sub.npcManager->getNPC(rs.id);
        if (!e) continue;
        e->setPosition(rs.pos);   // resets fall velocity and grounding
        // The structures' cells arrive over the next frames: hold the body until the floor under it exists, so it
        // cannot fall through before there is anything to stand on (an NPC landed 1.35 m low, feedback 2026-12-16).
        Scene::AnimatedVoxelCharacter* body = dynamic_cast<Scene::AnimatedVoxelCharacter*>(e);
        if (!body)
            if (auto* npc = dynamic_cast<Scene::NPCEntity*>(e)) body = npc->getAnimatedCharacter();
        // The spawn (before the world booted) set a hold too: with no structures still to arrive the world's
        // collision is in now, so end it. Left running, it froze a player authored 1 m above open ground for the
        // hold's whole 15 s (packaged smoke 2027-01-01). setPinned(false) on an unpinned body is exactly "end the
        // hold, unfreeze"; a pinned actor is left pinned.
        if (body) {
            if (waitForFloor) body->holdUntilGround();
            else if (!body->isPinned()) body->setPinned(false);
        }
        ++restaged;
    }
    if (restaged)
        LOG_INFO("GameDefinitionLoader", "Restaged {} character(s) at their authored positions now the world is in",
                 restaged);
    if (d.sub.triggerSystem) d.sub.triggerSystem->onEvent("game_started", {{"deferred", true}});
    const std::string deferredSummary = "Deferred world content applied on the switched world: " +
        std::to_string(r.structuresPlaced) + " structures (" + std::to_string(r.structuresAlreadyPresent) +
        " already in the saved world, " + std::to_string(r.structuresRemoved) + " removed), " +
        std::to_string(r.structuresFailed) + " failed, " +
        std::to_string(r.doorsPlaced) + " doors, " + std::to_string(r.pickupsPlaced) + " pickups placed (" +
        std::to_string(r.pickupsKept) + " kept)" +
        (decalsRemoved ? ", " + std::to_string(decalsRemoved) + " decal(s) removed (inside solid geometry)" : "");
    if (r.skippedSections.empty() && r.structuresFailed == 0)
        LOG_INFO("GameDefinitionLoader", deferredSummary);
    else
        LOG_WARN("GameDefinitionLoader", deferredSummary + " (PARTIAL; skipped=" +
                 json(r.skippedSections).dump() + ")");
    return {{"deferred", true}, {"structures_placed", r.structuresPlaced}, {"characters_restaged", restaged},
            {"structures_failed", r.structuresFailed},
            {"structures_already_present", r.structuresAlreadyPresent}, {"structures_removed", r.structuresRemoved},
            {"doors_placed", r.doorsPlaced}, {"pickups_placed", r.pickupsPlaced}, {"pickups_kept", r.pickupsKept},
            {"pickups_removed", r.pickupsRemoved}, {"decals_removed", decalsRemoved}, {"error", r.error},
            {"partial", !r.skippedSections.empty() || r.structuresFailed > 0}, {"warnings", r.warnings},
            {"skipped_sections", r.skippedSections}};
}

// Where a load was when an exception unwound it (the progress guard closes the progress record on the way out).
static nlohmann::json s_loadFailedAt;

GameDefinitionResult GameDefinitionLoader::load(const json& definition, GameSubsystems& subsystems) {
    // A malformed value deep in a definition must fail THIS load with where it was, not end the process: a json
    // type_error escaped the loader and the editor exited after minutes of structure placement, naming no field
    // (skytest 2026-12-28).
    try {
        return loadImpl(definition, subsystems);
    } catch (const std::exception& e) {
        const nlohmann::json at = s_loadFailedAt.is_object() ? s_loadFailedAt : LoadProgress::instance().json();
        s_loadFailedAt = nlohmann::json();
        GameDefinitionResult result;
        result.error = "loading '" + definition.value("name", std::string("Untitled Game")) + "' failed during " +
                       at.value("phase", std::string("start")) +
                       (at.value("item", std::string()).empty() ? std::string() : " (" + at.value("item", std::string()) + ")") +
                       ": " + e.what();
        LOG_ERROR("GameDefinitionLoader", result.error);
        if (LoadProgress::instance().active()) LoadProgress::instance().end();
        return result;
    }
}

GameDefinitionResult GameDefinitionLoader::loadImpl(const json& definition, GameSubsystems& subsystems) {
    GameDefinitionResult result;

    // Validate first
    auto [valid, validationError] = validate(definition);
    if (!valid) {
        result.error = validationError;
        return result;
    }

    std::string gameName = definition.value("name", "Untitled Game");
    LOG_INFO("GameDefinitionLoader", "Loading game definition: " + gameName);
    // Load progress for /api/status (LoadProgress.h): the loop is busy for the whole load, the API thread is not.
    LoadProgress::instance().begin(gameName);
    // Content deferred until the switched world boots keeps the load open (applyDeferred ends it).
    struct ProgressEnd {
        ~ProgressEnd() {
            if (std::uncaught_exceptions() > 0) s_loadFailedAt = LoadProgress::instance().json();
            if (s_deferred.has) LoadProgress::instance().phase("world boot (structures wait for it)");
            else LoadProgress::instance().end();
        }
    } progressEnd;

    // game.json "items" (the project's own item definitions) register BEFORE the player and NPCs: an NPC's
    // authored weapon resolves through the registry at spawn. The hosts registered them after load() returned,
    // so a project weapon was "not a registered item" for every NPC (feedback 2026-12-20). The later host call
    // replaces the same layer, so registering twice is harmless.
    // Only when the key is present: a multi-scene scene definition carries no "items" and must not clear them.
    if (definition.contains("items")) ItemRegistry::instance().applyProjectItems(definition["items"]);
    // Only when present, like "items": a scene definition (or a partial {"npcs": [...]} spawn load) carries no key
    // and must keep the game's root policy - it reset to true on every scene load (EndarSpire2 2026-12-31). The
    // hosts set the root value (default true) when a game starts.
    if (definition.contains("holdAcquiredItems"))
        Inventory::setHoldAcquiredItems(definition.value("holdAcquiredItems", true));
    // Project damage types (DamageTypeRegistry.h) before anything parses a weapon. Same presence rule as items.
    if (definition.contains("damageTypes"))
        for (const auto& e : DamageTypeRegistry::instance().load(definition["damageTypes"]))
            LOG_WARN("GameDefinitionLoader", "damageTypes: {}", e);

    // Localization catalogs (docs/Localization.md): <engine>/resources/locale + <project>/resources/locale and the
    // definition's "localization" block. A scene definition carries no block and keeps the game's configuration.
    for (const auto& w : applyLocalization(definition)) result.warnings.push_back("localization: " + w);

    // Navigation metadata is per definition/scene; never leak it across loads.
    if (subsystems.npcManager) {
        auto& metadata = subsystems.npcManager->navigationMetadata();
        metadata.clear();
        if (definition.contains("navigation") && definition["navigation"].is_object()) {
            const auto& materials = definition["navigation"].value("materials", json::object());
            if (materials.is_object())
                for (const auto& [material, policyValue] : materials.items())
                    metadata.setMaterialPolicy(material, navPolicy(policyValue));
        }
    }

    // Play bounds are per-scene state (G-169 / G-177), reset BEFORE the world loads: loadWorld
    // sets the REGION bounds from `world.from/to`, and the `playBounds` block further down sets
    // the authored override. (The first cut reset them after loadWorld and wiped the region.)
    if (subsystems.chunkManager) {
        subsystems.chunkManager->clearAuthoredPlayBounds();
        subsystems.chunkManager->clearRegionPlayBounds();
    }

    // Load each section in order: world → structures → player → camera → NPCs → story
    if (definition.contains("world")) {
        // The sea level the world generates against comes from the sibling "water" block — the
        // hydrology bake needs the SAME level the water runtime will fill to, or Priority-Flood
        // floods against the wrong outlet (perched hillside lakes; WaterPhysicalFeelPlan §2e).
        float bakeSeaLevelY = Core::kSeaLevelY;
        if (definition.contains("water") && definition["water"].is_object())
            bakeSeaLevelY = definition["water"].value("seaLevel", Core::kSeaLevelY);
        loadWorld(definition["world"], bakeSeaLevelY, subsystems, result);
        if (!result.error.empty()) return result;
    }

    if (definition.contains("structures")) {
        if (ChunkStreamingManager::todayWorldDisabled() && !s_switchedReady) {   // D3c-1: placed once the world is up
            s_deferred.has = true;
            s_deferred.structures = definition["structures"];
            s_deferred.islandCheck = definition.value("island_check", json());
            s_deferred.sub = subsystems;
            LOG_INFO("GameDefinitionLoader", "Structures deferred until the switched world is up");
        } else {
            loadStructures(definition["structures"], subsystems, result, definition.value("island_check", json()));
            if (!result.error.empty()) return result;
        }
    }

    // Render-only decals (core/Decals.h): they need no world, so never deferred. A LEVEL load replaces every decal an
    // earlier load of a definition placed (a reload must not leave the old set behind or double it). A partial
    // definition - set_npc_active / spawn_npc go through here as {"npcs":[...]} - must leave them alone: it wiped every
    // scene decal the moment a trigger spawned an NPC (feedback 2026-12-28 EndarSpire2, "Replaced 26 decal(s)").
    const bool levelLoad = definition.contains("world") || definition.contains("decals") || definition.contains("props");
    if (subsystems.kinematicVoxelManager && levelLoad) {
        const size_t cleared = clearDecals(*subsystems.kinematicVoxelManager);
        if (cleared) LOG_INFO("GameDefinitionLoader", "Replaced {} decal(s) from an earlier load", cleared);
    }
    if (definition.contains("decals")) {
        if (!subsystems.kinematicVoxelManager) {
            result.warnings.push_back("'decals' skipped: this host has no kinematic renderer");
            appendUnique(result.skippedSections, "decals");
        } else {
            for (const auto& dj : definition["decals"]) {
                DecalDef d;
                std::string why;
                if (parseDecal(dj, d, why) && addDecal(*subsystems.kinematicVoxelManager, d, why)) {
                    ++result.decalsPlaced;
                } else {
                    result.warnings.push_back("Decal not placed: " + why);
                    appendUnique(result.skippedSections, "decals");
                }
            }
            LOG_INFO("GameDefinitionLoader", "Decals: placed {} of {}", result.decalsPlaced, definition["decals"].size());
            if (s_deferred.has && !s_deferred.structures.is_null())
                s_deferred.decals = definition["decals"];   // re-checked once the structures are in
        }
    }

    // Movable props (core/Props.h): kinematic, so like decals they need no world and are never deferred; a load
    // replaces every prop an earlier load placed (a level load only, as for decals).
    if (subsystems.kinematicVoxelManager && levelLoad) {
        const size_t cleared = clearProps(*subsystems.kinematicVoxelManager);
        if (cleared) LOG_INFO("GameDefinitionLoader", "Replaced {} prop(s) from an earlier load", cleared);
    }
    if (definition.contains("props")) {
        if (!subsystems.kinematicVoxelManager || !subsystems.doorManager) {
            result.warnings.push_back("'props' skipped: this host has no kinematic renderer / template loader");
            appendUnique(result.skippedSections, "props");
        } else {
            for (const auto& pj : definition["props"]) {
                PropDef d;
                std::string why;
                if (parseProp(pj, d, why) && addProp(*subsystems.kinematicVoxelManager, *subsystems.doorManager, d, why)) {
                    ++result.propsPlaced;
                } else {
                    result.warnings.push_back("Prop not placed: " + why);
                    LOG_WARN("GameDefinitionLoader", "Prop not placed: {}", why);
                    appendUnique(result.skippedSections, "props");
                }
            }
            LOG_INFO("GameDefinitionLoader", "Props: placed {} of {}", result.propsPlaced, definition["props"].size());
        }
    }

    if (definition.contains("doors")) {
        if (ChunkStreamingManager::todayWorldDisabled() && !s_switchedReady) {
            s_deferred.has = true;
            s_deferred.doors = definition["doors"];
            s_deferred.sub = subsystems;
            LOG_INFO("GameDefinitionLoader", "Doors deferred until the switched world is up");
        } else {
            loadDoors(definition["doors"], subsystems, result);
            if (!result.error.empty()) return result;
        }
    }

    if (definition.contains("pickups")) {
        if (ChunkStreamingManager::todayWorldDisabled() && !s_switchedReady) {
            s_deferred.has = true;
            s_deferred.pickups = definition["pickups"];
            s_deferred.sub = subsystems;
            LOG_INFO("GameDefinitionLoader", "Pickups deferred until the switched world is up");
        } else {
            loadPickups(definition["pickups"], subsystems, result);
        }
    }

    if (definition.contains("player")) {
        loadPlayer(definition["player"], subsystems, result);
        if (!result.error.empty()) return result;
        if (ChunkStreamingManager::todayWorldDisabled() && !s_switchedReady && result.playerSpawned) {
            const auto& pd = definition["player"];
            const json pos = pd.value("position", json::object());
            s_deferred.has = true;
            s_deferred.sub = subsystems;
            float px = 16.0f, py = 20.0f, pz = 16.0f;
            readXyz(pos, px, py, pz, "player.position");
            s_deferred.restage.push_back({true, pd.value("id", std::string("player")), glm::vec3(px, py, pz)});
        }
    }

    if (definition.contains("camera")) {
        loadCamera(definition["camera"], subsystems, result);
    }

    // "sky": the celestial bodies (graphics/CelestialBody.h). Passed through unparsed for the
    // layering reason above; absent means the caller keeps the default sun + moon.
    if (definition.contains("sky")) {
        result.skyDefinition = definition["sky"];
        result.skyLoaded = true;
    }

    // "dayNight" (G-165): typed here, applied by the caller via DayNightCycle::applySettings()
    // for the same layering reason as sky. Absent means the caller keeps the cycle as it is -
    // which, for a shipped game, means OFF, so a game that wants a moving sun must say so.
    if (definition.contains("dayNight")) {
        auto [ok, err] = DayNightSettings::validate(definition["dayNight"]);
        if (!ok) { result.success = false; result.error = err; return result; }
        result.dayNightLoaded = parseDayNight(definition, result.dayNight);
    }
    // "weather" (docs/Weather.md): typed here, applied by the caller. Absent = the caller leaves
    // the weather as it is, which for a fresh engine is none at all.
    if (definition.contains("weather")) {
        auto [ok, err] = WeatherSettings::validate(definition["weather"]);
        if (!ok) { result.success = false; result.error = err; return result; }
        result.weatherLoaded = parseWeather(definition, result.weather);
    }

    // Play bounds (G-169): an authored box beats the region and the derived chunk extent. Reset
    // at the top of load(), so a scene without the key reverts and nothing leaks between scenes.
    if (definition.contains("playBounds")) {
        auto [ok, err] = PlayBounds::validate(definition["playBounds"]);
        if (!ok) { result.success = false; result.error = err; return result; }
        PlayBounds pb;
        PlayBounds::fromJson(definition["playBounds"], pb);
        if (subsystems.chunkManager) subsystems.chunkManager->setAuthoredPlayBounds(pb);
        result.playBoundsAuthored = true;
        LOG_INFO("GameDefinitionLoader", "Play bounds authored: x {}..{}, z {}..{}", pb.minX, pb.maxX, pb.minZ, pb.maxZ);
    }

    if (definition.contains("locations")) {
        loadLocations(definition["locations"], subsystems, result);
        if (!result.error.empty()) return result;
    }

    // Game-wide NPC defaults. "torch": who lights a torch in the dark (NpcTorchPolicy).
    if (definition.contains("npcDefaults") && definition["npcDefaults"].is_object() && subsystems.npcManager) {
        const auto& nd = definition["npcDefaults"];
        if (nd.contains("torch")) {
            TorchPolicy p = TorchPolicy::Default;
            const std::string t = nd["torch"].is_string() ? nd["torch"].get<std::string>() : std::string("?");
            if (NpcTorchPolicy::parse(t, p)) subsystems.npcManager->setDefaultTorchPolicy(p);
            else LOG_WARN("GameDefinitionLoader", "npcDefaults.torch '{}' is not night|dark|always|never - ignored", t);
        }
    }

    if (definition.contains("npcs")) {
        loadNPCs(definition["npcs"], subsystems, result);
        if (!result.error.empty()) return result;
        if (ChunkStreamingManager::todayWorldDisabled() && !s_switchedReady && definition["npcs"].is_array()) {
            for (const auto& nd : definition["npcs"]) {
                if (!nd.is_object() || !nd.contains("name") || !nd["name"].is_string()) continue;
                const json pos = nd.value("position", json::object());
                s_deferred.has = true;
                s_deferred.sub = subsystems;
                float px = 0.0f, py = 20.0f, pz = 0.0f;
                readXyz(pos, px, py, pz, "npcs[].position");
                s_deferred.restage.push_back({false, nd["name"].get<std::string>(), glm::vec3(px, py, pz)});
            }
        }
    }

    if (definition.contains("story")) {
        loadStory(definition["story"], subsystems, result);
        if (!result.error.empty()) return result;
    }

    // Declarative when/then triggers (win conditions, game-flow rules). A
    // definition that carries a "triggers" key REPLACES the active trigger set;
    // a definition without one leaves existing triggers alone (consistent with
    // the other optional sections).
    if (definition.contains("triggers") && subsystems.triggerSystem) {
        subsystems.triggerSystem->clear();
        int added = subsystems.triggerSystem->loadFromJson(definition["triggers"]);
        LOG_INFO("GameDefinitionLoader", "Triggers: loaded " + std::to_string(added));
        // docs/VoxelFoundationPlan.md D3c-1: a switched boot that is not up yet defers the markers (they write voxels)
        if (ChunkStreamingManager::todayWorldDisabled() && !s_switchedReady) {
            s_deferred.has = true;
            s_deferred.triggers = definition["triggers"];
            s_deferred.sub = subsystems;
        } else {
            placeTransitionMarkers(definition["triggers"], subsystems);
        }
    }

    result.success = true;
    // "game_started" (trigger event): the world content is in place. With nothing deferred that is now; a switched
    // boot still placing structures fires it from applyDeferred instead. Feedback 2026-12-17 (skytest): a scene-start
    // cinematic (camera pose, ride) waited on a 1 s timer, so the first frames showed the unposed rig.
    if (!s_deferred.has && subsystems.triggerSystem)
        subsystems.triggerSystem->onEvent("game_started", {{"game", gameName}, {"deferred", false}});
    const std::string summary = "Game definition loaded: " + gameName +
        " (chunks=" + std::to_string(result.chunksGenerated) +
        ", structures=" + std::to_string(result.structuresPlaced) +
        ", doors=" + std::to_string(result.doorsPlaced) +
        ", locations=" + std::to_string(result.locationsRegistered) +
        ", npcs=" + std::to_string(result.npcsSpawned) + ")";
    if (result.skippedSections.empty())
        LOG_INFO("GameDefinitionLoader", summary);
    else
        LOG_WARN("GameDefinitionLoader", summary + " (PARTIAL; skipped=" +
                 json(result.skippedSections).dump() + ")");

    return result;
}

// ============================================================================
// World Generation
// ============================================================================

void GameDefinitionLoader::loadWorld(const json& worldDef, float bakeSeaLevelY, GameSubsystems& sub,
                                     GameDefinitionResult& result) {
    if (!sub.chunkManager) {
        result.error = "ChunkManager not available for world generation";
        return;
    }

    const std::string typeStr = normalizeWorldType(worldDef.value("type", std::string("Perlin")));
    uint32_t seed = worldDef.value("seed", 0u);

    WorldGenerator::GenerationType genType = WorldGenerator::GenerationType::Perlin;
    if (typeStr == "Random") genType = WorldGenerator::GenerationType::Random;
    else if (typeStr == "Flat") genType = WorldGenerator::GenerationType::Flat;
    else if (typeStr == "Empty") genType = WorldGenerator::GenerationType::Empty;
    else if (typeStr == "Mountains") genType = WorldGenerator::GenerationType::Mountains;
    else if (typeStr == "Caves") genType = WorldGenerator::GenerationType::Caves;
    else if (typeStr == "City") genType = WorldGenerator::GenerationType::City;

    WorldGenerator generator(genType, seed);

    // Layer-0 imported heightmap (docs/TerrainGenerationV2.md P4): { "heightmap": { "dir": ... } }
    // drives base elevation from tools/middle_earth/import_terrain.py output (1:1 map → world).
    // Loaded once; shared (immutable) with the streaming generator below.
    std::shared_ptr<MapCoarseData> mapData;
    if (worldDef.contains("heightmap") && worldDef["heightmap"].contains("dir")) {
        std::string err;
        mapData = MapCoarseData::load(worldDef["heightmap"]["dir"].get<std::string>(), err);
        if (mapData) generator.setHeightmapSource(mapData);
        else LOG_ERROR("GameDefinitionLoader", "World: heightmap load failed: " + err);
    }

    // Apply terrain params
    if (worldDef.contains("params")) {
        auto& tp = generator.getTerrainParams();
        const auto& p = worldDef["params"];
        if (p.contains("heightScale")) tp.heightScale = p["heightScale"].get<float>();
        if (p.contains("frequency")) tp.frequency = p["frequency"].get<float>();
        if (p.contains("octaves")) tp.octaves = p["octaves"].get<int>();
        if (p.contains("persistence")) tp.persistence = p["persistence"].get<float>();
        if (p.contains("lacunarity")) tp.lacunarity = p["lacunarity"].get<float>();
        if (p.contains("caveThreshold")) tp.caveThreshold = p["caveThreshold"].get<float>();
        if (p.contains("stoneLevel")) tp.stoneLevel = p["stoneLevel"].get<float>();
        if (p.contains("climateFrequency")) tp.climateFrequency = p["climateFrequency"].get<float>();
    }
    // Sea level from the game.json "water" block (extracted by the caller) — set unconditionally
    // so the recipe snapshot below carries it and the bake floods against the right outlet.
    generator.getTerrainParams().seaLevelY = bakeSeaLevelY;

    // Per-world recipe (docs/WorldModel.md): the world DB is the source of truth for
    // generation tuning. If a recipe is stored, apply it (reproducible, immune to global
    // biomes.json edits); otherwise snapshot the current config (biomes.json + game.json params)
    // and persist it so future loads of this world are stable. Must run before generation +
    // streaming config so climateFrequency / biome tuning take effect.
    WorldRecipe recipe = generator.makeRecipe();
    {
        // docs/TreeSystemPlan.md §3.8 / phase 6: forge-v2 is the only flora generator (makeRecipe pins it); a game
        // definition's "floraGenerator" no longer chooses anything
        const std::string want = worldDef.value("floraGenerator", std::string());
        if (!want.empty() && want != "forge-v2")
            LOG_WARN("GameDefinitionLoader", "World: floraGenerator '" + want + "' ignored -- forge-v2 is the only flora "
                                             "generator (TreeSystemPlan phase 6)");
    }
    // Test-world flora override (game.json world.floraOverride): rewrite EVERY biome's flora
    // tuning before the recipe is persisted, so lab worlds (e.g. TreeLodLab's lone-oak plain)
    // are reproducible from their game definition alone — no hand-edited world.db. Keys:
    //   spacing (int), density (float), template (string — replaces all items with one
    //   template), keepLayers (bool, default false — extra vegetation bands dropped).
    // Like every recipe field, a stored recipe WINS on later loads: changing the override
    // requires regenerating the world (delete world.db), same contract as seaLevel.
    if (worldDef.contains("floraOverride") && worldDef["floraOverride"].is_object()) {
        const auto& fo = worldDef["floraOverride"];
        for (auto& b : recipe.biomes) {
            if (fo.contains("spacing")) b.floraSpacing = fo["spacing"].get<int>();
            if (fo.contains("density")) b.floraDensity = fo["density"].get<float>();
            if (fo.contains("template")) {
                b.flora.clear();
                b.flora.push_back({fo["template"].get<std::string>(), 1});
            }
            if (!fo.value("keepLayers", false)) b.extraLayers.clear();
        }
        LOG_INFO("GameDefinitionLoader", "World: floraOverride applied to " +
                 std::to_string(recipe.biomes.size()) + " biome tunes (test-world knob)");
    }
    // WorldForge params (docs/WorldForge.md): game.json world.worldforge → the recipe, so the
    // DB owns the plan config from first load. Presence of the block implies enabled unless it
    // says otherwise. Like every recipe field, a STORED recipe wins on later loads.
    if (worldDef.contains("worldforge") && worldDef["worldforge"].is_object()) {
        nlohmann::json wf = worldDef["worldforge"];
        if (!wf.contains("enabled")) wf["enabled"] = true;
        recipe.worldforge = WorldForgeParams::fromJson(wf);
        LOG_INFO("GameDefinitionLoader", "World: worldforge params from game.json (siteCount=" +
                 std::to_string(recipe.worldforge.siteCount) + ")");
    }
    // WaterCore.md 51.17: the bake's expensive inputs stored beside the world DB (a pure cache; set before any applyRecipe bakes)
    std::string bakeStorePath;
    if (WorldStorage* storage = sub.chunkManager ? sub.chunkManager->getWorldStorage() : nullptr)
        if (!storage->getDbPath().empty() && storage->getDbPath() != ":memory:") bakeStorePath = storage->getDbPath() + ".hydro";
    generator.setBakeStore(bakeStorePath);
    if (WorldStorage* storage = sub.chunkManager ? sub.chunkManager->getWorldStorage() : nullptr) {
        if (storage->hasMeta("recipe")) {
            recipe = WorldRecipe::fromJson(storage->getMeta("recipe"));
            // The stored recipe's sea level WINS over game.json: the terrain carve, seabed
            // materials and hydrology table were generated against it, and re-flooding an
            // existing world at a different level makes them all lie. Warn loudly instead.
            if (std::abs(recipe.seaLevelY - bakeSeaLevelY) > 0.01f)
                LOG_WARN("GameDefinitionLoader", "World: game.json water.seaLevel " +
                         std::to_string(bakeSeaLevelY) + " != world.db recipe seaLevelY " +
                         std::to_string(recipe.seaLevelY) +
                         " — using the recipe value (the terrain was generated against it). "
                         "Regenerate the world to change its sea level.");
            generator.applyRecipe(recipe);
            LOG_INFO("GameDefinitionLoader", "World: applied generation recipe from world.db");
            // TreeSystemPlan phase 6 (audit #2): a LEGACY recipe (no forge-v2 snapshot) was upgraded at apply -- persist
            // the upgrade's flora fields (the species table + map snapshot) so later loads never re-read today's
            // resource files; nothing else in the stored recipe changes
            if (recipe.floraLegacyUpgrade && generator.floraForgeV2()) {
                const WorldRecipe up = generator.makeRecipe();
                recipe.floraGenerator = up.floraGenerator;
                recipe.floraRegrowth = up.floraRegrowth;
                recipe.floraSpeciesJson = up.floraSpeciesJson;
                recipe.floraSpeciesMapJson = up.floraSpeciesMapJson;
                recipe.floraGeneratorVersion = up.floraGeneratorVersion;
                recipe.floraLegacyUpgrade = false;
                if (storage->setMeta("recipe", recipe.toJson()))
                    LOG_INFO("GameDefinitionLoader", "World: a pre-forge recipe upgraded to forge-v2 and persisted");
            }
        } else {
            recipe.type = typeStr;
            if (storage->setMeta("recipe", recipe.toJson()))
                LOG_INFO("GameDefinitionLoader", "World: synthesized + persisted generation recipe to world.db");
            // Fresh world: apply the just-synthesized recipe so the coarse model + hydrology
            // bake are rebuilt with the game.json params (climateFrequency, seaLevelY). The
            // ctor baked with defaults; without this the up-front generation would use that
            // stale bake while streamed chunks (applyRecipe'd below) use the correct one.
            generator.applyRecipe(recipe);
        }
    } else {
        // No world storage (ephemeral host / tests): still rebake with the game.json params.
        generator.applyRecipe(recipe);
    }
    // The recipe may own a different seed than game.json (the DB is the source of truth;
    // applyRecipe adopts recipe.seed) — everything downstream (streaming config, logs) must
    // use the seed the generator actually runs with.
    seed = generator.getSeed();

    // Streaming terrain (Phase 1b): chunks generate and evict around the player at runtime
    // past the up-front bounded region below. The region still generates (or loads) first
    // to guarantee solid ground at spawn; streaming extends beyond it with the same
    // generator type/seed/params, so the seam is continuous.
    //
    // STREAMED SURROUND IS THE NORM (2026-09-23, user: "some more high res terrain needs to
    // be generated around the current terrain even if the player cant reach it ... that
    // should also be the norm"). The region is the PLAY AREA (the PlayBounds wall); the
    // world continues past it with real voxel terrain to the residency radius and heightmap
    // far terrain to the horizon, so the player never sees the last chunk from inside.
    // Default ON for height-based terrain; `streaming: false` opts out EXPLICITLY. Random /
    // City / Custom keep the old default (their "surround" would be noise or void).
    const bool heightBased = (genType == WorldGenerator::GenerationType::Perlin ||
                             genType == WorldGenerator::GenerationType::Flat ||
                             genType == WorldGenerator::GenerationType::Mountains ||
                             genType == WorldGenerator::GenerationType::Caves);
    const bool streaming = worldDef.value("streaming", heightBased);
    result.streaming = streaming;
    if (!streaming) {
        // A REAL opt-out. The flag used to be sticky: nothing ever turned streaming off, so
        // after one streaming scene a later `streaming:false` scene still streamed, had no
        // play bounds and kept the residency hold.
        sub.chunkManager->configureStreamingGeneration(false);
        LOG_INFO("GameDefinitionLoader", "World: streaming terrain OFF (explicit or non-terrain type)");
    }
    if (streaming) {
        sub.chunkManager->configureStreamingGeneration(true, genType, seed);
        if (WorldGenerator* sg = sub.chunkManager->getStreamingGenerator()) {
            sg->getTerrainParams() = generator.getTerrainParams();
            sg->setBakeStore(bakeStorePath);   // 51.17 (an in-process cache hit after the up-front generator's bake)
            sg->applyRecipe(recipe);   // streamed chunks use the same per-world tuning
            if (mapData) sg->setHeightmapSource(mapData);  // after applyRecipe (which rebuilds coarse)
        }
        if (worldDef.contains("loadRadius"))
            sub.chunkManager->loadDistance = worldDef["loadRadius"].get<float>() * 32.0f;
        if (worldDef.contains("unloadRadius"))
            sub.chunkManager->unloadDistance = worldDef["unloadRadius"].get<float>() * 32.0f;
        // Keep hysteresis: unload must be comfortably beyond load or chunks thrash.
        if (sub.chunkManager->unloadDistance <= sub.chunkManager->loadDistance + 32.0f)
            sub.chunkManager->unloadDistance = sub.chunkManager->loadDistance + 64.0f;
        LOG_INFO("GameDefinitionLoader", "World: streaming terrain ENABLED (loadDist=" +
                 std::to_string(sub.chunkManager->loadDistance) + ", unloadDist=" +
                 std::to_string(sub.chunkManager->unloadDistance) + ")");
    }

    // Pre-baked / previously saved worlds: the DB already holds the terrain, so stop
    // here — config above (recipe, params, streaming generation, radii) is applied,
    // but regeneration would overwrite saved edits and is very slow.
    // docs/VoxelFoundationPlan.md step 7 D2: a project that boots switched never loads today's world -- and authors no
    // play bounds here either (the switched world sets its own at switch-on: none while streaming, else its region;
    // an authored box here clamped WaterBench_Coast's player to chunk (0,0,0)'s edge, D3-core run).
    if (ChunkStreamingManager::todayWorldDisabled()) {
        LOG_INFO("GameDefinitionLoader", "World: today's world disabled (the project boots switched) -- not loaded");
        return;
    }
    if (sub.skipTerrainGeneration) {
        LOG_INFO("GameDefinitionLoader", "World: config applied; terrain generation skipped (chunks already in DB)");
        return;
    }

    // Collect chunk coordinates (the region; kept by D4 -- it is world config, not today's Chunk store)
    std::vector<glm::ivec3> chunkCoords;
    if (worldDef.contains("chunks")) {
        for (const auto& c : worldDef["chunks"]) {
            chunkCoords.emplace_back(c.value("x", 0), c.value("y", 0), c.value("z", 0));
        }
    } else if (worldDef.contains("from") && worldDef.contains("to")) {
        int fx = 0, fy = 0, fz = 0, tx = 0, ty = 0, tz = 0;
        if (!intXyz(worldDef["from"], fx, fy, fz) || !intXyz(worldDef["to"], tx, ty, tz))
            LOG_ERROR("GameDefinitionLoader", "world from/to must be [x, y, z] or {x, y, z} chunk coordinates");
        for (int cx = std::min(fx, tx); cx <= std::max(fx, tx); cx++)
            for (int cy = std::min(fy, ty); cy <= std::max(fy, ty); cy++)
                for (int cz = std::min(fz, tz); cz <= std::max(fz, tz); cz++)
                    chunkCoords.emplace_back(cx, cy, cz);
    } else {
        chunkCoords.emplace_back(0, 0, 0);
    }

    if (chunkCoords.size() > 64) {
        result.error = "Too many chunks (max 64), got " + std::to_string(chunkCoords.size());
        return;
    }

    // The region is the play area (PlayBounds): whatever streams in around it, the wall stands at the authored rectangle.
    {
        int minCX = chunkCoords[0].x, maxCX = chunkCoords[0].x;
        int minCZ = chunkCoords[0].z, maxCZ = chunkCoords[0].z;
        for (const auto& cc : chunkCoords) {
            minCX = std::min(minCX, cc.x); maxCX = std::max(maxCX, cc.x);
            minCZ = std::min(minCZ, cc.z); maxCZ = std::max(maxCZ, cc.z);
        }
        sub.chunkManager->setRegionPlayBounds(PlayBounds::make(
            static_cast<float>(minCX * 32), static_cast<float>(minCZ * 32),
            static_cast<float>((maxCX + 1) * 32), static_cast<float>((maxCZ + 1) * 32)));
        sub.chunkManager->setRegionChunkCoords(chunkCoords);   // the exact block, all levels (G-181)
    }

    // Generating / DB-loading the region into today's Chunk objects went with D4: nothing else loads here.
    LOG_INFO("GameDefinitionLoader", "World: config applied (today's chunk store was deleted in D4; the switched world loads the terrain)");
}

// ============================================================================
// Structures
// ============================================================================

std::string GameDefinitionLoader::validateIslandCheck(const json& v) {
    if (v.is_null() || v.is_boolean()) return {};
    if (!v.is_object()) return "island_check must be false, true or {min_cells, max_listed}";
    for (auto it = v.begin(); it != v.end(); ++it) {
        if (it.key() != "min_cells" && it.key() != "max_listed")
            return "island_check: unknown key '" + it.key() + "' (known: min_cells, max_listed)";
        if (!it.value().is_number_integer() || it.value().get<int>() < (it.key() == "min_cells" ? 1 : 0))
            return "island_check." + it.key() + " must be an integer >= " + (it.key() == "min_cells" ? "1" : "0");
    }
    return {};
}

static json s_lastIslandCheck;   // the last load's island check (GET /api/world/island_check)

json GameDefinitionLoader::lastIslandCheck() { return s_lastIslandCheck; }

void GameDefinitionLoader::loadStructures(const json& structures, GameSubsystems& sub, GameDefinitionResult& result,
                                          const json& islandCfg) {
    if (!sub.chunkManager) {
        result.error = "ChunkManager not available for structure placement";
        return;
    }
    // ISLAND CHECK (core/voxfound/IslandCheck.h, feedback 2026-12-22 skytest): every grid-8 template this load places
    // (or finds already placed) records its cells; afterwards the pieces that touch nothing but air are reported.
    // On by default; game.json "island_check": false turns it off. Never refuses anything.
    const bool islandOn = ChunkStreamingManager::todayWorldDisabled() && s_switchedEditFn &&
                          !(islandCfg.is_boolean() && !islandCfg.get<bool>()) &&
                          validateIslandCheck(islandCfg).empty();
    if (islandOn) { json ir; s_switchedEditFn("island_record", {{"on", true}}, ir); }
    struct IslandRun {
        bool on; const json& cfg; GameDefinitionResult& res;
        ~IslandRun() {
            if (!on) return;
            json p = {{"min_cells", 1}, {"max_listed", 50}};
            if (cfg.is_object()) for (auto it = cfg.begin(); it != cfg.end(); ++it) p[it.key()] = it.value();
            json r;
            if (!s_switchedEditFn("island_check", p, r) || !r.value("success", false)) return;
            if (r.value("templates_recorded", 0) == 0) return;
            res.islandCheck = r;
            s_lastIslandCheck = r;
            s_lastIslandCheck["checked_at_load"] = LoadProgress::instance().active()
                                                       ? LoadProgress::instance().json().value("definition", std::string())
                                                       : std::string();
            const int n = r.value("islands", 0);
            LOG_INFO("GameDefinitionLoader", "Island check: {} template(s), {} cells, {} component(s), {} island(s), "
                     "{} allowed ({} ms)", r.value("templates_recorded", 0), r.value("cells_checked", 0),
                     r.value("components", 0), n, r.value("allowed_islands", 0), int(r.value("check_ms", 0.0)));
            if (n > 0) {
                std::string w = "Island check: " + std::to_string(n) + " template piece(s) touch nothing solid "
                                "(floating). Largest: ";
                for (const auto& i : r["listed"]) {
                    if (i.value("allowed", false)) continue;
                    w += std::to_string(i.value("cells", 0)) + " cells of " +
                         (i["templates"].empty() ? std::string("?") : i["templates"][0].get<std::string>()) +
                         ([&] { char b[64]; const json& g = i["gap_below_m"];
                            if (g.is_number()) std::snprintf(b, sizeof(b), ", %.2f m above solid", g.get<float>()); else std::snprintf(b, sizeof(b), ", nothing solid below within 64 m"); return std::string(b); })() +
                         ". Full list in island_check; allow_islands: true on a structure accepts its pieces.";
                    break;
                }
                res.warnings.push_back(w);
                LOG_WARN("GameDefinitionLoader", "{}", w);
            }
        }
    } islandRun{islandOn, islandCfg, result};

    // The definition ledger (switched world): each entry's key is its JSON (plus its occurrence, for identical
    // entries). Entries the saved world holds that game.json no longer has are removed first; the rest that it already
    // holds are not placed again (a restart over a saved world used to re-stamp every fill and template, and kept the
    // ones game.json had dropped - feedback 2026-12-17/18 skytest). If anything was removed, everything is placed
    // again (an overlapping survivor may have lost cells to the removal).
    std::vector<std::string> ledgerKeys;
    std::unordered_set<std::string> ledgerPresent;
    if (ChunkStreamingManager::todayWorldDisabled() && s_switchedEditFn) {
        std::unordered_map<std::string, int> seen;
        // A template entry's key also carries its file's contents: an edited template under the same entry is a
        // different placement - the old cells are removed and the new ones placed (feedback 2026-12-29 LOTR_FOFTR:
        // a corrected mesh at the same identity was never re-placed).
        std::unordered_map<std::string, uint64_t> fileHash;
        auto templateFileHash = [&](const json& st) -> uint64_t {
            if (!st.contains("template") || !st["template"].is_string()) return 0;
            const std::string path = resolveGrid8TemplatePath(st, sub);
            if (path.empty()) return 0;
            if (auto it = fileHash.find(path); it != fileHash.end()) return it->second;
            uint64_t h = 0;
            std::ifstream f(path, std::ios::binary);
            if (f) {
                h = 1469598103934665603ull;
                char buf[1 << 16];
                while (f.read(buf, sizeof buf) || f.gcount() > 0) {
                    for (std::streamsize i = 0; i < f.gcount(); ++i)
                        h = (h ^ static_cast<unsigned char>(buf[i])) * 1099511628211ull;
                    if (!f) break;
                }
            }
            fileHash[path] = h;
            return h;
        };
        json keep = json::array();
        for (const auto& s : structures) {
            uint64_t hsh = 1469598103934665603ull;
            for (unsigned char ch : s.dump()) hsh = (hsh ^ ch) * 1099511628211ull;
            if (const uint64_t fh = templateFileHash(s))
                for (int b = 0; b < 8; ++b) hsh = (hsh ^ ((fh >> (8 * b)) & 0xFF)) * 1099511628211ull;
            const std::string base = std::to_string(hsh);
            ledgerKeys.push_back(base + "#" + std::to_string(seen[base]++));
            keep.push_back(ledgerKeys.back());
        }
        json pr;
        if (s_switchedEditFn("definition_prune", {{"keep", keep}}, pr) && pr.value("success", false)) {
            result.structuresRemoved = static_cast<int>(pr.value("removed", json::array()).size());
            // Its listed fixture record goes with it (feedback 2026-12-30 LOTR_FOFTR: list_placed_objects kept the
            // old position and bounds after the template was replaced). Matched by template name and its old box.
            if (sub.placedObjectManager)
                for (const auto& rm : pr.value("removed", json::array())) {
                    if (rm.value("kind", std::string()) != "template" || !rm.contains("bounds")) continue;
                    const auto& b = rm["bounds"];
                    if (!b.contains("min") || !b["min"].is_array() || b["min"].size() != 3) continue;
                    const glm::ivec3 cell(glm::floor(glm::vec3(b["min"][0].get<float>(), b["min"][1].get<float>(),
                                                               b["min"][2].get<float>())));
                    const std::string name = rm.value("name", std::string());
                    std::string stem = std::filesystem::path(name).stem().string();
                    for (const auto& id : sub.placedObjectManager->getAt(cell))
                        if (const auto* o = sub.placedObjectManager->get(id);
                            o && (o->templateName == name || std::filesystem::path(o->templateName).stem().string() == stem)) {
                            sub.placedObjectManager->remove(id);
                            break;
                        }
                }
            if (result.structuresRemoved > 0)
                LOG_INFO("GameDefinitionLoader", "Removed {} structure(s) game.json no longer has ({} cells restored)",
                         result.structuresRemoved, pr.value("cells_restored", size_t(0)));
        }
        json lr;
        if (result.structuresRemoved == 0 && s_switchedEditFn("definition_ledger", json::object(), lr))
            for (const auto& k : lr.value("keys", json::array())) ledgerPresent.insert(k.get<std::string>());
    }
    // Progress (LoadProgress.h): a deferred structures pass runs outside load(), so it opens its own record.
    const bool ownProgress = !LoadProgress::instance().active();
    if (ownProgress) {   // named after the load() that deferred them (it ended when it returned)
        const json last = LoadProgress::instance().json();
        LoadProgress::instance().begin(last.contains("last") ? last["last"].value("definition", std::string("?")) +
                                                                   " (deferred structures)"
                                                             : std::string("deferred structures"));
    }
    LoadProgress::instance().phase("structures", structures.size());
    // Bulk load (feedback 2026-12-26 skytest): a definition's placements are not undoable edits. Recording each
    // template's box for undo was 119 s of a 202 s, 203-template load. The history is cleared: an undo recorded
    // before the load would write its old cells back over the loaded world.
    const bool bulk = ChunkStreamingManager::todayWorldDisabled() && s_switchedEditFn;
    if (bulk) { json br; s_switchedEditFn("bulk_load", {{"on", true}}, br); }
    struct BulkEnd {
        bool on, own;
        ~BulkEnd() {
            if (on) { json br; s_switchedEditFn("bulk_load", {{"on", false}}, br); }
            if (own) LoadProgress::instance().end();
        }
    } bulkEnd{bulk, ownProgress};
    size_t structureIndex = 0;
    for (const auto& s : structures) {
        const std::string ledgerKey = structureIndex < ledgerKeys.size() ? ledgerKeys[structureIndex] : std::string();
        {
            std::string what = s.value("type", std::string("?"));
            for (const char* k : {"id", "template", "name", "path", "heightfield"})
                if (s.contains(k) && s[k].is_string()) { what += " " + s[k].get<std::string>(); break; }
            LoadProgress::instance().item(what, structureIndex);
        }
        ++structureIndex;
        std::string stype = s["type"].get<std::string>();

        if (stype == "fill") {
            int x1 = 0, y1 = 0, z1 = 0, x2 = 0, y2 = 0, z2 = 0;
            if (!s.contains("from") || !s.contains("to") || !intXyz(s["from"], x1, y1, z1) ||
                !intXyz(s["to"], x2, y2, z2)) {
                result.structuresFailed++;
                LOG_ERROR("GameDefinitionLoader", "Skipping fill #{}: 'from' and 'to' must each be [x, y, z] or "
                          "{{x, y, z}}", structureIndex);
                continue;
            }
            std::string material = s.value("material", "");
            bool hollow = s.value("hollow", false);
            // "replace": true overwrites occupied voxels. Default fills only
            // place into empty air (addCube fails on occupied) — historically a
            // silent failure; we now count and log placed/failed either way.
            bool replace = s.value("replace", false);

            // Reject unknown materials loudly (they'd render as the magenta
            // missing-texture checkerboard). Registry-empty guard for bare tests.
            {
                const auto& reg = MaterialRegistry::instance();
                if (!material.empty() && reg.getMaterialCount() > 0 && !reg.hasMaterial(material)) {
                    LOG_ERROR("GameDefinitionLoader", "Skipping fill: unknown material '" + material +
                              "' (case-sensitive; see list_materials)");
                    continue;
                }
            }

            int minX = std::min(x1, x2), maxX = std::max(x1, x2);
            int minY = std::min(y1, y2), maxY = std::max(y1, y2);
            int minZ = std::min(z1, z2), maxZ = std::max(z1, z2);
            const glm::ivec3 navLo(minX, minY, minZ), navHi(maxX, maxY, maxZ);

            // "units": "voxel" = from/to are 1/8 m voxels (the canonical grid); default "cube" = metres.
            const std::string fillUnits = s.value("units", std::string("cube"));
            if (fillUnits != "cube" && fillUnits != "voxel") {
                result.structuresFailed++;
                result.warnings.push_back("Fill structure refused: units must be \"cube\" or \"voxel\" (got \"" +
                                          fillUnits + "\")");
                appendUnique(result.skippedSections, "structures");
                continue;
            }
            const bool fillVoxels = fillUnits == "voxel";
            const glm::ivec3 navLoV = fillVoxels ? glm::ivec3(glm::floor(glm::vec3(navLo) / 8.0f)) : navLo;
            const glm::ivec3 navHiV = fillVoxels ? glm::ivec3(glm::floor(glm::vec3(navHi) / 8.0f)) : navHi;

            int64_t volume = (int64_t)(maxX - minX + 1) * (maxY - minY + 1) * (maxZ - minZ + 1);
            if (volume > (fillVoxels ? 100000 * 512 : 100000)) {
                result.structuresFailed++;   // a refused fill is a failure, never a silent skip
                LOG_ERROR("GameDefinitionLoader", "Skipping fill #{}: volume {} cubes exceeds the 100,000-cube limit "
                          "per fill; split it into several fills", structureIndex, volume);
                continue;
            }

            if (ChunkStreamingManager::todayWorldDisabled()) {   // D3c-1: the switched world's fill (cube units)
                if (!ledgerKey.empty() && ledgerPresent.count(ledgerKey)) {   // the saved world already holds it
                    result.structuresPlaced++;
                    result.structuresAlreadyPresent++;
                    registerStructureNavigation(s, sub, &navLoV, &navHiV);
                    continue;
                }
                json r;
                json p = {{"x1", minX}, {"y1", minY}, {"z1", minZ}, {"x2", maxX}, {"y2", maxY}, {"z2", maxZ},
                          {"material", material.empty() ? std::string("Stone") : material},
                          {"hollow", hollow}, {"replace", replace}, {"units", fillUnits}};
                if (!ledgerKey.empty()) p["ledger_key"] = ledgerKey;
                if (s.contains("name") && s["name"].is_string()) p["ledger_name"] = s["name"];   // path clearance names it
                const bool ok = s_switchedEditFn && s_switchedEditFn("fill_region", p, r) && r.value("success", false);
                if (ok) {
                    result.structuresPlaced++;
                    registerStructureNavigation(s, sub, &navLoV, &navHiV);
                } else {
                    result.structuresFailed++;
                    result.warnings.push_back("Fill structure was not placed: " +
                                              r.value("error", std::string("switched-world fill failed")));
                    appendUnique(result.skippedSections, "structures");
                }
                LOG_INFO("GameDefinitionLoader", std::string("Fill structure on the switched world: ") +
                         (ok ? "placed " + std::to_string(r.value("placed", size_t(0))) + " voxels" : "FAILED " + r.dump()));
                continue;
            }
            // (Today's Chunk fill went with D4: only the switched world above places voxels.)
            LOG_WARN("GameDefinitionLoader", "Fill structure skipped: the switched world is not active (today's chunk store was deleted in D4)");
            continue;
        } else if (stype == "heightfield") {
            // Authored 1/8 m terrain / graded roads (core/voxfound/Heightfield.h). Files resolve against the
            // definition's folder, then its resources/.
            if (!ChunkStreamingManager::todayWorldDisabled() || !s_switchedEditFn) {
                result.structuresFailed++;
                result.warnings.push_back("Heightfield structure skipped: the switched world is not active");
                appendUnique(result.skippedSections, "structures");
                continue;
            }
            if (!ledgerKey.empty() && ledgerPresent.count(ledgerKey)) {   // the saved world already holds it
                result.structuresPlaced++;
                result.structuresAlreadyPresent++;
                continue;
            }
            namespace fs = std::filesystem;
            const fs::path defRoot = sub.definitionDirectory.empty() ? fs::current_path() : fs::path(sub.definitionDirectory);
            json p = {{"def", s}, {"base_dirs", json::array({defRoot.string(), (defRoot / "resources").string()})}};
            if (!ledgerKey.empty()) p["ledger_key"] = ledgerKey;
            if (s.contains("name") && s["name"].is_string()) p["ledger_name"] = s["name"];
            json r;
            const bool ok = s_switchedEditFn("paint_heightfield", p, r) && r.value("success", false);
            const std::string hid = s.value("id", std::string("heightfield"));
            if (ok) {
                result.structuresPlaced++;
            } else {
                result.structuresFailed++;
                result.warnings.push_back("Heightfield '" + hid + "' was not placed: " +
                                          r.value("error", std::string("switched-world placement failed")));
                appendUnique(result.skippedSections, "structures");
            }
            LOG_INFO("GameDefinitionLoader", "Heightfield '" + hid + "' on the switched world: " +
                     (ok ? "placed " + std::to_string(r.value("cells", size_t(0))) + " cells (" +
                               std::to_string(r.value("voxels_changed", size_t(0))) + " changed)"
                         : "FAILED " + r.dump()));
            continue;
        } else if (stype == "template") {
            std::string templateName = s.value("template", "");
            // "name" is what docs/GameCreationGuide.md has always shown ({"type":"template","name":"tree.voxel"}) -
            // it was silently refused as "no template name". Accepted, with or without the .voxel extension.
            if (templateName.empty() && s.contains("name") && s["name"].is_string()) {
                templateName = s["name"].get<std::string>();
                if (templateName.size() > 6 && templateName.compare(templateName.size() - 6, 6, ".voxel") == 0)
                    templateName.resize(templateName.size() - 6);
            }
            if (templateName.empty() && s.contains("path") && s["path"].is_string())
                templateName = std::filesystem::path(s["path"].get<std::string>()).stem().string();
            if (templateName.empty()) {
                LOG_WARN("GameDefinitionLoader", "Skipping template structure: no template name or path");
                result.structuresFailed++;
                continue;
            }
            float x = 0.0f, y = 0.0f, z = 0.0f;
            if (s.contains("position")) readXyz(s["position"], x, y, z, "structures[].position");
            bool isStatic = !s.value("dynamic", false);

            // The live 1/8 m world owns static structural templates. Route them
            // through the same grid-8-aware command as spawn_template instead
            // of ObjectTemplateManager, whose #grid parser is intentionally for
            // 27/81 kinematic item lattices. This also makes game.json capable
            // of placing an imported room with snap:false at an exact authored
            // elevation. `rotation` remains the loader's public degrees value;
            // the switched command consumes quarter turns.
            if (ChunkStreamingManager::todayWorldDisabled() && isStatic && !ledgerKey.empty() &&
                ledgerPresent.count(ledgerKey)) {   // the saved world already holds it (same entry, same template file)
                if (islandOn) {   // not painted again, but its cells still count for the island check
                    const int degrees = s.value("rotation", 0);
                    json p = {{"name", templateName}, {"position", {{"x", x}, {"y", y}, {"z", z}}},
                              {"rotation", (((degrees % 360) + 360) % 360) / 90}, {"snap", s.value("snap", true)},
                              {"reuse_existing", true}, {"dry_run", true}, {"island_record_dry", true},
                              {"island_label", islandLabel(s, templateName, x, y, z)},
                              {"allow_islands", s.value("allow_islands", false)}};
                    for (const char* k : {"allow_floating", "strict_grounding", "grounding_tolerance"})
                        if (s.contains(k)) p[k] = s[k];
                    const std::string resolvedPath = resolveGrid8TemplatePath(s, sub);
                    if (!resolvedPath.empty()) p["path"] = resolvedPath;
                    json r;
                    s_switchedEditFn("spawn_template", p, r);
                }
                result.structuresPlaced++;
                result.structuresAlreadyPresent++;
                registerStructureNavigation(s, sub);
                continue;
            }
            if (ChunkStreamingManager::todayWorldDisabled() && isStatic) {
                const int degrees = s.value("rotation", 0);
                const int quarterTurns = (((degrees % 360) + 360) % 360) / 90;
                json r;
                json p = {
                    {"name", templateName},
                    {"position", {{"x", x}, {"y", y}, {"z", z}}},
                    {"rotation", quarterTurns},
                    {"snap", s.value("snap", true)},
                    // A reload (or a cold boot over a saved world) finds the copy an earlier load placed: land on it,
                    // never on top of it (core/voxfound/TemplateSnap.h).
                    {"reuse_existing", true},
                };
                if (!ledgerKey.empty()) p["ledger_key"] = ledgerKey;
                // Grounding (core/voxfound/TemplateSnap.h, feedback 2026-12-21): passed through as authored.
                for (const char* k : {"allow_floating", "strict_grounding", "grounding_tolerance", "allow_islands"})
                    if (s.contains(k)) p[k] = s[k];
                p["island_label"] = islandLabel(s, templateName, x, y, z);
                const std::string resolvedPath = resolveGrid8TemplatePath(s, sub);
                if (!resolvedPath.empty()) p["path"] = resolvedPath;
                const bool ok = s_switchedEditFn &&
                                s_switchedEditFn("spawn_template", p, r) &&
                                r.value("success", false);
                if (ok) {
                    result.structuresPlaced++;
                    registerStructureNavigation(s, sub);
                    registerSwitchedTemplateRecord(sub.placedObjectManager, templateName, r, degrees);
                    if (r.contains("grounding") && r["grounding"].contains("problem"))
                        result.warnings.push_back("Template structure '" + templateName + "' at (" + std::to_string(x) + ", " +
                                                  std::to_string(y) + ", " + std::to_string(z) + "): grounding: " +
                                                  r["grounding"]["problem"].get<std::string>());
                } else {
                    result.structuresFailed++;
                    const std::string detail = r.value("error", std::string("switched-world placement failed"));
                    result.warnings.push_back("Template structure '" + templateName + "' was not placed: " + detail);
                    appendUnique(result.skippedSections, "structures");
                }
                // timing_ms: where a slow cold load spent its time (parse / expand / snap / paint), per template
                LOG_INFO("GameDefinitionLoader", std::string("Grid-8 template on the switched world: ") +
                         (ok ? "placed " + templateName + " (" + std::to_string(r.value("template_cells", size_t(0))) +
                                   " cells, timing_ms " + (r.contains("timing_ms") ? r["timing_ms"].dump() : "{}") + ")"
                             : "FAILED " + r.dump()));
                continue;
            }

            if (!sub.templateManager) {
                LOG_WARN("GameDefinitionLoader", "Skipping template structure: ObjectTemplateManager not available");
                continue;
            }

            // Use PlacedObjectManager if available for registry tracking
            bool spawned = false;
            if (sub.placedObjectManager) {
                int rot = s.value("rotation", 0);
                std::string parentId = s.value("parent_id", "");
                std::string objId = sub.placedObjectManager->placeTemplate(
                    templateName, glm::ivec3(static_cast<int>(x), static_cast<int>(y), static_cast<int>(z)),
                    rot, parentId);
                spawned = !objId.empty();
            } else {
                spawned = sub.templateManager->spawnTemplate(templateName, glm::vec3(x, y, z), isStatic);
            }

            if (spawned) {
                result.structuresPlaced++;
                registerStructureNavigation(s, sub);
                LOG_DEBUG("GameDefinitionLoader", "Template: spawned " + templateName);
            } else {
                result.structuresFailed++;
                LOG_WARN("GameDefinitionLoader", "Failed to spawn template: " + templateName);
            }

        } else if (stype == "house" || stype == "tavern") {
            // Generated buildings run the SAME engine pipeline as the API command
            // (Structure Generation v2 via StructureBuildService) — the legacy v1
            // composites were removed. Legacy params (width/depth/int stories) alias
            // onto a v2 typology; materials come from the style, not a palette.
            StructureBuildService::Deps deps;
            deps.chunkManager  = sub.chunkManager;
            deps.placedObjects = sub.placedObjectManager;
            deps.templates     = sub.templateManager;
            deps.locations     = sub.locationRegistry;
            deps.npcs          = sub.npcManager;
            nlohmann::json v2p = s.value("schema", std::string()) == "v2"
                ? s : StructureBuildService::aliasLegacyParams(s);
            nlohmann::json resp = StructureBuildService::buildV2(v2p, deps);
            if (resp.value("success", false)) {
                result.structuresPlaced++;
                registerStructureNavigation(s, sub);
                LOG_INFO("GameDefinitionLoader", stype + " (v2): placed " +
                         std::to_string(resp.value("placed", 0)) + " voxels, " +
                         std::to_string(resp.value("fixtures_spawned", 0)) + " fixtures");
                if (resp.contains("locations"))
                    result.locationsRegistered += static_cast<int>(resp["locations"].size());
            } else {
                LOG_WARN("GameDefinitionLoader", "Failed to build " + stype + " (v2): " +
                         resp.value("error", std::string("unknown error")));
            }

        } else if (stype == "tower") {
            LOG_WARN("GameDefinitionLoader", "'tower' was removed with the v1 composite "
                     "generators (no v2 typology yet) — build it from primitives (wall/"
                     "staircase) or a template instead. Skipped.");

        } else if (stype == "wall" || stype == "room" || stype == "box" ||
                   stype == "staircase" || stype == "table" || stype == "chair" ||
                   stype == "counter" || stype == "bed") {
            // Primitive placements — deterministic StructureGenerator primitives
            auto structure = StructureGenerator::generateFromJson(s);
            auto placement = StructureGenerator::place(sub.chunkManager, structure);

            if (placement.placed > 0) {
                result.structuresPlaced++;
                LOG_DEBUG("GameDefinitionLoader", stype + ": placed " + std::to_string(placement.placed) +
                          " voxels (" + std::to_string(placement.failed) + " failed)");

                // Register with PlacedObjectManager so it shows in World Outliner
                if (sub.placedObjectManager && !structure.voxels.empty()) {
                    glm::ivec3 bboxMin(INT_MAX), bboxMax(INT_MIN);
                    for (const auto& v : structure.voxels) {
                        bboxMin = glm::min(bboxMin, v.position);
                        bboxMax = glm::max(bboxMax, v.position);
                    }
                    glm::ivec3 pos = structure.voxels[0].position;
                    std::string parentId = s.value("parent_id", "");
                    sub.placedObjectManager->registerStructure(stype, pos, 0, bboxMin, bboxMax, parentId);
                }
                if (!structure.voxels.empty()) {
                    glm::ivec3 navLo(INT_MAX), navHi(INT_MIN);
                    for (const auto& v : structure.voxels) {
                        navLo = glm::min(navLo, v.position);
                        navHi = glm::max(navHi, v.position);
                    }
                    registerStructureNavigation(s, sub, &navLo, &navHi);
                }
            } else {
                LOG_WARN("GameDefinitionLoader", "Failed to place " + stype + " structure");
            }

            // Auto-register location markers
            if (sub.locationRegistry) {
                for (auto& loc : placement.locations) {
                    if (loc.id.empty()) {
                        // Generate an ID from the structure type and position
                        loc.id = stype + "_" + std::to_string(static_cast<int>(loc.position.x)) +
                                 "_" + std::to_string(static_cast<int>(loc.position.z));
                    }
                    Location regLoc;
                    regLoc.id = loc.id;
                    regLoc.name = loc.name;
                    regLoc.position = loc.position;
                    regLoc.radius = loc.radius;
                    regLoc.type = loc.type;
                    sub.locationRegistry->addLocation(regLoc);
                    result.locationsRegistered++;
                    LOG_DEBUG("GameDefinitionLoader", "Auto-registered location '" + loc.id + "' from " + stype);
                }
            }
        } else if (stype == "place_voxel") {
            int x = s.value("x", 0);
            int y = s.value("y", 0);
            int z = s.value("z", 0);
            std::string material = s.value("material", "Default");
            std::string subcubeType = s.value("subcube", ""); // "sub", "micro", or empty for full cube
            const glm::ivec3 navCell(x, y, z);

            bool ok = false;
            if (ChunkStreamingManager::todayWorldDisabled()) {   // D3c-1: the switched world (cube / subcube; micro refused)
                json r;
                json p = {{"x", x}, {"y", y}, {"z", z}, {"material", material}};
                std::string act = "place_voxel";
                if (subcubeType == "sub") {
                    act = "place_subcube";
                    p["sx"] = s.value("sx", 1); p["sy"] = s.value("sy", 1); p["sz"] = s.value("sz", 1);
                }
                ok = subcubeType != "micro" && s_switchedEditFn && s_switchedEditFn(act, p, r) && r.value("success", false);
                if (!ok) LOG_WARN("GameDefinitionLoader", "place_voxel structure not placed on the switched world" +
                                  std::string(subcubeType == "micro" ? " (microcube: no 1/8 m equivalent)" : ""));
                if (ok) {
                    result.structuresPlaced++;
                    registerStructureNavigation(s, sub, &navCell, &navCell);
                }
                continue;
            }
            // (Today's Chunk placement went with D4: only the switched world above places voxels.)
            LOG_WARN("GameDefinitionLoader", "place_voxel structure skipped: the switched world is not active");
        } else {
            LOG_WARN("GameDefinitionLoader", "Unknown structure type: " + stype);
        }
    }
}

// ============================================================================
// Authored kinematic doors
// ============================================================================

std::string GameDefinitionLoader::pickupProblem(const json& e, std::string* outId) {
    if (!e.is_object()) return "a pickups entry must be an object";
    if (!e.contains("item") || !e["item"].is_string() || e["item"].get<std::string>().empty())
        return "a pickups entry needs \"item\" (an item id)";
    const std::string item = e["item"].get<std::string>();
    glm::vec3 p;
    if (!readVec3(e.value("position", json()), p)) return "pickup '" + item + "' needs \"position\" {x,y,z} or [x,y,z]";
    for (const char* k : {"id", "yaw", "snap"})
        if (e.contains(k)) {
            const json& v = e[k];
            const bool ok = std::string(k) == "id" ? v.is_string() : std::string(k) == "yaw" ? v.is_number() : v.is_boolean();
            if (!ok) return "pickup '" + item + "': \"" + k + "\" has the wrong type";
        }
    for (auto it = e.begin(); it != e.end(); ++it) {
        static const std::set<std::string> known{"id", "item", "position", "yaw", "snap"};
        if (!known.count(it.key()))
            return "pickup '" + item + "': unknown field \"" + it.key() + "\" (fields: id, item, position, yaw, snap)";
    }
    if (outId) {
        *outId = e.value("id", std::string());
        if (outId->empty()) {
            char buf[96];
            std::snprintf(buf, sizeof(buf), "@%.3f,%.3f,%.3f", p.x, p.y, p.z);
            *outId = item + buf;
        }
    }
    return "";
}

void GameDefinitionLoader::loadPickups(const json& pickups, GameSubsystems& sub, GameDefinitionResult& result) {
    if (!pickups.is_array()) {
        result.warnings.push_back("\"pickups\" must be an array");
        LOG_WARN("GameDefinitionLoader", "{}", result.warnings.back());
        appendUnique(result.skippedSections, "pickups");
        return;
    }
    if (!sub.itemPropManager || !sub.placedObjectManager) {
        result.warnings.push_back("\"pickups\" skipped: this host has no item props");
        LOG_WARN("GameDefinitionLoader", "{}", result.warnings.back());
        appendUnique(result.skippedSections, "pickups");
        return;
    }
    auto& pom = *sub.placedObjectManager;
    // The prop placed for each pickup id (metadata "pickup_id").
    auto propFor = [&](const std::string& pid) -> std::string {
        for (const auto& [oid, obj] : pom.getAllObjects())
            if (obj.metadata.is_object() && obj.metadata.value("pickup_id", std::string()) == pid) return oid;
        return std::string();
    };
    std::set<std::string> wanted;
    for (const auto& e : pickups) {
        std::string pid;
        const std::string why = pickupProblem(e, &pid);
        if (!why.empty()) {
            result.warnings.push_back("Pickup not placed: " + why);
            LOG_WARN("GameDefinitionLoader", "{}", result.warnings.back());
            appendUnique(result.skippedSections, "pickups");
            continue;
        }
        if (!wanted.insert(pid).second) {
            result.warnings.push_back("Pickup not placed: id '" + pid + "' is used twice");
            LOG_WARN("GameDefinitionLoader", "{}", result.warnings.back());
            appendUnique(result.skippedSections, "pickups");
            continue;
        }
        const std::string sig = e.dump();   // any edit to the entry places it again
        const std::string had = pom.pickupLedgerSig(pid);
        if (had == sig) { ++result.pickupsKept; continue; }   // in the saved world, or the player took it
        if (!had.empty()) {   // edited: the old prop goes, the new one is placed
            const std::string old = propFor(pid);
            if (!old.empty() && sub.itemPropManager->removeProp(old)) ++result.pickupsRemoved;
        }
        glm::vec3 p;
        readVec3(e["position"], p);
        const std::string item = e["item"].get<std::string>();
        const std::string propId =
            sub.itemPropManager->spawnProp(item, p, e.value("yaw", 0.0f), e.value("snap", true));
        if (propId.empty()) {
            result.warnings.push_back("Pickup '" + pid + "' not placed: unknown or not holdable item '" + item +
                                      "', or its template is missing");
            LOG_WARN("GameDefinitionLoader", "{}", result.warnings.back());
            appendUnique(result.skippedSections, "pickups");
            continue;
        }
        pom.setMetadata(propId, "pickup_id", pid);
        pom.setPickupLedger(pid, sig);
        ++result.pickupsPlaced;
    }
    // Pickups an earlier load placed that the definition no longer has: their props go.
    for (const auto& pid : pom.pickupLedgerIds()) {
        if (wanted.count(pid)) continue;
        const std::string old = propFor(pid);
        if (!old.empty() && sub.itemPropManager->removeProp(old)) ++result.pickupsRemoved;
        pom.erasePickupLedger(pid);
    }
    LOG_INFO("GameDefinitionLoader", "Pickups: {} placed, {} kept (saved world or taken), {} removed",
             result.pickupsPlaced, result.pickupsKept, result.pickupsRemoved);
}

void GameDefinitionLoader::loadDoors(const json& doors, GameSubsystems& sub,
                                     GameDefinitionResult& result) {
    if (!sub.doorManager || !sub.placedObjectManager || !sub.templateManager) {
        const std::string warning =
            "Doors skipped: DoorManager, PlacedObjectManager, and ObjectTemplateManager are required";
        result.warnings.push_back(warning);
        appendUnique(result.skippedSections, "doors");
        LOG_WARN("GameDefinitionLoader", warning);
        return;
    }

    // A reload REPLACES the definition's doors (found live 2026-12-16: every reload stacked another copy of each
    // door in the same frame). Definition doors carry metadata "source_id"; doors made through the API do not
    // and are left alone.
    {
        std::vector<std::string> previous;
        for (const auto& [objectId, state] : sub.doorManager->getDoors()) {
            (void)state;
            const auto* po = sub.placedObjectManager->get(objectId);
            if (po && po->metadata.contains("source_id")) previous.push_back(objectId);
        }
        for (const auto& objectId : previous) {
            sub.doorManager->unregisterDoor(objectId);
            sub.placedObjectManager->remove(objectId);
        }
        if (!previous.empty())
            LOG_INFO("GameDefinitionLoader", "Replaced {} door(s) from an earlier load of the definition", previous.size());
    }

    auto v3 = [](const json& o) {
        return o.is_object() ? glm::vec3(o.value("x", 0.0f), o.value("y", 0.0f), o.value("z", 0.0f)) : glm::vec3(0.0f);
    };
    for (size_t i = 0; i < doors.size(); ++i) {
        const auto& d = doors[i];
        if (d.value("motion", std::string("swing")) == "slide") {
            // Sliding / multi-leaf door: leaves are 1/8 m templates (project templates_g8 first) translating in the
            // door's frame. The fixture is the door's addressable record (id, lock, persistence, interaction).
            const glm::vec3 origin = v3(d.contains("position") ? d["position"] : d.value("origin", json::object()));
            const int rotation = d.value("rotation", 0);
            std::vector<DoorLeafSpec> specs;
            for (const auto& l : d.value("leaves", json::array()))
                specs.push_back({l.value("template", std::string()), v3(l.value("offset", json::object())),
                                 v3(l.value("open", json::object()))});
            const std::string name = d.value("id", std::string("sliding_door"));
            const glm::ivec3 cell(glm::floor(origin));
            const std::string objectId =
                sub.placedObjectManager->registerFixture(name, origin, rotation, cell, cell + glm::ivec3(1));
            std::string why;
            if (objectId.empty() ||
                !sub.doorManager->registerSlidingDoor(objectId, origin, rotation, specs, d.value("speed", 1.0f), &why)) {
                if (!objectId.empty()) sub.placedObjectManager->remove(objectId);
                const std::string warning = "Door '" + name + "' (slide) not placed: " + why;
                result.warnings.push_back(warning);
                appendUnique(result.skippedSections, "doors");
                LOG_WARN("GameDefinitionLoader", warning);
                continue;
            }
            sub.placedObjectManager->setMetadata(objectId, "source_id", d.value("id", objectId));
            {
                const std::string key = d.value("keyItemId", std::string());
                sub.doorManager->setLocked(objectId, d.value("locked", false), &key, /*emitEvent=*/false);
            }
            sub.doorManager->setNpcAutoOpen(objectId, d.value("npcAutoOpen", false));
            if (d.value("open", false)) sub.doorManager->open(objectId);
            ++result.doorsPlaced;
            LOG_INFO("GameDefinitionLoader", "Door '{}': sliding, {} leaves, registered as '{}'", name, specs.size(),
                     objectId);
            continue;
        }
        const std::string templateName = d.value("template", "");
        const auto* tmpl = sub.templateManager->getTemplate(templateName);
        if (!tmpl) {
            LOG_WARN("GameDefinitionLoader", "Door {}: template '{}' not found", i, templateName);
            continue;
        }

        // Definitions normally reach PlacedObjectManager through editor startup.
        // Standalone-authored doors must install them here so their handle is a
        // real InteractionManager target in the packaged game too.
        sub.placedObjectManager->registerTemplateDefs(templateName, tmpl->interactionPoints);
        const json& p = d.contains("position") ? d["position"] : d["origin"];   // validated: one of them exists
        const glm::vec3 hinge(p.value("x", 0.0f), p.value("y", 0.0f), p.value("z", 0.0f));
        const int rotation = d.value("rotation", 0);
        const std::string objectId =
            sub.placedObjectManager->registerKinematicTemplate(templateName, hinge, rotation);
        if (objectId.empty()) {
            LOG_WARN("GameDefinitionLoader", "Door {}: could not register fixture", i);
            continue;
        }
        if (!sub.doorManager->registerDoor(objectId, templateName, hinge, rotation,
                                            d.value("openAngle", 90.0f),
                                            d.value("swingSpeed", 120.0f),
                                            d.value("thickness", 2))) {
            sub.placedObjectManager->remove(objectId);
            continue;
        }
        sub.placedObjectManager->setMetadata(objectId, "source_id", d.value("id", objectId));
        {
            const std::string key = d.value("keyItemId", std::string());
            sub.doorManager->setLocked(objectId, d.value("locked", false), &key, /*emitEvent=*/false);
        }
        sub.doorManager->setNpcAutoOpen(objectId, d.value("npcAutoOpen", false));
        if (d.value("open", false)) sub.doorManager->open(objectId);
        ++result.doorsPlaced;
        LOG_INFO("GameDefinitionLoader", "Door '{}': registered as '{}'", d.value("id", objectId), objectId);
    }
}

// ============================================================================
// Player
// ============================================================================

void GameDefinitionLoader::loadPlayer(const json& playerDefIn, GameSubsystems& sub, GameDefinitionResult& result) {
    if (!sub.entitySpawner) {
        LOG_WARN("GameDefinitionLoader", "Skipping player: no entity spawner configured");
        return;
    }
    // A chosen appearance (EndarSpire2 2027-01-01): "appearances" {id: animFile | {animFile, ...visual keys}} and
    // "appearanceVariable" (a story string, e.g. set by a character-creation menu). When the variable names an
    // entry, that entry's keys replace the player's animFile / visual keys for this load; an unknown id warns and keeps
    // the authored look. Applied where the player is spawned, so a choice made in a menu scene shows in the next scene.
    json playerDef = playerDefIn;
    std::string appearanceApplied;
    if (playerDefIn.contains("appearances") && playerDefIn["appearances"].is_object()) {
        const std::string var = playerDefIn.value("appearanceVariable", std::string("player_appearance_id"));
        std::string chosen;
        if (sub.storyEngine)
            if (const auto* v = sub.storyEngine->getWorldState().getVariable(var))
                if (auto s = std::get_if<std::string>(&v->value)) chosen = *s;
        if (!chosen.empty()) {
            const auto& table = playerDefIn["appearances"];
            if (!table.contains(chosen)) {
                result.warnings.push_back("player: appearance '" + chosen + "' (story variable '" + var +
                                          "') is not in player.appearances; the authored look is kept");
            } else {
                const auto& entry = table[chosen];
                if (entry.is_string()) {
                    playerDef["animFile"] = entry;
                    for (const char* k : {"race", "raceId", "appearance", "preset"}) playerDef.erase(k);
                } else if (entry.is_object()) {
                    if (entry.contains("animFile"))
                        for (const char* k : {"race", "raceId", "appearance", "preset"}) playerDef.erase(k);
                    for (auto it = entry.begin(); it != entry.end(); ++it) playerDef[it.key()] = it.value();
                }
                appearanceApplied = chosen;
                LOG_INFO("GameDefinitionLoader", "Player appearance '{}' (story '{}'): {}", chosen, var,
                         playerDef.value("animFile", std::string("(visual keys)")));
            }
        }
    }

    std::string type = playerDef.value("type", "animated");
    float x = 16.0f, y = 20.0f, z = 16.0f;
    if (playerDef.contains("position")) {
        readXyz(playerDef["position"], x, y, z, "player.position");
    }
    // The respawn point: player.spawnPoint (validated as {x,y,z}), else where the player starts.
    result.playerSpawnPointSet = true;
    result.playerSpawnPoint = glm::vec3(x, y, z);
    for (const char* k : {"spawnPoint", "spawn_point"})
        if (playerDef.contains(k) && playerDef[k].is_object()) {
            const auto& sp = playerDef[k];
            result.playerSpawnPoint = glm::vec3(sp.value("x", x), sp.value("y", y), sp.value("z", z));
            result.playerSpawnPointAuthored = true;
        }
    // Race/appearance-aware players resolve through the shared visual path;
    // plain players keep the legacy default appearance + recolor.
    const bool hasVisualDef = playerDef.contains("race") || playerDef.contains("raceId") ||
                              playerDef.contains("appearance");
    std::string playerName = playerDef.value("id", "player");
    auto visual = CharacterVisualResolver::resolve(playerDef, playerName);

    // A definition loaded again into a running game (hot reload, load_game_definition) REUSES the player it already
    // has: spawning another left two players at the same spot, the old one keeping the id and the new one an
    // orphan "animated_N" (feedback 2026-12-16). The reused player moves to the definition's position and takes
    // its faction and appearance, exactly as a fresh one would.
    Scene::Entity* existing = sub.entityRegistry ? sub.entityRegistry->getEntity(playerName) : nullptr;
    Scene::Entity* entity = existing ? existing : sub.entitySpawner(type, glm::vec3(x, y, z), visual.animFile);
    if (existing && !appearanceApplied.empty())
        result.warnings.push_back("player: appearance '" + appearanceApplied + "' applies when the player is spawned "
                                  "(the next scene load); this reload reused the existing player's rig");
    if (existing) {
        existing->setPosition(glm::vec3(x, y, z));
        LOG_INFO("GameDefinitionLoader", "Player '{}' already exists: reused and moved to the definition's position",
                 playerName);
    }
    if (entity) {
        // FACTION for the player, same vocabulary as NPCs. Without this the
        // player is always UNALIGNED — which means hostile to everyone, so a
        // spectator standing near a battle gets cut down by both armies
        // (measured: the observer died mid-simulation while tagged "neutral"
        // in the game definition, because nothing read that tag).
        if (playerDef.contains("faction"))
            entity->setFaction(playerDef["faction"].get<std::string>());
        if (playerDef.contains("combat"))
            for (const auto& w : applyCombatTraits(entity, playerDef["combat"]))
                LOG_WARN("GameDefinitionLoader", "player: {}", w);

        // Apply appearance to animated characters
        if (type == "animated") {
            auto* animChar = dynamic_cast<Scene::AnimatedVoxelCharacter*>(entity);
            if (animChar) {
                // The character reads the ChunkManager for the play bounds (G-169) and the
                // streaming residency hold. The host's spawner never set it on the PLAYER (the
                // editor does so itself; NPCEntity does for NPCs), so the shipped player had
                // neither - the first green run of the edge wall fell off the farm exactly like
                // the red one, with the bounds reported correctly by the API.
                if (sub.chunkManager && !animChar->hasChunkManager())
                    animChar->setChunkManager(sub.chunkManager);
                // The structures this load (re)placed get their collision over the next frames: a reloaded
                // definition dropped every character through the floor it had just been put back on. Hold until
                // there is ground (released on the first frame there is; times out into a normal fall).
                animChar->holdUntilGround();
                // "ragdoll": true | {enabled, density, jointLimitScale, linearDamping, angularDamping} -- death goes to
                // a physics ragdoll instead of the death clip (feedback 2026-12-28).
                if (playerDef.contains("ragdoll")) {
                    std::string err;
                    if (!HostActions::applyRagdollConfig(playerDef["ragdoll"], *animChar, &err))
                        result.warnings.push_back("player: " + err);
                }
                if (hasVisualDef) {
                    // Full rebuild so proportions apply too (recolor alone
                    // silently dropped them).
                    animChar->setAppearance(visual.appearance);
                    animChar->rebuildWithAppearance(visual.appearance);
                } else if (!playerDef.contains("animFile")) {
                    animChar->setAppearance(Scene::CharacterAppearance{});
                    animChar->recolorFromAppearance();
                }   // an authored animFile keeps its own colours: the default palette repainted a custom rig red/blue
                    // by bone name, so it read as the generic humanoid (feedback 2026-12-20, EndarSpire2)
                // FSM state -> clip overrides (player.animationMapping, merged over the race's): the same
                // layer NPCs get. Without it a custom rig ran, attacked and died on its "idle" clip
                // (feedback 2026-12-20); only Walk looked right, because the default name is "walk".
                for (const auto& [state, clip] : visual.animationMapping)
                    animChar->setAnimationMapping(state, clip);
            }
        }

        // Register with optional custom ID
        std::string id = playerDef.value("id", "player");
        if (sub.entityRegistry && !existing) {
            sub.entityRegistry->registerEntity(entity, id, type);
        }
        result.playerSpawned = true;
        LOG_INFO("GameDefinitionLoader", "Player spawned: " + type + " at (" +
                 std::to_string(x) + ", " + std::to_string(y) + ", " + std::to_string(z) + ")");
    } else {
        LOG_WARN("GameDefinitionLoader", "Failed to spawn player entity: " + type);
    }
}

// ============================================================================
// Camera
// ============================================================================

void GameDefinitionLoader::loadCamera(const json& cameraDef, GameSubsystems& sub, GameDefinitionResult& result) {
    if (!sub.camera) {
        LOG_WARN("GameDefinitionLoader", "Skipping camera: Camera not available");
        return;
    }

    if (cameraDef.contains("position")) {
        float x = 50.0f, y = 50.0f, z = 50.0f;
        readXyz(cameraDef["position"], x, y, z, "camera.position");
        sub.camera->setPosition(glm::vec3(x, y, z));
    }

    if (cameraDef.contains("yaw")) {
        sub.camera->setYaw(cameraDef["yaw"].get<float>());
    }
    if (cameraDef.contains("pitch")) {
        sub.camera->setPitch(cameraDef["pitch"].get<float>());
    }

    // Optional camera mode — lets a game start first-person (e.g. a maze
    // crawler) without the player pressing V. Accepts snake_case and
    // PascalCase spellings. When present, hosts must NOT override it with
    // their own default (see result.cameraModeSet).
    if (cameraDef.contains("mode")) {
        const std::string mode = cameraDef["mode"].get<std::string>();
        result.cameraRig = mode;  // raw authored name; host resolves via Graphics::makeCameraRig
        if (mode == "first_person" || mode == "FirstPerson" || mode == "first") {
            sub.camera->setMode(Graphics::CameraMode::FirstPerson);
            result.cameraModeSet = true;
        } else if (mode == "third_person" || mode == "ThirdPerson" || mode == "third") {
            sub.camera->setMode(Graphics::CameraMode::ThirdPerson);
            result.cameraModeSet = true;
        } else if (mode == "free" || mode == "Free") {
            sub.camera->setMode(Graphics::CameraMode::Free);
            result.cameraModeSet = true;
        } else if (mode == "overhead" || mode == "Overhead" || mode == "top_down" ||
                   mode == "isometric" || mode == "Isometric" || mode == "iso") {
            // Orthographic camera rigs own positioning, so the CameraMode enum is
            // left as-is; the host resolves result.cameraRig via makeCameraRig().
            result.cameraModeSet = true;
        } else {
            LOG_WARN("GameDefinitionLoader", "Unknown camera mode '" + mode +
                     "' (expected first_person/third_person/free/overhead/isometric)");
            result.cameraRig.clear();
        }
    }

    // Optional control scheme (fps/tank/...); host resolves via Input::makeControlScheme.
    if (cameraDef.contains("controlScheme")) {
        result.controlScheme = cameraDef["controlScheme"].get<std::string>();
    }

    result.cameraSet = true;
}

// ============================================================================
// Locations
// ============================================================================

void GameDefinitionLoader::loadLocations(const json& locationsDef, GameSubsystems& sub, GameDefinitionResult& result) {
    if (!sub.locationRegistry) {
        LOG_WARN("GameDefinitionLoader", "Skipping locations: LocationRegistry not available");
        return;
    }

    for (const auto& locDef : locationsDef) {
        auto loc = Location::fromJson(locDef);
        if (loc.id.empty()) {
            LOG_WARN("GameDefinitionLoader", "Skipping location with empty ID");
            continue;
        }
        sub.locationRegistry->addLocation(loc);
        result.locationsRegistered++;
        LOG_DEBUG("GameDefinitionLoader", "Registered location '{}' ({}) at ({}, {}, {})",
                  loc.id, loc.name, loc.position.x, loc.position.y, loc.position.z);
    }
}

// ============================================================================
// NPCs
// ============================================================================

namespace {

/// Map a friendly weapon name from game.json onto a real ItemRegistry id.
///
/// Scenes speak in profiles ("longsword", "battleaxe"); the item registry keys
/// on ids ("iron_sword", "battle_axe"). Everything that reads a weapon —
/// the melee MOVESET (MeleeAnimMapper via ItemRegistry::getItem) and the visible
/// held model — must resolve the SAME id, or a fighter ends up carrying a sword
/// while throwing punches, which is exactly what happened.
///
/// Unknown names pass through unchanged so a scene may name a real item id
/// directly, and so a genuinely unknown weapon still reaches the registry lookup
/// (and its miss) rather than being silently rewritten.
std::string canonicalWeaponId(const std::string& name) {
    static const std::unordered_map<std::string, std::string> kAliases = {
        {"longsword",  "iron_sword"},  {"sword",       "iron_sword"},
        {"shortsword", "short_sword"}, {"short_sword", "short_sword"},
        {"battleaxe",  "battle_axe"},  {"axe",         "battle_axe"},
        {"greataxe",   "battle_axe"},  {"staff",       "staff_arcane"},
    };
    auto it = kAliases.find(name);
    return it == kAliases.end() ? name : it->second;
}

}  // namespace

bool GameDefinitionLoader::parseNpcBehavior(const std::string& behavior, const json& npcDef, NPCBehaviorType* out) {
    NPCBehaviorType t = NPCBehaviorType::Idle;
    if (behavior == "idle" || behavior.empty()) t = NPCBehaviorType::Idle;
    else if (behavior == "patrol") t = NPCBehaviorType::Patrol;
    else if (behavior == "wander") t = NPCBehaviorType::Wander;
    else if (behavior == "follow") t = NPCBehaviorType::Follow;
    else if (behavior == "behavior_tree") t = NPCBehaviorType::BehaviorTree;
    else if (behavior == "scheduled") t = NPCBehaviorType::Scheduled;
    else if (behavior == "combat" || behavior == "aggressive") {
        t = NPCBehaviorType::Combat;   // real-time melee...
        // ...unless the weapon is a ranged item: feedback 2026-12-17, a pistol NPC closed to melee and swung it.
        if (npcDef.is_object() && npcDef.contains("weapon") && npcDef["weapon"].is_string()) {
            const auto* def = ItemRegistry::instance().getItem(canonicalWeaponId(npcDef["weapon"].get<std::string>()));
            if (def && def->ranged.enabled) t = NPCBehaviorType::RangedWeapon;
        }
    }
    else if (behavior == "caster") t = NPCBehaviorType::RangedCaster;
    else if (behavior == "ranged") t = NPCBehaviorType::RangedWeapon;
    else { if (out) *out = NPCBehaviorType::Idle; return false; }
    if (out) *out = t;
    return true;
}

bool GameDefinitionLoader::setNpcBehavior(Scene::NPCEntity* npc, const json& params, GameSubsystems& sub,
                                          std::string* error, json* report) {
    auto fail = [error](std::string m) { if (error) *error = std::move(m); return false; };
    if (!npc) return fail("set_npc_behavior: no such NPC");
    if (!sub.npcManager) return fail("set_npc_behavior: no NPC manager");
    // The NPC's own game.json entry supplies the loadout the call does not restate.
    json def = json::object();
    if (!npc->authoredDefinition().empty()) {
        def = json::parse(npc->authoredDefinition(), nullptr, false);
        if (!def.is_object()) def = json::object();
    }
    if (!def.contains("faction") && !npc->faction().empty()) def["faction"] = npc->faction();
    for (auto it = params.begin(); it != params.end(); ++it)
        if (it.key() != "name" && it.key() != "npc" && it.key() != "type" && it.key() != "delay") def[it.key()] = it.value();
    const std::string behaviorStr = def.value("behavior", std::string());
    if (behaviorStr.empty()) return fail("set_npc_behavior: needs \"behavior\"");
    NPCBehaviorType type = NPCBehaviorType::Idle;
    if (!parseNpcBehavior(behaviorStr, def, &type))
        return fail("set_npc_behavior: unknown behavior '" + behaviorStr + "' (known: idle, patrol, wander, follow, "
                    "combat, aggressive, ranged, caster, behavior_tree, scheduled)");
    if (type == NPCBehaviorType::RangedWeapon) {
        const auto* item = ItemRegistry::instance().getItem(canonicalWeaponId(def.value("weapon", std::string())));
        if (!item || !item->ranged.enabled)
            return fail("set_npc_behavior: '" + behaviorStr + "' needs \"weapon\" naming an item with a ranged block"
                        " (got '" + def.value("weapon", std::string()) + "')");
    }
    std::vector<glm::vec3> waypoints;
    if (def.contains("waypoints") && def["waypoints"].is_array())
        for (const auto& wp : def["waypoints"])
            waypoints.push_back(xyzOr(wp, glm::vec3(0.0f), "npcs[].waypoints[]"));
    auto behavior = sub.npcManager->makeBehavior(type, waypoints, def.value("walkSpeed", 2.0f),
                                                 def.value("waitTime", 2.0f), npc->getPosition());
    if (!behavior) return fail("set_npc_behavior: could not build '" + behaviorStr + "'");
    if (type == NPCBehaviorType::Wander && def.contains("radius"))
        if (auto* p = dynamic_cast<Scene::PatrolBehavior*>(behavior.get()))
            p->setWanderMode(npc->getPosition(), def.value("radius", 12.0f));
    npc->setBehavior(std::move(behavior));
    npc->setBehaviorSuspended(false);
    if (def.contains("hostile") && def["hostile"].is_boolean()) npc->setHostile(def["hostile"].get<bool>());
    applyCombatLoadout(npc, type, def, sub);
    if (report) {
        static const char* kNames[] = {"idle", "patrol", "wander", "follow", "behavior_tree", "scheduled",
                                       "combat", "caster", "ranged"};
        const char* n = type == NPCBehaviorType::Patrol ? kNames[1] : type == NPCBehaviorType::Wander ? kNames[2]
                      : type == NPCBehaviorType::Follow ? kNames[3] : type == NPCBehaviorType::BehaviorTree ? kNames[4]
                      : type == NPCBehaviorType::Scheduled ? kNames[5] : type == NPCBehaviorType::Combat ? kNames[6]
                      : type == NPCBehaviorType::RangedCaster ? kNames[7] : type == NPCBehaviorType::RangedWeapon ? kNames[8]
                      : kNames[0];
        *report = {{"behavior", n}, {"faction", npc->faction()}, {"weapon", def.value("weapon", std::string())}};
    }
    return true;
}

std::vector<std::string> GameDefinitionLoader::applyCombatTraits(Scene::Entity* entity, const json& combat) {
    std::vector<std::string> warnings;
    if (!entity || combat.is_null()) return warnings;
    if (!combat.is_object()) { warnings.push_back("'combat' must be an object"); return warnings; }
    auto strs = [&](const json& v, const std::string& key, std::vector<std::string>& out) {
        out.clear();
        if (v.is_string()) { out.push_back(v.get<std::string>()); return; }
        if (!v.is_array()) { warnings.push_back("combat." + key + " must be a string or an array of strings"); return; }
        for (const auto& e : v) {
            if (e.is_string()) out.push_back(e.get<std::string>());
            else warnings.push_back("combat." + key + ": non-string entry skipped");
        }
    };
    auto& t = entity->combatTraits();
    for (auto it = combat.begin(); it != combat.end(); ++it) {
        const std::string& k = it.key();
        const json& v = it.value();
        if (k == "tags") strs(v, k, t.tags);
        else if (k == "species" && v.is_string()) t.species = v.get<std::string>();
        else if (k == "alignment" && v.is_string()) t.alignment = v.get<std::string>();
        else if (k == "armorClass" && v.is_number_integer()) t.armorClass = v.get<int>();
        else if (k == "resistances" && v.is_object()) {
            for (auto r = v.begin(); r != v.end(); ++r) {
                if (r.key() == "resistant") strs(r.value(), "resistances.resistant", t.resistant);
                else if (r.key() == "vulnerable") strs(r.value(), "resistances.vulnerable", t.vulnerable);
                else if (r.key() == "immune") strs(r.value(), "resistances.immune", t.immune);
                else warnings.push_back("combat.resistances." + r.key() + " is not resistant/vulnerable/immune - not applied");
            }
        } else if (k == "saves" && v.is_object()) {
            t.saves.clear();
            for (auto sv = v.begin(); sv != v.end(); ++sv) {
                if (sv->is_number_integer()) t.saves.emplace_back(sv.key(), sv->get<int>());
                else warnings.push_back("combat.saves." + sv.key() + " must be an integer");
            }
        } else if (k == "feats") strs(v, k, t.feats);
        else if (k == "classes") strs(v, k, t.classes);
        else if (k == "weaponUpgrades") strs(v, k, t.weaponUpgrades);
        else if (k == "twoWeaponFighting" && v.is_boolean()) t.twoWeaponFighting = v.get<bool>();
        else if (k == "abilities" && v.is_object()) {
            t.abilities.clear();
            for (auto a = v.begin(); a != v.end(); ++a) {
                if (a->is_number_integer()) t.abilities.emplace_back(a.key(), a->get<int>());
                else warnings.push_back("combat.abilities." + a.key() + " must be an integer");
            }
        } else {
            warnings.push_back("combat." + k + " is unknown or has the wrong type (known: tags, species, alignment, "
                               "armorClass, resistances, saves, feats, classes, abilities, weaponUpgrades, twoWeaponFighting) - not applied");
        }
    }
    return warnings;
}

void GameDefinitionLoader::applyCombatLoadout(Scene::NPCEntity* npc, NPCBehaviorType behaviorType,
                                              const json& npcDef, GameSubsystems& sub) {
    if (!npc) return;
    if (npcDef.contains("combat"))
        for (const auto& w : applyCombatTraits(npc, npcDef["combat"]))
            LOG_WARN("GameDefinitionLoader", "NPC '{}': {}", npcDef.value("id", npcDef.value("name", std::string("?"))), w);
    const std::string faction = npcDef.value("faction", "");
    if (!faction.empty()) npc->setFaction(faction);
    // "castShadows": false keeps a (distant, background) NPC out of the shadow pass; it is still drawn.
    if (npcDef.is_object() && npcDef.contains("castShadows")) {
        if (!npcDef["castShadows"].is_boolean())
            LOG_WARN("GameDefinitionLoader", "NPC '{}': castShadows must be true or false - ignored",
                     npcDef.value("id", npcDef.value("name", std::string("?"))));
        else if (auto* ch = npc->getAnimatedCharacter())
            ch->setCastsShadow(npcDef["castShadows"].get<bool>());
    }
    // An authored "weapon" on an NPC that is not a fighter (idle, patrol, scripted...) is held
    // in its main hand: NpcHeldItems draws the equipped item. Combat and ranged behaviors own
    // their weapon themselves. Feedback 2026-12-20: an idle boss with weapon: <project item>
    // stood empty-handed because only the fighter behaviors read the field.
    if (behaviorType != NPCBehaviorType::Combat && behaviorType != NPCBehaviorType::RangedWeapon &&
        npcDef.is_object() && npcDef.contains("weapon") && npcDef["weapon"].is_string()) {
        const std::string weapon = canonicalWeaponId(npcDef["weapon"].get<std::string>());
        const ItemDefinition* def = weapon.empty() ? nullptr : ItemRegistry::instance().getItem(weapon);
        if (!def)
            LOG_WARN("GameDefinitionLoader", "NPC '{}': weapon '{}' is not a registered item", npc->getName(), weapon);
        else if (!npc->getEquipment().equip(*def))
            LOG_WARN("GameDefinitionLoader", "NPC '{}': weapon '{}' cannot be equipped (needs an equipSlot and a "
                     "weapon/tool/equippable type)", npc->getName(), weapon);
    }
    // H2 (docs/HandAttachments.md): an authored off-hand item goes in the off hand, whatever the
    // behavior. NpcHeldItems draws it on the rig's other hand, or refuses it (with the reason, in
    // the equipment readback) when the main-hand item uses both hands.
    if (npcDef.is_object() && npcDef.contains("offHand") && npcDef["offHand"].is_string()) {
        const std::string offId = canonicalWeaponId(npcDef["offHand"].get<std::string>());
        const ItemDefinition* def = offId.empty() ? nullptr : ItemRegistry::instance().getItem(offId);
        if (!def)
            LOG_WARN("GameDefinitionLoader", "NPC '{}': offHand '{}' is not a registered item", npc->getName(), offId);
        else if (!npc->getEquipment().equipOffHand(*def))
            LOG_WARN("GameDefinitionLoader", "NPC '{}': offHand '{}' cannot go in the off hand (needs a MainHand or "
                     "OffHand equipSlot and a weapon/tool/equippable type)", npc->getName(), offId);
    }
    if (behaviorType == NPCBehaviorType::Combat) {
        if (auto* cb = dynamic_cast<Scene::CombatBehavior*>(npc->getBehavior())) {
            if (!faction.empty()) cb->setFaction(faction);
            // CANONICALISE THE WEAPON NAME ONCE, HERE. CombatBehavior resolves
            // its melee moveset with ItemRegistry::getItem(weaponId); a friendly
            // profile name like "longsword" is not an item id, the lookup returns
            // null, and the fighter swings the UNARMED boxing chain while visibly
            // holding a sword. Aliasing in the loader means the moveset AND the
            // visible model resolve from the same id — two mapping layers that can
            // disagree is what produced that split in the first place.
            if (npcDef.contains("weapon")) {
                const std::string wid = canonicalWeaponId(npcDef["weapon"].get<std::string>());
                // The weapon's `requires` (docs/WeaponProperties.md W4): a refused wielder fights unarmed.
                const auto rq = checkItemRequirements(wid, npc, npc->getCharacterSheet());
                if (rq.refuse) {
                    std::string why;
                    for (const auto& u : rq.unmet) why += (why.empty() ? "" : "; ") + u;
                    LOG_WARN("GameDefinition", "NPC '{}' cannot wield '{}': {} - not equipped",
                             npcDef.value("name", std::string("?")), wid, why);
                } else {
                    cb->setWeapon(wid);
                }
            }
            // TACTICAL: "intelligence" (3-18) drives reaction speed, cover
            // discipline, obedience and target choice; the chunk manager
            // gives it line-of-sight so it can find cover at all.
            if (npcDef.contains("intelligence"))
                cb->setIntelligence(npcDef["intelligence"].get<int>());
            cb->setChunkManager(sub.chunkManager);
            // Shared async pathfinder: without it approach is a straight
            // line and any wall stops the fighter dead against its face.
            if (sub.npcManager) cb->setPathService(sub.npcManager->getPathService());
            if (sub.commandStructure) cb->setCommandStructure(sub.commandStructure);
            if (npcDef.contains("aggro_range"))    cb->setAggroRange(npcDef["aggro_range"].get<float>());
            if (npcDef.contains("attack_damage"))  cb->setAttackDamage(npcDef["attack_damage"].get<float>());
            if (npcDef.contains("attack_cooldown"))cb->setAttackCooldown(npcDef["attack_cooldown"].get<float>());
        }
    } else if (behaviorType == NPCBehaviorType::RangedCaster) {
        if (auto* rb = dynamic_cast<Scene::RangedCasterBehavior*>(npc->getBehavior())) {
            if (!faction.empty()) rb->setFaction(faction);
            // Line of sight: without the world, a caster fires through walls.
            rb->setChunkManager(sub.chunkManager);
            if (npcDef.contains("spells") && npcDef["spells"].is_array()) {
                std::vector<std::string> spells;
                for (const auto& s : npcDef["spells"]) spells.push_back(s.get<std::string>());
                rb->setSpells(std::move(spells));
            }
            if (npcDef.contains("aggro_range"))     rb->setAggroRange(npcDef["aggro_range"].get<float>());
            if (npcDef.contains("preferred_range")) rb->setPreferredRange(npcDef["preferred_range"].get<float>());
            if (npcDef.contains("cast_cooldown"))   rb->setCastCooldown(npcDef["cast_cooldown"].get<float>());
            if (npcDef.contains("spell_damage"))    rb->setDamage(npcDef["spell_damage"].get<float>());
        }
    } else if (behaviorType == NPCBehaviorType::RangedWeapon) {
        if (auto* rb = dynamic_cast<Scene::RangedWeaponBehavior*>(npc->getBehavior())) {
            if (!faction.empty()) rb->setFaction(faction);
            rb->setChunkManager(sub.chunkManager);
            const std::string weapon = canonicalWeaponId(npcDef.value("weapon", ""));
            rb->setWeapon(weapon);
            if (const auto* def = ItemRegistry::instance().getItem(weapon);
                def && def->ranged.enabled) {
                rb->setAggroRange(def->ranged.range);
                rb->setPreferredRange(def->ranged.range * 0.45f);
                rb->setFireCooldown(def->ranged.cooldown);
            } else {
                LOG_WARN("GameDefinitionLoader",
                         "NPC '{}': ranged behavior requires an item with a ranged block ('{}')",
                         npc->getName(), weapon);
            }
            if (npcDef.contains("aggro_range"))
                rb->setAggroRange(npcDef["aggro_range"].get<float>());
            if (npcDef.contains("preferred_range"))
                rb->setPreferredRange(npcDef["preferred_range"].get<float>());
            if (npcDef.contains("fire_cooldown"))
                rb->setFireCooldown(npcDef["fire_cooldown"].get<float>());
        }
    }
}

void GameDefinitionLoader::loadNPCs(const json& npcsDef, GameSubsystems& sub, GameDefinitionResult& result) {
    if (!sub.npcManager) {
        result.error = "NPCManager not available for NPC spawning";
        return;
    }

    for (const auto& npcDef : npcsDef) {
        std::string name = npcDef["name"].get<std::string>();

        // "active": false - authored out of the world until set_npc_active brings it in (a cutscene proxy's later
        // physical self, EndarSpire2 2026-12-27). Its definition waits in the NPC manager's inactive store.
        if (npcDef.contains("active") && npcDef["active"].is_boolean() && !npcDef["active"].get<bool>()) {
            json state = {{"def", npcDef}};
            if (npcDef.contains("position")) state["position"] = npcDef["position"];
            if (npcDef.contains("yaw")) state["yaw"] = npcDef["yaw"];
            sub.npcManager->removeNPC(name);
            sub.npcManager->stashInactive(name, state);
            LOG_INFO("GameDefinitionLoader", "NPC '{}' authored inactive (set_npc_active brings it in)", name);
            continue;
        }

        // G-171: cleared stays cleared. The entity id is "npc_" + name (the same id the death
        // event carries), so the ledger key is exact. An NPC authored with "respawns": true -
        // wildlife, a guard post - comes back regardless.
        if (sub.isNpcSlain && !npcDef.value("respawns", false) &&
            sub.isNpcSlain(sub.activeSceneIdForLoad, "npc_" + name)) {
            result.npcsSkippedSlain++;
            LOG_INFO("GameDefinitionLoader", "NPC '{}' not spawned: slain in scene '{}'",
                     name, sub.activeSceneIdForLoad);
            continue;
        }

        float x = 0.0f, y = 20.0f, z = 0.0f;
        if (npcDef.contains("position")) {
            readXyz(npcDef["position"], x, y, z, "npcs[].position");
        }

        std::string behaviorStr = npcDef.value("behavior", "idle");
        NPCBehaviorType behaviorType = NPCBehaviorType::Idle;
        std::vector<glm::vec3> waypoints;
        float walkSpeed = npcDef.value("walkSpeed", 2.0f);
        float waitTime = npcDef.value("waitTime", 2.0f);

        if (behaviorStr == "patrol") {
            behaviorType = NPCBehaviorType::Patrol;
            if (npcDef.contains("waypoints")) {
                for (const auto& wp : npcDef["waypoints"]) {
                    waypoints.push_back(xyzOr(wp, glm::vec3(0.0f), "npcs[].waypoints[]"));
                }
            }
        } else if (behaviorStr == "wander") {
            behaviorType = NPCBehaviorType::Wander;   // roam near spawn (fauna)
        } else if (behaviorStr == "follow") {
            behaviorType = NPCBehaviorType::Follow;   // party companion: follow the player
        } else if (!parseNpcBehavior(behaviorStr, npcDef, &behaviorType) && !behaviorStr.empty() &&
                   behaviorStr != "idle") {
            LOG_WARN("GameDefinitionLoader", "NPC '{}': unknown behavior '{}' - idle", name, behaviorStr);
        }

        std::string npcRole = npcDef.value("role", "");

        // Resolve visual (race / preset / explicit appearance / animFile)
        // through the single shared path — see CharacterVisualResolver.
        auto visual = CharacterVisualResolver::resolve(npcDef, name);

        auto* npc = sub.npcManager->spawnNPC(name, visual.animFile, glm::vec3(x, y, z),
                                               behaviorType, waypoints, walkSpeed, waitTime,
                                               visual.appearance);
        if (!npc) {
            LOG_WARN("GameDefinitionLoader", "Failed to spawn NPC: " + name);
            continue;
        }
        result.npcsSpawned++;
        // Authored facing, degrees about +Y (0 = +Z), the same as spawn_npc's "yaw". It was read by nothing - every
        // game.json NPC faced +Z (found 2026-12-27 while building set_npc_active; EndarSpire2 authors 39 yaws).
        if (npcDef.contains("yaw") && npcDef["yaw"].is_number())
            npc->setRotation(glm::angleAxis(glm::radians(npcDef["yaw"].get<float>()), glm::vec3(0.0f, 1.0f, 0.0f)));
        // Same as the player: hold until the (re)placed floor's collision exists.
        if (auto* body = npc->getAnimatedCharacter()) {
            body->holdUntilGround();
            // "pinned": true - a cinematic actor held at its authored pose (no gravity, no ground snap; EndarSpire2 2026-12-27)
            if (npcDef.value("pinned", false)) body->setPinned(true);
            // "ragdoll": true | {enabled, ...} -- this NPC's death goes to a physics ragdoll (feedback 2026-12-28).
            if (npcDef.contains("ragdoll")) {
                std::string err;
                if (!HostActions::applyRagdollConfig(npcDef["ragdoll"], *body, &err))
                    result.warnings.push_back("NPC '" + npc->getName() + "': " + err);
            }
        }

        // Optional party formation slot for follow-mode NPCs:
        // "follow": {"target":"player", "distance":0.75,
        //            "lateralOffset":1.25, "trailingOffset":2.5}.
        // The behavior itself falls back to the target centre when the rotated
        // slot lands outside the walkable graph, so narrow corridors remain
        // robust instead of turning cosmetic spacing into a navigation failure.
        if (behaviorType == NPCBehaviorType::Follow && npcDef.contains("follow") &&
            npcDef["follow"].is_object()) {
            const auto& followDef = npcDef["follow"];
            const std::string target = followDef.value("target", std::string("player"));
            const float distance = std::clamp(followDef.value("distance", 3.0f), 0.25f, 10.0f);
            const float repath = std::clamp(followDef.value("repathDistance", 1.0f), 0.25f, 10.0f);
            const float teleport = std::clamp(followDef.value("teleportDistance", 40.0f), 5.0f, 200.0f);
            const float lateral = std::clamp(followDef.value("lateralOffset", 0.0f), -10.0f, 10.0f);
            const float trailing = std::clamp(followDef.value("trailingOffset", 0.0f), 0.0f, 15.0f);
            if (auto* follow = dynamic_cast<Scene::PatrolBehavior*>(npc->getBehavior())) {
                follow->setFollowMode(target, distance, repath, teleport,
                                      glm::vec2(lateral, trailing));
                LOG_INFO("GameDefinitionLoader",
                         "NPC '{}': follow slot target='{}' lateral={} trailing={} hold={}",
                         name, target, lateral, trailing, distance);
            }
        }

        // FACTION + real-time combat loadout. "faction" picks the side (empty =
        // unaligned, hostile to everyone); it is published on the ENTITY so
        // other combatants can read it when choosing targets. Melee fighters
        // take a "weapon"; casters take "spells" plus range/cooldown tuning.
        const std::string faction = npcDef.value("faction", "");
        if (!faction.empty()) npc->setFaction(faction);
        // "hostile": true — fights the player on sight / when engaged (G-137).
        if (npcDef.value("hostile", false)) npc->setHostile(true);
        // "interactable": false -- never an interaction target (encounter actors, cinematic extras).
        if (npcDef.contains("interactable")) {
            if (npcDef["interactable"].is_boolean())
                npc->setInteractable(npcDef["interactable"].get<bool>());
            else
                LOG_WARN("GameDefinitionLoader", "NPC '{}': 'interactable' must be true or false", npc->getName());
        }
        // "torch": "night" | "dark" | "always" | "never" (NpcTorchPolicy). Unset = the game
        // default for townsfolk, "never" for hostiles. An unknown value is refused loudly.
        if (npcDef.contains("torch")) {
            TorchPolicy p = TorchPolicy::Default;
            const std::string t = npcDef["torch"].is_string() ? npcDef["torch"].get<std::string>() : std::string("?");
            if (NpcTorchPolicy::parse(t, p)) npc->torchState().policy = p;
            else LOG_WARN("GameDefinitionLoader", "NPC '{}': torch '{}' is not night|dark|always|never - using the default", name, t);
        }

        // CHAIN OF COMMAND: "squad" puts this NPC under an officer's orders;
        // "rank":"officer" (or "leader") makes it the one giving them. Squads
        // are created on first mention so authoring order does not matter.
        if (sub.commandStructure && npcDef.contains("squad")) {
            const std::string squadId = npcDef["squad"].get<std::string>();
            const std::string rank = npcDef.value("rank", "");
            if (!sub.commandStructure->squad(squadId))
                sub.commandStructure->createSquad(squadId, faction);
            const bool isLeader = (rank == "officer" || rank == "leader" ||
                                   rank == "sergeant" || rank == "captain");
            sub.commandStructure->addMember(squadId, "npc_" + name, isLeader);
            // The RALLY point is where the squad formed up — a running mean of
            // its members' spawn positions. Without this it stays (0,0,0) and a
            // "fall back" order marches the squad to the corner of the world.
            if (auto* sq = sub.commandStructure->squad(squadId)) {
                const float n = static_cast<float>(sq->members.size());
                sq->rally += (glm::vec3(x, y, z) - sq->rally) / n;
            }
        }
        applyCombatLoadout(npc, behaviorType, npcDef, sub);
        npc->setAuthoredDefinition(npcDef.dump());

        // Race/definition gait flavor: FSM state -> clip overrides (halfling
        // scamper, ogre prowl) resolved by CharacterVisualResolver.
        if (!visual.animationMapping.empty()) {
            if (auto* ch = npc->getAnimatedCharacter()) {
                for (const auto& [state, clip] : visual.animationMapping)
                    ch->setAnimationMapping(state, clip);
            }
        }

        // BEHAVIOR TREE NPCs — "behavior":"behavior_tree" + "behaviorTree":"<file>".
        //
        // This used to be handled ONLY inside the Scheduled branch below, so an NPC declared as
        // "behavior_tree" was given a BehaviorTreeBehavior and then never given its TREE: it stood
        // still forever, with no error anywhere. A 144-combatant siege authored entirely in JSON
        // loaded, spawned every NPC, and did not throw a single punch in 78 s because of this.
        // Loading it here is what makes "author new AI as data" actually true.
        if (behaviorType == NPCBehaviorType::BehaviorTree) {
            auto* btb = dynamic_cast<Scene::BehaviorTreeBehavior*>(npc->getBehavior());
            if (!btb) {
                LOG_WARN("GameDefinitionLoader",
                         "NPC {}: behavior_tree requested but the behavior is not a "
                         "BehaviorTreeBehavior — it will do nothing", name);
            } else if (!npcDef.contains("behaviorTree")) {
                LOG_WARN("GameDefinitionLoader",
                         "NPC {}: behavior 'behavior_tree' with no \"behaviorTree\" file — it "
                         "will stand still", name);
            } else {
                const std::string btFile = npcDef["behaviorTree"].get<std::string>();
                auto btRoot = AI::BTLoader::fromFile(btFile);
                if (!btRoot) {
                    // Loudly, and at INFO/WARN so it survives a Release build: a silently
                    // brainless NPC is indistinguishable from a broken behaviour.
                    LOG_WARN("GameDefinitionLoader",
                             "NPC {}: could not load behavior tree '{}' (missing file or bad "
                             "JSON) — it will stand still", name, btFile);
                } else {
                    btb->setTree(std::move(btRoot));
                    LOG_INFO("GameDefinitionLoader", "NPC {}: behavior tree '{}' attached",
                             name, btFile);
                }
            }
        }

        // Configure schedule if this is a scheduled NPC
        if (behaviorType == NPCBehaviorType::Scheduled) {
            auto* sb = dynamic_cast<Scene::ScheduledBehavior*>(npc->getBehavior());
            if (sb) {
                // Use explicit schedule from JSON, or role-based default
                if (npcDef.contains("schedule")) {
                    sb->setSchedule(AI::Schedule::fromJson(npcDef["schedule"]));
                } else if (!npcRole.empty()) {
                    sb->setSchedule(AI::Schedule::forRole(npcRole));
                }

                // Load behavior tree from JSON file if specified
                if (npcDef.contains("behaviorTree")) {
                    std::string btFile = npcDef["behaviorTree"].get<std::string>();
                    auto btRoot = AI::BTLoader::fromFile(btFile);
                    if (btRoot) {
                        sb->setTree(std::move(btRoot));
                        LOG_DEBUG("GameDefinitionLoader", "NPC " + name + ": loaded BT from " + btFile);
                    }
                }
            }
        }

        // D&D stat block: "monsterId": "wolf" names a MonsterRegistry entry (resources/monsters).
        // Combat then uses its attacks / to-hit / AC, and — unless the author overrides with
        // maxHealth/health below — its average HP. Authorable in game.json since 2026-09-08;
        // it used to be reachable only through the spawn_npc / spawn_encounter API
        // (Ravenmere gap G-05).
        if (npcDef.contains("monsterId") && npcDef["monsterId"].is_string()) {
            const std::string monsterId = npcDef["monsterId"].get<std::string>();
            auto& monsters = MonsterRegistry::instance();
            if (monsters.count() == 0) {
                const int n = monsters.loadFromDirectory("resources/monsters");
                LOG_INFO("GameDefinitionLoader", "Loaded {} monster stat blocks for game.json monsterId", n);
            }
            if (const MonsterDefinition* def = monsters.getMonster(monsterId)) {
                npc->setMonsterId(monsterId);
                if (auto* health = npc->getHealthComponent()) {
                    health->setMaxHealth(static_cast<float>(def->averageHP));
                    health->setHealth(static_cast<float>(def->averageHP));
                }
                LOG_INFO("GameDefinitionLoader", "NPC '{}' uses stat block '{}' (AC {}, {} hp, CR {})",
                         name, monsterId, def->armorClass, def->averageHP, def->challengeRating);
            } else {
                LOG_WARN("GameDefinitionLoader", "NPC '{}': unknown monsterId '{}' — no such stat block in resources/monsters",
                         name, monsterId);
            }
        }

        // Configure health if provided (overrides the stat block's average HP)
        if (npcDef.contains("health") || npcDef.contains("maxHealth")) {
            auto* health = npc->getHealthComponent();
            if (health) {
                if (npcDef.contains("maxHealth")) {
                    health->setMaxHealth(npcDef["maxHealth"].get<float>());
                    health->setHealth(npcDef["maxHealth"].get<float>());
                }
                if (npcDef.contains("health")) {
                    health->setHealth(npcDef["health"].get<float>());
                }
            }
        }
        // "invulnerable" stands on its own — it used to be applied ONLY when health/maxHealth
        // was also authored, so a plain `"invulnerable": true` quest-giver was killable (G-34).
        if (npcDef.contains("invulnerable") && npcDef["invulnerable"].is_boolean()) {
            if (auto* health = npc->getHealthComponent())
                health->setInvulnerable(npcDef["invulnerable"].get<bool>());
        }

        // Set up dialogue if provided
        if (npcDef.contains("dialogue") && sub.dialogueSystem) {
            int agencyLevel = 0;
            if (npcDef.contains("storyCharacter")) {
                agencyLevel = npcDef["storyCharacter"].value("agencyLevel", 0);
            }

            if (agencyLevel >= 1) {
                // Hybrid dialogue: parse tree AND enable AI enhancement
                auto tree = UI::DialogueTree::fromJson(npcDef["dialogue"]);
                auto treePtr = std::make_unique<UI::DialogueTree>(std::move(tree));

                std::string entityId = "";
                if (npcDef.contains("storyCharacter")) {
                    entityId = npcDef["storyCharacter"].value("id", name);
                }
                if (entityId.empty()) entityId = name;

                auto aiProvider = std::make_unique<UI::AIDialogueProvider>(entityId, name, std::move(treePtr));
                npc->setDialogueProvider(std::move(aiProvider));

                // Also register with AI system via callback
                if (sub.aiRegister) {
                    std::string personality = npcDef.value("personality", "");
                    sub.aiRegister(npc, entityId, name, personality);
                }
                LOG_DEBUG("GameDefinitionLoader", "NPC " + name + ": hybrid dialogue configured (tree + AI, agencyLevel=" + std::to_string(agencyLevel) + ")");
            } else {
                // Static dialogue tree
                auto tree = UI::DialogueTree::fromJson(npcDef["dialogue"]);
                auto provider = std::make_unique<UI::StaticDialogueProvider>(std::move(tree));
                npc->setDialogueProvider(std::move(provider));
                LOG_DEBUG("GameDefinitionLoader", "NPC " + name + ": static dialogue configured");
            }
        } else if (npcDef.contains("storyCharacter")) {
            // No dialogue provided but has storyCharacter — check if AI mode
            int agencyLevel = npcDef["storyCharacter"].value("agencyLevel", 0);
            if (agencyLevel >= 1) {
                std::string entityId = npcDef["storyCharacter"].value("id", name);
                if (entityId.empty()) entityId = name;

                auto aiProvider = std::make_unique<UI::AIDialogueProvider>(entityId, name);
                npc->setDialogueProvider(std::move(aiProvider));

                if (sub.aiRegister) {
                    std::string personality = npcDef.value("personality", "");
                    sub.aiRegister(npc, entityId, name, personality);
                }
                LOG_DEBUG("GameDefinitionLoader", "NPC " + name + ": AI dialogue configured (no static tree, agencyLevel=" + std::to_string(agencyLevel) + ")");
            }
        }

        // Register story character if provided. Parse the whole block through
        // CharacterProfile::from_json so the full rich profile (backstory, drives,
        // likes/dislikes/prejudices, speechStyle, voice, emotion, relationships, ...)
        // flows through — not just the handful of fields we used to copy by hand.
        if (npcDef.contains("storyCharacter") && sub.storyEngine) {
            // Work on a normalized copy; leave npcDef untouched so the integer-agencyLevel
            // reads above (dialogue wiring) keep working.
            nlohmann::json sc = npcDef["storyCharacter"];
            if (!sc.contains("id"))        sc["id"]   = name;          // profile id == NPC name (shared key)
            if (!sc.contains("name"))      sc["name"] = name;
            if (sc.contains("faction") && !sc.contains("factionId"))   // legacy field name
                sc["factionId"] = sc["faction"];
            if (sc.contains("agencyLevel") && sc["agencyLevel"].is_number())  // legacy int form
                sc["agencyLevel"] = Story::agencyLevelToString(
                    static_cast<Story::AgencyLevel>(sc["agencyLevel"].get<int>()));

            try {
                Story::CharacterProfile profile = sc.get<Story::CharacterProfile>();
                const std::string charId = profile.id;
                const Story::AgencyLevel agency = profile.agencyLevel;
                sub.storyEngine->addCharacter(std::move(profile));
                LOG_DEBUG("GameDefinitionLoader", "NPC " + name + ": story character registered (full profile)");

                // Guided/Autonomous characters get a profile-driven behavior so they act on
                // their personality/goals (wander, idle, ambient chatter) via the shared agent.
                if (npc && sub.characterAgent && agency >= Story::AgencyLevel::Guided) {
                    Story::CharacterProfile* prof = sub.storyEngine->getCharacterMut(charId);
                    Story::CharacterMemory*  mem  = sub.storyEngine->getCharacterMemoryMut(charId);
                    if (prof) {
                        auto sdb = std::make_unique<Scene::StoryDrivenBehavior>(
                            sub.characterAgent, prof, mem, sub.storyEngine);

                        // Daily routine: explicit schedule from JSON, else a role-based default
                        // (merchant/guard/farmer/innkeeper). Gives the autonomy a purpose —
                        // the character heads to scheduled locations by time of day.
                        if (npcDef.contains("schedule")) {
                            sdb->setSchedule(AI::Schedule::fromJson(npcDef["schedule"]));
                        } else {
                            std::string role = !npcRole.empty() ? npcRole
                                             : (!prof->roles.empty() ? prof->roles.front() : "");
                            if (!role.empty()) sdb->setSchedule(AI::Schedule::forRole(role));
                        }

                        npc->setBehavior(std::move(sdb));
                        LOG_INFO("GameDefinitionLoader",
                                 "NPC " + name + ": StoryDrivenBehavior attached (agency>=Guided)");
                    }
                }
            } catch (const std::exception& e) {
                // Covers profile parse, story registration, AND schedule parse below —
                // keep the message general so the schedule isn't misattributed to the profile.
                LOG_WARN("GameDefinitionLoader", "NPC " + name + ": failed to set up story character/behavior: " + e.what());
            }
        }

        // Load per-NPC needs if provided (overrides defaults)
        if (npcDef.contains("needs")) {
            npc->getNeeds().fromJson(npcDef["needs"]);
        }

        // Load per-NPC worldview if provided
        if (npcDef.contains("worldView")) {
            npc->getWorldView().fromJson(npcDef["worldView"]);
        }

        // Load initial relationships (stored on the shared RelationshipManager)
        if (npcDef.contains("relationships")) {
            for (const auto& relDef : npcDef["relationships"]) {
                std::string targetId = relDef.value("target", "");
                if (targetId.empty()) continue;
                Story::Relationship rel;
                rel.targetCharacterId = targetId;
                rel.trust = relDef.value("trust", 0.0f);
                rel.affection = relDef.value("affection", 0.0f);
                rel.respect = relDef.value("respect", 0.0f);
                rel.fear = relDef.value("fear", 0.0f);
                rel.label = relDef.value("label", "");
                sub.npcManager->getRelationships().setRelationship(name, targetId, rel);
            }
        }

        if (sub.gameEventLog) {
            sub.gameEventLog->emit("npc_spawned", {
                {"name", name}, {"source", "game_definition"},
                {"position", {{"x", x}, {"y", y}, {"z", z}}}
            });
        }
    }
}

// ============================================================================
// Story
// ============================================================================

void GameDefinitionLoader::loadStory(const json& storyDef, GameSubsystems& sub, GameDefinitionResult& result) {
    if (!sub.storyEngine) {
        LOG_WARN("GameDefinitionLoader", "Skipping story: StoryEngine not available");
        return;
    }

    // Use StoryWorldLoader for the world section (factions, locations, variables)
    if (storyDef.contains("world")) {
        std::string err;
        // StoryWorldLoader consumes a complete story definition and looks for
        // its own `world` member. Passing only the member's value silently
        // loaded an empty world while still reporting "Story loaded".
        const json worldDefinition = {{"world", storyDef["world"]}};
        if (!Story::StoryWorldLoader::loadFromJson(worldDefinition, *sub.storyEngine, &err)) {
            result.error = "Failed to load story world: " + err;
            return;
        }
    }

    // Load story arcs
    if (storyDef.contains("arcs")) {
        for (const auto& arcDef : storyDef["arcs"]) {
            Story::StoryArc arc;
            arc.id = arcDef.value("id", "");
            arc.name = arcDef.value("name", "");
            arc.description = arcDef.value("description", "");

            std::string modeStr = arcDef.value("constraintMode", "Guided");
            if (modeStr == "Scripted") arc.constraintMode = Story::ArcConstraintMode::Scripted;
            else if (modeStr == "Guided") arc.constraintMode = Story::ArcConstraintMode::Guided;
            else if (modeStr == "Emergent") arc.constraintMode = Story::ArcConstraintMode::Emergent;
            else if (modeStr == "Freeform") arc.constraintMode = Story::ArcConstraintMode::Freeform;

            if (arcDef.contains("beats")) {
                for (const auto& beatDef : arcDef["beats"]) {
                    Story::StoryBeat beat;
                    beat.id = beatDef.value("id", "");
                    beat.description = beatDef.value("description", "");

                    std::string beatTypeStr = beatDef.value("type", "Soft");
                    if (beatTypeStr == "Hard") beat.type = Story::BeatType::Hard;
                    else if (beatTypeStr == "Soft") beat.type = Story::BeatType::Soft;
                    else if (beatTypeStr == "Optional") beat.type = Story::BeatType::Optional;

                    beat.triggerCondition = beatDef.value("triggerCondition", "");
                    beat.completionCondition = beatDef.value("completionCondition", "");
                    beat.failureCondition = beatDef.value("failureCondition", "");

                    if (beatDef.contains("requiredCharacters")) {
                        for (const auto& rc : beatDef["requiredCharacters"]) {
                            beat.requiredCharacters.push_back(rc.get<std::string>());
                        }
                    }
                    if (beatDef.contains("prerequisites")) {
                        for (const auto& pr : beatDef["prerequisites"]) {
                            beat.prerequisites.push_back(pr.get<std::string>());
                        }
                    }

                    arc.beats.push_back(std::move(beat));
                }
            }

            if (arcDef.contains("tensionCurve")) {
                for (const auto& t : arcDef["tensionCurve"]) {
                    arc.tensionCurve.push_back(t.get<float>());
                }
            }

            sub.storyEngine->addStoryArc(std::move(arc), true);
        }
    }

    result.storyLoaded = true;
    LOG_INFO("GameDefinitionLoader", "Story loaded");
}

// ============================================================================
// Export
// ============================================================================

std::string GameDefinitionLoader::badTriggerRegions(const json& definition) {
    auto scan = [](const json& def, const std::string& path) -> std::string {
        if (!def.is_object() || !def.contains("triggers") || !def["triggers"].is_array()) return {};
        const auto& ts = def["triggers"];
        for (size_t i = 0; i < ts.size(); ++i) {
            const auto& t = ts[i];
            if (!t.is_object() || !t.contains("when") || !t["when"].is_object()) continue;
            const auto& w = t["when"];
            if (w.value("event", std::string()) != "entity_reached_region") continue;
            std::string why;
            if (!w.contains("region")) why = "missing 'region'";
            else if (!TriggerSystem::normalizeRegion(w["region"], nullptr, &why)) {}
            else continue;
            return path + "triggers[" + std::to_string(i) + "] ('" + t.value("id", std::string()) + "').when.region: " + why;
        }
        return {};
    };
    std::string r = scan(definition, "");
    if (!r.empty()) return r;
    if (definition.contains("scenes") && definition["scenes"].is_array())
        for (size_t i = 0; i < definition["scenes"].size(); ++i) {
            const auto& s = definition["scenes"][i];
            if (!s.is_object() || !s.contains("definition")) continue;
            r = scan(s["definition"], "scenes[" + std::to_string(i) + "] ('" + s.value("id", std::string()) + "').definition.");
            if (!r.empty()) return r;
        }
    return {};
}

std::string GameDefinitionLoader::unknownActionTypes(const json& definition) {
    if (!definition.is_object()) return {};
    if (definition.contains("type") && definition["type"].is_string() && !definition.contains("world") &&
        !definition.contains("scenes") && !definition.contains("npcs") && !definition.contains("triggers"))
        return "this is a single action ('" + definition["type"].get<std::string>() +
               "'), not a game definition: put it in a trigger, {\"triggers\": [{\"when\": {...}, \"then\": [action]}]}";
    const auto& known = HostActions::knownActionTypes();
    std::string found;
    std::function<void(const json&, const std::string&)> walkActions = [&](const json& list, const std::string& path) {
        if (!found.empty() || !list.is_array()) return;
        for (size_t i = 0; i < list.size() && found.empty(); ++i) {
            const auto& a = list[i];
            if (!a.is_object()) continue;
            const std::string p = path + "[" + std::to_string(i) + "]";
            const std::string t = a.value("type", std::string());
            if (!t.empty() && std::find(known.begin(), known.end(), t) == known.end()) {
                found = p + ": " + HostActions::unknownActionError(t, known);
                return;
            }
            if (std::string why = PlayerProgression::actionShapeError(a); !why.empty()) {
                found = p + ": " + why;
                return;
            }
            for (const char* k : {"on_complete", "on_arrive", "on_fail", "then"})
                if (a.contains(k)) walkActions(a[k], p + "." + k);
        }
    };
    auto walkTriggers = [&](const json& def, const std::string& path) {
        if (!def.is_object() || !def.contains("triggers") || !def["triggers"].is_array()) return;
        const auto& ts = def["triggers"];
        for (size_t i = 0; i < ts.size() && found.empty(); ++i)
            if (ts[i].is_object())
                for (const char* k : {"then", "actions"})
                    if (ts[i].contains(k)) walkActions(ts[i][k], path + "triggers[" + std::to_string(i) + "]." + k);
    };
    walkTriggers(definition, "");
    if (definition.contains("scenes") && definition["scenes"].is_array())
        for (size_t i = 0; i < definition["scenes"].size() && found.empty(); ++i) {
            const auto& sc = definition["scenes"][i];
            if (sc.is_object() && sc.contains("definition"))
                walkTriggers(sc["definition"], "scenes[" + std::to_string(i) + "].definition.");
        }
    return found;
}

json GameDefinitionLoader::exportDefinition(const GameSubsystems& subsystems) {
    json def;
    def["name"] = "Exported Game";
    def["version"] = "1.0";

    // Export camera
    if (subsystems.camera) {
        auto pos = subsystems.camera->getPosition();
        def["camera"] = {
            {"position", {{"x", pos.x}, {"y", pos.y}, {"z", pos.z}}},
            {"yaw", subsystems.camera->getYaw()},
            {"pitch", subsystems.camera->getPitch()}
        };
    }

    // Export NPCs
    if (subsystems.npcManager) {
        json npcsJson = json::array();
        auto npcNames = subsystems.npcManager->getAllNPCNames();
        for (const auto& name : npcNames) {
            auto* npc = subsystems.npcManager->getNPC(name);
            if (!npc) continue;
            json npcJson;
            npcJson["name"] = name;
            auto npcPos = npc->getPosition();
            npcJson["position"] = {{"x", npcPos.x}, {"y", npcPos.y}, {"z", npcPos.z}};
            npcsJson.push_back(std::move(npcJson));
        }
        if (!npcsJson.empty()) {
            def["npcs"] = std::move(npcsJson);
        }
    }

    // Export story state
    if (subsystems.storyEngine) {
        def["story"] = {{"state", subsystems.storyEngine->saveState()}};
    }

    return def;
}

// ============================================================================
// Multi-Scene Support
// ============================================================================

json GameDefinitionLoader::exportMultiSceneDefinition(
    const SceneManifest& manifest,
    const std::string& activeSceneId,
    const GameSubsystems& subsystems)
{
    // Start from the manifest's own serialization
    json def = manifest.toJson();
    def["name"] = def.value("name", "Exported Game");
    def["version"] = "1.0";

    // Patch the active scene's definition with live camera/NPC state
    if (!activeSceneId.empty()) {
        json liveState = exportDefinition(subsystems);
        for (auto& sceneDef : def["scenes"]) {
            if (sceneDef.value("id", "") == activeSceneId) {
                auto& d = sceneDef["definition"];
                if (liveState.contains("camera")) d["camera"] = liveState["camera"];
                if (liveState.contains("npcs"))   d["npcs"]   = liveState["npcs"];
                if (liveState.contains("story"))  d["story"]  = liveState["story"];
                break;
            }
        }
    }

    return def;
}

SceneManifest GameDefinitionLoader::parseManifest(const json& definition) {
    if (!SceneManifest::isMultiScene(definition)) {
        return {};
    }
    return SceneManifest::fromJson(definition);
}

std::vector<std::string> GameDefinitionLoader::preflightTemplates(const json& definition,
                                                                  const GameSubsystems& subsystems) {
    std::vector<std::string> problems;
    if (!ChunkStreamingManager::todayWorldDisabled() || !s_switchedEditFn) return problems;
    if (!definition.contains("structures") || !definition["structures"].is_array()) return problems;
    for (const auto& s : definition["structures"]) {
        if (!s.is_object() || s.value("type", std::string()) != "template" || s.value("dynamic", false)) continue;
        const std::string name = templateNameOf(s);
        if (name.empty()) continue;   // the load reports it
        float x = 0.0f, y = 0.0f, z = 0.0f;
        if (s.contains("position")) readXyz(s["position"], x, y, z, "structures[].position");
        const int degrees = s.value("rotation", 0);
        json p = {{"name", name},
                  {"position", {{"x", x}, {"y", y}, {"z", z}}},
                  {"rotation", (((degrees % 360) + 360) % 360) / 90},
                  {"snap", s.value("snap", true)},
                  {"reuse_existing", true},
                  {"dry_run", true}};
        for (const char* k : {"allow_floating", "strict_grounding", "grounding_tolerance"})
            if (s.contains(k)) p[k] = s[k];
        const std::string resolvedPath = resolveGrid8TemplatePath(s, subsystems);
        if (!resolvedPath.empty()) p["path"] = resolvedPath;
        json r;
        if (!s_switchedEditFn("spawn_template", p, r) || !r.value("success", false))
            problems.push_back("Template structure '" + name + "': " +
                               r.value("error", std::string("switched-world placement failed")));
    }
    return problems;
}

} // namespace Core

} // namespace Phyxel
