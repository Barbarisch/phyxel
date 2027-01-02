#include "core/Decals.h"
#include "core/GameApiService.h"
#include "core/AmbientEmitters.h"
#include "core/AmbientVfx.h"
#include "core/Localization.h"
#include "core/ObjectiveTracker.h"
#include "core/PerfApi.h"
#include "core/QualitySettings.h"
#include "ui/DialogueSystem.h"
#include "ui/MenuDefinition.h"

#include "core/APICommandQueue.h"
#include "core/CommandRegistry.h"
#include "core/EngineAPIServer.h"
#include "core/EngineRuntime.h"
#include "core/ChunkManager.h"
#include "core/InteractionManager.h"
#include "core/DoorManager.h"
#include "ui/WindowManager.h"
#include <GLFW/glfw3.h>
#include "core/GameSettings.h"     // Core::stringToKey
#include "core/NPCManager.h"
#include "core/NavGrid.h"
#include "core/AStarPathfinder.h"
#include "core/TriggerSystem.h"
#include "core/EntityRegistry.h"
#include "core/CombatDirector.h"
#include "core/HostActions.h"
#include "core/CombatAISystem.h"
#include "core/PlayerTurnController.h"
#include "core/ClickToMove.h"
#include "core/DiceSystem.h"
#include "core/CharacterSheet.h"
#include "core/SpellcasterComponent.h"
#include "core/HealthComponent.h"
#include "core/CombatSystem.h"
#include "core/CinematicTimeline.h"
#include "core/NpcMoveOrders.h"
#include "core/PathMotion.h"
#include "core/Subtitles.h"
#include "core/VideoPlayback.h"
#include "core/Props.h"
#include "core/DamageTypes.h"
#include "core/CombatLog.h"
#include "core/AudioSystem.h"
#include "core/AmbienceDirector.h"
#include "core/AssetManager.h"
#include "scene/Entity.h"
#include <map>
#include <array>
#include "core/Inventory.h"
#include "core/LootContainerManager.h"
#include "core/WorldFixtures.h"
#include "core/SceneManager.h"
#include "core/SceneDefinition.h"
#include "graphics/RenderCoordinator.h"
#include "core/NpcHeldItems.h"
#include "core/NpcTorchPolicy.h"
#include "core/ItemEffectSystem.h"
#include "core/RangedWeaponSystem.h"
#include "core/RealTimePlayerCombat.h"
#include "core/PartyCommandController.h"
#include "core/CharacterHeldItem.h"
#include "core/VfxSystem.h"
#include "core/DayNightSettings.h"
#include "vulkan/VulkanDevice.h"
#include <algorithm>
#include "utils/GpuProfiler.h"   // G-18: per-pass GPU timings in the shipped build
#include "graphics/Camera.h"
#include "input/InputManager.h"
#include "ui/GameScreen.h"
#include "ui/UISystem.h"
#include "ui/UiWidgetsApi.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "scene/NPCEntity.h"
#include "scene/behaviors/CombatBehavior.h"
#include "utils/PerformanceMonitor.h"
#include "utils/Logger.h"

#include <GLFW/glfw3.h>
#include "stb_image_write.h"
#include <cctype>
#include <chrono>
#include <filesystem>

namespace Phyxel {
namespace Core {

using nlohmann::json;

GameApiService::GameApiService() = default;
GameApiService::~GameApiService() { stop(); }

bool GameApiService::isRunning() const { return server_ && server_->isRunning(); }
int  GameApiService::port() const { return server_ ? server_->getPort() : 0; }

static const char* screenStateStr(UI::ScreenState s) {
    using S = UI::ScreenState;
    switch (s) {
        case S::Playing:          return "playing";
        case S::Paused:           return "paused";
        case S::MainMenu:         return "menu";
        case S::Inventory:        return "inventory";
        case S::Character:        return "character";
        case S::Settings:         return "settings";
        case S::KeybindingRebind: return "settings";
        case S::Intro:            return "intro";
        case S::Narrative:        return "narrative";
        case S::Loading:          return "loading";
        case S::Victory:          return "victory";
        case S::Credits:          return "credits";
        case S::GameOver:         return "game_over";
    }
    return "unknown";
}

static const char* cameraModeStr(Graphics::CameraMode mode) {
    using M = Graphics::CameraMode;
    switch (mode) {
        case M::FirstPerson: return "first_person";
        case M::ThirdPerson: return "third_person";
        case M::Free:        return "free";
    }
    return "unknown";
}

bool GameApiService::start(int port) {
    if (isRunning()) return false;
    if (!EngineAPIServer::isPortAvailable(port)) {
        LOG_WARN("GameApiService", "API port {} unavailable — test API not started", port);
        return false;
    }
    queue_ = std::make_unique<APICommandQueue>();
    registry_ = std::make_unique<CommandRegistry>();
    server_ = std::make_unique<EngineAPIServer>(queue_.get(), port);

    // --- Read-only handlers (run on the HTTP thread; must not mutate) ---------
    server_->setWorldStateHandler([this]() -> json {
        json entities = entityRegistry ? entityRegistry->toJson() : json::array();
        // Guarantee the player is present (harness looks for id == "player").
        bool hasPlayer = false;
        for (const auto& e : entities)
            if (e.value("id", std::string()) == "player") { hasPlayer = true; break; }
        if (!hasPlayer && playerProvider) {
            if (auto* p = playerProvider()) {
                const glm::vec3 pos = p->getPosition();
                entities.push_back({{"id", "player"}, {"type", "animated"},
                                    {"position", {{"x", pos.x}, {"y", pos.y}, {"z", pos.z}}},
                                    {"yaw", p->getYaw()},                 // logical facing (rad)
                                    {"strafe_lean", p->getStrafeLean()}}); // drawn-body lean (rad, G-118)
            }
        }
        json state = {{"entities", entities}, {"entity_count", entities.size()}};
        // The player's facing + drawn-body lean (G-118) - not part of the registry's entity
        // JSON, so the harness can verify the run-strafe lean numerically.
        if (playerProvider) {
            if (auto* p = playerProvider())
                state["player"] = {{"yaw", p->getYaw()}, {"strafe_lean", p->getStrafeLean()}};
        }
        // Report the REAL rig-driven camera, not InputManager's free-cam copy —
        // a rig (third_person/overhead) repositions Graphics::Camera every frame
        // and never writes back to InputManager, so the copy goes stale the
        // moment gameplay cameras engage. (Found by the BG3 tactical-camera
        // probe: the API showed the boot pose through an entire rig swap.)
        if (runtime && runtime->getCamera()) {
            auto* cam = runtime->getCamera();
            const glm::vec3 c = cam->getPosition();
            state["camera"] = {{"position", {{"x", c.x}, {"y", c.y}, {"z", c.z}}},
                               {"yaw", cam->getYaw()}, {"pitch", cam->getPitch()},
                               {"fov", cam->getFovYDegrees()},
                               {"mode", cameraModeStr(cam->getMode())}};
        } else if (runtime && runtime->getInputManager()) {
            auto* im = runtime->getInputManager();
            const glm::vec3 c = im->getCameraPosition();
            state["camera"] = {{"position", {{"x", c.x}, {"y", c.y}, {"z", c.z}}},
                               {"yaw", im->getYaw()}, {"pitch", im->getPitch()}};
        }
        return state;
    });

    server_->setEngineTimingHandler([this]() -> json {
        double fps = 0.0;
        if (runtime && runtime->getPerformanceMonitor()) {
            const auto& ft = runtime->getPerformanceMonitor()->getCurrentFrameTiming();
            if (ft.cpuFrameTime > 0.0) fps = 1000.0 / ft.cpuFrameTime;
            return {{"fps", fps}, {"cpuFrameTime", ft.cpuFrameTime}};
        }
        return {{"fps", fps}};
    });

    // /api/rpg/<action> (incl. combat/*) — bounce through the command queue so
    // the handlers run on the game-loop thread via pump(), same as every other
    // command. (The editor's rpg handler runs on the HTTP thread and must queue
    // player intents itself; here the queue does that uniformly.)
    server_->setRpgHandler([this](const std::string& action, const json& params) -> json {
        return server_->queueAndWait(action, params);
    });

    registerCommands();
    if (!server_->start()) {
        LOG_ERROR("GameApiService", "EngineAPIServer failed to start on port {}", port);
        server_.reset(); queue_.reset(); registry_.reset();
        return false;
    }
    LOG_INFO("GameApiService", "Standalone test API listening on 127.0.0.1:{} ({})",
             port, projectName.empty() ? "game" : projectName.c_str());
    return true;
}

void GameApiService::registerCommands() {
    auto& reg = *registry_;

    // GPU debris: the editor's handlers, shared (Phase 5b). Resolved per command.
    registerDebrisCommands(reg, [this]() { return debrisContext ? debrisContext() : DebrisApiContext{}; });

    auto doorReply = [this](json& r) {
        if (!doorManager) { r = {{"error", "DoorManager not available"}}; return; }
        json doors = json::array();
        for (const auto& [id, door] : doorManager->getDoors()) {
            doors.push_back({{"placed_object_id", id}, {"kinematic_object_id", door.kineticObjId},
                             {"open", door.isOpen}, {"locked", door.locked},
                             {"npc_auto_open", door.npcAutoOpen},
                             {"key_item_id", door.keyItemId},
                             {"settled", door.settled}, {"current_angle", door.currentAngle},
                             {"target_angle", door.targetAngle},
                             {"hinge", {{"x", door.worldHingePos.x}, {"y", door.worldHingePos.y},
                                        {"z", door.worldHingePos.z}}}});
        }
        r = {{"success", true}, {"count", doors.size()}, {"doors", std::move(doors)}};
    };
    reg.on("list_doors", [doorReply](const APICommand&, json& r) { doorReply(r); });
    reg.on("video_state", [this](const APICommand&, json& r) {   // core/VideoPlayback.h (as the editor)
        r = video ? video->status() : json{{"active", false}};
        r["success"] = true;
    });
    reg.on("video_control", [this](const APICommand& cmd, json& r) {   // play / stop / skip (as the editor)
        if (!video) { r = {{"success", false}, {"error", "this game has no video player"}}; return; }
        r = video->control(cmd.params);
    });
    reg.on("subtitle_state", [this](const APICommand&, json& r) {   // core/Subtitles.h (as the editor)
        r = subtitles ? subtitles->status() : json{{"active", false}};
        r["success"] = true;
    });
    reg.on("npc_moves", [this](const APICommand&, json& r) {   // core/NpcMoveOrders.h (as the editor)
        r = npcMoves ? npcMoves->status(npcManager) : json{{"orders", json::array()}, {"count", 0}};
        r["success"] = true;
    });
    reg.on("list_paths", [this](const APICommand&, json& r) {   // core/PathMotion.h + core/Props.h (as the editor)
        r = {{"success", true},
             {"paths", pathMotion ? pathMotion->status() : json::array()},
             {"seated", pathMotion ? pathMotion->seatedStatus() : json::array()},
             {"props", kinematicVoxelManager ? listProps(*kinematicVoxelManager) : json::array()},
             {"cue_failures", triggers ? triggers->actionFailuresFrom("path:") : json::array()}};
    });
    for (const char* op : {"list", "add", "remove"}) {   // core/Decals.h (same command as the editor)
        const std::string name = std::string(op) + (std::string(op) == "list" ? "_decals" : "_decal");
        reg.on(name, [this, op = std::string(op)](const APICommand& cmd, json& r) {
            r = decalCommand(kinematicVoxelManager, op, cmd.params);
        });
    }
    // The shared EngineAPIServer already owns the editor's
    // POST /api/debug/voxfound_preview route. Standalone test mode implements
    // only its production-safe save action so produce_game can pre-bake the
    // exact switched world without shipping editor/MCP tooling.
    reg.on("voxfound_preview", [this](const APICommand& cmd, json& r) {
        if (!cmd.params.value("save", false)) {
            r = {{"error", "standalone voxfound_preview supports only save"}};
            return;
        }
        if (!voxFoundSaveProvider) {
            r = {{"error", "switched-world save not available"}};
            return;
        }
        r = voxFoundSaveProvider();
    });
    reg.on("toggle_door", [this, doorReply](const APICommand& cmd, json& r) {
        if (!doorManager) { r = {{"error", "DoorManager not available"}}; return; }
        doorManager->toggle(cmd.params.value("placed_object_id", "")); doorReply(r);
    });
    reg.on("open_door", [this, doorReply](const APICommand& cmd, json& r) {
        if (!doorManager) { r = {{"error", "DoorManager not available"}}; return; }
        doorManager->open(cmd.params.value("placed_object_id", "")); doorReply(r);
    });
    reg.on("close_door", [this, doorReply](const APICommand& cmd, json& r) {
        if (!doorManager) { r = {{"error", "DoorManager not available"}}; return; }
        doorManager->close(cmd.params.value("placed_object_id", "")); doorReply(r);
    });
    reg.on("set_door_lock", [this, doorReply](const APICommand& cmd, json& r) {
        if (!doorManager) { r = {{"error", "DoorManager not available"}}; return; }
        const std::string given = cmd.params.value("door_id", cmd.params.value("placed_object_id", std::string()));
        const bool hasKey = cmd.params.contains("key_item_id") && cmd.params["key_item_id"].is_string();
        const std::string key = hasKey ? cmd.params["key_item_id"].get<std::string>() : std::string();
        if (!doorManager->setLocked(given, cmd.params.value("locked", true), hasKey ? &key : nullptr)) {
            r = {{"success", false}, {"error", "no door '" + given + "'"}};
            return;
        }
        doorReply(r);
    });

    // The HTTP routes are shared with the editor host, so a packaged game's
    // objective API must expose the same commands against its own tracker.
    reg.on("get_objectives", [this](const APICommand&, json& r) {
        if (!objectiveTracker) { r = {{"error", "ObjectiveTracker not available"}}; return; }
        r = objectiveTracker->toJson();
    });
    reg.on("manage_objectives", [this](const APICommand& cmd, json& r) {
        if (!objectiveTracker) { r = {{"error", "ObjectiveTracker not available"}}; return; }
        const std::string action = cmd.params.value("action", "");
        if (action == "add") {
            const std::string id = cmd.params.value("id", "");
            const std::string title = cmd.params.value("title", "");
            if (id.empty() || title.empty()) {
                r = {{"error", "Missing 'id' and 'title' for add"}};
                return;
            }
            const bool ok = objectiveTracker->addObjective(
                id, title, cmd.params.value("description", ""),
                cmd.params.value("category", "main"), cmd.params.value("priority", 0),
                cmd.params.value("hidden", false));
            r = {{"added", ok}, {"objectives", objectiveTracker->toJson()}};
        } else if (action == "complete") {
            const bool ok = objectiveTracker->completeObjective(cmd.params.value("id", ""));
            r = {{"completed", ok}, {"objectives", objectiveTracker->toJson()}};
        } else if (action == "fail") {
            const bool ok = objectiveTracker->failObjective(cmd.params.value("id", ""));
            r = {{"failed", ok}, {"objectives", objectiveTracker->toJson()}};
        } else if (action == "remove") {
            const bool ok = objectiveTracker->removeObjective(cmd.params.value("id", ""));
            r = {{"removed", ok}, {"objectives", objectiveTracker->toJson()}};
        } else if (action == "clear") {
            objectiveTracker->clear();
            r = {{"cleared", true}};
        } else {
            r = {{"error", "Unknown objective action. Use: add, complete, fail, remove, clear"}};
        }
    });

    reg.on("get_render_stats", [this](const APICommand&, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        const auto& s = renderCoordinator->getLastFrameStats();
        const auto vf = renderCoordinator->voxFoundCullStats();
        const uint32_t vfFaces = vf[2] ? vf[2] : renderCoordinator->voxFoundPreviewFacesDrawn();
        const auto light = renderCoordinator->getLightManager().census();
        const uint32_t vfChunks = renderCoordinator->voxFoundRangesDrawn();
        r = {{"visible_chunk_count", uint64_t(s.visibleChunkCount) + vfChunks},
             {"total_visible_faces", uint64_t(s.totalVisibleFaces) + vfFaces},
             {"legacy_visible_chunk_count", s.visibleChunkCount},
             {"legacy_visible_faces", s.totalVisibleFaces},
             {"far_tiles_drawn", s.farTilesDrawn},
             {"far_tree_card_draws", s.farTreeCardDraws},
             {"far_tree_mask_resident_columns", s.farTreeMaskResidentColumns},
             // G-147: is the camera's own character currently suppressed because the camera sits
             // inside it? Exposed so "the body no longer clips in first person" is an assertion a
             // harness can make, rather than a human squinting at a screenshot.
             {"camera_owner_hidden", renderCoordinator->cameraOwnerHidden()},
             {"camera_owner_alpha", renderCoordinator->cameraOwnerAlpha()},
             {"characters_drawn_main", renderCoordinator->getCharacterRenderStats().drawnMain},
             {"voxfound_preview", {
                 {"shown", renderCoordinator->voxFoundPreviewShown()},
                 {"chunks_total", renderCoordinator->voxFoundPreviewRangesTotal()},
                 {"chunks_drawn", vfChunks},
                 {"chunks_culled", renderCoordinator->voxFoundRangesCulled()},
                 {"chunks_occluded", renderCoordinator->voxFoundRangesOccluded()},
                 {"portal_rooms_visible", renderCoordinator->voxFoundPortalRoomsVisible()},
                 {"portal_clusters_culled", renderCoordinator->voxFoundPortalClustersCulled()},
                 {"faces_resident", renderCoordinator->voxFoundPreviewFacesResident()},
                 {"faces_drawn", vfFaces}, {"clusters", vf[0]}, {"draw_commands", vf[1]}}},
             {"lights", {
                 {"registered", light.registeredPoint + light.registeredSpot},
                 {"uploaded", light.uploadedPoint + light.uploadedSpot},
                 {"registered_point", light.registeredPoint}, {"uploaded_point", light.uploadedPoint},
                 {"registered_spot", light.registeredSpot}, {"uploaded_spot", light.uploadedSpot},
                 {"grouped_area_point", light.groupedAreaPoint},
                 {"grouped_area_point_uploaded", light.groupedAreaPointUploaded},
                 {"dropped_point", light.droppedPoint}, {"dropped_spot", light.droppedSpot}}}};
        // docs/VoxelFoundationPlan.md D3-core: the switched (1/8 m) world draws through its own path -- its clusters
        // and faces drawn, read back from the last completed frame (0 when nothing switched is drawn)
        r["voxfound_clusters"] = vf[0];
        r["voxfound_faces"] = vfFaces;
    });

    // Audio observability: listener pose + pool counts, straight from the real
    // AudioSystem (getListenerPosition reads back from miniaudio, not a cache).
    // This is what makes "the listener follows the camera in a SHIPPED game"
    // falsifiable — before the EngineRuntime::endFrame() wiring, packaged games
    // never updated the listener and had no way to even observe that.
    reg.on("get_audio_state", [this](const APICommand&, json& r) {
        Core::AudioSystem* audio = runtime ? runtime->getAudioSystem() : nullptr;
        if (!audio) { r = {{"error", "AudioSystem not available"}}; return; }
        const glm::vec3 lp = audio->getListenerPosition();
        r = {{"success", true},
             {"listener", {{"x", lp.x}, {"y", lp.y}, {"z", lp.z}}},
             {"active_sounds", audio->activeSoundCount()},
             {"pooled_sounds", audio->pooledSoundCount()},
             {"active_loops", audio->activeLoopCount()},
             {"latest_sequence", audio->latestPlaybackSequence()},
             {"dialogue_ducking", audio->dialogueDuckingActive()}};
        r["active_playback"] = json::array();
        for (const auto& voice : audio->activePlaybacks()) {
            r["active_playback"].push_back({
                {"voice_id", voice.voiceId}, {"event", voice.eventId},
                {"file", voice.filePath}, {"channel", AudioSystem::channelName(voice.channel)},
                {"kind", voice.kind}});
        }
        r["events"] = json::array();
        for (const auto& event : audio->playbackEvents(0, 64)) {
            r["events"].push_back({
                {"sequence", event.sequence}, {"voice_id", event.voiceId},
                {"type", event.type}, {"event", event.eventId}, {"file", event.filePath},
                {"channel", AudioSystem::channelName(event.channel)}, {"kind", event.kind}});
        }
        if (auto* amb = runtime->getAmbienceDirector()) {
            r["ambience"] = {{"context", amb->activeContext()},
                             {"crossfades", amb->crossfadeCount()}};
        }
    });

    // Fire a sound through the real AudioSystem (2D, or 3D when x/y/z given) so
    // a harness can exercise playback + pool behavior in the shipped build.
    reg.on("play_sound", [this](const APICommand& cmd, json& r) {
        Core::AudioSystem* audio = runtime ? runtime->getAudioSystem() : nullptr;
        if (!audio) { r = {{"error", "AudioSystem not available"}}; return; }
        const std::string file = cmd.params.value("file", "");
        if (file.empty()) { r = {{"error", "Missing 'file' field"}}; return; }
        const std::string path = Core::AssetManager::instance().resolveSound(file);
        {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(path, ec)) {
                r = {{"success", false}, {"error", "no sound file '" + file + "' (looked for " + path + ")"}};
                return;
            }
        }
        const float volume = cmd.params.value("volume", 1.0f);
        if (cmd.params.contains("x") && cmd.params.contains("y") && cmd.params.contains("z")) {
            glm::vec3 pos(cmd.params["x"].get<float>(), cmd.params["y"].get<float>(),
                          cmd.params["z"].get<float>());
            audio->playSound3D(path, pos, AudioChannel::SFX, volume);
            r = {{"success", true}, {"mode", "3D"}, {"file", file}};
        } else {
            audio->playSound(path, AudioChannel::SFX, volume);
            r = {{"success", true}, {"mode", "2D"}, {"file", file}};
        }
        r["active_sounds"] = audio->activeSoundCount();
    });

    reg.on("get_player_state", [this](const APICommand&, json& r) {
        Scene::AnimatedVoxelCharacter* ch = playerProvider ? playerProvider() : nullptr;
        if (!ch) { r = {{"success", false}, {"error", "No player character"}}; return; }
        const glm::vec3 p = ch->getPosition();
        const glm::vec3 v = ch->getControllerVelocity();
        r = {{"success", true},
             {"position", {{"x", p.x}, {"y", p.y}, {"z", p.z}}},
             {"velocity", {{"x", v.x}, {"y", v.y}, {"z", v.z}}},
             {"grounded", ch->isGrounded()},
             {"facing_yaw", ch->getYaw()},   // radians; model faces +Z at yaw 0
             {"state", ch->stateToString(ch->getAnimationState())}};
        if (auto* hc = ch->getHealthComponent()) {
            r["health"]     = hc->getHealth();
            r["max_health"] = hc->getMaxHealth();
        }
    });

    // POST /api/rpg/entity_health {id} — HP of ANY entity. Damage was
    // previously invisible to a harness: /api/state carries no HP and
    // get_player_state had none either, so "did that spell actually hurt
    // anyone" could only be inferred from logs.
    // The shared HTTP server exposes animation routes for both editor and
    // standalone hosts. Wire the standalone side too, so packaged playthroughs
    // can prove a scripted gesture reached the live character instead of
    // inferring it from authored JSON or logs.
    auto resolveCharacter = [this](std::string id) -> Scene::AnimatedVoxelCharacter* {
        if (id.empty() || id == "player")
            return playerProvider ? playerProvider() : nullptr;
        Scene::Entity* entity = entityRegistry ? entityRegistry->getEntity(id) : nullptr;
        if (!entity && entityRegistry && id.rfind("npc_", 0) != 0)
            entity = entityRegistry->getEntity("npc_" + id);
        if (auto* npc = dynamic_cast<Scene::NPCEntity*>(entity))
            return npc->getAnimatedCharacter();
        return dynamic_cast<Scene::AnimatedVoxelCharacter*>(entity);
    };
    reg.on("list_animations", [resolveCharacter](const APICommand& cmd, json& r) {
        const std::string id = cmd.params.value("id", "player");
        auto* ch = resolveCharacter(id);
        if (!ch) { r = {{"error", "unknown animated entity"}, {"id", id}}; return; }
        r = {{"success", true}, {"id", id}, {"animations", ch->getAnimationNames()}};
    });
    reg.on("get_animation_state", [resolveCharacter](const APICommand& cmd, json& r) {
        const std::string id = cmd.params.value("id", "player");
        auto* ch = resolveCharacter(id);
        if (!ch) { r = {{"error", "unknown animated entity"}, {"id", id}}; return; }
        r = {{"success", true},
             {"id", id},
             {"state", ch->stateToString(ch->getAnimationState())},
             {"clip", ch->getCurrentClipName()},
             {"progress", ch->getAnimationProgress()},
             {"duration", ch->getAnimationDuration()},
             {"anim_time", ch->getAnimTime()},
             {"blending", ch->isCrossfading()},
             {"blend_seconds", ch->activeBlendDuration()},
             {"yaw", ch->getYaw()},
             {"is_sitting", ch->isSitting()}};
        const glm::vec3 seat = ch->getSeatSurfacePos();
        r["seat_surface"] = {{"x", seat.x}, {"y", seat.y}, {"z", seat.z}};
        r["bone_bounds"] = json::array();
        for (const auto& bone : ch->getBoneAABBs()) {
            const glm::vec3 low = bone.center - bone.halfExtents;
            const glm::vec3 high = bone.center + bone.halfExtents;
            r["bone_bounds"].push_back({
                {"name", bone.boneName},
                {"min", {low.x, low.y, low.z}},
                {"max", {high.x, high.y, high.z}},
            });
        }
    });

    reg.on("entity_health", [this](const APICommand& cmd, json& r) {
        if (!entityRegistry) { r = {{"error", "EntityRegistry not available"}}; return; }
        const std::string id = cmd.params.value("id", "");
        Scene::Entity* e = id.empty() ? nullptr : entityRegistry->getEntity(id);
        if (!e) { r = {{"error", "unknown entity"}, {"id", id}}; return; }
        auto* hc = e->getHealthComponent();
        if (!hc) { r = {{"id", id}, {"has_health", false}}; return; }
        r = {{"id", id}, {"has_health", true},
             {"health", hc->getHealth()}, {"max_health", hc->getMaxHealth()},
             {"alive", hc->isAlive()}};
    });

    // POST /api/rpg/dialogue_state — what the player sees in the dialogue box: state,
    // speaker, node id, full text, and the VISIBLE choices (after conditions) with their
    // indices. A harness choosing options by blind index picked the wrong branch the moment
    // a gate changed (Ravenmere run 12: "tracks" instead of "relic") — G-47.
    // POST /api/rpg/start_dialogue {npc} - run the shell's NPC interact for a NAMED npc
    // regardless of distance (the harness could not stand in front of one and press Interact,
    // so the dialogue screen went unmeasured - G-182). `npc` is the entity id ("npc_Wynn") or
    // the bare name. Reply: whether the interact ran + the dialogue state after it.
    reg.on("start_dialogue", [this](const APICommand& cmd, json& r) {
        if (!interactionManager || !entityRegistry) { r = {{"error", "interaction manager / registry not available"}}; return; }
        std::string id = cmd.params.value("npc", std::string());
        Scene::Entity* e = entityRegistry->getEntity(id);
        if (!e) e = entityRegistry->getEntity("npc_" + id);
        auto* npc = dynamic_cast<Scene::NPCEntity*>(e);
        if (!npc) { r = {{"error", "no NPC '" + id + "'"}}; return; }
        const bool ran = interactionManager->interactWith(npc);
        r = {{"success", ran}, {"npc", npc->getName()},
             {"dialogue_active", dialogueSystem ? dialogueSystem->isActive() : false}};
    });
    // KES-F15: exact selected interactable shared by the visible prompt and
    // tryInteract(). Optional action=cycle|cycle_previous|lock|clear exercises
    // the same explicit controls available to a player via Tab/Shift+Tab and
    // Backspace; it never executes the interaction itself.
    reg.on("interaction_target", [this](const APICommand& cmd, json& r) {
        if (!interactionManager) {
            r = {{"error", "interaction manager not available"}};
            return;
        }
        const std::string action = cmd.params.value("action", std::string());
        bool changed = false;
        if (action == "cycle") changed = interactionManager->cycleTarget(1);
        else if (action == "cycle_previous") changed = interactionManager->cycleTarget(-1);
        else if (action == "lock") changed = interactionManager->lockSelectedTarget();
        else if (action == "clear") {
            interactionManager->clearTargetLock();
            changed = true;
        } else if (!action.empty()) {
            r = {{"error", "action must be cycle|cycle_previous|lock|clear"}};
            return;
        }
        const glm::vec3 position = interactionManager->getActivePromptWorldPos();
        r = {{"success", true},
             {"changed", changed},
             {"selected", !interactionManager->getSelectedTargetId().empty()},
             {"type", interactionManager->getSelectedTargetType()},
             {"id", interactionManager->getSelectedTargetId()},
             {"point_id", interactionManager->getSelectedTargetPointId()},
             {"name", interactionManager->getSelectedTargetName()},
             {"prompt", interactionManager->getActivePromptText()},
             {"score", interactionManager->getSelectedTargetScore()},
             {"locked", interactionManager->isTargetLocked()},
             {"position", {position.x, position.y, position.z}}};
    });
    // game.json "fixtures": the same actions as the editor's /api/rpg/fixtures[/use|/set_enabled].
    for (const char* act : {"fixtures", "fixtures/use", "fixtures/set_enabled"}) {
        const std::string action = act;
        reg.on(action, [this, action](const APICommand& cmd, json& r) {
            if (!worldFixtures) { r = {{"error", "fixtures not available"}}; return; }
            r = worldFixtures->api(action, cmd.params);
        });
    }
    // game.json "ambient_emitters": the same actions as the editor's /api/rpg/ambient_emitters[/set_active|/reset].
    for (const char* act : {"ambient_emitters", "ambient_emitters/set_active", "ambient_emitters/reset"}) {
        const std::string action = act;
        reg.on(action, [this, action](const APICommand& cmd, json& r) {
            AmbientEmitters* em = ambientEmittersProvider ? ambientEmittersProvider() : nullptr;
            if (!em) { r = {{"error", "ambient emitters not available"}}; return; }
            r = em->api(action, cmd.params);
        });
    }
    // game.json "ambient_vfx": the same actions as the editor's /api/rpg/ambient_vfx[/set_active|/reset].
    for (const char* act : {"ambient_vfx", "ambient_vfx/set_active", "ambient_vfx/reset"}) {
        const std::string action = act;
        reg.on(action, [this, action](const APICommand& cmd, json& r) {
            AmbientVfx* av = ambientVfxProvider ? ambientVfxProvider() : nullptr;
            if (!av) { r = {{"error", "ambient vfx not available"}}; return; }
            r = av->api(action, cmd.params);
        });
    }
    reg.on("loot_containers", [this](const APICommand&, json& r) {
        if (!lootContainers) { r = {{"error", "loot containers not available"}}; return; }
        json containers = json::array();
        for (const auto& id : lootContainers->containerIds()) {
            const auto* state = lootContainers->get(id);
            if (!state) continue;
            containers.push_back({
                {"id", id}, {"object_id", state->objectId},
                {"name", state->definition.displayName},
                {"locked", state->locked}, {"open", state->open},
                {"empty", state->empty()}, {"opened_once", state->openedOnce},
                {"emptied_once", state->emptiedOnce},
                {"inventory", state->inventory.toJson()},
            });
        }
        r = {{"success", true}, {"active", lootContainers->activeContainerId()},
             {"containers", std::move(containers)}};
    });
    // Same actions as the editor's /api/rpg/loot_containers/{open,take_all,close} (harness parity).
    reg.on("loot_containers/open", [this](const APICommand& cmd, json& r) {
        if (!lootContainers || !inventory) { r = {{"error", "loot containers not available"}}; return; }
        const std::string id = cmd.params.value("id", std::string());
        const auto* st = lootContainers->get(id);
        if (!st) { r = {{"error", "no container '" + id + "'"}}; return; }
        const auto res = lootContainers->interactByObject(st->objectId, *inventory);
        const char* name = res == LootContainerInteractionResult::Opened ? "opened"
                         : res == LootContainerInteractionResult::Closed ? "closed"
                         : res == LootContainerInteractionResult::Locked ? "locked" : "missing";
        r = {{"success", res == LootContainerInteractionResult::Opened || res == LootContainerInteractionResult::Closed},
             {"result", name}, {"active", lootContainers->activeContainerId()}};
    });
    reg.on("loot_containers/take_all", [this](const APICommand& cmd, json& r) {
        if (!lootContainers || !inventory) { r = {{"error", "loot containers not available"}}; return; }
        const std::string id = cmd.params.value("id", std::string());
        const auto* st = lootContainers->get(id);
        if (!st) { r = {{"error", "no container '" + id + "'"}}; return; }
        if (st->locked) { r = {{"success", false}, {"error", "container '" + id + "' is locked"}}; return; }
        if (!st->open) { r = {{"success", false}, {"error", "container '" + id + "' is not open (open it first)"}}; return; }
        const int moved = lootContainers->transferAllToPlayer(id, *inventory);
        const bool empty = lootContainers->get(id)->empty();
        r = {{"success", empty || moved > 0}, {"moved", moved}, {"empty", empty}};
        if (!empty) r["error"] = "the player's inventory is full";
    });
    reg.on("loot_containers/close", [this](const APICommand&, json& r) {
        if (!lootContainers) { r = {{"error", "loot containers not available"}}; return; }
        lootContainers->closeActive();
        r = {{"success", true}};
    });
    reg.on("save_profile", [this](const APICommand&, json& r) {
        if (!saveProfileProvider) { r = {{"error", "profile save not available"}}; return; }
        saveProfileProvider();
        r = {{"success", true}};
    });
    CommandRegistry::Handler dialogueState = [this](const APICommand&, json& r) {
        if (!dialogueSystem) { r = {{"error", "DialogueSystem not available"}}; return; }
        const auto st = dialogueSystem->getState();
        const char* stName = "inactive";
        switch (st) {
            case UI::DialogueState::Typing:               stName = "typing"; break;
            case UI::DialogueState::WaitingForInput:      stName = "waiting_for_input"; break;
            case UI::DialogueState::ChoiceSelection:      stName = "choice_selection"; break;
            case UI::DialogueState::AITextInput:          stName = "ai_text_input"; break;
            case UI::DialogueState::AIWaitingForResponse: stName = "ai_waiting"; break;
            default: break;
        }
        json choices = json::array();
        int idx = 0;
        for (const auto& c : dialogueSystem->getAvailableChoices())
            choices.push_back({{"index", idx++}, {"text", c.text}, {"target", c.targetNodeId},
                               {"skill_check", c.skillCheckJson.is_object()}});
        r = {{"active", dialogueSystem->isActive()}, {"state", stName},
             {"speaker", dialogueSystem->getCurrentSpeaker()}, {"node", dialogueSystem->getCurrentNodeId()},
             {"text", dialogueSystem->getCurrentText()}, {"choices", choices}};
    };
    // EngineAPIServer's public GET /api/dialogue/state route uses the legacy
    // editor command name.  Keep the shorter name too for direct registry users.
    reg.on("dialogue_state", dialogueState);
    reg.on("get_dialogue_state", dialogueState);
    reg.on("advance_dialogue", [this](const APICommand&, json& r) {
        if (!dialogueSystem || !dialogueSystem->isActive()) {
            r = {{"error", "No active conversation"}};
            return;
        }
        dialogueSystem->advanceDialogue();
        r = {{"success", true}};
    });
    reg.on("select_dialogue_choice", [this](const APICommand& cmd, json& r) {
        if (!dialogueSystem || dialogueSystem->getState() != UI::DialogueState::ChoiceSelection) {
            r = {{"error", "Not in choice selection state"}};
            return;
        }
        const int index = cmd.params.value("index", -1);
        if (index < 0 || index >= static_cast<int>(dialogueSystem->getAvailableChoices().size())) {
            r = {{"error", "Invalid choice index"}};
            return;
        }
        dialogueSystem->selectChoice(index);
        r = {{"success", true}};
    });
    reg.on("end_dialogue", [this](const APICommand&, json& r) {
        if (!dialogueSystem || !dialogueSystem->isActive()) {
            r = {{"error", "No active conversation"}};
            return;
        }
        dialogueSystem->endConversation();
        r = {{"success", true}};
    });

    // EngineAPIServer exposes this route for every host.  Standalones must
    // register it explicitly so test cleanup follows the game's real shutdown
    // path instead of forcing process termination after a successful probe.
    reg.on("engine_shutdown", [this](const APICommand&, json& r) {
        auto* window = runtime ? runtime->getWindowManager() : nullptr;
        if (!window || !window->getHandle()) {
            r = {{"success", false}, {"error", "WindowManager not available"}};
            return;
        }
        glfwSetWindowShouldClose(window->getHandle(), GLFW_TRUE);
        r = {{"success", true}, {"message", "Shutdown requested"}};
    });

    // The load-time self-check (WorldHealth, WalkabilityGateAndPlaytestLoop layer B):
    // reachable anchors from the spawn + terrain under the spawn, as of the last scene ready.
    // POST /api/rpg/ui_lint - every child a visible HUD panel would cut off and every
    // pair of visible panels that overlap ({defects:[...], count}). The playtest
    // harness asserts count == 0 on each screen it visits.
    // POST /api/rpg/walk_to {x,y,z,standoff?} - click-to-move by API: the player walks
    // the NavGraph route to the point (what a mouse click on the ground does), so a
    // harness no longer steers with injected keys. Reply = whether a route exists.
    // POST /api/rpg/walk_status - {active, result, goal, walked, waypoints, next}.
    reg.on("walk_to", [this](const APICommand& cmd, json& r) {
        if (!clickToMove) { r = {{"error", "no click-to-move walker"}}; return; }
        const glm::vec3 goal(cmd.params.value("x", 0.0f), cmd.params.value("y", 0.0f),
                             cmd.params.value("z", 0.0f));
        const float standoff = cmd.params.value("standoff", 0.0f);
        const bool ok = clickToMove->requestWalkTo(goal, standoff);
        r = {{"success", ok}, {"result", ClickToMove::resultName(clickToMove->lastResult())},
             {"waypoints", clickToMove->waypoints().size()}};
    });
    // POST /api/rpg/pointer_click {x,y} - run the host's left-click handling at a pixel
    // (HUD widgets first, then NPC / ground click-to-move). The L4 for click-to-move.
    reg.on("pointer_click", [this](const APICommand& cmd, json& r) {
        if (!pointerClickProvider) { r = {{"error", "no pointer click provider"}}; return; }
        r = pointerClickProvider(cmd.params.value("x", 0.0f), cmd.params.value("y", 0.0f),
                                 cmd.params.value("button", std::string("left")));
        if (!r.contains("success")) r["success"] = true;
    });
    // POST /api/rpg/window_resize {w,h} - resize the game window (runs on the game loop).
    reg.on("window_resize", [this](const APICommand& cmd, json& r) {
        auto* wm = runtime ? runtime->getWindowManager() : nullptr;
        if (!wm || !wm->getHandle()) { r = {{"error", "no window"}}; return; }
        const int w = cmd.params.value("w", 1280), h = cmd.params.value("h", 720);
        glfwSetWindowSize(wm->getHandle(), w, h);
        r = {{"success", true}, {"w", w}, {"h", h}};
    });
    reg.on("walk_status", [this](const APICommand&, json& r) {
        if (!clickToMove) { r = {{"error", "no click-to-move walker"}}; return; }
        json wps = json::array();
        for (const auto& w : clickToMove->waypoints()) wps.push_back({{"x", w.x}, {"y", w.y}, {"z", w.z}});
        const auto& g = clickToMove->goal();
        r = {{"success", true}, {"active", clickToMove->active()},
             {"result", ClickToMove::resultName(clickToMove->lastResult())},
             {"goal", {{"x", g.x}, {"y", g.y}, {"z", g.z}}}, {"walked", clickToMove->walked()},
             {"waypoints", wps}, {"next", clickToMove->nextWaypoint()}};
    });
    reg.on("ui_lint", [this](const APICommand&, json& r) {
        if (!uiLintProvider) { r = {{"error", "no UI lint provider"}}; return; }
        json d = uiLintProvider();
        r = {{"success", true}, {"defects", d}, {"count", d.is_array() ? d.size() : 0}};
    });
    reg.on("camera_validation", [this](const APICommand&, json& r) {
        if (!cameraValidationProvider) {
            r = {{"error", "no cinematic camera validation provider"}};
            return;
        }
        r = cameraValidationProvider();
        if (r.is_null()) {
            r = {{"error", "no cinematic camera has been validated yet"}};
            return;
        }
        if (!r.contains("success")) r["success"] = true;
    });
    reg.on("world_health", [this](const APICommand&, json& r) {
        if (!worldHealthProvider) { r = {{"error", "no WorldHealth provider"}}; return; }
        json rep = worldHealthProvider();
        if (rep.is_null()) { r = {{"error", "no WorldHealth report yet (no world scene ready)"}}; return; }
        r = rep;
        r["success"] = true;
    });

    // POST /api/scene/transition {"scene_id"} and GET /api/scene/active -- docs/VoxelFoundationPlan.md D3-scenes: the
    // harness drives a multi-scene standalone's transitions (the editor host already had both).
    reg.on("transition_scene", [this](const APICommand& cmd, json& r) {
        auto* sm = runtime ? runtime->getSceneManager() : nullptr;
        if (!sm || !sm->hasManifest()) { r = {{"error", "No scene manifest loaded"}}; return; }
        const std::string id = cmd.params.value("scene_id", "");
        r = {{"scene_id", id}, {"success", sm->transitionTo(id)}};
    });
    reg.on("get_active_scene", [this](const APICommand&, json& r) {
        auto* sm = runtime ? runtime->getSceneManager() : nullptr;
        const auto* s = sm ? sm->getActiveScene() : nullptr;
        if (!s) { r = {{"error", "no active scene"}}; return; }
        r = {{"id", s->id}, {"name", s->name}, {"transitioning", sm->isTransitioning()}};
    });

    reg.on("voxfound_status", [this](const APICommand&, json& r) {   // D3-core
        if (!voxFoundStatusProvider) { r = {{"error", "no switched-world host"}}; return; }
        r = voxFoundStatusProvider();
        r["success"] = true;
    });

    reg.on("list_triggers", [this](const APICommand&, json& r) {
        if (!triggers) { r = {{"error", "TriggerSystem not available"}}; return; }
        r = {{"success", true}, {"triggers", triggers->listTriggers()}};
    });

    reg.on("fire_trigger", [this](const APICommand& cmd, json& r) {
        if (!triggers) { r = {{"error", "TriggerSystem not available"}}; return; }
        const std::string id = cmd.params.value("id", "");
        const std::string evt = cmd.params.value("event", "");
        if (!id.empty()) {
            json list = triggers->listTriggers();
            const json* found = nullptr;
            for (const auto& t : list)
                if (t.value("id", std::string()) == id) { found = &t; break; }
            if (!found) { r = {{"success", false}, {"error", "No trigger with id '" + id + "'"}}; return; }
            json executed = json::array(), failed = json::array(), scheduled = json::array();
            if (found->contains("then") && (*found)["then"].is_array())
                for (const auto& a : (*found)["then"]) {
                    if (a.is_object() && a.value("delay", 0.0) > 0.0) {   // not run yet: scheduled, not executed
                        triggers->executeHostAction(a, id);
                        scheduled.push_back({{"type", a.value("type", std::string("?"))}, {"delay", a.value("delay", 0.0)}});
                        continue;
                    }
                    const size_t before = triggers->actionFailureCount();
                    triggers->executeHostAction(a, id);
                    const auto f = triggers->actionFailuresSince(before);
                    if (f.empty()) executed.push_back(a.value("type", std::string("?")));
                    for (const auto& e : f) failed.push_back({{"type", e.value("type", "")}, {"error", e.value("error", "")}});
                }
            r = {{"success", failed.empty()}, {"id", id}, {"mode", "direct"}, {"executed", executed}, {"failed", failed},
                 {"scheduled", scheduled}};
            return;
        }
        if (!evt.empty()) {
            triggers->onEvent(evt, cmd.params.value("data", json::object()));
            r = {{"success", true}, {"event", evt}, {"mode", "event"}};
            return;
        }
        r = {{"success", false}, {"error", "Provide 'id' or 'event'"}};
    });

    // GET/POST /api/rpg/daynight and POST /api/rpg/daynight_set - the editor's /api/daynight
    // routes, mirrored so a harness can READ the clock on the shipped build (G-165). Without a
    // read there was no way to tell a running cycle from a stopped one except by staring at the
    // sky. Same field names as the editor route and the MCP tool.
    // POST /api/rpg/play_bounds - the horizontal extent characters are clamped to (G-169) and
    // where it came from: {source, bounds:{min:{x,z},max:{x,z}}|null, streaming}. The L4's
    // observable next to the player's own position.
    reg.on("play_bounds", [this](const APICommand&, json& r) {
        auto* cm = runtime ? runtime->getChunkManager() : nullptr;
        if (!cm) { r = {{"error", "no chunk manager"}}; return; }
        const auto pb = cm->effectivePlayBounds();
        r = {{"success", true}, {"source", cm->playBoundsSource()}, {"bounds", pb.toJson()},
             {"streaming", cm->isStreamingGenerationEnabled()}};
    });
    // POST /api/rpg/torches - who carries a lit torch and why (NpcTorchPolicy, Ravenmere T-73).
    // Per NPC: the authored and resolved policy, the shelter latch, the carried item, the item
    // actually DRAWN in the hand, its live world-space bounds, and the flame's point light
    // (id + position) - so a harness can check spatial presentation rather than trusting
    // "carrying": "torch". Also the light
    // budget: point lights that did not make the GPU cut this frame.
    // {"default": "night"|"dark"|"always"|"never"} first sets the game-wide default (the
    // same knob as game.json npcDefaults.torch) - an L4 control: the same pose and hour with
    // torches off and on. Unknown text is refused, nothing changes.
    reg.on("torches", [this](const APICommand& cmd, json& r) {
        if (!npcManager) { r = {{"error", "NPCManager not available"}}; return; }
        if (cmd.params.contains("default")) {
            TorchPolicy p = TorchPolicy::Default;
            const std::string t = cmd.params["default"].is_string() ? cmd.params["default"].get<std::string>() : std::string("?");
            if (!NpcTorchPolicy::parse(t, p)) { r = {{"error", "default must be night|dark|always|never|default"}}; return; }
            npcManager->setDefaultTorchPolicy(p);
        }
        Graphics::LightManager* lm = renderCoordinator ? &renderCoordinator->getLightManager() : nullptr;
        json arr = json::array();
        int carrying = 0, drawn = 0, lit = 0, npcs = 0;
        npcManager->forEachNPC([&](Scene::NPCEntity& npc) {
            ++npcs;
            const auto& ts = npc.torchState();
            const glm::vec3 p = npc.getPosition();
            json e = {{"name", npc.getName()},
                      {"position", {p.x, p.y, p.z}},
                      {"policy", NpcTorchPolicy::name(ts.policy)},
                      {"resolved", NpcTorchPolicy::name(npcManager->resolvedTorchPolicy(npc))},
                      {"hostile", npc.isHostile()},
                      {"indoors", ts.indoors},
                      {"carrying", npc.getCarriedItem()}};
            if (npc.getCarriedItem() == NpcTorchPolicy::kTorchItemId) ++carrying;
            const std::string held = npcHeldItems ? npcHeldItems->heldItem(npc.getName()) : std::string();
            e["held"] = held;
            glm::vec3 heldMin(0.0f), heldMax(0.0f);
            if (npcHeldItems && npcHeldItems->heldWorldAabb(
                    npc.getName(), heldMin, heldMax)) {
                e["held_bounds"] = {
                    {"min", {heldMin.x, heldMin.y, heldMin.z}},
                    {"max", {heldMax.x, heldMax.y, heldMax.z}},
                };
            }
            if (held == NpcTorchPolicy::kTorchItemId) ++drawn;
            json lights = json::array();
            if (itemEffects)
                for (int id : itemEffects->activeLightIds(NpcHeldItems::effectInstanceId(npc.getName()))) {
                    json l = {{"id", id}};
                    if (lm)
                        if (const auto* pl = lm->getPointLight(id))
                            l["position"] = {pl->position.x, pl->position.y, pl->position.z};
                    lights.push_back(l);
                }
            if (!lights.empty()) ++lit;
            e["lights"] = lights;
            arr.push_back(e);
        });
        r = {{"night", npcManager->isTorchNight()},
             {"default", NpcTorchPolicy::name(npcManager->getDefaultTorchPolicy())},
             {"npcs", npcs}, {"carrying", carrying}, {"drawn", drawn}, {"lit", lit},
             {"dropped_point_lights", lm ? (int)lm->droppedPointLights() : -1},
             {"list", arr}};
        if (playerHeldItem) {
            json player = {{"held", playerHeldItem->heldItem()},
                           {"mesh_id", playerHeldItem->meshId()}};
            const auto& pose = playerHeldItem->poseTelemetry();
            player["pose"] = {
                {"valid", pose.valid},
                {"samples", pose.samples},
                {"grip_error", pose.gripError},
                {"axis_delta_degrees", pose.axisDeltaDegrees},
                {"bone_grip", {pose.boneGripWorld.x, pose.boneGripWorld.y, pose.boneGripWorld.z}},
                {"item_grip", {pose.itemGripWorld.x, pose.itemGripWorld.y, pose.itemGripWorld.z}},
                {"long_axis", {pose.longAxisWorld.x, pose.longAxisWorld.y, pose.longAxisWorld.z}},
            };
            glm::vec3 minimum(0.0f), maximum(0.0f);
            if (playerHeldItem->worldAabb(minimum, maximum))
                player["held_bounds"] = {
                    {"min", {minimum.x, minimum.y, minimum.z}},
                    {"max", {maximum.x, maximum.y, maximum.z}},
                };
            json lights = json::array();
            if (itemEffects)
                for (int id : itemEffects->activeLightIds(playerHeldItem->effectInstanceId()))
                    lights.push_back({{"id", id}});
            player["lights"] = std::move(lights);
            r["player"] = std::move(player);
        }
    });

    // POST /api/rpg/ranged_weapons {since?, limit?} - non-destructive,
    // automation-only evidence for authoritative travelling shots. This does
    // not create or alter combat; it lets a packaged-game probe distinguish a
    // visibly held prop from a weapon that actually launched and dealt damage.
    reg.on("ranged_weapons", [this](const APICommand& cmd, json& r) {
        if (!rangedWeapons) {
            r = {{"error", "RangedWeaponSystem not available"}};
            return;
        }
        const uint64_t since = cmd.params.value("since", uint64_t{0});
        const size_t limit = cmd.params.value("limit", size_t{64});
        r = rangedWeapons->telemetry(since, limit);
        auto* vfx = renderCoordinator ? renderCoordinator->getVfxSystem() : nullptr;
        r["visual_active_projectiles"] = vfx ? vfx->getActiveProjectileCount() : 0;
        r["success"] = true;
    });

    reg.on("daynight", [this](const APICommand&, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        // G-164: where every sky body IS this frame (toward-body unit vectors), so a harness can
        // aim at the sun or the moon instead of guessing from the day/night cycle.
        json bodies = json::array();
        const auto& sb = renderCoordinator->getSkyBodies();
        for (size_t i = 0; i < sb.bodies.size() && i < sb.directions.size(); ++i) {
            const glm::vec3 d = sb.directions[i];
            bodies.push_back({{"name", sb.bodies[i].name},
                              {"toward", {{"x", d.x}, {"y", d.y}, {"z", d.z}}},
                              {"elevationDeg", glm::degrees(std::asin(glm::clamp(d.y, -1.0f, 1.0f)))},
                              {"litFraction", i < sb.litFractions.size() ? sb.litFractions[i] : 1.0f},
                              {"angularDiameterDeg", glm::degrees(sb.bodies[i].angularRadius) * 2.0f}});
        }
        r = {{"success", true}, {"daynight", renderCoordinator->getDayNightCycle().toJson()}, {"skyBodies", bodies}};
    });
    // Weather (docs/Weather.md): world state, the same block a game.json "weather" carries.
    reg.on("weather_get", [this](const APICommand&, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        r = {{"success", true}, {"weather", renderCoordinator->getWeather().toJson()}};
    });
    reg.on("weather_set", [this](const APICommand& cmd, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        auto& wx = renderCoordinator->getWeather();
        if (cmd.params.value("reset", false)) { wx.reset(); r = {{"success", true}, {"weather", wx.toJson()}}; return; }
        auto [ok, err] = WeatherSettings::validate(cmd.params);
        if (!ok) { r = {{"success", false}, {"error", err}}; return; }
        wx.apply(WeatherSettings::fromJson(cmd.params));
        r = {{"success", true}, {"weather", wx.toJson()}};
    });

    reg.on("daynight_set", [this](const APICommand& cmd, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        auto [ok, err] = DayNightSettings::validate(cmd.params);
        if (!ok) { r = {{"success", false}, {"error", err}}; return; }
        auto& cycle = renderCoordinator->getDayNightCycle();
        cycle.applySettings(DayNightSettings::fromJson(cmd.params));
        r = {{"success", true}, {"daynight", cycle.toJson()}};
    });

    // POST /api/rpg/host_action {"action": {...}} — run ONE host action exactly as a trigger
    // or a dialogue node would. `executeHostAction` is the SAME dispatcher both use, so this
    // drives a real consequence (join_party, give_item, complete_objective) without scripting a
    // whole conversation to reach it. Added for the G-161 party L4: recruiting a companion is a
    // dialogue-node action, and a harness had no way to reach one.
    reg.on("host_action", [this](const APICommand& cmd, json& r) {
        if (!triggers) { r = {{"error", "TriggerSystem not available"}}; return; }
        const json a = cmd.params.value("action", json::object());
        if (!a.is_object() || !a.contains("type")) {
            r = {{"success", false}, {"error", "Provide an 'action' object with a 'type'"}};
            return;
        }
        triggers->executeHostAction(a, "test_api");
        r = {{"success", true}, {"type", a.value("type", std::string())}};
    });

    // --- Turn-based combat (POST /api/rpg/combat/<action>) -------------------
    // Runs on the game-loop thread (pump()), so player intents apply directly —
    // no pending-intent mutex (contrast: editor Application.cpp rpg handler).
    reg.on("combat/state", [this](const APICommand&, json& r) {
        if (!combatDirector) { r = {{"error", "combat not available"}}; return; }
        r = {{"mode",           combatModeToString(combatDirector->mode())},
             {"in_combat",      combatDirector->inCombat()},
             {"active",         combatDirector->initiative().isCombatActive()},
             {"round",          combatDirector->currentRound()},
             {"current_entity", combatDirector->currentEntityId()},
             {"player_turn",    combatDirector->isPlayerTurn()},
             {"turn_order",     combatDirector->initiative().toJson()}};
        if (realTimePlayerCombat)
            r["real_time_player"] = realTimePlayerCombat->telemetry();
        if (partyCommands)
            r["party_commands"] = partyCommands->telemetry();
    });

    // KES-F01: packaged observability/control for the same party queues driven
    // by player input. The action vocabulary is intentionally typed so a
    // probe can distinguish basic attacks, abilities, and item uses.
    reg.on("combat/party_commands", [this](const APICommand& cmd, json& r) {
        if (!partyCommands) { r = {{"error", "party commands not available"}}; return; }
        const std::string action = cmd.params.value("action", "state");
        bool ok = true;
        if (action == "select") {
            ok = partyCommands->selectMember(cmd.params.value("actor_id", ""));
        } else if (action == "cycle") {
            ok = partyCommands->selectNext(cmd.params.value("direction", 1));
        } else if (action == "queue") {
            PartyCommandController::Command command;
            command.actorId = cmd.params.value("actor_id", partyCommands->selectedMember());
            command.type = PartyCommandController::actionTypeFromName(
                cmd.params.value("type", "attack"));
            command.actionId = cmd.params.value("action_id", "");
            command.targetId = cmd.params.value("target_id", "");
            command.quantity = cmd.params.value("quantity", 1);
            ok = partyCommands->queueAction(std::move(command));
        } else if (action == "cancel") {
            ok = partyCommands->cancelAction(cmd.params.value("sequence", uint64_t{0}));
        } else if (action == "clear_newest") {
            ok = partyCommands->cancelNewest(cmd.params.value("actor_id", partyCommands->selectedMember()));
        } else if (action == "select_target") {
            if (realTimePlayerCombat) realTimePlayerCombat->setSelectedTarget(cmd.params.value("target_id", ""));
            ok = realTimePlayerCombat != nullptr;
        } else if (action == "reorder") {
            ok = partyCommands->reorderAction(
                cmd.params.value("sequence", uint64_t{0}),
                cmd.params.value("index", size_t{0}));
        } else if (action == "policy") {
            const std::string actor = cmd.params.value("actor_id", "");
            partyCommands->setAiPolicy(actor,
                PartyCommandController::aiPolicyFromName(cmd.params.value("policy", "manual")));
            ok = !actor.empty();
        } else if (action != "state") {
            r = {{"error", "action must be state|select|cycle|queue|cancel|clear_newest|reorder|policy|select_target"}};
            return;
        }
        r = {{"ok", ok}, {"state", partyCommands->telemetry()}};
    });

    reg.on("cinematics", [this](const APICommand& cmd, json& r) {
        if (!cinematicTimeline) { r = {{"error", "cinematic timeline not available"}}; return; }
        const std::string action = cmd.params.value("action", "state");
        bool ok = true;
        std::string error;
        if (action == "start") {
            ok = cinematicTimeline->start(cmd.params.value("timeline", json::object()), &error);
        } else if (action == "cancel") {
            ok = cinematicTimeline->cancel(cmd.params.value("id", ""),
                                            cmd.params.value("reason", "api_cancel"));
        } else if (action == "event") {
            cinematicTimeline->onEvent(cmd.params.value("event", ""),
                                       cmd.params.value("data", json::object()));
        } else if (action != "state") {
            r = {{"error", "action must be state|start|cancel|event"}};
            return;
        }
        r = {{"ok", ok}, {"state", cinematicTimeline->telemetry()}};
        if (!error.empty()) r["error"] = error;
    });

    reg.on("combat/start", [this](const APICommand& cmd, json& r) {
        if (!combatDirector) { r = {{"error", "combat not available"}}; return; }
        std::vector<CombatDirector::Combatant> combatants;
        if (cmd.params.contains("participants") && cmd.params["participants"].is_array())
            for (const auto& p : cmd.params["participants"]) {
                std::string eid = p.value("entity_id", "");
                if (eid.empty()) continue;
                CombatDirector::Combatant c;
                c.entityId        = eid;
                c.isPlayerSide    = p.value("player_side", false);
                c.initiativeBonus = p.value("initiative_bonus", 0);
                c.speed           = p.value("speed", 30);
                combatants.push_back(c);
            }
        if (combatDirector->inCombat()) combatDirector->endEncounter();
        DiceSystem dice;
        combatDirector->beginEncounter(combatants, dice);
        HostActions::assignCombatSides(combatants, entityRegistry);
        r = {{"ok", true}, {"state", combatDirector->toJson()}};
    });

    reg.on("combat/player_move", [this](const APICommand& cmd, json& r) {
        if (!playerTurn) { r = {{"error", "combat not available"}}; return; }
        glm::vec3 pt(cmd.params.value("x", 0.0f), cmd.params.value("y", 0.0f),
                     cmd.params.value("z", 0.0f));
        r = {{"ok", playerTurn->requestMove(pt)}};
    });

    reg.on("combat/player_attack", [this](const APICommand& cmd, json& r) {
        const std::string tid = cmd.params.value("target_id", "");
        if (combatDirector && combatDirector->mode() == CombatMode::RealTime && partyCommands &&
            partyCommands->roundsEnabled()) {
            // Round-based real time: the attack joins the selected member's queue and starts on a round boundary.
            std::string target = tid;
            if (target.empty() && realTimePlayerCombat) target = realTimePlayerCombat->selectedTarget();
            if (target.empty() && realTimePlayerCombat) target = realTimePlayerCombat->nearestEnemy();
            if (!target.empty() && realTimePlayerCombat) realTimePlayerCombat->setSelectedTarget(target);
            r = {{"ok", !target.empty() && partyCommands->queueSelected(
                        PartyCommandController::ActionType::Attack, "", target)},
                 {"target_id", target}, {"state", partyCommands->telemetry()}};
            return;
        }
        if (combatDirector && combatDirector->mode() == CombatMode::RealTime) {
            if (!realTimePlayerCombat) { r = {{"error", "real-time player combat not available"}}; return; }
            if (!tid.empty()) realTimePlayerCombat->setSelectedTarget(tid);
            r = {{"ok", tid.empty() ? realTimePlayerCombat->queueSelectedAttack()
                                     : realTimePlayerCombat->queueAttack(tid)},
                 {"state", realTimePlayerCombat->telemetry()}};
            return;
        }
        if (!playerTurn) { r = {{"error", "combat not available"}}; return; }
        playerTurn->setSelectedTarget(tid);
        r = {{"ok", playerTurn->requestAttack(tid)}};
    });

    reg.on("combat/pause", [this](const APICommand& cmd, json& r) {
        if (!realTimePlayerCombat) { r = {{"error", "real-time player combat not available"}}; return; }
        const bool paused = cmd.params.contains("paused")
            ? cmd.params.value("paused", false)
            : !realTimePlayerCombat->paused();
        r = {{"ok", realTimePlayerCombat->setPaused(paused)},
             {"state", realTimePlayerCombat->telemetry()}};
    });

    reg.on("combat/end_turn", [this](const APICommand&, json& r) {
        if (!playerTurn) { r = {{"error", "combat not available"}}; return; }
        playerTurn->endTurn();
        r = {{"ok", true}};
    });

    reg.on("combat/next_turn", [this](const APICommand&, json& r) {
        if (!combatDirector) { r = {{"error", "combat not available"}}; return; }
        if (!combatDirector->inCombat()) { r = {{"error", "no active combat"}}; return; }
        std::string next = combatDirector->advanceTurn();
        r = {{"ok", true}, {"next_entity", next}, {"round", combatDirector->currentRound()}};
    });

    reg.on("combat/end", [this](const APICommand&, json& r) {
        if (!combatDirector) { r = {{"error", "combat not available"}}; return; }
        combatDirector->endEncounter();
        r = {{"ok", true}};
    });

    reg.on("combat/set_mode", [this](const APICommand& cmd, json& r) {
        if (!combatDirector) { r = {{"error", "combat not available"}}; return; }
        combatDirector->setMode(combatModeFromString(cmd.params.value("mode", "real_time")));
        r = {{"ok", true}, {"mode", combatModeToString(combatDirector->mode())}};
    });

    // GET/POST /api/rpg/sheet — the player's character sheet (progression:
    // XP, level, classes, HP). Null until the host wires a sheet.
    reg.on("sheet", [this](const APICommand&, json& r) {
        if (!playerSheet) { r = {{"error", "character sheet not available"}}; return; }
        r = {{"success", true}, {"sheet", playerSheet->toJson()}};
    });

    // POST /api/inventory/use {item?} - use an item as the UseItem key does (core/ItemUse.h; as the editor).
    reg.on("inventory_use", [this](const APICommand& cmd, json& r) {
        if (!useItemProvider) { r = {{"error", "item use not available"}}; return; }
        r = useItemProvider(cmd.params.value("item", std::string()));
    });

    // POST /api/inventory/socket {slot, socket, upgrade} — weapon upgrade sockets (as the editor; W5).
    reg.on("inventory_socket", [this](const APICommand& cmd, json& r) {
        if (!inventory) { r = {{"error", "inventory not available"}}; return; }
        r = WeaponProfile::socketReply(*inventory, cmd.params);
    });

    // GET/POST /api/rpg/inventory — the player's inventory (loot/persistence).
    reg.on("inventory", [this](const APICommand&, json& r) {
        if (!inventory) { r = {{"error", "inventory not available"}}; return; }
        r = {{"success", true}, {"inventory", inventory->toJson()}};
    });

    // POST /api/rpg/ui_scroll {x, y, delta} — wheel input at a screen point
    // (delta > 0 = wheel up). Drives the same UISystem::handleScroll the
    // shipped game's real wheel uses.
    reg.on("ui_scroll", [this](const APICommand& cmd, json& r) {
        auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr;
        if (!ui) { r = {{"error", "UISystem not available"}}; return; }
        const bool consumed = ui->handleScroll(
            {cmd.params.value("x", 0.0f), cmd.params.value("y", 0.0f)},
            cmd.params.value("delta", 0.0f));
        r = {{"ok", true}, {"consumed", consumed}};
    });

    // GET /api/screenshot — capture the current frame to screenshots/<ts>.png.
    // The pixel-verification unlock for shipped games: probes can now PROVE
    // rendering claims (HUD panels, text centering/clipping, menu animation =
    // two captures that differ) instead of stopping at "providers are live".
    reg.on("capture_screenshot", [this](const APICommand&, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        auto pixels = renderCoordinator->captureScreenshot();
        if (pixels.empty()) { r = {{"error", "Screenshot capture failed"}}; return; }
        const glm::uvec2 wh = renderCoordinator->getSwapChainSize();
        std::error_code ec;
        std::filesystem::create_directories("screenshots", ec);
        const auto now = std::chrono::system_clock::now();
        const auto ms  = std::chrono::duration_cast<std::chrono::milliseconds>(
                             now.time_since_epoch()).count();
        const std::string path = "screenshots/shot_" + std::to_string(ms) + ".png";
        if (!stbi_write_png(path.c_str(), static_cast<int>(wh.x), static_cast<int>(wh.y),
                            4, pixels.data(), static_cast<int>(wh.x) * 4)) {
            r = {{"error", "Failed to write PNG"}};
            return;
        }
        r = {{"success", true}, {"path", std::filesystem::absolute(path).generic_string()}, {"width", wh.x}, {"height", wh.y}};
    });

    // POST /api/rpg/combat/player_cast {spell_id, target_id} — cast on the
    // player's turn through PlayerTurnController::castSpell (budget spend,
    // cantrip scaling, save/attack-roll resolution, AoE, release-frame damage
    // via the host's cast executor). Same funnel a spell hotbar will use.
    reg.on("combat/player_cast", [this](const APICommand& cmd, json& r) {
        if (!playerTurn) { r = {{"error", "combat not available"}}; return; }
        const std::string spellId  = cmd.params.value("spell_id", "");
        const std::string targetId = cmd.params.value("target_id", "");
        if (spellId.empty()) { r = {{"error", "spell_id required"}}; return; }
        // Report WHY a refused cast was refused (no slots / not prepared /
        // action spent) — a bare false made "out of slots" look like a bug.
        const std::string blocked = playerTurn->castBlockedReason(spellId);
        const bool cast = playerTurn->castSpell(spellId, targetId);
        r = {{"ok", true}, {"cast", cast}};
        if (!cast && !blocked.empty()) r["blocked"] = blocked;
    });

    // POST /api/rpg/spellbook — the caster's live spell state: derived DC /
    // attack bonus, per-level slots, cantrips + prepared spells with the
    // castable reason for each. The observable behind slot enforcement.
    reg.on("spellbook", [this](const APICommand&, json& r) {
        if (!playerTurn) { r = {{"error", "combat not available"}}; return; }
        r = {{"save_dc", playerTurn->effectiveSaveDC()},
             {"spell_attack_bonus", playerTurn->effectiveSpellAttackBonus()}};
        auto* sc = playerTurn->spellcaster();
        if (!sc) { r["bound"] = false; return; }
        r["bound"] = true;
        r["casting_class"] = sc->castingClassId();
        json slots = json::array();
        for (int lvl = 1; lvl <= SpellSlots::MAX_SPELL_LEVEL; ++lvl) {
            const int mx = sc->slots().maximum[lvl - 1];
            if (mx > 0) slots.push_back({{"level", lvl},
                                         {"remaining", sc->slots().remaining[lvl - 1]},
                                         {"maximum", mx}});
        }
        r["slots"] = slots;
        json known = json::array();
        for (const auto& id : sc->cantrips())
            known.push_back({{"id", id}, {"cantrip", true},
                             {"blocked", playerTurn->castBlockedReason(id)}});
        for (const auto& ks : sc->knownSpells())
            known.push_back({{"id", ks.spellId}, {"cantrip", false},
                             {"prepared", ks.prepared},
                             {"blocked", playerTurn->castBlockedReason(ks.spellId)}});
        r["spells"] = known;
    });

    // POST /api/rpg/entity_damage {id, amount} — apply damage directly.
    // Test-harness affordance: AI reactions that only trigger in a narrow HP
    // window (a healer's threshold, a morale break) cannot be tested by hoping
    // the dice land there. This sets up the CONDITION deterministically; what
    // is under test is the AI's RESPONSE to it.
    reg.on("entity_damage", [this](const APICommand& cmd, json& r) {
        if (!entityRegistry) { r = {{"error", "EntityRegistry not available"}}; return; }
        const std::string id = cmd.params.value("id", "");
        Scene::Entity* e = id.empty() ? nullptr : entityRegistry->getEntity(id);
        if (!e) { r = {{"error", "unknown entity"}, {"id", id}}; return; }
        auto* hc = e->getHealthComponent();
        if (!hc) { r = {{"error", "entity has no health"}, {"id", id}}; return; }
        const float amount = cmd.params.value("amount", 0.0f);
        if (amount > 0.0f) {
            // Route through the FUNNEL, not hc->takeDamage: the funnel is what
            // raises death events, removes the combatant, and resolves the
            // encounter. Damaging the component directly left enemies at 0 HP
            // but "alive" to the CombatDirector, so the fight never ended
            // (measured — it wedged a whole probe run).
            if (combatSystem)
                combatSystem->applyDamage(e, id, amount, "test_api", DamageType::Physical);
            else
                hc->takeDamage(amount);
        }
        r = {{"id", id}, {"applied", amount},
             {"health", hc->getHealth()}, {"max_health", hc->getMaxHealth()},
             {"alive", hc->isAlive()}, {"via_funnel", combatSystem != nullptr}};
    });

    // POST /api/rpg/set_camera {x,y,z,yaw,pitch,detach} — park the camera at a
    // Optional projection/fov/ortho_scale fields make detached framing
    // independent of whichever gameplay rig was active when it detached.
    // Fixed pose (detach=true) or hand it back to the gameplay rig
    // (detach=false). The standalone had NO camera control at all, so a
    // harness could only photograph whatever was over the player's shoulder —
    // and an empty frame looked identical to a scene that failed to render.
    reg.on("set_camera", [this](const APICommand& cmd, json& r) {
        if (!cameraControl) { r = {{"error", "camera control not available"}}; return; }
        // "mode" (the editor's vocabulary, sent by orbit_screenshots): "free" parks the camera, any game mode
        // hands it back to the player. Without it, "detach" (default true) decides.
        bool detach = cmd.params.value("detach", true);
        if (cmd.params.contains("mode") && cmd.params["mode"].is_string())
            detach = cmd.params["mode"].get<std::string>() == "free";
        // {x,y,z} flat, or "position" as {x,y,z} / [x,y,z] like the editor (orbit_screenshots sends an object;
        // flat-only parsing put every orbit view at the origin).
        glm::vec3 pos(cmd.params.value("x", 0.0f), cmd.params.value("y", 0.0f), cmd.params.value("z", 0.0f));
        if (cmd.params.contains("position")) {
            const auto& p = cmd.params["position"];
            if (p.is_array() && p.size() == 3 && p[0].is_number() && p[1].is_number() && p[2].is_number())
                pos = {p[0].get<float>(), p[1].get<float>(), p[2].get<float>()};
            else if (p.is_object() && p.value("x", json()).is_number() && p.value("y", json()).is_number() &&
                     p.value("z", json()).is_number())
                pos = {p["x"].get<float>(), p["y"].get<float>(), p["z"].get<float>()};
            else { r = {{"error", "position must be {x, y, z} or [x, y, z] in metres"}}; return; }
        }
        std::string projection = cmd.params.value("projection", std::string("perspective"));
        std::transform(projection.begin(), projection.end(), projection.begin(), ::tolower);
        const bool perspective = projection != "orthographic";
        const float fov = cmd.params.value("fov", -1.0f);
        const float orthoScale = cmd.params.value("ortho_scale", -1.0f);
        cameraControl(detach, pos,
                      cmd.params.value("yaw", 0.0f),
                      cmd.params.value("pitch", 0.0f),
                      perspective, fov, orthoScale);
        r = {{"ok", true}, {"detached", detach},
             {"projection", perspective ? "perspective" : "orthographic"}};
        if (fov > 0.0f) r["fov"] = fov;
        if (orthoScale > 0.0f) r["ortho_scale"] = orthoScale;
    });

    // POST /api/rpg/battle_stats — live roll-up of a REAL-TIME battle: who is
    // alive per faction, total/remaining HP, and the frame cost. The observable
    // for large-scale sims, where reading 40 individual entities per poll is
    // both slow and unreadable.
    reg.on("battle_stats", [this](const APICommand&, json& r) {
        if (!entityRegistry) { r = {{"error", "EntityRegistry not available"}}; return; }
        // faction -> {alive, dead, hp, max_hp}
        std::map<std::string, std::array<double, 4>> byFaction;
        int totalAlive = 0, totalDead = 0;
        for (const char* type : {"animated", "npc"}) {
            for (const auto& [id, e] : entityRegistry->getEntitiesByType(type)) {
                if (!e) continue;
                auto* hc = e->getHealthComponent();
                const std::string f = e->faction().empty() ? "(unaligned)" : e->faction();
                auto& slot = byFaction[f];
                const bool alive = hc && hc->isAlive();
                if (alive) { slot[0] += 1; ++totalAlive; } else { slot[1] += 1; ++totalDead; }
                if (hc) { slot[2] += hc->getHealth(); slot[3] += hc->getMaxHealth(); }
            }
        }
        json factions = json::array();
        for (const auto& [name, s] : byFaction)
            factions.push_back({{"faction", name}, {"alive", (int)s[0]}, {"dead", (int)s[1]},
                                {"hp", s[2]}, {"max_hp", s[3]}});
        r = {{"factions", factions}, {"alive", totalAlive}, {"dead", totalDead},
             {"combatants", totalAlive + totalDead}};
        if (runtime) {
            const float dt = runtime->getLastDeltaTime();
            r["frame_ms"] = dt * 1000.0f;
            r["fps"]      = dt > 0.0f ? 1.0f / dt : 0.0f;
        }
    });

    // POST /api/rpg/combat/log {since, limit} — the AI DECISION log: why each
    // combatant did what it did (targets weighed, tactic that fired, what was
    // rejected and on what grounds, roll outcomes). Separate from the engine
    // log on purpose. Poll with the returned next_index.
    reg.on("combat/log", [](const APICommand& cmd, json& r) {
        r = CombatLog::instance().toJson(cmd.params.value("since", 0u),
                                         cmd.params.value("limit", 200u));
    });

    // POST /api/rpg/tactics — what the combatants are actually DOING, per
    // faction: the distribution of tactical intents (engage / cover / flank /
    // hold / fall_back) across every live melee fighter. Without this,
    // "they take cover now" is an unfalsifiable claim about an invisible
    // state — this is the measurement that can come back all-"engage" and
    // prove the tactical layer never fired.
    reg.on("tactics", [this](const APICommand&, json& r) {
        if (!npcManager) { r = {{"error", "NPCManager not available"}}; return; }
        // faction -> intent -> count
        std::map<std::string, std::map<std::string, int>> byFaction;
        // Cumulative decision tallies per faction: cover taken / denied, orders
        // obeyed / ignored. The instantaneous intent census undercounts cover
        // badly (it is a transit state), so these carry the real signal.
        std::map<std::string, std::array<int, 4>> tallies;
        int tactical = 0, total = 0;
        npcManager->forEachNPC([&](Scene::NPCEntity& npc) {
            auto* cb = dynamic_cast<Scene::CombatBehavior*>(npc.getBehavior());
            if (!cb) return;
            const std::string f = npc.faction().empty() ? "(unaligned)" : npc.faction();
            // Tally the DEAD too — a soldier who took cover and then fell still
            // took cover, and dropping them would bias the count toward whoever
            // is winning.
            auto& t = tallies[f];
            t[0] += cb->coverTaken();    t[1] += cb->coverDenied();
            t[2] += cb->ordersObeyed();  t[3] += cb->ordersIgnored();

            auto* hc = npc.getHealthComponent();
            if (!hc || !hc->isAlive()) return;
            const std::string intent = cb->intentName();
            ++byFaction[f][intent];
            ++total;
            if (intent != "engage") ++tactical;
        });
        json factions = json::array();
        int coverTotal = 0, orderTotal = 0;
        for (const auto& [name, t] : tallies) {
            json counts = json::object();
            auto it = byFaction.find(name);
            if (it != byFaction.end())
                for (const auto& [intent, n] : it->second) counts[intent] = n;
            coverTotal += t[0];
            orderTotal += t[2];
            factions.push_back({{"faction", name}, {"intents", counts},
                                {"cover_taken", t[0]}, {"cover_denied", t[1]},
                                {"orders_obeyed", t[2]}, {"orders_ignored", t[3]}});
        }
        r = {{"factions", factions}, {"melee_alive", total},
             {"tactical", tactical},
             {"cover_taken", coverTotal}, {"orders_obeyed", orderTotal},
             {"tactical_fraction", total > 0 ? (double)tactical / total : 0.0}};
    });

    // POST /api/rpg/combat/log_clear — reset the decision log.
    reg.on("combat/log_clear", [](const APICommand&, json& r) {
        CombatLog::instance().clear();
        r = {{"ok", true}};
    });

    // POST /api/rpg/combat/ai_plan {entity_id} — what this NPC's tactical
    // profile would choose right now vs what a plain nearest-foe AI would.
    // When the two differ, the profile is provably doing the choosing.
    reg.on("combat/ai_plan", [this](const APICommand& cmd, json& r) {
        if (!combatAI) { r = {{"error", "combat AI not available"}}; return; }
        const std::string id = cmd.params.value("entity_id", "");
        if (id.empty()) { r = {{"error", "entity_id required"}}; return; }
        const auto p = combatAI->planFor(id);
        r = {{"entity_id", id},
             {"target_by_priority", p.targetByPriority},
             {"nearest", p.nearest},
             {"priority", p.priority},
             {"preferred_range_feet", p.preferredRangeFeet},
             {"flee_below_hp", p.fleeBelowHpFrac},
             {"heal_ally_below", p.healAllyBelowFrac},
             {"wounded_ally", p.woundedAlly}};
    });

    // POST /api/rpg/long_rest — restore all spell slots (the authoring hook is
    // the long_rest trigger action; this is its test-API twin).
    reg.on("long_rest", [this](const APICommand&, json& r) {
        auto* sc = playerTurn ? playerTurn->spellcaster() : nullptr;
        if (!sc) { r = {{"error", "no spellcaster bound"}}; return; }
        sc->onLongRest();
        r = {{"ok", true}, {"slots_remaining", sc->slots().totalRemaining()}};
    });

    // Click-to-act: resolve a SCREEN click into attack/move — the same
    // PlayerTurnController::requestPickAt the shipped game's LMB uses, so a
    // probe clicking the rat exercises the player's real path.
    reg.on("combat/player_pick", [this](const APICommand& cmd, json& r) {
        if (!playerTurn || !runtime) { r = {{"error", "combat not available"}}; return; }
        auto* cam = runtime->getCamera();
        auto* rc  = renderCoordinator;
        if (!cam || !rc) { r = {{"error", "camera not available"}}; return; }
        const glm::uvec2 vp = rc->getSwapChainSize();
        float groundY = cmd.params.value("ground_y", -10000.0f);
        if (groundY <= -9999.0f) {
            if (auto* p = playerProvider ? playerProvider() : nullptr)
                groundY = p->getPosition().y;
            else groundY = 0.0f;
        }
        const glm::vec2 px{cmd.params.value("x", 0.0f), cmd.params.value("y", 0.0f)};
        const glm::vec2 vps{static_cast<float>(vp.x), static_cast<float>(vp.y)};
        const auto pick = playerTurn->resolvePick(*cam, px, vps, groundY);   // what the click sees
        const char* resolved = playerTurn->requestPickAt(*cam, px, vps, groundY);
        r = {{"ok", true}, {"resolved", resolved},
             {"point", {{"x", pick.point.x}, {"y", pick.point.y}, {"z", pick.point.z}}},
             {"target", pick.targetId}};
    });

    reg.on("combat/screen_of", [this](const APICommand& cmd, json& r) {
        if (!playerTurn || !runtime) { r = {{"error", "combat not available"}}; return; }
        auto* cam = runtime->getCamera();
        auto* rc  = renderCoordinator;
        if (!cam || !rc) { r = {{"error", "camera not available"}}; return; }
        const glm::uvec2 vp = rc->getSwapChainSize();
        glm::vec2 px;
        // y_offset (m above the feet) picks the point: 0 = feet, 0.9 = chest (default), 1.8 = head.
        if (!playerTurn->screenOf(*cam, cmd.params.value("entity_id", ""),
                                  {static_cast<float>(vp.x), static_cast<float>(vp.y)}, px,
                                  cmd.params.value("y_offset", 0.9f))) {
            r = {{"ok", false}, {"error", "entity unknown or off-screen"}};
            return;
        }
        r = {{"ok", true}, {"x", px.x}, {"y", px.y}};
    });

    reg.on("combat/targeting_info", [this](const APICommand& cmd, json& r) {
        if (!playerTurn) { r = {{"error", "combat not available"}}; return; }
        const std::string tid = cmd.params.value("target_id", "");
        r = {{"target_id",    tid},
             {"attack_bonus", playerTurn->attackBonus()},
             {"target_ac",    playerTurn->targetAC(tid)},
             {"hit_chance",   playerTurn->hitChanceVs(tid)},
             {"distance",     playerTurn->distanceTo(tid)},
             {"in_reach",     playerTurn->inReachOf(tid)}};
    });

    reg.on("inject_input", [this](const APICommand& cmd, json& r) {
        auto* im = runtime ? runtime->getInputManager() : nullptr;
        if (!im) { r = {{"error", "InputManager not available"}}; return; }
        if (cmd.params.value("release_all", false)) {
            im->releaseAllInjected();
            r = {{"success", true}, {"released", true}, {"active_injections", im->injectedCount()}};
            return;
        }
        const float hold = cmd.params.value("hold", 0.1f);
        json injected = json::array(), unresolved = json::array();
        if (cmd.params.contains("keys") && cmd.params["keys"].is_array())
            for (const auto& k : cmd.params["keys"]) {
                if (!k.is_string()) continue;
                const std::string name = k.get<std::string>();
                int key = Core::stringToKey(name);
                if (key == GLFW_KEY_UNKNOWN) key = im->getActionKey(name);
                if (key != GLFW_KEY_UNKNOWN) { im->injectKey(key, hold); injected.push_back(name); }
                else unresolved.push_back(name);
            }
        if (cmd.params.contains("mouse") && cmd.params["mouse"].is_array())
            for (const auto& m : cmd.params["mouse"]) {
                if (!m.is_string()) continue;
                std::string up = m.get<std::string>();
                for (auto& c : up) c = static_cast<char>(::toupper(c));
                int btn = (up == "LEFT") ? GLFW_MOUSE_BUTTON_LEFT
                        : (up == "RIGHT") ? GLFW_MOUSE_BUTTON_RIGHT
                        : (up == "MIDDLE") ? GLFW_MOUSE_BUTTON_MIDDLE : -1;
                if (btn >= 0) { im->injectMouseButton(btn, hold); injected.push_back("Mouse" + up); }
                else unresolved.push_back(m.get<std::string>());
            }
        // "mouse_move": [dx, dy] - a cursor delta through the same handler the OS cursor
        // uses (integrates into look only while the mouse is captured, i.e. a drag).
        if (cmd.params.contains("mouse_move") && cmd.params["mouse_move"].is_array() &&
            cmd.params["mouse_move"].size() >= 2) {
            double mx = 0.0, my = 0.0;
            im->getCurrentMousePosition(mx, my);
            im->handleMouseMove(mx + cmd.params["mouse_move"][0].get<double>(),
                                my + cmd.params["mouse_move"][1].get<double>());
            injected.push_back("MouseMove");
        }
        r = {{"success", true}, {"injected", injected}, {"hold", hold},
             {"active_injections", im->injectedCount()}};
        if (!unresolved.empty()) r["unresolved"] = unresolved;
    });

    reg.on("get_screen_state", [this](const APICommand&, json& r) {
        // The standalone shell owns a REAL GameScreen — report its actual state
        // (victory/credits/menu observable, unlike the editor's synthesized proxy).
        std::string sceneId, sceneType = "world";
        bool transitioning = false;
        auto* sm = runtime ? runtime->getSceneManager() : nullptr;
        if (sm && !sm->getActiveSceneId().empty()) {
            sceneId = sm->getActiveSceneId();
            transitioning = sm->isTransitioning();
            if (const auto* s = sm->getActiveScene()) {
                using ST = Core::SceneType;
                sceneType = (s->sceneType == ST::Menu) ? "menu"
                          : (s->sceneType == ST::Cutscene) ? "cutscene" : "world";
            }
        }
        json menus = json::array();
        if (renderCoordinator && renderCoordinator->getUISystem())
            for (auto& [name, visible] : renderCoordinator->getUISystem()->getScreenList())
                if (visible && !UI::isHudScreen(name)) menus.push_back(name);
        std::string s = screen ? screenStateStr(screen->getState())
                               : (transitioning ? "loading" : "playing");
        const bool movie = video && video->active();   // a full-screen movie owns the view (as the editor)
        if (movie && !transitioning) s = "video";
        r = {{"success", true}, {"screen", s}, {"scene_id", sceneId}, {"scene_type", sceneType},
             {"transitioning", transitioning}, {"visible_menus", menus}, {"source", "shell"},
             {"video", video ? video->status() : json{{"active", false}}}};
    });

    // Semantic shell navigation for automation. Coordinate clicks are useful
    // for authored UISystem layouts, but the built-in GameScreen menus render
    // through ImGui and therefore cannot consume UISystem::injectClick.
    reg.on("screen_action", [this](const APICommand& cmd, json& r) {
        if (!screen) { r = {{"error", "GameScreen not available"}}; return; }
        const std::string action = cmd.params.value("action", "");
        if      (action == "start") {
            // "Start" is semantic automation, not a literal single click.
            // A normal shipped game opens on Intro, whose first click only
            // advances to MainMenu; drive the complete intent to Playing.
            if (screen->getState() == UI::ScreenState::Intro)
                screen->returnToMainMenu();
            screen->startGame();
        }
        else if (action == "pause") {
            if (screen->getState() != UI::ScreenState::Playing) {
                r = {{"success", false}, {"error", "pause requires playing state"}};
                return;
            }
            screen->togglePause();
        }
        else if (action == "resume")    screen->resume();
        else if (action == "menu")      screen->returnToMainMenu();
        else if (action == "settings")  screen->toggleSettings();
        else if (action == "inventory") screen->toggleInventory();
        else {
            r = {{"success", false}, {"error", "Unknown screen action"}, {"action", action}};
            return;
        }
        r = {{"success", true}, {"action", action},
             {"screen", screenStateStr(screen->getState())}};
    });

    reg.on("localization", [this](const APICommand& cmd, json& r) {
        r = Localization::instance().handleCommand(cmd.params);
        auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr;
        r["missing_glyphs"] = ui ? UI::missingGlyphsJson(*ui) : json::array();
    });
    reg.on("ui_widgets", [this](const APICommand& cmd, json& r) {
        auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr;
        if (!ui) { r = {{"error", "UISystem not available"}}; return; }
        r = UI::uiWidgetsJson(*ui, cmd.params.value("interactive_only", false));
    });
    reg.on("ui_click", [this](const APICommand& cmd, json& r) {
        auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr;
        if (!ui) { r = {{"error", "UISystem not available"}}; return; }
        if (auto byId = UI::uiClickByIdJson(*ui, cmd.params); !byId.is_null()) { r = byId; return; }
        float x = cmd.params.value("x", 0.0f), y = cmd.params.value("y", 0.0f);
        bool consumed = ui->injectClick(glm::vec2(x, y));  // click a menu/HUD button
        r = {{"success", true}, {"consumed", consumed}, {"x", x}, {"y", y}};
    });

    // G-148: move the pointer without clicking and read back the tooltip that appears.
    // An automated run has no physical mouse, so without this the hover text is
    // unverifiable except by a human squinting at a screenshot.
    reg.on("ui_hover", [this](const APICommand& cmd, json& r) {
        auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr;
        if (!ui) { r = {{"error", "UISystem not available"}}; return; }
        if (auto byId = UI::uiHoverByIdJson(*ui, cmd.params); !byId.is_null()) { r = byId; return; }
        // No coordinates = READ the live hover state instead of injecting one. That is how
        // a harness checks what the REAL cursor is pointing at, which is the only way to
        // show the engine drew the tooltip rather than the harness supplying it.
        if (!cmd.params.contains("x")) {
            const std::string& live = ui->hoverTooltip();
            r = {{"success", true}, {"source", "live"},
                 {"tooltip", live}, {"has_tooltip", !live.empty()}};
            return;
        }
        float x = cmd.params.value("x", 0.0f), y = cmd.params.value("y", 0.0f);
        std::string tip = ui->injectHover(glm::vec2(x, y));
        r = {{"success", true}, {"x", x}, {"y", y}, {"source", "injected"},
             {"tooltip", tip}, {"has_tooltip", !tip.empty()}};
    });

    // G-18/G-52 MEASUREMENT: per-pass GPU timings for the last frame, plus the pipeline
    // statistics that separate a vertex-bound pass from a fill-bound one. The GpuProfiler
    // has always run in a shipped build; only the readout was editor-only, which left the
    // town's frame rate unattributable. Same shape as the editor's get_gpu_scopes so the
    // two hosts' numbers can be compared directly.
    //
    // SCOPES NEST: each carries its `depth`, and a child's time is already inside its
    // parent's. Summing them double-counts. Read depth 0 for the frame breakdown.
    // Pipeline statistics are a RUNTIME OPT-IN (GpuProfiler::pipelineStatsActive defaults
    // off to avoid the query overhead) - and nothing in the engine or the editor ever
    // turned them on, so the overdraw counter has reported nothing since the gate landed.
    // Toggled separately from the timing read so a timing run is never perturbed by it.
    // Debug views must be read with the tone curve OFF: every screenshot otherwise passes
    // through exposure x8 + AgX, which makes a linear probe unreadable.
    reg.on("set_tonemap", [this](const APICommand& cmd, json& r) {
        r = PerfApi::setTonemap(renderCoordinator, cmd.params);
    });

    // G-18 MEASUREMENT: what is actually in the light buffer this frame - the 32 the
    // LightManager picked by relevance, with their radii and intensities.
    reg.on("list_uploaded_lights", [this](const APICommand&, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        const auto& g = renderCoordinator->getLightManager().getGPUData();
        json pts = json::array();
        for (uint32_t i = 0; i < g.numPointLights; ++i) {
            const auto& p = g.pointLights[i];
            pts.push_back({{"rel_x", p.positionAndRadius.x}, {"rel_y", p.positionAndRadius.y},
                           {"rel_z", p.positionAndRadius.z}, {"radius", p.positionAndRadius.w},
                           {"intensity", p.colorAndIntensity.w},
                           {"dist_to_viewer", std::sqrt(p.positionAndRadius.x * p.positionAndRadius.x +
                                                        p.positionAndRadius.y * p.positionAndRadius.y +
                                                        p.positionAndRadius.z * p.positionAndRadius.z)}});
        }
        r = {{"success", true}, {"num_point_lights", g.numPointLights},
             {"num_spot_lights", g.numSpotLights},
             {"registered_point_lights", renderCoordinator->getLightManager().getPointLightCount()},
             {"points", pts}};
    });

    // G-18 MEASUREMENT: the fragment-cost probe. Mode 11 makes voxel.frag return a flat
    // colour before any shading, so Static Geometry measures rasterisation only - the
    // discriminator between overdraw and per-fragment shader cost. Mode 0 is normal.
    reg.on("debug_shadow_mode", [this](const APICommand& cmd, json& r) {
        auto* dev = runtime ? runtime->getVulkanDevice() : nullptr;
        if (!dev) { r = {{"error", "VulkanDevice not available"}}; return; }
        if (cmd.params.contains("mode"))
            dev->setDebugShadowMode(std::clamp(cmd.params.value("mode", 0), 0, 20));
        r = {{"success", true}, {"mode", dev->getDebugShadowMode()}};
    });

    // G-18 MEASUREMENT: the ambient/GI kill switch, mirroring the editor's POST /api/debug/gi.
    // The probe field is THE ambient source since G-141, and its per-fragment lookup lives
    // inside the voxel fragment shader - i.e. inside the "Static Geometry" scope. Toggling
    // it is the only way to attribute that scope's cost without guessing.
    reg.on("debug_gi", [this](const APICommand& cmd, json& r) {
        if (!renderCoordinator) { r = {{"error", "RenderCoordinator not available"}}; return; }
        if (cmd.params.contains("enabled"))
            renderCoordinator->setGiEnabled(cmd.params.value("enabled", true));
        r = {{"success", true}, {"gi_enabled", renderCoordinator->getGiEnabled()}};
    });

    reg.on("gpu_pipeline_stats", [this](const APICommand& cmd, json& r) {
        if (!renderCoordinator || !renderCoordinator->getGpuProfiler()) {
            r = {{"error", "GpuProfiler not available"}};
            return;
        }
        // Shared with the editor host: accepts "on" or "enabled", omitted = unchanged.
        r = PerfApi::setPipelineStats(renderCoordinator->getGpuProfiler(), cmd.params);
        r["active"] = r.value("pipeline_stats_active", false);   // the field this route always returned
    });

    // P-DP static depth prepass A/B, same JSON as the editor's route.
    // City benchmark tooling (docs/PerfProgram2026-09.md section 16), same PerfApi as the editor.
    reg.on("get_frame_pacing", [this](const APICommand& cmd, json& r) {
        r = PerfApi::framePacing(runtime ? runtime->getPerfCapture() : nullptr, cmd.params);
    });
    reg.on("record_control", [this](const APICommand& cmd, json& r) {
        r = PerfApi::recordControl(runtime ? runtime->getPerfCapture() : nullptr, cmd.params);
    });
    reg.on("record_dump", [this](const APICommand& cmd, json& r) {
        r = PerfApi::recordDump(runtime ? runtime->getPerfCapture() : nullptr, cmd.params);
    });
    reg.on("camera_path", [this](const APICommand& cmd, json& r) {
        r = PerfApi::cameraPath(runtime ? runtime->getPerfCapture() : nullptr,
                                runtime ? runtime->getCameraManager() : nullptr,
                                runtime ? runtime->getChunkManager() : nullptr,
                                runtime ? runtime->getCamera() : nullptr, cmd.params);
    });
    reg.on("set_gi_probe_options", [this](const APICommand& cmd, json& r) {
        r = PerfApi::setGiProbeOptions(renderCoordinator, cmd.params);
    });
    reg.on("get_quality", [](const APICommand&, json& r) {
        r = QualitySettings::instance().describe();
    });
    reg.on("set_quality", [](const APICommand& cmd, json& r) {
        r = QualitySettings::instance().apply(cmd.params);
    });
    reg.on("set_effect_time", [this](const APICommand& cmd, json& r) {
        r = PerfApi::setEffectTime(renderCoordinator, cmd.params);
    });
    reg.on("set_depth_prepass", [this](const APICommand& cmd, json& r) {
        r = PerfApi::setDepthPrepass(renderCoordinator, cmd.params);
    });

    // I7: CPU render-path scopes + mesh phase timing, same JSON as the editor's routes.
    reg.on("get_cpu_timing", [this](const APICommand& cmd, json& r) {
        r = PerfApi::cpuTiming(renderCoordinator, cmd.params);
    });

    // I5/I6: voxel tier census + per-tier draw masks, same JSON as the editor's routes.
    reg.on("get_voxel_tiers", [this](const APICommand& cmd, json& r) {
        r = PerfApi::voxelTiers(renderCoordinator, runtime ? runtime->getChunkManager() : nullptr, cmd.params);
    });
    reg.on("set_tier_mask", [](const APICommand& cmd, json& r) {
        r = PerfApi::setTierMask(cmd.params);
    });

    // I3: light census, same JSON as the editor's /api/debug/light_stats.
    reg.on("get_light_stats", [this](const APICommand&, json& r) {
        r = PerfApi::lightStats(renderCoordinator);
    });

    // I1: GPU scope timing history, same JSON as the editor's /api/debug/gpu_timing.
    reg.on("get_gpu_timing", [this](const APICommand& cmd, json& r) {
        r = PerfApi::gpuTiming(renderCoordinator ? renderCoordinator->getGpuProfiler() : nullptr, cmd.params);
    });

    reg.on("get_gpu_scopes", [this](const APICommand&, json& r) {
        if (!renderCoordinator || !renderCoordinator->getGpuProfiler()) {
            r = {{"error", "GpuProfiler not available"}};
            return;
        }
        auto* prof = renderCoordinator->getGpuProfiler();
        json arr = json::array();
        for (const auto& sc : prof->getResults())
            arr.push_back({{"name", sc.name}, {"ms", sc.durationMs}, {"depth", sc.depth}});

        auto psj = [](const Phyxel::GpuPipelineStats& ps) -> json {
            if (!ps.valid) return nullptr;
            return json{{"input_primitives", ps.inputPrimitives},
                        {"vs_invocations",   ps.vsInvocations},
                        {"clip_invocations", ps.clipInvocations},
                        {"frag_invocations", ps.fragInvocations}};
        };
        const auto& fs = renderCoordinator->getLastFrameStats();
        double cpuMs = 0.0, fps = 0.0;
        if (runtime && runtime->getPerformanceMonitor()) {
            const auto& ft = runtime->getPerformanceMonitor()->getCurrentFrameTiming();
            cpuMs = ft.cpuFrameTime;
            if (cpuMs > 0.0) fps = 1000.0 / cpuMs;
        }
        r = {{"scopes", arr},
             {"serial", prof->getLastResultSerial()},
             {"pipeline_stats_active", prof->getPipelineStatsActive()},
             {"cpu_frame_ms", cpuMs},
             {"fps", fps},
             {"static_geometry_pipeline_stats", psj(prof->getPipelineStats(Phyxel::GpuProfiler::STATS_SLOT_STATIC))},
             {"shadow_pipeline_stats",          psj(prof->getPipelineStats(Phyxel::GpuProfiler::STATS_SLOT_SHADOW))},
             {"character_pipeline_stats",       psj(prof->getPipelineStats(Phyxel::GpuProfiler::STATS_SLOT_CHARACTER))},
             {"character_draw_calls_main",   renderCoordinator->getCharacterRenderStats().drawCallsMain},
             {"character_draw_calls_shadow", renderCoordinator->getCharacterRenderStats().drawCallsShadow},
             {"character_shadow_skipped",    renderCoordinator->getCharacterRenderStats().shadowSkipped},
             {"render_settings",             renderCoordinator->renderSettingsJson()},
             {"shadow_chunks_drawn",     fs.shadowChunksDrawn},
             {"shadow_instances_drawn",  fs.shadowInstancesDrawn},
             {"visible_chunks",          fs.visibleChunkCount},
             {"total_visible_faces",     fs.totalVisibleFaces},
             {"far_tiles_drawn",         fs.farTilesDrawn}};
    });

    // G-150: a whole press-move-release drag. Points are window px, as ui_click takes.
    // Returns what actually happened so a harness asserts it instead of reading a
    // screenshot: whether anything was picked up, whether a target took it, and what
    // the payload was.
    reg.on("ui_drag", [this](const APICommand& cmd, json& r) {
        auto* ui = renderCoordinator ? renderCoordinator->getUISystem() : nullptr;
        if (!ui) { r = {{"error", "UISystem not available"}}; return; }
        const float fx = cmd.params.value("from_x", 0.0f), fy = cmd.params.value("from_y", 0.0f);
        const float tx = cmd.params.value("to_x", 0.0f),   ty = cmd.params.value("to_y", 0.0f);
        const auto res = ui->injectDrag(glm::vec2(fx, fy), glm::vec2(tx, ty));
        r = {{"success", true}, {"picked", res.picked}, {"dropped", res.dropped},
             {"payload", res.payload},
             {"from", {{"x", fx}, {"y", fy}}}, {"to", {{"x", tx}, {"y", ty}}}};
    });

    reg.on("navgrid_cell", [this](const APICommand& cmd, json& r) {
        if (!npcManager) { r = {{"error", "NPCManager not available"}}; return; }
        // Lazily build the NavGrid on first use (the world is loaded by now, and
        // pump() runs this on the game-loop thread so buildNavGrid is safe here).
        if (!npcManager->getNavGrid()) npcManager->buildNavGrid();
        if (!npcManager->getNavGrid()) { r = {{"error", "NavGrid unavailable"}}; return; }
        int x = cmd.params.value("x", 0), z = cmd.params.value("z", 0);
        const auto* cell = npcManager->getNavGrid()->getCell(x, z);
        if (cell) r = {{"x", cell->x}, {"z", cell->z}, {"walkable", cell->walkable},
                       {"surfaceY", cell->surfaceY}, {"nearWall", cell->nearWall}};
        else      r = {{"x", x}, {"z", z}, {"walkable", false}, {"message", "Cell not in grid"}};
    });

    // The 3D NavGraph route - what NPCs actually walk (the navgrid_path below is the
    // legacy 2.5D grid the harness used to steer with; it reads the topmost voxel as the
    // floor and cannot enter a building - Ravenmere G-60). Same shape as the editor's.
    reg.on("navgraph_path", [this](const APICommand& cmd, json& r) {
        if (!npcManager) { r = {{"error", "NPCManager not available"}}; return; }
        if (!npcManager->getNavGraph()) npcManager->buildNavGrid();
        auto* graph = npcManager->getNavGraph();
        if (!graph) { r = {{"error", "NavGraph not available"}}; return; }
        const float x1 = cmd.params.value("x1", 0.0f), y1 = cmd.params.value("y1", 17.0f);
        const float z1 = cmd.params.value("z1", 0.0f);
        const float x2 = cmd.params.value("x2", 0.0f), y2 = cmd.params.value("y2", 17.0f);
        const float z2 = cmd.params.value("z2", 0.0f);
        NavAgentProfile agent;
        auto result = graph->findPath(glm::vec3(x1, y1, z1), glm::vec3(x2, y2, z2), agent);
        json wps = json::array();
        if (result.found) {
            const auto smooth = result.waypoints.size() > 2
                ? graph->smoothWaypoints(result.waypoints, agent) : result.waypoints;
            for (const auto& w : smooth) wps.push_back({{"x", w.x}, {"y", w.y}, {"z", w.z}});
        }
        r = {{"found", result.found}, {"waypoints", wps}, {"nodesExpanded", result.nodesExpanded}};
    });

    reg.on("navgrid_path", [this](const APICommand& cmd, json& r) {
        // RETIRED as an oracle (WalkabilityGateAndPlaytestLoop increment 4, G-60): the 2.5D
        // NavGrid read the TOPMOST voxel as the floor and could not enter a building. The
        // command name stays for old harnesses but is answered by the sub-cube NavGraph -
        // the structure NPCs actually walk - and says so.
        if (!npcManager) { r = {{"error", "NPCManager not available"}}; return; }
        if (!npcManager->getNavGraph()) npcManager->buildNavGrid();
        auto* graph = npcManager->getNavGraph();
        if (!graph) { r = {{"error", "NavGraph not available"}}; return; }
        const float x1 = cmd.params.value("x1", 0.0f), y1 = cmd.params.value("y1", 17.0f);
        const float z1 = cmd.params.value("z1", 0.0f);
        const float x2 = cmd.params.value("x2", 0.0f), y2 = cmd.params.value("y2", 17.0f);
        const float z2 = cmd.params.value("z2", 0.0f);
        NavAgentProfile agent;
        auto result = graph->findPath(glm::vec3(x1, y1, z1), glm::vec3(x2, y2, z2), agent);
        json wps = json::array();
        if (result.found) {
            const auto smooth = result.waypoints.size() > 2
                ? graph->smoothWaypoints(result.waypoints, agent) : result.waypoints;
            for (const auto& w : smooth) wps.push_back({{"x", w.x}, {"y", w.y}, {"z", w.z}});
        }
        r = {{"found", result.found}, {"waypoints", wps}, {"nodesExpanded", result.nodesExpanded},
             {"legacy", true}, {"backed_by", "navgraph"}};
    });

    reg.on("project_info", [this](const APICommand&, json& r) {
        // A standalone has no source-project dir; report the game identity so a
        // harness can confirm it's driving the intended build.
        r = {{"standalone", true}, {"game", projectName},
             {"project_dir", projectName}};
    });
}

void GameApiService::pump() {
    if (!queue_ || !registry_) return;
    std::vector<APICommand> cmds;
    queue_->drainCommands(cmds);
    for (auto& cmd : cmds) {
        if (!cmd.tryBeginExecution()) continue;
        json response;
        try {
            if (!registry_->dispatch(cmd, response))
                response = {{"error", "unknown action: " + cmd.action}};
        } catch (const std::exception& e) {
            response = {{"error", std::string("handler threw: ") + e.what()}};
        }
        if (cmd.onComplete) cmd.onComplete(response);
    }
}

void GameApiService::stop() {
    if (server_) { server_->stop(); server_.reset(); }
    queue_.reset();
    registry_.reset();
}

} // namespace Core
} // namespace Phyxel
