#pragma once
#include <map>
#include "core/DebrisRuntime.h"
#include <nlohmann/json.hpp>

#include "core/GameCallbacks.h"
#include "core/GameplayCameraController.h"
#include "core/InteriorCameraPolicy.h"
#include "core/GameApiService.h"

#include <memory>
#include <string>

namespace Phyxel {
class VoxFoundWorld;   // docs/VoxelFoundationPlan.md step 7 D3-core
class ChunkManager;
namespace Graphics { class RenderCoordinator; }
namespace Scene { class AnimatedVoxelCharacter; }
namespace UI { class GameScreen; }
namespace Core {

class EngineRuntime;
class NPCManager;
class NpcHeldItems;
class CharacterHeldItem;
class ItemEffectSystem;
class RangedWeaponSystem;
class TriggerSystem;
class EntityRegistry;
class CombatDirector;
class CombatAISystem;
class CombatSystem;
class PlayerTurnController;
class RealTimePlayerCombat;
class PartyCommandController;
class CinematicTimeline;
class PathMotion;
class NpcMoveOrders;
class SubtitleQueue;
class VideoPlayback;
class ClickToMove;
struct CharacterSheet;   // a STRUCT (CharacterSheet.h) - MSVC mangles the key
class Party;
class ObjectiveTracker;
class InteractionManager;
class DoorManager;
class Inventory;
class LootContainerManager;
class WorldFixtures;
class AmbientEmitters;
class AmbientVfx;

// Engine-side base for standalone game hosts. Scaffolded games subclass THIS
// instead of GameCallbacks, so shell behavior lives in the engine and fixes
// propagate to every game on rebuild instead of rotting in per-project copies
// (see the game-shell roadmap in docs/AgentContext.md).
//
// First responsibility: the gameplay camera + character control loop
// (docs/CameraControlSystem.md). More of the scaffold shell (screen state,
// menu renderer wiring, triggers) migrates here over time.
class GameShell : public GameCallbacks {
public:
    /// The control scheme a rig implies when game.json authors only `camera.mode`
    /// (third_person -> WoW-style "wow", first_person -> "fps", else `fallback`).
    static std::string defaultSchemeForRig(const std::string& rigName, const std::string& fallback) {
        if (rigName == "third_person" || rigName == "ThirdPerson" || rigName == "third" ||
            rigName == "wow" || rigName == "mmo" || rigName == "chase") return "wow";
        if (rigName == "first_person" || rigName == "FirstPerson" || rigName == "first") return "fps";
        return fallback;
    }
    /// Apply optional game.json camera tuning to a freshly created rig. Public
    /// for contract tests and custom shells that create a rig outside the
    /// standard scene/root-definition path.
    static void applyCameraRigDefinition(Graphics::CameraRig& rig,
                                         const nlohmann::json& definition);
    /// Does `rig` implement the game.json camera "mode" (third_person/mmo, chase, first_person, overhead...)?
    static bool cameraRigMatchesMode(const Graphics::CameraRig& rig, const std::string& mode);
    /// Give a third-person (MmoRig) boom wall collision against the world's colliding 1/8 m voxels. Both hosts call
    /// this so the editor's game view and the shipped game frame the same. Null chunks clears it. `doors`: door
    /// leaves (kinematic objects, not world voxels) also stop the boom.
    static void wireCameraCollision(Graphics::CameraRig& rig, ChunkManager* chunks, const DoorManager* doors = nullptr);
    GameplayCameraController& gameplayCamera() { return cameraController_; }

    // docs/VoxelFoundationPlan.md step 7 D3-core: the switched world (1/8 m) in a standalone game, the same
    // VoxFoundWorld the editor hosts. main() calls voxFoundPreInit("game.json") BEFORE EngineRuntime::initialize (it
    // sets today's-world switch: a switched game never loads today's chunks); the game calls voxFoundTick every
    // onUpdate (boot after the first frames, stream, LOD, grass, bodies). Opt-out (world.voxfound.enabled:false):
    // both are no-ops and the game runs on today's world.
    static bool voxFoundPreInit(const std::string& gameJsonPath);
    void voxFoundTick(EngineRuntime& engine, Graphics::RenderCoordinator* renderer, float dt);
    VoxFoundWorld* voxFoundWorld() const { return vfw_.get(); }
    /// D3-scenes: a multi-scene game's callbacks -- each scene's region saved / built (no-op when not multi-scene).
    void voxFoundAttachScenes(struct SceneCallbacks& cb, EngineRuntime& engine, Graphics::RenderCoordinator* renderer);
    GameShell();             // out of line: unique_ptr<VoxFoundWorld> is incomplete here
    ~GameShell() override;
    void onBeforeEngineShutdown() final;

protected:
    // Supply the root game.json camera block for a single-scene game. Scene
    // manifests expose their active definition through SceneManager, but a
    // standalone definition has no active Scene record; without this fallback
    // its authored rig/control scheme silently degraded to first-person/fps.
    // Calling this invalidates the cached resolution so the next gameplay frame
    // applies the new definition.
    void setRootCameraDefinition(const nlohmann::json& cameraDefinition) {
        rootCameraDefinition_ = cameraDefinition.is_object()
            ? cameraDefinition : nlohmann::json::object();
        cameraResolved_ = false;
    }

    // Per-frame gameplay camera + character control — call from onUpdate while
    // the game is in its playing state. Resolves the camera rig + control
    // scheme from the active scene's "camera" block ("mode" /
    // "controlScheme") on first use and re-resolves after every scene
    // transition, then runs the shared controller: samples input via the
    // scheme, drives the character (movement, facing, jump/attack/crouch,
    // advances its update), and frames the camera via the rig.
    // driveCharacter=false: frame the character without steering it (turn-based
    // combat — the TurnActor owns movement, the camera observes tactically).
    void updateGameplayCamera(EngineRuntime& engine, float dt,
                              Scene::AnimatedVoxelCharacter* character,
                              bool driveCharacter = true,
                              bool advanceCharacter = true);

    /// Park the camera at a fixed pose, bypassing the rig entirely (spectator /
    /// harness framing). Pass detach=false to hand control back to the rig.
    void setDetachedCamera(bool detach, const glm::vec3& pos = {},
                           float yaw = 0.0f, float pitch = 0.0f,
                           bool perspective = true, float fov = -1.0f,
                           float orthoHalfHeight = -1.0f) {
        cameraDetached_  = detach;
        detachedCamPos_  = pos;
        detachedCamYaw_  = yaw;
        detachedCamPitch_ = pitch;
        detachedCamPerspective_ = perspective;
        detachedCamFov_ = fov;
        detachedCamOrthoHalfHeight_ = orthoHalfHeight;
        // Releasing a detached pose must reapply all authored rig properties,
        // including FOV. The rig pointer and authored fov may both be unchanged,
        // so invalidate the controller's projection cache explicitly.
        if (!detach) {
            configuredRig_ = nullptr;
            cameraController_.invalidateAppliedFov();
        }
    }
    bool cameraDetached() const { return cameraDetached_; }

    // Defaults used when the scene's camera block doesn't name one.
    virtual std::string defaultRigName() const { return "first_person"; }
    virtual std::string defaultSchemeName() const { return "fps"; }
    /// The scheme a rig implies when game.json authors only `camera.mode`: a third-person
    /// rig gets the WoW-style MMO controls, first person gets fps, else defaultSchemeName().
    std::string schemeForRig(const std::string& rigName) const { return defaultSchemeForRig(rigName, defaultSchemeName()); }

    // Hook to tweak a freshly resolved rig's knobs (distance, fov, eyeHeight,
    // orthoScale, pitch clamps) before it takes effect.
    virtual void onCameraRigResolved(Graphics::CameraRig& rig) {}

    // --- Opt-in standalone test API (GameApiService) -------------------------
    // Lets an automated harness drive/observe the REAL packaged game (not the
    // editor proxy). DEV/TEST ONLY — the generated main.cpp calls startTestApi
    // only when `--test`/`config.testApiEnabled` is set. A game exposes its own
    // subsystems to the API by overriding the api* hooks below (default null →
    // that endpoint reports "not available"). Call the three lifecycle methods
    // from onInitialize / onUpdate / onShutdown respectively.
    /// Publish the player's XP/level into the HUD data context, so `default_hud.json`'s XP bar
    /// has something to bind to (G-172). Call once during setup, AFTER apiPlayerSheet() and
    /// apiRenderCoordinator() can answer.
    ///
    /// This lives in the shell rather than in each game because the gap it closes is exactly
    /// that: the engine has CharacterProgression and the shipped games never reached it, so
    /// kills and quests awarded XP that no player could see. Publishing here means a game gets
    /// an XP bar by existing, not by remembering to wire one. Providers read the sheet live, so
    /// there is nothing to keep in sync - the bar cannot go stale.
    ///
    /// No-ops (quietly) when the game has no sheet or no render coordinator.
    void publishProgressionHud();

    /// Publish the party roster into the HUD data context as a `party` list, so
    /// `default_hud.json`'s party panel can show who is travelling with the player (G-161).
    /// Call once during setup, beside publishProgressionHud().
    ///
    /// Same gap as the XP bar: the engine has Core::Party, a `join_party` dialogue action
    /// recruits into it, and the shipped HUD said nothing - so a successful recruit looked
    /// exactly like a failed one. Rows read the party live, and health comes from the entity
    /// registry, so a member in another scene is reported as Away rather than dead.
    ///
    /// No-ops (quietly) when the game has no party or no render coordinator.
    void publishPartyHud();

    /// Publish the quest journal as a `journal` list plus `journal.visible` (G-168). The
    /// objectives STRIP shows active titles only; the journal shows main/side/completed with
    /// each objective's description. Call once during setup, beside the other publishers.
    void publishJournalHud();
    /// Toggle the journal window on the `ToggleJournal` action's rising edge (L by default).
    /// Call once per frame from onUpdate while gameplay input is live. Engine-side so the
    /// binding, the edge detection and the visibility flag cannot drift between games.
    void updateJournalToggle(Input::InputManager& input);
    bool journalOpen() const { return journalOpen_; }
    /// Use an inventory item as the player ("" = the selected slot): core/ItemUse.h, the same rules as the editor.
    /// Fires item_used / item_use_refused on the trigger system. Backs POST /api/inventory/use.
    nlohmann::json usePlayerItem(const std::string& itemId);
    /// The UseItem action's rising edge (U by default) uses the selected item. Call once per frame from onUpdate
    /// while gameplay input is live, beside updateJournalToggle.
    void updateUseItem(Input::InputManager& input);
    void setJournalOpen(bool open) { journalOpen_ = open; }

    void startTestApi(EngineRuntime& engine, int port, const std::string& name);
    void pumpTestApi();     // drain queued commands — call once per frame in onUpdate
    void stopTestApi();
    bool testApiRunning() const { return gameApi_.isRunning(); }

    virtual Graphics::RenderCoordinator* apiRenderCoordinator() { return nullptr; }
    virtual NPCManager*                  apiNPCManager()        { return nullptr; }
    virtual TriggerSystem*               apiTriggerSystem()     { return nullptr; }
    /// Latest WorldHealth report (null when none) - see WorldHealth.h.
    virtual nlohmann::json               apiWorldHealth()       { return nlohmann::json(); }
    virtual nlohmann::json               apiCameraValidation()  { return nlohmann::json(); }
    virtual UI::GameScreen*              apiScreen()            { return nullptr; }
    virtual EntityRegistry*              apiEntityRegistry()    { return nullptr; }
    virtual Scene::AnimatedVoxelCharacter* apiPlayer()          { return nullptr; }
    // Turn-based combat trio (see GameApiService) — override all three or none.
    virtual CombatDirector*       apiCombatDirector() { return nullptr; }
    virtual CombatAISystem*       apiCombatAI()       { return nullptr; }
    virtual CombatSystem*         apiCombatSystem()   { return nullptr; }  // damage funnel
    virtual PlayerTurnController* apiPlayerTurn()     { return nullptr; }
    virtual RealTimePlayerCombat* apiRealTimePlayerCombat() { return nullptr; }
    virtual PartyCommandController* apiPartyCommands() { return nullptr; }
    virtual CinematicTimeline*      apiCinematicTimeline() { return nullptr; }
    virtual PathMotion*             apiPathMotion() { return nullptr; }
    virtual NpcMoveOrders*          apiNpcMoves() { return nullptr; }
    virtual SubtitleQueue*          apiSubtitles() { return nullptr; }
    virtual VideoPlayback*          apiVideo() { return nullptr; }
    virtual ClickToMove*          apiClickToMove()    { return nullptr; }  // walk_to (G-75)
    /// The host's left click at viewport pixels (pointer_click). Default: not available.
    virtual nlohmann::json        apiPointerClick(float, float, const std::string&) { return nlohmann::json{{"error", "no pointer click handler"}}; }
    virtual CharacterSheet*       apiPlayerSheet()    { return nullptr; }  // progression
    /// What a HUD level-up button did (PlayerProgression events) - a host forwards them to its triggers.
    virtual void onProgressionEvents(const std::vector<std::pair<std::string, nlohmann::json>>&) {}
    virtual Party*                apiParty()          { return nullptr; }  // companions (G-161)
    virtual ObjectiveTracker*     apiObjectiveTracker() { return nullptr; } // journal (G-168)
    virtual Inventory*            apiInventory()      { return nullptr; }  // loot/persistence
    virtual LootContainerManager* apiLootContainers() { return nullptr; }
    virtual WorldFixtures* apiWorldFixtures() { return nullptr; }
    virtual AmbientEmitters* apiAmbientEmitters() { return nullptr; }   ///< game.json "ambient_emitters"
    virtual AmbientVfx*      apiAmbientVfx()      { return nullptr; }   ///< game.json "ambient_vfx"
    virtual void                  apiSaveProfile() {}
    virtual UI::DialogueSystem*   apiDialogueSystem() { return nullptr; }  // dialogue_state (G-47)
    virtual InteractionManager*   apiInteractionManager() { return nullptr; }  // start_dialogue (G-182)
    virtual DoorManager*          apiDoorManager() { return nullptr; }
    virtual NpcHeldItems*         apiNpcHeldItems()   { return nullptr; }  // torches (T-73)
    virtual CharacterHeldItem*    apiPlayerHeldItem() { return nullptr; }
    virtual ItemEffectSystem*     apiItemEffects()    { return nullptr; }  // torches: flame lights
    virtual RangedWeaponSystem*   apiRangedWeapons()  { return nullptr; }  // automation-only shot telemetry
    /// Doors/held items for the debris API's coherent-collapse path (optional).
    virtual Core::KinematicVoxelManager* apiKinematicVoxelManager() { return nullptr; }

    // ---- GPU debris (DebrisInteractionPlan Phase 5) -------------------------------------------
    // The same DebrisRuntime the editor uses. A game calls initDebris() in onInitialize once its
    // RenderCoordinator exists; per frame: debris().beginFrame(dt), then the feeds (characters
    // after they update, kinematic objects before and CPU bodies after the physics step);
    // debris().shutdown() FIRST in onShutdown (the Vulkan device must still be alive).
    // config: game.json "debris": {"enabled": bool} (default true).
    bool initDebris(EngineRuntime& engine, Graphics::RenderCoordinator* renderer,
                    const DebrisRuntime::Config& config = {});
    DebrisRuntime& debris() { return debris_; }

private:
    std::unique_ptr<VoxFoundWorld> vfw_;   // D3-core (adopted from voxFoundPreInit)
    bool journalOpen_ = false;        // G-168 quest journal window
    bool journalKeyDown_ = false;     // for rising-edge detection
    bool useItemKeyDown_ = false;     // UseItem rising edge
    std::map<std::string, double> itemUseCooldowns_;   // core/ItemUse.h cooldown clock
    GameplayCameraController cameraController_;
    InteriorCameraPolicy interiorCameraPolicy_;
    nlohmann::json rootCameraDefinition_ = nlohmann::json::object();
    nlohmann::json resolvedCameraDefinition_ = nlohmann::json::object();
    std::string cameraResolvedScene_;
    bool cameraResolved_ = false;
    // Detached spectator camera (see setDetachedCamera).
    bool      cameraDetached_   = false;
    glm::vec3 detachedCamPos_{0.0f};
    float     detachedCamYaw_   = 0.0f;
    float     detachedCamPitch_ = 0.0f;
    bool      detachedCamPerspective_ = true;
    float     detachedCamFov_ = -1.0f;
    float     detachedCamOrthoHalfHeight_ = -1.0f;
    GameApiService gameApi_;
    DebrisRuntime  debris_;
    const Graphics::CameraRig*  configuredRig_ = nullptr;     // last rig given its world hooks
    const Input::ControlScheme* configuredScheme_ = nullptr;  // last scheme given its bindings
    bool videoSkipHeld_ = false;   // edge-detect the video skip keys (Space / Enter / click)
    /// WoW scheme: Q/E strafe, so Interact leaves E for F; bags on B. Restored otherwise.
    void applyMmoBindings(Input::InputManager& input, bool mmo);
};

} // namespace Core
} // namespace Phyxel
