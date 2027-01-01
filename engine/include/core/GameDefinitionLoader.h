#pragma once

#include "core/DayNightSettings.h"
#include "core/WeatherSystem.h"
#include <string>
#include <vector>
#include <functional>
#include <nlohmann/json.hpp>
#include <glm/glm.hpp>
#include "core/SceneDefinition.h"

namespace Phyxel {

// Forward declarations
class ChunkManager;
class ObjectTemplateManager;

namespace Scene {
class Entity;
class NPCEntity;
}

namespace Core {
enum class NPCBehaviorType;
class NPCManager;
class EntityRegistry;
class GameEventLog;
class LocationRegistry;
class PlacedObjectManager;
class TriggerSystem;
class DoorManager;
class KinematicVoxelManager;
class ItemPropManager;
}

namespace Graphics {
class Camera;
}

namespace UI {
class DialogueSystem;
}

namespace AI { class CommandStructure; }

namespace Story {
class StoryEngine;
class CharacterAgent;
}

namespace Core {

using json = nlohmann::json;

// ============================================================================
// GameDefinitionLoader
//
// Loads a complete game definition from a single JSON document and orchestrates
// all subsystem setup: world generation, structure placement, player/NPC
// spawning, dialogue, and story engine configuration.
//
// This enables AI agents to describe an entire game in one JSON payload
// and have the engine set it all up atomically.
//
// JSON Schema (all sections optional):
// {
//   "name": "My Game",
//   "description": "...",
//   "version": "1.0",
//   "world": {
//     "type": "Perlin|Flat|Empty|Mountains|Caves|City|Random",
//     "seed": 42,
//     "chunks": [{"x":0,"y":0,"z":0}],
//     "from": {"x":-1,"y":0,"z":-1},
//     "to": {"x":1,"y":0,"z":1},
//     "params": {"heightScale":16, "frequency":0.05, ...}
//   },
//   "structures": [
//     {"type":"fill", "from":{x,y,z}, "to":{x,y,z}, "material":"Stone", "hollow":false},
//     {"type":"template", "template":"tree.txt", "position":{x,y,z}, "dynamic":false}
//   ],
//   "player": {
//     "type": "physics|spider|animated",
//     "position": {"x":16,"y":20,"z":16},
//     "id": "player",
//     "animFile": "character.anim"
//   },
//   "camera": {
//     "position": {"x":50,"y":50,"z":50},
//     "yaw": -135,
//     "pitch": -30
//   },
//   "npcs": [
//     {
//       "name": "Guard",
//       "animFile": "character.anim",
//       "position": {"x":10,"y":20,"z":10},
//       "behavior": "idle|patrol",
//       "waypoints": [{"x":10,"y":20,"z":10}],
//       "walkSpeed": 2.0,
//       "waitTime": 2.0,
//       "dialogue": { "id":"...", "startNodeId":"...", "nodes":[...] },
//       "storyCharacter": {
//         "id": "guard", "faction": "town_guard",
//         "agencyLevel": 1,
//         "traits": {"openness":0.5, ...},
//         "goals": [{"id":"protect","description":"...","priority":0.9}]
//       }
//     }
//   ],
//   "story": {
//     "world": { "factions":{}, "locations":{}, "variables":{} },
//     "arcs": [{ "id":"...", "name":"...", "constraintMode":"Guided", "beats":[...] }]
//   }
// }
// ============================================================================

/// Results from loading a game definition.
struct GameDefinitionResult {
    bool success = false;
    std::string error;
    /// Non-fatal omissions are explicit: callers must not mistake a partial load
    /// for a complete one merely because later definition sections continued.
    std::vector<std::string> warnings;
    json islandCheck;   ///< disconnected / unsupported template pieces (core/voxfound/IslandCheck.h), when run
    std::vector<std::string> skippedSections;

    // Counts of what was created
    int chunksGenerated = 0;
    /// The inline world block was ignored because the DB already held its chunks (see the WARN).
    bool worldGenerationRefused = false;
    int structuresPlaced = 0;
    /// Structures the definition asked for that were NOT placed (unknown template, bad path,
    /// placer refusal). Counted, never silent.
    int structuresFailed = 0;
    /// Structures a saved world already held (the definition ledger) - not placed again, counted in structuresPlaced.
    int structuresAlreadyPresent = 0;
    /// Structures the saved world held that game.json no longer has - their cells went back to the generated world.
    int structuresRemoved = 0;
    int doorsPlaced = 0;
    int pickupsPlaced = 0;    ///< game.json "pickups" placed by this load
    int pickupsKept = 0;      ///< already in the saved world, or taken by the player (not placed again)
    int pickupsRemoved = 0;   ///< placed by an earlier load, no longer in the definition (or edited: re-placed)
    int decalsPlaced = 0;
    int propsPlaced = 0;
    int npcsSpawned = 0;
    /// G-171: authored NPCs NOT spawned because the host's slain ledger says the player killed
    /// them in this scene. Counted, never silent - a missing NPC with no number is a bug hunt.
    int npcsSkippedSlain = 0;
    int locationsRegistered = 0;
    bool playerSpawned = false;
    /// Where a dead player comes back: game.json player.spawnPoint, else the player's authored position (feedback
    /// 2026-12-18: deaths respawned at the engine default, outside the level). Set whenever a player block loaded.
    bool playerSpawnPointSet = false;
    bool playerSpawnPointAuthored = false;   ///< true: from player.spawnPoint; false: the player's position
    glm::vec3 playerSpawnPoint{0.0f};
    bool cameraSet = false;
    bool cameraModeSet = false;  ///< definition's camera block carried an explicit "mode"
    std::string cameraRig;       ///< authored camera.mode name (incl overhead/isometric); resolve via Graphics::makeCameraRig
    std::string controlScheme;   ///< authored camera.controlScheme name; resolve via Input::makeControlScheme
    /// Raw "sky" block from the definition, if present. NOT parsed here: turning it into
    /// SkyBodies needs graphics/CelestialBody.h, and engine/core must not depend on
    /// graphics. The caller applies it (see Application, load_game_definition).
    json skyDefinition;
    bool skyLoaded = false;
    /// Parsed "dayNight" block (G-165). Typed here (core owns the struct); the caller applies it
    /// with Graphics::DayNightCycle::applySettings(), for the same layering reason as sky.
    DayNightSettings dayNight;
    bool dayNightLoaded = false;
    /// The authored "weather" block (docs/Weather.md); applied by the caller with WeatherSystem::apply().
    WeatherSettings weather;
    bool weatherLoaded = false;
    /// True when the definition authored `playBounds` (G-169); otherwise the ChunkManager derives
    /// the play bounds from the chunk extent (static worlds) or has none (streaming).
    bool playBoundsAuthored = false;
    /// The world streams (generates + evicts around the player) past its authored region. The
    /// NORM for height-based terrain since 2026-09-23; `world.streaming: false` opts out.
    bool streaming = false;
    bool storyLoaded = false;

    json toJson() const;
};

/// Subsystem pointers needed by the loader. Set by Application before loading.
struct GameSubsystems {
    ChunkManager* chunkManager = nullptr;
    Core::NPCManager* npcManager = nullptr;
    Core::EntityRegistry* entityRegistry = nullptr;
    ObjectTemplateManager* templateManager = nullptr;
    Core::PlacedObjectManager* placedObjectManager = nullptr;
    Core::DoorManager* doorManager = nullptr;
    /// Render-only decals (core/Decals.h) are one-face kinematic objects. Null: a "decals" section is skipped (counted).
    Core::KinematicVoxelManager* kinematicVoxelManager = nullptr;
    /// Pickup item props (core/ItemPropManager.h). Null: a "pickups" section is skipped (counted).
    Core::ItemPropManager* itemPropManager = nullptr;
    Core::GameEventLog* gameEventLog = nullptr;
    Core::TriggerSystem* triggerSystem = nullptr;
    Core::LocationRegistry* locationRegistry = nullptr;
    Graphics::Camera* camera = nullptr;
    UI::DialogueSystem* dialogueSystem = nullptr;
    Story::StoryEngine* storyEngine = nullptr;
    /// Shared agent that drives Guided/Autonomous NPCs (StoryDrivenBehavior). Non-owning;
    /// must outlive the spawned NPCs. Typically one RuleBasedCharacterAgent for all NPCs.
    Story::CharacterAgent* characterAgent = nullptr;

    /// Directory containing the definition being loaded. Relative structure
    /// `path` values are resolved here, independent of the process CWD.
    std::string definitionDirectory;
    /// Project/package-local structural template library. A template with no
    /// explicit `path` is resolved below this root before engine fallbacks.
    std::string grid8TemplateRoot;

    /// Squads / orders for tactical NPCs (game.json "squad" + "rank" on an NPC,
    /// "squads" at the top level). Non-owning; when null, combatants fight as
    /// individuals exactly as before.
    AI::CommandStructure* commandStructure = nullptr;

    /// When true, loadWorld applies world CONFIG (recipe, terrain params, streaming
    /// generation + radii) but skips terrain generation + flora. Set by hosts whose
    /// world DB already holds the chunks (pre-baked / previously saved projects) —
    /// previously the whole world block was dropped in that case, which silently
    /// disabled streaming generation on every relaunch of a streaming world.
    bool skipTerrainGeneration = false;

    /// Callback for spawning player entities (Application-specific).
    /// Takes (type, position, animFile) → returns entity pointer or nullptr.
    using EntitySpawnFn = std::function<Scene::Entity*(const std::string& type, const glm::vec3& pos, const std::string& animFile)>;
    EntitySpawnFn entitySpawner = nullptr;

    /// Optional callback for registering AI NPCs (Application-specific).
    /// Takes (entity, entityId, npcName, personality) → called when agencyLevel >= 1.
    using AIRegisterFn = std::function<void(Scene::Entity* entity, const std::string& entityId,
                                             const std::string& npcName, const std::string& personality)>;
    AIRegisterFn aiRegister = nullptr;

    /// G-171: the host's slain-NPC ledger. `isNpcSlain(sceneId, entityId)` -> true means the
    /// player killed this authored NPC in this scene and it must not be re-spawned, unless the
    /// NPC's definition says `"respawns": true`. Left null (the editor, a host without saves),
    /// every NPC spawns exactly as before. `activeSceneIdForLoad` is set by the SceneManager
    /// right before it calls load(), because the loader itself has no idea which scene it is
    /// loading; a single-scene game leaves it empty.
    using SlainFn = std::function<bool(const std::string& sceneId, const std::string& entityId)>;
    SlainFn isNpcSlain = nullptr;
    std::string activeSceneIdForLoad;
};

class GameDefinitionLoader {
public:
    /// Load a complete game definition. Must be called on the game loop thread.
    static GameDefinitionResult load(const json& definition, GameSubsystems& subsystems);
    static GameDefinitionResult loadImpl(const json& definition, GameSubsystems& subsystems);
    /// docs/VoxelFoundationPlan.md D3c-1: the switched world. Its edit path (bound by VoxFoundWorld); its readiness
    /// (a switched boot that is not up yet DEFERS structures + transition markers); applyDeferred places them.
    static void setSwitchedEdit(std::function<bool(const std::string&, const json&, json&)> fn);
    static void setSwitchedReady(bool ready);
    /// The last load's island check (feedback 2026-12-29 skytest: a cold boot only logged it). null = none ran yet.
    /// Read through GET /api/world/island_check (main thread).
    static json lastIslandCheck();
    /// The problem with one "pickups" entry ("" = fine). The id it gets is written to outId.
    static std::string pickupProblem(const json& entry, std::string* outId = nullptr);
    static json applyDeferred();
    /// True while a load's structures / doors / pickups wait for the switched world (applyDeferred not run yet).
    static bool hasDeferred();
    /// Do restaged characters wait for the floor (holdUntilGround) after the deferred content is applied? Only when
    /// structures are placed then: their cells and collision arrive over the next frames. With none, the terrain
    /// is already solid and a hold only froze a player authored above open ground for its whole 15 s timeout
    /// (packaged smoke 2027-01-01: spawned 1 m over a flat floor, W did nothing until the hold ran out).
    static bool restageWaitsForFloor(const json& deferredStructures);
    /// Localization catalogs + the definition's "localization" block (docs/Localization.md). load() calls it; a
    /// multi-scene host calls it with the ROOT definition at session start. Returns warnings.
    static std::vector<std::string> applyLocalization(const json& definition);

    /// Export the current game state as a game definition JSON.
    static json exportDefinition(const GameSubsystems& subsystems);

    /// Export a multi-scene game manifest as JSON.
    /// Includes scene definitions from the manifest and live camera/NPC/story
    /// for the active scene.
    static json exportMultiSceneDefinition(const SceneManifest& manifest,
                                           const std::string& activeSceneId,
                                           const GameSubsystems& subsystems);

    /// Validate a game definition without loading it.
    static std::pair<bool, std::string> validate(const json& definition);
    /// Unsupported keys in item "weapon" blocks: kept, not applied, reported (docs/WeaponProperties.md).
    static std::vector<std::string> weaponWarnings(const json& definition);

    /// Dry-run every static grid-8 template structure of `definition` against the switched world (nothing painted):
    /// one line per template that would not be placed (outside the editable region, unreadable, ...). Empty = all
    /// fit, or nothing to check. A destructive reload runs this BEFORE clearing the scene (feedback 2026-12-21).
    static std::vector<std::string> preflightTemplates(const json& definition, const GameSubsystems& subsystems);
    /// The top-level "lights" array (Graphics::SceneLights applies it). "" = valid, else the first problem.
    static std::string validateLights(const json& lights);

    /// "flat" -> "Flat": world types are case-insensitive, as in the switched-world boot.
    static std::string normalizeWorldType(std::string type);

    /// game.json npc "behavior" string -> type. "aggressive" = "combat"; "combat" with a weapon whose item has a
    /// ranged block becomes "ranged" (a pistol NPC fights at range instead of swinging it). False = unknown
    /// (the type is left Idle).
    static bool parseNpcBehavior(const std::string& behavior, const json& npcDef, NPCBehaviorType* out);

    /// Faction + real-time combat loadout (weapon, ranges, cooldowns, spells, tactics) for an NPC whose behavior is
    /// already `type`. The one implementation for game.json NPCs and live behavior switches.
    /// Read a game.json "combat" block (tags, species, alignment, armorClass, resistances {resistant|vulnerable|
    /// immune: [type names]}, saves {CON: 2}) onto an entity. Returns one warning per key it did not apply.
    static std::vector<std::string> applyCombatTraits(Scene::Entity* entity, const json& combat);
    static void applyCombatLoadout(Scene::NPCEntity* npc, NPCBehaviorType type, const json& npcDef,
                                   GameSubsystems& sub);

    /// Switch a live NPC's behavior: {"behavior":"idle|patrol|wander|follow|combat|aggressive|ranged|caster|
    /// behavior_tree|scheduled", ...loadout/patrol fields}. Fields not given come from the NPC's game.json entry
    /// (faction, weapon, ranges...). Fails, changing nothing, on an unknown behavior or a ranged NPC without a
    /// ranged weapon. `report` gets {behavior, faction, weapon}.
    static bool setNpcBehavior(Scene::NPCEntity* npc, const json& params, GameSubsystems& sub,
                               std::string* error, json* report = nullptr);

    /// Read a top-level "dayNight" block into `out`. Returns false when absent. A MULTI-SCENE
    /// game never passes its top-level document through load() - only each scene's definition
    /// - so the shell reads the world-level block with this and applies it once (G-165).
    static bool parseDayNight(const json& definition, DayNightSettings& out);
    static bool parseWeather(const json& definition, WeatherSettings& out);

    /// Check if a game definition JSON uses the multi-scene format.
    static bool isMultiScene(const json& definition) {
        return SceneManifest::isMultiScene(definition);
    }

    /// Parse a multi-scene game definition into a SceneManifest.
    /// Returns empty manifest if the JSON is not multi-scene format.
    static SceneManifest parseManifest(const json& definition);

private:
    /// bakeSeaLevelY: the game.json `water.seaLevel` (or the engine default) — the hydrology
    /// bake's Priority-Flood outlet and the seabed/altitude material gates generate against it.
    /// Persisted with the recipe; a stored recipe's value wins (the terrain was carved for it).
    static void loadWorld(const json& worldDef, float bakeSeaLevelY, GameSubsystems& sub,
                          GameDefinitionResult& result);
    static void loadStructures(const json& structures, GameSubsystems& sub, GameDefinitionResult& result,
                               const json& islandCheck = json());
    /// game.json "island_check": false | {min_cells, max_listed}. Returns "" or the reason it is malformed.
    static std::string validateIslandCheck(const json& v);
    static void loadDoors(const json& doors, GameSubsystems& sub, GameDefinitionResult& result);
    /// game.json "pickups": [{id?, item, position, yaw?, snap?}] - pickup item props placed once per world.
    static void loadPickups(const json& pickups, GameSubsystems& sub, GameDefinitionResult& result);
    /// Every transition trigger's visible marker (factored out of load(); deferred with the structures, D3c-1).
    static void placeTransitionMarkers(const json& triggers, GameSubsystems& sub);
    static void loadPlayer(const json& playerDef, GameSubsystems& sub, GameDefinitionResult& result);
    static void loadCamera(const json& cameraDef, GameSubsystems& sub, GameDefinitionResult& result);
    static void loadNPCs(const json& npcsDef, GameSubsystems& sub, GameDefinitionResult& result);
public:
    /// Empty when every trigger action type in the definition (top-level and per-scene triggers, nested
    /// on_complete / on_arrive / on_fail lists) is one the hosts run; else the first unknown one with its path and the
    /// closest real type. Also refuses a bare action passed as a definition. validate_game_definition reports it.
    static std::string unknownActionTypes(const json& definition);
    /// "" or the first unusable entity_reached_region trigger region, with its JSON path and the reason
    /// (TriggerSystem::normalizeRegion), at the top level and in every scene.
    static std::string badTriggerRegions(const json& definition);
private:
    static void loadLocations(const json& locationsDef, GameSubsystems& sub, GameDefinitionResult& result);
    static void loadStory(const json& storyDef, GameSubsystems& sub, GameDefinitionResult& result);
};

} // namespace Core
} // namespace Phyxel
