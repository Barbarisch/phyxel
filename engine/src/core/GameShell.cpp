#include <chrono>
#include "core/GameShell.h"
#include "core/DoorManager.h"
#include "core/voxfound/VoxFoundWorld.h"
#include "ui/DialogueSystem.h"
#include "ui/UISystem.h"
#include "graphics/RenderCoordinator.h"
#include "core/ProgressionHud.h"
#include "core/PartyHud.h"
#include "core/JournalHud.h"
#include "core/ObjectiveTracker.h"
#include "input/InputManager.h"
#include "core/Party.h"
#include "core/EntityRegistry.h"
#include "core/CharacterSheet.h"
#include "ui/HudDataContext.h"
#include "core/EngineRuntime.h"
#include "core/SceneManager.h"
#include "graphics/Camera.h"
#include "input/InputManager.h"
#include "scene/AnimatedVoxelCharacter.h"
#include "utils/Logger.h"

#include "graphics/CameraRig.h"
#include "input/ControlScheme.h"
#include "core/ChunkManager.h"
#include "core/voxfound/WorldReads.h"
#include "core/Inventory.h"
#include "core/ItemUse.h"
#include "core/SoundRegistry.h"
#include "core/PerfCapture.h"
#include <GLFW/glfw3.h>
#include "core/VideoPlayback.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cmath>

namespace Phyxel {
namespace Core {

// docs/VoxelFoundationPlan.md step 7 D3-core: the switched world in a standalone game.
namespace {
std::unique_ptr<VoxFoundWorld> s_vfwPending;   // created by voxFoundPreInit (before the runtime), adopted by the shell

bool rigMatchesMode(const Graphics::CameraRig& rig, const std::string& mode) {
    if (mode == "third_person" || mode == "ThirdPerson" || mode == "third" ||
        mode == "wow" || mode == "mmo")
        return dynamic_cast<const Graphics::MmoRig*>(&rig) != nullptr;
    if (mode == "chase" || mode == "Chase")
        return dynamic_cast<const Graphics::ThirdPersonRig*>(&rig) != nullptr &&
               dynamic_cast<const Graphics::MmoRig*>(&rig) == nullptr;
    if (mode == "first_person" || mode == "FirstPerson" || mode == "first")
        return dynamic_cast<const Graphics::FirstPersonRig*>(&rig) != nullptr;
    if (mode == "overhead" || mode == "Overhead" || mode == "top_down")
        return dynamic_cast<const Graphics::OverheadRig*>(&rig) != nullptr;
    if (mode == "isometric" || mode == "Isometric" || mode == "iso")
        return dynamic_cast<const Graphics::IsometricRig*>(&rig) != nullptr;
    if (mode == "tactical" || mode == "Tactical" || mode == "bg3")
        return dynamic_cast<const Graphics::TacticalRig*>(&rig) != nullptr;
    return false;
}
}

GameShell::GameShell() = default;
GameShell::~GameShell() = default;

void GameShell::applyCameraRigDefinition(Graphics::CameraRig& rig,
                                         const nlohmann::json& definition) {
    if (!definition.is_object()) return;
    auto number = [&definition](const char* key, float& value) {
        const auto it = definition.find(key);
        if (it == definition.end() || !it->is_number()) return;
        const float authored = it->get<float>();
        if (std::isfinite(authored)) value = authored;
    };

    number("distanceMin", rig.distanceMin);
    number("distanceMax", rig.distanceMax);
    rig.distanceMin = std::max(0.0f, rig.distanceMin);
    rig.distanceMax = std::max(rig.distanceMin, rig.distanceMax);
    number("distance", rig.distance);
    rig.distance = std::clamp(rig.distance, rig.distanceMin, rig.distanceMax);

    number("fov", rig.fov);
    rig.fov = std::clamp(rig.fov, 1.0f, 120.0f);
    number("eyeHeight", rig.eyeHeight);
    number("orthoScale", rig.orthoScale);
    rig.orthoScale = std::max(0.01f, rig.orthoScale);
    number("pitchClampMin", rig.pitchClampMin);
    number("pitchClampMax", rig.pitchClampMax);
    if (rig.pitchClampMin > rig.pitchClampMax)
        std::swap(rig.pitchClampMin, rig.pitchClampMax);
    number("zoomStep", rig.zoomStep);
    rig.zoomStep = std::max(0.0f, rig.zoomStep);

    if (auto* mmo = dynamic_cast<Graphics::MmoRig*>(&rig)) {
        number("shoulderOffset", mmo->shoulderOffset);
        mmo->shoulderOffset = std::clamp(mmo->shoulderOffset, -4.0f, 4.0f);
        number("shoulderTransitionSpeed", mmo->shoulderTransitionSpeed);
        mmo->shoulderTransitionSpeed = std::max(0.0f, mmo->shoulderTransitionSpeed);
        number("collisionRecoverySpeed", mmo->collisionRecoverySpeed);
        mmo->collisionRecoverySpeed = std::max(0.0f, mmo->collisionRecoverySpeed);
        number("collisionRadius", mmo->collisionPadding);    // alias
        number("collisionPadding", mmo->collisionPadding);
        mmo->collisionPadding = std::clamp(mmo->collisionPadding, 0.0f, 2.0f);
        const auto collision = definition.find("collision");
        if (collision != definition.end() && collision->is_boolean())
            mmo->collisionEnabled = collision->get<bool>();
        number("compressedShoulder", mmo->compressedShoulder);
        mmo->compressedShoulder = std::clamp(mmo->compressedShoulder, 0.0f, 3.0f);
        number("ownerFadeDistance", mmo->ownerFadeDistance);
        mmo->ownerFadeDistance = std::clamp(mmo->ownerFadeDistance, 0.1f, 5.0f);
        number("ownerHideDistance", mmo->ownerHideDistance);
        mmo->ownerHideDistance = std::clamp(mmo->ownerHideDistance, 0.0f, mmo->ownerFadeDistance);
        const auto adaptive = definition.find("adaptiveShoulder");
        if (adaptive != definition.end() && adaptive->is_boolean())
            mmo->adaptiveShoulder = adaptive->get<bool>();
    }
}

bool GameShell::cameraRigMatchesMode(const Graphics::CameraRig& rig, const std::string& mode) {
    return rigMatchesMode(rig, mode);
}

void GameShell::wireCameraCollision(Graphics::CameraRig& rig, ChunkManager* chunks, const DoorManager* doors) {
    auto* mmo = dynamic_cast<Graphics::MmoRig*>(&rig);
    if (!mmo) return;
    if (!chunks) {
        mmo->solidAt = nullptr;
        mmo->beforeProbe = nullptr;
        return;
    }
    // The 1/8 m voxels that collide (TreeSystemPlan 3.10: plant matter is not a wall). The reads are looked up per
    // query, so a world switch never leaves the rig on a dead store. Door leaves are kinematic objects, not voxels:
    // their boxes are refreshed once per camera update and a cell touching one is solid (feedback 2026-12-20).
    auto leaves = std::make_shared<std::vector<std::pair<glm::vec3, glm::vec3>>>();
    mmo->beforeProbe = doors ? std::function<void()>([doors, leaves] { *leaves = doors->leafBoxes(); })
                             : std::function<void()>();
    mmo->solidAt = [chunks, leaves](const glm::ivec3& v) {
        const auto* reads = chunks->voxFoundReads();
        if (reads && reads->collidesVoxel(v)) return true;
        constexpr float kCell = 1.0f / 8.0f, kEps = 1e-4f;
        const glm::vec3 lo = glm::vec3(v) * kCell, hi = lo + glm::vec3(kCell);
        for (const auto& [blo, bhi] : *leaves)
            if (lo.x < bhi.x - kEps && hi.x > blo.x + kEps && lo.y < bhi.y - kEps && hi.y > blo.y + kEps &&
                lo.z < bhi.z - kEps && hi.z > blo.z + kEps)
                return true;
        return false;
    };
    mmo->solidCellSize = 1.0f / 8.0f;
}

void GameShell::onBeforeEngineShutdown() {
    // VoxFound owns GPU builders/cullers whose destructors wait on the Vulkan
    // device. EngineRuntime::run keeps the game object alive while tearing down
    // the core, so leaving this to ~GameShell would use an invalid device.
    vfw_.reset();
}

bool GameShell::voxFoundPreInit(const std::string& gameJsonPath) {
    s_vfwPending = std::make_unique<VoxFoundWorld>();
    const bool switched = s_vfwPending->preInit(gameJsonPath);
    LOG_INFO("VoxFound", std::string("standalone boot mode: ") + (switched ? "switched (1/8 m)" : "today's world"));
    return switched;
}

void GameShell::voxFoundAttachScenes(SceneCallbacks& cb, EngineRuntime& engine, Graphics::RenderCoordinator* renderer) {
    if (!vfw_ && s_vfwPending) vfw_ = std::move(s_vfwPending);
    if (!vfw_ || !vfw_->voxFoundMultiScene) return;
    auto bind = [this, &engine, renderer]() {
        vfw_->runtime = &engine;
        vfw_->vulkanDevice = engine.getVulkanDevice();
        vfw_->camera = engine.getCamera();
        vfw_->chunkManager = engine.getChunkManager();
        vfw_->physicsWorld = engine.getPhysicsWorld();
        vfw_->renderCoordinator = renderer;
        vfw_->npcManager = apiNPCManager();
    };
    cb.switchedWorldSave = [this, bind]() { bind(); vfw_->sceneSave(); };
    cb.switchedWorldLoad = [this, bind](const nlohmann::json& w) { bind(); vfw_->sceneLoad(w); };
    LOG_INFO("VoxFound", "standalone: multi-scene -- each scene's region switched");
}

void GameShell::voxFoundTick(EngineRuntime& engine, Graphics::RenderCoordinator* renderer, float dt) {
    if (!vfw_ && s_vfwPending) vfw_ = std::move(s_vfwPending);
    if (!vfw_) return;
    vfw_->runtime = &engine;
    vfw_->vulkanDevice = engine.getVulkanDevice();
    vfw_->camera = engine.getCamera();
    vfw_->chunkManager = engine.getChunkManager();
    vfw_->physicsWorld = engine.getPhysicsWorld();
    vfw_->renderCoordinator = renderer;
    vfw_->npcManager = apiNPCManager();
    vfw_->tick(dt);
}

bool GameShell::initDebris(EngineRuntime& engine, Graphics::RenderCoordinator* renderer,
                           const DebrisRuntime::Config& config) {
    const bool ok = debris_.initialize(engine.getVulkanDevice(), renderer, engine.getChunkManager(),
                                       engine.getPhysicsWorld(), config);
    // Phase 6b: impacts / settles through the game's sound catalog.
    debris_.setSoundCallback([eng = &engine](const std::string& ev, const glm::vec3& pos, float vol) {
        if (auto* reg = eng->getSoundRegistry()) reg->playEvent(ev, pos, vol);
    });
    return ok;
}

void GameShell::startTestApi(EngineRuntime& engine, int port, const std::string& name) {
    gameApi_.runtime          = &engine;
    gameApi_.renderCoordinator = apiRenderCoordinator();
    // Screenshot readback is deliberately absent from normal player launches:
    // it copies the final HUD-composited frame into a host-visible ring before
    // presentation. Test mode enables it before the HTTP endpoint can answer.
    if (gameApi_.renderCoordinator)
        gameApi_.renderCoordinator->setScreenshotCaptureEnabled(true);
    // City-benchmark capture (PerfProgram section 16): GPU serials + resolved scopes for the route recorder.
    if (auto* pc = engine.getPerfCapture()) pc->setRenderCoordinator(gameApi_.renderCoordinator);
    gameApi_.npcManager       = apiNPCManager();
    gameApi_.triggers         = apiTriggerSystem();
    gameApi_.screen           = apiScreen();
    gameApi_.entityRegistry   = apiEntityRegistry();
    gameApi_.playerProvider   = [this]() { return apiPlayer(); };
    gameApi_.worldHealthProvider = [this]() { return apiWorldHealth(); };
    gameApi_.cameraValidationProvider = [this]() { return apiCameraValidation(); };
    gameApi_.voxFoundStatusProvider = [this]() -> nlohmann::json {   // D3-core: the switched world's state
        auto* cm = gameApi_.runtime ? gameApi_.runtime->getChunkManager() : nullptr;
        nlohmann::json r = {{"today_world_disabled", ChunkStreamingManager::todayWorldDisabled()},
                            {"today_chunks_resident", 0}};   // no Chunk store since D4
        (void)cm;
        if (!vfw_) { r["hosted"] = false; return r; }
        r["hosted"] = true;
        r["boot_pending"] = vfw_->voxFoundBootPending;
        r["boot_report"] = vfw_->voxFoundBootReport;
        r["switched"] = vfw_->voxFoundWorldReads != nullptr;
        r["region_chunks"] = vfw_->voxFoundEdit.chunkCount();
        return r;
    };
    gameApi_.voxFoundSaveProvider = [this]() -> nlohmann::json {
        if (!vfw_) return {{"error", "switched world not hosted"}};
        nlohmann::json result;
        vfw_->handleVoxFoundSave(result);
        return result;
    };
    gameApi_.uiLintProvider = [this]() -> nlohmann::json {
        auto* rc = apiRenderCoordinator();
        auto* ui = rc ? rc->getUISystem() : nullptr;
        return ui ? ui->lintLayout() : nlohmann::json();
    };
    gameApi_.combatDirector   = apiCombatDirector();
    gameApi_.combatAI         = apiCombatAI();
    gameApi_.combatSystem     = apiCombatSystem();
    gameApi_.cameraControl    = [this](bool detach, const glm::vec3& p, float yaw, float pitch,
                                      bool perspective, float fov, float orthoHalfHeight) {
        setDetachedCamera(detach, p, yaw, pitch, perspective, fov, orthoHalfHeight);
    };
    gameApi_.playerTurn       = apiPlayerTurn();
    gameApi_.realTimePlayerCombat = apiRealTimePlayerCombat();
    gameApi_.partyCommands   = apiPartyCommands();
    gameApi_.cinematicTimeline = apiCinematicTimeline();
    gameApi_.pathMotion = apiPathMotion();
    gameApi_.npcMoves = apiNpcMoves();
    gameApi_.subtitles = apiSubtitles();
    gameApi_.video = apiVideo();
    gameApi_.clickToMove      = apiClickToMove();
    gameApi_.pointerClickProvider = [this](float x, float y, const std::string& b) { return apiPointerClick(x, y, b); };
    gameApi_.playerSheet      = apiPlayerSheet();
    gameApi_.inventory        = apiInventory();
    gameApi_.useItemProvider  = [this](const std::string& id) { return usePlayerItem(id); };
    gameApi_.lootContainers   = apiLootContainers();
    gameApi_.worldFixtures    = apiWorldFixtures();
    gameApi_.ambientEmittersProvider = [this]() { return apiAmbientEmitters(); };
    gameApi_.ambientVfxProvider = [this]() { return apiAmbientVfx(); };
    gameApi_.saveProfileProvider = [this]() { apiSaveProfile(); };
    gameApi_.objectiveTracker = apiObjectiveTracker();
    gameApi_.dialogueSystem   = apiDialogueSystem();
    gameApi_.interactionManager = apiInteractionManager();
    gameApi_.doorManager      = apiDoorManager();
    gameApi_.kinematicVoxelManager = apiKinematicVoxelManager();
    gameApi_.npcHeldItems     = apiNpcHeldItems();
    gameApi_.playerHeldItem   = apiPlayerHeldItem();
    gameApi_.itemEffects      = apiItemEffects();
    gameApi_.rangedWeapons    = apiRangedWeapons();
    gameApi_.projectName      = name;
    gameApi_.debrisContext    = [this, eng = &engine]() {
        DebrisApiContext c;
        c.chunks   = eng->getChunkManager();
        c.debris   = &debris_;
        c.physics  = eng->getPhysicsWorld();
        c.renderer = apiRenderCoordinator();
        c.kvm      = apiKinematicVoxelManager();
        c.addToInventory = [this](const std::string& mat, int n) { if (auto* inv = apiInventory()) inv->addItem(mat, n); };
        return c;
    };
    if (gameApi_.start(port))
        LOG_WARN("GameShell", "*** TEST API ENABLED on 127.0.0.1:{} — dev/test build, do NOT ship ***", port);
}

void GameShell::applyMmoBindings(Input::InputManager& input, bool mmo) {
    // WoW: E is strafe-right, so the keyboard interact moves to F (WoW's own F is
    // "assist"; unbound here). B opens the bags. The defaults come back for other
    // schemes so a first-person game keeps E to interact.
    input.bindAction("Interact",        mmo ? GLFW_KEY_F : GLFW_KEY_E);
    input.bindAction("ToggleInventory", mmo ? GLFW_KEY_B : GLFW_KEY_TAB);
    LOG_INFO("GameShell", "control bindings: {} (Interact={}, Inventory={})",
             mmo ? "mmo/wow" : "default", mmo ? "F" : "E", mmo ? "B" : "Tab");
}

void GameShell::publishProgressionHud() {
    auto* rc = apiRenderCoordinator();
    if (!rc) return;
    auto& hud = rc->hudData();

    // Captured as `this`, not as a sheet pointer: a game may swap sheets on load or on a new
    // character, and a captured pointer would quietly keep drawing the old one.
    hud.setFloat("player.xpPercent", [this]() -> float {
        auto* sheet = apiPlayerSheet();
        return sheet ? progressionHud(*sheet).percent : 0.0f;
    });
    hud.setFloat("player.level", [this]() -> float {
        auto* sheet = apiPlayerSheet();
        return sheet ? static_cast<float>(progressionHud(*sheet).level) : 1.0f;
    });
    hud.setFloat("player.xp", [this]() -> float {
        auto* sheet = apiPlayerSheet();
        return sheet ? static_cast<float>(progressionHud(*sheet).xpTotal) : 0.0f;
    });
    hud.setText("player.xpText", [this]() -> std::string {
        auto* sheet = apiPlayerSheet();
        return sheet ? progressionHud(*sheet).text : std::string("Lv 1  -  0 XP");
    });
    // Lets a HUD hide the bar entirely for a game with no progression authored, rather than
    // showing every such game a permanently empty bar.
    hud.setFloat("player.hasProgression", [this]() -> float {
        auto* sheet = apiPlayerSheet();
        return (sheet && !sheet->classes.empty()) ? 1.0f : 0.0f;
    });

    LOG_INFO("GameShell", "progression HUD published (player.xpPercent/level/xp/xpText)");
}

void GameShell::publishPartyHud() {
    auto* rc = apiRenderCoordinator();
    if (!rc) return;

    rc->hudData().setList("party", [this]() -> std::vector<UI::HudRecord> {
        auto* party = apiParty();
        if (!party) return {};
        // Health comes from the live entity, not from the party record, so a member who is
        // hurt in this scene shows it. An entity the registry does not have is ABSENT - the
        // member is simply in another scene - and partyHudRecords reports that as "Away".
        auto* reg = apiEntityRegistry();
        return partyHudRecords(*party, [reg](const std::string& id, float& hp, float& maxHp) {
            if (!reg) return false;
            auto* e = reg->getEntity(id);
            auto* hc = e ? e->getHealthComponent() : nullptr;
            if (!hc) return false;
            hp = hc->getHealth();
            maxHp = hc->getMaxHealth();
            return true;
        });
    });
    rc->hudData().setFloat("party.any", [this]() -> float {
        auto* party = apiParty();
        return (party && !party->getMembers().empty()) ? 1.0f : 0.0f;
    });

    LOG_INFO("GameShell", "party HUD published (party list + party.any)");
}

void GameShell::publishJournalHud() {
    auto* rc = apiRenderCoordinator();
    if (!rc) return;
    // Three sections, each its own list, so the panel can give every section a static heading
    // and an empty section collapses to nothing (a repeater reports its content height).
    auto sections = [this]() -> JournalSections {
        auto* tracker = apiObjectiveTracker();
        return tracker ? journalHudSections(*tracker) : JournalSections{};
    };
    auto& hud = rc->hudData();
    hud.setList("journal.main",      [sections]() { return sections().main; });
    hud.setList("journal.side",      [sections]() { return sections().side; });
    hud.setList("journal.completed", [sections]() { return sections().completed; });
    hud.setFloat("journal.mainAny",      [sections]() { return sections().main.empty() ? 0.0f : 1.0f; });
    hud.setFloat("journal.sideAny",      [sections]() { return sections().side.empty() ? 0.0f : 1.0f; });
    hud.setFloat("journal.completedAny", [sections]() { return sections().completed.empty() ? 0.0f : 1.0f; });
    hud.setFloat("journal.visible", [this]() -> float { return journalOpen_ ? 1.0f : 0.0f; });
    LOG_INFO("GameShell", "journal HUD published (journal.main/side/completed + journal.visible)");
}

nlohmann::json GameShell::usePlayerItem(const std::string& itemId) {
    auto* inv = apiInventory();
    auto* player = apiPlayer();
    auto* hp = player ? player->getHealthComponent() : nullptr;
    if (!inv) return {{"success", false}, {"error", "no player inventory"}};
    if (!hp) return {{"success", false}, {"error", "no player health"}};
    const double now = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    nlohmann::json r = useItem(*inv, *hp, itemUseCooldowns_, now, itemId);
    if (auto* trig = apiTriggerSystem()) {
        trig->onEvent(r.value("success", false) ? "item_used" : "item_use_refused", r);
        if (r.value("success", false) && r.contains("event")) trig->onEvent(r["event"].get<std::string>(), r);
    }
    LOG_INFO("GameShell", "use item '{}': {}", r.value("item", itemId),
             r.value("success", false) ? std::string("used") : r.value("error", std::string("refused")));
    return r;
}

void GameShell::updateUseItem(Input::InputManager& input) {
    const bool down = input.isActionPressed("UseItem");
    if (down && !useItemKeyDown_) usePlayerItem("");
    useItemKeyDown_ = down;
}

void GameShell::updateJournalToggle(Input::InputManager& input) {
    const bool down = input.isActionPressed("ToggleJournal");
    const bool edge = down && !journalKeyDown_;
    journalKeyDown_ = down;
    // G-183: not over a conversation - two modal overlays (journal + dialogue box) would sit on
    // top of each other. The layout gate cites this as the reason journal.visible and
    // dialogue.active/aiActive are exclusive.
    auto* dlg = apiDialogueSystem();
    if (edge && !(dlg && dlg->isActive())) {
        journalOpen_ = !journalOpen_;
        LOG_INFO("GameShell", "Journal {}", journalOpen_ ? "opened" : "closed");
    }
}

void GameShell::pumpTestApi() { gameApi_.pump(); }
void GameShell::stopTestApi() { gameApi_.stop(); }

void GameShell::updateGameplayCamera(EngineRuntime& engine, float dt,
                                     Scene::AnimatedVoxelCharacter* character,
                                     bool driveCharacter,
                                     bool advanceCharacter) {
    auto* input = engine.getInputManager();
    auto* cam   = engine.getCamera();
    if (!input || !cam) return;

    // DETACHED camera (harness / spectator): a fixed pose owns the camera and
    // the rig is skipped entirely. Without this there was no way to look at
    // anything except over the player's shoulder — a 40-character battle could
    // only be photographed by standing the player next to it, and a screenshot
    // of an empty sky was indistinguishable from a battle that never rendered.
    if (cameraDetached_) {
        cam->setPosition(detachedCamPos_);
        cam->setYaw(detachedCamYaw_);
        cam->setPitch(detachedCamPitch_);
        cam->setProjectionMode(detachedCamPerspective_
            ? Graphics::ProjectionMode::Perspective
            : Graphics::ProjectionMode::Orthographic);
        if (detachedCamPerspective_ && detachedCamFov_ > 0.0f)
            cam->setZoom(detachedCamFov_);
        if (!detachedCamPerspective_ && detachedCamOrthoHalfHeight_ > 0.0f)
            cam->setOrthoHalfHeight(detachedCamOrthoHalfHeight_);
        if (character && advanceCharacter) character->update(dt);   // world keeps running
        return;
    }

    // Resolve the rig + scheme from the active scene's camera block — once, and
    // again whenever the active scene changes (each scene may author its own
    // camera.mode / camera.controlScheme).
    auto* sm = engine.getSceneManager();
    const auto* active = sm ? sm->getActiveScene() : nullptr;
    const std::string sceneId = active ? active->id : std::string();
    const nlohmann::json* camDef = nullptr;
    if (active && active->definition.contains("camera") &&
        active->definition["camera"].is_object()) {
        camDef = &active->definition["camera"];
    } else if (!active && rootCameraDefinition_.is_object()) {
        // A single-scene game has no SceneManager active-scene record. Its
        // root camera block is supplied by the generated shell instead.
        camDef = &rootCameraDefinition_;
    }
    if (!cameraResolved_ || sceneId != cameraResolvedScene_) {
        std::string rigName = defaultRigName();
        std::string schemeName;
        if (camDef) {
            rigName = camDef->value("mode", rigName);
            schemeName = camDef->value("controlScheme", "");
        }
        // No authored controlScheme: the rig decides (third_person -> WoW-style MMO
        // controls, first_person -> fps). Before 2026-09-15 this fell back to "fps"
        // for every rig, which gave Ravenmere's third-person town an always-on
        // mouse-look with a grabbed cursor (the system the user rejected).
        if (schemeName.empty()) schemeName = schemeForRig(rigName);
        // Unknown names (incl. mode "free") fall back to the shell defaults.
        if (!cameraController_.setRigByName(rigName)) {
            rigName = defaultRigName();
            cameraController_.setRigByName(defaultRigName());
        }
        if (!cameraController_.setSchemeByName(schemeName))
            cameraController_.setSchemeByName(defaultSchemeName());
        resolvedCameraDefinition_ = camDef ? *camDef : nlohmann::json::object();
        // Keep the effective name (including fallback/default) so tuning is
        // applied to the correct concrete rig, even when mode was omitted.
        resolvedCameraDefinition_["mode"] = rigName;
        interiorCameraPolicy_.load(
            resolvedCameraDefinition_.value("compositionVolumes", nlohmann::json::array()));
        cameraController_.setCompositionResolver(
            [this](const glm::vec3& target, float distance, float yaw, float pitch) {
                const auto resolved = interiorCameraPolicy_.resolve(
                    target, distance, yaw, pitch);
                GameplayCameraController::CompositionSample sample;
                sample.active = resolved.active;
                sample.id = resolved.id;
                sample.weight = resolved.weight;
                sample.distance = resolved.distance;
                sample.yaw = resolved.yaw;
                sample.pitch = resolved.pitch;
                return sample;
            });
        cameraResolved_ = true;
        cameraResolvedScene_ = sceneId;
    }

    // Rig-specific wiring that must follow EVERY rig swap (the combat rig and back
    // included): the MMO rig's wall collision reads the chunk world.
    if (auto* rig = cameraController_.rig(); rig != configuredRig_) {
        // Eye height: the rig ships a generic 0.5 (≈ knee height on a humanoid),
        // which left first-person looking out of the character's shins. Derive it
        // from THIS character's controller height so the eye sits near the top of
        // the body and scales with the model. Then apply data-authored knobs when
        // this is the definition's rig. This also catches a newly recreated
        // exploration rig after a temporary tactical-combat camera swap.
        if (character)
            rig->eyeHeight = character->getControllerHalfHeight() * 1.8f;
        const std::string authoredMode = resolvedCameraDefinition_.value("mode", "");
        if (!authoredMode.empty() && rigMatchesMode(*rig, authoredMode))
            applyCameraRigDefinition(*rig, resolvedCameraDefinition_);
        onCameraRigResolved(*rig);
        wireCameraCollision(*rig, engine.getChunkManager(), apiDoorManager());
        configuredRig_ = rig;
    }
    if (auto* scheme = cameraController_.scheme(); scheme != configuredScheme_) {
        applyMmoBindings(*input, dynamic_cast<Input::MmoScheme*>(scheme) != nullptr);
        configuredScheme_ = scheme;
    }

    // A full-screen video (play_video, core/VideoPlayback.h) holds the controls; Space / Enter / a click skip it
    // (ESC too, in the game's pause handling). Same rule as the editor.
    if (auto* video = apiVideo(); video && video->active()) {
        const bool held = input->isKeyPressed(GLFW_KEY_SPACE) || input->isKeyPressed(GLFW_KEY_ENTER) ||
                          input->isMouseButtonPressed(GLFW_MOUSE_BUTTON_LEFT);
        if (held && !videoSkipHeld_) video->skip();
        videoSkipHeld_ = held;
    } else {
        videoSkipHeld_ = false;
        cameraController_.update(dt, *input, character, *cam,
                                 advanceCharacter, driveCharacter);
    }

    // Update-LOD: publish the viewer position so AnimatedVoxelCharacter can tick
    // distant characters at a reduced rate. This is the standalone-game analog of
    // the editor's per-frame setViewerPosition call, and is essential for crowds
    // (100s of characters) where most are far from the camera at any moment.
    Scene::AnimatedVoxelCharacter::setViewerPosition(cam->getPosition());
}

} // namespace Core
} // namespace Phyxel
