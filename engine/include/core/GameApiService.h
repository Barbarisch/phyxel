#pragma once
#include "core/DebrisApiCommands.h"
#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <string>
#include <glm/glm.hpp>   // cameraControl pose

namespace Phyxel {
namespace Graphics { class RenderCoordinator; }
namespace Scene { class AnimatedVoxelCharacter; }
namespace UI { class GameScreen; class DialogueSystem; }
namespace Core {

class EngineRuntime;
class AmbientEmitters;
class AmbientVfx;
class NPCManager;
class NpcHeldItems;
class CharacterHeldItem;
class ItemEffectSystem;
class RangedWeaponSystem;
class TriggerSystem;
class EntityRegistry;
class InteractionManager;
class APICommandQueue;
class EngineAPIServer;
class CommandRegistry;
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
class Inventory;
class LootContainerManager;
class WorldFixtures;
class ObjectiveTracker;
class DoorManager;
class KinematicVoxelManager;

// ============================================================================
// GameApiService — opt-in HTTP API host for STANDALONE (packaged) games.
//
// The same EngineAPIServer the editor runs, but wired against a standalone
// game's OWN subsystems, so an automated harness (the game-production runtime
// validators + adversarial playtest) can drive and observe the REAL shipped
// game — not the editor proxy. This closes the editor-vs-standalone fidelity
// gap (docs/game-production/README.md §6.6): the standalone owns a real
// GameScreen/ScreenState, so a win actually shows the Victory screen (in the
// editor host `show_victory` no-ops), letting win/lose validation reach L4.
//
// SAFETY: dev/test only. The host must gate start() behind an explicit flag
// (e.g. `--test`), and the server binds to localhost. Never enable in a build
// a player runs.
//
// Non-owning by design: the host game assigns the subsystem pointers it has
// (any may stay null — the corresponding handlers then report "not available"
// rather than crash), then calls start(port). pump() MUST run once per frame
// from the game's onUpdate to drain queued commands on the game-loop thread.
// stop() in onShutdown.
//
// Endpoints served (the subset the harness needs): GET /api/status (built-in),
// /api/state, /api/debug/engine_timing, and the queued commands get_render_stats,
// inject_input, get_screen_state, list_triggers, fire_trigger, get_player_state,
// navgrid_cell, navgrid_path, project_info.
// ============================================================================
class GameApiService {
public:
    GameApiService();
    ~GameApiService();
    GameApiService(const GameApiService&) = delete;
    GameApiService& operator=(const GameApiService&) = delete;

    // --- Subsystem wiring: set what you have BEFORE start(); any may be null. ---
    EngineRuntime*               runtime = nullptr;           // InputManager, SceneManager, PerfMonitor, Camera
    Graphics::RenderCoordinator* renderCoordinator = nullptr; // render stats + UISystem menus
    NPCManager*                  npcManager = nullptr;        // NavGrid reachability
    NpcHeldItems*                npcHeldItems = nullptr;      // torches: what each NPC visibly holds
    CharacterHeldItem*           playerHeldItem = nullptr;   // visible player weapon/tool
    ItemEffectSystem*            itemEffects = nullptr;       // torches: the held flame's light id
    RangedWeaponSystem*          rangedWeapons = nullptr;     // authoritative shot telemetry
    TriggerSystem*               triggers = nullptr;          // list/fire triggers
    UI::GameScreen*              screen = nullptr;            // REAL screen state
    UI::DialogueSystem*          dialogueSystem = nullptr;    // dialogue_state: node + visible choices (harness observability, Ravenmere G-47)
    EntityRegistry*              entityRegistry = nullptr;    // /api/state entities
    InteractionManager*          interactionManager = nullptr; // start_dialogue (G-182)
    // The player character can be rebuilt/reassigned across scenes, so resolve it
    // fresh each call rather than caching a pointer.
    std::function<Scene::AnimatedVoxelCharacter*()> playerProvider;
    /// The host's latest WorldHealth report (WorldHealth::check on scene ready), or null.
    std::function<nlohmann::json()> worldHealthProvider;
    /// docs/VoxelFoundationPlan.md D3-core: the switched world's state (GameShell), or null.
    std::function<nlohmann::json()> voxFoundStatusProvider;
    /// Persist the hosted switched world's edited region to world.db. This is
    /// test-mode production plumbing used by standalone pre-baking; ordinary
    /// player launches never start this HTTP service.
    std::function<nlohmann::json()> voxFoundSaveProvider;
    /// HUD layout lint over the screens visible right now (UISystem::lintLayout), or null.
    std::function<nlohmann::json()> uiLintProvider;
    /// Latest authored cinematic-camera validation/solve report from the host.
    std::function<nlohmann::json()> cameraValidationProvider;
    // Turn-based combat (all-or-nothing trio; null = combat endpoints report
    // "not available"). Commands run on the game-loop thread via pump(), so
    // handlers may call these directly — no intent mutex (unlike the editor's
    // HTTP-thread rpg handler, which must queue intents).
    CombatDirector*       combatDirector = nullptr;
    CombatAISystem*       combatAI = nullptr;
    CombatSystem*         combatSystem = nullptr;   // damage funnel (death events)
    /// Park/release the camera (GameShell::setDetachedCamera) for the
    /// set_camera command — spectator framing for harnesses and screenshots.
    std::function<void(bool, const glm::vec3&, float, float,
                       bool, float, float)> cameraControl;
    PlayerTurnController* playerTurn = nullptr;
    RealTimePlayerCombat* realTimePlayerCombat = nullptr;
    PartyCommandController* partyCommands = nullptr;
    CinematicTimeline* cinematicTimeline = nullptr;
    PathMotion* pathMotion = nullptr;   ///< move_along_path routes (core/PathMotion.h)
    NpcMoveOrders* npcMoves = nullptr;  ///< walk_npc_to orders (core/NpcMoveOrders.h)
    SubtitleQueue* subtitles = nullptr; ///< show_subtitle captions (core/Subtitles.h)
    VideoPlayback* video = nullptr;     ///< play_video movies (core/VideoPlayback.h)
    /// Click-to-move walker (walk_to / walk_status) - the harness's steering
    /// replacement: the SAME NavGraph walk a mouse click makes (G-75).
    ClickToMove*          clickToMove = nullptr;
    /// The host's pointer click at viewport pixels (the same code a real left click
    /// runs: HUD first, then NPC / ground) - pointer_click {x,y}. Returns what it did.
    std::function<nlohmann::json(float, float, const std::string&)> pointerClickProvider;   // x, y, "left"|"right"
    CharacterSheet*       playerSheet = nullptr;   // progression: /api/rpg/sheet command
    Inventory*            inventory = nullptr;     // loot: /api/rpg/inventory command
    std::function<nlohmann::json(const std::string&)> useItemProvider;   // POST /api/inventory/use (core/ItemUse.h)
    LootContainerManager* lootContainers = nullptr; // authored persistent containers
    WorldFixtures* worldFixtures = nullptr;         // game.json "fixtures" (WorldFixtures::api)
    std::function<AmbientEmitters*()> ambientEmittersProvider;   // game.json "ambient_emitters"
    std::function<AmbientVfx*()> ambientVfxProvider;             // game.json "ambient_vfx"
    std::function<void()> saveProfileProvider;      // explicit persistence proof hook
    ObjectiveTracker*     objectiveTracker = nullptr; // /api/game/objectives parity with editor host
    DoorManager*          doorManager = nullptr;      // authored door observability/control
    KinematicVoxelManager* kinematicVoxelManager = nullptr; // render-only decals (core/Decals.h)
    std::string projectName;  // reported by project_info (identifies the running game)
    /// GPU debris (DebrisInteractionPlan Phase 5b): apply_damage, physics_impulse, occupancy_diff,
    /// settle_probe, gpu_physics, spawn_gpu_lattice, ... - the SAME handlers the editor uses
    /// (registerDebrisCommands). Null or an empty context: they answer "not available".
    std::function<DebrisApiContext()> debrisContext;

    // Construct the queue+server, wire handlers, and start listening on `port`.
    // Returns false if already running or the port is unavailable.
    bool start(int port);
    // Drain + dispatch queued commands on the game-loop thread. Call once per
    // frame from onUpdate. No-op if not running.
    void pump();
    void stop();
    bool isRunning() const;
    int  port() const;

private:
    void registerCommands();

    std::unique_ptr<APICommandQueue> queue_;
    std::unique_ptr<EngineAPIServer> server_;
    std::unique_ptr<CommandRegistry> registry_;
};

} // namespace Core
} // namespace Phyxel
