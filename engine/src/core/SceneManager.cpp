#include "core/SceneManager.h"
#include "core/LoadProgress.h"
#include "core/voxfound/BootConfig.h"

#include <string>
#include "core/GameDefinitionLoader.h"
#include "story/StoryEngine.h"
#include "core/ChunkManager.h"
#include "core/EntityRegistry.h"
#include "scene/Entity.h"
#include "core/LocationRegistry.h"
#include "core/GameEventLog.h"
#include "core/PlacedObjectManager.h"
#include "core/WorldStorage.h"
#include "graphics/Camera.h"
#include "physics/PhysicsWorld.h"
#include "utils/Logger.h"
#include <algorithm>
#include <chrono>
#include <filesystem>

namespace Phyxel {
namespace Core {

SceneManager::SceneManager() = default;
SceneManager::~SceneManager() = default;

// ============================================================================
// Configuration
// ============================================================================

void SceneManager::loadManifest(const SceneManifest& manifest) {
    manifest_ = manifest;
    resolveScenePaths();
    LOG_INFO("SceneManager", "Loaded manifest with {} scene(s), startScene='{}'",
             manifest_.scenes.size(), manifest_.startScene);
}

void SceneManager::resolveScenePaths() {
    namespace fs = std::filesystem;
    for (auto& scene : manifest_.scenes) {
        std::string dbFile = scene.getWorldDatabaseFilename();
        if (worldsDir_.empty()) {
            scene.resolvedWorldPath = dbFile;
        } else {
            scene.resolvedWorldPath = (fs::path(worldsDir_) / dbFile).string();
        }
    }
}

// ============================================================================
// Scene transitions
// ============================================================================

bool SceneManager::transitionTo(const std::string& sceneId, bool reloadIfActive) {
    lastTransitionError_.clear();
    if (isTransitioning()) {
        lastTransitionError_ = "a scene transition is already running (to '" + targetSceneId_ + "')";
        LOG_WARN("SceneManager", "Cannot transition — already transitioning");
        return false;
    }

    const auto* target = manifest_.findScene(sceneId);
    if (!target) {
        lastTransitionError_ = "scene '" + sceneId + "' is not in the manifest";
        LOG_ERROR("SceneManager", "Scene '{}' not found in manifest", sceneId);
        return false;
    }

    if (sceneId == activeSceneId_ && !reloadIfActive) {
        lastTransitionError_ = "already in scene '" + sceneId + "'";
        LOG_WARN("SceneManager", "Already in scene '{}'", sceneId);
        return false;
    }

    // HOST VETO (Ravenmere G-139). Every route into a scene change lands here -- region
    // triggers, menu buttons, the test API -- so one check covers all of them. The engine owns
    // the refusal; the host owns the policy (Ravenmere refuses while an encounter is running,
    // after a combat move walked the player through the farm's exit region mid-fight and the
    // scene changed with the wolves still alive).
    if (transitionGuard_) {
        std::string reason;
        if (!transitionGuard_(sceneId, reason)) {
            LOG_INFO("SceneManager", "Transition '{}' -> '{}' refused by the host: {}",
                     activeSceneId_, sceneId, reason.empty() ? std::string("no reason given") : reason);
            lastTransitionError_ = "refused by the game: " + (reason.empty() ? std::string("no reason given") : reason);
            return false;
        }
    }

    targetSceneId_ = sceneId;
    lastResult_ = {};
    lastResult_.fromScene = activeSceneId_;
    lastResult_.toScene = sceneId;

    // If there's an active scene, unload it first. Otherwise go straight to loading.
    if (!activeSceneId_.empty()) {
        state_ = SceneState::Unloading;
        LOG_INFO("SceneManager", "Beginning transition: '{}' -> '{}'", activeSceneId_, sceneId);
        if (callbacks_.onTransitionBegin) callbacks_.onTransitionBegin();
    } else {
        state_ = SceneState::Loading;
        LOG_INFO("SceneManager", "Loading initial scene: '{}'", sceneId);
    }

    return true;
}

// A scene's interiorVisibility (rooms/portals) sits beside its "world" block; the switched world only receives the
// world block, so it rides along as "_visibility" (feedback 2026-12-29 EndarSpire2: it was ignored in a scene).
static nlohmann::json withSceneVisibility(nlohmann::json w, const nlohmann::json& definition) {
    if (!definition.is_object()) return w;
    for (const char* key : {"interiorVisibility", "visibility"})
        if (definition.contains(key) && definition[key].is_object()) {
            if (!w.is_object()) w = nlohmann::json::object();
            w["_visibility"] = definition[key];
            break;
        }
    return w;
}

// The story world persists across scenes (arcs, variables, events). A scene definition's story.world block only
// SEEDS variables the game has not set yet: loading it used to replace the whole world state, so a menu button's
// set_story_variable before transition_scene was wiped by the world scene's initial variables (EndarSpire2 2026-12-31).
namespace {
struct StoryCarry {
    Story::StoryEngine* engine = nullptr;
    std::unordered_map<std::string, Story::WorldVariable> variables;
    std::vector<Story::WorldEvent> events;
    float worldTime = 0.0f;
    float tension = 0.0f;
    explicit StoryCarry(Story::StoryEngine* e) : engine(e) {
        if (!engine) return;
        const auto& w = engine->getWorldState();
        variables = w.variables;
        events = w.eventHistory;
        worldTime = w.worldTime;
        tension = w.dramaTension;
    }
    void restore() {
        if (!engine) return;
        auto& w = engine->getWorldState();
        for (auto& [k, v] : variables) w.variables[k] = v;   // the live value wins over the scene's seed
        if (w.eventHistory.size() < events.size()) w.eventHistory = events;
        w.worldTime = std::max(w.worldTime, worldTime);
        w.dramaTension = tension;
    }
};
}  // namespace

nlohmann::json SceneManager::sceneWorldWithContentBox(const nlohmann::json& definition) {
    return withSceneVisibility(sceneWorldContentBoxOnly(definition), definition);
}

nlohmann::json SceneManager::sceneWorldContentBoxOnly(const nlohmann::json& definition) {
    nlohmann::json w = (definition.is_object() && definition.contains("world") && definition["world"].is_object())
                           ? definition["world"] : nlohmann::json();
    // A scene's region also covers its authored content (structures, player, NPCs) - as a single-world boot does. A
    // world scene {type:"Empty"} with one template structure booted only the default box around the origin and its
    // first transition showed nothing (skytest 2026-12-27). A streaming world follows the camera instead.
    if (w.is_object() && w.value("streaming", false)) return w;
    int lo[3], hi[3];
    if (!VoxFound::authoredContentChunkBox(definition, lo, hi)) return w;
    if (!w.is_object()) w = nlohmann::json::object();
    w["_content_box"] = {{"from", {lo[0], lo[1], lo[2]}}, {"to", {hi[0], hi[1], hi[2]}}};
    return w;
}

bool SceneManager::adoptLoadedScene(const std::string& sceneId) {
    if (isTransitioning() || !manifest_.findScene(sceneId)) return false;
    activeSceneId_ = sceneId;
    state_ = SceneState::Ready;
    LOG_INFO("SceneManager", "Adopted the loaded world as scene '{}'", sceneId);
    return true;
}

bool SceneManager::loadStartScene() {
    if (manifest_.startScene.empty()) {
        LOG_ERROR("SceneManager", "No startScene defined in manifest");
        return false;
    }
    return transitionTo(manifest_.startScene);
}

void SceneManager::update(float /*deltaTime*/) {
    // The transition is driven synchronously through the state machine.
    // Each frame we advance one step if needed.
    switch (state_) {
        case SceneState::Idle:
        case SceneState::Ready:
            return; // Nothing to do

        case SceneState::Unloading: {
            const auto* target = manifest_.findScene(targetSceneId_);
            if (callbacks_.setLoadingScreen && target) {
                callbacks_.setLoadingScreen(true, target->name);
            }
            executeUnload();
            state_ = SceneState::Loading;
            // The host may have ignored the show above (a menu scene owned the screen
            // until the unload): present it again on the next update, then load.
            loadingFramePresented_ = false;
            break;
        }

        case SceneState::Loading: {
            const auto* target = manifest_.findScene(targetSceneId_);
            if (!loadingFramePresented_) {
                if (callbacks_.setLoadingScreen && target) {
                    callbacks_.setLoadingScreen(true, target->name);
                }
                loadingFramePresented_ = true;
                return;   // let the host render this frame with the loading screen up
            }
            loadingFramePresented_ = false;
            auto startTime = std::chrono::high_resolution_clock::now();

            // The whole scene load is one long main-thread step: report it through /api/status from its first
            // step (feedback 2026-12-28 skytest: ~60 s of world-region build before the definition load showed
            // load.active=false while every game-loop command expired). The definition load renames it.
            const bool ownProgress = !LoadProgress::instance().active();
            if (ownProgress) {
                LoadProgress::instance().begin("scene '" + targetSceneId_ + "'");
                LoadProgress::instance().phase("world");
                LoadProgress::instance().item("building the scene's world region", 0);
            }
            executeLoad();
            if (ownProgress && LoadProgress::instance().active()) LoadProgress::instance().end();

            auto endTime = std::chrono::high_resolution_clock::now();
            float ms = std::chrono::duration<float, std::milli>(endTime - startTime).count();
            lastResult_.transitionTimeMs = ms;

            if (lastResult_.success) {
                activeSceneId_ = targetSceneId_;
                state_ = SceneState::Ready;

                if (callbacks_.setLoadingScreen) {
                    callbacks_.setLoadingScreen(false, "");
                }
                if (callbacks_.onSceneReady) {
                    callbacks_.onSceneReady(activeSceneId_);
                }

                // Plain {} only — the logger prints printf specs literally and shifts the
                // remaining args, so "{:.1f}" renders as the text "{:.1f}" and swallows `ms`.
                LOG_INFO("SceneManager", "Scene '{}' loaded in {} ms",
                         activeSceneId_, static_cast<long long>(ms));
            } else {
                state_ = SceneState::Idle;
                if (callbacks_.setLoadingScreen) {
                    callbacks_.setLoadingScreen(false, "");
                }
                LOG_ERROR("SceneManager", "Failed to load scene '{}': {}",
                          targetSceneId_, lastResult_.error);
                if (callbacks_.onTransitionFailed) callbacks_.onTransitionFailed(lastResult_);
            }

            targetSceneId_.clear();
            break;
        }
    }
}

// ============================================================================
// Unload — tear down the current scene's per-scene state
// ============================================================================

void SceneManager::executeUnload() {
    LOG_INFO("SceneManager", "Unloading scene '{}'...", activeSceneId_);

    const auto* scene = manifest_.findScene(activeSceneId_);

    // 0. Save the PLAYER's position for re-entry (G-170 / G-36 / G-82) - FIRST, before any
    // teardown: step 3 destroys the application's entities, and the player is one of them. This
    // used to run last and save the CAMERA (in third person: behind and above the player), and
    // re-entry then moved the camera while the player was re-spawned at the scene's authored
    // entry - so the restore was invisible and the player came back at the wrong door. The first
    // L4 of the fix still came back 6.9 u off, at the camera's offset: the record ran after the
    // entity was gone and the camera fallback answered. Hence step 0. Menu/cutscene scenes have
    // no player by design and are never re-entered "where you left": skipped.
    if (subsystems_ && (!scene || scene->sceneType == SceneType::World)) {
        const Scene::Entity* player =
            subsystems_->entityRegistry ? subsystems_->entityRegistry->getEntity("player") : nullptr;
        glm::vec3 pos(0.0f);
        bool have = false;
        if (player) { pos = player->getPosition(); have = true; }
        else if (subsystems_->camera) {
            pos = subsystems_->camera->getPosition(); have = true;
            LOG_WARN("SceneManager", "No 'player' entity at unload of '{}': recording the CAMERA position for re-entry",
                     activeSceneId_);
        }
        if (have) {
            auto& rs = reentryStates_[activeSceneId_];
            rs.lastPlayerX = pos.x;
            rs.lastPlayerY = pos.y;
            rs.lastPlayerZ = pos.z;
            // (plain {} - this logger has no format specs; G-82's garbled line was a {:.1f})
            LOG_INFO("SceneManager", "Leaving '{}' at ({}, {}, {}) [{}]", activeSceneId_,
                     pos.x, pos.y, pos.z, player ? "player" : "camera");
        }
    }

    // 1. End any active dialogue before teardown
    if (callbacks_.endDialogue) {
        callbacks_.endDialogue();
    }

    // 2. Fire onExit script
    if (scene && !scene->onExitScript.empty() && callbacks_.runScript) {
        callbacks_.runScript(scene->onExitScript);
    }

    // Menu/Cutscene scenes have no entities, chunks, or physics — skip teardown.
    bool isWorldScene = !scene || scene->sceneType == SceneType::World;

    if (isWorldScene) {
        // 3. Clear application-owned entities (NPCs first, then entities)
        if (callbacks_.clearNPCs) {
            callbacks_.clearNPCs();
        }
        if (callbacks_.clearEntities) {
            callbacks_.clearEntities();
        }

        // 4. Clear scene-local story characters (arcs and world state persist)
        if (callbacks_.clearSceneStoryCharacters) {
            callbacks_.clearSceneStoryCharacters();
        }

        // 5. Reset lighting and music
        if (callbacks_.resetLighting) {
            callbacks_.resetLighting();
        }
        if (callbacks_.clearMusic) {
            callbacks_.clearMusic();
        }

        // 6. Clear objectives
        if (callbacks_.clearObjectives) {
            callbacks_.clearObjectives();
        }

        // 7. Clear locations
        if (subsystems_ && subsystems_->locationRegistry) {
            subsystems_->locationRegistry->clear();
        }

    }

    LOG_INFO("SceneManager", "Scene '{}' unloaded", activeSceneId_);
}

// ============================================================================
// Load — set up the target scene
// ============================================================================

void SceneManager::executeLoad() {
    const auto* scene = manifest_.findScene(targetSceneId_);
    if (!scene) {
        lastResult_.success = false;
        lastResult_.error = "Scene '" + targetSceneId_ + "' not found";
        return;
    }

    if (!subsystems_) {
        lastResult_.success = false;
        lastResult_.error = "No subsystems configured";
        return;
    }

    // ── Menu / Cutscene path ────────────────────────────────────────────────
    // These scene types have no world database. Skip all chunk / physics setup
    // and delegate rendering entirely to the host via onMenuSceneLoaded.
    if (scene->sceneType == SceneType::Menu || scene->sceneType == SceneType::Cutscene) {
        // Fire onEnter script if provided
        if (!scene->onEnterScript.empty() && callbacks_.runScript) {
            callbacks_.runScript(scene->onEnterScript);
        }

        // menuWorld: a menu scene MAY author a world (worldDatabase +
        // definition.world) to render BEHIND its UI — the BG3-style living
        // title screen. Loaded like world-scene terrain but with no player,
        // no NPCs, no physics (nothing walks here; the host typically orbits
        // a CameraPath over it). playerDefaults are never merged for menus.
        if (subsystems_->chunkManager && scene->definition.contains("world") &&
            !scene->resolvedWorldPath.empty()) {
            auto* cm = subsystems_->chunkManager;
            if (callbacks_.beforeWorldSave) callbacks_.beforeWorldSave();
            if (callbacks_.switchedWorldSave) callbacks_.switchedWorldSave();   // D3-scenes
            cm->cleanup();
            cm->disconnectWorldStorage();
            const bool opened = cm->initializeWorldStorage(scene->resolvedWorldPath);
            if (callbacks_.onWorldStorageChanged) callbacks_.onWorldStorageChanged();
            if (opened && callbacks_.switchedWorldLoad)   // D3-scenes
                callbacks_.switchedWorldLoad(withSceneVisibility(scene->definition["world"], scene->definition));
            if (opened) {
                subsystems_->activeSceneIdForLoad = scene->id;   // G-171: for the slain ledger
                StoryCarry carry(subsystems_->storyEngine);
                auto result = GameDefinitionLoader::load(scene->definition, *subsystems_);
                carry.restore();
                if (result.success) {
                    LOG_INFO("SceneManager", "menuWorld loaded behind menu scene '{}'",
                             scene->id);
                } else {
                    LOG_WARN("SceneManager", "menuWorld load failed for '{}': {}",
                             scene->id, result.error);
                }
            }
        }

        // A menu scene with no world still seeds its story variables (EndarSpire2 2027-01-01: a character-creation
        // menu needs its starting stats and point budget). Same rule as world scenes: only variables the game has
        // not set yet, so a value chosen earlier survives coming back to the menu.
        if (subsystems_->storyEngine && !scene->definition.contains("world")) {
            const auto& def = scene->definition;
            const nlohmann::json* vars = nullptr;
            if (def.contains("story") && def["story"].is_object() && def["story"].contains("world") &&
                def["story"]["world"].is_object() && def["story"]["world"].contains("variables") &&
                def["story"]["world"]["variables"].is_object())
                vars = &def["story"]["world"]["variables"];
            if (vars) {
                auto& ws = subsystems_->storyEngine->getWorldState();
                for (auto& [key, val] : vars->items()) {
                    if (ws.getVariable(key)) continue;
                    if (val.is_boolean()) ws.setVariable(key, val.get<bool>());
                    else if (val.is_number_integer()) ws.setVariable(key, val.get<int>());
                    else if (val.is_number_float()) ws.setVariable(key, val.get<float>());
                    else if (val.is_string()) ws.setVariable(key, val.get<std::string>());
                }
            }
        }

        // Notify host so it can build and show the menu UI
        if (callbacks_.onMenuSceneLoaded) {
            callbacks_.onMenuSceneLoaded(*scene);
        }

        // Emit scene_loaded event for MCP polling
        if (subsystems_->gameEventLog) {
            subsystems_->gameEventLog->emit("scene_loaded", {
                {"scene_id", targetSceneId_},
                {"scene_name", scene->name},
                {"from_scene", lastResult_.fromScene},
                {"scene_type", scene->sceneType == SceneType::Menu ? "menu" : "cutscene"}
            });
        }

        lastResult_.success = true;
        lastResult_.error.clear();
        return;
    }

    // ── World path ──────────────────────────────────────────────────────────
    // 1. Save dirty chunks from previous scene and switch world database.
    // Placed-object RECORDS save/load WITH the chunks (the ghost-record rule:
    // a record persisted without its voxels is a ghost on the next load), and
    // the registry is per-scene — carry-over records would point into the new
    // scene's terrain.
    if (subsystems_->chunkManager) {
        auto* cm = subsystems_->chunkManager;
        if (callbacks_.beforeWorldSave) callbacks_.beforeWorldSave();   // WaterCore 47: live water into the chunks first
        if (callbacks_.switchedWorldSave) callbacks_.switchedWorldSave();   // D3-scenes: the leaving region into its DB
        if (subsystems_->placedObjectManager) {
            auto* ws = cm->m_streamingManager.getWorldStorage();
            if (ws) subsystems_->placedObjectManager->saveToDb(ws->getDb());
        }
        cm->cleanup();
        cm->disconnectWorldStorage();
        if (subsystems_->placedObjectManager) subsystems_->placedObjectManager->clear();

        // Initialize storage with the new scene's DB
        if (!scene->resolvedWorldPath.empty()) {
            if (!cm->initializeWorldStorage(scene->resolvedWorldPath)) {
                if (callbacks_.onWorldStorageChanged) callbacks_.onWorldStorageChanged();   // none attached: the last world's state still goes
                lastResult_.success = false;
                lastResult_.error = "Failed to open world database: " + scene->resolvedWorldPath;
                return;
            }

            // (Pre-baked chunks were loaded into today's Chunk store here; it went with D4.)
            // WaterCore 58 item 3 (main): a DB-only scene generates nothing - a previous scene's streaming generation must
            // not stay on (the pre-baked chunk loads that followed here went with D4; the switched world boots the DB).
            if (!scene->definition.contains("world")) cm->configureStreamingGeneration(false);
            // Restore the new scene's placed-object records alongside its chunks.
            if (subsystems_->placedObjectManager) {
                auto* ws = cm->m_streamingManager.getWorldStorage();
                if (ws) subsystems_->placedObjectManager->loadFromDb(ws->getDb());
            }
            if (callbacks_.switchedWorldLoad)   // D3-scenes: the arriving region (the scene's world, or its DB)
                callbacks_.switchedWorldLoad(sceneWorldWithContentBox(scene->definition));
        }
        if (callbacks_.onWorldStorageChanged) callbacks_.onWorldStorageChanged();   // WaterCore 47: the new world's records
    }

    // 2. Build the definition to load. Merge playerDefaults if scene doesn't specify player.
    json defToLoad = scene->definition;
    if (defToLoad.is_null()) defToLoad = json::object();   // a scene added at runtime with no definition: its world DB is all it has
    if (!defToLoad.contains("player") && !manifest_.playerDefaults.is_null()) {
        defToLoad["player"] = manifest_.playerDefaults;
    }

    // The respawn point, from the definition as authored (with playerDefaults) - before re-entry moves the start.
    glm::vec3 authoredSpawn(0.0f);
    const bool authoredSpawnSet = authoredSpawnPoint(defToLoad, authoredSpawn);

    // 2b. Re-entry: the player spawns where they LEFT (G-170). The loader places the player from
    // def["player"]["position"], so the recorded position goes in there.
    if (auto it = reentryStates_.find(targetSceneId_); it != reentryStates_.end() && it->second.visited)
        applyReentryPosition(defToLoad, it->second);

    // 3. Load via GameDefinitionLoader (world → structures → player → camera → NPCs → story)
    subsystems_->activeSceneIdForLoad = scene->id;   // G-171: the loader cannot know this itself
    StoryCarry carry(subsystems_->storyEngine);
    auto result = GameDefinitionLoader::load(defToLoad, *subsystems_);
    carry.restore();
    if (!result.success) {
        lastResult_.success = false;
        lastResult_.error = "GameDefinitionLoader failed: " + result.error;
        return;
    }
    lastResult_.playerSpawnPointSet = authoredSpawnSet;
    lastResult_.playerSpawnPoint = authoredSpawn;

    // 4. Re-entry: the player was spawned at the recorded position by the loader (2b). The
    // camera rig follows the player; setting the camera here used to be the ONLY restore.
    if (auto reIt = reentryStates_.find(targetSceneId_); reIt != reentryStates_.end() && reIt->second.visited) {
        const auto& rs = reIt->second;
        LOG_INFO("SceneManager", "Re-entered '{}': player spawned where they left ({}, {}, {})",
                 targetSceneId_, rs.lastPlayerX, rs.lastPlayerY, rs.lastPlayerZ);
        // no player was spawned (a scene with none, or no spawner): what was saved on leaving was the CAMERA's position - put it back
        // (G-170 moved the restore to the player; a player-less scene then came back at its definition's camera)
        if (!result.playerSpawned && subsystems_->camera)
            subsystems_->camera->setPosition(glm::vec3(rs.lastPlayerX, rs.lastPlayerY, rs.lastPlayerZ));
    }

    // 5. Rebuild navigation grid
    if (callbacks_.rebuildNavGrid) {
        callbacks_.rebuildNavGrid();
    }

    // 6. Fire onEnter script
    if (!scene->onEnterScript.empty() && callbacks_.runScript) {
        callbacks_.runScript(scene->onEnterScript);
    }

    // 7. Track re-entry state
    reentryStates_[targetSceneId_].visited = true;

    // 8. Emit scene_loaded event for MCP polling
    if (subsystems_->gameEventLog) {
        subsystems_->gameEventLog->emit("scene_loaded", {
            {"scene_id", targetSceneId_},
            {"scene_name", scene->name},
            {"from_scene", lastResult_.fromScene}
        });
    }

    lastResult_.success = true;
    lastResult_.error.clear();
}

// ============================================================================
// Queries
// ============================================================================

const SceneDefinition* SceneManager::getActiveScene() const {
    return manifest_.findScene(activeSceneId_);
}

std::vector<std::string> SceneManager::getSceneIds() const {
    std::vector<std::string> ids;
    ids.reserve(manifest_.scenes.size());
    for (const auto& s : manifest_.scenes) {
        ids.push_back(s.id);
    }
    return ids;
}

const SceneDefinition* SceneManager::findScene(const std::string& id) const {
    return manifest_.findScene(id);
}

// ============================================================================
// Runtime scene management
// ============================================================================

void SceneManager::addScene(const SceneDefinition& scene) {
    // Resolve the path
    SceneDefinition copy = scene;
    std::string dbFile = copy.getWorldDatabaseFilename();
    if (!worldsDir_.empty()) {
        copy.resolvedWorldPath = (std::filesystem::path(worldsDir_) / dbFile).string();
    } else {
        copy.resolvedWorldPath = dbFile;
    }
    manifest_.scenes.push_back(std::move(copy));
    LOG_INFO("SceneManager", "Added scene '{}' ({} total)", scene.id, manifest_.scenes.size());
}

bool SceneManager::removeScene(const std::string& sceneId) {
    if (sceneId == activeSceneId_) {
        LOG_WARN("SceneManager", "Cannot remove the active scene '{}'", sceneId);
        return false;
    }
    auto it = std::find_if(manifest_.scenes.begin(), manifest_.scenes.end(),
                           [&](const SceneDefinition& s) { return s.id == sceneId; });
    if (it == manifest_.scenes.end()) return false;
    manifest_.scenes.erase(it);
    reentryStates_.erase(sceneId);
    return true;
}

bool SceneManager::authoredSpawnPoint(const nlohmann::json& def, glm::vec3& out) {
    if (!def.contains("player") || !def["player"].is_object()) return false;
    const auto& p = def["player"];
    glm::vec3 v(16.0f, 20.0f, 16.0f);   // GameDefinitionLoader::loadPlayer's default start
    auto read = [](const nlohmann::json& o, glm::vec3& into) {
        if (o.is_object()) into = {o.value("x", into.x), o.value("y", into.y), o.value("z", into.z)};
        else if (o.is_array() && o.size() == 3 && o[0].is_number() && o[1].is_number() && o[2].is_number())
            into = {o[0].get<float>(), o[1].get<float>(), o[2].get<float>()};
    };
    if (p.contains("position")) read(p["position"], v);
    for (const char* k : {"spawnPoint", "spawn_point"})
        if (p.contains(k) && p[k].is_object()) read(p[k], v);
    out = v;
    return true;
}

void SceneManager::applyReentryPosition(nlohmann::json& def, const SceneReentryState& rs) {
    if (!rs.visited) return;
    if (!def.contains("player") || !def["player"].is_object()) def["player"] = nlohmann::json::object();
    def["player"]["position"] = {{"x", rs.lastPlayerX}, {"y", rs.lastPlayerY}, {"z", rs.lastPlayerZ}};
}

const SceneManager::SceneReentryState* SceneManager::getReentryState(const std::string& sceneId) const {
    auto it = reentryStates_.find(sceneId);
    return (it != reentryStates_.end()) ? &it->second : nullptr;
}

} // namespace Core
} // namespace Phyxel
